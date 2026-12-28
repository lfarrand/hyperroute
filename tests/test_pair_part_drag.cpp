// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "kr/pair_part_drag.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;

Board connector() {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 15000}, {0, 15000}}};
    b.vias.push_back({"Through", 600, 300, 0, 1});
    for (int i = 0; i < 2; ++i) {
        auto& net = b.nets.emplace_back();
        net.name = i ? "B" : "A";
        net.width = net.clearance = 200;
        net.pads = {2 * i, 2 * i + 1};
        const Vec2 a{3000, 4000.0 + i * 1500}, z{18000, a.y};
        b.pads.push_back({"J1", std::to_string(i), i, a, {{0, Shape::circle(a, 300)}}});
        b.pads.push_back({"U1", std::to_string(i), i, z, {{0, Shape::circle(z, 300)}}});
        b.fixed_wires.push_back({i, 0, 200, {a, z}});
    }
    std::ranges::reverse(b.fixed_wires[1].pts);
    return b;
}

constexpr DragSegment pos{0, 0}, neg{1, 0};

PairPartRules limits() {
    PairPartRules rules;
    rules.pairs.push_back({pos, neg, 800, 1, 100, {6, 8}});
    return rules;
}

void point(Vec2 actual, Vec2 expected) {
    CHECK(actual.x == expected.x);
    CHECK(actual.y == expected.y);
}

void original(const Board& b, const Board& before) {
    REQUIRE(b.pads.size() == before.pads.size());
    for (std::size_t i = 0; i < b.pads.size(); ++i) {
        point(b.pads[i].pos, before.pads[i].pos);
        point(b.pads[i].copper[0].shape.a, before.pads[i].copper[0].shape.a);
    }
    REQUIRE(b.fixed_wires.size() == before.fixed_wires.size());
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& path = b.fixed_wires[i].pts;
        REQUIRE(path.size() == before.fixed_wires[i].pts.size());
        for (std::size_t j = 0; j < path.size(); ++j) point(path[j], before.fixed_wires[i].pts[j]);
    }
}

void check_routes(const Board& b) {
    RouteResult empty, result;
    empty.nets.resize(b.nets.size());
    result.nets.resize(b.nets.size());
    Board pads = b;
    pads.fixed_wires.clear();
    for (const auto& w : b.fixed_wires) result.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
    CHECK(verify_routes(pads, result, {}).empty());
    for (int i = 0; i < int(b.nets.size()); ++i) CHECK(krtest::copper_connected(b, empty, i, true));
}

TEST_CASE("Drag only the connector and its attached ends", "[pair-part-drag]") {
    auto b = connector();
    b.fixed_wires[0].pts.insert(b.fixed_wires[0].pts.begin() + 1, {10000, 4000});
    const auto before = b;
    PairPartDrag drag(b, "J1", {});
    REQUIRE(drag.preview({500, 500}));
    REQUIRE(drag.preview({1000, 800}));
    original(b, before);
    REQUIRE(drag.finish());
    point(b.pads[0].pos, {4000, 4800});
    point(b.pads[2].copper[0].shape.a, {4000, 6300});
    point(b.fixed_wires[0].pts[0], b.pads[0].pos);
    point(b.fixed_wires[0].pts[1], {10000, 4000});
    point(b.fixed_wires[1].pts.back(), b.pads[2].pos);
    point(b.pads[1].pos, before.pads[1].pos);
    point(b.pads[3].pos, before.pads[3].pos);
    check_routes(b);
    CHECK_FALSE(drag.finish());
    REQUIRE(drag.undo());
    original(b, before);
    CHECK_FALSE(drag.undo());
}

TEST_CASE("Neither leg passes the obstacle on the negative leg", "[pair-part-drag]") {
    auto b = connector();
    b.nets[0].name = "USB_P";
    b.nets[1].name = "USB_N";
    b.fixed_vias.push_back({-1, 0, {10500, 7000}, ViaKind::Through, -1, -1, true});
    const auto before = b;
    PairPartDrag drag(b, neg, limits());
    CHECK_FALSE(drag.preview({0, 1500}));
    original(drag.shown(), before);
    CHECK_FALSE(drag.finish());
    REQUIRE(drag.preview({0, 800}));
    CHECK_FALSE(drag.preview({0, 1500}));
    point(drag.last_legal(), {0, 800});
    original(b, before);
    REQUIRE(drag.finish());
    for (int i = 0; i < 2; ++i) {
        const auto& path = b.fixed_wires[i].pts;
        REQUIRE(path.size() == 4);
        point(path.front(), before.fixed_wires[i].pts.front());
        point(path.back(), before.fixed_wires[i].pts.back());
        CHECK(path[1].y == path.front().y + 800);
        CHECK(path[2].y == path[1].y);
    }
    point(b.fixed_vias.front().pos, {10500, 7000});
    check_routes(b);
    REQUIRE(drag.undo());
    original(b, before);
}

TEST_CASE("Gap, delay and skew each veto a coupled move", "[pair-part-drag]") {
    auto b = connector();
    auto rules = limits();
    auto& pair = rules.pairs.front();
    SECTION("Only the oblique transition violates the gap") {
        for (auto& pad : b.pads) pad.copper[0].shape.r = 100;
        pair.min_gap_um = 1290;
    }
    SECTION("Total delay") { pair.max_delay_ps = 91; }
    SECTION("Fixed delay contributes to skew") { pair.fixed_n_ps = 2; }
    SECTION("Delay on another layer counts") {
        b.fixed_wires.push_back({1, 1, 200, {{5000, 8000}, {5200, 8000}}});
    }
    SECTION("No layer data") { pair.ps_per_mm.clear(); }
    SECTION("Invalid skew limit") { pair.max_skew_ps = std::numeric_limits<double>::quiet_NaN(); }
    PairPartDrag drag(b, pos, rules);
    CHECK_FALSE(drag.preview({0, 1000}));
    CHECK_FALSE(drag.finish());
    original(b, drag.shown());
}

TEST_CASE("A locked via or a branch inside a straight span stays fixed", "[pair-part-drag]") {
    auto b = connector();
    const Vec2 anchor{9000, 4000};
    SECTION("Via") {
        b.fixed_vias.push_back({0, 0, anchor, ViaKind::Through, -1, -1, true});
        b.fixed_wires.push_back({0, 1, 200, {anchor, {9000, 1800}}, true});
    }
    SECTION("T junction") { b.fixed_wires.push_back({0, 0, 200, {anchor, {9000, 1800}}, true}); }
    SECTION("Crossing") {
        b.fixed_wires.push_back({0, 0, 200, {{9000, 4600}, {9000, 1800}}, true});
        // At -900 the second trace comes within 160 um of the crossing.
        PairPartDrag blocked(b, "J1", {});
        CHECK_FALSE(blocked.preview({0, -900}));
    }
    const auto before = b;
    PairPartDrag drag(b, "J1", {});
    REQUIRE(drag.preview({0, -600}));
    REQUIRE(drag.finish());
    REQUIRE(b.fixed_wires[0].pts.size() == 3);
    point(b.fixed_wires[0].pts[1], anchor);
    point(b.fixed_wires[0].pts[2], before.fixed_wires[0].pts[1]);
    point(b.fixed_wires.back().pts.front(), before.fixed_wires.back().pts.front());
    if (!b.fixed_vias.empty()) point(b.fixed_vias[0].pos, anchor);
    check_routes(b);
    REQUIRE(drag.undo());
    original(b, before);
}

TEST_CASE("The last point of a wire moves only as far as the nearest fixed pin", "[pair-part-drag]") {
    auto b = connector();
    const Vec2 anchor{8000, 5500};
    b.pads.push_back({"U2", "1", 1, anchor, {{0, Shape::circle(anchor, 300)}}});
    b.nets[1].pads.push_back(4);
    const auto before = b;
    PairPartDrag drag(b, "J1", {});
    REQUIRE(drag.preview({0, 800}));
    REQUIRE(drag.finish());
    REQUIRE(b.fixed_wires[1].pts.size() == 3);
    point(b.fixed_wires[1].pts.front(), before.fixed_wires[1].pts.front());
    point(b.fixed_wires[1].pts[1], anchor);
    point(b.fixed_wires[1].pts.back(), b.pads[2].pos);
    check_routes(b);
    REQUIRE(drag.undo());
    original(b, before);
}

TEST_CASE("Each pad and trace keeps its contact with each copper pour", "[pair-part-drag]") {
    auto b = connector();
    b.planes.push_back({0, 0, {{16000, 3800}, {17000, 3800}, {17000, 4200}, {16000, 4200}}, {}});
    SECTION("Only the pad touches the first pour") {
        b.planes.push_back({0, 0, {{2800, 3720}, {3200, 3720}, {3200, 3860}, {2800, 3860}}, {}});
    }
    SECTION("The trace touches two different pours") {
        b.planes.push_back({0, 0, {{6000, 3900}, {6300, 3900}, {6300, 4100}, {6000, 4100}}, {}});
    }
    PairPartDrag drag(b, "J1", {});
    REQUIRE(drag.preview({0, 50}));
    CHECK_FALSE(drag.preview({0, 700}));
    point(drag.last_legal(), {0, 50});
}

TEST_CASE("Cancel discards both paths and all moved pads", "[pair-part-drag]") {
    auto b = connector();
    const auto before = b;
    PairPartDrag::Selection selected = pos;
    SECTION("Pair") {}
    SECTION("Connector") { selected = "J1"; }
    PairPartDrag drag(b, selected, limits());
    REQUIRE(drag.preview({0, 600}));
    REQUIRE(drag.preview({}));
    original(drag.shown(), before);
    REQUIRE(drag.preview({0, -800}));
    drag.cancel();
    original(drag.shown(), before);
    original(b, before);
    CHECK_FALSE(drag.preview({0, 200}));
    CHECK_FALSE(drag.finish());
    CHECK_FALSE(drag.undo());
}

TEST_CASE("A footprint move cannot violate pad clearance or open a net", "[pair-part-drag]") {
    auto b = connector();
    PairPartRules rules;
    SECTION("Pad alone violates clearance") {
        b.pads.push_back({"R1", "1", -1, {3200, 7109.99}, {{0, Shape::circle({3200, 7109.99}, 100)}}});
    }
    SECTION("Attached through the interior of a wire") {
        b.fixed_wires[0].pts.front() = {1500, 4000};
    }
    SECTION("Pad leaves an isolated via") {
        b.fixed_vias.push_back({0, 0, {3000, 3600}, ViaKind::Through, -1, -1, true});
    }
    SECTION("Locked part") { rules.locked_parts.insert("J1"); }
    SECTION("Local clearance cannot stay behind") {
        auto& local = b.pad_clearances.emplace_back();
        local.copper = b.pads[0].copper;
    }
    SECTION("Local drill cannot stay behind") {
        b.pad_clearances.emplace_back().holes.push_back(Shape::circle(b.pads[0].pos, 100));
    }
    SECTION("Locked pad") { rules.locked_pads.insert(2); }
    SECTION("Locked wire") { b.fixed_wires[1].locked = true; }
    SECTION("Protected net") { rules.intent.locked_net_names.insert("B"); }
    SECTION("Tuned section") { rules.intent.tuned_segments.push_back({0, 0, {8000, 4000}, {9000, 4000}}); }
    SECTION("Protected junction") { rules.intent.locked_junctions.push_back({0, 0, {9000, 4000}}); }
    SECTION("Missing pair data") {
        b.nets[0].name = "CLK_P";
        b.nets[1].name = "CLK_N";
    }
    SECTION("Plane") {
        b.planes.push_back({1, 0, {{6500, 4500}, {7000, 4500}, {7000, 4900}, {6500, 4900}}, {}});
    }
    const auto before = b;
    PairPartDrag drag(b, "J1", rules);
    CHECK_FALSE(drag.preview({200, 1000}));
    original(drag.shown(), before);
    CHECK_FALSE(drag.finish());
    original(b, before);
}

TEST_CASE("Invalid or stale selection cannot change copper", "[pair-part-drag]") {
    auto b = connector();
    auto rules = limits();
    SECTION("Same leg twice") { rules.pairs[0].n = pos; }
    SECTION("Out of range") { rules.pairs[0].n.point = std::size_t(-1); }
    SECTION("Locked mate") { b.fixed_wires[1].locked = true; }
    SECTION("No mate") { rules.pairs.clear(); }
    SECTION("Zero length") { b.fixed_wires[1].pts.front() = b.fixed_wires[1].pts.back(); }
    SECTION("Bad layer") { b.fixed_wires[0].layer = -1; }
    SECTION("Invalid via") { b.fixed_vias.emplace_back(); }
    SECTION("Invalid pad layer") { b.pads[0].copper[0].layer = -2; }
    SECTION("Invalid net") { b.pads[0].net = 3; }
    SECTION("Fixed via at the drag point") {
        b.fixed_vias.push_back({1, 0, {10500, 5500}, ViaKind::Through, -1, -1, true});
    }
    SECTION("Board changes after preview") {
        PairPartDrag drag(b, pos, rules);
        REQUIRE(drag.preview({0, 500}));
        b.fixed_wires[1].locked = true;
        CHECK_FALSE(drag.finish());
        CHECK(b.fixed_wires[1].locked);
        return;
    }
    SECTION("Obstacle added after preview") {
        PairPartDrag drag(b, pos, rules);
        REQUIRE(drag.preview({0, 500}));
        Keepout k;
        k.shape = Shape::circle({10000, 4500}, 100);
        b.keepouts.push_back(k);
        CHECK_FALSE(drag.finish());
        return;
    }
    SECTION("Board changes after commit") {
        PairPartDrag drag(b, pos, rules);
        REQUIRE(drag.preview({0, 500}));
        REQUIRE(drag.finish());
        b.pads[0].copper[0].shape.r = 500;
        CHECK_FALSE(drag.undo());
        CHECK(b.pads[0].copper[0].shape.r == 500);
        return;
    }
    PairPartDrag drag(b, pos, rules);
    CHECK_FALSE(drag.preview({0, 600}));
    CHECK_FALSE(drag.finish());
}

}  // namespace
