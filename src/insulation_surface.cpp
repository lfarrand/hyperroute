// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "insulation_surface.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <queue>
#include <tuple>
#include <utility>

#include "board_shapes.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::detail {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kFreeTol = 1e-4;  // 0.1 nm boundary tolerance for free-space predicates.

double norm_angle(double a) {
    a = std::fmod(a, kTwoPi);
    if (a < 0.0) a += kTwoPi;
    return a;
}

double shortest_angle_diff(double a, double b) {
    double d = std::fmod(b - a, kTwoPi);
    if (d > kPi) d -= kTwoPi;
    if (d < -kPi) d += kTwoPi;
    return d;
}

// Return whether angle theta lies on arc [start_angle, start_angle + sweep].
bool angle_on_arc(double theta, const BoardSurfaceModel::ArcPiece& arc, double tol_rad = 1e-5) {
    if (arc.full_circle) return true;
    const double sweep = arc.sweep;
    if (sweep >= 0.0) {
        const double d = norm_angle(theta - arc.start_angle);
        return d <= sweep + tol_rad || d >= kTwoPi - tol_rad;
    }
    const double d = norm_angle(arc.start_angle - theta);
    return d <= -sweep + tol_rad || d >= kTwoPi - tol_rad;
}

Vec2 point_on_circle(Vec2 center, double r, double theta) {
    return {center.x + r * std::cos(theta), center.y + r * std::sin(theta)};
}

// Compute exact circle center, radius, start angle and signed sweep through mid.
bool edge_to_arc(const BoardEdge& e, BoardSurfaceModel::ArcPiece& out) {
    if (!e.mid) return false;
    const Vec2 u = *e.mid - e.a;
    const Vec2 v = e.b - e.a;
    const double det = 2.0 * cross(u, v);
    if (std::abs(det) <= 1e-12) return false;
    const Vec2 offset{(dot(u, u) * v.y - dot(v, v) * u.y) / det,
                      (dot(v, v) * u.x - dot(u, u) * v.x) / det};
    const Vec2 c = e.a + offset;
    const double r = norm(e.a - c);
    if (!(r > 1e-3) || !std::isfinite(r)) return false;
    const double a0 = std::atan2(e.a.y - c.y, e.a.x - c.x);
    const double am = std::atan2(e.mid->y - c.y, e.mid->x - c.x);
    const double a1 = std::atan2(e.b.y - c.y, e.b.x - c.x);
    const double ccw_m = norm_angle(am - a0);
    const double ccw_1 = norm_angle(a1 - a0);
    double sweep = 0.0;
    if (ccw_m < ccw_1) {
        sweep = ccw_1;
    } else {
        sweep = ccw_1 - kTwoPi;
    }
    out.center = c;
    out.radius = r;
    out.start_angle = a0;
    out.sweep = sweep;
    out.full_circle = false;
    out.concave = false;
    return true;
}

std::vector<Vec2> sample_arc(const BoardSurfaceModel::ArcPiece& arc, double max_sagitta) {
    const int n = arc_chord_count(arc.radius, arc.sweep, max_sagitta, 2);
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(n) + 1);
    for (int i = 0; i <= n; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(n);
        pts.push_back(point_on_circle(arc.center, arc.radius, arc.start_angle + arc.sweep * t));
    }
    return pts;
}

double signed_area(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double a2 = 0.0;
    const Vec2 o = poly.front();
    for (std::size_t i = 0; i < poly.size(); ++i) {
        a2 += cross(poly[i] - o, poly[(i + 1) % poly.size()] - o);
    }
    return 0.5 * a2;
}

// ---------------------------------------------------------------------------
// Exact closest-point geometry
// ---------------------------------------------------------------------------

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 <= 1e-24) return a;
    const double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return a + ab * t;
}

bool segment_line_intersection(Vec2 a, Vec2 b, Vec2 c, Vec2 d, Vec2& out) {
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double denom = cross(r, s);
    if (std::abs(denom) <= 1e-18) return false;
    const double t = cross(c - a, s) / denom;
    const double u = cross(c - a, r) / denom;
    if (t >= -1e-9 && t <= 1.0 + 1e-9 && u >= -1e-9 && u <= 1.0 + 1e-9) {
        out = a + r * std::clamp(t, 0.0, 1.0);
        return true;
    }
    return false;
}

double closest_points_segment_segment(Vec2 a, Vec2 b, Vec2 c, Vec2 d, Vec2& out_ab, Vec2& out_cd) {
    if (segments_intersect(a, b, c, d)) {
        Vec2 hit;
        if (segment_line_intersection(a, b, c, d, hit)) {
            out_ab = out_cd = hit;
            return 0.0;
        }
        // Collinear overlapping segments: take midpoint of overlap interval.
        const Vec2 dir = b - a;
        const double len = norm(dir);
        if (len > 1e-12) {
            const Vec2 u = dir * (1.0 / len);
            double tc = dot(c - a, u), td = dot(d - a, u);
            if (tc > td) std::swap(tc, td);
            const double lo = std::max(0.0, tc);
            const double hi = std::min(len, td);
            out_ab = out_cd = a + u * (0.5 * (lo + hi));
            return 0.0;
        }
        out_ab = out_cd = a;
        return 0.0;
    }

    // Parallel non-collinear segments with overlapping projection: pick centered pair.
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double lr = norm(r);
    const double ls = norm(s);
    if (lr > 1e-12 && ls > 1e-12 && std::abs(cross(r, s)) <= 1e-10 * lr * ls) {
        const Vec2 u = r * (1.0 / lr);
        double tc = dot(c - a, u), td = dot(d - a, u);
        if (tc > td) std::swap(tc, td);
        const double lo = std::max(0.0, tc);
        const double hi = std::min(lr, td);
        if (lo <= hi + 1e-9) {
            const double mid = 0.5 * (lo + hi);
            out_ab = a + u * mid;
            out_cd = closest_point_on_segment(out_ab, c, d);
            return norm(out_cd - out_ab);
        }
    }

    double best = kInf;
    auto consider = [&](Vec2 p1, Vec2 p2) {
        const double d_val = norm(p2 - p1);
        if (d_val < best) {
            best = d_val;
            out_ab = p1;
            out_cd = p2;
        }
    };
    consider(a, closest_point_on_segment(a, c, d));
    consider(b, closest_point_on_segment(b, c, d));
    consider(closest_point_on_segment(c, a, b), c);
    consider(closest_point_on_segment(d, a, b), d);
    return best;
}

double closest_point_on_raw_shape(Vec2 p, const Shape& s, Vec2& out_pt) {
    if (s.kind == Shape::Kind::Circle) {
        const Vec2 d = p - s.a;
        const double len = norm(d);
        if (len <= s.r) {
            out_pt = p;
            return 0.0;
        }
        out_pt = s.a + d * (s.r / len);
        return len - s.r;
    }
    if (s.kind == Shape::Kind::Capsule) {
        const Vec2 q = closest_point_on_segment(p, s.a, s.b);
        const Vec2 d = p - q;
        const double len = norm(d);
        if (len <= s.r) {
            out_pt = p;
            return 0.0;
        }
        out_pt = q + d * (s.r / len);
        return len - s.r;
    }
    if (s.pts.empty()) {
        out_pt = p;
        return kInf;
    }
    if (point_in_polygon(p, s.pts)) {
        out_pt = p;
        return 0.0;
    }
    double best = kInf;
    for (std::size_t i = 0; i < s.pts.size(); ++i) {
        const Vec2 q = closest_point_on_segment(p, s.pts[i], s.pts[(i + 1) % s.pts.size()]);
        const double d = norm(p - q);
        if (d < best) {
            best = d;
            out_pt = q;
        }
    }
    return best;
}

double closest_point_on_shape(Vec2 p, const Shape& s, double grow, Vec2& out_pt) {
    Vec2 raw{};
    const double d = closest_point_on_raw_shape(p, s, raw);
    if (d <= grow) {
        out_pt = p;
        return 0.0;
    }
    if (grow > 0.0 && d > 1e-18) {
        out_pt = raw + (p - raw) * (grow / d);
        return d - grow;
    }
    out_pt = raw;
    return d;
}

double raw_closest_points_shape_shape(const Shape& a, const Shape& b, Vec2& out_a, Vec2& out_b) {
    if (a.kind == Shape::Kind::Circle && b.kind == Shape::Kind::Circle) {
        const Vec2 d = b.a - a.a;
        const double len = norm(d);
        if (len <= a.r + b.r) {
            out_a = out_b = (len > 1e-18) ? (a.a + d * (a.r / (a.r + b.r))) : a.a;
            return 0.0;
        }
        const Vec2 u = d * (1.0 / len);
        out_a = a.a + u * a.r;
        out_b = b.a - u * b.r;
        return len - a.r - b.r;
    }
    if (a.kind == Shape::Kind::Circle) {
        Vec2 pb{};
        const double db = closest_point_on_raw_shape(a.a, b, pb);
        if (db <= a.r) {
            out_a = out_b = pb;
            return 0.0;
        }
        const Vec2 u = (pb - a.a) * (1.0 / db);
        out_a = a.a + u * a.r;
        out_b = pb;
        return db - a.r;
    }
    if (b.kind == Shape::Kind::Circle) {
        return raw_closest_points_shape_shape(b, a, out_b, out_a);
    }
    if (a.kind == Shape::Kind::Capsule && b.kind == Shape::Kind::Capsule) {
        Vec2 pa{}, pb{};
        const double d = closest_points_segment_segment(a.a, a.b, b.a, b.b, pa, pb);
        if (d <= a.r + b.r) {
            out_a = out_b = (pa + pb) * 0.5;
            return 0.0;
        }
        const Vec2 u = (pb - pa) * (1.0 / d);
        out_a = pa + u * a.r;
        out_b = pb - u * b.r;
        return d - a.r - b.r;
    }
    if (a.kind == Shape::Kind::Capsule && b.kind == Shape::Kind::Polygon) {
        if (point_in_polygon(a.a, b.pts)) {
            out_a = out_b = a.a;
            return 0.0;
        }
        if (point_in_polygon(a.b, b.pts)) {
            out_a = out_b = a.b;
            return 0.0;
        }
        double best = kInf;
        Vec2 best_pa{}, best_pb{};
        for (std::size_t i = 0; i < b.pts.size(); ++i) {
            Vec2 pa{}, pb{};
            const double d = closest_points_segment_segment(a.a, a.b, b.pts[i], b.pts[(i + 1) % b.pts.size()], pa, pb);
            if (d < best) {
                best = d;
                best_pa = pa;
                best_pb = pb;
            }
        }
        if (best <= a.r) {
            out_a = out_b = best_pb;
            return 0.0;
        }
        const Vec2 u = (best_pb - best_pa) * (1.0 / best);
        out_a = best_pa + u * a.r;
        out_b = best_pb;
        return best - a.r;
    }
    if (a.kind == Shape::Kind::Polygon && b.kind == Shape::Kind::Capsule) {
        return raw_closest_points_shape_shape(b, a, out_b, out_a);
    }
    // Polygon - Polygon
    for (const Vec2 p : a.pts) {
        if (point_in_polygon(p, b.pts)) {
            out_a = out_b = p;
            return 0.0;
        }
    }
    for (const Vec2 p : b.pts) {
        if (point_in_polygon(p, a.pts)) {
            out_a = out_b = p;
            return 0.0;
        }
    }
    double best = kInf;
    for (std::size_t i = 0; i < a.pts.size(); ++i) {
        const Vec2 a0 = a.pts[i], a1 = a.pts[(i + 1) % a.pts.size()];
        for (std::size_t j = 0; j < b.pts.size(); ++j) {
            const Vec2 b0 = b.pts[j], b1 = b.pts[(j + 1) % b.pts.size()];
            Vec2 pa{}, pb{};
            const double d = closest_points_segment_segment(a0, a1, b0, b1, pa, pb);
            if (d < best) {
                best = d;
                out_a = pa;
                out_b = pb;
            }
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Polygon & Edge.Cuts topology helpers
// ---------------------------------------------------------------------------

bool has_number(const KiCadSExpr* field, std::size_t index) {
    if (!field || field->size() <= index || field->items[index].is_list) return false;
    const auto& text = field->items[index].atom;
    double value = 0.0;
    const auto [end, error] = kr::from_chars_double(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() && std::isfinite(value);
}

struct ParsedHole {
    Vec2 size_um{};
    bool oval = false;
};

std::optional<ParsedHole> parse_npth_hole(const KiCadPad& pad, const KiCadSExpr* node) {
    ParsedHole hole{{pad.drill_um, pad.drill_um}, false};
    if (const auto* drill = node ? node->find("drill") : nullptr) {
        hole.oval = drill->size() >= 2 && drill->atom_at(1) == "oval";
        const std::size_t x = hole.oval ? 2 : 1;
        if (!has_number(drill, x)) return std::nullopt;
        hole.size_um.x = hole.size_um.y = drill->number_at(x) * 1000.0;
        if (drill->size() > x + 1 && !drill->items[x + 1].is_list) {
            if (!hole.oval || !has_number(drill, x + 1)) return std::nullopt;
            hole.size_um.y = drill->number_at(x + 1) * 1000.0;
        }
    }
    if (!(hole.size_um.x > 0.0) || !(hole.size_um.y > 0.0)) return std::nullopt;
    return hole;
}

bool edges_properly_intersect(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    if (!segments_intersect(a, b, c, d)) return false;
    // Allow touching at shared endpoints.
    if (norm(a - c) <= 1e-3 || norm(a - d) <= 1e-3 || norm(b - c) <= 1e-3 || norm(b - d) <= 1e-3) {
        // Check if collinear overlap beyond shared endpoint.
        const Vec2 r = b - a, s = d - c;
        const double lr = norm(r), ls = norm(s);
        if (lr > 1e-9 && ls > 1e-9 && std::abs(cross(r, s)) <= 1e-9 * lr * ls) {
            const Vec2 u = r * (1.0 / lr);
            double tc = dot(c - a, u), td = dot(d - a, u);
            if (tc > td) std::swap(tc, td);
            return std::min(lr, td) - std::max(0.0, tc) > 1e-3;
        }
        return false;
    }
    return true;
}

bool polygon_self_intersects(const std::vector<Vec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3) return true;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = poly[i], b = poly[(i + 1) % n];
        for (std::size_t j = i + 2; j < n; ++j) {
            if (i == 0 && j + 1 == n) continue;
            if (edges_properly_intersect(a, b, poly[j], poly[(j + 1) % n])) return true;
        }
    }
    return false;
}

bool polygons_intersect(const std::vector<Vec2>& p, const std::vector<Vec2>& q) {
    for (std::size_t i = 0; i < p.size(); ++i) {
        for (std::size_t j = 0; j < q.size(); ++j) {
            if (segments_intersect(p[i], p[(i + 1) % p.size()], q[j], q[(j + 1) % q.size()])) return true;
        }
    }
    return false;
}

bool is_polygon_convex(const std::vector<Vec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3) return false;
    int sign = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 u = poly[(i + 1) % n] - poly[i];
        const Vec2 v = poly[(i + 2) % n] - poly[(i + 1) % n];
        const double c = cross(u, v);
        if (std::abs(c) <= 1e-6 * norm(u) * norm(v)) continue;
        const int s = c > 0.0 ? 1 : -1;
        if (sign == 0) sign = s;
        else if (sign != s) return false;
    }
    return sign != 0;
}

// Ray from origin `o` in unit direction `dir` against segment (a, b). Returns t > eps or +inf.
double ray_segment_hit(Vec2 o, Vec2 dir, Vec2 a, Vec2 b) {
    const Vec2 s = b - a;
    const double denom = cross(dir, s);
    if (std::abs(denom) <= 1e-12) return kInf;
    const double t = cross(a - o, s) / denom;
    const double u = cross(a - o, dir) / denom;
    if (t > 1e-4 && u >= -1e-9 && u <= 1.0 + 1e-9) return t;
    return kInf;
}

// Estimate local slot width range [min_w, max_w] for a polygonal cutout.
void compute_polygon_cutout_widths(const std::vector<Vec2>& poly, double& out_min_w, double& out_max_w) {
    out_min_w = kInf;
    out_max_w = 0.0;
    const std::size_t n = poly.size();
    if (n < 3) return;

    // Exact rectangle check (4 vertices, 4 right angles).
    if (n == 4) {
        bool rect = true;
        for (std::size_t i = 0; i < 4; ++i) {
            const Vec2 u = poly[(i + 1) % 4] - poly[i];
            const Vec2 v = poly[(i + 2) % 4] - poly[(i + 1) % 4];
            const double lu = norm(u), lv = norm(v);
            if (!(lu > 1e-3) || !(lv > 1e-3) || std::abs(dot(u, v)) > 1e-3 * lu * lv) {
                rect = false;
                break;
            }
        }
        if (rect) {
            const double w = std::min(norm(poly[1] - poly[0]), norm(poly[2] - poly[1]));
            out_min_w = out_max_w = w;
            return;
        }
    }

    const double area = signed_area(poly);
    const double orient = area >= 0.0 ? 1.0 : -1.0;

    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = poly[i], b = poly[(i + 1) % n];
        const Vec2 e = b - a;
        const double len = norm(e);
        if (len <= 1e-3) continue;
        // Inward unit normal: left of e for positive signed area, right for negative.
        const Vec2 inward = orient > 0.0 ? Vec2{-e.y / len, e.x / len} : Vec2{e.y / len, -e.x / len};
        for (const double frac : {0.25, 0.5, 0.75}) {
            const Vec2 origin = a + e * frac;
            double nearest = kInf;
            for (std::size_t j = 0; j < n; ++j) {
                if (j == i) continue;
                nearest = std::min(nearest, ray_segment_hit(origin, inward, poly[j], poly[(j + 1) % n]));
            }
            if (!std::isfinite(nearest)) continue;
            const Vec2 mid = origin + inward * (0.5 * nearest);
            const double diam = 2.0 * dist_point_polyline_closed(mid, poly);
            if (diam > 1e-6) {
                out_min_w = std::min(out_min_w, diam);
                out_max_w = std::max(out_max_w, diam);
            }
        }
    }
    if (!std::isfinite(out_min_w)) {
        out_min_w = out_max_w = 0.0;
    }
}

}  // namespace

Shape opening_to_shape(const BoardSurfaceModel::Opening& op) {
    if (op.kind == BoardSurfaceModel::Opening::Kind::Circle) return Shape::circle(op.a, op.r);
    if (op.kind == BoardSurfaceModel::Opening::Kind::Capsule) return Shape::capsule(op.a, op.b, op.r);
    return Shape::polygon(op.poly);
}

namespace {

bool openings_overlap(const BoardSurfaceModel::Opening& a, const BoardSurfaceModel::Opening& b) {
    if (a.bbox.x1 < b.bbox.x0 - kZeroGap || b.bbox.x1 < a.bbox.x0 - kZeroGap ||
        a.bbox.y1 < b.bbox.y0 - kZeroGap || b.bbox.y1 < a.bbox.y0 - kZeroGap) {
        return false;
    }
    return dist_shape_shape(opening_to_shape(a), opening_to_shape(b)) <= kZeroGap;
}

bool point_strictly_inside_opening(Vec2 p, const BoardSurfaceModel::Opening& op, double tol = kFreeTol) {
    if (p.x < op.bbox.x0 - tol || p.x > op.bbox.x1 + tol || p.y < op.bbox.y0 - tol || p.y > op.bbox.y1 + tol) {
        return false;
    }
    if (op.kind == BoardSurfaceModel::Opening::Kind::Circle) {
        return norm(p - op.a) < op.r - tol;
    }
    if (op.kind == BoardSurfaceModel::Opening::Kind::Capsule) {
        return dist_point_segment(p, op.a, op.b) < op.r - tol;
    }
    return point_in_polygon(p, op.poly) && dist_point_polyline_closed(p, op.poly) > tol;
}

bool point_inside_or_on_outer(Vec2 p, const BoardSurfaceModel& model, double tol = kFreeTol) {
    if (p.x < model.outer_bbox.x0 - tol || p.x > model.outer_bbox.x1 + tol ||
        p.y < model.outer_bbox.y0 - tol || p.y > model.outer_bbox.y1 + tol) {
        return false;
    }
    if (dist_point_polyline_closed(p, model.outer_poly) <= tol) return true;
    return point_in_polygon(p, model.outer_poly);
}

// Check if outer outline has a concave exterior notch narrower than min_slot_width_um.
bool outer_has_narrow_notch(const BoardSurfaceModel& model, double min_slot_width_um) {
    if (model.outer_is_convex || !(min_slot_width_um > 0.0)) return false;
    const auto& poly = model.outer_poly;
    const std::size_t n = poly.size();
    const double area = signed_area(poly);
    const double orient = area >= 0.0 ? 1.0 : -1.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = poly[i], b = poly[(i + 1) % n];
        const Vec2 e = b - a;
        const double len = norm(e);
        if (len <= 1e-3) continue;
        // Outward normal points into exterior air.
        const Vec2 outward = orient > 0.0 ? Vec2{e.y / len, -e.x / len} : Vec2{-e.y / len, e.x / len};
        for (const double frac : {0.25, 0.5, 0.75}) {
            const Vec2 origin = a + e * frac;
            double nearest = kInf;
            for (std::size_t j = 0; j < n; ++j) {
                if (j == i) continue;
                nearest = std::min(nearest, ray_segment_hit(origin, outward, poly[j], poly[(j + 1) % n]));
            }
            if (nearest < min_slot_width_um - kZeroGap) {
                const Vec2 mid = origin + outward * (0.5 * nearest);
                if (!point_in_polygon(mid, poly)) return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Visibility-tangent graph for exact shortest surface paths
// ---------------------------------------------------------------------------

struct CircleObstacle {
    Vec2 center{};
    double radius = 0.0;
    double start_angle = 0.0;
    double sweep = 0.0;
    bool full_circle = false;
    int opening_index = -1;  // -1 if from outer outline concave arc
};

struct ActiveSurface {
    const BoardSurfaceModel* model = nullptr;
    std::vector<const BoardSurfaceModel::Opening*> active_openings;
    std::vector<Vec2> reflex_vertices;
    std::vector<CircleObstacle> circles;

    bool point_free(Vec2 p) const {
        if (!point_inside_or_on_outer(p, *model, kFreeTol)) return false;
        for (const auto* op : active_openings) {
            if (point_strictly_inside_opening(p, *op, kFreeTol)) return false;
        }
        return true;
    }

    bool segment_free(Vec2 p, Vec2 q) const {
        const Vec2 d = q - p;
        const double len = norm(d);
        if (len <= 1e-9) return point_free(p);
        Box seg_box;
        seg_box.add(p);
        seg_box.add(q);

        // Exact circle and capsule opening rejection.
        for (const auto* op : active_openings) {
            if (seg_box.x1 < op->bbox.x0 - kFreeTol || op->bbox.x1 < seg_box.x0 - kFreeTol ||
                seg_box.y1 < op->bbox.y0 - kFreeTol || op->bbox.y1 < seg_box.y0 - kFreeTol) {
                continue;
            }
            if (op->kind == BoardSurfaceModel::Opening::Kind::Circle) {
                if (dist_point_segment(op->a, p, q) < op->r - kFreeTol) return false;
            } else if (op->kind == BoardSurfaceModel::Opening::Kind::Capsule) {
                if (dist_segment_segment(p, q, op->a, op->b) < op->r - kFreeTol) return false;
            }
        }

        // Collect all intersection/touch parameters t in [0, 1] along segment pq.
        std::vector<double> ts;
        ts.reserve(32);
        ts.push_back(0.0);
        ts.push_back(1.0);

        auto collect_poly_cuts = [&](const std::vector<Vec2>& poly) {
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 a = poly[i], b = poly[(i + 1) % n];
                if (!segments_intersect(p, q, a, b)) continue;
                const Vec2 s = b - a;
                const double denom = cross(d, s);
                if (std::abs(denom) > 1e-18) {
                    const double t = std::clamp(cross(a - p, s) / denom, 0.0, 1.0);
                    ts.push_back(t);
                } else {
                    // Collinear overlap: add projections of a and b onto pq.
                    const double ta = std::clamp(dot(a - p, d) / (len * len), 0.0, 1.0);
                    const double tb = std::clamp(dot(b - p, d) / (len * len), 0.0, 1.0);
                    ts.push_back(ta);
                    ts.push_back(tb);
                }
            }
        };

        collect_poly_cuts(model->outer_poly);
        for (const auto* op : active_openings) {
            if (op->kind != BoardSurfaceModel::Opening::Kind::Polygon) continue;
            if (seg_box.x1 < op->bbox.x0 - kFreeTol || op->bbox.x1 < seg_box.x0 - kFreeTol ||
                seg_box.y1 < op->bbox.y0 - kFreeTol || op->bbox.y1 < seg_box.y0 - kFreeTol) {
                continue;
            }
            collect_poly_cuts(op->poly);
        }

        std::sort(ts.begin(), ts.end());
        std::size_t out_n = 0;
        for (const double t : ts) {
            if (out_n == 0 || t - ts[out_n - 1] > 1e-9) ts[out_n++] = t;
        }
        ts.resize(out_n);

        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            const double tm = 0.5 * (ts[i] + ts[i + 1]);
            if (!point_free(p + d * tm)) return false;
        }
        return true;
    }
};

ActiveSurface build_active_surface(const BoardSurfaceModel& model, double min_slot_width_um) {
    ActiveSurface surf;
    surf.model = &model;

    // Collect active openings (those with width >= min_slot_width_um).
    for (std::size_t oi = 0; oi < model.openings.size(); ++oi) {
        const auto& op = model.openings[oi];
        if (op.min_width_um + kZeroGap < min_slot_width_um) continue;
        surf.active_openings.push_back(&op);
        if (op.kind == BoardSurfaceModel::Opening::Kind::Circle) {
            surf.circles.push_back({op.a, op.r, 0.0, kTwoPi, true, static_cast<int>(oi)});
        } else if (op.kind == BoardSurfaceModel::Opening::Kind::Capsule) {
            const Vec2 axis = op.b - op.a;
            const double len = norm(axis);
            if (len > 1e-6) {
                const double ang_ab = std::atan2(axis.y, axis.x);
                // Semicircle at a faces away from b: [ang_ab + pi/2, ang_ab + 3*pi/2].
                surf.circles.push_back({op.a, op.r, norm_angle(ang_ab + 0.5 * kPi), kPi, false, static_cast<int>(oi)});
                // Semicircle at b faces away from a: [ang_ab - pi/2, ang_ab + pi/2].
                surf.circles.push_back({op.b, op.r, norm_angle(ang_ab - 0.5 * kPi), kPi, false, static_cast<int>(oi)});
            } else {
                surf.circles.push_back({op.a, op.r, 0.0, kTwoPi, true, static_cast<int>(oi)});
            }
        } else {
            // Polygon opening: convex corners of the cutout are reflex vertices of free space.
            const double area = signed_area(op.poly);
            const double orient = area >= 0.0 ? 1.0 : -1.0;
            const std::size_t n = op.poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 prev = op.poly[(i + n - 1) % n];
                const Vec2 cur = op.poly[i];
                const Vec2 next = op.poly[(i + 1) % n];
                const Vec2 u = cur - prev, v = next - cur;
                // Skip vertices that lie strictly on an already-tracked exact arc.
                bool on_arc_interior = false;
                for (const auto& arc : op.arcs) {
                    if (std::abs(norm(cur - arc.center) - arc.radius) <= 0.1) {
                        const Vec2 p0 = point_on_circle(arc.center, arc.radius, arc.start_angle);
                        const Vec2 p1 = point_on_circle(arc.center, arc.radius, arc.start_angle + arc.sweep);
                        if (norm(cur - p0) > 1e-2 && norm(cur - p1) > 1e-2) {
                            on_arc_interior = true;
                            break;
                        }
                    }
                }
                if (on_arc_interior) continue;
                if (orient * cross(u, v) > -1e-6 * norm(u) * norm(v)) {
                    surf.reflex_vertices.push_back(cur);
                }
            }
            for (const auto& arc : op.arcs) {
                if (!arc.concave) {
                    surf.circles.push_back({arc.center, arc.radius, arc.start_angle, arc.sweep, arc.full_circle,
                                            static_cast<int>(oi)});
                }
            }
        }
    }

    // Concave (reflex) vertices and concave arcs of the outer board outline.
    if (!model.outer_is_convex) {
        const double area = signed_area(model.outer_poly);
        const double orient = area >= 0.0 ? 1.0 : -1.0;
        const std::size_t n = model.outer_poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 prev = model.outer_poly[(i + n - 1) % n];
            const Vec2 cur = model.outer_poly[i];
            const Vec2 next = model.outer_poly[(i + 1) % n];
            const Vec2 u = cur - prev, v = next - cur;
            bool on_arc_interior = false;
            for (const auto& arc : model.outer_arcs) {
                if (arc.concave && std::abs(norm(cur - arc.center) - arc.radius) <= 0.1) {
                    const Vec2 p0 = point_on_circle(arc.center, arc.radius, arc.start_angle);
                    const Vec2 p1 = point_on_circle(arc.center, arc.radius, arc.start_angle + arc.sweep);
                    if (norm(cur - p0) > 1e-2 && norm(cur - p1) > 1e-2) {
                        on_arc_interior = true;
                        break;
                    }
                }
            }
            if (on_arc_interior) continue;
            // Reflex vertex of outer outline turns inward (opposite to boundary orientation).
            if (orient * cross(u, v) < -1e-6 * norm(u) * norm(v)) {
                surf.reflex_vertices.push_back(cur);
            }
        }
        for (const auto& arc : model.outer_arcs) {
            if (arc.concave) {
                surf.circles.push_back({arc.center, arc.radius, arc.start_angle, arc.sweep, arc.full_circle, -1});
            }
        }
    }

    return surf;
}

// Compute the 0 or 2 tangent points from external point `p` to circle (c, r).
int point_circle_tangents(Vec2 p, Vec2 c, double r, Vec2 out[2], double out_angle[2]) {
    const Vec2 d = p - c;
    const double dist = norm(d);
    if (dist <= r + 1e-6) return 0;
    const double base = std::atan2(d.y, d.x);
    const double alpha = std::acos(std::clamp(r / dist, -1.0, 1.0));
    out_angle[0] = norm_angle(base + alpha);
    out_angle[1] = norm_angle(base - alpha);
    out[0] = point_on_circle(c, r, out_angle[0]);
    out[1] = point_on_circle(c, r, out_angle[1]);
    return 2;
}

struct Bitangent {
    Vec2 p1{}, p2{};
    double a1 = 0.0, a2 = 0.0;
};

// Compute up to 4 bitangents (external + internal) between two circles.
int circle_circle_bitangents(Vec2 c1, double r1, Vec2 c2, double r2, Bitangent out[4]) {
    const Vec2 d = c2 - c1;
    const double dist = norm(d);
    if (dist <= 1e-6) return 0;
    const double base = std::atan2(d.y, d.x);
    int count = 0;
    // External bitangents: cos(alpha) = (r1 - r2) / dist.
    if (dist > std::abs(r1 - r2) + 1e-6) {
        const double alpha = std::acos(std::clamp((r1 - r2) / dist, -1.0, 1.0));
        for (const double sgn : {1.0, -1.0}) {
            const double th = norm_angle(base + sgn * alpha);
            out[count++] = {point_on_circle(c1, r1, th), point_on_circle(c2, r2, th), th, th};
        }
    }
    // Internal bitangents: cos(alpha) = (r1 + r2) / dist.
    if (dist > r1 + r2 + 1e-6) {
        const double alpha = std::acos(std::clamp((r1 + r2) / dist, -1.0, 1.0));
        for (const double sgn : {1.0, -1.0}) {
            const double th1 = norm_angle(base + sgn * alpha);
            const double th2 = norm_angle(th1 + kPi);
            out[count++] = {point_on_circle(c1, r1, th1), point_on_circle(c2, r2, th2), th1, th2};
        }
    }
    return count;
}

struct GraphNode {
    Vec2 pos{};
    int circle_idx = -1;  // >= 0 if placed on surf.circles[circle_idx]
    double angle = 0.0;
};

struct GraphEdge {
    int to = -1;
    double weight = 0.0;
    bool is_arc = false;
    int circle_idx = -1;
    double arc_start = 0.0;
    double arc_sweep = 0.0;
    // Endpoint metadata for edges incident to virtual START (0) or GOAL (1) nodes.
    Vec2 copper_pt{};
    const SurfaceCopper* copper = nullptr;
    Vec2 direct_end_pt{};
    const SurfaceCopper* direct_end_copper = nullptr;
};

struct SurfaceGraph {
    std::vector<GraphNode> nodes;
    std::vector<std::vector<GraphEdge>> adj;

    int add_node(Vec2 pos, int circle_idx = -1, double angle = 0.0) {
        const int id = static_cast<int>(nodes.size());
        nodes.push_back({pos, circle_idx, angle});
        adj.emplace_back();
        return id;
    }

    int find_or_add_circle_node(int circle_idx, double angle, Vec2 pos,
                                std::vector<std::vector<int>>& circle_nodes) {
        for (const int existing : circle_nodes[static_cast<std::size_t>(circle_idx)]) {
            if (std::abs(shortest_angle_diff(nodes[static_cast<std::size_t>(existing)].angle, angle)) <= 1e-6) {
                return existing;
            }
        }
        const int id = add_node(pos, circle_idx, norm_angle(angle));
        circle_nodes[static_cast<std::size_t>(circle_idx)].push_back(id);
        return id;
    }

    void add_undirected(int u, int v, double w) {
        adj[static_cast<std::size_t>(u)].push_back({v, w, false, -1, 0.0, 0.0, {}, nullptr, {}, nullptr});
        adj[static_cast<std::size_t>(v)].push_back({u, w, false, -1, 0.0, 0.0, {}, nullptr, {}, nullptr});
    }

    void add_arc_undirected(int u, int v, double w, int circle_idx, double a_u, double sweep_u_to_v) {
        adj[static_cast<std::size_t>(u)].push_back(
            {v, w, true, circle_idx, a_u, sweep_u_to_v, {}, nullptr, {}, nullptr});
        adj[static_cast<std::size_t>(v)].push_back(
            {u, w, true, circle_idx, norm_angle(a_u + sweep_u_to_v), -sweep_u_to_v, {}, nullptr, {}, nullptr});
    }
};

// Connect a copper item `c` to every obstacle vertex and obstacle circle tangent.
// If `from_start` is true, adds directed edges START(0) -> node; otherwise node -> GOAL(1).
void connect_copper_to_obstacles(const ActiveSurface& surf, SurfaceGraph& g,
                                 const SurfaceCopper& c, int endpoint_id, bool from_start,
                                 const std::vector<int>& vertex_ids,
                                 std::vector<std::vector<int>>& circle_nodes) {
    auto add_link = [&](int obs_id, Vec2 copper_pt, double dist) {
        if (from_start) {
            g.adj[static_cast<std::size_t>(endpoint_id)].push_back(
                {obs_id, dist, false, -1, 0.0, 0.0, copper_pt, &c, {}, nullptr});
        } else {
            g.adj[static_cast<std::size_t>(obs_id)].push_back(
                {endpoint_id, dist, false, -1, 0.0, 0.0, copper_pt, &c, {}, nullptr});
        }
    };

    // 1. Copper -> reflex vertices.
    for (std::size_t vi = 0; vi < surf.reflex_vertices.size(); ++vi) {
        const Vec2 v = surf.reflex_vertices[vi];
        Vec2 cp{};
        const double d = closest_point_on_shape(v, c.shape, c.grow, cp);
        if (surf.segment_free(cp, v)) {
            add_link(vertex_ids[vi], cp, d);
        }
    }

    // 2. Copper -> circular obstacles (exact transversality tangents).
    auto try_point_to_circle = [&](Vec2 origin, double offset_r, std::size_t ci) {
        const auto& circ = surf.circles[ci];
        BoardSurfaceModel::ArcPiece arc{circ.center, circ.radius, circ.start_angle, circ.sweep, circ.full_circle, false};
        Vec2 tpts[2];
        double tang[2];
        const int nt = point_circle_tangents(origin, circ.center, circ.radius, tpts, tang);
        for (int k = 0; k < nt; ++k) {
            if (!angle_on_arc(tang[k], arc)) continue;
            const Vec2 diff = tpts[k] - origin;
            const double len = norm(diff);
            Vec2 cp = origin;
            double d = len;
            if (offset_r > 0.0) {
                if (len <= offset_r) {
                    cp = tpts[k];
                    d = 0.0;
                } else {
                    cp = origin + diff * (offset_r / len);
                    d = len - offset_r;
                }
            }
            if (surf.segment_free(cp, tpts[k])) {
                const int nid = g.find_or_add_circle_node(static_cast<int>(ci), tang[k], tpts[k], circle_nodes);
                add_link(nid, cp, d);
            }
        }
    };

    auto try_segment_perp_to_circle = [&](Vec2 seg_a, Vec2 seg_b, double offset_r, std::size_t ci) {
        const Vec2 ab = seg_b - seg_a;
        const double lab = norm(ab);
        if (lab <= 1e-9) return;
        const Vec2 u = ab * (1.0 / lab);
        const auto& circ = surf.circles[ci];
        BoardSurfaceModel::ArcPiece arc{circ.center, circ.radius, circ.start_angle, circ.sweep, circ.full_circle, false};
        for (const double sgn : {1.0, -1.0}) {
            const Vec2 tpt = circ.center + u * (sgn * circ.radius);
            const double ang = norm_angle(std::atan2(tpt.y - circ.center.y, tpt.x - circ.center.x));
            if (!angle_on_arc(ang, arc)) continue;
            const double proj = dot(tpt - seg_a, u);
            if (proj < -1e-6 || proj > lab + 1e-6) continue;
            const Vec2 foot = seg_a + u * std::clamp(proj, 0.0, lab);
            const Vec2 diff = tpt - foot;
            const double len = norm(diff);
            Vec2 cp = foot;
            double d = len;
            if (offset_r > 0.0) {
                if (len <= offset_r) {
                    cp = tpt;
                    d = 0.0;
                } else {
                    cp = foot + diff * (offset_r / len);
                    d = len - offset_r;
                }
            }
            if (surf.segment_free(cp, tpt)) {
                const int nid = g.find_or_add_circle_node(static_cast<int>(ci), ang, tpt, circle_nodes);
                add_link(nid, cp, d);
            }
        }
    };

    for (std::size_t ci = 0; ci < surf.circles.size(); ++ci) {
        if (c.shape.kind == Shape::Kind::Circle) {
            try_point_to_circle(c.shape.a, c.shape.r + c.grow, ci);
        } else if (c.shape.kind == Shape::Kind::Capsule) {
            try_point_to_circle(c.shape.a, c.shape.r + c.grow, ci);
            try_point_to_circle(c.shape.b, c.shape.r + c.grow, ci);
            try_segment_perp_to_circle(c.shape.a, c.shape.b, c.shape.r + c.grow, ci);
        } else {
            const std::size_t n = c.shape.pts.size();
            for (std::size_t i = 0; i < n; ++i) {
                try_point_to_circle(c.shape.pts[i], c.grow, ci);
                try_segment_perp_to_circle(c.shape.pts[i], c.shape.pts[(i + 1) % n], c.grow, ci);
            }
        }
    }
}

void add_obstacle_edges(const ActiveSurface& surf, SurfaceGraph& g,
                        const std::vector<int>& vertex_ids,
                        std::vector<std::vector<int>>& circle_nodes) {
    // 1. Add endpoints of every partial arc obstacle as nodes on that circle.
    for (std::size_t ci = 0; ci < surf.circles.size(); ++ci) {
        const auto& circ = surf.circles[ci];
        if (!circ.full_circle) {
            const double a0 = norm_angle(circ.start_angle);
            const double a1 = norm_angle(circ.start_angle + circ.sweep);
            g.find_or_add_circle_node(static_cast<int>(ci), a0, point_on_circle(circ.center, circ.radius, a0),
                                      circle_nodes);
            g.find_or_add_circle_node(static_cast<int>(ci), a1, point_on_circle(circ.center, circ.radius, a1),
                                      circle_nodes);
        }
    }

    // 2. Vertex <-> Vertex visibility.
    for (std::size_t i = 0; i < surf.reflex_vertices.size(); ++i) {
        for (std::size_t j = i + 1; j < surf.reflex_vertices.size(); ++j) {
            const Vec2 p = surf.reflex_vertices[i], q = surf.reflex_vertices[j];
            if (surf.segment_free(p, q)) {
                g.add_undirected(vertex_ids[i], vertex_ids[j], norm(q - p));
            }
        }
    }

    // 3. Vertex <-> Circle tangents.
    for (std::size_t vi = 0; vi < surf.reflex_vertices.size(); ++vi) {
        const Vec2 v = surf.reflex_vertices[vi];
        for (std::size_t ci = 0; ci < surf.circles.size(); ++ci) {
            const auto& circ = surf.circles[ci];
            BoardSurfaceModel::ArcPiece arc{circ.center, circ.radius, circ.start_angle, circ.sweep, circ.full_circle,
                                            false};
            Vec2 tpts[2];
            double tang[2];
            const int nt = point_circle_tangents(v, circ.center, circ.radius, tpts, tang);
            for (int k = 0; k < nt; ++k) {
                if (!angle_on_arc(tang[k], arc)) continue;
                if (surf.segment_free(v, tpts[k])) {
                    const int nid = g.find_or_add_circle_node(static_cast<int>(ci), tang[k], tpts[k], circle_nodes);
                    g.add_undirected(vertex_ids[vi], nid, norm(tpts[k] - v));
                }
            }
        }
    }

    // 4. Circle <-> Circle bitangents.
    for (std::size_t ci = 0; ci < surf.circles.size(); ++ci) {
        const auto& c1 = surf.circles[ci];
        BoardSurfaceModel::ArcPiece arc1{c1.center, c1.radius, c1.start_angle, c1.sweep, c1.full_circle, false};
        for (std::size_t cj = ci + 1; cj < surf.circles.size(); ++cj) {
            const auto& c2 = surf.circles[cj];
            BoardSurfaceModel::ArcPiece arc2{c2.center, c2.radius, c2.start_angle, c2.sweep, c2.full_circle, false};
            Bitangent bt[4];
            const int nb = circle_circle_bitangents(c1.center, c1.radius, c2.center, c2.radius, bt);
            for (int k = 0; k < nb; ++k) {
                if (!angle_on_arc(bt[k].a1, arc1) || !angle_on_arc(bt[k].a2, arc2)) continue;
                if (surf.segment_free(bt[k].p1, bt[k].p2)) {
                    const int n1 = g.find_or_add_circle_node(static_cast<int>(ci), bt[k].a1, bt[k].p1, circle_nodes);
                    const int n2 = g.find_or_add_circle_node(static_cast<int>(cj), bt[k].a2, bt[k].p2, circle_nodes);
                    g.add_undirected(n1, n2, norm(bt[k].p2 - bt[k].p1));
                }
            }
        }
    }

    // 5. Also connect partial arc endpoints to other vertices / arc endpoints (straight sides of capsules!).
    for (std::size_t ci = 0; ci < surf.circles.size(); ++ci) {
        if (surf.circles[ci].full_circle) continue;
        for (const int u : circle_nodes[ci]) {
            const Vec2 pu = g.nodes[static_cast<std::size_t>(u)].pos;
            for (std::size_t vi = 0; vi < surf.reflex_vertices.size(); ++vi) {
                if (surf.segment_free(pu, surf.reflex_vertices[vi])) {
                    g.add_undirected(u, vertex_ids[vi], norm(surf.reflex_vertices[vi] - pu));
                }
            }
            for (std::size_t cj = ci + 1; cj < surf.circles.size(); ++cj) {
                if (surf.circles[cj].full_circle) continue;
                for (const int v : circle_nodes[cj]) {
                    const Vec2 pv = g.nodes[static_cast<std::size_t>(v)].pos;
                    if (surf.segment_free(pu, pv)) {
                        g.add_undirected(u, v, norm(pv - pu));
                    }
                }
            }
        }
    }

    // 6. Arc perimeter edges along each circle obstacle (exact arc length R * dtheta).
    for (std::size_t ci = 0; ci < surf.circles.size(); ++ci) {
        auto& ids = circle_nodes[ci];
        if (ids.size() < 2) continue;
        const auto& circ = surf.circles[ci];
        BoardSurfaceModel::ArcPiece arc{circ.center, circ.radius, circ.start_angle, circ.sweep, circ.full_circle, false};
        std::sort(ids.begin(), ids.end(), [&](int a, int b) {
            return std::tuple{g.nodes[static_cast<std::size_t>(a)].angle, a} <
                   std::tuple{g.nodes[static_cast<std::size_t>(b)].angle, b};
        });
        const std::size_t m = ids.size();
        for (std::size_t k = 0; k < m; ++k) {
            const int u = ids[k];
            const int v = ids[(k + 1) % m];
            const double au = g.nodes[static_cast<std::size_t>(u)].angle;
            const double av = g.nodes[static_cast<std::size_t>(v)].angle;
            double ccw = av - au;
            if (ccw <= 0.0) ccw += kTwoPi;
            if (ccw <= 1e-9 || ccw >= kTwoPi - 1e-9) continue;
            const double mid_ang = norm_angle(au + 0.5 * ccw);
            if (angle_on_arc(mid_ang, arc, -1e-6) &&
                surf.point_free(point_on_circle(circ.center, circ.radius, mid_ang))) {
                g.add_arc_undirected(u, v, circ.radius * ccw, static_cast<int>(ci), au, ccw);
            }
        }
    }
}

struct DijkstraResult {
    std::vector<double> dist;
    std::vector<int> prev_node;
    std::vector<int> prev_edge_idx;
};

DijkstraResult run_dijkstra(const SurfaceGraph& g, int source) {
    const std::size_t n = g.nodes.size();
    DijkstraResult res;
    res.dist.assign(n, kInf);
    res.prev_node.assign(n, -1);
    res.prev_edge_idx.assign(n, -1);

    using Entry = std::pair<double, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> pq;
    res.dist[static_cast<std::size_t>(source)] = 0.0;
    pq.push({0.0, source});

    while (!pq.empty()) {
        const auto [d, u] = pq.top();
        pq.pop();
        if (d > res.dist[static_cast<std::size_t>(u)]) continue;
        const auto& edges = g.adj[static_cast<std::size_t>(u)];
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            const auto& e = edges[ei];
            const double nd = d + e.weight;
            const auto v = static_cast<std::size_t>(e.to);
            if (nd < res.dist[v]) {
                res.dist[v] = nd;
                res.prev_node[v] = u;
                res.prev_edge_idx[v] = static_cast<int>(ei);
                pq.push({nd, e.to});
            }
        }
    }
    return res;
}

void append_path_point(std::vector<InsulationPathPoint>& out, Vec2 p, const std::string& layer) {
    if (!out.empty() && out.back().layer == layer && norm(out.back().pos_um - p) <= 1e-3) return;
    out.push_back({p, layer});
}

// Reconstruct waypoints along `g` from `source` to `target` (exclusive of virtual endpoint coords,
// which are emitted from edge metadata when source==0 or target==1).
void reconstruct_graph_path(const ActiveSurface& surf, const SurfaceGraph& g, const DijkstraResult& dj,
                            int source, int target, const std::string& layer,
                            std::vector<InsulationPathPoint>& out,
                            const SurfaceCopper*& out_start_copper,
                            const SurfaceCopper*& out_end_copper) {
    std::vector<std::pair<int, int>> chain;  // (from_node, edge_idx)
    for (int cur = target; cur != source;) {
        const int p = dj.prev_node[static_cast<std::size_t>(cur)];
        const int ei = dj.prev_edge_idx[static_cast<std::size_t>(cur)];
        if (p < 0 || ei < 0) return;
        chain.push_back({p, ei});
        cur = p;
    }
    std::reverse(chain.begin(), chain.end());

    for (const auto& [u, ei] : chain) {
        const auto& e = g.adj[static_cast<std::size_t>(u)][static_cast<std::size_t>(ei)];
        if (u == 0 && e.to == 1) {
            out_start_copper = e.copper;
            out_end_copper = e.direct_end_copper;
            append_path_point(out, e.copper_pt, layer);
            append_path_point(out, e.direct_end_pt, layer);
            continue;
        }
        if (u == 0) {
            out_start_copper = e.copper;
            append_path_point(out, e.copper_pt, layer);
            append_path_point(out, g.nodes[static_cast<std::size_t>(e.to)].pos, layer);
            continue;
        }
        if (e.to == 1) {
            out_end_copper = e.copper;
            append_path_point(out, g.nodes[static_cast<std::size_t>(u)].pos, layer);
            append_path_point(out, e.copper_pt, layer);
            continue;
        }
        if (e.is_arc && e.circle_idx >= 0) {
            const auto& circ = surf.circles[static_cast<std::size_t>(e.circle_idx)];
            const int steps = std::max(2, static_cast<int>(std::ceil(std::abs(e.arc_sweep) / (kPi / 12.0))));
            for (int k = 0; k <= steps; ++k) {
                const double t = static_cast<double>(k) / static_cast<double>(steps);
                const Vec2 pt = point_on_circle(circ.center, circ.radius, e.arc_start + e.arc_sweep * t);
                append_path_point(out, pt, layer);
            }
        } else {
            append_path_point(out, g.nodes[static_cast<std::size_t>(u)].pos, layer);
            append_path_point(out, g.nodes[static_cast<std::size_t>(e.to)].pos, layer);
        }
    }
}

struct FaceSolve {
    double dist_um = kInf;
    std::vector<std::string> between;
    std::vector<InsulationPathPoint> path;
};

FaceSolve solve_single_face(const ActiveSurface& surf,
                            const std::vector<const SurfaceCopper*>& items_a,
                            const std::vector<const SurfaceCopper*>& items_b,
                            const std::string& layer) {
    FaceSolve out;
    if (items_a.empty() || items_b.empty()) return out;

    SurfaceGraph g;
    const int kStart = g.add_node({});
    const int kGoal = g.add_node({});

    std::vector<int> vertex_ids;
    vertex_ids.reserve(surf.reflex_vertices.size());
    for (const Vec2 v : surf.reflex_vertices) vertex_ids.push_back(g.add_node(v));
    std::vector<std::vector<int>> circle_nodes(surf.circles.size());

    // Direct copper-to-copper edges (START -> GOAL).
    for (const auto* ca : items_a) {
        for (const auto* cb : items_b) {
            Vec2 pa{}, pb{};
            const double d = closest_points_shape_shape(ca->shape, ca->grow, cb->shape, cb->grow, pa, pb);
            if (surf.segment_free(pa, pb)) {
                g.adj[static_cast<std::size_t>(kStart)].push_back(
                    {kGoal, d, false, -1, 0.0, 0.0, pa, ca, pb, cb});
            }
        }
    }

    for (const auto* ca : items_a) {
        connect_copper_to_obstacles(surf, g, *ca, kStart, true, vertex_ids, circle_nodes);
    }
    for (const auto* cb : items_b) {
        connect_copper_to_obstacles(surf, g, *cb, kGoal, false, vertex_ids, circle_nodes);
    }
    add_obstacle_edges(surf, g, vertex_ids, circle_nodes);

    const auto dj = run_dijkstra(g, kStart);
    if (!std::isfinite(dj.dist[static_cast<std::size_t>(kGoal)])) return out;

    out.dist_um = dj.dist[static_cast<std::size_t>(kGoal)];
    const SurfaceCopper* sa = nullptr;
    const SurfaceCopper* sb = nullptr;
    reconstruct_graph_path(surf, g, dj, kStart, kGoal, layer, out.path, sa, sb);
    if (sa && sb) out.between = {sa->label, sb->label};
    return out;
}

// ---------------------------------------------------------------------------
// Cross-face wrap-around solver (F.Cu <-> B.Cu over outer edge or opening walls)
// ---------------------------------------------------------------------------

struct WallSegment {
    Vec2 e0{}, e1{};
    Vec2 tangent{};  // unit vector e0 -> e1
    Vec2 inward{};   // unit vector pointing into board material
    double length = 0.0;
};

struct WallCircle {
    Vec2 center{};
    double radius = 0.0;
    double start_angle = 0.0;
    double sweep = 0.0;
    bool full_circle = false;
};

void collect_cross_face_walls(const BoardSurfaceModel& model,
                              std::vector<WallSegment>& segs,
                              std::vector<WallCircle>& circs) {
    auto add_poly_walls = [&](const std::vector<Vec2>& poly, bool is_outer) {
        const std::size_t n = poly.size();
        const double area = signed_area(poly);
        const double orient = area >= 0.0 ? 1.0 : -1.0;
        // For outer outline, board material is inside (left if area > 0).
        // For interior opening, board material is outside (right if area > 0).
        const double sgn = is_outer ? orient : -orient;
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 a = poly[i], b = poly[(i + 1) % n];
            const Vec2 e = b - a;
            const double len = norm(e);
            if (len <= 1e-6) continue;
            const Vec2 t = e * (1.0 / len);
            const Vec2 inw = sgn > 0.0 ? Vec2{-t.y, t.x} : Vec2{t.y, -t.x};
            segs.push_back({a, b, t, inw, len});
        }
    };

    add_poly_walls(model.outer_poly, true);
    for (const auto& op : model.openings) {
        if (op.kind == BoardSurfaceModel::Opening::Kind::Circle) {
            circs.push_back({op.a, op.r, 0.0, kTwoPi, true});
        } else if (op.kind == BoardSurfaceModel::Opening::Kind::Capsule) {
            const Vec2 axis = op.b - op.a;
            const double len = norm(axis);
            if (len > 1e-6) {
                const Vec2 u = axis * (1.0 / len);
                const Vec2 n{-u.y, u.x};
                // Straight sides of the capsule: inward into board is away from capsule axis!
                segs.push_back({op.a + n * op.r, op.b + n * op.r, u, n, len});
                segs.push_back({op.b - n * op.r, op.a - n * op.r, u * -1.0, n * -1.0, len});
                const double ang_ab = std::atan2(axis.y, axis.x);
                circs.push_back({op.a, op.r, norm_angle(ang_ab + 0.5 * kPi), kPi, false});
                circs.push_back({op.b, op.r, norm_angle(ang_ab - 0.5 * kPi), kPi, false});
            } else {
                circs.push_back({op.a, op.r, 0.0, kTwoPi, true});
            }
        } else {
            add_poly_walls(op.poly, false);
        }
    }
}

// Transform a world point into unfolded (s, h) coordinates for a wall segment.
// side = +1 maps to Front (h >= 0); side = -1 maps to Back (h' = -(T + h) <= -T).
Vec2 unfold_point(Vec2 p, const WallSegment& w, double thickness, bool is_back) {
    const Vec2 rel = p - w.e0;
    const double s = dot(rel, w.tangent);
    const double h = dot(rel, w.inward);
    return is_back ? Vec2{s, -(thickness + h)} : Vec2{s, h};
}

Shape unfold_shape(const Shape& shape, const WallSegment& w, double thickness, bool is_back) {
    Shape out = shape;
    if (shape.kind == Shape::Kind::Circle) {
        out.a = out.b = unfold_point(shape.a, w, thickness, is_back);
    } else if (shape.kind == Shape::Kind::Capsule) {
        out.a = unfold_point(shape.a, w, thickness, is_back);
        out.b = unfold_point(shape.b, w, thickness, is_back);
    } else {
        out.pts.clear();
        out.pts.reserve(shape.pts.size());
        for (const Vec2 p : shape.pts) out.pts.push_back(unfold_point(p, w, thickness, is_back));
        // Reflecting y reverses winding; reverse polygon order to preserve orientation cleanly.
        if (is_back) std::reverse(out.pts.begin(), out.pts.end());
    }
    return out;
}

Vec2 fold_point(Vec2 sh, const WallSegment& w, double thickness, bool is_back) {
    const double h = is_back ? (-thickness - sh.y) : sh.y;
    return w.e0 + w.tangent * sh.x + w.inward * h;
}

// Evaluate an unfolded geodesic from point `p` (on face A) to point `q` (on face B) across straight wall `w`.
bool unfold_point_to_point_wall(Vec2 p, Vec2 q, const WallSegment& w, double thickness,
                                const ActiveSurface& surf, double& out_len, Vec2& out_e1, Vec2& out_e2) {
    const Vec2 up = unfold_point(p, w, thickness, false);
    const Vec2 uq = unfold_point(q, w, thickness, true);
    if (up.y < -kFreeTol || uq.y > -thickness + kFreeTol) return false;
    const double h_p = std::max(0.0, up.y);
    const double h_q = std::max(0.0, -thickness - uq.y);
    const double total_h = h_p + thickness + h_q;
    if (!(total_h > 1e-12)) return false;
    const double s1 = up.x + (uq.x - up.x) * (h_p / total_h);
    const double s2 = up.x + (uq.x - up.x) * ((h_p + thickness) / total_h);
    if (s1 < -1e-4 || s1 > w.length + 1e-4 || s2 < -1e-4 || s2 > w.length + 1e-4) return false;
    out_e1 = w.e0 + w.tangent * std::clamp(s1, 0.0, w.length);
    out_e2 = w.e0 + w.tangent * std::clamp(s2, 0.0, w.length);
    if (!surf.segment_free(p, out_e1) || !surf.segment_free(out_e2, q)) return false;
    out_len = norm(uq - up);
    return true;
}

FaceSolve solve_cross_face(const ActiveSurface& surf,
                           const std::vector<const SurfaceCopper*>& items_a,
                           const std::vector<const SurfaceCopper*>& items_b,
                           const std::string& layer_a, const std::string& layer_b,
                           double thickness_um) {
    FaceSolve best;
    if (items_a.empty() || items_b.empty() || !(thickness_um > 0.0)) return best;

    std::vector<WallSegment> wall_segs;
    std::vector<WallCircle> wall_circs;
    collect_cross_face_walls(*surf.model, wall_segs, wall_circs);

    // Build obstacle graphs from A (on layer_a) and to B (on layer_b) so paths can
    // route around same-face slots before/after crossing a vertical board or hole wall.
    SurfaceGraph g_a, g_b;
    const int kStartA = g_a.add_node({});
    const int kDummyA = g_a.add_node({});
    (void)kDummyA;
    const int kStartB = g_b.add_node({});
    const int kDummyB = g_b.add_node({});
    (void)kDummyB;

    std::vector<int> v_ids_a, v_ids_b;
    for (const Vec2 v : surf.reflex_vertices) {
        v_ids_a.push_back(g_a.add_node(v));
        v_ids_b.push_back(g_b.add_node(v));
    }
    // Also add outer wall endpoints as graph vertices so corner wrap-around works.
    std::vector<Vec2> corner_pts;
    for (const auto& ws : wall_segs) corner_pts.push_back(ws.e0);
    std::vector<int> corner_ids_a, corner_ids_b;
    for (const Vec2 cp : corner_pts) {
        corner_ids_a.push_back(g_a.add_node(cp));
        corner_ids_b.push_back(g_b.add_node(cp));
    }

    std::vector<std::vector<int>> cn_a(surf.circles.size()), cn_b(surf.circles.size());
    for (const auto* ca : items_a) {
        connect_copper_to_obstacles(surf, g_a, *ca, kStartA, true, v_ids_a, cn_a);
        for (std::size_t ci = 0; ci < corner_pts.size(); ++ci) {
            Vec2 cp{};
            const double d = closest_point_on_shape(corner_pts[ci], ca->shape, ca->grow, cp);
            if (surf.segment_free(cp, corner_pts[ci])) {
                g_a.adj[static_cast<std::size_t>(kStartA)].push_back(
                    {corner_ids_a[ci], d, false, -1, 0.0, 0.0, cp, ca, {}, nullptr});
            }
        }
    }
    for (const auto* cb : items_b) {
        connect_copper_to_obstacles(surf, g_b, *cb, kStartB, true, v_ids_b, cn_b);
        for (std::size_t ci = 0; ci < corner_pts.size(); ++ci) {
            Vec2 cp{};
            const double d = closest_point_on_shape(corner_pts[ci], cb->shape, cb->grow, cp);
            if (surf.segment_free(cp, corner_pts[ci])) {
                g_b.adj[static_cast<std::size_t>(kStartB)].push_back(
                    {corner_ids_b[ci], d, false, -1, 0.0, 0.0, cp, cb, {}, nullptr});
            }
        }
    }
    add_obstacle_edges(surf, g_a, v_ids_a, cn_a);
    add_obstacle_edges(surf, g_b, v_ids_b, cn_b);
    // Connect corners to obstacle vertices.
    for (std::size_t ci = 0; ci < corner_pts.size(); ++ci) {
        for (std::size_t vi = 0; vi < surf.reflex_vertices.size(); ++vi) {
            if (surf.segment_free(corner_pts[ci], surf.reflex_vertices[vi])) {
                const double d = norm(corner_pts[ci] - surf.reflex_vertices[vi]);
                g_a.add_undirected(corner_ids_a[ci], v_ids_a[vi], d);
                g_b.add_undirected(corner_ids_b[ci], v_ids_b[vi], d);
            }
        }
    }

    const auto dj_a = run_dijkstra(g_a, kStartA);
    const auto dj_b = run_dijkstra(g_b, kStartB);

    auto append_reversed_b = [&](int node_b, std::vector<InsulationPathPoint>& path,
                                 const SurfaceCopper*& sb_out) {
        std::vector<InsulationPathPoint> tmp;
        const SurfaceCopper* dummy_end = nullptr;
        reconstruct_graph_path(surf, g_b, dj_b, kStartB, node_b, layer_b, tmp, sb_out, dummy_end);
        std::reverse(tmp.begin(), tmp.end());
        for (const auto& pt : tmp) append_path_point(path, pt.pos_um, pt.layer);
    };

    // 1. Direct unfolded shape-to-shape across each straight wall segment.
    for (const auto& w : wall_segs) {
        for (const auto* ca : items_a) {
            const Shape ua = unfold_shape(ca->shape, w, thickness_um, false);
            for (const auto* cb : items_b) {
                const Shape ub = unfold_shape(cb->shape, w, thickness_um, true);
                Vec2 upa{}, upb{};
                const double d = closest_points_shape_shape(ua, ca->grow, ub, cb->grow, upa, upb);
                if (d >= best.dist_um) continue;
                if (upa.y < -kFreeTol || upb.y > -thickness_um + kFreeTol) continue;
                const Vec2 pa = fold_point(upa, w, thickness_um, false);
                const Vec2 pb = fold_point(upb, w, thickness_um, true);
                double wall_len = 0.0;
                Vec2 e1{}, e2{};
                if (!unfold_point_to_point_wall(pa, pb, w, thickness_um, surf, wall_len, e1, e2)) continue;
                if (wall_len < best.dist_um) {
                    best.dist_um = wall_len;
                    best.between = {ca->label, cb->label};
                    best.path.clear();
                    append_path_point(best.path, pa, layer_a);
                    append_path_point(best.path, e1, layer_a);
                    append_path_point(best.path, e2, layer_b);
                    append_path_point(best.path, pb, layer_b);
                }
            }
        }
    }

    // 2. Corner vertical portals (crossing at a wall vertex with vertical cost thickness_um).
    for (std::size_t ci = 0; ci < corner_pts.size(); ++ci) {
        const double da = dj_a.dist[static_cast<std::size_t>(corner_ids_a[ci])];
        const double db = dj_b.dist[static_cast<std::size_t>(corner_ids_b[ci])];
        const double total = da + thickness_um + db;
        if (total < best.dist_um) {
            best.dist_um = total;
            best.path.clear();
            const SurfaceCopper* sa = nullptr;
            const SurfaceCopper* sb = nullptr;
            const SurfaceCopper* dummy = nullptr;
            reconstruct_graph_path(surf, g_a, dj_a, kStartA, corner_ids_a[ci], layer_a, best.path, sa, dummy);
            append_path_point(best.path, corner_pts[ci], layer_b);
            append_reversed_b(corner_ids_b[ci], best.path, sb);
            if (sa && sb) best.between = {sa->label, sb->label};
        }
    }

    // 3. Unfolded crossings from obstacle nodes on A to copper/nodes on B (and vice versa).
    for (const auto& w : wall_segs) {
        for (int ua = 2; ua < static_cast<int>(g_a.nodes.size()); ++ua) {
            const double da = dj_a.dist[static_cast<std::size_t>(ua)];
            if (da + thickness_um >= best.dist_um) continue;
            const Vec2 pa = g_a.nodes[static_cast<std::size_t>(ua)].pos;
            const Vec2 upa = unfold_point(pa, w, thickness_um, false);
            if (upa.y < -kFreeTol) continue;

            // Node on A -> shape on B across wall w.
            for (const auto* cb : items_b) {
                const Shape ub = unfold_shape(cb->shape, w, thickness_um, true);
                Vec2 upb{};
                const double d = closest_point_on_shape(upa, ub, cb->grow, upb);
                if (da + d >= best.dist_um) continue;
                const Vec2 pb = fold_point(upb, w, thickness_um, true);
                double wlen = 0.0;
                Vec2 e1{}, e2{};
                if (unfold_point_to_point_wall(pa, pb, w, thickness_um, surf, wlen, e1, e2) &&
                    da + wlen < best.dist_um) {
                    best.dist_um = da + wlen;
                    best.path.clear();
                    const SurfaceCopper* sa = nullptr;
                    const SurfaceCopper* dummy = nullptr;
                    reconstruct_graph_path(surf, g_a, dj_a, kStartA, ua, layer_a, best.path, sa, dummy);
                    append_path_point(best.path, e1, layer_a);
                    append_path_point(best.path, e2, layer_b);
                    append_path_point(best.path, pb, layer_b);
                    if (sa) best.between = {sa->label, cb->label};
                }
            }

            // Node on A -> node on B across wall w.
            for (int ub = 2; ub < static_cast<int>(g_b.nodes.size()); ++ub) {
                const double db = dj_b.dist[static_cast<std::size_t>(ub)];
                if (da + db + thickness_um >= best.dist_um) continue;
                const Vec2 pb = g_b.nodes[static_cast<std::size_t>(ub)].pos;
                double wlen = 0.0;
                Vec2 e1{}, e2{};
                if (unfold_point_to_point_wall(pa, pb, w, thickness_um, surf, wlen, e1, e2) &&
                    da + wlen + db < best.dist_um) {
                    best.dist_um = da + wlen + db;
                    best.path.clear();
                    const SurfaceCopper* sa = nullptr;
                    const SurfaceCopper* sb = nullptr;
                    const SurfaceCopper* dummy = nullptr;
                    reconstruct_graph_path(surf, g_a, dj_a, kStartA, ua, layer_a, best.path, sa, dummy);
                    append_path_point(best.path, e1, layer_a);
                    append_path_point(best.path, e2, layer_b);
                    append_reversed_b(ub, best.path, sb);
                    if (sa && sb) best.between = {sa->label, sb->label};
                }
            }
        }

        // Shape on A -> node on B across wall w.
        for (int ub = 2; ub < static_cast<int>(g_b.nodes.size()); ++ub) {
            const double db = dj_b.dist[static_cast<std::size_t>(ub)];
            if (db + thickness_um >= best.dist_um) continue;
            const Vec2 pb = g_b.nodes[static_cast<std::size_t>(ub)].pos;
            const Vec2 upb = unfold_point(pb, w, thickness_um, true);
            if (upb.y > -thickness_um + kFreeTol) continue;
            for (const auto* ca : items_a) {
                const Shape ua = unfold_shape(ca->shape, w, thickness_um, false);
                Vec2 upa{};
                const double d = closest_point_on_shape(upb, ua, ca->grow, upa);
                if (d + db >= best.dist_um) continue;
                const Vec2 pa = fold_point(upa, w, thickness_um, false);
                double wlen = 0.0;
                Vec2 e1{}, e2{};
                if (unfold_point_to_point_wall(pa, pb, w, thickness_um, surf, wlen, e1, e2) &&
                    wlen + db < best.dist_um) {
                    best.dist_um = wlen + db;
                    best.path.clear();
                    append_path_point(best.path, pa, layer_a);
                    append_path_point(best.path, e1, layer_a);
                    append_path_point(best.path, e2, layer_b);
                    const SurfaceCopper* sb = nullptr;
                    append_reversed_b(ub, best.path, sb);
                    if (sb) best.between = {ca->label, sb->label};
                }
            }
        }
    }

    // 4. Circular hole walls (cylinder geodesics of height thickness_um).
    for (const auto& wc : wall_circs) {
        for (const auto* ca : items_a) {
            Vec2 pa0{};
            const double d_ca = closest_point_on_shape(wc.center, ca->shape, ca->grow, pa0);
            for (const auto* cb : items_b) {
                Vec2 pb0{};
                const double d_cb = closest_point_on_shape(wc.center, cb->shape, cb->grow, pb0);
                if (std::max(0.0, d_ca - wc.radius) + thickness_um + std::max(0.0, d_cb - wc.radius) >= best.dist_um) {
                    continue;
                }
                const double raw_th1 = norm_angle(std::atan2(pa0.y - wc.center.y, pa0.x - wc.center.x));
                const double raw_th2 = norm_angle(std::atan2(pb0.y - wc.center.y, pb0.x - wc.center.x));

                double th1 = raw_th1;
                double th2 = raw_th2;
                double val = kInf;
                Vec2 qa{}, qb{};

                if (wc.full_circle) {
                    auto eval_pair = [&](double a1, double a2, Vec2& oqa, Vec2& oqb) {
                        const Vec2 r1 = point_on_circle(wc.center, wc.radius, a1);
                        const Vec2 r2 = point_on_circle(wc.center, wc.radius, a2);
                        const double d1 = closest_point_on_shape(r1, ca->shape, ca->grow, oqa);
                        const double d2 = closest_point_on_shape(r2, cb->shape, cb->grow, oqb);
                        const double arc_len = wc.radius * std::abs(shortest_angle_diff(a1, a2));
                        return d1 + std::hypot(arc_len, thickness_um) + d2;
                    };
                    double step = 0.25;
                    val = eval_pair(th1, th2, qa, qb);
                    for (int iter = 0; iter < 40; ++iter) {
                        bool improved = false;
                        for (const double delta : {step, -step}) {
                            Vec2 tqa{}, tqb{};
                            const double v1 = eval_pair(norm_angle(th1 + delta), th2, tqa, tqb);
                            if (v1 < val) {
                                th1 = norm_angle(th1 + delta);
                                val = v1;
                                improved = true;
                            }
                            const double v2 = eval_pair(th1, norm_angle(th2 + delta), tqa, tqb);
                            if (v2 < val) {
                                th2 = norm_angle(th2 + delta);
                                val = v2;
                                improved = true;
                            }
                        }
                        if (!improved) step *= 0.5;
                    }
                    val = eval_pair(th1, th2, qa, qb);
                } else {
                    // Partial circular wall (e.g. oval NPTH or stadium semicircular end):
                    // parameterize theta(u) = start_angle + u * sweep for u in [0, 1].
                    const double abs_sweep = std::abs(wc.sweep);
                    if (!(abs_sweep > 1e-9)) continue;
                    auto clamp_angle_to_u = [&](double raw_ang) {
                        const double off = wc.sweep >= 0.0 ? norm_angle(raw_ang - wc.start_angle)
                                                           : norm_angle(wc.start_angle - raw_ang);
                        if (off <= abs_sweep) return off / abs_sweep;
                        const double d0 = std::abs(shortest_angle_diff(raw_ang, wc.start_angle));
                        const double d1 = std::abs(shortest_angle_diff(raw_ang, wc.start_angle + wc.sweep));
                        return d0 <= d1 ? 0.0 : 1.0;
                    };
                    auto eval_u = [&](double u1, double u2, Vec2& oqa, Vec2& oqb) {
                        const double a1 = wc.start_angle + u1 * wc.sweep;
                        const double a2 = wc.start_angle + u2 * wc.sweep;
                        const Vec2 r1 = point_on_circle(wc.center, wc.radius, a1);
                        const Vec2 r2 = point_on_circle(wc.center, wc.radius, a2);
                        const double d1 = closest_point_on_shape(r1, ca->shape, ca->grow, oqa);
                        const double d2 = closest_point_on_shape(r2, cb->shape, cb->grow, oqb);
                        const double arc_len = wc.radius * abs_sweep * std::abs(u2 - u1);
                        return d1 + std::hypot(arc_len, thickness_um) + d2;
                    };
                    const double u1_init = clamp_angle_to_u(raw_th1);
                    const double u2_init = clamp_angle_to_u(raw_th2);
                    const std::pair<double, double> seeds[2] = {{u1_init, u2_init}, {0.5, 0.5}};
                    double best_u1 = u1_init, best_u2 = u2_init;
                    for (const auto& [su1, su2] : seeds) {
                        double u1 = su1, u2 = su2;
                        double step = 0.25;
                        Vec2 tqa{}, tqb{};
                        double cur = eval_u(u1, u2, tqa, tqb);
                        for (int iter = 0; iter < 45; ++iter) {
                            bool improved = false;
                            for (const double delta : {step, -step}) {
                                const double nu1 = std::clamp(u1 + delta, 0.0, 1.0);
                                const double v1 = eval_u(nu1, u2, tqa, tqb);
                                if (v1 < cur) {
                                    u1 = nu1;
                                    cur = v1;
                                    improved = true;
                                }
                                const double nu2 = std::clamp(u2 + delta, 0.0, 1.0);
                                const double v2 = eval_u(u1, nu2, tqa, tqb);
                                if (v2 < cur) {
                                    u2 = nu2;
                                    cur = v2;
                                    improved = true;
                                }
                            }
                            if (!improved) step *= 0.5;
                        }
                        if (cur < val) {
                            val = cur;
                            best_u1 = u1;
                            best_u2 = u2;
                        }
                    }
                    th1 = norm_angle(wc.start_angle + best_u1 * wc.sweep);
                    th2 = norm_angle(wc.start_angle + best_u2 * wc.sweep);
                    val = eval_u(best_u1, best_u2, qa, qb);
                }

                if (val >= best.dist_um) continue;
                const Vec2 r1 = point_on_circle(wc.center, wc.radius, th1);
                const Vec2 r2 = point_on_circle(wc.center, wc.radius, th2);
                if (!surf.segment_free(qa, r1) || !surf.segment_free(r2, qb)) continue;
                best.dist_um = val;
                best.between = {ca->label, cb->label};
                best.path.clear();
                append_path_point(best.path, qa, layer_a);
                append_path_point(best.path, r1, layer_a);
                append_path_point(best.path, r2, layer_b);
                append_path_point(best.path, qb, layer_b);
            }
        }
    }

    return best;
}

bool copper_outside_surface(const BoardSurfaceModel& model, const ActiveSurface& surf,
                            const std::vector<const SurfaceCopper*>& items) {
    for (const auto* c : items) {
        if (c->shape.kind == Shape::Kind::Circle) {
            const Vec2 ctr = c->shape.a;
            const double r = c->shape.r + c->grow;
            if (c->hardware ? !point_inside_or_on_outer(ctr, model, kFreeTol) : !surf.point_free(ctr)) return true;
            if (r > kFreeTol) {
                if (dist_point_polyline_closed(ctr, model.outer_poly) < r - kFreeTol) return true;
                for (const auto* op : surf.active_openings) {
                    // A washer can cover a complete hole. Its outer rim stays on the board.
                    if (c->hardware && op->kind != BoardSurfaceModel::Opening::Kind::Polygon &&
                        std::max(norm(ctr - op->a), norm(ctr - op->b)) + op->r <= r) continue;
                    if (dist_point_shape(ctr, opening_to_shape(*op)) < r - kFreeTol) return true;
                }
            }
        } else if (c->shape.kind == Shape::Kind::Capsule) {
            if (!surf.segment_free(c->shape.a, c->shape.b)) return true;
            const double r = c->shape.r + c->grow;
            if (r > kFreeTol) {
                for (const Vec2 pt : {c->shape.a, c->shape.b}) {
                    if (dist_point_polyline_closed(pt, model.outer_poly) < r - kFreeTol) return true;
                    for (const auto* op : surf.active_openings) {
                        if (dist_point_shape(pt, opening_to_shape(*op)) < r - kFreeTol) return true;
                    }
                }
            }
        } else {
            const std::size_t n = c->shape.pts.size();
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 a = c->shape.pts[i], b = c->shape.pts[(i + 1) % n];
                if (!surf.segment_free(a, b)) return true;
                if (!c->hardware || c->grow <= kFreeTol) continue;
                for (const auto* op : surf.active_openings)
                    if (dist_segment_shape(a, b, opening_to_shape(*op)) < c->grow - kFreeTol) return true;
                const auto& border = model.outer_poly;
                for (std::size_t j = 0; j < border.size(); ++j)
                    if (dist_segment_segment(a, b, border[j], border[(j + 1) % border.size()]) < c->grow - kFreeTol)
                        return true;
            }
        }
    }
    return false;
}

}  // namespace

double closest_points_shape_shape(const Shape& a, double grow_a,
                                  const Shape& b, double grow_b,
                                  Vec2& out_a, Vec2& out_b) {
    Vec2 pa{}, pb{};
    const double raw = raw_closest_points_shape_shape(a, b, pa, pb);
    if (raw <= grow_a + grow_b) {
        out_a = out_b = (pa + pb) * 0.5;
        return 0.0;
    }
    if ((grow_a > 0.0 || grow_b > 0.0) && raw > 1e-18) {
        const Vec2 u = (pb - pa) * (1.0 / raw);
        out_a = pa + u * grow_a;
        out_b = pb - u * grow_b;
        return raw - grow_a - grow_b;
    }
    out_a = pa;
    out_b = pb;
    return raw;
}

SurfaceGap shortest_outer_air_gap(const std::vector<SurfaceCopper>& group_a,
                                  const std::vector<SurfaceCopper>& group_b) {
    SurfaceGap best;
    best.um = kInf;
    for (const auto& x : group_a) {
        if (!x.front && !x.back) continue;
        for (const auto& y : group_b) {
            const bool share_front = x.front && y.front;
            const bool share_back = x.back && y.back;
            if (!share_front && !share_back) continue;
            const double bg = norm({std::max({x.box.x0 - y.box.x1, y.box.x0 - x.box.x1, 0.0}),
                                    std::max({x.box.y0 - y.box.y1, y.box.y0 - x.box.y1, 0.0})});
            if (bg >= best.um) continue;
            Vec2 pa{}, pb{};
            const double gap = closest_points_shape_shape(x.shape, x.grow, y.shape, y.grow, pa, pb);
            if (gap < best.um) {
                best = {gap, &x, &y, pa, pb, share_front ? "F.Cu" : "B.Cu"};
            }
        }
    }
    return best;
}

BoardSurfaceModel build_board_surface_model(const KiCadPcb& pcb) {
    BoardSurfaceModel model;
    if (pcb.stackup.board_thickness_um && std::isfinite(*pcb.stackup.board_thickness_um) &&
        *pcb.stackup.board_thickness_um > 0.0) {
        model.board_thickness_um = *pcb.stackup.board_thickness_um;
    }

    // 1. Read Edge.Cuts edges with unified outline reader.
    std::vector<Box> skipped;
    const auto edges = board_edges(pcb, skipped, kArcSampleSagittaUm);
    if (!skipped.empty()) {
        for (const auto& note : outline_notes(skipped)) model.uncovered.push_back(note);
        return model;
    }
    if (edges.empty()) {
        model.uncovered.push_back("The board has no closed Edge.Cuts outline.");
        return model;
    }

    // 2. Assemble edges into exact degree-2 closed loops.
    std::map<std::pair<double, double>, std::vector<std::size_t>> at;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        if (outline_key(edges[i].a) == outline_key(edges[i].b)) {
            model.uncovered.push_back("Edge.Cuts has a zero-length edge.");
            return model;
        }
        at[outline_key(edges[i].a)].push_back(i);
        at[outline_key(edges[i].b)].push_back(i);
    }
    for (const auto& [pt, inc] : at) {
        (void)pt;
        if (inc.size() != 2) {
            model.uncovered.push_back("Edge.Cuts has open or non-manifold edges.");
            return model;
        }
    }

    struct RawLoop {
        std::vector<BoardEdge> edges;
        std::vector<Vec2> poly;
        std::vector<BoardSurfaceModel::ArcPiece> arcs;
        Box bbox;
    };

    std::vector<bool> used(edges.size(), false);
    std::vector<RawLoop> loops;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        if (used[i]) continue;
        RawLoop loop;
        auto cursor = outline_key(edges[i].a);
        std::size_t j = i;
        while (!used[j]) {
            used[j] = true;
            BoardEdge e = edges[j];
            if (outline_key(e.a) != cursor) std::swap(e.a, e.b);
            cursor = outline_key(e.b);
            if (e.mid) {
                BoardSurfaceModel::ArcPiece arc;
                if (!edge_to_arc(e, arc)) {
                    model.uncovered.push_back("Edge.Cuts has a degenerate arc.");
                    return model;
                }
                const auto pts = sample_arc(arc, kArcSampleSagittaUm);
                loop.poly.insert(loop.poly.end(), pts.begin(), pts.end() - 1);
                loop.arcs.push_back(arc);
            } else {
                loop.poly.push_back(e.a);
            }
            loop.edges.push_back(e);
            const auto& next = at.at(cursor);
            j = (next.front() == j) ? next.back() : next.front();
        }
        if (j != i || cursor != outline_key(edges[i].a) || loop.poly.size() < 3 ||
            std::abs(signed_area(loop.poly)) <= 1e-6) {
            model.uncovered.push_back("Edge.Cuts has an invalid or degenerate contour.");
            return model;
        }
        for (const Vec2 p : loop.poly) loop.bbox.add(p);
        loops.push_back(std::move(loop));
    }

    // 3. Check self-intersections and pairwise loop intersections.
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (polygon_self_intersects(loops[i].poly)) {
            model.uncovered.push_back("An Edge.Cuts contour self-intersects.");
            return model;
        }
        for (std::size_t j = i + 1; j < loops.size(); ++j) {
            if (polygons_intersect(loops[i].poly, loops[j].poly)) {
                model.uncovered.push_back("Edge.Cuts contours intersect.");
                return model;
            }
        }
    }

    // 4. Classify nesting depth.
    std::vector<int> depths(loops.size(), 0);
    int outer_idx = -1;
    int outer_count = 0;
    for (std::size_t i = 0; i < loops.size(); ++i) {
        int d = 0;
        for (std::size_t k = 0; k < loops.size(); ++k) {
            if (k != i && point_in_polygon(loops[i].poly.front(), loops[k].poly)) ++d;
        }
        depths[i] = d;
        if (d == 0) {
            outer_idx = static_cast<int>(i);
            ++outer_count;
        } else if (d >= 2) {
            model.uncovered.push_back("Edge.Cuts has nested contours inside a cutout.");
            return model;
        }
    }
    if (outer_count == 0) {
        model.uncovered.push_back("The board has no closed Edge.Cuts outline.");
        return model;
    }
    if (outer_count > 1) {
        model.uncovered.push_back("The board has multiple outer outlines; this check covers one board outline.");
        return model;
    }

    // Set outer outline.
    {
        auto& outer = loops[static_cast<std::size_t>(outer_idx)];
        const double area = signed_area(outer.poly);
        const double orient = area >= 0.0 ? 1.0 : -1.0;
        for (auto& arc : outer.arcs) {
            // An arc curving into board material has sweep opposite to outer loop orientation.
            arc.concave = (orient * arc.sweep < 0.0);
        }
        model.outer_poly = std::move(outer.poly);
        model.outer_arcs = std::move(outer.arcs);
        model.outer_bbox = outer.bbox;
        model.outer_is_convex = is_polygon_convex(model.outer_poly) &&
                                std::none_of(model.outer_arcs.begin(), model.outer_arcs.end(),
                                             [](const auto& a) { return a.concave; });
    }

    // 5. Convert interior Edge.Cuts cutouts (depth == 1) into openings.
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (depths[i] != 1) continue;
        auto& lp = loops[i];
        BoardSurfaceModel::Opening op;
        op.bbox = lp.bbox;
        op.label = "Edge.Cuts cutout";

        // Detect full circle cutout (all edges are arcs sharing one center and radius).
        bool is_circle = !lp.arcs.empty() && lp.arcs.size() == lp.edges.size();
        if (is_circle) {
            const Vec2 c0 = lp.arcs[0].center;
            const double r0 = lp.arcs[0].radius;
            for (const auto& a : lp.arcs) {
                if (norm(a.center - c0) > 0.1 || std::abs(a.radius - r0) > 0.1) {
                    is_circle = false;
                    break;
                }
            }
            if (is_circle) {
                op.kind = BoardSurfaceModel::Opening::Kind::Circle;
                op.a = op.b = c0;
                op.r = r0;
                op.min_width_um = op.max_width_um = 2.0 * r0;
                op.bbox = Shape::circle(c0, r0).bbox();
                model.openings.push_back(std::move(op));
                continue;
            }
        }

        // Detect stadium/capsule cutout (2 straight parallel edges + 2 semicircular arcs of equal radius).
        if (lp.edges.size() == 4 && lp.arcs.size() == 2) {
            const auto& a0 = lp.arcs[0];
            const auto& a1 = lp.arcs[1];
            if (std::abs(a0.radius - a1.radius) <= 0.1 &&
                std::abs(std::abs(a0.sweep) - kPi) <= 1e-2 &&
                std::abs(std::abs(a1.sweep) - kPi) <= 1e-2) {
                op.kind = BoardSurfaceModel::Opening::Kind::Capsule;
                op.a = a0.center;
                op.b = a1.center;
                op.r = 0.5 * (a0.radius + a1.radius);
                op.min_width_um = op.max_width_um = 2.0 * op.r;
                op.bbox = Shape::capsule(op.a, op.b, op.r).bbox();
                model.openings.push_back(std::move(op));
                continue;
            }
        }

        const double area = signed_area(lp.poly);
        const double orient = area >= 0.0 ? 1.0 : -1.0;
        for (auto& arc : lp.arcs) {
            arc.concave = (orient * arc.sweep < 0.0);
        }
        op.kind = BoardSurfaceModel::Opening::Kind::Polygon;
        op.poly = std::move(lp.poly);
        op.arcs = std::move(lp.arcs);
        compute_polygon_cutout_widths(op.poly, op.min_width_um, op.max_width_um);
        model.openings.push_back(std::move(op));
    }

    // 6. Add unplated through-holes (np_thru_hole pads).
    for (const auto& fp : pcb.footprints) {
        const KiCadSExpr* fp_node =
            fp.top_level_index > 0 && fp.top_level_index < pcb.root.size() ? &pcb.root.items[fp.top_level_index] : nullptr;
        std::vector<const KiCadSExpr*> pad_nodes;
        if (fp_node) {
            for (const auto* pn : fp_node->find_all("pad")) {
                if (pn->size() >= 4) pad_nodes.push_back(pn);
            }
        }
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const auto& pad = fp.pads[pi];
            if (pad.pad_type != "np_thru_hole") continue;
            const KiCadSExpr* pn = pi < pad_nodes.size() ? pad_nodes[pi] : nullptr;
            const auto hole = parse_npth_hole(pad, pn);
            if (!hole) {
                model.uncovered.push_back("Unplated hole of " + fp.reference + " has invalid drill dimensions.");
                return model;
            }
            BoardSurfaceModel::Opening op;
            op.label = "unplated hole " + fp.reference + (pad.pad_number.empty() ? "" : "-" + pad.pad_number);
            if (!hole->oval || std::abs(hole->size_um.x - hole->size_um.y) <= kZeroGap) {
                op.kind = BoardSurfaceModel::Opening::Kind::Circle;
                op.a = op.b = pad.position_um;
                op.r = 0.5 * hole->size_um.x;
                op.min_width_um = op.max_width_um = hole->size_um.x;
                op.bbox = Shape::circle(op.a, op.r).bbox();
            } else {
                const double w = std::min(hole->size_um.x, hole->size_um.y);
                const double h = std::max(hole->size_um.x, hole->size_um.y);
                const Vec2 local_axis = hole->size_um.x > hole->size_um.y ? Vec2{1.0, 0.0} : Vec2{0.0, 1.0};
                const Vec2 axis = rotate(local_axis, -pad.rotation_deg);
                const double half_span = 0.5 * (h - w);
                op.kind = BoardSurfaceModel::Opening::Kind::Capsule;
                op.a = pad.position_um - axis * half_span;
                op.b = pad.position_um + axis * half_span;
                op.r = 0.5 * w;
                op.min_width_um = op.max_width_um = w;
                op.bbox = Shape::capsule(op.a, op.b, op.r).bbox();
            }

            // Verify unplated hole lies strictly inside the outer outline.
            const Shape op_shape = opening_to_shape(op);
            if (!point_in_polygon(op.a, model.outer_poly) ||
                (op.kind == BoardSurfaceModel::Opening::Kind::Capsule && !point_in_polygon(op.b, model.outer_poly))) {
                model.uncovered.push_back("An unplated hole lies outside the board outline.");
                return model;
            }
            for (std::size_t ei = 0; ei < model.outer_poly.size(); ++ei) {
                if (dist_segment_shape(model.outer_poly[ei], model.outer_poly[(ei + 1) % model.outer_poly.size()],
                                       op_shape) <= kZeroGap) {
                    model.uncovered.push_back("An unplated hole crosses the board outline; this check does not cover edge-intersecting holes.");
                    return model;
                }
            }
            model.openings.push_back(std::move(op));
        }
    }

    // 7. Reject overlapping cutouts / unplated holes.
    for (std::size_t i = 0; i < model.openings.size(); ++i) {
        for (std::size_t j = i + 1; j < model.openings.size(); ++j) {
            if (openings_overlap(model.openings[i], model.openings[j])) {
                model.uncovered.push_back("Two cutouts or unplated holes overlap; this check does not cover overlapping openings.");
                return model;
            }
        }
    }

    model.has_openings = !model.openings.empty();
    model.valid = true;
    return model;
}

namespace {

SurfacePathResult solve_at_slot_width(const BoardSurfaceModel& model,
                                      std::vector<const SurfaceCopper*> fa,
                                      std::vector<const SurfaceCopper*> ba,
                                      std::vector<const SurfaceCopper*> fb,
                                      std::vector<const SurfaceCopper*> bb,
                                      double min_slot_width_um) {
    SurfacePathResult res;

    // Check mixed-width cutouts relative to min_slot_width_um.
    if (std::isfinite(min_slot_width_um) && min_slot_width_um > 0.0) {
        for (const auto& op : model.openings) {
            if (op.min_width_um + kZeroGap < min_slot_width_um &&
                op.max_width_um + kZeroGap >= min_slot_width_um) {
                res.uncovered.push_back("An Edge.Cuts cutout has both narrow and wide sections relative to min_slot_width_mm; this check does not partially bridge a cutout.");
                return res;
            }
        }
    }

    const ActiveSurface surf = build_active_surface(model, min_slot_width_um);

    // Verify all outer-face copper lies on board surface (not outside outline or inside an active cutout).
    if (copper_outside_surface(model, surf, fa) || copper_outside_surface(model, surf, ba) ||
        copper_outside_surface(model, surf, fb) || copper_outside_surface(model, surf, bb)) {
        // An envelope outside the model must not hide a failure between other conductors.
        res.uncovered.push_back("Outer-layer copper extends outside the board outline or into a cutout.");
        for (auto* items : {&fa, &ba, &fb, &bb}) {
            std::erase_if(*items, [&](const SurfaceCopper* item) {
                return item->hardware && copper_outside_surface(model, surf, {item});
            });
            if (copper_outside_surface(model, surf, *items)) return res;
        }
    }

    const bool narrow_notch = std::isfinite(min_slot_width_um) && outer_has_narrow_notch(model, min_slot_width_um);

    FaceSolve best;
    auto adopt = [&](FaceSolve cand) {
        if (cand.dist_um < best.dist_um) best = std::move(cand);
    };

    adopt(solve_single_face(surf, fa, fb, "F.Cu"));
    adopt(solve_single_face(surf, ba, bb, "B.Cu"));

    const bool need_cross_face = (!fa.empty() && !bb.empty()) || (!ba.empty() && !fb.empty());
    bool missing_thickness = false;
    if (need_cross_face) {
        if (model.board_thickness_um && *model.board_thickness_um > 0.0) {
            adopt(solve_cross_face(surf, fa, bb, "F.Cu", "B.Cu", *model.board_thickness_um));
            adopt(solve_cross_face(surf, ba, fb, "B.Cu", "F.Cu", *model.board_thickness_um));
        } else {
            missing_thickness = true;
        }
    }

    if (std::isfinite(best.dist_um)) {
        res.distance_um = best.dist_um;
        res.between = std::move(best.between);
        res.path = std::move(best.path);
    }

    if (narrow_notch) {
        res.uncovered.push_back("The outer board outline has a notch narrower than min_slot_width_mm; this check does not bridge narrow outer-edge notches.");
        return res;
    }
    if (missing_thickness) {
        res.uncovered.push_back("Board thickness is not specified; cannot measure the surface path between F.Cu and B.Cu.");
        return res;
    }
    if (!res.distance_um) {
        res.uncovered.push_back("No continuous outer board surface path was found between the domains.");
        return res;
    }
    res.covered = res.uncovered.empty();
    return res;
}

// Monotone-chain convex hull used when min_slot_width_mm is omitted on a concave board outline
// so concave outer-edge notches never receive unverified creepage credit.
std::vector<Vec2> convex_hull_polygon(std::vector<Vec2> pts) {
    if (pts.size() <= 3) return pts;
    std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    pts.erase(std::unique(pts.begin(), pts.end(),
                          [](Vec2 a, Vec2 b) { return norm(a - b) <= 1e-6; }),
              pts.end());
    if (pts.size() <= 3) return pts;
    std::vector<Vec2> hull;
    hull.reserve(pts.size() * 2);
    for (const Vec2 p : pts) {
        while (hull.size() >= 2 && cross(hull.back() - hull[hull.size() - 2], p - hull.back()) <= 1e-6) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    const std::size_t lower_size = hull.size();
    for (std::size_t i = pts.size(); i-- > 0;) {
        const Vec2 p = pts[i];
        while (hull.size() > lower_size && cross(hull.back() - hull[hull.size() - 2], p - hull.back()) <= 1e-6) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    if (!hull.empty()) hull.pop_back();
    return hull;
}

}  // namespace

SurfacePathResult shortest_surface_path(const BoardSurfaceModel& model,
                                        const std::vector<SurfaceCopper>& group_a,
                                        const std::vector<SurfaceCopper>& group_b,
                                        std::optional<double> min_slot_width_um) {
    SurfacePathResult res;
    if (!model.valid) {
        res.uncovered = model.uncovered;
        return res;
    }

    std::vector<const SurfaceCopper*> fa, ba, fb, bb;
    for (const auto& c : group_a) {
        if (c.front) fa.push_back(&c);
        if (c.back) ba.push_back(&c);
    }
    for (const auto& c : group_b) {
        if (c.front) fb.push_back(&c);
        if (c.back) bb.push_back(&c);
    }
    if ((fa.empty() && ba.empty()) || (fb.empty() && bb.empty())) {
        res.uncovered.push_back("At least one domain has no copper on an outer surface.");
        return res;
    }

    if (min_slot_width_um) {
        return solve_at_slot_width(model, fa, ba, fb, bb, *min_slot_width_um);
    }

    // No min_slot_width_mm supplied.
    if (!model.has_openings && model.outer_is_convex) {
        return solve_at_slot_width(model, fa, ba, fb, bb, kInf);
    }

    // Compare bridged (convex outer hull, no same-face opening credit) vs open (actual concave
    // outline and all openings credited). If the actual path is strictly longer, either an
    // opening or a concave outer-edge notch lengthened it, so min_slot_width_mm is required.
    BoardSurfaceModel bridged_model = model;
    if (!model.outer_is_convex) {
        bridged_model.outer_poly = convex_hull_polygon(model.outer_poly);
        bridged_model.outer_arcs.clear();
        bridged_model.outer_is_convex = true;
        bridged_model.outer_bbox = {};
        for (const Vec2 p : bridged_model.outer_poly) bridged_model.outer_bbox.add(p);
    }
    auto bridged = solve_at_slot_width(bridged_model, fa, ba, fb, bb, kInf);
    auto open = solve_at_slot_width(model, fa, ba, fb, bb, 0.0);
    if (!bridged.covered && !open.covered) {
        // Propagate uncovered reasons (e.g. missing board thickness or off-board copper).
        res.distance_um = open.distance_um ? open.distance_um : bridged.distance_um;
        res.between = !open.between.empty() ? std::move(open.between) : std::move(bridged.between);
        res.path = !open.path.empty() ? std::move(open.path) : std::move(bridged.path);
        res.uncovered = !open.uncovered.empty() ? std::move(open.uncovered) : std::move(bridged.uncovered);
        return res;
    }
    if (bridged.covered && open.covered && bridged.distance_um && open.distance_um) {
        if (*open.distance_um <= *bridged.distance_um + 1e-3) {
            return open;
        }
        // An opening or concave outer-edge notch lengthens the surface path, so min_slot_width_mm is needed.
        res.covered = false;
        res.needs_slot_width = true;
        res.distance_um = open.distance_um;
        res.bridged_distance_um = bridged.distance_um;
        res.between = std::move(open.between);
        res.path = std::move(open.path);
        return res;
    }
    // One covered and the other uncovered (e.g. copper touches an opening).
    res.uncovered = !open.uncovered.empty() ? std::move(open.uncovered) : std::move(bridged.uncovered);
    return res;
}

}  // namespace kr::detail
