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

// Atomic file write: creates a uniquely named sibling temp file exclusively, writes and closes
// it, then atomically renames it over `target`. Removes the temp file if writing or renaming
// fails, leaving any existing `target` untouched.
bool write_file_atomic(const std::filesystem::path& target, std::string_view content, std::string* error = nullptr);

// Lexicographic quality score for best-so-far checkpoint selection:
// fewer violations -> more connections routed -> fewer vias -> shorter total track length (1 um quantum).
struct CheckpointScore {
    int violations = std::numeric_limits<int>::max();
    int routed = 0;
    int vias = std::numeric_limits<int>::max();
    double track_mm = std::numeric_limits<double>::infinity();
    bool valid = false;
};

// Returns true iff `candidate` strictly improves upon `best`.
bool checkpoint_better(const CheckpointScore& candidate, const CheckpointScore& best);

// Compute a CheckpointScore from a RouteResult and its verified violation count.
CheckpointScore score_route_result(const RouteResult& res, int violations);

// Thread-safe best-so-far checkpoint writer. Atomically writes `<output>` only when a new
// candidate strictly improves upon the best score recorded so far.
class CheckpointWriter {
public:
    CheckpointWriter(const Board& board, std::filesystem::path output_path, std::string session_name,
                     std::string base_design, std::function<void(const std::string&)> log = nullptr);

    // Evaluate `res` at `score`. If strictly better than best so far, atomically write `.ses`
    // to `output_path` and return true; otherwise leave `output_path` untouched and return false.
    bool consider(const RouteResult& res, const CheckpointScore& score, const std::string& stage, int pass = 0);

    int writes() const;
    bool has_best() const;
    CheckpointScore best_score() const;
    std::string best_stage() const;
    std::optional<RouteResult> best_result() const;

private:
    const Board& board_;
    std::filesystem::path output_path_;
    std::string session_name_;
    std::string base_design_;
    std::function<void(const std::string&)> log_;

    mutable std::mutex mu_;
    CheckpointScore best_score_{};
    std::string best_stage_;
    std::optional<RouteResult> best_result_;
    int writes_ = 0;
};

// Async-signal-safe graceful stop interface.
// First signal (count == 1): cooperative stop requested so routing finishes the current safe
// boundary and flushes the best board found so far. Second signal (count >= 2): immediate exit.
bool stop_requested();
int stop_signal_count();
void request_stop();
void reset_stop_state();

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

// Background watchdog that emits periodic diagnostic lines whenever a routing stage runs
// longer than `interval_s` seconds (0 disables completely with no thread started).
class ProgressWatchdog {
public:
    ProgressWatchdog(double interval_s, std::function<void(const std::string&)> sink);
    ~ProgressWatchdog();
    ProgressWatchdog(const ProgressWatchdog&) = delete;
    ProgressWatchdog& operator=(const ProgressWatchdog&) = delete;

    void enter_stage(std::string stage, int pass = 0);
    void record_commit(std::string net_name, int routed_conns, int total_conns);
    void stop();
    int emissions() const;

private:
    void run_loop();

    double interval_s_ = 0.0;
    std::function<void(const std::string&)> sink_;
    std::chrono::steady_clock::time_point run_start_{};

    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool stopped_ = false;
    std::string stage_ = "setup";
    int pass_ = 0;
    std::string last_net_;
    int last_routed_ = 0;
    int total_connections_ = 0;
    std::chrono::steady_clock::time_point stage_start_{};
    std::chrono::steady_clock::time_point next_fire_{};
    uint64_t stage_gen_ = 0;
    int emissions_ = 0;
    std::thread worker_;
};

}  // namespace kr
