// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/wave_longtail_accel.hpp"
#include "kr/zen5_avx512_accel.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <iostream>
#include <numeric>
#include <queue>
#include <random>
#include <stdexcept>

namespace {
using namespace kr::zen5;
using namespace kr::longtail;

TEST_CASE("Stragglers use the largest allowed CCD, with stable ties", "[cq]") {
    const L3 asymmetric[] = {{15, 32}, {240, 96}, {0, 128}};
    const L3 equal[] = {{240, 96}, {15, 96}};
    using Role = CcdWorkloadRole;
    CHECK(affinity(asymmetric, Role::AStarStraggler) == 240);
    CHECK(affinity(asymmetric, Role::CoarseHeuristic) == 240);
    CHECK(affinity(asymmetric, Role::GuiAux) == 15);
    CHECK(affinity(asymmetric, Role::PortfolioBackground) == 15);
    CHECK(affinity(equal, Role::AStarStraggler) == 15);
    CHECK(affinity({}, Role::GuiAux) == 0);
    CHECK(affinity(std::span(equal).first(1), Role::GuiAux) == 240);
    const auto live = probe_l3();
    for (const auto& cache : live) {
        CHECK(cache.mask != 0);
        CHECK(cache.bytes > 0);
        std::cout << "L3 mask=0x" << std::hex << cache.mask << std::dec << " bytes=" << cache.bytes << '\n';
    }
    const auto mask = affinity(live, Role::AStarStraggler);
    if (!live.empty()) {
        const auto largest = std::max_element(live.begin(), live.end(), [](L3 a, L3 b) { return a.bytes < b.bytes; });
        CHECK(std::any_of(live.begin(), live.end(), [&](L3 c) { return c.mask == mask && c.bytes == largest->bytes; }));
    }
}

TEST_CASE("Eight neighbors, copper filtering and Yee steps match the scalar kernels", "[cq]") {
    const auto cpu = features();
    std::cout << "AVX512 F/VL/DQ/BW=" << cpu.f << '/' << cpu.vl << '/' << cpu.dq << '/' << cpu.bw << '\n';
    const auto expected = cpu.available() ? Kernel::Avx512 : Kernel::Scalar;
    std::mt19937 rng(833);
    auto random = [&] { return static_cast<Id>(rng()); };
    auto coord = [&] { return static_cast<int>(random() % 401) - 200; };
    auto sample = [&] { return static_cast<double>(coord()) / 37.0; };
    std::size_t vectors = 0;
    for (unsigned trial = 0; trial < 8192; ++trial) {
        CAPTURE(trial);
        Neighbors n{random(), 117, trial % 11 ? random() % 20000 : UINT32_MAX - 14,
                    static_cast<std::uint8_t>(trial), {}, {}};
        Field a{}, coefficient{}, da{}, db{};
        for (unsigned i = 0; i < 8; ++i) {
            n.penalty[i] = trial % 23 ? random() % 800 : UINT32_MAX;
            n.heuristic[i] = random() % 10000;
            a[i] = sample();
            coefficient[i] = sample();
            da[i] = sample();
            db[i] = sample();
        }
        Keys scalar{}, dispatched{};
        REQUIRE(evaluate(n, scalar, Kernel::Scalar) == Kernel::Scalar);
        REQUIRE(evaluate(n, dispatched) == expected);
        REQUIRE(scalar == dispatched);

        Bucket b{};
        b.active = static_cast<std::uint16_t>(random());
        for (unsigned i = 0; i < 16; ++i) {
            b.left[i] = coord();
            b.bottom[i] = coord();
            b.right[i] = b.left[i] + 80;
            b.top[i] = b.bottom[i] + 60;
            b.index[i] = random();
        }
        const Box q{-50, -40, 50, 40};
        Candidates ref{}, got{};
        REQUIRE(compact(b, q, ref, Kernel::Scalar) == Kernel::Scalar);
        REQUIRE(compact(b, q, got) == expected);
        REQUIRE(got.count == ref.count);
        REQUIRE(std::equal(ref.index.begin(), ref.index.begin() + ref.count, got.index.begin()));

        auto other = a;
        REQUIRE(yee(a, coefficient, da, db, Kernel::Scalar) == Kernel::Scalar);
        REQUIRE(yee(other, coefficient, da, db) == expected);
        REQUIRE(std::bit_cast<Keys>(a) == std::bit_cast<Keys>(other));
        if (expected == Kernel::Avx512) ++vectors;
    }
    std::cout << "AVX512 batches per kernel=" << vectors << '\n';
    Keys keys{};
    evaluate({100, 20, 0, 2, {}, {}}, keys);
    CHECK(keys[0] == ((Cost{10} << 32) | 101));
    CHECK(keys[1] == UINT64_MAX);
    CHECK(keys[7] == ((Cost{14} << 32) | 81));
    CHECK(std::min_element(keys.begin(), keys.end()) - keys.begin() == 6);
    Bucket all{};
    all.active = 0xffff;
    Candidates hits{};
    compact(all, {0, 0, INT32_MAX, INT32_MAX}, hits);
    CHECK(hits.count == 16);
}

TEST_CASE("Large page refusals are local to the slab and retain the first code", "[cq]") {
    CHECK(Slabs(0).stats().total_slabs == 0);
    Slabs live(2 * Slabs::bytes + 1);
    const auto stats = live.stats();
    std::cout << "slabs=" << stats.total_slabs << " large=" << stats.large_page_slabs
              << " fallback=" << stats.ordinary_fallback_slabs << " refusal=" << stats.first_refusal_code << '\n';
    CHECK(stats.total_slabs == 3);
    CHECK(stats.ordinary_fallback_slabs + stats.large_page_slabs == 3);
    CHECK(bool(stats.ordinary_fallback_slabs) == bool(stats.first_refusal_code));
    Slabs limited(3 * Slabs::bytes, [](std::size_t i) { return i == 0 ? 1450UL : i == 1 ? 0UL : 1314UL; });
    CHECK(limited.stats().first_refusal_code == 1450);
    CHECK(limited.stats().ordinary_fallback_slabs >= 2);
    CHECK(limited.stats().ordinary_fallback_slabs + limited.stats().large_page_slabs == 3);
    for (auto* slabs : {&limited, &live}) {
        for (unsigned i = 0; i < 3; ++i) {
            const auto block = (*slabs)[i];
            CHECK(reinterpret_cast<std::uintptr_t>(block.data()) % Slabs::bytes == 0);
            block.front() = std::byte(i);
            block.back() = std::byte(i + 1);
        }
        for (unsigned i = 0; i < 3; ++i) {
            CHECK((*slabs)[i].front() == std::byte(i));
            CHECK((*slabs)[i].back() == std::byte(i + 1));
        }
    }
}

TEST_CASE("Frozen occupancy excludes only exclusive self copper, including word boundaries", "[cq]") {
    std::vector<Occupant> copper;
    for (Id cls = 0; cls < 5; ++cls)
        for (Id cell = 0; cell < 259; ++cell)
            for (Id owner = 0; owner < 9; ++owner)
                if ((cell * 3 + cls + owner * 5) % 13 < 2) copper.push_back({cls, cell, owner});
    copper.insert(copper.end(), {{0, 64, 0}, {0, 64, 0}, {0, 64, 8}});
    const Occupancy snapshot(5, 259, copper);
    CHECK(snapshot.words_per_class() == 5);
    Reads reads;
    for (Id cls = 0; cls < 5; ++cls) {
        for (Id cell = 0; cell < 259; ++cell) {
            for (Id self = 0; self < 10; ++self) {
                const bool expected = std::any_of(copper.begin(), copper.end(), [&](const Occupant& c) {
                    return c.cell == cell && c.net_class == cls && c.owner != self;
                });
                REQUIRE(snapshot.blocked(cls, cell, self, reads) == expected);
            }
        }
    }
    CHECK(reads.hits == 12950);
    CHECK(reads.misses == 0);
    std::cout << "occupancy hits=" << reads.hits << " misses=" << reads.misses << '\n';
    const Net readers[] = {{0, 1, 259, 0}, {1, 1, 259, 0}, {2, 1, 259, 0}, {3, 1, 259, 0}};
    auto scan = [&](const Net& net) {
        Reads counters;
        Route route{net.net_id, {}, 0};
        for (Id cell = 0; cell < 259; ++cell)
            if (!snapshot.blocked(0, cell, net.net_id, counters)) route.path.push_back(cell);
        route.work = counters.hits;
        return route;
    };
    const auto parallel = route_wave(readers, 4, scan);
    CHECK(parallel.committed == route_wave(readers, 1, scan).committed);
    CHECK(parallel.worker_work == std::vector<Cost>{259, 259, 259, 259});
    CHECK_THROWS_AS(snapshot.blocked(5, 0, 0, reads), std::out_of_range);
    CHECK_THROWS_AS(Occupancy(1, 0, {}).blocked(0, 0, 0, reads), std::out_of_range);
    CHECK(reads.misses == 2);
    CHECK_THROWS_AS(Occupancy(5, 258, copper), std::out_of_range);
}

// Independent Dijkstra labels, then walk tight edges in increasing node order.
// No bucket state, parents or meeting decisions are shared with the implementation.
std::vector<Cost> distances(const Graph& graph, Id source) {
    using Entry = std::pair<Cost, Id>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    std::vector<Cost> dist(graph.edges.size(), UINT64_MAX);
    dist[source] = 0;
    queue.emplace(0, source);
    while (!queue.empty()) {
        auto [d, u] = queue.top();
        queue.pop();
        if (d != dist[u]) continue;
        for (auto [v, w] : graph.edges[u]) {
            if (d + w >= dist[v]) continue;
            dist[v] = d + w;
            queue.emplace(d + w, v);
        }
    }
    return dist;
}

std::vector<Id> oracle(const Graph& graph, Id target, const std::vector<Cost>& from_start) {
    const auto from_end = distances(graph, target);
    Id middle = 0;
    for (Id i = 0; i <= target; ++i) {
        if (from_start[i] > from_start[target] || from_end[i] != from_start[target] - from_start[i]) continue;
        if (std::max(from_start[i], from_end[i]) < std::max(from_start[middle], from_end[middle])) middle = i;
    }
    std::vector<Id> path{middle};
    auto walk = [&](const auto& labels) {
        Id u = middle;
        while (labels[u]) {
            Id next = UINT32_MAX;
            for (auto [v, w] : graph.edges[u])
                if (labels[v] < labels[u] && labels[v] + w == labels[u]) next = std::min(next, v);
            REQUIRE(next != UINT32_MAX);
            path.push_back(next);
            u = next;
        }
    };
    walk(from_start);
    std::reverse(path.begin(), path.end());
    walk(from_end);
    return path;
}

Graph maze(Id width, Id height, Id layers, Id seed) {
    Graph g;
    const Id count = width * height * layers;
    g.edges.resize(count);
    std::mt19937 rng(seed);
    auto add_edge = [&](Id a, Id b, Id minimum) {
        const auto cost = minimum + static_cast<Id>(rng() % 4);
        g.edges[a].push_back({b, cost});
        g.edges[b].push_back({a, cost});
    };
    for (Id i = 0; i < count; ++i) {
        const auto x = i % width, y = (i / width) % height, z = i / (width * height);
        g.to_source.push_back(x + y + 5 * z);
        g.to_target.push_back(width - 1 - x + height - 1 - y + 5 * (layers - 1 - z));
        if (x && (!y || rng() % 4)) add_edge(i, i - 1, 1);
        if (y && (x + 1 == width || rng() % 4)) add_edge(i, i - width, 1);
        if (z && ((!x && !y) || rng() % 8 == 0)) add_edge(i, i - width * height, 5);
    }
    return g;
}

TEST_CASE("Two synchronized A* fronts retain canonical optimal routes", "[cq]") {
    Cost forward = 0, backward = 0;
    for (Id seed = 0; seed < 32; ++seed) {
        CAPTURE(seed);
        auto g = maze(23, 17, 1 + seed % 4, seed);
        const Id target = static_cast<Id>(g.edges.size() - 1);
        const auto dist = distances(g, 0);
        const auto path = oracle(g, target, dist);
        const auto single = bidirectional(g, 0, target, UINT64_MAX);
        CHECK_FALSE(single.parallel);
        REQUIRE(single.cost == dist[target]);
        REQUIRE(single.path == path);
        for (auto& edges : g.edges) std::reverse(edges.begin(), edges.end());
        const auto dual = bidirectional(g, 0, target, seed % 2 ? 0 : 10);
        REQUIRE(dual.parallel);
        REQUIRE(dual.cost == dist[target]);
        REQUIRE(dual.path == path);
        REQUIRE(dual.forward == single.forward);
        REQUIRE(dual.backward == single.backward);
        forward += dual.forward;
        backward += dual.backward;
    }
    std::cout << "32 mazes forward=" << forward << " backward=" << backward << '\n';
    Graph tied{{{{2, 1}, {1, 1}}, {{0, 1}, {3, 1}}, {{0, 1}, {3, 1}}, {{1, 1}, {2, 1}}},
               {0, 1, 1, 2}, {2, 1, 1, 0}};
    CHECK(bidirectional(tied, 0, 3, 0).path == std::vector<Id>{0, 1, 3});
    Graph isolated{{{}, {}}, {0, 0}, {0, 0}};
    CHECK(bidirectional(isolated, 0, 1, 0).cost == UINT64_MAX);
    CHECK(bidirectional(isolated, 0, 1).path.empty());
    CHECK(bidirectional(isolated, 0, 0).path == std::vector<Id>{0});
    const Graph large_cost{{{{1, UINT32_MAX}}, {{0, UINT32_MAX}, {2, UINT32_MAX}}, {{1, UINT32_MAX}}},
                           {0, 0, 0}, {0, 0, 0}};
    CHECK(bidirectional(large_cost, 0, 2, 0).cost == 2ULL * UINT32_MAX);
    CHECK_THROWS_AS(bidirectional(isolated, 0, 2), std::invalid_argument);
    tied.to_target[0] = 3;
    CHECK_THROWS_AS(bidirectional(tied, 0, 3), std::invalid_argument);
    tied.edges[0][0].cost = 0;
    CHECK_THROWS_AS(bidirectional(tied, 0, 3), std::invalid_argument);
}

Graph chain(Id count) {
    Graph g;
    g.edges.resize(count);
    g.to_source.resize(count);
    g.to_target.resize(count);
    for (Id i = 1; i < count; ++i) {
        g.edges[i - 1].push_back({i, 1});
        g.edges[i].push_back({i - 1, 1});
    }
    return g;
}

TEST_CASE("Long searches switch to two workers at the default expansion threshold", "[cq]") {
    const auto g = chain(50010);
    const auto long_net = bidirectional(g, 0, 50009);
    CHECK(long_net.parallel);
    CHECK(long_net.path == bidirectional(g, 0, 50009, UINT64_MAX).path);
    CHECK(long_net.path.size() == 50010);
    CHECK(long_net.cost == distances(g, 0).back());
    CHECK(long_net.forward + long_net.backward == 50010);
}

TEST_CASE("LPT starts the long net first and commits byte-identical paths in net order", "[cq]") {
    const auto light = chain(9);
    const auto heavy = chain(599);
    std::vector<Net> nets{{240, 2, 250, 100}};
    for (Id i = 240; i; --i) nets.push_back({i - 1, 2, 4, 2});
    const auto route = [&](const Net& net) {
        const auto& g = net.net_id == 240 ? heavy : light;
        auto s = bidirectional(g, 0, static_cast<Id>(g.edges.size() - 1));
        return Route{net.net_id, std::move(s.path), s.forward + s.backward};
    };
    const auto reference = route_wave(nets, 1, route, Order::Canonical);
    CHECK(reference.worker_work == std::vector<Cost>{3000});
    for (unsigned w : {1, 4, 8, 16}) {
        const auto canonical = route_wave(nets, w, route, Order::Canonical);
        const auto lpt = route_wave(nets, w, route);
        REQUIRE(lpt.committed == reference.committed);
        for (const auto& committed : lpt.committed) {
            const auto& expected = reference.committed.at(committed.net_id);
            REQUIRE(std::memcmp(committed.path.data(), expected.path.data(), expected.path.size() * sizeof(Id)) == 0);
        }
        REQUIRE(lpt.dispatch.front() == 240);
        for (Id i = 0; i < 240; ++i) REQUIRE(lpt.dispatch[i + 1] == i);
        for (Id i = 0; i <= 240; ++i) REQUIRE(lpt.committed[i].net_id == i);
        CHECK(std::accumulate(lpt.worker_work.begin(), lpt.worker_work.end(), Cost{}) == 3000);
        const double before = canonical.mean_worker_utilization(), after = lpt.mean_worker_utilization();
        std::cout << "workers=" << w << " work=3000 canonical=" << before << " LPT=" << after << '\n';
        if (w > 1) CHECK(after >= before * 1.2);
    }
    CHECK(route_wave({}, 4, route).mean_worker_utilization() == 0);
    CHECK(Wave{}.mean_worker_utilization() == 0);
    CHECK_THROWS_AS(route_wave(nets, 0, route), std::invalid_argument);
    CHECK_THROWS_AS(route_wave(nets, 1, [](Net) { return Route{}; }), std::logic_error);
    CHECK_THROWS_AS(route_wave(nets, 1, [](Net n) { return Route{n.net_id, {}, UINT64_MAX}; }), std::overflow_error);
    const Net huge[] = {{1, UINT32_MAX, UINT32_MAX, UINT32_MAX}, {2, UINT32_MAX, 2, 0}};
    CHECK_THROWS_AS(route_wave(huge, 1, route), std::overflow_error);
    nets.push_back(nets.front());
    CHECK_THROWS_AS(route_wave(nets, 1, route), std::invalid_argument);
}

}  // namespace
