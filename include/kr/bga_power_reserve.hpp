// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <vector>

#include "kr/board.hpp"

namespace kr {

struct RouterOptions;

struct BgaPowerPad {
    int pad;      // Board::pads
    int layer;
    double pitch_um;
};

// Inspect regular surface arrays from the inner rings out. The plane net ID,
// not the spelling of a supply name, identifies a pad. No copper changes here.
// Set RouterOptions::bga_power_reserve to use these pads in route_board().
std::vector<BgaPowerPad> bga_power_pads(const Board& board, const RouterOptions& opt);

}  // namespace kr
