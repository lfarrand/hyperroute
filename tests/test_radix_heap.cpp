// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Step S3 replay and invariant tests for the base-16 inline-minimum RadixHeap:
// replays identical key streams against std::priority_queue and against the pre-S3 base-2
// RadixHeap algorithm, asserting 100% identical full pop order and reduced refill work.
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <random>
#include <vector>

#include "astar_heap.hpp"

namespace {

using kr::detail::heap_f;
using kr::detail::heap_key;
using kr::detail::heap_node;
using kr::detail::QuadHeap;
using kr::detail::RadixHeap;
using kr::detail::RadixHeapStats;
using kr::detail::RadixHeapT;

// Exact pre-S3 base-2 RadixHeap algorithm with operation counters for replay comparison.
class BaselineRadixHeap {
public:
    RadixHeapStats stats{};

    void clear() {
        ++stats.clears;
        buckets_[0].clear();
        while (non_empty_ != 0) {
            const unsigned bit = static_cast<unsigned>(std::countr_zero(non_empty_));
            buckets_[bit + 1].clear();
            non_empty_ &= non_empty_ - 1;
            ++stats.clear_buckets_visited;
        }
        low_.clear();
        last_ = 0;
        size_ = 0;
    }
    bool empty() const { return size_ == 0; }
    std::size_t size() const { return size_; }

    void push(uint64_t k) {
        ++size_;
        ++stats.pushes;
        if (k < last_) {
            ++stats.low_pushes;
            low_.push(k);
        } else if (k == last_) {
            ++stats.eq_pushes;
            buckets_[0].push_back(k);
            ++stats.extra_push_backs;
        } else {
            const unsigned b = 64u - static_cast<unsigned>(std::countl_zero(k ^ last_));
            buckets_[b].push_back(k);
            ++stats.extra_push_backs;
            non_empty_ |= uint64_t{1} << (b - 1);
        }
    }

    uint64_t pop() {
        --size_;
        ++stats.pops;
        if (!low_.empty()) {
            ++stats.low_pops;
            return low_.pop();
        }
        if (!buckets_[0].empty()) {
            ++stats.b0_pops;
            const uint64_t k = buckets_[0].back();
            buckets_[0].pop_back();
            return k;
        }
        const unsigned bit = static_cast<unsigned>(std::countr_zero(non_empty_));
        non_empty_ &= non_empty_ - 1;
        std::vector<uint64_t>& from = buckets_[bit + 1];
        if (from.size() == 1) {
            ++stats.single_refills;
            const uint64_t k = from[0];
            from.clear();
            last_ = k;
            return k;
        }
        ++stats.multi_refills;
        if (from.size() == 2) ++stats.two_refills;
        stats.min_scan_cmps += from.size() - 1;
        stats.keys_moved += from.size() - 1;
        uint64_t m = from[0];
        for (std::size_t idx = 1; idx < from.size(); ++idx) {
            const uint64_t k = from[idx];
            if (k < m) m = k;
        }
        last_ = m;
        bool skipped = false;
        for (uint64_t k : from) {
            if (k == m) {
                if (!skipped) {
                    skipped = true;
                    continue;
                }
                ++stats.keys_moved_b0;
                buckets_[0].push_back(k);
                ++stats.extra_push_backs;
            } else {
                ++stats.keys_moved_pos;
                const unsigned b = 64u - static_cast<unsigned>(std::countl_zero(k ^ m));
                buckets_[b].push_back(k);
                ++stats.extra_push_backs;
                non_empty_ |= uint64_t{1} << (b - 1);
            }
        }
        from.clear();
        return m;
    }

private:
    std::vector<uint64_t> buckets_[65];
    QuadHeap low_;
    uint64_t non_empty_ = 0;
    uint64_t last_ = 0;
    std::size_t size_ = 0;
};

struct Op {
    enum Kind : uint8_t { Push, Pop, Clear };
    Kind kind;
    uint64_t key;
};

struct ReplayOutcome {
    std::vector<uint64_t> popped;
    RadixHeapStats base_stats;
    RadixHeapStats opt_stats;
};

ReplayOutcome replay_and_verify(const std::vector<Op>& ops) {
    std::priority_queue<uint64_t, std::vector<uint64_t>, std::greater<uint64_t>> pq;
    BaselineRadixHeap base;
    RadixHeapT<true> opt;
    RadixHeap prod;

    ReplayOutcome out;
    out.popped.reserve(ops.size());

    for (const Op& op : ops) {
        if (op.kind == Op::Push) {
            pq.push(op.key);
            base.push(op.key);
            opt.push(op.key);
            prod.push(op.key);
        } else if (op.kind == Op::Pop) {
            REQUIRE(!pq.empty());
            const uint64_t ref = pq.top();
            pq.pop();
            const uint64_t b = base.pop();
            const uint64_t o = opt.pop();
            const uint64_t p = prod.pop();
            REQUIRE(b == ref);
            REQUIRE(o == ref);
            REQUIRE(p == ref);
            out.popped.push_back(o);
        } else {
            while (!pq.empty()) pq.pop();
            base.clear();
            opt.clear();
            prod.clear();
        }
        REQUIRE(base.size() == pq.size());
        REQUIRE(opt.size() == pq.size());
        REQUIRE(prod.size() == pq.size());
        REQUIRE(opt.empty() == pq.empty());
        REQUIRE(prod.empty() == pq.empty());
    }

    while (!pq.empty()) {
        const uint64_t ref = pq.top();
        pq.pop();
        const uint64_t b = base.pop();
        const uint64_t o = opt.pop();
        const uint64_t p = prod.pop();
        REQUIRE(b == ref);
        REQUIRE(o == ref);
        REQUIRE(p == ref);
        out.popped.push_back(o);
    }
    REQUIRE(base.empty());
    REQUIRE(opt.empty());
    REQUIRE(prod.empty());

    out.base_stats = base.stats;
    out.opt_stats = opt.stats();
    return out;
}

// Run a real 3D A* grid search (octile heuristic, bend penalty, via cost, congestion) and record
// the exact open-list (push/pop) stream so replay tests exercise genuine router key distributions.
std::vector<Op> capture_astar_grid_trace(int nx, int ny, int nl, float astar_weight, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> pct(0, 99);
    const int ncells = nx * ny;
    const int total = nl * ncells;
    std::vector<float> extra_cost(static_cast<std::size_t>(total), 0.0f);
    std::vector<uint8_t> blocked(static_cast<std::size_t>(total), 0);
    for (int i = 0; i < total; ++i) {
        if (pct(rng) < 18) blocked[static_cast<std::size_t>(i)] = 1;
        else if (pct(rng) < 25) extra_cost[static_cast<std::size_t>(i)] = 0.5f + 0.25f * static_cast<float>(pct(rng) % 12);
    }
    const int sx = 2, sy = 2, gx = nx - 3, gy = ny - 3;
    const int start = sy * nx + sx;
    const int goal = (nl - 1) * ncells + gy * nx + gx;
    blocked[static_cast<std::size_t>(start)] = 0;
    blocked[static_cast<std::size_t>(goal)] = 0;

    auto octile = [&](int x, int y) {
        const int dx = std::abs(x - gx);
        const int dy = std::abs(y - gy);
        const float mn = static_cast<float>(dx < dy ? dx : dy);
        const float mx = static_cast<float>(dx < dy ? dy : dx);
        return (mx - mn + mn * 1.41421356237f) * astar_weight;
    };

    std::vector<float> best_g(static_cast<std::size_t>(total), std::numeric_limits<float>::infinity());
    std::vector<Op> ops;
    RadixHeap drive;
    best_g[static_cast<std::size_t>(start)] = 0.0f;
    const uint64_t k0 = heap_key(octile(sx, sy), start);
    drive.push(k0);
    ops.push_back({Op::Push, k0});

    static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    static constexpr float kStep[8] = {1.0f, 1.41421356f, 1.0f, 1.41421356f, 1.0f, 1.41421356f, 1.0f, 1.41421356f};

    int pops = 0;
    while (!drive.empty() && pops < 15000) {
        const uint64_t cur = drive.pop();
        ops.push_back({Op::Pop, cur});
        ++pops;
        const int node = heap_node(cur);
        if (node == goal) break;
        const int l = node / ncells;
        const int rem = node % ncells;
        const int y = rem / nx;
        const int x = rem % nx;
        const float g = best_g[static_cast<std::size_t>(node)];
        for (int dir = 0; dir < 8; ++dir) {
            const int nx2 = x + kDx[dir];
            const int ny2 = y + kDy[dir];
            if (nx2 < 0 || nx2 >= nx || ny2 < 0 || ny2 >= ny) continue;
            const int nb = l * ncells + ny2 * nx + nx2;
            if (blocked[static_cast<std::size_t>(nb)]) continue;
            const float ng = g + kStep[dir] + extra_cost[static_cast<std::size_t>(nb)];
            if (ng + 1e-4f < best_g[static_cast<std::size_t>(nb)]) {
                best_g[static_cast<std::size_t>(nb)] = ng;
                const uint64_t nk = heap_key(ng + octile(nx2, ny2), nb);
                drive.push(nk);
                ops.push_back({Op::Push, nk});
            }
        }
        for (int dl = 0; dl < nl; ++dl) {
            if (dl == l) continue;
            const int nb = dl * ncells + y * nx + x;
            if (blocked[static_cast<std::size_t>(nb)]) continue;
            const float ng = g + 6.0f + extra_cost[static_cast<std::size_t>(nb)];
            if (ng + 1e-4f < best_g[static_cast<std::size_t>(nb)]) {
                best_g[static_cast<std::size_t>(nb)] = ng;
                const uint64_t nk = heap_key(ng + octile(x, y), nb);
                drive.push(nk);
                ops.push_back({Op::Push, nk});
            }
        }
    }
    return ops;
}

}  // namespace

TEST_CASE("RadixHeap production instantiation carries zero stats overhead", "[heap][s3]") {
    static_assert(sizeof(RadixHeap) < sizeof(RadixHeapT<true>));
    RadixHeap a;
    a.push(heap_key(5.0f, 10));
    a.push(heap_key(2.0f, 3));
    RadixHeap b = a;  // copyable
    RadixHeap c = std::move(a);  // movable
    CHECK(b.size() == 2);
    CHECK(c.size() == 2);
    CHECK(b.pop() == heap_key(2.0f, 3));
    CHECK(b.pop() == heap_key(5.0f, 10));
    CHECK(c.pop() == heap_key(2.0f, 3));
    CHECK(c.pop() == heap_key(5.0f, 10));
    CHECK(b.empty());
    CHECK(c.empty());
}

TEST_CASE("RadixHeap boundary uint64_t, uint32_t node, float, and nibble-carry keys", "[heap][s3]") {
    std::vector<Op> ops;
    const float floats[] = {
        -std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::max(),
        -100.5f,
        -1.0f,
        -std::numeric_limits<float>::min(),
        -std::numeric_limits<float>::denorm_min(),
        -0.0f,
        +0.0f,
        std::numeric_limits<float>::denorm_min(),
        std::numeric_limits<float>::min(),
        1.0f,
        1.0f + 1e-6f,
        100.5f,
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::infinity(),
    };
    const int nodes[] = {0, 1, 14, 15, 16, 255, 256, 65535, 0x7FFFFFFF, -1};
    for (float f : floats)
        for (int n : nodes) ops.push_back({Op::Push, heap_key(f, n)});

    // Raw 64-bit boundary and nibble-carry keys.
    const uint64_t raw[] = {
        0ULL,
        0ULL,
        1ULL,
        14ULL,
        15ULL,
        16ULL,
        17ULL,
        31ULL,
        32ULL,
        0xFEULL,
        0xFFULL,
        0x100ULL,
        0x0FFFULL,
        0x1000ULL,
        (uint64_t{1} << 31) - 1,
        uint64_t{1} << 31,
        (uint64_t{1} << 32) - 1,
        uint64_t{1} << 32,
        (uint64_t{1} << 60) - 1,
        uint64_t{1} << 60,
        (uint64_t{1} << 63) - 1,
        uint64_t{1} << 63,
        std::numeric_limits<uint64_t>::max() - 1,
        std::numeric_limits<uint64_t>::max(),
        std::numeric_limits<uint64_t>::max(),
    };
    for (uint64_t k : raw) ops.push_back({Op::Push, k});
    // Pop half, push keys below last_ (low-heap falls), then drain.
    for (int i = 0; i < 60; ++i) ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Push, 0ULL});
    ops.push_back({Op::Push, 15ULL});
    ops.push_back({Op::Push, 16ULL});
    ops.push_back({Op::Push, heap_key(-1.0f, 0)});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Clear, 0});
    // Reuse after clear with high-bit keys and intervening low key.
    const uint64_t hi = std::numeric_limits<uint64_t>::max();
    ops.push_back({Op::Push, hi});
    ops.push_back({Op::Push, hi});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Push, hi - 1});
    ops.push_back({Op::Push, hi - 16});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Pop, 0});

    const ReplayOutcome r = replay_and_verify(ops);
    CHECK(r.opt_stats.min_scan_cmps == 0);
    CHECK(r.opt_stats.low_pushes == r.base_stats.low_pushes);
    CHECK(r.opt_stats.low_pops == r.base_stats.low_pops);
}

TEST_CASE("RadixHeap heavy equal-key streams settle chunk-0 and b0_count_ without moving keys", "[heap][s3]") {
    std::vector<Op> ops;
    // Equal keys at 0, chunk-0 (0x105 repeated), mid-range (0x1234500 repeated), and max.
    for (int i = 0; i < 20; ++i) ops.push_back({Op::Push, 0ULL});
    for (int i = 0; i < 5; ++i) ops.push_back({Op::Pop, 0});
    for (int i = 0; i < 25; ++i) ops.push_back({Op::Push, 0x0000000000000007ULL});
    for (int i = 0; i < 25; ++i) ops.push_back({Op::Push, 0x000000000000000FULL});
    for (int i = 0; i < 30; ++i) ops.push_back({Op::Push, heap_key(12.5f, 42)});
    for (int i = 0; i < 30; ++i) ops.push_back({Op::Push, heap_key(12.5f, 43)});
    // Interleave pops and low-heap falls while duplicates are live in b0_count_.
    for (int i = 0; i < 45; ++i) ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Push, 0x0000000000000003ULL});  // below last_
    ops.push_back({Op::Push, 0x0000000000000007ULL});  // equal to last_
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Pop, 0});
    // Exact 2-entry bucket with equal keys (n == 1 fast path, k == m) and distinct keys (k > m).
    ops.push_back({Op::Clear, 0});
    ops.push_back({Op::Push, 0x1000ULL});
    ops.push_back({Op::Push, 0x1000ULL});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Push, 0x2000ULL});
    ops.push_back({Op::Push, 0x2050ULL});
    ops.push_back({Op::Pop, 0});
    ops.push_back({Op::Pop, 0});
    // Multi-entry bucket (n >= 2) containing duplicate minimum keys alongside distinct keys.
    ops.push_back({Op::Clear, 0});
    ops.push_back({Op::Push, 0x3000ULL});
    ops.push_back({Op::Push, 0x3000ULL});
    ops.push_back({Op::Push, 0x3000ULL});
    ops.push_back({Op::Push, 0x3040ULL});
    ops.push_back({Op::Push, 0x3010ULL});
    ops.push_back({Op::Push, 0x3080ULL});
    for (int i = 0; i < 6; ++i) ops.push_back({Op::Pop, 0});

    const ReplayOutcome r = replay_and_verify(ops);
    CHECK(r.opt_stats.min_scan_cmps == 0);
    CHECK(r.opt_stats.c0_dup_refills > 0);
    CHECK(r.opt_stats.b0_pops > 0);
    CHECK(r.opt_stats.keys_moved_b0 > 0);
    CHECK(r.opt_stats.keys_moved < r.base_stats.keys_moved);

    RadixHeapT<true> h;
    h.push(10);
    CHECK(h.pop() == 10);
    CHECK(h.stats().pushes == 1);
    h.reset_stats();
    CHECK(h.stats().pushes == 0);
}

TEST_CASE("RadixHeap large-bucket refill and random non-monotone streams match std::priority_queue", "[heap][s3]") {
    for (unsigned seed : {11u, 29u, 73u}) {
        std::mt19937_64 rng(seed);
        std::vector<Op> ops;
        // Large batch push into high buckets to force 4096-entry refills.
        for (int i = 0; i < 4096; ++i) {
            const float f = 10.0f + static_cast<float>(rng() % 500) * 0.125f;
            const int node = static_cast<int>(rng() % 1'000'000);
            ops.push_back({Op::Push, heap_key(f, node)});
        }
        for (int i = 0; i < 2000; ++i) {
            ops.push_back({Op::Pop, 0});
            if ((rng() & 3u) == 0) {
                const float f = static_cast<float>(rng() % 600) * 0.125f;  // includes keys < last_
                const int node = static_cast<int>(rng() % 1'000'000);
                ops.push_back({Op::Push, heap_key(f, node)});
            }
        }
        ops.push_back({Op::Clear, 0});
        // Fully uniform 64-bit random non-monotone stream (exercises low_ heavily across all chunks).
        std::size_t live = 0;
        for (int i = 0; i < 8000; ++i) {
            if (live == 0 || (rng() % 100) < 55) {
                ops.push_back({Op::Push, rng()});
                ++live;
            } else {
                ops.push_back({Op::Pop, 0});
                --live;
            }
        }
        const ReplayOutcome r = replay_and_verify(ops);
        CHECK(r.opt_stats.min_scan_cmps == 0);
        CHECK(r.base_stats.min_scan_cmps > 0);
        CHECK(r.opt_stats.keys_moved < r.base_stats.keys_moved);
        CHECK(r.opt_stats.extra_push_backs < r.base_stats.extra_push_backs);
        CHECK(r.opt_stats.low_pushes == r.base_stats.low_pushes);
        CHECK(r.opt_stats.low_pops == r.base_stats.low_pops);
    }
}

TEST_CASE("RadixHeap cuts multi-entry refills, keys moved, and min-scan on real A* search traces", "[heap][s3]") {
    // Test both admissible (w = 1.0, rare rounding low-heap falls) and weighted (w = 1.25,
    // frequent low-heap falls) 3D A* traces.
    for (float weight : {1.0f, 1.25f}) {
        const std::vector<Op> trace = capture_astar_grid_trace(96, 96, 4, weight, weight > 1.0f ? 42u : 17u);
        REQUIRE(trace.size() > 2000);
        const ReplayOutcome r = replay_and_verify(trace);
        INFO("weight=" << weight << " base_multi=" << r.base_stats.multi_refills
                       << " opt_multi=" << r.opt_stats.multi_refills
                       << " base_moved=" << r.base_stats.keys_moved
                       << " opt_moved=" << r.opt_stats.keys_moved
                       << " base_pb=" << r.base_stats.extra_push_backs
                       << " opt_pb=" << r.opt_stats.extra_push_backs
                       << " low_pushes=" << r.opt_stats.low_pushes);
        CHECK(r.opt_stats.min_scan_cmps == 0);
        CHECK(r.base_stats.min_scan_cmps == r.base_stats.keys_moved);
        CHECK(r.opt_stats.low_pushes == r.base_stats.low_pushes);
        CHECK(r.opt_stats.low_pops == r.base_stats.low_pops);
        if (weight > 1.0f) CHECK(r.opt_stats.low_pushes > 0);
        // Base-16 + inline min cuts multi-entry refills, keys moved, and vector push_backs substantially.
        CHECK(r.opt_stats.multi_refills * 100 < r.base_stats.multi_refills * 85);
        CHECK(r.opt_stats.keys_moved * 100 < r.base_stats.keys_moved * 70);
        CHECK(r.opt_stats.extra_push_backs * 100 < r.base_stats.extra_push_backs * 60);
        CHECK(r.opt_stats.single_refills > r.base_stats.single_refills);
    }
}
