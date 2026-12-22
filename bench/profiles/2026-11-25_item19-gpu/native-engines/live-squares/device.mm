// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "device.hpp"
#include "metal_source.hpp"
#include <memory>
using namespace live_squares;

namespace {
struct Metal {
    id<MTLComputePipelineState> pipe;
    id<MTLCommandQueue> queue;
    id<MTLBuffer> input;
    id<MTLBuffer> output;
    id<MTLCommandBuffer> work;
};
}

bool square_open(Device* d) {
    @autoreleasepool {
        auto m = std::make_unique<Metal>();
        auto gpu = MTLCreateSystemDefaultDevice();
        NSError* e = nil;
        auto opts = [MTLCompileOptions new];
        opts.fastMathEnabled = NO;
        auto lib = [gpu newLibraryWithSource:[NSString stringWithUTF8String:square_source] options:opts error:&e];
        auto func = [lib newFunctionWithName:@"price_squares"];
        if (func) m->pipe = [gpu newComputePipelineStateWithFunction:func error:&e];
        if (!m->pipe || m->pipe.threadExecutionWidth % 16 || m->pipe.maxTotalThreadsPerThreadgroup < 128) return false;
        m->queue = [gpu newCommandQueue];
        m->input = [gpu newBufferWithLength:capacity*sizeof(Input) options:MTLResourceStorageModeShared];
        m->output = [gpu newBufferWithLength:capacity*sizeof(Word) options:MTLResourceStorageModeShared];
        if (!m->queue || !m->input || !m->output) return false;
        d->inputs = static_cast<Input*>(m->input.contents);
        d->outputs = static_cast<Word*>(m->output.contents);
        d->handle = m.release();
        return true;
    }
}
void square_close(Device* d) {
    if (d->handle) {
        auto* m = static_cast<Metal*>(d->handle);
        [m->work waitUntilCompleted];
        delete m;
        *d = {};
    }
}
bool square_submit(Device* d, unsigned n, unsigned net, unsigned hard, float pressure) {
    @autoreleasepool {
        auto* m = static_cast<Metal*>(d->handle);
        Word params[] = {net, hard, 0, n};
        __builtin_memcpy(&params[2], &pressure, sizeof(pressure));
        m->work = [m->queue commandBuffer];
        auto enc = [m->work computeCommandEncoder];
        if (!enc) return false;
        [enc setComputePipelineState:m->pipe];
        [enc setBuffer:m->input offset:0 atIndex:0];
        [enc setBytes:params length:sizeof(params) atIndex:1];
        [enc setBuffer:m->output offset:0 atIndex:2];
        [enc dispatchThreadgroups:MTLSizeMake((n+7)/8,1,1) threadsPerThreadgroup:MTLSizeMake(128,1,1)];
        [enc endEncoding];
        [m->work commit];
        return true;
    }
}
int square_poll(Device* d) {
    auto status = static_cast<Metal*>(d->handle)->work.status;
    if (status == MTLCommandBufferStatusError) return -1;
    return status == MTLCommandBufferStatusCompleted ? 1 : 0;
}
bool square_times(Device* d, float out[3]) {
    auto* m = static_cast<Metal*>(d->handle);
    out[0] = out[2] = 0;
    out[1] = static_cast<float>(1000.0 * (m->work.GPUEndTime - m->work.GPUStartTime));
    return out[1] >= 0;
}
bool square_wait(Device* d) {
    auto* m = static_cast<Metal*>(d->handle);
    [m->work waitUntilCompleted];
    return square_poll(d) == 1;
}
