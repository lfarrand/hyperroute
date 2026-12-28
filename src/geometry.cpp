// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/geometry.hpp"

#include <cstdint>
#include <limits>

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

Shape Shape::polygon(std::vector<Vec2> pts, const std::vector<std::vector<Vec2>>& cutouts) {
    Shape s = polygon(std::move(pts));
    for (const auto& ring : cutouts) s.holes.push_back(polygon(ring));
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

// Twice the signed area of a triangle after the power-of-two scale below.
// The six products can cancel to leave a gap much smaller than one ulp of
// either endpoint. Keep each product and its error as separate terms.
static double scaled_area2(Vec2 a, Vec2 b, Vec2 p) {
    double parts[12];
    int count = 0;
    auto add = [&](double x) {
        int kept = 0;
        for (int i = 0; i < count; ++i) {
            double y = parts[i];
            if (std::abs(x) < std::abs(y)) std::swap(x, y);
            // FastTwoSum needs the larger operand first. Save the low part
            // for the next term before the high parts cancel.
            const double sum = x + y;
            const double low = y - (sum - x);
            if (low != 0) parts[kept++] = low;
            x = sum;
        }
        parts[kept++] = x;
        count = kept;
    };
    auto product = [&](double x, double y) {
        const double hi = x * y;
        add(std::fma(x, y, -hi));
        add(hi);
    };
    product(a.x, b.y);
    product(-a.y, b.x);
    product(b.x, p.y);
    product(-b.y, p.x);
    product(p.x, a.y);
    product(-p.y, a.x);
    double area = 0;
    for (int i = 0; i < count; ++i) area += parts[i];
    return area;
}

// Reserve a factor of 16 for roundoff in the dot products, division and projection.
// Use the same coordinate limit for the distance and the fast clearance check.
static constexpr double kProjectionLimit = kZeroGap / (16 * std::numeric_limits<double>::epsilon());

static double projection_extent(Vec2 p, Vec2 a, Vec2 b) {
    return std::max({std::fabs(p.x), std::fabs(p.y), std::fabs(a.x),
                     std::fabs(a.y), std::fabs(b.x), std::fabs(b.y)});
}

double dist_point_segment(Vec2 p, Vec2 a, Vec2 b) {
    const double extent = projection_extent(p, a, b);
    if (extent >= kProjectionLimit && std::isfinite(extent)) {
        // A large common coordinate can make the scaled squared length of a short segment zero.
        // For a horizontal or vertical segment, clamp the point directly to the segment.
        if (a.x == b.x || a.y == b.y) {
            const auto [xmin, xmax] = std::minmax(a.x, b.x);
            const auto [ymin, ymax] = std::minmax(a.y, b.y);
            return std::hypot(p.x - std::clamp(p.x, xmin, xmax), p.y - std::clamp(p.y, ymin, ymax));
        }
        // Scale all three points by the same power of two before subtraction.
        // Each difference stays below 2^502, so both products and their sum fit in a double.
        const double scale = std::scalbn(1.0, 499 - std::ilogb(extent));
        p = p * scale;
        a = a * scale;
        b = b * scale;
        const Vec2 ab = b - a;
        if (dot(p - a, ab) <= 0) return norm(p - a) / scale;
        if (dot(p - b, ab) >= 0) return norm(p - b) / scale;
        // Inside the segment, use the height of the triangle. A rounded
        // projection parameter can lose the entire offset near the origin.
        return std::abs(scaled_area2(a, b, p)) / norm(ab) / scale;
    }
    Vec2 ab = b - a;
    double len2 = dot(ab, ab);
    if (len2 <= 0) return norm(p - a);
    double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return norm(p - (a + ab * t));
}

static int orient(Vec2 a, Vec2 b, Vec2 c) {
    // Opposite signs can overflow even the first subtraction. A common power of two
    // preserves the orientation and the relative tolerance. Each difference stays below 2^501.
    const double extent = projection_extent(a, b, c);
    if (extent >= 0x1p500 && std::isfinite(extent)) {
        const double factor = std::scalbn(1.0, 499 - std::ilogb(extent));
        a = a * factor;
        b = b * factor;
        c = c * factor;
    }
    double v = cross(b - a, c - a);
    double scale = std::max(std::max(std::fabs(b.x - a.x), std::fabs(b.y - a.y)),
                            std::max(std::max(std::fabs(c.x - a.x), std::fabs(c.y - a.y)), 1.0));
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
    // The first point sets the scale in orient. Use the same origin in both directions.
    // An exchange of the two segments only exchanges the two pairs of tests below.
    auto after = [](Vec2 p, Vec2 q) { return p.x > q.x || (p.x == q.x && p.y > q.y); };
    if (after(a, b)) std::swap(a, b);
    if (after(c, d)) std::swap(c, d);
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
    return std::min(std::min(dist_point_segment(a, c, d), dist_point_segment(b, c, d)),
                    std::min(dist_point_segment(c, a, b), dist_point_segment(d, a, b)));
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

bool point_in_polygon(Vec2 p, const std::vector<Vec2>& poly, const std::vector<std::vector<Vec2>>& cutouts) {
    return point_in_polygon(p, poly) &&
           std::none_of(cutouts.begin(), cutouts.end(), [&](const auto& ring) { return point_in_polygon(p, ring); });
}

double dist_point_polyline_closed(Vec2 p, const std::vector<Vec2>& poly) {
    double best = 1e300;
    std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) best = std::min(best, dist_point_segment(p, poly[i], poly[(i + 1) % n]));
    return best;
}

double arc_chord_error(double radius, double sweep, int count) {
    // The same as r (1 - cos(step / 2)), without cancellation for a small step.
    const double s = std::sin(sweep / (4.0 * count));
    return 2.0 * radius * s * s;
}

int arc_chord_count(double radius, double sweep, double max_error, int min_count) {
    // The sagitta of a small circle is at most its diameter.
    if (!(radius > 0.5 * max_error)) return min_count;
    const double step = 4.0 * std::asin(std::sqrt(0.5 * max_error / radius));
    return static_cast<int>(std::clamp(std::ceil(std::abs(sweep) / step), static_cast<double>(min_count),
                                       static_cast<double>(kMaxArcChords)));
}

// Exact, not within kZeroGap: grid points that lie on a pad's edge to within rounding decide which
// cells are its terminals, and counting them in changes routes (two router tests fail with it).
bool point_in_shape(Vec2 p, const Shape& s) { return dist_point_shape(p, s) <= 0.0; }

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

struct BSeg {
    Vec2 a, b;
};

struct BArc {
    Vec2 c;
    double r = 0;
    double a0 = 0, a1 = 0;  // CCW angular span with 0 <= a1 - a0 <= 2*pi
    bool full = false;
};

double wrap_from(double ang, double base) {
    double d = std::fmod(ang - base, kTwoPi);
    if (d < 0.0) d += kTwoPi;
    return base + d;
}

bool angle_on_arc(double ang, const BArc& arc) {
    if (arc.full) return true;
    const double w = wrap_from(ang, arc.a0);
    return w <= arc.a1 + 1e-12 || w >= arc.a0 + kTwoPi - 1e-12;
}

Vec2 arc_pt(const BArc& arc, double ang) {
    return {arc.c.x + arc.r * std::cos(ang), arc.c.y + arc.r * std::sin(ang)};
}

void solid_boundary(const Shape& s, std::vector<BSeg>& segs, std::vector<BArc>& arcs) {
    switch (s.kind) {
        case Shape::Kind::Circle:
            if (s.r > 0.0) arcs.push_back({s.a, s.r, 0.0, kTwoPi, true});
            break;
        case Shape::Kind::Capsule: {
            if (s.r <= 0.0) {
                segs.push_back({s.a, s.b});
                break;
            }
            const Vec2 ab = s.b - s.a;
            const double len = norm(ab);
            if (len <= 1e-12) {
                arcs.push_back({s.a, s.r, 0.0, kTwoPi, true});
                break;
            }
            const Vec2 n{-ab.y / len, ab.x / len};
            const Vec2 off = n * s.r;
            segs.push_back({s.a + off, s.b + off});
            segs.push_back({s.b - off, s.a - off});
            const double base = std::atan2(ab.y, ab.x);
            arcs.push_back({s.b, s.r, base - kPi * 0.5, base + kPi * 0.5, false});
            arcs.push_back({s.a, s.r, base + kPi * 0.5, base + kPi * 1.5, false});
            break;
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = s.pts.size();
            for (std::size_t i = 0; i < n; ++i) segs.push_back({s.pts[i], s.pts[(i + 1) % n]});
            break;
        }
    }
}

double dist_point_arc(Vec2 p, const BArc& arc) {
    const Vec2 v = p - arc.c;
    const double d = norm(v);
    if (arc.full) return std::fabs(d - arc.r);
    double best = std::min(norm(p - arc_pt(arc, arc.a0)), norm(p - arc_pt(arc, arc.a1)));
    if (d > 1e-12 && angle_on_arc(std::atan2(v.y, v.x), arc)) best = std::min(best, std::fabs(d - arc.r));
    return best;
}

double dist_segment_arc(Vec2 a, Vec2 b, const BArc& arc) {
    const Vec2 d = b - a;
    const Vec2 f = a - arc.c;
    const double A = dot(d, d);
    if (A > 0.0) {
        const double B = dot(f, d);
        const double C = dot(f, f) - arc.r * arc.r;
        const double disc = B * B - A * C;
        if (disc >= 0.0) {
            const double sd = std::sqrt(disc);
            for (double t : {(-B - sd) / A, (-B + sd) / A}) {
                if (t >= -1e-12 && t <= 1.0 + 1e-12) {
                    const Vec2 pt = a + d * std::clamp(t, 0.0, 1.0);
                    if (angle_on_arc(std::atan2(pt.y - arc.c.y, pt.x - arc.c.x), arc)) return 0.0;
                }
            }
        }
    }
    double best = std::min(dist_point_arc(a, arc), dist_point_arc(b, arc));
    if (!arc.full) {
        best = std::min(best, dist_point_segment(arc_pt(arc, arc.a0), a, b));
        best = std::min(best, dist_point_segment(arc_pt(arc, arc.a1), a, b));
    }
    const double tq = A > 0.0 ? std::clamp(-dot(f, d) / A, 0.0, 1.0) : 0.0;
    const Vec2 v = (a + d * tq) - arc.c;
    const double dq = norm(v);
    if (dq > 1e-12 && angle_on_arc(std::atan2(v.y, v.x), arc)) best = std::min(best, std::fabs(dq - arc.r));
    return best;
}

double dist_arc_arc(const BArc& p, const BArc& q) {
    const Vec2 dv = q.c - p.c;
    const double d = norm(dv);
    double best = 1e300;
    if (d <= 1e-12) {
        const bool overlap_ang = p.full || q.full || angle_on_arc(p.a0, q) || angle_on_arc(p.a1, q) ||
                                 angle_on_arc(q.a0, p) || angle_on_arc(q.a1, p);
        if (overlap_ang) best = std::min(best, std::fabs(p.r - q.r));
    } else {
        // Exact circle-circle intersection check.
        if (d <= p.r + q.r + 1e-12 && d >= std::fabs(p.r - q.r) - 1e-12 && p.r > 0.0) {
            const double cos_a = std::clamp((d * d + p.r * p.r - q.r * q.r) / (2.0 * d * p.r), -1.0, 1.0);
            const double base = std::atan2(dv.y, dv.x);
            const double delta = std::acos(cos_a);
            for (double ang1 : {base + delta, base - delta}) {
                if (!angle_on_arc(ang1, p)) continue;
                const Vec2 pt = arc_pt(p, ang1);
                if (angle_on_arc(std::atan2(pt.y - q.c.y, pt.x - q.c.x), q)) return 0.0;
            }
        }
        // Stationary points lie on the line of centers.
        const double base = std::atan2(dv.y, dv.x);
        for (double ang1 : {base, base + kPi}) {
            if (!angle_on_arc(ang1, p)) continue;
            const Vec2 p1 = arc_pt(p, ang1);
            for (double ang2 : {base, base + kPi}) {
                if (!angle_on_arc(ang2, q)) continue;
                best = std::min(best, norm(p1 - arc_pt(q, ang2)));
            }
        }
    }
    if (!p.full) {
        best = std::min(best, dist_point_arc(arc_pt(p, p.a0), q));
        best = std::min(best, dist_point_arc(arc_pt(p, p.a1), q));
    }
    if (!q.full) {
        best = std::min(best, dist_point_arc(arc_pt(q, q.a0), p));
        best = std::min(best, dist_point_arc(arc_pt(q, q.a1), p));
    }
    return best;
}

// Collect parameter values t in (0, 1) where segment [u, v] meets the boundary of solid shape h.
void seg_splits_against_solid(Vec2 u, Vec2 v, const Shape& h, std::vector<double>& ts,
                              double tangent_tolerance = 0) {
    const Vec2 d = v - u;
    const double len2 = dot(d, d);
    if (len2 <= 0.0) return;
    std::vector<BSeg> hsegs;
    std::vector<BArc> harcs;
    solid_boundary(h, hsegs, harcs);
    for (const auto& e : hsegs) {
        const Vec2 ev = e.b - e.a;
        const double denom = cross(d, ev);
        const double scale = std::max(std::max(std::fabs(d.x), std::fabs(d.y)),
                                      std::max(std::max(std::fabs(ev.x), std::fabs(ev.y)), 1.0));
        if (std::fabs(denom) > 1e-12 * scale * scale) {
            const double t = cross(e.a - u, ev) / denom;
            const double s = cross(e.a - u, d) / denom;
            if (t > 1e-12 && t < 1.0 - 1e-12 && s >= -1e-9 && s <= 1.0 + 1e-9) ts.push_back(t);
        } else {
            // Collinear or parallel: project endpoints of e onto [u, v].
            for (Vec2 p : {e.a, e.b}) {
                const double t = dot(p - u, d) / len2;
                if (t > 1e-12 && t < 1.0 - 1e-12) ts.push_back(t);
            }
        }
    }
    for (const auto& a : harcs) {
        const Vec2 f = u - a.c;
        const double B = dot(f, d);
        const double C = dot(f, f) - a.r * a.r;
        double disc = B * B - len2 * C;
        // At a tangent, cancellation can split one contact into two false intersections.
        if (tangent_tolerance > 0 && std::abs(norm(f - d * (B / len2)) - a.r) <= tangent_tolerance)
            disc = 0;
        if (disc < 0.0) continue;
        const double sd = std::sqrt(disc);
        for (double t : {(-B - sd) / len2, (-B + sd) / len2})
            if (t > 1e-12 && t < 1.0 - 1e-12) ts.push_back(t);
    }
}

// Collect angular parameters in (arc.a0, arc.a1) where `arc` meets the boundary of solid shape h.
void arc_splits_against_solid(const BArc& arc, const Shape& h, std::vector<double>& angs,
                              double tangent_tolerance = 0) {
    if (arc.r <= 0.0) return;
    auto push_ang = [&](double ang) {
        const double w = wrap_from(ang, arc.a0);
        if (w > arc.a0 + 1e-12 && w < arc.a1 - 1e-12) angs.push_back(w);
    };
    std::vector<BSeg> hsegs;
    std::vector<BArc> harcs;
    solid_boundary(h, hsegs, harcs);
    for (const auto& e : hsegs) {
        const Vec2 d = e.b - e.a;
        const double A = dot(d, d);
        if (A <= 0.0) continue;
        const Vec2 f = e.a - arc.c;
        const double B = dot(f, d);
        const double C = dot(f, f) - arc.r * arc.r;
        double disc = B * B - A * C;
        if (tangent_tolerance > 0 && std::abs(norm(f - d * (B / A)) - arc.r) <= tangent_tolerance)
            disc = 0;
        if (disc < 0.0) continue;
        const double sd = std::sqrt(disc);
        for (double t : {(-B - sd) / A, (-B + sd) / A}) {
            if (t < -1e-9 || t > 1.0 + 1e-9) continue;
            const Vec2 pt = e.a + d * std::clamp(t, 0.0, 1.0);
            push_ang(std::atan2(pt.y - arc.c.y, pt.x - arc.c.x));
        }
    }
    for (const auto& a : harcs) {
        const Vec2 dv = a.c - arc.c;
        const double d = norm(dv);
        if (d <= 1e-12 || d > arc.r + a.r + 1e-9 || d < std::fabs(arc.r - a.r) - 1e-9) continue;
        const double cos_a = std::clamp((d * d + arc.r * arc.r - a.r * a.r) / (2.0 * d * arc.r), -1.0, 1.0);
        const double base = std::atan2(dv.y, dv.x);
        const double delta = std::acos(cos_a);
        push_ang(base + delta);
        push_ang(base - delta);
    }
}

void sort_dedup(std::vector<double>& v, double eps = 1e-12) {
    std::sort(v.begin(), v.end());
    std::vector<double> out;
    out.reserve(v.size());
    for (double x : v)
        if (out.empty() || x - out.back() > eps) out.push_back(x);
    v.swap(out);
}

bool boxes_overlap(const Box& a, const Box& b) {
    return !a.empty() && !b.empty() && a.x1 >= b.x0 - 1e-9 && b.x1 >= a.x0 - 1e-9 && a.y1 >= b.y0 - 1e-9 && b.y1 >= a.y0 - 1e-9;
}

}  // namespace

void detail::split_round_boundary(Vec2 a, Vec2 b, const Shape& shape, std::vector<double>& cuts) {
    const auto start = cuts.size();
    seg_splits_against_solid(a, b, shape, cuts, kZeroGap);
    // The splitter also tests the hidden halves of the two end circles.
    if (shape.kind == Shape::Kind::Capsule) {
        auto hidden = [&](double t) {
            return std::abs(dist_point_segment(a + (b - a) * t, shape.a, shape.b) - shape.r) > kZeroGap;
        };
        cuts.erase(std::remove_if(cuts.begin() + static_cast<std::ptrdiff_t>(start), cuts.end(), hidden), cuts.end());
    }
}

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

// Use Green's theorem on the exposed parts of lines and circular arcs.
// Split each edge at intersections. Each open interval then has one owner or none.
double solid_union_area(const std::vector<Shape>& solids) {
    if (solids.empty()) return 0;
    std::vector<Box> boxes;
    for (const auto& s : solids) boxes.push_back(s.bbox());
    const Vec2 origin{boxes.front().x0, boxes.front().y0};
    double twice_area = 0;
    for (std::size_t i = 0; i < solids.size(); ++i) {
        std::vector<std::size_t> adjacent;
        for (std::size_t j = 0; j < solids.size(); ++j) {
            if (i != j && boxes_overlap(boxes[i], boxes[j])) adjacent.push_back(j);
        }
        // On a common edge, discard both copies if copper covers both sides.
        // Otherwise the first shape owns the edge.
        auto exposed = [&](Vec2 p, Vec2 outward) {
            for (auto j : adjacent) {
                if (point_interior_depth(p, solids[j]) > kZeroGap) return false;
                if (dist_point_solid(p, solids[j]) <= kZeroGap &&
                    (j < i || point_in_shape(p + outward * (2 * kZeroGap), solids[j]))) return false;
            }
            return true;
        };
        std::vector<BSeg> lines;
        std::vector<BArc> arcs;
        solid_boundary(solids[i], lines, arcs);
        // Orient the lines counterclockwise, as for the arcs.
        double winding = 0;
        for (auto e : lines) winding += cross(e.a - origin, e.b - origin);
        for (auto e : lines) {
            if (solids[i].kind == Shape::Kind::Capsule || winding < 0) std::swap(e.a, e.b);
            const Vec2 d = e.b - e.a;
            const double length = norm(d);
            if (length == 0) continue;
            const Vec2 outward{d.y / length, -d.x / length};
            std::vector<double> ts{0, 1};
            for (auto j : adjacent) seg_splits_against_solid(e.a, e.b, solids[j], ts, kZeroGap);
            sort_dedup(ts);
            for (std::size_t k = 1; k < ts.size(); ++k) {
                if (exposed(e.a + d * ((ts[k - 1] + ts[k]) / 2), outward))
                    twice_area += cross(e.a - origin, d) * (ts[k] - ts[k - 1]);
            }
        }
        for (const auto& arc : arcs) {
            std::vector<double> angles{arc.a0, arc.a1};
            for (auto j : adjacent) {
                const auto& other = solids[j];
                arc_splits_against_solid(arc, other, angles, kZeroGap);
                // Coincident circles do not give two intersection points.
                // Split at the ends of each coincident capsule cap instead.
                if (other.kind == Shape::Kind::Capsule && other.r == arc.r &&
                    (norm(arc.c - other.a) <= kZeroGap || norm(arc.c - other.b) <= kZeroGap)) {
                    Vec2 axis = other.b - other.a;
                    const double a = std::atan2(axis.y, axis.x) + kPi / 2;
                    for (double t : {a, a + kPi}) {
                        const double angle = wrap_from(t, arc.a0);
                        if (angle < arc.a1) angles.push_back(angle);
                    }
                }
            }
            sort_dedup(angles);
            for (std::size_t k = 1; k < angles.size(); ++k) {
                const double a = angles[k - 1], b = angles[k];
                const Vec2 mid = arc_pt(arc, (a + b) / 2);
                if (exposed(mid, (mid - arc.c) * (1 / arc.r)))
                    twice_area += cross(arc.c - origin, arc_pt(arc, b) - arc_pt(arc, a)) +
                                  arc.r * arc.r * (b - a);
            }
        }
    }
    return twice_area / 2;
}

// Compute the exposed boundary of a union of solid holes: every segment/arc of each hole's
// boundary that does not lie strictly inside any other hole in `holes`. If `component` is
// non-empty, only holes in `component` are emitted (still clipped against all `holes`).
static void exposed_hole_boundary(const std::vector<Shape>& holes, const std::vector<std::size_t>& component,
                                  std::vector<BSeg>& out_segs, std::vector<BArc>& out_arcs) {
    // Retain coincident rims when reconstructing a point on an arc rounds into its neighbour.
    auto covered_by_other = [&](Vec2 p, std::size_t skip) {
        for (std::size_t j = 0; j < holes.size(); ++j)
            if (j != skip && point_interior_depth(p, holes[j]) > kZeroGap) return true;
        return false;
    };
    const std::size_t count = component.empty() ? holes.size() : component.size();
    for (std::size_t ci = 0; ci < count; ++ci) {
        const std::size_t k = component.empty() ? ci : component[ci];
        std::vector<BSeg> segs;
        std::vector<BArc> arcs;
        solid_boundary(holes[k], segs, arcs);
        for (const auto& seg : segs) {
            std::vector<double> ts{0.0, 1.0};
            for (std::size_t j = 0; j < holes.size(); ++j)
                if (j != k) seg_splits_against_solid(seg.a, seg.b, holes[j], ts);
            sort_dedup(ts);
            const Vec2 d = seg.b - seg.a;
            for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
                const Vec2 mid = seg.a + d * (0.5 * (ts[i] + ts[i + 1]));
                if (!covered_by_other(mid, k)) out_segs.push_back({seg.a + d * ts[i], seg.a + d * ts[i + 1]});
            }
        }
        for (const auto& arc : arcs) {
            std::vector<double> angs{arc.a0, arc.a1};
            for (std::size_t j = 0; j < holes.size(); ++j)
                if (j != k) arc_splits_against_solid(arc, holes[j], angs);
            sort_dedup(angs);
            if (arc.full && angs.size() == 2) {
                if (!covered_by_other(arc_pt(arc, arc.a0 + kPi), k)) out_arcs.push_back(arc);
                continue;
            }
            for (std::size_t i = 0; i + 1 < angs.size(); ++i) {
                const double mid = 0.5 * (angs[i] + angs[i + 1]);
                if (!covered_by_other(arc_pt(arc, mid), k)) out_arcs.push_back({arc.c, arc.r, angs[i], angs[i + 1], false});
            }
        }
    }
}

// Connected component of holes (by bbox overlap) containing every seed index in `seeds`.
static std::vector<std::size_t> hole_component(const std::vector<Shape>& holes, const std::vector<std::size_t>& seeds) {
    std::vector<Box> boxes;
    boxes.reserve(holes.size());
    for (const auto& h : holes) boxes.push_back(h.bbox());
    std::vector<uint8_t> seen(holes.size(), 0);
    std::vector<std::size_t> comp;
    for (std::size_t s : seeds)
        if (!seen[s]) {
            seen[s] = 1;
            comp.push_back(s);
        }
    for (std::size_t head = 0; head < comp.size(); ++head) {
        const std::size_t u = comp[head];
        for (std::size_t v = 0; v < holes.size(); ++v)
            if (!seen[v] && boxes_overlap(boxes[u], boxes[v])) {
                seen[v] = 1;
                comp.push_back(v);
            }
    }
    return comp;
}

// A shared rim is not copper. A track can cross from one cutout into another, or
// leave the outline through a cutout. The depth in one hole is then insufficient.
static bool windows_may_touch(const Shape& s) {
    if (s.kind != Shape::Kind::Polygon || s.holes.empty()) return false;
    for (const auto& h : s.holes)
        if (h.kind != Shape::Kind::Polygon) return false;

    // Keep the ordinary distance calculation for separate, internal windows.
    for (std::size_t i = 0; i < s.holes.size(); ++i) {
        const Box box = s.holes[i].bbox();
        for (std::size_t j = 0; j < i; ++j)
            if (boxes_overlap(box, s.holes[j].bbox())) return true;
        for (std::size_t j = 0; j < s.pts.size(); ++j) {
            Box edge;
            edge.add(s.pts[j]);
            edge.add(s.pts[(j + 1) % s.pts.size()]);
            if (boxes_overlap(box, edge)) return true;
        }
    }
    return false;
}

static bool in_windowed_polygon(Vec2 p, const Shape& s) {
    return point_in_polygon(p, s.pts) &&
           std::none_of(s.holes.begin(), s.holes.end(), [&](const Shape& h) { return point_in_polygon(p, h.pts); });
}

static void shape_boundary(const Shape& s, std::vector<BSeg>& out_segs, std::vector<BArc>& out_arcs);

static double windowed_distance(Vec2 a, Vec2 b, const Shape& s) {
    if (in_windowed_polygon(a, s) || in_windowed_polygon(b, s)) return 0.0;
    std::vector<BSeg> edges;
    std::vector<BArc> arcs;
    shape_boundary(s, edges, arcs);
    double best = 1e300;
    for (const auto& e : edges) best = std::min(best, dist_segment_segment(a, b, e.a, e.b));
    return best;
}

double dist_point_shape(Vec2 p, const Shape& s) {
    if (windows_may_touch(s)) return windowed_distance(p, p, s);
    double d = dist_point_solid(p, s);
    if (s.holes.empty()) return d;
    if (s.holes.size() == 1) return std::max(d, point_interior_depth(p, s.holes[0]));
    std::vector<std::size_t> inside;
    for (std::size_t k = 0; k < s.holes.size(); ++k)
        if (point_interior_depth(p, s.holes[k]) > 0.0) inside.push_back(k);
    if (inside.empty()) return d;
    const std::vector<std::size_t> comp = hole_component(s.holes, inside);
    if (comp.size() == 1) return std::max(d, point_interior_depth(p, s.holes[comp[0]]));
    std::vector<BSeg> segs;
    std::vector<BArc> arcs;
    exposed_hole_boundary(s.holes, comp, segs, arcs);
    double best = 1e300;
    for (const auto& seg : segs) best = std::min(best, dist_point_segment(p, seg.a, seg.b));
    for (const auto& arc : arcs) best = std::min(best, dist_point_arc(p, arc));
    return best < 1e299 ? std::max(d, best) : d;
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
    if (windows_may_touch(s)) return windowed_distance(a, b, s);
    double d = dist_segment_solid(a, b, s);
    if (s.holes.empty()) return d;
    if (s.holes.size() == 1) return std::max(d, segment_interior_depth(a, b, s.holes[0]));
    // Degenerate zero-length segment reduces directly to point distance.
    if (a.x == b.x && a.y == b.y) return dist_point_shape(a, s);
    // Check whether [a, b] lies strictly inside the union of holes.
    std::vector<std::size_t> seeds;
    auto in_any_hole = [&](Vec2 p) {
        bool ok = false;
        for (std::size_t k = 0; k < s.holes.size(); ++k)
            if (point_interior_depth(p, s.holes[k]) > 0.0) {
                ok = true;
                seeds.push_back(k);
            }
        return ok;
    };
    if (!in_any_hole(a) || !in_any_hole(b)) return d;
    const std::vector<std::size_t> comp = hole_component(s.holes, seeds);
    if (comp.size() == 1) return std::max(d, segment_interior_depth(a, b, s.holes[comp[0]]));
    std::vector<double> ts{0.0, 1.0};
    for (std::size_t k : comp) seg_splits_against_solid(a, b, s.holes[k], ts);
    sort_dedup(ts);
    const Vec2 ab = b - a;
    auto in_comp_hole = [&](Vec2 p) {
        for (std::size_t k : comp)
            if (point_interior_depth(p, s.holes[k]) > 0.0) return true;
        return false;
    };
    for (std::size_t i = 0; i < ts.size(); ++i)
        if (!in_comp_hole(a + ab * ts[i])) return d;
    for (std::size_t i = 0; i + 1 < ts.size(); ++i)
        if (!in_comp_hole(a + ab * (0.5 * (ts[i] + ts[i + 1])))) return d;
    // Entire segment lies strictly inside the union of `comp`: measure distance to its exposed boundary.
    std::vector<BSeg> segs;
    std::vector<BArc> arcs;
    exposed_hole_boundary(s.holes, comp, segs, arcs);
    double best = 1e300;
    for (const auto& seg : segs) best = std::min(best, dist_segment_segment(a, b, seg.a, seg.b));
    for (const auto& arc : arcs) best = std::min(best, dist_segment_arc(a, b, arc));
    return best < 1e299 ? std::max(d, best) : d;
}

static double dist_point_segment_sq(Vec2 p, Vec2 a, Vec2 b) {
    if (projection_extent(p, a, b) >= kProjectionLimit) {
        const double d = dist_point_segment(p, a, b);
        return d * d;
    }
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
            const double d2 = std::min(std::min(dist_point_segment_sq(a, s.a, s.b), dist_point_segment_sq(b, s.a, s.b)),
                                       std::min(dist_point_segment_sq(s.a, a, b), dist_point_segment_sq(s.b, a, b)));
            return sq_closer_than(d2, s.r, limit, a, b, s);
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = s.pts.size();
            if (n == 0) return false;
            if (n >= 3 && (point_in_polygon(a, s.pts) || point_in_polygon(b, s.pts))) return true;
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 p0 = s.pts[i], p1 = s.pts[(i + 1) % n];
                if (segments_intersect(a, b, p0, p1)) return true;
                const double d2 = std::min(std::min(dist_point_segment_sq(a, p0, p1), dist_point_segment_sq(b, p0, p1)),
                                           std::min(dist_point_segment_sq(p0, a, b), dist_point_segment_sq(p1, a, b)));
                if (sq_closer_than(d2, 0.0, limit, a, b, s)) return true;
            }
            return false;
        }
    }
    return false;
}

// Decompose the boundary of a (possibly punctured) shape into exact exposed segments and arcs:
// outer boundary pieces not strictly inside any hole, plus exposed hole-union boundary pieces
// that lie inside or on the outer shape.
static void shape_boundary(const Shape& s, std::vector<BSeg>& out_segs, std::vector<BArc>& out_arcs) {
    const auto first_edge = out_segs.size();
    auto in_any_hole = [&](Vec2 p) {
        for (const auto& h : s.holes)
            if (point_interior_depth(p, h) > kZeroGap) return true;
        return false;
    };
    std::vector<BSeg> osegs;
    std::vector<BArc> oarcs;
    solid_boundary(s, osegs, oarcs);
    if (s.holes.empty()) {
        out_segs.insert(out_segs.end(), osegs.begin(), osegs.end());
        out_arcs.insert(out_arcs.end(), oarcs.begin(), oarcs.end());
        return;
    }
    for (const auto& seg : osegs) {
        std::vector<double> ts{0.0, 1.0};
        for (const auto& h : s.holes) seg_splits_against_solid(seg.a, seg.b, h, ts);
        sort_dedup(ts);
        const Vec2 d = seg.b - seg.a;
        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            const Vec2 mid = seg.a + d * (0.5 * (ts[i] + ts[i + 1]));
            if (!in_any_hole(mid)) out_segs.push_back({seg.a + d * ts[i], seg.a + d * ts[i + 1]});
        }
    }
    for (const auto& arc : oarcs) {
        std::vector<double> angs{arc.a0, arc.a1};
        for (const auto& h : s.holes) arc_splits_against_solid(arc, h, angs);
        sort_dedup(angs);
        if (arc.full && angs.size() == 2) {
            if (!in_any_hole(arc_pt(arc, arc.a0 + kPi))) out_arcs.push_back(arc);
            continue;
        }
        for (std::size_t i = 0; i + 1 < angs.size(); ++i) {
            const double mid = 0.5 * (angs[i] + angs[i + 1]);
            if (!in_any_hole(arc_pt(arc, mid))) out_arcs.push_back({arc.c, arc.r, angs[i], angs[i + 1], false});
        }
    }
    std::vector<BSeg> hsegs;
    std::vector<BArc> harcs;
    exposed_hole_boundary(s.holes, {}, hsegs, harcs);
    for (const auto& seg : hsegs) {
        std::vector<double> ts{0.0, 1.0};
        seg_splits_against_solid(seg.a, seg.b, s, ts);
        sort_dedup(ts);
        const Vec2 d = seg.b - seg.a;
        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            const Vec2 mid = seg.a + d * (0.5 * (ts[i] + ts[i + 1]));
            if (dist_point_solid(mid, s) <= kZeroGap) out_segs.push_back({seg.a + d * ts[i], seg.a + d * ts[i + 1]});
        }
    }
    if (windows_may_touch(s)) {
        // The splits above make the neighbours constant along each open edge.
        // Test both sides so that reversed or duplicate rings give the same answer.
        auto hidden = [&](BSeg edge) {
            const Vec2 d = edge.b - edge.a;
            const double length = norm(d);
            if (length <= kZeroGap) return true;
            const Vec2 step = Vec2{-d.y, d.x} * (2 * kZeroGap / length);
            const Vec2 mid = (edge.a + edge.b) * 0.5;
            return in_windowed_polygon(mid + step, s) == in_windowed_polygon(mid - step, s);
        };
        out_segs.erase(std::remove_if(out_segs.begin() + static_cast<std::ptrdiff_t>(first_edge),
                                      out_segs.end(), hidden), out_segs.end());
    }
    for (const auto& arc : harcs) {
        std::vector<double> angs{arc.a0, arc.a1};
        arc_splits_against_solid(arc, s, angs);
        sort_dedup(angs);
        if (arc.full && angs.size() == 2) {
            if (dist_point_solid(arc_pt(arc, arc.a0 + kPi), s) <= kZeroGap) out_arcs.push_back(arc);
            continue;
        }
        for (std::size_t i = 0; i + 1 < angs.size(); ++i) {
            const double mid = 0.5 * (angs[i] + angs[i + 1]);
            if (dist_point_solid(arc_pt(arc, mid), s) <= kZeroGap) out_arcs.push_back({arc.c, arc.r, angs[i], angs[i + 1], false});
        }
    }
}

static bool boundary_hits_shape(const std::vector<BSeg>& segs, const std::vector<BArc>& arcs, const Shape& dst) {
    for (const auto& seg : segs)
        if (point_in_shape(seg.a, dst) || point_in_shape(seg.b, dst) || point_in_shape((seg.a + seg.b) * 0.5, dst)) return true;
    for (const auto& arc : arcs) {
        const double mid = 0.5 * (arc.a0 + arc.a1);
        if (point_in_shape(arc_pt(arc, arc.a0), dst) || point_in_shape(arc_pt(arc, mid), dst)) return true;
    }
    return false;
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
                    std::vector<BSeg> tsegs;
                    std::vector<BArc> tarcs;
                    shape_boundary(t, tsegs, tarcs);
                    if (boundary_hits_shape(tsegs, tarcs, s)) return 0.0;
                }
                double best = 1e300;
                for (std::size_t i = 0; i < n; ++i) best = std::min(best, dist_segment_shape(s.pts[i], s.pts[(i + 1) % n], t));
                return best;
            }
        }
        return 1e300;
    }
    // Both shapes have holes: compare exact exposed boundaries (segments and circular arcs).
    if ((s.kind == Shape::Kind::Polygon && s.pts.empty()) || (t.kind == Shape::Kind::Polygon && t.pts.empty())) return 1e300;
    std::vector<BSeg> ssegs, tsegs;
    std::vector<BArc> sarcs, tarcs;
    shape_boundary(s, ssegs, sarcs);
    shape_boundary(t, tsegs, tarcs);
    if (boundary_hits_shape(ssegs, sarcs, t) || boundary_hits_shape(tsegs, tarcs, s)) return 0.0;
    double best = 1e300;
    for (const auto& a : ssegs) {
        for (const auto& b : tsegs) best = std::min(best, dist_segment_segment(a.a, a.b, b.a, b.b));
        for (const auto& b : tarcs) best = std::min(best, dist_segment_arc(a.a, a.b, b));
        if (best == 0.0) return 0.0;
    }
    for (const auto& a : sarcs) {
        for (const auto& b : tsegs) best = std::min(best, dist_segment_arc(b.a, b.b, a));
        for (const auto& b : tarcs) best = std::min(best, dist_arc_arc(a, b));
        if (best == 0.0) return 0.0;
    }
    return best;
}

bool shapes_connect(const Shape& s, const Shape& t) {
    auto round_meets = [](const Shape& round, const Shape& other) {
        const double limit = round.r > kZeroGap ? round.r - kZeroGap : round.r;
        if (round.kind == Shape::Kind::Circle) return dist_point_shape(round.a, other) < limit;
        return dist_segment_shape(round.a, round.b, other) < limit;
    };
    const bool s_round =
        s.holes.empty() && (s.kind == Shape::Kind::Circle || s.kind == Shape::Kind::Capsule) && s.r > 0.0;
    const bool t_round =
        t.holes.empty() && (t.kind == Shape::Kind::Circle || t.kind == Shape::Kind::Capsule) && t.r > 0.0;
    if (s_round) return round_meets(s, t);
    if (t_round) return round_meets(t, s);
    return dist_shape_shape(s, t) <= kZeroGap;
}

}  // namespace kr
