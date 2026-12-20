// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <sstream>
#include <stdexcept>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/length_match.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using namespace krtest;

namespace {

Board bus_board(bool tee = false) {
    BoardSpec spec;
    spec.comps = {{"SMD1", "S", 2000, 5000}, {"SMD1", "A", 18000, 5000}, {"SMD1", "B", 10000, 8000}};
    if (tee) {
        spec.nets = {{"CLK", {"B-1", "S-1", "A-1"}}};
    } else {
        spec.comps[1].x = 6000;
        spec.comps[2].y = 5000;
        spec.comps.push_back({"SMD1", "C", 14000, 5000});
        spec.comps.push_back({"SMD1", "D", 18000, 5000});
        spec.nets = {{"CLK", {"D-1", "B-1", "A-1", "S-1", "C-1"}}};
    }
    auto board = read_dsn(make_dsn(spec));
    board.nets.at(0).class_name = "BUS";
    return board;
}

RoutingPlan bus_plan() {
    RoutingPlan plan;
    plan.stages.push_back({"route", PlanStageKind::Route, true, false, false, RouteStageParams{}});
    plan.pin_constraints.push_back({"CLK", "", "chain", {"S", "A", "B", "C", "D"}, "", 0.0,
                                    {{"A", "C", 48, 49}}});
    return plan;
}

// Supply copper directly. No connection search runs in an offline case.
PlanExecutionReport inspect(const Board& board, const RoutingPlan& plan, const NetRoute& copper,
                            int threads = 1) {
    RoutingPlanRunnerOptions options;
    options.threads_override = threads;
    RoutingPlanRunner runner(options);
    runner.set_stage_handler(PlanStageKind::Route, [&](const PlanStage&, PlanStageContext& ctx) {
        ctx.result.nets.resize(board.nets.size());
        ctx.result.nets[0] = copper;
        ctx.has_routed = true;
        return PlanStageOutcome{};
    });
    return runner.run(board, plan);
}

}  // namespace

TEST_CASE("Pin constraints round trip and reject contradictions before search", "[pin_offline]") {
    auto plan = bus_plan();
    auto& c = plan.pin_constraints.front();
    auto board = bus_board();
    const auto json = serialize_routing_plan_json(plan);
    const auto parsed = parse_routing_plan_json(json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);
    SECTION("repeated pin") { c.order[2] = "A"; }
    SECTION("two aliases for one pin") { c.order[2] = "A-1"; }
    SECTION("missing pin") { c.order.pop_back(); }
    SECTION("unknown pin") { c.order.back() = "X"; }
    SECTION("two selectors") { c.class_name = "BUS"; }
    SECTION("overlap") {
        auto other = c;
        other.net.clear();
        other.class_name = "BUS";
        plan.pin_constraints.push_back(other);
    }
    SECTION("star and explicit order") { c.topology = "star"; c.hub = "S"; }
    SECTION("unknown topology") { c.topology = "ring"; }
    SECTION("negative stub") { c.max_stub_mm = -1; }
    SECTION("reversed bounds") { c.delays[0].max_ps = 4; }
    SECTION("duplicate reversed pair") { c.delays.push_back({"C", "A", 10, 20}); }
    SECTION("unmatched class") { c.net.clear(); c.class_name = "MISSING"; }
    SECTION("blank selector cannot hide a second selector") {
        auto bad = json;
        bad.insert(bad.find("\"net\""), "\"class\": \"\", ");
        const auto result = parse_routing_plan_json(bad);
        REQUIRE_FALSE(result.ok);
        CHECK(result.errors.at(0).path == "pin_constraints[0].class");
        return;
    }
    SECTION("unknown JSON field") {
        auto bad = json;
        bad.replace(bad.find("min_ps"), 6, "min_ns");
        const auto result = parse_routing_plan_json(bad);
        REQUIRE_FALSE(result.ok);
        REQUIRE_FALSE(result.errors.empty());
        CHECK(result.errors.front().path == "pin_constraints[0].delays[0].min_ns");
        return;
    }
    const auto report = inspect(board, plan, {});
    REQUIRE_FALSE(report.validation_errors.empty());
    CHECK(report.validation_errors.front().path.find("pin_constraints[") == 0);
    CHECK(report.stages.empty());
    CHECK_FALSE(report.ok);
}

TEST_CASE("Pin order replaces DSN order only on the selected class", "[pin_offline]") {
    auto board = bus_board();
    auto plan = bus_plan();
    auto& c = plan.pin_constraints.front();
    c.net.clear();
    c.class_name = "BUS";
    board.nets.emplace_back().name = "OTHER";
    RoutingPlanRunner runner;
    bool called = false;
    runner.set_stage_handler(PlanStageKind::Route, [&](const PlanStage&, PlanStageContext& ctx) {
        called = true;
        REQUIRE(ctx.options.pin_trees.size() == 2);
        CHECK(ctx.options.pin_trees[1].order.empty());
        const auto& tree = ctx.options.pin_trees[0];
        REQUIRE(tree.order.size() == 5);
        for (std::size_t i = 0; i < tree.order.size(); ++i)
            CHECK(board.pads.at(board.nets[0].pads.at(tree.order[i])).ref == c.order[i]);
        return PlanStageOutcome{};
    });
    const auto report = runner.run(board, plan);
    CHECK(report.validation_errors.empty());
    CHECK(called);
}

TEST_CASE("Four load fly-by measures the requested subpath and each tap", "[pin_offline]") {
    auto plan = bus_plan();
    auto board = bus_board();
    NetRoute copper;
    copper.wires.push_back({0, 250, {{2000, 5000}, {18000, 5000}}});
    const auto good = inspect(board, plan, copper);
    REQUIRE(good.ok);
    REQUIRE(good.pin_audits.size() == 1);
    CHECK(copper_connected(board, good.result, 0));
    CHECK(good.final_metrics.drc_violations == 0);
    const auto& audit = good.pin_audits.front();
    REQUIRE(audit.stubs_mm.size() == 3);
    for (const auto& stub : audit.stubs_mm) CHECK(stub.second == 0);
    REQUIRE(audit.delays.size() == 1);
    CHECK(audit.delays.front().ps == Catch::Approx(8 * estimated_fr4_ps_per_mm(true)));
    const auto text = format_plan_report_json(good, false);
    CHECK(text.find("estimated_fr4") != std::string::npos);
    CHECK(format_plan_report_json(inspect(board, plan, copper, 4), false) == text);
    auto& c = plan.pin_constraints.front();
    SECTION("order") { std::swap(c.order[1], c.order[2]); }
    SECTION("delay") { c.delays.front().min_ps = 49; }
    SECTION("broken path") { copper.wires.clear(); }
    SECTION("ambiguous path") { copper.wires.push_back({0, 250, {{6000, 5000}, {8000, 7000}, {10000, 5000}}}); }
    SECTION("two straight tracks join the same pads") {
        copper.wires.push_back({0, 250, {{2000, 5400}, {6000, 5400}}});
    }
    SECTION("the same track appears in both directions") {
        copper.wires.push_back({0, 250, {{6000, 5000}, {2000, 5000}}});
        CHECK(inspect(board, plan, copper).ok);
        return;
    }
    SECTION("star with a shared arm") { c = {"CLK", "", "star", {}, "S", {}, {}}; }
    SECTION("unconstrained plans omit the new fields") {
        plan.pin_constraints.clear();
        CHECK(serialize_routing_plan_json(plan).find("pin_constraints") == std::string::npos);
        const auto plain = inspect(board, plan, copper);
        CHECK(plain.ok);
        CHECK(format_plan_report_json(plain, false).find("pin_audits") == std::string::npos);
        return;
    }
    const auto bad = inspect(board, plan, copper);
    REQUIRE(bad.verdict == PlanVerdict::Incomplete);
    REQUIRE(bad.pin_audits.size() == 1);
    CHECK_FALSE(bad.pin_audits.front().violations.empty());
}

TEST_CASE("Tee and star arms use the actual junction and the named hub", "[pin_offline]") {
    auto board = bus_board(true);
    auto plan = bus_plan();
    auto& c = plan.pin_constraints.front();
    c = {"", "BUS", "tee", {"S", "A", "B"}, "", 8.0, {{"A", "B", 66, 67}}};
    NetRoute copper;
    copper.wires = {{0, 250, {{2000, 5000}, {18000, 5000}}},
                    {0, 250, {{10000, 5000}, {10000, 8000}}}};
    const auto tee = inspect(board, plan, copper);
    REQUIRE(tee.ok);
    REQUIRE(tee.pin_audits.size() == 1);
    REQUIRE(tee.pin_audits.front().stubs_mm.size() == 2);
    CHECK(tee.pin_audits.front().stubs_mm[0].second == 8);
    CHECK(tee.pin_audits.front().stubs_mm[1].second == 3);
    c.max_stub_mm = 7.99;
    const auto too_long = inspect(board, plan, copper);
    REQUIRE_FALSE(too_long.ok);
    REQUIRE(too_long.pin_audits.at(0).violations.size() == 1);
    CHECK(too_long.pin_audits.at(0).violations.front().find("A-1") != std::string::npos);
    copper.wires[1].pts.front() = {2000, 5000};
    c.max_stub_mm.reset();
    c.delays.clear();
    CHECK_FALSE(inspect(board, plan, copper).ok);
    c = {"CLK", "", "star", {}, "S-1", {}, {}};
    CHECK(inspect(board, plan, copper).ok);
    CHECK(parse_routing_plan_json(serialize_routing_plan_json(plan)).plan == plan);
}

TEST_CASE("A shared trunk cannot round a stub above its limit", "[pin_offline]") {
    const auto board = bus_board(true);
    auto plan = bus_plan();
    auto& c = plan.pin_constraints.front();
    c = {"CLK", "", "chain", {"S", "B", "A"}, "", 3.3, {}};
    NetRoute copper;
    // The trunk to the tap is 8.3 mm. (8.3 + 3.3) - 8.3 rounds above 3.3.
    copper.wires = {{0, 250, {{2000, 5000}, {6000, 5000}, {6000, 4700}, {10000, 4700}}},
                    {0, 250, {{10000, 4700}, {14000, 4700}, {14000, 5000}, {18000, 5000}}},
                    {0, 250, {{10000, 4700}, {10000, 8000}}}};
    const auto report = inspect(board, plan, copper);
    REQUIRE(report.ok);
    CHECK(report.pin_audits.at(0).stubs_mm.at(0).second == 3.3);
    c.max_stub_mm = 3.299;
    const auto shorter = inspect(board, plan, copper);
    CHECK_FALSE(shorter.ok);
    CHECK(shorter.pin_audits.at(0).violations.at(0) == "stub exceeds max_stub_mm at B-1");
}

TEST_CASE("The pin audit includes retained tracks and via barrels", "[pin_offline]") {
    auto board = bus_board(true);
    auto plan = bus_plan();
    plan.pin_constraints.front() = {"CLK", "", "chain", {"S", "B", "A"}, "", 3.0, {{"S", "A", 98, 100}}};
    board.fixed_wires.push_back({0, 0, 250, {{2000, 5000}, {10000, 5000}}});
    NetRoute copper;
    copper.wires = {{0, 250, {{10000, 5000}, {18000, 5000}}},
                    {0, 250, {{10000, 5000}, {10000, 8000}}}};
    auto report = inspect(board, plan, copper);
    REQUIRE(report.pin_audits.size() == 1);
    REQUIRE(report.pin_audits.front().stubs_mm.size() == 1);
    CHECK(report.pin_audits.front().stubs_mm.front().second == 3);
    CHECK_FALSE(report.ok);
    copper.wires[0].pts = {{16000, 5000}, {18000, 5000}};
    copper.wires.push_back({1, 250, {{10000, 5000}, {16000, 5000}}});
    copper.vias = {{0, {10000, 5000}}, {0, {16000, 5000}}};
    report = inspect(board, plan, copper);
    REQUIRE(report.pin_audits.at(0).delays.size() == 1);
    CHECK(report.pin_audits.at(0).delays[0].ps ==
          Catch::Approx(16 * estimated_fr4_ps_per_mm(true) + 3.2 * estimated_fr4_ps_per_mm(false)));
}

TEST_CASE("Ordered routing keeps the fly-by, hub and tee across thread counts", "[pin_route]") {
    auto board = bus_board();
    auto plan = bus_plan();
    SECTION("four loads in a chain") {
        // The router can end a track anywhere on a pad. Allow for pad width.
        plan.pin_constraints.front().delays.front().min_ps = 30;
    }
    SECTION("hub") {
        board = bus_board(true);
        plan.pin_constraints.front() = {"CLK", "", "star", {}, "S", {}, {}};
    }
    SECTION("tee") {
        board = bus_board(true);
        plan.pin_constraints.front() = {"CLK", "", "tee", {"S", "A", "B"}, "", 10, {}};
    }
    SECTION("no constraint") { plan.pin_constraints.clear(); }
    std::string session, canonical;
    for (int threads : {1, 4}) {
        RoutingPlanRunnerOptions options;
        options.threads_override = threads;
        const auto report = RoutingPlanRunner(options).run(board, plan);
        INFO(format_plan_report_json(report, false));
        REQUIRE(report.ok);
        CHECK(report.final_metrics.drc_violations == 0);
        CHECK(copper_connected(board, report.result, 0));
        CHECK(report.pin_audits.size() == plan.pin_constraints.size());
        std::ostringstream os;
        write_ses(os, board, report.result, "pins.ses", "pins.dsn");
        if (threads == 1) {
            session = os.str();
            canonical = format_plan_report_json(report, false);
        } else {
            CHECK(session == os.str());
            CHECK(canonical == format_plan_report_json(report, false));
        }
    }
}

TEST_CASE("Ordered routing enforces non-natural chain order, 4-load star and limit failures", "[pin_route]") {
    SECTION("non-natural chain order") {
        BoardSpec spec;
        spec.w = 24000;
        spec.h = 14000;
        spec.comps = {{"SMD1", "S", 2000, 7000},  {"SMD1", "A", 6000, 4000},
                      {"SMD1", "B", 10000, 10000}, {"SMD1", "C", 14000, 4000},
                      {"SMD1", "D", 18000, 7000}};
        spec.nets = {{"CLK", {"S-1", "A-1", "B-1", "C-1", "D-1"}}};
        const auto board = read_dsn(make_dsn(spec));
        RoutingPlan plan;
        plan.stages.push_back({"route", PlanStageKind::Route, true, false, false, RouteStageParams{}});
        plan.pin_constraints.push_back({"CLK", "", "chain", {"S", "B", "A", "C", "D"}, "", 0.5, {}});
        std::string session;
        for (int threads : {1, 4}) {
            RoutingPlanRunnerOptions options;
            options.threads_override = threads;
            const auto report = RoutingPlanRunner(options).run(board, plan);
            INFO(format_plan_report_json(report, false));
            REQUIRE(report.ok);
            CHECK(report.verdict == PlanVerdict::CompleteClean);
            CHECK(report.final_metrics.drc_violations == 0);
            CHECK(copper_connected(board, report.result, 0));
            REQUIRE(report.pin_audits.size() == 1);
            CHECK(report.pin_audits[0].violations.empty());
            std::ostringstream os;
            write_ses(os, board, report.result, "pins.ses", "pins.dsn");
            if (threads == 1) session = os.str();
            else CHECK(session == os.str());
        }
    }
    SECTION("four-load star around central hub") {
        BoardSpec spec;
        spec.w = 24000;
        spec.h = 14000;
        spec.comps = {{"SMD1", "S", 12000, 7000}, {"SMD1", "A", 4000, 3000},
                      {"SMD1", "B", 20000, 3000}, {"SMD1", "C", 4000, 11000},
                      {"SMD1", "D", 20000, 11000}};
        spec.nets = {{"CLK", {"S-1", "A-1", "B-1", "C-1", "D-1"}}};
        const auto board = read_dsn(make_dsn(spec));
        RoutingPlan plan;
        plan.stages.push_back({"route", PlanStageKind::Route, true, false, false, RouteStageParams{}});
        plan.pin_constraints.push_back({"CLK", "", "star", {}, "S", 15.0, {}});
        std::string session;
        for (int threads : {1, 4}) {
            RoutingPlanRunnerOptions options;
            options.threads_override = threads;
            const auto report = RoutingPlanRunner(options).run(board, plan);
            INFO(format_plan_report_json(report, false));
            REQUIRE(report.ok);
            CHECK(report.verdict == PlanVerdict::CompleteClean);
            CHECK(report.final_metrics.drc_violations == 0);
            CHECK(copper_connected(board, report.result, 0));
            REQUIRE(report.pin_audits.size() == 1);
            CHECK(report.pin_audits[0].violations.empty());
            CHECK(report.pin_audits[0].stubs_mm.size() == 4);
            std::ostringstream os;
            write_ses(os, board, report.result, "pins.ses", "pins.dsn");
            if (threads == 1) session = os.str();
            else CHECK(session == os.str());
        }
    }
    SECTION("live delay failure and stub failure prevent clean verdict") {
        const auto board = bus_board(true);
        auto plan = bus_plan();
        plan.pin_constraints.front() = {"CLK", "", "tee", {"S", "A", "B"}, "", 1.0, {{"A", "B", 1, 2}}};
        RoutingPlanRunnerOptions options;
        options.threads_override = 1;
        const auto report = RoutingPlanRunner(options).run(board, plan);
        REQUIRE_FALSE(report.ok);
        CHECK(report.verdict == PlanVerdict::Incomplete);
        CHECK(report.final_metrics.drc_violations == 0);
        CHECK(copper_connected(board, report.result, 0));
        REQUIRE(report.pin_audits.size() == 1);
        CHECK(report.pin_audits[0].violations.size() >= 2);
    }
}

TEST_CASE("Pin audit checks final copper after stage rollback", "[pin_route]") {
    const auto board = bus_board();
    auto plan = bus_plan();
    plan.pin_constraints.front().delays.front().min_ps = 30;
    plan.stages.push_back({"second", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{}});

    SECTION("rolled-back stage restores valid constrained copper") {
        std::string session;
        for (int threads : {1, 4}) {
            RoutingPlanRunnerOptions options;
            options.threads_override = threads;
            RoutingPlanRunner runner(options);
            runner.set_stage_id_handler("second", [](const PlanStage&, PlanStageContext& ctx) {
                ctx.result.nets.at(0).wires.clear();
                ctx.result.nets.at(0).vias.clear();
                PlanStageOutcome out;
                out.ok = false;
                out.error = "simulated cleanup failure";
                return out;
            });
            const auto report = runner.run(board, plan);
            INFO(format_plan_report_json(report, false));
            REQUIRE(report.ok);
            CHECK(report.verdict == PlanVerdict::CompleteEscalated);
            CHECK(report.stages_rolled_back == 1);
            CHECK(report.final_metrics.drc_violations == 0);
            CHECK(copper_connected(board, report.result, 0));
            REQUIRE(report.pin_audits.size() == 1);
            CHECK(report.pin_audits[0].violations.empty());
            std::ostringstream os;
            write_ses(os, board, report.result, "pins.ses", "pins.dsn");
            if (threads == 1) session = os.str();
            else CHECK(session == os.str());
        }
    }
    SECTION("unrolled-back stage that breaks order fails the final audit") {
        plan.stages.back().rollback_on_regression = false;
        RoutingPlanRunnerOptions options;
        options.threads_override = 1;
        RoutingPlanRunner runner(options);
        runner.set_stage_id_handler("second", [](const PlanStage&, PlanStageContext& ctx) {
            // Reconnect in wrong order S -> B -> A -> C -> D (still connected, 0 DRC, wrong order).
            NetRoute bad;
            bad.wires = {{0, 250, {{2000, 5000}, {2000, 7000}, {10000, 7000}, {10000, 5000}}},
                         {0, 250, {{10000, 5000}, {6000, 5000}}},
                         {0, 250, {{6000, 5000}, {6000, 3000}, {14000, 3000}, {14000, 5000}}},
                         {0, 250, {{14000, 5000}, {18000, 5000}}}};
            ctx.result.nets.at(0) = bad;
            return PlanStageOutcome{};
        });
        const auto report = runner.run(board, plan);
        INFO(format_plan_report_json(report, false));
        REQUIRE_FALSE(report.ok);
        CHECK(report.verdict == PlanVerdict::Incomplete);
        CHECK(report.stages_rolled_back == 0);
        CHECK(report.final_metrics.drc_violations == 0);
        CHECK(copper_connected(board, report.result, 0));
        REQUIRE(report.pin_audits.size() == 1);
        CHECK_FALSE(report.pin_audits[0].violations.empty());
    }
}
