// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 94: opt-in post-smoothing clear-path recovery and bounded B.Cu GND
// co-negotiation. Both passes run on exact geometry after pull-tight and gate
// every change through ImprovementGate.

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr::detail {

// GridRouter applies removals to its work board before recovery.
enum class RecoveryCopper { Original, AsWritten };

// Try exact-clearance direct and local-slot routes for open connections after
// pull-tight frees corner and staircase clearance. `opt` must already include
// the safety margin. Returns the number of connections gained.
int post_smooth_clear_path_recovery(const Board& board, RouteResult& result, const RouterOptions& opt,
                                    RecoveryCopper copper = RecoveryCopper::Original);

// Try bounded bottom-layer (B.Cu or bottom_copper) GND segment rerouting so a
// trapped open connection can complete without losing GND connectivity.
// `opt` must already include the safety margin. Returns the number of
// connections gained.
int gnd_conegotiate_bcu(const Board& board, RouteResult& result, const RouterOptions& opt,
                        RecoveryCopper copper = RecoveryCopper::Original);

}  // namespace kr::detail
