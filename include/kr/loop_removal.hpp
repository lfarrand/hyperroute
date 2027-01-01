// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/pns_shove.hpp"

namespace kr {

// Keep the complete net if the design assigns a ring role to it.
bool keep_loop(const Board& board, int net);

// The layout contains only the old copper. Supply one new polyline or arc.
// Return old object IDs only. An empty list means keep all the old copper.
// Check clearance on the complete edit before you publish it.
std::vector<PnsId> redundant_path(const PnsLayout& layout, int net, const NetRoute& added,
                                  bool keep_loop_attribute = false);

}  // namespace kr
