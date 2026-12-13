// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;
namespace indexed_search {
using Key = ulong;
constant uint missing = 0xffffffffu;
inline uint float_bits(float f) { return as_type<uint>(f); }
inline float bits_float(uint u) { return as_type<float>(u); }
inline uint wave_min(uint u) { return simd_min(u); }
inline bool wave_any(bool b) { return simd_any(b); }
inline uint wave_first(uint u) { return simd_broadcast_first(u); }
#ifdef HR_INDEXED_PREDICT_LANE
inline uint wave_read(uint u, uint lane) { return simd_shuffle(u, ushort(lane)); }
#endif
inline void wave_barrier() { simdgroup_barrier(mem_flags::mem_device); }
}
#define HR_DEVICE
#define GLOBAL device
#define PRIVATE thread
#include "search_core.hpp"
using namespace indexed_search;
kernel void route(device const Window* windows [[buffer(0)]], device const Cell* cells [[buffer(1)]],
                  device Node* state [[buffer(2)]], device Key* heaps [[buffer(3)]],
                  device Key* traces [[buffer(4)]], device uint* paths [[buffer(5)]],
                  device Result* results [[buffer(6)]], uint3 group [[threadgroup_position_in_grid]],
#ifdef HR_INDEXED_SEED_LIST
                  device const Seed* seeds [[buffer(7)]],
#endif
                  uint lane [[thread_index_in_simdgroup]]) {
#ifndef HR_INDEXED_SEED_LIST
    device const Seed* seeds = nullptr;
#endif
    search_window<true>(windows, cells, state, heaps, traces, paths, results, group.x, lane, seeds);
}
