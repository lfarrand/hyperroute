// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/worker_protocol.hpp"

#include "kr/checkpoint.hpp"

#include <charconv>
#include <future>
#include <mutex>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#endif

namespace kr::worker {
namespace {

Pipe endpoint(const std::string& arg, bool writer) {
    const auto end = arg.data() + arg.size();
    std::uintptr_t value{};
    const auto parsed = std::from_chars(arg.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value <= 2)
        throw std::invalid_argument("Expected a private pipe number");
#ifdef _WIN32
    const auto pipe = reinterpret_cast<HANDLE>(value);
    DWORD flags = 0;
    if (pipe == GetStdHandle(STD_INPUT_HANDLE) || pipe == GetStdHandle(STD_OUTPUT_HANDLE) ||
        pipe == GetStdHandle(STD_ERROR_HANDLE) || GetFileType(pipe) != FILE_TYPE_PIPE ||
        !GetNamedPipeInfo(pipe, &flags, nullptr, nullptr, nullptr) ||
        ((flags & PIPE_SERVER_END) != 0) == writer ||
        !SetHandleInformation(pipe, HANDLE_FLAG_INHERIT, 0))
        throw std::invalid_argument("Invalid worker pipe handle");
#else
    const auto pipe = static_cast<int>(value);
    struct stat info{};
    if (pipe < 3 || static_cast<std::uintptr_t>(pipe) != value || fstat(pipe, &info) ||
        !S_ISFIFO(info.st_mode) || (fcntl(pipe, F_GETFL) & O_ACCMODE) != (writer ? O_WRONLY : O_RDONLY) ||
        fcntl(pipe, F_SETFD, FD_CLOEXEC) < 0)
        throw std::invalid_argument("Invalid worker pipe descriptor");
#endif
    return pipe;
}

// A cancel can overtake a large request on the other pipe. Remember the
// next ID only. A delayed cancel must never reach a subsequent job.
struct Control {
    std::stop_source closed;
    std::mutex mutex;
    Id last = 0;
    bool active = false;
    bool pending = false;

    void begin(Id id) {
        std::lock_guard lock(mutex);
        if (id - 1 != last) throw std::invalid_argument("Unexpected worker request ID");
        last = id;
        active = true;
        reset_stop_state();
        if (pending || closed.stop_requested()) request_stop();
        pending = false;
    }

    void finish() {
        std::lock_guard lock(mutex);
        active = false;
    }

    void watch(Pipe pipe, std::stop_token stop, std::ostream& err) {
        try {
            while (auto frame = read_frame(pipe, stop)) {
                const auto m = decode(*frame);
                if (m.kind != Kind::Cancel) throw std::invalid_argument("Expected cancel");
                std::lock_guard lock(mutex);
                if (active && m.id == last && !stop_requested()) request_stop();
                if (m.id - 1 == last) pending = true;
            }
        } catch (const std::exception& e) {
            err << "worker control: " << e.what() << '\n';
        }
        if (!stop.stop_requested()) {
            std::lock_guard lock(mutex);
            closed.request_stop();
            if (active && !stop_requested()) request_stop();
        }
    }
};

JobResult run(const JobRequest& job, std::ostream& out, std::ostream& err) {
    JobResult result;
    result.request_id = job.request_id;
    result.revision = job.revision;
    if (!job.args.empty() && (job.args.front() == "session" || job.args.front() == "worker")) {
        result.exit_code = kExitUsage;
        result.status = JobStatus::UsageError;
        result.error = "A job cannot start an interactive session";
        return result;
    }
    // Fresh stream state for each invocation. The underlying handles belong
    // exclusively to diagnostics, including output from third-party libraries.
    std::ostream job_out(out.rdbuf()), job_err(err.rdbuf());
    const int code = execute(job, job_out, job_err, result);
    job_out.flush();
    job_err.flush();
    if (result.exit_code != code) {
        result.exit_code = code;
        result.status = job_status(code);
        result.error = "Cannot execute or publish job. See stderr.";
    }
    return result;
}

void process(const Message& request, Pipe events, std::ostream& out, std::ostream& err) {
    Message reply(Kind::Result, request.id);
    if (request.kind == Kind::RunJob) {
        Id sequence = 1;
        write_frame(events, encode(Message(Kind::Progress, request.id, sequence)));
        auto task = std::async(std::launch::async, [&] { return run(request.job, out, err); });
        try {
            while (task.wait_for(std::chrono::seconds(1)) == std::future_status::timeout)
                write_frame(events, encode(Message(Kind::Heartbeat, request.id, ++sequence)));
            reply.result = task.get();
        } catch (...) {
            request_stop();
            throw;
        }
    }
    std::string bytes;
    try {
        bytes = encode(reply);
    } catch (const std::logic_error& e) {
        reply.result = JobResult{};
        reply.result.status = JobStatus::Error;
        reply.result.exit_code = kExitError;
        reply.result.error = e.what();
        bytes = encode(reply);
    }
    write_frame(events, bytes);
}

}  // namespace

int serve(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    try {
        if (args.size() != 9 || args[1] != "--protocol" || args[2] != "1" ||
            args[3] != "--req-fd" || args[5] != "--evt-fd" || args[7] != "--ctl-fd")
            throw std::invalid_argument("Expected protocol 1 and three private pipes");
        const auto requests = endpoint(args[4], false);
        const auto events = endpoint(args[6], true);
        const auto controls = endpoint(args[8], false);
        if (requests == controls || requests == events || events == controls)
            throw std::invalid_argument("Duplicate worker pipe");
        // The CLI nests its signal guard inside this one. The control reader
        // owns the stop request until the next request begins.
        ScopedSignalStop signals;
#ifndef _WIN32
        std::signal(SIGPIPE, SIG_IGN);
#ifdef __linux__
        const auto parent = getppid();
        // Parent death closes control and also delivers SIGTERM. The CLI
        // normally treats a second signal as a forced exit. Both notifications
        // here describe the same stop, even if the pipe reader wins the race.
        if (std::signal(SIGTERM, [](int) { request_stop(); }) == SIG_ERR)
            throw std::system_error(errno, std::generic_category(), "worker SIGTERM");
        if (prctl(PR_SET_PDEATHSIG, SIGTERM) < 0)
            throw std::system_error(errno, std::generic_category(), "PR_SET_PDEATHSIG");
        if (parent != getppid()) return kExitOk;
#endif
#endif
        Control control;
        std::jthread monitor([&](std::stop_token stop) { control.watch(controls, stop, err); });
        const auto token = control.closed.get_token();
        auto hello = read_frame(requests, token);
        if (!hello) return kExitOk;
        if (decode(*hello).kind != Kind::Hello) throw std::invalid_argument("Expected worker hello");
        write_frame(events, encode(Message(Kind::Ready)));
        while (auto frame = read_frame(requests, token)) {
            const auto request = decode(*frame);
            if (request.kind != Kind::Ping && request.kind != Kind::RunJob && request.kind != Kind::Shutdown)
                throw std::invalid_argument("Expected worker request");
            control.begin(request.id);
            process(request, events, out, err);
            control.finish();
            if (request.kind == Kind::Shutdown) break;
        }
        return kExitOk;
    } catch (const std::system_error& e) {
        // The owner can disappear between the last stop check and a write.
        if (e.code() == std::errc::broken_pipe) return kExitOk;
        err << "worker: " << e.what() << '\n';
        return kExitError;
    } catch (const std::exception& e) {
        err << "worker: " << e.what() << '\n';
        return kExitUsage;
    }
}

}  // namespace kr::worker
