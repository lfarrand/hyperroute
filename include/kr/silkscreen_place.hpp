// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once
// Automatic readable silkscreen and reference-designator placement optimizer
// with objective legibility score gate (Wave 95 Plan Item 1111).
//
// Conventions:
//  * Board coordinates are in micrometres (um) in KiCad's native board frame
//    (+X right, +Y down); user-facing limits and report distances are in mm.
//  * Angles are in degrees (KiCad board-frame convention: CCW on screen).
//  * Zero copper mutations invariant: ONLY unlocked, visible silkscreen
//    `fp_text reference` / `property "Reference"` positions, rotations, and
//    font effects may be modified. Every track, arc, via, pad, zone, net,
//    courtyard, board edge, and pin-1 / polarity marking remains byte-identical.
//  * Strictly deterministic across runs and thread counts (`1t == 4t`
//    byte-identical output, `-ffp-contract=off`).

#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct SilkscreenPlaceOptions {
    // Preferred and fab-tier minimum text sizing limits (mm).
    double preferred_height_mm = 1.0;
    double min_height_mm = 0.8;
    double min_width_mm = 0.8;
    double min_stroke_mm = 0.15;
    double min_ink_gap_mm = 0.05;

    // Clearances from stroke-inclusive text bounds to obstacles (mm).
    double mask_clearance_mm = 0.15;
    double hole_clearance_mm = 0.20;
    double edge_clearance_mm = 0.25;
    double silk_clearance_mm = 0.15;
    double courtyard_gap_mm = 0.15;

    // Orientation, font shrink, and search controls.
    bool allow_vertical = true;
    bool allow_shrink = true;
    double max_search_radius_mm = 12.0;

    // Thread count for deterministic parallel candidate scoring (1t == 4t).
    int threads = 1;

    // Legibility score gate threshold (% of visible silkscreen RefDes).
    double min_readable_pct = 95.0;
};

struct SilkscreenScoreMetrics {
    int total_count = 0;
    int readable_count = 0;
    double readable_pct = 100.0;
    int clipped_count = 0;
    int overlap_count = 0;
    int outside_board_count = 0;
    int under_body_count = 0;
    int non_upright_count = 0;
    int undersized_count = 0;
    double max_centroid_distance_mm = 0.0;
    double mean_centroid_distance_mm = 0.0;
};

struct SilkscreenRefEntry {
    std::string ref;
    std::string uuid;
    std::string layer;  // "F.SilkS" or "B.SilkS"
    bool locked = false;
    bool moved = false;
    bool rotated = false;
    bool shrunk = false;
    bool readable_before = false;
    bool readable_after = false;
    Vec2 before_anchor_um;
    double before_angle_deg = 0.0;
    double before_height_mm = 0.0;
    double before_width_mm = 0.0;
    double before_stroke_mm = 0.0;
    Vec2 after_anchor_um;
    double after_angle_deg = 0.0;
    double after_height_mm = 0.0;
    double after_width_mm = 0.0;
    double after_stroke_mm = 0.0;
    double centroid_distance_mm = 0.0;
    std::vector<std::string> issues_before;
    std::vector<std::string> issues_after;
};

struct SilkscreenPlaceReport {
    int schema_version = 1;
    SilkscreenScoreMetrics before;
    SilkscreenScoreMetrics after;
    int moved_count = 0;
    int rotated_count = 0;
    int shrunk_count = 0;
    int locked_count = 0;
    int hidden_skipped_count = 0;
    int non_silk_skipped_count = 0;
    int pin1_markers_protected = 0;
    bool zero_copper_mutations = true;
    bool gate_passed = true;
    double min_readable_pct = 95.0;
    std::vector<SilkscreenRefEntry> entries;

    std::string to_json() const;
    std::string to_text_summary() const;
};

struct SilkscreenPlaceResult {
    bool ok = false;
    KiCadPcb pcb;
    std::string pcb_text;
    SilkscreenPlaceReport report;
    std::vector<std::string> errors;
};

// Optimize visible, unlocked silkscreen reference designators on `pcb` and
// evaluate before/after Readable Part Names legibility metrics.
[[nodiscard]] SilkscreenPlaceResult optimize_silkscreen_placement(
    const KiCadPcb& pcb,
    const SilkscreenPlaceOptions& options = {});

// Convenience overload parsing raw `.kicad_pcb` text.
[[nodiscard]] SilkscreenPlaceResult optimize_silkscreen_placement(
    std::string_view pcb_text,
    const SilkscreenPlaceOptions& options = {});

// Score silkscreen RefDes legibility on `pcb` without modifying the board.
[[nodiscard]] SilkscreenScoreMetrics evaluate_silkscreen_legibility(
    const KiCadPcb& pcb,
    const SilkscreenPlaceOptions& options = {});

// Verify that `after` contains zero mutations to any copper (tracks, arcs,
// vias, zones, pads, nets), footprint poses, or non-RefDes silkscreen
// graphics/polarity markers compared to `before`.
[[nodiscard]] bool verify_zero_copper_and_polarity_mutations(
    const KiCadPcb& before,
    const KiCadPcb& after,
    std::string* reason = nullptr);

}  // namespace kr
