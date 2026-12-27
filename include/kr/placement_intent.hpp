// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Placement intent that the designer states (plan items 102, 346 and 464). The board
// audit measures it. The `intent` object of a floorplan file supplies it.

#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct LoopContact {
    std::string reference{};
    std::string net{};
};

struct HotLoopIntent {
    std::string name{};
    std::vector<LoopContact> contacts{};  // Pad centres in current path order.
    double max_area_mm2 = -1;  // A missing limit skips the check.
};

struct ChainIntent {
    std::string name{};
    std::vector<std::string> references{};  // Source, intermediate parts, load.
    double max_detour_ratio = -1;
};

struct BlockIntent {
    std::string name{};
    std::vector<std::string> members{};
    std::vector<std::string> foreign_parts{};
};

struct RowSlot {
    std::string reference{};  // Exactly one of reference and vacancy has a name.
    std::string vacancy{};
};

struct RowIntent {
    std::string name{};
    Vec2 origin_mm{};  // Slot zero in KiCad board coordinates, Y down.
    double axis_deg = 0;  // Clockwise from +X.
    std::string datum{};  // center, min_edge or max_edge along the positive normal.
    double pitch_mm = 0;
    double tolerance_mm = 0;
    std::vector<RowSlot> slots{};

    std::string problem() const;
    Vec2 axis() const { return rotate({1, 0}, axis_deg); }
    Vec2 target_um(std::size_t slot) const {
        return (origin_mm + axis() * (pitch_mm * static_cast<double>(slot))) * 1000;
    }
};

struct KiCadPcb;

struct RowDeviation {
    std::size_t row, slot;
    std::string check;
    std::optional<double> measured_mm;
    std::string problem;
    bool within(double tolerance_mm) const {
        return measured_mm && std::abs(*measured_mm) <= tolerance_mm + kZeroGap / 1000;
    }
};

// Item 464. Two signed measurements per occupied slot, in declaration order.
std::vector<RowDeviation> measure_placement_rows(const KiCadPcb& pcb,
                                               const std::vector<RowIntent>& rows);

struct PlacementIntent {
    std::vector<HotLoopIntent> hot_loops{};
    std::vector<ChainIntent> chains{};
    std::vector<std::pair<std::string, double>> crystal_min_edge_mm{};
    std::vector<std::pair<std::string, double>> radio_max_edge_mm{};
    std::vector<BlockIntent> blocks{};
    std::vector<RowIntent> rows{};

    bool empty() const {
        return hot_loops.empty() && chains.empty() && crystal_min_edge_mm.empty() &&
               radio_max_edge_mm.empty() && blocks.empty() && rows.empty();
    }
};

}  // namespace kr
