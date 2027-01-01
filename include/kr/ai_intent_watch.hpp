// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/ai_design_intent_contract.hpp"
#include "kr/ai_dru_rule_author.hpp"
#include "kr/ai_ghost_diff_preview.hpp"
#include "kr/ai_watch_review_pack.hpp"

namespace kr::ai_design {

// Each host solver must use the supplied revision, including private edits.
Reading safety_distance(const dru_author::Board&, std::string_view deck, const Requirement&);
IntentReport watch_intent(const IntentContract&, const Revision&, const MeasureIntent& solver = {});
void submit_intent(AiWatchController::Pass&, const IntentReport&);

// The host owns the preview and the editor. Check the same bytes before publication.
struct IntentFix {
    std::string id, before_revision, after_revision, contract_sha256, ghost_sha256;
    IntentResult before, after;
};
IntentFix verify_intent_fix(const IntentContract&, const std::string& id,
                            const GhostDiffPreview&, const GhostDesign&, const GhostDesign&,
                            const Revision& inputs,
                            const MeasureIntent& solver = {});
inline constexpr std::string_view insulation_filename = ".hrintent.insulation.json";
inline constexpr std::string_view eco_filename = ".hrintent.eco.jsonl";
void append_intent_eco(const std::filesystem::path&, const IntentFix&, const GhostDiffPreview&);
Revision local_inputs(const std::filesystem::path& directory);

} // namespace kr::ai_design
