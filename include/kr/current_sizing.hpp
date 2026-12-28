// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Per-layer copper-weight awareness and steady-state IPC-2152 / empirical-fit
// current-to-width sizing estimator (plan item 17 / Step W2).
//
// Conventions:
//  * All lengths are in micrometres (um) unless suffixed with _mm, _m, or _mil.
//  * Cross-sectional areas are in mm^2, m^2, or mil^2 as explicitly named.
//  * Currents are in Amperes (A), temperatures in degrees Celsius (C) / Kelvin (K).
//  * Every estimate carries explicit assumptions, valid range, and copper-thickness
//    provenance (Stackup vs DefaultFallback — never silent).
//  * Out-of-range, non-positive, or non-finite inputs are marked unresolved rather
//    than silently clamped or passed.
//  * All arithmetic is deterministic and independent of machine, OS, or thread count.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// Physical & standard constants
// ---------------------------------------------------------------------------

// Metric copper weight convention matching KiCad stackups: 1 oz/ft^2 = 35.0 um.
inline constexpr double kCopperOzToUm = 35.0;
inline constexpr double kDefaultOuterThicknessUm = 35.0;    // 1.0 oz outer fallback
inline constexpr double kDefaultInnerThicknessUm = 17.5;    // 0.5 oz inner fallback
inline constexpr double kDefaultDeltaTC = 10.0;             // 10 C allowed rise above ambient
inline constexpr double kDefaultAmbientTC = 25.0;           // 25 C nominal still-air ambient
inline constexpr double kDefaultViaPlatingUm = 20.0;        // IPC-6012 Class 2 min average barrel plating
inline constexpr double kDefaultBoardThicknessUm = 1600.0;  // 1.6 mm IPC-2152 reference board thickness

// Annealed / electrodeposited PCB copper (IEC 60028 100% IACS) at 20 C.
inline constexpr double kCopperResistivity20COhmM = 1.7241e-8;
inline constexpr double kCopperTempCoeffPerC = 0.00393;

// Conservative envelope of IPC-2152 Figure 5-1 Universal Chart (still air, no plane,
// 1.6 mm FR-4 baseline): I = k * f_cool * (delta_t_c ^ b) * (area_mil2 ^ c).
inline constexpr double kIpc2152UniversalK = 0.0470;
inline constexpr double kIpc2152UniversalDeltaTExp = 0.44;
inline constexpr double kIpc2152UniversalAreaExp = 0.63;
inline constexpr double kIpc2152DefaultOuterCooling = 1.0;
inline constexpr double kIpc2152DefaultInnerCooling = 0.85;

// Plan Item 17 empirical fit: I = K * sqrt(t_mm) * w_mm^0.64 * sqrt(delta_t_c).
inline constexpr double kItem17EmpiricalDefaultK = 3.3;
inline constexpr double kItem17EmpiricalWidthExp = 0.64;

inline constexpr double kUmPerMil = 25.4;

// ---------------------------------------------------------------------------
// Per-layer copper thickness resolution (KiCadStackup integration)
// ---------------------------------------------------------------------------

enum class ThicknessSource {
    Stackup,          // Exact thickness_um read from KiCadStackup::find_copper(layer)
    DefaultFallback,  // Flagged default (35.0 um outer / 17.5 um inner) when stackup omits it
    ExplicitOverride, // Caller-supplied finished thickness without stackup lookup
};

const char* thickness_source_name(ThicknessSource source);

struct LayerCopperThickness {
    std::string layer;
    bool is_outer = true;
    double nominal_thickness_um = 0.0;
    double finished_thickness_um = 0.0;
    double etch_finish_factor = 1.0;
    ThicknessSource source = ThicknessSource::DefaultFallback;
    bool valid = false;
    std::string note;
};

// Resolve copper thickness for `layer` from `stackup`.
// Returns exact thickness_um from KiCadStackup::find_copper(layer) when present and valid,
// or explicitly flagged DefaultFallback (35.0 um outer / 17.5 um inner) when missing.
// Applies optional `etch_finish_factor` to compute `finished_thickness_um`.
LayerCopperThickness resolve_layer_copper_thickness_um(
    const KiCadStackup& stackup,
    std::string_view layer,
    bool is_outer,
    double etch_finish_factor = 1.0);

// ---------------------------------------------------------------------------
// Hard width floors and SES tick ceiling rounding (docs/POWER_CURRENT.md)
// ---------------------------------------------------------------------------

struct WidthFloorResult {
    bool resolved = false;
    double required_um = 0.0;       // max(nominal_um, hard_floor_um, electrical_width_um)
    double encoded_um = 0.0;        // ses_ticks / units_per_um (>= required_um)
    std::int64_t ses_ticks = 0;     // ceil(required_um * units_per_um)
    double units_per_um = 10.0;
    std::string governing_source;   // "nominal", "hard_floor", or "electrical"
    std::string unresolved_reason;
};

// Combine nominal width, hard fabricator floor, and electrical width via max(),
// then round UP to integer SES resolution ticks (never down) and verify encoded_um >= required_um.
WidthFloorResult apply_width_floors_and_ses_ceil(
    double nominal_um,
    double hard_floor_um,
    double electrical_width_um,
    double units_per_um = 10.0);

// ---------------------------------------------------------------------------
// Copper resistivity and steady-state resistive loss
// ---------------------------------------------------------------------------

// Copper electrical resistivity rho(T) in ohm*m for T in [-55 C, 260 C].
// Returns std::nullopt for non-finite or out-of-range temperatures.
std::optional<double> copper_resistivity_ohm_m(double temp_c);

struct ResistiveLossResult {
    bool resolved = false;
    double temp_c = 0.0;
    double resistivity_ohm_m = 0.0;
    double area_m2 = 0.0;
    double resistance_ohm_per_m = 0.0;
    double loss_w_per_m = 0.0;          // I^2 * rho / (w * t) in W/m
    double voltage_drop_v_per_m = 0.0;  // I * rho / (w * t) in V/m
    std::string unresolved_reason;
};

// Compute steady-state Joule heating loss per metre: I^2 * rho(T_amb + delta_t_c) / (w * t).
ResistiveLossResult compute_resistive_loss(
    double current_a,
    double width_um,
    double thickness_um,
    double ambient_temp_c = kDefaultAmbientTC,
    double delta_t_c = kDefaultDeltaTC);

// ---------------------------------------------------------------------------
// Trace current-to-width and ampacity models
// ---------------------------------------------------------------------------

enum class SizingModel {
    Ipc2152Universal,    // Conservative IPC-2152 Fig 5-1 Universal Chart model
    EmpiricalFitItem17,  // Plan item 17 empirical fit: I = K * sqrt(t_mm) * w_mm^0.64 * sqrt(delta_t_c)
};

const char* sizing_model_name(SizingModel model);

struct ValidRange {
    double min_current_a = 0.01;
    double max_current_a = 50.0;
    double min_width_um = 25.0;          // 0.025 mm (~1 mil)
    double max_width_um = 100000.0;      // 100 mm
    double min_thickness_um = 8.75;      // 0.25 oz
    double max_thickness_um = 210.0;     // 6.0 oz
    double min_area_mil2 = 1.0;          // IPC-2152 Fig 5-1 lower chart bound
    double max_area_mil2 = 2000.0;       // IPC-2152 Universal Chart upper bound
    double min_delta_t_c = 1.0;          // 1 K
    double max_delta_t_c = 100.0;        // 100 K
    double min_ambient_c = -40.0;
    double max_ambient_c = 125.0;
    double max_copper_temp_c = 150.0;    // ambient + delta_t guard (standard FR-4 Tg envelope)
};

struct SizingAssumptions {
    std::string model_name;
    std::string model_version;
    std::string thermal_environment;
    std::string layer_role;              // "outer" or "inner"
    std::string layer_name;              // optional canonical KiCad layer name
    double ambient_temp_c = kDefaultAmbientTC;
    double delta_t_c = kDefaultDeltaTC;
    double copper_temp_c = kDefaultAmbientTC + kDefaultDeltaTC;
    double copper_resistivity_ohm_m = 0.0;
    double nominal_thickness_um = 0.0;
    double finished_thickness_um = 0.0;
    double etch_finish_factor = 1.0;
    ThicknessSource thickness_source = ThicknessSource::ExplicitOverride;
    double cooling_factor = 1.0;
    double plane_coupling_factor = 1.0;
    double adjacent_plane_distance_um = 0.0;
    std::string adjacent_plane_layer;
    std::string plane_coupling_note;
    double empirical_k = kItem17EmpiricalDefaultK;
    ValidRange valid_range;
    std::vector<std::string> notes;
};

struct CurrentSizingConfig {
    SizingModel model = SizingModel::Ipc2152Universal;
    double delta_t_c = kDefaultDeltaTC;
    double ambient_temp_c = kDefaultAmbientTC;
    double outer_cooling_factor = kIpc2152DefaultOuterCooling;
    double inner_cooling_factor = kIpc2152DefaultInnerCooling;
    double etch_finish_factor = 1.0;
    double empirical_k = kItem17EmpiricalDefaultK;
    // Optional IPC-2152 adjacent continuous reference plane thermal-coupling modifier.
    // Off by default to preserve the conservative no-plane Universal Chart baseline.
    bool enable_plane_coupling = false;
    std::optional<double> adjacent_plane_distance_um;
    std::optional<double> adjacent_plane_copper_um;
    std::vector<std::string> reference_plane_layers;
    ValidRange valid_range;
    bool adjacent_only = false;

    void use_current_planes(const std::vector<std::string>& layers);
};

struct AdjacentPlaneCoupling {
    bool resolved = false;
    bool applied = false;
    std::string trace_layer;
    std::string nearest_plane_layer;
    double distance_um = 0.0;
    double plane_copper_um = 0.0;
    double ampacity_multiplier = 1.0;
    std::string note;
};

// Resolve distance to the nearest continuous reference plane using
// KiCadStackup::dielectrics_between() and compute the conservative IPC-2152
// adjacent-plane thermal-coupling ampacity multiplier (>= 1.0).
AdjacentPlaneCoupling resolve_adjacent_plane_coupling(
    const KiCadStackup& stackup,
    std::string_view trace_layer,
    const std::vector<std::string>& reference_plane_layers = {},
    std::optional<double> explicit_distance_um = std::nullopt,
    std::optional<double> explicit_plane_copper_um = std::nullopt,
    bool adjacent_only = false);

struct LayerSpecInput {
    std::string layer_name;
    bool is_outer = true;
};

struct LayerWidthStep {
    std::string layer_name;
    bool is_outer = true;
    double copper_thickness_um = 0.0;
    ThicknessSource thickness_source = ThicknessSource::DefaultFallback;
    double plane_coupling_factor = 1.0;
    double electrical_width_um = 0.0;
    double required_width_um = 0.0;
    double ampacity_a = 0.0;
    bool resolved = false;
    std::string unresolved_reason;
};

struct BranchWidthStep {
    std::string net;
    std::string from_pin;
    std::string to_pin;
    double current_a = 0.0;
    double temp_rise_c = kDefaultDeltaTC;
    double ambient_temp_c = kDefaultAmbientTC;
    bool is_aggregate = false;
    std::vector<LayerWidthStep> per_layer;
    double min_layer_width_um = 0.0;
    double max_layer_width_um = 0.0;
    bool resolved = false;
    std::string unresolved_reason;
};

// Compute deterministic per-layer stepped trace widths for one branch or net demand,
// applying per-layer copper weight, optional IPC-2152 plane coupling, hard floors,
// and SES tick ceiling rounding independently on each layer.
BranchWidthStep compute_layer_width_steps(
    std::string_view net,
    double current_a,
    const KiCadStackup& stackup,
    const std::vector<LayerSpecInput>& layers,
    double nominal_width_um,
    double hard_floor_um,
    const CurrentSizingConfig& cfg = {},
    double units_per_um = 10.0,
    std::string_view from_pin = {},
    std::string_view to_pin = {},
    bool is_aggregate = false);

struct TraceSizingResult {
    bool resolved = false;
    double current_a = 0.0;
    double width_um = 0.0;
    double cross_section_mm2 = 0.0;
    double cross_section_mil2 = 0.0;
    double resistivity_ohm_m = 0.0;
    double resistance_ohm_per_m = 0.0;
    double resistive_loss_w_per_m = 0.0;
    double voltage_drop_v_per_m = 0.0;
    SizingAssumptions assumptions;
    std::string unresolved_reason;
};

// Inverse sizing: required finished trace width (um) for continuous `current_a`.
// Marks non-positive, non-finite, or out-of-range inputs as unresolved.
TraceSizingResult required_width_um(
    double current_a,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg = {});

// Forward sizing: steady-state ampacity (A) for a uniform finished trace of width `width_um`.
TraceSizingResult ampacity_a(
    double width_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg = {});

// Stackup-integrated wrappers that resolve copper thickness via KiCadStackup and
// record ThicknessSource::Stackup vs ThicknessSource::DefaultFallback in assumptions.
TraceSizingResult required_width_for_layer_um(
    double current_a,
    const KiCadStackup& stackup,
    std::string_view layer,
    bool is_outer,
    const CurrentSizingConfig& cfg = {});

TraceSizingResult ampacity_for_layer_a(
    double width_um,
    const KiCadStackup& stackup,
    std::string_view layer,
    bool is_outer,
    const CurrentSizingConfig& cfg = {});

// Plan Item 17 standalone empirical fit helpers (I = K * sqrt(t_mm) * w_mm^0.64 * sqrt(delta_t_c)).
// Convenience wrappers over CurrentSizingConfig{SizingModel::EmpiricalFitItem17}.
TraceSizingResult empirical_fit_ampacity_a(
    double width_mm,
    double thickness_mm,
    double delta_t_c,
    double k = kItem17EmpiricalDefaultK,
    double ambient_temp_c = kDefaultAmbientTC);

TraceSizingResult empirical_fit_required_width_mm(
    double current_a,
    double thickness_mm,
    double delta_t_c,
    double k = kItem17EmpiricalDefaultK,
    double ambient_temp_c = kDefaultAmbientTC);

// ---------------------------------------------------------------------------
// Via-barrel ampacity and required via count
// ---------------------------------------------------------------------------

struct ViaBarrelSpec {
    double drill_um = 300.0;                     // finished hole diameter (um)
    double plating_thickness_um = kDefaultViaPlatingUm;  // barrel copper wall thickness (um)
    double barrel_span_length_um = kDefaultBoardThicknessUm;  // conducting barrel interval length (um)
    ThicknessSource span_source = ThicknessSource::ExplicitOverride;
    std::string from_layer;
    std::string to_layer;
    bool copper_filled = false;
};

struct ViaBarrelAmpacityResult {
    bool resolved = false;
    double ampacity_a = 0.0;
    double barrel_area_mm2 = 0.0;
    double barrel_area_mil2 = 0.0;
    double barrel_span_length_um = 0.0;
    double length_derating_factor = 1.0;
    double resistivity_ohm_m = 0.0;
    double barrel_resistance_ohm = 0.0;
    double barrel_loss_w = 0.0;
    double barrel_voltage_drop_v = 0.0;
    ThicknessSource span_source = ThicknessSource::ExplicitOverride;
    SizingAssumptions assumptions;
    std::string unresolved_reason;
};

struct ViaCountResult {
    bool resolved = false;
    int required_vias = 0;
    double per_via_ampacity_a = 0.0;
    double effective_per_via_ampacity_a = 0.0;
    double parallel_sharing_factor = 1.0;
    double total_capacity_a = 0.0;
    ViaBarrelAmpacityResult single_via;
    std::string unresolved_reason;
};

// Resolve conducting via barrel span length (um) between `from_layer` and `to_layer`
// from `KiCadStackup` (0.5 * (t_a + t_b) + intermediate copper + intermediate dielectrics).
// Returns std::nullopt if stackup lacks the layers or positive dielectric thicknesses.
std::optional<double> resolve_via_barrel_span_um(
    const KiCadStackup& stackup,
    std::string_view from_layer,
    std::string_view to_layer);

// Build a ViaBarrelSpec from KiCadStackup with explicit span source flagging
// (Stackup exact span -> Stackup board_thickness_um for full-span fallback -> DefaultFallback 1600 um).
ViaBarrelSpec make_via_barrel_spec(
    const KiCadStackup& stackup,
    std::string_view from_layer,
    std::string_view to_layer,
    double drill_um,
    double plating_thickness_um = kDefaultViaPlatingUm);

// Steady-state ampacity of one plated via barrel (thin-wall cross-section pi * drill * plating).
ViaBarrelAmpacityResult via_barrel_ampacity_a(
    const ViaBarrelSpec& spec,
    const CurrentSizingConfig& cfg = {});

// Minimum integer via count carrying `current_a` with optional `parallel_sharing_factor` in (0, 1].
ViaCountResult required_via_count(
    double current_a,
    const ViaBarrelSpec& spec,
    const CurrentSizingConfig& cfg = {},
    double parallel_sharing_factor = 1.0);

// ---------------------------------------------------------------------------
// Thermal-spoke, pour-neck, and plane-vs-trace preference helpers
// ---------------------------------------------------------------------------

struct SpokeGroupCapacityResult {
    bool resolved = false;
    int connected_spoke_count = 0;
    double total_spoke_width_um = 0.0;
    double total_cross_section_mm2 = 0.0;
    double single_spoke_min_capacity_a = 0.0;
    double aggregate_equivalent_capacity_a = 0.0;  // single equivalent strip of sum(w_i)
    double conservative_capacity_a = 0.0;          // aggregate * sharing_factor
    double sum_individual_upper_bound_a = 0.0;     // upper bound assuming independent cooling & ideal sharing
    double sharing_factor = 0.75;
    SizingAssumptions assumptions;
    std::string unresolved_reason;
};

// Uniform connected thermal spokes around one pad on a pour layer.
SpokeGroupCapacityResult spoke_group_capacity_a(
    int connected_spoke_count,
    double spoke_width_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg = {},
    double sharing_factor = 0.75);

// Asymmetric / individually measured connected thermal spokes around one pad.
SpokeGroupCapacityResult spoke_group_capacity_a(
    const std::vector<double>& connected_spoke_widths_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg = {},
    double sharing_factor = 0.75);

struct PourNeckCapacityResult {
    bool resolved = false;
    double neck_width_um = 0.0;
    double neck_length_um = 0.0;
    double cross_section_mm2 = 0.0;
    double cross_section_mil2 = 0.0;
    double capacity_a = 0.0;
    double resistance_ohm_per_m = 0.0;
    double neck_resistance_ohm = 0.0;
    SizingAssumptions assumptions;
    std::string unresolved_reason;
};

// Ampacity of a single uninterrupted pour neck of minimum cut width `neck_width_um`.
PourNeckCapacityResult pour_neck_capacity_a(
    double neck_width_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg = {},
    double neck_length_um = 0.0);

struct PlanePreferenceThresholds {
    double width_threshold_um = 1500.0;       // >= 1.5 mm trace width prefers a plane/pour
    double current_threshold_a = 2.0;         // >= 2.0 A continuous branch current prefers a plane/pour
    double width_ratio_threshold = 4.0;       // required width >= 4x default track width prefers a pour
    int fanout_pad_threshold = 8;             // >= 8 pads on one net prefers a pour even at low current
    int min_pads_for_current_pour = 2;        // minimum pads on net for current/width-triggered pour
};

struct PlanePreferenceInput {
    double max_branch_current_a = 0.0;
    double required_trace_width_um = 0.0;
    int pad_count = 0;
    int same_layer_pad_count = -1;            // -1 => assume all pads accessible on candidate pour layer
    double board_default_width_um = 250.0;
};

struct PlanePreferenceResult {
    bool resolved = false;
    bool prefer_plane = false;
    bool triggered_by_current_width = false;
    bool triggered_by_fanout = false;
    int estimated_joins_saved = 0;
    std::string reason;
    std::string unresolved_reason;
};

// Pre-route heuristic deciding whether a net should use a power plane / copper pour
// rather than ordinary traces (high current/width OR high pad fanout reducing trace joins).
PlanePreferenceResult should_prefer_plane(
    const PlanePreferenceInput& input,
    const PlanePreferenceThresholds& thresholds = {});

// ---------------------------------------------------------------------------
// CLI / file current specifications and routing-integrated sizing report (Step W3)
// ---------------------------------------------------------------------------

struct NetCurrentSpec {
    std::string net;
    double current_a = 0.0;
    double temp_rise_c = 0.0;  // 0 => inherit RouterOptions::temp_rise_c (default 10.0 C)
    double ambient_temp_c = kDefaultAmbientTC;
    std::string from_pin;      // optional "REF-PIN" for per-connection current
    std::string to_pin;        // optional "REF-PIN" for per-connection current
};

// Parse one "--net-current" specification: "NET:3.0A" or "NET:5.0A@20C" (split at last ':').
// Returns false and populates `error` on malformed or non-positive values.
bool parse_net_current_spec(
    std::string_view spec,
    NetCurrentSpec& out,
    std::string& error);

struct CurrentsFileResult {
    bool ok = false;
    std::optional<double> default_temp_rise_c;
    std::optional<double> ambient_temp_c;
    std::vector<NetCurrentSpec> specs;
    std::string error;
};

// Parse a JSON --currents-file document supporting both flat {"NET": 3.0} / {"NET": "3.0A@20C"}
// maps and structured {"temp_rise_c", "ambient_temp_c", "nets": {...}, "connections": [...]}.
CurrentsFileResult parse_currents_json(std::string_view json_text);

struct NetCurrentSizingEntry {
    std::string net;
    std::string from_pin;
    std::string to_pin;
    std::string status = "unresolved";  // "pass", "warn", "fail", or "unresolved"
    bool has_declared_current = false;
    double declared_current_a = 0.0;
    double temp_rise_c = kDefaultDeltaTC;
    double ambient_temp_c = kDefaultAmbientTC;
    std::string governing_layer;
    double copper_thickness_um = 0.0;
    std::string thickness_source = "default";  // "stackup" or "default"
    double required_width_um = 0.0;
    double effective_width_um = 0.0;
    int required_vias = 0;
    int placed_vias = 0;
    int parallel_vias_added = 0;
    double effective_ampacity_a = 0.0;
    double ampacity_margin = 0.0;
    std::string routing_choice = "trace";  // "plane" or "trace"
    bool prefer_plane = false;
    std::string plane_recommendation;
    std::string unresolved_reason;
};

struct CurrentSizingReport {
    bool enabled = false;
    double default_temp_rise_c = kDefaultDeltaTC;
    int stitching_vias_placed = 0;
    int return_vias_placed = 0;
    std::vector<NetCurrentSizingEntry> entries;
    std::vector<std::string> notes;
};

}  // namespace kr
