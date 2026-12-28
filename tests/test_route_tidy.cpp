// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/diff_pair_tuner.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/route_tidy.hpp"
#include "kr/cli.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

namespace {

kr::Board make_tidy_board(double width_um = 200.0, double clearance_um = 200.0) {
    kr::Board b;
    b.name = "tidy_test";
    b.resolution_unit = "um";
    b.resolution_value = 10.0;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {20000.0, 0.0}, {20000.0, 20000.0}, {0.0, 20000.0}}};
    b.default_width = width_um;
    b.default_clearance = clearance_um;
    kr::ViaPadstack vp;
    vp.name = "Via[0-1]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    b.vias.push_back(vp);
    return b;
}

int add_net(kr::Board& b, const std::string& name) {
    kr::Net n;
    n.name = name;
    n.width = b.default_width;
    n.clearance = b.default_clearance;
    n.via = 0;
    const int idx = static_cast<int>(b.nets.size());
    b.nets.push_back(n);
    return idx;
}

int add_round_pad(kr::Board& b, int net_idx, const std::string& ref, const std::string& pin, kr::Vec2 pos,
                  int layer = -1, double radius = 350.0) {
    kr::Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net_idx;
    p.pos = pos;
    p.copper.push_back({layer, kr::Shape::circle(pos, radius)});
    const int pi = static_cast<int>(b.pads.size());
    b.pads.push_back(p);
    if (net_idx >= 0) b.nets[static_cast<std::size_t>(net_idx)].pads.push_back(pi);
    return pi;
}

int add_rect_pad(kr::Board& b, int net_idx, const std::string& ref, const std::string& pin, kr::Vec2 pos,
                 double sx, double sy, int layer = 0) {
    kr::Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net_idx;
    p.pos = pos;
    p.copper.push_back({layer, kr::Shape::rect(pos.x - sx * 0.5, pos.y - sy * 0.5, pos.x + sx * 0.5, pos.y + sy * 0.5)});
    const int pi = static_cast<int>(b.pads.size());
    b.pads.push_back(p);
    if (net_idx >= 0) b.nets[static_cast<std::size_t>(net_idx)].pads.push_back(pi);
    return pi;
}

int add_capsule_pad(kr::Board& b, int net_idx, const std::string& ref, const std::string& pin, kr::Vec2 pos,
                    kr::Vec2 half_span, double radius, int layer = 0) {
    kr::Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net_idx;
    p.pos = pos;
    p.copper.push_back({layer, kr::Shape::capsule(pos - half_span, pos + half_span, radius)});
    const int pi = static_cast<int>(b.pads.size());
    b.pads.push_back(p);
    if (net_idx >= 0) b.nets[static_cast<std::size_t>(net_idx)].pads.push_back(pi);
    return pi;
}

kr::RouteResult init_result(const kr::Board& b) {
    kr::RouteResult r;
    r.nets.resize(b.nets.size());
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        const int c = b.nets[i].pads.size() >= 2 ? static_cast<int>(b.nets[i].pads.size()) - 1 : 0;
        r.nets[i].connections = c;
        r.nets[i].connections_routed = c;
    }
    return r;
}

kr::RouterOptions default_opt() {
    kr::RouterOptions opt;
    opt.clearance_margin_um = 5.0;
    opt.edge_clearance_um = 250.0;
    return opt;
}

}  // namespace

// ============================================================================
// Pass 1: Jog removal
// ============================================================================
TEST_CASE("route_tidy jog_removal collapses S-jog and improves Item 138 metrics", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "SIG0");
    add_round_pad(b, n0, "U1", "1", {2000.0, 5000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {10000.0, 5200.0}, 0);

    kr::RouteResult r = init_result(b);
    // Split across two degree-2 wires to exercise degree-2 merge + S-jog collapse (step = 200 <= 2*200).
    r.nets[0].wires.push_back({0, 200.0, {{2000.0, 5000.0}, {6000.0, 5000.0}}});
    r.nets[0].wires.push_back({0, 200.0, {{6000.0, 5000.0}, {6000.0, 5200.0}, {10000.0, 5200.0}}});

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));

    kr::RouteTidyOptions topt;
    topt.run_jog_removal = true;
    topt.run_straight_pad_entry = false;
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);

    REQUIRE(rep.before.jogs == 1);
    REQUIRE(rep.after.jogs == 0);
    REQUIRE(rep.after.bends < rep.before.bends);
    REQUIRE(rep.after.length_um < rep.before.length_um);
    REQUIRE(rep.passes[0].gate.accepted);
    REQUIRE(rep.total_edits_committed >= 1);
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
}

TEST_CASE("route_tidy jog_removal collapses forward/backward line-slide and pad-end jogs", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "SLIDE");
    add_round_pad(b, n0, "U1", "1", {2000.0, 3000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {9000.0, 7200.0}, 0);
    const int n1 = add_net(b, "PADJOG");
    add_round_pad(b, n1, "U3", "1", {2000.0, 12000.0}, 0);
    add_round_pad(b, n1, "U4", "1", {9000.0, 12150.0}, 0, 450.0);

    kr::RouteResult r = init_result(b);
    // U-shaped / line-slide jog in middle of a multi-segment route.
    r.nets[0].wires.push_back(
        {0, 200.0, {{2000.0, 3000.0}, {2000.0, 5000.0}, {5000.0, 5000.0}, {5000.0, 5200.0}, {9000.0, 5200.0}, {9000.0, 7200.0}}});
    // Pad-end short jog (150 um offset well inside 450 um pad radius).
    r.nets[1].wires.push_back(
        {0, 200.0, {{2000.0, 12000.0}, {7000.0, 12000.0}, {7000.0, 12150.0}, {9000.0, 12150.0}}});

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());

    kr::RouteTidyOptions topt;
    topt.run_jog_removal = true;
    topt.run_straight_pad_entry = false;
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);

    REQUIRE(rep.before.jogs == 2);
    REQUIRE(rep.after.jogs == 0);
    REQUIRE(rep.passes[0].gate.accepted);
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
    REQUIRE(krtest::copper_connected(b, r, 1));
}

TEST_CASE("route_tidy jog_removal protects tuned, coupled diff-pair, locked, kept, and teardrop copper",
          "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n_tuned = add_net(b, "CLK_TUNED");
    add_round_pad(b, n_tuned, "U1", "1", {2000.0, 2000.0}, 0);
    add_round_pad(b, n_tuned, "U2", "1", {10000.0, 2200.0}, 0);

    const int n_dp_p = add_net(b, "USB_P");
    add_round_pad(b, n_dp_p, "U1", "2", {2000.0, 5000.0}, 0, 150.0);
    add_round_pad(b, n_dp_p, "U2", "2", {10000.0, 5200.0}, 0, 150.0);

    const int n_dp_n = add_net(b, "USB_N");
    add_round_pad(b, n_dp_n, "U1", "3", {2000.0, 5650.0}, 0, 150.0);
    add_round_pad(b, n_dp_n, "U2", "3", {10000.0, 5850.0}, 0, 150.0);

    const int n_locked = add_net(b, "LOCKED_NET");
    add_round_pad(b, n_locked, "U1", "4", {2000.0, 9000.0}, 0);
    add_round_pad(b, n_locked, "U2", "4", {10000.0, 9200.0}, 0);

    const int n_td = add_net(b, "TD_NET");
    add_round_pad(b, n_td, "U1", "5", {2000.0, 13000.0}, 0);
    add_round_pad(b, n_td, "U2", "5", {10000.0, 13200.0}, 0);

    kr::RouteResult r = init_result(b);
    auto make_jog = [](double y) -> kr::RoutedWire {
        return {0, 200.0, {{2000.0, y}, {6000.0, y}, {6000.0, y + 200.0}, {10000.0, y + 200.0}}};
    };
    r.nets[static_cast<std::size_t>(n_tuned)].wires.push_back(make_jog(2000.0));
    r.nets[static_cast<std::size_t>(n_dp_p)].wires.push_back(make_jog(5000.0));
    r.nets[static_cast<std::size_t>(n_dp_n)].wires.push_back(make_jog(5650.0));
    r.nets[static_cast<std::size_t>(n_locked)].wires.push_back(make_jog(9000.0));
    r.nets[static_cast<std::size_t>(n_td)].wires.push_back(make_jog(13000.0));

    const auto orig_nets = r.nets;
    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());

    kr::RouteTidyOptions topt;
    topt.run_jog_removal = true;
    topt.run_straight_pad_entry = false;
    topt.intent.tuned_net_names.insert("CLK_TUNED");
    topt.intent.locked_nets.insert(n_locked);
    topt.intent.teardrop_junctions.push_back({n_td, 0, {6000.0, 13000.0}, 50.0, true, false});

    std::ostringstream before, after;
    kr::write_ses(before, b, r, "guard", "guard.dsn");
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);
    kr::write_ses(after, b, r, "guard", "guard.dsn");
    REQUIRE(before.str() == after.str());

    REQUIRE(rep.total_edits_committed == 0);
    REQUIRE(rep.total_guard.refused_tuned >= 1);
    REQUIRE(rep.total_guard.refused_diff_pair >= 1);
    REQUIRE(rep.total_guard.refused_locked_or_kept >= 1);
    REQUIRE(rep.total_guard.refused_teardrop >= 1);
    for (std::size_t i = 0; i < orig_nets.size(); ++i) {
        REQUIRE(r.nets[i].wires.size() == orig_nets[i].wires.size());
        REQUIRE(r.nets[i].wires[0].pts.size() == orig_nets[i].wires[0].pts.size());
        for (std::size_t k = 0; k < orig_nets[i].wires[0].pts.size(); ++k) {
            REQUIRE(r.nets[i].wires[0].pts[k].x == Catch::Approx(orig_nets[i].wires[0].pts[k].x));
            REQUIRE(r.nets[i].wires[0].pts[k].y == Catch::Approx(orig_nets[i].wires[0].pts[k].y));
        }
    }
}

TEST_CASE("route_tidy jog_removal rolls back clearance-violating shortcut cleanly", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "SIG0");
    add_round_pad(b, n0, "U1", "1", {2000.0, 5000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {10000.0, 5350.0}, 0);

    // Block BOTH 45-degree diagonals (at x=2200..5700 above y=5000 and at x=6300..9800 below y=5350)
    // so the jog around the two keepouts is the ONLY legal route.
    kr::Keepout ko1;
    ko1.kind = kr::Keepout::Kind::All;
    ko1.layer = 0;
    ko1.shape = kr::Shape::rect(2600.0, 5320.0, 5650.0, 7000.0);
    b.keepouts.push_back(ko1);
    kr::Keepout ko2;
    ko2.kind = kr::Keepout::Kind::All;
    ko2.layer = 0;
    ko2.shape = kr::Shape::rect(6350.0, 3000.0, 9400.0, 5030.0);
    b.keepouts.push_back(ko2);

    kr::RouteResult r = init_result(b);
    r.nets[0].wires.push_back({0, 200.0, {{2000.0, 5000.0}, {6000.0, 5000.0}, {6000.0, 5350.0}, {10000.0, 5350.0}}});
    const auto orig_pts = r.nets[0].wires[0].pts;

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());

    kr::RouteTidyOptions topt;
    topt.run_jog_removal = true;
    topt.run_straight_pad_entry = false;
    std::ostringstream before, after;
    kr::write_ses(before, b, r, "guard", "guard.dsn");
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);
    kr::write_ses(after, b, r, "guard", "guard.dsn");
    REQUIRE(before.str() == after.str());

    REQUIRE(rep.total_edits_committed == 0);
    REQUIRE(rep.passes[0].edits_rolled_back_clearance >= 1);
    REQUIRE(r.nets[0].wires[0].pts.size() == orig_pts.size());
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
}

// ============================================================================
// Pass 2: Needless via-pair removal
// ============================================================================
TEST_CASE("route_tidy via_pair_removal eliminates legal out-and-back layer hop", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "HOP_NET");
    add_round_pad(b, n0, "U1", "1", {2000.0, 5000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {10000.0, 5000.0}, 0);

    kr::RouteResult r = init_result(b);
    r.nets[0].wires.push_back({0, 200.0, {{2000.0, 5000.0}, {4000.0, 5000.0}}});
    r.nets[0].wires.push_back({1, 200.0, {{4000.0, 5000.0}, {8000.0, 5000.0}}});
    r.nets[0].wires.push_back({0, 200.0, {{8000.0, 5000.0}, {10000.0, 5000.0}}});
    r.nets[0].vias.push_back({0, {4000.0, 5000.0}});
    r.nets[0].vias.push_back({0, {8000.0, 5000.0}});

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));

    kr::RouteTidyOptions topt;
    topt.run_via_pair_removal = true;
    topt.run_straight_pad_entry = false;
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);

    REQUIRE(rep.before.vias == 2);
    REQUIRE(rep.after.vias == 0);
    REQUIRE(rep.passes[1].gate.accepted);
    REQUIRE(rep.passes[1].edits_committed == 1);
    REQUIRE(r.nets[0].vias.empty());
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
}

TEST_CASE("route_tidy via_pair_removal protects tuned, diff-pair, locked, and teardrop vias", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n_tuned = add_net(b, "TUNED_HOP");
    add_round_pad(b, n_tuned, "U1", "1", {2000.0, 3000.0}, 0);
    add_round_pad(b, n_tuned, "U2", "1", {10000.0, 3000.0}, 0);

    const int n_dp = add_net(b, "DIFF_P");
    add_round_pad(b, n_dp, "U1", "2", {2000.0, 7000.0}, 0);
    add_round_pad(b, n_dp, "U2", "2", {10000.0, 7000.0}, 0);

    const int n_td = add_net(b, "TD_HOP");
    add_round_pad(b, n_td, "U1", "3", {2000.0, 11000.0}, 0);
    add_round_pad(b, n_td, "U2", "3", {10000.0, 11000.0}, 0);

    const int n_locked = add_net(b, "LOCKED_HOP");
    add_round_pad(b, n_locked, "U1", "4", {2000.0, 15000.0}, 0);
    add_round_pad(b, n_locked, "U2", "4", {10000.0, 15000.0}, 0);

    kr::RouteResult r = init_result(b);
    auto fill_hop = [&](int ni, double y) {
        auto& nr = r.nets[static_cast<std::size_t>(ni)];
        nr.wires.push_back({0, 200.0, {{2000.0, y}, {4000.0, y}}});
        nr.wires.push_back({1, 200.0, {{4000.0, y}, {8000.0, y}}});
        nr.wires.push_back({0, 200.0, {{8000.0, y}, {10000.0, y}}});
        nr.vias.push_back({0, {4000.0, y}});
        nr.vias.push_back({0, {8000.0, y}});
    };
    fill_hop(n_tuned, 3000.0);
    fill_hop(n_dp, 7000.0);
    fill_hop(n_td, 11000.0);
    fill_hop(n_locked, 15000.0);

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());

    kr::RouteTidyOptions topt;
    topt.run_via_pair_removal = true;
    topt.run_straight_pad_entry = false;
    topt.intent.tuned_nets.insert(n_tuned);
    topt.intent.diff_pair_nets.insert(n_dp);
    topt.intent.teardrop_junctions.push_back({n_td, -1, {4000.0, 11000.0}, 350.0, true, false});
    topt.intent.locked_junctions.push_back({n_locked, -1, {8000.0, 15000.0}, 350.0, false, true});

    std::ostringstream before, after;
    kr::write_ses(before, b, r, "guard", "guard.dsn");
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);
    kr::write_ses(after, b, r, "guard", "guard.dsn");
    REQUIRE(before.str() == after.str());

    REQUIRE(rep.total_edits_committed == 0);
    REQUIRE(rep.after.vias == 8);
    REQUIRE(rep.total_guard.refused_tuned >= 1);
    REQUIRE(rep.total_guard.refused_diff_pair >= 1);
    REQUIRE(rep.total_guard.refused_teardrop >= 1);
    REQUIRE(rep.total_guard.refused_locked_or_kept >= 1);
}

TEST_CASE("route_tidy via_pair_removal rolls back blocked F.Cu hop and B.Cu plane-connected hop", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    // Net 0: F.Cu is blocked by a foreign track crossing at x=6000.
    const int n0 = add_net(b, "CROSS_A");
    add_round_pad(b, n0, "U1", "1", {2000.0, 5000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {10000.0, 5000.0}, 0);

    const int n1 = add_net(b, "BLOCKER");
    add_round_pad(b, n1, "U3", "1", {6000.0, 2000.0}, 0);
    add_round_pad(b, n1, "U4", "1", {6000.0, 8000.0}, 0);

    // Net 2: B.Cu span connects to a B.Cu-only middle pad (removing vias would disconnect pad 2!).
    const int n2 = add_net(b, "BCU_PAD_NET");
    add_round_pad(b, n2, "U5", "1", {2000.0, 13000.0}, 0);
    add_round_pad(b, n2, "U6", "1", {6000.0, 13000.0}, 1);  // B.Cu-only SMD pad!
    add_round_pad(b, n2, "U7", "1", {10000.0, 13000.0}, 0);

    kr::RouteResult r = init_result(b);
    r.nets[0].wires.push_back({0, 200.0, {{2000.0, 5000.0}, {4000.0, 5000.0}}});
    r.nets[0].wires.push_back({1, 200.0, {{4000.0, 5000.0}, {8000.0, 5000.0}}});
    r.nets[0].wires.push_back({0, 200.0, {{8000.0, 5000.0}, {10000.0, 5000.0}}});
    r.nets[0].vias.push_back({0, {4000.0, 5000.0}});
    r.nets[0].vias.push_back({0, {8000.0, 5000.0}});

    r.nets[1].wires.push_back({0, 200.0, {{6000.0, 2000.0}, {6000.0, 8000.0}}});

    r.nets[2].wires.push_back({0, 200.0, {{2000.0, 13000.0}, {4000.0, 13000.0}}});
    r.nets[2].wires.push_back({1, 200.0, {{4000.0, 13000.0}, {8000.0, 13000.0}}});
    r.nets[2].wires.push_back({0, 200.0, {{8000.0, 13000.0}, {10000.0, 13000.0}}});
    r.nets[2].vias.push_back({0, {4000.0, 13000.0}});
    r.nets[2].vias.push_back({0, {8000.0, 13000.0}});

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
    REQUIRE(krtest::copper_connected(b, r, 2));

    kr::RouteTidyOptions topt;
    topt.run_via_pair_removal = true;
    topt.run_straight_pad_entry = false;
    std::ostringstream before, after;
    kr::write_ses(before, b, r, "guard", "guard.dsn");
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);
    kr::write_ses(after, b, r, "guard", "guard.dsn");
    REQUIRE(before.str() == after.str());

    REQUIRE(rep.total_edits_committed == 0);
    REQUIRE(rep.after.vias == 4);
    REQUIRE(rep.passes[1].edits_rolled_back_clearance >= 1);
    REQUIRE(rep.passes[1].edits_rolled_back_connectivity >= 1);
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
    REQUIRE(krtest::copper_connected(b, r, 2));
}

// ============================================================================
// Pass 3: Straight pad entry
// ============================================================================
TEST_CASE("route_tidy straight_pad_entry aligns elongated SMD, oval, and acute pad entries", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    // Net 0: elongated horizontal rectangular SMD pad at (10000, 5000) approached at 45 deg + off-center.
    const int n0 = add_net(b, "SMD_RECT");
    add_round_pad(b, n0, "U1", "1", {2000.0, 3000.0}, 0);
    add_rect_pad(b, n0, "U2", "1", {10000.0, 5000.0}, 1600.0, 600.0, 0);

    // Net 1: acute entry hook into an oval capsule pad at (10000, 12000).
    const int n1 = add_net(b, "SMD_OVAL");
    add_round_pad(b, n1, "U3", "1", {2000.0, 12000.0}, 0);
    add_capsule_pad(b, n1, "U4", "1", {10000.0, 12000.0}, {600.0, 0.0}, 300.0, 0);

    kr::RouteResult r = init_result(b);
    // Enters pad off-center at (9500, 4800) along a 45-deg stub.
    r.nets[0].wires.push_back({0, 200.0, {{2000.0, 3000.0}, {7700.0, 3000.0}, {9500.0, 4800.0}}});
    // Acute hook right before oval pad: (8000, 12000) -> (10500, 13000) -> (9800, 12100).
    r.nets[1].wires.push_back(
        {0, 200.0, {{2000.0, 12000.0}, {8000.0, 12000.0}, {9500.0, 13000.0}, {9800.0, 12100.0}}});

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
    REQUIRE(krtest::copper_connected(b, r, 1));

    kr::RouteTidyOptions topt;
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);

    REQUIRE(rep.before.pad_entry.non_straight_entries >= 2);
    REQUIRE(rep.after.pad_entry.non_straight_entries < rep.before.pad_entry.non_straight_entries);
    REQUIRE(rep.after.pad_entry.acute_entries == 0);
    REQUIRE(rep.after.pad_entry.straight_entries > rep.before.pad_entry.straight_entries);
    REQUIRE(rep.passes[2].gate.accepted);
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
    REQUIRE(krtest::copper_connected(b, r, 1));
}

TEST_CASE("route_tidy straight_pad_entry protects tuned, diff-pair, locked, and teardrop pad junctions",
          "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n_tuned = add_net(b, "TUNED_PAD");
    add_round_pad(b, n_tuned, "U1", "1", {2000.0, 2000.0}, 0);
    add_rect_pad(b, n_tuned, "U2", "1", {8000.0, 3500.0}, 1600.0, 600.0, 0);

    const int n_dp = add_net(b, "PAIR_P");
    add_round_pad(b, n_dp, "U1", "2", {2000.0, 6000.0}, 0);
    add_rect_pad(b, n_dp, "U2", "2", {8000.0, 7500.0}, 1600.0, 600.0, 0);

    const int n_td = add_net(b, "TD_PAD");
    add_round_pad(b, n_td, "U1", "3", {2000.0, 10000.0}, 0);
    add_rect_pad(b, n_td, "U2", "3", {8000.0, 11500.0}, 1600.0, 600.0, 0);

    const int n_locked = add_net(b, "LOCKED_PAD");
    add_round_pad(b, n_locked, "U1", "4", {2000.0, 14000.0}, 0);
    add_rect_pad(b, n_locked, "U2", "4", {8000.0, 15500.0}, 1600.0, 600.0, 0);

    kr::RouteResult r = init_result(b);
    auto make_diag = [](double y0) -> kr::RoutedWire {
        return {0, 200.0, {{2000.0, y0}, {6300.0, y0}, {7600.0, y0 + 1300.0}}};
    };
    r.nets[0].wires.push_back(make_diag(2000.0));
    r.nets[1].wires.push_back(make_diag(6000.0));
    r.nets[2].wires.push_back(make_diag(10000.0));
    r.nets[3].wires.push_back(make_diag(14000.0));

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());

    kr::RouteTidyOptions topt;
    topt.intent.tuned_nets.insert(n_tuned);
    topt.intent.diff_pair_nets.insert(n_dp);
    topt.intent.teardrop_junctions.push_back({n_td, 0, {7600.0, 11300.0}, 500.0, true, false});
    topt.intent.locked_nets.insert(n_locked);

    std::ostringstream before, after;
    kr::write_ses(before, b, r, "guard", "guard.dsn");
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);
    kr::write_ses(after, b, r, "guard", "guard.dsn");
    REQUIRE(before.str() == after.str());

    REQUIRE(rep.total_edits_committed == 0);
    REQUIRE(rep.total_guard.refused_tuned >= 1);
    REQUIRE(rep.total_guard.refused_diff_pair >= 1);
    REQUIRE(rep.total_guard.refused_teardrop >= 1);
    REQUIRE(rep.total_guard.refused_locked_or_kept >= 1);
}

TEST_CASE("route_tidy straight_pad_entry rolls back blocked axial approach cleanly", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "BLOCKED_PAD");
    add_round_pad(b, n0, "U1", "1", {2000.0, 3000.0}, 0);
    add_rect_pad(b, n0, "U2", "1", {10000.0, 5000.0}, 1600.0, 600.0, 0);

    // Keepout directly on the horizontal axis immediately left of the SMD pad so straight axial entry is illegal.
    kr::Keepout ko;
    ko.kind = kr::Keepout::Kind::All;
    ko.layer = 0;
    ko.shape = kr::Shape::rect(6000.0, 4950.0, 9100.0, 5600.0);
    b.keepouts.push_back(ko);
    // Also place a keepout just right of the pad so entering from the opposite end fails too.
    kr::Keepout ko_r;
    ko_r.kind = kr::Keepout::Kind::All;
    ko_r.layer = 0;
    ko_r.shape = kr::Shape::rect(10850.0, 4400.0, 13000.0, 5600.0);
    b.keepouts.push_back(ko_r);

    kr::RouteResult r = init_result(b);
    r.nets[0].wires.push_back({0, 200.0, {{2000.0, 3000.0}, {7700.0, 3000.0}, {9500.0, 4800.0}}});
    const auto orig_pts = r.nets[0].wires[0].pts;

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());

    kr::RouteTidyOptions topt;
    std::ostringstream before, after;
    kr::write_ses(before, b, r, "guard", "guard.dsn");
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);
    kr::write_ses(after, b, r, "guard", "guard.dsn");
    REQUIRE(before.str() == after.str());

    REQUIRE(rep.total_edits_committed == 0);
    REQUIRE(rep.passes[2].edits_rolled_back_clearance >= 1);
    REQUIRE(r.nets[0].wires[0].pts.size() == orig_pts.size());
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0));
}

// ============================================================================
// Connectivity parity, native KiCadPcb protected-intent extraction, and 1t == 4t
// ============================================================================
TEST_CASE("route_tidy connectivity parity detects disconnected pads and plane contact loss", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "GND");
    add_round_pad(b, n0, "U1", "1", {2000.0, 5000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {8000.0, 5000.0}, 0);
    kr::Plane pl;
    pl.net = n0;
    pl.layer = 1;
    pl.outline = {{3000.0, 3000.0}, {7000.0, 3000.0}, {7000.0, 7000.0}, {3000.0, 7000.0}};
    b.planes.push_back(pl);

    kr::RouteResult before = init_result(b);
    before.nets[0].wires.push_back({0, 200.0, {{2000.0, 5000.0}, {8000.0, 5000.0}}});
    before.nets[0].vias.push_back({0, {5000.0, 5000.0}});

    kr::RouteResult same = before;
    REQUIRE(kr::route_tidy_connectivity_preserved(b, before, same, 0));

    // Removing the via breaks plane contact on layer 1 even though both F.Cu pads stay joined.
    kr::RouteResult no_plane = before;
    no_plane.nets[0].vias.clear();
    REQUIRE_FALSE(kr::route_tidy_connectivity_preserved(b, before, no_plane, 0));

    // Breaking the wire disconnects pad 0 from pad 1.
    kr::RouteResult broken = before;
    broken.nets[0].wires[0].pts = {{2000.0, 5000.0}, {4000.0, 5000.0}};
    REQUIRE_FALSE(kr::route_tidy_connectivity_preserved(b, before, broken, 0));
}

TEST_CASE("route_tidy collects locked, teardrop, and tuned-span intent from native KiCadPcb", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "SIG_LOCK");
    add_round_pad(b, n0, "U1", "1", {2000.0, -5000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {8000.0, -5000.0}, 0);

    kr::TunedSpanMetadata ts;
    ts.pair_name = "PAIR0";
    ts.tuned_leg = "P";
    ts.tuned_net = "SIG_LOCK";
    ts.layer = "F.Cu";
    ts.kind = kr::MeanderCandidateKind::LocalSparse;
    ts.locked_segment_uuids = {"11111111-1111-4111-8111-111111111111"};
    const kr::KiCadBoardProperty prop = kr::encode_tuned_spans_property({ts});

    const std::string pcb_text =
        "(kicad_pcb (version 20241229) (generator \"test\")\n"
        "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
        "  (property \"" + prop.key + "\" \"" +
        [&]() { std::string esc; for (char ch : prop.value) { if (ch == '"' || ch == '\\') esc.push_back('\\'); esc.push_back(ch); } return esc; }() +
        "\")\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"SIG_LOCK\")\n"
        "  (footprint \"Test:FP\" (layer \"F.Cu\") (at 2 5)\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"SIG_LOCK\") (locked yes)\n"
        "      (teardrops (best_length_ratio 0.5)))\n"
        "  )\n"
        "  (segment (start 2 5) (end 5 5) (width 0.2) (layer \"F.Cu\") (net 1) (locked yes)\n"
        "    (uuid \"11111111-1111-4111-8111-111111111111\"))\n"
        "  (segment (start 5 5) (end 8 5) (width 0.2) (layer \"F.Cu\") (net 1) (locked yes)\n"
        "    (uuid \"22222222-2222-4222-8222-222222222222\"))\n"
        "  (via (at 5 5) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1) (locked yes)\n"
        "    (teardrops (best_length_ratio 0.5)))\n"
        "  (zone (net 1) (net_name \"SIG_LOCK\") (layer \"F.Cu\") (attr (teardrop (type padvia)))\n"
        "    (polygon (pts (xy 4.5 4.5) (xy 5.5 4.5) (xy 5.5 5.5) (xy 4.5 5.5))))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
    const kr::RouteResult r = init_result(b);
    const kr::ProtectedIntent intent = kr::collect_protected_intent(b, r, default_opt(), {}, &pcb);

    REQUIRE(intent.tuned_net_names.count("SIG_LOCK") == 1);
    REQUIRE_FALSE(intent.tuned_segments.empty());
    REQUIRE_FALSE(intent.locked_segments.empty());
    REQUIRE(intent.locked_junctions.size() >= 2);
    REQUIRE(intent.teardrop_junctions.size() >= 3);
}

TEST_CASE("route_board --route-tidy is deterministic (1t == 4t) and emits JSON report", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    for (int i = 0; i < 4; ++i) {
        const int ni = add_net(b, "N" + std::to_string(i));
        const double y = 3000.0 + 3000.0 * i;
        add_rect_pad(b, ni, "U1", std::to_string(i + 1), {2000.0, y}, 1200.0, 500.0, 0);
        add_rect_pad(b, ni, "U2", std::to_string(i + 1), {14000.0, y + 600.0}, 1200.0, 500.0, 0);
    }

    kr::RouterOptions opt1 = default_opt();
    opt1.threads = 1;
    opt1.route_tidy = true;
    const kr::RouteResult r1 = kr::route_board(b, opt1);

    kr::RouterOptions opt4 = default_opt();
    opt4.threads = 4;
    opt4.route_tidy = true;
    const kr::RouteResult r4 = kr::route_board(b, opt4);

    kr::RouterOptions opt_off = default_opt();
    opt_off.threads = 1;
    opt_off.route_tidy = false;
    const kr::RouteResult r_off = kr::route_board(b, opt_off);

    std::ostringstream ses1, ses4;
    kr::write_ses(ses1, b, r1, "tidy_test", "tidy_test.dsn");
    kr::write_ses(ses4, b, r4, "tidy_test", "tidy_test.dsn");
    REQUIRE(ses1.str() == ses4.str());
    REQUIRE(r1.route_tidy_report_json == r4.route_tidy_report_json);
    REQUIRE_FALSE(r1.route_tidy_report_json.empty());
    REQUIRE(r1.route_tidy_report_json.find(R"("name": "jog_removal", "enabled": false)") != std::string::npos);
    REQUIRE(r1.route_tidy_report_json.find(R"("name": "via_pair_removal", "enabled": false)") != std::string::npos);
    REQUIRE(r1.route_tidy_report_json.find(R"("name": "straight_pad_entry", "enabled": true)") != std::string::npos);
    REQUIRE(r_off.route_tidy_report_json.empty());
    REQUIRE(kr::verify_routes(b, r1, opt1).empty());
    for (int i = 0; i < 4; ++i) REQUIRE(krtest::copper_connected(b, r1, i));
}

TEST_CASE("route_tidy covers fixed copper protection, policy nets, and static obstacle kinds", "[route_tidy]") {
    kr::Board b = make_tidy_board();
    const int n0 = add_net(b, "FIXED_NET");
    add_round_pad(b, n0, "U1", "1", {2000.0, 4000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {10000.0, 4000.0}, 0);

    const int n1 = add_net(b, "D+");
    add_round_pad(b, n1, "U3", "1", {2000.0, 8000.0}, 0, 150.0);
    add_round_pad(b, n1, "U4", "1", {8000.0, 8200.0}, 0, 150.0);
    const int n2 = add_net(b, "D-");
    add_round_pad(b, n2, "U3", "2", {2000.0, 8650.0}, 0, 150.0);
    add_round_pad(b, n2, "U4", "2", {8000.0, 8850.0}, 0, 150.0);

    const int n3 = add_net(b, "FREE_NET");
    add_round_pad(b, n3, "U5", "1", {2000.0, 14000.0}, 0);
    add_round_pad(b, n3, "U6", "1", {10000.0, 14200.0}, 0);

    // Pre-existing kept fixed wire and fixed via on net 0.
    b.fixed_wires.push_back({n0, 0, 200.0, {{2000.0, 4000.0}, {4000.0, 4000.0}}});
    b.fixed_vias.push_back({n0, 0, {4000.0, 4000.0}, kr::ViaKind::Through, -1, -1});

    // Static obstacles: ViaKeepout, MaskKeepout, and a foreign FixedVia with drill.
    kr::Keepout vko;
    vko.kind = kr::Keepout::Kind::Via;
    vko.layer = 0;
    vko.shape = kr::Shape::rect(4500.0, 13600.0, 5500.0, 14600.0);
    b.keepouts.push_back(vko);

    kr::Keepout mko;
    mko.kind = kr::Keepout::Kind::Mask;
    mko.layer = 0;
    mko.clearance = 100.0;
    mko.allowed_net = n3;
    mko.shape = kr::Shape::rect(3000.0, 13800.0, 3500.0, 14200.0);
    b.keepouts.push_back(mko);

    kr::Keepout mko_other;
    mko_other.kind = kr::Keepout::Kind::Mask;
    mko_other.layer = 0;
    mko_other.clearance = 100.0;
    mko_other.allowed_net = n0;
    mko_other.shape = kr::Shape::rect(6000.0, 16000.0, 6500.0, 16500.0);
    b.keepouts.push_back(mko_other);

    // Foreign fixed via near y=13000 (far enough to stay legal, close enough to enter spatial query).
    b.fixed_vias.push_back({n0, 0, {7000.0, 12800.0}, kr::ViaKind::Through, -1, -1});

    kr::RouteResult r = init_result(b);
    r.nets[0].wires.push_back({0, 200.0, {{4000.0, 4000.0}, {6000.0, 4000.0}, {6000.0, 4200.0}, {10000.0, 4200.0}}});
    r.nets[1].wires.push_back({0, 200.0, {{2000.0, 8000.0}, {5000.0, 8000.0}, {5000.0, 8200.0}, {8000.0, 8200.0}}});
    r.nets[2].wires.push_back({0, 200.0, {{2000.0, 8650.0}, {5000.0, 8650.0}, {5000.0, 8850.0}, {8000.0, 8850.0}}});
    // Net 3 has an acute 3-point corner + jog clear of ViaKeepout and own MaskKeepout.
    r.nets[3].wires.push_back({0, 200.0, {{2000.0, 14000.0}, {6000.0, 14000.0}, {6000.0, 14200.0}, {10000.0, 14200.0}}});

    kr::RouterOptions ropt = default_opt();
    // Activate PolicyContext via a soft keep-away rule on FIXED_NET and a hard keep-away between FREE_NET and FIXED_NET.
    kr::KeepAwayRule ka;
    ka.name = "ka_fixed_free";
    ka.group_a = {kr::KeepAwaySelector::Kind::Net, "FIXED_NET"};
    ka.group_b = {kr::KeepAwaySelector::Kind::Net, "FREE_NET"};
    ka.min_clearance_um = 250.0;
    ka.soft_distance_um = 500.0;
    ka.soft_cost_penalty = 2.0;
    ropt.keep_away_rules.push_back(ka);

    kr::RouteTidyOptions topt;
    topt.run_jog_removal = true;
    topt.run_straight_pad_entry = false;
    topt.intent.tuned_segments.push_back({n3, 0, {18000.0, 18000.0}, {19000.0, 18000.0}, 10.0});
    topt.intent.locked_segments.push_back({n3, 0, {18000.0, 17000.0}, {19000.0, 17000.0}, 10.0});

    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, topt);
    REQUIRE(rep.total_guard.refused_locked_or_kept >= 1);
    REQUIRE(rep.total_guard.refused_diff_pair >= 1);
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    REQUIRE(krtest::copper_connected(b, r, 0, true));
    REQUIRE(krtest::copper_connected(b, r, 3));
}

TEST_CASE("route_tidy exercises line-slide, 3-point acute shortcut, via-pair dogleg/shift, and round/square pad entry",
          "[route_tidy]") {
    kr::Board b = make_tidy_board();

    // Net 0: 3-point acute corner shortcut (non-jog).
    const int n0 = add_net(b, "ACUTE3");
    add_round_pad(b, n0, "U1", "1", {2000.0, 2000.0}, 0);
    add_round_pad(b, n0, "U2", "1", {6000.0, 2000.0}, 0);

    // Net 1: Multi-wire B.Cu via-pair bridge that must use a 45-deg dogleg or shifted polyline on F.Cu.
    const int n1 = add_net(b, "VP_SHIFT");
    add_round_pad(b, n1, "U3", "1", {2000.0, 6000.0}, 0);
    add_round_pad(b, n1, "U4", "1", {10000.0, 6000.0}, 0);
    // Put an F.Cu keepout on the direct line (4000,6000)-(8000,6000) so Candidate 1 fails,
    // forcing Candidate 4 (shifting the curved B.Cu bridge at y=7500 onto F.Cu)!
    kr::Keepout ko_mid;
    ko_mid.kind = kr::Keepout::Kind::All;
    ko_mid.layer = 0;
    ko_mid.shape = kr::Shape::rect(5200.0, 5200.0, 6800.0, 6800.0);
    b.keepouts.push_back(ko_mid);

    // Net 2: Via-pair with diagonal offset (4000,10000) -> (7000,11500) using 45-deg dogleg bridge on F.Cu.
    const int n2 = add_net(b, "VP_DOGLEG");
    add_round_pad(b, n2, "U5", "1", {2000.0, 10000.0}, 0);
    add_round_pad(b, n2, "U6", "1", {10000.0, 11500.0}, 0);

    // Net 3: Round pad with off-center entry + square SMD pad + zero-span capsule pad.
    const int n3 = add_net(b, "PAD_SHAPES");
    add_round_pad(b, n3, "U7", "1", {2000.0, 15000.0}, 0, 400.0);
    add_rect_pad(b, n3, "U8", "1", {8000.0, 15500.0}, 800.0, 800.0, 0);

    const int n4 = add_net(b, "CAPSULE_ROUND");
    add_capsule_pad(b, n4, "U9", "1", {2000.0, 18000.0}, {0.0, 0.0}, 350.0, 0);
    add_rect_pad(b, n4, "U10", "1", {8000.0, 18000.0}, 500.0, 1400.0, 0);  // vertical elongated pad

    kr::RouteResult r = init_result(b);
    // Net 0: sharp acute corner at (4500, 3500) -> (3500, 2000) -> (6000, 2000)
    r.nets[0].wires.push_back({0, 200.0, {{2000.0, 2000.0}, {5000.0, 3500.0}, {6000.0, 2000.0}}});

    // Net 1: 2-wire connected component on B.Cu going around ko_mid at y=7500.
    r.nets[1].wires.push_back({0, 200.0, {{2000.0, 6000.0}, {4000.0, 6000.0}}});
    r.nets[1].wires.push_back({1, 200.0, {{4000.0, 6000.0}, {4000.0, 7600.0}}});
    r.nets[1].wires.push_back({1, 200.0, {{4000.0, 7600.0}, {8000.0, 7600.0}, {8000.0, 6000.0}}});
    r.nets[1].wires.push_back({0, 200.0, {{8000.0, 6000.0}, {10000.0, 6000.0}}});
    r.nets[1].vias.push_back({0, {4000.0, 6000.0}});
    r.nets[1].vias.push_back({0, {8000.0, 6000.0}});

    // Net 2: non-octilinear via pair (4000,10000) -> (7000,11500) -> 45-deg dogleg bridge on F.Cu.
    r.nets[2].wires.push_back({0, 200.0, {{2000.0, 10000.0}, {4000.0, 10000.0}}});
    r.nets[2].wires.push_back({1, 200.0, {{4000.0, 10000.0}, {4000.0, 11500.0}, {7000.0, 11500.0}}});
    r.nets[2].wires.push_back({0, 200.0, {{7000.0, 11500.0}, {10000.0, 11500.0}}});
    r.nets[2].vias.push_back({0, {4000.0, 10000.0}});
    r.nets[2].vias.push_back({0, {7000.0, 11500.0}});

    // Net 3: off-center entry into round pad at (2150, 15250) and diagonal entry into square pad at (7800, 15300).
    r.nets[3].wires.push_back({0, 200.0, {{2150.0, 15250.0}, {5000.0, 15250.0}, {7800.0, 15300.0}}});

    // Net 4: horizontal side approach into vertically elongated pad (long axis = Y).
    r.nets[4].wires.push_back({0, 200.0, {{2000.0, 18000.0}, {6500.0, 18000.0}, {7850.0, 18200.0}}});

    const kr::RouterOptions ropt = default_opt();
    REQUIRE(kr::verify_routes(b, r, ropt).empty());

    kr::RouteTidyOptions vp_only;
    vp_only.run_via_pair_removal = true;
    vp_only.run_straight_pad_entry = false;
    const kr::RouteTidyReport rep_vp = kr::run_route_tidy(b, r, ropt, vp_only);
    REQUIRE(rep_vp.after.vias == 0);

    kr::RouteTidyOptions jogs_and_pads;
    jogs_and_pads.run_jog_removal = true;
    const kr::RouteTidyReport rep = kr::run_route_tidy(b, r, ropt, jogs_and_pads);
    REQUIRE(rep.after.vias == 0);
    REQUIRE(rep.after.pad_entry.non_straight_entries < rep.before.pad_entry.non_straight_entries);
    REQUIRE(kr::verify_routes(b, r, ropt).empty());
    for (int i = 0; i < 5; ++i) REQUIRE(krtest::copper_connected(b, r, i));

    // Also test label fallback and plane-with-hole connectivity.
    REQUIRE(std::string(kr::tidy_pass_label(kr::TidyPassId::JogRemoval)) == "jog_removal");
    REQUIRE(std::string(kr::tidy_pass_label(kr::TidyPassId::ViaPairRemoval)) == "via_pair_removal");
    REQUIRE(std::string(kr::tidy_pass_label(kr::TidyPassId::StraightPadEntry)) == "straight_pad_entry");
    REQUIRE(kr::route_tidy_connectivity_preserved(b, r, r, -1));
}

TEST_CASE("route_tidy applies reroute and dangling removals once", "[route_tidy][incremental]") {
    auto b = make_tidy_board();
    const int sig = add_net(b, "SIG");
    const int old = add_net(b, "OLD");
    const int trim = add_net(b, "TRIM");
    add_round_pad(b, sig, "U1", "1", {2000, 3000}, 0);
    add_round_pad(b, sig, "U2", "1", {5000, 3000}, 0);
    add_rect_pad(b, sig, "U3", "1", {10000, 5000}, 1600, 600);
    // Put the kept part of TRIM across the new route or far from it.
    const bool blocked = GENERATE(false, true);
    CAPTURE(blocked);
    const kr::Vec2 start = blocked ? kr::Vec2{7500, 4100} : kr::Vec2{2000, 15000};
    const kr::Vec2 end = blocked ? kr::Vec2{7500, 6000} : kr::Vec2{5000, 15000};
    add_round_pad(b, trim, "T1", "1", start, 1);
    add_round_pad(b, trim, "T2", "1", end, 0);
    b.fixed_wires.push_back({old, 0, 200, {{6800, 5000}, {6800, 5500}}});
    b.fixed_wires.push_back({sig, 0, 200, {{2000, 3000}, {5000, 3000}}});
    b.fixed_wires.push_back({trim, 0, 200, {start, end, end + kr::Vec2{3000, 0}}});
    b.fixed_vias.push_back({old, 0, {6800, 5500}});
    b.fixed_vias.push_back({trim, 0, start});

    auto opt = default_opt();
    opt.threads = 1;
    opt.reroute_nets = {"OLD"};
    opt.drop_dangling = true;
    auto direct = kr::route_board(b, opt);
    opt.route_tidy = true;
    const auto integrated = kr::route_board(b, opt);
    const auto report = kr::run_route_tidy(b, direct, opt);
    auto check_result = [&](const kr::RouteResult& result) {
        REQUIRE(result.fixed_wire_removed == std::vector<uint8_t>{1, 0, 1});
        REQUIRE(result.fixed_via_removed == std::vector<uint8_t>{1, 0});
        REQUIRE(result.fixed_wire_kept_parts.size() == 1);
        REQUIRE(result.fixed_wire_kept_parts.front().first == 2);
        REQUIRE(kr::verify_routes(b, result, opt).empty());
        REQUIRE(krtest::copper_connected(b, result, sig, true));
        REQUIRE(krtest::copper_connected(b, result, trim, true));
    };
    check_result(direct);
    check_result(integrated);
    if (blocked) {
        CHECK(report.passes.back().edits_rolled_back_clearance > 0);
    } else {
        CHECK(report.passes.back().edits_rolled_back_clearance == 0);
        CHECK(report.total_edits_committed > 0);
        CHECK(report.total_guard.refused_locked_or_kept > 0);
    }
    CHECK(integrated.route_tidy_report_json == kr::route_tidy_report_json(report));
    std::ostringstream first, second;
    kr::write_ses(first, b, direct, "tidy", "tidy.dsn");
    kr::write_ses(second, b, integrated, "tidy", "tidy.dsn");
    CHECK(first.str() == second.str());
}

TEST_CASE("route_tidy checks the first segment of a pad entry slide", "[route_tidy]") {
    auto b = make_tidy_board();
    const int n = add_net(b, "SIDE");
    add_rect_pad(b, n, "U1", "1", {10000, 5000}, 1600, 600);
    auto r = init_result(b);
    r.nets[0].wires.push_back({0, 200, {{11000, 2600}, {9400, 4200}, {9800, 4200}, {9400, 4600}}});
    kr::RouteTidyOptions opts;
    opts.max_rounds_per_pass = 1;
    bool protected_slide = true;
    SECTION("tuned section clear of the second point") {
        opts.intent.tuned_segments.push_back({n, 0, {10800, 2800}, {10500, 3100}, 1});
    }
    SECTION("teardrop at the first point") {
        opts.intent.teardrop_junctions.push_back({n, 0, {11000, 2600}, 10, true, false});
    }
    SECTION("locked first point") {
        opts.intent.locked_junctions.push_back({n, 0, {11000, 2600}, 10, false, true});
    }
    SECTION("intersection behind the first point") {
        protected_slide = false;
        r.nets[0].wires[0].pts[0] = {9000, 4600};
    }
    SECTION("intersection inside the pad") {
        protected_slide = false;
        r.nets[0].wires[0].pts[0] = {7800, 2600};
    }
    SECTION("slide longer than six track widths") {
        protected_slide = false;
        r.nets[0].wires[0].pts = {{11000, 1600}, {9400, 3200}, {9800, 3200}, {9400, 4600}};
    }
    SECTION("unprotected slide") {
        REQUIRE(kr::run_route_tidy(b, r, default_opt(), opts).total_edits_committed == 1);
        return;
    }
    std::ostringstream before, after;
    kr::write_ses(before, b, r, "side", "side.dsn");
    const auto report = kr::run_route_tidy(b, r, default_opt(), opts);
    kr::write_ses(after, b, r, "side", "side.dsn");
    if (protected_slide) CHECK(report.total_guard.total() > 0);
    CHECK(report.total_edits_committed == 0);
    CHECK(before.str() == after.str());
}

TEST_CASE("route_tidy preserves each pad connection to a shared plane", "[route_tidy]") {
    auto b = make_tidy_board();
    const int n = add_net(b, "GND");
    add_rect_pad(b, n, "U1", "1", {10000, 5000}, 1600, 600);
    add_round_pad(b, n, "U2", "1", {13000, 5000}, 0);
    kr::Plane plane;
    plane.net = n;
    plane.layer = 1;
    plane.outline = {{5000, 2000}, {15000, 2000}, {15000, 6000}, {5000, 6000}};
    b.planes.push_back(plane);
    auto r = init_result(b);
    r.nets[0].wires.push_back({0, 200, {{2000, 3000}, {9600, 3000}, {9600, 4800}}});
    r.nets[0].vias = {{0, {6500, 3000}}, {0, {13000, 5000}}};
    auto lost = r;
    lost.nets[0].vias.erase(lost.nets[0].vias.begin());
    CHECK_FALSE(kr::route_tidy_connectivity_preserved(b, r, lost, n));

    // Check the pad-to-plane connection separately. The second via has no pad here.
    auto single = b;
    single.nets[0].pads.pop_back();
    single.pads.pop_back();
    CHECK_FALSE(kr::route_tidy_connectivity_preserved(single, r, lost, n));

    // The new diagonal bypasses the first via. The second via still touches the plane.
    std::ostringstream before, after;
    kr::write_ses(before, b, r, "plane", "plane.dsn");
    const auto report = kr::run_route_tidy(b, r, default_opt());
    kr::write_ses(after, b, r, "plane", "plane.dsn");
    CHECK(report.passes.back().edits_rolled_back_connectivity > 0);
    CHECK(report.total_edits_committed == 0);
    CHECK(before.str() == after.str());
}

TEST_CASE("route_tidy applies native and explicit protection only to the correct copper", "[route_tidy]") {
    auto b = make_tidy_board();
    const int n = add_net(b, "SIG");
    add_round_pad(b, n, "U1", "1", {2000, 3000}, 0);
    add_rect_pad(b, n, "U2", "1", {10000, 5000}, 1600, 600);
    auto r = init_result(b);
    r.nets[0].wires.push_back({0, 200, {{2000, 3000}, {7700, 3000}, {9500, 4800}}});
    auto opt = default_opt();
    kr::KiCadPcb pcb;
    SECTION("netless and unmapped copper cannot protect SIG") {
        pcb = kr::read_kicad_pcb(R"((kicad_pcb (version 20241229) (generator "test")
            (layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (31 "B.Cu" signal))
            (net 0 "") (net 1 "SIG") (net 2 "OTHER")
            (footprint "Mount" (layer "F.Cu") (at 9.5 -4.8)
              (pad "" np_thru_hole circle (at 0 0) (size 1 1) (layers "*.Cu") (locked yes))
              (pad "1" smd rect (at 0 0) (size 1 1) (layers "In1.Cu") (net 1 "SIG") (locked yes))
              (pad "2" smd rect (at 0 0) (size 1 1) (layers "B.Cu") (net 1 "SIG") (locked yes)
                (teardrops (best_length_ratio 0.5))))
            (segment (start 9.5 -4.8) (end 10 -5) (width 0.2) (layer "In1.Cu") (net 1) (locked yes))
            (via (at 9.5 -4.8) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2) (locked yes))
            (zone (net 1) (net_name "SIG") (layer "In1.Cu") (attr (teardrop (type padvia)))
              (polygon (pts (xy 9 -4) (xy 10 -4) (xy 10 -5) (xy 9 -5))))))");
        const auto intent = kr::collect_protected_intent(b, r, opt, {}, &pcb);
        CHECK(intent.locked_segments.empty());
        CHECK(intent.locked_junctions.size() == 1);
        CHECK(intent.teardrop_junctions.size() == 1);
        CHECK(intent.locked_junctions.at(0).layer == 1);
        CHECK(intent.teardrop_junctions.at(0).layer == 1);
        CHECK(kr::run_route_tidy(b, r, opt, {}, &pcb).total_edits_committed > 0);
    }
    SECTION("--protect-nets") {
        opt.protected_nets = {"SIG"};
        const auto report = kr::run_route_tidy(b, r, opt);
        CHECK(report.total_guard.refused_locked_or_kept > 0);
        CHECK(report.total_edits_committed == 0);
    }
    SECTION("length match property") {
        pcb.properties.push_back(kr::encode_protected_nets_property({{"DATA", "D0", {"SIG"}, {}}}));
        const auto report = kr::run_route_tidy(b, r, opt, {}, &pcb);
        CHECK(report.total_guard.refused_tuned > 0);
        CHECK(report.total_edits_committed == 0);
    }
    REQUIRE(kr::verify_routes(b, r, opt).empty());
    REQUIRE(krtest::copper_connected(b, r, n));
}

TEST_CASE("route_tidy CLI --route-tidy flag runs end-to-end and emits route_tidy report block", "[route_tidy]") {
    namespace fs = std::filesystem;
    const auto tmp = fs::temp_directory_path() /
                     ("kr_route_tidy_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(tmp));
    const std::string dsn_path = (tmp / "kr_test_route_tidy_cli.dsn").string();
    const std::string ses_path = (tmp / "kr_test_route_tidy_cli.ses").string();
    const std::string rep_path = (tmp / "kr_test_route_tidy_cli.json").string();
    {
        std::ofstream os(dsn_path);
        REQUIRE(os.good());
        os << "(pcb tidy_cli\n"
           << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad KiCad) (host_version 10))\n"
           << "  (resolution um 10)\n"
           << "  (unit um)\n"
           << "  (structure\n"
           << "    (layer F.Cu (type signal))\n"
           << "    (layer B.Cu (type signal))\n"
           << "    (boundary (path pcb 0  0 0  20000 0  20000 20000  0 20000  0 0))\n"
           << "    (via \"Via[0-1]_600:300_um\")\n"
           << "    (rule (width 200) (clearance 200))\n"
           << "  )\n"
           << "  (placement\n"
           << "    (component \"R\" (place U1 2000 5000 front 0))\n"
           << "    (component \"R\" (place U2 12000 5600 front 0))\n"
           << "  )\n"
           << "  (library\n"
           << "    (image \"R\" (pin \"SMD\" 1 0 0))\n"
           << "    (padstack \"SMD\" (shape (rect F.Cu -600 -250 600 250)) (attach off))\n"
           << "    (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
           << "  )\n"
           << "  (network\n"
           << "    (net N0 (pins U1-1 U2-1))\n"
           << "    (class kicad_default N0 (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 200) (clearance 200)))\n"
           << "  )\n"
           << "  (wiring)\n"
           << ")\n";
    }
    const std::vector<std::string> args = {
        "--input", dsn_path, "--output", ses_path, "--report", rep_path, "--route-tidy", "--threads", "1"
    };
    std::ostringstream out_s, err_s;
    const int rc = kr::run_cli(args, out_s, err_s);
    REQUIRE(rc == 0);
    std::ifstream rep_in(rep_path);
    const std::string rep_str((std::istreambuf_iterator<char>(rep_in)), std::istreambuf_iterator<char>());
    REQUIRE(rep_str.find("\"route_tidy\"") != std::string::npos);
    REQUIRE(rep_str.find("\"straight_pad_entry\"") != std::string::npos);
    rep_in.close();
    REQUIRE_FALSE(rep_in.is_open());
    std::error_code ec;
    fs::remove_all(tmp, ec);
    REQUIRE(!ec);
    REQUIRE(!fs::exists(tmp));
}

TEST_CASE("route_tidy keeps branch ends in contact in each pass", "[route_tidy][item395]") {
    const auto junction = GENERATE("middle", "side", "end");
    CAPTURE(junction);
    const bool middle = std::string(junction) == "middle";
    const bool side = std::string(junction) == "side";
    kr::Board b = make_tidy_board();
    const int net = add_net(b, "BRANCH");
    kr::RouteTidyOptions options;
    options.run_straight_pad_entry = false;
    kr::Vec2 start, finish, branch;
    std::vector<kr::RoutedWire> wires;
    std::vector<kr::RoutedVia> vias;

    SECTION("straight pad entry") {
        options.run_straight_pad_entry = true;
        start = {2000, 3000};
        finish = {10000, 5000};
        add_rect_pad(b, net, "U2", "1", finish, 1600, 600);
        wires.push_back({0, 200, {start, {7500, 3000}, {9250, 4750}}});
        // Only the edges of the branch and the pad touch at x = 9200.
        branch = middle ? kr::Vec2{8500, 4000} : side ? kr::Vec2{8500, 4150} : kr::Vec2{9100, 4750};
    }
    SECTION("jog removal") {
        options.run_jog_removal = true;
        start = {2000, 5000};
        finish = {9000, 5000};
        add_round_pad(b, net, "U2", "1", finish, 0, 300);
        wires.push_back({0, 200, {start, {7000, 5000}, {7000, 5250}, {9000, 5250}}});
        branch = middle ? kr::Vec2{8000, 5250} : side ? kr::Vec2{8000, 5400} : kr::Vec2{9000, 5400};
    }
    SECTION("via pair removal") {
        options.run_via_pair_removal = true;
        start = {2000, 5000};
        finish = {10000, 5000};
        add_round_pad(b, net, "U2", "1", finish, 0);
        wires.push_back({0, 200, {start, {4000, 5000}}});
        wires.push_back({1, 200, {{4000, 5000}, {8000, 5000}}});
        wires.push_back({0, 200, {{8000, 5000}, finish}});
        vias = {{0, {4000, 5000}}, {0, {8000, 5000}}};
        branch = middle ? kr::Vec2{6000, 5000} : side ? kr::Vec2{6000, 5150} : kr::Vec2{4000, 5220};
    }

    // A second path keeps all pads connected even if the branch loses contact.
    const kr::Vec2 third{branch.x, 9000};
    add_round_pad(b, net, "U1", "1", start);
    add_round_pad(b, net, "U3", "1", third);
    const int layer = options.run_via_pair_removal ? 1 : 0;
    wires.push_back({layer, 200, {third, branch}});
    wires.push_back({1 - layer, 200, {start, {start.x, third.y}, third}});
    kr::RouteResult r = init_result(b);
    r.nets[0].wires = wires;
    r.nets[0].vias = vias;
    const auto opt = default_opt();
    auto check_route = [&] {
        REQUIRE(kr::verify_routes(b, r, opt).empty());
        REQUIRE(krtest::copper_connected(b, r, net));
        REQUIRE(krtest::dangling_track_ends(b, r, net).empty());
    };
    check_route();
    const auto report = kr::run_route_tidy(b, r, opt, options);
    check_route();
    for (const auto& pass : report.passes) {
        if (pass.enabled) CHECK(pass.candidates_tried > 0);
    }
}

TEST_CASE("route_tidy compares individual open ends on a partial route", "[route_tidy][item395]") {
    kr::Board b = make_tidy_board();
    const int net = add_net(b, "PARTIAL");
    add_round_pad(b, net, "U1", "1", {2000, 5000}, 0);
    add_round_pad(b, net, "U2", "1", {8000, 5000}, 0);
    auto before = init_result(b);
    before.nets[0].wires.push_back({0, 200, {{2000, 5000}, {8000, 5000}}});
    // The short track overlaps the long track at both ends. Only one end counts.
    const bool reverse = GENERATE(false, true);
    const kr::Vec2 a{4000, 5000}, z{4100, 5000};
    before.nets[0].wires.push_back({0, 200, {reverse ? z : a, reverse ? a : z}});
    auto after = before;
    after.nets[0].wires.back().pts = {{5000, 5000}, {5000, 6000}};
    for (const auto* route : {&before, &after}) {
        REQUIRE(kr::verify_routes(b, *route, default_opt()).empty());
        REQUIRE(krtest::copper_connected(b, *route, net));
        REQUIRE(krtest::dangling_track_ends(b, *route, net).size() == 1);
    }
    CHECK(kr::route_tidy_connectivity_preserved(b, before, before, net));
    CHECK_FALSE(kr::route_tidy_connectivity_preserved(b, before, after, net));
}

TEST_CASE("route_tidy checks track ends on the curve of an arc", "[route_tidy][item395][arc_fillets]") {
    auto b = make_tidy_board();
    const int net = add_net(b, "ARC");
    add_round_pad(b, net, "U1", "1", {4000, 5000});
    add_round_pad(b, net, "U2", "1", {8000, 5000});
    add_round_pad(b, net, "U3", "1", {6000, 9000});

    // The path on B.Cu keeps all pads connected if an end on F.Cu loses contact.
    auto before = init_result(b);
    before.nets[0].wires.push_back({1, 200, {{4000, 5000}, {4000, 9000}, {6000, 9000}, {8000, 9000}, {8000, 5000}}});
    auto after = before;
    auto& route = after.nets[0];
    route.arcs.push_back({0, 200, {4000, 5000}, {6000, 7000}, {8000, 5000}});
    route.wires.push_back({0, 200, {{6000, 9000}, {6000, 7000}}});
    bool legal = true;
    SECTION("the branch overlaps the curve by one micrometer") {
        route.wires.back().pts.back().y = 7199;
    }
    SECTION("the edges touch without overlap") {
        route.wires.back().pts.back().y = 7200;
        legal = false;
    }
    SECTION("the branch crosses the arc but ends on its chord") {
        route.wires.back().pts.back().y = 5000;
        legal = false;
    }
    SECTION("the branch ends above the arc on a different layer") {
        route.wires.back().layer = 1;
        legal = false;
    }
    SECTION("the arc ends on two straight tracks") {
        route.arcs[0] = {0, 200, {5000, 5000}, {6000, 6000}, {7000, 5000}};
        route.wires.back().pts.back().y = 6000;
        route.wires.push_back({0, 200, {{4000, 5000}, {5000, 5000}}});
        route.wires.push_back({0, 200, {{7000, 5000}, {8000, 5000}}});
    }
    SECTION("only the end of the arc is open") {
        route.wires.pop_back();
        route.arcs[0].end = {7400, 5000};
        legal = false;
    }
    SECTION("two arcs meet at the branch") {
        route.arcs[0] = {0, 200, {4000, 5000}, {4400, 6200}, {6000, 7000}};
        route.arcs.push_back({0, 200, {6000, 7000}, {7600, 6200}, {8000, 5000}});
    }

    for (const auto* state : {&before, &after}) {
        REQUIRE(kr::verify_routes(b, *state, default_opt()).empty());
        REQUIRE(krtest::copper_connected(b, *state, net));
    }
    CHECK(kr::route_tidy_connectivity_preserved(b, before, after, net) == legal);
}
