// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "clearance_reference.hpp"

#include <catch2/catch_test_macros.hpp>

#include "exact_copper_simd.hpp"
#include "kr/geometry.hpp"

#include <cmath>
#include <limits>

namespace {

using namespace clearance_reference;

TEST_CASE("Clearance reference resolves exact rational distances", "[clearance_oracle]") {
    const Solid disk{{{0, 0}}, 2};
    const Solid other{{{3, 4}}, 1};
    REQUIRE(compare(disk, other, 1) == 1);
    REQUIRE(compare(disk, other, 2) == 0);
    REQUIRE(compare(disk, other, 3) == -1);

    // The foot on (0,0)..(3,4) is interior. The height is 3/5 nm.
    const auto h = distance2({0, 1}, {{0, 0}, {3, 4}});
    REQUIRE(h.numerator == 9);
    REQUIRE(h.denominator == 25);
    REQUIRE(h.compare(1) == -1);
    REQUIRE(compare({{{-5, -5}, {5, -5}, {5, 5}, {-5, 5}}, 0}, disk, 1) == -1);
    REQUIRE(meet({{-1, -1}, {1, 1}}, {{-1, 1}, {1, -1}}));
    REQUIRE_FALSE(meet({{0, 0}, {1, 1}}, {{2, 2}, {3, 3}}));
    REQUIRE_THROWS_AS(distance2({12001, 0}, {{0, 0}, {1, 1}}), std::out_of_range);
}

// Integer images of a 1000 nm vector, rounded once after rotation. The angle is
// in tenths of a degree. Neither the reference nor the fixtures use kr::rotate.
struct Rotation {
    int tenths;
    Point axis;
};

constexpr Rotation rotations[] = {
    {0, {1000, 0}}, {1, {1000, 2}}, {172, {955, 296}}, {450, {707, 707}},
    {900, {0, 1000}}, {1234, {-550, 835}},
};

using Figure = std::vector<Solid>;
enum Kind { Circle, Capsule, Polygon, RoundRect, Chords };

Figure make_figure(Kind kind, Point u) {
    const Point v{-u.y, u.x};
    const Point w{-u.x, -u.y};
    if (kind == Circle) return {{{{0, 0}}, 250}};
    if (kind == Capsule) return {{{w, u}, 500}};
    // Two consecutive chords of a semicircle. Do not fill in the triangle.
    if (kind == Chords) return {{{u, v}, 250}, {{v, w}, 250}};
    const Point a{2 * u.x, 2 * u.y};
    const Point b{-a.x, -a.y};
    return {{{a - v, {a.x + v.x, a.y + v.y}, {b.x + v.x, b.y + v.y}, b - v},
             kind == RoundRect ? 250 : 0}};
}

// Align the two support points. This constructs a known gap even for an oblique
// edge on the integer grid. The independent comparison still checks every edge.
Figure place(Kind kind, Point axis, bool right, Nm gap) {
    Figure f = make_figure(kind, axis);
    Point tip = f.front().core.front();
    for (const auto& s : f)
        for (Point p : s.core)
            if (right ? p.x < tip.x : p.x > tip.x) tip = p;
    const Nm x = right ? gap + f.front().radius : -f.front().radius;
    for (auto& s : f)
        for (auto& p : s.core) p = {p.x - tip.x + x, p.y - tip.y};
    return f;
}

int relation(const Figure& a, const Figure& b, Nm gap) {
    int sign = 1;
    for (const auto& s : a)
        for (const auto& t : b) sign = std::min(sign, compare(s, t, gap));
    return sign;
}

double um(Nm n) { return static_cast<double>(n) / 1000; }

std::vector<kr::Shape> shapes(const Figure& f, double offset) {
    std::vector<kr::Shape> result;
    for (const auto& s : f) {
        std::vector<kr::Vec2> p;
        for (Point v : s.core) p.push_back({offset + um(v.x), offset + um(v.y)});
        if (p.size() == 1) result.push_back(kr::Shape::circle(p[0], um(s.radius)));
        else if (p.size() == 2) result.push_back(kr::Shape::capsule(p[0], p[1], um(s.radius)));
        else {
            // A rounded rectangle is the union of its core and four strokes.
            result.push_back(kr::Shape::polygon(p));
            if (s.radius > 0)
                for (std::size_t i = 0; i < p.size(); ++i)
                    result.push_back(kr::Shape::capsule(p[i], p[(i + 1) % p.size()], um(s.radius)));
        }
    }
    return result;
}

bool closer(const std::vector<kr::Shape>& a, const std::vector<kr::Shape>& b, double limit) {
    for (const auto& s : a)
        for (const auto& t : b) {
            if (s.kind == kr::Shape::Kind::Polygon) {
                if (kr::dist_shape_shape(s, t) < limit) return true;
            } else {
                const auto end = s.kind == kr::Shape::Kind::Circle ? s.a : s.b;
                if (kr::segment_closer_than(s.a, end, t, limit + s.r)) return true;
            }
        }
    return false;
}

double minimum_gap(const std::vector<kr::Shape>& a, const std::vector<kr::Shape>& b) {
    double gap = std::numeric_limits<double>::infinity();
    for (const auto& s : a)
        for (const auto& t : b) gap = std::min(gap, kr::dist_shape_shape(s, t));
    return gap;
}

void check_pair(const Figure& a, const Figure& b) {
    constexpr Nm limit = 1000;
    const int expected = relation(a, b, limit);
    for (double offset : {0.0, 1000000.0}) {
        CAPTURE(offset, expected);
        const auto s = shapes(a, offset), t = shapes(b, offset);
        const double gap = minimum_gap(s, t);
        CHECK((gap < um(limit)) == (expected < 0));
        CHECK((gap > um(limit)) == (expected > 0));
        CHECK(closer(s, t, um(limit)) == (expected < 0));
        CHECK(closer(t, s, um(limit)) == (expected < 0));
    }
}

// Geometry tests use a strict limit. Exact copper includes equality at its
// effective threshold (after margins). Both count contact at a positive gap.
TEST_CASE("Clearance at the limit and one nm either side for every solid pair", "[clearance_oracle]") {
    constexpr Kind kinds[] = {Circle, Capsule, Polygon, RoundRect, Chords};
    constexpr Nm limit = 1000;
    for (auto [angle, axis] : rotations) {
        for (Kind left : kinds) {
            for (Kind right : kinds) {
                for (int delta : {-1, 0, 1}) {
                    CAPTURE(angle, left, right, delta);
                    const auto a = place(left, axis, false, 0);
                    auto b = place(right, {-axis.y, axis.x}, true, limit + delta);
                    REQUIRE(relation(a, b, limit) == delta);
                    check_pair(a, b);
                    // Displace the support points so a sloping edge or a curved
                    // corner can set the gap. Now the x separation alone is insufficient.
                    for (auto& solid : b)
                        for (auto& p : solid.core) p.y += 37;
                    check_pair(a, b);
                }
            }
        }
    }
}

TEST_CASE("Clearance reference rejects an inclusive geometry comparison", "[clearance_oracle]") {
    const auto a = place(Circle, {1000, 0}, false, 0);
    int mismatches = 0;
    for (int delta : {-1, 0, 1}) {
        const auto b = place(RoundRect, {707, 707}, true, 1000 + delta);
        const bool mutant = minimum_gap(shapes(a, 0), shapes(b, 0)) <= 1.0;
        if (mutant != (relation(a, b, 1000) < 0)) {
            REQUIRE(delta == 0);
            ++mismatches;
        }
    }
    REQUIRE(mismatches == 1);
}

TEST_CASE("Rotated segments retain intersections and finite projections", "[clearance_oracle]") {
    for (auto [angle, axis] : rotations) {
        const Point u = axis, v{-u.y, u.x};
        const Edge line{{-u.x, -u.y}, u};
        for (int delta : {-1, 0, 1}) {
            // Move a perpendicular segment across the line in 1 nm steps.
            const Point step = v.y > 700 ? Point{0, delta} : Point{-delta, 0};
            const Edge probe{step, v};
            const Point p{v.x + step.x, v.y + step.y};
            const auto height = distance2(p, line);
            for (double scale : {1.0, 0x1p600}) {
                CAPTURE(angle, delta, scale);
                const auto xy = [scale](Point q) { return kr::Vec2{um(q.x) * scale, um(q.y) * scale}; };
                for (int order = 0; order < 8; ++order) {
                    CAPTURE(order);
                    auto a = xy(line.a), b = xy(line.b), c = xy(probe.a), d = xy(probe.b);
                    if (order & 1) std::swap(a, b);
                    if (order & 2) std::swap(c, d);
                    if (order & 4) {
                        std::swap(a, c);
                        std::swap(b, d);
                    }
                    REQUIRE(kr::segments_intersect(a, b, c, d) == meet(line, probe));
                }
                // Restore nm before squaring. At the second scale a naive dot product overflows.
                const double distance = kr::dist_point_segment(xy(p), xy(line.a), xy(line.b)) / scale * 1000;
                REQUIRE(std::isfinite(distance));
                const double expected2 = static_cast<double>(height.numerator) / static_cast<double>(height.denominator);
                CHECK(std::abs(distance * distance - expected2) < 1e-8);
                if (scale == 1.0) {
                    const auto disk = kr::Shape::circle(xy(p), 0.25);
                    CHECK(kr::segment_closer_than(xy(line.a), xy(line.b), disk, 0.75) == (height.compare(1000) < 0));
                }
            }
        }
    }
}

namespace simd = kr::grid_router::exact_simd;

// Only equality should reach this fallback. Use production geometry here so the
// answer from a kernel never comes from the reference that checks it.
struct Boundary {
    kr::Vec2 end;
    kr::Vec2 start;
    std::uint32_t lane;
    int calls = 0;

    static bool resolve(void* ctx, std::size_t bucket, std::uint32_t index) {
        auto& b = *static_cast<Boundary*>(ctx);
        REQUIRE(bucket == 0);
        REQUIRE(index == b.lane);
        ++b.calls;
        return kr::dist_segment_segment({0, 0}, b.end, b.start + kr::Vec2{1, 1}, b.start) <= 1000;
    }
};

TEST_CASE("Exact copper checks the effective threshold to one nm", "[clearance_oracle][exact_simd]") {
    // One grid cell is 1 nm. The tight integer bounds leave only exact equality undecided.
    constexpr Nm r = 1000, r2 = r * r;
    const auto vertex = simd::make_def_vertex_query(1, true, nullptr, 0, 0, true, r2, r2, 2 * r2, 2 * r2);
    const auto segment = simd::make_def_segment_query(1, true, nullptr, 0, 0, 1, 1, true, r2, r2, 2 * r2, 2 * r2);
    const auto track = simd::make_track_box_query(1, true, nullptr, 0, 0, 0, 0, 0, 0, true, r2);
    const auto via = simd::make_via_box_query(1, true, nullptr, 0, 0, 0, 0, 0, 0, true, r2);
    REQUIRE(vertex.fast32);
    REQUIRE(segment.fast32);
    REQUIRE(simd::exact_copper_ops_for(simd::SimdLevel::Scalar) != nullptr);
    for (auto level : {simd::SimdLevel::Scalar, simd::SimdLevel::Avx2, simd::SimdLevel::Avx512}) {
        const auto* ops = simd::exact_copper_ops_for(level);
        if (!ops) continue;
        CAPTURE(simd::simd_level_name(level));
        for (std::uint32_t lane : {0u, 15u, 32u}) {
            for (int delta : {-1, 0, 1}) {
                for (int step : {0, 1}) {
                    CAPTURE(lane, delta, step);
                    const int x = 1000 + delta + step;
                    const Solid query{{{0, 0}, {step, step}}, 0};
                    const Solid stroke{{{x, step}, {x + 1, step + 1}}, 0};
                    const int expected = compare(query, stroke, r);
                    REQUIRE(expected == delta);

                    // A full vector and a scalar tail. All other entries miss.
                    simd::ExactDefBucket def;
                    simd::ExactWideBucket wide;
                    simd::ExactViaBucket vias;
                    for (std::uint32_t i = 0; i < 33; ++i) {
                        const int pos = i == lane ? x : 3000;
                        // Put the nearest point last to exercise the projection path.
                        def.push_back(1, pos + 1, step + 1, -1, -1, 2);
                        wide.push_back(1, pos, step, 1, 1, 2, 0, 0);
                        vias.push_back(1, pos, step, 0, 0, 0, 0, 0);
                    }
                    const double y = step;
                    Boundary fb{{y, y}, {static_cast<double>(x), y}, lane};
                    const bool hit = step ? ops->scan_def_segment_bucket(def, segment, Boundary::resolve, &fb)
                                          : ops->scan_def_vertex_bucket(def, vertex, Boundary::resolve, &fb);
                    CHECK(hit == (expected <= 0));
                    CHECK(fb.calls == (expected == 0 ? 1 : 0));
                    if (step) continue;

                    // At y=0 the nearest box point is also the nearest stroke and via point.
                    const auto on_box = +[](void* ctx, std::size_t bucket, std::uint32_t index, Nm d2) {
                        const auto& b = *static_cast<Boundary*>(ctx);
                        REQUIRE(bucket == 0);
                        REQUIRE(index == b.lane);
                        CHECK(d2 == static_cast<Nm>(b.start.x * b.start.x));
                        return true;
                    };
                    CHECK(ops->scan_wide_bucket(wide, track, on_box, &fb) == (expected <= 0));
                    CHECK(ops->scan_via_bucket(vias, via, on_box, &fb) == (expected <= 0));
                }
            }
        }
    }
}

}  // namespace
