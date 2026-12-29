// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 630. Offline proposals only. Item 135 still chooses the route.

#include <array>
#include <cstddef>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "kr/variant_portfolio.hpp"

namespace kr {

// Freeze these inputs before any trial. Use one family ID for all related designs.
struct AiPortfolioContext {
    std::string category;  // For example, power or RF.
    std::string family;
    BoardStaticFeatures features;
    long long arm_limit = 0;  // Maximum expansions for each extra attempt.
    std::set<VariantArmKind> unavailable;
};

// Index by VariantArmKind. The default and every available arm form the action set.
// A missing outcome means untried. A failed attempt has a report with verified false.
struct AiPortfolioAction {
    int probability_ppm = 0;  // Inclusion probability. Required for every extra arm in a partial trial.
    std::optional<VariantArmReport> outcome;
    // Item 135 reports the winning route's expansions. Supply the sum for Portfolio8.
    std::optional<long long> portfolio_total_expansions;
    int new_drc_violations = -1;  // Independent check. Unknown until the check completes.
};

struct AiPortfolioTrial {
    AiPortfolioContext context;
    std::array<AiPortfolioAction, kMeasuredVariantArmCount> actions;
};

struct AiPortfolioBudget {
    bool enabled = false;  // Requires local project consent.
    std::size_t extra_attempts = 0;
    long long extra_expansions = 0;  // The incumbent keeps its separate full budget.
};

enum class AiPortfolioDecision { Disabled, Fixed, Insufficient, Overlap, Ranked };

struct AiPortfolioScore {
    std::size_t observed_families = 0;
    double mean = 0;
    double lower = 0;
    double upper = 1;
};

struct AiPortfolioPlan {
    StaticSelectorChoice choice;
    AiPortfolioDecision decision = AiPortfolioDecision::Disabled;
    long long reserved_expansions = 0;
    std::size_t paired_families = 0;
    std::array<AiPortfolioScore, kMeasuredVariantArmCount> scores{};
};

// Return a frozen attempt order. Never run the router or explore on the board.
AiPortfolioPlan select_ai_portfolio(const AiPortfolioContext& target, std::span<const AiPortfolioTrial> history,
                                    AiPortfolioBudget budget);

struct AiPortfolioComparison {
    AiPortfolioPlan plan;
    AiPortfolioTrial proposed_trial;  // Deterministic inclusion probabilities and observed outcomes only.
    VariantPortfolioReport fixed;
    VariantPortfolioReport proposed;
    VariantPortfolioReport hindsight;
};

struct AiPortfolioEvaluation {
    std::vector<AiPortfolioComparison> boards;  // Same order as the supplied complete trials.
    long long fixed_gap = 0;
    long long proposed_gap = 0;
    std::size_t losses = 0;
    bool improved = false;
};

// Exclude the entire holdout split before ranking. Return no comparison if any
// board lacks a clean incumbent or a complete record for the eligible actions.
std::optional<AiPortfolioEvaluation> evaluate_ai_portfolio(std::span<const AiPortfolioTrial> holdout,
                                                          std::span<const AiPortfolioTrial> history,
                                                          AiPortfolioBudget budget);

}  // namespace kr
