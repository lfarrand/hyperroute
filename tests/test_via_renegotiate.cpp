// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 87 (Step C12): soft high-via-cost renegotiation (2.5x / 1.6x),
// mid-negotiation solo-unroutable pruning with rip-up cascade capping, and
// mid-negotiation bad-pass explosion rollback.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

std::string to_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "c12", "c12.dsn");
    return os.str();
}

int total_vias(const RouteResult& r) {
    int v = 0;
    for (const auto& nr : r.nets) v += static_cast<int>(nr.vias.size());
    return v;
}

void check_sound(const Board& b, const RouteResult& r, double edge_clr = 300) {
    RouterOptions v;
    v.edge_clearance_um = edge_clr;
    CHECK(verify_routes(b, r, v).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(r.work.self_check.failures() == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].complete() && r.nets[n].connections > 0)
            CHECK(copper_connected(b, r, static_cast<int>(n)));
}

void check_deterministic(const Board& b, const RouterOptions& base) {
    RouterOptions o1 = base;
    o1.threads = 1;
    o1.self_check = true;
    const RouteResult r1 = route_board(b, o1);
    check_sound(b, r1, base.edge_clearance_um);
    const std::string ses1 = to_ses(b, r1);

    for (int t : {4, 8}) {
        RouterOptions ot = base;
        ot.threads = t;
        ot.self_check = true;
        const RouteResult rt = route_board(b, ot);
        check_sound(b, rt, base.edge_clearance_um);
        CHECK(to_ses(b, rt) == ses1);
        CHECK(rt.expansions == r1.expansions);
        CHECK(rt.connections_routed == r1.connections_routed);
        CHECK(total_vias(rt) == total_vias(r1));
        CHECK(rt.via_reneg_attempts == r1.via_reneg_attempts);
        CHECK(rt.via_reneg_commits == r1.via_reneg_commits);
        CHECK(rt.via_reneg_fallbacks == r1.via_reneg_fallbacks);
        CHECK(rt.via_reneg_vias_removed == r1.via_reneg_vias_removed);
        CHECK(rt.pruned_unroutable_nets == r1.pruned_unroutable_nets);
        CHECK(rt.pass_rollbacks == r1.pass_rollbacks);
    }
}

// Coupled crossing-net via-swap board:
// Ten vertical through-hole nets (V0..V9, HPWL 44 mm) and one shorter horizontal F.Cu SMD net H0
// (HPWL 30 mm, with F.Cu top/bottom bars preventing a detour around the ends of V0..V9).
// In negotiation pass 0 all 11 nets take F.Cu; in pass 1 H0 (shortest HPWL) routes first while
// V0..V9 are stamped on F.Cu (10 crossings with pres+hist > 2*via_cost), so H0 drops 2 vias to
// B.Cu and V0..V9 then stay conflict-free on F.Cu. Single-net cleanup and Item 16 swap (capped
// at <= 3 blockers for a 2-via drop) leave H0 with 2 vias because all ten vertical nets must
// shift together to B.Cu. Soft high-via-cost renegotiation flattens H0 onto F.Cu and shifts
// V0..V9 to B.Cu, removing all vias.
Board coupled_crossing_via_board() {
    BoardSpec s;
    s.w = 40000;
    s.h = 48000;
    s.layers = 2;
    for (int i = 0; i < 10; ++i) {
        const double x = 9000.0 + i * 2400.0;
        const std::string a = "VA" + std::to_string(i);
        const std::string b = "VB" + std::to_string(i);
        s.comps.push_back({"TP1", a, x, 2000.0});
        s.comps.push_back({"TP1", b, x, 46000.0});
        s.nets.push_back({"V" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    s.comps.push_back({"SMD1", "HL", 5000.0, 24000.0});
    s.comps.push_back({"SMD1", "HR", 35000.0, 24000.0});
    s.nets.push_back({"H0", {"HL-1", "HR-1"}});
    // F.Cu bars above/below V0..V9 prevent H0 from looping around the board edges on F.Cu.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 18500 -100  21500 -100  21500  5000 18500  5000))\n"
        "    (keepout \"\" (polygon F.Cu 0 18500 43000 21500 43000 21500 48100 18500 48100))\n";
    return read_dsn(make_dsn(s));
}

// Unavoidable 1-via board: F.Cu SMD pad to B.Cu SMD pad. Neither 2.5x nor 1.6x can cut the via,
// exercising fallback from 2.5x -> 1.6x and exact pre-renegotiation route preservation.
Board unavoidable_via_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.extra_library =
        "    (image SMD1B (pin RectB 1 0 0))\n"
        "    (padstack RectB (shape (rect B.Cu -400 -500 400 500)) (attach off))\n";
    s.comps = {
        {"SMD1", "A1", 4000, 8000},
        {"SMD1B", "A2", 20000, 8000},
        {"SMD1", "B1", 12000, 3000},
        {"SMD1", "B2", 12000, 13000},
    };
    s.nets = {
        {"AVIA", {"A1-1", "A2-1"}},
        {"BFLAT", {"B1-1", "B2-1"}},
    };
    return read_dsn(make_dsn(s));
}

// Impossible-net board with routable crossing neighbors:
// - IMP2: 2-pad net whose second pad sits inside a closed all-layer keepout box (0 reachable conns).
// - IMP3: 3-pad net with 2 routable pads (crossing neighbors) + 1 boxed-in pad (1 reachable conn).
// - 6 crossing routable nets (R0..R5) requiring multiple negotiation passes.
Board impossible_net_board() {
    BoardSpec s;
    s.w = 48000;
    s.h = 34000;
    s.layers = 2;
    // Boxed-in 2-pad net IMP2 (P2 walled off on both F.Cu and B.Cu at bottom-right).
    s.comps.push_back({"SMD1", "U1", 4000, 5000});
    s.comps.push_back({"SMD1", "U2", 42000, 29000});
    s.nets.push_back({"IMP2", {"U1-1", "U2-1"}});

    // Partially routable 3-pad net IMP3: P1-P2 crosses the middle congestion; P3 is walled off.
    s.comps.push_back({"SMD1", "M1", 6000, 14000});
    s.comps.push_back({"SMD1", "M2", 34000, 14000});
    s.comps.push_back({"SMD1", "M3", 42000, 6000});
    s.nets.push_back({"IMP3", {"M1-1", "M2-1", "M3-1"}});

    // Six crossing routable SMD nets in the center requiring negotiation passes.
    for (int i = 0; i < 3; ++i) {
        const double x = 14000.0 + i * 5000.0;
        const std::string a = "RA" + std::to_string(i);
        const std::string b = "RB" + std::to_string(i);
        s.comps.push_back({"SMD1", a, x, 6000.0});
        s.comps.push_back({"SMD1", b, x, 26000.0});
        s.nets.push_back({"RV" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    for (int i = 0; i < 3; ++i) {
        const double y = 10000.0 + i * 6000.0;
        const std::string a = "HA" + std::to_string(i);
        const std::string b = "HB" + std::to_string(i);
        s.comps.push_back({"SMD1", a, 6000.0, y});
        s.comps.push_back({"SMD1", b, 34000.0, y});
        s.nets.push_back({"RH" + std::to_string(i), {a + "-1", b + "-1"}});
    }

    // Closed all-layer keepout cages around U2 (42000, 29000) and M3 (42000, 6000), leaving
    // room for each pad's own legal terminal inside its cage so it fails A* instead of no-terminal.
    auto cage = [](double cx, double cy) {
        const double x0 = cx - 2200, x1 = cx + 2200, y0 = cy - 2200, y1 = cy + 2200;
        const double t = 600;
        std::ostringstream o;
        for (const char* layer : {"F.Cu", "B.Cu"}) {
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1
              << " " << (y0 + t) << " " << x0 << " " << (y0 + t) << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t)
              << " " << x1 << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " "
              << (x0 + t) << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " "
              << x1 << " " << y1 << " " << (x1 - t) << " " << y1 << "))\n";
        }
        return o.str();
    };
    s.extra_structure = cage(42000, 29000) + cage(42000, 6000);
    return read_dsn(make_dsn(s));
}

// Single-slot choke + 10-wire vertical clean bus board (1 layer):
// C0 and C1 both cross horizontally through a 1-track slot at y = 6500 while P0..P9 run cleanly
// as a 10-wire vertical bus right below the slot. Early passes leave only {C0, C1} in conflict
// (best_conflicts == 2); once history builds inside the 1-track slot, C0/C1 dives below the wall
// and cuts horizontally across all ten vertical nets P0..P9, exploding conflicts from 2 to 12
// (> 1.5 * 2 + 4 = 7) and triggering mid-negotiation bad-pass explosion rollback.
Board congested_oscillation_board() {
    BoardSpec s;
    s.w = 36000;
    s.h = 30000;
    s.layers = 1;
    s.comps.push_back({"SMD1", "C0A", 4000, 6500});
    s.comps.push_back({"SMD1", "C0B", 32000, 6500});
    s.nets.push_back({"C0", {"C0A-1", "C0B-1"}});

    s.comps.push_back({"SMD1", "C1A", 4000, 4000});
    s.comps.push_back({"SMD1", "C1B", 32000, 4000});
    s.nets.push_back({"C1", {"C1A-1", "C1B-1"}});

    // 10 parallel clean vertical bus nets below the slot (x = 9000 .. 27000, y = 12000 .. 27000).
    for (int i = 0; i < 10; ++i) {
        const double x = 9000.0 + i * 2000.0;
        const std::string a = "PT" + std::to_string(i);
        const std::string b = "PB" + std::to_string(i);
        s.comps.push_back({"SMD1", a, x, 12000.0});
        s.comps.push_back({"SMD1", b, x, 27000.0});
        s.nets.push_back({"P" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    // Keepout walls at x = 17000..19000 leave ONLY one narrow 1-track slot at y = 6000..7000
    // (1.0 mm: fits one 250 um track with 250 um clearance, cannot fit two) and block the bottom
    // margin below P0..P9, so escaping the slot must cut across all 10 vertical bus tracks P0..P9.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 17000 -100  19000 -100  19000  6000 17000  6000))\n"
        "    (keepout \"\" (polygon F.Cu 0 17000 7000  19000 7000  19000 12000 17000 12000))\n"
        "    (keepout \"\" (polygon F.Cu 0 17000 26500 19000 26500 19000 30100 17000 30100))\n";
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("via renegotiate: coupled crossing-net via swap eliminates vias cleanly and deterministically",
          "[router][via_renegotiate]") {
    const Board b = coupled_crossing_via_board();

    RouterOptions base;
    base.edge_clearance_um = 300;
    base.self_check = true;
    base.threads = 1;
    const RouteResult r_def = route_board(b, base);
    check_sound(b, r_def);
    REQUIRE(r_def.connections_routed == r_def.connections);
    REQUIRE(total_vias(r_def) >= 2);
    CHECK(r_def.via_reneg_attempts == 0);
    CHECK(r_def.via_reneg_commits == 0);
    CHECK(r_def.via_reneg_vias_removed == 0);

    RouterOptions opt = base;
    opt.via_renegotiate = true;
    const RouteResult r_reneg = route_board(b, opt);
    check_sound(b, r_reneg);
    CHECK(r_reneg.connections_routed == r_def.connections_routed);
    CHECK(total_vias(r_reneg) < total_vias(r_def));
    CHECK(r_reneg.via_reneg_attempts >= 1);
    CHECK(r_reneg.via_reneg_commits == 1);
    CHECK(r_reneg.via_reneg_vias_removed == total_vias(r_def) - total_vias(r_reneg));

    // Exact 1t == 4t == 8t determinism in both standard and wide_batch modes.
    check_deterministic(b, opt);
    RouterOptions wb = opt;
    wb.wide_batch = true;
    check_deterministic(b, wb);
}

TEST_CASE("via renegotiate: fallback 2.5x -> 1.6x and exact snapshot rollback preserve baseline when un-improvable",
          "[router][via_renegotiate]") {
    const Board b = unavoidable_via_board();

    RouterOptions base;
    base.edge_clearance_um = 300;
    base.self_check = true;
    base.threads = 1;
    const RouteResult r_def = route_board(b, base);
    check_sound(b, r_def);
    REQUIRE(total_vias(r_def) >= 1);

    RouterOptions opt = base;
    opt.via_renegotiate = true;
    const RouteResult r_reneg = route_board(b, opt);
    check_sound(b, r_reneg);
    CHECK(r_reneg.via_reneg_attempts == 2);
    CHECK(r_reneg.via_reneg_fallbacks == 1);
    CHECK(r_reneg.via_reneg_commits == 0);
    CHECK(r_reneg.via_reneg_vias_removed == 0);
    CHECK(total_vias(r_reneg) == total_vias(r_def));
    CHECK(r_reneg.connections_routed == r_def.connections_routed);
    // When neither 2.5x nor 1.6x strictly improves, the exact pre-renegotiation routes are preserved.
    CHECK(to_ses(b, r_reneg) == to_ses(b, r_def));

    check_deterministic(b, opt);
}

TEST_CASE("prune unroutable: impossible nets are skipped after 2 failures while routable neighbors finish cleanly",
          "[router][prune_unroutable]") {
    const Board b = impossible_net_board();

    RouterOptions base;
    base.edge_clearance_um = 300;
    base.self_check = true;
    base.threads = 1;
    base.reroute_all = true;  // forces repeated passes so impossible nets would otherwise keep re-running
    base.pres_growth = 1.25;
    base.max_iterations = 10;
    const RouteResult r_base = route_board(b, base);
    check_sound(b, r_base);
    CHECK(r_base.pruned_unroutable_nets == 0);

    RouterOptions opt = base;
    opt.prune_unroutable = true;
    const RouteResult r_prune = route_board(b, opt);
    check_sound(b, r_prune);
    CHECK(r_prune.pruned_unroutable_nets >= 2);
    CHECK(r_prune.connections_routed >= r_base.connections_routed);
    CHECK(r_prune.expansions < r_base.expansions);

    // Every routable crossing net must complete cleanly with verified copper connectivity.
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (b.nets[ni].name == "IMP2" || b.nets[ni].name == "IMP3") continue;
        INFO("net " << b.nets[ni].name);
        CHECK(r_prune.nets[ni].complete());
        CHECK(copper_connected(b, r_prune, static_cast<int>(ni)));
    }

    // Also verify default (non-reroute_all) and wide_batch determinism.
    check_deterministic(b, opt);
    RouterOptions normal = opt;
    normal.reroute_all = false;
    check_deterministic(b, normal);
    RouterOptions wb = normal;
    wb.wide_batch = true;
    check_deterministic(b, wb);
}

TEST_CASE("prune unroutable: handles no-terminal pads and 3-pad boxed-in root without false positives",
          "[router][prune_unroutable]") {
    BoardSpec s;
    s.w = 40000;
    s.h = 30000;
    s.layers = 2;
    // Net NOTERM: pad 2 completely covered by a keepout -> 0 legal terminals (< 2 valid pads).
    s.comps.push_back({"SMD1", "NT1", 4000, 4000});
    s.comps.push_back({"SMD1", "NT2", 34000, 4000});
    s.nets.push_back({"NOTERM", {"NT1-1", "NT2-1"}});

    // Net ISO3: 3 pads each in its own isolated keepout cage -> 0 reachable connections among 3 valid pads.
    s.comps.push_back({"SMD1", "I1", 6000, 24000});
    s.comps.push_back({"SMD1", "I2", 16000, 24000});
    s.comps.push_back({"SMD1", "I3", 26000, 24000});
    s.nets.push_back({"ISO3", {"I1-1", "I2-1", "I3-1"}});

    // Net PART3: pad 0 (root) is boxed in, while pads 1 & 2 are free and mutually routable!
    // Must NOT be falsely pruned as 0-reachable.
    s.comps.push_back({"SMD1", "P0", 34000, 24000});
    s.comps.push_back({"SMD1", "P1", 10000, 12000});
    s.comps.push_back({"SMD1", "P2", 26000, 12000});
    s.nets.push_back({"PART3", {"P0-1", "P1-1", "P2-1"}});

    // Two crossing routable nets so negotiation runs >= 2 passes.
    s.comps.push_back({"SMD1", "CA1", 14000, 9000});
    s.comps.push_back({"SMD1", "CA2", 22000, 16000});
    s.nets.push_back({"CA", {"CA1-1", "CA2-1"}});
    s.comps.push_back({"SMD1", "CB1", 14000, 16000});
    s.comps.push_back({"SMD1", "CB2", 22000, 9000});
    s.nets.push_back({"CB", {"CB1-1", "CB2-1"}});

    auto cage = [](double cx, double cy) {
        const double x0 = cx - 2200, x1 = cx + 2200, y0 = cy - 2200, y1 = cy + 2200;
        const double t = 600;
        std::ostringstream o;
        for (const char* layer : {"F.Cu", "B.Cu"}) {
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1
              << " " << (y0 + t) << " " << x0 << " " << (y0 + t) << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t)
              << " " << x1 << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " "
              << (x0 + t) << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " "
              << x1 << " " << y1 << " " << (x1 - t) << " " << y1 << "))\n";
        }
        return o.str();
    };
    // Solid keepout directly over NT2 (no legal terminal) + cages around I1, I2, I3, P0.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 32500 2500 35500 2500 35500 5500 32500 5500))\n"
        "    (keepout \"\" (polygon B.Cu 0 32500 2500 35500 2500 35500 5500 32500 5500))\n" +
        cage(6000, 24000) + cage(16000, 24000) + cage(26000, 24000) + cage(34000, 24000);
    const Board b = read_dsn(make_dsn(s));

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.self_check = true;
    opt.prune_unroutable = true;
    opt.reroute_all = true;
    opt.max_iterations = 6;
    const RouteResult r = route_board(b, opt);
    check_sound(b, r);
    // NOTERM and ISO3 must be pruned; PART3 must NOT be pruned (since P1 and P2 can connect statically).
    CHECK(r.pruned_unroutable_nets == 2);
    check_deterministic(b, opt);

    // Direct Finding 1 & Finding 2 regressions on probe_solo_unroutable():
    // - PART3 with stale unreachable flags [0, 1, 1] (as left by route_net_work from boxed root P0)
    //   must reject pruning AND clear unreachable flags on mutually reachable pads P1 and P2.
    // - CA (statically reachable 2-pad net) with a stale retry-cap flag [0, 1] must reject pruning
    //   AND clear the stale flag.
    int part3_idx = -1, ca_idx = -1;
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        if (b.nets[i].name == "PART3") part3_idx = static_cast<int>(i);
        if (b.nets[i].name == "CA") ca_idx = static_cast<int>(i);
    }
    REQUIRE(part3_idx >= 0);
    REQUIRE(ca_idx >= 0);
    {
        RouterOptions raw = opt;
        grid_router::GridRouter gr(b, detail::with_margin(raw), raw);
        RouteResult pr;
        int reach = -1;
        std::vector<uint8_t> unreach;
        CHECK_FALSE(gr.probe_solo_unroutable_for_test(pr, part3_idx, {0, 1, 1}, reach, unreach));
        REQUIRE(unreach.size() == 3);
        CHECK(unreach[1] == 0);
        CHECK(unreach[2] == 0);
    }
    {
        RouterOptions raw = opt;
        grid_router::GridRouter gr(b, detail::with_margin(raw), raw);
        RouteResult pr;
        int reach = -1;
        std::vector<uint8_t> unreach;
        CHECK_FALSE(gr.probe_solo_unroutable_for_test(pr, ca_idx, {0, 1}, reach, unreach));
        REQUIRE(unreach.size() == 2);
        CHECK(unreach[1] == 0);
    }
}

TEST_CASE("prune unroutable: incremental existing-copper caged root does not falsely prune reachable outside pads",
          "[router][prune_unroutable]") {
    // Finding 3 regression: under incremental routing, st.routed counts existing copper connections.
    // - INC_OPEN: P0 & P1 are joined by existing copper inside a closed cage (st.routed == 1,
    //   st.conns.empty() == true), while P2 & P3 sit outside and are mutually reachable -> MUST NOT prune.
    // - INC_ISO: Q0 & Q1 joined by existing copper inside cage A, Q2 & Q3 joined inside cage B
    //   (p.existing == 2, 0 cross-group paths possible) -> MUST prune.
    BoardSpec s;
    s.w = 46000;
    s.h = 34000;
    s.layers = 2;
    s.comps = {
        {"SMD1", "P0", 5000, 6000},  {"SMD1", "P1", 7000, 6000},
        {"SMD1", "P2", 18000, 6000}, {"SMD1", "P3", 28000, 6000},
        {"SMD1", "Q0", 5000, 26000}, {"SMD1", "Q1", 7000, 26000},
        {"SMD1", "Q2", 37000, 26000}, {"SMD1", "Q3", 39000, 26000},
        {"SMD1", "CA1", 16000, 14000}, {"SMD1", "CA2", 26000, 20000},
        {"SMD1", "CB1", 16000, 20000}, {"SMD1", "CB2", 26000, 14000},
    };
    s.nets = {
        {"INC_OPEN", {"P0-1", "P1-1", "P2-1", "P3-1"}},
        {"INC_ISO", {"Q0-1", "Q1-1", "Q2-1", "Q3-1"}},
        {"CA", {"CA1-1", "CA2-1"}},
        {"CB", {"CB1-1", "CB2-1"}},
    };
    auto rect_cage = [](double x0, double y0, double x1, double y1) {
        const double t = 600;
        std::ostringstream o;
        for (const char* layer : {"F.Cu", "B.Cu"}) {
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1
              << " " << (y0 + t) << " " << x0 << " " << (y0 + t) << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t)
              << " " << x1 << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " "
              << (x0 + t) << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " "
              << x1 << " " << y1 << " " << (x1 - t) << " " << y1 << "))\n";
        }
        return o.str();
    };
    s.extra_structure = rect_cage(2500, 3500, 9500, 8500) + rect_cage(2500, 23500, 9500, 28500) +
                        rect_cage(34500, 23500, 41500, 28500);
    s.wiring =
        "    (wire (path F.Cu 250 5000 6000 7000 6000) (net INC_OPEN))\n"
        "    (wire (path F.Cu 250 5000 26000 7000 26000) (net INC_ISO))\n"
        "    (wire (path F.Cu 250 37000 26000 39000 26000) (net INC_ISO))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.incremental = 1;
    opt.self_check = true;
    opt.prune_unroutable = true;
    opt.reroute_all = true;
    opt.max_iterations = 6;
    opt.threads = 1;
    const RouteResult r = route_board(b, opt);
    check_sound(b, r);
    // Only INC_ISO is pruned (1 net); INC_OPEN must NOT be pruned because P2 & P3 are mutually reachable.
    CHECK(r.pruned_unroutable_nets == 1);
    check_deterministic(b, opt);

    // Direct Finding 3 regression on probe_solo_unroutable():
    // INC_OPEN has st.routed == 1 (from caged existing copper P0-P1) and st.conns.empty(), so the
    // boxed-root guard must still run, reject pruning, and clear unreachable flags on P2 and P3.
    // INC_ISO has two caged existing-copper groups (p.existing == 2) with 0 cross-group paths -> pruned.
    int open_idx = -1, iso_idx = -1;
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        if (b.nets[i].name == "INC_OPEN") open_idx = static_cast<int>(i);
        if (b.nets[i].name == "INC_ISO") iso_idx = static_cast<int>(i);
    }
    REQUIRE(open_idx >= 0);
    REQUIRE(iso_idx >= 0);
    {
        RouterOptions raw = opt;
        grid_router::GridRouter gr(b, detail::with_margin(raw), raw);
        RouteResult pr;
        int reach = -1;
        std::vector<uint8_t> unreach;
        CHECK_FALSE(gr.probe_solo_unroutable_for_test(pr, open_idx, {0, 0, 1, 1}, reach, unreach));
        REQUIRE(unreach.size() == 4);
        CHECK(unreach[2] == 0);
        CHECK(unreach[3] == 0);
    }
    {
        RouterOptions raw = opt;
        grid_router::GridRouter gr(b, detail::with_margin(raw), raw);
        RouteResult pr;
        int reach = -1;
        std::vector<uint8_t> unreach;
        CHECK(gr.probe_solo_unroutable_for_test(pr, iso_idx, {0, 0, 0, 0}, reach, unreach));
        CHECK(reach == 2);
    }
}

TEST_CASE("prune unroutable: pruned net with still-conflicting reachable leg still reaches rip-up cap",
          "[router][prune_unroutable]") {
    // Finding 6 regression: PRUNED_CONF has 2 clean pads (A-B), 1 pad (C) crossing the 1-track
    // choke slot so it keeps conflicting after being pruned on pass 2, and 1 boxed-in pad (D).
    // Even after pruning, its whole-net rip-up counter must continue advancing so it hits the
    // rip-up cap without waiting for the 4-pass conflict guard.
    BoardSpec s;
    s.w = 38000;
    s.h = 30000;
    s.layers = 1;
    s.comps = {
        {"SMD1", "PA", 4000, 14000}, {"SMD1", "PB", 12000, 14000},
        {"SMD1", "PC", 32000, 6500}, {"SMD1", "PD", 33000, 24000},
        {"SMD1", "C0A", 4000, 6500}, {"SMD1", "C0B", 32000, 9000},
        {"SMD1", "C1A", 4000, 4000}, {"SMD1", "C1B", 32000, 4000},
    };
    s.nets = {
        {"PRUNED_CONF", {"PA-1", "PB-1", "PC-1", "PD-1"}},
        {"C0", {"C0A-1", "C0B-1"}},
        {"C1", {"C1A-1", "C1B-1"}},
    };
    // 1-track slot at y = 6000..7000 + closed cage around PD (33000, 24000).
    const double cx = 33000, cy = 24000, x0 = cx - 2200, x1 = cx + 2200, y0 = cy - 2200, y1 = cy + 2200, t = 600;
    std::ostringstream o;
    o << "    (keepout \"\" (polygon F.Cu 0 17000 -100  19000 -100  19000  6000 17000  6000))\n"
      << "    (keepout \"\" (polygon F.Cu 0 17000 7000  19000 7000  19000 30100 17000 30100))\n"
      << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " " << (y0 + t)
      << " " << x0 << " " << (y0 + t) << "))\n"
      << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t) << " " << x1 << " "
      << y1 << " " << x0 << " " << y1 << "))\n"
      << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " " << (x0 + t) << " "
      << y1 << " " << x0 << " " << y1 << "))\n"
      << "    (keepout \"\" (polygon F.Cu 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " " << y1
      << " " << (x1 - t) << " " << y1 << "))\n";
    s.extra_structure = o.str();
    const Board b = read_dsn(make_dsn(s));

    int pruned_conf_idx = -1;
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (b.nets[i].name == "PRUNED_CONF") pruned_conf_idx = static_cast<int>(i);
    REQUIRE(pruned_conf_idx >= 0);

    // Run exactly 3 negotiation passes (< 4, so the separate 4-conflict-pass guard cannot fire).
    // PRUNED_CONF is pruned after pass 2 (fail_whole_ripups = 1) and MUST hit cap_whole_ripup_
    // on pass 3 (fail_whole_ripups = 2) because its reachable leg still conflicts.
    {
        RouterOptions opt3;
        opt3.edge_clearance_um = 300;
        opt3.self_check = true;
        opt3.prune_unroutable = true;
        opt3.max_iterations = 3;
        opt3.threads = 1;
        kr::grid_router::GridRouter router(b, opt3, opt3);
        RouteResult r3;
        std::vector<int> cap_pass;
        REQUIRE(router.probe_prune_ripup_cap_for_test(r3, cap_pass));
        CHECK(r3.pruned_unroutable_nets == 1);
        REQUIRE(static_cast<std::size_t>(pruned_conf_idx) < cap_pass.size());
        CHECK(cap_pass[static_cast<std::size_t>(pruned_conf_idx)] == 3);
    }

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.self_check = true;
    opt.prune_unroutable = true;
    opt.max_iterations = 8;
    opt.threads = 1;
    const RouteResult r = route_board(b, opt);
    check_sound(b, r);
    CHECK(r.pruned_unroutable_nets == 1);
    check_deterministic(b, opt);
}

TEST_CASE("pass rollback: restores clean occupancy maps and maintains 1t == 4t == 8t determinism",
          "[router][pass_rollback]") {
    const Board b = congested_oscillation_board();

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.self_check = true;
    opt.pass_rollback = true;
    opt.hist_increment = 8.0;
    opt.pres_growth = 1.05;
    opt.max_iterations = 12;
    opt.stall_iterations = 8;

    const RouteResult r1 = route_board(b, opt);
    check_sound(b, r1);
    CHECK(r1.connections_routed > 0);
    INFO("pass_rollbacks=" << r1.pass_rollbacks << " iterations=" << r1.iterations);
    CHECK(r1.pass_rollbacks >= 1);
    // Verify 1t == 4t == 8t determinism and clean occupancy maps under self_check.
    check_deterministic(b, opt);

    // Also check combined flags (via_renegotiate + prune_unroutable + pass_rollback) in standard & wide_batch modes.
    RouterOptions all_on;
    all_on.edge_clearance_um = 300;
    all_on.self_check = true;
    all_on.via_renegotiate = true;
    all_on.prune_unroutable = true;
    all_on.pass_rollback = true;
    check_deterministic(b, all_on);

    RouterOptions all_wb = all_on;
    all_wb.wide_batch = true;
    check_deterministic(b, all_wb);
}

TEST_CASE("prune unroutable: reroute_all skips pruned conflict-free partial nets and caps rip-up in standard and wide_batch",
          "[router][prune_unroutable]") {
    // 18-net board (so wide_batch enters its >= 16 net multi-wave path):
    // - PART_CLEAN: 3-pad net with 2 clean routable pads at bottom-left + 1 boxed-in pad at bottom-right.
    // - PART_CAP: 4-pad net with 2 clean pads + 1 pad conflicting in the center + 1 boxed-in pad.
    // - 16 crossing/choked nets in the upper-middle band so negotiation runs >= 5 passes.
    BoardSpec s;
    s.w = 48000;
    s.h = 36000;
    s.layers = 2;

    s.comps.push_back({"SMD1", "PC1", 3000, 32000});
    s.comps.push_back({"SMD1", "PC2", 16000, 32000});
    s.comps.push_back({"SMD1", "PC3", 43000, 31000});
    s.nets.push_back({"PART_CLEAN", {"PC1-1", "PC2-1", "PC3-1"}});

    s.comps.push_back({"SMD1", "PK1", 3000, 27000});
    s.comps.push_back({"SMD1", "PK2", 14000, 27000});
    s.comps.push_back({"SMD1", "PK3", 24000, 12000});
    s.comps.push_back({"SMD1", "PK4", 43000, 5000});
    s.nets.push_back({"PART_CAP", {"PK1-1", "PK2-1", "PK3-1", "PK4-1"}});

    for (int i = 0; i < 8; ++i) {
        const double x = 10000.0 + i * 3200.0;
        const std::string a = "WV_A" + std::to_string(i);
        const std::string b = "WV_B" + std::to_string(i);
        s.comps.push_back({"SMD1", a, x, 3000.0});
        s.comps.push_back({"SMD1", b, x, 22000.0});
        s.nets.push_back({"WV" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    for (int i = 0; i < 8; ++i) {
        const double y = 5000.0 + i * 2200.0;
        const std::string a = "WH_A" + std::to_string(i);
        const std::string b = "WH_B" + std::to_string(i);
        s.comps.push_back({"SMD1", a, 6000.0, y});
        s.comps.push_back({"SMD1", b, 36000.0, y});
        s.nets.push_back({"WH" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    auto cage = [](double cx, double cy) {
        const double x0 = cx - 2200, x1 = cx + 2200, y0 = cy - 2200, y1 = cy + 2200;
        const double t = 600;
        std::ostringstream o;
        for (const char* layer : {"F.Cu", "B.Cu"}) {
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1
              << " " << (y0 + t) << " " << x0 << " " << (y0 + t) << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t)
              << " " << x1 << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " "
              << (x0 + t) << " " << y1 << " " << x0 << " " << y1 << "))\n";
            o << "    (keepout \"\" (polygon " << layer << " 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " "
              << x1 << " " << y1 << " " << (x1 - t) << " " << y1 << "))\n";
        }
        return o.str();
    };
    s.extra_structure = cage(43000, 31000) + cage(43000, 5000);
    const Board b = read_dsn(make_dsn(s));

    int part_clean_idx = -1;
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (b.nets[i].name == "PART_CLEAN") part_clean_idx = static_cast<int>(i);
    REQUIRE(part_clean_idx >= 0);

    // Standard mode with reroute_all + profile_nets: PART_CLEAN is pruned after pass 2 and must
    // NOT be re-queued in pass 3+ once its reachable leg is routed and conflict-free.
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.wide_batch = false;
    opt.self_check = true;
    opt.prune_unroutable = true;
    opt.reroute_all = true;
    opt.profile_nets = true;
    opt.max_iterations = 6;
    opt.threads = 1;
    const RouteResult r = route_board(b, opt);
    check_sound(b, r);
    CHECK(r.pruned_unroutable_nets >= 2);
    CHECK(r.nets[static_cast<std::size_t>(part_clean_idx)].connections_routed == 1);
    int seen_pass12 = 0, seen_pass3plus = 0;
    for (const auto& ph : r.phases) {
        if (ph.name.rfind("negotiate ", 0) != 0) continue;
        const int pnum = std::stoi(ph.name.substr(10));
        const bool in_pass = std::any_of(ph.nets.begin(), ph.nets.end(),
                                         [&](const NetTask& nt) { return nt.net == part_clean_idx; });
        if (pnum <= 2 && in_pass) ++seen_pass12;
        if (pnum >= 3 && in_pass) ++seen_pass3plus;
    }
    CHECK(seen_pass12 == 2);
    CHECK(seen_pass3plus == 0);
    check_deterministic(b, opt);

    // Wide-batch mode (>= 16 nets) with prune_unroutable + reroute_all exercises wide_batch's
    // clean_seed(..., need_conflict=false) rip-up cap cleanly and deterministically.
    RouterOptions wb = opt;
    wb.wide_batch = true;
    wb.profile_nets = false;
    check_deterministic(b, wb);
}

TEST_CASE("pass rollback: wide_batch + pass_rollback keeps rollback snapshot ownership cleanly",
          "[router][pass_rollback]") {
    const Board b = congested_oscillation_board();

    RouterOptions wb_rb;
    wb_rb.edge_clearance_um = 300;
    wb_rb.self_check = true;
    wb_rb.wide_batch = true;
    wb_rb.pass_rollback = true;
    wb_rb.hist_increment = 8.0;
    wb_rb.pres_growth = 1.05;
    wb_rb.max_iterations = 12;
    wb_rb.stall_iterations = 8;
    wb_rb.threads = 1;

    const RouteResult r_wb_rb = route_board(b, wb_rb);
    check_sound(b, r_wb_rb);
    CHECK(r_wb_rb.pass_rollbacks >= 1);
    CHECK(r_wb_rb.connections_routed > 0);
    check_deterministic(b, wb_rb);

    // Compare against wide_batch without pass_rollback: rollback ownership must never lose connections.
    RouterOptions wb_only = wb_rb;
    wb_only.pass_rollback = false;
    const RouteResult r_wb_only = route_board(b, wb_only);
    check_sound(b, r_wb_only);
    CHECK(r_wb_rb.connections_routed >= r_wb_only.connections_routed);
}

TEST_CASE("pass rollback: conflict-free final pass is preserved over conflicted rollback snapshot",
          "[router][pass_rollback]") {
    // Finding 4 / Round-3 Finding 9 regression: directly exercise settle_with_rollback_fallback()
    // where the clean final pass routes 2 connections cleanly (last_conflicts == 0) while rb_states
    // had 3 raw routed connections overlapping inside a 1-track slot (rb_conflicts == 3).
    // Settling rb_states drops to 1 connection, so the clean_fallback_states branch MUST restore
    // the 2-connection conflict-free candidate cleanly!
    BoardSpec s;
    s.w = 36000;
    s.h = 30000;
    s.layers = 1;
    s.comps = {
        // Two clean nets on open top lanes.
        {"SMD1", "D0A", 4000, 25000}, {"SMD1", "D0B", 32000, 25000},
        {"SMD1", "D1A", 4000, 21000}, {"SMD1", "D1B", 32000, 21000},
        // Three nets forced through a single 1-track slot at y = 7000..8000 (at most 1 fits cleanly).
        {"SMD1", "X0A", 4000, 10000}, {"SMD1", "X0B", 32000, 10000},
        {"SMD1", "X1A", 4000,  7500}, {"SMD1", "X1B", 32000,  7500},
        {"SMD1", "X2A", 4000,  5000}, {"SMD1", "X2B", 32000,  5000},
    };
    s.nets = {
        {"D0", {"D0A-1", "D0B-1"}},
        {"D1", {"D1A-1", "D1B-1"}},
        {"X0", {"X0A-1", "X0B-1"}},
        {"X1", {"X1A-1", "X1B-1"}},
        {"X2", {"X2A-1", "X2B-1"}},
    };
    // Full-width horizontal divider at y = 15000..17000 separates top lanes from bottom region;
    // vertical choke walls at x = 17000..19000 leave only a 1-track slot y = 7000..8000 in bottom.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -100 15000 36100 15000 36100 17000  -100 17000))\n"
        "    (keepout \"\" (polygon F.Cu 0 17000  -100 19000  -100 19000  7000 17000  7000))\n"
        "    (keepout \"\" (polygon F.Cu 0 17000  8000 19000  8000 19000 15100 17000 15100))\n";
    const Board b = read_dsn(make_dsn(s));

    auto net_idx = [&](const char* name) {
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            if (b.nets[i].name == name) return static_cast<int>(i);
        return -1;
    };
    const int d0 = net_idx("D0"), d1 = net_idx("D1");
    const int x0 = net_idx("X0"), x1 = net_idx("X1"), x2 = net_idx("X2");
    REQUIRE(d0 >= 0);
    REQUIRE(d1 >= 0);
    REQUIRE(x0 >= 0);
    REQUIRE(x1 >= 0);
    REQUIRE(x2 >= 0);

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.self_check = true;
    opt.pass_rollback = true;
    opt.threads = 1;
    kr::grid_router::GridRouter router(b, opt, opt);
    RouteResult r_fb;
    long long settled_routed = -1;
    bool fallback_restored = false;
    REQUIRE(router.probe_clean_fallback_for_test(r_fb, {d0, d1}, {x0, x1, x2}, settled_routed, fallback_restored));
    CHECK(fallback_restored);
    CHECK(settled_routed == 2);
    check_sound(b, r_fb);
    CHECK(r_fb.connections_routed == 2);

    // Round-5 Finding 2 regression: a still-conflicted final pass (last_conflicts > 0) MUST NOT be
    // blindly replaced by a much more conflicted snapshot solely for a higher raw routed count.
    // Final pass routes {D0, D1, M0, M1} (4 raw, 2 conflicting -> settles to 3 legal connections);
    // snapshot routes {X0..X4} (5 raw, 5 conflicting -> settles to 1 legal connection).
    // Both candidates are settled and the better 3-connection legal result is retained!
    {
        BoardSpec s2;
        s2.w = 36000;
        s2.h = 44000;
        s2.layers = 1;
        s2.comps = {
            {"SMD1", "D0A", 4000, 39000}, {"SMD1", "D0B", 32000, 39000},
            {"SMD1", "D1A", 4000, 35000}, {"SMD1", "D1B", 32000, 35000},
            {"SMD1", "M0A", 4000, 26000}, {"SMD1", "M0B", 32000, 26000},
            {"SMD1", "M1A", 4000, 23000}, {"SMD1", "M1B", 32000, 23000},
            {"SMD1", "X0A", 4000, 12000}, {"SMD1", "X0B", 32000, 12000},
            {"SMD1", "X1A", 4000, 10000}, {"SMD1", "X1B", 32000, 10000},
            {"SMD1", "X2A", 4000,  8000}, {"SMD1", "X2B", 32000,  8000},
            {"SMD1", "X3A", 4000,  6000}, {"SMD1", "X3B", 32000,  6000},
            {"SMD1", "X4A", 4000,  4000}, {"SMD1", "X4B", 32000,  4000},
        };
        s2.nets = {
            {"D0", {"D0A-1", "D0B-1"}}, {"D1", {"D1A-1", "D1B-1"}},
            {"M0", {"M0A-1", "M0B-1"}}, {"M1", {"M1A-1", "M1B-1"}},
            {"X0", {"X0A-1", "X0B-1"}}, {"X1", {"X1A-1", "X1B-1"}},
            {"X2", {"X2A-1", "X2B-1"}}, {"X3", {"X3A-1", "X3B-1"}},
            {"X4", {"X4A-1", "X4B-1"}},
        };
        // Three horizontal bands separated by full-width walls at y=31000..32500 and y=16000..17500;
        // middle band has a 1-track slot y=24000..25000, bottom band has a 1-track slot y=7500..8500.
        s2.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  -100 31000 36100 31000 36100 32500  -100 32500))\n"
            "    (keepout \"\" (polygon F.Cu 0  -100 16000 36100 16000 36100 17500  -100 17500))\n"
            "    (keepout \"\" (polygon F.Cu 0 17000 17500 19000 17500 19000 24000 17000 24000))\n"
            "    (keepout \"\" (polygon F.Cu 0 17000 25000 19000 25000 19000 31100 17000 31100))\n"
            "    (keepout \"\" (polygon F.Cu 0 17000  -100 19000  -100 19000  7500 17000  7500))\n"
            "    (keepout \"\" (polygon F.Cu 0 17000  8500 19000  8500 19000 16100 17000 16100))\n";
        const Board b_conf = read_dsn(make_dsn(s2));
        auto idx2 = [&](const char* name) {
            for (std::size_t i = 0; i < b_conf.nets.size(); ++i)
                if (b_conf.nets[i].name == name) return static_cast<int>(i);
            return -1;
        };
        const int cd0 = idx2("D0"), cd1 = idx2("D1"), cm0 = idx2("M0"), cm1 = idx2("M1");
        const int cx0 = idx2("X0"), cx1 = idx2("X1"), cx2 = idx2("X2"), cx3 = idx2("X3"), cx4 = idx2("X4");
        // Case A: conflicted final pass {D0, D1, M0, M1} (settles to 3) beats conflicted snapshot
        // {X0..X4} (5 raw, settles to 1).
        {
            kr::grid_router::GridRouter r2(b_conf, opt, opt);
            RouteResult res2;
            long long settled2 = -1;
            bool restored2 = false;
            std::size_t last_c = 0;
            REQUIRE(r2.probe_clean_fallback_for_test(res2, {cd0, cd1, cm0, cm1}, {cx0, cx1, cx2, cx3, cx4}, settled2,
                                                     restored2, /*allow_conflicted_final=*/true, &last_c));
            CHECK(last_c == 2);
            CHECK(restored2);
            CHECK(settled2 == 3);
            check_sound(b_conf, res2);
            CHECK(res2.connections_routed == 3);
        }
        // Case B: when the higher-conflict snapshot genuinely settles to MORE legal connections
        // ({D0, D1, X0, X1, X2} -> settles to 3) than the final pass ({M0, M1} -> settles to 1),
        // the settled snapshot is retained cleanly!
        {
            kr::grid_router::GridRouter r3(b_conf, opt, opt);
            RouteResult res3;
            long long settled3 = -1;
            bool restored3 = false;
            std::size_t last_c = 0;
            REQUIRE(r3.probe_clean_fallback_for_test(res3, {cm0, cm1}, {cd0, cd1, cx0, cx1, cx2}, settled3, restored3,
                                                     /*allow_conflicted_final=*/true, &last_c));
            CHECK(last_c == 2);
            CHECK_FALSE(restored3);
            CHECK(settled3 == 3);
            check_sound(b_conf, res3);
            CHECK(res3.connections_routed == 3);
        }
    }

    // End-to-end check on coupled_crossing_via_board as well.
    const Board b2 = coupled_crossing_via_board();
    RouterOptions def;
    def.edge_clearance_um = 300;
    def.self_check = true;
    def.threads = 1;
    const RouteResult r_def = route_board(b2, def);
    check_sound(b2, r_def);
    RouterOptions rb = def;
    rb.pass_rollback = true;
    const RouteResult r_rb = route_board(b2, rb);
    check_sound(b2, r_rb);
    CHECK(r_rb.connections_routed == r_def.connections_routed);
    check_deterministic(b2, rb);
}

TEST_CASE("via renegotiate: per-net routed and joined-pad gate rejects pad swaps and cross-net trades",
          "[router][via_renegotiate]") {
    // Round-3 Finding 1 regression: soft_via_renegotiate() must preserve every net's routed count
    // and previously joined pads via keeps_joined_pads(), rejecting both within-net pad swaps and
    // cross-net losses that keep board-wide total routed count unchanged.
    BoardSpec s;
    s.w = 32000;
    s.h = 22000;
    s.layers = 2;
    s.comps = {
        {"SMD1", "A0", 4000, 16000}, {"SMD1", "A1", 16000, 20000}, {"SMD1", "A2", 28000, 12000},
        {"SMD1", "B0", 4000,  5000}, {"SMD1", "B1", 28000,  5000},
    };
    s.nets = {
        {"NA", {"A0-1", "A1-1", "A2-1"}},
        {"NB", {"B0-1", "B1-1"}},
    };
    const Board b = read_dsn(make_dsn(s));
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.self_check = true;
    opt.via_renegotiate = true;
    opt.threads = 1;

    // 1. Within-net pad swap ({A0, A1} -> {A0, A2}, total routed stays 1): MUST reject!
    {
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        CHECK_FALSE(router.probe_soft_via_reneg_gate_for_test(res, /*swap_pad_within_net=*/true,
                                                              /*trade_across_nets=*/false));
    }
    // 2. Cross-net trade (NA drops 1 -> 0 while NB gains 0 -> 1, total routed stays 1): MUST reject!
    {
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        CHECK_FALSE(router.probe_soft_via_reneg_gate_for_test(res, /*swap_pad_within_net=*/false,
                                                              /*trade_across_nets=*/true));
    }
    // 3. Preserving NA's {A0, A1} while also routing NB: MUST accept!
    {
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        CHECK(router.probe_soft_via_reneg_gate_for_test(res, /*swap_pad_within_net=*/false,
                                                        /*trade_across_nets=*/false));
    }
}

TEST_CASE("prune unroutable: static BFS ignores competing via arrivals, clears all stale flags, checks non-empty caged trees, and honors budget",
          "[router][prune_unroutable]") {
    // Round-3 Finding 2 regression: competing via arrivals where a shorter path uses a via close to
    // a chokepoint (which path-dependent recent_via_near() would block from taking the next via)
    // while a longer F.Cu detour reaches the chokepoint without a recent via. Static BFS ignores
    // path-dependent recent_via_near() and proves static reachability.
    {
        BoardSpec s;
        s.w = 34000;
        s.h = 26000;
        s.layers = 2;
        s.clearance = 800;
        s.comps = {
            {"SMD1", "S0", 3500, 13000},
            {"SMD1", "D0", 30500, 13000},
        };
        s.nets = {{"VIA_COMP", {"S0-1", "D0-1"}}};
        // Wall 1 on F.Cu has a long detour around top (y > 21500), while B.Cu is open across Wall 1
        // so a short B.Cu shortcut jumps Wall 1 and returns to F.Cu in the narrow pocket x=14500..18500
        // right before Wall 2 (F.Cu full-height wall at x=19500..21500) + B.Cu blocker at x=15000..18000.
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  9000  -100 11000  -100 11000 21500  9000 21500))\n"
            "    (keepout \"\" (polygon B.Cu 0 15500  -100 17500  -100 17500 26100 15500 26100))\n"
            "    (keepout \"\" (polygon F.Cu 0 20500  -100 22500  -100 22500 26100 20500 26100))\n";
        const Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.prune_unroutable = true;
        opt.threads = 1;
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        std::vector<uint8_t> unreach;
        const bool pruned = router.probe_solo_unroutable_for_test(res, 0, {0, 1}, reach, unreach);
        CHECK_FALSE(pruned);
        REQUIRE(unreach.size() == 2);
        CHECK(unreach[1] == 0);
    }

    // Round-3 Finding 3 regression: 3-pad routable net with stale flags [0, 1, 1] where P1 is close
    // and P2 is farther — probe MUST check all unjoined pads and clear BOTH unreach[1] and unreach[2].
    {
        BoardSpec s;
        s.w = 34000;
        s.h = 18000;
        s.layers = 1;
        s.comps = {
            {"SMD1", "P0", 4000, 9000},
            {"SMD1", "P1", 10000, 9000},
            {"SMD1", "P2", 30000, 9000},
        };
        s.nets = {{"STALE3", {"P0-1", "P1-1", "P2-1"}}};
        const Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.prune_unroutable = true;
        opt.threads = 1;
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        std::vector<uint8_t> unreach;
        const bool pruned = router.probe_solo_unroutable_for_test(res, 0, {0, 1, 1}, reach, unreach);
        CHECK_FALSE(pruned);
        REQUIRE(unreach.size() == 3);
        CHECK(unreach[0] == 0);
        CHECK(unreach[1] == 0);
        CHECK(unreach[2] == 0);
    }

    // Round-3 Finding 4 regression: 4-pad net where A-B are already routed inside a closed cage
    // (st.conns is NON-empty!) while C and D are outside and mutually reachable. Probe MUST check
    // unjoined components even when st.conns is non-empty and clear unreach[2] and unreach[3].
    {
        BoardSpec s;
        s.w = 40000;
        s.h = 26000;
        s.layers = 1;
        s.comps = {
            {"SMD1", "CA", 6000, 13000},
            {"SMD1", "CB", 12000, 13000},
            {"SMD1", "OC", 24000, 13000},
            {"SMD1", "OD", 34000, 13000},
        };
        s.nets = {{"CAGED_AB", {"CA-1", "CB-1", "OC-1", "OD-1"}}};
        // Closed cage enclosing BOTH CA (6000, 13000) and CB (12000, 13000); OC and OD sit outside.
        const double x0 = 3200, x1 = 14800, y0 = 9800, y1 = 16200, t = 600;
        std::ostringstream o;
        o << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " " << (y0 + t)
          << " " << x0 << " " << (y0 + t) << "))\n"
          << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t) << " " << x1 << " "
          << y1 << " " << x0 << " " << y1 << "))\n"
          << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " " << (x0 + t) << " "
          << y1 << " " << x0 << " " << y1 << "))\n"
          << "    (keepout \"\" (polygon F.Cu 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " " << y1
          << " " << (x1 - t) << " " << y1 << "))\n";
        s.extra_structure = o.str();
        const Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.prune_unroutable = true;
        opt.threads = 1;
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        std::vector<uint8_t> unreach;
        // route_first=true routes A-B inside the cage so st.conns is non-empty!
        const bool pruned =
            router.probe_solo_unroutable_for_test(res, 0, {0, 0, 1, 1}, reach, unreach, /*route_first=*/true);
        CHECK_FALSE(pruned);
        REQUIRE(unreach.size() == 4);
        CHECK(unreach[2] == 0);
        CHECK(unreach[3] == 0);
    }

    // Round-3 Finding 6 regression: tiny expansion budget MUST cap probe work and treat exhaustion
    // as inconclusive (not pruning and clearing stale unreachable flags), whereas default budget
    // proves a boxed-in pad isolated cleanly in bounded expansions.
    {
        BoardSpec s;
        s.w = 34000;
        s.h = 20000;
        s.layers = 1;
        s.comps = {{"SMD1", "L0", 4000, 10000}, {"SMD1", "R0", 30000, 10000}};
        s.nets = {{"BUDGET", {"L0-1", "R0-1"}}};
        // Full vertical divider blocks L0 from R0, but both halves are large (> 100 cells).
        s.extra_structure = "    (keepout \"\" (polygon F.Cu 0 16500 -100 17500 -100 17500 20100 16500 20100))\n";
        const Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.prune_unroutable = true;
        opt.threads = 1;
        {
            kr::grid_router::GridRouter router(b, opt, opt);
            RouteResult res;
            int reach = -1;
            std::vector<uint8_t> unreach;
            long long used = -1;
            const bool pruned = router.probe_solo_unroutable_for_test(res, 0, {0, 1}, reach, unreach,
                                                                      /*route_first=*/false, /*exp_budget=*/8, &used);
            CHECK_FALSE(pruned);
            CHECK(used == 8);
            REQUIRE(unreach.size() == 2);
            CHECK(unreach[1] == 0);
        }
        {
            kr::grid_router::GridRouter router(b, opt, opt);
            RouteResult res;
            int reach = -1;
            std::vector<uint8_t> unreach;
            long long used = -1;
            const bool pruned = router.probe_solo_unroutable_for_test(
                res, 0, {0, 0}, reach, unreach, /*route_first=*/false,
                kr::grid_router::GridRouter::kSoloProbePerNetBudget, &used);
            CHECK(pruned);
            CHECK(used > 8);
            CHECK(used <= kr::grid_router::GridRouter::kSoloProbePerNetBudget);
            REQUIRE(unreach.size() == 2);
            CHECK(unreach[1] == 1);
        }
    }
}

TEST_CASE("prune unroutable: compact active_comps avoids rescanning exhausted pad components",
          "[router][prune_unroutable]") {
    // Round-4 Finding (#discussion_r4936586641) regression:
    // 64 tiny isolated caged pads + 2 large open disconnected regions (66 components total).
    // Once the 64 tiny cages exhaust, the compact round-robin active_comps list + incremental
    // active_roots counter MUST never scan the exhausted components again: comp_visits == exp_used!
    BoardSpec s;
    s.w = 66000;
    s.h = 48000;
    s.layers = 1;
    std::vector<std::string> pins;
    std::ostringstream o;

    // 2 large open disconnected regions on the right half (x=41000..53000 and x=54000..66000),
    // separated from the cage array by a wall at x=40000..41000 and from each other at x=53000..54000.
    s.comps.push_back({"SMD1", "BIG_A", 47000, 24000});
    pins.push_back("BIG_A-1");
    s.comps.push_back({"SMD1", "BIG_B", 60000, 24000});
    pins.push_back("BIG_B-1");
    o << "    (keepout \"\" (polygon F.Cu 0 40000 -100 41000 -100 41000 48100 40000 48100))\n"
      << "    (keepout \"\" (polygon F.Cu 0 53000 -100 54000 -100 54000 48100 53000 48100))\n";

    // 64 tiny isolated pads in an 8x8 grid of tight keepout cages on the left half (x=2500..37500).
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const double cx = 3500.0 + c * 4600.0;
            const double cy = 3500.0 + r * 5800.0;
            const std::string ref = "TINY_" + std::to_string(r * 8 + c);
            s.comps.push_back({"SMD1", ref, cx, cy});
            pins.push_back(ref + "-1");
            const double x0 = cx - 1600.0, x1 = cx + 1600.0, y0 = cy - 1600.0, y1 = cy + 1600.0, t = 500.0;
            o << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " "
              << (y0 + t) << " " << x0 << " " << (y0 + t) << "))\n"
              << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t) << " "
              << x1 << " " << y1 << " " << x0 << " " << y1 << "))\n"
              << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " "
              << (x0 + t) << " " << y1 << " " << x0 << " " << y1 << "))\n"
              << "    (keepout \"\" (polygon F.Cu 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " " << x1
              << " " << y1 << " " << (x1 - t) << " " << y1 << "))\n";
        }
    }
    s.nets.push_back({"FANOUT66", std::move(pins)});
    s.extra_structure = o.str();
    const Board b = read_dsn(make_dsn(s));

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.self_check = true;
    opt.prune_unroutable = true;
    opt.threads = 1;

    // 1. Bounded budget run: all 64 tiny cages exhaust early while BIG_A and BIG_B remain active.
    // Compact active_comps must do exactly 1 component visit per BFS expansion (zero rescans!).
    std::vector<uint8_t> init_unreach(66, 1);
    init_unreach[0] = 0;
    long long used1 = -1, visits1 = -1;
    std::vector<uint8_t> unreach1;
    {
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        const bool pruned = router.probe_solo_unroutable_for_test(res, 0, init_unreach, reach, unreach1,
                                                                  /*route_first=*/false, /*exp_budget=*/4000, &used1,
                                                                  &visits1);
        CHECK_FALSE(pruned);
        CHECK(used1 == 4000);
        CHECK(visits1 == used1);
        REQUIRE(unreach1.size() == 66);
        // BIG_B (unexhausted large region) must have its stale unreachable flag cleared.
        CHECK(unreach1[1] == 0);
    }

    // 2. Deterministic repeatability (identical expansions, visits, and flags on a second run).
    {
        RouterOptions opt4 = opt;
        opt4.threads = 4;
        kr::grid_router::GridRouter router(b, opt4, opt4);
        RouteResult res;
        int reach = -1;
        long long used2 = -1, visits2 = -1;
        std::vector<uint8_t> unreach2;
        const bool pruned = router.probe_solo_unroutable_for_test(res, 0, init_unreach, reach, unreach2,
                                                                  /*route_first=*/false, /*exp_budget=*/4000, &used2,
                                                                  &visits2);
        CHECK_FALSE(pruned);
        CHECK(used2 == used1);
        CHECK(visits2 == visits1);
        CHECK(unreach2 == unreach1);
    }

    // 3. Full per-net budget proves all 66 components statically disconnected with comp_visits == exp_used.
    {
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        long long used_full = -1, visits_full = -1;
        std::vector<uint8_t> unreach_full;
        const bool pruned = router.probe_solo_unroutable_for_test(
            res, 0, {}, reach, unreach_full, /*route_first=*/false,
            kr::grid_router::GridRouter::kSoloProbePerNetBudget, &used_full, &visits_full);
        CHECK(pruned);
        CHECK(used_full > 4000);
        CHECK(visits_full == used_full);
        REQUIRE(unreach_full.size() == 66);
        for (std::size_t k = 1; k < 66; ++k) CHECK(unreach_full[k] == 1);
    }
}

TEST_CASE("pass rollback: explosion check runs before snapshot replacement and recomputes best_conflicts on restore",
          "[router][pass_rollback]") {
    using State = kr::grid_router::GridRouter::TestPassRollbackState;
    using Action = kr::grid_router::GridRouter::TestPassRollbackAction;

    // Round-3 Finding 5 regression: a pass after iter 2 with 101 routed connections and 12
    // conflicting nets exceeds the explosion threshold against a saved (100, 2) snapshot and MUST
    // trigger Rollback instead of replacing rb_states!
    {
        State s;
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 0, 90, 8, 40) == Action::SaveSnapshot);
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 1, 100, 2, 10) == Action::SaveSnapshot);
        CHECK(s.rb_routed == 100);
        CHECK(s.rb_conflicts == 2);

        const Action act = kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 2, 101, 12, 60);
        CHECK(act == Action::Rollback);
        CHECK(s.rb_routed == 100);
        CHECK(s.rb_conflicts == 2);
        CHECK(s.best_conflicts == 2);
        CHECK(s.since_best == 0);
    }

    // Round-3 Finding 7 regression: a pass rejected for losing routed connections (95/4 vs 100/10)
    // must NOT leave best_conflicts lowered to 4 after restoring (100/10), so subsequent drops
    // 10 -> 9 -> 8 count as progress (since_best == 0) instead of false stalls.
    {
        State s;
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 0, 96, 14, 50) == Action::SaveSnapshot);
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 1, 100, 10, 30) == Action::SaveSnapshot);
        CHECK(s.best_conflicts == 10);

        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 2, 95, 4, 12) == Action::Rollback);
        CHECK(s.rb_routed == 100);
        CHECK(s.rb_conflicts == 10);
        CHECK(s.best_conflicts == 10);
        CHECK(s.best_vertices == 30);
        CHECK(s.since_best == 0);

        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 3, 100, 9, 25) == Action::SaveSnapshot);
        CHECK(s.best_conflicts == 9);
        CHECK(s.since_best == 0);

        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 4, 100, 8, 20) == Action::SaveSnapshot);
        CHECK(s.best_conflicts == 8);
        CHECK(s.since_best == 0);
    }

    // Prior-pass drift check: if an intermediate non-exploding pass lowered best_conflicts (99/4)
    // and a later pass explodes (94/4) restoring (100/10), best_conflicts recomputes back to 10.
    {
        State s;
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 0, 96, 14, 50) == Action::SaveSnapshot);
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 1, 100, 10, 30) == Action::SaveSnapshot);
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 2, 99, 4, 12) == Action::Keep);
        CHECK(s.best_conflicts == 4);

        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 3, 94, 4, 12) == Action::Rollback);
        CHECK(s.best_conflicts == 10);
        CHECK(s.best_vertices == 30);
        CHECK(s.since_best == 0);
    }

    // Round-5 Finding 7 regression: repeated rollbacks and alternating rollback/non-progressing
    // passes MUST accumulate no_progress_streak so --stall-iterations stops non-progressing loops
    // while preserving the restored best_conflicts baseline.
    {
        State s;
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 0, 96, 14, 50) == Action::SaveSnapshot);
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 1, 100, 10, 30) == Action::SaveSnapshot);
        CHECK(s.no_progress_streak == 0);
        for (int k = 1; k <= 6; ++k) {
            CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 1 + k, 95, 4, 12) == Action::Rollback);
            CHECK(s.best_conflicts == 10);
            CHECK(s.since_best == 0);
            CHECK(s.consecutive_rollbacks == k);
            CHECK(s.no_progress_streak == k);
        }
        // Alternating Keep(no progress) + Rollback keeps no_progress_streak climbing.
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 8, 100, 10, 30) == Action::Keep);
        CHECK(s.no_progress_streak == 7);
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 9, 95, 4, 12) == Action::Rollback);
        CHECK(s.no_progress_streak == 8);
        // Genuine conflict drop from restored baseline resets both streaks.
        CHECK(kr::grid_router::GridRouter::eval_pass_rollback_for_test(s, 10, 100, 9, 24) == Action::SaveSnapshot);
        CHECK(s.best_conflicts == 9);
        CHECK(s.consecutive_rollbacks == 0);
        CHECK(s.no_progress_streak == 0);
    }

    // End-to-end stall check: --pass-rollback + --stall-iterations 2 stops well before max_iterations=20.
    {
        const Board b = congested_oscillation_board();
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.pass_rollback = true;
        opt.prune_unroutable = true;
        opt.hist_increment = 8.0;
        opt.pres_growth = 1.05;
        opt.max_iterations = 20;
        opt.stall_iterations = 2;
        opt.threads = 1;
        const RouteResult r = route_board(b, opt);
        check_sound(b, r);
        CHECK(r.iterations < 20);
        check_deterministic(b, opt);
    }
}

TEST_CASE("round 5 regressions: symmetric via landing, solo-probe cache, cluster cap, linear preprocessing",
          "[router][via_renegotiate][prune_unroutable][pass_rollback]") {
    // 1. Round-5 Finding 1: asymmetric via landing — wide track class where via_static_ok() passes
    //    and exact planar clearance on F.Cu passes next to an F.Cu keepout, while coarse padded disk
    //    fails on F.Cu; B.Cu pad sits in a tiny pocket that exhausts quickly. Conservative symmetric
    //    via transitions MUST connect B -> A and NOT falsely prune!
    {
        BoardSpec s;
        s.w = 34000;
        s.h = 22000;
        s.layers = 2;
        s.width = 550;
        s.clearance = 250;
        // Add an SMD pad on B.Cu so pad B starts on B.Cu inside a tight B.Cu keepout pocket,
        // while pad A starts far away on F.Cu.
        s.comps = {
            {"SMD1", "PA", 4000, 11000, "front", 0},
            {"SMD1", "PB", 26000, 11000, "back", 0},
        };
        s.nets = {{"ASYM_VIA", {"PA-1", "PB-1"}}};
        // Tight B.Cu cage around PB (26000, 11000) containing a via site at ~(24000, 11000),
        // with an F.Cu obstacle grazing y = 11000 + 820 (passes via_static_ok and exact 550um track
        // clearance, while coarse padded disk on F.Cu blocks the landing cell).
        s.extra_structure =
            "    (keepout \"\" (polygon B.Cu 0 22800  9200 28000  9200 28000  9700 22800  9700))\n"
            "    (keepout \"\" (polygon B.Cu 0 22800 12300 28000 12300 28000 12800 22800 12800))\n"
            "    (keepout \"\" (polygon B.Cu 0 22800  9200 23300  9200 23300 12800 22800 12800))\n"
            "    (keepout \"\" (polygon B.Cu 0 27500  9200 28000  9200 28000 12800 27500 12800))\n"
            "    (keepout \"\" (polygon F.Cu 0 22000 11650 28000 11650 28000 13000 22000 13000))\n";
        const Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.prune_unroutable = true;
        opt.threads = 1;
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        std::vector<uint8_t> unreach;
        const bool pruned = router.probe_solo_unroutable_for_test(res, 0, {0, 1}, reach, unreach);
        CHECK_FALSE(pruned);
        REQUIRE(unreach.size() == 2);
        CHECK(unreach[1] == 0);
    }

    // 2. Round-5 Finding 3: SoloProbeCache validates routed count, tree hash, and unreachable flags,
    //    and invalidates cleanly when rollback restores older states.
    {
        kr::grid_router::GridRouter::TestSoloProbeCache cache;
        kr::grid_router::NetState st;
        st.routed = 1;
        st.unreachable = {0, 0, 0};
        st.conns.push_back(kr::grid_router::Conn{{10, 11, 12}, {0, 0, 0}});
        CHECK_FALSE(kr::grid_router::GridRouter::solo_probe_cache_matches_for_test(cache, st));
        kr::grid_router::GridRouter::solo_probe_cache_record_for_test(cache, st);
        CHECK(kr::grid_router::GridRouter::solo_probe_cache_matches_for_test(cache, st));

        // Same routed count & tree, but reroute re-sets an unreachable flag -> MUST miss cache!
        st.unreachable[2] = 1;
        CHECK_FALSE(kr::grid_router::GridRouter::solo_probe_cache_matches_for_test(cache, st));
        st.unreachable[2] = 0;
        CHECK(kr::grid_router::GridRouter::solo_probe_cache_matches_for_test(cache, st));

        // Same routed count & flags, but different routed tree -> MUST miss cache!
        st.conns[0].nodes = {10, 20, 30};
        CHECK_FALSE(kr::grid_router::GridRouter::solo_probe_cache_matches_for_test(cache, st));
        kr::grid_router::GridRouter::solo_probe_cache_record_for_test(cache, st);
        CHECK(kr::grid_router::GridRouter::solo_probe_cache_matches_for_test(cache, st));

        // Rollback invalidation clears valid -> MUST miss cache!
        cache.valid = false;
        CHECK_FALSE(kr::grid_router::GridRouter::solo_probe_cache_matches_for_test(cache, st));
    }

    // 3. Round-5 Finding 4: soft_via_renegotiate enforces cluster cap on admitted crossed neighbors.
    {
        const Board b = coupled_crossing_via_board();
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.via_renegotiate = true;
        opt.threads = 1;

        // With cluster_cap=4, the 1 via-bearing seed H0 crosses 10 vertical bus nets -> overflows
        // cluster cap (11 > 4) on both 2.5x and 1.6x attempts, rejecting and restoring cleanly!
        RouteResult r_capped;
        {
            kr::grid_router::GridRouter router(b, opt, opt);
            router.run_with_via_reneg_cluster_cap_for_test(r_capped, /*cluster_cap=*/4);
        }
        check_sound(b, r_capped);
        CHECK(r_capped.via_reneg_attempts == 2);
        CHECK(r_capped.via_reneg_fallbacks == 1);
        CHECK(r_capped.via_reneg_commits == 0);
        CHECK(r_capped.via_reneg_vias_removed == 0);

        // With default cap (96 >= 11), the exact same board commits and removes coupled vias.
        RouteResult r_uncapped;
        {
            kr::grid_router::GridRouter router(b, opt, opt);
            router.run_with_via_reneg_cluster_cap_for_test(r_uncapped, /*cluster_cap=*/96);
        }
        check_sound(b, r_uncapped);
        CHECK(r_uncapped.via_reneg_commits == 1);
        CHECK(r_uncapped.via_reneg_vias_removed >= 2);
    }

    // 4. Round-5 Finding 5: large existing-copper group appends shared terminals once per group
    //    (not once per pad) while propagating joined_any across all group pads.
    {
        BoardSpec s;
        s.w = 60000;
        s.h = 26000;
        s.layers = 1;
        std::vector<std::string> pins;
        for (int i = 0; i < 20; ++i) {
            const std::string ref = "G" + std::to_string(i);
            s.comps.push_back({"SMD1", ref, 3000.0 + i * 2200.0, 19000.0});
            pins.push_back(ref + "-1");
        }
        s.comps.push_back({"SMD1", "ISO", 54000.0, 6000.0});
        pins.push_back("ISO-1");
        s.nets.push_back({"INC_GRP20", pins});
        // Single existing-copper wire joining all 20 pads G0..G19 on F.Cu + closed cage around ISO.
        s.wiring = "    (wire (path F.Cu 250  3000 19000  44800 19000) (net INC_GRP20) (type route))\n";
        const double cx = 54000, cy = 6000, x0 = cx - 2200, x1 = cx + 2200, y0 = cy - 2200, y1 = cy + 2200, t = 600;
        std::ostringstream o;
        o << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " "
          << (y0 + t) << " " << x0 << " " << (y0 + t) << "))\n"
          << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << (y1 - t) << " " << x1 << " " << (y1 - t) << " " << x1
          << " " << y1 << " " << x0 << " " << y1 << "))\n"
          << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << (x0 + t) << " " << y0 << " " << (x0 + t)
          << " " << y1 << " " << x0 << " " << y1 << "))\n"
          << "    (keepout \"\" (polygon F.Cu 0 " << (x1 - t) << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " "
          << y1 << " " << (x1 - t) << " " << y1 << "))\n";
        s.extra_structure = o.str();
        const Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.prune_unroutable = true;
        opt.incremental = 1;
        opt.threads = 1;
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        std::vector<uint8_t> unreach;
        const bool pruned = router.probe_solo_unroutable_for_test(res, 0, {}, reach, unreach);
        CHECK(pruned);
        CHECK(reach == 19);
        REQUIRE(unreach.size() == 21);
        CHECK(unreach[20] == 1);
    }

    // 5. Round-5 Finding 6: linear O(P) component assignment on a 256-pad non-incremental net.
    {
        BoardSpec s;
        s.w = 68000;
        s.h = 68000;
        s.layers = 1;
        std::vector<std::string> pins;
        for (int r = 0; r < 16; ++r) {
            for (int c = 0; c < 16; ++c) {
                const std::string ref = "M" + std::to_string(r * 16 + c);
                s.comps.push_back({"SMD1", ref, 3500.0 + c * 4000.0, 3500.0 + r * 4000.0});
                pins.push_back(ref + "-1");
            }
        }
        s.nets.push_back({"FANOUT256", std::move(pins)});
        const Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        opt.prune_unroutable = true;
        opt.threads = 1;
        kr::grid_router::GridRouter router(b, opt, opt);
        RouteResult res;
        int reach = -1;
        std::vector<uint8_t> unreach;
        long long used = -1, visits = -1;
        const bool pruned = router.probe_solo_unroutable_for_test(res, 0, {}, reach, unreach, /*route_first=*/false,
                                                                  /*exp_budget=*/512, &used, &visits);
        CHECK_FALSE(pruned);
        CHECK(used == 512);
        CHECK(visits == used);
    }
}

TEST_CASE("prune unroutable: static exhaustion probe never falsely prunes multi-via routable net",
          "[router][prune_unroutable]") {
    // Finding 1 regression: a 2-pad net navigating alternating F.Cu/B.Cu keepout baffles (multiple
    // layer changes required) alongside crossing nets must never be pruned by the static probe.
    BoardSpec s;
    s.w = 42000;
    s.h = 26000;
    s.layers = 2;
    s.comps = {
        {"SMD1", "SL", 3500, 13000}, {"SMD1", "SR", 38500, 13000},
        {"SMD1", "CA1", 10000, 4000}, {"SMD1", "CA2", 30000, 22000},
        {"SMD1", "CB1", 10000, 22000}, {"SMD1", "CB2", 30000, 4000},
    };
    s.nets = {
        {"ZIGZAG", {"SL-1", "SR-1"}},
        {"CA", {"CA1-1", "CA2-1"}},
        {"CB", {"CB1-1", "CB2-1"}},
    };
    // Alternating full-height F.Cu and B.Cu keepout walls force >= 4 vias across the board.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 10000 -100 12000 -100 12000 26100 10000 26100))\n"
        "    (keepout \"\" (polygon B.Cu 0 16000 -100 18000 -100 18000 26100 16000 26100))\n"
        "    (keepout \"\" (polygon F.Cu 0 22000 -100 24000 -100 24000 26100 22000 26100))\n"
        "    (keepout \"\" (polygon B.Cu 0 28000 -100 30000 -100 30000 26100 28000 26100))\n"
        "    (keepout \"\" (polygon F.Cu 0 33000 -100 35000 -100 35000 26100 33000 26100))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.self_check = true;
    opt.prune_unroutable = true;
    opt.reroute_all = true;
    opt.max_iterations = 6;
    opt.threads = 1;
    const RouteResult r = route_board(b, opt);
    check_sound(b, r);
    CHECK(r.pruned_unroutable_nets == 0);
    CHECK(r.connections_routed == r.connections);
    check_deterministic(b, opt);
}

TEST_CASE("step C12 CLI flags parse cleanly and default OFF leaves counters zero", "[router][cli][via_renegotiate]") {
    // 1. Default options (all three flags OFF) must leave all six C12 telemetry counters at 0.
    const Board b = coupled_crossing_via_board();
    RouterOptions def;
    def.edge_clearance_um = 300;
    def.self_check = true;
    def.threads = 1;
    const RouteResult r_def = route_board(b, def);
    check_sound(b, r_def);
    CHECK(r_def.via_reneg_attempts == 0);
    CHECK(r_def.via_reneg_commits == 0);
    CHECK(r_def.via_reneg_fallbacks == 0);
    CHECK(r_def.via_reneg_vias_removed == 0);
    CHECK(r_def.pruned_unroutable_nets == 0);
    CHECK(r_def.pass_rollbacks == 0);

    // 2. --help documents all three flags accurately (matching CLI behavior).
    {
        std::ostringstream hout, herr;
        CHECK(run_cli({"--help"}, hout, herr) == 0);
        const std::string help = hout.str();
        CHECK(help.find("--via-renegotiate") != std::string::npos);
        CHECK(help.find("--prune-unroutable") != std::string::npos);
        CHECK(help.find("--pass-rollback") != std::string::npos);
        CHECK(help.find("recovery/repair") != std::string::npos);
    }

    // 3. CLI accepts all three flags, writes a valid session, and emits all 6 C12 counters in --report JSON.
    const auto dir = std::filesystem::temp_directory_path() / "kr_test_c12_cli";
    std::filesystem::create_directories(dir);
    // 3a. Default OFF report has all 6 counters present and equal to 0.
    {
        const std::string mini_dsn = make_dsn([]() {
            BoardSpec s;
            s.w = 24000;
            s.h = 16000;
            s.layers = 2;
            s.comps = {{"TP1", "A1", 4000, 8000}, {"TP1", "A2", 20000, 8000}};
            s.nets = {{"N1", {"A1-1", "A2-1"}}};
            return s;
        }());
        const auto dsn_path = dir / "mini.dsn";
        const auto ses_path = dir / "mini.ses";
        const auto rep_path = dir / "mini.json";
        {
            std::ofstream f(dsn_path);
            REQUIRE(f.good());
            f << mini_dsn;
        }
        std::ostringstream out, err;
        const int rc =
            run_cli({"--input", dsn_path.string(), "--output", ses_path.string(), "--report", rep_path.string()}, out, err);
        CHECK(rc == 0);
        CHECK(std::filesystem::exists(ses_path));
        std::ifstream rf(rep_path);
        REQUIRE(rf.good());
        std::ostringstream rbuf;
        rbuf << rf.rdbuf();
        const std::string json = rbuf.str();
        CHECK(json.find("\"via_reneg_attempts\": 0") != std::string::npos);
        CHECK(json.find("\"via_reneg_commits\": 0") != std::string::npos);
        CHECK(json.find("\"via_reneg_fallbacks\": 0") != std::string::npos);
        CHECK(json.find("\"via_reneg_vias_removed\": 0") != std::string::npos);
        CHECK(json.find("\"pruned_unroutable_nets\": 0") != std::string::npos);
        CHECK(json.find("\"pass_rollbacks\": 0") != std::string::npos);
    }
    // 3b. Opt-in flags report non-zero C12 counters accurately in --report JSON.
    {
        BoardSpec s;
        s.w = 40000;
        s.h = 48000;
        s.layers = 2;
        for (int i = 0; i < 10; ++i) {
            const double x = 9000.0 + i * 2400.0;
            const std::string a = "VA" + std::to_string(i);
            const std::string b_ref = "VB" + std::to_string(i);
            s.comps.push_back({"TP1", a, x, 2000.0});
            s.comps.push_back({"TP1", b_ref, x, 46000.0});
            s.nets.push_back({"V" + std::to_string(i), {a + "-1", b_ref + "-1"}});
        }
        s.comps.push_back({"SMD1", "HL", 5000.0, 24000.0});
        s.comps.push_back({"SMD1", "HR", 35000.0, 24000.0});
        s.nets.push_back({"H0", {"HL-1", "HR-1"}});
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 18500 -100  21500 -100  21500  5000 18500  5000))\n"
            "    (keepout \"\" (polygon F.Cu 0 18500 43000 21500 43000 21500 48100 18500 48100))\n";
        const auto dsn_path = dir / "coupled.dsn";
        const auto ses_path = dir / "coupled.ses";
        const auto rep_path = dir / "coupled.json";
        {
            std::ofstream f(dsn_path);
            REQUIRE(f.good());
            f << make_dsn(s);
        }
        std::ostringstream out, err;
        const int rc = run_cli({"--input", dsn_path.string(), "--output", ses_path.string(), "--report", rep_path.string(),
                                "--edge-clearance-um", "300", "--threads", "1", "--via-renegotiate", "--prune-unroutable",
                                "--pass-rollback"},
                               out, err);
        CHECK(rc == 0);
        std::ifstream rf(rep_path);
        REQUIRE(rf.good());
        std::ostringstream rbuf;
        rbuf << rf.rdbuf();
        const std::string json = rbuf.str();
        CHECK(json.find("\"via_reneg_attempts\": 1") != std::string::npos);
        CHECK(json.find("\"via_reneg_commits\": 1") != std::string::npos);
        CHECK(json.find("\"via_reneg_fallbacks\": 0") != std::string::npos);
        const auto pos = json.find("\"via_reneg_vias_removed\": ");
        REQUIRE(pos != std::string::npos);
        const int removed = std::stoi(json.substr(pos + 26));
        CHECK(removed >= 2);
        CHECK(json.find("\"pruned_unroutable_nets\": 0") != std::string::npos);
        CHECK(json.find("\"pass_rollbacks\": 0") != std::string::npos);
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
