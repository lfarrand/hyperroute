// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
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
#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <netinet/in.h>
#include <spawn.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/live_view.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "scene_export.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
using ClientSock = SOCKET;
constexpr ClientSock kBadClientSock = INVALID_SOCKET;
void close_client_sock(ClientSock s) {
    if (s != kBadClientSock) closesocket(s);
}
#else
using ClientSock = int;
constexpr ClientSock kBadClientSock = -1;
void close_client_sock(ClientSock s) {
    if (s != kBadClientSock) ::close(s);
}
#endif

ClientSock connect_loopback(int port) {
    ClientSock s = ::socket(AF_INET, SOCK_STREAM, 0);
    REQUIRE(s != kBadClientSock);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    const int rc = ::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    REQUIRE(rc == 0);
    return s;
}

// Thread-safe loopback TCP helper that never calls Catch2 assertions (safe from std::thread).
bool try_loopback_http(int port, const std::string& raw_request, std::string& response, std::string& err) {
    response.clear();
    err.clear();
    ClientSock s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == kBadClientSock) {
        err = "socket() failed";
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        err = "connect(127.0.0.1:" + std::to_string(port) + ") failed";
        close_client_sock(s);
        return false;
    }
    std::size_t sent = 0;
    while (sent < raw_request.size()) {
#ifdef _WIN32
        const int n = ::send(s, raw_request.data() + sent, static_cast<int>(raw_request.size() - sent), 0);
#else
        const ssize_t n = ::send(s, raw_request.data() + sent, raw_request.size() - sent, 0);
#endif
        if (n <= 0) {
            err = "send() failed";
            close_client_sock(s);
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }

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
    close_client_sock(s);
    return true;
}

// Minimal cross-platform loopback TCP client for testing LiveViewServer over real sockets (main thread).
std::string loopback_http(int port, const std::string& raw_request) {
    std::string response;
    std::string err;
    const bool ok = try_loopback_http(port, raw_request, response, err);
    INFO(err);
    REQUIRE(ok);
    return response;
}

std::string post_stop_req(int port, const std::string& token) {
    return "POST /api/stop HTTP/1.1\r\n"
           "Host: 127.0.0.1:" + std::to_string(port) + "\r\n"
           "Origin: http://127.0.0.1:" + std::to_string(port) + "\r\n"
           "X-HyperRoute-Token: " + token + "\r\n"
           "Content-Length: 0\r\n\r\n";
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
    const std::string token = server.stop_token();
    REQUIRE(token.size() == 32);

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

    // GET / returns 200 OK HTML5 Canvas UI with injected CSRF token and disconnect badge distinction.
    const std::string r_root =
        loopback_http(port, "GET / HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n\r\n");
    CHECK_THAT(r_root, ContainsSubstring("HTTP/1.1 200 OK"));
    CHECK_THAT(r_root, ContainsSubstring("Content-Type: text/html; charset=utf-8"));
    CHECK_THAT(r_root, ContainsSubstring("X-Frame-Options: DENY"));
    CHECK_THAT(r_root, ContainsSubstring("Content-Security-Policy: frame-ancestors 'none'"));
    CHECK_THAT(r_root, ContainsSubstring("<canvas id=\"board\" tabindex=\"0\""));
    CHECK_THAT(r_root, ContainsSubstring("globalThis.HR2D ="));
    CHECK_THAT(r_root, ContainsSubstring("/api/state"));
    CHECK_THAT(r_root, ContainsSubstring("/api/stop"));
    CHECK_THAT(r_root, ContainsSubstring("Stop (keep best result)"));
    CHECK_THAT(r_root, ContainsSubstring("const STOP_TOKEN = \"" + token + "\""));
    CHECK_THAT(r_root, ContainsSubstring("X-HyperRoute-Token"));
    CHECK_THAT(r_root, ContainsSubstring("disconnected (unconfirmed final state)"));
    CHECK_THAT(r_root, ContainsSubstring("pollSeq"));
    CHECK_THAT(r_root, ContainsSubstring("appliedSeq"));
    // Terminal done:true snapshots bypass stale-sequence discard; transient errors advance appliedSeq and keep retrying.
    CHECK_THAT(r_root, ContainsSubstring("if (!next.done && seq < appliedSeq) return;"));
    CHECK_THAT(r_root, ContainsSubstring("appliedSeq = Math.max(appliedSeq, seq);"));
    CHECK_THAT(r_root, ContainsSubstring("appliedSeq = seq;"));
    CHECK_THAT(r_root, ContainsSubstring("ctx.fill('evenodd')"));
    CHECK_THAT(r_root, ContainsSubstring("state.board.cutouts"));
    CHECK_THAT(r_root, ContainsSubstring("const [net, x, y, dia, lf, lt] = v;"));
    // WebGL2 3D Ray-Traced PCB UI & controls, plus XSS-safe alphabetical netSelect dropdown.
    CHECK_THAT(r_root, ContainsSubstring("#version 300 es"));
    CHECK_THAT(r_root, ContainsSubstring("evalBRDF"));
    CHECK_THAT(r_root, ContainsSubstring("traceShadow"));
    CHECK_THAT(r_root, ContainsSubstring("sampleHemisphereCosine"));
    CHECK_THAT(r_root, ContainsSubstring("3D Ray-Traced"));
    CHECK_THAT(r_root, ContainsSubstring("Emerald Green"));
    CHECK_THAT(r_root, ContainsSubstring("Matte Black"));
    CHECK_THAT(r_root, ContainsSubstring("Royal Blue"));
    CHECK_THAT(r_root, ContainsSubstring("Bare FR-4"));
    CHECK_THAT(r_root, ContainsSubstring("rng-xray"));
    CHECK_THAT(r_root, ContainsSubstring("id=\"netSelect\""));
    CHECK_THAT(r_root, ContainsSubstring("document.createElement('option')"));
    // Exactly one </script> closing tag so no embedded JS/GLSL string prematurely terminates the script block.
    {
        const std::string close_tag = "</script>";
        const std::size_t first = r_root.find(close_tag);
        REQUIRE(first != std::string::npos);
        CHECK(r_root.find(close_tag, first + close_tag.size()) == std::string::npos);
    }
    // clearInterval(pollTimer) must appear ONLY once (for terminal state.done), never in the transient error catch path.
    {
        const std::string ci = "clearInterval(pollTimer)";
        const std::size_t first = r_root.find(ci);
        REQUIRE(first != std::string::npos);
        CHECK(r_root.find(ci, first + ci.size()) == std::string::npos);
    }

    // GET /index.html also works with localhost and [::1] loopback hosts.
    const std::string r_idx =
        loopback_http(port, "GET /index.html HTTP/1.1\r\nHost: localhost:" + std::to_string(port) + "\r\n\r\n");
    CHECK_THAT(r_idx, ContainsSubstring("HTTP/1.1 200 OK"));
    const std::string r_v6 =
        loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: [::1]:" + std::to_string(port) + "\r\n\r\n");
    CHECK_THAT(r_v6, ContainsSubstring("HTTP/1.1 200 OK"));

    // GET /api/state (with query string) returns full JSON state.
    const std::string r_state = loopback_http(port, "GET /api/state?t=99 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    CHECK_THAT(r_state, ContainsSubstring("HTTP/1.1 200 OK"));
    CHECK_THAT(r_state, ContainsSubstring("Content-Type: application/json; charset=utf-8"));
    CHECK_THAT(r_state, ContainsSubstring("X-Frame-Options: DENY"));
    CHECK_THAT(r_state, ContainsSubstring("Content-Security-Policy: frame-ancestors 'none'"));
    CHECK_THAT(r_state, ContainsSubstring("\"phase\":\"negotiate\""));
    CHECK_THAT(r_state, ContainsSubstring("\"pass\":2"));
    CHECK_THAT(r_state, ContainsSubstring("\"connections_routed\":3"));
    CHECK_THAT(r_state, ContainsSubstring("\"connections_total\":5"));
    CHECK_THAT(r_state, ContainsSubstring("\"unrouted\":2"));
    CHECK_THAT(r_state, ContainsSubstring("\"nets_in_conflict\":1"));
    CHECK_THAT(r_state, ContainsSubstring("\"expansions\":12345"));
    CHECK_THAT(r_state, ContainsSubstring("\"stopped\":false"));
    CHECK_THAT(r_state, ContainsSubstring("\"segments\":[[0,0,250,3000,3000,12000.5,3000]"));
    CHECK_THAT(r_state, ContainsSubstring("\"vias\":[[0,12000.5,3000,600,-1,-1]]"));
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

    // Authenticated POST /api/stop flips stop_requested() to true and is reflected in /api/state.
    CHECK_FALSE(server.stop_requested());
    const std::string r_stop = loopback_http(port, post_stop_req(port, token));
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

    // Board with nested boundary hole + polygon/circle/capsule cutouts serializes all cutouts cleanly.
    Board cut_board = read_dsn(crossing_board_dsn());
    cut_board.boundaries.push_back({{10000.0, 5000.0}, {14000.0, 5000.0}, {14000.0, 9000.0}, {10000.0, 9000.0}});
    cut_board.cutouts.push_back(Shape::polygon({{5000.0, 4000.0}, {7000.0, 4000.0}, {7000.0, 6000.0}, {5000.0, 6000.0}}));
    cut_board.cutouts.push_back(Shape::circle({18000.0, 8000.0}, 800.0));
    cut_board.cutouts.push_back(Shape::capsule({8000.0, 11000.0}, {10000.0, 11000.0}, 400.0));
    cut_board.cutouts.push_back(Shape::polygon({{0.0, 0.0}, {100.0, 0.0}}));  // degenerate <3 pts skipped
    REQUIRE(server.start(cut_board, 0));
    const std::string cjson = server.state_json();
    CHECK_THAT(cjson, ContainsSubstring("\"cutouts\":[{\"k\":\"poly\",\"pts\":[[5000,4000],[7000,4000],[7000,6000],[5000,6000]]}"));
    CHECK_THAT(cjson, ContainsSubstring("{\"k\":\"circle\",\"x\":18000,\"y\":8000,\"r\":800}"));
    CHECK_THAT(cjson, ContainsSubstring("{\"k\":\"capsule\",\"x0\":8000,\"y0\":11000,\"x1\":10000,\"y1\":11000,\"r\":400}"));
    server.stop();
}

TEST_CASE("live_view: poll each board once and send only changes to each tab", "[live_view]") {
    LiveViewServer server;
    REQUIRE(server.start(read_dsn(crossing_board_dsn())));
    const auto get = [&](const std::string& query) {
        return server.handle_http_request("GET /api/state" + query + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
    };
    CHECK_THAT(LiveViewServer::index_html(), ContainsSubstring("if (polling || (state && state.done)) return;"));
    const auto first = get("");
    REQUIRE_THAT(first, ContainsSubstring("\"revision\":1,\"board_revision\":1"));
    CHECK_THAT(first, ContainsSubstring("\"pads\":[{"));
    CHECK_THAT(get("?board=1&since=1"), ContainsSubstring("204 No Content\r\n"));
    server.append_log("message");
    CHECK_THAT(get("?board=1&since=1"), ContainsSubstring("\"logs\":[\"message\"]"));
    LiveSnapshot next;
    next.pass = 2;
    server.publish(next);
    const auto delta = get("?board=1&since=2");
    CHECK_THAT(delta, ContainsSubstring("\"pass\":2"));
    CHECK_THAT(delta, !ContainsSubstring("\"board\":"));
    CHECK_THAT(delta, !ContainsSubstring("\"parts\":"));
    CHECK_THAT(get(""), ContainsSubstring("\"pads\":[{"));
    server.set_board_details({});
    CHECK_THAT(get("?board=1&since=3"), ContainsSubstring("\"board\":"));
    server.request_stop();
    next.done = true;
    server.publish(next);
    const auto last = get("?board=4&since=4");
    CHECK_THAT(last, ContainsSubstring("\"stopped\":true"));
    CHECK_THAT(last, ContainsSubstring("\"done\":true"));
    CHECK_THAT(last, !ContainsSubstring("\"pads\":"));
}

TEST_CASE("live_view: a local decimal comma cannot change JSON or HTTP lengths", "[live_view]") {
    struct Punct : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
        char do_thousands_sep() const override { return '_'; }
        std::string do_grouping() const override { return "\3"; }
    };
    auto board = read_dsn(crossing_board_dsn());
    board.cutouts.push_back(Shape::circle({2000.5, 3000}, 325.5));
    struct Restore {
        std::locale previous;
        ~Restore() { std::locale::global(previous); }
    } restore{std::locale::global(std::locale(std::locale::classic(), new Punct))};
    LiveViewServer server;
    REQUIRE(server.start(board));
    LiveSnapshot snap;
    snap.seconds = 12.375;
    snap.expansions = 123456;
    server.publish(snap);
    auto resp = server.handle_http_request("GET /api/state HTTP/1.1\r\nHost: localhost\r\n\r\n");
    const auto header = resp.find("\r\n\r\n");
    REQUIRE(header != std::string::npos);
    CHECK_THAT(resp, ContainsSubstring("Content-Length: " + std::to_string(resp.size() - header - 4) + "\r\n"));
    CHECK_THAT(resp, ContainsSubstring("\"x\":2000.5,\"y\":3000,\"r\":325.5"));
    CHECK_THAT(resp, ContainsSubstring("\"expansions\":123456,\"seconds\":12.375"));
    CHECK_THAT(resp, ContainsSubstring("\"width_mm\":24.000"));
    CHECK(server.stop_token().size() == 32);
}

TEST_CASE("live_view: show round drills and slots without pad clearance overrides", "[live_view]") {
    KiCadPcb pcb;
    auto& fp = pcb.footprints.emplace_back();
    auto& pad = fp.pads.emplace_back();
    pad.position_um = {2500, 4100};
    pad.drill_um = 600;
    auto& slot = fp.pads.emplace_back();
    slot.position_um = {8000, 2000};
    slot.drill_is_oval = true;
    slot.drill_size_um = {1200, 400};
    Board b;
    LiveViewServer server;
    REQUIRE(server.start(b, 0, nullptr, &pcb));
    const auto state = server.state_json();
    CHECK_THAT(state, ContainsSubstring(R"("x0":2500,"y0":-4100,"x1":2500,"y1":-4100,"r":300)"));
    CHECK_THAT(state, ContainsSubstring(R"("x0":7600,"y0":-2000,"x1":8400,"y1":-2000,"r":200)"));
    server.stop();
    auto& npth = b.keepouts.emplace_back();
    npth.is_hole = true;
    npth.shape = Shape::circle({4000, 1000}, 150);
    REQUIRE(server.start(b));
    CHECK_THAT(server.state_json(), ContainsSubstring(R"("holes":[{"k":"circle","x":4000,"y":1000,"r":150}])"));
    const auto html = LiveViewServer::index_html();
    const auto drills = html.find("for (const hole of state.board.holes) drawShape2D");
    REQUIRE(drills != std::string::npos);
    CHECK(html.find("for (const s of state.segments)") < drills);
}

TEST_CASE("live_view: fit only the 2D camera on the first poll and resize", "[live_view]") {
    const auto html = LiveViewServer::index_html();
    CHECK_THAT(html, ContainsSubstring("if (viewMode === '2d' && !fitted) fitView(); else renderActiveView(false);"));
    CHECK_THAT(html, ContainsSubstring("if (state && viewMode === '2d' && !fitted) fitView();"));
    CHECK_THAT(html, ContainsSubstring("state.revision, ui.showPlanes"));
}

TEST_CASE("live_view: infer a substrate for a board with no outline", "[live_view]") {
    Board board;
    auto& pad = board.pads.emplace_back();
    pad.pos = {2000, 4000};
    pad.copper.push_back({-1, Shape::circle(pad.pos, 600)});
    LiveViewServer server;
    REQUIRE(server.start(board));
    CHECK_THAT(server.state_json(), ContainsSubstring("\"bbox\":[900,2900,3100,5100]"));
    const auto html = LiveViewServer::index_html();
    CHECK_THAT(html, ContainsSubstring("if (!state.board.outline.some(poly => poly.length >= 3))"));
    CHECK_THAT(html, ContainsSubstring("offCtx.rect(mapX(b[0]), mapY(b[3])"));
}

TEST_CASE("live_view: keep each inner copper layer and all visible through pads in X-Ray", "[live_view]") {
    Board board;
    board.layers.resize(10);
    board.pads.emplace_back().copper.push_back({-1, Shape::circle({3000, 5000}, 400)});
    LiveViewServer server;
    REQUIRE(server.start(board));
    const auto json = server.state_json();
    CHECK_THAT(json, ContainsSubstring("\"layers\":[0,1,2,3,4,5,6,7,8,9]"));
    CHECK_THAT(json, ContainsSubstring("\"shapes\":[{\"l\":-1"));
    const auto html = LiveViewServer::index_html();
    CHECK_THAT(html, ContainsSubstring("innerCount = nLayers - 2"));
    CHECK_THAT(html, ContainsSubstring("if (sh.l < 0 || sh.l === layer) drawShapeToOff"));
    CHECK_THAT(html, ContainsSubstring("const visible = layer > 0 && ui.layerVis[layer] !== false"));
    CHECK_THAT(html, ContainsSubstring("texture(uStack, vec3(uv, float(i)))"));
}

TEST_CASE("live_view: blind and buried drills stop at the last layer of each span", "[live_view]") {
    Board board;
    board.layers.resize(8);
    LiveViewServer server;
    REQUIRE(server.start(board));
    LiveSnapshot snap;
    snap.vias_list = {{0, 1000, 2000, 600, 0, 2}, {1, 3500, 2000, 500, 3, 5}, {2, 5500, 2000, 600, 6, 7}};
    server.publish(snap);
    CHECK_THAT(server.state_json(), ContainsSubstring("[0,1000,2000,600,0,2],[1,3500,2000,500,3,5],[2,5500,2000,600,6,7]"));
    const auto html = LiveViewServer::index_html();
    CHECK_THAT(html, ContainsSubstring("if (layer < lo || layer > hi) continue;"));
    CHECK_THAT(html, ContainsSubstring("if (layer < hi) {"));
    CHECK_THAT(html, ContainsSubstring("float depth = (1.0 - p.z / uHalfH) * 0.5"));
    CHECK_THAT(html, ContainsSubstring("bool cap = before.b > 0.5 && before.a != mf.a"));
    CHECK_THAT(html, !ContainsSubstring("sampleMask(p.xy)"));
}

TEST_CASE("live_view: serializes exact per-layer pad shapes (PCI gold fingers, capsules, circles) and real drill holes",
          "[live_view]") {
    Board b;
    b.name = "pci_fingers.dsn";
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {20000.0, 0.0}, {20000.0, 14000.0}, {0.0, 14000.0}}};
    auto& net = b.nets.emplace_back();
    net.name = "PCI_D0";
    net.pads = {0, 1, 2};

    // 1. Dual-sided 1016 x 6000 um PCI edge gold-finger pad (F.Cu + B.Cu rectangles, NO drill hole).
    Pad finger;
    finger.ref = "J1";
    finger.pin = "A1";
    finger.net = 0;
    finger.pos = {2000.0, 3000.0};
    Shape finger_rect = Shape::rect(2000.0 - 508.0, 0.0, 2000.0 + 508.0, 6000.0);
    finger.copper.push_back({0, finger_rect});
    finger.copper.push_back({1, finger_rect});
    b.pads.push_back(finger);

    // 2. Oblong capsule pad on F.Cu + polygon with cutout hole on B.Cu.
    Pad oval;
    oval.ref = "U1";
    oval.pin = "1";
    oval.net = 0;
    oval.pos = {8000.0, 7000.0};
    oval.copper.push_back({0, Shape::capsule({7500.0, 7000.0}, {8500.0, 7000.0}, 150.0)});
    Shape poly_hole = Shape::rect(7000.0, 6000.0, 9000.0, 8000.0);
    poly_hole.holes.push_back(Shape::rect(7600.0, 6600.0, 8400.0, 7400.0));
    oval.copper.push_back({1, poly_hole});
    b.pads.push_back(oval);

    // 3. Round through-hole pad (all layers, circle) with a real drill hole recorded in pad_clearances.
    Pad tht;
    tht.ref = "P1";
    tht.pin = "1";
    tht.net = 0;
    tht.pos = {15000.0, 7000.0};
    tht.copper.push_back({-1, Shape::circle({15000.0, 7000.0}, 850.0)});
    b.pads.push_back(tht);

    PadClearance pc;
    pc.uuid = "tht-1";
    pc.net = 0;
    pc.holes.push_back(Shape::circle({15000.0, 7000.0}, 450.0));
    b.pad_clearances.push_back(pc);

    LiveViewServer server;
    REQUIRE(server.start(b, 0));
    const std::string st = server.state_json();

    // Exact PCI gold-finger polygon vertices on BOTH layer 0 and layer 1 (never collapsed to a circle!).
    CHECK_THAT(st, ContainsSubstring("{\"l\":0,\"k\":\"poly\",\"pts\":[[1492,0],[2508,0],[2508,6000],[1492,6000]]}"));
    CHECK_THAT(st, ContainsSubstring("{\"l\":1,\"k\":\"poly\",\"pts\":[[1492,0],[2508,0],[2508,6000],[1492,6000]]}"));
    // Exact capsule pad and polygon-with-hole pad.
    CHECK_THAT(st, ContainsSubstring("{\"l\":0,\"k\":\"capsule\",\"x0\":7500,\"y0\":7000,\"x1\":8500,\"y1\":7000,\"r\":150}"));
    CHECK_THAT(st, ContainsSubstring("\"holes\":[[[7600,6600],[8400,6600],[8400,7400],[7600,7400]]]"));
    // Exact circle pad on all layers (-1).
    CHECK_THAT(st, ContainsSubstring("{\"l\":-1,\"k\":\"circle\",\"x\":15000,\"y\":7000,\"r\":850}"));
    // Real drill hole from pad_clearances is present, while the dual-sided PCI gold finger has NO invented hole!
    CHECK_THAT(st, ContainsSubstring("\"holes\":[{\"k\":\"circle\",\"x\":15000,\"y\":7000,\"r\":450}]"));
    server.stop();
}

TEST_CASE("live_view: blocks DNS rebinding Host, cross-origin Origin, and unauthenticated POST /api/stop",
          "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());
    LiveViewServer server;
    REQUIRE(server.start(board, 0));
    const int port = server.port();
    const std::string token = server.stop_token();

    // 1. DNS rebinding / unexpected Host headers are rejected on every endpoint.
    const std::vector<std::string> bad_hosts = {
        "evil.com",
        "evil.com:" + std::to_string(port),
        "127.0.0.1.evil.com:" + std::to_string(port),
        "0.0.0.0:" + std::to_string(port),
        "127.0.0.1:" + std::to_string(port == 1 ? 2 : 1),
        "[::1",
        "[::1]extra",
        "127.0.0.1:abc",
        "127.0.0.1:99999",
        "127.0.0.1:1:2",
    };
    for (const auto& bh : bad_hosts) {
        INFO("Host: " << bh);
        const std::string resp = loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: " + bh + "\r\n\r\n");
        CHECK_THAT(resp, ContainsSubstring("HTTP/1.1 403 Forbidden"));
        CHECK_THAT(resp, ContainsSubstring("forbidden host"));
    }
    // Missing Host or duplicate Host headers are also rejected.
    CHECK_THAT(loopback_http(port, "GET /api/state HTTP/1.1\r\n\r\n"), ContainsSubstring("HTTP/1.1 403 Forbidden"));
    CHECK_THAT(loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\nHost: evil.com\r\n\r\n"),
               ContainsSubstring("HTTP/1.1 403 Forbidden"));

    // 2. Cross-origin Origin headers are rejected even with a valid Host and token.
    const std::vector<std::string> bad_origins = {
        "https://evil.com",
        "http://evil.com:" + std::to_string(port),
        "https://127.0.0.1:" + std::to_string(port),
        "http://127.0.0.1:" + std::to_string(port) + "/path",
        "http://user@127.0.0.1:" + std::to_string(port),
        "null",
    };
    for (const auto& bo : bad_origins) {
        INFO("Origin: " << bo);
        const std::string req = "POST /api/stop HTTP/1.1\r\n"
                                "Host: 127.0.0.1:" + std::to_string(port) + "\r\n"
                                "Origin: " + bo + "\r\n"
                                "X-HyperRoute-Token: " + token + "\r\n"
                                "Content-Length: 0\r\n\r\n";
        const std::string resp = loopback_http(port, req);
        CHECK_THAT(resp, ContainsSubstring("HTTP/1.1 403 Forbidden"));
        CHECK_THAT(resp, ContainsSubstring("forbidden origin"));
        CHECK_FALSE(server.stop_requested());
    }

    // 3. POST /api/stop without token or with wrong token is rejected even from loopback Origin.
    const std::string no_tok = "POST /api/stop HTTP/1.1\r\n"
                               "Host: 127.0.0.1:" + std::to_string(port) + "\r\n"
                               "Origin: http://127.0.0.1:" + std::to_string(port) + "\r\n"
                               "Content-Length: 0\r\n\r\n";
    CHECK_THAT(loopback_http(port, no_tok), ContainsSubstring("HTTP/1.1 403 Forbidden"));
    CHECK_FALSE(server.stop_requested());

    const std::string wrong_tok = post_stop_req(port, std::string(32, '0'));
    CHECK_THAT(loopback_http(port, wrong_tok), ContainsSubstring("HTTP/1.1 403 Forbidden"));
    CHECK_FALSE(server.stop_requested());

    // 4. Valid Host + valid Origin + valid per-run token succeeds.
    CHECK_THAT(loopback_http(port, post_stop_req(port, token)), ContainsSubstring("HTTP/1.1 200 OK"));
    CHECK(server.stop_requested());
    server.stop();
}

TEST_CASE("live_view: enforces the absolute Slowloris deadline despite partial data", "[live_view]") {
    std::atomic<int> elapsed_ms{0};
    LiveViewServer server([&]() {
        return std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(elapsed_ms.load());
    });
    server.set_client_timeout_ms(160);
    REQUIRE(server.start(read_dsn(crossing_board_dsn()), 0));
    const int port = server.port();
    ClientSock s = connect_loopback(port);
    auto readable = [s](long seconds) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv{seconds, 0};
#ifdef _WIN32
        return ::select(0, &rfds, nullptr, nullptr, &tv);
#else
        return ::select(s + 1, &rfds, nullptr, nullptr, &tv);
#endif
    };
    // Each complete request lets the server process the partial request before the next clock change.
    for (int ms : {0, 80, 159}) {
        elapsed_ms.store(ms);
        const char c = ms == 0 ? 'G' : (ms == 80 ? 'E' : 'T');
        REQUIRE(::send(s, &c, 1, 0) == 1);
        REQUIRE_THAT(loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
                     ContainsSubstring("HTTP/1.1 200 OK"));
        REQUIRE(readable(0) == 0);
    }
    // The real clock only limits the wait if the server fails to send a response.
    elapsed_ms.store(160);
    std::string resp;
    char buf[1024];
    while (resp.find("\r\n") == std::string::npos && readable(5) == 1) {
        const auto n = ::recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        resp.append(buf, static_cast<std::size_t>(n));
    }
    close_client_sock(s);
    CHECK_THAT(resp, ContainsSubstring("HTTP/1.1 408 Request Timeout"));

    // Server remains healthy immediately after evicting the Slowloris client.
    CHECK_THAT(loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
               ContainsSubstring("HTTP/1.1 200 OK"));
}

TEST_CASE("live_view: enforces the header cap and stops with open clients", "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());
    LiveViewServer server;
    server.set_client_timeout_ms(5000);
    REQUIRE(server.start(board, 0));
    const int port = server.port();

    // The server rejects a header larger than 16 KiB without a terminator.
    {
        const std::string huge = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Pad: " + std::string(17000, 'A');
        const std::string resp = loopback_http(port, huge);
        CHECK_THAT(resp, ContainsSubstring("HTTP/1.1 431"));
    }

    // A second response confirms that the server accepted the idle socket.
    {
        ClientSock idle = connect_loopback(port);
        REQUIRE_THAT(loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
                     ContainsSubstring("HTTP/1.1 200 OK"));
        const auto t0 = std::chrono::steady_clock::now();
        server.stop();
        const auto stop_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        close_client_sock(idle);
        CHECK(stop_ms < 3000);
    }

    // An incomplete request must not block a state request or a stop request.
    {
        REQUIRE(server.start(board, 0));
        const int mport = server.port();
        const std::string mtok = server.stop_token();

        ClientSock idle = connect_loopback(mport);
        const char partial_byte = 'G';
        REQUIRE(::send(idle, &partial_byte, 1, 0) == 1);

        const auto t0 = std::chrono::steady_clock::now();
        const std::string r_state = loopback_http(mport, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        const std::string r_stop = loopback_http(mport, post_stop_req(mport, mtok));
        const auto elapsed_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

        CHECK_THAT(r_state, ContainsSubstring("HTTP/1.1 200 OK"));
        CHECK_THAT(r_stop, ContainsSubstring("HTTP/1.1 200 OK"));
        CHECK(server.stop_requested());
        CHECK(elapsed_ms < 3000);

        close_client_sock(idle);
        server.stop();
    }

    // A reset must not block accept() or stop().
    {
        REQUIRE(server.start(board, 0));
        const int aport = server.port();
        for (int i = 0; i < 8; ++i) {
            ClientSock s = connect_loopback(aport);
            linger lg{};
            lg.l_onoff = 1;
            lg.l_linger = 0;
            (void)::setsockopt(s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg), sizeof(lg));
            close_client_sock(s);
        }
        CHECK_THAT(loopback_http(aport, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
                   ContainsSubstring("HTTP/1.1 200 OK"));
        const auto t0 = std::chrono::steady_clock::now();
        server.stop();
        const auto stop_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(stop_ms < 3000);
    }
}

TEST_CASE("live_view: wait_for_final_delivery delivers done snapshot to active browser without slowing headless runs",
          "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());
    LiveViewServer server;
    REQUIRE(server.start(board, 0));

    // 1. Headless (no client polled): wait_for_final_delivery returns immediately without waiting for the 3000 ms cap.
    LiveSnapshot done_snap;
    done_snap.phase = "done";
    done_snap.done = true;
    server.publish(done_snap);
    {
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(server.wait_for_final_delivery(3000));
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(ms < 1500);
    }
    server.stop();

    // 2. Active browser polled before done=true: wait_for_final_delivery holds until the COMPLETE
    //    terminal response has been sent, so calling server.stop() immediately after wait_for_final_delivery()
    //    never truncates even a large terminal JSON payload.
    REQUIRE(server.start(board, 0));
    const int port2 = server.port();
    const std::string mid = loopback_http(port2, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    CHECK_THAT(mid, ContainsSubstring("\"done\":false"));

    LiveSnapshot large_done = done_snap;
    large_done.segments.reserve(1200);
    for (int i = 0; i < 1200; ++i) {
        large_done.segments.push_back({0, i & 1, 250.0, 1000.0 + i * 10.0, 2000.0, 1050.0 + i * 10.0, 2500.0});
    }
    server.publish(large_done);
    std::string final_resp;
    std::string browser_err;
    bool browser_ok = false;
    std::mutex sync_mu;
    std::condition_variable sync_cv;
    bool browser_started = false;
    std::thread browser([&]() {
        {
            std::lock_guard<std::mutex> lk(sync_mu);
            browser_started = true;
        }
        sync_cv.notify_one();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        browser_ok = try_loopback_http(port2, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n",
                                       final_resp, browser_err);
    });
    {
        std::unique_lock<std::mutex> lk(sync_mu);
        sync_cv.wait(lk, [&]() { return browser_started; });
    }
    const auto t0 = std::chrono::steady_clock::now();
    const bool delivered = server.wait_for_final_delivery(5000);
    // Destroy/stop the server immediately on wakeup (without waiting for browser.join() first).
    server.stop();
    const auto wait_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    browser.join();
    INFO(browser_err);
    REQUIRE(browser_ok);
    CHECK(delivered);
    CHECK(wait_ms < 4000);
    CHECK_THAT(final_resp, ContainsSubstring("HTTP/1.1 200 OK"));
    CHECK_THAT(final_resp, ContainsSubstring("\"done\":true"));
    const std::size_t hdr_end = final_resp.find("\r\n\r\n");
    REQUIRE(hdr_end != std::string::npos);
    const std::string hdrs = final_resp.substr(0, hdr_end);
    const std::string body = final_resp.substr(hdr_end + 4);
    const std::size_t cl_pos = hdrs.find("Content-Length: ");
    REQUIRE(cl_pos != std::string::npos);
    const std::size_t cl_end = hdrs.find("\r\n", cl_pos);
    const std::size_t expected_len = std::stoull(hdrs.substr(cl_pos + 16, cl_end - (cl_pos + 16)));
    CHECK(body.size() == expected_len);
    CHECK(body.size() > 30000);
    CHECK(body.back() == '}');

    // 3. Active browser disappears before fetching done: wait_for_final_delivery caps cleanly at max_wait_ms.
    REQUIRE(server.start(board, 0));
    const int port3 = server.port();
    (void)loopback_http(port3, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    server.publish(done_snap);
    CHECK_FALSE(server.wait_for_final_delivery(60));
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

    // 2. Self-managed LiveViewServer via opt.live = true, opt.live_port = 0 announces URL via opt.log.
    RouterOptions auto_opt = base_opt;
    auto_opt.live = true;
    auto_opt.time_limit_s = 30.0;
    auto_opt.profile_clock = [] { return std::chrono::steady_clock::time_point{}; };
    auto_opt.live_port = 0;
    std::vector<std::string> auto_logs;
    auto_opt.log = [&](const std::string& line) { auto_logs.push_back(line); };
    RouteResult auto_res = route_board(board, auto_opt);
    CHECK(auto_res.expansions == baseline.expansions);
    CHECK(auto_res.searches == baseline.searches);
    CHECK(render_ses(board, auto_res) == baseline_ses);
    const bool logged_url = std::any_of(auto_logs.begin(), auto_logs.end(), [](const std::string& s) {
        return s.rfind("Live viewer: http://127.0.0.1:", 0) == 0;
    });
    CHECK(logged_url);

    // 3. Self-managed LiveViewServer fails loudly (throws) when port is already bound.
    LiveViewServer busy;
    REQUIRE(busy.start(board, 0));
    RouterOptions fail_opt = base_opt;
    fail_opt.live = true;
    fail_opt.live_port = busy.port();
    CHECK_THROWS_AS(route_board(board, fail_opt), std::runtime_error);
    busy.stop();
}

TEST_CASE("live_view: the job clock excludes snapshot work and counts route work", "[live_view]") {
    const auto board = read_dsn(crossing_board_dsn());
    LiveViewServer server;
    REQUIRE(server.start(board));
    RouterOptions opt;
    opt.threads = 1;
    opt.live_view = &server;
    opt.time_limit_s = 1.0;
    using Clock = std::chrono::steady_clock;
    auto now = Clock::time_point{};
    bool published = false;
    opt.profile_clock = [&] {
        // Advance the clock exactly when the setup snapshot first reaches the server.
        if (!published && server.state_json().find("\"history\":[{") != std::string::npos) {
            published = true;
            now += std::chrono::seconds(2);
        }
        return now;
    };
    SECTION("the viewer takes longer than the budget") {
        const auto res = route_board(board, opt);
        REQUIRE(published);
        CHECK_FALSE(res.stopped_early);
        CHECK(res.time_limit_phase.empty());
        CHECK(res.connections_routed == res.connections);
        CHECK(verify_routes(board, res, opt).empty());
    }
    SECTION("an earlier stage already consumed the budget") {
        opt.time_limit_start = now - std::chrono::seconds(2);
        detail::configure_live_clock(opt);
        const auto res = route_board(board, opt);
        CHECK(res.stopped_early);
        CHECK(res.iterations == 0);
    }
    SECTION("a route pass exhausts the budget") {
        opt.progress = [&](const Progress& p) {
            if (p.phase == "negotiate") now += std::chrono::seconds(2);
        };
        const auto res = route_board(board, opt);
        REQUIRE(published);
        CHECK(res.stopped_early);
        CHECK_FALSE(res.time_limit_phase.empty());
    }
}

TEST_CASE("live_view: --portfolio publishes done=true only once after outer winner selection", "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());
    RouterOptions base_opt;
    base_opt.edge_clearance_um = 300;
    base_opt.threads = 2;
    base_opt.portfolio = 2;

    RouteResult baseline = route_board(board, base_opt);
    const std::string baseline_ses = render_ses(board, baseline);

    LiveViewServer server;
    REQUIRE(server.start(board, 0));
    RouterOptions live_opt = base_opt;
    live_opt.live_view = &server;
    RouteResult live_res = route_board(board, live_opt);

    CHECK(render_ses(board, live_res) == baseline_ses);
    CHECK(live_res.portfolio.size == 2);
    CHECK(live_res.portfolio.winner_index == baseline.portfolio.winner_index);

    const std::string st = server.state_json();
    CHECK_THAT(st, ContainsSubstring("\"phase\":\"done\""));
    CHECK_THAT(st, ContainsSubstring("\"done\":true"));
    // History must record exactly ONE terminal "done" entry (published after portfolio winner selection),
    // never one per individual attempt.
    std::size_t done_count = 0;
    std::size_t pos = 0;
    const std::string needle = "\"phase\":\"done\"";
    while ((pos = st.find(needle, pos)) != std::string::npos) {
        ++done_count;
        pos += needle.size();
    }
    // Appears once at top-level ("phase":"done") and once in history ([...,{"phase":"done",...}]).
    CHECK(done_count == 2);
    server.stop();
}

TEST_CASE("live_view: portfolio stop skips unstarted attempts and shares pass-boundary stop across workers",
          "[live_view][portfolio]") {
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

    // A. Sequential portfolio (--threads 1 --portfolio 4): Stop requested before/during attempt 0
    //    always runs attempt 0 cleanly, skips unstarted attempts 1..3, and selects winner only among
    //    completed attempts (never an unstarted default-initialized slot).
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));
        server.request_stop();

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 20;
        opt.threads = 1;
        opt.portfolio = 4;
        opt.live_view = &server;

        RouteResult res = route_board(board, opt);
        CHECK(res.stopped_early);
        CHECK(res.portfolio.size == 4);
        CHECK(res.portfolio.attempts.size() == 1);
        CHECK(res.portfolio.winner_index == 0);
        CHECK(verify_routes(board, res, opt).empty());
        const std::string st = server.state_json();
        CHECK_THAT(st, ContainsSubstring("\"done\":true"));
        CHECK_THAT(st, ContainsSubstring("\"stopped\":true"));
        server.stop();
    }

    // B. Nonzero portfolio attempt semantics: live_stop_source set while live_view is null
    //    still latches Stop cleanly at the pass boundary without publishing snapshots to server.
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 20;
        opt.live_view = nullptr;
        opt.live_stop_source = &server;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "negotiate" && p.pass == 1) server.request_stop();
        };

        RouteResult res = route_board(board, opt);
        CHECK(res.stopped_early);
        CHECK(res.iterations == 1);
        CHECK(verify_routes(board, res, opt).empty());
        // No snapshots published because live_view was null (only stop flag was read).
        const std::string st = server.state_json();
        CHECK_THAT(st, ContainsSubstring("\"phase\":\"setup\""));
        CHECK_THAT(st, ContainsSubstring("\"history\":[]"));
        CHECK_THAT(st, ContainsSubstring("\"stopped\":true"));
        server.stop();
    }

    // C. Concurrent portfolio (--threads 4 --portfolio 4): triggering Stop mid-run keeps winner_index
    //    in-bounds of compacted portfolio.attempts and matching winner_label even if gaps occur.
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 20;
        opt.threads = 4;
        opt.portfolio = 4;
        opt.live_view = &server;

        std::atomic<bool> route_done{false};
        std::thread stopper([&]() {
            while (!route_done.load(std::memory_order_acquire)) {
                if (server.state_json().find("\"phase\":\"negotiate\"") != std::string::npos) {
                    server.request_stop();
                    return;
                }
                std::this_thread::yield();
            }
        });

        RouteResult res = route_board(board, opt);
        route_done.store(true, std::memory_order_release);
        stopper.join();

        REQUIRE_FALSE(res.portfolio.attempts.empty());
        REQUIRE(res.portfolio.winner_index >= 0);
        REQUIRE(res.portfolio.winner_index < static_cast<int>(res.portfolio.attempts.size()));
        CHECK(res.portfolio.attempts[static_cast<std::size_t>(res.portfolio.winner_index)].label ==
              res.portfolio.winner_label);
        CHECK(verify_routes(board, res, opt).empty());
        server.stop();
    }
}

TEST_CASE("live_view: straight neck-down run splits live segments at width transitions", "[live_view]") {
    // Wide power net (600 um) routed from a flanked fine-pitch pad (0.5 mm pitch) that requires
    // neck-down to default width (200 um) near the pad and widens to 600 um across the open span.
    krtest::BoardSpec s;
    s.width = 200;
    s.clearance = 150;
    s.extra_library =
        "    (image FP3 (pin Fine[T]Pad 1 -500 0) (pin Fine[T]Pad 2 0 0) (pin Fine[T]Pad 3 500 0))\n"
        "    (padstack Fine[T]Pad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n";
    s.comps = {{"FP3", "U1", 6000, 5000}, {"THT2", "J1", 14000, 5000}, {"TP1", "T1", 6000, 1500}, {"TP1", "T3", 6000, 8500}};
    s.nets = {{"PWR", {"U1-2", "J1-1"}}, {"S1", {"U1-1", "T1-1"}}, {"S3", {"U1-3", "T3-1"}}};
    s.classes = "    (class power PWR (rule (width 600) (clearance 200)))\n";
    Board board = read_dsn(krtest::make_dsn(s));

    LiveViewServer server;
    REQUIRE(server.start(board, 0));

    std::string live_neg_state;
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.live_view = &server;
    opt.progress = [&](const Progress& p) {
        if (p.phase == "endgame") live_neg_state = server.state_json();
    };

    RouteResult res = route_board(board, opt);
    REQUIRE(res.nets[0].complete());
    REQUIRE(verify_routes(board, res, opt).empty());

    // Confirm exported PWR wires actually used both narrow (200) and wide (600) widths.
    bool exported_narrow = false, exported_wide = false;
    for (const auto& w : res.nets[0].wires) {
        if (std::abs(w.width - 200.0) < 1.0) exported_narrow = true;
        if (std::abs(w.width - 600.0) < 1.0) exported_wide = true;
    }
    REQUIRE(exported_narrow);
    REQUIRE(exported_wide);

    // Live pre-export snapshot (from GridRouter::live_publish) must ALSO contain both narrow [0,0,200,...]
    // and wide [0,0,600,...] segments for net 0 (PWR), splitting cleanly at neck-down width transitions.
    REQUIRE_FALSE(live_neg_state.empty());
    CHECK_THAT(live_neg_state, ContainsSubstring("[0,0,200,"));
    CHECK_THAT(live_neg_state, ContainsSubstring("[0,0,600,"));
    server.stop();
}

TEST_CASE("live_view: POST /api/stop halts routing cleanly at pass, repair, and cleanup boundaries", "[live_view]") {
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

    // A. Stop triggered via authenticated real POST /api/stop during pass 1.
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));
        const int port = server.port();
        const std::string token = server.stop_token();

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 20;
        opt.live_view = &server;
        bool posted = false;
        opt.progress = [&](const Progress& p) {
            if (!posted && p.phase == "negotiate" && p.pass == 1) {
                posted = true;
                const std::string resp = loopback_http(port, post_stop_req(port, token));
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

    // C. Stop requested at repair phase boundary.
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

    // D. Stop requested during cleanup phase latches stopped_early and skips cleanup second chance & via reduction.
    {
        Board multi = read_dsn(crossing_board_dsn());
        LiveViewServer server;
        REQUIRE(server.start(multi, 0));

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.live_view = &server;
        bool triggered = false;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "cleanup") {
                triggered = true;
                server.request_stop();
            }
        };
        RouteResult res = route_board(multi, opt);
        CHECK(triggered);
        CHECK(res.stopped_early);
        CHECK(verify_routes(multi, res, opt).empty());
        for (const auto& ph : res.phases) {
            CHECK(ph.name != "cleanup second chance");
            CHECK(ph.name != "via pair removal");
            CHECK(ph.name != "layer-change reroute");
        }
        for (int ni = 0; ni < static_cast<int>(multi.nets.size()); ++ni)
            if (res.nets[ni].complete()) CHECK(krtest::copper_connected(multi, res, ni));
        server.stop();
    }

    // E. Stop requested at progress("endgame") with repair and cleanup disabled:
    //    settle_conflicts still produces valid copper, second_chance is skipped, and stopped_early is true.
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 2;
        opt.repair_rounds = 0;
        opt.cleanup = false;
        opt.live_view = &server;
        bool triggered = false;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "endgame") {
                triggered = true;
                server.request_stop();
            }
        };
        RouteResult res = route_board(board, opt);
        CHECK(triggered);
        CHECK(res.stopped_early);
        CHECK(verify_routes(board, res, opt).empty());
        for (const auto& ph : res.phases) CHECK(ph.name != "second chance");
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni)
            if (res.nets[ni].complete()) CHECK(krtest::copper_connected(board, res, ni));
        server.stop();
    }

    // F. Stop requested on the final negotiation pass (loop exits via max_iterations):
    //    post-loop check_live_stop() latches stopped_early and skips endgame/second_chance/repair/cleanup.
    {
        LiveViewServer server;
        REQUIRE(server.start(board, 0));

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 2;
        opt.live_view = &server;
        bool triggered = false;
        opt.progress = [&](const Progress& p) {
            if (!triggered && p.phase == "negotiate" && p.pass == 2) {
                triggered = true;
                server.request_stop();
            }
        };
        RouteResult res = route_board(board, opt);
        CHECK(triggered);
        CHECK(res.stopped_early);
        CHECK(res.iterations == 2);
        CHECK(verify_routes(board, res, opt).empty());
        for (const auto& ph : res.phases) {
            CHECK(ph.name != "second chance");
            CHECK(ph.name != "cleanup second chance");
        }
        server.stop();
    }

    // G. Partially routed 3-pad net (one pad boxed in by keepout) emits remaining airlines cleanly.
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

    // H. Stop already requested before --global-route skips run_global_route() completely.
    {
        Board multi = read_dsn(crossing_board_dsn());
        LiveViewServer server;
        REQUIRE(server.start(multi, 0));
        server.request_stop();

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.global_route = true;
        opt.live_view = &server;
        RouteResult res = route_board(multi, opt);
        CHECK(res.stopped_early);
        CHECK(res.work.global_expansions == 0);
        for (const auto& ph : res.phases) CHECK(ph.name != "global route");
        CHECK(verify_routes(multi, res, opt).empty());
        server.stop();
    }

    // Stop at the end of pass 3 must prevent the global replan.
    {
        RouterOptions opt;
        opt.global_route = true;
        opt.global_min_cells = 1;
        opt.max_iterations = 5;
        opt.edge_clearance_um = 300;
        opt.threads = 1;
        const auto control = route_board(board, opt);
        const auto replanned = [](const auto& result) {
            return std::any_of(result.phases.begin(), result.phases.end(),
                               [](const auto& ph) { return ph.name == "global replan"; });
        };
        REQUIRE(replanned(control));
        LiveViewServer server;
        REQUIRE(server.start(board));
        opt.live_view = &server;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "negotiate" && p.pass == 3) server.request_stop();
        };
        const auto res = route_board(board, opt);
        CHECK(res.stopped_early);
        CHECK(res.iterations == 3);
        CHECK_FALSE(replanned(res));
        CHECK(verify_routes(board, res, opt).empty());
    }

    // I. Stop requested during progress("verify") latches stopped_early and skips mask-claim retry
    //    while still completing exact clearance verification cleanly.
    {
        krtest::BoardSpec ms;
        ms.w = 20000;
        ms.h = 6000;
        ms.width = 200;
        ms.clearance = 200;
        ms.comps = {
            {"SMD1", "U1", 3000, 2000}, {"SMD1", "U2", 17000, 2000},
            {"SMD1", "U3", 3000, 4000}, {"SMD1", "U4", 17000, 4000},
        };
        ms.nets = {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}};
        const std::string wall = " 0 9000 -500 11000 -500 11000 6500 9000 6500 9000 -500)";
        ms.extra_structure =
            "    (keepout \"kr_graphic|mask|LOGO1|F.Mask|claim\" (polygon F.Cu" + wall + " (rule (clearance 0)))\n"
            "    (keepout \"\" (polygon B.Cu" + wall + ")\n";
        Board mb = read_dsn(krtest::make_dsn(ms));

        LiveViewServer server;
        REQUIRE(server.start(mb, 0));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.live_view = &server;
        bool triggered = false;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "verify") {
                triggered = true;
                server.request_stop();
            }
        };
        RouteResult res = route_board(mb, opt);
        CHECK(triggered);
        CHECK(res.stopped_early);
        CHECK(verify_routes(mb, res, opt).empty());
        for (const auto& note : res.notes) CHECK(note.find("mask claims:") == std::string::npos);
        for (const auto& ph : res.phases) CHECK(ph.name.rfind("mask claims, discarded: ", 0) != 0);
        server.stop();
    }
}

TEST_CASE("live_view: order disconnected islands in setup and final snapshots", "[live_view][identity]") {
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 14000, 5000},
               {"TP1", "C", 8000, 5000}, {"TP1", "D", 11000, 5000}};
    s.nets = {{"N", {"A-1", "B-1", "C-1", "D-1"}}};
    for (int x : {8000, 11000, 14000})
        for (const char* layer : {"F.Cu", "B.Cu"})
            s.extra_structure += std::string("    (keepout \"\" (circle ") + layer + " 2400 " +
                                 std::to_string(x) + " 5000))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    LiveViewServer server;
    REQUIRE(server.start(b, 0));
    RouterOptions opt;
    opt.live_view = &server;
    opt.stage_hashes = true;
    std::string setup;
    opt.progress = [&](const Progress& p) {
        if (setup.empty() && p.phase == "negotiate") setup = server.state_json();
    };
    auto res = route_board(b, opt);
    CHECK(verify_routes(b, res, opt).empty());
    CHECK_FALSE(krtest::copper_connected(b, res, 0));
    const std::string expected = "\"airlines\":[[0,8000,5000,3000,5000],[0,11000,5000,3000,5000],"
                                 "[0,14000,5000,3000,5000]]";
    REQUIRE(res.stage_hashes.size() >= 2);
    CHECK(res.stage_hashes.front().stage == "escape");
    CHECK(res.stage_hashes.back().stage == "done");
    CHECK(res.stage_hashes.front().airlines == res.stage_hashes.back().airlines);
    CHECK_THAT(setup, ContainsSubstring(expected));
    CHECK_THAT(server.state_json(), ContainsSubstring(expected));
}

TEST_CASE("live_view: nearest root pads retain board order on distance ties", "[live_view]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "P1", 3000, 3000}, {"SMD1", "P2", 9000, 3000}, {"SMD1", "P3", 15000, 3000},
               {"SMD1", "P4", 6000, 7000}, {"SMD1", "P5", 16000, 7000}};
    s.nets = {{"A", {"P1-1", "P2-1", "P3-1", "P4-1", "P5-1"}}};
    s.wiring = "(wire (path F.Cu 250 3000 3000 9000 3000 15000 3000) (net A))";
    s.extra_structure = "(keepout \"\" (circle F.Cu 2400 6000 7000)) (keepout \"\" (circle F.Cu 2400 16000 7000))";
    const auto board = read_dsn(krtest::make_dsn(s));
    LiveViewServer server;
    REQUIRE(server.start(board));
    RouterOptions opt;
    opt.live_view = &server;
    std::string setup;
    opt.progress = [&](const Progress& p) {
        if (p.phase == "negotiate" && setup.empty()) setup = server.state_json();
    };
    const auto res = route_board(board, opt);
    REQUIRE(verify_routes(board, res, opt).empty());
    const std::string lines = "\"airlines\":[[0,6000,7000,3000,3000],[0,16000,7000,15000,3000]]";
    CHECK_THAT(setup, ContainsSubstring(lines));
    CHECK_THAT(server.state_json(), ContainsSubstring(lines));
}

TEST_CASE("live_view: keep both fragments of each removed wire in source order", "[live_view]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "A1", 2000, 3000}, {"SMD1", "A2", 12000, 3000},
               {"SMD1", "B1", 2000, 7000}, {"SMD1", "B2", 12000, 7000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    s.wiring = "(wire (path F.Cu 250 2000 3000 4000 3000 10000 3000 12000 3000) (net A))"
               "(wire (path F.Cu 250 2000 7000 4000 7000 10000 7000 12000 7000) (net B))";
    const auto board = read_dsn(krtest::make_dsn(s));
    LiveViewServer server;
    REQUIRE(server.start(board));
    RouterOptions opt;
    opt.only_nets = opt.reroute_nets = {"A", "B"};
    opt.reroute_box = Box{3000, 2000, 11000, 8000};
    opt.live_view = &server;
    const auto res = route_board(board, opt);
    REQUIRE(res.fixed_wire_kept_parts.size() == 4);
    CHECK(verify_routes(board, res, opt).empty());
    CHECK(krtest::copper_connected(board, res, 0, true));
    CHECK(krtest::copper_connected(board, res, 1, true));
    CHECK_THAT(server.state_json(), ContainsSubstring(
        "\"segments\":[[0,0,250,2000,3000,4000,3000],[0,0,250,10000,3000,12000,3000],"
        "[1,0,250,2000,7000,4000,7000],[1,0,250,10000,7000,12000,7000]"));
}

TEST_CASE("live_view: final and intermediate snapshots draw retained incremental copper and respect kTouchTol",
          "[live_view][incremental]") {
    // 3-pad incremental fixture matching tests/test_incremental.cpp:331:
    // T1-T2 are already joined by existing copper (via-bridged F.Cu -> B.Cu); T3 is under a keepout.
    // Final live snapshot must draw the retained segments & via (with vias_count >= 1) in BOTH
    // intermediate and final snapshots, and emit exactly ONE airline (for T3), not two.
    krtest::BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 9000, 5000}, {"TP1", "T3", 16000, 5000}};
    s.nets = {{"N", {"T1-1", "T2-1", "T3-1"}}};
    s.extra_structure =
        "    (keepout \"\" (circle F.Cu 2400 16000 5000))\n"
        "    (keepout \"\" (circle B.Cu 2400 16000 5000))\n";
    s.wiring =
        "    (wire (path F.Cu 250 3000 5000 6000 5000) (net N))\n"
        "    (via \"Via[0-1]_600:300_um\" 6000 5000 (net N))\n"
        "    (wire (path B.Cu 250 6000 5000 9000 5000) (net N))\n";
    Board b = read_dsn(krtest::make_dsn(s));

    LiveViewServer server;
    REQUIRE(server.start(b, 0));
    std::string setup_state;
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.live_view = &server;
    opt.progress = [&](const Progress& p) {
        if (setup_state.empty() && p.phase == "negotiate") setup_state = server.state_json();
    };
    RouteResult res = route_board(b, opt);
    REQUIRE(res.nets[0].connections == 2);
    REQUIRE(res.nets[0].connections_existing == 1);
    REQUIRE(res.nets[0].connections_routed == 1);
    REQUIRE(verify_routes(b, res, opt).empty());

    // Intermediate snapshot already draws retained fixed tracks and via (with effective span [0,1]).
    REQUIRE_FALSE(setup_state.empty());
    CHECK_THAT(setup_state, ContainsSubstring("[0,0,250,3000,5000,6000,5000]"));
    CHECK_THAT(setup_state, ContainsSubstring("[0,1,250,6000,5000,9000,5000]"));
    CHECK_THAT(setup_state, ContainsSubstring("[0,6000,5000,600,0,1]"));
    CHECK_THAT(setup_state, ContainsSubstring("\"vias_count\":1"));

    // Final snapshot draws retained fixed tracks & via and emits exactly ONE airline (T3 -> T2).
    const std::string st = server.state_json();
    CHECK_THAT(st, ContainsSubstring("\"done\":true"));
    CHECK_THAT(st, ContainsSubstring("\"unrouted\":1"));
    CHECK_THAT(st, ContainsSubstring("[0,0,250,3000,5000,6000,5000]"));
    CHECK_THAT(st, ContainsSubstring("[0,1,250,6000,5000,9000,5000]"));
    CHECK_THAT(st, ContainsSubstring("[0,6000,5000,600,0,1]"));
    CHECK_THAT(st, ContainsSubstring("\"vias_count\":1"));
    const std::size_t a_start = st.find("\"airlines\":[");
    REQUIRE(a_start != std::string::npos);
    const std::size_t a_end = st.find("],\"history\":", a_start);
    REQUIRE(a_end != std::string::npos);
    const std::string airlines = st.substr(a_start, a_end - a_start + 1);
    CHECK(airlines == "\"airlines\":[[0,16000,5000,9000,5000]]");
    server.stop();

    // Overlapping retained segments (1 um overlap) count as existing connectivity;
    // a 0.4 um gap or edge-touch does not (matching KiCad 10.0.9 and analyse_existing()).
    {
        krtest::BoardSpec gs;
        gs.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 9000, 5000}, {"TP1", "T3", 16000, 5000}};
        gs.nets = {{"N", {"T1-1", "T2-1", "T3-1"}}};
        gs.extra_structure =
            "    (keepout \"\" (circle F.Cu 2400 16000 5000))\n"
            "    (keepout \"\" (circle B.Cu 2400 16000 5000))\n";
        Board gb = read_dsn(krtest::make_dsn(gs));
        // Width 250 (r=125): overlap by 1 um at x = 6000.
        gb.fixed_wires.push_back({0, 0, 250.0, {{3000.0, 5000.0}, {5875.5, 5000.0}}});
        gb.fixed_wires.push_back({0, 0, 250.0, {{6124.5, 5000.0}, {9000.0, 5000.0}}});

        LiveViewServer gsrv;
        REQUIRE(gsrv.start(gb, 0));
        RouterOptions gopt;
        gopt.edge_clearance_um = 300;
        gopt.live_view = &gsrv;
        RouteResult gres = route_board(gb, gopt);
        REQUIRE(gres.nets[0].connections_existing == 1);
        REQUIRE(gres.nets[0].connections_routed == 1);
        const std::string gst = gsrv.state_json();
        const std::size_t ga0 = gst.find("\"airlines\":[");
        REQUIRE(ga0 != std::string::npos);
        const std::size_t ga1 = gst.find("],\"history\":", ga0);
        REQUIRE(ga1 != std::string::npos);
        CHECK(gst.substr(ga0, ga1 - ga0 + 1) == "\"airlines\":[[0,16000,5000,9000,5000]]");
        gsrv.stop();
    }

    // Partly removed fixed wire (--drop-dangling produces fixed_wire_kept_parts): kept part is
    // drawn and counted as connected, while the pruned dangling tail is omitted.
    {
        krtest::BoardSpec ds;
        ds.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 9000, 5000}, {"TP1", "T3", 16000, 5000}};
        ds.nets = {{"N", {"T1-1", "T2-1", "T3-1"}}};
        ds.extra_structure =
            "    (keepout \"\" (circle F.Cu 2400 16000 5000))\n"
            "    (keepout \"\" (circle B.Cu 2400 16000 5000))\n";
        // Single polyline from T1 -> T2 -> dangling stub (9000, 8000): --drop-dangling trims the tail
        // into fixed_wire_kept_parts while keeping T1-T2 connected.
        ds.wiring = "    (wire (path F.Cu 250 3000 5000 9000 5000 9000 8000) (net N))\n";
        Board db = read_dsn(krtest::make_dsn(ds));

        LiveViewServer dsrv;
        REQUIRE(dsrv.start(db, 0));
        RouterOptions dopt;
        dopt.edge_clearance_um = 300;
        dopt.drop_dangling = true;
        dopt.live_view = &dsrv;
        RouteResult dres = route_board(db, dopt);
        REQUIRE_FALSE(dres.fixed_wire_kept_parts.empty());
        REQUIRE(dres.nets[0].connections_existing == 1);
        const std::string dst = dsrv.state_json();
        CHECK_THAT(dst, ContainsSubstring("[0,0,250,3000,5000,9000,5000]"));
        CHECK_THAT(dst, !ContainsSubstring("9000,8000"));
        CHECK_THAT(dst, ContainsSubstring("\"airlines\":[[0,16000,5000,9000,5000]]"));
        dsrv.stop();
    }

    // 1-point fixed wire is discarded (neither rendered nor counted as connecting pads).
    {
        krtest::BoardSpec os;
        os.comps = {{"SMD1", "P1", 3000, 5000}, {"SMD1", "P2", 5000, 5000}};
        os.nets = {{"N", {"P1-1", "P2-1"}}};
        os.extra_structure =
            "    (keepout \"\" (circle F.Cu 2400 5000 5000))\n"
            "    (keepout \"\" (circle B.Cu 2400 5000 5000))\n";
        Board ob = read_dsn(krtest::make_dsn(os));
        // A single-point wire with huge width would falsely bridge P1 and P2 if not discarded.
        ob.fixed_wires.push_back({0, 0, 4000.0, {{4000.0, 5000.0}}});

        LiveViewServer osrv;
        REQUIRE(osrv.start(ob, 0));
        RouterOptions oopt;
        oopt.edge_clearance_um = 300;
        oopt.live_view = &osrv;
        RouteResult ores = route_board(ob, oopt);
        CHECK(ores.connections_routed == 0);
        const std::string ost = osrv.state_json();
        CHECK_THAT(ost, ContainsSubstring("\"segments\":[]"));
        CHECK_THAT(ost, ContainsSubstring("\"airlines\":[[0,5000,5000,3000,5000]]"));
        osrv.stop();
    }
}

TEST_CASE("live_view: final airlines respect effective blind/backdrilled via spans and sweep-line scaling",
          "[live_view][incremental]") {
    // 4-layer board: F.Cu (0), In1.Cu (1), In2.Cu (2), B.Cu (3).
    // P1 is SMD on F.Cu, P2 is SMD on B.Cu (under keepout so router cannot route it), P3 is SMD on F.Cu (under keepout).
    // A blind fixed via spanning ONLY [0, 1] at (6000, 5000) must NOT bridge the F.Cu wire from P1 to the B.Cu wire to P2!
    krtest::BoardSpec s;
    s.layers = 4;
    s.comps = {
        {"SMD1", "P1", 3000, 5000, "front"},
        {"SMD1", "P2", 9000, 5000, "back"},
        {"SMD1", "P3", 16000, 5000, "front"},
    };
    s.nets = {{"N", {"P1-1", "P2-1", "P3-1"}}};
    s.extra_structure =
        "    (keepout \"\" (circle F.Cu 2000 9000 5000))\n"
        "    (keepout \"\" (circle B.Cu 2000 9000 5000))\n"
        "    (keepout \"\" (circle F.Cu 2000 16000 5000))\n"
        "    (keepout \"\" (circle B.Cu 2000 16000 5000))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    // Prevent the router from dropping a new through-via to bridge P1's F.Cu stub and P2's B.Cu stub
    // (the test verifies that only the existing blind/backdrilled fixed via cannot bridge F.Cu to B.Cu).
    b.nets[0].via = -1;
    b.fixed_wires.push_back({0, 0, 250.0, {{3000.0, 5000.0}, {6000.0, 5000.0}}});
    b.fixed_wires.push_back({0, 3, 250.0, {{6000.0, 5000.0}, {9000.0, 5000.0}}});
    FixedVia blind;
    blind.net = 0;
    blind.padstack = 0;
    blind.pos = {6000.0, 5000.0};
    blind.kind = ViaKind::Blind;
    blind.layer_from = 0;
    blind.layer_to = 1;
    b.fixed_vias.push_back(blind);

    LiveViewServer srv;
    REQUIRE(srv.start(b, 0));
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.max_iterations = 0;
    opt.live_view = &srv;
    RouteResult res = route_board(b, opt);
    REQUIRE(res.nets[0].connections == 2);
    const std::string st = srv.state_json();
    // Both P2 (9000,5000) and P3 (16000,5000) remain disconnected from P1 (3000,5000),
    // and the blind via carries its effective [0, 1] layer span in the live payload.
    CHECK_THAT(st, ContainsSubstring("\"vias\":[[0,6000,5000,600,0,1]]"));
    CHECK_THAT(st, ContainsSubstring("[0,9000,5000,3000,5000]"));
    CHECK_THAT(st, ContainsSubstring("[0,16000,5000,3000,5000]"));
    srv.stop();

    // Backdrilled through-via padstack (backdrill removes barrel on layers 2..3 -> effective span [0, 1])
    // must likewise NOT bridge F.Cu (0) to B.Cu (3) and reports effective span [0, 1].
    Board bd = b;
    bd.fixed_vias[0].kind = ViaKind::Through;
    bd.fixed_vias[0].layer_from = -1;
    bd.fixed_vias[0].layer_to = -1;
    bd.vias[0].backdrill_from = 2;
    bd.vias[0].backdrill_to = 3;

    LiveViewServer bdsrv;
    REQUIRE(bdsrv.start(bd, 0));
    opt.live_view = &bdsrv;
    (void)route_board(bd, opt);
    const std::string bdst = bdsrv.state_json();
    CHECK_THAT(bdst, ContainsSubstring("\"vias\":[[0,6000,5000,600,0,1]]"));
    CHECK_THAT(bdst, ContainsSubstring("[0,9000,5000,3000,5000]"));
    CHECK_THAT(bdst, ContainsSubstring("[0,16000,5000,3000,5000]"));
    bdsrv.stop();

    // 2D spatial index scalability: (1) long horizontal chain of 400 segments joining T1..T2 plus boxed-in T3;
    // (2) 2,000 separated horizontal segments stacked vertically (all sharing X [2000, 12000], separated in Y)
    //     which would degrade an X-only sweep to O(N^2).
    krtest::BoardSpec ls;
    ls.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 12000, 5000}, {"TP1", "T3", 17000, 5000}};
    ls.nets = {{"CHAIN", {"T1-1", "T2-1", "T3-1"}}};
    ls.extra_structure =
        "    (keepout \"\" (circle F.Cu 2000 17000 5000))\n"
        "    (keepout \"\" (circle B.Cu 2000 17000 5000))\n";
    Board lb = read_dsn(krtest::make_dsn(ls));
    FixedWire chain;
    chain.net = 0;
    chain.layer = 0;
    chain.width = 250.0;
    for (int i = 0; i <= 400; ++i) chain.pts.push_back({2000.0 + i * 25.0, 5000.0});
    lb.fixed_wires.push_back(std::move(chain));

    LiveViewServer lsrv;
    REQUIRE(lsrv.start(lb, 0));
    RouterOptions lopt;
    lopt.edge_clearance_um = 300;
    lopt.live_view = &lsrv;
    RouteResult lres = route_board(lb, lopt);
    REQUIRE(lres.nets[0].connections_existing == 1);
    const std::string lst = lsrv.state_json();
    const std::size_t la0 = lst.find("\"airlines\":[");
    REQUIRE(la0 != std::string::npos);
    const std::size_t la1 = lst.find("],\"history\":", la0);
    REQUIRE(la1 != std::string::npos);
    CHECK(lst.substr(la0, la1 - la0 + 1) == "\"airlines\":[[0,17000,5000,12000,5000]]");
    lsrv.stop();

    // Vertically stacked separated segments sharing the same X range resolve quickly in the 2D grid.
    {
        krtest::BoardSpec vs;
        vs.w = 20000;
        vs.h = 1200000;
        vs.comps = {{"SMD1", "P1", 2000, 5000}, {"SMD1", "P2", 12000, 5000}, {"SMD1", "P3", 17000, 5000}};
        vs.nets = {{"VSTACK", {"P1-1", "P2-1", "P3-1"}}};
        vs.extra_structure =
            "    (keepout \"\" (circle F.Cu 2000 17000 5000))\n"
            "    (keepout \"\" (circle B.Cu 2000 17000 5000))\n";
        Board vb = read_dsn(krtest::make_dsn(vs));
        vb.fixed_wires.push_back({0, 0, 250.0, {{2000.0, 5000.0}, {12000.0, 5000.0}}});
        for (int row = 1; row <= 2000; ++row) {
            const double y = 10000.0 + row * 500.0;
            vb.fixed_wires.push_back({0, 0, 200.0, {{2000.0, y}, {12000.0, y}}});
        }
        LiveViewServer vsrv;
        REQUIRE(vsrv.start(vb, 0));
        RouterOptions vopt;
        vopt.edge_clearance_um = 300;
        vopt.max_iterations = 0;
        vopt.live_view = &vsrv;
        RouteResult vres = route_board(vb, vopt);
        REQUIRE(vres.nets[0].connections == 2);
        const std::string vst = vsrv.state_json();
        const std::size_t va0 = vst.find("\"airlines\":[");
        REQUIRE(va0 != std::string::npos);
        const std::size_t va1 = vst.find("],\"history\":", va0);
        REQUIRE(va1 != std::string::npos);
        CHECK(vst.substr(va0, va1 - va0 + 1) == "\"airlines\":[[0,17000,5000,12000,5000]]");
        vsrv.stop();
    }
}

TEST_CASE("live_view: include native zones with windows on each copper layer", "[live_view]") {
    Board board;
    board.layers = {{"F.Cu", false}, {"B.Cu", false}};
    board.nets.emplace_back().name = "GND";
    KiCadPcb pcb;
    auto& zone = pcb.zones.emplace_back();
    zone.net_name = "GND";
    zone.layers = {"F.Cu", "B.Cu"};
    zone.outline_um = {{0, 0}, {3000, 0}, {3000, 3000}, {0, 3000}};
    zone.cutouts_um = {{{100, 100}, {200, 100}, {200, 200}}};
    LiveViewServer server;
    REQUIRE(server.start(board, 0, nullptr, &pcb));
    const auto json = server.state_json();
    CHECK_THAT(json, ContainsSubstring(R"("planes":[{"net":0,"shape":{"l":0)"));
    CHECK_THAT(json, ContainsSubstring(R"("net":0,"shape":{"l":1)"));
    CHECK_THAT(json, ContainsSubstring(R"("holes":[[[100,-100],[200,-100],[200,-200]]])"));
}

TEST_CASE("live_view: generated planes reach both views at setup and after route selection", "[live_view]") {
    krtest::BoardSpec s;
    s.layers = 8;
    s.comps = {{"TP1", "G1", 5000, 5000}, {"TP1", "G2", 15000, 5000}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}};
    const auto board = read_dsn(krtest::make_dsn(s));
    LiveViewServer server;
    REQUIRE(server.start(board));
    RouterOptions opt;
    opt.plane_specs = {"GND:In5.Cu"};
    opt.live_view = &server;
    std::string mid;
    opt.progress = [&](const Progress& p) {
        if (p.phase == "verify") mid = server.state_json();
    };
    const auto res = route_board(board, opt);
    REQUIRE(res.power_planes.zones.size() == 1);
    const std::string plane = R"("generated_planes":[{"net":0,"shape":{"l":5,"k":"poly")";
    CHECK_THAT(mid, ContainsSubstring(plane));
    CHECK_THAT(server.state_json(), ContainsSubstring(plane));
    const auto html = LiveViewServer::index_html();
    CHECK_THAT(html, ContainsSubstring("['Planes',"));
    CHECK_THAT(html, ContainsSubstring("layerVis[shape.l] === false"));
    CHECK_THAT(html, ContainsSubstring("drawPlanes(layerIdx, false)"));
    CHECK_THAT(html, ContainsSubstring("drawPlanes(layer, true)"));
}

TEST_CASE("live_view: conductive planes and fanout airlines appear in intermediate and final snapshots",
          "[live_view]") {
    // A. Skipped fanout net with a B.Cu pour: F1 fans out to the pour, F2 is boxed in by a
    //    keepout so its fanout fails, and B3 is a back-layer pad outside the pour (excluded by
    //    plan_fanout() for ordinary pours). Both intermediate and final snapshots must emit ONLY
    //    ONE airline (for F2), never a spurious airline for B3.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 12000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "F1", 5000, 6000, "front"},
            {"SMD1", "F2", 15000, 6000, "front"},
            {"SMD1", "B3", 22000, 6000, "back"},
        };
        s.nets = {{"GND", {"F1-1", "F2-1", "B3-1"}}};
        s.extra_structure =
            "    (plane GND (polygon B.Cu 0 1000 1000 19000 1000 19000 11000 1000 11000)\n"
            "      (window (polygon B.Cu 0 13000 4000 17000 4000 17000 8000 13000 8000)))\n"
            "    (keepout \"\" (circle F.Cu 2400 15000 6000))\n"
            "    (keepout \"\" (circle B.Cu 2400 15000 6000))\n";
        Board b = read_dsn(krtest::make_dsn(s));

        LiveViewServer srv;
        REQUIRE(srv.start(b, 0));
        std::string mid_state;
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.skip_nets = {"GND"};
        opt.plane_fanout_um = 2000;
        opt.live_view = &srv;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "verify") mid_state = srv.state_json();
        };
        RouteResult res = route_board(b, opt);
        REQUIRE(res.nets[0].fanout);
        REQUIRE(res.nets[0].fanout_pads.size() == 3);
        CHECK(res.nets[0].fanout_pads[0] == 1);
        CHECK(res.nets[0].fanout_pads[1] == 1);
        CHECK(res.nets[0].fanout_pads[2] == 0);
        REQUIRE(res.nets[0].connections == 2);
        REQUIRE(res.nets[0].connections_routed == 1);
        REQUIRE(verify_routes(b, res, opt).empty());

        // Intermediate snapshot (captured before verify) and final done snapshot both emit ONLY F2's airline.
        REQUIRE_FALSE(mid_state.empty());
        CHECK_THAT(mid_state, ContainsSubstring(R"("planes":[{"net":0,"shape":{"l":1,"k":"poly")"));
        CHECK_THAT(mid_state, ContainsSubstring(R"("holes":[[[13000,4000],[17000,4000])"));
        CHECK_THAT(mid_state, ContainsSubstring("[0,15000,6000,"));
        CHECK_THAT(mid_state, !ContainsSubstring("[0,22000,6000,"));
        const std::string st = srv.state_json();
        CHECK_THAT(st, ContainsSubstring("\"done\":true"));
        CHECK_THAT(st, ContainsSubstring("\"unrouted\":1"));
        CHECK_THAT(st, ContainsSubstring("[0,15000,6000,"));
        CHECK_THAT(st, !ContainsSubstring("[0,22000,6000,"));
        // Verify F2's airline points to the nearest cutout rim (distance 2000 um), NOT to (15000,6000) itself.
        CHECK_THAT(st, !ContainsSubstring("[0,15000,6000,15000,6000]"));
        srv.stop();
    }

    // B. Non-fanout 3-pad net where P1 and P2 touch a conductive F.Cu plane and P3 is boxed in outside:
    //    final airlines must count P1 and P2 as united by the plane and emit exactly ONE airline (for P3).
    {
        krtest::BoardSpec s;
        s.w = 20000;
        s.h = 12000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "P1", 3000, 6000, "front"},
            {"SMD1", "P2", 8000, 6000, "front"},
            {"SMD1", "P3", 16000, 6000, "front"},
        };
        s.nets = {{"PWR", {"P1-1", "P2-1", "P3-1"}}};
        s.extra_structure =
            "    (plane PWR (polygon F.Cu 0 1500 4000 9500 4000 9500 8000 1500 8000))\n"
            "    (keepout \"\" (circle F.Cu 2400 16000 6000))\n"
            "    (keepout \"\" (circle B.Cu 2400 16000 6000))\n";
        Board b = read_dsn(krtest::make_dsn(s));

        LiveViewServer srv;
        REQUIRE(srv.start(b, 0));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.max_iterations = 0;
        opt.live_view = &srv;
        RouteResult res = route_board(b, opt);
        REQUIRE_FALSE(res.nets[0].fanout);
        const std::string st = srv.state_json();
        const std::size_t a0 = st.find("\"airlines\":[");
        REQUIRE(a0 != std::string::npos);
        const std::size_t a1 = st.find("],\"history\":", a0);
        REQUIRE(a1 != std::string::npos);
        CHECK(st.substr(a0, a1 - a0 + 1) == "\"airlines\":[[0,16000,6000,8000,6000]]");
        srv.stop();
    }
}

TEST_CASE("live_view: CLI --live and --live-port options and byte-identical output", "[live_view][cli]") {
    TempDir d;
    const std::string dsn = d.file("cross.dsn", crossing_board_dsn());
    fs::create_directories(d.path / "base");
    fs::create_directories(d.path / "live");
    fs::create_directories(d.path / "live_eq");
    fs::create_directories(d.path / "live_port");
    const std::string ses_base = (d.path / "base" / "out.ses").string();
    const std::string ses_live = (d.path / "live" / "out.ses").string();
    const std::string ses_eq = (d.path / "live_eq" / "out.ses").string();
    const std::string ses_port = (d.path / "live_port" / "out.ses").string();

    auto run = [](std::vector<std::string> args) {
        std::ostringstream o, e;
        int c = run_cli(args, o, e);
        return std::tuple<int, std::string, std::string>{c, o.str(), e.str()};
    };

    // Bare --live defaults to ephemeral port 0 (matching docs/PLAN.md), allowing concurrent sessions.
    CHECK(LiveViewServer::kDefaultPort == 0);
    CHECK(RouterOptions{}.live_port == 0);
    {
        Board board = read_dsn(crossing_board_dsn());
        LiveViewServer s1, s2;
        REQUIRE(s1.start(board));
        REQUIRE(s2.start(board));
        CHECK(s1.port() > 0);
        CHECK(s2.port() > 0);
        CHECK(s1.port() != s2.port());
        s1.stop();
        s2.stop();
    }

    const std::string report = (d.path / "route.json").string();
    auto [c0, o0, e0] = run({"--input", dsn, "--output", ses_base, "--edge-clearance-um", "300",
                            "--report", report});
    REQUIRE(c0 == kExitOk);
    CHECK(read_file(report).find("\"stage_hashes\"") == std::string::npos);

    auto [code, out, err] = run({"--input", dsn, "--output", ses_eq, "--edge-clearance-um", "300",
                                 "--stage-hashes", "--report", report});
    REQUIRE(code == kExitOk);
    CHECK(read_file(ses_eq) == read_file(ses_base));
    const auto hashes = read_file(report);
    CHECK_THAT(hashes, ContainsSubstring("\"stage_hashes\": ["));
    for (const char* stage : {"escape", "negotiate", "endgame", "cleanup", "verify", "done"})
        CHECK_THAT(hashes, ContainsSubstring(std::string("\"stage\": \"") + stage + "\""));
    CHECK_THAT(hashes, ContainsSubstring("\"airlines\": \""));

    // Bare --live (no --live-port) uses ephemeral port 0 and produces byte-identical .ses.
    auto [c1, o1, e1] = run({"--input", dsn, "--output", ses_live, "--edge-clearance-um", "300", "--live"});
    REQUIRE(c1 == kExitOk);
    CHECK_THAT(e1, ContainsSubstring("Live viewer: http://127.0.0.1:"));
    CHECK(read_file(ses_live) == read_file(ses_base));

    auto [c2, o2, e2] = run({"--input", dsn, "--output", ses_eq, "--edge-clearance-um", "300", "--live=0"});
    REQUIRE(c2 == kExitOk);
    CHECK_THAT(e2, ContainsSubstring("Live viewer: http://127.0.0.1:"));
    CHECK(read_file(ses_eq) == read_file(ses_base));

    // --live-port N alone enables the live viewer (implies --live) and routes identically.
    auto [c3, o3, e3] = run({"--input", dsn, "--output", ses_port, "--edge-clearance-um", "300", "--live-port", "0"});
    REQUIRE(c3 == kExitOk);
    CHECK_THAT(e3, ContainsSubstring("Live viewer: http://127.0.0.1:"));
    CHECK(read_file(ses_port) == read_file(ses_base));

    // Usage validation.
    CHECK(std::get<0>(run({"--live-board"})) == kExitUsage);
    CHECK(std::get<0>(run({"--live-board", dsn})) == kExitUsage);
    CHECK(std::get<0>(run({"--live-board", "a.kicad_pcb", "--output", ses_live})) == kExitUsage);
    CHECK(std::get<0>(run({"--live-board", d.at("missing.kicad_pcb")})) == kExitError);
    CHECK(std::get<0>(run({"--live-hold"})) == kExitUsage);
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

TEST_CASE("live_view: a finished board can show KiCad parts and silkscreen", "[live_view][scene]") {
    LiveViewServer server;
    const auto get = [&](const std::string& path, const std::string& headers = "") {
        return server.handle_http_request("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" + headers + "\r\n");
    };
    const auto token = "X-HyperRoute-Token: " + server.stop_token() + "\r\n";
    CHECK(get("/").find("createScene(") == std::string::npos);
    CHECK(get("/api/scene", token).starts_with("HTTP/1.1 404"));
    server.prepare_scene();
    CHECK(get("/api/scene", token).starts_with("HTTP/1.1 202"));
    CHECK(get("/").find("createScene(") != std::string::npos);
    server.scene_error("No board");
    CHECK(get("/api/scene", token).starts_with("HTTP/1.1 422"));
    CHECK(get("/api/scene", token).ends_with("No board"));
    const std::string binary("glTF\0data", 9);
    server.publish_scene(binary);
    CHECK(server.handle_http_request("POST /api/scene HTTP/1.1\r\nHost: 127.0.0.1\r\n" + token + "\r\n")
              .starts_with("HTTP/1.1 405"));
    CHECK(get("/api/scene").starts_with("HTTP/1.1 403"));
    CHECK(get("/api/scene", token + "Origin: https://example.com\r\n").starts_with("HTTP/1.1 403"));
    CHECK(get("/api/scene", token + "Host: example.com\r\n").starts_with("HTTP/1.1 403"));
    const auto response = get("/api/scene", token);
    CHECK(response.starts_with("HTTP/1.1 200"));
    CHECK(response.ends_with(binary));
    CHECK(response.find("Content-Type: model/gltf-binary") != std::string::npos);
    const auto html = get("/");
    CHECK(html.find("openSceneViewer(STOP_TOKEN)") != std::string::npos);
    CHECK(html.find(binary) == std::string::npos);
    CHECK(html.find("createScene(") != std::string::npos);
    CHECK(html.find("silkscreen") != std::string::npos);
    CHECK(html.find("gl.drawElements(") != std::string::npos);
}

TEST_CASE("live_view: 3D studio viewer exposes all 14 graphical projections, PBR stage, and offline PNG/video export",
          "[live_view][scene]") {
    LiveViewServer server;
    server.prepare_scene();
    const auto resp = server.handle_http_request("GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    REQUIRE(resp.starts_with("HTTP/1.1 200 OK"));
    const auto body_pos = resp.find("\r\n\r\n");
    REQUIRE(body_pos != std::string::npos);
    const std::string html = resp.substr(body_pos + 4);

    // Every graphical projection button in both the KiCad 3D scene and the ray-traced 3D view.
    for (const char* proj : {"plan", "elevation", "first-angle", "third-angle", "isometric", "dimetric", "trimetric",
                             "cabinet", "cavalier", "military", "1-point", "2-point", "3-point", "curvilinear"}) {
        CAPTURE(proj);
        CHECK_THAT(html, ContainsSubstring(std::string("data-proj=\"") + proj + "\""));
        CHECK_THAT(html, ContainsSubstring(std::string("data-proj3d=\"") + proj + "\""));
    }
    for (const char* group : {"Multiview", "Axonometric", "Oblique", "Perspective"}) {
        CAPTURE(group);
        CHECK_THAT(html, ContainsSubstring(group));
    }

    // Projection math uniforms and shaders (orthographic, oblique shear, architectural shift, curvilinear fisheye).
    CHECK_THAT(html, ContainsSubstring("isOrtho"));
    CHECK_THAT(html, ContainsSubstring("shear"));
    CHECK_THAT(html, ContainsSubstring("lensShift"));
    CHECK_THAT(html, ContainsSubstring("sampleUv("));
    CHECK_THAT(html, ContainsSubstring("uProjMode"));
    CHECK_THAT(html, ContainsSubstring("uShear"));
    CHECK_THAT(html, ContainsSubstring("uCurve"));

    // Studio stage presets (Studio Gray, Lightbox White, Studio Dark), PBR micro-roughness, filmic tone mapping, and grid toggle.
    CHECK_THAT(html, ContainsSubstring("studioBackdrop"));
    CHECK_THAT(html, ContainsSubstring("Studio Gray"));
    CHECK_THAT(html, ContainsSubstring("Lightbox White"));
    CHECK_THAT(html, ContainsSubstring("Studio Dark"));
    CHECK_THAT(html, ContainsSubstring("id=\"scene-stage\""));
    CHECK_THAT(html, ContainsSubstring("id=\"sel-stage\""));
    CHECK_THAT(html, ContainsSubstring("fbm("));
    CHECK_THAT(html, ContainsSubstring("vec3 aces("));
    CHECK_THAT(html, ContainsSubstring("Studio Red"));
    CHECK_THAT(html, ContainsSubstring("id=\"scene-grid\""));

    // Offline PNG, turntable video, and bottom-up fly-through playback/video export (zero external URLs).
    CHECK_THAT(html, ContainsSubstring("id=\"scene-save\""));
    CHECK_THAT(html, ContainsSubstring("id=\"scene-video\""));
    CHECK_THAT(html, ContainsSubstring("id=\"scene-flythrough\""));
    CHECK_THAT(html, ContainsSubstring("id=\"scene-flythrough-video\""));
    CHECK_THAT(html, ContainsSubstring("id=\"btn-3d-png\""));
    CHECK_THAT(html, ContainsSubstring("id=\"btn-3d-video\""));
    CHECK_THAT(html, ContainsSubstring("id=\"btn-3d-flythrough\""));
    CHECK_THAT(html, ContainsSubstring("id=\"btn-3d-flythrough-video\""));
    CHECK_THAT(html, ContainsSubstring("setFlythrough"));
    CHECK_THAT(html, ContainsSubstring("drawFlySurface"));
    CHECK_THAT(html, ContainsSubstring("partOffset"));
    CHECK_THAT(html, ContainsSubstring("flyGlass"));
    CHECK_THAT(html, ContainsSubstring("uFly"));
    CHECK_THAT(html, ContainsSubstring("uCompTex"));
    CHECK_THAT(html, ContainsSubstring("HyperRoute-flythrough."));
    CHECK_THAT(html, ContainsSubstring("captureStream"));
    CHECK_THAT(html, ContainsSubstring("MediaRecorder"));
    CHECK(html.find("http://") == std::string::npos);
    CHECK(html.find("https://") == std::string::npos);
}

TEST_CASE("live_view: keep project models and other properties in the export", "[live_view][scene]") {
    const std::string input = R"pcb((kicad_pcb
        (setup (stackup (layer "F.Mask" (color "Purple"))))
        (footprint "A" (property "Reference" "U1") (property "Value" "${KISYS3DMOD}/a.wrl")
            (model "${KISYS3DMOD}/a.wrl") (model "${KICAD6_3DMODEL_DIR}/b.wrl"))
        (footprint "B" (property "Reference" "U2")
            (model "${KIPRJMOD}/my parts/c.step") (model "d.wrl"))
        (footprint "C" (property "Reference" "U3") (attr smd dnp))
        (footprint "D" (property "Reference" "U4") (attr smd))))pcb";
    const auto scene = detail::prepare_scene(input, "project");
    CHECK(scene.references == std::set<std::string>{"U1", "U2", "U4"});
    CHECK(scene.mask == "Purple");
    CHECK_THAT(scene.board, ContainsSubstring(R"((property "Value" "${KISYS3DMOD}/a.wrl"))"));
    CHECK_THAT(scene.board, ContainsSubstring(R"((model "${KICAD10_3DMODEL_DIR}/a.step"))"));
    CHECK_THAT(scene.board, ContainsSubstring(R"((model "${KICAD10_3DMODEL_DIR}/b.step"))"));
    CHECK_THAT(scene.board, ContainsSubstring("project/my parts/c.step"));
    CHECK_THAT(scene.board, ContainsSubstring("project/d.wrl"));
    CHECK_THROWS(detail::prepare_scene("(not_a_board)", "project"));
}

namespace {

std::string triangle_glb() {
    std::string json = R"({
        "asset":{"version":"2.0","generator":"/private/path"},
        "scene":0,"scenes":[{"nodes":[0,1]}],
        "nodes":[{"name":"board","mesh":0},{"name":"U1","children":[2]},{"name":"private","mesh":1}],
        "meshes":[{"name":"private_PCB","primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":2,"material":0}]},
                  {"name":"private_part","primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":2,"material":0}]}],
        "materials":[{"name":"private","pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1]}}],
        "buffers":[{"byteLength":80}],
        "bufferViews":[{"buffer":0,"byteLength":80}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
                     {"bufferView":0,"byteOffset":36,"componentType":5126,"count":3,"type":"VEC3"},
                     {"bufferView":0,"byteOffset":72,"componentType":5123,"count":3,"type":"SCALAR"}]})";
    while (json.size() % 4) json += ' ';
    const auto word = [](std::size_t n) {
        std::string bytes;
        for (int i = 0; i < 4; ++i) bytes += static_cast<char>((n >> (8 * i)) & 255);
        return bytes;
    };
    const std::string payload = word(0) + word(0) + word(0) + word(0x3f800000) + word(0) + word(0) +
        word(0) + word(0) + word(0x3f800000) + std::string(36, '\0') + word(65536) + word(2);
    return "glTF" + word(2) + word(28 + json.size() + payload.size()) + word(json.size()) + "JSON" + json +
           word(payload.size()) + std::string("BIN\0", 4) + payload;
}

}  // namespace

TEST_CASE("live_view: strip private model data and reject damaged GLB files", "[live_view][scene]") {
    std::ostringstream log;
    const auto glb = triangle_glb();
    const detail::SceneSource source{"", {"U1", "U2", "U3"}, "Green", {}, {}, {}};
    const auto scene = detail::filter_scene(glb, source, 2, log);
    CHECK(scene.ends_with(glb.substr(glb.size() - 88)));
    CHECK(scene.find("private") == std::string::npos);
    CHECK_THAT(scene, ContainsSubstring(R"("name":"U1")"));
    CHECK_THAT(scene, ContainsSubstring(R"("missing":["U2","U3"])"));
    CHECK_THAT(scene, ContainsSubstring(R"("exitCode":2)"));
    CHECK_THAT(log.str(), ContainsSubstring("U2, U3"));
    for (const auto offset : {0u, 4u, 8u, 12u, 16u, 20u}) {
        auto bad = glb;
        bad[offset] = '!';
        CHECK_THROWS(detail::filter_scene(bad, source, 0, log));
    }
    CHECK_THROWS(detail::filter_scene("glTF", source, 0, log));
    CHECK_THROWS(detail::filter_scene(glb.substr(0, glb.size() - 1), source, 0, log));
    auto bad = glb;
    bad[bad.size() - 4 - 80] = 'X';
    CHECK_THROWS(detail::filter_scene(bad, source, 0, log));
}

TEST_CASE("live_view: report a missing exporter and keep the regular views", "[live_view][scene]") {
    LiveViewServer server;
    std::ostringstream log;
    TempDir tmp;
    for (const auto& board : {std::string("(kicad_pcb)"), std::string()}) {
        server.prepare_scene();
        int calls = 0;
        detail::hold_viewer(server, board, tmp.path, log, [&] { return ++calls > 1; }, tmp.at("no-cli"));
        const auto response = server.handle_http_request("GET /api/scene HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "X-HyperRoute-Token: " + server.stop_token() + "\r\n\r\n");
        CHECK(response.starts_with("HTTP/1.1 422"));
        CHECK_THAT(response, ContainsSubstring(board.empty() ? "--pcb-in" : "kicad-cli"));
        CHECK(response.find(tmp.path.string()) == std::string::npos);
    }
    server.request_stop();
    detail::hold_viewer(server, "", tmp.path, log, [] { return false; });
}

#ifndef _WIN32
TEST_CASE("live_view: cancel and clean the KiCad export. Keep a usable partial scene", "[live_view][scene]") {
    TempDir tmp;
    const auto original = tmp.file("test.glb", triangle_glb());
    for (const auto& mode : {"partial", "failure", "cancel", "oversize", "log"}) {
        CAPTURE(mode);
        LiveViewServer server;
        server.prepare_scene();
        std::ostringstream log;
        const auto marker = tmp.at("marker-" + std::string(mode));
        const auto script = tmp.file("fake-cli", "#!/bin/sh\n"
            "while [ \"$1\" != -o ]; do shift; done\n"
            "echo \"$2\" > '" + marker + "'\n"
            "case " + mode + " in\n"
            "partial) cp '" + original + "' \"$2\";;\n"
            "cancel) exec sleep 15;;\n"
            "log) dd if=/dev/zero bs=1048576 count=5 && exec sleep 2;;\n"
            "oversize) dd if=/dev/zero of=\"$2\" bs=1 count=1 seek=268435456 && exec sleep 2;;\n"
            "esac\necho 'No model for filename /private/file' >&2\nexit 2\n");
        fs::permissions(script, fs::perms::owner_exec, fs::perm_options::add);
        const auto request = "GET /api/scene HTTP/1.1\r\nHost: 127.0.0.1\r\nX-HyperRoute-Token: " +
                             server.stop_token() + "\r\n\r\n";
        const bool cancel = std::string_view(mode) == "cancel";
        detail::hold_viewer(server, R"((kicad_pcb (footprint "A" (property "Reference" "U2"))))",
                            tmp.path, log, [&] {
            return (cancel && fs::exists(marker) && fs::file_size(marker) > 0) ||
                   !server.handle_http_request(request).starts_with("HTTP/1.1 202");
        }, script);
        std::string output;
        std::getline(std::ifstream(marker), output);
        REQUIRE(!output.empty());
        CHECK_FALSE(fs::exists(fs::path(output).parent_path()));
        const auto response = server.handle_http_request(request);
        CHECK(response.find("/private/") == std::string::npos);
        CHECK(response == server.handle_http_request(request));
        if (cancel || std::string_view(mode) == "oversize" || std::string_view(mode) == "log") {
            // KiCad is still running when the scene or log exceeds the limit.
            CHECK_THAT(log.str(), ContainsSubstring("export stopped"));
        } else {
            CHECK_THAT(response, ContainsSubstring("KiCad could not find a model."));
            CHECK_THAT(response, ContainsSubstring("U2"));
            CHECK_THAT(log.str(), ContainsSubstring("U2"));
            CHECK_THAT(log.str(), ContainsSubstring("returned 2"));
        }
        CHECK(response.starts_with(std::string_view(mode) == "partial" ? "HTTP/1.1 200" : "HTTP/1.1 422"));
    }
}
#endif

namespace {

struct TestVariable {
    using String = fs::path::string_type;
    String name, previous;
    bool had_value;

    TestVariable(const char* key, const String& value) : name(fs::path(key).native()) {
#ifdef _WIN32
        wchar_t* original = nullptr;
        std::size_t length = 0;
        had_value = _wdupenv_s(&original, &length, name.c_str()) == 0 && original;
        if (had_value) previous = original;
        std::free(original);
#else
        const auto* original = std::getenv(name.c_str());
        had_value = original != nullptr;
        if (original) previous = original;
#endif
        set(value, !value.empty());
    }
    void set(const String& value, bool present) const {
#ifdef _WIN32
        _wputenv_s(name.c_str(), present ? value.c_str() : L"");
#else
        if (present) setenv(name.c_str(), value.c_str(), 1);
        else unsetenv(name.c_str());
#endif
    }
    ~TestVariable() { set(previous, had_value); }
};

struct TestDirectory {
    fs::path original = fs::current_path();
    explicit TestDirectory(const fs::path& dir) { fs::current_path(dir); }
    ~TestDirectory() { fs::current_path(original); }
};

std::string scene_request(const LiveViewServer& server) {
    return "GET /api/scene HTTP/1.1\r\nHost: 127.0.0.1\r\nX-HyperRoute-Token: " + server.stop_token() + "\r\n\r\n";
}

std::string one_model(const std::string& path) {
    return "(kicad_pcb (footprint \"A\" (property \"Reference\" \"U2\") (model " + quote_kicad_string(path) + ")))";
}

}  // namespace

TEST_CASE("live_view: use only an absolute PATH directory to start KiCad", "[live_view][scene]") {
    TempDir tmp;
    auto bin = tmp.path / "KiCad station";
    fs::create_directory(bin);
#ifdef _WIN32
    const auto program = "kicad-cli.exe";
    TestVariable search("NoDefaultCurrentDirectoryInExePath", {});
    const auto path = L";.;relative;" + bin.native() + L"\\";
#else
    const auto program = "kicad-cli";
    fs::create_directory(tmp.path / "no-execute");
    std::ofstream(tmp.path / "no-execute" / program) << "Not executable";
    const auto path = ":.:relative:" + (tmp.path / "no-execute").native() + ":" + bin.native() + "/";
#endif
    fs::copy_file(KR_SCENE_CLI, bin / program);
    fs::copy_file(KR_SCENE_DECOY, tmp.path / program);
    fs::create_directory(tmp.path / "relative");
    fs::copy_file(KR_SCENE_DECOY, tmp.path / "relative" / program);
    std::ofstream(bin / "mesh", std::ios::binary) << triangle_glb();
    TestDirectory current(tmp.path);
    TestVariable directories("PATH", path);
    LiveViewServer server;
    REQUIRE(server.start(read_dsn(crossing_board_dsn())));
    std::ofstream(bin / "port") << server.port();
    server.prepare_scene();
    std::ostringstream log;
    const auto request = scene_request(server);
    detail::hold_viewer(server, one_model("part.step"), tmp.path, log, [&] {
        return !server.handle_http_request(request).starts_with("HTTP/1.1 202");
    });
    INFO(log.str());
    CHECK_THAT(log.str(), ContainsSubstring("returned 2"));
    CHECK(log.str().find('\033') == std::string::npos);
    CHECK(fs::is_regular_file(bin / "exported"));
    CHECK(server.handle_http_request(request).starts_with("HTTP/1.1 200"));
}

TEST_CASE("live_view: export in a Unicode project and temporary directory", "[live_view][scene]") {
    TempDir tmp;
    const auto project = tmp.path / u8"\u00e9\u6f22";
    fs::create_directory(project);
#ifdef _WIN32
    const auto program = "kicad-cli.exe";
    TestVariable temp("TEMP", project.native());
    TestVariable temp2("TMP", project.native());
#else
    const auto program = "kicad-cli";
    TestVariable temp("TMPDIR", project.native());
#endif
    fs::copy_file(KR_SCENE_CLI, project / program);
    std::ofstream(project / "mesh", std::ios::binary) << triangle_glb();
    TestVariable directories("PATH", project.native());
    LiveViewServer server;
    server.prepare_scene();
    std::ostringstream log;
    const auto request = scene_request(server);
    const auto board = one_model("${KIPRJMOD}/part.step");
    const auto bytes = (project / "part.step").generic_u8string();
    const std::string expected(bytes.begin(), bytes.end());
    CHECK_THAT(detail::prepare_scene(board, project).board, ContainsSubstring(expected));
    detail::hold_viewer(server, board, project, log, [&] {
        return !server.handle_http_request(request).starts_with("HTTP/1.1 202");
    });
    INFO(log.str());
    REQUIRE(server.handle_http_request(request).starts_with("HTTP/1.1 200"));
    std::ifstream file(project / "exported", std::ios::binary);
    std::string line;
    std::getline(file, line);
    CHECK_THAT(line, ContainsSubstring(expected));
}

TEST_CASE("live_view: remove network models from the actual board copy", "[live_view][scene]") {
    TestVariable remote("HR_SCENE_REMOTE", fs::path("//remote/share").native());
    for (const auto* path : {R"(\\remote\share\x.step)", "//remote/share/x.step", R"(\/remote\share\x.step)",
                            R"(/\remote\share\x.step)", R"(\\?\UNC\remote\share\x.step)", "file://remote/share/x.step",
                            "/?" "?/UNC/remote/share/x.step", " //remote/share/x.step", "FILE:////remote/share/x.step",
                            "https://remote/x.step", "smb://remote/share/x.step",
                            "${HR_SCENE_REMOTE}/x.step", "$(HR_SCENE_REMOTE)/x.step", "%HR_SCENE_REMOTE%/x.step",
                            ":HR_SCENE_REMOTE:x.step", " \t//remote/share/x.step", "${KIPRJMOD}///remote/a.step"}) {
        CAPTURE(path);
        const auto scene = detail::prepare_scene(one_model(path), "project");
        CHECK(scene.board.find("(model ") == std::string::npos);
        CHECK(scene.board.find("remote") == std::string::npos);
        CHECK(scene.without_model.contains("U2"));
        std::ostringstream log;
        CHECK_THAT(detail::filter_scene(triangle_glb(), scene, 0, log), ContainsSubstring(R"("missing":["U2"])"));
        CHECK_THAT(log.str(), ContainsSubstring("U2"));
    }
    TestVariable library("KICAD10_3DMODEL_DIR", fs::path("//remote/share").native());
    CHECK(detail::prepare_scene(one_model("${KISYS3DMOD}/x.wrl"), "project").without_model.contains("U2"));
    const auto shared = detail::prepare_scene(one_model("${KIPRJMOD}/models/x.step"), "//trusted/share/project");
    CHECK_THAT(shared.board, ContainsSubstring("${KR_SCENE_PROJECT}/models/x.step"));
    CHECK(shared.board.find("//trusted") == std::string::npos);
    CHECK(detail::prepare_scene(one_model("../outside.step"), "//trusted/share/project").without_model.contains("U2"));
}

TEST_CASE("live_view: only the caller can supply a project share to the exporter", "[live_view][scene]") {
    // The fixture records arguments. It does not open a model or the share.
    TempDir tmp;
#ifdef _WIN32
    const auto program = tmp.path / "kicad-cli.exe";
#else
    const auto program = tmp.path / "kicad-cli";
#endif
    fs::copy_file(KR_SCENE_CLI, program);
    std::ofstream(tmp.path / "mesh", std::ios::binary) << triangle_glb();
    TestVariable directories("PATH", tmp.path.native());
    LiveViewServer server;
    server.prepare_scene();
    std::ostringstream log;
    const auto request = scene_request(server);
    detail::hold_viewer(server, one_model("models/x.step"), "//trusted/share/a project", log, [&] {
        return !server.handle_http_request(request).starts_with("HTTP/1.1 202");
    });
    INFO(log.str());
    REQUIRE(server.handle_http_request(request).starts_with("HTTP/1.1 200"));
    std::string value;
    REQUIRE(std::getline(std::ifstream(tmp.path / "project-var"), value));
    CHECK(value == "KR_SCENE_PROJECT=//trusted/share/a project");
    REQUIRE(std::getline(std::ifstream(tmp.path / "exported"), value));
    CHECK_THAT(value, ContainsSubstring("${KR_SCENE_PROJECT}/models/x.step"));
    CHECK(value.find("//trusted") == std::string::npos);
}

TEST_CASE("live_view: keep embedded models and translate a legacy library alias", "[live_view][scene]") {
    TempDir tmp;
    TestVariable local("HR_SCENE_LOCAL", tmp.path.native());
    const auto custom = detail::prepare_scene(one_model(":HR_SCENE_LOCAL:lib/x.step"), "project");
    CHECK_THAT(custom.board, ContainsSubstring((tmp.path / "lib/x.step").generic_string()));
    auto board = one_model("kicad-embed://x.step");
    CHECK(detail::prepare_scene(board, "project").board == board);
    const auto alias = detail::prepare_scene(one_model(":KICAD6_3DMODEL_DIR:lib/x.wrl"), "project");
    CHECK_THAT(alias.board, ContainsSubstring("${KICAD10_3DMODEL_DIR}/lib/x.step"));
}

TEST_CASE("live_view: count hidden references without sending paths to the page", "[live_view][scene]") {
    std::string board = "(kicad_pcb";
    for (const char* ref : {"J1/2", "A\\B", "R:1", "R\"1"})
        board += " (footprint \"P\" (property \"Reference\" " + quote_kicad_string(ref) + "))";
    const auto scene = detail::prepare_scene(board + ")", "project");
    std::ostringstream log;
    const auto glb = detail::filter_scene(triangle_glb(), scene, 0, log);
    CHECK_THAT(glb, ContainsSubstring("Hidden reference 4"));
    CHECK_THAT(log.str(), ContainsSubstring("Hidden reference 4"));
    CHECK(glb.find("J1/2") == std::string::npos);
    CHECK(log.str().find("J1/2") == std::string::npos);
    // The exporter can supply the model for a reference that we must hide.
    const auto fitted = detail::prepare_scene(R"((kicad_pcb
        (module "A" (fp_text reference "J/") (model "part.step"))
        (footprint "B" (property "Reference" "U4") (property "DNP" "yes"))))", "project");
    auto mesh = triangle_glb();
    mesh.replace(mesh.find("U1"), 2, "J/");
    const auto filtered = detail::filter_scene(mesh, fitted, 0, log);
    CHECK_THAT(filtered, ContainsSubstring(R"("name":"Hidden reference 1")"));
    CHECK_THAT(filtered, ContainsSubstring(R"("missing":[])"));
}

TEST_CASE("live_view: reject an oversized board before parsing or starting a viewer", "[live_view][scene]") {
    TempDir tmp;
    const auto input = tmp.file("large.kicad_pcb", "(kicad_pcb)");
    fs::resize_file(input, 128u * 1024 * 1024 + 1);
    std::ostringstream log;
    CHECK(detail::view_board(input, 0, log) == kExitError);
    CHECK_THAT(log.str(), ContainsSubstring("size limit"));
}

TEST_CASE("live_view: do not forward exception text or local paths to the page", "[live_view][scene]") {
    TempDir tmp;
#ifdef _WIN32
    TestVariable temp("TEMP", (tmp.path / "private-directory").native());
    TestVariable temp2("TMP", (tmp.path / "private-directory").native());
#else
    TestVariable temp("TMPDIR", (tmp.path / "private-directory").native());
#endif
    LiveViewServer server;
    server.prepare_scene();
    const auto request = scene_request(server);
    std::ostringstream log;
    detail::hold_viewer(server, "(kicad_pcb)", tmp.path, log, [&] {
        return !server.handle_http_request(request).starts_with("HTTP/1.1 202");
    }, tmp.at("no-cli"));
    const auto response = server.handle_http_request(request);
    CHECK(response.starts_with("HTTP/1.1 422"));
    CHECK_THAT(response, ContainsSubstring("Cannot load the KiCad scene."));
    CHECK(response.find("private-directory") == std::string::npos);
}

TEST_CASE("live_view: renew the scene deadline only while data moves", "[live_view][scene]") {
    std::atomic<int> elapsed_ms{0};
    LiveViewServer server([&] {
        return std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(elapsed_ms.load());
    });
    REQUIRE(server.start(read_dsn(crossing_board_dsn())));
    constexpr int mib = 1024 * 1024;
    constexpr int bytes = 24 * mib;
    server.publish_scene(std::string(bytes, 'S'));
    const auto request = scene_request(server);
    for (bool stalled : {false, true}) {
        CAPTURE(stalled);
        const auto s = connect_loopback(server.port());
        const int buffer = 64 * 1024;
        REQUIRE(setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof(buffer)) == 0);
        REQUIRE(::send(s, request.data(), static_cast<int>(request.size()), 0) > 0);
        auto sync = [&] {
            REQUIRE(loopback_http(server.port(), "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                        .starts_with("HTTP/1.1 200"));
        };
        // Wait until the response has started without reading any data.
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(s, &readable);
        timeval limit{5, 0};
#ifdef _WIN32
        REQUIRE(::select(0, &readable, nullptr, nullptr, &limit) == 1);
#else
        REQUIRE(::select(s + 1, &readable, nullptr, nullptr, &limit) == 1);
#endif
        sync();
        if (stalled) {
            elapsed_ms += 2500;
            sync();
        }
        std::string result;
        char block[16384];
        int next = mib;
        while (true) {
            const auto n = ::recv(s, block, sizeof(block), 0);
            if (n <= 0) break;
            result.append(block, static_cast<std::size_t>(n));
            if (!stalled && static_cast<int>(result.size()) >= next) {
                elapsed_ms += 160;
                next += mib;
            }
        }
        close_client_sock(s);
        const auto header = result.find("\r\n\r\n");
        REQUIRE(header != std::string::npos);
        if (stalled) CHECK(result.size() < bytes);
        else {
            CHECK(result.size() == header + 4 + bytes);
            CHECK(result.find_first_not_of('S', header + 4) == std::string::npos);
        }
    }
}

#ifdef _WIN32
TEST_CASE("live_view: remove the scene folder after Windows releases a file", "[live_view][scene]") {
    TempDir tmp;
    const auto file = CreateFileW((tmp.path / "board.glb").c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                  nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    std::jthread release([file] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CloseHandle(file);
    });
    std::ostringstream log;
    detail::remove_scene_folder(tmp.path, log);
    release.join();
    CHECK_FALSE(fs::exists(tmp.path));
    CHECK(log.str().empty());
}

TEST_CASE("live_view: report a scene folder that Windows cannot remove", "[live_view][scene]") {
    TempDir tmp;
    const auto file = CreateFileW((tmp.path / "board.kicad_pcb").c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                  nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    std::ostringstream log;
    detail::remove_scene_folder(tmp.path, log);
    CloseHandle(file);
    CHECK(fs::is_directory(tmp.path));
    CHECK_THAT(log.str(), ContainsSubstring("Cannot remove the temporary scene folder"));
    CHECK_THAT(log.str(), ContainsSubstring(tmp.path.filename().string()));
}
#endif

TEST_CASE("live_view: read model paths after a hash as KiCad does", "[live_view][scene]") {
    const std::string start = R"((kicad_pcb (footprint "A" (property "Reference" "U1") )";
    for (const auto* records : {
             "(descr # ) (model \"//remote/share/x.step\") (descr\n\"x\")",
             "(descr a#b) (tags #c) (model \"//remote/share/x.step\") (descr\n\"x\")",
             "(tags # )\r(model \"//remote/share/x.step\") (descr\n\"x\")",
             " (tags # ) (model \"//remote/share/x.step\") (descr\n\"x\")"}) {
        CAPTURE(records);
        const auto scene = detail::prepare_scene(start + records + "))", "project");
        CHECK(scene.board.find("remote") == std::string::npos);
        CHECK(scene.without_model.contains("U1"));
    }
    const auto scene = detail::prepare_scene(start + "\n# (model \"ignored.step\")\n"
        "(descr \"A # tag\") (model \"part#1.step\")))", "project");
    CHECK_THAT(scene.board, ContainsSubstring(R"((descr "A # tag"))"));
    CHECK_THAT(scene.board, ContainsSubstring("project/part#1.step"));
    CHECK(scene.board.find("ignored.step") == std::string::npos);
    CHECK(scene.without_model.empty());
}

TEST_CASE("live_view: skip indented KiCad comments before and after model records", "[live_view][scene]") {
    const std::string start = R"((kicad_pcb (footprint "A" (property "Reference" "U1") )";
    for (const std::string indent : {"\t", "  ", "\r"}) {
        CAPTURE(indent);
        const auto scene = detail::prepare_scene(start + "\n" + indent + "# x \"\n(model //remote/share/x.step)\n" +
                                                 indent + "# \"\n))", "project");
        CHECK(scene.board.find("remote") == std::string::npos);
        CHECK(scene.board.find('#') == std::string::npos);
        CHECK(scene.without_model.contains("U1"));
    }
    const auto expected = start + "(model \"project/local.step\")))";
    const auto local = start + "(model local.step)))";
    for (const auto& board : {" \t# first (\n" + local, local + "\n  # last (",
                              start + "\n\t# old value (see note\n(model local.step)))"}) {
        CAPTURE(board);
        CHECK(detail::prepare_scene(board, "project").board == expected);
    }
}

TEST_CASE("live_view: reject ambiguous tokens in the KiCad export only", "[live_view][scene]") {
    const std::string start = "(kicad_pcb (version 20240706) (footprint \"A\" ";
    for (const std::string prefix : {"\f", "\v", "x|", "x", "\x01"}) {
        const auto text = start + "(descr " + prefix + "\") (model //remote/share/x.step) (tags " + prefix + "\")))";
        CAPTURE(text);
        CHECK_THROWS_AS(detail::prepare_scene(text, "project"), ParseError);
    }
    for (const std::string end : {"\n", "\r", "\\\n", "\\\r"}) {
        const auto text = start + "(descr \"x" + end + "y\")))";
        CAPTURE(text);
        CHECK_NOTHROW(parse_kicad_sexpr(text));
        CHECK_THROWS_AS(detail::prepare_scene(text, "project"), ParseError);
    }
    const std::string file = "(kicad_pcb (embedded_files (file (data |YWJj\n  ZA==|))))";
    CHECK_THAT(detail::prepare_scene(file, "project").board, ContainsSubstring("|YWJj\nZA==|"));
    CHECK_THROWS_AS(detail::prepare_scene("(kicad_pcb (data |abc|def|))", "project"), ParseError);
    CHECK_THROWS_AS(detail::prepare_scene("(kicad_pcb (data |abc (model //remote/x) def|))", "project"), ParseError);
    // A model outside a footprint must also pass the last check.
    CHECK_THROWS_WITH(detail::prepare_scene("(kicad_pcb (other (model //remote/share/x)))", "project"),
                      ContainsSubstring("model path"));
}

namespace {

// Independent scanner for the KiCad 10 board syntax used below. Keep delimiters
// and token types so a model inside a string cannot count as a model record.
std::vector<std::string> scene_tokens(std::string_view text) {
    std::vector<std::string> tokens;
    bool first = true;
    while (!text.empty()) {
        const char c = text.front();
        text.remove_prefix(1);
        if (c == '\n') first = true;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0') continue;
        if (first && c == '#') {
            while (!text.empty() && text.front() != '\n') text.remove_prefix(1);
            continue;
        }
        first = false;
        if (c == '(' || c == ')' || c == '|') {
            tokens.emplace_back(1, c);
        } else if (c == '"') {
            std::string value = "string ";
            while (!text.empty() && text.front() != '"') {
                char ch = text.front();
                text.remove_prefix(1);
                if (ch == '\\') {
                    REQUIRE_FALSE(text.empty());
                    const auto index = std::string_view("\"\\nrt").find(text.front());
                    REQUIRE(index != std::string_view::npos);
                    ch = "\"\\\n\r\t"[index];
                    text.remove_prefix(1);
                } else {
                    REQUIRE(ch != '\r');
                    REQUIRE(ch != '\n');
                }
                value += ch;
            }
            REQUIRE_FALSE(text.empty());
            text.remove_prefix(1);
            tokens.push_back(value);
        } else {
            std::string atom(1, c);
            while (!text.empty() && std::string_view(" \t\r\n()|").find(text.front()) == std::string_view::npos) {
                atom += text.front();
                text.remove_prefix(1);
            }
            tokens.push_back("atom " + atom);
        }
    }
    return tokens;
}

}  // namespace

TEST_CASE("live_view: an independent reader finds the same filtered KiCad records", "[live_view][scene]") {
    std::mt19937 random(378);
    const std::vector<std::string> spaces{" ", "\t", " \r", "\n", "\n # \"(\n", "\r\n\t# ) \\\r\n", "\n\r# \"\n"};
    const std::vector<std::string> punctuation{"#", "a#b", "x\\y", "x|\"", "\f\"", "\v\"", "\x03", "a\"b"};
    int valid = 0;
    for (int i = 0; i < 512; ++i) {
        const auto& token = punctuation[random() % punctuation.size()];
        const auto remote = random() % 2 ? "\"//remote/share/x.step\"" : "//remote/share/x.step";
        const auto local = random() % 2 ? "\"x.step\"" : "x.step";
        std::string board;
        for (const auto* field : {"(kicad_pcb", "(footprint", "\"A\"", "(descr", token.c_str(), ")",
                                  "(model", remote, ")", R"((tags "a\"b\\c\n\r\t|#"))", "(model", local, "))",
                                  "(data |YWJj", "ZA==|))"}) {
            // Keep a bare hash on the same line as the keyword.
            board += std::string_view(field) == "#" ? " " : spaces[random() % spaces.size()];
            board += field;
        }
        CAPTURE(i, board);
        if (token.find_first_of("\"\x03") != std::string::npos) {
            REQUIRE_THROWS_AS(detail::prepare_scene(board, "project"), ParseError);
            continue;
        }
        const std::vector<std::string> expected{
            "(", "atom kicad_pcb", "(", "atom footprint", "string A", "(", "atom descr", "string " + token,
            ")", "(", "atom tags", "string a\"b\\c\n\r\t|#", ")", "(", "atom model", "string project/x.step",
            ")", ")", "(", "atom data", "|", "atom YWJj", "atom ZA==", "|", ")", ")"};
        const auto scene = detail::prepare_scene(board, "project");
        REQUIRE(scene_tokens(scene.board) == expected);
        REQUIRE(scene.board.find("remote") == std::string::npos);
        ++valid;
    }
    CHECK(valid > 100);
}

TEST_CASE("live_view: board details, native MPN/DNP BOM metadata, and 3D-to-2D handoff UI", "[live_view]") {
    const std::string pcb_text = R"((kicad_pcb
        (version 20260206) (generator "pcbnew")
        (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
        (net 0 "") (net 1 "GND") (net 2 "+3V3")
        (gr_rect (start 0 0) (end 45 25) (layer "Edge.Cuts"))
        (footprint "Package_SO:SOIC-8" (layer "F.Cu") (at 12 10 0)
            (property "Reference" "U1")
            (property "Value" "LM358")
            (property "MPN" "LM358DR")
            (pad "1" smd rect (at -2 0) (size 1 0.6) (layers "F.Cu") (net 1 "GND")))
        (footprint "Resistor_SMD:R_0603" (layer "F.Cu") (at 22 10 0)
            (attr dnp)
            (property "Reference" "R1")
            (property "Value" "10k")
            (property "Manufacturer_Part_Number" "RC0603FR-0710KL")
            (pad "1" smd rect (at -0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "+3V3")))
        (footprint "Connector_PinHeader:PinHeader_1x02" (layer "B.Cu") (at 34 12 0)
            (property "Reference" "J1")
            (property "Value" "Conn_01x02")
            (property "Part Number" "HDR-2P")
            (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND")))
    ))";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    REQUIRE(pcb.footprints.size() == 3);
    CHECK(pcb.footprints[0].mpn == "LM358DR");
    CHECK_FALSE(pcb.footprints[0].dnp);
    CHECK(pcb.footprints[1].mpn == "RC0603FR-0710KL");
    CHECK(pcb.footprints[1].dnp);
    CHECK(pcb.footprints[2].mpn == "HDR-2P");
    REQUIRE(pcb.stackup.board_thickness_um.has_value());
    CHECK(*pcb.stackup.board_thickness_um == 1600.0);

    Board board = build_verifier_board_from_kicad_pcb(pcb, extract_placement_board(pcb), nullptr);
    LiveViewServer server;
    REQUIRE(server.start(board, 0));

    // Fallback details before native metadata is attached.
    const std::string fallback_state = server.state_json();
    CHECK_THAT(fallback_state, ContainsSubstring("\"width_mm\":45.000"));
    CHECK_THAT(fallback_state, ContainsSubstring("\"height_mm\":25.000"));
    CHECK_THAT(fallback_state, ContainsSubstring("\"copper_layers\":2"));
    CHECK_THAT(fallback_state, ContainsSubstring("\"thickness_mm\":null"));
    CHECK_THAT(fallback_state, ContainsSubstring("\"footprint_count\":3"));

    // Attach exact native Board Details and BOM parts.
    LiveBoardDetails details;
    details.has_thickness = true;
    details.thickness_mm = 1.6;
    details.footprint_count = static_cast<int>(pcb.footprints.size());
    for (const auto& fp : pcb.footprints) {
        LivePartInfo p;
        p.ref = fp.reference;
        p.value = fp.value;
        p.footprint = fp.library_id;
        p.mpn = fp.mpn;
        p.layer = fp.layer;
        p.dnp = fp.dnp;
        p.x = fp.position_um.x;
        p.y = -fp.position_um.y;
        p.x0 = p.x - 500.0;
        p.y0 = p.y - 500.0;
        p.x1 = p.x + 500.0;
        p.y1 = p.y + 500.0;
        details.parts.push_back(std::move(p));
    }
    server.set_board_details(std::move(details));
    const std::string st = server.state_json();
    CHECK_THAT(st, ContainsSubstring("\"thickness_mm\":1.600"));
    CHECK_THAT(st, ContainsSubstring("\"footprint_count\":3"));
    CHECK_THAT(st, ContainsSubstring("\"mpn\":\"LM358DR\""));
    CHECK_THAT(st, ContainsSubstring("\"mpn\":\"RC0603FR-0710KL\""));
    CHECK_THAT(st, ContainsSubstring("\"dnp\":true"));
    CHECK_THAT(st, ContainsSubstring("\"footprint\":\"Package_SO:SOIC-8\""));

    // Verify UI HTML contains Board Details, grouped BOM, cross-probing hooks, 3D-to-2D handoff,
    // zero external URLs, and exactly one </script> tag.
    const std::string page = LiveViewServer::index_html(server.stop_token(), true);
    CHECK_THAT(page, ContainsSubstring("id=\"board-details\""));
    CHECK_THAT(page, ContainsSubstring("id=\"tab-bom\""));
    CHECK_THAT(page, ContainsSubstring("id=\"pane-bom\""));
    CHECK_THAT(page, ContainsSubstring("id=\"scene-bom-btn\""));
    CHECK_THAT(page, ContainsSubstring("id=\"scene-to-2d\""));
    CHECK_THAT(page, ContainsSubstring("id=\"scene-inspector\""));
    for (const char* marker : {
        "id=\"board\" tabindex=\"0\"", "id=\"board3d\" tabindex=\"0\"",
        "<canvas tabindex=\"0\" aria-label=\"3D board", "<output aria-live=\"polite\">",
        "note.id='scene-warning'", "note.setAttribute('aria-live','polite')",
        "note.role='alert'", "rbtn.onclick", "btn.className='si-row-btn'",
        "prefers-color-scheme: light", "prefers-color-scheme: dark", "prefers-contrast: more",
        "forced-colors: active", "prefers-reduced-motion: reduce", ":focus-visible",
        "if (reducedMotion.matches) step(anim.start)", "if (reducedMotion.matches) tick(fp.start)",
        "if (reducedMotion.matches) tick(h.start)", "scene.preset('3-point')",
        "r3d.navigate(dx, dy, shift, zoom)", ".si-grp{font-size:12px"}) {
        CHECK_THAT(page, ContainsSubstring(marker));
    }
    for (const char* id : {"stage", "net-info", "bom-sel-info", "scene-ref", "scene-proj-badge"}) {
        CHECK_THAT(page, ContainsSubstring(std::string("id=\"") + id + "\" aria-live=\"polite\""));
    }
    CHECK(page.find("tr.onclick") == std::string::npos);
    CHECK(page.find("font-size:10") == std::string::npos);
    CHECK(page.find("font-size:11") == std::string::npos);
    CHECK_THAT(page, ContainsSubstring("transitionTo2D"));
    CHECK_THAT(page, ContainsSubstring("focusPart"));
    CHECK_THAT(page, ContainsSubstring("selectedPart"));
    CHECK(page.find("http://") == std::string::npos);
    CHECK(page.find("https://") == std::string::npos);
    const std::string close_tag = "</script>";
    const std::size_t first = page.find(close_tag);
    REQUIRE(first != std::string::npos);
    CHECK(page.find(close_tag, first + close_tag.size()) == std::string::npos);
    server.stop();
}

namespace {

std::string stop_post_request(const LiveViewServer& server) {
    return "POST /api/stop HTTP/1.1\r\nHost: 127.0.0.1\r\nX-HyperRoute-Token: " + server.stop_token() +
           "\r\nContent-Length: 2\r\n\r\n{}";
}

bool read_pid_file(const fs::path& file, unsigned long& out) {
    std::error_code ec;
    if (!fs::exists(file, ec) || fs::file_size(file, ec) == 0 || ec) return false;
    std::ifstream in(file);
    unsigned long value = 0;
    if (!(in >> value) || value == 0) return false;
    out = value;
    return true;
}

bool read_line_file(const fs::path& file, std::string& out) {
    std::error_code ec;
    if (!fs::exists(file, ec) || fs::file_size(file, ec) == 0 || ec) return false;
    std::ifstream in(file);
    std::string line;
    if (!std::getline(in, line) || line.empty()) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    out = std::move(line);
    return true;
}

bool process_is_alive(unsigned long pid) {
    if (pid == 0) return false;
#ifdef _WIN32
    HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!handle) return false;
    const bool alive = WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
    CloseHandle(handle);
    return alive;
#else
    return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

struct UnrelatedSibling {
    unsigned long pid = 0;
#ifdef _WIN32
    HANDLE process = nullptr;
#endif
    void start(const fs::path& exe, const fs::path& pid_file) {
        TestVariable mode_var("KR_SCENE_TEST_MODE", fs::path("sibling").native());
        TestVariable pid_var("KR_SCENE_TEST_SIBLING_PID_FILE", pid_file.native());
#ifdef _WIN32
        std::wstring line = L"\"" + exe.native() + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        REQUIRE(CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                               &si, &pi));
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        pid = static_cast<unsigned long>(pi.dwProcessId);
#else
        posix_spawnattr_t attr;
        REQUIRE(posix_spawnattr_init(&attr) == 0);
        REQUIRE(posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP) == 0);
        REQUIRE(posix_spawnattr_setpgroup(&attr, 0) == 0);
        std::string arg0 = exe.string();
        char* argv[] = {arg0.data(), nullptr};
        pid_t child{};
        const int rc = posix_spawn(&child, exe.c_str(), nullptr, &attr, argv, environ);
        posix_spawnattr_destroy(&attr);
        REQUIRE(rc == 0);
        pid = static_cast<unsigned long>(child);
#endif
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        unsigned long reported = 0;
        while (std::chrono::steady_clock::now() < deadline && !read_pid_file(pid_file, reported)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        REQUIRE(reported == pid);
        REQUIRE(alive());
    }
    bool alive() const {
        if (pid == 0) return false;
#ifdef _WIN32
        return process != nullptr && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
#else
        int status = 0;
        const pid_t w = waitpid(static_cast<pid_t>(pid), &status, WNOHANG);
        return w == 0;
#endif
    }
    ~UnrelatedSibling() {
        if (pid == 0) return;
#ifdef _WIN32
        if (process != nullptr) {
            TerminateProcess(process, 1);
            WaitForSingleObject(process, INFINITE);
            CloseHandle(process);
            process = nullptr;
        }
#else
        ::kill(-static_cast<pid_t>(pid), SIGKILL);
        while (waitpid(static_cast<pid_t>(pid), nullptr, 0) < 0 && errno == EINTR) {}
#endif
        pid = 0;
    }
};

}  // namespace

TEST_CASE("item1088: Stop kills wrapper and child export process while keeping unrelated sibling alive",
          "[live_view][scene][item1088]") {
    TempDir tmp;
#ifdef _WIN32
    const char* exe_name = "kicad-cli.exe";
#else
    const char* exe_name = "kicad-cli";
#endif
    const auto wrapper_dir = tmp.path / "wrapper-bin";
    const auto child_dir = tmp.path / "child-bin";
    const auto sibling_dir = tmp.path / "sibling-bin";
    fs::create_directories(wrapper_dir);
    fs::create_directories(child_dir);
    fs::create_directories(sibling_dir);
    const auto wrapper_exe = wrapper_dir / exe_name;
    const auto child_exe = child_dir / exe_name;
    const auto sibling_exe = sibling_dir / exe_name;
    fs::copy_file(KR_SCENE_CLI, wrapper_exe);
    fs::copy_file(KR_SCENE_CLI, child_exe);
    fs::copy_file(KR_SCENE_CLI, sibling_exe);
    std::ofstream(child_dir / "mesh", std::ios::binary) << triangle_glb();

    UnrelatedSibling sibling;
    sibling.start(sibling_exe, tmp.path / "sibling.pid");

    // 1. Native wrapper spawning a separate child export process (with identical executable name):
    //    Stop must terminate both wrapper and child, remove temp files, and leave sibling untouched.
    for (const bool ignore_term : {false, true}) {
#ifdef _WIN32
        if (ignore_term) continue;
#endif
        CAPTURE(ignore_term);
        const std::string tag = ignore_term ? "ignore" : "term";
        const auto wrapper_pid_file = tmp.path / ("wrapper-" + tag + ".pid");
        const auto child_pid_file = tmp.path / ("child-" + tag + ".pid");
        const auto scene_dir_file = tmp.path / ("scene-" + tag + ".dir");
        TestVariable mode_var("KR_SCENE_TEST_MODE", fs::path("wrapper_sleep").native());
        TestVariable child_var("KR_SCENE_TEST_CHILD_EXE", child_exe.native());
        TestVariable wpid_var("KR_SCENE_TEST_WRAPPER_PID_FILE", wrapper_pid_file.native());
        TestVariable cpid_var("KR_SCENE_TEST_PID_FILE", child_pid_file.native());
        TestVariable dir_var("KR_SCENE_TEST_DIR_FILE", scene_dir_file.native());
        TestVariable ign_var("KR_SCENE_TEST_IGNORE_TERM", fs::path(ignore_term ? "1" : "0").native());

        LiveViewServer server;
        server.prepare_scene();
        std::ostringstream log;
        unsigned long wrapper_pid = 0;
        unsigned long child_pid = 0;
        std::string scene_dir_text;
        bool stopped_via_http = false;
        const auto start_time = std::chrono::steady_clock::now();

        detail::hold_viewer(
            server, R"((kicad_pcb (footprint "A" (property "Reference" "U2"))))", tmp.path, log,
            [&] {
                if (!stopped_via_http && read_pid_file(wrapper_pid_file, wrapper_pid) &&
                    read_pid_file(child_pid_file, child_pid) && read_line_file(scene_dir_file, scene_dir_text)) {
                    REQUIRE(process_is_alive(wrapper_pid));
                    REQUIRE(process_is_alive(child_pid));
                    REQUIRE(fs::exists(fs::path(std::u8string(scene_dir_text.begin(), scene_dir_text.end()))));
                    REQUIRE(sibling.alive());
                    const auto stop_resp = server.handle_http_request(stop_post_request(server));
                    REQUIRE(stop_resp.starts_with("HTTP/1.1 200"));
                    stopped_via_http = true;
                }
                return std::chrono::steady_clock::now() - start_time > std::chrono::seconds(10);
            },
            wrapper_exe.string());

        REQUIRE(stopped_via_http);
        REQUIRE(wrapper_pid != 0);
        REQUIRE(child_pid != 0);
        CHECK_FALSE(process_is_alive(wrapper_pid));
        CHECK_FALSE(process_is_alive(child_pid));
        CHECK_FALSE(fs::exists(fs::path(std::u8string(scene_dir_text.begin(), scene_dir_text.end()))));
        CHECK(sibling.alive());
        CHECK_THAT(log.str(), ContainsSubstring("export stopped"));
        CHECK(server.handle_http_request(scene_request(server)).starts_with("HTTP/1.1 422"));
    }

    // 2. Direct launch (no wrapper) killed cleanly on Stop; sibling untouched.
    {
        const auto direct_pid_file = tmp.path / "direct.pid";
        const auto scene_dir_file = tmp.path / "direct-scene.dir";
        TestVariable mode_var("KR_SCENE_TEST_MODE", fs::path("sleep").native());
        TestVariable pid_var("KR_SCENE_TEST_PID_FILE", direct_pid_file.native());
        TestVariable dir_var("KR_SCENE_TEST_DIR_FILE", scene_dir_file.native());

        LiveViewServer server;
        server.prepare_scene();
        std::ostringstream log;
        unsigned long direct_pid = 0;
        std::string scene_dir_text;
        bool stopped_via_http = false;
        const auto start_time = std::chrono::steady_clock::now();

        detail::hold_viewer(
            server, R"((kicad_pcb (footprint "A" (property "Reference" "U2"))))", tmp.path, log,
            [&] {
                if (!stopped_via_http && read_pid_file(direct_pid_file, direct_pid) &&
                    read_line_file(scene_dir_file, scene_dir_text)) {
                    REQUIRE(process_is_alive(direct_pid));
                    REQUIRE(fs::exists(fs::path(std::u8string(scene_dir_text.begin(), scene_dir_text.end()))));
                    const auto stop_resp = server.handle_http_request(stop_post_request(server));
                    REQUIRE(stop_resp.starts_with("HTTP/1.1 200"));
                    stopped_via_http = true;
                }
                return std::chrono::steady_clock::now() - start_time > std::chrono::seconds(10);
            },
            child_exe.string());

        REQUIRE(stopped_via_http);
        REQUIRE(direct_pid != 0);
        CHECK_FALSE(process_is_alive(direct_pid));
        CHECK_FALSE(fs::exists(fs::path(std::u8string(scene_dir_text.begin(), scene_dir_text.end()))));
        CHECK(sibling.alive());
        CHECK_THAT(log.str(), ContainsSubstring("export stopped"));
        CHECK(server.handle_http_request(scene_request(server)).starts_with("HTTP/1.1 422"));
    }

    // 3. Normal completion under a wrapper returns the expected GLB scene and removes temp files.
    {
        const auto scene_dir_file = tmp.path / "complete-scene.dir";
        TestVariable mode_var("KR_SCENE_TEST_MODE", fs::path("wrapper_complete").native());
        TestVariable child_var("KR_SCENE_TEST_CHILD_EXE", child_exe.native());
        TestVariable dir_var("KR_SCENE_TEST_DIR_FILE", scene_dir_file.native());

        LiveViewServer server;
        server.prepare_scene();
        std::ostringstream log;
        const auto request = scene_request(server);
        detail::hold_viewer(
            server, R"((kicad_pcb (footprint "A" (property "Reference" "U2"))))", tmp.path, log,
            [&] { return !server.handle_http_request(request).starts_with("HTTP/1.1 202"); },
            wrapper_exe.string());

        const auto response = server.handle_http_request(request);
        CHECK(response.starts_with("HTTP/1.1 200"));
        CHECK_THAT(response, ContainsSubstring("model/gltf-binary"));
        CHECK_THAT(response, ContainsSubstring("glTF"));
        std::string scene_dir_text;
        REQUIRE(read_line_file(scene_dir_file, scene_dir_text));
        CHECK_FALSE(fs::exists(fs::path(std::u8string(scene_dir_text.begin(), scene_dir_text.end()))));
        CHECK(sibling.alive());
    }
}

#ifndef _WIN32
TEST_CASE("item1088: POSIX shell wrapper spawning child without exec terminates cleanly on Stop and completion",
          "[live_view][scene][item1088]") {
    TempDir tmp;
    const auto bin_dir = tmp.path / "bin";
    const auto child_dir = tmp.path / "child-bin";
    const auto sibling_dir = tmp.path / "sibling-bin";
    fs::create_directories(bin_dir);
    fs::create_directories(child_dir);
    fs::create_directories(sibling_dir);
    const auto child_exe = child_dir / "kicad-cli";
    const auto sibling_exe = sibling_dir / "kicad-cli";
    fs::copy_file(KR_SCENE_CLI, child_exe);
    fs::copy_file(KR_SCENE_CLI, sibling_exe);
    std::ofstream(child_dir / "mesh", std::ios::binary) << triangle_glb();

    UnrelatedSibling sibling;
    sibling.start(sibling_exe, tmp.path / "sibling.pid");

    // A. Real #!/bin/sh wrapper on PATH that spawns child `kicad-cli` in the background
    //    and waits for it (no `exec`), with child ignoring SIGTERM so SIGKILL group fallback runs.
    {
        const auto wrapper_pid_file = tmp.path / "sh-wrapper.pid";
        const auto child_pid_file = tmp.path / "sh-child.pid";
        const auto scene_dir_file = tmp.path / "sh-scene.dir";
        const auto wrapper = bin_dir / "kicad-cli";
        {
            std::ofstream out(wrapper, std::ios::binary);
            out << "#!/bin/sh\n"
                   "out=''\n"
                   "for a in \"$@\"; do\n"
                   "  if [ \"$prev\" = '-o' ]; then out=\"$a\"; break; fi\n"
                   "  prev=\"$a\"\n"
                   "done\n"
                   "printf '%s\\n' \"$$\" > '" << wrapper_pid_file.string() << "'\n"
                   "dirname \"$out\" > '" << scene_dir_file.string() << "'\n"
                   "KR_SCENE_TEST_MODE=sleep_ignore_term KR_SCENE_TEST_PID_FILE='"
                << child_pid_file.string() << "' '" << child_exe.string() << "' \"$@\" &\n"
                   "child=$!\n"
                   "wait \"$child\"\n"
                   "exit $?\n";
        }
        fs::permissions(wrapper, fs::perms::owner_exec, fs::perm_options::add);
        TestVariable path_var("PATH", bin_dir.native() + ":" + std::string(std::getenv("PATH") ? std::getenv("PATH") : ""));

        LiveViewServer server;
        server.prepare_scene();
        std::ostringstream log;
        unsigned long wrapper_pid = 0;
        unsigned long child_pid = 0;
        std::string scene_dir_text;
        bool stopped = false;
        const auto start_time = std::chrono::steady_clock::now();

        detail::hold_viewer(server, R"((kicad_pcb (footprint "A" (property "Reference" "U2"))))", tmp.path, log, [&] {
            if (!stopped && read_pid_file(wrapper_pid_file, wrapper_pid) && read_pid_file(child_pid_file, child_pid) &&
                read_line_file(scene_dir_file, scene_dir_text)) {
                REQUIRE(process_is_alive(wrapper_pid));
                REQUIRE(process_is_alive(child_pid));
                REQUIRE(fs::exists(fs::path(scene_dir_text)));
                REQUIRE(sibling.alive());
                REQUIRE(server.handle_http_request(stop_post_request(server)).starts_with("HTTP/1.1 200"));
                stopped = true;
            }
            return std::chrono::steady_clock::now() - start_time > std::chrono::seconds(10);
        });

        REQUIRE(stopped);
        CHECK_FALSE(process_is_alive(wrapper_pid));
        CHECK_FALSE(process_is_alive(child_pid));
        CHECK_FALSE(fs::exists(fs::path(scene_dir_text)));
        CHECK(sibling.alive());
        CHECK_THAT(log.str(), ContainsSubstring("export stopped"));
    }

    // B. Real #!/bin/sh wrapper that completes normally AND leaves a stray background child:
    //    the scene must still load (HTTP 200), the stray child must be terminated, temp dir removed,
    //    and the unrelated sibling must survive untouched.
    {
        const auto stray_pid_file = tmp.path / "stray-child.pid";
        const auto scene_dir_file = tmp.path / "complete-sh-scene.dir";
        const auto wrapper = bin_dir / "kicad-cli-complete";
        {
            std::ofstream out(wrapper, std::ios::binary);
            out << "#!/bin/sh\n"
                   "out=''\n"
                   "for a in \"$@\"; do\n"
                   "  if [ \"$prev\" = '-o' ]; then out=\"$a\"; break; fi\n"
                   "  prev=\"$a\"\n"
                   "done\n"
                   "dirname \"$out\" > '" << scene_dir_file.string() << "'\n"
                   "KR_SCENE_TEST_MODE=sleep KR_SCENE_TEST_PID_FILE='" << stray_pid_file.string() << "' '"
                << child_exe.string() << "' \"$@\" &\n"
                   "while [ ! -s '" << stray_pid_file.string() << "' ]; do sleep 0.02; done\n"
                   "KR_SCENE_TEST_MODE=complete '" << child_exe.string() << "' \"$@\"\n"
                   "exit $?\n";
        }
        fs::permissions(wrapper, fs::perms::owner_exec, fs::perm_options::add);

        LiveViewServer server;
        server.prepare_scene();
        std::ostringstream log;
        const auto request = scene_request(server);
        detail::hold_viewer(
            server, R"((kicad_pcb (footprint "A" (property "Reference" "U2"))))", tmp.path, log,
            [&] { return !server.handle_http_request(request).starts_with("HTTP/1.1 202"); },
            wrapper.string());

        const auto response = server.handle_http_request(request);
        CHECK(response.starts_with("HTTP/1.1 200"));
        CHECK_THAT(response, ContainsSubstring("glTF"));
        unsigned long stray_pid = 0;
        REQUIRE(read_pid_file(stray_pid_file, stray_pid));
        CHECK_FALSE(process_is_alive(stray_pid));
        std::string scene_dir_text;
        REQUIRE(read_line_file(scene_dir_file, scene_dir_text));
        CHECK_FALSE(fs::exists(fs::path(scene_dir_text)));
        CHECK(sibling.alive());
    }
}
#endif
