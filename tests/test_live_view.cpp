// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/live_view.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

// Minimal cross-platform loopback TCP client for testing LiveViewServer over real sockets.
std::string loopback_http(int port, const std::string& raw_request) {
#ifdef _WIN32
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, 0);
    REQUIRE(s != INVALID_SOCKET);
#else
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    REQUIRE(s >= 0);
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    const int rc = ::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    REQUIRE(rc == 0);

    std::size_t sent = 0;
    while (sent < raw_request.size()) {
#ifdef _WIN32
        const int n = ::send(s, raw_request.data() + sent, static_cast<int>(raw_request.size() - sent), 0);
#else
        const ssize_t n = ::send(s, raw_request.data() + sent, raw_request.size() - sent, 0);
#endif
        REQUIRE(n > 0);
        sent += static_cast<std::size_t>(n);
    }

    std::string response;
    char buf[4096];
    for (;;) {
#ifdef _WIN32
        const int n = ::recv(s, buf, static_cast<int>(sizeof(buf)), 0);
#else
        const ssize_t n = ::recv(s, buf, sizeof(buf), 0);
#endif
        if (n <= 0) break;
        response.append(buf, static_cast<std::size_t>(n));
    }
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
    return response;
}

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream o;
    write_ses(o, b, r, "out.ses", "in.dsn");
    return o.str();
}

// Multi-net crossing board with both front and back SMD pads so negotiation uses multiple passes and vias.
std::string crossing_board_dsn() {
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.comps = {
        {"SMD1", "L1", 3000, 3000}, {"SMD1", "L2", 3000, 6000}, {"SMD1", "L3", 3000, 9000}, {"SMD1", "L4", 3000, 12000},
        {"SMD1", "R1", 21000, 3000}, {"SMD1", "R2", 21000, 6000}, {"SMD1", "R3", 21000, 9000}, {"SMD1", "R4", 21000, 12000},
        {"SMD1", "T1", 9000, 14000, "front"}, {"SMD1", "B1", 15000, 2000, "back"},
    };
    s.nets = {
        {"N1", {"L1-1", "R4-1"}},
        {"N2", {"L2-1", "R3-1"}},
        {"N3", {"L3-1", "R2-1"}},
        {"N4", {"L4-1", "R1-1"}},
        {"CLK", {"T1-1", "B1-1"}},
    };
    return krtest::make_dsn(s);
}

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("kr_live_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string file(const std::string& name, const std::string& content) const {
        auto p = path / name;
        std::ofstream(p, std::ios::binary) << content;
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

}  // namespace

TEST_CASE("live_view: loopback HTTP server serves UI, JSON state, stop and error codes", "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());

    LiveViewServer server;
    // Before start(), state_json() returns a valid empty-state JSON document.
    CHECK_THAT(server.state_json(), ContainsSubstring("\"phase\":\"idle\""));
    CHECK_FALSE(server.running());

    // Invalid ports are rejected cleanly.
    std::string err;
    CHECK_FALSE(server.start(board, -1, &err));
    CHECK_THAT(err, ContainsSubstring("between 0 and 65535"));
    CHECK_FALSE(server.start(board, 70000, &err));

    REQUIRE(server.start(board, 0, &err));
    CHECK(server.running());
    const int port = server.port();
    REQUIRE(port > 0);
    REQUIRE(port <= 65535);
    CHECK(server.url() == "http://127.0.0.1:" + std::to_string(port) + "/");

    // Starting a second time while running fails cleanly.
    CHECK_FALSE(server.start(board, 0, &err));
    CHECK_THAT(err, ContainsSubstring("already running"));

    // Binding another server to the same active port fails cleanly.
    LiveViewServer conflict_server;
    CHECK_FALSE(conflict_server.start(board, port, &err));
    CHECK_FALSE(err.empty());

    // Publish a snapshot with segments, vias, airlines, and special log/number edge cases.
    LiveSnapshot snap;
    snap.phase = "negotiate";
    snap.pass = 2;
    snap.connections_routed = 3;
    snap.connections_total = 5;
    snap.nets_in_conflict = 1;
    snap.vias = 1;
    snap.expansions = 12345;
    snap.seconds = 0.25;
    snap.segments.push_back({0, 0, 250.0, 3000.0, 3000.0, 12000.5, 3000.0});
    snap.segments.push_back({1, 1, std::numeric_limits<double>::quiet_NaN(), 3000.0, 6000.0, 15000.0, 6000.0});
    snap.vias_list.push_back({0, 12000.5, 3000.0, 600.0});
    snap.airlines.push_back({2, 3000.0, 9000.0, 21000.0, 6000.0});
    server.publish(snap);
    server.append_log("");  // ignored
    server.append_log("pass 2: quote \"test\" \\ slash\nline\rtab\t\x01end");
    for (int i = 0; i < 205; ++i) server.append_log("log line " + std::to_string(i));

    // GET / returns 200 OK HTML5 Canvas UI.
    const std::string r_root = loopback_http(port, "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    CHECK_THAT(r_root, ContainsSubstring("HTTP/1.1 200 OK"));
    CHECK_THAT(r_root, ContainsSubstring("Content-Type: text/html; charset=utf-8"));
    CHECK_THAT(r_root, ContainsSubstring("<canvas id=\"board\">"));
    CHECK_THAT(r_root, ContainsSubstring("/api/state"));
    CHECK_THAT(r_root, ContainsSubstring("/api/stop"));
    CHECK_THAT(r_root, ContainsSubstring("Stop (keep best result)"));

    // GET /index.html also works.
    const std::string r_idx = loopback_http(port, "GET /index.html HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    CHECK_THAT(r_idx, ContainsSubstring("HTTP/1.1 200 OK"));

    // GET /api/state (with query string) returns full JSON state.
    const std::string r_state = loopback_http(port, "GET /api/state?t=99 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    CHECK_THAT(r_state, ContainsSubstring("HTTP/1.1 200 OK"));
    CHECK_THAT(r_state, ContainsSubstring("Content-Type: application/json; charset=utf-8"));
    CHECK_THAT(r_state, ContainsSubstring("\"phase\":\"negotiate\""));
    CHECK_THAT(r_state, ContainsSubstring("\"pass\":2"));
    CHECK_THAT(r_state, ContainsSubstring("\"connections_routed\":3"));
    CHECK_THAT(r_state, ContainsSubstring("\"connections_total\":5"));
    CHECK_THAT(r_state, ContainsSubstring("\"unrouted\":2"));
    CHECK_THAT(r_state, ContainsSubstring("\"nets_in_conflict\":1"));
    CHECK_THAT(r_state, ContainsSubstring("\"expansions\":12345"));
    CHECK_THAT(r_state, ContainsSubstring("\"stopped\":false"));
    CHECK_THAT(r_state, ContainsSubstring("\"segments\":[[0,0,250,3000,3000,12000.5,3000]"));
    CHECK_THAT(r_state, ContainsSubstring("\"vias\":[[0,12000.5,3000,600]]"));
    CHECK_THAT(r_state, ContainsSubstring("\"airlines\":[[2,3000,9000,21000,6000]]"));
    CHECK_THAT(r_state, ContainsSubstring("\"history\":[{\"phase\":\"negotiate\""));
    CHECK_THAT(r_state, ContainsSubstring("\"F.Cu\""));
    CHECK_THAT(r_state, ContainsSubstring("\"CLK\""));

    // Method & path error checks.
    CHECK_THAT(loopback_http(port, "GET /nope HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
               ContainsSubstring("HTTP/1.1 404 Not Found"));
    CHECK_THAT(loopback_http(port, "GET /api/stop HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
               ContainsSubstring("HTTP/1.1 405 Method Not Allowed"));
    CHECK_THAT(loopback_http(port, "POST / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
               ContainsSubstring("HTTP/1.1 405 Method Not Allowed"));
    CHECK_THAT(loopback_http(port, "POST /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
               ContainsSubstring("HTTP/1.1 405 Method Not Allowed"));
    CHECK_THAT(loopback_http(port, "MALFORMED\r\n\r\n"), ContainsSubstring("HTTP/1.1 400 Bad Request"));

    // POST /api/stop flips stop_requested() to true and is reflected in /api/state.
    CHECK_FALSE(server.stop_requested());
    const std::string r_stop = loopback_http(port, "POST /api/stop HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n");
    CHECK_THAT(r_stop, ContainsSubstring("HTTP/1.1 200 OK"));
    CHECK_THAT(r_stop, ContainsSubstring("{\"stopped\":true}"));
    CHECK(server.stop_requested());
    const std::string r_state_after = loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    CHECK_THAT(r_state_after, ContainsSubstring("\"stopped\":true"));
    CHECK_THAT(r_state_after, ContainsSubstring("stop requested by user"));

    // Clean idempotent shutdown.
    server.stop();
    CHECK_FALSE(server.running());
    server.stop();

    // Empty board (no outline, no pads) falls back cleanly to a default viewport bbox.
    Board empty_board;
    REQUIRE(server.start(empty_board, 0));
    CHECK_THAT(server.state_json(), ContainsSubstring("\"bbox\":[0,0,10000,10000]"));
    server.stop();
}

TEST_CASE("live_view: routing with --live produces byte-identical .ses and exact expansions", "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());
    RouterOptions base_opt;
    base_opt.edge_clearance_um = 300;
    base_opt.threads = 2;

    RouteResult baseline = route_board(board, base_opt);
    REQUIRE(baseline.connections == 5);
    REQUIRE(baseline.connections_routed == 5);
    REQUIRE(verify_routes(board, baseline, base_opt).empty());
    for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni)
        CHECK(krtest::copper_connected(board, baseline, ni));
    const std::string baseline_ses = render_ses(board, baseline);

    // 1. Externally owned LiveViewServer attached via opt.live_view.
    LiveViewServer server;
    REQUIRE(server.start(board, 0));
    RouterOptions live_opt = base_opt;
    live_opt.live_view = &server;

    RouteResult live_res = route_board(board, live_opt);
    CHECK(live_res.connections_routed == baseline.connections_routed);
    CHECK(live_res.expansions == baseline.expansions);
    CHECK(live_res.searches == baseline.searches);
    CHECK(live_res.iterations == baseline.iterations);
    CHECK_FALSE(live_res.stopped_early);
    CHECK(render_ses(board, live_res) == baseline_ses);
    CHECK(verify_routes(board, live_res, live_opt).empty());

    // Live viewer state captured routing snapshots and final done state.
    const std::string state = loopback_http(server.port(), "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    CHECK_THAT(state, ContainsSubstring("\"phase\":\"done\""));
    CHECK_THAT(state, ContainsSubstring("\"done\":true"));
    CHECK_THAT(state, ContainsSubstring("\"connections_routed\":5"));
    CHECK_THAT(state, ContainsSubstring("\"unrouted\":0"));
    CHECK_THAT(state, ContainsSubstring("\"phase\":\"setup\""));
    CHECK_THAT(state, ContainsSubstring("\"phase\":\"negotiate\""));
    server.stop();

    // 2. Self-managed LiveViewServer via opt.live = true, opt.live_port = 0.
    RouterOptions auto_opt = base_opt;
    auto_opt.live = true;
    auto_opt.live_port = 0;
    RouteResult auto_res = route_board(board, auto_opt);
    CHECK(auto_res.expansions == baseline.expansions);
    CHECK(auto_res.searches == baseline.searches);
    CHECK(render_ses(board, auto_res) == baseline_ses);

    // 3. Self-managed LiveViewServer fails loudly (throws) when port is already bound.
    LiveViewServer busy;
    REQUIRE(busy.start(board, 0));
    RouterOptions fail_opt = base_opt;
    fail_opt.live = true;
    fail_opt.live_port = busy.port();
    CHECK_THROWS_AS(route_board(board, fail_opt), std::runtime_error);
    busy.stop();
}

TEST_CASE("live_view: POST /api/stop halts routing cleanly at pass boundary with valid copper", "[live_view]") {
    // Congested 1-layer board with crossing nets so negotiation cannot finish in 1 pass,
    // ensuring pass 1 triggers the stop cleanly while keeping valid verified copper.
    krtest::BoardSpec s;
    s.w = 22000;
    s.h = 14000;
    s.layers = 1;
    s.with_via = false;
    s.comps = {
        {"SMD1", "A1", 3000, 3000}, {"SMD1", "A2", 19000, 11000},
        {"SMD1", "B1", 3000, 11000}, {"SMD1", "B2", 19000, 3000},
        {"SMD1", "C1", 3000, 7000}, {"SMD1", "C2", 19000, 7000},
    };
    s.nets = {
        {"NET_A", {"A1-1", "A2-1"}},
        {"NET_B", {"B1-1", "B2-1"}},
        {"NET_C", {"C1-1", "C2-1"}},
    };
    Board board = read_dsn(krtest::make_dsn(s));

    // A. Stop triggered via real POST /api/stop during pass 1.
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));
        const int port = server.port();

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 20;
        opt.live_view = &server;
        bool posted = false;
        opt.progress = [&](const Progress& p) {
            if (!posted && p.phase == "negotiate" && p.pass == 1) {
                posted = true;
                const std::string resp =
                    loopback_http(port, "POST /api/stop HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n");
                CHECK_THAT(resp, ContainsSubstring("HTTP/1.1 200 OK"));
            }
        };

        RouteResult res = route_board(board, opt);
        CHECK(posted);
        CHECK(res.stopped_early);
        CHECK(res.iterations == 1);
        CHECK(verify_routes(board, res, opt).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni)
            if (res.nets[ni].complete()) CHECK(krtest::copper_connected(board, res, ni));
        // Unrouted net produces airlines in final snapshot.
        const std::string st = server.state_json();
        CHECK_THAT(st, ContainsSubstring("\"stopped\":true"));
        CHECK_THAT(st, ContainsSubstring("\"done\":true"));
        if (res.connections_routed < res.connections) {
            CHECK_THAT(st, !ContainsSubstring("\"airlines\":[]"));
        }
        server.stop();
    }

    // B. Stop already requested before route_board() begins.
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));
        server.request_stop();

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.live_view = &server;
        RouteResult res = route_board(board, opt);
        CHECK(res.stopped_early);
        CHECK(res.iterations == 0);
        CHECK(verify_routes(board, res, opt).empty());
        server.stop();
    }

    // C. Stop requested at repair / cleanup phase boundary.
    {
        Board multi = read_dsn(crossing_board_dsn());
        LiveViewServer server;
        REQUIRE(server.start(multi, 0));

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.live_view = &server;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "repair") server.request_stop();
        };
        RouteResult res = route_board(multi, opt);
        CHECK(res.stopped_early);
        CHECK(verify_routes(multi, res, opt).empty());
        for (int ni = 0; ni < static_cast<int>(multi.nets.size()); ++ni)
            if (res.nets[ni].complete()) CHECK(krtest::copper_connected(multi, res, ni));
        server.stop();
    }

    // D. Partially routed 3-pad net (one pad boxed in by keepout) emits remaining airlines cleanly.
    {
        krtest::BoardSpec ps;
        ps.w = 20000;
        ps.h = 12000;
        ps.layers = 2;
        ps.comps = {{"SMD1", "P1", 3000, 6000}, {"SMD1", "P2", 10000, 6000}, {"SMD1", "P3", 17000, 6000}};
        ps.nets = {{"PARTIAL", {"P1-1", "P2-1", "P3-1"}}};
        ps.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 15500 4500 18500 4500 18500 7500 15500 7500))\n"
            "    (keepout \"\" (polygon B.Cu 0 15500 4500 18500 4500 18500 7500 15500 7500))\n";
        Board pb = read_dsn(krtest::make_dsn(ps));
        LiveViewServer server;
        REQUIRE(server.start(pb, 0));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.live_view = &server;
        RouteResult res = route_board(pb, opt);
        CHECK(res.connections == 2);
        CHECK(res.connections_routed == 1);
        CHECK(verify_routes(pb, res, opt).empty());
        const std::string st = server.state_json();
        CHECK_THAT(st, ContainsSubstring("\"unrouted\":1"));
        CHECK_THAT(st, !ContainsSubstring("\"airlines\":[]"));
        server.stop();
    }
}

TEST_CASE("live_view: CLI --live and --live-port options and byte-identical output", "[live_view][cli]") {
    TempDir d;
    const std::string dsn = d.file("cross.dsn", crossing_board_dsn());
    fs::create_directories(d.path / "base");
    fs::create_directories(d.path / "live");
    fs::create_directories(d.path / "live_eq");
    const std::string ses_base = (d.path / "base" / "out.ses").string();
    const std::string ses_live = (d.path / "live" / "out.ses").string();
    const std::string ses_eq = (d.path / "live_eq" / "out.ses").string();

    auto run = [](std::vector<std::string> args) {
        std::ostringstream o, e;
        int c = run_cli(args, o, e);
        return std::tuple<int, std::string, std::string>{c, o.str(), e.str()};
    };

    auto [c0, o0, e0] = run({"--input", dsn, "--output", ses_base, "--edge-clearance-um", "300"});
    REQUIRE(c0 == kExitOk);

    auto [c1, o1, e1] = run({"--input", dsn, "--output", ses_live, "--edge-clearance-um", "300", "--live", "--live-port", "0"});
    REQUIRE(c1 == kExitOk);
    CHECK_THAT(e1, ContainsSubstring("Live viewer: http://127.0.0.1:"));
    CHECK(read_file(ses_live) == read_file(ses_base));

    auto [c2, o2, e2] = run({"--input", dsn, "--output", ses_eq, "--edge-clearance-um", "300", "--live=0"});
    REQUIRE(c2 == kExitOk);
    CHECK_THAT(e2, ContainsSubstring("Live viewer: http://127.0.0.1:"));
    CHECK(read_file(ses_eq) == read_file(ses_base));

    // Usage validation.
    CHECK(std::get<0>(run({"--live-port", "-1"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live-port", "70000"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live-port", "1.5"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live-port", "abc"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live-port"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live=abc"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live=70000"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live=-1"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live=1.5"})) == kExitUsage);

    // Port conflict produces a clean CLI error (never hidden).
    Board board = read_dsn(crossing_board_dsn());
    LiveViewServer busy;
    REQUIRE(busy.start(board, 0));
    auto [cb, ob, eb] = run({"--input", dsn, "--output", d.at("busy.ses"), "--live", "--live-port", std::to_string(busy.port())});
    CHECK(cb == kExitError);
    CHECK_THAT(eb, ContainsSubstring("live viewer failed to start"));
    busy.stop();
}
