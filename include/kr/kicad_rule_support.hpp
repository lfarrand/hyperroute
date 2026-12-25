// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// The table of KiCad custom rule types and the stages that apply them, and the report of the
// rules of a `.kicad_dru` file that a job did not apply (plan item 351).
//
// To make a stage apply a rule type, change one cell of the table in
// `src/kicad_rule_support.cpp`. `tests/test_kicad_rule_support.cpp` compares the table with the
// behavior of each stage and fails if the two disagree.

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

constexpr int kKiCadRuleReportSchemaVersion = 1;

enum class RuleStage { Placement, Routing, Audit };
constexpr std::size_t kRuleStageCount = 3;
const char* rule_stage_name(RuleStage stage);

// A part of a stage that runs only when the user asks for it.
enum class RuleFeature { None, DiffPairStage, Teardrops, Channels };

// What one stage does with one rule type. Lists use spaces between the words. An empty cell
// means that the stage does not use the type.
struct RuleStageCell {
    std::string_view applied{};       // arguments; "min|opt" uses the first one that the rule has
    std::string_view objects{};       // KiCad object types that it compares; empty: not examined
    std::string_view part_objects{};  // object types that it compares only in part
    std::string_view limit{};         // the part of the rule that the stage always ignores
    RuleFeature feature = RuleFeature::None;
    std::string_view feature_applied{};  // more arguments that this feature applies
};

enum class RuleOrigin {
    Manual,      // the KiCad 10.0 manual describes the type
    ParserOnly,  // KiCad 10.0.9 reads the type, but the manual does not describe it
    HyperRoute,  // only HyperRoute reads the type
};

struct KiCadRuleSupport {
    std::string_view type;
    std::string_view arguments;  // the arguments that KiCad uses
    std::string_view stages;     // "PRA": the stages that the type concerns; empty: no copper, no placement
    RuleOrigin origin = RuleOrigin::Manual;
    std::array<RuleStageCell, kRuleStageCount> cells{};  // the order of RuleStage

    const RuleStageCell& cell(RuleStage stage) const { return cells[static_cast<std::size_t>(stage)]; }
    bool concerns(RuleStage stage) const;
};

std::span<const KiCadRuleSupport> kicad_rule_support_table();
// `type` in lower case. Returns nullptr for a type that is not in the table.
const KiCadRuleSupport* find_kicad_rule_support(std::string_view type);

// The stages and the features of one job.
struct RuleJob {
    std::vector<RuleStage> stages;
    std::vector<RuleFeature> features;
    bool router_reads_rules = true;  // false: the router of the placement loop
    bool adds_partial_vias = false;  // the router can add blind, buried and micro vias

    bool runs(RuleStage stage) const;
    bool has(RuleFeature feature) const;
};

enum class RuleState { Applied, AppliedInPart, Ignored };
const char* rule_state_name(RuleState state);

struct RuleStageResult {
    RuleState state = RuleState::Ignored;
    std::vector<std::string> ignored_arguments;
    std::string reason;  // empty when the state is Applied
};

struct RuleConstraintResult {
    std::string type;
    int line = 0;
    bool known = false;
    // A gap constraint (courtyard_clearance, physical_clearance) with a value, a condition or a layer
    // clause that HyperRoute cannot use for each pair of items, or a rule with two different severities.
    bool unclear = false;
    std::string note;  // information about a gap constraint that a stage applies
    std::vector<std::string> arguments;
    std::array<bool, kRuleStageCount> concerns{};
    std::array<RuleStageResult, kRuleStageCount> stages{};
};

struct KiCadRuleResult {
    std::string name;
    int line = 0;
    std::string severity;  // empty: the file gives none
    std::string condition;
    std::string condition_error;  // empty when the condition can be read
    // severity ignore: KiCad does not check the rule. A gap constraint still switches off the earlier rules.
    bool disabled = false;
    // A net selector of the condition matches no net (item 187). This is not an ignored rule.
    bool matches_no_net = false;
    std::string layer;        // the layer clause; empty: the file gives none
    std::string layer_error;  // why no stage applies the rule because of its layer clause
    // The layer clause is correct, but it selects no copper layer of this board. This is not an ignored rule.
    bool matches_no_layer = false;
    std::vector<RuleConstraintResult> constraints;
};

struct KiCadRuleReport {
    int schema_version = kKiCadRuleReportSchemaVersion;
    std::vector<RuleStage> job_stages;
    std::string file_error;  // the file is not a list of rules
    std::vector<KiCadRuleResult> rules;
    // One line for each copper or placement rule that no stage of the job applied in full.
    std::vector<std::string> ignored;
    // Other lines: rules that match no net or no copper layer, one line for the types that do not
    // concern the job, and one line each for the types and the layer clauses that KiCad refuses.
    std::vector<std::string> notes;

    bool empty() const { return rules.empty() && file_error.empty(); }
    std::string to_json() const;  // one object; one line for each constraint
};

// Read only. The result does not depend on the order of the board objects.
// `rules` gives the component classes of the project. The rules come from `dru_text`.
// A text that is not a list of rules with names gives `file_error`, and not an exception.
KiCadRuleReport analyze_kicad_rules(std::string_view dru_text, const KiCadPcb& pcb,
                                    const KiCadDesignRules& rules, const RuleJob& job);

// Rules that the table does not know, as "<rule>:<type>".
std::vector<std::string> unknown_kicad_rule_types(std::string_view dru_text);

// One custom rule that the audit's rule reader refused to read (plan item 383).
struct UnreadCustomRule {
    std::string rule_name;        // rule name in `.kicad_dru`
    int line = 0;                 // 1-based line number in `.kicad_dru` (0 when unavailable)
    std::string constraint_type;  // affected constraint types in source order
    std::string reason;           // why the reader refused it, with audit context from kicad_rule_support_table()
};

// Diagnose a failed compilation using the same condition and constraint readers as the support report.
std::vector<UnreadCustomRule> find_unread_kicad_rules(std::string_view dru_text, const KiCadPcb& pcb,
                                                     const KiCadDesignRules& rules);

// Single-line human-readable summary for one unread custom rule.
std::string format_unread_custom_rule_text(const UnreadCustomRule& rule);

}  // namespace kr
