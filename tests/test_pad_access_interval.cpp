// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Step R4 (docs/GRIDLESS_ROUTING_RESEARCH.md): off-grid pad access must solve
// the legal pad-contact interval along an approach rather than relying only on
// eight discrete sample distances.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <string>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

RouterOptions base_opts(double grid_um = 100.0) {
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = grid_um;
    return o;
}

bool has_note(const RouteResult& r, const std::string& text) {
    return std::any_of(r.notes.begin(), r.notes.end(),
                       [&](const std::string& n) { return n.find(text) != std::string::npos; });
}

std::string session_str(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "pad_access.ses", "pad_access.dsn");
    return os.str();
}

// Single-net board with an SMD polygon pad at (5000, 5000) and a destination pad at (15000, 5000).
// With grid_um = 100, grid points lie at multiples of 100 um (5600, 5700, ...).
// Track width = 200 (radius 100), clearance = 200, margin = 10, resolution um 10 (inset = 10).
// Mask keepout with clearance 50 (+10 margin) requires track centre >= 160 um from the mask.
Board between_samples_board(double pad_right, double mask_right, bool add_blocker) {
    BoardSpec s;
    s.width = 200;
    s.clearance = 200;
    s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
    s.nets = {{"SIG", {"U1-1", "U2-1"}}};
    Board b = read_dsn(make_dsn(s));
    b.pads[0].copper[0].shape = Shape::rect(4320, 4500, pad_right, 5500);
    b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, mask_right, 7000), 50, -1, "U1 mask"});
    if (add_blocker) {
        // Obstacle closing the narrow legal contact window while leaving grid cell (5700, 5000) legal.
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(mask_right, 4400, mask_right + 10, 5600), 50, -1,
                              "U1 interval blocker"});
    }
    return b;
}

}  // namespace

TEST_CASE("pad access: legal contact strictly between two discrete samples connects and blocked control is refused",
          "[pad_access][router]") {
    // At grid_um = 100, the 8 discrete samples from grid x = 5700 moving left (-x) land at
    // delta = 12.5 * step -> x = 5687.5, 5675, 5662.5, 5650, 5637.5, 5625, 5612.5, 5600.
    // Pad right edge = 5655 (inset 10 => tip.x <= 5645, i.e. delta >= 55).
    // Mask right edge = 5480 (r=100 + mask=50 + margin=10 => tip.x >= 5640, i.e. delta <= 60).
    // Exact legal interval is delta in [55, 60] (tip.x in [5640, 5645]), strictly between
    // step 4 (delta = 50, x = 5650: fails inset) and step 5 (delta = 62.5, x = 5637.5: fails clearance).
    const RouterOptions o = base_opts(100.0);

    SECTION("positive case connects with a verified off-grid stub") {
        const Board b = between_samples_board(/*pad_right=*/5655.0, /*mask_right=*/5480.0, /*add_blocker=*/false);
        const RouteResult r = route_board(b, o);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 1);
        CHECK(has_note(r, "off-grid pad access stubs used: 1"));
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
        CHECK(r.nets[0].vias.empty());
    }

    SECTION("blocked control with obstacle across the legal interval stays open and clean") {
        // Blocker extends mask to x = 5490 => tip.x >= 5650 > 5645: legal interval is empty,
        // while grid cell (5700, 5000) remains clear (dist 5700 - 5490 - 100 = 110 >= 60).
        const Board b = between_samples_board(/*pad_right=*/5655.0, /*mask_right=*/5480.0, /*add_blocker=*/true);
        const RouteResult r = route_board(b, o);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 0);
        CHECK_FALSE(has_note(r, "off-grid pad access stubs used"));
        CHECK_FALSE(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("pad access: diagonal approach between samples connects and blocked control is refused",
          "[pad_access][router]") {
    // Only the top-right corner of pad U1-1 [4320, 5655] x [4500, 5655] is exposed to grid cell
    // (5700, 5700) along diagonal (-1, -1). Axis-aligned neighbours (5700, 5600) and (5600, 5700)
    // are blocked by copper keepouts leaving only the diagonal approach from (5700, 5700).
    // Along (-1, -1) from (5700, 5700), tip = (5700 - delta, 5700 - delta):
    //   pad inset 10 => delta >= 55 (tip.x <= 5645, tip.y <= 5645)
    //   mask covering x <= 5480 or y <= 5480 => tip.x >= 5640 and tip.y >= 5640 => delta <= 60.
    // Legal interval delta in [55, 60] lies strictly between step 4 (50) and step 5 (62.5).
    auto make_diag_board = [](bool add_blocker) {
        BoardSpec s;
        s.width = 200;
        s.clearance = 200;
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
        s.nets = {{"SIG", {"U1-1", "U2-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.pads[0].copper[0].shape = Shape::rect(4320, 4500, 5655, 5655);
        // Mask blocks all grid points inside the pad (x <= 5600 or y <= 5600).
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 5480, 7000), 50, -1, "U1 mask L"});
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 7000, 5480), 50, -1, "U1 mask B"});
        // Extra mask bars block axis-aligned neighbours (5700, 5600) and (5600, 5700), while
        // clearing (5700, 5700) and the diagonal stub to (5642.5, 5642.5).
        // Mask bar at x in [5660, 5900], y in [5000, 5480]: dist to (5700, 5600) is 120 < 160 (blocked);
        // dist to (5642.5, 5642.5) is sqrt(17.5^2 + 162.5^2) > 163 >= 160 (clear!).
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(5660, 5000, 5900, 5480), 50, -1, "U1 guard R"});
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(5000, 5660, 5480, 5900), 50, -1, "U1 guard T"});
        if (add_blocker) {
            // Shift the bottom mask edge up by 8 um to 5488 => tip.y >= 5648 > 5645: no legal interval.
            b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(5480, 5480, 5660, 5488), 50, -1, "U1 diag blocker"});
        }
        return b;
    };

    const RouterOptions o = base_opts(100.0);
    SECTION("positive diagonal case connects cleanly") {
        const Board b = make_diag_board(false);
        const RouteResult r = route_board(b, o);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 1);
        CHECK(has_note(r, "off-grid pad access stubs used: 1"));
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
        CHECK(r.nets[0].vias.empty());
    }

    SECTION("blocked diagonal control stays open and clean") {
        const Board b = make_diag_board(true);
        const RouteResult r = route_board(b, o);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 0);
        CHECK_FALSE(has_note(r, "off-grid pad access stubs used"));
        CHECK_FALSE(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("pad access: boundary tolerance, multi-obstacle carving, and non-convex pad sub-intervals",
          "[pad_access][router]") {
    const RouterOptions o = base_opts(100.0);

    SECTION("very narrow 1 um legal interval at the tolerance edge connects; -0.5 um is refused") {
        // Pad right = 5655 (inset 10 => tip.x <= 5645).
        // Mask right = 5484 => tip.x >= 5644: legal interval is [5644, 5645] (1 um wide).
        {
            const Board b = between_samples_board(/*pad_right=*/5655.0, /*mask_right=*/5484.0, /*add_blocker=*/false);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 1);
            CHECK(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
        // Mask right = 5485.5 => tip.x >= 5645.5 > 5645: strictly impossible by 0.5 um.
        {
            const Board b = between_samples_board(/*pad_right=*/5655.0, /*mask_right=*/5485.5, /*add_blocker=*/false);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 0);
            CHECK_FALSE(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
    }

    SECTION("multiple obstacles carve out a single legal sub-interval along one grid row") {
        // Pad spans y in [4500, 5500], x in [4320, 5655].
        // Left mask requires tip.x >= 5640; pad inset requires tip.x <= 5645.
        // Top and bottom copper keepouts close every y-row except y = 5000:
        // copper clearance = 200 + 10 margin + 100 half-width = 310 um.
        // Placing copper keepouts at y >= 5320 and y <= 4680 leaves y = 5000 with 320 >= 310 um
        // clearance, while y = 4900 and y = 5100 have 220 < 310 um (blocked).
        auto make_carved_board = [](bool pinch_middle) {
            BoardSpec s;
            s.width = 200;
            s.clearance = 200;
            s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
            s.nets = {{"SIG", {"U1-1", "U2-1"}}};
            Board b = read_dsn(make_dsn(s));
            b.pads[0].copper[0].shape = Shape::rect(4320, 4500, 5655, 5500);
            b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 5480, 7000), 50, -1, "U1 mask"});
            b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(5500, 5320, 6200, 6500), -1, -1, "U1 top bar"});
            b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(5500, 3500, 6200, 4680), -1, -1, "U1 bot bar"});
            if (pinch_middle) {
                // Pinch top bar down to y = 5300 => at y = 5000 dist = 300 < 310 -> closes the last surviving row.
                b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(5635, 5300, 5665, 5320), -1, -1, "U1 pinch"});
            }
            return b;
        };
        {
            const Board b = make_carved_board(false);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 1);
            CHECK(has_note(r, "off-grid pad access stubs used: 1"));
            CHECK(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
        {
            const Board b = make_carved_board(true);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 0);
            CHECK_FALSE(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
    }

    SECTION("non-convex notched polygon pad with legal contact on an outer tongue between samples") {
        // C-shaped polygon pad: body x in [4320, 5550], y in [4500, 5500] with two tongues reaching x = 5655,
        // separated by a notch at y in [4920, 5080] where pad x ends at 5550.
        // Only the upper tongue y in [5080, 5500] has an open approach at y = 5200..5400, x in [5640, 5645].
        BoardSpec s;
        s.width = 200;
        s.clearance = 200;
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
        s.nets = {{"SIG", {"U1-1", "U2-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.pads[0].copper[0].shape = Shape::polygon({
            {4320, 4500}, {5655, 4500}, {5655, 4920}, {5550, 4920},
            {5550, 5080}, {5655, 5080}, {5655, 5500}, {4320, 5500},
        });
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 5480, 7000), 50, -1, "U1 mask"});
        // Block the lower tongue so only the upper tongue's between-sample interval is legal.
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(5480, 4400, 5500, 5000), 50, -1, "U1 lower block"});
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed == 1);
        CHECK(has_note(r, "off-grid pad access stubs used: 1"));
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("pad access: wide class with width floor respects full clearance and width on between-sample interval",
          "[pad_access][router]") {
    // Wide class PWR: width = 400 (radius 200), clearance = 250, min_width = 400 (no neck-down).
    // Mask clearance = 50 + 10 margin = 60 => track centre needs >= 200 + 60 = 260 um from mask.
    // Pad right = 5655 (inset 10 => tip.x <= 5645).
    // Mask right = 5380 => tip.x >= 5640: legal interval delta in [55, 60] from x = 5700,
    // strictly between sample 4 (50) and sample 5 (62.5).
    auto make_wide_board = [](double mask_right) {
        BoardSpec s;
        s.width = 200;
        s.clearance = 200;
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
        s.nets = {{"PWR", {"U1-1", "U2-1"}}};
        s.classes = "    (class pwr PWR (rule (width 400) (clearance 250)))\n";
        Board b = read_dsn(make_dsn(s));
        REQUIRE(apply_rule_floors(b, {{RuleFloor::Target::Class, "pwr", 400, 250}}).empty());
        b.pads[0].copper[0].shape = Shape::rect(4320, 4500, 5655, 5500);
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, mask_right, 7000), 50, -1, "U1 mask"});
        return b;
    };

    const RouterOptions o = base_opts(100.0);
    {
        const Board b = make_wide_board(5380.0);
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed == 1);
        CHECK(has_note(r, "off-grid pad access stubs used: 1"));
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
        // Every emitted segment of PWR respects the 400 um width floor.
        for (const auto& w : r.nets[0].wires) CHECK(w.width >= 400.0 - 1e-6);
    }
    {
        // Mask right = 5387 => tip.x >= 5647 > 5645 for width 400 (whereas width 200 would have fit):
        // must be refused because PWR's width floor is 400 um.
        const Board b = make_wide_board(5387.0);
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed == 0);
        CHECK_FALSE(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("pad access: interval solver is deterministic across thread counts", "[pad_access][router]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.width = 200;
    s.clearance = 200;
    for (int i = 0; i < 4; ++i) {
        const double y = 3000.0 + i * 3000.0;
        s.comps.push_back({"SMD1", "A" + std::to_string(i), 5000, y});
        s.comps.push_back({"SMD1", "B" + std::to_string(i), 19000, y});
        s.nets.push_back({"N" + std::to_string(i), {"A" + std::to_string(i) + "-1", "B" + std::to_string(i) + "-1"}});
    }
    Board b = read_dsn(make_dsn(s));
    for (int i = 0; i < 4; ++i) {
        const double y = 3000.0 + i * 3000.0;
        // Pad A{i} is at index 2*i: right edge 5655, mask right 5480 => legal interval delta in [55, 60].
        b.pads[static_cast<std::size_t>(2 * i)].copper[0].shape = Shape::rect(4320, y - 500, 5655, y + 500);
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, y - 900, 5480, y + 900), 50, -1,
                              "A" + std::to_string(i) + " mask"});
    }

    RouterOptions o1 = base_opts(100.0);
    o1.threads = 1;
    RouterOptions o4 = o1;
    o4.threads = 4;

    const RouteResult r1 = route_board(b, o1);
    const RouteResult r4 = route_board(b, o4);
    CHECK(r1.connections_routed == 4);
    CHECK(r4.connections_routed == 4);
    CHECK(has_note(r1, "off-grid pad access stubs used: 4"));
    CHECK(r1.expansions == r4.expansions);
    CHECK(session_str(b, r1) == session_str(b, r4));
    CHECK(verify_routes(b, r1, o1).empty());
    CHECK(verify_routes(b, r4, o4).empty());
    for (int i = 0; i < 4; ++i) CHECK(copper_connected(b, r1, i));
}

TEST_CASE("pad access: thin unblocked sliver, rotated polygon, and multi-interval concave ray",
          "[pad_access][router]") {
    const RouterOptions o = base_opts(100.0);

    SECTION("thin pad sliver whose entire inset interval clears obstacles connects and blocked control fails") {
        // Pad x in [5633, 5655] (width 22 um): with inset 10, legal tip.x in [5643, 5645]
        // (delta in [55, 57] from x = 5700, strictly between step 4 = 50 and step 5 = 62.5).
        // Mask at x <= 5480 requires tip.x >= 5640, so both ends of [55, 57] are clear (no bisection).
        auto make_thin = [](bool add_blocker) {
            BoardSpec s;
            s.width = 200;
            s.clearance = 200;
            s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
            s.nets = {{"SIG", {"U1-1", "U2-1"}}};
            Board b = read_dsn(make_dsn(s));
            b.pads[0].copper[0].shape = Shape::rect(5633, 4500, 5655, 5500);
            b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 5480, 7000), 50, -1, "U1 mask"});
            if (add_blocker) {
                b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(5480, 4400, 5488, 5600), 50, -1,
                                      "U1 thin blocker"});
            }
            return b;
        };
        {
            const Board b = make_thin(false);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 1);
            CHECK(has_note(r, "off-grid pad access stubs used: 1"));
            CHECK(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
        {
            const Board b = make_thin(true);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 0);
            CHECK_FALSE(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
    }

    SECTION("45-degree rotated diamond pad between samples connects and blocked control is refused") {
        // Diamond centered at (5000, 5000) with vertices at +/- 660 um -> right vertex at (5660, 5000).
        // Along y = 5000 from grid (5700, 5000), inset 10 from the 45-degree edges requires
        // tip.x <= 5660 - 10*sqrt(2) = 5645.858 (delta >= 54.142). Mask at x <= 5480 requires
        // tip.x >= 5640 (delta <= 60). Legal interval [54.142, 60] lies between step 4 and step 5.
        auto make_diamond = [](bool add_blocker) {
            BoardSpec s;
            s.width = 200;
            s.clearance = 200;
            s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
            s.nets = {{"SIG", {"U1-1", "U2-1"}}};
            Board b = read_dsn(make_dsn(s));
            b.pads[0].copper[0].shape = Shape::polygon({
                {5000, 4340}, {5660, 5000}, {5000, 5660}, {4340, 5000},
            });
            b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 5480, 7000), 50, -1, "U1 mask"});
            if (add_blocker) {
                // Extends mask to 5488 => tip.x >= 5648 > 5645.858 -> no legal interval.
                b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(5480, 4400, 5488, 5600), 50, -1,
                                      "U1 diamond blocker"});
            }
            return b;
        };
        {
            const Board b = make_diamond(false);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 1);
            CHECK(has_note(r, "off-grid pad access stubs used: 1"));
            CHECK(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
        {
            const Board b = make_diamond(true);
            const RouteResult r = route_board(b, o);
            CHECK(r.connections_routed == 0);
            CHECK_FALSE(copper_connected(b, r, 0));
            CHECK(verify_routes(b, r, o).empty());
        }
    }

    SECTION("U-shaped concave pad crossed in two disjoint inset intervals along one approach ray") {
        // Two vertical bars at x in [5603, 5629] (left bar, inset -> [5613, 5619], delta in [81, 87])
        // and x in [5633, 5655] (right bar, inset -> [5643, 5645], delta in [55, 57]), joined at the
        // bottom (y in [4500, 4560]). Neither interval hits a discrete sample (50, 62.5, 75, 87.5).
        // Mask at x <= 5445 requires tip.x >= 5605 (so both bars clear the mask, while x = 5600 is
        // outside the pad and blocked at the left of the mask). The solver evaluates both disjoint
        // intervals along (-1, 0) from (5700, 5000) and connects cleanly.
        BoardSpec s;
        s.width = 200;
        s.clearance = 200;
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
        s.nets = {{"SIG", {"U1-1", "U2-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.pads[0].copper[0].shape = Shape::polygon({
            {5603, 4500}, {5655, 4500}, {5655, 5500}, {5633, 5500},
            {5633, 4560}, {5629, 4560}, {5629, 5500}, {5603, 5500},
        });
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 3000, 5445, 7000), 50, -1, "U1 mask"});
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed == 1);
        CHECK(has_note(r, "off-grid pad access stubs used: 1"));
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
    }
}
