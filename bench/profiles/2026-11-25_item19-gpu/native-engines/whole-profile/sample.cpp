// SPDX-License-Identifier: AGPL-3.0-or-later
// Sample only the initial thread of the child router that this diagnostic launches.
// Invocation: sample.exe output.tsv path-to-router [router arguments...]
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <map>
#include <string>

std::wstring quote(const wchar_t* value) {
    std::wstring result(1,L'"');
    unsigned slashes=0;
    for (const wchar_t* c=value; *c; ++c) {
        if (*c==L'\\') { ++slashes; continue; }
        result.append(*c==L'"' ? 2*slashes+1 : slashes,L'\\');
        slashes=0;
        result+=*c;
    }
    result.append(2*slashes,L'\\');
    return result+L'"';
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) return 64;
    FILE* output = _wfopen(argv[1],L"wbx");
    if (!output) return 65;
    std::wstring command;
    for (int i=2; i<argc; ++i) {
        if (i>2) command+=L' ';
        command+=quote(argv[i]);
    }
    PROCESS_INFORMATION child{};
    STARTUPINFOW si{};si.cb=sizeof(si);
    if (!CreateProcessW(argv[2],command.data(),nullptr,nullptr,TRUE,0,nullptr,nullptr,&si,&child)) return 66;
    std::map<DWORD64,unsigned> hits;
    DWORD64 base=0;
    DWORD image_size=0;
    unsigned missed=0;
    LARGE_INTEGER frequency{},start{},end{};
    QueryPerformanceFrequency(&frequency);QueryPerformanceCounter(&start);
    unsigned long long previous=0;QueryThreadCycleTime(child.hThread,&previous);
    unsigned waiting=0;
    for (;;) {
        const DWORD status=WaitForSingleObject(child.hProcess,5);
        if (status==WAIT_OBJECT_0) break;
        if (status!=WAIT_TIMEOUT) { ++missed; break; }
        if (!base) {
            HMODULE main{};DWORD bytes{};
            MODULEINFO info{};
            if (EnumProcessModules(child.hProcess,&main,sizeof(main),&bytes) && bytes >= sizeof(main)
                    && main && GetModuleInformation(child.hProcess,main,&info,sizeof(info))) {
                base=reinterpret_cast<DWORD64>(info.lpBaseOfDll);
                image_size=info.SizeOfImage;
            }
        }
        CONTEXT context{};context.ContextFlags=CONTEXT_CONTROL;
        if (SuspendThread(child.hThread)==DWORD(-1)) { ++missed;continue; }
        const BOOL ok=GetThreadContext(child.hThread,&context);
        unsigned long long cycles=0;
        const BOOL measured=QueryThreadCycleTime(child.hThread,&cycles);
        const DWORD resumed=ResumeThread(child.hThread);
        if (resumed==DWORD(-1)) return 67;
        if (!ok || !measured) ++missed;
        else if (cycles==previous) ++waiting;
        else ++hits[context.Rip];
        previous=cycles;
    }
    QueryPerformanceCounter(&end);
    DWORD exit_code=0;GetExitCodeProcess(child.hProcess,&exit_code);
    FILETIME c{},e{},k{},u{};GetThreadTimes(child.hThread,&c,&e,&k,&u);
    auto seconds=[](FILETIME t) {return (static_cast<unsigned long long>(t.dwHighDateTime)*4294967296.0+t.dwLowDateTime)*1e-7;};
    std::fprintf(output,"run\t%.8f\t%.8f\t%.8f\t%u\t%u\n",
                 static_cast<double>(end.QuadPart-start.QuadPart)/frequency.QuadPart,seconds(u),seconds(k),waiting,missed);
    // Resolve image-relative program counters offline with the PDB for this exact binary.
    for (const auto& [pc,n]:hits) {
        if (base && pc>=base && pc-base<image_size)
            std::fprintf(output,"pc\t%u\t0x%llx\n",n,static_cast<unsigned long long>(pc-base));
        else std::fprintf(output,"external\t%u\n",n);
    }
    std::fclose(output);CloseHandle(child.hThread);CloseHandle(child.hProcess);
    return base ? static_cast<int>(exit_code) : 68;
}
