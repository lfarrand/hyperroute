// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <span>
#include "kr/exact_geometry.hpp"
#include "kr/router.hpp"

namespace kr::escape {

// Axis-aligned pad in nm. Half extents include the corner radius.
struct RoundRect {
    exact::Point centre;
    std::int64_t half_x, half_y, radius;
    double signed_distance_nm(exact::Point p) const;
    // Exact inclusive comparison for a round-ended track. Include the static
    // safety margin in clearance. Tangency at the required spacing is legal.
    bool stub_clear(exact::Point a, exact::Point b, std::int64_t track_radius, std::int64_t clearance) const;
};

// Pad indices from the final open list. Search the pad-to-pad box plus a
// halo of grid cells. Board and RouteResult retain HyperRoute's um units.
struct Gap {
    int from, to, layer;
};
struct RecoveryLimits {
    bool after_pull_tight = false;
    std::int64_t step_nm = 0;
    int halo = 2;
    int expansions = 10000;
    int shift_trials = 16;
    int shifts = 1;
};
struct RecoveryStats {
    int expansions = 0, trials = 0, shifts = 0, closed = 0;
    bool operator==(const RecoveryStats&) const = default;
};

// Accept only full net closures. Each gap can move at most one routed via.
// Supply public (unmargined) options. The two switches are independent.
RecoveryStats recover(const Board&, RouteResult&, const RouterOptions&, std::span<const Gap>, RecoveryLimits);

} // namespace kr::escape
