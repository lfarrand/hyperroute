// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/worker_client.hpp"

#include <array>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace kr {
namespace {

using namespace worker;
using namespace std::chrono_literals;

#ifdef _WIN32
constexpr Pipe invalid = nullptr;
void check(BOOL ok, const char* operation) {
    if (!ok) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}
#else
constexpr Pipe invalid = -1;
void check(int code, const char* operation) {
    if (code) throw std::system_error(code, std::generic_category(), operation);
}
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

void make_pipe(Endpoint& reader, Endpoint& writer) {
#ifdef _WIN32
    check(CreatePipe(&reader.value, &writer.value, nullptr, 0), "CreatePipe");
#else
    int ends[2]{};
#ifdef __linux__
    if (pipe2(ends, O_CLOEXEC) < 0) check(errno, "pipe2");
#else
    if (pipe(ends) < 0) check(errno, "pipe");
#endif
    reader.value = ends[0];
    writer.value = ends[1];
    // Reserve 0..5 for the spawn actions even if the owner has closed stdio.
    for (auto* end : {&reader, &writer}) {
        if (end->value < 6) {
            const int copy = fcntl(end->value, F_DUPFD_CLOEXEC, 6);
            if (copy < 0) check(errno, "F_DUPFD_CLOEXEC");
            end->close();
            end->value = copy;
        }
#ifndef __linux__
        if (fcntl(end->value, F_SETFD, FD_CLOEXEC) < 0) check(errno, "FD_CLOEXEC");
#endif
    }
#endif
}

struct Log {
    Endpoint reader;
    std::mutex mutex;
    std::string bytes;
    std::thread thread;

    void start() {
        bytes.clear();
        thread = std::thread([this] {
            std::array<char, 4096> buffer{};
            for (;;) {
#ifdef _WIN32
                DWORD count = 0;
                if (!ReadFile(reader.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)
                    || !count) break;
#else
                const auto count = ::read(reader.value, buffer.data(), buffer.size());
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) break;
#endif
                std::lock_guard lock(mutex);
                bytes.append(buffer.data(), static_cast<std::size_t>(count));
                constexpr std::size_t limit = 65536;
                if (bytes.size() > limit) bytes.erase(0, bytes.size() - limit);
            }
        });
    }
    void finish() {
        if (thread.joinable()) thread.join();
        reader.close();
    }
    std::string tail() {
        std::lock_guard lock(mutex);
        return bytes;
    }
};

struct Process {
#ifdef _WIN32
    Endpoint job, process;
    DWORD pid = 0;
    void spawn(const std::filesystem::path& binary, std::array<HANDLE, 5> handles) {
        for (auto h : handles)
            check(SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT), "SetHandleInformation");
        const auto number = [](HANDLE h) { return std::to_wstring(reinterpret_cast<std::uintptr_t>(h)); };
        auto command = L"\"" + binary.native() + L"\" worker --protocol 1 --req-fd " + number(handles[0]) +
                       L" --evt-fd " + number(handles[1]) + L" --ctl-fd " + number(handles[2]);
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<unsigned char> storage(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        check(InitializeProcThreadAttributeList(list, 1, 0, &size), "InitializeProcThreadAttributeList");
        const std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)>
            guard(list, DeleteProcThreadAttributeList);
        check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                        handles.data(), sizeof(handles), nullptr, nullptr), "Worker handles");
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdOutput = handles[3];
        si.StartupInfo.hStdError = handles[4];
        si.lpAttributeList = list;

        job.value = CreateJobObjectW(nullptr, nullptr);
        check(job.value != nullptr, "CreateJobObjectW");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
              "SetInformationJobObject");
        PROCESS_INFORMATION pi{};
        check(CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                             nullptr, nullptr, &si.StartupInfo, &pi), "CreateProcessW");
        process.value = pi.hProcess;
        Endpoint thread;
        thread.value = pi.hThread;
        if (!AssignProcessToJobObject(job.value, pi.hProcess) || ResumeThread(pi.hThread) == DWORD(-1)) {
            const auto error = GetLastError();
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, INFINITE);
            throw std::system_error(static_cast<int>(error), std::system_category(), "Assign or resume worker");
        }
        pid = pi.dwProcessId;
    }
    bool alive() const {
        return pid && WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT;
    }
    void reap() {
        if (pid) {
            TerminateJobObject(job.value, 1);
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
            while (QueryInformationJobObject(job.value, JobObjectBasicAccountingInformation,
                                             &accounting, sizeof(accounting), nullptr) && accounting.ActiveProcesses)
                Sleep(1);
        }
        pid = 0;
        job.close();
        process.close();
    }
#else
    pid_t pid = 0;
    void spawn(const std::filesystem::path& binary, const std::array<int, 5>& handles) {
        posix_spawn_file_actions_t actions;
        check(posix_spawn_file_actions_init(&actions), "spawn file actions");
        struct ActionsGuard {
            posix_spawn_file_actions_t& actions;
            ~ActionsGuard() { posix_spawn_file_actions_destroy(&actions); }
        } actions_guard{actions};
        posix_spawnattr_t attributes;
        check(posix_spawnattr_init(&attributes), "spawn attributes");
        struct AttrGuard {
            posix_spawnattr_t& attr;
            ~AttrGuard() { posix_spawnattr_destroy(&attr); }
        } attr_guard{attributes};
        short flags = POSIX_SPAWN_SETPGROUP;
#ifdef __APPLE__
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        check(posix_spawnattr_setflags(&attributes, flags), "spawn flags");
        check(posix_spawnattr_setpgroup(&attributes, 0), "spawn process group");
        check(posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0), "spawn stdin");
        constexpr std::array dest{3, 4, 5, STDOUT_FILENO, STDERR_FILENO};
        for (std::size_t i = 0; i < handles.size(); ++i)
            check(posix_spawn_file_actions_adddup2(&actions, handles[i], dest[i]), "spawn dup2");
        std::vector<std::string> args{binary.string(), "worker", "--protocol", "1", "--req-fd", "3",
                                      "--evt-fd", "4", "--ctl-fd", "5"};
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);
        pid_t child{};
        check(posix_spawn(&child, binary.c_str(), &actions, &attributes, argv.data(), environ), "posix_spawn");
        pid = child;
    }
    bool alive() const {
        if (!pid) return false;
        siginfo_t info{};
        while (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) < 0)
            if (errno != EINTR) return false;
        return !info.si_pid;
    }
    void reap() {
        if (!pid) return;
        // Keep the leader unreaped until the last signal pins the group ID.
        ::kill(-pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        pid = 0;
    }
#endif
};

}  // namespace

struct WorkerClient::Impl {
    std::filesystem::path binary;
    Process process;
    Endpoint requests, events, controls;
    Log out, err;
    std::mutex control_mutex;
    Id last = 0;
    Id cancellable = 0;
    std::shared_ptr<activity::Channel> overlay;

    void launch() {
        Endpoint req, evt, ctl, stdout_writer, stderr_writer;
        make_pipe(req, requests);
        make_pipe(events, evt);
        make_pipe(ctl, controls);
        make_pipe(out.reader, stdout_writer);
        make_pipe(err.reader, stderr_writer);
        process.spawn(binary, {req.value, evt.value, ctl.value, stdout_writer.value, stderr_writer.value});
        out.start();
        err.start();
        last = 0;
    }

    void disconnect() {
        std::lock_guard lock(control_mutex);
        if (overlay) overlay->finish();
        cancellable = 0;
        controls.close();
    }

    void close(bool graceful) {
        disconnect();
        requests.close();
        if (graceful) {
            const auto deadline = Clock::now() + 2s;
            while (process.alive() && Clock::now() < deadline) std::this_thread::sleep_for(2ms);
        }
        process.reap();
        events.close();
        out.finish();
        err.finish();
    }

    [[noreturn]] void fail(const std::exception& e) {
        close(false);
        throw WorkerError(std::string(e.what()) + "\n" + err.tail());
    }

    Message receive(Clock::time_point deadline) {
        const auto frame = read_frame(events.value, {}, deadline);
        if (!frame) throw WorkerError("Worker event pipe closed");
        return decode(*frame);
    }

    Message call(Message request, const ProgressCallback& progress = {}, const DocumentCallback& document_progress = {}) {
        if (!process.pid) throw WorkerError("Worker is not running");
        request.id = last + 1;
        const auto bytes = encode(request);
        try {
            const bool route = request.kind == Kind::RouteDocument;
            const bool document = route || request.kind == Kind::OpenDocument || request.kind == Kind::CloseDocument;
            const bool job = request.kind == Kind::RunJob || route || request.kind == Kind::OpenDocument;
            std::optional<activity::Channel::Lifetime> lifetime;
            {
                std::lock_guard lock(control_mutex);
                ++last;
                if (job) cancellable = last;
                if (route) {
                    overlay = std::make_shared<activity::Channel>(activity::Job{
                        static_cast<std::uint64_t>(last), static_cast<std::uint64_t>(request.route.document.revision)});
                    lifetime.emplace(*overlay);
                }
            }
            write_frame(requests.value, bytes);
            Id sequence = 0;
            for (;;) {
                auto reply = receive(Clock::now() + (job ? 15s : 5s));
                if (reply.id != last) throw WorkerError("Unexpected worker reply ID");
                if (reply.kind == Kind::Result) {
                    if (reply.document_result.has_value() != document ||
                        (document && request.kind != Kind::OpenDocument &&
                         reply.document_result->document != request.route.document))
                        throw WorkerError("Unexpected document result");
                    std::lock_guard lock(control_mutex);
                    cancellable = 0;
                    return reply;
                }
                if (!job || (reply.kind != Kind::Progress && reply.kind != Kind::Heartbeat) ||
                    reply.sequence != ++sequence) throw WorkerError("Unexpected worker event");
                if (reply.progress) {
                    if (!route || reply.progress->revision != request.route.document.revision)
                        throw WorkerError("Unexpected document progress");
                    const auto& p = *reply.progress;
                    const auto phase = p.phase == "negotiate" ? activity::Phase::negotiation : activity::Phase::routing;
                    std::array<activity::Activity, 32> frame{};
                    for (std::size_t i = 0; i < p.regions.size(); ++i) frame[i] = {p.regions[i], phase, 0};
                    overlay->try_publish(std::span(frame).first(p.regions.size()));
                    if (document_progress) document_progress(*reply.progress);
                } else if (progress) {
                    progress(last, sequence, reply.kind == Kind::Progress ? "progress" : "heartbeat");
                }
            }
        } catch (const std::exception& e) {
            fail(e);
        } catch (...) {
            close(false);
            throw;
        }
    }
};

WorkerClient::WorkerClient(std::filesystem::path executable) : impl_(std::make_unique<Impl>()) {
    impl_->binary = std::filesystem::absolute(executable);
}

WorkerClient::~WorkerClient() { impl_->close(true); }

void WorkerClient::start() {
    if (is_alive()) return;
    impl_->close(false);
    try {
        impl_->launch();
        write_frame(impl_->requests.value, encode(Message(Kind::Hello)));
        if (impl_->receive(Clock::now() + 5s).kind != Kind::Ready) throw WorkerError("Expected worker ready");
    } catch (const std::exception& e) {
        impl_->fail(e);
    }
}

bool WorkerClient::is_alive() const { return impl_->process.alive(); }
std::uint64_t WorkerClient::process_id() const { return static_cast<std::uint64_t>(impl_->process.pid); }
std::string WorkerClient::stdout_tail() const { return impl_->out.tail(); }
std::string WorkerClient::stderr_tail() const { return impl_->err.tail(); }
void WorkerClient::disconnect() { impl_->disconnect(); }

void WorkerClient::ping() { impl_->call(Message(Kind::Ping)); }

JobResult WorkerClient::run_job(const JobRequest& request, ProgressCallback progress) {
    Message message(Kind::RunJob);
    message.job = request;
    return impl_->call(std::move(message), progress).result;
}

worker::DocumentResult WorkerClient::open_document(std::string path, worker::Rules rules) {
    Message message(Kind::OpenDocument);
    message.path = std::move(path);
    message.rules = rules;
    return impl_->call(std::move(message)).document_result.value();
}

worker::DocumentResult WorkerClient::close_document(worker::Document document) {
    Message message(Kind::CloseDocument);
    message.route.document = std::move(document);
    return impl_->call(std::move(message)).document_result.value();
}

worker::DocumentResult WorkerClient::route_document(worker::DocumentRoute route, DocumentCallback progress) {
    Message message(Kind::RouteDocument);
    message.route = std::move(route);
    return impl_->call(std::move(message), {}, progress).document_result.value();
}

activity::Snapshot WorkerClient::display_activity(activity::Job current) const {
    std::lock_guard lock(impl_->control_mutex);
    return impl_->overlay ? impl_->overlay->display(current) : activity::Snapshot{};
}

void WorkerClient::cancel(Id id) {
    std::lock_guard lock(impl_->control_mutex);
    if (!id || id != impl_->cancellable) return;
    if (impl_->overlay) impl_->overlay->cancel();
    try {
        write_frame(impl_->controls.value, encode(Message(Kind::Cancel, id)));
        impl_->cancellable = 0;
    } catch (const std::exception& e) {
        throw WorkerError(e.what());
    }
}

void WorkerClient::shutdown() {
    if (is_alive()) impl_->call(Message(Kind::Shutdown));
    impl_->close(true);
}

}  // namespace kr
