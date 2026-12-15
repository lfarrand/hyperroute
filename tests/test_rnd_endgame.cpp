// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 81 / Step MC9 (PR 2 of 2): Fixed-tree RND portal integration into global_router
// and deterministic parallel endgame (settle_conflicts + second_chance) wave tests.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

std::string small_pad_lib(int layers) {
    std::ostringstream o;
    o << "    (image P1 (pin SmallPad 1 0 0))\n";
    o << "    (padstack SmallPad";
    for (int l = 0; l < layers; ++l) o << " (shape (circle " << krtest::layer_name(l, layers) << " 400))";
    o << " (attach off))\n";
    return o.str();
}

std::string to_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "rnd_endgame", "rnd_endgame.dsn");
    return os.str();
}

const PhaseProfile* find_phase(const RouteResult& r, const std::string& name) {
    for (const auto& p : r.phases)
        if (p.name == name) return &p;
    return nullptr;
}

void check_clean_and_connected(const Board& b, const RouteResult& r, double edge_clr = 300.0) {
    RouterOptions vo;
    vo.edge_clearance_um = edge_clr;
    CHECK(verify_routes(b, r, vo).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(r.work.self_check.failures() == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n) {
        if (r.nets[n].complete() && r.nets[n].connections > 0)
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
    }
}

void check_bit_identical(const Board& b, const RouteResult& want, const RouteResult& got) {
    CHECK(to_ses(b, got) == to_ses(b, want));
    CHECK(got.expansions == want.expansions);
    CHECK(got.searches == want.searches);
    CHECK(got.connections_routed == want.connections_routed);
    CHECK(got.nets_complete == want.nets_complete);
    CHECK(got.stopped_early == want.stopped_early);
    REQUIRE(got.phases.size() == want.phases.size());
    for (std::size_t i = 0; i < got.phases.size(); ++i) {
        INFO("phase " << got.phases[i].name);
        CHECK(got.phases[i].name == want.phases[i].name);
        CHECK(got.phases[i].expansions == want.phases[i].expansions);
        CHECK(got.phases[i].searches == want.phases[i].searches);
        CHECK(got.phases[i].coarse_expansions == want.phases[i].coarse_expansions);
        CHECK(got.phases[i].batches == want.phases[i].batches);
        CHECK(got.phases[i].batched_nets == want.phases[i].batched_nets);
        CHECK(got.phases[i].parallel_expansions == want.phases[i].parallel_expansions);
        CHECK(got.phases[i].rnd_regions == want.phases[i].rnd_regions);
        CHECK(got.phases[i].rnd_portals_placed == want.phases[i].rnd_portals_placed);
        CHECK(got.phases[i].parallel_endgame_waves == want.phases[i].parallel_endgame_waves);
        CHECK(got.phases[i].parallel_endgame_nets == want.phases[i].parallel_endgame_nets);
        CHECK(got.phases[i].parallel_endgame_conflicts_deferred == want.phases[i].parallel_endgame_conflicts_deferred);
    }
    CHECK(got.work.stamps == want.work.stamps);
    CHECK(got.work.search_table_inserts == want.work.search_table_inserts);
}

// Multi-region synthetic board (>= 28 nets across 4 quadrants + board-spanning multi-terminal
// nets + contested crossing pairs in every quadrant that force endgame conflict settlement).
Board make_multi_region_contested_board(int layers = 2, bool add_wide_class = false) {
    BoardSpec s;
    s.w = 36000;
    s.h = 28000;
    s.layers = layers;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(layers);

    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "U" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // 4 quadrants: each has 5 local nets including an X-crossing pair that clashes in pass 1
    // (20 quadrant-local nets total).
    for (int qy = 0; qy < 2; ++qy) {
        for (int qx = 0; qx < 2; ++qx) {
            const double bx = 1600.0 + qx * 18000.0;
            const double by = 1600.0 + qy * 14000.0;
            const std::string tag = "Q" + std::to_string(qy * 2 + qx) + "_";

            // Contested X-crossing pair (3 terminals on first net so clean_seed is exercised).
            const std::string xa0 = add_pad(bx + 1000.0, by + 1000.0);
            const std::string xa1 = add_pad(bx + 4200.0, by + 3400.0);
            const std::string xa2 = add_pad(bx + 6400.0, by + 3400.0);
            s.nets.push_back({tag + "XA", {xa0, xa1, xa2}});

            const std::string xb0 = add_pad(bx + 1000.0, by + 3400.0);
            const std::string xb1 = add_pad(bx + 4200.0, by + 1000.0);
            s.nets.push_back({tag + "XB", {xb0, xb1}});

            // Tight parallel local nets in each quadrant.
            for (int k = 0; k < 3; ++k) {
                const double y = by + 5400.0 + k * 1400.0;
                const std::string p0 = add_pad(bx + 1000.0, y);
                const std::string p1 = add_pad(bx + 6800.0, y);
                s.nets.push_back({tag + "L" + std::to_string(k), {p0, p1}});
            }
        }
    }

    // 6 horizontal board-spanning nets crossing the vertical seam (including 3-terminal nets).
    for (int k = 0; k < 6; ++k) {
        const double y = 2600.0 + k * 4200.0;
        const std::string p0 = add_pad(11200.0, y);
        const std::string p1 = add_pad(16600.0, y + ((k % 2 == 0) ? 400.0 : -400.0));
        const std::string p2 = add_pad(28400.0, y);
        if (k % 2 == 0)
            s.nets.push_back({"HSPAN_" + std::to_string(k), {p0, p1, p2}});
        else
            s.nets.push_back({"HSPAN_" + std::to_string(k), {p0, p2}});
    }

    // 4 vertical board-spanning nets crossing the horizontal seam.
    const double vx[4] = {4000.0, 13400.0, 22400.0, 31600.0};
    for (int k = 0; k < 4; ++k) {
        const std::string p0 = add_pad(vx[k], 12200.0);
        const std::string p1 = add_pad(vx[k], 15800.0);
        s.nets.push_back({"VSPAN_" + std::to_string(k), {p0, p1}});
    }

    if (add_wide_class) {
        s.classes = "    (class wide Q0_XA Q1_XA HSPAN_0 (rule (width 320) (clearance 320)))\n";
    }
    return read_dsn(make_dsn(s));
}

// 1-layer funnel board specifically designed to trigger wave-conflict deferral:
// Two spatially disjoint nets (left and right of center) each clash with a local blocker on
// pass 1 (so their initial copper boxes are disjoint and both enter Wave 0 of settle_conflicts).
// When both reroute in parallel in Wave 0, both detour through the closer narrow center gap
// between keepout walls, colliding during canonical net-index commit so the lower-index net
// commits and the higher-index net defers and re-routes cleanly through the outer bypass.
Board make_wave_conflict_deferral_board() {
    BoardSpec s;
    s.w = 28000;
    s.h = 16000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(1);

    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "P" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // N0 (left half, lower net index): 3500 um from center gap, 9500 um from left outer bypass.
    s.nets.push_back({"N0", {add_pad(10500, 3000), add_pad(10500, 13000)}});
    // N1 (right half, higher net index): 3500 um from center gap, 9500 um from right outer bypass.
    s.nets.push_back({"N1", {add_pad(17500, 3000), add_pad(17500, 13000)}});

    // Local 3-pad blocker nets (higher connection count than 2-pad N0/N1, so N0 and N1 are
    // selected ahead of BL0/BL1 in endgame priority, and N0/N1 have disjoint copper boxes!).
    s.nets.push_back({"BL0", {add_pad(2400, 8000), add_pad(10500, 8000), add_pad(12000, 8000)}});
    s.nets.push_back({"BL1", {add_pad(16000, 8000), add_pad(17500, 8000), add_pad(25600, 8000)}});

    // Keepout walls creating a 1-track narrow center slot at x in [13550, 14450] (width 900 um,
    // enough for 1 track with clearance margin, NOT 2 tracks!) plus outer bypasses at x < 2000
    // and x > 26000.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 12300 7200 13550 7200 13550 8800 12300 8800))\n"
        "    (keepout \"\" (polygon F.Cu 0 14450 7200 15700 7200 15700 8800 14450 8800))\n";

    return read_dsn(make_dsn(s));
}

RouteResult run_with_budget(const Board& b, const RouterOptions& raw, long long budget) {
    const RouterOptions o = detail::with_margin(raw);
    grid_router::GridRouter gr(b, o, raw);
    return gr.run(budget);
}

}  // namespace

TEST_CASE("parallel endgame: 1t == 4t == 8t == 16t bit-identical with 0 violations and >= baseline routed",
          "[rnd_endgame][router]") {
    // 1-layer board with max_iterations = 1 guarantees contested nets reach settle_conflicts
    // across all 4 quadrants so multi-net endgame and second_chance waves run deterministically.
    const Board b = make_multi_region_contested_board(/*layers=*/1, /*add_wide_class=*/true);

    RouterOptions base;
    base.edge_clearance_um = 300;
    base.grid_um = 200;
    base.max_iterations = 1;
    base.threads = 1;
    base.self_check = true;
    base.profile_searches = 10;
    const RouteResult r_serial = route_board(b, base);
    check_clean_and_connected(b, r_serial);

    RouterOptions par = base;
    par.parallel_endgame = true;
    par.profile_endgame = true;
    par.threads = 1;
    const RouteResult r1 = route_board(b, par);
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed >= r_serial.connections_routed);

    const PhaseProfile* eg1 = find_phase(r1, "endgame");
    REQUIRE(eg1 != nullptr);
    CHECK(eg1->parallel_endgame_waves >= 1);
    CHECK(eg1->parallel_endgame_nets >= 2);
    REQUIRE(eg1->endgame_attempts.has_value());
    CHECK_FALSE(eg1->endgame_attempts->empty());

    for (int t : {4, 8, 16}) {
        RouterOptions pt = par;
        pt.threads = t;
        const RouteResult rt = route_board(b, pt);
        check_clean_and_connected(b, rt);
        check_bit_identical(b, r1, rt);
    }

    // Pool shuffle must also produce 100% bit-identical output.
    RouterOptions ps = par;
    ps.threads = 8;
    ps.pool_shuffle = 0x51a7f3c9ull;
    const RouteResult rs = route_board(b, ps);
    check_clean_and_connected(b, rs);
    check_bit_identical(b, r1, rs);
}

TEST_CASE("parallel endgame: wave-conflict deferral commits lower-index net and cleanly reroutes second net",
          "[rnd_endgame][router]") {
    const Board b = make_wave_conflict_deferral_board();

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 1;
    o.parallel_endgame = true;
    o.self_check = true;
    o.threads = 1;
    const RouteResult r1 = route_board(b, o);
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed == r1.connections);

    const PhaseProfile* eg = find_phase(r1, "endgame");
    const PhaseProfile* sc = find_phase(r1, "second chance");
    const PhaseProfile* csc = find_phase(r1, "cleanup second chance");
    REQUIRE(eg != nullptr);
    const int total_waves =
        eg->parallel_endgame_waves + (sc ? sc->parallel_endgame_waves : 0) + (csc ? csc->parallel_endgame_waves : 0);
    const int total_deferred = eg->parallel_endgame_conflicts_deferred +
                               (sc ? sc->parallel_endgame_conflicts_deferred : 0) +
                               (csc ? csc->parallel_endgame_conflicts_deferred : 0);
    CHECK(total_waves >= 1);
    CHECK(total_deferred >= 1);

    // Lower-index net N0 must win the center slot and both N0 and N1 must be cleanly routed.
    CHECK(r1.nets[0].complete());
    CHECK(r1.nets[1].complete());

    // Verify 1t == 4t == 8t bit-identical even when wave conflicts defer.
    for (int t : {4, 8}) {
        RouterOptions ot = o;
        ot.threads = t;
        const RouteResult rt = route_board(b, ot);
        check_clean_and_connected(b, rt);
        check_bit_identical(b, r1, rt);
    }
}

TEST_CASE("rnd_decompose + global_route: fixed-tree RND portals guide global corridors and stay 1t==4t==8t identical",
          "[rnd_endgame][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/2, /*add_wide_class=*/false);

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.rnd_decompose = true;
    o.self_check = true;
    o.max_iterations = 6;
    o.threads = 1;

    const RouteResult r1 = route_board(b, o);
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed == r1.connections);
    CHECK(r1.work.global_nodes > 0);
    CHECK(r1.work.global_expansions > 0);

    const PhaseProfile* gr = find_phase(r1, "global route");
    REQUIRE(gr != nullptr);
    CHECK(gr->rnd_regions >= 2);
    CHECK(gr->rnd_portals_placed >= 1);

    const PhaseProfile* eg = find_phase(r1, "endgame");
    REQUIRE(eg != nullptr);
    CHECK(eg->rnd_regions >= 2);
    CHECK(eg->rnd_portals_placed >= 1);

    for (int t : {4, 8}) {
        RouterOptions ot = o;
        ot.threads = t;
        const RouteResult rt = route_board(b, ot);
        check_clean_and_connected(b, rt);
        check_bit_identical(b, r1, rt);
    }
}

TEST_CASE("parallel endgame: budgeted second_chance starvation and starved clear pass stay clean and deterministic",
          "[rnd_endgame][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/1, /*add_wide_class=*/true);

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 1;
    o.parallel_endgame = true;
    o.rnd_decompose = true;
    o.profile_budget = true;
    o.self_check = true;
    o.threads = 1;

    // Tiny post-negotiation budget triggers penalised second_chance denial + starved_clear_pass.
    const RouteResult r1 = run_with_budget(b, o, 200);
    check_clean_and_connected(b, r1);

    o.threads = 4;
    const RouteResult r4 = run_with_budget(b, o, 200);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);
}

TEST_CASE("parallel endgame: mid-wave cancellation stops early with 0 clearance violations", "[rnd_endgame][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/1, /*add_wide_class=*/false);

    std::atomic<bool> in_endgame{false};
    std::atomic<int> polls{0};

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 1;
    o.parallel_endgame = true;
    o.rnd_decompose = true;
    o.threads = 4;
    o.cancel_poll_ms = 0;
    o.progress = [&](const Progress& p) {
        if (p.phase == "endgame") in_endgame.store(true, std::memory_order_relaxed);
    };
    o.cancel = [&]() {
        if (!in_endgame.load(std::memory_order_relaxed)) return false;
        return polls.fetch_add(1, std::memory_order_relaxed) >= 2;
    };

    const RouteResult r = route_board(b, o);
    CHECK(r.stopped_early);
    RouterOptions vo;
    vo.edge_clearance_um = 300;
    CHECK(verify_routes(b, r, vo).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n) {
        if (r.nets[n].complete() && r.nets[n].connections > 0)
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
    }
}

TEST_CASE("rnd_endgame: default options keep rnd_decompose and parallel_endgame off with zero telemetry",
          "[rnd_endgame][router]") {
    RouterOptions def;
    CHECK_FALSE(def.rnd_decompose);
    CHECK_FALSE(def.parallel_endgame);

    const Board b = make_multi_region_contested_board(/*layers=*/2, /*add_wide_class=*/false);
    def.edge_clearance_um = 300;
    def.grid_um = 200;
    def.threads = 4;
    const RouteResult r = route_board(b, def);
    check_clean_and_connected(b, r);
    for (const auto& ph : r.phases) {
        CHECK(ph.rnd_regions == 0);
        CHECK(ph.rnd_portals_placed == 0);
        CHECK(ph.parallel_endgame_waves == 0);
        CHECK(ph.parallel_endgame_nets == 0);
        CHECK(ph.parallel_endgame_conflicts_deferred == 0);
    }
}

// Dense 1-layer board with keepout-pinched 1-track bottlenecks in 4 quadrants + spanning nets
// so negotiation stays in conflict past pass 3 (triggering RndGlobalRouter::replan), endgame
// exercises seeded/whole/trimmed/removed branches, and second_chance runs multi-net hard +
// penalised waves (plus budget starvation under a tiny budget).
Board make_crowded_1layer_bottleneck_board() {
    BoardSpec s;
    s.w = 32000;
    s.h = 24000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(1);

    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "C" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    std::ostringstream ko;
    for (int qy = 0; qy < 2; ++qy) {
        for (int qx = 0; qx < 2; ++qx) {
            const double bx = 1800.0 + qx * 16000.0;
            const double by = 1800.0 + qy * 12000.0;
            const std::string tag = "B" + std::to_string(qy * 2 + qx) + "_";

            // Pinched keepout walls inside this quadrant forming a 1-track horizontal gate
            // (so 2 of the 3 crossing nets cannot all fit cleanly, forcing trimmed/removed + second_chance!).
            ko << "    (keepout \"\" (polygon F.Cu 0 "
               << (bx + 200) << " " << (by + 3000) << " " << (bx + 4200) << " " << (by + 3000) << " "
               << (bx + 4200) << " " << (by + 4200) << " " << (bx + 200) << " " << (by + 4200) << "))\n";
            ko << "    (keepout \"\" (polygon F.Cu 0 "
               << (bx + 5050) << " " << (by + 3000) << " " << (bx + 9200) << " " << (by + 3000) << " "
               << (bx + 9200) << " " << (by + 4200) << " " << (bx + 5050) << " " << (by + 4200) << "))\n";
            // Side fences so the gate is the only path between bottom and top halves of the pocket.
            ko << "    (keepout \"\" (polygon F.Cu 0 "
               << (bx + 200) << " " << (by + 400) << " " << (bx + 900) << " " << (by + 400) << " "
               << (bx + 900) << " " << (by + 7400) << " " << (bx + 200) << " " << (by + 7400) << "))\n";
            ko << "    (keepout \"\" (polygon F.Cu 0 "
               << (bx + 8500) << " " << (by + 400) << " " << (bx + 9200) << " " << (by + 400) << " "
               << (bx + 9200) << " " << (by + 7400) << " " << (bx + 8500) << " " << (by + 7400) << "))\n";
            ko << "    (keepout \"\" (polygon F.Cu 0 "
               << (bx + 200) << " " << (by + 400) << " " << (bx + 9200) << " " << (by + 400) << " "
               << (bx + 9200) << " " << (by + 1000) << " " << (bx + 200) << " " << (by + 1000) << "))\n";
            ko << "    (keepout \"\" (polygon F.Cu 0 "
               << (bx + 200) << " " << (by + 6800) << " " << (bx + 9200) << " " << (by + 6800) << " "
               << (bx + 9200) << " " << (by + 7400) << " " << (bx + 200) << " " << (by + 7400) << "))\n";

            // 3-pad net: 2 pads on bottom (clean seed!), 1 pad on top (fights for the 1-track gate!).
            s.nets.push_back({tag + "T3",
                              {add_pad(bx + 2200, by + 2000), add_pad(bx + 3600, by + 2000),
                               add_pad(bx + 2800, by + 5600)}});
            // 2-pad nets fighting for the same 1-track gate.
            s.nets.push_back({tag + "G1", {add_pad(bx + 5200, by + 2000), add_pad(bx + 5200, by + 5600)}});
            s.nets.push_back({tag + "G2", {add_pad(bx + 7000, by + 2000), add_pad(bx + 7000, by + 5600)}});
        }
    }

    // Board-spanning horizontal & vertical nets crossing RND seams.
    for (int k = 0; k < 4; ++k) {
        const double y = 10400.0 + k * 900.0;
        s.nets.push_back({"SPAN_H" + std::to_string(k),
                          {add_pad(3000.0, y), add_pad(15000.0, y), add_pad(29000.0, y)}});
    }
    for (int k = 0; k < 2; ++k) {
        const double x = 13200.0 + k * 1400.0;
        s.nets.push_back({"SPAN_V" + std::to_string(k), {add_pad(x, 3000.0), add_pad(x, 21000.0)}});
    }
    s.extra_structure = ko.str();
    return read_dsn(make_dsn(s));
}

TEST_CASE("rnd_decompose + parallel_endgame: replan, trimmed/removed endgame, second_chance waves, and budget denial",
          "[rnd_endgame][router]") {
    const Board b = make_crowded_1layer_bottleneck_board();

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.rnd_decompose = true;
    o.parallel_endgame = true;
    o.profile_endgame = true;
    o.profile_budget = true;
    o.profile_searches = 8;
    o.self_check = true;
    o.max_iterations = 6;
    o.threads = 1;

    const RouteResult r1 = route_board(b, o);
    check_clean_and_connected(b, r1);

    const PhaseProfile* gr = find_phase(r1, "global route");
    REQUIRE(gr != nullptr);
    CHECK(gr->rnd_regions >= 2);
    CHECK(gr->rnd_portals_placed >= 1);

    // Must have exercised global replan (pass 3 still has conflicts in the pinched 1-track gates).
    CHECK(find_phase(r1, "global replan") != nullptr);

    // Must have exercised multi-net parallel waves in both endgame and second chance.
    const PhaseProfile* eg = find_phase(r1, "endgame");
    const PhaseProfile* sc = find_phase(r1, "second chance");
    REQUIRE(eg != nullptr);
    REQUIRE(sc != nullptr);
    CHECK(eg->parallel_endgame_waves >= 1);
    CHECK(eg->parallel_endgame_nets >= 2);
    CHECK(sc->parallel_endgame_waves >= 1);
    CHECK(sc->parallel_endgame_nets >= 2);

    // Bit-identical across threads = 1 and 4 even with global replan + trimmed/removed + second_chance waves.
    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);

    // Tiny post-negotiation budget exercises budget denial + starved_clear_pass in second_chance_parallel.
    RouterOptions ob = o;
    ob.threads = 1;
    const RouteResult rb1 = run_with_budget(b, ob, 50);
    check_clean_and_connected(b, rb1);
    ob.threads = 4;
    const RouteResult rb4 = run_with_budget(b, ob, 50);
    check_clean_and_connected(b, rb4);
    check_bit_identical(b, rb1, rb4);
}
