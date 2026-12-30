// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kr {

// Integer nm, KiCad screen coordinates. Clearances include the caller's margins.
// A capsule models a track, round pad, slot or drill. Use a closed filled outline
// for polygonal pads/keepouts/cutouts. Layer bounds are inclusive.
// Supply both the copper and the hole of a drilled pad or via.
struct CrossoverObstacle {
    int first_layer, last_layer;
    std::vector<exact::Point> outline;
    std::int64_t radius_nm = 0;
    std::int64_t clearance_nm = 0;
    bool drill = false;
    bool via = false; // via copper, as distinct from its drill
};

struct CrossoverLeg {
    std::string net;
    std::vector<exact::Point> before, after; // meet at the via
    double length_nm = 0, uncoupled_nm = 0;
    bool operator==(const CrossoverLeg&) const = default;
};

struct StaggeredCrossover {
    CrossoverLeg p, n;
    exact::Point via_p, via_n;
    int from_layer, to_layer, direction, side_out;
    std::int64_t via_diameter_nm, drill_nm;
    double skew_nm, uncoupled_nm, cost_nm;
    int via_count = 2;
    bool operator==(const StaggeredCrossover&) const = default;
};

struct StaggeredCrossoverRequest {
    bool enabled = false;
    std::string net_p, net_n;
    exact::Point start_p;
    int direction = 0, side_in = 1; // cardinal indices 0,2,4,6. 1 = P left
    int from_layer = 0, to_layer = 1;
    std::vector<std::pair<int, int>> permitted_spans; // directed, resolved by stackup rules
    std::vector<std::int64_t> layer_z_nm; // empty omits barrel length
    std::int64_t width_nm = 0, gap_nm = 0, via_diameter_nm = 0, drill_nm = 0;
    std::int64_t via_track_nm = 0, via_via_nm = 0, hole_copper_nm = 0, hole_hole_nm = 0;
    std::int64_t lead_nm = 0, guard_nm = 0; // coupled lead at each end, straight either side of X
    std::int64_t flare_p_nm = 0, flare_n_nm = 0; // outward 45 degree via offsets
    std::int64_t edge_clearance_nm = 0;
    std::vector<exact::Point> board_outline;
    std::vector<CrossoverObstacle> obstacles;
    bool require_return = false;
    // Host can check the complete swept transition and both stitching locations.
    std::function<bool(const StaggeredCrossover&)> return_supported;
    std::int64_t prior_signed_skew_nm = 0;
    std::optional<std::int64_t> max_skew_nm, max_uncoupled_nm;
    std::int64_t via_cost_nm = 0;
};

// Try both via orders. No partial edits or result on refusal.
std::optional<StaggeredCrossover> plan_staggered_crossover(const StaggeredCrossoverRequest& request);

}  // namespace kr
