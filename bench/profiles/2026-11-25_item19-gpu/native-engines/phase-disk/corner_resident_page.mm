// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace hr_corner_page {
using Word=std::uint32_t;
constexpr auto shader=R"(
#include <metal_stdlib>
using namespace metal;
kernel void update_page(device uint* pages [[buffer(0)]],device const uint* payload [[buffer(1)]],
                        constant uint* p [[buffer(2)]],uint i [[thread_position_in_grid]]) {
    device uint* out=pages+p[0]*768;
    if (p[1]==1) { if (i<p[2]) out[i]=payload[i]; }
    else if (i<p[2]/2) out[payload[2*i]]=payload[2*i+1];
}
kernel void square(device const uint* pages [[buffer(0)]],device uint* answer [[buffer(1)]],
                   constant uint* p [[buffer(2)]],uint i [[thread_index_in_threadgroup]]) {
    uint lane=(p[4]*4+i/4)*16+p[3]*4+i%4;
    device const uint* cell=pages+p[0]*768+3*lane;
    uint sc=cell[0], flags=cell[1], occ=flags&65535u, owner=sc&0x0fffffffu;
    bool allowed=(flags&0x10000u) && ((flags&0x20000u) ||
        (!(sc&0x10000000u) && (owner==0x0fffffffu || owner==p[5])));
    float h=1.0f+as_type<float>(cell[2]);
    float cost=(!allowed || (p[6] && occ)) ? INFINITY :
        (p[6] ? h : h*(1.0f+as_type<float>(p[7])*float(occ)));
    threadgroup float values[16];
    values[i]=cost;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (i==0) {
        float best=INFINITY;
        for (uint j=0;j<16;++j) best=min(best,values[j]);
        answer[0]=as_type<uint>(best);
    }
})";
struct Device {
    id<MTLDevice> dev=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> update,square;
    id<MTLBuffer> pages,packet,answer;
    Device() {
        if (!dev) throw std::runtime_error("missing Metal device");
        NSError* e=nil;
        auto options=[MTLCompileOptions new]; options.mathMode=MTLMathModeSafe;
        options.mathFloatingPointFunctions=MTLMathFloatingPointFunctionsPrecise;
        auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:shader] options:options error:&e];
        if (!lib) throw std::runtime_error(e.localizedDescription.UTF8String);
        update=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"update_page"] error:&e];
        square=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"square"] error:&e];
        queue=[dev newCommandQueue];
        pages=[dev newBufferWithLength:64*768*4 options:MTLResourceStorageModePrivate];
        packet=[dev newBufferWithLength:768*4 options:MTLResourceStorageModeShared];
        answer=[dev newBufferWithLength:4 options:MTLResourceStorageModeShared];
        if (!update || !square || !queue || !pages || !packet || !answer) throw std::runtime_error("Metal tile setup failed");
        auto cmd=[queue commandBuffer]; auto blit=[cmd blitCommandEncoder];
        [blit fillBuffer:pages range:NSMakeRange(0,pages.length) value:0]; [blit endEncoding];
        [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error("tile clear failed");
        std::fprintf(stderr,"hr_resident_page %s %lu\n",dev.name.UTF8String,(unsigned long)pages.length);
    }
};
Word price_device(const std::array<Word,8>& params,const std::vector<Word>& data,bool first,unsigned long long* times) {
    @autoreleasepool {
        using Clock=std::chrono::steady_clock;
        auto start=Clock::now();
        static Device d;
        auto ready=Clock::now();
        times[0]=first ? std::chrono::duration_cast<std::chrono::nanoseconds>(ready-start).count() : 0;
        auto cmd=[d.queue commandBuffer];
        if (!data.empty()) {
            std::memcpy(d.packet.contents,data.data(),data.size()*4);
            auto enc=[cmd computeCommandEncoder];
            [enc setComputePipelineState:d.update]; [enc setBuffer:d.pages offset:0 atIndex:0];
            [enc setBuffer:d.packet offset:0 atIndex:1]; [enc setBytes:params.data() length:32 atIndex:2];
            unsigned words=params[1]==1 ? params[2] : params[2]/2;
            [enc dispatchThreadgroups:MTLSizeMake((words+31)/32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
            [enc endEncoding];
        }
        auto enc=[cmd computeCommandEncoder];
        [enc setComputePipelineState:d.square]; [enc setBuffer:d.pages offset:0 atIndex:0];
        [enc setBuffer:d.answer offset:0 atIndex:1]; [enc setBytes:params.data() length:32 atIndex:2];
        [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(16,1,1)];
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error("tile query failed");
        Word value=*static_cast<const Word*>(d.answer.contents);
        times[1]=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-ready).count();
        return value;
    }
}
}
