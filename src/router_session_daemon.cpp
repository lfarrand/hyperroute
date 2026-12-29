// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/router_session_daemon.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <poll.h>
#include <unistd.h>
#endif

#include "aperture_check.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/input_facts.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {
using Json = detail::JsonValue;
using Clock = std::chrono::steady_clock;
using detail::plot_json_string;

struct Rules {
    double min_clearance_um, edge_clearance_um, hole_clearance_um, hole_to_hole_um;
    bool operator==(const Rules&) const = default;
};

struct Cache {
    // Compare the full input and effective rule values. A digest collision or
    // an editor that reuses a file name must never give us a different board.
    std::string dsn;
    Rules rules;
    Board board;
    detail::SessionGrid grid;
};

thread_local detail::SessionGridRequest* active = nullptr;

struct RouteScope {
    detail::SessionGridRequest* previous;
    explicit RouteScope(detail::SessionGridRequest& grid) : previous(std::exchange(active, &grid)) {}
    ~RouteScope() { active = previous; }
};

std::string command(const Json& request) {
    const auto it = request.obj_val.find("cmd");
    return it == request.obj_val.end() ? "" : it->second.str_val;
}

// StrictJsonParser decodes escapes but passes raw bytes through. Reject bad
// UTF-8 before a quoted name or a parser diagnostic can corrupt a reply.
bool valid_text(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i++]);
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        const std::size_t count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (count > text.size() - i) return false;
        const auto second = static_cast<unsigned char>(text[i]);
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ||
            (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90)) return false;
        for (std::size_t n = 0; n < count; ++n)
            if ((text[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

enum class Read { Data, Wait, Closed };

// Do not use getline on a pipe. A partial line must not defeat the idle
// deadline, and a blocked reader thread would outlive the editor.
Read read_chunk(std::istream& in, std::string& bytes, int wait_ms) {
    char buf[16384];
    if (&in == &std::cin) {
#ifdef _WIN32
        const auto handle = GetStdHandle(STD_INPUT_HANDLE);
        DWORD n = 0;
        if (GetFileType(handle) == FILE_TYPE_PIPE) {
            if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &n, nullptr)) return Read::Closed;
            if (!n) {
                Sleep(static_cast<DWORD>(std::min(10, wait_ms)));
                return Read::Wait;
            }
        } else if (GetFileType(handle) != FILE_TYPE_DISK) {
            return Read::Closed;
        }
        if (!ReadFile(handle, buf, sizeof(buf), &n, nullptr) || !n) return Read::Closed;
#else
        pollfd fds[] = {{STDIN_FILENO, POLLIN, 0}, {STDOUT_FILENO, 0, 0}};
        const int ready = poll(fds, 2, wait_ms);
        if (!ready || (ready < 0 && errno == EINTR)) return Read::Wait;
        if (ready < 0 || fds[1].revents) return Read::Closed;
        const auto n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) return Read::Wait;
        if (n <= 0) return Read::Closed;
#endif
        bytes.append(buf, static_cast<std::size_t>(n));
    } else {
        if (!in) return Read::Closed;
        const auto available = in.rdbuf()->in_avail();
        if (available < 0) return Read::Closed;
        if (!available) {
            if (dynamic_cast<std::stringbuf*>(in.rdbuf()) || dynamic_cast<std::filebuf*>(in.rdbuf()))
                return Read::Closed;
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(10, wait_ms)));
            return Read::Wait;
        }
        const auto n = in.rdbuf()->sgetn(buf, std::min<std::streamsize>(available, sizeof(buf)));
        if (!n) return Read::Closed;
        bytes.append(buf, static_cast<std::size_t>(n));
    }
    return Read::Data;
}

struct Input {
    std::istream& stream;
    std::string pending;
    std::mutex mutex;
    bool closed = false;
    bool interrupted = false;
    bool queued = false;

    explicit Input(std::istream& in) : stream(in) {}

    // Only look ahead for a control message. Leave it in the queue so that
    // every command gets one reply in order. Router workers can call cancel.
    bool cancel() {
        std::lock_guard lock(mutex);
        if (closed || interrupted) return true;
        if (queued) return false;
        if (pending.size() > InputBudget{}.bytes) return false;
        if (pending.find('\n') == std::string::npos) {
            const auto state = read_chunk(stream, pending, 0);
            // A finite buffer supplies a complete batch. A pipe also signals
            // whether the editor is still there to collect this route.
            closed = &stream == &std::cin && state == Read::Closed;
        }
        const auto end = pending.find('\n');
        if (end != std::string::npos) {
            queued = true;
            Json next;
            std::string error;
            if (detail::StrictJsonParser(std::string_view(pending).substr(0, end)).parse(next, error) &&
                next.obj_val.size() == 1)
                interrupted = command(next) == "cancel";
        }
        return closed || interrupted;
    }
};

std::string route(Json& request, std::unique_ptr<Cache>& cache, Input& input) {
    RouterOptions opt;
    std::string design = "board.dsn", session = "board.ses";
    std::string dsn;
    for (auto& [key, v] : request.obj_val) {
        if (key == "cmd") continue;
        if (key == "only_nets") {
            if (v.kind != Json::Kind::Array) throw std::invalid_argument("only_nets must be an array");
            for (auto& name : v.arr_val) {
                if (name.str_val.empty()) throw std::invalid_argument("Each net needs a name");
                opt.only_nets.push_back(std::move(name.str_val));
            }
        } else if (key == "dsn" || key == "base_design" || key == "session_name") {
            if (v.str_val.empty()) throw std::invalid_argument("Expected a nonempty string for " + key);
            if (key == "dsn") dsn = std::move(v.str_val);
            if (key == "base_design") design = std::move(v.str_val);
            if (key == "session_name") session = std::move(v.str_val);
        } else {
            double* rule = nullptr;
            if (key == "min_clearance_um") rule = &opt.min_clearance_um;
            if (key == "edge_clearance_um") rule = &opt.edge_clearance_um;
            if (key == "hole_clearance_um") rule = &opt.hole_clearance_um;
            if (key == "hole_to_hole_um") rule = &opt.hole_to_hole_um;
            if (!rule) throw std::invalid_argument("Unknown field " + key);
            if (v.kind != Json::Kind::Number || v.num_val < 0 || v.num_val > 1e6)
                throw std::invalid_argument("Invalid length for " + key);
            *rule = v.num_val;
        }
    }
    if (dsn.empty()) throw std::invalid_argument("A route needs dsn");
    const Rules rules{opt.min_clearance_um, opt.edge_clearance_um, opt.hole_clearance_um, opt.hole_to_hole_um};
    const bool hit = cache && cache->rules == rules && cache->dsn == dsn;
    std::unique_ptr<Cache> candidate;
    if (!hit) {
        candidate = std::make_unique<Cache>();
        candidate->board = read_dsn(dsn);
        candidate->dsn = std::move(dsn);
        candidate->rules = rules;
    }
    Cache& entry = hit ? *cache : *candidate;
    for (const auto& name : opt.only_nets)
        if (entry.board.net_index(name) < 0) throw std::invalid_argument("Unknown net " + name);
    detail::SessionGridRequest grid{&entry.board, entry.grid, {}};
    opt.cancel = [&input] { return input.cancel(); };
    opt.cancel_poll_ms = 10;
    const auto result = detail::route_with_session_grid(grid, opt);
    if (input.cancel()) return R"({"ok":false,"error":"cancelled"})";
    std::ostringstream ses;
    write_ses(ses, entry.board, result, session, design);
    std::ostringstream reply;
    reply << R"({"ok":true,"board_hit":)" << std::boolalpha << hit
          << R"(,"grid_hit":)" << grid.hit
          << R"(,"report":{"connections":)" << result.connections
          << R"(,"connections_routed":)" << result.connections_routed
          << R"(,"expansions":)" << result.expansions
          << R"(},"ses":)" << plot_json_string(ses.str()) << '}';
    if (!grid.replacement.cells.empty()) entry.grid = std::move(grid.replacement);
    if (candidate) cache = std::move(candidate);
    return reply.str();
}
}  // namespace

detail::SessionGridRequest* detail::session_grid_for(const Board* board) {
    return active && active->board == board ? active : nullptr;
}

RouteResult detail::route_with_session_grid(SessionGridRequest& grid, const RouterOptions& options) {
    RouteScope scope(grid);
    return route_board(*grid.board, options);
}

SessionExit run_router_session(std::istream& in, std::ostream& out, int idle_timeout_ms) {
    std::unique_ptr<Cache> cache;
    Input input(in);
    for (;;) {
        const auto deadline = Clock::now() + std::chrono::milliseconds(idle_timeout_ms);
        std::size_t end, start = 0;
        bool oversized = false;
        while ((end = input.pending.find('\n', start)) == std::string::npos) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) return SessionExit::Idle;
            if (input.pending.size() > InputBudget{}.bytes) {
                oversized = true;
                input.pending.clear();
            }
            start = input.pending.size();
            if (read_chunk(in, input.pending, static_cast<int>(left)) == Read::Closed) return SessionExit::EndOfInput;
        }
        std::string line = std::move(input.pending);
        input.pending = line.substr(end + 1);
        line.resize(end);
        input.interrupted = false;
        input.queued = false;
        bool shutdown = false;
        std::string reply;
        try {
            Json request;
            std::string error;
            if (oversized || end > InputBudget{}.bytes) throw std::length_error("Request exceeds the input limit");
            if (!valid_text(line)) throw std::invalid_argument("Invalid UTF-8");
            if (!detail::StrictJsonParser(line).parse(request, error)) throw std::invalid_argument(error);
            const auto cmd = command(request);
            if (cmd == "route") {
                reply = route(request, cache, input);
            } else if ((cmd == "cancel" || cmd == "shutdown") && request.obj_val.size() == 1) {
                shutdown = cmd == "shutdown";
                reply = R"({"ok":true,"cmd":")" + cmd + R"("})";
            } else {
                throw std::invalid_argument("Expected route, cancel or shutdown");
            }
        } catch (const std::exception& e) {
            const auto message = valid_text(e.what()) ? e.what() : "Invalid UTF-8 in diagnostic";
            reply = R"({"ok":false,"error":)" + plot_json_string(message) + "}";
        }
        if (input.closed) return SessionExit::EndOfInput;
        try {
            if (!(out << reply << '\n' << std::flush)) return SessionExit::BrokenPipe;
        } catch (const std::ios_base::failure&) {
            return SessionExit::BrokenPipe;
        }
        if (shutdown) return SessionExit::Shutdown;
    }
}

int run_editor_session(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    int timeout = 300000;
    if (args.size() > 1) {
        const auto& arg = args[1];
        const auto end = arg.data() + arg.size();
        const auto parsed = std::from_chars(arg.data(), end, timeout);
        if (args.size() != 2 || parsed.ec != std::errc{} || parsed.ptr != end || timeout <= 0) {
            err << "Usage: hyperroute session [positive idle_timeout_ms]\n";
            return kExitUsage;
        }
    }
#ifndef _WIN32
    const auto previous = std::signal(SIGPIPE, SIG_IGN);
    const auto reason = run_router_session(std::cin, out, timeout);
    // On BSD/macOS libc, a failed stdout flush can leave unwritten bytes in
    // stdio's buffer that exit() flushes again. Keep SIGPIPE ignored when
    // std::cout broke so process teardown cannot terminate with SIGPIPE.
    if (reason != SessionExit::BrokenPipe || &out != &std::cout)
        std::signal(SIGPIPE, previous);
#else
    run_router_session(std::cin, out, timeout);
#endif
    return kExitOk;
}
}  // namespace kr
