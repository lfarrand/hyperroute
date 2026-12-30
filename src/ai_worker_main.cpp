// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/version.hpp"
#include <iostream>
#include <string_view>
#ifdef _WIN32
#include <io.h>
#endif
#include "kr/ai_worker_protocol.hpp"
#include "kr/worker_frame.hpp"

#include <cstddef>
#include <cstdlib>
#include <iterator>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <cerrno>
#include <cstdio>
#include <csignal>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __has_feature
#if __has_feature(address_sanitizer)
#define KR_AI_ASAN
#endif
#endif
#elif defined(__APPLE__)
#include <dlfcn.h>
#endif
#endif

namespace {

#ifdef __linux__
// No filesystem, process creation or socket operations after startup.
bool restrict_calls() {
#if defined(__x86_64__)
    constexpr auto arch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    constexpr auto arch = AUDIT_ARCH_AARCH64;
#else
    constexpr auto arch = 0U;  // Unsupported ABI. Fail closed.
#endif
#define KR_ALLOW(n) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_##n, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
    sock_filter rules[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        KR_ALLOW(read), KR_ALLOW(write), KR_ALLOW(close), KR_ALLOW(exit), KR_ALLOW(exit_group),
        KR_ALLOW(brk), KR_ALLOW(mmap), KR_ALLOW(munmap), KR_ALLOW(mremap), KR_ALLOW(madvise),
        KR_ALLOW(futex), KR_ALLOW(clock_gettime), KR_ALLOW(rt_sigprocmask), KR_ALLOW(rt_sigpending),
#if defined(KR_AI_ASAN) || defined(__SANITIZE_ADDRESS__)
        KR_ALLOW(sigaltstack), KR_ALLOW(getpid), KR_ALLOW(gettid),
#endif
        KR_ALLOW(rt_sigreturn), KR_ALLOW(rt_sigtimedwait), KR_ALLOW(getrandom),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)};
#undef KR_ALLOW
    sock_fprog filter{static_cast<unsigned short>(std::size(rules)), rules};
    return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
}
#endif

bool confine(kr::worker::Pipe input, kr::worker::Pipe output) {
#ifdef _WIN32
    BOOL in_job = FALSE;
    return IsProcessInJob(GetCurrentProcess(), nullptr, &in_job) && in_job &&
           GetFileType(input) == FILE_TYPE_PIPE && GetFileType(output) == FILE_TYPE_PIPE;
#else
    struct stat info{};
    const rlimit zero{};
    if (fstat(input, &info) || !S_ISFIFO(info.st_mode) || fstat(output, &info) ||
        !S_ISFIFO(info.st_mode) || setrlimit(RLIMIT_CORE, &zero))
        return false;
#ifdef __linux__
    rlim_t limit = kr::ai::memory_limit;
#if defined(KR_AI_ASAN) || defined(__SANITIZE_ADDRESS__)
    // ASan reserves its shadow address range before main. Bound additional
    // mappings in instrumented builds. Production uses the absolute limit.
    auto* stats = std::fopen("/proc/self/statm", "r");
    if (!stats) return false;
    unsigned long pages{};
    const bool ok = std::fscanf(stats, "%lu", &pages) == 1;
    std::fclose(stats);
    if (!ok) return false;
    limit += pages * static_cast<rlim_t>(sysconf(_SC_PAGESIZE));
#endif
    const rlimit memory{limit, limit};
    if (setrlimit(RLIMIT_AS, &memory)) return false;
    const auto parent = getppid();
    close(3);  // The sealed executable.
    return prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == parent && restrict_calls();
#elif defined(__APPLE__)
    // Apple Silicon reserves the shared cache in virtual address space, so RLIMIT_AS
    // fails with EINVAL below hundreds of GiB. Limit file writes and confine syscalls.
    if (setrlimit(RLIMIT_FSIZE, &zero)) return false;
    // This API is deprecated. Refuse to start if the host no longer supplies it.
    using Init = int (*)(const char*, std::uint64_t, char**);
    const auto init = reinterpret_cast<Init>(dlsym(RTLD_DEFAULT, "sandbox_init"));
    return init && init("(version 1)(deny default)(allow sysctl-read)", 0, nullptr) == 0;
#else
    return false;
#endif
#endif
}

}  // namespace

int main(int argc, char** argv) {
    constexpr auto usage = "Usage: hyperroute-ai < input\nRead framed requests from a pipe. Write framed responses to stdout.\n";
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::cout << "hyperroute-ai " KR_VERSION "\n";
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage;
        return 0;
    }
#ifdef _WIN32
    const bool interactive = _isatty(_fileno(stdin)) != 0;
#else
    const bool interactive = isatty(STDIN_FILENO) != 0;
#endif
    if (argc != 1 || interactive) {
        std::cerr << usage;
        return 2;
    }
#ifdef _WIN32
    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
#else
    constexpr int input = STDIN_FILENO, output = STDOUT_FILENO;
#endif
    if (!confine(input, output)) {
        std::cerr << "Cannot start the isolated worker. " << usage;
        return 2;
    }
    try {
        kr::ai::Session session;
        while (auto frame = kr::worker::read_frame(input)) {
            const auto request = kr::ai::decode(*frame);
            kr::worker::write_frame(output, kr::ai::encode(session.accept(request)));
        }
    } catch (...) {
        std::_Exit(1);
    }
    // No exit hooks in the sandbox. A profiler can open a file and a leak
    // checker can start a tracer. All pipe writes are synchronous.
    std::_Exit(0);
}
