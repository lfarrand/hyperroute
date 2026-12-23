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

#include <optional>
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
    BelowMinPthAnnularRing,
    BelowMinViaDrill,
    BelowMinViaPad,
    CopperSpacingViolation,
    FilledCappedViaRequired,
    FragileSliverConnection,
    NpthToCopper,
    PthToCopperInner,
    PthToCopperOuter,
    PthToHole,
    SmallViaSurcharge,
    ViaToCopper,
    ViaToVia,
};

const char* fab_finding_code_name(FabFindingCode code);

struct FabCapabilityProfile {
    std::string id = "2026-standard-multilayer";
    std::string effective_date = "2026-12-16";
    std::string description =
        "Standard multilayer rigid PCB reference profile (dated reference, not a live vendor quote)";
    std::string price_disclaimer =
        "Dated reference capability profile only; not a live vendor price quote.";

    // Track width and copper spacing limits (um).
    double min_track_width_um = 90.0;      // 0.09 mm (erosion radius = 0.5 * 90 = 45 um)
    double min_copper_spacing_um = 90.0;   // 0.09 mm copper-to-copper spacing

    // Hole-class clearance limits from hole wall (um).
    double pth_to_copper_outer_um = 280.0; // 0.28 mm component PTH hole wall to foreign outer copper
    double pth_to_copper_inner_um = 300.0; // 0.30 mm component PTH hole wall to foreign inner copper
    double npth_to_copper_um = 200.0;      // 0.20 mm NPTH hole wall to any copper (outer and inner pours)
    double pth_to_hole_um = 450.0;         // 0.45 mm component PTH hole wall to any other hole wall
    double via_to_via_um = 200.0;          // 0.20 mm via hole wall to via hole wall
    double via_to_copper_um = 200.0;       // 0.20 mm via hole wall to foreign copper

    // Hard capability drill and annular-ring floors (um).
    double min_via_drill_um = 150.0;       // 0.15 mm hard floor
    double min_via_pad_um = 250.0;         // 0.25 mm hard floor
    double min_pth_annular_ring_um = 150.0; // 0.15 mm hard floor

    // Process-option / surcharge triggers (um), reported separately from hard limits.
    double small_via_drill_surcharge_um = 200.0; // < 0.20 mm via drill triggers small_via_surcharge
    double small_via_mid_drill_max_um = 250.0;   // 0.20..0.25 mm drill with pad < 0.45 mm triggers surcharge
    double small_via_mid_pad_min_um = 450.0;

    // IPC-4761 via protection types that the profile offers (plan item 267). A plugged via needs
    // mask on the plugged face (type IV), and a filled via is always capped (type VII).
    std::vector<ViaProtectionType> via_protection_types = {ViaProtectionType::None, ViaProtectionType::I,
                                                           ViaProtectionType::IV, ViaProtectionType::VII};
    // Evidence for the list. When no dated supplier page confirms it, the audit reports
    // via_protection_not_confirmed for each via type that the list contains.
    bool via_protection_confirmed = true;
    std::string via_protection_source = "JLCPCB help page, 10 November 2026";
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

struct FabProfileAuditReport {
    FabCapabilityProfile profile;
    int pth_holes_checked = 0;
    int via_holes_checked = 0;
    int npth_holes_checked = 0;
    std::vector<FabLimitFinding> hard_limit_findings;
    std::vector<FabSurchargeFinding> surcharge_findings;
    // Gerber and drill files carry no protection type, so their audit leaves this false.
    bool via_protection_checked = false;
    std::vector<FabViaProtectionFinding> via_protection_findings;
    std::optional<FabErodedConnectivityReport> eroded_connectivity;

    bool hard_limits_passed() const { return hard_limit_findings.empty(); }
    bool has_surcharges() const { return !surcharge_findings.empty(); }
};

// Re-evaluate physical Gerber/drill connectivity after eroding dark copper islands
// by 0.5 * min_track_width_um. Never consults net labels to merge islands.
FabErodedConnectivityReport evaluate_gerber_eroded_connectivity(
    const GerberReadResult& res,
    double min_track_width_um = 90.0);

// Evaluate hole-class fabrication clearances, hard drill/annular limits, and
// process-option / surcharge requirements on a native KiCad board.
FabProfileAuditReport audit_board_fab_profile(
    const KiCadPcb& pcb,
    const FabCapabilityProfile& profile = standard_multilayer_fab_profile_2026());

// Evaluate width-eroded connectivity, hole-class clearances, copper spacing,
// hard drill limits, and process-option / surcharge flags on a Gerber/drill package.
FabProfileAuditReport audit_gerber_fab_profile(
    const GerberReadResult& res,
    const FabCapabilityProfile& profile = standard_multilayer_fab_profile_2026());

// Deterministic, locale-independent JSON serialization of FabProfileAuditReport.
std::string format_fab_profile_audit_json(const FabProfileAuditReport& report);

namespace detail {

// Distance from each point to the nearest edge of the island, from the edge index of the
// eroded connectivity check.
std::vector<double> island_edge_distances(const GerberCopperIsland& island, const std::vector<Vec2>& points);

}  // namespace detail

}  // namespace kr
