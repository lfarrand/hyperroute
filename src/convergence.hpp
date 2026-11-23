// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the pure parts of plan item 28's convergence experiments (ConvergenceOptions; see
// GridRouter::negotiate and GridRouter::via_check). Kept here, free of the router's state, so
// that their edge cases are unit-tested directly.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace kr::detail {

// The history added to each conflicting vertex after a negotiation pass.
//   hist_increment  RouterOptions::hist_increment, the step of a plain run
//   doubled         two_phase, once conflicts have stopped falling: the step is doubled
//   decay           history_decay: the step is scaled by 8 / (pass * sqrt(vertices)), and is at
//                   most 4 times what it would be without the scaling
//   pass            the pass just finished, counted from 1
//   vertices        the conflicting vertices that pass left, over all nets
// The two experiments compose: decay scales the step two_phase has doubled.
inline float history_step(double hist_increment, bool doubled, bool decay, int pass, long long vertices) {
    const double base = doubled ? 2.0 * hist_increment : hist_increment;
    if (!decay || vertices <= 0 || pass < 1) return static_cast<float>(base);
    const double scaled = base * 8.0 / (static_cast<double>(pass) * std::sqrt(static_cast<double>(vertices)));
    return std::min(static_cast<float>(4.0 * base), static_cast<float>(scaled));
}

// The most nets any cell of a via's disk holds, on any layer, read from a per-node count map
// (layer-major: l * layer_cells + y * nx + x). `site_nz` holds, per (x, y), how many layers have
// a count above 0 there: a site with none is skipped. `spans` are the disk's rows (dy, dx0,
// dx1), clipped to the grid here. ConvergenceOptions::soft_margin prices a via by this, so
// that a via through N nets' margins costs N times one, as a track does.
template <class Span>
int disk_max_count(const uint16_t* count, const uint16_t* site_nz, const Span* spans, std::size_t nspans, int nl,
                   int nx, int ny, std::size_t layer_cells, int x, int y) {
    int best = 0;
    for (std::size_t s = 0; s < nspans; ++s) {
        const int yy = y + spans[s].dy;
        if (yy < 0 || yy >= ny) continue;
        const int x0 = std::max(0, x + spans[s].dx0), x1 = std::min(nx - 1, x + spans[s].dx1);
        const std::size_t row = static_cast<std::size_t>(yy) * static_cast<std::size_t>(nx);
        for (int xx = x0; xx <= x1; ++xx) {
            const std::size_t c = row + static_cast<std::size_t>(xx);
            if (site_nz[c] == 0) continue;
            for (int l = 0; l < nl; ++l)
                best = std::max(best, static_cast<int>(count[static_cast<std::size_t>(l) * layer_cells + c]));
        }
    }
    return best;
}

}  // namespace kr::detail
