// SPDX-License-Identifier: AGPL-3.0-or-later
// Windows diagnostic build, one routing worker. Compile this TU without function instrumentation.
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
using Tick = long long;
constexpr unsigned capacity = 1u << 17;
struct Edge { void* parent; void* fn; unsigned stage; unsigned long long calls; Tick inclusive, self; };
struct Frame { void* fn; Edge* edge; Tick start, children; };
struct Stage { char name[96]; Tick start; };
Edge edges[capacity]{};
Frame frames[2048]{};
Stage stages[256]{};
unsigned depth{}, count{}, errors{};
__declspec(thread) bool owner;
LARGE_INTEGER frequency{};
Tick now() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
Edge* edge_for(void* parent, void* fn, unsigned stage) {
    const auto a = reinterpret_cast<uintptr_t>(parent), b = reinterpret_cast<uintptr_t>(fn);
    unsigned i = static_cast<unsigned>((a >> 4) * 2654435761u ^ (b >> 4) * 2246822519u ^ stage * 3266489917u) & (capacity-1);
    for (unsigned probe = 0; probe < capacity; ++probe, i = (i+1) & (capacity-1)) {
        Edge& e = edges[i];
        if (!e.fn) { e.parent = parent; e.fn = fn; e.stage = stage; return &e; }
        if (e.fn == fn && e.parent == parent && e.stage == stage) return &e;
    }
    std::abort();
}
}

extern "C" void hr_mark(const char* name) {
    if (!owner) return;
    if (count == 256 || std::strlen(name) >= sizeof(stages[0].name)) std::abort();
    stages[count].start = now();
    std::strcpy(stages[count++].name, name);
}
extern "C" void hr_start() {
    QueryPerformanceFrequency(&frequency);
    owner = true;
    hr_mark("arguments and paths");
}
extern "C" void __cyg_profile_func_enter(void* fn, void*) {
    if (!owner) return;
    if (depth == 2048) std::abort();
    Edge* e = edge_for(depth ? frames[depth-1].fn : nullptr, fn, count-1);
    frames[depth++] = {fn, e, now(), 0};
}
extern "C" void __cyg_profile_func_exit(void* fn, void*) {
    if (!owner) return;
    if (!depth || frames[depth-1].fn != fn) { ++errors; return; }
    const Tick end = now();
    const Frame& f = frames[--depth];
    const Tick dt = end - f.start;
    ++f.edge->calls;
    f.edge->inclusive += dt;
    f.edge->self += dt - f.children;
    if (depth) frames[depth-1].children += dt;
}

extern "C" void hr_stop() {
    const Tick end = now();
    owner = false;
    const char* path = std::getenv("HR_TIMELINE");
    FILE* out = path ? std::fopen(path, "wb") : nullptr;
    if (!out) std::abort();
    std::fprintf(out, "clock\t%lld\t%lld\t%u\t%u\n", frequency.QuadPart, end-stages[0].start, depth, errors);
    for (unsigned i = 0; i < count; ++i)
        std::fprintf(out, "stage\t%u\t%s\t%lld\n", i, stages[i].name,
                     (i+1 == count ? end : stages[i+1].start)-stages[i].start);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    static void* funcs[capacity]{};
    for (const Edge& e : edges) if (e.fn) {
        const auto a = reinterpret_cast<uintptr_t>(e.parent), b = reinterpret_cast<uintptr_t>(e.fn);
        std::fprintf(out, "edge\t%u\t%llx\t%llx\t%llu\t%lld\t%lld\n", e.stage,
                     static_cast<unsigned long long>(a ? a-base : 0), static_cast<unsigned long long>(b-base),
                     e.calls, e.inclusive, e.self);
        unsigned i = static_cast<unsigned>(b>>4) & (capacity-1);
        while (funcs[i] && funcs[i] != e.fn) i = (i+1) & (capacity-1);
        funcs[i] = e.fn;
    }
    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (SymInitialize(process, ".", TRUE)) {
        alignas(SYMBOL_INFO) unsigned char data[sizeof(SYMBOL_INFO)+2048]{};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(data);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 2048;
        for (void* fn : funcs) if (fn) {
            DWORD64 offset{};
            const auto addr = reinterpret_cast<uintptr_t>(fn);
            const char* name = SymFromAddr(process, addr, &offset, sym) ? sym->Name : "(unresolved)";
            std::fprintf(out, "symbol\t%llx\t%s\n", static_cast<unsigned long long>(addr-base), name);
        }
        SymCleanup(process);
    }
    std::fprintf(out, "emit\t%lld\n", now()-end);
    if (std::fclose(out)) std::abort();
}
