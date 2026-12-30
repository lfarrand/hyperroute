// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal_scoped_kernels.hpp"

#import <Metal/Metal.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <unistd.h>

namespace kr::scoped {
namespace {
using U = std::uint32_t;
static_assert(sizeof(Segment) == 28 && sizeof(Stamp) == 28 && sizeof(Grid) == 20);

constexpr const char* compute_source = R"metal(
#include <metal_stdlib>
using namespace metal;
struct Segment { int ax, ay, bx, by; uint radius, net, layers; };

bool conflict(Segment a, Segment b) {
    long2 p(a.ax,a.ay), q(a.bx,a.by), r(b.ax,b.ay), s(b.bx,b.by);
    long gap = long(a.radius) + long(b.radius);
    return a.net != b.net && (a.layers & b.layers) &&
           all(min(p,q) <= max(r,s)+gap) && all(min(r,s) <= max(p,q)+gap);
}

// Class A. One threadgroup owns a row. Scan the ballot counts in SIMD
// order, never by atomic reservation order. Each lane writes its own rank.
kernel void compact(device const Segment* input [[buffer(0)]],
                    device uint* rows [[buffer(1)]], constant uint& n [[buffer(2)]],
                    uint u [[threadgroup_position_in_grid]], uint tid [[thread_index_in_threadgroup]],
                    uint lane [[thread_index_in_simdgroup]], uint simd [[simdgroup_index_in_threadgroup]],
                    uint groups [[simdgroups_per_threadgroup]], uint width [[threads_per_simdgroup]]) {
    threadgroup uint offsets[128];
    threadgroup uint count;
    if (!tid) count = 0;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (uint start=u+1; start<n; start+=128) {
        uint v = start + simd*width + lane;
        bool hit = v<n && conflict(input[u],input[v]);
        ulong mask = ulong(simd_ballot(hit));
        uint rank = simd_prefix_exclusive_sum(uint(hit));
        if (!lane) offsets[simd] = uint(popcount(mask));
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if (!tid) {
            for (uint i=0; i<groups; ++i) {
                uint size = offsets[i];
                offsets[i] = count;
                count += size;
            }
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if (hit) rows[u*n+1+offsets[simd]+rank] = v;
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if (!tid) rows[u*n] = count;
}

struct Stamp { int ax, ay, bx, by; uint radius, layers, shape; };
struct Grid { int x, y; uint pitch, width, height, stamps; };

// Differences of int32 coordinates have up to 32 magnitude bits. Each
// product fits ulong, but adding two products can require a 65th bit.
// Widen to unsigned BEFORE multiplication even for nonnegative operands.
bool positive_dot(long2 v, long2 w) {
    ulong x = ulong(abs(v.x))*abs(w.x), y = ulong(abs(v.y))*abs(w.y);
    bool nx = (v.x<0) != (w.x<0), ny = (v.y<0) != (w.y<0);
    if (nx == ny) return !nx && (x || y);
    return nx ? y>x : x>y;
}
bool disk(long2 d, ulong limit) {
    ulong x = ulong(abs(d.x))*abs(d.x);
    return x<=limit && ulong(abs(d.y))*abs(d.y)<=limit-x;
}
bool covers(Stamp s, long2 p) {
    long2 a(s.ax,s.ay), b(s.bx,s.by);
    if (s.shape == 1) return all(p>=min(a,b)) && all(p<=max(a,b));
    long2 v=b-a, w=p-a;
    ulong r2 = ulong(s.radius)*s.radius;
    if (!positive_dot(v,w)) return disk(w,r2);
    if (!positive_dot(-v,p-b)) return disk(p-b,r2);

    // Twice the triangle area is at most the enclosing int32 square's
    // area. Compare area^2 <= radius^2 * length^2, including both high words.
    ulong x = ulong(abs(v.x))*abs(w.y), y = ulong(abs(v.y))*abs(w.x);
    bool opposite = ((v.x<0)!=(w.y<0)) != ((v.y<0)!=(w.x<0));
    ulong area = opposite ? x+y : max(x,y)-min(x,y);
    ulong dx2 = ulong(abs(v.x))*abs(v.x), dy2 = ulong(abs(v.y))*abs(v.y);
    ulong len = dx2+dy2;
    ulong high = mulhi(len,r2);
    if (dy2 > ~dx2) {
        if (high > ~r2) return true; // RHS exceeds 128 bits
        high += r2;
    }
    ulong lhs = mulhi(area,area);
    return lhs == high ? area*area <= len*r2 : lhs < high;
}

// Class A. Two lanes per cell cover disjoint stamps of the same 8x8 tile.
kernel void raster(device const Stamp* stamps [[buffer(0)]], device uint* out [[buffer(1)]],
                   constant Grid& g [[buffer(2)]], uint2 tile [[threadgroup_position_in_grid]],
                   uint tid [[thread_index_in_threadgroup]]) {
    threadgroup atomic_uint layers[64];
    uint cell = tid%64;
    uint2 xy = tile*8+uint2(cell%8,cell/8);
    bool valid = xy.x<g.width && xy.y<g.height;
    if (tid<64) atomic_store_explicit(layers+cell,0,memory_order_relaxed);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (valid) {
        long2 p = long2(g.x,g.y)+long2(xy)*long(g.pitch);
        uint bits = 0;
        for (ulong i=tid/64; i<g.stamps; i+=2)
            if (covers(stamps[i],p)) bits |= stamps[i].layers;
        atomic_fetch_or_explicit(layers+cell,bits,memory_order_relaxed);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (valid && tid<64)
        out[xy.y*g.width+xy.x] = atomic_load_explicit(layers+cell,memory_order_relaxed);
}
)metal";

constexpr const char* ray_source = R"metal(
#include <metal_stdlib>
#include <metal_raytracing>
using namespace metal;
using namespace metal::raytracing;

struct Hit { bool accept [[accept_intersection]]; float t [[distance]]; };

// Class B. Record every candidate and reject the intersection so the
// intersector never shortens the ray. Duplicate visits are harmless.
[[intersection(bounding_box)]]
Hit collect(uint primitive [[primitive_id]], ray_data uint& base [[payload]],
            device atomic_uint* words [[buffer(0)]]) {
    atomic_fetch_or_explicit(words+base+primitive/32,1u<<(primitive%32),memory_order_relaxed);
    return {false,0.f};
}
struct Segment { int ax, ay, bx, by; uint radius, net, layers; };
kernel void trace(primitive_acceleration_structure scene [[buffer(0)]],
                  intersection_function_table<> table [[buffer(1)]],
                  device const Segment* queries [[buffer(2)]], constant uint& stride [[buffer(3)]],
                  uint i [[thread_position_in_grid]]) {
    Segment q = queries[i];
    float2 a(q.ax,q.ay), b(q.bx,q.by);
    // Nonzero z keeps point queries valid. The box spans the whole ray in z.
    ray r(float3(a,0.f),float3(b-a,1.f),0.f,1.f);
    metal::raytracing::intersector<> tracer;
    tracer.assume_geometry_type(geometry_type::bounding_box);
    uint base = i*stride;
    tracer.intersect(r,scene,table,base);
}
)metal";

using Pipeline = id<MTLComputePipelineState>;
using Buffer = id<MTLBuffer>;
using Command = id<MTLCommandBuffer>;

void require(bool ok, const char* why, NSError* error = nil) {
    if (!ok) throw std::runtime_error(error ? error.localizedDescription.UTF8String : why);
}

struct Runtime {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue;
    Pipeline graph, raster, trace;
    id<MTLFunctionHandle> collector;
    Probe info;

    Runtime() {
        @autoreleasepool {
            try {
                require(device != nil, "no Metal device");
                info.name = device.name.UTF8String;
                info.driver = NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String;
                info.unified = device.hasUnifiedMemory;
                info.apple7 = [device supportsFamily:MTLGPUFamilyApple7];
                info.apple8 = [device supportsFamily:MTLGPUFamilyApple8];
                info.apple9 = [device supportsFamily:MTLGPUFamilyApple9];
                info.raytracing = device.supportsRaytracing;
                info.max_threads = device.maxThreadsPerThreadgroup.width;
                info.shared_bytes = device.maxThreadgroupMemoryLength;
                info.max_buffer = device.maxBufferLength;
                queue = [device newCommandQueue];
                require(queue && info.apple7 && info.unified, "requires unified Apple7 or later");
                auto library = [&](const char* source) {
                    NSError* error = nil;
                    auto lib = [device newLibraryWithSource:@(source) options:nil error:&error];
                    require(lib != nil, "MSL compilation failed", error);
                    return lib;
                };
                auto lib = library(compute_source);
                auto compute = [&](NSString* name) {
                    NSError* error = nil;
                    auto p = [device newComputePipelineStateWithFunction:[lib newFunctionWithName:name]
                                                                    error:&error];
                    require(p.maxTotalThreadsPerThreadgroup >= 128, "unsupported compute pipeline", error);
                    return p;
                };
                graph = compute(@"compact");
                raster = compute(@"raster");
                info.simd_width = graph.threadExecutionWidth;
                info.compute_ready = info.simd_width > 0 && info.simd_width <= 64 && 128 % info.simd_width == 0;
                // Apple9 introduced hardware traversal. Earlier families may emulate the API.
                if (!info.apple9 || !info.raytracing) return;
                auto rays = library(ray_source);
                auto fn = [rays newFunctionWithName:@"collect"];
                auto descriptor = [MTLComputePipelineDescriptor new];
                descriptor.computeFunction = [rays newFunctionWithName:@"trace"];
                descriptor.linkedFunctions = [MTLLinkedFunctions new];
                descriptor.linkedFunctions.functions = @[fn];
                NSError* error = nil;
                trace = [device newComputePipelineStateWithDescriptor:descriptor options:MTLPipelineOptionNone
                                                          reflection:nil error:&error];
                collector = [trace functionHandleWithFunction:fn];
                require(collector != nil, "intersection pipeline failed", error);
                info.ray_ready = true;
            } catch (const std::runtime_error& e) {
                info.error = e.what();
            }
        }
    }

    Buffer shared(std::size_t bytes) const {
        require(bytes <= info.max_buffer, "Metal buffer limit");
        auto buffer = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        require(buffer != nil, "Metal allocation failed");
        return buffer;
    }

    // Borrow whole pages through completion. Ordinary vectors can end on
    // another allocation's page, so copy only such inputs to shared storage.
    template<class T>
    Buffer input(std::span<const T> values) const {
        const auto bytes = values.size_bytes();
        const auto page = getpagesize();
        if (bytes <= info.max_buffer && bytes % page == 0 && std::uintptr_t(values.data()) % page == 0) {
            auto borrowed = [device newBufferWithBytesNoCopy:const_cast<T*>(values.data()) length:bytes
                                                    options:MTLResourceStorageModeShared deallocator:nil];
            if (borrowed) return borrowed;
        }
        auto copy = shared(bytes);
        std::memcpy(copy.contents, values.data(), bytes);
        return copy;
    }

    static void complete(Command command) {
        [command commit];
        [command waitUntilCompleted];
        require(command.status == MTLCommandBufferStatusCompleted, "Metal command failed", command.error);
    }

    void compute(Pipeline pipeline, Buffer in, Buffer out, const void* params, std::size_t size,
                 MTLSize groups) const {
        auto command = [queue commandBuffer];
        auto encoder = [command computeCommandEncoder];
        require(encoder != nil, "no compute encoder");
        [encoder setComputePipelineState:pipeline];
        [encoder setBuffer:in offset:0 atIndex:0];
        [encoder setBuffer:out offset:0 atIndex:1];
        [encoder setBytes:params length:size atIndex:2];
        [encoder dispatchThreadgroups:groups threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
        [encoder endEncoding];
        complete(command);
    }

    Pairs conflicts(std::span<const Segment> segments) const {
        const U n = static_cast<U>(segments.size());
        // One count and up to n-1 indices per row. Bound temporary storage
        // at 256 MiB and keep shader row offsets representable.
        require(n <= 8192, "conflict scratch limit");
        auto rows = shared(sizeof(U) * n * n);
        compute(graph, input(segments), rows, &n, sizeof(n), MTLSizeMake(n, 1, 1));
        Pairs out;
        for (U i = 0; i < n; ++i) {
            auto row = static_cast<const U*>(rows.contents) + i * n;
            require(*row < n - i, "invalid Metal row count");
            for (U j = 1; j <= *row; ++j) out.push_back({i, row[j]});
        }
        return out;
    }

    Cells occupancy(Grid g, std::span<const Stamp> stamps) const {
        struct { Grid grid; U count; } params{g, static_cast<U>(stamps.size())};
        const auto count = std::size_t(g.width) * g.height;
        auto out = shared(count * sizeof(U));
        compute(raster, input(stamps), out, &params, sizeof(params),
                MTLSizeMake((std::size_t(g.width)+7)/8, (std::size_t(g.height)+7)/8, 1));
        auto cells = static_cast<const U*>(out.contents);
        return Cells(cells, cells + count);
    }

    Pairs filter(std::span<const Segment> queries, std::span<const Segment> copper) const {
        const U stride = static_cast<U>((copper.size() + 31) / 32);
        const auto count = queries.size() * stride;
        require(count <= UINT32_MAX, "ray bitset index overflow");
        auto words = shared(count * sizeof(U));
        std::memset(words.contents, 0, words.length);
        auto boxes = shared(copper.size() * sizeof(MTLAxisAlignedBoundingBox));
        U max_radius = 0;
        for (const auto& q : queries) max_radius = std::max(max_radius, q.radius);
        for (std::size_t i = 0; i < copper.size(); ++i) {
            auto s = copper[i];
            // The largest expanded coordinate is below 2^34 nm (float ULP
            // <= 1024 nm). Pad both sides for conversion and ray arithmetic.
            // The exhaustive class B gate remains authoritative.
            const auto pad = std::int64_t(s.radius) + max_radius + 8192;
            auto& box = static_cast<MTLAxisAlignedBoundingBox*>(boxes.contents)[i];
            box.min = MTLPackedFloat3Make(float(std::min(s.a.x,s.b.x)-pad),
                                          float(std::min(s.a.y,s.b.y)-pad), -1);
            box.max = MTLPackedFloat3Make(float(std::max(s.a.x,s.b.x)+pad),
                                          float(std::max(s.a.y,s.b.y)+pad), 2);
        }
        auto geometry = [MTLAccelerationStructureBoundingBoxGeometryDescriptor descriptor];
        geometry.boundingBoxBuffer = boxes;
        geometry.boundingBoxCount = copper.size();
        geometry.boundingBoxStride = sizeof(MTLAxisAlignedBoundingBox);
        geometry.opaque = NO;
        auto descriptor = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        descriptor.geometryDescriptors = @[geometry];
        auto sizes = [device accelerationStructureSizesWithDescriptor:descriptor];
        auto scene = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
        auto scratch = [device newBufferWithLength:std::max<NSUInteger>(1, sizes.buildScratchBufferSize)
                                            options:MTLResourceStorageModePrivate];
        auto table_desc = [MTLIntersectionFunctionTableDescriptor new];
        table_desc.functionCount = 1;
        auto table = [trace newIntersectionFunctionTableWithDescriptor:table_desc];
        require(scene && scratch && table, "acceleration structure allocation failed");
        [table setFunction:collector atIndex:0];
        [table setBuffer:words offset:0 atIndex:0];
        auto rays = input(queries);
        auto command = [queue commandBuffer];
        auto build = [command accelerationStructureCommandEncoder];
        require(build != nil, "no acceleration structure encoder");
        [build buildAccelerationStructure:scene descriptor:descriptor scratchBuffer:scratch scratchBufferOffset:0];
        [build endEncoding];
        auto encoder = [command computeCommandEncoder];
        require(encoder != nil, "no ray encoder");
        [encoder setComputePipelineState:trace];
        [encoder setAccelerationStructure:scene atBufferIndex:0];
        [encoder setIntersectionFunctionTable:table atBufferIndex:1];
        [encoder useResource:words usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        [encoder setBuffer:rays offset:0 atIndex:2];
        [encoder setBytes:&stride length:sizeof(stride) atIndex:3];
        [encoder dispatchThreads:MTLSizeMake(queries.size(), 1, 1)
           threadsPerThreadgroup:MTLSizeMake(trace.threadExecutionWidth, 1, 1)];
        [encoder endEncoding];
        complete(command);

        Pairs out;
        const auto bits = static_cast<const U*>(words.contents);
        for (std::size_t i = 0; i < count; ++i)
            for (U mask = bits[i]; mask; mask &= mask - 1)
                out.push_back({U(i / stride), U((i % stride) * 32 + std::countr_zero(mask))});
        return out;
    }
};

const Runtime& runtime() {
    static const Runtime gpu;
    return gpu;
}
}  // namespace

Probe probe() { return runtime().info; }

Trial detail::dispatch(const Batch& b) {
    @autoreleasepool {
        const Runtime& gpu = runtime();
        Trial t;
        t.error = gpu.info.error;
        try {
            if (gpu.info.compute_ready && b.candidates.size() > 1) {
                t.edges = gpu.conflicts(b.candidates);
                t.graph = true;
            }
            if (gpu.info.compute_ready && b.grid.width && b.grid.height && !b.stamps.empty()) {
                t.cells = gpu.occupancy(b.grid, b.stamps);
                t.raster = true;
            }
            if (gpu.info.ray_ready && !b.queries.empty() && !b.copper.empty()) {
                t.candidates = gpu.filter(b.queries, b.copper);
                t.traversal = true;
            }
        } catch (const std::runtime_error& e) {
            t.error = e.what();
        }
        return t;
    }
}
}  // namespace kr::scoped
