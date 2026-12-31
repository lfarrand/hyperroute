// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/live_process_rules.hpp"
#include "kr/local_clearance.hpp"
#include "kr/pns_shove.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {

enum class DenseGesture { Single, ViaCascade, Pair, Blocked, Gloss, Retrace, Cancel, Undo };
enum class DenseDispatch { Sequential, Burst };
enum class DenseOutcome { Applied, Blocked, Cancelled, Undone, Budget, Invalid };

// Mouse-down in board um, followed by a relative drag and release or cancel.
struct DenseEvent {
    DenseGesture gesture{};
    Vec2 down_um{}, delta_um{};
};

struct DenseWork {
    std::size_t exact_queries = 0, iterations = 0, pushed_segments = 0, gloss_adjustments = 0;
    std::size_t clearance_pairs = 0, process_pairs = 0;
    bool operator==(const DenseWork&) const = default;
};

struct DenseBudget {
    DenseWork per_event{3'000'000, 256, 128, 8, 4'000'000, 8'000'000};
};

struct DenseSample {
    DenseGesture gesture{};
    DenseOutcome outcome = DenseOutcome::Invalid;
    std::optional<PnsBlocker> blocker;
    DenseWork work;
    std::size_t moved_tracks = 0, moved_vias = 0;
    Vec2 applied_um{};
    std::uint64_t revision = 0;
    ClearanceFallback clearance_fallback = ClearanceFallback::none;
    ProcessFallback process_fallback = ProcessFallback::none;
    std::size_t full_clearance_pairs = 0, full_process_pairs = 0, connected_nets = 0;
    std::size_t violations = 0, stale_frames = 0;
    bool marker_parity = false;
    std::string copper_sha256;
    std::string board_bytes;  // Complete settled native board for independent DRC and byte replay.
    // Descriptive only. Frame means editor draw list ready, not GPU scan-out.
    // All timestamps include time waiting in the input queue. The exhaustive
    // oracle is outside marker latency and inside total latency.
    double queue_ms = 0, frame_ms = 0, markers_ms = 0, total_ms = 0;
};

struct DenseReplay {
    std::string fixture_sha256, events_sha256, project_bytes, fixture_bytes;
    std::vector<DenseSample> samples;
    Board board;
    bool verified = false;
};

Board dense_shove_board();
std::vector<DenseEvent> dense_shove_events();
// Replay starts from a fresh fixture. Every settled state, including rollback,
// is checked. A rejected candidate can never advance the board or undo stack.
// Burst queues the whole trace at mouse-down, including time spent waiting
// for prior events and their certificates. Sequential admits one input at a time.
DenseReplay replay_dense_shove(std::span<const DenseEvent> events, DenseBudget budget = {},
                               DenseDispatch dispatch = DenseDispatch::Sequential);

struct DenseDistribution {
    double min_ms, p50_ms, p95_ms, p99_ms, max_ms, spread;
};

struct DenseLatency {
    DenseGesture gesture;
    DenseDistribution queue, frame, markers, total;
};

// Group raw samples by gesture, omitting warm-up at the call site.
std::vector<DenseLatency> dense_latency(std::span<const DenseSample> samples);

// Freeze this threshold from repeated baseline runs *before* collecting a
// candidate. Apply separately to frame and marker latencies on an exclusive PC.
// A shared Linux run is descriptive only and never changes routing decisions.
struct DenseLatencyGate {
    double baseline_max_ms, p95_limit_ms;
    bool regression(const DenseDistribution& candidate) const;
};
DenseLatencyGate dense_latency_gate(std::span<const double> baseline_ms);

}  // namespace kr
