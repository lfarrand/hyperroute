// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
namespace indexed_search {
struct Window {
    unsigned base, count, width, height, heap_base, trace_base, trace_cap, steps;
    int near_squared;
    float via, bends[72], step[32];
};
struct Cell { unsigned flags; float heuristic, track_cost, via_cost; unsigned seed_bits; };
struct Node { float g; unsigned parent, dir, since, expanded, slot; };
struct Result { unsigned taken, edge, path_size, status, fingerprint, packed_offset; };
}
