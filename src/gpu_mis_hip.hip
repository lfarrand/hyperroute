// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Step GPU1 (plan item 83, Phase 2): optional HIP fixed-point scoring and
// bulk conflict-graph local-maxima MIS backend for discrete gfx1201 GPUs.
//
// Strict contract:
//  * Never assume HIP device ordinal 0; always call hipSetDevice(device_ordinal).
//  * Pure int64_t saturated fixed-point scoring (zero floating-point ops).
//  * Every kernel launch + synchronize stays within WDDM TDR bounds (<= 2 s).
//  * Output is strictly advisory; CPU select_conflict_mis() sanitizes and
//    verifies independence, maximality, and canonical tie-breaking.

#include "gpu_mis_hip.hpp"

#include <hip/hip_runtime.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <unordered_map>
#include <vector>

namespace kr::detail {
namespace {

struct DeviceMetricsRow {
    std::int64_t wire_length_nm;
    std::int32_t via_count;
    std::int32_t bend_count;
    std::int32_t congestion_cost_fp;
    std::int32_t history_cost_fp;
    std::int32_t conflict_degree;
    std::int32_t priority_bonus_fp;
};

struct DeviceWeights {
    std::int64_t length_weight;
    std::int64_t via_weight;
    std::int64_t bend_weight;
    std::int64_t congestion_weight;
    std::int64_t history_weight;
    std::int64_t degree_weight;
    std::int64_t priority_weight;
};

__device__ std::int64_t dev_sat_add_i64(std::int64_t a, std::int64_t b) {
    constexpr std::int64_t kMax = 9223372036854775807LL;
    constexpr std::int64_t kMin = (-9223372036854775807LL - 1LL);
    if (b > 0 && a > kMax - b) return kMax;
    if (b < 0 && a < kMin - b) return kMin;
    return a + b;
}

__device__ std::int64_t dev_sat_mul_i64(std::int64_t a, std::int64_t b) {
    if (a == 0 || b == 0) return 0;
    constexpr std::int64_t kMax = 9223372036854775807LL;
    constexpr std::int64_t kMin = (-9223372036854775807LL - 1LL);
    const bool neg = (a < 0) != (b < 0);
    const std::uint64_t ua =
        a < 0 ? (0ULL - static_cast<std::uint64_t>(a)) : static_cast<std::uint64_t>(a);
    const std::uint64_t ub =
        b < 0 ? (0ULL - static_cast<std::uint64_t>(b)) : static_cast<std::uint64_t>(b);
    const std::uint64_t limit =
        neg ? (static_cast<std::uint64_t>(kMax) + 1ULL) : static_cast<std::uint64_t>(kMax);
    if (ua > limit / ub) return neg ? kMin : kMax;
    const std::uint64_t prod = ua * ub;
    if (neg) {
        if (prod == limit) return kMin;
        return -static_cast<std::int64_t>(prod);
    }
    return static_cast<std::int64_t>(prod);
}

__global__ void score_candidates_hip_kernel(const DeviceMetricsRow* rows,
                                            unsigned count,
                                            DeviceWeights w,
                                            std::int64_t* out_scores) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    const DeviceMetricsRow r = rows[i];
    std::int64_t s = 0;
    s = dev_sat_add_i64(s, dev_sat_mul_i64(r.wire_length_nm, w.length_weight));
    s = dev_sat_add_i64(s, dev_sat_mul_i64(static_cast<std::int64_t>(r.via_count), w.via_weight));
    s = dev_sat_add_i64(s, dev_sat_mul_i64(static_cast<std::int64_t>(r.bend_count), w.bend_weight));
    s = dev_sat_add_i64(s, dev_sat_mul_i64(static_cast<std::int64_t>(r.congestion_cost_fp), w.congestion_weight));
    s = dev_sat_add_i64(s, dev_sat_mul_i64(static_cast<std::int64_t>(r.history_cost_fp), w.history_weight));
    s = dev_sat_add_i64(s, dev_sat_mul_i64(static_cast<std::int64_t>(r.conflict_degree), w.degree_weight));
    s = dev_sat_add_i64(s, dev_sat_mul_i64(static_cast<std::int64_t>(r.priority_bonus_fp), w.priority_weight));
    out_scores[i] = s;
}

__device__ bool dev_higher_priority(const std::int64_t* canon_scores, int ca, int cb) {
    const std::int64_t sa = canon_scores[ca];
    const std::int64_t sb = canon_scores[cb];
    if (sa != sb) return sa > sb;
    return ca < cb;
}

__global__ void find_local_maxima_hip_kernel(const int* row_ptr,
                                             const int* col_idx,
                                             const int* net_group,
                                             const int* net_ptr,
                                             const int* net_members,
                                             const std::int64_t* canon_scores,
                                             const std::uint8_t* active,
                                             int enforce_one_per_net,
                                             int chunk_begin,
                                             int chunk_count,
                                             std::uint8_t* round_pick,
                                             int* any_picked) {
    const int tid = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    if (tid >= chunk_count) return;
    const int cu = chunk_begin + tid;
    if (!active[cu]) {
        round_pick[cu] = 0;
        return;
    }
    const int beg = row_ptr[cu];
    const int end = row_ptr[cu + 1];
    for (int e = beg; e < end; ++e) {
        const int cv = col_idx[e];
        if (active[cv] && dev_higher_priority(canon_scores, cv, cu)) {
            round_pick[cu] = 0;
            return;
        }
    }
    if (enforce_one_per_net) {
        const int ng = net_group[cu];
        if (ng >= 0) {
            const int nbeg = net_ptr[ng];
            const int nend = net_ptr[ng + 1];
            for (int k = nbeg; k < nend; ++k) {
                const int sib = net_members[k];
                if (sib != cu && active[sib] && dev_higher_priority(canon_scores, sib, cu)) {
                    round_pick[cu] = 0;
                    return;
                }
            }
        }
    }
    round_pick[cu] = 1;
    atomicOr(any_picked, 1);
}

__global__ void deactivate_neighbors_hip_kernel(const int* row_ptr,
                                                const int* col_idx,
                                                const int* net_group,
                                                const int* net_ptr,
                                                const int* net_members,
                                                const std::uint8_t* round_pick,
                                                int enforce_one_per_net,
                                                int chunk_begin,
                                                int chunk_count,
                                                std::uint8_t* active,
                                                std::uint8_t* selected) {
    const int tid = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    if (tid >= chunk_count) return;
    const int cu = chunk_begin + tid;
    if (!active[cu]) return;
    if (round_pick[cu]) {
        selected[cu] = 1;
        active[cu] = 0;
        return;
    }
    const int beg = row_ptr[cu];
    const int end = row_ptr[cu + 1];
    for (int e = beg; e < end; ++e) {
        if (round_pick[col_idx[e]]) {
            active[cu] = 0;
            return;
        }
    }
    if (enforce_one_per_net) {
        const int ng = net_group[cu];
        if (ng >= 0) {
            const int nbeg = net_ptr[ng];
            const int nend = net_ptr[ng + 1];
            for (int k = nbeg; k < nend; ++k) {
                if (round_pick[net_members[k]]) {
                    active[cu] = 0;
                    return;
                }
            }
        }
    }
}

struct HipDeleter {
    void operator()(void* ptr) const {
        if (ptr) (void)hipFree(ptr);
    }
};

template <class T>
using DevicePtr = std::unique_ptr<T, HipDeleter>;

template <class T>
bool alloc_device(std::size_t count, DevicePtr<T>& out, std::string& error_out) {
    if (count == 0) {
        out.reset();
        return true;
    }
    T* raw = nullptr;
    const hipError_t st = hipMalloc(&raw, count * sizeof(T));
    if (st != hipSuccess) {
        error_out = std::string("hipMalloc failed: ") + hipGetErrorString(st);
        return false;
    }
    out.reset(raw);
    return true;
}

bool hip_ok(hipError_t st, const char* step, std::string& error_out) {
    if (st == hipSuccess) return true;
    error_out = std::string(step) + " failed: " + hipGetErrorString(st);
    return false;
}

}  // namespace

std::vector<GpuAdapterInfo> gpu_mis_hip_probe_adapters() {
    std::vector<GpuAdapterInfo> out;
    int count = 0;
    if (hipGetDeviceCount(&count) != hipSuccess || count <= 0) {
        return out;
    }
    out.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        hipDeviceProp_t prop{};
        if (hipGetDeviceProperties(&prop, i) != hipSuccess) continue;
        GpuAdapterInfo info;
        info.ordinal = i;
        info.name = prop.name;
        info.arch = prop.gcnArchName;
        info.compute_units = prop.multiProcessorCount;
        info.vram_bytes = static_cast<std::uint64_t>(prop.totalGlobalMem);
        info.integrated = (prop.integrated != 0);
        info.pci_bus_id = prop.pciBusID;
        info.pci_device_id = prop.pciDeviceID;
        info.supports_int64_atomics = true;
        out.push_back(std::move(info));
    }
    return out;
}

bool gpu_mis_hip_score_and_propose(int device_ordinal,
                                   const MisConflictGraph& graph,
                                   const std::vector<CandidateMetrics>& metrics,
                                   const FixedPointWeights& weights,
                                   const std::vector<DispatchChunk>& chunks,
                                   int tdr_limit_ms,
                                   GpuAdvisory& advisory_out,
                                   int& hip_chunks_dispatched,
                                   std::string& error_out) {
    hip_chunks_dispatched = 0;
    error_out.clear();
    advisory_out.fixed_scores.clear();
    advisory_out.proposed_mis.clear();

    const int n = static_cast<int>(graph.keys.size());
    if (n == 0) return true;
    if (static_cast<int>(metrics.size()) != n) {
        error_out = "metrics size mismatch";
        return false;
    }
    if (device_ordinal < 0) {
        error_out = "invalid HIP device ordinal";
        return false;
    }
    if (!hip_ok(hipSetDevice(device_ordinal), "hipSetDevice", error_out)) {
        return false;
    }

    const int clamped_tdr_ms = std::clamp(tdr_limit_ms, 1, kWddmTdrHardLimitMs);
    const auto tdr_limit = std::chrono::milliseconds(clamped_tdr_ms);

    // 1. Dispatch chunked int64_t fixed-point candidate scoring under WDDM TDR guard.
    advisory_out.fixed_scores.assign(static_cast<std::size_t>(n), 0);
    std::size_t max_chunk_size = 0;
    for (const auto& ch : chunks) {
        max_chunk_size = std::max(max_chunk_size, ch.candidate_indices.size());
    }
    if (max_chunk_size == 0) max_chunk_size = static_cast<std::size_t>(n);

    std::vector<DeviceMetricsRow> host_rows(max_chunk_size);
    std::vector<std::int64_t> host_scores(max_chunk_size);
    DevicePtr<DeviceMetricsRow> dev_rows;
    DevicePtr<std::int64_t> dev_scores;
    if (!alloc_device(max_chunk_size, dev_rows, error_out) ||
        !alloc_device(max_chunk_size, dev_scores, error_out)) {
        return false;
    }

    const DeviceWeights dw{weights.length_weight,
                           weights.via_weight,
                           weights.bend_weight,
                           weights.congestion_weight,
                           weights.history_weight,
                           weights.degree_weight,
                           weights.priority_weight};

    constexpr unsigned kBlock = 256;
    auto dispatch_score_slice = [&](const std::vector<int>& idxs) -> bool {
        if (idxs.empty()) return true;
        const auto m = static_cast<unsigned>(idxs.size());
        for (unsigned i = 0; i < m; ++i) {
            const auto& cm = metrics[static_cast<std::size_t>(idxs[i])];
            host_rows[i] = DeviceMetricsRow{cm.wire_length_nm,
                                            cm.via_count,
                                            cm.bend_count,
                                            cm.congestion_cost_fp,
                                            cm.history_cost_fp,
                                            cm.conflict_degree,
                                            cm.priority_bonus_fp};
        }
        if (!hip_ok(hipMemcpy(dev_rows.get(), host_rows.data(),
                              static_cast<std::size_t>(m) * sizeof(DeviceMetricsRow),
                              hipMemcpyHostToDevice),
                    "hipMemcpy(rows)", error_out)) {
            return false;
        }
        const auto t0 = std::chrono::steady_clock::now();
        score_candidates_hip_kernel<<<(m + kBlock - 1) / kBlock, kBlock>>>(
            dev_rows.get(), m, dw, dev_scores.get());
        if (!hip_ok(hipGetLastError(), "score_candidates_hip_kernel", error_out) ||
            !hip_ok(hipDeviceSynchronize(), "hipDeviceSynchronize(score)", error_out)) {
            return false;
        }
        if (std::chrono::steady_clock::now() - t0 > tdr_limit) {
            error_out = "HIP scoring chunk exceeded WDDM TDR limit";
            return false;
        }
        if (!hip_ok(hipMemcpy(host_scores.data(), dev_scores.get(),
                              static_cast<std::size_t>(m) * sizeof(std::int64_t),
                              hipMemcpyDeviceToHost),
                    "hipMemcpy(scores)", error_out)) {
            return false;
        }
        for (unsigned i = 0; i < m; ++i) {
            advisory_out.fixed_scores[static_cast<std::size_t>(idxs[i])] = host_scores[i];
        }
        ++hip_chunks_dispatched;
        return true;
    };

    if (!chunks.empty()) {
        for (const auto& ch : chunks) {
            if (!dispatch_score_slice(ch.candidate_indices)) return false;
        }
    } else {
        std::vector<int> all_idx(static_cast<std::size_t>(n));
        std::iota(all_idx.begin(), all_idx.end(), 0);
        if (!dispatch_score_slice(all_idx)) return false;
    }

    // 2. Build canonical CSR graph and run bounded GPU local-maxima MIS rounds.
    std::vector<int> canon_to_orig(static_cast<std::size_t>(n));
    std::iota(canon_to_orig.begin(), canon_to_orig.end(), 0);
    std::sort(canon_to_orig.begin(), canon_to_orig.end(), [&](int a, int b) {
        if (graph.keys[static_cast<std::size_t>(a)] != graph.keys[static_cast<std::size_t>(b)]) {
            return graph.keys[static_cast<std::size_t>(a)] < graph.keys[static_cast<std::size_t>(b)];
        }
        return a < b;
    });
    std::vector<int> orig_to_canon(static_cast<std::size_t>(n), -1);
    std::vector<std::int64_t> canon_scores(static_cast<std::size_t>(n), 0);
    for (int cu = 0; cu < n; ++cu) {
        const int orig = canon_to_orig[static_cast<std::size_t>(cu)];
        orig_to_canon[static_cast<std::size_t>(orig)] = cu;
        canon_scores[static_cast<std::size_t>(cu)] =
            advisory_out.fixed_scores[static_cast<std::size_t>(orig)];
    }

    std::vector<std::vector<int>> adj(static_cast<std::size_t>(n));
    for (const auto& [u, v] : graph.edges) {
        if (u < 0 || u >= n || v < 0 || v >= n || u == v) continue;
        const int cu = orig_to_canon[static_cast<std::size_t>(u)];
        const int cv = orig_to_canon[static_cast<std::size_t>(v)];
        adj[static_cast<std::size_t>(cu)].push_back(cv);
        adj[static_cast<std::size_t>(cv)].push_back(cu);
    }
    std::vector<int> row_ptr(static_cast<std::size_t>(n) + 1, 0);
    std::vector<int> col_idx;
    for (int cu = 0; cu < n; ++cu) {
        auto& nb = adj[static_cast<std::size_t>(cu)];
        std::sort(nb.begin(), nb.end());
        nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
        row_ptr[static_cast<std::size_t>(cu) + 1] =
            row_ptr[static_cast<std::size_t>(cu)] + static_cast<int>(nb.size());
        col_idx.insert(col_idx.end(), nb.begin(), nb.end());
    }

    std::vector<int> net_group(static_cast<std::size_t>(n), -1);
    std::vector<int> net_ptr(1, 0);
    std::vector<int> net_members;
    if (graph.enforce_one_per_net) {
        std::unordered_map<int, std::vector<int>> by_net;
        std::vector<int> net_order;
        for (int cu = 0; cu < n; ++cu) {
            const int net = graph.keys[static_cast<std::size_t>(canon_to_orig[static_cast<std::size_t>(cu)])].net_id;
            if (net < 0) continue;
            auto& bucket = by_net[net];
            if (bucket.empty()) net_order.push_back(net);
            bucket.push_back(cu);
        }
        int gid = 0;
        for (int net : net_order) {
            const auto& members = by_net[net];
            if (members.size() <= 1) continue;
            for (int cu : members) {
                net_group[static_cast<std::size_t>(cu)] = gid;
                net_members.push_back(cu);
            }
            net_ptr.push_back(static_cast<int>(net_members.size()));
            ++gid;
        }
    }

    DevicePtr<int> d_row_ptr, d_col_idx, d_net_group, d_net_ptr, d_net_members, d_any_picked;
    DevicePtr<std::int64_t> d_canon_scores;
    DevicePtr<std::uint8_t> d_active, d_round_pick, d_selected;
    if (!alloc_device(row_ptr.size(), d_row_ptr, error_out) ||
        !alloc_device(std::max<std::size_t>(1, col_idx.size()), d_col_idx, error_out) ||
        !alloc_device(net_group.size(), d_net_group, error_out) ||
        !alloc_device(net_ptr.size(), d_net_ptr, error_out) ||
        !alloc_device(std::max<std::size_t>(1, net_members.size()), d_net_members, error_out) ||
        !alloc_device(1, d_any_picked, error_out) ||
        !alloc_device(canon_scores.size(), d_canon_scores, error_out) ||
        !alloc_device(static_cast<std::size_t>(n), d_active, error_out) ||
        !alloc_device(static_cast<std::size_t>(n), d_round_pick, error_out) ||
        !alloc_device(static_cast<std::size_t>(n), d_selected, error_out)) {
        return false;
    }

    const std::vector<std::uint8_t> init_active(static_cast<std::size_t>(n), 1);
    const std::vector<std::uint8_t> init_zero(static_cast<std::size_t>(n), 0);
    if (!hip_ok(hipMemcpy(d_row_ptr.get(), row_ptr.data(), row_ptr.size() * sizeof(int), hipMemcpyHostToDevice),
                "hipMemcpy(row_ptr)", error_out) ||
        (!col_idx.empty() &&
         !hip_ok(hipMemcpy(d_col_idx.get(), col_idx.data(), col_idx.size() * sizeof(int), hipMemcpyHostToDevice),
                 "hipMemcpy(col_idx)", error_out)) ||
        !hip_ok(hipMemcpy(d_net_group.get(), net_group.data(), net_group.size() * sizeof(int), hipMemcpyHostToDevice),
                "hipMemcpy(net_group)", error_out) ||
        !hip_ok(hipMemcpy(d_net_ptr.get(), net_ptr.data(), net_ptr.size() * sizeof(int), hipMemcpyHostToDevice),
                "hipMemcpy(net_ptr)", error_out) ||
        (!net_members.empty() &&
         !hip_ok(hipMemcpy(d_net_members.get(), net_members.data(), net_members.size() * sizeof(int), hipMemcpyHostToDevice),
                 "hipMemcpy(net_members)", error_out)) ||
        !hip_ok(hipMemcpy(d_canon_scores.get(), canon_scores.data(), canon_scores.size() * sizeof(std::int64_t), hipMemcpyHostToDevice),
                "hipMemcpy(canon_scores)", error_out) ||
        !hip_ok(hipMemcpy(d_active.get(), init_active.data(), init_active.size(), hipMemcpyHostToDevice),
                "hipMemcpy(active)", error_out) ||
        !hip_ok(hipMemcpy(d_selected.get(), init_zero.data(), init_zero.size(), hipMemcpyHostToDevice),
                "hipMemcpy(selected)", error_out)) {
        return false;
    }

    const int chunk_cap = std::max(1, static_cast<int>(max_chunk_size));
    constexpr int kMaxHipMisRounds = 16;
    const int enforce_flag = graph.enforce_one_per_net ? 1 : 0;

    for (int round = 0; round < kMaxHipMisRounds; ++round) {
        int host_any = 0;
        if (!hip_ok(hipMemcpy(d_any_picked.get(), &host_any, sizeof(int), hipMemcpyHostToDevice),
                    "hipMemcpy(any_picked=0)", error_out)) {
            return false;
        }
        for (int beg = 0; beg < n; beg += chunk_cap) {
            const int cnt = std::min(chunk_cap, n - beg);
            const auto t0 = std::chrono::steady_clock::now();
            find_local_maxima_hip_kernel<<<(static_cast<unsigned>(cnt) + kBlock - 1) / kBlock, kBlock>>>(
                d_row_ptr.get(), d_col_idx.get(), d_net_group.get(), d_net_ptr.get(), d_net_members.get(),
                d_canon_scores.get(), d_active.get(), enforce_flag, beg, cnt, d_round_pick.get(),
                d_any_picked.get());
            if (!hip_ok(hipGetLastError(), "find_local_maxima_hip_kernel", error_out) ||
                !hip_ok(hipDeviceSynchronize(), "hipDeviceSynchronize(mis_find)", error_out)) {
                return false;
            }
            if (std::chrono::steady_clock::now() - t0 > tdr_limit) {
                error_out = "HIP MIS find chunk exceeded WDDM TDR limit";
                return false;
            }
            ++hip_chunks_dispatched;
        }
        if (!hip_ok(hipMemcpy(&host_any, d_any_picked.get(), sizeof(int), hipMemcpyDeviceToHost),
                    "hipMemcpy(any_picked)", error_out)) {
            return false;
        }
        if (host_any == 0) break;

        for (int beg = 0; beg < n; beg += chunk_cap) {
            const int cnt = std::min(chunk_cap, n - beg);
            const auto t0 = std::chrono::steady_clock::now();
            deactivate_neighbors_hip_kernel<<<(static_cast<unsigned>(cnt) + kBlock - 1) / kBlock, kBlock>>>(
                d_row_ptr.get(), d_col_idx.get(), d_net_group.get(), d_net_ptr.get(), d_net_members.get(),
                d_round_pick.get(), enforce_flag, beg, cnt, d_active.get(), d_selected.get());
            if (!hip_ok(hipGetLastError(), "deactivate_neighbors_hip_kernel", error_out) ||
                !hip_ok(hipDeviceSynchronize(), "hipDeviceSynchronize(mis_deactivate)", error_out)) {
                return false;
            }
            if (std::chrono::steady_clock::now() - t0 > tdr_limit) {
                error_out = "HIP MIS deactivate chunk exceeded WDDM TDR limit";
                return false;
            }
            ++hip_chunks_dispatched;
        }
    }

    std::vector<std::uint8_t> host_selected(static_cast<std::size_t>(n), 0);
    if (!hip_ok(hipMemcpy(host_selected.data(), d_selected.get(), host_selected.size(), hipMemcpyDeviceToHost),
                "hipMemcpy(selected)", error_out)) {
        return false;
    }
    for (int cu = 0; cu < n; ++cu) {
        if (host_selected[static_cast<std::size_t>(cu)]) {
            advisory_out.proposed_mis.push_back(canon_to_orig[static_cast<std::size_t>(cu)]);
        }
    }
    return true;
}

}  // namespace kr::detail
