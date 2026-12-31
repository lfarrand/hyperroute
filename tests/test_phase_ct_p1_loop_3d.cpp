// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/canvas_3d_collision.hpp"
#include "kr/live_pcb_canvas.hpp"
#include "kr/interactive_loop_router.hpp"
#include "kr/bus_router.hpp"
#include "kr/input_sha256.hpp"
#include "kr/package_3d.hpp"
#include "route_checks.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <numbers>

namespace {
using namespace kr;
using Catch::Approx;

PnsLayout layout() {
    PnsLayout l;
    auto& b = l.board;
    b.layers = {{"F.Cu"}, {"In1.Cu", true}, {"In2.Cu"}, {"In3.Cu", true}, {"In4.Cu", true}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {30000, 0}, {30000, 30000}, {0, 30000}}};
    b.vias = {{"barrel", 650, 300}};
    b.default_clearance = 100;
    b.nets = {{"DATA", {}, 200, 100, 0, "Signal"}, {"RETURN", {}, 200, 100, 0, "Signal"}};
    return l;
}
void pad(Board& b, Vec2 p, int layer = 0) {
    b.nets[0].pads.push_back(int(b.pads.size()));
    b.pads.push_back({"J" + std::to_string(b.pads.size() + 1), "1", 0, p, {{layer, Shape::circle(p, 750)}}});
}
StackupModel stack() {
    StackupModel m;
    m.library.materials["glass"] = {2116, 55, 4, .015, 1e9};
    auto& f = m.regions["rigid"].foils;
    const double heights[] = {150, 260, 260, 300, 220};
    auto board = layout().board;
    for (const auto& layer : board.layers) {
        auto& foil = f.emplace_back();
        foil.layer = layer.name;
        foil.reference_plane = layer.power;
        foil.thickness_um = 18;
        if (f.size() <= 5) foil.below.push_back({"glass", PlyKind::Core, heights[f.size() - 1]});
    }
    return m;
}

NetRoute line(Vec2 p, Vec2 q, int layer = 0) {
    NetRoute r;
    r.wires.push_back({layer, 200, {p, q}});
    return r;
}

TEST_CASE("Only old chain between exact junctions disappears", "[loop]") {
    auto l = layout();
    auto& b = l.board;
    constexpr Vec2 a{4000, 5000}, z{16000, 5000};
    pad(b, a);
    pad(b, z);
    b.fixed_wires = {{0, 0, 200, {a, {6000, 7000}, {14000, 7000}, z}}};
    auto stroke = line(a, z);
    SECTION("multi-segment miter and circular replacement") {
        stroke.wires.clear();
        stroke.arcs.push_back({0, 200, a, {10000, 4000}, z});
    }
    SECTION("old arc and straight replacement") {
        b.fixed_wires.clear();
        l.arcs.push_back({0, {0, 200, a, {10000, 9000}, z}});
    }
    SECTION("locks, ring policies and interior terminals veto the entire chain") {
        b.fixed_wires[0].locked = true;
        CHECK(remove_redundant_loops(l, 0, stroke) == 0);
        b.fixed_wires[0].locked = false;
        LoopPolicy policy;
        policy.classes["Signal"].is_power_or_gnd_ring = true;
        CHECK(remove_redundant_loops(l, 0, stroke, policy) == 0);
        policy.classes.clear();
        policy.nets[0].is_rf_shield_ring = true;
        CHECK(remove_redundant_loops(l, 0, stroke, policy) == 0);
        b.nets[0].class_name = "Signal,keep_loop";
        CHECK(remove_redundant_loops(l, 0, stroke) == 0);
        b.nets[0].class_name = "Signal";
        b.fixed_vias.push_back({0, 0, {10000, 7000}, ViaKind::Through, -1, -1, true});
        CHECK(remove_redundant_loops(l, 0, stroke) == 0);
        CHECK(b.fixed_vias.front().locked);
        b.fixed_vias.clear();
        b.fixed_wires.push_back({0, 0, 150, {{10000, 7000}, {10000, 9000}}});
        CHECK(remove_redundant_loops(l, 0, stroke) == 0);
        b.fixed_wires.pop_back();
        pad(b, {10000, 7000});
        CHECK(remove_redundant_loops(l, 0, stroke) == 0);
        l.arcs.push_back({0, {0, 200, a, {10000, 9000}, z}, true});
        CHECK(remove_redundant_loops(l, 0, stroke) == 0);
        REQUIRE(l.arcs.size() == 1);
        return;
    }
    SECTION("disconnected or unrelated stroke is harmless") {
        CHECK(remove_redundant_loops(l, 0, {}) == 0);
        CHECK(remove_redundant_loops(l, 0, line(a, z, 5)) == 0);
        stroke.wires.push_back({0, 200, {{21000, 10000}, {22000, 10000}}});
        CHECK(remove_redundant_loops(l, 0, stroke) == 0);
        CHECK_THROWS(remove_redundant_loops(l, 0, line(a, a)));
        return;
    }
    CHECK(remove_redundant_loops(l, 0, stroke) > 0);
    CHECK(l.arcs.empty());
    CHECK(l.board.fixed_wires.empty());
    RouteResult r;
    r.nets.resize(2);
    r.nets[0] = stroke;
    CHECK(copper_connected(l.board, r, 0, true));
    CHECK(verify_routes(l.board, r, {}).empty());
}

TEST_CASE("On-grid splits, stable tie breaking and layer transitions", "[loop]") {
    auto l = layout();
    auto& b = l.board;
    b.fixed_wires = {{0, 0, 200, {{18000, 6000}, {2000, 6000}}}};
    auto r = line({14000.001, 6000}, {4000, 6000});
    SECTION("partial overlap") {
        CHECK(remove_redundant_loops(l, 0, r) == 1);
        REQUIRE(b.fixed_wires.size() == 2);
        CHECK(b.fixed_wires[0].pts.back().x == 14000.001);
        CHECK(b.fixed_wires[1].pts.front().x == 4000);
    }
    SECTION("two exact crossings") {
        r.wires[0].pts = {{14000, 5000}, {14000, 8000}, {4000, 8000}, {4000, 5000}};
        CHECK(remove_redundant_loops(l, 0, r) == 1);
        CHECK(b.fixed_wires.size() == 2);
    }
    SECTION("oldest of two paths wins") {
        b.fixed_wires.push_back({0, 0, 200, {{2000, 6000}, {10000, 14000}, {18000, 6000}}});
        CHECK(remove_redundant_loops(l, 0, line({2000, 6000}, {18000, 6000})) == 1);
        REQUIRE(b.fixed_wires.size() == 1);
        CHECK(b.fixed_wires[0].pts.size() == 3);
    }
    SECTION("new path through two barrels") {
        r = line({2000, 6000}, {5000, 9000});
        r.wires.push_back({2, 180, {{5000, 9000}, {15000, 9000}}});
        r.wires.push_back({0, 200, {{15000, 9000}, {18000, 6000}}});
        r.vias = {{0, {5000, 9000}}, {0, {15000, 9000}}};
        CHECK(remove_redundant_loops(l, 0, r) == 1);
    }
}

TEST_CASE("Splitting a circular run keeps exact endpoints, curvature and revision", "[loop]") {
    auto l = layout();
    l.arcs.push_back({0, {0, 150, {5000, 5000}, {10000, 10000}, {15000, 5000}}});
    CopperRevisions ages{{{PnsKind::Arc, 0}, 7}};
    auto r = line({6000, 8000}, {14000, 8000});
    REQUIRE(remove_redundant_loops(l, 0, r, {}, &ages) == 1);
    REQUIRE(l.arcs.size() == 2);
    CHECK(l.arcs[0].arc.end.x == 6000);
    CHECK(l.arcs[1].arc.start.y == 8000);
    for (const auto& a : l.arcs) CHECK(norm(a.arc.mid - Vec2{10000, 5000}) == Approx(5000));
    CHECK(ages.at({PnsKind::Arc, 1}) == 7);
    auto other = layout();
    other.board.fixed_wires = {{0, 0, 150, {{6000, 8000}, {14000, 8000}}}};
    other.arcs = {{0, {0, 150, {6000, 8000}, {10000, 10000}, {14000, 8000}}}};
    ages = {{{PnsKind::Track, 0}, 11}, {{PnsKind::Arc, 0}, 3}};
    REQUIRE(remove_redundant_loops(other, 0, r, {}, &ages) == 1);
    CHECK(other.arcs.empty());
    CHECK(ages.at({PnsKind::Track, 0}) == 11);
    r.wires.clear();
    r.arcs = {{0, 150, {5000, 5000}, {10000, 10000}, {15000, 5000}}};
    REQUIRE(remove_redundant_loops(other, 0, r) == 1);
    CHECK(other.board.fixed_wires.empty());
}

TEST_CASE("Conservative cleanup keeps branch junctions, locked vias and pours", "[loop]") {
    auto l = layout();
    auto& b = l.board;
    constexpr Vec2 a{5000, 5000}, z{15000, 5000};
    b.fixed_wires = {{0, 0, 200, {a, {8000, 8000}, z}}, {0, 0, 200, {{8000, 8000}, {8000, 12000}}}};
    auto r = line(a, z);
    CHECK(remove_redundant_loops(l, 0, r) == 0);
    b.fixed_wires.pop_back();
    b.planes.push_back({0, 0, {{7000, 7000}, {9000, 7000}, {9000, 9000}, {7000, 9000}}, {}});
    CHECK(remove_redundant_loops(l, 0, r) == 0);
    b.planes.clear();
    b.fixed_vias = {{0, 0, a, ViaKind::Through, -1, -1, true}};
    b.fixed_wires.push_back({0, 5, 200, {a, {5000, 12000}}, true});
    REQUIRE(remove_redundant_loops(l, 0, r) == 2);
    CHECK(b.fixed_vias[0].locked);
    REQUIRE(b.fixed_wires.size() == 1);
    CHECK(b.fixed_wires[0].locked);
}

std::string export_board(const Board& b) {
    auto text = stack().to_kicad_pcb("rigid");
    text.resize(text.rfind(')'));
    text.insert(text.find("(1 \"F.Mask\""), "(25 \"Edge.Cuts\" user) ");
    text += R"pcb(
(gr_rect (start 0 0) (end 30 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
(footprint "Land" (layer "F.Cu") (at 4 15) (property "Reference" "J1" (at 0 0) (layer "F.SilkS") (hide yes))
 (pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.7) (layers "*.Cu" "*.Mask") (net "DATA")))
(footprint "Land" (layer "F.Cu") (at 26 15) (property "Reference" "J2" (at 0 0) (layer "F.SilkS") (hide yes))
 (pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.7) (layers "*.Cu" "*.Mask") (net "DATA")))
)pcb";
    RouteResult r;
    r.nets.resize(b.nets.size());
    for (const auto& w : b.fixed_wires) r.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : b.fixed_vias) r.nets[v.net].vias.push_back({v.padstack, v.pos});
    return write_routed_kicad_pcb(b, r, read_kicad_pcb(text + ")"), false);
}

InteractiveStroke switched() {
    InteractiveStroke s;
    s.net = 0;
    s.runs = {{0, {{4000, 15000}, {10000, 15000}}},
              {2, {{10000, 15000}, {20000, 15000}}},
              {5, {{20000, 15000}, {26000, 15000}}}};
    return s;
}

TEST_CASE("A single history entry binds the active cross section, glosses and removes old copper", "[loop]") {
    auto l = layout();
    auto& b = l.board;
    pad(b, {4000, 15000}, -1);
    pad(b, {26000, 15000}, -1);
    b.fixed_wires = {{0, 0, 200, {{4000, 15000}, {7000, 18000}, {23000, 18000}, {26000, 15000}}}};
    auto model = stack();
    ImpedanceSynthesizer solver(model);
    InteractiveLoopRouter router(l, model, {"rigid"});
    auto s = switched();
    for (int layer : {0, 2, 5}) {
        auto d = router.dimensions(layer);
        StackupTrace t{"rigid", b.layers[layer].name,
                       layer == 2 ? LineGeometry::AsymmetricStripline : LineGeometry::Microstrip};
        t.width_um = d.width_um;
        CHECK(solver.solve(t).impedance_ohm == Approx(50).margin(.001));
        t.width_um = d.pair_width_um;
        t.spacing_um = d.gap_um;
        t.differential = true;
        CHECK(solver.solve(t).impedance_ohm == Approx(100).margin(.001));
    }
    CHECK(router.dimensions(0).gap_um != router.dimensions(2).gap_um);
    CHECK(router.dimensions(2).width_um != router.dimensions(5).width_um);
    CHECK_THROWS(router.dimensions(1));
    auto before = export_board(b);
    CHECK_FALSE(router.undo());
    s.runs.front().points.insert(s.runs.front().points.begin() + 1, {7000, 15000});
    REQUIRE(router.preview(s));
    CHECK(router.shown().board.fixed_vias.size() == 2);
    CHECK(router.committed().board.fixed_vias.empty());
    REQUIRE(router.commit());
    auto& after = router.committed().board;
    REQUIRE(after.fixed_wires.size() == 3);
    CHECK(after.fixed_wires[0].pts.size() == 2);
    RouteResult routes;
    routes.nets.resize(2);
    CHECK(copper_connected(after, routes, 0, true));
    CHECK(verify_routes(after, routes, {}).empty());
    auto bytes = export_board(after);
    CHECK(bytes != before);
    CHECK(read_kicad_pcb(bytes).vias.size() == 2);
    if (auto file = std::getenv("KR_LOOP_BOARD")) {
        std::ofstream out(file, std::ios::binary);
        REQUIRE(out << bytes);
    }
    REQUIRE(router.undo());
    CHECK(export_board(router.committed().board) == before);
    REQUIRE(router.redo());
    CHECK(export_board(router.committed().board) == bytes);
    CHECK_FALSE(router.redo());
    CHECK_FALSE(router.commit());
}

TEST_CASE("Pair drill breakouts, blocker rejection and shove modes", "[loop]") {
    auto l = layout();
    auto s = switched();
    s.mate = 1;
    InteractiveLoopRouter pair(l, stack(), {"rigid"});
    REQUIRE(pair.preview(s));
    CHECK(pair.shown().board.fixed_vias.size() == 4);
    const auto& wires = pair.shown().board.fixed_wires;
    REQUIRE(wires.size() == 6);
    for (int i = 0; i < 3; ++i) {
        auto d = pair.dimensions(wires[i].layer);
        auto k = i == 0 ? 0 : 1;
        CHECK(wires[i].width == d.pair_width_um);
        CHECK(norm(wires[i].pts[k] - wires[i + 3].pts[k]) - d.pair_width_um == Approx(d.gap_um).margin(.0011));
    }
    s.via = 2;
    CHECK_FALSE(pair.preview(s));
    CHECK_FALSE(pair.commit());
    s = switched();
    l.board.keepouts.push_back({Keepout::Kind::Via, -1, Shape::circle({10000, 15000}, 500)});
    InteractiveLoopRouter blocked(l, stack(), {"rigid"});
    CHECK_FALSE(blocked.preview(s));
    l.board.keepouts.clear();
    l.board.planes.push_back({1, 2, {{13000, 14000}, {16000, 14000}, {16000, 16000}, {13000, 16000}}, {}});
    InteractiveLoopRouter plane(l, stack(), {"rigid"});
    CHECK_FALSE(plane.preview(s));
    l.board.planes.clear();
    l.board.vias[0].layer_from = 0;
    l.board.vias[0].layer_to = 1;
    InteractiveLoopRouter span(l, stack(), {"rigid"});
    CHECK_FALSE(span.preview(s));
    l.board.vias[0].layer_from = l.board.vias[0].layer_to = -1;
    l.board.fixed_wires = {{1, 0, 200, {{4000, 4000}, {10000, 4000}}}};
    s.shove = PnsId{PnsKind::Track, 0};
    s.delta_um = {0, 500};
    for (auto mode : {PnsMode::Walkaround, PnsMode::HugAndPush, PnsMode::PushAndShove}) {
        s.mode = mode;
        InteractiveLoopRouter router(l, stack(), {"rigid"});
        REQUIRE(router.preview(s));
        REQUIRE(router.commit());
        CHECK(router.committed().board.fixed_wires.front().pts.front().y == 4500);
        REQUIRE(router.undo());
        CHECK(router.committed().board.fixed_wires.front().pts.front().y == 4000);
    }
    l.board.fixed_wires[0].locked = true;
    InteractiveLoopRouter locked(l, stack(), {"rigid"});
    CHECK_FALSE(locked.preview(s));
    s = switched();
    s.runs.resize(1);
    s.runs.front().mid = Vec2{7000, 14000};
    REQUIRE(locked.preview(s));
    CHECK(locked.shown().arcs.size() == 1);
}
} // namespace

namespace {
MechBody box(std::string name, MechPoint size = {1, 1, 1}) {
    MechBody b;
    b.name = std::move(name);
    auto [x, y, z] = size;
    b.vertices = {{0, 0, 0}, {x, 0, 0}, {x, y, 0}, {0, y, 0}, {0, 0, z}, {x, 0, z}, {x, y, z}, {0, y, z}};
    b.faces = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
    return b;
}
AssemblyInstance part(std::string name, MechPoint at, MechPoint size = {1, 1, 1}) {
    return {name, AssemblyGroup::InternalPcb, name, {at}, {box(name, size)}};
}
AssemblyTransform turn(MechPoint p, double theta) {
    return {p, {std::cos(theta), std::sin(theta), 0}, {-std::sin(theta), std::cos(theta), 0}, {0, 0, 1}};
}
double distance(MechPoint a, MechPoint b) {
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

TEST_CASE("Canvas state and real surface witnesses survive rotations and multi-selection", "[canvas]") {
    UnifiedCanvas c{CanvasViewMode::View2D, 987654321, -641833, 12.5, {"F.Cu", "B.Cu"}, {"U1", "K4"}};
    auto initial = c;
    for (int i = 0; i < 100; ++i) {
        REQUIRE(c.hotkey('3'));
        REQUIRE(c.mode == CanvasViewMode::View3D);
        REQUIRE(c.hotkey('2'));
    }
    CHECK_FALSE(c.hotkey('4'));
    CHECK(c == initial);
    CanvasCollision bvh({part("a", {}), part("b", {3, 0, 0}), part("c", {15, 0, 0})});
    auto q = bvh.drag({{"a", {{0, 0, 0}}}}, 2);
    REQUIRE(q.contacts.size() == 1);
    auto w = q.contacts[0];
    CHECK(w.first == "a");
    CHECK(w.second == "b");
    CHECK(w.gap_mm == Approx(2));
    CHECK(w.p_a.x == Approx(1));
    CHECK(w.p_b.x == Approx(3));
    CHECK(distance(w.p_a, w.p_b) == Approx(2));
    q = bvh.drag({{"a", {{2.25, 0, 0}}}});
    REQUIRE(q.contacts.size() == 1);
    w = q.contacts.front();
    CHECK(w.gap_mm == Approx(-.25));
    CHECK(w.first_face < 6);
    CHECK(w.second_face < 6);
    CHECK(distance(w.p_a, w.p_b) == Approx(.25));
    CHECK(bvh.drag({{"a", {{2, 0, 0}}}}).contacts.size() == 1);
    CHECK(bvh.drag({{"a", {{2, 0, 0}}}, {"b", {{8, 0, 0}}}}).contacts.empty());
    CHECK(bvh.drag({{"a", {{5, 0, 0}}}, {"b", {{5, 0, 0}}}}).contacts.size() == 1);
    CHECK(bvh.drag({{"a", turn({2.4, .2, 0}, std::numbers::pi / 4)}}).contacts.size() == 1);
    CHECK_THROWS(bvh.drag({{"absent", {}}}));
    CHECK_THROWS(bvh.drag({{"a", {{}, {0, 0, 0}}}}));
    CHECK_THROWS(bvh.drag({}, -1));
    CanvasCollision nested({part("in", {}), part("out", {-2, -2, -2}, {5, 5, 5})});
    CHECK(nested.drag({{"in", {}}}).closest->gap_mm == Approx(-3));
}

Package3D package() {
    FootprintSpec s;
    REQUIRE(lookup_footprint_preset("SOIC-8", s));
    return generate_package_3d(generate_footprint(s));
}

TEST_CASE("Local solid and indexed mesh loading rejects incomplete files", "[canvas]") {
    auto model = package();
    const auto step = canvas_model(model.step, "body", MechGroup::Connectors);
    const auto mesh = canvas_model(model.glb, "body", MechGroup::Connectors);
    REQUIRE(!mesh.empty());
    CHECK(mesh.size() == step.size());
    CHECK_THROWS(canvas_model("bad", "bad", MechGroup::PCB));
    CHECK_THROWS(canvas_model("glTF", "bad", MechGroup::PCB));
    model.glb.pop_back();
    CHECK_THROWS(canvas_model(model.glb, "bad", MechGroup::PCB));
    std::vector<CanvasTriangle> open{{MechPoint{0, 0, 0}, {0, 0, 1}, {0, 1, 0}}};
    CHECK_THROWS(canvas_mesh(open, "open", MechGroup::PCB));
    CHECK_THROWS(canvas_mesh({}, "empty", MechGroup::PCB));
}

// Small faceted exchange fixture. Each wall or fin is a separate solid.
std::string mechanical_step(const std::vector<MechBody>& bodies) {
    std::string s = "ISO-10303-21;\nHEADER;\nENDSEC;\nDATA;\n";
    int id = 0;
    auto record = [&](std::string text) {
        auto key = "#" + std::to_string(++id);
        s += key + "=" + text + ";\n";
        return key;
    };
    record("(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.))");
    for (const auto& body : bodies) {
        std::vector<std::string> vertices;
        for (auto v : body.vertices) {
            auto p = body.pose.apply(v);
            vertices.push_back(record("CARTESIAN_POINT('',(" + std::to_string(p.x) + "," + std::to_string(p.y) +
                                      "," + std::to_string(p.z) + "))"));
        }
        std::string faces;
        for (const auto& f : body.faces) {
            std::string refs;
            for (auto k : f) refs += (refs.empty() ? "" : ",") + vertices[k];
            auto loop = record("POLY_LOOP('',(" + refs + "))");
            auto bound = record("FACE_OUTER_BOUND(''," + loop + ",.T.)");
            faces += (faces.empty() ? "" : ",") + record("FACE('',(" + bound + "))");
        }
        auto shell = record("CLOSED_SHELL('',(" + faces + "))");
        record("FACETED_BREP('" + body.name + "'," + shell + ")");
    }
    return s + "ENDSEC;\nEND-ISO-10303-21;\n";
}

std::vector<AssemblyInstance> hardware() {
    std::vector<AssemblyInstance> result;
    auto add = [&](std::string name, const std::vector<MechBody>& pieces) {
        auto imported = canvas_model(mechanical_step(pieces), name, MechGroup::Enclosure);
        REQUIRE(imported.size() == pieces.size());
        result.push_back({name, AssemblyGroup::Enclosure, "frame", {}, std::move(imported)});
    };
    auto plate = [](MechPoint origin, MechPoint dimensions) {
        auto b = box("plate", dimensions);
        b.pose.translation = origin;
        return b;
    };
    add("enclosure",
        {plate({-2, -2, -1}, {51, 51, .5}), plate({-2, -2, 0}, {.5, 51, 7}), plate({48, -2, 0}, {.5, 51, 7}),
         plate({-2, -2, 0}, {51, .5, 7}), plate({-2, 48, 0}, {51, .5, 7})});
    std::vector<MechBody> sink = {plate({5, 11, 1.8}, {20, 20, 1})};
    for (int i = 0; i < 10; ++i) sink.push_back(plate({5. + 2 * i, 11, 2.8}, {.5, 20, 3}));
    add("heatsink", sink);
    add("busbar", {plate({32, 8, 1.4}, {4, 32, 1})});
    return result;
}

TEST_CASE("Dense incremental drags agree with exhaustive oriented box intersections", "[canvas]") {
    std::vector<AssemblyInstance> scene;
    std::size_t triangles = 0;
    for (int i = 0; i < 256; ++i) {
        auto a = part("u" + std::to_string(i), {double(i % 16) * 3, double(i / 16) * 3, 0});
        a.pieces.push_back(box("lead", {.5, .5, .25}));
        a.pieces.back().pose.translation = {.25, .25, 1};
        // Feed actual triangle faces to the narrow phase.
        for (auto& body : a.pieces) {
            auto quads = body.faces;
            body.faces.clear();
            for (const auto& f : quads) {
                body.faces.push_back({f[0], f[1], f[2]});
                body.faces.push_back({f[0], f[2], f[3]});
            }
        }
        scene.push_back(std::move(a));
    }
    for (auto& a : hardware()) scene.push_back(std::move(a));
    for (const auto& a : scene)
        for (const auto& p : a.pieces)
            for (const auto& f : p.faces) triangles += f.size() == 3;
    REQUIRE(triangles >= 5000);
    CanvasCollision bvh(scene);
    double worst = 0, total = 0;
    bool busbar_hit = false;
    constexpr int steps = 240;
    for (int i = 0; i < steps; ++i) {
        const double x = (i % 60) * .75, y = 3 * (i / 60 + 5) + .2, t = i * .047;
        CanvasPoses moving{{"u0", turn({x, y, .25}, t)}};
        const auto start = std::chrono::steady_clock::now();
        auto report = bvh.drag(moving);
        const auto ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        total += ms;
        worst = std::max(worst, ms);
        REQUIRE(report.closest);
        CHECK(distance(report.closest->p_a, report.closest->p_b) ==
              Approx(std::abs(report.closest->gap_mm)).margin(1e-8));
        REQUIRE(report.narrow_tests < scene.size());
        // Independent planar SAT for every main body. Z intervals overlap.
        const double c = std::cos(t), s = std::sin(t), r = (1 + std::abs(c) + std::abs(s)) / 2;
        std::set<std::string> expected, found;
        for (int j = 1; j < 256; ++j) {
            const auto& a = scene[j];
            const double dx = x + .5 * (c - s) - a.assembled.origin.x - .5,
                         dy = y + .5 * (c + s) - a.assembled.origin.y - .5;
            if (std::max({std::abs(dx), std::abs(dy), std::abs(c * dx + s * dy), std::abs(c * dy - s * dx)}) <=
                r + 1e-9)
                expected.insert(a.instance_path);
        }
        for (const auto& hit : report.contacts) {
            if (hit.second == "busbar") busbar_hit = true;
            if (!hit.first_piece && !hit.second_piece) found.insert(hit.second);
        }
        REQUIRE(found == expected);
    }
    CHECK(busbar_hit);
    std::cout << "Drag benchmark (" << scene.size() << " instances, " << triangles << " triangles, " << steps
              << " samples) mean " << total / steps << " ms, max " << worst << " ms\n";
    if (std::getenv("KR_CHECK_DRAG_TIME")) CHECK(worst < 16);
}

TEST_CASE("Fold scrubbing checks mounted bodies at intermediate and final angles", "[canvas]") {
    auto wing = part("wing", {4, 0, 0});
    auto connector = part("connector", {4, 0, 1});
    connector.motion_group = "wing";
    CanvasCollision scene({wing, connector, part("wall", {1, 0, -5}), part("stop", {-5, 0, -1})});
    std::vector<CanvasHinge> hinge = {{{}, {0, 1, 0}, 180, {"wing"}}};
    CHECK(scene.scrub(hinge, 0).query.contacts.empty());
    auto mid = scene.scrub(hinge, .5);
    CHECK(mid.poses.size() == 2);
    CHECK(mid.poses.at("connector").origin.z == Approx(-4));
    REQUIRE(mid.query.closest);
    CHECK(mid.query.closest->second == "wall");
    CHECK(mid.query.closest->gap_mm < 0);
    auto end = scene.scrub(hinge, 1);
    REQUIRE(end.query.closest);
    CHECK(end.query.closest->second == "stop");
    CHECK(end.query.closest->gap_mm < 0);
    CHECK_THROWS(scene.scrub(hinge, 1.1));
    CHECK_THROWS(scene.scrub(hinge, -.1));
    CHECK(scene.sweep("{}").status == FoldStatus::Unknown);
}

McadHostSession host_session() {
    McadHostSession h;
    h.board.transaction = "base";
    h.board.sequence = 1;
    h.board.board_sha256 = input_sha256("board");
    h.board.base_sha256 = input_sha256("base");
    constexpr int m = 1000000;
    auto& items = h.board.items;
    items["edge"] = {IdxKind::Outline,    IdxShape::Rect, {{0, 0}, {60 * m, 60 * m}}, 0, 0, 0, false, true,
                     input_sha256("edge")};
    items["hole"] = {IdxKind::MountingHole, IdxShape::Pose, {{10 * m, 10 * m}}, 0, 0, m, false, true,
                     input_sha256("hole")};
    items["part"] = {IdxKind::Component,  IdxShape::Pose, {{20 * m, 20 * m}}, 0, m, 0, false, false,
                     input_sha256("part")};
    items["keep"] = {IdxKind::Keepout,
                     IdxShape::Polygon,
                     {{30 * m, 30 * m}, {35 * m, 30 * m}, {35 * m, 35 * m}, {30 * m, 35 * m}},
                     0,
                     0,
                     0,
                     false,
                     false,
                     input_sha256("keep")};
    h.parts["part"] = {"U1", {m, 2 * m}};
    return h;
}

TEST_CASE("Docked review accepts only verified, explicitly approved geometry and rolls it back", "[canvas]") {
    auto host = host_session();
    const auto before = idx_json(host.board);
    constexpr int m = 1000000;
    auto changes = host.board.items;
    changes["edge"].points[1] = {70 * m, 60 * m};
    changes["hole"].points[0] = {12 * m, 10 * m};
    changes["keep"].points = {{32 * m, 32 * m}, {37 * m, 32 * m}, {37 * m, 37 * m}, {32 * m, 37 * m}};
    changes["part"].points[0] = {22 * m, 20 * m};
    const auto message = idx_propose(host.board, "review", changes);
    const auto xml = idx_xml(message);
    auto trusted = [&](std::string_view bytes) { return bytes == xml; };
    McadReviewPanel locked(host);
    locked.import_idx(xml, trusted);
    CHECK(locked.diff("review/edge").state == McadState::REJECTED);
    CHECK(locked.diff("review/hole").state == McadState::REJECTED);
    CHECK_THROWS(locked.commit());
    auto verify = [](const McadProposal& p) { return p.override_lock_ack == "ack-" + p.target; };
    McadReviewPanel panel(host, verify);
    CHECK_THROWS(panel.import_idx(xml, {}));
    CHECK_THROWS(panel.import_idx("bad", trusted));
    auto allow = [](std::string_view) { return true; };
    CHECK_THROWS(panel.import_idx("{", allow));
    auto stale = message;
    stale.base_sha256 = input_sha256("stale");
    CHECK_THROWS(panel.import_idx(idx_json(stale), allow));
    CHECK(panel.rows().empty());
    panel.import_idx(xml, trusted, {{"hole", "ack-hole"}, {"edge", "ack-edge"}});
    REQUIRE(panel.rows().size() == 4);
    CHECK(panel.diff("review/edge").before == host.board.items.at("edge"));
    CHECK(panel.diff("review/edge").proposed == changes.at("edge"));
    CHECK_THROWS(panel.commit());
    for (const auto& id : panel.rows())
        CHECK(panel.decide(id, McadSide::ECAD, IdxDecision::Accept).state == McadState::ACCEPTED);
    CHECK(idx_json(host.board) == before);
    CHECK(panel.commit() != message.board_sha256);
    CHECK(host.board.items == changes);
    CHECK(panel.rollback() == message.board_sha256);
    CHECK(idx_json(host.board) == before);
    CHECK_THROWS(panel.rollback());
    auto turn_part = changes.at("part");
    turn_part.angle = 90000;
    CHECK_THROWS(panel.import_idx(idx_json(idx_propose(host.board, "lossy", {{"part", turn_part}})), allow));
    CHECK(panel.rows().size() == 4);
    turn_part.points = host.board.items.at("part").points;
    panel.import_idx(idx_json(idx_propose(host.board, "spin", {{"part", turn_part}})), allow);
    auto row = panel.propose({"other",
                              McadSide::ECAD,
                              message.board_sha256,
                              "Move instead",
                              "part",
                              MoveComponent{{m, 0}},
                              {},
                              "spin/part"});
    CHECK(row.state == McadState::COUNTER_PROPOSED);
    CHECK(read_idx_xml(panel.export_idx("other")).items.at("part") == row.proposed);
    CHECK_THROWS(panel.export_idx("spin/part"));
    CHECK(panel.diff("spin/part").state == McadState::REJECTED);
    CHECK(panel.decide("other", McadSide::MCAD, IdxDecision::Reject).state == McadState::REJECTED);
    CHECK_THROWS(panel.commit());
    CHECK(idx_json(host.board) == before);
}
} // namespace

namespace {
TEST_CASE("Cylindrical fold sweep finds an obstruction between two clear poses", "[canvas]") {
    auto base = part("root", {-9, 0, -.1}, {7, 2, .2});
    auto leaf = part("leaf", {4, 0, -.1}, {4, 2, .2});
    auto post = part("post", {.95, .5, -5}, {.1, 1, .2});
    post.pieces.front().group = MechGroup::Enclosure;
    CanvasCollision assembly({base, leaf, post});
    std::vector<CanvasHinge> hinges = {{{}, {0, 1, 0}, 180, {"leaf"}, 1}};
    CHECK(assembly.scrub(hinges, 0).query.contacts.empty());
    CHECK_FALSE(assembly.scrub(hinges, .5).query.contacts.empty());
    CHECK(assembly.scrub(hinges, 1).query.contacts.empty());
    const std::string sidecar = R"({
        "schema_version":2,"stiffeners":[],"coverlay_openings":[],
        "stackup_zones":[
          {"kind":"rigid","polygon_nm":[[-9000000,0],[-2000000,0],[-2000000,2000000],[-9000000,2000000]],
           "copper_layers":["F.Cu","B.Cu"]},
          {"kind":"flex","polygon_nm":[[-2000000,0],[4000000,0],[4000000,2000000],[-2000000,2000000]],
           "dielectric_nm":50000,"copper_layers":["F.Cu","B.Cu"]},
          {"kind":"rigid","polygon_nm":[[4000000,0],[8000000,0],[8000000,2000000],[4000000,2000000]],
           "copper_layers":["F.Cu","B.Cu"]}],
        "bend_zones":[{"polygon_nm":[[0,0],[3200000,0],[3200000,2000000],[0,2000000]],
            "axis_nm":[[0,0],[0,2000000]],"min_radius_nm":500000,"angle_deg":180}],
        "fold_sequence":{"root_region":0,"steps":[
            {"bend":0,"parent":0,"child":2,"radius_nm":1000000,"neutral_z_nm":0}],
            "bodies":{"root":0,"leaf":2,"post":null}}
    })";
    auto audit = assembly.sweep(sidecar);
    LivePcbCanvas live({post});
    auto text = sidecar;
    text.replace(text.rfind("root"), 4, "region-0");
    text.replace(text.find("leaf"), 4, "region-2");
    CHECK_THROWS(live.scrub(0));
    CHECK_THROWS(live.folds(text, 0));
    live.select("post");
    live.drag({}, 0);
    live.folds(text, .2);
    REQUIRE(live.fold_report()->status == FoldStatus::Fail);
    CHECK(live.query().contacts.empty());
    live.scrub(.5);
    REQUIRE_FALSE(live.query().contacts.empty());
    CHECK(live.query().closest->second == "post");
    CHECK(live.query().closest->volume_mm3 > 0);
    live.select("region-2");
    CHECK_THROWS(live.drag({}, 1));
    CHECK_THROWS(live.import("", "other", AssemblyGroup::Fixture));
    CHECK_THROWS(live.scrub(-.1));
    live.scrub(1);
    CHECK(live.query().contacts.empty());
    live.scrub(0);
    CHECK(live.pose("region-2").origin.z == Approx(0).margin(1e-9));
    post.assembled.origin = {-5, .5, -.1};
    LivePcbCanvas fixed({post});
    fixed.folds(text, .2);
    for (double fraction : {0., .5, 1.}) {
        fixed.scrub(fraction);
        REQUIRE(fixed.query().closest);
        CHECK(fixed.query().closest->first == "post");
        CHECK(fixed.query().closest->second == "region-0");
        CHECK(fixed.query().closest->gap_mm < 0);
    }
    // A thicker leaf collides with the root at 180 degrees.
    post.assembled.origin = {20, 0, 0};
    LivePcbCanvas thick({post});
    thick.folds(text, 1.2);
    CHECK(thick.query().contacts.empty());
    thick.scrub(1);
    REQUIRE(thick.query().closest);
    CHECK(thick.query().closest->second == "region-0");
    CHECK(thick.query().closest->gap_mm < 0);
    INFO(audit.unknown);
    REQUIRE(audit.status == FoldStatus::Fail);
    REQUIRE(audit.first);
    REQUIRE(audit.first->contact);
    CHECK(audit.first->contact->angle_deg > 0);
    CHECK(audit.first->contact->angle_deg < 180);
    REQUIRE(audit.poses.size() == 2);
    CHECK_FALSE(audit.poses[0]);
    CHECK_FALSE(audit.poses[1]);
}
} // namespace

namespace {
TEST_CASE("Live assembly keeps selection and camera while a drag crosses a wall", "[canvas][item867]") {
    LivePcbCanvas c({part("J1", {}), part("edge", {2, 0, 0})});
    c.view.focus_x_nm = 11234567;
    c.view.focus_y_nm = -918273;
    c.view.pixels_per_mm = 12.125;
    CHECK_THROWS(c.select("absent"));
    CHECK_THROWS(c.drag({}, 90));
    c.select("J1");
    const auto original = c.view;
    for (char k : {'3', '2'}) {
        REQUIRE(c.view.hotkey(k));
        const auto delta = c.board_delta(c.project({2, 3, 0}) - c.project({0, 0, 0}));
        CHECK(delta.x == Approx(2));
        CHECK(delta.y == Approx(3));
        c.drag({.75, 0, 0}, 0);
    }
    CHECK(c.view == original);
    REQUIRE(c.query().contacts.size() == 1);
    CHECK(c.query().closest->gap_mm == Approx(-.5));
    CHECK(c.query().closest->volume_mm3 == Approx(.5));
    const auto faces = c.faces();
    CHECK(std::ranges::count(faces, true, &LiveFace::warning) == 2);
    c.view.hotkey('3');
    CHECK(c.faces().size() >= 6);
    c.drag({1.5, 0, 0}, 90);
    CHECK(c.query().closest->volume_mm3 == Approx(1));
    c.select("edge");
    c.drag({1.1, 0, 0}, 0);
    CHECK(c.query().closest->gap_mm == Approx(.1));
    CHECK(c.query().closest->volume_mm3 == 0);
    const auto before = c.faces().size();
    CHECK_THROWS(c.import("glTF", "J1", AssemblyGroup::Fixture));
    CHECK(c.faces().size() == before);
    CHECK(c.pose("edge").origin.x == Approx(3.1));
    auto model = package();
    for (const auto& bytes : {model.step, model.glb}) {
        c.import(bytes, "J1", AssemblyGroup::Connector);
        CHECK(c.pose("J1").origin.x == Approx(3));
        CHECK(c.pose("edge").origin.x == Approx(3.1));
    }
    auto invalid = model.glb;
    invalid.replace(invalid.find("2.0"), 3, "1.0");
    CHECK_THROWS(c.import(invalid, "X", AssemblyGroup::Fixture));
    CHECK_THROWS(c.import(model.step.substr(0, model.step.size() - 3), "X", AssemblyGroup::Fixture));
    CHECK(c.instances().size() == 2);
    for (auto& a : hardware()) {
        c.import(mechanical_step(a.pieces), a.instance_path, a.group);
        CHECK(c.view.selection.contains(a.instance_path));
    }
    CHECK(c.instances().size() == 5);
    c.select("edge");
    c.drag({-3.1, 0, 0}, 0);
    CHECK(c.pose("edge").origin.x == Approx(0).margin(1e-9));
}

TEST_CASE("Exact volumes include containment and rotated corners", "[canvas][item867]") {
    CanvasCollision nested({part("inside", {}), part("outside", {-2, -2, -2}, {5, 5, 5})});
    CHECK(nested.drag({{"inside", {}}}).closest->volume_mm3 == Approx(1));
    CanvasCollision boxes({part("a", {}), part("b", {})});
    auto q = boxes.drag({{"a", turn({}, std::numbers::pi / 4)}});
    REQUIRE(q.closest);
    CHECK(q.closest->volume_mm3 == Approx(std::sqrt(2.) - 1));
}

TEST_CASE("Live incremental motion detects every planted STEP overlap", "[canvas][item867]") {
    auto scene = hardware();
    for (int i = 0; i < 1024; ++i)
        scene.push_back(part("U" + std::to_string(i), {1.5 * (i % 32), 1.5 * (i / 32), 0}));
    LivePcbCanvas live(std::move(scene));
    live.select("U0");
    std::vector<double> samples;
    std::vector<double> first;
    const std::array targets{"enclosure", "heatsink", "busbar"};
    for (int repeat = 0; repeat < 4; ++repeat) {
        for (int i = 0; i < 240; ++i) {
            const double d = (i / 3) * .2;
            const std::array<MechPoint, 3> centres{
                {{-1.75, 5 + d, 2}, {5.25 + d, 12, 2.3}, {34, 10 + d, 1.9}}};
            const auto centre = centres[i % 3];
            const double t = i * .025;
            const auto p = live.pose("U0").origin;
            MechPoint delta{centre.x - p.x - .5 * (std::cos(t) - std::sin(t)),
                            centre.y - p.y - .5 * (std::cos(t) + std::sin(t)), centre.z - p.z - .5};
            live.view.hotkey(i % 2 ? '2' : '3');
            const auto start = std::chrono::steady_clock::now();
            live.drag(delta, (i ? .025 : repeat ? -239 * .025 : 0) * 180 / std::numbers::pi);
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (repeat) samples.push_back(ms);
            const auto& q = live.query();
            REQUIRE(q.closest);
            REQUIRE(q.closest->second == targets[i % 3]);
            REQUIRE(q.closest->gap_mm < 0);
            REQUIRE(q.closest->volume_mm3 > 0);
            REQUIRE(q.narrow_tests < 32);
            if (!repeat)
                first.push_back(q.closest->gap_mm);
            else
                CHECK(q.closest->gap_mm == Approx(first[i]).margin(1e-9));
        }
    }
    std::sort(samples.begin(), samples.end());
    const auto mid = samples.size() / 2;
    std::cout << "1027 instances, 720 updates, ms min " << samples.front() << ", median "
              << (samples[mid - 1] + samples[mid]) * .5 << ", max " << samples.back() << '\n';
    if (std::getenv("KR_CHECK_DRAG_TIME")) CHECK(samples.back() < 16);
}
} // namespace
