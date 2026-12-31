// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/amd_rdna_squeeze.hpp"
#include <hip/hip_runtime.h>
#include <algorithm>
#include <climits>
#include <memory>
#include <stdexcept>

namespace kr::rdna {
namespace {
void check(hipError_t status) {
    if (status != hipSuccess) throw std::runtime_error(hipGetErrorString(status));
}

template <class T> auto allocate(size_t size) {
    T* ptr = nullptr;
    check(hipMalloc(&ptr, size * sizeof(T)));
    return std::unique_ptr<T, decltype(&hipFree)>(ptr, hipFree);
}

// One wave owns a row and its compacted output. All lanes participate even
// in a short final tile. Only the 16-lane DPP row boundaries need horizontal loads.
__global__ void wave_rows(const int* margins, Index columns, Index rows, Index* edges, Index* counts,
                          std::int64_t* stencil, int* minima) {
    const Index lane = threadIdx.x;
    const Index row = blockIdx.x;
    const Index start = row * columns;
    int best = INT_MAX;
    Index count = 0;
    for (std::uint64_t tile = 0; tile < columns; tile += 32) {
        const auto x = tile + lane;
        const auto i = start + x;
        const bool valid = x < columns;
        const int value = valid ? margins[i] : 0;
        const Index mask = static_cast<Index>(__ballot(value < 0));
        Index prefix = value < 0;
        for (int offset = 1; offset < 32; offset <<= 1) {
            const Index prev = __shfl_up(prefix, offset, 32);
            if (lane >= static_cast<Index>(offset)) prefix += prev;
        }
        if (value < 0) edges[start + count + prefix - 1] = i;
        count += __popc(mask);
        int left = __hip_move_dpp(value, 0x111, 0xf, 0xf, true);  // row_shr:1
        int right = __hip_move_dpp(value, 0x101, 0xf, 0xf, true); // row_shl:1
        if (valid) {
            best = min(best, value);
            if (lane % 16 == 0 && x) left = margins[i - 1];
            if (lane % 16 == 15 && x + 1 < columns) right = margins[i + 1];
            stencil[i] = -4LL * value + (x ? left : 0) + (x + 1 < columns ? right : 0) +
                         (row ? margins[i - columns] : 0) + (row + 1 < rows ? margins[i + columns] : 0);
        }
    }
    for (int offset = 16; offset; offset >>= 1)
        best = min(best, __shfl_xor(best, offset, 32));
    if (!lane) {
        minima[row] = best;
        counts[row] = count;
    }
}
} // namespace

Reduction wave32(std::span<const int> margins, Index columns) {
    hipDeviceProp_t props{};
    int device = 0;
    check(hipGetDevice(&device));
    check(hipGetDeviceProperties(&props, device));
    if (props.warpSize != 32) throw std::runtime_error("Wave32 unavailable");
    const Index rows = margins.size() / columns;
    auto input = allocate<int>(margins.size());
    auto compact = allocate<Index>(margins.size());
    auto counts = allocate<Index>(rows);
    auto stencil = allocate<std::int64_t>(margins.size());
    auto minima = allocate<int>(rows);
    check(hipMemcpy(input.get(), margins.data(), margins.size_bytes(), hipMemcpyHostToDevice));
    wave_rows<<<rows, 32>>>(input.get(), columns, rows, compact.get(), counts.get(), stencil.get(),
                            minima.get());
    check(hipGetLastError());
    Reduction result;
    result.device = std::string(props.name) + " " + props.gcnArchName;
    result.minima.resize(rows);
    result.stencil.resize(margins.size());
    std::vector<Index> sizes(rows), indices(margins.size());
    check(hipMemcpy(sizes.data(), counts.get(), rows * sizeof(Index), hipMemcpyDeviceToHost));
    check(hipMemcpy(indices.data(), compact.get(), margins.size_bytes(), hipMemcpyDeviceToHost));
    check(hipMemcpy(result.minima.data(), minima.get(), rows * sizeof(int), hipMemcpyDeviceToHost));
    check(hipMemcpy(result.stencil.data(), stencil.get(), margins.size() * sizeof(std::int64_t),
                    hipMemcpyDeviceToHost));
    for (Index r = 0; r < rows; ++r) {
        if (sizes[r] > columns) throw std::runtime_error("invalid compacted row");
        const auto first = indices.begin() + r * columns;
        result.edges.insert(result.edges.end(), first, first + sizes[r]);
    }
    result.live = true;
    return result;
}
} // namespace kr::rdna
