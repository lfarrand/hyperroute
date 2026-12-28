// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct KiCadPcb;
struct PlacementBoard;
struct PlacerPart;
enum class PlacerSide;

struct HeightArea {
    Box box_um;  // Placer coordinates. The positive Y direction is up.
    PlacerSide side;
    double max_mm;
};

struct HeightPlan {
    std::vector<HeightArea> areas;
    std::map<std::string, double> parts_mm;  // Manufacturer part number.
    std::map<std::string, double> model_top_mm;  // Upper Z of each local model box.
};

struct PartHeight {
    std::optional<double> mm;
    std::string source = "unknown";
};

struct PartHeights {
    std::vector<HeightArea> areas;
    // Use the index in PlacementBoard::parts, also PlacerPart::source_order.
    std::vector<PartHeight> parts;
    const PartHeight& at(const PlacerPart& part) const;
};

// Throw std::invalid_argument for a bad plan. An empty object requests a list of heights.
HeightPlan parse_height_plan(std::string_view text);
PartHeights resolve_part_heights(const KiCadPcb& pcb, const PlacementBoard& board, const HeightPlan& plan);
bool height_area_applies(const PlacerPart& part, const HeightArea& area);
bool height_pose_allowed(const PlacerPart& part, const PartHeights& heights);

}  // namespace kr
