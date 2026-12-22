// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 36: a pad that is not wholly inside the board outline is off the board. Nothing is
// routed to it and its connections are not counted; what was left out is reported.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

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
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}
bool has_note(const RouteResult& r, const std::string& text) {
    return std::any_of(r.notes.begin(), r.notes.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
}
// A 20 x 10 mm board, corner at the origin.
Board plain_board() {
    Board b;
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 10000}, {0, 10000}}};
    return b;
}
Pad round_pad(double x, double y, double r = 800) {
    Pad p;
    p.pos = {x, y};
    p.copper.push_back({-1, Shape::circle({x, y}, r)});
    return p;
}
Pad rect_pad(double x0, double y0, double x1, double y1) {
    Pad p;
    p.pos = {(x0 + x1) / 2, (y0 + y1) / 2};
    p.copper.push_back({0, Shape::rect(x0, y0, x1, y1)});
    return p;
}
// The same board with the pads off the board taken off net `ni`: what the routed copper has to join.
Board on_board_only(const Board& b, const RouteResult& r, int ni) {
    Board c = b;
    auto& pads = c.nets[static_cast<std::size_t>(ni)].pads;
    for (const auto& ob : r.off_board_pads)
        if (ob.net == ni) pads.erase(std::remove(pads.begin(), pads.end(), ob.pad), pads.end());
    return c;
}
// No routed copper of the net reaches the pad.
bool untouched(const Board& b, const RouteResult& r, int ni, const std::string& ref) {
    for (const auto& pad : b.pads) {
        if (pad.ref != ref) continue;
        for (const auto& cs : pad.copper) {
            for (const auto& w : r.nets[static_cast<std::size_t>(ni)].wires)
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                    if (dist_shape_shape(Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), cs.shape) <= 0) return false;
            for (const auto& v : r.nets[static_cast<std::size_t>(ni)].vias)
                if (dist_point_shape(v.pos, cs.shape) <= 0) return false;
        }
    }
    return true;
}
}  // namespace

TEST_CASE("off board: a pad wholly inside, wholly outside, across and touching the outline", "[off_board]") {
    const Board b = plain_board();
    CHECK(b.pad_place(round_pad(10000, 5000)) == PadPlace::OnBoard);
    CHECK(b.pad_place(round_pad(30000, 5000)) == PadPlace::Outside);
    CHECK(b.pad_place(round_pad(-5000, -5000)) == PadPlace::Outside);
    // Across the edge, whichever side its centre is on: the centre alone used to decide.
    CHECK(b.pad_place(round_pad(500, 5000)) == PadPlace::AcrossEdge);
    CHECK(b.pad_place(round_pad(-500, 5000)) == PadPlace::AcrossEdge);
    CHECK(b.pad_place(round_pad(20000, 10000)) == PadPlace::AcrossEdge);  // on a corner
    // Touching the outline is not inside it; one micrometre clear is.
    CHECK(b.pad_place(round_pad(800, 5000)) == PadPlace::AcrossEdge);
    CHECK(b.pad_place(round_pad(801, 5000)) == PadPlace::OnBoard);
    CHECK(b.pad_place(round_pad(-800, 5000)) == PadPlace::AcrossEdge);  // touching from outside
    CHECK(b.pad_place(round_pad(-801, 5000)) == PadPlace::Outside);
    // Rectangles and ovals, the same way.
    CHECK(b.pad_place(rect_pad(1, 1, 801, 1001)) == PadPlace::OnBoard);
    CHECK(b.pad_place(rect_pad(0, 1, 800, 1001)) == PadPlace::AcrossEdge);  // one side on the outline
    CHECK(b.pad_place(rect_pad(-400, 4500, 400, 5500)) == PadPlace::AcrossEdge);
    CHECK(b.pad_place(rect_pad(20001, 4500, 20801, 5500)) == PadPlace::Outside);
    // A pad wider than the board, the board's edges all inside it.
    CHECK(b.pad_place(rect_pad(-1000, -1000, 21000, 11000)) == PadPlace::AcrossEdge);
    Pad oval;
    oval.pos = {19000, 5000};
    oval.copper.push_back({-1, Shape::capsule({19000, 5000}, {19600, 5000}, 300)});
    CHECK(b.pad_place(oval) == PadPlace::OnBoard);  // reaches x = 19900
    oval.copper[0].shape = Shape::capsule({19000, 5000}, {19700, 5000}, 300);
    CHECK(b.pad_place(oval) == PadPlace::AcrossEdge);  // reaches x = 20000: touching
    oval.copper[0].shape = Shape::capsule({19000, 5000}, {21000, 5000}, 300);
    CHECK(b.pad_place(oval) == PadPlace::AcrossEdge);
    oval.copper[0].shape = Shape::capsule({19000, 12000}, {21000, 12000}, 300);
    CHECK(b.pad_place(oval) == PadPlace::Outside);
}

TEST_CASE("off board: every shape of a pad is judged, and a pad without copper by its position", "[off_board]") {
    const Board b = plain_board();
    Pad two = round_pad(10000, 5000);
    two.copper.push_back({1, Shape::circle({10000, 5000}, 2000)});
    CHECK(b.pad_place(two) == PadPlace::OnBoard);
    two.copper[1].shape = Shape::circle({10000, 5000}, 5000);  // the far layer's shape reaches the edge
    CHECK(b.pad_place(two) == PadPlace::AcrossEdge);
    two.copper[1].shape = Shape::circle({30000, 5000}, 500);  // one shape on the board, one off it
    CHECK(b.pad_place(two) == PadPlace::AcrossEdge);
    two.copper[0].shape = Shape::circle({40000, 5000}, 500);
    CHECK(b.pad_place(two) == PadPlace::Outside);

    Pad bare;
    bare.pos = {10000, 5000};
    CHECK(b.pad_place(bare) == PadPlace::OnBoard);
    bare.pos = {30000, 5000};
    CHECK(b.pad_place(bare) == PadPlace::Outside);
    bare.pos = {20000, 5000};
    CHECK(b.pad_place(bare) == PadPlace::AcrossEdge);

    // A polygon with no points is no copper; one with two is a line.
    Pad odd;
    odd.pos = {30000, 5000};
    odd.copper.push_back({0, Shape::polygon({})});
    CHECK(b.pad_place(odd) == PadPlace::OnBoard);  // nothing to judge: nothing is off the board
    odd.copper[0].shape = Shape::polygon({{19000, 5000}, {21000, 5000}});
    CHECK(b.pad_place(odd) == PadPlace::AcrossEdge);
    odd.copper[0].shape = Shape::polygon({{18000, 5000}, {19000, 5000}});
    CHECK(b.pad_place(odd) == PadPlace::OnBoard);
}

TEST_CASE("off board: no outline, several outlines, a notch and a hole", "[off_board]") {
    Board none;
    CHECK(none.pad_place(round_pad(1e7, -1e7)) == PadPlace::OnBoard);  // no outline: nothing is off the board
    none.cutouts.push_back(Shape::circle({0, 0}, 5000));
    CHECK(none.pad_place(round_pad(0, 0)) == PadPlace::OnBoard);

    // Two boards in one file.
    Board two = plain_board();
    two.boundaries.push_back({{30000, 0}, {40000, 0}, {40000, 10000}, {30000, 10000}});
    CHECK(two.pad_place(round_pad(10000, 5000)) == PadPlace::OnBoard);
    CHECK(two.pad_place(round_pad(35000, 5000)) == PadPlace::OnBoard);
    CHECK(two.pad_place(round_pad(25000, 5000)) == PadPlace::Outside);  // between them
    CHECK(two.pad_place(round_pad(30000, 5000)) == PadPlace::AcrossEdge);
    CHECK(two.pad_place(rect_pad(19000, 4000, 31000, 6000)) == PadPlace::AcrossEdge);  // bridging both

    // An outline inside an outline is a hole (even-odd, as the reader takes a boundary).
    Board ring = plain_board();
    ring.boundaries.push_back({{8000, 3000}, {12000, 3000}, {12000, 7000}, {8000, 7000}});
    CHECK(ring.pad_place(round_pad(10000, 5000)) == PadPlace::Outside);
    CHECK(ring.pad_place(round_pad(8000, 5000)) == PadPlace::AcrossEdge);
    CHECK(ring.pad_place(round_pad(4000, 5000)) == PadPlace::OnBoard);

    // An L: the notch is inside the outline's box and outside the board.
    Board ell;
    ell.boundaries = {{{0, 0}, {20000, 0}, {20000, 5000}, {10000, 5000}, {10000, 10000}, {0, 10000}}};
    CHECK(ell.pad_place(round_pad(15000, 8000)) == PadPlace::Outside);
    CHECK(ell.pad_place(round_pad(15000, 2500)) == PadPlace::OnBoard);
    CHECK(ell.pad_place(round_pad(10000, 7000)) == PadPlace::AcrossEdge);
    CHECK(ell.pad_place(round_pad(10800, 5800)) == PadPlace::AcrossEdge);  // touching both arms of the notch
    CHECK(ell.pad_place(round_pad(10801, 5801)) == PadPlace::Outside);
}

TEST_CASE("off board: a cut-out of the board", "[off_board]") {
    Board b = plain_board();
    b.cutouts.push_back(Shape::polygon({{8000, 3000}, {12000, 3000}, {12000, 7000}, {8000, 7000}}));
    CHECK(b.pad_place(round_pad(10000, 5000)) == PadPlace::InCutout);    // wholly in the hole
    CHECK(b.pad_place(round_pad(8000, 5000)) == PadPlace::InCutout);     // across its edge
    CHECK(b.pad_place(round_pad(7200, 5000)) == PadPlace::InCutout);     // touching it
    CHECK(b.pad_place(round_pad(7199, 5000)) == PadPlace::OnBoard);
    CHECK(b.pad_place(round_pad(4000, 5000)) == PadPlace::OnBoard);
    CHECK(b.pad_place(rect_pad(7000, 2000, 13000, 8000)) == PadPlace::InCutout);  // the hole is inside the pad
    // The outline decides first: a pad across the outline is that, whatever the cut-outs.
    b.cutouts.push_back(Shape::circle({0, 5000}, 1500));
    CHECK(b.pad_place(round_pad(0, 5000)) == PadPlace::AcrossEdge);
    CHECK(b.pad_place(round_pad(2300, 5000)) == PadPlace::InCutout);  // touching the round hole
    CHECK(b.pad_place(round_pad(2301, 5000)) == PadPlace::OnBoard);
    CHECK(b.pad_place(round_pad(30000, 5000)) == PadPlace::Outside);

    CHECK(std::string(pad_place_text(PadPlace::OnBoard)).empty());
    CHECK(std::string(pad_place_text(PadPlace::Outside)) == "outside the board outline");
    CHECK(std::string(pad_place_text(PadPlace::AcrossEdge)) == "across the board outline");
    CHECK(std::string(pad_place_text(PadPlace::InCutout)) == "in a cut-out of the board");
}

TEST_CASE("off board: the reader takes KiCad's cut-outs from the structure's signal keepouts", "[off_board][dsn]") {
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
    s.nets = {{"N", {"A-1", "B-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon signal 0  9000 4000 11000 4000 11000 6000 9000 6000 9000 4000))\n"  // a cut-out
        "    (keepout \"\" (circle signal 1000 14000 8000))\n"                                          // a round one
        "    (keepout \"\" (polygon F.Cu 0  5000 8000 6000 8000 6000 9000 5000 9000))\n"                // a rule area
        "    (via_keepout \"\" (rect signal 1000 1000 2000 2000))\n"                                    // vias only
        "    (wire_keepout \"\" (rect signal 1000 8000 2000 9000))\n";                                  // tracks only
    // A keepout that belongs to a footprint is not a hole in the board.
    s.extra_library = "    (image KO (pin Round[A]Pad_1600_um 1 0 0) (keepout \"\" (circle signal 500 3000 0)))\n";
    Board b = read_dsn(make_dsn(s));
    REQUIRE(b.cutouts.size() == 2);
    CHECK(b.cutouts[0].kind == Shape::Kind::Polygon);
    CHECK(b.cutouts[0].pts.size() == 4);
    CHECK(b.cutouts[1].kind == Shape::Kind::Circle);
    CHECK(b.cutouts[1].r == 500);
    // Each is still a keepout on every layer, as before.
    CHECK(std::count_if(b.keepouts.begin(), b.keepouts.end(), [](const Keepout& k) { return k.layer == -1 && k.kind == Keepout::Kind::All; }) == 2);
    CHECK(b.pad_place(b.pads[0]) == PadPlace::OnBoard);
    CHECK(b.pad_place(b.pads[1]) == PadPlace::OnBoard);
    RouteResult r = route_board(b, opts());
    CHECK(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.connections_off_board == 0);
    CHECK(r.off_board_pads.empty());
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(copper_connected(b, r, 0));
}

TEST_CASE("off board: explicit image pins bind once and unlisted copies inherit the base net", "[off_board][router][pin_binding]") {
    BoardSpec s;
    s.extra_library =
        "    (image HEADER (pin Round[A]Pad_1600_um K 0 0) (pin Rect[T]Pad_800x1000_um K@1 0 8000)"
        " (pin Rect[T]Pad_800x1000_um K@2 5000 8000) (pin Round[A]Pad_1600_um K@3 5000 0))\n";
    s.comps = {{"HEADER", "J7", 5000, 5000}};
    s.nets = {{"Bus", {"J7-K", "J7-K@1"}}, {"Sense", {"J7-K@2"}}};
    int bus = 0, sense = 1;
    SECTION("base reference first") {}
    SECTION("explicit references first") {
        std::reverse(s.nets[0].pins.begin(), s.nets[0].pins.end());
        std::reverse(s.nets.begin(), s.nets.end());
        std::swap(bus, sense);
    }
    const Board b = read_dsn(make_dsn(s));
    REQUIRE(b.pads.size() == 4);
    REQUIRE(b.nets.size() == 2);
    CHECK(b.warnings.empty());
    CHECK(b.pins_not_found.empty());
    CHECK(b.nets[bus].pads.size() == 3);
    CHECK(b.nets[sense].pads == std::vector<int>{2});
    for (int i : {0, 1, 3}) {
        CHECK(b.pads[i].net == bus);
        CHECK(std::count(b.nets[bus].pads.begin(), b.nets[bus].pads.end(), i) == 1);
    }
    CHECK(b.pads[2].net == sense);

    const RouteResult result = route_board(b, opts());
    REQUIRE(result.off_board_pads.size() == 2);
    for (const auto& ob : result.off_board_pads) {
        CHECK(ob.pad == (ob.net == bus ? 1 : 2));
        CHECK(b.pads.at(ob.pad).net == ob.net);
    }
    CHECK(std::count_if(result.off_board_pads.begin(), result.off_board_pads.end(),
                        [bus](const OffBoardPad& ob) { return ob.net == bus; }) == 1);
    CHECK(result.connections_off_board == 1);  // Sense has only one pad
    CHECK(result.connections == 1);
    CHECK(result.connections_routed == 1);
    CHECK(verify_routes(b, result, opts()).empty());
    CHECK(copper_connected(on_board_only(b, result, bus), result, bus));
}

TEST_CASE("off board: a net with pads on and off the board joins the ones on it", "[off_board][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 2000},
               {"TP1", "X", 30000, 5000}, {"TP1", "Y", 30000, 8000}};
    s.nets = {{"N", {"X-1", "A-1", "B-1", "Y-1", "C-1"}}};  // the first pad, and one in the middle, are off
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.nets_to_route == 1);
    CHECK(r.nets_complete == 1);
    CHECK(r.connections == 2);
    CHECK(r.connections_routed == 2);
    CHECK(r.connections_off_board == 2);
    CHECK(r.nets[0].connections == 2);
    CHECK(r.nets[0].connections_off_board == 2);
    CHECK(r.nets[0].complete());
    CHECK(r.nets[0].issues.empty());
    REQUIRE(r.off_board_pads.size() == 2);
    CHECK(b.pads[static_cast<std::size_t>(r.off_board_pads[0].pad)].ref == "X");
    CHECK(b.pads[static_cast<std::size_t>(r.off_board_pads[1].pad)].ref == "Y");
    CHECK(has_note(r, "pad X-1 (net N) is outside the board outline; not routed, not counted"));
    CHECK(has_note(r, "pad Y-1 (net N) is outside the board outline; not routed, not counted"));
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(copper_connected(on_board_only(b, r, 0), r, 0));
    CHECK_FALSE(copper_connected(b, r, 0));  // nothing was run to the pads off the board
    CHECK(untouched(b, r, 0, "X"));
    CHECK(untouched(b, r, 0, "Y"));

    // Exactly the routing of the net without those pads (they stay on the board as other copper).
    BoardSpec t = s;
    t.nets = {{"N", {"A-1", "B-1", "C-1"}}, {"OTHER", {"X-1"}}, {"OTHER2", {"Y-1"}}};
    Board b2 = read_dsn(make_dsn(t));
    RouteResult r2 = route_board(b2, opts());
    CHECK(r2.connections == 2);
    CHECK(r2.connections_off_board == 0);
    CHECK(r2.off_board_pads.size() == 2);  // still named: they are on nets, and off the board
    CHECK(r2.expansions == r.expansions);
    REQUIRE(r2.nets[0].wires.size() == r.nets[0].wires.size());
    for (std::size_t i = 0; i < r.nets[0].wires.size(); ++i) {
        CHECK(r2.nets[0].wires[i].layer == r.nets[0].wires[i].layer);
        REQUIRE(r2.nets[0].wires[i].pts.size() == r.nets[0].wires[i].pts.size());
        for (std::size_t k = 0; k < r.nets[0].wires[i].pts.size(); ++k) {
            CHECK(r2.nets[0].wires[i].pts[k].x == r.nets[0].wires[i].pts[k].x);
            CHECK(r2.nets[0].wires[i].pts[k].y == r.nets[0].wires[i].pts[k].y);
        }
    }
}

TEST_CASE("off board: a net with one pad or no pad on the board has nothing to route", "[off_board][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 2000},
               {"TP1", "X", 30000, 2000}, {"TP1", "Y", 30000, 5000}, {"TP1", "Z", 30000, 8000}, {"TP1", "W", 35000, 5000}};
    s.nets = {{"ALLOFF", {"X-1", "Y-1"}}, {"ONEON", {"C-1", "Z-1", "W-1"}}, {"OK", {"A-1", "B-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.nets_to_route == 1);
    CHECK(r.nets_complete == 1);
    CHECK(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.connections_off_board == 3);  // 1 of ALLOFF, 2 of ONEON
    CHECK(r.nets[0].connections == 0);
    CHECK(r.nets[0].connections_off_board == 1);
    CHECK(r.nets[1].connections == 0);
    CHECK(r.nets[1].connections_off_board == 2);
    CHECK(r.nets[2].connections_off_board == 0);
    for (int n : {0, 1}) {
        CHECK(r.nets[static_cast<std::size_t>(n)].wires.empty());
        CHECK(r.nets[static_cast<std::size_t>(n)].vias.empty());
        CHECK(r.nets[static_cast<std::size_t>(n)].issues.empty());
    }
    CHECK(r.off_board_pads.size() == 4);
    CHECK(has_note(r, "pad X-1 (net ALLOFF)"));
    CHECK(has_note(r, "pad W-1 (net ONEON)"));
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(copper_connected(b, r, 2));
    // The session holds no wire of either net.
    std::ostringstream os;
    write_ses(os, b, r, "t.ses", "t.dsn");
    const std::string ses = os.str();
    CHECK(ses.find("ALLOFF") == std::string::npos);
    CHECK(ses.find("ONEON") == std::string::npos);
}

TEST_CASE("off board: a pad across the outline or in a cut-out is not routed, its centre on the board or not",
          "[off_board][router]") {
    BoardSpec s;
    // E's centre is 0.5 mm inside the outline and its copper crosses it: by its centre it was routed.
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "E", 10000, 500}, {"TP1", "H", 10000, 8000}};
    s.nets = {{"N", {"A-1", "E-1", "B-1", "H-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9000 7000 11000 7000 11000 9000 9000 9000))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.connections_off_board == 2);
    REQUIRE(r.off_board_pads.size() == 2);
    CHECK(r.off_board_pads[0].place == PadPlace::AcrossEdge);
    CHECK(r.off_board_pads[1].place == PadPlace::InCutout);
    CHECK(has_note(r, "pad E-1 (net N) is across the board outline; not routed, not counted"));
    CHECK(has_note(r, "pad H-1 (net N) is in a cut-out of the board; not routed, not counted"));
    CHECK_FALSE(has_note(r, "no legal grid terminal"));
    CHECK(untouched(b, r, 0, "E"));
    CHECK(untouched(b, r, 0, "H"));
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(copper_connected(on_board_only(b, r, 0), r, 0));
}

TEST_CASE("off board: a board with no outline counts every pad", "[off_board][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
    s.nets = {{"N", {"A-1", "B-1"}}};
    std::string dsn = make_dsn(s);
    const std::string boundary = "    (boundary (path pcb 0  0 0  20000 0  20000 10000  0 10000  0 0))\n";
    const std::size_t at = dsn.find(boundary);
    REQUIRE(at != std::string::npos);
    dsn.erase(at, boundary.size());
    Board b = read_dsn(dsn);
    REQUIRE(b.boundaries.empty());
    CHECK_THROWS_WITH(route_board(b, opts()), Catch::Matchers::ContainsSubstring("preflight.outline"));
    // Clear import facts to test synthetic no-outline pad counting in GridRouter.
    b.input.reset();
    RouteResult r = route_board(b, opts());
    CHECK(r.connections == 1);
    CHECK(r.connections_off_board == 0);
    CHECK(r.off_board_pads.empty());
    CHECK(r.connections_routed == 1);
}

TEST_CASE("off board: nets that are skipped or not selected are not counted either way", "[off_board][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 3000, 2000}, {"TP1", "D", 17000, 2000},
               {"TP1", "X", 30000, 5000}, {"TP1", "Y", 30000, 2000}};
    s.nets = {{"N", {"A-1", "B-1", "X-1"}}, {"M", {"C-1", "D-1", "Y-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.skip_nets = {"M"};
    RouteResult r = route_board(b, o);
    CHECK(r.connections == 1);
    CHECK(r.connections_off_board == 1);  // N's; M is skipped, so nothing of it is counted or left out
    CHECK(r.nets[1].connections_off_board == 0);
    CHECK(r.off_board_pads.size() == 2);  // the pads are named all the same
    CHECK(has_note(r, "pad X-1 (net N)"));
    CHECK_FALSE(has_note(r, "pad Y-1 (net M)"));

    o = opts();
    o.only_nets = {"M"};
    r = route_board(b, o);
    CHECK(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.connections_off_board == 1);  // M's
    CHECK(r.nets[0].connections_off_board == 0);
    CHECK(has_note(r, "pad Y-1 (net M)"));
    CHECK_FALSE(has_note(r, "pad X-1 (net N)"));
}

TEST_CASE("off board: no fan-out stub is made to a pad off the board", "[off_board][router]") {
    BoardSpec s;
    s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 12000, 5000}, {"SMD1", "U3", 30000, 5000}};
    s.nets = {{"GND", {"U1-1", "U2-1", "U3-1"}}};
    s.extra_structure = "    (plane GND (polygon B.Cu 0  100 100  19900 100  19900 9900  100 9900))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.skip_nets = {"GND"};
    RouteResult r = route_board(b, o);
    CHECK(r.nets[0].connections == 2);  // a stub from each pad on the board
    CHECK(r.nets[0].connections_routed == 2);
    CHECK(r.nets[0].connections_off_board == 1);
    CHECK(r.connections_off_board == 1);
    CHECK(r.nets[0].vias.size() == 2);
    CHECK(untouched(b, r, 0, "U3"));
    CHECK(has_note(r, "pad U3-1 (net GND) is outside the board outline"));
    CHECK(verify_routes(b, r, opts()).empty());

    // Every fan-out pad off the board: nothing to do, and said.
    s.comps = {{"SMD1", "U1", 30000, 2000}, {"SMD1", "U2", 30000, 5000}};
    s.nets = {{"GND", {"U1-1", "U2-1"}}};
    b = read_dsn(make_dsn(s));
    r = route_board(b, o);
    CHECK(r.connections == 0);
    CHECK(r.connections_off_board == 2);
    CHECK(r.nets[0].vias.empty());
    CHECK(has_note(r, "pad U1-1 (net GND) is outside the board outline"));
}

TEST_CASE("off board: existing copper to a pad off the board makes no connection", "[off_board][router][incremental]") {
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "X", 30000, 5000}};
    s.nets = {{"N", {"X-1", "B-1", "A-1"}}};
    // A track from B out to X, as another router would leave it.
    s.wiring = "    (wire (path F.Cu 250 17000 5000 30000 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.connections == 1);
    CHECK(r.connections_off_board == 1);
    CHECK(r.connections_existing == 0);  // the track joins B to nothing that is counted
    CHECK(r.connections_routed == 1);    // A to B (or to the track), routed now
    CHECK(r.nets[0].complete());
    CHECK(r.nets[0].issues.empty());

    // Existing copper between the two pads on the board still counts.
    s.wiring = "    (wire (path F.Cu 250 3000 5000 17000 5000) (net N))\n";
    b = read_dsn(make_dsn(s));
    r = route_board(b, opts());
    CHECK(r.connections == 1);
    CHECK(r.connections_existing == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.nets[0].wires.empty());
}

TEST_CASE("off board: explain-unrouted and the reasons leave pads off the board out", "[off_board][router][explain]") {
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    // P is walled in on the board; X is off it. Only P is unrouted.
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "P", 10000, 5000}, {"TP1", "X", 30000, 5000}, {"TP1", "B", 3000, 8500}};
    s.nets = {{"N", {"A-1", "P-1", "X-1", "B-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  7500 2500 12500 2500 12500 3000 7500 3000))\n"
        "    (keepout \"\" (polygon F.Cu 0  7500 7000 12500 7000 12500 7500 7500 7500))\n"
        "    (keepout \"\" (polygon F.Cu 0  7500 2500 8000 2500 8000 7500 7500 7500))\n"
        "    (keepout \"\" (polygon F.Cu 0  12000 2500 12500 2500 12500 7500 12000 7500))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    CHECK(r.nets[0].connections == 2);
    CHECK(r.nets[0].connections_routed == 1);
    CHECK(r.nets[0].connections_off_board == 1);
    REQUIRE(r.nets[0].issues.size() == 1);
    CHECK(r.nets[0].issues[0].find("P-1") != std::string::npos);
    CHECK(r.nets[0].issues[0].find("X-1") == std::string::npos);
    REQUIRE(r.nets[0].explain.size() == 1);
    CHECK(r.nets[0].explain[0].pad == "P-1");
}

TEST_CASE("off board: the escape planner plans nothing for a part off the board", "[off_board][router][escape]") {
    // A row of fine-pitch pads, as the planner's own tests use, placed outside the outline.
    BoardSpec s;
    s.w = 30000;
    s.h = 20000;
    s.extra_library = "    (image ROW";
    for (int i = 0; i < 12; ++i)
        s.extra_library += " (pin Fine " + std::to_string(i + 1) + " " + std::to_string(i * 500) + " 0)";
    s.extra_library += ")\n    (padstack Fine (shape (rect F.Cu -150 -600 150 600)) (attach off))\n";
    s.comps = {{"ROW", "U1", 40000, 10000}};
    for (int i = 0; i < 12; ++i) {
        const std::string ref = "T" + std::to_string(i + 1);
        s.comps.push_back({"TP1", ref, 3000.0 + 2000.0 * i, 16000});
        s.nets.push_back({"N" + std::to_string(i + 1), {"U1-" + std::to_string(i + 1), ref + "-1"}});
    }
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.escape_planner = true;
    RouteResult r = route_board(b, o);
    CHECK(r.connections == 0);
    CHECK(r.connections_off_board == 12);
    CHECK(r.off_board_pads.size() == 12);
    for (const auto& n : r.nets) {
        CHECK(n.wires.empty());
        CHECK(n.vias.empty());
    }
}

TEST_CASE("board cutout enforces copper-to-edge clearance in verifier, router, and pull-tight",
          "[off_board][router][cutout][wide_batch]") {
    // Reproduces watchy's Edge.Cuts strap-slot cutout: KiCad exports interior Edge.Cuts holes as
    // solid signal keepouts, which must enforce edge_clearance_um (500 um), not only ordinary
    // keepout clearance (200 um).
    BoardSpec s;
    s.w = 24000;
    s.h = 14000;
    s.layers = 2;
    s.width = 250;
    s.clearance = 200;
    // Rectangular slot cutout x in [9000, 15000], y in [5500, 8500].
    s.extra_structure =
        "    (keepout \"\" (polygon signal 0  9000 5500  15000 5500  15000 8500  9000 8500  9000 5500))\n";
    s.comps = {{"SMD1", "P1", 5000, 7000, "front"}, {"SMD1", "P2", 19000, 7000, "front"}};
    s.nets = {{"GND", {"P1-1", "P2-1"}}};
    const Board b = read_dsn(make_dsn(s));
    REQUIRE(b.cutouts.size() == 1);

    RouterOptions o;
    o.edge_clearance_um = 500;
    o.clearance_margin_um = 10;
    o.cleanup = true;
    o.self_check = true;

    // 1. Exact verifier rejects a track and a via placed 300 um from the cutout edge
    //    (above 200 um net clearance, below 500 um edge_clearance_um).
    {
        RouteResult bad;
        bad.nets.resize(1);
        // Cutout top edge is y = 8500; a 250 um wide wire at y = 8500 + 125 + 300 = 8925 sits 300 um clear.
        bad.nets[0].wires.push_back({0, 250.0, {{9500, 8925}, {14500, 8925}}});
        CHECK_FALSE(verify_routes(b, bad, o).empty());

        RouteResult bad_via;
        bad_via.nets.resize(1);
        // A 600 um via (radius 300) at y = 8500 + 300 + 300 = 9100 sits 300 um from the cutout edge.
        bad_via.nets[0].vias.push_back({0, {12000, 9100}});
        CHECK_FALSE(verify_routes(b, bad_via, o).empty());
    }

    // 2. Both default and --wide-batch route cleanly around the cutout, keeping >= 500 um
    //    clearance from the cutout edge even after pull-tight smoothing.
    for (bool wb : {false, true}) {
        RouterOptions ro = o;
        ro.wide_batch = wb;
        ro.threads = 1;
        const RouteResult r1 = route_board(b, ro);
        CHECK(r1.connections_routed == 1);
        CHECK(r1.nets_dropped_by_verifier == 0);
        CHECK(r1.work.self_check.failures() == 0);
        CHECK(verify_routes(b, r1, ro).empty());
        CHECK(copper_connected(b, r1, 0));
        REQUIRE_FALSE(r1.nets[0].wires.empty());
        for (const auto& w : r1.nets[0].wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                const double d = dist_shape_shape(Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), b.cutouts[0]);
                CHECK(d >= o.edge_clearance_um - 1e-3);
            }
        }
        if (wb) {
            ro.threads = 4;
            const RouteResult r4 = route_board(b, ro);
            std::ostringstream s1, s4;
            write_ses(s1, b, r1, "cut", "cut.dsn");
            write_ses(s4, b, r4, "cut", "cut.dsn");
            CHECK(s1.str() == s4.str());
        }
    }
}
