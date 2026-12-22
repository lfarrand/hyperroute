// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "sparse_pages.hpp"

namespace sparse_pages {
static id<MTLDevice> device() {
    static id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    if (!dev) throw std::runtime_error("no Metal device");
    return dev;
}
Buffer allocate(std::size_t bytes) {
    auto b = [device() newBufferWithLength:std::max<std::size_t>(bytes,4) options:MTLResourceStorageModeShared];
    if (!b) throw std::bad_alloc();
    return {std::shared_ptr<void>((__bridge_retained void*)b, [](void* p){ CFRelease(p); }), b.contents};
}
static id<MTLBuffer> metal(const Buffer& buffer) { return (__bridge id<MTLBuffer>)buffer.object.get(); }
static const char* source = R"(
#include <metal_stdlib>
using namespace metal;
struct Slab { device const uint4* nodes; };
kernel void compact(device const Slab* slabs [[buffer(0)]], device const uint2* entries [[buffer(1)]],
                    device uint4* records [[buffer(2)]], constant uint& count [[buffer(3)]],
                    uint i [[thread_position_in_grid]]) {
    if (i < count) {
        uint p = entries[i].y;
        records[i] = slabs[p/16384].nodes[p%16384];
    }
}
kernel void recover(device const Slab* slabs [[buffer(0)]], device const uint* pages [[buffer(1)]],
                    device const ulong* masks [[buffer(2)]], device uint* path [[buffer(3)]],
                    constant uint4& args [[buffer(4)]], uint i [[thread_position_in_grid]]) {
    if (i) return;
    uint node = args.x, length = 0;
    path[0] = 0xffffffffu;
    while (node != 0xffffffffu) {
        if (node >= args.y || length >= args.z) return;
        uint page = pages[node/64], slot = node%64;
        if (page == 0xffffffffu || !(masks[page] & (1ul << slot))) return;
        uint4 r = slabs[page/256].nodes[64*(page%256)+slot];
        if (r.z != args.w) return;
        path[++length] = node;
        node = r.y;
    }
    path[0] = length;
}
)";
struct Pipelines {
    id<MTLComputePipelineState> compact, recover;
    id<MTLCommandQueue> queue;
    Pipelines() {
        NSError* error = nil;
        auto lib = [device() newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
        compact = [device() newComputePipelineStateWithFunction:[lib newFunctionWithName:@"compact"] error:&error];
        recover = [device() newComputePipelineStateWithFunction:[lib newFunctionWithName:@"recover"] error:&error];
        queue = [device() newCommandQueue];
        if (!compact || !recover || !queue) throw std::runtime_error("missing sparse pipeline");
        std::fprintf(stderr,"hr_sparse_device %s\n",device().name.UTF8String);
    }
};
Reply gather(const std::vector<Buffer>& slabs, const Buffer& directory, U board_nodes,
             const std::vector<Entry>& entries, const std::vector<std::uint64_t>& masks, int goal, U generation) {
    @autoreleasepool {
        if (entries.empty()) {
            if (goal >= 0) throw std::logic_error("empty parent table");
            return {};
        }
        static Pipelines p;
        auto cmd = [p.queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!enc) throw std::runtime_error("missing sparse encoder");
        Buffer addresses = allocate(slabs.size()*8);
        for (std::size_t i=0; i<slabs.size(); ++i) {
            id<MTLBuffer> slab = metal(slabs[i]);
            static_cast<std::uint64_t*>(addresses.data)[i] = slab.gpuAddress;
            [enc useResource:slab usage:MTLResourceUsageRead];
        }
        auto send = [](const auto& values) {
            return [device() newBufferWithBytes:values.data() length:values.size()*sizeof(values.front())
                                        options:MTLResourceStorageModeShared];
        };
        auto indices = send(entries);
        if (!indices) throw std::bad_alloc();
        const U count = static_cast<U>(entries.size());
        Reply result{allocate(std::size_t(count)*16),{}};
        [enc setComputePipelineState:p.compact];
        [enc setBuffer:metal(addresses) offset:0 atIndex:0];
        [enc setBuffer:indices offset:0 atIndex:1];
        [enc setBuffer:metal(result.records) offset:0 atIndex:2];
        [enc setBytes:&count length:sizeof(count) atIndex:3];
        [enc dispatchThreads:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
        Buffer path;
        if (goal >= 0) {
            const U args[] = {static_cast<U>(goal),board_nodes,count,generation};
            auto bits = send(masks);
            if (!bits) throw std::bad_alloc();
            path = allocate((std::size_t(count)+1)*sizeof(U));
            [enc setComputePipelineState:p.recover];
            [enc setBuffer:metal(directory) offset:0 atIndex:1];
            [enc setBuffer:bits offset:0 atIndex:2];
            [enc setBuffer:metal(path) offset:0 atIndex:3];
            [enc setBytes:args length:sizeof(args) atIndex:4];
            [enc dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
        }
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted) throw std::runtime_error(cmd.error.localizedDescription.UTF8String);
        if (goal >= 0) {
            const auto* data = static_cast<const U*>(path.data);
            if (!data[0] || data[0] > count) throw std::logic_error("invalid device parent chain");
            result.path.assign(data+1,data+1+data[0]);
            std::reverse(result.path.begin(), result.path.end());
        }
        return result;
    }
}
}
