// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/worker_protocol.hpp"

#include "kr/board_input.hpp"
#include "kr/checkpoint.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router_session_daemon.hpp"
#include "kr/rule_coverage.hpp"
#include "kr/ses_writer.hpp"

#include <algorithm>
#include <charconv>
#include <condition_variable>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <system_error>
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

namespace fs = std::filesystem;
using namespace std::chrono_literals;

// A single-slot mailbox. Only the event thread touches the pipe. Even a
// blocked write can leave at most one newer sample waiting on the router.
struct ProgressMailbox {
    std::mutex mutex;
    std::condition_variable ready;
    struct Sample {
        Progress progress;
        std::vector<activity::Region> regions;
    };
    std::optional<Sample> latest;
    bool done = false;

    void publish(const Progress& p, const std::vector<activity::Region>& regions) {
        Sample sample{p, regions};
        std::lock_guard lock(mutex);
        latest = std::move(sample);
        ready.notify_one();
    }

    void finish() {
        std::lock_guard lock(mutex);
        done = true;
        ready.notify_one();
    }

    void send(const Message& request, Pipe events) {
        Id sequence = 0;
        auto next = Clock::now();
        for (;;) {
            std::unique_lock lock(mutex);
            ready.wait_until(lock, next, [&] { return done; });
            ready.wait_for(lock, 1s, [&] { return done || latest; });
            if (done && !latest) return;
            auto sample = std::exchange(latest, std::nullopt);
            lock.unlock();
            Message event(sample ? Kind::Progress : Kind::Heartbeat, request.id, ++sequence);
            if (sample) {
                const auto& p = sample->progress;
                event.progress = DocumentProgress{request.id, sequence, request.route.document.revision,
                                                  p.phase, p.pass, p.nets_in_conflict, p.routed, p.total,
                                                  p.expansions, std::move(sample->regions)};
            }
            write_frame(events, encode(event));
            next = Clock::now() + 25ms;
        }
    }
};

// The DSN Y axis points up. The display uses KiCad coordinates. Bound the
// work here as well as on the wire, even for a net with thousands of tracks.
std::vector<activity::Region> wire_regions(const RouteResult& snapshot) {
    std::vector<activity::Region> regions;
    for (const auto& net : snapshot.nets) {
        for (const auto& wire : net.wires) {
            const auto radius = wire.width / 2;
            for (std::size_t i = 1; i < wire.pts.size(); ++i) {
                const auto a = wire.pts[i - 1], b = wire.pts[i];
                regions.push_back({std::min(a.x, b.x) - radius, -std::max(a.y, b.y) - radius,
                                   std::max(a.x, b.x) + radius, -std::min(a.y, b.y) + radius});
                if (regions.size() == activity::Snapshot{}.regions.size()) return regions;
            }
        }
    }
    return regions;
}

fs::path companion(fs::path path, const char* extension) {
    return path.replace_extension(extension);
}

struct Snapshot {
    std::string dsn;
    std::optional<std::string> project, dru;
    Rules rules;
    bool operator==(const Snapshot&) const = default;

    std::string fingerprint() const {
        // Fixed-width component hashes. Absence differs from an empty file.
        return input_sha256(input_sha256(dsn) + (project ? "+" + input_sha256(*project) : "-") +
                            (dru ? "+" + input_sha256(*dru) : "-") + serialize_rules(rules));
    }

    RouterOptions options() const {
        RouterOptions opt;
        opt.min_clearance_um = rules.min_clearance_um;
        opt.edge_clearance_um = rules.edge_clearance_um;
        opt.hole_clearance_um = rules.hole_clearance_um;
        opt.hole_to_hole_um = rules.hole_to_hole_um;
        return opt;
    }
};

Snapshot read_snapshot(const fs::path& path, Rules rules) {
    const auto optional_file = [&](const char* extension) -> std::optional<std::string> {
        const auto file = companion(path, extension);
        if (!fs::exists(file)) return std::nullopt;
        return read_file(file.string());
    };
    return {read_file(path.string()), optional_file(".kicad_pro"), optional_file(".kicad_dru"), rules};
}

struct CachedBoard {
    const Snapshot source;
    const std::string fingerprint;
    const Board board;
    detail::SessionGrid grid;

    CachedBoard(Snapshot snapshot, std::string digest, std::ostream& err)
        : source(std::move(snapshot)), fingerprint(std::move(digest)), board(read_dsn(source.dsn)) {
        require_routing_input(board);
        // Match the CLI DSN path. Project minima and custom rules which
        // cannot reach this board are diagnostics, not silent overrides.
        const auto opt = source.options();
        if (source.project) {
            const auto rules = parse_kicad_project_rules(*source.project);
            for (const auto& c : find_net_class_below_minimum(board, rules, opt)) err << "warning: " << c.message << '\n';
        }
        if (source.dru) {
            const auto report = analyze_dsn_custom_rules(*source.dru, board, opt);
            for (const auto& msg : report.messages) err << "warning: " << msg << '\n';
        }
    }
};

struct Entry {
    Document document;
    fs::path path;
    std::shared_ptr<CachedBoard> cache;
};

void publish(DocumentResult& result, const char* key, const std::string& path, std::string_view bytes) {
    std::string error;
    if (!write_file_atomic(path, bytes, &error, nullptr, false)) throw std::runtime_error(error);
    result.artifacts.emplace(key, path);
}

struct Documents {
    bool overlay = false;
    // FIFO includes handles, even when several share the same snapshot.
    // Each distinct board owns at most one grid (RouterOptions::max_cells).
    std::deque<Entry> entries;
    const std::string prefix = std::to_string(std::random_device{}()) + "-" + std::to_string(std::random_device{}());

    void open(const Message& request, DocumentResult& result, std::ostream& err) {
        const auto path = fs::absolute(request.path);
        auto snapshot = read_snapshot(path, request.rules);
        result.fingerprint = snapshot.fingerprint();
        std::shared_ptr<CachedBoard> cache;
        for (const auto& e : entries) {
            if (e.cache->fingerprint == result.fingerprint && e.cache->source == snapshot) {
                cache = e.cache;
                result.board_cache_hit = true;
                break;
            }
        }
        if (!cache) cache = std::make_shared<CachedBoard>(std::move(snapshot), result.fingerprint, err);
        if (stop_requested()) throw std::runtime_error("cancelled");
        result.document = {prefix + "-" + std::to_string(request.id), request.id};
        std::erase_if(entries, [&](const Entry& e) { return e.path == path && e.cache != cache; });
        entries.push_back({result.document, path, std::move(cache)});
        if (entries.size() > max_documents) entries.pop_front();
    }

    void validate_outputs(const DocumentRoute& route) const {
        const auto output = [](const std::string& path) {
            if (path.empty()) throw std::invalid_argument("Missing document output path");
            const auto file = fs::weakly_canonical(fs::absolute(path));
            if (fs::exists(file) && !fs::is_regular_file(file)) throw std::invalid_argument("Invalid output file");
            return file;
        };
        const auto session = output(route.session);
        const auto report = output(route.report);
        const auto same = [](const fs::path& a, const fs::path& b) {
            return a == b || (fs::exists(a) && fs::exists(b) && fs::equivalent(a, b));
        };
        if (same(session, report)) throw std::invalid_argument("Session and report paths overlap");
        for (const auto& e : entries) {
            for (const auto& path : {e.path, companion(e.path, ".kicad_pro"), companion(e.path, ".kicad_dru")})
                if (same(session, path) || same(report, path)) throw std::invalid_argument("Output aliases an input");
        }
    }

    void route(const Entry& entry, const DocumentRoute& request, DocumentResult& result,
               ProgressMailbox& progress) const {
        auto& cache = *entry.cache;
        if (read_snapshot(entry.path, cache.source.rules) != cache.source)
            throw std::invalid_argument("Document changed. Open it again.");
        validate_outputs(request);
        auto opt = cache.source.options();
        opt.only_nets = request.only_nets;
        opt.threads = request.threads;
        opt.max_expansions = request.max_expansions;
        for (const auto& name : opt.only_nets)
            if (cache.board.net_index(name) < 0) throw std::invalid_argument("Unknown net " + name);
        result.board_cache_hit = true;
        opt.cancel = stop_requested;
        opt.cancel_poll_ms = 10;
        std::vector<activity::Region> regions;
        std::optional<Progress> negotiation;
        if (overlay) {
            // The router reports the pass counters just before the checkpoint
            // for that pass. Publish both together. Later phases show the last
            // complete snapshot until the next checkpoint replaces it.
            opt.checkpoint = true;
            opt.on_checkpoint = [&](const RouteResult& snapshot, const std::string&, int pass) {
                regions = wire_regions(snapshot);
                if (negotiation && negotiation->pass == pass) {
                    progress.publish(*negotiation, regions);
                    negotiation.reset();
                }
            };
        }
        opt.progress = [&](const Progress& p) {
            if (overlay && p.phase == "negotiate") negotiation = p;
            else progress.publish(p, regions);
        };
        detail::SessionGridRequest grid{&cache.board, cache.grid, {}};
        const auto routed = detail::route_with_session_grid(grid, opt);
        result.grid_cache_hit = grid.hit;
        result.connections = routed.connections;
        result.connections_routed = routed.connections_routed;
        result.expansions = routed.expansions;
        if (stop_requested()) throw std::runtime_error("cancelled");
        std::ostringstream session;
        write_ses(session, cache.board, routed, fs::path(request.session).filename().string(),
                  entry.path.filename().string());
        if (routed.connections_routed < routed.connections || !cache.board.pins_not_found.empty()) {
            result.status = JobStatus::Partial;
            result.exit_code = kExitPartial;
        }
        // Publication is the commit point. A late cancel cannot retract a file.
        if (stop_requested()) throw std::runtime_error("cancelled");
        publish(result, "session", request.session, session.view());
        auto report = result;
        report.artifacts.emplace("report", request.report);
        publish(result, "report", request.report, serialize_document_result(report) + "\n");
        if (!grid.replacement.cells.empty() && !routed.stopped_early) cache.grid = std::move(grid.replacement);
    }

    DocumentResult run(const Message& request, ProgressMailbox& progress, std::ostream& err) {
        DocumentResult result;
        result.document = request.route.document;
        try {
            if (request.kind == Kind::OpenDocument) {
                open(request, result, err);
            } else {
                auto entry = std::find_if(entries.begin(), entries.end(), [&](const Entry& e) {
                    return e.document.document_id == result.document.document_id;
                });
                if (entry == entries.end()) throw std::invalid_argument("Unknown document ID");
                if (entry->document != result.document) throw std::invalid_argument("Stale document revision");
                result.fingerprint = entry->cache->fingerprint;
                if (request.kind == Kind::CloseDocument) entries.erase(entry);
                else route(*entry, request.route, result, progress);
            }
        } catch (const std::exception& e) {
            const bool cancelled = stop_requested() && result.artifacts.empty();
            result.status = cancelled ? JobStatus::Cancelled : JobStatus::Error;
            result.exit_code = cancelled ? kExitPartial : kExitError;
            result.error = cancelled ? "cancelled" : e.what();
        }
        return result;
    }
};

void process(const Message& request, Pipe events, Documents& documents, std::ostream& out, std::ostream& err) {
    Message reply(Kind::Result, request.id);
    if (request.kind == Kind::OpenDocument || request.kind == Kind::RouteDocument || request.kind == Kind::CloseDocument) {
        ProgressMailbox progress;
        auto task = std::async(std::launch::async, [&] {
            struct Finish {
                ProgressMailbox& mailbox;
                ~Finish() { mailbox.finish(); }
            } finish{progress};
            return documents.run(request, progress, err);
        });
        try {
            progress.send(request, events);
            reply.document_result = task.get();
        } catch (...) {
            request_stop();
            throw;
        }
    } else if (request.kind == Kind::RunJob) {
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
        if (reply.document_result) {
            auto& result = reply.document_result.emplace();
            result.document = request.route.document;
            result.status = JobStatus::Error;
            result.exit_code = kExitError;
            result.error = e.what();
        } else {
            reply.result = JobResult{};
            reply.result.status = JobStatus::Error;
            reply.result.exit_code = kExitError;
            reply.result.error = e.what();
        }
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
        auto handshake = decode(*hello);
        if (handshake.kind != Kind::Hello) throw std::invalid_argument("Expected worker hello");
        handshake.kind = Kind::Ready;
        write_frame(events, encode(handshake));
        Documents documents;
        documents.overlay = handshake.overlay;
        while (auto frame = read_frame(requests, token)) {
            const auto request = decode(*frame);
            if (request.kind != Kind::Ping && request.kind != Kind::RunJob && request.kind != Kind::Shutdown &&
                request.kind != Kind::OpenDocument && request.kind != Kind::CloseDocument && request.kind != Kind::RouteDocument)
                throw std::invalid_argument("Expected worker request");
            control.begin(request.id);
            process(request, events, documents, out, err);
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
