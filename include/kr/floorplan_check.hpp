// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Read-only check of each rule of a floorplan file on a placed board (plan item 346).
//
// verify_placement_legality() answers "is the placement legal". This check answers "is each
// rule met". It does not use the lock or the origin of a part, so it gives the same result
// for a board from HyperRoute, from KiCad or from a different tool.

#include <string>

#include "kr/kicad_pcb.hpp"
#include "kr/placer.hpp"

namespace kr {

// Give each rule of `floorplan` one state, in the order of the file format. A rule that names
// an unknown part, a reference that two parts share, or an empty selector is NotChecked.
// `options` supplies the copper-to-edge distance and the default channel pitch.
FloorplanRuleReport check_floorplan_rules(const KiCadPcb& pcb, const FloorplanSpec& floorplan,
                                          const KiCadDesignRules* rules = nullptr,
                                          const PlacerOptions& options = {});

// Use the same part measurements for a placement before the KiCad file is available.
FloorplanRuleReport check_placer_part_rules(const PlacerBoard& board, const FloorplanSpec& floorplan);

// One line for each rule that is not met or has no check, and a last line with the counts.
std::string floorplan_rule_messages(const FloorplanRuleReport& report);

}  // namespace kr
