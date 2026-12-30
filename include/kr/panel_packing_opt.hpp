// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

// All geometry here is in mm, Y down. Keepout rectangles include the shop's
// clear area. The stock size includes the four rails.
struct PackingSheet {
    double width_mm = 400, height_mm = 500;
    double material_cost = 30;
    std::vector<Box> fiducials_mm, tooling_holes_mm;
};

struct PackingDesign {
    std::string stack;              // Shared stack/layer/setup identifier.
    std::vector<Vec2> outline_mm;   // Simple polygon, closed implicitly.
    std::vector<Box> overhangs_mm;  // In the same frame as the outline.
    int per_kit = 1;
    bool grain_lock = false;                       // 0 or 180 degrees relative to the weave angle.
    bool pick_and_place_orientation_lock = false;  // No quarter turns.
};

enum class PackingCut { Tabs, Score, Either };

struct PackingOrder {
    std::vector<PackingDesign> designs;
    std::vector<PackingSheet> sheets;
    PackingCut cut = PackingCut::Either;
    int kits = 1;
    int yield_per_mille = 1000;
    int x_outs_per_sheet = 0;  // Each spoiled board can lose one whole kit.
    double rail_width_mm = 8, minimum_rail_mm = 5;
    double cutter_mm = 2, minimum_web_mm = 1;
    double tab_width_mm = 4, max_tab_pitch_mm = 50;
    double balance_limit = 0.15;  // Maximum centroid offset / span on each axis.
    int weave_angle_deg = 0;      // 0 or 10, applied to the whole orientation set.
    double setup_cost = 0, routing_cost_per_mm = 0, score_cost_per_mm = 0;
    double grid_mm = 1;               // Additional lattice search from the usable upper left.
    std::size_t trial_limit = 20000;  // Per stock and separation method.
};

struct PackingPlacement {
    std::size_t design = 0;
    Vec2 origin_mm;        // Upper left of rotated outline bounds, excluding overhangs.
    int rotation_deg = 0;  // Counterclockwise, including the weave angle.
};

struct PackingCopies {
    int per_sheet = 0;
    std::int64_t usable = 0, surplus = 0;  // Order totals in complete kits.
};

struct PackingLayout {
    std::size_t sheet = 0;
    PackingCut cut = PackingCut::Tabs;
    std::vector<PackingPlacement> placements;
    std::vector<double> scores_x_mm, scores_y_mm;  // Full sheet, sorted and unique.
    std::vector<Vec2> tabs_mm;                     // Bridge centres along the outlines.
    std::vector<PackingCopies> copies;             // In input design order.
    Vec2 centroid_mm;
    int kits_per_sheet = 0;
    std::int64_t sheets_required = 0, usable_kits = 0, surplus_kits = 0;
    double utilization_percent = 0, scrap_mm2_per_sheet = 0;
    double material_cost = 0, processing_cost = 0, setup_cost = 0, unit_cost = 0;
};

struct PackingReport {
    std::optional<PackingLayout> naive_grid;
    std::vector<PackingLayout> pareto;
    std::size_t trials = 0;
    bool search_limited = false;
};

class PanelPackingOptimizer {
  public:
    static std::vector<PackingSheet> catalog();
    // Invalid order data throws std::invalid_argument. No feasible candidate
    // gives an empty frontier. No claim of continuous global optimality.
    static PackingReport optimize(const PackingOrder& order);
    // Rebuild the geometry and cut plan from the transforms. Also checks any
    // supplied score lines and bridge centres against the canonical plan.
    static bool legal(const PackingOrder& order, const PackingLayout& layout);
    static std::string json(const PackingReport& report);
    static std::string svg(const PackingOrder& order, const PackingLayout& layout);
};

}  // namespace kr
