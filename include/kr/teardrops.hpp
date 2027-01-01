// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Native KiCad 8/9/10 Teardrop Generator + manufacturing (`fab-rules.max-drill`)
// and decoupling-capacitor proximity (`decoupling-review.net-uncoupled`) power-integrity
// audits (plan item 71, PR 2).
//
// Conventions:
//  * All lengths and board coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down, i.e. KiCad millimetres * 1000.0).
//  * All geometry, ordering, UUIDv5 generation, and JSON output are 100% deterministic
//    across platforms, compilers, and runs.
//  * Teardrop emission is strictly clearance-guarded against same-layer foreign pads,
//    tracks, vias, filled zones, copper graphics, keepouts, drills, and Edge.Cuts;
//    unsafe junctions are skipped cleanly with explicit telemetry.
//  * Lossless `.kicad_pcb` write-back preserves all unrelated bytes, silkscreen,
//    UUIDs, and locked copper verbatim.

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/decoupling_names.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// 1. Native KiCad 8/9/10 Teardrop Generator
// ---------------------------------------------------------------------------

enum class TeardropAnchorKind {
    Pad,
    Via,
    Tee,
    WidthChange,
};

enum class TeardropSkipReason {
    Disabled,
    FilterRatio,
    TooShort,
    ClearanceForeignPad,
    ClearanceForeignTrack,
    ClearanceForeignVia,
    ClearanceForeignZone,
    ClearanceHole,
    ClearanceKeepout,
    ClearanceBoardEdge,
    ClearanceGraphicCopper,
    UnsupportedCustomRule,
    ExistingTeardrop,
    InvalidGeometry,
};

const char* teardrop_anchor_kind_name(TeardropAnchorKind kind);
const char* teardrop_skip_reason_name(TeardropSkipReason reason);

enum class TeardropStyle { Zone, Arc, Track };
enum class TeardropAction { Add, Update, Remove };

struct TeardropOptions {
    // KiCad 8/9/10 native teardrop parameters
    double best_length_ratio = 0.5;
    double max_length_mm = 1.0;
    double best_width_ratio = 1.0;
    double max_width_mm = 2.0;
    bool curved_edges = false;
    double filter_ratio = 0.9;
    bool allow_two_segments = true;
    bool prefer_zone_connections = true;

    // Target toggles
    bool enable_pads = true;
    bool enable_vias = true;
    bool enable_smd_pads = true;
    bool enable_thru_hole_pads = true;

    // Emission toggles
    bool emit_pad_via_params = true;  // emit/update native KiCad (teardrops ...) on enabled unlocked pads/vias
    bool emit_zones = true;           // emit clearance-verified KiCad teardrop copper zones

    // Exact-clearance guard floors (raised by KiCadDesignRules when supplied)
    double min_clearance_um = 200.0;
    double min_edge_clearance_um = 300.0;
    double min_hole_clearance_um = 250.0;
    double clearance_margin_um = 10.0;

    // Deterministic curve tessellation segments per side when curved_edges == true
    int curved_edge_steps = 4;
    bool only_when_needed = true;
    bool td_onpadinzone = false;
    bool adjust_to_fit = false;
    bool asymmetric = false;
    bool force_fit = false;
    bool enable_npth = false;
    bool enable_tees = true;
    bool enable_width_changes = true;
    bool include_protected = false;
    TeardropStyle style = TeardropStyle::Zone;
    TeardropAction action = TeardropAction::Add;
    bool absolute = false;
    double length_mm = 0.5, width_mm = 1.0;
    double min_length_mm = 0, min_width_mm = 0;
    std::string net, net_class, footprint, selected, layer, via_type, pad_shape;
    std::optional<Box> region_um;
    std::vector<std::string> protected_nets;
    std::vector<std::string> explicit_keys;
};

// Read comma-separated settings. Reject unknown keys and invalid dimensions.
TeardropOptions parse_teardrop_options(std::string_view settings, TeardropOptions base = {});

struct GeneratedTeardrop {
    TeardropAnchorKind anchor_kind = TeardropAnchorKind::Pad;
    std::string footprint_ref;   // populated for Pad anchors
    std::string pad_number;      // populated for Pad anchors
    std::string anchor_uuid;
    std::string zone_uuid;       // deterministic RFC-4122 UUIDv5
    std::string net_name;
    int net_id = -1;
    std::string layer;
    Vec2 anchor_pos_um;  // Track endpoint on pad copper, or via center.
    Vec2 tip_pos_um;
    double length_um = 0.0;
    double base_width_um = 0.0;
    double track_width_um = 0.0;
    bool used_two_segments = false;
    bool curved = false;
    bool shrunk = false, asymmetric = false;
    std::vector<KiCadArc> sides;
    std::size_t source_offset = 0;
    std::vector<Vec2> polygon_um;  // KiCad board frame (um, Y-down)
};

struct SkippedTeardropJunction {
    TeardropAnchorKind anchor_kind = TeardropAnchorKind::Pad;
    std::string footprint_ref;
    std::string pad_number;
    std::string anchor_uuid;
    std::string net_name;
    std::string layer;
    Vec2 anchor_pos_um;  // Track endpoint on pad copper, or via center.
    TeardropSkipReason reason = TeardropSkipReason::InvalidGeometry;
    double required_clearance_um = 0.0;
    double observed_clearance_um = 0.0;
    std::string detail;
};

struct TeardropPlanResult {
    TeardropOptions options;
    int junctions_evaluated = 0;
    int teardrops_generated = 0;
    int pad_teardrops_generated = 0;
    int via_teardrops_generated = 0;
    int pad_param_blocks_updated = 0;
    int via_param_blocks_updated = 0;
    int skipped_for_clearance = 0;
    int skipped_by_filter_ratio = 0;
    int skipped_too_short = 0;
    int skipped_existing = 0;
    int skipped_disabled = 0;
    std::vector<std::size_t> removed_zones;
    std::vector<GeneratedTeardrop> generated;
    std::vector<SkippedTeardropJunction> skipped;
    std::vector<std::string> notes;  // for example, a board edge that is not complete
};

// Format a native KiCad 8/9/10 `(teardrops ...)` parameter block for a pad or via.
std::string format_kicad_teardrop_params(const TeardropOptions& opt,
                                         std::string_view base_indent = "\t\t\t",
                                         std::string_view indent_step = "\t",
                                         std::string_view newline = "\n");

// Format a generated teardrop as a native KiCad 8/9/10 `(zone ...)` S-expression
// carrying `(attr (teardrop (type padvia)))` and deterministic RFC-4122 UUIDv5.
std::string format_kicad_teardrop_zone(const GeneratedTeardrop& td,
                                       bool uses_named_nets,
                                       int net_id,
                                       int priority = 30001,
                                       std::string_view indent = "\t",
                                       std::string_view newline = "\n");

// Plan clearance-verified teardrops at every pad and via track junction in `pcb`.
TeardropPlanResult plan_teardrops(const KiCadPcb& pcb,
                                  const TeardropOptions& opt = {},
                                  const KiCadDesignRules* rules = nullptr);

KiCadEditSet teardrop_edits(const KiCadPcb& pcb, const TeardropOptions& opt,
                            const KiCadDesignRules* rules, TeardropPlanResult& plan);

// Losslessly apply planned teardrops (pad/via `(teardrops ...)` blocks and/or
// clearance-verified teardrop copper zones) onto `pcb`, preserving all unrelated
// bytes, silkscreen, UUIDs, and locked copper verbatim.
std::string apply_teardrops_to_pcb_text(const KiCadPcb& pcb,
                                        const TeardropOptions& opt = {},
                                        const KiCadDesignRules* rules = nullptr,
                                        TeardropPlanResult* out_plan = nullptr);

// ---------------------------------------------------------------------------
// 2. Manufacturing `fab-rules.max-drill` & `min-drill` Audit
// ---------------------------------------------------------------------------

enum class DrillEntityKind {
    PthPad,
    NpthPad,
    Via,
};

enum class DrillLimitKind {
    BelowMinDrill,
    AboveMaxDrill,
};

const char* drill_entity_kind_name(DrillEntityKind kind);
const char* drill_limit_kind_name(DrillLimitKind kind);

struct FabDrillAuditOptions {
    double min_drill_um = 150.0;   // 0.15 mm default manufacturing minimum
    double max_drill_um = 6300.0;  // 6.30 mm default manufacturing ceiling (fab-rules.max-drill)
    double max_aspect_ratio = 8.0; // Assumed limit for the advisory depth check.
};

struct DrillAspectFinding {
    DrillEntityKind kind;
    Vec2 position_um;
    double depth_um;
    double diameter_um;
    double ratio;
    std::string footprint_ref;
    std::string pad_number;
    std::string net_name;
    std::string uuid;
    std::string layer_span;
    double drill_secondary_um = 0.0;
    std::string object_id;
};

struct DrillAspectUnavailable {
    DrillEntityKind kind = DrillEntityKind::Via;
    Vec2 position_um;
    double diameter_um = 0.0;
    std::string footprint_ref;
    std::string pad_number;
    std::string net_name;
    std::string layer_span;
    std::string object_id;
    std::string reason;
};

struct FabDrillViolation {
    std::string rule_id;             // "fab-rules.max-drill" or "fab-rules.min-drill"
    std::string severity = "major";
    DrillLimitKind limit_kind = DrillLimitKind::AboveMaxDrill;
    DrillEntityKind entity_kind = DrillEntityKind::NpthPad;
    std::string footprint_ref;       // empty for Via
    std::string pad_number;          // empty for Via
    std::string net_name;
    std::string uuid;
    Vec2 position_um;
    double drill_um = 0.0;           // offending diameter (major axis for max-drill, minor for min-drill)
    double drill_secondary_um = 0.0; // >0 for oval slot drills
    double limit_um = 0.0;
    std::string message;
};

struct FabDrillAuditReport {
    FabDrillAuditOptions options;
    int total_drills_checked = 0;
    int pth_pad_drills_checked = 0;
    int npth_pad_drills_checked = 0;
    int via_drills_checked = 0;
    double observed_min_drill_um = 0.0;
    double observed_max_drill_um = 0.0;
    std::vector<FabDrillViolation> violations;

    // Keep the diameter gate independent of advisory checks.
    int aspect_checked = 0;
    int aspect_skipped = 0;
    std::optional<double> worst_aspect_ratio;
    std::vector<DrillAspectFinding> aspect_findings;
    std::vector<DrillAspectUnavailable> aspect_unavailable;

    const char* aspect_status() const {
        if (!aspect_checked) return "not_run";
        return aspect_skipped ? "partial" : "complete";
    }

    bool passed() const { return violations.empty(); }
};

std::string format_drill_aspect_json(const FabDrillAuditReport& drills);

FabDrillAuditReport audit_fab_drills(const KiCadPcb& pcb,
                                     const FabDrillAuditOptions& opt = {});

// ---------------------------------------------------------------------------
// 3. Decoupling (`decoupling-review.net-uncoupled`) & Proximity PI Audit
// ---------------------------------------------------------------------------

enum class DecouplingIssueKind {
    NetUncoupled,
    DecouplingTooFar,
};

const char* decoupling_issue_kind_name(DecouplingIssueKind kind);

struct DecouplingAuditOptions {
    double max_distance_mm = 10.0;                 // default Euclidean threshold (10.0 mm)
    std::optional<double> max_routed_distance_mm;  // optional routed copper path threshold (defaults to max_distance_mm)
    bool check_routed_path_distance = true;
    int min_ic_pins = kMinDecouplingIcPins;        // minimum copper pads on U*/IC* to treat as active IC
    bool use_canonical_net_names = true;           // recognize canonical supply and ground rail names
    std::vector<std::string> explicit_supply_nets; // additional/explicit supply net names
    std::vector<std::string> explicit_ground_nets; // additional/explicit ground net names
    std::vector<std::string> excluded_nets;        // supply nets to ignore
    std::map<std::string, double> max_distance_mm_by_class = {};
};

struct DecouplingCapacitor {
    std::string reference;
    std::string value;
    std::string supply_net;
    std::string ground_net;
    std::string supply_pad_number;
    std::string ground_pad_number;
    Vec2 supply_pad_pos_um;
    Vec2 ground_pad_pos_um;
    Vec2 center_um;
};

struct DecouplingFinding {
    std::string rule_id;            // "decoupling-review.net-uncoupled" or "decoupling-review.decoupling-too-far"
    std::string severity = "major";
    DecouplingIssueKind kind = DecouplingIssueKind::NetUncoupled;
    std::string ic_ref;
    std::string pin_number;
    std::string pin_function;
    std::string net_name;
    Vec2 pin_pos_um;
    std::string nearest_cap_ref;
    std::string nearest_cap_ground_net;
    std::optional<double> euclidean_distance_um;
    std::optional<double> routed_distance_um;
    double threshold_um = 10000.0;
    std::string distance_basis;     // "none", "euclidean", or "routed_copper"
    std::string message;
};

struct DecouplingAuditReport {
    DecouplingAuditOptions options;
    int active_ics_checked = 0;
    int decoupling_caps_found = 0;
    int total_ic_supply_pins_checked = 0;
    int coupled_ic_supply_pins = 0;
    int uncoupled_rail_findings = 0;
    int distant_decoupling_findings = 0;
    std::vector<std::string> identified_supply_nets;
    std::vector<std::string> identified_ground_nets;
    std::vector<DecouplingCapacitor> capacitors;
    std::vector<DecouplingFinding> findings;

    bool passed() const { return findings.empty(); }
};

DecouplingAuditReport audit_decoupling_proximity(const KiCadPcb& pcb,
                                                 const DecouplingAuditOptions& opt = {},
                                                 const KiCadDesignRules* rules = nullptr);

// ---------------------------------------------------------------------------
// 4. Deterministic schema_version = 1 JSON report serializer
// ---------------------------------------------------------------------------

std::string format_teardrop_and_pi_report_json(const TeardropPlanResult* teardrops,
                                               const FabDrillAuditReport* fab_drills,
                                               const DecouplingAuditReport* decoupling,
                                               std::string_view board_name = {});

}  // namespace kr
