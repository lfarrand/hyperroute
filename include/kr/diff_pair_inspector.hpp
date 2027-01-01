// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Read-only differential-pair delay, signed skew, impedance, reference-copper,
// and return-via inspector on native KiCad .kicad_pcb boards (plan item 58 / Step D3).
//
// Conventions:
//  * Strictly read-only: inspecting a .kicad_pcb never modifies the board or file.
//  * Internal lengths and coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down); serialized JSON reports explicit units
//    (mm, ps, ohm, percent) with schema_version = 1.
//  * Signed mismatch convention is always P minus N (positive => P is longer/later).
//  * Every check produces its own independent result (pass, fail, unavailable,
//    or deferred) with explicit missing-input reasons — never guessed.
//  * Analytical stackup estimates are explicitly labeled "estimated" and never
//    conflated with hardware-calibrated propagation delays ("calibrated").

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/phase_path.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/zone_fill_check.hpp"

namespace kr {

constexpr int kDiffPairReportSchemaVersion = 1;

const char* check_status_name(CheckStatus status);

enum class DelayCalibrationStatus {
    Unavailable,
    Estimated,
    PartiallyCalibrated,
    Calibrated,
};

const char* delay_calibration_status_name(DelayCalibrationStatus status);

// Optional de-embedded per-layer propagation calibration (e.g. from TDR/VNA coupon).
struct LayerDelayCalibration {
    std::string layer;
    double ps_per_mm = 0.0;
    double uncertainty_percent = 2.0;
    std::string source;
};

struct ViaDelayCalibration {
    std::string from_layer;
    std::string to_layer;
    double delay_ps = 0.0;
    double uncertainty_percent = 5.0;
    std::string source;
};

struct PairDelayCalibration {
    std::string source;
    double default_uncertainty_percent = 2.0;
    std::vector<LayerDelayCalibration> layers;
    std::vector<ViaDelayCalibration> vias;
};

// Lossless board-property encoding/decoding for optional calibrated propagation delays.
KiCadBoardProperty encode_layer_delay_calibration_property(const PairDelayCalibration& cal);
std::optional<PairDelayCalibration> decode_layer_delay_calibration_property(
    const KiCadBoardProperty& prop, std::string* error = nullptr);
std::optional<PairDelayCalibration> read_layer_delay_calibration_from_pcb(
    const KiCadPcb& pcb, std::vector<std::string>* warnings = nullptr);

struct DiffPairInspectOptions {
    // Coupled-geometry classification tolerances (matching diff_pair_router defaults).
    double gap_tolerance_um = 50.0;
    double angle_tolerance_deg = 5.0;

    // Profile sampling step along each routed span (exact span endpoints and projected
    // mate breakpoints are always included regardless of this step).
    double sample_step_um = 250.0;

    // Maximum allowed distance from a signal via changing reference planes to a nearby
    // reference-net stitching via or through-hole return pin.
    double return_via_max_distance_um = 2500.0;

    // Load companion .kicad_pro and .kicad_dru files when inspecting from a file path.
    bool load_companion_rules = true;

    // Optional hardware-calibrated propagation delays; if unset, any board property
    // calibration is read, otherwise delays are marked "estimated" from stackup.
    std::optional<PairDelayCalibration> calibration;

    // Optional user budget overrides (take precedence over intent/rule budgets when set).
    std::optional<double> edge_rate_ps;
    std::optional<double> skew_limit_ps;
    std::optional<double> skew_limit_um;
    std::optional<double> uncoupled_length_limit_um;
    std::optional<double> target_impedance_ohm;
    std::optional<double> impedance_tolerance_ohm;

    // Optional trunk, breakout, and narrow-leg limit overrides (take precedence over intent limits when set).
    std::optional<double> trunk_width_um;
    std::optional<double> trunk_gap_um;
    std::optional<double> breakout_width_um;
    std::optional<double> max_breakout_um;
    std::optional<double> max_leg_length_um;
    std::optional<double> max_narrow_share;
    std::optional<std::vector<std::string>> narrow_leg_layers;

    // Apply the conformal mask model only where the stackup gives thickness and permittivity.
    bool model_solder_mask = false;
    // Set the effective return diameter to include the via barrel mismatch delay.
    std::optional<double> via_return_diameter_um;
    double via_reference_impedance_ohm = 50.0;
    std::optional<PhaseLimits> dynamic_phase;
};

struct CheckResult {
    CheckStatus status = CheckStatus::Unavailable;
    std::string summary;
    std::string unavailable_reason;
    int findings_count = 0;
};

struct PairUncoupledTotal {
    std::string rule;
    std::string severity;
    std::optional<double> limit_um;
    double length_p_um = 0.0;
    double length_n_um = 0.0;
    double credited_n_um = 0.0;
    double total_um = 0.0;
    CheckResult check;
};

struct PeakMismatchLocation {
    bool valid = false;
    double signed_value = 0.0;  // um for length peak, ps for delay peak (P minus N)
    double abs_value = 0.0;
    std::string sign = "0";     // "+", "-", or "0"
    std::string leg = "pair";   // "P" if P > N, "N" if N > P, "pair" if 0
    std::string layer;
    Vec2 pos_um;
    double distance_from_source_um = 0.0;
    Vec2 leg_p_pos_um;
    double leg_p_distance_from_source_um = 0.0;
    Vec2 leg_n_pos_um;
    double leg_n_distance_from_source_um = 0.0;
};

struct UncoupledRun {
    std::string leg;  // "P" or "N"
    std::string layer;
    Vec2 start_um;
    Vec2 end_um;
    Vec2 mid_um;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    double length_um = 0.0;
    bool exceeds_limit = false;
};

struct NarrowLegRun {
    std::string leg;  // "P" or "N"
    std::string layer;
    double min_width_um = 0.0;
    double max_width_um = 0.0;
    Vec2 start_um;
    Vec2 end_um;
    Vec2 mid_um;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    double length_um = 0.0;
    double max_anchor_distance_um = 0.0;
    bool layer_permitted = true;
    bool exceeds_breakout_limit = false;
    bool exceeds_leg_length_limit = false;
};

struct SkewProfileSample {
    std::string layer;
    bool coupled = false;
    Vec2 leg_p_pos_um;
    double leg_p_dist_um = 0.0;
    Vec2 leg_n_pos_um;
    double leg_n_dist_um = 0.0;
    double signed_length_mismatch_um = 0.0;
    std::optional<double> signed_delay_skew_ps;
};

struct ImpedanceSample {
    std::string leg;  // "P" or "N"
    std::string layer;
    Vec2 pos_um;
    double distance_from_source_um = 0.0;
    bool coupled = false;
    double width_um = 0.0;
    std::optional<double> gap_um;
    std::string topology = "unknown";  // "microstrip", "stripline", "unknown"
    bool available = false;
    std::optional<double> z0_ohm;
    std::optional<double> z_diff_ohm;
    std::optional<double> effective_er;
    std::optional<bool> in_band;
    std::string unavailable_reason;
};

struct ImpedanceOutOfBandSpan {
    std::string leg;  // "P" or "N"
    std::string layer;
    bool coupled = false;
    Vec2 start_um;
    Vec2 end_um;
    Vec2 mid_um;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    double length_um = 0.0;
    double min_z_diff_ohm = 0.0;
    double max_z_diff_ohm = 0.0;
    double target_min_ohm = 0.0;
    double target_max_ohm = 0.0;
    std::string reason;
};

struct LayerPropagationInfo {
    std::string layer;
    std::string topology = "unknown";
    std::optional<double> effective_er;
    double ps_per_mm = 0.0;
    DelayCalibrationStatus calibration_status = DelayCalibrationStatus::Estimated;
    std::string source;
};

struct LayerTransitionReport {
    std::string leg;  // "P" or "N"
    std::string from_layer;
    std::string to_layer;
    Vec2 position_um;
    double distance_from_source_um = 0.0;
    std::string via_type = "through";
    std::optional<double> barrel_length_um;
    std::optional<double> via_delay_ps;
    bool transition_permitted = true;
    std::string transition_note;
    bool return_via_required = false;
    bool return_via_found = false;
    std::optional<double> nearest_return_via_um;
    std::string nearest_return_via_net;
    std::optional<Vec2> nearest_return_via_pos_um;
    CheckStatus status = CheckStatus::Unavailable;
    std::string reason;
};

struct SplitReferenceFinding {
    std::string leg;
    std::string layer;
    std::string reference_layer;
    Vec2 start_um;
    Vec2 end_um;
    Vec2 mid_um;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    std::string reason;
};

enum class InspectorFindingKind {
    BreakoutLengthExceeded,
    DelaySkewExceeded,
    ImpedanceOutOfBand,
    LengthSkewExceeded,
    MissingReturnVia,
    NarrowLegLayerForbidden,
    NarrowLegShareExceeded,
    OpenLeg,
    PolarityCrossing,
    ReferenceCopperGap,
    SplitReferencePlane,
    TrunkWidthViolation,
    UncoupledRunExceeded,
    UncoupledTotalExceeded,
    UnpermittedViaTransition,
};

const char* inspector_finding_kind_name(InspectorFindingKind kind);

struct InspectorFinding {
    std::string kind;
    std::string check;
    std::string severity = "error";  // "error", "warning", "info"
    std::string leg;                 // "P", "N", or "pair"
    std::string layer;
    Vec2 pos_um;
    std::optional<Vec2> start_um;
    std::optional<Vec2> end_um;
    double distance_from_source_um = 0.0;
    std::optional<double> end_distance_from_source_um;
    std::optional<double> length_um;
    std::string summary;
};

struct LegGeometryReport {
    std::string leg;
    std::string net_name;
    bool complete = false;
    bool has_branches = false;
    double copper_length_um = 0.0;
    double source_package_length_um = 0.0;
    double load_package_length_um = 0.0;
    double package_length_um = 0.0;
    double effective_length_um = 0.0;  // copper_length_um + package_length_um (stackup-independent)
    std::optional<double> via_barrel_length_um;
    double coupled_length_um = 0.0;
    double coupled_fraction = 0.0;
    double longest_uncoupled_um = 0.0;
    int via_count = 0;
    std::vector<std::string> errors;
};

struct LegDelayReport {
    std::string leg;
    bool available = false;
    double copper_delay_ps = 0.0;
    double via_delay_ps = 0.0;
    double source_package_delay_ps = 0.0;
    double load_package_delay_ps = 0.0;
    double package_delay_ps = 0.0;
    std::string package_delay_source = "none";  // "die_delay", "estimated_from_die_length", "mixed", "none"
    double total_delay_ps = 0.0;
};

struct DiffPairInspectReport {
    int schema_version = kDiffPairReportSchemaVersion;
    bool read_only = true;

    DiffPairIntent intent;
    CheckStatus overall_status = CheckStatus::Unavailable;

    // Effective user budgets and parameters echoed in the report.
    std::optional<double> edge_rate_ps;
    std::optional<double> skew_budget_ps;
    std::optional<double> skew_budget_um;
    std::optional<double> uncoupled_length_limit_um;
    std::optional<double> target_impedance_ohm;
    std::optional<double> impedance_tolerance_ohm;
    std::optional<double> target_width_um;
    std::optional<double> target_gap_um;
    std::optional<double> trunk_width_um;
    std::optional<double> trunk_gap_um;
    std::optional<double> breakout_width_um;
    std::optional<double> max_breakout_um;
    std::optional<double> max_leg_length_um;
    std::optional<double> max_narrow_share;
    bool narrow_leg_layers_specified = false;
    std::vector<std::string> narrow_leg_layers;
    double gap_tolerance_um = 50.0;
    double return_via_max_distance_um = 2500.0;

    // Independent per-check verdicts.
    CheckResult check_connectivity;
    CheckResult check_length_skew;
    CheckResult check_delay_skew;
    CheckResult check_uncoupled_length;
    std::vector<PairUncoupledTotal> uncoupled_totals;
    CheckResult check_trunk_and_breakout;
    CheckResult check_impedance_band;
    CheckResult check_reference_copper;
    CheckResult check_return_vias;
    CheckResult check_crosstalk_screening;

    // Geometric findings (preserved identically even when stackup is removed).
    bool geometry_complete = false;
    bool polarity_preserved = false;
    LegGeometryReport leg_p;
    LegGeometryReport leg_n;
    double end_to_end_copper_mismatch_um = 0.0;   // P - N
    double end_to_end_package_mismatch_um = 0.0;  // P - N
    double end_to_end_length_mismatch_um = 0.0;   // P - N (copper + package)
    PeakMismatchLocation peak_local_length_mismatch;
    double combined_coupled_fraction = 0.0;
    double max_uncoupled_length_um = 0.0;
    std::vector<UncoupledRun> uncoupled_runs;
    std::vector<PairWidthLayerLength> length_by_width_layer;
    std::vector<NarrowLegRun> narrow_leg_runs;
    double leg_p_narrow_length_um = 0.0;
    double leg_n_narrow_length_um = 0.0;
    double leg_p_narrow_share = 0.0;
    double leg_n_narrow_share = 0.0;
    double combined_narrow_share = 0.0;
    double max_breakout_distance_um = 0.0;
    double max_narrow_leg_length_um = 0.0;
    std::vector<SkewProfileSample> skew_profile;
    // Keep the exact stations separate from the display samples.
    std::vector<PhaseStation> phase_path;
    std::optional<DynamicPhase> dynamic_phase;

    // Delay & skew model outputs.
    bool delay_available = false;
    std::string delay_unavailable_reason;
    DelayCalibrationStatus delay_calibration_status = DelayCalibrationStatus::Unavailable;
    std::string delay_calibration_source;
    std::optional<double> delay_uncertainty_percent;
    LegDelayReport delay_p;
    LegDelayReport delay_n;
    std::optional<double> end_to_end_delay_skew_ps;  // P - N
    std::optional<double> end_to_end_abs_delay_skew_ps;
    std::optional<double> skew_fraction_of_edge_rate;
    PeakMismatchLocation peak_local_delay_skew;
    std::vector<LayerPropagationInfo> layer_propagation;

    // Impedance profile & band evaluation.
    bool impedance_available = false;
    std::string impedance_unavailable_reason;
    DelayCalibrationStatus impedance_calibration_status = DelayCalibrationStatus::Unavailable;
    std::optional<double> impedance_uncertainty_percent;
    std::optional<double> min_z_diff_ohm;
    std::optional<double> max_z_diff_ohm;
    std::optional<double> mean_z_diff_ohm;
    std::vector<ImpedanceSample> impedance_samples;
    std::vector<ImpedanceOutOfBandSpan> impedance_out_of_band_spans;

    // Reference copper & return-via findings.
    std::vector<ReferencePlaneGap> reference_gaps;
    std::vector<SplitReferenceFinding> split_reference_findings;
    std::vector<LayerTransitionReport> layer_transitions;

    // Unified finding list for UI table & copper highlighting.
    std::vector<InspectorFinding> findings;

    // Model assumptions, missing inputs, and warnings.
    std::vector<std::string> model_assumptions;
    std::vector<std::string> missing_inputs;
    std::vector<std::string> warnings;
    ZoneFillCheckReport zone_fill_check;
};

// Aggregate routed copper length by (layer, width_um) in deterministic board layer order.
std::vector<PairWidthLayerLength> summarize_pair_length_by_width_layer(
    const KiCadPcb& pcb, const RoutedPairView& view,
    std::optional<double> trunk_width_um = std::nullopt);

// Resolve a declared pair by name (explicit board property first, then naming-convention
// discovery, then matching net_p/net_n of any discovered pair) and resolve its endpoints.
bool resolve_declared_diff_pair(const KiCadPcb& pcb, std::string_view pair_name,
                                DiffPairIntent& out_intent, std::string* error = nullptr);

// Inspect an already-routed declared differential pair without modifying `pcb`.
DiffPairInspectReport inspect_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                        const KiCadDesignRules* rules = nullptr,
                                        const DiffPairInspectOptions& options = {});

// Convenience wrapper: look up `pair_name` on `pcb` and inspect it (read-only).
DiffPairInspectReport inspect_diff_pair_by_name(const KiCadPcb& pcb, std::string_view pair_name,
                                                const KiCadDesignRules* rules = nullptr,
                                                const DiffPairInspectOptions& options = {});

// Read-only file wrapper: opens `pcb_path` without modifying a single byte on disk.
DiffPairInspectReport inspect_diff_pair_file(const std::string& pcb_path,
                                             std::string_view pair_name,
                                             const DiffPairInspectOptions& options = {});

// List the native and declared pair names for the independent KiCad check (item 447).
std::string diff_pair_inventory_json(const KiCadPcb& pcb);

// Serialize `report` to deterministic versioned JSON (schema_version = 1) with explicit units.
std::string format_diff_pair_report_json(const DiffPairInspectReport& report);

}  // namespace kr
