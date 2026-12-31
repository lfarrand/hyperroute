// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Step MC6(a) (plan item 78): exhaustive unit tests for 64B-aligned SoA exact-copper buckets,
// dispatch, and identical results for the scalar and SIMD kernels.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "exact_copper_simd.hpp"
#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/geometry.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using namespace kr::grid_router::exact_simd;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

std::vector<const ExactCopperOps*> available_backends() {
    std::vector<const ExactCopperOps*> out;
    for (auto level : {SimdLevel::Scalar, SimdLevel::Avx2, SimdLevel::Avx512, SimdLevel::Neon}) {
        if (const auto* ops = exact_copper_ops_for(level)) out.push_back(ops);
    }
    return out;
}

// Exact floating-point reference oracle for vertex-vs-def-track fallback.
struct DefVertexOracle {
    const ExactDefBucket* buckets = nullptr;
    int32_t qx = 0, qy = 0;
    double g = 100.0;
    double thr_um = 250.0;

    static bool check(void* raw, std::size_t bi, uint32_t i) {
        const auto& o = *static_cast<const DefVertexOracle*>(raw);
        const auto it = o.buckets[bi].at(i);
        double d;
        if (it.flags & 2u) {
            const Vec2 du{static_cast<double>(it.x - o.qx) * o.g, static_cast<double>(it.y - o.qy) * o.g};
            const Vec2 dv{static_cast<double>(it.x + it.dx - o.qx) * o.g,
                          static_cast<double>(it.y + it.dy - o.qy) * o.g};
            d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
        } else {
            const double dx = static_cast<double>(it.x - o.qx);
            const double dy = static_cast<double>(it.y - o.qy);
            d = std::sqrt(dx * dx + dy * dy) * o.g;
        }
        return d <= o.thr_um;
    }
};

// Exact floating-point reference oracle for segment-vs-def-track fallback.
struct DefSegmentOracle {
    const ExactDefBucket* buckets = nullptr;
    int32_t x0 = 0, y0 = 0, sdx = 0, sdy = 0;
    double g = 100.0;
    double thr_um = 250.0;

    static bool check(void* raw, std::size_t bi, uint32_t i) {
        const auto& o = *static_cast<const DefSegmentOracle*>(raw);
        const auto it = o.buckets[bi].at(i);
        const Vec2 seg_b{static_cast<double>(o.sdx) * o.g, static_cast<double>(o.sdy) * o.g};
        const Vec2 du{static_cast<double>(it.x - o.x0) * o.g, static_cast<double>(it.y - o.y0) * o.g};
        double d;
        if (it.flags & 2u) {
            const Vec2 dv{static_cast<double>(it.x + it.dx - o.x0) * o.g,
                          static_cast<double>(it.y + it.dy - o.y0) * o.g};
            d = dist_segment_segment(Vec2{0.0, 0.0}, seg_b, du, dv);
        } else {
            d = dist_point_segment(du, Vec2{0.0, 0.0}, seg_b);
        }
        return d <= o.thr_um;
    }
};

struct HitRecorder {
    std::vector<std::tuple<std::size_t, uint32_t, int64_t>> hits;
    bool operator==(const HitRecorder&) const = default;
    static bool record_def(void* raw, std::size_t bi, uint32_t i) {
        return record(raw, bi, i, 0);
    }
    static bool record(void* raw, std::size_t bi, uint32_t i, int64_t d2) {
        auto* r = static_cast<HitRecorder*>(raw);
        r->hits.emplace_back(bi, i, d2);
        return false;  // collect all surviving hits
    }
};

struct Bounds {
    int64_t hi_box_d2 = 0, lo_pt_d2 = 0, hi_d2_twice = 0, lo_d2_twice = 0;
};

Bounds make_bounds(double thr_um, double g) {
    const double t = thr_um / g;
    const double t_hi = t * (1.0 + 1e-9) + 1e-9;
    const double t_lo = t * (1.0 - 1e-9) - 1e-9;
    Bounds b;
    b.hi_box_d2 = static_cast<int64_t>(std::floor(t_hi * t_hi));
    b.lo_pt_d2 = t_lo > 0.0 ? static_cast<int64_t>(std::ceil(t_lo * t_lo)) : 0;
    b.hi_d2_twice = static_cast<int64_t>(std::floor(2.0 * t_hi * t_hi));
    b.lo_d2_twice = t_lo > 0.0 ? static_cast<int64_t>(std::ceil(2.0 * t_lo * t_lo)) : 0;
    return b;
}

}  // namespace

TEST_CASE("Via bounds reject wrapped coordinates on both axes", "[exact_simd][apple_wave]") {
    ExactViaBucket bucket;
    for (int x : {INT32_MIN, -6, -5, 0, 5, 6, INT32_MAX}) {
        bucket.push_back(1, x, 0, 0, 300.0, 150.0, 200.0, 125.0);
        bucket.push_back(1, 0, x, 0, 300.0, 150.0, 200.0, 125.0);
    }
    const auto query = make_via_box_query(0, false, nullptr, 0, 0, 0, 0, 0, 0, true, 25);
    REQUIRE(query.fast32);
    for (const auto* ops : available_backends()) {
        HitRecorder result;
        ops->scan_via_bucket(bucket, query, HitRecorder::record, &result);
        const HitRecorder expected{{{0, 4, 25}, {0, 5, 25}, {0, 6, 0}, {0, 7, 0}, {0, 8, 25}, {0, 9, 25}}};
        CHECK(result == expected);
    }
}

TEST_CASE("Via scans include the squared distance limit", "[exact_simd][exact_clearance_simd]") {
    // Fill a complete vector. Only the last via is on the circle. The others
    // are inside its bounding box but outside the circle.
    ExactViaBucket bucket;
    for (int i = 0; i < 16; ++i)
        bucket.push_back(1, i == 15 ? 3 : 4, 4, 0, 300.0, 150.0, 200.0, 125.0);
    const auto query = make_via_box_query(0, false, nullptr, 0, 0, 0, 0, 0, 0, true, 25);
    REQUIRE(query.fast32);
    for (const auto* ops : available_backends()) {
        DYNAMIC_SECTION((ops == &exact_copper_ops_scalar() ? "reference" : simd_level_name(ops->level))) {
            HitRecorder result;
            ops->scan_via_bucket(bucket, query, &HitRecorder::record, &result);
            REQUIRE(result.hits.size() == 1);
            CHECK(std::get<1>(result.hits.front()) == 15);
            CHECK(std::get<2>(result.hits.front()) == 25);
        }
    }
}

TEST_CASE("Exact copper SIMD runtime detection and scoped override", "[exact_simd][exact_clearance_simd]") {
    const SimdLevel hw = detected_simd_level();
    const auto* initial = &exact_copper_ops();
#if defined(KR_EXACT_SIMD_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
    REQUIRE(hw == SimdLevel::Neon);
    REQUIRE(initial == exact_copper_ops_for(SimdLevel::Neon));
    CHECK(exact_copper_ops_for(SimdLevel::Avx2) == nullptr);
    CHECK(exact_copper_ops_for(SimdLevel::Avx512) == nullptr);
#else
    CHECK(exact_copper_ops_for(SimdLevel::Neon) == nullptr);
#endif
    CHECK(exact_copper_ops().level == hw);
    CHECK(exact_copper_ops_for(SimdLevel::Scalar) != nullptr);
    CHECK(std::string(simd_level_name(SimdLevel::Scalar)) == "scalar");
    CHECK(std::string(simd_level_name(SimdLevel::Neon)) == "neon");
    CHECK(std::string(simd_level_name(SimdLevel::Avx2)) == "avx2");
    CHECK(std::string(simd_level_name(SimdLevel::Avx512)) == "avx512");

    {
        ScopedSimdOverride ov(SimdLevel::Scalar);
        CHECK(ov.active());
        CHECK(exact_copper_ops().level == SimdLevel::Scalar);
        CHECK(&exact_copper_ops() == &exact_copper_ops_scalar());
    }
    CHECK(&exact_copper_ops() == initial);
    CHECK(exact_copper_ops().level == hw);

    for (const auto* ops : available_backends()) {
        ScopedSimdOverride ov(ops->level);
        REQUIRE(ov.active());
        CHECK(&exact_copper_ops() == ops);
    }
    CHECK(exact_copper_ops().level == hw);
}

TEST_CASE("SoA exact-copper buckets support growth, swap-pop erase, copy, and move", "[exact_simd][exact_clearance_simd]") {
    SECTION("ExactDefBucket") {
        ExactDefBucket b;
        CHECK(b.empty());
        for (int i = 0; i < 40; ++i) {
            b.push_back(i % 5, 100 + i, 200 - i, static_cast<int8_t>((i % 3) - 1),
                        static_cast<int8_t>(((i / 3) % 3) - 1), static_cast<uint8_t>(i & 6));
        }
        CHECK(b.size() == 40u);
        CHECK(b.capacity() >= 40u);
        CHECK(reinterpret_cast<std::uintptr_t>(b.net_data()) % 64u == 0u);

        ExactDefBucket copy(b);
        CHECK(copy.size() == 40u);
        for (uint32_t i = 0; i < 40u; ++i) {
            CHECK(copy.at(i).net == b.at(i).net);
            CHECK(copy.at(i).x == b.at(i).x);
            CHECK(copy.at(i).y == b.at(i).y);
            CHECK(copy.at(i).dx == b.at(i).dx);
            CHECK(copy.at(i).dy == b.at(i).dy);
            CHECK(copy.at(i).flags == b.at(i).flags);
        }

        const uint32_t rem = b.erase_net(2);
        CHECK(rem == 8u);
        CHECK(b.size() == 32u);
        int seen = 0;
        for (const auto& it : b) {
            CHECK(it.net != 2);
            ++seen;
        }
        CHECK(seen == 32);

        ExactDefBucket moved(std::move(b));
        CHECK(moved.size() == 32u);
        CHECK(b.empty());
        ExactDefBucket assigned;
        assigned = copy;
        CHECK(assigned.size() == 40u);
        assigned = std::move(moved);
        CHECK(assigned.size() == 32u);
        assigned.clear();
        CHECK(assigned.empty());
    }

    SECTION("ExactWideBucket") {
        ExactWideBucket b;
        for (int i = 0; i < 20; ++i) {
            b.push_back(i % 4, i * 3, -i * 2, 1, -1, 2u, 125.0 + i, 200.0 + i * 0.5);
        }
        CHECK(b.size() == 20u);
        CHECK(reinterpret_cast<std::uintptr_t>(b.net_data()) % 64u == 0u);
        ExactWideBucket c = b;
        CHECK(c.erase_net(1) == 5u);
        CHECK(c.size() == 15u);
        for (const auto& it : c) CHECK(it.net != 1);
        ExactWideBucket m(std::move(c));
        CHECK(m.size() == 15u);
        CHECK(c.empty());
    }

    SECTION("ExactViaBucket") {
        ExactViaBucket b;
        b.push_back(7, 10, 20, 0, 300.0, 150.0, 200.0, 100.0);
        CHECK(b.size() == 1u);
        CHECK(b.capacity() == 1u);  // 1-via fast slab
        for (int i = 1; i < 19; ++i) {
            b.push_back(i % 3, 10 + i, 20 + i, i % 4, 250.0 + i, 120.0, 180.0, 90.0);
        }
        CHECK(b.size() == 19u);
        CHECK(b.capacity() >= 19u);
        CHECK(reinterpret_cast<std::uintptr_t>(b.net_data()) % 64u == 0u);
        ExactViaBucket copy(b);
        CHECK(copy.erase_net(0) == 6u);
        CHECK(copy.size() == 13u);
        for (const auto& it : copy) CHECK(it.net != 0);
        ExactViaBucket m;
        m = std::move(copy);
        CHECK(m.size() == 13u);
        CHECK(copy.empty());
    }
}

TEST_CASE("NEON resolves equal contacts before a later conflict", "[exact_simd][exact_clearance_simd]") {
    // The first two point capsules touch. The third is strictly inside.
    // The fourth must never reach the callback, even in a single vector.
    ExactDefBucket def;
    for (int x : {5, -5, 4, 5}) def.push_back(1, x, 0, 0, 0, 0);
    const auto v = make_def_vertex_query(0, false, nullptr, 0, 0, true, 25, 25, 50, 50);
    const auto s = make_def_segment_query(0, false, nullptr, 0, 0, 0, 0, true, 25, 25, 50, 50);
    const HitRecorder expected{{{0, 0, 0}, {0, 1, 0}}};
    for (auto level : {SimdLevel::Scalar, SimdLevel::Neon}) {
        const auto* ops = exact_copper_ops_for(level);
        if (!ops) continue;
        CAPTURE(simd_level_name(level));
        HitRecorder vertex, segment;
        CHECK(ops->scan_def_vertex_bucket(def, v, HitRecorder::record_def, &vertex));
        CHECK(ops->scan_def_segment_bucket(def, s, HitRecorder::record_def, &segment));
        CHECK(vertex == expected);
        CHECK(segment == expected);
    }
}

TEST_CASE("Each clearance kernel agrees with scalar on one million random shape pairs", "[exact_simd][exact_clearance_simd]") {
    const auto backends = available_backends();
    std::mt19937 rng(0x297u);
    constexpr int count = 32;
    for (int batch = 0; batch < 1'000'000 / count; ++batch) {
        ExactDefBucket def;
        ExactWideBucket wide;
        ExactViaBucket vias;
        const auto step = [&] { return static_cast<int8_t>(static_cast<int>(rng() % 3) - 1); };
        const int radius = batch % 5 == 0 ? kFast32MaxRadius : static_cast<int>(rng() % 12);
        const auto offset = [&] { return static_cast<int>(rng() % (2 * radius + 5)) - radius - 2; };
        for (int i = 0; i < count; ++i) {
            const int x = offset(), y = offset();
            const int8_t dx = step(), dy = step();
            const uint8_t flags = (dx || dy) ? 2u : 0u;
            def.push_back(1, x, y, dx, dy, flags);
            wide.push_back(1, x, y, dx, dy, flags, 250.0, 200.0);
            vias.push_back(1, x, y, 0, 300.0, 150.0, 200.0, 125.0);
        }
        // Zero lower bounds send every possible hit to the recorder. No early return
        // can hide a difference in a later lane.
        const int r2 = radius * radius;
        const auto v = make_def_vertex_query(0, false, nullptr, 0, 0, true, r2, 0, 2 * r2, 0);
        const int sx = step(), sy = step();
        const auto s = make_def_segment_query(0, false, nullptr, 0, 0, sx, sy, true, r2, 0, 2 * r2, 0);
        const auto w = make_track_box_query(0, false, nullptr, 0, 0, s.qx0, s.qx1, s.qy0, s.qy1, true, r2);
        const auto h = make_via_box_query(0, false, nullptr, 0, 0, s.qx0, s.qx1, s.qy0, s.qy1, true, r2);
        const auto collect = [&](const ExactCopperOps& ops) {
            std::array<HitRecorder, 4> hits;
            REQUIRE_FALSE(ops.scan_def_vertex_bucket(def, v, HitRecorder::record_def, &hits[0]));
            REQUIRE_FALSE(ops.scan_def_segment_bucket(def, s, HitRecorder::record_def, &hits[1]));
            REQUIRE_FALSE(ops.scan_wide_bucket(wide, w, HitRecorder::record, &hits[2]));
            REQUIRE_FALSE(ops.scan_via_bucket(vias, h, HitRecorder::record, &hits[3]));
            return hits;
        };
        const auto expected = collect(exact_copper_ops_scalar());
        for (std::size_t i = 1; i < backends.size(); ++i) {
            CAPTURE(batch, radius, i);
            const auto actual = collect(*backends[i]);
            REQUIRE(actual == expected);
        }
    }
}

TEST_CASE("Scalar and SIMD agree across 10,000+ randomized and boundary cases", "[exact_simd][exact_clearance_simd]") {
    const auto backends = available_backends();
    const ExactCopperOps* scalar = backends[0];
    REQUIRE(scalar != nullptr);
    REQUIRE(scalar->level == SimdLevel::Scalar);

    std::mt19937 rng(0x5EED1234u);
    constexpr double kGridUm = 100.0;
    const int32_t ov_slots_data[16] = {-1, 0, -1, -1, 1, -1, -1, -1, -1, 2, -1, -1, -1, -1, -1, -1};

    // 1. Exhaustive tail counts 0..33 across vertex & segment default-track buckets.
    int total_cases = 0;
    for (int count = 0; count <= 33; ++count) {
        for (int trial = 0; trial < 90; ++trial) {
            ExactDefBucket b;
            const int32_t qx = static_cast<int32_t>((rng() % 2001u) - 1000);
            const int32_t qy = static_cast<int32_t>((rng() % 2001u) - 1000);
            const int32_t qnet = static_cast<int32_t>(rng() % 16u);
            const bool single_other = (trial % 5) == 0;
            const bool use_ov = !single_other && ((trial % 7) == 0);
            const double thr_um = (trial % 11 == 0) ? 1.0 : (50.0 + static_cast<double>(rng() % 650u));
            const Bounds bnd = make_bounds(thr_um, kGridUm);

            for (int k = 0; k < count; ++k) {
                const int32_t inet = static_cast<int32_t>(rng() % 16u);
                const int32_t ix = qx + static_cast<int32_t>(rng() % 19u) - 9;
                const int32_t iy = qy + static_cast<int32_t>(rng() % 19u) - 9;
                const int8_t dx = static_cast<int8_t>(static_cast<int>(rng() % 3u) - 1);
                const int8_t dy = static_cast<int8_t>(static_cast<int>(rng() % 3u) - 1);
                const uint8_t fl = (dx != 0 || dy != 0) ? 2u : 0u;
                b.push_back(inet, ix, iy, dx, dy, fl);
            }

            // Vertex query equivalence.
            {
                const auto dq = make_def_vertex_query(qnet, single_other, use_ov ? ov_slots_data : nullptr, qx, qy,
                                                      true, bnd.hi_box_d2, bnd.lo_pt_d2, bnd.hi_d2_twice,
                                                      bnd.lo_d2_twice);
                DefVertexOracle oracle{&b, qx, qy, kGridUm, thr_um};
                const bool ref = scalar->scan_def_vertex_bucket(b, dq, &DefVertexOracle::check, &oracle);
                for (std::size_t bi = 1; bi < backends.size(); ++bi) {
                    const bool got = backends[bi]->scan_def_vertex_bucket(b, dq, &DefVertexOracle::check, &oracle);
                    REQUIRE(got == ref);
                }
                ++total_cases;
            }

            // Segment query equivalence (all 9 unit steps including 0-length & 45-degree diagonals).
            {
                const int32_t sdx = static_cast<int32_t>(rng() % 3u) - 1;
                const int32_t sdy = static_cast<int32_t>(rng() % 3u) - 1;
                const auto sq = make_def_segment_query(qnet, single_other, use_ov ? ov_slots_data : nullptr, qx, qy,
                                                       sdx, sdy, true, bnd.hi_box_d2, bnd.lo_pt_d2, bnd.hi_d2_twice,
                                                       bnd.lo_d2_twice);
                DefSegmentOracle oracle{&b, qx, qy, sdx, sdy, kGridUm, thr_um};
                const bool ref = scalar->scan_def_segment_bucket(b, sq, &DefSegmentOracle::check, &oracle);
                for (std::size_t bi = 1; bi < backends.size(); ++bi) {
                    const bool got = backends[bi]->scan_def_segment_bucket(b, sq, &DefSegmentOracle::check, &oracle);
                    REQUIRE(got == ref);
                }
                ++total_cases;
            }
        }
    }

    // 2. Wide-track and Via box filter equivalence across counts 0..33 (exact set of hits + box_d2).
    for (int count = 0; count <= 33; ++count) {
        for (int trial = 0; trial < 60; ++trial) {
            const int32_t qx = static_cast<int32_t>((rng() % 1001u) - 500);
            const int32_t qy = static_cast<int32_t>((rng() % 1001u) - 500);
            const int32_t sdx = static_cast<int32_t>(rng() % 3u) - 1;
            const int32_t sdy = static_cast<int32_t>(rng() % 3u) - 1;
            const int32_t qx0 = sdx < 0 ? sdx : 0, qx1 = sdx > 0 ? sdx : 0;
            const int32_t qy0 = sdy < 0 ? sdy : 0, qy1 = sdy > 0 ? sdy : 0;
            const int32_t qnet = static_cast<int32_t>(rng() % 16u);
            const bool single_other = (trial % 4) == 0;
            const bool use_ov = !single_other && ((trial % 6) == 0);
            const int64_t hi_box_d2 = static_cast<int64_t>(rng() % 45u);

            ExactWideBucket wb;
            ExactViaBucket vb;
            for (int k = 0; k < count; ++k) {
                const int32_t inet = static_cast<int32_t>(rng() % 16u);
                const int32_t ix = qx + static_cast<int32_t>(rng() % 17u) - 8;
                const int32_t iy = qy + static_cast<int32_t>(rng() % 17u) - 8;
                const int8_t dx = static_cast<int8_t>(static_cast<int>(rng() % 3u) - 1);
                const int8_t dy = static_cast<int8_t>(static_cast<int>(rng() % 3u) - 1);
                wb.push_back(inet, ix, iy, dx, dy, (dx || dy) ? 2u : 0u, 250.0, 200.0);
                vb.push_back(inet, ix, iy, k % 4, 300.0, 150.0, 200.0, 125.0);
            }

            {
                const auto wq = make_track_box_query(qnet, single_other, use_ov ? ov_slots_data : nullptr, qx, qy, qx0,
                                                     qx1, qy0, qy1, true, hi_box_d2);
                HitRecorder ref;
                scalar->scan_wide_bucket(wb, wq, &HitRecorder::record, &ref);
                for (std::size_t bi = 1; bi < backends.size(); ++bi) {
                    HitRecorder got;
                    backends[bi]->scan_wide_bucket(wb, wq, &HitRecorder::record, &got);
                    REQUIRE(got.hits == ref.hits);
                }
                ++total_cases;
            }

            {
                const auto vq = make_via_box_query(qnet, single_other, use_ov ? ov_slots_data : nullptr, qx, qy, qx0,
                                                   qx1, qy0, qy1, true, hi_box_d2);
                HitRecorder ref;
                scalar->scan_via_bucket(vb, vq, &HitRecorder::record, &ref);
                for (std::size_t bi = 1; bi < backends.size(); ++bi) {
                    HitRecorder got;
                    backends[bi]->scan_via_bucket(vb, vq, &HitRecorder::record, &got);
                    REQUIRE(got.hits == ref.hits);
                }
                ++total_cases;
            }
        }
    }

    REQUIRE(total_cases >= 10000);
}

TEST_CASE("Overflow boundaries, degenerate segments, and 2D bitmap grid scans match across ISAs",
          "[exact_simd][exact_clearance_simd]") {
    const auto backends = available_backends();
    const ExactCopperOps* scalar = backends[0];

    SECTION("Distant points cannot wrap into the query at either coordinate limit") {
        for (int sign : {-1, 1}) {
            const int32_t x = sign * (std::numeric_limits<int32_t>::max() - 2);
            ExactDefBucket def;
            ExactWideBucket wide;
            ExactViaBucket vias;
            for (int32_t pos : {-x, x}) {
                def.push_back(1, pos, pos, 0, 0, 0);
                wide.push_back(1, pos, pos, 0, 0, 0, 250.0, 200.0);
                vias.push_back(1, pos, pos, 0, 300.0, 150.0, 200.0, 125.0);
            }
            const auto v = make_def_vertex_query(0, false, nullptr, x, x, true, 0, 0, 0, 0);
            const auto s = make_def_segment_query(0, false, nullptr, x, x, 0, 0, true, 0, 0, 0, 0);
            const auto w = make_track_box_query(0, false, nullptr, x, x, 0, 0, 0, 0, true, 0);
            const auto h = make_via_box_query(0, false, nullptr, x, x, 0, 0, 0, 0, true, 0);
            const HitRecorder expected{{{0, 1, 0}}};
            for (const auto* ops : backends) {
                CAPTURE(sign, simd_level_name(ops->level));
                HitRecorder a, b, c, d;
                CHECK_FALSE(ops->scan_def_vertex_bucket(def, v, HitRecorder::record_def, &a));
                CHECK_FALSE(ops->scan_def_segment_bucket(def, s, HitRecorder::record_def, &b));
                CHECK_FALSE(ops->scan_wide_bucket(wide, w, HitRecorder::record, &c));
                CHECK_FALSE(ops->scan_via_bucket(vias, h, HitRecorder::record, &d));
                CHECK(a == expected);
                CHECK(b == expected);
                CHECK(c == expected);
                CHECK(d == expected);
            }
        }
    }

    SECTION("Extreme coordinates & huge radii safely fall back to 64-bit exact math") {
        ExactDefBucket b;
        constexpr int32_t kNearMax = std::numeric_limits<int32_t>::max() - 2;
        constexpr int32_t kNearMin = std::numeric_limits<int32_t>::min() + 2;
        b.push_back(1, kNearMax, kNearMax, -1, -1, 2u);
        b.push_back(2, kNearMin, kNearMin, 1, 1, 2u);
        b.push_back(3, 0, 0, 0, 0, 0u);

        // Near INT32_MAX: fast32 must disable itself and delegate to 64-bit exact scalar.
        const auto q_hi = make_def_vertex_query(0, false, nullptr, kNearMax, kNearMax, true, 16, 4, 32, 8);
        CHECK_FALSE(q_hi.fast32);
        DefVertexOracle o_hi{&b, kNearMax, kNearMax, 100.0, 250.0};
        const bool ref_hi = scalar->scan_def_vertex_bucket(b, q_hi, &DefVertexOracle::check, &o_hi);
        CHECK(ref_hi);
        for (std::size_t bi = 1; bi < backends.size(); ++bi) {
            CHECK(backends[bi]->scan_def_vertex_bucket(b, q_hi, &DefVertexOracle::check, &o_hi) == ref_hi);
        }

        // Huge radius > 20,000 cells: fast32 disabled, 64-bit exact agrees.
        const int64_t huge_d2 = 900'000'000LL;
        const auto q_big = make_def_segment_query(0, false, nullptr, 0, 0, 1, 1, true, huge_d2, 10, 2 * huge_d2, 20);
        CHECK_FALSE(q_big.fast32);
        DefSegmentOracle o_big{&b, 0, 0, 1, 1, 100.0, 3'000'000.0};
        const bool ref_big = scalar->scan_def_segment_bucket(b, q_big, &DefSegmentOracle::check, &o_big);
        CHECK(ref_big);
        for (std::size_t bi = 1; bi < backends.size(); ++bi) {
            CHECK(backends[bi]->scan_def_segment_bucket(b, q_big, &DefSegmentOracle::check, &o_big) == ref_big);
        }

        // fast == false (non-unit segment query): must invoke fallback on all net-matched items.
        const auto q_nofast = make_def_segment_query(0, false, nullptr, 0, 0, 5, 0, false, 0, 0, 0, 0);
        CHECK_FALSE(q_nofast.fast32);
        DefSegmentOracle o_nf{&b, 0, 0, 5, 0, 100.0, 250.0};
        const bool ref_nf = scalar->scan_def_segment_bucket(b, q_nofast, &DefSegmentOracle::check, &o_nf);
        CHECK(ref_nf);
        for (std::size_t bi = 1; bi < backends.size(); ++bi) {
            CHECK(backends[bi]->scan_def_segment_bucket(b, q_nofast, &DefSegmentOracle::check, &o_nf) == ref_nf);
        }
    }

    SECTION("Non-unit grid queries keep the bucket index and the scalar callback order") {
        const uint64_t bits = 2;
        ExactDefBucket def[2];
        ExactWideBucket wide[2];
        ExactViaBucket vias[2];
        for (int i = 0; i < 5; ++i) {
            def[1].push_back(i, i, 0, 1, 0, 2u);
            wide[1].push_back(i, i, 0, 1, 0, 2u, 250.0, 200.0);
            vias[1].push_back(i, i, 0, 0, 300.0, 150.0, 200.0, 125.0);
        }
        const auto v = make_def_vertex_query(1, false, nullptr, 0, 0, false, 0, 0, 0, 0);
        const auto s = make_def_segment_query(1, false, nullptr, 0, 0, 5, 0, false, 0, 0, 0, 0);
        const auto w = make_track_box_query(1, false, nullptr, 0, 0, 0, 5, 0, 0, false, 0);
        const auto h = make_via_box_query(1, false, nullptr, 0, 0, 0, 5, 0, 0, false, 0);
        const HitRecorder expected{{{1, 0, 0}, {1, 2, 0}, {1, 3, 0}, {1, 4, 0}}};
        for (const auto* ops : backends) {
            HitRecorder a, b, c, d;
            CHECK_FALSE(ops->scan_def_vertex_grid(&bits, 0, 1, 0, 0, 1, 2, def, v, HitRecorder::record_def, &a));
            CHECK_FALSE(ops->scan_def_segment_grid(&bits, 0, 1, 0, 0, 1, 2, def, s, HitRecorder::record_def, &b));
            CHECK_FALSE(ops->scan_wide_grid(&bits, 0, 1, 0, 0, 1, 2, wide, w, HitRecorder::record, &c));
            CHECK_FALSE(ops->scan_via_grid(&bits, 0, 1, 0, 0, 1, 2, vias, h, HitRecorder::record, &d));
            CHECK(a == expected);
            CHECK(b == expected);
            CHECK(c == expected);
            CHECK(d == expected);
        }
    }

    SECTION("Exact crossing diagonals (AABB overlap) and 1 um boundary precision") {
        ExactDefBucket b;
        // Crossing diagonal (0, 1) -> (1, 0) intersects query (0, 0) -> (1, 1) with distance 0.
        b.push_back(5, 0, 1, 1, -1, 2u);
        // Parallel diagonal at distance sqrt(2) * 100 um = 141.421356 um: test 141 um vs 142 um!
        b.push_back(6, 2, 0, 1, 1, 2u);

        // Against net 6 only (single_other = true): 141 um clear, 142 um conflict.
        for (double thr : {140.0, 141.0, 141.4213562, 141.4213563, 142.0}) {
            const Bounds bnd = make_bounds(thr, 100.0);
            const auto sq = make_def_segment_query(6, true, nullptr, 0, 0, 1, 1, true, bnd.hi_box_d2, bnd.lo_pt_d2,
                                                   bnd.hi_d2_twice, bnd.lo_d2_twice);
            DefSegmentOracle o{&b, 0, 0, 1, 1, 100.0, thr};
            const bool ref = scalar->scan_def_segment_bucket(b, sq, &DefSegmentOracle::check, &o);
            for (std::size_t bi = 1; bi < backends.size(); ++bi) {
                CHECK(backends[bi]->scan_def_segment_bucket(b, sq, &DefSegmentOracle::check, &o) == ref);
            }
        }

        // Against net 5 only (crossing diagonal, AABB overlap gx==0 && gy==0): MUST report conflict even for tiny 1 um!
        const Bounds bnd1 = make_bounds(1.0, 100.0);
        const auto sq5 = make_def_segment_query(5, true, nullptr, 0, 0, 1, 1, true, bnd1.hi_box_d2, bnd1.lo_pt_d2,
                                                bnd1.hi_d2_twice, bnd1.lo_d2_twice);
        DefSegmentOracle o5{&b, 0, 0, 1, 1, 100.0, 1.0};
        CHECK(scalar->scan_def_segment_bucket(b, sq5, &DefSegmentOracle::check, &o5));
        for (std::size_t bi = 1; bi < backends.size(); ++bi) {
            CHECK(backends[bi]->scan_def_segment_bucket(b, sq5, &DefSegmentOracle::check, &o5));
        }
    }

    SECTION("Multi-bucket 2D bitmap grid scans match identically across ISAs") {
        constexpr int bx_n = 70, by_n = 12, bw_n = (bx_n + 63) >> 6;
        std::vector<ExactDefBucket> def_grid(static_cast<std::size_t>(bx_n * by_n));
        std::vector<ExactWideBucket> wide_grid(static_cast<std::size_t>(bx_n * by_n));
        std::vector<ExactViaBucket> via_grid(static_cast<std::size_t>(bx_n * by_n));
        std::vector<uint64_t> def_bits(static_cast<std::size_t>(by_n * bw_n), 0);
        std::vector<uint64_t> wide_bits(static_cast<std::size_t>(by_n * bw_n), 0);
        std::vector<uint64_t> via_bits(static_cast<std::size_t>(by_n * bw_n), 0);

        std::mt19937 rng(0xCAFEBABEu);
        auto set_bit = [&](std::vector<uint64_t>& bits, int bx, int by) {
            bits[static_cast<std::size_t>(by * bw_n + (bx >> 6))] |= (uint64_t{1} << (bx & 63));
        };
        for (int by = 0; by < by_n; ++by) {
            for (int bx = 0; bx < bx_n; ++bx) {
                if ((rng() % 3u) != 0) continue;
                const std::size_t bi = static_cast<std::size_t>(by * bx_n + bx);
                const int n_items = 1 + static_cast<int>(rng() % 20u);
                for (int k = 0; k < n_items; ++k) {
                    const int32_t inet = static_cast<int32_t>(rng() % 10u);
                    const int32_t x = bx * 8 + static_cast<int32_t>(rng() % 8u);
                    const int32_t y = by * 8 + static_cast<int32_t>(rng() % 8u);
                    const int8_t dx = static_cast<int8_t>(static_cast<int>(rng() % 3u) - 1);
                    const int8_t dy = static_cast<int8_t>(static_cast<int>(rng() % 3u) - 1);
                    def_grid[bi].push_back(inet, x, y, dx, dy, (dx || dy) ? 2u : 0u);
                    wide_grid[bi].push_back(inet, x, y, dx, dy, (dx || dy) ? 2u : 0u, 200.0, 200.0);
                    if (k < 4) via_grid[bi].push_back(inet, x, y, 0, 300.0, 150.0, 200.0, 125.0);
                }
                set_bit(def_bits, bx, by);
                set_bit(wide_bits, bx, by);
                if (!via_grid[bi].empty()) set_bit(via_bits, bx, by);
            }
        }

        const Bounds bnd = make_bounds(260.0, 100.0);
        for (int q = 0; q < 200; ++q) {
            const int32_t qx = static_cast<int32_t>(rng() % static_cast<uint32_t>(bx_n * 8));
            const int32_t qy = static_cast<int32_t>(rng() % static_cast<uint32_t>(by_n * 8));
            const int32_t qnet = static_cast<int32_t>(rng() % 10u);
            const int bx0 = std::max(0, (qx - 5) >> 3), bx1 = std::min(bx_n - 1, (qx + 5) >> 3);
            const int by0 = std::max(0, (qy - 5) >> 3), by1 = std::min(by_n - 1, (qy + 5) >> 3);

            const auto dq = make_def_vertex_query(qnet, false, nullptr, qx, qy, true, bnd.hi_box_d2, bnd.lo_pt_d2,
                                                  bnd.hi_d2_twice, bnd.lo_d2_twice);
            DefVertexOracle vo{def_grid.data(), qx, qy, 100.0, 260.0};
            const bool ref_v = scalar->scan_def_vertex_grid(def_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n,
                                                            def_grid.data(), dq, &DefVertexOracle::check, &vo);

            const int32_t sdx = static_cast<int32_t>(rng() % 3u) - 1;
            const int32_t sdy = static_cast<int32_t>(rng() % 3u) - 1;
            const auto sq = make_def_segment_query(qnet, false, nullptr, qx, qy, sdx, sdy, true, bnd.hi_box_d2,
                                                   bnd.lo_pt_d2, bnd.hi_d2_twice, bnd.lo_d2_twice);
            DefSegmentOracle so{def_grid.data(), qx, qy, sdx, sdy, 100.0, 260.0};
            const bool ref_s = scalar->scan_def_segment_grid(def_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n,
                                                             def_grid.data(), sq, &DefSegmentOracle::check, &so);

            const auto wq = make_track_box_query(qnet, false, nullptr, qx, qy, 0, 0, 0, 0, true, bnd.hi_box_d2);
            HitRecorder ref_w;
            scalar->scan_wide_grid(wide_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n, wide_grid.data(), wq,
                                   &HitRecorder::record, &ref_w);

            const auto vq = make_via_box_query(qnet, false, nullptr, qx, qy, 0, 0, 0, 0, true, bnd.hi_box_d2);
            HitRecorder ref_via;
            scalar->scan_via_grid(via_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n, via_grid.data(), vq,
                                  &HitRecorder::record, &ref_via);

            for (std::size_t bi = 1; bi < backends.size(); ++bi) {
                REQUIRE(backends[bi]->scan_def_vertex_grid(def_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n,
                                                           def_grid.data(), dq, &DefVertexOracle::check, &vo) == ref_v);
                REQUIRE(backends[bi]->scan_def_segment_grid(def_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n,
                                                            def_grid.data(), sq, &DefSegmentOracle::check,
                                                            &so) == ref_s);
                HitRecorder got_w;
                backends[bi]->scan_wide_grid(wide_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n, wide_grid.data(), wq,
                                             &HitRecorder::record, &got_w);
                REQUIRE(got_w.hits == ref_w.hits);

                HitRecorder got_via;
                backends[bi]->scan_via_grid(via_bits.data(), bx0, bx1, by0, by1, bw_n, bx_n, via_grid.data(), vq,
                                            &HitRecorder::record, &got_via);
                REQUIRE(got_via.hits == ref_via.hits);
            }
        }
    }
}

TEST_CASE("Full router produces identical sessions across clearance kernels", "[exact_simd][exact_clearance_simd][router]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 4;
    for (int k = 0; k < 6; ++k) {
        s.comps.push_back({"SMD2", "U" + std::to_string(k + 1), 3000.0 + k * 3600, 3000});
        s.comps.push_back({"SMD2", "V" + std::to_string(k + 1), 3000.0 + k * 3600, 13000});
    }
    for (int k = 0; k < 6; ++k) {
        s.nets.push_back({"S" + std::to_string(k), {"U" + std::to_string(k + 1) + "-1", "V" + std::to_string(6 - k) + "-2"}});
        s.nets.push_back({"T" + std::to_string(k), {"U" + std::to_string(k + 1) + "-2", "V" + std::to_string(k + 1) + "-1"}});
    }
    s.classes = "    (class pwr S0 S5 (rule (width 600) (clearance 250)))\n";
    const Board board = read_dsn(make_dsn(s));

    for (bool wide_batch : {false, true}) {
        RouterOptions opt;
        opt.self_check = true;
        opt.wide_batch = wide_batch;
        opt.threads = 2;

        std::string ref_ses;
        long long ref_exp = -1;
        int ref_routed = -1;

        for (const auto* ops : available_backends()) {
            std::optional<ScopedSimdOverride> ov;
            if (ops != &exact_copper_ops()) ov.emplace(ops->level);
            REQUIRE(&exact_copper_ops() == ops);
            const RouteResult r = route_board(board, opt);
            CHECK(r.connections_routed == r.connections);
            CHECK(r.work.self_check.net_boxes == 0);
            CHECK(r.work.self_check.forward_reverse == 0);
            CHECK(verify_routes(board, r, opt).empty());
            for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
                CHECK(copper_connected(board, r, ni));
            }

            std::ostringstream os;
            write_ses(os, board, r, "simd_test", "simd_test.dsn");
            const std::string ses = os.str();
            if (ref_exp < 0) {
                ref_ses = ses;
                ref_exp = r.expansions;
                ref_routed = r.connections_routed;
            } else {
                CHECK(r.connections_routed == ref_routed);
                CHECK(r.expansions == ref_exp);
                CHECK(ses == ref_ses);
            }
        }
    }
}
