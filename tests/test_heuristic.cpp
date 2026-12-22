// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "astar_heap.hpp"
#include "fixtures.hpp"
#include "heuristic.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr::detail;

namespace {

constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};

// Exact multi-layer fine Dijkstra from `goals` backwards (so dist[u] is the exact minimum fine
// cost of any path from u to any goal, matching GridRouter's step-entry cost model).
std::vector<float> exact_fine_backward(int nl, int nx, int ny, int rx0, int ry0, int rx1, int ry1,
                                       const std::vector<float>& cell_cost, const std::vector<uint8_t>& via_ok,
                                       float via_cost, bool allow_vias, uint32_t no_track_layers,
                                       const std::vector<int>& goals,
                                       const std::vector<std::array<float, 8>>& dir_step) {
    const std::size_t n = static_cast<std::size_t>(nl) * nx * ny;
    const std::size_t plane = static_cast<std::size_t>(nx) * ny;
    std::vector<float> dist(n, kHeurInf);
    RadixHeap heap;
    for (int g : goals) {
        const int l = static_cast<int>(static_cast<std::size_t>(g) / plane);
        const std::size_t rem = static_cast<std::size_t>(g) - static_cast<std::size_t>(l) * plane;
        const int y = static_cast<int>(rem / nx), x = static_cast<int>(rem % nx);
        if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
        if (!std::isfinite(cell_cost[g])) continue;
        dist[g] = 0.0f;
        heap.push(heap_key(0.0f, g));
    }
    while (!heap.empty()) {
        const uint64_t top = heap.pop();
        const int v = heap_node(top);
        const float dv = heap_f(top);
        if (dv > dist[v]) continue;
        const int l = static_cast<int>(static_cast<std::size_t>(v) / plane);
        const std::size_t rem = static_cast<std::size_t>(v) - static_cast<std::size_t>(l) * plane;
        const int y = static_cast<int>(rem / nx), x = static_cast<int>(rem % nx);
        if (!(no_track_layers & (1u << l))) {
            const float cv = cell_cost[v];
            for (int d = 0; d < 8; ++d) {
                const int ux = x + kDx[d], uy = y + kDy[d];
                if (ux < rx0 || ux > rx1 || uy < ry0 || uy > ry1) continue;
                const int u = static_cast<int>((static_cast<std::size_t>(l) * ny + uy) * nx + ux);
                if (!std::isfinite(cell_cost[u])) continue;
                const float nd = dv + dir_step[l][d] * cv;
                if (nd < dist[u]) {
                    dist[u] = nd;
                    heap.push(heap_key(nd, u));
                }
            }
        }
        if (allow_vias && nl > 1 && via_ok[static_cast<std::size_t>(y) * nx + x]) {
            const float step = via_cost * cell_cost[v];
            for (int lp = 0; lp < nl; ++lp) {
                if (lp == l) continue;
                const int u = static_cast<int>((static_cast<std::size_t>(lp) * ny + y) * nx + x);
                if (!std::isfinite(cell_cost[u])) continue;
                const float nd = dv + step;
                if (nd < dist[u]) {
                    dist[u] = nd;
                    heap.push(heap_key(nd, u));
                }
            }
        }
    }
    return dist;
}

std::vector<std::array<float, 8>> make_dir_step(int nl, float ldc) {
    std::vector<std::array<float, 8>> dstep(nl);
    for (int l = 0; l < nl; ++l)
        for (int d = 0; d < 8; ++d) {
            const float len = (d & 1) ? kHeurSqrt2F : 1.0f;
            const bool horiz = (kDy[d] == 0), vert = (kDx[d] == 0);
            const bool against = (l % 2 == 0) ? vert : horiz;
            const float pen = (d & 1) ? ldc * 0.5f : (against ? ldc : 0.0f);
            dstep[l][d] = len + pen;
        }
    return dstep;
}

}  // namespace

TEST_CASE("heuristic: 3D coarse backward A* is strictly admissible on random walled multi-layer boards", "[heuristic]") {
    std::mt19937 rng(20261122u);
    int unreachable_caught = 0;
    for (int trial = 0; trial < 80; ++trial) {
        const int nl = (trial % 3 == 0) ? 1 : (trial % 3 == 1 ? 2 : 3);
        const int nx = 21 + static_cast<int>(rng() % 29);  // intentionally non-multiples of B
        const int ny = 19 + static_cast<int>(rng() % 27);
        const int shift = (trial % 2 == 0) ? 2 : 3;        // B = 4 and B = 8
        const bool allow_vias = (nl > 1) && (trial % 7 != 0);
        const float via_cost = 4.0f + static_cast<float>(rng() % 12);
        const bool vary_cost = (trial % 2 == 1);
        const uint32_t no_track = (nl > 1 && trial % 11 == 0) ? 2u : 0u;

        const std::size_t plane = static_cast<std::size_t>(nx) * ny;
        std::vector<float> cell_cost(static_cast<std::size_t>(nl) * plane, 1.0f);
        std::vector<uint8_t> via_ok(plane, 1);

        const int n_walls = 4 + static_cast<int>(rng() % 10);
        for (int w = 0; w < n_walls; ++w) {
            const int wl = (rng() % 3 == 0) ? -1 : static_cast<int>(rng() % nl);
            const bool solid = (rng() % 2 == 0) || !vary_cost;
            const float wcost = solid ? kHeurInf : (2.0f + static_cast<float>(rng() % 1000));
            int x0 = static_cast<int>(rng() % nx), y0 = static_cast<int>(rng() % ny);
            const int len = 3 + static_cast<int>(rng() % 20);
            const int d = static_cast<int>(rng() % 8);
            const int thick = 1 + static_cast<int>(rng() % 3);
            for (int step = 0; step < len; ++step)
                for (int ty = 0; ty < thick; ++ty)
                    for (int tx = 0; tx < thick; ++tx) {
                        const int x = x0 + step * kDx[d] + tx;
                        const int y = y0 + step * kDy[d] + ty;
                        if (x < 0 || x >= nx || y < 0 || y >= ny) continue;
                        if (wl < 0) {
                            for (int l = 0; l < nl; ++l) cell_cost[l * plane + y * nx + x] = wcost;
                            if (solid) via_ok[y * nx + x] = 0;
                        } else {
                            cell_cost[wl * plane + y * nx + x] = wcost;
                        }
                    }
        }
        for (std::size_t c = 0; c < plane; ++c)
            if ((rng() % 5) == 0) via_ok[c] = 0;

        int rx0 = (trial % 4 == 0) ? static_cast<int>(rng() % (nx / 4)) : 0;
        int ry0 = (trial % 4 == 0) ? static_cast<int>(rng() % (ny / 4)) : 0;
        int rx1 = (trial % 4 == 0) ? nx - 1 - static_cast<int>(rng() % (nx / 4)) : nx - 1;
        int ry1 = (trial % 4 == 0) ? ny - 1 - static_cast<int>(rng() % (ny / 4)) : ny - 1;

        std::vector<int> goals, sources;
        auto pick_passable = [&]() -> int {
            for (int tries = 0; tries < 200; ++tries) {
                const int l = static_cast<int>(rng() % nl);
                const int x = rx0 + static_cast<int>(rng() % (rx1 - rx0 + 1));
                const int y = ry0 + static_cast<int>(rng() % (ry1 - ry0 + 1));
                const int n = static_cast<int>(l * plane + y * nx + x);
                if (std::isfinite(cell_cost[n])) return n;
            }
            return -1;
        };
        for (int k = 0; k < 1 + static_cast<int>(rng() % 4); ++k) {
            int g = pick_passable();
            if (g >= 0) goals.push_back(g);
        }
        for (int k = 0; k < 1 + static_cast<int>(rng() % 3); ++k) {
            int s = pick_passable();
            if (s >= 0) sources.push_back(s);
        }
        if (goals.empty() || sources.empty()) continue;

        const float ldc = (nl > 1 && trial % 2 == 0) ? (0.05f + 0.10f * static_cast<float>(trial % 5)) : 0.0f;
        const auto dstep = make_dir_step(nl, ldc);
        const std::vector<float> exact =
            exact_fine_backward(nl, nx, ny, rx0, ry0, rx1, ry1, cell_cost, via_ok, via_cost, allow_vias, no_track, goals, dstep);

        auto decode = [&](int n, int& l, int& x, int& y) {
            l = static_cast<int>(static_cast<std::size_t>(n) / plane);
            const std::size_t rem = static_cast<std::size_t>(n) - static_cast<std::size_t>(l) * plane;
            y = static_cast<int>(rem / nx);
            x = static_cast<int>(rem % nx);
        };
        auto eval_sq = [&](int l, int /*X*/, int /*Y*/, int fx0, int fy0, int fx1, int fy1) -> float {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_cost[l * plane + y * nx + x]);
            return best;
        };
        auto eval_via = [&](int dest_l, int /*X*/, int /*Y*/, int fx0, int fy0, int fx1, int fy1) -> float {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) {
                    if (!via_ok[y * nx + x]) continue;
                    const float c = cell_cost[dest_l * plane + y * nx + x];
                    if (std::isfinite(c)) best = std::min(best, via_cost * c);
                }
            return best;
        };

        CoarseHeuristic ch;
        ch.init(nl, nx, ny, shift);
        REQUIRE(ch.shift() == shift);
        REQUIRE(ch.sx() > 0);
        REQUIRE(ch.sy() > 0);
        long long cexp = 0;
        const float cap_mult = (trial % 3 == 0) ? 1.25f : (trial % 3 == 1 ? 1.0f : 0.0f);
        const bool ok = ch.build(goals, sources, rx0, ry0, rx1, ry1, no_track, allow_vias, cap_mult, 16.0f, decode,
                                 eval_sq, eval_via, cexp, &dstep);

        bool any_src_exact_reachable = false;
        for (int s : sources)
            if (std::isfinite(exact[s])) any_src_exact_reachable = true;

        if (any_src_exact_reachable) {
            REQUIRE(ok);
            REQUIRE(ch.active());
            REQUIRE(ch.any_source_reachable(sources, decode));
        }
        if (!ok) {
            ++unreachable_caught;
            continue;
        }
        for (int l = 0; l < nl; ++l)
            for (int y = ry0; y <= ry1; ++y)
                for (int x = rx0; x <= rx1; ++x) {
                    const std::size_t idx = l * plane + y * nx + x;
                    if (!std::isfinite(exact[idx])) continue;
                    const float h = ch.lookup(l, x, y);
                    REQUIRE(std::isfinite(h));
                    REQUIRE(h <= exact[idx] + 1e-3f);
                }
    }
    CHECK(unreachable_caught >= 0);

    // Explicit walled-off case verifying exact unreachability and met_window_edge.
    {
        const int nl = 1, nx = 24, ny = 16;
        const std::size_t plane = static_cast<std::size_t>(nx) * ny;
        std::vector<float> cell_cost(plane, 1.0f);
        for (int y = 0; y < ny; ++y)
            for (int x = 8; x < 16; ++x) cell_cost[y * nx + x] = kHeurInf;
        CoarseHeuristic ch;
        ch.init(nl, nx, ny, 2);
        auto decode = [&](int n, int& l, int& x, int& y) { l = 0; y = n / nx; x = n % nx; };
        auto eval_sq = [&](int, int, int, int fx0, int fy0, int fx1, int fy1) {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_cost[y * nx + x]);
            return best;
        };
        auto eval_via = [&](int, int, int, int, int, int, int) { return kHeurInf; };
        long long cexp = 0;
        const bool ok = ch.build({8 * nx + 2}, {8 * nx + 21}, 0, 0, nx - 1, ny - 1, 0u, false, 1.0f, 16.0f, decode,
                                 eval_sq, eval_via, cexp);
        CHECK_FALSE(ok);
        CHECK(ch.exhausted());
        CHECK_FALSE(ch.met_window_edge());
        CHECK_FALSE(ch.any_source_reachable({8 * nx + 21}, decode));
    }
}

TEST_CASE("heuristic: fine backward A* is strictly admissible with early stop and expansion cap", "[heuristic]") {
    std::mt19937 rng(20261124u);
    for (int trial = 0; trial < 60; ++trial) {
        const int nl = (trial % 3 == 0) ? 1 : (trial % 3 == 1 ? 2 : 3);
        const int nx = 21 + static_cast<int>(rng() % 25);
        const int ny = 19 + static_cast<int>(rng() % 23);
        const bool allow_vias = (nl > 1) && (trial % 7 != 0);
        const float via_cost = 4.0f + static_cast<float>(rng() % 12);
        const uint32_t no_track = (nl > 1 && trial % 11 == 0) ? 2u : 0u;

        const std::size_t plane = static_cast<std::size_t>(nx) * ny;
        std::vector<float> cell_cost(static_cast<std::size_t>(nl) * plane, 1.0f);
        std::vector<uint8_t> via_ok(plane, 1);
        const int n_walls = 5 + static_cast<int>(rng() % 10);
        for (int w = 0; w < n_walls; ++w) {
            const int wl = (rng() % 3 == 0) ? -1 : static_cast<int>(rng() % nl);
            const bool solid = (rng() % 2 == 0);
            const float wcost = solid ? kHeurInf : (2.0f + static_cast<float>(rng() % 1000));
            int x0 = static_cast<int>(rng() % nx), y0 = static_cast<int>(rng() % ny);
            const int len = 3 + static_cast<int>(rng() % 20);
            const int d = static_cast<int>(rng() % 8);
            const int thick = 1 + static_cast<int>(rng() % 3);
            for (int step = 0; step < len; ++step)
                for (int ty = 0; ty < thick; ++ty)
                    for (int tx = 0; tx < thick; ++tx) {
                        const int x = x0 + step * kDx[d] + tx;
                        const int y = y0 + step * kDy[d] + ty;
                        if (x < 0 || x >= nx || y < 0 || y >= ny) continue;
                        if (wl < 0) {
                            for (int l = 0; l < nl; ++l) cell_cost[l * plane + y * nx + x] = wcost;
                            if (solid) via_ok[y * nx + x] = 0;
                        } else {
                            cell_cost[wl * plane + y * nx + x] = wcost;
                        }
                    }
        }
        for (std::size_t c = 0; c < plane; ++c)
            if ((rng() % 5) == 0) via_ok[c] = 0;

        int rx0 = (trial % 4 == 0) ? static_cast<int>(rng() % (nx / 4)) : 0;
        int ry0 = (trial % 4 == 0) ? static_cast<int>(rng() % (ny / 4)) : 0;
        int rx1 = (trial % 4 == 0) ? nx - 1 - static_cast<int>(rng() % (nx / 4)) : nx - 1;
        int ry1 = (trial % 4 == 0) ? ny - 1 - static_cast<int>(rng() % (ny / 4)) : ny - 1;

        std::vector<int> goals, sources;
        auto pick_passable = [&]() -> int {
            for (int tries = 0; tries < 200; ++tries) {
                const int l = static_cast<int>(rng() % nl);
                const int x = rx0 + static_cast<int>(rng() % (rx1 - rx0 + 1));
                const int y = ry0 + static_cast<int>(rng() % (ry1 - ry0 + 1));
                const int n = static_cast<int>(l * plane + y * nx + x);
                if (std::isfinite(cell_cost[n])) return n;
            }
            return -1;
        };
        for (int k = 0; k < 1 + static_cast<int>(rng() % 4); ++k) {
            int g = pick_passable();
            if (g >= 0) goals.push_back(g);
        }
        for (int k = 0; k < 1 + static_cast<int>(rng() % 3); ++k) {
            int s = pick_passable();
            if (s >= 0) sources.push_back(s);
        }
        if (goals.empty() || sources.empty()) continue;

        const float ldc = (nl > 1 && trial % 2 == 0) ? (0.05f + 0.10f * static_cast<float>(trial % 5)) : 0.0f;
        const auto dstep = make_dir_step(nl, ldc);
        const std::vector<float> exact =
            exact_fine_backward(nl, nx, ny, rx0, ry0, rx1, ry1, cell_cost, via_ok, via_cost, allow_vias, no_track, goals, dstep);
        bool any_src_exact_reachable = false;
        for (int s : sources)
            if (std::isfinite(exact[s])) any_src_exact_reachable = true;

        auto decode = [&](int n, int& l, int& x, int& y) {
            l = static_cast<int>(static_cast<std::size_t>(n) / plane);
            const std::size_t rem = static_cast<std::size_t>(n) - static_cast<std::size_t>(l) * plane;
            y = static_cast<int>(rem / nx);
            x = static_cast<int>(rem % nx);
        };

        FineBackwardHeuristic fh;
        fh.init(nl, nx, ny);
        REQUIRE(fh.initialized());
        long long fexp = 0;
        const float cap_mult = (trial % 3 == 0) ? 1.0f : (trial % 3 == 1 ? 1.15f : 0.0f);
        const long long max_exp = (trial % 4 == 0) ? 40 : 0;  // exercise hard expansion cap admissibility
        const bool fok = fh.build(
            goals, sources, rx0, ry0, rx1, ry1, no_track, allow_vias, cap_mult, 16.0f, dstep, decode,
            [&](int n, int, int, int) { return cell_cost[n]; },
            [&](int, int, int, int, int, int, int, int) { return true; },
            [&](int n, int, int x, int y) {
                if (!via_ok[static_cast<std::size_t>(y) * nx + x] || !std::isfinite(cell_cost[n])) return kHeurInf;
                return via_cost * cell_cost[n];
            },
            fexp, max_exp);
        if (any_src_exact_reachable) {
            REQUIRE(fok);
            REQUIRE(fh.active());
            REQUIRE(fh.any_source_reachable(sources, decode));
        }
        if (fok) {
            for (int l = 0; l < nl; ++l)
                for (int y = ry0; y <= ry1; ++y)
                    for (int x = rx0; x <= rx1; ++x) {
                        const std::size_t idx = l * plane + y * nx + x;
                        if (!std::isfinite(exact[idx])) continue;
                        const float h = fh.lookup(l, x, y);
                        REQUIRE(std::isfinite(h));
                        REQUIRE(h <= exact[idx] + 1e-3f);
                    }
        }
    }
}

TEST_CASE("heuristic: coarse backward A* stays admissible on unaligned windows and via-from-source", "[heuristic]") {
    // Regression: partial boundary squares (rx0, ry0, rx1, ry1 not aligned to B=4) must use
    // clipped corner coordinates in box_chebyshev so early-stopped lower bounds stay consistent.
    const int nl = 2, nx = 35, ny = 29;
    const std::size_t plane = static_cast<std::size_t>(nx) * ny;
    std::vector<float> cell_cost(static_cast<std::size_t>(nl) * plane, 1.0f);
    std::vector<uint8_t> via_ok(plane, 1);
    for (int y = 5; y < 22; ++y) cell_cost[y * nx + 17] = kHeurInf;
    const auto dstep = make_dir_step(nl, 0.0f);
    const int rx0 = 1, ry0 = 3, rx1 = 33, ry1 = 25;
    const std::vector<int> goals = {static_cast<int>(10 * nx + 2)};
    const std::vector<int> sources = {static_cast<int>(10 * nx + 32)};
    const std::vector<float> exact =
        exact_fine_backward(nl, nx, ny, rx0, ry0, rx1, ry1, cell_cost, via_ok, 6.0f, true, 0u, goals, dstep);
    auto decode = [&](int n, int& l, int& x, int& y) {
        l = static_cast<int>(static_cast<std::size_t>(n) / plane);
        const std::size_t rem = static_cast<std::size_t>(n) - static_cast<std::size_t>(l) * plane;
        y = static_cast<int>(rem / nx);
        x = static_cast<int>(rem % nx);
    };
    auto eval_sq = [&](int l, int, int, int fx0, int fy0, int fx1, int fy1) {
        float best = kHeurInf;
        for (int y = fy0; y <= fy1; ++y)
            for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_cost[l * plane + y * nx + x]);
        return best;
    };
    auto eval_via = [&](int dest_l, int, int, int fx0, int fy0, int fx1, int fy1) {
        float best = kHeurInf;
        for (int y = fy0; y <= fy1; ++y)
            for (int x = fx0; x <= fx1; ++x)
                if (via_ok[y * nx + x] && std::isfinite(cell_cost[dest_l * plane + y * nx + x]))
                    best = std::min(best, 6.0f * cell_cost[dest_l * plane + y * nx + x]);
        return best;
    };
    CoarseHeuristic ch;
    ch.init(nl, nx, ny, 2);
    long long cexp = 0;
    REQUIRE(ch.build(goals, sources, rx0, ry0, rx1, ry1, 0u, true, 1.0f, 4.0f, decode, eval_sq, eval_via, cexp, &dstep));
    for (int l = 0; l < nl; ++l)
        for (int y = ry0; y <= ry1; ++y)
            for (int x = rx0; x <= rx1; ++x) {
                const std::size_t idx = l * plane + y * nx + x;
                if (!std::isfinite(exact[idx])) continue;
                const float h = ch.lookup(l, x, y);
                REQUIRE(std::isfinite(h));
                REQUIRE(h <= exact[idx] + 1e-3f);
            }

    // Via-from-source when the source's own coarse square on layer 0 is completely blocked
    // (e.g. barred/out-of-corridor source stepping directly to layer 1 via a through via).
    for (int y = 8; y < 12; ++y)
        for (int x = 28; x < 32; ++x) cell_cost[y * nx + x] = kHeurInf;
    const std::vector<int> barred_src = {static_cast<int>(10 * nx + 30)};
    const std::vector<int> layer1_goal = {static_cast<int>(plane + 10 * nx + 4)};
    cexp = 0;
    REQUIRE(ch.build(layer1_goal, barred_src, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 16.0f, decode, eval_sq, eval_via, cexp,
                     &dstep));
    CHECK(ch.any_source_reachable(barred_src, decode));
}

TEST_CASE("heuristic: FineBackwardHeuristic::build_parallel matches serial distance-for-distance and is 1t==2t==4t==8t bit-identical",
          "[heuristic]") {
    std::mt19937 rng(20261215u);
    SingleCcdPool pool(8);

    for (int trial = 0; trial < 24; ++trial) {
        const int nl = (trial % 3 == 0) ? 1 : (trial % 3 == 1 ? 2 : 3);
        const int nx = 23 + static_cast<int>(rng() % 21);
        const int ny = 21 + static_cast<int>(rng() % 19);
        const bool allow_vias = (nl > 1) && (trial % 5 != 0);
        const float via_cost = 4.0f + static_cast<float>(rng() % 10);
        const uint32_t no_track = (nl > 1 && trial % 7 == 0) ? 2u : 0u;
        const bool flat = (trial % 2 == 0);

        const std::size_t plane = static_cast<std::size_t>(nx) * ny;
        std::vector<float> cell_cost(static_cast<std::size_t>(nl) * plane, 1.0f);
        std::vector<uint8_t> via_ok(plane, 1);
        const int n_walls = 5 + static_cast<int>(rng() % 9);
        for (int w = 0; w < n_walls; ++w) {
            const int wl = (rng() % 3 == 0) ? -1 : static_cast<int>(rng() % nl);
            const bool solid = (rng() % 2 == 0);
            const float wcost = solid ? kHeurInf : (2.0f + static_cast<float>(rng() % 200));
            const int x0 = static_cast<int>(rng() % nx), y0 = static_cast<int>(rng() % ny);
            const int len = 3 + static_cast<int>(rng() % 18);
            const int d = static_cast<int>(rng() % 8);
            const int thick = 1 + static_cast<int>(rng() % 2);
            for (int step = 0; step < len; ++step)
                for (int ty = 0; ty < thick; ++ty)
                    for (int tx = 0; tx < thick; ++tx) {
                        const int x = x0 + step * kDx[d] + tx;
                        const int y = y0 + step * kDy[d] + ty;
                        if (x < 0 || x >= nx || y < 0 || y >= ny) continue;
                        if (wl < 0) {
                            for (int l = 0; l < nl; ++l) cell_cost[l * plane + y * nx + x] = wcost;
                            if (solid) via_ok[y * nx + x] = 0;
                        } else {
                            cell_cost[wl * plane + y * nx + x] = wcost;
                        }
                    }
        }
        for (std::size_t c = 0; c < plane; ++c)
            if ((rng() % 5) == 0) via_ok[c] = 0;

        const int rx0 = (trial % 4 == 0) ? static_cast<int>(rng() % (nx / 4)) : 0;
        const int ry0 = (trial % 4 == 0) ? static_cast<int>(rng() % (ny / 4)) : 0;
        const int rx1 = (trial % 4 == 0) ? nx - 1 - static_cast<int>(rng() % (nx / 4)) : nx - 1;
        const int ry1 = (trial % 4 == 0) ? ny - 1 - static_cast<int>(rng() % (ny / 4)) : ny - 1;

        std::vector<int> goals, sources;
        auto pick_passable = [&]() -> int {
            for (int tries = 0; tries < 200; ++tries) {
                const int l = static_cast<int>(rng() % nl);
                const int x = rx0 + static_cast<int>(rng() % (rx1 - rx0 + 1));
                const int y = ry0 + static_cast<int>(rng() % (ry1 - ry0 + 1));
                const int n = static_cast<int>(l * plane + y * nx + x);
                if (std::isfinite(cell_cost[n])) return n;
            }
            return -1;
        };
        for (int k = 0; k < 1 + static_cast<int>(rng() % 3); ++k) {
            const int g = pick_passable();
            if (g >= 0) goals.push_back(g);
        }
        for (int k = 0; k < 1 + static_cast<int>(rng() % 3); ++k) {
            const int s = pick_passable();
            if (s >= 0) sources.push_back(s);
        }
        if (goals.empty() || sources.empty()) continue;

        const float ldc = (nl > 1 && trial % 2 == 0) ? (0.05f + 0.08f * static_cast<float>(trial % 4)) : 0.0f;
        const auto dstep = make_dir_step(nl, ldc);
        const std::vector<float> exact =
            exact_fine_backward(nl, nx, ny, rx0, ry0, rx1, ry1, cell_cost, via_ok, via_cost, allow_vias, no_track, goals, dstep);

        auto decode = [&](int n, int& l, int& x, int& y) {
            l = static_cast<int>(static_cast<std::size_t>(n) / plane);
            const std::size_t rem = static_cast<std::size_t>(n) - static_cast<std::size_t>(l) * plane;
            y = static_cast<int>(rem / nx);
            x = static_cast<int>(rem % nx);
        };

        // Case 1: Exhaustive (no cap) -> exact distance-for-distance equality with serial build.
        // Case 2: Capped / early-stop -> strict admissibility on every reachable cell and exact stop_f_.
        const bool exhaustive = (trial % 3 == 0);
        const float cap_mult = exhaustive ? 0.0f : (trial % 3 == 1 ? 1.0f : 1.15f);
        const long long max_exp = exhaustive ? 0 : (trial % 6 == 2 ? 35 : 0);

        FineBackwardHeuristic ser;
        ser.init(nl, nx, ny, flat);
        long long sexp = 0;
        const bool sok = ser.build(
            goals, sources, rx0, ry0, rx1, ry1, no_track, allow_vias, cap_mult, 8.0f, dstep, decode,
            [&](int n, int, int, int) { return cell_cost[n]; },
            [&](int, int, int, int, int, int, int, int) { return true; },
            [&](int n, int, int x, int y) {
                if (!via_ok[static_cast<std::size_t>(y) * nx + x] || !std::isfinite(cell_cost[n])) return kHeurInf;
                return via_cost * cell_cost[n];
            },
            sexp, max_exp);

        std::vector<uint32_t> ref_bits;
        uint32_t ref_stop_bits = 0;
        long long ref_pexp = -1;
        bool ref_ok = false;
        bool ref_exh = false;
        bool ref_edge = false;

        for (int nt : {1, 2, 4, 8}) {
            FineBackwardHeuristic par;
            par.init(nl, nx, ny, flat);
            long long pexp = 0;
            bool pok = false;
            {
                SingleCcdPool::ActiveGuard guard(&pool, nt);
                pok = par.build_parallel(
                    nt > 1 ? &pool : nullptr, goals, sources, rx0, ry0, rx1, ry1, no_track, allow_vias, cap_mult, 8.0f,
                    dstep, decode,
                    [&](int, int n, int, int, int) { return cell_cost[n]; },
                    [&](int, int, int, int, int, int, int, int, int) { return true; },
                    [&](int, int n, int, int x, int y) {
                        if (!via_ok[static_cast<std::size_t>(y) * nx + x] || !std::isfinite(cell_cost[n])) return kHeurInf;
                        return via_cost * cell_cost[n];
                    },
                    pexp, max_exp);
            }
            REQUIRE(pok == sok);
            if (exhaustive) {
                REQUIRE(par.exhausted() == ser.exhausted());
            }

            std::vector<uint32_t> cur_bits;
            cur_bits.reserve(static_cast<std::size_t>(nl) * (ry1 - ry0 + 1) * (rx1 - rx0 + 1));
            for (int l = 0; l < nl; ++l) {
                for (int y = ry0; y <= ry1; ++y) {
                    for (int x = rx0; x <= rx1; ++x) {
                        const std::size_t idx = l * plane + y * nx + x;
                        const float h = par.lookup(l, x, y);
                        uint32_t hb = 0;
                        std::memcpy(&hb, &h, sizeof hb);
                        cur_bits.push_back(hb);
                        if (pok && std::isfinite(exact[idx])) {
                            REQUIRE(std::isfinite(h));
                            REQUIRE(h <= exact[idx] + 1e-3f);
                            const float sd = par.settled_distance(l, x, y);
                            if (std::isfinite(sd)) {
                                REQUIRE(std::abs(sd - exact[idx]) <= 1e-4f * std::max(1.0f, exact[idx]));
                            }
                            if (exhaustive) {
                                const float d_ser = ser.settled_distance(l, x, y);
                                REQUIRE(std::isfinite(sd));
                                REQUIRE(std::isfinite(d_ser));
                                REQUIRE(std::abs(sd - d_ser) <= 1e-4f * std::max(1.0f, d_ser));
                            }
                        } else if (pok && exhaustive && !std::isfinite(exact[idx])) {
                            REQUIRE(!std::isfinite(h));
                        }
                    }
                }
            }

            uint32_t stop_bits = 0;
            const float sf = par.stop_f();
            std::memcpy(&stop_bits, &sf, sizeof stop_bits);
            if (nt == 1) {
                ref_bits = std::move(cur_bits);
                ref_stop_bits = stop_bits;
                ref_pexp = pexp;
                ref_ok = pok;
                ref_exh = par.exhausted();
                ref_edge = par.met_window_edge();
            } else {
                REQUIRE(pok == ref_ok);
                REQUIRE(par.exhausted() == ref_exh);
                REQUIRE(par.met_window_edge() == ref_edge);
                REQUIRE(stop_bits == ref_stop_bits);
            REQUIRE(pexp == ref_pexp);
            REQUIRE(cur_bits == ref_bits);
            }
        }
    }

    // Edge cases for build_parallel: empty/out-of-window goals & sources, unreachable walled pocket,
    // and large-grid early-stop pending_exact pruning + unsettling (> 2048 pending records).
    {
        const int nl = 1, nx = 96, ny = 96;
        const std::size_t plane = static_cast<std::size_t>(nx) * ny;
        const auto dstep = make_dir_step(nl, 0.0f);
        auto decode = [&](int n, int& l, int& x, int& y) { l = 0; y = n / nx; x = n % nx; };
        std::vector<float> cost(plane, 1.0f);
        std::vector<uint8_t> no_via(plane, 0);

        FineBackwardHeuristic par;
        par.init(nl, nx, ny, false);
        long long pexp = 0;
        // Out-of-window source -> false.
        CHECK_FALSE(par.build_parallel(
            nullptr, {10 * nx + 10}, {95 * nx + 95}, 0, 0, 50, 50, 0u, false, 0.0f, 0.0f, dstep, decode,
            [&](int, int n, int, int, int) { return cost[n]; },
            [&](int, int, int, int, int, int, int, int, int) { return true; },
            [&](int, int, int, int, int) { return kHeurInf; }, pexp));
        // Out-of-window goal -> false.
        CHECK_FALSE(par.build_parallel(
            nullptr, {95 * nx + 95}, {10 * nx + 10}, 0, 0, 50, 50, 0u, false, 0.0f, 0.0f, dstep, decode,
            [&](int, int n, int, int, int) { return cost[n]; },
            [&](int, int, int, int, int, int, int, int, int) { return true; },
            [&](int, int, int, int, int) { return kHeurInf; }, pexp));

        // Large open grid with hard expansion cap exercising pending_exact pruning & early-stop unsettling.
        const std::vector<int> goals = {2 * nx + 2};
        const std::vector<int> sources = {93 * nx + 93};
        const auto exact = exact_fine_backward(nl, nx, ny, 0, 0, nx - 1, ny - 1, cost, no_via, 10.0f, false, 0u, goals, dstep);
        {
            SingleCcdPool::ActiveGuard guard(&pool, 4);
            REQUIRE(par.build_parallel(
                &pool, goals, sources, 0, 0, nx - 1, ny - 1, 0u, false, 0.0f, 0.0f, dstep, decode,
                [&](int, int n, int, int, int) { return cost[n]; },
                [&](int, int, int, int, int, int, int, int, int) { return true; },
                [&](int, int, int, int, int) { return kHeurInf; }, pexp, 5000));
        }
        CHECK_FALSE(par.exhausted());
        CHECK(std::isfinite(par.stop_f()));
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                REQUIRE(par.lookup(0, x, y) <= exact[y * nx + x] + 1e-3f);

        // Walled-off unreachable source -> returns false, exhausted_ == true.
        for (int y = 0; y < ny; ++y) cost[y * nx + 48] = kHeurInf;
        {
            SingleCcdPool::ActiveGuard guard(&pool, 4);
            CHECK_FALSE(par.build_parallel(
                &pool, goals, sources, 0, 0, nx - 1, ny - 1, 0u, false, 0.0f, 0.0f, dstep, decode,
                [&](int, int n, int, int, int) { return cost[n]; },
                [&](int, int, int, int, int, int, int, int, int) { return true; },
                [&](int, int, int, int, int) { return kHeurInf; }, pexp));
        }
        CHECK(par.exhausted());
        CHECK_FALSE(par.any_source_reachable(sources, decode));
    }
}

TEST_CASE("heuristic: monotonic-tightening cache hits on tightening and invalidates on any relaxation or rip-up",
          "[heuristic]") {
    MonotonicHeurKey base;
    base.net = 3;
    base.rx0 = 0;
    base.ry0 = 0;
    base.rx1 = 100;
    base.ry1 = 80;
    base.goal_hash = 0x123456789abcdef0ULL;
    base.own_hash = 0;
    base.corr_hash = 0;
    base.forbid_gen = 0;
    base.forbid_bars = 0;
    base.monotonic_reset_gen = 7;
    base.ov_monotonic_reset_gen = 0;
    base.no_track_layers = 0u;
    base.pres = 10.0f;
    base.via_cost = 10.0;
    base.hard = false;
    base.use_margin = false;
    base.allow_vias = true;
    base.corr_on = false;
    base.forbid_on = false;
    base.own_stamp_on = false;
    base.weighted = false;

    const uint64_t src_a = 0xaaaaULL;
    const uint64_t src_b = 0xbbbbULL;

    // Exact match hits (both exhausted and capped).
    CHECK(can_reuse_monotonic(base, base, true, src_a, src_a));
    CHECK(can_reuse_monotonic(base, base, false, src_a, src_a));
    // Exhausted field hits even with different sources; non-exhausted requires matching sources.
    CHECK(can_reuse_monotonic(base, base, true, src_b, src_a));
    CHECK_FALSE(can_reuse_monotonic(base, base, false, src_b, src_a));

    // Monotonic tightenings MUST hit:
    {
        MonotonicHeurKey cur = base;
        cur.rx0 = 10; cur.ry0 = 5; cur.rx1 = 90; cur.ry1 = 70;  // window subset W1 <= W0
        cur.pres = 1000.0f;                                      // pres increased
        cur.via_cost = 15.0;                                     // via cost increased
        cur.no_track_layers = 1u;                                // additional forbidden layer
        cur.allow_vias = false;                                  // vias tightened off
        cur.own_hash = 0x999ULL;                                 // own vias added from empty
        cur.corr_on = true; cur.corr_hash = 0x777ULL;            // corridor added
        cur.forbid_on = true; cur.forbid_gen = 2; cur.forbid_bars = 1;  // bars added
        cur.use_margin = true;                                   // margin map >= exact map
        cur.hard = true;                                         // hard (+inf) >= soft
        CHECK(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }

    // Any relaxation or rip-up MUST invalidate:
    {
        MonotonicHeurKey cur = base;
        cur.net = base.net + 1;
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.goal_hash = base.goal_hash ^ 1ULL;
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.weighted = true;
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.own_stamp_on = true;
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.monotonic_reset_gen = base.monotonic_reset_gen + 1;  // ANY net ripped up!
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.ov_monotonic_reset_gen = 1;  // overlay rip-up
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.pres = 9.9f;  // pres dropped
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.pres = -1.0f;  // negative pres disallowed
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.via_cost = 9.5;  // via cost dropped
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cur = base;
        cur.rx1 = 101;  // window expanded outside cached window
        CHECK_FALSE(can_reuse_monotonic(cur, base, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cached_nt = base;
        cached_nt.no_track_layers = 3u;
        MonotonicHeurKey cur_relaxed = base;
        cur_relaxed.no_track_layers = 1u;  // layer 1 re-enabled -> relaxation
        CHECK_FALSE(can_reuse_monotonic(cur_relaxed, cached_nt, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cached_nv = base;
        cached_nv.allow_vias = false;
        MonotonicHeurKey cur_v = base;
        cur_v.allow_vias = true;  // vias re-enabled -> relaxation
        CHECK_FALSE(can_reuse_monotonic(cur_v, cached_nv, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cached_own = base;
        cached_own.own_hash = 0x555ULL;
        MonotonicHeurKey cur_own = base;
        cur_own.own_hash = 0x666ULL;  // non-empty own-via set changed
        CHECK_FALSE(can_reuse_monotonic(cur_own, cached_own, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cached_corr = base;
        cached_corr.corr_on = true;
        cached_corr.corr_hash = 0x111ULL;
        MonotonicHeurKey cur_nocorr = base;
        cur_nocorr.corr_on = false;  // corridor removed -> relaxation
        CHECK_FALSE(can_reuse_monotonic(cur_nocorr, cached_corr, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cached_hard = base;
        cached_hard.hard = true;
        cached_hard.use_margin = true;
        MonotonicHeurKey cur_soft = cached_hard;
        cur_soft.hard = false;  // hard -> soft relaxes +inf
        CHECK_FALSE(can_reuse_monotonic(cur_soft, cached_hard, true, src_a, src_a));
        MonotonicHeurKey cur_exact = cached_hard;
        cur_exact.use_margin = false;  // margin -> exact relaxes
        CHECK_FALSE(can_reuse_monotonic(cur_exact, cached_hard, true, src_a, src_a));
    }
    {
        MonotonicHeurKey cached_bar = base;
        cached_bar.forbid_on = true;
        cached_bar.forbid_gen = 4;
        cached_bar.forbid_bars = 2;
        MonotonicHeurKey cur_more = cached_bar;
        cur_more.forbid_bars = 3;  // additional bars in same gen -> valid
        CHECK(can_reuse_monotonic(cur_more, cached_bar, true, src_a, src_a));
        MonotonicHeurKey cur_newgen = cached_bar;
        cur_newgen.forbid_gen = 5;  // new forbid gen -> invalid
        CHECK_FALSE(can_reuse_monotonic(cur_newgen, cached_bar, true, src_a, src_a));
    }

    // Functional admissibility proof: build FineBackwardHeuristic before adding another net's wall,
    // verify cached h(u) <= exact_dist_after_add(u) everywhere, AND verify ripping up a wall would
    // make the old field inadmissible (proving why rip-up invalidation is mandatory).
    {
        const int nl = 1, nx = 24, ny = 16;
        const std::size_t plane = static_cast<std::size_t>(nx) * ny;
        const auto dstep = make_dir_step(nl, 0.0f);
        std::vector<float> cost_t0(plane, 1.0f);
        std::vector<uint8_t> via_ok(plane, 0);
        // Existing partial wall at x = 10, y = 2..12.
        for (int y = 2; y <= 12; ++y) cost_t0[y * nx + 10] = kHeurInf;

        const std::vector<int> goals = {8 * nx + 2};
        const std::vector<int> sources = {8 * nx + 20};
        auto decode = [&](int n, int& l, int& x, int& y) { l = 0; y = n / nx; x = n % nx; };

        FineBackwardHeuristic fh;
        fh.init(nl, nx, ny, true);
        long long exp0 = 0;
        REQUIRE(fh.build(
            goals, sources, 0, 0, nx - 1, ny - 1, 0u, false, 0.0f, 0.0f, dstep, decode,
            [&](int n, int, int, int) { return cost_t0[n]; },
            [&](int, int, int, int, int, int, int, int) { return true; },
            [&](int, int, int, int) { return kHeurInf; }, exp0));

        // Add another net's copper wall (monotonic tightening: cost only increases).
        std::vector<float> cost_added = cost_t0;
        for (int y = 0; y <= 6; ++y) cost_added[y * nx + 14] = 50.0f;
        const auto exact_added = exact_fine_backward(nl, nx, ny, 0, 0, nx - 1, ny - 1, cost_added, via_ok, 10.0f,
                                                     false, 0u, goals, dstep);
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const float ex = exact_added[y * nx + x];
                if (!std::isfinite(ex)) continue;
                CHECK(fh.lookup(0, x, y) <= ex + 1e-3f);
            }
        }

        // Rip up the wall at x = 10 (non-monotonic!): old field WOULD overestimate without invalidation.
        std::vector<float> cost_ripped(plane, 1.0f);
        const auto exact_ripped = exact_fine_backward(nl, nx, ny, 0, 0, nx - 1, ny - 1, cost_ripped, via_ok, 10.0f,
                                                      false, 0u, goals, dstep);
        CHECK(fh.lookup(0, 20, 8) > exact_ripped[8 * nx + 20] + 1.0f);
    }
}

TEST_CASE("heuristic: segmented (min,+) active-tile relaxation matches scalar reference and exact Dijkstra",
          "[heuristic]") {
    // 1D segmented row test with infinite barriers and empty tile edge case.
    {
        TileEdgeWeights empty_ew{};
        CHECK_FALSE(relax_tile_min_plus_sweep(nullptr, 0, 0, empty_ew));
        float d[10] = {0.0f, kHeurInf, kHeurInf, kHeurInf, kHeurInf, kHeurInf, kHeurInf, 2.0f, kHeurInf, kHeurInf};
        float wr[10] = {1.5f, 2.0f, kHeurInf, 1.0f, 1.0f, 1.0f, 1.0f, 3.0f, 1.0f, kHeurInf};
        float wl[10] = {kHeurInf, 1.0f, 1.0f, kHeurInf, 1.0f, 1.0f, 1.0f, 1.5f, 1.0f, 1.0f};
        REQUIRE(relax_row_min_plus_scalar(d, wr, wl, 10));
        CHECK(d[0] == 0.0f);
        CHECK(std::abs(d[1] - 1.5f) < 1e-5f);
        CHECK(std::abs(d[2] - 3.5f) < 1e-5f);
        // Barrier between 2 and 3 prevents L->R propagation past index 2; R->L from 7 reaches 3.
        CHECK(std::abs(d[6] - 3.5f) < 1e-5f);
        CHECK(std::abs(d[5] - 4.5f) < 1e-5f);
        CHECK(std::abs(d[4] - 5.5f) < 1e-5f);
        CHECK(std::abs(d[3] - 6.5f) < 1e-5f);
        CHECK(std::abs(d[8] - 5.0f) < 1e-5f);
        CHECK(std::abs(d[9] - 6.0f) < 1e-5f);
        CHECK_FALSE(relax_row_min_plus_scalar(d, wr, wl, 10));
    }

    // 2D 32x32 walled tiles: compare SIMD vs scalar sweep bit-for-bit AND against exact_fine_backward /
    // FineBackwardHeuristic::build.
    std::mt19937 rng(20261216u);
    for (int trial = 0; trial < 12; ++trial) {
        const int w = (trial % 2 == 0) ? 32 : 27;  // both exact SIMD multiple and non-multiple tail
        const int h = (trial % 2 == 0) ? 32 : 23;
        const std::size_t n = static_cast<std::size_t>(w) * h;
        std::vector<float> cell_cost(n, 1.0f);
        for (int b = 0; b < 6; ++b) {
            const int x0 = static_cast<int>(rng() % w), y0 = static_cast<int>(rng() % h);
            const int len = 3 + static_cast<int>(rng() % 14);
            const int d = static_cast<int>(rng() % 8);
            const float wc = (rng() % 2 == 0) ? kHeurInf : (2.0f + static_cast<float>(rng() % 20));
            for (int step = 0; step < len; ++step) {
                const int x = x0 + step * kDx[d], y = y0 + step * kDy[d];
                if (x >= 0 && x < w && y >= 0 && y < h) cell_cost[y * w + x] = wc;
            }
        }
        const auto dstep = make_dir_step(1, trial % 2 == 0 ? 0.1f : 0.0f);
        std::vector<int> goals;
        for (int k = 0; k < 2; ++k) {
            const int idx = static_cast<int>(rng() % n);
            if (std::isfinite(cell_cost[idx])) goals.push_back(idx);
        }
        if (goals.empty()) {
            cell_cost[0] = 1.0f;
            goals.push_back(0);
        }

        // Build per-direction backward edge weights: moving from v=(x,y) to u=(x+dx,y+dy) costs dstep[0][d]*cell_cost[v]
        // when both v and u are passable.
        std::array<std::vector<float>, 8> wbuf;
        TileEdgeWeights ew;
        for (int d = 0; d < 8; ++d) {
            wbuf[static_cast<std::size_t>(d)].assign(n, kHeurInf);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const int v = y * w + x;
                    if (!std::isfinite(cell_cost[v])) continue;
                    const int ux = x + kDx[d], uy = y + kDy[d];
                    if (ux < 0 || ux >= w || uy < 0 || uy >= h) continue;
                    if (!std::isfinite(cell_cost[uy * w + ux])) continue;
                    wbuf[static_cast<std::size_t>(d)][v] = dstep[0][static_cast<std::size_t>(d)] * cell_cost[v];
                }
            }
            ew.w[static_cast<std::size_t>(d)] = wbuf[static_cast<std::size_t>(d)].data();
        }

        std::vector<float> d_simd(n, kHeurInf);
        std::vector<float> d_scal(n, kHeurInf);
        for (int g : goals) {
            d_simd[g] = 0.0f;
            d_scal[g] = 0.0f;
        }
        const int it_simd = solve_tile_min_plus(d_simd.data(), w, h, ew, 0, true);
        const int it_scal = solve_tile_min_plus(d_scal.data(), w, h, ew, 0, false);
        REQUIRE(it_simd == it_scal);
        if (trial == 0) {
            std::vector<float> d_one(n, kHeurInf);
            for (int g : goals) d_one[g] = 0.0f;
            CHECK(solve_tile_min_plus(d_one.data(), w, h, ew, 1, true) == 1);
        }
        for (std::size_t i = 0; i < n; ++i) {
            uint32_t bs = 0, bv = 0;
            std::memcpy(&bs, &d_scal[i], sizeof bs);
            std::memcpy(&bv, &d_simd[i], sizeof bv);
            REQUIRE(bv == bs);  // bit-for-bit identical between SIMD and scalar!
        }

        std::vector<uint8_t> no_via(n, 0);
        const auto exact = exact_fine_backward(1, w, h, 0, 0, w - 1, h - 1, cell_cost, no_via, 10.0f, false, 0u, goals, dstep);
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(exact[i])) {
                REQUIRE(!std::isfinite(d_simd[i]));
            } else {
                REQUIRE(std::isfinite(d_simd[i]));
                REQUIRE(std::abs(d_simd[i] - exact[i]) <= 1e-4f * std::max(1.0f, exact[i]));
            }
        }
    }
}

TEST_CASE("heuristic: end-to-end parallel FineBackwardHeuristic and monotonic cache in GridRouter", "[heuristic]") {
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.comps = {
        {"SMD1", "U1", 2500, 3000},   {"SMD1", "U2", 21500, 13000},
        {"SMD1", "U3", 2500, 13000},  {"SMD1", "U4", 21500, 3000},
        {"SMD1", "U5", 6000, 8000},   {"SMD1", "U6", 18000, 8000},
    };
    s.nets = {
        {"N1", {"U1-1", "U2-1"}},
        {"N2", {"U3-1", "U4-1"}},
        {"N3", {"U5-1", "U6-1"}},
    };
    s.extra_structure =
        "    (keepout \"K1\" (polygon F.Cu 0  9000 1500  10000 1500  10000 13500  9000 13500  9000 1500))\n"
        "    (keepout \"K2\" (polygon F.Cu 0  14000 2500  15000 2500  15000 14500  14000 14500  14000 2500))\n"
        "    (keepout \"K3\" (polygon B.Cu 0  11500 5000  12500 5000  12500 11000  11500 11000  11500 5000))\n";
    const kr::Board b = kr::read_dsn(krtest::make_dsn(s));

    for (bool paged : {false, true}) {
        std::string ref_ses;
        long long ref_exp = -1;
        for (int t : {1, 2, 4, 8}) {
            kr::RouterOptions o;
            o.edge_clearance_um = 250;
            o.parallel_astar = true;
            o.threads = t;
            o.force_paged_scratch = paged;
            o.heuristic_trigger = 8;
            o.heuristic_stage2_trigger = 24;
            kr::grid_router::GridRouter router(b, kr::detail::with_margin(o), o);
            router.set_test_parallel_threshold(16);
            const kr::RouteResult r = router.run();
            REQUIRE(r.connections_routed == r.connections);
            kr::RouterOptions v;
            v.edge_clearance_um = 250;
            CHECK(kr::verify_routes(b, r, v).empty());
            CHECK(r.nets_dropped_by_verifier == 0);
            for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
                CHECK(krtest::copper_connected(b, r, static_cast<int>(ni)));
            }
            CHECK(router.monotonic_heur_hits() >= 0);

            std::ostringstream os;
            kr::write_ses(os, b, r, "mc7", "mc7.dsn");
            const std::string ses = os.str();
            if (ref_ses.empty()) {
                ref_ses = ses;
                ref_exp = r.expansions;
            } else {
                CHECK(ses == ref_ses);
                CHECK(r.expansions == ref_exp);
            }
        }
    }

    // Also exercise parallel FineBackwardHeuristic triggered from serial search_window_impl
    // (par_pool == nullptr -> local ActiveGuard) when stage2 triggers before parallel A* handoff.
    {
        std::string ref_ses;
        long long ref_exp = -1;
        for (int t : {1, 4}) {
            kr::RouterOptions o;
            o.edge_clearance_um = 250;
            o.parallel_astar = true;
            o.threads = t;
            o.heuristic_trigger = 8;
            o.heuristic_stage2_trigger = 24;
            kr::grid_router::GridRouter router(b, kr::detail::with_margin(o), o);
            router.set_test_parallel_threshold(10'000'000);
            const kr::RouteResult r = router.run();
            REQUIRE(r.connections_routed == r.connections);
            kr::RouterOptions v;
            v.edge_clearance_um = 250;
            CHECK(kr::verify_routes(b, r, v).empty());
            for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
                CHECK(krtest::copper_connected(b, r, static_cast<int>(ni)));
            }
            std::ostringstream os;
            kr::write_ses(os, b, r, "mc7_pre", "mc7_pre.dsn");
            const std::string ses = os.str();
            if (ref_ses.empty()) {
                ref_ses = ses;
                ref_exp = r.expansions;
            } else {
                CHECK(ses == ref_ses);
                CHECK(r.expansions == ref_exp);
            }
        }
    }
}
