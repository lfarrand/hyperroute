// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/router.hpp"

#include <map>
#include <string>
#include <vector>

namespace kr {

struct ReturnReference {
    int layer = -1;
    int net = -1;
};

struct ReturnViaOptions {
    bool enabled = false;
    // Select one adjacent reference for each signal layer. Use Board indices.
    std::map<int, ReturnReference> references;
    double radius_um = 2500;
    double pitch_um = 250;  // Use at most 64 steps from the centre.
    double missing_via_cost = 1;
    double plane_gap_cost = 1;
};

// Use these costs for a proposed signal step. A missing reference also has a cost.
double return_via_cost(const Board& board, const RouteResult& route, Vec2 at, int from, int to,
                       const ReturnViaOptions& options);
double plane_gap_cost(const Board& board, int layer, Vec2 a, Vec2 b, const ReturnViaOptions& options);

struct ReturnFinding {
    enum class Kind { Transition, PlaneGap };
    Kind kind;
    Vec2 start, end;
    int from_layer, to_layer;
    std::string cause;
};

struct ReturnViaReport {
    int vias_added = 0;
    int detours = 0;
    std::vector<ReturnFinding> remaining;
};

// Repair one signal net. The reference polygons must describe the available plane copper.
// Keep fixed tracks. Report a gap on a fixed track if the track cannot move.
ReturnViaReport repair_return_vias(const Board& board, RouteResult& route, int signal_net,
                                   const RouterOptions& rules, const ReturnViaOptions& options = {});

}  // namespace kr
