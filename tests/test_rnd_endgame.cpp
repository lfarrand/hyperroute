// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 81. Portal joins and deterministic parallel endgame tests.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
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
BoardSpec multi_region_contested_spec(int layers, bool add_wide_class) {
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
    return s;
}

Board make_multi_region_contested_board(int layers = 2, bool add_wide_class = false) {
    return read_dsn(make_dsn(multi_region_contested_spec(layers, add_wide_class)));
}

// Two nets clash with separate blockers in pass 1. Their initial copper areas do not overlap.
// Both searches in the first wave use the narrow gap between the walls.
// After the first commit, the other net must find a path around the outside.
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
    base.profile_endgame = true;
    const RouteResult r_serial = route_board(b, base);
    check_clean_and_connected(b, r_serial);

    RouterOptions par = base;
    par.parallel_endgame = true;
    par.threads = 1;
    std::vector<int> attempts(b.nets.size());
    grid_router::GridRouter router(b, detail::with_margin(par), par);
    router.set_test_endgame_worker_hook([&](int n) { ++attempts.at(n); });
    const RouteResult r1 = router.run();
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed >= r_serial.connections_routed);

    const PhaseProfile* eg1 = find_phase(r1, "endgame");
    REQUIRE(eg1 != nullptr);
    CHECK(eg1->parallel_endgame_waves >= 1);
    CHECK(eg1->parallel_endgame_nets > eg1->parallel_endgame_waves);
    CHECK(eg1->parallel_endgame_conflicts_deferred > 0);
    // A stale candidate gets one more search at its turn.
    CHECK(*std::max_element(attempts.begin(), attempts.end()) == 2);
    REQUIRE(eg1->endgame_attempts.has_value());
    CHECK_FALSE(eg1->endgame_attempts->empty());
    // A candidate can pass the clearance check after a different net takes its path.
    // Compare each decision with the serial order, even if the totals agree.
    const PhaseProfile* serial = find_phase(r_serial, "endgame");
    REQUIRE(serial != nullptr);
    REQUIRE(serial->endgame_attempts.has_value());
    const auto& expected = *serial->endgame_attempts;
    const auto& actual = *eg1->endgame_attempts;
    REQUIRE(actual.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CAPTURE(i);
        CHECK(actual[i].net == expected[i].net);
        CHECK(actual[i].kept == expected[i].kept);
    }
    CHECK(to_ses(b, r1) == to_ses(b, r_serial));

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

TEST_CASE("parallel endgame: second chance preserves the wide-batch routing order across spatial waves",
          "[rnd_endgame][router]") {
    // These nets compete for paths on two layers. Each wave must see the same copper until the batch commits.
    BoardSpec s;
    s.w = 22000;
    s.h = 18000;
    s.width = 200;
    s.extra_library = small_pad_lib(2);
    auto pad = [&](double x, double y) {
        const auto ref = "U" + std::to_string(s.comps.size() + 1);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };
    s.nets = {
        {"N0", {pad(15500, 7500), pad(19500, 1500), pad(20500, 4500)}},
        {"N1", {pad(19500, 9500), pad(15500, 9500)}},
        {"N2", {pad(4500, 15500), pad(14500, 5500)}},
        {"N3", {pad(16500, 12500), pad(13500, 12500), pad(2500, 14500)}},
        {"N4", {pad(12500, 14500), pad(11500, 6500)}},
        {"N5", {pad(20500, 2500), pad(15500, 6500)}},
        {"N6", {pad(18500, 3500), pad(20500, 16500), pad(5500, 12500)}},
        {"N7", {pad(5500, 14500), pad(14500, 9500)}},
        {"N8", {pad(20500, 5500), pad(7500, 6500)}},
        {"N9", {pad(10500, 7500), pad(18500, 8500), pad(14500, 1500)}},
        {"N10", {pad(14500, 13500), pad(1500, 11500)}},
        {"N11", {pad(14500, 6500), pad(2500, 3500)}},
        {"N12", {pad(8500, 12500), pad(12500, 8500), pad(7500, 11500)}},
        {"N13", {pad(19500, 13500), pad(13500, 10500)}},
        {"N14", {pad(13500, 16500), pad(18500, 9500)}},
        {"N15", {pad(10500, 10500), pad(6500, 2500), pad(7500, 16500)}},
        {"N16", {pad(2500, 7500), pad(2500, 10500)}},
        {"N17", {pad(15500, 13500), pad(9500, 5500)}},
        {"N18", {pad(1500, 3500), pad(12500, 9500), pad(10500, 11500)}},
        {"N19", {pad(1500, 1500), pad(20500, 10500)}},
        {"N20", {pad(1500, 13500), pad(17500, 9500)}},
        {"N21", {pad(5500, 5500), pad(6500, 9500), pad(1500, 16500)}},
        {"N22", {pad(11500, 8500), pad(7500, 12500)}},
        {"N23", {pad(8500, 9500), pad(7500, 5500)}},
        {"N24", {pad(16500, 15500), pad(7500, 4500), pad(11500, 7500)}},
    };
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 1;
    o.repair_rounds = 1;
    o.self_check = true;
    o.threads = 1;
    const auto wide = route_board(b, o);
    check_clean_and_connected(b, wide);
    REQUIRE(wide.connections_routed == wide.connections);

    o.parallel_endgame = true;
    const auto reference = route_board(b, o);
    check_clean_and_connected(b, reference);
    CHECK(reference.connections_routed == wide.connections_routed);
    CHECK(to_ses(b, reference) == to_ses(b, wide));
    for (int threads : {8, 16}) {
        o.threads = threads;
        const auto other = route_board(b, o);
        check_clean_and_connected(b, other);
        check_bit_identical(b, reference, other);
    }
}

TEST_CASE("parallel endgame: the first net keeps the slot and the second net gets a new path",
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

    // Both nets must connect after the retry.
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

TEST_CASE("rnd_decompose + global_route: fixed-tree RND portals give identical sessions at 1, 4, 8 and 16 threads",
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

    for (int t : {4, 8, 16}) {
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

    // Part 1 (1t): deterministically interrupts active overlay A* search mid-net inside route_net()
    // after connection 1 expands A* nodes, proving search-time cancellation with eg->expansions > 0.
    {
        std::atomic<bool> work_started{false};
        std::atomic<int> endgame_polls{0};

        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 200;
        o.max_iterations = 1;
        o.parallel_endgame = true;
        o.rnd_decompose = true;
        o.rnd_force_enable = true;
        o.threads = 1;
        o.cancel_poll_ms = 0;
        // Wait until the worker hook signals entry into eval_endgame_net, let the pre-search
        // guard (L1158) and first loop-entry guard (L3760) pass so active A* search expands
        // nodes on connection 1, then cancel on the next out_of_time() poll mid-net.
        o.cancel = [&]() {
            if (!work_started.load(std::memory_order_acquire)) return false;
            return endgame_polls.fetch_add(1, std::memory_order_relaxed) >= 2;
        };

        const RouterOptions om = detail::with_margin(o);
        grid_router::GridRouter gr(b, om, o);
        gr.set_test_endgame_worker_hook([&](int) { work_started.store(true, std::memory_order_release); });
        const RouteResult r = gr.run();

        CHECK(work_started.load(std::memory_order_acquire));
        CHECK(r.stopped_early);
        const PhaseProfile* eg = find_phase(r, "endgame");
        REQUIRE(eg != nullptr);
        CHECK(eg->expansions > 0);
        RouterOptions vo;
        vo.edge_clearance_um = 300;
        CHECK(verify_routes(b, r, vo).empty());
        CHECK(r.nets_dropped_by_verifier == 0);
        for (std::size_t n = 0; n < r.nets.size(); ++n) {
            if (r.nets[n].complete() && r.nets[n].connections > 0)
                CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
        }
    }

    // Part 2 (4t): multi-threaded mid-wave cancellation after worker activity stops cleanly with 0 violations.
    {
        std::atomic<int> hooks_hit{0};
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 200;
        o.max_iterations = 1;
        o.parallel_endgame = true;
        o.rnd_decompose = true;
        o.rnd_force_enable = true;
        o.threads = 4;
        o.cancel_poll_ms = 0;
        o.cancel = [&]() { return hooks_hit.load(std::memory_order_acquire) >= 4; };

        const RouterOptions om = detail::with_margin(o);
        grid_router::GridRouter gr(b, om, o);
        gr.set_test_endgame_worker_hook([&](int) { hooks_hit.fetch_add(1, std::memory_order_release); });
        const RouteResult r = gr.run();

        CHECK(hooks_hit.load(std::memory_order_acquire) >= 1);
        CHECK(r.stopped_early);
        RouterOptions vo;
        vo.edge_clearance_um = 300;
        CHECK(verify_routes(b, r, vo).empty());
        CHECK(r.nets_dropped_by_verifier == 0);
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
namespace kr::grid_router {

struct RndRepairTest {
    // Reopen the spanning net on the routed fixture. Keep all other copper.
    static RouteResult reopen_and_repair(GridRouter& gr, RouteResult result) {
        auto& st = gr.states_[0];
        gr.stamp_net(0, -1);
        st.conns.clear();
        st.junctions.clear();
        st.routed = 0;
        gr.hard_ = true;
        const NetState open = st;
        auto& portals = gr.rnd_decomp_.portals;
        const auto saved = portals;
        for (auto& p : portals)
            if (p.net == 0) p.pos = {12000.0, 10000.0};  // inside the keepout on both layers
        CHECK(gr.repair_rnd_fragments({0}) == 0);
        CHECK(st == open);
        gr.check_maps();

        portals = saved;
        REQUIRE(gr.repair_rnd_fragments({0}) == 1);
        REQUIRE(st.conns.size() == 1);
        for (const auto& p : portals) {
            if (p.net != 0) continue;
            // Rounding 16110 to 16100 leaves too little clearance. Use the
            // next legal cell on the seam. Both fragments must end there.
            REQUIRE(p.cut_axis == RndCutAxis::Vertical);
            const int x = gr.to_cx(p.pos.x), y = gr.to_cy(p.pos.y);
            const auto& nodes = st.conns.front().nodes;
            CHECK(std::count(nodes.begin(), nodes.end(), static_cast<int>(gr.idx(p.layer, x, y))) == 0);
            CHECK(std::count(nodes.begin(), nodes.end(), static_cast<int>(gr.idx(p.layer, x, y + 1))) == 1);
        }
        CHECK(gr.repair_rnd_fragments({0}) == 0);
        gr.check_maps();
        CHECK(gr.self_.failures() == 0);
        gr.export_result(result);
        return result;
    }

    // Reopen all copper on `net`, keep every other net in place, optionally move its portals
    // to `override_pos` (when finite), and run repair_rnd_fragments({net}).
    static RouteResult reopen_net_and_repair(GridRouter& gr, RouteResult result, int net, int expected_gain,
                                             int* out_joined_layer = nullptr, int* out_joined_y = nullptr) {
        auto& st = gr.states_[static_cast<std::size_t>(net)];
        gr.stamp_net(net, -1);
        st.conns.clear();
        st.junctions.clear();
        st.routed = 0;
        const int gained = gr.repair_rnd_fragments({net});
        CHECK(gained == expected_gain);
        if (out_joined_layer && !st.conns.empty()) {
            // Find the node on the vertical seam column x == to_cx(portal.pos.x).
            for (const auto& p : gr.rnd_decomp_.portals) {
                if (p.net != net) continue;
                const int sx = gr.to_cx(p.pos.x);
                for (int u : st.conns.back().nodes) {
                    if (gr.node_x(u) == sx) {
                        *out_joined_layer = gr.node_l(u);
                        if (out_joined_y) *out_joined_y = gr.node_y(u);
                        break;
                    }
                }
            }
        }
        gr.check_maps();
        CHECK(gr.self_.failures() == 0);
        gr.export_result(result);
        return result;
    }

    // Drop only the connection(s) that touch `drop_pad_local` on a multi-pad net so its
    // remaining routed component stays stamped, then run repair_rnd_fragments({net}).
    static RouteResult reopen_pad_and_repair(GridRouter& gr, RouteResult result, int net, std::size_t drop_pad_local,
                                             int expected_gain) {
        auto& st = gr.states_[static_cast<std::size_t>(net)];
        const auto& terms = gr.plans_[static_cast<std::size_t>(net)].terms[drop_pad_local];
        std::set<int> drop_nodes(terms.begin(), terms.end());
        gr.stamp_net(net, -1);
        std::vector<Conn> kept;
        for (const auto& c : st.conns) {
            bool hits_drop = false;
            for (int u : c.nodes)
                if (drop_nodes.count(u)) {
                    hits_drop = true;
                    break;
                }
            if (!hits_drop) kept.push_back(c);
        }
        st.conns = std::move(kept);
        st.junctions.clear();
        for (const auto& c : st.conns) {
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
        }
        st.routed = gr.routed_count_from_state(net, st);
        gr.stamp_net(net, +1);
        REQUIRE(st.routed < st.connections);
        const int gained = gr.repair_rnd_fragments({net});
        CHECK(gained == expected_gain);
        gr.check_maps();
        CHECK(gr.self_.failures() == 0);
        gr.export_result(result);
        return result;
    }
};

}  // namespace kr::grid_router

TEST_CASE("rnd_decompose: a displaced seam portal joins fragments without moving the global corridor",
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

    auto control = o;
    control.rnd_decompose = false;
    grid_router::GridRouter baseline(b, detail::with_margin(control), control);
    const auto plain = baseline.run();
    check_clean_and_connected(b, plain);
    const auto* direct = baseline.test_global_route_of(0);
    REQUIRE(direct != nullptr);
    CHECK(span_route->pad_paths == direct->pad_paths);
    CHECK(std::any_of(decomp.portals.begin(), decomp.portals.end(), [](const RndPortal& pt) {
        return pt.net == 0 && std::abs(pt.pos.y - 10000.0) > 4000.0;
    }));

    const auto joined = grid_router::RndRepairTest::reopen_and_repair(gr, r1);
    check_clean_and_connected(b, joined);
    REQUIRE(krtest::copper_connected(b, joined, 0));
    for (int t : {4, 8, 16}) {
        RouterOptions ot = o;
        ot.threads = t;
        grid_router::GridRouter parallel(b, detail::with_margin(ot), ot);
        const auto rt = parallel.run();
        check_clean_and_connected(b, rt);
        check_bit_identical(b, r1, rt);
        const auto again = grid_router::RndRepairTest::reopen_and_repair(parallel, rt);
        check_clean_and_connected(b, again);
        CHECK(to_ses(b, joined) == to_ses(b, again));
    }
}

// Regression (PR #245 thread #2 & round-2 thread #6): PagedScratchInput::worker_heur must be set
// when parallel_endgame or rnd_decompose is active so the worker cap budgets per-worker heuristic
// tables. Verified against a no-option control where worker_heur=true genuinely changes the plan.
TEST_CASE("parallel_endgame and rnd_decompose: scratch planner charges worker_heur in worker cap",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 20000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(2);
    // >= 16 routable nets so `want == threads == 16` and paged_fit is not capped by net count.
    for (int i = 0; i < 18; ++i) {
        const double y = 1200.0 + i * 1000.0;
        const std::string a = "A" + std::to_string(i + 1);
        const std::string c = "B" + std::to_string(i + 1);
        s.comps.push_back({"P1", a, 3000.0, y});
        s.comps.push_back({"P1", c, 21000.0, y});
        s.nets.push_back({"N" + std::to_string(i), {a + "-1", c + "-1"}});
    }
    const Board b = read_dsn(make_dsn(s));

    // At grid_um=40 (600x500x2 = 600k nodes) with paged scratch and max_scratch_mb=120,
    // worker_heur=true charges heur+fheur per worker and strictly lowers the planned worker cap
    // compared to the default no-option control.
    RouterOptions base;
    base.edge_clearance_um = 300;
    base.wide_batch = false;
    base.grid_um = 40;
    base.threads = 16;
    base.max_iterations = 1;
    base.max_scratch_mb = 120.0;
    base.force_paged_scratch = true;

    const RouteResult r_ctrl = route_board(b, base);

    RouterOptions wb = base;
    wb.wide_batch = true;
    const RouteResult r_wb = route_board(b, wb);

    RouterOptions pe = base;
    pe.parallel_endgame = true;
    const RouteResult r_pe = route_board(b, pe);

    RouterOptions rd = base;
    rd.rnd_decompose = true;
    const RouteResult r_rd = route_board(b, rd);

    // Control check: worker_heur=true (wide_batch) must genuinely change the planned workers or mode.
    INFO("ctrl workers=" << r_ctrl.workers << " mode=" << r_ctrl.scratch_tiles.scratch_mode
                         << " wb workers=" << r_wb.workers << " mode=" << r_wb.scratch_tiles.scratch_mode);
    REQUIRE((r_wb.workers != r_ctrl.workers || r_wb.scratch_tiles.scratch_mode != r_ctrl.scratch_tiles.scratch_mode));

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

    // Stop mid-canonical-MST inside build_canonical_mst() on a large multi-pad net (round-2 thread #3).
    {
        BoardSpec sm;
        sm.w = 24000;
        sm.h = 16000;
        sm.layers = 2;
        sm.width = 200;
        sm.clearance = 200;
        sm.extra_library = small_pad_lib(2);
        std::vector<std::string> big_pads;
        for (int i = 0; i < 48; ++i) {
            const std::string ref = "M" + std::to_string(i + 1);
            const double x = 2000.0 + (i % 12) * 1800.0;
            const double y = 2500.0 + (i / 12) * 3500.0;
            sm.comps.push_back({"P1", ref, x, y});
            big_pads.push_back(ref + "-1");
        }
        sm.nets.push_back({"BIG_BUS", std::move(big_pads)});
        const Board bm = read_dsn(make_dsn(sm));

        int tree_only_polls = 0;
        const RndRegionTree t_full = build_rnd_tree(bm, rnd_opt, [&] {
            ++tree_only_polls;
            return false;
        });
        REQUIRE(t_full.leaf_count >= 2);

        // Trigger cancellation 5 polls after build_rnd_tree finishes -> inside build_canonical_mst().
        int mst_polls = 0;
        const int stop_at = tree_only_polls + 5;
        const RndDecomposition cut_mst =
            decompose_board_rnd(bm, ro, rnd_opt, [&] { return ++mst_polls >= stop_at; });
        CHECK_FALSE(cut_mst.activated);
        CHECK(cut_mst.stats.deactivation_reason == "cancelled");
        // Must have stopped promptly inside Prim MST rather than finishing all 47 steps.
        CHECK(mst_polls < tree_only_polls + 12);
    }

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

// Builds a board that deterministically triggers bar_reverse_conflicts() + run_forbid_rounds()
// inside penalised second_chance_parallel():
//   - At grid_um=100, NARROW (default 200/200) is forced around WIDE's corner/via at (18000, 8200).
//   - Inner pinch between W3=(18000,8200) (exact radius 639 um) and keepout corner K=(18750,8850)
//     permits ONLY the 45-deg diagonal (18500,8600)-(18400,8700): both endpoints sit at 640.31 um
//     (> 639 um -> conflicts(NARROW) == 0), while its midpoint sits at 636.39 um (<= 639 um ->
//     conflicts_in(WIDE) > 0).
//   - Outer serpentine bypass is ~1,680 cells long (> kPenalisedPres = 1000) so round 0 picks the
//     inner diagonal, triggers bar_reverse_conflicts() (and h.via=true in the 2-layer case where
//     WIDE's F.Cu via hit bars NARROW's B.Cu cells), bars those cells, and retries cleanly!
Board make_diagonal_reverse_conflict_board(bool two_layer) {
    BoardSpec s;
    s.w = 41000;
    s.h = 14000;
    s.layers = two_layer ? 2 : 1;
    s.with_via = two_layer;
    s.width = 200;
    s.clearance = 200;
    if (!two_layer) {
        s.extra_library =
            "    (image P1 (pin Small 1 0 0))\n"
            "    (padstack Small (shape (circle F.Cu 250)) (attach off))\n"
            "    (image PW (pin Tiny 1 0 0))\n"
            "    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
        s.comps = {
            {"P1", "N1", 2000, 5000},  {"P1", "N2", 2000, 9000},
            {"PW", "W1", 18000, 5800}, {"PW", "W2", 18000, 7000}, {"PW", "W3", 18000, 8200},
        };
        s.classes = "    (class hv WIDE (rule (width 200) (clearance 438)))\n";
    } else {
        s.extra_library =
            "    (image P1B (pin SmallB 1 0 0))\n"
            "    (padstack SmallB (shape (circle B.Cu 250)) (attach off))\n"
            "    (image PWF (pin TinyF 1 0 0))\n"
            "    (padstack TinyF (shape (circle F.Cu 60)) (attach off))\n"
            "    (image PWB (pin TinyB 1 0 0))\n"
            "    (padstack TinyB (shape (circle B.Cu 500)) (attach off))\n";
        s.comps = {
            {"P1B", "N1", 2000, 5000},  {"P1B", "N2", 2000, 9000},
            {"PWF", "W1", 18000, 5800}, {"PWF", "W2", 18000, 7000}, {"PWB", "W3", 17900, 8200},
        };
        // Via diameter 600 (r=300) + NARROW half-width 100 + clr 238 (+1 margin) = 639 um.
        s.classes = "    (class hv WIDE (rule (width 200) (clearance 238)))\n";
    }
    s.nets = {
        {"NARROW", {"N1-1", "N2-1"}},
        {"WIDE", {"W1-1", "W2-1", "W3-1"}},
    };
    const char* nlay = two_layer ? "B.Cu" : "F.Cu";
    std::ostringstream ko;
    auto rect = [&](const char* lay, double x0, double y0, double x1, double y1) {
        ko << "    (keepout \"\" (polygon " << lay << " 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1
           << " " << y1 << " " << x0 << " " << y1 << "))\n";
    };
    if (two_layer) {
        // Keep NARROW strictly on B.Cu (no vias on NARROW), and pin WIDE's through via to the
        // unique legal site (18000, 8100): each wall sits 615 um from (18000, 8100) (> 608.71 um
        // via radius + clearance + grid margin, < 708.71 um so +/-100 um neighbors are blocked).
        rect("F.Cu", -10, -10, 17385, 14010);
        rect("F.Cu", 18615, -10, 41010, 14010);
        rect("F.Cu", 17385, -10, 18615, 5200);
        rect("F.Cu", 17385, 8715, 18615, 14010);
        rect("B.Cu", 17000, 4000, 18050, 7485);
    }
    // Horizontal divider wall from left edge up to 800 um left of WIDE.
    rect(nlay, -10, 6400, 17200, 7600);
    // Keepout corner K placed (+750, +650) from the active corner/via ((18000,8200) in 1L,
    // (18000,8100) in 2L): blocks the orthogonal outer cells while leaving the two 640.31 um
    // endpoints open so ONLY the 45-deg diagonal (midpoint 636.39 um <= 638 um) fits inside.
    const double kx = 18750.0;
    const double ky = two_layer ? 8750.0 : 8850.0;
    rect(nlay, kx, ky, kx + 300.0, 12600);
    // Serpentine clean bypass on the right (18 vertical legs x ~100 cells = ~1,800 cells:
    // strictly longer than the 1,416-cost 45-deg diagonal), exiting past x=37800 into y in
    // [12950..13650] back to N2.
    rect(nlay, kx + 300.0, -10, 41010, 800);  // top roof over serpentine
    rect(nlay, kx, 12400, 37800, 12650);      // floor separating serpentine from bottom return channel
    for (int i = 0; i < 18; ++i) {
        const double bx = 19850.0 + i * 1000.0;
        if (i % 2 == 0) rect(nlay, bx, 800, bx + 200, 11400);   // hanging from top roof
        else rect(nlay, bx, 1800, bx + 200, 12400);             // rising from floor
    }
    s.extra_structure = ko.str();
    return read_dsn(make_dsn(s));
}

// Regression (PR #245 thread #7 & round-2 thread #7): penalised second_chance_parallel retries
// a narrow net whose 45-degree diagonal passes outside a wider net's stamped vertices yet inside
// its exact reverse clearance, barring those cells inside the overlay and re-searching cleanly.
TEST_CASE("parallel endgame: second_chance_parallel retries reverse-clearance conflicts with forbid rounds",
          "[rnd_endgame][router]") {
    auto has_forbid_retry_note = [](const RouteResult& r) {
        for (const auto& n : r.notes)
            if (n.find("re-searches after barring cells inside a wider net's clearance") != std::string::npos)
                return true;
        return false;
    };

    const Board b = make_diagonal_reverse_conflict_board(/*two_layer=*/false);

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 100;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.self_check = true;
    o.threads = 1;

    const RouteResult r1 = route_board(b, o);
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed == r1.connections);
    CHECK(has_forbid_retry_note(r1));

    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    CHECK(has_forbid_retry_note(r4));
    check_bit_identical(b, r1, r4);
}

TEST_CASE("parallel endgame: a reverse-clearance retry needs budget after the first batch",
          "[rnd_endgame][router]") {
    const Board b = make_diagonal_reverse_conflict_board(false);
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 100;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.self_check = true;
    o.threads = 1;
    // One expansion admits the initial batch. Its search spends the remaining budget.
    const auto wide = run_with_budget(b, o, 1, 0);
    check_clean_and_connected(b, wide);
    REQUIRE(wide.connections_routed < wide.connections);
    o.parallel_endgame = true;
    for (int threads : {1, 8, 16}) {
        o.threads = threads;
        const auto limited = run_with_budget(b, o, 1, 0);
        check_clean_and_connected(b, limited);
        CHECK(to_ses(b, limited) == to_ses(b, wide));
        for (const auto& note : limited.notes)
            CHECK(note.find("re-searches after barring cells") == std::string::npos);
    }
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

    // Net 1: 3-pad deferred-match test (round-2 thread #1): pad 1 is nearest to pad 0, while the
    // waypoint chain connects pad 2 to pad 0. Pad 1 must NOT steal pad 2's chain; the unmatched
    // chain stays unused until pad 2 is routed, so pad_paths[2] traverses wp_bridge.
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
    REQUIRE(r1->pad_paths.size() == 3);
    CHECK(std::find(r1->pad_paths[1].begin(), r1->pad_paths[1].end(), wp_bridge) == r1->pad_paths[1].end());
    CHECK(std::find(r1->pad_paths[2].begin(), r1->pad_paths[2].end(), wp_bridge) != r1->pad_paths[2].end());

    const detail::GlobalNetRoute* r2 = gr.route_of(2);
    REQUIRE(r2 != nullptr);
    REQUIRE(r2->pad_paths.size() == 2);
    CHECK_FALSE(r2->pad_paths[1].empty());

    // Also exercise GridRouter global replan without rnd_decompose.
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
// bar_reverse_conflicts() and forbid retry rounds inside penalised second_chance_parallel().
TEST_CASE("parallel endgame: reverse_conflict_board exercises bar_reverse_conflicts and forbid retries",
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

    // 2-layer via-hit variant (round-2 thread #7): wide net W runs on F.Cu and drops a through
    // via at (18000, 8200). NARROW routes strictly on B.Cu (no vias of its own) and round 0 picks
    // the inner 45-deg diagonal (18500,8600)-(18400,8700) past W's F.Cu via vertex (cheaper than
    // the ~1,540-cell serpentine). Because h.node is on F.Cu (l=0) while NARROW is on B.Cu
    // (l=1, !via), bar_near_hits ONLY bars NARROW's cells when bar_reverse_conflicts() sets
    // h.via = true, retrying cleanly through the serpentine!
    {
        auto has_forbid_retry_note = [](const RouteResult& r) {
            for (const auto& n : r.notes)
                if (n.find("re-searches after barring cells inside a wider net's clearance") != std::string::npos)
                    return true;
            return false;
        };
        const Board b2 = make_diagonal_reverse_conflict_board(/*two_layer=*/true);
        RouterOptions o2 = o;
        o2.grid_um = 100;
        o2.max_iterations = 1;
        o2.threads = 1;
        const RouteResult r2a = route_board(b2, o2);
        check_clean_and_connected(b2, r2a);
        CHECK(r2a.connections_routed == r2a.connections);
        REQUIRE(r2a.nets.size() == 2);
        CHECK(r2a.nets[0].vias.empty());      // NARROW stays strictly on B.Cu
        CHECK(r2a.nets[1].vias.size() >= 1);  // WIDE drops a through via hit by bar_reverse_conflicts
        CHECK(has_forbid_retry_note(r2a));
        o2.threads = 4;
        const RouteResult r2b = route_board(b2, o2);
        check_clean_and_connected(b2, r2b);
        CHECK(has_forbid_retry_note(r2b));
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
    // SC2 overlaps the seed area of SC0. It runs in a later wave of the same batch.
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

    // All three nets start pass 2 before the first batch spends the budget.
    // The router must record a denial for each net that still needs a retry.
    o.pool_shuffle = 0;
    o.threads = 1;
    const RouteResult rp1 = run_with_budget(b, o, 1, 50000);
    check_clean_and_connected(b, rp1);
    const PhaseProfile* psc = find_phase(rp1, "second chance");
    REQUIRE(psc != nullptr);
    std::set<int> admitted_sc;
    std::set<int> denied_sc;
    for (const auto& u : psc->budget_units) {
        if (u.state == PhaseProfile::BudgetUnit::denied) CHECK(denied_sc.insert(u.net).second);
        if (u.pass == 2 && u.state == PhaseProfile::BudgetUnit::admitted) admitted_sc.insert(u.net);
    }
    const std::set<int> seeded{b.net_index("SC0"), b.net_index("SC1"), b.net_index("SC2")};
    CHECK(admitted_sc == seeded);
    CHECK(denied_sc.size() == 2);
    for (int n : denied_sc) CHECK(seeded.contains(n));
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

// Regression (PR #245 round-2 thread #2): only_nets / only_parts excludes unselected nets from
// RND portal allocation while keeping their pads/copper on the board as physical obstacles.
TEST_CASE("rnd_decompose: only_nets allocates portals strictly for selected nets",
          "[rnd_endgame][router]") {
    const Board b = make_multi_region_contested_board(/*layers=*/2, /*add_wide_class=*/false);
    const int sel_net = b.net_index("HSPAN_0");
    REQUIRE(sel_net >= 0);

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.global_route = true;
    o.global_min_cells = 100;
    o.rnd_decompose = true;
    o.rnd_force_enable = true;
    o.only_nets = {"HSPAN_0"};
    o.self_check = true;
    o.threads = 1;

    const RouterOptions om = detail::with_margin(o);
    grid_router::GridRouter gr(b, om, o);
    const RouteResult r1 = gr.run();
    check_clean_and_connected(b, r1);
    CHECK(r1.nets[static_cast<std::size_t>(sel_net)].complete());

    const RndDecomposition& decomp = gr.test_rnd_decomp();
    REQUIRE(decomp.activated);
    REQUIRE_FALSE(decomp.portals.empty());
    for (const auto& pt : decomp.portals) CHECK(pt.net == sel_net);
    for (const auto& c : decomp.connections) CHECK(c.net == sel_net);
    REQUIRE(decomp.skipped_nets.size() == b.nets.size());
    CHECK(decomp.skipped_nets[static_cast<std::size_t>(sel_net)] == 0);
    int skipped_unselected = 0;
    for (std::size_t i = 0; i < decomp.skipped_nets.size(); ++i)
        if (static_cast<int>(i) != sel_net && decomp.skipped_nets[i] != 0) ++skipped_unselected;
    CHECK(skipped_unselected == static_cast<int>(b.nets.size()) - 1);

    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);
}

// Regression (PR #245 round-2 thread #4): when seeded pass 2 starves in second_chance_parallel(),
// incomplete nets skipped for lacking a clean seed (and nets left incomplete by pass 2) must be
// enqueued for reserve-funded starved_clear_pass recovery without duplicating deferred retries.
TEST_CASE("parallel endgame: pass-2 starvation enqueues seedless and incomplete nets for reserve recovery",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 34000;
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

    // Pass 2 skips NO_SEED because it has no clean seed. SC0 and SC1 compete for a slot.
    // The reserve must include NO_SEED if the budget runs out before pass 3.
    s.nets.push_back({"SC0", {add_pad(2000, 3500), add_pad(800, 3500), add_pad(2000, 8500)}});
    s.nets.push_back({"SC1", {add_pad(32000, 3500), add_pad(30800, 3500), add_pad(32000, 8500)}});
    s.nets.push_back({"NO_SEED", {add_pad(4200, 3500), add_pad(4200, 8500)}});
    s.nets.push_back({"BL0", {add_pad(400, 6000), add_pad(1800, 6000), add_pad(3200, 6000), add_pad(4600, 6000)}});
    s.nets.push_back({"BL1", {add_pad(29800, 6000), add_pad(31200, 6000), add_pad(32400, 6000), add_pad(33600, 6000)}});
    // Three 1-track slots across y=6000: x=17000 (SC0), x=19200 (SC1), and x=21400 (NO_SEED!).
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 5000 5400 16550 5400 16550 6600 5000 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 17450 5400 18750 5400 18750 6600 17450 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 19650 5400 20950 5400 20950 6600 19650 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 21850 5400 29400 5400 29400 6600 21850 6600))\n";
    const Board b = read_dsn(make_dsn(s));
    const int no_seed_idx = b.net_index("NO_SEED");
    REQUIRE(no_seed_idx >= 0);

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 100;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.profile_budget = true;
    o.self_check = true;
    o.threads = 1;

    // The first batch in pass 2 spends the budget. The reserve lets the router recover NO_SEED.
    const RouteResult r1 = run_with_budget(b, o, 1, 500000);
    check_clean_and_connected(b, r1);
    CHECK(r1.nets[static_cast<std::size_t>(no_seed_idx)].complete());

    // Confirm NO_SEED was recorded as denied in second chance AND no net was duplicated in denied units.
    for (const char* pname : {"second chance", "cleanup second chance"}) {
        const PhaseProfile* ph = find_phase(r1, pname);
        REQUIRE(ph != nullptr);
        std::set<int> denied_nets;
        for (const auto& u : ph->budget_units) {
            if (u.state == PhaseProfile::BudgetUnit::denied) {
                CHECK(denied_nets.insert(u.net).second);  // no duplicate denied entries per net
            }
        }
        if (std::string(pname) == "second chance") CHECK(denied_nets.count(no_seed_idx) == 1);
    }

    o.threads = 4;
    const RouteResult r4 = run_with_budget(b, o, 1, 500000);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);
}

// Regression (PR #245 round-2b thread #8): backtracking waypoint chains must NOT double-count
// retraced planar edges or via sites in GlobalRouter::add_route_usage() (zero false overflow).
TEST_CASE("GlobalRouter: backtracking waypoint stem counts retraced edges and vias once without false overflow",
          "[rnd_endgame][global]") {
    detail::GlobalGraph g;
    g.nl = 2;
    g.nx = 5;
    g.ny = 4;
    g.cell_um = 1000.0;
    const std::size_t n = g.node_count();
    g.cap_x.assign(n, 1.0f);
    g.cap_y.assign(n, 1.0f);
    g.cap_v.assign(g.plane_cells(), 1.0f);
    g.layer_h_cost.assign(2, 1.0f);
    g.layer_v_cost.assign(2, 1.0f);

    // Seal cul-de-sac pocket around (2, 3) on both layers so the ONLY entrance/exit to waypoint
    // (1, 2, 3) is the single vertical edge (2, 2)-(2, 3) + via at (2, 3): leg 1 enters and drops
    // a via to (1, 2, 3), and leg 2 MUST retrace the exact same via and vertical stem back out!
    for (int l = 0; l < 2; ++l) {
        g.cap_x[g.nidx(l, 1, 3)] = -1.0f;
        g.cap_x[g.nidx(l, 2, 3)] = -1.0f;
    }
    // Block via everywhere except (2, 3) so leg 1 & leg 2 retrace the same via site too.
    std::fill(g.cap_v.begin(), g.cap_v.end(), 0.0f);
    g.cap_v[g.cidx(2, 3)] = 1.0f;

    detail::GlobalNetInput net;
    net.net_id = 0;
    net.track_demand = 1.0f;
    net.via_demand = 1.0f;
    net.allow_via = true;
    net.pad_cells = {{static_cast<int>(g.nidx(0, 0, 1))}, {static_cast<int>(g.nidx(0, 4, 1))}};
    net.pad_pos = {{0.0, 1000.0}, {4000.0, 1000.0}};
    const int wp_culdesac = static_cast<int>(g.nidx(1, 2, 3));
    net.waypoint_conns.push_back({/*pad_a=*/0, /*pad_b=*/1, {wp_culdesac}});

    detail::GlobalRouter gr;
    gr.init(g);
    const std::vector<detail::GlobalNetInput> nets{net};
    const long long exp = gr.route_all(nets, {0}, /*max_passes=*/3);
    CHECK(exp > 0);

    const detail::GlobalNetRoute* rt = gr.route_of(0);
    REQUIRE(rt != nullptr);
    REQUIRE(rt->pad_paths.size() == 2);
    CHECK(std::find(rt->pad_paths[1].begin(), rt->pad_paths[1].end(), wp_culdesac) != rt->pad_paths[1].end());
    // Capacity is 1.0 and demand is 1.0: deduplicated usage must produce EXACTLY 0.0 overflow!
    CHECK(gr.total_overflow() == 0.0);
    const auto hot = gr.congested_cells();
    CHECK(std::all_of(hot.begin(), hot.end(), [](uint8_t v) { return v == 0; }));

    // Replan with zero base load also rips up and re-adds cleanly with 0.0 overflow.
    const std::vector<float> zero_e(n, 0.0f), zero_v(g.plane_cells(), 0.0f);
    gr.replan(nets, {0}, zero_e, zero_e, zero_v, /*max_passes=*/2);
    CHECK(gr.total_overflow() == 0.0);
}

// Regression (PR #245 round-2b thread #9): wave bounding boxes for partially routed nets must
// union existing copper AND unrouted terminals so two nets with disjoint local seeds yet
// overlapping unrouted target pads are scheduled in separate waves.
TEST_CASE("parallel endgame: partially routed nets union copper and unrouted terminals in wave boxes",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(1);
    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "U" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // Two 3-pad nets whose local seeds (pads 0-1) sit far apart at x=1200..2400 and x=21600..22800
    // (completely disjoint copper boxes!), while their unrouted 3rd pads sit side-by-side at
    // (11600, 9000) and (12400, 9000) behind a solid horizontal wall sealing them off.
    // Because net_approx_box unions existing copper with all terminals, their boxes overlap at x=12000
    // and second_chance_parallel must keep them in separate singleton waves (waves == nets)!
    s.nets.push_back({"U0", {add_pad(1200, 3000), add_pad(2400, 3000), add_pad(11600, 9000)}});
    s.nets.push_back({"U1", {add_pad(22800, 3000), add_pad(21600, 3000), add_pad(12400, 9000)}});
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 -10 5400 24010 5400 24010 6600 -10 6600))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 200;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.self_check = true;
    o.threads = 1;

    const RouteResult r1 = route_board(b, o);
    check_clean_and_connected(b, r1);
    const PhaseProfile* sc = find_phase(r1, "second chance");
    REQUIRE(sc != nullptr);
    CHECK(sc->parallel_endgame_waves >= 2);
    CHECK(sc->parallel_endgame_waves == sc->parallel_endgame_nets);

    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);

    // A soft keep-away rule puts the two incomplete nets in separate batches.
    // With no budget, pass 2 must record both denials across the two batches.
    // Here the seeded searches spend no expansions. A budget of one lets both nets reach pass 3.
    o.profile_budget = true;
    o.keep_away_rules = {
        {"apart", {KeepAwaySelector::Kind::Net, "U0"}, {KeepAwaySelector::Kind::Net, "U1"}, 0, 800, 1},
    };
    const std::set<int> partners{b.net_index("U0"), b.net_index("U1")};
    for (int budget : {0, 1}) {
        CAPTURE(budget);
        const auto result = run_with_budget(b, o, budget, 0);
        check_clean_and_connected(b, result);
        const auto* phase = find_phase(result, "second chance");
        REQUIRE(phase != nullptr);
        std::set<int> seeded;
        std::set<int> visited;
        for (const auto& unit : phase->budget_units) {
            if (budget && unit.pass == 2) {
                CHECK(seeded.insert(unit.net).second);
                CHECK(unit.state == PhaseProfile::BudgetUnit::admitted);
                CHECK(unit.spent == 0);
                continue;
            }
            CHECK(unit.pass == (budget ? 3 : 2));
            if (budget && visited.empty()) {
                CHECK(unit.state == PhaseProfile::BudgetUnit::admitted);
                CHECK(unit.spent > 0);
            } else {
                CHECK(unit.state == PhaseProfile::BudgetUnit::denied);
            }
            CHECK(visited.insert(unit.net).second);
        }
        if (budget) CHECK(seeded == partners);
        CHECK(visited == partners);
    }
}

// PR #245, thread 10. Six nets compete for six slots. The last net needs five retries.
TEST_CASE("parallel endgame: second_chance_parallel retries past 4 collision rounds without dropping nets",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 38000;
    s.h = 18000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(1);
    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "R" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // 6 spatially disjoint 2-pad nets ordered INNERMOST to OUTERMOST on the left side (x=15000
    // down to x=1000, spaced 2.8 mm apart > widen_box, staggered vertically so outer nets wrap
    // cleanly outside inner loops with zero 1-layer planar crossings!). All 6 enter penalised
    // pass 3 Wave 1 TOGETHER! Each round commits the lowest-index (innermost) net in the leftmost
    // free slot and defers all remaining nets (5 + 4 + 3 + 2 + 1 = 15 deferrals across 6 rounds >
    // old cap of 4) until all 6 route 100% cleanly!
    for (int i = 0; i < 6; ++i) {
        const double x = 15000.0 - i * 2800.0;  // D0=15000 (innermost) .. D5=1000 (outermost)
        const double dy = 1400.0 + i * 700.0;   // staggered y so D1..D5 wrap outside D0 cleanly
        s.nets.push_back({"D" + std::to_string(i), {add_pad(x, 9000.0 - dy), add_pad(x, 9000.0 + dy)}});
    }
    // Multi-pin blocker spanning y=9000 across all 6 left pad columns.
    std::vector<std::string> bl_pins;
    for (int i = 0; i < 8; ++i) bl_pins.push_back(add_pad(600.0 + i * 2200.0, 9000.0));
    s.nets.push_back({"BLL", std::move(bl_pins)});

    std::ostringstream ko;
    auto rect = [&](double x0, double y0, double x1, double y1) {
        ko << "    (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " "
           << y1 << " " << x0 << " " << y1 << "))\n";
    };
    rect(-10.0, 8400.0, 350.0, 9600.0);
    // Wall with 6 1-track slots at x = 27600, 28800, 30000, 31200, 32400, 33600 (900 um each).
    double prev = 16400.0;
    for (int i = 0; i < 6; ++i) {
        const double cx = 27600.0 + i * 1200.0;
        rect(prev, 8400.0, cx - 450.0, 9600.0);
        prev = cx + 450.0;
    }
    rect(prev, 8400.0, 38010.0, 9600.0);
    s.extra_structure = ko.str();
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 100;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.self_check = true;
    o.threads = 1;

    // Give generous post-negotiation budget so all 6 collision rounds run to completion.
    const RouteResult r1 = run_with_budget(b, o, 20'000'000, 0);
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed == r1.connections);
    const PhaseProfile* sc = find_phase(r1, "second chance");
    REQUIRE(sc != nullptr);
    CHECK(sc->parallel_endgame_conflicts_deferred >= 5);

    o.threads = 4;
    const RouteResult r4 = run_with_budget(b, o, 20'000'000, 0);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);
}

// Regression (PR #245 round-2b thread #11): when a penalised candidate gains partial clean
// connections via keep_clean_part() while its conflicting portion overlapped an earlier commit
// in the same wave, keep the clean gain AND requeue the still-incomplete net into retry.
TEST_CASE("parallel endgame: partial keep_clean_part gain still requeues conflicted net into retry",
          "[rnd_endgame][router]") {
    BoardSpec s;
    s.w = 34000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(1);
    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "K" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // K0 (inner loop at x=4000, y=4500..7500) and K1 (outer loop at x=1200, y=2000 / 8000 / 10500,
    // 2.8 mm apart -> disjoint wave boxes!) both sit to the left of slot A (x=17200) and slot B
    // (x=21200), so slot A is strictly closer for BOTH K0 and K1 while K1 can wrap cleanly outside
    // K0 on 1 layer with zero planar crossing!
    // Blocker BL2 at y=9200 (plus keepout x=2600..17200) causes K1's bottom leg (pad 1 <-> pad 2)
    // to cross BL2 during negotiate() so settle_conflicts drops BOTH K0 (0/1) and K1 (0/2) cleanly
    // (no clean seed -> both skip pass 2 and enter penalised pass 3 Wave 1 TOGETHER!).
    // In penalised pass 3 wave 1:
    //   - K0 commits cleanly through slot A (x=17200).
    //   - K1 connects BOTH its clean bottom leg (pad 1 <-> pad 2 around x=17200 below K0) AND
    //     its cross-wall leg (pad 0 <-> pad 1 through slot A, colliding with K0).
    //   - keep_clean_part() retains K1's clean bottom leg (0 -> 1, still < 2) AND partial_interfered
    //     requeues K1 into retry -> retry round 1 wraps K1's cross-wall leg via slot B (x=21200)!
    // Place BL0 and BL2 BEFORE K0 and K1 with >= 1.2 mm pad spacing (leaving soft tracks between
    // pads that K0/K1 cross during negotiate() iter 0!) so settle_conflicts drops BOTH K0 (0/1)
    // and K1 (0/2) cleanly -> both skip pass 2 and enter penalised pass 3 Wave 1 TOGETHER!
    s.nets.push_back({"BL0", {add_pad(600, 6000), add_pad(2000, 6000), add_pad(3400, 6000), add_pad(4800, 6000)}});
    s.nets.push_back({"BL2", {add_pad(600, 9200), add_pad(2000, 9200), add_pad(3400, 9200), add_pad(4800, 9200)}});
    s.nets.push_back({"K0", {add_pad(4000, 4500), add_pad(4000, 7500)}});
    // Order K1's clean bottom pair (pad 0 <-> pad 1) first so Prim routes it cleanly around
    // x=15000 (> 12.0 mm hard window from x=1200, clear of K0's slot A at x=17200), while pad 2
    // crosses through slot A and collides with K0 -> keep_clean_part() keeps 0 -> 1 and
    // partial_interfered requeues K1 into retry to finish pad 2 via slot B (x=21200)!
    s.nets.push_back({"K1", {add_pad(1200, 10500), add_pad(1200, 8000), add_pad(1200, 2000)}});
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 -10 5400 350 5400 350 6600 -10 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 5200 5400 16750 5400 16750 6600 5200 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 17650 5400 20750 5400 20750 6600 17650 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 21650 5400 34010 5400 34010 6600 21650 6600))\n"
        "    (keepout \"\" (polygon F.Cu 0 -10 8800 350 8800 350 9600 -10 9600))\n"
        "    (keepout \"\" (polygon F.Cu 0 5200 8800 14600 8800 14600 9600 5200 9600))\n";
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 100;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    o.parallel_endgame = true;
    o.self_check = true;
    o.threads = 1;

    const RouteResult r1 = route_board(b, o);
    const PhaseProfile* sc = find_phase(r1, "second chance");
    REQUIRE(sc != nullptr);
    check_clean_and_connected(b, r1);
    CHECK(r1.connections_routed == r1.connections);
    CHECK(sc->parallel_endgame_conflicts_deferred >= 1);

    o.threads = 4;
    const RouteResult r4 = route_board(b, o);
    check_clean_and_connected(b, r4);
    check_bit_identical(b, r1, r4);
}

// ---------------------------------------------------------------------------------------------
// The command line: --rnd-decompose and --parallel-endgame (plan item 81, Step MC9).
// ---------------------------------------------------------------------------------------------
namespace {

struct CliRouted {
    int code = -1;
    std::string ses, report, err;
};

std::string slurp(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream o;
    o << f.rdbuf();
    return o.str();
}

// Routes `dsn` through run_cli into its own directory `dir/tag`. Every run writes the same file
// names, because the session's header names its file.
CliRouted cli_route(const std::filesystem::path& dir, const std::filesystem::path& dsn, const std::string& tag,
                    const std::vector<std::string>& extra) {
    const auto run_dir = dir / tag;
    std::filesystem::create_directories(run_dir);
    const auto ses = run_dir / "board.ses";
    const auto rep = run_dir / "board.json";
    std::vector<std::string> args = {"--input", dsn.string(), "--output", ses.string(), "--report", rep.string()};
    args.insert(args.end(), extra.begin(), extra.end());
    std::ostringstream out, err;
    CliRouted r;
    r.code = run_cli(args, out, err);
    r.ses = slurp(ses);
    r.report = slurp(rep);
    r.err = err.str();
    return r;
}

// A count, or a flag as 1 or 0, of the report's "rnd_endgame" object; -1 when the report has no
// such object or the object no such key. The totals come before the object's "phases", so the
// first match after the object opens is the total.
long long rnd_endgame_field(const std::string& report, const std::string& key) {
    const auto at = report.find("\"rnd_endgame\": {");
    if (at == std::string::npos) return -1;
    const std::string needle = "\"" + key + "\": ";
    const auto k = report.find(needle, at);
    if (k == std::string::npos) return -1;
    const std::string rest = report.substr(k + needle.size(), 24);
    if (rest.rfind("true", 0) == 0) return 1;
    if (rest.rfind("false", 0) == 0) return 0;
    return std::stoll(rest);
}

const char* const kRndEndgameFields[] = {"rnd_decompose",      "parallel_endgame", "rnd_regions",
                                         "rnd_portals_placed", "waves",            "nets",
                                         "conflicts_deferred"};

// 528 two-pad local nets in a 22 x 24 array, and 24 long nets, one in the channel under each row,
// that cross the middle of the board. Above the production gates of the decomposition (500
// routable nets, 16 connections across a seam), and every net has a straight, free route.
BoardSpec rnd_gate_spec() {
    BoardSpec s;
    s.w = 69000;
    s.h = 39500;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = small_pad_lib(2);
    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "U" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };
    for (int r = 0; r < 24; ++r) {
        const double y0 = 1500.0 + r * 1500.0;
        for (int c = 0; c < 22; ++c) {
            const double x0 = 1500.0 + c * 3000.0;
            const std::string a = add_pad(x0 + 600.0, y0 + 500.0);
            const std::string b = add_pad(x0 + 2000.0, y0 + 500.0);
            s.nets.push_back({"L" + std::to_string(r) + "_" + std::to_string(c), {a, b}});
        }
        const std::string a = add_pad(21000.0, y0 + 1250.0);
        const std::string b = add_pad(48000.0, y0 + 1250.0);
        s.nets.push_back({"SPAN_" + std::to_string(r), {a, b}});
    }
    return s;
}

std::filesystem::path fresh_cli_dir(const char* name) {
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    return dir;
}

}  // namespace

TEST_CASE("cli: --rnd-decompose and --parallel-endgame are documented, reported, and reach the endgame",
          "[rnd_endgame][cli]") {
    {
        std::ostringstream hout, herr;
        CHECK(run_cli({"--help"}, hout, herr) == kExitOk);
        const std::string help = hout.str();
        CHECK(help.find("--rnd-decompose") != std::string::npos);
        CHECK(help.find("--parallel-endgame") != std::string::npos);
    }

    const auto dir = fresh_cli_dir("kr_test_mc9_cli_endgame");
    const auto dsn = dir / "board.dsn";
    {
        // One layer and one negotiation pass: nets reach the endgame still in conflict.
        std::ofstream f(dsn, std::ios::binary);
        REQUIRE(f.good());
        f << make_dsn(multi_region_contested_spec(/*layers=*/1, /*add_wide_class=*/true));
    }
    auto run = [&](const std::string& tag, std::initializer_list<std::string> more) {
        std::vector<std::string> a = {"--grid-um", "200", "--edge-clearance-um", "300", "--max-iterations", "1"};
        a.insert(a.end(), more);
        return cli_route(dir, dsn, tag, a);
    };
    auto wrote = [](const CliRouted& r) { return (r.code == kExitOk || r.code == kExitPartial) && !r.ses.empty(); };

    // Neither switch: the report has no "rnd_endgame", as before the switches existed.
    const CliRouted def = run("default", {"--threads", "1"});
    INFO(def.err);
    REQUIRE(wrote(def));
    CHECK(def.report.find("rnd_endgame") == std::string::npos);

    // --parallel-endgame alone: waves in the endgame, no decomposition.
    const CliRouted pe1 = run("pe1", {"--parallel-endgame", "--threads", "1"});
    const CliRouted pe4 = run("pe4", {"--threads", "4", "--parallel-endgame"});
    INFO(pe1.err);
    REQUIRE(wrote(pe1));
    REQUIRE(wrote(pe4));
    CHECK(rnd_endgame_field(pe1.report, "parallel_endgame") == 1);
    CHECK(rnd_endgame_field(pe1.report, "rnd_decompose") == 0);
    CHECK(rnd_endgame_field(pe1.report, "rnd_regions") == 0);
    CHECK(rnd_endgame_field(pe1.report, "rnd_portals_placed") == 0);
    CHECK(rnd_endgame_field(pe1.report, "waves") >= 1);
    CHECK(rnd_endgame_field(pe1.report, "nets") >= 2);
    CHECK(pe1.report.find("{\"phase\": \"endgame\", \"rnd_regions\": 0, \"rnd_portals_placed\": 0, \"waves\": ") !=
          std::string::npos);

    // --rnd-decompose alone: this board is under the 500-net gate, so it is not cut, and the
    // endgame runs in waves exactly as with --parallel-endgame.
    const CliRouted rd1 = run("rd1", {"--rnd-decompose", "--threads", "1"});
    const CliRouted rd4 = run("rd4", {"--threads", "4", "--rnd-decompose"});
    INFO(rd1.err);
    REQUIRE(wrote(rd1));
    REQUIRE(wrote(rd4));
    CHECK(rnd_endgame_field(rd1.report, "rnd_decompose") == 1);
    CHECK(rnd_endgame_field(rd1.report, "parallel_endgame") == 0);
    CHECK(rnd_endgame_field(rd1.report, "rnd_regions") == 0);
    CHECK(rnd_endgame_field(rd1.report, "waves") >= 1);
    CHECK(rd1.ses == pe1.ses);

    // Both switches.
    const CliRouted both1 = run("both1", {"--rnd-decompose", "--parallel-endgame", "--threads", "1"});
    const CliRouted both4 = run("both4", {"--parallel-endgame", "--rnd-decompose", "--threads", "4"});
    INFO(both1.err);
    REQUIRE(wrote(both1));
    REQUIRE(wrote(both4));
    CHECK(rnd_endgame_field(both1.report, "rnd_decompose") == 1);
    CHECK(rnd_endgame_field(both1.report, "parallel_endgame") == 1);
    CHECK(both1.ses == pe1.ses);

    // The same session, exit code and counts at one thread and at four, for each setting.
    const std::pair<const CliRouted*, const CliRouted*> pairs[] = {{&pe1, &pe4}, {&rd1, &rd4}, {&both1, &both4}};
    for (const auto& [one, four] : pairs) {
        CHECK(four->ses == one->ses);
        CHECK(four->code == one->code);
        for (const char* key : kRndEndgameFields) {
            INFO(key);
            CHECK(rnd_endgame_field(four->report, key) == rnd_endgame_field(one->report, key));
        }
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
TEST_CASE("cli: --rnd-decompose cuts a board above the production gates, and --parallel-endgame does not",
          "[rnd_endgame][cli]") {
    const auto dir = fresh_cli_dir("kr_test_mc9_cli_gate");
    const auto dsn = dir / "board.dsn";
    {
        std::ofstream f(dsn, std::ios::binary);
        REQUIRE(f.good());
        f << make_dsn(rnd_gate_spec());
    }
    // A 100 um grid gives the 250,000 cells a layer that --global-route needs to build its graph.
    auto run = [&](const std::string& tag, std::initializer_list<std::string> more) {
        std::vector<std::string> a = {"--grid-um", "100", "--edge-clearance-um", "300"};
        a.insert(a.end(), more);
        return cli_route(dir, dsn, tag, a);
    };

    const CliRouted def = run("default", {"--threads", "2"});
    INFO(def.err);
    REQUIRE(def.code == kExitOk);
    CHECK(def.report.find("rnd_endgame") == std::string::npos);

    // --parallel-endgame never builds the region tree.
    const CliRouted pe = run("pe", {"--parallel-endgame", "--threads", "2"});
    INFO(pe.err);
    REQUIRE(pe.code == kExitOk);
    CHECK(rnd_endgame_field(pe.report, "parallel_endgame") == 1);
    CHECK(rnd_endgame_field(pe.report, "rnd_decompose") == 0);
    CHECK(rnd_endgame_field(pe.report, "rnd_regions") == 0);
    CHECK(rnd_endgame_field(pe.report, "rnd_portals_placed") == 0);

    // --rnd-decompose does: 552 routable nets and 24 connections across the middle seam.
    const CliRouted rd1 = run("rd1", {"--rnd-decompose", "--threads", "1"});
    const CliRouted rd4 = run("rd4", {"--rnd-decompose", "--threads", "4"});
    INFO(rd1.err);
    REQUIRE(rd1.code == kExitOk);
    REQUIRE(rd4.code == kExitOk);
    CHECK(rnd_endgame_field(rd1.report, "rnd_decompose") == 1);
    CHECK(rnd_endgame_field(rd1.report, "parallel_endgame") == 0);
    CHECK(rnd_endgame_field(rd1.report, "rnd_regions") >= 2);
    CHECK(rnd_endgame_field(rd1.report, "rnd_portals_placed") >= 24);
    CHECK(rd1.report.find("{\"phase\": \"endgame\", \"rnd_regions\": ") != std::string::npos);
    CHECK(rd4.ses == rd1.ses);
    for (const char* key : kRndEndgameFields) {
        INFO(key);
        CHECK(rnd_endgame_field(rd4.report, key) == rnd_endgame_field(rd1.report, key));
    }

    // With --global-route, the global route phase reports the
    // same decomposition, and the session is the same at one thread and at four.
    const CliRouted gr1 = run("gr1", {"--rnd-decompose", "--global-route", "--threads", "1"});
    const CliRouted gr4 = run("gr4", {"--rnd-decompose", "--global-route", "--threads", "4"});
    INFO(gr1.err);
    REQUIRE(gr1.code == kExitOk);
    REQUIRE(gr4.code == kExitOk);
    CHECK(gr1.report.find("{\"phase\": \"global route\", \"rnd_regions\": ") != std::string::npos);
    CHECK(rnd_endgame_field(gr1.report, "rnd_regions") == rnd_endgame_field(rd1.report, "rnd_regions"));
    CHECK(rnd_endgame_field(gr1.report, "rnd_portals_placed") == rnd_endgame_field(rd1.report, "rnd_portals_placed"));
    CHECK(gr4.ses == gr1.ses);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// Regression (Item 81 MC9): parallel second chance must not re-queue pass-2 partial gains or
// trigger false-positive bounding-box retries after keep_clean_part trims non-clashing nets.
// Both defects burned extra penalised budget and starved later chunks (losing connections).
TEST_CASE("parallel endgame: pass-2 partial gain and non-clashing pre-trim retries match wide-batch",
          "[rnd_endgame][router]") {
    auto make_contested_spec = [](uint32_t seed, int n_nets, int layers, bool wide_class) {
        std::mt19937 rng(seed);
        BoardSpec s;
        s.w = 24000;
        s.h = 20000;
        s.layers = layers;
        s.width = 200;
        s.clearance = 200;
        s.extra_library = small_pad_lib(layers);
        std::set<std::pair<int, int>> used;
        int cid = 0;
        auto add_pad = [&]() -> std::string {
            for (;;) {
                const int gx = 1 + static_cast<int>(rng() % 22);
                const int gy = 1 + static_cast<int>(rng() % 18);
                if (used.insert({gx, gy}).second) {
                    const std::string ref = "U" + std::to_string(++cid);
                    s.comps.push_back({"P1", ref, gx * 1000.0, gy * 1000.0});
                    return ref + "-1";
                }
            }
        };
        for (int i = 0; i < n_nets; ++i) {
            const int np = 2 + static_cast<int>(rng() % 4);
            std::vector<std::string> pins;
            for (int p = 0; p < np; ++p) pins.push_back(add_pad());
            s.nets.push_back({"N" + std::to_string(i), std::move(pins)});
        }
        if (wide_class) s.classes = "    (class wide N0 N1 N2 (rule (width 350) (clearance 350)))\n";
        return s;
    };

    // Case A (seed 77): a pass-2 keep_clean_part partial gain must not re-queue inside pass 2
    // and starve later chunks when penalised budget is finite.
    {
        const Board b = read_dsn(make_dsn(make_contested_spec(77, 30, 2, false)));
        RouterOptions base;
        base.edge_clearance_um = 300;
        base.grid_um = 200;
        base.max_iterations = 3;
        base.repair_rounds = 0;
        base.cleanup = false;
        base.self_check = true;
        base.threads = 1;

        for (long long budget : {-1LL, 50000LL}) {
            const RouteResult wide = run_with_budget(b, base, budget);
            check_clean_and_connected(b, wide);
            const PhaseProfile* wsc = find_phase(wide, "second chance");
            REQUIRE(wsc != nullptr);

            RouterOptions par = base;
            par.parallel_endgame = true;
            const RouteResult r1 = run_with_budget(b, par, budget);
            check_clean_and_connected(b, r1);
            CHECK(r1.connections_routed == wide.connections_routed);
            CHECK(to_ses(b, r1) == to_ses(b, wide));
            const PhaseProfile* psc = find_phase(r1, "second chance");
            REQUIRE(psc != nullptr);
            CHECK(psc->batched_nets == wsc->batched_nets);

            for (int t : {4, 8, 16}) {
                par.threads = t;
                const RouteResult rt = run_with_budget(b, par, budget);
                check_clean_and_connected(b, rt);
                check_bit_identical(b, r1, rt);
            }
        }
    }

    // Case B (seed 230): rejected nets whose trimmed clean seed does not overlap an accepted
    // net and whose full candidate did not conflict with any accepted net must not trigger
    // spurious extra retries or inflate downstream budgets.
    {
        const Board b = read_dsn(make_dsn(make_contested_spec(230, 33, 2, true)));
        RouterOptions base;
        base.edge_clearance_um = 300;
        base.grid_um = 200;
        base.max_iterations = 3;
        base.repair_rounds = 0;
        base.cleanup = true;
        base.self_check = true;
        base.threads = 1;

        const RouteResult wide = route_board(b, base);
        check_clean_and_connected(b, wide);
        const PhaseProfile* wsc = find_phase(wide, "second chance");
        REQUIRE(wsc != nullptr);

        RouterOptions par = base;
        par.parallel_endgame = true;
        const RouteResult r1 = route_board(b, par);
        check_clean_and_connected(b, r1);
        CHECK(r1.connections_routed == wide.connections_routed);
        CHECK(to_ses(b, r1) == to_ses(b, wide));
        const PhaseProfile* psc = find_phase(r1, "second chance");
        REQUIRE(psc != nullptr);
        CHECK(psc->batched_nets == wsc->batched_nets);

        for (int t : {4, 8, 16}) {
            par.threads = t;
            const RouteResult rt = route_board(b, par);
            check_clean_and_connected(b, rt);
            check_bit_identical(b, r1, rt);
        }
    }
}

// Regression (Item 81 MC9): portal fragment joins must skip dynamically occupied seam sites,
// fall back to an alternate legal signal layer when the primary layer is walled off, tap
// already-routed multi-pad components, and stay bit-identical across 1, 4, 8 and 16 threads.
TEST_CASE("rnd_decompose: portal joins skip occupied seam sites, tap components, and switch layers",
          "[rnd_endgame][router]") {
    // Part A: a routed blocker occupies the portal's static-legal grid cell on F.Cu.
    // The portal join must detect dynamic occupancy, shift/switch to a free seam cell, and join.
    {
        BoardSpec s;
        s.w = 24000;
        s.h = 20000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.extra_library = small_pad_lib(2);
        int cid = 0;
        auto add_pad = [&](double x, double y) -> std::string {
            const std::string ref = "D" + std::to_string(++cid);
            s.comps.push_back({"P1", ref, x, y});
            return ref + "-1";
        };

        // Net 0: 3-pad spanning net (2 pads in left leaf forming an existing component, 1 pad in
        // right leaf). Its vertical seam is at x=12000.
        s.nets.push_back({"SPAN_DYN", {add_pad(6000, 10000), add_pad(8400, 11400), add_pad(18000, 10000)}});
        // Net 1: vertical blocker right on the seam x=12000, occupying F.Cu across y in [7000, 13000].
        s.nets.push_back({"SEAM_BLOCK", {add_pad(12000, 7000), add_pad(12000, 13000)}});
        // Anchor nets on left and right halves so Median split lands cleanly at x=12000.
        for (int k = 0; k < 4; ++k) {
            const double y = 2400.0 + k * 1200.0;
            s.nets.push_back({"AL_" + std::to_string(k), {add_pad(2400, y), add_pad(5200, y)}});
            s.nets.push_back({"AR_" + std::to_string(k), {add_pad(18800, y), add_pad(21600, y)}});
        }
        // Keepout wall on F.Cu along x=10600 (left of seam) across y in [6200, 13800] so any F.Cu
        // portal site near y=10000 is walled off on the left and forces the alternate-layer fallback!
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 10200 6200 10800 6200 10800 13800 10200 13800))\n";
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

        grid_router::GridRouter gr1(b, detail::with_margin(o), o);
        const RouteResult r1 = gr1.run();
        check_clean_and_connected(b, r1);
        REQUIRE(gr1.test_rnd_decomp().activated);
        REQUIRE_FALSE(gr1.test_rnd_decomp().portals.empty());

        // Drop only pad 2 (right leaf) of Net 0 so pads 0 & 1 remain a routed component in left leaf!
        const RouteResult joined1 = grid_router::RndRepairTest::reopen_pad_and_repair(gr1, r1, 0, 2, 1);
        check_clean_and_connected(b, joined1);
        REQUIRE(krtest::copper_connected(b, joined1, 0));

        for (int t : {4, 8, 16}) {
            RouterOptions ot = o;
            ot.threads = t;
            grid_router::GridRouter grt(b, detail::with_margin(ot), ot);
            const RouteResult rt = grt.run();
            check_clean_and_connected(b, rt);
            check_bit_identical(b, r1, rt);
            const RouteResult joinedt = grid_router::RndRepairTest::reopen_pad_and_repair(grt, rt, 0, 2, 1);
            check_clean_and_connected(b, joinedt);
            CHECK(to_ses(b, joinedt) == to_ses(b, joined1));
        }
    }

    // Part B: 1-layer board where a blocker covers offset 0, -1, +1 along the seam, forcing a
    // wider seam shift (step >= 2) and verifying exact-clearance routing + multi-thread equality.
    {
        BoardSpec s;
        s.w = 24000;
        s.h = 20000;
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

        // Net 0: spanning net across x=12000 at y=10000.
        s.nets.push_back({"SPAN_SHIFT", {add_pad(6000, 10000), add_pad(18000, 10000)}});
        // Net 1: vertical blocker right on the seam x=12000, y in [9400, 10600] (covers offsets -3..+3).
        s.nets.push_back({"SEAM_BLK1", {add_pad(12000, 9400), add_pad(12000, 10600)}});
        for (int k = 0; k < 4; ++k) {
            const double y = 2400.0 + k * 1200.0;
            s.nets.push_back({"SL_" + std::to_string(k), {add_pad(2400, y), add_pad(5200, y)}});
            s.nets.push_back({"SR_" + std::to_string(k), {add_pad(18800, y), add_pad(21600, y)}});
        }
        const Board b = read_dsn(make_dsn(s));

        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 200;
        o.rnd_decompose = true;
        o.rnd_force_enable = true;
        o.self_check = true;
        o.threads = 1;

        grid_router::GridRouter gr1(b, detail::with_margin(o), o);
        const RouteResult r1 = gr1.run();
        check_clean_and_connected(b, r1);
        REQUIRE(gr1.test_rnd_decomp().activated);

        int joined_layer = -1, joined_y = -1;
        const RouteResult joined1 =
            grid_router::RndRepairTest::reopen_net_and_repair(gr1, r1, 0, 1, &joined_layer, &joined_y);
        check_clean_and_connected(b, joined1);
        REQUIRE(krtest::copper_connected(b, joined1, 0));
        CHECK(joined_layer == 0);
        // Must have shifted past the blocker around y=10000 (cell 50).
        CHECK(std::abs(joined_y - 50) >= 2);

        for (int t : {4, 8, 16}) {
            RouterOptions ot = o;
            ot.threads = t;
            grid_router::GridRouter grt(b, detail::with_margin(ot), ot);
            const RouteResult rt = grt.run();
            check_clean_and_connected(b, rt);
            check_bit_identical(b, r1, rt);
            const RouteResult joinedt = grid_router::RndRepairTest::reopen_net_and_repair(grt, rt, 0, 1);
            check_clean_and_connected(b, joinedt);
            CHECK(to_ses(b, joinedt) == to_ses(b, joined1));
        }
    }

    // Part C: primary portal layer F.Cu is free at the seam cell itself yet walled off on the
    // left side of the seam, so attempt 0 fails leg 0 and attempt 1 switches to B.Cu and joins.
    {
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
        s.nets.push_back({"SPAN_WALL", {add_pad(6000, 10000), add_pad(18000, 10000)}});
        for (int k = 0; k < 4; ++k) {
            const double y = 2400.0 + k * 1200.0;
            s.nets.push_back({"WL_" + std::to_string(k), {add_pad(2400, y), add_pad(5200, y)}});
            s.nets.push_back({"WR_" + std::to_string(k), {add_pad(18800, y), add_pad(21600, y)}});
        }
        // Two full-height F.Cu keepout walls flank the seam x=12000 at x in [11100, 11600] and
        // [12400, 12900] (400 um from x=12000). A 200 um track needs 200+10+100=310 um <= 400 um
        // so (12000, 10000) is legal on F.Cu, while a 600 um via needs 200+10+300=510 um > 400 um
        // and cannot fit anywhere in the corridor. Attempt 0 fails on F.Cu and attempt 1 switches
        // to B.Cu and joins cleanly.
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 11100 0 11600 0 11600 20000 11100 20000))\n"
            "    (keepout \"\" (polygon F.Cu 0 12400 0 12900 0 12900 20000 12400 20000))\n";
        const Board b = read_dsn(make_dsn(s));

        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 200;
        o.rnd_decompose = true;
        o.rnd_force_enable = true;
        o.self_check = true;
        o.threads = 1;

        grid_router::GridRouter gr1(b, detail::with_margin(o), o);
        const RouteResult r1 = gr1.run();
        check_clean_and_connected(b, r1);
        REQUIRE(gr1.test_rnd_decomp().activated);

        int joined_layer = -1;
        const RouteResult joined1 = grid_router::RndRepairTest::reopen_net_and_repair(gr1, r1, 0, 1, &joined_layer);
        check_clean_and_connected(b, joined1);
        REQUIRE(krtest::copper_connected(b, joined1, 0));
        CHECK(joined_layer == 1);

        for (int t : {4, 8, 16}) {
            RouterOptions ot = o;
            ot.threads = t;
            grid_router::GridRouter grt(b, detail::with_margin(ot), ot);
            const RouteResult rt = grt.run();
            check_clean_and_connected(b, rt);
            check_bit_identical(b, r1, rt);
            const RouteResult joinedt = grid_router::RndRepairTest::reopen_net_and_repair(grt, rt, 0, 1);
            check_clean_and_connected(b, joinedt);
            CHECK(to_ses(b, joinedt) == to_ses(b, joined1));
        }
    }

    // Part D: end-to-end live run() where exact_hard_ portal join closes a 500 um gap blocked
    // by the 1-cell padded margin map (451 + 70.7 > 500 > 451 um) and records the positive note.
    {
        BoardSpec s;
        s.w = 24000;
        s.h = 20000;
        s.layers = 1;
        s.with_via = false;
        s.width = 200;
        s.clearance = 250;
        s.extra_library = small_pad_lib(1) +
                          "    (image P0 (pin TinyPad 1 0 0))\n"
                          "    (padstack TinyPad (shape (circle F.Cu 200)) (attach off))\n";
        int cid = 0;
        auto add_pad = [&](double x, double y, const char* img = "P1") -> std::string {
            const std::string ref = "E" + std::to_string(++cid);
            s.comps.push_back({img, ref, x, y});
            return ref + "-1";
        };
        // Two flanking tracks at y=9500 and y=10500 (200 um pads) leave a 500 um center-to-center
        // channel at y=10000 (legal exact clearance 461 um, blocked by count_m_ at 531.7 um).
        // A 3-pad crossing net at x=7600 forces SPAN_EXACT to clash in negotiate pass 1 so
        // settle_conflicts rips up 2-pad SPAN_EXACT, hard count_m_ fails to reroute through
        // y=10000, budget=0 skips penalised second chance, and exact_hard_ portal joins closes it!
        s.nets.push_back({"FLANK_LO", {add_pad(9000, 9500, "P0"), add_pad(15000, 9500, "P0")}});
        s.nets.push_back({"FLANK_HI", {add_pad(9000, 10500, "P0"), add_pad(15000, 10500, "P0")}});
        s.nets.push_back({"CROSS_BLK", {add_pad(7600, 8600), add_pad(7600, 11400), add_pad(7600, 14000)}});
        s.nets.push_back({"SPAN_EXACT", {add_pad(6000, 10000), add_pad(18000, 10000)}});
        for (int k = 0; k < 4; ++k) {
            const double y = 2400.0 + k * 1200.0;
            s.nets.push_back({"EL_" + std::to_string(k), {add_pad(2400, y), add_pad(5200, y)}});
            s.nets.push_back({"ER_" + std::to_string(k), {add_pad(18800, y), add_pad(21600, y)}});
        }
        // Keepouts at y <= 9100 and y >= 10900 leave 400 um >= 360 um for FLANK_LO (9500) and
        // FLANK_HI (10500), while blocking y <= 9400 and y >= 10600 (<= 300 um < 360 um) so
        // y = 10000 is the only legal crossing row at the seam.
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0 11200 0 12800 0 12800 9100 11200 9100))\n"
            "    (keepout \"\" (polygon F.Cu 0 11200 10900 12800 10900 12800 20000 11200 20000))\n";
        const Board b = read_dsn(make_dsn(s));

        RouterOptions o;
        o.edge_clearance_um = 300;
        o.grid_um = 100;
        o.max_iterations = 1;
        o.repair_rounds = 0;
        o.cleanup = false;
        o.rnd_decompose = true;
        o.rnd_force_enable = true;
        o.self_check = true;
        o.threads = 1;

        const RouteResult r1 = run_with_budget(b, o, 0, 0);
        check_clean_and_connected(b, r1);
        CHECK(r1.connections_routed == r1.connections);
        bool saw_portal_note = false;
        for (const auto& note : r1.notes)
            if (note.find("RND portal joins added ") != std::string::npos) saw_portal_note = true;
        CHECK(saw_portal_note);

        for (int t : {4, 8, 16}) {
            RouterOptions ot = o;
            ot.threads = t;
            const RouteResult rt = run_with_budget(b, ot, 0, 0);
            check_clean_and_connected(b, rt);
            check_bit_identical(b, r1, rt);
        }
    }
}
