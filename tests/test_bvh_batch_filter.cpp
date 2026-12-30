// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bvh_batch_filter.hpp"

#include <catch2/catch_test_macros.hpp>

#include "exact_rational_reference.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>

namespace {

using namespace kr::bvh;
using I = std::int64_t;
using U = std::uint64_t;
using exact_reference::Int;
constexpr I kMin = std::numeric_limits<I>::min();
constexpr I kMax = std::numeric_limits<I>::max();

// Exhaustive oracle. No inflated boxes, tree or production geometry predicates.
// Use the independent rational test integer for full-domain boards. The large
// fixture has |coordinate| < 5000, radius < 200, so every product (including
// the square of a determinant) fits in signed 64 bits.
int sign(I n) { return (n > 0) - (n < 0); }
int sign(const Int& n) { return n.sign(); }

template <class N>
N area(Point a, Point b, Point p) {
    return (N(b.x) - a.x) * (N(p.y) - a.y) - (N(b.y) - a.y) * (N(p.x) - a.x);
}

template <class N>
bool near(Point p, Point a, Point b, const N& radius2) {
    const N x = N(p.x) - a.x, y = N(p.y) - a.y;
    const N dx = N(b.x) - a.x, dy = N(b.y) - a.y;
    const N dot = x * dx + y * dy, length2 = dx * dx + dy * dy;
    if (sign(dot) <= 0) return sign(x * x + y * y - radius2) <= 0;
    if (sign(dot - length2) >= 0)
        return sign((x - dx) * (x - dx) + (y - dy) * (y - dy) - radius2) <= 0;
    const N cross = x * dy - y * dx;
    return sign(cross * cross - radius2 * length2) <= 0;
}

using Outline = std::vector<Point>;

Outline outline(Point a, Point b, bool box) {
    if (box && a.x != b.x && a.y != b.y) return {a, {a.x, b.y}, b, {b.x, a.y}};
    return {a, b};
}

template <class N>
bool inside(Point p, const Outline& rim) {
    // Winding number. Boundary contact is also covered by near().
    int winding = 0;
    Point a = rim.back();
    for (Point b : rim) {
        if (a.y <= p.y && p.y < b.y && sign(area<N>(a, b, p)) > 0) ++winding;
        if (b.y <= p.y && p.y < a.y && sign(area<N>(a, b, p)) < 0) --winding;
        a = b;
    }
    return winding != 0;
}

template <class N>
bool reference_hit(const Outline& first, const Outline& second, const N& radius) {
    if (inside<N>(first.front(), second) || inside<N>(second.front(), first)) return true;
    const N r2 = radius * radius;
    Point a = first.back();
    for (Point b : first) {
        Point c = second.back();
        for (Point d : second) {
            if (near(a, c, d, r2) || near(b, c, d, r2) || near(c, a, b, r2) || near(d, a, b, r2)) return true;
            if (sign(area<N>(a, b, c)) * sign(area<N>(a, b, d)) < 0 &&
                sign(area<N>(c, d, a)) * sign(area<N>(c, d, b)) < 0)
                return true;
            c = d;
            if (second.size() == 2) break;
        }
        a = b;
        if (first.size() == 2) break;
    }
    return false;
}

template <class N = Int>
BvhBatchResult checked(std::vector<Primitive> copper, std::vector<QuerySegment> queries, bool skip = true) {
    auto result = BatchFilter(copper).query(queries, skip);
    std::ranges::sort(copper, {}, &Primitive::id);
    std::ranges::sort(queries, {}, &QuerySegment::id);
    std::vector<Outline> rims;
    for (const auto& p : copper) {
        if (p.pad_corners_nm)
            rims.emplace_back(p.pad_corners_nm->begin(), p.pad_corners_nm->end());
        else
            rims.push_back(outline(p.p0_nm, p.kind == Kind::Via ? p.p0_nm : p.p1_nm, p.kind == Kind::Pad));
    }
    std::vector<Pair> expected;
    for (std::uint32_t i = 0; i < queries.size(); ++i) {
        const auto& q = queries[i];
        const auto path = outline(q.p0_nm, q.p1_nm, q.box);
        for (std::uint32_t j = 0; j < copper.size(); ++j) {
            const auto& p = copper[j];
            if (!(p.layer_mask & q.layer_mask) || (skip && p.net_id == q.net_id)) continue;
            const N radius = N(q.half_width_nm) + p.half_width_nm + std::max(q.clearance_nm, p.clearance_nm);
            if (reference_hit(path, rims[j], radius)) expected.push_back({i, j});
        }
    }
    REQUIRE_FALSE(result.stats.audited);
    REQUIRE(std::ranges::is_sorted(result.candidates));
    REQUIRE(std::ranges::adjacent_find(result.candidates) == result.candidates.end());
    REQUIRE(result.stats.candidate_pairs == result.candidates.size());
    REQUIRE(result.stats.exact_conflicts == result.conflicts.size());
    REQUIRE(result.audit(expected));
    REQUIRE(result.stats.audited);
    REQUIRE(result.stats.missed_pairs == 0);
    REQUIRE(result.stats.reference_conflicts == expected.size());
    REQUIRE(result.conflicts == expected);
    return result;
}

TEST_CASE("Batch BVH handles empty inputs and distinguishes an unaudited result from zero misses", "[item216]") {
    const Primitive p{23, 4, 1, {-1, -1}, {1, 1}};
    const QuerySegment q{11, 3, 1, {-1, 1}, {1, -1}};
    REQUIRE(checked({}, {q}).stats.max_depth == 0);
    REQUIRE(checked({p}, {}).stats.false_positive_rate == 0);
    auto result = checked({p}, {q});
    REQUIRE(result.stats.node_count == 1);
    REQUIRE(result.stats.max_depth == 1);
    REQUIRE(result.conflicts == std::vector<Pair>{{0, 0}});
    const auto truth = result.conflicts;
    result.conflicts.clear();
    REQUIRE_FALSE(result.audit(truth));
    result.candidates.clear();
    REQUIRE_FALSE(result.audit(truth));
    REQUIRE(result.stats.missed_pairs == 1);
}

TEST_CASE("Batch BVH uses closed distances, net exclusion and all layer bits", "[item216]") {
    constexpr U top = U{1} << 63;
    const Primitive p{33, 5, top | 1, {-10, 0}, {10, 0}, 2, 4};
    const std::vector<QuerySegment> q{
        {30, 1, top, {-9, 8}, {9, 8}, 1, 3},  // one above, still a candidate
        {10, 1, 1, {-9, 6}, {9, 6}, 1, 3},
        {20, 1, top, {9, 7}, {-9, 7}, 1, 3},
        {40, 5, 1, {8, 0}, {12, 0}},
        {50, 1, 2, {0, -10}, {0, 10}},
        {60, 1, 0, {0, 0}, {0, 0}},
        {70, 3, 1, {21, 0}, {21, 0}, 0, 4}};  // outside both expansions
    const auto result = checked({p}, q);
    REQUIRE(result.candidates == std::vector<Pair>{{0, 0}, {1, 0}, {2, 0}});
    REQUIRE(result.conflicts == std::vector<Pair>{{0, 0}, {1, 0}});
    REQUIRE(result.stats.false_positive_rate == 1.0 / 3);
    REQUIRE(checked({p}, q, false).conflicts.back() == Pair{3, 0});
}

TEST_CASE("Batch BVH verifies actual pad edges, contained boxes, points and diagonals", "[item216]") {
    const Corners diamond{{{0, 10}, {10, 0}, {0, -10}, {-10, 0}}};
    std::vector<Primitive> p{
        {3, 2, 7, {0, 0}, {}, 0, 0, Kind::Pad, diamond},
        {4, 2, 7, {6, 6}, {-6, -6}, 0, 0, Kind::Pad},
        {7, 2, 7, {0, 0}, {111, 222}, 1, 2, Kind::Via},
        {8, 2, 7, {-10, -10}, {10, 10}, 0, 0, Kind::ZoneEdge},
        {9, 2, 7, {3, 4}, {3, 4}},
        {10, 2, 7, {-20, 20}, {20, -20}}};
    const std::vector<QuerySegment> q{
        {1, 1, 1, {8, 8}, {8, 8}}, {2, 1, 1, {-1, -1}, {1, 1}, 0, 0, true},
        {3, 1, 1, {-30, -30}, {30, 30}, 0, 0, true}, {4, 1, 1, {3, 4}, {3, 4}, 2, 2},
        {5, 1, 1, {-15, 0}, {15, 0}}, {6, 1, 1, {8, 8}, {10, 10}, 0, 4, true},
        {7, 1, 1, {10, 10}, {8, 8}, 0, 5, true}, {8, 1, 1, {0, 10}, {0, 10}},
        {9, 1, 1, {0, 1}, {0, -1}, 0, 0, true}};
    const auto result = checked(p, q);
    REQUIRE(std::ranges::binary_search(result.candidates, Pair{0, 0}));
    REQUIRE_FALSE(std::ranges::binary_search(result.conflicts, Pair{0, 0}));
    REQUIRE(std::ranges::binary_search(result.conflicts, Pair{3, 2}));  // 3-4-5
    std::ranges::reverse(*p.front().pad_corners_nm);
    REQUIRE(checked(p, q).conflicts == result.conflicts);
}

TEST_CASE("Batch BVH keeps every bit of extreme endpoints, projections and combined radii", "[item216]") {
    const std::vector<Primitive> copper{
        {1, 1, 1, {kMin, kMin}, {kMax, kMax}}, {2, 1, 1, {kMin, 0}, {kMax, 0}},
        {3, 1, 1, {kMin, kMin}, {}, kMax, kMax, Kind::Via},
        {4, 1, 1, {kMax, kMax}, {kMax - 1, kMax - 1}, 1, 1, Kind::Pad},
        {5, 1, 1, {kMin, kMax}, {kMax, kMin}, kMax, kMax}};
    const std::vector<QuerySegment> queries{
        {1, 2, 1, {kMax, kMin}, {kMin, kMax}}, {2, 2, 1, {0, kMax}, {0, kMax}, kMax},
        {3, 2, 1, {kMax, kMin}, {kMax, kMin}, 1}, {4, 2, 1, {kMax, kMin}, {kMax, kMin}},
        {5, 2, 1, {kMax, kMax}, {kMax, kMax}, kMax, kMax},
        {6, 2, 1, {kMin, kMin + 1}, {kMax - 1, kMax}},
        {7, 2, 1, {0, kMin}, {0, kMin}, kMax}, {8, 2, 1, {kMax, kMax}, {kMin, kMin}, 0, 0, true}};
    const auto result = checked(copper, queries);
    REQUIRE(std::ranges::binary_search(result.conflicts, Pair{2, 2}));
    REQUIRE_FALSE(std::ranges::binary_search(result.conflicts, Pair{3, 2}));
    REQUIRE_FALSE(std::ranges::binary_search(result.conflicts, Pair{5, 0}));
}

TEST_CASE("Batch BVH agrees with the independent integer oracle over the full coordinate range", "[item216]") {
    std::mt19937_64 generator(216);
    const auto point = [&]() { return Point{static_cast<I>(generator()), static_cast<I>(generator())}; };
    const auto radius = [&]() { return static_cast<I>(generator() >> 1); };
    std::vector<Primitive> copper;
    std::vector<QuerySegment> queries;
    for (U i = 0; i < 64; ++i) {
        copper.push_back({i, 1, 1, point(), point(), radius(), radius(), static_cast<Kind>(i % 4)});
        queries.push_back({i, 2, 1, point(), point(), radius(), radius(), i % 5 == 0});
    }
    const auto result = checked(copper, queries);
    REQUIRE(result.stats.exact_conflicts > 0);
    REQUIRE(result.stats.exact_conflicts < result.stats.candidate_pairs);
}

TEST_CASE("Batch BVH rejects ambiguous ids, negative dimensions and malformed pads", "[item216]") {
    Primitive p{};
    QuerySegment q{};
    REQUIRE_THROWS_AS(BatchFilter(std::array{p, p}), std::invalid_argument);
    const BatchFilter tree(std::array{p});
    REQUIRE_THROWS_AS(tree.query(std::array{q, q}), std::invalid_argument);
    q.clearance_nm = -1;
    REQUIRE_THROWS_AS(tree.query(std::array{q}), std::invalid_argument);
    p.half_width_nm = -1;
    REQUIRE_THROWS_AS(BatchFilter(std::array{p}), std::invalid_argument);
    p.half_width_nm = 0;
    p.kind = static_cast<Kind>(99);
    REQUIRE_THROWS_AS(BatchFilter(std::array{p}), std::invalid_argument);
    p.kind = Kind::Pad;
    p.pad_corners_nm = Corners{{{0, 0}, {1, 1}, {1, 0}, {0, 1}}};
    REQUIRE_THROWS_AS(BatchFilter(std::array{p}), std::invalid_argument);
}

void same_bytes(const std::vector<Pair>& a, const std::vector<Pair>& b) {
    static_assert(sizeof(Pair) == 2 * sizeof(std::uint32_t));
    REQUIRE(a.size() == b.size());
    REQUIRE_FALSE(a.empty());
    REQUIRE(std::memcmp(a.data(), b.data(), a.size() * sizeof(Pair)) == 0);
}

TEST_CASE("Batch BVH exhaustively covers 10000 primitives by 2000 routes and survives permutation", "[item216]") {
    std::mt19937 generator(216);
    const auto offset = [&](int size) -> I { return static_cast<I>(generator() % (2 * size + 1)) - size; };
    const auto layers = [&]() -> U { return (U{1} << (generator() % 8)) | (U{1} << (generator() % 8)); };
    std::vector<Primitive> copper;
    for (U i = 0; i < 10000; ++i) {
        const Point p{offset(4000), offset(4000)};
        const I dx = offset(220), dy = i % 3 == 0 ? dx : offset(220);
        copper.push_back({3 * i, generator() % 31, layers(), p, {p.x + dx, p.y + dy},
                          30 + offset(20), 25 + offset(20), static_cast<Kind>(i % 4)});
    }
    std::vector<QuerySegment> queries;
    for (U i = 0; i < 2000; ++i) {
        const Point p{offset(4000), offset(4000)};
        queries.push_back({2 * i, generator() % 31, layers(), p, {p.x + offset(250), p.y + offset(250)},
                           20 + offset(20), 30 + offset(30), i % 20 == 0});
    }
    const auto result = checked<I>(copper, queries);
    REQUIRE(result.stats.node_count == 19999);
    REQUIRE(result.stats.max_depth == 15);
    REQUIRE(result.stats.reference_conflicts > 5000);
    REQUIRE(result.stats.candidate_pairs > result.stats.exact_conflicts);
    REQUIRE(result.stats.candidate_pairs < 200000);
    std::ranges::reverse(copper);
    std::ranges::rotate(queries, queries.begin() + 733);
    const BatchFilter rebuilt(copper);
    for (int run = 0; run < 2; ++run) {
        auto repeat = rebuilt.query(queries);
        same_bytes(repeat.candidates, result.candidates);
        same_bytes(repeat.conflicts, result.conflicts);
        REQUIRE(repeat.audit(result.conflicts));
        REQUIRE(repeat.stats == result.stats);
    }
}

TEST_CASE("Batch BVH splits coincident centres by canonical index", "[item216]") {
    std::vector<Primitive> copper;
    for (U i = 0; i < 128; ++i)
        copper.push_back({127 - i, i, 3, {-12, -12}, {12, 12}});
    const auto result = checked(copper, {{0, 1, 2, {12, -12}, {-12, 12}}});
    REQUIRE(result.stats.exact_conflicts == 127);
    REQUIRE(result.stats.max_depth == 8);
}

constexpr Phase kPhase{true, 1000, 200};
constexpr Trial kPassing{true, true, 100};

TEST_CASE("Class B requires opt-in, hardware, evidence and item 206 phase share", "[item216]") {
    Capabilities caps{};
    caps.vendor = Vendor::Apple;
    caps.metal = kPassing;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::CpuLinearBvh);
    caps.device.ray_traversal = kr::gpu::Flag::Yes;
    for (Phase phase : {Phase{}, Phase{false, 1000, 200}, Phase{true, 999, 200}, Phase{true, 10001, 200},
                        Phase{true, 1000, 199}})
        REQUIRE(select_bvh(caps, phase) == BvhTier::CpuLinearBvh);
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::MetalIntersectionQuery);
    caps.vendor = Vendor::Amd;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::CpuLinearBvh);
    caps.hip_rt = caps.vulkan = kPassing;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::AmdHipRt);
    caps.vulkan.phase_ns = 99;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::VulkanRayQuery);
    caps.vulkan.class_passed = false;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::AmdHipRt);
    caps.hip_rt.phase_ns = 0;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::CpuLinearBvh);
    caps.vulkan = kPassing;
    caps.vendor = Vendor::Nvidia;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::VulkanRayQuery);
    caps.vendor = Vendor::Unknown;
    REQUIRE(select_bvh(caps, kPhase) == BvhTier::CpuLinearBvh);
}

TEST_CASE("Class D accepts only capable solvers with a verified CPU FP64 residual", "[item216]") {
    constexpr double tolerance = 1e-10;
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    constexpr double infinity = std::numeric_limits<double>::infinity();
    constexpr auto cpu = SolverTier::CpuSparseLu;
    Capabilities caps{};
    caps.accelerate = caps.cudss = caps.roc_solver = caps.pardiso = kPassing;
    caps.vendor = Vendor::Apple;
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == cpu);
    caps.cpu_fp64 = true;
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == SolverTier::AppleAccelerateSparse);
    caps.vendor = Vendor::Intel;
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == SolverTier::IntelOneMklPardiso);
    caps.vendor = Vendor::Amd;
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == cpu);
    caps.device.float64 = kr::gpu::Flag::Yes;
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == SolverTier::AmdRocSolver);
    caps.vendor = Vendor::Nvidia;
    const auto solver = select_solver(caps, kPhase, tolerance);
    REQUIRE(solver.tier == SolverTier::NvidiaCuDss);
    REQUIRE(solver.tolerance == tolerance);
    REQUIRE(solver.verified_tier(0) == solver.tier);
    REQUIRE(solver.verified_tier(tolerance) == solver.tier);
    REQUIRE(solver.verified_tier(std::nullopt) == cpu);
    for (double error : {-1.0, std::nextafter(tolerance, infinity), nan, infinity})
        REQUIRE(solver.verified_tier(error) == cpu);
    for (double bad : {-1.0, 0.0, nan, infinity})
        REQUIRE(select_solver(caps, kPhase, bad).tier == cpu);
    REQUIRE(select_solver(caps, {true, 999, 200}, tolerance).tier == cpu);
    caps.cudss.available = false;
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == cpu);
    caps.cudss = {true, false, 100};
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == cpu);
    caps.cudss = kPassing;
    caps.device.float64 = kr::gpu::Flag::No;
    REQUIRE(select_solver(caps, kPhase, tolerance).tier == cpu);
}

}  // namespace
