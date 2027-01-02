// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Oriented thermal and current via-array synthesis on large exposed plane pads
// with IPC-2152 barrel sizing and mandatory VIPPO/solder-wicking disclosure
// (Wave 94 Plan Item 1104).
//
// Conventions:
//  * Strictly opt-in: disabled by default so default routing stays byte-identical.
//  * Coordinates use the Board/DSN frame (um, y up).
//  * Every synthesized via's full annular ring lies strictly inside its host pad
//    polygon, clears all opposite-side pads, drills, keepouts, rule areas, foreign
//    copper, and board edges across its full span, and contacts target-plane copper.
//  * Every array carries Item 533's IPC-2152 via-barrel ampacity and 1D axial
//    copper-barrel thermal-resistance estimate plus an explicit manufacturing
//    disclosure (open-hole solder wicking vs filled-and-capped VIPPO).
//  * Deterministic and thread-count independent (no wall-clock budgets, canonical
//    board pad order, exact geometry).

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/current_sizing.hpp"
#include "kr/geometry.hpp"
#include "kr/via_spans.hpp"

namespace kr {

struct RouterOptions;
struct RouteResult;
struct PowerPlanePlanReport;

enum class VippoMode {
    OpenHoleDisclosed = 0,
    FilledAndCappedVippo = 1,
};

const char* vippo_mode_name(VippoMode mode);
std::optional<VippoMode> parse_vippo_mode(std::string_view name);

// Per-pad or per-net declarative override rule inside PadViaArrayConfig.
struct PadViaRule {
    std::string net;   // optional net name or glob (*, ?); empty matches any eligible net
    std::string ref;   // optional component reference or glob; empty matches any
    std::string pin;   // optional pin identifier or glob; empty matches any
    bool enabled = true;
    std::optional<double> min_short_side_mm;
    std::optional<double> pitch_mm;
    std::optional<double> via_diameter_mm;
    std::optional<double> drill_mm;
    std::optional<double> plating_um;
    std::optional<double> edge_inset_mm;
    std::optional<std::string> span;  // "through" or "LAYER_A:LAYER_B" / "LAYER_A-LAYER_B"
    std::optional<VippoMode> vippo_mode;
    std::optional<bool> copper_filled_vippo;
    std::optional<double> target_current_a;
    std::optional<double> delta_t_c;
    std::optional<double> ambient_c;
    std::vector<std::string> target_layers;  // optional target-plane layer filter

    bool operator==(const PadViaRule&) const = default;
};

// Top-level configuration for oriented exposed-pad via-array synthesis.
struct PadViaArrayConfig {
    bool enabled = false;
    double min_short_side_mm = 2.0;
    double pitch_mm = 1.2;
    double via_diameter_mm = 0.0;  // 0 = inherit net/board default via padstack (fallback 0.6 mm)
    double drill_mm = 0.0;         // 0 = inherit net/board default via padstack (fallback 0.3 mm)
    double plating_um = kDefaultViaPlatingUm;
    double edge_inset_mm = 0.0;    // extra inset beyond full via annular ring radius
    std::string span = "through";
    VippoMode vippo_mode = VippoMode::OpenHoleDisclosed;
    bool copper_filled_vippo = false;
    double delta_t_c = kDefaultDeltaTC;
    double ambient_c = kDefaultAmbientTC;
    double parallel_sharing_factor = 0.75;
    bool require_target_plane = true;
    bool include_plane_nets = true;
    std::vector<std::string> nets;  // optional net name/glob allowlist
    std::vector<PadViaRule> rules;  // applied in declaration order; later matching rules override earlier ones

    bool active() const { return enabled; }
    bool operator==(const PadViaArrayConfig&) const = default;
};

// Principal (u, v) local coordinate frame extracted from a pad's copper geometry.
struct PadPrincipalFrame {
    bool valid = false;
    Vec2 center_um{};
    Vec2 u_axis{1.0, 0.0};
    Vec2 v_axis{0.0, 1.0};
    double extent_u_um = 0.0;
    double extent_v_um = 0.0;
    double angle_deg = 0.0;

    double short_side_um() const { return std::min(extent_u_um, extent_v_um); }
    double long_side_um() const { return std::max(extent_u_um, extent_v_um); }
    bool operator==(const PadPrincipalFrame&) const = default;
};

// Mandatory manufacturing disclosure accompanying every synthesized pad via array.
struct PadViaManufacturingDisclosure {
    VippoMode vippo_mode = VippoMode::OpenHoleDisclosed;
    std::string ipc4761_type;
    std::string solder_wicking_risk;  // "high" or "mitigated_by_vippo"
    bool requires_vippo_fab_note = false;
    bool requires_stencil_reduction = false;
    std::string summary;
    std::vector<std::string> checklist;
};

// IPC-2152 via-barrel ampacity and 1D axial copper-barrel thermal-resistance estimate.
struct PadViaThermalElectricalEstimate {
    bool resolved = false;
    double delta_t_c = kDefaultDeltaTC;
    double ambient_c = kDefaultAmbientTC;
    double plating_um = kDefaultViaPlatingUm;
    bool copper_filled = false;
    double barrel_span_length_um = 0.0;
    std::string span_source = "default_fallback";
    double thermal_span_length_um = 0.0;
    std::string thermal_span_layers;
    double barrel_area_mm2 = 0.0;
    double single_via_ampacity_a = 0.0;
    double parallel_sharing_factor = 0.75;
    double array_ampacity_a = 0.0;
    double array_ampacity_ideal_a = 0.0;
    double single_via_dc_resistance_ohm = 0.0;
    double array_dc_resistance_ohm = 0.0;
    double copper_k_w_mk = 398.0;
    double single_via_thermal_resistance_c_per_w = 0.0;
    double array_thermal_resistance_c_per_w = 0.0;
    double target_current_a = 0.0;
    int required_vias = 0;
    std::string current_adequacy = "not_specified";  // "pass", "insufficient", "not_specified", "unresolved"
    std::string disclaimer = "simulation, not validated against a measurement";
    std::string unresolved_reason;
};

struct PadViaSiteRejection {
    int outside_pad_polygon = 0;
    int outline_clearance = 0;
    int opposite_side_pad = 0;
    int drill_or_hole_clearance = 0;
    int keepout_or_rule_area = 0;
    int foreign_copper = 0;
    int no_target_plane = 0;
    int peer_via_spacing = 0;
    int via_in_pad_policy = 0;
};

struct SynthesizedPadVia {
    int net = -1;
    int pad_index = -1;
    int padstack = -1;
    Vec2 pos_dsn{};
    double diameter_um = 0.0;
    double drill_um = 0.0;
    ViaKind kind = ViaKind::Through;
    int layer_from = 0;
    int layer_to = 0;
    bool plugged_or_capped = false;
};

struct PadViaArrayEntry {
    int pad_index = -1;
    std::string ref;
    std::string pin;
    int net = -1;
    std::string net_name;
    int pad_layer = -1;
    std::string pad_layer_name;
    PadPrincipalFrame frame;
    double pitch_um = 0.0;
    double via_diameter_um = 0.0;
    double drill_um = 0.0;
    int padstack_index = -1;
    std::string span_text;
    int layer_from = 0;
    int layer_to = 0;
    std::vector<std::string> contacted_plane_layers;
    int grid_cols = 0;
    int grid_rows = 0;
    int candidate_sites = 0;
    int placed_vias = 0;
    PadViaSiteRejection rejections;
    std::vector<Vec2> via_positions_dsn;
    PadViaThermalElectricalEstimate electrical_thermal;
    PadViaManufacturingDisclosure disclosure;
    std::vector<std::string> notes;
};

struct PadViaArrayReport {
    bool enabled = false;
    bool disclosure_emitted = false;
    int pads_evaluated = 0;
    int pads_eligible = 0;
    int pads_with_arrays = 0;
    int total_vias_placed = 0;
    int open_hole_arrays = 0;
    int vippo_arrays = 0;
    std::vector<PadViaArrayEntry> arrays;
    std::vector<std::string> manufacturing_disclosures;
    std::vector<std::string> refusals;
    std::vector<std::string> notes;
};

struct PadViaSynthesisOutput {
    PadViaArrayReport report;
    std::vector<SynthesizedPadVia> vias;
};

// Parse "through" or "LAYER_A:LAYER_B" / "LAYER_A-LAYER_B" against `board.layers`.
bool parse_pad_via_span(const Board& board, std::string_view span_text,
                        LayerSpan& out_span, ViaKind& out_kind, std::string& out_error);

// Compute a canonical deterministic principal (u, v) frame via minimum-area oriented
// bounding box over the convex hull of the pad's copper shapes on its layer.
PadPrincipalFrame compute_pad_principal_frame(const std::vector<Shape>& shapes);

// True iff the full via copper disk (radius = via_radius_um + extra_inset_um + tolerance)
// lies strictly inside at least one copper shape of the host pad and clear of all holes.
bool via_annular_ring_strictly_inside_pad(Vec2 center_um, double via_radius_um, double extra_inset_um,
                                          const std::vector<Shape>& pad_shapes);

// Ensure `board.vias` contains any custom padstacks requested by `cfg` before routing.
// No-op when `!cfg.enabled` and `!opt.pad_vias`.
void ensure_pad_via_padstacks(Board& board, const PadViaArrayConfig& cfg, const RouterOptions& opt);

// Deterministically synthesize oriented via arrays on eligible exposed plane/high-current pads.
// Returns an empty disabled output when `!cfg.enabled`.
PadViaSynthesisOutput synthesize_pad_via_arrays(
    const Board& board,
    const PadViaArrayConfig& cfg,
    const RouterOptions& raw_opt,
    const PowerPlanePlanReport* planned_planes = nullptr,
    const RouteResult* existing_routed = nullptr);

// Canonical locale-independent JSON serialization of a PadViaArrayReport.
std::string format_pad_via_array_json(const PadViaArrayReport& report);

}  // namespace kr
