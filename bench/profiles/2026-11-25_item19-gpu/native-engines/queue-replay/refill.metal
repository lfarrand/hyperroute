// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;

constant uint lanes = 64;
constant uint bins = 65;

static ulong reduce_min(threadgroup ulong* shared, uint lane, ulong value) {
    shared[lane] = value;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (uint step = lanes / 2; step; step /= 2) {
        if (lane < step) shared[lane] = min(shared[lane], shared[lane + step]);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    return shared[0];
}

kernel void tile_min(device const ulong* keys [[buffer(0)]], constant uint& n [[buffer(1)]],
                     device ulong* minima [[buffer(2)]], uint lane [[thread_index_in_threadgroup]],
                     uint group [[threadgroup_position_in_grid]]) {
    threadgroup ulong shared[64];
    uint i = group * lanes + lane;
    ulong val = i < n ? keys[i] : ~0ul;
    ulong reduced = reduce_min(shared, lane, val);
    if (lane == 0) minima[group] = reduced;
}

kernel void final_min(device const ulong* minima [[buffer(0)]], constant uint& groups [[buffer(1)]],
                      device ulong* pivot [[buffer(2)]], uint lane [[thread_index_in_threadgroup]]) {
    threadgroup ulong shared[64];
    ulong val = ~0ul;
    for (uint i = lane; i < groups; i += lanes) val = min(val, minima[i]);
    ulong reduced = reduce_min(shared, lane, val);
    if (lane == 0) pivot[0] = reduced;
}

kernel void classify(device const ulong* keys [[buffer(0)]], constant uint& n [[buffer(1)]],
                     device const ulong* pivot [[buffer(2)]], device uint* local_tags [[buffer(3)]],
                     device uint* offsets [[buffer(4)]], uint lane [[thread_index_in_threadgroup]],
                     uint group [[threadgroup_position_in_grid]], uint groups [[threadgroups_per_grid]]) {
    threadgroup uint tags[64];
    threadgroup atomic_uint counts[65];
    for (uint b = lane; b < bins; b += lanes) atomic_store_explicit(&counts[b], 0u, memory_order_relaxed);
    uint i = group * lanes + lane;
    uint bin = bins;  // padded lanes do not enter a real bucket
    if (i < n) {
        ulong delta = keys[i] ^ pivot[0];
        uint hi = uint(delta >> 32), lo = uint(delta);
        bin = hi ? 64u - clz(hi) : 32u - clz(lo);
    }
    tags[lane] = bin;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (i < n) {
        atomic_fetch_add_explicit(&counts[bin], 1u, memory_order_relaxed);
        uint rank = 0;
        for (uint j = 0; j < lane; ++j) rank += tags[j] == bin;
        local_tags[i] = bin * lanes + rank;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (uint b = lane; b < bins; b += lanes)
        offsets[b * groups + group] = atomic_load_explicit(&counts[b], memory_order_relaxed);
}

// One workgroup per destination. Convert per-tile counts to exclusive offsets in tile order.
kernel void prefix(device uint* offsets [[buffer(0)]], constant uint& groups [[buffer(1)]],
                   device uint* totals [[buffer(2)]], uint lane [[thread_index_in_threadgroup]],
                   uint bin [[threadgroup_position_in_grid]]) {
    threadgroup uint sums[64];
    uint width = (groups + lanes - 1) / lanes;
    uint begin = lane * width, end = min(begin + width, groups);
    device uint* row = offsets + bin * groups;
    uint sum = 0;
    for (uint i = begin; i < end; ++i) sum += row[i];
    sums[lane] = sum;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (uint step = 1; step < lanes; step *= 2) {
        uint prev = lane >= step ? sums[lane - step] : 0u;
        threadgroup_barrier(mem_flags::mem_threadgroup);
        sums[lane] += prev;
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if (lane == lanes - 1) totals[bin] = sums[lane];
    uint start = sums[lane] - sum;
    for (uint i = begin; i < end; ++i) {
        uint count = row[i];
        row[i] = start;
        start += count;
    }
}

kernel void scatter(device const ulong* keys [[buffer(0)]], constant uint& n [[buffer(1)]],
                    device const uint* tags [[buffer(2)]], device const uint* offsets [[buffer(3)]],
                    device const uint* totals [[buffer(4)]], device ulong* output [[buffer(5)]],
                    uint lane [[thread_index_in_threadgroup]], uint group [[threadgroup_position_in_grid]],
                    uint groups [[threadgroups_per_grid]]) {
    threadgroup uint base[65];
    for (uint b = lane; b < bins; b += lanes) {
        uint start = 0;
        for (uint k = 0; k < b; ++k) start += totals[k];
        base[b] = start;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    uint i = group * lanes + lane;
    if (i >= n) return;
    uint tag = tags[i], bin = tag / lanes;
    uint out = base[bin] + offsets[bin * groups + group] + tag % lanes;
    // The first minimum in original order is the pop. Further equal keys remain in bin zero.
    if (out) output[out - 1] = keys[i];
}
