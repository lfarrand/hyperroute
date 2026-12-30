// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 216. Class B is a batch filter. Only the CPU decides which pairs conflict.

#include "kr/exact_geometry.hpp"
#include "kr/gpu_device.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace kr::bvh {

using exact::Point;
using Corners = std::array<Point, 4>;

enum class Kind { Segment, Via, Pad, ZoneEdge };

struct Primitive {
    std::uint64_t id = 0, net_id = 0, layer_mask = 0;
    Point p0_nm{}, p1_nm{};
    std::int64_t half_width_nm = 0, clearance_nm = 0;
    Kind kind = Kind::Segment;
    // A via uses p0 only. A pad uses opposite box corners p0 and p1 unless
    // given four strictly convex vertices in perimeter order (either winding).
    std::optional<Corners> pad_corners_nm{};
};

struct QuerySegment {
    std::uint64_t id = 0, net_id = 0, layer_mask = 0;
    Point p0_nm{}, p1_nm{};
    std::int64_t half_width_nm = 0, clearance_nm = 0;
    bool box = false;  // p0 and p1 are opposite corners of a filled box
};

// Indices in increasing order of unique id within each input, independent of
// insertion and traversal order. Each list is sorted and duplicate-free.
struct Pair {
    std::uint32_t query_idx, prim_idx;
    friend auto operator<=>(const Pair&, const Pair&) = default;
};

struct BvhBatchStats {
    std::size_t node_count = 0, max_depth = 0;  // root depth is one
    std::size_t candidate_pairs = 0, exact_conflicts = 0;
    double false_positive_rate = 0;  // fraction of candidates rejected by the CPU
    bool audited = false;
    std::size_t reference_conflicts = 0, missed_pairs = 0;
    friend bool operator==(const BvhBatchStats&, const BvhBatchStats&) = default;
};

struct BvhBatchResult {
    std::vector<Pair> candidates, conflicts;
    BvhBatchStats stats;

    // Supply the exhaustive CPU result in canonical order. Reject the filter
    // on even one omitted candidate or a disagreement in exact classification.
    bool audit(std::span<const Pair> reference);
};

// Closed shapes. Distance <= the sum of both half widths plus the larger
// clearance counts as a conflict, including exact tangency. Negative dimensions,
// duplicate ids and invalid pad outlines throw std::invalid_argument.
class BatchFilter {
public:
    explicit BatchFilter(std::span<const Primitive> copper);
    BvhBatchResult query(std::span<const QuerySegment> batch, bool skip_same_net = true) const;

private:
    struct Node {
        Point low, high;
        std::size_t end;  // first node after this subtree in preorder
        std::uint32_t prim_idx;
    };
    std::vector<Primitive> copper_;
    std::vector<Node> nodes_;
    std::size_t max_depth_ = 0;
    void build(std::span<Node> leaves, std::size_t depth);
};

// Dispatch descriptors only. A trial belongs to this device and driver.
// Missing evidence, a failed class test or less than 2x phase speed means CPU.
enum class Vendor { Unknown, Apple, Amd, Nvidia, Intel };
enum class BvhTier { CpuLinearBvh, MetalIntersectionQuery, AmdHipRt, VulkanRayQuery };
enum class SolverTier { CpuSparseLu, AppleAccelerateSparse, NvidiaCuDss, AmdRocSolver, IntelOneMklPardiso };

struct Phase {
    bool opt_in = false;
    unsigned share_basis_points = 0;  // item 206, 1000 = 10%
    std::uint64_t cpu_ns = 0;
};

struct Trial {
    bool available = false;  // runtime, library and required API features present
    bool class_passed = false;  // B: zero misses, D: within tolerance on reference cases
    std::uint64_t phase_ns = 0;
};

struct Capabilities {
    Vendor vendor = Vendor::Unknown;
    gpu::Capabilities device{};
    Trial metal, hip_rt, vulkan;
    Trial accelerate, cudss, roc_solver, pardiso;
    bool cpu_fp64 = false;
};

BvhTier select_bvh(const Capabilities& caps, Phase phase);

// Class D, for reports only. Recompute ||Ax-b||_2 / max(1, ||b||_2) on the
// CPU in FP64. Pass no residual on any runtime, capability or numerical failure.
// A return of CpuSparseLu requires the authoritative CPU solve.
struct SolverDispatch {
    SolverTier tier = SolverTier::CpuSparseLu;
    double tolerance = 0;
    SolverTier verified_tier(std::optional<double> cpu_fp64_residual) const;
};

SolverDispatch select_solver(const Capabilities& caps, Phase phase, double tolerance);

}  // namespace kr::bvh
