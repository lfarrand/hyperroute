// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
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

Board bus_board(bool tee = false, int layers = 2) {
    BoardSpec spec;
    spec.layers = layers;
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
                            int threads = 1, std::optional<KiCadStackup> stack = {}) {
    RoutingPlanRunnerOptions options;
    options.base_options.stackup = std::move(stack);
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
    const auto plugin = parse_routing_plan_json(serialize_plugin_routing_plan_json(plan));
    REQUIRE(plugin.ok);
    CHECK(plugin.plan.pin_constraints == plan.pin_constraints);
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
    CHECK(good.pin_delay_warnings.size() == 1);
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

TEST_CASE("One missing-stackup warning covers every net in a class", "[pin_offline]") {
    BoardSpec spec;
    spec.comps = {{"SMD2", "S", 5000, 5000}, {"SMD2", "A", 5000, 9000}};
    spec.nets = {{"D0", {"S-1", "A-1"}}, {"D1", {"S-2", "A-2"}}};
    auto board = read_dsn(make_dsn(spec));
    for (auto& net : board.nets) net.class_name = "BUS";
    auto plan = bus_plan();
    plan.pin_constraints.front() = {"", "BUS", "chain", {"S", "A"}, "", {}, {{"S", "A", 0, 40}}};
    board.fixed_wires.push_back({1, 0, 250, {{6000, 5000}, {6000, 9000}}});
    NetRoute copper;
    copper.wires.push_back({0, 250, {{4000, 5000}, {4000, 9000}}});
    const auto report = inspect(board, plan, copper);
    REQUIRE(report.pin_audits.size() == 2);
    for (const auto& audit : report.pin_audits) {
        REQUIRE(audit.delays.size() == 1);
        CHECK(audit.delays.front().ps == Catch::Approx(4 * estimated_fr4_ps_per_mm(true)));
    }
    CHECK(report.pin_delay_warnings.size() == 1);
    const auto json = format_plan_report_json(report, false);
    const auto warning = json.find("Missing, incomplete or mismatched stackup");
    REQUIRE(warning != std::string::npos);
    CHECK(json.find("Missing, incomplete or mismatched stackup", warning + 1) == std::string::npos);
}

TEST_CASE("Pin delays use track width and stackup, with a single board fallback", "[pin_offline]") {
    auto board = bus_board(false, 4);
    auto plan = bus_plan();
    auto stack = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator test)
        (layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (2 "In2.Cu" signal) (31 "B.Cu" signal))
        (setup (stackup
          (layer "F.Cu" (type "copper") (thickness 0.0001))
          (layer "dielectric 1" (type "prepreg") (thickness 0.1) (epsilon_r 10))
          (layer "In1.Cu" (type "copper") (thickness 0.018))
          (layer "dielectric 2" (type "core") (thickness 0.6) (epsilon_r 2.8))
          (layer "In2.Cu" (type "copper") (thickness 0.035))
          (layer "dielectric 3" (type "prepreg") (thickness 0.2) (epsilon_r 2.8))
          (layer "B.Cu" (type "copper") (thickness 0.035))))))").stackup;
    NetRoute copper;
    copper.wires.push_back({0, 100, {{2000, 5000}, {18000, 5000}}});
    auto measure = [&]() {
        auto report = inspect(board, plan, copper, 1, stack);
        REQUIRE(report.pin_audits.size() == 1);
        REQUIRE(report.pin_audits.front().delays.size() == 1);
        return report.pin_audits.front().delays.front().ps;
    };
    SECTION("Steer 3.5 table 1, independent approximation (16), thin microstrip, er=10") {
        for (const auto& [width, published_er] :
             std::vector<std::pair<double, double>>{{10, 5.909}, {100, 6.748}, {1000, 8.534}}) {
            copper.wires.front().width = width;
            const double ps = measure();
            const double ref = 8 * std::sqrt(published_er) / 0.299792458;
            CAPTURE(width, ps, ref);
            CHECK(std::abs(ps / ref - 1) < 0.05);
        }
        auto report = inspect(board, plan, copper, 1, stack);
        const auto json = format_plan_report_json(report, false);
        CHECK(json.find("hammerstad_jensen_microstrip") != std::string::npos);
        CHECK(json.find("tem_stripline") != std::string::npos);
        CHECK(report.pin_delay_layers.size() == 4);
        CHECK(report.pin_delay_warnings.empty());
        CHECK(json == format_plan_report_json(inspect(board, plan, copper, 4, stack), false));
    }
    SECTION("an inclusive window follows the physical delay, including stacked plies") {
        auto& core = stack.dielectrics.front();
        core.thickness_um = 50;
        core.epsilon_r = 8;
        auto ply = core;
        ply.sublayer_index = 1;
        ply.epsilon_r = 12;
        stack.dielectrics.push_back(ply);
        const double expected = 8 * microstrip_ps_per_mm(100, 100, 0.1, 10);
        auto& window = plan.pin_constraints.front().delays.front();
        window.min_ps = window.max_ps = expected;
        const auto report = inspect(board, plan, copper, 1, stack);
        CHECK(report.pin_delay_model == "physical_stackup");
        CHECK(report.pin_audits.at(0).violations.empty());
        CHECK_FALSE(inspect(board, plan, copper).pin_audits.at(0).violations.empty());
    }
    SECTION("outer tracks follow their own dielectric and foil when the stack is reversed") {
        auto on_face = [&](int layer) {
            for (auto& pad : board.pads)
                for (auto& c : pad.copper) c.layer = layer;
            copper.wires.front().layer = layer;
            return measure();
        };
        const double front = on_face(0);
        const double back = on_face(3);
        REQUIRE(front > back);
        CHECK(back == Catch::Approx(8 * microstrip_ps_per_mm(100, 200, 35, 2.8)));
        std::swap(stack.dielectrics.front().thickness_um, stack.dielectrics.back().thickness_um);
        std::swap(stack.dielectrics.front().epsilon_r, stack.dielectrics.back().epsilon_r);
        std::swap(stack.copper_layers.front().thickness_um, stack.copper_layers.back().thickness_um);
        CHECK(on_face(0) == Catch::Approx(back));
        CHECK(on_face(3) == Catch::Approx(front));
    }
    SECTION("a contained wide trace breaks the 54 ps window in both orders") {
        for (auto& c : stack.copper_layers) c.thickness_um = 35;
        stack.dielectrics.front().thickness_um = 200;
        stack.dielectrics.front().epsilon_r = 6;
        auto& window = plan.pin_constraints.front().delays.front();
        window.min_ps = 0;
        window.max_ps = 54;
        copper.wires.push_back({0, 1000, {{6500, 5000}, {13500, 5000}}});
        for (int order = 0; order < 2; ++order) {
            CAPTURE(order);
            const auto report = inspect(board, plan, copper, 1, stack);
            const auto& audit = report.pin_audits.at(0);
            CHECK(audit.delays.at(0).ps == Catch::Approx(57.329674).margin(1e-6));
            REQUIRE(audit.violations.size() == 1);
            CHECK(audit.violations.front().find("delay outside window") != std::string::npos);
            std::swap(copper.wires[0], copper.wires[1]);
        }
    }
    SECTION("a saved plugin delay window passes only with the physical stackup") {
        auto& window = plan.pin_constraints.front().delays.front();
        window.min_ps = 60;
        window.max_ps = 80;
        const auto saved = parse_routing_plan_json(serialize_plugin_routing_plan_json(plan));
        REQUIRE(saved.ok);
        const auto physical = inspect(board, saved.plan, copper, 1, stack);
        const auto fallback = inspect(board, saved.plan, copper);
        CHECK(physical.pin_audits.at(0).delays.at(0).ps > 60);
        CHECK(physical.pin_audits.at(0).violations.empty());
        CHECK(fallback.pin_audits.at(0).delays.at(0).ps < 60);
        CHECK(fallback.pin_audits.at(0).violations.at(0).find("delay outside window") != std::string::npos);
    }
    SECTION("collinear copper uses the widest trace on each shared interval") {
        const double narrow = microstrip_ps_per_mm(100, 100, 0.1, 10);
        const double wide = microstrip_ps_per_mm(1000, 100, 0.1, 10);
        for (bool exact : {false, true}) {
            // The measured path runs from A at 6 mm to C at 14 mm.
            // For a partial overlap only 10..12 mm appears in both wires.
            const RoutedWire thin{0, 100, {{2000, 5000}, {exact ? 18000.0 : 12000.0, 5000}}};
            const RoutedWire thick{0, 1000, {{18000, 5000}, {exact ? 2000.0 : 10000.0, 5000}}};
            const double expected = exact ? 8 * wide : 4 * (narrow + wide);
            auto& window = plan.pin_constraints.front().delays.front();
            window.min_ps = expected - 0.01;
            window.max_ps = expected + 0.01;
            for (bool reverse : {false, true}) {
                for (bool retained : {false, true}) {
                    CAPTURE(exact, reverse, retained);
                    board.fixed_wires.clear();
                    copper.wires = reverse ? std::vector<RoutedWire>{thick, thin}
                                           : std::vector<RoutedWire>{thin, thick};
                    if (retained) {
                        const auto& first = copper.wires.front();
                        board.fixed_wires.push_back({0, first.layer, first.width, first.pts});
                        copper.wires.erase(copper.wires.begin());
                    }
                    const auto report = inspect(board, plan, copper, 1, stack);
                    const auto& audit = report.pin_audits.at(0);
                    REQUIRE(audit.delays.size() == 1);
                    CHECK(audit.delays.front().ps == Catch::Approx(expected));
                    CHECK(audit.violations.empty());
                }
            }
        }
        copper.wires.push_back({0, 100, {{6000, 5000}, {8000, 7000}, {10000, 5000}}});
        const auto loop = inspect(board, plan, copper, 1, stack);
        CHECK(loop.pin_audits.at(0).delays.empty());
        CHECK(loop.pin_audits.at(0).violations.at(0) == "ambiguous path: copper loop");
    }
    SECTION("TI SNLA035 stripline at er=2.8, 142 ps per inch") {
        for (auto& pad : board.pads)
            for (auto& c : pad.copper) c.layer = 2;
        copper.wires.front().layer = 2;
        const double per_inch = measure() * 25.4 / 8;
        CAPTURE(per_inch);
        CHECK(std::abs(per_inch / 142 - 1) < 0.05);
    }
    SECTION("only the traversed part of each through barrel counts") {
        // A and C touch F.Cu. B touches the inner track. One retained via and one new via.
        for (auto& pad : board.pads)
            if (pad.ref == "B") pad.copper.front().layer = 2;
        copper.wires = {{0, 100, {{2000, 5000}, {6000, 5000}}},
                        {2, 100, {{6000, 5000}, {14000, 5000}}},
                        {0, 100, {{14000, 5000}, {18000, 5000}}}};
        board.fixed_vias.push_back({0, 0, {6000, 5000}});
        copper.vias = {{0, {14000, 5000}}};
        const double via_ps = (0.10905 * std::sqrt(10.0) + 0.6265 * std::sqrt(2.8)) / 0.299792458;
        CHECK(measure() == Catch::Approx(8 * std::sqrt(2.8) / 0.299792458 + 2 * via_ps));
    }
    SECTION("missing, incomplete and mismatched stacks give the old result") {
        SECTION("absent") { stack = {}; }
        SECTION("missing permittivity") { stack.dielectrics.at(1).epsilon_r.reset(); }
        SECTION("bad height") { stack.dielectrics.at(0).thickness_um = 0; }
        SECTION("wrong order") { std::swap(stack.copper_layers.at(0), stack.copper_layers.at(1)); }
        CHECK(measure() == Catch::Approx(8 * estimated_fr4_ps_per_mm(true)));
        auto report = inspect(board, plan, copper, 1, stack);
        CHECK(report.pin_delay_model == "estimated_fr4");
        CHECK(report.pin_delay_warnings.size() == 1);
        CHECK(report.pin_delay_layers.size() == 4);
    }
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
