// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_wave_tables_metal.hpp"

namespace kr::gpu::metal::detail {
namespace {
static_assert(sizeof(Offset) == 4 && sizeof(Edge) == 8);
constexpr auto source = R"metal(
#include <metal_stdlib>
using namespace metal;
kernel void padded(device const uint* cells, device const ushort* count, device const uchar* rim,
                   device const short2* disk, device uint* blocker, device ushort* occupancy,
                   constant uint* shape, uint i [[thread_position_in_grid]]) {
    uint w = shape[0], h = shape[1], plane = w*h;
    long2 centre(i % w, (i % plane) / w);
    uint result = ~0u;
    ushort high = 0;
    for (uint j = 0; j < shape[2]; ++j) {
        long2 p = centre + long2(disk[j]);
        if (any(p < 0) || p.x >= w || p.y >= h) {
            result = ~1u;
            continue;
        }
        uint k = (i / plane)*plane + uint(p.y)*w + uint(p.x);
        high = max(high,count[k]);
        uint word = cells[k], owner = word & 0x0fffffffu;
        if ((word & 0x10000000u) || owner == 0x0ffffffeu) result = ~1u;
        if (owner != 0x0fffffffu) {
            if (result == ~0u) result = owner;
            else if (result != owner) result = ~1u;
        }
    }
    blocker[i] = result;
    occupancy[i] = (count[i] || rim[i]) ? high : 0;
}

kernel void relax(device const uint* row, device const uint2* edges,
                  device const ulong* old, device ulong* next, device atomic_uint* changed,
                  uint i [[thread_position_in_grid]]) {
    ulong best = old[i];
    for (uint j = row[i]; j < row[i+1]; ++j) {
        uint2 edge = edges[j];
        ulong suffix = old[edge.x];
        if (suffix != ~0ul) best = min(best, suffix + ulong(edge.y));
    }
    next[i] = best;
    if (best != old[i]) atomic_store_explicit(changed, 1u, memory_order_relaxed);
}
)metal";

template <class T> id<MTLBuffer> share(const Device& device, const Pages<T>& pages, Dispatch& report) {
    auto ptr = const_cast<T*>(pages.data());
    const auto bytes = page_bytes(pages.size() * sizeof(T));
    if (bytes > device.gpu.maxBufferLength) throw std::runtime_error("Metal shared buffer limit exceeded");
    auto b = [device.gpu newBufferWithBytesNoCopy:ptr
                                           length:bytes
                                          options:MTLResourceStorageModeShared
                                      deallocator:nil];
    if (!b || b.contents != ptr) throw std::runtime_error("Metal refused shared pages");
    ++report.identical_buffers;
    return b;
}
} // namespace

void compute(const Wave& w, Occupancy& out) {
    @autoreleasepool {
        Device d;
        out.run = {"metal", d.gpu.name.UTF8String, {}};
        auto pipeline = d.pipeline(source, @"padded");
        id<MTLBuffer> buffers[] = {share(d, w.cells, out.run),        share(d, w.count, out.run),
                                   share(d, w.rim_conflict, out.run), share(d, w.disk, out.run),
                                   share(d, out.blocker, out.run),    share(d, out.maximum, out.run)};
        uint32_t shape[] = {w.width, w.height, uint32_t(w.disk.size())};
        d.launch(pipeline, w.cells.size(), [&](auto enc) {
            for (unsigned i = 0; i < 6; ++i) [enc setBuffer:buffers[i] offset:0 atIndex:i];
            [enc setBytes:shape length:sizeof(shape) atIndex:6];
        });
    }
}

void compute(const StaticGraph& g, Distances& out) {
    Pages<uint64_t> scratch(out.cost.size());
    @autoreleasepool {
        Device d;
        out.run = {"metal", d.gpu.name.UTF8String, {}};
        auto pipeline = d.pipeline(source, @"relax");
        auto row = share(d, g.row, out.run);
        auto edges = g.edges.empty() ? row : share(d, g.edges, out.run);
        auto a = share(d, out.cost, out.run), b = share(d, scratch, out.run);
        auto changed = d.buffer(sizeof(uint32_t));
        auto flag = static_cast<uint32_t*>(changed.contents);
        // One synchronous round extends all suffixes by one edge. Even with
        // zero-cost cycles, a shortest simple walk has at most n-1 edges.
        for (std::size_t pass = 0; pass < out.cost.size() && pass < g.max_metal_rounds; ++pass) {
            @autoreleasepool {
                *flag = 0;
                d.launch(pipeline, out.cost.size(), [&](auto enc) {
                    [enc setBuffer:row offset:0 atIndex:0];
                    [enc setBuffer:edges offset:0 atIndex:1];
                    [enc setBuffer:a offset:0 atIndex:2];
                    [enc setBuffer:b offset:0 atIndex:3];
                    [enc setBuffer:changed offset:0 atIndex:4];
                });
                if (!*flag) return;
                std::swap(a, b);
                out.cost.swap(scratch);
            }
        }
        throw std::runtime_error("static relaxation round limit reached");
    }
}
} // namespace kr::gpu::metal::detail
