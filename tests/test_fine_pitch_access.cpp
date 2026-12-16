// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Reduced synthetic fixtures for Step K2 (KRT Cause #3: fine-pitch pad access).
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

RouterOptions fp_opts(int threads = 1, double grid_um = 100.0) {
    RouterOptions o;
    o.grid_um = grid_um;
    o.threads = threads;
    o.edge_clearance_um = 300;
    o.explain_unrouted = true;
    return o;
}

std::string ses_string(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "k2c3", "k2c3.dsn");
    return os.str();
}

// Build a 4-layer (or N-layer) board with an 8-pin 0.8 mm pitch TSOP-style SMD row on F.Cu
// (300x800 um pads -> 500 um gap < 620 um pass). A F.Cu keepout runs parallel to the row with
// a 1080 um moat (540 um from each side: legal for an exact 600/300 um via needing 510 um,
// rejected by main's +2m padded via disk needing 651 um), and a long 12 mm F.Cu dead-end
// corridor (> kViaPocketMarginUm = 10 mm) so mark_boxed_via_sites() does not claim it.
// Target pads sit on B.Cu so any routed net must drop a breakout via inside the moat.
BoardSpec make_tsop_moat_board(int layers, bool block_back_with_pad = false, bool block_with_via_keepout = false) {
    BoardSpec s;
    s.w = 28000;
    s.h = 18000;
    s.layers = layers;
    s.width = 200;
    s.clearance = 200;

    std::ostringstream lib;
    lib << "    (image TSOP8";
    for (int i = 0; i < 8; ++i) lib << " (pin TPad " << (i + 1) << " " << (i * 600) << " 0)";
    lib << ")\n";
    lib << "    (padstack TPad (shape (rect F.Cu -225 -250 225 250)) (attach off))\n";
    lib << "    (image BackSMD (pin BPad 1 0 0))\n";
    lib << "    (padstack BPad (shape (circle B.Cu 500)) (attach off))\n";
    lib << "    (image BackBar (pin BBar 1 0 0))\n";
    lib << "    (padstack BBar (shape (rect B.Cu -4000 -800 4000 800)) (attach off))\n";
    s.extra_library = lib.str();

    // Pin 1 at (6000, 8770), pin 8 at (10200, 8770); 450x500 um pads at 0.6 mm pitch span y in
    // [8520, 9020]. Top F.Cu keepout blocks y >= 9080 over the TSOP pads and drops to y >= 8520
    // to the right of U1-8 (x >= 10600); bottom keepout blocks y <= 7580. At y = 8100: distance to
    // bottom keepout is 520 um (>= 510 um exact, < 581 um no_via_) and to neighbor pad corners is
    // sqrt(375^2 + 420^2) = 563 um (>= 510 um exact); at y = 8200 neighbor corners are 493 um
    // (< 510 um), so y = 8100 is the sole legal via row and requires mark_fine_pitch_via_sites().
    // The 13.9 mm dead-end corridor exceeds kViaPocketMarginUm (10 mm), isolating it from
    // mark_boxed_via_sites().
    std::ostringstream ko;
    ko << "    (keepout \"\" (polygon F.Cu 0  400 9080  27600 9080  27600 17600  400 17600))\n";
    ko << "    (keepout \"\" (polygon F.Cu 0  10600 8520  27600 8520  27600 9080  10600 9080))\n";
    ko << "    (keepout \"\" (polygon F.Cu 0  400 400  27600 400  27600 7580  400 7580))\n";
    ko << "    (keepout \"\" (polygon F.Cu 0  400 7580  5400 7580  5400 9080  400 9080))\n";
    ko << "    (keepout \"\" (polygon F.Cu 0  24500 7580  27600 7580  27600 9080  24500 9080))\n";
    if (block_with_via_keepout) {
        ko << "    (keepout \"\" (type via) (polygon F.Cu 0  5400 7400  11600 7400  11600 9200  5400 9200))\n";
    }
    s.extra_structure = ko.str();

    s.comps = {
        {"TSOP8", "U1", 6000, 8770},
        {"BackSMD", "P1", 10000, 3000},
        {"BackSMD", "P2", 14000, 3000},
    };
    if (block_back_with_pad) {
        s.comps.push_back({"BackBar", "B1", 9200, 8100});
    }
    s.nets = {
        {"SIG1", {"U1-3", "P1-1"}},
        {"SIG2", {"U1-5", "P2-1"}},
        {"F1", {"U1-1"}},
        {"F2", {"U1-2"}},
        {"F4", {"U1-4"}},
        {"F6", {"U1-6"}},
        {"F7", {"U1-7"}},
        {"F8", {"U1-8"}},
    };
    if (block_back_with_pad) {
        s.nets.push_back({"BACK_OBS", {"B1-1"}});
    }
    return s;
}

}  // namespace

TEST_CASE("fine-pitch access: 4-layer TSOP moat unlocks exact breakout vias cleanly and deterministically",
          "[fine_pitch_access]") {
    const Board b = read_dsn(make_dsn(make_tsop_moat_board(/*layers=*/4)));
    const RouterOptions opt1 = fp_opts(1);
    const RouteResult r1 = route_board(b, opt1);
    REQUIRE(r1.connections == 2);
    CHECK(r1.connections_routed == 2);
    CHECK(verify_routes(b, r1, opt1).empty());
    CHECK(copper_connected(b, r1, 0));
    CHECK(copper_connected(b, r1, 1));
    CHECK_FALSE(r1.nets[0].vias.empty());
    CHECK_FALSE(r1.nets[1].vias.empty());

    // Bit-identical determinism: 1 thread == 8 threads.
    const RouterOptions opt8 = fp_opts(8);
    const RouteResult r8 = route_board(b, opt8);
    CHECK(r8.connections_routed == 2);
    CHECK(r1.expansions == r8.expansions);
    CHECK(ses_string(b, r1) == ses_string(b, r8));
}

TEST_CASE("fine-pitch access: 2-layer board stays on padded via disk with 0 violations", "[fine_pitch_access]") {
    // mark_fine_pitch_via_sites() is restricted to nl_ >= 4 so 2-layer demos keep identical
    // behavior and do not push extra vias through a congested back layer.
    const Board b = read_dsn(make_dsn(make_tsop_moat_board(/*layers=*/2)));
    const RouterOptions opt = fp_opts(1);
    const RouteResult r = route_board(b, opt);
    REQUIRE(r.connections == 2);
    CHECK(r.connections_routed == 0);
    CHECK(verify_routes(b, r, opt).empty());
}

TEST_CASE("fine-pitch access: foreign B.Cu pad or via keepout blocks exact breakout vias with 0 violations",
          "[fine_pitch_access]") {
    SECTION("foreign B.Cu pad directly under the moat blocks breakout vias") {
        const Board b = read_dsn(make_dsn(make_tsop_moat_board(/*layers=*/4, /*block_back_with_pad=*/true)));
        const RouterOptions opt = fp_opts(1);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 2);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("via keepout covering the moat blocks breakout vias") {
        const Board b = read_dsn(make_dsn(make_tsop_moat_board(/*layers=*/4, /*block_back_with_pad=*/false,
                                                               /*block_with_via_keepout=*/true)));
        const RouterOptions opt = fp_opts(1);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 2);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
}

TEST_CASE("fine-pitch access: 0.4 mm QFN with outward blocker prioritizes 1-sided pins and escapes via moat",
          "[fine_pitch_access]") {
    // Models rp2350 U6-48..52 (0.4 mm QFN row beside decoupling cap C6 blocking outward exits of
    // alternating pins) combined with haasoscope U2's 1.095 mm thermal-pad moat (547.5 um half-width:
    // legal for an exact 600/300 um via needing 510 um, blocked by main's padded disk needing 651 um).
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;

    // 8 signal pins along top edge at 400 um pitch: x = 0, 400, ..., 2800, y = 0 (200x500 um).
    // Exposed thermal pad 1095 um below pin bottom edges (pin bottom = -250, EP top = -1345).
    // Two narrow CapBlk pads (100x300 um) sit 200 um above pins 3 (x=8800) and 5 (x=9600),
    // leaving 350 um >= 310 um lateral clearance for pins 2, 4, 6 to exit outward (+y) while
    // forcing pins 3 and 5 to be strictly 1-sided inward (-y) into the thermal-pad moat.
    std::ostringstream lib;
    lib << "    (image QFN8";
    for (int i = 0; i < 8; ++i) lib << " (pin QPin " << (i + 1) << " " << (i * 400) << " 0)";
    lib << " (pin QEP 9 1400 -2345))\n";
    lib << "    (padstack QPin (shape (rect F.Cu -100 -250 100 250)) (attach off))\n";
    lib << "    (padstack QEP (shape (rect F.Cu -1600 -1000 1600 1000)) (attach off))\n";
    lib << "    (image CapBlk (pin CPad 1 0 0))\n";
    lib << "    (padstack CPad (shape (rect F.Cu -50 -150 50 150)) (attach off))\n";
    lib << "    (image BackSMD (pin BPad 1 0 0))\n";
    lib << "    (padstack BPad (shape (circle B.Cu 500)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps = {
        {"QFN8", "U6", 8000, 10000},
        {"CapBlk", "C6A", 8800, 10600},  // blocks outward (+y) exit of U6-3 (x=8800) only
        {"CapBlk", "C6B", 9600, 10600},  // blocks outward (+y) exit of U6-5 (x=9600) only
        {"BackSMD", "T2", 6000, 15000},
        {"BackSMD", "T3", 9000, 3000},
        {"BackSMD", "T4", 10000, 15000},
        {"BackSMD", "T5", 13000, 3000},
        {"BackSMD", "T6", 14000, 15000},
    };
    s.nets = {
        {"S2", {"U6-2", "T2-1"}},
        {"S3", {"U6-3", "T3-1"}},
        {"S4", {"U6-4", "T4-1"}},
        {"S5", {"U6-5", "T5-1"}},
        {"S6", {"U6-6", "T6-1"}},
        {"F1", {"U6-1"}},
        {"F7", {"U6-7"}},
        {"F8", {"U6-8"}},
        {"GND_EP", {"U6-9"}},
        {"CAP_A", {"C6A-1"}},
        {"CAP_B", {"C6B-1"}},
    };

    const Board b = read_dsn(make_dsn(s));
    const RouterOptions opt1 = fp_opts(1);
    const RouteResult r1 = route_board(b, opt1);
    REQUIRE(r1.connections == 5);
    CHECK(r1.connections_routed == 5);
    CHECK(verify_routes(b, r1, opt1).empty());
    for (int ni = 0; ni < 5; ++ni) CHECK(copper_connected(b, r1, ni));

    const RouterOptions opt8 = fp_opts(8);
    const RouteResult r8 = route_board(b, opt8);
    CHECK(r8.connections_routed == 5);
    CHECK(r1.expansions == r8.expansions);
    CHECK(ses_string(b, r1) == ses_string(b, r8));
}

TEST_CASE("fine-pitch access: 0.4 mm WLCSP paired 1-sided balls escape via angular splay fallback",
          "[fine_pitch_access]") {
    // Models orangecrab_ext_pll U1/U2/U7 (WLCSP-20_P0.4mm, 225 um round balls, 400 um pitch,
    // 200 um track, 200 um clearance, +10 um static margin -> 410 um track pitch > 400 um ball pitch).
    // A1..A4 sit on the top row backed by foreign GND balls B1..B4: A2 and A3 are paired 1-sided
    // balls whose straight cardinal stubs collide by 10 um; a +/-5 deg angular splay separates A3's
    // tip from A2's stub while maintaining >= 20 um pad overlap and full clearance to A4.
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;

    std::ostringstream lib;
    lib << "    (image WLCSP";
    for (int c = 0; c < 4; ++c) {
        const double px = (c - 1.5) * 400.0;
        lib << " (pin Ball A" << (c + 1) << " " << px << " 400)";
        lib << " (pin Ball B" << (c + 1) << " " << px << " 0)";
        lib << " (pin Ball C" << (c + 1) << " " << px << " -400)";
    }
    lib << ")\n";
    lib << "    (padstack Ball (shape (circle F.Cu 225)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps = {
        {"WLCSP", "U7", 8000, 6000},
        {"SMD1", "P1", 3000, 10000},
        {"SMD1", "P2", 7000, 11000},
        {"SMD1", "P3", 10000, 11000},
        {"SMD1", "P4", 14000, 10000},
    };
    s.nets = {
        {"NA1", {"U7-A1", "P1-1"}},
        {"NA2", {"U7-A2", "P2-1"}},
        {"NA3", {"U7-A3", "P3-1"}},
        {"NA4", {"U7-A4", "P4-1"}},
        {"GND", {"U7-B1", "U7-B2", "U7-B3", "U7-B4", "U7-C1", "U7-C2", "U7-C3", "U7-C4"}},
    };

    const Board b = read_dsn(make_dsn(s));
    const RouterOptions opt1 = fp_opts(1);
    const RouteResult r1 = route_board(b, opt1);
    // All 4 top-row signal nets (NA1..NA4) must route completely with 0 violations.
    CHECK(verify_routes(b, r1, opt1).empty());
    for (int ni = 0; ni < 4; ++ni) CHECK(copper_connected(b, r1, ni));

    const RouterOptions opt8 = fp_opts(8);
    const RouteResult r8 = route_board(b, opt8);
    CHECK(r1.expansions == r8.expansions);
    CHECK(ses_string(b, r1) == ses_string(b, r8));
}

TEST_CASE("fine-pitch access: multi-via-class BGA deduplicates boxed and fine-pitch exact sites",
          "[fine_pitch_access]") {
    // 4x4 0.8 mm BGA (16 SMD pads) with two net classes (200 um and 240 um clearance) routing both
    // a boxed interior ball (1,1) and an outer-ring ball (0,1). Exercises multiple ViaSpecs in
    // mark_fine_pitch_via_sites(), set_difference against boxed_via_cells_, and ViaClass splitting.
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;

    std::ostringstream lib;
    lib << "    (image BGA4";
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            const double px = (c - 1.5) * 800.0;
            const double py = (r - 1.5) * 800.0;
            lib << " (pin BPad " << (r * 4 + c + 1) << " " << px << " " << py << ")";
        }
    lib << ")\n";
    lib << "    (padstack BPad (shape (circle F.Cu 400)) (attach off))\n";
    lib << "    (image BackSMD (pin BackP 1 0 0))\n";
    lib << "    (padstack BackP (shape (circle B.Cu 500)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps = {
        {"BGA4", "U1", 8000, 9000},
        {"BackSMD", "T1", 18000, 6000},
        {"BackSMD", "T2", 18000, 12000},
    };
    s.nets = {
        {"INNER", {"U1-6", "T1-1"}},   // interior ball (r=1, c=1) -> boxed_via_cells_
        {"OUTER", {"U1-2", "T2-1"}},   // outer-ring ball (r=0, c=1) -> fine_pitch_via_cells_
    };
    int f = 0;
    for (int p = 1; p <= 16; ++p) {
        if (p == 2 || p == 6) continue;
        s.nets.push_back({"F" + std::to_string(++f), {"U1-" + std::to_string(p)}});
    }
    s.classes = "    (class wide_clr OUTER (rule (width 200) (clearance 240)))\n";

    const Board b = read_dsn(make_dsn(s));
    const RouterOptions opt1 = fp_opts(1);
    const RouteResult r1 = route_board(b, opt1);
    REQUIRE(r1.connections == 2);
    CHECK(r1.connections_routed == 2);
    CHECK(verify_routes(b, r1, opt1).empty());
    CHECK(copper_connected(b, r1, 0));
    CHECK(copper_connected(b, r1, 1));
}

TEST_CASE("fine-pitch access: impossible 0.5 mm BGA and tight 0.4 mm single-sided row stay DRC-clean",
          "[fine_pitch_access]") {
    SECTION("0.5 mm BGA interior ball cannot fit 600/300 um via -> stays open with 0 violations") {
        BoardSpec s;
        s.w = 20000;
        s.h = 16000;
        s.layers = 4;
        s.width = 200;
        s.clearance = 200;

        std::ostringstream lib;
        lib << "    (image BGA50";
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                const double px = (c - 1.5) * 500.0;
                const double py = (r - 1.5) * 500.0;
                lib << " (pin P50 " << (r * 4 + c + 1) << " " << px << " " << py << ")";
            }
        lib << ")\n";
        lib << "    (padstack P50 (shape (circle F.Cu 300)) (attach off))\n";
        s.extra_library = lib.str();

        s.comps = {{"BGA50", "U3", 8000, 8000}, {"SMD1", "P1", 16000, 8000}};
        s.nets = {{"SIG", {"U3-6", "P1-1"}}};
        int f = 0;
        for (int p = 1; p <= 16; ++p)
            if (p != 6) s.nets.push_back({"F" + std::to_string(++f), {"U3-" + std::to_string(p)}});

        const Board b = read_dsn(make_dsn(s));
        const RouterOptions opt = fp_opts(1);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }

    SECTION("6-pin 0.4 mm single-sided row blocked inward emits zero illegal stubs") {
        BoardSpec s;
        s.w = 22000;
        s.h = 14000;
        s.layers = 4;
        s.width = 200;
        s.clearance = 200;

        std::ostringstream lib;
        lib << "    (image Row6";
        for (int i = 0; i < 6; ++i) lib << " (pin QPin " << (i + 1) << " " << (i * 400) << " 0)";
        lib << " (pin Wall 7 1000 -500))\n";
        lib << "    (padstack QPin (shape (rect F.Cu -100 -250 100 250)) (attach off))\n";
        lib << "    (padstack Wall (shape (rect F.Cu -1500 -200 1500 200)) (attach off))\n";
        s.extra_library = lib.str();

        s.comps = {{"Row6", "U4", 8000, 6000}};
        for (int i = 0; i < 6; ++i) {
            const std::string tp = "P" + std::to_string(i + 1);
            s.comps.push_back({"SMD1", tp, 4000.0 + i * 2400.0, 11500.0});
            s.nets.push_back({"N" + std::to_string(i + 1), {"U4-" + std::to_string(i + 1), tp + "-1"}});
        }
        s.nets.push_back({"WALL", {"U4-7"}});

        const Board b = read_dsn(make_dsn(s));
        const RouterOptions opt = fp_opts(1);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 6);
        CHECK(r.connections_routed >= 3);
        CHECK(r.connections_routed < 6);
        CHECK(verify_routes(b, r, opt).empty());
        for (int ni = 0; ni < 6; ++ni)
            if (r.nets[static_cast<std::size_t>(ni)].complete()) CHECK(copper_connected(b, r, ni));
    }
}

TEST_CASE("fine-pitch access: coarse 1.27 mm pitch and long >1.3 mm pads stay on padded via disk",
          "[fine_pitch_access]") {
    // Mirrors video's BUSPCI (1.27 mm pitch, 1016x6000 um) / SOIC (1.27 mm pitch) and PQFP-160
    // (0.65 mm pitch, 300x1475 um leads): even on 4 layers, mark_fine_pitch_via_sites() excludes
    // pads with center pitch > 850 um or pad length > 1300 um so open-lead packages stay on
    // main's padded via disk.
    auto run_excluded = [](double pitch, double pad_w, double pad_h) {
        BoardSpec s;
        s.w = 28000;
        s.h = 18000;
        s.layers = 4;
        s.width = 200;
        s.clearance = 200;

        std::ostringstream lib;
        lib << "    (image Row8";
        for (int i = 0; i < 8; ++i) lib << " (pin LPad " << (i + 1) << " " << (i * pitch) << " 0)";
        lib << ")\n";
        lib << "    (padstack LPad (shape (rect F.Cu " << (-pad_w * 0.5) << " " << (-pad_h * 0.5) << " "
            << (pad_w * 0.5) << " " << (pad_h * 0.5) << ")) (attach off))\n";
        lib << "    (image BackSMD (pin BPad 1 0 0))\n";
        lib << "    (padstack BPad (shape (circle B.Cu 500)) (attach off))\n";
        s.extra_library = lib.str();

        // Bottom edge of pads at y = 8520, bottom keepout at y <= 7580 (520 um from y = 8100:
        // legal exact via, blocked by no_via_ on main's padded disk); top keepout 60 um above
        // pad top edge; dead-end channel extends rightward to x = 24500 (> 10 mm pocket margin).
        const double yc = 8520.0 + pad_h * 0.5;
        const double ytop = 8520.0 + pad_h + 60.0;
        const double xend = 6000.0 + 7.0 * pitch + pad_w * 0.5 + 200.0;
        std::ostringstream ko;
        ko << "    (keepout \"\" (polygon F.Cu 0  400 " << ytop << "  27600 " << ytop << "  27600 17600  400 17600))\n";
        ko << "    (keepout \"\" (polygon F.Cu 0  " << xend << " 8520  27600 8520  27600 " << ytop << "  " << xend
           << " " << ytop << "))\n";
        ko << "    (keepout \"\" (polygon F.Cu 0  400 400  27600 400  27600 7580  400 7580))\n";
        ko << "    (keepout \"\" (polygon F.Cu 0  400 7580  5400 7580  5400 " << ytop << "  400 " << ytop << "))\n";
        ko << "    (keepout \"\" (polygon F.Cu 0  24500 7580  27600 7580  27600 " << ytop << "  24500 " << ytop
           << "))\n";
        s.extra_structure = ko.str();

        s.comps = {{"Row8", "U1", 6000, yc}, {"BackSMD", "P1", 10000, 3000}};
        s.nets = {{"SIG1", {"U1-3", "P1-1"}}};
        for (int p = 1; p <= 8; ++p)
            if (p != 3) s.nets.push_back({"F" + std::to_string(p), {"U1-" + std::to_string(p)}});

        const Board b = read_dsn(make_dsn(s));
        const RouterOptions opt = fp_opts(1);
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    };

    SECTION("long 1475 um gull-wing leads at 0.65 mm pitch stay excluded") { run_excluded(650.0, 450.0, 1475.0); }
    SECTION("coarse 1.27 mm center pitch with 850 um pads stays excluded") { run_excluded(1270.0, 850.0, 200.0); }
}

TEST_CASE("fine-pitch access: escape-planned 0.5 mm hollow QFP keeps dedicated fanout corridors",
          "[fine_pitch_access]") {
    // 4-layer 32-pin 0.5 mm hollow QFP (8 pins per side, 300x1000 um pads -> 200 um gap == w_def):
    // escape_planner emits ordered escape vias (e.dia > 0), and mark_fine_pitch_via_sites() skips
    // the escape-planned footprint so ad-hoc exact-static vias do not disrupt its fanout.
    BoardSpec s;
    s.w = 24000;
    s.h = 24000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 150;

    std::ostringstream lib;
    lib << "    (image QFP32";
    int pin = 1;
    const double ring = 3500.0;
    for (int i = 0; i < 8; ++i) lib << " (pin VPad " << pin++ << " " << ((i - 3.5) * 500.0) << " " << (-ring) << ")";
    for (int i = 0; i < 8; ++i) lib << " (pin HPad " << pin++ << " " << ring << " " << ((i - 3.5) * 500.0) << ")";
    for (int i = 0; i < 8; ++i) lib << " (pin VPad " << pin++ << " " << ((3.5 - i) * 500.0) << " " << ring << ")";
    for (int i = 0; i < 8; ++i) lib << " (pin HPad " << pin++ << " " << (-ring) << " " << ((3.5 - i) * 500.0) << ")";
    lib << ")\n";
    lib << "    (padstack VPad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n";
    lib << "    (padstack HPad (shape (rect F.Cu -500 -150 500 150)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps = {{"QFP32", "U10", 12000, 12000}};
    for (int i = 1; i <= 8; ++i) {
        const std::string tp = "P" + std::to_string(i);
        s.comps.push_back({"SMD1", tp, 4000.0 + (i - 1) * 2200.0, 2000.0});
        s.nets.push_back({"N" + std::to_string(i), {"U10-" + std::to_string(i), tp + "-1"}});
    }
    for (int i = 9; i <= 32; ++i) s.nets.push_back({"F" + std::to_string(i), {"U10-" + std::to_string(i)}});

    const Board b = read_dsn(make_dsn(s));
    RouterOptions opt = fp_opts(1);
    opt.escape_planner = true;
    const RouteResult r = route_board(b, opt);
    REQUIRE(r.connections == 8);
    CHECK(r.connections_routed == 8);
    CHECK(verify_routes(b, r, opt).empty());
    for (int ni = 0; ni < 8; ++ni) CHECK(copper_connected(b, r, ni));
}
