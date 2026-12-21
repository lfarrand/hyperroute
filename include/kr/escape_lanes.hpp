// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Step R6 (plan item 55): directional escape lanes and ordered bus fan-outs for regular
// 2D BGA pin arrays and multi-row connector/bus headers.
//
// Opt-in (--escape-lanes, default OFF): detects regular pitch-uniform BGA arrays and
// connector buses, skips irregular pad clusters cleanly, respects board layers, return
// planes, permitted via spans, board outline/cutout edge clearance, keepouts and exact
// static clearance, and produces deterministic clearance-verified directional escape
// lanes with ordered boundary exits.

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "kr/board.hpp"

namespace kr {

struct RouterOptions;

enum class EscapeRegionKind {
    BgaArray = 0,
    ConnectorBus = 1,
    IrregularSkipped = 2,
};

const char* escape_region_kind_name(EscapeRegionKind kind);

// Per-component telemetry for one inspected region (regular BGA, connector bus, or
// skipped irregular pad cluster).
struct EscapeLaneRegionReport {
    std::string ref;
    EscapeRegionKind kind = EscapeRegionKind::IrregularSkipped;
    std::string skip_reason;
    int rows = 0;
    int cols = 0;
    double pitch_x_um = 0.0;
    double pitch_y_um = 0.0;
    double channel_pitch_um = 0.0;
    int pads_total = 0;
    int pads_routable = 0;
    int pads_escaped = 0;
    int pads_used = 0;
    int escape_vias = 0;
    int escape_vias_used = 0;
    int bus_inversions_before = 0;
    int bus_inversions_after = 0;
    std::vector<int> layers_used;
    bool negotiable = false;  // The search can move the proposed lanes.
};

// Aggregate summary emitted in RouteResult::escape_lanes and --report JSON when
// RouterOptions::escape_lanes is enabled.
struct EscapeLaneReport {
    bool enabled = false;
    bool topology_first = true;
    int regions_bga = 0;
    int regions_connector = 0;
    int regions_irregular_skipped = 0;
    int pads_escaped = 0;
    int pads_used = 0;
    int escape_vias = 0;
    int escape_vias_used = 0;
    int bus_inversions_before = 0;
    int bus_inversions_after = 0;
    std::vector<int> layers_used;
    std::vector<EscapeLaneRegionReport> regions;
};

// Configuration for directional escape lane planning.
struct EscapeLaneConfig {
    // When true, run topology-first channel ordering (monotonic layer decomposition +
    // ordered boundary exit assignment, scored by escaped count, exit inversions and via
    // cost) before grid embedding. When false, emit lanes in raw geometric pin order.
    bool topology_first = true;
};

// Routing grid parameters shared between GridRouter and the escape lane planner.
struct EscapeGridSpec {
    double g = 0.0;  // 0 = derive automatically from board and options
    Vec2 origin{0.0, 0.0};
    int nx = 0;
    int ny = 0;
};

// One clearance-verified directional escape lane for a single pad.
struct PlannedEscapeLane {
    int net = -1;
    int pad_index = -1;   // index into Board::pads
    int net_pad_k = -1;   // index into Board::nets[net].pads
    std::string part_ref;
    int pad_layer = 0;     // starting layer on the pad
    int escape_layer = 0;  // directional exit layer (equals pad_layer when !has_via)
    int via_padstack = -1;
    bool has_via = false;
    Vec2 pad_anchor;
    Vec2 via_pos;
    Vec2 exit_pos;
    // On pad_layer: pad_anchor -> via_pos (when has_via), or full escape polyline
    // pad_anchor -> ... -> exit_pos (when !has_via).
    std::vector<Vec2> pad_stub;
    std::vector<std::pair<int, int>> stub_cells;
    // On escape_layer when has_via && escape_layer != pad_layer: via_pos -> ... -> exit_pos.
    std::vector<Vec2> lane_pts;
    std::vector<std::pair<int, int>> lane_cells;
    double width = 0.0;
    double via_dia = 0.0;
    double via_drill = 0.0;
    int side = 0;  // 0=+X (east), 1=-X (west), 2=+Y (north), 3=-Y (south)
    int ring = 0;  // 0=outermost row/ring, 1+=interior
    int lane_order = 0;
    double target_coord = 0.0;
};

struct EscapeLanePlan {
    EscapeGridSpec grid;
    std::vector<PlannedEscapeLane> lanes;
    EscapeLaneReport report;
    // These exits clear the board but can conflict with another proposal.
    // They never supply fixed copper, terminals or credit for pad coverage.
    std::vector<PlannedEscapeLane> contested_guides;
};

// Count strict order inversions in a sequence of exit target coordinates: pairs (i < j)
// with keys[i] > keys[j] + 1e-3 (in micrometres).
int count_bus_inversions(const std::vector<double>& keys);

// Signal layers ranked for an escape along direction (dx, dy) (one of +-1, 0):
// non-power layers first, matching H/V preferred direction first, layers adjacent to a
// return/power plane next, tie-broken deterministically by layer index.
std::vector<int> preferred_signal_layers(const Board& board, int dx, int dy);

// Plan directional escape lanes and ordered bus fan-outs for a board. `opt` must NOT
// have safety margin pre-applied (this entry point applies detail::with_margin once).
EscapeLanePlan plan_directional_escape_lanes(const Board& board, const RouterOptions& opt,
                                             const EscapeLaneConfig& cfg = {});

namespace detail {

// Internal entry point for GridRouter: `opt_with_margin` already includes safety margin,
// `grid` gives the router's exact grid, `routable_nets` (if non-null) marks which
// Board::nets indices are eligible (routable, selected, non-fanout), and `stop` (if set)
// polls cancellation during component analysis and lane planning.
EscapeLanePlan plan_directional_escape_lanes_raw(const Board& board, const RouterOptions& opt_with_margin,
                                                 const EscapeGridSpec& grid, const EscapeLaneConfig& cfg,
                                                 const std::vector<uint8_t>* routable_nets = nullptr,
                                                 std::function<bool()> stop = {});

}  // namespace detail

}  // namespace kr
