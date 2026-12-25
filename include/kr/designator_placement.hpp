// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic post-placement reference designator placement (plan item 337).
//
// Conventions:
//  * Coordinates and lengths are in micrometres (um) in KiCad's native board frame
//    (+X right, +Y down).
//  * Angles are in degrees (KiCad board-frame convention: CCW on screen, +X -> -Y).
//  * Lossless write-back patches only the (at ...) sub-expression of moved visible,
//    unlocked silkscreen reference designators. Text size, stroke thickness, font,
//    justification, locked designators, hidden designators, and unmoved parts stay
//    verbatim.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/placement_io.hpp"

namespace kr {

struct DesignatorPlacementOptions {
    bool enabled = true;
    // Allow a second vertical reading direction (90 deg on F.SilkS; 270 deg on B.SilkS,
    // or 90 deg on B.SilkS when existing unmoved B.SilkS text already uses 90 deg).
    bool allow_vertical = true;
    // Clearances from text bounding box to obstacles (um).
    double pad_mask_clearance_um = 150.0;
    double silk_clearance_um = 80.0;
    double hole_clearance_um = 200.0;
    double edge_clearance_um = 250.0;
    double body_clearance_um = 25.0;
    // Maximum envelope-to-envelope gap between unplaced parts in one dense group (um).
    double dense_group_gap_um = 3000.0;
};

struct DesignatorPlacementEntry {
    std::string ref;
    std::string uuid;
    std::string layer;      // "F.SilkS", "B.SilkS", or original layer
    std::string status;     // "placed", "kept", "unplaced", "locked", "hidden", "not_silkscreen"
    Vec2 old_pos_um;
    double old_angle_deg = 0.0;
    Vec2 new_pos_um;
    double new_angle_deg = 0.0;
    int candidate_index = -1;
    std::string reason;
};

struct DesignatorDenseGroup {
    std::string layer;      // "F.SilkS" or "B.SilkS"
    std::vector<std::string> refs;
    Box bbox_um;
    std::string suggestion;
};

struct DesignatorPlacementReport {
    bool enabled = true;
    int total_moved_parts = 0;
    int placed_count = 0;
    int kept_count = 0;
    int unplaced_count = 0;
    int locked_count = 0;
    int hidden_count = 0;
    int skipped_non_silk_count = 0;
    int hidden_under_body_before = 0;
    int hidden_under_body_after = 0;
    std::vector<DesignatorPlacementEntry> entries;
    std::vector<DesignatorPlacementEntry> unplaced;
    std::vector<DesignatorDenseGroup> dense_groups;

    std::string to_json() const;
};

struct DesignatorPlacementResult {
    bool ok = false;
    std::string pcb_text;
    DesignatorPlacementReport report;
    std::vector<std::string> errors;
};

// Place reference designators for footprints named in `moved_parts` on `pcb_text`
// (already updated with footprint moves). Returns the updated board text and report.
DesignatorPlacementResult place_reference_designators(
    std::string_view pcb_text,
    const std::vector<PlacementMove>& moved_parts,
    const DesignatorPlacementOptions& options = {});

}  // namespace kr
