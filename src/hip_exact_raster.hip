// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hip_exact_raster.hpp"

#include <hip/hip_runtime.h>

#include <stdexcept>
#include <string>

namespace kr::hip_raster {
namespace {
using namespace detail;
using I64 = std::int64_t;
using U64 = std::uint64_t;
constexpr int lanes = 256;

__device__ int index_1d() { return blockIdx.x * blockDim.x + threadIdx.x; }
__device__ I64 square(I64 x) { return x * x; }

// Differences have at most 31 magnitude bits. Dot and cross products fit
// signed 64 bits, but the interior capsule test needs both product words.
__device__ bool contact(Point a, Point b, Point q, I64 r, bool closed) {
    const I64 dx = b.x - a.x, dy = b.y - a.y, x = q.x - a.x, y = q.y - a.y;
    const I64 dot = x * dx + y * dy, length = square(dx) + square(dy);
    if (dot <= 0 || dot >= length) {
        const I64 d = dot <= 0 ? square(x) + square(y) : square(q.x - b.x) + square(q.y - b.y);
        return closed ? d <= square(r) : d < square(r);
    }
    const I64 cross = dx * y - dy * x;
    const U64 c = cross < 0 ? -cross : cross, rr = square(r), len = length;
    const U64 left = __umul64hi(c, c), right = __umul64hi(rr, len);
    if (left != right) return left < right;
    return closed ? c * c <= rr * len : c * c < rr * len;
}

__device__ bool contains(const Point* points, Ring ring, Point q, Test test, I64 radius) {
    const auto* v = points + ring.start;
    if (ring.count <= 2) return contact(v[0], v[ring.count - 1], q, radius, test == Test::Closed);
    bool inside = false;
    for (int i = 0, j = ring.count - 1; i < ring.count; j = i++) {
        const Point a = v[j], b = v[i];
        if (test != Test::Ring && contact(a, b, q, radius, test == Test::Closed)) return true;
        if ((a.y > q.y) == (b.y > q.y)) continue;
        const I64 cross = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x);
        if (b.y > a.y ? cross > 0 : cross < 0) inside = !inside;
    }
    return inside;
}

__global__ void rasterize(Grid g, const int* offsets, const Shape* shapes, const Point* points,
                          const Ring* holes, std::uint8_t* copper, std::uint8_t* zones, int* parent) {
    const int i = index_1d();
    if (i >= g.total) return;
    const int layer = i / g.plane, local = i % g.plane;
    const Point q{(local % g.nx) * g.pitch, (local / g.nx) * g.pitch};
    bool c = false, z = false;
    for (int j = offsets[layer]; j < offsets[layer + 1]; ++j) {
        const auto& s = shapes[j];
        if ((s.zone ? z : c) || q.x < s.lo.x || q.x > s.hi.x || q.y < s.lo.y || q.y > s.hi.y)
            continue;
        if (!contains(points, s.outer, q, s.test, s.radius)) continue;
        bool cut = false;
        for (int h = 0; h < s.holes.count && !cut; ++h)
            cut = contains(points, holes[s.holes.start + h], q, Test::Ring, 0);
        if (!cut) (s.zone ? z : c) = true;
    }
    copper[i] = c;
    zones[i] = z;
    const bool site = (g.source != Source::Zones && c) || (g.source != Source::Copper && z);
    parent[i] = site ? i : -1;
}

// Atomic path splitting. Every successful link decreases the parent, so
// concurrent unions cannot form cycles or change the component minimum.
__device__ int root(int* parent, int i) {
    for (;;) {
        const int p = atomicAdd(parent + i, 0);
        if (p == i || p < 0) return p;
        const int grand = atomicAdd(parent + p, 0);
        atomicCAS(parent + i, p, grand);
        i = p;
    }
}

__device__ void unite(int* parent, int a, int b) {
    for (;;) {
        a = root(parent, a);
        b = root(parent, b);
        if (b < 0 || a == b) return;
        const int hi = a > b ? a : b, lo = a > b ? b : a;
        if (atomicCAS(parent + hi, hi, lo) == hi) return;
    }
}

__global__ void connect(Grid g, int* parent) {
    const int i = index_1d();
    if (i >= g.total || atomicAdd(parent + i, 0) < 0) return;
    const int x = i % g.nx;
    if (x) unite(parent, i, i - 1);
    if (i % g.plane < g.nx) return;
    unite(parent, i, i - g.nx);
    if (g.connectivity == Connectivity::Eight) {
        if (x) unite(parent, i, i - g.nx - 1);
        if (x + 1 < g.nx) unite(parent, i, i - g.nx + 1);
    }
}

// Inclusive rank of each minimum within a tile. Align tiles to layers so
// even a partially filled final tile cannot affect the next layer's IDs.
__global__ void rank_roots(Grid g, int tiles, const int* parent, int* ranks, int* counts) {
    __shared__ int prefix[lanes];
    const int block = blockIdx.x, tid = threadIdx.x;
    const int local = (block % tiles) * lanes + tid;
    const int i = local < g.plane ? block / tiles * g.plane + local : -1;
    const bool minimum = i >= 0 && parent[i] == i;
    prefix[tid] = minimum;
    __syncthreads();
    for (int step = 1; step < lanes; step *= 2) {
        const int add = tid >= step ? prefix[tid - step] : 0;
        __syncthreads();
        prefix[tid] += add;
        __syncthreads();
    }
    if (minimum) ranks[i] = prefix[tid];
    if (tid == lanes - 1) counts[block] = prefix[tid];
}

__global__ void tile_offsets(int layers, int tiles, int* counts) {
    const int layer = index_1d();
    if (layer >= layers) return;
    int sum = 0;
    for (int i = layer * tiles; i < (layer + 1) * tiles; ++i) {
        const int n = counts[i];
        counts[i] = sum;
        sum += n;
    }
}

__global__ void relabel(Grid g, int tiles, int* parent, const int* ranks, const int* offsets, int* labels) {
    const int i = index_1d();
    if (i >= g.total) return;
    const int r = root(parent, i);
    labels[i] = r < 0 ? 0 : ranks[r] + offsets[(r / g.plane) * tiles + (r % g.plane) / lanes];
}

// One thread per column. Store unsquared vertical distances, -1 if empty.
__global__ void columns(Grid g, const int* labels, int* vertical) {
    const int col = index_1d();
    if (col >= g.total / g.ny) return;
    const int base = col / g.nx * g.plane + col % g.nx;
    int last = -1;
    for (int y = 0; y < g.ny; ++y) {
        const int i = base + y * g.nx;
        if (labels[i]) last = y;
        vertical[i] = last < 0 ? -1 : y - last;
    }
    last = -1;
    for (int y = g.ny - 1; y >= 0; --y) {
        const int i = base + y * g.nx;
        if (labels[i]) last = y;
        if (last >= 0 && (vertical[i] < 0 || last - y < vertical[i])) vertical[i] = last - y;
    }
}

// Lower envelope of (x-q)^2 + vertical[q]^2. A new site q wins from
// ceil((q² + vq² - p² - vp²) / (2(q-p))). C++ truncation already gives
// the ceiling for negative numerators. Only store starts inside the row.
__global__ void rows(Grid g, const int* vertical, int* sites, int* starts, U64* out) {
    const int row = index_1d();
    if (row >= g.total / g.nx) return;
    const int base = row * g.nx;
    vertical += base;
    sites += base;
    starts += base;
    int n = 0;
    for (int q = 0; q < g.nx; ++q) {
        if (vertical[q] < 0) continue;
        I64 first = 0;
        while (n) {
            const int p = sites[n - 1];
            const I64 delta = square(q) + square(vertical[q]) - square(p) - square(vertical[p]);
            const I64 width = 2LL * (q - p);
            first = delta / width + (delta % width > 0);
            if (first > starts[n - 1]) break;
            --n;
        }
        if (!n) first = 0;
        if (first < g.nx) {
            sites[n] = q;
            starts[n++] = static_cast<int>(first);
        }
    }
    int k = 0;
    for (int x = 0; x < g.nx; ++x) {
        if (k + 1 < n && starts[k + 1] <= x) ++k;
        out[base + x] = n ? square(x - sites[k]) + square(vertical[sites[k]]) : UINT64_MAX;
    }
}

void check(hipError_t status) {
    if (status != hipSuccess)
        throw std::runtime_error(std::string("HIP exact raster: ") + hipGetErrorString(status));
}

template<class T>
struct Buffer {
    T* data = nullptr;
    explicit Buffer(std::size_t n) {
        if (n) check(hipMalloc(&data, n * sizeof(T)));
    }
    explicit Buffer(const std::vector<T>& v) : Buffer(v.size()) {
        if (data) check(hipMemcpy(data, v.data(), v.size() * sizeof(T), hipMemcpyHostToDevice));
    }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { if (data) (void)hipFree(data); }
    void read(std::vector<T>& v, int n) const {
        v.resize(n);
        check(hipMemcpy(v.data(), data, v.size() * sizeof(T), hipMemcpyDeviceToHost));
    }
};

int blocks(int n) { return 1 + (n - 1) / lanes; }
}  // namespace

Result gpu(const Board& board) {
    const auto p = detail::pack(board);
    const auto g = p.grid;
    const int layers = g.total / g.plane, tiles = blocks(g.plane);
    Buffer<Point> points(p.points);
    Buffer<Shape> shapes(p.shapes);
    Buffer<Ring> holes(p.holes);
    Buffer<int> offsets(p.offsets), parent(g.total), ranks(g.total), counts(layers * tiles), labels(g.total);
    Buffer<std::uint8_t> copper(g.total), zones(g.total);
    Buffer<U64> squared(g.total);
    rasterize<<<blocks(g.total), lanes>>>(g, offsets.data, shapes.data, points.data, holes.data,
                                         copper.data, zones.data, parent.data);
    check(hipGetLastError());
    connect<<<blocks(g.total), lanes>>>(g, parent.data);
    check(hipGetLastError());
    rank_roots<<<layers * tiles, lanes>>>(g, tiles, parent.data, ranks.data, counts.data);
    check(hipGetLastError());
    tile_offsets<<<blocks(layers), lanes>>>(layers, tiles, counts.data);
    check(hipGetLastError());
    relabel<<<blocks(g.total), lanes>>>(g, tiles, parent.data, ranks.data, counts.data, labels.data);
    check(hipGetLastError());
    // Union scratch is dead after relabelling. Reuse it as per-row stacks.
    Buffer<int> vertical(g.total);
    columns<<<blocks(g.total / g.ny), lanes>>>(g, labels.data, vertical.data);
    check(hipGetLastError());
    rows<<<blocks(g.total / g.nx), lanes>>>(g, vertical.data, parent.data, ranks.data, squared.data);
    check(hipGetLastError());
    check(hipDeviceSynchronize());
    Result out;
    copper.read(out.copper, g.total);
    zones.read(out.zones, g.total);
    labels.read(out.labels, g.total);
    squared.read(out.squared, g.total);
    return out;
}
}  // namespace kr::hip_raster
