// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Read-only assembly heat and screw-access placement audit (plan item 124).
//
// Checks three mechanical and assembly placement hazards without modifying any
// board object or file on disk:
//  1. solder-heat-near: small SMT parts placed closer than a configurable
//     edge-to-edge distance to heavy thermal-mass or solid-pour pads.
//  2. hole-covered: modules or daughterboards whose courtyard or body
//     overhangs a mechanical mounting hole on the mounting side, emitted
//     strictly as an assembly-sequence note (never a hard refusal).
//  3. hole-head-clear: stitching vias or non-hole-net copper features
//     intruding into a configurable screw-head clearance radius around a
//     mounting hole (scaled by recognized metric drill size when unset).
//  4. capacitor-stress (plan item 334): two-pad ceramic chip capacitors near
//     a break line (or board edge as a note when no panel profile is given),
//     screw hole, or connector. This is a stress risk, not a failure rate.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/assembler_gap_audit.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/panel.hpp"
#include "kr/placement_io.hpp"

namespace kr {

enum class AssemblyAuditClass {
    SolderHeatNear,
    HoleCovered,
    HoleHeadClear,
    CapacitorStress,
};

const char* assembly_audit_class_name(AssemblyAuditClass cls);

enum class AssemblyAuditSeverity {
    Warning,
    Note,
};

const char* assembly_audit_severity_name(AssemblyAuditSeverity sev);

struct AssemblyPlacementAuditOptions {
    bool enabled = true;

    // 1. solder-heat-near (default 2.7 mm; set <= 0 to disable).
    double solder_heat_near_mm = 2.7;
    double small_smt_max_span_mm = 4.0;
    double heavy_pad_min_area_mm2 = 4.0;

    // 2. hole-covered (strictly an assembly-sequence note, never a refusal).
    double mounting_hole_min_drill_mm = 2.0;
    double hole_covered_margin_mm = 0.0;
    double module_min_span_mm = 10.0;

    // 3. hole-head-clear (default 3.3 mm for M3; scales by M2/M2.5/M3/M4 drill
    //    diameter when hole_head_clear_mm is nullopt; set <= 0 to disable).
    std::optional<double> hole_head_clear_mm;
    double default_m3_head_clear_mm = 3.3;
    bool check_copper_features_in_head_clear = true;

    // 4. capacitor-stress (plan item 334; set cap_stress_mm <= 0 to disable).
    //    Knowles gives a 5 mm stress zone from a board edge or fixing point.
    //    cap_stress_angle_deg sets the minimum angle from parallel (0..90 deg);
    //    default is 45 deg (perpendicular parts only, per the 29-board Kill
    //    criterion where all angles flagged 48.07% > 25%); ignored for a
    //    cutting disc (Murata).
    double cap_stress_mm = 5.0;
    double cap_stress_angle_deg = 45.0;
    double cap_stress_min_size_mm = 0.0;

    // Item 333 is advisory. A missing profile omits the entire section.
    std::optional<AssemblerProfile> assembler_profile{};
};

struct AssemblyPlacementFinding {
    AssemblyAuditClass audit_class = AssemblyAuditClass::SolderHeatNear;
    AssemblyAuditSeverity severity = AssemblyAuditSeverity::Warning;
    bool refusal = false;  // Always false; hole-covered is strictly an assembly-sequence note.

    std::string feature_kind;  // e.g. "smt_part", "module_overhang", "stitching_via", "via", "copper_pad",
                               // "v_score", "tabs", "cutting_disc", "board_edge", "screw_hole", "connector"
    std::string primary_ref;   // Small SMT part, overhanging module, via label, copper part, or chip capacitor
    std::string primary_pad;   // Pad number when applicable
    std::string secondary_ref; // Heavy pad part, mounting hole, break line, or connector reference
    std::string secondary_pad; // Heavy pad number or mounting hole pad number
    std::string layer;         // Mounting/copper layer (e.g. "F.Cu", "B.Cu")
    std::string net_name;      // Relevant net name (heavy pad net or intruding via/pad net)
    std::string metric_size;   // For hole-head-clear: "M2", "M2.5", "M3", "M4", "M5+", "custom", "default"

    Vec2 primary_pos_um;
    Vec2 secondary_pos_um;

    // Exact measured distances in mm.
    //  * solder-heat-near: measured_mm = exact edge-to-edge distance in mm.
    //  * hole-covered:     measured_mm = exact overhang depth into/across hole in mm;
    //                      center_distance_mm = distance from hole center to part envelope (0 if covered).
    //  * hole-head-clear:  measured_mm = exact edge distance from hole center to via/feature rim in mm;
    //                      center_distance_mm = exact center-to-center distance in mm.
    //  * capacitor-stress: measured_mm = exact edge distance in mm from capacitor pads to stress feature;
    //                      center_distance_mm = distance in mm from capacitor center to closest feature point.
    double measured_mm = 0.0;
    std::optional<double> center_distance_mm;
    double threshold_mm = 0.0;

    // Mechanical flex stress details for capacitor-stress (null/empty for other classes).
    std::optional<double> angle_deg;
    std::optional<double> angle_limit_deg;
    std::optional<double> part_size_mm;
    std::string separation_method;
    std::string limit_source;
    bool direction_rule_applied = false;

    std::string reason;
};

struct AssemblyPlacementCounts {
    int solder_heat_near = 0;
    int hole_covered = 0;
    int hole_head_clear = 0;
    int capacitor_stress = 0;

    int total() const {
        return solder_heat_near + hole_covered + hole_head_clear + capacitor_stress;
    }
};

struct AssemblyPlacementAuditReport {
    bool enabled = true;
    bool read_only = true;
    AssemblyPlacementAuditOptions options;
    AssemblyPlacementCounts counts;
    int chip_capacitors_checked = 0;
    std::vector<AssemblyPlacementFinding> findings;
    AssemblerGapReport assembler_gaps{};
};

// Resolve the screw-head clearance radius (mm) for a mounting hole given its drill
// diameter (mm), footprint library ID, reference, and audit options.
double resolve_hole_head_clearance_mm(double drill_mm,
                                      std::string_view library_id,
                                      std::string_view reference,
                                      const AssemblyPlacementAuditOptions& options,
                                      std::string* out_metric_size = nullptr);

// Run the read-only assembly placement audit from a parsed KiCadPcb (extracting
// PlacementBoard internally). Never modifies pcb or any file on disk.
AssemblyPlacementAuditReport audit_assembly_placement(
    const KiCadPcb& pcb,
    const AssemblyPlacementAuditOptions& options = {},
    const PanelProfile* panel = nullptr);

// Overload accepting a pre-extracted PlacementBoard plus the source KiCadPcb
// (for zones and vias). Never modifies either input.
AssemblyPlacementAuditReport audit_assembly_placement(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const AssemblyPlacementAuditOptions& options = {},
    const PanelProfile* panel = nullptr);

// Deterministic, locale-independent JSON serialization with sorted keys.
std::string format_assembly_placement_audit_json(const AssemblyPlacementAuditReport& report);

}  // namespace kr
