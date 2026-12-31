// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <hip/hip_runtime.h>
#include "kr/exact_raster_amd.hpp"

#include <numeric>

namespace kr::raster::amd {
namespace {
using I = std::int64_t;
using U = std::uint64_t;
using Byte = std::uint8_t;
constexpr unsigned threads = 256;
unsigned blocks(unsigned n) { return (n + threads - 1) / threads; }
__device__ unsigned index1d() { return blockIdx.x * blockDim.x + threadIdx.x; }

__device__ bool hit(Params p, const Point* points, unsigned cell) {
    const I x = (cell % p.nx) * p.pitch, y = (cell / p.nx) * p.pitch;
    const bool closed = p.test == unsigned(Test::Closed);
    bool inside = false;
    Point a = points[p.vertices - 1];
    for (unsigned j = 0; j < p.vertices; ++j) {
        const Point b = points[j];
        const I dx = I(b.x) - a.x, dy = I(b.y) - a.y, u = x - a.x, v = y - a.y;
        const I cross = dx * v - dy * u;
        if (p.test != unsigned(Test::Ring)) {
            const I dot = u * dx + v * dy, len = dx * dx + dy * dy;
            U d, limit = U(p.radius) * p.radius;
            if (dot <= 0)
                d = u * u + v * v;
            else if (dot >= len)
                d = (x - b.x) * (x - b.x) + (y - b.y) * (y - b.y);
            else {
                // Both products need all 128 bits for long diagonal copper.
                const U area = cross < 0 ? -cross : cross;
                const U high = __umul64hi(area, area), bound = __umul64hi(limit, len);
                if (high != bound) {
                    d = high;
                    limit = bound;
                } else {
                    d = area * area;
                    limit *= U(len);
                }
            }
            if (d < limit || (closed && d == limit)) return true;
        }
        if (!p.polygon) break;
        if ((a.y > y) != (b.y > y) && (dy > 0 ? cross > 0 : cross < 0)) inside = !inside;
        a = b;
    }
    return inside;
}

template <class Stamp>
__global__ void stamp(const Stamp* stamps, std::size_t count, const Point* points, Byte* out, unsigned n) {
    const unsigned i = index1d();
    if (i >= n) return;
    bool occupied = false;
    for (std::size_t j = 0; j < count; ++j) {
        const auto s = stamps[j];
        const bool on = hit(s.params, points + s.offset, i);
        if (s.params.test == unsigned(Test::Clearance)) {
            occupied |= on;
            if (occupied) break;
        } else {
            occupied = j == 0 ? on : occupied && !on;
            if (!occupied) break;
        }
    }
    out[i] = occupied;
}

__global__ void init(int* parent, const Byte* mask, unsigned n) {
    const unsigned i = index1d();
    if (i < n) parent[i] = mask[i] ? int(i) : -1;
}

__device__ int root(int* parent, int i) {
    while (true) {
        const int next = atomicAdd(parent + i, 0);
        if (next == i) return i;
        const int grand = atomicAdd(parent + next, 0);
        if (grand != next) atomicCAS(parent + i, next, grand);
        i = grand;
    }
}

// Only link roots, always towards smaller cells. A competing link cannot
// split the component, and the final minimum is independent of launch order.
__device__ void join(int* parent, int a, int b) {
    while (true) {
        a = root(parent, a);
        b = root(parent, b);
        if (a == b) return;
        const int hi = max(a, b);
        if (atomicCAS(parent + hi, hi, min(a, b)) == hi) return;
    }
}

__global__ void unite(int* parent, const Byte* mask, unsigned nx, unsigned n) {
    const unsigned i = index1d();
    if (i >= n || !mask[i]) return;
    if (i % nx && mask[i - 1]) join(parent, i, i - 1);
    if (i >= nx && mask[i - nx]) join(parent, i, i - nx);
}

// Rank roots in row order. Each chunk writes disjoint ranks, then a small
// prefix scan converts the chunk totals to offsets.
__global__ void ranks(const int* parent, int* rank, int* offsets, unsigned n) {
    const unsigned chunk = index1d(), start = chunk * threads;
    if (start >= n) return;
    int count = 0;
    for (unsigned i = start; i < min(start + threads, n); ++i)
        if (parent[i] == int(i)) rank[i] = count++;
    offsets[chunk] = count;
}

__global__ void prefix(int* offsets, unsigned chunks) {
    int count = 0;
    for (unsigned i = 0; i < chunks; ++i) {
        const int k = offsets[i];
        offsets[i] = count;
        count += k;
    }
    offsets[chunks] = count;
}

__global__ void labels(int* parent, const int* rank, const int* offsets, int* ids, int* sizes, unsigned n) {
    const unsigned i = index1d();
    if (i >= n) return;
    if (atomicAdd(parent + i, 0) < 0) {
        ids[i] = -1;
        return;
    }
    const unsigned r = root(parent, i);
    const int id = rank[r] + offsets[r / threads];
    ids[i] = id;
    atomicAdd(sizes + id, 1);
}

// Horizontal nearest sites, followed by the lower envelope of vertical
// parabolas. Each thread owns a complete line. No floating intersections.
__global__ void rows(const Byte* seeds, U* horiz, unsigned nx, unsigned ny) {
    const unsigned y = index1d();
    if (y >= ny) return;
    const unsigned start = y * nx, end = start + nx;
    U d = nx;
    for (unsigned i = start; i < end; ++i, ++d) {
        if (seeds[i]) d = 0;
        horiz[i] = d < nx ? d * d : UINT64_MAX;
    }
    d = nx;
    for (unsigned i = end; i > start; ++d) {
        --i;
        if (seeds[i]) d = 0;
        if (d < nx && d * d < horiz[i]) horiz[i] = d * d;
    }
}

__global__ void columns(const U* horiz, U* out, int* site, int* first, unsigned nx, unsigned ny) {
    const unsigned x = index1d();
    if (x >= nx) return;
    int top = -1;
    for (unsigned q = 0; q < ny; ++q) {
        const U h = horiz[q * nx + x];
        if (h == UINT64_MAX) continue;
        I begin = 0;
        while (top >= 0) {
            const unsigned k = top * nx + x;
            const I p = site[k];
            // nx*ny <= INT_MAX bounds every finite sum below INT64_MAX.
            // For a nonpositive numerator q wins by row zero.
            const I delta = I(h) + I(q) * q - I(horiz[p * nx + x]) - p * p;
            begin = delta <= 0 ? 0 : 1 + (delta - 1) / (2 * (I(q) - p));
            if (begin > first[k]) break;
            --top;
        }
        if (begin < ny) {
            const unsigned k = ++top * nx + x;
            site[k] = q;
            first[k] = int(begin);
        }
    }
    for (unsigned y = ny; y-- > 0;) {
        while (top >= 0 && first[top * nx + x] > int(y)) --top;
        U distance = UINT64_MAX;
        if (top >= 0) {
            const I p = site[top * nx + x], d = I(y) - p;
            distance = horiz[p * nx + x] + U(d * d);
        }
        out[y * nx + x] = distance;
    }
}
}  // namespace

Backend::~Backend() {
    if (scratch_) (void)hipFree(scratch_);
}

Fallback Backend::prepare(std::size_t bytes) {
    if (bytes > options_.budget) return Fallback::Budget;
    if (bytes > capacity_) {
        int count;
        if (hipGetDeviceCount(&count) != hipSuccess || count == 0) return Fallback::Unavailable;
        if (scratch_ && hipFree(scratch_) != hipSuccess) return Fallback::DeviceError;
        scratch_ = nullptr;
        capacity_ = 0;
        const auto status = hipMalloc(&scratch_, bytes);
        if (status == hipErrorOutOfMemory) return Fallback::Budget;
        if (status != hipSuccess) return Fallback::DeviceError;
        capacity_ = bytes;
    }
    if (options_.poison && hipMemset(scratch_, 0xa5, capacity_) != hipSuccess) return Fallback::DeviceError;
    return Fallback::None;
}

Fallback Backend::hip_masks(std::span<const Stamp> stamps, std::span<const Point> points, Mask& out) {
    const auto status = prepare(stamps.size_bytes() + points.size_bytes() + out.size());
    if (status != Fallback::None) return status;
    auto* s = static_cast<Stamp*>(scratch_);
    auto* p = reinterpret_cast<Point*>(s + stamps.size());
    auto* result = reinterpret_cast<Byte*>(p + points.size());
    if (!stamps.empty() &&
        (hipMemcpy(s, stamps.data(), stamps.size_bytes(), hipMemcpyHostToDevice) != hipSuccess ||
         hipMemcpy(p, points.data(), points.size_bytes(), hipMemcpyHostToDevice) != hipSuccess))
        return Fallback::DeviceError;
    stamp<<<blocks(out.size()), threads>>>(s, stamps.size(), p, result, out.size());
    if (hipGetLastError() != hipSuccess || hipDeviceSynchronize() != hipSuccess ||
        hipMemcpy(out.data(), result, out.size(), hipMemcpyDeviceToHost) != hipSuccess)
        return Fallback::DeviceError;
    return Fallback::None;
}

Fallback Backend::hip_labels(int nx, std::span<const Byte> surviving, Islands& out) {
    const auto n = surviving.size();
    const unsigned chunks = blocks(n);
    const auto status = prepare((4 * n + chunks + 1) * sizeof(int) + n);
    if (status != Fallback::None) return status;
    auto* parent = static_cast<int*>(scratch_);
    auto *rank = parent + n, *ids = rank + n, *sizes = ids + n, *offsets = sizes + n;
    auto* mask = reinterpret_cast<Byte*>(offsets + chunks + 1);
    out.ids.resize(n);
    if (hipMemcpy(mask, surviving.data(), n, hipMemcpyHostToDevice) != hipSuccess ||
        hipMemset(sizes, 0, n * sizeof(int)) != hipSuccess)
        return Fallback::DeviceError;
    init<<<chunks, threads>>>(parent, mask, n);
    if (hipGetLastError() != hipSuccess) return Fallback::DeviceError;
    unite<<<chunks, threads>>>(parent, mask, nx, n);
    if (hipGetLastError() != hipSuccess) return Fallback::DeviceError;
    ranks<<<blocks(chunks), threads>>>(parent, rank, offsets, n);
    if (hipGetLastError() != hipSuccess) return Fallback::DeviceError;
    prefix<<<1, 1>>>(offsets, chunks);
    if (hipGetLastError() != hipSuccess) return Fallback::DeviceError;
    labels<<<chunks, threads>>>(parent, rank, offsets, ids, sizes, n);
    unsigned count;
    if (hipGetLastError() != hipSuccess || hipDeviceSynchronize() != hipSuccess ||
        hipMemcpy(&count, offsets + chunks, sizeof(count), hipMemcpyDeviceToHost) != hipSuccess || count > n ||
        hipMemcpy(out.ids.data(), ids, n * sizeof(int), hipMemcpyDeviceToHost) != hipSuccess)
        return Fallback::DeviceError;
    if (count) {
        out.sizes.resize(count);
        if (hipMemcpy(out.sizes.data(), sizes, count * sizeof(int), hipMemcpyDeviceToHost) != hipSuccess)
            return Fallback::DeviceError;
        out.count = std::accumulate(out.sizes.begin(), out.sizes.end(), 0);
        out.main = int(std::max_element(out.sizes.begin(), out.sizes.end()) - out.sizes.begin());
    }
    return Fallback::None;
}

Fallback Backend::hip_edt(int nx, int ny, std::span<const Byte> seeds, Table<U>& out) {
    const auto n = seeds.size();
    const auto status = prepare(n * (2 * sizeof(U) + 2 * sizeof(int) + 1));
    if (status != Fallback::None) return status;
    auto* horiz = static_cast<U*>(scratch_);
    auto* result = horiz + n;
    auto* site = reinterpret_cast<int*>(result + n);
    auto* first = site + n;
    auto* input = reinterpret_cast<Byte*>(first + n);
    out.resize(n);
    if (hipMemcpy(input, seeds.data(), n, hipMemcpyHostToDevice) != hipSuccess) return Fallback::DeviceError;
    rows<<<blocks(ny), threads>>>(input, horiz, nx, ny);
    if (hipGetLastError() != hipSuccess) return Fallback::DeviceError;
    columns<<<blocks(nx), threads>>>(horiz, result, site, first, nx, ny);
    if (hipGetLastError() != hipSuccess || hipDeviceSynchronize() != hipSuccess ||
        hipMemcpy(out.data(), result, n * sizeof(U), hipMemcpyDeviceToHost) != hipSuccess)
        return Fallback::DeviceError;
    return Fallback::None;
}
}  // namespace kr::raster::amd
