// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "kr/kicad_pcb.hpp"
#include "kr/trace_drag.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;

void add_trace(Board& b, double y, std::string name) {
    const int n = int(b.nets.size());
    const int p = int(b.pads.size());
    auto& net = b.nets.emplace_back();
    net.name = std::move(name);
    net.clearance = net.width = 200;
    net.pads = {p, p + 1};
    const Vec2 a{3000, y}, z{17000, y};
    b.pads.push_back({"A", std::to_string(n), n, a, {{0, Shape::circle(a, 300)}}});
    b.pads.push_back({"Z", std::to_string(n), n, z, {{0, Shape::circle(z, 300)}}});
    b.fixed_wires.push_back({n, 0, 200, {a, z}});
}

Board board() {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 15000}, {0, 15000}}};
    b.vias.push_back({"Through", 600, 300, 0, 1});
    add_trace(b, 4000, "DATA");
    add_trace(b, 7000, "OTHER");
    return b;
}

void connected(const Board& b) {
    RouteResult empty, routes;
    empty.nets.resize(b.nets.size());
    routes.nets.resize(b.nets.size());
    Board fixed = b;
    fixed.fixed_wires.clear();
    for (const auto& wire : b.fixed_wires)
        routes.nets[wire.net].wires.push_back({wire.layer, wire.width, wire.pts});
    CHECK(verify_routes(fixed, routes, {}).empty());
    for (int n = 0; n < int(b.nets.size()); ++n)
        CHECK(krtest::copper_connected(b, empty, n, true));
}

void same_path(const std::vector<Vec2>& a, const std::vector<Vec2>& b) {
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].x == b[i].x);
        CHECK(a[i].y == b[i].y);
    }
}

void unchanged(const Board& b, const Board& old) {
    REQUIRE(b.fixed_wires.size() == old.fixed_wires.size());
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        const auto& original = old.fixed_wires[i];
        CHECK(w.net == original.net);
        CHECK(w.layer == original.layer);
        CHECK(w.width == original.width);
        CHECK(w.locked == original.locked);
        same_path(w.pts, original.pts);
    }
    REQUIRE(b.fixed_vias.size() == old.fixed_vias.size());
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const auto& v = b.fixed_vias[i];
        const auto& original = old.fixed_vias[i];
        CHECK(v.net == original.net);
        CHECK(v.padstack == original.padstack);
        CHECK(v.locked == original.locked);
        CHECK(v.pos.x == original.pos.x);
        CHECK(v.pos.y == original.pos.y);
    }
}

constexpr DragSegment data{0, 0}, other{1, 0};
constexpr Vec2 hit{10000, 7000};

TEST_CASE("Walk around a locked via but refuse a cursor on it", "[trace-drag]") {
    auto b = board();
    b.fixed_vias.push_back({1, 0, {6500, 5500}});
    b.fixed_vias.back().locked = true;
    const auto old = b;
    connected(b);
    TraceDrag drag(b, data);
    const auto blocked = drag.preview({6500, 5500}, DragMode::AllowShove, {other});
    CHECK_FALSE(blocked.legal());
    CHECK_FALSE(blocked.obstacles.empty());
    unchanged(b, old);
    auto result = drag.finish({10000, 5500});
    REQUIRE(result.legal());
    REQUIRE(result.moves.size() == 1);
    CHECK(result.moves.front().source == data);
    CHECK(dist_point_segment({6500, 5500}, b.fixed_wires[0].pts[0], b.fixed_wires[0].pts[1]) > 600);
    CHECK(b.fixed_vias.front().locked);
    CHECK(b.fixed_vias.front().pos.x == 6500);
    CHECK(b.fixed_vias.front().pos.y == 5500);
    connected(b);
    REQUIRE(drag.undo());
    unchanged(b, old);
}

TEST_CASE("Shove only the permitted trace and restore both wires with one undo", "[trace-drag]") {
    auto b = board();
    add_trace(b, 11000, "SPARE");
    const auto old = b;
    connected(b);
    TraceDrag drag(b, data);
    CHECK_FALSE(drag.preview(hit, DragMode::Walkaround, {other}).legal());
    CHECK_FALSE(drag.preview(hit, DragMode::AllowShove).legal());
    CHECK_FALSE(drag.preview(hit, DragMode::AllowShove, {data, {2, 0}}).legal());
    const std::vector<DragSegment> allowed{data, other, other, {2, 0}};
    const auto view = drag.preview(hit, DragMode::AllowShove, allowed);
    REQUIRE(view.legal());
    REQUIRE(view.moves.size() == 2);
    unchanged(b, old);
    const auto done = drag.finish(hit, DragMode::AllowShove, allowed);
    REQUIRE(done.legal());
    REQUIRE(done.moves.size() == 2);
    for (std::size_t i = 0; i < done.moves.size(); ++i) {
        const auto& m = done.moves[i];
        CHECK(m.source == DragSegment{i, 0});
        CHECK(view.moves[i].source == m.source);
        CHECK(m.net == int(i));
        CHECK(m.layer == 0);
        CHECK(m.width_um == 200);
        same_path(m.path, view.moves[i].path);
        same_path(m.path, b.fixed_wires[i].pts);
        same_path({m.path.front(), m.path.back()}, old.fixed_wires[i].pts);
        same_path({m.start, m.end}, old.fixed_wires[i].pts);
    }
    CHECK(done.moves[1].path[1].y > hit.y);
    CHECK(done.moves[1].path[1].y <= hit.y + 2000);
    same_path(b.fixed_wires[2].pts, old.fixed_wires[2].pts);
    connected(b);
    REQUIRE(drag.undo());
    CHECK_FALSE(drag.undo());
    unchanged(b, old);
    connected(b);
}

TEST_CASE("One undo restores two foreign nets after a shove", "[trace-drag]") {
    auto b = board();
    add_trace(b, 7900, "UPPER");
    const auto old = b;
    const auto* storage = b.fixed_wires.data();
    connected(b);
    TraceDrag drag(b, data);
    const std::vector<DragSegment> permitted{other, {2, 0}};
    const auto view = drag.preview(hit, DragMode::AllowShove, permitted);
    REQUIRE(view.moves.size() == 3);
    unchanged(b, old);
    const auto done = drag.finish(hit, DragMode::AllowShove, permitted);
    REQUIRE(done.moves.size() == 3);
    for (std::size_t i = 0; i < done.moves.size(); ++i) {
        CHECK(done.moves[i].source == DragSegment{i, 0});
        same_path(done.moves[i].path, view.moves[i].path);
        same_path(done.moves[i].path, b.fixed_wires[i].pts);
    }
    connected(b);
    REQUIRE(drag.undo());
    CHECK(b.fixed_wires.data() == storage);
    unchanged(b, old);
    connected(b);
}

TEST_CASE("A foreign pour blocks the cursor in both modes", "[trace-drag]") {
    auto b = board();
    b.planes.push_back({1, 0, {{8000, 5000}, {11000, 5000}, {11000, 6000}, {8000, 6000}}, {}});
    const auto old = b;
    TraceDrag drag(b, data);
    CHECK_FALSE(drag.preview({9000, 5500}).legal());
    CHECK_FALSE(drag.finish({9000, 5500}, DragMode::AllowShove, {other}).legal());
    unchanged(b, old);
}

TEST_CASE("Walk around foreign copper without moving it", "[trace-drag]") {
    auto b = board();
    b.fixed_wires[1].pts = {{3000, 7000}, {6200, 5700}, {8000, 7000}, {17000, 7000}};
    const auto old = b;
    connected(b);
    TraceDrag drag(b, data);
    auto result = drag.finish({10000, 5500});
    REQUIRE(result.legal());
    REQUIRE(result.moves.size() == 1);
    same_path(old.fixed_wires[1].pts, b.fixed_wires[1].pts);
    connected(b);
}

TEST_CASE("A second blocker stops the complete shove", "[trace-drag]") {
    auto b = board();
    // Close the channel through the full range of the shove.
    b.fixed_wires.push_back({0, 0, 200, {{10000, 7440}, {10000, 10500}}, true});
    const auto old = b;
    connected(b);
    TraceDrag drag(b, data);
    const auto result = drag.finish(hit, DragMode::AllowShove, {other, {2, 0}});
    CHECK_FALSE(result.legal());
    CHECK(result.moves.empty());
    CHECK_FALSE(result.obstacles.empty());
    CHECK_FALSE(drag.undo());
    unchanged(b, old);
    connected(b);
}

TEST_CASE("Cancel a preview before the board changes", "[trace-drag]") {
    auto b = board();
    const auto old = b;
    TraceDrag drag(b, data);
    REQUIRE(drag.preview({10000, 5000}).legal());
    REQUIRE(drag.preview(hit, DragMode::AllowShove, {other}).legal());
    drag.cancel();
    CHECK_FALSE(drag.finish(hit, DragMode::AllowShove, {other}).legal());
    CHECK_FALSE(drag.undo());
    unchanged(b, old);
    connected(b);
}

TEST_CASE("Protection applies to the selected segment and to a shove", "[trace-drag]") {
    auto b = board();
    ProtectedIntent intent;
    SECTION("wire lock") { b.fixed_wires[1].locked = true; }
    SECTION("tuned net") { intent.tuned_nets.insert(1); }
    SECTION("tuned span") { intent.tuned_segments.push_back({1, 0, {9500, 7000}, hit}); }
    SECTION("pair name") { intent.diff_pair_net_names.insert("OTHER"); }
    SECTION("pair span") { intent.coupled_pair_segments.push_back({1, 0, {9500, 7000}, hit}); }
    SECTION("locked copper") { intent.locked_segments.push_back({1, 0, hit, {11000, 7000}}); }
    SECTION("junction") { intent.locked_junctions.push_back({1, 0, hit}); }
    SECTION("teardrop") { intent.teardrop_junctions.push_back({1, 0, hit}); }
    SECTION("pair with a mate") {
        b.nets[1].name = "USB_P";
        add_trace(b, 11000, "USB_N");
    }
    const auto old = b;
    TraceDrag target(b, other, intent);
    CHECK_FALSE(target.finish({10000, 8500}).legal());
    TraceDrag drag(b, data, intent);
    CHECK_FALSE(drag.finish(hit, DragMode::AllowShove, {other}).legal());
    unchanged(b, old);
    connected(b);
}

TEST_CASE("Do not separate a pad or a via from the second net", "[trace-drag]") {
    auto b = board();
    // A shallow overlap at the edge of the original track. The shove
    // clears the cursor but disconnects this branch.
    const Vec2 tap{4200, 6650};
    SECTION("via") { b.fixed_vias.push_back({1, 0, tap}); }
    SECTION("pad") {
        b.nets[1].pads.push_back(int(b.pads.size()));
        b.pads.push_back({"J", "1", 1, tap, {{0, Shape::circle(tap, 300)}}});
    }
    const auto old = b;
    connected(b);
    TraceDrag drag(b, data);
    CHECK_FALSE(drag.finish({8000, 7000}, DragMode::AllowShove, {other}).legal());
    unchanged(b, old);
    connected(b);
}

TEST_CASE("A native pair property protects nets with arbitrary names", "[trace-drag]") {
    auto b = board();
    KiCadPcb pcb;
    DiffPairIntent pair;
    pair.name = "RX";
    pair.net_p = "DATA";
    pair.net_n = "OTHER";
    pcb.properties.push_back(encode_pair_intent_property(pair));
    for (auto id : {data, other}) {
        TraceDrag drag(b, id, {}, {}, &pcb);
        CHECK_FALSE(drag.preview({10000, 5500}).legal());
    }
}

TEST_CASE("Keep the full clearance beside existing copper", "[trace-drag]") {
    auto b = board();
    TraceDrag drag(b, data);
    // Each radius is 100 um. Add 200 um clearance and 10 um margin.
    CHECK(drag.preview({10000, 6590}).legal());
    CHECK_FALSE(drag.preview({10000, 6590.0005}).legal());
    CHECK_FALSE(drag.preview({10000, 6590.0005}, DragMode::AllowShove,
                             {other, other, other, other, other}).legal());
}

TEST_CASE("An invalid or stale command cannot overwrite copper", "[trace-drag]") {
    auto b = board();
    TraceDrag drag(b, data);
    SECTION("invalid selection") {
        CHECK_FALSE(TraceDrag(b, {4, 0}).preview(hit).legal());
        CHECK_FALSE(TraceDrag(b, {0, std::size_t(-1)}).preview(hit).legal());
        CHECK_FALSE(drag.preview({10000, 4000}).legal());
        CHECK_FALSE(drag.preview({2000, 5000}).legal());
        CHECK_FALSE(drag.preview({10000, std::numeric_limits<double>::quiet_NaN()}).legal());
    }
    SECTION("new lock") {
        b.fixed_wires[1].locked = true;
        CHECK_FALSE(drag.finish({9000, 5000}).legal());
        CHECK(b.fixed_wires[1].locked);
    }
    SECTION("new via") {
        b.fixed_vias.push_back({1, 0, hit});
        CHECK_FALSE(drag.finish({9000, 5000}).legal());
    }
    SECTION("change after the move") {
        REQUIRE(drag.finish({9000, 5000}).legal());
        b.fixed_wires[0].pts[1].x += 10;
        const auto edited = b;
        CHECK_FALSE(drag.undo());
        unchanged(b, edited);
    }
}

TEST_CASE("Keep both ends of an interior segment", "[trace-drag]") {
    auto b = board();
    b.fixed_wires[0].pts = {{3000, 4000}, {5000, 4000}, {15000, 4000}, {17000, 4000}};
    const auto old = b;
    TraceDrag drag(b, {0, 1});
    auto result = drag.finish({10000, 5000});
    REQUIRE(result.legal());
    same_path(b.fixed_wires[0].pts, {{3000, 4000}, {5000, 4000}, {6000, 5000},
                                     {14000, 5000}, {15000, 4000}, {17000, 4000}});
    connected(b);
    REQUIRE(drag.undo());
    unchanged(b, old);
}

}  // namespace
