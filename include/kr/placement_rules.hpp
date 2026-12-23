// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

// KiCad custom rules for the gap between two parts and between a part and the board edge
// (plan item 332): courtyard_clearance and physical_clearance. KiCad 10.0.9 is the reference.

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

struct PlacementBoard;

// Read the gap rules in source order. A rule that KiCad or this reader cannot use has a `problem`.
std::vector<KiCadPlacementRule> parse_placement_rules(std::string_view dru_text);

// KiCad reduces each courtyard by this distance before it measures.
inline constexpr double kKiCadCourtyardSlackUm = 5.0;

// The gap that KiCad needs. A condition without a result gives two limits: the smallest and the
// largest that are possible. A negative limit permits an overlap.
struct PlacementGapLimit {
    double min_um = 0.0;
    double max_um = 0.0;
    int min_rule = -1;  // index in PlacementRuleTable::rules(), or -1 if no rule applies
    int max_rule = -1;
};

class PlacementRuleTable {
public:
    // Return null if the board has no gap rule.
    static std::shared_ptr<const PlacementRuleTable> build(const PlacementBoard& board,
                                                           const KiCadDesignRules& rules);

    const std::vector<KiCadPlacementRule>& rules() const { return rules_; }
    // Parts with the same class have the same limits. The index is that of PlacementBoard::parts.
    int part_class(std::size_t part) const { return part_class_[part]; }

    // Distance between two courtyards on one side of the board.
    // A footprint can also have a courtyard on the side opposite to it (`other`).
    const PlacementGapLimit& pair(int class_a, int class_b, bool back,
                                  bool other_a = false, bool other_b = false) const;
    // Distance between a courtyard and the center of the Edge.Cuts line.
    const PlacementGapLimit& edge(int cls, bool back, bool other_side = false) const;

    // Limits for the search. They include the slack, so that the gap also obeys the nominal rule.
    double pair_gap_um(int class_a, int class_b, bool back) const;
    double edge_gap_um(int cls, bool back) const;
    double widest_gap_um(int cls) const { return class_widest_[static_cast<std::size_t>(cls)]; }  // largest pair gap of this class with each other class
    double widest_gap_um() const { return widest_; }

private:
    std::vector<KiCadPlacementRule> rules_;
    std::vector<int> part_class_;
    std::size_t classes_ = 0;
    std::vector<PlacementGapLimit> pairs_[8];  // back, other_a, other_b
    std::vector<PlacementGapLimit> edges_[4];  // back, other_side
    std::vector<double> class_widest_;
    double widest_ = 0.0;
};

}  // namespace kr
