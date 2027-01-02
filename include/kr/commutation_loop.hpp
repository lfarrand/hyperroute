// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Switching commutation-loop copper geometry audit (plan items 196 and 307).
//
// Conventions:
//  * Read-only and strictly deterministic (canonical ordering, classic locale,
//    no thread or hash-order dependence).
//  * Extracts exact routed copper, refilled pours, via transitions, planar loop
//    area, vertical flux area, and return-plane slot crossings (linking
//    directly to plan item 191 merged antipad slots and plane voids).
//  * Plan item 307 calibrated the item 196 closed-form partial-inductance
//    estimate against PyPEEC 5.8.0 (MPL-2.0) on six loop fixtures (three loop
//    areas on two layer distances). Error exceeded the 30% kill threshold, so
//    the audit reports loop geometry and area only and emits no inductance or
//    overshoot figure. The standalone closed-form helpers remain only for the
//    CI calibration check against the stored solver results.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/antipad_sliver_audit.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct BoardGeometrySnapshot;

constexpr int kCommutationLoopSchemaVersion = 2;

// ---------------------------------------------------------------------------
// 1. Loop Specification & Reference Analytical Helpers (CI Calibration Only)
// ---------------------------------------------------------------------------

struct CommutationLoopSpec {
    std::string name;
    std::string topology = "buck_discrete";  // buck_discrete, buck_external_diode, buck_monolithic, boost_discrete, boost_external_diode, boost_monolithic, inverting, sepic, sepic_coupled, cuk, cuk_coupled, coupled_inductor_uncertain, converter_uncertain, half_bridge, declared
    std::string input_cap_ref;               // e.g. "C1"
    std::string high_switch_ref;             // e.g. "Q1" or "U1"
    std::string low_switch_ref;              // e.g. "Q2", "D1", or "U1" (same as high_switch_ref for monolithic IC)
    std::string supply_net;                  // e.g. "VIN" or "/VIN"
    std::string switch_net;                  // e.g. "SW" or "/SW" (optional when monolithic)
    std::string return_net;                  // e.g. "GND" or "PGND"

    // Optional explicit pad overrides (empty => pick minimum-impedance connected pad).
    std::string cap_pos_pad;
    std::string cap_neg_pad;
    std::string high_in_pad;
    std::string high_sw_pad;
    std::string low_sw_pad;
    std::string low_ret_pad;

    // Optional limit for the ceramic input capacitor, for example from the datasheet of the converter,
    // and the sentence that the finding shows as its rule.
    std::optional<double> input_cap_max_mm;
    std::string input_cap_rule;
};

// Parse declared commutation loops from strict RFC-8259 JSON (either a JSON array
// of loop objects or an object with a "loops" array). Throws std::invalid_argument
// on malformed JSON, duplicate keys, unknown fields, or invalid values.
std::vector<CommutationLoopSpec> parse_commutation_loops_json(std::string_view text);

struct LoopFilamentSegment {
    Vec2 start_mm;
    Vec2 end_mm;
    double z_start_mm = 0.0;
    double z_end_mm = 0.0;
    double width_mm = 0.5;
    double thickness_mm = 0.035;
    std::string layer;
    std::string net_name;
    std::string kind = "trace";  // "trace", "pour", "via", "terminal_closure"
};

struct AnalyticalInductanceEstimate {
    bool ok = false;
    double inductance_nh = 0.0;
    std::string equation_id;
    bool within_bounds = true;
    std::vector<std::string> out_of_bounds_reasons;
    std::string refusal_reason;
};

// Grover / Paul closed-form coplanar rectangular strip loop inductance in free space.
AnalyticalInductanceEstimate estimate_rectangular_loop_inductance_nh(
    double a_mm, double b_mm, double width_mm, double thickness_mm = 0.035);

// Exact piecewise-linear 3D Neumann partial-inductance sum for a closed copper filament loop.
AnalyticalInductanceEstimate estimate_polygonal_loop_inductance_nh(
    const std::vector<LoopFilamentSegment>& segments);

// Hammerstad-Jensen / parallel-plate microstrip image-return inductance over a solid plane at height h.
AnalyticalInductanceEstimate estimate_microstrip_image_inductance_nh(
    double length_mm, double width_mm, double height_mm, double thickness_mm = 0.035);

// Via-pair loop inductance: (mu_0 * h_via / pi) * ln(d / r).
AnalyticalInductanceEstimate estimate_via_pair_inductance_nh(
    double height_mm, double pitch_mm, double barrel_radius_mm);

// Single cylindrical via partial self-inductance (Goldfarb & Pucel / Paul).
AnalyticalInductanceEstimate estimate_single_via_inductance_nh(
    double height_mm, double barrel_radius_mm);

// ---------------------------------------------------------------------------
// 2. Geometry Audit Result Structures (Loop Area Only After Plan Item 307)
// ---------------------------------------------------------------------------

struct CommutationViaTransition {
    std::string net_name;
    std::string role;  // "pulsed_forward" or "return_path"
    Vec2 pos_um;
    std::string from_layer;
    std::string to_layer;
    double height_mm = 0.0;
    double drill_mm = 0.0;
    double size_mm = 0.0;
};

struct CommutationPlaneSlotCrossing {
    std::string source;  // "item191_merged_plane_antipad_slot" or "refilled_plane_void"
    std::string reference_layer;
    std::string reference_net;
    std::string signal_net;
    std::string signal_layer;
    Vec2 crossing_pos_um;
    Vec2 slot_start_um;
    Vec2 slot_end_um;
    double slot_length_mm = 0.0;
    double slot_width_mm = 0.0;
    double detour_length_mm = 0.0;
    int hole_count = 0;
    std::string reason;
};

// The kind of a capacitor from its value text, its footprint and its polarity. Conflicting or
// missing evidence gives NotKnown. Tantalum and polymer types are polarized, thus Electrolytic.
enum class CapacitorKind { NotKnown, Ceramic, Electrolytic };
const char* capacitor_kind_str(CapacitorKind kind);
CapacitorKind classify_capacitor_kind(const KiCadFootprint& footprint, std::string* evidence = nullptr);

enum class InputCapacitorState {
    NotChecked,  // not the input of a step-down stage, or the option is off
    NotKnown,    // the evidence is not sufficient
    Pass,        // a ceramic capacitor is within the limit
    Warning,     // no ceramic capacitor is within the limit
};
const char* input_capacitor_state_str(InputCapacitorState state);

// One capacitor between the supply net and the return net of a converter.
struct InputCapacitorCandidate {
    std::string reference;
    CapacitorKind kind = CapacitorKind::NotKnown;
    std::string kind_evidence;
    double straight_mm = 0.0;           // between the nearest pad centers
    std::optional<double> path_mm;      // planar length along the copper, absent without a copper path
    int path_via_count = 0;
    bool other_side = false;            // on the other side of the board from the converter
    double distance_mm() const { return path_mm.value_or(straight_mm); }
};

// Item 380: is a ceramic capacitor near the input pins of the converter?
struct InputCapacitorCheck {
    InputCapacitorState state = InputCapacitorState::NotChecked;
    std::string code;                   // a finding code, only for Warning
    std::string reason;                 // for NotChecked and NotKnown
    std::string message;
    std::string rule;
    std::string limit_source;           // "default", "option" or "user"
    double limit_mm = 0.0;
    std::string converter_ref;
    std::string external_diode_ref;     // empty for an internal low switch
    int capacitors_found = 0;
    std::optional<InputCapacitorCandidate> capacitor;  // the capacitor of the message
    std::optional<double> loop_length_mm;              // copper length of the loop through it
    std::vector<LoopFilamentSegment> loop_segments;    // only if it is not the capacitor of the measured loop
    std::string input_pad;
    std::string input_pad_layer;
    Vec2 input_pad_pos_um;
};

struct CommutationLoopResult {
    // Identification
    std::string name;
    std::string topology;
    std::string source;  // "declared" or "topology_inferred"
    std::string input_cap_ref;
    std::string high_switch_ref;
    std::string low_switch_ref;
    std::string supply_net;
    std::string switch_net;
    std::string return_net;
    bool switch_bridge_internal = false;
    std::string low_switch_evidence;
    InputCapacitorCheck input_capacitor;

    // Exact copper geometry and loop area
    bool geometry_ok = false;
    std::string geometry_refusal_reason;
    std::string forward_layer;
    std::string return_plane_layer;
    std::string return_plane_net;
    bool return_plane_continuous = false;
    bool return_plane_refilled = false;
    std::optional<double> return_plane_height_mm;
    std::string stackup_height_source = "unavailable";  // "stackup_dielectrics_between", "board_thickness_fallback", "unavailable"
    double shielded_fraction = 0.0;
    double forward_path_length_mm = 0.0;
    double return_path_length_mm = 0.0;
    double total_copper_path_length_mm = 0.0;
    double effective_trace_width_mm = 0.0;
    double planar_loop_area_mm2 = 0.0;
    double vertical_loop_flux_area_mm2 = 0.0;
    int pulsed_forward_via_count = 0;
    int return_path_via_count = 0;
    int total_loop_via_count = 0;
    std::vector<CommutationViaTransition> via_transitions;
    std::vector<CommutationPlaneSlotCrossing> slot_crossings;
    std::vector<LoopFilamentSegment> copper_segments;
    std::vector<std::string> notes;
};

// The datasheets that this check follows give no distance in mm. This default is a choice of HyperRoute.
constexpr double kDefaultConverterInputCapMm = 5.0;

struct CommutationLoopAuditOptions {
    std::optional<double> input_cap_max_mm;  // absent: the default. 0: do not check
    bool auto_infer_loops = true;
    std::vector<CommutationLoopSpec> declared_loops;
    double default_copper_thickness_um = 35.0;
};

struct CommutationLoopAuditReport {
    int schema_version = kCommutationLoopSchemaVersion;
    int declared_loops_evaluated = 0;
    int topology_loops_evaluated = 0;
    int loops_with_slot_crossings = 0;
    int loops_with_pulsed_vias = 0;
    int input_capacitor_findings = 0;
    int input_capacitors_not_known = 0;
    std::vector<CommutationLoopResult> loops;
};

// Run the read-only copper geometry and loop-area audit on declared and/or
// topology-inferred switching commutation loops.
CommutationLoopAuditReport audit_commutation_loops(
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules = nullptr,
    const CommutationLoopAuditOptions& options = {},
    const AntipadSliverAuditReport* antipad_report = nullptr);

// Deterministic locale-independent JSON object serializer (indented by base_indent).
std::string format_commutation_loop_audit_json(const CommutationLoopAuditReport& report,
                                               int base_indent = 2);

// Self-contained HTML section body for the unified audit report. With the board geometry, the
// section shows each measured loop on the board.
std::string render_commutation_loop_audit_html(const CommutationLoopAuditReport& report,
                                               const BoardGeometrySnapshot* geometry = nullptr);

}  // namespace kr
