// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// A test executable for the export process. No KiCad installation is needed.
#ifdef KR_SCENE_DECOY
int main() { return 73; }
#else

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <netinet/in.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace {
namespace fs = std::filesystem;

fs::path env_path(const char* name) {
#ifdef _WIN32
    wchar_t* raw = nullptr;
    std::size_t len = 0;
    const std::wstring wname(name, name + std::char_traits<char>::length(name));
    if (_wdupenv_s(&raw, &len, wname.c_str()) != 0 || !raw) return {};
    fs::path out(raw);
    std::free(raw);
    return out;
#else
    const char* raw = std::getenv(name);
    return raw ? fs::path(raw) : fs::path{};
#endif
}

std::string env_ascii(const char* name) {
    const auto p = env_path(name);
    const auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

unsigned long self_pid() {
#ifdef _WIN32
    return static_cast<unsigned long>(GetCurrentProcessId());
#else
    return static_cast<unsigned long>(::getpid());
#endif
}

void write_text_atomic(const fs::path& target, const std::string& text) {
    if (target.empty()) return;
    auto tmp = target;
    tmp += "." + std::to_string(self_pid()) + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
    }
    std::error_code ec;
    fs::rename(tmp, target, ec);
}

int run_test_mode(const std::string& mode, int argc,
#ifdef _WIN32
                  wchar_t** argv
#else
                  char** argv
#endif
) {
    const auto folder = fs::path(argv[0]).parent_path();
    fs::path output;
    for (int i = 1; i + 1 < argc; ++i) {
        if (fs::path(argv[i]) == "-o") {
            output = fs::path(argv[i + 1]);
            break;
        }
    }
    if (mode == "sibling") {
        write_text_atomic(env_path("KR_SCENE_TEST_SIBLING_PID_FILE"), std::to_string(self_pid()));
        for (int i = 0; i < 300; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return 0;
    }
    if (mode == "sleep" || mode == "sleep_ignore_term") {
#ifndef _WIN32
        if (mode == "sleep_ignore_term") std::signal(SIGTERM, SIG_IGN);
#endif
        if (!output.empty() && env_path("KR_SCENE_TEST_WRAPPER_PID_FILE").empty()) {
            const auto u8dir = output.parent_path().u8string();
            write_text_atomic(env_path("KR_SCENE_TEST_DIR_FILE"), std::string(u8dir.begin(), u8dir.end()));
        }
        // Hold an open file handle inside the temporary export folder so a surviving
        // child blocks cleanup on Windows and is observable while active.
        std::ofstream hold;
        if (!output.empty() && fs::is_directory(output.parent_path())) {
            hold.open(output.parent_path() / "child-hold.tmp", std::ios::binary | std::ios::trunc);
            hold << "active\n";
            hold.flush();
        }
        write_text_atomic(env_path("KR_SCENE_TEST_PID_FILE"), std::to_string(self_pid()));
        for (int i = 0; i < 300; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return 0;
    }
    if (mode == "complete") {
        if (output.empty()) return 11;
        fs::copy_file(folder / "mesh", output, fs::copy_options::overwrite_existing);
        return 0;
    }
    if (mode == "wrapper_sleep" || mode == "wrapper_complete") {
        write_text_atomic(env_path("KR_SCENE_TEST_WRAPPER_PID_FILE"), std::to_string(self_pid()));
        if (!output.empty()) {
            const auto u8dir = output.parent_path().u8string();
            write_text_atomic(env_path("KR_SCENE_TEST_DIR_FILE"), std::string(u8dir.begin(), u8dir.end()));
        }
        const fs::path child_exe = env_path("KR_SCENE_TEST_CHILD_EXE");
        if (child_exe.empty()) return 21;
        const std::string child_mode =
            (mode == "wrapper_complete")
                ? "complete"
                : (env_ascii("KR_SCENE_TEST_IGNORE_TERM") == "1" ? "sleep_ignore_term" : "sleep");
#ifdef _WIN32
        const std::wstring wmode(child_mode.begin(), child_mode.end());
        _wputenv_s(L"KR_SCENE_TEST_MODE", wmode.c_str());
        std::wstring line;
        auto append_arg = [&](const std::wstring& text) {
            if (!line.empty()) line += L' ';
            line += L'"';
            line += text;
            for (auto it = text.rbegin(); it != text.rend() && *it == L'\\'; ++it) line += L'\\';
            line += L'"';
        };
        append_arg(child_exe.native());
        for (int i = 1; i < argc; ++i) append_arg(argv[i]);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(child_exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                            nullptr, &si, &pi))
            return 22;
        CloseHandle(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        return static_cast<int>(code);
#else
        setenv("KR_SCENE_TEST_MODE", child_mode.c_str(), 1);
        std::vector<std::string> child_args;
        child_args.push_back(child_exe.string());
        for (int i = 1; i < argc; ++i) child_args.emplace_back(argv[i]);
        std::vector<char*> child_argv;
        child_argv.reserve(child_args.size() + 1);
        for (auto& a : child_args) child_argv.push_back(a.data());
        child_argv.push_back(nullptr);
        pid_t child{};
        if (posix_spawn(&child, child_exe.c_str(), nullptr, nullptr, child_argv.data(), environ) != 0) return 22;
        int status = 0;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
        return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
#endif
    }
    return 23;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (const auto mode = env_ascii("KR_SCENE_TEST_MODE"); !mode.empty()) return run_test_mode(mode, argc, argv);
    const auto folder = fs::path(argv[0]).parent_path();
    if (argc < 8 || fs::path(argv[argc - 3]) != "-o") return 11;
    bool omit_dnp = false;
    for (int i = 1; i < argc; ++i) {
        if (fs::path(argv[i]) == "--no-dnp") omit_dnp = true;
        if (fs::path(argv[i]) == "--define-var" && i + 1 < argc)
            std::ofstream(folder / "project-var") << fs::path(argv[i + 1]).string();
    }
    if (!omit_dnp) return 12;
    const fs::path board(argv[argc - 1]);
#ifndef _WIN32
    if ((fs::status(board.parent_path()).permissions() & (fs::perms::group_all | fs::perms::others_all)) !=
        fs::perms::none) return 13;
    // Do not assume a particular descriptor number for the server.
    unsigned short port = 0;
    std::ifstream(folder / "port") >> port;
    for (int fd = 3; fd < 1024; ++fd) {
        sockaddr_in addr{};
        socklen_t len = sizeof(addr);
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0 &&
            addr.sin_family == AF_INET && ntohs(addr.sin_port) == port) return 14;
    }
#endif
    fs::copy_file(board, folder / "exported");
    fs::copy_file(folder / "mesh", fs::path(argv[argc - 2]));
    std::cerr << "No model for filename \033[31m/private/part.step\033[0m\n";
    return 2;
}
#endif
