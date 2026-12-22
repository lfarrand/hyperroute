// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The A* open lists and the division-free decode (plan item 8): exactly the order and the
// quotients of the code they replace.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

#include "astar_heap.hpp"

using namespace kr::detail;

namespace {
// The order the router used before: smaller f, then smaller node.
struct Ref {
    float f;
    int node;
    bool operator<(const Ref& o) const { return f > o.f || (f == o.f && node > o.node); }
};
}  // namespace

TEST_CASE("heap keys order as (f, node) and round-trip", "[heap]") {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> fd(0.0f, 5000.0f);
    std::uniform_int_distribution<int> nd(0, 60'000'000);
    std::vector<Ref> v;
    for (int i = 0; i < 20000; ++i) v.push_back({i % 7 == 0 ? std::floor(fd(rng)) : fd(rng), nd(rng)});
    v.push_back({0.0f, 5});
    v.push_back({-0.0f, 4});
    v.push_back({1e30f, 0});
    for (const auto& a : v) {
        CHECK(heap_f(heap_key(a.f, a.node)) == a.f);
        CHECK(heap_node(heap_key(a.f, a.node)) == a.node);
    }
    for (std::size_t i = 0; i + 1 < v.size(); ++i) {
        const Ref &a = v[i], &b = v[i + 1];
        const bool before = a.f < b.f || (a.f == b.f && a.node < b.node);
        CHECK(before == (heap_key(a.f, a.node) < heap_key(b.f, b.node)));
    }
    CHECK(heap_key(-0.0f, 3) == heap_key(0.0f, 3));
    CHECK(heap_key(-1.0f, 3) < heap_key(0.0f, 3));
}

namespace {
// Pushes and pops as A* does them: mostly at or above the last pop, sometimes below it (by
// rounding), often equal f, sometimes the same key twice.
template <class Heap>
std::vector<uint64_t> run(Heap& h, unsigned seed, bool monotone) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> step(0.0f, 3.0f);
    std::uniform_int_distribution<int> node(0, 2'000'000), coin(0, 99);
    std::vector<uint64_t> out;
    h.clear();
    float last = 0;
    for (int round = 0; round < 3; ++round) {
        h.clear();
        last = 0;
        for (int i = 0; i < 30; ++i) h.push(heap_key(step(rng), node(rng)));
        for (int it = 0; it < 40000 && !h.empty(); ++it) {
            const uint64_t k = h.pop();
            out.push_back(k);
            last = heap_f(k);
            const int pushes = coin(rng) < 50 ? 2 : coin(rng) < 50 ? 0 : 1;
            for (int p = 0; p < pushes; ++p) {
                float f = last + (coin(rng) < 30 ? 0.0f : std::floor(step(rng) * 4) / 4);
                if (!monotone && coin(rng) < 3) f = std::nextafter(last, 0.0f);  // a rounding step back
                const int n = coin(rng) < 5 ? heap_node(k) : node(rng);
                h.push(heap_key(f, n));
                if (coin(rng) < 2) h.push(heap_key(f, n));  // the same key twice
            }
        }
    }
    return out;
}
std::vector<uint64_t> reference(unsigned seed, bool monotone) {
    // The same sequence through std::push_heap/pop_heap on the old item type.
    struct Std {
        std::vector<Ref> v;
        void clear() { v.clear(); }
        bool empty() const { return v.empty(); }
        void push(uint64_t k) {
            v.push_back({heap_f(k), heap_node(k)});
            std::push_heap(v.begin(), v.end());
        }
        uint64_t pop() {
            std::pop_heap(v.begin(), v.end());
            Ref r = v.back();
            v.pop_back();
            return heap_key(r.f, r.node);
        }
    } h;
    return run(h, seed, monotone);
}
}  // namespace

TEST_CASE("the quad and radix heaps pop exactly what std::priority order pops", "[heap]") {
    for (unsigned seed : {1u, 2u, 3u, 99u})
        for (bool monotone : {true, false}) {
            const auto want = reference(seed, monotone);
            QuadHeap q;
            RadixHeap r;
            CHECK(run(q, seed, monotone) == want);
            CHECK(run(r, seed, monotone) == want);
        }
    RadixHeap r;
    r.push(heap_key(2.0f, 1));
    CHECK(r.size() == 1);
    CHECK(r.pop() == heap_key(2.0f, 1));
    CHECK(r.empty());
    r.push(heap_key(3.0f, 1));
    r.push(heap_key(1.0f, 9));  // below the last pop (2.0): the side heap
    r.push(heap_key(1.0f, 2));
    CHECK(r.pop() == heap_key(1.0f, 2));
    CHECK(r.pop() == heap_key(1.0f, 9));
    CHECK(r.pop() == heap_key(3.0f, 1));
    r.clear();
    CHECK(r.empty());
    // Edge cases for the O(1) non-empty bitmask: key 0, duplicate minimums, highest bit (63), clear()
    r.push(0);
    r.push(0);
    r.push(std::numeric_limits<uint64_t>::max());
    r.push(1);
    r.push(1);
    CHECK(r.pop() == 0);
    CHECK(r.pop() == 0);
    CHECK(r.pop() == 1);
    CHECK(r.pop() == 1);
    CHECK(r.pop() == std::numeric_limits<uint64_t>::max());
    CHECK(r.empty());
    r.push(42);
    r.push(std::numeric_limits<uint64_t>::max());
    r.clear();
    CHECK(r.empty());
    r.push(7);
    CHECK(r.pop() == 7);
    CHECK(r.empty());
}

TEST_CASE("FastDiv divides exactly", "[heap]") {
    std::mt19937 rng(3);
    std::uniform_int_distribution<uint32_t> any;
    for (uint32_t d : {1u, 2u, 3u, 7u, 10u, 641u, 687u, 733u, 2048u, 4095u, 65535u, 1000003u, 0x7FFFFFFFu, 0xFFFFFFFFu}) {
        FastDiv f(d);
        CHECK(f.divisor() == d);
        for (uint32_t n : {0u, 1u, d - 1, d, d + 1, 2 * d - 1, 0xFFFFFFFEu, 0xFFFFFFFFu}) CHECK(f.div(n) == n / d);
        for (int i = 0; i < 20000; ++i) {
            const uint32_t n = any(rng);
            CHECK(f.div(n) == n / d);
        }
        for (uint32_t n = 0; n < 200000; ++n) REQUIRE(f.div(n) == n / d);
    }
}

TEST_CASE("refilling a two-key radix bucket preserves duplicates and accepts intervening lower keys", "[heap]") {
    using kr::detail::RadixHeap;
    for (const bool duplicate : {false, true}) {
        RadixHeap heap;
        const uint64_t high = uint64_t{1} << 63;
        const uint64_t second = duplicate ? high : high + 7;
        heap.push(second);
        heap.push(high);
        CHECK(heap.pop() == high);
        heap.push(high - 1);
        CHECK(heap.pop() == high - 1);
        CHECK(heap.pop() == second);
        CHECK(heap.empty());
    }
}
