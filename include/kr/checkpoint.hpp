// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room best-so-far checkpoint writer, async-signal-safe graceful stop guard,
// and long-pass progress watchdog (plan item 86 / Step P6).

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr {

// Sync a directory to persistent storage (POSIX open + fsync; Windows validates directory exists).
// Returns false and populates `error` on failure.
bool sync_directory(const std::filesystem::path& dir, std::string* error = nullptr);

// Atomic file write: creates a uniquely named sibling temp file exclusively, writes and closes
// it, and atomically renames it over `target`. When `durable_sync` is true (default, used for
// checkpoints and stop-signal flushes), also fsyncs/_commits the file and syncs the parent
// directory on POSIX. Removes the temp file on pre-rename failure, leaving any existing `target`
// untouched (`*target_replaced == false`). If rename succeeded but parent directory sync failed,
// returns false with `*target_replaced == true` and an explicit error.
bool write_file_atomic(const std::filesystem::path& target, std::string_view content, std::string* error = nullptr,
                       bool* target_replaced = nullptr, bool durable_sync = true);

// Lexicographic quality score for best-so-far checkpoint selection:
// fewer violations -> more connections routed -> fewer vias -> shorter total track length (1 um quantum).
struct CheckpointScore {
    int violations = std::numeric_limits<int>::max();
    int routed = 0;
    int vias = std::numeric_limits<int>::max();
    double track_mm = std::numeric_limits<double>::infinity();
    bool valid = false;
    bool finalized = false;
};

// Returns true iff `candidate` strictly improves upon `best`.
bool checkpoint_better(const CheckpointScore& candidate, const CheckpointScore& best);

// Compute a CheckpointScore from a RouteResult and its verified violation count.
CheckpointScore score_route_result(const RouteResult& res, int violations, bool finalized = false);

// Strip the minimal deterministic set of conflicting routed nets from `snap` (matching the
// router's verifier rollback) so intermediate negotiation checkpoints can persist clean
// partial routing progress rather than being blocked by an empty 0-violation baseline.
// Returns the number of remaining violations (0 when all routed conflicts are removed).
int strip_conflicting_nets_for_checkpoint(const Board& board, RouteResult& snap, const RouterOptions& opt);

// Thread-safe best-so-far checkpoint tracker and optional atomic disk writer.
// When `write_to_disk` is true, atomically writes `<output>` only when a new candidate strictly
// improves upon the best score recorded so far. When `write_to_disk` is false, retains the best
// candidate purely in memory (zero disk I/O) for graceful-stop / best-of-run flushing.
class CheckpointWriter {
public:
    CheckpointWriter(const Board& board, std::filesystem::path output_path, std::string session_name,
                     std::string base_design, std::function<void(const std::string&)> info_log = nullptr,
                     std::function<void(const std::string&)> error_log = nullptr, bool write_to_disk = true);

    // Evaluate `res` at `score`. If strictly better than best so far, update the retained best
    // (and atomically write `.ses` to `output_path` when `write_to_disk` is true) and return true;
    // otherwise leave `output_path` untouched and return false.
    bool consider(const RouteResult& res, const CheckpointScore& score, const std::string& stage, int pass = 0);

    // Clear all retained best-so-far and finalized candidates (e.g. when a driver-level
    // rollback discards an unsafe auto-plane attempt so earlier snapshots cannot be restored).
    // If this writer previously wrote a checkpoint file to `output_path`, also removes that
    // on-disk checkpoint so a crash during fallback cannot recover the rejected session.
    void invalidate();

    int writes() const;
    bool has_best() const;
    CheckpointScore best_score() const;
    std::string best_stage() const;
    std::optional<RouteResult> best_result() const;

    bool has_best_finalized() const;
    CheckpointScore best_finalized_score() const;
    std::string best_finalized_stage() const;
    std::optional<RouteResult> best_finalized_result() const;

private:
    const Board& board_;
    std::filesystem::path output_path_;
    std::string session_name_;
    std::string base_design_;
    std::function<void(const std::string&)> info_log_;
    std::function<void(const std::string&)> error_log_;
    bool write_to_disk_ = true;
    bool owns_output_file_ = false;

    mutable std::mutex mu_;
    CheckpointScore best_score_{};
    std::string best_stage_;
    std::optional<RouteResult> best_result_;
    CheckpointScore best_finalized_score_{};
    std::string best_finalized_stage_;
    std::optional<RouteResult> best_finalized_result_;
    int writes_ = 0;
};

// Async-signal-safe graceful stop interface.
// First signal (count == 1): cooperative stop requested so routing finishes the current safe
// boundary and flushes the best board found so far. Second signal (count >= 2): immediate exit.
bool stop_requested();
int stop_signal_count();
void request_stop();
void reset_stop_state();

// Signal to any waiting OS shutdown handler (Windows CTRL_CLOSE_EVENT / CTRL_SHUTDOWN_EVENT)
// that the routing thread has finished flushing its output and the process may exit.
void notify_stop_flushed();

// RAII signal handler installer (SIGINT/SIGTERM on POSIX; SIGINT/SIGTERM/SIGBREAK +
// SetConsoleCtrlHandler on Windows). Nestable and safe across repeated in-process CLI runs:
// restores previous OS handlers and resets the stop flag when the outermost guard exits.
class ScopedSignalStop {
public:
    ScopedSignalStop();
    ~ScopedSignalStop();
    ScopedSignalStop(const ScopedSignalStop&) = delete;
    ScopedSignalStop& operator=(const ScopedSignalStop&) = delete;
};

// Snapshot formatted by the long-pass progress watchdog.
struct WatchdogSnapshot {
    std::string stage;
    int pass = 0;
    double stage_elapsed_s = 0.0;
    double total_elapsed_s = 0.0;
    std::string last_net;
    int last_routed = 0;
    int total_connections = 0;
};

std::string format_watchdog_line(const WatchdogSnapshot& snap);

// Watchdog that emits periodic diagnostic lines whenever a routing stage runs longer than
// `interval_s` seconds (0 disables completely with no thread started). Supports both a
// background timer thread (`start_thread = true`) and deterministic clock-injected polling via
// `poll_at(now)` (`start_thread = false`) for unit testing without wall-clock races.
class ProgressWatchdog {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    ProgressWatchdog(double interval_s, std::function<void(const std::string&)> sink, bool start_thread = true,
                     TimePoint start_time = Clock::now(), std::string initial_stage = "setup", int initial_pass = 0);
    ~ProgressWatchdog();
    ProgressWatchdog(const ProgressWatchdog&) = delete;
    ProgressWatchdog& operator=(const ProgressWatchdog&) = delete;

    void enter_stage(std::string stage, int pass = 0, TimePoint now = Clock::now());
    void record_commit(std::string net_name, int routed_conns, int total_conns);

    // Deterministic step: if `now >= next_fire_` and watchdog is active, advances `next_fire_`,
    // increments `emissions_`, invokes `sink_` with the formatted line, and returns true.
    bool poll_at(TimePoint now);

    void stop();
    int emissions() const;

private:
    static Clock::duration clamp_interval(double interval_s);
    void run_loop();

    double interval_s_ = 0.0;
    Clock::duration interval_{};
    std::function<void(const std::string&)> sink_;
    TimePoint run_start_{};

    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool stopped_ = false;
    std::string stage_ = "setup";
    int pass_ = 0;
    std::string last_net_;
    int last_routed_ = 0;
    int total_connections_ = 0;
    TimePoint stage_start_{};
    TimePoint next_fire_{};
    uint64_t stage_gen_ = 0;
    int emissions_ = 0;
    std::thread worker_;
};

}  // namespace kr
