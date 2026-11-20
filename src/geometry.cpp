// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/geometry.hpp"

namespace kr {

Shape Shape::circle(Vec2 c, double radius) {
    Shape s;
    s.kind = Kind::Circle;
    s.a = c;
    s.b = c;
    s.r = radius;
    return s;
}

Shape Shape::capsule(Vec2 p0, Vec2 p1, double radius) {
    Shape s;
    s.kind = Kind::Capsule;
    s.a = p0;
    s.b = p1;
    s.r = radius;
    return s;
}

Shape Shape::polygon(std::vector<Vec2> p) {
    Shape s;
    s.kind = Kind::Polygon;
    s.pts = std::move(p);
    return s;
}

Shape Shape::rect(double x0, double y0, double x1, double y1) {
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    return polygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
}

Box Shape::bbox() const {
    Box box;
    switch (kind) {
        case Kind::Circle:
            box.add(a);
            return box.inflated(r);
        case Kind::Capsule:
            box.add(a);
            box.add(b);
            return box.inflated(r);
        case Kind::Polygon:
            for (auto p : pts) box.add(p);
            return box;
    }
    return box;
}

Vec2 rotate(Vec2 p, double deg) {
    // Exact results for multiples of 90 degrees avoid drift in pad positions.
    double m = std::fmod(deg, 360.0);
    if (m < 0) m += 360.0;
    if (m == 0) return p;
    if (m == 90) return {-p.y, p.x};
    if (m == 180) return {-p.x, -p.y};
    if (m == 270) return {p.y, -p.x};
    double r = m * 3.14159265358979323846 / 180.0;
    double c = std::cos(r), s = std::sin(r);
    return {p.x * c - p.y * s, p.x * s + p.y * c};
}

Vec2 Transform::apply(Vec2 p) const {
    if (mirror_x) p.x = -p.x;
    return rotate(p, rot_deg) + offset;
}

Shape Transform::apply(const Shape& s) const {
    Shape out = s;
    out.a = apply(s.a);
    out.b = apply(s.b);
    for (auto& p : out.pts) p = apply(p);
    return out;
}

double dist_point_segment(Vec2 p, Vec2 a, Vec2 b) {
    Vec2 ab = b - a;
    double len2 = dot(ab, ab);
    if (len2 <= 0) return norm(p - a);
    double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return norm(p - (a + ab * t));
}

static int orient(Vec2 a, Vec2 b, Vec2 c) {
    double v = cross(b - a, c - a);
    double scale = std::max({std::fabs(b.x - a.x), std::fabs(b.y - a.y), std::fabs(c.x - a.x), std::fabs(c.y - a.y), 1.0});
    if (std::fabs(v) <= 1e-12 * scale * scale) return 0;
    return v > 0 ? 1 : -1;
}

static bool on_segment(Vec2 a, Vec2 b, Vec2 p) {
    return std::min(a.x, b.x) - 1e-9 <= p.x && p.x <= std::max(a.x, b.x) + 1e-9 &&
           std::min(a.y, b.y) - 1e-9 <= p.y && p.y <= std::max(a.y, b.y) + 1e-9;
}

bool segments_intersect(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    int o1 = orient(a, b, c), o2 = orient(a, b, d), o3 = orient(c, d, a), o4 = orient(c, d, b);
    if (o1 != o2 && o3 != o4) return true;
    if (o1 == 0 && on_segment(a, b, c)) return true;
    if (o2 == 0 && on_segment(a, b, d)) return true;
    if (o3 == 0 && on_segment(c, d, a)) return true;
    if (o4 == 0 && on_segment(c, d, b)) return true;
    return false;
}

double dist_segment_segment(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    if (segments_intersect(a, b, c, d)) return 0.0;
    return std::min({dist_point_segment(a, c, d), dist_point_segment(b, c, d), dist_point_segment(c, a, b),
                     dist_point_segment(d, a, b)});
}

bool point_in_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    bool inside = false;
    std::size_t n = poly.size();
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const Vec2& pi = poly[i];
        const Vec2& pj = poly[j];
        if ((pi.y > p.y) != (pj.y > p.y)) {
            double x = (pj.x - pi.x) * (p.y - pi.y) / (pj.y - pi.y) + pi.x;
            if (p.x < x) inside = !inside;
        }
    }
    return inside;
}

double dist_point_polyline_closed(Vec2 p, const std::vector<Vec2>& poly) {
    double best = 1e300;
    std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) best = std::min(best, dist_point_segment(p, poly[i], poly[(i + 1) % n]));
    return best;
}

bool point_in_shape(Vec2 p, const Shape& s) { return dist_point_shape(p, s) <= 0.0; }

double dist_point_shape(Vec2 p, const Shape& s) {
    switch (s.kind) {
        case Shape::Kind::Circle:
            return std::max(0.0, norm(p - s.a) - s.r);
        case Shape::Kind::Capsule:
            return std::max(0.0, dist_point_segment(p, s.a, s.b) - s.r);
        case Shape::Kind::Polygon:
            if (s.pts.size() < 3) return s.pts.empty() ? 1e300 : dist_point_polyline_closed(p, s.pts);
            if (point_in_polygon(p, s.pts)) return 0.0;
            return dist_point_polyline_closed(p, s.pts);
    }
    return 1e300;
}

double dist_segment_shape(Vec2 a, Vec2 b, const Shape& s) {
    switch (s.kind) {
        case Shape::Kind::Circle:
            return std::max(0.0, dist_point_segment(s.a, a, b) - s.r);
        case Shape::Kind::Capsule:
            return std::max(0.0, dist_segment_segment(a, b, s.a, s.b) - s.r);
        case Shape::Kind::Polygon: {
            std::size_t n = s.pts.size();
            if (n == 0) return 1e300;
            if (n >= 3 && (point_in_polygon(a, s.pts) || point_in_polygon(b, s.pts))) return 0.0;
            double best = 1e300;
            for (std::size_t i = 0; i < n; ++i) best = std::min(best, dist_segment_segment(a, b, s.pts[i], s.pts[(i + 1) % n]));
            return best;
        }
    }
    return 1e300;
}

namespace {

// How far a length's square may be from the limit's square before the square alone decides.
// The squares and std::hypot are each within a few units in the last place (about 1e-16) of the
// true values, and so is the subtraction of a radius; 1e-9 leaves seven orders of margin.
constexpr double kSquareBand = 1e-9;

enum class Closer { No, Yes, Unknown };

// Whether `std::max(0.0, norm(v) - r) < limit`, given reach = limit + r > 0 and r >= 0.
// Unknown if the square is not finite: the caller then computes the distance the long way.
inline Closer length_closer(Vec2 v, double r, double limit, double reach_lo2, double reach_hi2) {
    const double q = dot(v, v);
    if (!std::isfinite(q)) return Closer::Unknown;
    if (q < reach_lo2) return Closer::Yes;
    if (q > reach_hi2) return Closer::No;
    return std::max(0.0, norm(v) - r) < limit ? Closer::Yes : Closer::No;
}

// The vector whose length dist_point_segment returns, computed by the same operations.
inline Vec2 point_segment_vector(Vec2 p, Vec2 a, Vec2 b) {
    Vec2 ab = b - a;
    double len2 = dot(ab, ab);
    if (len2 <= 0) return p - a;
    double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return p - (a + ab * t);
}

// Whether `std::max(0.0, dist_segment_segment(a, b, c, d) - r) < limit`.
inline Closer segment_segment_closer(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double r, double limit, double lo2,
                                     double hi2) {
    if (segments_intersect(a, b, c, d)) return Closer::Yes;  // max(0, 0 - r) = 0 < limit
    const Vec2 v[4] = {point_segment_vector(a, c, d), point_segment_vector(b, c, d), point_segment_vector(c, a, b),
                       point_segment_vector(d, a, b)};
    for (const Vec2& w : v) {
        Closer k = length_closer(w, r, limit, lo2, hi2);
        if (k != Closer::No) return k;
    }
    return Closer::No;
}

Closer segment_shape_closer_fast(Vec2 a, Vec2 b, const Shape& s, double limit) {
    const double r = s.kind == Shape::Kind::Polygon ? 0.0 : s.r;
    const double reach = limit + r;
    // Outside these the band's argument does not hold (or the answer is fixed by a sign): the
    // caller computes the distance itself.
    if (!(limit > 0) || !(r >= 0) || !(reach >= 1e-100) || !(reach <= 1e100)) return Closer::Unknown;
    const double lo = reach * (1 - kSquareBand), hi = reach * (1 + kSquareBand);
    const double lo2 = lo * lo, hi2 = hi * hi;
    switch (s.kind) {
        case Shape::Kind::Circle:
            return length_closer(point_segment_vector(s.a, a, b), r, limit, lo2, hi2);
        case Shape::Kind::Capsule:
            return segment_segment_closer(a, b, s.a, s.b, r, limit, lo2, hi2);
        case Shape::Kind::Polygon: {
            std::size_t n = s.pts.size();
            if (n == 0) return Closer::Unknown;
            if (n >= 3 && (point_in_polygon(a, s.pts) || point_in_polygon(b, s.pts))) return Closer::Yes;
            for (std::size_t i = 0; i < n; ++i) {
                Closer k = segment_segment_closer(a, b, s.pts[i], s.pts[(i + 1) % n], 0.0, limit, lo2, hi2);
                if (k != Closer::No) return k;
            }
            return Closer::No;
        }
    }
    return Closer::Unknown;
}

}  // namespace

bool segment_shape_closer(Vec2 a, Vec2 b, const Shape& s, double limit) {
    Closer k = segment_shape_closer_fast(a, b, s, limit);
    return k == Closer::Unknown ? dist_segment_shape(a, b, s) < limit : k == Closer::Yes;
}

bool segment_shape_clear(Vec2 a, Vec2 b, const Shape& s, double limit) {
    Closer k = segment_shape_closer_fast(a, b, s, limit);
    return k == Closer::Unknown ? dist_segment_shape(a, b, s) >= limit : k == Closer::No;
}

double dist_shape_shape(const Shape& s, const Shape& t) {
    switch (s.kind) {
        case Shape::Kind::Circle:
            return std::max(0.0, dist_point_shape(s.a, t) - s.r);
        case Shape::Kind::Capsule:
            return std::max(0.0, dist_segment_shape(s.a, s.b, t) - s.r);
        case Shape::Kind::Polygon: {
            if (t.kind != Shape::Kind::Polygon) return dist_shape_shape(t, s);
            std::size_t n = s.pts.size();
            if (n == 0 || t.pts.empty()) return 1e300;
            if (point_in_shape(s.pts[0], t) || point_in_shape(t.pts[0], s)) return 0.0;
            double best = 1e300;
            for (std::size_t i = 0; i < n; ++i) best = std::min(best, dist_segment_shape(s.pts[i], s.pts[(i + 1) % n], t));
            return best;
        }
    }
    return 1e300;
}

}  // namespace kr
