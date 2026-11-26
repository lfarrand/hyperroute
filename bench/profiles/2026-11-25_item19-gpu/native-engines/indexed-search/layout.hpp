// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
namespace indexed_search {
#ifdef HR_INDEXED_LAZY_STATE
// One bit per cell position owned by a lane, padded at the right end of each row.
#ifdef __HIPCC__
__host__ __device__
#endif
inline unsigned visited_words_per_lane(unsigned width, unsigned rows) {
    return (((width + 31) / 32) * rows + 63) / 64;
}
#endif
#if defined(HR_INDEXED_SEED_LIST) && !defined(HR_INDEXED_LAZY_STATE)
#error "Sparse seed lists require on-demand state initialization"
#endif
#if defined(HR_INDEXED_PREDICT_LANE) && !defined(HR_INDEXED_PACKED_MIN)
#error "Lane prediction uses the packed minimum as its fallback"
#endif
struct Seed { unsigned node, cost_bits; };
struct Window {
    unsigned base, count, width, height, heap_base, trace_base, trace_cap, steps;
    int near_squared;
    float via, bends[72], step[32];
#ifdef HR_INDEXED_SEED_LIST
    unsigned seed_offsets[33];
#endif
};
struct Cell {
    unsigned flags;
    float heuristic, track_cost, via_cost;
#ifndef HR_INDEXED_SEED_LIST
    unsigned seed_bits;
#endif
};
struct Node { float g; unsigned parent, dir, since, expanded, slot; };
struct Result { unsigned taken, edge, path_size, status, fingerprint, packed_offset; };
}
