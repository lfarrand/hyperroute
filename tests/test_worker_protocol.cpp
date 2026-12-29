// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "fixtures.hpp"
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

DocumentRoute document_route(const Workspace& files, const Document& doc) {
    DocumentRoute route;
    route.document = doc;
    route.session = gui_path_text(files.session);
    route.report = gui_path_text(files.report);
    return route;
}

detail::JsonValue read_report(const Workspace& files) {
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(read_job_file(files.report)).parse(root, error));
    return root;
}

// Remove both CLI files before submitting the corresponding worker request.
DocumentResult compare_fresh(const Workspace& files, WorkerClient& client, const DocumentRoute& route,
                             WorkerClient::DocumentCallback progress = {}) {
    auto job = files.job();
    if (!route.only_nets.empty()) job.args.insert(job.args.end(), {"--only-nets", route.only_nets.front()});
    GuiProcessRunner cli;
    REQUIRE(cli.start(KR_WORKER_CLI, job.args, *job.working_dir));
    const auto limit = Clock::now() + 30s;
    while (cli.is_running() && Clock::now() < limit) std::this_thread::sleep_for(5ms);
    REQUIRE(cli.snapshot().status == GuiRunStatus::Finished);
    REQUIRE(cli.snapshot().exit_code == kExitOk);
    const auto ses = read_job_file(files.session);
    const auto fresh = read_report(files);
    REQUIRE(fs::remove(files.session));
    REQUIRE(fs::remove(files.report));

    const auto result = client.route_document(route, std::move(progress));
    INFO(result.error);
    REQUIRE(result.status == JobStatus::Ok);
    CHECK(result.exit_code == cli.snapshot().exit_code);
    CHECK(result.document == route.document);
    CHECK(result.artifacts.at("session") == route.session);
    CHECK(result.artifacts.at("report") == route.report);
    CHECK(result.connections == fresh.obj_val.at("connections").int_val);
    CHECK(result.connections_routed == fresh.obj_val.at("connections_routed").int_val);
    CHECK(result.expansions == fresh.obj_val.at("expansions").int_val);
    CHECK(result.expansions > 0);
    CHECK(read_job_file(files.session) == ses);
    CHECK(read_report(files).obj_val.at("expansions").int_val == result.expansions);
    return result;
}

TEST_CASE("Twenty document routes match twenty new CLI processes with a slow reader", "[worker_protocol]") {
    Workspace files;
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    const auto pid = client.process_id();
    const auto opened = client.open_document(gui_path_text(files.source));
    REQUIRE(opened.status == JobStatus::Ok);
    REQUIRE_FALSE(opened.document.document_id.empty());
    CHECK(opened.document.revision > 0);
    CHECK(opened.fingerprint.size() == 64);
    CHECK_FALSE(opened.board_cache_hit);
    auto route = document_route(files, opened.document);
    for (int i = 0; i < 20; ++i) {
        CAPTURE(i);
        if (i % 2) route.only_nets = {"/SIG"};
        else route.only_nets.clear();
        Id events = 0;
        const activity::Job job{static_cast<std::uint64_t>(i + 2), static_cast<std::uint64_t>(opened.document.revision)};
        CHECK(client.display_activity(job).count == 0);
        const auto result = compare_fresh(files, client, route, [&](const DocumentProgress& p) {
            CHECK(p.id == i + 2);
            CHECK(p.revision == opened.document.revision);
            CHECK(p.sequence > events);
            CHECK_FALSE(p.phase.empty());
            CHECK(p.routed <= p.total);
            CHECK(p.total > 0);
            CHECK(p.expansions > 0);
            events = p.sequence;
            if (i == 10) std::this_thread::sleep_for(100ms);
            CHECK(client.display_activity({job.id, job.revision + 1}).count == 0);
            CHECK(client.display_activity({job.id - 1, job.revision}).count == 0);
            const auto frame = client.display_activity(job);
            REQUIRE(frame.count == p.regions.size());
            REQUIRE(frame.count > 0);
            CHECK(frame.count <= 32);
            CHECK(frame.regions[0].region == p.regions.front());
            CHECK(frame.regions[0].region.top > 0);
        });
        CHECK(events > 0);
        CHECK(client.display_activity(job).count == 0);
        CHECK(client.process_id() == pid);
        CHECK(result.fingerprint == opened.fingerprint);
        CHECK(result.board_cache_hit);
        CHECK(result.grid_cache_hit == (i > 0));
    }
    CHECK(client.close_document(opened.document).status == JobStatus::Ok);
    CHECK(client.route_document(route).status == JobStatus::Error);
    client.shutdown();
}

TEST_CASE("Open compares the entire snapshot including companions and rule floors", "[worker_protocol]") {
    Workspace files;
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    const auto path = gui_path_text(files.source);
    auto previous = client.open_document(path);
    REQUIRE(previous.status == JobStatus::Ok);
    REQUIRE(client.route_document(document_route(files, previous.document)).status == JobStatus::Ok);
    const auto same = client.open_document(path);
    REQUIRE(same.board_cache_hit);
    CHECK(same.fingerprint == previous.fingerprint);
    CHECK(same.document.document_id != previous.document.document_id);
    CHECK(client.route_document(document_route(files, same.document)).grid_cache_hit);

    const auto reopen = [&](Rules rules = {}) {
        const auto next = client.open_document(path, rules);
        INFO(next.error);
        REQUIRE(next.status == JobStatus::Ok);
        CHECK(next.fingerprint != previous.fingerprint);
        CHECK_FALSE(next.board_cache_hit);
        CHECK(client.route_document(document_route(files, previous.document)).status == JobStatus::Error);
        const auto first = client.route_document(document_route(files, next.document));
        REQUIRE(first.status == JobStatus::Ok);
        CHECK_FALSE(first.grid_cache_hit);
        previous = next;
    };
    const auto time = fs::last_write_time(files.source);
    auto bytes = read_job_file(files.source);
    bytes.replace(bytes.find("16000 -8500"), 5, "17000");
    std::ofstream(files.source, std::ios::binary) << bytes;
    fs::last_write_time(files.source, time);
    const auto changed = client.route_document(document_route(files, previous.document));
    REQUIRE(changed.status == JobStatus::Error);
    CHECK(changed.error.find("changed") != std::string::npos);
    reopen();
    const auto project = fs::path(files.source).replace_extension(".kicad_pro");
    std::ofstream(project) << "{}";
    reopen();
    std::ofstream(project) << "{ }";
    reopen();
    const auto dru = fs::path(files.source).replace_extension(".kicad_dru");
    std::ofstream(dru) << "(version 1)";
    reopen();
    std::ofstream(dru) << "(version 1)\n";
    reopen();
    Rules rules;
    rules.min_clearance_um = 210.5;
    reopen(rules);
    rules.edge_clearance_um += 1;
    reopen(rules);
    rules.hole_clearance_um += 1;
    reopen(rules);
    rules.hole_to_hole_um += 1;
    reopen(rules);
}

TEST_CASE("Document grid reuse depends on selection geometry and successful publication", "[worker_protocol]") {
    Workspace files;
    krtest::BoardSpec board;
    board.comps = {{"SMD1", "U1", 3000, 3000}, {"SMD1", "U2", 17000, 7000},
                   {"SMD1", "U3", 3000, 7000}, {"SMD1", "U4", 17000, 3000}};
    board.nets = {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}};
    board.classes = "    (class power B (rule (width 600) (clearance 300)))\n";
    std::ofstream(files.source, std::ios::binary) << krtest::make_dsn(board);
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    const auto opened = client.open_document(gui_path_text(files.source));
    REQUIRE(opened.status == JobStatus::Ok);
    auto narrow = document_route(files, opened.document);
    narrow.only_nets = {"A"};
    auto wide = narrow;
    wide.only_nets = {"B"};
    CHECK_FALSE(compare_fresh(files, client, narrow).grid_cache_hit);
    auto failed = wide;
    failed.session = gui_path_text(files.dir / "missing" / "session.ses");
    CHECK(client.route_document(failed).status == JobStatus::Error);
    CHECK(compare_fresh(files, client, narrow).grid_cache_hit);
    CHECK_FALSE(compare_fresh(files, client, wide).grid_cache_hit);
    CHECK(compare_fresh(files, client, wide).grid_cache_hit);
}

TEST_CASE("Document errors and FIFO eviction do not end the worker", "[worker_protocol]") {
    Workspace files;
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    const auto path = gui_path_text(files.source);
    CHECK(client.open_document(path + ".missing").status == JobStatus::Error);
    const auto first = client.open_document(path);
    REQUIRE(first.status == JobStatus::Ok);
    auto route = document_route(files, first.document);
    ++route.document.revision;
    CHECK(client.route_document(route).error.find("Stale") != std::string::npos);
    CHECK(client.close_document(route.document).status == JobStatus::Error);
    route.document.document_id = "unknown";
    CHECK(client.route_document(route).error.find("Unknown") != std::string::npos);
    route.document = first.document;
    route.only_nets = {"missing"};
    CHECK(client.route_document(route).error.find("Unknown net") != std::string::npos);
    route.only_nets.clear();
    route.report = route.session;
    CHECK(client.route_document(route).status == JobStatus::Error);
    route.report = path;
    CHECK(client.route_document(route).status == JobStatus::Error);
    route.report.clear();
    CHECK(client.route_document(route).status == JobStatus::Error);
    route.report = gui_path_text(files.dir / "missing" / "report.json");
    const auto failed = client.route_document(route);
    CHECK(failed.status == JobStatus::Error);
    CHECK(failed.artifacts.at("session") == route.session);
    CHECK_FALSE(failed.artifacts.contains("report"));
    REQUIRE(fs::remove(files.session));
    std::vector<Document> handles{first.document};
    for (std::size_t i = 1; i <= max_documents; ++i) {
        const auto file = files.dir / (std::to_string(i) + ".dsn");
        std::ofstream(file, std::ios::binary) << read_job_file(files.source) << std::string(i, ' ');
        const auto opened = client.open_document(gui_path_text(file));
        REQUIRE(opened.status == JobStatus::Ok);
        REQUIRE_FALSE(opened.board_cache_hit);
        handles.push_back(opened.document);
    }
    CHECK(client.route_document(document_route(files, first.document)).status == JobStatus::Error);
    for (std::size_t i = 1; i < handles.size(); ++i)
        CHECK(client.close_document(handles[i]).status == JobStatus::Ok);
    CHECK_FALSE(client.open_document(path).board_cache_hit);
    client.ping();
}

void kill_child(WorkerClient& client) {
#ifdef _WIN32
    const auto process = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(client.process_id()));
    REQUIRE(process != nullptr);
    const auto killed = TerminateProcess(process, 1);
    CloseHandle(process);
    REQUIRE(killed);
#else
    REQUIRE(::kill(static_cast<pid_t>(client.process_id()), SIGKILL) == 0);
#endif
}

TEST_CASE("Cancel after a negotiation pass preserves the worker and the next route", "[worker_protocol][engine_activity]") {
    Workspace files;
    // Impossible crossings on one layer keep negotiation active after pass one.
    krtest::BoardSpec board;
    board.layers = 1;
    board.with_via = false;
    board.w = 30000;
    board.h = 30000;
    for (int i = 0; i < 12; ++i) {
        const auto n = std::to_string(i);
        board.comps.push_back({"SMD1", "L" + n, 2000, 3000.0 + 2000 * i});
        board.comps.push_back({"SMD1", "R" + n, 28000, 25000.0 - 2000 * i});
        board.nets.push_back({"N" + n, {"L" + n + "-1", "R" + n + "-1"}});
    }
    std::ofstream(files.source, std::ios::binary) << krtest::make_dsn(board);
    WorkerClient client(KR_WORKER_CLI);
    client.start();
    const auto pid = client.process_id();
    const auto opened = client.open_document(gui_path_text(files.source));
    REQUIRE(opened.status == JobStatus::Ok);
    auto route = document_route(files, opened.document);
    const activity::Job job{2, static_cast<std::uint64_t>(opened.document.revision)};
    const bool crash_worker = GENERATE(false, true);
    if (crash_worker) {
        bool killed = false;
        const auto crash = [&](const DocumentProgress&) {
            if (killed) return;
            REQUIRE(client.display_activity(job).count > 0);
            kill_child(client);
            killed = true;
        };
        CHECK_THROWS_AS(client.route_document(route, crash), WorkerError);
        CHECK(killed);
        CHECK(client.display_activity(job).count == 0);
        return;
    }
    bool cancelled = false;
    const auto stopped = client.route_document(route, [&](const DocumentProgress& p) {
        if (!cancelled && p.phase == "negotiate" && p.pass > 0 && p.expansions > 0) {
            CHECK(p.total == 12);
            CHECK(p.nets_in_conflict > 0);
            client.cancel(p.id + 1);
            const auto frame = client.display_activity(job);
            REQUIRE(frame.count > 0);
            CHECK(frame.regions[0].phase == activity::Phase::negotiation);
            client.cancel(p.id);
            CHECK(client.display_activity(job).count == 0);
            cancelled = true;
        }
    });
    REQUIRE(cancelled);
    REQUIRE(stopped.status == JobStatus::Cancelled);
    CHECK(client.display_activity(job).count == 0);
    CHECK(stopped.exit_code == kExitPartial);
    CHECK(stopped.artifacts.empty());
    CHECK_FALSE(fs::exists(files.session));
    CHECK_FALSE(fs::exists(files.report));
    REQUIRE(client.is_alive());
    route.only_nets = {"N0"};
    const auto next = compare_fresh(files, client, route);
    CHECK_FALSE(next.grid_cache_hit);
    CHECK(client.process_id() == pid);
    route.only_nets.clear();
    route.max_expansions = 100;
    const auto partial = client.route_document(route);
    CHECK(partial.status == JobStatus::Partial);
    CHECK(partial.exit_code == kExitPartial);
    CHECK(partial.connections > partial.connections_routed);
    CHECK(partial.artifacts.size() == 2);
}

TEST_CASE("Activity has bounded finite coordinates and a compatible handshake", "[worker_protocol][engine_activity]") {
    Message hello(Kind::Hello);
    hello.overlay = false;
    const auto old = decode(encode(hello));
    CHECK(old.documents);
    CHECK_FALSE(old.overlay);
    Message m(Kind::Progress, 10, 4);
    m.progress = DocumentProgress{10, 4, 8, "negotiate", 3, 5, 6, 7, 100};
    m.progress->regions.resize(32, {-2.25, 0, 3, 4});
    const auto bytes = encode(m);
    const auto parsed = decode(bytes);
    REQUIRE(parsed.progress);
    CHECK(parsed.progress->regions == m.progress->regions);
    CHECK(parsed.progress->nets_in_conflict == 5);
    const auto first = bytes.find("[-2.25,0,3,4]");
    REQUIRE(first != std::string::npos);
    for (const auto* bad : {"[0,0,1,1],[0,0,1,1]", "[4,0,3,4]", "[0,2,1,0]", "[0,0,1]", "[0,0,1,null]"})
        CHECK_THROWS_AS(decode(std::string(bytes).replace(first, 13, bad)), std::invalid_argument);
    m.progress->regions.push_back({});
    CHECK_THROWS_AS(encode(m), std::invalid_argument);
}

TEST_CASE("Document frames reject malformed rules and identifiers, and accept legacy hello", "[worker_protocol]") {
    Message hello(Kind::Hello);
    hello.documents = false;
    CHECK_FALSE(decode(encode(hello)).documents);
    Message open(Kind::OpenDocument, 1);
    open.path = "input.dsn";
    open.rules.edge_clearance_um = -1;
    CHECK_THROWS_AS(encode(open), std::invalid_argument);
    open.rules = {};
    open.path = std::string("bad\0path", 8);
    CHECK_THROWS_AS(encode(open), std::invalid_argument);
    open.path = "\xff";
    CHECK_THROWS_AS(encode(open), std::invalid_argument);
    Message route(Kind::RouteDocument, 1);
    route.route.document = {"doc", 42};
    route.route.only_nets = {"a", "b"};
    const auto bytes = encode(route);
    CHECK(decode(bytes).route.only_nets == route.route.only_nets);
    route.route.document.document_id = std::string(129, 'x');
    CHECK_THROWS_AS(encode(route), std::invalid_argument);
    CHECK_THROWS_AS(decode(std::string(bytes).replace(bytes.find("42"), 2, "-1")), std::invalid_argument);
    CHECK_THROWS_AS(decode(std::string(bytes).insert(1, R"("unknown":1,)")), std::invalid_argument);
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
            kill_child(client);
            killed = true;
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
