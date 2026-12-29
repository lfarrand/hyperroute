// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "exact_raster.hpp"
#include <unistd.h>

namespace kr::raster {
namespace {
static_assert(sizeof(Params) == 28 && sizeof(Point) == 8 && sizeof(int) == 4);
constexpr const char* source = R"metal(
#include <metal_stdlib>
using namespace metal;
struct Params { uint nx, ny, pitch, radius, vertices, polygon, test; };

long inner(long2 a, long2 b) { return a.x*b.x + a.y*b.y; }
long det(long2 a, long2 b) { return a.x*b.y - a.y*b.x; }

// Compare the full products. The low words alone wrap on long diagonal edges.
bool near_edge(long2 a, long2 b, long2 q, ulong r2, bool closed) {
    long2 v = b-a, w = q-a;
    long len = inner(v,v), projection = inner(w,v);
    ulong d;
    if (projection <= 0) d = ulong(inner(w,w));
    else if (projection >= len) d = ulong(inner(q-b,q-b));
    else {
        ulong area = abs(det(v,w));
        ulong hi = mulhi(area,area), limit = mulhi(r2,ulong(len));
        if (hi != limit) return hi < limit;
        d = area*area;
        r2 *= ulong(len);
    }
    return closed ? d <= r2 : d < r2;
}

kernel void stamp(device const int2* points [[buffer(0)]], device uchar* out [[buffer(1)]],
                  constant Params& p [[buffer(2)]], uint i [[thread_position_in_grid]]) {
    long2 q = long2(i%p.nx, i/p.nx) * long(p.pitch);
    bool inside = false;
    long2 a = long2(points[p.vertices-1]);
    for (uint j = 0; j < p.vertices; ++j) {
        long2 b = long2(points[j]);
        if (p.test != 1 && near_edge(a,b,q,ulong(p.radius)*p.radius,p.test == 2)) {
            inside = true;
            break;
        }
        if (!p.polygon) break;
        if ((a.y > q.y) != (b.y > q.y)) {
            long side = det(b-a,q-a);
            if (b.y > a.y ? side > 0 : side < 0) inside = !inside;
        }
        a = b;
    }
    out[i] = uchar(inside);
}

int root(device atomic_int* parent, int i) {
    while (i >= 0) {
        int j = atomic_load_explicit(parent+i, memory_order_relaxed);
        if (j == i) break;
        i = j;
    }
    return i;
}
// Link only a root, never an internal node. A failed exchange means retry
// from the current trees. A stale smaller root is still a safe destination.
void join_cells(device atomic_int* parent, int a, int b) {
    while (true) {
        a = root(parent,a);
        b = root(parent,b);
        if (a < 0 || b < 0 || a == b) return;
        int hi = max(a,b), expected = hi;
        if (atomic_compare_exchange_weak_explicit(parent+hi, &expected, min(a,b),
                                                 memory_order_relaxed, memory_order_relaxed)) return;
    }
}
kernel void unite(device atomic_int* parent [[buffer(0)]], constant Params& p [[buffer(2)]],
                  uint i [[thread_position_in_grid]]) {
    if (i%p.nx) join_cells(parent,int(i),int(i)-1);
    if (i>=p.nx) join_cells(parent,int(i),int(i-p.nx));
}

// Separable squared EDT. Two nearest-site scans on each row, then an
// independent minimum over rows for each output. No square roots or floats.
kernel void rows(device const ulong* seeds [[buffer(0)]], device ulong* horiz [[buffer(1)]],
                 constant Params& p [[buffer(2)]], uint y [[thread_position_in_grid]]) {
    uint start = y*p.nx, end = start+p.nx;
    ulong d = 0;
    bool found = false;
    for (uint i=start; i<end; ++i, ++d) {
        if (!seeds[i]) { d=0; found=true; }
        horiz[i] = found ? d*d : ~0ul;
    }
    found = false;
    for (uint i=end; i>start; ++d) {
        --i;
        if (!seeds[i]) { d=0; found=true; }
        if (found) horiz[i] = min(horiz[i],d*d);
    }
}
kernel void columns(device const ulong* horiz [[buffer(0)]], device ulong* out [[buffer(1)]],
                    constant Params& p [[buffer(2)]], uint i [[thread_position_in_grid]]) {
    ulong best = ~0ul;
    for (uint y=0; y<p.ny; ++y) {
        ulong h = horiz[y*p.nx+i%p.nx];
        long d = long(y)-long(i/p.nx);
        if (h != ~0ul) best = min(best,h+ulong(d*d));
    }
    out[i] = best;
}
)metal";

struct Device {
    id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> stamp, unite, rows, columns;

    Device() {
        if (!gpu.hasUnifiedMemory || page % getpagesize() != 0) return;
        NSError* error = nil;
        auto lib = [gpu newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        if (!lib) {
            NSLog(@"Exact raster compilation failed: %@", error);
            return;
        }
        auto pipeline = [&](NSString* name) {
            return [gpu newComputePipelineStateWithFunction:[lib newFunctionWithName:name] error:nil];
        };
        stamp = pipeline(@"stamp");
        unite = pipeline(@"unite");
        rows = pipeline(@"rows");
        columns = pipeline(@"columns");
        queue = [gpu newCommandQueue];
    }

    template<class T>
    id<MTLBuffer> borrow(const Table<T>& data) const {
        const auto bytes = rounded(data.size() * sizeof(T));
        if (bytes > gpu.maxBufferLength) return nil;
        return [gpu newBufferWithBytesNoCopy:const_cast<T*>(data.data()) length:bytes
                                     options:MTLResourceStorageModeShared deallocator:nil];
    }

    bool run(id<MTLComputePipelineState> pipe, const Params& p, NSUInteger count,
             id<MTLBuffer> input, id<MTLBuffer> output = nil) const {
        if (!pipe || !input || (!output && pipe != unite)) return false;
        auto work = [queue commandBuffer];
        auto enc = [work computeCommandEncoder];
        if (!enc) return false;
        [enc setComputePipelineState:pipe];
        [enc setBuffer:input offset:0 atIndex:0];
        if (output) [enc setBuffer:output offset:0 atIndex:1];
        [enc setBytes:&p length:sizeof(p) atIndex:2];
        [enc dispatchThreads:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(pipe.threadExecutionWidth,1,1)];
        [enc endEncoding];
        [work commit];
        [work waitUntilCompleted];
        return work.status == MTLCommandBufferStatusCompleted;
    }
};

const Device& device() {
    static const Device instance;
    return instance;
}
}  // namespace

bool metal_mask(const Params& p, const Table<Point>& points, Mask& out) {
    @autoreleasepool {
        const auto& d = device();
        return d.run(d.stamp, p, out.size(), d.borrow(points), d.borrow(out));
    }
}
bool metal_union(unsigned nx, Table<int>& parent) {
    @autoreleasepool {
        const auto& d = device();
        return d.run(d.unite, Params{.nx=nx}, parent.size(), d.borrow(parent));
    }
}
bool metal_edt(unsigned nx, unsigned ny, Table<std::uint64_t>& out) {
    Table<std::uint64_t> rows(out.size());
    @autoreleasepool {
        const auto& d = device();
        Params p{.nx=nx, .ny=ny};
        auto a = d.borrow(out), b = d.borrow(rows);
        return d.run(d.rows, p, ny, a, b) && d.run(d.columns, p, out.size(), b, a);
    }
}
}  // namespace kr::raster
