// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_worker_client.hpp"
#include "kr/input_sha256.hpp"
#include "kr/worker_frame.hpp"

#include <condition_variable>
#include <fstream>
#include <future>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <userenv.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/mman.h>
#endif
#endif

namespace kr::ai {
namespace {

namespace fs = std::filesystem;
using worker::Clock;
using worker::Pipe;
using namespace std::chrono_literals;

void require(bool ok) {
    if (!ok) throw std::runtime_error("Offline worker unavailable");
}

void local(const fs::path& path) {
    const auto& s = path.native();
    require(path.is_absolute() && s.find(fs::path::value_type{}) == s.npos &&
            !(s.size() >= 2 && (s[0] == '/' || s[0] == '\\') && (s[1] == '/' || s[1] == '\\')));
#ifdef _WIN32
    require(GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED);
#endif
}

fs::path external(const Artifact& file, const fs::path& root) {
    local(file.path);
    require(digest(file.sha256) && !fs::is_symlink(file.path));
    const auto path = fs::canonical(file.path);
    local(path);
    require(fs::is_regular_file(path) && fs::hard_link_count(path) == 1);
    for (auto parent = path.parent_path();; parent = parent.parent_path()) {
        require(!fs::equivalent(parent, root));
        if (parent == parent.root_path()) break;
    }
    return path;
}

std::string verified(const fs::path& path, const std::string& hash, std::size_t limit) {
    const auto size = fs::file_size(path);
    require(size && size <= limit);
    std::string data(static_cast<std::size_t>(size), '\0');
    std::ifstream stream(path, std::ios::binary);
    require(stream.read(data.data(), static_cast<std::streamsize>(size)) &&
            stream.peek() == std::char_traits<char>::eof() && input_sha256(data) == hash);
    return data;
}

#ifdef _WIN32
constexpr Pipe invalid = nullptr;
#else
constexpr Pipe invalid = -1;
#endif

struct Endpoint {
    Pipe value = invalid;
    Endpoint() = default;
    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;
    ~Endpoint() { close(); }
    void close() {
        if (value == invalid) return;
#ifdef _WIN32
        CloseHandle(value);
#else
        ::close(value);
#endif
        value = invalid;
    }
};

// Keep the lease in the host. The kernel drops it even on abnormal exit.
// This also excludes an owner in another interpreter or editor process.
void reserve(Endpoint& lease, const Project& project) {
#ifdef _WIN32
    const auto dir_utf8 = fs::canonical(project.directory).u8string();
    const auto key = input_sha256(
        project.scope.project + ":" + std::string(reinterpret_cast<const char*>(dir_utf8.data()), dir_utf8.size()));
    const auto name = L"Local\\HyperRouteAI-" + std::wstring(key.begin(), key.end());
    lease.value = CreateMutexW(nullptr, FALSE, name.c_str());
    require(lease.value && GetLastError() != ERROR_ALREADY_EXISTS);
#else
    lease.value = ::open(project.directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(lease.value >= 0 && flock(lease.value, LOCK_EX | LOCK_NB) == 0);
#endif
}

void make_pipe(Endpoint& reader, Endpoint& writer) {
#ifdef _WIN32
    require(CreatePipe(&reader.value, &writer.value, nullptr, 0));
#else
    int ends[2]{};
#ifdef __linux__
    require(pipe2(ends, O_CLOEXEC) == 0);
#else
    require(pipe(ends) == 0);
#endif
    reader.value = ends[0];
    writer.value = ends[1];
    for (auto* end : {&reader, &writer}) {
        if (end->value < 4) {
            const auto copy = fcntl(end->value, F_DUPFD_CLOEXEC, 4);
            require(copy >= 0);
            end->close();
            end->value = copy;
        }
        require(fcntl(end->value, F_SETFD, FD_CLOEXEC) == 0);
    }
#endif
}

constexpr std::size_t binary_limit = 64 * 1024 * 1024;

struct Child {
    Endpoint requests, replies;
#ifdef _WIN32
    Endpoint job, process;
    DWORD pid{};
    void launch(const fs::path& path, const std::string& hash) {
        // Deny writes and replacement from the hash check through process creation.
        Endpoint image;
        image.value = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(image.value != INVALID_HANDLE_VALUE);
        verified(path, hash, binary_limit);
        Endpoint input, output;
        make_pipe(input, requests);
        make_pipe(replies, output);
        HANDLE handles[]{input.value, output.value};
        for (auto h : handles) require(SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT));

        job.value = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
            JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.BasicLimitInformation.ActiveProcessLimit = 1;
        limits.ProcessMemoryLimit = memory_limit;
        require(SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)));

        // No network capabilities. Attach the job at creation, with no unowned interval.
        SECURITY_CAPABILITIES sandbox{};
        HRESULT profile_hr = CreateAppContainerProfile(
            L"HyperRoute.OfflineAI", L"HyperRoute.OfflineAI", L"HyperRoute.OfflineAI",
            nullptr, 0, &sandbox.AppContainerSid);
        if (profile_hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            profile_hr = DeriveAppContainerSidFromAppContainerName(L"HyperRoute.OfflineAI", &sandbox.AppContainerSid);
        }
        require(SUCCEEDED(profile_hr));
        std::unique_ptr<void, decltype(&FreeSid)> sid(sandbox.AppContainerSid, FreeSid);
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
        std::vector<unsigned char> storage(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        require(InitializeProcThreadAttributeList(list, 3, 0, &size));
        std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)>
            guard(list, DeleteProcThreadAttributeList);
        require(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          handles, sizeof(handles), nullptr, nullptr));
        require(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                          &job.value, sizeof(job.value), nullptr, nullptr));
        require(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                                          &sandbox, sizeof(sandbox), nullptr, nullptr));
        STARTUPINFOEXW start{};
        start.StartupInfo.cb = sizeof(start);
        start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        start.StartupInfo.hStdInput = input.value;
        start.StartupInfo.hStdOutput = output.value;
        start.lpAttributeList = list;
        PROCESS_INFORMATION pi{};
        // Windows AppContainer process creation rewrites LOCALAPPDATA and requires
        // SystemRoot in a custom environment block; keep all host variables out.
        std::wstring sysroot(MAX_PATH, L'\0');
        const UINT syslen = GetWindowsDirectoryW(sysroot.data(), static_cast<UINT>(sysroot.size()));
        require(syslen > 0 && syslen < sysroot.size());
        sysroot.resize(syslen);
        std::wstring environment = L"LOCALAPPDATA=" + sysroot + L'\0' + L"SystemRoot=" + sysroot + L'\0';
        environment.push_back(L'\0');
        wchar_t command[] = L"hyperroute-ai";
        require(CreateProcessW(path.c_str(), command, nullptr, nullptr, TRUE,
                               CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                               environment.data(), path.parent_path().c_str(), &start.StartupInfo, &pi));
        CloseHandle(pi.hThread);
        process.value = pi.hProcess;
        pid = pi.dwProcessId;
    }

    void stop() {
        if (pid) TerminateJobObject(job.value, 1);
    }

    ~Child() {
        stop();
        if (pid) WaitForSingleObject(process.value, INFINITE);
    }
#else
    pid_t pid{};
#ifndef __linux__
    std::string temp_executable;
#endif
    void launch(const fs::path& path, const std::string& hash) {
        const auto bytes = verified(path, hash, binary_limit);
        Endpoint input, output, image;
        make_pipe(input, requests);
        make_pipe(replies, output);
        // Execute only the approved bytes, even if the original path is replaced.
#ifdef __linux__
        image.value = memfd_create("hyperroute-ai", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        require(image.value >= 0);
        const char* executable = "/proc/self/fd/3";
#else
        char temp[] = "/private/tmp/hyperroute-ai.XXXXXX";
        image.value = mkstemp(temp);
        require(image.value >= 0);
        temp_executable = temp;
        const char* executable = temp_executable.c_str();
#endif
        for (std::size_t pos = 0; pos < bytes.size();) {
            const auto count = write(image.value, bytes.data() + pos, bytes.size() - pos);
            require(count > 0);
            pos += static_cast<std::size_t>(count);
        }
        require(fchmod(image.value, 0500) == 0);
#ifdef __linux__
        require(fcntl(image.value, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL) == 0);
#else
        image.close();
#endif
        posix_spawn_file_actions_t actions;
        require(posix_spawn_file_actions_init(&actions) == 0);
        struct Actions {
            posix_spawn_file_actions_t& value;
            ~Actions() { posix_spawn_file_actions_destroy(&value); }
        } actions_guard{actions};
        posix_spawnattr_t attr;
        require(posix_spawnattr_init(&attr) == 0);
        struct Attributes {
            posix_spawnattr_t& value;
            ~Attributes() { posix_spawnattr_destroy(&value); }
        } attr_guard{attr};
        short flags = POSIX_SPAWN_SETPGROUP;
#ifdef __APPLE__
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        require(posix_spawnattr_setflags(&attr, flags) == 0);
        require(posix_spawnattr_setpgroup(&attr, 0) == 0);
#if defined(__APPLE__) && __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 260000
        require(posix_spawn_file_actions_addchdir(&actions, "/") == 0);
#elif defined(__APPLE__)
        if (__builtin_available(macOS 10.15, *)) {
            require(posix_spawn_file_actions_addchdir_np(&actions, "/") == 0);
        } else {
            throw std::runtime_error("Cannot set the worker working directory.");
        }
#else
        require(posix_spawn_file_actions_addchdir_np(&actions, "/") == 0);
#endif
#ifdef __linux__
        require(posix_spawn_file_actions_adddup2(&actions, image.value, 3) == 0);
#endif
        require(posix_spawn_file_actions_adddup2(&actions, input.value, STDIN_FILENO) == 0);
        require(posix_spawn_file_actions_adddup2(&actions, output.value, STDOUT_FILENO) == 0);
        require(posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0);
#ifdef __linux__
        require(posix_spawn_file_actions_addclosefrom_np(&actions, 4) == 0);
#endif
        char name[] = "hyperroute-ai";
        char* args[]{name, nullptr};
        char* environment[]{nullptr};
        pid_t child{};
        require(posix_spawn(&child, executable, &actions, &attr, args, environment) == 0);
        pid = child;
    }

    void stop() {
        if (pid) kill(-pid, SIGKILL);
    }

    ~Child() {
        if (pid) {
            stop();
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
#ifndef __linux__
        // Keep the copied binary linked until exit so Apple Silicon code signing stays valid.
        if (!temp_executable.empty()) unlink(temp_executable.c_str());
#endif
    }
#endif
};

}  // namespace

struct Client::Impl {
    // A client owns its pipes until the last read or write returns. A switch kills
    // the child first so even a blocked write to a full pipe can finish.
    mutable std::mutex state;
    std::mutex lifecycle;
    std::condition_variable idle;
    bool busy = false;
    bool interrupted = false;
    std::unique_ptr<Child> child;
    Project project;
    std::uint64_t sequence{};
    Endpoint lease;

    void reset() {
        child.reset();
        lease.close();
        project = {};
        sequence = 0;
    }

    void shutdown(std::unique_lock<std::mutex>& lock) {
        if (busy) {
            interrupted = true;
            child->stop();
            idle.wait(lock, [&] { return !busy; });
        }
        reset();
    }

    std::optional<std::string> exchange(std::unique_lock<std::mutex>& lock, Grant grant,
                                         std::string body, Clock::time_point deadline) {
        std::optional<std::string> result;
        try {
            Frame request{Kind::request, grant, ++sequence, project.scope, std::move(body)};
            auto io = std::async(std::launch::async, [this, &request, deadline] {
                worker::write_frame(child->requests.value, encode(request));
                const auto bytes = worker::read_frame(child->replies.value, {}, deadline);
                require(bytes.has_value());
                auto reply = decode(*bytes);
                require(matches(request, reply));
                return reply.body;
            });
            busy = true;
            interrupted = false;
            lock.unlock();
            const auto status = io.wait_until(deadline);
            lock.lock();
            if (status != std::future_status::ready || interrupted || Clock::now() >= deadline) {
                child->stop();
                io.wait();
            } else {
                result = io.get();
            }
        } catch (const std::exception&) {
            result.reset();
        }
        busy = false;
        idle.notify_all();
        if (!result) reset();
        return result;
    }
};

Client::Client() : impl_(std::make_unique<Impl>()) {}
Client::~Client() { close(); }

bool Client::open(const Project& project, const Manifest& manifest, std::chrono::milliseconds timeout) {
    std::unique_lock lifecycle(impl_->lifecycle);
    std::unique_lock lock(impl_->state);
    impl_->shutdown(lock);
    if (!project.consent || !digest(project.scope.project) || !digest(project.scope.revision) ||
        timeout <= 0ms || timeout > max_timeout) return false;
    const auto deadline = Clock::now() + timeout;
    try {
        local(project.directory);
        const auto root = fs::canonical(project.directory);
        require(fs::is_directory(root));
        reserve(impl_->lease, project);
        impl_->project = project;
        const auto read = [&](const Artifact& file) {
            return verified(external(file, root), file.sha256, max_artifact);
        };
        auto model = pack_model(read(manifest.model), read(manifest.tokenizer));
        const auto& binary = manifest.executable;
        impl_->child = std::make_unique<Child>();
        impl_->child->launch(external(binary, root), binary.sha256);
        require(Clock::now() < deadline);
        lifecycle.unlock();  // A close can interrupt the load reply too.
        return impl_->exchange(lock, Grant::load, std::move(model), deadline).has_value();
    } catch (const std::exception&) {
        impl_->reset();
        return false;
    }
}

std::optional<std::string> Client::predict(const Project& project, Grant grant,
                                            std::chrono::milliseconds timeout) {
    std::unique_lock lock(impl_->state, std::try_to_lock);
    if (!lock || impl_->busy || !impl_->child || project != impl_->project ||
        grant == Grant::load || timeout <= 0ms || timeout > max_timeout) return {};
    return impl_->exchange(lock, grant, {}, Clock::now() + timeout);
}

void Client::close() {
    std::lock_guard lifecycle(impl_->lifecycle);
    std::unique_lock lock(impl_->state);
    impl_->shutdown(lock);
}

std::uint64_t Client::process_id() const {
    std::lock_guard lock(impl_->state);
    return impl_->child ? static_cast<std::uint64_t>(impl_->child->pid) : 0;
}

}  // namespace kr::ai
