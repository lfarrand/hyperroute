// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <tuple>
#include <vector>

#include "kr/learned_potential.hpp"
#include "search_contract.hpp"

namespace {
using namespace kr;
using namespace kr::detail;

TEST_CASE("A failed proof rejects the whole potential before search", "[learned_potential]") {
    uint64_t price = 999;
    CHECK(reduced_cost(127, 128, 0, price) == PotentialFailure::Negative);
    CHECK(price == 999);  // No edge clipping.
    CHECK(reduced_cost(128, 128, 0, price) == PotentialFailure::None);
    CHECK(price == 0);
    CHECK(reduced_cost(kNoCost - 1, 0, kNoCost - 1, price) == PotentialFailure::None);
    CHECK(price == 2ULL * (kNoCost - 1));
    CHECK(reduced_cost(kNoCost, 0, 0, price) == PotentialFailure::Overflow);
    CHECK(reduced_cost(1, kNoCost, 0, price) == PotentialFailure::Overflow);
    CHECK(reduced_cost(1, 0, kNoCost, price) == PotentialFailure::Overflow);
    CHECK(check_endpoint(3, 3) == PotentialFailure::None);
    CHECK(check_endpoint(3, 2) == PotentialFailure::Endpoints);
    CHECK(check_endpoint(0, kNoCost) == PotentialFailure::Overflow);

    PotentialCounts c;
    const std::array goals{0, 3};
    const LearnedPotential inconsistent(2, 2, goals, 128, 180, true, c);
    CHECK_FALSE(inconsistent.active());
    CHECK(inconsistent.bound(1, 0, 17) == 17);
    CHECK_FALSE(LearnedPotential(2, 2, goals, 127, 181, true, c).active());
    CHECK_FALSE(LearnedPotential(2, 2, goals, kNoCost, 181, true, c).active());
    CHECK_FALSE(LearnedPotential(std::numeric_limits<int>::max(), 2, goals, 128, 181, true, c).active());
    CHECK_FALSE(LearnedPotential(2, 2, {}, 128, 181, true, c).active());
    CHECK_FALSE(LearnedPotential(2, 2, std::array{-1}, 128, 181, true, c).active());
    CHECK(c.negative == 2);
    CHECK(c.overflow == 2);
    CHECK(c.endpoints == 1);
    CHECK(c.unproved == 1);
    CHECK(c.evaluations == 0);
}

TEST_CASE("Every local step and every goal respects the frozen correction", "[learned_potential]") {
    PotentialCounts c;
    const std::array goals{0, 8, 41, 81 + 80};
    const LearnedPotential model(9, 9, goals, 128, 181, true, c);
    REQUIRE(model.active());
    for (int g : goals) CHECK(model.bound(g % 9, g / 9 % 9, 0) == 0);
    CHECK(model.bound(0, 8, 0) > 0);
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 9; ++x)
            for (int j = std::max(0, y - 1); j <= std::min(8, y + 1); ++j)
                for (int i = std::max(0, x - 1); i <= std::min(8, x + 1); ++i) {
                    const uint32_t step = i == x && j == y ? 1 : i == x || j == y ? 128 : 181;
                    uint64_t price;
                    REQUIRE(reduced_cost(step, model.bound(x, y, 0), model.bound(i, j, 0), price) == PotentialFailure::None);
                }
    CHECK(c.stronger > 0);
    CHECK(c.evaluations > c.stronger);
}

// All 12 directed arcs of the unit square. An arc can be present or absent.
using Graph = std::array<std::array<uint32_t, 4>, 4>;
struct Path {
    uint32_t cost = kNoCost;
    std::vector<int> reversed;
    bool operator==(const Path&) const = default;
};

// Independent oracle. Compare complete reversed paths for the item 207 index rule.
Path exhaustive(const Graph& graph, unsigned goals, int start) {
    Path best;
    std::vector<int> path;
    auto visit = [&](auto&& self, int u, uint32_t cost) -> void {
        path.push_back(u);
        if (goals & (1u << u)) {
            Path candidate{cost, {path.rbegin(), path.rend()}};
            if (std::tie(cost, candidate.reversed) < std::tie(best.cost, best.reversed)) best = candidate;
        } else {
            for (int v = 0; v < 4; ++v)
                if (graph[u][v] && std::find(path.begin(), path.end(), v) == path.end())
                    self(self, v, cost + graph[u][v]);
        }
        path.pop_back();
    };
    visit(visit, start, 0);
    return best;
}

// A four-entry open list with the contract's (bound, g, index) order.
Path search(const Graph& graph, unsigned goals, int start, const LearnedPotential& model) {
    std::array<uint32_t, 4> g{kNoCost, kNoCost, kNoCost, kNoCost};
    std::array<int, 4> parent{-1, -1, -1, -1};
    std::array<bool, 4> done{};
    g[start] = 0;
    for (;;) {
        int u = -1;
        std::tuple<uint32_t, uint32_t, int> best{kNoCost, kNoCost, 4};
        for (int i = 0; i < 4; ++i) {
            if (done[i] || g[i] == kNoCost) continue;
            const auto key = std::tuple{add_cost(g[i], model.bound(i % 2, i / 2, 0)), g[i], i};
            if (key < best) {
                best = key;
                u = i;
            }
        }
        if (u < 0) return {};
        if (goals & (1u << u)) {
            Path result{g[u], {}};
            for (; u >= 0; u = parent[u]) result.reversed.push_back(u);
            return result;
        }
        done[u] = true;
        for (int v = 0; v < 4; ++v) {
            if (!graph[u][v]) continue;
            const auto next = add_cost(g[u], graph[u][v]);
            if (next < g[v] || (next == g[v] && tie_wins(SearchContract::Index, u, false, parent[v], false))) {
                parent[v] = u;
                g[v] = next;
            }
        }
    }
}

TEST_CASE("All directed unit squares preserve exact cost and path bytes", "[learned_potential]") {
    PotentialCounts c;
    for (unsigned mask = 1; mask < 16; ++mask) {
        std::vector<int> goals;
        for (int i = 0; i < 4; ++i)
            if (mask & (1u << i)) goals.push_back(i);
        const LearnedPotential model(2, 2, goals, 128, 181, true, c);
        const LearnedPotential rejected(2, 2, goals, 127, 181, true, c);
        REQUIRE(model.active());
        REQUIRE_FALSE(rejected.active());
        for (unsigned edges = 0; edges < 4096; ++edges) {
            Graph graph{};
            unsigned bit = 1;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) {
                    if (i == j) continue;
                    if (edges & bit) graph[i][j] = (i ^ j) == 3 ? 181 : 128;
                    bit <<= 1;
                }
            for (int start = 0; start < 4; ++start) {
                const auto expected = exhaustive(graph, mask, start);
                if (search(graph, mask, start, {}) != expected || search(graph, mask, start, model) != expected ||
                    search(graph, mask, start, rejected) != expected) {
                    CAPTURE(mask, edges, start);
                    FAIL("The cost or the canonical path differs");
                }
            }
        }
    }
    CHECK(c.verified == 15);
    CHECK(c.negative == 15);
}

}  // namespace
