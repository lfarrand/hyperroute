// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multi_trace_gesture.hpp"
#include "route_checks.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <utility>

namespace {
using namespace kr;

constexpr Vec2 origin{3000, 3000};

struct Bus {
    Board board;
    std::vector<TraceEnds> ends;
    std::vector<GestureLeg> legs;

    explicit Bus(int count = 2, bool bend = false, double pitch = 600) {
        board.layers = {{"F.Cu"}, {"In1.Cu"}, {"In2.Cu"}, {"B.Cu"}};
        board.boundaries = {{{0, 0}, {50000, 0}, {50000, 40000}, {0, 40000}}};
        board.vias = {{"V", 600, 300, 0, 3}};
        if (bend)
            legs = {{{15000, 3000}, 0}, {{23000, 11000}, 0}, {{23000, 24000}, 0}, {{40000, 24000}, 0}};
        else
            legs = {{{20000, 3000}, 0, 600}, {{40000, 3000}, 3}};
        for (int i = 0; i < count; ++i) {
            // Neither board index nor selection order gives the transverse order.
            const int net = count - i - 1;
            const Vec2 offset{0, i * pitch};
            ends.push_back({net, origin + offset, legs.back().end + offset});
        }
        board.nets.resize(count + 1);
        for (const auto& pair : ends) {
            auto& n = board.nets[pair.net];
            n.name = "D" + std::to_string(pair.net);
            n.width = 100;
            n.clearance = 100;
            n.via = 0;
            auto pad = [&](Vec2 p, int layer) {
                n.pads.push_back(static_cast<int>(board.pads.size()));
                board.pads.push_back({"U", n.name, pair.net, p, {{layer, Shape::circle(p, 100)}}});
            };
            pad(pair.start, legs.front().layer);
            pad(pair.finish, legs.back().layer);
        }
        std::rotate(ends.begin(), ends.begin() + 1, ends.end());
        board.nets.back().name = "GND";
        board.fixed_wires.push_back({count, 0, 120, {{2000, 35000}, {5000, 35000}}, true});
        board.fixed_vias.push_back({count, 0, {5000, 35000}, ViaKind::Through, -1, -1, true});
    }
};

void same_copper(const Board& board, const TraceGroup& shown) {
    REQUIRE(board.fixed_wires.size() == 1 + shown.wires.size());
    REQUIRE(board.fixed_vias.size() == 1 + shown.vias.size());
    CHECK(board.fixed_wires.front().locked);
    CHECK(board.fixed_vias.front().locked);
    for (std::size_t i = 0; i < shown.wires.size(); ++i) {
        const auto& a = board.fixed_wires[i + 1];
        const auto& b = shown.wires[i];
        CHECK(a.net == b.net);
        CHECK(a.layer == b.layer);
        CHECK(a.width == b.width);
        REQUIRE(a.pts.size() == b.pts.size());
        for (std::size_t j = 0; j < a.pts.size(); ++j) CHECK(norm(a.pts[j] - b.pts[j]) == 0);
    }
    for (std::size_t i = 0; i < shown.vias.size(); ++i) {
        const auto& a = board.fixed_vias[i + 1];
        const auto& b = shown.vias[i];
        CHECK(a.net == b.net);
        CHECK(a.padstack == b.padstack);
        CHECK(a.layer_from == b.layer_from);
        CHECK(a.layer_to == b.layer_to);
        CHECK(a.kind == b.kind);
        CHECK(norm(a.pos - b.pos) == 0);
    }
}

void accept_and_undo(MultiTraceGesture& edit, int count) {
    const auto* wires = edit.board().fixed_wires.data();
    const auto* vias = edit.board().fixed_vias.data();
    const auto shown = *edit.preview();
    REQUIRE(edit.commit());
    CHECK_FALSE(edit.commit());
    same_copper(edit.board(), shown);
    RouteResult empty;
    empty.nets.resize(edit.board().nets.size());
    for (int i = 0; i < count; ++i) CHECK(krtest::copper_connected(edit.board(), empty, i, true));
    REQUIRE(edit.undo());
    CHECK_FALSE(edit.undo());
    same_copper(edit.board(), {});
    CHECK(edit.board().fixed_wires.data() == wires);
    CHECK(edit.board().fixed_vias.data() == vias);
}

void reject(const Bus& bus, const std::string& why, double drill = 0, double ring = 0) {
    MultiTraceGesture edit(bus.board);
    const auto* wires = edit.board().fixed_wires.data();
    const auto* vias = edit.board().fixed_vias.data();
    CHECK_FALSE(edit.prepare(bus.ends, origin, bus.legs, drill, ring));
    INFO(edit.reason());
    CHECK_FALSE(edit.reason().empty());
    CHECK(edit.reason().find(why) != std::string::npos);
    CHECK_FALSE(edit.preview());
    CHECK_FALSE(edit.commit());
    CHECK_FALSE(edit.undo());
    same_copper(edit.board(), {});
    CHECK(edit.board().fixed_wires.data() == wires);
    CHECK(edit.board().fixed_vias.data() == vias);
}

TEST_CASE("Parallel mitres keep the pad order and perpendicular pitch", "[multi-trace]") {
    for (int count : {2, 8}) {
        Bus bus(count, true);
        MultiTraceGesture edit(bus.board);
        const bool ready = edit.prepare(bus.ends, origin, bus.legs);
        INFO(edit.reason());
        REQUIRE(ready);
        REQUIRE(edit.preview()->vias.empty());
        const auto& wires = edit.preview()->wires;
        REQUIRE(wires.size() == count * bus.legs.size());
        for (std::size_t i = 0; i < wires.size(); ++i) {
            const auto& w = wires[i];
            const auto leg = i % bus.legs.size();
            const auto row = i / bus.legs.size();
            CHECK(w.net == count - 1 - static_cast<int>(row));
            const auto start = leg ? bus.legs[leg - 1].end : origin;
            const auto d = bus.legs[leg].end - start;
            for (const auto p : w.pts) CHECK(std::abs(cross(d, p - start) / norm(d) - row * 600) < kZeroGap);
            if (leg) CHECK(norm(w.pts.front() - wires[i - 1].pts.back()) == 0);
        }
        std::reverse(bus.ends.begin(), bus.ends.end());
        const auto first = *edit.preview();
        REQUIRE(edit.prepare(bus.ends, origin, bus.legs));
        REQUIRE(edit.commit());
        same_copper(edit.board(), first);
        REQUIRE(edit.undo());
        REQUIRE(edit.prepare(bus.ends, origin, bus.legs));
        accept_and_undo(edit, count);
    }
}

TEST_CASE("A reversed finish names both nets and invalidates the previous preview", "[multi-trace]") {
    Bus bus;
    MultiTraceGesture edit(bus.board);
    REQUIRE(edit.prepare(bus.ends, origin, bus.legs));
    std::swap(bus.ends[0].finish, bus.ends[1].finish);
    CHECK_FALSE(edit.prepare(bus.ends, origin, bus.legs));
    CHECK(edit.reason() == "Crossover required: D1 precedes D0 at the start but follows it at the finish.");
    CHECK_FALSE(edit.preview());
    CHECK_FALSE(edit.commit());
    same_copper(edit.board(), {});
}

TEST_CASE("A collapsed inside bend, a crossing or an obstacle rejects every leg", "[multi-trace]") {
    Bus bus(2, true);
    SECTION("The inner lane has no forward length") {
        bus.legs[0].end.x = 3100;
        bus.legs[1].end.x = 11100;
        bus.legs[2].end.x = 11100;
        reject(bus, "no room for leg 1");
    }
    SECTION("A loop crosses the first leg") {
        bus.legs = {{{15000, 3000}, 0}, {{15000, 9000}, 0}, {{9000, 9000}, 0},
                    {{9000, 1500}, 0}, {{40000, 1500}, 0}};
        for (auto& e : bus.ends) e.finish.y -= 22500;
        reject(bus, "Crossover");
    }
    SECTION("A foreign pad blocks one diagonal") {
        bus.board.pads.push_back({"J", "1", 2, {19000, 7000}, {{0, Shape::circle({19000, 7000}, 100)}}});
        reject(bus, "clearance");
    }
    SECTION("The pitch violates copper clearance") { reject(Bus(2, true, 190), "clearance"); }
}

TEST_CASE("Staggered vias connect every selected net and undo with the tracks", "[multi-trace]") {
    Bus bus(8);
    MultiTraceGesture edit(bus.board);
    const bool ready = edit.prepare(bus.ends, origin, bus.legs, 300, 150);
    INFO(edit.reason());
    REQUIRE(ready);
    const auto& group = *edit.preview();
    REQUIRE(group.vias.size() == 8);
    REQUIRE(group.wires.size() == 16);
    for (int i = 0; i < 8; ++i) {
        const auto& v = group.vias[i];
        CHECK(v.net == 7 - i);
        CHECK(v.pos.x == (i % 2 ? 20300 : 19700));
        CHECK(v.pos.y == 3000 + 600 * i);
        CHECK(v.layer_from == 0);
        CHECK(v.layer_to == 3);
        CHECK(norm(group.wires[2 * i].pts.back() - v.pos) == 0);
        CHECK(norm(group.wires[2 * i + 1].pts.front() - v.pos) == 0);
    }
    accept_and_undo(edit, 8);
}

TEST_CASE("Each layer change has its own via group", "[multi-trace]") {
    Bus bus;
    bus.legs.insert(bus.legs.begin() + 1, {{30000, 3000}, 1, 800});
    MultiTraceGesture edit(bus.board);
    REQUIRE(edit.prepare(bus.ends, origin, bus.legs));
    REQUIRE(edit.preview()->vias.size() == 4);
    CHECK(edit.preview()->vias[1].pos.x == 29600);
    CHECK(edit.preview()->vias[3].pos.x == 30400);
    accept_and_undo(edit, 2);
}

TEST_CASE("A single bad via cancels the group", "[multi-trace]") {
    Bus bus;
    bus.board.vias.push_back(bus.board.vias.front());
    bus.board.nets[0].via = 1;  // Only the last lane uses this stack.
    auto& via = bus.board.vias.back();
    SECTION("Via-only keepout on a layer with no traces") {
        Keepout block;
        block.kind = Keepout::Kind::Via;
        block.layer = 2;
        block.shape = Shape::circle({20300, 3600}, 40);
        bus.board.keepouts.push_back(block);
        reject(bus, "clearance");
    }
    SECTION("A drill is too close to the adjacent via copper") {
        bus.legs.front().stagger_um = 100;
        reject(bus, "via hole too close to copper");
    }
    SECTION("The drills clear but the via annuli are too close") {
        for (auto& stack : bus.board.vias) stack.drill = 80;
        bus.legs.front().stagger_um = 100;
        reject(bus, "clearance");
    }
    SECTION("Missing stack") { bus.board.nets[0].via = -1; reject(bus, "D0: no via"); }
    SECTION("Not drilled") { via.drill = 0; reject(bus, "D0: invalid"); }
    SECTION("Undersized drill") { via.drill = 200; reject(bus, "D0: invalid", 250); }
    SECTION("Annular floor") { via.diameter = 500; reject(bus, "D0: insufficient", 0, 125); }
    SECTION("No annulus") { via.diameter = via.drill; reject(bus, "annular"); }
    SECTION("Blind via stops short") {
        via.kind = ViaKind::Blind;
        via.layer_from = 0;
        via.layer_to = 2;
        reject(bus, "D0: via span");
    }
    SECTION("Board drill pair rule") {
        DrillPairRule rule;
        rule.min_drill_um = 275;
        bus.board.via_span_rules.drill_pairs.push_back(rule);
        via.drill = 250;
        reject(bus, "drill");
    }
}

TEST_CASE("Invalid selections cannot produce partial copper", "[multi-trace]") {
    Bus bus;
    SECTION("Single trace") { bus.ends.pop_back(); reject(bus, "two traces"); }
    SECTION("Duplicate net") { bus.ends.front().net = 1; reject(bus, "distinct"); }
    SECTION("Invalid coordinate") { bus.ends.front().start.x = std::numeric_limits<double>::quiet_NaN(); reject(bus, "valid"); }
    SECTION("Coincident lanes") { bus.ends.front().start = origin; reject(bus, "Coincident"); }
    SECTION("Changed pitch") { bus.ends.front().finish.y += 1; reject(bus, "off the parallel"); }
    SECTION("Bad layer") { bus.legs.back().layer = 4; reject(bus, "layer"); }
    SECTION("Non-octilinear") { bus.legs.front().end.y += 1; reject(bus, "diagonal"); }
    SECTION("Turn back") { bus.legs.back().end = origin; reject(bus, "90 degrees"); }
    SECTION("No stagger") { bus.legs.front().stagger_um = 0; reject(bus, "stagger"); }
    SECTION("Invalid width") { bus.board.nets.front().min_width = 110; reject(bus, "width"); }
}

}  // namespace
