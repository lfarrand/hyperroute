// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Planar geometry in micrometres (double). Y axis points up (Specctra convention).

#include <algorithm>
#include <cmath>
#include <vector>

namespace kr {

struct Vec2 {
    double x = 0, y = 0;
};
inline Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline Vec2 operator*(Vec2 a, double s) { return {a.x * s, a.y * s}; }
inline double dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline double cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
inline double norm(Vec2 a) { return std::hypot(a.x, a.y); }

struct Box {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    bool empty() const { return x0 > x1 || y0 > y1; }
    void add(Vec2 p) {
        x0 = std::min(x0, p.x); y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x); y1 = std::max(y1, p.y);
    }
    void add(const Box& b) {
        if (b.empty()) return;
        x0 = std::min(x0, b.x0); y0 = std::min(y0, b.y0);
        x1 = std::max(x1, b.x1); y1 = std::max(y1, b.y1);
    }
    Box inflated(double d) const { return {x0 - d, y0 - d, x1 + d, y1 + d}; }
    bool contains(Vec2 p) const { return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1; }
};

// Copper shape. Polygons are closed implicitly (last point joins the first).
struct Shape {
    enum class Kind { Circle, Capsule, Polygon };
    Kind kind = Kind::Circle;
    Vec2 a;                    // circle centre / capsule start
    Vec2 b;                    // capsule end
    double r = 0;              // circle / capsule radius
    std::vector<Vec2> pts;     // polygon vertices

    static Shape circle(Vec2 c, double radius);
    static Shape capsule(Vec2 p0, Vec2 p1, double radius);
    static Shape polygon(std::vector<Vec2> pts);
    static Shape rect(double x0, double y0, double x1, double y1);

    Box bbox() const;
};

// Affine transform: p' = R(rot) * (mirror_x ? (-x, y) : (x, y)) + offset.
// Rotation is counter-clockwise in degrees. Mirroring is applied first.
struct Transform {
    Vec2 offset;
    double rot_deg = 0;
    bool mirror_x = false;
    Vec2 apply(Vec2 p) const;
    Shape apply(const Shape& s) const;
};

Vec2 rotate(Vec2 p, double deg);

double dist_point_segment(Vec2 p, Vec2 a, Vec2 b);
bool segments_intersect(Vec2 a, Vec2 b, Vec2 c, Vec2 d);
double dist_segment_segment(Vec2 a, Vec2 b, Vec2 c, Vec2 d);
bool point_in_polygon(Vec2 p, const std::vector<Vec2>& poly);  // even-odd rule
double dist_point_polyline_closed(Vec2 p, const std::vector<Vec2>& poly);

// Distance from a point / segment to the copper of a shape (0 if touching or inside).
double dist_point_shape(Vec2 p, const Shape& s);
double dist_segment_shape(Vec2 a, Vec2 b, const Shape& s);
double dist_shape_shape(const Shape& s, const Shape& t);

// Exactly `dist_segment_shape(a, b, s) < limit` and `dist_segment_shape(a, b, s) >= limit`, for
// the clearance checks, which need only the comparison. A length is compared by its square
// first; the length itself (std::hypot, as in dist_segment_shape) is taken only when the square
// is within a narrow band of the limit, so the answer is the same and most checks take no
// square root at all. They also stop at the first part of the shape that is close enough.
bool segment_shape_closer(Vec2 a, Vec2 b, const Shape& s, double limit);
bool segment_shape_clear(Vec2 a, Vec2 b, const Shape& s, double limit);
bool point_in_shape(Vec2 p, const Shape& s);

}  // namespace kr
