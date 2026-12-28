// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/placer.hpp"

namespace kr {

enum class SideRelationKind { Same, Opposite, UnderIc };

struct SideRelation {
    std::string id, ref, target;
    SideRelationKind kind;
};

struct SidePin {
    std::string id, ref;
    PlacerSide side;
};

struct SideZone {
    std::string id;
    PlacerSide side;
    Box rect_um;
    std::optional<double> max_height_um;  // No limit value means a keepout.
};

struct TwoSidedRules {
    std::vector<SideRelation> relations;
    std::vector<SidePin> fixed;
    std::vector<SideZone> zones;
    std::map<std::string, double> heights_um;
    double second_pass_cost_um = 0;
};

// Read the separate floorplan section. Invalid input gives std::invalid_argument.
// The solver checks the references and the height data against the board.
TwoSidedRules parse_two_sided_groups(std::string_view json);

struct SideGroup {
    // The first reference is on the front in the base assignment.
    std::map<std::string, PlacerSide> base;
    bool mirror = false;
};

struct SideSolution {
    std::vector<SideGroup> groups;
    std::string certificate_json;  // Empty if the assignment is legal.
};

double two_sided_score(const PlacerBoard& board, double second_pass_cost_um);

// Keep all positions and angles fixed. Change sides only after all checks pass.
// A certificate applies only to these poses. An empty section changes nothing.
SideSolution solve_two_sided_groups(PlacerBoard& board, const TwoSidedRules& rules);

// Select the group by any member. If a rule blocks the move, change no part.
bool flip_two_sided_group(PlacerBoard& board, const TwoSidedRules& rules, std::string_view member);

// Check the proof against the original board and check each single rule removal.
bool verify_side_certificate(const PlacerBoard& board, const TwoSidedRules& rules,
                             std::string_view certificate);

}  // namespace kr
