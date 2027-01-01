// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Compile this translation unit with -fobjc-arc.
#include "kr/studio_gpu_path_tracer.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

namespace kr::studio_detail {
id<MTLAccelerationStructure> studio_acceleration(id<MTLDevice>, id<MTLCommandQueue>, Bytes);
namespace {

constexpr char prelude[] = R"(
#include <metal_stdlib>
using namespace metal;
using V = float3;
using Word = ulong;
#define KR_DEVICE device
#define KR_THREAD thread
)";
constexpr char ray_query[] = R"(
#include <metal_raytracing>
using namespace metal::raytracing;
#define KR_SCENE primitive_acceleration_structure
Hit trace(KR_SCENE scene, device const Triangle* tris, Params p, V o, V d) {
    Hit hit{V{0,0,p.up}, 1e25f, 0xffffffffu, 0, 0};
    if (d.z*p.up < 0) {
        float t = (p.mat-o.z)/d.z;
        if (t > 0.01f) hit.t = t;
    }
    intersector<triangle_data> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    tracer.force_opacity(forced_opacity::opaque);
    auto q = tracer.intersect(ray(o,d,.01f,hit.t),scene);
    if (q.type == intersection_type::triangle) {
        float2 uv = q.triangle_barycentric_coord;
        hit = Hit{shading_normal(tris[q.primitive_id],uv.x,uv.y,d), q.distance, q.primitive_id, 0, 0};
    }
    return hit;
}
)";
constexpr char kernel[] = R"(
kernel void studio_sample(KR_SCENE nodes [[buffer(0)]],
                          device const Triangle* tris [[buffer(1)]],
                          constant Params& params [[buffer(2)]],
                          constant uint& offset [[buffer(3)]],
                          device float3* result [[buffer(4)]],
                          uint i [[thread_position_in_grid]]) {
    result[i] = sample_pixel(nodes, tris, params, offset+i);
}
)";

id<MTLBuffer> upload(id<MTLDevice> device, Bytes data) {
    if (data.empty()) return [device newBufferWithLength:16 options:MTLResourceStorageModeShared];
    if (data.size() > device.maxBufferLength) return nil;
    return [device newBufferWithBytes:data.data()
                               length:data.size()
                              options:MTLResourceStorageModeShared];
}

} // namespace

Dispatch make_metal_dispatch(const char* source, const char* sample, Bytes nodes, Bytes triangles, Bytes vertices,
                             std::uint32_t tile_pixels) {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device || ![device supportsFamily:MTLGPUFamilyApple7]) return {};
        auto queue = [device newCommandQueue];
        auto options = [MTLCompileOptions new];
        if (@available(macOS 15.0, *))
            options.mathMode = MTLMathModeSafe;
        else
            return {};
        id<MTLAccelerationStructure> acceleration = nil;
        if (device.supportsRaytracing && !vertices.empty())
            acceleration = studio_acceleration(device, queue, vertices);
        auto query = acceleration ? ray_query : "\n#define KR_SCENE device const Node*\n";
        NSString* program = [NSString stringWithFormat:@"%s%s%s%s%s", prelude, source, query, sample, kernel];
        NSError* error = nil;
        auto library = [device newLibraryWithSource:program options:options error:&error];
        if (!library) {
            NSLog(@"Studio kernel compilation failed: %@", error.localizedDescription);
            return {};
        }
        auto function = [library newFunctionWithName:@"studio_sample"];
        if (!function) return {};
        auto pipeline = [device newComputePipelineStateWithFunction:function error:&error];
        auto tree = acceleration ? nil : upload(device, nodes);
        auto faces = upload(device, triangles);
        struct alignas(16) Pixel {
            float x, y, z;
        };
        auto tile = std::min(tile_pixels, 1048576u);
        auto buffer = [device newBufferWithLength:tile * sizeof(Pixel)
                                          options:MTLResourceStorageModeShared];
        if (!pipeline || !queue || (!tree && !acceleration) || !faces || !buffer) return {};
        return [=](Bytes params, std::span<Vec3> image, const StudioCancel& cancel) {
            for (std::uint32_t offset = 0; offset < image.size(); offset += tile) {
                @autoreleasepool {
                    if (cancel && cancel()) return false;
                    auto count = std::min<std::size_t>(tile, image.size() - offset);
                    auto command = [queue commandBuffer];
                    auto encoder = [command computeCommandEncoder];
                    if (!encoder) return false;
                    [encoder setComputePipelineState:pipeline];
                    if (acceleration)
                        [encoder setAccelerationStructure:acceleration atBufferIndex:0];
                    else
                        [encoder setBuffer:tree offset:0 atIndex:0];
                    [encoder setBuffer:faces offset:0 atIndex:1];
                    [encoder setBytes:params.data() length:params.size() atIndex:2];
                    [encoder setBytes:&offset length:sizeof(offset) atIndex:3];
                    [encoder setBuffer:buffer offset:0 atIndex:4];
                    [encoder dispatchThreads:MTLSizeMake(count, 1, 1)
                        threadsPerThreadgroup:MTLSizeMake(pipeline.threadExecutionWidth, 1, 1)];
                    [encoder endEncoding];
                    [command commit];
                    [command waitUntilCompleted];
                    if (command.status != MTLCommandBufferStatusCompleted || (cancel && cancel()))
                        return false;
                    const auto* pixels = static_cast<const Pixel*>(buffer.contents);
                    for (std::size_t i = 0; i < count; ++i) {
                        auto c = pixels[i];
                        image[offset + i] = {c.x, c.y, c.z};
                    }
                }
            }
            return true;
        };
    }
}

} // namespace kr::studio_detail
