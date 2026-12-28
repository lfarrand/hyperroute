// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "plugin.hpp"
#include <cstring>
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
    #pragma clang fp contract(off)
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
#ifdef KR_NATIVE_GPU_PROFILE
    unsigned launches{}, samples{};
    bool sample_pending{};
    double kernel_ms{};
    void collect_sample() {
        if (!sample_pending || work.status != MTLCommandBufferStatusCompleted) return;
        kernel_ms += 1000.0 * (work.GPUEndTime - work.GPUStartTime);
        ++samples;
        sample_pending = false;
    }
#endif
    void select(Device& result) {
        @autoreleasepool {
            device = MTLCreateSystemDefaultDevice();
            if (!device || ![device supportsFamily:MTLGPUFamilyApple1])
                throw std::runtime_error("Apple GPU unavailable");
            std::snprintf(result.name,sizeof(result.name),"%s",device.name.UTF8String);
            // Metal has no driver version of its own. The driver is a part of macOS.
            std::snprintf(result.driver,sizeof(result.driver),"macOS %s",
                          NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String);
            auto& flags = result.flags;
            flags.unified_memory = flag(device.hasUnifiedMemory);
            flags.max_buffer_bytes = device.maxBufferLength;
            // supportsRaytracing is also true where the API runs without ray hardware.
            // The hardware starts with family Apple9 (M3), which older SDKs do not name.
            constexpr auto apple9 = static_cast<MTLGPUFamily>(1009);
            flags.ray_traversal = flag(device.supportsRaytracing && [device supportsFamily:apple9]);
            flags.int64 = Flag::Yes;
            // The language has no double. It gives a 64-bit atomic minimum and maximum without a
            // return value. The compiler of macOS 27.3 refuses a 64-bit atomic add and
            // compare-exchange, although Apple's feature tables list them from family Apple9.
            flags.atomics64 = Flag::No;
            flags.float64 = Flag::No;
        }
    }
    void init(unsigned capacity, const char* variant, Queue& result) {
        if (std::strcmp(variant, "metal-shared") != 0) throw std::runtime_error("unknown Metal variant");
        Device selected;
        select(selected);
        @autoreleasepool {
            MTLCompileOptions* opts = [MTLCompileOptions new];
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
            if (@available(macOS 15.0, *)) {
                opts.mathMode = MTLMathModeSafe;
                opts.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;
            } else
#endif
            {
                opts.fastMathEnabled = NO;
            }
            NSError* error = nil;
            auto lib = [device newLibraryWithSource:[NSString stringWithUTF8String:source] options:opts error:&error];
            if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
            pipeline = [device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"prices"] error:&error];
            if (!pipeline) throw std::runtime_error(error.localizedDescription.UTF8String);
            queue = [device newCommandQueue];
            input = [device newBufferWithLength:capacity*sizeof(Cell) options:MTLResourceStorageModeShared];
            output = [device newBufferWithLength:capacity*sizeof(float) options:MTLResourceStorageModeShared];
            if (!queue || !input || !output) throw std::runtime_error("Metal allocation failed");
            result.input = static_cast<Cell*>(input.contents);
            result.output = static_cast<const float*>(output.contents);
        }
    }
    bool submit(unsigned n, float pressure) {
        @autoreleasepool {
            work = [queue commandBuffer];
            auto enc = [work computeCommandEncoder];
            if (!enc) {
                work = nil; // No command was committed for the destructor to wait on.
                return false;
            }
            [enc setComputePipelineState:pipeline];
            [enc setBuffer:input offset:0 atIndex:0];
            [enc setBuffer:output offset:0 atIndex:1];
            [enc setBytes:&pressure length:sizeof(pressure) atIndex:2];
            [enc setBytes:&n length:sizeof(n) atIndex:3];
            NSUInteger width = MIN(256u, pipeline.maxTotalThreadsPerThreadgroup);
            [enc dispatchThreadgroups:MTLSizeMake((n+width-1)/width,1,1)
                threadsPerThreadgroup:MTLSizeMake(width,1,1)];
            [enc endEncoding];
#ifdef KR_NATIVE_GPU_PROFILE
            sample_pending = launches++ % 32 == 0;
#endif
            [work commit];
            return true;
        }
    }
    int poll() {
        const auto status = work.status;
#ifdef KR_NATIVE_GPU_PROFILE
        if (status == MTLCommandBufferStatusCompleted) collect_sample();
#endif
        return status == MTLCommandBufferStatusError ? -1 : int(status == MTLCommandBufferStatusCompleted);
    }
    ~Metal() {
        [work waitUntilCompleted];
#ifdef KR_NATIVE_GPU_PROFILE
        collect_sample();
        if (launches) std::fprintf(stderr,"native Metal device launches=%u samples=%u command_ms=%.6f\n",launches,samples,kernel_ms);
#endif
    }
};
}
HR_GPU_MODULE(Metal)
