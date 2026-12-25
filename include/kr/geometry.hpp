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
// A gap or a depth this small (micrometres) is zero. Whether two shapes that exactly touch compute
// a gap of 0 or of one rounding error (about 1e-13 at a board's size) depends on how a length
// happens to round, which differs between std::hypot and sqrt and between C libraries; a
// picometre is far above that and far below anything a board can mean. The tests of "touching"
// in the verifier and in pull_tight compare with this, on the side that is safe for each: copper
// that must stay joined counts as joined, copper that must stay apart counts as touching.
// point_in_shape does not (see src/geometry.cpp).
constexpr double kZeroGap = 1e-6;

inline double dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline double cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
// The length of a vector. For any length a board can hold this is sqrt of the sum of squares,
// which is rounded the same way everywhere; std::hypot may differ between C libraries in the last
// bit (see len2 in src/router_internal.hpp) and costs far more. Where the sum of squares would
// overflow or lose its precision (a coordinate beyond about 1e140 or below 1e-140, which a DSN
// may still hold), and for the zero vector, an infinity or a NaN, std::hypot gives the answer.
inline double norm(Vec2 a) {
    const double q = a.x * a.x + a.y * a.y;
    if (q >= 1e-280 && q <= 1e280) return std::sqrt(q);
    return std::hypot(a.x, a.y);
}

struct Box {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    bool empty() const { return x0 > x1 || y0 > y1; }
    void add(Vec2 p) {
        if (p.x < x0) x0 = p.x;
        if (p.y < y0) y0 = p.y;
        if (x1 < p.x) x1 = p.x;
        if (y1 < p.y) y1 = p.y;
    }
    void add(const Box& b) {
        if (b.empty()) return;
        if (b.x0 < x0) x0 = b.x0;
        if (b.y0 < y0) y0 = b.y0;
        if (x1 < b.x1) x1 = b.x1;
        if (y1 < b.y1) y1 = b.y1;
    }
    Box inflated(double d) const { return {x0 - d, y0 - d, x1 + d, y1 + d}; }
    bool contains(Vec2 p) const { return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1; }
};

// Copper or keepout shape. Polygons are closed implicitly (last point joins the first).
// Optional `holes` subtract regions from the shape (e.g. Specctra keepout `(window ...)`
// cutouts): points strictly inside a hole lie outside the shape, at their distance to the rim.
struct Shape {
    enum class Kind { Circle, Capsule, Polygon };
    Kind kind = Kind::Circle;
    Vec2 a;                    // circle centre / capsule start
    Vec2 b;                    // capsule end
    double r = 0;              // circle / capsule radius
    std::vector<Vec2> pts;     // polygon vertices
    std::vector<Shape> holes;  // subtracted window regions (empty for solid shapes)

    static Shape circle(Vec2 c, double radius);
    static Shape capsule(Vec2 p0, Vec2 p1, double radius);
    static Shape polygon(std::vector<Vec2> pts);
    static Shape polygon(std::vector<Vec2> pts, const std::vector<std::vector<Vec2>>& cutouts);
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

namespace detail {
// Append the segment parameters at contacts with the solid boundary, excluding the endpoints.
void split_round_boundary(Vec2 a, Vec2 b, const Shape& shape, std::vector<double>& cuts);
}  // namespace detail

double dist_point_segment(Vec2 p, Vec2 a, Vec2 b);
// The result is the same for all eight orders of the two segments and their endpoints.
bool segments_intersect(Vec2 a, Vec2 b, Vec2 c, Vec2 d);
double dist_segment_segment(Vec2 a, Vec2 b, Vec2 c, Vec2 d);
bool point_in_polygon(Vec2 p, const std::vector<Vec2>& poly);  // even-odd rule
// Is the point in the polygon and not in a cutout of it?
bool point_in_polygon(Vec2 p, const std::vector<Vec2>& poly, const std::vector<std::vector<Vec2>>& cutouts);
double dist_point_polyline_closed(Vec2 p, const std::vector<Vec2>& poly);

// Distance from a point / segment to the copper of a shape (0 if touching or inside).
double dist_point_shape(Vec2 p, const Shape& s);
double dist_segment_shape(Vec2 a, Vec2 b, const Shape& s);
// Exact equivalent of dist_segment_shape(a, b, s) < limit, avoiding sqrt and stopping early.
bool segment_closer_than(Vec2 a, Vec2 b, const Shape& s, double limit);
double dist_shape_shape(const Shape& s, const Shape& t);
// True when two copper shapes on a shared layer connect by the rule of KiCad 10.0.9.
// A circle or capsule with positive radius must overlap the other shape past its edge.
// Two polygon shapes connect when their edges touch or overlap.
bool shapes_connect(const Shape& s, const Shape& t);
// Include the boundary at zero distance. A positive gap excludes the point, even below kZeroGap.
bool point_in_shape(Vec2 p, const Shape& s);

// Divide an arc into equal chords. The largest distance between the arc and a chord is the sagitta
// r (1 - cos(step / 2)), at the middle of the chord. A capsule on the chord thus covers the copper
// of the arc if its radius grows by the sagitta. This is the bound for each clearance test that
// uses chords: the error is at most kArcChordErrorUm, and the test adds it to the copper.
// kMaxArcChords limits the memory. It keeps this error for a full circle up to a radius of 1.7 m.
constexpr double kArcChordErrorUm = 0.5;
constexpr int kMaxArcChords = 4096;
// The sagitta for `count` equal chords. The sweep is in radians and can be negative.
double arc_chord_error(double radius, double sweep, int count);
// The smallest count in [min_count, kMaxArcChords] with a sagitta of at most max_error.
int arc_chord_count(double radius, double sweep, double max_error, int min_count);

// Area of the union in square micrometers. Supply solid shapes without holes.
double solid_union_area(const std::vector<Shape>& solids);

}  // namespace kr
