// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Stackup impedance solver, whole-board signal-integrity & manufacturing/hygiene
// audit, deterministic safe hygiene repairs, step-level improvement gate, and
// single designer verdict engine (plan item 71, PR 1 of 2).
//
// Conventions:
//  * All lengths and board coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down); serialized JSON carries explicit units
//    (mm, um, ohm, ps_per_mm, deg) with schema_version = 1.
//  * Read-only audits never modify the input KiCadPcb or files on disk.
//  * Analytical impedance equations explicitly record equation_id and stated
//    validity bounds, refusing cleanly with missing-field / out-of-bounds
//    reasons instead of silently guessing.
//  * Every sort, tie-break, and repair pass is strictly deterministic.

#include <cstddef>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/antipad_sliver_audit.hpp"
#include "kr/copper_overlap.hpp"
#include "kr/parallel_runs.hpp"
#include "kr/regional_stack_si.hpp"
#include "kr/connector_edges.hpp"
#include "kr/open_pin_audit.hpp"
#include "kr/panel.hpp"
#include "kr/test_access_audit.hpp"
#include "kr/dft_coverage.hpp"
#include "kr/tool_access_audit.hpp"
#include "kr/regulator_feedback.hpp"
#include "kr/assembly_variant.hpp"
#include "kr/pick_and_place_audit.hpp"
#include "kr/passive_entry_audit.hpp"
#include "kr/placement_intent.hpp"
#include "kr/assembly_placement_audit.hpp"
#include "kr/board.hpp"
#include "kr/diff_channel_audit.hpp"
#include "kr/commutation_loop.hpp"
#include "kr/emc_audit.hpp"
#include "kr/em3d_pad_cutout.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/fab_weight_mask_rules.hpp"
#include "kr/finding_witness.hpp"
#include "kr/gate_loop.hpp"
#include "kr/geometry.hpp"
#include "kr/ground_join_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/zone_fill_check.hpp"
#include "kr/zone_signature.hpp"
#include "kr/insulation.hpp"
#include "kr/copper_density.hpp"
#include "kr/net_bounds.hpp"
#include "kr/passive_ratings.hpp"
#include "kr/pdn_impedance.hpp"
#include "kr/pdn_cavity.hpp"
#include "kr/placement_io.hpp"
#include "kr/protection_audit.hpp"
#include "kr/router.hpp"
#include "kr/rule_coverage.hpp"
#include "kr/via_stubs.hpp"
#include "kr/semantic_silkscreen.hpp"
#include "kr/sense_tap.hpp"
#include "kr/signal_boundary_audit.hpp"
#include "kr/vmin_signoff.hpp"
#include "kr/xsignal.hpp"

namespace kr {

constexpr int kBoardAuditReportSchemaVersion = 1;

// ---------------------------------------------------------------------------
// 1. Stackup Impedance Solver
// ---------------------------------------------------------------------------

enum class ImpedanceTopology {
    Unknown,
    Microstrip,
    SymmetricStripline,
    AsymmetricStripline,
    CoplanarWaveguideGround,
};

const char* impedance_topology_name(ImpedanceTopology topology);

struct ImpedanceValidityBounds {
    double min_w_over_h = 0.0;
    double max_w_over_h = 0.0;
    double min_s_over_h = 0.0;
    double max_s_over_h = 0.0;
    double max_t_over_h = 0.0;
    double min_er = 1.0;
    double max_er = 20.0;
    std::optional<double> min_cpw_g_over_h;
    std::optional<double> max_cpw_g_over_h;
};

struct ImpedanceLayerGeometry {
    ImpedanceTopology topology = ImpedanceTopology::Unknown;
    std::string signal_layer;
    std::vector<std::string> reference_layers;

    double copper_thickness_um = 0.0;       // t
    double dielectric_h1_um = 0.0;          // h (microstrip/CPWG) or h1 (stripline upper)
    double dielectric_er1 = 0.0;            // er (microstrip/CPWG) or er1 (stripline upper)
    double dielectric_h2_um = 0.0;          // h2 (stripline lower; 0 for microstrip/CPWG)
    double dielectric_er2 = 0.0;            // er2 (stripline lower; 0 for microstrip/CPWG)

    // Optional outer solder mask coating (microstrip / CPWG).
    std::optional<double> solder_mask_thickness_um;
    std::optional<double> solder_mask_er;
    bool model_solder_mask = false;

    // Optional coplanar ground spacing on same layer (required for CoplanarWaveguideGround).
    std::optional<double> coplanar_gap_um;
};

struct ImpedanceSolveResult {
    bool ok = false;
    ImpedanceTopology topology = ImpedanceTopology::Unknown;
    std::string equation_id;
    ImpedanceValidityBounds bounds;

    double width_um = 0.0;
    std::optional<double> gap_um;
    std::optional<double> coplanar_gap_um;

    double z0_ohm = 0.0;
    std::optional<double> z_even_ohm;
    std::optional<double> z_odd_ohm;
    std::optional<double> z_diff_ohm;
    double epsilon_eff = 0.0;
    double delay_ps_per_mm = 0.0;

    bool solder_mask_applied = false;
    std::string refusal_reason;
    std::vector<std::string> missing_fields;
};

struct ImpedanceInverseResult {
    bool ok = false;
    ImpedanceTopology topology = ImpedanceTopology::Unknown;
    std::string equation_id;
    ImpedanceValidityBounds bounds;

    double target_ohm = 0.0;
    bool is_differential = false;
    double solved_width_um = 0.0;
    std::optional<double> solved_gap_um;
    double achieved_ohm = 0.0;
    double error_ohm = 0.0;
    double epsilon_eff = 0.0;
    double delay_ps_per_mm = 0.0;

    double achievable_min_ohm = 0.0;
    double achievable_max_ohm = 0.0;

    std::string refusal_reason;
    std::vector<std::string> missing_fields;
};

struct StackupLayerImpedanceRequest {
    std::string layer{};                            // empty => solve all copper layers
    std::optional<double> target_z0_ohm = std::nullopt;            // e.g. 50.0
    std::optional<double> target_zdiff_ohm = std::nullopt;         // e.g. 90.0 or 100.0
    std::optional<double> diff_gap_um = std::nullopt;              // fixed edge-to-edge gap for diff solve
    std::optional<double> diff_gap_to_width_ratio = std::nullopt;  // alternative proportional gap = ratio * w
    std::optional<double> coplanar_gap_um = std::nullopt;          // if set on outer layers, use CPWG
    bool model_solder_mask = false;
};

struct StackupLayerImpedanceSummary {
    std::string layer;
    ImpedanceTopology topology = ImpedanceTopology::Unknown;
    bool stackup_ready = false;
    std::string refusal_reason;
    std::vector<std::string> missing_fields;
    std::optional<ImpedanceInverseResult> single_ended;
    std::optional<ImpedanceInverseResult> differential;
};

// Extract physical dielectric/copper geometry for `signal_layer` from `stackup`.
// Returns false and populates `missing_fields` and `refusal_reason` when incomplete.
bool extract_layer_impedance_geometry(const KiCadStackup& stackup,
                                      std::string_view signal_layer,
                                      ImpedanceLayerGeometry& out_geom,
                                      std::vector<std::string>& missing_fields,
                                      std::string& refusal_reason,
                                      std::optional<double> coplanar_gap_um = std::nullopt,
                                      bool model_solder_mask = false);

// Forward solver: compute Z0, optional coupled Zdiff/Zeven/Zodd, epsilon_eff, delay_ps_per_mm.
ImpedanceSolveResult solve_impedance(const ImpedanceLayerGeometry& geom,
                                     double width_um,
                                     std::optional<double> diff_gap_um = std::nullopt);

// Inverse single-ended solver: solve track width (um) for `target_z0_ohm`.
ImpedanceInverseResult solve_width_for_z0(const ImpedanceLayerGeometry& geom,
                                          double target_z0_ohm);

// Inverse differential solver: solve track width (and gap) for `target_zdiff_ohm`.
// Provide either fixed `diff_gap_um` OR `gap_to_width_ratio` (if neither is given,
// defaults to `gap_to_width_ratio = 1.0`).
ImpedanceInverseResult solve_width_for_zdiff(
    const ImpedanceLayerGeometry& geom,
    double target_zdiff_ohm,
    std::optional<double> diff_gap_um = std::nullopt,
    std::optional<double> gap_to_width_ratio = std::nullopt);

// Convenience stackup-wide solver across all requested (or all copper) layers.
std::vector<StackupLayerImpedanceSummary> solve_stackup_impedances(
    const KiCadStackup& stackup,
    const StackupLayerImpedanceRequest& request);

// ---------------------------------------------------------------------------
// 2. Whole-Board Signal-Integrity Audit
// ---------------------------------------------------------------------------

struct SiNetTarget {
    std::string pattern;            // exact net name or glob pattern (*, ?)
    std::string net_class_pattern;  // optional net-class glob pattern
    bool is_differential = false;
    std::string mate_net;           // explicit mate net if single differential target
    double target_ohm = 50.0;
    double tolerance_ohm = 5.0;     // +- ohm band
    std::optional<double> coplanar_gap_um;
};

struct ImpedanceDeviationFinding {
    std::string net_name;
    std::string mate_net;
    std::string layer;
    bool is_differential = false;
    Vec2 start_um;
    Vec2 end_um;
    double width_um = 0.0;
    std::optional<double> gap_um;
    double measured_ohm = 0.0;
    double target_ohm = 0.0;
    double tolerance_ohm = 0.0;
    double deviation_ohm = 0.0;     // measured - target
    ImpedanceTopology topology = ImpedanceTopology::Unknown;
    std::string equation_id;
    std::string reason;
};

enum class ReferenceSplitKind {
    PlaneVoid,
    PlaneNetSplit,
    NoReferenceCopper,
};

const char* reference_split_kind_name(ReferenceSplitKind kind);

struct ReferencePlaneSplitFinding {
    std::string net_name;
    std::string signal_layer;
    std::string reference_layer;
    ReferenceSplitKind kind = ReferenceSplitKind::PlaneVoid;
    Vec2 start_um;
    Vec2 end_um;
    double gap_length_um = 0.0;
    std::string ref_net_before;
    std::string ref_net_after;
    std::string reason;
};

struct ReturnViaFinding {
    std::string net_name;
    Vec2 via_pos_um;
    std::string from_layer;
    std::string to_layer;
    std::string from_ref_layer;
    std::string to_ref_layer;
    std::optional<double> nearest_return_via_um;
    double max_allowed_um = 2500.0;
    std::string reason;
};

// Advisory evidence for a change of reference. A shared, continuous plane needs no row.
// Empty layer or net names and absent distances mean that evidence is unavailable.
struct ReferenceTransition {
    std::string net_name;
    Vec2 via_pos_um;
    std::string from_layer;
    std::string to_layer;
    std::string from_ref_layer;
    std::string to_ref_layer;
    std::string from_ref_net;
    std::string to_ref_net;
    std::optional<double> nearest_return_um;
    std::string capacitor_ref;  // Empty for a conductive return or no known path.
    std::optional<double> capacitance_f;
    std::optional<double> frequency_hz;
    std::optional<double> impedance_ohm;
    std::optional<double> max_impedance_ohm;
    double max_allowed_um = 0.0;
    CheckStatus status = CheckStatus::Unavailable;
    std::string reason;
};

struct SiAuditOptions {
    std::vector<SiNetTarget> targets;
    bool auto_discover_diff_pairs = true;
    double default_diff_target_ohm = 100.0;
    double default_diff_tolerance_ohm = 10.0;
    bool audit_all_signal_nets_for_ref_and_return = false;

    // Reference plane and return via rules.
    std::vector<std::string> reference_nets;  // empty => auto-detect GND/power zone nets
    double return_via_max_distance_um = 2500.0;
    double diff_gap_tolerance_um = 75.0;
    double diff_angle_tolerance_deg = 5.0;
    double min_split_gap_um = 50.0;
    bool model_solder_mask = false;
    // Override only the advisory limit. By default use return_via_max_distance_um.
    std::optional<double> reference_transition_max_distance_um;
    // Stitching capacitor reactance check (plan item 308): accept when |X_C| <= limit.
    double return_cap_frequency_hz = 10.0e6;
    double return_cap_max_impedance_ohm = 10.0;
    // Plan item 193: gate-drive and switching-return loop audit contracts.
    std::vector<GateLoopSpec> gate_loops;
    // Plan item 252: nets exempt from ground/power reference-plane coverage demands
    // (switching nodes and nets in capacitance-limited overlap pairs).
    std::set<std::string> skip_reference_plane_nets;
    // Supply the constrained paths for this revision. An empty set is unassessed.
    std::optional<SiRules> routed{};
};

struct ConnectorStitchMetric {
    std::string ref{};
    Vec2 center_um{0.0, 0.0};
    int stitching_vias_within_radius = 0;
    std::optional<double> nearest_stitch_via_mm = std::nullopt;
    bool meets_minimum = false;
};

struct TwoLayerReturnPathMetrics {
    bool applicable = false;
    double bottom_layer_signal_length_mm = 0.0;
    double total_signal_length_mm = 0.0;
    double bottom_signal_ratio = 0.0;
    int bottom_signal_segment_count = 0;
    double connector_radius_mm = 5.0;
    int total_connectors = 0;
    int connectors_with_stitching = 0;
    int connectors_missing_stitching = 0;
    std::vector<ConnectorStitchMetric> connectors{};
};

struct SiAuditReport {
    CheckStatus check_impedance = CheckStatus::Unavailable;
    CheckStatus check_reference_planes = CheckStatus::Unavailable;
    CheckStatus check_return_vias = CheckStatus::Unavailable;
    CheckStatus check_gate_loops = CheckStatus::Unavailable;

    int audited_net_count = 0;
    int audited_segment_count = 0;
    int audited_transition_count = 0;

    std::vector<std::string> impedance_unavailable_reasons;
    std::vector<ImpedanceDeviationFinding> impedance_deviations;
    std::vector<ReferencePlaneSplitFinding> reference_splits;
    std::vector<ReturnViaFinding> return_via_findings;
    std::vector<ReferenceTransition> reference_transitions;
    std::optional<TwoLayerReturnPathMetrics> two_layer_return_path = std::nullopt;
    std::vector<GateLoopAuditSummary> gate_loops;
    std::vector<GateLoopHazard> gate_loop_hazards;
    std::vector<PadCutoutCheck> pad_cutouts;
    std::optional<SiReport> routed{};  // Advisory only. Keep the board grade independent.
};

const char* transition_status_name(CheckStatus status);
std::string format_reference_transitions_json(const SiAuditReport& report);

SiAuditReport audit_board_signal_integrity(const KiCadPcb& pcb,
                                           const KiCadDesignRules* rules = nullptr,
                                           const SiAuditOptions& options = {});

// ---------------------------------------------------------------------------
// 3. Manufacturing & Hygiene Audit + Deterministic Safe Repairs
// ---------------------------------------------------------------------------

enum class HygieneKind {
    OrphanStub,
    RedundantLoop,
    AcuteAcidTrap,
    SoftSliverJoint,
    DanglingVia,
    LongOffGridSegment,
    AwkwardPadEntry,
    MountingHoleClearance,
    FiducialClearance,
    SolderMaskHazard,
    SilkscreenHazard,
    PourIntrusion,
};

const char* hygiene_kind_name(HygieneKind kind);

struct HygieneFinding {
    HygieneKind kind = HygieneKind::OrphanStub;
    std::string severity = "warning";  // "error" or "warning"
    std::string net_name;
    std::string layer;
    Vec2 pos_um;
    std::optional<Vec2> start_um;
    std::optional<Vec2> end_um;
    std::optional<double> measured_value;  // length_um, angle_deg, or clearance_um
    std::optional<double> threshold_value;
    std::string reference;                 // footprint/pad ref or graphic label
    std::size_t element_index = 0;
    std::string element_uuid;              // optional KiCad object UUID (segment, via, pad)
    std::string partner_uuid;              // optional second KiCad object UUID for pair hazards
    std::string reason;
};

struct HygieneCounts {
    int orphan_stubs = 0;
    int redundant_loops = 0;
    int acute_acid_traps = 0;
    int soft_sliver_joints = 0;
    int dangling_vias = 0;
    int long_off_grid_segments = 0;
    int awkward_pad_entries = 0;
    int mounting_hole_hazards = 0;
    int fiducial_clearance_hazards = 0;
    int solder_mask_hazards = 0;
    int silkscreen_hazards = 0;
    int pour_intrusions = 0;

    int total() const {
        return orphan_stubs + redundant_loops + acute_acid_traps + soft_sliver_joints +
               dangling_vias + long_off_grid_segments + awkward_pad_entries +
               mounting_hole_hazards + fiducial_clearance_hazards +
               solder_mask_hazards + silkscreen_hazards + pour_intrusions;
    }
};

struct HygieneAuditOptions {
    double connect_tol_um = 2.0;
    double acute_angle_threshold_deg = 89.5;
    double micro_segment_um = 50.0;
    double sliver_gap_max_um = 50.0;
    double grid_um = 50.0;                   // 0 disables endpoint grid snapping check
    double grid_tolerance_um = 2.0;
    double long_off_grid_min_length_um = 500.0;
    double octilinear_angle_tol_deg = 1.0;
    double pad_entry_angle_tol_deg = 5.0;
    double fine_pitch_pad_width_um = 600.0;
    double mounting_hole_min_drill_um = 2000.0;
    double mounting_hole_clearance_um = 500.0;
    double solder_mask_clearance_um = 100.0;
    // When true, use the board/project solder_mask_min_width (0 um default) and honor
    // allow_soldermask_bridges for KiCad-parity solder-mask bridge checks.
    bool use_board_mask_min_width = false;
    std::optional<double> board_solder_mask_min_width_um;
    bool ignore_solder_mask_bridge = false;
    double silkscreen_pad_clearance_um = 150.0;
    double silkscreen_min_text_height_um = 800.0;    // 0.8 mm minimum readable silkscreen text height
    double silkscreen_min_text_thickness_um = 150.0; // 0.15 mm minimum readable silkscreen text stroke width
    double silkscreen_min_line_width_um = 120.0;     // 0.12 mm minimum readable silkscreen graphic line width
    bool check_silkscreen_text_height = true;
    bool check_silkscreen_line_width = true;
    bool check_silkscreen_under_body = true;
    bool check_silkscreen_reading_directions = true;
    std::vector<NetCurrentSpec> net_currents{};
};

struct PourCrossSection {
    std::string from_pin{};
    std::string to_pin{};
    double current_a = 0;
    std::optional<double> without_foreign_mm2{};
    std::optional<double> with_foreign_mm2{};
    std::string error{};
};

struct PourAudit {
    std::size_t zone_index = 0;
    std::string net{};
    std::string layer{};
    int intrusions = 0;
    double length_inside_um = 0;
    bool cut = false;
    std::vector<std::string> offending_nets{};
    std::vector<PourCrossSection> cross_sections{};
};

struct SilkscreenBoardIdReport {
    std::string title;
    std::string revision;
    bool title_readable = false;
    bool revision_readable = false;
    std::string summary;  // One line when a board name or revision cannot be read on the board.
};

struct HygieneAuditReport {
    HygieneCounts counts;
    std::vector<HygieneFinding> findings;
    std::vector<PourAudit> pours{};
    SilkscreenBoardIdReport board_id;
};

// Run only the power pour check on a saved board.
HygieneAuditReport audit_pour_intrusions(const KiCadPcb& pcb, const HygieneAuditOptions& options = {});
std::string format_pour_audit_json(const std::vector<PourAudit>& pours);

HygieneAuditReport audit_board_hygiene(const KiCadPcb& pcb,
                                       const KiCadDesignRules* rules = nullptr,
                                       const HygieneAuditOptions& options = {});

struct HygieneRepairOptions {
    bool prune_orphan_stubs = true;
    bool prune_dangling_vias = true;
    bool respect_locked = true;
    double connect_tol_um = 2.0;
};

struct HygieneRepairResult {
    bool refused = false;
    std::string refusal_reason;
    bool connectivity_preserved = true;
    int removed_stub_segments = 0;
    int removed_dangling_vias = 0;
    int skipped_locked_elements = 0;
    int rolled_back_for_connectivity = 0;
    std::vector<std::size_t> removed_segment_indices;
    std::vector<std::size_t> removed_via_indices;
    KiCadEditSet edits;
    std::string repaired_pcb_text;
    std::vector<std::string> notes;
};

// Safe, deterministic opt-in hygiene cleanup guarded by pad-to-pad connectivity preservation.
HygieneRepairResult apply_safe_hygiene_repairs(const KiCadPcb& pcb,
                                               const HygieneRepairOptions& options = {});
HygieneRepairResult apply_safe_hygiene_repairs(const KiCadPcb&, const HygieneRepairOptions&, std::stop_token);

// ---------------------------------------------------------------------------
// 4. Step-Level Improvement Gate & Single Designer Verdict Engine
// ---------------------------------------------------------------------------

struct BoardGrade {
    int drc_violations = 0;
    int unrouted_connections = 0;
    double objective_score = 0.0;  // lower is better

    int routed_connections = 0;
    int total_connections = 0;
    int via_count = 0;
    double total_wirelength_um = 0.0;
    int hygiene_findings = 0;
    int si_findings = 0;

    // Optional stable violation identities (multiset) and connected pad-pair identities
    // for strict monotonic gating: when populated, any newly introduced violation or
    // broken previously-connected pair is rejected even if aggregate counts improve.
    std::vector<std::string> violation_ids;
    std::vector<std::string> connected_pair_ids;
    // Errors reported by the custom-rule reader (kept separate from drc_violations; plan item 383).
    std::vector<std::string> dru_reader_errors;
};

struct GatePolicy {
    bool allow_equal_objective = false;
    double objective_epsilon = 1e-9;
};

struct GateDecisionRecord {
    std::string step_name;
    BoardGrade before;
    BoardGrade after;
    bool accepted = false;
    bool rolled_back = false;
    std::string reason;
};

// Compute a deterministic scalar objective (lower is better) from copper metrics and audit counts.
double compute_board_objective(const KiCadPcb& pcb,
                               const SiAuditReport* si = nullptr,
                               const HygieneAuditReport* hygiene = nullptr,
                               const CopperOverlapReport* overlap = nullptr);

class ImprovementGate {
public:
    explicit ImprovementGate(GatePolicy policy = {}) : policy_(policy) {}

    // Pure lexicographic evaluation of (drc_violations, unrouted_connections, objective_score).
    GateDecisionRecord evaluate(std::string_view step_name,
                                const BoardGrade& before,
                                const BoardGrade& after);

    // Snapshot `state`, execute `step_fn(state)`, grade via `grade_fn(state)`, and roll back
    // `state` to the snapshot if the step regresses DRC, connectivity, or objective, or throws.
    template <typename State, typename StepFn, typename GradeFn>
    GateDecisionRecord run_step(std::string_view step_name,
                                State& state,
                                StepFn&& step_fn,
                                GradeFn&& grade_fn) {
        const BoardGrade before = grade_fn(state);
        State snapshot = state;
        try {
            step_fn(state);
            const BoardGrade after = grade_fn(state);
            GateDecisionRecord rec = evaluate(step_name, before, after);
            if (!rec.accepted) {
                state = std::move(snapshot);
                rec.rolled_back = true;
                if (!history_.empty()) history_.back().rolled_back = true;
            }
            return rec;
        } catch (...) {
            state = std::move(snapshot);
            throw;
        }
    }

    const std::vector<GateDecisionRecord>& history() const { return history_; }
    void clear_history() { history_.clear(); }

private:
    GatePolicy policy_;
    std::vector<GateDecisionRecord> history_;
};

enum class BoardVerdict {
    CompleteClean,      // 0 DRC, 0 unrouted, no fab-floor escalation (exit 0)
    CompleteEscalated,  // 0 DRC, 0 unrouted, fab-floor escalation used (exit 0, or 2 if strict)
    Incomplete,         // 0 DRC, >= 1 unrouted or unattempted connection (exit 1)
    DrcFailed,          // >= 1 new DRC violation (exit 2)
};

const char* board_verdict_name(BoardVerdict verdict);

struct BoardVerdictInput {
    int total_connections = 0;
    int routed_connections = 0;
    int unrouted_connections = 0;
    int connections_not_attempted = 0;
    int drc_violations = 0;
    bool used_fab_floor_escalation = false;
    std::vector<std::string> escalated_nets;
    bool strict_escalation_exit = false;  // applies only after the native check passed
    FabRuleCheck rule_checks{};
    std::vector<std::string> checks_not_run;
    int fab_limits_failed = 0;   // Findings against the limits of the selected fabrication profile.
    int insulation_failed = 0;   // Domain pairs with a failed requirement.
    int insulation_unknown = 0;  // Domain pairs without a result.
    int copper_overlap_failed = 0;   // Net pairs exceeding their parallel-plate capacitance limit.
    int copper_overlap_unknown = 0;  // Net pairs with an unknown overlap capacitance estimate.
    int gap_rules_unknown = 0;   // Gap rules of the board without a result.
    int unread_custom_rules = 0;  // Custom rules refused by the audit's rule reader (plan item 383).
    bool fab_profile_condition_mismatch = false;  // A selected limit cannot apply to this board.
    std::vector<std::string> fab_unverified_limits;  // Applicable checks without a confirmed service limit.
    bool xsignal_failed = false;
    bool xsignal_unassessed = false;
};

struct BoardVerdictReport {
    BoardVerdict verdict = BoardVerdict::CompleteClean;
    std::string verdict_name;
    int exit_code = 0;
    std::string exit_code_policy;
    std::string summary;
    std::vector<std::string> reasons;
    std::vector<std::string> checks_not_run;
    FabRuleCheck rule_checks{};
};

BoardVerdictReport classify_board_verdict(const BoardVerdictInput& input);

// ---------------------------------------------------------------------------
// 5. Consolidated Read-Only Whole-Board Audit & Deterministic JSON Serializer
// ---------------------------------------------------------------------------

// The caller specifies the design limits. An empty request leaves the report unchanged.
struct PlacementMeasurement {
    std::string check{};
    std::string subject{};
    std::string unit{};
    std::string comparison{};
    std::optional<double> measured = std::nullopt;
    std::optional<double> permitted = std::nullopt;
    std::string status{};  // pass, fail or skipped
    std::string reason{};
};

using PlacementAudit = std::vector<PlacementMeasurement>;
PlacementAudit audit_placement_intent(const KiCadPcb& pcb, const PlacementIntent& intent);
std::string format_placement_audit_json(const PlacementAudit& audit);

constexpr double kDefaultMinInsideRadiusUm = 250.0;

struct InsideCornerFinding {
    Vec2 position_um{};
    double radius_um = 0.0;
    std::string layer = "Edge.Cuts";
    std::string source_kind = "outline_corner";
    std::string reference{};
    std::string object_id{};
};

struct InsideCornerReport {
    double min_radius_um = kDefaultMinInsideRadiusUm;
    std::size_t contours = 0;
    int checked = 0;
    int skipped = 0;
    std::optional<double> smallest_um = std::nullopt;
    std::vector<InsideCornerFinding> findings{};

    const char* status() const {
        if (!contours) return checked ? "partial" : "not_run";
        return skipped ? "partial" : "complete";
    }
};

InsideCornerReport audit_inside_corners(const KiCadPcb& pcb, double min_radius_um);
std::string format_inside_corners_json(const InsideCornerReport& report);

struct BoardAuditOptions {
    StackupLayerImpedanceRequest impedance_request{};
    SiAuditOptions si{};
    SignalBoundaryAuditOptions signal_boundaries{};
    HygieneAuditOptions hygiene{};
    AntipadSliverAuditOptions antipad_sliver{};
    ParallelRunAuditOptions parallel_runs{};
    CommutationLoopAuditOptions commutation_loops{};
    std::optional<BoardVerdictInput> verdict_input = std::nullopt;
    DensityProfile density_profile{};
    bool density_fills_stale = false;
    NetBoundsMap net_bounds{};
    InsulationSpec insulation{};
    CopperOverlapSpec copper_overlap{};
    PlacementIntent placement_intent{};
    AssemblyPlacementAuditOptions assembly_placement{};
    ConnectorMatingAuditOptions connector_mating{};
    double min_inside_radius_um = kDefaultMinInsideRadiusUm;
    FindingWitnessOptions witness_options{};
    // Without a value, audit_board() selects the profile from the copper layer count. The report names the
    // profile that the audit used (BoardAuditReport::fab_profile.profile.id).
    std::optional<FabCapabilityProfile> fab_profile;
    std::vector<ZoneFamilySpec> zone_families{};
    std::vector<VminCaseSpec> vmin_signoff_cases{};
    std::optional<AssemblyVariantOptions> assembly_variant;
    std::optional<PickAndPlaceOptions> pick_and_place;
    std::optional<std::string> tool_access_json;
    std::optional<std::string> regulator_feedback_json;
    const PartDataCache* vmin_part_cache = nullptr;
    std::optional<PassiveRatingOptions> passive_ratings;
    std::optional<PdnImpedanceOptions> pdn_impedance;
    std::optional<PdnCavityRequest> pdn_cavity;
    std::vector<SenseTapContract> sense_taps;
    std::vector<DecouplingLoopSpec> decoupling_loops;
    std::vector<DiffChannelSpec> channels{};
    std::vector<XSignalSpec> xsignals{};
    std::vector<XSignalGroupSpec> xsignal_groups{};
    XSignalAuditOptions xsignal_options{};
    std::vector<ProtectionCheckSpec> protection_checks{};  // From the plan. Empty: no check.
    std::optional<GroundJoinSpec> ground_joins{};          // From the plan. Absent: list joins with no verdict.
    SemanticSilkscreenOptions semantic_silkscreen{};
    std::string raw_dru_text{};
    std::optional<PanelProfile> panel_profile;
    PassiveEntryProfile passive_entry{};
    ViaStubOptions via_stubs{};
    EmcAuditOptions emc{};
    bool post_route = false;  // Preserve the router's verdict policy for its optional report.
    std::optional<FabWeightMaskOptions> fab_weight_mask;
    std::optional<TestAccessOptions> test_access;
    std::optional<DftPlan> dft_coverage;
};

// Courtyard and board edge gaps compared with the custom rules (plan item 332).
struct PlacementRulesAudit {
    std::size_t rule_count = 0;  // rules with courtyard_clearance or physical_clearance
    std::vector<PlacementLegalityViolation> findings;

    bool empty() const { return rule_count == 0; }
    int failed() const;         // gaps that KiCad reports as an error
    int not_evaluated() const;  // rules without a result
};

PlacementRulesAudit audit_placement_rules(const KiCadPcb& pcb, const KiCadDesignRules& rules);
std::string format_placement_rules_json(const PlacementRulesAudit& audit);

struct BoardAuditReport {
    int schema_version = kBoardAuditReportSchemaVersion;
    bool read_only = true;
    std::vector<StackupLayerImpedanceSummary> stackup_impedances;
    SiAuditReport si;
    SignalBoundaryAuditReport signal_boundaries;
    HygieneAuditReport hygiene;
    SemanticSilkscreenReport semantic_silkscreen;
    AntipadSliverAuditReport antipad_sliver;
    ParallelRunReport parallel_runs;
    CommutationLoopAuditReport commutation_loops;
    std::vector<GateDecisionRecord> gate_history;
    std::optional<BoardVerdictReport> verdict;
    CopperDensity copper_density;
    NetBoundsReport net_bounds;
    InsulationReport insulation{};
    CopperOverlapReport copper_overlap{};
    std::vector<DiffChannelAuditReport> diff_channels;
    XSignalAuditReport xsignals;
    std::vector<ProtectionCheckReport> protection_checks;
    GroundJoinAuditReport ground_joins;
    PlacementAudit placement_intent;
    PlacementRulesAudit placement_rules{};
    AssemblyPlacementAuditReport assembly_placement;
    ConnectorMatingReport connector_mating;
    InsideCornerReport inside_corners;
    OpenPinReport open_pins;
    FindingWitnessBundle finding_witnesses;
    BoardZoneSignature zone_signature;
    ZoneFillCheckReport zone_fill_check;
    FabProfileAuditReport fab_profile;
    PowerStageAuditReport power_stage_pours;
    std::optional<AssemblyVariantReport> assembly_variant;
    std::optional<PickAndPlaceReport> pick_and_place;
    std::optional<ToolAccessReport> tool_access;
    std::optional<FeedbackReport> regulator_feedback;
    std::vector<VminCaseSignoffResult> vmin_signoff;
    std::optional<PassiveRatingReport> passive_ratings;
    std::optional<PdnImpedanceReport> pdn_impedance;
    std::optional<PdnCavityReport> pdn_cavity;
    SenseTapBoardAuditReport sense_tap_audit;
    std::optional<RuleCoverageReport> rule_coverage{};
    std::optional<PanelAuditReport> panel;
    PassiveEntryReport passive_entry;
    ViaStubReport via_stubs{};
    EmcAuditReport emc{};
    std::optional<FabWeightMaskAudit> fab_weight_mask;
    std::optional<TestAccessReport> test_access;
    std::optional<DftCoverageReport> dft_coverage;
};

BoardAuditReport audit_board(const KiCadPcb& pcb,
                             const KiCadDesignRules* rules = nullptr,
                             const BoardAuditOptions& options = {});

// Compare zone-family semantic signatures across native write-back or format conversion
// (plan item 198). The two-argument overload checks post-refill filled copper and pad contacts.
ZoneComparisonReport audit_zone_conversion_parity(const KiCadPcb& before_pcb,
                                                  const KiCadPcb& after_pcb);
ZoneComparisonReport audit_zone_conversion_parity(const KiCadPcb& before_pcb,
                                                  const KiCadPcb& after_pcb,
                                                  const ZoneComparisonOptions& options);

// Deterministic, versioned JSON serialization (schema_version = 1).
std::string format_semantic_silkscreen_json(const SemanticSilkscreenReport& ss);
std::string format_open_pins_json(const OpenPinReport& report);
std::string format_board_audit_json(const BoardAuditReport& report);

// Convert native copper arcs to chords for the read-only audits. Each chord keeps the arc UUID.
// Set enclose_copper for a clearance test. The width of each chord then includes the chord error.
std::vector<KiCadSegment> extract_routed_copper_arc_segments(const KiCadPcb& pcb, bool enclose_copper = false);

}  // namespace kr
