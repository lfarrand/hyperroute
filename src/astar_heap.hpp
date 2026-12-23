// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the A* open list and division-free node decoding (plan item 8, step S3). Both keep
// the router's output identical: the heap pops in the same total order as before (smaller f
// first, then the smaller node index), and the division is exact for every 32-bit index.

#include <bit>
#include <cstdint>
#include <cstring>
#include <type_traits>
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
    // The smallest key. The heap must not be empty.
    uint64_t top() const { return v_.front(); }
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

// Optional operation counters for replay tests (RadixHeapT<true>); compiled out completely in
// production (RadixHeap = RadixHeapT<false>).
struct RadixHeapStats {
    uint64_t clears = 0;
    uint64_t clear_buckets_visited = 0;
    uint64_t pushes = 0;
    uint64_t pops = 0;
    uint64_t low_pushes = 0;
    uint64_t low_pops = 0;
    uint64_t eq_pushes = 0;
    uint64_t b0_pops = 0;
    uint64_t single_refills = 0;
    uint64_t two_refills = 0;
    uint64_t multi_refills = 0;
    uint64_t c0_dup_refills = 0;
    uint64_t min_scan_cmps = 0;
    uint64_t keys_moved = 0;
    uint64_t keys_moved_b0 = 0;
    uint64_t keys_moved_pos = 0;
    uint64_t extra_push_backs = 0;
    uint64_t empty_bucket_inserts = 0;
};

struct RadixHeapEmptyStats {};

// The open list proper: a base-16 (4-bit-per-chunk) monotone radix heap with inline per-bucket
// minimum tracking (step S3). A* with a consistent heuristic pops keys in non-decreasing order.
// Keys equal to the last popped key are counted directly in b0_count_. Keys strictly above last_
// are filed by the highest 4-bit chunk c (0..15) in which k differs from last_ and k's digit d
// (1..15) in that chunk: every key in (c, d) agrees with last_ on chunks > c and has chunk c == d,
// so the global minimum always lies in the lexicographically smallest non-empty (c, d), found in
// O(1) via two countr_zero instructions on a 16-bit chunk mask and 16-bit per-chunk digit mask.
// Each non-empty bucket keeps its minimum key inline in Bucket::min_key and stores only the
// remaining keys in Bucket::extra: single-entry buckets never touch heap storage, multi-entry
// refills need zero min-scan, and chunk-0 buckets hold identical keys settled in O(1). Keys pushed
// below last_ (float rounding or --astar-weight above 1) go to low_, which is popped first. Both
// parts are exact, so this pops the exact same sequence as QuadHeap and std::priority_queue.
template <bool CollectStats = false>
class RadixHeapT : private std::conditional_t<CollectStats, RadixHeapStats, RadixHeapEmptyStats> {
public:
    const RadixHeapStats& stats() const
        requires CollectStats
    {
        return static_cast<const RadixHeapStats&>(*this);
    }
    void reset_stats()
        requires CollectStats
    {
        static_cast<RadixHeapStats&>(*this) = {};
    }

    void clear() {
        if constexpr (CollectStats) ++this->clears;
        uint16_t cm = chunk_mask_;
        chunk_mask_ = 0;
        while (cm != 0) {
            const unsigned c = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(cm)));
            cm = static_cast<uint16_t>(cm & (cm - 1u));
            unsigned dm = digit_mask_[c];
            digit_mask_[c] = 0;
            while (dm != 0) {
                const unsigned d = static_cast<unsigned>(std::countr_zero(dm));
                dm &= dm - 1u;
                buckets_[c][d].extra.clear();
                if constexpr (CollectStats) ++this->clear_buckets_visited;
            }
        }
        b0_count_ = 0;
        low_.clear();
        last_ = 0;
        size_ = 0;
    }

    bool empty() const { return size_ == 0; }
    std::size_t size() const { return size_; }

    void push(uint64_t k) {
        ++size_;
        if constexpr (CollectStats) ++this->pushes;
        if (k < last_) {
            if constexpr (CollectStats) ++this->low_pushes;
            low_.push(k);
        } else if (k == last_) {
            if constexpr (CollectStats) ++this->eq_pushes;
            ++b0_count_;
        } else {
            insert_gt(k);
        }
    }

    // The smallest key, which stays in the heap. The heap must not be empty.
    uint64_t top() const {
        if (!low_.empty()) return low_.top();
        if (b0_count_ != 0) return last_;
        const unsigned c = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(chunk_mask_)));
        const unsigned d = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(digit_mask_[c])));
        return buckets_[c][d].min_key;
    }

    // The smallest key, removed. The heap must not be empty.
    uint64_t pop() {
        --size_;
        if constexpr (CollectStats) ++this->pops;
        if (!low_.empty()) {
            if constexpr (CollectStats) ++this->low_pops;
            return low_.pop();
        }
        if (b0_count_ != 0) {
            if constexpr (CollectStats) ++this->b0_pops;
            --b0_count_;
            return last_;
        }
        // Jump straight to the lowest non-empty (chunk, digit) bucket in O(1) via two tzcnts.
        const unsigned c = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(chunk_mask_)));
        uint16_t dm = digit_mask_[c];
        const unsigned d = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(dm)));
        dm = static_cast<uint16_t>(dm & (dm - 1u));
        digit_mask_[c] = dm;
        if (dm == 0) chunk_mask_ = static_cast<uint16_t>(chunk_mask_ & (chunk_mask_ - 1u));

        Bucket& from = buckets_[c][d];
        const uint64_t m = from.min_key;
        last_ = m;
        if (from.extra.empty()) {
            if constexpr (CollectStats) ++this->single_refills;
            return m;
        }
        if (c == 0) {
            // Every key in chunk 0 agrees on bits 4..63 and has nibble 0 == d, so all equal m.
            if constexpr (CollectStats) ++this->c0_dup_refills;
            b0_count_ += from.extra.size();
            from.extra.clear();
            return m;
        }

        const uint64_t* const data = from.extra.data();
        const std::size_t n = from.extra.size();
        if constexpr (CollectStats) {
            ++this->multi_refills;
            if (n == 1) ++this->two_refills;
            this->keys_moved += n;
        }
        if (n == 1) {
            const uint64_t k = data[0];
            from.extra.clear();
            if (k == m) {
                ++b0_count_;
                if constexpr (CollectStats) ++this->keys_moved_b0;
            } else {
                if constexpr (CollectStats) ++this->keys_moved_pos;
                insert_gt(k);
            }
            return m;
        }

        // Every surviving key k > m agrees with m on all chunks >= c, so it lands strictly below c
        // and never aliases `from` or modifies digit_mask_[c].
        uint16_t cm = chunk_mask_;
        for (std::size_t i = 0; i < n; ++i) {
            const uint64_t k = data[i];
            if (k == m) {
                ++b0_count_;
                if constexpr (CollectStats) ++this->keys_moved_b0;
            } else {
                if constexpr (CollectStats) ++this->keys_moved_pos;
                const unsigned bit = 63u - static_cast<unsigned>(std::countl_zero(k ^ m));
                const unsigned nc = bit >> 2;
                const unsigned nd = static_cast<unsigned>((k >> (nc << 2)) & 15u);
                const uint16_t dbit = static_cast<uint16_t>(1u << nd);
                Bucket& dst = buckets_[nc][nd];
                if ((digit_mask_[nc] & dbit) == 0) {
                    dst.min_key = k;
                    digit_mask_[nc] |= dbit;
                    cm |= static_cast<uint16_t>(1u << nc);
                    if constexpr (CollectStats) ++this->empty_bucket_inserts;
                } else {
                    const uint64_t cur = dst.min_key;
                    const uint64_t lo = k < cur ? k : cur;
                    const uint64_t hi = k < cur ? cur : k;
                    dst.min_key = lo;
                    dst.extra.push_back(hi);
                    if constexpr (CollectStats) ++this->extra_push_backs;
                }
            }
        }
        chunk_mask_ = cm;
        from.extra.clear();
        return m;
    }

private:
    struct Bucket {
        uint64_t min_key = 0;  // valid iff the bucket's bit in digit_mask_[c] is set
        std::vector<uint64_t> extra;
    };

    void insert_gt(uint64_t k) {
        const unsigned bit = 63u - static_cast<unsigned>(std::countl_zero(k ^ last_));
        const unsigned c = bit >> 2;
        const unsigned d = static_cast<unsigned>((k >> (c << 2)) & 15u);
        const uint16_t dbit = static_cast<uint16_t>(1u << d);
        Bucket& b = buckets_[c][d];
        if ((digit_mask_[c] & dbit) == 0) {
            b.min_key = k;
            digit_mask_[c] |= dbit;
            chunk_mask_ |= static_cast<uint16_t>(1u << c);
            if constexpr (CollectStats) ++this->empty_bucket_inserts;
        } else {
            const uint64_t cur = b.min_key;
            const uint64_t lo = k < cur ? k : cur;
            const uint64_t hi = k < cur ? cur : k;
            b.min_key = lo;
            b.extra.push_back(hi);
            if constexpr (CollectStats) ++this->extra_push_backs;
        }
    }

    // Control fields packed first so the hot bitmasks and counters share two cache lines.
    uint64_t last_ = 0;
    std::size_t size_ = 0;
    std::size_t b0_count_ = 0;
    uint16_t chunk_mask_ = 0;      // bit c set iff digit_mask_[c] != 0, for c in 0..15
    uint16_t digit_mask_[16] = {}; // bit d set iff buckets_[c][d] is non-empty, for d in 1..15
    QuadHeap low_;
    Bucket buckets_[16][16];       // [c][0] unused; [c][1..15] hold keys with chunk c == d
};

using RadixHeap = RadixHeapT<false>;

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
