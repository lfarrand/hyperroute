// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {
struct Board;
struct KiCadPcb;
struct RouteResult;
struct RouterOptions;

namespace detail {
// One fraction per copper layer. An empty result means that the board has no measurable area.
std::vector<double> pour_cover(const Board& board, const KiCadPcb* pcb = nullptr);

// Post-export narrow-corridor off-grid recovery for open signal connections when poured inner
// layer costs are active or C10 pad recovery is on. Finds deterministic, exact-clearance-verified octilinear paths through
// sub-grid gaps without changing existing routed wires. C10 can also change layers at new vias.
// Returns the number of newly closed connections.
int recover_narrow_gaps(const Board& board, RouteResult& result, const RouterOptions& opt,
                        const std::function<bool()>& should_stop = {});

// Foreign-pour via-piercing cost for one via transition [layer_a, layer_b] at `pos_dsn_um`.
double pour_via_pierce_cost(const Board& board, int net_idx, Vec2 pos_dsn_um,
                            int layer_a, int layer_b, double cost_per_layer = 1.0);
}  // namespace detail
}  // namespace kr
