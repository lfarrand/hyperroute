// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace kr::amd_bvh {

// All coordinates in nm. Closed boxes, inclusive contact. This is a segment
// versus clearance-expanded box test, not a rounded track or net/layer rule.
struct Box {
    std::int64_t xmin, ymin, xmax, ymax;
    bool operator==(const Box&) const = default;
};

struct Copper {
    Box box;
    std::int64_t half_width_nm = 0, clearance_nm = 0;
};

struct Segment {
    std::int64_t x0, y0, x1, y1;
};

struct Pair {
    std::uint32_t query_idx, prim_idx;
    auto operator<=>(const Pair&) const = default;
};

enum class Backend { CpuOracle, CpuFallback, VulkanRayQuery, HipLbvh };

struct Result {
    Backend backend = Backend::CpuOracle;
    std::string device, architecture, fallback_reason;
    bool acceleration_structure = false, ray_query = false;
    bool deferred_host_operations = false, buffer_device_address = false;
    bool hiprt_available = false;
    // Sorted, unique. Only exact is authoritative. Candidates may include
    // false positives and need not be identical across implementations.
    std::vector<Pair> candidates, exact;
};

using Primitives = std::span<const Copper>;
using Queries = std::span<const Segment>;

Box expanded(Copper copper);
bool intersects(Segment query, Box box);
Result exhaustive(Primitives copper, Queries queries);

// Define KR_AMD_BVH_VULKAN to enable Vulkan-Hpp. Without it, or without
// a suitable device, use exhaustive(). A failed dispatch never returns a
// partial result. Empty batches need no device and return CpuOracle.
Result vulkan(Primitives copper, Queries queries);

#ifdef KR_AMD_BVH_HIP
// Link amd_bvh_hip.hip. Launch and transfer failures throw.
Result hip_lbvh(Primitives copper, Queries queries);
#endif

namespace detail {
// Shared wire format. Each query owns ceil(N/32) words, one bit per
// primitive. No append counter, traversal ordering or per-ray hit limit.
struct Batch {
    std::vector<Box> boxes;
    std::uint32_t words, count;
    explicit Batch(Primitives copper, Queries queries);
    void confirm(Result& out, Queries queries, const std::uint32_t* bits) const;
};
}  // namespace detail
}  // namespace kr::amd_bvh
