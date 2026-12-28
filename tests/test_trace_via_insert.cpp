// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/kicad_pcb.hpp"
#include "kr/trace_via_insert.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;

Board crossing() {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 15000}, {0, 15000}}};
    b.nets.resize(2);
    auto& data = b.nets[0];
    data.name = "DATA";
    data.width = 200;
    data.clearance = 200;
    data.via = 0;
    data.pads = {0, 1};
    b.nets[1].name = "POWER";
    b.nets[1].clearance = 250;
    const Vec2 a{3000, 5000}, z{17000, 5000};
    b.pads = {{"J1", "1", 0, a, {{0, Shape::circle(a, 500)}}},
              {"J2", "1", 0, z, {{0, Shape::circle(z, 500)}}}};
    b.vias.push_back({"Through", 600, 300, 0, 1});
    b.fixed_wires.push_back({1, 0, 300, {{10000, 2000}, {10000, 9000}}, true});
    return b;
}

DruRuleEngine layer_rules(const std::string& constraint) {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (net 1 "DATA") (net 2 "POWER")))");
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"((version 1)
        (rule "Back" (layer "B.Cu") (condition "A.NetName == 'DATA'")
        (constraint track_width )" + constraint + "))";
    return DruRuleEngine::compile(pcb, {}, cfg);
}

void check_original(const Board& b) {
    REQUIRE(b.fixed_wires.size() == 1);
    const auto& w = b.fixed_wires.front();
    CHECK(w.net == 1);
    CHECK(w.layer == 0);
    CHECK(w.width == 300);
    CHECK(w.locked);
    REQUIRE(w.pts.size() == 2);
    CHECK(w.pts[0].x == 10000);
    CHECK(w.pts[0].y == 2000);
    CHECK(w.pts[1].x == 10000);
    CHECK(w.pts[1].y == 9000);
    CHECK(b.fixed_vias.empty());
}

TEST_CASE("Two vias take the trace across a different net", "[trace-via-insert]") {
    auto b = crossing();
    const auto before = b;
    const auto rules = layer_rules("(min 0.35mm)");
    RouterOptions opt;
    opt.dru_engine = &rules;
    TraceViaInsert trace(b, 0, 0, opt);
    REQUIRE(trace.active());
    CHECK_FALSE(trace.preview_pad(1).legal());
    REQUIRE(trace.preview({4000, 6000}).legal());
    REQUIRE(trace.click().legal());
    REQUIRE(trace.press_v({7000, 6000}, {0, 1}).legal());
    REQUIRE(trace.pending());
    REQUIRE(trace.pending()->via);
    const auto first = *trace.pending()->via;
    CHECK(first.from_layer == 0);
    CHECK(first.to_layer == 1);
    CHECK(first.from_width_um == 200);
    CHECK(first.to_width_um == 350);
    CHECK(first.diameter_um == 600);
    CHECK(first.drill_um == 300);
    CHECK(trace.layer() == 0);
    REQUIRE(trace.click().legal());
    CHECK(trace.layer() == 1);
    CHECK(trace.net() == 0);
    CHECK_FALSE(trace.preview_pad(1).legal());
    REQUIRE(trace.press_v({13000, 6000}, {0, 0}).legal());
    REQUIRE(trace.pending());
    REQUIRE(trace.pending()->via);
    const auto second = *trace.pending()->via;
    CHECK(second.from_layer == 1);
    CHECK(second.to_layer == 0);
    CHECK(second.from_width_um == 350);
    CHECK(second.to_width_um == 200);
    REQUIRE(trace.click().legal());
    CHECK(trace.layer() == 0);
    CHECK(trace.net() == 0);
    REQUIRE(trace.preview({16000, 6000}).legal());
    REQUIRE(trace.click().legal());
    REQUIRE(trace.preview_pad(1).legal());
    REQUIRE(trace.pending());
    auto legs = trace.draft();
    REQUIRE(legs.size() == 4);
    legs.push_back(*trace.pending());
    CHECK(legs.front().from.x == 3000);
    CHECK(legs.back().to.x == 17000);
    CHECK_FALSE(trace.undo());
    check_original(b);

    REQUIRE(trace.accept().legal());
    CHECK_FALSE(trace.active());
    REQUIRE(b.fixed_wires.size() == legs.size() + 1);
    REQUIRE(b.fixed_vias.size() == 2);
    RouteResult route;
    route.nets.resize(2);
    for (std::size_t i = 0; i < legs.size(); ++i) {
        const auto& wire = b.fixed_wires[i + 1];
        const auto& leg = legs[i];
        REQUIRE(wire.net == 0);
        CHECK(wire.layer == leg.track.layer);
        CHECK(wire.width == leg.track.width_um);
        REQUIRE(wire.pts.size() == 2);
        CHECK(wire.pts[0].x == leg.from.x);
        CHECK(wire.pts[0].y == leg.from.y);
        CHECK(wire.pts[1].x == leg.to.x);
        CHECK(wire.pts[1].y == leg.to.y);
        route.nets[0].wires.push_back({wire.layer, wire.width, wire.pts});
        if (leg.via) {
            const auto& via = b.fixed_vias.at(route.nets[0].vias.size());
            REQUIRE(via.net == 0);
            CHECK(via.padstack == leg.via->padstack);
            CHECK(via.pos.x == leg.to.x);
            CHECK(via.pos.y == leg.to.y);
            route.nets[0].vias.push_back({via.padstack, via.pos});
        }
    }
    REQUIRE(route.nets[0].vias.size() == 2);
    CHECK(verify_routes(before, route, opt).empty());
    CHECK(krtest::copper_connected(before, route, 0));
    route.nets[0] = {};
    CHECK(krtest::copper_connected(b, route, 0, true));
    REQUIRE(trace.undo());
    CHECK_FALSE(trace.undo());
    check_original(b);
}

TEST_CASE("A refused selection cannot place an earlier via", "[trace-via-insert]") {
    auto b = crossing();
    TraceViaInsert trace(b, 0, 0);
    REQUIRE(trace.press_v({7000, 5000}, {0, 1}).legal());
    TraceTransition step{0, 1};
    Vec2 at{7000, 5000};
    SECTION("Only the via violates clearance") {
        at.x = 9400;
        REQUIRE(trace.preview(at).legal());
    }
    SECTION("The drill is too large") { b.vias[0].drill = 600; }
    SECTION("The diameter is below the drill pair limit") {
        DrillPairRule rule;
        rule.min_diameter_um = 601;
        b.via_span_rules.drill_pairs.push_back(rule);
    }
    SECTION("The net has no through via") { b.nets[0].via = -1; }
    SECTION("The drill pair is for a different net class") {
        DrillPairRule rule;
        rule.net_class = "Power";
        b.via_span_rules.drill_pairs.push_back(rule);
        b.via_span_rules.enforce_drill_pairs = true;
    }
    SECTION("The net width is negative") { b.nets[0].width = -1; }
    SECTION("The layer does not change") { step.to_layer = 0; }
    SECTION("The cursor is off the diagonal") { at.y += 10; }
    SECTION("The via index is invalid") { step.padstack = 4; }
    CHECK_FALSE(trace.press_v(at, step).legal());
    CHECK_FALSE(trace.pending());
    CHECK_FALSE(trace.click().legal());
    CHECK_FALSE(trace.active());
    check_original(b);
}

TEST_CASE("The via requires a legal width on the target layer", "[trace-via-insert]") {
    auto b = crossing();
    b.nets[0].min_width = 200;
    const auto rules = layer_rules("(max 0.15mm)");
    RouterOptions opt;
    opt.dru_engine = &rules;
    TraceViaInsert trace(b, 0, 0, opt);
    REQUIRE(trace.preview({7000, 5000}).legal());
    CHECK_FALSE(trace.press_v({7000, 5000}, {0, 1}).legal());
    CHECK_FALSE(trace.pending());
    check_original(b);
}

TEST_CASE("Cancel or an illegal return discards the first via", "[trace-via-insert]") {
    auto b = crossing();
    b.fixed_wires.clear();
    b.layers.push_back({"In2.Cu"});
    b.layers.push_back({"Bottom"});
    b.vias[0].bot = 3;
    b.vias.push_back({"Blind", 500, 250, 1, 3, ViaKind::Blind, 1, 3});
    TraceViaInsert trace(b, 0, 0);
    REQUIRE(trace.press_v({7000, 5000}, {0, 1}).legal());
    REQUIRE(trace.click().legal());
    REQUIRE(trace.draft().size() == 1);
    REQUIRE(trace.preview({9000, 5000}).legal());
    SECTION("The user cancels") { trace.cancel(); }
    SECTION("The blind via cannot reach the front layer") {
        CHECK_FALSE(trace.press_v({13000, 5000}, {1, 0}).legal());
        CHECK_FALSE(trace.click().legal());
    }
    SECTION("The user accepts without a pad") { CHECK_FALSE(trace.accept().legal()); }
    CHECK_FALSE(trace.active());
    CHECK_FALSE(trace.pending());
    CHECK(trace.draft().empty());
    CHECK_FALSE(trace.undo());
    CHECK(b.fixed_wires.empty());
    CHECK(b.fixed_vias.empty());
}

TEST_CASE("The command checks the pad and the draft again", "[trace-via-insert]") {
    auto b = crossing();
    TraceViaInsert trace(b, 0, 0);
    REQUIRE(trace.press_v({7000, 5000}, {0, 1}).legal());
    SECTION("The via changes before the click") {
        b.vias[0].diameter = 650;
        CHECK_FALSE(trace.click().legal());
    }
    SECTION("The destination is on another net") {
        b.pads[1].net = 1;
        CHECK_FALSE(trace.preview_pad(1).legal());
        CHECK_FALSE(trace.accept().legal());
    }
    SECTION("The path changes before acceptance") {
        REQUIRE(trace.click().legal());
        REQUIRE(trace.press_v({13000, 5000}, {0, 0}).legal());
        REQUIRE(trace.click().legal());
        REQUIRE(trace.preview_pad(1).legal());
        SECTION("The pad moves") { b.pads[1].pos.x += 10; }
        SECTION("The drill changes") { b.vias[0].drill = 310; }
        SECTION("The drill becomes invalid") { b.vias[0].drill = 0; }
        SECTION("The net no longer permits a through via") { b.nets[0].via = -1; }
        SECTION("The width changes") { b.nets[0].width = 220; }
        CHECK_FALSE(trace.accept().legal());
    }
    CHECK_FALSE(trace.active());
    check_original(b);
}

TEST_CASE("The cursor cannot change the net or the width at an earlier via", "[trace-via-insert]") {
    auto b = crossing();
    TraceViaInsert trace(b, 0, 0);
    REQUIRE(trace.press_v({7000, 5000}, {0, 1}).legal());
    REQUIRE(trace.click().legal());
    SECTION("The width at the via changes") { b.nets[0].width = 240; }
    SECTION("The previous via changes") { b.vias[0].drill = 310; }
    SECTION("The net changes") { b.pads[0].net = 1; }
    CHECK_FALSE(trace.press_v({13000, 5000}, {0, 0}).legal());
    CHECK_FALSE(trace.pending());
    check_original(b);
}

}  // namespace
