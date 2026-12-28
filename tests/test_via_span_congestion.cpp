// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/via_span_congestion.hpp"
#include "astar_heap.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <limits>
#include <thread>
#include <vector>

namespace {
using kr::ViaLayerCongestion;
using kr::ViaPricingMode;
using kr::via_span_cost;
using enum ViaPricingMode;
constexpr std::array modes{DestinationOnly, MeanSpanHistory, SumSpanOccupancy};

TEST_CASE("Via history follows the physical span even for an inner landing", "[via_span_congestion]") {
    std::array<ViaLayerCongestion, 6> layers{};
    for (auto mode : modes) CHECK(via_span_cost(layers, {}, 1, 6, 2, mode) == 6);
    layers[1].history = 3;
    CHECK(via_span_cost(layers, {}, 1, 6, 2) == 24);
    CHECK(via_span_cost(layers, {}, 1, 6, 2, MeanSpanHistory) == 9);
    CHECK(via_span_cost(layers, {}, 1, 6, 2, SumSpanOccupancy) == 24);

    layers[1].history = 0;
    layers[3].history = 6;
    CHECK(via_span_cost(layers, {}, 1, 6, 2) == 6);
    CHECK(via_span_cost(layers, {}, 1, 6, 2, MeanSpanHistory) == 12);
    CHECK(via_span_cost(layers, {2, 4}, 2, 6, 2, MeanSpanHistory) == 18);
    layers[3].occupancy = 2;
    for (auto mode : modes) CHECK(via_span_cost(layers, {0, 1}, 1, 6, 2, mode) == 6);
    layers[0].excluded = true;
    layers[5].occupancy = 17;
    CHECK(via_span_cost(layers, {2, 4}, 4, 6, 2, SumSpanOccupancy) == 54);
}

TEST_CASE("The occupancy sum adds to the normal peak and uses the same exclusions", "[via_span_congestion]") {
    std::array<ViaLayerCongestion, 4> layers{};
    layers[1].occupancy = 2;
    layers[2].occupancy = 3;
    layers[3].history = 1;
    CHECK(via_span_cost(layers, {}, 3, 4, 2, DestinationOnly, 4) == 72);
    CHECK(via_span_cost(layers, {}, 3, 4, 2, SumSpanOccupancy, 4) == 112);
    CHECK(via_span_cost(layers, {}, 3, 4, 0, SumSpanOccupancy) == 8);
    for (auto mode : modes) {
        CHECK_FALSE(via_span_cost(layers, {}, 3, 4, 0, mode, 0, true));
        CHECK_FALSE(via_span_cost(layers, {2, 3}, 3, 4, 1, mode, 0, true));
    }
    layers = {};
    layers[1].excluded = true;
    for (auto mode : modes) {
        CHECK_FALSE(via_span_cost(layers, {}, 3, 4, 0, mode));
        CHECK_FALSE(via_span_cost(layers, {0, 2}, 2, 4, 0, mode));
        CHECK(via_span_cost(layers, {2, 3}, 3, 4, 0, mode, 0, true) == 4);
        CHECK_FALSE(via_span_cost(layers, {2, 3}, 3, 4, 0, mode, 1, true));
    }
}

TEST_CASE("Invalid via inputs cannot enter the open list", "[via_span_congestion]") {
    std::array<ViaLayerCongestion, 4> layers{};
    CHECK_FALSE(via_span_cost({}, {}, 0, 1, 0));
    CHECK_FALSE(via_span_cost(layers, {1, 1}, 1, 1, 0));
    CHECK_FALSE(via_span_cost(layers, {1, 4}, 1, 1, 0));
    CHECK_FALSE(via_span_cost(layers, {1, 3}, 0, 1, 0));
    CHECK_FALSE(via_span_cost(layers, {-1, 2}, 1, 1, 0));
    CHECK_FALSE(via_span_cost(layers, {}, 0, 1, -1));
    layers[1].history = std::numeric_limits<float>::max();
    CHECK_FALSE(via_span_cost(layers, {}, 1, 2, 0));
    layers[1].history = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(via_span_cost(layers, {}, 0, 1, 0));
}

// A 4 x 4 ball array on an eleven-cell square. Eight inner balls escape to
// the near and far edges. A track clears a ball one cell away. A through
// drill needs more than one cell, so check squared distance on the pad layer.
constexpr int width = 11, plane = width * width, nets = 8, limit = 1500;
constexpr float empty_cost = 4;
using Grid = std::vector<ViaLayerCongestion>;

bool pad(int site) {
    const int x = site % width, y = site / width;
    return x > 0 && x < 10 && y > 0 && y < 10 && x % 2 == 0 && y % 2 == 0;
}

struct Route {
    std::vector<int> nodes;
    std::vector<int> copper;
    std::uint32_t cost_bits = 0;
    int expansions = 0, vias = 0, length = 0;
    bool operator==(const Route&) const = default;
};

// Direct reference. Read the layer-major grid anew for every via edge,
// independently of the module's gathered samples and the search cache.
float direct_cost(const Grid& grid, int node, int layers, float pressure, ViaPricingMode mode) {
    int peak = 0, total = 0;
    double h = 0;
    for (int i = node % plane; i < layers * plane; i += plane) {
        if (grid[i].excluded) return std::numeric_limits<float>::infinity();
        h += grid[i].history;
        peak = std::max(peak, grid[i].occupancy);
        total += grid[i].occupancy;
    }
    const float history = mode == MeanSpanHistory ? static_cast<float>(h / layers) : grid[node].history;
    float price = (1 + history) * (1 + pressure * peak);
    if (mode == SumSpanOccupancy) price += pressure * total;
    return empty_cost * price;
}

Route search(const Grid& grid, int layers, int net, float pressure, ViaPricingMode mode, bool reference) {
    const int y = 2 + 2 * (net / 2);
    const int start = y * width + (net % 2 ? 6 : 4);
    const bool right = net % 2 == (net / 2) % 2;
    const int goal = (net / 2 * (layers - 1) / 3) * plane + y * width + (right ? width - 1 : 0);
    const float inf = std::numeric_limits<float>::infinity();
    std::vector<float> g(grid.size(), inf), cache(grid.size(), -1);
    std::vector<int> parent(grid.size(), -1);
    std::vector<ViaLayerCongestion> column(layers);
    kr::detail::QuadHeap open;
    g[start] = 0;
    open.push(kr::detail::heap_key(0, start));
    Route route;
    while (!open.empty() && route.expansions < limit) {
        const auto key = open.pop();
        const int n = kr::detail::heap_node(key);
        if (kr::detail::heap_f(key) != g[n]) continue;
        ++route.expansions;
        if (n == goal) {
            route.cost_bits = std::bit_cast<std::uint32_t>(g[n]);
            for (int i = n; i >= 0; i = parent[i]) {
                route.nodes.push_back(i);
                route.copper.push_back(i);
                if (parent[i] < 0) break;
                if (i / plane == parent[i] / plane) {
                    ++route.length;
                } else {
                    ++route.vias;
                    for (int l = 0; l < layers; ++l) route.copper.push_back(l * plane + i % plane);
                }
            }
            std::sort(route.copper.begin(), route.copper.end());
            route.copper.erase(std::unique(route.copper.begin(), route.copper.end()), route.copper.end());
            break;
        }
        auto offer = [&](int next, float step) {
            if (g[n] + step >= g[next]) return;
            g[next] = g[n] + step;
            parent[next] = n;
            open.push(kr::detail::heap_key(g[next], next));
        };
        const int site = n % plane;
        for (int d : {-width, -1, 1, width}) {
            if (site + d < 0 || site + d >= plane || (d == -1 && site % width == 0) ||
                (d == 1 && site % width == width - 1)) continue;
            const int next = n + d;
            if (next < plane && pad(next)) continue;
            offer(next, (1 + grid[next].history) * (1 + pressure * grid[next].occupancy));
        }
        for (int next = site; next < layers * plane; next += plane) {
            if (next == n) continue;
            if (reference) {
                offer(next, direct_cost(grid, next, layers, pressure, mode));
                continue;
            }
            // Only the empty price bounds all modes. Destination history
            // alone can overestimate the mean. Cache for this snapshot only.
            if (g[n] + empty_cost >= g[next]) continue;
            if (cache[next] < 0) {
                for (int l = 0; l < layers; ++l) column[l] = grid[l * plane + site];
                cache[next] = via_span_cost(column, {}, next / plane, empty_cost, pressure, mode).value_or(inf);
            }
            offer(next, cache[next]);
        }
    }
    return route;
}

struct Pass {
    std::array<Route, nets> routes;
    int conflicts = 0, expansions = 0, clean = 0, vias = 0, length = 0;
    bool operator==(const Pass&) const = default;
};

std::array<Pass, 5> compare_bga(int layers, ViaPricingMode mode, int threads, bool reference) {
    Grid grid(layers * plane);
    for (int site = 0; site < plane; ++site) {
        for (int ball = 0; ball < plane; ++ball) {
            if (!pad(ball)) continue;
            const int dx = site % width - ball % width, dy = site / width - ball / width;
            if (dx * dx + dy * dy <= 1) grid[site].excluded = true;
        }
    }
    std::array<Pass, 5> passes;
    for (int p = 0; p < static_cast<int>(passes.size()); ++p) {
        auto& pass = passes[p];
        // Each worker reads the previous pass and writes its own net slots.
        // Join before the fixed-order reduction and history update.
        {
            std::vector<std::jthread> workers;
            for (int t = 0; t < threads; ++t) workers.emplace_back([&, t] {
                for (int net = t; net < nets; net += threads) {
                    Grid local = grid;
                    if (p > 0) {
                        for (int n : passes[p - 1].routes[net].copper) --local[n].occupancy;
                    }
                    pass.routes[net] = search(local, layers, net, 0.5f * p, mode, reference);
                }
            });
        }
        for (auto& cell : grid) cell.occupancy = 0;
        for (const auto& r : pass.routes) {
            for (int n : r.copper) ++grid[n].occupancy;
            pass.expansions += r.expansions;
            pass.length += r.length;
            pass.vias += r.vias;
        }
        for (auto& cell : grid) {
            if (cell.occupancy <= 1) continue;
            ++pass.conflicts;
            cell.history += 1;
        }
        for (const auto& r : pass.routes) {
            if (!r.nodes.empty() && std::none_of(r.copper.begin(), r.copper.end(),
                                                 [&](int n) { return grid[n].occupancy > 1; }))
                ++pass.clean;
        }
    }
    return passes;
}

TEST_CASE("Crowded BGA search agrees with direct prices at one and four threads", "[via_span_congestion]") {
    constexpr std::array names{"DestinationOnly", "MeanSpanHistory", "SumSpanOccupancy"};
    for (int layers : {4, 8, 12}) {
        Pass empty_pass;
        for (auto mode : modes) {
            const auto name = names[static_cast<int>(mode)];
            CAPTURE(layers, name);
            const auto serial = compare_bga(layers, mode, 1, false);
            REQUIRE(serial == compare_bga(layers, mode, 1, true));
            REQUIRE(serial == compare_bga(layers, mode, 4, false));
            if (mode == DestinationOnly) empty_pass = serial.front();
            CHECK(serial.front() == empty_pass);
            CHECK(serial.front().conflicts > 0);
            int expansions = 0;
            std::cout << layers << " layers " << name << " conflicts";
            for (const auto& pass : serial) {
                std::cout << " " << pass.conflicts;
                expansions += pass.expansions;
                for (const auto& r : pass.routes) {
                    REQUIRE_FALSE(r.nodes.empty());
                    CHECK(r.expansions <= limit);
                }
            }
            const auto& last = serial.back();
            CHECK(last.clean > 0);
            CHECK(last.vias > 0);
            std::cout << " expansions " << expansions << " clean " << last.clean << "/" << nets
                      << " vias " << last.vias << " length (cells) " << last.length << '\n';
        }
    }
}
}  // namespace
