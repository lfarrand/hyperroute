// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal_explain_unrouted.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <type_traits>

namespace kr::metal_explain::detail {
namespace {
// Each threadgroup is one SIMD group and owns both snapshots of its wave.
// Bit 0 follows legal cells, bit 1 also crosses foreign copper. The upper
// nibble holds the two passability bits. Nothing writes a neighbour's mark.
constexpr char source[] = R"msl(
#include <metal_stdlib>
using namespace metal;
struct Cell { int owner; uint obstacle; int gap; uint idx, pads; int net; };
struct Result { uint reached, ignoring_copper, count, blocker, gap; };
struct Shape { uint width, plane, n; };

inline uchar adjacent(threadgroup const uchar* marks, uint i, constant Shape& s) {
    uchar a = 0;
    if (i % s.width) a |= marks[i - 1];
    if (i % s.width + 1 < s.width) a |= marks[i + 1];
    if (i % s.plane >= s.width) a |= marks[i - s.width];
    if (i % s.plane < s.plane - s.width) a |= marks[i + s.width];
    if (i >= s.plane) a |= marks[i - s.plane];
    if (i < s.n - s.plane) a |= marks[i + s.plane];
    return a & 3;
}

kernel void explain_window(device const Cell* input [[buffer(0)]],
                           device Result* output [[buffer(1)]],
                           constant Shape& s [[buffer(2)]],
                           threadgroup uchar* scratch [[threadgroup(0)]],
                           uint job [[threadgroup_position_in_grid]],
                           uint lane [[thread_index_in_threadgroup]],
                           uint lanes [[threads_per_threadgroup]]) {
    device const Cell* cells = input + job * s.n;
    threadgroup uchar* prev = scratch;
    threadgroup uchar* next = scratch + s.n;
    for (uint i = lane; i < s.n; i += lanes) {
        Cell c = cells[i];
        uint allow = c.idx == UINT_MAX || c.owner == -1 ? 0 :
                     (c.owner == -2 || c.owner == c.net ? 3 : 2);
        prev[i] = (allow << 4) | ((c.pads & 1) ? allow : 0);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    bool changed;
    do {
        changed = false;
        for (uint i = lane; i < s.n; i += lanes) {
            uchar old = prev[i];
            uchar updated = old | ((old >> 4) & adjacent(prev, i, s));
            next[i] = updated;
            changed |= updated != old;
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        threadgroup uchar* tmp = prev;
        prev = next;
        next = tmp;
    } while (simd_any(changed));

    uint hit = 0, count = 0, obstacle = UINT_MAX, blocker = UINT_MAX, gapIndex = UINT_MAX;
    int owner = INT_MAX, gap = INT_MAX;
    for (uint i = lane; i < s.n; i += lanes) {
        Cell c = cells[i];
        if (c.pads & 2) hit |= prev[i] & 3;
        if (c.idx == UINT_MAX || (prev[i] & 16) || !((c.pads | adjacent(prev, i, s)) & 1)) continue;
        ++count;
        if (c.owner < owner || (c.owner == owner && (c.obstacle < obstacle ||
            (c.obstacle == obstacle && c.idx < blocker)))) {
            owner = c.owner;
            obstacle = c.obstacle;
            blocker = c.idx;
        }
        if (c.gap < gap || (c.gap == gap && c.idx < gapIndex)) {
            gap = c.gap;
            gapIndex = c.idx;
        }
    }
    // Reduce one key at a time. All lanes participate even for sentinel-valued IDs.
    int bestOwner = simd_min(owner);
    uint bestObstacle = simd_min(owner == bestOwner ? obstacle : UINT_MAX);
    uint bestCell = simd_min(owner == bestOwner && obstacle == bestObstacle ? blocker : UINT_MAX);
    int bestGap = simd_min(gap);
    uint tightest = simd_min(gap == bestGap ? gapIndex : UINT_MAX);
    uint reached = simd_or(hit);
    uint total = simd_sum(count);
    if (lane == 0) output[job] = Result{reached & 1, reached >> 1, total, bestCell, tightest};
}
)msl";

struct Packed {
    Cell cell;
    uint32_t idx, pads;
    int32_t net;
};
struct Shape { uint32_t width, plane, n; };
static_assert(sizeof(Packed) == 24 && sizeof(Result) == 20 && sizeof(Shape) == 12);
static_assert(std::is_trivially_copyable_v<Packed> && std::is_trivially_copyable_v<Result>);

struct Pipeline {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLComputePipelineState> state = nil;

    Pipeline() {
        NSError* error = nil;
        auto library = [device newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        auto function = [library newFunctionWithName:@"explain_window"];
        if (function) state = [device newComputePipelineStateWithFunction:function error:&error];
        if (error && !state) NSLog(@"Metal explanation unavailable: %@", error);
    }
};
}  // namespace

bool dispatch(const Grid& grid, const std::vector<Search>& requests, const ExplainBatch& batch,
              std::size_t byte_limit, std::vector<Result>& results) {
    @autoreleasepool {
        static const Pipeline gpu;
        const auto w = batch.window;
        const auto jobs = batch.indices.size();
        const auto plane = uint64_t(w.columns) * w.rows;
        // The CPU checked the volume against the caller's cap. Also enforce the
        // device limits, 32-bit shader offsets and aggregate shared-buffer budget.
        if (!gpu.state || !gpu.queue || plane > UINT32_MAX / uint32_t(w.layers)) return false;
        const Shape shape{uint32_t(w.columns), uint32_t(plane), uint32_t(plane * w.layers)};
        const auto scratch = 2ull * shape.n;
        const auto per_job = sizeof(Packed) * shape.n + sizeof(Result);
        if (scratch + gpu.state.staticThreadgroupMemoryLength > gpu.device.maxThreadgroupMemoryLength ||
            jobs > UINT32_MAX / shape.n || jobs > std::min(byte_limit, gpu.device.maxBufferLength) / per_job)
            return false;

        // Pack straight into the shared allocation. No staging buffer or blit.
        auto input = [gpu.device newBufferWithLength:jobs * shape.n * sizeof(Packed) options:MTLResourceStorageModeShared];
        auto output = [gpu.device newBufferWithLength:jobs * sizeof(Result) options:MTLResourceStorageModeShared];
        if (!input || !output) return false;
        for (std::size_t j = 0; j < jobs; ++j) {
            const auto& s = requests[batch.indices[j]];
            auto* cells = static_cast<Packed*>(input.contents) + j * shape.n;
            std::fill_n(cells, shape.n, Packed{{}, none, 0, s.net_id});
            for (int z = 0; z < s.size.layers; ++z)
                for (int y = 0; y < s.size.rows; ++y)
                    for (int x = 0; x < s.size.columns; ++x) {
                        auto idx = index(grid, s, x, y, z);
                        cells[z * shape.plane + y * shape.width + x] = {grid.cells[idx], idx, 0, s.net_id};
                    }
            auto padded = [&](uint32_t i) {
                const auto row = i / s.size.columns;
                return row / s.size.rows * shape.plane + row % s.size.rows * shape.width + i % s.size.columns;
            };
            for (auto i : s.sources) cells[padded(i)].pads |= 1;
            for (auto i : s.targets) cells[padded(i)].pads |= 2;
        }
        auto command = [gpu.queue commandBuffer];
        auto encoder = [command computeCommandEncoder];
        if (!encoder) return false;
        [encoder setComputePipelineState:gpu.state];
        [encoder setBuffer:input offset:0 atIndex:0];
        [encoder setBuffer:output offset:0 atIndex:1];
        [encoder setBytes:&shape length:sizeof(shape) atIndex:2];
        [encoder setThreadgroupMemoryLength:scratch atIndex:0];
        [encoder dispatchThreadgroups:MTLSizeMake(jobs, 1, 1)
                threadsPerThreadgroup:MTLSizeMake(gpu.state.threadExecutionWidth, 1, 1)];
        [encoder endEncoding];
        [command commit];
        [command waitUntilCompleted];
        if (command.status != MTLCommandBufferStatusCompleted) return false;
        auto* out = static_cast<const Result*>(output.contents);
        for (std::size_t j = 0; j < jobs; ++j) results[batch.indices[j]] = out[j];
        return true;
    }
}
}  // namespace kr::metal_explain::detail
