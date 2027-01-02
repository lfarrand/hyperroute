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
#include <initializer_list>
#include <optional>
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
        uint last = base + count - 1;
        atomic_fetch_max_explicit(args, last / 32 + 1, memory_order_relaxed);
        // Words 4 and 5 hold the ICB range {location = 0, command count}.
        atomic_fetch_max_explicit(args + 5, last / 4096 + 1, memory_order_relaxed);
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

// Each ICB command owns 4096 compacted indices. The last block has sentinel
// padding. Only integer addition is shared between commands.
kernel void occupy(device const Candidate* candidates [[buffer(0)]],
                   device const uint* indices [[buffer(1)]],
                   device const uchar* hits [[buffer(2)]],
                   device atomic_uint* cells [[buffer(3)]],
                   uint t [[thread_position_in_grid]]) {
    uint i = indices[t];
    if (i != 0xffffffffu && hits[i])
        atomic_fetch_add_explicit(cells + candidates[i].a, 1u, memory_order_relaxed);
}

kernel void features(device const uint* cells [[buffer(0)]],
                     device half* tile [[buffer(1)]],
                     uint i [[thread_position_in_grid]]) {
    tile[i] = half(cells[i] != 0);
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

Pipeline pipeline(id<MTLLibrary> lib, NSString* name, bool indirect = false) {
    NSError* error = nil;
    auto fn = checked([lib newFunctionWithName:name]);
    auto* desc = [MTLComputePipelineDescriptor new];
    desc.computeFunction = fn;
    desc.supportIndirectCommandBuffers = indirect;
    auto state = [lib.device newComputePipelineStateWithDescriptor:desc options:MTLPipelineOptionNone
                                                       reflection:nil error:&error];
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
        if (!device)
            return {};
        unsigned highest = 0;
        bool metal4 = false, has_residency = false;
        for (unsigned family = 7; family <= 10; ++family)
            if ([device supportsFamily:static_cast<MTLGPUFamily>(1000 + family)])
                highest = family;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *))
            metal4 = [device supportsFamily:MTLGPUFamilyMetal4];
#endif
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
        if (@available(macOS 15.0, *))
            has_residency = residency(device) != nil;
#endif
        auto info = capabilities(highest, metal4, has_residency, device.supportsRaytracing);
        info.name = device.name.UTF8String;
        return info;
    }
}

namespace {
constexpr auto untracked = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
constexpr NSUInteger range_offset = 4 * sizeof(std::uint32_t);
constexpr NSUInteger block = 4096;

Buffer pack(id<MTLDevice> device, const Tile& values) {
    auto storage = buffer(device, values.size() * sizeof(__fp16), nullptr, untracked);
    std::copy(values.begin(), values.end(), static_cast<__fp16*>(storage.contents));
    return storage;
}

Pipeline projection(id<MTLDevice> device, bool tensor) {
    auto lib = compile(device, tensor ? @(tensor_source) : @(matrix_source), tensor);
    return pipeline(lib, @"projection");
}

struct Kernels {
    Pipeline compact, resolve, occupy, features, dense;
    NSUInteger width;
    Kernels(id<MTLDevice> device, bool tensor) {
        auto lib = compile(device, @(source));
        compact = pipeline(lib, @"compact");
        resolve = pipeline(lib, @"resolve");
        occupy = pipeline(lib, @"occupy", true);
        features = pipeline(lib, @"features");
        dense = projection(device, tensor);
        width = dense.threadExecutionWidth * (tensor ? 1 : 4);
    }
};

// A caller can submit consecutive batches without recompiling its pipelines.
// Each thread owns its cache. Never mix objects from two default devices.
const Kernels& cached_kernels(id<MTLDevice> device, bool tensor) {
    thread_local std::optional<Kernels> cache[2];
    auto& entry = cache[tensor ? 1 : 0];
    if (!entry || entry->compact.device != device)
        entry.emplace(device, tensor);
    return *entry;
}

struct Work {
    Buffer candidates, indices, args, boxes, hits, cells, tile, scores;
    id<MTLIndirectCommandBuffer> commands;
    NSUInteger count;

    Work(id<MTLDevice> device, const Kernels& kernels, Wave wave) {
        count = wave.candidates.size();
        const auto blocks = (count + block - 1) / block;
        const std::uint32_t initial[] = {0, 1, 1, 0, 0, 0};
        candidates = buffer(device, wave.candidates.size_bytes(), wave.candidates.data(), untracked);
        indices = buffer(device, blocks * block * sizeof(std::uint32_t), nullptr, untracked);
        std::memset(indices.contents, 0xff, indices.length);
        args = buffer(device, sizeof(initial), initial, untracked);
        boxes = buffer(device, wave.boxes.size_bytes(), wave.boxes.data(), untracked);
        hits = buffer(device, count, nullptr, untracked);
        cells = buffer(device, std::max<std::size_t>(256, wave.boxes.size()) * sizeof(std::uint32_t),
                       nullptr, untracked);
        std::memset(hits.contents, 0, hits.length);
        std::memset(cells.contents, 0, cells.length);
        tile = buffer(device, 256 * sizeof(__fp16), nullptr, untracked);
        scores = buffer(device, sizeof(Tile), nullptr, untracked);

        auto* d = [MTLIndirectCommandBufferDescriptor new];
        d.commandTypes = MTLIndirectCommandTypeConcurrentDispatch;
        d.inheritBuffers = NO;
        d.inheritPipelineState = NO;
        d.maxKernelBufferBindCount = 4;
        commands = checked([device newIndirectCommandBufferWithDescriptor:d maxCommandCount:blocks
                                                                 options:MTLResourceStorageModeShared]);
        for (NSUInteger k = 0; k < blocks; ++k) {
            auto op = [commands indirectComputeCommandAtIndex:k];
            [op setComputePipelineState:kernels.occupy];
            [op setKernelBuffer:candidates offset:0 atIndex:0];
            [op setKernelBuffer:indices offset:k * block * sizeof(std::uint32_t) atIndex:1];
            [op setKernelBuffer:hits offset:0 atIndex:2];
            [op setKernelBuffer:cells offset:0 atIndex:3];
            [op concurrentDispatchThreadgroups:MTLSizeMake(block / 128, 1, 1)
                         threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
        }
    }
};

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
id<MTLResidencySet> resident(id<MTLDevice> device, const std::vector<Work>& work,
                             Buffer weights) API_AVAILABLE(macos(15.0)) {
    auto set = checked(residency(device));
    [set addAllocation:weights];
    for (const auto& w : work) {
        for (Buffer b : {w.candidates, w.indices, w.args, w.boxes, w.hits, w.cells, w.tile, w.scores})
            [set addAllocation:b];
        [set addAllocation:w.commands];
    }
    [set commit];
    return set;
}
#endif

void fenced_batch(id<MTLDevice> device, const Kernels& k, const std::vector<Work>& work,
                  Buffer weights, bool use_residency) {
    auto queue = checked([device newCommandQueue]);
    auto cmd = checked([queue commandBuffer]);
    auto event = checked([device newEvent]);
    auto fence = checked([device newFence]);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
    if (@available(macOS 15.0, *))
        if (use_residency)
            [cmd useResidencySet:resident(device, work, weights)];
#else
    (void)use_residency;
#endif
    std::uint64_t sequence = 0;
    for (const auto& w : work) {
        auto stage = [&](Pipeline state, std::initializer_list<Buffer> buffers) {
            auto enc = checked([cmd computeCommandEncoder]);
            if (state != k.compact)
                [enc waitForFence:fence];
            [enc setComputePipelineState:state];
            NSUInteger slot = 0;
            for (Buffer b : buffers)
                [enc setBuffer:b offset:0 atIndex:slot++];
            return enc;
        };
        auto done = [&](id<MTLComputeCommandEncoder> enc) {
            [enc updateFence:fence];
            [enc endEncoding];
        };
        auto enc = stage(k.compact, {w.candidates, w.indices, w.args});
        [enc dispatchThreads:MTLSizeMake(w.count, 1, 1) threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
        done(enc);
        enc = stage(k.resolve, {w.candidates, w.indices, w.args, w.boxes, w.hits});
        [enc dispatchThreadgroupsWithIndirectBuffer:w.args indirectBufferOffset:0
                             threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        done(enc);
        enc = checked([cmd computeCommandEncoder]);
        [enc waitForFence:fence];
        for (Buffer b : {w.candidates, w.indices, w.hits})
            [enc useResource:b usage:MTLResourceUsageRead];
        [enc useResource:w.cells usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        [enc executeCommandsInBuffer:w.commands indirectBuffer:w.args indirectBufferOffset:range_offset];
        done(enc);
        enc = stage(k.features, {w.cells, w.tile});
        [enc dispatchThreads:MTLSizeMake(256, 1, 1) threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
        [enc endEncoding];
        [cmd encodeSignalEvent:event value:++sequence];
        [cmd encodeWaitForEvent:event value:sequence];
        enc = checked([cmd computeCommandEncoder]);
        [enc setComputePipelineState:k.dense];
        [enc setBuffer:w.tile offset:0 atIndex:0];
        [enc setBuffer:weights offset:0 atIndex:1];
        [enc setBuffer:w.scores offset:0 atIndex:2];
        [enc dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(k.width, 1, 1)];
        [enc endEncoding];
    }
    finish(cmd);
}

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
void metal4_batch(id<MTLDevice> device, const Kernels& k, const std::vector<Work>& work,
                  Buffer weights) API_AVAILABLE(macos(26.0)) {
    // The preceding batch on this thread has completed and reset its arena.
    struct Context {
        id<MTL4CommandQueue> queue;
        id<MTL4CommandAllocator> allocator;
    };
    thread_local Context context{};
    if (context.allocator.device != device)
        context = {checked([device newMTL4CommandQueue]), checked([device newCommandAllocator])};
    auto queue = context.queue;
    auto allocator = context.allocator;
    auto cmd = checked([device newCommandBuffer]);
    auto set = resident(device, work, weights);
    struct Reset {
        id<MTL4CommandAllocator> arena;
        ~Reset() { [arena reset]; }
    };
    auto* desc = [MTL4ArgumentTableDescriptor new];
    desc.maxBufferBindCount = 5;
    auto table = checked([device newArgumentTableWithDescriptor:desc error:nil]);
    Reset reset{allocator};
    [cmd beginCommandBufferWithAllocator:allocator];
    [cmd useResidencySet:set];
    auto enc = checked([cmd computeCommandEncoder]);
    auto bind = [&](Pipeline state, std::initializer_list<Buffer> buffers) {
        [enc setComputePipelineState:state];
        NSUInteger slot = 0;
        for (Buffer b : buffers)
            [table setAddress:b.gpuAddress atIndex:slot++];
        [enc setArgumentTable:table];
    };
    auto barrier = [&] {
        [enc barrierAfterEncoderStages:MTLStageDispatch beforeEncoderStages:MTLStageDispatch
                     visibilityOptions:MTL4VisibilityOptionDevice];
    };
    for (const auto& w : work) {
        bind(k.compact, {w.candidates, w.indices, w.args});
        [enc dispatchThreads:MTLSizeMake(w.count, 1, 1) threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
        barrier();
        bind(k.resolve, {w.candidates, w.indices, w.args, w.boxes, w.hits});
        [enc dispatchThreadgroupsWithIndirectBuffer:w.args.gpuAddress
                             threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        barrier();
        [enc executeCommandsInBuffer:w.commands indirectBuffer:w.args.gpuAddress + range_offset];
        barrier();
        bind(k.features, {w.cells, w.tile});
        [enc dispatchThreads:MTLSizeMake(256, 1, 1) threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
        barrier();
        bind(k.dense, {w.tile, weights, w.scores});
        [enc dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(k.width, 1, 1)];
    }
    [enc endEncoding];
    [cmd endCommandBuffer];
    auto signal = dispatch_semaphore_create(0);
    __block NSError* error = nil;
    auto* options = [MTL4CommitOptions new];
    [options addFeedbackHandler:^(id<MTL4CommitFeedback> feedback) {
        error = feedback.error;
        dispatch_semaphore_signal(signal);
    }];
    id<MTL4CommandBuffer> buffers[] = {cmd};
    [queue commit:buffers count:1 options:options];
    dispatch_semaphore_wait(signal, DISPATCH_TIME_FOREVER);
    if (error)
        throw std::runtime_error(error.localizedDescription.UTF8String);
}
#endif

BatchResult submit(std::span<const Wave> waves, const Tile& weights, Timeline path,
                   bool tensor, bool use_residency) {
    @autoreleasepool {
        auto device = checked(MTLCreateSystemDefaultDevice());
        const auto& kernels = cached_kernels(device, tensor);
        auto packed = pack(device, weights);
        std::vector<Work> work;
        work.reserve(waves.size());
        for (const auto& wave : waves)
            if (!wave.candidates.empty())
                work.emplace_back(device, kernels, wave);
        if (work.empty())
            return detail::scalar_waves(waves, weights);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *)) {
            if (path == Timeline::metal4)
                metal4_batch(device, kernels, work, packed);
        } else {
            path = Timeline::fenced;
        }
#else
        path = Timeline::fenced;
#endif
        if (path == Timeline::fenced)
            fenced_batch(device, kernels, work, packed, use_residency);
        BatchResult batch{path, tensor, {}};
        auto it = work.begin();
        for (const auto& wave : waves) {
            auto& result = batch.waves.emplace_back();
            result.cells.resize(wave.boxes.size());
            if (wave.candidates.empty())
                continue;
            const auto& w = *it++;
            auto hits = static_cast<const std::uint8_t*>(w.hits.contents);
            for (std::size_t i = 0; i < w.count; ++i)
                if (hits[i])
                    result.edges.push_back({wave.candidates[i].a, wave.candidates[i].b});
            std::memcpy(result.cells.data(), w.cells.contents, result.cells.size() * sizeof(std::uint32_t));
            std::memcpy(result.scores.data(), w.scores.contents, sizeof(Tile));
        }
        return batch;
    }
}
} // namespace

BatchResult score_waves(std::span<const Wave> waves, const Tile& weights, Timeline ceiling) {
    if (ceiling == Timeline::cpu || waves.empty())
        return detail::scalar_waves(waves, weights);
    for (const auto& wave : waves)
        detail::validate_candidates(wave.boxes, wave.candidates);
    const auto info = probe();
    auto path = select_timeline(info, ceiling);
    bool tensor = info.cooperative_tensor;
    while (path != Timeline::cpu) {
        try {
            return submit(waves, weights, path, tensor, info.residency);
        } catch (const std::runtime_error&) {
            if (tensor)
                tensor = false;
            else
                path = path == Timeline::metal4 ? Timeline::fenced : Timeline::cpu;
        }
    }
    return detail::scalar_waves(waves, weights);
}

Edges compact_edges(std::span<const Box> boxes, std::span<const Candidate> candidates) {
    const Wave wave{boxes, candidates};
    auto batch = score_waves({&wave, 1}, {});
    return std::move(batch.waves.front().edges);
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

static std::vector<Snapshot> metal_series(std::span<const Scene> scenes, Rebuild audit) {
    @autoreleasepool {
        auto device = checked(MTLCreateSystemDefaultDevice());
        auto queue = checked([device newCommandQueue]);
        auto lib = compile(device, [@(source) stringByAppendingString:@(query_source)]);
        auto kernel = pipeline(lib, @"pairs");
        const auto n = scenes.front().size();
        const unsigned stride = (n + 31) / 32;
        auto boxes = buffer(device, n * sizeof(Box));
        auto updated = buffer(device, n * stride * sizeof(std::uint32_t));
        Buffer fresh = audit == Rebuild::verify ? buffer(device, updated.length) : nil;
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
        Buffer build = fresh ? buffer(device, sizes.buildScratchBufferSize) : nil;
        std::vector<Snapshot> out;
        for (const auto& scene : scenes) {
            @autoreleasepool {
                std::memcpy(boxes.contents, scene.data(), boxes.length);
                bounds(scene, geometry.boundingBoxBuffer);
                Tree rebuilt = nil;
                if (fresh)
                    rebuilt = checked([device newAccelerationStructureWithSize:sizes.accelerationStructureSize]);
                auto cmd = checked([queue commandBuffer]);
                auto enc = checked([cmd accelerationStructureCommandEncoder]);
                if (out.empty())
                    [enc buildAccelerationStructure:persistent descriptor:desc
                                      scratchBuffer:scratch scratchBufferOffset:0];
                else
                    [enc refitAccelerationStructure:persistent descriptor:desc destination:nil
                                      scratchBuffer:scratch scratchBufferOffset:0];
                if (rebuilt)
                    [enc buildAccelerationStructure:rebuilt descriptor:desc
                                      scratchBuffer:build scratchBufferOffset:0];
                [enc endEncoding];
                encode_query(cmd, kernel, persistent, boxes, updated, stride, n);
                if (rebuilt)
                    encode_query(cmd, kernel, rebuilt, boxes, fresh, stride, n);
                finish(cmd);
                auto& row = out.emplace_back();
                row.refitted = collect(updated, stride, n);
                if (rebuilt)
                    row.rebuilt = collect(fresh, stride, n);
            }
        }
        return out;
    }
}

std::vector<Snapshot> refit_series(std::span<const Scene> scenes, Traversal* used, Refit mode, Rebuild audit) {
    detail::validate_series(scenes);
    if (used)
        *used = Traversal::software;
    if (scenes.empty() || scenes.front().empty())
        return std::vector<Snapshot>(scenes.size());
    const auto info = probe();
    if (info.hardware_refit || (mode == Refit::allow_emulation && info.raytracing)) {
        try {
            auto out = metal_series(scenes, audit);
            if (used)
                *used = info.hardware_refit ? Traversal::hardware : Traversal::metal_query;
            return out;
        } catch (const std::runtime_error&) {
            // A failed refit invalidates the whole persistent tree.
        }
    }
    return detail::software_series(scenes, audit);
}

static Tile metal_project(const Tile& a, const Tile& b, bool tensor) {
    @autoreleasepool {
        auto device = checked(MTLCreateSystemDefaultDevice());
        auto kernel = projection(device, tensor);
        auto left = pack(device, a), right = pack(device, b);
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

Tile project(const Tile& a, const Tile& b, Projection mode, Projection* used) {
    const auto info = probe();
    if (info.simdgroup_matrix && mode != Projection::cpu) {
        bool tensor = info.cooperative_tensor && mode != Projection::simdgroup;
        for (;;) {
            try {
                auto result = metal_project(a, b, tensor);
                if (used)
                    *used = tensor ? Projection::cooperative : Projection::simdgroup;
                return result;
            } catch (const std::runtime_error&) {
                if (!tensor)
                    break;
                tensor = false;
            }
        }
    }
    if (used)
        *used = Projection::cpu;
    return detail::scalar_project(a, b);
}
} // namespace kr::cq
#endif
