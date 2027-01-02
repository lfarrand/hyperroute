// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Declarative versioned JSON routing plan schema and headless multi-stage
// pipeline orchestrator (plan item 72, PR 1 of 2).
//
// Conventions:
//  * Zero external JSON dependencies: self-contained strict RFC 8259 JSON
//    parser and canonical serializer with schema_version = 1.
//  * Strict unknown-key rejection: any unknown top-level key, unknown stage
//    kind, unknown parameter, duplicate object key, wrong JSON type, or
//    out-of-range value produces a structured PlanValidationError naming the
//    exact JSON path (e.g., "stages[1].unknown_opt").
//  * Deterministic execution: budgets and tie-breakers never depend on
//    wall-clock time or thread count; canonical report serialization with
//    include_timing = false is byte-identical across 1 and N threads.
//  * Step-level improvement gate: stages with rollback_on_regression = true
//    compare pre-stage and post-stage (drc_violations, unrouted_connections,
//    vias, track_um_quantized) and roll back cleanly to the pre-stage
//    RouteResult snapshot on regression.

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "kr/board.hpp"
#include "kr/bypass_reserve.hpp"
#include "kr/copper_overlap.hpp"
#include "kr/diff_channel_audit.hpp"
#include "kr/gate_loop.hpp"
#include "kr/passive_ratings.hpp"
#include "kr/pdn_impedance.hpp"
#include "kr/ground_join_audit.hpp"
#include "kr/parallel_runs.hpp"
#include "kr/protection_audit.hpp"
#include "kr/router.hpp"
#include "kr/sense_tap.hpp"
#include "kr/track_targets.hpp"
#include "kr/xsignal.hpp"

namespace kr {

inline constexpr int kRoutingPlanSchemaVersion = 1;
inline constexpr int kPlanReportSchemaVersion = 1;
inline constexpr std::string_view kPipelinePlanKind = "hyperroute_pipeline_plan";
inline constexpr std::string_view kPluginPlanKind = "hyperroute_routing_plan";

enum class PlanStageKind {
    AutoPlanes = 0,
    Escape = 1,
    DiffPairs = 2,
    Route = 3,
    LengthMatch = 4,
    CleanupHygiene = 5,
    Verify = 6,
};

const char* plan_stage_kind_name(PlanStageKind kind);
std::optional<PlanStageKind> parse_plan_stage_kind(std::string_view name);

enum class DiffPairStageMode {
    Joint = 0,
    LeadAndFollow = 1,
};

const char* diff_pair_stage_mode_name(DiffPairStageMode mode);
std::optional<DiffPairStageMode> parse_diff_pair_stage_mode(std::string_view name);

enum class IncrementalMode {
    Auto = 0,
    Off = 1,
    On = 2,
};

const char* incremental_mode_name(IncrementalMode mode);
std::optional<IncrementalMode> parse_incremental_mode(std::string_view name);

enum class PlanVerdict {
    CompleteClean = 0,
    CompleteEscalated = 1,
    Incomplete = 2,
    DrcFailed = 3,
};

const char* plan_verdict_name(PlanVerdict verdict);

// ---------------------------------------------------------------------------
// Per-stage parameter schemas
// ---------------------------------------------------------------------------

struct AutoPlanesStageParams {
    std::vector<std::string> plane_specs;  // explicit "NET:LAYER" assignments
    double plane_share_um = 0.0;           // hierarchical leader/follower via-sharing radius in um
    std::vector<std::string> solid_nets;   // nets emitted with solid pad connections
    bool allow_split_planes = true;        // allow multi-net inner split planes
    bool auto_detect = true;               // auto-detect GND/power rails when plane_specs is empty
    bool power_stage_pours = false;        // opt-in switching power-stage polygon bridges & nested zone families

    bool operator==(const AutoPlanesStageParams&) const = default;
};

struct EscapeStageParams {
    bool escape_planner = true;
    bool escape_lanes = false;
    std::vector<std::string> target_refs;
    std::vector<std::string> target_classes;

    bool operator==(const EscapeStageParams&) const = default;
};

struct DiffPairRuleSpec {
    std::string name;
    double width_um = 0.0;
    double gap_um = 0.0;
    std::optional<double> skew_budget_mm = std::nullopt;
    std::optional<double> skew_budget_ps = std::nullopt;
    // The P pad and the N pad ("REF-PIN") of each stop, from the source to the load.
    std::vector<std::array<std::string, 2>> path{};
    // Optional trunk width/gap, breakout distance, narrow-leg layer, share, and uncoupled limits (plan item 368).
    std::optional<double> trunk_width_um = std::nullopt;
    std::optional<double> trunk_gap_um = std::nullopt;
    std::optional<double> breakout_width_um = std::nullopt;
    std::optional<double> max_breakout_mm = std::nullopt;
    std::optional<double> max_leg_length_mm = std::nullopt;
    std::optional<std::vector<std::string>> narrow_leg_layers = std::nullopt;
    std::optional<double> max_narrow_share = std::nullopt;
    std::optional<double> uncoupled_length_limit_mm = std::nullopt;

    bool operator==(const DiffPairRuleSpec&) const = default;
};

struct DiffPairsStageParams {
    DiffPairStageMode mode = DiffPairStageMode::Joint;
    std::vector<DiffPairRuleSpec> pair_rules;
    std::optional<double> skew_budget_mm = std::nullopt;
    std::optional<double> skew_budget_ps = std::nullopt;
    std::optional<double> max_breakout_mm = std::nullopt;
    std::optional<double> max_leg_length_mm = std::nullopt;
    std::optional<std::vector<std::string>> narrow_leg_layers = std::nullopt;
    std::optional<double> max_narrow_share = std::nullopt;
    std::optional<double> uncoupled_length_limit_mm = std::nullopt;

    bool operator==(const DiffPairsStageParams&) const = default;
};

struct RouteStageParams {
    bool wide_batch = false;
    bool parallel_astar = false;
    bool global_route = false;
    int portfolio = 1;           // 1..16
    int threads = 0;             // 0 = all hardware threads, 0..256
    int max_iterations = 40;     // 1..10000
    std::vector<std::string> net_patterns;
    std::vector<std::string> protect_nets;
    IncrementalMode incremental = IncrementalMode::Auto;
    std::optional<double> clearance_scale = std::nullopt;  // This route stage only. The minimum factor is 1.
    bool wide_batch_explicit = false;
    bool max_iterations_explicit = false;
    bool bus_corridors = false;
    std::vector<std::string> guide_layers = {};
    std::string guide_mode = "soft";  // "soft" or "hard"
    std::string place_mode = "off";   // "off", "missing", or "all"
    int place_rounds = 4;             // 1..20
    std::string floorplan = {};       // optional JSON floorplan path

    std::vector<TrackTarget> track_targets{};

    bool operator==(const RouteStageParams& o) const {
        return wide_batch == o.wide_batch && parallel_astar == o.parallel_astar &&
               global_route == o.global_route && portfolio == o.portfolio && threads == o.threads &&
               max_iterations == o.max_iterations && net_patterns == o.net_patterns &&
               protect_nets == o.protect_nets && incremental == o.incremental &&
               clearance_scale == o.clearance_scale && bus_corridors == o.bus_corridors &&
               guide_layers == o.guide_layers && guide_mode == o.guide_mode && place_mode == o.place_mode &&
               place_rounds == o.place_rounds && floorplan == o.floorplan && track_targets == o.track_targets;
    }
};

struct PlanLengthMatchGroupSpec {
    std::string name;
    std::vector<std::string> net_patterns;
    std::optional<double> target_mm;
    std::optional<double> target_ps;
    std::optional<double> tolerance_mm;
    std::optional<double> tolerance_ps;
    std::string driver;
    std::vector<std::string> receivers;
    std::optional<double> max_diff_mm;
    std::optional<double> max_diff_ps;

    bool operator==(const PlanLengthMatchGroupSpec&) const = default;
};

struct LengthMatchStageParams {
    bool time_matching = false;
    std::optional<double> tolerance_mm;
    std::optional<double> tolerance_ps;
    std::vector<PlanLengthMatchGroupSpec> groups;

    bool operator==(const LengthMatchStageParams&) const = default;
};

struct CleanupHygieneStageParams {
    bool cleanup = true;
    bool via_reduce = false;
    bool teardrops = false;
    bool drop_dangling = false;
    std::string teardrop_options = {};

    bool operator==(const CleanupHygieneStageParams&) const = default;
};

struct VerifyStageParams {
    bool require_zero_drc = true;
    double min_routed_ratio = 1.0;  // [0.0, 1.0]
    bool refill_zones = false;
    std::map<std::string, double> decoupling_mm_by_class = {};

    bool operator==(const VerifyStageParams&) const = default;
};

using PlanStageParams = std::variant<
    AutoPlanesStageParams,
    EscapeStageParams,
    DiffPairsStageParams,
    RouteStageParams,
    LengthMatchStageParams,
    CleanupHygieneStageParams,
    VerifyStageParams>;

PlanStageParams default_stage_params(PlanStageKind kind);

struct PlanStage {
    std::string id;                    // unique non-empty stage identifier
    PlanStageKind kind = PlanStageKind::Route;
    bool enabled = true;
    bool rollback_on_regression = true;
    bool strict_objective = false;     // if true, also roll back if (vias, track_um_quantized) worsens
    PlanStageParams params = RouteStageParams{};

    bool operator==(const PlanStage&) const = default;
};

struct PinDelayWindow {
    std::string from;
    std::string to;
    double min_ps = 0;
    double max_ps = 0;
    bool operator==(const PinDelayWindow&) const = default;
};

struct PinConstraint {
    std::string net;
    std::string class_name;
    std::string topology;
    std::vector<std::string> order;
    std::string hub;
    std::optional<double> max_stub_mm;
    std::vector<PinDelayWindow> delays;
    bool operator==(const PinConstraint&) const = default;
};

struct PassiveMarginPlanConfig {
    std::optional<double> capacitor_voltage_margin;
    std::optional<double> resistor_power_margin;
    std::optional<double> inductor_current_margin;
    bool operator==(const PassiveMarginPlanConfig&) const = default;
};

struct RoutingPlan {
    int schema_version = kRoutingPlanSchemaVersion;
    std::string name;
    std::string description;
    bool fail_fast = false;
    std::vector<PlanStage> stages;
    std::optional<FabTier> fab_tier;  // Explicit "none" requires strict sizes.
    bool protect_outer_power_layers = false;  // Always protect inner power layers.
    std::vector<std::string> power_layer_allowlist;  // Exact NET:LAYER grants for automatic tracks.
    std::vector<std::string> no_neckdown_classes;
    std::vector<ProtectedArea> protected_areas;
    std::vector<PinConstraint> pin_constraints;
    std::vector<SenseTapContract> sense_taps;
    std::vector<DecouplingLoopSpec> decoupling_loops;
    std::vector<DiffChannelSpec> channels;
    std::vector<ZoneFamilySpec> zone_families;
    std::vector<GateLoopSpec> gate_loops;
    std::vector<ProtectionCheckSpec> protection_checks;
    std::map<std::string, PassiveRailVoltage> rail_voltages;
    std::optional<PassiveMarginPlanConfig> passive_margins;
    std::optional<LayerDirectionProfile> router_profile;
    std::vector<PdnRailTargetSpec> pdn_rails;
    std::optional<GroundJoinSpec> ground_joins;
    CopperOverlapSpec copper_overlap;
    ParallelRunSpec parallel_runs;
    std::vector<XSignalSpec> xsignals;
    std::vector<XSignalGroupSpec> xsignal_groups;
    std::vector<XSignalDiscoverySpec> xsignal_discoveries;

    bool operator==(const RoutingPlan&) const = default;
};

// ---------------------------------------------------------------------------
// Schema validation, parsing, serialization, and presets
// ---------------------------------------------------------------------------

struct PlanValidationError {
    std::string path;
    std::string message;
    std::size_t line = 0;
    std::size_t column = 0;
    bool unknown_key = false;  // Show the key before any missing-field errors in the CLI.

    std::string format() const;
    bool operator==(const PlanValidationError&) const = default;
};

struct PlanParseResult {
    bool ok = false;
    RoutingPlan plan;
    std::vector<PlanValidationError> errors;
};

// Validate an in-memory RoutingPlan against all schema_version = 1 invariants.
std::vector<PlanValidationError> validate_routing_plan(const RoutingPlan& plan);

// Strictly parse and validate a JSON routing plan (rejecting unknown keys,
// duplicate object keys, wrong types, malformed syntax, and out-of-range values).
// For enabled plugin stages, report unsupported requests at stages[i].options.<key>.
PlanParseResult parse_routing_plan_json(std::string_view json_text);

// Canonical deterministic JSON serializer (kind = "hyperroute_pipeline_plan").
// Guarantees parse(serialize(plan)) == plan and serialize(parse(serialize(plan))) == serialize(plan)
// byte-for-byte.
std::string serialize_routing_plan_json(const RoutingPlan& plan);

// Export a plan for the KiCad IPC plugin. Its settings format ("hyperroute_routing_plan")
// has one tab per stage kind. For repeated kinds, export the native pipeline document
// that the plugin can load by path, preserving stage order, IDs, gates and parameters.
// Pass the runner's base options when exporting a plan with per-run settings.
std::string serialize_plugin_routing_plan_json(const RoutingPlan& plan);
std::string serialize_plugin_routing_plan_json(const RoutingPlan& plan, const RouterOptions& options);

// Standard safe multi-stage pipeline preset (route -> cleanup_hygiene -> verify).
RoutingPlan make_default_autoroute_plan();

// Power-plane whole-board pipeline preset (auto_planes -> route -> verify).
RoutingPlan make_power_plane_autoroute_plan(
    std::vector<std::string> plane_specs = {},
    double plane_share_um = 0.0,
    std::vector<std::string> solid_nets = {},
    bool allow_split_planes = true);

// ---------------------------------------------------------------------------
// Headless multi-stage pipeline orchestrator
// ---------------------------------------------------------------------------

struct StageMetrics {
    int drc_violations = 0;
    int connections = 0;
    int connections_routed = 0;
    int unrouted_connections = 0;
    int vias = 0;
    double track_mm = 0.0;
    long long track_um_quantized = 0;

    bool operator==(const StageMetrics&) const = default;
};

// Include static pad pairs in the clearance check. Estimate plane connectivity from
// the outlines. A thermal gap needs proof of a spoke from the actual fill.
StageMetrics compute_stage_metrics(
    const Board& board,
    const RouteResult& result,
    const RouterOptions& verify_opt,
    std::vector<Violation>* out_violations = nullptr,
    const std::vector<std::string>& skipped = {});  // Do not count the open connections of these nets.

namespace detail {
// Only a KiCad refill of the final copper can supply this evidence.
struct PourCheck {
    std::string pcb_text;
    std::map<std::string, int> opens;
    std::string version;
};
struct SkippedNetCounts {
    int net = -1;
    int routed = 0;
    int existing = 0;          // the connections that the tracks and the pours of the input make
    int open = 0;              // the number of open connections
    bool must_connect = false;  // The net has a pour, so its open connections count.
    std::string note;
    std::optional<PourConnections> pour;
};
// Only a skipped net without a pour can stay open.
std::vector<int> skipped_nets_without_pours(const Board& board, const RouterOptions& options);
bool has_skipped_pour(const Board& board, const RouterOptions& options, const RouteResult& result);
// The skipped nets in board order. Only an open net that can stay open gets a note.
std::vector<SkippedNetCounts> skipped_net_counts(const Board& board, const RouterOptions& options,
                                                 const RouteResult& result, const PourCheck* check = nullptr);
// Apply this one time to the result of a direct route or of a plan. The copper of the board then gives the counts of
// each skipped net. The open connections of a net without a pour do not count, and a note gives them.
void count_skipped_nets(const Board& board, const RouterOptions& options, RouteResult& result,
                        const PourCheck* check = nullptr);
}  // namespace detail

struct PlanStageContext {
    const Board& board;
    RouterOptions& options;
    RouteResult& result;
    bool has_routed = false;
    int stage_index = 0;
    std::vector<std::string> skipped{};  // The stage does not count the open connections of these nets.
};

// A violation that a stage candidate adds. The position uses the frame of the DSN, as in the run report.
struct StageViolation {
    std::string type;
    std::string net;
    std::string other;  // empty for an obstacle without a net
    std::string layer;  // "*.Cu" for a via or a hole
    Vec2 where;
};

struct StagePairWidthLayer {
    std::string layer;
    double width_um = 0.0;
    double leg_p_length_mm = 0.0;
    double leg_n_length_mm = 0.0;
    double total_length_mm = 0.0;
    bool narrow = false;

    bool operator==(const StagePairWidthLayer&) const = default;
};

// The result of one differential pair of a native pair stage.
struct StagePair {
    std::string name;
    std::string net_p;
    std::string net_n;
    bool ok = false;
    std::string reason;  // empty for a pair that passes
    std::vector<StagePairWidthLayer> length_by_width_layer{};
};

// Telemetry for opt-in differential-pair escape-trap guard and reload length check (item 1106).
struct StageDiffEscapeGuard {
    bool enabled = false;
    int trapped_pads_before = 0;
    int trapped_pads_after = 0;
    int guard_passes_run = 0;
    int probe_expansions = 0;
    int rerouted_pairs = 0;
    int rollbacks = 0;
    double guard_radius_um = 0.0;
    bool improved = false;
    bool modified = false;
    std::vector<std::string> trapped_pad_ids_before;
    std::vector<std::string> trapped_pad_ids_after;
    std::vector<std::string> guard_pad_ids;
    bool reload_length_checked = false;
    bool reload_length_ok = true;
    double max_reload_length_delta_um = 0.0;
};

struct PlanStageOutcome {
    bool ok = true;
    bool escalated = false;
    bool stopped_early = false;
    std::string time_limit_phase;
    long long expansions = 0;
    long long searches = 0;
    std::string note;
    std::string error;
    // Optional floor override for tests/external checks that add simulated DRC violations
    // beyond exact verify_routes() findings. Never lowers real measured violations.
    std::optional<int> drc_violations_override;
    // Optional authoritative open connection count from an external refilled-zone check.
    std::optional<int> unrouted_override;
    detail::PourCheck pour_check;
    // External checker versions discovered while running the stage (for example, kicad-cli).
    std::map<std::string, std::string> checker_versions;
    // With `ok` false: a part of the request passed. The runner keeps that part, and the plan is incomplete.
    bool partial = false;
    std::vector<StagePair> pairs;
    std::vector<StageViolation> violations;
    std::vector<TrackShortfall> shortfalls{};
    std::optional<StageDiffEscapeGuard> diff_escape_guard;
};

namespace detail {
// Names and the layer for the plan report. `result` holds the copper that `violations` describes.
std::vector<StageViolation> describe_violations(const Board& board, const RouteResult& result,
                                                const std::vector<Violation>& violations);
}  // namespace detail

using PlanStageHandler = std::function<PlanStageOutcome(const PlanStage& stage, PlanStageContext& ctx)>;

struct StageExecutionReport {
    int index = 0;
    std::string id;
    PlanStageKind kind = PlanStageKind::Route;
    bool enabled = true;
    bool executed = false;
    bool skipped = false;
    bool ok = true;
    bool escalated = false;
    bool stopped_early = false;
    std::string time_limit_phase;
    bool rollback_on_regression = true;
    bool strict_objective = false;
    bool rolled_back = false;
    std::string rollback_reason;
    long long expansions = 0;
    long long searches = 0;
    double seconds = 0.0;
    StageMetrics before;
    StageMetrics after;  // candidate metrics immediately after stage execution
    StageMetrics kept;   // kept metrics after improvement gate / rollback decision
    int delta_drc = 0;
    int delta_unrouted = 0;
    int delta_vias = 0;
    long long delta_track_um = 0;
    std::string note;
    std::string error;
    bool partial = false;
    std::vector<StagePair> pairs;
    std::vector<StageViolation> violations;  // of the candidate, also if the runner removed it
    std::vector<TrackShortfall> shortfalls{};
    std::optional<StageDiffEscapeGuard> diff_escape_guard;
};

struct PinAudit {
    std::string net;
    std::vector<std::string> violations;
    std::vector<std::pair<std::string, double>> stubs_mm;
    struct Delay {
        std::string from;
        std::string to;
        double ps;
    };
    std::vector<Delay> delays;  // Empty if the path is unknown.
};

struct PlanExecutionReport {
    int schema_version = kPlanReportSchemaVersion;
    std::string plan_name;
    PlanVerdict verdict = PlanVerdict::Incomplete;
    bool ok = false;
    bool stopped_early = false;
    std::string time_limit_phase;
    long long total_expansions = 0;
    long long total_searches = 0;
    double total_seconds = 0.0;
    int stages_executed = 0;
    int stages_skipped = 0;
    int stages_rolled_back = 0;
    StageMetrics final_metrics;
    std::vector<StageExecutionReport> stages;
    std::vector<PlanValidationError> validation_errors;
    RouteResult result;
    std::vector<Violation> violations;
    FabRuleCheck rule_checks;
    std::vector<PinAudit> pin_audits;
    std::string pin_delay_model = "estimated_fr4";
    std::vector<std::pair<std::string, std::string>> pin_delay_layers;  // Layer name, model.
    std::vector<std::string> pin_delay_warnings;
    SenseTapBoardAuditReport sense_tap_audit;
    std::vector<BypassTrial> bypass_trials;  // One for each loop with reserve_before_routing.
    std::string checked_pcb_text;  // A copy for the audit. Keep the output board unchanged.
    std::string native_pcb_text;  // Last accepted board. Do not copy it into the JSON report.
    // Board integrity digests and provenance labels (Plan item 115).
    std::string input_board_sha256;
    std::string output_board_sha256;
    std::string benchmark_version;
    std::string fab_profile;
    std::map<std::string, std::string> checker_versions;
    std::string build_commit;
    std::string budget;
};

// Serialize a PlanExecutionReport as canonical deterministic JSON.
// When include_timing == false, wall-clock seconds fields are omitted so
// replay reports are 100% byte-identical across thread counts and machines.
std::string format_plan_report_json(const PlanExecutionReport& report, bool include_timing = true);

struct KiCadPcb;
struct NativePlanInputs;
struct NativePlanCheckpointConfig;

struct RoutingPlanRunnerOptions {
    RouterOptions base_options;
    // Optional thread count override applied to route stages without altering
    // deterministic routing output or canonical reports.
    std::optional<int> threads_override;
    const NativePlanInputs* native = nullptr;  // Borrowed for run().
    const NativePlanCheckpointConfig* checkpoint = nullptr;  // Borrowed for run() (plan item 369).
    bool use_route_via_reduction = false;
    // Optional raw input board bytes and provenance labels (Plan item 115).
    std::string input_board_bytes;
    std::string benchmark_version;
    std::string fab_profile;
    std::map<std::string, std::string> checker_versions;
    std::string budget;
    // Executable name or path for KiCad zone refill and DRC checks (verify refill_zones=true).
    std::string kicad_cli_command = "kicad-cli";
    // Return true if an earlier session replaces the last stage. Check the selected copper again.
    std::function<bool(RouteResult&)> select_session_checkpoint;
    // Render a session on the input board for the pour check.
    std::function<std::string(const RouteResult&)> render_for_pour_check;
    const KiCadPcb* guide_board = nullptr;  // Read the guide layers from the input board.
};

class RoutingPlanRunner {
public:
    explicit RoutingPlanRunner(RoutingPlanRunnerOptions options = {});

    // Override the built-in adapter for all stages of `kind`.
    void set_stage_handler(PlanStageKind kind, PlanStageHandler handler);

    // Override the handler for a specific stage `id` (takes precedence over kind).
    void set_stage_id_handler(std::string stage_id, PlanStageHandler handler);

    // Validate and execute `plan` deterministically against `board`.
    PlanExecutionReport run(const Board& board, const RoutingPlan& plan) const;

    // Parse, validate, and execute a JSON routing plan against `board`.
    PlanExecutionReport run_json(const Board& board, std::string_view json_text) const;

private:
    // Run the stages one time. The router keeps `held` copper, and the report counts it as routed copper.
    PlanExecutionReport run_stages(const Board& input, const RoutingPlan& plan, const BypassCopper* held) const;

    RoutingPlanRunnerOptions options_;
    std::vector<std::pair<PlanStageKind, PlanStageHandler>> kind_handlers_;
    std::vector<std::pair<std::string, PlanStageHandler>> id_handlers_;
};

// Read `decoupling_loops` from a routing plan or from {"schema_version": 1, "decoupling_loops": [...]}.
bool parse_decoupling_loops_json(std::string_view json_text, std::vector<DecouplingLoopSpec>& out_loops,
                                 std::vector<std::string>& out_errors);

}  // namespace kr
