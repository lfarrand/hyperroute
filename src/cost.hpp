// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: fixed-point integer search costs (plan item 30).
//
// One fine-grid cardinal step is kCostUnit = 1 << kCostShift; the diagonal step is kCostDiag
// (closest integer to kCostUnit * sqrt(2)). Both the edge cost and the octile heuristic use the
// same integer pair, so the heuristic is exact and consistent with zero rounding error.
//
// History (hist_) is stored as uint16_t in units of 1 / kHistUnit (2 bytes per grid node, half of
// float). Present congestion (pres_) is stored as uint64_t in units of 1 / kPresUnit (capped at
// 1e9 real, matching float's 1e9f cap).
// Node multiplier mult = (kHistUnit + h_q) * (kPresUnit + pres_q * occ) is in units of
// 1 / kMultUnit (= 1 / (kHistUnit * kPresUnit)), and apply_mult(step, mult) = (step * mult) >> kMultShift
// is monotone in both h_q and occ and exact when h_q == 0 and occ == 0.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace kr::detail {

using Cost = uint32_t;
constexpr Cost kCostInf = std::numeric_limits<Cost>::max();       // 0xFFFFFFFFu (unreachable / blocked)
constexpr Cost kCostMax = std::numeric_limits<Cost>::max() - 1u;  // 0xFFFFFFFEu (largest finite cost)
constexpr uint64_t kMultInf = std::numeric_limits<uint64_t>::max();

#ifndef KR_COST_SHIFT
#define KR_COST_SHIFT 7
#endif
constexpr unsigned kCostShift = KR_COST_SHIFT;
constexpr Cost kCostUnit = Cost{1} << kCostShift;
// Closest integer to kCostUnit * sqrt(2), satisfying kCostUnit < kCostDiag < 2 * kCostUnit.
constexpr Cost kCostDiag =
    kCostShift == 4 ? 23u : (kCostShift == 5 ? 45u : (kCostShift == 6 ? 91u : (kCostShift == 7 ? 181u : 181u)));
static_assert(kCostUnit < kCostDiag && kCostDiag < 2u * kCostUnit, "octile diagonal must stay consistent");

constexpr unsigned kHistShift = 4;  // 1/16 grid-step multiplier ticks (0.5 -> 8 exact)
constexpr uint32_t kHistUnit = 1u << kHistShift;
constexpr uint16_t kHistMax = std::numeric_limits<uint16_t>::max();  // 4095.9375

#ifndef KR_PRES_SHIFT
#define KR_PRES_SHIFT 8
#endif
constexpr unsigned kPresShift = KR_PRES_SHIFT;  // 1/256 ticks (0.5 -> 128 exact, 0.85 -> 218, 1000 -> 256000 exact)
constexpr uint32_t kPresUnit = 1u << kPresShift;

constexpr unsigned kMultShift = kHistShift + kPresShift;
constexpr uint64_t kMultUnit = uint64_t{1} << kMultShift;

#ifndef KR_MAX_PRES
#define KR_MAX_PRES 1000000000ULL
#endif
constexpr uint64_t kMaxPresReal = KR_MAX_PRES;
constexpr uint64_t kMaxPresQ = kMaxPresReal << kPresShift;
constexpr uint64_t kPenalisedPresQ = uint64_t{1000} << kPresShift;

#ifdef KR_COST_SAT_COUNT
struct CostSatCounters {
    std::atomic<uint64_t> sat_add{0}, sat_add3{0}, sat_mult{0}, sat_hist{0}, sat_pres{0}, max_cost{0}, max_pres_q{0};
    ~CostSatCounters() {
        std::fprintf(stderr,
                     "[KR_COST_SAT] sat_add=%llu sat_add3=%llu sat_mult=%llu sat_hist=%llu sat_pres=%llu max_cost=%llu (%.2f%% of kCostMax) max_pres=%.2f\n",
                     static_cast<unsigned long long>(sat_add.load()),
                     static_cast<unsigned long long>(sat_add3.load()),
                     static_cast<unsigned long long>(sat_mult.load()),
                     static_cast<unsigned long long>(sat_hist.load()),
                     static_cast<unsigned long long>(sat_pres.load()),
                     static_cast<unsigned long long>(max_cost.load()),
                     100.0 * static_cast<double>(max_cost.load()) / static_cast<double>(kCostMax),
                     static_cast<double>(max_pres_q.load()) / static_cast<double>(kPresUnit));
    }
};
inline CostSatCounters& sat_counters() {
    static CostSatCounters c;
    return c;
}
inline void sat_note_max(std::atomic<uint64_t>& dst, uint64_t v) {
    uint64_t cur = dst.load(std::memory_order_relaxed);
    while (v > cur && !dst.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}
#endif

// Saturating addition for finite integer costs (clamped at kCostMax, never kCostInf).
inline Cost sat_add(Cost a, Cost b) {
    const uint64_t s = static_cast<uint64_t>(a) + static_cast<uint64_t>(b);
#ifdef KR_COST_SAT_COUNT
    if (s >= kCostMax) sat_counters().sat_add.fetch_add(1, std::memory_order_relaxed);
    else sat_note_max(sat_counters().max_cost, s);
#endif
    return s >= kCostMax ? kCostMax : static_cast<Cost>(s);
}
inline Cost sat_add3(Cost a, Cost b, Cost c) {
    const uint64_t s = static_cast<uint64_t>(a) + static_cast<uint64_t>(b) + static_cast<uint64_t>(c);
#ifdef KR_COST_SAT_COUNT
    if (s >= kCostMax) sat_counters().sat_add3.fetch_add(1, std::memory_order_relaxed);
    else sat_note_max(sat_counters().max_cost, s);
#endif
    return s >= kCostMax ? kCostMax : static_cast<Cost>(s);
}

// Quantise a non-negative real grid-step cost into fixed-point Cost units.
inline Cost cost_from_real(double x) {
    if (!(x > 0.0)) return 0u;
    const double scaled = x * static_cast<double>(kCostUnit);
    if (scaled >= static_cast<double>(kCostMax)) return kCostMax;
    return static_cast<Cost>(std::llround(scaled));
}

// Quantise a non-negative history increment into 1/kHistUnit ticks.
inline uint16_t hist_from_real(double x) {
    if (!(x > 0.0)) return 0u;
    const double scaled = x * static_cast<double>(kHistUnit);
    if (scaled >= static_cast<double>(kHistMax)) return kHistMax;
    return static_cast<uint16_t>(std::llround(scaled));
}

// Quantise a non-negative present-congestion multiplier into 1/kPresUnit ticks, capped at kMaxPresQ.
inline uint64_t pres_from_real(double x) {
    if (!(x > 0.0)) return 0ull;
    const double scaled = x * static_cast<double>(kPresUnit);
    if (scaled >= static_cast<double>(kMaxPresQ)) {
#ifdef KR_COST_SAT_COUNT
        sat_counters().sat_pres.fetch_add(1, std::memory_order_relaxed);
        sat_note_max(sat_counters().max_pres_q, kMaxPresQ);
#endif
        return kMaxPresQ;
    }
    const uint64_t q = static_cast<uint64_t>(std::llround(scaled));
#ifdef KR_COST_SAT_COUNT
    sat_note_max(sat_counters().max_pres_q, q);
#endif
    return q;
}

// Combined node multiplier (1 + hist) * (1 + pres * occ) in units of 1 / kMultUnit.
// Clamping pm at 2^46 keeps hm * pm < 2^63 (never overflows uint64_t or hits kMultInf) while
// remaining far above the kCostMax saturation threshold for every base_step >= kCostUnit.
inline uint64_t node_mult_q(uint16_t h_q, uint64_t pres_q, uint32_t occ) {
    const uint64_t hm = static_cast<uint64_t>(kHistUnit) + static_cast<uint64_t>(h_q);
    if (occ == 0u || pres_q == 0ull) return hm << kPresShift;
    constexpr uint64_t kPmClamp = uint64_t{1} << 46;
    const uint64_t pm_raw = static_cast<uint64_t>(kPresUnit) + pres_q * static_cast<uint64_t>(occ);
    const uint64_t pm = pm_raw > kPmClamp ? kPmClamp : pm_raw;
    return hm * pm;
}

// Apply a 1/kMultUnit multiplier to a base step cost using a single 64x64->128 multiply (no division).
// Monotone in mult; exact when mult == kMultUnit; saturates at kCostMax.
inline Cost apply_mult(Cost base_step, uint64_t mult) {
    if (mult == kMultUnit) return base_step;
#if defined(_MSC_VER) && !defined(__clang__)
    uint64_t hi = 0;
    const uint64_t lo = _umul128(static_cast<uint64_t>(base_step), mult, &hi);
    const uint64_t v = (hi != 0) ? static_cast<uint64_t>(kCostMax) : (lo >> kMultShift);
    return v >= kCostMax ? kCostMax : static_cast<Cost>(v);
#else
    __extension__ typedef unsigned __int128 u128;
    const u128 shifted = (static_cast<u128>(base_step) * static_cast<u128>(mult)) >> kMultShift;
#ifdef KR_COST_SAT_COUNT
    if (shifted >= kCostMax) sat_counters().sat_mult.fetch_add(1, std::memory_order_relaxed);
    else sat_note_max(sat_counters().max_cost, static_cast<uint64_t>(shifted));
#endif
    return shifted >= kCostMax ? kCostMax : static_cast<Cost>(shifted);
#endif
}

// Fast path for step * (1 + hist) with occ == 0 (avoids 128-bit multiply).
inline Cost apply_hist(Cost base_step, uint16_t h_q) {
    if (h_q == 0u) return base_step;
    const uint64_t v = (static_cast<uint64_t>(base_step) * (static_cast<uint64_t>(kHistUnit) + h_q)) >> kHistShift;
    return v >= kCostMax ? kCostMax : static_cast<Cost>(v);
}

// Exact integer octile distance between two cells (dx, dy >= 0) in fixed-point Cost units.
inline Cost octile_cost(uint32_t dx, uint32_t dy) {
    const uint32_t mn = dx < dy ? dx : dy;
    const uint32_t mx = dx < dy ? dy : dx;
    const uint64_t v = static_cast<uint64_t>(mx - mn) * kCostUnit + static_cast<uint64_t>(mn) * kCostDiag;
    return v >= kCostMax ? kCostMax : static_cast<Cost>(v);
}

// Exact integer Chebyshev distance to a box [x0..x1] x [y0..y1] in Cost units.
inline Cost box_chebyshev_cost(int x, int y, int x0, int y0, int x1, int y1) {
    const uint32_t dx = static_cast<uint32_t>(x < x0 ? x0 - x : (x > x1 ? x - x1 : 0));
    const uint32_t dy = static_cast<uint32_t>(y < y0 ? y0 - y : (y > y1 ? y - y1 : 0));
    const uint64_t v = static_cast<uint64_t>(dx > dy ? dx : dy) * kCostUnit;
    return v >= kCostMax ? kCostMax : static_cast<Cost>(v);
}

// Exact integer octile distance to a box [x0..x1] x [y0..y1] in Cost units.
inline Cost box_octile_cost(int x, int y, int x0, int y0, int x1, int y1) {
    const uint32_t dx = static_cast<uint32_t>(x < x0 ? x0 - x : (x > x1 ? x - x1 : 0));
    const uint32_t dy = static_cast<uint32_t>(y < y0 ? y0 - y : (y > y1 ? y - y1 : 0));
    return octile_cost(dx, dy);
}

}  // namespace kr::detail
