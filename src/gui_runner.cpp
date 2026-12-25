// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_runner.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace kr {

namespace {

constexpr std::size_t kMaxLogLines = 4000;

void maybe_detect_live_url(const std::string& line, std::string& dst) {
    const std::size_t pos = line.find("http://127.0.0.1:");
    if (pos == std::string::npos) return;
    std::size_t end = pos;
    while (end < line.size() && !std::isspace(static_cast<unsigned char>(line[end])) &&
           line[end] != ')' && line[end] != '"' && line[end] != '\'') {
        ++end;
    }
    if (end > pos + 17) dst = line.substr(pos, end - pos);
}

#ifdef _WIN32
std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring quote_win_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    std::size_t bs = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++bs;
        } else if (c == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'"');
            bs = 0;
        } else {
            out.append(bs, L'\\');
            out.push_back(c);
            bs = 0;
        }
    }
    out.append(bs * 2, L'\\');
    out.push_back(L'"');
    return out;
}

fs::path current_exe_dir() {
    wchar_t buf[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n == 0) return {};
    return fs::path(buf).parent_path();
}
#else
fs::path current_exe_dir() {
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && exe.has_parent_path()) return exe.parent_path();
    return {};
}
#endif

}  // namespace

std::string gui_find_hyperroute_binary(const std::string& preferred_path) {
    std::error_code ec;
    if (!preferred_path.empty() && fs::is_regular_file(preferred_path, ec)) {
        return preferred_path;
    }
    if (const char* env_bin = std::getenv("HYPERROUTE"); env_bin && *env_bin) {
        if (fs::is_regular_file(env_bin, ec)) return std::string(env_bin);
    }
#ifdef _WIN32
    constexpr const char* kExeName = "hyperroute.exe";
#else
    constexpr const char* kExeName = "hyperroute";
#endif
    const fs::path exe_dir = current_exe_dir();
    if (!exe_dir.empty()) {
        const fs::path sibling = exe_dir / kExeName;
        if (fs::is_regular_file(sibling, ec)) return sibling.string();
    }
    const fs::path cwd_cand = fs::current_path(ec) / kExeName;
    if (!ec && fs::is_regular_file(cwd_cand, ec)) return cwd_cand.string();
    return kExeName;
}

GuiProcessRunner::~GuiProcessRunner() {
    stop();
    join_worker();
}

void GuiProcessRunner::join_worker() {
    if (worker_.joinable()) worker_.join();
}

bool GuiProcessRunner::is_running() const {
    return running_.load(std::memory_order_acquire);
}

void GuiProcessRunner::clear_log() {
    std::lock_guard<std::mutex> lock(mu_);
    lines_.clear();
    partial_line_.clear();
    live_viewer_url_.clear();
    if (!running_.load(std::memory_order_acquire)) {
        status_ = GuiRunStatus::Idle;
        exit_code_ = 0;
        final_elapsed_s_ = 0.0;
        status_detail_.clear();
    }
}

GuiRunSnapshot GuiProcessRunner::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    GuiRunSnapshot snap;
    snap.status = status_;
    snap.exit_code = exit_code_;
    snap.live_viewer_url = live_viewer_url_;
    snap.status_detail = status_detail_;
    snap.lines = lines_;
    if (!partial_line_.empty()) snap.lines.push_back(partial_line_);
    if (status_ == GuiRunStatus::Running) {
        snap.elapsed_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_at_).count();
    } else {
        snap.elapsed_s = final_elapsed_s_;
    }
    return snap;
}

void GuiProcessRunner::append_text(const char* data, std::size_t len) {
    std::lock_guard<std::mutex> lock(mu_);
    for (std::size_t i = 0; i < len; ++i) {
        const char ch = data[i];
        if (ch == '\r') continue;
        if (ch == '\n') {
            maybe_detect_live_url(partial_line_, live_viewer_url_);
            lines_.push_back(std::move(partial_line_));
            partial_line_.clear();
            if (lines_.size() > kMaxLogLines) {
                lines_.erase(lines_.begin(), lines_.begin() + static_cast<std::ptrdiff_t>(lines_.size() - kMaxLogLines));
            }
        } else {
            partial_line_.push_back(ch);
        }
    }
}

void GuiProcessRunner::finish_line_buffer() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!partial_line_.empty()) {
        maybe_detect_live_url(partial_line_, live_viewer_url_);
        lines_.push_back(std::move(partial_line_));
        partial_line_.clear();
    }
}

bool GuiProcessRunner::start(const std::string& binary,
                             const std::vector<std::string>& args,
                             const std::string& working_dir) {
    if (is_running()) return false;
    join_worker();

    {
        std::lock_guard<std::mutex> lock(mu_);
        lines_.clear();
        partial_line_.clear();
        live_viewer_url_.clear();
        status_detail_.clear();
        exit_code_ = 0;
        final_elapsed_s_ = 0.0;
        started_at_ = std::chrono::steady_clock::now();
        status_ = GuiRunStatus::Running;
    }
    cancel_requested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        std::lock_guard<std::mutex> lock(mu_);
        status_ = GuiRunStatus::SpawnFailed;
        status_detail_ = "Failed to create output pipe.";
        running_.store(false, std::memory_order_release);
        return false;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmdline = quote_win_arg(utf8_to_wide(binary));
    for (const auto& a : args) {
        cmdline.push_back(L' ');
        cmdline += quote_win_arg(utf8_to_wide(a));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    const std::wstring wdir = working_dir.empty() ? std::wstring() : utf8_to_wide(working_dir);
    const BOOL ok = CreateProcessW(
        nullptr,
        cmdline.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        wdir.empty() ? nullptr : wdir.c_str(),
        &si,
        &pi);
    CloseHandle(write_pipe);
    if (!ok) {
        const DWORD err_num = GetLastError();
        CloseHandle(read_pipe);
        std::lock_guard<std::mutex> lock(mu_);
        status_ = GuiRunStatus::SpawnFailed;
        status_detail_ = "Cannot start '" + binary + "' (Windows error " + std::to_string(err_num) + ").";
        lines_.push_back(status_detail_);
        running_.store(false, std::memory_order_release);
        return false;
    }
    CloseHandle(pi.hThread);
    {
        std::lock_guard<std::mutex> lock(mu_);
        native_proc_ = reinterpret_cast<std::intptr_t>(pi.hProcess);
    }

    worker_ = std::thread([this, read_pipe, hproc = pi.hProcess]() {
        char buf[2048];
        DWORD got = 0;
        while (ReadFile(read_pipe, buf, static_cast<DWORD>(sizeof(buf)), &got, nullptr) && got > 0) {
            append_text(buf, static_cast<std::size_t>(got));
        }
        CloseHandle(read_pipe);
        WaitForSingleObject(hproc, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(hproc, &code);
        finish_line_buffer();
        {
            std::lock_guard<std::mutex> lock(mu_);
            native_proc_ = 0;
            final_elapsed_s_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_at_).count();
            exit_code_ = static_cast<int>(code);
            status_ = cancel_requested_.load(std::memory_order_acquire) ? GuiRunStatus::Cancelled : GuiRunStatus::Finished;
        }
        CloseHandle(hproc);
        running_.store(false, std::memory_order_release);
    });
    return true;
#else
    int fds[2];
    if (::pipe(fds) != 0) {
        std::lock_guard<std::mutex> lock(mu_);
        status_ = GuiRunStatus::SpawnFailed;
        status_detail_ = "Failed to create output pipe.";
        running_.store(false, std::memory_order_release);
        return false;
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        std::lock_guard<std::mutex> lock(mu_);
        status_ = GuiRunStatus::SpawnFailed;
        status_detail_ = "Failed to fork hyperroute process.";
        running_.store(false, std::memory_order_release);
        return false;
    }
    if (pid == 0) {
        ::close(fds[0]);
        ::dup2(fds[1], STDOUT_FILENO);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[1]);
        if (!working_dir.empty()) {
            const int cd_rc = ::chdir(working_dir.c_str());
            (void)cd_rc;
        }
        std::vector<char*> cargs;
        cargs.reserve(args.size() + 2);
        cargs.push_back(const_cast<char*>(binary.c_str()));
        for (const auto& a : args) cargs.push_back(const_cast<char*>(a.c_str()));
        cargs.push_back(nullptr);
        ::execvp(binary.c_str(), cargs.data());
        ::_exit(127);
    }
    ::close(fds[1]);
    {
        std::lock_guard<std::mutex> lock(mu_);
        native_proc_ = static_cast<std::intptr_t>(pid);
    }
    worker_ = std::thread([this, read_fd = fds[0], pid]() {
        char buf[2048];
        for (;;) {
            const ssize_t n = ::read(read_fd, buf, sizeof(buf));
            if (n <= 0) break;
            append_text(buf, static_cast<std::size_t>(n));
        }
        ::close(read_fd);
        int st = 0;
        ::waitpid(pid, &st, 0);
        finish_line_buffer();
        {
            std::lock_guard<std::mutex> lock(mu_);
            native_proc_ = 0;
            final_elapsed_s_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_at_).count();
            exit_code_ = WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 128 + WTERMSIG(st) : 1);
            status_ = cancel_requested_.load(std::memory_order_acquire) ? GuiRunStatus::Cancelled : GuiRunStatus::Finished;
        }
        running_.store(false, std::memory_order_release);
    });
    return true;
#endif
}

void GuiProcessRunner::stop() {
    cancel_requested_.store(true, std::memory_order_release);
    std::intptr_t proc = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        proc = native_proc_;
    }
    if (proc == 0) return;
#ifdef _WIN32
    TerminateProcess(reinterpret_cast<HANDLE>(proc), 2u);
#else
    ::kill(static_cast<pid_t>(proc), SIGTERM);
#endif
}

}  // namespace kr
