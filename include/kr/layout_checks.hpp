// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic layout, floorplan, plane, audit, plan and fabrication checks on existing placement, plane, audit, plan, and
// corpus modules (Plan Item 115, Phase S).
//
// All capabilities are deterministic, locale-independent, and opt-in or additive
// so default routing outputs remain byte-identical across threads and platforms.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/board_audit.hpp"
#include "kr/dru_rules.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/placer.hpp"
#include "kr/power_planes.hpp"
#include "kr/region_infer.hpp"
#include "kr/router.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// 1. Datasheet layout rules with page citations -> structured constraints
// ---------------------------------------------------------------------------

enum class DatasheetConstraintType {
    AttachToPin,
    KeepAway,
    BoardEdge,
    MaxDistance,
    SameSide,
};

const char* datasheet_constraint_label(DatasheetConstraintType type);

struct DatasheetLayoutRuleInput {
    std::string part_ref;
    std::string rule_text;
    std::string datasheet_ref;
    int page_number = 0;  // 1-based page number; 0 may be parsed from "(p. N)" / "page N"
    std::string section_ref;
};

struct StructuredPlacementConstraint {
    DatasheetConstraintType type = DatasheetConstraintType::MaxDistance;
    std::string target_ref;
    std::string anchor_ref;
    std::string anchor_pin;
    std::string board_edge;  // "", "north", "south", "east", "west", "any"
    double distance_mm = 0.0;
    int page_number = 0;
    bool cited = false;
    std::string datasheet_ref;
    std::string section_ref;
    std::string source_text;
};

struct DatasheetRuleParseReport {
    std::vector<StructuredPlacementConstraint> constraints;
    std::vector<std::string> uncited_rules;
    std::vector<std::string> unrecognized_rules;
};

// Parse datasheet layout guidance strings into structured placement constraints.
// When `require_page_citation` is true, rules without a positive page citation are
// rejected into `uncited_rules` instead of emitting unverified constraints.
DatasheetRuleParseReport parse_datasheet_layout_rules(
    const std::vector<DatasheetLayoutRuleInput>& rules,
    bool require_page_citation = true);

// Extract datasheet layout rules stored on `PartThermalElectricalRecord::layout_rules`
// for a given reference designator and parse them into structured constraints.
DatasheetRuleParseReport parse_part_record_layout_rules(
    std::string_view part_ref,
    const PartThermalElectricalRecord& record,
    bool require_page_citation = true);

// Apply parsed structured constraints additively into `FloorplanSpec` (populates
// `part_rules` and `keep_away` without mutating existing entries).
void apply_datasheet_constraints_to_floorplan(
    const std::vector<StructuredPlacementConstraint>& constraints,
    FloorplanSpec& spec);

// ---------------------------------------------------------------------------
// 2. Per-side board utilization gate, per-part floorplan rules, tiered ranking
// ---------------------------------------------------------------------------

struct BoardUtilizationThresholds {
    double warn_ratio = 0.62;
    double refuse_ratio = 0.95;
};

enum class BoardUtilizationStatus {
    Ok,
    Warn,
    Refuse,
};

const char* board_utilization_status_label(BoardUtilizationStatus status);

struct SideUtilizationReport {
    PlacerSide side = PlacerSide::Front;
    double board_area_mm2 = 0.0;
    double courtyard_area_mm2 = 0.0;
    double utilization_ratio = 0.0;
    int part_count = 0;
    BoardUtilizationStatus status = BoardUtilizationStatus::Ok;
    std::string finding_code;
    std::string reason;
};

struct BoardUtilizationGateReport {
    SideUtilizationReport front;
    SideUtilizationReport back;
    BoardUtilizationStatus overall_status = BoardUtilizationStatus::Ok;
    bool refused = false;
    std::vector<std::string> reasons;
};

BoardUtilizationGateReport evaluate_board_utilization_gate(
    const PlacerBoard& board,
    const BoardUtilizationThresholds& thresholds = {});

struct PartFloorplanCheckFinding {
    std::string code;
    std::string ref;
    std::string detail;
    double measured_mm = 0.0;
    double limit_mm = 0.0;
};

// One measured condition of a part rule, met or not.
struct PartRuleMeasurement {
    std::size_t rule = 0;  // index in FloorplanSpec::part_rules
    std::string_view check;  // "fixed_point", "board_edge" or "max_distance"
    double measured_mm = 0.0;
    double limit_mm = 0.0;
};

struct PartFloorplanCheckReport {
    bool ok = true;
    int rules_checked = 0;
    std::vector<PartFloorplanCheckFinding> findings;
    std::vector<PartRuleMeasurement> measurements;
};

// Check all `spec.part_rules` (`fixed_point_um`, `board_edge`, `attach_to_pin` + `max_distance_mm`)
// against the current poses of parts on `board`.
PartFloorplanCheckReport evaluate_part_floorplan_rules(
    const PlacerBoard& board,
    const FloorplanSpec& spec,
    double fixed_point_tolerance_mm = 0.05);

// Candidate ranking with tiered tolerance bands (10% loop area, 5% length) and per-candidate reasons.
struct PlacementCandidateMetrics {
    std::string candidate_id;
    int hard_violations = 0;
    double critical_loop_area_mm2 = 0.0;
    double total_wirelength_mm = 0.0;
    double secondary_cost = 0.0;  // e.g. thermal or congestion score
    std::optional<double> compactness_score;
};

struct CandidateRankBandOptions {
    double loop_area_tolerance_ratio = 0.10;
    double wirelength_tolerance_ratio = 0.05;
};

struct RankedPlacementCandidate {
    int rank = 1;
    int tier = 0;  // 0 = best band, 1 = loop band only, 2 = outside bands, 3 = infeasible
    std::string candidate_id;
    PlacementCandidateMetrics metrics;
    bool within_loop_area_band = false;
    bool within_wirelength_band = false;
    std::vector<std::string> reasons;
};

std::vector<RankedPlacementCandidate> rank_placement_candidates_tiered(
    const std::vector<PlacementCandidateMetrics>& candidates,
    const CandidateRankBandOptions& opt = {});

// ---------------------------------------------------------------------------
// 3. Compete partition sources (intent, sheet, nearest_anchor, louvain)
// ---------------------------------------------------------------------------

enum class PartitionSourceKind {
    Intent,
    Sheet,
    NearestAnchor,
    Louvain,
};

const char* partition_source_label(PartitionSourceKind source);

struct PartitionVariantResult {
    PartitionSourceKind source = PartitionSourceKind::Louvain;
    bool available = false;
    int region_count = 0;
    double domain_purity = 0.0;
    double net_cohesion = 0.0;
    double modularity = 0.0;
    double composite_purity_score = 0.0;
    std::vector<DiscoveredRegion> regions;
    std::string reason;
};

struct PartitionCompetitionReport {
    PartitionSourceKind winning_source = PartitionSourceKind::Louvain;
    double winning_score = 0.0;
    std::vector<PartitionVariantResult> candidates;
    std::vector<DiscoveredRegion> winning_regions;
};

// Build and score all four partition sources (`intent`, `sheet`, `nearest_anchor`, `louvain`)
// deterministically using the composite purity metric and pick the highest-scoring variant.
PartitionCompetitionReport compete_region_partitions(
    const InferBoard& board,
    const RegionInferOptions& options = {});

// ---------------------------------------------------------------------------
// 4. PCBWorld routability formula, two DRC count modes, four provenance labels
// ---------------------------------------------------------------------------

struct PcbWorldScoreInput {
    int total_connections = 0;
    int routed_connections = 0;
    int drc_violations = 0;
    int via_count = 0;
    double wirelength_mm = 0.0;
    double baseline_hpwl_mm = 0.0;  // 0 = omit length efficiency ratio (treated as 1.0)
};

struct PcbWorldScoreResult {
    std::string formula_id = "pcbworld_v1";
    double completion_ratio = 0.0;
    double drc_cleanliness = 1.0;
    double length_efficiency = 1.0;
    double via_efficiency = 1.0;
    double routability_score = 0.0;  // [0.0, 100.0]
};

PcbWorldScoreResult compute_pcbworld_routability(const PcbWorldScoreInput& input);

enum class DrcCountMode {
    RawViolations,
    UniqueAffectedObjects,
};

const char* drc_count_mode_label(DrcCountMode mode);

struct DrcFindingRecord {
    std::string rule_type;
    std::string object_a;
    std::string object_b;
    std::string net_a;
    std::string net_b;
    std::string detail;
};

struct DrcCountSummary {
    DrcCountMode active_mode = DrcCountMode::RawViolations;
    int raw_total = 0;
    int unique_total = 0;
    int critical_raw = 0;
    int critical_unique = 0;
    int advisory_raw = 0;
    int advisory_unique = 0;
    std::vector<DrcFindingRecord> critical_findings;
    std::vector<DrcFindingRecord> advisory_findings;
};

struct ReportProvenance {
    std::string benchmark_version;
    std::string fab_profile;
    std::map<std::string, std::string> checker_versions;
    std::string budget;
};

bool has_complete_provenance(const ReportProvenance& prov);

// ---------------------------------------------------------------------------
// 5. Fast critical-nets-only routing probe and compactness score
// ---------------------------------------------------------------------------

struct CompactnessScoreInput {
    double board_width_mm = 0.0;
    double board_height_mm = 0.0;
    double board_thickness_mm = 1.6;
    int via_count = 0;
    int copper_layers = 2;
};

struct CompactnessScoreResult {
    double bounding_volume_mm3 = 0.0;
    double via_term = 0.0;
    double layer_term = 0.0;
    double total_score = 0.0;  // bounding_volume_mm3 + 50 * via_count + 5000 * copper_layers
};

CompactnessScoreResult compute_compactness_score(const CompactnessScoreInput& input);

CompactnessScoreResult compute_compactness_score_for_board(
    const Board& board,
    const RouteResult& route_result,
    double board_thickness_mm = 1.6);

struct CriticalNetProbeOptions {
    std::vector<std::string> critical_net_names;  // empty => auto-select critical nets
    std::size_t max_auto_critical_nets = 12;
    int max_iterations = 8;
    long long max_expansions = 150000;  // deterministic A* budget (requires threads == 1)
    int threads = 1;
    double board_thickness_mm = 1.6;
};

struct CriticalNetProbeResult {
    std::string candidate_id;
    std::vector<std::string> probed_nets;
    int critical_connections = 0;
    int critical_routed = 0;
    int drc_violations = 0;
    int vias = 0;
    double wirelength_mm = 0.0;
    long long expansions = 0;
    bool stopped_early = false;
    bool passed_screen = false;
    PcbWorldScoreResult pcbworld;
    CompactnessScoreResult compactness;
};

// Identify critical nets deterministically when caller leaves `critical_net_names` empty.
std::vector<std::string> select_critical_probe_nets(
    const Board& board,
    std::size_t max_nets = 12);

// Run a fast bounded critical-nets-only routing probe on `board`.
CriticalNetProbeResult run_critical_net_probe(
    const Board& board,
    const CriticalNetProbeOptions& opt = {},
    std::string candidate_id = "");

// Screen multiple candidate boards deterministically and return results sorted best-first.
std::vector<CriticalNetProbeResult> screen_placement_candidates_with_probe(
    const std::vector<std::pair<std::string, Board>>& candidates,
    const CriticalNetProbeOptions& opt = {});

// ---------------------------------------------------------------------------
// 6. Explicit critical vs advisory DRC lists per fab profile + layer check
// ---------------------------------------------------------------------------

// The limits of a profile are in lookup_fab_capability_profile(name).
struct FabProfileSpec {
    std::string name;
    int expected_copper_layers = 2;
    FabTier tier = FabTier::Standard;
    std::vector<std::string> critical_drc_types;
    std::vector<std::string> advisory_drc_types;
};

struct FabProfileSelectionResult {
    bool ok = false;
    std::string code;  // empty when ok; documented dru.fab_profile_* refusal code otherwise
    std::string reason;
    int board_copper_layers = 0;
    FabProfileSpec profile;
};

// Return all built-in fabrication profiles in deterministic canonical order.
std::vector<FabProfileSpec> builtin_fab_profiles();

// Select a fabrication profile from `board_copper_layers` (when `requested_profile` is empty)
// or validate that `requested_profile` exists and matches `board_copper_layers`.
// Refuses mismatched layer counts (`dru.fab_profile_layer_mismatch`), unknown names
// (`dru.fab_profile_unknown`), and unsupported default layer counts (`dru.fab_profile_unsupported_layers`).
// A board with 1 layer or without a layer list counts as a 2-layer board.
FabProfileSelectionResult select_fab_profile_for_layers(
    int board_copper_layers,
    std::string_view requested_profile = "");

// The profile for a board when the user selects none: the standard layer profile above for 2, 4 or 6 layers,
// or the 2026 multilayer reference profile. An HDI profile has less strict limits, so only its name selects it.
FabCapabilityProfile default_fab_capability_profile(int board_copper_layers);

// Split DRC findings into critical vs advisory using `profile` (unknown rule types default to
// critical fail-closed) and compute both raw and unique-affected-object counts.
DrcCountSummary classify_drc_findings_by_profile(
    const FabProfileSpec& profile,
    const std::vector<DrcFindingRecord>& findings,
    DrcCountMode active_mode = DrcCountMode::RawViolations);

// ---------------------------------------------------------------------------
// 7. Automatic ground stitching pitch (2-5 mm) avoiding foreign pours
// ---------------------------------------------------------------------------

// Compute deterministic ground stitching pitch clamped strictly to [2.0, 5.0] mm from board size.
double compute_auto_stitch_pitch_mm(double board_width_mm, double board_height_mm);

// Return true iff `pt` lies inside (or within `clearance_um` of) any copper pour belonging
// to a different net (`pl.net != net_idx`) on any layer of `board` or `plane_report`.
bool point_inside_foreign_pour(
    const Board& board,
    int net_idx,
    Vec2 pt,
    double clearance_um,
    const PowerPlanePlanReport* plane_report = nullptr);

struct AutoStitchPlanReport {
    std::string net_name;
    double board_width_mm = 0.0;
    double board_height_mm = 0.0;
    double pitch_mm = 0.0;
    int candidates_checked = 0;
    int skipped_foreign_pour = 0;
    int skipped_outside_plane = 0;
    std::vector<Vec2> via_positions_um;
};

// Plan a deterministic ground stitching via lattice using auto pitch (2-5 mm when
// `explicit_pitch_mm <= 0`) while guaranteeing no via lands inside another net's pour.
AutoStitchPlanReport plan_auto_ground_stitch_vias(
    const Board& board,
    int gnd_net_idx,
    const PowerPlanePlanReport* plane_report = nullptr,
    double clearance_um = 200.0,
    double via_radius_um = 300.0,
    double explicit_pitch_mm = 0.0);

// ---------------------------------------------------------------------------
// 8. Two-layer return-path metrics (bottom signal length & connector stitching)
// ---------------------------------------------------------------------------

// Measure bottom-layer signal track length and ground stitching vias within
// `connector_radius_mm` (default 5.0 mm) of every connector on a 2-layer KiCad PCB.
TwoLayerReturnPathMetrics audit_two_layer_return_path(
    const KiCadPcb& pcb,
    const std::vector<std::string>& ground_nets = {},
    double connector_radius_mm = 5.0,
    int min_vias_per_connector = 1);

// ---------------------------------------------------------------------------
// 9. Input/output board SHA-256 integrity checks for verdict reports
// ---------------------------------------------------------------------------

struct BoardIntegrityCheckResult {
    bool matches = false;
    std::string code;  // empty when matches; "verdict.board_digest_mismatch" otherwise
    std::string expected_sha256;
    std::string actual_sha256;
    std::string detail;
};

// Compute canonical lowercase 64-hex SHA-256 of raw board bytes.
std::string compute_board_digest_sha256(std::string_view board_bytes);

// Verify that `current_board_bytes` matches `expected_sha256` from an earlier verdict report.
BoardIntegrityCheckResult verify_board_digest_match(
    std::string_view expected_sha256,
    std::string_view current_board_bytes);

// ---------------------------------------------------------------------------
// 10. Wide power-net fallback retry (keep better result, report narrow nets)
// ---------------------------------------------------------------------------

// Route `board` under `opt`; if any wide power/ground net loses connections, retry those
// incomplete wide power nets at their netclass width, keep the strictly better verified
// result (no DRC regression), and populate `res.power_width_fallback`.
RouteResult route_with_power_width_fallback(
    const Board& board,
    const RouterOptions& opt);

}  // namespace kr
