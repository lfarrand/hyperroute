// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "demand_disk.hpp"
namespace demand_disk {
static const char* shader = R"(
#include <metal_stdlib>
using namespace metal;
kernel void disk_max(device const ushort* values [[buffer(0)]], device const uint* centres [[buffer(1)]],
                     device const int* offsets [[buffer(2)]], constant uint2& size [[buffer(3)]],
                     device ushort* output [[buffer(4)]], uint i [[thread_position_in_grid]]) {
    if (i >= size.x) return;
    ushort m = 0;
    device const ushort* centre = values + centres[i];
    for (uint j=0;j<size.y;++j) m = max(m,centre[offsets[j]]);
    output[i] = m;
}
)";
struct Metal {
    id<MTLDevice> device;
    id<MTLComputePipelineState> pipeline;
    id<MTLCommandQueue> queue;
    Metal() {
        device = MTLCreateSystemDefaultDevice();
        NSError* error = nil;
        auto library = [device newLibraryWithSource:[NSString stringWithUTF8String:shader] options:nil error:&error];
        auto fn = [library newFunctionWithName:@"disk_max"];
        if (fn) pipeline = [device newComputePipelineStateWithFunction:fn error:&error];
        queue = [device newCommandQueue];
        if (!pipeline || !queue) throw std::runtime_error(error ? error.localizedDescription.UTF8String : "missing Metal pipeline");
        std::fprintf(stderr, "hr_forecast_device %s\n", device.name.UTF8String);
    }
};
std::vector<Value> evaluate(const Batch& b) {
    @autoreleasepool {
        static Metal metal;
        auto upload = [&](const auto& v) {
            return [metal.device newBufferWithBytes:v.data() length:v.size()*sizeof(v.front()) options:MTLResourceStorageModeShared];
        };
        const U size[] = {static_cast<U>(b.centres.size()), static_cast<U>(b.offsets.size())};
        auto grid = upload(b.values), centres = upload(b.centres), offsets = upload(b.offsets);
        auto out = [metal.device newBufferWithLength:b.centres.size()*sizeof(Value) options:MTLResourceStorageModeShared];
        auto cmd = [metal.queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!grid || !centres || !offsets || !out || !enc) throw std::runtime_error("disk buffer or encoder");
        [enc setComputePipelineState:metal.pipeline];
        [enc setBuffer:grid offset:0 atIndex:0]; [enc setBuffer:centres offset:0 atIndex:1];
        [enc setBuffer:offsets offset:0 atIndex:2]; [enc setBytes:size length:sizeof(size) atIndex:3];
        [enc setBuffer:out offset:0 atIndex:4];
        const NSUInteger width = metal.pipeline.threadExecutionWidth;
        [enc dispatchThreadgroups:MTLSizeMake((size[0]+width-1)/width,1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted)
            throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String : "disk dispatch failed");
        const auto* data = static_cast<const Value*>(out.contents);
        return {data,data+size[0]};
    }
}
}
