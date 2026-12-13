// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the A* open list and division-free node decoding (plan item 8). Both keep the
// router's output identical: the heap pops in the same total order as before (smaller f first,
// then the smaller node index), and the division is exact for every 32-bit index.

#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace kr::detail {

// One open-list entry as a single integer: the float's bits mapped to an unsigned order (larger
// float, larger integer) above the node index. Comparing keys is comparing (f, node). f is never
// NaN; -0 is folded into +0, which compares equal to it as a float.
inline uint64_t heap_key(float f, int node) {
    f += 0.0f;  // -0 + 0 = +0
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    u = (u & 0x80000000u) ? ~u : (u | 0x80000000u);
    return (static_cast<uint64_t>(u) << 32) | static_cast<uint32_t>(node);
}
inline float heap_f(uint64_t key) {
    uint32_t u = static_cast<uint32_t>(key >> 32);
    u = (u & 0x80000000u) ? (u & 0x7FFFFFFFu) : ~u;
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}
inline int heap_node(uint64_t key) { return static_cast<int>(static_cast<uint32_t>(key)); }

// Min-heap of keys with four children per node: half the depth of a binary heap, and the four
// children of a node share a cache line. Any exact priority queue pops the same sequence for a
// total order, so this changes no route.
class QuadHeap {
public:
    void clear() { v_.clear(); }
    bool empty() const { return v_.empty(); }
    std::size_t size() const { return v_.size(); }
    void push(uint64_t k) {
        std::size_t i = v_.size();
        v_.push_back(k);
        while (i > 0) {
            const std::size_t up = (i - 1) / 4;
            if (v_[up] <= k) break;
            v_[i] = v_[up];
            i = up;
        }
        v_[i] = k;
    }
    // The smallest key, removed. The heap must not be empty.
    uint64_t pop() {
        const uint64_t top = v_.front();
        const uint64_t last = v_.back();
        v_.pop_back();
        const std::size_t n = v_.size();
        if (n == 0) return top;
        const uint64_t* v = v_.data();
        std::size_t i = 0;
        for (;;) {
            const std::size_t c = 4 * i + 1;
            if (c >= n) break;
            std::size_t m;
            uint64_t mv;
            if (c + 3 < n) {
                // All four children: pick the smallest without branches (the comparisons are
                // unpredictable; conditional moves are not).
                const uint64_t a = v[c], b = v[c + 1], d = v[c + 2], e = v[c + 3];
                const bool ab = b < a, de = e < d;
                const uint64_t m1 = ab ? b : a, m2 = de ? e : d;
                const std::size_t i1 = c + (ab ? 1 : 0), i2 = c + 2 + (de ? 1 : 0);
                const bool second = m2 < m1;
                m = second ? i2 : i1;
                mv = second ? m2 : m1;
            } else {
                m = c;
                mv = v[c];
                for (std::size_t j = c + 1; j < n; ++j)
                    if (v[j] < mv) {
                        m = j;
                        mv = v[j];
                    }
            }
            if (last <= mv) break;
            v_[i] = mv;
            i = m;
        }
        v_[i] = last;
        return top;
    }

private:
    std::vector<uint64_t> v_;
};

// The open list proper: a radix heap (Ahuja, Mehlhorn, Orlin and Tarjan, 1990). A* with a
// consistent heuristic pops keys in non-decreasing order, so each key is filed in a bucket by
// the highest bit in which it differs from the last key popped: a push is an append, and a pop
// that empties bucket 0 refills it from the next bucket up. Rounding (or --astar-weight above 1)
// can push a key below the last one popped; those go to a small exact heap of their own, and
// since every key there is below every key in the buckets, it is popped first. Both parts are
// exact, so this pops the same sequence as QuadHeap.
class RadixHeap {
public:
    void clear() {
        buckets_[0].clear();
        while (non_empty_ != 0) {
            const unsigned bit = static_cast<unsigned>(std::countr_zero(non_empty_));
            buckets_[bit + 1].clear();
            non_empty_ &= non_empty_ - 1;
        }
        low_.clear();
        last_ = 0;
        size_ = 0;
    }
    bool empty() const { return size_ == 0; }
    std::size_t size() const { return size_; }
    void push(uint64_t k) {
        ++size_;
        if (k < last_) {
            low_.push(k);
        } else if (k == last_) {
            buckets_[0].push_back(k);
        } else {
            const unsigned b = 64u - static_cast<unsigned>(std::countl_zero(k ^ last_));
            buckets_[b].push_back(k);
            non_empty_ |= uint64_t{1} << (b - 1);
        }
    }
    // The smallest key, removed. The heap must not be empty.
    uint64_t pop() {
        --size_;
        if (!low_.empty()) return low_.pop();
        if (!buckets_[0].empty()) {
            const uint64_t k = buckets_[0].back();
            buckets_[0].pop_back();
            return k;
        }
        // Jump straight to the lowest non-empty bucket in O(1) via tzcnt instead of scanning
        // empty buckets linearly (unique (f, node) keys leave bucket 0 empty on nearly every pop).
        const unsigned bit = static_cast<unsigned>(std::countr_zero(non_empty_));
        non_empty_ &= non_empty_ - 1;
        std::vector<uint64_t>& from = buckets_[bit + 1];
        if (from.size() == 1) {
            const uint64_t k = from[0];
            from.clear();
            last_ = k;
            return k;
        }
#ifdef KR_NATIVE_GPU_FAST_REFILL
        if (from.size() == 2) {
            const uint64_t a = from[0], b = from[1];
            from.clear();
            last_ = a < b ? a : b;
            const uint64_t survivor = a < b ? b : a;
            const unsigned dest = std::bit_width(survivor ^ last_);
            buckets_[dest].push_back(survivor);
            if (dest) non_empty_ |= uint64_t{1} << (dest - 1);
            return last_;
        }
        // During redistribution no pop observes membership. Publish the occupied
        // bucket bits once, after all surviving keys have been filed.
        uint64_t filled = 0;
#endif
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
                buckets_[0].push_back(k);
            } else {
                const unsigned b = 64u - static_cast<unsigned>(std::countl_zero(k ^ m));
                buckets_[b].push_back(k);  // every one lands strictly below bit + 1
#ifdef KR_NATIVE_GPU_FAST_REFILL
                filled |= uint64_t{1} << (b - 1);
#else
                non_empty_ |= uint64_t{1} << (b - 1);
#endif
            }
        }
#ifdef KR_NATIVE_GPU_FAST_REFILL
        non_empty_ |= filled;
#endif
        from.clear();
        return m;
    }

private:
    std::vector<uint64_t> buckets_[65];
    QuadHeap low_;
    uint64_t non_empty_ = 0;  // bit (b - 1) set iff !buckets_[b].empty(), for b in 1..64
    uint64_t last_ = 0;
    std::size_t size_ = 0;
};

// n / d without a division: the high 64 bits of M * n with M = 2^64 / d rounded up, exact for
// every 32-bit n and every d > 1 (Lemire, Kaser and Kurz, "Faster remainder by direct
// computation", 2019). d == 1 is passed through.
class FastDiv {
public:
    FastDiv() = default;
    explicit FastDiv(uint32_t d) : d_(d), m_(d > 1 ? UINT64_MAX / d + 1 : 0) {}
    uint32_t divisor() const { return d_; }
    uint32_t div(uint32_t n) const { return d_ <= 1 ? n : mulhi(m_, n); }

private:
    static uint32_t mulhi(uint64_t m, uint32_t n) {
#if defined(_MSC_VER) && !defined(__clang__)
        return static_cast<uint32_t>(__umulh(m, n));
#else
        __extension__ typedef unsigned __int128 u128;  // GCC and Clang; -Wpedantic accepts it so
        return static_cast<uint32_t>((static_cast<u128>(m) * n) >> 64);
#endif
    }
    uint32_t d_ = 1;
    uint64_t m_ = 0;
};

}  // namespace kr::detail
