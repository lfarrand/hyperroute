// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#import <Metal/Metal.h>
#include "kr/fdtd_materials.hpp"
#include <cstring>
#include <stdexcept>

namespace kr::detail {
namespace {
static_assert(sizeof(MaterialSite) == 152 && sizeof(MaterialPole) == 64 && sizeof(Difference) == 40);
static_assert(Difference::zero == 0x7fffffffffffffff);
constexpr const char* source =
#include "fdtd_yee_metal.inc"
    R"metal(
struct Site {
    ulong index, begin, end;
    Difference u,v;
    ulong drive, inverse, damping, psi_u, psi_v, mid;
};
struct Pole { ulong strength, a, b, x, loss, q, p, rate; };
ulong sub64(ulong a,ulong b) {return plus64(a,b^sign_mask);}
ulong gradient(device ulong* field, ulong n, Difference d, device ulong& psi) {
    constexpr ulong wall=0x7ffffffffffffffful;
    ulong hi=d.hi==wall?0:field[n+d.hi];
    ulong lo=d.lo==wall?0:field[n+d.lo];
    ulong value=divide_spacing(sub64(hi,lo),d.spacing);
    if(!(d.a & ~sign_mask)) return value;
    psi=plus64(times64(d.b,psi),times64(d.a,value));
    return plus64(value,psi);
}
ulong increment(device const Pole& p,ulong f) {
    return plus64(times64(p.a,sub64(f,p.q)),times64(p.b,p.p));
}
kernel void materials(device ulong* field [[buffer(0)]],device Site* sites [[buffer(1)]],
                      device Pole* poles [[buffer(2)]],constant ulong& nodes [[buffer(3)]],
                      uint i [[thread_position_in_grid]]) {
    constexpr ulong half_bits=0x3fe0000000000000ul, two=0x4000000000000000ul;
    device Site& s=sites[i];
    ulong n=s.index%nodes;
    ulong curl=sub64(gradient(field,n,s.u,s.psi_u),gradient(field,n,s.v,s.psi_v));
    ulong old=field[s.index];
    ulong rhs=sub64(times64(s.drive,curl),times64(s.damping,old));
    for(ulong j=s.begin;j<s.end;++j)
        rhs=sub64(rhs,times64(poles[j].strength,increment(poles[j],old)));
    ulong delta=times64(rhs,s.inverse);
    s.mid=plus64(old,times64(delta,half_bits));
    field[s.index]=plus64(old,delta);
    for(ulong j=s.begin;j<s.end;++j) {
        device Pole& p=poles[j];
        ulong dq=increment(p,s.mid);
        p.q=plus64(p.q,dq);
        p.rate=p.x ? divide_spacing(dq,times64(p.x,two)) : dq;
        if(p.x) p.p=sub64(times64(p.rate,two),p.p);
    }
}
)metal";

struct Device final : MaterialDevice {
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> pipeline;
    id<MTLBuffer> field, sites, poles;
    std::size_t nodes, electric;

    // The host port can modify E after each step. State and diagnostics are
    // exchanged only across a completed command buffer, never between H and E.
    void step(std::span<double> f, std::span<MaterialSite> s, std::span<MaterialPole> p) override {
        @autoreleasepool {
            std::memcpy(field.contents, f.data(), f.size_bytes());
            if (!s.empty()) std::memcpy(sites.contents, s.data(), s.size_bytes());
            if (!p.empty()) std::memcpy(poles.contents, p.data(), p.size_bytes());
            auto cmd = [queue commandBuffer];
            auto encoder = [cmd computeCommandEncoder];
            if (!encoder) throw std::runtime_error("No material command encoder");
            [encoder setComputePipelineState:pipeline];
            [encoder setBuffer:field offset:0 atIndex:0];
            [encoder setBuffer:poles offset:0 atIndex:2];
            [encoder setBytes:&nodes length:sizeof nodes atIndex:3];
            auto dispatch = [&](std::size_t begin, std::size_t count) {
                if (!count) return;
                [encoder setBuffer:sites offset:begin * sizeof(MaterialSite) atIndex:1];
                [encoder dispatchThreads:MTLSizeMake(count, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(pipeline.threadExecutionWidth, 1, 1)];
            };
            dispatch(electric, s.size() - electric);
            dispatch(0, electric);
            [encoder endEncoding];
            [cmd commit];
            [cmd waitUntilCompleted];
            if (cmd.status != MTLCommandBufferStatusCompleted)
                throw std::runtime_error(cmd.error ? cmd.error.localizedDescription.UTF8String
                                                   : "Material dispatch failed");
            std::memcpy(f.data(), field.contents, f.size_bytes());
            if (!s.empty()) std::memcpy(s.data(), sites.contents, s.size_bytes());
            if (!p.empty()) std::memcpy(p.data(), poles.contents, p.size_bytes());
        }
    }
};
} // namespace

std::unique_ptr<MaterialDevice> open_material_device(std::size_t nodes, std::size_t electric, std::size_t sites,
                                                     std::size_t poles, std::string& name) {
    @autoreleasepool {
        auto gpu = MTLCreateSystemDefaultDevice();
        if (!gpu || ![gpu supportsFamily:MTLGPUFamilyApple4] || sites > UINT32_MAX)
            throw std::runtime_error("Material grid needs an Apple GPU with nonuniform dispatch");
        name = gpu.name.UTF8String;
        auto state = std::make_unique<Device>();
        state->nodes = nodes;
        state->electric = electric;
        NSError* error = nil;
        auto lib = [gpu newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
        auto function = [lib newFunctionWithName:@"materials"];
        state->pipeline = [gpu newComputePipelineStateWithFunction:function error:&error];
        if (!state->pipeline) throw std::runtime_error(error.localizedDescription.UTF8String);
        state->queue = [gpu newCommandQueue];
        auto buffer = [&](std::size_t bytes) {
            if (bytes > gpu.maxBufferLength) throw std::runtime_error("Material buffer exceeds device limit");
            return [gpu newBufferWithLength:bytes ? bytes : 8 options:MTLResourceStorageModeShared];
        };
        state->field = buffer(nodes * 6 * sizeof(double));
        state->sites = buffer(sites * sizeof(MaterialSite));
        state->poles = buffer(poles * sizeof(MaterialPole));
        if (!state->queue || !state->field || !state->sites || !state->poles)
            throw std::runtime_error("Metal material allocation failed");
        return state;
    }
}
} // namespace kr::detail
