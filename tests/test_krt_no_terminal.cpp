// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Reduced synthetic fixtures for Step K2 (KRT Cause #2: no-terminal pad access).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using namespace krtest;

namespace {

RouterOptions nt_opts(int threads = 1, double grid_um = 100.0) {
    RouterOptions o;
    o.grid_um = grid_um;
    o.threads = threads;
    o.edge_clearance_um = 300;
    o.explain_unrouted = true;
    return o;
}

bool has_note(const RouteResult& r, const std::string& sub) {
    return std::any_of(r.notes.begin(), r.notes.end(),
                       [&](const std::string& n) { return n.find(sub) != std::string::npos; });
}

std::string ses_string(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "k2c2", "k2c2.dsn");
    return os.str();
}

// 12-gon rounded rectangle centred at (0, 0) with size (sx, sy) and corner radius r.
std::string roundrect_poly(const std::string& layer, double sx, double sy, double r) {
    const double hx = sx * 0.5, hy = sy * 0.5;
    r = std::min({r, hx * 0.99, hy * 0.99});
    const double ix = hx - r, iy = hy - r;
    const double k45 = 0.7071067811865475;
    const std::vector<Vec2> pts = {
        {ix, -hy},       {ix + r * k45, -iy - r * k45}, {hx, -iy},
        {hx, iy},        {ix + r * k45, iy + r * k45},  {ix, hy},
        {-ix, hy},       {-ix - r * k45, iy + r * k45}, {-hx, iy},
        {-hx, -iy},      {-ix - r * k45, -iy - r * k45}, {-ix, -hy},
    };
    std::ostringstream ss;
    ss << "(polygon " << layer << " 0";
    for (const Vec2& p : pts) ss << " " << p.x << " " << p.y;
    ss << ")";
    return ss.str();
}

}  // namespace

TEST_CASE("krt no-terminal: footprint no-net F.Cu copper graphic covering SMD pad stays open with 0 violations",
          "[krt_no_terminal]") {
    // Sub-cause A (esp_prog U2-2 SOT-89 heatsink tab and watchy AE1 meander antenna):
    // a <no net> footprint F.Cu copper graphic completely overlaps the SMD pad. KiCad 10.0.8 DRC
    // rejects any F.Cu track touching the graphic, so HyperRoute must keep it open with 0 stubs.
    BoardSpec s;
    s.w = 16000;
    s.h = 12000;
    s.width = 200;
    s.clearance = 200;
    s.comps = {{"SMD1", "U2", 5000, 6000}, {"SMD1", "C1", 11000, 6000}};
    s.nets = {{"SIG", {"U2-1", "C1-1"}}};
    Board b = read_dsn(make_dsn(s));
    // Pad U2-1 is 600x600 um centred at (5000, 6000). Cover it with a <no net> footprint copper graphic.
    b.keepouts.push_back(
        {Keepout::Kind::All, 0, Shape::rect(4500, 5500, 5800, 6500), -1.0, -1, "footprint U2 F.Cu copper graphic"});

    const RouterOptions opt = nt_opts(1);
    const RouteResult r = route_board(b, opt);
    REQUIRE(r.connections == 1);
    CHECK(r.connections_routed == 0);
    CHECK_FALSE(has_note(r, "off-grid pad access stubs used"));
    CHECK(has_note(r, "obstructed by footprint U2 F.Cu copper graphic"));
    CHECK(verify_routes(b, r, opt).empty());
    CHECK_FALSE(copper_connected(b, r, 0));
}

TEST_CASE("krt no-terminal: asymmetric 0402 resistor array off-grid interior band routes 100% deterministically",
          "[krt_no_terminal]") {
    // Models tigard RN1-RN8 and orangecrab RN1-RN10 (R_Array_Convex_4x0402):
    // 4 pads along y at 500 um pitch: outer pads 1 & 4 are 500x400 um; inner pads 2 & 3 are 500x300 um.
    // Pad 2 centre is at y = 5350 (300 um < 310 um from pad 1's edge at y = 5050, 350 um from pad 3 at 5700).
    // The legal interior strip y in [5360, 5390] sits strictly between 100 um grid lines 5300 and 5400.
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.extra_library =
        "    (image RN4"
        " (pin OuterPad 1 0 -750)"
        " (pin InnerPad 2 0 -250)"
        " (pin InnerPad 3 0 250)"
        " (pin OuterPad 4 0 750))\n"
        "    (padstack OuterPad (shape (rect F.Cu -250 -200 250 200)) (attach off))\n"
        "    (padstack InnerPad (shape (rect F.Cu -250 -150 250 150)) (attach off))\n";
    // Place RN1 at (5000, 5600) so inner pads sit at y = 5350 and y = 5850 (straddling 100 um grid).
    s.comps = {
        {"RN4", "RN1", 5000, 5600},
        {"SMD1", "P1", 14000, 3000},
        {"SMD1", "P2", 14000, 5000},
        {"SMD1", "P3", 14000, 7000},
        {"SMD1", "P4", 14000, 9000},
    };
    s.nets = {
        {"N1", {"RN1-1", "P1-1"}},
        {"N2", {"RN1-2", "P2-1"}},
        {"N3", {"RN1-3", "P3-1"}},
        {"N4", {"RN1-4", "P4-1"}},
    };

    const Board b = read_dsn(make_dsn(s));
    const RouterOptions opt1 = nt_opts(1);
    const RouteResult r1 = route_board(b, opt1);
    REQUIRE(r1.connections == 4);
    CHECK(r1.connections_routed == 4);
    CHECK(has_note(r1, "off-grid pad access stubs used: 2"));
    CHECK(verify_routes(b, r1, opt1).empty());
    for (int ni = 0; ni < 4; ++ni) CHECK(copper_connected(b, r1, ni));

    const RouterOptions opt4 = nt_opts(4);
    const RouteResult r4 = route_board(b, opt4);
    CHECK(r4.connections_routed == 4);
    CHECK(r1.expansions == r4.expansions);
    CHECK(ses_string(b, r1) == ses_string(b, r4));
}

TEST_CASE("krt no-terminal: elongated 0.5mm off-grid connector pads route via interior off-grid stubs",
          "[krt_no_terminal]") {
    // Models rp2350 J1 USB-C pins: 300x1450 um pads at 500 um pitch centred at x = ...50 um.
    // On a 100 um grid aligned to ...00, adjacent grid lines are 300 um < 310 um from neighbor pads,
    // while the pad centreline clears by 350 um >= 310 um.
    BoardSpec s;
    s.w = 20000;
    s.h = 16000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.extra_library =
        "    (image USBC"
        " (pin UsbPad 1 -750 0)"
        " (pin UsbPad 2 -250 0)"
        " (pin UsbPad 3 250 0)"
        " (pin UsbPad 4 750 0))\n"
        "    (padstack UsbPad (shape (rect F.Cu -150 -725 150 725)) (attach off))\n";
    // Anchor SMD1 pads on ...00 so auto/explicit 100 um grid aligns to ...00, while USBC pins sit at ...50.
    s.comps = {
        {"USBC", "J1", 8000, 6000},
        {"SMD1", "P1", 5000, 12000},
        {"SMD1", "P2", 7000, 12000},
        {"SMD1", "P3", 9000, 12000},
        {"SMD1", "P4", 11000, 12000},
    };
    s.nets = {
        {"D1", {"J1-1", "P1-1"}},
        {"D2", {"J1-2", "P2-1"}},
        {"D3", {"J1-3", "P3-1"}},
        {"D4", {"J1-4", "P4-1"}},
    };

    const Board b = read_dsn(make_dsn(s));
    const RouterOptions opt1 = nt_opts(1);
    const RouteResult r1 = route_board(b, opt1);
    REQUIRE(r1.connections == 4);
    CHECK(r1.connections_routed == 4);
    CHECK(has_note(r1, "off-grid pad access stubs used:"));
    CHECK(verify_routes(b, r1, opt1).empty());
    for (int ni = 0; ni < 4; ++ni) CHECK(copper_connected(b, r1, ni));

    const RouterOptions opt4 = nt_opts(4);
    const RouteResult r4 = route_board(b, opt4);
    CHECK(ses_string(b, r1) == ses_string(b, r4));
}

TEST_CASE("krt no-terminal: 0.4mm pitch QFN row alternates outward and inward cap-overlap stubs cleanly",
          "[krt_no_terminal]") {
    // Models haasoscope U2 / rp2350 U6 (0.4 mm pitch QFN with 200x800 um rounded-rect pads and
    // an exposed pad separated by a 1.35 mm inner corridor). Every pad's straight-side centerline
    // is 300 um < 310 um from its neighbors, so zero grid terminals exist. Cap-overlap stubs at the
    // rounded pad tips clear neighbors by >= 310 um and alternate outward/inward along the row.
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;
    std::ostringstream lib;
    lib << "    (image QFNROW";
    for (int i = 0; i < 6; ++i) lib << " (pin QPad " << (i + 1) << " 0 " << (i * 400 - 1000) << ")";
    lib << " (pin EPPad 7 3450 0))\n";
    lib << "    (padstack QPad (shape " << roundrect_poly("F.Cu", 800.0, 200.0, 50.0) << ") (attach off))\n";
    lib << "    (padstack EPPad (shape (rect F.Cu -1700 -1700 1700 1700)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps = {
        {"QFNROW", "U6", 8000, 9000},
        {"SMD1", "P2", 18000, 4000},
        {"SMD1", "P3", 18000, 7000},
        {"SMD1", "P4", 18000, 10000},
        {"SMD1", "P5", 18000, 13000},
    };
    // Route the 4 interior pins (2, 3, 4, 5), flanked by foreign pads 1 & 6 and exposed pad 7.
    s.nets = {
        {"F1", {"U6-1"}},
        {"SIG2", {"U6-2", "P2-1"}},
        {"SIG3", {"U6-3", "P3-1"}},
        {"SIG4", {"U6-4", "P4-1"}},
        {"SIG5", {"U6-5", "P5-1"}},
        {"F6", {"U6-6"}},
        {"GND_EP", {"U6-7"}},
    };

    const Board b = read_dsn(make_dsn(s));
    const RouterOptions opt1 = nt_opts(1);
    const RouteResult r1 = route_board(b, opt1);
    REQUIRE(r1.connections == 4);
    CHECK(r1.connections_routed == 4);
    CHECK(has_note(r1, "off-grid pad access stubs used: 4"));
    CHECK(verify_routes(b, r1, opt1).empty());
    for (int ni = 1; ni <= 4; ++ni) CHECK(copper_connected(b, r1, ni));

    const RouterOptions opt4 = nt_opts(4);
    const RouteResult r4 = route_board(b, opt4);
    CHECK(r4.connections_routed == 4);
    CHECK(r1.expansions == r4.expansions);
    CHECK(ses_string(b, r1) == ses_string(b, r4));
}

TEST_CASE("krt no-terminal: 0.4mm WLCSP perimeter ball connects while surrounded interior ball stays open",
          "[krt_no_terminal]") {
    // Models rp2350 U2 (200 um balls at 400 um pitch) and orangecrab U7 (225 um balls at 400 um pitch):
    // - A perimeter ball has >= 72-100 um solid cap overlap radially outward while clearing neighbor
    //   balls by >= 310 um.
    // - An interior ball is surrounded on all four sides at 400 um pitch and must stay open with 0 DRC.
    for (double ball_dia : {200.0, 225.0}) {
        BoardSpec s;
        s.w = 20000;
        s.h = 16000;
        s.layers = 4;
        s.width = 200;
        s.clearance = 200;
        std::ostringstream lib;
        lib << "    (image WLCSP";
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                lib << " (pin Ball " << (r * 3 + c + 1) << " " << ((c - 1) * 400) << " " << ((r - 1) * 400) << ")";
        lib << ")\n";
        lib << "    (padstack Ball (shape (circle F.Cu " << ball_dia << ")) (attach off))\n";
        s.extra_library = lib.str();

        s.comps = {
            {"WLCSP", "U2", 8000, 8000},
            {"SMD1", "P_EDGE", 15000, 6000},
            {"SMD1", "P_INT", 15000, 10000},
        };
        // Pin 2 = bottom-center perimeter ball (0, -400); Pin 5 = center interior ball (0, 0).
        s.nets = {
            {"EDGE", {"U2-2", "P_EDGE-1"}},
            {"INNER", {"U2-5", "P_INT-1"}},
            {"F1", {"U2-1"}},
            {"F3", {"U2-3"}},
            {"F4", {"U2-4"}},
            {"F6", {"U2-6"}},
            {"F7", {"U2-7"}},
            {"F8", {"U2-8"}},
            {"F9", {"U2-9"}},
        };

        const Board b = read_dsn(make_dsn(s));
        const RouterOptions opt1 = nt_opts(1);
        const RouteResult r1 = route_board(b, opt1);
        REQUIRE(r1.connections == 2);
        CHECK(r1.connections_routed == 1);
        CHECK(r1.nets[0].complete());
        CHECK_FALSE(r1.nets[1].complete());
        CHECK(copper_connected(b, r1, 0));
        CHECK_FALSE(copper_connected(b, r1, 1));
        CHECK(verify_routes(b, r1, opt1).empty());

        const RouterOptions opt4 = nt_opts(4);
        const RouteResult r4 = route_board(b, opt4);
        CHECK(ses_string(b, r1) == ses_string(b, r4));
    }
}

TEST_CASE("krt no-terminal: wide class necks down inside neckdown zone unless RuleFloor forbids it",
          "[krt_no_terminal]") {
    // Wide class PWR (width 400, clearance 200) on a board whose default class is 200/200.
    // Pad RN1-2 sits at y = 5350 between RN1-1 (edge 5050) and RN1-3 (edge 5700):
    // - At width 400 (radius 200 + clearance 210 = 410), no interior point fits (650 < 820).
    // - At necked-down width 200 (radius 100 + 210 = 310), y = 5375 fits cleanly inside the pad.
    // - When a RuleFloor sets min_width = 400 on class pwr, neck-down is forbidden and it stays open.
    auto make_board = [](bool lock_width) {
        BoardSpec s;
        s.w = 20000;
        s.h = 14000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.classes = "    (class pwr PWR (rule (width 400) (clearance 200)))\n";
        s.extra_library =
            "    (image RN4"
            " (pin OuterPad 1 0 -750)"
            " (pin InnerPad 2 0 -250)"
            " (pin InnerPad 3 0 250)"
            " (pin OuterPad 4 0 750))\n"
            "    (padstack OuterPad (shape (rect F.Cu -250 -200 250 200)) (attach off))\n"
            "    (padstack InnerPad (shape (rect F.Cu -250 -150 250 150)) (attach off))\n";
        s.comps = {
            {"RN4", "RN1", 5000, 5600},
            {"SMD1", "P_PWR", 14000, 5400},
            {"SMD1", "P_DEF", 14000, 9000},
        };
        s.nets = {
            {"PWR", {"RN1-2", "P_PWR-1"}},
            {"DEF", {"RN1-4", "P_DEF-1"}},
            {"F1", {"RN1-1"}},
            {"F3", {"RN1-3"}},
        };
        Board b = read_dsn(make_dsn(s));
        if (lock_width) REQUIRE(apply_rule_floors(b, {{RuleFloor::Target::Class, "pwr", 400.0, 200.0}}).empty());
        return b;
    };

    const RouterOptions opt = nt_opts(1);
    SECTION("without width floor, necked-down off-grid stub routes cleanly") {
        const Board b = make_board(/*lock_width=*/false);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 2);
        CHECK(r.connections_routed == 2);
        CHECK(copper_connected(b, r, 0));
        CHECK(copper_connected(b, r, 1));
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("with 400 um RuleFloor, neck-down is refused and PWR stays open with 0 violations") {
        const Board b = make_board(/*lock_width=*/true);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 2);
        CHECK(r.connections_routed == 1);
        CHECK_FALSE(r.nets[0].complete());
        CHECK(r.nets[1].complete());
        CHECK(verify_routes(b, r, opt).empty());
    }
}

TEST_CASE("krt no-terminal: short two-pin net inside enclosed pocket and normal open pad no-op control",
          "[krt_no_terminal]") {
    // 1. Open pad control: standard pads already have legal grid terminals -> zero off-grid stubs emitted.
    {
        BoardSpec s;
        s.w = 14000;
        s.h = 10000;
        s.width = 200;
        s.clearance = 200;
        s.comps = {{"SMD1", "A", 4000, 5000}, {"SMD1", "B", 10000, 5000}};
        s.nets = {{"N1", {"A-1", "B-1"}}};
        const Board b = read_dsn(make_dsn(s));
        const RouterOptions opt = nt_opts(1);
        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 1);
        CHECK_FALSE(has_note(r, "off-grid pad access stubs used"));
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(copper_connected(b, r, 0));
    }

    // 2. Enclosed pocket with mate pad inside: an off-grid pad inside a small keepout ring
    //    cannot escape 1 mm, but its mate pad sits inside the same pocket so the stub is accepted.
    {
        BoardSpec s;
        s.w = 14000;
        s.h = 10000;
        s.layers = 1;
        s.width = 200;
        s.clearance = 200;
        s.extra_library =
            "    (image TinyOff (pin TinyPad 1 0 0))\n"
            "    (padstack TinyPad (shape (rect F.Cu -40 -40 40 40)) (attach off))\n";
        // TinyOff at (5050, 5050) has zero 100 um grid vertices inside [5010..5090] x [5010..5090].
        // Mate pad SMD1 at (5600, 5000) sits inside a ring of foreign keepout walls < 1 mm away.
        s.comps = {{"TinyOff", "T1", 5050, 5050}, {"SMD1", "T2", 5600, 5000}};
        s.nets = {{"POCKET", {"T1-1", "T2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Enclose [4400..6200] x [4400..5600] with unnamed keepout walls so max excursion < 1000 um.
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(4100, 4100, 4400, 5900)});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(6200, 4100, 6500, 5900)});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(4100, 4100, 6500, 4400)});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(4100, 5600, 6500, 5900)});

        const RouterOptions opt = nt_opts(1);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 1);
        CHECK(has_note(r, "off-grid pad access stubs used: 1"));
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(copper_connected(b, r, 0));
    }
}
