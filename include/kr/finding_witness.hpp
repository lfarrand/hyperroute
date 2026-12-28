// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic object-linked board finding witnesses, stale/missing geometry
// guards, off-board probe refusals, and electrical-intent contract obligations
// (plan item 170 and 2026-12-20 Cathode research extension).
//
// Conventions:
//  * Object IDs derive strictly from canonical quantized geometry, layer or
//    layer span, net, and component reference attributes, never raw vector
//    insertion order.
//  * Coordinates use micrometres (um) internally in KiCad's board frame
//    (+X right, +Y down); serialized JSON carries both um and mm values with
//    explicit units.
//  * Tied findings stay in canonical order. Primary representative selection
//    depends only on severity, quantized exceedance, and canonical object ID.
//  * Highlighting is permitted only when the target object ID, layer, and
//    geometry fingerprint match the current board snapshot.
//  * Visual hide or dismiss UI state never mutates board files or eligibility.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct BoardAuditReport;
struct BoardVerdictReport;
struct DecouplingAuditReport;
struct FabDrillAuditReport;
enum class BoardVerdict;

constexpr int kFindingWitnessSchemaVersion = 1;

enum class WitnessSeverity {
    Error = 0,
    Major = 1,
    Warning = 2,
    Advisory = 3,
    Info = 4,
};

enum class WitnessGeometryState {
    Linked,
    Stale,
    Missing,
    OffBoard,
    Unavailable,
};

enum class ObligationStatus {
    Verified,
    Violated,
    Unassessed,
};

enum class ElectricalIntentDomain {
    PowerStageBridge,
    GateReturnLoop,
    KelvinSenseTap,
    CommutationLoop,
    ThermalDcSignoff,
};

const char* witness_severity_str(WitnessSeverity severity);
const char* witness_geometry_state_str(WitnessGeometryState state);
const char* obligation_status_str(ObligationStatus status);
const char* electrical_intent_domain_str(ElectricalIntentDomain domain);
const char* electrical_intent_rule_id(ElectricalIntentDomain domain);

// Canonical, order-invariant, layer-scoped object ID builders.
std::int64_t quantize_um_to_nm(double value_um);
std::string canonical_layer_span(const std::vector<std::string>& layers,
                                 const std::vector<std::string>& board_copper_layers);
std::string make_pad_object_id(std::string_view layer_span,
                               std::string_view footprint_ref,
                               std::string_view pad_number,
                               Vec2 pos_um,
                               double drill_primary_um = 0.0,
                               double drill_secondary_um = 0.0);
std::string make_via_object_id(std::string_view layer_span,
                               std::string_view net_name,
                               Vec2 pos_um,
                               double drill_um,
                               double size_um = 0.0);
std::string make_track_object_id(std::string_view layer,
                                 std::string_view net_name,
                                 Vec2 start_um,
                                 Vec2 end_um,
                                 double width_um = 0.0);
std::string make_outline_corner_object_id(std::string_view source_kind,
                                          std::string_view layer,
                                          Vec2 pos_um,
                                          double radius_um,
                                          std::string_view reference = {});
std::string make_feature_object_id(std::string_view object_type,
                                   std::string_view layer,
                                   std::string_view net_name,
                                   std::string_view reference,
                                   Vec2 pos_um,
                                   std::optional<Vec2> end_um = std::nullopt);
std::string make_assembly_object_id(const KiCadFootprint& fp, std::string_view path);
std::string make_board_scope_object_id(std::string_view scope_name);

struct BoardGeometryObject {
    std::string object_id;
    std::string object_type;
    std::string layer;
    std::string layer_span;
    std::vector<std::string> layers;
    std::string net_name;
    std::string reference;
    Vec2 pos_um;
    std::optional<Vec2> end_um;
    double width_um = 0.0;
    double height_um = 0.0;
    double diameter_um = 0.0;
    double radius_um = 0.0;
    std::string geometry_fingerprint;
};

struct OutlineContourGeom {
    std::vector<Vec2> polygon_um;
    bool is_cutout = false;
};

struct BoardGeometrySnapshot {
    std::string geometry_digest;
    bool has_closed_outline = false;
    Box bounds_um;
    std::vector<OutlineContourGeom> outlines;
    std::vector<std::string> layers;
    std::vector<BoardGeometryObject> objects;
    std::vector<std::string> notes;  // for example, a board edge that is not complete

    const BoardGeometryObject* find_object(std::string_view object_id) const;
};

struct FindingWitness {
    std::string witness_id;
    std::string object_id;
    std::string rule_id;
    std::string category;
    WitnessSeverity severity = WitnessSeverity::Advisory;

    std::string layer;
    std::string layer_span;
    std::vector<std::string> layers;

    Vec2 location_um;
    std::optional<Vec2> end_um;
    std::vector<Vec2> path_um;               // Optional multi-point witness path (e.g. insulation surface/air path).
    std::vector<std::string> path_layers;    // Layer at each waypoint when path_um is non-empty.

    std::optional<double> measured_value;
    std::optional<double> limit_value;
    std::string units;
    std::string unavailable_reason;

    std::string expected_geometry_fingerprint;
    WitnessGeometryState geometry_state = WitnessGeometryState::Linked;
    bool highlight_allowed = false;

    std::string tie_group_key;
    int tie_rank = 0;
    int tie_count = 1;
    bool is_primary_witness = false;

    std::int64_t exceedance_q6 = 0;

    std::string net_name;
    std::string reference;
    std::string message;
};

struct PowerBridgeContract {
    std::string contract_id;
    std::string net_name;
    double min_width_mm = 0.0;
    std::string layer;
    bool current_load_known = false;
};

struct GateReturnContract {
    std::string contract_id;
    std::string gate_net;
    std::string return_net;
    double max_length_mm = 0.0;
    double max_separation_mm = 0.0;
};

struct KelvinSenseContract {
    std::string contract_id;
    std::string sense_net;
    std::string power_net;
    std::string tap_ref;
    std::string tap_pad;
    double max_tap_distance_mm = 0.0;
};

struct CommutationLoopContract {
    std::string contract_id;
    std::string switch_net;
    std::string return_net;
    double max_inductance_nh = 0.0;
    std::optional<double> calibrated_inductance_nh;
};

struct ThermalDcSignoffInput {
    bool loads_supplied = false;
    bool ambient_supplied = false;
    std::optional<double> max_temp_rise_c;
    std::optional<double> measured_temp_rise_c;
    std::optional<double> max_ir_drop_mv;
    std::optional<double> measured_ir_drop_mv;
};

struct ElectricalIntentObligation {
    std::string obligation_id;
    ElectricalIntentDomain domain = ElectricalIntentDomain::ThermalDcSignoff;
    std::string rule_id;
    ObligationStatus status = ObligationStatus::Unassessed;

    std::string object_id;
    std::string layer;
    std::string layer_span;
    std::vector<std::string> layers;
    Vec2 location_um;
    std::optional<Vec2> end_um;

    std::optional<double> measured_value;
    std::optional<double> limit_value;
    std::string units;
    std::string unavailable_reason;
    std::vector<std::string> missing_assumptions;

    std::string expected_geometry_fingerprint;
    WitnessGeometryState geometry_state = WitnessGeometryState::Unavailable;
    bool highlight_allowed = false;

    std::string net_name;
    std::string reference;
    std::string message;
};

struct ElectricalIntentInputs {
    std::vector<PowerBridgeContract> power_bridges;
    std::vector<GateReturnContract> gate_returns;
    std::vector<KelvinSenseContract> kelvin_senses;
    std::vector<CommutationLoopContract> commutation_loops;
    std::optional<ThermalDcSignoffInput> thermal_dc;

    std::vector<ElectricalIntentObligation> solver_results;
    void add_solver_results(const BoardAuditReport& audit);
};

struct BoardProbeQuery {
    Vec2 pos_um;
    std::string layer;
    std::string label;
};

struct FindingWitnessOptions {
    ElectricalIntentInputs electrical_intent;
    std::vector<BoardProbeQuery> probes;
};

struct FindingWitnessBundle {
    int schema_version = kFindingWitnessSchemaVersion;
    std::string board_geometry_digest;
    bool clean_drc_implies_electrical_signoff = false;
    std::string primary_witness_id;
    BoardGeometrySnapshot geometry;
    std::vector<FindingWitness> witnesses;
    std::vector<ElectricalIntentObligation> obligations;

    const FindingWitness* find_witness(std::string_view witness_id) const;
    const ElectricalIntentObligation* find_obligation(std::string_view obligation_id) const;
};

struct WitnessUiState {
    std::vector<std::string> dismissed_witness_ids;
    std::vector<std::string> hidden_categories;
    std::string selected_witness_id;
};

struct WitnessSelectionResult {
    bool found = false;
    bool is_obligation = false;
    bool highlight_allowed = false;
    bool visually_hidden = false;
    std::string witness_id;
    std::string object_id;
    std::string rule_id;
    std::string layer;
    std::string layer_span;
    std::vector<std::string> highlighted_layers;
    Vec2 location_um;
    WitnessGeometryState geometry_state = WitnessGeometryState::Missing;
    std::string refusal_reason;
};

struct EligibilityWithUiState {
    BoardVerdict verdict;
    std::string verdict_name;
    int exit_code = 0;
    bool eligible = true;
    int total_findings = 0;
    int active_findings = 0;
    int visually_hidden_findings = 0;
    int verified_obligations = 0;
    int violated_obligations = 0;
    int unassessed_obligations = 0;
    bool ui_state_mutated_eligibility = false;
};

// Build a canonical, order-invariant geometry snapshot from a read-only KiCadPcb.
BoardGeometrySnapshot build_board_geometry_snapshot(const KiCadPcb& pcb,
                                                    bool include_assembly = false,
                                                    bool include_zones = false);

// Check whether `pos_um` lies on board material (inside an outer outline and outside cutouts).
// Returns true when the board has no closed outline.
bool point_on_board_outline(const BoardGeometrySnapshot& geom, Vec2 pos_um);

// Probe a board coordinate on a layer. Off-board coordinates return explicit
// unavailable_reason and highlight_allowed = false.
FindingWitness probe_board_location(const KiCadPcb& pcb,
                                    const BoardGeometrySnapshot& geom,
                                    const BoardProbeQuery& query);

// Build the complete witness and electrical-intent obligation bundle.
FindingWitnessBundle build_finding_witness_bundle(const KiCadPcb& pcb,
                                                  const BoardAuditReport& board_audit,
                                                  const FabDrillAuditReport* fab_drills = nullptr,
                                                  const DecouplingAuditReport* decoupling = nullptr,
                                                  const FindingWitnessOptions& opt = {});

// Re-validate every witness and obligation against a (possibly updated) board
// geometry snapshot. Stale or missing geometry clears highlight_allowed so no
// wrong feature can be highlighted.
void revalidate_witness_bundle_geometry(FindingWitnessBundle& bundle,
                                        const BoardGeometrySnapshot& current_geometry);

// Resolve selecting a witness or obligation row by ID. Refuses to highlight
// when geometry is stale, missing, off-board, or unavailable.
WitnessSelectionResult resolve_witness_selection(const FindingWitnessBundle& bundle,
                                                 std::string_view target_id,
                                                 const WitnessUiState& ui_state = {});

// Evaluate board eligibility with UI hide/dismiss state applied. Dismissing or
// hiding rows is purely visual and never alters verdict, exit code, or counts.
EligibilityWithUiState evaluate_eligibility_with_ui_state(const BoardVerdictReport& verdict,
                                                          const FindingWitnessBundle& bundle,
                                                          const WitnessUiState& ui_state);

// Deterministic schema_version = 1 JSON serializer for FindingWitnessBundle.
std::string format_finding_witness_bundle_json(const FindingWitnessBundle& bundle);

// Self-contained zero-script HTML5 + SVG + CSS witness locator section.
std::string render_finding_witness_html_section(const FindingWitnessBundle& bundle,
                                                const BoardVerdictReport* verdict = nullptr);

}  // namespace kr
