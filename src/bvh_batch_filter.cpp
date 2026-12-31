// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bvh_batch_filter.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace kr::bvh {
namespace {

using I = std::int64_t;
using U = std::uint64_t;

U extent(I low, I high) {
    return static_cast<U>(high) - static_cast<U>(low);
}

// A squared length is below 2^129. The combined radius can exceed even
// UINT64_MAX (three nonnegative int64 values). Products in the projection
// test are below 2^263. Nine base-2^32 digits suffice, including on MSVC.
// Most significant first so array comparison is numerical.
struct Wide {
    std::array<std::uint32_t, 9> digits{};

    explicit Wide(U value = 0) {
        digits[8] = static_cast<std::uint32_t>(value);
        digits[7] = static_cast<std::uint32_t>(value >> 32);
    }
    friend auto operator<=>(const Wide&, const Wide&) = default;

    friend Wide operator+(const Wide& a, const Wide& b) {
        Wide result;
        U carry = 0;
        for (int i = 8; i >= 0; --i) {
            carry += U{a.digits[i]} + b.digits[i];
            result.digits[i] = static_cast<std::uint32_t>(carry);
            carry >>= 32;
        }
        return result;
    }

    friend Wide operator*(const Wide& a, const Wide& b) {
        Wide result;
        for (int i = 8; i >= 0; --i) {
            if (!a.digits[i]) continue;
            U carry = 0;
            for (int j = 8; i + j >= 8; --j) {
                auto& digit = result.digits[i + j - 8];
                carry += U{a.digits[i]} * b.digits[j] + digit;
                digit = static_cast<std::uint32_t>(carry);
                carry >>= 32;
            }
        }
        return result;
    }
};

Wide squared_length(Point a, Point b) {
    const Wide x(extent(std::min(a.x, b.x), std::max(a.x, b.x)));
    const Wide y(extent(std::min(a.y, b.y), std::max(a.y, b.y)));
    return x * x + y * y;
}

bool within(Point a, Point b, Point p, const Wide& radius2) {
    const Wide u = squared_length(a, p), v = squared_length(b, p);
    if (u <= radius2 || v <= radius2) return true;
    const Wide w = squared_length(a, b);
    if (u + w <= v || v + w <= u) return false;  // projection outside, or a == b
    // Interior projection. Four times the squared cross product is
    // 2(uv + vw + wu) - u^2 - v^2 - w^2. Move all subtractions to the right.
    const Wide sum = u * v + (u + v) * w;
    return sum + sum <= u * u + v * v + w * w + Wide(4) * w * radius2;
}

struct Shape {
    Corners points;
    int edges;
    Point next(int i) const { return points[(i + 1) % 4]; }

    bool contains(Point p) const {
        if (edges == 1) return false;
        bool left = false, right = false;
        for (int i = 0; i < 4; ++i) {
            const int side = exact::orientation(points[i], next(i), p);
            left |= side > 0;
            right |= side < 0;
        }
        return !left || !right;
    }
};

Shape shape(Point a, Point b, bool box) {
    if (!box || a.x == b.x || a.y == b.y) return {{a, b, a, b}, 1};
    return {{a, Point{b.x, a.y}, b, Point{a.x, b.y}}, 4};
}

Shape shape(const Primitive& p) {
    if (p.pad_corners_nm) return {*p.pad_corners_nm, 4};
    return shape(p.p0_nm, p.kind == Kind::Via ? p.p0_nm : p.p1_nm, p.kind == Kind::Pad);
}

bool conflict(const Shape& a, const Shape& b, const Wide& radius) {
    if (a.contains(b.points[0]) || b.contains(a.points[0])) return true;
    const Wide radius2 = radius * radius;
    // Disjoint segments attain their minimum at an endpoint of at least
    // one segment. Intersecting segments can attain zero in both interiors.
    for (int i = 0; i < a.edges; ++i) {
        const Point p = a.points[i], q = a.next(i);
        for (int j = 0; j < b.edges; ++j) {
            const Point r = b.points[j], s = b.next(j);
            if (exact::crossing(p, q, r, s) != exact::Crossing::Apart ||
                within(p, q, r, radius2) || within(p, q, s, radius2) ||
                within(r, s, p, radius2) || within(r, s, q, radius2))
                return true;
        }
    }
    return false;
}

// Any closest points within the exact radius differ on each axis by at
// most that radius. The two expansions together cover at least that much.
// Clamping onto the coordinate domain preserves closed interval overlap.
// Apply the two nonnegative terms separately so their sum need never fit.
std::pair<Point, Point> bounds(const Shape& shape, I half_width, I clearance) {
    Point low = shape.points[0], high = low;
    for (Point p : shape.points) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    for (I d : {half_width, clearance}) {
        const I floor = std::numeric_limits<I>::min() + d;
        const I ceiling = std::numeric_limits<I>::max() - d;
        low = {std::max(low.x, floor) - d, std::max(low.y, floor) - d};
        high = {std::min(high.x, ceiling) + d, std::min(high.y, ceiling) + d};
    }
    return {low, high};
}

template <typename T>
std::vector<T> canonical(std::span<const T> items) {
    if (items.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("BVH index out of range");
    std::vector<T> sorted(items.begin(), items.end());
    std::ranges::sort(sorted, {}, &T::id);
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const auto& item = sorted[i];
        if (i && sorted[i - 1].id == item.id) throw std::invalid_argument("duplicate BVH id");
        if (item.half_width_nm < 0 || item.clearance_nm < 0)
            throw std::invalid_argument("negative BVH width or clearance");
    }
    return sorted;
}

bool permitted(Phase phase, Trial trial) {
    return phase.opt_in && phase.share_basis_points >= 1000 && phase.share_basis_points <= 10000 &&
           trial.available && trial.class_passed && trial.phase_ns > 0 && trial.phase_ns <= phase.cpu_ns / 2;
}

}  // namespace

BatchFilter::BatchFilter(std::span<const Primitive> copper) : copper_(canonical(copper)) {
    if (copper_.empty()) return;
    std::vector<Node> leaves;
    leaves.reserve(copper_.size());
    for (const auto& p : copper_) {
        if (p.kind < Kind::Segment || p.kind > Kind::ZoneEdge)
            throw std::invalid_argument("invalid BVH primitive kind");
        const auto outline = shape(p);
        if (p.pad_corners_nm) {
            const auto& v = outline.points;
            const int winding = exact::orientation(v[0], v[1], v[2]);
            for (int i = 1; i < 4; ++i)
                if (p.kind != Kind::Pad || winding == 0 ||
                    exact::orientation(v[i], outline.next(i), v[(i + 2) % 4]) != winding)
                    throw std::invalid_argument("invalid BVH pad outline");
        }
        const auto [low, high] = bounds(outline, p.half_width_nm, p.clearance_nm);
        leaves.push_back({low, high, 0, static_cast<std::uint32_t>(leaves.size())});
    }
    nodes_.reserve(2 * leaves.size() - 1);
    build(leaves, 1);
}

void BatchFilter::build(std::span<Node> leaves, std::size_t depth) {
    max_depth_ = std::max(depth, max_depth_);
    const auto root = nodes_.size();
    Node node = leaves.front();
    for (const auto& leaf : leaves.subspan(1)) {
        node.low.x = std::min(node.low.x, leaf.low.x);
        node.low.y = std::min(node.low.y, leaf.low.y);
        node.high.x = std::max(node.high.x, leaf.high.x);
        node.high.y = std::max(node.high.y, leaf.high.y);
    }
    nodes_.push_back(node);
    if (leaves.size() > 1) {
        // Longest axis, median split. A unique tie-break fixes both subsets
        // even when standard libraries partition coincident boxes differently.
        const bool x = extent(node.low.x, node.high.x) >= extent(node.low.y, node.high.y);
        const auto key = [x](const Node& n) {
            return std::pair{x ? std::midpoint(n.low.x, n.high.x) : std::midpoint(n.low.y, n.high.y), n.prim_idx};
        };
        const auto mid = leaves.size() / 2;
        std::ranges::nth_element(leaves, leaves.begin() + mid, {}, key);
        build(leaves.first(mid), depth + 1);
        build(leaves.subspan(mid), depth + 1);
    }
    nodes_[root].end = nodes_.size();
}

BvhBatchResult BatchFilter::query(std::span<const QuerySegment> batch, bool skip_same_net) const {
    const auto queries = canonical(batch);
    BvhBatchResult result;
    result.stats.node_count = nodes_.size();
    result.stats.max_depth = max_depth_;
    for (std::uint32_t qi = 0; qi < queries.size(); ++qi) {
        const auto& q = queries[qi];
        const auto outline = shape(q.p0_nm, q.p1_nm, q.box);
        const auto [low, high] = bounds(outline, q.half_width_nm, q.clearance_nm);
        for (std::size_t i = 0; i < nodes_.size();) {
            const auto& node = nodes_[i++];
            if (node.low.x > high.x || node.low.y > high.y || node.high.x < low.x || node.high.y < low.y) {
                i = node.end;
                continue;
            }
            if (i != node.end) continue;  // descend
            const auto& p = copper_[node.prim_idx];
            if (!(p.layer_mask & q.layer_mask) || (skip_same_net && p.net_id == q.net_id)) continue;
            const Pair pair{qi, node.prim_idx};
            result.candidates.push_back(pair);
            const Wide radius = Wide(q.half_width_nm) + Wide(p.half_width_nm) +
                                Wide(std::max(q.clearance_nm, p.clearance_nm));
            if (conflict(outline, shape(p), radius)) result.conflicts.push_back(pair);
        }
    }
    std::ranges::sort(result.candidates);
    std::ranges::sort(result.conflicts);
    auto& stats = result.stats;
    stats.candidate_pairs = result.candidates.size();
    stats.exact_conflicts = result.conflicts.size();
    if (stats.candidate_pairs)
        stats.false_positive_rate = static_cast<double>(stats.candidate_pairs - stats.exact_conflicts) /
                                    static_cast<double>(stats.candidate_pairs);
    return result;
}

bool BvhBatchResult::audit(std::span<const Pair> reference) {
    stats.audited = true;
    stats.reference_conflicts = reference.size();
    stats.missed_pairs = 0;
    auto candidate = candidates.begin();
    for (Pair pair : reference) {
        while (candidate != candidates.end() && *candidate < pair) ++candidate;
        if (candidate == candidates.end() || *candidate != pair) ++stats.missed_pairs;
    }
    return stats.missed_pairs == 0 && std::ranges::equal(reference, conflicts);
}

BvhTier select_bvh(const Capabilities& caps, Phase phase) {
    if (caps.device.ray_traversal != gpu::Flag::Yes) return BvhTier::CpuLinearBvh;
    BvhTier tier = BvhTier::CpuLinearBvh;
    U best = 0;
    const auto consider = [&](Trial trial, BvhTier choice) {
        if (permitted(phase, trial) && (!best || trial.phase_ns < best)) {
            tier = choice;
            best = trial.phase_ns;
        }
    };
    if (caps.vendor == Vendor::Apple) consider(caps.metal, BvhTier::MetalIntersectionQuery);
    if (caps.vendor == Vendor::Amd) consider(caps.hip_rt, BvhTier::AmdHipRt);
    if (caps.vendor >= Vendor::Apple && caps.vendor <= Vendor::Intel)
        consider(caps.vulkan, BvhTier::VulkanRayQuery);
    return tier;
}

SolverDispatch select_solver(const Capabilities& caps, Phase phase, double tolerance) {
    if (!caps.cpu_fp64 || !std::isfinite(tolerance) || tolerance <= 0) return {};
    SolverTier tier = SolverTier::CpuSparseLu;
    const bool fp64 = caps.device.float64 == gpu::Flag::Yes;
    if (caps.vendor == Vendor::Apple && permitted(phase, caps.accelerate))
        tier = SolverTier::AppleAccelerateSparse;  // host library
    if (caps.vendor == Vendor::Nvidia && fp64 && permitted(phase, caps.cudss))
        tier = SolverTier::NvidiaCuDss;
    if (caps.vendor == Vendor::Amd && fp64 && permitted(phase, caps.roc_solver))
        tier = SolverTier::AmdRocSolver;
    if (caps.vendor == Vendor::Intel && permitted(phase, caps.pardiso))
        tier = SolverTier::IntelOneMklPardiso;  // host library
    return {tier, tolerance};
}

SolverTier SolverDispatch::verified_tier(std::optional<double> residual) const {
    if (!residual || !std::isfinite(*residual) || *residual < 0 || !std::isfinite(tolerance) ||
        tolerance <= 0 || *residual > tolerance)
        return SolverTier::CpuSparseLu;
    return tier;
}

}  // namespace kr::bvh
