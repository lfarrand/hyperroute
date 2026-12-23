// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Give each decoupling capacitor one supply pin of one IC (plan item 328).
// The placer reads the result from FloorplanSpec::decoupling.
#pragma once

#include <vector>

#include "kr/placer.hpp"
#include "kr/region_infer.hpp"
#include "kr/sense_tap.hpp"

namespace kr {

// The order of the assignment is: a rule of the user, a fixed capacitor at a fixed IC, the small
// capacitors (the smallest value first), the bulk capacitors. Each pin gets a capacitor
// before a pin gets a second one. A floorplan part rule with `attach_to_part` or a bypass
// loop gives the pin of a capacitor, and `max_distance_mm` replaces the inferred limit.
//
// `board` must have `locked` set on each fixed part. The function reads the position of a
// fixed part only. `escape_um` is the space that a fine-pitch IC keeps for its escape vias.
DecouplingPlan assign_decoupling_capacitors(const PlacerBoard& board, const DecouplingFacts& facts,
                                            const FloorplanSpec& user,
                                            const std::vector<DecouplingLoopSpec>& loops,
                                            double escape_um);

}  // namespace kr
