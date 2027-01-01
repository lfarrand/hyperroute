// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "optimizer_fixture.hpp"
#include "kr/ai_routability.hpp"
#include "kr/audit_report.hpp"
#include "kr/native_board_model.hpp"
#include "kr/ai_autofix_studio_bridge.hpp"
#include <catch2/catch_test_macros.hpp>

namespace {
using namespace kr;
using namespace optimizer_fixture;
using enum pareto::Goal;

TEST_CASE("Optimize My Board verifies each native path and restores the exact design", "[824]") {
    for (auto goal : {OptimizePowerAndEmc, CloseRemainingOpens, ReduceThermalHotspots}) {
        auto live = board(goal == OptimizePowerAndEmc);
        auto p = project();
        auto o = options(goal);
        const auto original = live;
        const auto hash = live.sha256();
        const auto g = pareto::optimize(live, p, o);
        CAPTURE(static_cast<int>(goal), g.verified, g.front.size(), g.expansions, g.steps, g.refusals);
        CHECK(g.before_sha256 == hash);
        CHECK(g.after_sha256 == hash);
        CHECK(live == original);
        for (unsigned workers : {4u, 1u}) {
            o.threads = workers;
            auto repeat = pareto::optimize(live, p, o);
            CHECK(repeat.verified == g.verified);
            CHECK(repeat.steps == g.steps);
            CHECK(repeat.expansions == g.expansions);
            REQUIRE(repeat.front.size() == g.front.size());
            for (std::size_t i = 0; i < g.front.size(); ++i) {
                const auto& a = g.front[i];
                const auto& b = repeat.front[i];
                CHECK(a.path == b.path);
                CHECK(a.steps == b.steps);
                REQUIRE(a.replay);
                REQUIRE(b.replay);
                REQUIRE(a.replay->size() == a.steps.size());
                REQUIRE(a.replay->scrub(a.steps.size())->pcb == a.edit.replacement);
                for (std::size_t step = 0; step <= a.steps.size(); ++step)
                    CHECK(a.replay->scrub(step)->timeline_sha256 == b.replay->scrub(step)->timeline_sha256);
                CHECK(a.delta == b.delta);
                CHECK(a.evidence.json() == b.evidence.json());
                CHECK(a.edit.replacement == b.edit.replacement);
            }
        }
        CHECK(g.verified >= 3);
        CHECK(g.verified <= 5);
        CHECK_FALSE(g.front.empty());
        for (const auto& c : g.front) {
            REQUIRE(c.steps.size() >= 2);
            REQUIRE(c.delta == c.result - c.baseline);
            REQUIRE(c.result.drc_violations == 0);
            REQUIRE(c.delta.unrouted_opens <= 0);
            if (goal == CloseRemainingOpens) CHECK(c.delta.unrouted_opens == -1);
            if (goal == ReduceThermalHotspots) CHECK(c.delta.max_temp_c < 0);
            if (goal == OptimizePowerAndEmc) CHECK(c.delta.bypass_mm < 0);
            for (const auto& other : g.front) CHECK_FALSE(pareto::dominates(other.result, c.result));
            ai_provenance::ReviewLedger ledger;
            auto review = [&] {
                return ai_autofix_studio::AutoFix::preview_edit(live, c.edit, p, pareto::optimization_turn(live, o), ledger);
            };
            auto reject = review();
            REQUIRE(reject.reject(live, "Engineer"));
            REQUIRE(live.sha256() == hash);
            auto ghost = review();
            REQUIRE(ghost.delta().json() == c.evidence.json());
            REQUIRE_FALSE(ghost.geometry().before.empty());
            REQUIRE_FALSE(ghost.geometry().after.empty());
            REQUIRE(ghost.accept(live, p, "Engineer"));
            REQUIRE(live.pcb == c.edit.replacement);
            REQUIRE(ghost.undo(live, "Engineer"));
            REQUIRE(live == original);
            REQUIRE(live.sha256() == hash);
            CHECK_FALSE(ghost.undo(live, "Engineer"));
        }
    }
}
TEST_CASE("A native clearance fault removes the whole path", "[824]") {
    auto d = board(true);
    d.pcb.pop_back();
    d.pcb += R"((footprint "Stop"(layer "F.Cu")(at 15 35.39)(property "Reference" "TP1")
        (pad "1" smd rect(at 0 0)(size 0.2 0.2)(layers "F.Cu")(net "STOP")))))";
    auto g = pareto::optimize(d, project(), options(OptimizePowerAndEmc));
    CAPTURE(g.refusals, g.verified, g.pruned_drc);
    REQUIRE(g.pruned_drc == 2);
    REQUIRE(g.verified == 3);
    REQUIRE_FALSE(g.front.empty());
    for (const auto& c : g.front) {
        CHECK(c.path < 3);
        CHECK(c.evidence.drc_after == 0);
        CHECK(c.evidence.drc_before == 0);
    }
}

TEST_CASE("The local search stops before the next step or node", "[824]") {
    auto d = board();
    auto p = project();
    auto o = options(CloseRemainingOpens);
    for (unsigned cap : {0u, 1u, 5u}) {
        o.limits.max_steps = cap;
        auto steps = pareto::optimize(d, p, o);
        REQUIRE(steps.steps == cap);
        CHECK(steps.exhausted == 5);
        CHECK(steps.front.empty());
        o.limits.max_steps = 10;
        o.limits.max_expansions = cap;
        auto nodes = pareto::optimize(d, p, o);
        CHECK(nodes.expansions == cap);
        CHECK(nodes.exhausted == 5);
        CHECK(nodes.front.empty());
    }
    o.limits.max_expansions = 100;
    auto full = pareto::optimize(d, p, o);
    CHECK(full.expansions > 5);
    CHECK(full.verified > full.front.size());
    o.limits.goal = OptimizePowerAndEmc;
    o.supply.clear();
    CHECK_THROWS(pareto::optimize(d, p, o));
    o = options(OptimizePowerAndEmc);
    o.supply = "Missing";
    CHECK(pareto::optimize(d, p, o).front.empty());
    p.models = [](const auto&) { return GhostModels{}; };
    CHECK_THROWS(pareto::optimize(d, p, o));
}

TEST_CASE("An approved GNN supplies the congestion tiles for the native open", "[824]") {
    auto d = board();
    auto p = project();
    auto o = options(CloseRemainingOpens);
    std::vector<routability::Example> training;
    for (int i : {0, 1, 2}) {
        auto sample = i == 2 ? board(true) : d;
        if (i == 1) {
            sample.pcb.pop_back();
            sample.pcb += R"((segment(start 20 20)(end 40 20)(width 0.2)(layer "F.Cu")(net "DATA"))))";
        }
        auto m = make_native_board_for_routing(read_kicad_input(sample.pcb, "train.kicad_pcb"),
                                               parse_kicad_project_rules(p.project_json));
        auto grade = grade_kicad_pcb(m.pcb, &m.rules);
        auto& e = training.emplace_back();
        e.family = "two pads";
        e.allow_training = true;
        e.board = std::move(m.board);
        auto& outcome = e.outcome;
        outcome.input_sha256 = e.input_sha256 = input_sha256(sample.pcb);
        outcome.budget = o.limits.max_expansions;
        auto input = routability::predict(e.board, outcome.budget);
        outcome.feature_sha256 = input.feature_sha256;
        outcome.open_connections = grade.unrouted_connections;
        outcome.overflow = 0;
        outcome.new_drc = grade.drc_violations;
        // Label only the tile at U1.1 on the front layer.
        outcome.hotspots.resize(input.congestion.size());
        outcome.hotspots[5 * routability::side + 3] = grade.unrouted_connections > 0;
    }
    o.weights = routability::compare(training, {}, o.limits.max_expansions).trials.at(routability::Arm::Gnn).weights;
    CHECK_THROWS(pareto::optimize(d, p, o));
    o.approved_sha256 = input_sha256(o.weights);
    const auto g = pareto::optimize(d, p, o);
    CHECK(g.learned_map);
    CHECK_FALSE(g.front.empty());
}

TEST_CASE("Missing evidence and incomplete moves cannot reach Ghost Diff", "[824]") {
    auto d = board();
    auto p = project();
    auto o = options(OptimizePowerAndEmc);
    d.pcb = assisted_fixture::replace(d.pcb,
        R"((segment(start 5 40)(end 35 40)(width 0.2)(layer "B.Cu")(net "GND")))", "");
    CHECK(pareto::optimize(d, p, o).front.empty());
    d = board(true);
    o.limits.max_steps = 10;
    auto partial = pareto::optimize(d, p, o);
    CHECK(partial.exhausted == 3);
    CHECK(partial.verified == 2);
    for (const auto& c : partial.front) CHECK(c.path % 2 == 1);
    auto missing = p;
    missing.models = [&, source = p.models](const GhostDesign& copy) {
        return copy == d ? source(copy) : GhostModels{};
    };
    auto failed = pareto::optimize(d, missing, o);
    CHECK(failed.front.empty());
    CHECK(failed.refusals.size() == 5);
    d.pcb = assisted_fixture::replace(d.pcb, R"("U1")", R"("U2")");
    CHECK_THROWS(pareto::optimize(d, p, o));
    o = options(CloseRemainingOpens);
    d = board();
    d.pcb = assisted_fixture::replace(d.pcb, "(at 20 20)", "(at 20 20)(locked yes)");
    auto locked = pareto::optimize(d, p, o);
    CHECK(locked.front.empty());
    CHECK(locked.refusals.size() == 5);
}

TEST_CASE("A blocked direct route takes a legal detour", "[824]") {
    auto d = board();
    d.pcb.pop_back();
    d.pcb += R"((segment(start 30 19.8)(end 30 20.2)(width 0.2)(layer "F.Cu")(net "STOP"))))";
    auto g = pareto::optimize(d, project(), options(CloseRemainingOpens));
    CAPTURE(g.refusals);
    REQUIRE_FALSE(g.front.empty());
    for (const auto& c : g.front) {
        auto pcb = read_kicad_pcb(c.edit.replacement);
        CHECK(pcb.segments_on_net("DATA").size() >= 2);
        CHECK(c.delta.unrouted_opens == -1);
    }
}

TEST_CASE("Every SI and EMC objective participates in dominance", "[824]") {
    pareto::Score a, b;
    b.si_peak = .02;
    CHECK(pareto::dominates(a, b));
    a.unassessed_emc = 1;
    CHECK_FALSE(pareto::dominates(a, b));
    CHECK_FALSE(pareto::dominates(b, a));
    CHECK((b - a).si_peak == .02);
    CHECK((b - a).unassessed_emc == -1);
}
} // namespace
