// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Dated fabricator capability profiles, hole-class clearance rules (PTH outer,
// PTH inner, NPTH outer/inner, PTH-to-hole, via-to-via, via-to-copper),
// process-option / surcharge classification separated from hard capability
// failures, and width-eroded physical Gerber connectivity (plan item 190).
//
// Conventions:
//  * All lengths and coordinates are in micrometres (um).
//  * Native KiCad board audits use KiCad board coordinates (+X right, +Y down).
//  * Gerber/drill audits use Gerber coordinates (+X right, +Y up).
//  * Eroded Gerber connectivity never consults expected net names or Gerber X2/X3
//    net labels (`%TO.N`) to join, split, or repair physical copper islands.
//  * Capability profiles carry an explicit effective date and disclaimer and are
//    never presented as a live vendor price quote.

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/via_protection.hpp"

namespace kr {

struct KiCadPcb;
struct GerberCopperIsland;
struct GerberReadResult;

enum class FabHoleClass {
    Pth,
    Via,
    Npth,
};

const char* fab_hole_class_name(FabHoleClass kind);

enum class FabFindingCode {
    BelowMinPlatedSlotLengthRatio,
    BelowMinPlatedSlotWidth,
    BelowMinPthAnnularRing,
    BelowMinSurfacePadWidth,
    BelowMinTrackWidth,
    BelowMinViaAnnularRing,
    BelowMinViaDrill,
    BelowMinViaPad,
    CopperSpacingViolation,
    CopperToBoardEdge,
    FilledCappedViaRequired,
    FragileSliverConnection,
    NpthToCopper,
    PthToCopperInner,
    PthToCopperOuter,
    PthToHole,
    SmallViaSurcharge,
    ViaToCopper,
    ViaToVia,
    CopperTouching,
};

const char* fab_finding_code_name(FabFindingCode code);

struct FabLimitSource {
    std::string limit;  // key in limits_um, or via_protection
    std::string page;
    std::string read_on;
    std::string conditions;
    bool confirmed = false;  // false for borrowed, conflicting or unverified values
};

// The values of the built-in profiles are in one table (kFabLimits in src/fab_profile_audit.cpp).
// Get a profile from lookup_fab_capability_profile(): a new object has no limit.
struct FabCapabilityProfile {
    std::string id;
    std::string source = "built-in";  // "built-in" or "user-supplied"
    std::string version;
    int outer_copper_oz = 0;          // nominal, zero for an unrestricted caller profile
    int expected_copper_layers = 0;   // >0 when user-supplied file restricts layer count
    std::string layer_scope;
    std::vector<FabLimitSource> sources;
    std::string effective_date;  // the date of the values
    std::string description;
    std::string price_disclaimer =
        "Dated reference capability profile only; not a live vendor price quote.";
    bool is_user_supplied() const { return source == "user-supplied"; }

    // Track width and copper spacing limits (um). The erosion radius is half the track width.
    double min_track_width_um = 0.0;
    double min_copper_spacing_um = 0.0;

    // Hole-class clearance limits from hole wall (um).
    double pth_to_copper_outer_um = 0.0;  // component PTH to foreign outer copper
    double pth_to_copper_inner_um = 0.0;  // component PTH to foreign inner copper
    double npth_to_copper_um = 0.0;       // NPTH to any copper (outer and inner pours)
    double pth_to_hole_um = 0.0;          // component PTH to any other hole wall
    double via_to_via_um = 0.0;           // via hole wall to via hole wall
    double via_to_copper_um = 0.0;        // via hole wall to foreign copper

    // Hard capability drill and annular-ring floors (um).
    double min_via_drill_um = 0.0;
    double min_via_pad_um = 0.0;
    double min_pth_annular_ring_um = 0.0;

    // Limits of the board file audit (plan item 329). A limit stays empty when the supplier gives no
    // value, and the audit then lists it in limits_not_checked.
    std::optional<double> min_via_annular_ring_um;
    std::optional<double> min_copper_to_routed_edge_um;
    std::optional<double> min_copper_to_vcut_edge_um;
    // Plated slot drill limits (plan item 399). Empty when the process gives no confirmed limit.
    std::optional<double> min_plated_slot_width_um;
    std::optional<double> min_plated_slot_length_ratio;
    // Limit names (as in limits_um) that have no confirmed supplier source. Findings for these limits
    // stay in hard_limit_findings, but do not force drc-failed with --fab-profile (plan item 373).
    std::set<std::string, std::less<>> unconfirmed_limits;
    bool limit_confirmed(std::string_view limit) const { return !unconfirmed_limits.contains(limit); }
    bool finding_confirmed(std::string_view code) const;
    // The ring and drill limits apply to boards with this number of copper layers or more. The sources of the
    // built-in profiles give no ring limit for 1 layer.
    int ring_and_drill_min_layers = 0;
    // A board without a layer list (0 layers) counts as a board that has the limits.
    bool has_ring_and_drill_limits(int copper_layers) const {
        return copper_layers == 0 || copper_layers >= ring_and_drill_min_layers;
    }

    // Process-option / surcharge triggers (um), reported separately from hard limits. A smaller drill costs more.
    // A drill from there to the maximum costs more when the pad is smaller than the minimum.
    double small_via_drill_surcharge_um = 0.0;
    double small_via_mid_drill_max_um = 0.0;
    double small_via_mid_pad_min_um = 0.0;

    // IPC-4761 via protection types that the profile offers (plan item 267). A plugged via needs
    // mask on the plugged face (type IV), and a filled via is always capped (type VII).
    std::vector<ViaProtectionType> via_protection_types = {ViaProtectionType::None, ViaProtectionType::I,
                                                           ViaProtectionType::IV, ViaProtectionType::VII};
    // Evidence for the list. When no dated supplier page confirms it, the audit reports
    // via_protection_not_confirmed for each via type that the list contains.
    bool via_protection_confirmed = true;
    std::string via_protection_source = "JLCPCB help page, 10 November 2026";
    // Only a profile with a dated limit requests the surface-pad check.
    std::optional<double> min_surface_pad_width_um;
    bool offers(ViaProtectionType type) const;
    // Only a filled and capped via can go in a soldered pad.
    bool permits_via_in_pad(const ViaProtection& resolved) const {
        return via_protection_type(resolved) == ViaProtectionType::VII && offers(ViaProtectionType::VII);
    }
};

// Built-in dated capability profiles.
FabCapabilityProfile standard_multilayer_fab_profile_2026();
FabCapabilityProfile standard_2layer_fab_profile_2026();
// Find a built-in profile by name. ASCII case is not important, and an empty name gives the multilayer profile.
std::optional<FabCapabilityProfile> lookup_fab_capability_profile(std::string_view id);
// Set the via protection list of a supplier profile, and the evidence for it, from profile.id.
// A supplier without a known source is not confirmed.
void set_supplier_via_protection(FabCapabilityProfile& profile);

// Result of parsing or loading a user-supplied fabrication limits JSON file (plan item 414).
struct FabLimitsFileResult {
    bool ok = false;
    FabCapabilityProfile profile;
    std::string error;
};

// Parse strict JSON with explicit units ("mm" or "um"). Reject unknown keys, duplicate keys,
// missing units, and non-finite or non-positive limits. Label the profile source = "user-supplied".
FabLimitsFileResult parse_fab_limits_json(std::string_view json_text, std::string_view display_name = {});
FabLimitsFileResult load_fab_limits_file(const std::string& path);

struct FabSliverFinding {
    std::string code = fab_finding_code_name(FabFindingCode::FragileSliverConnection);
    std::string layer;
    int layer_index = -1;
    double x_um = 0.0;
    double y_um = 0.0;
    double measured_width_um = 0.0;
    double min_track_width_um = 90.0;
    int nominal_island_id = -1;
    int nominal_group_id = -1;
    int eroded_group_a = -1;
    int eroded_group_b = -1;
    std::string message;
};

struct FabErodedIsland {
    int id = -1;
    int nominal_island_id = -1;
    int eroded_group_id = -1;
    int layer_index = -1;
    std::string layer_name;
    std::vector<Vec2> outer_um;
    std::vector<std::vector<Vec2>> holes_um;
    double area_um2 = 0.0;
    Box bbox_um;
};

struct FabErodedGroup {
    int id = -1;
    std::vector<int> eroded_island_ids;
    std::vector<int> nominal_island_ids;
    std::vector<int> hole_indices;
    std::vector<int> layer_indices;
    double total_area_um2 = 0.0;
    Box bbox_um;
};

struct FabErodedConnectivityReport {
    double min_track_width_um = 90.0;
    double erosion_radius_um = 45.0;
    std::vector<FabErodedIsland> eroded_islands;
    std::vector<FabErodedGroup> eroded_groups;
    std::vector<FabSliverFinding> sliver_findings;
    std::int64_t width_check_squares = 0;  // the work of the width check, not in the JSON report

    bool passed() const { return sliver_findings.empty(); }
};

struct FabLimitFinding {
    std::string code;
    std::string category = "hard_limit";
    std::string layer;
    double x_um = 0.0;
    double y_um = 0.0;
    double measured_um = 0.0;
    double limit_um = 0.0;
    std::string hole_class;
    std::string subject;
    std::string other;
    std::string message;
};

struct FabSurchargeFinding {
    std::string code;
    std::string category = "process_surcharge";
    std::string process_option;
    std::string layer;
    double x_um = 0.0;
    double y_um = 0.0;
    double drill_um = 0.0;
    double pad_um = 0.0;
    bool declared_in_board = false;
    std::string subject;
    std::string overlap_target;
    std::string message;
};

struct FabViaProtectionFinding {
    std::string code;
    std::string type;  // via_protection_label() of the via
    double x_um = 0.0;  // the first via, when the finding is for more than one
    double y_um = 0.0;
    std::string subject;
    std::string overlap_target;
    std::string message;
};

// A limit that the audit did not compare with the board, or not with each object.
struct FabLimitGap {
    std::string limit;     // name in limits_um
    bool partial = false;  // true: the audit checked the other objects
    int count = 0;         // objects that the audit did not check
    std::string reason;
};

// Status of one plated slot limit under the selected profile (plan item 399).
struct FabPlatedSlotLimitStatus {
    std::string limit;
    std::string status;  // "confirmed", "unconfirmed", "conflicting", or "missing"
    std::optional<double> value;
    std::string page;
    std::string read_on;
    std::string conditions;
};

// Assessment of one straight plated slot from a drill file (plan item 399).
struct FabPlatedSlotRecord {
    std::string file;
    int tool_id = 0;
    Vec2 start_um{};
    Vec2 end_um{};
    Vec2 center_um{};
    double width_um = 0.0;
    double travel_um = 0.0;
    double overall_length_um = 0.0;
    double length_to_width_ratio = 0.0;
    std::optional<double> min_width_um;
    std::optional<double> min_length_ratio;
    std::optional<double> min_overall_length_um;
    bool width_breached = false;
    bool width_confirmed = false;
    bool ratio_breached = false;
    bool ratio_confirmed = false;
    std::string width_source;
    std::string ratio_source;
};

// Drill cut that the plated slot check cannot assess (unknown plating or compound path).
struct FabPlatedSlotUnassessed {
    std::string file;
    int tool_id = 0;
    Vec2 start_um{};
    Vec2 end_um{};
    Vec2 center_um{};
    double width_um = 0.0;
    std::string plating;
    std::string cut_kind;
    int move_count = 0;
    bool has_arc = false;
    std::string reason;
    std::string message;
};

struct FabPlatedSlotAudit {
    int straight_plated_checked = 0;
    int excluded_round_holes = 0;
    int excluded_unplated_slots = 0;
    int unassessed_count = 0;
    int breach_count = 0;
    int confirmed_breach_count = 0;
    std::vector<FabPlatedSlotLimitStatus> limit_statuses;
    std::vector<FabPlatedSlotRecord> assessed_slots;
    std::vector<FabPlatedSlotUnassessed> unassessed_slots;
};

struct FabProfileAuditReport {
    FabCapabilityProfile profile;
    int pth_holes_checked = 0;
    int via_holes_checked = 0;
    int npth_holes_checked = 0;
    int track_widths_checked = 0;
    int spacing_objects_checked = 0;
    int board_edges_checked = 0;
    std::vector<FabLimitGap> limits_not_checked;
    std::vector<FabLimitFinding> hard_limit_findings;
    std::vector<FabSurchargeFinding> surcharge_findings;
    // Gerber and drill files carry no protection type, so their audit leaves this false.
    bool via_protection_checked = false;
    std::vector<FabViaProtectionFinding> via_protection_findings;
    std::optional<FabErodedConnectivityReport> eroded_connectivity;
    std::optional<FabPlatedSlotAudit> plated_slots;

    // The audit skips only the values whose conditions disagree with the board.
    bool layer_mismatch = false;
    bool copper_mismatch = false;
    bool drill_mismatch = false;
    bool copper_assumed = true;  // no complete stackup in a board or a Gerber package
    // Native comparisons for which the reference value cannot verify the selected service.
    std::vector<std::string> unverified_board_limits;
    bool condition_mismatch() const { return layer_mismatch || copper_mismatch || drill_mismatch; }
    bool hard_limits_passed() const {
        return !condition_mismatch() && unverified_board_limits.empty() && hard_limit_findings.empty();
    }
    // Confirmed hard-limit findings that change the verdict with --fab-profile (plan item 373).
    int board_limit_failures() const;
    // Limits that the audit did not compare with any object.
    int unchecked_limits() const;
    // Sorted list of standard geometric limits omitted, unconfirmed, or unchecked (plan item 414).
    std::vector<std::string> unchecked_limit_names() const;
    bool has_surcharges() const { return !surcharge_findings.empty(); }
};

// Re-evaluate physical Gerber/drill connectivity after eroding dark copper islands
// by 0.5 * min_track_width_um. Never consults net labels to merge islands.
FabErodedConnectivityReport evaluate_gerber_eroded_connectivity(
    const GerberReadResult& res,
    double min_track_width_um = 90.0);

// Evaluate hole-class fabrication clearances, hard drill/annular limits, and
// process-option / surcharge requirements on a native KiCad board. Compare track width,
// copper spacing, via ring and edge distance with the exact copper shapes.
FabProfileAuditReport audit_board_fab_profile(const KiCadPcb& pcb);
FabProfileAuditReport audit_board_fab_profile(const KiCadPcb& pcb, const FabCapabilityProfile& profile);

// Evaluate width-eroded connectivity, hole-class clearances, copper spacing,
// hard drill limits, and process-option / surcharge flags on a Gerber/drill package.
// An omitted profile retains the reference limits. An explicit one must match the job.
FabProfileAuditReport audit_gerber_fab_profile(const GerberReadResult& res);
FabProfileAuditReport audit_gerber_fab_profile(const GerberReadResult& res, const FabCapabilityProfile& profile);

// Deterministic, locale-independent JSON serialization of FabProfileAuditReport.
std::string format_fab_profile_audit_json(const FabProfileAuditReport& report);

namespace detail {

void describe_fab_profile(FabCapabilityProfile& profile);
void check_fab_conditions(const KiCadPcb& pcb, FabProfileAuditReport& report);
std::string gerber_profile_layer_mismatch(const GerberReadResult& res, const FabCapabilityProfile& profile);

// Distance from each point to the nearest edge of the island, from the edge index of the
// eroded connectivity check.
std::vector<double> island_edge_distances(const GerberCopperIsland& island, const std::vector<Vec2>& points);

}  // namespace detail

}  // namespace kr
