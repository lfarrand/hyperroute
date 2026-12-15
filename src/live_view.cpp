// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Embedded local live browser routing viewer (plan item 85, Step P5).
// Clean-room C++20 / HTML5 / JS implementation with zero external dependencies.

#include "kr/live_view.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <sstream>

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
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace kr {

namespace {

constexpr std::size_t kMaxRequestBytes = 16384;
constexpr std::size_t kMaxLogLines = 200;
constexpr int kPollTimeoutMs = 20;
constexpr int kClientTimeoutMs = 2000;

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr NativeSocket kBadSocket = INVALID_SOCKET;

struct WinsockGuard {
    bool ok = false;
    WinsockGuard() {
        WSADATA wsa{};
        ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    }
    ~WinsockGuard() {
        if (ok) WSACleanup();
    }
};

bool ensure_sockets() {
    static WinsockGuard guard;
    return guard.ok;
}

NativeSocket to_native(std::intptr_t fd) {
    return fd < 0 ? kBadSocket : static_cast<NativeSocket>(fd);
}

std::intptr_t from_native(NativeSocket s) {
    return s == kBadSocket ? static_cast<std::intptr_t>(-1) : static_cast<std::intptr_t>(s);
}

void close_socket(NativeSocket s) {
    if (s != kBadSocket) closesocket(s);
}

std::string socket_error_text(const std::string& op) {
    return op + " failed (WSA error " + std::to_string(WSAGetLastError()) + ")";
}

void set_client_timeouts(NativeSocket s) {
    const DWORD ms = static_cast<DWORD>(kClientTimeoutMs);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
}

bool send_all(NativeSocket s, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const int chunk = static_cast<int>(std::min<std::size_t>(data.size() - sent, 65536));
        const int n = ::send(s, data.data() + sent, chunk, 0);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

#else

using NativeSocket = int;
constexpr NativeSocket kBadSocket = -1;

bool ensure_sockets() { return true; }

NativeSocket to_native(std::intptr_t fd) { return static_cast<NativeSocket>(fd); }

std::intptr_t from_native(NativeSocket s) { return static_cast<std::intptr_t>(s); }

void close_socket(NativeSocket s) {
    if (s != kBadSocket) ::close(s);
}

std::string socket_error_text(const std::string& op) {
    return op + " failed: " + std::strerror(errno);
}

void set_client_timeouts(NativeSocket s) {
    timeval tv{};
    tv.tv_sec = kClientTimeoutMs / 1000;
    tv.tv_usec = (kClientTimeoutMs % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

bool send_all(NativeSocket s, const std::string& data) {
    std::size_t sent = 0;
#ifdef MSG_NOSIGNAL
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;
#endif
    while (sent < data.size()) {
        const std::size_t chunk = std::min<std::size_t>(data.size() - sent, 65536);
        const ssize_t n = ::send(s, data.data() + sent, chunk, kFlags);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

#endif

void write_json_str(std::ostringstream& o, const std::string& s) {
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o << '\\' << static_cast<char>(c);
        } else if (c == '\n') {
            o << "\\n";
        } else if (c == '\r') {
            o << "\\r";
        } else if (c == '\t') {
            o << "\\t";
        } else if (c < 0x20) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
}

void write_num(std::ostringstream& o, double v) {
    if (!std::isfinite(v)) {
        o << "0";
        return;
    }
    const double rounded = std::round(v * 10.0) / 10.0;
    if (std::abs(rounded - std::round(rounded)) < 1e-6) {
        o << static_cast<long long>(std::llround(rounded));
    } else {
        o << std::fixed << std::setprecision(1) << rounded;
    }
}

std::string http_response(int status, const char* reason, const char* content_type, const std::string& body,
                          const char* extra_headers = nullptr) {
    std::ostringstream o;
    o << "HTTP/1.1 " << status << ' ' << reason << "\r\n"
      << "Content-Type: " << content_type << "\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Cache-Control: no-store\r\n"
      << "Connection: close\r\n";
    if (extra_headers && extra_headers[0] != '\0') o << extra_headers;
    o << "\r\n" << body;
    return o.str();
}

}  // namespace

LiveViewServer::LiveViewServer() = default;

LiveViewServer::~LiveViewServer() { stop(); }

bool LiveViewServer::start(const Board& board, int port, std::string* error_out) {
    if (running_.load(std::memory_order_acquire)) {
        if (error_out) *error_out = "live viewer server is already running";
        return false;
    }
    if (port < 0 || port > 65535) {
        if (error_out) *error_out = "port must be between 0 and 65535";
        return false;
    }
    if (!ensure_sockets()) {
        if (error_out) *error_out = "socket subsystem initialization failed";
        return false;
    }

    NativeSocket fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == kBadSocket) {
        if (error_out) *error_out = socket_error_text("socket");
        return false;
    }

#ifdef _WIN32
    BOOL excl = TRUE;
    setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&excl), sizeof(excl));
#else
    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    // Strictly loopback 127.0.0.1 ONLY — never 0.0.0.0.
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));

    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        if (error_out) *error_out = socket_error_text("bind(127.0.0.1:" + std::to_string(port) + ")");
        close_socket(fd);
        return false;
    }

    if (::listen(fd, 16) != 0) {
        if (error_out) *error_out = socket_error_text("listen");
        close_socket(fd);
        return false;
    }

    sockaddr_in bound{};
#ifdef _WIN32
    int bound_len = static_cast<int>(sizeof(bound));
#else
    socklen_t bound_len = static_cast<socklen_t>(sizeof(bound));
#endif
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_len) != 0) {
        if (error_out) *error_out = socket_error_text("getsockname");
        close_socket(fd);
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        static_json_ = build_static_json(board);
        history_.clear();
        logs_.clear();
        LiveSnapshot initial;
        initial.phase = "setup";
        dynamic_json_ = build_dynamic_json(initial, history_);
    }

    bound_port_ = static_cast<int>(ntohs(bound.sin_port));
    listen_fd_ = from_native(fd);
    stop_requested_.store(false, std::memory_order_release);
    stop_thread_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    worker_ = std::thread([this]() { serve_loop(); });
    return true;
}

void LiveViewServer::stop() {
    stop_thread_.store(true, std::memory_order_release);
    if (worker_.joinable()) worker_.join();
    if (listen_fd_ >= 0) {
        close_socket(to_native(listen_fd_));
        listen_fd_ = -1;
    }
    running_.store(false, std::memory_order_release);
}

bool LiveViewServer::running() const { return running_.load(std::memory_order_acquire); }

int LiveViewServer::port() const { return bound_port_; }

std::string LiveViewServer::url() const {
    return "http://127.0.0.1:" + std::to_string(bound_port_) + "/";
}

void LiveViewServer::request_stop() {
    const bool already = stop_requested_.exchange(true, std::memory_order_acq_rel);
    if (!already) append_log("live viewer: stop requested by user");
}

void LiveViewServer::publish(const LiveSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(mu_);
    LivePassMetric m;
    m.phase = snapshot.phase;
    m.pass = snapshot.pass;
    m.connections_routed = snapshot.connections_routed;
    m.connections_total = snapshot.connections_total;
    m.unrouted = std::max(0, snapshot.connections_total - snapshot.connections_routed);
    m.nets_in_conflict = snapshot.nets_in_conflict;
    m.vias = snapshot.vias;
    m.expansions = snapshot.expansions;
    m.seconds = snapshot.seconds;
    history_.push_back(std::move(m));
    dynamic_json_ = build_dynamic_json(snapshot, history_);
}

void LiveViewServer::append_log(const std::string& line) {
    if (line.empty()) return;
    std::lock_guard<std::mutex> lock(mu_);
    if (logs_.size() >= kMaxLogLines) logs_.erase(logs_.begin());
    logs_.push_back(line);
}

std::string LiveViewServer::state_json() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::ostringstream o;
    o << '{';
    if (!static_json_.empty()) {
        o << static_json_ << ',';
    } else {
        o << "\"board\":{\"name\":\"\",\"bbox\":[0,0,0,0],\"outline\":[]},\"layers\":[],\"nets\":[],\"pads\":[],";
    }
    if (!dynamic_json_.empty()) {
        o << dynamic_json_ << ',';
    } else {
        o << "\"phase\":\"idle\",\"pass\":0,\"connections_routed\":0,\"connections_total\":0,\"unrouted\":0,"
             "\"nets_in_conflict\":0,\"vias_count\":0,\"expansions\":0,\"seconds\":0,\"done\":false,"
             "\"segments\":[],\"vias\":[],\"airlines\":[],\"history\":[],";
    }
    o << "\"stopped\":" << (stop_requested_.load(std::memory_order_acquire) ? "true" : "false") << ",\"logs\":[";
    for (std::size_t i = 0; i < logs_.size(); ++i) {
        if (i) o << ',';
        write_json_str(o, logs_[i]);
    }
    o << "]}";
    return o.str();
}

std::string LiveViewServer::build_static_json(const Board& board) {
    std::ostringstream o;
    Box bbox = board.outline_bbox();
    if (bbox.empty()) {
        for (const auto& pad : board.pads) bbox.add(pad.pos);
    }
    if (bbox.empty()) {
        bbox = {0.0, 0.0, 10000.0, 10000.0};
    }

    o << "\"board\":{\"name\":";
    write_json_str(o, board.name);
    o << ",\"bbox\":[";
    write_num(o, bbox.x0);
    o << ',';
    write_num(o, bbox.y0);
    o << ',';
    write_num(o, bbox.x1);
    o << ',';
    write_num(o, bbox.y1);
    o << "],\"outline\":[";
    for (std::size_t bi = 0; bi < board.boundaries.size(); ++bi) {
        if (bi) o << ',';
        o << '[';
        const auto& poly = board.boundaries[bi];
        for (std::size_t pi = 0; pi < poly.size(); ++pi) {
            if (pi) o << ',';
            o << '[';
            write_num(o, poly[pi].x);
            o << ',';
            write_num(o, poly[pi].y);
            o << ']';
        }
        o << ']';
    }
    o << "]},\"layers\":[";
    for (std::size_t li = 0; li < board.layers.size(); ++li) {
        if (li) o << ',';
        o << "{\"index\":" << li << ",\"name\":";
        write_json_str(o, board.layers[li].name);
        o << ",\"power\":" << (board.layers[li].power ? "true" : "false") << '}';
    }
    o << "],\"nets\":[";
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        if (ni) o << ',';
        write_json_str(o, board.nets[ni].name);
    }
    o << "],\"pads\":[";
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        if (pi) o << ',';
        const Pad& pad = board.pads[pi];
        double r = 300.0;
        Box pb;
        for (const auto& cs : pad.copper) pb.add(cs.shape.bbox());
        if (!pb.empty()) {
            r = std::max(100.0, 0.25 * ((pb.x1 - pb.x0) + (pb.y1 - pb.y0)));
        }
        o << "{\"ref\":";
        write_json_str(o, pad.ref);
        o << ",\"pin\":";
        write_json_str(o, pad.pin);
        o << ",\"net\":" << pad.net << ",\"x\":";
        write_num(o, pad.pos.x);
        o << ",\"y\":";
        write_num(o, pad.pos.y);
        o << ",\"r\":";
        write_num(o, r);
        o << ",\"layers\":[";
        bool first_layer = true;
        for (int li = 0; li < static_cast<int>(board.layers.size()); ++li) {
            if (pad.on_layer(li)) {
                if (!first_layer) o << ',';
                o << li;
                first_layer = false;
            }
        }
        o << "]}";
    }
    o << ']';
    return o.str();
}

std::string LiveViewServer::build_dynamic_json(const LiveSnapshot& snap, const std::vector<LivePassMetric>& history) {
    std::ostringstream o;
    const int unrouted = std::max(0, snap.connections_total - snap.connections_routed);
    o << "\"phase\":";
    write_json_str(o, snap.phase);
    o << ",\"pass\":" << snap.pass
      << ",\"connections_routed\":" << snap.connections_routed
      << ",\"connections_total\":" << snap.connections_total
      << ",\"unrouted\":" << unrouted
      << ",\"nets_in_conflict\":" << snap.nets_in_conflict
      << ",\"vias_count\":" << snap.vias
      << ",\"expansions\":" << snap.expansions
      << ",\"seconds\":" << std::fixed << std::setprecision(3) << (std::isfinite(snap.seconds) ? snap.seconds : 0.0)
      << ",\"done\":" << (snap.done ? "true" : "false")
      << ",\"segments\":[";
    for (std::size_t i = 0; i < snap.segments.size(); ++i) {
        if (i) o << ',';
        const auto& s = snap.segments[i];
        o << '[' << s.net << ',' << s.layer << ',';
        write_num(o, s.width_um);
        o << ',';
        write_num(o, s.x0);
        o << ',';
        write_num(o, s.y0);
        o << ',';
        write_num(o, s.x1);
        o << ',';
        write_num(o, s.y1);
        o << ']';
    }
    o << "],\"vias\":[";
    for (std::size_t i = 0; i < snap.vias_list.size(); ++i) {
        if (i) o << ',';
        const auto& v = snap.vias_list[i];
        o << '[' << v.net << ',';
        write_num(o, v.x);
        o << ',';
        write_num(o, v.y);
        o << ',';
        write_num(o, v.diameter_um);
        o << ']';
    }
    o << "],\"airlines\":[";
    for (std::size_t i = 0; i < snap.airlines.size(); ++i) {
        if (i) o << ',';
        const auto& a = snap.airlines[i];
        o << '[' << a.net << ',';
        write_num(o, a.x0);
        o << ',';
        write_num(o, a.y0);
        o << ',';
        write_num(o, a.x1);
        o << ',';
        write_num(o, a.y1);
        o << ']';
    }
    o << "],\"history\":[";
    for (std::size_t i = 0; i < history.size(); ++i) {
        if (i) o << ',';
        const auto& h = history[i];
        o << "{\"phase\":";
        write_json_str(o, h.phase);
        o << ",\"pass\":" << h.pass
          << ",\"routed\":" << h.connections_routed
          << ",\"total\":" << h.connections_total
          << ",\"unrouted\":" << h.unrouted
          << ",\"conflicts\":" << h.nets_in_conflict
          << ",\"vias\":" << h.vias
          << ",\"expansions\":" << h.expansions
          << ",\"seconds\":" << std::fixed << std::setprecision(3) << (std::isfinite(h.seconds) ? h.seconds : 0.0)
          << '}';
    }
    o << ']';
    return o.str();
}

std::string LiveViewServer::handle_http_request(const std::string& raw_request) {
    const std::size_t line_end = raw_request.find("\r\n");
    const std::string req_line = line_end == std::string::npos ? raw_request : raw_request.substr(0, line_end);
    const std::size_t sp1 = req_line.find(' ');
    const std::size_t sp2 = sp1 == std::string::npos ? std::string::npos : req_line.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos || sp1 == 0 || sp2 <= sp1 + 1) {
        return http_response(400, "Bad Request", "application/json; charset=utf-8", "{\"error\":\"bad request\"}");
    }
    const std::string method = req_line.substr(0, sp1);
    std::string target = req_line.substr(sp1 + 1, sp2 - sp1 - 1);
    const std::size_t qpos = target.find('?');
    if (qpos != std::string::npos) target.resize(qpos);

    if (target == "/" || target == "/index.html") {
        if (method != "GET") {
            return http_response(405, "Method Not Allowed", "application/json; charset=utf-8",
                                 "{\"error\":\"method not allowed\"}", "Allow: GET\r\n");
        }
        return http_response(200, "OK", "text/html; charset=utf-8", index_html());
    }
    if (target == "/api/state") {
        if (method != "GET") {
            return http_response(405, "Method Not Allowed", "application/json; charset=utf-8",
                                 "{\"error\":\"method not allowed\"}", "Allow: GET\r\n");
        }
        return http_response(200, "OK", "application/json; charset=utf-8", state_json());
    }
    if (target == "/api/stop") {
        if (method != "POST") {
            return http_response(405, "Method Not Allowed", "application/json; charset=utf-8",
                                 "{\"error\":\"method not allowed\"}", "Allow: POST\r\n");
        }
        request_stop();
        return http_response(200, "OK", "application/json; charset=utf-8", "{\"stopped\":true}");
    }
    return http_response(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"not found\"}");
}

void LiveViewServer::handle_client(std::intptr_t client_fd) {
    NativeSocket s = to_native(client_fd);
    set_client_timeouts(s);
    std::string req;
    req.reserve(1024);
    std::array<char, 2048> buf{};
    while (req.size() < kMaxRequestBytes) {
        const int want = static_cast<int>(std::min<std::size_t>(buf.size(), kMaxRequestBytes - req.size()));
        const auto n = ::recv(s, buf.data(), want, 0);
        if (n <= 0) break;
        req.append(buf.data(), static_cast<std::size_t>(n));
        if (req.find("\r\n\r\n") != std::string::npos) break;
    }
    if (!req.empty()) {
        const std::string resp = handle_http_request(req);
        (void)send_all(s, resp);
    }
    close_socket(s);
}

void LiveViewServer::serve_loop() {
    const NativeSocket lfd = to_native(listen_fd_);
    while (!stop_thread_.load(std::memory_order_acquire)) {
#ifdef _WIN32
        WSAPOLLFD pfd{};
        pfd.fd = lfd;
        pfd.events = POLLRDNORM;
        const int rc = WSAPoll(&pfd, 1, kPollTimeoutMs);
        if (rc <= 0 || !(pfd.revents & POLLRDNORM)) continue;
#else
        pollfd pfd{};
        pfd.fd = lfd;
        pfd.events = POLLIN;
        const int rc = ::poll(&pfd, 1, kPollTimeoutMs);
        if (rc <= 0 || !(pfd.revents & POLLIN)) continue;
#endif
        sockaddr_in peer{};
#ifdef _WIN32
        int peer_len = static_cast<int>(sizeof(peer));
#else
        socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
#endif
        NativeSocket cfd = ::accept(lfd, reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (cfd == kBadSocket) continue;
        handle_client(from_native(cfd));
    }
}

std::string LiveViewServer::index_html() {
    // Split into chunks well under MSVC's 16,380-byte single string literal limit (C2026).
    std::string html;
    html.reserve(14000);
    html += R"HR_HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>HyperRoute Live Viewer</title>
<style>
:root{--bg:#111419;--panel:#181d25;--border:#293140;--text:#e6ecf5;--muted:#8d99ae;--accent:#4a9eff;--danger:#e05555;--ok:#3ec97a;}
*{box-sizing:border-box;margin:0;padding:0;}
body{background:var(--bg);color:var(--text);font:13px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif;height:100vh;display:flex;flex-direction:column;overflow:hidden;}
header{display:flex;align-items:center;gap:12px;padding:8px 14px;background:var(--panel);border-bottom:1px solid var(--border);flex-wrap:wrap;}
.brand{font-weight:700;font-size:15px;letter-spacing:.3px;}
.badge{padding:2px 8px;border-radius:10px;font-size:12px;font-weight:600;background:#243145;color:var(--accent);}
.badge.done{background:#183728;color:var(--ok);}
.badge.stopped{background:#3e2024;color:var(--danger);}
.metrics{display:flex;gap:14px;color:var(--muted);font-variant-numeric:tabular-nums;}
.metrics b{color:var(--text);font-weight:600;}
.spacer{flex:1;}
button{background:#252d3b;color:var(--text);border:1px solid var(--border);border-radius:5px;padding:5px 11px;font:inherit;cursor:pointer;}
button:hover:not(:disabled){background:#303a4c;}
button.stop{background:#662127;border-color:#94323a;color:#ffd6d9;font-weight:600;}
button.stop:hover:not(:disabled){background:#842a32;}
button:disabled{opacity:.45;cursor:default;}
main{flex:1;display:flex;min-height:0;}
#viewport{flex:1;position:relative;background:#0c0f14;overflow:hidden;}
#board{width:100%;height:100%;display:block;cursor:grab;}
#board.dragging{cursor:grabbing;}
#coords{position:absolute;left:10px;bottom:8px;background:rgba(17,20,25,.82);padding:3px 8px;border-radius:4px;font:11px ui-monospace,Consolas,monospace;color:var(--muted);pointer-events:none;}
aside{width:310px;background:var(--panel);border-left:1px solid var(--border);display:flex;flex-direction:column;overflow:hidden;}
section{padding:10px 12px;border-bottom:1px solid var(--border);}
section h3{font-size:11px;text-transform:uppercase;letter-spacing:.6px;color:var(--muted);margin-bottom:7px;}
.layer-list{display:flex;flex-wrap:wrap;gap:6px 10px;}
.layer-item{display:flex;align-items:center;gap:5px;font-size:12px;cursor:pointer;user-select:none;}
.swatch{width:10px;height:10px;border-radius:2px;display:inline-block;}
.search-row{display:flex;gap:6px;}
.search-row input{flex:1;background:#10141b;color:var(--text);border:1px solid var(--border);border-radius:4px;padding:4px 8px;font:inherit;}
#net-info{margin-top:5px;font-size:11px;color:var(--muted);min-height:15px;}
#chart{width:100%;height:110px;display:block;background:#10141b;border:1px solid var(--border);border-radius:4px;}
.chart-legend{display:flex;gap:12px;font-size:11px;color:var(--muted);margin-top:4px;}
.log-section{flex:1;display:flex;flex-direction:column;min-height:0;border-bottom:none;}
#logs{flex:1;overflow:auto;background:#10141b;border:1px solid var(--border);border-radius:4px;padding:6px 8px;font:11px/1.45 ui-monospace,Consolas,monospace;color:#b8c4d9;white-space:pre-wrap;word-break:break-word;}
</style>
</head>
<body>
<header>
  <span class="brand">HyperRoute</span>
  <span id="stage" class="badge">connecting</span>
  <div class="metrics">
    <span>Routed: <b id="m-routed">0/0</b></span>
    <span>Conflicts: <b id="m-conf">0</b></span>
    <span>Vias: <b id="m-vias">0</b></span>
    <span>Exp: <b id="m-exp">0</b></span>
    <span>Time: <b id="m-sec">0.0s</b></span>
  </div>
  <div class="spacer"></div>
  <button id="btn-fit" type="button">Fit View</button>
  <button id="btn-stop" class="stop" type="button">Stop (keep best result)</button>
</header>
<main>
  <div id="viewport">
    <canvas id="board"></canvas>
    <div id="coords">x: 0.00 mm, y: 0.00 mm</div>
  </div>
  <aside>
    <section>
      <h3>Layers &amp; Overlays</h3>
      <div id="layers" class="layer-list"></div>
    </section>
    <section>
      <h3>Net Highlight</h3>
      <div class="search-row">
        <input id="net-search" type="text" placeholder="Filter net name...">
        <button id="btn-clear-net" type="button">Clear</button>
      </div>
      <div id="net-info"></div>
    </section>
    <section>
      <h3>Pass Progress</h3>
      <canvas id="chart" width="286" height="110"></canvas>
      <div class="chart-legend">
        <span><span class="swatch" style="background:#f5b841"></span> Unrouted</span>
        <span><span class="swatch" style="background:#e05555"></span> Conflicts</span>
      </div>
    </section>
    <section class="log-section">
      <h3>Live Log</h3>
      <div id="logs"></div>
    </section>
  </aside>
</main>
)HR_HTML";

    html += R"HR_HTML(<script>
(() => {
  const PALETTE = ['#e05555','#4a9eff','#3ec97a','#e5b842','#b47aea','#48c9d8','#f08a4b','#d966a3'];
  const boardCanvas = document.getElementById('board');
  const ctx = boardCanvas.getContext('2d');
  const chartCanvas = document.getElementById('chart');
  const cctx = chartCanvas.getContext('2d');
  const stageEl = document.getElementById('stage');
  const layersEl = document.getElementById('layers');
  const netInput = document.getElementById('net-search');
  const netInfo = document.getElementById('net-info');
  const logsEl = document.getElementById('logs');
  const coordsEl = document.getElementById('coords');
  const stopBtn = document.getElementById('btn-stop');

  let state = null;
  let layerVis = {};
  let showPads = true, showVias = true, showAirlines = true;
  let layersBuilt = false;
  let fitted = false;
  let cam = { cx: 0, cy: 0, scale: 0.05 };
  let dragging = false, dragX = 0, dragY = 0;
  let pollTimer = null;

  function layerColor(i) { return PALETTE[i % PALETTE.length]; }

  function resize() {
    const r = boardCanvas.parentElement.getBoundingClientRect();
    const dpr = window.devicePixelRatio || 1;
    boardCanvas.width = Math.max(1, Math.floor(r.width * dpr));
    boardCanvas.height = Math.max(1, Math.floor(r.height * dpr));
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    if (state && !fitted) fitView();
    renderBoard();
  }

  function fitView() {
    if (!state || !state.board) return;
    const b = state.board.bbox;
    const bw = Math.max(100, b[2] - b[0]);
    const bh = Math.max(100, b[3] - b[1]);
    const w = boardCanvas.clientWidth || 800;
    const h = boardCanvas.clientHeight || 600;
    cam.cx = 0.5 * (b[0] + b[2]);
    cam.cy = 0.5 * (b[1] + b[3]);
    cam.scale = 0.88 * Math.min(w / bw, h / bh);
    fitted = true;
    renderBoard();
  }

  function toScreen(x, y) {
    const w = boardCanvas.clientWidth || 800;
    const h = boardCanvas.clientHeight || 600;
    return [w * 0.5 + (x - cam.cx) * cam.scale, h * 0.5 - (y - cam.cy) * cam.scale];
  }

  function toWorld(sx, sy) {
    const w = boardCanvas.clientWidth || 800;
    const h = boardCanvas.clientHeight || 600;
    return [cam.cx + (sx - w * 0.5) / cam.scale, cam.cy - (sy - h * 0.5) / cam.scale];
  }

  function matchedNets() {
    const q = netInput.value.trim().toLowerCase();
    if (!q || !state) { netInfo.textContent = ''; return null; }
    const set = new Set();
    const names = [];
    for (let i = 0; i < state.nets.length; i++) {
      if (state.nets[i].toLowerCase().includes(q)) {
        set.add(i);
        if (names.length < 4) names.push(state.nets[i]);
      }
    }
    netInfo.textContent = set.size ? ('Matched ' + set.size + ': ' + names.join(', ') + (set.size > 4 ? '...' : '')) : 'No matching nets';
    return set;
  }

  function buildLayerControls() {
    if (!state || layersBuilt) return;
    layersBuilt = true;
    layersEl.innerHTML = '';
    for (const l of state.layers) {
      layerVis[l.index] = true;
      const lbl = document.createElement('label');
      lbl.className = 'layer-item';
      const cb = document.createElement('input');
      cb.type = 'checkbox';
      cb.checked = true;
      cb.onchange = () => { layerVis[l.index] = cb.checked; renderBoard(); };
      const sw = document.createElement('span');
      sw.className = 'swatch';
      sw.style.background = layerColor(l.index);
      lbl.append(cb, sw, document.createTextNode(l.name));
      layersEl.append(lbl);
    }
    const extras = [
      ['Pads', '#c7a455', v => { showPads = v; }],
      ['Vias', '#d9e2ec', v => { showVias = v; }],
      ['Airlines', '#f5d547', v => { showAirlines = v; }]
    ];
    for (const [name, col, setter] of extras) {
      const lbl = document.createElement('label');
      lbl.className = 'layer-item';
      const cb = document.createElement('input');
      cb.type = 'checkbox';
      cb.checked = true;
      cb.onchange = () => { setter(cb.checked); renderBoard(); };
      const sw = document.createElement('span');
      sw.className = 'swatch';
      sw.style.background = col;
      lbl.append(cb, sw, document.createTextNode(name));
      layersEl.append(lbl);
    }
  }
)HR_HTML";

    html += R"HR_HTML(
  function renderBoard() {
    const w = boardCanvas.clientWidth || 800;
    const h = boardCanvas.clientHeight || 600;
    ctx.clearRect(0, 0, w, h);
    ctx.fillStyle = '#0c0f14';
    ctx.fillRect(0, 0, w, h);
    if (!state) return;

    const hi = matchedNets();

    ctx.save();
    for (const poly of state.board.outline) {
      if (poly.length < 2) continue;
      ctx.beginPath();
      for (let i = 0; i < poly.length; i++) {
        const [sx, sy] = toScreen(poly[i][0], poly[i][1]);
        if (i === 0) ctx.moveTo(sx, sy); else ctx.lineTo(sx, sy);
      }
      ctx.closePath();
      ctx.fillStyle = '#131922';
      ctx.fill();
      ctx.strokeStyle = '#62728a';
      ctx.lineWidth = 1.5;
      ctx.stroke();
    }

    if (showPads) {
      for (const p of state.pads) {
        const vis = !p.layers.length || p.layers.some(li => layerVis[li] !== false);
        if (!vis) continue;
        const [sx, sy] = toScreen(p.x, p.y);
        const sr = Math.max(2, p.r * cam.scale);
        const match = !hi || hi.has(p.net);
        ctx.beginPath();
        ctx.arc(sx, sy, sr, 0, Math.PI * 2);
        ctx.fillStyle = match ? (hi ? '#ffd166' : '#b8974b') : 'rgba(120,115,95,0.22)';
        ctx.fill();
      }
    }

    ctx.lineCap = 'round';
    for (const s of state.segments) {
      const [net, layer, width, x0, y0, x1, y1] = s;
      if (layerVis[layer] === false) continue;
      const match = !hi || hi.has(net);
      const [sx0, sy0] = toScreen(x0, y0);
      const [sx1, sy1] = toScreen(x1, y1);
      ctx.beginPath();
      ctx.moveTo(sx0, sy0);
      ctx.lineTo(sx1, sy1);
      ctx.strokeStyle = match ? layerColor(layer) : 'rgba(130,145,170,0.16)';
      ctx.lineWidth = Math.max(match && hi ? 2.5 : 1.2, width * cam.scale);
      ctx.stroke();
    }

    if (showVias) {
      for (const v of state.vias) {
        const [net, x, y, dia] = v;
        const match = !hi || hi.has(net);
        const [sx, sy] = toScreen(x, y);
        const sr = Math.max(2.2, 0.5 * dia * cam.scale);
        ctx.beginPath();
        ctx.arc(sx, sy, sr, 0, Math.PI * 2);
        ctx.fillStyle = match ? '#e2eaf4' : 'rgba(180,190,205,0.2)';
        ctx.fill();
        ctx.beginPath();
        ctx.arc(sx, sy, Math.max(1, sr * 0.45), 0, Math.PI * 2);
        ctx.fillStyle = '#0c0f14';
        ctx.fill();
      }
    }

    if (showAirlines) {
      ctx.setLineDash([4, 4]);
      for (const a of state.airlines) {
        const [net, x0, y0, x1, y1] = a;
        const match = !hi || hi.has(net);
        const [sx0, sy0] = toScreen(x0, y0);
        const [sx1, sy1] = toScreen(x1, y1);
        ctx.beginPath();
        ctx.moveTo(sx0, sy0);
        ctx.lineTo(sx1, sy1);
        ctx.strokeStyle = match ? 'rgba(245,213,71,0.85)' : 'rgba(245,213,71,0.12)';
        ctx.lineWidth = match && hi ? 1.8 : 1.0;
        ctx.stroke();
      }
      ctx.setLineDash([]);
    }
    ctx.restore();
  }

  function renderChart() {
    const w = chartCanvas.width, h = chartCanvas.height;
    cctx.clearRect(0, 0, w, h);
    if (!state || !state.history || !state.history.length) return;
    const hist = state.history;
    let maxV = 1;
    for (const p of hist) maxV = Math.max(maxV, p.unrouted, p.conflicts);
    const padL = 28, padR = 8, padT = 8, padB = 18;
    const pw = w - padL - padR, ph = h - padT - padB;
    cctx.strokeStyle = '#252f3f';
    cctx.lineWidth = 1;
    cctx.beginPath();
    cctx.moveTo(padL, padT); cctx.lineTo(padL, h - padB); cctx.lineTo(w - padR, h - padB);
    cctx.stroke();
    cctx.fillStyle = '#8d99ae';
    cctx.font = '10px ui-monospace,monospace';
    cctx.fillText(String(maxV), 2, padT + 8);
    cctx.fillText('0', 14, h - padB);
    function drawLine(key, col) {
      cctx.beginPath();
      for (let i = 0; i < hist.length; i++) {
        const x = padL + (hist.length === 1 ? pw : (pw * i) / (hist.length - 1));
        const y = h - padB - (ph * hist[i][key]) / maxV;
        if (i === 0) cctx.moveTo(x, y); else cctx.lineTo(x, y);
      }
      cctx.strokeStyle = col;
      cctx.lineWidth = 1.8;
      cctx.stroke();
    }
    drawLine('unrouted', '#f5b841');
    drawLine('conflicts', '#e05555');
  }

  function updateUI() {
    if (!state) return;
    buildLayerControls();
    const label = state.phase + (state.pass > 0 ? (' pass ' + state.pass) : '') + (state.stopped ? ' (stopped)' : '');
    stageEl.textContent = label;
    stageEl.className = 'badge' + (state.done ? ' done' : '') + (state.stopped ? ' stopped' : '');
    document.getElementById('m-routed').textContent = state.connections_routed + '/' + state.connections_total;
    document.getElementById('m-conf').textContent = String(state.nets_in_conflict);
    document.getElementById('m-vias').textContent = String(state.vias_count);
    document.getElementById('m-exp').textContent = state.expansions.toLocaleString();
    document.getElementById('m-sec').textContent = state.seconds.toFixed(2) + 's';
    stopBtn.disabled = state.done || state.stopped;
    const atBottom = logsEl.scrollHeight - logsEl.scrollTop - logsEl.clientHeight < 24;
    logsEl.textContent = state.logs.join('\n');
    if (atBottom) logsEl.scrollTop = logsEl.scrollHeight;
    if (!fitted) fitView(); else renderBoard();
    renderChart();
  }

  async function poll() {
    try {
      const r = await fetch('/api/state', { cache: 'no-store' });
      if (!r.ok) return;
      state = await r.json();
      updateUI();
      if (state.done && pollTimer) { clearInterval(pollTimer); pollTimer = null; }
    } catch (_) {
      if (state) {
        stageEl.textContent = state.stopped ? 'stopped' : 'finished';
        stageEl.className = 'badge done';
        stopBtn.disabled = true;
      }
      if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
    }
  }

  stopBtn.onclick = async () => {
    stopBtn.disabled = true;
    try { await fetch('/api/stop', { method: 'POST' }); } catch (_) {}
    poll();
  };
  document.getElementById('btn-fit').onclick = fitView;
  document.getElementById('btn-clear-net').onclick = () => { netInput.value = ''; renderBoard(); };
  netInput.oninput = renderBoard;

  boardCanvas.addEventListener('wheel', e => {
    e.preventDefault();
    const r = boardCanvas.getBoundingClientRect();
    const sx = e.clientX - r.left, sy = e.clientY - r.top;
    const [wx, wy] = toWorld(sx, sy);
    const factor = e.deltaY < 0 ? 1.18 : 1 / 1.18;
    cam.scale = Math.max(1e-5, Math.min(20, cam.scale * factor));
    const [nx, ny] = toWorld(sx, sy);
    cam.cx += wx - nx;
    cam.cy += wy - ny;
    renderBoard();
  }, { passive: false });

  boardCanvas.addEventListener('mousedown', e => {
    dragging = true; dragX = e.clientX; dragY = e.clientY;
    boardCanvas.classList.add('dragging');
  });
  window.addEventListener('mouseup', () => {
    dragging = false;
    boardCanvas.classList.remove('dragging');
  });
  window.addEventListener('mousemove', e => {
    const r = boardCanvas.getBoundingClientRect();
    if (dragging) {
      cam.cx -= (e.clientX - dragX) / cam.scale;
      cam.cy += (e.clientY - dragY) / cam.scale;
      dragX = e.clientX; dragY = e.clientY;
      renderBoard();
    }
    const [wx, wy] = toWorld(e.clientX - r.left, e.clientY - r.top);
    coordsEl.textContent = 'x: ' + (wx / 1000).toFixed(2) + ' mm, y: ' + (wy / 1000).toFixed(2) + ' mm';
  });
  boardCanvas.addEventListener('dblclick', fitView);
  window.addEventListener('resize', resize);
  resize();
  poll();
  pollTimer = setInterval(poll, 250);
})();
</script>
</body>
</html>
)HR_HTML";
    return html;
}

}  // namespace kr
