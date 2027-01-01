// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_runner.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <type_traits>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace kr {

namespace {

constexpr std::size_t kMaxLogLines = 4000;
constexpr std::size_t kMaxLineBytes = 16 * 1024;
constexpr std::size_t kMaxLogBytes = 1024 * 1024;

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

fs::path current_executable() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (!n) return {};
        if (n < buf.size()) return buf.substr(0, n);
        buf.resize(buf.size() * 2);
    }
}

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

void check(BOOL ok, const char* operation) {
    if (!ok) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}

struct Child {
    Handle job{nullptr, CloseHandle};
    Handle process{nullptr, CloseHandle};
    Handle output{nullptr, CloseHandle};
    bool terminating = false;

    void spawn(const std::string& binary, const std::vector<std::string>& args, const std::string& cwd) {
        // CreateProcessW does not search PATH with an explicit application name.
        const auto application = gui_resolve_command(gui_path(binary));
        check(!application.empty(), "SearchPathW");
        std::wstring command = quote_win_arg(application.native());
        for (const auto& arg : args) command += L" " + quote_win_arg(gui_path(arg).native());
        const auto directory = gui_path(cwd);

        SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE rd{}, wr{};
        check(CreatePipe(&rd, &wr, &sa, 0), "CreatePipe(output)");
        output.reset(rd);
        Handle writer(wr, CloseHandle);
        check(SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0), "SetHandleInformation");
        check(CreatePipe(&rd, &wr, &sa, 0), "CreatePipe(input)");
        Handle input(rd, CloseHandle);
        CloseHandle(wr);  // No interactive input. The child reads EOF.

        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<unsigned char> storage(bytes);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        check(InitializeProcThreadAttributeList(list, 1, 0, &bytes), "InitializeProcThreadAttributeList");
        const std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)>
            attributes(list, DeleteProcThreadAttributeList);
        HANDLE handles[] = {input.get(), writer.get()};
        check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                        sizeof(handles), nullptr, nullptr), "UpdateProcThreadAttribute");
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = input.get();
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = writer.get();
        si.lpAttributeList = list;

        job.reset(CreateJobObjectW(nullptr, nullptr));
        check(job != nullptr, "CreateJobObjectW");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
              "SetInformationJobObject");
        PROCESS_INFORMATION pi{};
        check(CreateProcessW(application.c_str(), command.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                             nullptr, cwd.empty() ? nullptr : directory.c_str(), &si.StartupInfo, &pi),
              "CreateProcessW");
        process.reset(pi.hProcess);
        Handle thread(pi.hThread, CloseHandle);
        if (!AssignProcessToJobObject(job.get(), process.get()) || ResumeThread(thread.get()) == DWORD(-1)) {
            const DWORD error = GetLastError();
            TerminateProcess(process.get(), 1);
            WaitForSingleObject(process.get(), INFINITE);
            throw std::system_error(static_cast<int>(error), std::system_category(), "Assign or resume child");
        }
    }

    std::size_t read(char* buf, std::size_t size, bool& eof) const {
        DWORD available = 0;
        if (!PeekNamedPipe(output.get(), nullptr, 0, nullptr, &available, nullptr)) {
            if (GetLastError() != ERROR_BROKEN_PIPE) check(FALSE, "PeekNamedPipe");
            eof = true;
            return 0;
        }
        if (!available) return 0;
        DWORD got = 0;
        if (!ReadFile(output.get(), buf, std::min(available, static_cast<DWORD>(size)), &got, nullptr)) {
            if (GetLastError() != ERROR_BROKEN_PIPE) check(FALSE, "ReadFile");
            eof = true;
            return 0;
        }
        return got;
    }

    bool poll(bool cancel, int& code) {
        const DWORD result = WaitForSingleObject(process.get(), 0);
        check(result == WAIT_OBJECT_0 || result == WAIT_TIMEOUT, "WaitForSingleObject");
        if (!terminating && (cancel || result == WAIT_OBJECT_0)) {
            check(TerminateJobObject(job.get(), 2), "TerminateJobObject");
            terminating = true;
        }
        if (result == WAIT_TIMEOUT) return false;
        // Termination is asynchronous. A descendant can close stdout and
        // still own other resources after the launcher exits.
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        check(QueryInformationJobObject(job.get(), JobObjectBasicAccountingInformation,
                                        &accounting, sizeof(accounting), nullptr), "QueryInformationJobObject");
        if (accounting.ActiveProcesses != 0) return false;
        job.reset();
        DWORD exit_code{};
        check(GetExitCodeProcess(process.get(), &exit_code), "GetExitCodeProcess");
        code = static_cast<int>(exit_code);
        return true;
    }
};
#else
fs::path current_executable() {
#ifdef __APPLE__
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buf(size);
    if (!size || _NSGetExecutablePath(buf.data(), &size) != 0) return {};
    std::error_code ec;
    const auto path = fs::weakly_canonical(buf.data(), ec);
    return ec ? fs::path(buf.data()) : path;
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#endif
}

void check(int error, const char* operation) {
    if (error) throw std::system_error(error, std::generic_category(), operation);
}

struct Child {
    int pipe[2]{-1, -1};
    pid_t pid = -1;
    std::chrono::steady_clock::time_point deadline{};

    ~Child() {
        if (pid > 0) {
            ::kill(-pid, SIGKILL);
            while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
        for (int fd : pipe) if (fd >= 0) ::close(fd);
    }

    void spawn(const std::string& binary, const std::vector<std::string>& args, const std::string& cwd) {
        std::vector<char*> argv{const_cast<char*>(binary.c_str())};
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
#ifdef __linux__
        if (::pipe2(pipe, O_CLOEXEC) < 0) check(errno, "pipe2");
#else
        if (::pipe(pipe) < 0) check(errno, "pipe");
        for (int fd : pipe) if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) check(errno, "FD_CLOEXEC");
#endif
        // A GUI can start with one or more standard descriptors closed.
        for (int& fd : pipe) {
            if (fd > STDERR_FILENO) continue;
            const int copy = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
            if (copy < 0) check(errno, "F_DUPFD_CLOEXEC");
            ::close(fd);
            fd = copy;
        }
        if (fcntl(pipe[0], F_SETFL, O_NONBLOCK) < 0) check(errno, "O_NONBLOCK");

        posix_spawn_file_actions_t io;
        check(posix_spawn_file_actions_init(&io), "spawn file actions");
        struct ActionsGuard {
            posix_spawn_file_actions_t& actions;
            ~ActionsGuard() { posix_spawn_file_actions_destroy(&actions); }
        } actions_guard{io};
        posix_spawnattr_t attr;
        check(posix_spawnattr_init(&attr), "spawn attributes");
        struct AttrGuard {
            posix_spawnattr_t& attributes;
            ~AttrGuard() { posix_spawnattr_destroy(&attributes); }
        } attr_guard{attr};
        short flags = POSIX_SPAWN_SETPGROUP;
#ifdef __APPLE__
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        check(posix_spawnattr_setflags(&attr, flags), "spawn flags");
        check(posix_spawnattr_setpgroup(&attr, 0), "spawn process group");
        if (!cwd.empty()) {
#if defined(__APPLE__) && __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 260000
            check(posix_spawn_file_actions_addchdir(&io, cwd.c_str()), "spawn chdir");
#elif defined(__APPLE__)
            if (__builtin_available(macOS 10.15, *)) {
                check(posix_spawn_file_actions_addchdir_np(&io, cwd.c_str()), "spawn chdir");
            } else {
                check(ENOTSUP, "spawn chdir");
            }
#elif defined(__GLIBC__) && (__GLIBC__ == 2 && __GLIBC_MINOR__ < 29)
            check(ENOTSUP, "spawn chdir");
#else
            check(posix_spawn_file_actions_addchdir_np(&io, cwd.c_str()), "spawn chdir");
#endif
        }
        check(posix_spawn_file_actions_addopen(&io, STDIN_FILENO, "/dev/null", O_RDONLY, 0), "spawn stdin");
        for (int fd : {STDOUT_FILENO, STDERR_FILENO})
            check(posix_spawn_file_actions_adddup2(&io, pipe[1], fd), "spawn output");
        for (int fd : pipe) check(posix_spawn_file_actions_addclose(&io, fd), "spawn close");
        pid_t child{};
        check(posix_spawnp(&child, binary.c_str(), &io, &attr, argv.data(), environ), "posix_spawnp");
        pid = child;
        ::close(pipe[1]);
        pipe[1] = -1;
    }

    std::size_t read(char* buf, std::size_t size, bool& eof) const {
        const auto n = ::read(pipe[0], buf, size);
        eof = n == 0;
        if (n >= 0) return static_cast<std::size_t>(n);
        if (errno != EINTR && errno != EAGAIN) check(errno, "read");
        return 0;
    }

    bool poll(bool cancel, int& code) {
        using namespace std::chrono;
        if (cancel && deadline == steady_clock::time_point{}) {
            ::kill(-pid, SIGTERM);
            deadline = steady_clock::now() + milliseconds(250);
        }
        // Do not reap until the last group signal. This pins the group ID even
        // if the leader exits first and a descendant ignores SIGTERM.
        siginfo_t info{};
        if (::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) < 0) {
            if (errno == EINTR) return false;
            if (errno == ECHILD) pid = -1;
            check(errno, "waitid");
        }
        if (cancel && steady_clock::now() < deadline) return false;
        if (!info.si_pid && !cancel) return false;
        ::kill(-pid, SIGKILL);
        int status{};
        while (::waitpid(pid, &status, 0) < 0) {
            if (errno == EINTR) continue;
            if (errno == ECHILD) pid = -1;
            check(errno, "waitpid");
        }
        pid = -1;
        code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        return true;
    }
};
#endif

// Own only the directory that this invocation created. The worker releases
// it after the process tree exits, including cancellation and failed starts.
struct JobFiles {
    fs::path dir;
    fs::path result, staged, destination;
    std::optional<std::string> id;
    std::optional<std::int64_t> revision;

    ~JobFiles() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }

    void create(const fs::path& root) {
#ifdef _WIN32
        const auto path = root / ("kr-job-" + std::to_string(std::random_device{}()));
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        check(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                  L"D:P(A;OICI;FA;;;OW)", SDDL_REVISION_1, &descriptor, nullptr), "Job directory permissions");
        const std::unique_ptr<void, decltype(&LocalFree)> owner(descriptor, LocalFree);
        SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
        check(CreateDirectoryW(path.c_str(), &sa), "Create job directory");
        dir = path;
#else
        auto pattern = (root / "kr-job-XXXXXX").string();
        if (!mkdtemp(pattern.data())) check(errno, "Create job directory");
        dir = pattern;
#endif
    }

    void expect(const JobRequest& request, fs::path base) {
        if (!request.result_path) return;
        if (request.working_dir) base /= gui_path(*request.working_dir);
        result = base / gui_path(*request.result_path);
        if (fs::exists(result)) throw std::invalid_argument("result_path must name a new file");
        id = request.request_id;
        revision = request.revision;
    }

    // Keep the staging directory on the destination volume. Never replace a
    // file, even if another instance publishes between selection and commit.
    void publish() const {
        if (staged.empty()) return;
#ifdef _WIN32
        check(MoveFileW(staged.c_str(), destination.c_str()), "Publish routed board");
#else
        detail::publish_routed_board(staged, destination);
#endif
    }

    std::vector<std::string> prepare(JobRequest& request, bool quick_route) {
        if (quick_route) {
            const auto& args = request.args;
            if (args.size() < 4 || !((args[0] == "--input" && args[2] == "--output") ||
                                     (args[0] == "--pcb-in" && args[2] == "--pcb-out")) ||
                args[3].empty())
                throw std::invalid_argument("Quick Start requires an input and an output path.");
            destination = fs::absolute(gui_path(args[3]));
            create(destination.parent_path());
            // User-selected output names must never alias the job's JSON files.
            fs::create_directory(dir / "output");
            staged = dir / "output" / destination.filename();
            request.args[3] = gui_path_text(staged);
        } else {
            create(fs::absolute(fs::temp_directory_path()));
        }
        if (!request.result_path) request.result_path = gui_path_text(dir / "result.json");
        expect(request, fs::current_path());
        const auto path = dir / "request.json";
        std::ofstream stream(path, std::ios::binary);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        stream << serialize_job_request(request);
        stream.close();
        return {"--job-file", gui_path_text(path)};
    }

    JobResult read(int code) const {
        auto job = parse_job_result(read_job_file(result));
        if (job.exit_code != code || job.request_id != id || job.revision != revision)
            throw std::runtime_error("Job result does not match the request or process exit code");
        return job;
    }
};

}  // namespace

#ifndef _WIN32
void detail::publish_routed_board(const fs::path& staged, const fs::path& destination, LinkBoard& link) {
    std::error_code ec;
    link(staged, destination, ec);
    if (!ec) return;
    if (ec != std::errc::operation_not_permitted && ec != std::errc::operation_not_supported &&
        ec != std::errc::not_supported && ec != std::errc::cross_device_link &&
        ec != std::errc::function_not_supported)
        throw fs::filesystem_error("Cannot link the routed board", staged, destination, ec);

    // The x flag creates the destination exclusively. Readers can see the file during the copy.
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> input(std::fopen(staged.c_str(), "rb"), std::fclose);
    if (!input) throw fs::filesystem_error("Cannot open the staged board", staged, {errno, std::generic_category()});
    auto* output = std::fopen(destination.c_str(), "wbx");
    if (!output)
        throw fs::filesystem_error("Cannot create the routed board", destination, {errno, std::generic_category()});

    ec.clear();
    char buffer[64 * 1024];
    for (;;) {
        const auto count = std::fread(buffer, 1, sizeof buffer, input.get());
        if (std::ferror(input.get()) || std::fwrite(buffer, 1, count, output) != count || std::ferror(output)) {
            ec = {errno ? errno : EIO, std::generic_category()};
            break;
        }
        if (count < sizeof buffer) break;
    }
    if (std::fclose(output) != 0 && !ec) ec = {errno, std::generic_category()};
    if (ec) {
        std::error_code ignored;
        fs::remove(destination, ignored);
        throw fs::filesystem_error("Cannot copy the routed board", staged, destination, ec);
    }
}
#endif

fs::path gui_application_dir() { return current_executable().parent_path(); }

fs::path gui_resolve_command(const fs::path& command) {
    if (command.empty() || command.has_parent_path()) return command;
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    const DWORD n = SearchPathW(nullptr, command.c_str(), L".exe", static_cast<DWORD>(path.size()), path.data(), nullptr);
    if (n && n < path.size()) return path.substr(0, n);
#else
    const auto* env = std::getenv("PATH");
    if (!env) return {};
    std::string_view paths(env);
    for (;;) {
        const auto end = paths.find(':');
        const auto candidate = fs::path(paths.substr(0, end)) / command;
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec) && ::access(candidate.c_str(), X_OK) == 0)
            return fs::absolute(candidate);
        if (end == paths.npos) break;
        paths.remove_prefix(end + 1);
    }
#endif
    return {};
}

fs::path gui_sibling_binary(const fs::path& executable) {
#ifdef _WIN32
    return executable.parent_path() / "hyperroute.exe";
#else
    return executable.parent_path() / "hyperroute";
#endif
}

std::string gui_find_hyperroute_binary(const std::string& preferred_path) {
    std::error_code ec;
    if (!preferred_path.empty() && fs::is_regular_file(gui_path(preferred_path), ec)) return preferred_path;
#ifdef _WIN32
    if (const auto* env = _wgetenv(L"HYPERROUTE"); env && fs::is_regular_file(env, ec))
        return gui_path_text(env);
#else
    if (const auto* env = std::getenv("HYPERROUTE"); env && fs::is_regular_file(env, ec)) return env;
#endif
    const auto sibling = gui_sibling_binary(current_executable());
    if (fs::is_regular_file(sibling, ec)) return gui_path_text(sibling);
#ifdef __APPLE__
    // CMake puts the CLI beside the .app in a build, and in bin/ on install.
    const auto macos = sibling.parent_path();
    if (macos.filename() == "MacOS" && macos.parent_path().filename() == "Contents") {
        const auto root = macos.parent_path().parent_path().parent_path();
        for (const auto& dir : {root, root / "bin"}) {
            const auto candidate = dir / sibling.filename();
            if (fs::is_regular_file(candidate, ec)) return gui_path_text(candidate);
        }
    }
#endif
    const auto local = fs::current_path(ec) / sibling.filename();
    if (!ec && fs::is_regular_file(local, ec)) return gui_path_text(local);
    return gui_path_text(sibling.filename());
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

void GuiProcessRunner::reset_log() {
    lines_.clear();
    log_bytes_ = 0;
    line_open_ = truncated_ = false;
    live_viewer_url_.clear();
}

void GuiProcessRunner::clear_log() {
    std::lock_guard lock(mu_);
    reset_log();
    if (!is_running()) {
        status_ = GuiRunStatus::Idle;
        exit_code_ = 0;
        final_elapsed_s_ = 0.0;
        status_detail_.clear();
        job_result_.reset();
        binary_.clear();
        route_input_.clear();
        published_output_.clear();
        launch_args_.clear();
        executed_args_.clear();
    }
}

GuiRunSnapshot GuiProcessRunner::snapshot() const {
    std::lock_guard lock(mu_);
    GuiRunSnapshot snap;
    snap.status = status_;
    snap.exit_code = exit_code_;
    snap.live_viewer_url = live_viewer_url_;
    snap.status_detail = status_detail_;
    snap.job_result = job_result_;
    snap.binary = binary_;
    snap.executed_args = executed_args_;
    snap.launch_args = launch_args_;
    snap.route_input = route_input_;
    snap.published_output = published_output_;
    snap.lines.assign(lines_.begin(), lines_.end());
    snap.elapsed_s = status_ == GuiRunStatus::Running
        ? std::chrono::duration<double>(std::chrono::steady_clock::now() - started_at_).count()
        : final_elapsed_s_;
    return snap;
}

void GuiProcessRunner::finish_line() {
    if (line_open_ && !truncated_) maybe_detect_live_url(lines_.back(), live_viewer_url_);
    line_open_ = truncated_ = false;
}

void GuiProcessRunner::append_text(const char* data, std::size_t len) {
    std::lock_guard lock(mu_);
    for (std::size_t i = 0; i < len; ++i) {
        const char ch = data[i];
        if (ch == '\r') continue;
        // The unfinished line counts towards both limits, even before EOF.
        if (!line_open_) {
            lines_.emplace_back();
            line_open_ = true;
        }
        auto& line = lines_.back();
        if (ch == '\n') {
            finish_line();
        } else if (line.size() < kMaxLineBytes) {
            line.push_back(ch);
            ++log_bytes_;
        } else if (!truncated_) {
            constexpr std::string_view marker = " [truncated]";
            auto end = line.size() - marker.size();
            while (end && (static_cast<unsigned char>(line[end]) & 0xc0) == 0x80) --end;
            log_bytes_ -= line.size() - end - marker.size();
            line.replace(end, std::string::npos, marker);
            truncated_ = true;
        }
        while (lines_.size() > kMaxLogLines || log_bytes_ > kMaxLogBytes) {
            log_bytes_ -= lines_.front().size();
            lines_.pop_front();
        }
    }
}

bool GuiProcessRunner::start(const std::string& binary,
                             const std::vector<std::string>& args,
                             const std::string& working_dir) {
    // This runner also launches unrelated tools. Only HyperRoute understands
    // the job envelope. Include quoting overhead in the conservative estimate.
    const auto name = gui_path(binary).filename();
    if ((name == "hyperroute" || name == "hyperroute.exe") && !args.empty() && args.front() != "--job-file") {
        std::size_t bytes = binary.size() + 2;
        for (const auto& arg : args) bytes += arg.size() + 3 + std::count(arg.begin(), arg.end(), '"');
        if (bytes > 8192) {
            JobRequest job;
            job.args = args;
            if (!working_dir.empty()) job.working_dir = working_dir;
            return start_job(binary, job);
        }
    }
    return launch(binary, args, working_dir, nullptr);
}

bool GuiProcessRunner::start_job(const std::string& binary, const JobRequest& request, bool quick_route) {
    return launch(binary, request.args, {}, &request, quick_route);
}

bool GuiProcessRunner::launch(const std::string& binary, const std::vector<std::string>& args,
                              const std::string& working_dir, const JobRequest* request, bool quick_route) {
    if (is_running()) return false;
    join_worker();
    {
        std::lock_guard lock(mu_);
        reset_log();
        status_detail_.clear();
        job_result_.reset();
        exit_code_ = 0;
        final_elapsed_s_ = 0.0;
        binary_ = binary;
        executed_args_ = args;
        launch_args_ = args;
        published_output_.clear();
        route_input_ = args.size() > 1 && (args[0] == "--pcb-in" || args[0] == "--input") ? args[1] : "";
        started_at_ = std::chrono::steady_clock::now();
        status_ = GuiRunStatus::Running;
        cancel_requested_ = false;
        running_ = true;
    }
    try {
        auto gate = reserve ? reserve(args) : Gate{};
        if (gate && working_dir.empty() && !fs::is_regular_file(gui_resolve_command(gui_path(binary))))
            throw std::runtime_error("Cannot find the router executable.");
        auto child = std::make_unique<Child>();
        auto files = std::make_unique<JobFiles>();
        if (request) {
            auto job = *request;
            const auto command = files->prepare(job, quick_route);
            {
                std::lock_guard lock(mu_);
                executed_args_ = job.args;
                launch_args_ = command;
            }
            if (!gate) child->spawn(binary, command, working_dir);
        } else {
            if (args.size() == 2 && args.front() == "--job-file") {
                const auto base = working_dir.empty() ? fs::current_path() : fs::absolute(gui_path(working_dir));
                files->expect(parse_job_request(read_job_file(base / gui_path(args.back()))), base);
            }
            if (!gate) child->spawn(binary, args, working_dir);
        }
        // One thread owns the native resources. stop() can never signal a
        // recycled process ID or handle, or block the GUI during escalation.
        worker_ = std::thread([this, binary, working_dir, gate = std::move(gate),
                               files = std::move(files), child = std::move(child)]() mutable {
            if (gate) {
                try {
                    gate();
                    if (cancel_requested_) {
                        std::lock_guard lock(mu_);
                        status_ = GuiRunStatus::Cancelled;
                        running_ = false;
                        return;
                    }
                    child->spawn(binary, launch_args_, working_dir);
                } catch (const std::exception& e) {
                    std::lock_guard lock(mu_);
                    status_ = GuiRunStatus::SpawnFailed;
                    status_detail_ = e.what();
                    exit_code_ = 1;
                    running_ = false;
                    return;
                }
            }
            int code = 0;
            bool cancelled = false;
            std::string error;
            try {
                using namespace std::chrono;
                char buf[8192];
                bool done = false;
                bool eof = false;
                steady_clock::time_point drain_deadline{};
                while (!done || !eof) {
                    // A stop request during the final drain cannot cancel a completed run.
                    if (!done) {
                        cancelled = cancel_requested_.load();
                        done = child->poll(cancelled, code);
                        if (done) drain_deadline = steady_clock::now() + seconds(5);
                    }
                    if (done && steady_clock::now() >= drain_deadline)
                        throw std::system_error(std::make_error_code(std::errc::timed_out), "Drain child output");
                    const auto n = eof ? 0 : child->read(buf, sizeof(buf), eof);
                    if (n) append_text(buf, n);
                    else if (!done || !eof) std::this_thread::sleep_for(milliseconds(10));
                }
            } catch (const std::system_error& e) {
                code = 1;
                error = e.what();
                append_text(error.data(), error.size());
            }
            child.reset();
            std::optional<JobResult> result;
            if (!cancelled && error.empty() && !files->result.empty()) {
                try {
                    result = files->read(code);
                } catch (const std::exception& e) {
                    error = std::string("Invalid job result: ") + e.what();
                    if (!code) code = kExitError;
                    append_text(error.data(), error.size());
                }
            }
            std::string published;
            if (!cancelled && code == 0 && result && result->status == JobStatus::Ok && !files->staged.empty()) {
                try {
                    published = gui_path_text(files->destination);
                    files->publish();
                } catch (const std::exception& e) {
                    published.clear();
                    error = std::string("Cannot publish routed output: ") + e.what();
                    code = kExitError;
                    append_text(error.data(), error.size());
                }
            }
            files.reset();
            std::lock_guard lock(mu_);
            published_output_ = std::move(published);
            job_result_ = std::move(result);
            finish_line();
            final_elapsed_s_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_at_).count();
            exit_code_ = code;
            status_ = cancelled ? GuiRunStatus::Cancelled : GuiRunStatus::Finished;
            if (!error.empty()) status_detail_ = error;
            else if (code && status_ == GuiRunStatus::Finished)
                status_detail_ = lines_.empty() ? "Exited with code " + std::to_string(code) : lines_.back();
            running_ = false;
        });
        return true;
    } catch (const std::exception& e) {
        const std::string error = "Cannot start '" + binary + "': " + e.what();
        append_text(error.data(), error.size());
        std::lock_guard lock(mu_);
        finish_line();
        status_ = GuiRunStatus::SpawnFailed;
        status_detail_ = error;
        exit_code_ = 1;
        running_ = false;
        return false;
    }
}

void GuiProcessRunner::stop() {
    cancel_requested_ = true;
}

}  // namespace kr
