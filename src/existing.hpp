// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the board's existing copper (the DSN's wiring) for incremental routing. Which pads
// it already joins, and what is removed before routing: the copper of nets to be rerouted
// from scratch (--reroute-nets) and stale copper that no longer reaches a pad
// (--drop-dangling). Pure functions of the board, free of the router's state.

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr::detail {

// Validate and append locked copper. An invalid file leaves the board unchanged.
void apply_preroute_json(Board& board, std::string_view json, const RouterOptions& opt);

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

// Options for normalizing imported existing copper before connectivity analysis.
struct ExistingNormalizeOptions {
    // Tight manufacturing snap tolerance (um) for snapping off-center wire endpoints to a
    // same-net pad center, via center, or another same-net wire endpoint on the same layer.
    double snap_tolerance_um = 2.0;
    // Perpendicular distance tolerance (um) for recognizing a wire endpoint or same-net via
    // landing strictly in the interior of another same-net segment on the same layer.
    double t_joint_tolerance_um = kTouchTol;
    // Whether normalize_existing_copper() also runs split_existing_t_joints().
    bool split_t_joints = true;
    // A nonempty mask permits edits only at the indicated wire indices. Locks always apply.
    std::vector<uint8_t> editable_wires;
    double edge_clearance_um = RouterOptions{}.edge_clearance_um;
    double hole_clearance_um = RouterOptions{}.hole_clearance_um;
    double min_clearance_um = 0;
};

struct ExistingNormalizeStats {
    int endpoints_snapped_to_pad = 0;
    int endpoints_snapped_to_via = 0;
    int endpoints_snapped_to_wire = 0;
    int t_joints_split = 0;
    int segments_added = 0;
};

// Split host segments deterministically wherever a same-net wire vertex or same-net via on the
// same layer lands strictly in the interior of the segment (within tol_um). Inserts exact
// projection vertices into Board::fixed_wires so dangling-segment pruning and terminal
// generation see exact junction degrees.
ExistingNormalizeStats split_existing_t_joints(Board& b, double tol_um = kTouchTol,
                                               const std::vector<uint8_t>& editable_wires = {});

// Normalize imported existing copper in place: snap sub-micron off-center wire endpoints to
// same-net pad centers, via centers, or other wire endpoints on the same layer within
// opt.snap_tolerance_um (never across unrelated nets/layers or gaps larger than tolerance),
// and optionally split hand-drawn T-joints into explicit vertex-joined segments.
ExistingNormalizeStats normalize_existing_copper(Board& b, const ExistingNormalizeOptions& opt = {});

// Deterministic run-scope net-pattern matcher and locked-copper guard. Supports exact KiCad
// net names (treating regex metacharacters like '+', '.', '(', ')' literally), '*'/'?' globs,
// inline '!' exclusions inside include_patterns, explicit exclude_patterns, protected nets,
// optional bounded "re:"/"regex:" expressions, and per-item locked copper IDs.
struct NetScopeFilter {
    std::vector<std::string> include_patterns;
    std::vector<std::string> exclude_patterns;
    std::vector<std::string> protected_nets;
    std::set<std::string> locked_copper_ids;
    std::vector<std::string> fixed_wire_ids;
    std::vector<std::string> fixed_via_ids;
    bool case_sensitive = false;

    static bool pattern_matches(const std::string& pattern, const std::string& net_name,
                                bool case_sensitive = false, std::string* error = nullptr);

    std::vector<std::string> validate() const;
    bool net_included(const std::string& net_name) const;
    bool net_protected(const std::string& net_name) const;
    bool net_routable(const std::string& net_name) const;
    bool copper_id_locked(const std::string& id) const;
    bool wire_locked(std::size_t wire_index) const;
    bool via_locked(std::size_t via_index) const;

    std::vector<uint8_t> included_mask(const Board& b) const;
    std::vector<uint8_t> protected_mask(const Board& b) const;
    std::vector<uint8_t> routable_mask(const Board& b) const;
    std::vector<uint8_t> editable_wires(const Board& b, const RouterOptions& opt) const;
};

// reroute[net] = 1: the net's copper is removed (Removal::Rerouted). prune[net] = 1: its copper
// that no longer reaches a pad is removed (Removal::Dangling): pieces and vias touching at most
// one other kept element (pads and pours of the net count as elements) are removed until none
// is left, walking back from each dangling end to the first junction; then whatever kept
// copper of the net touches no pad and no pour (an island), or forms a closed ring not joining
// at least two anchors (pads/pours), goes too. Both vectors may be empty (nothing removed).
// Copper of no net (net -1) is never removed or grouped.
ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune);
ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune,
                                const NetScopeFilter& scope, const Box* region = nullptr);

// The board's wiring less the removed copper: wires losing only some pieces are split into
// the runs that are left. Fills res's fixed_wire_removed, fixed_via_removed,
// fixed_wire_kept_parts and removed_copper (per net and reason).
void apply_removals(const Board& b, const ExistingCopper& ec, std::vector<FixedWire>& wires,
                    std::vector<FixedVia>& vias, RouteResult& res);

// The board with its wiring as write_ses writes it for r: removed copper left out, the kept
// pieces of a partly removed wire in its place. The public verifier checks against this.
Board board_as_written(const Board& b, const RouteResult& r);

}  // namespace kr::detail
