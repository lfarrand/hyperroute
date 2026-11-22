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

// Integer key packing for fixed-point search costs (plan item 30): no float bit-flip.
inline uint64_t heap_key_u32(uint32_t f, int node) {
    return (static_cast<uint64_t>(f) << 32) | static_cast<uint32_t>(node);
}
inline uint32_t heap_f_u32(uint64_t key) { return static_cast<uint32_t>(key >> 32); }

// 4-ary min-heap of 32-bit node indices (used inside DialRadixHeap's current-f bucket).
class QuadHeap32 {
public:
    void clear() { v_.clear(); }
    bool empty() const { return v_.empty(); }
    std::size_t size() const { return v_.size(); }
    void push(uint32_t k) {
        std::size_t i = v_.size();
        v_.push_back(k);
        while (i > 0) {
            const std::size_t up = (i - 1) >> 2;
            if (v_[up] <= k) break;
            v_[i] = v_[up];
            i = up;
        }
        v_[i] = k;
    }
    uint32_t pop() {
        const uint32_t top = v_.front();
        const uint32_t last = v_.back();
        v_.pop_back();
        const std::size_t n = v_.size();
        if (n == 0) return top;
        sift_down(0, last, n);
        return top;
    }
    // Load an unsorted bucket of n >= 3 nodes into an empty heap, returning the minimum node
    // immediately and leaving the remaining n - 1 nodes heapified in O(n).
    uint32_t load_and_pop_min(std::vector<uint32_t>& src) {
        const std::size_t n = src.size();
        std::size_t mi = 0;
        uint32_t mv = src[0];
        for (std::size_t i = 1; i < n; ++i) {
            if (src[i] < mv) {
                mv = src[i];
                mi = i;
            }
        }
        src[mi] = src.back();
        src.pop_back();
        v_.assign(src.begin(), src.end());
        const std::size_t m = v_.size();
        if (m >= 2) {
            for (std::size_t i = (m - 2) >> 2;; --i) {
                sift_down(i, v_[i], m);
                if (i == 0) break;
            }
        }
        return mv;
    }

private:
    void sift_down(std::size_t i, uint32_t val, std::size_t n) {
        uint32_t* const v = v_.data();
        for (;;) {
            const std::size_t c = (i << 2) + 1;
            if (c >= n) break;
            std::size_t m;
            uint32_t mv;
            if (c + 3 < n) {
                const uint32_t a = v[c], b = v[c + 1], d = v[c + 2], e = v[c + 3];
                const bool ab = b < a, de = e < d;
                const uint32_t m1 = ab ? b : a, m2 = de ? e : d;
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
            if (val <= mv) break;
            v[i] = mv;
            i = m;
        }
        v[i] = val;
    }
    std::vector<uint32_t> v_;
};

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
                non_empty_ |= uint64_t{1} << (b - 1);
            }
        }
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

// Exact Dial + overflow RadixHeap bucket queue for uint32_t integer costs (plan item 30, step 2).
// Stores 4-byte node indices directly inside an epoch ring [ring_base_, ring_base_ + kRingSize)
// with a 2-level bitset (O(1) next-bucket lookup via countr_zero). Keys at f == cur_f_ go to a
// compact 32-bit 4-ary heap (exact ascending node tie-break); keys at f >= ring_base_ + kRingSize
// go to an overflow RadixHeap with a cached minimum; keys at f < cur_f_ (only with inconsistent
// heuristics such as astar_weight > 1) go to QuadHeap. Pops the exact same total order as RadixHeap.
template <uint32_t kRingSize = 4096>
class DialRadixHeap {
    static_assert((kRingSize & (kRingSize - 1)) == 0 && kRingSize >= 64 && kRingSize <= 4096,
                  "kRingSize must be a power of two in [64, 4096]");
    static constexpr unsigned kWords = kRingSize >> 6;

public:
    DialRadixHeap() {
        for (unsigned i = 0; i < kWords; ++i) word_mask_[i] = 0;
    }
    void clear() {
        while (top_mask_ != 0) {
            const unsigned w = static_cast<unsigned>(std::countr_zero(top_mask_));
            uint64_t wm = word_mask_[w];
            while (wm != 0) {
                const unsigned b = static_cast<unsigned>(std::countr_zero(wm));
                buckets_[(w << 6) | b].clear();
                wm &= wm - 1;
            }
            word_mask_[w] = 0;
            top_mask_ &= top_mask_ - 1;
        }
        cur_heap_.clear();
        low_.clear();
        overflow_.clear();
        has_ov_head_ = false;
        seeded_ = false;
        ring_base_ = 0;
        cur_f_ = 0;
        size_ = 0;
    }
    bool empty() const { return size_ == 0; }
    std::size_t size() const { return size_; }
    // Pre-seed the initial epoch base on an empty queue so multi-source pushes in arbitrary
    // node order land in the ring instead of spilling into low_. Exact order is unchanged.
    void seed_base(uint32_t f) {
        if (size_ == 0) {
            ring_base_ = f;
            cur_f_ = f;
            seeded_ = true;
        }
    }

    void push_u32(uint32_t f, uint32_t node) {
        if (size_ == 0 && !seeded_) {
            size_ = 1;
            ring_base_ = f;
            cur_f_ = f;
            cur_heap_.push(node);
            return;
        }
        seeded_ = false;
        ++size_;
        if (f == cur_f_) {
            cur_heap_.push(node);
            return;
        }
        if (f > cur_f_) {
            const uint32_t diff = f - ring_base_;
            if (diff < kRingSize) {
                auto& bk = buckets_[diff];
                if (bk.empty()) {
                    const unsigned w = diff >> 6;
                    word_mask_[w] |= uint64_t{1} << (diff & 63u);
                    top_mask_ |= uint64_t{1} << w;
                }
                bk.push_back(node);
                return;
            }
            const uint64_t key = (static_cast<uint64_t>(f) << 32) | node;
            if (!has_ov_head_) {
                ov_head_ = key;
                has_ov_head_ = true;
            } else if (key < ov_head_) {
                overflow_.push(ov_head_);
                ov_head_ = key;
            } else {
                overflow_.push(key);
            }
            return;
        }
        low_.push((static_cast<uint64_t>(f) << 32) | node);
    }

    void push(uint64_t k) { push_u32(static_cast<uint32_t>(k >> 32), static_cast<uint32_t>(k)); }

    uint64_t pop() {
        --size_;
        if (!low_.empty()) return low_.pop();
        if (!cur_heap_.empty()) {
            return (static_cast<uint64_t>(cur_f_) << 32) | cur_heap_.pop();
        }
        if (top_mask_ != 0) {
            const unsigned w = static_cast<unsigned>(std::countr_zero(top_mask_));
            const unsigned b = static_cast<unsigned>(std::countr_zero(word_mask_[w]));
            word_mask_[w] &= word_mask_[w] - 1;
            if (word_mask_[w] == 0) top_mask_ &= top_mask_ - 1;
            const unsigned slot = (w << 6) | b;
            cur_f_ = ring_base_ + slot;
            auto& vec = buckets_[slot];
            const std::size_t n = vec.size();
            if (n == 1) {
                const uint32_t node = vec[0];
                vec.clear();
                return (static_cast<uint64_t>(cur_f_) << 32) | node;
            }
            if (n == 2) {
                uint32_t a = vec[0], c = vec[1];
                vec.clear();
                if (c < a) {
                    cur_heap_.push(a);
                    return (static_cast<uint64_t>(cur_f_) << 32) | c;
                }
                cur_heap_.push(c);
                return (static_cast<uint64_t>(cur_f_) << 32) | a;
            }
            const uint32_t mn = cur_heap_.load_and_pop_min(vec);
            vec.clear();
            return (static_cast<uint64_t>(cur_f_) << 32) | mn;
        }
        // Ring is empty: open a new epoch starting at ov_head_.
        const uint64_t first = ov_head_;
        const uint32_t f0 = static_cast<uint32_t>(first >> 32);
        ring_base_ = f0;
        cur_f_ = f0;
        if (!overflow_.empty()) {
            ov_head_ = overflow_.pop();
            for (;;) {
                const uint32_t fk = static_cast<uint32_t>(ov_head_ >> 32);
                const uint32_t diff = fk - f0;
                if (diff >= kRingSize) break;
                const uint32_t nk = static_cast<uint32_t>(ov_head_);
                if (diff == 0) {
                    cur_heap_.push(nk);
                } else {
                    auto& bk = buckets_[diff];
                    if (bk.empty()) {
                        const unsigned wk = diff >> 6;
                        word_mask_[wk] |= uint64_t{1} << (diff & 63u);
                        top_mask_ |= uint64_t{1} << wk;
                    }
                    bk.push_back(nk);
                }
                if (overflow_.empty()) {
                    has_ov_head_ = false;
                    break;
                }
                ov_head_ = overflow_.pop();
            }
        } else {
            has_ov_head_ = false;
        }
        return first;
    }

private:
    std::vector<uint32_t> buckets_[kRingSize];
    uint64_t word_mask_[kWords];
    uint64_t top_mask_ = 0;
    QuadHeap32 cur_heap_;
    QuadHeap low_;
    RadixHeap overflow_;
    uint64_t ov_head_ = 0;
    bool has_ov_head_ = false;
    bool seeded_ = false;
    uint32_t ring_base_ = 0;
    uint32_t cur_f_ = 0;
    std::size_t size_ = 0;
};

// 32-bucket f-only RadixHeap for uint32_t integer costs (plan item 30, step 2).
// Unlike the 65-bucket RadixHeap on packed (f, node) keys, this buckets ONLY on the 32-bit cost f
// (32 buckets = 768 bytes, L1-resident) and stores all equal-f nodes at cur_f_ in a compact 4-byte
// QuadHeap32, eliminating all redundant redistribution across node-index bits. Pops the exact same
// total order (smaller f, then smaller node) as RadixHeap and QuadHeap.
class FRadixHeap {
public:
    void clear() {
        while (non_empty_ != 0) {
            const unsigned bit = static_cast<unsigned>(std::countr_zero(non_empty_));
            buckets_[bit].clear();
            non_empty_ &= non_empty_ - 1;
        }
        cur_heap_.clear();
        low_.clear();
        cur_f_ = 0;
        seeded_ = false;
        size_ = 0;
    }
    bool empty() const { return size_ == 0; }
    std::size_t size() const { return size_; }
    void seed_base(uint32_t f) {
        if (size_ == 0) {
            cur_f_ = f;
            seeded_ = true;
        }
    }
    void push_u32(uint32_t f, uint32_t node) {
        if (size_ == 0 && !seeded_) {
            size_ = 1;
            cur_f_ = f;
            cur_heap_.push(node);
            return;
        }
        seeded_ = false;
        ++size_;
        if (f == cur_f_) {
            cur_heap_.push(node);
            return;
        }
        if (f > cur_f_) {
            const unsigned bit = 31u - static_cast<unsigned>(std::countl_zero(f ^ cur_f_));
            buckets_[bit].push_back((static_cast<uint64_t>(f) << 32) | node);
            non_empty_ |= uint32_t{1} << bit;
            return;
        }
        low_.push((static_cast<uint64_t>(f) << 32) | node);
    }
    void push(uint64_t k) { push_u32(static_cast<uint32_t>(k >> 32), static_cast<uint32_t>(k)); }

    uint64_t pop() {
        --size_;
        if (!low_.empty()) return low_.pop();
        if (!cur_heap_.empty()) {
            return (static_cast<uint64_t>(cur_f_) << 32) | cur_heap_.pop();
        }
        const unsigned bit = static_cast<unsigned>(std::countr_zero(non_empty_));
        non_empty_ &= non_empty_ - 1;
        std::vector<uint64_t>& from = buckets_[bit];
        if (from.size() == 1) {
            const uint64_t k = from[0];
            from.clear();
            cur_f_ = static_cast<uint32_t>(k >> 32);
            return k;
        }
        uint64_t m = from[0];
        for (std::size_t i = 1; i < from.size(); ++i) {
            if (from[i] < m) m = from[i];
        }
        const uint32_t mf = static_cast<uint32_t>(m >> 32);
        cur_f_ = mf;
        bool skipped = false;
        for (uint64_t k : from) {
            const uint32_t fk = static_cast<uint32_t>(k >> 32);
            if (fk == mf) {
                if (k == m && !skipped) {
                    skipped = true;
                    continue;
                }
                cur_heap_.push(static_cast<uint32_t>(k));
            } else {
                const unsigned b = 31u - static_cast<unsigned>(std::countl_zero(fk ^ mf));
                buckets_[b].push_back(k);
                non_empty_ |= uint32_t{1} << b;
            }
        }
        from.clear();
        return m;
    }

private:
    std::vector<uint64_t> buckets_[32];
    QuadHeap32 cur_heap_;
    QuadHeap low_;
    uint32_t non_empty_ = 0;
    uint32_t cur_f_ = 0;
    bool seeded_ = false;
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
