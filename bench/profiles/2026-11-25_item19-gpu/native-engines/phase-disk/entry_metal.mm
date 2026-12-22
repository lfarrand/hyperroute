// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "entry_metal.hpp"
#include "entry-indexed/native-engines/indexed-search/batch.hpp"
#include <cstdlib>

namespace entry_search {
using namespace indexed_search;

static Job decode(const std::vector<uint32_t>& words) {
    // Only the current graph, seed costs and search parameters enter the device.
    std::size_t offset = 0;
    auto next = [&] { return words.at(offset++); };
    auto take = [&](std::size_t n) {
        if (n > words.size() - offset) throw std::runtime_error("short live graph");
        std::vector<uint32_t> result(words.begin() + offset, words.begin() + offset + n);
        offset += n;
        return result;
    };
    Job job{};
    if (next() != 0x46574432u) throw std::runtime_error("expected weighted live graph");
    job.weighted = true;
    job.w = next(); job.h = next(); job.layers = next();
    if (job.w <= 0 || job.h <= 0 || job.layers != 4 || uint64_t(job.w) * job.h > 131072)
        throw std::runtime_error("live graph shape out of range");
    next(); next();  // batch and net IDs
    job.via = std::bit_cast<float>(next());
    job.steps = next();
    job.near = std::bit_cast<int>(next());
    job.bend = take(72);
    job.step = take(8 * job.layers);
    job.seeds = take(std::size_t(next()) * 2);
    job.graph = take(std::size_t(job.w) * job.h * job.layers * 4);
    if (offset != words.size()) throw std::runtime_error("unexpected trailing live graph data");
    return job;
}

struct MetalSearch {
    id<MTLDevice> device;
    id<MTLComputePipelineState> pipeline;
    id<MTLCommandQueue> queue;
    MetalSearch() {
        device = MTLCreateSystemDefaultDevice();
        const char* file = std::getenv("HR_ENTRY_METALLIB");
        if (!file || !device) throw std::runtime_error("missing live Metal library or device");
        NSError* error = nil;
        auto url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:file]];
        auto lib = [device newLibraryWithURL:url error:&error];
        auto fn = [lib newFunctionWithName:@"route"];
        if (fn) pipeline = [device newComputePipelineStateWithFunction:fn error:&error];
        queue = [device newCommandQueue];
        if (!pipeline || pipeline.threadExecutionWidth != 32 || !queue)
            throw std::runtime_error(error ? error.localizedDescription.UTF8String : "missing 32-lane pipeline");
        std::fprintf(stderr, "hr_entry_metal_device %s\n", device.name.UTF8String);
    }
};

Reply solve(const std::vector<uint32_t>& input) {
    @autoreleasepool {
        static MetalSearch metal;
        Batch batch;
        batch.add_job(decode(input));
        const auto& w = batch.windows.at(0);
        const auto shared = MTLResourceStorageModeShared;
        auto device = metal.device;
        auto upload = [&](const auto& values) -> id<MTLBuffer> {
            return [device newBufferWithBytes:values.data() length:values.size()*sizeof(values.front())
                                      options:shared];
        };
        auto allocate = [&](std::size_t bytes) -> id<MTLBuffer> {
            return [device newBufferWithLength:std::max<std::size_t>(bytes,1) options:shared];
        };
        auto desc = upload(batch.windows), cells = upload(batch.cells);
        auto state = allocate(w.count * sizeof(Node)), heaps = allocate(batch.heap_keys * sizeof(uint64_t));
        auto keys = allocate(w.trace_cap * sizeof(uint64_t)), paths = allocate(w.count * sizeof(U));
        auto results = allocate(sizeof(Result));
        auto seeds = batch.seeds.empty() ? allocate(sizeof(Seed)) : upload(batch.seeds);
        auto cmd = [metal.queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!desc || !cells || !state || !heaps || !keys || !paths || !results || !seeds || !enc)
            throw std::runtime_error("live Metal allocation failed");
        [enc setComputePipelineState:metal.pipeline];
        NSArray<id<MTLBuffer>>* buffers = @[desc,cells,state,heaps,keys,paths,results,seeds];
        for (NSUInteger i=0; i<buffers.count; ++i) [enc setBuffer:buffers[i] offset:0 atIndex:i];
        [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted)
            throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String : "live Metal dispatch failed");
        const auto& r = *static_cast<const Result*>(results.contents);
        if (r.status || r.taken > w.trace_cap || r.path_size > w.count)
            throw std::runtime_error("live Metal search exceeded its bounds");
        const auto* k = static_cast<const uint64_t*>(keys.contents);
        const auto* p = static_cast<const U*>(paths.contents);
        return {bool(r.edge), {p,p+r.path_size}, {k,k+r.taken}};
    }
}
}
