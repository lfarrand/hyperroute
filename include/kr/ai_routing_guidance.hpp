// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "kr/placer.hpp"

namespace kr {

// Offline --ai-guide contract. No inference runtime, board edits or changes to legality.
class AiRoutingGuidance {
public:
    struct Signal {
        std::optional<double> prediction;  // Tier 2 probability or normalized congestion.
        std::size_t demand = 0;            // Prior conflicts or competing paths through a cell.
    };
    struct Net {
        int net_id;
        Signal conflict;
    };
    struct Priority {
        int net_id;
        double score;
        bool operator==(const Priority&) const = default;
    };
    struct NetOrder {
        std::vector<Priority> order;
        std::size_t reordered_nets = 0;
        bool fallback_used = false;
    };
    struct PenaltyGrid {
        std::vector<double> multipliers;  // Input cell order. Scalar search costs only.
        std::vector<std::size_t> top_hotspot_cells;
        double max_penalty_multiplier = 1;
        bool fallback_used = false;
    };

    // Supply unique IDs in baseline order. Zero (or non-finite) alpha bypasses guidance.
    static NetOrder compute_guided_net_order(std::span<const Net> baseline, double alpha);
    static PenaltyGrid build_congestion_penalty_grid(std::span<const Signal> cells, double alpha,
                                                     std::size_t top_k = 10);

    // All indices refer to the unmodified PlacerBoard. Supply each ratsnest edge once.
    struct Pad {
        std::size_t part, pin;
    };
    struct Edge {
        Pad a, b;
    };
    struct DecouplingPair {
        Edge power, ground;  // Both run from capacitor to IC, on distinct nets.
    };
    struct Metrics {
        double hpwl_mm;
        std::int64_t crossings;
        double loop_distance_mm, loop_inductance_nh;
    };
    struct Pose {
        Vec2 pos_um;
        double angle_deg;
    };
    struct Change {
        std::size_t part;
        Pose before, after;
    };
    enum class Move { Rotate, Pull, Swap };
    struct GhostMove {
        Move kind;
        std::vector<Change> changes;  // Apply or undo together.
        Metrics before, after;
        double hpwl_delta_mm;  // All deltas are after minus before.
        std::int64_t crossing_delta;
        double loop_inductance_delta_nh;
        std::size_t undo_group_id;
    };

    struct PlacementProgress {
        std::atomic<bool> cancel{false};
        std::atomic<unsigned> checked{0};
        unsigned budget = 128;
    };

    // Independent alternatives against one snapshot. Invalid geometry or pad bindings
    // yield no cards. The caller must re-evaluate after accepting any one card.
    static std::vector<GhostMove> propose_placement_improvements(
        const PlacerBoard& board, std::span<const Edge> ratsnest,
        std::span<const DecouplingPair> pairs = {}, const PlacerOptions& options = {},
        PlacementProgress* progress = nullptr);
    static std::string to_json(std::span<const GhostMove> cards);
};

}  // namespace kr
