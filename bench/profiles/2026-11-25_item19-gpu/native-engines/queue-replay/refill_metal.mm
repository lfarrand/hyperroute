// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "refill_input.hpp"
#include <cstdio>
#include <cstring>

using Buffer = id<MTLBuffer>;
using Pipeline = id<MTLComputePipelineState>;

static void run(id<MTLDevice> dev, id<MTLCommandQueue> queue, NSArray<Pipeline>* pipes,
                const refill::Capture& c, const char* name) {
    const auto n = static_cast<uint32_t>(c.keys.size());
    const uint32_t groups = (n + 63u) / 64u;
    const auto storage = MTLResourceStorageModeShared;
    auto buffer = [&](NSUInteger bytes) -> Buffer {
        Buffer b = [dev newBufferWithLength:bytes options:storage];
        if (!b) throw std::runtime_error("Metal allocation failed");
        std::memset(b.contents, 0xa5, bytes);
        return b;
    };
    Buffer keys = buffer(n * sizeof(uint64_t)), size = buffer(4), group_count = buffer(4);
    std::memcpy(keys.contents, c.keys.data(), keys.length);
    std::memcpy(size.contents, &n, 4);
    std::memcpy(group_count.contents, &groups, 4);
    Buffer minima = buffer(groups * sizeof(uint64_t)), pivot = buffer(sizeof(uint64_t));
    Buffer tags = buffer(n * sizeof(uint32_t)), offsets = buffer(size_t(groups) * 65 * sizeof(uint32_t));
    Buffer totals = buffer(65 * sizeof(uint32_t)), out = buffer((size_t(n) + 1) * sizeof(uint64_t));
    auto cmd = [queue commandBuffer];
    auto dispatch = [&](unsigned stage, uint32_t count, NSArray<Buffer>* args) {
        auto enc = [cmd computeCommandEncoder];
        if (!enc) throw std::runtime_error("missing compute encoder");
        [enc setComputePipelineState:pipes[stage]];
        for (NSUInteger i = 0; i < args.count; ++i) [enc setBuffer:args[i] offset:0 atIndex:i];
        [enc dispatchThreadgroups:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
        [enc endEncoding];
    };
    dispatch(0, groups, @[keys, size, minima]);
    dispatch(1, 1, @[minima, group_count, pivot]);
    dispatch(2, groups, @[keys, size, pivot, tags, offsets]);
    dispatch(3, 65, @[offsets, group_count, totals]);
    dispatch(4, groups, @[keys, size, tags, offsets, totals, out]);
    [cmd commit]; [cmd waitUntilCompleted];
    if (cmd.status != MTLCommandBufferStatusCompleted)
        throw std::runtime_error(cmd.error.localizedDescription.UTF8String ?: "Metal command failed");
    if (*static_cast<const uint64_t*>(pivot.contents) != c.expected.minimum)
        throw std::runtime_error("device minimum differs");
    const auto* counts = static_cast<const uint32_t*>(totals.contents);
    for (size_t b = 0; b < 65; ++b)
        if (counts[b] != c.expected.counts[b] + (b == 0))
            throw std::runtime_error("device bucket count differs");
    const auto* result = static_cast<const uint64_t*>(out.contents);
    if (!std::equal(c.expected.survivors.begin(), c.expected.survivors.end(), result) ||
        result[n - 1] != 0xa5a5a5a5a5a5a5a5ull || result[n] != 0xa5a5a5a5a5a5a5a5ull)
        throw std::runtime_error("device survivors or output boundary differ");
    std::printf("%s %u %u %llu\n", name, n, groups, static_cast<unsigned long long>(c.expected.minimum));
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    @autoreleasepool {
        try {
            id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
            auto queue = [dev newCommandQueue];
            NSError* err = nil;
            auto source = [NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:&err];
            if (!source || !queue) throw std::runtime_error("missing Metal source or device");
            auto lib = [dev newLibraryWithSource:source options:nil error:&err];
            if (!lib) throw std::runtime_error(err.localizedDescription.UTF8String);
            NSMutableArray<Pipeline>* pipes = [NSMutableArray array];
            for (NSString* name in @[@"tile_min", @"final_min", @"classify", @"prefix", @"scatter"]) {
                auto fn = [lib newFunctionWithName:name];
                auto pipe = fn ? [dev newComputePipelineStateWithFunction:fn error:&err] : nil;
                if (!pipe || pipe.maxTotalThreadsPerThreadgroup < 64) throw std::runtime_error("unavailable pipeline");
                [pipes addObject:pipe];
            }
            std::printf("device %s\n", dev.name.UTF8String);
            std::vector<uint64_t> ties(137, UINT64_MAX);
            for (size_t i = 0; i < ties.size(); i += 7) ties[i] = 0;
            ties[2] = ties[65] = uint64_t{1} << 63;
            for (const auto& v : {std::vector<uint64_t>{UINT64_MAX}, ties, std::vector<uint64_t>(128, 0)})
                run(dev, queue, pipes, {v, refill::partition(v)}, "fixture");
            for (int i = 2; i < argc; ++i) @autoreleasepool {
                run(dev, queue, pipes, refill::load(argv[i]), argv[i]);
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
    }
}
