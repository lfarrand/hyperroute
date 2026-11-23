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
    for (auto& h : out.holes) h = apply(h);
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
    // Disjoint AABBs (with on_segment's 1e-9 tolerance) cannot intersect.
    if (std::max(a.x, b.x) < std::min(c.x, d.x) - 1e-9 || std::max(c.x, d.x) < std::min(a.x, b.x) - 1e-9 ||
        std::max(a.y, b.y) < std::min(c.y, d.y) - 1e-9 || std::max(c.y, d.y) < std::min(a.y, b.y) - 1e-9)
        return false;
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

// Exact, not within kZeroGap: grid points that lie on a pad's edge to within rounding decide which
// cells are its terminals, and counting them in changes routes (two router tests fail with it).
bool point_in_shape(Vec2 p, const Shape& s) { return dist_point_shape(p, s) <= 0.0; }

static double dist_point_solid(Vec2 p, const Shape& s) {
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

// Distance from point p to the boundary of solid shape h if p lies strictly inside h, else 0.
static double point_interior_depth(Vec2 p, const Shape& h) {
    switch (h.kind) {
        case Shape::Kind::Circle: {
            const double d = h.r - norm(p - h.a);
            return d > 0.0 ? d : 0.0;
        }
        case Shape::Kind::Capsule: {
            const double d = h.r - dist_point_segment(p, h.a, h.b);
            return d > 0.0 ? d : 0.0;
        }
        case Shape::Kind::Polygon:
            if (h.pts.size() < 3 || !point_in_polygon(p, h.pts)) return 0.0;
            return dist_point_polyline_closed(p, h.pts);
    }
    return 0.0;
}

double dist_point_shape(Vec2 p, const Shape& s) {
    double d = dist_point_solid(p, s);
    if (s.holes.empty()) return d;
    for (const auto& h : s.holes) d = std::max(d, point_interior_depth(p, h));
    return d;
}

static double dist_segment_solid(Vec2 a, Vec2 b, const Shape& s) {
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

// Distance from segment [a, b] to the boundary of solid shape h if the entire segment lies
// strictly inside h, else 0. Circles and capsules are convex so the minimum boundary distance
// over [a, b] is achieved at an endpoint; polygons test both endpoints and every boundary edge.
static double segment_interior_depth(Vec2 a, Vec2 b, const Shape& h) {
    switch (h.kind) {
        case Shape::Kind::Circle: {
            const double da = h.r - norm(a - h.a);
            if (da <= 0.0) return 0.0;
            const double db = h.r - norm(b - h.a);
            if (db <= 0.0) return 0.0;
            return std::min(da, db);
        }
        case Shape::Kind::Capsule: {
            const double da = h.r - dist_point_segment(a, h.a, h.b);
            if (da <= 0.0) return 0.0;
            const double db = h.r - dist_point_segment(b, h.a, h.b);
            if (db <= 0.0) return 0.0;
            return std::min(da, db);
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = h.pts.size();
            if (n < 3) return 0.0;
            if (!point_in_polygon(a, h.pts) || !point_in_polygon(b, h.pts)) return 0.0;
            double best = 1e300;
            for (std::size_t i = 0; i < n; ++i) {
                const double d = dist_segment_segment(a, b, h.pts[i], h.pts[(i + 1) % n]);
                if (d == 0.0) return 0.0;
                best = std::min(best, d);
            }
            return best;
        }
    }
    return 0.0;
}

double dist_segment_shape(Vec2 a, Vec2 b, const Shape& s) {
    double d = dist_segment_solid(a, b, s);
    if (s.holes.empty()) return d;
    for (const auto& h : s.holes) d = std::max(d, segment_interior_depth(a, b, h));
    return d;
}

static double dist_point_segment_sq(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 <= 0) {
        const Vec2 d = p - a;
        return dot(d, d);
    }
    const double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    const Vec2 d = p - (a + ab * t);
    return dot(d, d);
}

// Fast squared-distance test for std::max(0.0, sqrt(d2) - r) < limit. Falls back to the exact
// distance only inside a narrow relative band (1e-12) or outside the safe double-square range.
static bool sq_closer_than(double d2, double r, double limit, Vec2 a, Vec2 b, const Shape& s) {
    const double sum = limit + r;
    if (!(sum > 0.0)) return false;
    if (sum < 1e100 && (d2 == 0.0 || (d2 >= 1e-280 && d2 <= 1e280))) {
        const double hi = sum * (1.0 + 1e-12);
        if (d2 > hi * hi) return false;
        const double lo = sum * (1.0 - 1e-12);
        if (d2 < lo * lo) return true;
        return std::max(0.0, std::sqrt(d2) - r) < limit;
    }
    return dist_segment_shape(a, b, s) < limit;
}

bool segment_closer_than(Vec2 a, Vec2 b, const Shape& s, double limit) {
    if (!(limit > 0.0)) return false;
    if (!s.holes.empty()) return dist_segment_shape(a, b, s) < limit;
    switch (s.kind) {
        case Shape::Kind::Circle:
            return sq_closer_than(dist_point_segment_sq(s.a, a, b), s.r, limit, a, b, s);
        case Shape::Kind::Capsule: {
            if (segments_intersect(a, b, s.a, s.b)) return true;
            const double d2 = std::min({dist_point_segment_sq(a, s.a, s.b), dist_point_segment_sq(b, s.a, s.b),
                                        dist_point_segment_sq(s.a, a, b), dist_point_segment_sq(s.b, a, b)});
            return sq_closer_than(d2, s.r, limit, a, b, s);
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = s.pts.size();
            if (n == 0) return false;
            if (n >= 3 && (point_in_polygon(a, s.pts) || point_in_polygon(b, s.pts))) return true;
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 p0 = s.pts[i], p1 = s.pts[(i + 1) % n];
                if (segments_intersect(a, b, p0, p1)) return true;
                const double d2 = std::min({dist_point_segment_sq(a, p0, p1), dist_point_segment_sq(b, p0, p1),
                                            dist_point_segment_sq(p0, a, b), dist_point_segment_sq(p1, a, b)});
                if (sq_closer_than(d2, 0.0, limit, a, b, s)) return true;
            }
            return false;
        }
    }
    return false;
}

// Check whether any representative boundary point of `src` (that actually belongs to `src`)
// lies inside `dst`, catching full containment of `src` inside `dst`.
static bool has_witness_in(const Shape& src, const Shape& dst) {
    auto test = [&](Vec2 p) { return point_in_shape(p, src) && point_in_shape(p, dst); };
    auto test_solid = [&](const Shape& sh) {
        if (sh.kind == Shape::Kind::Polygon) {
            for (Vec2 p : sh.pts)
                if (test(p)) return true;
            return false;
        }
        if (test(sh.a) || test(sh.b)) return true;
        const Vec2 card[] = {{sh.a.x + sh.r, sh.a.y}, {sh.a.x - sh.r, sh.a.y}, {sh.a.x, sh.a.y + sh.r}, {sh.a.x, sh.a.y - sh.r}};
        for (Vec2 p : card)
            if (test(p)) return true;
        return false;
    };
    if (test_solid(src)) return true;
    for (const auto& h : src.holes)
        if (test_solid(h)) return true;
    return false;
}

static double dist_boundary_to_shape(const Shape& comp, const Shape& target) {
    switch (comp.kind) {
        case Shape::Kind::Circle: {
            const double d = dist_point_shape(comp.a, target);
            return d >= comp.r ? d - comp.r : 1e300;
        }
        case Shape::Kind::Capsule: {
            const double d = dist_segment_shape(comp.a, comp.b, target);
            return d >= comp.r ? d - comp.r : 1e300;
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = comp.pts.size();
            if (n == 0) return 1e300;
            double best = 1e300;
            for (std::size_t i = 0; i < n; ++i)
                best = std::min(best, dist_segment_shape(comp.pts[i], comp.pts[(i + 1) % n], target));
            return best;
        }
    }
    return 1e300;
}

double dist_shape_shape(const Shape& s, const Shape& t) {
    // Put a solid shape on the left so Circle/Capsule reduce directly to exact point/segment
    // distance against any punctured shape on the right.
    if (!s.holes.empty() && t.holes.empty()) return dist_shape_shape(t, s);
    if (s.holes.empty()) {
        switch (s.kind) {
            case Shape::Kind::Circle:
                return std::max(0.0, dist_point_shape(s.a, t) - s.r);
            case Shape::Kind::Capsule:
                return std::max(0.0, dist_segment_shape(s.a, s.b, t) - s.r);
            case Shape::Kind::Polygon: {
                if (t.holes.empty() && t.kind != Shape::Kind::Polygon) return dist_shape_shape(t, s);
                const std::size_t n = s.pts.size();
                if (n == 0 || (t.kind == Shape::Kind::Polygon && t.pts.empty())) return 1e300;
                if (point_in_shape(s.pts[0], t)) return 0.0;
                if (t.holes.empty()) {
                    if (point_in_shape(t.pts[0], s)) return 0.0;
                } else {
                    if (has_witness_in(t, s)) return 0.0;
                }
                double best = 1e300;
                for (std::size_t i = 0; i < n; ++i) best = std::min(best, dist_segment_shape(s.pts[i], s.pts[(i + 1) % n], t));
                return best;
            }
        }
        return 1e300;
    }
    // Both shapes have holes.
    if ((s.kind == Shape::Kind::Polygon && s.pts.empty()) || (t.kind == Shape::Kind::Polygon && t.pts.empty())) return 1e300;
    if (has_witness_in(s, t) || has_witness_in(t, s)) return 0.0;
    double best = std::min(dist_boundary_to_shape(s, t), dist_boundary_to_shape(t, s));
    for (const auto& h : s.holes) best = std::min(best, dist_boundary_to_shape(h, t));
    for (const auto& h : t.holes) best = std::min(best, dist_boundary_to_shape(h, s));
    return best;
}

}  // namespace kr
