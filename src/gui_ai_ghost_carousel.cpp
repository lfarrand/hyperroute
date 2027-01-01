// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_ghost_carousel.hpp"
#include "kr/input_sha256.hpp"
#include "kr/ai_autofix_studio_bridge.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr::gui_ai {
namespace {

bool valid(const PlanStep& step) {
    if (!std::isfinite(step.value) || !std::isfinite(step.minimum) || !std::isfinite(step.maximum) ||
        step.value < step.minimum || step.value > step.maximum) return false;
    switch (step.parameter) {
    case Scalar::TraceWidthMm:
    case Scalar::ClearanceMm: return step.value > 0;
    case Scalar::ViaCount:
        return step.value >= 0 && step.value <= std::numeric_limits<int>::max() &&
               std::trunc(step.value) == step.value;
    }
    return false;
}

bool same(const GuiDesign& a, const GuiDesign& b) {
    return a.board == b.board && a.project == b.project && a.rules == b.rules;
}

} // namespace

bool DeltaBadges::safe() const {
    return cpu_verified && drc_violations == 0 && std::isfinite(loop_area_delta_mm2) && std::isfinite(thermal_delta_c);
}

GhostCarousel::GhostCarousel(GuiDocument& doc, std::vector<GhostPlan> plans, Verify verify,
                             std::optional<NativeReview> native)
    : document_(doc), base_(doc.snapshot()), verify_(std::move(verify)), native_(std::move(native)) {
    if (plans.size() < 2 || plans.size() > 3) throw std::invalid_argument("Choose two or three alternatives");
    std::set<std::string> titles;
    for (auto& plan : plans) {
        if (plan.title.empty() || !titles.insert(plan.title).second)
            throw std::invalid_argument("Each alternative needs a unique title");
        std::set<std::string> ids;
        for (const auto& step : plan.steps)
            if (step.id.empty() || !ids.insert(step.id).second)
                throw std::invalid_argument("Each step needs a unique ID");
        candidates_.push_back({std::move(plan), {}, {}, {}});
        evaluate(candidates_.back(), false);
    }
    // Rank once. Toggling a step must not move a card under the pointer.
    const auto rank = [](const GhostCandidate& c) {
        const auto& b = c.badges;
        const bool safe = b.safe();
        return std::tuple{!safe, safe ? b.loop_area_delta_mm2 : 0., safe ? b.via_delta : 0,
                          safe ? b.thermal_delta_c : 0., std::string_view(c.plan.title)};
    };
    std::sort(candidates_.begin(), candidates_.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
}

bool GhostCarousel::key(std::string_view key) {
    if (evaluating_ || transaction_) return false;
    const auto n = candidates_.size();
    if (key == "Left") selected_ = (selected_ + n - 1) % n;
    else if (key == "Right") selected_ = (selected_ + 1) % n;
    else if (key.size() == 1 && key.front() >= '1' && key.front() < '1' + static_cast<int>(n))
        selected_ = static_cast<std::size_t>(key.front() - '1');
    else return false;
    return true;
}

bool GhostCarousel::toggle(std::size_t step, bool checked) {
    auto& card = candidates_[selected_];
    if (evaluating_ || transaction_ || step >= card.plan.steps.size()) return false;
    card.plan.steps[step].checked = checked;
    return evaluate(card, false);
}

bool GhostCarousel::tweak(std::size_t step, double value) {
    auto& card = candidates_[selected_];
    if (evaluating_ || transaction_ || step >= card.plan.steps.size()) return false;
    card.plan.steps[step].value = value;
    return evaluate(card, false);
}

bool GhostCarousel::evaluate(GhostCandidate& card, bool commit) {
    // A nested input event must not replace the copy a verifier is reading.
    struct Reset {
        bool& flag;
        ~Reset() { flag = false; }
    } reset{evaluating_};
    evaluating_ = true;
    if (!commit) card.review.reset();
    auto previous = std::move(card.preview);
    const auto badges = card.badges;
    card.preview.reset();
    card.badges = {};
    if (!verify_ || document_.revision() != base_.revision || document_.preview()) return false;

    GuiCommand command;
    command.base_revision = base_.revision;
    std::vector<std::string> accepted;
    bool staged = false;
    try {
        for (const auto& step : card.plan.steps) {
            if (!step.checked) continue;
            if (!valid(step) || !step.append || !step.append(*base_.design, step.value, command)) return false;
            accepted.push_back(step.id);
        }
        if (accepted.empty()) return false;
        document_.stage(command);
        staged = true;
        card.preview = *document_.preview();
        document_.cancel();
        staged = false;

        // Never lend out the document's live preview. A host check may pump
        // desktop events, cancel the preview or stage another command.
        const auto& copy = *card.preview;
        if (same(*base_.design, copy)) return false;
        card.badges = verify_(*base_.design, copy);
        if (document_.revision() != base_.revision || document_.preview()) {
            card.badges = {};
            return false;
        }
        if (!card.badges.safe()) return false;
        // Ranking badges alone cannot authorize an edit. Never let a step
        // supply its own project rules to the CPU checks.
        if (!commit && native_) {
            auto& n = *native_;
            if (copy.rules != base_.design->rules || copy.project != base_.design->project ||
                n.design.pcb != base_.design->board || n.project.project_json != copy.project.value_or("") ||
                n.project.custom_rules != copy.rules.value_or("")) return false;
            GhostEdit edit{GhostDomain::Copper, n.design.sha256(), copy.board};
            card.review.reset(new GhostDiffPreview(ai_autofix_studio::AutoFix::preview_edit(
                n.design, edit, n.project, n.turn, ledger_)));
            if (!card.review->can_accept()) return false;
        }
        if (!commit) return true;
        if (!previous || !same(*previous, copy) || badges != card.badges) return false;

        LocalAiTransaction record{base_.revision + 1, card.plan.title, input_sha256(base_.design->board),
                                  input_sha256(copy.board), std::move(accepted)};
        if (!native_ || !card.review || !card.review->accept(native_->design, native_->project, "Local editor") ||
            native_->design.pcb != copy.board) return false;
        document_.apply_placement(read_kicad_pcb(copy.board), base_.revision);
        transaction_ = std::move(record);
        return true;
    } catch (const std::exception&) {
        if (staged) document_.cancel();
        card.badges = {};
        card.preview.reset();
        return false;
    }
}

bool GhostCarousel::apply() {
    return !transaction_ && !evaluating_ && current().badges.safe() && evaluate(candidates_[selected_], true);
}

bool GhostCarousel::undo() {
    if (evaluating_ || !transaction_ || transaction_->revision != document_.revision() ||
        document_.preview() || !document_.can_undo()) return false;
    if (!native_ || !current().review || !current().review->undo(native_->design, "Local editor")) return false;
    document_.undo();
    transaction_.reset();
    return true;
}

} // namespace kr::gui_ai
