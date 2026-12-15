// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 81 / Step MC9 (PR 2 of 2): Fixed-tree RND portal integration into global_router
// and deterministic parallel endgame (settle_conflicts + second_chance) wave tests.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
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

RouteResult run_with_budget(const Board& b, const RouterOptions& raw, long long budget, long long starved_reserve = -1) {
    const RouterOptions o = detail::with_margin(raw);
    grid_router::GridRouter gr(b, o, raw);
    if (starved_reserve >= 0) gr.set_test_starved_reserve(starved_reserve);
    return gr.run(budget);
}

}  // namespace

Board make_crowded_1layer_bottleneck_board();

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
    o.rnd_force_enable = true;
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
    const Board b = make_crowded_1layer_bottleneck_board();

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 1;
    o.parallel_endgame = true;
    o.rnd_decompose = true;
    o.rnd_force_enable = true;
    o.profile_budget = true;
    o.self_check = true;
    o.threads = 1;

    // Tiny post-negotiation budget + positive starved reserve triggers penalised denial AND
    // reserve-funded starved_clear_pass recovery in cleanup second chance.
    const RouteResult r1 = run_with_budget(b, o, 200, 50000);
    check_clean_and_connected(b, r1);

    const PhaseProfile* csc1 = find_phase(r1, "cleanup second chance");
    REQUIRE(csc1 != nullptr);
    const bool has_denied = std::any_of(csc1->budget_units.begin(), csc1->budget_units.end(),
                                        [](const auto& u) { return u.state == PhaseProfile::BudgetUnit::denied; });
    CHECK(has_denied);
    // Reserve-funded recovery spends expansions beyond the exhausted shared pool.
    CHECK(csc1->expansions > csc1->budget_used_after - csc1->budget_used_before);

    for (int t : {4, 8}) {
        RouterOptions ot = o;
        ot.threads = t;
        const RouteResult rt = run_with_budget(b, ot, 200, 50000);
        check_clean_and_connected(b, rt);
        check_bit_identical(b, r1, rt);
    }
}

TEST_CASE("parallel endgame: mid-wave cancellation triggered from worker search-start stops with 0 violations",
          "[rnd_endgame][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/1, /*add_wide_class=*/false);

    std::atomic<bool> work_started{false};

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 1;
    o.parallel_endgame = true;
    o.rnd_decompose = true;
    o.rnd_force_enable = true;
    o.threads = 4;
    o.cancel_poll_ms = 0;
    o.cancel = [&]() { return work_started.load(std::memory_order_acquire); };

    const RouterOptions om = detail::with_margin(o);
    grid_router::GridRouter gr(b, om, o);
    gr.set_test_endgame_worker_hook([&](int) { work_started.store(true, std::memory_order_release); });
    const RouteResult r = gr.run();

    CHECK(work_started.load(std::memory_order_acquire));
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
    o.rnd_force_enable = true;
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

    // Regression (PR #245 thread #6): every admitted budget_unit in a multi-net penalised wave
    // receives its own per-net expansion cost (never 0 for earlier nets + whole wave on back()).
    std::size_t admitted_cnt = 0;
    long long spent_sum = 0;
    for (const auto& u : sc->budget_units) {
        if (u.state != PhaseProfile::BudgetUnit::admitted) continue;
        ++admitted_cnt;
        CHECK(u.spent > 0);
        spent_sum += u.spent;
    }
    CHECK(admitted_cnt >= 2);
    CHECK(spent_sum == sc->budget_used_after - sc->budget_used_before);

    // Bit-identical across threads = 1 and 4 even with global replan + trimmed/removed + second_chance waves.
    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);

    // Regression (PR #245 thread #10): tiny budget + positive starved reserve triggers both
    // BudgetUnit::denied AND reserve-funded starved_clear_pass recovery, 1t == 4t == 8t identical.
    RouterOptions ob = o;
    ob.threads = 1;
    const RouteResult rb1 = run_with_budget(b, ob, 50, 50000);
    check_clean_and_connected(b, rb1);
    const PhaseProfile* csc_b1 = find_phase(rb1, "cleanup second chance");
    REQUIRE(csc_b1 != nullptr);
    CHECK(std::any_of(csc_b1->budget_units.begin(), csc_b1->budget_units.end(),
                      [](const auto& u) { return u.state == PhaseProfile::BudgetUnit::denied; }));
    CHECK(csc_b1->expansions > csc_b1->budget_used_after - csc_b1->budget_used_before);

    for (int t : {4, 8}) {
        ob.threads = t;
        const RouteResult rbt = run_with_budget(b, ob, 50, 50000);
        check_clean_and_connected(b, rbt);
        check_bit_identical(b, rb1, rbt);
    }
}

// Regression (PR #245 thread #1): displaced RND seam portals must be routed as true sequential
// waypoints included in the reconstructed real-pad corridor (never pruned as optional spurs).
TEST_CASE("rnd_decompose: displaced seam portal is traversed by reconstructed global corridor",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 20000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(2);

    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "W" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // Spanning net whose direct horizontal line at y=10000 crosses a large keepout on the
    // vertical seam x=12000, displacing its exact-clearance portal far sideways to y >= 16500
    // (making dist(pad_a, pad_b) < dist(pad_a, portal)).
    s.nets.push_back({"SPAN_DISPLACED", {add_pad(7000.0, 10000.0), add_pad(17000.0, 10000.0)}});

    // Local anchor nets on left and right halves so Median split lands cleanly at x=12000.
    for (int k = 0; k < 4; ++k) {
        const double y = 2500.0 + k * 1400.0;
        s.nets.push_back({"L_" + std::to_string(k), {add_pad(2500.0, y), add_pad(5500.0, y)}});
        s.nets.push_back({"R_" + std::to_string(k), {add_pad(18500.0, y), add_pad(21500.0, y)}});
    }

    // Large keepout along the central vertical seam x in [11200, 12800], y in [4000, 15800]
    // forcing the seam portal for SPAN_DISPLACED far north (or south) of the direct line.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 11200 4000 12800 4000 12800 15800 11200 15800))\n"
        "    (keepout \"\" (polygon B.Cu 0 11200 4000 12800 4000 12800 15800 11200 15800))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.rnd_decompose = true;
    o.rnd_force_enable = true;
    o.self_check = true;
    o.threads = 1;

    const RouterOptions om = detail::with_margin(o);
    grid_router::GridRouter gr(b, om, o);
    const RouteResult r1 = gr.run();
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed == r1.connections);

    const RndDecomposition& decomp = gr.test_rnd_decomp();
    REQUIRE(decomp.activated);
    REQUIRE_FALSE(decomp.portals.empty());

    const detail::GlobalNetRoute* span_route = gr.test_global_route_of(0);
    REQUIRE(span_route != nullptr);
    REQUIRE(span_route->pad_paths.size() == 2);
    REQUIRE_FALSE(span_route->pad_paths[1].empty());

    // Every portal allocated to SPAN_DISPLACED (net 0) must appear on its reconstructed pad_paths[1].
    const detail::GlobalGraph& gg = gr.test_global_graph();
    const int cf = gr.test_coarse_factor();
    int checked_portals = 0;
    for (const auto& pt : decomp.portals) {
        if (pt.net != 0) continue;
        // Confirm the portal truly was displaced off the direct y=10000 line.
        CHECK(std::abs(pt.pos.y - 10000.0) > 4000.0);
        const int px = std::clamp(gr.test_to_cx(pt.pos.x) / cf, 0, gg.nx - 1);
        const int py = std::clamp(gr.test_to_cy(pt.pos.y) / cf, 0, gg.ny - 1);
        const int pl = std::clamp(pt.layer, 0, gg.nl - 1);
        const int pnode = static_cast<int>(gg.nidx(pl, px, py));
        const auto& ppath = span_route->pad_paths[1];
        CHECK(std::find(ppath.begin(), ppath.end(), pnode) != ppath.end());
        ++checked_portals;
    }
    CHECK(checked_portals >= 1);

    // Determinism across 1t == 4t == 8t.
    for (int t : {4, 8}) {
        RouterOptions ot = o;
        ot.threads = t;
        const RouteResult rt = route_board(b, ot);
        check_clean_and_connected(b, rt);
        check_bit_identical(b, r1, rt);
    }
}

// Regression (PR #245 thread #2): PagedScratchInput::worker_heur must be set when
// parallel_endgame or rnd_decompose is active so the worker cap budgets per-worker heuristic tables.
TEST_CASE("parallel_endgame and rnd_decompose: scratch planner charges worker_heur in worker cap",
          "[rnd_endgame][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/2, /*add_wide_class=*/false);

    RouterOptions base;
    base.edge_clearance_um = 300;
    base.grid_um = 200;
    base.threads = 16;
    base.max_iterations = 1;
    // Small budget so worker_heur=true vs worker_heur=false differentiates the flat/paged plan.
    base.max_scratch_mb = 4.0;

    RouterOptions wb = base;
    wb.wide_batch = true;
    const RouteResult r_wb = route_board(b, wb);

    RouterOptions pe = base;
    pe.parallel_endgame = true;
    const RouteResult r_pe = route_board(b, pe);

    RouterOptions rd = base;
    rd.rnd_decompose = true;
    const RouteResult r_rd = route_board(b, rd);

    // Both new options must produce the exact same worker_heur-budgeted worker cap & scratch mode as wide_batch.
    CHECK(r_pe.workers == r_wb.workers);
    CHECK(r_rd.workers == r_wb.workers);
    CHECK(r_pe.scratch_tiles.scratch_mode == r_wb.scratch_tiles.scratch_mode);
    CHECK(r_rd.scratch_tiles.scratch_mode == r_wb.scratch_tiles.scratch_mode);
}

// Regression (PR #245 thread #3): calibrated RND size gates stay active in production
// (`rnd_force_enable == false`) so small boards incur zero tree/portal overhead.
TEST_CASE("rnd_decompose: preserves calibrated size gates unless rnd_force_enable is set",
          "[rnd_endgame][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/2, /*add_wide_class=*/false);

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.rnd_decompose = true;
    o.rnd_force_enable = false;  // production default
    o.threads = 1;

    const RouteResult r_prod = route_board(b, o);
    check_clean_and_connected(b, r_prod);
    const PhaseProfile* gr_prod = find_phase(r_prod, "global route");
    REQUIRE(gr_prod != nullptr);
    CHECK(gr_prod->rnd_regions == 0);
    CHECK(gr_prod->rnd_portals_placed == 0);

    o.rnd_force_enable = true;  // test-only override
    const RouteResult r_test = route_board(b, o);
    check_clean_and_connected(b, r_test);
    const PhaseProfile* gr_test = find_phase(r_test, "global route");
    REQUIRE(gr_test != nullptr);
    CHECK(gr_test->rnd_regions >= 2);
    CHECK(gr_test->rnd_portals_placed >= 1);
}

// Regression (PR #245 thread #4): RND tree and portal construction poll cancellation promptly.
TEST_CASE("rnd_decompose: build_rnd_tree and decompose_board_rnd honor stop predicate",
          "[rnd_endgame][rnd_tree][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/2, /*add_wide_class=*/false);
    RouterOptions ro;
    ro.edge_clearance_um = 300;
    RndOptions rnd_opt;
    rnd_opt.force_enable = true;

    // Immediate stop in build_rnd_tree.
    const RndRegionTree empty_tree = build_rnd_tree(b, rnd_opt, [] { return true; });
    CHECK(empty_tree.empty());

    // Stop mid-tree-build (after 2 node polls).
    int tree_polls = 0;
    const RndRegionTree cut_tree = build_rnd_tree(b, rnd_opt, [&] { return ++tree_polls >= 2; });
    CHECK(cut_tree.empty());

    // Stop mid-portal-scan inside decompose_board_rnd.
    int decomp_polls = 0;
    const RndDecomposition cut_decomp = decompose_board_rnd(b, ro, rnd_opt, [&] { return ++decomp_polls >= 15; });
    CHECK_FALSE(cut_decomp.activated);
    CHECK(cut_decomp.stats.deactivation_reason == "cancelled");

    // End-to-end cancellation inside decompose_board_rnd() during "global route" stops promptly
    // with 0 violations and leaves RND inactive.
    std::atomic<int> gpolls{0};
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.rnd_decompose = true;
    o.rnd_force_enable = true;
    o.cancel_poll_ms = 0;
    o.cancel = [&]() { return gpolls.fetch_add(1, std::memory_order_relaxed) >= 6; };
    const RouteResult r = route_board(b, o);
    CHECK(r.stopped_early);
    const PhaseProfile* gr = find_phase(r, "global route");
    REQUIRE(gr != nullptr);
    CHECK(gr->rnd_regions == 0);
    CHECK(gr->rnd_portals_placed == 0);
    RouterOptions vo;
    vo.edge_clearance_um = 300;
    CHECK(verify_routes(b, r, vo).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
}

// Regression (PR #245 thread #7): penalised second_chance_parallel retries narrow nets rejected
// by a wider net's reverse clearance with those cells forbidden inside the overlay.
TEST_CASE("parallel endgame: second_chance_parallel retries reverse-clearance conflicts with forbid rounds",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.width = 160;
    s.clearance = 160;
    s.extra_library = small_pad_lib(1);

    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "R" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // Wide high-clearance net forming a horizontal fence at y=6000 with a gap next to a keepout
    // that passes the narrow net's forward clearance yet falls inside the wide net's reverse
    // clearance; a clean detour exists further to the right.
    s.nets.push_back({"WIDE", {add_pad(3000, 6000), add_pad(8600, 6000)}});
    // Narrow net crossing vertically through y=6000: direct path near x=9400 enters WIDE's
    // reverse clearance disk, while x >= 11000 is completely clear.
    s.nets.push_back({"NARROW", {add_pad(8000, 2600), add_pad(8000, 9400)}});
    s.classes = "    (class hv WIDE (rule (width 400) (clearance 700)))\n";
    // Keepout on the left so NARROW cannot bypass to the left of WIDE, and a narrow keepout
    // post on the right creating a tempting reverse-clearance trap right beside WIDE's right end.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 0 5400 2200 5400 2200 6600 0 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 10000 5400 12000 5400 12000 6600 10000 6600))\n";
    const Board b = read_dsn(make_dsn(s));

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

    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);
}

// Regression (PR #245 threads #5, #8, #9):
// - Singleton disjoint wave stays singleton when all remaining incomplete nets overlap (#9).
// - Higher-index 3-pad net captures full candidate detour box BEFORE keep_clean_part() (#8).
// - Deferred retry candidate enters `denied` and reserve recovery if penalised budget runs out (#5).
TEST_CASE("parallel endgame: disjoint singleton wave, pre-keep_clean_part box capture, and deferred retry denial",
          "[rnd_endgame][router]") {
    // Part A (#9): 3 incomplete nets whose pad boxes all mutually overlap in one pocket.
    {
        BoardSpec s;
        s.w = 14000;
        s.h = 12000;
        s.layers = 1;
        s.with_via = false;
        s.width = 200;
        s.clearance = 200;
        s.extra_library = small_pad_lib(1);
        int cid = 0;
        auto add_pad = [&](double x, double y) -> std::string {
            const std::string ref = "S" + std::to_string(++cid);
            s.comps.push_back({"P1", ref, x, y});
            return ref + "-1";
        };
        // Pinched 1-track pocket with 3 overlapping nets whose pad boxes all overlap.
        s.nets.push_back({"OV0", {add_pad(5200, 3200), add_pad(5200, 8800)}});
        s.nets.push_back({"OV1", {add_pad(7000, 3200), add_pad(7000, 8800)}});
        s.nets.push_back({"OV2", {add_pad(8800, 3200), add_pad(8800, 8800)}});
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 2000 5400 6550 5400 6550 6600 2000 6600))\n"
            "    (keepout \"\" (polygon F.Cu 0 7450 5400 12000 5400 12000 6600 7450 6600))\n"
            "    (keepout \"\" (polygon F.Cu 0 2000 1600 2600 1600 2600 10400 2000 10400))\n"
            "    (keepout \"\" (polygon F.Cu 0 11400 1600 12000 1600 12000 10400 11400 10400))\n"
            "    (keepout \"\" (polygon F.Cu 0 2000 1600 12000 1600 12000 2200 2000 2200))\n"
            "    (keepout \"\" (polygon F.Cu 0 2000 9800 12000 9800 12000 10400 2000 10400))\n";
        const Board b = read_dsn(make_dsn(s));

        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 200;
        o.max_iterations = 1;
        o.parallel_endgame = true;
        o.self_check = true;
        o.threads = 1;
        const RouteResult r1 = route_board(b, o);
        check_clean_and_connected(b, r1);
        const PhaseProfile* sc = find_phase(r1, "second chance");
        REQUIRE(sc != nullptr);
        // Every wave on mutually overlapping candidates must stay a singleton wave (waves == nets).
        CHECK(sc->parallel_endgame_waves >= 1);
        CHECK(sc->parallel_endgame_waves == sc->parallel_endgame_nets);

        o.threads = 4;
        const RouteResult r4 = route_board(b, o);
        check_clean_and_connected(b, r4);
        check_bit_identical(b, r1, r4);
    }

    // Part B (#8 & #5): 2 spatially disjoint nets (N0 2-pad left, N1 3-pad right with a local
    // clean seed on bottom-right) compete for a 1-track center slot in second_chance_parallel;
    // N1's detour box must be captured before keep_clean_part() so interference is detected and
    // retried cleanly (and under tight budget, the unfinished retry enters `denied` + reserve).
    {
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
            const std::string ref = "M" + std::to_string(++cid);
            s.comps.push_back({"P1", ref, x, y});
            return ref + "-1";
        };
        s.nets.push_back({"N0", {add_pad(10500, 3000), add_pad(10500, 13000)}});
        // 3-pad net N1: pads 0 & 1 form a clean local seed on the bottom-right, pad 2 crosses up.
        s.nets.push_back({"N1", {add_pad(17500, 3000), add_pad(19500, 3000), add_pad(17500, 13000)}});
        s.nets.push_back({"BL0", {add_pad(2400, 8000), add_pad(10500, 8000), add_pad(12000, 8000)}});
        s.nets.push_back({"BL1", {add_pad(16000, 8000), add_pad(17500, 8000), add_pad(25600, 8000)}});
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 12300 7200 13550 7200 13550 8800 12300 8800))\n"
            "    (keepout \"\" (polygon F.Cu 0 14450 7200 15700 7200 15700 8800 14450 8800))\n";
        const Board b = read_dsn(make_dsn(s));

        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 200;
        o.max_iterations = 1;
        o.parallel_endgame = true;
        o.profile_budget = true;
        o.self_check = true;
        o.threads = 1;

        const RouteResult r1 = route_board(b, o);
        check_clean_and_connected(b, r1);
        CHECK(r1.connections_routed == r1.connections);

        o.threads = 4;
        const RouteResult r4 = route_board(b, o);
        check_clean_and_connected(b, r4);
        check_bit_identical(b, r1, r4);

        // Tight budget + reserve: verify clean deterministic behavior when budget runs low.
        o.threads = 1;
        const RouteResult rb1 = run_with_budget(b, o, 1, 50000);
        check_clean_and_connected(b, rb1);
        o.threads = 4;
        const RouteResult rb4 = run_with_budget(b, o, 1, 50000);
        check_clean_and_connected(b, rb4);
        check_bit_identical(b, rb1, rb4);
    }
}

// Direct unit coverage for GlobalRouter ordered waypoint routing: forward orientation,
// pad_rep group matching, cut-bridge fallback, blocked-waypoint fallback, and non-RND replan.
TEST_CASE("GlobalRouter: waypoint_conns forward, pad_rep group, cut-bridge, and blocked fallback",
          "[rnd_endgame][global]") {
    detail::GlobalGraph g;
    g.nl = 1;
    g.nx = 8;
    g.ny = 6;
    g.cell_um = 1000.0;
    const std::size_t n = g.node_count();
    g.cap_x.assign(n, 4.0f);
    g.cap_y.assign(n, 4.0f);
    g.cap_v.assign(g.plane_cells(), 0.0f);
    g.layer_h_cost.assign(1, 1.0f);
    g.layer_v_cost.assign(1, 1.0f);
    // Seal cell (7, 5) behind solid walls (-1) so any waypoint leg targeting (7, 5) fails cleanly.
    g.cap_x[g.nidx(0, 6, 5)] = -1.0f;
    g.cap_y[g.nidx(0, 7, 4)] = -1.0f;

    auto node = [&](int x, int y) { return static_cast<int>(g.nidx(0, x, y)); };

    // Net 0: forward-oriented match (pad_a == best == 1, pad_b == 0 in tree) + pad_rep grouping.
    detail::GlobalNetInput n0;
    n0.net_id = 0;
    n0.allow_via = false;
    n0.pad_cells = {{node(0, 0)}, {node(4, 0)}, {node(0, 1)}};
    n0.pad_pos = {{0.0, 0.0}, {4000.0, 0.0}, {0.0, 1000.0}};
    n0.pad_rep = {0, 1, 0};  // pads 0 and 2 share existing-copper group 0
    const int wp_fwd = node(2, 4);
    n0.waypoint_conns.push_back({/*pad_a=*/1, /*pad_b=*/2, {wp_fwd}});

    // Net 1: 3-pad cut-bridge fallback (pad 1 is nearest to pad 0, while waypoint connects pad 2 to pad 0).
    detail::GlobalNetInput n1;
    n1.net_id = 1;
    n1.allow_via = false;
    n1.pad_cells = {{node(0, 2)}, {node(2, 2)}, {node(5, 2)}};
    n1.pad_pos = {{0.0, 2000.0}, {2000.0, 2000.0}, {5000.0, 2000.0}};
    const int wp_bridge = node(3, 5);
    n1.waypoint_conns.push_back({/*pad_a=*/2, /*pad_b=*/0, {wp_bridge}});

    // Net 2: unreachable waypoint (7, 5) triggers chain_ok=false and falls back to direct coarse search.
    detail::GlobalNetInput n2;
    n2.net_id = 2;
    n2.allow_via = false;
    n2.pad_cells = {{node(1, 3)}, {node(5, 3)}};
    n2.pad_pos = {{1000.0, 3000.0}, {5000.0, 3000.0}};
    n2.waypoint_conns.push_back({/*pad_a=*/0, /*pad_b=*/1, {node(7, 5)}});

    detail::GlobalRouter gr;
    gr.init(g);
    const std::vector<detail::GlobalNetInput> nets{n0, n1, n2};
    const long long exp = gr.route_all(nets, {0, 1, 2}, /*max_passes=*/2);
    CHECK(exp > 0);

    const detail::GlobalNetRoute* r0 = gr.route_of(0);
    REQUIRE(r0 != nullptr);
    CHECK(std::find(r0->all_cells.begin(), r0->all_cells.end(), wp_fwd) != r0->all_cells.end());

    const detail::GlobalNetRoute* r1 = gr.route_of(1);
    REQUIRE(r1 != nullptr);
    CHECK(std::find(r1->all_cells.begin(), r1->all_cells.end(), wp_bridge) != r1->all_cells.end());

    const detail::GlobalNetRoute* r2 = gr.route_of(2);
    REQUIRE(r2 != nullptr);
    REQUIRE(r2->pad_paths.size() == 2);
    CHECK_FALSE(r2->pad_paths[1].empty());

    // Also exercise GridRouter global replan without rnd_decompose (RndGlobalRouter::replan !use_rnd_inputs).
    const Board b = make_multi_region_contested_board(/*layers=*/2, /*add_wide_class=*/false);
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.rnd_decompose = false;
    o.max_iterations = 8;
    o.threads = 1;
    const RouteResult res = route_board(b, o);
    check_clean_and_connected(b, res);
}

// Regression (PR #245 thread #7): reverse_conflict_board (1-layer & 2-layer with via) exercises
// ov_bar_reverse_conflicts() and forbid retry rounds inside penalised second_chance_parallel().
TEST_CASE("parallel endgame: reverse_conflict_board exercises ov_bar_reverse_conflicts and forbid retries",
          "[rnd_endgame][router]") {
    const Board b1 = read_dsn(make_dsn(krtest::reverse_conflict_board(6000.0)));
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 50;
    o.max_iterations = 2;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.self_check = true;
    o.threads = 1;

    const RouteResult r1 = route_board(b1, o);
    check_clean_and_connected(b1, r1);
    CHECK(r1.connections_routed == r1.connections);

    o.threads = 4;
    const RouteResult r4 = route_board(b1, o);
    check_clean_and_connected(b1, r4);
    check_bit_identical(b1, r1, r4);

    // Starved reserve recovery with parallel_endgame on reverse_conflict_board.
    o.threads = 1;
    const RouteResult rs1 = run_with_budget(b1, o, 0, 5'000'000);
    check_clean_and_connected(b1, rs1);
    CHECK(rs1.connections_routed == rs1.connections);
    o.threads = 4;
    const RouteResult rs4 = run_with_budget(b1, o, 0, 5'000'000);
    check_clean_and_connected(b1, rs4);
    check_bit_identical(b1, rs1, rs4);

    // 2-layer variant where wide net W drops a via right beside the detour seam so
    // ov_bar_reverse_conflicts() also exercises its via-hit detection path.
    {
        BoardSpec s = krtest::reverse_conflict_board(4000.0);
        s.layers = 2;
        s.with_via = true;
        s.extra_library =
            "    (image TPs (pin Small 1 0 0))\n    (padstack Small (shape (circle F.Cu 250)) (attach off))\n"
            "    (image TPwF (pin TinyF 1 0 0))\n    (padstack TinyF (shape (circle F.Cu 60)) (attach off))\n"
            "    (image TPwB (pin TinyB 1 0 0))\n    (padstack TinyB (shape (circle B.Cu 60)) (attach off))\n";
        s.comps = {{"TPwF", "W1", 36000, 5000},
                   {"TPwB", "W2", 36000, 9000},
                   {"TPwF", "W3", 36000, 7000},
                   {"TPs", "T1", 5000, 5000},
                   {"TPs", "T2", 5000, 9000}};
        // Block B.Cu across the board so T must stay on F.Cu and detour beside W's F.Cu+via copper.
        s.extra_structure +=
            "    (keepout \"\" (polygon B.Cu 0 -10 -10 34500 -10 34500 14010 -10 14010))\n"
            "    (keepout \"\" (polygon B.Cu 0 37500 -10 40010 -10 40010 14010 37500 14010))\n";
        const Board b2 = read_dsn(make_dsn(s));
        RouterOptions o2 = o;
        o2.grid_um = 100;
        o2.threads = 1;
        const RouteResult r2a = route_board(b2, o2);
        check_clean_and_connected(b2, r2a);
        o2.threads = 4;
        const RouteResult r2b = route_board(b2, o2);
        check_clean_and_connected(b2, r2b);
        check_bit_identical(b2, r2a, r2b);
    }
}

// Regression (PR #245 threads #5 & #8): two spatially disjoint nets (SC0 left, SC1 3-pad right
// with a clean local seed) sit > 120 cells from the sole 1-track slot so hard search (m=120)
// cannot reach it; both collide in the SAME penalised second_chance_parallel wave through the
// slot. Exercises eval_endgame_net build_trim, cbx capture before keep_clean_part(), wave-conflict
// rollback + deferral into retry, and denied-retry recording when penalised budget runs out.
TEST_CASE("parallel endgame: second_chance_parallel wave collision defers retry and denies on budget exhaustion",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 34000;
    s.h = 10000;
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

    // At grid_um=100, fallback_window hard reach is m=120 cells (12.0 mm).
    // SC0 (x=800..2000), SC1 (x=30800..32000), and SC2 (x=800..2000) are all 3-pad nets with
    // clean local seeds (pads 0-1) >= 15.0 mm (> 120 cells) from the sole 1-track slot at x=17000.
    // 4-pad (3-conn) blockers BL0 and BL1 span y=5000 on the left/right edges so during negotiate()
    // SC0/SC1/SC2 cross BL0/BL1 straight across instead of occupying x=17000; hard settle_conflicts
    // trims all three to their local seeds (leaving x=17000 empty); hard second_chance cannot reach
    // x=17000; then SC0 and SC1 enter penalised pass 2 in the SAME wave and collide at x=17000!
    // SC2 overlaps SC0's widened seed box so it sits in wave 2 and exercises outer deny_unused().
    s.nets.push_back({"SC0", {add_pad(2000, 3500), add_pad(800, 3500), add_pad(2000, 6500)}});
    s.nets.push_back({"SC1", {add_pad(32000, 3500), add_pad(30800, 3500), add_pad(32000, 6500)}});
    s.nets.push_back({"SC2", {add_pad(2000, 2900), add_pad(800, 2900), add_pad(2000, 7100)}});
    s.nets.push_back({"BL0", {add_pad(400, 5000), add_pad(1600, 5000), add_pad(2800, 5000), add_pad(4200, 5000)}});
    s.nets.push_back({"BL1", {add_pad(29800, 5000), add_pad(31200, 5000), add_pad(32400, 5000), add_pad(33600, 5000)}});
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 4600 4500 16550 4500 16550 5500 4600 5500))\n"
        "    (keepout \"\" (polygon F.Cu 0 17450 4500 29400 4500 29400 5500 17450 5500))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 100;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.profile_budget = true;
    o.profile_endgame = true;
    o.self_check = true;
    o.threads = 1;

    const RouteResult r1 = route_board(b, o);
    check_clean_and_connected(b, r1);
    const PhaseProfile* sc = find_phase(r1, "second chance");
    REQUIRE(sc != nullptr);
    CHECK(sc->parallel_endgame_conflicts_deferred >= 1);

    o.threads = 4;
    o.pool_shuffle = 1;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);

    // Tight penalised budget (shared_limit=1): wave 1 round 0 runs SC0 + SC1, exhausts budget,
    // and defers SC1 to retry_round=1 -> run_sc_wave records unfinished deferred SC1 as denied,
    // sets starved=true, outer loop denies remaining wave 2 net SC2, and reserve recovers cleanly!
    o.pool_shuffle = 0;
    o.threads = 1;
    const RouteResult rp1 = run_with_budget(b, o, 1, 50000);
    check_clean_and_connected(b, rp1);
    const PhaseProfile* psc = find_phase(rp1, "second chance");
    REQUIRE(psc != nullptr);
    int denied_sc = 0;
    for (const auto& u : psc->budget_units)
        if (u.state == PhaseProfile::BudgetUnit::denied) ++denied_sc;
    CHECK(denied_sc >= 2);
    o.threads = 4;
    const RouteResult rp4 = run_with_budget(b, o, 1, 50000);
    check_clean_and_connected(b, rp4);
    check_bit_identical(b, rp1, rp4);
}

// Regression: eval_endgame_net trims a partially-clean 3-pad net cleanly when its remaining pad
// sits behind a sealed blocker pocket so neither seeded nor whole re-route can connect cleanly.
TEST_CASE("parallel endgame: eval_endgame_net trims partially blocked 3-pad net cleanly",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(1);
    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "T" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // 3-pad net M: pads 0-1 connect cleanly on the left; pad 2 is inside a sealed box whose only
    // opening is spanned by multi-connection blocker net B (so B wins endgame priority and M
    // must trim to its clean 0-1 seed).
    s.nets.push_back({"M", {add_pad(2800, 4000), add_pad(2800, 8000), add_pad(13500, 6000)}});
    s.nets.push_back({"B", {add_pad(9000, 2200), add_pad(9000, 5200), add_pad(9000, 6800), add_pad(9000, 9800)}});
    // Keepout wall flush against x=9000 (where B sits) so no clean bypass exists around B into pad 2.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 9200 -10 10200 -10 10200 5400 9200 5400))\n"
        "    (keepout \"\" (polygon F.Cu 0 9200 6600 10200 6600 10200 12010 9200 12010))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 2;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.self_check = true;
    o.threads = 1;

    const RouteResult r1 = route_board(b, o);
    check_clean_and_connected(b, r1);
    // B's 3 connections and M's clean trimmed leg 0-1 are preserved with 0 violations.
    CHECK(r1.connections_routed >= 4);

    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);

    // Mid-wave cancel on a net with a clean partial seed exercises eval_endgame_net's build_trim
    // path so the clean seed is preserved rather than discarded when time runs out.
    std::atomic<bool> trim_cancel{false};
    RouterOptions oc = o;
    oc.threads = 1;
    oc.cancel_poll_ms = 0;
    oc.cancel = [&]() { return trim_cancel.load(std::memory_order_acquire); };
    const RouterOptions ocm = detail::with_margin(oc);
    grid_router::GridRouter gr(b, ocm, oc);
    gr.set_test_endgame_worker_hook([&](int /*net*/) { trim_cancel.store(true, std::memory_order_release); });
    const RouteResult rc = gr.run();
    CHECK(rc.stopped_early);
    RouterOptions vo;
    vo.edge_clearance_um = 300;
    CHECK(verify_routes(b, rc, vo).empty());
    CHECK(rc.nets_dropped_by_verifier == 0);
}
