// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Compile with ARC. All device work is synchronous at the public API boundary.
#include "kr/metal4_timeline_bvh_refit.hpp"

#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace kr::cq {
namespace {
using Buffer = id<MTLBuffer>;
using Command = id<MTLCommandBuffer>;
using Pipeline = id<MTLComputePipelineState>;
using Tree = id<MTLAccelerationStructure>;
static_assert(sizeof(Box) == 20 && sizeof(Candidate) == 12);
static_assert(sizeof(MTLDispatchThreadgroupsIndirectArguments) == 12);

constexpr auto source = R"msl(
#include <metal_stdlib>
using namespace metal;
struct Box { int left, bottom, right, top, layer; };
struct Candidate { uint a, b, active; };
bool overlaps(Box a, Box b) {
    return a.layer == b.layer && a.left <= b.right && b.left <= a.right &&
           a.bottom <= b.top && b.bottom <= a.top;
}

// One contiguous reservation per active SIMD group. The first three words
// are MTLDispatchThreadgroupsIndirectArguments. The fourth is the exact tail.
kernel void compact(device const Candidate* candidates [[buffer(0)]],
                    device uint* indices [[buffer(1)]],
                    device atomic_uint* args [[buffer(2)]],
                    uint i [[thread_position_in_grid]]) {
    bool active = candidates[i].active != 0;
    uint rank = simd_prefix_exclusive_sum(uint(active));
    uint count = popcount(ulong(simd_ballot(active)));
    uint base = 0;
    if (simd_is_first() && count) {
        base = atomic_fetch_add_explicit(args + 3, count, memory_order_relaxed);
        atomic_fetch_max_explicit(args, (base + count - 1) / 32 + 1, memory_order_relaxed);
    }
    base = simd_broadcast_first(base);
    if (active) indices[base + rank] = i;
}

kernel void resolve(device const Candidate* candidates [[buffer(0)]],
                    device const uint* indices [[buffer(1)]],
                    device const uint* args [[buffer(2)]],
                    device const Box* boxes [[buffer(3)]],
                    device uchar* hits [[buffer(4)]],
                    uint t [[thread_position_in_grid]]) {
    if (t >= args[3]) return;
    uint i = indices[t];
    Candidate c = candidates[i];
    hits[i] = c.a != c.b && overlaps(boxes[c.a], boxes[c.b]);
}
)msl";

constexpr auto query_source = R"msl(
#include <metal_raytracing>
using namespace metal::raytracing;
kernel void pairs(primitive_acceleration_structure tree [[buffer(0)]],
                  device const Box* boxes [[buffer(1)]],
                  device uint* rows [[buffer(2)]],
                  constant uint& stride [[buffer(3)]],
                  uint i [[thread_position_in_grid]]) {
    Box a = boxes[i];
    ray r(float3(a.left - 1, a.bottom, a.layer), float3(1, 0, 0), 0.0f,
          float(a.right - a.left + 2));
    intersection_params params;
    params.assume_geometry_type(geometry_type::bounding_box);
    intersection_query<> q;
    q.reset(r, tree, params);
    // Never commit a nearest hit. Traverse every candidate. Each thread
    // owns one row and repeated visits to a primitive are idempotent.
    while (q.next()) {
        uint j = q.get_candidate_primitive_id();
        if (i < j && overlaps(a, boxes[j]))
            rows[i * stride + j / 32] |= 1u << (j % 32);
    }
}
)msl";

constexpr auto matrix_source = R"msl(
#include <metal_stdlib>
#include <metal_simdgroup_matrix>
using namespace metal;
kernel void projection(device const half* a [[buffer(0)]],
                       device const half* b [[buffer(1)]],
                       device float* c [[buffer(2)]],
                       uint group [[simdgroup_index_in_threadgroup]]) {
    uint row = 8 * (group / 2), col = 8 * (group % 2);
    simdgroup_float8x8 sum = make_filled_simdgroup_matrix<float, 8, 8>(0.0f);
    for (uint k = 0; k < 16; k += 8) {
        simdgroup_half8x8 x, y;
        simdgroup_load(x, a + 16 * row + k, 16);
        simdgroup_load(y, b + 16 * k + col, 16);
        simdgroup_multiply_accumulate(sum, x, y, sum);
    }
    simdgroup_store(sum, c + 16 * row + col, 16);
}
)msl";

constexpr auto tensor_source = R"msl(
#include <metal_stdlib>
#include <metal_tensor>
#include <MetalPerformancePrimitives/MetalPerformancePrimitives.h>
using namespace metal;
using namespace mpp;
kernel void projection(device half* a [[buffer(0)]], device half* b [[buffer(1)]],
                       device float* c [[buffer(2)]]) {
    using shape = dextents<int, 2>;
    tensor<device half, shape, tensor_inline> x(a, shape(16,16)), y(b, shape(16,16));
    tensor<device float, shape, tensor_inline> z(c, shape(16,16));
    constexpr auto desc = tensor_ops::matmul2d_descriptor(16, 16, 16);
    tensor_ops::matmul2d<desc, execution_simdgroup> op;
    auto result = op.get_destination_cooperative_tensor<decltype(x), decltype(y), float>();
    op.run(x, y, result);
    result.store(z);
}
)msl";

template<class T>
T checked(T object, NSError* error = nil) {
    if (!object)
        throw std::runtime_error(error ? error.localizedDescription.UTF8String : "Metal resource unavailable");
    return object;
}

id<MTLLibrary> compile(id<MTLDevice> device, NSString* code, bool tensor = false) {
    auto* options = [MTLCompileOptions new];
    options.languageVersion = MTLLanguageVersion3_0;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (@available(macOS 26.0, *))
        if (tensor)
            options.languageVersion = MTLLanguageVersion4_0;
#else
    (void)tensor;
#endif
    NSError* error = nil;
    auto lib = [device newLibraryWithSource:code options:options error:&error];
    return checked(lib, error);
}

Pipeline pipeline(id<MTLLibrary> lib, NSString* name) {
    NSError* error = nil;
    auto fn = checked([lib newFunctionWithName:name]);
    auto state = [lib.device newComputePipelineStateWithFunction:fn error:&error];
    return checked(state, error);
}

Buffer buffer(id<MTLDevice> device, NSUInteger length, const void* data = nullptr,
              MTLResourceOptions flags = MTLResourceStorageModeShared) {
    auto b = checked([device newBufferWithLength:length options:flags]);
    if (data)
        std::memcpy(b.contents, data, length);
    return b;
}

void finish(Command cmd) {
    [cmd commit];
    [cmd waitUntilCompleted];
    if (cmd.status != MTLCommandBufferStatusCompleted)
        throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String
                                           : "Metal command did not complete");
}

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
id<MTLResidencySet> residency(id<MTLDevice> device) API_AVAILABLE(macos(15.0)) {
    return [device newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:nil];
}
#endif
} // namespace

Device probe() {
    @autoreleasepool {
        auto device = MTLCreateSystemDefaultDevice();
        Device info;
        if (!device)
            return info;
        info.name = device.name.UTF8String;
        for (unsigned family = 7; family <= 10; ++family)
            if ([device supportsFamily:static_cast<MTLGPUFamily>(1000 + family)])
                info.apple_family = family;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *))
            info.metal4 = [device supportsFamily:MTLGPUFamilyMetal4];
#endif
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
        if (@available(macOS 15.0, *))
            info.residency = residency(device) != nil;
#endif
        info.raytracing = device.supportsRaytracing;
        info.simdgroup_matrix = info.apple_family >= 7;
        info.cooperative_tensor = info.metal4 && info.apple_family >= 10;
        return info;
    }
}

Edges compact_edges(std::span<const Box> boxes, std::span<const Candidate> candidates) {
    detail::validate_candidates(boxes, candidates);
    if (candidates.empty())
        return {};
    @autoreleasepool {
        auto device = checked(MTLCreateSystemDefaultDevice());
        auto lib = compile(device, @(source));
        auto compact = pipeline(lib, @"compact");
        auto resolve = pipeline(lib, @"resolve");
        auto queue = checked([device newCommandQueue]);
        auto cmd = checked([queue commandBuffer]);
        auto fence = checked([device newFence]);
        constexpr auto flags = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
        const std::uint32_t initial[] = {0, 1, 1, 0};
        const auto n = candidates.size();
        Buffer inputs[] = {
            buffer(device, candidates.size_bytes(), candidates.data(), flags),
            buffer(device, n * sizeof(std::uint32_t), nullptr, flags),
            buffer(device, sizeof(initial), initial, flags),
            buffer(device, boxes.size_bytes(), boxes.data(), flags),
            buffer(device, n, nullptr, flags)
        };
        std::memset(inputs[4].contents, 0, n);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
        if (@available(macOS 15.0, *)) {
            if (auto set = residency(device)) {
                for (auto b : inputs)
                    [set addAllocation:b];
                [set commit];
                [cmd useResidencySet:set];
            }
        }
#endif
        auto first = checked([cmd computeCommandEncoder]);
        [first setComputePipelineState:compact];
        for (unsigned i = 0; i < 3; ++i)
            [first setBuffer:inputs[i] offset:0 atIndex:i];
        [first dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
        [first updateFence:fence];
        [first endEncoding];

        auto second = checked([cmd computeCommandEncoder]);
        [second waitForFence:fence];
        [second setComputePipelineState:resolve];
        for (unsigned i = 0; i < 5; ++i)
            [second setBuffer:inputs[i] offset:0 atIndex:i];
        [second dispatchThreadgroupsWithIndirectBuffer:inputs[2] indirectBufferOffset:0
                                threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        [second endEncoding];
        finish(cmd);

        // Restore input order independently of reservation order on the GPU.
        Edges out;
        auto hits = static_cast<const std::uint8_t*>(inputs[4].contents);
        for (std::size_t i = 0; i < n; ++i)
            if (hits[i])
                out.push_back({candidates[i].a, candidates[i].b});
        return out;
    }
}

namespace {
void encode_query(Command cmd, Pipeline kernel, Tree tree, Buffer boxes, Buffer rows,
                  std::uint32_t stride, std::size_t count) {
    std::memset(rows.contents, 0, rows.length);
    auto enc = checked([cmd computeCommandEncoder]);
    [enc setComputePipelineState:kernel];
    [enc setAccelerationStructure:tree atBufferIndex:0];
    [enc setBuffer:boxes offset:0 atIndex:1];
    [enc setBuffer:rows offset:0 atIndex:2];
    [enc setBytes:&stride length:sizeof(stride) atIndex:3];
    [enc dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    [enc endEncoding];
}

Edges collect(Buffer rows, unsigned stride, unsigned count) {
    auto words = static_cast<const std::uint32_t*>(rows.contents);
    Edges out;
    for (unsigned i = 0; i < count; ++i)
        for (unsigned j = 0; j < stride; ++j)
            for (auto bits = words[i * stride + j]; bits; bits &= bits - 1)
                out.push_back({i, j * 32 + std::countr_zero(bits)});
    return out;
}

void bounds(const Scene& boxes, Buffer dest) {
    // Cast at the querying segment's bottom. If its top reaches a second
    // segment, that bottom is at least second.bottom - max_height. Pad by
    // one unit to turn closed integer ties into interior floating-point hits.
    int height = 0;
    for (auto b : boxes)
        height = std::max(height, b.top - b.bottom);
    auto dst = static_cast<MTLAxisAlignedBoundingBox*>(dest.contents);
    for (auto b : boxes) {
        auto lo = MTLPackedFloat3Make(b.left - 1, b.bottom - height - 1, b.layer - 0.5f);
        auto hi = MTLPackedFloat3Make(b.right + 1, b.top + 1, b.layer + 0.5f);
        *dst++ = MTLAxisAlignedBoundingBox(lo, hi);
    }
}
} // namespace

std::vector<Snapshot> refit_series(std::span<const Scene> scenes) {
    detail::validate_series(scenes);
    if (scenes.empty() || scenes.front().empty())
        return std::vector<Snapshot>(scenes.size());
    @autoreleasepool {
        auto device = checked(MTLCreateSystemDefaultDevice());
        if (!device.supportsRaytracing)
            throw std::runtime_error("Metal ray tracing unavailable");
        auto queue = checked([device newCommandQueue]);
        auto lib = compile(device, [@(source) stringByAppendingString:@(query_source)]);
        auto kernel = pipeline(lib, @"pairs");
        const auto n = scenes.front().size();
        const unsigned stride = (n + 31) / 32;
        auto boxes = buffer(device, n * sizeof(Box));
        auto updated = buffer(device, n * stride * sizeof(std::uint32_t));
        auto fresh = buffer(device, updated.length);
        auto* geometry = [MTLAccelerationStructureBoundingBoxGeometryDescriptor descriptor];
        geometry.boundingBoxCount = n;
        geometry.boundingBoxStride = sizeof(MTLAxisAlignedBoundingBox);
        geometry.boundingBoxBuffer = buffer(device, n * geometry.boundingBoxStride);
        geometry.opaque = NO;
        auto* desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        desc.usage = MTLAccelerationStructureUsageRefit;
        desc.geometryDescriptors = @[geometry];
        auto sizes = [device accelerationStructureSizesWithDescriptor:desc];
        auto persistent = checked([device newAccelerationStructureWithSize:sizes.accelerationStructureSize]);
        auto scratch = buffer(device, std::max(sizes.buildScratchBufferSize, sizes.refitScratchBufferSize));
        auto build = buffer(device, sizes.buildScratchBufferSize);
        std::vector<Snapshot> out;
        for (const auto& scene : scenes) {
            @autoreleasepool {
                std::memcpy(boxes.contents, scene.data(), boxes.length);
                bounds(scene, geometry.boundingBoxBuffer);
                auto rebuilt = checked([device newAccelerationStructureWithSize:sizes.accelerationStructureSize]);
                auto cmd = checked([queue commandBuffer]);
                auto enc = checked([cmd accelerationStructureCommandEncoder]);
                if (out.empty())
                    [enc buildAccelerationStructure:persistent descriptor:desc
                                      scratchBuffer:scratch scratchBufferOffset:0];
                else
                    [enc refitAccelerationStructure:persistent descriptor:desc destination:nil
                                      scratchBuffer:scratch scratchBufferOffset:0];
                [enc buildAccelerationStructure:rebuilt descriptor:desc
                                  scratchBuffer:build scratchBufferOffset:0];
                [enc endEncoding];
                encode_query(cmd, kernel, persistent, boxes, updated, stride, n);
                encode_query(cmd, kernel, rebuilt, boxes, fresh, stride, n);
                finish(cmd);
                out.push_back({collect(updated, stride, n), collect(fresh, stride, n)});
            }
        }
        return out;
    }
}

Tile project(const Tile& a, const Tile& b, Projection mode) {
    @autoreleasepool {
        auto device = checked(MTLCreateSystemDefaultDevice());
        const auto info = probe();
        const bool tensor = mode == Projection::cooperative ||
                            (mode == Projection::automatic && info.cooperative_tensor);
        if (tensor && !info.metal4)
            throw std::runtime_error("cooperative projection requires Metal 4");
        auto lib = compile(device, tensor ? @(tensor_source) : @(matrix_source), tensor);
        auto kernel = pipeline(lib, @"projection");
        auto pack = [&](const Tile& values) {
            auto storage = buffer(device, values.size() * sizeof(_Float16));
            std::copy(values.begin(), values.end(), static_cast<_Float16*>(storage.contents));
            return storage;
        };
        auto left = pack(a), right = pack(b);
        auto result = buffer(device, sizeof(Tile));
        auto queue = checked([device newCommandQueue]);
        auto cmd = checked([queue commandBuffer]);
        auto enc = checked([cmd computeCommandEncoder]);
        [enc setComputePipelineState:kernel];
        [enc setBuffer:left offset:0 atIndex:0];
        [enc setBuffer:right offset:0 atIndex:1];
        [enc setBuffer:result offset:0 atIndex:2];
        [enc dispatchThreadgroups:MTLSizeMake(1, 1, 1)
            threadsPerThreadgroup:MTLSizeMake(kernel.threadExecutionWidth * (tensor ? 1 : 4), 1, 1)];
        [enc endEncoding];
        finish(cmd);
        Tile out;
        std::memcpy(out.data(), result.contents, sizeof(out));
        return out;
    }
}
} // namespace kr::cq
#endif
