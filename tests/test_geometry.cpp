// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/geometry.hpp"

#include <algorithm>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <limits>

using namespace kr;
using Catch::Approx;

TEST_CASE("rotate is exact for right angles and correct otherwise", "[geometry]") {
    Vec2 p{2, 1};
    CHECK(rotate(p, 0).x == 2);
    CHECK(rotate(p, 90).x == -1);
    CHECK(rotate(p, 90).y == 2);
    CHECK(rotate(p, 180).x == -2);
    CHECK(rotate(p, 270).y == -2);
    CHECK(rotate(p, -90).x == 1);
    CHECK(rotate(p, 450).x == -1);
    Vec2 r = rotate({1, 0}, 45);
    CHECK(r.x == Approx(std::sqrt(0.5)));
    CHECK(r.y == Approx(std::sqrt(0.5)));
}

TEST_CASE("Transform mirrors before rotating and translating", "[geometry]") {
    Transform t;
    t.offset = {10, 20};
    t.rot_deg = 90;
    t.mirror_x = true;
    Vec2 p = t.apply(Vec2{1, 0});  // mirror -> (-1,0); rot90 -> (0,-1); +offset
    CHECK(p.x == Approx(10));
    CHECK(p.y == Approx(19));
    Shape s = t.apply(Shape::rect(0, 0, 2, 1));
    REQUIRE(s.pts.size() == 4);
    Box b = s.bbox();
    CHECK(b.x0 == Approx(9));
    CHECK(b.x1 == Approx(10));
    CHECK(b.y0 == Approx(18));
    CHECK(b.y1 == Approx(20));
}

TEST_CASE("box operations", "[geometry]") {
    Box b;
    CHECK(b.empty());
    b.add(Vec2{1, 2});
    b.add(Vec2{3, -1});
    CHECK_FALSE(b.empty());
    CHECK(b.contains({2, 0}));
    CHECK_FALSE(b.contains({4, 0}));
    Box c = b.inflated(1);
    CHECK(c.x0 == 0);
    Box d;
    d.add(Box{});  // adding an empty box is a no-op
    CHECK(d.empty());
    d.add(c);
    CHECK(d.x1 == 4);
}

TEST_CASE("point and segment distances", "[geometry]") {
    CHECK(dist_point_segment({0, 1}, {-1, 0}, {1, 0}) == Approx(1));
    CHECK(dist_point_segment({3, 0}, {-1, 0}, {1, 0}) == Approx(2));
    CHECK(dist_point_segment({3, 4}, {0, 0}, {0, 0}) == Approx(5));
    CHECK(segments_intersect({0, 0}, {2, 2}, {0, 2}, {2, 0}));
    CHECK(segments_intersect({0, 0}, {2, 0}, {1, 0}, {3, 0}));   // collinear overlap
    CHECK(segments_intersect({0, 0}, {1, 0}, {1, 0}, {1, 1}));   // touching end
    CHECK(segments_intersect({0, 0}, {2, 0}, {1, -1}, {1, 0}));  // T touch
    CHECK(segments_intersect({1, 0}, {1, 1}, {0, 0}, {2, 0}));   // T touch, other order
    CHECK(segments_intersect({0, 0}, {2, 0}, {2, 0}, {2, 3}));
    CHECK_FALSE(segments_intersect({0, 0}, {1, 0}, {0, 1}, {1, 1}));
    CHECK(dist_segment_segment({0, 0}, {1, 0}, {0, 2}, {1, 2}) == Approx(2));
    CHECK(dist_segment_segment({0, 0}, {2, 2}, {0, 2}, {2, 0}) == 0);
}

TEST_CASE("polygon containment", "[geometry]") {
    std::vector<Vec2> sq{{0, 0}, {2, 0}, {2, 2}, {0, 2}};
    CHECK(point_in_polygon({1, 1}, sq));
    CHECK_FALSE(point_in_polygon({3, 1}, sq));
    CHECK_FALSE(point_in_polygon({-1, 1}, sq));  // Even number of right-ray crossings stays outside.
    CHECK(dist_point_polyline_closed({1, 3}, sq) == Approx(1));
}

TEST_CASE("shape distances for every shape kind", "[geometry]") {
    Shape c = Shape::circle({0, 0}, 1);
    Shape k = Shape::capsule({0, 0}, {4, 0}, 1);
    Shape r = Shape::rect(0, 0, 2, 2);
    CHECK(dist_point_shape({3, 0}, c) == Approx(2));
    CHECK(dist_point_shape({0.5, 0}, c) == 0);
    CHECK(point_in_shape({2, 0.5}, k));
    CHECK(dist_point_shape({2, 3}, k) == Approx(2));
    CHECK(dist_point_shape({1, 1}, r) == 0);
    CHECK(dist_point_shape({1, 4}, r) == Approx(2));
    Shape line = Shape::polygon({{0, 0}, {1, 0}});  // degenerate polygon
    CHECK(dist_point_shape({0.5, 1}, line) == Approx(1));
    Shape empty = Shape::polygon({});
    CHECK(dist_point_shape({0, 0}, empty) > 1e299);
    CHECK(dist_segment_shape({0, 0}, {1, 1}, empty) > 1e299);

    CHECK(dist_segment_shape({-5, 3}, {5, 3}, c) == Approx(2));
    CHECK(dist_segment_shape({-5, 3}, {5, 3}, k) == Approx(2));
    CHECK(dist_segment_shape({1, 1}, {1, 1.5}, r) == 0);            // endpoint inside
    CHECK(dist_segment_shape({-1, 1}, {3, 1}, r) == 0);             // crossing
    CHECK(dist_segment_shape({-1, 5}, {3, 5}, r) == Approx(3));

    CHECK(dist_shape_shape(c, Shape::circle({5, 0}, 1)) == Approx(3));
    CHECK(dist_shape_shape(k, Shape::circle({2, 4}, 1)) == Approx(2));
    CHECK(dist_shape_shape(r, Shape::rect(5, 0, 6, 1)) == Approx(3));
    CHECK(dist_shape_shape(r, Shape::rect(1, 1, 3, 3)) == 0);
    CHECK(dist_shape_shape(r, c) == 0);
    CHECK(dist_shape_shape(r, Shape::circle({5, 1}, 1)) == Approx(2));
    CHECK(dist_shape_shape(empty, r) > 1e299);
    CHECK(c.bbox().x0 == -1);
    CHECK(k.bbox().x1 == 5);
    CHECK(Shape::rect(2, 2, 0, 0).bbox().x0 == 0);  // normalised corners
}

TEST_CASE("norm is the correctly rounded square root of the sum of squares", "[geometry]") {
    CHECK(norm({3, 4}) == 5.0);
    CHECK(norm({-300, 400}) == 500.0);
    CHECK(norm({0, 0}) == 0.0);
    CHECK(norm({0, -7.5}) == 7.5);
    // The same operations as the grid router's own length, so the two agree to the last bit.
    const double x = 71.4286 * 13, y = 71.4286 * 29;
    CHECK(norm({x, y}) == std::sqrt(x * x + y * y));
}

TEST_CASE("norm does not overflow or underflow where the sum of squares would", "[geometry]") {
    // Coordinates a DSN can hold whose squares are not finite: the length still is.
    CHECK(norm({1e155, 0}) == 1e155);
    CHECK(norm({0, -1e200}) == 1e200);
    CHECK(norm({3e200, 4e200}) == Catch::Approx(5e200).epsilon(1e-15));
    CHECK(std::isfinite(norm({1e154, 1e154})));
    // And ones whose squares vanish.
    CHECK(norm({1e-200, 0}) == 1e-200);
    CHECK(norm({3e-170, 4e-170}) == Catch::Approx(5e-170).epsilon(1e-15));
    CHECK(norm({0, 0}) == 0.0);
    // Infinities and NaN keep std::hypot's meaning.
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(norm({inf, 1}) == inf);
    CHECK(norm({-inf, std::nan("")}) == inf);
    CHECK(std::isnan(norm({std::nan(""), 1})));
    // Each side of the switch between the two ways agrees with the other to rounding. On an axis
    // the switch is at 1e140 and 1e-140; on a diagonal, where the sum of squares is twice as
    // large, between 0.70 and 0.72 of those.
    for (double v : {0.9e140, 1.1e140, 0.9e-140, 1.1e-140}) {
        CAPTURE(v);
        CHECK(norm({v, 0}) == v);
        CHECK(norm({v, 0}) == std::hypot(v, 0.0));
    }
    for (double v : {0.70e140, 0.72e140, 0.70e-140, 0.72e-140}) {
        CAPTURE(v);
        CHECK(norm({v, v}) == Catch::Approx(std::hypot(v, v)).epsilon(1e-15));
        CHECK(norm({v, -v}) == Catch::Approx(v * std::sqrt(2.0)).epsilon(1e-15));
    }
    // The pairs do straddle it.
    CHECK(2 * 0.70e140 * 0.70e140 < 1e280);
    CHECK(2 * 0.72e140 * 0.72e140 > 1e280);
    CHECK(2 * 0.70e-140 * 0.70e-140 < 1e-280);
    CHECK(2 * 0.72e-140 * 0.72e-140 > 1e-280);
}

// segments_intersect rejects two segments whose bounding boxes are more than 1e-9 apart before
// it looks at orientations (pull request #56). That is not the same function as before: these
// cases pin what it now answers, and the one answer that changed.
TEST_CASE("segments_intersect: touching within the tolerance, disjoint beyond it", "[geometry]") {
    // An end 0.5e-9 short of the other segment still touches (on_segment's tolerance is 1e-9),
    // in x and in y, in either argument order.
    CHECK(segments_intersect({0, 0}, {1, 0}, {1 + 5e-10, 0}, {2, 0}));
    CHECK(segments_intersect({1 + 5e-10, 0}, {2, 0}, {0, 0}, {1, 0}));
    CHECK(segments_intersect({0, 0}, {0, 1}, {0, 1 + 5e-10}, {0, 2}));
    // A T whose stem stops a hair above the bar does not touch: the tolerance is for a point
    // that is on the other segment's line, and this one is not.
    CHECK_FALSE(segments_intersect({0, 0}, {2, 0}, {1, 5e-10}, {1, 1}));
    // 2e-9 apart is apart, collinear or not.
    CHECK_FALSE(segments_intersect({0, 0}, {1, 0}, {1 + 2e-9, 0}, {2, 0}));
    CHECK_FALSE(segments_intersect({0, 0}, {0, 1}, {0, 1 + 2e-9}, {0, 2}));
    CHECK_FALSE(segments_intersect({0, 0}, {2, 0}, {1, 2e-9}, {1, 1}));
    CHECK_FALSE(segments_intersect({0, 0}, {1, 1}, {2, 2}, {3, 3}));
    // Boxes that overlap do not decide it: these cross each other's boxes and do not meet.
    CHECK_FALSE(segments_intersect({0, 0}, {4, 4}, {3, 0}, {4, 1}));
    CHECK_FALSE(segments_intersect({0, 0}, {10, 1}, {0, 1}, {10, 2}));
    // A point is a segment of no length.
    CHECK(segments_intersect({1, 1}, {1, 1}, {0, 0}, {2, 2}));
    CHECK_FALSE(segments_intersect({1, 1}, {1, 1}, {0, 2}, {2, 4}));
}

TEST_CASE("segments_intersect: two segments on one line, far apart, do not intersect", "[geometry]") {
    // Before #56 this pair was reported as intersecting, and so as zero apart: the four
    // orientation tests come out as a mix of "on the line" and "off it" at the edge of orient's
    // tolerance, which the crossing rule read as a crossing. Their nearer ends are 38 mm apart (in um).
    const Vec2 a{99837.049992776068, 187406.59141839913}, b{261393.64550612972, -124627.56389030782};
    const Vec2 c{278964.29900247289, -158563.9315432813}, d{359742.59675914969, -314581.00919763476};
    CHECK_FALSE(segments_intersect(a, b, c, d));
    CHECK_FALSE(segments_intersect(c, d, a, b));
    CHECK_FALSE(segments_intersect(b, a, d, c));
    // The distance is the gap between the nearer ends, not 0.
    const double gap = norm(c - b);
    CHECK(gap > 38000);
    CHECK(dist_segment_segment(a, b, c, d) == Approx(gap).epsilon(1e-9));
    CHECK(dist_segment_shape(a, b, Shape::capsule(c, d, 100.0)) == Approx(gap - 100.0).epsilon(1e-9));
}

TEST_CASE("Extreme parallel and crossing segments keep their gaps in all eight orders", "[geometry]") {
    auto check = [](Vec2 a, Vec2 b, Vec2 c, Vec2 d, double gap) {
        for (int order = 0; order < 8; ++order) {
            CAPTURE(order, gap);
            Vec2 p = a, q = b, r = c, s = d;
            if (order & 1) std::swap(p, q);
            if (order & 2) std::swap(r, s);
            if (order & 4) {
                std::swap(p, r);
                std::swap(q, s);
            }
            std::fenv_t saved;
            REQUIRE(std::feholdexcept(&saved) == 0);
            const bool hit = segments_intersect(p, q, r, s);
            const double distance = dist_segment_segment(p, q, r, s);
            const int exceptions = std::fetestexcept(FE_INVALID | FE_OVERFLOW);
            REQUIRE(std::fesetenv(&saved) == 0);
            CHECK(exceptions == 0);
            CHECK(hit == (gap == 0));
            CHECK(distance == Approx(gap).epsilon(1e-13));
        }
    };
    for (double h : {1e6, 1e150, 0x1p500, 1e155, 1e308, std::numeric_limits<double>::max()}) {
        CAPTURE(h);
        // The lines 2y - x = 0 and 2y - x = h have a common projection.
        // At the two largest scales, even the difference between the x coordinates overflows.
        check({-h, -h / 2}, {h, h / 2}, {-h, 0}, {h, h}, h / std::sqrt(5.0));
        check({-h, -h / 2}, {h, h / 2}, {-h, h / 2}, {h, -h / 2}, 0);
    }
    // Only the products overflow here. The original differences are finite.
    constexpr double h = 1e308;
    check({0, 0}, {h, h}, {0, h / 2}, {h, 1.5 * h}, h / std::sqrt(8.0));
}

TEST_CASE("dist_point_segment keeps the projection finite at extreme coordinates", "[geometry]") {
    for (double x : {1e155, 1e308}) {
        CAPTURE(x);
        const Vec2 a{-x, 0}, b{x, 0};
        CHECK(dist_point_segment({0, x}, a, b) == x);
        CHECK(dist_point_segment({0, 3}, b, a) == 3);
        CHECK(dist_point_segment({x, 0}, a, {0, 0}) == x);
        CHECK(dist_point_segment({0, 0}, b, b) == x);
        CHECK(dist_point_segment({0, 0}, {-x, -x}, {x, x}) == 0);
    }
    // The numerator alone can overflow for a distant point and a shorter segment.
    CHECK(dist_point_segment({1e155, -1e155}, {0, 0}, {5e153, 5e153}) == Approx(std::sqrt(2.0) * 1e155));
}

TEST_CASE("A large common coordinate preserves the distance to a short segment", "[geometry]") {
    constexpr double offset = 1e308;
    constexpr double length = 1e-5;
    const Vec2 a{offset, 0}, b{offset, length}, p{offset, length / 4};
    CHECK(dist_point_segment(p, a, b) == 0);
    CHECK(dist_point_segment(p, b, a) == 0);
    CHECK(dist_point_segment(b, a, b) == 0);
    CHECK(dist_point_segment({offset, 2 * length}, a, b) == Approx(length));
    CHECK(dist_point_segment({length / 4, -offset}, {length, -offset}, {0, -offset}) == 0);
}

TEST_CASE("A long diagonal preserves distances near its small endpoint in either order", "[geometry]") {
    for (double x : {1e155, 1e308}) {
        Vec2 a{x, x}, b{3, 3};
        for (int order : {0, 1}) {
            CAPTURE(x, order);
            CHECK(dist_point_segment({3, 3}, a, b) == 0);
            CHECK(dist_point_segment({0, 0}, a, b) == Approx(std::sqrt(18.0)));
            CHECK(dist_point_segment({4, 3}, a, b) == Approx(std::sqrt(0.5)));
            std::swap(a, b);
        }
    }
}

TEST_CASE("Extreme diagonals retain the perpendicular gap inside the segment", "[geometry]") {
    auto check = [](Vec2 p, Vec2 a, Vec2 b, double gap) {
        CHECK(dist_point_segment(p, a, b) == Approx(gap));
        CHECK(dist_point_segment(p, b, a) == Approx(gap));
    };
    for (double h : {1e17, std::nextafter(1e140, 0.0), 1e140, 1e150, 1e155, 1e308}) {
        CAPTURE(h);
        check({3, 3}, {-h, -h}, {h, h}, 0);
        check({4, 3}, {-h, -h}, {h, h}, std::sqrt(0.5));
        // The line x + 2y = 0 crosses the origin at 8/9 of the span.
        check({2, -1}, {-h, h / 2}, {h / 8, -h / 16}, 0);
        check({4, 3}, {-h, h / 2}, {h / 8, -h / 16}, 10 / std::sqrt(5.0));

        // All three points can also be close to one large offset.
        const double u = std::nextafter(h, std::numeric_limits<double>::infinity()) - h;
        check({h + u, h + u}, {h, h}, {h + 4 * u, h + 2 * u}, u / std::sqrt(5.0));
    }
}

TEST_CASE("The clearance check keeps small gaps on long diagonals", "[geometry]") {
    const Shape on = Shape::circle({3, 3}, 1);
    const Shape off = Shape::circle({3, -3}, 1);
    for (double h : {1e17, std::nextafter(1e140, 0.0), 1e140, 1e150, 1e155, 1e308}) {
        Vec2 a{-h, -h}, b{h, h};
        for (int order : {0, 1}) {
            CAPTURE(h, order);
            CHECK(dist_segment_shape(a, b, on) == 0);
            CHECK(segment_closer_than(a, b, on, 1));
            const double gap = dist_segment_shape(a, b, off);
            CHECK(gap == Approx(std::sqrt(18.0) - 1));
            CHECK_FALSE(segment_closer_than(a, b, off, gap));
            CHECK(segment_closer_than(a, b, off, gap + kZeroGap));
            std::swap(a, b);
        }
    }
}

TEST_CASE("point_in_shape includes the exact boundary and excludes a positive gap", "[geometry]") {
    for (const Shape& s : {Shape::circle({0, 0}, 1), Shape::capsule({-1, 0}, {0, 0}, 1),
                           Shape::rect(-1, -1, 1, 1)}) {
        CHECK(point_in_shape({1, 0}, s));
        CHECK_FALSE(point_in_shape({1 + kZeroGap / 2, 0}, s));
    }
}

TEST_CASE("segments_intersect agrees in all eight orders and rejects disjoint boxes", "[geometry]") {
    // A fixed pseudo-random walk over grid-like and arbitrary segments, with ends nudged on to
    // and just off the other segment's line: an intersection needs boxes within the tolerance,
    // and then the distance is 0. The walk includes a pair at the limit of the orientation tolerance.
    uint64_t s = 0x9e3779b97f4a7c15ull;
    auto next = [&s]() {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return s;
    };
    auto unit = [&]() { return static_cast<double>(next() >> 11) / 9007199254740992.0; };  // [0, 1)
    const double eps[] = {0.0, 1e-13, 9e-10, 1e-9, 1.1e-9, 1e-6};
    int hits = 0, misses = 0;
    for (int k = 0; k < 200000; ++k) {
        const double scale = (k % 3 == 0) ? 1.0 : (k % 3 == 1 ? 100.0 : 3e5);
        auto pt = [&]() {
            if (k & 1) return Vec2{std::floor(unit() * 41 - 20) * scale / 20, std::floor(unit() * 41 - 20) * scale / 20};
            return Vec2{(unit() * 2 - 1) * scale, (unit() * 2 - 1) * scale};
        };
        Vec2 a = pt(), b = pt(), c = pt(), d = pt();
        if (k % 4 >= 2) {  // c on the line through a and b, inside or beyond its ends, nudged
            const double t = unit() * 4 - 1.5, e = eps[next() % 6] * ((next() & 1) ? 1 : -1);
            c = {a.x + t * (b.x - a.x) + e, a.y + t * (b.y - a.y) - e};
        }
        const bool r = segments_intersect(a, b, c, d);
        CAPTURE(k);
        REQUIRE(segments_intersect(b, a, c, d) == r);
        REQUIRE(segments_intersect(a, b, d, c) == r);
        REQUIRE(segments_intersect(b, a, d, c) == r);
        REQUIRE(segments_intersect(c, d, a, b) == r);
        REQUIRE(segments_intersect(c, d, b, a) == r);
        REQUIRE(segments_intersect(d, c, a, b) == r);
        REQUIRE(segments_intersect(d, c, b, a) == r);
        if (r) {
            ++hits;
            const double gx = std::max({std::min(c.x, d.x) - std::max(a.x, b.x), std::min(a.x, b.x) - std::max(c.x, d.x), 0.0});
            const double gy = std::max({std::min(c.y, d.y) - std::max(a.y, b.y), std::min(a.y, b.y) - std::max(c.y, d.y), 0.0});
            // 1e-9, and the rounding of a coordinate of 3e5 (about 6e-11) on top of it
            REQUIRE(gx <= 1.2e-9);
            REQUIRE(gy <= 1.2e-9);
            REQUIRE(dist_segment_segment(a, b, c, d) == 0.0);
        } else {
            ++misses;
        }
    }
    CHECK(hits > 1000);    // the walk reaches both answers
    CHECK(misses > 1000);
    // Overlapping AABBs where one line straddles the other segment, but the segments do not cross.
    CHECK_FALSE(segments_intersect({0, 0}, {10, 10}, {1, 9}, {4, 6}));
    CHECK_FALSE(segments_intersect({1, 9}, {4, 6}, {0, 0}, {10, 10}));
}

TEST_CASE("a shape at an absurd coordinate is still found by the distance functions", "[geometry]") {
    // The squared distance to the centre overflows; the circle covers the point all the same.
    Shape huge = Shape::circle({1e155, 0}, 2e155);
    CHECK(dist_point_shape({5000, 5000}, huge) == 0.0);
    CHECK(dist_segment_shape({5000, 5000}, {6000, 5000}, huge) == 0.0);
    Shape away = Shape::circle({1e155, 0}, 1000);
    CHECK(std::isfinite(dist_point_shape({5000, 5000}, away)));
    CHECK(dist_point_shape({5000, 5000}, away) > 9e154);
}

TEST_CASE("segment_closer_than agrees with dist_segment_shape across kinds and boundary band", "[geometry]") {
    const Shape circle = Shape::circle({0, 0}, 1.0);
    const Shape capsule = Shape::capsule({0, 0}, {4, 0}, 1.0);
    const Shape rect = Shape::rect(0, 0, 2, 2);
    const Shape empty = Shape::polygon({});
    const Shape huge = Shape::circle({1e155, 0}, 2e155);
    const Shape away = Shape::circle({1e155, 0}, 1000);

    // Non-positive limit is always false.
    CHECK_FALSE(segment_closer_than({0, 0}, {1, 0}, circle, 0.0));
    CHECK_FALSE(segment_closer_than({0, 0}, {1, 0}, circle, -1.0));
    CHECK_FALSE(segment_closer_than({0, 0}, {1, 0}, empty, 10.0));

    // Circle: far, near, degenerate segment, and exact 1e-12 boundary band.
    CHECK_FALSE(segment_closer_than({-5, 3}, {5, 3}, circle, 1.5));
    CHECK(segment_closer_than({-5, 3}, {5, 3}, circle, 2.5));
    CHECK(segment_closer_than({0, 3}, {0, 3}, circle, 2.5));
    CHECK_FALSE(segment_closer_than({-5, 3}, {5, 3}, circle, 2.0));
    CHECK(segment_closer_than({-5, 3}, {5, 3}, circle, 2.0 + 1e-13));
    CHECK_FALSE(segment_closer_than({-5, 3}, {5, 3}, circle, 2.0 - 1e-13));

    // Capsule: intersecting, close, far, and boundary band.
    CHECK(segment_closer_than({2, -1}, {2, 1}, capsule, 0.01));
    CHECK(segment_closer_than({-5, 3}, {5, 3}, capsule, 2.0 + 1e-13));
    CHECK_FALSE(segment_closer_than({-5, 3}, {5, 3}, capsule, 2.0 - 1e-13));

    // Polygon: endpoint inside, crossing edge, close edge, far edge, boundary band.
    CHECK(segment_closer_than({1, 1}, {1, 1.5}, rect, 0.01));
    CHECK(segment_closer_than({-1, 1}, {3, 1}, rect, 0.01));
    CHECK(segment_closer_than({-1, 5}, {3, 5}, rect, 3.0 + 1e-13));
    CHECK_FALSE(segment_closer_than({-1, 5}, {3, 5}, rect, 3.0 - 1e-13));

    // Extreme coordinates fall back to exact distance cleanly.
    CHECK(segment_closer_than({5000, 5000}, {6000, 5000}, huge, 1.0));
    CHECK_FALSE(segment_closer_than({5000, 5000}, {6000, 5000}, away, 1.0));
}

TEST_CASE("segment_closer_than is dist_segment_shape < limit on a walk of random shapes", "[geometry]") {
    // 20,000 fixed pseudo-random segments against circles, capsules and rectangles at three
    // scales, grid-aligned and not, some of no length. For each, limits at the true distance,
    // one rounding step either side of it, inside and outside the 1e-12 band the squared test
    // falls back in, and far from it: the two must agree every time.
    uint64_t s = 0x2545f4914f6cdd1dull;
    auto next = [&s]() {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return s;
    };
    auto unit = [&]() { return static_cast<double>(next() >> 11) / 9007199254740992.0; };
    int in_band = 0, closer = 0, not_closer = 0;
    for (int k = 0; k < 20000; ++k) {
        const double scale = (k % 3 == 0) ? 1.0 : (k % 3 == 1 ? 100.0 : 3e5);
        auto pt = [&]() {
            if (k & 1) return Vec2{std::floor(unit() * 81 - 40) * scale / 40, std::floor(unit() * 81 - 40) * scale / 40};
            return Vec2{(unit() * 2 - 1) * scale, (unit() * 2 - 1) * scale};
        };
        const Vec2 a = pt(), b = (k % 7 == 0) ? a : pt();
        Shape sh;
        if (k % 3 == 0) {
            sh = Shape::circle(pt(), unit() * scale / 10);
        } else if (k % 3 == 1) {
            const Vec2 p0 = pt(), p1 = pt();
            sh = Shape::capsule(p0, p1, unit() * scale / 10);
        } else {
            const Vec2 c = pt();
            sh = Shape::rect(c.x, c.y, c.x + (unit() + 0.1) * scale / 10, c.y + (unit() + 0.1) * scale / 10);
        }
        const double d = dist_segment_shape(a, b, sh);
        const double limits[] = {d, std::nextafter(d, 0.0), std::nextafter(d, 1e300), d * (1 - 1e-13), d * (1 + 1e-13),
                                 d * (1 - 1e-11), d * (1 + 1e-11), d * 0.5, d * 2 + 1e-9, unit() * scale};
        for (double limit : limits) {
            const bool want = d < limit;
            if (segment_closer_than(a, b, sh, limit) != want) {
                INFO("case " << k << " d " << d << " limit " << limit);
                REQUIRE(segment_closer_than(a, b, sh, limit) == want);
            }
            in_band += (d > 0 && std::fabs(limit - d) <= 1e-12 * d) ? 1 : 0;
            (want ? closer : not_closer) += 1;
        }
    }
    CHECK(in_band > 20000);   // the walk spends time where the two could part
    CHECK(closer > 20000);
    CHECK(not_closer > 20000);
}

TEST_CASE("punctured shapes: point, segment, shape distances and transforms respect holes", "[geometry][keepout]") {
    // Rectangular frame [0,10000]x[0,10000] with interior window [2000,8000]x[2000,8000].
    Shape frame = Shape::rect(0, 0, 10000, 10000);
    frame.holes.push_back(Shape::rect(2000, 2000, 8000, 8000));

    // Point distances: rim, boundary, inside hole, outside outer.
    CHECK(point_in_shape({1000, 5000}, frame));
    CHECK(dist_point_shape({1000, 5000}, frame) == 0.0);
    CHECK(point_in_shape({2000, 5000}, frame));  // on hole rim
    CHECK(dist_point_shape({2000, 5000}, frame) == 0.0);
    CHECK_FALSE(point_in_shape({5000, 5000}, frame));
    CHECK(dist_point_shape({5000, 5000}, frame) == Approx(3000.0));
    CHECK(dist_point_shape({2500, 5000}, frame) == Approx(500.0));
    CHECK_FALSE(point_in_shape({-400, 5000}, frame));
    CHECK(dist_point_shape({-400, 5000}, frame) == Approx(400.0));

    // Segment distances inside hole, crossing rim, outside outer.
    CHECK(dist_segment_shape({3000, 4000}, {7000, 4000}, frame) == Approx(1000.0));
    CHECK(dist_segment_shape({3000, 5000}, {1000, 5000}, frame) == 0.0);  // enters rim
    CHECK(dist_segment_shape({3000, 5000}, {-1000, 5000}, frame) == 0.0);  // crosses rim to outside
    CHECK(dist_segment_shape({-500, 2000}, {-500, 8000}, frame) == Approx(500.0));
    CHECK(segment_closer_than({3000, 4000}, {7000, 4000}, frame, 1000.1));
    CHECK_FALSE(segment_closer_than({3000, 4000}, {7000, 4000}, frame, 1000.0));
    CHECK(segment_closer_than({3000, 5000}, {1000, 5000}, frame, 1.0));
    CHECK_FALSE(segment_closer_than({3000, 5000}, {1000, 5000}, frame, 0.0));

    // Non-convex (notched) window like glasgow_revC: segment with both endpoints inside the
    // window that cuts across the notch into the solid rim has distance 0.
    Shape notched = Shape::rect(0, 0, 10000, 10000);
    notched.holes.push_back(Shape::polygon({
        {1000, 1000}, {4000, 1000}, {4000, 5000}, {6000, 5000},
        {6000, 1000}, {9000, 1000}, {9000, 9000}, {1000, 9000},
    }));
    CHECK_FALSE(point_in_shape({2500, 2500}, notched));
    CHECK_FALSE(point_in_shape({7500, 2500}, notched));
    CHECK(point_in_shape({5000, 2500}, notched));  // inside the solid notch
    CHECK(dist_segment_shape({2500, 2500}, {7500, 2500}, notched) == 0.0);
    CHECK(segment_closer_than({2500, 2500}, {7500, 2500}, notched, 1.0));
    CHECK(dist_segment_shape({2500, 7000}, {7500, 7000}, notched) == Approx(1500.0));
    CHECK(dist_segment_shape({3000, 7000}, {7000, 7000}, notched) == Approx(2000.0));

    // Circle and capsule holes, and hollow circle/capsule outers.
    Shape ring = Shape::circle({5000, 5000}, 4000);
    ring.holes.push_back(Shape::circle({5000, 5000}, 2000));
    CHECK_FALSE(point_in_shape({5000, 5000}, ring));
    CHECK(dist_point_shape({5000, 5000}, ring) == Approx(2000.0));
    CHECK(dist_point_shape({6500, 5000}, ring) == Approx(500.0));
    CHECK(point_in_shape({8000, 5000}, ring));
    CHECK(dist_segment_shape({4500, 5000}, {6000, 5000}, ring) == Approx(1000.0));
    CHECK(dist_segment_shape({4500, 5000}, {7500, 5000}, ring) == 0.0);

    Shape slot_ko = Shape::rect(0, 0, 10000, 10000);
    slot_ko.holes.push_back(Shape::capsule({3000, 5000}, {7000, 5000}, 1500));
    CHECK(dist_point_shape({5000, 5000}, slot_ko) == Approx(1500.0));
    CHECK(dist_segment_shape({3500, 5500}, {6500, 5500}, slot_ko) == Approx(1000.0));
    CHECK(dist_segment_shape({3500, 5500}, {6500, 7000}, slot_ko) == 0.0);

    // Multiple holes in one polygon.
    Shape two_holes = Shape::rect(0, 0, 20000, 10000);
    two_holes.holes.push_back(Shape::rect(2000, 2000, 8000, 8000));
    two_holes.holes.push_back(Shape::rect(12000, 2000, 18000, 8000));
    CHECK(dist_point_shape({5000, 5000}, two_holes) == Approx(3000.0));
    CHECK(dist_point_shape({15000, 5000}, two_holes) == Approx(3000.0));
    CHECK(point_in_shape({10000, 5000}, two_holes));  // bridge between holes
    CHECK(dist_segment_shape({5000, 5000}, {15000, 5000}, two_holes) == 0.0);

    // dist_shape_shape with solid vs punctured in both argument orders.
    const Shape c_in = Shape::circle({5000, 5000}, 500);
    const Shape k_in = Shape::capsule({4000, 5000}, {6000, 5000}, 300);
    const Shape r_in = Shape::rect(4000, 4000, 6000, 6000);
    const Shape r_wrap = Shape::rect(-1000, -1000, 11000, 11000);
    CHECK(dist_shape_shape(c_in, frame) == Approx(2500.0));
    CHECK(dist_shape_shape(frame, c_in) == Approx(2500.0));
    CHECK(dist_shape_shape(k_in, frame) == Approx(1700.0));
    CHECK(dist_shape_shape(frame, k_in) == Approx(1700.0));
    CHECK(dist_shape_shape(r_in, frame) == Approx(2000.0));
    CHECK(dist_shape_shape(frame, r_in) == Approx(2000.0));
    CHECK(dist_shape_shape(r_wrap, frame) == 0.0);
    CHECK(dist_shape_shape(frame, r_wrap) == 0.0);
    CHECK(dist_shape_shape(c_in, ring) == Approx(1500.0));
    CHECK(dist_shape_shape(ring, c_in) == Approx(1500.0));
    CHECK(dist_shape_shape(r_wrap, ring) == 0.0);
    CHECK(dist_shape_shape(ring, r_wrap) == 0.0);

    // Two punctured shapes (disjoint, nested inside hole, overlapping, intersecting annuli).
    Shape small_frame = Shape::rect(4000, 4000, 6000, 6000);
    small_frame.holes.push_back(Shape::rect(4500, 4500, 5500, 5500));
    CHECK(dist_shape_shape(frame, small_frame) == Approx(2000.0));
    CHECK(dist_shape_shape(frame, frame) == 0.0);
    Shape inner_ring = Shape::circle({5000, 5000}, 500);
    inner_ring.holes.push_back(Shape::circle({5000, 5000}, 200));
    CHECK(dist_shape_shape(ring, inner_ring) == Approx(1500.0));
    CHECK(dist_shape_shape(inner_ring, ring) == Approx(1500.0));

    // Review finding 4: intersecting annuli at diagonal (70,70) must report 0 distance.
    Shape ann1 = Shape::circle({0, 0}, 100);
    ann1.holes.push_back(Shape::circle({0, 0}, 95));
    Shape ann2 = Shape::circle({140, 140}, 100);
    ann2.holes.push_back(Shape::circle({140, 140}, 95));
    CHECK(point_in_shape({70, 70}, ann1));
    CHECK(point_in_shape({70, 70}, ann2));
    CHECK(dist_shape_shape(ann1, ann2) == 0.0);
    CHECK(dist_shape_shape(ann2, ann1) == 0.0);
    // Disjoint annuli and tiny annulus contained inside rim.
    Shape ann_far = Shape::circle({300, 0}, 100);
    ann_far.holes.push_back(Shape::circle({300, 0}, 95));
    CHECK(dist_shape_shape(ann1, ann_far) == Approx(100.0));
    Shape ann_tiny = Shape::circle({97.5, 0}, 1.0);
    ann_tiny.holes.push_back(Shape::circle({97.5, 0}, 0.5));
    CHECK(dist_shape_shape(ann1, ann_tiny) == 0.0);
    CHECK(dist_shape_shape(ann_tiny, ann1) == 0.0);

    // Review finding 3: overlapping rectangular windows measure against their union boundary.
    Shape ov_rect = Shape::rect(-5000, -5000, 5000, 5000);
    ov_rect.holes.push_back(Shape::rect(-2000, -1000, 100, 1000));
    ov_rect.holes.push_back(Shape::rect(-100, -1000, 2000, 1000));
    CHECK(dist_point_shape({0, 0}, ov_rect) == Approx(1000.0));
    const Shape via600 = Shape::circle({0, 0}, 300);
    CHECK(dist_shape_shape(via600, ov_rect) == Approx(700.0));
    CHECK(dist_shape_shape(ov_rect, via600) == Approx(700.0));
    CHECK(dist_segment_shape({-1000, 0}, {1000, 0}, ov_rect) == Approx(1000.0));
    CHECK(segment_closer_than({-1000, 0}, {1000, 0}, ov_rect, 1000.1));
    CHECK_FALSE(segment_closer_than({-1000, 0}, {1000, 0}, ov_rect, 999.9));

    // Overlapping circular windows: midpoint (500,0) has distance sqrt(1000^2 - 500^2) to lens cusps.
    Shape ov_circ = Shape::rect(-5000, -5000, 5000, 5000);
    ov_circ.holes.push_back(Shape::circle({0, 0}, 1000));
    ov_circ.holes.push_back(Shape::circle({1000, 0}, 1000));
    CHECK(dist_point_shape({500, 0}, ov_circ) == Approx(std::sqrt(750000.0)));

    // Reconstructing the leftmost point of these coincident arcs rounds inside both disks.
    Shape repeated = Shape::rect(0, 0, 5000, 5000);
    repeated.holes.assign(2, Shape::circle({2300, 2300}, 100.1));
    CHECK(dist_point_shape({2300, 2300}, repeated) == Approx(100.1));
    CHECK(dist_segment_shape({2290, 2300}, {2310, 2300}, repeated) == Approx(90.1));

    // Multi-segment (window (path ...)) capsule chain: segment spanning artificial seam is clear.
    Shape path_ko = Shape::rect(0, 0, 10000, 10000);
    path_ko.holes.push_back(Shape::capsule({2000, 5000}, {5000, 5000}, 1000));
    path_ko.holes.push_back(Shape::capsule({5000, 5000}, {8000, 5000}, 1000));
    CHECK(dist_point_shape({5000, 5000}, path_ko) == Approx(1000.0));
    CHECK(dist_segment_shape({3000, 5000}, {7000, 5000}, path_ko) == Approx(1000.0));
    CHECK(segment_closer_than({3000, 5000}, {7000, 5000}, path_ko, 1000.1));
    CHECK_FALSE(segment_closer_than({3000, 5000}, {7000, 5000}, path_ko, 999.9));
    CHECK(dist_shape_shape(Shape::capsule({3000, 5000}, {7000, 5000}, 100), path_ko) == Approx(900.0));

    // Transform::apply transforms outer and holes together (mirror_x before rotate + offset).
    Transform xf;
    xf.offset = {20000, 10000};
    xf.rot_deg = 90;
    xf.mirror_x = true;
    Shape tf = xf.apply(frame);
    REQUIRE(tf.holes.size() == 1);
    const Vec2 p_inside = xf.apply(Vec2{5000, 5000});
    const Vec2 p_rim = xf.apply(Vec2{1000, 5000});
    CHECK_FALSE(point_in_shape(p_inside, tf));
    CHECK(dist_point_shape(p_inside, tf) == Approx(3000.0));
    CHECK(point_in_shape(p_rim, tf));
}
