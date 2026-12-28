// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "kr/router.hpp"

namespace kr {

// All lengths are in micrometres. The pad and net numbers refer to the input board.
struct EscapeDemand {
    int pad;
    int source;
    int target;
    double reach;
    int track_cells = 1;
};

// Supply one hard limit for each decoupling or termination pin pair.
struct EscapePinLimit {
    int pad;
    int anchor;
    double maximum;
};

struct EscapeGrid {
    double pitch = 800;
    int cells_per_side = 4;
    std::vector<EscapeDemand> demands;
    std::vector<EscapePinLimit> limits;
};

struct EscapeShortage {
    int tracks = 0;
    int pad_allowance = 0;
    int distinct_sites = 0;
    bool operator==(const EscapeShortage&) const = default;
};

struct EscapeLayer {
    int free_cells = 0;
    int track_cells = 0;
    int pads_that_need_vias = 0;
    bool operator==(const EscapeLayer&) const = default;
};

struct EscapeTile {
    std::vector<EscapeLayer> layers;
    int distinct_sites = 0;
    std::vector<int> blocked_pads;
    EscapeShortage shortage;
    bool operator==(const EscapeTile&) const = default;
};

struct EscapeCandidate {
    std::string name;
    EscapeShortage predicted;
    int measured_access = 0;
    int connections_routed = 0;
    int violations = 0;
    int vias = 0;
    double length_um = 0;
    double maximum_pin_distance_um = 0;
    std::vector<int> blocked_pads;
    std::vector<int> routed_by_group;
    std::vector<int> blocked_groups;   // Nets with a pad that cannot reach the target layer.
    std::vector<int> unrouted_groups;  // Nets with an open connection.
    std::vector<int> missed_access;    // Pad numbers. The router found access.
    std::vector<int> false_access;     // Pad numbers. Only the estimate found access.

    // Compare only placements of the same board with the same demands and settings.
    bool gains_without_loss(const EscapeCandidate& base) const;
};

// Use a fresh board before routing. Supply fixed holes and rule areas in board coordinates.
// Move only surface parts without separate fixed geometry in Board::pad_clearances.
class EscapeSiteDensity {
public:
    EscapeSiteDensity(Board board, EscapeGrid grid, const RouterOptions& options);
    ~EscapeSiteDensity();

    const Board& board() const;
    const std::vector<EscapeTile>& tiles() const;
    EscapeShortage shortage() const;
    // Translate all pads of one part. Reject an invalid move before any change.
    bool move(const std::string& ref, Vec2 delta);
    std::size_t updated_tiles() const;

    // Run the same router once for all three estimates. Keep the placement unchanged.
    EscapeCandidate evaluate(std::string name, RouteResult* routes = nullptr) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace kr
