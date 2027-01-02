// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// General obstacle-avoiding variable-width and dual-side high-current copper
// corridors with 3x3 phase-optimized overlap via stitching and IPC-2152
// electrical sign-off (Plan Item 1105, Wave 94).
//
// Coordinates inside synthesis structs use the Board/DSN frame (um, y up).
// All grid discretization, Dijkstra pathfinding, polygon simplification,
// multi-rule reordering, and 3x3 phase selection are strictly deterministic
// and independent of thread count, OS, or wall-clock time.

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/current_sizing.hpp"
#include "kr/power_planes.hpp"
#include "kr/power_stage_pours.hpp"

namespace kr {

struct RouterOptions;

enum class WideCorridorSide {
    Front = 0,  // F.Cu only
    Back = 1,   // B.Cu only
    Both = 2,   // F.Cu and/or B.Cu with dual-side overlap transition and stitching
};

const char* wide_corridor_side_name(WideCorridorSide side);
std::optional<WideCorridorSide> parse_wide_corridor_side(std::string_view name);

enum class WideCorridorRefusalCode {
    None = 0,
    NetNotFound = 1,
    TooFewPads = 2,
    InvalidLayers = 3,
    IpcUnresolved = 4,
    NoLegalPath = 5,
    NeckBelowAmpacity = 6,
    TransferViaShortfall = 7,
};

const char* wide_corridor_refusal_code_name(WideCorridorRefusalCode code);

// Declarative rule for one high-current variable-width copper corridor.
struct WideCorridorRuleSpec {
    std::string id;                       // optional deterministic identifier
    std::string net;                      // target net name
    std::vector<std::string> parts;       // optional part ref filter (empty = all on-board pads of net)
    std::vector<std::string> pads;        // optional explicit pad IDs ("REF-PIN"); overrides parts when non-empty
    WideCorridorSide side = WideCorridorSide::Front;
    double target_width_mm = 2.0;         // desired corridor width in mm
    double min_width_mm = 0.0;            // explicit geometric minimum width floor in mm (0 = auto/IPC floor)
    double clearance_mm = 0.0;            // copper clearance in mm (0 = board/net clearance floor)
    double target_current_a = 0.0;        // optional declared steady-state current in A (IPC-2152 floor)
    double temp_rise_c = kDefaultDeltaTC; // allowed temperature rise in C (default 10 C)
    double ambient_temp_c = kDefaultAmbientTC;
    double side_transition_cost = 6.0;    // dimensionless Dijkstra penalty (in grid steps) for F.Cu <-> B.Cu
    bool via_in_pad = false;              // default false; never insert via-in-pad unless explicitly opted in
    double stitch_via_diameter_mm = 0.75; // overlap stitching via outer diameter in mm
    double stitch_via_drill_mm = 0.35;    // overlap stitching via drill diameter in mm
    double stitch_via_pitch_mm = 1.05;    // overlap stitching via center-to-center pitch in mm
    double via_plating_um = kDefaultViaPlatingUm;
    double parallel_sharing_factor = 0.85;
    int min_transfer_vias = 0;            // optional explicit minimum transfer-via floor
    int priority = 3;                     // KiCad zone priority (above default GND priority 0)
    std::string connect_pads_mode = "yes";// "yes", "thermal", or "thru_hole_only"
    int max_passes = 4;                   // deterministic pass cap for pinched-net reordering (1..8)

    bool operator==(const WideCorridorRuleSpec&) const = default;
};

// Result of 3x3 sub-pitch phase optimization on one same-net F.Cu / B.Cu overlap patch.
struct OverlapStitchResult {
    int best_phase_x = 0;                 // winning sub-pitch X phase index in {0, 1, 2}
    int best_phase_y = 0;                 // winning sub-pitch Y phase index in {0, 1, 2}
    std::array<int, 9> phase_via_counts{};// legal via count for each (py*3 + px) phase offset
    double overlap_area_mm2 = 0.0;
    std::vector<Vec2> via_positions_dsn;
};

// Audit and telemetry report for one wide corridor rule.
struct WideCorridorRuleReport {
    std::string id;
    std::string net;
    int net_index = -1;
    WideCorridorSide side = WideCorridorSide::Front;
    bool passed = false;
    WideCorridorRefusalCode refusal_code = WideCorridorRefusalCode::None;
    std::string refusal_reason;

    double target_width_um = 0.0;
    double required_min_width_um = 0.0;   // effective electrical/geometric floor (>= IPC-2152 when current supplied)
    double ipc_required_width_um = 0.0;   // IPC-2152 width floor (0 when target_current_a == 0)
    double achieved_min_width_um = 0.0;   // measured surviving minimum neck width along synthesized corridor

    double target_current_a = 0.0;
    double temp_rise_c = kDefaultDeltaTC;
    double copper_thickness_um = kDefaultOuterThicknessUm;
    std::string thickness_source = "default";

    int side_transitions = 0;
    double overlap_area_mm2 = 0.0;
    bool via_in_pad = false;

    int required_transfer_vias = 0;
    int achieved_transfer_vias = 0;
    double ipc_per_via_ampacity_a = 0.0;
    double achieved_via_ampacity_a = 0.0;
    double via_diameter_um = 750.0;
    double via_drill_um = 350.0;

    int best_phase_x = 0;
    int best_phase_y = 0;
    std::array<int, 9> phase_via_counts{};
    std::vector<Vec2> via_positions_dsn;

    std::vector<std::string> layers;
    int zone_count = 0;
    int vertex_count = 0;
    std::vector<std::string> notes;
};

// Summary report carried by RouteResult and serialized in CLI --report JSON.
struct WideCorridorReport {
    bool enabled = false;
    bool passed = true;
    int passes_run = 0;
    int winning_pass = 0;
    std::vector<std::string> rule_order;
    std::vector<WideCorridorRuleReport> corridors;
    std::vector<std::string> refusals;
    std::vector<std::string> notes;
};

// Full synthesis output (telemetry report + generated KiCad-ready zones + transfer clusters).
struct WideCorridorSynthesisResult {
    WideCorridorReport report;
    std::vector<PlannedPlaneZone> zones;
    std::vector<PowerStageTransferCluster> transfer_clusters;
};

// Infer deterministic wide-corridor rules from declared high-current nets or wide power nets
// when --wide-corridors is active without explicit plan rules.
std::vector<WideCorridorRuleSpec> infer_wide_corridor_rules(
    const Board& board,
    const RouterOptions& opt);

// Optimize via positions across a same-net F.Cu / B.Cu overlap polygon by evaluating all
// 3x3 sub-pitch (px/3, py/3) phase offsets (px, py in {0, 1, 2}) while enforcing
// via_in_pad policy, drill/hole-to-hole spacing, board edges, keepouts, and foreign
// copper clearances across ALL copper layers (including inner layers).
OverlapStitchResult optimize_overlap_via_stitching(
    const Board& board,
    const RouterOptions& opt,
    int net_idx,
    const std::vector<Vec2>& front_poly_dsn,
    const std::vector<Vec2>& back_poly_dsn,
    const std::vector<std::pair<int, std::vector<Vec2>>>& foreign_corridor_polys,
    const std::vector<Vec2>& existing_corridor_vias,
    double via_diameter_um,
    double via_drill_um,
    double via_pitch_um,
    double clearance_um,
    bool via_in_pad);

// Synthesize general variable-width single-side and dual-side high-current copper corridors
// with sequential multi-rule avoidance, deterministic pinched-net pass reordering,
// 3x3 phase-optimized overlap via stitching, and strict IPC-2152 electrical sign-off.
WideCorridorSynthesisResult synthesize_wide_corridors(
    const Board& board,
    const RouterOptions& opt,
    const std::vector<WideCorridorRuleSpec>& explicit_rules = {});

// Canonical locale-independent JSON serialization of WideCorridorReport.
std::string format_wide_corridor_report_json(const WideCorridorReport& report);

}  // namespace kr
