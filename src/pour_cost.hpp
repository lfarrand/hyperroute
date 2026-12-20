// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <vector>

#include "kr/geometry.hpp"

namespace kr {
struct Board;
struct KiCadPcb;

namespace detail {
// One fraction per copper layer. An empty result means that the board has no measurable area.
std::vector<double> pour_cover(const Board& board, const KiCadPcb* pcb = nullptr);

// Foreign-pour via-piercing cost for one via transition [layer_a, layer_b] at `pos_dsn_um`.
double pour_via_pierce_cost(const Board& board, int net_idx, Vec2 pos_dsn_um,
                            int layer_a, int layer_b, double cost_per_layer = 1.0);
}  // namespace detail
}  // namespace kr
