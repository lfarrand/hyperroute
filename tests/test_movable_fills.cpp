// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 386: a tuned track can enter a zone fill that KiCad fills again, but it must not cut the fill.
#include <catch2/catch_test_macros.hpp>

#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/movable_fills.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace kr;

namespace {

const std::string kSquare = "(xy 0 0) (xy 40 0) (xy 40 20) (xy 0 20)";
// A square with a hole from (18, 8) to (22, 12). KiCad joins the hole to the edge with a cut of no width.
const std::string kRing = "(xy 0 0) (xy 40 0) (xy 40 20) (xy 20 20) (xy 20 12) (xy 22 12) (xy 22 8) (xy 18 8) "
                          "(xy 18 12) (xy 20 12) (xy 20 20) (xy 0 20)";

std::string zone(const std::string& fill, const std::string& extra = "", const std::string& net = "GND",
                 const std::string& layer = "F.Cu") {
    return "(zone (net \"" + net + "\") " + extra + " (layer \"" + layer + "\") (uuid \"z-" + net + layer + "\")"
           " (connect_pads (clearance 0.2)) (min_thickness 0.25) (fill yes)\n"
           " (polygon (pts " + kSquare + "))\n (filled_polygon (layer \"" + layer + "\") (pts " + fill + ")))\n";
}

KiCadPcb board(const std::string& body) {
    return read_kicad_pcb("(kicad_pcb (version 20260206) (generator \"pcbnew\") (general (thickness 1.6))\n"
                          "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n(setup)\n"
                          "(gr_rect (start -5 -5) (end 45 35) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n" + body + ")\n");
}

std::string cut(const MovableFills& fills, std::vector<Vec2> mm, const std::string& layer = "F.Cu",
                const std::string& net = "SIG") {
    for (Vec2& p : mm) p = {p.x * 1000.0, p.y * 1000.0};
    return fills.cut_by(layer, mm, 100.0, net, 200.0);
}

}  // namespace

TEST_CASE("Movable fills: only a fill that KiCad fills again can move", "[movable_fills]") {
    const auto moves = [](const std::string& text) {
        const KiCadPcb pcb = board(text);
        REQUIRE(pcb.zones.size() == 1);
        return MovableFills::moves(pcb, pcb.zones[0]);
    };
    CHECK(moves(zone(kSquare)));
    CHECK(moves(zone(kSquare, "(locked no)")));
    CHECK_FALSE(moves(zone(kSquare, "(locked yes)")));
    CHECK_FALSE(moves(zone(kSquare, "locked")));
    CHECK_FALSE(moves(zone(kSquare, "(locked (no))")));
    CHECK_FALSE(moves(zone(kSquare, "(attr (teardrop (type padvia)))")));
    CHECK_FALSE(moves(zone(kSquare, "(keepout (tracks not_allowed) (vias not_allowed))")));
}

TEST_CASE("Movable fills: a path that cuts a fill into two parts", "[movable_fills]") {
    const KiCadPcb pcb = board(zone(kSquare));
    const MovableFills fills(pcb);
    CHECK(cut(fills, {{20, -1}, {20, 21}}) == "GND");
    CHECK(cut(fills, {{20, -1}, {20, 10}}).empty());
    // The way past the end of the path must be as wide as the minimum width of the fill (0.25 mm).
    // The path takes 0.1 mm for its half width and 0.2 mm for the clearance.
    CHECK(cut(fills, {{20, -1}, {20, 19.2}}).empty());
    CHECK(cut(fills, {{20, -1}, {20, 19.55}}) == "GND");
    // A corner of the plane is a part too.
    CHECK(cut(fills, {{35, -1}, {35, 5}, {41, 5}}) == "GND");
    // Another layer, the own net of the fill, and a path beside the fill.
    CHECK(cut(fills, {{20, -1}, {20, 21}}, "B.Cu").empty());
    CHECK(cut(fills, {{20, -1}, {20, 21}}, "F.Cu", "GND").empty());
    CHECK(cut(fills, {{20, 25}, {30, 25}}).empty());
    CHECK(cut(MovableFills(board("")), {{20, -1}, {20, 21}}).empty());
}

TEST_CASE("Movable fills: a way around the path keeps the fill in one part", "[movable_fills]") {
    MovableFills fills(board(zone(kRing)));
    // One side of the ring is cut. The other side still joins the two ends.
    const std::vector<Vec2> left{{-1, 10}, {18, 10}}, right{{22, 10}, {41, 10}};
    CHECK(cut(fills, left).empty());
    CHECK(cut(fills, right).empty());
    // A copy keeps its own copper.
    MovableFills other = fills;
    other.add_copper("F.Cu", {-1000, 10000}, {18000, 10000}, 100.0, "OTHER", 200.0);
    CHECK(cut(other, right) == "GND");
    CHECK(cut(fills, right).empty());
    // Copper of the net of the fill, and copper on another layer, change nothing.
    fills.add_copper("F.Cu", {-1000, 10000}, {18000, 10000}, 100.0, "GND", 200.0);
    fills.add_copper("B.Cu", {-1000, 10000}, {18000, 10000}, 100.0, "OTHER", 200.0);
    CHECK(cut(fills, right).empty());
}

TEST_CASE("Movable fills: a track that is newer than the saved fill counts", "[movable_fills]") {
    const std::string track = "(segment (start 20 -1) (end 20 12) (width 0.2) (layer \"F.Cu\") (net \"OTHER\") (uuid \"s\"))\n";
    const std::string arc = "(arc (start 20 -1) (mid 20.5 5.5) (end 20 12) (width 0.2) (layer \"F.Cu\") (net \"OTHER\") (uuid \"a\"))\n";
    std::string vias;
    for (int i = 0; i < 27; ++i) {
        vias += "(via (at 20 " + std::to_string(-1.0 + 0.5 * i) + ") (size 0.4) (drill 0.2) (layers \"F.Cu\" \"B.Cu\")"
                " (net \"OTHER\") (uuid \"v" + std::to_string(i) + "\"))\n";
    }
    const std::vector<Vec2> path{{20, 21}, {20, 12.4}};
    CHECK(cut(MovableFills(board(zone(kSquare))), path).empty());
    for (const auto& copper : {track, arc, vias}) {
        CAPTURE(copper);
        CHECK(cut(MovableFills(board(zone(kSquare) + copper)), path) == "GND");
    }
}

TEST_CASE("Movable fills: a pocket between the fingers of a path is a part only with a pad or a via", "[movable_fills]") {
    const std::vector<Vec2> bump{{10, -1}, {10, 4}, {14, 4}, {14, -1}};
    CHECK(cut(MovableFills(board(zone(kSquare))), bump).empty());
    const std::string pad = "(footprint \"T:P\" (layer \"F.Cu\") (at 12 2) (property \"Reference\" \"J1\")"
                            " (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net \"GND\")))\n";
    const std::string via = "(via (at 12 2) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"GND\") (uuid \"v\"))\n";
    CHECK(cut(MovableFills(board(zone(kSquare) + pad)), bump) == "GND");
    CHECK(cut(MovableFills(board(zone(kSquare) + via)), bump) == "GND");
    // The pad of another net does not hold the pocket.
    std::string foreign = pad;
    foreign.replace(foreign.find("(net \"GND\")"), 11, "(net \"SIG\")");
    CHECK(cut(MovableFills(board(zone(kSquare) + foreign)), bump).empty());
}

TEST_CASE("Movable fills: the nets of the fills that a path enters", "[movable_fills]") {
    const MovableFills fills(board(zone(kRing) + zone("(xy 0 21) (xy 40 21) (xy 40 30) (xy 0 30)", "", "AUX") +
                                   zone(kSquare, "", "BACK", "B.Cu")));
    const auto entered = [&](std::vector<Vec2> mm, const std::string& net = "SIG") {
        for (Vec2& p : mm) p = {p.x * 1000.0, p.y * 1000.0};
        return fills.entered("F.Cu", mm, 100.0, net, 200.0);
    };
    CHECK(entered({{5, 18}, {5, 25}}) == std::vector<std::string>{"AUX", "GND"});
    CHECK(entered({{5, 18}, {5, 25}}, "AUX") == std::vector<std::string>{"GND"});
    CHECK(entered({{5, -0.2}, {9, -0.2}}) == std::vector<std::string>{"GND"});
    CHECK(entered({{5, -0.4}, {9, -0.4}}).empty());
    CHECK(entered({{19.5, 10}, {20.5, 10}}).empty());  // in the hole
    CHECK(MovableFills::refill_note("GND") ==
          "The new copper enters the zone fill of net 'GND'. Fill all zones again before you check DRC.");
}
