// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 202, sm_80+. Launch exactly 128 threads per block with describe().
#include "kr/gpu_vendor_scoped_kernels.hpp"
#include <cuda_runtime.h>

namespace kr::gpu::scoped {
namespace {
using I = long long;
using U = unsigned long long;

__device__ bool near_axis(I a, I b, I c, I d, U limit) {
    const I lo = max(min(a, b), min(c, d)), hi = min(max(a, b), max(c, d));
    return lo <= hi || U(lo) - U(hi) <= limit;
}

// A block owns one fixed record. No global append counter, so scheduling
// and the order in which the four warps finish cannot change edge order.
template <bool Filter> __device__ void compact(const Shape* shapes, unsigned* out, Params p) {
    __shared__ unsigned counts[4];
    const unsigned tid = threadIdx.x, warp = tid / 32, lane = tid % 32;
    const unsigned group = p.first_group + blockIdx.x;
    const unsigned cols = (p.count + 127) / 128, u = group / cols, v = group % cols * 128 + tid;
    bool keep = false;
    if (u < v && v < p.count) {
        const Shape a = shapes[u], b = shapes[v];
        // Class B permits a conservative sum of both clearances.
        const U gap =
            U(a.radius) + b.radius + (Filter ? U(a.clearance) + b.clearance : max(a.clearance, b.clearance));
        keep = a.net != b.net && (a.layers & b.layers) && near_axis(a.a.x, a.b.x, b.a.x, b.b.x, gap) &&
               near_axis(a.a.y, a.b.y, b.a.y, b.b.y, gap);
    }
    const unsigned mask = __ballot_sync(0xffffffffu, keep);
    if (lane == 0) counts[warp] = __popc(mask);
    __syncthreads();
    unsigned base = 0;
    if (lane == 0)
        for (unsigned i = 0; i < warp; ++i) base += counts[i];
    base = __shfl_sync(0xffffffffu, base, 0);
    out += blockIdx.x * 129;
    if (keep) out[1 + base + __popc(mask & ((1u << lane) - 1))] = v;
    if (tid == 96) out[0] = base + counts[3];
}

__device__ bool covers(Shape s, I x, I y) {
    const I dx = s.b.x - s.a.x, dy = s.b.y - s.a.y;
    I u = x - s.a.x, v = y - s.a.y;
    const U r2 = U(s.radius) * s.radius;
    if (s.kind == Kind::Box) {
        u -= min(max(u, min(0LL, dx)), max(0LL, dx));
        v -= min(max(v, min(0LL, dy)), max(0LL, dy));
    } else {
        const I dot = dx * u + dy * v, length = dx * dx + dy * dy;
        if (dot > 0 && dot < length) {
            const I cross = dx * v - dy * u;
            const U c = cross < 0 ? -cross : cross;
            const U left = __umul64hi(c, c), right = __umul64hi(r2, length);
            return left == right ? c * c <= r2 * length : left < right;
        }
        if (dot > 0) {
            u -= dx;
            v -= dy;
        }
    }
    return U(u * u + v * v) <= r2;
}
} // namespace

extern "C" __global__ void kr_adjacency(const Shape* shapes, unsigned* out, Params p) {
    compact<false>(shapes, out, p);
}

extern "C" __global__ void kr_broadphase(const Shape* shapes, unsigned* out, Params p) {
    compact<true>(shapes, out, p);
}

// Class A. Four warps stamp disjoint sets of shapes into the same 32 cells.
extern "C" __global__ void kr_raster(const Shape* shapes, unsigned* out, Params p) {
    __shared__ unsigned tile[32];
    const unsigned lane = threadIdx.x % 32, warp = threadIdx.x / 32;
    const unsigned cell = (p.first_group + blockIdx.x) * 32 + lane;
    if (!warp) tile[lane] = 0;
    __syncthreads();
    if (cell < p.cells) {
        const I x = p.first.x + I(cell % p.width) * p.pitch;
        const I y = p.first.y + I(cell / p.width) * p.pitch;
        unsigned layers = 0;
        for (U j = warp; j < p.count; j += 4) {
            const Shape s = shapes[j];
            if (covers(s, x, y)) layers |= s.layers;
        }
        atomicOr(tile + lane, layers);
    }
    __syncthreads();
    if (!warp && cell < p.cells) out[blockIdx.x * 32 + lane] = tile[lane];
}
} // namespace kr::gpu::scoped
