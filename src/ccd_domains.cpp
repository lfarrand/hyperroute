// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Two-CCD / multi-L3 topology discovery and ForkGraph-style spatial job-domain partitioning
// (docs/PLAN.md item 80, Step MC8).
#include "ccd_domains.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <mutex>
#include <tuple>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kr::detail {

namespace {

std::mutex g_override_mutex;
bool g_has_override = false;
CcdTopology g_override_topo;

CcdTopology make_unified_fallback(uint16_t proc_group, uint64_t proc_mask) {
    CcdTopology out;
    CcdDomain d;
    d.group = proc_group;
    d.mask = proc_mask;
    d.logical_cpus = proc_mask != 0 ? static_cast<std::size_t>(std::popcount(proc_mask)) : 1u;
    out.domains.push_back(d);
    out.affinity_clean = false;
    return out;
}

}  // namespace

CcdTopology build_l3_topology(const std::vector<std::pair<uint16_t, uint64_t>>& raw_l3_masks, uint16_t proc_group,
                              uint64_t proc_mask) {
    if (proc_mask == 0) return make_unified_fallback(proc_group, 0);

    std::vector<uint64_t> unique_raw;
    unique_raw.reserve(raw_l3_masks.size());
    for (const auto& [grp, mask] : raw_l3_masks) {
        if (mask == 0) continue;
        if (grp != proc_group) return make_unified_fallback(proc_group, proc_mask);
        unique_raw.push_back(mask);
    }
    if (unique_raw.empty()) return make_unified_fallback(proc_group, proc_mask);

    std::sort(unique_raw.begin(), unique_raw.end());
    unique_raw.erase(std::unique(unique_raw.begin(), unique_raw.end()), unique_raw.end());

    std::vector<CcdDomain> kept;
    kept.reserve(unique_raw.size());
    bool all_covered = true;
    uint64_t seen_bits = 0;
    bool disjoint = true;

    for (uint64_t raw : unique_raw) {
        const uint64_t allowed = raw & proc_mask;
        if (allowed == 0) {
            all_covered = false;
            continue;
        }
        if (allowed != raw) all_covered = false;
        if ((seen_bits & allowed) != 0) disjoint = false;
        seen_bits |= allowed;
        CcdDomain d;
        d.mask = allowed;
        d.group = proc_group;
        d.logical_cpus = static_cast<std::size_t>(std::popcount(allowed));
        kept.push_back(d);
    }

    if (kept.size() < 2) return make_unified_fallback(proc_group, proc_mask);

    std::sort(kept.begin(), kept.end(), [](const CcdDomain& a, const CcdDomain& b) {
        const int tz_a = std::countr_zero(a.mask);
        const int tz_b = std::countr_zero(b.mask);
        if (tz_a != tz_b) return tz_a < tz_b;
        return a.mask < b.mask;
    });

    CcdTopology out;
    out.domains = std::move(kept);
    out.affinity_clean = all_covered && disjoint;
    return out;
}

CcdTopology detect_l3_domains() {
    {
        std::lock_guard<std::mutex> lock(g_override_mutex);
        if (g_has_override) return g_override_topo;
    }
#ifdef _WIN32
    PROCESSOR_NUMBER pn{};
    GetCurrentProcessorNumberEx(&pn);
    const uint16_t my_group = static_cast<uint16_t>(pn.Group);

    DWORD_PTR proc_mask = 0;
    DWORD_PTR sys_mask = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &sys_mask) || proc_mask == 0) {
        return make_unified_fallback(my_group, 0);
    }

    // SetThreadAffinityMask addresses only the calling thread's processor group.
    // Leave all threads under OS control on multi-group or explicitly pinned runs.
    GROUP_AFFINITY thread_mask{};
    if (GetActiveProcessorGroupCount() != 1 || !GetThreadGroupAffinity(GetCurrentThread(), &thread_mask) ||
        thread_mask.Group != my_group || thread_mask.Mask != proc_mask)
        return make_unified_fallback(my_group, static_cast<uint64_t>(proc_mask));

    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &len);
    if (len == 0) return make_unified_fallback(my_group, static_cast<uint64_t>(proc_mask));

    std::vector<uint8_t> buf(len);
    if (!GetLogicalProcessorInformationEx(RelationCache,
                                          reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),
                                          &len)) {
        return make_unified_fallback(my_group, static_cast<uint64_t>(proc_mask));
    }

    std::vector<std::pair<uint16_t, uint64_t>> raw_l3;
    for (DWORD off = 0; off < len;) {
        const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + off);
        if (info->Relationship == RelationCache && info->Cache.Level == 3) {
            const WORD gcount = info->Cache.GroupCount > 0 ? info->Cache.GroupCount : WORD{1};
            for (WORD g = 0; g < gcount; ++g) {
                const GROUP_AFFINITY& ga = info->Cache.GroupMasks[g];
                if (ga.Mask != 0) raw_l3.emplace_back(static_cast<uint16_t>(ga.Group), static_cast<uint64_t>(ga.Mask));
            }
        }
        if (info->Size == 0) break;
        off += info->Size;
    }
    return build_l3_topology(raw_l3, my_group, static_cast<uint64_t>(proc_mask));
#else
    return make_unified_fallback(0, 0);
#endif
}

CcdTopology make_mock_topology(std::size_t num_domains, std::size_t cpus_per_domain) {
    CcdTopology out;
    const std::size_t dcount = std::max<std::size_t>(1, num_domains);
    const std::size_t cpd = std::max<std::size_t>(1, cpus_per_domain);
    out.domains.reserve(dcount);
    for (std::size_t d = 0; d < dcount; ++d) {
        CcdDomain dom;
        dom.group = 0;
        dom.logical_cpus = cpd;
        const std::size_t bit_base = d * cpd;
        if (bit_base < 64) {
            const std::size_t bits = std::min<std::size_t>(cpd, 64 - bit_base);
            const uint64_t lo = bits == 64 ? ~uint64_t{0} : ((uint64_t{1} << bits) - 1u);
            dom.mask = lo << bit_base;
        }
        out.domains.push_back(dom);
    }
    out.affinity_clean = false;
    return out;
}

std::vector<std::vector<std::size_t>> partition_spatial_jobs(const std::vector<SpatialJob>& jobs, std::size_t num_domains,
                                                             double board_w, double board_h) {
    std::vector<std::vector<std::size_t>> buckets(num_domains);
    if (num_domains == 0 || jobs.empty()) return buckets;

    std::vector<SpatialJob> work = jobs;
    auto sort_lpt = [](auto first, auto last) {
        std::sort(first, last, [](const SpatialJob& a, const SpatialJob& b) {
            if (a.weight != b.weight) return a.weight > b.weight;
            return a.index < b.index;
        });
    };

    if (num_domains == 1) {
        sort_lpt(work.begin(), work.end());
        buckets[0].reserve(work.size());
        for (const auto& j : work) buckets[0].push_back(j.index);
        return buckets;
    }

    auto bisect = [&](auto&& self, std::size_t lo, std::size_t hi, std::size_t d_lo, std::size_t d_hi, double bw,
                      double bh) -> void {
        if (lo >= hi || d_lo >= d_hi) return;
        const std::size_t dn = d_hi - d_lo;
        if (dn == 1) {
            auto first = work.begin() + static_cast<std::ptrdiff_t>(lo);
            auto last = work.begin() + static_cast<std::ptrdiff_t>(hi);
            sort_lpt(first, last);
            auto& dst = buckets[d_lo];
            dst.reserve(hi - lo);
            for (std::size_t i = lo; i < hi; ++i) dst.push_back(work[i].index);
            return;
        }

        double min_x = std::numeric_limits<double>::infinity();
        double max_x = -std::numeric_limits<double>::infinity();
        double min_y = std::numeric_limits<double>::infinity();
        double max_y = -std::numeric_limits<double>::infinity();
        for (std::size_t i = lo; i < hi; ++i) {
            min_x = std::min(min_x, work[i].cx);
            max_x = std::max(max_x, work[i].cx);
            min_y = std::min(min_y, work[i].cy);
            max_y = std::max(max_y, work[i].cy);
        }
        const double span_x = max_x - min_x;
        const double span_y = max_y - min_y;

        bool split_x = true;
        if (bw > 0.0 && bh > 0.0) {
            split_x = bw >= bh;
            if (split_x && span_x <= 1e-9 && span_y > 1e-9) split_x = false;
            else if (!split_x && span_y <= 1e-9 && span_x > 1e-9) split_x = true;
        } else {
            split_x = span_x >= span_y;
        }

        auto first = work.begin() + static_cast<std::ptrdiff_t>(lo);
        auto last = work.begin() + static_cast<std::ptrdiff_t>(hi);
        if (split_x) {
            std::sort(first, last, [](const SpatialJob& a, const SpatialJob& b) {
                return std::tie(a.cx, a.cy, a.index) < std::tie(b.cx, b.cy, b.index);
            });
        } else {
            std::sort(first, last, [](const SpatialJob& a, const SpatialJob& b) {
                return std::tie(a.cy, a.cx, a.index) < std::tie(b.cy, b.cx, b.index);
            });
        }

        const std::size_t d_left = (dn + 1) / 2;
        const std::size_t d_right = dn - d_left;
        const std::size_t d_mid = d_lo + d_left;
        const std::size_t n = hi - lo;
        const std::size_t n_left = (n * d_left + dn - 1) / dn;
        const std::size_t mid = lo + n_left;

        const double ratio_l = static_cast<double>(d_left) / static_cast<double>(dn);
        const double ratio_r = static_cast<double>(d_right) / static_cast<double>(dn);
        self(self, lo, mid, d_lo, d_mid, split_x ? bw * ratio_l : bw, split_x ? bh : bh * ratio_l);
        self(self, mid, hi, d_mid, d_hi, split_x ? bw * ratio_r : bw, split_x ? bh : bh * ratio_r);
    };

    bisect(bisect, 0, work.size(), 0, num_domains, board_w, board_h);
    return buckets;
}

uint64_t apply_domain_affinity(const CcdDomain& domain, bool enabled) noexcept {
#ifdef _WIN32
    if (!enabled || domain.mask == 0 || domain.group != 0 || GetActiveProcessorGroupCount() != 1) return 0;
    const DWORD_PTR mask = static_cast<DWORD_PTR>(domain.mask);
    if (mask == 0) return 0;
    return static_cast<uint64_t>(SetThreadAffinityMask(GetCurrentThread(), mask));
#else
    (void)domain;
    (void)enabled;
    return 0;
#endif
}

void restore_domain_affinity(uint64_t prev_mask) noexcept {
#ifdef _WIN32
    if (prev_mask != 0) {
        SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(prev_mask));
    }
#else
    (void)prev_mask;
#endif
}

ScopedTopologyOverride::ScopedTopologyOverride(CcdTopology topo) {
    std::lock_guard<std::mutex> lock(g_override_mutex);
    had_prev_ = g_has_override;
    if (had_prev_) prev_ = g_override_topo;
    g_has_override = true;
    g_override_topo = std::move(topo);
}

ScopedTopologyOverride::~ScopedTopologyOverride() {
    std::lock_guard<std::mutex> lock(g_override_mutex);
    g_has_override = had_prev_;
    if (had_prev_) g_override_topo = std::move(prev_);
    else g_override_topo = CcdTopology{};
}

}  // namespace kr::detail
