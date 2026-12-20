// SPDX-License-Identifier: AGPL-3.0-or-later
#include "live_relax.hpp"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

namespace sparse_pages {
namespace {
static_assert(sizeof(Offer) == 52 && sizeof(Relaxed) == 16);
const char* shader = R"(
#include <metal_stdlib>
using namespace metal;
struct Offer {
    uint node, parent, generation, distance, pathmax, occupancy;
    float gn, step, bend, pressure, history, heuristic, popped;
};
struct Node { float g; int parent; uint generation; uchar dir, flags, distance, pad; };
struct Destination { device Node* record; };
kernel void planar(constant Offer* offers [[buffer(0)]], constant Destination* dest [[buffer(1)]],
                   device uint4* results [[buffer(2)]], constant uint& mask [[buffer(3)]],
                   uint d [[thread_position_in_grid]]) {
    if (!(mask & (1u << d))) return;
    Offer a = offers[d];
    device Node& target = *dest[d].record;
    float nc = (1.0f + a.history) * (1.0f + a.pressure * float(a.occupancy));
    float ng = a.gn + (a.step * nc + a.bend);
    bool seen = target.generation == a.generation;
    bool improve = (!seen || ng < target.g) && isfinite(a.heuristic);
    uint invalidate = 0;
    float priority = 0;
    if (improve) {
        bool reopened = seen && (target.flags & 16u);
        invalidate = reopened && a.distance < target.distance;
        if (!reopened) target.distance = uchar(a.distance);
        target.g = ng;
        target.parent = int(a.parent);
        target.generation = a.generation;
        target.dir = uchar(d);
        target.flags &= uchar(~16u);
        priority = ng + a.heuristic;
        if (a.pathmax && a.popped > priority) priority = a.popped;
    }
    results[d] = uint4(improve, invalidate, as_type<uint>(priority), as_type<uint>(ng));
}
)";
struct Pipeline {
    id<MTLComputePipelineState> state;
    id<MTLCommandQueue> queue;
    id<MTLBuffer> replies;
    explicit Pipeline(id<MTLDevice> dev) {
        NSError* error = nil;
        MTLCompileOptions* options = [MTLCompileOptions new];
        options.fastMathEnabled = NO;
        auto library = [dev newLibraryWithSource:[NSString stringWithUTF8String:shader] options:options error:&error];
        if (!library) throw std::runtime_error(error.localizedDescription.UTF8String);
        state = [dev newComputePipelineStateWithFunction:[library newFunctionWithName:@"planar"] error:&error];
        if (!state) throw std::runtime_error(error.localizedDescription.UTF8String);
        queue = [dev newCommandQueue];
        replies = [dev newBufferWithLength:sizeof(Replies) options:MTLResourceStorageModeShared];
        if (!queue || !replies) throw std::runtime_error("missing Metal relaxation resources");
        std::fprintf(stderr, "hr_relax_device %s\n", dev.name.UTF8String);
    }
};
}
Replies relax(const std::vector<Buffer>& slabs, const Buffer& directory, const Offers& offers, U mask) {
    @autoreleasepool {
        auto dev = ((__bridge id<MTLBuffer>)directory.object.get()).device;
        static Pipeline pipeline(dev);
        if (dev != pipeline.queue.device) throw std::logic_error("relaxation device changed");
        auto cmd = [pipeline.queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!enc) throw std::runtime_error("missing relaxation encoder");
        std::array<std::uint64_t, 8> address{};
        for (unsigned d = 0; d < 8; ++d) {
            if (!(mask & (1u << d))) continue;
            const U node = offers[d].node;
            const U page = static_cast<const U*>(directory.data)[node/width];
            const auto& slab = slabs.at(page/pages_per_slab);
            auto buffer = (__bridge id<MTLBuffer>)slab.object.get();
            const auto index = (page % pages_per_slab)*width + node % width;
            address[d] = buffer.gpuAddress + 16*index;
            [enc useResource:buffer usage:(MTLResourceUsageRead | MTLResourceUsageWrite)];
        }
        [enc setComputePipelineState:pipeline.state];
        [enc setBytes:offers.data() length:sizeof(offers) atIndex:0];
        [enc setBytes:address.data() length:sizeof(address) atIndex:1];
        [enc setBuffer:pipeline.replies offset:0 atIndex:2];
        [enc setBytes:&mask length:sizeof(mask) atIndex:3];
        [enc dispatchThreads:MTLSizeMake(8,1,1) threadsPerThreadgroup:MTLSizeMake(8,1,1)];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted)
            throw std::runtime_error(cmd.error.localizedDescription.UTF8String);
        Replies result;
        std::memcpy(result.data(),pipeline.replies.contents,sizeof(result));
        return result;
    }
}
}
