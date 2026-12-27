// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <hip/hip_runtime.h>

#include <algorithm>
#include <chrono>
#include "kr/bga_cost.hpp"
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
        using namespace kr::bga_cost;
        return sum(product(rounded(length_nm, 1000), w.length_per_um),
                   product(vias, w.via_penalty), product(span, w.via_span_penalty),
                   product(demand, w.congestion_penalty), product(inversions, w.crossing_inversion_penalty),
                   product(rounded(misalignment_nm, 1000000), w.target_misalign_per_mm),
                   product(mismatch, w.ring_layer_penalty), product(alternate, w.non_primary_dogbone_penalty));
    }
};

struct Assignment {
    std::int32_t overflow, span, direction, distance, mismatch, legal;

    __device__ std::int64_t cost(kr::LayerAssignWeights w) const {
        if (!legal) return std::numeric_limits<std::int64_t>::max() / 4;
        using namespace kr::bga_cost;
        return sum(product(overflow, w.alpha_overflow), product(span, w.beta_via_span),
                   product(direction, w.gamma_non_pref_dir), product(distance, w.delta_ref_plane_dist),
                   product(mismatch, w.bus_cohesion_penalty));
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

template <class Row, class Weights, class Pack>
void dispatch(std::size_t size, Weights weights, std::vector<std::int64_t>& output, Dispatches& stats, Pack pack) {
    output.resize(size);
    if (size == 0) return;
    const auto capacity = std::min<std::size_t>(size, kr::kGpu2MaxCandidatesPerChunk);
    std::vector<Row> host(capacity);
    auto rows = buffer<Row>(capacity);
    auto scores = buffer<std::int64_t>(capacity);
    for (std::size_t offset = 0; offset < size; offset += capacity) {
        const auto n = static_cast<unsigned>(std::min(capacity, size - offset));
        for (unsigned i = 0; i < n; ++i) host[i] = pack(offset + i);
        check(hipMemcpy(rows.get(), host.data(), n * sizeof(Row), hipMemcpyHostToDevice), "upload");
        // HIP events gave negative intervals on Windows. Include host delays in the WDDM check.
        const auto start = std::chrono::steady_clock::now();
        constexpr unsigned block = 256;
        evaluate<<<(n + block - 1) / block, block>>>(rows.get(), n, weights, scores.get());
        check(hipGetLastError(), "evaluate");
        check(hipDeviceSynchronize(), "hipDeviceSynchronize");
        if (std::chrono::steady_clock::now() - start > std::chrono::seconds(2))
            throw std::runtime_error("The HIP dispatch exceeded the 2 s WDDM limit at offset " +
                                     std::to_string(offset) + " for " + std::to_string(n) + " rows.");
        check(hipMemcpy(output.data() + offset, scores.get(), n * sizeof(std::int64_t),
                        hipMemcpyDeviceToHost), "download");
        ++stats.chunks;
        stats.rows += n;
    }
}

}  // namespace

void select_device(kr::BgaMacroReport& report) {
    int count = 0;
    check(hipGetDeviceCount(&count), "hipGetDeviceCount");
    std::vector<kr::BgaAdapter> adapters;
    for (int i = 0; i < count; ++i) {
        ++report.adapters_probed;
        hipDeviceProp_t prop{};
        check(hipGetDeviceProperties(&prop, i), "hipGetDeviceProperties");
        adapters.push_back({i, prop.name, prop.gcnArchName, prop.integrated != 0,
                            prop.multiProcessorCount, prop.totalGlobalMem, prop.pciBusID, prop.pciDeviceID});
    }
    const auto selected = kr::select_bga_adapter(adapters);
    if (!selected) throw std::runtime_error("No discrete gfx1201 GPU.");
    check(hipSetDevice(selected->ordinal), "hipSetDevice");
    report.selected_device = selected;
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
