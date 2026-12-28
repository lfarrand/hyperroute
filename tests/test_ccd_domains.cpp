// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Step MC8 (plan item 80): Two-CCD / multi-L3 topology discovery, ForkGraph spatial job-domain
// partitioning, local-first / cross-domain work stealing, and router bit-identity tests.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "ccd_domains.hpp"
#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "scheduler.hpp"

using namespace kr;
using namespace kr::detail;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

const auto never = [] { return false; };

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "ccd", "ccd.dsn");
    return os.str();
}

RouterOptions base_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

void check_sound(const Board& b, const RouteResult& r) {
    CHECK(verify_routes(b, r, base_opts()).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    int complete = 0;
    for (std::size_t n = 0; n < r.nets.size(); ++n) {
        if (r.nets[n].complete() && r.nets[n].connections > 0) {
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
            ++complete;
        }
    }
    CHECK(complete > 0);
}

// Wide board with 18 crossing 2-layer nets: triggers --wide-batch waves, cleanup, and parallel
// layer-change reroute (via reduction) while remaining fast for CI.
Board wide_crossing_board() {
    BoardSpec s;
    s.w = 34000;
    s.h = 12000;
    s.layers = 2;
    std::mt19937 rng(8080u);
    int pid = 0;
    for (int n = 0; n < 20; ++n) {
        const bool west = (n % 2 == 0);
        const double x_base = west ? 2000.0 : 18000.0;
        const std::string a = "P" + std::to_string(pid++);
        const std::string b = "P" + std::to_string(pid++);
        const double x0 = x_base + static_cast<double>(rng() % 26) * 500.0;
        const double y0 = 1500.0 + static_cast<double>(rng() % 18) * 500.0;
        const double x1 = x_base + static_cast<double>(rng() % 26) * 500.0;
        const double y1 = 1500.0 + static_cast<double>(rng() % 18) * 500.0;
        s.comps.push_back({"TP1", a, x0, y0});
        s.comps.push_back({"TP1", b, x1, y1});
        if (n % 5 == 0) {
            const std::string c = "P" + std::to_string(pid++);
            const double x2 = x_base + static_cast<double>(rng() % 26) * 500.0;
            const double y2 = 1500.0 + static_cast<double>(rng() % 18) * 500.0;
            s.comps.push_back({"TP1", c, x2, y2});
            s.nets.push_back({"N" + std::to_string(n), {a + "-1", b + "-1", c + "-1"}});
        } else {
            s.nets.push_back({"N" + std::to_string(n), {a + "-1", b + "-1"}});
        }
    }
    return read_dsn(make_dsn(s));
}

// Disjoint-window grid board: forms batches >= 4 nets under default mode and --first-pass-at-once.
Board disjoint_grid_board() {
    BoardSpec s;
    s.w = 32000;
    s.h = 14000;
    int k = 0;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 6; ++col) {
            const std::string a = "A" + std::to_string(k);
            const std::string b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 5000.0, 1500.0 + row * 4000.0});
            s.comps.push_back({"TP1", b, 3500.0 + col * 5000.0, 2500.0 + row * 4000.0});
            s.nets.push_back({"G" + std::to_string(k), {a + "-1", b + "-1"}});
            ++k;
        }
    }
    return read_dsn(make_dsn(s));
}

// Congested two-layer board with crossing nets for the wide-batch comparison.
Board congested_second_chance_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 12000;
    s.layers = 2;
    for (int i = 0; i < 16; ++i) {
        const std::string a = "L" + std::to_string(i);
        const std::string b = "R" + std::to_string(i);
        const double y = 1200.0 + i * 600.0;
        s.comps.push_back({"SMD1", a, 2000.0 + (i % 4) * 1500.0, y});
        s.comps.push_back({"SMD1", b, 22000.0 - (i % 4) * 1500.0, 10800.0 - (i * 600.0)});
        s.nets.push_back({"X" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("ccd_domains: build_l3_topology handles dual-CCD, partial masks, and fallbacks", "[ccd_domains]") {
    // Symmetric dual-CCD (Ryzen 9 9950X3D2 shape: CCD0 0..15, CCD1 16..31), unsorted + duplicated.
    const CcdTopology dual = build_l3_topology(
        {{0, 0xFFFF0000ull}, {0, 0x0000FFFFull}, {0, 0x0000FFFFull}}, 0, 0xFFFFFFFFull);
    REQUIRE(dual.domain_count() == 2);
    CHECK(dual.multi_domain());
    CHECK(dual.affinity_clean);
    CHECK(dual.domains[0].mask == 0x0000FFFFull);
    CHECK(dual.domains[0].logical_cpus == 16);
    CHECK(dual.domains[1].mask == 0xFFFF0000ull);
    CHECK(dual.domains[1].logical_cpus == 16);

    WorkerPool pool(24);
    pool.configure_domains(dual);
    CHECK(pool.multi_domain());
    CHECK_FALSE(pool.domain_affinity_clean());
    pool.configure_domains(dual, true);
    CHECK(pool.domain_affinity_clean());
    pool.configure_domains(build_l3_topology({{0, 0xff}, {0, 0xffff00}}, 0, 0xffffff), true);
    CHECK_FALSE(pool.multi_domain());
    CHECK_FALSE(pool.domain_affinity_clean());
    CHECK(pool.worker_domain(23) == 0);
    const auto groups = build_l3_topology({{0, 0xff}, {0, 0xff00}, {1, 0xff}}, 0, 0xffff);
    CHECK_FALSE(groups.multi_domain());
    CHECK_FALSE(groups.affinity_clean);
    CHECK(apply_domain_affinity(CcdDomain{1, 1, 1}, true) == 0);

    // Partial process affinity covering half of each CCD: still 2 domains, but affinity_clean is false.
    const CcdTopology partial = build_l3_topology({{0, 0x0000FFFFull}, {0, 0xFFFF0000ull}}, 0, 0x00FF00FFull);
    REQUIRE(partial.domain_count() == 2);
    CHECK(partial.multi_domain());
    CHECK_FALSE(partial.affinity_clean);
    CHECK(partial.domains[0].mask == 0x000000FFull);
    CHECK(partial.domains[0].logical_cpus == 8);
    CHECK(partial.domains[1].mask == 0x00FF0000ull);
    CHECK(partial.domains[1].logical_cpus == 8);

    // Process pinned to CCD0 alone: collapses to 1 unified domain.
    const CcdTopology one_ccd = build_l3_topology({{0, 0x0000FFFFull}, {0, 0xFFFF0000ull}}, 0, 0x0000FFFFull);
    CHECK(one_ccd.domain_count() == 1);
    CHECK_FALSE(one_ccd.multi_domain());
    CHECK_FALSE(one_ccd.affinity_clean);

    // Overlapping masks: affinity_clean must be false.
    const CcdTopology overlap = build_l3_topology({{0, 0x00FFull}, {0, 0x0FF0ull}}, 0, 0xFFFFull);
    REQUIRE(overlap.domain_count() == 2);
    CHECK_FALSE(overlap.affinity_clean);

    // Empty / zero process mask / single L3 mask fallbacks.
    CHECK_FALSE(build_l3_topology({}, 0, 0xFFFFull).multi_domain());
    CHECK_FALSE(build_l3_topology({{0, 0xFFFFull}}, 0, 0).multi_domain());
    CHECK_FALSE(build_l3_topology({{0, 0xFFFFull}}, 0, 0xFFFFull).multi_domain());
}

TEST_CASE("ccd_domains: live L3 discovery, mock topology, and ScopedTopologyOverride", "[ccd_domains]") {
    const CcdTopology live = detect_l3_domains();
    REQUIRE(live.domain_count() >= 1);
    for (const auto& d : live.domains) {
        CHECK(d.logical_cpus >= 1);
    }
    if (live.multi_domain()) {
        for (std::size_t i = 0; i < live.domains.size(); ++i) {
            CHECK(live.domains[i].mask != 0);
            CHECK(live.domains[i].logical_cpus == static_cast<std::size_t>(std::popcount(live.domains[i].mask)));
            if (i > 0) {
                CHECK(std::countr_zero(live.domains[i - 1].mask) < std::countr_zero(live.domains[i].mask));
            }
        }
    }
    if (live.affinity_clean) {
        uint64_t used = 0;
        for (const auto& d : live.domains) {
            CHECK((used & d.mask) == 0);
            CHECK(d.group == live.domains.front().group);
            used |= d.mask;
        }
    }

    // Affinity helpers are safe no-ops when disabled or given zero mask.
    CHECK(apply_domain_affinity(CcdDomain{0xFFFFull, 0, 16}, false) == 0);
    CHECK(apply_domain_affinity(CcdDomain{0, 0, 0}, true) == 0);
    restore_domain_affinity(0);

    // Mock topology & nested ScopedTopologyOverride.
    const CcdTopology mock2 = make_mock_topology(2, 16);
    CHECK(mock2.domain_count() == 2);
    CHECK(mock2.multi_domain());
    CHECK_FALSE(mock2.affinity_clean);
    CHECK(mock2.domains[0].mask == 0x0000FFFFull);
    CHECK(mock2.domains[1].mask == 0xFFFF0000ull);
    {
        ScopedTopologyOverride outer(mock2);
        CHECK(detect_l3_domains().domain_count() == 2);
        {
            ScopedTopologyOverride inner(make_mock_topology(4, 8));
            CHECK(detect_l3_domains().domain_count() == 4);
        }
        CHECK(detect_l3_domains().domain_count() == 2);
    }
    CHECK(detect_l3_domains().domain_count() == live.domain_count());
}

TEST_CASE("ccd_domains: spatial median bisection (X vs Y axis, degenerate spans, LPT order)", "[ccd_domains]") {
    // Wide board (video aspect ratio 3445 x 1181): must split along X with LPT inside each bucket.
    std::vector<SpatialJob> jobs;
    for (std::size_t i = 0; i < 10; ++i) {
        // West jobs: indices 0..4 (cx = 100..500), East jobs: indices 5..9 (cx = 2500..2900).
        const double cx = (i < 5) ? (100.0 + static_cast<double>(i) * 100.0) : (2500.0 + static_cast<double>(i - 5) * 100.0);
        const double cy = 500.0 + static_cast<double>(i % 3) * 100.0;
        const double wt = static_cast<double>((i * 7) % 11);
        jobs.push_back({i, cx, cy, wt});
    }
    const auto x_buckets = partition_spatial_jobs(jobs, 2, 3445.0, 1181.0);
    REQUIRE(x_buckets.size() == 2);
    REQUIRE(x_buckets[0].size() == 5);
    REQUIRE(x_buckets[1].size() == 5);
    for (std::size_t idx : x_buckets[0]) CHECK(idx < 5);
    for (std::size_t idx : x_buckets[1]) CHECK(idx >= 5);
    // Verify LPT ordering inside each bucket.
    for (const auto& b : x_buckets) {
        for (std::size_t k = 1; k < b.size(); ++k) {
            CHECK(jobs[b[k - 1]].weight >= jobs[b[k]].weight);
        }
    }

    // Tall board (1000 x 3000): must split along Y.
    std::vector<SpatialJob> y_jobs;
    for (std::size_t i = 0; i < 8; ++i) {
        const double cx = 100.0 + static_cast<double>(i % 4) * 200.0;
        const double cy = (i < 4) ? (100.0 + static_cast<double>(i) * 50.0) : (2000.0 + static_cast<double>(i - 4) * 50.0);
        y_jobs.push_back({i, cx, cy, static_cast<double>(i)});
    }
    const auto y_buckets = partition_spatial_jobs(y_jobs, 2, 1000.0, 3000.0);
    REQUIRE(y_buckets.size() == 2);
    REQUIRE(y_buckets[0].size() == 4);
    REQUIRE(y_buckets[1].size() == 4);
    for (std::size_t idx : y_buckets[0]) CHECK(idx < 4);
    for (std::size_t idx : y_buckets[1]) CHECK(idx >= 4);

    // Degenerate preferred axis: wide board where all X are equal -> falls back to Y split.
    std::vector<SpatialJob> deg_x;
    for (std::size_t i = 0; i < 6; ++i) deg_x.push_back({i, 500.0, static_cast<double>(i) * 100.0, 1.0});
    const auto deg_x_b = partition_spatial_jobs(deg_x, 2, 3000.0, 1000.0);
    REQUIRE(deg_x_b[0].size() == 3);
    REQUIRE(deg_x_b[1].size() == 3);
    for (std::size_t idx : deg_x_b[0]) CHECK(idx < 3);
    for (std::size_t idx : deg_x_b[1]) CHECK(idx >= 3);

    // Degenerate Y axis on tall board -> falls back to X split.
    std::vector<SpatialJob> deg_y;
    for (std::size_t i = 0; i < 6; ++i) deg_y.push_back({i, static_cast<double>(i) * 100.0, 500.0, 1.0});
    const auto deg_y_b = partition_spatial_jobs(deg_y, 2, 1000.0, 3000.0);
    for (std::size_t idx : deg_y_b[0]) CHECK(idx < 3);
    for (std::size_t idx : deg_y_b[1]) CHECK(idx >= 3);

    // Unspecified board dimensions (0, 0) + 4 domains + odd count + edge cases.
    const auto q4 = partition_spatial_jobs(jobs, 4, 0.0, 0.0);
    REQUIRE(q4.size() == 4);
    std::set<std::size_t> seen;
    for (const auto& b : q4) {
        for (std::size_t idx : b) seen.insert(idx);
    }
    CHECK(seen.size() == jobs.size());

    // Single domain returns pure LPT order; empty and zero-domain return cleanly.
    const auto one = partition_spatial_jobs(jobs, 1, 3445.0, 1181.0);
    REQUIRE(one.size() == 1);
    REQUIRE(one[0].size() == jobs.size());
    CHECK(partition_spatial_jobs(jobs, 0, 100.0, 100.0).empty());
    CHECK(partition_spatial_jobs({}, 2, 100.0, 100.0).size() == 2);

    // Centroid helpers: stamped box, terminal fallback, empty fallback, path centroid.
    auto dec = [](int u, int& x, int& y) {
        x = u % 100;
        y = u / 100;
    };
    const auto c_box = net_spatial_centroid(true, {10, 20, 30, 40}, {}, 100, 100, dec);
    CHECK(c_box.first == 20.0);
    CHECK(c_box.second == 30.0);
    const std::vector<std::vector<int>> terms = {{}, {10 + 20 * 100}, {50 + 60 * 100}};
    const auto c_term = net_spatial_centroid(false, {0, 0, -1, -1}, terms, 100, 100, dec);
    CHECK(c_term.first == 30.0);
    CHECK(c_term.second == 40.0);
    const auto c_empty = net_spatial_centroid(false, {0, 0, -1, -1}, {}, 100, 80, dec);
    CHECK(c_empty.first == 50.0);
    CHECK(c_empty.second == 40.0);
    const auto p_cent = path_spatial_centroid({10 + 10 * 100, 20 + 20 * 100, 30 + 30 * 100}, 100, 100, dec);
    CHECK(p_cent.first == 20.0);
    CHECK(p_cent.second == 20.0);
    const auto p_empty = path_spatial_centroid({}, 100, 80, dec);
    CHECK(p_empty.first == 50.0);
    CHECK(p_empty.second == 40.0);
}

TEST_CASE("ccd_domains: WorkerPool local-first dispatch and cross-domain work stealing", "[ccd_domains][pool]") {
    // 1-worker pool stays single-domain even when configured with a 2-domain topology.
    {
        WorkerPool solo(1);
        solo.configure_domains(make_mock_topology(2, 16));
        CHECK_FALSE(solo.multi_domain());
        CHECK(solo.domain_count() == 1);
        std::vector<std::size_t> order;
        std::vector<SpatialJob> sj = {{0, 10, 0, 1.0}, {1, 20, 0, 5.0}, {2, 30, 0, 3.0}, {3, 40, 0, 2.0}};
        solo.run_spatial(sj, 100.0, 50.0, [&](std::size_t, std::size_t k) { order.push_back(k); }, never);
        CHECK(order == std::vector<std::size_t>{1, 2, 3, 0});  // LPT fallback
    }

    WorkerPool pool(4);
    pool.configure_domains(make_mock_topology(2, 16));
    REQUIRE(pool.multi_domain());
    REQUIRE(pool.domain_count() == 2);
    CHECK_FALSE(pool.domain_affinity_clean());
    CHECK(pool.worker_domain(0) == 0);
    CHECK(pool.worker_domain(1) == 1);
    CHECK(pool.worker_domain(2) == 0);
    CHECK(pool.worker_domain(3) == 1);

    // Local-first test: 16 jobs (8 West, 8 East). Synchronize until one Domain 0 worker runs a West
    // job and one Domain 1 worker runs an East job.
    {
        std::vector<SpatialJob> jobs;
        for (std::size_t i = 0; i < 16; ++i) {
            const double cx = (i < 8) ? (10.0 + static_cast<double>(i)) : (200.0 + static_cast<double>(i));
            jobs.push_back({i, cx, 50.0, static_cast<double>(16 - i)});
        }
        std::vector<std::atomic<int>> ran(16);
        std::atomic<int> local_hits{0};
        std::mutex m;
        std::condition_variable cv;
        bool d0_west = false, d1_east = false;
        pool.run_spatial(
            jobs, 300.0, 100.0,
            [&](std::size_t w, std::size_t k) {
                ran[k].fetch_add(1);
                const std::size_t wd = pool.worker_domain(w);
                const std::size_t jd = (k < 8) ? 0u : 1u;
                if (wd == jd) local_hits.fetch_add(1);
                std::unique_lock<std::mutex> lock(m);
                if (wd == 0 && jd == 0) d0_west = true;
                if (wd == 1 && jd == 1) d1_east = true;
                if (d0_west && d1_east) cv.notify_all();
                else cv.wait(lock, [&] { return d0_west && d1_east; });
            },
            never);
        for (auto& c : ran) CHECK(c.load() == 1);
        CHECK(d0_west);
        CHECK(d1_east);
        CHECK(local_hits.load() >= 2);
    }

    // Cross-domain work-stealing fallback test: Domain 0's first jobs wait until a Domain 1 worker
    // drains its East queue and steals a West (Domain 0) job! Deterministic, no wall-clock sleep.
    {
        std::vector<SpatialJob> jobs;
        for (std::size_t i = 0; i < 16; ++i) {
            const double cx = (i < 8) ? (10.0 + static_cast<double>(i)) : (200.0 + static_cast<double>(i));
            jobs.push_back({i, cx, 50.0, static_cast<double>(16 - i)});
        }
        std::vector<std::atomic<int>> ran(16);
        std::mutex m;
        std::condition_variable cv;
        bool stolen_west_by_d1 = false;
        const long long cross_before = pool.tasks_stolen_cross_domain();
        pool.run_spatial(
            jobs, 300.0, 100.0,
            [&](std::size_t w, std::size_t k) {
                ran[k].fetch_add(1);
                const std::size_t wd = pool.worker_domain(w);
                if (k < 8) {
                    std::unique_lock<std::mutex> lock(m);
                    if (wd == 1) {
                        stolen_west_by_d1 = true;
                        cv.notify_all();
                    } else {
                        cv.wait(lock, [&] { return stolen_west_by_d1; });
                    }
                }
            },
            never);
        for (auto& c : ran) CHECK(c.load() == 1);
        CHECK(stolen_west_by_d1);
        CHECK(pool.tasks_stolen_cross_domain() > cross_before);
    }

    // Small wave (< kSpatialMinJobs) & empty wave & exception & stop & reconfigure back to 1 domain.
    pool.run_spatial({}, 100.0, 50.0, [](std::size_t, std::size_t) {}, never);
    {
        std::vector<SpatialJob> tiny = {{0, 10, 0, 2.0}, {1, 90, 0, 1.0}};
        std::atomic<int> cnt{0};
        pool.run_spatial(tiny, 100.0, 50.0, [&](std::size_t, std::size_t) { cnt.fetch_add(1); }, never);
        CHECK(cnt.load() == 2);
    }
    {
        std::vector<SpatialJob> jobs;
        for (std::size_t i = 0; i < 12; ++i) jobs.push_back({i, static_cast<double>(i) * 10.0, 0.0, 1.0});
        CHECK_THROWS_AS(pool.run_spatial(
                            jobs, 200.0, 50.0,
                            [](std::size_t, std::size_t k) {
                                if (k == 5) throw std::runtime_error("boom");
                            },
                            never),
                        std::runtime_error);
        std::atomic<int> stopped_ran{0};
        pool.run_spatial(
            jobs, 200.0, 50.0, [&](std::size_t, std::size_t) { stopped_ran.fetch_add(1); },
            [&] { return stopped_ran.load() >= 4; });
        CHECK(stopped_ran.load() >= 4);
        CHECK(stopped_ran.load() < 12);
    }
    pool.configure_domains(make_mock_topology(1, 16));
    CHECK_FALSE(pool.multi_domain());
    CHECK(pool.domain_count() == 1);
}

TEST_CASE("ccd_domains: router bit-identity under mock 2-domain and live topologies", "[ccd_domains][router]") {
    const Board wide = wide_crossing_board();
    const Board grid = disjoint_grid_board();
    const Board cong = congested_second_chance_board();

    // 1. Default disjoint-window batches and --first-pass-at-once: 1-domain 1t == mock 2-domain 4t.
    for (bool at_once : {false, true}) {
        RouterOptions o1 = base_opts();
        o1.threads = 1;
        o1.first_pass_at_once = at_once;
        RouteResult base;
        {
            ScopedTopologyOverride ov1(make_mock_topology(1, 16));
            base = route_board(grid, o1);
        }
        check_sound(grid, base);
        const std::string want = render_ses(grid, base);

        RouterOptions o4 = o1;
        o4.threads = 4;
        RouteResult r4;
        {
            ScopedTopologyOverride ov2(make_mock_topology(2, 16));
            r4 = route_board(grid, o4);
        }
        INFO("disjoint grid first_pass_at_once=" << at_once);
        CHECK(render_ses(grid, r4) == want);
        CHECK(r4.expansions == base.expansions);
        CHECK(r4.searches == base.searches);
        CHECK(r4.connections_routed == base.connections_routed);
    }

    // 2. --wide-batch negotiation + cleanup + parallel layer-change reroute: 1-domain 1t == mock 2-domain 4t & 8t.
    {
        RouterOptions o1 = base_opts();
        o1.wide_batch = true;
        o1.threads = 1;
        RouteResult base;
        {
            ScopedTopologyOverride ov1(make_mock_topology(1, 16));
            base = route_board(wide, o1);
        }
        check_sound(wide, base);
        const std::string want = render_ses(wide, base);

        for (int threads : {4, 8}) {
            RouterOptions ot = o1;
            ot.threads = threads;
            RouteResult rt;
            {
                ScopedTopologyOverride ov2(make_mock_topology(2, 16));
                rt = route_board(wide, ot);
            }
            INFO("wide_crossing --wide-batch mock-2-domain threads=" << threads);
            CHECK(render_ses(wide, rt) == want);
            CHECK(rt.expansions == base.expansions);
            CHECK(rt.searches == base.searches);
            CHECK(rt.connections_routed == base.connections_routed);
        }

        // Also run under live OS topology detection.
        RouterOptions olive = o1;
        olive.threads = 4;
        const RouteResult rlive = route_board(wide, olive);
        CHECK(render_ses(wide, rlive) == want);
        CHECK(rlive.expansions == base.expansions);
        CHECK(rlive.searches == base.searches);
    }

    // 3. Congested board exercising --wide-batch second_chance under mock 2-domain topology.
    {
        RouterOptions o1 = base_opts();
        o1.wide_batch = true;
        o1.max_iterations = 4;
        o1.threads = 1;
        RouteResult base;
        {
            ScopedTopologyOverride ov1(make_mock_topology(1, 16));
            base = route_board(cong, o1);
        }
        check_sound(cong, base);
        const std::string want = render_ses(cong, base);

        RouterOptions o4 = o1;
        o4.threads = 4;
        RouteResult r4;
        {
            ScopedTopologyOverride ov2(make_mock_topology(2, 16));
            r4 = route_board(cong, o4);
        }
        CHECK(render_ses(cong, r4) == want);
        CHECK(r4.expansions == base.expansions);
        CHECK(r4.searches == base.searches);
        CHECK(r4.connections_routed == base.connections_routed);
    }
}
