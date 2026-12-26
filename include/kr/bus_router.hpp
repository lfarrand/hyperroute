// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan Item 70 (PR 2 of 2): High-level bus corridor, User.* guide polyline, BGA/QFN escape
// parity, and allow-listed pre-route pin-swap + ECO orchestration driver.
//
// Coordinates:
//   - Board / RouteResult use Specctra DSN Y-up micrometres.
//   - KiCadPcb / parsed User.* guides use KiCad Y-down micrometres.
//   - transform_guide_kicad_to_board() / transform_guides_kicad_to_board() convert between frames.

#include <optional>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"

namespace kr {

// Per-net adherence telemetry measuring routed wire proximity to an active User.* guide polyline.
struct GuideAdherenceMetric {
    std::string net_name;
    int guide_id = -1;
    std::string guide_layer;
    double max_deviation_um = 0.0;
    double mean_deviation_um = 0.0;
    int wire_vertices_checked = 0;
    bool within_hard_limit = true;
};

// One contiguous span where a guided net leaves its guide corridor.
struct GuideDepartureEvent {
    std::string net_name;
    int guide_id = -1;
    std::string guide_layer;
    std::string copper_layer;
    Vec2 start_um;          // first sample outside corridor
    Vec2 peak_um;           // point of maximum deviation from guide centerline
    Vec2 end_um;            // last sample outside corridor
    Vec2 guide_nearest_um;  // nearest point on guide centerline to peak_um
    double max_deviation_um = 0.0;
    double corridor_half_width_um = 500.0;
    double excess_um = 0.0;
    // Deterministic primary cause: board_edge, keepout, obstacle_clearance,
    // via_transition, or corridor_width_exceeded.
    std::string cause;
    std::vector<std::string> blockers;
    std::string detail;
};

// Complete corridor adherence and departure report for one guided net (plan item 278).
struct GuideCorridorReport {
    std::string net_name;
    int guide_id = -1;
    std::string guide_layer;
    std::string mode;  // "soft" or "hard"
    double half_width_um = 500.0;
    double hard_limit_um = 1000.0;
    double max_deviation_um = 0.0;
    double mean_deviation_um = 0.0;
    int wire_samples_checked = 0;
    bool stayed_in_corridor = true;
    bool within_hard_limit = true;
    std::vector<GuideDepartureEvent> departures;
};

// Concentric ring classification for one ball of a BGA package (ring 0 = outermost perimeter).
struct BgaRingOrderEntry {
    std::string ref;
    int pad_index = -1;
    int net_id = -1;
    int ring = 0;
    int side = 0;          // 0=+X, 1=-X, 2=+Y, 3=-Y
    double along_um = 0.0; // coordinate along the exit side
};

// Geometric summary of one QFN-style package for under-pad / paired-channel escape analysis.
struct QfnPackageSummary {
    std::string ref;
    int perimeter_pads = 0;
    int interior_pads = 0;
    bool has_thermal_pad = false;
    double min_pad_pitch_um = 0.0;
    double thermal_gap_um = 0.0;
    bool underpad_channel_viable = false;
};

// Configuration for route_with_bus_and_guides().
struct BusRouteOptions {
    RouterOptions router_options;

    // Endpoint-clustered bus corridor planning, stub layer swapping, and middle-out ordering.
    bool enable_bus_corridors = true;
    BusClusterOptions bus_options;
    BusAttractionParams bus_attraction;
    bool optimize_stub_layers = true;

    // User.* guide polylines (parsed from pcb->raw_text when parse_pcb_guides == true,
    // plus any caller-supplied Board-frame guides in extra_guides_board).
    bool parse_pcb_guides = true;
    bool flip_pcb_guides_y = true;  // KiCad Y-down -> Board Y-up
    GuideParseOptions guide_parse_options;
    double guide_endpoint_match_tol_um = 3000.0;
    GuideCorridorOptions guide_corridor_options;
    std::vector<GuidePolyline> extra_guides_board;

    // BGA / QFN escape parity hooks.
    bool enable_escape_lanes = false;
    bool enable_qfn_underpad_escape = false;
    bool enable_bga_ring_order = false;

    // Optional pre-route allow-listed Hungarian pin/channel/diff-pair-polarity swapping.
    std::vector<SwappablePinGroup> swappable_pin_groups;
    PinSwapOptions pin_swap_options;
    bool emit_updated_pcb_text = true;

    // Optional plain-baseline comparison run to compute exact vias_saved_vs_baseline.
    bool compute_baseline_comparison = false;
};

// Consolidated result returned by route_with_bus_and_guides().
struct BusRouteResult {
    RouteResult route;
    Board routed_board;  // reflects any applied allow-listed pin swaps
    BusPlan bus_plan;
    PinSwapPlan pin_swap_plan;
    std::string eco_json;
    std::optional<std::string> updated_pcb_text;
    std::vector<GuidePolyline> applied_guides;  // in Board Y-up frame
    std::vector<GuideAdherenceMetric> guide_metrics;
    std::vector<BgaRingOrderEntry> bga_ring_order;
    std::vector<QfnPackageSummary> qfn_packages;
    std::vector<std::string> warnings;

    // Aggregate quality metrics.
    double max_guide_deviation_um = 0.0;
    double mean_guide_deviation_um = 0.0;
    int bus_crossings_before = 0;
    int bus_crossings_after = 0;
    int vias_routed = 0;
    int vias_saved_vs_baseline = 0;
};

// Convert a User.* guide polyline from KiCad Y-down micrometres to Board Y-up micrometres.
GuidePolyline transform_guide_kicad_to_board(const GuidePolyline& guide, bool flip_y = true);
std::vector<GuidePolyline> transform_guides_kicad_to_board(const std::vector<GuidePolyline>& guides,
                                                           bool flip_y = true);

// Atomically apply a PinSwapPlan's final pad-net assignments onto `board`, keeping
// `board.pads[pi].net` and `board.nets[ni].pads` consistent. Throws std::runtime_error on
// any preflight mismatch without mutating `board`.
void apply_pin_swaps_to_board(Board& board, const PinSwapPlan& plan);

// Classify concentric ball rings (regular, staggered, or rotated BGA arrays) and return
// deterministic ring-by-ring escape ordering entries.
std::vector<BgaRingOrderEntry> compute_bga_multi_ring_order(const Board& board);

// Analyze QFN packages on `board` for perimeter/interior pad counts, thermal-pad clearance gap,
// and under-pad escape channel viability.
std::vector<QfnPackageSummary> analyze_qfn_packages(const Board& board, double track_width_um = 0.0,
                                                    double clearance_um = 0.0);

// Count distinct pairs of different bus member nets whose routed copper segments cross on the
// same copper layer.
int count_routed_bus_same_layer_crossings(const Board& board, const RouteResult& result,
                                          const BusPlan& plan);

// Measure routed-copper adherence against matched User.* guide polylines (in Board Y-up frame).
std::vector<GuideAdherenceMetric> measure_guide_adherence(const Board& board,
                                                          const RouteResult& result,
                                                          const std::vector<GuidePolyline>& guides,
                                                          const GuideCorridorOptions& opt = {},
                                                          double match_tol_um = 3500.0);

// Analyze routed copper against matched User.* guide polylines and report each departure
// outside `opt.half_width_um` with coordinates, deviation distance, and deterministic cause.
// When `flip_y_to_kicad` is true, reported coordinates use KiCad Y-down micrometres.
std::vector<GuideCorridorReport> analyze_guide_corridors(const Board& board,
                                                         const RouteResult& result,
                                                         const std::vector<GuidePolyline>& guides,
                                                         const GuideCorridorOptions& opt = {},
                                                         double edge_clearance_um = 0.0,
                                                         bool flip_y_to_kicad = true,
                                                         double match_tol_um = 3500.0);

// Losslessly emit routed wires and vias from `result` into a `.kicad_pcb` document via
// `KiCadPcb::write_with_edits()` (converting Board Y-up -> KiCad Y-down when `flip_y == true`).
std::string write_routed_kicad_pcb(const Board& board, const RouteResult& result,
                                   const KiCadPcb& pcb, bool flip_y = true);

// High-level orchestrator: optional allow-listed pin swap + ECO + lossless `.kicad_pcb` rewrite,
// User.* guide parsing/matching/transform, bus clustering + middle-out/guide/escape-guided routing,
// and adherence/crossing/via telemetry.
BusRouteResult route_with_bus_and_guides(const Board& board, const KiCadPcb* pcb,
                                         const BusRouteOptions& opt = {});

}  // namespace kr
