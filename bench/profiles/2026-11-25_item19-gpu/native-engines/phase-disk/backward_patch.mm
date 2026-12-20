// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "backward_patch.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace backward_patch {
static_assert(sizeof(Config)==112 && sizeof(Vertex)==20 && sizeof(Square)==32 &&
              sizeof(Cell)==12 && sizeof(Site)==12 && sizeof(Pop)==12 && sizeof(Span)==12);
struct Pipeline {
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue=[device newCommandQueue];
    id<MTLComputePipelineState> kernel;
    Pipeline() {
        auto options=[MTLCompileOptions new];
        options.mathMode=MTLMathModeSafe;
        options.mathFloatingPointFunctions=MTLMathFloatingPointFunctionsPrecise;
        NSError* error=nil;
        auto library=[device newLibraryWithSource:@HR_PATCH_SHADER options:options error:&error];
        if (!library) throw std::runtime_error(error.localizedDescription.UTF8String);
        kernel=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"walk"] error:&error];
        if (!kernel || !queue) throw std::runtime_error("Metal backward pipeline failed");
        std::fprintf(stderr,"hr_backward_device %s\n",device.name.UTF8String);
    }
};

void Patch::execute(unsigned build,int radius) {
    @autoreleasepool {
        auto begin=Clock::now();
        static Pipeline pipeline;
        auto ready=Clock::now();
        U status[2]{};
        pops.resize(256);
        id<MTLBuffer> buffers[9];
        char name[64]; std::snprintf(name,sizeof(name),"backward-%u-r%d.bin",build,radius);
        auto* file=std::fopen(name,"wbx");
        if (!file) throw std::runtime_error("fresh backward packet required");
        auto write=[&](const void* src,std::size_t n) {
            if (n && std::fwrite(src,1,n,file)!=n) throw std::runtime_error("backward packet write failed");
        };
        auto put=[&](unsigned i,const void* ptr,std::size_t n) {
            buffers[i]=[pipeline.device newBufferWithBytes:ptr length:n options:MTLResourceStorageModeShared];
            if (!buffers[i]) throw std::bad_alloc();
            input+=n;
        };
        auto command=[pipeline.queue commandBuffer]; auto encoder=[command computeCommandEncoder];
        if (!encoder) throw std::runtime_error("backward encoder failed");
        [encoder setComputePipelineState:pipeline.kernel];
        put(0,&cfg,sizeof(cfg));
        auto vec=[&](int i,const auto& v){ put(i,v.data(),v.size()*sizeof(v[0])); };
        vec(1,vertices); vec(2,squares); vec(3,cells); vec(4,sites); vec(5,occupancy); vec(6,spans);
        buffers[7]=[pipeline.device newBufferWithLength:pops.size()*sizeof(Pop) options:MTLResourceStorageModeShared];
        buffers[8]=[pipeline.device newBufferWithLength:sizeof(status) options:MTLResourceStorageModeShared];
        if (!buffers[7] || !buffers[8]) throw std::bad_alloc();
        for (int i=0;i<9;++i) [encoder setBuffer:buffers[i] offset:0 atIndex:i];
        [encoder dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
        [encoder endEncoding];
        auto sent=Clock::now();
        [command commit]; [command waitUntilCompleted];
        if (command.status!=MTLCommandBufferStatusCompleted) throw std::runtime_error("backward command failed");
        auto done=Clock::now();
        // Time the host copies separately from archiving the independent input and output buffers.
        auto initial_vertices=std::move(vertices); auto initial_squares=std::move(squares); auto initial_sites=std::move(sites);
        auto fetch=[&](int i,auto& v,std::size_t count) {
            v.resize(count); auto n=count*sizeof(v[0]);
            if (n) std::memcpy(v.data(),buffers[i].contents,n);
            output+=n;
        };
        std::memcpy(status,buffers[8].contents,sizeof(status)); output+=sizeof(status);
        if (status[0]>256 || status[1]>3) throw std::runtime_error("invalid backward result");
        reason=status[1];
        fetch(7,pops,status[0]); fetch(1,vertices,initial_vertices.size());
        fetch(2,squares,initial_squares.size()); fetch(4,sites,initial_sites.size());
        auto read=Clock::now();
        setup_ns=nanos(begin,ready); upload_ns=nanos(ready,sent);
        command_ns=nanos(sent,done); read_ns=nanos(done,read);
        auto save=[&](const auto& v){write(v.data(),v.size()*sizeof(v[0]));};
        write(&cfg,sizeof(cfg)); save(initial_vertices); save(initial_squares); save(cells); save(initial_sites);
        save(occupancy); save(spans); write(status,sizeof(status)); save(pops); save(vertices); save(squares); save(sites);
        if (std::fclose(file)) throw std::runtime_error("backward packet close failed");
    }
}
}
