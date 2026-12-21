// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Unit and integration tests for Plan Item 95:
//   1. Tile-paged / shared CoarseHeuristic bit-identity and < 2 GiB 16-worker budget on
//      video-4x and video-16x dimensions.
//   2. Opt-in Q=8 parallel CoarseHeuristic construction admissibility and 1t == 4t == 8t determinism.
//   3. Deterministic dynamic thread redistribution across --portfolio N straggler attempts
//      (PortfolioThreadGovernor + WorkerPool wave-boundary expansion + 1t == 8t == 16t .ses SHA-256).
//   4. Shared RepairOverlayScope / replay_overlay_stats refactor parity and opt-in
//      --parallel-endgame-forbid determinism.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "fixtures.hpp"
#include "heuristic.hpp"
#include "paged_grid.hpp"
#include "portfolio_budget.hpp"
#include "repair_overlay_util.hpp"
#include "route_checks.hpp"
#include "scheduler.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using kr::detail::CoarseHeuristic;
using kr::detail::CoarseStaticTables;
using kr::detail::kHeurInf;
using kr::detail::kHeurSqrt2F;
using kr::detail::OverlayRunStats;
using kr::detail::PagedScratchInput;
using kr::detail::PagedScratchPlan;
using kr::detail::plan_paged_scratch;
using kr::detail::PortfolioThreadGovernor;
using kr::detail::RepairOverlayConfig;
using kr::detail::SingleCcdPool;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "item95.ses", "item95.dsn");
    return os.str();
}

std::string ses_sha256(const Board& b, const RouteResult& r) { return input_sha256(render_ses(b, r)); }

bool all_copper_connected(const Board& b, const RouteResult& r) {
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        if (!copper_connected(b, r, ni)) return false;
    }
    return true;
}

BoardSpec make_crossing_bus_board(int n = 6) {
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.layers = 2;
    const double y0 = 3500;
    const double dy = 2000;
    for (int i = 0; i < n; ++i) {
        s.comps.push_back({"SMD1", "L" + std::to_string(i), 4000, y0 + i * dy});
        s.comps.push_back({"SMD1", "R" + std::to_string(i), 20000, y0 + i * dy});
    }
    for (int i = 0; i < n; ++i) {
        s.nets.push_back(
            {"N" + std::to_string(i), {"L" + std::to_string(i) + "-1", "R" + std::to_string(n - 1 - i) + "-1"}});
    }
    return s;
}

BoardSpec make_multiclass_congested_board() {
    BoardSpec s;
    s.w = 26000;
    s.h = 18000;
    s.layers = 2;
    s.classes = "    (class WIDE M1 M4 (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 600) (clearance 350)))\n";
    for (int i = 0; i < 6; ++i) {
        const double y = 3000 + i * 2400;
        s.comps.push_back({"SMD1", "A" + std::to_string(i), 4000, y});
        s.comps.push_back({"SMD1", "B" + std::to_string(i), 22000, y});
    }
    for (int i = 0; i < 6; ++i) {
        const std::string name = "M" + std::to_string(i);
        s.nets.push_back({name, {"A" + std::to_string(i) + "-1", "B" + std::to_string(5 - i) + "-1"}});
    }
    return s;
}

// Exact multi-layer 8-neighbor + via Dijkstra oracle for checking admissibility.
std::vector<float> exact_dijkstra(int nl, int nx, int ny, const std::vector<float>& cell_cost,
                                  const std::vector<float>& via_cost, const std::vector<int>& goals) {
    const std::size_t plane = static_cast<std::size_t>(nx) * ny;
    const std::size_t total = static_cast<std::size_t>(nl) * plane;
    std::vector<float> dist(total, kHeurInf);
    using QItem = std::pair<float, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    for (int g : goals) {
        dist[static_cast<std::size_t>(g)] = 0.0f;
        pq.push({0.0f, g});
    }
    static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    static constexpr float kLen[8] = {1.0f, kHeurSqrt2F, 1.0f, kHeurSqrt2F, 1.0f, kHeurSqrt2F, 1.0f, kHeurSqrt2F};
    while (!pq.empty()) {
        const auto [du, u] = pq.top();
        pq.pop();
        if (du > dist[static_cast<std::size_t>(u)]) continue;
        const int l = static_cast<int>(static_cast<std::size_t>(u) / plane);
        const std::size_t rem = static_cast<std::size_t>(u) - static_cast<std::size_t>(l) * plane;
        const int y = static_cast<int>(rem / static_cast<std::size_t>(nx));
        const int x = static_cast<int>(rem - static_cast<std::size_t>(y) * nx);
        const float wu = cell_cost[static_cast<std::size_t>(u)];
        if (std::isfinite(wu)) {
            for (int d = 0; d < 8; ++d) {
                const int vx = x + kDx[d];
                const int vy = y + kDy[d];
                if (vx < 0 || vx >= nx || vy < 0 || vy >= ny) continue;
                const int v = static_cast<int>(static_cast<std::size_t>(l) * plane + static_cast<std::size_t>(vy) * nx +
                                               static_cast<std::size_t>(vx));
                const float wv = cell_cost[static_cast<std::size_t>(v)];
                if (!std::isfinite(wv)) continue;
                const float nd = du + kLen[d] * wv;
                if (nd < dist[static_cast<std::size_t>(v)]) {
                    dist[static_cast<std::size_t>(v)] = nd;
                    pq.push({nd, v});
                }
            }
        }
        const float vw = via_cost[static_cast<std::size_t>(u)];
        if (std::isfinite(vw)) {
            for (int lp = 0; lp < nl; ++lp) {
                if (lp == l) continue;
                const int v = static_cast<int>(static_cast<std::size_t>(lp) * plane + static_cast<std::size_t>(y) * nx +
                                               static_cast<std::size_t>(x));
                if (!std::isfinite(cell_cost[static_cast<std::size_t>(v)])) continue;
                const float nd = du + vw;
                if (nd < dist[static_cast<std::size_t>(v)]) {
                    dist[static_cast<std::size_t>(v)] = nd;
                    pq.push({nd, v});
                }
            }
        }
    }
    return dist;
}

void check_hw_within_budget(const PagedScratchInput& in, const PagedScratchPlan& plan) {
    CHECK_FALSE(plan.fixed_exceeds_budget);
    const std::size_t occ_n = static_cast<std::size_t>(std::max(0, in.occ_tables));
    const std::size_t ctx0_hw = plan.ctx0_limits.node_high_water_bytes + plan.ctx0_limits.site_high_water_bytes +
                                occ_n * plan.ctx0_limits.occ_high_water_bytes +
                                plan.ctx0_limits.forbid_high_water_bytes;
    const std::size_t worker_hw = plan.worker_limits.node_high_water_bytes + plan.worker_limits.site_high_water_bytes +
                                  occ_n * plan.worker_limits.occ_high_water_bytes +
                                  plan.worker_limits.forbid_high_water_bytes;
    const std::size_t total_hw = plan.ctx0_fixed_bytes +
                                 static_cast<std::size_t>(plan.workers) * plan.worker_fixed_bytes + ctx0_hw +
                                 static_cast<std::size_t>(std::max(0, plan.workers - 1)) * worker_hw;
    CHECK(total_hw <= static_cast<std::size_t>(in.max_scratch_mb * 1048576.0));
}

}  // namespace

TEST_CASE("item95: tile-paged CoarseHeuristic unlocks 16 wide-batch workers inside 2 GiB on video-4x and video-16x",
          "[item95][paged_grid]") {
    // video-4x dimensions (51.53M fine cells, 4 layers).
    PagedScratchInput v4;
    v4.nl = 4;
    v4.nx = 6114;
    v4.ny = 2107;
    v4.cf = 10;
    v4.cnx = 612;
    v4.cny = 211;
    v4.hsx = (v4.nx + 3) >> 2;
    v4.hsy = (v4.ny + 3) >> 2;
    v4.occ_tables = 1;
    v4.want = 16;
    v4.max_scratch_mb = 2048.0;
    v4.global_route = true;
    v4.worker_heur = true;

    PagedScratchInput v4_legacy = v4;
    v4_legacy.paged_coarse_heur = false;
    const PagedScratchPlan p4_legacy = plan_paged_scratch(v4_legacy);
    CHECK(p4_legacy.workers == 9);

    const PagedScratchPlan p4_new = plan_paged_scratch(v4);
    CHECK(p4_new.use_paged);
    CHECK(p4_new.workers == 16);
    CHECK(p4_new.paged_fit >= 16);
    CHECK(p4_new.heur_bytes_per_ctx < 10u * 1024u * 1024u);
    CHECK(p4_new.worker_limits.heur_high_water_bytes > 0);
    CHECK(p4_new.worker_limits.heur_retain_bytes < p4_new.worker_limits.heur_high_water_bytes);
    check_hw_within_budget(v4, p4_new);

    // video-16x dimensions (58.91M fine cells, 4 layers), both 1 and 2 occ tables.
    PagedScratchInput v16 = v4;
    v16.nx = 6528;
    v16.ny = 2256;
    v16.cf = 5;
    v16.cnx = 1306;
    v16.cny = 452;
    v16.hsx = (v16.nx + 3) >> 2;
    v16.hsy = (v16.ny + 3) >> 2;

    PagedScratchInput v16_legacy = v16;
    v16_legacy.paged_coarse_heur = false;
    const PagedScratchPlan p16_legacy = plan_paged_scratch(v16_legacy);
    CHECK(p16_legacy.workers == 7);

    const PagedScratchPlan p16_new = plan_paged_scratch(v16);
    CHECK(p16_new.use_paged);
    CHECK(p16_new.workers == 16);
    CHECK(p16_new.paged_fit >= 16);
    check_hw_within_budget(v16, p16_new);

    PagedScratchInput v16_occ2 = v16;
    v16_occ2.occ_tables = 2;
    const PagedScratchPlan p16_occ2 = plan_paged_scratch(v16_occ2);
    CHECK(p16_occ2.use_paged);
    CHECK(p16_occ2.workers == 16);
    check_hw_within_budget(v16_occ2, p16_occ2);
}

TEST_CASE("item95: shared and tile-paged CoarseHeuristic matches flat bit-for-bit and supports concurrent lookup_ro",
          "[item95][heuristic]") {
    constexpr int nl = 2;
    constexpr int nx = 96;
    constexpr int ny = 80;
    constexpr int shift = 2;
    const std::size_t plane = static_cast<std::size_t>(nx) * ny;

    std::vector<float> cell_cost(static_cast<std::size_t>(nl) * plane, 1.0f);
    std::vector<float> via_cost(static_cast<std::size_t>(nl) * plane, 8.0f);
    // Vertical wall on layer 0 with a narrow gap and congestion band on layer 1.
    for (int y = 0; y < ny; ++y) {
        if (y < 60 || y > 65) cell_cost[static_cast<std::size_t>(y) * nx + 44] = kHeurInf;
        if (y >= 16 && y <= 50) cell_cost[plane + static_cast<std::size_t>(y) * nx + 44] = 3.5f;
        via_cost[static_cast<std::size_t>(y) * nx + 44] = kHeurInf;
    }

    auto st = std::make_shared<CoarseStaticTables>();
    st->nl = nl;
    st->hsx = (nx + 3) >> shift;
    st->hsy = (ny + 3) >> shift;
    st->shift = shift;
    st->stat_kind.assign(static_cast<std::size_t>(nl) * st->hsx * st->hsy, 1);
    st->stat_via.assign(static_cast<std::size_t>(st->hsx) * st->hsy, 1);
    CHECK(st->bytes() == st->stat_kind.size() + st->stat_via.size());

    auto decode = [&](int n, int& l, int& x, int& y) {
        l = static_cast<int>(static_cast<std::size_t>(n) / plane);
        const std::size_t rem = static_cast<std::size_t>(n) - static_cast<std::size_t>(l) * plane;
        y = static_cast<int>(rem / static_cast<std::size_t>(nx));
        x = static_cast<int>(rem - static_cast<std::size_t>(y) * nx);
    };
    auto eval_sq = [&](int l, int /*X*/, int /*Y*/, int fx0, int fy0, int fx1, int fy1) -> float {
        float best = kHeurInf;
        for (int y = fy0; y <= fy1; ++y)
            for (int x = fx0; x <= fx1; ++x)
                best = std::min(best, cell_cost[static_cast<std::size_t>(l) * plane + static_cast<std::size_t>(y) * nx + x]);
        return best;
    };
    auto eval_via = [&](int l, int /*X*/, int /*Y*/, int fx0, int fy0, int fx1, int fy1) -> float {
        float best = kHeurInf;
        for (int y = fy0; y <= fy1; ++y)
            for (int x = fx0; x <= fx1; ++x)
                best = std::min(best, via_cost[static_cast<std::size_t>(l) * plane + static_cast<std::size_t>(y) * nx + x]);
        return best;
    };

    const std::vector<int> goals = {static_cast<int>(10 * nx + 82)};
    const std::vector<int> sources = {static_cast<int>(12 * nx + 8)};
    const std::vector<std::array<float, 8>> dstep = {
        {1.0f, kHeurSqrt2F, 1.25f, kHeurSqrt2F, 1.0f, kHeurSqrt2F, 1.25f, kHeurSqrt2F},
        {1.25f, kHeurSqrt2F, 1.0f, kHeurSqrt2F, 1.25f, kHeurSqrt2F, 1.0f, kHeurSqrt2F},
    };

    CoarseHeuristic flat_h;
    flat_h.init(nl, nx, ny, shift, /*flat=*/true, CoarseHeuristic::kDefaultRecycleTiles,
                CoarseHeuristic::kDefaultRetainBytes, CoarseHeuristic::kAutoHighWater, st);
    CoarseHeuristic paged_h;
    paged_h.init(nl, nx, ny, shift, /*flat=*/false, 4, 64u * 1024u, 96u * 1024u, st);

    CHECK(flat_h.is_flat());
    CHECK_FALSE(paged_h.is_flat());
    CHECK(flat_h.static_tables().get() == st.get());
    CHECK(paged_h.static_tables().get() == st.get());
    CHECK(paged_h.dir_bytes() > 0);

    long long exp_flat = 0, exp_paged = 0;
    const bool ok_flat = flat_h.build(goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 12.0f, decode, eval_sq,
                                      eval_via, exp_flat, &dstep, 0);
    const bool ok_paged = paged_h.build(goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 12.0f, decode, eval_sq,
                                        eval_via, exp_paged, &dstep, 0);
    REQUIRE(ok_flat);
    REQUIRE(ok_paged);
    CHECK(exp_flat == exp_paged);
    CHECK(flat_h.exhausted() == paged_h.exhausted());
    CHECK(flat_h.any_source_reachable(sources, decode));
    CHECK(paged_h.any_source_reachable(sources, decode));
    CHECK(paged_h.allocated_tiles() > 0);
    CHECK(paged_h.slab_bytes() > 0);

    for (int l = 0; l < nl; ++l) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const float hf = flat_h.lookup(l, x, y);
                const float hfro = flat_h.lookup_ro(l, x, y);
                const float hp = paged_h.lookup(l, x, y);
                const float hpro = paged_h.lookup_ro(l, x, y);
                REQUIRE(hf == hfro);
                REQUIRE(hf == hp);
                REQUIRE(hp == hpro);
            }
        }
    }

    // Concurrent lock-free lookup_ro() across 8 reader threads sharing one built paged table.
    std::atomic<int> mismatches{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 8; ++t) {
        readers.emplace_back([&, t]() {
            for (int l = 0; l < nl; ++l) {
                for (int y = t; y < ny; y += 8) {
                    for (int x = 0; x < nx; ++x) {
                        if (paged_h.lookup_ro(l, x, y) != flat_h.lookup_ro(l, x, y)) {
                            mismatches.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
            }
        });
    }
    for (auto& th : readers) th.join();
    CHECK(mismatches.load() == 0);

    // Recycle threshold triggers cleanly on paged table and leaves flat untouched.
    paged_h.set_recycle_limits(1, 0, 0);
    CHECK(paged_h.recycle());
    CHECK_FALSE(paged_h.active());
    CHECK_FALSE(flat_h.recycle());
}

TEST_CASE("item95: Q=8 parallel CoarseHeuristic build is admissible and 1t == 4t == 8t bit-identical",
          "[item95][heuristic][parallel_coarse_heur]") {
    constexpr int nl = 2;
    constexpr int nx = 96;
    constexpr int ny = 80;
    constexpr int shift = 2;
    const std::size_t plane = static_cast<std::size_t>(nx) * ny;

    std::vector<float> cell_cost(static_cast<std::size_t>(nl) * plane, 1.0f);
    std::vector<float> via_cost(static_cast<std::size_t>(nl) * plane, 6.0f);
    for (int y = 0; y < ny; ++y) {
        if (y < 52 || y > 58) cell_cost[static_cast<std::size_t>(y) * nx + 48] = kHeurInf;
        if (y >= 20 && y <= 65) cell_cost[plane + static_cast<std::size_t>(y) * nx + 36] = 2.5f;
    }

    const std::vector<int> goals = {static_cast<int>(8 * nx + 84)};
    const std::vector<int> sources = {static_cast<int>(12 * nx + 10)};
    const std::vector<float> exact = exact_dijkstra(nl, nx, ny, cell_cost, via_cost, goals);

    auto decode = [&](int n, int& l, int& x, int& y) {
        l = static_cast<int>(static_cast<std::size_t>(n) / plane);
        const std::size_t rem = static_cast<std::size_t>(n) - static_cast<std::size_t>(l) * plane;
        y = static_cast<int>(rem / static_cast<std::size_t>(nx));
        x = static_cast<int>(rem - static_cast<std::size_t>(y) * nx);
    };
    auto eval_sq_par = [&](int /*sh*/, int l, int /*X*/, int /*Y*/, int fx0, int fy0, int fx1, int fy1) -> float {
        float best = kHeurInf;
        for (int y = fy0; y <= fy1; ++y)
            for (int x = fx0; x <= fx1; ++x)
                best = std::min(best, cell_cost[static_cast<std::size_t>(l) * plane + static_cast<std::size_t>(y) * nx + x]);
        return best;
    };
    auto eval_via_par = [&](int /*sh*/, int l, int /*X*/, int /*Y*/, int fx0, int fy0, int fx1, int fy1) -> float {
        float best = kHeurInf;
        for (int y = fy0; y <= fy1; ++y)
            for (int x = fx0; x <= fx1; ++x)
                best = std::min(best, via_cost[static_cast<std::size_t>(l) * plane + static_cast<std::size_t>(y) * nx + x]);
        return best;
    };

    for (const bool flat : {false, true}) {
        std::vector<float> ref_vals(static_cast<std::size_t>(nl) * plane, 0.0f);
        long long ref_exp = 0;

        for (const int nthreads : {1, 4, 8}) {
            CoarseHeuristic ch;
            ch.init(nl, nx, ny, shift, flat);
            long long exp = 0;
            bool ok = false;
            if (nthreads == 1) {
                ok = ch.build_parallel(nullptr, goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 12.0f, decode,
                                       eval_sq_par, eval_via_par, exp, nullptr, 0, [] {});
            } else {
                SingleCcdPool pool(nthreads);
                SingleCcdPool::ActiveGuard guard(&pool, nthreads);
                ok = ch.build_parallel(&pool, goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 12.0f, decode,
                                       eval_sq_par, eval_via_par, exp, nullptr, 0, [] {});
            }
            REQUIRE(ok);
            if (nthreads == 1) {
                ref_exp = exp;
                for (int l = 0; l < nl; ++l) {
                    for (int y = 0; y < ny; ++y) {
                        for (int x = 0; x < nx; ++x) {
                            const std::size_t idx =
                                static_cast<std::size_t>(l) * plane + static_cast<std::size_t>(y) * nx + x;
                            const float h = ch.lookup(l, x, y);
                            ref_vals[idx] = h;
                            REQUIRE(h <= exact[idx] + 1e-3f);
                        }
                    }
                }
            } else {
                CHECK(exp == ref_exp);
                for (int l = 0; l < nl; ++l) {
                    for (int y = 0; y < ny; ++y) {
                        for (int x = 0; x < nx; ++x) {
                            const std::size_t idx =
                                static_cast<std::size_t>(l) * plane + static_cast<std::size_t>(y) * nx + x;
                            REQUIRE(ch.lookup(l, x, y) == ref_vals[idx]);
                        }
                    }
                }
            }
        }
    }

    // End-to-end router determinism with opt-in --parallel-coarse-heur (1t == 4t == 8t).
    const Board b = read_dsn(make_dsn(make_crossing_bus_board(6)));
    RouterOptions base;
    base.wide_batch = false;
    base.parallel_coarse_heur = true;
    base.force_paged_scratch = true;

    base.threads = 1;
    const RouteResult r1 = route_board(b, base);
    const std::string h1 = ses_sha256(b, r1);
    CHECK(verify_routes(b, r1, base).empty());
    CHECK(all_copper_connected(b, r1));

    for (const int nt : {4, 8}) {
        RouterOptions opt = base;
        opt.threads = nt;
        const RouteResult rn = route_board(b, opt);
        CHECK(ses_sha256(b, rn) == h1);
        CHECK(rn.connections_routed == r1.connections_routed);
        CHECK(verify_routes(b, rn, opt).empty());
        CHECK(all_copper_connected(b, rn));
    }
}

TEST_CASE("item95: overlay workers keep the coarse heuristic on the current thread",
          "[item95][router][parallel_coarse_heur][parallel_repair][endgame]") {
    // Two separate buses let the workers repair both groups of nets in the same wave.
    BoardSpec s;
    s.layers = 1;
    s.w = 24000;
    s.h = 31000;
    for (int bus = 0; bus < 2; ++bus) {
        const double y = 3500 + bus * 18000;
        for (int i = 0; i < 4; ++i) {
            const std::string id = std::to_string(bus * 4 + i);
            s.comps.push_back({"SMD1", "L" + id, 4000, y + i * 2000});
            s.comps.push_back({"SMD1", "R" + id, 20000, y + (3 - i) * 2000});
            s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
        }
    }
    const Board b = read_dsn(make_dsn(s));
    auto run = [&](int threads) {
        CAPTURE(threads);
        RouterOptions opt;
        opt.threads = threads;
        opt.grid_um = 200;
        opt.max_iterations = 1;
        opt.heuristic_trigger = 0;
        opt.parallel_coarse_heur = true;
        opt.parallel_endgame = true;
        opt.wide_batch = true;
        const RouteResult r = route_board(b, opt);
        for (const char* name : {"endgame", "second chance", "repair"}) {
            CAPTURE(name);
            const auto phase = std::find_if(r.phases.begin(), r.phases.end(),
                                            [&](const PhaseProfile& p) { return p.name == name; });
            REQUIRE(phase != r.phases.end());
            CHECK(phase->parallel_expansions > 0);
            CHECK(phase->coarse_expansions > 0);
        }
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(all_copper_connected(b, r));
        return ses_sha256(b, r);
    };
    const auto serial = run(1);
    const auto parallel = run(4);
    CHECK(parallel == serial);
}

TEST_CASE("item95: PortfolioThreadGovernor redistributes freed cores deterministically and keeps 1t == 8t == 16t",
          "[item95][portfolio]") {
    // 1. Exact thread-conservation and straggler ramp-up math.
    PortfolioThreadGovernor gov(16);
    CHECK(gov.total_threads() == 16);
    CHECK(gov.active_count() == 0);
    // Out-of-range index returns safe floor 1.
    CHECK(gov.share_for(-1) == 1);
    CHECK(gov.share_for(99) == 1);

    gov.enter(0);
    gov.enter(1);
    gov.enter(2);
    gov.enter(3);
    CHECK(gov.active_count() == 4);
    CHECK(gov.share_for(0) == 4);
    CHECK(gov.share_for(1) == 4);
    CHECK(gov.share_for(2) == 4);
    CHECK(gov.share_for(3) == 4);

    // Attempt 0 finishes -> 3 active (1, 2, 3) split 16 as [6, 5, 5].
    gov.leave(0);
    CHECK(gov.active_count() == 3);
    CHECK(gov.share_for(1) == 6);
    CHECK(gov.share_for(2) == 5);
    CHECK(gov.share_for(3) == 5);
    CHECK(gov.share_for(1) + gov.share_for(2) + gov.share_for(3) == 16);

    // Attempt 2 finishes -> 2 active (1, 3) split 16 as [8, 8].
    gov.leave(2);
    CHECK(gov.share_for(1) == 8);
    CHECK(gov.share_for(3) == 8);

    // Attempt 1 finishes -> lone straggler 3 gets all 16 threads.
    gov.leave(1);
    CHECK(gov.share_for(3) == 16);
    gov.leave(3);
    CHECK(gov.active_count() == 0);

    // RAII Scope cleans up automatically even on exception.
    try {
        PortfolioThreadGovernor::Scope sc(gov, 2);
        CHECK(gov.active_count() == 1);
        CHECK(gov.share_for(2) == 16);
        throw std::runtime_error("test");
    } catch (const std::runtime_error&) {
    }
    CHECK(gov.active_count() == 0);

    // 2. WorkerPool wave-boundary concurrency expansion driven by PortfolioThreadGovernor.
    PortfolioThreadGovernor wgov(8);
    wgov.enter(0);
    wgov.enter(1);
    wgov.enter(2);
    wgov.enter(3);
    WorkerPool pool(8);
    pool.set_active_limit([&]() -> std::size_t { return static_cast<std::size_t>(wgov.share_for(3)); });
    CHECK(pool.effective_workers() == 2);
    std::atomic<int> wave1_sum{0};
    pool.run(
        16, [&](std::size_t /*w*/, std::size_t k) { wave1_sum.fetch_add(static_cast<int>(k), std::memory_order_relaxed); },
        [] { return false; });
    CHECK(wave1_sum.load() == 120);
    CHECK(pool.threads_started() <= 1);  // active=2 starts only worker 1

    // Three attempts finish -> straggler 3 expands to all 8 workers on next wave.
    wgov.leave(0);
    wgov.leave(1);
    wgov.leave(2);
    CHECK(pool.effective_workers() == 8);
    std::atomic<int> wave2_sum{0};
    pool.run(
        32, [&](std::size_t /*w*/, std::size_t k) { wave2_sum.fetch_add(static_cast<int>(k), std::memory_order_relaxed); },
        [] { return false; });
    CHECK(wave2_sum.load() == 496);
    CHECK(pool.threads_started() == 7);  // workers 1..7 started lazily on demand

    // 3. Full --portfolio 4 end-to-end determinism: 1t == 8t == 16t byte-identical .ses SHA-256.
    const Board b = read_dsn(make_dsn(make_crossing_bus_board(6)));
    RouterOptions base;
    base.portfolio = 4;
    base.threads = 1;
    const RouteResult r1 = route_board(b, base);
    const std::string sha1 = ses_sha256(b, r1);
    REQUIRE(r1.portfolio.size == 4);
    REQUIRE(r1.portfolio.attempts.size() == 4);
    CHECK(verify_routes(b, r1, base).empty());
    CHECK(all_copper_connected(b, r1));

    for (const int nt : {8, 16}) {
        RouterOptions opt = base;
        opt.threads = nt;
        const RouteResult rn = route_board(b, opt);
        CHECK(ses_sha256(b, rn) == sha1);
        CHECK(rn.portfolio.winner_index == r1.portfolio.winner_index);
        CHECK(rn.portfolio.winner_label == r1.portfolio.winner_label);
        REQUIRE(rn.portfolio.attempts.size() == r1.portfolio.attempts.size());
        for (std::size_t i = 0; i < r1.portfolio.attempts.size(); ++i) {
            CHECK(rn.portfolio.attempts[i].routed == r1.portfolio.attempts[i].routed);
            CHECK(rn.portfolio.attempts[i].violations == r1.portfolio.attempts[i].violations);
            CHECK(rn.portfolio.attempts[i].vias == r1.portfolio.attempts[i].vias);
            CHECK(rn.portfolio.attempts[i].expansions == r1.portfolio.attempts[i].expansions);
        }
        CHECK(verify_routes(b, rn, opt).empty());
        CHECK(all_copper_connected(b, rn));
    }
}

TEST_CASE("item95: RepairOverlayScope and replay_overlay_stats preserve exact state and parallel-endgame-forbid parity",
          "[item95][endgame][repair]") {
    // 1. Direct unit test of RepairOverlayScope + replay_overlay_stats.
    struct MockBox {
        int v = 0;
    };
    struct MockOverlay {
        bool hard = false;
        float pres = 9.0f;
        bool penalised = true;
        double via_cost = 99.0;
        long long epoch = 0;
        long long base_total_routed = 0;
        long long budget_rem = 0;
        bool starved = true;
        bool aborted = true;
        int inner_denials = 5;
        long long attempts = 1, reroutes = 2, locked_rejects = 3, many_rejects = 4, barred_searches = 5;
        long long stamps = 6, conflict_calls = 7;
        uint32_t forbid_seq = 8;
        MockBox result_box{9};
        std::size_t my_k = 0;
        const std::atomic<std::size_t>* cancel_at = nullptr;
        std::size_t n_nets = 0, n_blks = 0;
        void init(std::size_t nn, std::size_t nb) {
            n_nets = nn;
            n_blks = nb;
        }
    };
    struct MockCountable {
        long long x = 0;
        MockCountable& operator+=(const MockCountable& o) {
            x += o.x;
            return *this;
        }
    };
    struct MockSeen {
        bool forbid_on = false;
        uint32_t forbid_seq = 0;
        int tag = 0;
    };
    struct MockTop {
        long long exp = 0;
    };
    struct MockCtx {
        std::unique_ptr<MockOverlay> repair_ov;
        MockOverlay* ov = nullptr;
        long long c0 = 10, c1 = 20, c2 = 30, c3 = 40, c4 = 50;
        MockCountable rep{1}, legality{2}, target_failures{3};
        std::vector<MockSeen> spec_seen;
        std::vector<MockTop> spec_top;
        std::vector<MockTop> top;
        bool spec_record = false, concurrent = true, clipped = true, clip_failed = true;
        bool hcache_valid = true, heur_mono_valid = true, fheur_mono_valid = true;
        int route_pad = 7;
        long long occ_epoch = 42;
    };

    constexpr std::array<long long MockCtx::*, 5> kCounts = {&MockCtx::c0, &MockCtx::c1, &MockCtx::c2, &MockCtx::c3,
                                                             &MockCtx::c4};
    using MockStats = OverlayRunStats<MockSeen, MockTop, MockCountable, MockCountable, MockCountable, 5>;

    MockCtx wcx;
    MockStats captured;
    int marks_cleared = 0, ov_cleared = 0, recycled = 0;
    {
        RepairOverlayConfig cfg;
        cfg.net_count = 12;
        cfg.blk_count = 64;
        cfg.hard = true;
        cfg.pres = 0.0f;
        cfg.penalised = false;
        cfg.clear_marks_on_exit = true;
        cfg.reset_mono_heur = true;
        auto scope = kr::detail::make_repair_overlay_scope<MockOverlay, MockBox>(
            wcx, cfg, kCounts, [&](MockCtx&) { ++marks_cleared; }, [&](MockCtx&, MockOverlay&) { ++ov_cleared; },
            [&](MockCtx&) { ++recycled; });
        CHECK(wcx.ov == &scope.overlay());
        CHECK(scope.overlay().n_nets == 12);
        CHECK(scope.overlay().n_blks == 64);
        CHECK(wcx.c0 == 0);
        CHECK(wcx.spec_record);
        CHECK_FALSE(wcx.concurrent);
        CHECK_FALSE(wcx.hcache_valid);
        CHECK_FALSE(wcx.heur_mono_valid);
        CHECK(wcx.route_pad == -1);
        wcx.c0 = 100;
        wcx.c4 = 25;
        wcx.rep.x = 4;
        wcx.legality.x = 5;
        wcx.target_failures.x = 6;
        wcx.spec_seen.push_back({true, 2u, 99});
        wcx.spec_top.push_back({777});
        scope.overlay().stamps = 11;
        scope.overlay().conflict_calls = 13;
        scope.overlay().forbid_seq = 3;
        scope.capture_stats(captured);
    }
    CHECK(marks_cleared == 1);
    CHECK(ov_cleared == 1);
    CHECK(recycled == 1);
    CHECK(wcx.ov == nullptr);
    CHECK(wcx.c0 == 10);
    CHECK(wcx.c4 == 50);
    CHECK(wcx.rep.x == 1);
    CHECK(wcx.concurrent);
    CHECK_FALSE(wcx.spec_record);

    MockCtx dst;
    uint32_t forbid_base = 10;
    long long conflict_calls = 0;
    long long stamps = 0;
    std::vector<uint32_t> replayed_fg;
    const long long exp_sum = kr::detail::replay_overlay_stats(
        dst, captured, kCounts, forbid_base, 2, conflict_calls, &stamps,
        [&](const MockSeen& e, uint32_t base) { replayed_fg.push_back(e.forbid_on ? base + e.forbid_seq : 0u); },
        [](std::vector<MockTop>& top, const MockTop& rec, std::size_t limit) {
            if (top.size() < limit) top.push_back(rec);
        });
    CHECK(exp_sum == 125);
    CHECK(dst.c0 == 110);
    CHECK(dst.c4 == 75);
    CHECK(dst.rep.x == 5);
    CHECK(dst.legality.x == 7);
    CHECK(dst.target_failures.x == 9);
    CHECK(forbid_base == 13);
    CHECK(stamps == 11);
    CHECK(conflict_calls == 13);
    REQUIRE(replayed_fg.size() == 1);
    CHECK(replayed_fg[0] == 12);
    REQUIRE(dst.top.size() == 1);
    CHECK(dst.top[0].exp == 777);

    // 2. Live multi-class routing with --parallel-endgame and opt-in --parallel-endgame-forbid:
    //    1t == 4t == 8t byte-identical .ses SHA-256, 0 verifier violations, copper_connected().
    const Board b = read_dsn(make_dsn(make_multiclass_congested_board()));
    for (const bool forbid_opt : {false, true}) {
        RouterOptions opt;
        opt.wide_batch = true;
        opt.parallel_endgame = true;
        opt.parallel_endgame_forbid = forbid_opt;
        opt.force_paged_scratch = true;

        opt.threads = 1;
        const RouteResult r1 = route_board(b, opt);
        const std::string h1 = ses_sha256(b, r1);
        CHECK(verify_routes(b, r1, opt).empty());
        CHECK(all_copper_connected(b, r1));

        for (const int nt : {4, 8}) {
            RouterOptions opt_n = opt;
            opt_n.threads = nt;
            const RouteResult rn = route_board(b, opt_n);
            CHECK(ses_sha256(b, rn) == h1);
            CHECK(rn.connections_routed == r1.connections_routed);
            CHECK(verify_routes(b, rn, opt_n).empty());
            CHECK(all_copper_connected(b, rn));
        }
    }
}

TEST_CASE("item95: wide-batch flat vs paged and 1t == 4t == 8t == 16t byte-identity plus CLI flags",
          "[item95][wide_batch][cli]") {
    const Board b = read_dsn(make_dsn(make_crossing_bus_board(6)));
    RouterOptions flat_opt;
    flat_opt.wide_batch = true;
    flat_opt.threads = 1;
    flat_opt.force_paged_scratch = false;
    const RouteResult r_flat = route_board(b, flat_opt);
    const std::string h_flat = ses_sha256(b, r_flat);
    CHECK(verify_routes(b, r_flat, flat_opt).empty());
    CHECK(all_copper_connected(b, r_flat));

    for (const int nt : {1, 4, 8, 16}) {
        RouterOptions paged_opt = flat_opt;
        paged_opt.threads = nt;
        paged_opt.force_paged_scratch = true;
        const RouteResult rp = route_board(b, paged_opt);
        CHECK(ses_sha256(b, rp) == h_flat);
        CHECK(rp.connections_routed == r_flat.connections_routed);
        CHECK(verify_routes(b, rp, paged_opt).empty());
        CHECK(all_copper_connected(b, rp));
    }

    // Verify CLI parses --parallel-coarse-heur and --parallel-endgame-forbid cleanly.
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "kr_item95_cli_test";
    fs::create_directories(tmp);
    const fs::path dsn_path = tmp / "in.dsn";
    const fs::path ses_path = tmp / "out.ses";
    {
        std::ofstream f(dsn_path, std::ios::binary);
        f << make_dsn(make_crossing_bus_board(4));
    }
    std::ostringstream out, err;
    const std::vector<std::string> argv = {
        "--input", dsn_path.string(), "--output",
        ses_path.string(),    "--threads",                 "2",
        "--parallel-endgame", "--parallel-endgame-forbid", "--parallel-coarse-heur",
    };
    const int rc = run_cli(argv, out, err);
    CHECK(rc == 0);
    CHECK(fs::exists(ses_path));
    std::error_code ec;
    fs::remove_all(tmp, ec);
}
