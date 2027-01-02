// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic analytical global placer, hard-constraint legalizer, local swap/rotation
// refiner, and declarative functional-block floorplan schema (plan item 46, PR 1 of 2).
//
// Conventions:
//  * All coordinates and lengths are in micrometres (double), Y axis up (matching kr::geometry).
//  * Strictly deterministic across runs, thread counts, compilers, and input part/net orderings:
//    canonical sorting by refdes/net name, fixed-index accumulation (-ffp-contract=off safe),
//    explicit SplitMix64 PRNG (never std::uniform_real_distribution), locale-independent JSON.
//  * Reference-free discipline (plan item 46): withhold_movable_coordinates() strips movable parts'
//    input (x, y, angle) and assigns deterministic refdes-sorted off-board staging coordinates;
//    run_global_placement() never reads movable parts' original positions when seeding.
//  * Every exported type uses the Placer* or Floorplan* prefix to avoid ODR collisions.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/channel_arrays.hpp"
#include "kr/floorplan_signals.hpp"
#include "kr/designator_placement.hpp"
#include "kr/connector_edges.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/layout_template.hpp"
#include "kr/placement_intent.hpp"
#include "kr/placement_rules.hpp"
#include "kr/part_heights.hpp"

namespace kr {

inline constexpr int kPlacerFloorplanSchemaVersion = 1;
inline constexpr int kPlacerReportSchemaVersion = 1;

enum class PlacerSide {
    Front,
    Back,
};
const char* placer_side_name(PlacerSide side);

enum class PlacerSidePreference {
    Any,
    Front,
    Back,
};
const char* placer_side_preference_name(PlacerSidePreference pref);

enum class PlacerMode {
    Off,
    Missing,
    All,
};
const char* placer_mode_name(PlacerMode mode);

enum class RuleAreasMode {
    Off,
    Soft,
    Hard,
};
const char* rule_areas_mode_name(RuleAreasMode mode);
std::optional<RuleAreasMode> parse_rule_areas_mode(std::string_view text);

enum class PlacerKeepoutKind {
    FootprintForbid,
    Cutout,
    Antenna,
    PanelBody,
    PanelCopper,
};
const char* placer_keepout_kind_name(PlacerKeepoutKind kind);

enum class PlacerViolationKind {
    OutOfBounds,
    CutoutCollision,
    KeepoutCollision,
    HardFenceViolation,
    CourtyardOverlap,
    CourtyardGap,  // no overlap, but less than the necessary gap
    LockedPartMoved,
    ClearanceViolation,
};
const char* placer_violation_kind_name(PlacerViolationKind kind);

struct PlacerPin {
    std::string name;
    std::string net_name;      // empty if unconnected
    Vec2 local_pos_um{0.0, 0.0};
    double pad_radius_um = 150.0;
    bool through_hole = false;
    // Layer indices refer to the original side. A negative layer uses the part face.
    int layer = -1;
    int top_layer = -1;
    int bot_layer = -1;
    double drill_um = 0.0;
    bool exposed = false;
    PlacerSide pad_side = PlacerSide::Front;
    std::optional<Shape> local_shape_um{};
};

struct PlacerPart {
    std::string ref;
    std::string sheet_name;
    std::vector<std::string> group_names;
    std::vector<std::string> component_classes;

    // Local courtyard bounding box around the part origin (before mirror/rotate).
    Box local_courtyard_um{-500.0, -500.0, 500.0, 500.0};
    // Optional footprint-owned local keepouts (e.g. antenna keepout) on the part's side.
    std::vector<Box> local_keepouts_um;

    // Pose in board coordinates.
    Vec2 pos_um{0.0, 0.0};
    double angle_deg = 0.0;
    PlacerSide side = PlacerSide::Front;

    // Movement and orientation constraints.
    bool locked = false;
    bool allow_side_flip = true;
    // Connector body may overhang outer board outline while all pads remain inside.
    bool allow_body_overhang = false;
    // Empty = all quarter turns {0, 90, 180, 270}. Non-empty restricts to those quarter turns.
    std::vector<int> allowed_rotations_deg;

    std::vector<PlacerPin> pins;
    std::string footprint;
    std::string value;
    Box local_body_um;  // Use the courtyard if there is no fabrication outline.
    Box local_copper_um;  // Use the pin disks if there are no pad dimensions.
    bool copper_bounds_complete = true;
    int rule_class = 0;  // class in PlacerBoard::rules
    std::string uuid{};    // Footprint UUID from KiCad (empty if absent).
    std::optional<std::size_t> source_order{};  // 0-based file order when read from a board file.
};

struct PlacerNet {
    std::string name;
    double weight = 1.0;            // Per-net wirelength weight (item 47 hook; >= 0).
    double min_clearance_um = 0.0;  // Optional inter-net pad clearance floor (>= 0).
};

struct PlacerKeepout {
    std::string name;
    PlacerKeepoutKind kind = PlacerKeepoutKind::FootprintForbid;
    PlacerSidePreference side = PlacerSidePreference::Any;
    std::vector<Vec2> polygon_um;  // If >= 3 points, polygon is used; otherwise box_um is used.
    std::vector<std::vector<Vec2>> cutouts_um;  // A part that is in one of these does not collide.
    Box box_um{0.0, 0.0, 0.0, 0.0};

    // An ordinary keepout uses the courtyard and pin checks at the call site.
    std::optional<bool> panel_overlap(const PlacerPart& part) const;

    static PlacerKeepout from_box(std::string keepout_name, const Box& box,
                                  PlacerKeepoutKind keepout_kind = PlacerKeepoutKind::FootprintForbid,
                                  PlacerSidePreference keepout_side = PlacerSidePreference::Any);
};

struct PlacerBoard {
    std::string name;
    std::vector<Vec2> outline_um;                  // Outer board polygon (>= 3 vertices).
    std::vector<OutlineArcEdge> outline_arcs_um;   // Exact curved edges of the outer outline (item 305).
    std::vector<std::vector<Vec2>> cutouts_um;     // Interior board cut-outs (each >= 3 vertices).
    std::vector<PlacerKeepout> keepouts;
    std::vector<PlacerPart> parts;
    std::vector<PlacerNet> nets;
    bool place_connectors = true;  // Layout reuse has its own pose policy.
    std::shared_ptr<const PlacementRuleTable> rules;  // KiCad gap rules. Null if there are none.
    bool from_kicad_pcb = false;  // True when extracted from a .kicad_pcb file.

    Box outline_bbox() const;
    bool has_valid_outline() const;
};

// Resolved per-part identity for deterministic lookup when references repeat or are empty.
struct PlacerPartIdentity {
    std::string key;              // Unique internal key: UUID if unique, else deterministic fallback.
    std::string display;          // Human label: ref if unique & non-empty, else ref + " [" + key + "]".
    bool used_fallback = false;   // True when derived from reference and file order.
    bool shared_or_empty_ref = false;
    std::string fallback_reason;  // "missing_uuid" or "duplicate_uuid" when used_fallback is true.
};

struct PlacerIdentityTable {
    std::vector<PlacerPartIdentity> parts;  // Aligned 1:1 with PlacerBoard::parts.
    std::map<std::string, std::size_t> key_to_idx;
    std::map<std::string, std::vector<std::size_t>> ref_to_indices;
    std::map<std::string, std::vector<std::size_t>> uuid_to_indices;
    std::vector<std::string> identity_notes;  // Explicit report notes for missing/duplicate UUIDs.
};

enum class PartMatchKind {
    Unique,
    NotFound,
    Ambiguous,
};

struct PartMatch {
    PartMatchKind kind = PartMatchKind::NotFound;
    std::size_t index = 0;
    std::vector<std::size_t> matches;
    std::vector<std::string> match_uuids;  // Conflicting UUIDs (or fallback keys), sorted.
};

PlacerIdentityTable resolve_placer_identities(const PlacerBoard& board);
PartMatch resolve_part_selector(const PlacerIdentityTable& table, std::string_view selector);
bool placer_part_has_connected_pad(const PlacerPart& part);
bool is_part_explicitly_requested_by_floorplan(const PlacerBoard& board,
                                               const PlacerIdentityTable& ids,
                                               std::size_t part_idx,
                                               const struct FloorplanSpec& floorplan);
bool is_static_unconnected_part(const PlacerBoard& board,
                                const PlacerIdentityTable& ids,
                                std::size_t part_idx,
                                const struct FloorplanSpec* floorplan = nullptr);
std::vector<std::uint8_t> classify_movable_mask(const PlacerBoard& board, PlacerMode mode,
                                                const struct FloorplanSpec* floorplan = nullptr);
std::string format_uuid_list(const std::vector<std::string>& uuids);

struct PlacerSwapPair {
    std::string ref_a;
    std::string ref_b;
};

// Item 1105: opt-in unobstructed high-current copper corridor reservation rule for placement.
struct PlacerCorridorSpec {
    std::string id;
    std::string net;
    std::vector<std::string> parts;     // optional part ref filter (empty = all parts with pads on net)
    std::string side = "front";         // "front", "back", or "both"
    double target_width_um = 2000.0;    // desired unobstructed corridor width (um)
    double min_width_um = 600.0;        // minimum acceptable corridor width (um)
    double clearance_um = 250.0;        // clearance around foreign part courtyards/pads (um)
    double transition_zone_um = 2000.0; // required open F.Cu/B.Cu overlap width for dual-side ("both")
    double weight = 25.0;               // objective penalty weight per um of blockage/deficit

    bool operator==(const PlacerCorridorSpec&) const = default;
};

struct PlacerCorridorScore {
    std::string id;
    std::string net;
    std::string side;
    double target_width_um = 0.0;
    double min_width_um = 0.0;
    double estimated_capacity_um = 0.0;
    double blockage_overlap_um = 0.0;
    bool dual_side = false;
    bool transition_zone_clear = true;
    double penalty_um = 0.0;
    bool satisfied = true;
};

// Deterministically evaluate unobstructed single-side and dual-side corridor capacity for `board`.
std::vector<PlacerCorridorScore> evaluate_placement_corridors(
    const PlacerBoard& board,
    const std::vector<PlacerCorridorSpec>& corridors);

struct PlacerOptions {
    PlacerMode mode = PlacerMode::All;
    bool allow_side_flip = false;
    bool quarter_turns_only = true;
    int max_global_iters = 120;
    int max_swap_passes = 8;
    std::uint64_t seed = 1;
    int num_seeds = 1;

    // Gap between two courtyards. A board rule can increase it (see placer_pair_gap_um).
    double courtyard_margin_um = 250.0;
    double placement_grid_um = 250.0;
    std::string courtyard_margin_source = "default";
    std::string placement_grid_source = "default";
    double outline_margin_um = 0.0;

    double density_weight = 1.0;
    double outline_weight = 4.0;
    double lse_gamma_um = 2000.0;

    // Omit this option to keep the wirelength refiner. An explicit list selects
    // position swaps only. An empty list measures crossings without moving parts.
    std::optional<std::vector<PlacerSwapPair>> bus_swap_pairs;

    bool require_courtyard_in_outline = true;
    bool try_blocker_relocation = true;
    int max_blocker_relocations = 16;
    double copper_to_edge_um = 500.0;
    // Extra opening width beyond connector body required for plug access in a recess (item 305).
    double connector_plug_clearance_um = kDefaultConnectorPlugClearanceUm;

    // Opt-in per-side board utilization gate (62% warn, 95% refuse; Plan item 115).
    bool enable_utilization_gate = false;
    double utilization_warn_ratio = 0.62;
    double utilization_refuse_ratio = 0.95;

    // Item 126: opposite-side PTH pad overlap check (+0.4 mm margin) with intended-overlap allow-list.
    bool check_opposite_side_pth_overlap = false;
    double opposite_side_pth_margin_um = 400.0;
    std::vector<std::pair<std::string, std::string>> allowed_opposite_side_overlaps;

    // Optional override for every FloorplanChannelArray::mode (plan item 195).
    std::optional<ChannelArrayMode> channel_array_mode_override;
    std::shared_ptr<const PartHeights> height_limits{};

    // Item 350. Cost in um per bus crossing and per degree of pin-group error.
    // These apply only to the ordinary refiner. An explicit swap list takes priority.
    double crossing_weight = 0.0;
    double pin_side_weight = 0.0;

    // Skip covered sites and stage trial moves in private storage.
    bool fast_legalize = false;

    // Item 1105: opt-in unobstructed high-current corridor reservation scoring (empty = off).
    std::vector<PlacerCorridorSpec> wide_corridors;

    // Keep the request active until the solver stops. Discard the trial board on cancel.
    std::function<bool()> cancel_requested{};
    bool cancelled() const { return cancel_requested && cancel_requested(); }
};

inline PlacerOptions interactive_fast_options() {
    PlacerOptions options;
    options.fast_legalize = true;
    options.max_global_iters = 12;
    options.max_swap_passes = 0;
    options.placement_grid_um = 1500;
    return options;
}

// --- Declarative functional-block floorplan schema (schema_version = 1) ---

struct FloorplanBox {
    double x0_um = 0.0;
    double y0_um = 0.0;
    double x1_um = 0.0;
    double y1_um = 0.0;

    double width_um() const { return x1_um - x0_um; }
    double height_um() const { return y1_um - y0_um; }
    double area_um2() const { return width_um() * height_um(); }
    Box to_box() const { return {x0_um, y0_um, x1_um, y1_um}; }
};

struct FloorplanBlock {
    std::string name;
    std::string domain;  // e.g. "power", "digital", "analog", "rf", "clock", or custom
    std::vector<std::string> refs;
    std::vector<std::string> ref_globs;
    std::vector<std::string> sheet_names;
    std::vector<std::string> group_names;
    std::vector<std::string> component_classes;

    std::optional<FloorplanBox> target_box_um;
    std::optional<FloorplanBox> hard_fence_um;
    bool hard_fence_exclusive = true;
    std::vector<Vec2> target_polygon_um;                 // optional non-rectangular soft region (Y-up)
    std::vector<std::vector<Vec2>> target_cutouts_um;    // optional holes in target_polygon_um
    std::vector<Vec2> hard_fence_polygon_um;             // optional non-rectangular hard fence (Y-up)
    std::vector<std::vector<Vec2>> hard_fence_cutouts_um;// optional holes in hard_fence_polygon_um
    bool hard_side = false;                              // require preferred_side when not Any
    bool from_rule_area = false;                         // generated from a KiCad placement rule area

    double cohesion_weight = 1.0;
    double region_weight = 1.0;
    PlacerSidePreference preferred_side = PlacerSidePreference::Any;
    std::string source;  // Optional provenance: "user", "kicad_group", "sheet", or "inferred". Ignored by the placer.
};

struct FloorplanKeepAway {
    std::string block_a;
    std::string block_b;
    double min_distance_um = 0.0;
    double weight = 2.0;
    bool hard = false;
    std::string source;  // Optional provenance: "user", "kicad_group", "sheet", or "inferred". Ignored by the placer.
};

struct FloorplanAdjacency {
    std::string block_a;
    std::string block_b;
    double weight = 1.0;
    double max_distance_um = 0.0;
    std::string source;  // Optional provenance: "user", "kicad_group", "sheet", or "inferred". Ignored by the placer.
};

struct FloorplanConnector {
    std::string ref;
    std::string edge;  // right, top, left, bottom, or none to disable automatic placement
    std::optional<int> angle_deg;
    std::string source;  // Optional provenance: "user", "kicad_group", "sheet", or "inferred". Ignored by the placer.
};

struct FloorplanPartRule {
    std::string ref;
    std::optional<Vec2> fixed_point_um;
    std::string board_edge;  // "", "north", "south", "east", "west", or "any"
    double edge_margin_mm = 2.0;
    std::string attach_to_part;
    std::string attach_to_pin;
    double max_distance_mm = 0.0;  // > 0 enforces distance to anchor part/pin
    int source_page = 0;           // Optional datasheet page citation
    std::string source;            // Optional provenance: "user", "kicad_group", "sheet", or "inferred". Ignored by the placer.
};

// The supply pin of one decoupling capacitor (item 328). assign_decoupling_capacitors() makes
// it. The JSON floorplan gives a pin with a part rule instead.
struct DecouplingRule {
    std::string cap_ref;
    std::string ic_ref;
    std::string pin;
    std::string supply_net;
    std::string ground_net;
    std::string source;      // "inferred", "part_rule" or "bypass_loop"
    bool bulk = false;
    int rank = 0;            // 0 for the first capacitor of the pin in its group
    double weight = 0.0;     // cost for each micrometer; 0 for a fixed capacitor
    double limit_um = 0.0;
    double escape_um = 0.0;  // the space that the IC needs beside its pads
    std::string pin_class{};  // Empty for a decoupling capacitor.
    std::string part_pin{};
    std::string limit_source{};
};

struct DecouplingPin {
    std::string ic_ref;
    std::string pin;
    std::string net;
};

struct DecouplingSkip {
    std::string cap_ref;
    std::string reason;
};

struct DecouplingPlan {
    bool enabled = false;
    std::vector<DecouplingRule> rules;  // in the order of the assignment
    std::vector<DecouplingSkip> skipped;
    std::vector<DecouplingPin> pins_without_capacitor;
};

// An empty target removes the inferred rules for this part.
struct FloorplanPinRule {
    std::string ref, target, pin;
    double limit_mm = 0.0;
};

struct FloorplanSpec {
    int schema_version = kPlacerFloorplanSchemaVersion;
    std::vector<FloorplanBlock> blocks;
    std::vector<FloorplanKeepAway> keep_away;
    std::vector<FloorplanAdjacency> adjacency;
    std::vector<FloorplanConnector> connectors;
    std::vector<FloorplanPartRule> part_rules;
    std::vector<FloorplanChannelArray> channel_arrays;
    std::vector<FloorplanPinRule> pin_rules;
    DecouplingPlan decoupling;  // not a part of the JSON schema
    LayoutPlan layout;          // from datasheet templates (item 388); not a part of the JSON schema
    PlacementIntent intent{};  // Checked on the placed board. The placer does not use it.

    // The decoupling plan and the layout plan have no user data to validate, so empty() does not read them.
    bool empty() const {
        return blocks.empty() && keep_away.empty() && adjacency.empty() &&
               connectors.empty() && part_rules.empty() && channel_arrays.empty() && pin_rules.empty() && intent.empty();
    }
};

// True if one of the references, globs, sheets, groups, or component classes selects the part.
bool floorplan_block_selects(const FloorplanBlock& block, const std::string& ref,
                             const std::string& sheet_name,
                             const std::vector<std::string>& group_names);
bool floorplan_block_selects(const FloorplanBlock& block, const std::string& ref,
                             const std::string& sheet_name,
                             const std::vector<std::string>& group_names,
                             const std::vector<std::string>& component_classes);

// The state of one rule of a floorplan file on a placed board (plan item 346).
// This is not a legality result: a legal placement can break a rule.
enum class FloorplanRuleState {
    Met,
    NotMet,
    NotChecked,
};

const char* floorplan_rule_state_name(FloorplanRuleState state);

struct FloorplanRuleResult {
    std::string rule;     // path in the file, for example "part_rules[0].max_distance_mm"
    std::string check;
    std::string subject;
    bool hard = false;    // A hard rule that is not met makes the run fail.
    FloorplanRuleState state = FloorplanRuleState::NotChecked;
    std::optional<double> measured;
    std::optional<double> limit;
    std::string comparison = "<=";
    std::string unit = "mm";
    std::vector<std::string> parts;  // the parts that break the rule, sorted
    std::string reason;              // set unless the rule is met
};

struct FloorplanRuleReport {
    std::vector<FloorplanRuleResult> rules;

    int count(FloorplanRuleState state) const;
    int count_hard(FloorplanRuleState state) const;
    // Each hard rule is met. A hard rule without a result is not a pass.
    bool ok() const { return !hard_rule_broken() && count_hard(FloorplanRuleState::NotChecked) == 0; }
    // A hard rule is not met. Only this makes a placement run fail: a rule without a result does not.
    bool hard_rule_broken() const { return count_hard(FloorplanRuleState::NotMet) > 0; }
    std::string to_json() const;
};

struct FloorplanDiagnostic {
    std::string code;
    std::string block_name;
    std::string detail;
    bool fatal = true;
};

struct FloorplanFeasibilityResult {
    bool ok = true;
    std::vector<FloorplanDiagnostic> diagnostics;
    // Resolved canonical sorted refdes lists aligned 1:1 with spec.blocks.
    std::vector<std::vector<std::string>> resolved_block_members;
};

// True if `source` is one of "user", "kicad_group", "sheet", or "inferred" (plan item 347).
bool is_valid_floorplan_source(std::string_view source);

// Strict RFC 8259 JSON parser (unknown-key, duplicate-key, type, and range rejection).
bool parse_floorplan_json(std::string_view json_text, FloorplanSpec& out,
                          std::string* error = nullptr);

// Deterministic, locale-independent RFC 8259 JSON serializer for schema_version = 1 floorplans (plan item 347).
std::string format_floorplan_json(const FloorplanSpec& spec);

// Structural and range validation of a FloorplanSpec independent of a board.
bool validate_floorplan(const FloorplanSpec& spec, std::string* error = nullptr);

// Pre-placement feasibility check against board parts, locked obstacles, and outline.
FloorplanFeasibilityResult check_floorplan_feasibility(const PlacerBoard& board,
                                                       const FloorplanSpec& spec,
                                                       const PlacerOptions& options = {});

// --- Board validation, geometry helpers, and reference-free withholding ---

bool validate_placer_board(const PlacerBoard& board, const PlacerOptions& options,
                           std::string* error = nullptr);

Vec2 placer_part_pin_world(const PlacerPart& part, const PlacerPin& pin);
Box placer_part_courtyard_world(const PlacerPart& part);
Shape placer_part_body_world(const PlacerPart& part);
double placer_courtyard_gap_um(const PlacerPart& a, const PlacerPart& b);
std::vector<Box> placer_part_keepouts_world(const PlacerPart& part);

// Item 36 / decision 35 on-board check: every pad circle wholly inside outline and clear
// of every cut-out (or courtyard if the part has no pads).
bool is_part_on_board(const PlacerBoard& board, const PlacerPart& part);

// Canonical refdes list of parts movable under `mode` (locked parts are never included).
std::vector<std::string> classify_movable_parts(const PlacerBoard& board, PlacerMode mode);

// Reference-free coordinate withholding (plan item 46): discards original (x, y, angle) of
// every movable part under `mode` and assigns deterministic refdes-sorted off-board staging
// coordinates while keeping locked/fixed parts and all local geometry/permissions intact.
void withhold_movable_coordinates(PlacerBoard& board, PlacerMode mode = PlacerMode::All);

double compute_weighted_hpwl(const PlacerBoard& board);

// The cost of the decoupling rules in the unit of the weighted wirelength (item 328).
double compute_decoupling_cost(const PlacerBoard& board, const FloorplanSpec& floorplan);

// --- Legality verification ---

struct PlacerViolation {
    PlacerViolationKind kind = PlacerViolationKind::OutOfBounds;
    std::string part_a;
    std::string part_b;
    std::string detail;
};

struct PlacerLegalityReport {
    bool ok = true;
    int out_of_bounds_count = 0;
    int cutout_collision_count = 0;
    int keepout_collision_count = 0;
    int hard_fence_violation_count = 0;
    int courtyard_overlap_count = 0;
    int courtyard_gap_count = 0;
    int locked_part_moved_count = 0;
    int clearance_violation_count = 0;
    double courtyard_overlap_area_um2 = 0.0;  // Sum over the pairs. Margins do not count.
    std::vector<PlacerViolation> violations;
};

// Gap that the search and the final check need between the courtyards of two parts: the larger of
// the option and the board rule. Two locked parts need no gap here. check_placement_legality()
// compares them with the board rule. A negative value permits an overlap: for two locked parts, KiCad
// gives no error for it.
double placer_pair_gap_um(const PlacerBoard& board, const PlacerPart& a, const PlacerPart& b,
                          const PlacerOptions& options);
// Distance that a board rule needs between a courtyard and the board edge or a cutout. 0 = no rule.
double placer_edge_rule_um(const PlacerBoard& board, const PlacerPart& part);

PlacerLegalityReport verify_placement_legality(const PlacerBoard& board,
                                               const FloorplanSpec& floorplan = {},
                                               const PlacerOptions& options = {},
                                               const PlacerBoard* reference_board = nullptr);

// --- Multi-seed routing-score hook (item 46 / item 61) ---

struct PlacerRouteScore {
    bool legal = false;
    int new_drc_violations = 0;
    int routed_connections = 0;
    int total_connections = 0;
    int vias = 0;
    double wirelength_um = 0.0;
    double smooth_objective = 0.0;
};

bool placer_route_score_better(const PlacerRouteScore& a, const PlacerRouteScore& b);

using PlacerRouteScorer =
    std::function<PlacerRouteScore(const PlacerBoard& candidate, std::uint64_t seed)>;

// --- Diagnostics & report ---

struct PlacerBlockReport {
    std::string name;
    std::string domain;
    int member_count = 0;
    double avg_radius_um = 0.0;
    double max_radius_um = 0.0;
    double inside_target_ratio = 1.0;
    bool hard_fence_satisfied = true;
};

struct PlacerKeepAwayReport {
    std::string block_a;
    std::string block_b;
    double min_distance_um = 0.0;
    double actual_min_distance_um = 0.0;
    bool satisfied = true;
};

struct PlacerBusCrossings {
    std::string name;
    std::vector<std::string> nets;
    int before = 0;
    int after = 0;
};

struct PlacerBusSwap {
    std::string ref_a;
    std::string ref_b;
    Vec2 from_a_um;
    Vec2 from_b_um;
    std::int64_t crossings_before = 0;
    std::int64_t crossings_after = 0;
};

struct PlacerCandidateSummary {
    std::uint64_t seed = 0;
    bool legal = false;
    double weighted_hpwl_um = 0.0;
    double smooth_objective = 0.0;
    PlacerRouteScore route_score;
};

struct PlacerUnplacedPart {
    std::string ref;
    std::string reason;
};

struct ConnectorPlacement {
    std::string ref;
    std::string edge;
    std::string reason;
    std::string rotation_reason;
    double angle_deg = 0.0;
    double gap_um = 0.0;
};

std::string connector_placements_json(const std::vector<ConnectorPlacement>& decisions);

struct RegionGapSetting {
    std::string name;
    double mm;
    std::string source;
};

struct RegionGapResult {
    std::string region_a, region_b;
    std::string setting;  // empty for a floorplan pair without an inferred rule
    std::string source;
    double minimum_mm;
    std::optional<double> actual_mm;
    bool applied;
};

// The gap and the grid that the placer used (plan item 332).
struct PlacerSpacingReport {
    double gap_um = 0.0;
    std::string gap_source;
    double grid_um = 0.0;
    std::string grid_source;
    std::vector<KiCadPlacementRule> board_rules;
    std::vector<std::string> board_rule_findings;  // from the check of the placed board
    std::vector<RegionGapSetting> region_settings;
    std::vector<RegionGapResult> region_pairs;

    std::string to_json() const;
};

// The distances are between pad centers.
struct DecouplingPlacement {
    DecouplingRule rule;
    double distance_um = 0.0;                  // supply pad to the pin
    std::optional<double> ground_distance_um;  // ground pad to the nearest ground pad of the IC
    bool met = true;
    std::string reason;  // why the capacitor is outside its limit
};

struct DecouplingReport {
    bool released = false;  // The placer used the result without the rule.
    std::vector<DecouplingPlacement> critical_parts;
    std::vector<DecouplingPlacement> capacitors;  // sorted by reference
    std::vector<DecouplingSkip> skipped;
    std::vector<DecouplingPin> pins_without_capacitor;

    std::string to_json() const;
};

// Measure each rule of `floorplan.decoupling`. `reference_board` gives the fixed parts.
DecouplingReport evaluate_decoupling(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                     const PlacerOptions& options,
                                     const std::vector<std::string>& unplaced_parts,
                                     const PlacerBoard* reference_board = nullptr);

// Measure each target of `floorplan.layout`, and name what prevents a position of the source.
LayoutPlacementReport evaluate_layout(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                      const PlacerOptions& options,
                                      const std::vector<std::string>& unplaced_parts,
                                      const PlacerBoard* reference_board = nullptr);

struct PlacementRuleAreaEntry {
    std::string name;
    std::string uuid;
    std::string source_type;  // "sheet", "component_class", or "group"
    std::string source;
    std::string side;         // "front", "back", or "both"
    std::string mode;         // "off", "soft", or "hard"
    std::string block_name;
    bool overridden_by_floorplan = false;
    std::vector<std::string> overridden_parts;
    double area_mm2 = 0.0;
    double required_area_mm2 = 0.0;
    std::vector<std::string> matched_parts;
    std::vector<std::string> outside_parts;
};

struct PlacementRuleAreaNote {
    std::string type;  // "duplicate_source", "no_matching_parts", or "area_too_small"
    std::string area;
    std::string source_type;
    std::string source;
    std::string detail;
};

struct PlacementRuleAreaReport {
    RuleAreasMode mode = RuleAreasMode::Soft;
    std::vector<PlacementRuleAreaEntry> areas;
    std::vector<PlacementRuleAreaNote> notes;

    bool empty() const { return areas.empty() && notes.empty(); }
    std::string to_json() const;
};

struct PlacerReport {
    int schema_version = kPlacerReportSchemaVersion;
    bool ok = true;
    PlacerMode mode = PlacerMode::All;
    std::uint64_t seed = 1;
    std::string error;

    int movable_parts = 0;
    int placed_parts = 0;
    std::vector<std::string> unplaced_parts;
    std::vector<PlacerUnplacedPart> no_legal_position;  // the reason for each unplaced part
    std::string legalizer_pass;  // "nearest", "exact" or "repack"; empty if no part can move

    double initial_weighted_hpwl_um = 0.0;
    double final_weighted_hpwl_um = 0.0;
    double hpwl_reduction_pct = 0.0;
    double initial_objective = 0.0;
    double final_objective = 0.0;
    double total_displacement_um = 0.0;
    double max_displacement_um = 0.0;

    int global_iters = 0;
    int refine_passes = 0;
    int rotations_improved = 0;
    int nudges_improved = 0;
    int swaps_improved = 0;
    int blockers_relocated = 0;

    bool proxy_disagreed_with_routed = false;
    PlacerSpacingReport spacing;
    FloorplanFeasibilityResult feasibility;
    PlacerLegalityReport legality;
    std::vector<PlacerBlockReport> blocks;
    std::vector<PlacerKeepAwayReport> keep_away;
    // place_board() checks the part rules. The caller checks all rules on the output board.
    FloorplanRuleReport floorplan_rules;
    std::optional<FloorplanSignals> input_signals;
    std::vector<ConnectorPlacement> connectors;
    std::optional<DecouplingReport> decoupling;  // set only if the rule is on
    std::optional<LayoutPlacementReport> layout;  // set only with datasheet layout templates
    std::optional<DesignatorPlacementReport> designators;  // set by the caller after placement write-back
    std::vector<PlacerCandidateSummary> candidates;
    std::vector<PlacerBusCrossings> bus_airline_crossings;
    std::vector<PlacerBusSwap> bus_swap_eco;
    std::vector<ChannelArrayReport> channel_arrays;
    std::optional<ChannelArrayComparisonReport> channel_array_comparison;
    std::optional<KiCadRuleReport> kicad_rules;  // set by the caller when the board has custom rules
    std::vector<std::string> identity_notes;     // non-empty when missing or duplicate UUIDs used fallback keys
    std::vector<std::string> ambiguous_rules;    // non-empty when rules named a shared reference
    std::optional<PlacementRuleAreaReport> rule_areas;  // set when the board has active placement rule areas
    std::vector<PlacerCorridorScore> wide_corridors;    // populated only when options.wide_corridors is non-empty

    std::string to_json() const;
};

struct PlacerResult {
    bool ok = false;
    PlacerBoard board;
    PlacerReport report;
};

// --- Stage entry points ---

// Candidate pairs before the exact geometry checks. Each stage resets its own count.
struct PlacementPairCounts {
    std::uint64_t density = 0;
    std::uint64_t legalizer = 0;
    std::uint64_t sites_pruned = 0;
};

// Stage 1: Deterministic analytical global placement (smooth LSE + quadratic wirelength,
// block cohesion/target/adjacency/keep_away, pairwise courtyard density, outline containment).
bool run_global_placement(PlacerBoard& board, const FloorplanSpec& floorplan,
                          const PlacerOptions& options, int* iters_run = nullptr,
                          std::string* error = nullptr, PlacementPairCounts* counts = nullptr);

// Stage 2: Deterministic hard-constraint legalizer with minimum-displacement search and
// bounded movable-blocker relocation. If a part has no slot, a second pass solves for the
// exact free positions and a third pass packs the movable parts again. The pass that places
// the most parts wins, and the first pass wins a tie. Unplaceable parts retain their staged
// input pose and are listed in `unplaced_parts`.
bool legalize_placement(PlacerBoard& board, const FloorplanSpec& floorplan,
                        const PlacerOptions& options,
                        const PlacerBoard& staged_reference,
                        std::vector<std::string>* unplaced_parts = nullptr,
                        int* blockers_relocated = nullptr,
                        std::string* error = nullptr, PlacementPairCounts* counts = nullptr);

// Stage 3: Deterministic post-legalization local refiner (quarter-turn rotations, legal
// nudges and bounded pairwise swaps). With bus_swap_pairs, only exchange the positions
// of listed pairs that reduce crossings. Both modes preserve hard constraints.
struct PlacerRefineStats {
    int passes = 0;
    int rotations_improved = 0;
    int nudges_improved = 0;
    int swaps_improved = 0;
    std::vector<PlacerBusCrossings> bus_airline_crossings;
    std::vector<PlacerBusSwap> bus_swap_eco;
};

PlacerRefineStats refine_placement(PlacerBoard& board, const FloorplanSpec& floorplan,
                                   const PlacerOptions& options);

// Full single-seed placement pipeline.
PlacerResult place_board(const PlacerBoard& board, const FloorplanSpec& floorplan = {},
                         const PlacerOptions& options = {});

// Refine legal poses before the final measurements and rule checks.
PlacerResult place_board_with_refinement(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                         const PlacerOptions& options,
                                         const std::function<void(PlacerBoard&)>& refine);

// Full multi-seed placement pipeline with optional routing-score selection hook (item 61).
PlacerResult place_board_with_scorer(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                     const PlacerOptions& options,
                                     const PlacerRouteScorer& scorer);

}  // namespace kr
