// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Closed-loop place -> route -> solve -> verify over real copper, and trace width
// verification from design current and stackup copper weight (Plan Item 49, PR 1 of 2).
//
// Conventions:
//  * Native KiCad boards (KiCadPcb / PlacementBoard) use KiCad coordinates (+X right,
//    +Y down, um); the router (Board / RouteResult) and placer (PlacerBoard) use Y-up
//    coordinates (+X right, +Y up, um). Bridge helpers convert deterministically and
//    losslessly between frames.
//  * Every reported temperature is explicitly marked simulated (`temperatures_are_simulated
//    = true`, `kThermalDcDisclaimer`, `kPlaceRouteLoopSimulationNote`) per Decision 39.
//  * Deterministic and thread-count independent (1t == 4t bit-identical): canonical sorted
//    refdes/net ordering, fixed-index accumulation (-ffp-contract=off safe), and
//    std::locale::classic() JSON formatting.
//  * Correction policy (documented in every JSON report):
//      1. Widen-and-reroute FIRST for real-copper ampacity, IR-drop, or trace-heating
//         failures (surgical; preserves a legal placement when no part overheats).
//      2. Thermal re-placement with escalated thermal weight, lowered effective limit
//         margins, real-copper feedback, and targeted soft hotspot repulsion SECOND
//         when any part's real-copper temperature exceeds its derating limit (or both
//         actions together when both copper and part limits fail).

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/bypass_reserve.hpp"
#include "kr/current_infer.hpp"
#include "kr/current_sizing.hpp"
#include "kr/geometry.hpp"
#include "kr/gpu_placer.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/layout_copper.hpp"
#include "kr/part_data.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_closure.hpp"
#include "kr/placer.hpp"
#include "kr/power_planes.hpp"
#include "kr/region_infer.hpp"
#include "kr/router.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/thermal_placement.hpp"

namespace kr {

inline constexpr int kPlaceRouteLoopSchemaVersion = 1;

// Item 552. Keep only counts from the last negotiation pass. Never return trial copper.
struct PlacementTrial {
    int passes = 0;
    int failed_connections = 0;
    long long contested_cells = 0;  // Count each grid node once per net.
    long long expansions = 0;
    bool budget_reached = false;
    bool operator==(const PlacementTrial&) const = default;
};

// Use only the grid pitch, pass limit and clearance rules from options.
PlacementTrial run_placement_trial(const Board& board, const RouterOptions& options, long long budget);

inline constexpr const char* kPlaceRouteLoopSimulationNote =
    "Every temperature reported here is simulated (not validated against a hardware "
    "measurement); use for relative comparison and assumption-bounded verification only.";

// ---------------------------------------------------------------------------
// Verdict & targeted correction policy enumerations
// ---------------------------------------------------------------------------

enum class LoopVerdict {
    Converged,
    Uncorrectable,
    InvalidInput,
};

const char* loop_verdict_name(LoopVerdict verdict);

enum class CorrectionAction {
    None,
    WidenAndReroute,
    RePlaceThermal,
    WidenAndRePlace,
    StitchViasAndReroute,
};

const char* correction_action_name(CorrectionAction action);

// ---------------------------------------------------------------------------
// Per-layer copper thickness & real-copper current verification records
// ---------------------------------------------------------------------------

struct PlaceRouteLoopLayerCopper {
    std::string layer_name;
    int copper_order = 0;
    bool is_outer = true;
    double thickness_um = kDefaultOuterThicknessUm;
    double thickness_oz = 1.0;
    ThicknessSource source = ThicknessSource::DefaultFallback;
};

struct PlaceRouteLoopNetConstraint {
    std::string net;
    std::optional<double> max_ir_drop_v;
    std::optional<double> max_temp_rise_c;
};

struct CopperCurrentCheckEntry {
    std::string net;
    std::string from_pin;
    std::string to_pin;
    bool passed = false;
    bool routed_complete = false;
    bool solver_connected = false;

    double design_current_a = 0.0;
    double allowed_temp_rise_c = kDefaultDeltaTC;
    double ambient_temp_c = kDefaultAmbientTC;
    std::optional<double> max_ir_drop_v;

    // Pre-route target and post-route actual copper measurements.
    double target_width_um = 0.0;
    double min_routed_width_um = 0.0;
    double max_routed_width_um = 0.0;
    std::string narrowest_layer;
    double narrowest_layer_thickness_um = 0.0;
    double min_segment_ampacity_a = 0.0;
    double layer_required_width_um = 0.0;

    // Plated via-barrel ampacity check.
    int via_count = 0;
    int required_via_count = 0;
    double per_via_ampacity_a = 0.0;

    // Real-copper min-cut bottleneck & DC/thermal solve metrics (Item 45).
    double min_cross_section_mm2 = 0.0;
    double equivalent_width_um = 0.0;
    double bottleneck_required_width_um = 0.0;
    double bottleneck_ampacity_a = 0.0;
    std::string bottleneck_kind;
    std::string bottleneck_layer;
    Vec2 bottleneck_pos_um;

    double voltage_drop_v = 0.0;
    double effective_resistance_ohm = 0.0;
    double total_joule_w = 0.0;
    double max_current_density_a_mm2 = 0.0;
    double hottest_copper_c = 0.0;
    double copper_temp_rise_c = 0.0;

    // Recommended escalated width when this entry fails.
    double recommended_width_um = 0.0;
    bool prefer_plane = false;
    std::string failure_reason;
};

struct PlaceRouteLoopUnmetRequirement {
    std::string kind;    // from unmet_requirement_kind_name()
    std::string target;  // part reference, net name, or board scope
    std::string detail;
    double actual_value = 0.0;
    double limit_value = 0.0;
    double delta_value = 0.0;
    std::string unit;    // "um", "A", "C", "mV", "count"
};

struct CopperCurrentCheckResult {
    bool all_passed = true;
    int checked_count = 0;
    int passed_count = 0;
    int failed_count = 0;
    std::vector<CopperCurrentCheckEntry> entries;
    // One shortfall per failed check, with its own measurement and unit.
    std::vector<PlaceRouteLoopUnmetRequirement> unmet;
};

// ---------------------------------------------------------------------------
// Per-part real-copper thermal comparison & unmet requirement records
// ---------------------------------------------------------------------------

struct PlaceRouteLoopPartThermalCheck {
    std::string ref;
    double power_w = 0.0;
    double predicted_rise_c = 0.0;
    double predicted_temp_c = 0.0;
    double solved_rise_c = 0.0;
    double solved_temp_c = 0.0;
    std::optional<PackageThermalResult> package;
    double residual_c = 0.0;  // Junction rise when available, else board rise, minus prediction.
    std::optional<double> temp_limit_c;
    double overshoot_c = 0.0;  // max(0, solved_temp_c - *temp_limit_c)
    bool passed = true;
    bool simulated = true;
    std::string uuid{};
};

enum class UnmetRequirementKind {
    CopperCurrent,
    DrcViolation,
    Floorplan,
    PartThermal,
    PlacementLegality,
    ThermalDcSolver,
    UnroutedConnection,
};

const char* unmet_requirement_kind_name(UnmetRequirementKind kind);

struct LoopRoundRecord {
    int round = 0;  // 1-based
    bool placement_ran = false;
    std::vector<ConnectorPlacement> connectors;
    std::optional<DecouplingReport> decoupling;  // set only if the rule is on
    std::optional<LayoutPlacementReport> layout;  // set only with datasheet layout templates
    std::optional<LayoutCopperReport> layout_copper;  // the same, on a legal placement
    bool placement_legal = true;
    int placement_violations = 0;
    double hpwl_mm = 0.0;

    int connections = 0;
    int connections_routed = 0;
    int connections_off_board = 0;
    int verifier_violations = 0;
    int vias = 0;
    double total_length_mm = 0.0;
    long long expansions = 0;

    double max_predicted_rise_c = 0.0;
    double max_solved_rise_c = 0.0;
    double max_predicted_vs_solved_residual_c = 0.0;
    double max_copper_temp_c = 0.0;
    double total_joule_w = 0.0;
    double total_part_power_w = 0.0;

    CopperCurrentCheckResult copper_checks;
    std::vector<PlaceRouteLoopPartThermalCheck> part_thermals;

    CorrectionAction correction_action = CorrectionAction::None;
    std::string correction_reason;
    int parallel_vias_added = 0;
    std::vector<std::string> widened_nets;
    std::vector<std::string> via_stitched_nets;
    std::vector<std::string> thermally_penalized_parts;
    std::vector<BypassTrial> bypass_trials;  // One for each loop with reserve_before_routing.
    std::vector<PlaceRouteLoopUnmetRequirement> unmet;
};

// ---------------------------------------------------------------------------
// Explicit assumptions, options, baselines, and result
// ---------------------------------------------------------------------------

struct PlaceRouteLoopAssumptions {
    bool temperatures_are_simulated = true;
    std::string disclaimer = kThermalDcDisclaimer;
    std::string simulation_note = kPlaceRouteLoopSimulationNote;
    std::string copper_thickness_source = "default_fallback_1oz_outer_0.5oz_inner";
    std::vector<PlaceRouteLoopLayerCopper> layers;
    double ambient_c = kDefaultAmbientTC;
    double film_coeff_w_m2k = 10.0;
    std::string airflow = "still_air_natural_convection";
    double placement_film_coeff_w_m2k = kThermalPlacementPessimisticFilmWPerM2K;
    double default_temp_rise_c = kDefaultDeltaTC;
    double via_plating_um = 25.0;
    std::string part_data_provenance = "none";
    std::vector<OperatingPower> operating_power;
    std::vector<std::string> ambiguous_rules;
    std::vector<std::string> identity_notes;
    std::string correction_policy = "widen_and_reroute_first_then_replace_thermal";
    std::string correction_policy_rationale =
        "Widen-and-reroute is tried first for real-copper ampacity, IR-drop, or trace-heating "
        "failures because it is surgical and preserves a legal placement; thermal re-placement "
        "with strengthened hotspot repulsion and real-copper feedback runs when any part's "
        "real-copper temperature exceeds its derating limit.";
};

// Item 300. Only run_place_only uses this, after inference has set the region rules.
struct NetWeightTrial {
    enum class Mode { Equal, Half, Double };
    Mode mode = Mode::Equal;
    RegionNetRole role = RegionNetRole::DigitalSignal;
};

struct PlaceRouteLoopOptions {
    PlacementMode placement_mode = PlacementMode::Missing;
    RuleAreasMode rule_areas_mode = RuleAreasMode::Soft;
    int max_rounds = 4;  // clamped to >= 1 in validation; <= 0 returns InvalidInput
    int threads = 1;

    FloorplanSpec floorplan;
    std::optional<KiCadDesignRules> design_rules;
    std::string raw_dru_text;  // Preserve disallow items and conditions when compiling each placement.
    std::vector<NetCurrentSpec> net_currents;
    std::vector<PlaceRouteLoopNetConstraint> net_constraints;
    std::vector<ThermalPartSpec> part_thermal_specs;
    const PartDataCache* part_data_cache = nullptr;

    CurrentInferOptions current_infer_options;
    RegionInferOptions region_infer_options;
    PlacerOptions placer_options;
    ThermalPlacementOptions thermal_placement_options;
    ThermalDcOptions thermal_dc_options = [] {
        ThermalDcOptions opt;
        opt.cell_size_um = 500.0;
        opt.max_cells_per_layer = 20000;
        opt.auto_coarsen = true;
        opt.compute_bottlenecks = true;
        return opt;
    }();
    ThermalDcMaterials thermal_materials;
    RouterOptions router_options;
    CurrentSizingConfig current_sizing_config;

    double default_width_um = 250.0;
    double default_clearance_um = 200.0;
    double default_via_diameter_um = 600.0;
    double default_via_drill_um = 300.0;
    double width_escalation_factor = 1.35;
    double max_trace_width_um = 10000.0;

    bool enable_region_inference = true;
    std::optional<NetWeightTrial> net_weight_trial;
    // Place each decoupling capacitor at its supply pin (item 328). This does not need
    // the net weights and the blocks of the region inference.
    bool place_decoupling = false;
    std::set<std::string> pin_classes;  // Item 336. Each class is optional.
    // Place the parts of each matched IC as its datasheet suggests (item 388). Empty: off.
    std::optional<std::vector<LayoutTemplate>> layout_templates;
    // Place reference designators of moved parts after placement (item 337).
    bool place_designators = true;
    DesignatorPlacementOptions designator_options;
    bool enable_current_inference = true;
    bool enable_auto_planes = false;
    bool replace_existing_copper = true;
    bool write_back_pcb = true;
    // When true (default), compute initial per-net width floors from design current and
    // stackup copper weight before Round 1 routing. Setting false skips Round-1 pre-sizing
    // while keeping post-route real-copper checks and surgical widen-and-reroute active.
    bool initial_current_sizing = true;
    bool capture_floorplan_svg = false;
    bool draw_floorplan_signals = true;
    bool capture_floorplan_export = false;
    // Automatically add clearance-verified parallel transition vias when via_count < required_via_count.
    bool enable_parallel_via_escalation = true;
    int max_parallel_vias_per_transition = 8;
    // Loops with reserve_before_routing get a trial on each legal placement (item 205).
    std::vector<DecouplingLoopSpec> decoupling_loops;
    bool gpu_placer = false;  // Route one round for each legal grid start.
    std::optional<ClosureOptions> closure;
    std::string closure_project;  // Use the same KiCad project for every trial.
    std::optional<DecapLimits> decap_limits;
};

struct ParallelViaEscalationResult {
    int nets_stitched = 0;
    int vias_added = 0;
    int jumper_wires_added = 0;
    std::vector<std::string> stitched_nets;
    std::vector<std::string> notes;
};

// Prepare the same offline thermal inputs as the loop, without placement or routing.
// The caller supplies an optional current estimate. This function never calls a provider.
std::vector<ThermalPartSpec> placement_part_thermal_specs(
    const KiCadPcb& pcb, const PlaceRouteLoopOptions& options,
    const CurrentInferReport* infer_report, std::string& provenance_summary);

struct PlaceRouteLoopBaselineMetrics {
    std::string label;
    bool available = false;
    bool legal_placement = true;
    int verifier_violations = 0;
    int connections = 0;
    int connections_routed = 0;
    int connections_off_board = 0;
    int vias = 0;
    double total_length_mm = 0.0;
    double hpwl_mm = 0.0;
    double max_part_temp_c = 0.0;
    double max_part_rise_c = 0.0;
    int copper_current_failures = 0;
    int part_thermal_failures = 0;
    long long expansions = 0;
};

struct PlaceRouteLoopComparison {
    PlaceRouteLoopBaselineMetrics loop_result;
    std::optional<PlaceRouteLoopBaselineMetrics> designer_baseline;
    std::optional<PlaceRouteLoopBaselineMetrics> non_thermal_baseline;
};

// Editable schema_version = 1 floorplan export (plan item 347).
// Never writes a position or a box from a movable part (plan item 46).
// If an active rule cannot be held without loss, `ok` is false, `json` is empty,
// and `unrepresentable_rules` + `error` name each such rule.
struct FloorplanExportResult {
    bool ok = false;
    FloorplanSpec floorplan;
    std::string json;
    std::string error;
    std::vector<std::string> unrepresentable_rules;
    RegionInferReport regions;
};

struct PlaceRouteLoopResult {
    int schema_version = kPlaceRouteLoopSchemaVersion;
    LoopVerdict verdict = LoopVerdict::Uncorrectable;
    int recommended_exit_code = 1;  // 0 = Converged, 1 = Uncorrectable, 2 = InvalidInput
    std::string error;

    int rounds_run = 0;
    int max_rounds = 4;
    int region_count = 0;
    int region_other_parts = 0;

    PlaceRouteLoopAssumptions assumptions;
    std::vector<LoopRoundRecord> rounds;
    std::vector<PlaceRouteLoopUnmetRequirement> unmet_requirements;
    std::optional<PlacerSpacingReport> placement_spacing;  // of the last placement
    std::optional<DesignatorPlacementReport> designators;  // of the last placement (item 337)
    FloorplanRuleReport floorplan_rules;  // The rules of the user on the last placement.

    PlacementBoard final_placement;
    Board final_router_board;
    RouteResult final_route_result;
    std::vector<PlannedPlaneZone> layout_zones;  // pours of the datasheet layouts (item 388)
    ThermalDcReport final_thermal_dc;
    std::string final_pcb_text;
    std::vector<std::string> notes;  // "code: message" for each via protection type that final_pcb_text loses.

    std::optional<PlaceRouteLoopComparison> comparison;
    std::optional<GpuPlacerResult> gpu_placement;
    std::optional<KiCadRuleReport> kicad_rules;  // set by the caller when the board has custom rules
    std::optional<PlacementRuleAreaReport> rule_areas;  // set when the board has active placement rule areas
    std::string floorplan_svg;  // Input poses. Excluded from the loop report.
    std::optional<FloorplanSignals> input_signals;
    std::optional<FloorplanExportResult> floorplan_export;  // Set when capture_floorplan_export is true.
};

// ---------------------------------------------------------------------------
// Board / Copper / Thermal bridge functions
// ---------------------------------------------------------------------------

// Convert a KiCad PlacementBoard + KiCadPcb (Y-down) into a PlacerBoard (Y-up),
// optionally incorporating design-rule clearances and Item 47 region net weights.
PlacerBoard build_placer_board_from_placement(
    const PlacementBoard& placement,
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules = nullptr,
    const RegionInferReport* regions = nullptr);

// Convert placed PlacerBoard poses (Y-up) back into KiCad PlacementMove edits (Y-down).
std::vector<PlacementMove> extract_placement_moves(
    const PlacementBoard& initial_placement,
    const PlacerBoard& placed_board);

// Build a routable DSN-frame (Y-up) Board from a placed KiCadPcb + PlacementBoard + rules.
Board build_router_board_from_kicad_pcb(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const KiCadDesignRules* rules = nullptr,
    double default_width_um = 250.0,
    double default_clearance_um = 200.0,
    double default_via_diameter_um = 600.0,
    double default_via_drill_um = 300.0);

FloorplanExportResult export_floorplan(const KiCadPcb& pcb, const PlaceRouteLoopOptions& options);

// Read the input poses and the same assignments used for placement. Never route or solve.
struct FloorplanPreview {
    RegionInferReport regions;
    std::string svg;
};

FloorplanPreview preview_floorplan(const KiCadPcb& pcb, const PlaceRouteLoopOptions& options);
std::string format_floorplan_svg(const PlacementBoard& placement, const InferBoard& board,
                                 const RegionInferReport& regions, const FloorplanSpec& floorplan,
                                 bool draw_signals = true);

// Use the native corner radii for clearance checks on imported copper.
// The router keeps its conservative pad envelopes.
Board build_verifier_board_from_kicad_pcb(
    const KiCadPcb& pcb, const PlacementBoard& placement, const KiCadDesignRules* rules);

// Select one device load per reference for placement and the routed solve.
std::vector<ThermalPartSpec> merge_part_thermal_specs(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const PartDataCache* cache,
    const CurrentInferReport* infer_report,
    const std::vector<ThermalPartSpec>& explicit_specs,
    double ambient_c,
    PlaceRouteLoopAssumptions& assumptions);

// Evaluate active KiCad placement rule areas on a placement board (plan item 348).
PlacementRuleAreaReport evaluate_placement_rule_areas(
    const PlacementBoard& placement,
    const FloorplanSpec* user_floorplan = nullptr,
    RuleAreasMode mode = RuleAreasMode::Soft);

std::string placement_rule_area_messages(const PlacementRuleAreaReport& report);

// Standalone placement pass (no routing or thermal-DC solve) using the same setup as the loop.
struct PlaceOnlyResult {
    PlacerResult placer;
    PlacementLegalityReport kicad_legality;
    std::string placed_pcb_text;
    std::string floorplan_svg;
    std::optional<FloorplanExportResult> floorplan_export;
    std::string error;
    int region_count = 0;
    int region_other_parts = 0;
    bool ok = false;
    bool invalid_input = false;
};

PlaceOnlyResult run_place_only(const KiCadPcb& pcb, const PlaceRouteLoopOptions& options);

// Build a real-copper ThermalDcBoard from routed (Board, RouteResult), KiCadStackup,
// placement courtyards, part heat sources, and design currents.
ThermalDcBoard build_thermal_dc_board_from_routed(
    const Board& board,
    const RouteResult& route_result,
    const KiCadStackup& stackup,
    const PlacementBoard& placement,
    const std::vector<ThermalPartSpec>& part_specs,
    const std::vector<NetCurrentSpec>& net_currents,
    const ThermalDcMaterials& materials = {},
    const CurrentInferReport* infer_report = nullptr);

// Losslessly apply both winning footprint poses (apply_placement_moves_to_pcb_text) and
// winning routed segments, vias, zones, and solid-connect pad overrides (KiCadEditSet)
// to produce a valid KiCad .kicad_pcb text.
std::string write_placed_routed_kicad_pcb(
    const KiCadPcb& initial_pcb,
    const std::vector<PlacementMove>& moves,
    const Board& routed_board,
    const RouteResult& route_result,
    bool replace_existing_copper = true,
    std::vector<std::string>* errors = nullptr,
    const std::vector<PlannedPlaneZone>& extra_zones = {});  // The zones of the input stay.

// ---------------------------------------------------------------------------
// Copper weight & real-copper current verification
// ---------------------------------------------------------------------------

std::vector<PlaceRouteLoopLayerCopper> resolve_loop_copper_weights(
    const KiCadStackup& stackup,
    const std::vector<std::string>& layer_names);

// Escalate single-via ampacity bottlenecks by adding clearance-verified parallel transition
// vias and connecting jumper traces on all layers touched by each anchor via.
ParallelViaEscalationResult escalate_parallel_transition_vias(
    const Board& board,
    const RouterOptions& route_opt,
    const std::map<std::string, int>& net_required_vias,
    RouteResult& route_result,
    int max_vias_per_transition = 8);

CopperCurrentCheckResult check_routed_copper_currents(
    const Board& board,
    const RouteResult& route_result,
    const KiCadStackup& stackup,
    const ThermalDcBoard& thermal_board,
    const ThermalDcReport& thermal_report,
    const std::vector<NetCurrentSpec>& net_currents,
    const std::vector<PlaceRouteLoopNetConstraint>& net_constraints = {},
    const CurrentSizingConfig& sizing_cfg = {},
    const ThermalDcOptions& dc_opt = {});

// ---------------------------------------------------------------------------
// Closed-loop place -> route -> solve -> verify entry points
// ---------------------------------------------------------------------------

PlaceRouteLoopResult run_place_route_verify_loop(
    const KiCadPcb& pcb,
    const PlaceRouteLoopOptions& options = {});

PlaceRouteLoopResult run_place_route_verify_loop_from_text(
    std::string_view pcb_text,
    const PlaceRouteLoopOptions& options = {});

// Baseline comparison helpers (vs designer placement / vs non-thermal item 46 placer).
PlaceRouteLoopBaselineMetrics evaluate_place_route_baseline(
    const KiCadPcb& pcb,
    const PlaceRouteLoopOptions& options,
    std::string_view label,
    bool run_non_thermal_placer);

PlaceRouteLoopComparison compare_place_route_loop_baselines(
    const KiCadPcb& pcb,
    const PlaceRouteLoopOptions& options,
    const PlaceRouteLoopResult& loop_result);

// Deterministic, locale-independent JSON report (schema_version = 1, explicit units,
// mandatory temperatures_are_simulated disclosure and assumptions).
std::string format_place_route_loop_json(const PlaceRouteLoopResult& result);

}  // namespace kr
