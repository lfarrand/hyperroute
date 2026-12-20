// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <vector>

namespace kr {
struct Board;
struct KiCadPcb;
struct RouteResult;
struct RouterOptions;

namespace detail {
// One fraction per copper layer. An empty result means that the board has no measurable area.
std::vector<double> pour_cover(const Board& board, const KiCadPcb* pcb = nullptr);

// Post-export narrow-corridor off-grid recovery for open signal connections when poured inner
// layer costs are active. Finds deterministic, exact-clearance-verified octilinear paths through
// sub-grid gaps without changing existing routed wires. Returns the number of newly closed
// connections.
int recover_narrow_gaps(const Board& board, RouteResult& result, const RouterOptions& opt);
}  // namespace detail
}  // namespace kr
