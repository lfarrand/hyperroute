// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the board's existing copper (the DSN's wiring) for incremental routing. Which pads
// it already joins, and what is removed before routing: the copper of nets to be rerouted
// from scratch (--reroute-nets) and stale copper that no longer reaches a pad
// (--drop-dangling). Pure functions of the board, free of the router's state.

#include <cstdint>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr::detail {

// One straight piece of an existing wire: segment k of Board::fixed_wires[wire] (a wire of a
// single point is one piece with a == b).
struct ExistingSeg {
    int wire = -1, k = 0;
    int net = -1, layer = 0;
    Vec2 a, b;
    double width = 0;
};

// Why a piece of existing copper is removed before routing.
enum class Removal : uint8_t { Kept = 0, Rerouted = 1, Dangling = 2 };

struct ExistingCopper {
    std::vector<ExistingSeg> segs;
    std::vector<Removal> seg_removed;   // per seg
    std::vector<Removal> via_removed;   // per Board::fixed_vias
    // Connected groups of kept copper and pads, per net. A group joins at least two elements
    // (pads, pieces, vias); an element alone has group -1.
    std::vector<int> pad_group;         // per Board::pads
    std::vector<int> seg_group;         // per seg
    std::vector<int> via_group;         // per Board::fixed_vias
    std::vector<uint8_t> group_pour;    // per group: its copper reaches a pour of its net
    int groups = 0;
};

// Gap below which two pieces of copper count as touching: absorbs the rounding of DSN
// coordinates (KiCad writes 0.1 um), far below any clearance.
constexpr double kTouchTol = 0.5;

// reroute[net] = 1: the net's copper is removed (Removal::Rerouted). prune[net] = 1: its copper
// that no longer reaches a pad is removed (Removal::Dangling): pieces and vias touching at most
// one other kept element (pads and pours of the net count as elements) are removed until none
// is left, walking back from each dangling end to the first junction; then whatever kept
// copper of the net touches no pad and no pour (an island) goes too. Both vectors may be
// empty (nothing removed). Copper of no net (net -1) is never removed or grouped.
ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune);

// The board's wiring less the removed copper: wires losing only some pieces are split into
// the runs that are left. Fills res's fixed_wire_removed, fixed_via_removed,
// fixed_wire_kept_parts and removed_copper (per net and reason).
void apply_removals(const Board& b, const ExistingCopper& ec, std::vector<FixedWire>& wires,
                    std::vector<FixedVia>& vias, RouteResult& res);

// The board with its wiring as write_ses writes it for r: removed copper left out, the kept
// pieces of a partly removed wire in its place. The public verifier checks against this.
Board board_as_written(const Board& b, const RouteResult& r);

}  // namespace kr::detail
