// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "rekey_fields.hpp"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
namespace rekey_fields {
struct Metal {
    id<MTLDevice> device;
    id<MTLComputePipelineState> pipeline;
    id<MTLCommandQueue> queue;
    Metal() {
        device = MTLCreateSystemDefaultDevice();
        const char* path = std::getenv("HR_REKEY_FIELDS_LIBRARY");
        if (!device || !path) throw std::runtime_error("missing Metal device or rekey library");
        NSError* error = nil;
        auto library = [device newLibraryWithURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:path]] error:&error];
        auto fn = [library newFunctionWithName:@"priorities"];
        if (fn) pipeline = [device newComputePipelineStateWithFunction:fn error:&error];
        queue = [device newCommandQueue];
        if (!pipeline || !queue) throw std::runtime_error(error ? error.localizedDescription.UTF8String : "rekey pipeline");
        std::fprintf(stderr, "hr_rekey_device %s\n", device.name.UTF8String);
    }
};
std::vector<Reply> evaluate(const Params& p, const std::vector<Query>& queries) {
    @autoreleasepool {
        static Metal gpu;
        if (queries.empty() || p.count != queries.size()) throw std::runtime_error("invalid rekey batch");
        auto input = [gpu.device newBufferWithBytes:queries.data() length:queries.size()*sizeof(Query)
                                           options:MTLResourceStorageModeShared];
        auto out = [gpu.device newBufferWithLength:p.count*sizeof(Reply) options:MTLResourceStorageModeShared];
        auto cmd = [gpu.queue commandBuffer];
        auto enc = [cmd computeCommandEncoder];
        if (!input || !out || !enc) throw std::runtime_error("rekey allocation or encoder");
        [enc setComputePipelineState:gpu.pipeline];
        [enc setBytes:&p length:sizeof(p) atIndex:0];
        [enc setBuffer:input offset:0 atIndex:1];
        [enc setBuffer:out offset:0 atIndex:2];
        NSUInteger width = gpu.pipeline.threadExecutionWidth;
        [enc dispatchThreadgroups:MTLSizeMake((p.count+width-1)/width,1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted)
            throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String : "rekey dispatch");
        auto* values = static_cast<const Reply*>(out.contents);
        return {values, values+p.count};
    }
}
}
