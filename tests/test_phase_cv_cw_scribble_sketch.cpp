// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/topological_sketch_router.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

#include <catch2/catch_test_macros.hpp>

#include "kr/bus_router.hpp"
#include "route_checks.hpp"
#include "trunk_fixture.hpp"

namespace {
using namespace kr;

Board board() {
    Board b;
    b.resolution_value = 1000;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {70000, 0}, {70000, 40000}, {0, 40000}}};
    b.vias.push_back({"through", 600, 300});
    return b;
}

TrunkPin pair(Board& b, Vec2 a, Vec2 z, int end_layer = 0) {
    int id = static_cast<int>(b.nets.size());
    Net n;
    n.name = "D" + std::to_string(id);
    n.clearance = n.width = 200;
    n.via = 0;
    for (int i : {0, 1}) {
        Vec2 p = i ? z : a;
        n.pads.push_back(static_cast<int>(b.pads.size()));
        b.pads.push_back(
            {i ? "J2" : "J1", std::to_string(id + 1), id, p, {{i ? end_layer : 0, Shape::circle(p, 200)}}});
    }
    b.nets.push_back(n);
    return {id, a, z, 0, end_layer};
}

// Produce native boards from the exact same fixture and committed routes
// used by the verifier. Preserve arcs when comparing transaction bytes.
std::string native(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    os << "(kicad_pcb (version " << kMaxSupportedKiCadPcbVersion << R"()
(generator "pcbnew")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
)";
    int id = 0;
    for (const auto& n : b.nets) os << "(net " << ++id << " \"" << n.name << "\")\n";
    auto xy = [&](Vec2 p) { os << p.x / 1000 << " " << p.y / 1000; };
    for (auto ref : {"J1", "J2"}) {
        os << "(footprint \"Header\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"" << ref
           << "\" (at 10 10) (layer \"F.SilkS\") (hide yes))\n";
        for (const auto& p : b.pads)
            if (p.ref == ref) {
                os << "(pad \"" << p.pin << "\" smd circle (at ";
                xy(p.pos);
                os << ") (size 0.4 0.4) (layers \"F.Cu\") (net " << p.net + 1 << " \"" << b.nets[p.net].name
                   << "\"))\n";
            }
        os << ")\n";
    }
    os << "(gr_poly (pts ";
    for (auto p : b.boundaries.front()) {
        os << "(xy ";
        xy(p);
        os << ")";
    }
    os << ") (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n";
    for (const auto& c : b.cutouts) {
        os << "(gr_circle (center ";
        xy(c.a);
        os << ") (end ";
        xy(c.a + Vec2{c.r, 0});
        os << ") (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n";
    }
    for (const auto& k : b.keepouts) {
        os << R"((zone (net 0) (layer "F.Cu") (hatch edge 0.5)
          (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
          (polygon (pts )";
        for (auto v : k.shape.pts) {
            os << "(xy ";
            xy(v);
            os << ")";
        }
        os << ")))\n";
    }
    for (const auto& v : b.fixed_vias) {
        os << "(via (at ";
        xy(v.pos);
        os << ") (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (free yes))\n";
    }
    for (const auto& w : b.fixed_wires) {
        os << "(segment (start ";
        xy(w.pts.front());
        os << ") (end ";
        xy(w.pts.back());
        os << ") (width " << w.width / 1000 << ") (layer \"F.Cu\") (net " << w.net + 1 << "))\n";
    }
    os << ")";
    auto pcb = read_kicad_pcb(os.str());
    KiCadEditSet edits;
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        const auto& route = r.nets[i];
        auto fill = [&](KiCadSegment& s, int layer, double width, Vec2 a, Vec2 z) {
            s.layer = b.layers[layer].name;
            s.net_name = b.nets[i].name;
            s.net_id = pcb.find_net(s.net_name)->id;
            s.width_um = width;
            s.start_um = a;
            s.end_um = z;
        };
        for (const auto& w : route.wires)
            for (std::size_t k = 1; k < w.pts.size(); ++k)
                fill(edits.add_segments.emplace_back(), w.layer, w.width, w.pts[k - 1], w.pts[k]);
        for (const auto& a : route.arcs) {
            auto& arc = edits.add_arcs.emplace_back();
            fill(arc, a.layer, a.width, a.start, a.end);
            arc.mid_um = a.mid;
        }
        for (const auto& v : route.vias)
            edits.add_vias.push_back(make_kicad_via(b, static_cast<int>(i), v.padstack, v.pos, false, &pcb));
    }
    return pcb.write_with_edits(edits);
}

void check(const Board& b, const RouteResult& r) {
    RouterOptions opt;
    opt.clearance_margin_um = 0;
    auto errors = verify_routes(b, r, opt);
    INFO((errors.empty() ? "clear" : errors.front().what));
    REQUIRE(errors.empty());
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        REQUIRE(krtest::copper_connected(b, r, static_cast<int>(i), true));
}

template <class Plan>
TrunkPreview proof(const Board& b, Plan plan, const char* name) {
    ScribbleTrunkRouter studio(b);
    auto before = native(b, studio.committed());
    REQUIRE_FALSE(studio.commit());
    REQUIRE_FALSE(studio.undo());
    auto first = studio.preview(plan);
    INFO(first.error);
    REQUIRE(first.legal());
    REQUIRE(native(b, studio.committed()) == before);
    auto bytes = native(b, first.routes);
    plan.rules.threads = 4;
    std::reverse(plan.pins.begin(), plan.pins.end());
    auto parallel = studio.preview(plan);
    REQUIRE(parallel.legal());
    REQUIRE(native(b, parallel.routes) == bytes);
    REQUIRE(first.length_nm == parallel.length_nm);
    REQUIRE(first.min_gap_nm == parallel.min_gap_nm);
    REQUIRE(first.min_gap_nm.value() >= plan.rules.spacing_nm);
    REQUIRE(first.min_lane_gap_nm.value() >= plan.rules.spacing_nm);
    REQUIRE(first.min_obstacle_gap_nm.value() >= plan.rules.spacing_nm);
    REQUIRE(studio.commit());
    check(b, studio.committed());
    REQUIRE(native(b, studio.committed()) == bytes);
    REQUIRE(studio.undo());
    REQUIRE(native(b, studio.committed()) == before);
    REQUIRE(studio.redo());
    REQUIRE_FALSE(studio.redo());
    REQUIRE(native(b, studio.committed()) == bytes);
    REQUIRE_FALSE(studio.preview(plan).legal());
    if (const char* dir = std::getenv("KR_TRUNK_PROOFS")) {
        std::ofstream file(std::filesystem::path(dir) / name, std::ios::binary);
        file << bytes;
        file.close();
        REQUIRE(file.good());
    }
    return first;
}

TEST_CASE("CV freehand sixteen-lane contour, gather, spread and reversible preview", "[trunk]") {
    auto b = board();
    b.boundaries = {{{0, 0},
                     {18000, 0},
                     {20000, 10050},
                     {30000, 15050},
                     {44000, 15050},
                     {46000, 0},
                     {70000, 0},
                     {70000, 40000},
                     {0, 40000}}};
    ScribbleStroke s;
    for (int n = 0; n < 16; ++n)
        s.pins.push_back(pair(b, {3000, 14000 + (n - 7.5) * 800}, {63000, 20000 + (n - 7.5) * 850}));
    auto fixed = pair(b, {36000, 23200}, {41000, 23200});
    b.fixed_wires.push_back({fixed.net, 0, 200, {fixed.source, fixed.sink}, true});
    s.guide = {{15000, 14000}, {16000, 14004}, {18000, 13999}, {20000, 14000}, {24000, 15999},
               {32000, 20000}, {36000, 20004}, {36000, 20004}, {53000, 20000}};
    s.rules.fillets = true;
    auto out = proof(b, s, "scribble.kicad_pcb");
    REQUIRE(out.cuts.size() == 3);
    REQUIRE(out.inversions == 0);
    // The lower edge displaces the whole bus above its nominal lane.
    REQUIRE(out.routes.nets[0].wires.front().pts.front().y == 8000);
    bool translated = false;
    for (auto& wire : out.routes.nets[0].wires)
        for (auto p : wire.pts)
            if (p.x > 15000 && p.x < 21000 && p.y > 11060 && p.y < 11080) translated = true;
    REQUIRE(translated);
    REQUIRE(out.routes.nets_complete == 16);
    REQUIRE(out.length_nm[0] > 60000000);
    REQUIRE(std::any_of(out.routes.nets.begin(), out.routes.nets.end(),
                        [](const auto& n) { return !n.arcs.empty(); }));
}

TEST_CASE("CW staggered pitch, inverted escapes, split around a cutout and two branch trunks", "[trunk]") {
    auto b = board();
    SketchPlan p;
    p.rules.bridge_layer = 1;
    p.trunks = {{-1, 0, {{15000, 20000}, {35000, 20000}}, {10000000}},
                {0, 0, {{38000, 19199}, {40000, 19199}, {47000, 13000}, {52000, 13000}}, {4400000}},
                {0, 0, {{38000, 20801}, {40000, 20801}, {47000, 27000}, {52000, 27000}}, {4400000}}};
    const double y[] = {16500, 17300, 18300, 19500, 20500, 21600, 22500, 23300};
    for (int i = 0; i < 8; ++i) {
        int row = i == 3 ? 4 : i == 4 ? 3 : i;
        auto pin =
            pair(b, {3000. + (row % 2) * 950, y[row]}, {64000., (i < 4 ? 13000 : 27000) + (i % 4 - 1.5) * 900});
        p.pins.push_back({pin, i < 4 ? 1u : 2u});
    }
    b.cutouts.push_back(Shape::circle({25000, 20000}, 1200));
    b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(25700, 18800, 26400, 21200)});
    for (int side : {-1, 1})
        for (int j = -3; j <= 3; ++j) b.fixed_vias.push_back({-1, 0, {25000. + 1100 * j, 20000. + side * 4400}});
    auto out = proof(b, p, "sketch.kicad_pcb");
    REQUIRE(out.inversions == 1);
    REQUIRE(out.lane_order[1] == std::vector<int>{0, 1, 2, 3});
    REQUIRE(out.lane_order[2] == std::vector<int>{4, 5, 6, 7});
    REQUIRE(out.routes.nets[4].vias.size() + out.routes.nets[3].vias.size() >= 2);
    for (int n : {3, 4}) {
        bool around = false, regathered = false;
        for (auto& w : out.routes.nets[n].wires)
            for (auto q : w.pts) {
                double side = n == 3 ? -1 : 1;
                if (std::abs(q.x - 25000) < 2000 && (q.y - 20000) * side >= 1800) around = true;
                if (q.x > 27000 && q.x < 36000 && std::abs(q.y - 20000) < 250) regathered = true;
            }
        REQUIRE(around);
        REQUIRE(regathered);
    }
}

TEST_CASE("CW preflights every cut and invalidates stale successful drafts", "[trunk]") {
    auto b = board();
    SketchPlan p;
    p.trunks = {{-1, 0, {{10000, 20000}, {18000, 20000}, {25000, 20000}}, {800000, 800000}},
                {0, 0, {{30000, 19800}, {40000, 19800}}, {400000}},
                {0, 0, {{30000, 20200}, {40000, 20200}}, {400000}}};
    for (int i = 0; i < 2; ++i) {
        double y = 19800 + 400 * i;
        p.pins.push_back({pair(b, {3000, y}, {63000, y}), static_cast<std::size_t>(i + 1)});
    }
    // The two escapes are already at track pitch, with fine-pitch lands.
    for (auto& pad : b.pads) pad.copper.front().shape.r = 100;
    TopologicalSketchRouter router(b);
    auto ok = router.preview(p);
    INFO(ok.error);
    REQUIRE(ok.legal());
    REQUIRE(ok.min_gap_nm == 200000);
    REQUIRE(ok.length_nm[0] == 60000000);
    check(b, ok.routes);
    p.trunks[0].widths_nm[1]--;
    p.trunks[2].widths_nm[0] = 251000;
    auto failed = router.preview(p);
    REQUIRE_FALSE(failed.legal());
    REQUIRE(failed.routes.nets.empty());
    REQUIRE(failed.cuts.size() == 4);
    REQUIRE(failed.cuts[0].deficit_nm == 0);
    REQUIRE(failed.cuts[1].required_nm == 800000);
    REQUIRE(failed.cuts[1].deficit_nm == 1);
    REQUIRE(failed.cuts[3].deficit_nm == 149000);
    REQUIRE_FALSE(router.commit());
    REQUIRE(router.committed().connections == 0);

    auto rejects = [&](SketchPlan invalid) { REQUIRE_FALSE(router.preview(invalid).error.empty()); };
    p.trunks[0].widths_nm[1]++;
    p.trunks[2].widths_nm[0] = 400000;
    auto bad = p;
    bad.trunks[1].parent = 1;
    rejects(bad);
    bad = p;
    bad.trunks[1].widths_nm[0] = -1;
    rejects(bad);
    bad = p;
    bad.pins[1].pin.net = 0;
    rejects(bad);
    bad = p;
    bad.pins.pop_back();
    rejects(bad);
    bad = p;
    bad.trunks.front().guide[1] = bad.trunks.front().guide[0];
    rejects(bad);
    bad = p;
    bad.rules.threads = 0;
    rejects(bad);
    bad = p;
    bad.rules.width_nm = std::numeric_limits<std::int64_t>::max();
    rejects(bad);
    bad = p;
    bad.rules.bridge_layer = 8;
    rejects(bad);
    bad = p;
    bad.pins[1].pin.source.x = std::numeric_limits<double>::infinity();
    rejects(bad);
}

TEST_CASE("CW layer waypoints require a legal stack and a clear drill column", "[trunk]") {
    auto b = board();
    SketchPlan p;
    p.trunks = {{-1, 0, {{10000, 20000}, {25000, 20000}}, {800000}},
                {0, 1, {{30000, 20000}, {40000, 20000}}, {800000}},
                {1, 0, {{40000, 20000}, {52000, 20000}}, {800000}}};
    p.pins.push_back({pair(b, {3000, 20000}, {63000, 20000}), 2});
    auto result = TopologicalSketchRouter(b).preview(p);
    INFO(result.error);
    REQUIRE(result.legal());
    REQUIRE(result.routes.nets[0].vias.size() == 2);
    REQUIRE(result.routes.nets[0].vias.back().pos.x == 40000);
    check(b, result.routes);
    b.via_span_rules.enforce_drill_pairs = true;
    REQUIRE_FALSE(TopologicalSketchRouter(b).preview(p).legal());
    b.via_span_rules.enforce_drill_pairs = false;
    b.keepouts.push_back({Keepout::Kind::Via, -1, Shape::circle({40000, 20000}, 100)});
    REQUIRE_FALSE(TopologicalSketchRouter(b).preview(p).legal());
    b.keepouts.clear();
    b.vias[0].drill = 0;
    REQUIRE_FALSE(TopologicalSketchRouter(b).preview(p).legal());
    b.nets[0].via = -1;
    REQUIRE_FALSE(TopologicalSketchRouter(b).preview(p).legal());
}

TEST_CASE("CV exact tangent to a fixed track and a one nm shortfall between samples", "[trunk]") {
    auto b = board();
    ScribbleStroke s;
    s.pins = {pair(b, {3000, 20000}, {63000, 20000})};
    s.guide = {{10000, 20000}, {50000, 20000}};
    s.corridor_nm = 400000;
    b.fixed_wires.push_back({-1, 0, 201.001, {{25001, 20400.501}, {25002, 20400.501}}, true});
    auto draft = ScribbleTrunkRouter(b).preview(s);
    REQUIRE(draft.legal());
    REQUIRE(draft.min_gap_nm == 200000);
    check(b, draft.routes);
    for (auto& p : b.fixed_wires.front().pts) p.y -= 0.001;
    REQUIRE_FALSE(ScribbleTrunkRouter(b).preview(s).legal());
    b.fixed_wires.clear();
    b.keepouts.push_back({Keepout::Kind::Wire, 0, Shape::rect(24601, 19000, 24602, 21000)});
    REQUIRE_FALSE(ScribbleTrunkRouter(b).preview(s).legal());
    s.corridor_nm = 6000000;
    auto detour = ScribbleTrunkRouter(b).preview(s);
    REQUIRE(detour.legal());
    REQUIRE(detour.length_nm[0] > 60000000);
    check(b, detour.routes);
    s.guide = {{10000, 20000}, {20000, 20000}, {12000, 20000}};
    REQUIRE_FALSE(ScribbleTrunkRouter(b).preview(s).legal());
    s.guide.clear();
    REQUIRE_FALSE(ScribbleTrunkRouter(b).preview(s).legal());
    s.guide = {{10000, 20000}, {std::numeric_limits<double>::quiet_NaN(), 20000}};
    REQUIRE_FALSE(ScribbleTrunkRouter(b).preview(s).legal());
}

TEST_CASE("CV successive edits preserve old arcs and reject disconnected pad endpoints", "[trunk]") {
    auto b = board();
    auto a = pair(b, {3000, 10000}, {63000, 12000});
    auto z = pair(b, {3000, 17000}, {63000, 17000});
    ScribbleTrunkRouter router(b);
    ScribbleStroke s;
    s.rules.fillets = true;
    s.pins = {a};
    s.guide = {{15000, 10000}, {25000, 10000}, {30000, 12000}, {50000, 12000}};
    REQUIRE(router.preview(s).legal());
    REQUIRE(router.commit());
    REQUIRE_FALSE(router.committed().nets[0].arcs.empty());
    auto before = native(b, router.committed());
    s.pins = {z};
    s.guide = {{15000, 17000}, {50000, 17000}};
    s.pins[0].sink.x -= 1000;
    REQUIRE_FALSE(router.preview(s).legal());
    REQUIRE_FALSE(router.commit());
    s.pins[0] = z;
    REQUIRE(router.preview(s).legal());
    REQUIRE(router.commit());
    check(b, router.committed());
    REQUIRE(router.undo());
    REQUIRE(native(b, router.committed()) == before);
    REQUIRE(router.preview(s).legal());
    router.cancel();
    REQUIRE_FALSE(router.commit());
    REQUIRE(router.redo());
    check(b, router.committed());
}
TEST_CASE("CW an exact-width throat after a wider vertical weave", "[trunk]") {
    auto b = board();
    SketchPlan p;
    p.trunks = {{-1, 0, {{18000, 7000}, {18000, 23000}, {18000, 30000}}, {5000000, 400000}}};
    p.pins.push_back({pair(b, {18000, 3000}, {18000, 37000}, 1), 0});
    b.cutouts.push_back(Shape::circle({18000, 14000}, 850));
    auto out = TopologicalSketchRouter(b).preview(p);
    INFO(out.error);
    REQUIRE(out.legal());
    check(b, out.routes);
    REQUIRE(out.routes.nets[0].vias.size() == 1);
    REQUIRE(out.cuts[1].available_nm == out.cuts[1].required_nm);
    REQUIRE(out.length_nm[0] > 34000000);
    p.trunks[0].widths_nm[0] = 400000;
    REQUIRE_FALSE(TopologicalSketchRouter(b).preview(p).legal());
}
TEST_CASE("CV a stroke directly between two eight-pad rows reserves its own fan spans", "[trunk]") {
    auto b = board();
    ScribbleStroke s;
    for (int i = 0; i < 8; ++i)
        s.pins.push_back(pair(b, {3000., 20000 + (i - 3.5) * 1200}, {63000., 20000 + (i - 3.5) * 900}));
    s.guide = {{3000, 20000}, {3000, 20000}, {32000, 19997}, {63000, 20000}};
    auto result = ScribbleTrunkRouter(b).preview(s);
    INFO(result.error);
    REQUIRE(result.legal());
    check(b, result.routes);
    REQUIRE(result.routes.nets_complete == 8);
    REQUIRE(result.cuts.size() == 1);
    for (const auto& n : result.routes.nets) {
        REQUIRE(n.vias.empty());
        REQUIRE(n.wires.size() == 1);
        REQUIRE(n.wires[0].pts.size() == 6);
    }
}

TEST_CASE("Equal sink projections keep the source order at a trunk", "[trunk][canvas883]") {
    auto b = board();
    ScribbleStroke stroke;
    stroke.pins = {pair(b, {3000, 21000}, {63000, 20000}), pair(b, {3000, 19000}, {60000, 20000})};
    stroke.guide = {{12000, 20000}, {52000, 20000}};
    b.nets[0].width = 220.0004;
    b.nets[1].clearance = 239.0004;
    RouterOptions opt;
    opt.threads = 4;
    set_trunk_rules(stroke, b, opt);
    CHECK(stroke.rules.width_nm == 220001);
    CHECK(stroke.rules.spacing_nm == 249001);
    CHECK(stroke.rules.edge_nm == 510000);
    CHECK(stroke.rules.threads == 4);
    ScribbleTrunkRouter router(b);
    for (int i = 0; i < 2; ++i) {
        const auto draft = router.preview(stroke);
        CHECK(draft.inversions == 0);
        REQUIRE(draft.lane_order.front() == std::vector<int>{1, 0});
        std::reverse(stroke.pins.begin(), stroke.pins.end());
    }
    opt.edge_clearance_um = kMaxLengthUm;
    CHECK_THROWS(set_trunk_rules(stroke, b, opt));
}

TEST_CASE("A via fence reduces the exact capacity of a child by one lane", "[trunk][sketch890]") {
    auto b = board();
    SketchPlan p;
    p.trunks = {{-1, 0, {{10000, 20000}, {18000, 20000}}, {2000000}},
                {0, 0, {{22000, 20000}, {50000, 20000}}, {1800000}}};
    for (int i : {-1, 1}) {
        const double y = 20000. + i * 700;
        p.pins.push_back({pair(b, {3000, y}, {63000, y}), 1});
    }
    // The free intervals are 400 and 200 um. Move the via one nm
    // to remove the second lane. The corridor width stays the same.
    b.fixed_vias.push_back({-1, 0, {37641, 20100}});
    auto exact = TopologicalSketchRouter(b).preview(p);
    REQUIRE(exact.cuts.size() == 2);
    CHECK(exact.cuts[0].capacity == 5);
    CHECK(exact.cuts[1].capacity == 2);
    INFO(exact.error);
    REQUIRE(exact.legal());
    CHECK(exact.min_obstacle_gap_nm == 200000);
    check(b, exact.routes);
    b.fixed_vias[0].pos.y += 0.001;
    TopologicalSketchRouter router(b);
    auto failed = router.preview(p);
    CHECK(failed.error == "insufficient planar cut capacity");
    REQUIRE(failed.cuts.size() == 2);
    CHECK(failed.cuts[1].capacity == 1);
    CHECK(failed.cuts[1].deficit_nm == 0);
    CHECK(failed.routes.nets.empty());
    CHECK_FALSE(router.commit());
    b.fixed_vias[0].padstack = -1;
    CHECK_FALSE(TopologicalSketchRouter(b).preview(p).legal());
    b.fixed_vias.clear();
    b.keepouts.push_back({Keepout::Kind::Wire, 0, Shape::circle({37000, 20100.001}, 300)});
    CHECK(TopologicalSketchRouter(b).preview(p).cuts.at(1).capacity == 1);
}

TEST_CASE("Place two via rows on the layer waypoints of one branch", "[trunk][sketch890]") {
    auto b = board();
    SketchPlan p;
    p.trunks = {{-1, 0, {{12000, 20000}, {22000, 20000}}, {4000000}},
                {0, 0, {{28000, 19300}, {35000, 19300}}, {2200000}},
                {0, 0, {{28000, 20700}, {49000, 20700}}, {2200000}},
                {1, 1, {{35000, 19300}, {42000, 19300}}, {2200000}},
                {3, 0, {{42000, 19300}, {49000, 19300}}, {2200000}}};
    for (int i = 0; i < 4; ++i) {
        const double y = 20000. + (i - 1.5) * 1000;
        p.pins.push_back({pair(b, {3000, y}, {63000, y}), i < 2 ? 4u : 2u});
    }
    TopologicalSketchRouter router(b);
    const auto draft = router.preview(p);
    INFO(draft.error);
    REQUIRE(draft.legal());
    REQUIRE(router.commit());
    check(b, router.committed());
    for (int net : {0, 1}) {
        const auto& vias = draft.routes.nets[net].vias;
        REQUIRE(vias.size() == 2);
        CHECK(vias[0].pos.x == 35000);
        CHECK(vias[1].pos.x == 42000);
    }
    b.keepouts.push_back({Keepout::Kind::Via, 1, Shape::circle({35000, 19300}, 1000)});
    CHECK_FALSE(TopologicalSketchRouter(b).preview(p).legal());
    b.keepouts.clear();
    b.vias[0].diameter = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(TopologicalSketchRouter(b).preview(p).legal());
}

TEST_CASE("Untangle unequal ball and connector pitches before the fork", "[trunk][sketch890]") {
    for (int count : {16, 32}) {
        CAPTURE(count);
        const krtest::SketchFixture f(count, true);
        const auto model = make_native_board_for_routing(read_kicad_input(f.text, "sketch.kicad_pcb"));
        const auto& b = model.board;
        SketchPlan plan;
        plan.rules.spacing_nm = 210000;
        plan.rules.edge_nm = 510000;
        plan.rules.bridge_layer = 1;
        for (const auto& t : f.trunks) {
            auto path = t.guide;
            for (auto& q : path) q.y = -q.y;
            plan.trunks.push_back({t.parent, 0, path, {t.width_nm}});
        }
        BusPlan bus;
        auto& group = bus.clusters.emplace_back();
        for (const auto& start : f.starts) {
            const int n = b.net_index(start.net);
            const auto& pads = b.nets.at(n).pads;
            REQUIRE(pads.size() == 2);
            const auto sink = b.pads.at(pads.back()).pos;
            plan.pins.push_back({{n, b.pads.at(pads.front()).pos, sink}, sink.y > -30000 ? 1u : 2u});
            group.members.emplace_back().net_id = n;
        }
        const auto out = TopologicalSketchRouter(b).preview(plan);
        INFO(out.error);
        REQUIRE(out.legal());
        CHECK(out.inversions == 1);
        REQUIRE(out.cuts.size() == 3);
        for (const auto& c : out.cuts) {
            CHECK(c.capacity >= static_cast<std::int64_t>(c.lanes));
            CHECK(c.lanes == std::size_t(c.trunk ? count / 2 : count));
        }
        CHECK(out.cuts.front().capacity < plan.trunks.front().widths_nm.front() / 410000);
        CHECK(out.routes.connections_routed == count);
        CHECK(count_routed_bus_same_layer_crossings(b, out.routes, bus) == 0);
        CHECK(out.min_lane_gap_nm.value() >= plan.rules.spacing_nm);
        CHECK(out.min_obstacle_gap_nm.value() >= plan.rules.spacing_nm);
        for (const auto& member : group.members)
            CHECK(krtest::copper_connected(b, out.routes, member.net_id, true));
    }
}
}  // namespace
