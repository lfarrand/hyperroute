// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <hip/hip_runtime.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

#include "scores.hpp"

namespace gpu2 {
namespace {

void check(hipError_t status, const char* operation) {
    if (status != hipSuccess)
        throw std::runtime_error(std::string(operation) + ": " + hipGetErrorString(status));
}

// Transfer only the data for one chunk. Keep all geometry on the CPU.
struct Escape {
    std::int64_t length_nm, misalignment_nm;
    std::int32_t vias, span, demand, inversions, mismatch, alternate;

    __device__ std::int64_t cost(kr::BgaScoringWeights w) const {
        return ((length_nm + 500) / 1000) * w.length_per_um +
               ((misalignment_nm + 500000) / 1000000) * w.target_misalign_per_mm +
               vias * w.via_penalty + span * w.via_span_penalty + demand * w.congestion_penalty +
               inversions * w.crossing_inversion_penalty + mismatch * w.ring_layer_penalty +
               alternate * w.non_primary_dogbone_penalty;
    }
};

struct Assignment {
    std::int32_t overflow, span, direction, distance, mismatch, legal;

    __device__ std::int64_t cost(kr::LayerAssignWeights w) const {
        if (!legal) return std::numeric_limits<std::int64_t>::max() / 4;
        return overflow * w.alpha_overflow + span * w.beta_via_span + direction * w.gamma_non_pref_dir +
               distance * w.delta_ref_plane_dist + mismatch * w.bus_cohesion_penalty;
    }
};

template <class Row, class Weights>
__global__ void evaluate(const Row* rows, unsigned count, Weights weights, std::int64_t* scores) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < count) scores[i] = rows[i].cost(weights);
}

template <class T>
auto buffer(std::size_t count) {
    T* data = nullptr;
    check(hipMalloc(&data, count * sizeof(T)), "hipMalloc");
    return std::unique_ptr<T, decltype(&hipFree)>(data, hipFree);
}

auto event() {
    hipEvent_t handle = nullptr;
    check(hipEventCreate(&handle), "hipEventCreate");
    return std::unique_ptr<std::remove_pointer_t<hipEvent_t>, decltype(&hipEventDestroy)>(handle, hipEventDestroy);
}

template <class Row, class Weights, class Pack>
void dispatch(std::size_t size, Weights weights, std::vector<std::int64_t>& output, Dispatches& stats, Pack pack) {
    output.resize(size);
    if (size == 0) return;
    const auto capacity = std::min<std::size_t>(size, kr::kGpu2MaxCandidatesPerChunk);
    std::vector<Row> host(capacity);
    auto rows = buffer<Row>(capacity);
    auto scores = buffer<std::int64_t>(capacity);
    auto start = event();
    auto stop = event();
    for (std::size_t offset = 0; offset < size; offset += capacity) {
        const auto n = static_cast<unsigned>(std::min(capacity, size - offset));
        for (unsigned i = 0; i < n; ++i) host[i] = pack(offset + i);
        check(hipMemcpy(rows.get(), host.data(), n * sizeof(Row), hipMemcpyHostToDevice), "upload");
        check(hipEventRecord(start.get()), "start");
        constexpr unsigned block = 256;
        evaluate<<<(n + block - 1) / block, block>>>(rows.get(), n, weights, scores.get());
        check(hipGetLastError(), "evaluate");
        check(hipEventRecord(stop.get()), "stop");
        check(hipEventSynchronize(stop.get()), "hipEventSynchronize");
        // Check the WDDM limit before the next launch. Do not use this value for speed comparisons.
        float ms = 0;
        check(hipEventElapsedTime(&ms, start.get(), stop.get()), "hipEventElapsedTime");
        if (!std::isfinite(ms) || ms < 0 || ms > 2000)
            throw std::runtime_error("The HIP dispatch failed the WDDM check.");
        check(hipMemcpy(output.data() + offset, scores.get(), n * sizeof(std::int64_t),
                        hipMemcpyDeviceToHost), "download");
        ++stats.chunks;
        stats.rows += n;
    }
}

}  // namespace

void select_device() {
    int count = 0;
    check(hipGetDeviceCount(&count), "hipGetDeviceCount");
    for (int i = 0; i < count; ++i) {
        hipDeviceProp_t prop{};
        check(hipGetDeviceProperties(&prop, i), "hipGetDeviceProperties");
        if (std::string_view(prop.name).find("RX 9070 XT") == std::string_view::npos ||
            !std::string_view(prop.gcnArchName).starts_with("gfx1201")) continue;
        check(hipSetDevice(i), "hipSetDevice");
        std::cout << "device=" << i << " name=" << prop.name << " arch=" << prop.gcnArchName
                  << " chunk_cap=" << kr::kGpu2MaxCandidatesPerChunk << '\n';
        return;
    }
    throw std::runtime_error("HIP did not find an RX 9070 XT (gfx1201).");
}

void score(const kr::BgaCandidateBatch& b, kr::BgaScoringWeights weights,
           std::vector<std::int64_t>& output, Dispatches& stats) {
    dispatch<Escape>(b.size(), weights, output, stats, [&](std::size_t i) {
        return Escape{b.length_nm[i], b.target_misalign_nm[i], b.via_count[i], b.via_span_layers[i],
                      b.channel_demand[i], b.crossing_inversions[i], b.ring_layer_mismatch[i],
                      b.non_primary_dogbone[i]};
    });
}

void score(const kr::LayerAssignBatch& b, kr::LayerAssignWeights weights,
           std::vector<std::int64_t>& output, Dispatches& stats) {
    dispatch<Assignment>(b.size(), weights, output, stats, [&](std::size_t i) {
        return Assignment{b.tile_overflow_delta[i], b.via_span_cost[i], b.non_pref_dir_penalty[i],
                          b.ref_plane_dist_penalty[i], b.bus_mismatch_penalty[i], b.legal[i]};
    });
}

}  // namespace gpu2
