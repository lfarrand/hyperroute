// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Plan item 23: recognising a search that has been asked before.
//
// A search's identity is everything its result depends on: the net, its sources and goals, its
// mode (hard or soft, the present-congestion factor, layers closed to tracks, a corridor, barred
// cells, the net's own via sites), its window, and the state of the shared maps inside that
// window. This header holds the parts that do not need the router:
//
// - SetHash and mix64: our own 64-bit hashing. Never std::hash, whose values differ between
//   standard libraries; these give the same value on every platform.
// - Fenwick2D: sums over a box of coarse cells, updated one cell at a time.
// - GridStamp: the change stamp of the occupancy and history maps, per coarse cell of
//   kStampShift grid cells a side. Two stamps are kept:
//     events  - how many stamp operations touched the cell. It only grows, so the same window
//               with the same event sum has seen no change at all in between: exact, never a
//               false "same". But a net unstamped and stamped back counts as a change.
//     content - a linear hash of every cell's values: the sum of value x R, R an odd 64-bit
//               number drawn per cell and map by mix64. The same values give the same sum,
//               whatever happened in between; equal sums with different values are a hash
//               collision. Linear, so a change costs one multiply by the difference.
// - SearchTable: a bounded, set-associative table of identities already seen, with whether
//   each search found a path. The oldest entry of a full set is dropped. Memory and contents
//   depend only on the order of inserts, never on the machine.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace kr::detail {

// splitmix64's finaliser: a bijection on 64 bits with full avalanche.
inline uint64_t mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

inline uint64_t float_bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}

inline uint64_t double_bits(double d) {
    uint64_t u;
    std::memcpy(&u, &d, sizeof u);
    return u;
}

// An ordered hash: add() values in sequence.
struct SeqHash {
    uint64_t h;
    explicit SeqHash(uint64_t seed) : h(mix64(seed)) {}
    void add(uint64_t v) { h = mix64(h ^ mix64(v)); }
};

// The element term of an unordered (set) hash: a set's hash is the sum of its elements' terms,
// so it can be kept up to date as elements come and go.
inline uint64_t set_term(uint64_t seed, uint64_t v) { return mix64(mix64(seed) ^ v); }

// The 128-bit key of a search identity: two hashes with independent seeds.
struct SearchKey {
    uint64_t a = 0, b = 0;
    bool operator==(const SearchKey& o) const { return a == o.a && b == o.b; }
};

// Plan item 23: whether a connection's fallback search over window w can only fail as the
// window search over a just did, from the same sources (same_sources) with nothing a search reads
// changed in between. Same: w == a, the same search again. Interior: the window search failed
// without expanding a node on a's edge, so no node it expanded has a neighbour outside a; over w,
// which contains a, it makes the same pushes in the same order and fails the same way.
enum class KnownFailure { None, Same, Interior };

inline bool contains_window(const int outer[4], const int inner[4]) {
    return outer[0] <= inner[0] && outer[1] <= inner[1] && outer[2] >= inner[2] && outer[3] >= inner[3];
}

inline KnownFailure known_failure(bool same_sources, bool interior, const int a[4], const int w[4]) {
    if (!same_sources) return KnownFailure::None;
    if (w[0] == a[0] && w[1] == a[1] && w[2] == a[2] && w[3] == a[3]) return KnownFailure::Same;
    if (interior && contains_window(w, a)) return KnownFailure::Interior;
    return KnownFailure::None;
}

class Fenwick2D {
public:
    void reset(int w, int h) {
        w_ = w;
        h_ = h;
        t_.assign(static_cast<std::size_t>(w + 1) * (h + 1), 0);
    }
    int width() const { return w_; }
    int height() const { return h_; }
    // Wrapping (mod 2^64) arithmetic: sums of hashes are compared, never ordered.
    void add(int x, int y, uint64_t v) {
        for (int i = x + 1; i <= w_; i += i & -i)
            for (int j = y + 1; j <= h_; j += j & -j) t_[static_cast<std::size_t>(j) * (w_ + 1) + i] += v;
    }
    // Sum over the cells [0, x) x [0, y).
    uint64_t prefix(int x, int y) const {
        uint64_t s = 0;
        for (int i = x; i > 0; i -= i & -i)
            for (int j = y; j > 0; j -= j & -j) s += t_[static_cast<std::size_t>(j) * (w_ + 1) + i];
        return s;
    }
    // Sum over the inclusive box, which must lie inside the table.
    uint64_t box(int x0, int y0, int x1, int y1) const {
        return prefix(x1 + 1, y1 + 1) - prefix(x0, y1 + 1) - prefix(x1 + 1, y0) + prefix(x0, y0);
    }

private:
    int w_ = 0, h_ = 0;
    std::vector<uint64_t> t_;
};

class GridStamp {
public:
    static constexpr int kStampShift = 4;  // a coarse cell is 16 x 16 grid cells
    struct Value {
        uint64_t events = 0, content = 0;
        bool operator==(const Value& o) const { return events == o.events && content == o.content; }
    };

    // nx, ny: grid size. reach: how far, in grid cells, a search reads the maps beyond its
    // window (the widest disk it tests); the stamp of a window covers that much more.
    void reset(int nx, int ny, int reach) {
        nx_ = nx;
        ny_ = ny;
        reach_ = reach < 0 ? 0 : reach;
        cw_ = (nx + (1 << kStampShift) - 1) >> kStampShift;
        ch_ = (ny + (1 << kStampShift) - 1) >> kStampShift;
        events_.reset(cw_, ch_);
        content_.reset(cw_, ch_);
        pend_.assign(static_cast<std::size_t>(cw_) * ch_, 0);
        mark_.assign(pend_.size(), 0);
        touched_.clear();
    }

    // A value of grid cell (x, y) changed from `before` to `after`. `cell` and `map` identify
    // the value (a node index and which map), so equal values in different places differ.
    void note(int x, int y, uint64_t cell, uint64_t map, uint64_t before, uint64_t after) {
        if (before == after) return;
        const std::size_t c = static_cast<std::size_t>(y >> kStampShift) * cw_ + (x >> kStampShift);
        if (!mark_[c]) {
            mark_[c] = 1;
            touched_.push_back(c);
        }
        pend_[c] += (after - before) * weight(cell, map);
    }

    // Apply the noted changes: one event per touched coarse cell. Call before any search reads
    // the stamp (the routing thread stamps between batches, searches run after).
    void flush() {
        for (std::size_t c : touched_) {
            const int x = static_cast<int>(c % cw_), y = static_cast<int>(c / cw_);
            events_.add(x, y, 1);
            content_.add(x, y, pend_[c]);
            pend_[c] = 0;
            mark_[c] = 0;
        }
        touched_.clear();
    }
    bool pending() const { return !touched_.empty(); }

    // The stamp of a search window (grid cells, inclusive), widened by the reach.
    Value window(int x0, int y0, int x1, int y1) const {
        Value v;
        if (cw_ == 0 || ch_ == 0) return v;
        const int X0 = clampc(x0 - reach_, nx_) >> kStampShift, X1 = clampc(x1 + reach_, nx_) >> kStampShift;
        const int Y0 = clampc(y0 - reach_, ny_) >> kStampShift, Y1 = clampc(y1 + reach_, ny_) >> kStampShift;
        if (X0 > X1 || Y0 > Y1) return v;
        v.events = events_.box(X0, Y0, X1, Y1);
        v.content = content_.box(X0, Y0, X1, Y1);
        return v;
    }
    int reach() const { return reach_; }

private:
    static int clampc(int v, int n) { return v < 0 ? 0 : (v >= n ? n - 1 : v); }
    static uint64_t weight(uint64_t cell, uint64_t map) { return mix64(cell * 4 + map) | 1; }
    int nx_ = 0, ny_ = 0, reach_ = 0, cw_ = 0, ch_ = 0;
    Fenwick2D events_, content_;
    std::vector<uint64_t> pend_;
    std::vector<uint8_t> mark_;
    std::vector<std::size_t> touched_;
};

class SearchTable {
public:
    static constexpr int kWays = 4;
    enum : uint8_t { kUnseen = 0, kFailed = 1, kFound = 2 };

    explicit SearchTable(int set_bits = 15) { reset(set_bits); }
    void reset(int set_bits) {
        mask_ = (std::size_t{1} << set_bits) - 1;
        e_.assign((mask_ + 1) * kWays, Entry{});
        seq_ = 0;
        drops_ = 0;
        inserts_ = 0;
    }
    std::size_t capacity() const { return e_.size(); }

    uint8_t find(const SearchKey& k) const {
        const Entry* s = &e_[(k.a & mask_) * kWays];
        for (int w = 0; w < kWays; ++w)
            if (s[w].state != kUnseen && s[w].key == k) return s[w].state;
        return kUnseen;
    }

    // Remember k. An entry already there is refreshed; otherwise an empty way is taken, or the
    // oldest entry of the set is dropped.
    void insert(const SearchKey& k, bool found) {
        ++inserts_;
        Entry* s = &e_[(k.a & mask_) * kWays];
        const uint8_t st = found ? kFound : kFailed;
        int victim = 0;
        for (int w = 0; w < kWays; ++w) {
            if (s[w].state != kUnseen && s[w].key == k) {
                s[w].state = st;
                s[w].seq = ++seq_;
                return;
            }
        }
        for (int w = 0; w < kWays; ++w) {
            if (s[w].state == kUnseen) {
                victim = w;
                break;
            }
            if (s[w].seq < s[victim].seq) victim = w;
        }
        if (s[victim].state != kUnseen) ++drops_;
        s[victim] = Entry{k, ++seq_, st};
    }
    long long drops() const { return drops_; }
    long long inserts() const { return inserts_; }

private:
    struct Entry {
        SearchKey key;
        uint64_t seq = 0;
        uint8_t state = kUnseen;
    };
    std::size_t mask_ = 0;
    std::vector<Entry> e_;
    uint64_t seq_ = 0;
    long long drops_ = 0, inserts_ = 0;
};

}  // namespace kr::detail
