// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Windows per-thread cycle-gated stack & concurrency profiler for HyperRoute.
// Usage: win_video_prof.exe <interval_us> <out.json> <exe> [args...]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <mmsystem.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "winmm.lib")

static std::string quote_arg(const char* s) {
    bool need = (*s == '\0');
    for (const char* p = s; *p; ++p)
        if (*p == ' ' || *p == '\t' || *p == '"') { need = true; break; }
    if (!need) return s;
    std::string out = "\"";
    size_t bs = 0;
    for (const char* p = s; *p; ++p) {
        if (*p == '\\') {
            ++bs;
        } else if (*p == '"') {
            out.append(bs * 2 + 1, '\\');
            out += '"';
            bs = 0;
        } else {
            if (bs) { out.append(bs, '\\'); bs = 0; }
            out += *p;
        }
    }
    if (bs) out.append(bs * 2, '\\');
    out += '"';
    return out;
}

static bool get_exe_module(DWORD pid, uint64_t& base, uint64_t& size) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32 me{};
    me.dwSize = sizeof(me);
    bool ok = false;
    if (Module32First(snap, &me)) {
        base = reinterpret_cast<uint64_t>(me.modBaseAddr);
        size = static_cast<uint64_t>(me.modBaseSize);
        ok = true;
    }
    CloseHandle(snap);
    return ok;
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "Usage: %s <interval_us> <out.json> <exe> [args...]\n", argv[0]);
        return 2;
    }
    const int interval_us = std::max(250, std::atoi(argv[1]));
    const char* out_path = argv[2];
    std::string cmdline;
    for (int i = 3; i < argc; ++i) {
        if (i > 3) cmdline += ' ';
        cmdline += quote_arg(argv[i]);
    }

    timeBeginPeriod(1);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<char> cmdbuf(cmdline.begin(), cmdline.end());
    cmdbuf.push_back('\0');

    const auto t0 = std::chrono::steady_clock::now();
    if (!CreateProcessA(nullptr, cmdbuf.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        std::fprintf(stderr, "CreateProcess failed: %lu\n", GetLastError());
        timeEndPeriod(1);
        return 1;
    }
    const DWORD pid = pi.dwProcessId;
    const DWORD main_tid = pi.dwThreadId;

    uint64_t mod_base = 0, mod_size = 0;
    for (int tries = 0; tries < 200 && mod_base == 0; ++tries) {
        if (get_exe_module(pid, mod_base, mod_size)) break;
        Sleep(1);
    }

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(pi.hProcess, nullptr, FALSE);
    if (mod_base != 0) {
        SymLoadModuleEx(pi.hProcess, nullptr, argv[3], nullptr, mod_base, static_cast<DWORD>(mod_size), nullptr, 0);
    }

    std::unordered_map<DWORD, HANDLE> thandles;
    std::unordered_map<DWORD, uint64_t> last_cycles;
    std::unordered_map<DWORD, uint64_t> total_cycles;
    std::map<int, uint64_t> conc_hist;
    std::map<int, uint64_t> conc_wall_us;
    std::unordered_map<std::string, uint64_t> stacks;
    uint64_t ticks = 0;
    uint64_t samples = 0;
    int enum_counter = 0;

    auto refresh_threads = [&]() {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID == pid && thandles.find(te.th32ThreadID) == thandles.end()) {
                    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
                    if (h) {
                        thandles[te.th32ThreadID] = h;
                        ULONG64 cyc = 0;
                        if (QueryThreadCycleTime(h, &cyc)) {
                            last_cycles[te.th32ThreadID] = cyc;
                            total_cycles[te.th32ThreadID] = cyc;
                        }
                    }
                }
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    };

    refresh_threads();
    std::vector<DWORD> active_tids;
    std::vector<DWORD> dead_tids;

    while (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
        const auto tick_t0 = std::chrono::steady_clock::now();
        if ((enum_counter++ & 31) == 0) refresh_threads();
        ++ticks;
        active_tids.clear();
        dead_tids.clear();
        for (auto& [tid, h] : thandles) {
            ULONG64 cyc = 0;
            const bool got_cyc = QueryThreadCycleTime(h, &cyc) != 0;
            if (got_cyc) total_cycles[tid] = cyc;
            DWORD ec = 0;
            if (!GetExitCodeThread(h, &ec) || ec != STILL_ACTIVE) {
                dead_tids.push_back(tid);
                continue;
            }
            if (got_cyc) {
                const uint64_t prev = last_cycles[tid];
                if (cyc > prev + 50000ULL) {  // > ~10 us of real CPU cycles (ignores tiny wait/wake jitter)
                    active_tids.push_back(tid);
                }
                last_cycles[tid] = cyc;
            }
        }
        for (DWORD dt : dead_tids) {
            CloseHandle(thandles[dt]);
            thandles.erase(dt);
        }

        const int n_act = static_cast<int>(active_tids.size());
        conc_hist[n_act]++;

        for (DWORD tid : active_tids) {
            HANDLE h = thandles[tid];
            if (SuspendThread(h) == static_cast<DWORD>(-1)) continue;
            CONTEXT ctx{};
            ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            std::string key;
            if (GetThreadContext(h, &ctx)) {
                STACKFRAME64 sf{};
                sf.AddrPC.Offset = ctx.Rip;
                sf.AddrPC.Mode = AddrModeFlat;
                sf.AddrFrame.Offset = ctx.Rbp;
                sf.AddrFrame.Mode = AddrModeFlat;
                sf.AddrStack.Offset = ctx.Rsp;
                sf.AddrStack.Mode = AddrModeFlat;

                key = (tid == main_tid ? "M|" : "W|");
                key += std::to_string(std::min(n_act, 8));
                key += "|";
                for (int depth = 0; depth < 16; ++depth) {
                    if (depth > 0) {
                        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, pi.hProcess, h, &sf, &ctx, nullptr,
                                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
                            break;
                    }
                    const uint64_t rip = sf.AddrPC.Offset;
                    if (rip == 0) break;
                    if (depth > 0) key += ',';
                    if (mod_base != 0 && rip >= mod_base && rip < mod_base + mod_size) {
                        key += std::to_string(rip - mod_base);
                    } else {
                        key += "ext";
                    }
                }
            }
            ResumeThread(h);
            if (!key.empty()) {
                stacks[key]++;
                ++samples;
            }
        }

        if (interval_us >= 1000) Sleep(static_cast<DWORD>(interval_us / 1000));
        else Sleep(1);
        const auto dt_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - tick_t0).count());
        conc_wall_us[n_act] += dt_us;
    }

    const double wall_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    for (auto& [tid, h] : thandles) {
        ULONG64 cyc = 0;
        if (QueryThreadCycleTime(h, &cyc)) total_cycles[tid] = cyc;
        CloseHandle(h);
    }
    SymCleanup(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    timeEndPeriod(1);

    // Read PE ImageBase from disk for llvm-symbolizer
    uint64_t pe_image_base = 0x140000000ULL;
    if (FILE* pf = std::fopen(argv[3], "rb")) {
        IMAGE_DOS_HEADER dos{};
        if (std::fread(&dos, sizeof(dos), 1, pf) == 1 && dos.e_magic == IMAGE_DOS_SIGNATURE) {
            std::fseek(pf, dos.e_lfanew, SEEK_SET);
            IMAGE_NT_HEADERS64 nt{};
            if (std::fread(&nt, sizeof(nt), 1, pf) == 1 && nt.Signature == IMAGE_NT_SIGNATURE) {
                pe_image_base = nt.OptionalHeader.ImageBase;
            }
        }
        std::fclose(pf);
    }

    uint64_t main_cyc = 0, worker_cyc = 0;
    for (auto& [tid, c] : total_cycles) {
        if (tid == main_tid) main_cyc += c;
        else worker_cyc += c;
    }

    FILE* out = std::fopen(out_path, "wb");
    if (!out) {
        std::fprintf(stderr, "Failed to open %s\n", out_path);
        return 1;
    }
    std::fprintf(out, "{\n");
    std::fprintf(out, "  \"exit_code\": %lu,\n", exit_code);
    std::fprintf(out, "  \"wall_s\": %.4f,\n", wall_s);
    std::fprintf(out, "  \"ticks\": %llu,\n", static_cast<unsigned long long>(ticks));
    std::fprintf(out, "  \"samples\": %llu,\n", static_cast<unsigned long long>(samples));
    std::fprintf(out, "  \"pe_image_base\": %llu,\n", static_cast<unsigned long long>(pe_image_base));
    std::fprintf(out, "  \"main_tid\": %lu,\n", main_tid);
    std::fprintf(out, "  \"main_cycles\": %llu,\n", static_cast<unsigned long long>(main_cyc));
    std::fprintf(out, "  \"worker_cycles\": %llu,\n", static_cast<unsigned long long>(worker_cyc));
    std::fprintf(out, "  \"thread_count_seen\": %zu,\n", total_cycles.size());
    std::fprintf(out, "  \"concurrency_hist\": {");
    bool first = true;
    for (auto& [k, v] : conc_hist) {
        std::fprintf(out, "%s\"%d\": %llu", first ? "" : ", ", k, static_cast<unsigned long long>(v));
        first = false;
    }
    std::fprintf(out, "},\n  \"concurrency_wall_us\": {");
    first = true;
    for (auto& [k, v] : conc_wall_us) {
        std::fprintf(out, "%s\"%d\": %llu", first ? "" : ", ", k, static_cast<unsigned long long>(v));
        first = false;
    }
    std::fprintf(out, "},\n  \"stacks\": {\n");
    first = true;
    for (auto& [k, v] : stacks) {
        std::fprintf(out, "%s    \"%s\": %llu", first ? "" : ",\n", k.c_str(), static_cast<unsigned long long>(v));
        first = false;
    }
    std::fprintf(out, "\n  }\n}\n");
    std::fclose(out);
    return 0;
}
