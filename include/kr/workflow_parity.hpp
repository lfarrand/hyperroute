// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan Item 126: kicad-pcb-workflow parity checks and FYTA thermal additions
// across thermal/DC analysis, copper-weight and design-rule profiles, power
// zones and stitching, placement and pre-flight checks, and audit / DRC
// localization / survey reporting.
//
// Conventions:
//  * All lengths and coordinates are in micrometres (um) unless suffixed
//    with _mm, _mm2, _m, or _oz.
//  * All outputs are deterministic across runs, platforms, and thread counts.
//  * Read-only analyzers never mutate their input KiCadPcb or Board objects.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/current_sizing.hpp"
#include "kr/dru_rules.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/placement_io.hpp"
#include "kr/power_planes.hpp"
#include "kr/thermal_dc.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// 1. Thermal/DC parity + FYTA thermal additions
// ---------------------------------------------------------------------------

// Non-standard FYTA plating assumptions by via kind (in micrometres).
struct ViaKindPlatingProfile {
    double through_um = 25.0;
    double blind_um = 25.0;
    double buried_um = 15.0;
    double micro_um = 12.0;
};

struct ViaBarrelConductionBreakdown {
    std::string via_type = "through";
    double drill_um = 0.0;
    double plating_um = 25.0;
    bool used_nonstandard_fyta_assumption = false;
    std::string assumption_note;
    double wall_area_mm2 = 0.0;
    double bore_area_mm2 = 0.0;
    double bore_fill_k_w_mk = 0.0;
    double effective_thermal_area_mm2 = 0.0;
    double effective_electrical_area_mm2 = 0.0;
};

// Resolve plating thickness by via kind and compute wall + bore-fill effective
// cross-section: area = wall + bore * (k_fill / k_Cu).
ViaBarrelConductionBreakdown compute_via_barrel_conduction(
    std::string_view via_type,
    double drill_um,
    double explicit_plating_um,
    bool filled,
    double bore_fill_k_w_mk,
    double bore_fill_sigma_s_m,
    const ThermalDcMaterials& materials = {},
    const ViaKindPlatingProfile& profile = {});

// Electrical conductance (S) and thermal conductance (W/K) of a plated
// through-hole pad with a soldered component lead in parallel with the
// 25 um copper barrel wall.
struct SolderedPthConductionResult {
    double wall_area_mm2 = 0.0;
    double bore_area_mm2 = 0.0;
    double wall_electrical_s = 0.0;
    double lead_electrical_s = 0.0;
    double total_electrical_s = 0.0;
    double wall_thermal_w_k = 0.0;
    double solder_thermal_w_k = 0.0;
    double total_thermal_w_k = 0.0;
};

SolderedPthConductionResult compute_soldered_pth_conduction(
    double drill_um,
    double span_length_um,
    double plating_um = 25.0,
    double soldered_lead_conductance_s = 50.0,
    double solder_k_w_mk = 50.0,
    double temp_c = 25.0,
    const ThermalDcMaterials& materials = {});

// Grid-pitch disclosure string for peak linear and area current densities.
std::string format_grid_pitch_disclosure(double dx_um, double dy_um);

// Sensitive-part return-current density analysis (MCU, IMU, UART headers).
struct SensitivePartReturnCurrentOptions {
    std::vector<std::string> return_nets;          // empty => auto-detect GND-like nets
    std::vector<std::string> explicit_part_refs;   // optional extra refs to include
    double warn_linear_a_mm = 0.5;
    double warn_area_a_mm2 = 15.0;
};

struct SensitivePartReturnCurrentEntry {
    std::string ref;
    std::string value;
    std::string part_role;  // "mcu", "imu", "uart_header", or "custom"
    std::string return_net;
    int layer = -1;
    std::string layer_name;
    double peak_linear_a_mm = 0.0;
    double avg_linear_a_mm = 0.0;
    double peak_area_a_mm2 = 0.0;
    double avg_area_a_mm2 = 0.0;
    double grid_pitch_mm = 0.0;
    bool exceeds_threshold = false;
    std::string note;
};

struct SensitivePartReturnCurrentReport {
    std::string grid_pitch_disclosure;
    std::vector<SensitivePartReturnCurrentEntry> entries;
};

SensitivePartReturnCurrentReport analyze_return_current_under_sensitive_parts(
    const KiCadPcb& pcb,
    const ThermalDcBoard& dc_board,
    const std::vector<DcNetSolveResult>& dc_results,
    const SensitivePartReturnCurrentOptions& opt = {});

// ---------------------------------------------------------------------------
// 2. Copper weight advisory & copper-weight-derived fab floors
// ---------------------------------------------------------------------------

struct CopperWeightAdvisoryOptions {
    double rail_current_threshold_a = 10.0;
    double one_oz_um = 35.0;
    double two_oz_um = 70.0;
    double default_length_mm = 50.0;
    double default_width_um = 4000.0;
    double ambient_temp_c = 25.0;
    double temp_rise_c = 10.0;
    bool is_outer = true;
};

struct CopperWeightRailComparison {
    std::string net;
    double current_a = 0.0;
    double length_mm = 0.0;
    double width_um = 0.0;
    double r_1oz_ohm = 0.0;
    double vdrop_1oz_v = 0.0;
    double loss_1oz_w = 0.0;
    double required_width_1oz_um = 0.0;
    double r_2oz_ohm = 0.0;
    double vdrop_2oz_v = 0.0;
    double loss_2oz_w = 0.0;
    double required_width_2oz_um = 0.0;
    double vdrop_saved_v = 0.0;
    double loss_saved_w = 0.0;
    bool advise_2oz = false;
    std::string advisory;
};

struct CopperWeightAdvisoryReport {
    bool advise_2oz_board = false;
    double threshold_a = 10.0;
    std::vector<CopperWeightRailComparison> rails;
};

CopperWeightAdvisoryReport evaluate_copper_weight_advisory(
    const std::vector<NetCurrentSpec>& specs,
    const KiCadPcb* pcb = nullptr,
    const CopperWeightAdvisoryOptions& opt = {});

// ---------------------------------------------------------------------------
// 3. Zones, spoke-ampacity upgrades, stitching clearances & foreign-pour via piercing
// ---------------------------------------------------------------------------

struct PadSpokeUpgradeOptions {
    double default_temp_rise_c = 10.0;
    double ambient_temp_c = 25.0;
    double spoke_sharing_factor = 0.75;
    int default_spoke_count = 4;
};

struct PadSpokeUpgradeDecision {
    std::string ref;
    std::string pin;
    std::string net_name;
    std::string layer_name;
    double declared_current_a = 0.0;
    double spoke_ampacity_a = 0.0;
    int valid_spokes = 0;
    bool upgrade_to_solid = false;
    Vec2 pos_um{};
    std::string reason;
};

struct PadSpokeUpgradeReport {
    std::vector<PadSpokeUpgradeDecision> decisions;
    std::vector<SolidConnectPadOverride> solid_overrides;
};

// Evaluate pads in a thermal zone against declared pad currents and upgrade
// pads whose current exceeds thermal-spoke ampacity to solid connect.
PadSpokeUpgradeReport evaluate_pad_spoke_ampacity_upgrades(
    const KiCadPcb& pcb,
    const std::string& net_name,
    const std::string& layer_name,
    double copper_thickness_um,
    double spoke_width_um,
    bool is_outer,
    const std::map<std::pair<std::string, std::string>, double>& pad_currents_a,
    const std::map<std::pair<std::string, std::string>, int>& valid_spokes_by_pad = {},
    const PadSpokeUpgradeOptions& opt = {});

struct StitchingClearanceConfig {
    double mounting_hole_clearance_um = 3300.0;  // 3.3 mm
    double board_edge_clearance_um = 1000.0;     // 1.0 mm
    double foreign_zone_clearance_um = 700.0;    // 0.7 mm
    double pitch_um = 2500.0;
    double min_via_pitch_factor = 0.6;           // 0.6x pitch between vias
    double via_size_um = 600.0;
    double via_drill_um = 300.0;
    double foreign_copper_clearance_um = 250.0;
    double mounting_hole_min_drill_um = 2000.0;
    bool try_island_points_first = true;
};

struct PlannedStitchVia {
    Vec2 pos_um{};
    double size_um = 600.0;
    double drill_um = 300.0;
    bool from_island = false;
};

struct StitchingPlanResult {
    std::string net_name;
    std::vector<PlannedStitchVia> vias;
    int island_candidates_tried = 0;
    int island_vias_placed = 0;
    int grid_candidates_tried = 0;
    int grid_vias_placed = 0;
    int rejected_mounting_hole = 0;
    int rejected_board_edge = 0;
    int rejected_foreign_zone = 0;
    int rejected_via_pitch = 0;
    int rejected_foreign_copper = 0;
    int rejected_outside_zone = 0;
};

StitchingPlanResult plan_stitching_vias(
    const KiCadPcb& pcb,
    const std::string& net_name,
    const std::vector<Vec2>& island_seed_points_um = {},
    const StitchingClearanceConfig& cfg = {});

struct ForeignPourViaPierceConfig {
    double cost_per_pierced_layer = 1.0;
};

struct ForeignPourViaPierceEntry {
    std::size_t via_index = 0;
    std::string via_net;
    Vec2 pos_um{};
    std::string pierced_layer;
    std::string foreign_pour_net;
    double cost = 0.0;
};

struct ForeignPourViaPierceReport {
    int pierce_count = 0;
    int unique_vias_piercing = 0;
    double total_pierce_cost = 0.0;
    std::map<std::string, int> pierces_by_layer;
    std::vector<ForeignPourViaPierceEntry> entries;
};

ForeignPourViaPierceReport audit_foreign_pour_via_piercing(
    const KiCadPcb& pcb,
    const ForeignPourViaPierceConfig& cfg = {});

// Router-ready single-via foreign-pour piercing cost over [layer_a, layer_b] in DSN frame.
double foreign_pour_via_pierce_cost(
    const Board& board,
    int net_idx,
    Vec2 pos_dsn_um,
    int layer_a,
    int layer_b,
    double cost_per_pierced_layer = 1.0);

// ---------------------------------------------------------------------------
// 4. Placement checks: decoupling cap orientation, IMU spacing, opposite-side PTH
// ---------------------------------------------------------------------------

struct DecouplingOrientationOptions {
    double max_ic_distance_um = 6000.0;
    double min_asymmetry_um = 50.0;
    std::vector<std::string> ground_nets;  // empty => auto-detect GND-like nets
};

struct DecouplingOrientationFinding {
    std::string cap_ref;
    std::string ic_ref;
    std::string gnd_net;
    std::string power_net;
    Vec2 gnd_pad_pos_um{};
    Vec2 power_pad_pos_um{};
    Vec2 target_gnd_pos_um{};
    double gnd_to_target_um = 0.0;
    double power_to_target_um = 0.0;
    bool oriented_ok = true;
    std::string reason;
};

struct DecouplingOrientationReport {
    int checked_caps = 0;
    int inverted_caps = 0;
    std::vector<DecouplingOrientationFinding> findings;
};

DecouplingOrientationReport audit_decoupling_cap_orientation(
    const KiCadPcb& pcb,
    const DecouplingOrientationOptions& opt = {});

struct ImuSpacingOptions {
    double min_inductor_distance_um = 15000.0;
    double recommended_inductor_distance_um = 20000.0;
    double min_high_current_distance_um = 15000.0;
    double high_current_threshold_a = 2.0;
    std::vector<std::string> imu_refs;
    std::vector<std::string> inductor_refs;
    std::vector<std::string> high_current_nets;
};

struct ImuSpacingFinding {
    std::string imu_ref;
    std::string hazard_kind;  // "buck_inductor" or "high_current_copper"
    std::string hazard_ref;
    std::string layer;
    Vec2 imu_pos_um{};
    Vec2 hazard_pos_um{};
    double distance_um = 0.0;
    double min_required_um = 0.0;
    double recommended_um = 0.0;
    std::string severity = "warning";  // "error" (< min) or "warning" (< recommended)
    std::string reason;
};

struct ImuSpacingReport {
    int checked_imus = 0;
    int checked_inductors = 0;
    int checked_high_current_nets = 0;
    std::vector<ImuSpacingFinding> findings;
};

ImuSpacingReport audit_imu_spacing(
    const KiCadPcb& pcb,
    const std::vector<NetCurrentSpec>& current_specs = {},
    const ImuSpacingOptions& opt = {});

struct OppositeSidePthOptions {
    double pth_margin_um = 400.0;  // +0.4 mm expansion around opposite-side PTH pads
    std::vector<std::pair<std::string, std::string>> allowed_overlaps;
};

struct OppositeSidePthFinding {
    std::string pth_ref;
    std::string pth_pad;
    std::string opposite_ref;
    std::string pth_side;
    std::string opposite_side;
    Vec2 pth_pos_um{};
    double clearance_um = 0.0;
    double required_margin_um = 400.0;
    std::string reason;
};

struct OppositeSidePthReport {
    int checked_pth_pads = 0;
    int suppressed_by_allow_list = 0;
    std::vector<OppositeSidePthFinding> findings;
};

OppositeSidePthReport audit_opposite_side_pth_overlaps(
    const KiCadPcb& pcb,
    const OppositeSidePthOptions& opt = {});

// ---------------------------------------------------------------------------
// 5. DRC zone violation localization & joined power-net thin-run listing
// ---------------------------------------------------------------------------

struct ZoneDrcViolationInput {
    std::string type;
    std::string severity = "error";
    std::string description;
    std::string net_name;
    std::string layer;
    std::string zone_uuid;
    Vec2 reported_pos_um{};
};

struct LocalizedZoneDrcViolation {
    std::string type;
    std::string severity;
    std::string description;
    std::string net_name;
    std::string layer;
    std::string zone_uuid;
    Vec2 original_pos_um{};
    Vec2 localized_pos_um{};
    std::string nearest_pad_ref;
    std::string nearest_pad_number;
    double distance_from_reported_um = 0.0;
    bool localized_to_pad = false;
};

std::vector<LocalizedZoneDrcViolation> localize_kicad_drc_zone_violations(
    const KiCadPcb& pcb,
    const std::vector<ZoneDrcViolationInput>& violations);

struct PowerThinRunOptions {
    std::vector<std::string> power_nets;   // empty => auto-detect power/ground nets
    double thin_width_threshold_um = 500.0;
    double connect_tol_um = 2.0;
};

struct PowerThinRun {
    std::string net_name;
    std::string layer;
    double narrowest_width_um = 0.0;
    double total_length_um = 0.0;
    Box bbox_um{};
    int segment_count = 0;
    bool sole_path_to_load = false;
    std::vector<std::string> affected_load_pads;
};

struct PowerThinRunReport {
    double threshold_um = 500.0;
    std::vector<PowerThinRun> runs;
};

PowerThinRunReport list_power_net_thin_runs(
    const KiCadPcb& pcb,
    const PowerThinRunOptions& opt = {});

}  // namespace kr
