// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "corner_via_square.hpp"
#include <cstring>

namespace hr_via_square {
const char* source=R"(
#include <metal_stdlib>
using namespace metal;
struct Cell {uint valid,blocked,track,term,layer_occ,history,seen,memo,owner,offset,count;};
struct Params {uint net,gen,hard,pressure,base;};
struct Answer {uint price,calls,writes,memo[16];};
kernel void square(constant Params& p [[buffer(0)]], device const Cell* cells [[buffer(1)]],
                   device const uint* disk [[buffer(2)]], device Answer& a [[buffer(3)]],
                   uint i [[thread_index_in_threadgroup]]) {
    Cell c=cells[i];
    bool track=(c.track&0x10000000u)==0 && ((c.track&0x0fffffffu)==0x0fffffffu || (c.track&0x0fffffffu)==p.net);
    bool call=c.valid && !c.blocked && (track || c.term) && (!p.hard || c.layer_occ==0);
    bool fresh=call && c.seen!=p.gen;
    uint value=c.memo;
    float price=INFINITY;
    if (call) {
        if (fresh) {
            value=0;
            if (c.owner!=0xffffffffu && c.owner!=p.net) value=0xffffffffu;
            else for (uint j=0;j<c.count;++j) value=max(value,disk[c.offset+j]);
            if (p.hard && value!=0xffffffffu && value) value=1;
        } else if (value==65535) value=0xffffffffu;
        if (value!=0xffffffffu && (!p.hard || value==0)) {
            float h=1.0f+as_type<float>(c.history);
            uint occ=max(c.layer_occ,value);
            float cost=(p.hard || !occ) ? h : h*(1.0f+as_type<float>(p.pressure)*float(occ));
            price=as_type<float>(p.base)*cost;
        }
    }
    threadgroup float costs[16];
    threadgroup uint flags[16];
    costs[i]=price;
    flags[i]=uint(call)+2u*uint(fresh);
    a.memo[i]=fresh ? (value==0xffffffffu ? 65535u : min(value,65534u)) : c.memo;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (i==0) {
        float best=INFINITY; uint calls=0,writes=0;
        for (uint j=0;j<16;++j) {
            if (flags[j]&1u) calls |= 1u<<j;
            if (flags[j]&2u) writes |= 1u<<j;
            best=min(best,costs[j]);
            if (best<=as_type<float>(p.base)) break;
        }
        a.price=as_type<uint>(best); a.calls=calls; a.writes=writes;
    }
}
)";
struct Pipe {
    id<MTLDevice> dev=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> kernel;
    id<MTLBuffer> output;
    Pipe() {
        auto opts=[MTLCompileOptions new]; opts.mathMode=MTLMathModeSafe;
        opts.mathFloatingPointFunctions=MTLMathFloatingPointFunctionsPrecise;
        NSError* e=nil;
        auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:source] options:opts error:&e];
        if (!lib) throw std::runtime_error(e.localizedDescription.UTF8String);
        kernel=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"square"] error:&e];
        queue=[dev newCommandQueue]; output=[dev newBufferWithLength:sizeof(Answer) options:MTLResourceStorageModeShared];
        if (!kernel || !queue || !output) throw std::runtime_error("incomplete via-square pipeline");
        std::fprintf(stderr,"hr_via_square_device %s\n",dev.name.UTF8String);
    }
};
Answer solve(const Params& params,const std::array<Cell,16>& cells,const std::vector<U>& disk,std::uint64_t& setup) {
    @autoreleasepool {
        const auto start=Clock::now();
        static Pipe p;
        static bool first=true;
        setup=first ? std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count() : 0;
        first=false;
        U zero=0;
        auto values=[p.dev newBufferWithBytes:disk.empty()?&zero:disk.data() length:std::max<std::size_t>(1,disk.size())*4 options:MTLResourceStorageModeShared];
        auto cmd=[p.queue commandBuffer]; auto enc=[cmd computeCommandEncoder];
        if (!values || !enc) throw std::runtime_error("missing square inputs");
        [enc setComputePipelineState:p.kernel]; [enc setBytes:&params length:sizeof(params) atIndex:0];
        [enc setBytes:cells.data() length:sizeof(cells) atIndex:1];
        [enc setBuffer:values offset:0 atIndex:2]; [enc setBuffer:p.output offset:0 atIndex:3];
        [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(16,1,1)];
        [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
        if (cmd.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error("via square command failed");
        Answer answer; std::memcpy(&answer,p.output.contents,sizeof(answer)); return answer;
    }
}
}
