// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <stdexcept>

#include "kr/dru_rules.hpp"
#include "kr/interactive_gloss.hpp"
#include "kr/length_match.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

namespace {

using namespace kr;

struct Fixture {
    Board board;
    RouteResult routes;

    Fixture() {
        board.name = "gloss";
        board.layers = {{"F.Cu", false}, {"B.Cu", false}};
        board.boundaries = {{{0, 0}, {20000, 0}, {20000, 20000}, {0, 20000}}};
        board.default_clearance = 200;
    }

    int net(const std::string& name, double width = 200) {
        Net spec;
        spec.name = name;
        spec.width = width;
        spec.clearance = board.default_clearance;
        board.nets.push_back(spec);
        routes.nets.emplace_back();
        return static_cast<int>(board.nets.size()) - 1;
    }

    void pad(int n, Vec2 p, double radius = 300, int layer = 0) {
        auto& pads = board.nets[n].pads;
        pads.push_back(static_cast<int>(board.pads.size()));
        board.pads.push_back({"J" + std::to_string(board.pads.size()), "1", n, p,
                              {{layer, Shape::circle(p, radius)}}});
    }

    void run(int n, double y, double width = 200, double radius = 300) {
        pad(n, {2000, y}, radius);
        pad(n, {12000, y}, radius);
        routes.nets[n].wires.push_back({0, width, {{2000, y}, {12000, y}}});
    }

    void walls(double lower, double upper) {
        for (double y : {lower, upper}) {
            const int shield = net(y == lower ? "LOW" : "HIGH");
            board.fixed_wires.push_back({shield, 0, 200, {{3500, y}, {10500, y}}, true});
        }
    }
};

GlossSelection select_net(int n) {
    GlossSelection selection;
    selection.nets.insert(n);
    return selection;
}

std::string session(const InteractiveGlossEngine& engine) {
    std::ostringstream out;
    write_ses(out, engine.board(), engine.routes(), "test", "gloss.dsn");
    return out.str();
}

void verified(const InteractiveGlossEngine& engine, int net) {
    CHECK(verify_routes(engine.board(), engine.routes(), {}).empty());
    CHECK(copper_connected(engine.board(), engine.routes(), net, true));
}

TEST_CASE("Gloss previews exact stair, acute and redundant segment changes within one track", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("DATA");
    f.pad(n, {2000, 5000});
    f.pad(n, {12000, 5000});
    f.routes.nets[n].wires = {
        {0, 200, {{2000, 5000}, {3000, 5000}, {5000, 5000}, {5000, 6000}, {7000, 6000},
                  {6500, 5000}, {12000, 5000}}},
        {0, 200, {{2000, 5000}, {2000, 8000}, {9000, 8000}}}};
    GlossSelection one;
    one.tracks.insert({n, 0});
    InteractiveGlossEngine e(f.board, f.routes);
    const auto before = session(e);
    const auto preview = e.preview_gloss(one);
    REQUIRE(preview.accepted);
    REQUIRE(preview.tracks.size() == 1);
    const auto& diff = preview.tracks.front();
    REQUIRE(diff.before.size() == 6);
    REQUIRE(diff.after.size() == 1);
    CHECK(diff.before[2].a.y == 5000);
    CHECK(diff.before[2].b.y == 6000);
    CHECK(diff.after.front().a.x == 2000);
    CHECK(diff.after.front().b.x == 12000);
    CHECK(diff.after.front().width_um == 200);
    CHECK(preview.bend_delta == -4);
    CHECK(preview.length_delta_um == Catch::Approx(-1500 - std::sqrt(1250000.0)));
    CHECK(preview.via_delta == 0);
    CHECK(session(e) == before);
    REQUIRE(e.apply_gloss(one).accepted);
    verified(e, n);
    CHECK(e.routes().nets[n].wires[1].pts.size() == 3);
    const auto after = session(e);
    CHECK(before != after);
    REQUIRE(e.undo());
    CHECK(session(e) == before);
    CHECK_FALSE(e.undo());
    REQUIRE(e.redo());
    CHECK(session(e) == after);
    CHECK_FALSE(e.redo());
    InteractiveGlossEngine repeated(f.board, f.routes);
    REQUIRE(repeated.apply_gloss(one).accepted);
    CHECK(session(repeated) == after);
}

TEST_CASE("Gloss straightens an off-centre pad entry and chamfers a square corner", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("CLOCK");
    f.pad(n, {2000, 3000});
    f.pad(n, {10000, 6000});
    f.routes.nets[n].wires.push_back({0, 200, {{2000, 3100}, {10000, 3100}, {10000, 6000}}});
    InteractiveGlossEngine e(f.board, f.routes);
    REQUIRE(e.apply_gloss(select_net(n)).accepted);
    const auto& points = e.routes().nets[n].wires.front().pts;
    REQUIRE(points.size() == 3);
    CHECK(points[0].y == 3000);
    CHECK(points[1].x == 7000);
    CHECK(points[1].y == 3000);
    verified(e, n);
}

TEST_CASE("Gloss centers between obstacles without moving terminals off their pads", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("DATA");
    f.run(n, 5100);
    f.walls(4300, 6300);
    InteractiveGlossEngine e(f.board, f.routes);
    REQUIRE(e.apply_gloss(select_net(n)).accepted);
    const auto& points = e.routes().nets[n].wires.front().pts;
    REQUIRE(points.size() == 2);
    CHECK(points[0].y == 5300);
    CHECK(points[1].y == 5300);
    verified(e, n);
}

TEST_CASE("Protected runs and unselected copper survive both operations", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("BUS", 320);
    f.run(n, 3000);
    f.routes.nets[n].wires.push_back({0, 200, {{2000, 8000}, {5000, 8300}, {8000, 8000}}});
    f.board.fixed_wires.push_back({n, 0, 200, {{2000, 11000}, {4000, 11600}, {7000, 11000}}, true});
    f.board.fixed_wires.push_back({n, 0, 200, {{2000, 14000}, {4000, 14600}, {7000, 14000}}, false});
    const int other = f.net("OTHER", 500);
    f.run(other, 18000);
    ProtectedIntent intent;
    intent.tuned_segments.push_back({n, 0, {5000, 8300}, {2000, 8000}});
    InteractiveGlossEngine e(f.board, f.routes, {}, intent);
    const auto before = session(e);
    const auto gloss = e.apply_gloss(select_net(n));
    REQUIRE(gloss.accepted);
    REQUIRE(gloss.tracks.size() == 1);
    CHECK(gloss.tracks[0].track.fixed);
    CHECK(gloss.tracks[0].track.index == 1);
    REQUIRE(e.routes().fixed_wire_removed.size() == 2);
    CHECK(e.routes().fixed_wire_removed[0] == 0);
    CHECK(e.routes().fixed_wire_removed[1] == 1);
    const auto retrace = e.apply_retrace(select_net(n));
    REQUIRE(retrace.accepted);
    CHECK(e.routes().nets[n].wires[1].pts[1].y == 8300);
    CHECK(e.routes().nets[n].wires[1].width == 200);
    CHECK(e.routes().nets[other].wires[0].width == 200);
    verified(e, n);
    REQUIRE(e.undo());
    REQUIRE(e.undo());
    CHECK(session(e) == before);
    REQUIRE(e.apply_retrace(select_net(n)).accepted);
    CHECK_FALSE(e.redo());
}

TEST_CASE("Retrace widens and narrows in one gesture and respects a rule floor", "[interactive_gloss]") {
    Fixture f;
    const int a = f.net("PWR", 450), b = f.net("SENSE", 100);
    f.board.nets[b].min_width = 220;
    f.run(a, 4000);
    f.run(b, 8000, 350);
    InteractiveGlossEngine e(f.board, f.routes);
    const auto before = session(e);
    GlossSelection both;
    both.nets = {b, a};
    const auto preview = e.preview_retrace(both);
    REQUIRE(preview.accepted);
    REQUIRE(preview.tracks.size() == 2);
    CHECK(preview.tracks[0].before[0].width_um == 200);
    CHECK(preview.tracks[0].after[0].width_um == 450);
    CHECK(preview.tracks[1].before[0].width_um == 350);
    CHECK(preview.tracks[1].after[0].width_um == 220);
    CHECK(preview.length_delta_um == 0);
    CHECK(preview.bend_delta == 0);
    CHECK(session(e) == before);
    REQUIRE(e.apply_retrace(both).accepted);
    verified(e, a);
    verified(e, b);
    CHECK_FALSE(e.apply_retrace(both).accepted);
    REQUIRE(e.undo());
    CHECK(session(e) == before);
    REQUIRE(e.redo());
    CHECK(e.routes().nets[b].wires.front().width == 220);
}

TEST_CASE("Retrace shifts a widened run only as far as needed, retaining leads", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("PWR", 600);
    f.run(n, 5000, 200, 120);
    f.walls(4550, 6300);
    InteractiveGlossEngine e(f.board, f.routes);
    const auto report = e.apply_retrace(select_net(n));
    REQUIRE(report.accepted);
    REQUIRE(report.tracks.front().after.size() == 3);
    CHECK(report.tracks.front().after[1].a.y == 5160);
    CHECK(report.bend_delta == 2);
    CHECK(report.length_delta_um > 0);
    verified(e, n);
}

TEST_CASE("A blocked widening reports both copper gaps and refuses the entire selection", "[interactive_gloss]") {
    Fixture f;
    const int a = f.net("OK", 300), b = f.net("BLOCKED", 700);
    f.run(a, 2000);
    f.run(b, 5000);
    f.walls(4500, 5500);
    InteractiveGlossEngine e(f.board, f.routes);
    const auto before = session(e);
    GlossSelection both;
    both.nets = {a, b};
    const auto report = e.apply_retrace(both);
    CHECK_FALSE(report.accepted);
    REQUIRE(report.blockers.size() == 2);
    std::set<int> walls;
    for (const auto& v : report.blockers) {
        CHECK(v.net_a == b);
        walls.insert(v.net_b);
        REQUIRE(v.clearance);
        CHECK(v.clearance->layer == 0);
        CHECK(v.clearance->actual_um == Catch::Approx(50));
        CHECK(v.what.find("clearance") != std::string::npos);
    }
    CHECK(walls == std::set<int>{2, 3});
    CHECK(session(e) == before);
    CHECK_FALSE(e.undo());
}

TEST_CASE("A coupled pair changes width and gap together inside a narrow corridor", "[interactive_gloss]") {
    Fixture f;
    const int p = f.net("D_P"), n = f.net("D_N");
    f.run(p, 5000, 200, 200);
    f.run(n, 5700, 200, 200);
    f.walls(4500, 6300);
    DiffPairIntent pair;
    pair.net_p = "D_P";
    pair.net_n = "D_N";
    pair.preferred_width_um = 250;
    pair.preferred_gap_um = 550;
    auto rule = resolve_diff_pair_rules({}, pair, {}, "F.Cu");
    REQUIRE(rule.ok);
    REQUIRE(rule.effective_gap_um == 550);
    GlossSelection both;
    both.nets = {n, p};
    ProtectedIntent intent;
    SECTION("One locked leg vetoes both") {
        intent.locked_nets.insert(n);
        InteractiveGlossEngine e(f.board, f.routes, {}, intent, nullptr, {rule});
        const auto before = session(e);
        CHECK_FALSE(e.apply_retrace(both).accepted);
        CHECK(session(e) == before);
    }
    SECTION("Gap measured between edges, including reversed travel") {
        std::reverse(f.routes.nets[n].wires[0].pts.begin(), f.routes.nets[n].wires[0].pts.end());
        InteractiveGlossEngine e(f.board, f.routes, {}, intent, nullptr, {rule});
        const auto before = session(e);
        CHECK_FALSE(e.apply_retrace(select_net(n)).accepted);
        CHECK_FALSE(e.apply_gloss(both).accepted);
        CHECK(session(e) == before);
        REQUIRE(e.apply_retrace(both).accepted);
        const auto& wp = e.routes().nets[p].wires[0];
        const auto& wn = e.routes().nets[n].wires[0];
        CHECK(wp.width == 250);
        CHECK(wn.width == 250);
        CHECK(wn.pts[0].y - wp.pts[0].y - (wn.width + wp.width) / 2 == 550);
        verified(e, n);
        verified(e, p);
        REQUIRE(e.undo());
        CHECK(session(e) == before);
    }
    SECTION("No legal common shift") {
        rule.effective_gap_um = 800;
        InteractiveGlossEngine e(f.board, f.routes, {}, intent, nullptr, {rule});
        const auto before = session(e);
        const auto report = e.apply_retrace(both);
        CHECK_FALSE(report.accepted);
        CHECK_FALSE(report.blockers.empty());
        CHECK(session(e) == before);
    }
    SECTION("Anchored leads cannot silently violate the new gap") {
        f.board.pads.clear();
        f.board.nets[p].pads.clear();
        f.board.nets[n].pads.clear();
        InteractiveGlossEngine e(f.board, f.routes, {}, intent, nullptr, {rule});
        const auto report = e.apply_retrace(both);
        CHECK_FALSE(report.accepted);
        REQUIRE_FALSE(report.blockers.empty());
        CHECK(report.blockers.front().what.find("pair gap") != std::string::npos);
        REQUIRE(report.blockers.front().clearance);
        CHECK(report.blockers.front().clearance->actual_um == 450);
    }
}

TEST_CASE("Retrace honors a new compiled class width on existing copper", "[interactive_gloss]") {
    const auto pcb = read_kicad_pcb(R"pcb((kicad_pcb (version 20260206)
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (net 0 "") (net 1 "BUS")
      (segment (start 2 5) (end 12 5) (width 0.2) (layer "F.Cu") (net 1))
    ))pcb");
    KiCadDesignRules rules;
    KiCadNetClass spec;
    spec.name = "Power";
    spec.track_width_um = 450;
    spec.clearance_um = 200;
    rules.net_classes.push_back(spec);
    rules.netclass_assignments = {{"BUS", {"Power"}}};
    const auto compiled = DruRuleEngine::compile(pcb, rules, {});
    REQUIRE(compiled.ok());
    const int n = compiled.net_index("BUS");
    REQUIRE(n >= 0);
    Fixture f;
    while (static_cast<int>(f.board.nets.size()) < n) f.net("spare");
    REQUIRE(f.net("BUS") == n);
    f.board.fixed_wires.push_back({n, 0, 200, {{2000, 5000}, {12000, 5000}}, false});
    RouterOptions options;
    options.dru_engine = &compiled;
    InteractiveGlossEngine e(f.board, f.routes, options);
    const auto report = e.apply_retrace(select_net(n));
    REQUIRE(report.accepted);
    REQUIRE(report.tracks.size() == 1);
    CHECK(report.tracks[0].after[0].width_um == 450);
    CHECK(e.routes().fixed_wire_removed[0] == 1);
    REQUIRE(e.undo());
    CHECK(e.routes().fixed_wire_removed.empty());
}

TEST_CASE("Gloss preserves an already straight free-angle run", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("DATA");
    f.routes.nets[n].wires.push_back({0, 200, {{2000, 3000}, {10000, 6000}}});
    InteractiveGlossEngine e(f.board, f.routes);
    CHECK_FALSE(e.apply_gloss(select_net(n)).accepted);
    CHECK_FALSE(e.undo());
}

TEST_CASE("Gloss follows selected imported pieces in either direction and keeps unrelated indices safe",
          "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("BUS");
    f.pad(n, {2000, 5000});
    f.pad(n, {12000, 5000});
    f.routes.nets[n].wires = {
        {0, 200, {{5000, 6000}, {5000, 5000}}},
        {0, 200, {{2000, 5000}, {2000, 7500}}},
        {0, 200, {{5000, 5000}, {2000, 5000}}}};
    f.board.fixed_wires = {
        {n, 0, 200, {{8000, 6000}, {5000, 6000}}},
        {n, 0, 200, {{8000, 5000}, {8000, 6000}}},
        {n, 0, 200, {{12000, 5000}, {8000, 5000}}}};
    GlossSelection selection;
    selection.tracks = {{n, 0}, {n, 2}, {n, 0, true}, {n, 1, true}, {n, 2, true}};
    InteractiveGlossEngine e(f.board, f.routes);
    const auto before = session(e);
    const auto report = e.apply_gloss(selection);
    REQUIRE(report.accepted);
    CHECK(report.bend_delta == -4);
    CHECK(report.length_delta_um == -2000);
    REQUIRE(report.tracks.size() == 5);
    CHECK(report.tracks.front().after.empty());
    REQUIRE(e.routes().nets[n].wires.size() == 2);
    CHECK(e.routes().nets[n].wires[0].pts.back().y == 7500);
    verified(e, n);
    REQUIRE(e.undo());
    CHECK(session(e) == before);
}

TEST_CASE("Retrace applies a same-span drill rule while retaining locked vias", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("SIGNAL");
    f.board.vias = {{"old", 600, 300, 0, 1}, {"new", 750, 350, 0, 1}};
    f.board.nets[n].via = 1;
    f.pad(n, {2000, 5000});
    f.pad(n, {12000, 5000}, 300, 1);
    f.routes.nets[n].wires = {{0, 200, {{2000, 5000}, {6000, 5000}}},
                              {1, 200, {{6000, 5000}, {12000, 5000}}}};
    f.routes.nets[n].vias.push_back({0, {6000, 5000}});
    FixedVia fixed;
    fixed.net = n;
    fixed.padstack = 0;
    fixed.pos = {9000, 5000};
    fixed.locked = true;
    f.board.fixed_vias.push_back(fixed);
    InteractiveGlossEngine e(f.board, f.routes);
    const auto before = session(e);
    const auto report = e.apply_retrace(select_net(n));
    REQUIRE(report.accepted);
    REQUIRE(report.vias.size() == 1);
    CHECK(report.via_delta == 0);
    CHECK(report.vias[0].before.padstack == 0);
    CHECK(report.vias[0].after.padstack == 1);
    CHECK(e.routes().fixed_via_removed.empty());
    verified(e, n);
    REQUIRE(e.undo());
    CHECK(session(e) == before);
}

TEST_CASE("Gloss rejects a shortcut that disconnects a branch or crosses a keepout", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("TREE");
    f.run(n, 5000);
    f.routes.nets[n].wires[0].pts = {{2000, 5000}, {6000, 7000}, {12000, 5000}};
    SECTION("Branch") {
        f.pad(n, {6000, 10000});
        f.routes.nets[n].wires.push_back({0, 200, {{6000, 7000}, {6000, 10000}}});
    }
    SECTION("Keepout") {
        Keepout ko;
        ko.shape = Shape::rect(5000, 4500, 7000, 5400);
        f.board.keepouts.push_back(ko);
    }
    InteractiveGlossEngine e(f.board, f.routes);
    GlossSelection one;
    one.tracks.insert({n, 0});
    const auto before = session(e);
    const auto report = e.apply_gloss(one);
    CHECK_FALSE(report.accepted);
    CHECK_FALSE(report.blockers.empty());
    CHECK(session(e) == before);
    verified(e, n);
}

TEST_CASE("No implicit whole-board selection, unsupported shapes and stale IDs are explicit", "[interactive_gloss]") {
    Fixture f;
    const int n = f.net("DATA", 300);
    f.run(n, 5000);
    f.routes.nets[n].arcs.push_back({0, 200, {2000, 9000}, {3000, 10000}, {4000, 9000}});
    InteractiveGlossEngine e(f.board, f.routes);
    CHECK_FALSE(e.preview_gloss({}).accepted);
    CHECK_FALSE(e.preview_retrace(select_net(-1)).accepted);
    CHECK_FALSE(e.preview_gloss(select_net(n)).notes.empty());
    GlossSelection stale;
    stale.tracks.insert({n, 1});
    CHECK_FALSE(e.apply_retrace(stale).accepted);
    stale.tracks = {{n, 0, true}};
    CHECK_FALSE(e.apply_gloss(stale).accepted);
    stale.tracks.clear();
    stale.vias.insert({n, 1});
    CHECK_FALSE(e.apply_retrace(stale).accepted);
    CHECK_FALSE(e.undo());
}

TEST_CASE("A reloaded editable tuning pattern protects even its unlocked leads", "[interactive_gloss][item600]") {
    const auto pcb = read_kicad_pcb(R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net 0 "") (net 1 "LANE1") (net 2 "LANE2")
      (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
      (footprint "Test" (layer "F.Cu") (at 0 0) (property "Reference" "J1")
        (pad "1" smd rect (at 5 8) (size 0.3 0.3) (layers "F.Cu") (net 1 "LANE1"))
        (pad "2" smd rect (at 5 15) (size 0.3 0.3) (layers "F.Cu") (net 2 "LANE2")))
      (footprint "Test" (layer "F.Cu") (at 0 0) (property "Reference" "J2")
        (pad "1" smd rect (at 17 8) (size 0.3 0.3) (layers "F.Cu") (net 1 "LANE1"))
        (pad "2" smd rect (at 19 15) (size 0.3 0.3) (layers "F.Cu") (net 2 "LANE2")))
      (segment (start 5 8) (end 17 8) (width 0.2) (layer "F.Cu") (net 1) (uuid "lane-1"))
      (segment (start 5 15) (end 19 15) (width 0.2) (layer "F.Cu") (net 2) (uuid "lane-2"))
    ))pcb");
    LengthMatchOptions options;
    options.lock_tuned_segments = false;
    options.groups.emplace_back();
    REQUIRE(parse_length_group_spec("bus:LANE*;tol=0.1mm", options.groups.back()));
    const auto tuned = match_board_lengths(pcb, nullptr, options);
    REQUIRE(tuned.all_matched);
    const auto native = read_kicad_pcb(tuned.tuned_pcb_text);
    const auto patterns = read_length_patterns(native);
    REQUIRE(patterns.size() == 1);
    Fixture f;
    const int n = f.net(patterns[0].net_name, 350);
    f.board.boundaries = {{{0, 0}, {40000, 0}, {40000, -30000}, {0, -30000}}};
    for (const auto& s : native.segments) {
        if (s.net_name != patterns[0].net_name) continue;
        CHECK_FALSE(s.locked);
        f.routes.nets[n].wires.push_back({0, s.width_um, {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
    }
    REQUIRE(f.routes.nets[n].wires.size() > 4);
    InteractiveGlossEngine e(f.board, f.routes, {}, {}, &native);
    const auto before = session(e);
    CHECK_FALSE(e.apply_gloss(select_net(n)).accepted);
    CHECK_FALSE(e.apply_retrace(select_net(n)).accepted);
    CHECK(session(e) == before);
}

}  // namespace
