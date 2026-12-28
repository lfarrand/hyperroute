// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/router.hpp"

#include <string>
#include <vector>

namespace kr {

// Item 279. The caller selects the two open ends, even on a multipad net.
// The Cartesian product of the supplied axes and the two pad coordinates
// defines the search window. All positions use board micrometres, Y up.
struct ConflictPathGrid {
    int source_pad, target_pad;  // Board::pads indices
    std::vector<double> x_um, y_um;
};

struct PreviewVertex {
    Vec2 position;
    int layer;
};

enum class PreviewConflict { Clearance, Short, Keepout, Hole, Edge };

struct ConflictMarker {
    Vec2 position;  // on the proposed centreline, or at the via centre
    int layer;
    PreviewConflict kind;
    std::string object;  // pin, named keepout, or copper identity
    int net;             // -1 for an unowned obstacle
    std::string id;      // disambiguates repeated pin and keepout names
};

struct ConflictPathPreview {
    // Consecutive vertices on different layers denote one through via.
    // No writable copper types or output handles belong to the overlay.
    std::vector<PreviewVertex> path;
    std::vector<ConflictMarker> markers;
};

// Minimum verifier findings added to existing copper, then shortest length,
// fewest steps and node order. Each straight run is one verifier segment.
// Uses horizontal, vertical and 45 degree runs on signal layers. An empty
// path means the terminals cannot connect on this grid. Throws invalid_argument
// for bad terminals or rules outside the straight-track, through-via model
// (custom DRU, hard keep-away, Kelvin, sense, mask claims or escalated floors),
// and logic_error if the independent whole-path count differs.
ConflictPathPreview preview_conflict_path(const Board& board, const RouteResult& routed,
                                          const ConflictPathGrid& grid, const RouterOptions& options = {});

}  // namespace kr
