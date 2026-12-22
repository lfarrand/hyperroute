// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Opt-in rated heatsinks and explicit chassis contacts for steady-state
// thermal analysis (Plan Item 169).
//
// Conventions:
//  * Coordinates use micrometres (um), Y axis up.
//  * Contact areas use square millimetres (mm^2), TIM thickness uses mm,
//    thermal conductivity uses W/(m*K), thermal resistance uses K/W,
//    power uses W, and temperature uses degrees Celsius (C).
//  * Every report includes the Decision 39 simulation disclaimer:
//    "simulation, not validated against a measurement".
//  * An unconfirmed, blocked, gapped, or zero-overlap contact earns zero
//    cooling credit and masks zero surface area.
//  * Forced-airflow curves are deferred to Plan Item 154.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

inline constexpr const char* kThermalContactsDisclaimer =
    "simulation, not validated against a measurement";

enum class ThermalContactTarget {
    CaseTop,
    BoardRegion,
};

const char* thermal_contact_target_label(ThermalContactTarget target) noexcept;

enum class ThermalSinkKind {
    RatedHeatsink,
    LumpedChassis,
};

const char* thermal_sink_type_label(ThermalSinkKind kind) noexcept;

enum class ThermalContactSeverity {
    Warning,
    Error,
};

const char* thermal_contact_severity_label(ThermalContactSeverity severity) noexcept;

enum class ThermalContactDiagCode {
    Unconfirmed,
    GapBlocked,
    ZeroOverlap,
    PartialOverlap,
    UncertainGeometry,
    CurveExtrapolated,
    LumpedChassisLimit,
    InvalidUnits,
    InvalidParameter,
    AirflowDeferred,
    MissingTarget,
};

const char* thermal_contact_code_name(ThermalContactDiagCode code) noexcept;

struct ThermalContactDiagnostic {
    ThermalContactDiagCode code = ThermalContactDiagCode::InvalidParameter;
    ThermalContactSeverity severity = ThermalContactSeverity::Warning;
    std::string subject_id;
    std::string message;
};

// One rated operating point on a natural-convection R_sa(Q) curve.
struct SinkResistancePoint {
    double power_w = 0.0;
    double r_sa_k_per_w = 0.0;
};

// Shared heatsink or lumped chassis thermal node.
struct ThermalSinkSpec {
    std::string id;
    ThermalSinkKind kind = ThermalSinkKind::RatedHeatsink;

    // Supply either a constant r_sa_k_per_w OR a piecewise-linear r_sa_curve.
    std::optional<double> r_sa_k_per_w;
    std::vector<SinkResistancePoint> r_sa_curve;

    // Explicit ambient or enclosure temperature (C).
    // enclosure_c overrides ambient_c; both override board ambient when set.
    std::optional<double> ambient_c;
    std::optional<double> enclosure_c;

    // Must remain 0.0 in Item 169; forced-airflow curves are deferred to Item 154.
    double airflow_m_per_s = 0.0;

    // Explicit unit declarations. Wrong units cause a clean validation refusal.
    std::string power_unit = "W";
    std::string resistance_unit = "K/W";
    std::string temp_unit = "C";

    std::string datasheet_source;
    std::string notes;
};

// Opt-in mechanical thermal contact from a component case or outer board face
// to a shared ThermalSinkSpec node.
struct ThermalContactSpec {
    std::string id;
    std::string sink_id;
    ThermalContactTarget target = ThermalContactTarget::CaseTop;

    // Component reference (required for CaseTop; optional label for BoardRegion).
    std::string part_ref;

    // Outer copper layer index (0 = top, L-1 = bottom) and region for BoardRegion.
    int layer = 0;
    Box region_um;

    // Declared mechanical overlap area (mm^2). Zero earns zero cooling credit.
    std::optional<double> overlap_area_mm2;

    // Interface path: direct resistance (K/W), TIM parameters, or both in series.
    std::optional<double> interface_r_k_per_w;
    std::optional<double> tim_thickness_mm;
    std::optional<double> tim_k_w_per_mk;
    std::optional<double> tim_area_mm2;

    // Mechanical contact confirmation. Defaults to false (zero cooling credit).
    bool confirmed = false;
    bool blocked = false;
    double gap_mm = 0.0;
    bool gap_filled_by_tim = false;
    bool uncertain_geometry = false;

    // Explicit unit declarations. Wrong units cause a clean validation refusal.
    std::string resistance_unit = "K/W";
    std::string thickness_unit = "mm";
    std::string conductivity_unit = "W/(m*K)";
    std::string area_unit = "mm2";

    std::string datasheet_source;
};

// Opt-in configuration attached to ThermalDcOptions or ThermalPlacementOptions.
struct ThermalContactsConfig {
    std::vector<ThermalSinkSpec> sinks;
    std::vector<ThermalContactSpec> contacts;

    // When true, solve_coupled_thermal_dc also evaluates the same board without
    // sinks and reports simulated temperature rises with and without the sink.
    bool compare_without_sink = true;

    int max_curve_rounds = 64;
    double curve_rel_tol = 1e-9;

    bool empty() const { return sinks.empty() && contacts.empty(); }
};

struct ResolvedSinkCurveEval {
    double r_sa_k_per_w = 0.0;
    double q_min_w = 0.0;
    double q_max_w = 0.0;
    bool is_curve = false;
    bool extrapolated_low = false;
    bool extrapolated_high = false;
};

struct ContactHeatFlowResult {
    std::string id;
    std::string sink_id;
    ThermalContactTarget target = ThermalContactTarget::CaseTop;
    std::string part_ref;
    int layer = 0;
    bool confirmed = false;
    bool active = false;
    double declared_overlap_mm2 = 0.0;
    double masked_area_mm2 = 0.0;
    double covered_fraction = 0.0;
    double interface_r_k_per_w = 0.0;
    double heat_flow_w = 0.0;
    double contact_temp_c = 0.0;
    double sink_temp_c = 0.0;
    std::string datasheet_source;
};

struct SinkNodeResult {
    std::string id;
    ThermalSinkKind kind = ThermalSinkKind::RatedHeatsink;
    double ref_temp_c = 25.0;
    std::string ref_temp_source;
    double node_temp_c = 25.0;
    double node_temp_k = 298.15;
    double node_rise_c = 0.0;
    double total_heat_in_w = 0.0;
    double total_heat_out_w = 0.0;
    double energy_residual_w = 0.0;
    double effective_r_sa_k_per_w = 0.0;
    bool is_curve = false;
    bool extrapolated_low = false;
    bool extrapolated_high = false;
    double curve_q_min_w = 0.0;
    double curve_q_max_w = 0.0;
    std::string datasheet_source;
};

struct PartSinkComparison {
    std::string ref;
    double board_rise_with_sink_c = 0.0;
    double board_rise_without_sink_c = 0.0;
    double board_rise_delta_c = 0.0;
    std::optional<double> junction_rise_with_sink_c;
    std::optional<double> junction_rise_without_sink_c;
    std::optional<double> case_rise_with_sink_c;
    std::optional<double> case_rise_without_sink_c;
};

struct ThermalContactsReport {
    bool ok = false;
    std::string error;
    std::string disclaimer = kThermalContactsDisclaimer;

    int sink_curve_rounds = 0;
    double sink_curve_residual_c = 0.0;
    double total_contact_heat_w = 0.0;
    double total_sink_heat_out_w = 0.0;
    double energy_balance_residual_w = 0.0;
    double energy_balance_rel_err = 0.0;

    std::vector<ContactHeatFlowResult> contacts;
    std::vector<SinkNodeResult> sinks;
    std::vector<ThermalContactDiagnostic> diagnostics;
    std::vector<std::string> assumptions;

    bool baseline_without_sink_available = false;
    std::string baseline_without_sink_note;
    double board_max_rise_with_sink_c = 0.0;
    double board_max_rise_without_sink_c = 0.0;
    double board_max_rise_delta_c = 0.0;
    std::vector<PartSinkComparison> part_comparisons;

    // Deterministic, locale-independent JSON serialization.
    std::string to_json() const;
};

// Validate units, parameters, sink IDs, curve monotonicity, and deferred airflow.
bool validate_thermal_contacts(
    const ThermalContactsConfig& cfg,
    double board_ambient_c,
    int num_layers,
    std::vector<ThermalContactDiagnostic>& diagnostics,
    std::string& error);

// Determine if a contact is mechanically active (confirmed, unblocked, no unfilled
// gap, non-zero declared overlap). Appends diagnostic warnings when inactive.
bool thermal_contact_is_active(
    const ThermalContactSpec& contact,
    std::vector<ThermalContactDiagnostic>* diagnostics = nullptr);

// Compute total series interface thermal resistance (K/W) from direct resistance
// and/or TIM thickness, conductivity, and contact area.
std::optional<double> compute_contact_interface_r_k_per_w(
    const ThermalContactSpec& contact,
    double fallback_area_mm2,
    std::vector<ThermalContactDiagnostic>& diagnostics,
    std::string& error);

// Evaluate sink-to-ambient thermal resistance R_sa(Q) with endpoint clamping and
// explicit extrapolation flags.
ResolvedSinkCurveEval evaluate_sink_r_sa(
    const ThermalSinkSpec& sink,
    double heat_w);

// Resolve the sink reference temperature (enclosure > sink ambient > board ambient).
double resolve_sink_ref_temp_c(
    const ThermalSinkSpec& sink,
    double board_ambient_c,
    std::string* source_out = nullptr);

// Return the standard explicit model assumptions for a contact configuration.
std::vector<std::string> default_thermal_contact_assumptions(
    const ThermalContactsConfig& cfg);

// Build a clean-room documented dual-TO-220 shared-heatsink configuration from
// published manufacturer datasheet parameters (Sil-Pad 900S TIM and extruded
// natural-convection heatsink R_sa(Q) curve).
ThermalContactsConfig make_documented_dual_to220_sink_config(
    bool confirmed = true);

// Build a clean-room documented board-pad-to-lumped-chassis configuration from
// published manufacturer datasheet parameters (Gap Pad TGP 1500 TIM to an
// isothermal aluminum chassis at 40 C enclosure temperature).
ThermalContactsConfig make_documented_chassis_contact_config(
    const Box& region_um,
    int bottom_layer,
    bool confirmed = true);

}  // namespace kr
