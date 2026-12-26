// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic pre-flight and board-audit rule-coverage analyzer for KiCad
// .kicad_pro net-class rules and .kicad_dru selectors (plan item 187).
//
// The analyzer only reads the rules. Only the explicit clamp changes the
// copies of the board and project rules in memory.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"

namespace kr {

constexpr int kRuleCoverageSchemaVersion = 1;

struct NetClassPatternCoverage {
    std::size_t index = 0;
    std::string pattern;
    std::string netclass;
    bool class_declared = true;
    std::size_t matched_net_count = 0;
    std::size_t newly_matched_net_count = 0;
    std::vector<std::string> matched_nets;
    bool shadowed = false;
    std::vector<std::size_t> shadowed_by_indices;
    std::vector<std::string> shadowed_by_patterns;
    std::vector<std::string> near_match_candidates;
    std::string near_match_reason;
};

struct NetClassAssignmentCoverage {
    std::string net_name;
    std::vector<std::string> netclasses;
    bool matched = false;
    std::vector<std::string> near_match_candidates;
    std::string near_match_reason;
};

struct NetClassUsageSummary {
    std::string name;
    bool is_default = false;
    std::size_t matched_net_count = 0;
    std::vector<std::string> matched_nets;
};

enum class DruSelectorKind {
    NetName,
    NetClass,
    DiffPair,
};

const char* dru_selector_kind_name(DruSelectorKind kind);

struct DruSelectorCoverage {
    std::size_t rule_index = 0;
    std::string rule_name;
    DruSelectorKind kind = DruSelectorKind::NetName;
    std::string side;
    bool negated = false;
    std::string pattern;
    std::string expression;
    std::size_t matched_net_count = 0;
    std::vector<std::string> matched_nets;
    std::vector<std::string> near_match_candidates;
    std::string near_match_reason;
};

struct DsnClearanceOverride {
    std::string scope;          // "footprint" or "pad"
    std::string footprint_ref;
    std::string pad_number;
    std::string pad_uuid;
    double clearance_um = 0.0;
};

struct RuleCoverageDiagnostic {
    std::string code;
    std::string severity;  // "error" or "warning"
    std::string object;
    std::string message;
    std::vector<std::string> candidate_nets;
};

struct RuleCoverageReport {
    int schema_version = kRuleCoverageSchemaVersion;
    std::size_t board_net_count = 0;
    std::vector<NetClassPatternCoverage> netclass_patterns;
    std::vector<NetClassAssignmentCoverage> netclass_assignments;
    std::vector<NetClassUsageSummary> net_classes;
    std::vector<std::string> unused_net_classes;
    std::vector<std::size_t> shadowed_pattern_indices;
    std::vector<DruSelectorCoverage> dru_selectors;
    std::vector<DsnClearanceOverride> dsn_clearance_overrides;
    std::vector<RuleCoverageDiagnostic> diagnostics;

    std::size_t unmatched_netclass_pattern_count = 0;
    std::size_t unmatched_netclass_assignment_count = 0;
    std::size_t shadowed_pattern_count = 0;
    std::size_t unused_net_class_count = 0;
    std::size_t unmatched_dru_selector_count = 0;
    std::size_t dsn_clearance_override_count = 0;

    bool has_unmatched_rules() const {
        return unmatched_netclass_pattern_count > 0 ||
               unmatched_netclass_assignment_count > 0 ||
               unmatched_dru_selector_count > 0;
    }

    bool has_findings() const { return !diagnostics.empty(); }
};

// Return sorted board nets that match `pattern` after a leading-slash or
// hierarchical leaf adjustment. Does not modify `pattern` or `board_nets`.
std::vector<std::string> find_slash_near_matches(std::string_view pattern,
                                                 const std::vector<std::string>& board_nets,
                                                 std::string* out_reason = nullptr);

// Compute deterministic rule coverage for `.kicad_pro` net-class rules and
// `.kicad_dru` net, net-class, and differential-pair selectors.
RuleCoverageReport analyze_rule_coverage(const KiCadPcb& pcb,
                                         const KiCadDesignRules& rules,
                                         std::string_view raw_dru_text = {});

// Format `report` as deterministic JSON with sorted object keys.
std::string format_rule_coverage_json(const RuleCoverageReport& report);

// One net class parameter that sits below the project's board minimum (plan item 385).
struct NetClassMinimumConflict {
    std::string net_class;
    std::string parameter;       // "track width", "clearance", "via size", "via drill"
    std::string board_rule_key;  // "min_track_width", "min_clearance", "min_via_diameter", "min_through_hole_diameter"
    double class_value_um = 0.0;
    double board_min_um = 0.0;
    double in_use_um = 0.0;
    std::string message;
};

// Check each net class against the four board minimums (track width, clearance, via size, via drill).
// Read only: keeps the router's value in use unchanged and reports both values and the value in use.
std::vector<NetClassMinimumConflict> find_net_class_below_minimum(const Board& board,
                                                                  const KiCadDesignRules& rules,
                                                                  const RouterOptions& opt);
std::vector<NetClassMinimumConflict> find_net_class_below_minimum(const KiCadDesignRules& rules);

// Apply the project minimums to new copper. Return one note for each change.
std::vector<std::string> clamp_net_class_minimums(Board& board, KiCadDesignRules& rules);

// Status of one `.kicad_dru` constraint on the Specctra DSN path (plan item 385).
struct DsnCustomRuleStatus {
    std::string rule_name;
    std::string constraint_type;
    bool dsn_can_carry = false;
    bool reached_router = false;
    std::string reason;
};

struct DsnCustomRuleReport {
    std::size_t rules_total = 0;
    std::vector<DsnCustomRuleStatus> rules;
    std::vector<std::string> unreached_rule_names;
    std::vector<std::string> messages;
    std::string file_error;

    bool empty() const { return rules_total == 0 && messages.empty() && file_error.empty(); }
};

// Inspect `.kicad_dru` custom rules on the DSN path using Item 374's DRU reader.
// Reports each rule that did not reach the router on the DSN path, naming each rule.
DsnCustomRuleReport analyze_dsn_custom_rules(std::string_view dru_text, const Board& board,
                                             const RouterOptions& opt,
                                             const std::vector<RuleFloor>& floors = {});

}  // namespace kr
