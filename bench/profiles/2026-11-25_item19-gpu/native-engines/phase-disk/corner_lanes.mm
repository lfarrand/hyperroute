// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <cstring>
#include <stdexcept>
#include <cstdio>
#include <cstdint>

// The experimental router uses C++20. Its Objective-C++ targets build as C++17.
namespace hr_corner_lanes {
struct Offer;
struct Answer;
constexpr auto shader = R"(
#include <metal_stdlib>
using namespace metal;
struct Offer { uint dest, via; float origin, length, weight, heuristic, prior; };
struct Answer { float distance; uint accepted, key_hi, key_lo; };
kernel void corner(device const Offer* offers [[buffer(0)]], device Answer* answers [[buffer(1)]],
                   constant uint& count [[buffer(2)]], uint i [[thread_index_in_threadgroup]]) {
    threadgroup float priced[32];
    if (i<count) {
        Offer p=offers[i];
        priced[i]=p.origin + (p.via ? p.weight : p.length*p.weight);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (i>=count) return;
    Offer p=offers[i];
    float prior=p.prior;
    for (uint j=0;j<i;++j)
        if (offers[j].dest==p.dest) prior=min(prior,priced[j]);
    float distance=priced[i];
    uint bits=as_type<uint>((distance+p.heuristic)+0.0f);
    uint hi=(bits&0x80000000u) ? ~bits : bits|0x80000000u;
    answers[i]={distance,uint(distance<prior),hi,p.dest};
})";
struct Device {
    id<MTLDevice> dev=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> pipeline;
    id<MTLBuffer> input,output;
    Device() {
        if (!dev) throw std::runtime_error("no Metal device");
        auto options=[MTLCompileOptions new];
        options.mathMode=MTLMathModeSafe;
        options.mathFloatingPointFunctions=MTLMathFloatingPointFunctionsPrecise;
        NSError* error=nil;
        auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:shader] options:options error:&error];
        if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
        pipeline=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"corner"] error:&error];
        if (!pipeline) throw std::runtime_error(error.localizedDescription.UTF8String);
        queue=[dev newCommandQueue];
        input=[dev newBufferWithLength:32*28 options:MTLResourceStorageModeShared];
        output=[dev newBufferWithLength:32*16 options:MTLResourceStorageModeShared];
        if (!queue || !input || !output) throw std::runtime_error("Metal allocation failed");
        std::fprintf(stderr,"hr_corner_device %s %lu\n",dev.name.UTF8String,(unsigned long)pipeline.threadExecutionWidth);
    }
};
void evaluate(const Offer* in,Answer* out,unsigned count) {
    @autoreleasepool {
        static Device d;
        std::memcpy(d.input.contents,in,count*28);
        auto cmd=[d.queue commandBuffer];
        auto enc=[cmd computeCommandEncoder];
        [enc setComputePipelineState:d.pipeline];
        [enc setBuffer:d.input offset:0 atIndex:0];
        [enc setBuffer:d.output offset:0 atIndex:1];
        [enc setBytes:&count length:sizeof(count) atIndex:2];
        [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error("Metal corner command failed");
        std::memcpy(out,d.output.contents,count*16);
    }
}
}
