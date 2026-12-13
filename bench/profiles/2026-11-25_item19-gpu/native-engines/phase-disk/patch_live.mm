// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "patch_live.hpp"
#include "patch_kernel.hpp"
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace patch_live {
struct Pipeline {
    id<MTLDevice> dev=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> kernel;
    Pipeline() {
        if (!dev) throw std::runtime_error("no patch device");
        MTLCompileOptions* options=[MTLCompileOptions new]; options.mathMode=MTLMathModeSafe;
        NSError* error=nil;
        auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:patch_kernel] options:options error:&error];
        if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
        kernel=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"run_patch"] error:&error];
        if (!kernel) throw std::runtime_error(error.localizedDescription.UTF8String);
        queue=[dev newCommandQueue];
        std::fprintf(stderr,"hr_patch_device %s\n",dev.name.UTF8String);
    }
};
Batch run(const std::vector<uint32_t>& input) {
    @autoreleasepool {
        static Pipeline metal;
        auto raw=[metal.dev newBufferWithBytes:input.data() length:4*input.size() options:MTLResourceStorageModeShared];
        auto heap=[metal.dev newBufferWithLength:8*(256+128*11) options:MTLResourceStorageModeShared];
        auto result=[metal.dev newBufferWithLength:4*(2+128*(73+12)) options:MTLResourceStorageModeShared];
        auto command=[metal.queue commandBuffer]; auto encoder=[command computeCommandEncoder];
        if (!raw || !heap || !result || !encoder) throw std::runtime_error("patch allocation failed");
        [encoder setComputePipelineState:metal.kernel]; [encoder setBuffer:raw offset:0 atIndex:0];
        [encoder setBuffer:heap offset:0 atIndex:1]; [encoder setBuffer:result offset:0 atIndex:2];
        [encoder dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
        [encoder endEncoding]; [command commit]; [command waitUntilCompleted];
        if (command.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error(command.error.localizedDescription.UTF8String);
        const auto* data=static_cast<const uint32_t*>(result.contents);
        if (data[0]>128 || data[1]>6) throw std::runtime_error("invalid patch result");
        Batch batch; batch.stop=data[1]; batch.pops.resize(data[0]);
        for (unsigned i=0;i<data[0];++i) {
            auto& p=batch.pops[i];
            const auto* src=data+2+73*i;
            const auto* probes=data+2+73*128+12*i;
            if (src[2]>11 || probes[0]>11) throw std::runtime_error("invalid patch offers");
            std::copy_n(src,7+6*src[2],p.words.begin());
            std::copy_n(probes,1+probes[0],p.probes.begin());
        }
        return batch;
    }
}
}
