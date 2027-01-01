// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_copilot_controller.hpp"
#include "kr/ai_dru_rule_author.hpp"
#include "kr/dru_rules.hpp"
#include "kr/gui_pcb.hpp"

namespace kr {

// Keep the compiled CPU rules with the immutable board prefix for slot 0.
class GuiRuleLens {
public:
    GuiRuleLens(const GuiSnapshot&, const KiCadPcb&, ai_copilot::Board, std::string stem);
    const std::string& prefix() const { return prefix_.kv_prefix_sha256; }
    const std::string& board_prefix() const { return prefix_.board_prefix; }
    std::uint64_t revision() const { return revision_; }
    // The optional load applies to this conductor only. A second item selects clearance.
    std::string explain(const GuiPcb&, const GuiPcbObject&, const GuiPcbObject* peer = nullptr,
                        std::optional<double> load_a = {}) const;

private:
    const KiCadPcb* board_;
    ai_copilot::Board context_;
    ai_copilot::Context prefix_;
    std::uint64_t revision_;
    DruRuleEngine engine_;
    std::map<std::string, std::string> mates_;
};

std::string_view rule_object_id(const KiCadPcb&, const GuiPcbObject&);

struct RuleMarker {
    std::string description;
    dru_author::Names objects;
};

// Only a successful native and live check can produce this revision-bound preview.
class GuiRulePreview {
public:
    static GuiRulePreview verify(const GuiSnapshot&, std::string_view prompt);
    const dru_author::Impact& impact() const { return impact_; }
    const std::vector<RuleMarker>& added() const { return added_; }
    std::size_t removed() const { return removed_; }
    const std::string& rules() const { return rules_; }
    bool highlights(const KiCadPcb&, const GuiPcbObject&) const;
    void stage(GuiDocument&) const;

private:
    explicit GuiRulePreview(const GuiSnapshot& snapshot) : base_(snapshot) {}
    GuiSnapshot base_;
    std::string rules_;
    dru_author::Impact impact_;
    std::vector<RuleMarker> added_;
    std::size_t removed_ = 0;
};

} // namespace kr
