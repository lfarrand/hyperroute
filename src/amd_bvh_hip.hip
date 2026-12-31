// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/amd_bvh_rayquery.hpp"

#include "hip_library.hpp"

#include <hip/hip_runtime.h>

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace kr::amd_bvh {
namespace {
using Word = std::uint32_t;
using Key = std::uint64_t;
using I = std::int64_t;

void check(hipError_t status) {
    if (status != hipSuccess) throw std::runtime_error(hipGetErrorString(status));
}

// The HIP runtime or compiler alone does not show that HIP RT is available.
bool probe_hiprt() {
#ifdef _WIN32
    return detail::exports_symbol({L"hiprt.dll", L"hiprt64.dll", L"hiprt0300064.dll", L"hiprt0200564.dll",
                                   L"hiprt0200364.dll", L"amdhip64_7.dll", L"amdhip64_6.dll", L"amdhip64.dll"},
                                  "hiprtCreateContext");
#else
    return detail::exports_symbol({"libhiprt.so", "libhiprt64.so", "libhiprt0300064.so", "libhiprt0200564.so",
                                   "libhiprt0200364.so"},
                                  "hiprtCreateContext");
#endif
}

struct DeviceScope {
    int previous;
    DeviceScope(Result& result) {
        check(hipGetDevice(&previous));
        int count = 0;
        check(hipGetDeviceCount(&count));
        int selected = previous;
        hipDeviceProp_t props{};
        for (int i = 0; i < count; ++i) {
            check(hipGetDeviceProperties(&props, i));
            if (!props.integrated) {
                selected = i;
                break;
            }
        }
        check(hipGetDeviceProperties(&props, selected));
        result.device = props.name;
        result.architecture = props.gcnArchName;
        check(hipSetDevice(selected));
    }
    ~DeviceScope() { (void)hipSetDevice(previous); }
};

template <class T> struct Array {
    T* ptr = nullptr;
    explicit Array(std::size_t n) { check(hipMalloc(&ptr, n * sizeof(T))); }
    Array(const Array&) = delete;
    Array& operator=(const Array&) = delete;
    ~Array() { (void)hipFree(ptr); }
};

__device__ Word spread(Word x) {
    x = (x | (x << 8)) & 0x00ff00ffu;
    x = (x | (x << 4)) & 0x0f0f0f0fu;
    x = (x | (x << 2)) & 0x33333333u;
    return (x | (x << 1)) & 0x55555555u;
}

// Quantize only the sort key. Unsigned distances from the board minimum
// and the midpoint formula work even for a box spanning the entire domain.
__device__ Word axis(I lo, I hi, I base, Word shift) {
    Key midpoint = (Key(lo) - Key(base)) + ((Key(hi) - Key(lo)) >> 1);
    return spread(Word(midpoint >> shift));
}

__global__ void morton(const Box* boxes, Key* keys, Word n, Word capacity, I x, I y, Word sx, Word sy) {
    Word i = blockDim.x * blockIdx.x + threadIdx.x;
    if (i >= capacity) return;
    if (i >= n) {
        keys[i] = UINT64_MAX;
        return;
    }
    Box b = boxes[i];
    Word code = axis(b.xmin, b.xmax, x, sx) | (axis(b.ymin, b.ymax, y, sy) << 1);
    keys[i] = (Key(code) << 32) | i;  // unique even for coincident leaves
}

// Each stage is a disjoint compare-exchange network. Launch order on the
// same stream supplies the global barrier between bitonic sort stages.
__global__ void sort_stage(Key* keys, Word capacity, Word span, Word step) {
    Word a = blockDim.x * blockIdx.x + threadIdx.x;
    Word b = a ^ step;
    if (a >= capacity || b <= a) return;
    Key x = keys[a], y = keys[b];
    if ((a & span) ? x < y : x > y) {
        keys[a] = y;
        keys[b] = x;
    }
}

__global__ void leaves(const Box* boxes, const Key* keys, Box* tree, Word n, Word capacity) {
    Word i = blockDim.x * blockIdx.x + threadIdx.x;
    if (i < capacity)
        tree[capacity + i] = i < n ? boxes[Word(keys[i])] : Box{INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
}

__host__ __device__ Box unite(Box a, Box b) {
    return {a.xmin < b.xmin ? a.xmin : b.xmin, a.ymin < b.ymin ? a.ymin : b.ymin,
            a.xmax > b.xmax ? a.xmax : b.xmax, a.ymax > b.ymax ? a.ymax : b.ymax};
}

__global__ void parents(Box* tree, Word level) {
    Word i = blockDim.x * blockIdx.x + threadIdx.x;
    if (i >= level) return;
    Word node = level + i;
    tree[node] = unite(tree[2 * node], tree[2 * node + 1]);
}

// One thread owns one output row. Walk the implicit binary heap without
// a bounded traversal stack. After a leaf or a pruned subtree, climb past
// completed right children to the first unvisited right sibling.
__global__ void traverse(const Box* tree, const Key* keys, Word capacity, const Segment* queries,
                         Word count, Word stride, Word* bits) {
    Word q = blockDim.x * blockIdx.x + threadIdx.x;
    if (q >= count) return;
    Segment s = queries[q];
    Box r = unite({s.x0, s.y0, s.x0, s.y0}, {s.x1, s.y1, s.x1, s.y1});
    Word node = 1;
    while (node) {
        Box b = tree[node];
        if (b.xmin <= b.xmax && b.xmin <= r.xmax && r.xmin <= b.xmax && b.ymin <= r.ymax &&
            r.ymin <= b.ymax) {
            if (node < capacity) {
                node *= 2;
                continue;
            }
            Word i = Word(keys[node - capacity]);
            bits[Key(q) * stride + i / 32] |= 1u << (i % 32);
        }
        while (node & 1)
            node >>= 1;
        if (node) ++node;
    }
}

constexpr Word threads = 128;
Word blocks(Word n) {
    return (n - 1) / threads + 1;
}

Word shift(I low, I high) {
    return std::max(0, int(std::bit_width(Key(high) - Key(low))) - 16);
}
}  // namespace

Result hip_lbvh(Primitives copper, Queries queries) {
    detail::Batch batch(copper, queries);
    Result result;
    if (!batch.words || !batch.count) return result;
    if (copper.size() > (1u << 30)) throw std::length_error("HIP tree too large");
    DeviceScope selected(result);
    result.hiprt_available = probe_hiprt();
    const Word n = static_cast<Word>(copper.size());
    const Word capacity = std::bit_ceil(n);
    const Key words = Key(batch.words) * batch.count;
    Array<Box> boxes(n), tree(2 * capacity);
    Array<Key> keys(capacity);
    Array<Segment> segments(batch.count);
    Array<Word> hits(words);
    check(hipMemcpy(boxes.ptr, batch.boxes.data(), n * sizeof(Box), hipMemcpyHostToDevice));
    check(hipMemcpy(segments.ptr, queries.data(), queries.size_bytes(), hipMemcpyHostToDevice));
    check(hipMemset(hits.ptr, 0, words * sizeof(Word)));

    Box board = batch.boxes.front();
    for (auto b : batch.boxes)
        board = unite(board, b);
    morton<<<blocks(capacity), threads>>>(boxes.ptr, keys.ptr, n, capacity, board.xmin, board.ymin,
                                          shift(board.xmin, board.xmax), shift(board.ymin, board.ymax));
    check(hipGetLastError());
    for (Word span = 2; span <= capacity; span *= 2) {
        for (Word step = span / 2; step; step /= 2) {
            sort_stage<<<blocks(capacity), threads>>>(keys.ptr, capacity, span, step);
            check(hipGetLastError());
        }
    }
    leaves<<<blocks(capacity), threads>>>(boxes.ptr, keys.ptr, tree.ptr, n, capacity);
    check(hipGetLastError());
    for (Word level = capacity / 2; level; level /= 2) {
        parents<<<blocks(level), threads>>>(tree.ptr, level);
        check(hipGetLastError());
    }
    traverse<<<blocks(batch.count), threads>>>(tree.ptr, keys.ptr, capacity, segments.ptr, batch.count,
                                               batch.words, hits.ptr);
    check(hipGetLastError());
    std::vector<Word> bits(words);
    check(hipMemcpy(bits.data(), hits.ptr, words * sizeof(Word), hipMemcpyDeviceToHost));
    batch.confirm(result, queries, bits.data());
    result.backend = Backend::HipLbvh;
    return result;
}
}  // namespace kr::amd_bvh
