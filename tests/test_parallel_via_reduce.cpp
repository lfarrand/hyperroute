// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 74 (Step MC2): parallel layer-change reroute under --wide-batch.
// Verifies exact determinism across thread counts (1t == 4t == 8t) and pool_shuffle,
// competing same-wave channel resolution, budget-cap determinism, zero verifier/self-check/
// connectivity defects, exact via_attempts work accounting, default-mode invariance, and cancel.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "fixtures.hpp"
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

RouterOptions base_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.self_check = true;
    o.wide_batch = true;
    o.profile_searches = 10;
    return o;
}

std::string to_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "par_via", "par_via.dsn");
    return os.str();
}

int total_vias(const RouteResult& r) {
    int v = 0;
    for (const auto& nr : r.nets) v += static_cast<int>(nr.vias.size());
    return v;
}

const PhaseProfile& find_phase(const RouteResult& r, std::string_view name) {
    for (const auto& p : r.phases)
        if (p.name == name) return p;
    FAIL("missing phase: " << name);
    return r.phases.front();
}

std::string read_text(const std::string& path) {
    std::ifstream in(path);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

Board load_fixture(const std::string& dir) {
    const std::string path =
        std::string(KR_SOURCE_DIR) + "/bench/sweeps/2026-11-23_item16-via-pair-prep/fixtures/" + dir + "/" + dir + ".dsn";
    return read_dsn(read_text(path));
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

void check_via_attempts_accounting(const RouteResult& r) {
    for (const char* pname : {"via pair removal", "layer-change reroute"}) {
        const PhaseProfile& p = find_phase(r, pname);
        long long exp_sum = 0, coarse_sum = 0, search_sum = 0;
        for (const auto& a : p.via_attempts) {
            CHECK_FALSE(a.net.empty());
            CHECK_FALSE(a.mode.empty());
            CHECK_FALSE(a.outcome.empty());
            CHECK(a.expansions >= 0);
            CHECK(a.coarse_expansions >= 0);
            CHECK(a.coarse_expansions <= a.expansions);
            CHECK(a.searches >= 1);
            exp_sum += a.expansions;
            coarse_sum += a.coarse_expansions;
            search_sum += a.searches;
        }
        CHECK(exp_sum == p.expansions);
        CHECK(coarse_sum == p.coarse_expansions);
        CHECK(search_sum == p.searches);
    }
}

void check_identical(const Board& b, const RouteResult& want, const RouteResult& r) {
    CHECK(to_ses(b, r) == to_ses(b, want));
    CHECK(r.expansions == want.expansions);
    CHECK(r.searches == want.searches);
    CHECK(r.connections_routed == want.connections_routed);
    CHECK(r.nets_complete == want.nets_complete);
    CHECK(r.notes == want.notes);
    CHECK(r.stopped_early == want.stopped_early);
    REQUIRE(r.phases.size() == want.phases.size());
    for (std::size_t i = 0; i < r.phases.size(); ++i) {
        INFO("phase " << r.phases[i].name);
        CHECK(r.phases[i].name == want.phases[i].name);
        CHECK(r.phases[i].expansions == want.phases[i].expansions);
        CHECK(r.phases[i].searches == want.phases[i].searches);
        CHECK(r.phases[i].coarse_expansions == want.phases[i].coarse_expansions);
        CHECK(r.phases[i].batches == want.phases[i].batches);
        CHECK(r.phases[i].batched_nets == want.phases[i].batched_nets);
        CHECK(r.phases[i].parallel_expansions == want.phases[i].parallel_expansions);
        CHECK(r.phases[i].repeats == want.phases[i].repeats);
        CHECK(r.phases[i].via_attempts == want.phases[i].via_attempts);
    }
    CHECK(r.work.stamps == want.work.stamps);
    CHECK(r.work.conflict_checks == want.work.conflict_checks);
    CHECK(r.work.exact_edge_checks == want.work.exact_edge_checks);
    CHECK(r.work.edge_cache_lookups == want.work.edge_cache_lookups);
    CHECK(r.work.via_checks == want.work.via_checks);
    CHECK(r.work.class_disk_lookups == want.work.class_disk_lookups);
    CHECK(r.work.class_occupancy_lookups == want.work.class_occupancy_lookups);
    CHECK(r.work.search_table_inserts == want.work.search_table_inserts);
    REQUIRE(r.top_searches.size() == want.top_searches.size());
    for (std::size_t i = 0; i < r.top_searches.size(); ++i) {
        CHECK(r.top_searches[i].net == want.top_searches[i].net);
        CHECK(r.top_searches[i].phase == want.top_searches[i].phase);
        CHECK(r.top_searches[i].expansions == want.top_searches[i].expansions);
        CHECK(r.top_searches[i].found == want.top_searches[i].found);
    }
}

// Multi-net board with removable vias across all 4 LCR tiers: an 8-pad power daisy-chain
// (Tier 1b + same-net 0-via merge), a 4-pad through-hole net (whole_0via / swap_whole),
// crossing signal nets (swap_pair / swap_tail / swap_0via), a T-branch net (sub-stretch split),
// and a wide-class net (neck-down narrow flags + exact copper overlay).
Board multi_tier_board() {
    BoardSpec s;
    s.w = 56000;
    s.h = 38000;
    s.layers = 2;
    // 8-pad through-hole power net across the top-middle band with F.Cu keepouts forcing vias initially.
    krtest::NetDef pwr{"PWR", {}};
    for (int i = 0; i < 8; ++i) {
        const std::string ref = "PW" + std::to_string(i + 1);
        s.comps.push_back({"TP1", ref, 5000.0 + i * 6500.0, 9000.0});
        pwr.pins.push_back(ref + "-1");
    }
    s.nets.push_back(pwr);

    // 4-pad through-hole net (exercises whole_0via and swap_whole).
    s.comps.push_back({"TP1", "TH1", 7000, 16000});
    s.comps.push_back({"TP1", "TH2", 22000, 16000});
    s.comps.push_back({"TP1", "TH3", 36000, 16000});
    s.comps.push_back({"TP1", "TH4", 49000, 16000});
    s.nets.push_back({"TH4", {"TH1-1", "TH2-1", "TH3-1", "TH4-1"}});

    // T-branch net with 3 pads (exercises sub-stretch cut around interior junction).
    s.comps.push_back({"TP1", "TB1", 6000, 24000});
    s.comps.push_back({"TP1", "TB2", 50000, 24000});
    s.comps.push_back({"TP1", "TB3", 28000, 33000});
    s.nets.push_back({"TBR", {"TB1-1", "TB2-1", "TB3-1"}});

    // Crossing vertical and horizontal SMD/TH signals forcing multi-net push-aside swaps.
    for (int i = 0; i < 5; ++i) {
        const double x = 11000.0 + i * 8500.0;
        const std::string a = "VA" + std::to_string(i);
        const std::string b = "VB" + std::to_string(i);
        s.comps.push_back({(i % 2 == 0) ? "SMD1" : "TP1", a, x, 3500.0});
        s.comps.push_back({(i % 2 == 0) ? "SMD1" : "TP1", b, x, 34500.0});
        s.nets.push_back({"V" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    for (int i = 0; i < 4; ++i) {
        const double y = 12500.0 + i * 5500.0;
        const std::string a = "HA" + std::to_string(i);
        const std::string b = "HB" + std::to_string(i);
        s.comps.push_back({"SMD1", a, 3500.0, y});
        s.comps.push_back({"SMD1", b, 52500.0, y});
        s.nets.push_back({"H" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  14000 6500  16000 6500  16000 11500  14000 11500))\n"
        "    (keepout \"\" (polygon F.Cu 0  34000 6500  36000 6500  36000 11500  34000 11500))\n"
        "    (keepout \"\" (polygon F.Cu 0  24000 20500 32000 20500 32000 27500  24000 27500))\n";
    s.classes = "    (class wide PWR H0 (rule (width 300) (clearance 300)))\n";
    return read_dsn(make_dsn(s));
}

// Two symmetric through-hole nets (A near top, B near bottom) separated from their right pads
// by a full-height F.Cu wall with ONE narrow single-track slot at the exact vertical midpoint,
// plus a B.Cu keepout on the left forcing each net to start on F.Cu and drop ONE via to B.Cu
// (no A-B-A return pair for via-pair removal, and detour > 3x via cost so cleanup keeps both
// vias). In layer-change reroute both A and B find a 0-via F.Cu detour through the exact same
// center slot in the same parallel wave; canonical commit accepts one and marks the other
// `wave_conflict` with zero clearance violations.
Board competing_channel_board() {
    BoardSpec s;
    s.w = 32000;
    s.h = 36000;
    s.layers = 2;
    s.comps = {
        {"TP1", "A1", 4000, 11000}, {"TP1", "A2", 28000, 11000},
        {"TP1", "B1", 4000, 25000}, {"TP1", "B2", 28000, 25000},
    };
    s.nets = {
        {"A", {"A1-1", "A2-1"}},
        {"B", {"B1-1", "B2-1"}},
    };
    // Center slot at y = 17350..18650 (1.30 mm): fits ONE 250 um track cleanly, cannot fit two.
    s.extra_structure =
        "    (keepout \"\" (polygon B.Cu 0   7000 -100   9500 -100   9500 36100   7000 36100))\n"
        "    (keepout \"\" (polygon F.Cu 0  15000 -100  17000 -100  17000 17350  15000 17350))\n"
        "    (keepout \"\" (polygon F.Cu 0  15000 18650 17000 18650 17000 36100  15000 36100))\n";
    return read_dsn(make_dsn(s));
}

// 4-layer board with disjoint SMD layers + keepout obstacles to exercise conn_elev and swap_1via.
Board four_layer_board() {
    BoardSpec s;
    s.w = 48000;
    s.h = 32000;
    s.layers = 4;
    s.extra_library =
        "    (image SMD1B (pin RectB 1 0 0))\n"
        "    (padstack RectB (shape (rect B.Cu -400 -500 400 500)) (attach off))\n";
    for (int i = 0; i < 6; ++i) {
        const double y = 6000.0 + i * 4000.0;
        const std::string a = "L" + std::to_string(i);
        const std::string b = "R" + std::to_string(i);
        s.comps.push_back({"SMD1", a, 5000.0, y});
        s.comps.push_back({"SMD1B", b, 43000.0, y});
        s.nets.push_back({"D" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    for (int i = 0; i < 4; ++i) {
        const double x = 14000.0 + i * 6500.0;
        const std::string a = "T" + std::to_string(i);
        const std::string b = "B" + std::to_string(i);
        s.comps.push_back({"SMD1", a, x, 3500.0});
        s.comps.push_back({"SMD1", b, x, 28500.0});
        s.nets.push_back({"C" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0   20000 4000  24000 4000  24000 28000  20000 28000))\n"
        "    (keepout \"\" (polygon B.Cu 0   25000 4000  29000 4000  29000 28000  25000 28000))\n";
    return read_dsn(make_dsn(s));
}

// Crowded multi-net 2-layer board with many vias that hits the 100k via-reduction work floor.
Board budget_cap_board() {
    std::mt19937 rng(740074u);
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.layers = 2;
    const int nnets = 24;
    int k = 0;
    for (int n = 0; n < nnets; ++n) {
        const int np = 2 + static_cast<int>(rng() % 3);
        krtest::NetDef nd{"N" + std::to_string(n), {}};
        for (int p = 0; p < np; ++p) {
            const std::string ref = "P" + std::to_string(k++);
            const double x = 1500.0 + static_cast<double>(rng() % 43) * 500.0;
            const double y = 1500.0 + static_cast<double>(rng() % 31) * 500.0;
            s.comps.push_back({(n % 3 == 0) ? "TP1" : "SMD1", ref, x, y});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    return read_dsn(make_dsn(s));
}

RouteResult run_with_via_budget(const Board& b, const RouterOptions& raw, long long via_budget) {
    const RouterOptions o = detail::with_margin(raw);
    grid_router::GridRouter gr(b, o, raw);
    gr.set_test_via_budget(via_budget);
    return gr.run();
}

}  // namespace

TEST_CASE("parallel via reduce: multi-tier removable vias and push-aside swaps are 1t==4t==8t identical",
          "[router][parallel_via_reduce]") {
    const Board b = multi_tier_board();
    RouterOptions o_no = base_opts();
    o_no.cleanup = false;
    o_no.threads = 1;
    const RouteResult raw = route_board(b, o_no);
    check_sound(b, raw);

    RouterOptions o = base_opts();
    o.threads = 1;
    const RouteResult r1 = route_board(b, o);
    check_sound(b, r1);
    check_via_attempts_accounting(r1);
    CHECK(total_vias(r1) < total_vias(raw));
    const PhaseProfile& lcr1 = find_phase(r1, "layer-change reroute");
    CHECK(lcr1.expansions > 0);
    CHECK(lcr1.batches > 0);
    CHECK(lcr1.batched_nets > 0);
    CHECK(lcr1.parallel_expansions <= lcr1.expansions);

    for (int threads : {4, 8}) {
        o.threads = threads;
        o.pool_shuffle = 0;
        const RouteResult rt = route_board(b, o);
        check_sound(b, rt);
        check_via_attempts_accounting(rt);
        check_identical(b, r1, rt);
    }
    o.threads = 4;
    o.pool_shuffle = 0x74c0ffeeULL;
    const RouteResult rs = route_board(b, o);
    check_sound(b, rs);
    check_via_attempts_accounting(rs);
    check_identical(b, r1, rs);
}

TEST_CASE("parallel via reduce: item16 fixtures match clean copper and 1t==4t==8t identity",
          "[router][parallel_via_reduce]") {
    for (const char* dir : {"f1_th_only_via_pair", "f2_th_only_pin_switch", "f3_signal_trunk_via_pair_4l",
                            "f4_smd_same_layer_bounce", "f5_necessary_via_pair_keep", "f6_power_daisy_chain_guard"}) {
        CAPTURE(dir);
        const Board b = load_fixture(dir);
        RouterOptions o;
        o.self_check = true;
        o.wide_batch = true;
        o.threads = 1;
        const RouteResult r1 = route_board(b, o);
        check_sound(b, r1, /*edge_clr=*/0);
        check_via_attempts_accounting(r1);
        for (int threads : {4, 8}) {
            o.threads = threads;
            const RouteResult rt = route_board(b, o);
            check_sound(b, rt, /*edge_clr=*/0);
            check_identical(b, r1, rt);
        }
    }
}

TEST_CASE("parallel via reduce: competing nets sharing one narrow channel resolve deterministically",
          "[router][parallel_via_reduce]") {
    const Board b = competing_channel_board();
    RouterOptions o_no = base_opts();
    o_no.cleanup = false;
    o_no.threads = 1;
    const RouteResult raw = route_board(b, o_no);
    check_sound(b, raw);
    REQUIRE(total_vias(raw) >= 2);  // both symmetric nets cross the F.Cu wall with 1 via each

    RouterOptions o = base_opts();
    o.threads = 1;
    const RouteResult r1 = route_board(b, o);
    check_sound(b, r1);
    check_via_attempts_accounting(r1);
    // Exactly one net claims the single-track F.Cu slot (dropping 1 via), while the other
    // cannot share the slot and stays clean with 1 via and zero violations.
    CHECK(total_vias(r1) < total_vias(raw));
    CHECK(total_vias(r1) >= 1);

    const PhaseProfile& lcr = find_phase(r1, "layer-change reroute");
    const bool saw_wave_conflict = std::any_of(lcr.via_attempts.begin(), lcr.via_attempts.end(),
                                               [](const ViaReduceAttempt& a) { return a.outcome == "wave_conflict"; });
    CHECK(saw_wave_conflict);

    for (int threads : {4, 8}) {
        o.threads = threads;
        o.pool_shuffle = 0;
        const RouteResult rt = route_board(b, o);
        check_sound(b, rt);
        check_via_attempts_accounting(rt);
        check_identical(b, r1, rt);
    }
    o.threads = 8;
    o.pool_shuffle = 0xdeadbeef74ULL;
    const RouteResult rs = route_board(b, o);
    check_sound(b, rs);
    check_identical(b, r1, rs);
}

TEST_CASE("parallel via reduce: 4-layer disjoint elevated and 1-via swap paths are deterministic",
          "[router][parallel_via_reduce]") {
    const Board b = four_layer_board();
    RouterOptions o = base_opts();
    o.threads = 1;
    const RouteResult r1 = route_board(b, o);
    check_sound(b, r1);
    check_via_attempts_accounting(r1);

    for (int threads : {4, 8}) {
        o.threads = threads;
        const RouteResult rt = route_board(b, o);
        check_sound(b, rt);
        check_identical(b, r1, rt);
    }
}

TEST_CASE("parallel via reduce: budget-cap determinism across 1t, 4t, 8t, and shuffle",
          "[router][parallel_via_reduce][budget]") {
    const Board b = budget_cap_board();
    RouterOptions o = base_opts();
    o.threads = 1;
    const RouteResult full = route_board(b, o);
    check_sound(b, full);
    const PhaseProfile& lcr_full = find_phase(full, "layer-change reroute");
    REQUIRE(lcr_full.expansions > 2000);
    // Cut via-reduction budget mid-way through layer-change reroute (including via pair work).
    const PhaseProfile& vpr_full = find_phase(full, "via pair removal");
    const long long cut = vpr_full.expansions + lcr_full.expansions / 2;

    const RouteResult r1 = run_with_via_budget(b, o, cut);
    check_sound(b, r1);
    check_via_attempts_accounting(r1);
    const bool hit_budget = std::any_of(r1.notes.begin(), r1.notes.end(), [](const std::string& s) {
        return s.find("via reduction stopped at its work budget") != std::string::npos;
    });
    CHECK(hit_budget);
    CHECK(find_phase(r1, "layer-change reroute").expansions < lcr_full.expansions);

    for (int threads : {4, 8}) {
        o.threads = threads;
        o.pool_shuffle = 0;
        const RouteResult rt = run_with_via_budget(b, o, cut);
        check_sound(b, rt);
        check_via_attempts_accounting(rt);
        check_identical(b, r1, rt);
    }
    o.threads = 4;
    o.pool_shuffle = 0x123456789abcdef0ULL;
    const RouteResult rs = run_with_via_budget(b, o, cut);
    check_sound(b, rs);
    check_identical(b, r1, rs);
}

TEST_CASE("parallel via reduce: default mode (!wide_batch) stays serial and cancel stops cleanly",
          "[router][parallel_via_reduce]") {
    const Board b = multi_tier_board();
    {
        RouterOptions o = base_opts();
        o.wide_batch = false;
        o.threads = 1;
        const RouteResult d1 = route_board(b, o);
        check_sound(b, d1);
        check_via_attempts_accounting(d1);
        const PhaseProfile& lcr = find_phase(d1, "layer-change reroute");
        CHECK(lcr.batches == 0);
        CHECK(lcr.parallel_expansions == 0);

        o.threads = 4;
        const RouteResult d4 = route_board(b, o);
        check_sound(b, d4);
        check_identical(b, d1, d4);
    }
    {
        RouterOptions o = base_opts();
        o.threads = 4;
        o.verbose = true;
        std::atomic<bool> stop{false};
        o.log = [&](const std::string& s) {
            if (s.find("layer-reroute ") != std::string::npos) stop.store(true, std::memory_order_relaxed);
        };
        o.cancel = [&] { return stop.load(std::memory_order_relaxed); };
        o.cancel_poll_ms = 0;
        const RouteResult r = route_board(b, o);
        CHECK(r.stopped_early);
        check_sound(b, r);
    }
}
