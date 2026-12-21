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

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/placement_io.hpp"

namespace kr {

enum class AssemblyAuditClass {
    SolderHeatNear,
    HoleCovered,
    HoleHeadClear,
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
};

struct AssemblyPlacementFinding {
    AssemblyAuditClass audit_class = AssemblyAuditClass::SolderHeatNear;
    AssemblyAuditSeverity severity = AssemblyAuditSeverity::Warning;
    bool refusal = false;  // Always false; hole-covered is strictly an assembly-sequence note.

    std::string feature_kind;  // e.g. "smt_part", "module_overhang", "stitching_via", "via", "copper_pad"
    std::string primary_ref;   // Small SMT part, overhanging module, via label, or copper part
    std::string primary_pad;   // Pad number when applicable
    std::string secondary_ref; // Heavy thermal-mass part or mounting hole footprint reference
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
    double measured_mm = 0.0;
    std::optional<double> center_distance_mm;
    double threshold_mm = 0.0;

    std::string reason;
};

struct AssemblyPlacementCounts {
    int solder_heat_near = 0;
    int hole_covered = 0;
    int hole_head_clear = 0;

    int total() const { return solder_heat_near + hole_covered + hole_head_clear; }
};

struct AssemblyPlacementAuditReport {
    bool enabled = true;
    bool read_only = true;
    AssemblyPlacementAuditOptions options;
    AssemblyPlacementCounts counts;
    std::vector<AssemblyPlacementFinding> findings;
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
    const AssemblyPlacementAuditOptions& options = {});

// Overload accepting a pre-extracted PlacementBoard plus the source KiCadPcb
// (for zones and vias). Never modifies either input.
AssemblyPlacementAuditReport audit_assembly_placement(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const AssemblyPlacementAuditOptions& options = {});

// Deterministic, locale-independent JSON serialization with sorted keys.
std::string format_assembly_placement_audit_json(const AssemblyPlacementAuditReport& report);

}  // namespace kr
