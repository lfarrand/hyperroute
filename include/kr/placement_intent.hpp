// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Placement intent that the designer states (plan items 102 and 346). The board
// audit measures it. The `intent` object of a floorplan file supplies it.

#include <string>
#include <utility>
#include <vector>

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

struct PlacementIntent {
    std::vector<HotLoopIntent> hot_loops{};
    std::vector<ChainIntent> chains{};
    std::vector<std::pair<std::string, double>> crystal_min_edge_mm{};
    std::vector<std::pair<std::string, double>> radio_max_edge_mm{};
    std::vector<BlockIntent> blocks{};

    bool empty() const {
        return hot_loops.empty() && chains.empty() && crystal_min_edge_mm.empty() &&
               radio_max_edge_mm.empty() && blocks.empty();
    }
};

}  // namespace kr
