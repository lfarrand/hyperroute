// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

#include "astar_heap.hpp"
#include "heuristic.hpp"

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
