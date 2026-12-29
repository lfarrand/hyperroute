// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_portfolio_selector.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace kr {
namespace {

using Arm = VariantArmKind;
constexpr int certain = 1'000'000;

std::size_t index(Arm arm) { return static_cast<std::size_t>(arm); }

std::string family_id(const AiPortfolioContext& context) {
    // Item 134 groups all copper revisions of this development board together.
    return context.family.starts_with("fb_t2q_") ? "fb_t2q" : context.family;
}

bool clean(const AiPortfolioAction& action) {
    const auto& report = *action.outcome;
    return action.new_drc_violations == 0 && report.verified && !report.stopped_early &&
           report.violations == 0 && report.lost_pad_connections == 0;
}

enum class LogKind { Invalid, Paired, Partial };

// Check all actions together. A failed paired run cannot become a partial log.
// For evaluation, keep failed attempts in their slots so item 135 can reject them.
LogKind check_trial(const AiPortfolioTrial& trial, bool training) {
    const auto& base = trial.actions[0];
    if (!base.outcome || !clean(base) || trial.context.family.empty()) return LogKind::Invalid;

    int attempts = 0;
    int available = 0;
    int probability_sum = 0;
    bool partial_support = true;
    bool paired = true;
    for (std::size_t i = 0; i < trial.actions.size(); ++i) {
        const auto& action = trial.actions[i];
        const auto kind = static_cast<Arm>(i);
        const int p = action.probability_ppm;
        if (i != 0 && trial.context.unavailable.contains(kind)) {
            if (action.outcome || p != 0) return LogKind::Invalid;
            continue;
        }
        if (p < 0 || p > certain || (i == 0 && p != 0 && p != certain)) return LogKind::Invalid;
        if (i != 0) {
            ++available;
            probability_sum += p;
            partial_support &= p > 0 && (p != certain || action.outcome.has_value());
            paired &= p == 0 || p == certain;
        }
        if (!action.outcome) continue;
        const auto& report = *action.outcome;
        const long long cost = kind == Arm::Portfolio8 ? action.portfolio_total_expansions.value_or(-1)
                                                       : report.expansions;
        if (report.kind != kind || report.expansions < 0 || cost < report.expansions ||
            (i != 0 && cost > trial.context.arm_limit) ||
            report.connections < 0 || report.routed < 0 || report.routed > report.connections ||
            report.violations < 0 || report.lost_pad_connections < 0 || report.vias < 0 ||
            !std::isfinite(report.track_mm) || report.track_mm < 0 ||
            (training && !clean(action))) return LogKind::Invalid;
        if (report.verified && report.connections != base.outcome->connections) return LogKind::Invalid;
        if (i != 0) ++attempts;
    }
    if (attempts == available && paired) return LogKind::Paired;
    // A fixed-size draw has inclusion probabilities that sum to the draw size.
    if (partial_support && probability_sum == attempts * certain) return LogKind::Partial;
    return LogKind::Invalid;
}

using Families = std::map<std::string, std::vector<const AiPortfolioTrial*>>;

// Estimate the fraction of the incumbent's open connections that an arm closes.
// Give each family one vote. Correct partial observations by inverse probability.
// The family range bounds the Hoeffding interval even for correlated revisions.
AiPortfolioScore estimate(const Families& families, Arm arm, bool paired) {
    AiPortfolioScore score;
    double total = 0;
    double squares = 0;
    for (const auto& [id, trials] : families) {
        std::vector<std::pair<double, double>> samples;
        bool observed = false;
        for (const auto* trial : trials) {
            const auto& action = trial->actions[index(arm)];
            const double range = paired ? 1.0 : static_cast<double>(certain) / action.probability_ppm;
            // Only observed actions enter the inverse probability sum. All
            // draws count towards the sample size and the bound on its range.
            double contribution = 0;
            if (action.outcome) {
                observed = true;
                const auto& base = *trial->actions[0].outcome;
                const int open = base.connections - base.routed;
                const int gain = std::max(0, action.outcome->routed - base.routed);
                if (open > 0) contribution = range * gain / open;
            }
            samples.emplace_back(range, contribution);
        }
        // Sum in a fixed order regardless of the order of the local log.
        std::sort(samples.begin(), samples.end());
        double width = 0;
        double sum = 0;
        for (const auto& [range, contribution] : samples) {
            width += range;
            sum += contribution;
        }
        if (observed) ++score.observed_families;
        const double count = static_cast<double>(samples.size());
        total += sum / count;
        width /= count;
        squares += width * width;
    }
    if (score.observed_families == 0) return score;
    const double count = static_cast<double>(families.size());
    // 2 * 5 * exp(-6) < 0.05 for the five measured arms together.
    const double radius = std::sqrt(3.0 * squares) / count;
    score.mean = std::min(1.0, total / count);
    score.lower = std::max(0.0, score.mean - radius);
    score.upper = std::min(1.0, score.mean + radius);
    return score;
}

AiPortfolioPlan make_plan(const AiPortfolioContext& target, std::span<const AiPortfolioTrial> history,
                          AiPortfolioBudget budget, const std::set<std::string>& excluded) {
    AiPortfolioPlan plan;
    auto& choice = plan.choice;
    choice = select_variant_arms(target.features);
    const auto all = choice.selected_arms;
    std::vector<Arm> arms;
    for (Arm arm : all) {
        if (arm != Arm::Default && !target.unavailable.contains(arm)) arms.push_back(arm);
    }
    std::size_t slots = std::min(arms.size(), budget.extra_attempts);
    if (target.arm_limit <= 0) slots = 0;
    while (slots > 0 && budget.extra_expansions / static_cast<long long>(slots) < target.arm_limit) --slots;
    plan.reserved_expansions = static_cast<long long>(slots) * target.arm_limit;
    choice.max_arms = static_cast<int>(slots + 1);
    choice.selected_arms.resize(1);
    choice.selected_arms.insert(choice.selected_arms.end(), arms.begin(), arms.begin() + slots);
    const auto finish = [&](AiPortfolioDecision decision) {
        plan.decision = decision;
        for (Arm arm : all) {
            if (std::find(choice.selected_arms.begin(), choice.selected_arms.end(), arm) == choice.selected_arms.end())
                choice.omitted_arms.push_back(arm);
        }
        return plan;
    };
    if (!budget.enabled) return finish(AiPortfolioDecision::Disabled);
    if (slots == 0 || slots == arms.size()) return finish(AiPortfolioDecision::Fixed);
    if (target.category.empty() || target.family.empty()) return finish(AiPortfolioDecision::Insufficient);

    Families paired;
    Families partial;
    for (const auto& trial : history) {
        const auto& context = trial.context;
        const auto family = family_id(context);
        if (excluded.contains(family) || context.category != target.category ||
            context.arm_limit != target.arm_limit || context.unavailable != target.unavailable ||
            select_variant_arms(context.features).profile_id != choice.profile_id) continue;
        const auto kind = check_trial(trial, true);
        if (kind == LogKind::Invalid) continue;
        (kind == LogKind::Paired ? paired : partial)[family].push_back(&trial);
    }
    plan.paired_families = paired.size();
    const auto& families = paired.empty() ? partial : paired;
    for (Arm arm : arms) {
        auto& score = plan.scores[index(arm)];
        score = estimate(families, arm, !paired.empty());
        if (score.observed_families < 2) return finish(AiPortfolioDecision::Insufficient);
    }
    std::sort(arms.begin(), arms.end(), [&](Arm a, Arm b) {
        const double x = plan.scores[index(a)].mean;
        const double y = plan.scores[index(b)].mean;
        return x == y ? a < b : x > y;
    });
    // Only separation across the budget cut matters. Ties inside a set use the arm ID.
    for (std::size_t i = 0; i < slots; ++i) {
        for (std::size_t j = slots; j < arms.size(); ++j) {
            if (plan.scores[index(arms[i])].lower <= plan.scores[index(arms[j])].upper)
                return finish(AiPortfolioDecision::Overlap);
        }
    }
    std::copy_n(arms.begin(), slots, choice.selected_arms.begin() + 1);
    return finish(AiPortfolioDecision::Ranked);
}

VariantPortfolioReport replay(const AiPortfolioTrial& trial, const StaticSelectorChoice& choice) {
    std::vector<VariantArmReport> reports;
    for (Arm arm : choice.selected_arms) {
        const auto& action = trial.actions[index(arm)];
        auto& report = reports.emplace_back(*action.outcome);
        if (action.new_drc_violations < 0) report.verified = false;
        else report.violations = std::max(report.violations, action.new_drc_violations);
    }
    return evaluate_variant_candidates(std::move(reports), choice);
}

}  // namespace

AiPortfolioPlan select_ai_portfolio(const AiPortfolioContext& target, std::span<const AiPortfolioTrial> history,
                                    AiPortfolioBudget budget) {
    return make_plan(target, history, budget, {family_id(target)});
}

std::optional<AiPortfolioEvaluation> evaluate_ai_portfolio(std::span<const AiPortfolioTrial> holdout,
                                                          std::span<const AiPortfolioTrial> history,
                                                          AiPortfolioBudget budget) {
    if (holdout.empty()) return std::nullopt;
    std::set<std::string> excluded;
    for (const auto& trial : holdout) excluded.insert(family_id(trial.context));

    AiPortfolioEvaluation evaluation;
    for (const auto& trial : holdout) {
        if (check_trial(trial, false) != LogKind::Paired) return std::nullopt;
        auto& board = evaluation.boards.emplace_back();
        board.plan = make_plan(trial.context, history, budget, excluded);
        auto fixed = budget;
        fixed.enabled = false;
        board.fixed = replay(trial, select_ai_portfolio(trial.context, {}, fixed).choice);
        board.proposed_trial.context = trial.context;
        for (Arm arm : board.plan.choice.selected_arms) {
            auto& logged = board.proposed_trial.actions[index(arm)];
            logged = trial.actions[index(arm)];
            logged.probability_ppm = certain;
        }
        board.proposed = replay(board.proposed_trial, board.plan.choice);
        // Hindsight can spend one slot on any available measured arm.
        auto oracle = select_variant_arms(trial.context.features);
        std::erase_if(oracle.selected_arms, [&](Arm arm) {
            return arm != Arm::Default && (board.plan.choice.max_arms == 1 || trial.context.unavailable.contains(arm));
        });
        board.hindsight = replay(trial, oracle);
        const int best = board.hindsight.oracle_routed;
        evaluation.fixed_gap += best - board.fixed.winner_routed;
        evaluation.proposed_gap += best - board.proposed.winner_routed;
        if (board.proposed.winner_routed < board.fixed.winner_routed) ++evaluation.losses;
    }
    evaluation.improved = evaluation.losses == 0 && evaluation.proposed_gap < evaluation.fixed_gap;
    return evaluation;
}

}  // namespace kr
