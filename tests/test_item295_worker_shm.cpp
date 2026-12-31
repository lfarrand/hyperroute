// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/worker_shm_transport.hpp"
#include "kr/input_sha256.hpp"
#include "kr/worker_client.hpp"

#include <cstring>
#include <thread>

#ifndef _WIN32
#include "gui_runner.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router_session_daemon.hpp"
#include "kr/ses_writer.hpp"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sstream>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace {
using namespace kr;
using namespace kr::worker;
using namespace std::chrono_literals;

TEST_CASE("Snapshot capabilities bind a single immutable payload", "[worker_shm]") {
    REQUIRE_THROWS(ShmSegment(0));
    REQUIRE_THROWS(ShmSegment(static_cast<std::size_t>(-1)));
    REQUIRE_THROWS(ShmSegment(ShmSegment::max_bytes + 1));
    REQUIRE_THROWS(ShmSnapshotSlot(0, "x"));
    REQUIRE_THROWS(ShmSnapshotSlot(1, ""));
    ShmSegment first(1), second(1);
    CHECK(first.token() != second.token());
    const std::string token(first.token());
    auto moved = std::move(first);
    second = std::move(moved);
    CHECK(second.token() == token);

    std::string board(3 * max_frame_bytes + 1, 'x');
    board[12] = '\0';
    ShmSnapshotSlot published(71, board);
    const std::string descriptor(published.descriptor());
    REQUIRE(descriptor.size() == 112);
    CHECK(descriptor.substr(24, 64) == input_sha256(board));
    CHECK(published.verified_bytes().data() != board.data());
    REQUIRE_THROWS(ShmSnapshotSlot(descriptor.substr(1)));
    REQUIRE_THROWS(ShmSnapshotSlot(descriptor + "x"));
    REQUIRE_THROWS(ShmSnapshotSlot("bad"));
    for (const auto offset : {0, 4, 23, 111}) {
        auto bad = descriptor;
        bad[offset] = '/';
        REQUIRE_THROWS(ShmSnapshotSlot{bad});
    }
    ShmSnapshotSlot received(descriptor);
    REQUIRE(received.snapshot_id() == 71);
    const auto view = received.verified_bytes();
    CHECK(view == board);
    CHECK(view.data() == received.verified_bytes().data());
}

TEST_CASE("SPSC framing handles full capacity, split headers, split payloads and stale cancels", "[worker_shm]") {
    REQUIRE_THROWS(ShmRingChannel(4));
    REQUIRE_THROWS(ShmRingChannel(63));
    REQUIRE_THROWS(ShmRingChannel(ShmSegment::max_bytes));
    ShmRingChannel writer(64);
    REQUIRE_THROWS(ShmSnapshotSlot(writer.descriptor()));
    std::string reserved(writer.descriptor());
    reserved[24] = 'x';
    REQUIRE_THROWS_AS(ShmRingChannel{reserved}, std::invalid_argument);
    ShmRingChannel reader(writer.descriptor());
    REQUIRE_FALSE(reader.try_pop());
    REQUIRE_THROWS(writer.try_push(""));
    REQUIRE_THROWS(writer.try_push(std::string(max_frame_bytes + 1, ' ')));
    REQUIRE_FALSE(writer.try_push(std::string(61, ' ')));
    const std::string full(60, 'x'), almost(58, 'a');
    REQUIRE(writer.try_push(full));
    CHECK_FALSE(writer.try_push("x"));
    REQUIRE(reader.try_pop() == full);
    REQUIRE(writer.try_push(almost));
    REQUIRE(reader.try_pop() == almost);
    REQUIRE(writer.try_push("prefix split"));
    REQUIRE(writer.try_push("next"));
    CHECK(reader.try_pop() == "prefix split");
    CHECK(reader.try_pop() == "next");
    REQUIRE(writer.try_push(full));
    REQUIRE(reader.try_pop() == full);
    CHECK(reader.cancel_epoch() == 0);
    REQUIRE_THROWS(writer.cancel(-1));
    writer.cancel(11);
    writer.cancel(10);
    CHECK(reader.cancel_epoch() == 11);
    CHECK_FALSE(reader.try_pop());
}

TEST_CASE("The ring carries the worker codec unchanged", "[worker_shm]") {
    ShmRingChannel ring(2 * max_frame_bytes);
    for (auto kind : {Kind::Hello, Kind::Ready, Kind::Ping, Kind::Progress, Kind::Heartbeat,
                      Kind::Cancel, Kind::RouteDocument, Kind::Result, Kind::Shutdown}) {
        Message message(kind, 7, 4);
        if (kind == Kind::Progress) message.progress = DocumentProgress{7, 4, 1, "negotiate", 1, 0, 2, 2, 39};
        const auto bytes = encode(message);
        REQUIRE(ring.try_push(bytes));
        auto frame = ring.try_pop();
        REQUIRE(frame == bytes);
        CHECK(encode(decode(*frame)) == bytes);
    }
    const std::string limit(max_frame_bytes, 'a');
    REQUIRE(ring.try_push(limit));
    REQUIRE(ring.try_pop() == limit);
}

TEST_CASE("Concurrent producer and consumer retain frame order under pressure", "[worker_shm]") {
    // Use the very same virtual address here so race detectors see both accesses.
    // Size the ring so concurrent CTest suites on 3-4 vCPU runners do not turn
    // full/empty handoffs into thousands of scheduler round-trips while still
    // exercising >50 full wraparounds, split headers/payloads, and backpressure.
    ShmRingChannel ring(4096);
    const auto deadline = Clock::now() + 60s;
    constexpr int count = 4000;
    std::jthread producer([&](std::stop_token stop) {
        for (int i = 1; i <= count && !stop.stop_requested(); ++i) {
            const auto bytes = encode(Message(Kind::Ping, i));
            for (unsigned spins = 0; !ring.try_push(bytes); ++spins) {
                if (stop.stop_requested() || Clock::now() >= deadline) return;
                if ((spins & 63U) == 63U) std::this_thread::yield();
            }
            ring.cancel(i);
        }
    });
    for (int i = 1; i <= count; ++i) {
        std::optional<std::string> frame;
        for (unsigned spins = 0; !(frame = ring.try_pop()) && Clock::now() < deadline; ++spins) {
            if ((spins & 63U) == 63U) std::this_thread::yield();
        }
        REQUIRE(frame);
        REQUIRE(decode(*frame).id == i);
    }
    producer.join();
    CHECK(ring.cancel_epoch() == count);
}

#ifndef _WIN32
namespace fs = std::filesystem;

std::string name_of(std::string_view descriptor) {
    return "/hr-" + std::string(descriptor.substr(88));
}

// Fault injection through a separate mapping. The slot has no writable API.
void corrupt(std::string_view descriptor, std::size_t offset) {
    const int fd = shm_open(name_of(descriptor).c_str(), O_RDWR, 0);
    REQUIRE(fd >= 0);
    struct stat info{};
    REQUIRE(fstat(fd, &info) == 0);
    CHECK((info.st_mode & 0777) == 0600);
    CHECK(info.st_uid == geteuid());
    REQUIRE(offset < static_cast<std::size_t>(info.st_size));
    auto* data = static_cast<char*>(mmap(nullptr, offset + 1, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    close(fd);
    REQUIRE(data != MAP_FAILED);
    data[offset] ^= 1;
    REQUIRE(munmap(data, offset + 1) == 0);
}

TEST_CASE("Reader refuses altered magic, version, ID, length, digest, commit and payload", "[worker_shm]") {
    for (const auto offset : {0, 4, 8, 16, 24, 88, 96}) {
        CAPTURE(offset);
        ShmSnapshotSlot owner(3, "board");
        corrupt(owner.descriptor(), offset);
        REQUIRE_THROWS_AS(ShmSnapshotSlot(owner.descriptor()), std::invalid_argument);
    }
    ShmSnapshotSlot owner(4, "board");
    auto truncated = std::string(owner.descriptor());
    --truncated[16];
    REQUIRE_THROWS(ShmSnapshotSlot{truncated});
    ShmSnapshotSlot overrun(5, "short");
    auto inflated = std::string(overrun.descriptor());
    inflated[18] = 1;  // Claim another 64 KiB, beyond the last mapped page.
    REQUIRE_THROWS_AS(ShmSnapshotSlot{inflated}, std::invalid_argument);
    ShmRingChannel bad(128);
    corrupt(bad.descriptor(), 0);
    REQUIRE_THROWS(ShmRingChannel(bad.descriptor()));
    ShmRingChannel invalid_length(128);
    REQUIRE(invalid_length.try_push("abc"));
    corrupt(invalid_length.descriptor(), 257);
    REQUIRE_THROWS(invalid_length.try_pop());
    ShmRingChannel invalid_head(128);
    corrupt(invalid_head.descriptor(), 65);
    REQUIRE_THROWS(invalid_head.try_push("x"));
    REQUIRE_THROWS(invalid_head.try_pop());
}

TEST_CASE("Unclaimed names are removed, and the receiver cleans up after producer loss", "[worker_shm]") {
    std::string expired;
    {
        ShmSnapshotSlot owner(1, "normal");
        expired = owner.descriptor();
    }
    REQUIRE_THROWS_AS(ShmSnapshotSlot{expired}, std::system_error);

    int ends[2];
    REQUIRE(pipe(ends) == 0);
    const auto pid = fork();
    REQUIRE(pid >= 0);
    if (!pid) {
        close(ends[0]);
        ShmSnapshotSlot orphan(1, "orphan");
        write_frame(ends[1], orphan.descriptor());
        _exit(0);  // Skip every owner destructor before the peer attaches.
    }
    close(ends[1]);
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    auto frame = read_frame(ends[0]);
    close(ends[0]);
    REQUIRE(WIFEXITED(status));
    REQUIRE(WEXITSTATUS(status) == 0);
    REQUIRE(frame);
    ShmSnapshotSlot recovered(*frame);
    CHECK(recovered.verified_bytes() == "orphan");
    CHECK_THROWS_AS(ShmSnapshotSlot{*frame}, std::system_error);
}

// Run the test binary again, with only the inherited control pipe on stdin.
// No inherited mappings, board paths, or shared process state are needed.
struct Child {
    pid_t pid = -1;
    int control = -1;

    void start() {
#ifdef __APPLE__
        std::uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        REQUIRE(_NSGetExecutablePath(path.data(), &size) == 0);
#else
        std::string path = fs::read_symlink("/proc/self/exe").string();
#endif
        int ends[2];
        REQUIRE(pipe(ends) == 0);
        control = ends[1];
        posix_spawn_file_actions_t actions;
        REQUIRE(posix_spawn_file_actions_init(&actions) == 0);
        REQUIRE(posix_spawn_file_actions_adddup2(&actions, ends[0], STDIN_FILENO) == 0);
        if (ends[0] != STDIN_FILENO) REQUIRE(posix_spawn_file_actions_addclose(&actions, ends[0]) == 0);
        REQUIRE(posix_spawn_file_actions_addclose(&actions, control) == 0);
        char filter[] = "[shm_child]";
        char* args[] = {path.data(), filter, nullptr};
        pid_t process{};
        const int error = posix_spawn(&process, path.c_str(), &actions, nullptr, args, environ);
        posix_spawn_file_actions_destroy(&actions);
        close(ends[0]);
        REQUIRE(error == 0);
        pid = process;
    }

    void finish() {
        const auto deadline = Clock::now() + 15s;
        int status = 0;
        while (Clock::now() < deadline) {
            if (waitpid(pid, &status, WNOHANG) == pid) {
                pid = -1;
                REQUIRE(WIFEXITED(status));
                REQUIRE(WEXITSTATUS(status) == 0);
                return;
            }
            std::this_thread::sleep_for(1ms);
        }
        FAIL("Shared memory worker did not stop");
    }

    ~Child() {
        if (control >= 0) close(control);
        if (pid > 0) {
            kill(pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
    }
};

std::string receive(ShmRingChannel& ring) {
    const auto deadline = Clock::now() + 15s;
    do {
        if (auto frame = ring.try_pop()) return *frame;
        std::this_thread::sleep_for(1ms);
    } while (Clock::now() < deadline);
    throw std::runtime_error("Worker ring timed out");
}

std::string control_frame() {
    return read_frame(STDIN_FILENO, {}, Clock::now() + 15s).value();
}

// The first route is deliberately held at its first negotiation progress
// callback until the owner cancels. This avoids a race with a tiny fixture
// finishing before the cancellation reaches the router.
TEST_CASE("Shared memory child endpoint", "[.][shm_child]") {
    ShmRingChannel commands(control_frame());
    ShmRingChannel events(control_frame());
    REQUIRE(decode(receive(commands)).kind == Kind::Hello);
    REQUIRE(events.try_push(encode(Message(Kind::Ready))));
    std::optional<Board> board;
    std::string design;
    Document document;
    detail::SessionGrid grid;
    bool cancel_first = true;
    for (Id id = 1;; ++id) {
        const auto request = decode(receive(commands));
        REQUIRE(request.id == id);
        if (request.kind == Kind::Shutdown) break;
        Message reply(Kind::Result, id);
        auto& result = reply.document_result.emplace();
        std::ostringstream session;
        if (request.kind == Kind::OpenDocument) {
            const auto descriptor = control_frame();
            try {
                ShmSnapshotSlot slot(descriptor);
                board.emplace(read_dsn(slot.verified_bytes()));
                document = {"board", slot.snapshot_id()};
                design = request.path;
                result.document = document;
            } catch (const std::invalid_argument&) {
                result.status = JobStatus::Error;
                result.exit_code = kExitError;
            }
        } else {
            REQUIRE(request.kind == Kind::RouteDocument);
            REQUIRE(board);
            REQUIRE(request.route.document == document);
            result.document = document;
            RouterOptions options;
            options.threads = request.route.threads;
            options.cancel_poll_ms = 0;
            options.cancel = [&] { return commands.cancel_epoch() == id; };
            Id sequence = 0;
            options.progress = [&](const Progress& p) {
                Message event(Kind::Progress, id, ++sequence);
                event.progress = DocumentProgress{id, sequence, document.revision, p.phase, p.pass,
                                                  p.nets_in_conflict, p.routed, p.total, p.expansions};
                if (!events.try_push(encode(event))) throw std::runtime_error("Progress ring full");
                if (cancel_first && p.phase == "negotiate") {
                    const auto deadline = Clock::now() + 10s;
                    while (!options.cancel() && Clock::now() < deadline) std::this_thread::sleep_for(1ms);
                }
            };
            detail::SessionGridRequest cache{&*board, grid, {}};
            const auto route = detail::route_with_session_grid(cache, options);
            result.grid_cache_hit = cache.hit;
            result.connections_routed = route.connections_routed;
            result.connections = route.connections;
            result.expansions = route.expansions;
            if (cancel_first) {
                REQUIRE(options.cancel());
                REQUIRE(route.stopped_early);
                result.status = JobStatus::Cancelled;
                result.exit_code = kExitPartial;
                cancel_first = false;
            } else {
                REQUIRE_FALSE(route.stopped_early);
                if (!cache.replacement.cells.empty()) grid = std::move(cache.replacement);
                write_ses(session, *board, route, request.route.session, design);
            }
        }
        REQUIRE(events.try_push(encode(reply)));
        // Return the actual session in a separate bounded data frame. The
        // child never reads or writes the CLI's or pipe worker's artifacts.
        if (!session.view().empty()) REQUIRE(events.try_push(session.view()));
    }
}

struct Workspace {
    fs::path dir = fs::temp_directory_path() / ("kr-shm-" + std::string(ShmSegment(1).token()));
    Workspace() { REQUIRE(fs::create_directory(dir)); }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
};

TEST_CASE("A live child recovers and matches ten warm pipe and CLI sessions per fixture", "[worker_shm]") {
    for (const auto* fixture : {"tests/fixtures/bypass/alternate.dsn", "examples/tutorial/01_simple_board/simple_board.dsn"}) {
        CAPTURE(fixture);
        const auto source = fs::path(KR_SOURCE_DIR) / fixture;
        const auto design = source.filename().string();
        const auto bytes = read_file(source.string());
        Workspace files;
        const auto session = files.dir / "route.ses";
        ShmRingChannel commands(4096), events(1 << 16);
        Child child;
        child.start();
        write_frame(child.control, commands.descriptor());
        write_frame(child.control, events.descriptor());
        REQUIRE(commands.try_push(encode(Message(Kind::Hello))));
        REQUIRE(decode(receive(events)).kind == Kind::Ready);

        Id id = 0;
        auto open = [&](std::string_view descriptor) {
            Message request(Kind::OpenDocument, ++id);
            request.path = design;
            write_frame(child.control, descriptor);
            REQUIRE(commands.try_push(encode(request)));
            auto reply = decode(receive(events));
            REQUIRE(reply.id == id);
            return reply.document_result.value();
        };
        ShmSnapshotSlot damaged(1, bytes);
        corrupt(damaged.descriptor(), 96);
        REQUIRE(open(damaged.descriptor()).status == JobStatus::Error);
        ShmSnapshotSlot snapshot(2, bytes);
        auto oversized = std::string(snapshot.descriptor());
        std::memset(oversized.data() + 16, 0xff, 8);
        REQUIRE(open(oversized).status == JobStatus::Error);
        auto opened = open(snapshot.descriptor());
        REQUIRE(opened.status == JobStatus::Ok);
        REQUIRE(opened.document.revision == 2);

        auto route = [&](bool cancel) {
            Message request(Kind::RouteDocument, ++id);
            request.route.document = opened.document;
            request.route.session = session.filename().string();
            REQUIRE(commands.try_push(encode(request)));
            Id sequence = 0;
            for (;;) {
                auto message = decode(receive(events));
                REQUIRE(message.id == id);
                if (message.kind == Kind::Result) {
                    REQUIRE(sequence > 0);
                    REQUIRE(message.document_result);
                    REQUIRE(message.document_result->document == opened.document);
                    return message.document_result.value();
                }
                REQUIRE(message.progress);
                REQUIRE(message.progress->revision == opened.document.revision);
                REQUIRE(message.sequence == ++sequence);
                if (cancel && message.progress->phase == "negotiate") {
                    REQUIRE(message.progress->expansions > 0);
                    commands.cancel(id);
                }
            }
        };
        REQUIRE(route(true).status == JobStatus::Cancelled);
        REQUIRE(route(false).status == JobStatus::Ok);
        const auto recovered = receive(events);

        WorkerClient pipe_worker(KR_WORKER_CLI);
        pipe_worker.start();
        const auto pipe_pid = pipe_worker.process_id();
        DocumentRoute pipe_route;
        pipe_route.document = pipe_worker.open_document(source.string()).document;
        pipe_route.session = session.string();
        pipe_route.report = (files.dir / "route.json").string();
        for (int i = 0; i < 10; ++i) {
            CAPTURE(i);
            GuiProcessRunner cli;
            REQUIRE(cli.start(KR_WORKER_CLI, {"--input", source.string(), "--output", session.string(),
                                              "--threads", "1"}, files.dir.string()));
            const auto deadline = Clock::now() + 30s;
            while (cli.is_running() && Clock::now() < deadline) std::this_thread::sleep_for(1ms);
            REQUIRE(cli.snapshot().status == GuiRunStatus::Finished);
            REQUIRE(cli.snapshot().exit_code == kExitOk);
            const auto direct = read_file(session.string());
            REQUIRE(fs::remove(session));
            const auto pipe_result = pipe_worker.route_document(pipe_route);
            REQUIRE(pipe_worker.process_id() == pipe_pid);
            REQUIRE(pipe_result.status == JobStatus::Ok);
            const auto piped = read_file(session.string());
            REQUIRE(fs::remove(session));
            const auto result = route(false);
            REQUIRE(result.status == JobStatus::Ok);
            REQUIRE(result.grid_cache_hit);
            CHECK(result.connections_routed == result.connections);
            CHECK(result.expansions == pipe_result.expansions);
            const auto shared = receive(events);
            CHECK(shared == recovered);
            CHECK(shared == direct);
            CHECK(shared == piped);
            CHECK(input_sha256(shared) == input_sha256(direct));
            CHECK(input_sha256(shared) == input_sha256(piped));
        }
        pipe_worker.shutdown();
        REQUIRE(commands.try_push(encode(Message(Kind::Shutdown, ++id))));
        child.finish();
    }
}
#endif

}  // namespace
