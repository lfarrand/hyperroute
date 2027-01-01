// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Embedded local live browser routing viewer (plan item 85, Step P5).
//
// Zero external dependencies. Binds strictly to 127.0.0.1 (loopback only) on a
// single lightweight background thread and serves:
//   - GET /          : self-contained single-page HTML5 Canvas UI
//   - GET /api/state : current board geometry, routed copper, airlines, pass metrics, logs
//     With ?board=<board_revision>&since=<revision>, omit known geometry. Return 204 for no change.
//   - GET /api/scene : optional finished board, with the same token check as Stop
//   - POST /api/stop : authenticated with a per-run CSRF token and loopback Host/Origin checks;
//                      sets an atomic stop flag checked cleanly at deterministic pass boundaries
//
// Determinism invariant: routing only pushes read-only snapshots at pass/phase boundaries and
// polls stop_requested(). When Stop is never triggered, routing expansions and .ses output are
// 100% byte-identical with or without --live.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "kr/board.hpp"
#include "kr/live_stall_replay.hpp"

namespace kr {

struct KiCadPcb;
struct RouterOptions;

namespace detail {
// Share one clock across all route attempts and plan stages in a timed live job.
void configure_live_clock(RouterOptions& opt);
}  // namespace detail

struct LiveSegment {
    int net = -1;
    int layer = 0;
    double width_um = 0;
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

struct LiveVia {
    int net = -1;
    double x = 0, y = 0;
    double diameter_um = 0;
    int layer_from = -1;
    int layer_to = -1;
};

struct LiveAirline {
    int net = -1;
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

struct LivePartInfo {
    std::string ref;
    std::string value;
    std::string footprint;
    std::string mpn;
    std::string layer;
    bool dnp = false;
    bool exclude_from_bom = false;
    double x = 0.0;
    double y = 0.0;
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
};

struct LiveBoardDetails {
    bool has_thickness = false;
    double thickness_mm = 0.0;
    int footprint_count = 0;
    std::vector<LivePartInfo> parts;
};

struct LivePassMetric {
    std::string phase;
    int pass = 0;
    int connections_routed = 0;
    int connections_total = 0;
    int unrouted = 0;
    int nets_in_conflict = 0;
    int vias = 0;
    long long expansions = 0;
    double seconds = 0;
};

struct LiveSnapshot {
    std::string phase;
    int pass = 0;
    int connections_routed = 0;
    int connections_total = 0;
    int nets_in_conflict = 0;
    int vias = 0;
    long long expansions = 0;
    double seconds = 0;
    bool done = false;
    std::vector<LiveSegment> segments;
    std::vector<LiveVia> vias_list;
    std::vector<LiveAirline> airlines;
    std::vector<Plane> generated_planes;
};

class LiveViewServer {
public:
    static constexpr int kDefaultPort = 0;  // 0 = OS-assigned ephemeral loopback port
    static constexpr int kDefaultClientTimeoutMs = 2000;

    LiveViewServer();
    // Supply a clock for the absolute client deadlines in loopback tests.
    using ClientClock = std::function<std::chrono::steady_clock::time_point()>;
    explicit LiveViewServer(ClientClock clock);
    ~LiveViewServer();
    LiveViewServer(const LiveViewServer&) = delete;
    LiveViewServer& operator=(const LiveViewServer&) = delete;

    // Initialize static board geometry and bind strictly to 127.0.0.1:<port>
    // (port == 0 assigns an ephemeral OS port). Returns false on error.
    bool start(const Board& board, int port = kDefaultPort, std::string* error_out = nullptr,
               const KiCadPcb* native = nullptr);

    // Stop the background server thread and close the listening socket (idempotent).
    void stop();

    // If a browser client recently polled the viewer (within active_client_window_ms),
    // wait up to max_wait_ms for the final `done` snapshot to be fetched once before shutdown.
    // Returns immediately (0 ms) when no client has polled or delivery already happened.
    bool wait_for_final_delivery(int max_wait_ms = 600, int active_client_window_ms = 5000);

    // Override the per-connection absolute I/O deadline in milliseconds (primarily for tests).
    void set_client_timeout_ms(int timeout_ms);

    bool running() const;
    int port() const;
    std::string url() const;
    std::string stop_token() const;

    // Thread-safe state publication from the routing thread at pass/phase boundaries.
    void publish(const LiveSnapshot& snapshot);
    // Attach native KiCad board metadata (thickness, footprint count, BOM parts) for inspection.
    void set_board_details(LiveBoardDetails details);
    // The server caches the path-free GLB for all clients until the next start.
    void prepare_scene();
    void scene_error(std::string message);
    void publish_scene(std::string glb);
    void append_log(const std::string& line);
    void append_event(const RouteEvent& event);
    std::string events_after(std::int64_t seq) const;

    // Interactive stop flag (set by authenticated POST /api/stop or request_stop()).
    bool stop_requested() const { return stop_requested_.load(std::memory_order_acquire); }
    void request_stop();

    // JSON snapshot and embedded HTML page (also used by HTTP handlers and tests).
    std::string state_json() const;
    static std::string index_html(const std::string& stop_token = "", bool scene = false);

    // Parse and dispatch a single HTTP/1.x request string into a full HTTP/1.1 response.
    std::string handle_http_request(const std::string& raw_request);

private:
    void serve_loop();
    std::string dispatch_http_request(const std::string& raw_request, bool* served_done_state,
                                      std::shared_ptr<const std::string>* shared = nullptr);
    bool valid_loopback_host(const std::string& host) const;
    bool valid_loopback_origin(const std::string& origin) const;
    static std::string generate_token();
    std::string poll_state(const std::string& query, bool* served_done_state) const;
    static std::string build_static_json(const Board& board, const KiCadPcb* native);
    static std::string build_details_json(const Board& board, const LiveBoardDetails* details);
    static std::string build_dynamic_json(const LiveSnapshot& snap, const std::vector<LivePassMetric>& history);

    mutable std::mutex event_mu_;
    std::deque<std::pair<std::int64_t, std::string>> events_;
    std::size_t event_bytes_ = 0;
    mutable std::mutex mu_;
    std::condition_variable done_cv_;
    bool scene_pending_ = false;
    std::shared_ptr<const std::string> scene_response_;
    std::string scene_error_;
    std::uint64_t board_revision_ = 0, revision_ = 0;
    std::string static_json_;
    std::string details_json_;
    std::string dynamic_json_;
    double outline_width_mm_ = 0.0;
    double outline_height_mm_ = 0.0;
    int copper_layer_count_ = 0;
    std::vector<LivePassMetric> history_;
    std::vector<std::string> logs_;
    std::string stop_token_;

    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> stop_thread_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> done_published_{false};
    std::atomic<bool> done_delivered_{false};
    std::atomic<std::int64_t> last_client_poll_ms_{0};
    std::atomic<int> client_timeout_ms_{kDefaultClientTimeoutMs};
    const ClientClock client_now_;
    int bound_port_ = 0;
    std::intptr_t listen_fd_ = -1;
    std::thread worker_;
};

class LiveRecording {
public:
    explicit LiveRecording(std::ostream& out, LiveViewServer* viewer = nullptr);
    std::string finish();
    RouteEventQueue queue{4096};
private:
    bool complete_ = false;
    std::string error_;
    std::jthread worker_;
};

}  // namespace kr
