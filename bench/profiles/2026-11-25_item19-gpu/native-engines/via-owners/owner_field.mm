// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "owner_field.hpp"
#include <cstring>
#include <stdexcept>

namespace kr::via_owners {
namespace {
NSString* const source = @R"(
#include <metal_stdlib>
using namespace metal;
kernel void owners(device const int* layers [[buffer(0)]], device const int* centres [[buffer(1)]],
                   device const int2* disk [[buffer(2)]], device int* result [[buffer(3)]],
                   constant uint4& shape [[buffer(4)]], uint c [[thread_position_in_grid]]) {
    const uint x = c % shape.x, y = c / shape.x;
    int owner = centres[c];
    for (uint i = 0; i < shape.z && owner != -2; ++i) {
        // Unsigned addition also rejects offsets that would cross the left or top edge.
        uint xx = x + uint(disk[i].x), yy = y + uint(disk[i].y);
        if (xx >= shape.x || yy >= shape.y) { owner = -2; break; }
        int value = layers[yy * shape.x + xx];
        if (owner == -1) owner = value;
        else if (value != -1 && owner != value) owner = -2;
    }
    result[c] = owner;
}
)";

struct Engine {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLComputePipelineState> pipeline;
    Engine() {
        NSError* error = nil;
        auto lib = [device newLibraryWithSource:source options:nil error:&error];
        if (lib) pipeline = [device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"owners"] error:&error];
        if (!pipeline || !queue)
            throw std::runtime_error(error ? error.localizedDescription.UTF8String : "Metal owner pipeline unavailable");
    }
};
}

std::vector<int32_t> build_metal(const std::vector<int32_t>& layers, const std::vector<int32_t>& centres,
                           const std::vector<Offset>& disk, int nx, int ny) {
    static_assert(sizeof(Offset) == 8);
    if (layers.size() > UINT32_MAX || disk.size() > UINT32_MAX)
        throw std::length_error("Metal owner field exceeds 32-bit indexing");
    if (disk.empty()) return centres;
    @autoreleasepool {
        static const Engine engine;
        const NSUInteger bytes = centres.size() * sizeof(int32_t);
        const auto options = MTLResourceStorageModeShared;
        auto layersBuf = [engine.device newBufferWithBytes:layers.data() length:bytes options:options];
        auto centresBuf = [engine.device newBufferWithBytes:centres.data() length:bytes options:options];
        auto diskBuf = [engine.device newBufferWithBytes:disk.data() length:disk.size()*sizeof(Offset) options:options];
        auto output = [engine.device newBufferWithLength:bytes options:options];
        auto cmd = [engine.queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!layersBuf || !centresBuf || !diskBuf || !output || !enc)
            throw std::runtime_error("Metal owner buffers or encoder unavailable");
        uint32_t shape[] = {uint32_t(nx), uint32_t(ny), uint32_t(disk.size()), 0};
        [enc setComputePipelineState:engine.pipeline];
        [enc setBuffer:layersBuf offset:0 atIndex:0];
        [enc setBuffer:centresBuf offset:0 atIndex:1];
        [enc setBuffer:diskBuf offset:0 atIndex:2];
        [enc setBuffer:output offset:0 atIndex:3];
        [enc setBytes:shape length:sizeof(shape) atIndex:4];
        [enc dispatchThreads:MTLSizeMake(centres.size(), 1, 1)
            threadsPerThreadgroup:MTLSizeMake(engine.pipeline.threadExecutionWidth, 1, 1)];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted)
            throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String : "Metal owner computation failed");
        std::vector<int32_t> result(centres.size());
        std::memcpy(result.data(), output.contents, bytes);
        return result;
    }
}
}
