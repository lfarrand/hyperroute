// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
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
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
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

// Minimal cross-platform loopback TCP client for testing LiveViewServer over real sockets.
std::string loopback_http(int port, const std::string& raw_request) {
    ClientSock s = connect_loopback(port);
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
    close_client_sock(s);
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
    CHECK_THAT(r_root, ContainsSubstring("<canvas id=\"board\">"));
    CHECK_THAT(r_root, ContainsSubstring("/api/state"));
    CHECK_THAT(r_root, ContainsSubstring("/api/stop"));
    CHECK_THAT(r_root, ContainsSubstring("Stop (keep best result)"));
    CHECK_THAT(r_root, ContainsSubstring("const STOP_TOKEN = \"" + token + "\""));
    CHECK_THAT(r_root, ContainsSubstring("X-HyperRoute-Token"));
    CHECK_THAT(r_root, ContainsSubstring("disconnected (unconfirmed final state)"));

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

TEST_CASE("live_view: enforces hard Slowloris request deadline, header cap, and responsive shutdown",
          "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());
    LiveViewServer server;
    server.set_client_timeout_ms(160);
    REQUIRE(server.start(board, 0));
    const int port = server.port();

    // 1. Slowloris client trickling 1 byte every 25 ms must be terminated by the absolute deadline.
    {
        ClientSock s = connect_loopback(port);
        const std::string partial = "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Slow: ";
        const auto t0 = std::chrono::steady_clock::now();
        for (char c : partial) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(s, &rfds);
            timeval tv{0, 25000};
#ifdef _WIN32
            const int ready = ::select(0, &rfds, nullptr, nullptr, &tv);
#else
            const int ready = ::select(s + 1, &rfds, nullptr, nullptr, &tv);
#endif
            if (ready > 0) break;  // Server already responded (408) or closed; read response now.
#ifdef _WIN32
            const int n = ::send(s, &c, 1, 0);
#else
            const ssize_t n = ::send(s, &c, 1, 0);
#endif
            if (n <= 0) break;
            if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(400)) break;
        }
        std::string resp;
        char buf[1024];
        for (;;) {
#ifdef _WIN32
            const int n = ::recv(s, buf, static_cast<int>(sizeof(buf)), 0);
#else
            const ssize_t n = ::recv(s, buf, sizeof(buf), 0);
#endif
            if (n <= 0) break;
            resp.append(buf, static_cast<std::size_t>(n));
        }
        const auto elapsed_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        close_client_sock(s);
        CHECK_THAT(resp, ContainsSubstring("HTTP/1.1 408 Request Timeout"));
        CHECK(elapsed_ms < 1000);
    }

    // Server remains healthy immediately after evicting the Slowloris client.
    CHECK_THAT(loopback_http(port, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
               ContainsSubstring("HTTP/1.1 200 OK"));

    // 2. Oversized header block (> 16 KiB without terminator) is rejected with 431.
    {
        const std::string huge = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Pad: " + std::string(17000, 'A');
        const std::string resp = loopback_http(port, huge);
        CHECK_THAT(resp, ContainsSubstring("HTTP/1.1 431"));
    }

    // 3. Shutdown interrupts an idle open client promptly without hanging.
    {
        server.set_client_timeout_ms(5000);
        ClientSock idle = connect_loopback(port);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const auto t0 = std::chrono::steady_clock::now();
        server.stop();
        const auto stop_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        close_client_sock(idle);
        CHECK(stop_ms < 500);
    }
}

TEST_CASE("live_view: wait_for_final_delivery delivers done snapshot to active browser without slowing headless runs",
          "[live_view]") {
    Board board = read_dsn(crossing_board_dsn());
    LiveViewServer server;
    REQUIRE(server.start(board, 0));
    const int port = server.port();

    // 1. Headless (no client polled): wait_for_final_delivery returns immediately even after done=true.
    LiveSnapshot done_snap;
    done_snap.phase = "done";
    done_snap.done = true;
    server.publish(done_snap);
    {
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(server.wait_for_final_delivery(500));
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(ms < 100);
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
    std::thread browser([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        final_resp = loopback_http(port2, "GET /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    });
    const auto t0 = std::chrono::steady_clock::now();
    const bool delivered = server.wait_for_final_delivery(600);
    // Destroy/stop the server immediately on wakeup (without waiting for browser.join() first).
    server.stop();
    const auto wait_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    browser.join();
    CHECK(delivered);
    CHECK(wait_ms < 500);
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

    // F. Partially routed 3-pad net (one pad boxed in by keepout) emits remaining airlines cleanly.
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

TEST_CASE("live_view: final airlines respect retained existing incremental copper and vias", "[live_view][incremental]") {
    // 3-pad incremental fixture matching tests/test_incremental.cpp:331:
    // T1-T2 are already joined by existing copper (via-bridged F.Cu -> B.Cu); T3 is under a keepout.
    // Final live snapshot must emit exactly ONE airline (for T3), not two.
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
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.live_view = &server;
    RouteResult res = route_board(b, opt);
    REQUIRE(res.nets[0].connections == 2);
    REQUIRE(res.nets[0].connections_existing == 1);
    REQUIRE(res.nets[0].connections_routed == 1);
    REQUIRE(verify_routes(b, res, opt).empty());

    const std::string st = server.state_json();
    CHECK_THAT(st, ContainsSubstring("\"done\":true"));
    CHECK_THAT(st, ContainsSubstring("\"unrouted\":1"));
    // Extract the "airlines":[...] slice and verify it contains exactly ONE airline (from T3 at 16000,5000 to T2 at 9000,5000).
    const std::size_t a_start = st.find("\"airlines\":[");
    REQUIRE(a_start != std::string::npos);
    const std::size_t a_end = st.find("],\"history\":", a_start);
    REQUIRE(a_end != std::string::npos);
    const std::string airlines = st.substr(a_start, a_end - a_start + 1);
    CHECK(airlines == "\"airlines\":[[0,16000,5000,9000,5000]]");
    server.stop();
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
