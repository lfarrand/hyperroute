// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Embedded local live browser routing viewer (plan item 85, Step P5).
// Clean-room C++20 / HTML5 / JS implementation with zero external dependencies.

#include "kr/live_view.hpp"
#include "kr/exploded_3d_layers.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/layout_copper.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <locale>
#include <map>
#include <random>
#include <sstream>
#include <utility>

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
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace kr {

namespace detail {
const char* live_view_3d_js();
const std::string& live_scene_js();
const char* scene_2d_js();
}  // namespace detail

namespace {

constexpr std::size_t kMaxRequestBytes = 16384;
constexpr std::size_t kMaxLogLines = 200;
constexpr std::size_t kMaxClients = 16;
constexpr int kPollTimeoutMs = 20;

std::int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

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

void configure_nonblocking(NativeSocket s) {
    SetHandleInformation(reinterpret_cast<HANDLE>(s), HANDLE_FLAG_INHERIT, 0);
    u_long nonblock = 1;
    ioctlsocket(s, FIONBIO, &nonblock);
}

using PollFd = WSAPOLLFD;
constexpr short kPollRead = POLLRDNORM;
constexpr short kPollWrite = POLLWRNORM;

int poll_many(std::vector<PollFd>& pfds, int timeout_ms) {
    if (pfds.empty()) return 0;
    return WSAPoll(pfds.data(), static_cast<ULONG>(pfds.size()), timeout_ms);
}

void shutdown_send(NativeSocket s) { ::shutdown(s, SD_SEND); }

bool last_error_would_block() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
}

int raw_send_chunk(NativeSocket s, const char* data, std::size_t len) {
    const int chunk = static_cast<int>(std::min<std::size_t>(len, 65536));
    return ::send(s, data, chunk, 0);
}

int raw_recv_chunk(NativeSocket s, char* buf, std::size_t len) {
    const int want = static_cast<int>(std::min<std::size_t>(len, 65536));
    return ::recv(s, buf, want, 0);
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

void configure_nonblocking(NativeSocket s) {
    // The browser and KiCad must not keep the listener or clients open.
    ::fcntl(s, F_SETFD, FD_CLOEXEC);
    const int flags = ::fcntl(s, F_GETFL, 0);
    if (flags >= 0) ::fcntl(s, F_SETFL, flags | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

using PollFd = pollfd;
constexpr short kPollRead = POLLIN;
constexpr short kPollWrite = POLLOUT;

int poll_many(std::vector<PollFd>& pfds, int timeout_ms) {
    if (pfds.empty()) return 0;
    const int rc = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), timeout_ms);
    if (rc < 0 && errno == EINTR) return 0;
    return rc;
}

void shutdown_send(NativeSocket s) { ::shutdown(s, SHUT_WR); }

bool last_error_would_block() {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

ssize_t raw_send_chunk(NativeSocket s, const char* data, std::size_t len) {
#ifdef MSG_NOSIGNAL
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;
#endif
    const std::size_t chunk = std::min<std::size_t>(len, 65536);
    return ::send(s, data, chunk, kFlags);
}

ssize_t raw_recv_chunk(NativeSocket s, char* buf, std::size_t len) {
    const std::size_t want = std::min<std::size_t>(len, 65536);
    return ::recv(s, buf, want, 0);
}

#endif

std::string ascii_lower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string trim_ows(const std::string& s) {
    std::size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) ++b;
    std::size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) --e;
    return s.substr(b, e - b);
}

bool constant_time_equal(const std::string& a, const std::string& b) {
    if (a.empty() || a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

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

bool write_shape_json(std::ostringstream& o, const Shape& c, int layer_tag, bool with_layer) {
    if (c.kind == Shape::Kind::Polygon) {
        if (c.pts.size() < 3) return false;
        o << '{';
        if (with_layer) o << "\"l\":" << layer_tag << ',';
        o << "\"k\":\"poly\",\"pts\":[";
        for (std::size_t pi = 0; pi < c.pts.size(); ++pi) {
            if (pi) o << ',';
            o << '[';
            write_num(o, c.pts[pi].x);
            o << ',';
            write_num(o, c.pts[pi].y);
            o << ']';
        }
        o << ']';
        if (!c.holes.empty()) {
            bool any_hole = false;
            for (const auto& h : c.holes) {
                if (h.kind != Shape::Kind::Polygon || h.pts.size() < 3) continue;
                if (!any_hole) {
                    o << ",\"holes\":[";
                    any_hole = true;
                } else {
                    o << ',';
                }
                o << '[';
                for (std::size_t hi = 0; hi < h.pts.size(); ++hi) {
                    if (hi) o << ',';
                    o << '[';
                    write_num(o, h.pts[hi].x);
                    o << ',';
                    write_num(o, h.pts[hi].y);
                    o << ']';
                }
                o << ']';
            }
            if (any_hole) o << ']';
        }
        o << '}';
        return true;
    }
    if (c.kind == Shape::Kind::Circle) {
        o << '{';
        if (with_layer) o << "\"l\":" << layer_tag << ',';
        o << "\"k\":\"circle\",\"x\":";
        write_num(o, c.a.x);
        o << ",\"y\":";
        write_num(o, c.a.y);
        o << ",\"r\":";
        write_num(o, c.r);
        o << '}';
        return true;
    }
    if (c.kind == Shape::Kind::Capsule) {
        o << '{';
        if (with_layer) o << "\"l\":" << layer_tag << ',';
        o << "\"k\":\"capsule\",\"x0\":";
        write_num(o, c.a.x);
        o << ",\"y0\":";
        write_num(o, c.a.y);
        o << ",\"x1\":";
        write_num(o, c.b.x);
        o << ",\"y1\":";
        write_num(o, c.b.y);
        o << ",\"r\":";
        write_num(o, c.r);
        o << '}';
        return true;
    }
    return false;
}

void write_planes(std::ostringstream& o, const std::vector<Plane>& planes) {
    o << '[';
    bool first = true;
    for (const auto& plane : planes) {
        if (plane.outline.size() < 3) continue;
        if (!first) o << ',';
        first = false;
        o << "{\"net\":" << plane.net << ",\"shape\":";
        write_shape_json(o, Shape::polygon(plane.outline, plane.windows), plane.layer, true);
        o << '}';
    }
    o << ']';
}

std::string http_response(int status, const char* reason, const char* content_type, const std::string& body,
                          const char* extra_headers = nullptr) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "HTTP/1.1 " << status << ' ' << reason << "\r\n"
      << "Content-Type: " << content_type << "\r\n";
    if (status != 204) o << "Content-Length: " << body.size() << "\r\n";
    o << "Cache-Control: no-store\r\n"
      << "X-Frame-Options: DENY\r\n"
      << "Content-Security-Policy: frame-ancestors 'none'\r\n"
      << "Connection: close\r\n";
    if (extra_headers && extra_headers[0] != '\0') o << extra_headers;
    o << "\r\n" << body;
    return std::move(o).str();
}

}  // namespace

// The consumer owns all file and HTTP work. Join only after routing stops.
// An abnormal exit leaves no End frame, even at a complete frame boundary.
LiveRecording::LiveRecording(std::ostream& out, LiveViewServer* viewer)
    : worker_([this, &out, viewer](std::stop_token stop) {
        try {
            std::int64_t last = 0;
            auto write = [&](const RouteEvent& event) {
                out << replay_frame(event);
                if (!out) throw std::runtime_error("cannot write live recording");
                if (viewer) viewer->append_event(event);
                last = event.seq;
                if (event.kind == RouteEventKind::OverflowResync) error_ = "missing frames (overflow)";
            };
            for (;;) {
                const bool stopping = stop.stop_requested();
                if (auto event = queue.poll()) write(*event);
                else if (stopping) break;
                else std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (complete_) {
                RouteEvent end;
                end.kind = RouteEventKind::End;
                end.seq = last + 1;
                write(end);
            }
            out.flush();
            if (!out) error_ = "cannot flush live recording";
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }) {}

std::string LiveRecording::finish() {
    complete_ = true;
    worker_.request_stop();
    worker_.join();
    return error_;
}

void LiveViewServer::append_event(const RouteEvent& event) {
    auto line = replay_frame(event, false);
    std::lock_guard lock(event_mu_);
    event_bytes_ += line.size();
    events_.emplace_back(event.seq, std::move(line));
    while (events_.size() > 4096 || event_bytes_ > 16 * 1024 * 1024) {
        event_bytes_ -= events_.front().second.size();
        events_.pop_front();
    }
}

std::string LiveViewServer::events_after(std::int64_t seq) const {
    std::lock_guard lock(event_mu_);
    std::string body;
    if (!events_.empty() && events_.front().first - 1 > seq) {
        RouteEvent resync;
        resync.kind = RouteEventKind::OverflowResync;
        resync.seq = events_.front().first - 1;
        body = replay_frame(resync, false);
    }
    for (const auto& [number, line] : events_) {
        if (number > seq) body += line;
        if (body.size() >= 512 * 1024) break;
    }
    return body;
}

LiveViewServer::LiveViewServer() : LiveViewServer(ClientClock{}) {}

LiveViewServer::LiveViewServer(ClientClock clock)
    : stop_token_(generate_token()), client_now_(clock ? std::move(clock) : std::chrono::steady_clock::now) {}

LiveViewServer::~LiveViewServer() { stop(); }

std::string LiveViewServer::generate_token() {
    std::random_device rd;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::hex << std::setfill('0');
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t w = rd();
        o << std::setw(8) << w;
    }
    return o.str();
}

bool LiveViewServer::start(const Board& board, int port, std::string* error_out, const KiCadPcb* native) {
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
    // Non-blocking listener so an aborted connection between poll() and accept() never stalls stop().
    configure_nonblocking(fd);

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
        scene_response_.reset();
        scene_pending_ = false;
        scene_error_.clear();
        const Box ob = board.outline_bbox();
        outline_width_mm_ = ob.empty() ? 0.0 : (ob.x1 - ob.x0) / 1000.0;
        outline_height_mm_ = ob.empty() ? 0.0 : (ob.y1 - ob.y0) / 1000.0;
        copper_layer_count_ = static_cast<int>(board.layers.size());
        static_json_ = build_static_json(board, native);
        board_revision_ = ++revision_;
        details_json_ = build_details_json(board, nullptr);
        history_.clear();
        logs_.clear();
        stop_token_ = generate_token();
        LiveSnapshot initial;
        initial.phase = "setup";
        dynamic_json_ = build_dynamic_json(initial, history_);
    }

    {
        std::lock_guard lock(event_mu_);
        events_.clear();
        event_bytes_ = 0;
    }
    bound_port_ = static_cast<int>(ntohs(bound.sin_port));
    listen_fd_ = from_native(fd);
    stop_requested_.store(false, std::memory_order_release);
    stop_thread_.store(false, std::memory_order_release);
    done_published_.store(false, std::memory_order_release);
    done_delivered_.store(false, std::memory_order_release);
    last_client_poll_ms_.store(0, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    worker_ = std::thread([this]() { serve_loop(); });
    return true;
}

void LiveViewServer::stop() {
    stop_thread_.store(true, std::memory_order_release);
    done_cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    if (listen_fd_ >= 0) {
        close_socket(to_native(listen_fd_));
        listen_fd_ = -1;
    }
    running_.store(false, std::memory_order_release);
}

bool LiveViewServer::wait_for_final_delivery(int max_wait_ms, int active_client_window_ms) {
    if (!running_.load(std::memory_order_acquire) || !done_published_.load(std::memory_order_acquire)) {
        return true;
    }
    if (done_delivered_.load(std::memory_order_acquire)) return true;
    const std::int64_t last_poll = last_client_poll_ms_.load(std::memory_order_acquire);
    if (last_poll == 0 || (steady_now_ms() - last_poll) > active_client_window_ms) {
        return true;  // Headless or no active browser polling: return in 0 ms.
    }
    if (max_wait_ms <= 0) return false;
    std::unique_lock<std::mutex> lock(mu_);
    return done_cv_.wait_for(lock, std::chrono::milliseconds(max_wait_ms), [this]() {
        return done_delivered_.load(std::memory_order_acquire) || stop_thread_.load(std::memory_order_acquire);
    });
}

void LiveViewServer::set_client_timeout_ms(int timeout_ms) {
    client_timeout_ms_.store(std::max(25, timeout_ms), std::memory_order_release);
}

bool LiveViewServer::running() const { return running_.load(std::memory_order_acquire); }

int LiveViewServer::port() const { return bound_port_; }

std::string LiveViewServer::url() const {
    return "http://127.0.0.1:" + std::to_string(bound_port_) + "/";
}

std::string LiveViewServer::stop_token() const {
    std::lock_guard<std::mutex> lock(mu_);
    return stop_token_;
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
    ++revision_;
    if (snapshot.done) {
        done_published_.store(true, std::memory_order_release);
    }
}

void LiveViewServer::set_board_details(LiveBoardDetails details) {
    std::lock_guard<std::mutex> lock(mu_);
    Board stub;
    stub.layers.resize(static_cast<std::size_t>(std::max(0, copper_layer_count_)));
    if (outline_width_mm_ > 0.0 || outline_height_mm_ > 0.0) {
        stub.boundaries.push_back({{0.0, 0.0},
                                   {outline_width_mm_ * 1000.0, 0.0},
                                   {outline_width_mm_ * 1000.0, outline_height_mm_ * 1000.0},
                                   {0.0, outline_height_mm_ * 1000.0}});
    }
    details_json_ = build_details_json(stub, &details);
    board_revision_ = ++revision_;
}

void LiveViewServer::prepare_scene() {
    std::lock_guard<std::mutex> lock(mu_);
    scene_pending_ = true;
    scene_error_.clear();
    scene_response_.reset();
}

void LiveViewServer::scene_error(std::string message) {
    std::lock_guard<std::mutex> lock(mu_);
    scene_pending_ = false;
    scene_error_ = std::move(message);
    scene_response_.reset();
}

void LiveViewServer::publish_scene(std::string glb) {
    std::lock_guard<std::mutex> lock(mu_);
    scene_pending_ = false;
    scene_error_.clear();
    // Share the complete response between tabs. Each scene can occupy 256 MiB.
    scene_response_ = std::make_shared<const std::string>(http_response(200, "OK", "model/gltf-binary", glb));
}

void LiveViewServer::append_log(const std::string& line) {
    if (line.empty()) return;
    std::lock_guard<std::mutex> lock(mu_);
    if (logs_.size() >= kMaxLogLines) logs_.erase(logs_.begin());
    logs_.push_back(line);
    ++revision_;
}

std::string LiveViewServer::state_json() const {
    return poll_state({}, nullptr);
}

std::string LiveViewServer::poll_state(const std::string& query, bool* served_done_state) const {
    std::lock_guard<std::mutex> lock(mu_);
    const std::string prefix = "board=" + std::to_string(board_revision_) + "&since=";
    if (query == prefix + std::to_string(revision_)) return {};
    if (served_done_state) *served_done_state = done_published_.load(std::memory_order_acquire);
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"revision\":" << revision_ << ",\"board_revision\":" << board_revision_ << ',';
    if (!query.starts_with(prefix)) {
        if (!static_json_.empty()) {
            o << static_json_ << ',';
        } else {
            o << "\"board\":{\"name\":\"\",\"bbox\":[0,0,0,0],\"outline\":[]},\"layers\":[],\"nets\":[],\"pads\":[],";
        }
        if (!details_json_.empty()) {
            o << details_json_ << ',';
        } else {
            o << "\"details\":{\"width_mm\":0,\"height_mm\":0,\"copper_layers\":0,\"thickness_mm\":null,"
                 "\"footprint_count\":0},\"parts\":[],";
        }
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

bool LiveViewServer::valid_loopback_host(const std::string& raw_host) const {
    const std::string h = ascii_lower(trim_ows(raw_host));
    if (h.empty()) return false;
    std::string name;
    std::string port_part;
    if (h[0] == '[') {
        const std::size_t close = h.find(']');
        if (close == std::string::npos) return false;
        name = h.substr(0, close + 1);
        if (close + 1 < h.size()) {
            if (h[close + 1] != ':') return false;
            port_part = h.substr(close + 2);
            if (port_part.empty()) return false;
        }
    } else {
        const std::size_t colon = h.find(':');
        if (colon == std::string::npos) {
            name = h;
        } else {
            if (h.find(':', colon + 1) != std::string::npos) return false;
            name = h.substr(0, colon);
            port_part = h.substr(colon + 1);
            if (port_part.empty()) return false;
        }
    }
    if (name != "127.0.0.1" && name != "localhost" && name != "[::1]") return false;
    if (!port_part.empty()) {
        if (port_part.size() > 5) return false;
        int parsed = 0;
        for (char c : port_part) {
            if (c < '0' || c > '9') return false;
            parsed = parsed * 10 + (c - '0');
        }
        if (parsed < 1 || parsed > 65535) return false;
        if (bound_port_ > 0 && parsed != bound_port_) return false;
    }
    return true;
}

bool LiveViewServer::valid_loopback_origin(const std::string& raw_origin) const {
    const std::string orig = ascii_lower(trim_ows(raw_origin));
    constexpr const char* kHttpPrefix = "http://";
    if (orig.rfind(kHttpPrefix, 0) != 0) return false;
    const std::string authority = orig.substr(7);
    if (authority.empty() || authority.find('/') != std::string::npos || authority.find('@') != std::string::npos) {
        return false;
    }
    return valid_loopback_host(authority);
}

std::string LiveViewServer::build_static_json(const Board& board, const KiCadPcb* native) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    // The native verifier board has no DSN pours. Use its KiCad zones in that case.
    const auto native_planes = native && board.planes.empty() ? zone_pours(*native, board) : std::vector<Plane>{};
    const auto& planes = board.planes.empty() ? native_planes : board.planes;
    Box bbox = board.outline_bbox();
    if (bbox.empty()) {
        for (const auto& pad : board.pads) {
            bbox.add(pad.pos);
            for (const auto& cs : pad.copper) bbox.add(cs.shape.bbox());
        }
        for (const auto& wire : board.fixed_wires)
            for (Vec2 point : wire.pts) bbox.add(point);
        for (const auto& via : board.fixed_vias) bbox.add(via.pos);
        for (const auto& plane : planes)
            for (Vec2 point : plane.outline) bbox.add(point);
        if (!bbox.empty()) bbox = bbox.inflated(500.0);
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
    o << "],\"cutouts\":[";
    bool first_cutout = true;
    for (const auto& c : board.cutouts) {
        std::ostringstream tmp;
        tmp.imbue(std::locale::classic());
        if (!write_shape_json(tmp, c, -1, false)) continue;
        if (!first_cutout) o << ',';
        first_cutout = false;
        o << tmp.str();
    }
    o << "],\"holes\":[";
    bool first_hole = true;
    auto hole = [&](const Shape& h) {
        std::ostringstream tmp;
        tmp.imbue(std::locale::classic());
        if (!write_shape_json(tmp, h, -1, false)) return;
        if (!first_hole) o << ',';
        first_hole = false;
        o << tmp.str();
    };
    if (native) {
        // KiCad supplies all physical drills, even when the copper covers the hole.
        for (const auto& fp : native->footprints) {
            for (const auto& pad : fp.pads) {
                if (auto drill = pad.hole_shape_world()) {
                    drill->a.y = -drill->a.y;
                    drill->b.y = -drill->b.y;
                    hole(*drill);
                }
            }
        }
    } else {
        for (const auto& pc : board.pad_clearances)
            for (const auto& h : pc.holes) hole(h);
        for (const auto& ko : board.keepouts)
            if (ko.is_hole) hole(ko.shape);
    }
    o << "]},\"planes\":";
    write_planes(o, planes);
    o << ",\"layers\":[";
    const auto native_labels = native ? derive_exploded_layer_labels(*native) : std::vector<std::string>{};
    const int total_layers = static_cast<int>(board.layers.size());
    for (std::size_t li = 0; li < board.layers.size(); ++li) {
        if (li) o << ',';
        const std::string label = (li < native_labels.size() && !native_labels[li].empty())
            ? native_labels[li]
            : exploded_layer_display_label(board.layers[li].name, static_cast<int>(li), total_layers,
                                           {}, board.layers[li].power ? "power" : "signal");
        o << "{\"index\":" << li << ",\"name\":";
        write_json_str(o, board.layers[li].name);
        o << ",\"label\":";
        write_json_str(o, label);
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
        o << "],\"shapes\":[";
        bool first_shape = true;
        for (const auto& cs : pad.copper) {
            std::ostringstream tmp;
            tmp.imbue(std::locale::classic());
            if (!write_shape_json(tmp, cs.shape, cs.layer, true)) continue;
            if (!first_shape) o << ',';
            first_shape = false;
            o << tmp.str();
        }
        o << "]}";
    }
    o << ']';
    return o.str();
}

std::string LiveViewServer::build_details_json(const Board& board, const LiveBoardDetails* details) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const Box ob = board.outline_bbox();
    const double w_mm = ob.empty() ? 0.0 : (ob.x1 - ob.x0) / 1000.0;
    const double h_mm = ob.empty() ? 0.0 : (ob.y1 - ob.y0) / 1000.0;

    std::vector<LivePartInfo> fallback_parts;
    const std::vector<LivePartInfo>* parts_ptr = nullptr;
    int fp_count = 0;
    if (details != nullptr) {
        parts_ptr = &details->parts;
        fp_count = details->footprint_count;
    } else {
        std::map<std::string, LivePartInfo> by_ref;
        for (const auto& pad : board.pads) {
            if (pad.ref.empty()) continue;
            auto it = by_ref.find(pad.ref);
            Box pb;
            for (const auto& cs : pad.copper) pb.add(cs.shape.bbox());
            if (pb.empty()) {
                pb.add(Vec2{pad.pos.x - 300.0, pad.pos.y - 300.0});
                pb.add(Vec2{pad.pos.x + 300.0, pad.pos.y + 300.0});
            }
            if (it == by_ref.end()) {
                LivePartInfo info;
                info.ref = pad.ref;
                info.layer = board.layers.empty() ? "F.Cu" : board.layers[0].name;
                info.x = pad.pos.x;
                info.y = pad.pos.y;
                info.x0 = pb.x0;
                info.y0 = pb.y0;
                info.x1 = pb.x1;
                info.y1 = pb.y1;
                by_ref.emplace(pad.ref, std::move(info));
            } else {
                it->second.x0 = std::min(it->second.x0, pb.x0);
                it->second.y0 = std::min(it->second.y0, pb.y0);
                it->second.x1 = std::max(it->second.x1, pb.x1);
                it->second.y1 = std::max(it->second.y1, pb.y1);
                it->second.x = 0.5 * (it->second.x0 + it->second.x1);
                it->second.y = 0.5 * (it->second.y0 + it->second.y1);
            }
        }
        fallback_parts.reserve(by_ref.size());
        for (auto& kv : by_ref) fallback_parts.push_back(std::move(kv.second));
        parts_ptr = &fallback_parts;
        fp_count = static_cast<int>(fallback_parts.size());
    }

    auto write_mm = [](std::ostringstream& out, double v) {
        if (!std::isfinite(v)) {
            out << "0";
            return;
        }
        const double rounded = std::round(v * 1000.0) / 1000.0;
        out << std::fixed << std::setprecision(3) << rounded;
    };

    o << "\"details\":{\"width_mm\":";
    write_mm(o, w_mm);
    o << ",\"height_mm\":";
    write_mm(o, h_mm);
    o << ",\"copper_layers\":" << board.layers.size() << ",\"thickness_mm\":";
    if (details != nullptr && details->has_thickness && std::isfinite(details->thickness_mm) &&
        details->thickness_mm > 0.0) {
        write_mm(o, details->thickness_mm);
    } else {
        o << "null";
    }
    o << ",\"footprint_count\":" << fp_count << "},\"parts\":[";

    for (std::size_t i = 0; i < parts_ptr->size(); ++i) {
        if (i) o << ',';
        const auto& p = (*parts_ptr)[i];
        o << "{\"ref\":";
        write_json_str(o, p.ref);
        o << ",\"value\":";
        write_json_str(o, p.value);
        o << ",\"footprint\":";
        write_json_str(o, p.footprint);
        o << ",\"mpn\":";
        write_json_str(o, p.mpn);
        o << ",\"layer\":";
        write_json_str(o, p.layer);
        o << ",\"dnp\":" << (p.dnp ? "true" : "false")
          << ",\"exclude_from_bom\":" << (p.exclude_from_bom ? "true" : "false") << ",\"x\":";
        write_num(o, p.x);
        o << ",\"y\":";
        write_num(o, p.y);
        o << ",\"box\":[";
        write_num(o, p.x0);
        o << ',';
        write_num(o, p.y0);
        o << ',';
        write_num(o, p.x1);
        o << ',';
        write_num(o, p.y1);
        o << "]}";
    }
    o << ']';
    return o.str();
}

std::string LiveViewServer::build_dynamic_json(const LiveSnapshot& snap, const std::vector<LivePassMetric>& history) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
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
      << ",\"generated_planes\":";
    write_planes(o, snap.generated_planes);
    o << ",\"segments\":[";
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
        o << ',' << v.layer_from << ',' << v.layer_to << ']';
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
    return dispatch_http_request(raw_request, nullptr);
}

std::string LiveViewServer::dispatch_http_request(const std::string& raw_request, bool* served_done_state,
                                                  std::shared_ptr<const std::string>* shared) {
    if (served_done_state) *served_done_state = false;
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
    const std::string query = qpos == std::string::npos ? "" : target.substr(qpos + 1);
    if (qpos != std::string::npos) target.resize(qpos);

    // Parse headers strictly for DNS-rebinding (Host) and CSRF (Origin + X-HyperRoute-Token) defense.
    std::string host_val;
    int host_count = 0;
    std::string origin_val;
    bool has_origin = false;
    std::string token_val;
    if (line_end != std::string::npos) {
        std::size_t pos = line_end + 2;
        while (pos < raw_request.size()) {
            const std::size_t next = raw_request.find("\r\n", pos);
            const std::size_t end = next == std::string::npos ? raw_request.size() : next;
            if (end == pos) break;  // end of headers
            const std::string hdr = raw_request.substr(pos, end - pos);
            const std::size_t colon = hdr.find(':');
            if (colon != std::string::npos) {
                const std::string key = ascii_lower(trim_ows(hdr.substr(0, colon)));
                const std::string val = trim_ows(hdr.substr(colon + 1));
                if (key == "host") {
                    host_val = val;
                    ++host_count;
                } else if (key == "origin") {
                    origin_val = val;
                    has_origin = true;
                } else if (key == "x-hyperroute-token") {
                    token_val = val;
                }
            }
            if (next == std::string::npos) break;
            pos = next + 2;
        }
    }

    if (host_count != 1 || !valid_loopback_host(host_val)) {
        return http_response(403, "Forbidden", "application/json; charset=utf-8", "{\"error\":\"forbidden host\"}");
    }
    if (has_origin && !valid_loopback_origin(origin_val)) {
        return http_response(403, "Forbidden", "application/json; charset=utf-8", "{\"error\":\"forbidden origin\"}");
    }

    if (target == "/" || target == "/index.html") {
        if (method != "GET") {
            return http_response(405, "Method Not Allowed", "application/json; charset=utf-8",
                                 "{\"error\":\"method not allowed\"}", "Allow: GET\r\n");
        }
        last_client_poll_ms_.store(steady_now_ms(), std::memory_order_release);
        bool available;
        {
            std::lock_guard<std::mutex> lock(mu_);
            available = scene_pending_ || scene_response_ || !scene_error_.empty();
        }
        return http_response(200, "OK", "text/html; charset=utf-8", index_html(stop_token(), available));
    }
    if (target == "/api/scene") {
        if (method != "GET") {
            return http_response(405, "Method Not Allowed", "application/json", "{}", "Allow: GET\r\n");
        }
        if (!constant_time_equal(token_val, stop_token())) {
            return http_response(403, "Forbidden", "application/json", "{}");
        }
        std::lock_guard<std::mutex> lock(mu_);
        if (scene_pending_) return http_response(202, "Accepted", "application/json", "{}");
        if (!scene_error_.empty()) return http_response(422, "Unprocessable Content", "text/plain; charset=utf-8", scene_error_);
        if (!scene_response_) return http_response(404, "Not Found", "application/json", "{}");
        if (!shared) return *scene_response_;
        *shared = scene_response_;
        return {};
    }
    if (target == "/api/events" && method == "GET") {
        std::int64_t since = 0;
        const auto* end = query.data() + query.size();
        const auto value = std::from_chars(query.data(), end, since);
        if (value.ec != std::errc{} || value.ptr != end || since < 0)
            return http_response(400, "Bad Request", "text/plain", "Invalid sequence");
        return http_response(200, "OK", "application/x-ndjson", events_after(since));
    }
    if (target == "/api/state") {
        if (method != "GET") {
            return http_response(405, "Method Not Allowed", "application/json; charset=utf-8",
                                 "{\"error\":\"method not allowed\"}", "Allow: GET\r\n");
        }
        last_client_poll_ms_.store(steady_now_ms(), std::memory_order_release);
        const std::string body = poll_state(query, served_done_state);
        if (body.empty()) return http_response(204, "No Content", "application/json", {});
        return http_response(200, "OK", "application/json; charset=utf-8", body);
    }
    if (target == "/api/stop") {
        if (method != "POST") {
            return http_response(405, "Method Not Allowed", "application/json; charset=utf-8",
                                 "{\"error\":\"method not allowed\"}", "Allow: POST\r\n");
        }
        const std::string expected = stop_token();
        if (!constant_time_equal(token_val, expected)) {
            return http_response(403, "Forbidden", "application/json; charset=utf-8",
                                 "{\"error\":\"invalid or missing stop token\"}");
        }
        request_stop();
        return http_response(200, "OK", "application/json; charset=utf-8", "{\"stopped\":true}");
    }
    return http_response(404, "Not Found", "application/json; charset=utf-8", "{\"error\":\"not found\"}");
}

void LiveViewServer::serve_loop() {
    struct ClientConn {
        NativeSocket fd = kBadSocket;
        std::chrono::steady_clock::time_point deadline{};
        std::chrono::steady_clock::time_point scene_limit{};
        std::string req;
        std::string resp;
        std::shared_ptr<const std::string> shared;
        std::size_t resp_sent = 0;
        bool writing = false;
        bool served_done_state = false;
    };

    const NativeSocket lfd = to_native(listen_fd_);
    std::vector<ClientConn> clients;
    clients.reserve(kMaxClients);
    std::vector<PollFd> pfds;
    pfds.reserve(kMaxClients + 1);
    std::array<char, 2048> buf{};

    auto begin_write = [&](ClientConn& c, std::string response, bool done_state, int budget_ms) {
        c.resp = std::move(response);
        c.resp_sent = 0;
        c.writing = true;
        c.served_done_state = done_state;
        const auto now = client_now_();
        if (c.shared) {
            // At 1 MiB/s the maximum 256 MiB scene needs over four minutes.
            c.scene_limit = now + std::chrono::minutes(5);
            c.deadline = now + std::chrono::milliseconds(budget_ms);
        } else {
            c.deadline = std::max(c.deadline, now + std::chrono::milliseconds(std::min(budget_ms, 500)));
        }
    };

    auto try_write = [&](ClientConn& c) -> int {
        // Returns: 0 = still writing, 1 = complete, -1 = error
        const auto& response = c.shared ? *c.shared : c.resp;
        while (c.resp_sent < response.size()) {
            const auto n = raw_send_chunk(c.fd, response.data() + c.resp_sent, response.size() - c.resp_sent);
            if (n > 0) {
                c.resp_sent += static_cast<std::size_t>(n);
                if (c.shared) {
                    const auto now = client_now_();
                    if (now >= c.scene_limit) return -1;
                    const auto idle = std::chrono::milliseconds(client_timeout_ms_.load(std::memory_order_acquire));
                    c.deadline = std::min(c.scene_limit, now + idle);
                }
                continue;
            }
            if (n < 0 && last_error_would_block()) return 0;
            return -1;
        }
        return 1;
    };

    while (!stop_thread_.load(std::memory_order_acquire)) {
        const int budget_ms = client_timeout_ms_.load(std::memory_order_acquire);
        pfds.clear();
        const bool watch_listener = clients.size() < kMaxClients;
        if (watch_listener) {
            PollFd lp{};
            lp.fd = lfd;
            lp.events = kPollRead;
            pfds.push_back(lp);
        }
        const std::size_t client_offset = pfds.size();
        for (const auto& c : clients) {
            PollFd cp{};
            cp.fd = c.fd;
            cp.events = c.writing ? kPollWrite : kPollRead;
            pfds.push_back(cp);
        }

        const int rc = poll_many(pfds, kPollTimeoutMs);
        const auto now = client_now_();

        // 1. Accept any ready incoming connections (non-blocking) up to kMaxClients.
        if (rc > 0 && watch_listener && (pfds[0].revents & kPollRead)) {
            while (clients.size() < kMaxClients) {
                sockaddr_in peer{};
#ifdef _WIN32
                int peer_len = static_cast<int>(sizeof(peer));
#else
                socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
#endif
                NativeSocket cfd = ::accept(lfd, reinterpret_cast<sockaddr*>(&peer), &peer_len);
                if (cfd == kBadSocket) break;
                configure_nonblocking(cfd);
                ClientConn cc;
                cc.fd = cfd;
                cc.deadline = now + std::chrono::milliseconds(budget_ms);
                cc.req.reserve(1024);
                clients.push_back(std::move(cc));
            }
        }

        // 2. Service all existing clients (only those present in pfds before newly accepted ones).
        const std::size_t polled_count = pfds.size() - client_offset;
        for (std::size_t i = polled_count; i-- > 0;) {
            ClientConn& c = clients[i];
            const short rev = rc > 0 ? pfds[client_offset + i].revents : 0;
            bool remove = false;
            bool sent_ok = false;

            if (rev & (POLLERR | POLLNVAL)) {
                remove = true;
            } else if (!c.writing) {
                if (rev & (kPollRead | POLLHUP)) {
                    bool eof = false;
                    bool complete = false;
                    while (c.req.size() < kMaxRequestBytes) {
                        const std::size_t want = std::min<std::size_t>(buf.size(), kMaxRequestBytes - c.req.size());
                        const auto n = raw_recv_chunk(c.fd, buf.data(), want);
                        if (n > 0) {
                            c.req.append(buf.data(), static_cast<std::size_t>(n));
                            if (c.req.find("\r\n\r\n") != std::string::npos) {
                                complete = true;
                                break;
                            }
                        } else if (n == 0) {
                            eof = true;
                            break;
                        } else {
                            if (!last_error_would_block()) remove = true;
                            break;
                        }
                    }
                    if (!remove) {
                        if (complete || (eof && !c.req.empty())) {
                            bool done_state = false;
                            std::string resp = dispatch_http_request(c.req, &done_state, &c.shared);
                            begin_write(c, std::move(resp), done_state, budget_ms);
                        } else if (c.req.size() >= kMaxRequestBytes) {
                            begin_write(c,
                                        http_response(431, "Request Header Fields Too Large",
                                                      "application/json; charset=utf-8", "{\"error\":\"headers too large\"}"),
                                        false, budget_ms);
                        } else if (eof) {
                            remove = true;
                        }
                    }
                }
                if (!remove && !c.writing && now >= c.deadline) {
                    begin_write(c,
                                http_response(408, "Request Timeout", "application/json; charset=utf-8",
                                              "{\"error\":\"request timeout\"}"),
                                false, budget_ms);
                }
            }

            if (!remove && c.writing) {
                if (now >= c.deadline) {
                    remove = true;
                } else {
                    const int w = try_write(c);
                    if (w == 1) {
                        sent_ok = true;
                        remove = true;
                    } else if (w < 0) {
                        remove = true;
                    }
                }
            }

            if (remove) {
                const bool ack_done = c.served_done_state && sent_ok;
                if (sent_ok) shutdown_send(c.fd);
                close_socket(c.fd);
                clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i));
                if (ack_done) {
                    {
                        std::lock_guard<std::mutex> lock(mu_);
                        done_delivered_.store(true, std::memory_order_release);
                    }
                    done_cv_.notify_all();
                }
            }
        }
    }

    for (auto& c : clients) close_socket(c.fd);
}

namespace {

// Both the live inspector and the offline report draw the exact same package.
// All coordinates stay in KiCad's Y-down nanometers until the canvas transform.
constexpr auto em_style = R"EM(
#em-dialog{margin:auto;width:min(96vw,1300px);max-height:94vh;border:1px solid var(--border);border-radius:10px}
#em-dialog::backdrop{background:#0009}
#em-view,#em-dialog{background:var(--panel);color:var(--text);font:14px/1.5 system-ui,sans-serif}
#em-view{padding:16px;overflow-wrap:anywhere}
#em-view .em-row{display:flex;align-items:center;flex-wrap:wrap;gap:12px;margin-bottom:10px}
#em-view button,#em-view select{background:var(--control);color:inherit;border:1px solid var(--border);
  border-radius:5px;padding:6px 12px;font:inherit}
#em-view button[aria-pressed=true]{outline:2px solid var(--accent);text-decoration:underline}
#em-view :focus-visible{outline:3px solid var(--ring);outline-offset:3px}
#em-view canvas{display:block;width:100%;height:52vh;background:#101821;border-radius:6px}
#em-view output,#em-view p{display:block;margin:8px 0}
#em-view input{accent-color:var(--accent)}
)EM";

constexpr auto em_panel = R"EM(
<section id="em-view" aria-label="3D EM cutout">
  <div class="em-row">
    <strong>EM cutout</strong>
    <button type="button" id="em-plan" aria-pressed="true">2D</button>
    <button type="button" id="em-stack" aria-pressed="false">3D stack</button>
    <label>Layer <select id="em-layer"><option value="">All copper</option></select></label>
    <label><input type="checkbox" id="em-outside" checked> Show excluded copper</label>
    <label>Context <input type="range" id="em-context" min="0" max="100" value="15"></label>
  </div>
  <output id="em-summary" aria-live="polite">Select a version 1 cutout JSON file.</output>
  <canvas id="em-canvas" role="img" aria-label="Copper inside and outside the cutout, with signal and return terminals"></canvas>
  <p>Gold inside the box · Gray outside · + Signal · − Return</p>
  <div id="em-ports"></div>
  <p id="em-plies"></p>
  <p id="em-nets"></p>
</section>
)EM";

constexpr auto em_script = R"EM(
function emViewer(data) {
  const el = id => document.getElementById('em-' + id);
  const canvas = el('canvas'), ctx = canvas.getContext('2d'), layer = el('layer');
  if (data?.schema !== 'kr.em3d.cutout' || data.schema_version !== 1 || data.units !== 'nm' ||
      data.y_axis !== 'down') throw Error('Expected a version 1 EM cutout.');
  const [x0,y0,x1,y1] = data.clip_nm, w = x1-x0, h = y1-y0;
  if (!(w>0 && h>0)) throw Error('Invalid cutout box.');
  const copper = [];
  let depth = 0;
  const mm = nm => (nm / 1e6) + ' mm';
  layer.length = 1;
  el('plies').textContent = data.stackup.map(p => {
    if (p.copper) {
      copper.push({name:p.copper, z:depth + p.thickness_nm/2});
      layer.add(new Option(p.copper, p.copper));
      depth += p.thickness_nm;
      return p.copper + ' ' + mm(p.thickness_nm);
    }
    depth += p.height_nm;
    return p.dielectric + ' ' + p.material + ' ' + mm(p.height_nm) + ' (Dk ' + p.dk + ', Df ' + p.df + ')';
  }).join(' / ');
  el('nets').textContent = 'Excluded nets: ' + (data.excluded_nets.join(', ') || 'none');
  el('summary').textContent = mm(w) + ' × ' + mm(h) + ' × ' + mm(depth) + ' · ' +
    data.included.length + ' included · ' + data.excluded.length + ' excluded (crossings count in both)';
  const markers = [];
  const describe = (t,sign) => {
    const p = data.geometry.find(g => g.kind==='pad' && g.pad.ref===t.pad.ref &&
      g.pad.number===t.pad.number && g.net===t.net && g.layers.includes(t.layer));
    if (!p) throw Error('Missing port pad.');
    const a = -p.rotation_deg*Math.PI/180, [dx,dy] = p.offset;
    markers.push({sign,layer:t.layer,x:p.at[0]+dx*Math.cos(a)-dy*Math.sin(a),
                 y:p.at[1]+dx*Math.sin(a)+dy*Math.cos(a)});
    return sign+' '+t.pad.ref+'.'+t.pad.number+' ('+t.net+', '+t.layer+')';
  };
  el('ports').replaceChildren();
  data.request.ports.forEach((p,i) => {
    const row = document.createElement('div');
    row.textContent = (i+1)+' · '+p.name+'   '+describe(p.signal,'+')+'   '+describe(p.return,'−');
    el('ports').append(row);
  });

  function track(g) {
    ctx.beginPath();
    ctx.moveTo(...g.start);
    if (g.mid) {
      const [x,y]=g.start, a=g.mid[0]-x, b=g.mid[1]-y, c=g.end[0]-x, d=g.end[1]-y;
      const det=2*(a*d-b*c), m=a*a+b*b, n=c*c+d*d;
      if (det) {
        const u=(m*d-n*b)/det, v=(a*n-c*m)/det;
        ctx.arc(x+u,y+v,Math.hypot(u,v),Math.atan2(-v,-u),Math.atan2(d-v,c-u),det<0);
      } else ctx.lineTo(...g.end);
    } else ctx.lineTo(...g.end);
    ctx.lineCap='round';
    ctx.lineWidth=g.width_nm;
    ctx.stroke();
  }
  function primitive(g,name) {
    if (g.kind==='zone') {
      for (const f of g.fills) if (f.layer===name) {
        ctx.beginPath();
        for (const pt of f.points) ctx.lineTo(...pt);
        ctx.fill('evenodd');
      }
    } else if (g.layer===name) track(g);
    else if (g.layers && g.layers.includes(name)) {
      ctx.save();
      ctx.translate(...g.at);
      ctx.beginPath();
      if (g.kind==='via') {
        ctx.arc(0,0,g.diameter_nm/2,0,2*Math.PI);
        ctx.moveTo(g.drill_nm/2,0);
        ctx.arc(0,0,g.drill_nm/2,0,2*Math.PI);
      } else {
        ctx.rotate(-g.rotation_deg*Math.PI/180);
        const [pw,ph]=g.size, [dx,dy]=g.offset, [dw,dh]=g.drill;
        const r=Math.min(pw,ph)*(g.shape==='oval' || g.shape==='circle' ? .5 : g.corner_ratio);
        ctx.roundRect(dx-pw/2,dy-ph/2,pw,ph,r);
        if (dw && dh) ctx.roundRect(-dw/2,-dh/2,dw,dh,Math.min(dw,dh)/2);
      }
      ctx.fill('evenodd');
      ctx.restore();
    }
  }
  function draw() {
    const stack = el('stack').getAttribute('aria-pressed')==='true';
    const ratio = window.devicePixelRatio || 1;
    canvas.width = Math.round(canvas.clientWidth*ratio);
    canvas.height = Math.round(canvas.clientHeight*ratio);
    const W=canvas.width, H=canvas.height;
    if (!W || !H) return;
    const skew=stack ? -.46 : 0, tilt=stack ? .55 : 1, zScale=stack ? .9 : 0;
    const margin=Number(el('context').value)/100;
    const scale=.91*Math.min(W/(w-skew*h),H/(tilt*h+depth*zScale))/(1+2*margin);
    const plane = z => ctx.setTransform(scale,0,skew*scale,tilt*scale,
      W/2-scale*(x0+w/2+skew*(y0+h/2)),H/2-scale*(tilt*(y0+h/2)-zScale*(z-depth/2)));
    if (stack && !layer.value) {
      ctx.strokeStyle='#8195ab';
      ctx.lineWidth=ratio/scale;
      ctx.beginPath();
      for (const x of [x0,x1]) for (const y of [y0,y1]) {
        plane(copper[0].z);
        ctx.moveTo(x,y);
        plane(copper[copper.length-1].z);
        ctx.lineTo(x,y);
      }
      ctx.stroke();
    }
    const pins=[];
    for (const {name,z} of copper.slice().reverse()) {
      if (layer.value && name!==layer.value) continue;
      plane(z);
      ctx.fillStyle='#59baff18';
      ctx.fillRect(x0,y0,w,h);
      // A crossing primitive occurs in both sets. Clip the two passes to complementary areas.
      for (const outside of [true,false]) {
        if (outside && !el('outside').checked) continue;
        ctx.save();
        ctx.beginPath();
        if (outside) {
          ctx.resetTransform();
          ctx.rect(0,0,W,H);
          plane(z);
        }
        ctx.rect(x0,y0,w,h);
        ctx.clip('evenodd');
        ctx.fillStyle=ctx.strokeStyle=outside ? '#8292a4' : '#ffc466';
        ctx.globalAlpha=layer.value ? 1 : .78;
        for (const index of outside ? data.excluded : data.included) primitive(data.geometry[index],name);
        ctx.restore();
      }
      ctx.strokeStyle='#89d7ff';
      ctx.lineWidth=1.6*ratio/scale;
      ctx.strokeRect(x0,y0,w,h);
      markers.forEach((p,i) => {
        if (p.layer===name) pins.push([ctx.getTransform().transformPoint(p),p.sign,1+Math.floor(i/2)]);
      });
    }
    ctx.resetTransform();
    ctx.font='bold '+14*ratio+'px system-ui';
    ctx.textAlign='center';
    ctx.textBaseline='middle';
    for (const [p,sign,n] of pins) {
      ctx.fillStyle=sign==='+' ? '#a8ffe2' : '#ffb5df';
      ctx.beginPath();
      ctx.arc(p.x,p.y,14*ratio,0,2*Math.PI);
      ctx.fill();
      ctx.fillStyle='#101821';
      ctx.fillText(n+sign,p.x,p.y);
    }
  }
  for (const mode of ['plan','stack']) el(mode).onclick=()=>{
    for (const id of ['plan','stack']) el(id).setAttribute('aria-pressed',String(id===mode));
    draw();
  };
  layer.onchange=el('outside').onchange=el('context').oninput=draw;
  draw();
  const observer=new ResizeObserver(draw);
  observer.observe(canvas);
  return () => observer.disconnect();
}
)EM";

}  // namespace

std::string LiveViewServer::index_html(const std::string& stop_token, bool scene) {
    // Split into chunks well under MSVC's 16,380-byte single string literal limit (C2026).
    std::string html;
    html.reserve(68000);
    html += R"HR_HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<link rel="icon" href="data:,">
<title>HyperRoute Live Viewer</title>
<style>
:root{--bg:#111419;--panel:#181d25;--border:#77879d;--text:#e6ecf5;--muted:#bac7da;--accent:#8cc8ff;--danger:#ff9494;--control:#252d3b;--hover:#303a4c;--field:#10141b;--selected:#243854;--ok:#3ec97a;--warn:#f5b841;}
*{box-sizing:border-box;margin:0;padding:0;}
body{background:var(--bg);color:var(--text);font:13px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif;height:100vh;display:flex;flex-direction:column;overflow:hidden;}
header{display:flex;align-items:center;gap:10px;padding:8px 14px;background:var(--panel);border-bottom:1px solid var(--border);flex-wrap:wrap;}
.brand{font-weight:700;font-size:15px;letter-spacing:.3px;}
.badge{padding:2px 8px;border-radius:10px;font-size:12px;font-weight:600;background:var(--selected);color:var(--accent);}
.badge.done{background:var(--field);color:var(--ok);}
.badge.stopped{background:var(--field);color:var(--danger);}
.badge.disconnected{background:var(--field);color:var(--warn);}
.metrics{display:flex;gap:14px;color:var(--muted);font-variant-numeric:tabular-nums;}
.metrics b{color:var(--text);font-weight:600;}
.spacer{flex:1;}
button{background:var(--control);color:var(--text);border:1px solid var(--border);border-radius:5px;padding:5px 11px;font:inherit;cursor:pointer;}
button:hover:not(:disabled){background:var(--hover);}
button.stop{background:#662127;border-color:#94323a;color:#ffd6d9;font-weight:600;}
button.stop:hover:not(:disabled){background:#842a32;}
button.stop:focus-visible,#bar3d button[aria-pressed=true]:focus-visible{outline-color:white}
button:disabled{opacity:.45;cursor:default;}
.mode-toggle{display:inline-flex;border:1px solid var(--border);border-radius:6px;overflow:hidden;background:var(--field);}
.mode-toggle button{border:none;border-radius:0;background:transparent;padding:5px 11px;font-weight:600;color:var(--muted);}
.mode-toggle button.active{background:var(--selected);color:var(--text);}
.mode-toggle button:hover:not(:disabled):not(.active){background:var(--hover);color:var(--text);}
main{flex:1;display:flex;min-height:0;}
#viewport{flex:1;position:relative;background:#0c0f14;overflow:hidden;}
#board,#board3d{width:100%;height:100%;display:block;cursor:grab;}
#board.dragging,#board3d.dragging{cursor:grabbing;}
#board3d{display:none;}
#board3d-overlay{position:absolute;inset:0;width:100%;height:100%;pointer-events:none;display:none;z-index:3;}
#bar3d{position:absolute;left:10px;top:10px;right:10px;display:none;align-items:center;gap:6px;flex-wrap:wrap;background:var(--panel);backdrop-filter:blur(6px);border:1px solid var(--border);border-radius:7px;padding:6px 10px;font-size:12px;z-index:5;}
#bar3d.show{display:flex;}
#bar3d button{padding:3px 7px;font-size:12px;}
#bar3d button[aria-pressed=true]{background:#3a3154;border-color:#8d73c2;color:#fff;}
#bar3d .pgrp{display:inline-flex;align-items:center;gap:3px;padding:2px 4px;background:var(--field);border:1px solid var(--border);border-radius:5px;}
#bar3d .plbl{font-size:12px;text-transform:uppercase;letter-spacing:.4px;color:var(--muted);padding:0 3px;}
#bar3d select{background:var(--field);color:var(--text);border:1px solid var(--border);border-radius:4px;padding:3px 6px;font:inherit;}
#bar3d label{display:flex;align-items:center;gap:5px;color:var(--muted);}
#bar3d input[type=range]{width:82px;accent-color:var(--accent);}
#coords{position:absolute;left:10px;bottom:8px;background:var(--panel);padding:3px 8px;border-radius:4px;font:12px ui-monospace,Consolas,monospace;color:var(--muted);pointer-events:none;}
aside{width:340px;background:var(--panel);border-left:1px solid var(--border);display:flex;flex-direction:column;overflow:hidden;}
.aside-tabs{display:flex;border-bottom:1px solid var(--border);background:var(--field);}
.aside-tabs button{flex:1;border:none;border-radius:0;background:transparent;padding:7px 10px;font-weight:600;color:var(--muted);border-bottom:2px solid transparent;}
.aside-tabs button.active{color:var(--text);border-bottom-color:var(--accent);background:var(--panel);}
.aside-pane{flex:1;display:flex;flex-direction:column;min-height:0;overflow:hidden;}
.aside-pane[hidden]{display:none;}
.details-grid{display:grid;grid-template-columns:1fr 1fr;gap:6px;}
.detail-kv{background:var(--field);border:1px solid var(--border);border-radius:5px;padding:5px 7px;font-size:12px;color:var(--muted);}
.detail-kv b{display:block;color:var(--text);font-size:12px;font-variant-numeric:tabular-nums;}
.bom-bar{padding:8px 10px;border-bottom:1px solid var(--border);display:flex;flex-direction:column;gap:6px;}
.bom-bar input{width:100%;background:var(--field);color:var(--text);border:1px solid var(--border);border-radius:4px;padding:4px 8px;font:inherit;}
.bom-cats{display:flex;flex-wrap:wrap;gap:4px;}
.bom-cats button{padding:2px 7px;font-size:12px;border-radius:999px;background:var(--field);color:var(--muted);}
.bom-cats button[aria-pressed=true]{background:var(--selected);border-color:var(--accent);color:var(--text);}
.bom-sel-bar{display:flex;align-items:center;justify-content:space-between;gap:6px;font-size:12px;color:var(--muted);}
.bom-sel-bar button{padding:2px 7px;font-size:12px;}
.bom-scroll{flex:1;overflow:auto;padding:6px 8px;}
.bom-cat-head{font-size:12px;text-transform:uppercase;letter-spacing:.5px;color:var(--muted);font-weight:700;margin:7px 2px 4px;}
.bom-cat-head:first-child{margin-top:0;}
.bom-table{width:100%;border-collapse:collapse;font-size:12px;margin-bottom:6px;}
.bom-table th{text-align:left;color:var(--muted);font-weight:600;padding:3px 4px;border-bottom:1px solid var(--border);}
.bom-table td{padding:4px 4px;border-bottom:1px solid var(--border);vertical-align:top;word-break:break-word;}
.bom-row{position:relative;}
.bom-ref-btn::after{content:"";position:absolute;inset:0;}
.bom-row:hover{background:var(--hover);}
.bom-row.selected{background:var(--selected);}
.bom-ref-btn{background:none;border:none;color:var(--accent);padding:0;font:600 12px ui-monospace,Consolas,monospace;cursor:pointer;text-align:left;}
.bom-dnp{display:inline-block;padding:0 4px;border-radius:3px;background:#3e2024;color:#ffd6d9;font-size:12px;font-weight:700;}
.bom-expand-row td{padding:4px 4px 6px;background:var(--field);}
.bom-expand-row[hidden]{display:none;}
.bom-chip-list{display:flex;flex-wrap:wrap;gap:4px;}
.bom-chip{padding:1px 6px;font-size:12px;border-radius:4px;background:var(--field);color:var(--text);border:1px solid var(--border);}
.bom-chip.selected{background:#5c4514;border-color:var(--warn);color:#fff;}
section{padding:10px 12px;border-bottom:1px solid var(--border);}
section h3{font-size:12px;text-transform:uppercase;letter-spacing:.6px;color:var(--muted);margin-bottom:7px;}
.layer-list{display:flex;flex-wrap:wrap;gap:6px 10px;}
.layer-item{display:flex;align-items:center;gap:5px;font-size:12px;cursor:pointer;user-select:none;}
.swatch{width:10px;height:10px;border-radius:2px;display:inline-block;}
.search-row{display:flex;gap:6px;}
.search-row input{flex:1;background:var(--field);color:var(--text);border:1px solid var(--border);border-radius:4px;padding:4px 8px;font:inherit;}
.net-select{width:100%;margin-top:6px;background:var(--field);color:var(--text);border:1px solid var(--border);border-radius:4px;padding:4px 8px;font:inherit;}
#net-info{margin-top:5px;font-size:12px;color:var(--muted);min-height:15px;}
#chart{width:100%;height:110px;display:block;background:#10141b;border:1px solid var(--border);border-radius:4px;}
.chart-legend{display:flex;gap:12px;font-size:12px;color:var(--muted);margin-top:4px;}
.log-section{flex:1;display:flex;flex-direction:column;min-height:0;border-bottom:none;}
#logs{flex:1;overflow:auto;background:var(--field);border:1px solid var(--border);border-radius:4px;padding:6px 8px;font:12px/1.45 ui-monospace,Consolas,monospace;color:var(--text);white-space:pre-wrap;word-break:break-word;}
:root{color-scheme:dark;--ring:#ffdc70}
@media (prefers-color-scheme: light){
  :root{color-scheme:light;--bg:#f4f7fb;--panel:#fff;--border:#64748b;--text:#142033;--muted:#37465a;
    --accent:#004c98;--danger:#991b1b;--ok:#14532d;--warn:#794000;--control:#edf2f8;--hover:#e0eaf6;
    --field:#f4f7fb;--selected:#d8eaff;--ring:#003f91}
}
@media (prefers-color-scheme: dark){:root{color-scheme:dark}}
@media (prefers-contrast: more){
  :root{--border:var(--text);--muted:var(--text);--accent:var(--text)}
}
@media (forced-colors: active){
  :root{--bg:Canvas;--panel:Canvas;--border:CanvasText;--text:CanvasText;--ring:Highlight}
  button[aria-pressed=true],button[aria-selected=true]{outline:2px solid Highlight}
}
@media (prefers-reduced-motion: reduce){
  *{animation:none!important;transition:none!important;scroll-behavior:auto!important}
  /* Keep the exported frames, but hide the moving preview while recording. */
  canvas.recording{filter:brightness(0)}
}
body{font-variant-numeric:tabular-nums}
:focus-visible{outline:3px solid var(--ring);outline-offset:-3px}
canvas:focus-visible{outline-color:#ffdc70;outline-offset:-5px}
@media (forced-colors: active){canvas:focus-visible{outline-color:Highlight}}
button[aria-pressed=true],button[aria-selected=true]{text-decoration:underline;text-underline-offset:2px}
.bom-ref-btn:focus-visible{outline-offset:1px}
.camera-actions{display:inline-flex;flex-wrap:wrap;gap:3px;align-items:center}
.camera-actions button{min-width:26px;padding:3px 6px}
header,#bar3d{max-height:40vh;overflow:auto}
@media (max-width:700px){
  main{flex-direction:column}
  aside{width:100%;height:45%;border-top:1px solid var(--border)}
  .metrics{flex-wrap:wrap}
  #bar3d{max-height:45%}
}
#pane-inspector{overflow:auto}
#bom-filter-status{font-size:12px;color:var(--muted)}
)HR_HTML";
    html += em_style;
    html += R"HR_HTML(
</style>
)HR_HTML";
    html += R"HR_HTML(
</head>
<body>
<header>
  <span class="brand">HyperRoute</span>
  <span id="stage" aria-live="polite" class="badge">connecting</span>
  <div class="metrics">
    <span>Routed: <b id="m-routed">0/0</b></span>
    <span>Conflicts: <b id="m-conf">0</b></span>
    <span>Vias: <b id="m-vias">0</b></span>
    <span>Exp: <b id="m-exp">0</b></span>
    <span>Time: <b id="m-sec">0.0s</b></span>
  </div>
  <div class="spacer"></div>
  <div class="mode-toggle" id="mode-toggle">
    <button id="btn-mode-2d" aria-pressed="true" class="active" type="button">2D</button>
    <button id="btn-mode-3d" aria-pressed="false" type="button">3D Ray-Traced</button>
  </div>
  <span class="camera-actions" id="board-actions" role="group" aria-label="Camera"></span>
  <button id="btn-fit" type="button">Fit View</button>
  <button id="em-open" type="button" aria-haspopup="dialog">EM Cutout</button>
  <button id="btn-stop" class="stop" type="button">Stop (keep best result)</button>
</header>
<main>
  <div id="viewport">
    <canvas id="board" tabindex="0" aria-label="Board. Arrows pan, plus and minus zoom, F or 0 fits, Escape clears selection."></canvas>
    <canvas id="board3d" tabindex="0" aria-label="3D board. Arrows orbit, Shift and arrows pan, plus and minus zoom, F or 0 fits, Escape clears selection."></canvas>
    <canvas id="board3d-overlay" aria-hidden="true"></canvas>
    <div id="bar3d">
      <span class="pgrp"><span class="plbl">Multiview</span>
        <button id="btn-3d-top" data-proj3d="plan" type="button">Plan</button>
        <button data-proj3d="elevation" type="button">Elevation</button>
        <button data-proj3d="first-angle" type="button">First-angle</button>
        <button data-proj3d="third-angle" type="button">Third-angle</button>
      </span>
      <span class="pgrp"><span class="plbl">Axonometric</span>
        <button data-proj3d="isometric" type="button">Isometric</button>
        <button data-proj3d="dimetric" type="button">Dimetric</button>
        <button data-proj3d="trimetric" type="button">Trimetric</button>
      </span>
      <span class="pgrp"><span class="plbl">Oblique</span>
        <button data-proj3d="cabinet" type="button">Cabinet</button>
        <button data-proj3d="cavalier" type="button">Cavalier</button>
        <button data-proj3d="military" type="button">Military</button>
      </span>
      <span class="pgrp"><span class="plbl">Perspective</span>
        <button data-proj3d="1-point" type="button">1-point</button>
        <button data-proj3d="2-point" type="button">2-point</button>
        <button id="btn-3d-hero" data-proj3d="3-point" aria-pressed="true" type="button">3-point</button>
        <button data-proj3d="curvilinear" type="button">Curvilinear</button>
      </span>
      <button id="btn-3d-bot" data-proj3d="bottom" type="button">Bottom (B.Cu)</button>
      <button id="btn-3d-reset" type="button">Reset</button>
      <label>Mask <select id="sel-mask">
        <option value="0">Emerald Green</option>
        <option value="1">Matte Black</option>
        <option value="4">Studio Red</option>
        <option value="2">Royal Blue</option>
        <option value="3">Bare FR-4</option>
      </select></label>
      <label>Stage <select id="sel-stage">
        <option value="0">Studio Gray</option>
        <option value="1">Lightbox White</option>
        <option value="2">Studio Dark</option>
      </select></label>
      <label>X-Ray <input id="rng-xray" type="range" min="0" max="85" value="0"><span id="xray-val">0%</span></label>
      <span class="pgrp"><span class="plbl">Explode</span>
        <label><input id="rng-explode" type="range" min="0" max="100" value="0" aria-label="Explode copper layers"><span id="explode-val">0%</span></label>
        <button id="btn-3d-turntable" type="button" aria-pressed="false">Turntable</button>
        <button id="btn-3d-explode-cycle" type="button" aria-pressed="false">Cycle</button>
        <label>RPM <input id="rng-rpm" type="range" min="1" max="30" value="6"><span id="rpm-val">6</span></label>
        <button id="btn-3d-layer-labels" type="button" aria-pressed="true">Labels</button>
        <button id="btn-3d-reduced-motion" type="button" aria-pressed="false">Reduced Motion</button>
      </span>
      <button id="btn-3d-png" type="button">Save PNG</button>
      <button id="btn-3d-video" type="button" aria-pressed="false">Save Video</button>
      <button id="btn-3d-flythrough" type="button" aria-pressed="false">Fly-through</button>
      <button id="btn-3d-flythrough-video" type="button" aria-pressed="false">Fly-through Video</button>
      <span id="spp-badge" aria-live="polite" class="badge">0/64 spp</span>
    </div>
    <div id="coords">x: 0.00 mm, y: 0.00 mm</div>
  </div>
  <aside>
    <div class="aside-tabs" role="tablist" aria-label="Inspector panels">
      <button id="tab-inspector" aria-controls="pane-inspector" class="active" role="tab" aria-selected="true" type="button">Inspector</button>
      <button id="tab-bom" aria-controls="pane-bom" role="tab" aria-selected="false" type="button">BOM</button>
    </div>
    <div id="pane-inspector" role="tabpanel" aria-labelledby="tab-inspector" class="aside-pane">
      <section id="board-details" aria-label="Board details">
        <h3>Board Details</h3>
        <div class="details-grid">
          <div class="detail-kv">Dimensions<b id="bd-size">—</b></div>
          <div class="detail-kv">Copper layers<b id="bd-layers">—</b></div>
          <div class="detail-kv">Thickness<b id="bd-thick">—</b></div>
          <div class="detail-kv">Footprints<b id="bd-fps">—</b></div>
        </div>
      </section>
      <section>
        <h3>Layers &amp; Overlays</h3>
        <div id="layers" class="layer-list"></div>
      </section>
      <section>
        <h3>Net Highlight</h3>
        <div class="search-row">
          <input id="net-search" aria-label="Filter nets" type="text" placeholder="Filter net name...">
          <button id="btn-clear-net" type="button">Clear</button>
        </div>
        <select id="netSelect" class="net-select" aria-label="Select net to highlight">
          <option value="">All nets (none)</option>
        </select>
        <div id="net-info" aria-live="polite"></div>
      </section>
      <section>
        <h3>Rejected paths</h3>
        <label>Freeze after <input id="event-count" type="number" min="1" value="3" style="width:4em"> failures</label>
        <button id="event-start">Inspect</button>
        <select id="event-heat" aria-label="Heat overlay">
          <option value="off">No heat</option><option>expansions</option><option>history</option>
        </select>
        <label>Open replay JSONL <input type="file" id="event-file" accept=".jsonl"></label>
        <div id="event-status" aria-live="polite"></div>
        <strong id="event-warning" role="alert" style="color:#ffbe36"></strong>
        <div><input type="number" min="1" id="event-seq" aria-label="Event number" style="width:5em">
          <button id="event-seek">Seek</button><button id="event-step">Step</button>
          <button id="event-catch">Catch up</button></div>
      </section>
      <section>
        <h3>Pass Progress</h3>
        <canvas id="chart" role="img" aria-label="Unrouted connections and conflicts over time" width="286" height="110"></canvas>
        <div class="chart-legend">
          <span><span class="swatch" style="background:#f5b841"></span> Unrouted</span>
          <span><span class="swatch" style="background:#e05555"></span> Conflicts</span>
        </div>
      </section>
      <section class="log-section">
        <h3>Live Log</h3>
        <div id="logs"></div>
      </section>
    </div>
    <div id="pane-bom" role="tabpanel" aria-labelledby="tab-bom" class="aside-pane" hidden>
      <div class="bom-bar">
        <input id="bom-search" aria-label="Filter parts" type="text" placeholder="Filter Ref, Value, Footprint, MPN...">
        <div id="bom-filter-status" aria-live="polite"></div>
        <div id="bom-cats" class="bom-cats"></div>
        <div class="bom-sel-bar">
          <span id="bom-sel-info" aria-live="polite">Click a part to highlight in 2D and 3D.</span>
          <button id="btn-clear-bom" type="button">Clear</button>
        </div>
      </div>
      <div id="bom-scroll" class="bom-scroll"></div>
    </div>
  </aside>
</main>
<dialog id="em-dialog" aria-label="Local EM cutout file">
  <form method="dialog" style="padding:16px">
    <label>Cutout JSON <input type="file" id="em-file" accept=".json"></label>
    <button type="submit">Close</button>
  </form>
)HR_HTML";
    html += em_panel;
    html += R"HR_HTML(
</dialog>
<script>
const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)');
function editing(e) {
  return e.ctrlKey || e.metaKey || e.altKey || e.isComposing || e.target.isContentEditable ||
    e.target.matches('input,select,textarea');
}
function cameraButtons(host, action, threeD) {
  for (const pan of threeD ? [false, true] : [false]) {
    const group = document.createElement('span');
    group.className = 'camera-actions';
    host.append(group);
    const label = document.createElement('span');
    label.textContent = pan ? 'Pan' : threeD ? 'Orbit' : 'Pan';
    group.append(label);
    for (const [dir, symbol] of Object.entries({Left:'←', Up:'↑', Down:'↓', Right:'→'})) {
      const b = document.createElement('button');
      b.type = 'button';
      b.textContent = symbol;
      b.setAttribute('aria-label', label.textContent + ' ' + dir.toLowerCase());
      b.onclick = () => action('Arrow' + dir, pan);
      group.append(b);
    }
  }
  for (const [key, name] of [['-', 'Zoom out'], ['+', 'Zoom in'], ['Escape', 'Clear selection']]) {
    const b = document.createElement('button');
    b.type = 'button';
    b.textContent = key === 'Escape' ? 'Clear' : key;
    b.setAttribute('aria-label', name);
    b.onclick = () => action(key, false);
    host.append(b);
  }
}
)HR_HTML";
    html += em_script;
    html += detail::live_view_3d_js();
    html += detail::scene_2d_js();
    if (scene) html += detail::live_scene_js();
    html += R"HR_HTML(
(() => {
  const STOP_TOKEN = ")HR_HTML";
    html += stop_token;
    html += R"HR_HTML(";
  const PALETTE = ['#e05555','#4a9eff','#3ec97a','#e5b842','#b47aea','#48c9d8','#f08a4b','#d966a3'];
  const boardCanvas = document.getElementById('board');
  const board3dCanvas = document.getElementById('board3d');
  const board3dOverlay = document.getElementById('board3d-overlay');
  const ctx = boardCanvas.getContext('2d');
  const chartCanvas = document.getElementById('chart');
  const cctx = chartCanvas.getContext('2d');
  const stageEl = document.getElementById('stage');
  const layersEl = document.getElementById('layers');
  const netInput = document.getElementById('net-search');
  const netSelect = document.getElementById('netSelect');
  const netInfo = document.getElementById('net-info');
  const logsEl = document.getElementById('logs');
  const coordsEl = document.getElementById('coords');
  const stopBtn = document.getElementById('btn-stop');
  const btnMode2d = document.getElementById('btn-mode-2d');
  const btnMode3d = document.getElementById('btn-mode-3d');
  const bar3d = document.getElementById('bar3d');
  const sppBadge = document.getElementById('spp-badge');
  const selMask = document.getElementById('sel-mask');
  const selStage = document.getElementById('sel-stage');
  const rngXray = document.getElementById('rng-xray');
  const xrayVal = document.getElementById('xray-val');
  const rngExplode = document.getElementById('rng-explode');
  const explodeVal = document.getElementById('explode-val');
  const btn3dTurntable = document.getElementById('btn-3d-turntable');
  const btn3dExplodeCycle = document.getElementById('btn-3d-explode-cycle');
  const rngRpm = document.getElementById('rng-rpm');
  const rpmVal = document.getElementById('rpm-val');
  const btn3dLayerLabels = document.getElementById('btn-3d-layer-labels');
  const btn3dReducedMotion = document.getElementById('btn-3d-reduced-motion');

  let state = null;
  let layerVis = {};
  let showPads = true, showPlanes = true, showVias = true, showAirlines = true;
  let layersBuilt = false;
  let netsPopulatedKey = '';
  let bomBuiltKey = '';
  let bomCategory = 'All';
  let selectedRefs = new Set();
  const expandedBomGroups = new Set();
  let fitted = false;
  let viewMode = '2d';
  let cam = { cx: 0, cy: 0, scale: 0.05 };
  let dragging = false, dragX = 0, dragY = 0;
  let pollTimer = null;
  let pollSeq = 0, appliedSeq = 0;
  const tabInspector = document.getElementById('tab-inspector');
  const tabBom = document.getElementById('tab-bom');
  const paneInspector = document.getElementById('pane-inspector');
  const paneBom = document.getElementById('pane-bom');
  const bomSearch = document.getElementById('bom-search');
  const bomCatsEl = document.getElementById('bom-cats');
  const bomScroll = document.getElementById('bom-scroll');
  const bomSelInfo = document.getElementById('bom-sel-info');
  const bdSize = document.getElementById('bd-size');
  const bdLayers = document.getElementById('bd-layers');
  const bdThick = document.getElementById('bd-thick');
  const bdFps = document.getElementById('bd-fps');

  const r3d = (typeof window.__createHR3D === 'function')
    ? window.__createHR3D({
        canvas: board3dCanvas,
        overlay: board3dOverlay,
        onExplode: (st) => {
          const pct = Math.round((st.explode || 0) * 100);
          rngExplode.value = String(pct);
          explodeVal.textContent = pct + '%';
          btn3dTurntable.setAttribute('aria-pressed', String(!!st.playing));
          btn3dTurntable.textContent = st.playing ? 'Pause' : 'Turntable';
          btn3dTurntable.disabled = !!st.reducedMotion;
          btn3dExplodeCycle.setAttribute('aria-pressed', String(!!st.cycle));
          btn3dLayerLabels.setAttribute('aria-pressed', String(!!st.labels));
          btn3dReducedMotion.setAttribute('aria-pressed', String(!!st.reducedMotion));
          rpmVal.textContent = String(Math.round(st.rpm || 6));
        },
        onSpp: (cur, max) => {
          sppBadge.setAttribute('aria-busy', String(cur < max));
          sppBadge.textContent = cur + '/' + max + ' spp';
        },
        onFly: (pct, on) => {
          const fb = document.getElementById('btn-3d-flythrough');
          fb.setAttribute('aria-pressed', String(on));
          fb.textContent = on ? 'Stop Fly-through' : 'Fly-through';
          if (on) sppBadge.textContent = 'Fly ' + pct + '%';
        },
        onVideo: (cur, max, on, kind) => {
          const isFly = kind === 'flythrough';
          const vb = document.getElementById(isFly ? 'btn-3d-flythrough-video' : 'btn-3d-video');
          vb.setAttribute('aria-pressed', String(on));
          vb.textContent = on ? (isFly ? 'Stop Fly-through' : 'Stop Video') : (isFly ? 'Fly-through Video' : 'Save Video');
          if (on) sppBadge.textContent = (isFly ? 'Fly ' : 'Video ') + cur + '/' + max;
        }
      })
    : null;
  if (!r3d) {
    btnMode3d.disabled = true;
    btnMode3d.title = 'WebGL2 unavailable in this browser';
  }

  function layerColor(i) { return PALETTE[i % PALETTE.length]; }

  function sync3D(force) {
    if (viewMode === '3d' && r3d && state) {
      r3d.syncState(state, { layerVis, showPads, showPlanes, showVias, showAirlines, hi: matchedNets(), selRefs: selectedRefs }, !!force);
    }
  }

  function renderActiveView(force3d) {
    if (viewMode === '3d') sync3D(force3d);
    else renderBoard();
  }

  function setViewMode(mode, smoothTransition) {
    if (mode === '3d' && !r3d) return;
    if (smoothTransition && viewMode === '3d' && mode === '2d' && r3d) {
      r3d.animateTransition(true, () => setViewMode('2d', false));
      return;
    }
    const was2d = (viewMode === '2d');
    viewMode = mode;
    const is3d = (mode === '3d');
    btnMode2d.classList.toggle('active', !is3d);
    btnMode3d.classList.toggle('active', is3d);
    btnMode2d.setAttribute('aria-pressed', String(!is3d));
    btnMode3d.setAttribute('aria-pressed', String(is3d));
    updateCameraButtons(is3d);
    boardCanvas.style.display = is3d ? 'none' : 'block';
    board3dCanvas.style.display = is3d ? 'block' : 'none';
    board3dOverlay.style.display = is3d ? 'block' : 'none';
    bar3d.classList.toggle('show', is3d);
    if (is3d) {
      coordsEl.textContent = 'Drag: orbit | Shift/Right-drag: pan | Wheel: zoom';
      if (r3d) {
        r3d.setActive(true);
        sync3D(true);
        if (smoothTransition && was2d) r3d.animateTransition(false);
      }
    } else {
      if (r3d) r3d.setActive(false);
      coordsEl.textContent = 'x: 0.00 mm, y: 0.00 mm';
      resize();
    }
  }

  function resize() {
    const r = boardCanvas.parentElement.getBoundingClientRect();
    const dpr = window.devicePixelRatio || 1;
    boardCanvas.width = Math.max(1, Math.floor(r.width * dpr));
    boardCanvas.height = Math.max(1, Math.floor(r.height * dpr));
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    if (state && viewMode === '2d' && !fitted) fitView();
    else renderActiveView(false);
    if (viewMode === '3d' && r3d) r3d.resize();
  }

  function fitView() {
    if (viewMode === '3d' && r3d) { set3dProj('3-point'); return; }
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

  function populateNetDropdown(force) {
    if (!state || !state.nets) return;
    const q = netInput.value.trim().toLowerCase();
    const key = state.nets.length + '|' + q;
    if (!force && key === netsPopulatedKey) return;
    netsPopulatedKey = key;
    const prev = netSelect.value;
    const matching = [];
    for (let i = 0; i < state.nets.length; i++) {
      const name = state.nets[i];
      if (!name) continue;
      if (!q || name.toLowerCase().includes(q)) matching.push(name);
    }
    matching.sort((a, b) => a.localeCompare(b));
    while (netSelect.firstChild) netSelect.removeChild(netSelect.firstChild);
    const allOpt = document.createElement('option');
    allOpt.value = '';
    allOpt.textContent = q ? ('All matching nets (' + matching.length + ')') : ('All nets (' + matching.length + ')');
    netSelect.appendChild(allOpt);
    let keptPrev = false;
    for (const name of matching) {
      const opt = document.createElement('option');
      opt.value = name;
      opt.textContent = name;
      netSelect.appendChild(opt);
      if (name === prev) keptPrev = true;
    }
    netSelect.value = keptPrev ? prev : '';
  }

  function matchedNets() {
    const announce = text => {
      if (netInfo.textContent !== text) netInfo.textContent = text;
    };
    if (!state) { announce(''); return null; }
    const picked = netSelect.value;
    if (picked) {
      const set = new Set();
      for (let i = 0; i < state.nets.length; i++) {
        if (state.nets[i] === picked) set.add(i);
      }
      announce(set.size ? ('Selected: ' + picked) : '');
      return set.size ? set : null;
    }
    const q = netInput.value.trim().toLowerCase();
    if (!q) { announce(''); return null; }
    const set = new Set();
    const names = [];
    for (let i = 0; i < state.nets.length; i++) {
      if (state.nets[i] && state.nets[i].toLowerCase().includes(q)) {
        set.add(i);
        if (names.length < 4) names.push(state.nets[i]);
      }
    }
    announce(set.size ? ('Matched ' + set.size + ': ' + names.join(', ') + (set.size > 4 ? '...' : '')) : 'No matching nets');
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
      cb.onchange = () => { layerVis[l.index] = cb.checked; renderActiveView(false); };
      const sw = document.createElement('span');
      sw.className = 'swatch';
      sw.style.background = layerColor(l.index);
      lbl.append(cb, sw, document.createTextNode(l.name));
      layersEl.append(lbl);
    }
    const extras = [
      ['Planes', '#82beaa', v => { showPlanes = v; }],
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
      cb.onchange = () => { setter(cb.checked); renderActiveView(false); };
      const sw = document.createElement('span');
      sw.className = 'swatch';
      sw.style.background = col;
      lbl.append(cb, sw, document.createTextNode(name));
      layersEl.append(lbl);
    }
  }
)HR_HTML";

    html += R"HR_HTML(
  function drawShape2D(sh, fillCol, strokeCol, strokeW) {
    if (sh.k === 'poly' && sh.pts && sh.pts.length >= 3) {
      ctx.beginPath();
      for (let i = 0; i < sh.pts.length; i++) {
        const [sx, sy] = toScreen(sh.pts[i][0], sh.pts[i][1]);
        if (i === 0) ctx.moveTo(sx, sy); else ctx.lineTo(sx, sy);
      }
      ctx.closePath();
      if (sh.holes && sh.holes.length) {
        for (const hole of sh.holes) {
          if (hole.length < 3) continue;
          for (let i = 0; i < hole.length; i++) {
            const [sx, sy] = toScreen(hole[i][0], hole[i][1]);
            if (i === 0) ctx.moveTo(sx, sy); else ctx.lineTo(sx, sy);
          }
          ctx.closePath();
        }
      }
      ctx.fillStyle = fillCol;
      ctx.fill('evenodd');
      if (strokeCol && strokeW > 0) {
        ctx.strokeStyle = strokeCol;
        ctx.lineWidth = strokeW;
        ctx.stroke();
      }
    } else if (sh.k === 'capsule') {
      const [sx0, sy0] = toScreen(sh.x0, sh.y0);
      const [sx1, sy1] = toScreen(sh.x1, sh.y1);
      const sw = Math.max(1.5, 2 * sh.r * cam.scale);
      ctx.lineCap = 'round';
      ctx.beginPath();
      ctx.moveTo(sx0, sy0);
      ctx.lineTo(sx1, sy1);
      if (strokeCol && strokeW > 0) {
        ctx.strokeStyle = strokeCol;
        ctx.lineWidth = sw + strokeW * 2;
        ctx.stroke();
      }
      ctx.strokeStyle = fillCol;
      ctx.lineWidth = sw;
      ctx.stroke();
    } else if (sh.k === 'circle') {
      const [sx, sy] = toScreen(sh.x, sh.y);
      const sr = Math.max(1.5, sh.r * cam.scale);
      ctx.beginPath();
      ctx.arc(sx, sy, sr, 0, Math.PI * 2);
      ctx.fillStyle = fillCol;
      ctx.fill();
      if (strokeCol && strokeW > 0) {
        ctx.strokeStyle = strokeCol;
        ctx.lineWidth = strokeW;
        ctx.stroke();
      }
    }
  }

  function renderBoard() {
    const w = boardCanvas.clientWidth || 800;
    const h = boardCanvas.clientHeight || 600;
    ctx.clearRect(0, 0, w, h);
    ctx.fillStyle = '#0c0f14';
    ctx.fillRect(0, 0, w, h);
    if (!state) return;

    const hi = matchedNets();
    const anyLayerVis = !state.layers.length || state.layers.some(l => layerVis[l.index] !== false);

    ctx.save();
    ctx.beginPath();
    for (const poly of state.board.outline) {
      if (poly.length < 3) continue;
      for (let i = 0; i < poly.length; i++) {
        const [sx, sy] = toScreen(poly[i][0], poly[i][1]);
        if (i === 0) ctx.moveTo(sx, sy); else ctx.lineTo(sx, sy);
      }
      ctx.closePath();
    }
    ctx.fillStyle = '#131922';
    ctx.fill('evenodd');
    ctx.strokeStyle = '#62728a';
    ctx.lineWidth = 1.5;
    ctx.stroke();

    if (showPlanes) {
      for (const {net, shape} of state.allPlanes) {
        if (shape.l < 0 ? !anyLayerVis : layerVis[shape.l] === false) continue;
        ctx.globalAlpha = hi && !hi.has(net) ? 0.06 : 0.32;
        drawShape2D(shape, layerColor(Math.max(0, shape.l)), '', 0);
      }
      ctx.globalAlpha = 1;
    }
    if (state.board.cutouts && state.board.cutouts.length) {
      for (const c of state.board.cutouts) drawShape2D(c, '#0c0f14', '#62728a', 1.2);
    }

    if (showPads) {
      const rimW = cam.scale > 0.03 ? Math.max(0.5, Math.min(1.1, 18 * cam.scale)) : 0;
      const hasSelRef = selectedRefs.size > 0;
      for (const p of state.pads) {
        const refHit = hasSelRef && p.ref && selectedRefs.has(p.ref);
        const match = (!hi || hi.has(p.net)) && (!hasSelRef || refHit);
        const fillCol = refHit ? '#ffbe3b' : (match ? (hi ? '#ffd166' : '#c9a64c') : 'rgba(120,115,95,0.22)');
        const rimCol = refHit ? '#fff3c4' : (match ? (hi ? '#ffe699' : '#e3c36b') : '');
        if (p.shapes && p.shapes.length) {
          for (const sh of p.shapes) {
            if (sh.l < 0 ? !anyLayerVis : layerVis[sh.l] === false) continue;
            drawShape2D(sh, fillCol, (sh.k === 'poly' || refHit) ? rimCol : '', (sh.k === 'poly' || refHit) ? Math.max(rimW, refHit ? 1.4 : 0) : 0);
          }
        } else {
          const vis = !p.layers.length || p.layers.some(li => layerVis[li] !== false);
          if (!vis) continue;
          const [sx, sy] = toScreen(p.x, p.y);
          const sr = Math.max(2, p.r * cam.scale);
          ctx.beginPath();
          ctx.arc(sx, sy, sr, 0, Math.PI * 2);
          ctx.fillStyle = fillCol;
          ctx.fill();
        }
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
      const nLayers = state.layers ? state.layers.length : 0;
      for (const v of state.vias) {
        const [net, x, y, dia, lf, lt] = v;
        if (nLayers > 0) {
          const lo = (lf !== undefined && lf >= 0) ? lf : 0;
          const hiL = (lt !== undefined && lt >= 0) ? Math.min(lt, nLayers - 1) : (nLayers - 1);
          let vis = false;
          for (let li = lo; li <= hiL; li++) {
            if (layerVis[li] !== false) { vis = true; break; }
          }
          if (!vis) continue;
        }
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

    if (state.board.holes && state.board.holes.length) {
      for (const hole of state.board.holes) drawShape2D(hole, '#0c0f14', '', 0);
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
    if (selectedRefs.size > 0 && state.parts) {
      for (const pt of state.parts) {
        if (!selectedRefs.has(pt.ref) || !pt.box || pt.box.length < 4) continue;
        const [sx0, sy0] = toScreen(pt.box[0], pt.box[3]);
        const [sx1, sy1] = toScreen(pt.box[2], pt.box[1]);
        const rx = Math.min(sx0, sx1) - 5;
        const ry = Math.min(sy0, sy1) - 5;
        const rw = Math.max(10, Math.abs(sx1 - sx0) + 10);
        const rh = Math.max(10, Math.abs(sy1 - sy0) + 10);
        ctx.fillStyle = 'rgba(245,184,65,0.16)';
        ctx.fillRect(rx, ry, rw, rh);
        ctx.strokeStyle = '#f5b841';
        ctx.lineWidth = 2.2;
        ctx.strokeRect(rx, ry, rw, rh);
        ctx.fillStyle = '#ffe599';
        ctx.font = '700 12px ui-monospace,Consolas,monospace';
        ctx.strokeStyle = '#0c0f14';
        ctx.lineWidth = 3;
        ctx.strokeText(pt.ref, rx + 2, ry - 4);
        ctx.fillText(pt.ref, rx + 2, ry - 4);
      }
    }
    drawEvents();
    ctx.restore();
  }
)HR_HTML";

    html += R"HR_HTML(
  // Each tab owns its cursor. Continue draining the stream during a freeze.
  const eventEl = id => document.getElementById('event-' + id);
  const frames = [];
  let lastEvent = 0, failures = 0, frozen = false, shown = null, lost = '', eventBytes = 0;
  function showEvent() {
    if (!shown) return;
    const {e, path, site} = shown;
    const cause = ['unknown','fixed gap','contested copper','fits locally'][e.cause];
    const outcome = ['', 'failed', 'improved', 'budget exhausted', 'success'][e.outcome];
    eventEl('status').textContent = (frozen ? 'Frozen ' : '') + '#' + e.seq + ' ' + e.kind +
      ' ' + outcome + ' / pass ' + e.pass + ' / net ' + e.net + ' / attempt ' + e.attempt +
      ' / ' + e.expansions + ' expansions' + (path ? ' / ' + cause : '') +
      (site ? ' / x,y,layer ' + site.join(',') : '') +
      (e.status ? ' / fixed ' + e.widest_gap_fixed_only_nm + ' nm / all ' + e.widest_gap_all_copper_nm + ' nm' : '');
    eventEl('warning').textContent = lost;
    renderBoard();
  }
  function receiveEvent(e, bytes) {
    const gap = e.seq !== lastEvent + 1 || e.kind === 'OverflowResync';
    const prev = gap ? null : frames.at(-1);
    if (gap) {
      lost = 'Missing frames through #' + (e.kind === 'OverflowResync' ? e.seq : e.seq - 1);
      failures = 0;
    }
    lastEvent = e.seq;
    const same = prev && e.attempt === prev.e.attempt && e.net === prev.e.net;
    const frame = {e, bytes, heat: e.kind === 'PassSnapshot' ? e : prev?.heat,
      path: e.kind === 'RejectedPath' ? e.path : same && prev.path,
      site: e.kind === 'BlockerSite' ? e.path[0] : same && prev.site};
    frames.push(frame);
    eventBytes += bytes;
    while (frames.length > 4096 || eventBytes > 16 * 1024 * 1024) {
      const old = frames.shift();
      eventBytes -= old.bytes;
      if (frozen && old.e.seq > shown.e.seq) lost = 'Missing frames through #' + old.e.seq;
    }
    if (frozen) return;
    shown = frame;
    if (e.kind === 'Verdict') {
      failures = e.outcome === 1 ? failures + 1 : 0;
      frozen = failures >= Math.max(1, Number(eventEl('count').value) || 1);
    }
  }
  function seekEvent(seq) {
    const frame = frames.find(f => f.e.seq === seq);
    if (!frame) { eventEl('warning').textContent = lost + ' Frame unavailable'; return; }
    frozen = true;
    shown = frame;
    showEvent();
  }
  eventEl('step').onclick = () => {
    const next = frames.find(f => f.e.seq > (shown?.e.seq || 0));
    if (next) seekEvent(next.e.seq);
  };
  eventEl('seek').onclick = () => seekEvent(Number(eventEl('seq').value));
  eventEl('catch').onclick = () => {
    frozen = false;
    failures = 0;
    shown = frames.at(-1);
    showEvent();
  };
  eventEl('heat').onchange = renderBoard;
  async function pollEvents() {
    try {
      const response = await fetch('/api/events?' + lastEvent, {cache:'no-store'});
      if (!response.ok) throw Error();
      const data = await response.text();
      for (const line of data.split('\n')) if (line) receiveEvent(JSON.parse(line), line.length);
      if (data) showEvent();
      if (frames.at(-1)?.e.kind === 'End') return;
    } catch (_) {
      eventEl('warning').textContent = lost + ' Disconnected. Playback is incomplete.';
    }
    setTimeout(pollEvents, 250);
  }
  eventEl('start').onclick = () => {
    eventEl('file').disabled = eventEl('start').disabled = true;
    eventEl('status').textContent = 'Waiting for --live-record';
    pollEvents();
  };
  // Open the checked JSONL locally. Never send the user's file to the server.
  eventEl('file').onchange = async function() {
    const file = this.files[0];
    if (!file) return;
    this.disabled = eventEl('start').disabled = true;
    try {
      if (file.size > 16 * 1024 * 1024) throw Error('Use CLI replay above 16 MiB.');
      const text = await file.text();
      const lines = text.split('\n');
      const cut = lines.pop() !== '';
      if (lines.length > 4096) throw Error('Use CLI replay above 4096 frames.');
      for (const line of lines) {
        const e = JSON.parse(line);
        if (!Number.isSafeInteger(e.seq) || e.seq <= lastEvent || frames.at(-1)?.e.kind === 'End' ||
            !Array.isArray(e.path) || !e.path.every(p => Array.isArray(p) && p.length === 3 && p.every(Number.isSafeInteger)))
          throw Error('Invalid event.');
        if (e.kind === 'PassSnapshot') {
          const [w,h] = e.heat;
          if (e.path.length !== 2 || !Number.isInteger(w) || !Number.isInteger(h) ||
              w < 1 || h < 1 || w > 128 || h > 128 || e.heat.length !== 2 + 2*w*h)
            throw Error('Invalid heat grid.');
        }
        receiveEvent(e, line.length);
      }
      if (cut || frames.at(-1)?.e.kind !== 'End') throw Error('Missing end frame.');
      seekEvent(frames[0].e.seq);
    } catch (error) {
      lost = 'Incomplete playback. ' + error.message;
      eventEl('warning').textContent = lost;
      showEvent();
    }
  };
  function drawEvents() {
    if (!shown) return;
    const screen = p => toScreen(p[0] / 1000, p[1] / 1000);
    const channel = eventEl('heat').value;
    if (shown.heat && channel !== 'off') {
      const [w,h,...counts] = shown.heat.heat;
      const data = channel === 'history' ? counts.slice(w*h) : counts.slice(0,w*h);
      const peak = Math.max(1, ...data);
      const [a,b] = shown.heat.path.map(screen);
      const dx = (b[0]-a[0])/w, dy = (b[1]-a[1])/h;
      ctx.fillStyle = channel === 'history' ? '#fc5979' : '#ffbe36';
      data.forEach((v,i) => {
        if (!v) return;
        ctx.globalAlpha = 0.75 * Math.sqrt(v/peak);
        ctx.fillRect(a[0]+i%w*dx,a[1]+Math.floor(i/w)*dy,dx,dy);
      });
      ctx.globalAlpha = 1;
    }
    if (shown.path) {
      ctx.beginPath();
      for (const p of shown.path) ctx.lineTo(...screen(p));
      ctx.strokeStyle = '#ff62af';
      ctx.lineWidth = 3;
      ctx.stroke();
    }
    if (shown.site) {
      ctx.beginPath();
      ctx.arc(...screen(shown.site), 6, 0, 2*Math.PI);
      ctx.strokeStyle = '#fff';
      ctx.lineWidth = 2;
      ctx.stroke();
    }
  }
)HR_HTML";

    html += R"HR_HTML(
  function classifyRef(ref) {
    const m = /^([A-Za-z]+)/.exec((ref || '').trim());
    const p = m ? m[1].toUpperCase() : '';
    if (['U','IC','Q','D','CR','LED','Y','X','OSC','VR','REG','MCU','FPGA','T','TR'].includes(p)) return 'ICs';
    if (['R','RN','RP','RV','C','CP','L','FB','F','FL','RT','TH'].includes(p)) return 'Passives';
    if (['J','P','CN','CON','USB','HDMI','RJ','XLR'].includes(p)) return 'Connectors';
    return 'Other';
  }

  function refSortCmp(a, b) {
    const ma = /^([A-Za-z]+)(\d+)(.*)$/.exec(a || '');
    const mb = /^([A-Za-z]+)(\d+)(.*)$/.exec(b || '');
    if (ma && mb) {
      if (ma[1] !== mb[1]) return ma[1].localeCompare(mb[1]);
      const na = Number(ma[2]), nb = Number(mb[2]);
      if (na !== nb) return na - nb;
      return ma[3].localeCompare(mb[3]);
    }
    return (a || '').localeCompare(b || '');
  }

  function shortFootprint(fp) {
    if (!fp) return '';
    const idx = fp.indexOf(':');
    return idx >= 0 ? fp.slice(idx + 1) : fp;
  }

  function buildGroupedBom(query) {
    const parts = (state && state.parts) ? state.parts : [];
    const q = (query || '').trim().toLowerCase();
    const groupsMap = new Map();
    const counts = { ICs: 0, Passives: 0, Connectors: 0, Other: 0 };
    let totalParts = 0;
    for (const p of parts) {
      const cat = classifyRef(p.ref);
      if (q) {
        const hay = [p.ref, p.value, p.footprint, p.mpn, p.dnp ? 'dnp' : ''].join(' ').toLowerCase();
        if (!hay.includes(q)) continue;
      }
      counts[cat] = (counts[cat] || 0) + 1;
      totalParts++;
      const key = [cat, p.value || '', p.footprint || '', p.mpn || '', p.dnp ? '1' : '0'].join('\x1f');
      let g = groupsMap.get(key);
      if (!g) {
        g = { key, cat, value: p.value || '', footprint: shortFootprint(p.footprint), fullFootprint: p.footprint || '',
              mpn: p.mpn || '', dnp: !!p.dnp, refs: [], qty: 0 };
        groupsMap.set(key, g);
      }
      if (p.ref) g.refs.push(p.ref);
      g.qty++;
    }
    const byCategory = { ICs: [], Passives: [], Connectors: [], Other: [] };
    for (const g of groupsMap.values()) {
      g.refs.sort(refSortCmp);
      byCategory[g.cat].push(g);
    }
    for (const cat of Object.keys(byCategory)) {
      byCategory[cat].sort((a, b) => refSortCmp(a.refs[0] || '', b.refs[0] || ''));
    }
    return { totalParts, counts, byCategory };
  }

  function focusRefs2D(refs) {
    if (!state || !state.parts || !refs.length) return;
    const set = new Set(refs);
    let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
    for (const p of state.parts) {
      if (!set.has(p.ref) || !p.box || p.box.length < 4) continue;
      x0 = Math.min(x0, p.box[0]); y0 = Math.min(y0, p.box[1]);
      x1 = Math.max(x1, p.box[2]); y1 = Math.max(y1, p.box[3]);
    }
    if (!isFinite(x0)) return;
    const w = boardCanvas.clientWidth || 800;
    const h = boardCanvas.clientHeight || 600;
    const pad = Math.max(3000, 0.45 * Math.max(x1 - x0, y1 - y0));
    const bw = Math.max(4000, (x1 - x0) + 2 * pad);
    const bh = Math.max(4000, (y1 - y0) + 2 * pad);
    cam.cx = 0.5 * (x0 + x1);
    cam.cy = 0.5 * (y0 + y1);
    cam.scale = Math.min(20, 0.82 * Math.min(w / bw, h / bh));
    fitted = true;
    if (viewMode === '3d' && r3d) r3d.focusWorldBox(state, x0, y0, x1, y1);
  }

  function selectRefs(refs, source) {
    selectedRefs = new Set((refs || []).filter(Boolean));
    if (selectedRefs.size > 0) {
      const list = Array.from(selectedRefs);
      bomSelInfo.textContent = 'Selected (' + list.length + '): ' + list.slice(0, 6).join(', ') + (list.length > 6 ? '...' : '');
      focusRefs2D(list);
      if (source !== 'scene' && source !== 'scene-bom' && window.__hrSceneBridge) {
        window.__hrSceneBridge.focusRefs(list);
      }
    } else {
      bomSelInfo.textContent = 'Click a part to highlight in 2D and 3D.';
      if (source !== 'scene' && source !== 'scene-bom' && window.__hrSceneBridge) {
        window.__hrSceneBridge.clearSelection();
      }
    }
    renderBomPanel();
    renderActiveView(true);
    if (window.__hrSceneBridge) window.__hrSceneBridge.refreshInspector();
  }

  function updateBoardDetails() {
    if (!state || !state.details) return;
    const d = state.details;
    bdSize.textContent = d.width_mm.toFixed(2) + ' x ' + d.height_mm.toFixed(2) + ' mm';
    bdLayers.textContent = String(d.copper_layers);
    bdThick.textContent = (d.thickness_mm !== null && d.thickness_mm !== undefined) ? (d.thickness_mm.toFixed(2) + ' mm') : 'Not specified';
    bdFps.textContent = String(d.footprint_count);
  }

  function renderBomPanel() {
    if (!state) return;
    const grouped = buildGroupedBom(bomSearch.value);
    const active = document.activeElement;
    const focused = bomCatsEl.contains(active) || bomScroll.contains(active) ? active.dataset : {};
    bomCatsEl.innerHTML = '';
    for (const cat of ['All', 'ICs', 'Passives', 'Connectors', 'Other']) {
      const cnt = cat === 'All' ? grouped.totalParts : (grouped.counts[cat] || 0);
      const b = document.createElement('button');
      b.type = 'button';
      b.dataset.bomCat = cat;
      b.setAttribute('aria-pressed', String(bomCategory === cat));
      b.textContent = cat + ' (' + cnt + ')';
      b.onclick = () => { bomCategory = cat; renderBomPanel(); };
      bomCatsEl.appendChild(b);
    }
    bomScroll.innerHTML = '';
    const cats = bomCategory === 'All' ? ['ICs', 'Passives', 'Connectors', 'Other'] : [bomCategory];
    const status = document.getElementById('bom-filter-status');
    const count = bomCategory === 'All' ? grouped.totalParts : grouped.counts[bomCategory];
    const message = count ? bomCategory + ': ' + count + ' parts' : 'No matching parts.';
    if (status.textContent !== message) status.textContent = message;
    for (const cat of cats) {
      const groups = grouped.byCategory[cat] || [];
      if (!groups.length) continue;
      const hd = document.createElement('div');
      hd.className = 'bom-cat-head';
      hd.textContent = cat + ' (' + groups.reduce((s, g) => s + g.qty, 0) + ')';
      bomScroll.appendChild(hd);
      const tbl = document.createElement('table');
      tbl.className = 'bom-table';
      tbl.dataset.bomGroupCat = cat;
      tbl.innerHTML = '<thead><tr><th>Ref</th><th>Qty</th><th>Value</th><th>Footprint</th><th>MPN</th><th>DNP</th></tr></thead>';
      const tb = document.createElement('tbody');
      for (const g of groups) {
        const tr = document.createElement('tr');
        tr.className = 'bom-row' + (g.refs.some(r => selectedRefs.has(r)) ? ' selected' : '');
        tr.dataset.bomKey = g.key;
        const tdRef = document.createElement('td');
        const rbtn = document.createElement('button');
        rbtn.type = 'button';
        rbtn.className = 'bom-ref-btn';
        const isExp = expandedBomGroups.has(g.key);
        rbtn.textContent = g.refs.length > 1 ? ((isExp ? '▾ ' : '▸ ') + g.refs[0] + ' +' + (g.refs.length - 1)) : (g.refs[0] || '—');
        tdRef.appendChild(rbtn);
        const tdQty = document.createElement('td'); tdQty.textContent = String(g.qty);
        const tdVal = document.createElement('td'); tdVal.textContent = g.value || '—';
        const tdFp = document.createElement('td'); tdFp.textContent = g.footprint || '—'; tdFp.title = g.fullFootprint;
        const tdMpn = document.createElement('td'); tdMpn.textContent = g.mpn || '—';
        const tdDnp = document.createElement('td');
        if (g.dnp) {
          const sp = document.createElement('span'); sp.className = 'bom-dnp'; sp.textContent = 'DNP'; tdDnp.appendChild(sp);
        } else tdDnp.textContent = '—';
        tr.append(tdRef, tdQty, tdVal, tdFp, tdMpn, tdDnp);
        rbtn.dataset.bomKey = g.key;
        rbtn.setAttribute('aria-pressed', String(tr.classList.contains('selected')));
        if (g.refs.length > 1) rbtn.setAttribute('aria-expanded', String(isExp));
        rbtn.onclick = () => {
          if (g.refs.length > 1) {
            if (expandedBomGroups.has(g.key)) expandedBomGroups.delete(g.key);
            else expandedBomGroups.add(g.key);
          }
          selectRefs(g.refs, 'bom');
        };
        tb.appendChild(tr);
        if (g.refs.length > 1) {
          const exTr = document.createElement('tr');
          exTr.className = 'bom-expand-row';
          exTr.hidden = !isExp;
          const exTd = document.createElement('td');
          exTd.colSpan = 6;
          const chips = document.createElement('div');
          chips.className = 'bom-chip-list';
          for (const r of g.refs) {
            const chip = document.createElement('button');
            chip.type = 'button';
            chip.className = 'bom-chip' + (selectedRefs.has(r) ? ' selected' : '');
            chip.dataset.bomRef = r;
            chip.setAttribute('aria-pressed', String(selectedRefs.has(r)));
            chip.textContent = r;
            chip.onclick = ev => { ev.stopPropagation(); selectRefs([r], 'bom'); };
            chips.appendChild(chip);
          }
          exTd.appendChild(chips);
          exTr.appendChild(exTd);
          tb.appendChild(exTr);
        }
      }
      tbl.appendChild(tb);
      bomScroll.appendChild(tbl);
    }
    for (const key of ['bomCat', 'bomKey', 'bomRef']) {
      if (focused[key] !== undefined) {
        const root = key === 'bomCat' ? bomCatsEl : bomScroll;
        Array.from(root.querySelectorAll('button')).find(b => b.dataset[key] === focused[key])?.focus();
      }
    }
  }

  function setAsideTab(tab) {
    const isBom = (tab === 'bom');
    tabInspector.classList.toggle('active', !isBom);
    tabBom.classList.toggle('active', isBom);
    tabInspector.tabIndex = isBom ? -1 : 0;
    tabBom.tabIndex = isBom ? 0 : -1;
    tabInspector.setAttribute('aria-selected', String(!isBom));
    tabBom.setAttribute('aria-selected', String(isBom));
    paneInspector.hidden = isBom;
    paneBom.hidden = !isBom;
    if (isBom) renderBomPanel();
  }
  tabInspector.onclick = () => setAsideTab('inspector');
  tabBom.onclick = () => setAsideTab('bom');
  tabBom.tabIndex = -1;
  for (const tab of [tabInspector, tabBom]) {
    tab.onkeydown = e => {
      if (editing(e)) return;
      let next;
      if (e.key === 'Home') next = tabInspector;
      else if (e.key === 'End') next = tabBom;
      else if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') next = tab === tabBom ? tabInspector : tabBom;
      else return;
      e.preventDefault();
      next.click();
      next.focus();
    };
  }
  bomSearch.oninput = () => renderBomPanel();
  document.getElementById('btn-clear-bom').onclick = () => selectRefs([], 'bom');

  window.__hrViewerBridge = {
    getDetails: () => state ? state.details : null,
    getGroupedBom: q => buildGroupedBom(q),
    getSelectedRefs: () => selectedRefs,
    selectRefs: (refs, src) => selectRefs(refs, src),
    onScenePartPicked: refName => selectRefs(refName ? [refName] : [], 'scene'),
    show2D: () => {
      if (viewMode !== '2d') setViewMode('2d', false);
      if (selectedRefs.size > 0) focusRefs2D(Array.from(selectedRefs));
      else fitView();
      renderBoard();
    },
    afterTransitionTo2D: () => {
      resize();
      if (selectedRefs.size > 0) focusRefs2D(Array.from(selectedRefs));
      else fitView();
      renderBoard();
    },
    setAsideTab,
    getViewMode: () => viewMode,
  };
)HR_HTML";

    html += R"HR_HTML(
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
    cctx.font = '12px ui-monospace,monospace';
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
    populateNetDropdown(false);
    updateBoardDetails();
    const bKey = state.board_revision + '|' + String((state.parts || []).length) + '|' + (state.details ? state.details.footprint_count : 0);
    if (bKey !== bomBuiltKey) {
      bomBuiltKey = bKey;
      renderBomPanel();
      if (window.__hrSceneBridge) window.__hrSceneBridge.refreshInspector();
    }
    const label = state.phase + (state.pass > 0 ? (' pass ' + state.pass) : '') + (state.stopped ? ' (stopped)' : '');
    if (stageEl.textContent !== label) stageEl.textContent = label;
    stageEl.className = 'badge' + (state.done ? ' done' : '') + (state.stopped ? ' stopped' : '');
    document.getElementById('m-routed').textContent = state.connections_routed + '/' + state.connections_total;
    document.getElementById('m-conf').textContent = String(state.nets_in_conflict);
    document.getElementById('m-vias').textContent = String(state.vias_count);
    document.getElementById('m-exp').textContent = state.expansions.toLocaleString();
    document.getElementById('m-sec').textContent = state.seconds.toFixed(2) + 's';
    const held = !!document.getElementById('scene-viewer');
    stopBtn.disabled = (!held && state.done) || state.stopped;
    if (held && state.done) stopBtn.textContent = 'Stop viewer';
    const atBottom = logsEl.scrollHeight - logsEl.scrollTop - logsEl.clientHeight < 24;
    logsEl.textContent = state.logs.join('\n');
    if (atBottom) logsEl.scrollTop = logsEl.scrollHeight;
    if (viewMode === '2d' && !fitted) fitView(); else renderActiveView(false);
    renderChart();
  }

  let polling = false;
  async function poll() {
    if (polling || (state && state.done)) return;
    polling = true;
    const seq = ++pollSeq;
    try {
      const query = state ? '?board=' + state.board_revision + '&since=' + state.revision : '';
      const r = await fetch('/api/state' + query, { cache: 'no-store' });
      if (r.status === 204) {
        if (seq >= appliedSeq && stageEl.classList.contains('disconnected')) updateUI();
        return;
      }
      if (!r.ok) throw new Error('HTTP ' + r.status);
      const next = await r.json();
      if (state && state.done) return;
      if (!next.done && seq < appliedSeq) return;
      appliedSeq = Math.max(appliedSeq, seq);
      state = next.board ? next : {...state, ...next};
      state.allPlanes = [...(state.planes || []), ...(state.generated_planes || [])];
      updateUI();
      if (state.done && pollTimer) { clearInterval(pollTimer); pollTimer = null; }
    } catch (_) {
      if (state && state.done) return;
      if (seq < appliedSeq) return;
      appliedSeq = seq;
      stageEl.textContent = state ? 'disconnected (unconfirmed final state)' : 'disconnected';
      stageEl.className = 'badge disconnected';
    } finally {
      polling = false;
    }
  }

  stopBtn.onclick = async () => {
    stopBtn.disabled = true;
    try { await fetch('/api/stop', { method: 'POST', headers: { 'X-HyperRoute-Token': STOP_TOKEN } }); } catch (_) {}
    poll();
  };
  btnMode2d.onclick = () => setViewMode('2d', true);
  btnMode3d.onclick = () => setViewMode('3d', true);
  const proj3dBtns = Array.from(bar3d.querySelectorAll('[data-proj3d]'));
  function set3dProj(id) {
    if (!r3d) return;
    r3d.setProjection(id);
    for (const b of proj3dBtns) b.setAttribute('aria-pressed', String(b.dataset.proj3d === r3d.getProjection()));
  }
  for (const b of proj3dBtns) b.onclick = () => set3dProj(b.dataset.proj3d);
  document.getElementById('btn-3d-reset').onclick = () => set3dProj('3-point');
  document.getElementById('btn-3d-png').onclick = () => { if (r3d) r3d.savePng(); };
  document.getElementById('btn-3d-video').onclick = () => { if (r3d) r3d.toggleVideo(); };
  document.getElementById('btn-3d-flythrough').onclick = () => { if (r3d) r3d.toggleFlythrough(); };
  document.getElementById('btn-3d-flythrough-video').onclick = () => { if (r3d) r3d.toggleFlythroughVideo(); };
  selMask.onchange = () => { if (r3d) r3d.setMaskPreset(Number(selMask.value)); };
  selStage.onchange = () => { if (r3d) r3d.setStageMode(Number(selStage.value)); };
  rngXray.oninput = () => {
    const pct = Number(rngXray.value);
    xrayVal.textContent = pct + '%';
    if (r3d) r3d.setXray(pct / 100);
  };
  rngExplode.oninput = () => {
    const pct = Number(rngExplode.value);
    explodeVal.textContent = pct + '%';
    if (r3d) r3d.setExplode(pct / 100);
  };
  btn3dTurntable.onclick = () => { if (r3d) r3d.toggleTurntable(); };
  btn3dExplodeCycle.onclick = () => { if (r3d) r3d.toggleExplodeCycle(); };
  rngRpm.oninput = () => {
    const rpm = Number(rngRpm.value);
    rpmVal.textContent = String(rpm);
    if (r3d) r3d.setTurntableRpm(rpm);
  };
  btn3dLayerLabels.onclick = () => { if (r3d) r3d.toggleLayerLabels(); };
  btn3dReducedMotion.onclick = () => { if (r3d) r3d.toggleReducedMotion(); };
  document.getElementById('btn-fit').onclick = fitView;
  document.getElementById('btn-clear-net').onclick = () => {
    netInput.value = '';
    netSelect.value = '';
    populateNetDropdown(true);
    renderActiveView(false);
  };
  netInput.oninput = () => {
    netSelect.value = '';
    populateNetDropdown(true);
    renderActiveView(false);
  };
  netSelect.onchange = () => renderActiveView(false);

  function boardAction(key, shift) {
    const dx = Number(key === 'ArrowRight') - Number(key === 'ArrowLeft');
    const dy = Number(key === 'ArrowDown') - Number(key === 'ArrowUp');
    const zoom = key === '-' ? -1 : key === '+' || key === '=' ? 1 : 0;
    if (key === 'Escape') {
      document.getElementById('btn-clear-net').click();
      selectRefs([], 'board');
    } else if (key === '0' || key.toLowerCase() === 'f') fitView();
    else if (!dx && !dy && !zoom) return false;
    else if (viewMode === '3d') r3d.navigate(dx, dy, shift, zoom);
    else {
      cam.cx -= 30 * dx / cam.scale;
      cam.cy += 30 * dy / cam.scale;
      if (zoom) cam.scale = Math.max(1e-5, Math.min(20, cam.scale * Math.pow(1.18, zoom)));
      renderBoard();
    }
    return true;
  }
  function updateCameraButtons(is3d) {
    const host = document.getElementById('board-actions');
    host.replaceChildren();
    cameraButtons(host, boardAction, is3d);
  }
  updateCameraButtons(false);
  for (const canvas of [boardCanvas, board3dCanvas]) {
    canvas.addEventListener('keydown', e => {
      if (!editing(e) && boardAction(e.key, e.shiftKey)) e.preventDefault();
    });
  }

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
    if (viewMode !== '2d') return;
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
)HR_HTML";
    if (scene) html += "  openSceneViewer(STOP_TOKEN);\n";
    html += R"HR_HTML(
  const dialog = document.getElementById('em-dialog');
  const openCutout = () => dialog.showModal();
  document.getElementById('em-open').onclick = openCutout;
  const sceneStop = document.getElementById('scene-stop');
  if (sceneStop) {
    const button = document.createElement('button');
    button.type = 'button';
    button.textContent = 'EM Cutout';
    button.onclick = openCutout;
    sceneStop.before(button);
  }
  let disconnect;
  const emptyCutout = document.getElementById('em-view').cloneNode(true);
  document.getElementById('em-file').onchange = async function() {
    const file = this.files[0];
    if (!file) return;
    if (disconnect) disconnect();
    document.getElementById('em-view').replaceWith(emptyCutout.cloneNode(true));
    try {
      const text = await file.text();
      if (file !== this.files[0]) return;
      disconnect = emViewer(JSON.parse(text));
    } catch (error) {
      if (file !== this.files[0]) return;
      document.getElementById('em-view').replaceWith(emptyCutout.cloneNode(true));
      document.getElementById('em-summary').textContent = 'Cannot display this cutout. ' + error.message;
    }
  };
})();
</script>
</body>
</html>
)HR_HTML";
    return html;
}

namespace detail {

std::string em_cutout_html(std::string_view json) {
    std::ostringstream html;
    html.imbue(std::locale::classic());
    html << R"EM(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>HyperRoute EM cutout</title><style>
:root{color-scheme:dark;--panel:#181d25;--text:#e6ecf5;--control:#252d3b;--border:#77879d;--accent:#8cc8ff;--ring:#ffdc70}
body{background:var(--panel);margin:0 auto;max-width:1400px}
@media(prefers-color-scheme:light){:root{color-scheme:light;--panel:white;--text:#162637;--control:#eef3fa;--accent:#175799;--ring:#00468c}}
@media(prefers-color-scheme:dark){:root{color-scheme:dark}}
@media(prefers-reduced-motion:reduce){*{transition:none}}
@media(prefers-contrast:more){:root{--border:var(--text)}}
@media(forced-colors:active){:root{--ring:Highlight;--accent:Highlight}}
)EM" << em_style << "</style></head><body>" << em_panel
         << R"EM(<script type="application/json" id="em-data">)EM";
    // A board name or a port label can contain a closing script tag.
    for (const char c : json) {
        if (c == '<') html << "\\u003c";
        else html << c;
    }
    html << "</script><script>" << em_script
         << "emViewer(JSON.parse(document.getElementById('em-data').textContent));</script></body></html>\n";
    return html.str();
}

}  // namespace detail

}  // namespace kr
