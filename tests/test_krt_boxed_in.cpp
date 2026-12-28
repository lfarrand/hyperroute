// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Reduced synthetic fixtures for Step K2 (KRT Cause #1: boxed-in pad access).
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <sstream>
#include <string>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using namespace krtest;

namespace {

// Build a synthetic 4-layer BGA board with an NxN array of circular SMD pads on F.Cu
// (pitch_um center-to-center, pad_dia_um diameter) centered at (bx, by), plus breakout
// SMD pads outside the BGA so selected interior balls must escape via inner layers.
BoardSpec make_bga_board(int n, double pitch_um, double pad_dia_um, const std::vector<std::pair<int, int>>& routed_balls,
                         const std::string& extra_structure = "", const std::string& extra_comps = "",
                         const std::string& extra_nets = "") {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;
    s.extra_structure = extra_structure;

    std::ostringstream lib;
    lib << "    (image BGA";
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c) {
            const double px = (c - (n - 1) * 0.5) * pitch_um;
            const double py = (r - (n - 1) * 0.5) * pitch_um;
            lib << " (pin BGAPad " << (r * n + c + 1) << " " << px << " " << py << ")";
        }
    }
    lib << ")\n";
    lib << "    (padstack BGAPad (shape (circle F.Cu " << pad_dia_um << ")) (attach off))\n";
    lib << "    (image BackPad (pin BackCircle 1 0 0))\n";
    lib << "    (padstack BackCircle (shape (circle B.Cu 400)) (attach off))\n";
    lib << "    (image PinTH (pin THPad 1 0 0))\n";
    lib << "    (padstack THPad (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) (shape (circle In2.Cu 600)) "
           "(shape (circle B.Cu 600)) (attach off))\n";
    s.extra_library = lib.str();

    const double bx = 8000.0, by = 8000.0;
    s.comps.push_back({"BGA", "U1", bx, by});
    // Place external breakout pads on the right side for each routed interior ball.
    std::vector<std::vector<int>> ball_net(n, std::vector<int>(n, -1));
    for (std::size_t i = 0; i < routed_balls.size(); ++i) {
        const auto [r, c] = routed_balls[i];
        ball_net[r][c] = static_cast<int>(i);
        const std::string tp = "P" + std::to_string(i + 1);
        s.comps.push_back({"SMD1", tp, 18000.0, 3000.0 + static_cast<double>(i) * 2400.0});
        s.nets.push_back({"SIG" + std::to_string(i + 1), {"U1-" + std::to_string(r * n + c + 1), tp + "-1"}});
    }
    // Give every other ball its own distinct foreign net (paired with a distant pad so it is
    // a real foreign pad obstacle on F.Cu, matching a populated BGA).
    int fidx = 0;
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c) {
            if (ball_net[r][c] >= 0) continue;
            s.nets.push_back({"F" + std::to_string(++fidx), {"U1-" + std::to_string(r * n + c + 1)}});
        }
    }
    if (!extra_comps.empty()) {
        // Parse minimal extra component spec: "IMAGE REF X Y"
        std::istringstream iss(extra_comps);
        std::string img, ref;
        double x = 0, y = 0;
        while (iss >> img >> ref >> x >> y) s.comps.push_back({img, ref, x, y});
    }
    if (!extra_nets.empty()) {
        std::istringstream iss(extra_nets);
        std::string name, pin;
        while (iss >> name >> pin) s.nets.push_back({name, {pin}});
    }
    return s;
}

RouterOptions bga_opts(int threads = 1) {
    RouterOptions o;
    o.grid_um = 100;
    o.threads = threads;
    o.explain_unrouted = true;
    return o;
}

std::string ses_string(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "k2", "k2.dsn");
    return os.str();
}

}  // namespace

TEST_CASE("krt boxed-in: 0.8mm 400um BGA interior ball escapes via exact static via check", "[krt_boxed_in]") {
    // 3x3 0.8mm pitch BGA with 400um pads (matches ulx3s U1, haasoscope U3, orangecrab U4).
    // F.Cu gap between balls is 400um < 200 + 2*210 = 620um (boxed in on F.Cu), but a 600/300um
    // via at the center ball (8000, 8000) clears every cardinal neighbor pad edge by 600um >= 510um.
    Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}})));
    const RouterOptions opt1 = bga_opts(1);
    RouteResult r1 = route_board(b, opt1);
    CHECK(r1.connections == 1);
    CHECK(r1.connections_routed == 1);
    CHECK(verify_routes(b, r1, opt1).empty());
    CHECK(krtest::copper_connected(b, r1, 0));

    // Deterministic across thread counts.
    const RouterOptions opt4 = bga_opts(4);
    RouteResult r4 = route_board(b, opt4);
    CHECK(ses_string(b, r1) == ses_string(b, r4));
}

TEST_CASE("krt boxed-in: 0.8mm 350um BGA routes cardinally adjacent interior balls", "[krt_boxed_in]") {
    // 5x5 0.8mm pitch BGA with 350um pads (matches glasgow_revC U30): center ball (2,2) and
    // cardinal neighbor (2,3) have 625um center clearance and 525um >= 510um at +/-100um stagger,
    // so both adjacent interior balls escape cleanly on a 100um grid with zero DRC violations.
    Board b = read_dsn(make_dsn(make_bga_board(5, 800.0, 350.0, {{2, 2}, {2, 3}, {1, 2}})));
    const RouterOptions opt = bga_opts(2);
    RouteResult r = route_board(b, opt);
    CHECK(r.connections == 3);
    CHECK(r.connections_routed == 3);
    CHECK(verify_routes(b, r, opt).empty());
    for (int ni = 0; ni < 3; ++ni) CHECK(krtest::copper_connected(b, r, ni));
}

TEST_CASE("krt boxed-in: blocked control at 0.65mm and 0.50mm BGA pitch stays open with 0 violations", "[krt_boxed_in]") {
    // 0.65mm pitch 350um pad (haasoscope U1): center-to-neighbor-edge = 475um < 510um.
    // 0.50mm pitch 230um pad (orangecrab U3): center-to-neighbor-edge = 385um < 510um.
    for (const auto& [pitch, dia] : std::vector<std::pair<double, double>>{{650.0, 350.0}, {500.0, 230.0}}) {
        Board b = read_dsn(make_dsn(make_bga_board(3, pitch, dia, {{1, 1}})));
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections == 1);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
}

TEST_CASE("krt boxed-in: blocked controls for B.Cu pad, via keepout, mask keepout, and TH pad under BGA ball",
          "[krt_boxed_in]") {
    SECTION("foreign B.Cu pad directly under interior BGA ball") {
        Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}}, "", "BackPad B1 8000 8000", "BACK B1-1")));
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("via keepout covering interior BGA ball") {
        const std::string vko = "    (via_keepout \"vko\" (polygon signal 0  7600 7600  8400 7600  8400 8400  7600 8400))\n";
        Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}}, vko)));
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("foreign solder-mask keepout encroaching on interior BGA ball via") {
        Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}})));
        Keepout mk;
        mk.kind = Keepout::Kind::Mask;
        mk.layer = 0;
        mk.name = "mask_block";
        mk.clearance = 0.0;
        mk.via_clearance = 250.0;
        mk.shape = Shape::circle({8450.0, 8000.0}, 100.0);
        b.keepouts.push_back(mk);
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("same-net through-hole pad at interior ball forbids drilling another via into it") {
        Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}}, "", "PinTH TH1 8000 8000", "OTHERTH TH1-1")));
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("existing fixed via drill and board edge forbid interior ball via") {
        Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}})));
        b.fixed_vias.push_back({-1, 0, {8100.0, 8000.0}});
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("general keepout covering interior BGA ball forbids via") {
        const std::string ko = "    (keepout \"ko\" (polygon signal 0  7600 7600  8400 7600  8400 8400  7600 8400))\n";
        Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}}, ko)));
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("same-net solder-mask keepout and inner-layer wire keepout permit interior BGA ball via") {
        const std::string wko = "    (wire_keepout \"wko\" (polygon In1.Cu 0  7600 7600  8400 7600  8400 8400  7600 8400))\n";
        Board b = read_dsn(make_dsn(make_bga_board(3, 800.0, 400.0, {{1, 1}}, wko)));
        Keepout mk;
        mk.kind = Keepout::Kind::Mask;
        mk.layer = 0;
        mk.name = "mask_own";
        mk.allowed_net = 0;  // SIG1
        mk.clearance = 0.0;
        mk.via_clearance = 250.0;
        mk.shape = Shape::circle({8000.0, 8000.0}, 200.0);
        b.keepouts.push_back(mk);
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 1);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }
    SECTION("interior BGA ball too close to board edge forbids via") {
        BoardSpec s = make_bga_board(3, 800.0, 400.0, {{1, 1}});
        // Left edge at x=7350um: ball center (8000,8000) clears track edge rule (650 >= 610um) so
        // terminals exist, but fails via edge rule (650 < 300 + 510 = 810um).
        Board b = read_dsn(make_dsn(s));
        b.boundaries = {{{{7350, 0}, {24000, 0}, {24000, 16000}, {7350, 16000}}}};
        const RouterOptions opt = bga_opts(1);
        RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 0);
        CHECK(verify_routes(b, r, opt).empty());
    }
}

TEST_CASE("krt boxed-in: open SMD pad beside foreign pads does not unlock exact via-in-pad", "[krt_boxed_in]") {
    // Three 400um circular F.Cu pads in a horizontal row at 800um spacing, open above and below.
    // The middle pad U1-2 at (8000,8000) escapes on F.Cu vertically, so it stays on the standard
    // padded via disk (not ExactStatic) and places its via outside (8000,8000) rather than on-pad.
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;
    s.extra_library =
        "    (image Row3 (pin P400 1 -800 0) (pin P400 2 0 0) (pin P400 3 800 0))\n"
        "    (padstack P400 (shape (circle F.Cu 400)) (attach off))\n"
        "    (image BackSMD (pin BPad 1 0 0))\n"
        "    (padstack BPad (shape (circle B.Cu 600)) (attach off))\n";
    s.comps = {{"Row3", "U1", 8000, 8000}, {"BackSMD", "P1", 16000, 8000}};
    s.nets = {{"SIG1", {"U1-2", "P1-1"}}, {"F1", {"U1-1"}}, {"F2", {"U1-3"}}};
    Board b = read_dsn(make_dsn(s));
    const RouterOptions opt = bga_opts(1);
    RouteResult r = route_board(b, opt);
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
    // Must not drop a via on top of U1-2 at (8000, 8000), since U1-2 is not boxed in on F.Cu.
    REQUIRE_FALSE(r.nets[0].vias.empty());
    for (const auto& v : r.nets[0].vias) CHECK(norm(v.pos - Vec2{8000, 8000}) > 150.0);
    CHECK(std::none_of(r.notes.begin(), r.notes.end(),
                       [](const std::string& n) { return n.find("off-grid pad access stubs used:") != std::string::npos; }));
}

namespace {

// Build a synthetic 4-layer board with a two-row 0.5mm-pitch UDFN-like footprint whose pad
// centres sit at x = ...50um, y = 8050 +/- 575um (matching glasgow_revC D20-D23 rounded-rect pads):
// inner rounded corners admit grid terminals into the sealed pocket between the two rows, while
// both adjacent 100um grid lines miss static clearance by <1um along the straight sides.
BoardSpec make_udfn_board(double pad_w_um, bool whole_net_in_pocket = false) {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;

    // 2 rows x 5 vertical rounded-rect pads (width pad_w_um, height 500.532um, corner radius 70.266um)
    // at 500um x-pitch and 1150um row spacing (y = +/-575um around 8050um).
    std::ostringstream lib;
    lib << "    (image UDFN";
    for (int col = 0; col < 5; ++col) {
        const double px = (col - 2) * 500.0;
        lib << " (pin UPad " << (col + 1) << " " << px << " -575)";
        lib << " (pin UPad " << (col + 6) << " " << px << " 575)";
    }
    lib << ")\n";
    const double hw = pad_w_um * 0.5;
    const double r = std::min(70.266, hw * 0.5);
    const double ix = hw - r, iy = 250.266 - r;
    lib << "    (padstack UPad (shape (polygon F.Cu 0";
    // 4 quarter-circle rounded corners (5 points per corner).
    constexpr double kPi = 3.14159265358979323846;
    const double cx[4] = {ix, -ix, -ix, ix};
    const double cy[4] = {iy, iy, -iy, -iy};
    for (int c = 0; c < 4; ++c) {
        for (int s_i = 0; s_i <= 4; ++s_i) {
            const double a = (c * 0.5 + s_i * 0.125) * kPi;
            lib << " " << (cx[c] + r * std::cos(a)) << " " << (cy[c] + r * std::sin(a));
        }
    }
    lib << ")) (attach off))\n";
    s.extra_library = lib.str();

    s.comps.push_back({"UDFN", "D1", 9050.0, 8050.0});
    // Anchor the 100um grid at 0 mod 100um using breakout pads at integer multiples of 1000um.
    for (int i = 0; i < 6; ++i)
        s.comps.push_back({"SMD1", "P" + std::to_string(i + 1), 16000.0, 2000.0 + i * 2000.0});

    if (whole_net_in_pocket) {
        // Two opposite interior pins (pin 3 & pin 8) joined only to each other inside the pocket.
        s.nets.push_back({"LOCAL", {"D1-3", "D1-8"}});
        for (int p : {1, 2, 4, 5, 6, 7, 9, 10})
            s.nets.push_back({"F" + std::to_string(p), {"D1-" + std::to_string(p)}});
        // Keep the grid anchored to 0 mod 100um with independent open nets on P1..P6.
        s.nets.push_back({"ANCHOR1", {"P1-1", "P2-1"}});
        s.nets.push_back({"ANCHOR2", {"P3-1", "P4-1"}});
        s.nets.push_back({"ANCHOR3", {"P5-1", "P6-1"}});
        return s;
    }

    // Route three adjacent interior top-row pins (D1-7, D1-8, D1-9) to breakout pads, with D1-8
    // also sharing its net with opposite bottom-row pin D1-3 (mirroring glasgow D22-5/D22-10 GND).
    s.nets.push_back({"N_LEFT", {"D1-7", "P1-1"}});
    s.nets.push_back({"N_MID", {"D1-8", "D1-3", "P2-1"}});
    s.nets.push_back({"N_RIGHT", {"D1-9", "P3-1"}});
    // Remaining UDFN pins as foreign obstacles, plus an independent anchor net on P4..P6 so 0 mod 100 wins.
    for (int p : {1, 2, 4, 5, 6, 10})
        s.nets.push_back({"F" + std::to_string(p), {"D1-" + std::to_string(p)}});
    s.nets.push_back({"ANCHOR1", {"P4-1", "P5-1", "P6-1"}});
    return s;
}

}  // namespace

TEST_CASE("krt boxed-in: off-grid 0.5mm UDFN interior pads escape cleanly via straight exit stubs", "[krt_boxed_in]") {
    // 280.532um wide rounded-rect pads at 500um pitch centered at x=...50um (matches glasgow D20-D23):
    // - Nearest 100um grid lines along straight sides are 450 - 140.266 = 309.734um < 310um (boxed-in!).
    // - Pad centerline is 500 - 140.266 = 359.734um >= 310um (legal off-grid exit channel).
    Board b = read_dsn(make_dsn(make_udfn_board(280.532)));
    const RouterOptions opt1 = bga_opts(1);
    RouteResult r1 = route_board(b, opt1);
    CHECK(r1.connections == 6);
    CHECK(r1.connections_routed == 6);
    CHECK(std::any_of(r1.notes.begin(), r1.notes.end(),
                      [](const std::string& n) { return n.find("off-grid pad access stubs used:") != std::string::npos; }));
    CHECK(verify_routes(b, r1, opt1).empty());
    for (std::size_t ni = 0; ni < r1.nets.size(); ++ni)
        if (r1.nets[ni].complete()) CHECK(krtest::copper_connected(b, r1, static_cast<int>(ni)));

    // Deterministic across thread counts.
    const RouterOptions opt4 = bga_opts(4);
    RouteResult r4 = route_board(b, opt4);
    CHECK(ses_string(b, r1) == ses_string(b, r4));
}

TEST_CASE("krt boxed-in: off-grid UDFN blocked control where gap fails clearance stays open with 0 violations",
          "[krt_boxed_in]") {
    // 400um wide pads at 500um pitch: even on the pad centerline, distance to neighbor pad is
    // 500 - 200 = 300um < 310um (physically impossible under 200um track + 200um clearance + 10um margin).
    Board b = read_dsn(make_dsn(make_udfn_board(400.0)));
    const RouterOptions opt = bga_opts(1);
    RouteResult r = route_board(b, opt);
    // Only the open ANCHOR1 net (2 connections) and the in-pocket D1-8 <-> D1-3 edge (1 connection)
    // can route; none of the three breakout connections from D1-7, D1-8, D1-9 may escape.
    CHECK(r.connections_routed <= 3);
    CHECK(std::none_of(r.notes.begin(), r.notes.end(),
                       [](const std::string& n) { return n.find("off-grid pad access stubs used:") != std::string::npos; }));
    CHECK(verify_routes(b, r, opt).empty());
}

TEST_CASE("krt boxed-in: multi-ball same-net BGA cluster and depleted-moat neighbor both escape", "[krt_boxed_in]") {
    // 5x5 0.8mm 400um BGA with:
    // - A 3-ball same-net interior cluster at (1,2), (2,2), (3,2) spanning 1.6mm (models haasoscope U3 GND
    //   and ulx3s U1 power/GND islands whose sealed pocket exceeds 1.0mm).
    // - An empty depleted ball slot at (2,1) beside interior signal ball (1,1) (models ulx3s U1
    //   CABGA381 depleted inner ring where the sealed pocket extends into an empty ball moat).
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 200;

    std::ostringstream lib;
    lib << "    (image BGADepleted";
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 5; ++c) {
            if (r == 2 && c == 1) continue;  // depleted empty ball slot inside the BGA
            const double px = (c - 2.0) * 800.0;
            const double py = (r - 2.0) * 800.0;
            lib << " (pin BGAPad " << (r * 5 + c + 1) << " " << px << " " << py << ")";
        }
    }
    lib << ")\n";
    lib << "    (padstack BGAPad (shape (circle F.Cu 400)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps = {{"BGADepleted", "U1", 8000, 8000}, {"SMD1", "P1", 18000, 5000}, {"SMD1", "P2", 18000, 11000}};
    // 3-ball same-net cluster (pins 8, 13, 18 -> (1,2), (2,2), (3,2)) + breakout P1.
    s.nets.push_back({"GND", {"U1-8", "U1-13", "U1-18", "P1-1"}});
    // Interior ball (1,1) (pin 7) bordering the empty slot (2,1) + breakout P2.
    s.nets.push_back({"MOAT_SIG", {"U1-7", "P2-1"}});
    int fidx = 0;
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 5; ++c) {
            if ((r == 2 && c == 1) || (c == 2 && r >= 1 && r <= 3) || (r == 1 && c == 1)) continue;
            s.nets.push_back({"F" + std::to_string(++fidx), {"U1-" + std::to_string(r * 5 + c + 1)}});
        }
    }

    Board b = read_dsn(make_dsn(s));
    const RouterOptions opt1 = bga_opts(1);
    RouteResult r1 = route_board(b, opt1);
    CHECK(r1.connections == 4);
    CHECK(r1.connections_routed == 4);
    CHECK(verify_routes(b, r1, opt1).empty());
    CHECK(krtest::copper_connected(b, r1, 0));
    CHECK(krtest::copper_connected(b, r1, 1));

    const RouterOptions opt4 = bga_opts(4);
    RouteResult r4 = route_board(b, opt4);
    CHECK(ses_string(b, r1) == ses_string(b, r4));
}

TEST_CASE("krt boxed-in: BGA ball with ample main-legal via sites stays on standard via path", "[krt_boxed_in]") {
    // 3x3 0.8mm 400um BGA with 450/250um vias (models fb_t2q U1): main's padded via disk already
    // permits >= 5 grid cells inside the center ball pocket, so boxed-via unlocking leaves it alone
    // and routes cleanly via standard sites.
    BoardSpec s = make_bga_board(3, 800.0, 400.0, {{1, 1}});
    Board b = read_dsn(make_dsn(s));
    REQUIRE_FALSE(b.vias.empty());
    b.vias[0].diameter = 450.0;
    b.vias[0].drill = 250.0;
    const RouterOptions opt = bga_opts(1);
    RouteResult r = route_board(b, opt);
    CHECK(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
}

TEST_CASE("krt boxed-in: two-pin net wholly inside pocket needs no external escape stub", "[krt_boxed_in]") {
    Board b = read_dsn(make_dsn(make_udfn_board(280.532, /*whole_net_in_pocket=*/true)));
    const RouterOptions opt = bga_opts(1);
    RouteResult r = route_board(b, opt);
    CHECK(r.connections == 4);
    CHECK(r.connections_routed == 4);
    CHECK(std::none_of(r.notes.begin(), r.notes.end(),
                       [](const std::string& n) { return n.find("off-grid pad access stubs used:") != std::string::npos; }));
    CHECK(verify_routes(b, r, opt).empty());
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
        if (r.nets[ni].complete()) CHECK(krtest::copper_connected(b, r, static_cast<int>(ni)));
}

TEST_CASE("krt boxed-in: congested dual-BGA negotiation stays clean and deterministic with boxed heuristic",
          "[krt_boxed_in]") {
    // 5x5 0.8mm 400um BGA with 5 contending interior balls routed across a narrow inner-layer
    // bottleneck so negotiation runs penalized passes (pres_ > 0) with unlocked boxed via sites.
    // Verifies both default lazy triggers and an explicit low trigger that exercises Stage-1 and
    // Stage-2 backward heuristics during penalized negotiation, with 0 violations and 1t == 4t.
    const std::string neck =
        "    (keepout \"wall_top\" (polygon In1.Cu 0  12000 0  13000 0  13000 7200  12000 7200))\n"
        "    (keepout \"wall_bot\" (polygon In1.Cu 0  12000 8800  13000 8800  13000 16000  12000 16000))\n"
        "    (keepout \"wall_f_top\" (polygon F.Cu 0  12000 0  13000 0  13000 7200  12000 7200))\n"
        "    (keepout \"wall_f_bot\" (polygon F.Cu 0  12000 8800  13000 8800  13000 16000  12000 16000))\n"
        "    (keepout \"wall_b_top\" (polygon B.Cu 0  12000 0  13000 0  13000 7200  12000 7200))\n"
        "    (keepout \"wall_b_bot\" (polygon B.Cu 0  12000 8800  13000 8800  13000 16000  12000 16000))\n"
        "    (keepout \"wall_i2_top\" (polygon In2.Cu 0  12000 0  13000 0  13000 7200  12000 7200))\n"
        "    (keepout \"wall_i2_bot\" (polygon In2.Cu 0  12000 8800  13000 8800  13000 16000  12000 16000))\n";
    Board b = read_dsn(make_dsn(make_bga_board(5, 800.0, 400.0, {{1, 1}, {1, 3}, {2, 2}, {3, 1}, {3, 3}}, neck)));
    {
        const RouterOptions opt1 = bga_opts(1);
        const RouteResult r1 = route_board(b, opt1);
        CHECK(r1.connections == 5);
        CHECK(r1.connections_routed == 5);
        CHECK(r1.iterations >= 2);
        CHECK(verify_routes(b, r1, opt1).empty());
        for (int ni = 0; ni < 5; ++ni) CHECK(krtest::copper_connected(b, r1, ni));

        const RouterOptions opt4 = bga_opts(4);
        const RouteResult r4 = route_board(b, opt4);
        CHECK(ses_string(b, r1) == ses_string(b, r4));
    }
    {
        RouterOptions opt1 = bga_opts(1);
        opt1.heuristic_trigger = 128;
        opt1.heuristic_stage2_trigger = 256;
        const RouteResult r1 = route_board(b, opt1);
        CHECK(r1.connections == 5);
        CHECK(r1.connections_routed == 5);
        CHECK(verify_routes(b, r1, opt1).empty());
        for (int ni = 0; ni < 5; ++ni) CHECK(krtest::copper_connected(b, r1, ni));

        RouterOptions opt4 = opt1;
        opt4.threads = 4;
        const RouteResult r4 = route_board(b, opt4);
        CHECK(ses_string(b, r1) == ses_string(b, r4));
    }
}
