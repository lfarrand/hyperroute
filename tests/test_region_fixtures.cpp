// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Roadmap step 24 / plan item 14 (prerequisite-independent fixture & oracle work):
//   - Minimal, license-safe synthetic reproductions of the item-24 net-level evidence for
//     interf_u (/DONE multi-blocker rip-up, /MA10 top-layer bus corridor layer-flip) and
//     StickHub (+1V8/+3.3V alternating 0.5 mm QFP corner with outside capacitors), plus an
//     impossible-region rollback reproduction.
//   - Executable oracle (tests/region_oracle.hpp) verifying exact clearance legality,
//     self_check invariants, physical electrical connectivity (complete & partial nets),
//     preservation of unchanged copper outside the regional net set, and byte-identical
//     rollback of losing attempts, with explicit positive and negative controls.
//
// The hosted regional implementations and their extra budget/rollback test are archived
// in bench/sweeps/2026-11-23_item14-region-screen after both candidates failed the targets.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "region_oracle.hpp"
#include "route_checks.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::RegionExpectation;
using krtest::RegionOracleReport;
using krtest::check_result_sound;
using krtest::copper_connected;
using krtest::copper_connections_routed;
using krtest::evaluate_region_oracle;
using krtest::make_dsn;
using krtest::session_text;

namespace {

int net_idx(const Board& b, const std::string& name) {
    const int idx = b.net_index(name);
    REQUIRE(idx >= 0);
    return idx;
}

std::set<int> net_set(const Board& b, std::initializer_list<const char*> names) {
    std::set<int> out;
    for (const char* n : names) out.insert(net_idx(b, n));
    return out;
}

bool explain_has_kind(const RouteResult& r, int ni, const std::string& kind) {
    for (const auto& ex : r.nets[static_cast<std::size_t>(ni)].explain)
        if (ex.kind == kind) return true;
    return false;
}

bool explain_names_blocker(const RouteResult& r, int ni, const std::string& blocker_name) {
    for (const auto& ex : r.nets[static_cast<std::size_t>(ni)].explain)
        for (const auto& blk : ex.blockers)
            if (blk.net == blocker_name && (blk.cells > 0 || blk.reverse_cells > 0)) return true;
    return false;
}

bool failure_mentions(const RegionOracleReport& rep, const std::string& needle) {
    return std::any_of(rep.failures.begin(), rep.failures.end(),
                       [&](const std::string& msg) { return msg.find(needle) != std::string::npos; });
}

RouterOptions interf_u_opts() {
    RouterOptions o;
    o.grid_um = 158.75;
    o.edge_clearance_um = 300;
    o.explain_unrouted = true;
    o.self_check = true;
    return o;
}

RouterOptions stickhub_opts() {
    RouterOptions o;
    o.grid_um = 71.4286;
    o.edge_clearance_um = 300;
    o.explain_unrouted = true;
    o.self_check = true;
    return o;
}

// -----------------------------------------------------------------------------
// Fixture 1: interf_u /DONE class (2-layer THT/PGA multi-blocker rip-up).
//
// Rules match interf_u: 400 um track width, 254 um clearance, 158.75 um grid, 2 layers.
// DONE_SYN connects U8-20 (inside a west pocket whose only doorway is on F.Cu) to U9-L11
// (inside an east pocket whose only doorway is on B.Cu), so DONE_SYN must exit U8-20 on
// F.Cu, change layer via a through via, and enter U9-L11 on B.Cu.
//   - BLK_A's existing F.Cu copper detours across U8-20's F.Cu doorway (700 um from wall:
//     legal on its own, too tight for a second 400 um track or via to slip past).
//   - BLK_B's existing B.Cu copper detours across U9-L11's B.Cu doorway the same way.
//   - BYSTANDER sits outside the congested pockets and must remain untouched.
// Neither single-blocker rip-up unblocks DONE_SYN; moving BLK_A and BLK_B together opens
// both doorways and lets DONE_SYN complete cleanly.
// -----------------------------------------------------------------------------
BoardSpec interf_u_done_spec() {
    BoardSpec s;
    s.w = 28000;
    s.h = 18000;
    s.layers = 2;
    s.width = 400;
    s.clearance = 254;
    s.extra_library =
        "    (image PgaPin (pin Round[A]Pad_1000_um 1 0 0))\n"
        "    (padstack Round[A]Pad_1000_um"
        " (shape (circle F.Cu 1000)) (shape (circle B.Cu 1000)) (attach off))\n";

    // West pocket around U8-20 (5000, 10000): B.Cu sealed on all 4 sides; F.Cu has a 1400 um
    // doorway on its east wall (x = 7400..8000, y = 9300..10700).
    // East pocket around U9-L11 (23000, 10000): F.Cu sealed on all 4 sides; B.Cu has a 1400 um
    // doorway on its west wall (x = 20000..20600, y = 9300..10700).
    s.extra_structure =
        // West pocket: top, bottom, west walls on both layers
        "    (keepout \"\" (rect F.Cu 2000 12200 8000 12800))\n"
        "    (keepout \"\" (rect B.Cu 2000 12200 8000 12800))\n"
        "    (keepout \"\" (rect F.Cu 2000 7200 8000 7800))\n"
        "    (keepout \"\" (rect B.Cu 2000 7200 8000 7800))\n"
        "    (keepout \"\" (rect F.Cu 2000 7200 2600 12800))\n"
        "    (keepout \"\" (rect B.Cu 2000 7200 2600 12800))\n"
        // West pocket east wall: solid on B.Cu; doorway y=9300..10700 on F.Cu
        "    (keepout \"\" (rect B.Cu 7400 7200 8000 12800))\n"
        "    (keepout \"\" (rect F.Cu 7400 7200 8000 9300))\n"
        "    (keepout \"\" (rect F.Cu 7400 10700 8000 12800))\n"
        // East pocket: top, bottom, east walls on both layers
        "    (keepout \"\" (rect F.Cu 20000 12200 26000 12800))\n"
        "    (keepout \"\" (rect B.Cu 20000 12200 26000 12800))\n"
        "    (keepout \"\" (rect F.Cu 20000 7200 26000 7800))\n"
        "    (keepout \"\" (rect B.Cu 20000 7200 26000 7800))\n"
        "    (keepout \"\" (rect F.Cu 25400 7200 26000 12800))\n"
        "    (keepout \"\" (rect B.Cu 25400 7200 26000 12800))\n"
        // East pocket west wall: solid on F.Cu; doorway y=9300..10700 on B.Cu
        "    (keepout \"\" (rect F.Cu 20000 7200 20600 12800))\n"
        "    (keepout \"\" (rect B.Cu 20000 7200 20600 9300))\n"
        "    (keepout \"\" (rect B.Cu 20000 10700 20600 12800))\n";

    s.comps = {
        {"PgaPin", "U8_20", 5000, 10000},
        {"PgaPin", "U9_L11", 23000, 10000},
        {"PgaPin", "BA1", 10500, 6000},
        {"PgaPin", "BA2", 10500, 14000},
        {"PgaPin", "BB1", 17500, 6000},
        {"PgaPin", "BB2", 17500, 14000},
        {"PgaPin", "BY1", 4000, 2500},
        {"PgaPin", "BY2", 24000, 2500},
    };
    s.nets = {
        {"DONE_SYN", {"U8_20-1", "U9_L11-1"}},
        {"BLK_A", {"BA1-1", "BA2-1"}},
        {"BLK_B", {"BB1-1", "BB2-1"}},
        {"BYSTANDER", {"BY1-1", "BY2-1"}},
    };
    // BLK_A seals the west F.Cu doorway at x=8700 (700 um from wall x=8000: legal, blocks
    // any 400 um track or via). BLK_B seals the east B.Cu doorway at x=19300 (700 um from
    // wall x=20000). BYSTANDER runs cleanly along the south edge outside the region.
    s.wiring =
        "    (wire (path F.Cu 400 10500 6000 8700 6000 8700 14000 10500 14000) (net BLK_A))\n"
        "    (wire (path B.Cu 400 17500 6000 19300 6000 19300 14000 17500 14000) (net BLK_B))\n"
        "    (wire (path F.Cu 400 4000 2500 24000 2500) (net BYSTANDER))\n";
    return s;
}

// -----------------------------------------------------------------------------
// Fixture 2: interf_u /MA10 class (2-layer bus corridor layer-flip).
//
// Rules match interf_u: 400 um track width, 254 um clearance, 158.75 um grid, 2 layers.
// MA10_SYN has F.Cu-only pads inside a horizontal F.Cu corridor (y = 7500..12500, bounded
// full-width on F.Cu, with a via_keepout across the corridor so MA10_SYN must stay on F.Cu
// with 0 vias, matching both reference routers' top-layer 0-via /MA10 paths).
// Two through-hole bus nets, BUS_OE and BUS_MA0, have pads at y = 8800 and y = 11200 inside
// the corridor (800 um pad-to-wall gap < 928 um track+2*clearance, so nothing passes behind
// them) and existing F.Cu wires bridging y = 8800..11200 across the channel.
//   - Moving only BUS_OE or only BUS_MA0 leaves the other sealing F.Cu.
//   - Moving BUS_OE and BUS_MA0 together flips both onto B.Cu (0 vias), opening the 1400 um
//     central lane on F.Cu for MA10_SYN while leaving BYSTANDER untouched on y = 2500.
// -----------------------------------------------------------------------------
BoardSpec interf_u_ma10_spec() {
    BoardSpec s;
    s.w = 28000;
    s.h = 16000;
    s.layers = 2;
    s.width = 400;
    s.clearance = 254;
    s.extra_library =
        "    (image SmdTop (pin SmdTop_1000_um 1 0 0))\n"
        "    (padstack SmdTop_1000_um (shape (circle F.Cu 1000)) (attach off))\n"
        "    (image BusPin (pin BusPin_1000_um 1 0 0))\n"
        "    (padstack BusPin_1000_um"
        " (shape (circle F.Cu 1000)) (shape (circle B.Cu 1000)) (attach off))\n";

    // Full-width F.Cu corridor walls at y = 6900..7500 and y = 12500..13100; B.Cu is open.
    // via_keepout spans the corridor so MA10_SYN cannot bypass on B.Cu, while BusPin THT pads
    // reach B.Cu directly without vias.
    s.extra_structure =
        "    (keepout \"\" (rect F.Cu -10 6900 28010 7500))\n"
        "    (keepout \"\" (rect F.Cu -10 12500 28010 13100))\n"
        "    (via_keepout \"\" (rect F.Cu -10 6900 28010 13100))\n";

    s.comps = {
        {"SmdTop", "U5_23", 4000, 10000},
        {"SmdTop", "U9_C9", 24000, 10000},
        {"BusPin", "OE1", 8500, 8800},
        {"BusPin", "OE2", 13500, 11200},
        {"BusPin", "MA1", 15500, 8800},
        {"BusPin", "MA2", 20500, 11200},
        {"BusPin", "BY1", 4000, 2500},
        {"BusPin", "BY2", 24000, 2500},
    };
    s.nets = {
        {"MA10_SYN", {"U5_23-1", "U9_C9-1"}},
        {"BUS_OE", {"OE1-1", "OE2-1"}},
        {"BUS_MA0", {"MA1-1", "MA2-1"}},
        {"BYSTANDER", {"BY1-1", "BY2-1"}},
    };
    s.wiring =
        "    (wire (path F.Cu 400 8500 8800 11000 8800 11000 11200 13500 11200) (net BUS_OE))\n"
        "    (wire (path F.Cu 400 15500 8800 18000 8800 18000 11200 20500 11200) (net BUS_MA0))\n"
        "    (wire (path F.Cu 400 4000 2500 24000 2500) (net BYSTANDER))\n";
    return s;
}

// -----------------------------------------------------------------------------
// Fixture 3: StickHub +1V8 / +3.3V QFP corner (0.5 mm pitch alternating row + caps).
//
// Rules match StickHub: 150 um track width, 150 um clearance, 71.4286 um grid, 2 layers.
// Matches PLAN.md item 14: "two nets alternating on three pins of a 0.5 mm row, each with
// a capacitor outside":
//   - U1 has three 0.5 mm-pitch SMD pads (300 x 1000 um, 200 um gap < 470 um track+2*clr)
//     at y = 5500: pin 25 (+1V8_SYN), pin 26 (+3V3_SYN), pin 28 (+1V8_SYN).
//   - Outside capacitors sit north of the row: C4 (+1V8_SYN) at (6200, 9400),
//     C5 (+3V3_SYN) at (8500, 6800), C13 (+1V8_SYN) at (10800, 9400).
//   - PWR33 (+3V3_SYN through-hole trunk) sits near the north edge at (8500, 11100), where
//     no track can pass north of it; U1's body blocks the south side.
//   - A via_keepout covers the tight SMD corner except a single-column via island covering
//     C5 (x = 7850..9150, y = 6150..9800).
//   - Blocked baseline: +3V3_SYN runs straight up on F.Cu (U1-26 -> C5-1 -> PWR33-1),
//     cutting off U1-28 and C13-1 from U1-25/C4-1.
//   - Seeded negative control (matching seeded/StickHub.result.json): +1V8_SYN fixed across
//     y = 6275 between U1-26 and C5-1 boxes in +3V3_SYN's U1-26.
//   - Default-stall control (once matching e_tests.json plus3v3): single-order reroute with
//     default stall_iterations stopped at 5/6 before plan item 40. Since item 40 confirms
//     padded-disk rim hits against exact copper, it reaches 6/6 (+3V3_SYN with a via).
//   - Joint positive control (stall_iterations = 0): +3V3_SYN runs U1-26 -> C5-1 -> via ->
//     B.Cu -> PWR33-1, while +1V8_SYN connects U1-25 -> C4-1 -> round outside C5 on F.Cu ->
//     C13-1 -> U1-28.
// -----------------------------------------------------------------------------
BoardSpec stickhub_corner_spec(bool blocked_by_3v3, bool seeded_1v8_blocks_3v3) {
    BoardSpec s;
    s.w = 17000;
    s.h = 12000;
    s.layers = 2;
    s.width = 150;
    s.clearance = 150;
    s.with_via = false;  // use StickHub-scale 450:200 um via below
    s.extra_library =
        "    (image QfpCorner (pin QfpPad 25 -500 0) (pin QfpPad 26 0 0) (pin QfpPad 28 500 0))\n"
        "    (padstack QfpPad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n"
        "    (image CapPad (pin CapSmd 1 0 0))\n"
        "    (padstack CapSmd (shape (rect F.Cu -250 -250 250 250)) (attach off))\n"
        "    (image PwrThru (pin PwrThruPad 1 0 0))\n"
        "    (padstack PwrThruPad (shape (circle F.Cu 1000)) (shape (circle B.Cu 1000)) (attach off))\n"
        "    (padstack \"Via[0-1]_450:200_um\""
        " (shape (circle F.Cu 450)) (shape (circle B.Cu 450)) (attach off))\n";

    s.extra_structure =
        "    (via \"Via[0-1]_450:200_um\")\n"
        // QFP body keepout south of U1's pins (x = 7200..9800, y = 0..4800) on both layers
        "    (keepout \"\" (rect F.Cu 7200 -10 9800 4800))\n"
        "    (keepout \"\" (rect B.Cu 7200 -10 9800 4800))\n"
        // Tight SMD courtyard via_keepout leaving a narrow single-column via island covering C5
        // (x = 7850..9150, y = 6150..9800): lets +3V3_SYN drop an escape via at C5 to B.Cu,
        // blocks vias south of C5 (around U1-26), and is sealed by +3V3_SYN's x = 8500 F.Cu
        // wire in the blocked baseline.
        "    (via_keepout \"\" (rect F.Cu -10 -10 7850 12010))\n"
        "    (via_keepout \"\" (rect F.Cu 9150 -10 17010 12010))\n"
        "    (via_keepout \"\" (rect F.Cu 7850 -10 9150 6150))\n"
        "    (via_keepout \"\" (rect F.Cu 7850 9800 9150 12010))\n";

    s.comps = {
        {"QfpCorner", "U1", 8500, 5500},
        {"CapPad", "C4", 6200, 9400},
        {"CapPad", "C5", 8500, 6800},
        {"CapPad", "C13", 10800, 9400},
        {"PwrThru", "PWR33", 8500, 11100},
        {"CapPad", "BY1", 1800, 2200},
        {"CapPad", "BY2", 5600, 2200},
    };
    s.nets = {
        {"+1V8_SYN", {"U1-25", "C4-1", "C13-1", "U1-28"}},
        {"+3V3_SYN", {"U1-26", "C5-1", "PWR33-1"}},
        {"BYSTANDER", {"BY1-1", "BY2-1"}},
    };

    std::ostringstream w;
    w << "    (wire (path F.Cu 150 1800 2200 5600 2200) (net BYSTANDER))\n";
    if (blocked_by_3v3) {
        w << "    (wire (path F.Cu 150 8500 5500 8500 6800 8500 11100) (net +3V3_SYN))\n";
    }
    if (seeded_1v8_blocks_3v3) {
        // Mirrors seeded/StickHub.result.json: +1V8 fixed across y = 6275 between U1-26 and
        // C5-1 (below the via island), boxing in +3V3_SYN's U1-26.
        w << "    (wire (path F.Cu 150 8000 5500 8000 6275 9000 6275 9000 5500) (net +1V8_SYN))\n"
          << "    (wire (path F.Cu 150 8000 6275 6200 9400) (net +1V8_SYN))\n"
          << "    (wire (path F.Cu 150 9000 6275 10800 9400) (net +1V8_SYN))\n";
    }
    s.wiring = w.str();
    return s;
}

// -----------------------------------------------------------------------------
// Fixture 4: Impossible-region rollback board (1-layer walled planar crossing).
//
// OUTSIDE sits below the south wall and routes cleanly. Inside the 1-layer walled corridor
// (no vias), BLOCKER and BLOCKED cross topologically (K_{2,2}): at most one can fit.
// Any attempt that tries to route BLOCKED by displacing BLOCKER cannot improve total routed
// connections and must roll back byte-identically with OUTSIDE and BLOCKER unchanged.
// -----------------------------------------------------------------------------
BoardSpec rollback_impossible_spec() {
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 1;
    s.with_via = false;
    s.width = 250;
    s.clearance = 200;
    s.extra_structure =
        "    (keepout \"\" (rect F.Cu -10 4200 20010 5000))\n"
        "    (keepout \"\" (rect F.Cu -10 12000 20010 14010))\n";
    s.comps = {
        {"SMD1", "B1", 4000, 6200},
        {"SMD1", "B2", 16000, 10800},
        {"SMD1", "C1", 4000, 10800},
        {"SMD1", "C2", 16000, 6200},
        {"SMD1", "O1", 4000, 2000},
        {"SMD1", "O2", 16000, 2000},
    };
    s.nets = {
        {"BLOCKER", {"B1-1", "B2-1"}},
        {"BLOCKED", {"C1-1", "C2-1"}},
        {"OUTSIDE", {"O1-1", "O2-1"}},
    };
    return s;
}

}  // namespace

// =============================================================================
// 1. Minimal license-safe reproductions: positive and negative controls
// =============================================================================

TEST_CASE("item 14 fixture: interf_u /DONE class requires co-moving both pocket blockers", "[item14][fixture][oracle]") {
    const Board b = read_dsn(make_dsn(interf_u_done_spec()));
    const int done_n = net_idx(b, "DONE_SYN");
    const int blk_a = net_idx(b, "BLK_A");
    const int blk_b = net_idx(b, "BLK_B");
    const int byst = net_idx(b, "BYSTANDER");

    // Baseline: BLK_A, BLK_B and BYSTANDER fixed -> DONE_SYN blocked by both BLK_A and BLK_B.
    RouterOptions base_o = interf_u_opts();
    const RouteResult before = route_board(b, base_o);
    CHECK(check_result_sound(b, base_o, before).empty());
    CHECK(before.connections == 4);
    CHECK(before.connections_routed == 3);
    CHECK_FALSE(before.nets[static_cast<std::size_t>(done_n)].complete());
    CHECK(before.nets[static_cast<std::size_t>(blk_a)].complete());
    CHECK(before.nets[static_cast<std::size_t>(blk_b)].complete());
    CHECK(before.nets[static_cast<std::size_t>(byst)].complete());
    // Fixed existing copper of BLK_A and BLK_B is static in the incremental baseline.
    CHECK(explain_has_kind(before, done_n, "static"));

    // Negative controls: moving only BLK_A or only BLK_B leaves DONE_SYN blocked.
    for (const char* single_blocker : {"BLK_A", "BLK_B"}) {
        RouterOptions neg_o = interf_u_opts();
        neg_o.reroute_nets = {"DONE_SYN", single_blocker};
        const RouteResult partial = route_board(b, neg_o);
        CHECK(check_result_sound(b, neg_o, partial).empty());
        CHECK(partial.connections_routed == 3);
        CHECK_FALSE(partial.nets[static_cast<std::size_t>(done_n)].complete());
        const RegionOracleReport neg_rep =
            evaluate_region_oracle(b, neg_o, before, partial, net_set(b, {"DONE_SYN", single_blocker}), RegionExpectation::AcceptImprovement);
        CHECK_FALSE(neg_rep.ok());
        CHECK(failure_mentions(neg_rep, "strict improvement"));
    }

    // Positive control: bounded regional reroute of {DONE_SYN, BLK_A, BLK_B} completes 4/4
    // cleanly while preserving BYSTANDER's existing copper untouched.
    RouterOptions pos_o = interf_u_opts();
    pos_o.reroute_nets = {"DONE_SYN", "BLK_A", "BLK_B"};
    const RouteResult after = route_board(b, pos_o);
    const RegionOracleReport pos_rep =
        evaluate_region_oracle(b, pos_o, before, after, net_set(b, {"DONE_SYN", "BLK_A", "BLK_B"}), RegionExpectation::AcceptImprovement);
    for (const auto& f : pos_rep.failures) UNSCOPED_INFO(f);
    CHECK(pos_rep.ok());
    CHECK(after.connections_routed == 4);
    CHECK(pos_rep.after_physical_routed == 4);
    CHECK(after.nets[static_cast<std::size_t>(done_n)].vias.size() >= 1);
    CHECK(after.nets[static_cast<std::size_t>(byst)].wires.empty());
    CHECK(after.nets[static_cast<std::size_t>(byst)].connections_existing == 1);
}

TEST_CASE("item 14 fixture: interf_u /MA10 class requires flipping both F.Cu bus blockers to B.Cu", "[item14][fixture][oracle]") {
    const Board b = read_dsn(make_dsn(interf_u_ma10_spec()));
    const int ma10 = net_idx(b, "MA10_SYN");
    const int bus_oe = net_idx(b, "BUS_OE");
    const int bus_ma0 = net_idx(b, "BUS_MA0");
    const int byst = net_idx(b, "BYSTANDER");

    // Baseline: BUS_OE and BUS_MA0 fixed on F.Cu -> MA10_SYN blocked by both.
    RouterOptions base_o = interf_u_opts();
    const RouteResult before = route_board(b, base_o);
    CHECK(check_result_sound(b, base_o, before).empty());
    CHECK(before.connections == 4);
    CHECK(before.connections_routed == 3);
    CHECK_FALSE(before.nets[static_cast<std::size_t>(ma10)].complete());
    CHECK(explain_has_kind(before, ma10, "static"));

    // Negative controls: flipping only BUS_OE or only BUS_MA0 leaves MA10_SYN blocked.
    for (const char* single_blocker : {"BUS_OE", "BUS_MA0"}) {
        RouterOptions neg_o = interf_u_opts();
        neg_o.reroute_nets = {"MA10_SYN", single_blocker};
        const RouteResult partial = route_board(b, neg_o);
        CHECK(check_result_sound(b, neg_o, partial).empty());
        CHECK(partial.connections_routed == 3);
        CHECK_FALSE(partial.nets[static_cast<std::size_t>(ma10)].complete());
        const RegionOracleReport neg_rep =
            evaluate_region_oracle(b, neg_o, before, partial, net_set(b, {"MA10_SYN", single_blocker}), RegionExpectation::AcceptImprovement);
        CHECK_FALSE(neg_rep.ok());
    }

    // Positive control: bounded regional reroute flips both BUS_OE and BUS_MA0 to B.Cu (0 vias),
    // routing MA10_SYN cleanly on F.Cu (0 vias) while leaving BYSTANDER untouched.
    RouterOptions pos_o = interf_u_opts();
    pos_o.reroute_nets = {"MA10_SYN", "BUS_OE", "BUS_MA0"};
    const RouteResult after = route_board(b, pos_o);
    const RegionOracleReport pos_rep =
        evaluate_region_oracle(b, pos_o, before, after, net_set(b, {"MA10_SYN", "BUS_OE", "BUS_MA0"}), RegionExpectation::AcceptImprovement);
    for (const auto& f : pos_rep.failures) UNSCOPED_INFO(f);
    CHECK(pos_rep.ok());
    CHECK(after.connections_routed == 4);
    CHECK(pos_rep.after_physical_routed == 4);
    CHECK(after.nets[static_cast<std::size_t>(ma10)].vias.empty());
    for (const auto& w : after.nets[static_cast<std::size_t>(ma10)].wires) CHECK(w.layer == 0);
    for (int bn : {bus_oe, bus_ma0}) {
        const auto& nr = after.nets[static_cast<std::size_t>(bn)];
        CHECK(nr.complete());
        CHECK(std::any_of(nr.wires.begin(), nr.wires.end(), [](const RoutedWire& w) { return w.layer == 1; }));
    }
    CHECK(after.nets[static_cast<std::size_t>(byst)].wires.empty());
    CHECK(after.nets[static_cast<std::size_t>(byst)].connections_existing == 1);
}

TEST_CASE("item 14 fixture: StickHub +1V8/+3.3V QFP corner reproduces block, seeded failure and joint solution",
          "[item14][fixture][oracle]") {
    // 1. Blocked baseline (+3V3_SYN fixed across F.Cu): +1V8_SYN leaves U1-28/C13-1 cut off,
    //    and --explain-unrouted reports the fixed +3V3_SYN barrier as static.
    const Board blocked_board = read_dsn(make_dsn(stickhub_corner_spec(/*blocked_by_3v3=*/true, /*seeded_1v8_blocks_3v3=*/false)));
    const int p1v8 = net_idx(blocked_board, "+1V8_SYN");
    const int p3v3 = net_idx(blocked_board, "+3V3_SYN");
    const int byst = net_idx(blocked_board, "BYSTANDER");

    RouterOptions base_o = stickhub_opts();
    const RouteResult before = route_board(blocked_board, base_o);
    CHECK(check_result_sound(blocked_board, base_o, before).empty());
    CHECK(before.connections == 6);  // +1V8_SYN: 3, +3V3_SYN: 2, BYSTANDER: 1
    CHECK(before.connections_routed < before.connections);
    CHECK_FALSE(before.nets[static_cast<std::size_t>(p1v8)].complete());
    CHECK(before.nets[static_cast<std::size_t>(p3v3)].complete());
    CHECK(before.nets[static_cast<std::size_t>(byst)].complete());
    CHECK(explain_has_kind(before, p1v8, "static"));

    // 2. Negative control (seeded +1V8 first & fixed, matching seeded/StickHub.result.json):
    //    fixing +1V8_SYN straight across U1-26..C5-1 cuts off +3V3_SYN.
    const Board seeded_board = read_dsn(make_dsn(stickhub_corner_spec(/*blocked_by_3v3=*/false, /*seeded_1v8_blocks_3v3=*/true)));
    const RouteResult seeded = route_board(seeded_board, base_o);
    CHECK(check_result_sound(seeded_board, base_o, seeded).empty());
    CHECK(seeded.nets[static_cast<std::size_t>(net_idx(seeded_board, "+1V8_SYN"))].complete());
    CHECK_FALSE(seeded.nets[static_cast<std::size_t>(net_idx(seeded_board, "+3V3_SYN"))].complete());

    // 3. Default-stall single-order control. Before plan item 40 the default stall_iterations
    //    stopped at 5/6 with +3V3_SYN incomplete (as e_tests.json plus3v3 did). Item 40 confirms
    //    padded-disk rim hits against exact copper; with that check alone reverted the stall
    //    comes back, so it is the cause. The default now finds the via escape: 6/6, smallest
    //    gap 167.4 um against the 150 um rule. Evidence:
    //    bench/sweeps/2026-11-24_item40-check-agreement/merge-main-tests.md
    RouterOptions stall_o = stickhub_opts();
    stall_o.reroute_nets = {"+1V8_SYN", "+3V3_SYN"};
    const RouteResult stalled = route_board(blocked_board, stall_o);
    CHECK(check_result_sound(blocked_board, stall_o, stalled).empty());
    CHECK(stalled.connections_routed == 6);
    CHECK(stalled.nets[static_cast<std::size_t>(p3v3)].complete());

    // 4. Positive control: bounded regional re-negotiation without premature stall completes
    //    6/6 cleanly on the 71.4286 um grid (+3V3_SYN escapes to B.Cu through the via island
    //    at C5 while +1V8_SYN wraps around C5 on F.Cu) with BYSTANDER untouched.
    RouterOptions pos_o = stickhub_opts();
    pos_o.reroute_nets = {"+1V8_SYN", "+3V3_SYN"};
    pos_o.stall_iterations = 0;
    const RouteResult after = route_board(blocked_board, pos_o);
    const RegionOracleReport pos_rep = evaluate_region_oracle(
        blocked_board, pos_o, before, after, net_set(blocked_board, {"+1V8_SYN", "+3V3_SYN"}), RegionExpectation::AcceptImprovement);
    for (const auto& f : pos_rep.failures) UNSCOPED_INFO(f);
    CHECK(pos_rep.ok());
    CHECK(after.connections_routed == 6);
    CHECK(pos_rep.after_physical_routed == 6);
    CHECK(after.nets[static_cast<std::size_t>(p1v8)].complete());
    CHECK(after.nets[static_cast<std::size_t>(p1v8)].vias.empty());
    CHECK(after.nets[static_cast<std::size_t>(p3v3)].complete());
    CHECK(after.nets[static_cast<std::size_t>(p3v3)].vias.size() >= 1);
    CHECK(after.nets[static_cast<std::size_t>(byst)].wires.empty());
    CHECK(after.nets[static_cast<std::size_t>(byst)].connections_existing == 1);
}

TEST_CASE("item 14 fixture: impossible region rolls back byte-identically with unchanged copper", "[item14][fixture][oracle]") {
    const Board b = read_dsn(make_dsn(rollback_impossible_spec()));
    RouterOptions off = interf_u_opts();
    off.grid_um = 100;
    off.max_iterations = 2;
    off.repair_rounds = 0;

    RouterOptions on = off;
    on.repair_rounds = 3;

    const RouteResult before = route_board(b, off);
    const RouteResult after = route_board(b, on);
    CHECK(check_result_sound(b, off, before).empty());
    CHECK(before.connections == 3);
    CHECK(before.connections_routed == 2);  // OUTSIDE + one of {BLOCKER, BLOCKED}
    const int n_blk = net_idx(b, "BLOCKER");
    const int n_blkd = net_idx(b, "BLOCKED");
    const int loser = before.nets[static_cast<std::size_t>(n_blkd)].complete() ? n_blk : n_blkd;
    const int winner = (loser == n_blk) ? n_blkd : n_blk;
    CHECK(explain_has_kind(before, loser, "blocked by other nets"));
    CHECK(explain_names_blocker(before, loser, b.nets[static_cast<std::size_t>(winner)].name));

    // Positive control for RollbackUnchanged: failed repair attempts leave session & copper
    // byte-identical across every net, with self_check clean.
    const RegionOracleReport rb_rep =
        evaluate_region_oracle(b, on, before, after, net_set(b, {"BLOCKER", "BLOCKED"}), RegionExpectation::RollbackUnchanged);
    for (const auto& f : rb_rep.failures) UNSCOPED_INFO(f);
    CHECK(rb_rep.ok());
    CHECK(rb_rep.session_byte_identical);

    // Negative control: swapping which crossing net wins produces 2/3 (no gain) with mutated
    // copper; the oracle must reject it both as an improvement and as a rollback.
    BoardSpec swapped_spec = rollback_impossible_spec();
    std::swap(swapped_spec.nets[0], swapped_spec.nets[1]);
    // Put BLOCKED's winning route onto `b` (same net indices via name lookup).
    const Board b_swap = read_dsn(make_dsn(swapped_spec));
    const RouteResult r_swap = route_board(b_swap, off);
    RouteResult displaced = before;
    for (std::size_t si = 0; si < b_swap.nets.size(); ++si) {
        const int di = net_idx(b, b_swap.nets[si].name);
        displaced.nets[static_cast<std::size_t>(di)] = r_swap.nets[si];
    }
    displaced.connections_routed = r_swap.connections_routed;
    const RegionOracleReport reject_improve =
        evaluate_region_oracle(b, off, before, displaced, net_set(b, {"BLOCKER", "BLOCKED"}), RegionExpectation::AcceptImprovement);
    CHECK_FALSE(reject_improve.ok());
    CHECK(failure_mentions(reject_improve, "strict improvement"));

    const RegionOracleReport reject_rollback =
        evaluate_region_oracle(b, off, before, displaced, net_set(b, {"BLOCKER", "BLOCKED"}), RegionExpectation::RollbackUnchanged);
    CHECK_FALSE(reject_rollback.ok());
    CHECK_FALSE(reject_rollback.unchanged_copper_mutated_nets.empty());
    CHECK_FALSE(reject_rollback.session_byte_identical);
}

// =============================================================================
// 2. Executable oracle negative controls (proving every failure mode is caught)
// =============================================================================

TEST_CASE("item 14 oracle: negative controls detect broken connectivity, clearance, copper drift and bad rollback",
          "[item14][oracle]") {
    const Board b = read_dsn(make_dsn(interf_u_done_spec()));
    const int done_n = net_idx(b, "DONE_SYN");
    const int blk_a = net_idx(b, "BLK_A");
    const int byst = net_idx(b, "BYSTANDER");
    const std::set<int> region = net_set(b, {"DONE_SYN", "BLK_A", "BLK_B"});

    const RouterOptions base_o = interf_u_opts();
    const RouteResult before = route_board(b, base_o);
    RouterOptions pos_o = interf_u_opts();
    pos_o.reroute_nets = {"DONE_SYN", "BLK_A", "BLK_B"};
    const RouteResult good = route_board(b, pos_o);
    REQUIRE(evaluate_region_oracle(b, pos_o, before, good, region, RegionExpectation::AcceptImprovement).ok());

    SECTION("broken connectivity on a complete net (dropped via)") {
        RouteResult broken = good;
        REQUIRE_FALSE(broken.nets[static_cast<std::size_t>(done_n)].vias.empty());
        broken.nets[static_cast<std::size_t>(done_n)].vias.clear();
        const RegionOracleReport rep = evaluate_region_oracle(b, pos_o, before, broken, region, RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep.ok());
        CHECK(std::find(rep.connectivity_mismatch_nets.begin(), rep.connectivity_mismatch_nets.end(), done_n) !=
              rep.connectivity_mismatch_nets.end());
        CHECK(failure_mentions(rep, "copper_connected() is false"));
    }

    SECTION("broken connectivity on a partial multi-pad net (over-reported connections_routed)") {
        const Board sb = read_dsn(make_dsn(stickhub_corner_spec(true, false)));
        const int p1v8 = net_idx(sb, "+1V8_SYN");
        RouterOptions so = stickhub_opts();
        const RouteResult s_before = route_board(sb, so);
        so.reroute_nets = {"+1V8_SYN", "+3V3_SYN"};
        RouteResult s_partial = route_board(sb, so);
        // Strip all routed wires of +1V8_SYN while falsely claiming 2 of 3 connections routed.
        s_partial.nets[static_cast<std::size_t>(p1v8)].wires.clear();
        s_partial.nets[static_cast<std::size_t>(p1v8)].vias.clear();
        s_partial.nets[static_cast<std::size_t>(p1v8)].connections_routed = 2;
        int sum_routed = 0;
        for (const auto& nr : s_partial.nets) sum_routed += nr.connections_routed;
        s_partial.connections_routed = sum_routed;
        CHECK(copper_connections_routed(sb, s_partial, p1v8, true) == 0);
        const RegionOracleReport rep = evaluate_region_oracle(
            sb, so, s_before, s_partial, net_set(sb, {"+1V8_SYN", "+3V3_SYN"}), RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep.ok());
        CHECK(std::find(rep.connectivity_mismatch_nets.begin(), rep.connectivity_mismatch_nets.end(), p1v8) !=
              rep.connectivity_mismatch_nets.end());
        CHECK(failure_mentions(rep, "physical connectivity"));
    }

    SECTION("clearance violation introduced inside the region") {
        RouteResult shorting = good;
        // Inject a foreign segment directly across BYSTANDER's existing wire on F.Cu.
        shorting.nets[static_cast<std::size_t>(blk_a)].wires.push_back({0, 400, {{10000, 2000}, {10000, 3000}}});
        const RegionOracleReport rep = evaluate_region_oracle(b, pos_o, before, shorting, region, RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep.ok());
        CHECK(rep.clearance_violations > 0);
        CHECK(failure_mentions(rep, "clearance violation"));
    }

    SECTION("unchanged copper mutated outside the bounded region") {
        RouteResult drifted = good;
        // Add a stray routed segment on BYSTANDER (outside `region`).
        drifted.nets[static_cast<std::size_t>(byst)].wires.push_back({0, 400, {{4000, 2500}, {5000, 2500}}});
        const RegionOracleReport rep = evaluate_region_oracle(b, pos_o, before, drifted, region, RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep.ok());
        CHECK(std::find(rep.unchanged_copper_mutated_nets.begin(), rep.unchanged_copper_mutated_nets.end(), byst) !=
              rep.unchanged_copper_mutated_nets.end());
        CHECK(failure_mentions(rep, "outside-region copper mutated"));
    }

    SECTION("kept existing wire removed on an outside-region net") {
        RouteResult drifted = good;
        REQUIRE(b.fixed_wires.size() == 3);
        // fixed_wires[2] belongs to BYSTANDER.
        REQUIRE(b.fixed_wires[2].net == byst);
        if (drifted.fixed_wire_removed.size() < b.fixed_wires.size()) drifted.fixed_wire_removed.resize(b.fixed_wires.size(), 0);
        drifted.fixed_wire_removed[2] = 1;
        const RegionOracleReport rep = evaluate_region_oracle(b, pos_o, before, drifted, region, RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep.ok());
        CHECK(std::find(rep.unchanged_copper_mutated_nets.begin(), rep.unchanged_copper_mutated_nets.end(), byst) !=
              rep.unchanged_copper_mutated_nets.end());
    }

    SECTION("incomplete rollback mutates copper inside the region") {
        RouteResult bad_rb = before;
        // Shift a wire inside `region` (BLK_A) while keeping routed counts unchanged.
        REQUIRE(b.fixed_wires[0].net == blk_a);
        bad_rb.nets[static_cast<std::size_t>(blk_a)].wires.push_back({0, 400, {{10500, 6000}, {10500, 6500}}});
        const RegionOracleReport rep = evaluate_region_oracle(b, base_o, before, bad_rb, region, RegionExpectation::RollbackUnchanged);
        CHECK_FALSE(rep.ok());
        CHECK(std::find(rep.unchanged_copper_mutated_nets.begin(), rep.unchanged_copper_mutated_nets.end(), blk_a) !=
              rep.unchanged_copper_mutated_nets.end());
        CHECK_FALSE(rep.session_byte_identical);
        CHECK(failure_mentions(rep, "rollback mutated copper"));
    }

    SECTION("verifier dropped net and self_check failure are rejected") {
        RouteResult dropped = good;
        dropped.nets_dropped_by_verifier = 1;
        const RegionOracleReport rep_drop = evaluate_region_oracle(b, pos_o, before, dropped, region, RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep_drop.ok());
        CHECK(failure_mentions(rep_drop, "verifier dropped"));

        RouteResult bad_sc = good;
        bad_sc.work.self_check.net_boxes = 1;
        const RegionOracleReport rep_sc = evaluate_region_oracle(b, pos_o, before, bad_sc, region, RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep_sc.ok());
        CHECK(rep_sc.self_check_failures == 1);
        CHECK(failure_mentions(rep_sc, "self_check"));

        RouteResult stale_sum = good;
        stale_sum.connections_routed += 1;
        const RegionOracleReport rep_sum =
            evaluate_region_oracle(b, pos_o, before, stale_sum, region, RegionExpectation::AcceptImprovement);
        CHECK_FALSE(rep_sum.ok());
        CHECK(failure_mentions(rep_sum, "aggregate connections_routed"));
    }
}

// =============================================================================
// 3. Cross-thread and self_check determinism across all four fixtures
// =============================================================================

TEST_CASE("item 14 fixtures: deterministic across thread counts and self_check", "[item14][fixture][determinism]") {
    struct Case {
        const char* name;
        BoardSpec spec;
        RouterOptions opt;
    };
    RouterOptions done_o = interf_u_opts();
    done_o.reroute_nets = {"DONE_SYN", "BLK_A", "BLK_B"};
    RouterOptions ma10_o = interf_u_opts();
    ma10_o.reroute_nets = {"MA10_SYN", "BUS_OE", "BUS_MA0"};
    RouterOptions sh_o = stickhub_opts();
    sh_o.reroute_nets = {"+1V8_SYN", "+3V3_SYN"};
    sh_o.stall_iterations = 0;
    RouterOptions rb_o = interf_u_opts();
    rb_o.grid_um = 100;
    rb_o.max_iterations = 2;

    const Case cases[] = {
        {"interf_u_done", interf_u_done_spec(), done_o},
        {"interf_u_ma10", interf_u_ma10_spec(), ma10_o},
        {"stickhub_corner", stickhub_corner_spec(true, false), sh_o},
        {"rollback_impossible", rollback_impossible_spec(), rb_o},
    };

    for (const auto& c : cases) {
        const Board b = read_dsn(make_dsn(c.spec));
        RouterOptions o1 = c.opt;
        o1.threads = 1;
        o1.self_check = true;
        RouterOptions o4 = c.opt;
        o4.threads = 4;
        o4.self_check = false;

        const RouteResult r1 = route_board(b, o1);
        const RouteResult r4 = route_board(b, o4);
        INFO(c.name);
        CHECK(check_result_sound(b, o1, r1).empty());
        CHECK(r1.work.self_check.failures() == 0);
        CHECK(r1.connections_routed == r4.connections_routed);
        CHECK(r1.expansions == r4.expansions);
        CHECK(r1.searches == r4.searches);
        CHECK(session_text(b, r1) == session_text(b, r4));
    }
}

TEST_CASE("item 14 fixture: impossible region stays byte-identical through witnessed-neighbourhood repair across 1t/4t/8t",
          "[item14][fixture][oracle][determinism]") {
    const Board b = read_dsn(make_dsn(rollback_impossible_spec()));
    RouterOptions off = interf_u_opts();
    off.grid_um = 100;
    off.max_iterations = 2;
    off.repair_rounds = 0;
    const RouteResult before = route_board(b, off);
    CHECK(check_result_sound(b, off, before).empty());

    RouterOptions on = off;
    on.repair_rounds = 2;
    on.threads = 1;
    const RouteResult r1 = route_board(b, on);
    const RegionOracleReport rb =
        evaluate_region_oracle(b, on, before, r1, net_set(b, {"BLOCKER", "BLOCKED"}), RegionExpectation::RollbackUnchanged);
    for (const auto& f : rb.failures) UNSCOPED_INFO(f);
    CHECK(rb.ok());
    CHECK(rb.session_byte_identical);

    for (int threads : {4, 8}) {
        RouterOptions ot = on;
        ot.threads = threads;
        ot.self_check = false;
        const RouteResult rt = route_board(b, ot);
        CHECK(rt.connections_routed == r1.connections_routed);
        CHECK(rt.expansions == r1.expansions);
        CHECK(session_text(b, rt) == session_text(b, r1));
    }
}
