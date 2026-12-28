// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "gui_runner.hpp"
#include "kr/worker_client.hpp"
#include "strict_json.hpp"

#include <fstream>
#include <future>
#include <random>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <sys/wait.h>
#ifdef __linux__
#include <fcntl.h>
#include <sys/prctl.h>
#endif
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace kr;
using namespace kr::worker;

struct TestPipe {
#ifdef _WIN32
    Pipe reader{}, writer{};
    TestPipe() { REQUIRE(CreatePipe(&reader, &writer, nullptr, 0)); }
    static void close(Pipe& end) {
        if (end) CloseHandle(end);
        end = nullptr;
    }
    void raw(std::string_view data) const {
        DWORD n{};
        REQUIRE(WriteFile(writer, data.data(), static_cast<DWORD>(data.size()), &n, nullptr));
        REQUIRE(n == data.size());
    }
#else
    Pipe reader{}, writer{};
    TestPipe() {
        int ends[2]{};
        REQUIRE(pipe(ends) == 0);
        reader = ends[0];
        writer = ends[1];
    }
    static void close(Pipe& end) {
        if (end >= 0) ::close(end);
        end = -1;
    }
    void raw(std::string_view data) const {
        REQUIRE(write(writer, data.data(), data.size()) == static_cast<ssize_t>(data.size()));
    }
#endif
    ~TestPipe() {
        close(reader);
        close(writer);
    }
};

TEST_CASE("Worker framing checks length before allocation and distinguishes truncated EOF", "[worker_protocol]") {
    TestPipe channel;
    SECTION("exact limit and large writes") {
        std::string text = encode(Message(Kind::Ping, 1));
        text.resize(max_frame_bytes, ' ');
        auto sender = std::async(std::launch::async, [&] { write_frame(channel.writer, text); });
        const auto bytes = read_frame(channel.reader);
        sender.get();
        REQUIRE(bytes == text);
        CHECK(decode(*bytes).kind == Kind::Ping);
        CHECK_THROWS_AS(write_frame(channel.writer, text + " "), std::length_error);
        CHECK_THROWS_AS(write_frame(channel.writer, ""), std::length_error);
    }
    SECTION("little-endian input") {
        channel.raw(std::string_view("\x01\0\x10\0", 4));
        CHECK_THROWS_AS(read_frame(channel.reader), std::length_error);
    }
    SECTION("fragmented header and payload") {
        auto received = std::async(std::launch::async, [&] { return read_frame(channel.reader); });
        for (char c : std::string_view("\x02\0\0\0{}", 6)) channel.raw({&c, 1});
        REQUIRE(received.get() == "{}");
    }
    SECTION("truncated header") {
        channel.raw("x");
        TestPipe::close(channel.writer);
        CHECK_THROWS_AS(read_frame(channel.reader), std::runtime_error);
    }
    SECTION("truncated payload") {
        channel.raw(std::string_view("\x02\0\0\0{", 5));
        TestPipe::close(channel.writer);
        CHECK_THROWS_AS(read_frame(channel.reader), std::runtime_error);
        CHECK_FALSE(read_frame(channel.reader));
    }
    SECTION("deadline") {
        CHECK_THROWS_AS(read_frame(channel.reader, {}, Clock::now()), std::runtime_error);
    }
    SECTION("broken pipe does not terminate the owner") {
        TestPipe::close(channel.reader);
        CHECK_THROWS_AS(write_frame(channel.writer, "{}"), std::system_error);
    }
}

TEST_CASE("Worker envelopes validate type, version, nested JSON and UTF-8", "[worker_protocol]") {
    for (auto kind : {Kind::Hello, Kind::Ready, Kind::Ping, Kind::RunJob, Kind::Shutdown,
                      Kind::Progress, Kind::Heartbeat, Kind::Cancel, Kind::Result}) {
        Message message(kind, 3, 2);
        message.job.args = {"quoted \"{\\}"};
        message.result.artifacts["output"] = "}file{";
        const auto copy = decode(encode(message));
        CHECK(copy.kind == kind);
        if (kind == Kind::RunJob) CHECK(copy.job == message.job);
        if (kind == Kind::Result) CHECK(copy.result == message.result);
    }
    for (const auto* text : {"{", "null", R"({"v":1,"v":1})", R"({"type":"cancel","v":2,"id":1})",
          R"({"type":"cancel","v":1,"id":0})", R"({"type":"event","v":1,"sequence":1,"id":1,"event":"bad"})",
          R"({"type":"request","v":1,"id":1,"method":"unknown"})",
          R"({"type":"request","v":1,"id":1,"method":"run_job","job":{"v":1,"schema":"kr.job.v1","args":["\u0000"]}})"})
        CHECK_THROWS_AS(decode(text), std::invalid_argument);
    auto bytes = encode(Message(Kind::RunJob, 1));
    bytes.insert(bytes.find("[]") + 1, "\"\xff\"");
    CHECK_THROWS_AS(decode(bytes), std::invalid_argument);
    CHECK_THROWS_AS(decode(std::string("{}\0", 3)), std::invalid_argument);
    std::ostringstream out, err;
    for (const auto* arg : {"0", "1", "2", "-3", "4z", "18446744073709551616", "9999999"})
        CHECK(run_cli({"worker", "--protocol", "1", "--req-fd", arg, "--evt-fd", "1", "--ctl-fd", "0"},
                      out, err) == kExitUsage);
    CHECK(run_cli({"worker", "--protocol", "2"}, out, err) == kExitUsage);
}

TEST_CASE("Worker handshake, ping, reuse and graceful shutdown", "[worker_protocol]") {
    WorkerClient client(KR_WORKER_CLI);
    CHECK_THROWS_AS(client.ping(), WorkerError);
    client.start();
    REQUIRE(client.is_alive());
    client.start();
    client.ping();
    JobRequest oversized;
    oversized.args = {std::string(max_frame_bytes, 'x')};
    CHECK_THROWS_AS(client.run_job(oversized), std::invalid_argument);
    client.ping();
    client.shutdown();
    CHECK_FALSE(client.is_alive());
    CHECK_THROWS_AS(WorkerClient("no-such-worker/bin").start(), WorkerError);
}

struct Workspace {
    fs::path dir = fs::temp_directory_path() / ("kr-worker-" + std::to_string(std::random_device{}())) /
                   u8"\u677f jobs";
    fs::path source = dir / u8"\u677f input.dsn";
    fs::path session = dir / u8"\u7d50\u679c session.ses";
    fs::path report = dir / "report.json";
    Workspace() {
        REQUIRE(fs::create_directories(dir));
        fs::copy_file(fs::path(KR_SOURCE_DIR) / "tests/fixtures/bypass/alternate.dsn", source);
    }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(dir.parent_path(), ec);
    }
    JobRequest job() const {
        JobRequest request;
        request.args = {"--input", gui_path_text(source.filename()), "--output", gui_path_text(session.filename()),
                        "--report", "report.json", "--threads", "1"};
        request.working_dir = gui_path_text(dir);
        return request;
    }
    std::int64_t expansions() const {
        detail::JsonValue root;
        std::string error;
        REQUIRE(detail::StrictJsonParser(read_job_file(report)).parse(root, error));
        return root.obj_val.at("expansions").int_val;
    }
};

TEST_CASE("One worker matches five fresh CLI routes byte for byte", "[worker_protocol]") {
    Workspace files;
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    const auto pid = client.process_id();
    REQUIRE(pid != 0);
    for (int i = 1; i <= 5; ++i) {
        auto job = files.job();
        job.revision = i;
        job.request_id = "route-" + std::to_string(i);
        if (i % 2) job.result_path = *job.request_id + ".json";
        if (i == 3) job.args.insert(job.args.end(), {"--only-nets", "/SIG"});
        GuiProcessRunner fresh;
        REQUIRE(fresh.start(KR_WORKER_CLI, job.args, *job.working_dir));
        const auto limit = Clock::now() + 30s;
        while (fresh.is_running() && Clock::now() < limit) std::this_thread::sleep_for(5ms);
        REQUIRE(fresh.snapshot().status == GuiRunStatus::Finished);
        REQUIRE(fresh.snapshot().exit_code == kExitOk);
        const auto session = read_job_file(files.session);
        const auto count = files.expansions();
        REQUIRE(count > 0);
        REQUIRE(fs::remove(files.session));
        REQUIRE(fs::remove(files.report));
        Id seen = 0;
        const auto result = client.run_job(job, [&](Id id, Id sequence, std::string_view event) {
            CHECK(id == i);
            ++seen;
            CHECK(sequence == seen);
            CHECK(event == (seen == 1 ? "progress" : "heartbeat"));
        });
        CHECK(seen >= 1);
        CHECK(client.process_id() == pid);
        CHECK(result.exit_code == fresh.snapshot().exit_code);
        CHECK(result.request_id == job.request_id);
        CHECK(result.revision == job.revision);
        CHECK(result.artifacts.at("session") == gui_path_text(files.session.filename()));
        CHECK(read_job_file(files.session) == session);
        CHECK(files.expansions() == count);
        if (job.result_path) CHECK(parse_job_result(read_job_file(files.dir / *job.result_path)) == result);
    }
    auto large = files.job();
    std::string nets = "/SIG";
    for (int i = 0; i < 2000; ++i) nets += ",unselected_long_signal_" + std::to_string(i);
    REQUIRE(nets.size() > 40000);
    large.args.insert(large.args.end(), {"--only-nets", nets});
    CHECK(client.run_job(large).status == JobStatus::Ok);
    CHECK(read_job_file(files.session).find("/SIG") != std::string::npos);
    client.shutdown();
}

TEST_CASE("An oversized result produces one terminal error and leaves the worker usable", "[worker_protocol]") {
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    Message request(Kind::RunJob, 1);
    request.job.args = {"--version"};
    request.job.request_id = "";
    const auto overhead = encode(request).size();
    request.job.request_id = std::string(max_frame_bytes - overhead, 'x');
    REQUIRE(encode(request).size() == max_frame_bytes);
    const auto result = client.run_job(request.job);
    REQUIRE(result.status == JobStatus::Error);
    CHECK(result.exit_code == kExitError);
    REQUIRE(result.error);
    CHECK(result.error->find("1 MiB") != std::string::npos);
    client.ping();
}

TEST_CASE("Worker drains noisy diagnostics without mixing them into frames", "[worker_protocol]") {
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    JobRequest job;
    job.args = {"--help"};
    for (int i = 0; i < 3; ++i) CHECK(client.run_job(job).exit_code == kExitOk);
    job.args = {"--unknown-option-{\"v\":1,\"type\":\"result\"}\n" + std::string(80000, 'x') + "end-marker"};
    CHECK(client.run_job(job).status == JobStatus::UsageError);
    job.args = {"session"};
    CHECK(client.run_job(job).error);
    job.working_dir = "missing-worker-directory/subdirectory";
    job.args = {"--version"};
    CHECK(client.run_job(job).exit_code == kExitError);
    client.ping();
    client.shutdown();
    CHECK(client.stdout_tail().find("hyperroute") != std::string::npos);
    CHECK(client.stderr_tail().find("end-marker") != std::string::npos);
    CHECK(client.stdout_tail().size() <= 65536);
    CHECK(client.stderr_tail().size() <= 65536);
}

void expect_exit(WorkerClient& client) {
    const auto limit = Clock::now() + 5s;
    while (client.is_alive() && Clock::now() < limit) std::this_thread::sleep_for(5ms);
    REQUIRE_FALSE(client.is_alive());
#ifdef _WIN32
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(client.process_id()));
    REQUIRE(process != nullptr);
    DWORD code = 1;
    const auto queried = GetExitCodeProcess(process, &code);
    CloseHandle(process);
    REQUIRE(queried);
    CHECK(code == 0);
#else
    siginfo_t info{};
    REQUIRE(waitid(P_PID, static_cast<id_t>(client.process_id()), &info, WEXITED | WNOHANG | WNOWAIT) == 0);
    CHECK(info.si_code == CLD_EXITED);
    CHECK(info.si_status == 0);
#endif
}

TEST_CASE("Control pipe cancels an active route and detects loss of the owner", "[worker_protocol]") {
    Workspace files;
    // Keep the CLI in the input stage while the independent control reader
    // receives the cancel. The route has no time limit.
    std::ofstream(files.source, std::ios::app) << std::string(8 * 1024 * 1024, ' ');
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    SECTION("cancel by ID then route again") {
        const auto result = client.run_job(files.job(), [&](Id id, Id, std::string_view) {
            client.cancel(id + 1);
            client.cancel(id);
            client.cancel(id);
        });
        CHECK(result.status == JobStatus::Cancelled);
        CHECK(result.exit_code == kExitPartial);
        client.cancel(1);
        CHECK(client.run_job(files.job()).status == JobStatus::Ok);
    }
    SECTION("control EOF interrupts an idle request read") {
        client.disconnect();
        expect_exit(client);
    }
    SECTION("control EOF cancels active work before exit") {
        const auto result = client.run_job(files.job(), [&](Id, Id, std::string_view) { client.disconnect(); });
        CHECK(result.status == JobStatus::Cancelled);
        expect_exit(client);
    }
    SECTION("an exception in the callback cannot leave a stale response") {
        CHECK_THROWS_AS(client.run_job(files.job(), [](Id, Id, std::string_view) {
            throw std::runtime_error("callback stopped");
        }), WorkerError);
        REQUIRE_FALSE(client.is_alive());
        client.start();
        client.ping();
    }
    SECTION("crash during job and restart") {
        bool killed = false;
        const auto kill_worker = [&](Id, Id, std::string_view) {
#ifdef _WIN32
            const auto process = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(client.process_id()));
            if (process) {
                killed = TerminateProcess(process, 1) != 0;
                CloseHandle(process);
            }
#else
            killed = ::kill(static_cast<pid_t>(client.process_id()), SIGKILL) == 0;
#endif
        };
        CHECK_THROWS_AS(client.run_job(files.job(), kill_worker), WorkerError);
        REQUIRE(killed);
        CHECK_FALSE(client.is_alive());
        client.start();
        client.ping();
        CHECK(client.run_job(files.job()).status == JobStatus::Ok);
    }
}

#ifdef __linux__
TEST_CASE("Parent death and control EOF together cause one cooperative exit", "[worker_protocol]") {
    Workspace files;
    std::ofstream(files.source, std::ios::app) << std::string(8 * 1024 * 1024, ' ');
    const auto job = files.job();
    // Adopt the worker when its actual owner exits so we can check the
    // child's exit status directly, without relying on a PID disappearing.
    int previous = 0;
    REQUIRE(prctl(PR_GET_CHILD_SUBREAPER, &previous) == 0);
    REQUIRE(prctl(PR_SET_CHILD_SUBREAPER, 1) == 0);
    struct Restore {
        int value;
        ~Restore() { prctl(PR_SET_CHILD_SUBREAPER, value); }
    } restore{previous};
    TestPipe identity;
    REQUIRE(fcntl(identity.writer, F_SETFD, FD_CLOEXEC) == 0);
    const auto parent = fork();
    if (parent == 0) {
        TestPipe::close(identity.reader);
        WorkerClient owner(KR_WORKER_CLI);
        owner.start();
        owner.run_job(job, [&](Id, Id, std::string_view) {
            const auto pid = static_cast<pid_t>(owner.process_id());
            const auto n = write(identity.writer, &pid, sizeof(pid));
            _exit(n == static_cast<ssize_t>(sizeof(pid)) ? 0 : 1);
        });
        _exit(2);
    }
    REQUIRE(parent > 0);
    TestPipe::close(identity.writer);
    int status = 0;
    REQUIRE(waitpid(parent, &status, 0) == parent);
    REQUIRE(status == 0);
    pid_t child{};
    REQUIRE(read(identity.reader, &child, sizeof(child)) == static_cast<ssize_t>(sizeof(child)));
    REQUIRE(child > 0);
    const auto limit = Clock::now() + 10s;
    while (Clock::now() < limit) {
        const auto rc = waitpid(child, &status, WNOHANG);
        if (rc == child) {
            CHECK(status == 0);
            return;
        }
        REQUIRE(rc == 0);
        std::this_thread::sleep_for(5ms);
    }
    kill(child, SIGKILL);
    waitpid(child, &status, 0);
    FAIL("Worker outlived its owner");
}
#endif

}  // namespace
