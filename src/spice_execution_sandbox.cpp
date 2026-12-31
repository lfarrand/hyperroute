// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_execution_sandbox.hpp"

#include <algorithm>
#include <cerrno>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <libproc.h>
#endif
#endif

namespace kr::spice_sandbox {
namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void check(bool ok, const char* error) {
    if (!ok) throw std::runtime_error(error);
}

void charge(std::uint64_t bytes, std::uint64_t& remaining) {
    check(bytes <= model_limit && bytes <= remaining, "SPICE model or total input too large");
    remaining -= bytes;
}

void component(const fs::path& part) {
    const auto s = part.string();
    check(!s.empty() && (s == "." || (s.front() != '.' && s.back() != '.' && s.back() != ' ' &&
                                      s.find_first_of(":\\/\0", 0, 4) == s.npos)),
          "Unsafe SPICE path component");
}

#ifdef _WIN32
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
};

std::optional<std::string> read_model(const fs::path& path, std::uint64_t& remaining) {
    auto current = path.root_path();
    check(path.root_name().native().size() == 2 && path.root_name().native()[1] == L':',
          "Expected a local model root");
    std::vector<Handle> parents;
    BY_HANDLE_FILE_INFORMATION info{};
    for (const auto& part : path.relative_path()) {
        component(part);
        if (part == ".") continue;
        current /= part;
        const bool last = current == path;
        Handle file(CreateFileW(current.c_str(), last ? GENERIC_READ : FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (file.value == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
            throw std::runtime_error("Cannot open SPICE model");
        }
        check(GetFileType(file.value) == FILE_TYPE_DISK && GetFileInformationByHandle(file.value, &info) &&
                  !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                  bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != last,
              "Unsafe model file");
        parents.push_back(std::move(file)); // deny rename until the read completes
    }
    check(!parents.empty() && info.nNumberOfLinks == 1, "Linked model file");
    charge((std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow, remaining);
    std::string data(info.nFileSizeLow, '\0');
    DWORD count{};
    check(ReadFile(parents.back().value, data.data(), info.nFileSizeLow, &count, nullptr) &&
              count == info.nFileSizeLow,
          "Cannot read SPICE model");
    return data;
}
#else
struct Fd {
    int value;
    ~Fd() {
        if (value >= 0) close(value);
    }
};

std::optional<std::string> read_model(const fs::path& path, std::uint64_t& remaining) {
    Fd file{open(path.root_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    check(file.value >= 0, "Cannot open model root");
    for (const auto& part : path.relative_path()) {
        component(part);
        const int next = openat(file.value, part.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (next < 0 && errno == ENOENT) return {};
        check(next >= 0, "Cannot open model component without following links");
        close(std::exchange(file.value, next));
    }
    struct stat st{};
    check(!fstat(file.value, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1, "Unsafe model file");
    charge(static_cast<std::uint64_t>(st.st_size), remaining);
    std::string data(static_cast<std::size_t>(st.st_size), '\0');
    for (std::size_t pos = 0; pos < data.size();) {
        auto count = read(file.value, data.data() + pos, data.size() - pos);
        if (count < 0 && errno == EINTR) continue;
        check(count > 0, "Cannot read model file");
        pos += static_cast<std::size_t>(count);
    }
    return data;
}
#endif

std::string_view trim(std::string_view text) {
    auto start = text.find_first_not_of(" \t");
    if (start == text.npos) return {};
    return text.substr(start, text.find_last_not_of(" \t") - start + 1);
}

std::string lower(std::string_view text) {
    std::string s(text);
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string_view word(std::string_view& s) {
    const auto head = s.substr(0, s.find_first_of(" \t"));
    s = trim(s.substr(head.size()));
    return head;
}

bool one_of(std::string_view token, std::initializer_list<std::string_view> words) {
    return std::find(words.begin(), words.end(), token) != words.end();
}

// Flatten every reference while its bytes are pinned. The simulator sees only
// validated cards, never the model paths or unparsed continuation lines.
class Parser {
public:
    explicit Parser(const Options& o) : options(o) {}
    std::string parse(std::string_view cards) {
        check(cards.size() <= input_limit, "SPICE input too large");
        remaining -= cards.size();
        file(cards, {}, {}, 0);
        check(elements && ended, "Incomplete SPICE deck");
        return std::move(output);
    }

private:
    const Options& options;
    std::uint64_t remaining = input_limit;
    std::string output = "Checked circuit\n";
    bool control = false, ended = false, elements = false;
    unsigned references = 0;

    void include(std::string_view args, bool library, const fs::path& parent, unsigned depth) {
        check(depth < 32 && ++references <= 1024 && !args.empty(), "Invalid or recursive include");
        std::string_view name;
        if (args.front() == '"' || args.front() == '\'') {
            auto end = args.find(args.front(), 1);
            check(end != args.npos, "Unterminated model path");
            name = args.substr(1, end - 1);
            args = trim(args.substr(end + 1));
        } else
            name = word(args);
        check(!name.empty() && name.size() <= 1024 && name.front() != '/' &&
                  name.find_first_of(":\\*?\"<>|") == name.npos && (library || args.empty()) &&
                  args.find_first_of(" \t") == args.npos,
              "Unsafe model path or section");
        fs::path relative(name);
        for (const auto& part : relative)
            component(part);
        auto load = [&](const fs::path& root) {
            check(root.is_absolute(), "Model roots must be absolute");
            for (const auto& part : root.relative_path())
                if (!part.empty()) component(part);
            const auto candidate = (root / relative).lexically_normal();
            auto data = read_model(candidate, remaining);
            if (!data) return false;
            file(*data, candidate.parent_path(), lower(args), depth + 1);
            return true;
        };
        if (!parent.empty() && load(parent)) return;
        for (const auto& root : options.roots)
            if (load(root)) return;
        throw std::runtime_error("Model not found in allowed roots");
    }

    void card(std::string_view line, const fs::path& parent, unsigned depth, bool emit) {
        auto args = line;
        const auto op = lower(word(args));
        check(!ended && !op.empty(), "Unexpected card after end");
        if (!control && (op == ".include" || op == ".lib")) {
            check(emit, "Include in unselected section");
            include(args, op == ".lib", parent, depth);
            return;
        }
        constexpr auto safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.,()+-= \t";
        check(line.find_first_not_of(safe) == line.npos && lower(line).find("filesource") == line.npos,
              "Unsafe SPICE card");
        if (control) {
            if (op == ".endc" && args.empty())
                control = false;
            else
                check((one_of(op, {"run", "op", "quit"}) && args.empty()) ||
                          (op == "print" && !args.empty() && args.find_first_of("=+-") == args.npos),
                      "Forbidden SPICE control command");
        } else if (op == ".control") {
            check(!depth && args.empty(), "Invalid control block");
            control = true;
        } else if (op == ".end") {
            check(!depth && args.empty(), "Invalid end");
            ended = true;
        } else if (op.front() == '.') {
            const bool model = one_of(op, {".model", ".subckt", ".ends", ".param", ".global"});
            check(model || (!depth && one_of(op, {".op", ".tran", ".dc", ".ac", ".print", ".temp", ".title"})),
                  "Forbidden SPICE directive");
        } else {
            check(std::string_view("rclviegfhqmdxjk").find(op.front()) != op.npos && !args.empty(),
                  "Unsupported SPICE element");
            if (emit) elements = true;
        }
        if (emit) {
            output.append(line).push_back('\n');
            check(output.size() <= input_limit, "Expanded SPICE deck too large");
        }
    }

    void file(std::string_view data, const fs::path& parent, const std::string& section, unsigned depth) {
        std::string pending, active;
        bool found = false;
        auto flush = [&] {
            if (pending.empty()) return;
            std::string_view args = pending;
            const auto op = lower(word(args));
            if (!section.empty() && op == ".lib" && !args.empty() && args.find_first_of(" \t") == args.npos) {
                check(active.empty(), "Nested library section");
                active = lower(args);
                if (active == section) {
                    check(!found, "Duplicate library section");
                    found = true;
                }
            } else if (op == ".endl") {
                check(!active.empty() && (args.empty() || lower(args) == active), "Invalid library end");
                active.clear();
            } else
                card(pending, parent, depth, active == section);
            pending.clear();
        };
        while (!data.empty()) {
            auto end = data.find('\n');
            auto line = data.substr(0, end);
            data.remove_prefix(line.size() + (end != data.npos));
            if (line.ends_with('\r')) line.remove_suffix(1);
            check(line.size() <= 65536 &&
                      std::all_of(line.begin(), line.end(),
                                  [](unsigned char c) { return (c >= 32 && c < 127) || c == '\t'; }),
                  "Invalid SPICE text");
            line = trim(line);
            if (line.empty() || line.front() == '*') continue;
            // Separators in control mode can start another command. Reject
            // them before discarding ordinary netlist comments.
            if (control || lower(std::string_view(pending).substr(0, 8)) == ".control" ||
                lower(line.substr(0, 8)) == ".control")
                check(line.find_first_of(";$") == line.npos, "Unsafe control separator");
            line = trim(line.substr(0, line.find_first_of(";$")));
            if (line.empty()) continue;
            if (line.front() == '+') {
                check(!pending.empty(), "Orphan continuation");
                pending += ' ';
                pending += trim(line.substr(1));
                check(pending.size() <= 65536, "Card too long");
            } else {
                flush();
                pending = line;
            }
        }
        flush();
        check(!control && active.empty() && (section.empty() || found), "Unclosed block or missing section");
    }
};

#ifdef _WIN32
Result launch(const fs::path& exe, const fs::path& dir, const Options& options) {
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_JOB_MEMORY |
                                              JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                              JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = limits.JobMemoryLimit = static_cast<SIZE_T>(options.memory_bytes);
    check(job.value &&
              SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
          "Cannot set SPICE job limits");
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION process{};
    std::wstring args = L"\"" + exe.wstring() + L"\" -n -b -o log -r raw deck";
    check(CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                         nullptr, dir.c_str(), &start, &process) != 0,
          "Cannot start SPICE process");
    Handle child(process.hProcess), thread(process.hThread);
    if (!AssignProcessToJobObject(job.value, child.value) || ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(child.value, 126);
        throw std::runtime_error("Cannot contain SPICE process");
    }
    const DWORD waited = WaitForSingleObject(child.value, static_cast<DWORD>(options.timeout.count()));
    if (waited == WAIT_TIMEOUT) {
        check(TerminateJobObject(job.value, 124) && WaitForSingleObject(child.value, INFINITE) == WAIT_OBJECT_0,
              "Cannot stop timed out job");
        return {124, true, false};
    }
    DWORD code{};
    check(waited == WAIT_OBJECT_0 && GetExitCodeProcess(child.value, &code), "Cannot wait for SPICE job");
    return {static_cast<int>(code), false, false};
}
#else
Result launch(const fs::path& exe, const fs::path& dir, const Options& options) {
    const auto deadline = std::chrono::steady_clock::now() + options.timeout;
#ifdef __APPLE__
    const auto max_fd = sysconf(_SC_OPEN_MAX);
    check(max_fd > 0, "Cannot determine descriptor limit");
#endif
    const auto pid = fork();
    check(pid >= 0, "Cannot fork SPICE child");
    if (pid == 0) {
        if (setpgid(0, 0) || chdir(dir.c_str())) _exit(126);
        const int null_fd = open("/dev/null", O_RDWR);
        if (null_fd < 0 || dup2(null_fd, 0) < 0 || dup2(null_fd, 1) < 0 || dup2(null_fd, 2) < 0) _exit(126);
#ifdef __linux__
        const rlimit limit{options.memory_bytes, options.memory_bytes};
        if (setrlimit(RLIMIT_DATA, &limit) || setrlimit(RLIMIT_AS, &limit) ||
            prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || syscall(SYS_close_range, 3U, ~0U, 0U))
            _exit(126);
#elif defined(__APPLE__)
        for (int fd = 3; fd < max_fd; ++fd)
            close(fd);
#else
        _exit(126);
#endif
        char locale[] = "LC_ALL=C", home[] = "HOME=.";
        char* env[] = {locale, home, nullptr};
        execle(exe.c_str(), exe.c_str(), "-n", "-b", "-o", "log", "-r", "raw", "deck",
               static_cast<char*>(nullptr), env);
        _exit(127);
    }
#ifdef __APPLE__
    bool missed_sample = false;
#endif
    for (;;) {
        int status{};
        const auto done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            check(!WIFEXITED(status) || (WEXITSTATUS(status) != 126 && WEXITSTATUS(status) != 127),
                  "Cannot isolate or execute SPICE child");
            return {WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status), false, false};
        }
        if (done < 0 && errno == EINTR) continue;
        check(done == 0, "Cannot wait for SPICE child");
        bool exceeded = false, missing = false;
#ifdef __APPLE__
        struct proc_taskinfo info{};
        missing = proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &info, sizeof(info)) != sizeof(info);
        exceeded = info.pti_resident_size > options.memory_bytes;
        // A child may exit between waitpid and the RSS query. Check for
        // exit again before treating a missing sample as a monitor failure.
        if (missing && !missed_sample) {
            missed_sample = true;
            continue;
        }
        missed_sample = false;
#endif
        const bool expired = std::chrono::steady_clock::now() >= deadline;
        if (expired || exceeded || missing) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0)
                check(errno == EINTR, "Cannot reap SPICE child");
            check(!missing, "Cannot monitor SPICE memory");
            return {124, expired, exceeded};
        }
        std::this_thread::sleep_for(2ms);
    }
}
#endif
} // namespace

std::string sanitize(std::string_view cards, const Options& options) {
    return Parser(options).parse(cards);
}

Result run(const fs::path& executable, const fs::path& directory, std::string_view cards,
           const Options& options) {
    check(options.memory_bytes && options.memory_bytes <= memory_limit && options.timeout > 0ms &&
              options.timeout <= 24h,
          "Invalid process limits");
    check(executable.is_absolute() && fs::is_regular_file(executable) && directory.is_absolute(),
          "Expected absolute SPICE paths");
    const auto deck = sanitize(cards, options);
    check(fs::create_directory(directory), "SPICE workspace must be fresh");
#ifndef _WIN32
    fs::permissions(directory, fs::perms::owner_all);
#endif
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(directory / "deck", std::ios::binary);
    out.write(deck.data(), static_cast<std::streamsize>(deck.size()));
    out.close();
    return launch(executable, directory, options);
}

} // namespace kr::spice_sandbox
