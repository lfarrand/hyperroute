// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit tests for bounded-window free-angle vs grid path classification (plan item 240).
#include <catch2/catch_test_macros.hpp>

#include "kr/free_angle_window.hpp"
#include "route_checks.hpp"

#include <cmath>

namespace {

using namespace kr;

// Build a clean synthetic 1-layer or 2-layer board inside [0, 20000] x [0, 20000] um.
Board make_synthetic_board(int nl = 1, double width = 200.0, double clearance = 150.0) {
    Board b;
    b.name = "item240_syn";
    b.default_width = width;
    b.default_clearance = clearance;
    b.layers.push_back({"F.Cu", false});
    if (nl >= 2) b.layers.push_back({"B.Cu", false});
    b.boundaries.push_back({{0, 0}, {20000, 0}, {20000, 20000}, {0, 20000}});
    if (nl >= 2) {
        ViaPadstack vp;
        vp.name = "via_600_300";
        vp.diameter = 600.0;
        vp.drill = 300.0;
        vp.top = 0;
        vp.bot = nl - 1;
        b.vias.push_back(vp);
    }
    Net target;
    target.name = "SIG";
    target.width = width;
    target.clearance = clearance;
    target.via = nl >= 2 ? 0 : -1;
    b.nets.push_back(target);

    Net blocker;
    blocker.name = "OBS";
    blocker.width = width;
    blocker.clearance = clearance;
    blocker.via = nl >= 2 ? 0 : -1;
    b.nets.push_back(blocker);
    return b;
}

int add_round_pad(Board& b, int net, const std::string& ref, const std::string& pin,
                  int layer, Vec2 pos, double radius) {
    const int idx = static_cast<int>(b.pads.size());
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    p.copper.push_back({layer, Shape::circle(pos, radius)});
    b.pads.push_back(std::move(p));
    b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    return idx;
}

}  // namespace

TEST_CASE("Item 240: open board classifies as grid_path and verifies clean", "[item240][free_angle_window]") {
    Board b = make_synthetic_board(1, 200.0, 150.0);
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {4000, 5000}, 250.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {9000, 5000}, 250.0);

    WindowConnectionSpec spec;
    spec.id = "open_grid";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.anchor_a = {4000, 5000};
    spec.anchor_b = {9000, 5000};
    spec.has_anchors = true;

    RouterOptions ropt;
    WindowSearchOptions sopt;
    sopt.grid_um = 100.0;

    const auto r1 = analyze_free_angle_window(b, ropt, sopt, spec);
    const auto r2 = analyze_free_angle_window(b, ropt, sopt, spec);
    CHECK(r1.path_class == WindowPathClass::GridPath);
    CHECK(r1.verified);
    CHECK(r1.has_grid_path);
    CHECK(r1.has_offgrid45_path);
    CHECK(r1.has_free_angle_path);
    CHECK_FALSE(r1.has_non_45_segment);
    CHECK(r1.ops.grid_expansions > 0);
    CHECK(r1.ops.total_operations() > 0);
    CHECK(window_search_result_to_json(r1) == window_search_result_to_json(r2));
}

TEST_CASE("Item 240: completely blocked board classifies as no_path", "[item240][free_angle_window]") {
    Board b = make_synthetic_board(1, 200.0, 150.0);
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {4000, 10000}, 200.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {12000, 10000}, 200.0);
    // Solid keepout wall spanning the entire board height between x=7500 and x=8500.
    Keepout wall;
    wall.kind = Keepout::Kind::All;
    wall.layer = 0;
    wall.shape = Shape::rect(7500, 0, 8500, 20000);
    b.keepouts.push_back(wall);

    WindowConnectionSpec spec;
    spec.id = "blocked_wall";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.anchor_a = {4000, 10000};
    spec.anchor_b = {12000, 10000};
    spec.has_anchors = true;

    RouterOptions ropt;
    WindowSearchOptions sopt;
    sopt.grid_um = 250.0;

    const auto r = analyze_free_angle_window(b, ropt, sopt, spec);
    CHECK(r.path_class == WindowPathClass::NoPath);
    CHECK_FALSE(r.verified);
    CHECK_FALSE(r.has_grid_path);
    CHECK_FALSE(r.has_offgrid45_path);
    CHECK_FALSE(r.has_free_angle_path);
    CHECK(r.ops.grid_expansions > 0);
}

TEST_CASE("Item 240: narrow off-grid horizontal channel classifies as off_grid_45_only", "[item240][free_angle_window]") {
    Board b = make_synthetic_board(1, 200.0, 150.0);
    // Grid step = 200 um, phase = 0 (grid y lines at 9800, 10000, 10200).
    // Required center clearance from keepout = 100 (half width) + 150 (clearance) + 10 (margin) = 260 um.
    // Place two solid walls covering y=[0, 9630] and y=[10170, 20000] across x=[6000, 10000]:
    //  - Wall bottom edge at y=9630 => track center must have y >= 9630 + 260 = 9890.
    //  - Wall top edge at y=10170   => track center must have y <= 10170 - 260 = 9910.
    // Valid horizontal corridor is y in [9890, 9910] (20 um wide, centered at y=9900!).
    // On-grid y lines are 9800 and 10000 (both 90 um outside the valid corridor => blocked!).
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {4000, 9900}, 200.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {12000, 9900}, 200.0);

    Keepout lo, hi;
    lo.kind = hi.kind = Keepout::Kind::All;
    lo.layer = hi.layer = 0;
    lo.shape = Shape::rect(6000, 0, 10000, 9630);
    hi.shape = Shape::rect(6000, 10170, 10000, 20000);
    b.keepouts.push_back(lo);
    b.keepouts.push_back(hi);

    WindowConnectionSpec spec;
    spec.id = "offgrid_45_slot";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.anchor_a = {4000, 9900};
    spec.anchor_b = {12000, 9900};
    spec.has_anchors = true;

    RouterOptions ropt;
    WindowSearchOptions sopt;
    sopt.grid_um = 200.0;
    sopt.grid_phase = {0.0, 0.0};
    sopt.fine_step_um = 20.0;

    const auto r = analyze_free_angle_window(b, ropt, sopt, spec);
    CHECK(r.path_class == WindowPathClass::OffGrid45Only);
    CHECK(r.verified);
    CHECK_FALSE(r.has_grid_path);
    CHECK(r.has_offgrid45_path);
    CHECK_FALSE(r.has_non_45_segment);
}

TEST_CASE("Item 240: narrow slanted corridor classifies as free_angle_only", "[item240][free_angle_window]") {
    Board b = make_synthetic_board(1, 200.0, 150.0);
    // Create a slanted corridor at slope 1:2 (angle ~26.57 deg) from (6000, 9000) to (10000, 11000).
    // Unit direction u = (2, 1) / sqrt(5), unit normal n = (-1, 2) / sqrt(5).
    // Required center clearance from keepout = 260 um (half width 100 + clearance 150 + margin 10).
    // Place two solid polygonal keepout barriers on either side of the slanted channel with half-gap
    // = 285 um (leaving a 50 um wide centerline strip along the 26.57 deg axis):
    // Any 0/45/90-deg staircase across a 4000 um long, 50 um wide 26.57-deg channel deviates
    // perpendicularly by far more than 25 um (even a 45-deg step of length 200 um deviates by ~65 um),
    // so NO grid path and NO off-grid 45-deg path fits, while a straight 26.57-deg track passes cleanly!
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {4800, 8400}, 200.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {11200, 11600}, 200.0);

    const double inv_s5 = 1.0 / std::sqrt(5.0);
    const Vec2 n{-inv_s5, 2.0 * inv_s5};
    const double half_gap = 285.0;  // 260 um required + 25 um slack on each side

    const Vec2 c0{6000, 9000};
    const Vec2 c1{10000, 11000};
    const Vec2 upper0 = c0 + n * half_gap;
    const Vec2 upper1 = c1 + n * half_gap;
    const Vec2 lower0 = c0 - n * half_gap;
    const Vec2 lower1 = c1 - n * half_gap;

    Keepout upper_wall;
    upper_wall.kind = Keepout::Kind::All;
    upper_wall.layer = 0;
    upper_wall.shape = Shape::polygon({upper0, upper1, {upper1.x, 19500}, {upper0.x, 19500}});
    b.keepouts.push_back(upper_wall);

    Keepout lower_wall;
    lower_wall.kind = Keepout::Kind::All;
    lower_wall.layer = 0;
    lower_wall.shape = Shape::polygon({{lower0.x, 500}, {lower1.x, 500}, lower1, lower0});
    b.keepouts.push_back(lower_wall);

    WindowConnectionSpec spec;
    spec.id = "slanted_free_angle";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.anchor_a = {4800, 8400};
    spec.anchor_b = {11200, 11600};
    spec.has_anchors = true;

    RouterOptions ropt;
    WindowSearchOptions sopt;
    sopt.grid_um = 200.0;
    sopt.fine_step_um = 40.0;

    const auto r = analyze_free_angle_window(b, ropt, sopt, spec);
    CHECK(r.path_class == WindowPathClass::FreeAngleOnly);
    CHECK(r.verified);
    CHECK_FALSE(r.has_grid_path);
    CHECK_FALSE(r.has_offgrid45_path);
    CHECK(r.has_free_angle_path);
    CHECK(r.has_non_45_segment);
    CHECK(r.ops.free_angle_expansions > 0);
    CHECK(r.ops.verify_calls > 0);
}

TEST_CASE("Item 240: routed foreign copper blocks bare-board grid path cleanly", "[item240][free_angle_window]") {
    Board b = make_synthetic_board(1, 200.0, 150.0);
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {4000, 10000}, 200.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {12000, 10000}, 200.0);

    // Foreign routed track running top-to-bottom across the board at x=8000 on F.Cu.
    SesData ses;
    ses.wires.push_back({"OBS", "F.Cu", 300.0, {{8000, 500}, {8000, 19500}}});

    WindowConnectionSpec spec;
    spec.id = "routed_blocker";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.anchor_a = {4000, 10000};
    spec.anchor_b = {12000, 10000};
    spec.has_anchors = true;

    RouterOptions ropt;
    WindowSearchOptions bare_opt;
    bare_opt.grid_um = 200.0;
    bare_opt.include_routed_copper = false;

    WindowSearchOptions routed_opt = bare_opt;
    routed_opt.include_routed_copper = true;

    const auto r_bare = analyze_free_angle_window(b, ropt, bare_opt, spec, &ses);
    const auto r_routed = analyze_free_angle_window(b, ropt, routed_opt, spec, &ses);

    CHECK(r_bare.path_class == WindowPathClass::GridPath);
    CHECK(r_bare.verified);
    CHECK(r_routed.path_class == WindowPathClass::NoPath);
    CHECK_FALSE(r_routed.verified);
    CHECK(r_routed.ops.exact_predicates > 0);
}

TEST_CASE("Item 240: two-layer board uses legal via hop across layer-0 wall", "[item240][free_angle_window]") {
    Board b = make_synthetic_board(2, 200.0, 150.0);
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {4000, 10000}, 250.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {12000, 10000}, 250.0);

    Keepout wall;
    wall.kind = Keepout::Kind::All;
    wall.layer = 0;  // Blocks F.Cu only; B.Cu is open.
    wall.shape = Shape::rect(7500, 0, 8500, 20000);
    b.keepouts.push_back(wall);

    WindowConnectionSpec spec;
    spec.id = "via_hop";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.anchor_a = {4000, 10000};
    spec.anchor_b = {12000, 10000};
    spec.has_anchors = true;

    RouterOptions ropt;
    WindowSearchOptions sopt;
    sopt.grid_um = 200.0;

    const auto r = analyze_free_angle_window(b, ropt, sopt, spec);
    CHECK(r.path_class == WindowPathClass::GridPath);
    CHECK(r.verified);
    CHECK(r.vias == 2);

    SECTION("Item 319 checks the via sites at each origin") {
        sopt.grid_only = true;
        sopt.grid_um = 100;
        for (double dx : {0.0, 50.0}) {
            for (double dy : {0.0, 50.0}) {
                sopt.grid_phase = {dx, dy};
                const auto shifted = analyze_free_angle_window(b, ropt, sopt, spec);
                REQUIRE(shifted.verified);
                REQUIRE(shifted.route.vias.size() == 2);
                CHECK(shifted.ops.via_checks > 0);
                for (const auto& via : shifted.route.vias) {
                    CHECK(std::fmod(via.pos.x - dx, 100.0) == 0);
                    CHECK(std::fmod(via.pos.y - dy, 100.0) == 0);
                }
                RouteResult result;
                result.nets.resize(b.nets.size());
                result.nets[0] = shifted.route;
                CHECK(krtest::copper_connected(b, result, 0));
                CHECK(verify_routes(b, result, ropt).empty());
            }
        }
    }
    SECTION("Item 319 does not infer disconnection after via history pruning") {
        wall.layer = 1;
        b.keepouts.push_back(wall);
        sopt.grid_only = true;
        const auto blocked = analyze_free_angle_window(b, ropt, sopt, spec);
        CHECK_FALSE(blocked.verified);
        CHECK(blocked.note == "via_pruned");
    }
}

TEST_CASE("Item 240: two-layer routed session with foreign wires and vias exercises full oracle and via hops",
          "[item240][free_angle_window]") {
    Board b = make_synthetic_board(2, 200.0, 150.0);
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {4000, 10000}, 250.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {12000, 10000}, 250.0);
    // Add foreign pads (circle + capsule) so both Circle and Capsule obstacle primitives are exercised.
    Pad fp;
    fp.ref = "U9";
    fp.pin = "1";
    fp.net = 1;
    fp.pos = {8000, 12500};
    fp.copper.push_back({0, Shape::capsule({7500, 12500}, {8500, 12500}, 150.0)});
    b.pads.push_back(fp);
    b.nets[1].pads.push_back(static_cast<int>(b.pads.size()) - 1);

    // Foreign routed session with a custom padstack, foreign wire wall on F.Cu, and foreign vias.
    SesData ses;
    ses.padstacks.push_back({"via_600_300", 600.0, 300.0, {"F.Cu", "B.Cu"}, ""});
    ses.wires.push_back({"OBS", "F.Cu", 300.0, {{8000, 500}, {8000, 19500}}});
    ses.vias.push_back({"OBS", "via_600_300", {6000, 10000}});
    ses.vias.push_back({"OBS", "via_600_300", {10000, 10000}});

    WindowConnectionSpec spec;
    spec.id = "routed_2layer_via";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.group_a_copper = {{0, {4200, 10000}}};
    spec.group_b_copper = {{-1, {11800, 10000}}};
    spec.anchor_a = {4000, 10000};
    spec.anchor_b = {12000, 10000};
    spec.has_anchors = true;

    RouterOptions ropt;
    ropt.hole_clearance_um = 200.0;
    ropt.hole_to_hole_um = 250.0;

    WindowSearchOptions sopt;
    sopt.grid_um = 200.0;
    sopt.include_routed_copper = true;

    const auto r = analyze_free_angle_window(b, ropt, sopt, spec, &ses);
    CHECK(r.path_class == WindowPathClass::GridPath);
    CHECK(r.verified);
    CHECK(r.vias == 1);  // Jumped to B.Cu and landed on side-B's all-layer copper terminal.
    CHECK(r.ops.exact_predicates > 0);
    CHECK(r.ops.via_checks > 0);
}

TEST_CASE("Item 240: two-layer off-grid narrow slot with via hop and free-angle octilinearization",
          "[item240][free_angle_window]") {
    // 2-layer board where F.Cu has a solid wall at x=8000 and B.Cu has a 20 um off-grid
    // horizontal slot at y=9900 (grid=200 um, phase=0 -> grid lines 9800 and 10000 blocked).
    Board b = make_synthetic_board(2, 200.0, 150.0);
    const int pa = add_round_pad(b, 0, "J1", "1", 0, {5500, 9900}, 200.0);
    const int pb = add_round_pad(b, 0, "J2", "1", 0, {10500, 9900}, 200.0);

    // Block F.Cu completely across x=[7500, 8500].
    Keepout fwall;
    fwall.kind = Keepout::Kind::All;
    fwall.layer = 0;
    fwall.shape = Shape::rect(7500, 0, 8500, 20000);
    b.keepouts.push_back(fwall);

    // Block B.Cu except the narrow off-grid corridor y in [9890, 9910] centered at y=9900.
    Keepout blo, bhi;
    blo.kind = bhi.kind = Keepout::Kind::All;
    blo.layer = bhi.layer = 1;
    blo.shape = Shape::rect(7000, 0, 9000, 9630);
    bhi.shape = Shape::rect(7000, 10170, 9000, 20000);
    b.keepouts.push_back(blo);
    b.keepouts.push_back(bhi);

    // Add a foreign routed wire and via far from the slot to cover routed verify_route & waypoints.
    SesData ses;
    ses.padstacks.push_back({"via_600_300", 600.0, 300.0, {"F.Cu", "B.Cu"}, ""});
    ses.wires.push_back({"OBS", "B.Cu", 200.0, {{6500, 11200}, {9500, 11200}}});
    ses.vias.push_back({"OBS", "via_600_300", {6500, 11200}});

    WindowConnectionSpec spec;
    spec.id = "ml_offgrid_via";
    spec.net = 0;
    spec.group_a_pads = {pa};
    spec.group_b_pads = {pb};
    spec.anchor_a = {5500, 9900};
    spec.anchor_b = {10500, 9900};
    spec.has_anchors = true;

    RouterOptions ropt;
    ropt.hole_clearance_um = 200.0;
    ropt.hole_to_hole_um = 250.0;

    WindowSearchOptions sopt;
    sopt.grid_um = 200.0;
    sopt.fine_step_um = 0.0;  // Force Mode 2b Voronoi + via cloning path!
    sopt.include_routed_copper = true;

    const auto r = analyze_free_angle_window(b, ropt, sopt, spec, &ses);
    CHECK(r.path_class == WindowPathClass::OffGrid45Only);
    CHECK(r.verified);
    CHECK(r.vias >= 2);
    CHECK_FALSE(r.has_non_45_segment);

    // Also test fine-step Mode 2a on a compact <= 8 mm window.
    WindowSearchOptions sopt_fine = sopt;
    sopt_fine.fine_step_um = 20.0;
    sopt_fine.window_margin_min_um = 1000.0;
    sopt_fine.window_margin_max_um = 1500.0;
    const auto rf = analyze_free_angle_window(b, ropt, sopt_fine, spec, &ses);
    CHECK(rf.path_class == WindowPathClass::OffGrid45Only);
    CHECK(rf.verified);
}

TEST_CASE("Item 240: invalid inputs, json escaping, and labels stay deterministic", "[item240][free_angle_window]") {
    CHECK(std::string(window_path_label(WindowPathClass::GridPath)) == "grid_path");
    CHECK(std::string(window_path_label(WindowPathClass::OffGrid45Only)) == "off_grid_45_only");
    CHECK(std::string(window_path_label(WindowPathClass::FreeAngleOnly)) == "free_angle_only");
    CHECK(std::string(window_path_label(WindowPathClass::NoPath)) == "no_path");

    Board b = make_synthetic_board(1, 200.0, 150.0);
    RouterOptions ropt;
    WindowSearchOptions sopt;

    WindowConnectionSpec bad_net;
    bad_net.id = "bad\"net\\\n\t";
    bad_net.net = 99;
    const auto r_bad = analyze_free_angle_window(b, ropt, sopt, bad_net);
    CHECK(r_bad.path_class == WindowPathClass::NoPath);
    CHECK(r_bad.note == "invalid_net");
    CHECK(window_search_result_to_json(r_bad).find("\\\"net\\\\\\n\\t") != std::string::npos);

    WindowConnectionSpec empty_win;
    empty_win.id = "empty";
    empty_win.net = 0;
    const auto r_empty = analyze_free_angle_window(b, ropt, sopt, empty_win);
    CHECK(r_empty.path_class == WindowPathClass::NoPath);
    CHECK(r_empty.note == "empty_window");

    WindowConnectionSpec no_terms;
    no_terms.id = "no_terms";
    no_terms.net = 0;
    no_terms.anchor_a = {1000, 1000};
    no_terms.anchor_b = {2000, 2000};
    no_terms.has_anchors = true;
    const auto r_nt = analyze_free_angle_window(b, ropt, sopt, no_terms);
    CHECK(r_nt.path_class == WindowPathClass::NoPath);
    CHECK(r_nt.note == "no_usable_terminals");
}
