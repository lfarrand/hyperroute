// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <limits>

#include "kr/kicad_pcb.hpp"
#include "kr/manual_trace.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;

Board trace_board(int end_layer = 0) {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 15000}, {0, 15000}}};
    b.nets.resize(2);
    b.nets[0].name = "DATA";
    b.nets[0].class_name = "Signal";
    b.nets[0].width = 200;
    b.nets[0].clearance = 200;
    b.nets[0].pads = {0, 1};
    b.nets[0].via = 0;
    b.nets[1].name = "POWER";
    b.nets[1].clearance = 250;
    b.vias.push_back({"Through", 600, 300, 0, 1});
    const Vec2 a{3000, 5000}, z{17000, 5000};
    b.pads = {{"J1", "1", 0, a, {{0, Shape::circle(a, 500)}}},
              {"J2", "1", 0, z, {{end_layer, Shape::circle(z, 500)}}}};
    return b;
}

void check_empty(const Board& b) {
    CHECK(b.fixed_wires.empty());
    CHECK(b.fixed_vias.empty());
}

// Check the new copper as a route and as fixed copper on the board.
void check_connection(const Board& before, const Board& after) {
    RouteResult r;
    r.nets.resize(before.nets.size());
    for (std::size_t i = before.fixed_wires.size(); i < after.fixed_wires.size(); ++i) {
        const auto& wire = after.fixed_wires[i];
        REQUIRE(wire.net == 0);
        r.nets[0].wires.push_back({wire.layer, wire.width, wire.pts});
    }
    for (std::size_t i = before.fixed_vias.size(); i < after.fixed_vias.size(); ++i) {
        const auto& via = after.fixed_vias[i];
        REQUIRE(via.net == 0);
        r.nets[0].vias.push_back({via.padstack, via.pos});
    }
    CHECK(verify_routes(before, r, {}).empty());
    CHECK(krtest::copper_connected(before, r, 0));
    r.nets[0] = {};
    CHECK(krtest::copper_connected(after, r, 0, true));
}

TEST_CASE("Manual trace connects two pads in one command", "[manual-trace]") {
    auto b = trace_board();
    const auto before = b;
    ManualTrace trace(b, 0, 0);
    REQUIRE(trace.active());
    CHECK(trace.net() == 0);
    auto cursor = trace.preview({10000, 5000});
    REQUIRE(cursor.legal());
    CHECK(cursor.net == 0);
    CHECK(cursor.layer == 0);
    CHECK(cursor.width_um == 200);
    CHECK(cursor.clearance_um == 210);
    CHECK(cursor.width_rule == "Signal");
    CHECK(cursor.clearance_rule == "Signal");
    CHECK_FALSE(trace.undo());
    check_empty(b);
    REQUIRE(trace.finish(1).legal());
    REQUIRE(b.fixed_wires.size() == 1);
    CHECK(b.fixed_wires.front().width == cursor.width_um);
    check_connection(before, b);
    CHECK_FALSE(trace.finish(1).legal());
    CHECK(trace.undo());
    CHECK_FALSE(trace.undo());
    check_empty(b);
}

TEST_CASE("Manual trace requires an assigned pad with copper at the start", "[manual-trace]") {
    auto b = trace_board();
    int start = 0;
    SECTION("Two pads have no net") { b.pads[0].net = b.pads[1].net = -1; }
    SECTION("The net index is unknown") { b.pads[0].net = 3; }
    SECTION("The name is empty") { b.nets[0].name.clear(); }
    SECTION("The pad is absent from the net") { b.nets[0].pads = {1}; }
    SECTION("The pad has no copper at its origin") { b.pads[0].pos.y += 800; }
    SECTION("The pad index is invalid") { start = -1; }
    ManualTrace trace(b, start, 0);
    CHECK_FALSE(trace.active());
    CHECK_FALSE(trace.preview({6000, 5000}).legal());
    CHECK_FALSE(trace.finish(1).legal());
    check_empty(b);
}

TEST_CASE("Manual trace rejects a different identity after a corner", "[manual-trace]") {
    auto b = trace_board();
    ManualTrace trace(b, 0, 0);
    REQUIRE(trace.append({6000, 5000}).legal());
    int end = 1;
    SECTION("Another net owns the destination") {
        b.nets[0].pads = {0};
        b.nets[1].pads = {1};
        b.pads[1].net = 1;
    }
    SECTION("The destination has no net") { b.pads[1].net = -1; }
    SECTION("The start net has a new name") { b.nets[0].name = "OTHER"; }
    SECTION("The destination is on another layer") { b.pads[1].copper.front().layer = 1; }
    SECTION("The destination is the start") { end = 0; }
    SECTION("The operator cancels the gesture") { trace.cancel(); }
    CHECK_FALSE(trace.finish(end).legal());
    CHECK_FALSE(trace.active());
    check_empty(b);
}

TEST_CASE("Manual trace respects a foreign zone and its window", "[manual-trace]") {
    auto b = trace_board();
    b.planes.push_back({1, 0, {{8000, 3000}, {12000, 3000}, {12000, 8000}, {8000, 8000}}, {}});
    SECTION("The last segment crosses a pour") {
        ManualTrace trace(b, 0, 0);
        REQUIRE(trace.append({6000, 5000}).legal());
        auto blocked = trace.preview(b.pads[1].pos);
        REQUIRE_FALSE(blocked.obstacles.empty());
        CHECK(blocked.obstacles.front().net_b == 1);
        CHECK(trace.active());
        CHECK_FALSE(trace.finish(1).legal());
        check_empty(b);
    }
    SECTION("Both pads and the path are in the window") {
        b.planes[0].outline = b.boundaries.front();
        b.planes[0].windows = {{{1000, 2000}, {19000, 2000}, {19000, 9000}, {1000, 9000}}};
        const auto before = b;
        ManualTrace trace(b, 0, 0);
        REQUIRE(trace.finish(1).legal());
        check_connection(before, b);
    }
}

TEST_CASE("Manual trace enforces the exact edge clearance to a locked wire", "[manual-trace]") {
    const double shortfall = GENERATE(0.0, 0.001, 1.0, 460.0);
    auto b = trace_board();
    // Each radius is 100 um. The other net requires 250 um plus the 10 um margin.
    const double y = 5460 - shortfall;
    b.fixed_wires.push_back({1, 0, 200, {{7000, y}, {13000, y}}, true});
    const auto before = b;
    ManualTrace trace(b, 0, 0);
    auto cursor = trace.preview(b.pads[1].pos);
    CHECK(cursor.legal() == (shortfall == 0));
    CHECK(cursor.clearance_um == 260);
    CHECK(cursor.clearance_rule == "POWER");
    if (shortfall == 0) {
        REQUIRE(trace.finish(1).legal());
        check_connection(before, b);
        REQUIRE(trace.undo());
    } else {
        REQUIRE_FALSE(cursor.obstacles.empty());
        CHECK(cursor.obstacles[0].net_b == 1);
        CHECK_FALSE(trace.finish(1).legal());
    }
    REQUIRE(b.fixed_wires.size() == 1);
    CHECK(b.fixed_wires[0].locked);
    CHECK(b.fixed_wires[0].pts.front().y == y);
    CHECK(b.fixed_vias.empty());
}

TEST_CASE("Manual trace preserves locked copper across a layer change and undo", "[manual-trace]") {
    auto b = trace_board(1);
    b.fixed_wires.push_back({1, 1, 300, {{3000, 10000}, {10000, 10000}}, true});
    b.fixed_vias.push_back({1, 0, {10000, 10000}, ViaKind::Through, -1, -1, true});
    const auto before = b;
    ManualTrace trace(b, 0, 0);
    REQUIRE(trace.append({6000, 5000}).legal());
    REQUIRE(trace.append({10000, 5000}, TraceTransition{0, 1}).legal());
    CHECK(trace.layer() == 1);
    CHECK(b.fixed_wires.size() == 1);
    CHECK(b.fixed_vias.size() == 1);
    SECTION("A locked wire moved") {
        b.fixed_wires[0].pts[0].x += 1;
        CHECK_FALSE(trace.finish(1).legal());
        CHECK(b.fixed_wires[0].pts[0].x == 3001);
    }
    SECTION("A locked via changed") {
        b.fixed_vias[0].locked = false;
        CHECK_FALSE(trace.finish(1).legal());
        CHECK_FALSE(b.fixed_vias[0].locked);
    }
    SECTION("Undo the complete path") {
        REQUIRE(trace.finish(1).legal());
        REQUIRE(b.fixed_wires.size() == 4);
        REQUIRE(b.fixed_vias.size() == 2);
        check_connection(before, b);
        b.fixed_wires.back().locked = true;
        CHECK_FALSE(trace.undo());
        b.fixed_wires.back().locked = false;
        REQUIRE(trace.undo());
        CHECK(b.fixed_wires.front().locked);
        CHECK(b.fixed_wires.front().pts.back().x == 10000);
        CHECK(b.fixed_vias.front().locked);
        CHECK(b.fixed_vias.front().pos.y == 10000);
    }
    CHECK(b.fixed_wires.size() == 1);
    CHECK(b.fixed_vias.size() == 1);
}

TEST_CASE("Manual trace refuses illegal vias and discards the draft", "[manual-trace]") {
    auto b = trace_board(1);
    TraceTransition step{0, 1};
    SECTION("Unknown padstack") { step.padstack = -1; }
    SECTION("No layer change") { step.to_layer = 0; }
    SECTION("The via does not reach the layer") { b.vias[0].layer_from = b.vias[0].layer_to = 0; }
    SECTION("The drill is missing") { b.vias[0].drill = 0; }
    SECTION("There is no annular ring") { b.vias[0].drill = 600; }
    SECTION("The drill is 1 nm below the minimum") {
        DrillPairRule rule;
        rule.min_drill_um = 300.001;
        b.via_span_rules.drill_pairs.push_back(rule);
    }
    SECTION("The via touches foreign copper on the lower layer") {
        b.pads.push_back({"J3", "1", 1, {10000, 5500}, {{1, Shape::circle({10000, 5500}, 300)}}});
        b.nets[1].pads.push_back(2);
    }
    ManualTrace trace(b, 0, 0);
    REQUIRE(trace.append({6000, 5000}).legal());
    CHECK_FALSE(trace.append({10000, 5000}, step).legal());
    CHECK_FALSE(trace.active());
    CHECK_FALSE(trace.finish(1).legal());
    check_empty(b);
}

TEST_CASE("Manual trace checks the via clearance on the destination layer", "[manual-trace]") {
    const double shortfall = GENERATE(0.0, 0.001);
    auto b = trace_board(1);
    const Vec2 p{10000, 5860 - shortfall};
    b.pads.push_back({"J3", "1", 1, p, {{1, Shape::circle(p, 300)}}});
    b.nets[1].pads.push_back(2);
    const auto before = b;
    ManualTrace trace(b, 0, 0);
    auto result = trace.append({10000, 5000}, TraceTransition{0, 1});
    CHECK(result.legal() == (shortfall == 0));
    if (shortfall == 0) {
        REQUIRE(trace.finish(1).legal());
        check_connection(before, b);
        REQUIRE(trace.undo());
    } else {
        CHECK_FALSE(trace.finish(1).legal());
    }
    check_empty(b);
}

TEST_CASE("Manual trace can correct a blocked cursor before the next click", "[manual-trace]") {
    auto b = trace_board();
    b.nets[0].min_width = 300;
    RouterOptions opt;
    opt.min_clearance_um = 350;
    ManualTrace trace(b, 0, 0, opt);
    CHECK_FALSE(trace.preview({std::numeric_limits<double>::quiet_NaN(), 0}).legal());
    CHECK_FALSE(trace.preview({10, 5000}).legal());
    auto p = trace.preview({5000, 5000});
    CHECK(p.width_um == 300);
    CHECK(p.clearance_um == 360);
    CHECK(p.clearance_rule == "Board minimum");
    CHECK(trace.finish(1).legal());
}

TEST_CASE("Manual trace shows the custom rule used for the segment", "[manual-trace]") {
    auto b = trace_board();
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (net 1 "DATA") (net 2 "POWER")))");
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"((version 1)
        (rule "Data width" (condition "A.NetName == 'DATA'") (constraint track_width (min 0.30mm)))
        (rule "Data gap" (condition "A.NetName == 'DATA'") (constraint clearance (min 0.40mm))))";
    const auto rules = DruRuleEngine::compile(pcb, {}, cfg);
    RouterOptions opt;
    opt.dru_engine = &rules;
    ManualTrace trace(b, 0, 0, opt);
    auto p = trace.preview(b.pads[1].pos);
    REQUIRE(p.legal());
    CHECK(p.width_rule == "Data width");
    CHECK(p.clearance_rule == "Data gap");
    CHECK(p.width_um == 300);
    CHECK(p.clearance_um == 410);
    REQUIRE(trace.finish(1).legal());
    CHECK(b.fixed_wires.front().width == p.width_um);
}

TEST_CASE("Manual trace refuses a connection to a third pin", "[manual-trace]") {
    auto b = trace_board();
    b.pads.push_back({"J3", "1", 0, {9000, 5000}, {{0, Shape::circle({9000, 5000}, 400)}}});
    b.nets[0].pads.push_back(2);
    ManualTrace trace(b, 0, 0);
    CHECK_FALSE(trace.finish(1).legal());
    check_empty(b);
}

TEST_CASE("Manual trace applies a pad clearance and a via drill rule", "[manual-trace]") {
    auto b = trace_board(1);
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (net 1 "DATA") (net 2 "POWER")))");
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"((version 1)
        (rule "Drill" (constraint hole_size (min 0.300001mm)))
        (rule "Power gap" (condition "A.NetName == 'DATA' && B.NetName == 'POWER'")
            (constraint clearance (min 0.50mm))))";
    const auto rules = DruRuleEngine::compile(pcb, {}, cfg);
    RouterOptions opt;
    opt.dru_engine = &rules;
    SECTION("The drill is 1 nm too small") {
        ManualTrace trace(b, 0, 0, opt);
        CHECK_FALSE(trace.append({8000, 5000}, TraceTransition{0, 1}).legal());
    }
    SECTION("The other pad sets the clearance") {
        b.pads.push_back({"J3", "1", 1, {9000, 5800}, {{0, Shape::circle({9000, 5800}, 300)}}});
        b.nets[1].pads.push_back(2);
        ManualTrace trace(b, 0, 0, opt);
        const auto p = trace.preview({12000, 5000});
        CHECK_FALSE(p.legal());
        CHECK(p.clearance_um == 510);
        CHECK(p.clearance_rule == "Power gap");
    }
    check_empty(b);
}

TEST_CASE("Manual trace rejects an empty path", "[manual-trace]") {
    auto b = trace_board();
    b.pads[1].pos = b.pads[0].pos;
    b.pads[1].copper = b.pads[0].copper;
    ManualTrace trace(b, 0, 0);
    CHECK_FALSE(trace.finish(1).legal());
    check_empty(b);
}
}  // namespace
