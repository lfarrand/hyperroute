// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 65 (PR 2): existing-copper load normalization (sub-micron endpoint snapping,
// hand-drawn T-joint splitting, closed-ring walk guard), NetScopeFilter include/exclude/
// protected/locked-copper guards, and edge-connector / castellated-pad outline keepout windows.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "existing.hpp"
#include "fixtures.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using detail::EdgePadOutlineWindow;
using detail::ExistingNormalizeOptions;
using detail::ExistingNormalizeStats;
using detail::NetScopeFilter;
using detail::Removal;
using detail::StaticChecker;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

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

std::vector<uint8_t> net_flags(const Board& b, std::initializer_list<const char*> names) {
    std::vector<uint8_t> f(b.nets.size(), 0);
    for (const char* n : names) f[static_cast<std::size_t>(net_of(b, n))] = 1;
    return f;
}

Board minimal_board(int layers = 2) {
    Board b;
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 10000}, {0, 10000}}};
    b.layers.push_back({"F.Cu", false});
    if (layers >= 2) b.layers.push_back({"B.Cu", false});
    if (layers >= 4) {
        b.layers.push_back({"In1.Cu", false});
        b.layers.push_back({"In2.Cu", false});
    }
    b.vias.push_back({"Via600", 600.0, 300.0, 0, layers - 1});
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    return b;
}

int add_net(Board& b, const std::string& name) {
    Net n;
    n.name = name;
    n.width = b.default_width;
    n.clearance = b.default_clearance;
    n.via = 0;
    const int idx = static_cast<int>(b.nets.size());
    b.nets.push_back(std::move(n));
    return idx;
}

int add_pad(Board& b, const std::string& ref, const std::string& pin, int net, Vec2 pos, int layer, Shape shape) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    p.copper.push_back({layer, std::move(shape)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    return idx;
}

}  // namespace

// ---------------------------------------------------------------- existing-copper snapping

TEST_CASE("normalize_existing_copper snaps sub-micron off-center trace ends to pads, vias and wires, not across gaps",
          "[existing_normalize][existing][normalize]") {
    Board b = minimal_board(2);
    // Micro-scale fixture (0.2 um pads / traces): use matching 0.5 um clearance so the foreign
    // pad F1 at 1.0 um (0.7 um copper gap) is legal and tests same-net filtering rather than DRC.
    b.default_clearance = 0.5;
    const int net_a = add_net(b, "NET_A");
    const int net_b = add_net(b, "NET_B");

    // Micro-pads (radius 0.2 um) + thin traces (width 0.2 um) so a 1.5 um offset genuinely breaks
    // union-find connectivity before normalization (0.2 + 0.1 + 0.5 = 0.8 < 1.5), and connects
    // cleanly after snapping; a 5.0 um true gap must remain disconnected.
    const int p_a1 = add_pad(b, "A1", "1", net_a, {2000, 5000}, 0, Shape::circle({2000, 5000}, 0.2));
    const int p_a2 = add_pad(b, "A2", "1", net_a, {8000, 5000}, 0, Shape::circle({8000, 5000}, 0.2));
    const int p_b1 = add_pad(b, "B1", "1", net_b, {2000, 2000}, 0, Shape::circle({2000, 2000}, 0.2));
    const int p_b2 = add_pad(b, "B2", "1", net_b, {8000, 2000}, 0, Shape::circle({8000, 2000}, 0.2));
    // Unrelated foreign pad 1.0 um from NET_A's trace end, and a B.Cu-only pad of NET_A 1.0 um
    // from an F.Cu trace end: neither may ever be snapped to.
    add_pad(b, "F1", "1", net_b, {5000, 5001.0}, 0, Shape::circle({5000, 5001.0}, 0.2));
    add_pad(b, "A3_BOT", "1", net_a, {5000, 4999.0}, 1, Shape::circle({5000, 4999.0}, 0.2));

    // NET_A wire 0: 0.5 um off A1 -> (5000, 5000); wire 1: (5001.5, 5000) -> 1.5 um off A2.
    b.fixed_wires.push_back({net_a, 0, 0.2, {{2000.5, 5000.0}, {5000.0, 5000.0}}});
    b.fixed_wires.push_back({net_a, 0, 0.2, {{5001.5, 5000.0}, {7998.5, 5000.0}}});
    // NET_B wire 2: 5.0 um gap from B1 -> B2 (must NOT snap).
    b.fixed_wires.push_back({net_b, 0, 0.2, {{2005.0, 2000.0}, {8000.0, 2000.0}}});
    // Netless wire and single-point wire (must be untouched).
    b.fixed_wires.push_back({-1, 0, 250.0, {{2000.5, 5000.0}, {3000.0, 5000.0}}});
    b.fixed_wires.push_back({net_a, 0, 250.0, {{2000.5, 5000.0}}});

    // Before normalization: A1 (0.2 um copper gap) and A2 (1.2 um copper gap) are both
    // unconnected in union-find because neither overlaps a wire.
    const auto before = detail::analyse_existing(b, {}, {});
    CHECK(before.pad_group[static_cast<std::size_t>(p_a1)] == -1);
    CHECK(before.pad_group[static_cast<std::size_t>(p_a2)] == -1);
    CHECK(before.pad_group[static_cast<std::size_t>(p_b1)] == -1);

    ExistingNormalizeOptions opt;
    opt.snap_tolerance_um = 2.0;
    const ExistingNormalizeStats st = detail::normalize_existing_copper(b, opt);
    CHECK(st.endpoints_snapped_to_pad == 2);
    CHECK(st.endpoints_snapped_to_wire == 1);
    CHECK(st.endpoints_snapped_to_via == 0);
    // Exact coordinates snapped cleanly.
    CHECK(b.fixed_wires[0].pts.front().x == 2000.0);
    CHECK(b.fixed_wires[0].pts.back().x == 5000.0);
    CHECK(b.fixed_wires[0].pts.back().y == 5000.0);  // NOT pulled to F1 or A3_BOT
    CHECK(b.fixed_wires[1].pts.front().x == 5000.0);
    CHECK(b.fixed_wires[1].pts.back().x == 8000.0);
    // 5.0 um true gap NOT snapped.
    CHECK(b.fixed_wires[2].pts.front().x == 2005.0);
    // Netless wire untouched.
    CHECK(b.fixed_wires[3].pts.front().x == 2000.5);

    // After normalization: union-find connects A1 and A2, while B1 remains disconnected from B2.
    const auto after = detail::analyse_existing(b, {}, {});
    CHECK(after.pad_group[static_cast<std::size_t>(p_a1)] >= 0);
    CHECK(after.pad_group[static_cast<std::size_t>(p_a1)] == after.pad_group[static_cast<std::size_t>(p_a2)]);
    CHECK(after.pad_group[static_cast<std::size_t>(p_b1)] == -1);
    CHECK(after.pad_group[static_cast<std::size_t>(p_b2)] >= 0);

    // Idempotent on second call.
    const ExistingNormalizeStats second = detail::normalize_existing_copper(b, opt);
    CHECK(second.endpoints_snapped_to_pad == 0);
    CHECK(second.endpoints_snapped_to_wire == 0);
    CHECK(second.endpoints_snapped_to_via == 0);
}

TEST_CASE("normalize_existing_copper snaps to vias, respects anchored endpoints, and guards disabled tolerance",
          "[existing_normalize][existing][normalize]") {
    Board b = minimal_board(4);
    ViaPadstack blind_vp;
    blind_vp.name = "Blind23";
    blind_vp.diameter = 500.0;
    blind_vp.drill = 200.0;
    blind_vp.top = 2;
    blind_vp.bot = 3;
    blind_vp.kind = ViaKind::Blind;
    blind_vp.layer_from = 2;
    blind_vp.layer_to = 3;
    b.vias.push_back(std::move(blind_vp));  // only layers 2..3
    const int n = add_net(b, "SIG");
    add_pad(b, "P1", "1", n, {2000, 5000}, 0, Shape::circle({2000, 5000}, 400));
    b.fixed_vias.push_back({n, 0, {6000, 5000}});     // through via (layers 0..3)
    b.fixed_vias.push_back({n, 1, {10000, 5000}});    // blind via (layers 2..3 only)

    // Wire 0 ends 1.2 um off through via; wire 1 on F.Cu ends 1.0 um off blind via (wrong span);
    // wire 2 starts 1.5 um off wire 3's anchored pad end (wire 2 < wire 3, tests anchored-first pass).
    b.fixed_wires.push_back({n, 0, 250.0, {{3000, 5000}, {6001.2, 5000}}});
    b.fixed_wires.push_back({n, 0, 250.0, {{8000, 5000}, {10001.0, 5000}}});
    b.fixed_wires.push_back({n, 0, 250.0, {{2001.5, 5000}, {2500, 5000}}});
    b.fixed_wires.push_back({n, 0, 250.0, {{2000.0, 5000}, {2000, 7000}}});

    ExistingNormalizeOptions zero;
    zero.snap_tolerance_um = 0.0;
    zero.split_t_joints = false;
    const ExistingNormalizeStats noop = detail::normalize_existing_copper(b, zero);
    CHECK(noop.endpoints_snapped_to_pad == 0);
    CHECK(noop.endpoints_snapped_to_via == 0);
    CHECK(noop.endpoints_snapped_to_wire == 0);

    ExistingNormalizeOptions opt;
    opt.snap_tolerance_um = 2.0;
    opt.split_t_joints = false;
    const ExistingNormalizeStats st = detail::normalize_existing_copper(b, opt);
    CHECK(st.endpoints_snapped_to_via == 1);
    CHECK(b.fixed_wires[0].pts.back().x == 6000.0);
    CHECK(b.fixed_wires[1].pts.back().x == 10001.0);  // blind via does not span F.Cu
    // Wire 2 snapped cleanly to pad P1 at (2000, 5000).
    CHECK(b.fixed_wires[2].pts.front().x == 2000.0);

    // Explicitly test Pass 2 anchored-wire-first snapping when wire 2 is NOT within snap_tol of a
    // pad, but IS within snap_tol of wire 3 which WAS anchored to a pad (2.0 um away from pad).
    Board b2 = minimal_board(2);
    const int m = add_net(b2, "M");
    add_pad(b2, "P1", "1", m, {2000, 5000}, 0, Shape::circle({2000, 5000}, 400));
    b2.fixed_wires.push_back({m, 0, 250.0, {{2001.8, 5000}, {4000, 5000}}});  // wire 0: 1.8 um from pad
    b2.fixed_wires.push_back({m, 0, 250.0, {{2000.0, 5000}, {2000, 7000}}});  // wire 1: exact on pad
    ExistingNormalizeOptions opt2;
    opt2.snap_tolerance_um = 1.5;
    opt2.split_t_joints = false;
    // Set wire 0 at 2.2 um from pad (not anchored) and wire 1 at 1.2 um from pad (snaps to 2000);
    // wait: after wire 1 snaps to 2000, distance from 2002.2 to 2000 is 2.2 > 1.5. Use 2001.0 & 2002.4
    // with pad at 2000 -> wire 1 snaps to 2000. Instead put wire 0 at (2001.4, 5000) on a via-less
    // net, or test anchored snap with tolerance 2.0 where wire 0 is 2.0 from anchored wire 1:
    b2.fixed_wires[0].pts.front() = {2001.9, 5000.0};
    b2.fixed_wires[1].pts.front() = {2001.0, 5000.0};
    b2.pads[0].pos = {2000.0, 5000.0};
    // Wire 1 is 1.0 <= 1.5 from pad -> snaps to 2000.0 (anchored). Wire 0 is 1.9 > 1.5 from pad
    // AND 1.9 > 1.5 from 2000.0 -> does NOT chain-snap across 1.9 > 1.5!
    const ExistingNormalizeStats st2 = detail::normalize_existing_copper(b2, opt2);
    CHECK(st2.endpoints_snapped_to_pad == 1);
    CHECK(st2.endpoints_snapped_to_wire == 0);
    CHECK(b2.fixed_wires[1].pts.front().x == 2000.0);
    CHECK(b2.fixed_wires[0].pts.front().x == 2001.9);
}

// ---------------------------------------------------------------- hand-drawn T-joint splitting

TEST_CASE("split_existing_t_joints splits host segments at wire and via junctions so drop_dangling trims dead branches",
          "[existing_normalize][existing][normalize]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 7000, 8500}, {"TP1", "T3", 14000, 2000}};
    s.nets = {{"N", {"T1-1", "T2-1"}}, {"M", {"T3-1"}}};
    // Hand-drawn horizontal track runs from T1 (2000, 5000) past the T-junction (7000, 5000) to a
    // dead end at (14000, 5000). Vertical branch from T2 (7000, 8500) lands strictly in its
    // interior at (7000, 5000). A foreign net M track ending at (10000, 5000) must NOT split N.
    s.wiring = "    (wire (path F.Cu 250 2000 5000 14000 5000) (net N))\n"
               "    (wire (path F.Cu 250 7000 8500 7000 5000) (net N))\n"
               "    (wire (path F.Cu 250 14000 2000 10000 5000) (net M))\n";
    Board b = read_dsn(make_dsn(s));

    // Before splitting, w0 is a single segment so drop_dangling cannot trim the dead right tail.
    REQUIRE(b.fixed_wires[0].pts.size() == 2);
    const auto before = detail::analyse_existing(b, {}, net_flags(b, {"N"}));
    REQUIRE(before.segs.size() == 3);
    CHECK(before.seg_removed[0] == Removal::Kept);

    // Split T-joints: w0 splits deterministically at (7000, 5000) into 2 explicit segments.
    const ExistingNormalizeStats st = detail::split_existing_t_joints(b);
    CHECK(st.t_joints_split == 1);
    CHECK(st.segments_added == 1);
    REQUIRE(b.fixed_wires[0].pts.size() == 3);
    CHECK(b.fixed_wires[0].pts[1].x == 7000.0);
    CHECK(b.fixed_wires[0].pts[1].y == 5000.0);

    // Idempotent when called again.
    const ExistingNormalizeStats again = detail::split_existing_t_joints(b);
    CHECK(again.t_joints_split == 0);
    CHECK(again.segments_added == 0);

    // Now drop_dangling trims ONLY the dead branch (7000,5000)->(14000,5000) and keeps the T-joint!
    const auto after = detail::analyse_existing(b, {}, net_flags(b, {"N"}));
    REQUIRE(after.segs.size() == 4);
    CHECK(after.seg_removed[0] == Removal::Kept);      // (2000,5000) -> (7000,5000)
    CHECK(after.seg_removed[1] == Removal::Dangling);  // (7000,5000) -> (14000,5000) dead tail
    CHECK(after.seg_removed[2] == Removal::Kept);      // (7000,8500) -> (7000,5000) branch
    CHECK(after.pad_group[static_cast<std::size_t>(pad_of(b, "T1"))] >= 0);
    CHECK(after.pad_group[static_cast<std::size_t>(pad_of(b, "T1"))] ==
          after.pad_group[static_cast<std::size_t>(pad_of(b, "T2"))]);
}

TEST_CASE("split_existing_t_joints splits at same-net vias and multiple interior junctions in sorted order",
          "[existing_normalize][existing][normalize]") {
    BoardSpec s;
    s.comps = {{"SMD1", "S1", 2000, 5000}, {"TP1", "T2", 12000, 8000}, {"TP1", "T3", 6000, 8000}};
    s.nets = {{"N", {"S1-1", "T2-1", "T3-1"}}};
    // Host wire runs past both the branch at x=6000 and the via at x=12000 to dead end x=17000.
    // Branches/vias are declared out of x-order to verify deterministic sorted split order.
    s.wiring = "    (wire (path F.Cu 250 2000 5000 17000 5000) (net N))\n"
               "    (via \"Via[0-1]_600:300_um\" 12000 5000 (net N))\n"
               "    (wire (path B.Cu 250 12000 5000 12000 8000) (net N))\n"
               "    (wire (path F.Cu 250 6000 8000 6000 5000.2) (net N))\n";
    Board b = read_dsn(make_dsn(s));

    // Negative / NaN tolerance is a safe no-op.
    CHECK(detail::split_existing_t_joints(b, -1.0).t_joints_split == 0);
    CHECK(detail::split_existing_t_joints(b, std::numeric_limits<double>::quiet_NaN()).t_joints_split == 0);

    const ExistingNormalizeStats st = detail::normalize_existing_copper(b);
    CHECK(st.t_joints_split == 2);
    REQUIRE(b.fixed_wires[0].pts.size() == 4);
    CHECK(b.fixed_wires[0].pts[1].x == 6000.0);
    CHECK(b.fixed_wires[0].pts[2].x == 12000.0);
    CHECK(b.fixed_wires[0].pts[3].x == 17000.0);

    const auto ec = detail::analyse_existing(b, {}, net_flags(b, {"N"}));
    CHECK(ec.seg_removed[0] == Removal::Kept);      // 2000 -> 6000
    CHECK(ec.seg_removed[1] == Removal::Kept);      // 6000 -> 12000
    CHECK(ec.seg_removed[2] == Removal::Dangling);  // 12000 -> 17000 dead tail
    CHECK(ec.via_removed[0] == Removal::Kept);
    CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "S1"))] ==
          ec.pad_group[static_cast<std::size_t>(pad_of(b, "T2"))]);
    CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "S1"))] ==
          ec.pad_group[static_cast<std::size_t>(pad_of(b, "T3"))]);
}

// ---------------------------------------------------------------- closed-ring walk guard

TEST_CASE("closed-ring walk guard handles standalone, 1-pad, 2-pad, figure-8, nested, and large rings in O(V+E)",
          "[existing_normalize][existing][normalize]") {
    SECTION("standalone dead ring and 1-pad attached ring are pruned; 2-pad ring is kept") {
        BoardSpec s;
        s.comps = {{"TP1", "T1", 2000, 2000}, {"TP1", "T2", 2000, 8000}, {"TP1", "T3", 10000, 8000}};
        s.nets = {{"DEAD", {"T1-1"}}, {"JOIN", {"T2-1", "T3-1"}}};
        s.wiring =
            // w0: standalone dead ring on DEAD (0 pads)
            "    (wire (path F.Cu 250 14000 1000 16000 1000 16000 3000 14000 3000 14000 1000) (net DEAD))\n"
            // w1: closed ring attached to 1 pad T1 on DEAD (0 pours)
            "    (wire (path F.Cu 250 2000 2000 5000 2000 5000 4000 2000 4000 2000 2000) (net DEAD))\n"
            // w2: closed ring joining 2 pads T2 and T3 on JOIN
            "    (wire (path F.Cu 250 2000 8000 10000 8000 10000 6000 2000 6000 2000 8000) (net JOIN))\n";
        Board b = read_dsn(make_dsn(s));
        const auto ec = detail::analyse_existing(b, {}, net_flags(b, {"DEAD", "JOIN"}));
        for (std::size_t i = 0; i < ec.segs.size(); ++i) {
            if (ec.segs[i].wire == 0 || ec.segs[i].wire == 1) CHECK(ec.seg_removed[i] == Removal::Dangling);
            else CHECK(ec.seg_removed[i] == Removal::Kept);
        }
        CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "T1"))] == -1);
        CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "T2"))] >= 0);
        CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "T2"))] ==
              ec.pad_group[static_cast<std::size_t>(pad_of(b, "T3"))]);
    }

    SECTION("figure-8 double ring: pads on opposite lobes keep both; dead lobe hanging off valid lobe is pruned") {
        // Case A: T1 on left lobe, T2 on right lobe -> both lobes connect T1 and T2 -> all kept.
        BoardSpec both;
        both.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 14000, 5000}};
        both.nets = {{"N", {"T1-1", "T2-1"}}};
        both.wiring =
            "    (wire (path F.Cu 250 2000 5000 8000 5000 8000 8000 2000 8000 2000 5000) (net N))\n"
            "    (wire (path F.Cu 250 8000 5000 14000 5000 14000 2000 8000 2000 8000 5000) (net N))\n";
        Board b_both = read_dsn(make_dsn(both));
        const auto ec_both = detail::analyse_existing(b_both, {}, net_flags(b_both, {"N"}));
        REQUIRE(ec_both.segs.size() == 8);
        for (Removal r : ec_both.seg_removed) CHECK(r == Removal::Kept);
        CHECK(ec_both.pad_group[0] == ec_both.pad_group[1]);

        // Case B: T1 and T2 both on left lobe, right lobe has 0 pads and 0 pours -> right lobe pruned!
        BoardSpec one;
        one.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 2000, 8000}};
        one.nets = {{"N", {"T1-1", "T2-1"}}};
        one.wiring =
            "    (wire (path F.Cu 250 2000 5000 8000 5000 8000 8000 2000 8000 2000 5000) (net N))\n"
            "    (wire (path F.Cu 250 8000 5000 14000 5000 14000 2000 8000 2000 8000 5000) (net N))\n";
        Board b_one = read_dsn(make_dsn(one));
        const auto ec_one = detail::analyse_existing(b_one, {}, net_flags(b_one, {"N"}));
        REQUIRE(ec_one.segs.size() == 8);
        for (std::size_t i = 0; i < 4; ++i) CHECK(ec_one.seg_removed[i] == Removal::Kept);
        for (std::size_t i = 4; i < 8; ++i) CHECK(ec_one.seg_removed[i] == Removal::Dangling);
        CHECK(ec_one.pad_group[0] >= 0);
        CHECK(ec_one.pad_group[0] == ec_one.pad_group[1]);
    }

    SECTION("chained dead rings off a stem peel cleanly back to the valid T1-T2 route") {
        BoardSpec s;
        s.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 16000, 5000}};
        s.nets = {{"N", {"T1-1", "T2-1"}}};
        // Main route split at (8000, 5000), stem up to (8000, 6500), Ring A, then Ring B.
        s.wiring =
            "    (wire (path F.Cu 250 2000 5000 8000 5000 16000 5000) (net N))\n"                       // w0: 2 segs kept
            "    (wire (path F.Cu 250 8000 5000 8000 6500) (net N))\n"                                   // w1: stem
            "    (wire (path F.Cu 250 8000 6500 10000 6500 10000 8000 8000 8000 8000 6500) (net N))\n"   // w2: Ring A
            "    (wire (path F.Cu 250 10000 8000 12000 8000 12000 9500 10000 9500 10000 8000) (net N))\n";  // w3: Ring B
        Board b = read_dsn(make_dsn(s));
        const auto ec = detail::analyse_existing(b, {}, net_flags(b, {"N"}));
        for (std::size_t i = 0; i < ec.segs.size(); ++i) {
            if (ec.segs[i].wire == 0) CHECK(ec.seg_removed[i] == Removal::Kept);
            else CHECK(ec.seg_removed[i] == Removal::Dangling);
        }
        CHECK(ec.pad_group[0] >= 0);
        CHECK(ec.pad_group[0] == ec.pad_group[1]);
    }

    SECTION("dead ring with a via is pruned; locked dead ring and bridge ring are preserved") {
        // Dead lobe containing a via on its far corner: both lobe segments and via are pruned.
        BoardSpec via_lobe;
        via_lobe.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 2000, 8000}};
        via_lobe.nets = {{"N", {"T1-1", "T2-1"}}};
        via_lobe.wiring =
            "    (wire (path F.Cu 250 2000 5000 8000 5000 8000 8000 2000 8000 2000 5000) (net N))\n"
            "    (wire (path F.Cu 250 8000 5000 14000 5000 14000 2000 8000 2000 8000 5000) (net N))\n"
            "    (via \"Via[0-1]_600:300_um\" 14000 2000 (net N))\n";
        Board bv = read_dsn(make_dsn(via_lobe));
        const auto ecv = detail::analyse_existing(bv, {}, net_flags(bv, {"N"}));
        for (std::size_t i = 0; i < 4; ++i) CHECK(ecv.seg_removed[i] == Removal::Kept);
        for (std::size_t i = 4; i < 8; ++i) CHECK(ecv.seg_removed[i] == Removal::Dangling);
        CHECK(ecv.via_removed[0] == Removal::Dangling);

        // Locking the dead lobe wire keeps the entire dead lobe intact.
        NetScopeFilter lock_lobe;
        lock_lobe.fixed_wire_ids = {"w-lobe1", "w-lobe2-locked"};
        lock_lobe.locked_copper_ids = {"w-lobe2-locked"};
        const auto ecv_locked = detail::analyse_existing(bv, {}, net_flags(bv, {"N"}), lock_lobe);
        for (Removal r : ecv_locked.seg_removed) CHECK(r == Removal::Kept);

        // Bridge ring: two pads 400 um apart bridged ONLY by a 2-segment closed loop whose corner
        // end cap spans the gap between S1 and S2 -> must NOT be pruned.
        BoardSpec bridge;
        bridge.comps = {{"SMD1", "S1", 5000, 5000}, {"SMD1", "S2", 6200, 5000}};
        bridge.nets = {{"N", {"S1-1", "S2-1"}}};
        bridge.wiring =
            "    (wire (path F.Cu 500 5600 5000 5600 8000 8000 8000 8000 6500 5600 5000) (net N))\n";
        Board bb = read_dsn(make_dsn(bridge));
        const auto ecb = detail::analyse_existing(bb, {}, net_flags(bb, {"N"}));
        for (Removal r : ecb.seg_removed) CHECK(r == Removal::Kept);
        CHECK(ecb.pad_group[0] >= 0);
        CHECK(ecb.pad_group[0] == ecb.pad_group[1]);
    }

    SECTION("large 200-segment closed ring terminates deterministically without recursion") {
        Board b = minimal_board(2);
        const int n = add_net(b, "BIG");
        add_pad(b, "P1", "1", n, {10000, 5000}, 0, Shape::circle({10000, 5000}, 400));
        FixedWire ring;
        ring.net = n;
        ring.layer = 0;
        ring.width = 200.0;
        constexpr int kSteps = 200;
        constexpr double kPi = 3.14159265358979323846;
        for (int i = 0; i <= kSteps; ++i) {
            const double ang = 2.0 * kPi * static_cast<double>(i % kSteps) / kSteps;
            ring.pts.push_back({10000.0 + 3000.0 * (std::cos(ang) - 1.0), 5000.0 + 3000.0 * std::sin(ang)});
        }
        b.fixed_wires.push_back(std::move(ring));
        const auto ec = detail::analyse_existing(b, {}, {1});
        REQUIRE(ec.segs.size() == kSteps);
        for (Removal r : ec.seg_removed) CHECK(r == Removal::Dangling);
    }
}

// ---------------------------------------------------------------- NetScopeFilter

TEST_CASE("NetScopeFilter handles globs, inline exclusions, exact KiCad names, safe regex, protected nets and locks",
          "[existing_normalize][existing][normalize]") {
    NetScopeFilter f;
    f.include_patterns = {"DDR3_*", "!DDR3_CLK*", "+3V3", "Net-(C1-Pad1)"};
    f.exclude_patterns = {"DDR3_DQ7", "!DDR3_DQ6"};
    f.protected_nets = {"+3V3", "DDR3_DQ0"};

    CHECK(f.validate().empty());
    CHECK(f.net_included("DDR3_DQ1"));
    CHECK(f.net_included("ddr3_dq2"));      // case-insensitive default
    CHECK_FALSE(f.net_included("DDR3_CLK_P"));
    CHECK_FALSE(f.net_included("DDR3_DQ7"));
    CHECK_FALSE(f.net_included("DDR3_DQ6"));
    CHECK_FALSE(f.net_included("UART_TX"));
    CHECK(f.net_included("+3V3"));          // regex metachar '+' treated literally
    CHECK(f.net_included("Net-(C1-Pad1)")); // regex metachars '(', ')' treated literally

    CHECK(f.net_protected("+3V3"));
    CHECK(f.net_protected("DDR3_DQ0"));
    CHECK_FALSE(f.net_protected("DDR3_DQ1"));

    CHECK(f.net_routable("DDR3_DQ1"));
    CHECK_FALSE(f.net_routable("+3V3"));      // included, but protected
    CHECK_FALSE(f.net_routable("DDR3_DQ0"));  // included, but protected
    CHECK_FALSE(f.net_routable("DDR3_CLK_P"));

    // Case-sensitive mode and pure-exclusion include_patterns.
    NetScopeFilter cs;
    cs.case_sensitive = true;
    cs.include_patterns = {"!GND"};
    CHECK(cs.net_included("gnd"));
    CHECK_FALSE(cs.net_included("GND"));

    // Bounded regex matching & ReDoS / malformed regex safety.
    std::string err;
    CHECK(NetScopeFilter::pattern_matches("re:DDR3_DQ[0-7]", "DDR3_DQ5", false, &err));
    CHECK(err.empty());
    CHECK(NetScopeFilter::pattern_matches("re:(?:DDR3|LPDDR)_DQ[0-7]+", "DDR3_DQ5", false, &err));
    CHECK(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches("re:DDR3_DQ[0-7]", "DDR3_DQ9", false, &err));
    CHECK(NetScopeFilter::pattern_matches("regex:^CLK_[0-9]+$", "CLK_12", true, &err));

    CHECK_FALSE(NetScopeFilter::pattern_matches("re:[unclosed", "anything", false, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches("re:(a+)+$", "aaaaaaaaaaaaaaaaaaaa!", false, &err));
    CHECK(err.empty());  // Thompson NFA evaluates safely in linear time without rejecting valid syntax
    const std::string huge = "re:" + std::string(300, 'a');
    CHECK_FALSE(NetScopeFilter::pattern_matches(huge, "a", false, &err));
    CHECK(err.find("maximum safe length") != std::string::npos);

    NetScopeFilter bad;
    bad.include_patterns = {"re:(unclosed"};
    bad.exclude_patterns = {"!re:[bad"};
    bad.protected_nets = {huge};
    CHECK(bad.validate().size() == 3);
}

TEST_CASE("analyse_existing enforces protected nets, excluded nets, and locked copper immutability",
          "[existing_normalize][existing][normalize]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 2000},  {"TP1", "T2", 8000, 2000},
               {"TP1", "T3", 2000, 5000},  {"TP1", "T4", 8000, 5000},
               {"TP1", "T5", 2000, 8000},  {"TP1", "T6", 8000, 8000}};
    s.nets = {{"DDR3_DQ0", {"T1-1", "T2-1"}}, {"DDR3_CLK_P", {"T3-1", "T4-1"}}, {"DDR3_DQ1", {"T5-1", "T6-1"}}};
    s.wiring =
        // w0: DDR3_DQ0 (protected) with a dangling stub w1
        "    (wire (path F.Cu 250 2000 2000 8000 2000) (net DDR3_DQ0))\n"
        "    (wire (path F.Cu 250 5000 2000 5000 3500) (net DDR3_DQ0))\n"
        // w2: DDR3_CLK_P (excluded)
        "    (wire (path F.Cu 250 2000 5000 8000 5000) (net DDR3_CLK_P))\n"
        // w3 (locked) + w4 (unlocked) + via 0 (locked) + via 1 (unlocked) on DDR3_DQ1 (routable)
        "    (wire (path F.Cu 250 2000 8000 5000 8000) (net DDR3_DQ1))\n"
        "    (wire (path F.Cu 250 5000 8000 8000 8000) (net DDR3_DQ1))\n"
        "    (via \"Via[0-1]_600:300_um\" 5000 8000 (net DDR3_DQ1))\n"
        "    (via \"Via[0-1]_600:300_um\" 12000 8000 (net DDR3_DQ1))\n";
    Board b = read_dsn(make_dsn(s));

    NetScopeFilter scope;
    scope.include_patterns = {"DDR3_*", "!DDR3_CLK*"};
    scope.protected_nets = {"DDR3_DQ0"};
    scope.fixed_wire_ids = {"w-dq0-main", "w-dq0-stub", "w-clk", "w-dq1-locked", "w-dq1-free"};
    scope.fixed_via_ids = {"v-dq1-locked", "v-dq1-free"};
    scope.locked_copper_ids = {"w-dq1-locked", "v-dq1-locked"};

    CHECK(scope.included_mask(b) == std::vector<uint8_t>{1, 0, 1});
    CHECK(scope.protected_mask(b) == std::vector<uint8_t>{1, 0, 0});
    CHECK(scope.routable_mask(b) == std::vector<uint8_t>{0, 0, 1});
    CHECK(scope.wire_locked(3));
    CHECK_FALSE(scope.wire_locked(4));
    CHECK(scope.via_locked(0));
    CHECK_FALSE(scope.via_locked(1));
    CHECK_FALSE(scope.copper_id_locked(""));

    // Request reroute on ALL nets: protected DDR3_DQ0, excluded DDR3_CLK_P, and locked copper on
    // DDR3_DQ1 must stay Kept; only unlocked DDR3_DQ1 copper is removed!
    const std::vector<uint8_t> all(b.nets.size(), 1);
    const auto ec_reroute = detail::analyse_existing(b, all, {}, scope);
    REQUIRE(ec_reroute.segs.size() == 5);
    CHECK(ec_reroute.seg_removed[0] == Removal::Kept);      // protected net
    CHECK(ec_reroute.seg_removed[1] == Removal::Kept);      // protected net
    CHECK(ec_reroute.seg_removed[2] == Removal::Kept);      // excluded net
    CHECK(ec_reroute.seg_removed[3] == Removal::Kept);      // locked wire on routable net
    CHECK(ec_reroute.seg_removed[4] == Removal::Rerouted);  // unlocked wire on routable net
    CHECK(ec_reroute.via_removed[0] == Removal::Kept);      // locked via on routable net
    CHECK(ec_reroute.via_removed[1] == Removal::Rerouted);  // unlocked via on routable net

    // Request prune (drop_dangling) on ALL nets: protected net's stub and locked via stay Kept,
    // while unlocked floating via on DDR3_DQ1 is pruned!
    const auto ec_prune = detail::analyse_existing(b, {}, all, scope);
    CHECK(ec_prune.seg_removed[1] == Removal::Kept);      // stub on protected net is immutable
    CHECK(ec_prune.seg_removed[3] == Removal::Kept);      // locked wire
    CHECK(ec_prune.via_removed[0] == Removal::Kept);      // locked via
    CHECK(ec_prune.via_removed[1] == Removal::Dangling);  // unlocked floating via pruned
}

TEST_CASE("The router can connect an edge finger with a short stub", "[item91][existing_normalize]") {
    Board board = minimal_board();
    const int net = add_net(board, "SIG");
    add_pad(board, "J1", "1", net, {5400, 200}, 0, Shape::rect(5000, 0, 5800, 400));
    add_pad(board, "U1", "1", net, {5400, 7000}, 0, Shape::circle({5400, 7000}, 500));
    RouterOptions opt;
    opt.grid_um = 100;
    opt.edge_clearance_um = 500;
    opt.threads = 1;
    CHECK(route_board(board, opt).connections_off_board == 1);
    opt.edge_pad_windows = true;
    const auto routed = route_board(board, opt);
    CAPTURE(routed.notes, routed.nets[net].issues, routed.nets_dropped_by_verifier, routed.searches);
    CHECK(routed.connections_off_board == 0);
    CHECK(routed.connections_routed == 1);
    CHECK(krtest::copper_connected(board, routed, net));
    CHECK(verify_routes(board, routed, opt).empty());
}

// ---------------------------------------------------------------- edge-pad outline keepout windows

TEST_CASE("edge-connector and castellated-pad outline windows relax edge clearance only for own net, layer and window",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    const int net_sig = add_net(b, "SIG");
    const int net_gnd = add_net(b, "GND");
    const int net_other = add_net(b, "OTHER");

    // 1. Edge-connector rectangular finger on F.Cu touching bottom outline y = 0: x in [5000, 5800], y in [0, 400].
    const int pad_finger = add_pad(b, "J1", "1", net_sig, {5400, 200}, 0, Shape::rect(5000, 0, 5800, 400));
    // 2. Castellated half-hole circular pad on all layers centered on left outline x = 0: (0, 5000), r = 600.
    const int pad_cast = add_pad(b, "J2", "1", net_gnd, {0, 5000}, -1, Shape::circle({0, 5000}, 600));
    // 3. Edge-adjacent capsule pad inside board within edge_clearance_um (y = 250..1500, r = 100 -> dist 150 <= 500).
    const int pad_adj = add_pad(b, "J3", "1", net_sig, {12000, 875}, 0, Shape::capsule({12000, 250}, {12000, 1500}, 100));
    // 4. Ordinary interior pad (far from outline -> no window).
    add_pad(b, "U1", "1", net_sig, {10000, 5000}, 0, Shape::circle({10000, 5000}, 500));
    // 5. Pad wholly outside the board, and one touching only from outside (no on-board copper -> no window).
    add_pad(b, "X1", "1", net_sig, {-2000, 5000}, -1, Shape::circle({-2000, 5000}, 500));
    add_pad(b, "X2", "1", net_sig, {-600, 8000}, -1, Shape::circle({-600, 8000}, 600));
    // 6. Board cutout (watchy strap-slot style) at x in [9000, 15000], y in [5500, 8500].
    b.cutouts.push_back(Shape::rect(9000, 5500, 15000, 8500));
    // Pad touching cutout must NEVER create an edge window.
    add_pad(b, "C1", "1", net_sig, {9000, 7000}, 0, Shape::circle({9000, 7000}, 500));

    RouterOptions raw_opt;
    raw_opt.edge_clearance_um = 500.0;
    raw_opt.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw_opt);

    const std::vector<EdgePadOutlineWindow> wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 3);
    CHECK(wins[0].pad == pad_finger);
    CHECK(wins[0].net == net_sig);
    CHECK(wins[0].layer == 0);
    CHECK(wins[0].crosses_outline);
    CHECK(wins[1].pad == pad_cast);
    CHECK(wins[1].net == net_gnd);
    CHECK(wins[1].layer == -1);
    CHECK(wins[1].crosses_outline);
    CHECK(wins[2].pad == pad_adj);
    CHECK(wins[2].net == net_sig);
    CHECK_FALSE(wins[2].crosses_outline);

    const StaticChecker chk(b, opt);

    // --- Edge-connector finger (SIG, F.Cu) ---
    const Shape enter_finger = Shape::capsule({5400, 2000}, {5400, 200}, 125);
    RouteResult route;
    route.nets.resize(b.nets.size());
    route.nets[net_sig].wires.push_back({0, 250, {enter_finger.a, enter_finger.b}});
    CHECK_FALSE(verify_routes(b, route, raw_opt).empty());
    raw_opt.edge_pad_windows = true;
    CHECK(verify_routes(b, route, raw_opt).empty());
    b.via_span_rules.drill_pairs.emplace_back();
    CHECK(verify_routes(b, route, raw_opt).empty());
    route.nets[net_sig].wires[0].layer = 1;
    CHECK_FALSE(verify_routes(b, route, raw_opt).empty());
    route.nets[net_sig].wires[0] = {0, 250, {{8800, 6000}, {8800, 8000}}};
    CHECK_FALSE(verify_routes(b, route, raw_opt).empty());
    CHECK_FALSE(chk.clear(net_sig, 0, false, enter_finger, 0));                     // default strict check blocks
    CHECK(chk.clear_with_edge_windows(net_sig, 0, false, enter_finger, 0, wins));   // own net F.Cu passes!
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, 1, false, enter_finger, 0, wins));    // wrong layer B.Cu rejected
    CHECK_FALSE(chk.clear_with_edge_windows(net_other, 0, false, enter_finger, 0, wins));  // foreign net rejected
    // Foreign net even clear of the pad's copper (y = 580 -> 180 um above pad? Wait: 250 wide -> r=125,
    // edge at y = 580-125 = 455 < 510 edge_clearance; pad at y = 400 -> gap 55, so put foreign net at
    // (5400, 580) vs another location inside edge_clearance: (5400, 620) is 95 um from pad, still short;
    // test foreign net on B.Cu at (5400, 200) where pad has NO copper on B.Cu so ONLY edge_clearance rejects it!).
    CHECK_FALSE(chk.clear_with_edge_windows(net_other, 1, false, enter_finger, 0, wins));
    // Own net trace running parallel along bottom edge OUTSIDE pad's lateral window -> REJECTED!
    const Shape lateral_escape = Shape::capsule({5400, 200}, {8000, 200}, 125);
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, 0, false, lateral_escape, 0, wins));
    // Own net via inside the edge window -> REJECTED (vias are not exempted from edge clearance)!
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, -1, true, Shape::circle({5400, 300}, 300), 300, wins));

    // --- Castellated half-hole pad (GND, all layers) ---
    const Shape enter_cast = Shape::capsule({3000, 5000}, {200, 5000}, 125);
    CHECK_FALSE(chk.clear(net_gnd, 0, false, enter_cast, 0));
    CHECK(chk.clear_with_edge_windows(net_gnd, 0, false, enter_cast, 0, wins));  // F.Cu passes
    CHECK(chk.clear_with_edge_windows(net_gnd, 1, false, enter_cast, 0, wins));  // B.Cu passes (through-hole pad)
    // Ending right on the board outline at pad center (0, 5000) is inside pad_shape -> passes for own net!
    const Shape to_center = Shape::capsule({3000, 5000}, {0, 5000}, 125);
    CHECK(chk.clear_with_edge_windows(net_gnd, 0, false, to_center, 0, wins));
    // Protruding past the pad outside the board outline (-900, 5000) -> REJECTED!
    const Shape past_pad = Shape::capsule({3000, 5000}, {-900, 5000}, 125);
    CHECK_FALSE(chk.clear_with_edge_windows(net_gnd, 0, false, past_pad, 0, wins));
    // Foreign net at exact same castellated location -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_other, 0, false, enter_cast, 0, wins));

    // --- Board cutout clearance (watchy invariant) 100% preserved ---
    // Cutout top edge is y = 8500; a 250 um wide track at y = 8925 sits 300 um clear (< 510 um).
    const Shape near_cutout = Shape::capsule({9500, 8925}, {14500, 8925}, 125);
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, 0, false, near_cutout, 0, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(net_gnd, 0, false, near_cutout, 0, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(net_other, 0, false, near_cutout, 0, wins));
    // Same track safely 600 um clear of cutout (y = 8500 + 125 + 600 = 9225) passes!
    const Shape clear_cutout = Shape::capsule({9500, 9225}, {14500, 9225}, 125);
    CHECK(chk.clear_with_edge_windows(net_sig, 0, false, clear_cutout, 0, wins));

    // Empty windows falls back identically to StaticChecker::check.
    std::vector<Violation> v1, v2;
    chk.check(net_sig, 0, false, enter_finger, 0, v1);
    chk.check_with_edge_windows(net_sig, 0, false, enter_finger, 0, {}, v2);
    CHECK(v1.size() == v2.size());
    REQUIRE_FALSE(v1.empty());
    CHECK(v1[0].what == v2[0].what);

    // Direct edge_window_exempts check for Circle, zero-length Capsule, and Polygon shapes as well.
    CHECK(detail::edge_window_exempts(wins, net_sig, 0, false, Shape::circle({5400, 200}, 100), {0, 0}, {20000, 0},
                                      opt.edge_clearance_um));
    CHECK(detail::edge_window_exempts(wins, net_sig, 0, false, Shape::capsule({5400, 200}, {5400, 200}, 100), {0, 0},
                                      {20000, 0}, opt.edge_clearance_um));
    CHECK(detail::edge_window_exempts(wins, net_sig, 0, false, Shape::rect(5200, 100, 5600, 300), {0, 0}, {20000, 0},
                                      opt.edge_clearance_um));
    CHECK_FALSE(detail::edge_window_exempts(wins, net_sig, 0, false, Shape::rect(7000, 100, 7500, 300), {0, 0}, {20000, 0},
                                            opt.edge_clearance_um));
    // Capsule pad crossing the outline and polygon pad wholly outside the board.
    Board b_extra = minimal_board(2);
    const int ne = add_net(b_extra, "E");
    add_pad(b_extra, "K1", "1", ne, {0, 5000}, 0, Shape::capsule({-300, 5000}, {400, 5000}, 150));
    add_pad(b_extra, "K2", "1", ne, {-2000, 5000}, 0, Shape::rect(-2400, 4800, -1600, 5200));
    const auto extra_wins = detail::edge_pad_outline_windows(b_extra, 500.0);
    REQUIRE(extra_wins.size() == 1);
    CHECK(extra_wins[0].crosses_outline);
    CHECK(detail::edge_window_exempts(extra_wins, ne, 0, false, Shape::capsule({2000, 5000}, {100, 5000}, 100), {0, 10000},
                                      {0, 0}, 500.0));
}

TEST_CASE("check_with_edge_windows enforces keepouts, mask apertures, pads, and via-hole rules identically",
          "[existing_normalize][existing][normalize][obstacles]") {
    Board b = minimal_board(2);
    const int net_a = add_net(b, "A");
    const int net_b = add_net(b, "B");
    add_pad(b, "E1", "1", net_a, {5400, 200}, 0, Shape::rect(5000, 0, 5800, 400));
    add_pad(b, "TH1", "1", net_a, {10000, 5000}, -1, Shape::circle({10000, 5000}, 600));
    add_pad(b, "P2", "1", net_b, {14000, 5000}, 0, Shape::circle({14000, 5000}, 500));

    Keepout ko_all{Keepout::Kind::All, 0, Shape::rect(2000, 3000, 3000, 4000)};
    Keepout ko_wire{Keepout::Kind::Wire, 0, Shape::rect(4000, 3000, 5000, 4000)};
    Keepout ko_via{Keepout::Kind::Via, -1, Shape::rect(6000, 3000, 7000, 4000)};
    Keepout ko_mask{Keepout::Kind::Mask, 0, Shape::rect(8000, 3000, 9000, 4000), 150.0, net_b, "mask", 200.0, false};
    b.keepouts = {ko_all, ko_wire, ko_via, ko_mask};
    b.fixed_vias.push_back({net_b, 0, {16000, 5000}});
    PadClearance pc;
    pc.net = net_b;
    pc.floor = 300.0;
    pc.copper.push_back({0, Shape::circle({18000, 5000}, 500)});
    pc.holes.push_back(Shape::circle({18000, 5000}, 300));
    b.pad_clearances.push_back(std::move(pc));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.hole_clearance_um = 250.0;
    raw.hole_to_hole_um = 250.0;
    const RouterOptions opt = detail::with_margin(raw);
    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 1);
    const StaticChecker chk(b, opt);

    // Keepout::All blocks tracks; WireKeepout blocks tracks but allows vias; ViaKeepout blocks vias but allows tracks.
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::circle({2500, 3500}, 100), 0, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::circle({4500, 3500}, 100), 0, wins));
    CHECK(chk.clear_with_edge_windows(net_a, -1, true, Shape::circle({4500, 3500}, 200), 200, wins));
    CHECK(chk.clear_with_edge_windows(net_a, 0, false, Shape::circle({6500, 3500}, 100), 0, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, -1, true, Shape::circle({6500, 3500}, 200), 200, wins));
    // MaskKeepout blocks foreign net_a, exempts owning net_b.
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::circle({8500, 3500}, 100), 0, wins));
    CHECK(chk.clear_with_edge_windows(net_b, 0, false, Shape::circle({8500, 3500}, 100), 0, wins));
    // Via drilled into same-net TH pad rejected; via hole too close to fixed via hole rejected;
    // via hole too close to pad hole rejected; via hole too close to foreign copper rejected.
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, -1, true, Shape::circle({10000, 5000}, 300), 300, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, -1, true, Shape::circle({16350, 5000}, 200), 300, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, -1, true, Shape::circle({18400, 5000}, 200), 300, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, -1, true, Shape::circle({14750, 5000}, 50), 350, wins));
}

// ---------------------------------------------------------------- PR #217 review regressions

TEST_CASE("drop_dangling keeps standalone stitching vias and pour-anchored copper without pads (review #1)",
          "[existing_normalize][existing][normalize]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 2000}, {"TP1", "T2", 4000, 2000}};
    s.nets = {{"GND", {"T1-1", "T2-1"}}};
    // Two same-net pours on F.Cu and B.Cu covering x in [10000, 18000], y in [2000, 8000].
    s.extra_structure =
        "    (plane GND (polygon F.Cu 0  10000 2000  18000 2000  18000 8000  10000 8000))\n"
        "    (plane GND (polygon B.Cu 0  10000 2000  18000 2000  18000 8000  10000 8000))\n";
    s.wiring =
        // Standalone stitching via joining the two same-net pours (0 pads in its component).
        "    (via \"Via[0-1]_600:300_um\" 14000 5000 (net GND))\n"
        // Track connecting two vias that each contact a pour (0 pads in its component).
        "    (via \"Via[0-1]_600:300_um\" 12000 3000 (net GND))\n"
        "    (via \"Via[0-1]_600:300_um\" 16000 3000 (net GND))\n"
        "    (wire (path F.Cu 250 12000 3000 16000 3000) (net GND))\n"
        // Genuine unanchored island outside any pour (0 pads, 0 pours) -> still removed!
        "    (wire (path F.Cu 250 2000 7000 5000 7000 5000 9000 2000 9000 2000 7000) (net GND))\n";
    Board b = read_dsn(make_dsn(s));
    const auto ec = detail::analyse_existing(b, {}, net_flags(b, {"GND"}));
    REQUIRE(ec.via_removed.size() == 3);
    CHECK(ec.via_removed[0] == Removal::Kept);  // standalone stitching via joining 2 planes
    CHECK(ec.via_removed[1] == Removal::Kept);  // pour-anchored stitching network
    CHECK(ec.via_removed[2] == Removal::Kept);
    REQUIRE(ec.segs.size() == 5);
    CHECK(ec.seg_removed[0] == Removal::Kept);  // track between stitching vias
    for (std::size_t i = 1; i < 5; ++i) CHECK(ec.seg_removed[i] == Removal::Dangling);  // unanchored ring
}

TEST_CASE("inner hole loops in Board::boundaries are classified as holes and never get edge windows (review #2)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    // Inner hole loop inside [0..20000] x [0..10000] (even-odd nesting depth 1).
    b.boundaries.push_back({{8000, 3000}, {12000, 3000}, {12000, 7000}, {8000, 7000}});
    // Second disjoint outer board loop (even-odd nesting depth 0: must still be treated as outer).
    b.boundaries.push_back({{30000, 0}, {40000, 0}, {40000, 10000}, {30000, 10000}});

    const int net_a = add_net(b, "A");
    // Pad touching the inner hole loop rim -> must NOT get an edge window!
    add_pad(b, "H1", "1", net_a, {8000, 5000}, 0, Shape::circle({8000, 5000}, 500));
    // Pad wholly inside the inner hole loop -> must NOT get an edge window!
    add_pad(b, "H2", "1", net_a, {10000, 5000}, 0, Shape::circle({10000, 5000}, 500));
    // Pad near the inner hole loop (within edge_clearance_um of hole, far from outer outline) -> NO window!
    add_pad(b, "H3", "1", net_a, {7700, 5000}, 0, Shape::circle({7700, 5000}, 100));
    // Valid edge-connector finger on the primary outer outline -> DOES get a window.
    const int p_outer = add_pad(b, "E1", "1", net_a, {5400, 200}, 0, Shape::rect(5000, 0, 5800, 400));
    // Valid edge-connector finger on the disjoint second outer outline -> DOES get a window.
    const int p_outer2 = add_pad(b, "E2", "1", net_a, {35400, 200}, 0, Shape::rect(35000, 0, 35800, 400));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);

    // Inner hole edges must be tagged is_cutout == true in build_static_items().
    const auto items = detail::build_static_items(b, opt);
    int outer_edges = 0, hole_edges = 0;
    for (const auto& it : items) {
        if (it.kind != detail::StaticItem::Kind::Edge) continue;
        if (it.is_cutout) ++hole_edges;
        else ++outer_edges;
    }
    CHECK(outer_edges == 8);  // 4 primary outer + 4 disjoint outer
    CHECK(hole_edges == 4);   // 4 inner hole loop edges

    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 2);
    CHECK(wins[0].pad == p_outer);
    CHECK(wins[1].pad == p_outer2);

    const StaticChecker chk(b, opt);
    // Track approaching the inner hole loop within edge_clearance_um is strictly REJECTED even for net_a!
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({6000, 5000}, {7700, 5000}, 125), 0, wins));
    // Valid entries on both outer outlines pass!
    CHECK(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({5400, 2000}, {5400, 200}, 125), 0, wins));
    CHECK(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({35400, 2000}, {35400, 200}, 125), 0, wins));
}

TEST_CASE("exact geometric on-board copper overlap detects shallow outline crossings and corner pads (review #3)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    const int net_a = add_net(b, "A");

    // Exact review counterexample: circular pad centered at (-950, 5000), r = 1000 (50 um inside x >= 0).
    const int p_circle = add_pad(b, "C1", "1", net_a, {-950, 5000}, -1, Shape::circle({-950, 5000}, 1000));
    // Shallow-overlap capsule pad: centerline outside board, cap extends 50 um into x >= 0.
    const int p_cap = add_pad(b, "C2", "1", net_a, {-1200, 2500}, 0, Shape::capsule({-1500, 2500}, {-950, 2500}, 1000));
    // Circle overlapping only the bottom-left board corner (0, 0): dist((-700, -700), (0, 0)) = 989.95 < 1000.
    const int p_corner = add_pad(b, "C3", "1", net_a, {-700, -700}, 0, Shape::circle({-700, -700}, 1000));
    // Polygon crossing the board in a '+' shape with all 4 vertices outside the board outline.
    const int p_poly = add_pad(b, "C4", "1", net_a, {10000, 8000}, 0, Shape::rect(-500, 7800, 20500, 8200));
    // Purely outside-touching circle (-1000, 5000), r = 1000 (0 um on-board overlap) -> must NOT get window.
    add_pad(b, "OUT", "1", net_a, {-1000, 6500}, 0, Shape::circle({-1000, 6500}, 1000));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);

    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 4);
    CHECK(wins[0].pad == p_circle);
    CHECK(wins[0].crosses_outline);
    CHECK(wins[1].pad == p_cap);
    CHECK(wins[1].crosses_outline);
    CHECK(wins[2].pad == p_corner);
    CHECK(wins[2].crosses_outline);
    CHECK(wins[3].pad == p_poly);
    CHECK(wins[3].crosses_outline);

    // Own-net entry into the shallow-overlap circular pad at (-950, 5000), r = 1000 succeeds!
    const StaticChecker chk(b, opt);
    CHECK(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({1500, 5000}, {25, 5000}, 125), 0, wins));
}

TEST_CASE("edge-connector outline window checks full track copper width (+/- half_width), not centerline only (review #4)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    const int net_sig = add_net(b, "SIG");
    const int net_gnd = add_net(b, "GND");
    // Edge-connector finger spanning x in [5000, 5800], y in [0, 400].
    add_pad(b, "J1", "1", net_sig, {5400, 200}, 0, Shape::rect(5000, 0, 5800, 400));
    // Castellated circular pad centered at (0, 5000), r = 600 -> y in [4400, 5600].
    add_pad(b, "J2", "1", net_gnd, {0, 5000}, -1, Shape::circle({0, 5000}, 600));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);
    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 2);
    const StaticChecker chk(b, opt);

    // Exact review counterexample: 250 um wide (r = 125) vertical track at x = 5000 reaches x = 4875
    // outside finger x in [5000, 5800] while violating edge clearance -> MUST be rejected!
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, 0, false, Shape::capsule({5000, 2000}, {5000, 200}, 125), 0, wins));
    // Mirror on right edge of finger: x = 5800 reaches x = 5925 -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, 0, false, Shape::capsule({5800, 2000}, {5800, 200}, 125), 0, wins));
    // Tracks whose full copper extent [x - 125, x + 125] stays inside [5000, 5800] -> ACCEPTED!
    CHECK(chk.clear_with_edge_windows(net_sig, 0, false, Shape::capsule({5125, 2000}, {5125, 200}, 125), 0, wins));
    CHECK(chk.clear_with_edge_windows(net_sig, 0, false, Shape::capsule({5675, 2000}, {5675, 200}, 125), 0, wins));

    // Castellated pad y in [4400, 5600]: 250 um wide track at y = 4450 reaches y = 4325 < 4400 -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_gnd, 0, false, Shape::capsule({2000, 4450}, {200, 4450}, 125), 0, wins));
    // Track at y = 4525 has copper [4400, 4650] inside [4400, 5600] -> ACCEPTED!
    CHECK(chk.clear_with_edge_windows(net_gnd, 0, false, Shape::capsule({2000, 4525}, {200, 4525}, 125), 0, wins));
}

// ---------------------------------------------------------------- PR #217 follow-up review regressions

TEST_CASE("Thompson NFA regex matcher handles ReDoS patterns in linear time with zero backtracking (review #2.1)",
          "[existing_normalize][existing][normalize]") {
    const std::string redos_miss(50, 'a');
    const std::string redos_fail = redos_miss + "!";
    std::string err;

    // Classic exponential-backtracking triggers must finish instantaneously and accurately.
    CHECK_FALSE(NetScopeFilter::pattern_matches("re:(a|aa)+$", redos_fail, false, &err));
    CHECK(err.empty());
    CHECK(NetScopeFilter::pattern_matches("re:(a|aa)+$", redos_miss, false, &err));
    CHECK(err.empty());

    CHECK_FALSE(NetScopeFilter::pattern_matches("re:(a+)+$", redos_fail, false, &err));
    CHECK(err.empty());
    CHECK(NetScopeFilter::pattern_matches("re:(a+)+$", redos_miss, false, &err));
    CHECK(err.empty());

    CHECK_FALSE(NetScopeFilter::pattern_matches("re:(a*)*b", redos_fail, false, &err));
    CHECK(err.empty());
    CHECK(NetScopeFilter::pattern_matches("re:(a*)*b", redos_miss + "b", false, &err));

    // Bounded quantifiers, escapes, negated character classes, and diagnostics.
    CHECK(NetScopeFilter::pattern_matches(R"(re:^DDR\d_DQ[0-7]{1,2}$)", "DDR3_DQ12", false, &err));
    CHECK(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:^DDR\d_DQ[0-7]{1,2}$)", "DDR3_DQ123", false, &err));
    CHECK(NetScopeFilter::pattern_matches(R"(re:^[^0-9]\w+$)", "SIG_1", true, &err));
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:^[^0-9]\w+$)", "1SIG", true, &err));
    CHECK(NetScopeFilter::pattern_matches(R"(re:a{2,})", "aaaa", true, &err));
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:a{2,})", "a", true, &err));
    CHECK(NetScopeFilter::pattern_matches(R"(re:a{0,0}b)", "b", true, &err));

    // Invalid regex forms fail cleanly with explicit diagnostics (never throw).
    CHECK_FALSE(NetScopeFilter::pattern_matches("re:a{5,2}", "aaa", false, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:(a)\1)", "aa", false, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches("re:*abc", "abc", false, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches("re:abc)", "abc", false, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches("re:a{999}", "a", false, &err));
    CHECK_FALSE(err.empty());
}

TEST_CASE("polygon edge clipping rejects polygon edges entering the clearance band outside pad window (review #2.2)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    const int net_sig = add_net(b, "SIG");
    // Edge-connector finger spanning x in [5000, 5800], y in [0, 400].
    add_pad(b, "J1", "1", net_sig, {5400, 200}, 0, Shape::rect(5000, 0, 5800, 400));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);
    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 1);
    const StaticChecker chk(b, opt);

    // Exact review counterexample: only vertex (5400, 200) is <= 510, while edge (5400, 200)-(10000, 600)
    // crosses y = 510 at x = 8965 (far outside x in [5000, 5800]) -> MUST be rejected!
    const Shape bad_tri = Shape::polygon({{5400, 200}, {10000, 600}, {5400, 2000}});
    CHECK_FALSE(detail::edge_window_exempts(wins, net_sig, 0, false, bad_tri, {0, 0}, {20000, 0},
                                            opt.edge_clearance_um));
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, 0, false, bad_tri, 0, wins));

    // A triangle whose entire in-band portion stays inside x in [5000, 5800] passes!
    const Shape good_tri = Shape::polygon({{5400, 200}, {5700, 600}, {5100, 600}});
    CHECK(detail::edge_window_exempts(wins, net_sig, 0, false, good_tri, {0, 0}, {20000, 0},
                                      opt.edge_clearance_um));
    CHECK(chk.clear_with_edge_windows(net_sig, 0, false, good_tri, 0, wins));
}

TEST_CASE("full capsule segment and outward end caps are validated against outline and pad windows (review #2.3)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    const int net_a = add_net(b, "A");
    // Exact review counterexample: two same-net shallow-crossing circular pads at (-950, 2000) and (-950, 8000), r = 1000.
    add_pad(b, "P1", "1", net_a, {-950, 2000}, -1, Shape::circle({-950, 2000}, 1000));
    add_pad(b, "P2", "1", net_a, {-950, 8000}, -1, Shape::circle({-950, 8000}, 1000));
    // Edge-connector finger at y in [0, 400] (no off-board pad copper below y = 0).
    add_pad(b, "J1", "1", net_a, {5400, 200}, 0, Shape::rect(5000, 0, 5800, 400));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);
    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 3);
    const StaticChecker chk(b, opt);

    // 1. Track joining P1 and P2 centers at x = -950 stays 825 um off-board (> 510 um edge clearance)
    //    with both endpoints inside pads, but its off-board middle is outside every pad -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({-950, 2000}, {-950, 8000}, 125), 0, wins));

    // 2. Track ending at (5400, 50) with r = 125 on finger J1 (y in [0, 400]): endpoint center is
    //    on-board, yet outward end cap protrudes to y = -75 outside both board and pad -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({5400, 2000}, {5400, 50}, 125), 0, wins));

    // 3. Oversized radius (r = 400) entering shallow pad P1 at (25, 2000) bulges off-board outside P1
    //    (at y = 2000 +/- 399.2, dist to (-950, 2000) = 1030.5 > 1000) -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({1500, 2000}, {25, 2000}, 400), 0, wins));

    // 4. Valid r = 125 entry into P1 at (25, 2000) stays completely inside P1 where off-board -> ACCEPTED!
    CHECK(chk.clear_with_edge_windows(net_a, 0, false, Shape::capsule({1500, 2000}, {25, 2000}, 125), 0, wins));
}

TEST_CASE("snapping, T-joints, and connectivity respect FixedVia instance overrides and backdrilled effective spans (review #2.4)",
          "[existing_normalize][existing][normalize]") {
    Board b = minimal_board(4);
    // Padstack 0 is a 4-layer through via (0..3).
    // Padstack 1 is a 4-layer through via backdrilled from bottom layers 2..3 (effective span 0..1).
    ViaPadstack bd_vp;
    bd_vp.name = "ThroughBackdrill23";
    bd_vp.diameter = 600.0;
    bd_vp.drill = 300.0;
    bd_vp.top = 0;
    bd_vp.bot = 3;
    bd_vp.kind = ViaKind::Through;
    bd_vp.backdrill_from = 2;
    bd_vp.backdrill_to = 3;
    b.vias.push_back(std::move(bd_vp));

    const int n = add_net(b, "SIG");

    // Instance 0 (snapping): buried via overriding through padstack 0 to inner layers 1..2 only!
    FixedVia buried_snap;
    buried_snap.net = n;
    buried_snap.padstack = 0;
    buried_snap.pos = {6000, 3000};
    buried_snap.kind = ViaKind::Buried;
    buried_snap.layer_from = 1;
    buried_snap.layer_to = 2;
    b.fixed_vias.push_back(buried_snap);

    // Instance 1 (T-joint): buried via overriding through padstack 0 to inner layers 1..2 only!
    FixedVia buried_t = buried_snap;
    buried_t.pos = {6000, 7000};
    b.fixed_vias.push_back(buried_t);

    // Instance 2 (snapping): backdrilled padstack 1 (effective span 0..1; layer 3 B.Cu drilled away).
    FixedVia backdrilled_snap;
    backdrilled_snap.net = n;
    backdrilled_snap.padstack = 1;
    backdrilled_snap.pos = {12000, 3000};
    b.fixed_vias.push_back(backdrilled_snap);

    // Instance 3 (T-joint): backdrilled padstack 1 (effective span 0..1).
    FixedVia backdrilled_t = backdrilled_snap;
    backdrilled_t.pos = {12000, 7000};
    b.fixed_vias.push_back(backdrilled_t);

    // w0: F.Cu (layer 0) endpoint 1.2 um from buried_snap (1..2) -> MUST NOT snap!
    b.fixed_wires.push_back({n, 0, 250.0, {{3000, 3000}, {6001.2, 3000}}});
    // w1: F.Cu (layer 0) straight track passing across buried_t (6000, 7000) -> MUST NOT split!
    b.fixed_wires.push_back({n, 0, 250.0, {{2000, 7000}, {10000, 7000}}});
    // w2: In1.Cu (layer 1) endpoint 1.2 um from buried_snap (1..2) -> MUST snap!
    b.fixed_wires.push_back({n, 1, 250.0, {{3000, 3000}, {6001.2, 3000}}});
    // w3: In2.Cu (layer 2) straight track passing across buried_t (6000, 7000) -> MUST split!
    b.fixed_wires.push_back({n, 2, 250.0, {{2000, 7000}, {10000, 7000}}});
    // w4: layer 3 endpoint 1.2 um from backdrilled_snap (effective 0..1) -> MUST NOT snap!
    b.fixed_wires.push_back({n, 3, 250.0, {{14000, 3000}, {12001.2, 3000}}});
    // w5: layer 3 straight track passing across backdrilled_t (12000, 7000) -> MUST NOT split!
    b.fixed_wires.push_back({n, 3, 250.0, {{10000, 7000}, {16000, 7000}}});

    ExistingNormalizeOptions opt;
    opt.snap_tolerance_um = 2.0;
    opt.split_t_joints = true;
    const ExistingNormalizeStats st = detail::normalize_existing_copper(b, opt);

    CHECK(st.endpoints_snapped_to_via == 1);
    CHECK(b.fixed_wires[0].pts.back().x == 6001.2);   // F.Cu NOT snapped to buried 1..2 via
    CHECK(b.fixed_wires[1].pts.size() == 2);          // F.Cu NOT split by buried 1..2 via
    CHECK(b.fixed_wires[2].pts.back().x == 6000.0);   // In1.Cu snapped to buried 1..2 via
    REQUIRE(b.fixed_wires[3].pts.size() == 3);        // In2.Cu split by buried 1..2 via
    CHECK(b.fixed_wires[3].pts[1].x == 6000.0);
    CHECK(b.fixed_wires[4].pts.back().x == 12001.2);  // layer 3 NOT snapped to backdrilled 0..1 via
    CHECK(b.fixed_wires[5].pts.size() == 2);          // layer 3 NOT split by backdrilled 0..1 via
}

TEST_CASE("fixed-point dead-ring and bridge pruning removes bridge-separated dead rings completely (review #2.5)",
          "[existing_normalize][existing][normalize]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 2000}, {"TP1", "T2", 16000, 2000}};
    s.nets = {{"N", {"T1-1", "T2-1"}}};
    // Valid route T1-T2 split at J0 = (8000, 2000).
    // Proximal dead Ring 1 (diamond touching w0 ONLY at J0 = (8000, 2000)).
    // Single-segment bridge track from Ring 1 right corner (9500, 3500) to (12000, 3500).
    // Distal dead Ring 2 attached at (12000, 3500).
    s.wiring =
        "    (wire (path F.Cu 250 2000 2000 8000 2000 16000 2000) (net N))\n"                          // w0: valid route (2 segs)
        "    (wire (path F.Cu 250 8000 2000 6500 3500 8000 5000 9500 3500 8000 2000) (net N))\n"       // w1: Ring 1 (4 segs)
        "    (wire (path F.Cu 250 9500 3500 12000 3500) (net N))\n"                                    // w2: single bridge track (1 seg)
        "    (wire (path F.Cu 250 12000 3500 14000 3500 14000 5500 12000 5500 12000 3500) (net N))\n"; // w3: Ring 2 (4 segs)
    Board b = read_dsn(make_dsn(s));
    const auto ec = detail::analyse_existing(b, {}, net_flags(b, {"N"}));
    REQUIRE(ec.segs.size() == 11);
    for (std::size_t i = 0; i < ec.segs.size(); ++i) {
        if (ec.segs[i].wire == 0) CHECK(ec.seg_removed[i] == Removal::Kept);
        else CHECK(ec.seg_removed[i] == Removal::Dangling);  // Ring 1, bridge track, AND Ring 2 ALL pruned!
    }
    CHECK(ec.pad_group[0] >= 0);
    CHECK(ec.pad_group[0] == ec.pad_group[1]);
}

// ---------------------------------------------------------------- PR #217 Round-3 review regressions

TEST_CASE("read_dsn partial-span via padstacks preserve top/bot span on 4-layer boards (review #3.1)",
          "[existing_normalize][existing][normalize][dsn]") {
    BoardSpec s;
    s.layers = 4;
    s.comps = {{"SMD1", "S1", 2000, 5000, "front"}, {"SMD1", "S2", 12000, 5000, "back"}};
    s.nets = {{"N", {"S1-1", "S2-1"}}};
    // Partial via padstack on F.Cu + In1.Cu only (top=0, bot=1; layer_from/layer_to unset).
    s.extra_library =
        "    (padstack ViaPartial01 (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) (attach off))\n";
    s.wiring =
        "    (wire (path F.Cu 250 2000 5000 7000 5000) (net N))\n"
        "    (via ViaPartial01 7000 5000 (net N))\n"
        "    (wire (path B.Cu 250 7000 5000 12000 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    const auto ec = detail::analyse_existing(b, {}, {});
    // S1 (F.Cu) and S2 (B.Cu) must NOT be joined through the F.Cu..In1.Cu partial via!
    CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "S1"))] !=
          ec.pad_group[static_cast<std::size_t>(pad_of(b, "S2"))]);

    // Adding an In1.Cu wire from the same partial via DOES connect to F.Cu via layers 0..1.
    b.fixed_wires.push_back({net_of(b, "N"), 1, 250.0, {{7000, 5000}, {9000, 5000}}});
    const auto ec2 = detail::analyse_existing(b, {}, {});
    CHECK(ec2.seg_group[0] >= 0);
    CHECK(ec2.seg_group[0] == ec2.seg_group[2]);  // F.Cu wire joined to In1.Cu wire
    CHECK(ec2.seg_group[0] != ec2.seg_group[1]);  // B.Cu wire stays disconnected
}

TEST_CASE("Thompson NFA supports word-boundary \\b/\\B assertions and rejects unknown alpha escapes (review #3.2)",
          "[existing_normalize][existing][normalize]") {
    std::string err;
    CHECK(NetScopeFilter::pattern_matches(R"(re:\bGND\b)", "GND", false, &err));
    CHECK(err.empty());
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:\bGND\b)", "bGNDb", false, &err));
    CHECK(NetScopeFilter::pattern_matches(R"(re:.*\bGND\b.*)", "/PWR/GND-1", false, &err));
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:.*\bGND\b.*)", "/PWR/GND_1", false, &err));
    CHECK(NetScopeFilter::pattern_matches(R"(re:.*\BGND\B.*)", "AGNDA", false, &err));
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:.*\BGND\B.*)", "GND", false, &err));
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:.*\BGND\B.*)", "/PWR/GND-1", false, &err));

    // Unknown ASCII letter escape is rejected rather than silently treated as a literal character.
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:\q)", "q", false, &err));
    CHECK_FALSE(err.empty());

    // Protection check with \bGND\b protects GND, not bGNDb.
    NetScopeFilter f;
    f.protected_nets = {R"(re:\bGND\b)"};
    CHECK(f.validate().empty());
    CHECK(f.net_protected("GND"));
    CHECK_FALSE(f.net_protected("bGNDb"));
}

TEST_CASE("normalize_existing_copper ignores Pad::pos lying outside offset layer copper (review #3.3)",
          "[existing_normalize][existing][normalize]") {
    Board b = minimal_board(2);
    const int n = add_net(b, "SIG");
    // Pad pin origin is (2000, 5000), while its F.Cu copper is offset to x in [2500, 3500].
    add_pad(b, "P1", "1", n, {2000, 5000}, 0, Shape::rect(2500, 4800, 3500, 5200));
    b.fixed_wires.push_back({n, 0, 250.0, {{2001.0, 5000}, {6000, 5000}}});

    ExistingNormalizeOptions opt;
    opt.snap_tolerance_um = 2.0;
    const ExistingNormalizeStats st = detail::normalize_existing_copper(b, opt);
    CHECK(st.endpoints_snapped_to_pad == 0);
    CHECK(b.fixed_wires[0].pts.front().x == 2001.0);
}

TEST_CASE("normalize_existing_copper rejects snaps that would violate clearance to foreign copper (review #3.4)",
          "[existing_normalize][existing][normalize]") {
    Board b = minimal_board(2);
    const int net_a = add_net(b, "A");
    const int net_b = add_net(b, "B");
    add_pad(b, "A1", "1", net_a, {2000, 5000}, 0, Shape::circle({2000, 5000}, 400));
    add_pad(b, "A2", "1", net_a, {8000, 5001.5}, 0, Shape::circle({8000, 5001.5}, 400));
    // Track A: (2000, 5000) -> (8000, 5000), width 250, clearance 200.
    // Foreign track B: (2000, 5450) -> (8000, 5450), width 250 -> exact legal gap 200.0 um.
    // Snapping A's end to (8000, 5001.5) would cut the gap to 198.5 um < 200 um -> MUST reject!
    b.fixed_wires.push_back({net_a, 0, 250.0, {{2000, 5000}, {8000, 5000}}});
    b.fixed_wires.push_back({net_b, 0, 250.0, {{2000, 5450}, {8000, 5450}}});

    ExistingNormalizeOptions opt;
    opt.snap_tolerance_um = 2.0;
    const ExistingNormalizeStats blocked = detail::normalize_existing_copper(b, opt);
    CHECK(blocked.endpoints_snapped_to_pad == 0);
    CHECK(b.fixed_wires[0].pts.back().y == 5000.0);

    // Move foreign track B 10 um further away (new gap 208.5 um >= 200 um) -> snap is safe & accepted!
    b.fixed_wires[1].pts = {{2000, 5460}, {8000, 5460}};
    const ExistingNormalizeStats ok = detail::normalize_existing_copper(b, opt);
    CHECK(ok.endpoints_snapped_to_pad == 1);
    CHECK(b.fixed_wires[0].pts.back().y == 5001.5);
}

TEST_CASE("NetScopeFilter and analyse_existing fail closed when any scope regex is invalid (review #3.5)",
          "[existing_normalize][existing][normalize]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 8000, 5000}};
    s.nets = {{"GND", {"T1-1", "T2-1"}}};
    s.wiring =
        "    (wire (path F.Cu 250 2000 5000 8000 5000) (net GND))\n"
        "    (wire (path F.Cu 250 5000 5000 5000 7000) (net GND))\n";  // dangling stub
    Board b = read_dsn(make_dsn(s));
    const std::vector<uint8_t> all(b.nets.size(), 1);

    // Invalid protected_nets regex -> every net becomes immutable (neither rerouted nor pruned).
    NetScopeFilter bad_prot;
    bad_prot.protected_nets = {"re:(GND"};
    CHECK_FALSE(bad_prot.validate().empty());
    CHECK(bad_prot.net_protected("GND"));
    CHECK_FALSE(bad_prot.net_routable("GND"));
    CHECK(bad_prot.routable_mask(b) == std::vector<uint8_t>{0});
    const auto ec1 = detail::analyse_existing(b, all, all, bad_prot);
    for (Removal r : ec1.seg_removed) CHECK(r == Removal::Kept);

    // Invalid exclude_patterns regex -> fail closed.
    NetScopeFilter bad_excl;
    bad_excl.exclude_patterns = {"re:[bad"};
    CHECK_FALSE(bad_excl.net_included("GND"));
    const auto ec2 = detail::analyse_existing(b, all, all, bad_excl);
    for (Removal r : ec2.seg_removed) CHECK(r == Removal::Kept);

    // Invalid inline exclusion regex -> fail closed.
    NetScopeFilter bad_inline;
    bad_inline.include_patterns = {"*", "!re:[bad"};
    CHECK_FALSE(bad_inline.net_included("GND"));
    const auto ec3 = detail::analyse_existing(b, all, all, bad_inline);
    for (Removal r : ec3.seg_removed) CHECK(r == Removal::Kept);
}

TEST_CASE("locked copper counts as an anchor so unlocked tracks to a locked via survive drop_dangling (review #3.6)",
          "[existing_normalize][existing][normalize]") {
    BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 14000, 5000}};
    s.nets = {{"N", {"T1-1", "T2-1"}}};
    // One pad T1, an unlocked track to a locked via at (8000, 5000), and no pour.
    s.wiring =
        "    (wire (path F.Cu 250 2000 5000 8000 5000) (net N))\n"
        "    (via \"Via[0-1]_600:300_um\" 8000 5000 (net N))\n";
    Board b = read_dsn(make_dsn(s));

    NetScopeFilter scope;
    scope.fixed_wire_ids = {"w-unlocked"};
    scope.fixed_via_ids = {"v-locked"};
    scope.locked_copper_ids = {"v-locked"};

    const auto ec = detail::analyse_existing(b, {}, net_flags(b, {"N"}), scope);
    REQUIRE(ec.segs.size() == 1);
    REQUIRE(ec.via_removed.size() == 1);
    CHECK(ec.seg_removed[0] == Removal::Kept);
    CHECK(ec.via_removed[0] == Removal::Kept);
    CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "T1"))] >= 0);
    CHECK(ec.pad_group[static_cast<std::size_t>(pad_of(b, "T1"))] == ec.via_group[0]);
}

TEST_CASE("exact off-board cap containment rejects rim protrusions between discrete sample angles (review #3.7)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    const int net_a = add_net(b, "A");
    // Exact review counterexample: circular pad at (300, 5000), r = 610 (extends to x = -310).
    add_pad(b, "P1", "1", net_a, {300, 5000}, -1, Shape::circle({300, 5000}, 610));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);
    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 1);
    const StaticChecker chk(b, opt);

    // Disk at (25, 5400), r = 125: off-board rim reaches 610.412 um from (300, 5000) > 610 -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_a, 0, false, Shape::circle({25, 5400}, 125), 0, wins));
    // Slightly smaller radius r = 124: farthest off-board rim is 609.412 um <= 610 -> ACCEPTED!
    CHECK(chk.clear_with_edge_windows(net_a, 0, false, Shape::circle({25, 5400}, 124), 0, wins));
}

TEST_CASE("non-crossing edge-adjacent pad requires track copper to stay at least as far from edge as pad (review #3.8)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    const int net_sig = add_net(b, "SIG");
    // J3 fixture: capsule pad y in [250..1500], r = 100 -> pad edge distance is 150 um (does NOT cross outline).
    add_pad(b, "J3", "1", net_sig, {12000, 875}, 0, Shape::capsule({12000, 250}, {12000, 1500}, 100));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);
    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 1);
    CHECK_FALSE(wins[0].crosses_outline);
    const StaticChecker chk(b, opt);

    // Exact review counterexample: r = 75 track from (12000, 75) to (12000, 1000) touches y = 0 < 150 -> REJECTED!
    CHECK_FALSE(chk.clear_with_edge_windows(net_sig, 0, false, Shape::capsule({12000, 75}, {12000, 1000}, 75), 0, wins));
    // Track ending at pad cap center (12000, 250) with r = 75 stays 175 um >= 150 um from edge -> ACCEPTED!
    CHECK(chk.clear_with_edge_windows(net_sig, 0, false, Shape::capsule({12000, 250}, {12000, 1000}, 75), 0, wins));
}

TEST_CASE("spatially indexed T-joint splitting and snapping scale cleanly with deterministic tie-breaking (review #3.9)",
          "[existing_normalize][existing][normalize]") {
    Board b = minimal_board(2);
    const int n = add_net(b, "BUS");
    // 2000 disjoint segments spread across a large board plus one T-joint and one 1.0 um endpoint snap.
    for (int i = 0; i < 2000; ++i) {
        const double x = 1000.0 + i * 500.0;
        b.fixed_wires.push_back({n, 0, 200.0, {{x, 1000.0}, {x + 200.0, 1000.0}}});
    }
    // Host wire and T-joint branch.
    const std::size_t host_idx = b.fixed_wires.size();
    b.fixed_wires.push_back({n, 0, 200.0, {{1000.0, 5000.0}, {5000.0, 5000.0}}});
    b.fixed_wires.push_back({n, 0, 200.0, {{3000.0, 7000.0}, {3000.0, 5000.0}}});
    // Equal-distance tie-break: two earlier wire ends at (8000, 5000) and (8002.5, 5000) (> 2.0 um
    // apart so they don't snap to each other); new end at (8001.25, 5000) is equidistant (1.25 um)
    // and must deterministically snap to the lower-index earlier endpoint (8000, 5000).
    b.fixed_wires.push_back({n, 0, 200.0, {{7000.0, 5000.0}, {8000.0, 5000.0}}});
    b.fixed_wires.push_back({n, 0, 200.0, {{9000.0, 5000.0}, {8002.5, 5000.0}}});
    const std::size_t tie_idx = b.fixed_wires.size();
    b.fixed_wires.push_back({n, 0, 200.0, {{8001.25, 5000.0}, {8001.25, 7000.0}}});

    ExistingNormalizeOptions opt;
    opt.snap_tolerance_um = 2.0;
    const ExistingNormalizeStats st = detail::normalize_existing_copper(b, opt);
    CHECK(st.t_joints_split == 1);
    CHECK(b.fixed_wires[host_idx].pts.size() == 3);
    CHECK(st.endpoints_snapped_to_wire == 1);
    CHECK(b.fixed_wires[tie_idx].pts.front().x == 8000.0);
}

TEST_CASE("normalize_existing_copper is strictly idempotent when pad and via anchors overlap (review #3.10)",
          "[existing_normalize][existing][normalize]") {
    Board b = minimal_board(2);
    const int n = add_net(b, "SIG");
    // Exact review counterexample: pad at (2000, 5000), spanning via at (2001.5, 5000), wire end at (2003, 5000).
    add_pad(b, "P1", "1", n, {2000.0, 5000.0}, 0, Shape::circle({2000.0, 5000.0}, 400.0));
    b.fixed_vias.push_back({n, 0, {2001.5, 5000.0}});
    b.fixed_wires.push_back({n, 0, 250.0, {{2003.0, 5000.0}, {8000.0, 5000.0}}});

    ExistingNormalizeOptions opt;
    opt.snap_tolerance_um = 2.0;
    opt.split_t_joints = false;

    const ExistingNormalizeStats first = detail::normalize_existing_copper(b, opt);
    CHECK(first.endpoints_snapped_to_via == 1);
    CHECK(first.endpoints_snapped_to_pad == 0);
    CHECK(b.fixed_wires[0].pts.front().x == 2001.5);

    // Second call must preserve the exact via anchor (0 snaps, no 3 um drift to pad!).
    const ExistingNormalizeStats second = detail::normalize_existing_copper(b, opt);
    CHECK(second.endpoints_snapped_to_via == 0);
    CHECK(second.endpoints_snapped_to_pad == 0);
    CHECK(b.fixed_wires[0].pts.front().x == 2001.5);
}

TEST_CASE("edge_pad_outline_windows detects pads crossing acute board corners via vertex bisector (review #3.11)",
          "[existing_normalize][existing][normalize][obstacles][off_board]") {
    Board b = minimal_board(2);
    // Exact review counterexample: acute triangular outline with 5.7 deg apex at (0, 0).
    b.boundaries = {{{0.0, 0.0}, {20000.0, 0.0}, {20000.0, 2000.0}}};
    const int n = add_net(b, "SIG");
    const int p_acute = add_pad(b, "P1", "1", n, {-950.0, 0.0}, -1, Shape::circle({-950.0, 0.0}, 1000.0));

    const auto wins = detail::edge_pad_outline_windows(b, 500.0);
    REQUIRE(wins.size() == 1);
    CHECK(wins[0].pad == p_acute);
    CHECK(wins[0].crosses_outline);
}

TEST_CASE("capsule outline checks on many-edge polygonal outlines reject distant edges via AABB fast path (review #3.12)",
          "[existing_normalize][existing][normalize][obstacles]") {
    Board b = minimal_board(2);
    // 200-edge circular board outline of radius 10000 centered at (10000, 10000).
    std::vector<Vec2> poly;
    constexpr int kEdges = 200;
    constexpr double kPi = 3.14159265358979323846;
    for (int i = 0; i < kEdges; ++i) {
        const double ang = 2.0 * kPi * i / kEdges;
        poly.push_back({10000.0 + 10000.0 * std::cos(ang), 10000.0 + 10000.0 * std::sin(ang)});
    }
    b.boundaries = {std::move(poly)};
    const int n = add_net(b, "SIG");
    add_pad(b, "E1", "1", n, {20000.0, 10000.0}, -1, Shape::circle({20000.0, 10000.0}, 600.0));

    RouterOptions raw;
    raw.edge_clearance_um = 500.0;
    raw.clearance_margin_um = 10.0;
    const RouterOptions opt = detail::with_margin(raw);
    const auto wins = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
    REQUIRE(wins.size() == 1);
    const StaticChecker chk(b, opt);

    // Interior tracks far from all 200 edges pass quickly; entry into E1 passes; off-board fails.
    for (int i = 0; i < 50; ++i) {
        CHECK(chk.clear_with_edge_windows(n, 0, false,
                                          Shape::capsule({6000.0, 6000.0 + i * 100.0}, {14000.0, 6000.0 + i * 100.0}, 125.0),
                                          0, wins));
    }
    CHECK(chk.clear_with_edge_windows(n, 0, false, Shape::capsule({18000.0, 10000.0}, {19800.0, 10000.0}, 125.0), 0, wins));
    CHECK_FALSE(chk.clear_with_edge_windows(n, 0, false, Shape::capsule({10000.0, 18000.0}, {10000.0, 20500.0}, 125.0), 0, wins));
}


// ---------------------------------------------------------------- Plan Item 93: pour-crossing drop_dangling

TEST_CASE("drop_dangling keeps trace crossing a copper pour without endpoints or vias inside it",
          "[existing_normalize][existing][item93]") {
    SECTION("pad-anchored trace crossing a same-net pour without endpoints inside the pour is kept; outer tail pruned") {
        Board b = minimal_board(2);
        const int gnd = add_net(b, "GND");
        const int p1 = add_pad(b, "P1", "1", gnd, {2000.0, 5000.0}, 0, Shape::circle({2000.0, 5000.0}, 400.0));

        Plane pl;
        pl.net = gnd;
        pl.layer = 0;
        pl.outline = {{4000.0, 2000.0}, {7000.0, 2000.0}, {7000.0, 8000.0}, {4000.0, 8000.0}};
        b.planes.push_back(pl);

        // Segment 0 crosses the pour from P1 (x=2000) to x=9000 with neither endpoint inside [4000, 7000].
        // Segment 1 is an unanchored tail strictly outside the pour (x=9000 -> x=13000).
        b.fixed_wires.push_back({gnd, 0, 250.0, {{2000.0, 5000.0}, {9000.0, 5000.0}, {13000.0, 5000.0}}});

        const auto ec = detail::analyse_existing(b, {}, {1});
        REQUIRE(ec.segs.size() == 2);
        CHECK(ec.seg_removed[0] == Removal::Kept);
        CHECK(ec.seg_removed[1] == Removal::Dangling);
        const int grp = ec.pad_group[static_cast<std::size_t>(p1)];
        REQUIRE(grp >= 0);
        REQUIRE(static_cast<std::size_t>(grp) < ec.group_pour.size());
        CHECK(ec.group_pour[static_cast<std::size_t>(grp)] == 1);
    }

    SECTION("isolated trace crossing one pour is pruned; trace bridging two separate same-net pours is kept") {
        Board b = minimal_board(2);
        const int gnd = add_net(b, "GND");

        Plane pl_a;
        pl_a.net = gnd;
        pl_a.layer = 0;
        pl_a.outline = {{3000.0, 2000.0}, {5000.0, 2000.0}, {5000.0, 8000.0}, {3000.0, 8000.0}};
        Plane pl_b;
        pl_b.net = gnd;
        pl_b.layer = 0;
        pl_b.outline = {{9000.0, 2000.0}, {11000.0, 2000.0}, {11000.0, 8000.0}, {9000.0, 8000.0}};
        b.planes.push_back(pl_a);
        b.planes.push_back(pl_b);

        // Wire 0 crosses only pl_a with no pads/vias -> dangling.
        b.fixed_wires.push_back({gnd, 0, 250.0, {{1000.0, 3000.0}, {7000.0, 3000.0}}});
        // Wire 1 crosses both pl_a and pl_b with neither endpoint inside either pour -> kept pour bridge.
        b.fixed_wires.push_back({gnd, 0, 250.0, {{1000.0, 6000.0}, {13000.0, 6000.0}}});

        const auto ec = detail::analyse_existing(b, {}, {1});
        REQUIRE(ec.segs.size() == 2);
        CHECK(ec.seg_removed[0] == Removal::Dangling);
        CHECK(ec.seg_removed[1] == Removal::Kept);
    }

    SECTION("trace inside a pour cutout window is pruned; trace crossing solid rim and wrong-layer pours handled") {
        Board b = minimal_board(2);
        const int gnd = add_net(b, "GND");
        const int pwr = add_net(b, "PWR");
        add_pad(b, "P_IN", "1", gnd, {5000.0, 5000.0}, 0, Shape::circle({5000.0, 5000.0}, 300.0));
        add_pad(b, "P_OUT", "1", gnd, {1000.0, 5000.0}, 0, Shape::circle({1000.0, 5000.0}, 300.0));
        add_pad(b, "P_BOT", "1", gnd, {1000.0, 2500.0}, 1, Shape::circle({1000.0, 2500.0}, 300.0));
        add_pad(b, "P_PWR", "1", pwr, {1000.0, 7500.0}, 0, Shape::circle({1000.0, 7500.0}, 300.0));

        Plane pl;
        pl.net = gnd;
        pl.layer = 0;
        pl.outline = {{3000.0, 1000.0}, {10000.0, 1000.0}, {10000.0, 9000.0}, {3000.0, 9000.0}};
        // Window cutout [4000, 9000] x [3000, 7000] encloses P_IN and wire 0.
        pl.windows.push_back({{4000.0, 3000.0}, {9000.0, 3000.0}, {9000.0, 7000.0}, {4000.0, 7000.0}});
        b.planes.push_back(pl);

        // Wire 0 stays strictly inside the window cutout -> does not touch solid pour -> pruned.
        b.fixed_wires.push_back({gnd, 0, 250.0, {{5000.0, 5000.0}, {8000.0, 5000.0}}});
        // Wire 1 starts at P_OUT, crosses the solid rim at x=3000..4000, ends inside window -> kept.
        b.fixed_wires.push_back({gnd, 0, 250.0, {{1000.0, 5000.0}, {4500.0, 5000.0}}});
        // Wire 2 is on B.Cu crossing the F.Cu pour -> wrong layer -> pruned.
        b.fixed_wires.push_back({gnd, 1, 250.0, {{1000.0, 2500.0}, {12000.0, 2500.0}}});
        // Wire 3 is on foreign net PWR crossing the GND pour -> wrong net -> pruned.
        b.fixed_wires.push_back({pwr, 0, 250.0, {{1000.0, 7500.0}, {12000.0, 7500.0}}});

        const auto ec = detail::analyse_existing(b, {}, {1, 1});
        REQUIRE(ec.segs.size() == 4);
        CHECK(ec.seg_removed[0] == Removal::Dangling);
        CHECK(ec.seg_removed[1] == Removal::Kept);
        CHECK(ec.seg_removed[2] == Removal::Dangling);
        CHECK(ec.seg_removed[3] == Removal::Dangling);
    }
}

TEST_CASE("The groups of kept copper agree with the distance of each pair of pieces", "[existing][incremental][item384]") {
    std::mt19937 random(384);
    const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    int joined = 0, alone = 0;
    for (int round = 0; round < 60; ++round) {
        CAPTURE(round);
        Board b = minimal_board();
        const int nets = 1 + pick(3);
        for (int n = 0; n < nets; ++n) add_net(b, "N" + std::to_string(n));
        // Each fifth round has all points on one line.
        const int wires = 1 + pick(120);
        for (int k = 0; k < wires; ++k) {
            FixedWire wire{pick(nets), pick(2), 50.0 + 50 * pick(4), {}};
            Vec2 at{100.0 * pick(200), round % 5 == 4 ? 5000.0 : 100.0 * pick(100)};
            const int step = pick(10) == 0 ? 8000 : 400;  // Some pieces are long.
            for (int i = 0; i < 2 + pick(5); ++i) {
                wire.pts.push_back(at);
                at.x += pick(2 * step + 1) - step + 0.25 * pick(4);
                if (round % 5 != 4) at.y += pick(2 * step + 1) - step;
            }
            b.fixed_wires.push_back(wire);
        }
        const auto ec = detail::analyse_existing(b, {}, {});
        const std::size_t n = ec.segs.size();
        std::vector<std::size_t> root(n);
        std::iota(root.begin(), root.end(), std::size_t{0});
        const auto find = [&](std::size_t i) {
            while (root[i] != i) i = root[i];
            return i;
        };
        std::vector<int> size(n, 0);
        bool same = true;
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < i; ++j) {
                const auto &s = ec.segs[i], &t = ec.segs[j];
                if (s.net == t.net && s.layer == t.layer &&
                    shapes_connect(Shape::capsule(s.a, s.b, s.width * 0.5),
                                   Shape::capsule(t.a, t.b, t.width * 0.5)))
                    root[find(i)] = find(j);
            }
        for (std::size_t i = 0; i < n; ++i) ++size[find(i)];
        for (std::size_t i = 0; i < n; ++i) {
            const bool single = size[find(i)] == 1;
            ++(single ? alone : joined);
            same &= (ec.seg_group[i] < 0) == single;
            for (std::size_t j = 0; j < i; ++j) same &= single || (ec.seg_group[i] == ec.seg_group[j]) == (find(i) == find(j));
        }
        CHECK(same);
    }
    CHECK(joined > 1000);
    CHECK(alone > 100);
}

TEST_CASE("Scope regex classes decode escaped bytes and reject invalid bounds", "[existing][item576]") {
    std::string error;
    for (const char c : std::string("\n\t\r-]\\")) {
        CHECK(NetScopeFilter::pattern_matches(R"(re:[\t\n\r\-\]\\])", std::string(1, c), true, &error));
        CHECK(error.empty());
    }
    NetScopeFilter scope;
    scope.protected_nets = {R"(re:[^\n]+)"};
    CHECK(scope.net_protected("GND"));
    CHECK_FALSE(scope.net_protected("G\nD"));
    CHECK_FALSE(NetScopeFilter::pattern_matches(R"(re:[\t\n\r])", "n"));
    CHECK(NetScopeFilter::pattern_matches(R"(re:[\t-\r][\w-][\d])", "\n-3"));
    CHECK(NetScopeFilter::pattern_matches(R"(re:[^\r])", "r"));
    for (const auto* pattern : {R"(re:[\q])", R"(re:[\1])", R"(re:[a-\x])", R"(re:[\w-z])",
                                R"(re:[0-\d])", R"(re:[\r-\n])", R"(re:[a-\)"}) {
        CAPTURE(pattern);
        CHECK_FALSE(NetScopeFilter::pattern_matches(pattern, "a", true, &error));
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("Only editable wires move or split, and locked wires remain targets", "[existing][item576]") {
    Board b = minimal_board();
    const int n = add_net(b, "SELECT");
    b.fixed_wires = {{n, 0, 100, {{2000, 4000}, {5001, 4000}}},
                     {n, 0, 100, {{5000, 4000}, {9000, 4000}}},
                     {n, 0, 100, {{7000, 4000}, {7000, 7000}}, true},
                     {n, 0, 100, {{3000, 4000}, {3000, 7000}}, true}};
    add_pad(b, "P1", "1", n, {9001, 4000}, 0, Shape::circle({9001, 4000}, 150));
    add_pad(b, "P2", "1", n, {7000, 7001}, 0, Shape::circle({7000, 7001}, 150));
    NetScopeFilter scope;
    scope.fixed_wire_ids = {"free", "z", "a", "b"};
    scope.fixed_via_ids = {"v", "missing"};
    scope.locked_copper_ids = {"z", "v", "a", "z", ""};
    CHECK(scope.via_locked(0));
    CHECK_FALSE(scope.via_locked(1));
    CHECK_FALSE(scope.copper_id_locked(""));
    RouterOptions route;
    route.only_parts = {"P2"};
    ExistingNormalizeOptions opt;
    opt.editable_wires = scope.editable_wires(b, route);
    CHECK(opt.editable_wires == std::vector<uint8_t>{1, 0, 0, 0});
    const auto st = detail::normalize_existing_copper(b, opt);
    CHECK(st.endpoints_snapped_to_wire == 1);
    CHECK(st.endpoints_snapped_to_pad == 0);
    CHECK(st.t_joints_split == 1);
    CHECK(b.fixed_wires[0].pts.back().x == 5000);
    CHECK(b.fixed_wires[1].pts.size() == 2);
    CHECK(b.fixed_wires[1].pts.back().x == 9000);
    CHECK(b.fixed_wires[2].pts.back().y == 7000);
    CHECK(detail::split_existing_t_joints(b, detail::kTouchTol, opt.editable_wires).t_joints_split == 0);

    route.only_parts.clear();
    route.only_nets = {"OTHER"};
    CHECK(scope.editable_wires(b, route)[0] == 0);
    route.reroute_nets = {"SELECT"};
    CHECK(scope.editable_wires(b, route)[0] == 1);
    route.protected_nets = {"SELECT"};
    CHECK(scope.editable_wires(b, route)[0] == 0);
    route.protected_nets.clear();
    scope.exclude_patterns = {"SEL*"};
    CHECK(scope.editable_wires(b, route)[0] == 0);
    scope.exclude_patterns.clear();
    scope.protected_nets = {R"(re:[\q])"};
    CHECK(scope.editable_wires(b, route)[0] == 0);

    b.fixed_wires[1].locked = true;
    CHECK(detail::normalize_existing_copper(b).t_joints_split == 0);
    CHECK(b.fixed_wires[1].pts.back().x == 9000);
    CHECK(b.fixed_wires[2].pts.back().y == 7000);
}

TEST_CASE("A snap must keep the clearance to each obstacle", "[existing][item576]") {
    Board b = minimal_board();
    const int n = add_net(b, "A"), foreign = add_net(b, "B");
    b.fixed_wires.push_back({n, 0, 200, {{2000, 5000}, {8000, 5000}}});
    add_pad(b, "J1", "1", n, {8000, 5001.5}, 0, Shape::circle({8000, 5001.5}, 50));
    ExistingNormalizeOptions opt;
    opt.edge_clearance_um = 700;
    SECTION("pad clearance floor exceeds the net clearance") {
        b.pad_clearances.push_back({"pad", foreign, 700, {{0, Shape::circle({8000, 5900}, 100)}}, {}});
    }
    SECTION("the hole clearance applies on all layers") {
        opt.hole_clearance_um = 700;
        b.pad_clearances.push_back({"hole", foreign, 0, {}, {Shape::circle({8000, 5900}, 100)}});
    }
    SECTION("cutout") {
        b.cutouts.push_back(Shape::rect(7800, 5800, 8200, 6200));
    }
    SECTION("outline edge with both endpoints inside") {
        b.boundaries.front()[2].y = b.boundaries.front()[3].y = 5800;
    }
    SECTION("a new crossing of an interior boundary") {
        b.boundaries.push_back({{7600, 5800}, {7800, 5800}, {7800, 6100}, {7600, 6100}});
    }
    SECTION("minimum clearance to a via") {
        opt.min_clearance_um = 700;
        b.fixed_vias.push_back({foreign, 0, {8000, 6100}});
    }
    CHECK(detail::normalize_existing_copper(b, opt).endpoints_snapped_to_pad == 0);
    CHECK(b.fixed_wires[0].pts.back().y == 5000);
    b.pad_clearances.clear();
    b.cutouts.clear();
    b.boundaries = minimal_board().boundaries;
    b.fixed_vias.clear();
    CHECK(detail::normalize_existing_copper(b, opt).endpoints_snapped_to_pad == 1);
}

TEST_CASE("A snap must preserve each same-net contact along the segment", "[existing][item576]") {
    Board b = minimal_board();
    const int n = add_net(b, "A");
    b.fixed_wires.push_back({n, 0, 200, {{2000, 5000}, {8000, 5000}}});
    add_pad(b, "J1", "1", n, {8000, 5001.5}, 0, Shape::circle({8000, 5001.5}, 50));
    SECTION("pad") {
        add_pad(b, "J2", "1", n, {7000, 4801}, 0, Shape::circle({7000, 4801}, 100));
    }
    SECTION("locked wire") {
        b.fixed_wires.push_back({n, 0, 200, {{7000, 2000}, {7000, 4801}}, true});
    }
    SECTION("via") {
        b.fixed_vias.push_back({n, 0, {7000, 4601}});
    }
    SECTION("pour") {
        b.planes.push_back({n, 0, {{7000, 4000}, {7600, 4000}, {7600, 4901}, {7000, 4901}}, {}});
    }
    CHECK(detail::normalize_existing_copper(b).endpoints_snapped_to_pad == 0);
    CHECK(b.fixed_wires[0].pts.back().y == 5000);
}

TEST_CASE("A pad snap cannot disconnect a branch from its host", "[existing][item576]") {
    Board b = minimal_board();
    const int n = add_net(b, "N");
    add_pad(b, "J1", "1", n, {2000, 5000}, 0, Shape::circle({2000, 5000}, 200));
    add_pad(b, "J2", "1", n, {5000, 5251.3}, 0, Shape::circle({5000, 5251.3}, 50));
    b.fixed_wires = {{n, 0, 250, {{2000, 5000}, {8000, 5000}}},
                     {n, 0, 250, {{5000, 5249.8}, {5000, 8000}}}};
    CHECK(detail::normalize_existing_copper(b).endpoints_snapped_to_pad == 0);
    const auto ec = detail::analyse_existing(b, {}, {});
    REQUIRE(ec.pad_group[0] >= 0);
    CHECK(ec.pad_group[0] == ec.pad_group[1]);
}

TEST_CASE("A wire can leave a keepout that permits its net", "[existing][item576]") {
    for (auto kind : {Keepout::Kind::Wire, Keepout::Kind::All}) {
        for (auto source : {Keepout::Source::Other, Keepout::Source::RuleArea}) {
            CAPTURE(kind, source);
            Board b = minimal_board();
            const int n = add_net(b, "N");
            add_pad(b, "P1", "1", n, {8000, 5001.5}, 0, Shape::circle({8000, 5001.5}, 50));
            b.fixed_wires.push_back({n, 0, 200, {{2000, 5000}, {8000, 5000}}});
            Keepout ko{kind, 0, Shape::rect(7000, 4500, 8100, 4901)};
            ko.allowed_net = n;
            ko.source = source;
            b.keepouts.push_back(ko);
            REQUIRE(detail::normalize_existing_copper(b).endpoints_snapped_to_pad == 1);
            const auto& pts = b.fixed_wires[0].pts;
            CHECK(pts.back().y == 5001.5);
            CHECK(dist_segment_shape(pts.front(), pts.back(), ko.shape) > 100);
        }
    }
}

TEST_CASE("A snap must keep the net clearance to a fixed drill on a layer without copper", "[existing][item576]") {
    Board b = minimal_board(4);
    const int n = add_net(b, "N");
    const int other = add_net(b, "OTHER");
    add_pad(b, "P1", "1", n, {8000, 5001.5}, 3, Shape::circle({8000, 5001.5}, 50));
    b.fixed_wires.push_back({n, 3, 200, {{2000, 5000}, {8000, 5000}}});
    b.vias[0].backdrill_from = 2;
    b.vias[0].backdrill_to = 3;
    b.fixed_vias.push_back({other, 0, {7000, 5450}});
    ExistingNormalizeOptions opt;
    opt.hole_clearance_um = 100;
    CHECK(detail::normalize_existing_copper(b, opt).endpoints_snapped_to_pad == 0);
    b.fixed_vias[0].pos.y += 2;
    CHECK(detail::normalize_existing_copper(b, opt).endpoints_snapped_to_pad == 1);
}

TEST_CASE("A single DSN layer stays distinct from the default through span", "[existing][item576]") {
    BoardSpec s;
    s.layers = 4;
    s.comps = {{"SMD1", "S1", 2000, 5000, "back"}};
    s.nets = {{"N", {"S1-1"}}};
    s.extra_library = "    (padstack ViaFront (shape (circle F.Cu 600)) (attach off))\n";
    s.wiring = "    (via ViaFront 7000 5000 (net N))\n"
               "    (wire (path B.Cu 200 2000 5000 7001 5000) (net N))\n";
    Board b = read_dsn(make_dsn(s));
    REQUIRE(b.fixed_vias.size() == 1);
    const auto& fv = b.fixed_vias.front();
    CHECK(resolve_via_span(b, fv) == LayerSpan{0, 0});
    CHECK_FALSE(via_touches_layer(b, fv, 3));
    CHECK(detail::normalize_existing_copper(b).endpoints_snapped_to_via == 0);
    int copper = 0;
    for (const auto& item : detail::build_static_items(b, {})) {
        if (!item.is_fixed_via) continue;
        CHECK(item.layer == 0);
        ++copper;
    }
    CHECK(copper == 1);
    std::ostringstream ses;
    // Inspection retains the layer. Routing cannot use a via with no layer change.
    CHECK_THROWS_AS(write_ses(ses, b, {}, "front.ses", "front.dsn"), std::invalid_argument);
    CHECK(ses.str().empty());
}

TEST_CASE("Different index sizes and legacy via spans preserve the correct targets", "[existing][item576]") {
    Board b = minimal_board(4);
    const int n = add_net(b, "N");
    b.vias = {{"through", 600, 300}, {"front", 600, 300}};
    b.vias[1].layer_from = b.vias[1].layer_to = 0;
    add_pad(b, "P1", "1", n, {2000, 5000}, 3, Shape::circle({2000, 5000}, 250));
    b.fixed_vias = {{n, 0, {6000, 5000}}, {n, 1, {12000, 5000}}};
    b.fixed_wires = {{n, 3, 200, {{2001, 5000}, {6001, 5000}}},
                     {n, 0, 200, {{3000, 5000}, {15000, 5000}}},
                     {n, 3, 200, {{9000, 5000}, {12001, 5000}}}};
    const auto stats = detail::normalize_existing_copper(b);
    CHECK(stats.endpoints_snapped_to_pad == 1);
    CHECK(stats.endpoints_snapped_to_via == 1);
    CHECK(stats.t_joints_split == 2);
    CHECK(b.fixed_wires[0].pts.back().x == 6000);
    CHECK(b.fixed_wires[2].pts.back().x == 12001);
    const auto ec = detail::analyse_existing(b, {}, {});
    REQUIRE(ec.pad_group[0] >= 0);
    CHECK(ec.pad_group[0] == ec.via_group[0]);
    CHECK(ec.pad_group[0] == ec.via_group[1]);
    CHECK(ec.seg_group.back() == -1);
}

TEST_CASE("A single-pad ring survives only if its segment reaches the pour", "[existing][item576]") {
    Board b = minimal_board();
    const int n = add_net(b, "GND");
    add_pad(b, "J1", "1", n, {2000, 3000}, 0, Shape::circle({2000, 3000}, 300));
    b.fixed_wires.push_back({n, 0, 200, {{2000, 3000}, {9000, 3000}, {9000, 7000}, {2000, 7000}, {2000, 3000}}});
    b.planes.push_back({n, 0, {{4000, 6000}, {6000, 6000}, {6000, 8000}, {4000, 8000}}, {}});
    const auto kept = detail::analyse_existing(b, {}, {1});
    CHECK(kept.seg_removed == std::vector<Removal>(4, Removal::Kept));
    REQUIRE(kept.pad_group[0] >= 0);
    CHECK(kept.group_pour[kept.pad_group[0]] == 1);
    b.planes[0].windows = {{{4200, 6400}, {5800, 6400}, {5800, 7600}, {4200, 7600}}};
    // The solid rim still crosses the wire on both sides of the window.
    CHECK(detail::analyse_existing(b, {}, {1}).seg_removed == kept.seg_removed);
    b.planes[0].layer = 1;
    CHECK(detail::analyse_existing(b, {}, {1}).seg_removed == std::vector<Removal>(4, Removal::Dangling));
}

TEST_CASE("An edge pad must contain the full off-board sweep", "[existing][item576]") {
    Board b = minimal_board();
    const int n = add_net(b, "N");
    auto covered = [&](const Shape& trace, const Shape& pad) {
        EdgePadOutlineWindow w;
        w.net = n;
        w.pad_shape = pad;
        return detail::shape_outline_ok_with_windows(b, {w}, n, 0, false, trace);
    };
    // The tangent side crosses y = 0 at x = 1995.01. The three old disks miss this point.
    const Shape trace = Shape::capsule({2000, 100}, {3000, 0}, 100);
    CHECK_FALSE(covered(trace, Shape::rect(1998, -150, 3200, 200)));
    CHECK(covered(trace, Shape::rect(1994, -150, 3200, 200)));
    CHECK_FALSE(covered(Shape::capsule(trace.b, trace.a, trace.r), Shape::rect(1998, -150, 3200, 200)));
    CHECK_FALSE(covered(Shape::capsule({5885, 125}, {5750, 0}, 125), Shape::circle({5400, 300}, 610)));
    // A notch between the old samples leaves the centerline outside the pad.
    const Shape notch = Shape::polygon({{1000, -500}, {4000, -500}, {4000, -100}, {4200, -100},
                                        {4200, -500}, {12000, -500}, {12000, 200}, {1000, 200}});
    CHECK_FALSE(covered(Shape::capsule({2000, -300}, {10000, -300}, 50), notch));
    CHECK(covered(Shape::capsule({2000, -300}, {10000, -300}, 50), Shape::rect(1000, -500, 12000, 200)));
    CHECK(covered(Shape::capsule({2000, -300}, {10000, -300}, 0), Shape::rect(1000, -500, 12000, 200)));
    b.boundaries.push_back({{2800, 15}, {2900, 15}, {2900, 25}, {2800, 25}});
    CHECK_FALSE(covered(Shape::circle({2850, 100}, 105), Shape::rect(2600, -50, 3100, 5)));
    // Neither rim intersects the outline. The small disk surrounds only the hole.
    CHECK(covered(Shape::circle({2850, 150}, 149), Shape::rect(2700, 5, 3000, 40)));
    CHECK_FALSE(covered(Shape::circle({10000, 5000}, 30000), Shape::rect(-1, -1, 20001, 10001)));
}

TEST_CASE("A pad across one edge keeps the clearance to the next edge", "[existing][item576]") {
    Board b = minimal_board();
    const int n = add_net(b, "N");
    add_pad(b, "J1", "1", n, {300, 400}, 0, Shape::rect(-100, 200, 700, 600));
    const auto windows = detail::edge_pad_outline_windows(b, 500);
    REQUIRE(windows.size() == 1);
    REQUIRE(windows[0].crosses_outline);
    CHECK_FALSE(detail::edge_window_exempts(windows, n, 0, false, Shape::circle({300, 250}, 100),
                                            {0, 0}, {20000, 0}, 500));
    CHECK(detail::edge_window_exempts(windows, n, 0, false, Shape::circle({300, 300}, 100),
                                      {0, 0}, {20000, 0}, 500));
}
