// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the search contract of plan item 207 (decision 46). The result of a search depends on
// the board, the arguments and one tie rule. It does not depend on the order of expansion.
//
// Costs are integers: kUnitsPerCell units for one straight step. A cell has one label: its cost,
// its direction and the cell before it. The label is the best offer from the cells before it, each
// with its own final label. The bend cost and the via spacing read the label of the cell before,
// so an offer from a label that is not final can be wrong. Each step costs one unit or more, so
// the labels are defined one after another in the order of cost, and there is one solution.
//
// The search expands cells in the order of (bound, cost). The bound is consistent: along a step
// it falls by no more than the price of the step. Then each label is final when its cell is
// expanded. The order of cells with an equal bound and an equal cost has no effect, and each
// consistent bound gives the same path.
//
// The limits are integers too. A limit on expansions becomes a limit on cost (cost_limit), and a
// search is charged to a budget by the length of its path (path_charge), not by the cells it
// expanded.

#include <algorithm>
#include <cstdint>
#include <limits>

#include "kr/router.hpp"

namespace kr::detail {

// 128 units: a diagonal step is 181 units, which is 0.01% less than the square root of 2.
inline constexpr uint32_t kUnitsPerCell = 128;
inline constexpr uint32_t kDiagUnits = 181;
inline constexpr uint32_t kNoCost = std::numeric_limits<uint32_t>::max();
// The largest price of one cell, in cells. The present-sharing factor grows to 1e9. Without a
// limit, one shared cell would fill the 32-bit cost.
inline constexpr float kMaxCellCost = 16384.0f;

// The price of one step or via, in units: the nearest integer, and at least 1.
inline uint32_t cost_units(float cells) {
    const float u = cells * static_cast<float>(kUnitsPerCell) + 0.5f;
    if (!(u < 4.0e9f)) return kNoCost;
    return u < 1.0f ? 1u : static_cast<uint32_t>(u);
}

// a + b, or kNoCost when the sum does not fit.
inline uint32_t add_cost(uint32_t a, uint32_t b) {
    const uint64_t s = static_cast<uint64_t>(a) + b;
    return s >= kNoCost ? kNoCost : static_cast<uint32_t>(s);
}

// Exact integer octile distance, in units, from (x, y) to the box [x0..x1] x [y0..y1].
// Saturated at kNoCost - 1 so it never equals kNoCost (unreachable) and never overflows 32 bits.
// A straight step changes it by at most kUnitsPerCell and a diagonal step by at most kDiagUnits.
inline uint32_t box_octile_units(int x, int y, int x0, int y0, int x1, int y1) {
    const uint64_t dx = static_cast<uint64_t>(x < x0 ? static_cast<int64_t>(x0) - x
                                                     : (x > x1 ? static_cast<int64_t>(x) - x1 : 0));
    const uint64_t dy = static_cast<uint64_t>(y < y0 ? static_cast<int64_t>(y0) - y
                                                     : (y > y1 ? static_cast<int64_t>(y) - y1 : 0));
    const uint64_t mn = dx < dy ? dx : dy;
    const uint64_t mx = dx < dy ? dy : dx;
    const uint64_t straight = mx - mn;
    constexpr uint64_t kMaxUnits = static_cast<uint64_t>(kNoCost - 1);
    if (straight > kMaxUnits / kUnitsPerCell || mn > kMaxUnits / kDiagUnits) return kNoCost - 1;
    const uint64_t h = straight * kUnitsPerCell + mn * kDiagUnits;
    return h >= kMaxUnits ? (kNoCost - 1) : static_cast<uint32_t>(h);
}

// Clamp step units so that ch <= cd, cv <= cd, and cd <= ch + cv hold for every 8-way step.
inline void clamp_aniso_units(uint32_t& ch, uint32_t& cv, uint32_t& cd) {
    cd = std::min(cd, add_cost(ch, cv));
    ch = std::min(ch, cd);
    cv = std::min(cv, cd);
}

// Exact integer anisotropic octile distance, in units, from (x, y) to [x0..x1] x [y0..y1].
// Callers must pass step units normalized by clamp_aniso_units(ch, cv, cd).
// Saturated at kNoCost - 1 so it never equals kNoCost and never overflows 32 bits.
inline uint32_t aniso_box_octile_units(int x, int y, int x0, int y0, int x1, int y1, uint32_t ch, uint32_t cv,
                                       uint32_t cd) {
    const uint64_t dx = static_cast<uint64_t>(x < x0 ? static_cast<int64_t>(x0) - x
                                                     : (x > x1 ? static_cast<int64_t>(x) - x1 : 0));
    const uint64_t dy = static_cast<uint64_t>(y < y0 ? static_cast<int64_t>(y0) - y
                                                     : (y > y1 ? static_cast<int64_t>(y) - y1 : 0));
    const bool x_long = dx >= dy;
    const uint64_t straight = x_long ? (dx - dy) : (dy - dx);
    const uint64_t diag = x_long ? dy : dx;
    const uint64_t s_unit = x_long ? ch : cv;
    constexpr uint64_t kMaxUnits = static_cast<uint64_t>(kNoCost - 1);
    if ((s_unit > 0 && straight > kMaxUnits / s_unit) || (cd > 0 && diag > kMaxUnits / cd)) return kNoCost - 1;
    const uint64_t h = straight * s_unit + diag * cd;
    return h >= kMaxUnits ? (kNoCost - 1) : static_cast<uint32_t>(h);
}

// Exact integer Chebyshev distance, in units, from (x, y) to [x0..x1] x [y0..y1].
// Saturated at kNoCost - 1 so it never equals kNoCost and never overflows 32 bits.
inline uint32_t box_chebyshev_units(int x, int y, int x0, int y0, int x1, int y1, uint32_t unit_cost) {
    const uint64_t dx = static_cast<uint64_t>(x < x0 ? static_cast<int64_t>(x0) - x
                                                     : (x > x1 ? static_cast<int64_t>(x) - x1 : 0));
    const uint64_t dy = static_cast<uint64_t>(y < y0 ? static_cast<int64_t>(y0) - y
                                                     : (y > y1 ? static_cast<int64_t>(y) - y1 : 0));
    const uint64_t mx = dx > dy ? dx : dy;
    constexpr uint64_t kMaxUnits = static_cast<uint64_t>(kNoCost - 1);
    if (unit_cost == 0) return 0u;
    if (mx > kMaxUnits / unit_cost) return kNoCost - 1;
    const uint64_t h = mx * unit_cost;
    return h >= kMaxUnits ? (kNoCost - 1) : static_cast<uint32_t>(h);
}

// Lower bound, in units, for a cell that backward A* did not settle before stopping at key
// `stop_f`. Saturated at kNoCost - 1 so an early stop never marks a cell unreachable.
inline uint32_t unsettled_bound_units(uint32_t stop_f, uint32_t octile) {
    if (stop_f <= octile) return 0u;
    const uint32_t diff = stop_f - octile;
    return diff >= kNoCost ? (kNoCost - 1) : diff;
}

// Whether an offer replaces the label that has the same cost. A start cell (parent -1) keeps its
// label. Index: the smaller cell index before it. Straight: first the offer without a bend.
inline bool tie_wins(SearchContract rule, int parent, bool straight, int old_parent, bool old_straight) {
    if (old_parent < 0) return false;
    if (rule == SearchContract::Straight && straight != old_straight) return straight;
    return parent < old_parent;
}

// The charge of a search that found a path of `length` cells: the path, and a square with a side of
// half that length. The price of the path has no effect. One shared cell can cost as much as 1000
// cells, but it does not make the search visit more of the board. The charge is not more than
// `most`, the number of cells in the window: a search expands each cell one time.
inline long long path_charge(long long length, long long most) {
    return std::min(most, length + length * length / 4);
}

// The cells for a path of cost `cost`, when `base` is the distance to the target: the cost and the
// square of the detour, in cells. It is not more than `most`. Only a limit (cost_limit) and the
// coarse corridor search use it.
inline long long search_charge(uint32_t cost, uint32_t base, long long most) {
    const long long detour = cost > base ? (cost - base) / kUnitsPerCell : 0;
    return std::min(most, static_cast<long long>(cost) / kUnitsPerCell + 1 + detour * detour);
}

// The largest cost whose charge is not more than `charge`. At least `base`: a limit never stops a
// search before a direct path.
inline uint32_t cost_limit(long long charge, uint32_t base, long long most) {
    uint32_t lo = base, hi = kNoCost - 1;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo + 1) / 2;
        if (search_charge(mid, base, most) <= charge) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

}  // namespace kr::detail
