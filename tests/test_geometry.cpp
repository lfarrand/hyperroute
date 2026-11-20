// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/geometry.hpp"

#include <cmath>
#include <limits>
#include <random>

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

namespace {

// Both comparisons against the distance they stand for.
void check_comparisons(Vec2 a, Vec2 b, const Shape& s, double limit) {
    const double d = dist_segment_shape(a, b, s);
    CAPTURE(a.x, a.y, b.x, b.y, static_cast<int>(s.kind), s.r, d, limit);
    CHECK(segment_shape_closer(a, b, s, limit) == (d < limit));
    CHECK(segment_shape_clear(a, b, s, limit) == (d >= limit));
}

// A limit on each side of the distance, at it, and one step of the last place either way: the
// places where a comparison by squares could disagree with the comparison of lengths.
void check_around(Vec2 a, Vec2 b, const Shape& s) {
    const double d = dist_segment_shape(a, b, s);
    const double inf = std::numeric_limits<double>::infinity();
    for (double limit : {d, std::nextafter(d, inf), std::nextafter(d, -inf), d * (1 + 1e-12), d * (1 - 1e-12),
                         d * (1 + 3e-9), d * (1 - 3e-9), d * 0.5, d * 2 + 1.0, d + 1e-6, d - 1e-6})
        check_comparisons(a, b, s, limit);
}

}  // namespace

TEST_CASE("segment_shape_closer and _clear equal the distance comparison on random shapes", "[geometry]") {
    std::mt19937 rng(20261120);
    // Coordinates in micrometres, as on a board; grid-like values make exact ties likely.
    std::uniform_real_distribution<double> coord(-50000.0, 50000.0);
    std::uniform_int_distribution<int> grid(-200, 200);
    std::uniform_real_distribution<double> radius(0.0, 800.0);
    std::uniform_int_distribution<int> pick(0, 3), sides(1, 8);
    auto point = [&](bool snapped) { return snapped ? Vec2{grid(rng) * 71.4286, grid(rng) * 71.4286} : Vec2{coord(rng), coord(rng)}; };
    for (int i = 0; i < 20000; ++i) {
        const bool snapped = (i % 2) == 0;
        Vec2 a = point(snapped);
        Vec2 b = pick(rng) == 0 ? a : Vec2{a.x + grid(rng) * 71.4286, a.y + grid(rng) * 71.4286};
        Shape s;
        switch (pick(rng)) {
            case 0: s = Shape::circle(point(snapped), radius(rng)); break;
            case 1: s = Shape::capsule(point(snapped), point(snapped), radius(rng)); break;
            case 2: {
                Vec2 c = point(snapped);
                s = Shape::rect(c.x, c.y, c.x + radius(rng) + 1, c.y + radius(rng) + 1);
                break;
            }
            default: {
                std::vector<Vec2> pts;
                Vec2 c = point(snapped);
                for (int k = sides(rng); k > 0; --k) pts.push_back({c.x + grid(rng) * 20.0, c.y + grid(rng) * 20.0});
                s = Shape::polygon(pts);
            }
        }
        check_around(a, b, s);
        check_comparisons(a, b, s, 150.0 + radius(rng));
    }
}

TEST_CASE("segment_shape_closer and _clear at exact ties and touching copper", "[geometry]") {
    // A 3-4-5 triangle: the distance is exactly 500, and its square exactly 250000.
    Shape dot0 = Shape::circle({300, 400}, 0);
    check_around({0, 0}, {0, 0}, dot0);
    CHECK_FALSE(segment_shape_closer({0, 0}, {0, 0}, dot0, 500.0));
    CHECK(segment_shape_clear({0, 0}, {0, 0}, dot0, 500.0));
    CHECK(segment_shape_closer({0, 0}, {0, 0}, dot0, std::nextafter(500.0, 501.0)));
    // The same with a radius: 500 - 100 = 400.
    Shape disc = Shape::circle({300, 400}, 100);
    CHECK_FALSE(segment_shape_closer({0, 0}, {0, 0}, disc, 400.0));
    CHECK(segment_shape_closer({0, 0}, {0, 0}, disc, std::nextafter(400.0, 401.0)));
    // Crossing, inside and touching: distance 0, closer than any positive limit.
    Shape box = Shape::rect(0, 0, 100, 100);
    check_around({-50, 50}, {150, 50}, box);
    check_around({40, 40}, {60, 60}, box);
    check_around({100, 0}, {200, 0}, box);
    CHECK(segment_shape_closer({40, 40}, {60, 60}, box, 1e-6));
    Shape cap = Shape::capsule({0, 0}, {100, 0}, 25);
    check_around({50, -50}, {50, 50}, cap);
    check_around({0, 30}, {100, 30}, cap);
}

TEST_CASE("segment_shape_closer and _clear fall back where the square cannot decide", "[geometry]") {
    Shape disc = Shape::circle({300, 400}, 100);
    Shape box = Shape::rect(0, 0, 100, 100);
    // Limits that are zero, negative, tiny, huge or not a number.
    for (double limit : {0.0, -1.0, 1e-200, 1e200, std::numeric_limits<double>::infinity(), std::nan("")}) {
        check_comparisons({0, 0}, {10, 0}, disc, limit);
        check_comparisons({-50, 50}, {150, 50}, box, limit);
        check_comparisons({500, 500}, {600, 500}, box, limit);
    }
    // A negative radius, which no reader produces, still gives the distance's own answer.
    Shape odd = Shape::circle({300, 400}, -10);
    check_around({0, 0}, {10, 0}, odd);
    Shape odd_cap = Shape::capsule({0, 0}, {100, 0}, -10);
    check_around({50, -50}, {50, 50}, odd_cap);
    // Polygons with no area, and with no points at all.
    check_around({0, 50}, {100, 50}, Shape::polygon({{0, 0}, {100, 0}}));
    check_around({0, 50}, {100, 50}, Shape::polygon({{7, 9}}));
    check_comparisons({0, 0}, {1, 1}, Shape::polygon({}), 10.0);
    CHECK_FALSE(segment_shape_closer({0, 0}, {1, 1}, Shape::polygon({}), 10.0));
    CHECK(segment_shape_clear({0, 0}, {1, 1}, Shape::polygon({}), 10.0));
    // Coordinates whose squares overflow: std::hypot does not, so the length decides.
    Shape far = Shape::circle({1e200, 0}, 0);
    check_comparisons({0, 0}, {0, 0}, far, 5e99);
    check_comparisons({0, 0}, {0, 0}, far, 100.0);
    CHECK(segment_shape_clear({0, 0}, {0, 0}, far, 100.0));
}
