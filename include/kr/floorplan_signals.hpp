// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct PlacementBoard;
struct InferBoard;
struct RegionInferReport;

struct FloorplanPinGroup {
    std::size_t part_index = 0;
    std::string part;
    std::vector<std::string> pins;
    Vec2 mark_um;  // Mean pad position in the input board frame (Y down).
    std::string package_side;  // Empty if there is no single side.
    std::optional<double> angle_deg;
};

struct FloorplanBus {
    std::array<FloorplanPinGroup, 2> ends;
    std::vector<std::string> nets;
    int crossings = 0;
    double width_um = 0;
};

struct FloorplanSignals {
    std::vector<FloorplanBus> buses;
    std::string to_json() const;
};

FloorplanSignals floorplan_signals(const PlacementBoard& placement, const InferBoard& board,
                                   const RegionInferReport* regions);

}  // namespace kr
