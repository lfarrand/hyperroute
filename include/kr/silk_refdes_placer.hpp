// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <set>
#include <string>
#include <vector>

namespace kr {

struct SilkRefdesOptions {
    double preferred_height_mm = 1.0;
    double min_height_mm = 0.8;
    double min_stroke_mm = 0.15;
    double compact_below_mm = 1.0;
    double compact_width_scale = 1.125;
    double min_ink_gap_mm = 0.05;
    double mask_clearance_mm = 0.15;
    double hole_clearance_mm = 0.2;
    double edge_clearance_mm = 0.25;
    double silk_clearance_mm = 0.15;
    double courtyard_gap_mm = 0.2;
    bool allow_vertical = true;
    // Pin existing board poses by reference or footprint UUID. Locks always win.
    std::set<std::string> manual_overrides;
};

struct SilkRefdesPlacement {
    std::string ref, uuid, layer;
    bool manual_override = false;
    Vec2 anchor_um;  // Board coordinates, Y down. Angles are board angles.
    double angle_deg = 0;
    double height_mm = 0, width_mm = 0, stroke_mm = 0;
    Box bounds_um;  // Stroke-inclusive reservation in board coordinates.
    std::vector<std::string> manual_violations;
    std::string demoted_to_fab_reason;
};

class SilkRefdesPlacer {
public:
    // Opt-in. Patch visible silk references only and reparse before committing.
    // Manual violations block a clean legend but never move a pinned reference.
    // Throws on invalid settings, missing outline or unmeasurable geometry,
    // leaving pcb unchanged. Results are in reservation order.
    [[nodiscard]] static std::vector<SilkRefdesPlacement> apply(
        KiCadPcb& pcb, const SilkRefdesOptions& options = {});
};

}  // namespace kr
