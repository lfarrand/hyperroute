// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

// KiCad custom rules for the gap between two parts and between a part and the board edge
// (plan item 332): courtyard_clearance and physical_clearance. KiCad 10.0.9 is the reference.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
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

// The gaps that the placer keeps. For each pair of parts it is the largest gap that a rule can need.
class PlacementRuleTable {
public:
    // Return null if the board has no gap rule.
    static std::shared_ptr<const PlacementRuleTable> build(const PlacementBoard& board,
                                                           const KiCadDesignRules& rules);

    const std::vector<KiCadPlacementRule>& rules() const { return rules_; }
    // Parts with the same class have the same gaps. The index is that of PlacementBoard::parts.
    int part_class(std::size_t part) const { return part_class_[part]; }

    // Gap between two courtyards on one side of the board. It includes the slack, so that it also
    // obeys the nominal rule. A negative value permits an overlap.
    double pair_gap_um(int class_a, int class_b, bool back) const { return pair(class_a, class_b, back).gap_um; }
    // The rule that needs this gap: an index in rules(), or -1.
    int pair_rule(int class_a, int class_b, bool back) const { return pair(class_a, class_b, back).rule; }
    // True if KiCad gives no error for an overlap: a rule permits it or makes it a warning.
    bool overlap_is_no_error(int class_a, int class_b, bool back) const {
        return pair(class_a, class_b, back).overlap_is_no_error;
    }
    // Distance between a courtyard and the center of the Edge.Cuts line. 0 = no rule.
    double edge_gap_um(int cls, bool back) const { return edges_[back ? 1 : 0][static_cast<std::size_t>(cls)]; }
    double widest_gap_um(int cls) const { return class_widest_[static_cast<std::size_t>(cls)]; }  // largest pair gap of this class with each other class
    double widest_gap_um() const { return widest_; }

    // Memory of the table: the entries for the pairs, and the different values that they use.
    std::size_t pair_entries() const { return pairs_[0].size() + pairs_[1].size(); }
    std::size_t pair_values() const { return values_.size(); }

private:
    struct PairGap {
        double gap_um = 0.0;
        int rule = -1;
        bool overlap_is_no_error = false;
        auto operator<=>(const PairGap&) const = default;
    };
    const PairGap& pair(int class_a, int class_b, bool back) const {
        return values_[pairs_[back ? 1 : 0][static_cast<std::size_t>(class_a) * classes_ +
                                            static_cast<std::size_t>(class_b)]];
    }

    std::vector<KiCadPlacementRule> rules_;
    std::vector<int> part_class_;
    std::size_t classes_ = 0;
    std::vector<PairGap> values_;
    std::vector<std::uint32_t> pairs_[2];  // front, back: index in values_ for each pair of classes
    std::vector<double> edges_[2];
    std::vector<double> class_widest_;
    double widest_ = 0.0;
};

// A rule that a gap breaks, or a rule without a result that can change what KiCad reports.
struct PlacementRuleHit {
    int rule = -1;          // index in KiCadDesignRules::placement_rules; -1: an overlap without a rule
    double limit_um = 0.0;  // the gap that KiCad needs, less the slack
    bool evaluated = true;
};

// Compare one measured gap with each check that KiCad does for the two items. KiCad compares the two
// courtyards with courtyard_clearance, and each footprint and each courtyard line with
// physical_clearance. Each check has its own rule and its own severity.
// `board` and `rules` must stay valid.
class PlacementRuleChecker {
public:
    PlacementRuleChecker(const PlacementBoard& board, const KiCadDesignRules& rules);
    ~PlacementRuleChecker();

    // No rule can need a gap that is larger than this.
    double reach_um() const { return reach_um_; }
    // `back` is the side of the two courtyards. Each rule has one hit at most.
    std::vector<PlacementRuleHit> pair(std::size_t part_a, std::size_t part_b, bool back, double gap_um,
                                       bool overlap) const;
    std::vector<PlacementRuleHit> edge(std::size_t part, bool back, double gap_um) const;

private:
    struct Impl;
    std::unique_ptr<const Impl> impl_;
    double reach_um_ = 0.0;
};

// What the table and the checker do with one constraint of a gap rule on one board (plan item 351).
struct PlacementRuleUse {
    bool applies = false;            // to two courtyards, or to a courtyard and the board edge
    bool condition_unknown = false;  // the condition has no result for two such items
    bool layer_unknown = false;      // the layer clause has no result for two such items
    // The result of the layer clause on the front and on the back. Empty: no result.
    std::array<std::optional<bool>, 2> layer{};
};
struct PlacementRuleUses {
    PlacementRuleUse courtyard, physical;
};
// One entry for each rule of `rules.placement_rules`. A rule with a `problem` has no use.
// `both_sides`: each part can also move to the other side of the board.
std::vector<PlacementRuleUses> placement_rule_uses(const PlacementBoard& board, const KiCadDesignRules& rules,
                                                   bool both_sides);

}  // namespace kr
