// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Compile with -fobjc-arc.
#include "kr/metal_wave_tables.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/vm_page_size.h>

namespace kr::wave_tables::detail {
namespace {
struct Params {
    Grid grid;
    std::uint32_t size;
};
static_assert(sizeof(Params) == 28 && sizeof(Copper) == 36);

constexpr char source[] = R"metal(
#include <metal_stdlib>
using namespace metal;
struct Params { int x0, y0; uint pitch, nx, ny, layers, size; };
struct Copper { int ax, ay, bx, by; uint width, clearance, layers; int net; uint kind; };

long2 point(constant Params& g, uint i) {
    return long2(g.x0, g.y0) + long2(i % g.nx, i / g.nx % g.ny) * long(g.pitch);
}

long2 gap(long2 p, long2 a, long2 b) {
    return max(long2(0), max(min(a,b) - p, p - max(a,b)));
}

bool disk(long2 p, ulong diameter) {
    ulong2 d = ulong2(abs(p));
    if (any(d > diameter / 2)) return false;
    return d.x*d.x + d.y*d.y <= diameter*diameter / 4;
}

// Compare signs and unsigned magnitudes without forming a signed dot product.
bool before(long2 p, long2 v) {
    ulong2 m = ulong2(abs(p)) * ulong2(abs(v));
    bool x = (p.x < 0) != (v.x < 0), y = (p.y < 0) != (v.y < 0);
    if (x == y) return x || (m.x == 0 && m.y == 0);
    return x ? m.x >= m.y : m.y >= m.x;
}

bool capsule(long2 p, long2 v, ulong diameter) {
    if (before(p,v)) return disk(p, diameter);
    if (before(p-v,-v)) return disk(p-v, diameter);
    ulong2 m = ulong2(abs(p)) * ulong2(abs(v.yx));
    bool opposite = ((p.x < 0) != (v.y < 0)) != ((p.y < 0) != (v.x < 0));
    ulong area = opposite ? m.x + m.y : max(m.x,m.y) - min(m.x,m.y);
    // Full 128-bit comparison. Divide the sum of squares by four
    // before multiplying, retaining both odd components of the length.
    ulong2 s = ulong2(abs(v)) * ulong2(abs(v));
    ulong q = (s.x >> 2) + (s.y >> 2), d2 = diameter * diameter;
    ulong tail = (d2 >> 2) * ((s.x & 1ul) + (s.y & 1ul));
    ulong lo = q*d2 + tail, hi = mulhi(q,d2) + ulong(lo < tail);
    ulong upper = mulhi(area,area);
    return upper == hi ? area*area <= lo : upper < hi;
}

kernel void occupancy(device const Copper* copper [[buffer(0)]],
                      device uint* counts [[buffer(1)]],
                      device ushort* bits [[buffer(2)]],
                      constant Params& g [[buffer(3)]],
                      uint i [[thread_position_in_grid]]) {
    long2 p = point(g,i);
    uint layer = 1u << (i / g.nx / g.ny);
    uint count = 0, flags = 0;
    for (uint j = 0; j < g.size; ++j) {
        Copper c = copper[j];
        if (!(layer & c.layers)) continue;
        long2 a(c.ax,c.ay), b = c.kind == 2 ? a : long2(c.bx,c.by);
        ulong d = ulong(c.width) + 2ul*c.clearance;
        long2 h = gap(p,a,b);
        if (any(h > long(d / 2))) continue;
        if (c.kind == 1 ? capsule(p-a,b-a,d) : disk(h,d)) {
            ++count;
            flags |= c.kind;
        }
    }
    counts[i] = count;
    bits[i] = ushort(flags);
}

kernel void clearance(device const Copper* copper [[buffer(0)]],
                      device uint* distances [[buffer(1)]],
                      constant Params& g [[buffer(3)]],
                      uint i [[thread_position_in_grid]]) {
    long2 p = point(g,i);
    uint layer = 1u << (i / g.nx / g.ny);
    uint best = ~0u;
    for (uint j = 0; j < g.size && best; ++j) {
        Copper c = copper[j];
        if (!(layer & c.layers)) continue;
        long2 a(c.ax,c.ay), b = c.kind == 2 ? a : long2(c.bx,c.by);
        long2 h = gap(p,a,b);
        long radius = (long(c.width) + 1) / 2 + c.clearance;
        best = min(best, uint(max(0l, max(h.x,h.y) - radius)));
    }
    distances[i] = best;
}
)metal";

struct Runtime {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = nil;
    id<MTLComputePipelineState> occupancy = nil, clearance = nil;
    std::string error;

    Runtime() {
        if (!device.hasUnifiedMemory || !(queue = [device newCommandQueue])) {
            error = "Metal unified memory or queue unavailable";
            return;
        }
        NSError* failure = nil;
        auto library = [device newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&failure];
        auto pipeline = [&](NSString* name) -> id<MTLComputePipelineState> {
            auto function = [library newFunctionWithName:name];
            return function ? [device newComputePipelineStateWithFunction:function error:&failure] : nil;
        };
        occupancy = pipeline(@"occupancy");
        clearance = pipeline(@"clearance");
        if (!occupancy || !clearance)
            error = failure ? failure.localizedDescription.UTF8String : "Metal wave kernel unavailable";
    }
};

struct Flight final : Command {
    SharedArray<Copper> dummy;
    id<MTLCommandBuffer> command = nil;

    ~Flight() override {
        // A discarded slot still owns pages referenced by the command.
        if (command) [command waitUntilCompleted];
    }

    bool wait(Report& report) override {
        @autoreleasepool {
            [command waitUntilCompleted];
            const bool ok = command.status == MTLCommandBufferStatusCompleted;
            if (!ok) report.reason = command.error ? command.error.localizedDescription.UTF8String : "Metal wave failed";
            command = nil;
            return ok;
        }
    }
};

template <class T>
id<MTLBuffer> wrap(id<MTLDevice> device, const SharedArray<T>& a, Report& report, std::size_t limit) {
    const auto bytes = page_bytes(a.size() * sizeof(T));
    auto* p = const_cast<T*>(a.data());  // Metal's input argument is void*, read-only in MSL.
    if (!p || reinterpret_cast<std::uintptr_t>(p) % vm_page_size || bytes % vm_page_size ||
        bytes > device.maxBufferLength || bytes > limit - report.aligned_bytes)
        return nil;
    auto buffer = [device newBufferWithBytesNoCopy:p length:bytes options:MTLResourceStorageModeShared deallocator:nil];
    if (buffer.contents != p || buffer.length != bytes || buffer.storageMode != MTLStorageModeShared) return nil;
    report.aligned_bytes += bytes;
    return buffer;
}
}  // namespace

std::unique_ptr<Command> submit(const FrozenWave& w, Tables& t, std::size_t limit) {
    @autoreleasepool {
        static const Runtime runtime;
        auto& r = t.report;
        if (!runtime.error.empty()) {
            r.reason = runtime.error;
            return {};
        }
        auto job = std::make_unique<Flight>();
        r.device_name = runtime.device.name.UTF8String;
        r.page_size_bytes = vm_page_size;
        if (w.copper.empty()) job->dummy.resize(1);
        auto input = wrap(runtime.device, w.copper.empty() ? job->dummy : w.copper, r, limit);
        auto counts = wrap(runtime.device, t.count, r, limit);
        auto flags = wrap(runtime.device, t.occupancy, r, limit);
        auto distances = wrap(runtime.device, t.distance_nm, r, limit);
        if (!input || !counts || !flags || !distances) {
            r.reason = "Metal shared buffer rejected or byte limit exceeded";
            r.aligned_bytes = 0;
            return {};
        }

        auto command = [runtime.queue commandBuffer];
        auto encoder = [command computeCommandEncoder];
        if (!encoder) {
            r.reason = "Metal wave encoder unavailable";
            return {};
        }
        const Params params{w.grid, static_cast<std::uint32_t>(w.copper.size())};
        [encoder setBuffer:input offset:0 atIndex:0];
        [encoder setBuffer:counts offset:0 atIndex:1];
        [encoder setBuffer:flags offset:0 atIndex:2];
        [encoder setBytes:&params length:sizeof(params) atIndex:3];
        auto dispatch = [&](id<MTLComputePipelineState> pipeline) {
            [encoder setComputePipelineState:pipeline];
            [encoder dispatchThreads:MTLSizeMake(t.count.size(), 1, 1)
               threadsPerThreadgroup:MTLSizeMake(pipeline.threadExecutionWidth, 1, 1)];
        };
        dispatch(runtime.occupancy);
        [encoder setBuffer:distances offset:0 atIndex:1];
        dispatch(runtime.clearance);
        [encoder endEncoding];
        [command commit];
        job->command = command;
        r.backend = Backend::Metal;
        r.zero_copy_verified = true;
        return job;
    }
}
}  // namespace kr::wave_tables::detail
