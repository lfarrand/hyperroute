// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "sparse_pages.hpp"

namespace sparse_pages {
namespace {
constexpr auto path_kernel = R"(
#include <metal_stdlib>
using namespace metal;
struct Slab { device const uint4* records; };
struct Args { uint goal, board, touched, generation, pages, capacity; };
kernel void follow(device const Slab* slabs [[buffer(0)]], device const uint* directory [[buffer(1)]],
                   device const ulong* masks [[buffer(2)]], device uint* output [[buffer(3)]],
                   constant Args& args [[buffer(4)]]) {
    uint node = args.goal, length = 0;
    output[0] = 0;
    while (node != 0xffffffffu) {
        if (node >= args.board || length >= args.touched) return;
        uint page = directory[node/64], slot = node%64;
        if (page >= args.pages || !(masks[page] & (1ul << slot))) return;
        uint4 record = slabs[page/256].records[(page%256)*64+slot];
        if (record.z != args.generation) return;
        if (++length <= args.capacity) output[length] = node;
        node = record.y;
    }
    output[0] = length;
}
)";

struct PathPipeline {
    id<MTLComputePipelineState> state;
    id<MTLCommandQueue> queue;
    explicit PathPipeline(id<MTLDevice> dev) {
        NSError* error = nil;
        auto lib = [dev newLibraryWithSource:[NSString stringWithUTF8String:path_kernel] options:nil error:&error];
        if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
        state = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"follow"] error:&error];
        if (!state) throw std::runtime_error(error.localizedDescription.UTF8String);
        queue = [dev newCommandQueue];
        if (!queue) throw std::runtime_error("no path command queue");
        std::fprintf(stderr,"hr_path_device %s\n",dev.name.UTF8String);
    }
};
id<MTLBuffer> as_buffer(const Buffer& b) { return (__bridge id<MTLBuffer>)b.object.get(); }
}

PathReply recover_path(const std::vector<Buffer>& slabs, const Buffer& directory,
                       const std::vector<std::uint64_t>& masks, U board, U touched, U goal, U generation) {
    @autoreleasepool {
        if (!touched || masks.empty()) throw std::logic_error("goal without labels");
        auto dev = as_buffer(directory).device;
        static PathPipeline pipeline(dev);
        if (pipeline.queue.device != dev) throw std::logic_error("sparse path device changed");
        Buffer addresses = allocate(slabs.size()*sizeof(std::uint64_t));
        for (std::size_t i = 0; i < slabs.size(); ++i)
            static_cast<std::uint64_t*>(addresses.data)[i] = as_buffer(slabs[i]).gpuAddress;
        auto bits = [dev newBufferWithBytes:masks.data() length:masks.size()*sizeof(masks.front())
                                    options:MTLResourceStorageModeShared];
        if (!bits) throw std::bad_alloc();
        PathReply reply;
        U capacity = std::min<U>(touched, 512);
        for (;;) {
            Buffer output = allocate((std::size_t(capacity)+1)*sizeof(U));
            auto cmd = [pipeline.queue commandBuffer];
            auto enc = [cmd computeCommandEncoder];
            if (!enc) throw std::runtime_error("no path encoder");
            for (const auto& slab : slabs) [enc useResource:as_buffer(slab) usage:MTLResourceUsageRead];
            const U args[] = {goal,board,touched,generation,static_cast<U>(masks.size()),capacity};
            [enc setComputePipelineState:pipeline.state];
            [enc setBuffer:as_buffer(addresses) offset:0 atIndex:0];
            [enc setBuffer:as_buffer(directory) offset:0 atIndex:1];
            [enc setBuffer:bits offset:0 atIndex:2];
            [enc setBuffer:as_buffer(output) offset:0 atIndex:3];
            [enc setBytes:args length:sizeof(args) atIndex:4];
            [enc dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
            [enc endEncoding];
            [cmd commit];
            [cmd waitUntilCompleted];
            if (cmd.status != MTLCommandBufferStatusCompleted)
                throw std::runtime_error(cmd.error.localizedDescription.UTF8String);
            ++reply.dispatches;
            reply.output_words += std::size_t(capacity)+1;
            const auto* data = static_cast<const U*>(output.data);
            const U length = data[0];
            if (!length || length > touched || (reply.dispatches == 2 && length != capacity))
                throw std::logic_error("invalid device path length");
            if (length <= capacity) {
                reply.path.assign(data+1,data+1+length);
                std::reverse(reply.path.begin(),reply.path.end());
                return reply;
            }
            capacity = length;
        }
    }
}
}
