// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Unified KiCad .kicad_dru custom rule precedence, rule-area spatial resolver,
// hole_clearance & netless-pad clearance, exact-shape solder-mask opening clearance,
// per-layer costs, per-net layer restrictions, pairwise keep-away, Kelvin sense
// star-point policy, and disclosed fab-tier escalation ladder (plan item 67, PR 1).
//
// Design invariants:
//  * Zero behavioral change to default DSN/SES routing: standalone library compiled
//    from KiCadPcb + KiCadDesignRules + DruEngineConfig.
//  * Deterministic across platforms, compilers, and repeated calls (no hash-order
//    iteration in output or tie-breaking).
//  * Pre-compiled at setup time: .kicad_dru condition strings are parsed once into
//    compact ASTs and per-(net, layer) / pairwise / spatial lookup tables so hot-loop
//    queries never re-parse condition expressions.

#include <atomic>
#include <map>
#include <cstddef>
#include <memory>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// Extended .kicad_dru custom rule representation (with priority & disallow)
// ---------------------------------------------------------------------------

struct DruConstraint {
    std::string kind;  // "clearance", "track_width", "hole_clearance", "hole_to_hole",
                       // "via_diameter", "via_drill", "annular_width", "diff_pair_gap",
                       // "via_span", "disallow", ...
    std::optional<double> min_um;
    std::optional<double> opt_um;
    std::optional<double> max_um;
    std::optional<double> min_ps;
    std::optional<double> opt_ps;
    std::optional<double> max_ps;
    // For (constraint disallow <item>) e.g. "blind_via", "buried_via", "micro_via",
    // "through_via", "via", "track", "pad", "zone", "footprint".
    std::vector<std::string> disallowed_items;
    // For via_span constraints: optional allowed start/end layer pair patterns.
    std::string span_start_layer;
    std::string span_end_layer;
    // For integer count constraints such as (constraint min_resolved_spokes (min 2)).
    std::optional<int> min_count;
    std::optional<int> opt_count;
    std::optional<int> max_count;
};

struct DruRule {
    std::string name;
    int priority = 0;                // explicit (priority N); higher number = higher precedence
    int source_order = 0;            // 0-based declaration index; later wins on equal priority
    std::string layer_filter;        // "", "*", "outer", "inner", canonical layer name, or glob
    std::string condition;           // KiCad .kicad_dru expression
    std::string severity = "error";  // "error", "warning", "ignore", "exclusion"
    std::vector<DruConstraint> constraints;
    int source_line = 0;
    std::string source_file;
};

// Parse raw .kicad_dru text into full DruRule records (preserving priority, source order,
// hole_clearance, via_diameter/drill/span, disallow constraints, etc.).
// Malformed scalar bounds are rejected (never installed as incomplete constraints) and
// reported to `errors` when provided (or `warnings` when `errors` is null).
std::vector<DruRule> parse_dru_rules(std::string_view dru_text,
                                     std::vector<std::string>* warnings = nullptr,
                                     std::vector<std::string>* errors = nullptr);

// Convert KiCadDruRule entries (from KiCadDesignRules::custom_rules) into DruRule records.
std::vector<DruRule> convert_kicad_dru_rules(const std::vector<KiCadDruRule>& rules,
                                             int starting_source_order = 0);

// Load <stem>.kicad_dru and append any local <stem>.kr_cset.json bindings in declaration order.
// Throws std::exception if the file exists and cannot be read.
std::string load_companion_dru_text(const std::string& pcb_path, std::vector<int>* binding_lines = nullptr);

// Resolve local .kr_cset.json bindings into ordinary scalar rules. Refuse ambiguous inheritance.
std::string constraint_set_rules(std::string_view json, std::vector<int>* binding_lines = nullptr);

// The copper layers that the layer clause of a rule selects: bit i is `copper_layers[i]`, in board
// order. An empty clause selects each layer. The rule engine uses this function.
std::uint64_t dru_layer_mask(std::string_view clause, const std::vector<std::string>& copper_layers);

// ---------------------------------------------------------------------------
// Query entity types, keepout flags, and rule provenance
// ---------------------------------------------------------------------------

enum class DruItemType {
    Track,
    Via,
    Pad,
    Zone,
    Hole,
    NPTH,
    PTH,
    BoardEdge,
    Footprint,
    Any,
};

const char* dru_item_type_name(DruItemType type);

enum class RuleSourceKind {
    Default,
    BoardMinimum,
    NetClass,
    LayerConstraint,
    CustomDruRule,
    FootprintOverride,
    PadOverride,
    KeepAwayHard,
    FabFloorEscalation,
};

const char* rule_source_kind_name(RuleSourceKind kind);

struct ResolvedScalarRule {
    double effective_um = 0.0;
    std::optional<double> min_um;
    std::optional<double> opt_um;
    std::optional<double> max_um;
    RuleSourceKind source_kind = RuleSourceKind::Default;
    std::string source_name;
    int rule_priority = 0;
    bool conflict = false;
    std::string conflict_reason;
};

struct KeepoutFlags {
    bool disallow_tracks = false;
    bool disallow_vias = false;
    bool disallow_pads = false;
    bool disallow_copperpour = false;
    bool disallow_footprints = false;
};

enum class KeepoutQueryKind {
    Track,
    Via,
    Pad,
    CopperPour,
    Footprint,
    Any,
};

struct RuleAreaSpec {
    std::string name;
    std::string uuid;
    std::vector<std::string> layers;  // empty or containing "*.Cu" means all copper layers
    std::vector<Vec2> outline_um;
    bool is_keepout = false;
    KeepoutFlags keepout;
    std::string net_filter;   // optional: empty means applies to all nets
    std::string allowed_net;  // optional: sole net exempted from keepout (item 359)
    bool is_room = false;
};

struct PadOverrideSpec {
    std::string footprint_ref;
    std::string pad_number;
    std::string pad_uuid;
    std::optional<double> clearance_um;
    std::optional<double> solder_mask_margin_um;
};

struct SolderMaskOpening {
    std::string name;
    std::string mask_layer;           // "F.Mask" or "B.Mask"
    std::string copper_layer;         // "F.Cu" or "B.Cu"
    int copper_layer_idx = -1;
    Shape shape;                      // exact polygon/circle/capsule geometry (with optional holes)
    Box bbox_um;
    double mask_clearance_um = 0.0;   // solder_mask_to_copper_clearance + graphic mask expansion
    std::string allowed_net_name;     // sole exposed net exempted from bridge check
    int allowed_net_idx = -1;
};

struct MaskClearanceResult {
    bool clear = true;
    double min_gap_um = 1e300;        // edge gap: dist_segment_shape - half_width
    double required_um = 0.0;
    int blocking_opening_idx = -1;
    std::string blocking_name;
};

// ---------------------------------------------------------------------------
// Routing policy controls
// ---------------------------------------------------------------------------

struct LayerCostOverride {
    std::string layer_name;   // canonical layer name, e.g. "In1.Cu"
    double multiplier = 1.0;  // must be finite and > 0.0
};

struct NetLayerRestriction {
    enum class Target { Net, Class };
    Target target = Target::Net;
    std::string pattern;                      // glob pattern (case-insensitive)
    std::vector<std::string> allowed_layers;  // canonical names, "outer", "inner", or globs
};

struct KeepAwaySelector {
    enum class Kind { Net, Class };
    Kind kind = Kind::Class;
    std::string pattern;  // glob pattern (case-insensitive)
};

struct KeepAwayRule {
    std::string name;
    KeepAwaySelector group_a;
    KeepAwaySelector group_b;
    double min_clearance_um = 0.0;   // hard minimum clearance (0 = soft-only)
    double soft_distance_um = 0.0;   // soft repulsion distance (> 0 to enable soft penalty)
    double soft_cost_penalty = 0.0;  // additive cost penalty inside soft_distance_um
};

struct KeepAwaySoftBand {
    double distance_um = 0.0;
    double cost_penalty = 0.0;
    int rule_index = -1;
};

struct KeepAwayQuery {
    double hard_clearance_um = 0.0;
    double soft_distance_um = 0.0;
    double soft_cost_penalty = 0.0;
    int hard_rule_index = -1;
    int soft_rule_index = -1;
    // Pareto-optimal soft distance bands sorted by distance_um ascending (cost_penalty descending).
    std::vector<KeepAwaySoftBand> soft_bands;

    // Resolve the applicable soft keep-away cost penalty at a given edge-to-edge separation (um).
    double soft_penalty_at(double separation_um) const;
};

// ---------------------------------------------------------------------------
// Kelvin sense star-point policy (sense:REF.PAD)
// ---------------------------------------------------------------------------

struct KelvinGroupSpec {
    std::string group_name;  // e.g. "sense:R12.2"
    std::string group_uuid;
    std::vector<std::string> member_uuids;
    std::vector<std::pair<std::string, std::string>> member_ref_pads;  // optional explicit (ref, pad)
};

struct KelvinSenseRule {
    std::string group_name;
    std::string star_footprint_ref;
    std::string star_pad_number;
    std::string star_pad_uuid;
    std::string net_name;
    int net_idx = -1;
    Vec2 star_position_um;
    Shape star_copper_shape;
    std::vector<Shape> star_copper_shapes;  // exact multi-shape star copper (roundrect, trapezoid, custom)
    std::uint64_t star_layer_mask = 0;
    std::vector<std::string> sense_pad_uuids;
    std::vector<std::pair<std::string, std::string>> sense_ref_pads;
    std::vector<std::string> power_pad_uuids;  // other pads on the same net outside the sense branch
};

enum class KelvinJoinVerdict {
    NotKelvinNet,
    AcceptedAtStarPad,
    RejectedNonStarJoin,
    RejectedWrongLayer,
};

struct KelvinJoinCheck {
    KelvinJoinVerdict verdict = KelvinJoinVerdict::NotKelvinNet;
    std::string group_name;
    std::string reason;
};

struct KelvinRoutingAudit {
    bool valid = true;
    std::string group_name;
    std::string net_name;
    std::vector<std::string> violations;
};

// Parse a KiCad group name of form "sense:REF.PAD" (case-insensitive prefix "sense:").
bool parse_kelvin_group_name(std::string_view group_name, std::string& out_ref, std::string& out_pad);

// ---------------------------------------------------------------------------
// Via span & drill rules, netless pads & mounting holes
// ---------------------------------------------------------------------------

struct ViaRuleResolution {
    ResolvedScalarRule diameter;
    ResolvedScalarRule drill;
    ResolvedScalarRule annular_width;
    bool allow_through = true;
    bool allow_blind = false;
    bool allow_buried = false;
    bool allow_micro = false;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> allowed_spans;  // empty = unrestricted by span
    std::string disallow_reason;
};

struct DisallowCheck {
    bool disallowed = false;
    std::string rule_name;
    std::string reason;
};

struct NetlessPadObstacle {
    std::string footprint_ref;
    std::string pad_number;
    std::string uuid;
    std::string pad_type;  // "smd", "thru_hole", "np_thru_hole", "connect"
    Vec2 position_um;
    Vec2 hole_position_um;    // World drill center at (at ...). The offset moves only the copper.
    Shape copper_shape;
    std::vector<Shape> custom_copper;
    Box copper_bbox_um;
    double drill_um = 0.0;
    Vec2 drill_size_um;       // exact {x, y} drill dimensions (equal for circle, distinct for oval slot)
    bool drill_is_oval = false;
    Shape hole_shape;         // exact circle or rotated capsule for oval/slotted drills
    Box hole_bbox_um;
    std::uint64_t layer_mask = 0;
    bool has_copper = false;
    bool is_mounting_hole = false;
    double copper_clearance_um = 0.0;
    double hole_clearance_um = 0.0;
};

struct HoleClearanceCheck {
    bool clear = true;
    double min_gap_um = 1e300;
    double required_um = 0.0;
    std::string obstacle_label;
    int rule_queries = 0;  // rule lookups that the check made: a count of its cost
};

// ---------------------------------------------------------------------------
// Disclosed recovery / fab-tier escalation ladder
// ---------------------------------------------------------------------------

enum class EscalationMode {
    StrictSizes,  // immutable default: zero silent narrowing
    Disclosed,    // opt-in: allow configured escalation ladder with per-net disclosure
};

enum class FabTier {
    None,
    Standard,
    Advanced,
    Hdi,
    Custom,
};

const char* fab_tier_name(FabTier tier);

struct FabFloorSpec {
    double min_track_width_um = 0.0;
    double min_clearance_um = 0.0;
    double min_via_diameter_um = 0.0;
    double min_via_drill_um = 0.0;
    double min_hole_clearance_um = 0.0;
};

struct FabFloorOverrides {
    std::optional<double> min_track_width_um;
    std::optional<double> min_clearance_um;
    std::optional<double> min_via_diameter_um;
    std::optional<double> min_via_drill_um;
    std::optional<double> min_hole_clearance_um;
};

FabFloorSpec fab_tier_preset(FabTier tier);

// Convert finished copper thickness (um) to copper weight (oz, 1 oz = 35 um).
double copper_weight_oz_from_thickness_um(double thickness_um);

// Derive minimum track width and clearance floors from copper weight (e.g. 0.2 mm at 2 oz).
FabFloorSpec fab_floor_for_copper_weight(FabFloorSpec base, double copper_oz);
FabFloorSpec fab_tier_preset_for_copper_weight(FabTier tier, double copper_oz);

struct ResolvedSpokeRule {
    int min_spokes = 0;
    bool has_rule = false;
    RuleSourceKind source_kind = RuleSourceKind::Default;
    std::string source_name;
    int rule_priority = 0;
};

enum class EscalationStep {
    None,
    LocalFineGrid,
    TaperedNeckDown,
    FabFloorStepDown,
};

const char* escalation_step_name(EscalationStep step);

struct EscalationPolicy {
    EscalationMode mode = EscalationMode::StrictSizes;
    FabTier fab_tier = FabTier::None;
    FabFloorOverrides overrides;
    EscalationStep max_step = EscalationStep::None;  // upper bound when mode == Disclosed
    double neckdown_width_um = 0.0;                  // 0 = fall back to active fab floor width
    double copper_weight_oz = 0.0;                   // > 0 raises min track/clearance floors for heavy copper
};

struct EscalationRequest {
    std::string net_name;
    int layer_idx = -1;  // -1 = board-wide
    std::optional<double> requested_width_um;
    std::optional<double> requested_clearance_um;
    std::optional<double> requested_via_diameter_um;
    std::optional<double> requested_via_drill_um;
    bool needs_fine_grid = false;
    bool needs_neckdown = false;
    // Optional spatial context so area-scoped rules apply accurately; when omitted,
    // conservative area-aware bounds are enforced.
    std::optional<Vec2> point_um;
    std::optional<std::pair<Vec2, Vec2>> segment_um;
    // Optional opposing net context for pair-specific clearance & keep-away bounds;
    // when empty, conservative peer-aware clearance floors are enforced.
    std::string peer_net_name;
};

struct EscalationDisclosureEntry {
    std::string net_name;
    std::vector<std::string> net_classes;
    EscalationStep step_applied = EscalationStep::None;
    bool accepted = false;
    bool neckdown_protected = false;
    double original_width_um = 0.0;
    double effective_width_um = 0.0;
    double original_clearance_um = 0.0;
    double effective_clearance_um = 0.0;
    double original_via_diameter_um = 0.0;
    double effective_via_diameter_um = 0.0;
    double original_via_drill_um = 0.0;
    double effective_via_drill_um = 0.0;
    std::string reason;
};

struct EscalationReport {
    int schema_version = 1;
    EscalationMode mode = EscalationMode::StrictSizes;
    FabTier fab_tier = FabTier::None;
    FabFloorSpec active_fab_floor;
    std::vector<EscalationDisclosureEntry> entries;

    std::string to_json() const;
};

// ---------------------------------------------------------------------------
// Two internal checks of the same selected copper. Only the KiCad round trip
// can establish whether the original project gained native DRC errors.
struct FabRuleCheck {
    FabTier requested = FabTier::None;
    std::vector<std::string> escalated_nets;
    std::string disclosure_json;
    std::vector<std::string> original_findings;
    std::vector<std::string> disclosed_findings;

    std::optional<int> original_kicad_violations;
    bool pending() const { return requested != FabTier::None && !original_kicad_violations; }
    bool failed() const {
        return !original_findings.empty() || !disclosed_findings.empty() || original_kicad_violations.value_or(0) != 0;
    }
    std::string to_json() const;
};

// ---------------------------------------------------------------------------
// Engine configuration and compiled rule engine
// ---------------------------------------------------------------------------

// Optional counters for PolicyContext pair queries only. Read after workers join.
// Timings sum elapsed intervals across workers and include instrumentation overhead.
struct DruClearanceMetrics {
    std::atomic<std::uint64_t> pair_checks{0}, queries{0}, table_lookups{0};
    std::atomic<std::uint64_t> static_tests{0}, dynamic_tests{0}, area_tests{0};
    std::atomic<std::uint64_t> query_ns{0};
};

struct DruClearanceTableInfo {
    std::size_t static_rules = 0, dynamic_rules = 0, area_rules = 0;
    std::size_t cells = 0, precompute_tests = 0;
};

struct DruEngineConfig {
    // Optional raw .kicad_dru text (parsed with full priority/disallow/via_span support).
    // When non-empty, it is treated as the authoritative custom-rule source rather than
    // duplicating the lossy KiCadDesignRules::custom_rules copy.
    std::string raw_dru_text;
    // Optional pre-parsed DruRule entries appended after raw_dru_text (or rules.custom_rules).
    std::vector<DruRule> extra_rules;
    // Additional explicit rule areas / user-layer keepouts (merged with pcb zones).
    std::vector<RuleAreaSpec> extra_rule_areas;
    // Additional explicit pad overrides (merged with pad clearances extracted from pcb.root).
    std::vector<PadOverrideSpec> extra_pad_overrides;
    // Additional explicit solder-mask openings (merged with F.Mask/B.Mask graphics from pcb.root).
    std::vector<SolderMaskOpening> extra_mask_openings;
    // Additional explicit Kelvin sense groups (merged with (group "sense:...") from pcb.root).
    std::vector<KelvinGroupSpec> extra_kelvin_groups;

    // Routing policy controls:
    std::vector<LayerCostOverride> layer_cost_multipliers;
    std::vector<NetLayerRestriction> net_layer_restrictions;
    std::vector<KeepAwayRule> keep_away_rules;
    std::vector<std::string> no_neckdown_classes;
    std::vector<ProtectedArea> protected_areas;
    EscalationPolicy escalation;

    // Fallback defaults when board_rules omit them (0 = unset).
    double default_track_width_um = 0.0;
    double default_clearance_um = 0.0;
    double default_hole_clearance_um = 0.0;
    double default_hole_to_hole_um = 0.0;
    double default_mounting_hole_ring_um = 0.0;
    // Solder-mask-to-copper clearance (distinct from pad_to_mask_clearance expansion).
    double solder_mask_to_copper_clearance_um = 0.0;
    // Minimum solder-mask web width between adjacent mask openings (mirrors KiCad setup solder_mask_min_width).
    double solder_mask_min_width_um = 0.0;
    // Legacy alias kept for convenience: effective mask clearance uses max(solder_mask_to_copper_clearance_um, default_mask_clearance_um).
    double default_mask_clearance_um = 0.0;
    double netless_pad_clearance_floor_um = 0.0;

    // Item 290 experiment. Leave off until the PC timing gate is settled.
    bool precompute_pair_clearance = false;
    std::shared_ptr<DruClearanceMetrics> clearance_metrics;
};

struct ClearanceQuery {
    int net_a = -1;
    int net_b = -1;
    int layer_idx = -1;
    DruItemType type_a = DruItemType::Track;
    DruItemType type_b = DruItemType::Track;
    std::optional<Vec2> point_um;
    std::optional<std::pair<Vec2, Vec2>> segment_um;
    std::string pad_uuid_a;
    std::string pad_uuid_b;
    std::string footprint_ref_a;
    std::string footprint_ref_b;
    // Optional independent geometry for item B (for rules such as
    // `A.insideArea('X') && !B.insideArea('X')`); when unset, B falls back to A's geometry.
    std::optional<Vec2> point_b_um;
    std::optional<std::pair<Vec2, Vec2>> segment_b_um;
    // Optional full copper layer bitmasks for multi-layer items (e.g. through/blind vias).
    std::uint64_t layer_mask_a = 0;
    std::uint64_t layer_mask_b = 0;
    // True when querying single-net base clearance with no item B present (skips rules referencing B).
    bool single_net = false;
    // Optional full copper half-width / radius expansion for area predicates & prefilters.
    double geom_expand_a_um = 0.0;
    double geom_expand_b_um = 0.0;
};

struct WidthQuery {
    int net_idx = -1;
    int layer_idx = -1;
    DruItemType item_type = DruItemType::Track;
    std::optional<Vec2> point_um;
    std::optional<std::pair<Vec2, Vec2>> segment_um;
    double geom_expand_um = 0.0;
};

struct RuleCandidate {
    std::string name, source_file;
    int line = 0, priority = 0, source_order = 0;
    std::string status;  // winner, overridden, not_matched or requires_pair
    std::optional<double> min_um, opt_um, max_um;
    std::string condition = {}, layer = {};
};

struct RuleExplanation {
    std::string constraint;
    ResolvedScalarRule effective;
    std::vector<RuleCandidate> candidates;
    std::string to_json() const;
};

struct MatrixMatches;
struct MatrixObject;
struct BoardRoom;
class DruRuleEngine {
public:
    DruRuleEngine();
    ~DruRuleEngine();
    DruRuleEngine(DruRuleEngine&&) noexcept;
    DruRuleEngine& operator=(DruRuleEngine&&) noexcept;
    DruRuleEngine(const DruRuleEngine&) = delete;
    DruRuleEngine& operator=(const DruRuleEngine&) = delete;

    // KiCad checks each track separately. An unknown scope gives no result.
    static std::optional<bool> pair_track_matches(const KiCadPcb& pcb, const KiCadDesignRules& rules,
                                                  const KiCadDruRule& rule, const DiffPairIntent& pair,
                                                  const KiCadSegment& track);

    // Compile all board rules, net classes, .kicad_dru rules, zones/rule-areas,
    // pad overrides, mask openings, netless pads/mounting holes, Kelvin groups,
    // and policy controls into deterministic pre-compiled lookup tables.
    static DruRuleEngine compile(const KiCadPcb& pcb, const KiCadDesignRules& rules,
                                 const DruEngineConfig& config = {});

    // Convenience loader: reads `<pcb_path>` plus companion `.kicad_pro` and raw `.kicad_dru`
    // (preserving full priority, disallow, and via_span metadata without duplication).
    static DruRuleEngine compile_from_files(const std::string& pcb_path,
                                            const DruEngineConfig& config = {});

    // Evaluate a typed object query once for each supplied copper instance.
    MatrixMatches match_objects(std::string_view expression, const std::vector<BoardRoom>& rooms,
        const std::map<std::pair<std::string, std::string>, MatrixObject>& objects) const;

    // Read-only. Use the compiled decision, then evaluate the shadowed candidates too.
    RuleExplanation explain_rule(const ClearanceQuery& query) const;
    RuleExplanation explain_rule(const WidthQuery& query) const;
    RuleExplanation explain_via_diameter(int net, int from, int to, Vec2 position_um) const;

    bool ok() const;
    // True when compile errors include a structural, syntax, or config failure rather than
    // only unsupported KiCad condition predicates or routing-ignored rule types.
    bool has_fatal_errors() const;
    const std::vector<std::string>& errors() const;
    const std::vector<std::string>& warnings() const;

    // Interned board indices
    int num_layers() const;
    int num_nets() const;
    int layer_index(std::string_view canonical_name) const;
    const std::string& layer_name(int layer_idx) const;
    int net_index(std::string_view net_name) const;
    const std::string& net_name(int net_idx) const;
    const std::vector<std::string>& net_classes_for(int net_idx) const;
    bool is_diff_pair_net(int net_idx) const;

    // Hot-loop rule resolution queries (no string parsing at query time!)
    ResolvedScalarRule query_track_width(const WidthQuery& q) const;
    ResolvedScalarRule query_clearance(const ClearanceQuery& q) const;
    ResolvedScalarRule query_edge_clearance(const ClearanceQuery& q) const;
    DruClearanceMetrics* clearance_metrics() const;
    DruClearanceTableInfo clearance_table_info() const;
    // Upper bound for copper pairs without a pad or footprint ID, inclusive of local rule areas.
    double pair_clearance_bound_um() const;
    // Upper bound for clearances that can apply to `net_idx` against any other net or item.
    double net_pair_clearance_bound_um(int net_idx) const;
    // Upper bound for clearances that can apply between `net_a` and `net_b` (either may be -1 for netless).
    double pair_clearance_upper_bound_um(int net_a, int net_b) const;
    // True when at least one compiled custom `clearance` rule can match `(net_a, net_b)`.
    bool pair_may_have_custom_clearance(int net_a, int net_b) const;
    ResolvedScalarRule query_hole_clearance(
        int net_idx, int layer_idx,
        std::optional<Vec2> pos = std::nullopt,
        DruItemType hole_type = DruItemType::Hole,
        std::optional<Vec2> track_pos = std::nullopt,
        std::optional<std::pair<Vec2, Vec2>> track_segment = std::nullopt) const;
    // A native pad can have a land that covers the drill completely, so the DSN
    // obstacle list alone is not sufficient. Keep the land separate from the drill.
    struct AreaPadHole {
        int net = -1;
        std::string label;
        Shape drill;
        std::vector<Shape> copper;
    };
    const std::vector<AreaPadHole>& area_pad_holes() const;
    static bool supports_area_pad_hole(const KiCadPad& pad, const KiCadSExpr* node);
    ResolvedScalarRule query_hole_to_hole(int layer_idx = -1,
                                          std::optional<Vec2> pos_a = std::nullopt,
                                          std::optional<Vec2> pos_b = std::nullopt,
                                          std::optional<bool> same_net = std::nullopt,
                                          double radius_a_um = 0, double radius_b_um = 0,
                                          std::uint64_t area_mask = 0, const AreaPadHole* pad_b = nullptr) const;
    // Only unconditional and net comparison rules set board-wide distances.
    // For an area rule, use the two positions and copper radii at the candidate site.
    bool has_area_hole_rules() const;
    struct NetHoleDistances {
        double same_um = 0.0;
        double other_um = 0.0;
    };
    std::optional<NetHoleDistances> net_hole_distances() const;
    ViaRuleResolution query_via_rules(int net_idx, int from_layer_idx, int to_layer_idx,
                                      std::optional<Vec2> pos = std::nullopt) const;
    DisallowCheck query_disallow(DruItemType item_type, int net_idx, int layer_idx,
                                 std::optional<Vec2> point_um = std::nullopt,
                                 std::optional<std::pair<Vec2, Vec2>> segment_um = std::nullopt,
                                 std::string_view footprint_ref = {},
                                 std::uint64_t layer_mask = 0, std::string_view via_kind = {},
                                 double geom_expand_um = 0.0) const;
    ResolvedSpokeRule query_min_resolved_spokes(int net_idx, int layer_idx,
                                                std::string_view footprint_ref = {},
                                                std::optional<Vec2> pos_um = std::nullopt) const;

    // Spatial rule-area and keepout queries
    std::size_t rule_area_count() const;
    bool has_rule_area(const std::string& pattern, int layer_idx = -1) const;
    bool rule_areas_overlap(const std::string& first, const std::string& second, int layer_idx) const;
    std::vector<int> rule_areas_containing_point(Vec2 p, int layer_idx = -1) const;
    std::vector<int> rule_areas_intersecting_segment(Vec2 a, Vec2 b, int layer_idx = -1) const;
    bool point_in_rule_area(Vec2 p, std::string_view area_name, int layer_idx = -1) const;
    bool segment_inside_rule_area(Vec2 a, Vec2 b, std::string_view area_name, int layer_idx = -1) const;
    bool segment_intersects_rule_area(Vec2 a, Vec2 b, std::string_view area_name, int layer_idx = -1) const;

    bool is_segment_blocked_by_keepout(Vec2 a, Vec2 b, double half_width_um, double clearance_um,
                                       int layer_idx, KeepoutQueryKind kind = KeepoutQueryKind::Track,
                                       int net_idx = -1, std::string* blocking_name = nullptr) const;
    bool is_via_blocked_by_keepout(Vec2 pos, double via_radius_um, double clearance_um,
                                   std::uint64_t span_layer_mask, int net_idx = -1,
                                   std::string* blocking_name = nullptr,
                                   std::string_view via_kind = {}) const;
    bool has_pour_restrictions(int layer_idx) const;
    bool is_pour_blocked_at(Vec2 point_um, double margin_um, int layer_idx, int net_idx = -1) const;

    // Exact-shape solder-mask opening clearance
    std::size_t solder_mask_opening_count() const;
    const std::vector<SolderMaskOpening>& solder_mask_openings() const;
    MaskClearanceResult check_solder_mask_clearance(Vec2 a, Vec2 b, double track_half_width_um,
                                                    int layer_idx, int net_idx = -1,
                                                    double extra_margin_um = 0.0) const;

    // Native hole_clearance, mounting-hole rings, and netless-pad clearance checks
    const std::vector<NetlessPadObstacle>& netless_pad_obstacles() const;
    HoleClearanceCheck check_netless_pad_and_hole_clearance(Vec2 a, Vec2 b, double track_half_width_um,
                                                            int layer_idx, int net_idx = -1) const;
    // No hole-to-hole rule asks for more. Holes with a larger gap need no rule lookup.
    double hole_to_hole_bound_um() const;
    double hole_clearance_bound_um() const;
    HoleClearanceCheck check_hole_to_hole_spacing(Vec2 hole_a, double drill_a_um,
                                                  Vec2 hole_b, double drill_b_um,
                                                  int layer_idx = -1,
                                                  std::optional<bool> same_net = std::nullopt) const;

    // Routing policy controls (O(1) pre-compiled queries)
    bool has_layer_cost_override(int layer_idx) const;
    double layer_cost_multiplier(int layer_idx) const;
    std::uint64_t allowed_layers_mask(int net_idx) const;
    bool is_layer_allowed(int net_idx, int layer_idx) const;
    KeepAwayQuery query_keep_away(int net_a, int net_b) const;
    double query_keep_away_soft_penalty(int net_a, int net_b, double separation_um) const;
    bool is_neckdown_forbidden(int net_idx) const;

    // Kelvin sense star-point policy
    const std::vector<KelvinSenseRule>& kelvin_sense_rules() const;
    const KelvinSenseRule* find_kelvin_rule_for_net(int net_idx) const;
    std::vector<const KelvinSenseRule*> find_kelvin_rules_for_net(int net_idx) const;
    KelvinJoinCheck check_kelvin_join(int net_idx, Vec2 join_pos_um, int layer_idx,
                                      std::string_view sense_pad_uuid = {},
                                      double tol_um = 1.0) const;
    KelvinRoutingAudit verify_kelvin_routing(const KiCadPcb& pcb, const KelvinSenseRule& rule) const;

    // Disclosed recovery / fab-tier escalation ladder
    const EscalationPolicy& escalation_policy() const;
    FabFloorSpec active_fab_floor() const;
    EscalationDisclosureEntry evaluate_escalation(const EscalationRequest& req) const;
    EscalationReport build_escalation_report(const std::vector<EscalationRequest>& requests) const;

    // Deterministic canonical digest of compiled engine state (for determinism checks).
    std::uint64_t state_fingerprint() const;

private:
    ViaRuleResolution resolve_via(int net, int from, int to, std::optional<Vec2> pos,
                                  RuleExplanation* diameter) const;
    struct Impl;
    Impl* impl_ = nullptr;
};

// Net, net-class, and differential-pair selector extracted from a .kicad_dru condition.
struct DruConditionNetSelector {
    enum class Kind {
        NetName,
        NetClass,
        DiffPair,
    };

    Kind kind = Kind::NetName;
    std::string side;       // "A", "B", or "AB"
    bool negated = false;   // true for != or unary !
    std::string pattern;
    std::string expression;
};

// Parse net, net-class, and differential-pair selectors from a .kicad_dru condition string.
std::vector<DruConditionNetSelector> extract_dru_condition_net_selectors(std::string_view condition);

}  // namespace kr
