// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "kr/ai_portfolio_selector.hpp"

namespace {

using namespace kr;
using Arm = VariantArmKind;
using Decision = AiPortfolioDecision;
constexpr AiPortfolioBudget one{true, 1, 100};

AiPortfolioContext target() {
    AiPortfolioContext context;
    context.category = "power";
    context.family = "fresh";
    context.features.copper_layers = 2;
    context.arm_limit = 100;
    return context;
}

AiPortfolioTrial paired(const AiPortfolioContext& context, Arm best = Arm::GlobalRoute) {
    AiPortfolioTrial trial;
    trial.context = context;
    for (std::size_t i = 0; i < trial.actions.size(); ++i) {
        const auto arm = static_cast<Arm>(i);
        if (context.unavailable.contains(arm)) continue;
        auto& result = trial.actions[i].outcome.emplace();
        result.kind = arm;
        result.verified = true;
        result.connections = 20;
        result.routed = arm == best ? 20 : 10;
        result.expansions = i == 0 ? 500 : 100;
        if (arm == Arm::Portfolio8) {
            result.expansions = 12;
            trial.actions[i].portfolio_total_expansions = 100;
        }
        trial.actions[i].new_drc_violations = 0;
    }
    return trial;
}

std::vector<AiPortfolioTrial> history(AiPortfolioContext context, Arm best = Arm::GlobalRoute, int count = 24) {
    std::vector<AiPortfolioTrial> trials;
    for (int i = 0; i < count; ++i) {
        context.family = context.category + "-" + std::to_string(i);
        trials.push_back(paired(context, best));
    }
    return trials;
}

TEST_CASE("Offline portfolio ranks verified families and keeps attempt zero", "[ai_portfolio][golden]") {
    auto context = target();
    auto log = history(context);
    auto other = context;
    other.category = "RF";
    const auto rf = history(other, Arm::PruneUnroutable);
    log.insert(log.end(), rf.begin(), rf.end());
    const auto plan = select_ai_portfolio(context, log, one);
    REQUIRE(plan.decision == Decision::Ranked);
    CHECK(plan.choice.selected_arms == std::vector{Arm::Default, Arm::GlobalRoute});
    CHECK(plan.choice.omitted_arms == std::vector{Arm::PassRollback, Arm::PruneUnroutable,
                                                 Arm::Portfolio8, Arm::ParallelAstar});
    CHECK(plan.paired_families == 24);
    CHECK(plan.scores[5].mean == 1);
    CHECK(plan.scores[5].lower > plan.scores[1].upper);
    CHECK(select_ai_portfolio(other, log, one).choice.selected_arms == std::vector{Arm::Default, Arm::PruneUnroutable});

    auto disabled = one;
    disabled.enabled = false;
    const auto fixed = select_ai_portfolio(context, log, disabled);
    CHECK(fixed.decision == Decision::Disabled);
    CHECK(fixed.choice.selected_arms == select_variant_arms(context.features, 2).selected_arms);
    CHECK(fixed.paired_families == 0);

    for (auto& trial : log) trial.actions[1].outcome->routed = 20;
    CHECK(select_ai_portfolio(context, log, one).decision == Decision::Overlap);
    const AiPortfolioBudget two{true, 2, 200};
    const auto ranked = select_ai_portfolio(context, log, two);
    CHECK(ranked.choice.selected_arms == std::vector{Arm::Default, Arm::Portfolio8, Arm::GlobalRoute});
    std::reverse(log.begin(), log.end());
    CHECK(select_ai_portfolio(context, log, two).choice.selected_arms == ranked.choice.selected_arms);
}

TEST_CASE("Offline portfolio uses the static table for sparse or uncertain evidence", "[ai_portfolio]") {
    auto context = target();
    auto log = history(context);
    SECTION("Unknown category") { context.category = "mixed-signal"; }
    SECTION("Missing category") { context.category.clear(); }
    SECTION("Different available arms") { context.unavailable = {Arm::GlobalRoute}; }
    SECTION("No family ID") { context.family.clear(); }
    SECTION("A different table row") { context.features.copper_layers = 4; }
    SECTION("A different expansion cap") { context.arm_limit = 99; }
    SECTION("One family has many revisions") {
        for (auto& trial : log) trial.context.family = "old";
    }
    SECTION("The target has four related copper revisions") {
        context.family = "fb_t2q_a";
        for (auto& trial : log) trial.context.family = "fb_t2q_b";
    }
    SECTION("No open connections") {
        for (auto& trial : log) trial.actions[0].outcome->routed = 20;
    }
    SECTION("Distinct scores with overlapping intervals") {
        for (auto& trial : log) trial.actions[1].outcome->routed = 19;
    }
    const auto plan = select_ai_portfolio(context, log, one);
    CHECK((plan.decision == Decision::Insufficient || plan.decision == Decision::Overlap));
    CHECK(plan.choice.selected_arms == select_variant_arms(context.features, 2).selected_arms);
    if (context.family == "fb_t2q_a") CHECK(plan.paired_families == 0);
}

TEST_CASE("Offline portfolio rejects bad evidence before it counts support", "[ai_portfolio]") {
    const auto context = target();
    auto log = history(context);
    SECTION("Missing independent check") {
        for (auto& trial : log) trial.actions[5].new_drc_violations = -1;
    }
    SECTION("New DRC violation") {
        for (auto& trial : log) trial.actions[5].new_drc_violations = 1;
    }
    SECTION("Unverified") {
        for (auto& trial : log) trial.actions[5].outcome->verified = false;
    }
    SECTION("Internal violation") {
        for (auto& trial : log) trial.actions[5].outcome->violations = 1;
    }
    SECTION("Lost pads") {
        for (auto& trial : log) trial.actions[5].outcome->lost_pad_connections = 1;
    }
    SECTION("Stopped early") {
        for (auto& trial : log) trial.actions[5].outcome->stopped_early = true;
    }
    SECTION("Over budget") {
        for (auto& trial : log) trial.actions[5].outcome->expansions = 101;
    }
    SECTION("The winning route fits but the whole portfolio does not") {
        for (auto& trial : log) trial.actions[1].portfolio_total_expansions = 101;
    }
    SECTION("The sum across portfolio workers is unknown") {
        for (auto& trial : log) trial.actions[1].portfolio_total_expansions.reset();
    }
    SECTION("Wrong arm ID") {
        for (auto& trial : log) trial.actions[5].outcome->kind = Arm::ParallelAstar;
    }
    SECTION("Inconsistent totals") {
        for (auto& trial : log) trial.actions[5].outcome->connections = 21;
    }
    SECTION("Missing incumbent") {
        for (auto& trial : log) trial.actions[0].outcome.reset();
    }
    SECTION("Dirty incumbent") {
        for (auto& trial : log) trial.actions[0].new_drc_violations = 2;
    }
    const auto plan = select_ai_portfolio(context, log, one);
    CHECK(plan.paired_families == 0);
    CHECK(plan.decision == Decision::Insufficient);
}

TEST_CASE("Offline portfolio rejects inconsistent records without changing valid evidence", "[ai_portfolio]") {
    const auto context = target();
    auto log = history(context);
    for (auto& trial : log) {
        for (auto& action : trial.actions) action.probability_ppm = 1000000;
    }
    auto invalid = paired(context);
    invalid.context.family = "other";
    const auto rejects = [&](auto change) {
        log.push_back(invalid);
        change(log.back());
        CHECK(select_ai_portfolio(context, log, one).paired_families == 24);
        log.pop_back();
    };
    rejects([](auto& trial) { trial.context.family.clear(); });
    rejects([](auto& trial) { trial.actions[0].probability_ppm = 500000; });
    rejects([](auto& trial) { trial.actions[1].probability_ppm = -1; });
    rejects([](auto& trial) { trial.actions[1].probability_ppm = 500000; });
    rejects([](auto& trial) { trial.actions[1].outcome->expansions = -1; });
    rejects([](auto& trial) { trial.actions[1].outcome->connections = -1; });
    rejects([](auto& trial) { trial.actions[1].outcome->routed = -1; });
    rejects([](auto& trial) { trial.actions[1].outcome->routed = 21; });
    rejects([](auto& trial) { trial.actions[1].outcome->violations = -1; });
    rejects([](auto& trial) { trial.actions[1].outcome->lost_pad_connections = -1; });
    rejects([](auto& trial) { trial.actions[1].outcome->vias = -1; });
    rejects([](auto& trial) { trial.actions[1].outcome->track_mm = -1; });
    rejects([](auto& trial) { trial.actions[1].outcome->track_mm = std::numeric_limits<double>::infinity(); });
}

TEST_CASE("Offline portfolio caps extra expansions without changing the incumbent", "[ai_portfolio]") {
    auto context = target();
    context.unavailable = {Arm::PassRollback};
    const auto log = history(context);
    const AiPortfolioBudget budget{true, 5, 199};
    const auto plan = select_ai_portfolio(context, log, budget);
    CHECK(plan.choice.selected_arms == std::vector{Arm::Default, Arm::GlobalRoute});
    CHECK(plan.reserved_expansions == 100);
    CHECK(select_ai_portfolio(context, {}, budget).choice.selected_arms == std::vector{Arm::Default, Arm::PruneUnroutable});
    CHECK(select_ai_portfolio(context, log, {true, 5, 400}).choice.selected_arms.size() == 5);
    for (const auto& limit : {AiPortfolioBudget{true, 5, 99}, AiPortfolioBudget{true, 0, 500},
                              AiPortfolioBudget{false, 5, 0}, AiPortfolioBudget{true, 2, -1}}) {
        const auto fixed = select_ai_portfolio(context, log, limit);
        CHECK(fixed.choice.selected_arms == std::vector{Arm::Default});
        CHECK(fixed.reserved_expansions == 0);
    }
    context.arm_limit = 0;
    CHECK(select_ai_portfolio(context, log, one).choice.selected_arms == std::vector{Arm::Default});
    const auto maximum = std::numeric_limits<long long>::max();
    context.arm_limit = maximum;
    const auto large = select_ai_portfolio(context, {}, {true, 5, maximum});
    CHECK(large.reserved_expansions == maximum);
    CHECK(large.choice.selected_arms.size() == 2);
}

TEST_CASE("Partial logs require support and correct for biased draws", "[ai_portfolio]") {
    auto context = target();
    context.unavailable = {Arm::Portfolio8, Arm::PruneUnroutable, Arm::ParallelAstar};
    auto log = history(context, Arm::GlobalRoute, 512);
    // Of 512 independent draws, 128 tried arm 5 and all succeeded.
    // Arm 2 succeeded 192 times in 384 draws. Raw win counts favour arm 2.
    for (std::size_t i = 0; i < log.size(); ++i) {
        auto& actions = log[i].actions;
        actions[2].probability_ppm = 750000;
        actions[5].probability_ppm = 250000;
        if (i < 128) actions[2].outcome.reset();
        else {
            actions[5].outcome.reset();
            if (i < 320) actions[2].outcome->routed = 20;
        }
    }
    const auto plan = select_ai_portfolio(context, log, one);
    CHECK(plan.decision == Decision::Ranked);
    CHECK(plan.choice.selected_arms == std::vector{Arm::Default, Arm::GlobalRoute});
    CHECK(plan.scores[5].observed_families == 128);
    CHECK(plan.scores[5].mean == 1);
    CHECK(std::abs(plan.scores[2].mean - 0.5) < 1e-12);
    CHECK(plan.paired_families == 0);
    SECTION("Missing probabilities") {
        for (auto& trial : log) trial.actions[2].probability_ppm = 0;
    }
    SECTION("Invalid probability") {
        for (auto& trial : log) trial.actions[2].probability_ppm = 1000001;
    }
    SECTION("Probabilities disagree with the draw size") {
        for (auto& trial : log) trial.actions[5].probability_ppm = 500000;
    }
    SECTION("No observations of one action") { log.resize(128); }
    SECTION("An untried arm cannot have probability one") {
        log.resize(128);
        for (auto& trial : log) trial.actions[2].probability_ppm = 1000000;
    }
    SECTION("An unavailable arm has a probability") {
        for (auto& trial : log) trial.actions[1].probability_ppm = 1;
    }
    SECTION("Complete pairs take priority") {
        const auto pairs = history(context, Arm::PassRollback);
        log.insert(log.end(), pairs.begin(), pairs.end());
        CHECK(select_ai_portfolio(context, log, one).paired_families == pairs.size());
        CHECK(select_ai_portfolio(context, log, one).choice.selected_arms == std::vector{Arm::Default, Arm::PassRollback});
        return;
    }
    CHECK(select_ai_portfolio(context, log, one).decision == Decision::Insufficient);
}

TEST_CASE("Offline comparison isolates the full split and measures equal budgets", "[ai_portfolio]") {
    std::vector<AiPortfolioTrial> training;
    std::vector<AiPortfolioTrial> holdout;
    for (const std::string category : {"power", "RF", "mixed-signal", "dense digital"}) {
        auto context = target();
        context.category = category;
        context.family = "fresh-" + category;
        const auto log = history(context);
        training.insert(training.end(), log.begin(), log.end());
        holdout.push_back(paired(context));
    }
    // Include all fresh families in each training category. No revision may cross the split.
    for (const auto& board : holdout) {
        for (auto test : holdout) {
            test.context.category = board.context.category;
            training.push_back(paired(test.context, Arm::PassRollback));
        }
    }
    const auto evaluation = evaluate_ai_portfolio(holdout, training, one);
    REQUIRE(evaluation);
    CHECK(evaluation->improved);
    CHECK(evaluation->fixed_gap == 40);
    CHECK(evaluation->proposed_gap == 0);
    CHECK(evaluation->losses == 0);
    REQUIRE(evaluation->boards.size() == holdout.size());
    for (const auto& board : evaluation->boards) {
        CHECK(board.plan.paired_families == 24);
        REQUIRE(board.proposed.arms.size() == 2);
        CHECK(board.fixed.arms.size() == board.proposed.arms.size());
        CHECK(board.proposed.arms[0].kind == Arm::Default);
        CHECK(board.proposed.arms[0].expansions == 500);
        CHECK(board.proposed.arms[1].expansions == board.plan.reserved_expansions);
        CHECK(board.proposed.winner_routed == board.hindsight.oracle_routed);
        const auto& logged = board.proposed_trial.actions;
        CHECK(logged[0].probability_ppm == 1000000);
        CHECK(logged[5].probability_ppm == 1000000);
        REQUIRE(logged[5].outcome);
        CHECK(logged[5].outcome->expansions == 100);
        CHECK(logged[5].new_drc_violations == 0);
        CHECK(logged[2].probability_ppm == 0);
        CHECK_FALSE(logged[2].outcome);
        CHECK_FALSE(board.proposed_trial.context.family.empty());
    }
    holdout.front() = paired(holdout.front().context, Arm::PassRollback);
    const auto loss = evaluate_ai_portfolio(holdout, training, one);
    REQUIRE(loss);
    CHECK(loss->boards.front().plan.choice.selected_arms == evaluation->boards.front().plan.choice.selected_arms);
    CHECK(loss->losses == 1);
    CHECK(loss->proposed_gap < loss->fixed_gap);
    CHECK_FALSE(loss->improved);
}

TEST_CASE("Offline replay leaves the final choice and all rejections to item 135", "[ai_portfolio]") {
    const auto context = target();
    const auto training = history(context);
    std::vector holdout{paired(context)};
    auto& actions = holdout.front().actions;
    SECTION("A failed arm still spends a slot") { actions[5].outcome->verified = false; }
    SECTION("An arm that loses a pad can be the oracle but cannot win") { actions[5].outcome->lost_pad_connections = 1; }
    SECTION("Independent DRC failed") { actions[5].new_drc_violations = 1; }
    SECTION("Independent check absent") { actions[5].new_drc_violations = -1; }
    SECTION("Fewer connections") { actions[5].outcome->routed = 9; }
    const auto result = evaluate_ai_portfolio(holdout, training, one);
    REQUIRE(result);
    const auto& board = result->boards.front();
    CHECK(board.plan.decision == Decision::Ranked);
    CHECK(board.proposed.winner_index == 0);
    CHECK(board.proposed.winner_routed == 10);
    CHECK(board.proposed.rejected_arms.size() == 1);
    CHECK_FALSE(result->improved);
    if (actions[5].outcome->lost_pad_connections) CHECK(board.hindsight.oracle_routed == 20);
}

TEST_CASE("Offline comparison refuses missing pairs and never credits an unaffordable arm", "[ai_portfolio]") {
    const auto context = target();
    std::vector holdout{paired(context)};
    CHECK_FALSE(evaluate_ai_portfolio({}, {}, one));
    const auto no_slots = evaluate_ai_portfolio(holdout, {}, {true, 1, 99});
    REQUIRE(no_slots);
    CHECK(no_slots->boards.front().hindsight.oracle_routed == 10);
    CHECK_FALSE(no_slots->improved);
    holdout.front().actions[1].outcome.reset();
    CHECK_FALSE(evaluate_ai_portfolio(holdout, {}, one));
    holdout.front() = paired(context);
    holdout.front().context.unavailable.insert(Arm::GlobalRoute);
    CHECK_FALSE(evaluate_ai_portfolio(holdout, {}, one));
    holdout.front().actions[5] = {};
    const auto restricted = evaluate_ai_portfolio(holdout, {}, one);
    REQUIRE(restricted);
    CHECK(restricted->boards.front().hindsight.oracle_routed == 10);
}

}  // namespace
