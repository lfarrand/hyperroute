// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace kr::grid_router {
// One immutable 16-bit prohibition mask per four-by-four square and layer.
std::vector<uint16_t> metal_track_blocks(const uint32_t* cells, int nx, int ny, int layers) {
    @autoreleasepool {
        const uint32_t sx = (nx + 3u) / 4, sy = (ny + 3u) / 4;
        const size_t count = size_t(sx) * sy * layers;
        const char* source = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void blocks(device const uint* cells [[buffer(0)]], device ushort* masks [[buffer(1)]],
                   constant uint4& size [[buffer(2)]], uint i [[thread_position_in_grid]]) {
    uint X = 4 * (i % size.z), Y = 4 * ((i / size.z) % size.w), layer = i / (size.z * size.w);
    ushort mask = 0;
    for (uint y=Y; y<min(Y+4,size.y); ++y)
        for (uint x=X; x<min(X+4,size.x); ++x)
            if (cells[(layer*size.y+y)*size.x+x] & 0x10000000u)
                mask |= ushort(1u << (4*(y-Y)+x-X));
    masks[i] = mask;
}
)MSL";
        auto gpu = MTLCreateSystemDefaultDevice();
        NSError* error = nil;
        auto lib = [gpu newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        auto fn = [lib newFunctionWithName:@"blocks"];
        auto pipe = fn ? [gpu newComputePipelineStateWithFunction:fn error:&error] : nil;
        if (!pipe) throw std::runtime_error("Metal track mask pipeline unavailable");
        auto queue = [gpu newCommandQueue];
        auto in = [gpu newBufferWithBytes:cells length:size_t(nx)*ny*layers*sizeof(uint32_t)
                                  options:MTLResourceStorageModeShared];
        auto out = [gpu newBufferWithLength:count*sizeof(uint16_t) options:MTLResourceStorageModeShared];
        auto cmd = [queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!in || !out || !enc) throw std::runtime_error("Metal track mask allocation failed");
        uint32_t size[] = {uint32_t(nx),uint32_t(ny),sx,sy};
        [enc setComputePipelineState:pipe];
        [enc setBuffer:in offset:0 atIndex:0];
        [enc setBuffer:out offset:0 atIndex:1];
        [enc setBytes:size length:sizeof(size) atIndex:2];
        [enc dispatchThreads:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(pipe.threadExecutionWidth,1,1)];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted) throw std::runtime_error("Metal track mask dispatch failed");
        const auto* data = static_cast<const uint16_t*>(out.contents);
        return {data, data + count};
    }
}
}
