// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Incremental routing (plan item 6): what existing copper connects, what is removed, and how
// the router and the session writer use it.
#include <cmath>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <sstream>
#include <stdexcept>

#include "existing.hpp"
#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using detail::Removal;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}
int pad_of(const Board& b, const std::string& ref) {
    for (std::size_t i = 0; i < b.pads.size(); ++i)
        if (b.pads[i].ref == ref) return static_cast<int>(i);
    FAIL("no pad " << ref);
    return -1;
}
int net_of(const Board& b, const std::string& name) {
    const int n = b.net_index(name);
    REQUIRE(n >= 0);
    return n;
}
bool has_note(const RouteResult& r, const std::string& text) {
    return std::any_of(r.notes.begin(), r.notes.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
}
double wire_length(const NetRoute& n) {
    double len = 0;
    for (const auto& w : n.wires)
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) len += norm(w.pts[k + 1] - w.pts[k]);
    return len;
}
std::vector<uint8_t> flags(const Board& b, std::initializer_list<const char*> names) {
    std::vector<uint8_t> f(b.nets.size(), 0);
    for (const char* n : names) f[static_cast<std::size_t>(net_of(b, n))] = 1;
    return f;
}

// N1: T1-T2 by a track, T3 by a track ending on the middle of it (a T-junction). N2: S1 (top
// only) to T4 through a via and a bottom track. N3: two overlapping pads, no copper. N4: a
// track from T6 that overlaps N1's track (another net: a short, never a join); T7 alone.
BoardSpec joins() {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 5000},  {"TP1", "T2", 8000, 5000},   {"TP1", "T3", 5000, 8000},
               {"SMD1", "S1", 14000, 2000}, {"TP1", "T4", 17000, 5000},  {"SMD1", "S3", 11000, 8500},
               {"SMD1", "S4", 11700, 8500}, {"TP1", "T6", 5000, 1500},   {"TP1", "T7", 19000, 1500}};
    s.nets = {{"N1", {"T1-1", "T2-1", "T3-1"}}, {"N2", {"S1-1", "T4-1"}}, {"N3", {"S3-1", "S4-1"}}, {"N4", {"T6-1", "T7-1"}}};
    s.wiring = "    (wire (path F.Cu 250 2000 5000 8000 5000) (net N1))\n"
               "    (wire (path F.Cu 250 5000 8000 5000 5000) (net N1))\n"
               "    (wire (path F.Cu 250 14000 2000 14000 5000) (net N2))\n"
               "    (via \"Via[0-1]_600:300_um\" 14000 5000 (net N2))\n"
               "    (wire (path B.Cu 250 14000 5000 17000 5000) (net N2))\n"
               "    (wire (path F.Cu 250 5000 1500 5000 4900) (net N4))\n";
    return s;
}
}  // namespace

TEST_CASE("existing copper joins pads through tracks, vias, T-junctions and overlapping pads", "[incremental]") {
    Board b = read_dsn(make_dsn(joins()));
    const auto ec = detail::analyse_existing(b, {}, {});
    auto g = [&](const char* ref) { return ec.pad_group[static_cast<std::size_t>(pad_of(b, ref))]; };
    CHECK(g("T1") >= 0);
    CHECK(g("T2") == g("T1"));
    CHECK(g("T3") == g("T1"));   // through the T-junction
    CHECK(g("S1") >= 0);
    CHECK(g("T4") == g("S1"));   // top track, via, bottom track
    CHECK(g("S3") >= 0);
    CHECK(g("S4") == g("S3"));   // overlapping pads
    CHECK(g("T6") >= 0);         // its own track
    CHECK(g("T6") != g("T1"));   // overlapping another net's copper is a short, not a join
    CHECK(g("T7") == -1);
    for (const auto r : ec.seg_removed) CHECK(r == Removal::Kept);
    // The N4 track is in T6's group, not N1's.
    REQUIRE(ec.segs.size() == 5);
    CHECK(ec.seg_group[4] == g("T6"));
    CHECK(ec.seg_group[0] == g("T1"));
    CHECK(ec.via_group[0] == g("S1"));
}

TEST_CASE("existing copper connects on overlap and stays open when edges only touch", "[incremental]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 12000, 5000}, {"TP1", "T3", 2000, 2000},
               {"TP1", "T4", 12000, 2000}, {"TP1", "T5", 2000, 8000}, {"TP1", "T6", 12000, 8000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}, {"C", {"T5-1", "T6-1"}}};
    // A: two 250 um tracks overlapping by 1 um (connected in KiCad);
    // B: edges only touch at 250 um centre distance (open in KiCad);
    // C: 0.3 um gap past the edge (open in KiCad).
    s.wiring = "    (wire (path F.Cu 250 2000 5000 7000 5000) (net A))\n"
               "    (wire (path F.Cu 250 7249 5000 12000 5000) (net A))\n"
               "    (wire (path F.Cu 250 2000 2000 7000 2000) (net B))\n"
               "    (wire (path F.Cu 250 7250 2000 12000 2000) (net B))\n"
               "    (wire (path F.Cu 250 2000 8000 7000 8000) (net C))\n"
               "    (wire (path F.Cu 250 7250.3 8000 12000 8000) (net C))\n";
    Board b = read_dsn(make_dsn(s));
    const auto ec = detail::analyse_existing(b, {}, {});
    auto g = [&](const char* ref) { return ec.pad_group[static_cast<std::size_t>(pad_of(b, ref))]; };
    CHECK(g("T1") >= 0);
    CHECK(g("T2") == g("T1"));
    CHECK(g("T3") >= 0);
    CHECK(g("T4") >= 0);
    CHECK(g("T4") != g("T3"));
    CHECK(g("T5") >= 0);
    CHECK(g("T6") >= 0);
    CHECK(g("T6") != g("T5"));
}

namespace {
// A: T1-T2 complete, plus a stub off the middle (w1), a two-piece tail off T2 (w2), a closed
// loop touching nothing (w4), and T5's track into a via in A's bottom pour (w5, kept). B: a
// polyline T3-T4 that runs on past T4 and ends on a via (w3: first piece kept, rest dangling).
BoardSpec dangling() {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 12000, 5000}, {"TP1", "T3", 6000, 1500},
               {"TP1", "T4", 12000, 1500}, {"TP1", "T5", 14000, 9000}};
    s.nets = {{"A", {"T1-1", "T2-1", "T5-1"}}, {"B", {"T3-1", "T4-1"}}};
    s.extra_structure = "    (plane A (polygon B.Cu 0  17000 8000  19500 8000  19500 9800  17000 9800))\n";
    s.wiring = "    (wire (path F.Cu 250 3000 5000 12000 5000) (net A))\n"                         // w0
               "    (wire (path F.Cu 250 8000 5000 8000 8000) (net A))\n"                          // w1
               "    (wire (path F.Cu 250 12000 5000 15000 5000 15000 7000) (net A))\n"             // w2
               "    (wire (path F.Cu 250 6000 1500 12000 1500 16000 1500 16000 3000) (net B))\n"   // w3
               "    (wire (path F.Cu 250 1000 9000 2500 9000 2500 9500 1000 9500 1000 9000) (net A))\n"  // w4
               "    (wire (path F.Cu 250 14000 9000 18000 9000) (net A))\n"                       // w5
               "    (via \"Via[0-1]_600:300_um\" 16000 3000 (net B))\n"
               "    (via \"Via[0-1]_600:300_um\" 18000 9000 (net A))\n";
    return s;
}
}  // namespace

TEST_CASE("dangling copper is removed back to the first junction", "[incremental]") {
    Board b = read_dsn(make_dsn(dangling()));
    REQUIRE(b.fixed_wires.size() == 6);
    REQUIRE(b.fixed_vias.size() == 2);
    const auto ec = detail::analyse_existing(b, {}, flags(b, {"A", "B"}));
    auto removed_wire = [&](int w) {
        std::vector<Removal> out;
        for (std::size_t s = 0; s < ec.segs.size(); ++s)
            if (ec.segs[s].wire == w) out.push_back(ec.seg_removed[s]);
        return out;
    };
    using V = std::vector<Removal>;
    CHECK(removed_wire(0) == V{Removal::Kept});
    CHECK(removed_wire(1) == V{Removal::Dangling});                                         // stub off a track
    CHECK(removed_wire(2) == V{Removal::Dangling, Removal::Dangling});                      // tail off a pad
    CHECK(removed_wire(3) == V{Removal::Kept, Removal::Dangling, Removal::Dangling});       // run past a pad
    CHECK(removed_wire(4) == V(4, Removal::Dangling));                                      // island loop
    CHECK(removed_wire(5) == V{Removal::Kept});                                             // into a pour
    CHECK(ec.via_removed[0] == Removal::Dangling);
    CHECK(ec.via_removed[1] == Removal::Kept);
    auto g = [&](const char* ref) { return ec.pad_group[static_cast<std::size_t>(pad_of(b, ref))]; };
    CHECK(g("T2") == g("T1"));
    CHECK(g("T4") == g("T3"));
    CHECK(g("T5") >= 0);
    CHECK(g("T5") != g("T1"));  // a pour doesn't join pads: the fill may not reach them

    // Only the nets asked for are pruned.
    const auto only_b = detail::analyse_existing(b, {}, flags(b, {"B"}));
    for (std::size_t s = 0; s < only_b.segs.size(); ++s)
        if (only_b.segs[s].net == net_of(b, "A")) CHECK(only_b.seg_removed[s] == Removal::Kept);

    // The board less what was removed: w3 keeps its first piece, as a wire of its own.
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
    RouteResult res;
    detail::apply_removals(b, ec, wires, vias, res);
    REQUIRE(wires.size() == 3);
    CHECK(wires[0].pts.size() == 2);
    CHECK(wires[1].net == net_of(b, "B"));
    REQUIRE(wires[1].pts.size() == 2);
    CHECK(wires[1].pts[1].x == 12000);
    CHECK(wires[2].pts[0].x == 14000);
    REQUIRE(vias.size() == 1);
    CHECK(vias[0].pos.x == 18000);
    CHECK(res.fixed_wire_removed == std::vector<uint8_t>{0, 1, 1, 1, 1, 0});
    CHECK(res.fixed_via_removed == std::vector<uint8_t>{1, 0});
    REQUIRE(res.fixed_wire_kept_parts.size() == 1);
    CHECK(res.fixed_wire_kept_parts[0].first == 3);
    REQUIRE(res.removed_copper.size() == 2);
    CHECK(res.removed_copper[0].net == net_of(b, "A"));
    CHECK(res.removed_copper[0].why == "dangling");
    CHECK(res.removed_copper[0].segments == 1 + 2 + 4);
    CHECK(res.removed_copper[0].vias == 0);
    CHECK(res.removed_copper[1].segments == 2);
    CHECK(res.removed_copper[1].vias == 1);
    CHECK(res.removed_copper[1].length_um == 4000 + 1500);
}

TEST_CASE("removed copper at an absurd coordinate still has a finite length (review)", "[incremental]") {
    // A stub off the middle of a complete T1-T2 track, at right angles to it, running out to
    // 1e155: the square of its length overflows, and the report's length_mm must not become
    // "inf", which is not JSON.
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 12000, 5000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}};
    s.wiring = "    (wire (path F.Cu 250 3000 5000 12000 5000) (net A))\n"
               "    (wire (path F.Cu 250 8000 5000 8000 6000) (net A))\n";
    Board b = read_dsn(make_dsn(s));
    // Inject the extreme value after import to test the length calculation.
    b.fixed_wires.at(1).pts.at(1).y = 1e155;
    const auto ec = detail::analyse_existing(b, {}, flags(b, {"A"}));
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
    RouteResult res;
    detail::apply_removals(b, ec, wires, vias, res);
    REQUIRE(res.removed_copper.size() == 1);
    CHECK(res.removed_copper[0].segments == 1);
    CHECK(std::isfinite(res.removed_copper[0].length_um));
    CHECK(res.removed_copper[0].length_um > 9e154);
}

TEST_CASE("a stub whose end is the only bridge between its neighbours is kept (review)", "[incremental]") {
    // Two pads 0.4 mm apart; a 0.5 mm track runs from the gap's middle out to nowhere. Its end
    // cap is all that joins the pads.
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 5000, 5000}, {"SMD1", "S2", 6200, 5000}};
    s.nets = {{"N", {"S1-1", "S2-1"}}};
    s.wiring = "    (wire (path F.Cu 500 5600 5000 5600 8000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    const auto ec = detail::analyse_existing(b, {}, flags(b, {"N"}));
    REQUIRE(ec.segs.size() == 1);
    CHECK(ec.seg_removed[0] == Removal::Kept);
    CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "S1"))] == ec.pad_group[static_cast<std::size_t>(pad_of(b, "S2"))]);
    RouterOptions o = opts();
    o.drop_dangling = true;
    RouteResult r = route_board(b, o);
    CHECK(r.nets[0].connections_existing == 1);
    CHECK(r.nets[0].wires.empty());
    CHECK(r.removed_copper.empty());
    // A stub off a junction whose neighbours touch each other still goes: two pieces meeting
    // at a corner, and a third hanging off that corner.
    BoardSpec t;
    t.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 12000, 8000}};
    t.nets = {{"N", {"T1-1", "T2-1"}}};
    t.wiring = "    (wire (path F.Cu 250 3000 5000 12000 5000 12000 8000) (net N))\n"
               "    (wire (path F.Cu 250 12000 5000 15000 5000) (net N))\n";
    Board c = read_dsn(make_dsn(t));
    const auto ed = detail::analyse_existing(c, {}, flags(c, {"N"}));
    REQUIRE(ed.segs.size() == 3);
    CHECK(ed.seg_removed[0] == Removal::Kept);
    CHECK(ed.seg_removed[1] == Removal::Kept);
    CHECK(ed.seg_removed[2] == Removal::Dangling);
}

TEST_CASE("rerouted nets lose all their copper; nothing removed leaves the result empty", "[incremental]") {
    Board b = read_dsn(make_dsn(dangling()));
    const auto ec = detail::analyse_existing(b, flags(b, {"B"}), {});
    for (std::size_t s = 0; s < ec.segs.size(); ++s)
        CHECK(ec.seg_removed[s] == (ec.segs[s].net == net_of(b, "B") ? Removal::Rerouted : Removal::Kept));
    CHECK(ec.via_removed[0] == Removal::Rerouted);
    CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "T3"))] == -1);
    RouteResult res;
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
    detail::apply_removals(b, ec, wires, vias, res);
    REQUIRE(res.removed_copper.size() == 1);
    CHECK(res.removed_copper[0].why == "rerouted");
    CHECK(res.fixed_wire_kept_parts.empty());

    const auto none = detail::analyse_existing(b, {}, {});
    detail::apply_removals(b, none, wires, vias, res);
    CHECK(res.fixed_wire_removed.empty());
    CHECK(res.fixed_via_removed.empty());
    CHECK(res.removed_copper.empty());
    CHECK(wires.size() == b.fixed_wires.size());
    CHECK(vias.size() == b.fixed_vias.size());
}

TEST_CASE("a wire of one point, and copper of no net", "[incremental]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 12000, 5000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}};
    s.wiring = "    (wire (path F.Cu 250 3000 5000) (net A))\n"
               "    (wire (path F.Cu 250 5000 2000 9000 2000))\n";
    Board b = read_dsn(make_dsn(s));
    REQUIRE(b.fixed_wires.size() == 2);
    const auto ec = detail::analyse_existing(b, {}, flags(b, {"A"}));
    // The dot has no pieces: the session can't write it. The netless track is never removed or
    // grouped.
    REQUIRE(ec.segs.size() == 1);
    CHECK(ec.segs[0].wire == 1);
    CHECK(ec.seg_removed[0] == Removal::Kept);
    CHECK(ec.seg_group[0] == -1);
}

TEST_CASE("router: a one-point wire the session can't write joins nothing (review)", "[incremental][router]") {
    // Two pads 0.4 mm apart, bridged only by a single-point 0.5 mm wire.
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 5000, 5000}, {"SMD1", "S2", 6200, 5000}};
    s.nets = {{"N", {"S1-1", "S2-1"}}};
    s.wiring = "    (wire (path F.Cu 500 5600 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.nets[0].connections_existing == 0);
    CHECK(r.nets[0].complete());
    CHECK_FALSE(r.nets[0].wires.empty());
    CHECK(copper_connected(b, r, 0));
    std::ostringstream ses;
    write_ses(ses, b, r, "t.ses", "t.dsn");
    CHECK(ses.str().find("(wire (path F.Cu") != std::string::npos);
}

TEST_CASE("router: the public verifier checks against the copper the session keeps (review)", "[incremental][router][verify]") {
    // A's existing tracks wall the board on both layers; B can only cross once A is rerouted.
    BoardSpec s;
    s.comps = {{"TP1", "T1", 10000, 900}, {"TP1", "T2", 10000, 9100}, {"TP1", "T3", 3000, 5000}, {"TP1", "T4", 17000, 5000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
    s.wiring = "    (wire (path F.Cu 250 10000 900 10000 9100) (net A))\n"
               "    (wire (path B.Cu 250 10000 900 10000 9100) (net A))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    RouteResult walled = route_board(b, o);
    CHECK_FALSE(walled.nets[net_of(b, "B")].complete());
    o.reroute_nets = {"A"};
    RouteResult r = route_board(b, o);
    CHECK(r.nets[net_of(b, "A")].complete());
    CHECK(r.nets[net_of(b, "B")].complete());
    for (int n : {net_of(b, "A"), net_of(b, "B")}) CHECK(copper_connected(b, r, n, true));
    CHECK(verify_routes(b, r, o).empty());
    // The board as the session leaves it has no A copper but the new route.
    const Board kept = detail::board_as_written(b, r);
    CHECK(kept.fixed_wires.empty());
    CHECK(detail::board_as_written(b, walled).fixed_wires.size() == 2);
}

TEST_CASE("router: a pad existing copper joins is not reported unrouted (review)", "[incremental][router]") {
    BoardSpec s;
    // T3 is under a keepout on both layers: it has no terminal. (Off the board it would not be
    // counted at all: plan item 36.)
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 9000, 5000}, {"TP1", "T3", 16000, 5000}};
    s.nets = {{"N", {"T1-1", "T2-1", "T3-1"}}};
    s.extra_structure = "    (keepout \"\" (circle F.Cu 2400 16000 5000))\n    (keepout \"\" (circle B.Cu 2400 16000 5000))\n";
    s.wiring = "    (wire (path F.Cu 250 3000 5000 9000 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.explain_unrouted = true;
    RouteResult r = route_board(b, o);
    CHECK(r.nets[0].connections_existing == 1);
    CHECK(r.nets[0].connections_routed == 1);
    REQUIRE(r.nets[0].issues.size() == 1);
    CHECK(r.nets[0].issues[0].find("T3-1") != std::string::npos);
    CHECK(r.nets[0].issues[0].find("T2-1") == std::string::npos);
    for (const auto& e : r.nets[0].explain) CHECK(e.pad != "T2-1");
}

// ---------------------------------------------------------------- the router

TEST_CASE("router: a half-routed net gets only its missing connection", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 8000, 5000}, {"TP1", "T3", 15000, 5000}};
    s.nets = {{"N", {"T1-1", "T2-1", "T3-1"}}};
    s.wiring = "    (wire (path F.Cu 250 3000 5000 8000 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    REQUIRE(r.nets[0].connections == 2);
    CHECK(r.nets[0].connections_routed == 2);
    CHECK(r.nets[0].connections_existing == 1);
    CHECK(r.connections_existing == 1);
    CHECK(r.nets_complete == 1);
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(copper_connected(b, r, 0, /*existing=*/true));
    CHECK_FALSE(copper_connected(b, r, 0));  // the new copper alone doesn't join T1
    CHECK(wire_length(r.nets[0]) < 7000 + 1);  // T3 to the tree, nothing between T1 and T2
    CHECK(r.existing_violations.empty());

    // Off: every connection is routed again, the existing track only an obstacle.
    RouterOptions o = opts();
    o.incremental = 0;
    RouteResult again = route_board(b, o);
    CHECK(again.connections_existing == 0);
    CHECK(again.nets[0].connections_routed == 2);
    CHECK(copper_connected(b, again, 0));
    CHECK(wire_length(again.nets[0]) > 7000);
}

TEST_CASE("router: a new connection may join existing copper part-way", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 2000}, {"TP1", "T2", 18000, 2000}, {"TP1", "T3", 10000, 7000}};
    s.nets = {{"N", {"T1-1", "T2-1", "T3-1"}}};
    s.wiring = "    (wire (path F.Cu 250 2000 2000 18000 2000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.nets[0].connections_routed == 2);
    CHECK(r.nets[0].connections_existing == 1);
    CHECK(copper_connected(b, r, 0, true));
    CHECK(verify_routes(b, r, opts()).empty());
    // Straight down onto the track: about 5 mm, not the 9.4 mm to either pad.
    CHECK(wire_length(r.nets[0]) < 6000);
}

TEST_CASE("router: a net complete in existing copper is left alone", "[incremental][router]") {
    Board b = read_dsn(make_dsn(joins()));
    RouteResult r = route_board(b, opts());
    const int n1 = net_of(b, "N1"), n2 = net_of(b, "N2"), n3 = net_of(b, "N3");
    for (int n : {n1, n2, n3}) {
        CHECK(r.nets[n].complete());
        CHECK(r.nets[n].connections_existing == r.nets[n].connections);
        CHECK(r.nets[n].wires.empty());
        CHECK(r.nets[n].vias.empty());
    }
    // N4's track overlaps N1's: kept, and reported, with the short against N1.
    REQUIRE_FALSE(r.existing_violations.empty());
    bool short_n1 = false;
    for (const auto& v : r.existing_violations) short_n1 |= (v.net_a == net_of(b, "N4") && v.net_b == n1);
    CHECK(short_n1);
    CHECK(has_note(r, "existing copper: "));
}

TEST_CASE("router: an existing via is checked as copper, not against itself", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 4000, 5000}, {"TP1", "T2", 12000, 5000}};
    s.nets = {{"N", {"S1-1", "T2-1"}}};
    s.wiring = "    (wire (path F.Cu 250 4000 5000 8000 5000) (net N))\n"
               "    (via \"Via[0-1]_600:300_um\" 8000 5000 (net N))\n"
               "    (wire (path B.Cu 250 8000 5000 12000 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    CHECK(r.nets[0].complete());
    CHECK(r.nets[0].connections_existing == 1);
    CHECK(r.existing_violations.empty());
}

TEST_CASE("router: only the selected nets are routed", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 15000, 3000}, {"TP1", "T3", 3000, 7000}, {"TP1", "T4", 15000, 7000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
    Board b = read_dsn(make_dsn(s));
    const int a = net_of(b, "A"), bn = net_of(b, "B");

    RouterOptions o = opts();
    o.only_nets = {"A", "nonesuch"};
    RouteResult r = route_board(b, o);
    CHECK(r.nets_to_route == 1);
    CHECK(r.nets_not_selected == 1);
    CHECK(r.connections == 1);
    CHECK(r.nets[a].complete());
    CHECK(r.nets[bn].wires.empty());
    CHECK(r.nets[bn].connections == 0);
    CHECK(has_note(r, "--only-nets: no net named 'nonesuch'"));
    CHECK(has_note(r, "1 nets not selected"));

    o = opts();
    o.only_parts = {"T4", "X9"};
    r = route_board(b, o);
    CHECK(r.nets[a].wires.empty());
    CHECK(r.nets[bn].complete());
    CHECK(has_note(r, "--only-parts: no part 'X9'"));

    // reroute_nets always routes: B joins the selection.
    o = opts();
    o.only_nets = {"A"};
    o.reroute_nets = {"B", "ghost"};
    r = route_board(b, o);
    CHECK(r.nets_not_selected == 0);
    CHECK(r.nets[a].complete());
    CHECK(r.nets[bn].complete());
    CHECK(has_note(r, "--reroute-nets: no net named 'ghost'"));
}

TEST_CASE("router: rerouting preserves a lost pour landing only with a legal link", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 3000, 3000}, {"SMD1", "S2", 13000, 3000}};
    s.nets = {{"A", {"S1-1", "S2-1"}}};
    s.extra_structure = "    (plane A (polygon F.Cu 0  5500 6500  6500 6500  6500 7500  5500 7500))\n";
    s.wiring = "    (wire (path F.Cu 250 3000 3000 6000 7000 13000 3000) (net A))\n";
    bool expect_link = false, blocked = false;
    SECTION("the old landing connects to the replacement route") { expect_link = true; }
    SECTION("a new track already crosses the pour") {
        s.extra_structure = "    (plane A (polygon F.Cu 0  5500 2500  6500 2500  6500 7500  5500 7500))\n";
    }
    SECTION("a pad still touches the pour") {
        s.extra_structure = "    (plane A (polygon F.Cu 0  2500 3100  6500 3100  6500 7500  2500 7500))\n";
    }
    SECTION("the other bend is clear") {
        s.extra_structure += "    (keepout block (rect F.Cu 4800 4700 5300 5200))\n";
        expect_link = true;
    }
    SECTION("an intervening keepout blocks both bends") {
        s.extra_structure += "    (keepout block (rect F.Cu 1000 4500 10000 5500))\n";
        blocked = true;
    }
    SECTION("no inferred contact to an unrelated area") {
        s.wiring = "    (wire (path F.Cu 250 3000 3000 13000 3000) (net A))\n";
    }
    SECTION("a window excludes the old endpoint") {
        s.extra_structure.insert(s.extra_structure.rfind(')'), " (window (rect F.Cu 5700 6700 6300 7300))");
    }
    const Board b = read_dsn(make_dsn(s));
    REQUIRE(b.planes.size() == 1);
    auto o = opts();
    o.only_nets = o.reroute_nets = {"A"};
    o.threads = 1;
    const auto r = route_board(b, o);
    REQUIRE(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(copper_connected(b, r, 0));
    CHECK(verify_routes(b, r, o).empty());
    CHECK(has_note(r, "reconnected existing pour") == expect_link);
    CHECK(has_note(r, "could not reconnect existing pour") == blocked);
    const auto& wires = r.nets.at(0).wires;
    REQUIRE(wires.size() == (expect_link ? 2 : 1));
    if (expect_link) {
        const auto& link = wires.back();
        REQUIRE(link.pts.size() >= 2);
        CHECK(norm(link.pts.back() - Vec2{6000, 7000}) < kZeroGap);
        CHECK(dist_point_segment(link.pts.front(), wires[0].pts.front(), wires[0].pts.back()) < kZeroGap);
        o.threads = 4;
        std::ostringstream serial, parallel;
        write_ses(serial, b, r, "t.ses", "t.dsn");
        write_ses(parallel, b, route_board(b, o), "t.ses", "t.dsn");
        CHECK(serial.str() == parallel.str());
    }
}

TEST_CASE("router: a net not selected gets no plane fan-out either", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 6000, 5000}, {"SMD1", "S2", 12000, 5000}, {"TP1", "T3", 3000, 2000}, {"TP1", "T4", 15000, 2000}};
    s.nets = {{"GND", {"S1-1", "S2-1"}}, {"SIG", {"T3-1", "T4-1"}}};
    s.extra_structure = "    (plane GND (polygon B.Cu 0  500 500  19500 500  19500 9500  500 9500))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.skip_nets = {"GND"};
    RouteResult fan = route_board(b, o);
    CHECK_FALSE(fan.nets[net_of(b, "GND")].vias.empty());
    o.only_nets = {"SIG"};
    RouteResult r = route_board(b, o);
    CHECK(r.nets[net_of(b, "GND")].vias.empty());
    CHECK(r.nets[net_of(b, "GND")].wires.empty());
    CHECK(r.nets[net_of(b, "SIG")].complete());
    CHECK(r.nets_skipped == 0);
}

TEST_CASE("router: a fan-out pad already wired into the pour gets no second via (review)", "[incremental][router]") {
    // S1 has a track to a via into the bottom GND pour; S2 has nothing.
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 6000, 5000}, {"SMD1", "S2", 12000, 5000}};
    s.nets = {{"GND", {"S1-1", "S2-1"}}};
    s.extra_structure = "    (plane GND (polygon B.Cu 0  500 500  19500 500  19500 9500  500 9500))\n";
    s.wiring = "    (wire (path F.Cu 250 6000 5000 6000 7000) (net GND))\n"
               "    (via \"Via[0-1]_600:300_um\" 6000 7000 (net GND))\n";
    Board b = read_dsn(make_dsn(s));
    const int g = net_of(b, "GND");
    const auto ec = detail::analyse_existing(b, {}, {});
    REQUIRE(ec.pad_group[static_cast<std::size_t>(pad_of(b, "S1"))] >= 0);
    CHECK(ec.group_pour[static_cast<std::size_t>(ec.pad_group[static_cast<std::size_t>(pad_of(b, "S1"))])] == 1);
    RouterOptions o = opts();
    o.skip_nets = {"GND"};
    RouteResult r = route_board(b, o);
    CHECK(r.nets[g].connections == 2);
    CHECK(r.nets[g].connections_existing == 1);
    CHECK(r.nets[g].connections_routed == 2);
    REQUIRE(r.nets[g].vias.size() == 1);  // S2's only
    CHECK(norm(r.nets[g].vias[0].pos - Vec2{6000, 7000}) > 1000);
    // Not incremental: both pads get a fan-out, as before.
    o.incremental = 0;
    RouteResult full = route_board(b, o);
    CHECK(full.nets[g].connections_existing == 0);
    CHECK(full.nets[g].vias.size() == 2);
}

TEST_CASE("router: a cancelled run still reports the connections existing copper keeps (review)", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 12000, 5000}};
    s.nets = {{"N", {"T1-1", "T2-1"}}};
    s.wiring = "    (wire (path F.Cu 250 3000 5000 12000 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.cancel = [] { return true; };
    RouteResult r = route_board(b, o);
    REQUIRE(r.nets.size() == 1);
    CHECK(r.nets[0].connections == 1);
    CHECK(r.nets[0].connections_existing == 1);
    CHECK(r.nets[0].connections_routed == 1);
    CHECK(r.nets[0].complete());
}

TEST_CASE("router: rerouted nets are routed afresh, dangling copper dropped, the session says so", "[incremental][router][ses]") {
    Board b = read_dsn(make_dsn(dangling()));
    const int a = net_of(b, "A"), bn = net_of(b, "B");
    RouterOptions o = opts();
    o.drop_dangling = true;
    RouteResult r = route_board(b, o);
    CHECK(r.fixed_wire_removed == std::vector<uint8_t>{0, 1, 1, 1, 1, 0});
    CHECK(r.fixed_via_removed == std::vector<uint8_t>{1, 0});
    CHECK(has_note(r, "removed existing copper (dangling)"));
    // A: T1-T2 existing; T5's group joins them by a new connection.
    CHECK(r.nets[a].connections == 2);
    CHECK(r.nets[a].connections_existing == 1);
    CHECK(r.nets[a].complete());
    CHECK(r.nets[bn].complete());
    CHECK(r.nets[bn].wires.empty());
    for (int n : {a, bn}) CHECK(copper_connected(b, r, n, true));
    CHECK(verify_routes(b, r, o).empty());

    std::ostringstream ses;
    write_ses(ses, b, r, "t.ses", "t.dsn");
    const std::string text = ses.str();
    CHECK(text.find("80000 50000  80000 80000") == std::string::npos);     // w1, the stub
    CHECK(text.find("120000 50000  150000 50000") == std::string::npos);   // w2, the tail
    CHECK(text.find("60000 15000  120000 15000))") != std::string::npos);  // w3's kept piece alone
    CHECK(text.find("120000 15000  160000 15000") == std::string::npos);   // w3's tail
    CHECK(text.find("(via Via[0-1]_600:300_um 160000 30000)") == std::string::npos);  // and its via
    CHECK(text.find("10000 90000  25000 90000") == std::string::npos);     // w4, the island
    CHECK(text.find("140000 90000  180000 90000") != std::string::npos);  // w5
    CHECK(text.find("(via Via[0-1]_600:300_um 180000 90000)") != std::string::npos);

    // B rerouted: its copper goes, and it is routed from scratch.
    o.drop_dangling = false;
    o.reroute_nets = {"B"};
    RouteResult rr = route_board(b, o);
    CHECK(rr.nets[bn].connections_existing == 0);
    CHECK(rr.nets[bn].complete());
    CHECK_FALSE(rr.nets[bn].wires.empty());
    CHECK(copper_connected(b, rr, bn, true));
    REQUIRE(rr.removed_copper.size() == 1);
    CHECK(rr.removed_copper[0].why == "rerouted");
    CHECK(rr.removed_copper[0].segments == 3);
    CHECK(has_note(rr, "removed existing copper (rerouted)"));
}

TEST_CASE("router: a board without wiring routes exactly as before", "[incremental][router]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 3000, 5000}, {"TP1", "T2", 8000, 2000}, {"TP1", "T3", 15000, 7000}};
    s.nets = {{"N", {"T1-1", "T2-1", "T3-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouterOptions on = opts(), off = opts();
    on.incremental = 1;
    off.incremental = 0;
    RouteResult r1 = route_board(b, on), r0 = route_board(b, off);
    CHECK(r1.expansions == r0.expansions);
    std::ostringstream s1, s0;
    write_ses(s1, b, r1, "t.ses", "t.dsn");
    write_ses(s0, b, r0, "t.ses", "t.dsn");
    CHECK(s1.str() == s0.str());
    CHECK(r1.connections_existing == 0);
}

namespace {
Board manual_board() {
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 2000, 5000}, {"TP1", "T1", 12000, 5000}, {"TP1", "T2", 7000, 8000}};
    s.nets = {{"A", {"S1-1", "T1-1"}}, {"B", {"T2-1"}}};
    return read_dsn(make_dsn(s));
}

const std::string manual_json = R"({
    "schema_version":1,
    "paths":[
        {"net":"A","layer":"F.Cu","width_um":250,"points":[[2000,5000],[3250.1,5000],[4250.1,4000]],"locked":true},
        {"net":"A","layer":"F.Cu","width_um":250,"points":[[4250.1,4000],[7000,4000]],"locked":true},
        {"net":"A","layer":"B.Cu","width_um":250,"points":[[7000,4000],[11000,4000],[12000,5000]],"locked":true}
    ],
    "vias":[{"net":"A","padstack":"Via[0-1]_600:300_um","at":[7000,4000],"locked":true}]
})";
}  // namespace

TEST_CASE("checked manual paths and via join the pads and survive a local rip-up", "[incremental][manual][preroute]") {
    Board b = manual_board();
    SECTION("The through via has explicit bounds") {}
    SECTION("The through via has default bounds") {
        REQUIRE(b.vias.size() == 1);
        b.vias[0].top = b.vias[0].bot = 0;
    }
    detail::apply_preroute_json(b, manual_json, opts());
    REQUIRE(b.fixed_wires.size() == 3);
    REQUIRE(b.fixed_vias.size() == 1);
    const Box box{1000, 1000, 18000, 9000};
    const auto ec = detail::analyse_existing(b, flags(b, {"A"}), {}, {}, &box);
    CHECK(ec.pad_group[pad_of(b, "S1")] >= 0);
    CHECK(ec.pad_group[pad_of(b, "S1")] == ec.pad_group[pad_of(b, "T1")]);
    RouteResult r;
    r.nets.resize(b.nets.size());
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
    detail::apply_removals(b, ec, wires, vias, r);
    CHECK(r.removed_copper.empty());
    REQUIRE(wires.size() == 3);
    REQUIRE(vias.size() == 1);
    CHECK(copper_connected(b, r, net_of(b, "A"), true));
    RouteResult proposed;
    proposed.nets.resize(b.nets.size());
    for (const auto& w : wires) proposed.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : vias) proposed.nets[v.net].vias.push_back({v.padstack, v.pos});
    CHECK(verify_routes(manual_board(), proposed, opts()).empty());
    std::ostringstream session;
    write_ses(session, b, r, "manual.ses", "test.dsn");
    const auto text = session.str();
    CHECK(text.find("(path F.Cu 2500  20000 50000  32501 50000  42501 40000)") != std::string::npos);
    CHECK(text.find("(path F.Cu 2500  42501 40000  70000 40000)") != std::string::npos);
    CHECK(text.find("(path B.Cu 2500  70000 40000  110000 40000  120000 50000)") != std::string::npos);
    CHECK(text.find("(via Via[0-1]_600:300_um 70000 40000)") != std::string::npos);
}

TEST_CASE("manual copper errors identify the JSON field and commit nothing", "[incremental][manual][preroute]") {
    Board b = manual_board();
    auto reject = [&](const std::string& data, const std::string& path) {
        INFO(data);
        try {
            detail::apply_preroute_json(b, data, opts());
            FAIL("Accepted invalid copper");
        } catch (const std::invalid_argument& e) {
            CHECK(std::string(e.what()).starts_with(path + ":"));
        }
        CHECK(b.fixed_wires.empty());
        CHECK(b.fixed_vias.empty());
    };
    auto change = [&](const std::string& from, const std::string& to, const std::string& path) {
        auto json = manual_json;
        json.replace(json.find(from), from.size(), to);
        reject(json, path);
    };
    reject("{}", "$.schema_version");
    reject(R"({"schema_version":1,"paths":[],"vias":[]})", "$");
    change("version\":1", "version\":2", "$.schema_version");
    change("\"paths\":", "\"paths\":[],\"paths\":", "$.paths");
    change("\"net\":\"A\"", "\"net\":\"unknown\"", "$.paths[0].net");
    change("F.Cu", "F.Mask", "$.paths[0].layer");
    change("width_um", "width", "$.paths[0].width");
    change("250,", "0,", "$.paths[0].width_um");
    change("true", "false", "$.paths[0].locked");
    change("[3250.1,5000]", "[2000,5000]", "$.paths[0].points[1]");
    change("3250.1", "3250.01", "$.paths[0].points[1][0]");
    change("3250.1", "1e999", "$.paths[0].points[1][0]");
    change("3250.1", "\"x\"", "$.paths[0].points[1][0]");
    change("[3250.1,5000]", "[3250]", "$.paths[0].points[1]");
    change("[4250.1,4000]", "[-100,4000]", "$.paths[0].points[2]");
    change("600:300", "800:400", "$.vias[0].padstack");
    change("\"at\":[7000,4000]", "\"at\":[7000,8000]", "$.vias[0]");
    change("\"at\":[7000,4000]", "\"at\":[12000,5000]", "$.vias[0]");
    change("\"vias\":[{\"net\":\"A\"", "\"vias\":[{\"net\":\"B\"", "$.vias[0]");
    // Pad radius 800, half width 125, clearance 200. The last segment
    // passes 1115 um from the centre of T2. Its copper gap is 10 um too small.
    change("[4250.1,4000]", "[3250.1,6885],[10000,6885]", "$.paths[0].points[3]");
    change("\"net\":\"A\",\"layer\":\"B.Cu\"", "\"net\":\"B\",\"layer\":\"F.Cu\"", "$.paths[2].points[1]");
    change("250,", "3000000,", "$.paths[0].width_um");
    change("3250.1", "3000000", "$.paths[0].points[1][0]");
    change("[2000,5000],[3250.1,5000],[4250.1,4000]", "[2000,5000]", "$.paths[0].points");
    change("\"paths\":[", "\"paths\":null,\"other\":[", "$.other");
    reject(R"({"schema_version":1,"paths":[],"vias":null})", "$.vias");
    reject(R"({"schema_version":1,"paths":[null],"vias":[]})", "$.paths[0]");
    reject(R"({"schema_version":1,"paths":[],"vias":[{"locked":1}]})", "$.vias[0].locked");
    change("\"at\":[7000,4000]", "\"at\":[-100,4000]", "$.vias[0]");
    // An explicit single layer cannot connect the two sides. Legacy 0/0 means through.
    b.vias.front().layer_from = b.vias.front().layer_to = 0;
    reject(manual_json, "$.vias[0].padstack");
    b.nets[net_of(b, "A")].min_width = 260;
    reject(manual_json, "$.paths[0].width_um");
}

TEST_CASE("manual copper respects protection and existing copper", "[incremental][manual][preroute]") {
    Board b = manual_board();
    RouterOptions opt = opts();
    opt.protected_nets = {"A"};
    REQUIRE_THROWS_WITH(detail::apply_preroute_json(b, manual_json, opt), "$.paths[0].net: The net is protected.");
    opt.protected_nets.clear();
    b.fixed_wires.push_back({net_of(b, "B"), 0, 250, {{6000, 3000}, {6000, 5000}}});
    REQUIRE_THROWS_AS(detail::apply_preroute_json(b, manual_json, opt), std::invalid_argument);
    REQUIRE(b.fixed_wires.size() == 1);
    CHECK(b.fixed_wires.front().net == net_of(b, "B"));
    CHECK(b.fixed_vias.empty());
}

TEST_CASE("box rip-up keeps boundary, crossing, protected and other-net copper", "[incremental][manual][reroute_box]") {
    BoardSpec s = joins();
    s.wiring = R"(
        (wire (path F.Cu 250 1000 5000 3000 5000 7000 5000 9000 5000) (net N1))
        (wire (path F.Cu 250 500 6000 9500 6000) (net N1))
        (wire (path B.Cu 250 3000 4000 7000 4000) (net N1) (type protect))
        (wire (path B.Cu 250 3000 3000 7000 3000) (net N2))
        (via "Via[0-1]_600:300_um" 4000 3000 (net N1))
        (via "Via[0-1]_600:300_um" 4000 2000 (net N1))
        (via "Via[0-1]_600:300_um" 4000 8000 (net N1))
        (via "Via[0-1]_600:300_um" 6000 3000 (net N1) (type fix))
        (via "Via[0-1]_600:300_um" 5000 3000 (net N2))
    )";
    const Board b = read_dsn(make_dsn(s));
    const Box box{1000, 2000, 9000, 8000};
    const auto mask = flags(b, {"N1"});
    const auto ec = detail::analyse_existing(b, mask, {}, {}, &box);
    const auto keep = Removal::Kept, rip = Removal::Rerouted;
    CHECK(ec.seg_removed == std::vector<Removal>{keep, rip, keep, keep, keep, keep});
    CHECK(ec.via_removed == std::vector<Removal>{rip, keep, keep, keep, keep});
    RouteResult r;
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
    detail::apply_removals(b, ec, wires, vias, r);
    REQUIRE(r.removed_copper.size() == 1);
    CHECK(r.removed_copper[0].net == net_of(b, "N1"));
    CHECK(r.removed_copper[0].segments == 1);
    CHECK(r.removed_copper[0].vias == 1);
    REQUIRE(r.fixed_wire_kept_parts.size() == 2);
    CHECK(r.fixed_wire_kept_parts[0].second.pts.back().x == 3000);
    CHECK(r.fixed_wire_kept_parts[1].second.pts.front().x == 7000);
    detail::NetScopeFilter scope;
    scope.fixed_wire_ids = {"trace"};
    scope.fixed_via_ids = {"hole"};
    scope.locked_copper_ids = {"trace", "hole"};
    const auto guarded = detail::analyse_existing(b, mask, {}, scope, &box);
    CHECK(guarded.seg_removed[1] == keep);
    CHECK(guarded.via_removed[0] == keep);
}

TEST_CASE("box rip-up reconnects the two retained ends of a wire", "[incremental][existing][reroute_box]") {
    BoardSpec spec;
    spec.comps = {{"SMD1", "S1", 2000, 5000}, {"SMD1", "S2", 12000, 5000}};
    spec.nets = {{"A", {"S1-1", "S2-1"}}};
    spec.wiring = R"(
        (wire (path F.Cu 250 2000 5000 4000 5000 10000 5000 12000 5000) (net A))
        (via "Via[0-1]_600:300_um" 7000 5000 (net A))
    )";
    const Board b = read_dsn(make_dsn(spec));
    auto opt = opts();
    opt.only_nets = opt.reroute_nets = {"A"};
    opt.reroute_box = Box{3000, 4000, 11000, 6000};
    const auto result = route_board(b, opt);
    REQUIRE(result.fixed_wire_removed == std::vector<uint8_t>{1});
    REQUIRE(result.fixed_via_removed == std::vector<uint8_t>{1});
    REQUIRE(result.fixed_wire_kept_parts.size() == 2);
    const auto kept = detail::board_as_written(b, result);
    REQUIRE(kept.fixed_wires.size() == 2);
    CHECK(kept.fixed_wires.front().pts.back().x == 4000);
    CHECK(kept.fixed_wires.back().pts.front().x == 10000);
    CHECK(kept.fixed_vias.empty());
    CHECK(result.connections_existing == 0);
    CHECK(copper_connected(b, result, net_of(b, "A"), true));
    CHECK(verify_routes(b, result, opt).empty());
}

TEST_CASE("box edges keep millimetre DSN copper after conversion to micrometres", "[incremental][manual][reroute_box]") {
    // In binary floating point, 2.007 * 1000 rounds up and 4.004 * 1000 rounds down.
    const Board b = read_dsn(R"((pcb box.dsn (resolution mm 10000) (unit mm)
        (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))
            (boundary (path pcb 0 0 0 20 0 20 -10 0 -10 0 0))
            (via "Via[0-1]_600:300_um") (rule (width 0.25) (clearance 0.2)))
        (library (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 0.6)) (shape (circle B.Cu 0.6))))
        (network (net A (pins)) (net B (pins)))
        (wiring
            (wire (path F.Cu 0.25 2.007 -3 3 -3 4.004 -3) (net A))
            (wire (path B.Cu 0.25 2.5 -3 3 -3) (net B))
            (via "Via[0-1]_600:300_um" 3 -4.004 (net A))
            (via "Via[0-1]_600:300_um" 3 -2.007 (net A))
        )))");
    const auto mask = flags(b, {"A"});
    auto check = [&](Box box, Removal expected) {
        const auto ec = detail::analyse_existing(b, mask, {}, {}, &box);
        CHECK(ec.seg_removed == std::vector<Removal>{expected, expected, Removal::Kept});
        CHECK(ec.via_removed == std::vector<Removal>{expected, expected});
    };
    check({2007, -4004, 4004, -2007}, Removal::Kept);
    check({2006.9, -4004.1, 4004.1, -2006.9}, Removal::Rerouted);
    check({2007.1, -4003.9, 4003.9, -2007.1}, Removal::Kept);
}

TEST_CASE("A default through via joins both layers after normalization", "[existing][incremental][item576]") {
    BoardSpec spec;
    spec.comps = {{"SMD1", "S1", 2000, 5000}, {"SMD1", "S2", 12000, 5000}};
    spec.nets = {{"A", {"S1-1", "S2-1"}}};
    Board b = read_dsn(make_dsn(spec));
    const int n = net_of(b, "A");
    b.pads[pad_of(b, "S2")].copper.front().layer = 1;
    b.vias = {{"through", 600, 300}};
    b.fixed_vias = {{n, 0, {7000, 5000}}};
    b.fixed_wires = {{n, 0, 250, {{2000, 5000}, {7000, 5000}}, true},
                     {n, 1, 250, {{7001, 5000}, {12000, 5000}}}};
    REQUIRE(detail::normalize_existing_copper(b).endpoints_snapped_to_via == 1);
    auto options = opts();
    options.drop_dangling = true;
    options.threads = 2;
    const auto result = route_board(b, options);
    CHECK(result.connections_existing == 1);
    CHECK(result.removed_copper.empty());
    CHECK(copper_connected(b, result, n, true));
    CHECK(verify_routes(b, result, options).empty());
    options.threads = 1;
    std::ostringstream serial, parallel;
    write_ses(parallel, b, result, "t.ses", "t.dsn");
    write_ses(serial, b, route_board(b, options), "t.ses", "t.dsn");
    CHECK(serial.str() == parallel.str());
}
