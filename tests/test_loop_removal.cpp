// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/loop_removal.hpp"
#include "route_checks.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
using namespace kr;
constexpr Vec2 a{2000, 5000}, z{18000, 5000}, bend{10000, 7000};

PnsLayout example() {
    PnsLayout l;
    auto& b = l.board;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 14000}, {0, 14000}}};
    b.nets.emplace_back().name = "DATA";
    b.nets[0].pads = {0, 1};
    b.nets[0].clearance = 150;
    for (auto p : {a, z})
        b.pads.push_back({"J", "1", 0, p, {{0, Shape::circle(p, 250)}}});
    b.fixed_wires = {{0, 0, 200, {a, bend}}, {0, 0, 200, {z, bend}}};
    return l;
}

TEST_CASE("Replace only the old chain between two contacts", "[loop866]") {
    auto layout = example();
    auto& b = layout.board;
    NetRoute add;
    add.wires.push_back({0, 200, {a, z}});
    SECTION("straight") {}
    SECTION("diagonal") { add.wires.front().pts = {z, {16000, 3000}, {4000, 3000}, a}; }
    SECTION("arc") {
        add.wires.clear();
        add.arcs.push_back({0, 200, a, {10000, 3000}, z});
    }
    SECTION("replace an old arc") {
        b.fixed_wires.pop_back();
        layout.arcs.push_back({0, {0, 200, bend, {14000, 7000}, z}});
        REQUIRE(redundant_path(layout, 0, add).back().kind == PnsKind::Arc);
        layout.arcs.front().locked = true;
        CHECK(redundant_path(layout, 0, add).empty());
        return;
    }
    SECTION("preserve a branch at the start") {
        b.fixed_wires.push_back({0, 0, 200, {a, {2000, 10000}}});
    }
    const std::vector<PnsId> path{{PnsKind::Track, 0}, {PnsKind::Track, 1}};
    REQUIRE(redundant_path(layout, 0, add) == path);
    RouteResult r;
    r.nets.push_back(add);
    r.fixed_wire_removed = {1, 1};
    CHECK(krtest::copper_connected(b, r, 0, true));
    CHECK(verify_routes(b, r, {}).empty());
}

TEST_CASE("Keep rings and branches even if every pad still connects", "[loop866]") {
    auto l = example();
    auto& b = l.board;
    NetRoute add;
    add.wires.push_back({0, 200, {a, z}});
    CHECK(redundant_path(l, 0, add, true).empty());
    for (auto role : {"RF", "Power", "GND", "Shielding", "KeepLoop"}) {
        b.nets[0].class_name = role;
        CHECK(redundant_path(l, 0, add).empty());
    }
    b.nets[0].class_name = "Signal";
    const Vec2 p{6000, 6000};
    SECTION("locked") { b.fixed_wires[1].locked = true; }
    SECTION("plane") { b.planes.emplace_back().net = 0; }
    SECTION("other layer") { b.fixed_wires[1].layer = 1; }
    SECTION("other net") { b.fixed_wires[1].net = 1; }
    SECTION("junction") { b.fixed_wires.push_back({0, 0, 200, {bend, {10000, 11000}}}); }
    SECTION("midsegment stub") { b.fixed_wires.push_back({0, 0, 200, {p, {6000, 11000}}}); }
    SECTION("arc contact") { l.arcs.push_back({0, {0, 200, p, {6000, 7000}, {8000, 8500}}}); }
    SECTION("pad") {
        b.nets[0].pads.push_back(2);
        b.pads.push_back({"U", "1", 0, p, {{0, Shape::circle(p, 300)}}});
    }
    SECTION("via") {
        b.vias.push_back({"T", 600, 300, 0, 1});
        b.fixed_vias.push_back({0, 0, p});
    }
    SECTION("old loop") { b.fixed_wires.push_back({0, 0, 200, {a, z}}); }
    SECTION("open net") { b.pads.back().copper.front().shape = Shape::circle({15000, 10000}, 200); }
    CHECK(redundant_path(l, 0, add).empty());
}

TEST_CASE("Insert a run and move only legal victims", "[loop866]") {
    auto l = example();
    auto& b = l.board;
    b.nets.emplace_back().name = "OTHER";
    b.nets.back().clearance = 150;
    b.fixed_wires = {{1, 0, 200, {{7000, 5200}, {13000, 5200}}}};
    FixedWire new_run{0, 0, 200, {a, z}};
    PnsRules rules;
    SECTION("push") {
        PnsShoveEngine e(l);
        REQUIRE(e.preview_insert(new_run, PnsMode::PushAndShove).legal());
        CHECK(e.shown().board.fixed_wires.front().pts.front().y > 5200);
        REQUIRE(e.commit());
        CHECK(e.undo());
    }
    SECTION("refuse a negative clearance margin") {
        RouterOptions invalid;
        invalid.clearance_margin_um = -1;
        PnsShoveEngine e(l, rules, invalid);
        CHECK_FALSE(e.preview_insert(new_run, PnsMode::Walkaround).legal());
    }
    SECTION("work limit") {
        rules.max_queries = 0;
        PnsShoveEngine e(l, rules);
        CHECK_FALSE(e.preview_insert(new_run, PnsMode::Walkaround).legal());
    }
    SECTION("walk around a lock") {
        b.fixed_wires.front().locked = true;
        PnsShoveEngine e(l);
        REQUIRE(e.preview_insert(new_run, PnsMode::HugAndPush).legal());
        CHECK(e.shown().board.fixed_wires.back().pts.size() > 2);
        CHECK_FALSE(e.preview_insert(new_run, PnsMode::PushAndShove).legal());
        CHECK_FALSE(e.commit());
    }
}
}  // namespace
