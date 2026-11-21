// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/geometry.hpp"

#include <algorithm>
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

TEST_CASE("segments_intersect: never an intersection between segments whose boxes are apart", "[geometry]") {
    // A fixed pseudo-random walk over grid-like and arbitrary segments, with ends nudged on to
    // and just off the other segment's line: an intersection needs boxes within the tolerance,
    // and then the distance is 0. (Not asserted: that the answer is the same for every order of
    // the arguments. At the edge of orient's tolerance it is not, since the tolerance is scaled
    // from the first point given; this walk meets such a pair. The order-dependent answers are
    // counted below so that a change to them is seen.)
    uint64_t s = 0x9e3779b97f4a7c15ull;
    auto next = [&s]() {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return s;
    };
    auto unit = [&]() { return static_cast<double>(next() >> 11) / 9007199254740992.0; };  // [0, 1)
    const double eps[] = {0.0, 1e-13, 9e-10, 1e-9, 1.1e-9, 1e-6};
    int hits = 0, misses = 0, order_dependent = 0;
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
        if (segments_intersect(b, a, c, d) != r || segments_intersect(a, b, d, c) != r || segments_intersect(c, d, a, b) != r)
            ++order_dependent;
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
    INFO("pairs whose answer depends on the order of the arguments: " << order_dependent);
    CHECK(order_dependent < 200);  // under one in a thousand, all at the tolerance's edge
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
