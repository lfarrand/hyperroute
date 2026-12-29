// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>

#include "gpu_placer_internal.hpp"

#include <cstring>
#include <stdexcept>

namespace kr::grid_placement {
namespace {

constexpr const char* shader = R"metal(
#include <metal_stdlib>
using namespace metal;

struct Step {
    uint count, inputBase, outputBase;
    float gamma, densityWeight, stepSize;
    float2 extent;
};

float2 center(uint cell, float2 extent) {
    return (float2(cell % 16, cell / 16) + 0.5) * (extent / 16.0f);
}

float deposit(float2 delta, float4 shape, float area) {
    float2 d = delta / shape.zw;
    return area * exp(-0.5 * dot(d, d));
}

float2 pinPosition(device const float4* data, uint pin, uint base) {
    float4 p = data[pin];
    return data[base + uint(p.z)].xy + p.xy;
}

// Use a separate shift for each exponential sum to prevent overflow.
float2 wireGradient(device const float4* data, float4 link, uint base, float gamma) {
    float2 at = pinPosition(data, uint(link.x), base);
    float2 lo = at, hi = at;
    for (uint j = uint(link.y); j < uint(link.z); ++j) {
        float2 p = pinPosition(data, j, base);
        lo = min(lo, p);
        hi = max(hi, p);
    }
    float2 positive = float2(0), negative = float2(0);
    for (uint j = uint(link.y); j < uint(link.z); ++j) {
        float2 p = pinPosition(data, j, base);
        positive += exp((p - hi) / gamma);
        negative += exp((lo - p) / gamma);
    }
    return link.w * (exp((at - hi) / gamma) / positive - exp((lo - at) / gamma) / negative);
}

// Each start has a private density grid. A single lane owns each sum and
// traverses the parts, pins and cells in index order.
kernel void place_grid(device float4* data [[buffer(0)]], constant Step& s [[buffer(1)]],
                       uint group [[threadgroup_position_in_grid]],
                       uint lane [[thread_index_in_threadgroup]]) {
    threadgroup float2 density[256];
    uint start = group * s.count;
    uint base = s.inputBase + start;
    for (uint cell = lane; cell < 256; cell += 64) {
        float2 sum = float2(0);
        for (uint i = 0; i < s.count; ++i) {
            float4 shape = data[2*i], part = data[2*i+1];
            float2 delta = center(cell, s.extent) - data[base+i].xy - shape.xy;
            sum[uint(part.z)] += deposit(delta, shape, part.w);
        }
        density[cell] = sum;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (uint i = lane; i < s.count; i += 64) {
        float4 pos = data[base+i];
        if (pos.z != 0.0) {
            float4 shape = data[2*i], part = data[2*i+1];
            float2 gradient = float2(0);
            for (uint j = uint(part.x); j < uint(part.y); ++j)
                gradient += wireGradient(data, data[j], base, s.gamma);
            // Differentiate half the sum of the squares of the cell densities.
            for (uint cell = 0; cell < 256; ++cell) {
                float2 delta = center(cell, s.extent) - pos.xy - shape.xy;
                float scale = s.densityWeight * density[cell][uint(part.z)] * deposit(delta, shape, part.w);
                gradient += scale * delta / (shape.zw * shape.zw);
            }
            pos.xy = clamp(pos.xy - s.stepSize * gradient / max(1.0f, length(gradient)), float2(0), s.extent);
        }
        data[s.outputBase+start+i] = pos;
    }
}
)metal";

id<MTLComputePipelineState> make_pipeline(id<MTLDevice> device) {
    MTLCompileOptions* options = [MTLCompileOptions new];
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
    if (@available(macOS 15.0, *)) {
        options.mathMode = MTLMathModeSafe;
        options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;
    } else {
        throw std::runtime_error("Safe Metal placement requires macOS 15 or later with this SDK.");
    }
#else
    options.fastMathEnabled = NO;
#endif
    NSError* error = nil;
    auto library = [device newLibraryWithSource:[NSString stringWithUTF8String:shader] options:options error:&error];
    if (!library) throw std::runtime_error(error.localizedDescription.UTF8String);
    auto function = [library newFunctionWithName:@"place_grid"];
    if (!function) throw std::runtime_error("Missing Metal placement kernel.");
    auto pipeline = [device newComputePipelineStateWithFunction:function error:&error];
    if (!pipeline) throw std::runtime_error(error.localizedDescription.UTF8String);
    return pipeline;
}

}  // namespace

void metal(Data& data, Step& step, const GpuPlacerOptions& options, GpuPlacerResult& result) {
    @autoreleasepool {
        auto device = MTLCreateSystemDefaultDevice();
        if (!device || (!options.device.empty() && options.device != device.name.UTF8String))
            throw std::runtime_error("No matching default Metal device.");
        const auto bytes = data.size() * sizeof(Record);
        if (bytes > device.maxBufferLength) throw std::runtime_error("The grid buffer is too large.");
        auto pipeline = make_pipeline(device);
        auto buffer = [device newBufferWithBytes:data.data() length:bytes options:MTLResourceStorageModeShared];
        auto queue = [device newCommandQueue];
        auto command = [queue commandBuffer];
        auto encoder = [command computeCommandEncoder];
        if (!buffer || !encoder) throw std::runtime_error("Metal placement allocation failed.");
        [encoder setComputePipelineState:pipeline];
        [encoder setBuffer:buffer offset:0 atIndex:0];
        // A serial encoder orders the alternating input and output ranges. Leave
        // the original CPU data and offsets intact until all steps succeed.
        Step current = step;
        iterate(current, options.placement.max_global_iters, [&](const Step& parameters) {
            [encoder setBytes:&parameters length:sizeof(Step) atIndex:1];
            [encoder dispatchThreadgroups:MTLSizeMake(options.starts, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        });
        [encoder endEncoding];
        [command commit];
        [command waitUntilCompleted];
        if (command.status != MTLCommandBufferStatusCompleted)
            throw std::runtime_error("Metal placement did not complete.");
        std::memcpy(data.data(), buffer.contents, bytes);
        step = current;
        result.device = device.name.UTF8String;
        result.driver = NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String;
        result.variant = "metal-grid-lse";
    }
}

}  // namespace kr::grid_placement
