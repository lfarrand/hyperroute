// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Two-CCD / multi-L3 topology discovery and ForkGraph-style spatial job-domain partitioning
// (docs/PLAN.md item 80, Step MC8).
//
// - Discovers distinct L3 cache domains (e.g. CCD0 CPUs 0..15 and CCD1 CPUs 16..31 on dual-CCD
//   Ryzen 9 9950X3D2) intersected with the process affinity mask on Windows, falling back
//   gracefully to a single unified domain on single-L3 hosts, non-Windows OSes, or < 2 workers.
// - Partitions independent parallel wave jobs by 2D spatial centroid (median split along the
//   board's longer axis, falling back to the orthogonal axis on degenerate spans) with LPT
//   (longest processing time) ordering inside each domain bucket.
// - Purely schedules execution order and CCD thread affinity: logical wave boundaries, per-job
//   output slots, and canonical 0..M-1 commit order never change, preserving 100% bit-identical
//   routes, expansions, and .ses SHA-256 across 1t, 8t, 16t, and 32t.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace kr::detail {

// Minimum number of independent jobs in a wave before spatial multi-domain dispatch activates.
inline constexpr std::size_t kSpatialMinJobs = 4;

// One distinct L3 cache / CCD processor domain within the process's processor group.
struct CcdDomain {
    uint64_t mask = 0;             // logical CPU affinity bitmask within `group`
    uint16_t group = 0;            // OS processor group (0 on standard <= 64-CPU hosts)
    std::size_t logical_cpus = 0;  // popcount(mask)
};

// Runtime L3 domain topology used by WorkerPool for CCD-local wave scheduling.
struct CcdTopology {
    std::vector<CcdDomain> domains;
    // True only when the OS process affinity mask cleanly covers every logical CPU of every
    // discovered L3 domain (and >= 2 domains exist). Thread affinity pinning is skipped when false.
    bool affinity_clean = false;

    std::size_t domain_count() const noexcept { return domains.size(); }
    bool multi_domain() const noexcept { return domains.size() >= 2; }
};

// One independent job in a parallel wave with its 2D spatial centroid and estimated work weight.
struct SpatialJob {
    std::size_t index = 0;  // canonical wave slot in [0, M)
    double cx = 0.0;        // 2D spatial centroid X (grid cells)
    double cy = 0.0;        // 2D spatial centroid Y (grid cells)
    double weight = 0.0;    // LPT priority (larger runs first inside its domain)
};

// Pure topology builder from raw (group, L3 mask) descriptors and the process affinity mask.
// Exposed for deterministic cross-platform unit tests.
CcdTopology build_l3_topology(const std::vector<std::pair<uint16_t, uint64_t>>& raw_l3_masks, uint16_t proc_group,
                              uint64_t proc_mask);

// Runtime L3 domain discovery (Windows GetLogicalProcessorInformationEx(RelationCache) +
// GetProcessAffinityMask; graceful 1-domain fallback on single-L3 hosts and Linux/macOS).
// Honours ScopedTopologyOverride when active in unit tests.
CcdTopology detect_l3_domains();

// Build a deterministic mock multi-domain topology for unit tests (affinity_clean = false so
// tests exercise multi-domain spatial scheduling without mutating OS thread affinity).
CcdTopology make_mock_topology(std::size_t num_domains, std::size_t cpus_per_domain = 16);

// Partition `jobs` into `num_domains` spatial buckets via recursive median bisection along the
// longer board axis (`board_w` vs `board_h`, falling back to job centroid span when board dims
// are non-positive or the preferred axis has zero spread), then sort each bucket in LPT order
// (descending `weight`, tie-broken by ascending `index`). Returns `num_domains` vectors of
// canonical job indices (`SpatialJob::index`).
std::vector<std::vector<std::size_t>> partition_spatial_jobs(const std::vector<SpatialJob>& jobs, std::size_t num_domains,
                                                             double board_w, double board_h);

// Pin the calling thread to the full logical CPU mask of `domain` (never a single core) when
// `enabled` is true. Returns the previous OS affinity mask (non-zero on Windows) or 0 on no-op.
uint64_t apply_domain_affinity(const CcdDomain& domain, bool enabled) noexcept;

// Restore a thread affinity mask previously returned by apply_domain_affinity().
void restore_domain_affinity(uint64_t prev_mask) noexcept;

// Compute a net's 2D spatial centroid in grid coordinates from its stamped bounding box when
// available (O(1)), falling back to the bounding box of the first terminal of each pad, or the
// grid centre if the net has no terminals.
template <class DecodeXY>
inline std::pair<double, double> net_spatial_centroid(bool has_box, const std::array<int, 4>& box,
                                                      const std::vector<std::vector<int>>& terms, int nx, int ny,
                                                      DecodeXY&& decode_xy) {
    if (has_box && box[2] >= box[0] && box[3] >= box[1]) {
        return {0.5 * static_cast<double>(box[0] + box[2]), 0.5 * static_cast<double>(box[1] + box[3])};
    }
    int x0 = nx, y0 = ny, x1 = -1, y1 = -1;
    for (const auto& pad_terms : terms) {
        if (pad_terms.empty()) continue;
        int x = 0, y = 0;
        decode_xy(pad_terms.front(), x, y);
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    if (x1 >= x0 && y1 >= y0) {
        return {0.5 * static_cast<double>(x0 + x1), 0.5 * static_cast<double>(y0 + y1)};
    }
    return {0.5 * static_cast<double>(nx), 0.5 * static_cast<double>(ny)};
}

// Compute an O(1) spatial centroid for a routed connection path using its endpoints and midpoint.
template <class DecodeXY>
inline std::pair<double, double> path_spatial_centroid(const std::vector<int>& nodes, int nx, int ny,
                                                       DecodeXY&& decode_xy) {
    if (nodes.empty()) return {0.5 * static_cast<double>(nx), 0.5 * static_cast<double>(ny)};
    const std::size_t sample[3] = {0, nodes.size() / 2, nodes.size() - 1};
    int x0 = nx, y0 = ny, x1 = -1, y1 = -1;
    for (std::size_t idx : sample) {
        int x = 0, y = 0;
        decode_xy(nodes[idx], x, y);
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    return {0.5 * static_cast<double>(x0 + x1), 0.5 * static_cast<double>(y0 + y1)};
}

// Build `SpatialJob` descriptors for `count` independent wave jobs and dispatch them through
// `pool.run_spatial(...)` (shared by negotiation, second_chance, cleanup, and layer-change waves).
template <class Pool, class CentroidAt, class WeightAt, class Task, class Stop>
inline void run_spatial_wave(Pool& pool, std::size_t count, double board_w, double board_h, CentroidAt&& centroid_at,
                             WeightAt&& weight_at, Task&& task, Stop&& stop) {
    std::vector<SpatialJob> jobs(count);
    for (std::size_t k = 0; k < count; ++k) {
        const auto [cx, cy] = centroid_at(k);
        jobs[k] = {k, cx, cy, static_cast<double>(weight_at(k))};
    }
    pool.run_spatial(jobs, board_w, board_h, std::forward<Task>(task), std::forward<Stop>(stop));
}

// Scoped RAII override for detect_l3_domains() used in deterministic unit tests.
class ScopedTopologyOverride {
   public:
    explicit ScopedTopologyOverride(CcdTopology topo);
    ~ScopedTopologyOverride();
    ScopedTopologyOverride(const ScopedTopologyOverride&) = delete;
    ScopedTopologyOverride& operator=(const ScopedTopologyOverride&) = delete;

   private:
    bool had_prev_ = false;
    CcdTopology prev_;
};

}  // namespace kr::detail
