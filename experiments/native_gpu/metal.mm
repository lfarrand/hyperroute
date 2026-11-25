// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "plugin.hpp"
#include <stdexcept>

namespace {
using namespace kr::gpu;
constexpr const char* source = R"(
#include <metal_stdlib>
using namespace metal;
struct Cell { float history; uint occupancy; };
kernel void prices(device const Cell* cells [[buffer(0)]], device float* out [[buffer(1)]],
                   constant float& pressure [[buffer(2)]], constant uint& n [[buffer(3)]],
                   uint i [[thread_position_in_grid]]) {
    if (i >= n) return;
    const float base = 1.0f + cells[i].history;
    const uint occ = cells[i].occupancy;
    out[i] = occ == 0 ? base : base * (1.0f + pressure * float(occ));
}
)";
struct Metal {
    id<MTLDevice> device;
    id<MTLComputePipelineState> pipeline;
    id<MTLCommandQueue> queue;
    id<MTLCommandBuffer> work;
    id<MTLBuffer> input, output;
    void init(unsigned capacity, Queue& result) {
        @autoreleasepool {
            device = MTLCreateSystemDefaultDevice();
            if (!device || ![device supportsFamily:MTLGPUFamilyApple1])
                throw std::runtime_error("Apple GPU unavailable");
            MTLCompileOptions* opts = [MTLCompileOptions new];
            opts.fastMathEnabled = NO;
            NSError* error = nil;
            auto lib = [device newLibraryWithSource:[NSString stringWithUTF8String:source] options:opts error:&error];
            if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
            pipeline = [device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"prices"] error:&error];
            if (!pipeline) throw std::runtime_error(error.localizedDescription.UTF8String);
            queue = [device newCommandQueue];
            input = [device newBufferWithLength:capacity*sizeof(Cell) options:MTLResourceStorageModeShared];
            output = [device newBufferWithLength:capacity*sizeof(float) options:MTLResourceStorageModeShared];
            if (!queue || !input || !output) throw std::runtime_error("Metal allocation failed");
            result.integrated = device.hasUnifiedMemory;
            result.input = static_cast<Cell*>(input.contents);
            result.output = static_cast<const float*>(output.contents);
            std::snprintf(result.device,sizeof(result.device),"%s", device.name.UTF8String);
        }
    }
    bool submit(unsigned n, float pressure) {
        @autoreleasepool {
            work = [queue commandBuffer];
            auto enc = [work computeCommandEncoder];
            if (!enc) return false;
            [enc setComputePipelineState:pipeline];
            [enc setBuffer:input offset:0 atIndex:0];
            [enc setBuffer:output offset:0 atIndex:1];
            [enc setBytes:&pressure length:sizeof(pressure) atIndex:2];
            [enc setBytes:&n length:sizeof(n) atIndex:3];
            NSUInteger width = MIN(256u, pipeline.maxTotalThreadsPerThreadgroup);
            [enc dispatchThreadgroups:MTLSizeMake((n+width-1)/width,1,1)
                threadsPerThreadgroup:MTLSizeMake(width,1,1)];
            [enc endEncoding];
            [work commit];
            return true;
        }
    }
    int poll() {
        const auto status = work.status;
        return status == MTLCommandBufferStatusError ? -1 : int(status == MTLCommandBufferStatusCompleted);
    }
    ~Metal() { [work waitUntilCompleted]; }
};
}
extern "C" HR_GPU_EXPORT bool hr_open_gpu_v1(unsigned n, kr::gpu::Queue* q, char* error, unsigned size) noexcept {
    return kr::gpu::open_driver<Metal>(n,q,error,size);
}
