// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "replay.hpp"
#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: check-metal square.metal BUILD.bin ...\n"); return 2; }
    @autoreleasepool {
        NSError* error = nil;
        auto device = MTLCreateSystemDefaultDevice();
        auto source = [NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:&error];
        if (!device || !source) return 2;
        auto options = [MTLCompileOptions new];
        options.fastMathEnabled = NO;
        auto lib = [device newLibraryWithSource:source options:options error:&error];
        auto kernel = [lib newFunctionWithName:@"price_squares"];
        auto pipe = kernel ? [device newComputePipelineStateWithFunction:kernel error:&error] : nil;
        if (!pipe || pipe.threadExecutionWidth % 16 || pipe.maxTotalThreadsPerThreadgroup < 128) {
            NSLog(@"square pipeline unavailable: %@", error); return 2;
        }
        auto queue = [device newCommandQueue];
        for (int i = 2; i < argc; ++i) {
            auto batch = squares::load(argv[i]);
            auto input = [device newBufferWithBytes:batch.input.data() length:batch.input.size()*sizeof(squares::Input)
                                             options:MTLResourceStorageModeShared];
            auto output = [device newBufferWithLength:batch.expected.size()*sizeof(squares::Word) options:MTLResourceStorageModeShared];
            auto command = [queue commandBuffer];
            auto encoder = [command computeCommandEncoder];
            if (!input || !output || !encoder) return 2;
            [encoder setComputePipelineState:pipe];
            [encoder setBuffer:input offset:0 atIndex:0];
            [encoder setBytes:batch.params.data() length:sizeof(batch.params) atIndex:1];
            [encoder setBuffer:output offset:0 atIndex:2];
            [encoder dispatchThreadgroups:MTLSizeMake((batch.input.size()+7)/8,1,1) threadsPerThreadgroup:MTLSizeMake(128,1,1)];
            [encoder endEncoding];
            [command commit]; [command waitUntilCompleted];
            if (command.status != MTLCommandBufferStatusCompleted) { NSLog(@"%@", command.error); return 1; }
            auto words = static_cast<const squares::Word*>(output.contents);
            auto diff = std::mismatch(batch.expected.begin(), batch.expected.end(), words);
            if (diff.first != batch.expected.end()) {
                std::fprintf(stderr,"%s differs at %zu\n",argv[i],static_cast<std::size_t>(diff.first-batch.expected.begin())); return 1;
            }
            std::printf("%s %zu bitwise matches on %s\n",argv[i],batch.expected.size(),device.name.UTF8String);
        }
    }
}
