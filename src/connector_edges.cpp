// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/connector_edges.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "board_shapes.hpp"
#include "kr/placement_io.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kEps = 1e-6;
constexpr double kCorridorEdgeEpsUm = 5.0;
constexpr double kStrictOpeningPadUm = 1.0;

double norm_angle_deg(double deg) {
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (std::abs(a - 360.0) < 1e-9 || std::abs(a) < 1e-9) a = 0.0;
    return a;
}

double norm_pos_rad(double rad) {
    double a = std::fmod(rad, kTwoPi);
    if (a < 0.0) a += kTwoPi;
    if (a >= kTwoPi) a = 0.0;
    return a;
}

double poly_signed_area(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double area2 = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        area2 += cross(poly[i], poly[(i + 1) % n]);
    }
    return 0.5 * area2;
}

Box poly_bbox(const std::vector<Vec2>& poly) {
    Box b;
    for (const Vec2& p : poly) b.add(p);
    return b;
}

bool arc_circumcircle(Vec2 a, Vec2 mid, Vec2 b, Vec2& center, double& radius) {
    const Vec2 u = mid - a;
    const Vec2 v = b - a;
    const double det = 2.0 * cross(u, v);
    if (std::abs(det) <= 1e-9) return false;
    center = {
        a.x + (dot(u, u) * v.y - dot(v, v) * u.y) / det,
        a.y + (dot(v, v) * u.x - dot(u, u) * v.x) / det,
    };
    radius = norm(a - center);
    return std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(radius) && radius > 1e-3;
}

bool angle_on_arc_sweep(double theta, double ang_a, double ang_m, double ang_b) {
    const double ccw_am = norm_pos_rad(ang_m - ang_a);
    const double ccw_ab = norm_pos_rad(ang_b - ang_a);
    const bool ccw = (ccw_am <= ccw_ab);
    if (ccw) {
        const double rel = norm_pos_rad(theta - ang_a);
        return rel <= ccw_ab + 1e-7;
    }
    const double cw_ab = norm_pos_rad(ang_a - ang_b);
    const double rel = norm_pos_rad(ang_a - theta);
    return rel <= cw_ab + 1e-7;
}

bool point_near_arc(Vec2 p, const OutlineArcEdge& arc, double tol_um) {
    if (arc.is_full_circle && arc.radius_um > 1e-3) {
        return std::abs(norm(p - arc.center) - arc.radius_um) <= tol_um;
    }
    Vec2 c{};
    double r = 0.0;
    if (!arc_circumcircle(arc.a, arc.mid, arc.b, c, r)) return false;
    if (std::abs(norm(p - c) - r) > tol_um) return false;
    const double ang_a = std::atan2(arc.a.y - c.y, arc.a.x - c.x);
    const double ang_m = std::atan2(arc.mid.y - c.y, arc.mid.x - c.x);
    const double ang_b = std::atan2(arc.b.y - c.y, arc.b.x - c.x);
    const double theta = std::atan2(p.y - c.y, p.x - c.x);
    if (angle_on_arc_sweep(theta, ang_a, ang_m, ang_b)) return true;
    return norm(p - arc.a) <= tol_um || norm(p - arc.b) <= tol_um;
}

bool chord_covered_by_arc(Vec2 a, Vec2 b, const OutlineArcEdge& arc, double tol_um) {
    if (!point_near_arc(a, arc, tol_um) || !point_near_arc(b, arc, tol_um)) return false;
    Vec2 c{};
    double r = 0.0;
    if (arc.is_full_circle && arc.radius_um > 1e-3) {
        c = arc.center;
        r = arc.radius_um;
    } else if (!arc_circumcircle(arc.a, arc.mid, arc.b, c, r)) {
        return false;
    }
    const double chord_len = norm(b - a);
    // Do not treat a chord spanning more than 60 degrees (e.g. flat side of a D-shape) as an arc chord.
    if (chord_len > r) return false;
    const double half = 0.5 * chord_len;
    const double sagitta = r - std::sqrt(std::max(0.0, r * r - half * half));
    const Vec2 mid_ab = (a + b) * 0.5;
    const double d_mid = std::abs(norm(mid_ab - c) - r);
    if (d_mid > sagitta + tol_um) return false;
    if (arc.is_full_circle) return true;
    const double ang_a = std::atan2(arc.a.y - c.y, arc.a.x - c.x);
    const double ang_m = std::atan2(arc.mid.y - c.y, arc.mid.x - c.x);
    const double ang_b = std::atan2(arc.b.y - c.y, arc.b.x - c.x);
    const double theta_mid = std::atan2(mid_ab.y - c.y, mid_ab.x - c.x);
    return angle_on_arc_sweep(theta_mid, ang_a, ang_m, ang_b);
}

Vec2 orient_outward_normal(Vec2 pt, Vec2 unit_n, const std::vector<Vec2>& outline_um,
                           double max_probe_um) {
    const std::array<double, 4> steps = {
        std::clamp(max_probe_um, 0.5, 10.0),
        0.5,
        25.0,
        100.0,
    };
    for (double step : steps) {
        const bool in_plus = point_in_polygon(pt + unit_n * step, outline_um);
        const bool in_minus = point_in_polygon(pt - unit_n * step, outline_um);
        if (!in_plus && in_minus) return unit_n;
        if (in_plus && !in_minus) return unit_n * -1.0;
    }
    return unit_n;
}

// Compute unit outward normal of edge i -> (i+1) of `poly`, given sign of signed area.
Vec2 edge_outward_normal(const std::vector<Vec2>& poly, std::size_t i, double area_sign) {
    const Vec2 a = poly[i];
    const Vec2 b = poly[(i + 1) % poly.size()];
    const Vec2 e = b - a;
    const double len = norm(e);
    if (len <= 1e-12) return {1.0, 0.0};
    return {area_sign * e.y / len, -area_sign * e.x / len};
}

// True if segment `i` of `outline_um` looks like part of a tessellated curved boundary.
bool segment_is_tessellated_curve(const std::vector<Vec2>& poly, std::size_t i,
                                  double board_span, double& turn_rad_out) {
    const std::size_t n = poly.size();
    if (n < 12 || board_span <= 1e-3) return false;
    const Vec2 a = poly[i];
    const Vec2 b = poly[(i + 1) % n];
    const double len = norm(b - a);
    if (len <= 1e-6 || len > 0.15 * board_span) return false;

    auto edge_dir = [&](std::size_t idx) -> Vec2 {
        const Vec2 d = poly[(idx + 1) % n] - poly[idx];
        const double l = norm(d);
        return l > 1e-12 ? d * (1.0 / l) : Vec2{0.0, 0.0};
    };
    const Vec2 d_cur = edge_dir(i);
    const std::size_t i_prev = (i + n - 1) % n;
    const std::size_t i_next = (i + 1) % n;
    const double len_prev = norm(poly[i] - poly[i_prev]);
    const double len_next = norm(poly[(i_next + 1) % n] - poly[i_next]);
    const Vec2 d_prev = edge_dir(i_prev);
    const Vec2 d_next = edge_dir(i_next);

    auto small_turn = [](Vec2 u, Vec2 v) -> double {
        const double c = std::clamp(dot(u, v), -1.0, 1.0);
        return std::acos(c);
    };
    constexpr double kMinTurn = 0.4 * (kPi / 180.0);
    constexpr double kMaxTurn = 30.0 * (kPi / 180.0);
    const double t_prev = (len_prev <= 0.15 * board_span) ? small_turn(d_prev, d_cur) : 0.0;
    const double t_next = (len_next <= 0.15 * board_span) ? small_turn(d_cur, d_next) : 0.0;
    const bool ok_prev = (t_prev >= kMinTurn && t_prev <= kMaxTurn);
    const bool ok_next = (t_next >= kMinTurn && t_next <= kMaxTurn);
    if (!ok_prev && !ok_next) return false;
    turn_rad_out = (ok_prev && ok_next) ? 0.5 * (t_prev + t_next) : (ok_prev ? t_prev : t_next);
    return true;
}

bool box_intersects_poly_uv(const Box& b, const std::vector<Vec2>& poly) {
    if (poly.size() < 3 || b.empty()) return false;
    const Box pb = poly_bbox(poly);
    if (b.x1 <= pb.x0 + kEps || b.x0 >= pb.x1 - kEps ||
        b.y1 <= pb.y0 + kEps || b.y0 >= pb.y1 - kEps) {
        return false;
    }
    const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    if (point_in_polygon(center, poly)) return true;

    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const Box inner{b.x0 + ex, b.y0 + ey, b.x1 - ex, b.y1 - ey};
    const std::array<Vec2, 4> ic = {{
        {inner.x0, inner.y0}, {inner.x1, inner.y0}, {inner.x1, inner.y1}, {inner.x0, inner.y1}
    }};
    for (const Vec2& c : ic) {
        if (point_in_polygon(c, poly)) return true;
    }
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if (p0.x > inner.x0 && p0.x < inner.x1 && p0.y > inner.y0 && p0.y < inner.y1) return true;
        for (int e = 0; e < 4; ++e) {
            if (segments_intersect(ic[static_cast<std::size_t>(e)],
                                   ic[static_cast<std::size_t>((e + 1) % 4)], p0, p1)) {
                return true;
            }
        }
    }
    return false;
}

// KiCad board-frame rotation (+X right, +Y down; positive angle rotates +X toward -Y).
Vec2 kicad_rot(Vec2 p, double deg) {
    const double a = norm_angle_deg(deg);
    if (std::abs(a) < 1e-9) return p;
    if (std::abs(a - 90.0) < 1e-9) return {p.y, -p.x};
    if (std::abs(a - 180.0) < 1e-9) return {-p.x, -p.y};
    if (std::abs(a - 270.0) < 1e-9) return {-p.y, p.x};
    const double rad = a * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

Vec2 kicad_local_to_world(const PlacementPart& part, Vec2 local_p) {
    return Vec2{part.x_um, part.y_um} + kicad_rot(local_p, part.angle_deg);
}

// Return 0 (+x), 1 (+y), 2 (-x), 3 (-y) in footprint local coordinates, or -1 if no unique face.
int detect_local_mating_face(const Box& body, const Box& copper) {
    const double dx = std::max(0.0, body.x1 - copper.x1) - std::max(0.0, copper.x0 - body.x0);
    const double dy = std::max(0.0, body.y1 - copper.y1) - std::max(0.0, copper.y0 - body.y0);
    if (std::abs(std::abs(dx) - std::abs(dy)) < 1.0) return -1;
    if (std::abs(dx) > std::abs(dy)) return dx > 0.0 ? 0 : 2;
    return dy > 0.0 ? 1 : 3;
}

std::string format_num_trim(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[64];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, decimals);
    if (ec != std::errc{}) return "0";
    std::string s(buf, ptr);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string json_escape_str(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o << '\\' << static_cast<char>(c);
        } else if (c == '\n') {
            o << "\\n";
        } else if (c == '\r') {
            o << "\\r";
        } else if (c == '\t') {
            o << "\\t";
        } else if (c < 0x20) {
            static constexpr char kHex[] = "0123456789abcdef";
            o << "\\u00" << kHex[(c >> 4) & 0xFu] << kHex[c & 0xFu];
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

}  // namespace

OutlineEdgeContact nearest_outline_point_and_normal(
    Vec2 query_um,
    const std::vector<Vec2>& outline_um,
    const std::vector<OutlineArcEdge>& arcs_um) {
    OutlineEdgeContact best;
    if (outline_um.size() < 3) return best;

    const double area = poly_signed_area(outline_um);
    if (std::abs(area) <= 1e-6) return best;
    const double area_sign = area >= 0.0 ? 1.0 : -1.0;

    auto consider = [&](const OutlineEdgeContact& cand) {
        if (!cand.valid) return;
        if (!best.valid) {
            best = cand;
            return;
        }
        // Prefer exact arc geometry when within chord sagitta tolerance of a straight chord.
        if (cand.on_arc && !best.on_arc && cand.distance_um <= best.distance_um + 2.0) {
            best = cand;
            return;
        }
        if (!cand.on_arc && best.on_arc && best.distance_um <= cand.distance_um + 2.0) {
            return;
        }
        if (cand.distance_um + 1e-6 < best.distance_um) {
            best = cand;
            return;
        }
        if (std::abs(cand.distance_um - best.distance_um) <= 1e-6) {
            if (std::tie(cand.point_um.y, cand.point_um.x) <
                std::tie(best.point_um.y, best.point_um.x)) {
                best = cand;
            }
        }
    };

    // 1. Evaluate exact curved edges (gr_circle / gr_arc).
    for (const OutlineArcEdge& arc : arcs_um) {
        OutlineEdgeContact cand;
        if (arc.is_full_circle && arc.radius_um > 1e-3) {
            const Vec2 v = query_um - arc.center;
            const double d_c = norm(v);
            const Vec2 u = d_c > 1e-9 ? v * (1.0 / d_c) : Vec2{1.0, 0.0};
            cand.valid = true;
            cand.point_um = arc.center + u * arc.radius_um;
            cand.distance_um = std::abs(d_c - arc.radius_um);
            cand.outward_normal = orient_outward_normal(
                cand.point_um, u, outline_um, std::min(10.0, 0.1 * arc.radius_um));
            cand.on_arc = true;
            cand.radius_um = arc.radius_um;
        } else {
            Vec2 c{};
            double r = 0.0;
            if (!arc_circumcircle(arc.a, arc.mid, arc.b, c, r)) continue;
            const double ang_a = std::atan2(arc.a.y - c.y, arc.a.x - c.x);
            const double ang_m = std::atan2(arc.mid.y - c.y, arc.mid.x - c.x);
            const double ang_b = std::atan2(arc.b.y - c.y, arc.b.x - c.x);
            const double theta = std::atan2(query_um.y - c.y, query_um.x - c.x);
            Vec2 pt{};
            double dist = 0.0;
            if (angle_on_arc_sweep(theta, ang_a, ang_m, ang_b)) {
                const Vec2 u{std::cos(theta), std::sin(theta)};
                pt = c + u * r;
                dist = std::abs(norm(query_um - c) - r);
            } else {
                const double da = norm(query_um - arc.a);
                const double db = norm(query_um - arc.b);
                if (da <= db) {
                    pt = arc.a;
                    dist = da;
                } else {
                    pt = arc.b;
                    dist = db;
                }
            }
            const Vec2 radial = pt - c;
            const double rl = norm(radial);
            if (rl <= 1e-9) continue;
            const Vec2 u = radial * (1.0 / rl);
            cand.valid = true;
            cand.point_um = pt;
            cand.distance_um = dist;
            cand.outward_normal = orient_outward_normal(pt, u, outline_um, std::min(10.0, 0.1 * r));
            cand.on_arc = true;
            cand.radius_um = r;
        }
        cand.outward_angle_deg =
            norm_angle_deg(std::atan2(cand.outward_normal.y, cand.outward_normal.x) * (180.0 / kPi));
        consider(cand);
    }

    // 2. Evaluate polygon segments (skipping tessellated chords already covered by exact arcs).
    const Box bb = poly_bbox(outline_um);
    const double span = std::max(bb.x1 - bb.x0, bb.y1 - bb.y0);
    const std::size_t n = outline_um.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = outline_um[i];
        const Vec2 b = outline_um[(i + 1) % n];
        const Vec2 e = b - a;
        const double l2 = dot(e, e);
        if (l2 <= 1e-12) continue;

        if (!arcs_um.empty()) {
            bool covered_by_arc = false;
            for (const OutlineArcEdge& arc : arcs_um) {
                if (chord_covered_by_arc(a, b, arc, 2.5)) {
                    covered_by_arc = true;
                    break;
                }
            }
            if (covered_by_arc) continue;
        }

        const double t = std::clamp(dot(query_um - a, e) / l2, 0.0, 1.0);
        const Vec2 pt = a + e * t;
        const double dist = norm(query_um - pt);
        Vec2 normal = edge_outward_normal(outline_um, i, area_sign);

        OutlineEdgeContact cand;
        cand.valid = true;
        cand.point_um = pt;
        cand.distance_um = dist;
        cand.on_arc = false;

        double turn_rad = 0.0;
        if (arcs_um.empty() && segment_is_tessellated_curve(outline_um, i, span, turn_rad)) {
            const Vec2 n_prev = edge_outward_normal(outline_um, (i + n - 1) % n, area_sign);
            const Vec2 n_next = edge_outward_normal(outline_um, (i + 1) % n, area_sign);
            Vec2 nv0 = normal;
            if (dot(n_prev, normal) > 0.85) {
                const Vec2 sum = n_prev + normal;
                if (norm(sum) > 1e-9) nv0 = sum * (1.0 / norm(sum));
            }
            Vec2 nv1 = normal;
            if (dot(normal, n_next) > 0.85) {
                const Vec2 sum = normal + n_next;
                if (norm(sum) > 1e-9) nv1 = sum * (1.0 / norm(sum));
            }
            const Vec2 interp = nv0 * (1.0 - t) + nv1 * t;
            if (norm(interp) > 1e-9) normal = interp * (1.0 / norm(interp));
            cand.on_arc = true;
            const double half_sin = std::sin(0.5 * turn_rad);
            if (half_sin > 1e-6) cand.radius_um = std::sqrt(l2) / (2.0 * half_sin);
        }

        cand.outward_normal = normal;
        cand.outward_angle_deg =
            norm_angle_deg(std::atan2(normal.y, normal.x) * (180.0 / kPi));
        consider(cand);
    }

    return best;
}

bool outline_has_curved_edges(const std::vector<Vec2>& outline_um,
                              const std::vector<OutlineArcEdge>& arcs_um) {
    if (!arcs_um.empty()) return true;
    if (outline_um.size() < 12) return false;
    const Box bb = poly_bbox(outline_um);
    const double span = std::max(bb.x1 - bb.x0, bb.y1 - bb.y0);
    for (std::size_t i = 0; i < outline_um.size(); ++i) {
        double turn_rad = 0.0;
        if (segment_is_tessellated_curve(outline_um, i, span, turn_rad)) return true;
    }
    return false;
}

std::vector<OutlineArcEdge> extract_outer_outline_arcs(const KiCadPcb& pcb,
                                                       const std::vector<Vec2>& outer_outline_um,
                                                       bool flip_y) {
    std::vector<OutlineArcEdge> out;
    if (outer_outline_um.size() < 3) return out;
    std::vector<Box> skipped;
    const auto edges = detail::board_edges(pcb, skipped);
    auto map_pt = [&](Vec2 p) -> Vec2 { return flip_y ? Vec2{p.x, -p.y} : p; };
    for (const auto& e : edges) {
        if (!e.mid) continue;
        const Vec2 a = map_pt(e.a);
        const Vec2 mid = map_pt(*e.mid);
        const Vec2 b = map_pt(e.b);
        if (dist_point_polyline_closed(a, outer_outline_um) > 50.0 ||
            dist_point_polyline_closed(mid, outer_outline_um) > 50.0 ||
            dist_point_polyline_closed(b, outer_outline_um) > 50.0) {
            continue;
        }
        Vec2 c{};
        double r = 0.0;
        if (!arc_circumcircle(a, mid, b, c, r)) continue;
        OutlineArcEdge arc;
        arc.a = a;
        arc.mid = mid;
        arc.b = b;
        arc.center = c;
        arc.radius_um = r;
        out.push_back(arc);
    }
    return out;
}

MatingCorridorResult check_connector_mating_corridor(
    const std::vector<Vec2>& outline_um,
    const std::vector<std::vector<Vec2>>& cutouts_um,
    const std::vector<Vec2>& body_corners_um,
    const std::vector<Vec2>& copper_corners_um,
    Vec2 mating_dir,
    double plug_clearance_um) {
    (void)cutouts_um;
    MatingCorridorResult res;
    if (outline_um.size() < 3 || body_corners_um.empty() || copper_corners_um.empty()) {
        res.free_path = false;
        res.reason = "The board outline or connector geometry is missing.";
        return res;
    }
    const double dir_len = norm(mating_dir);
    if (!(dir_len > 1e-9)) {
        res.free_path = false;
        res.reason = "The connector mating direction is invalid.";
        return res;
    }
    const Vec2 u = mating_dir * (1.0 / dir_len);
    const Vec2 v{-u.y, u.x};
    auto to_uv = [&](Vec2 p) -> Vec2 { return {dot(p, u), dot(p, v)}; };
    auto to_world = [&](double uc, double vc) -> Vec2 { return u * uc + v * vc; };

    double body_u_max = -std::numeric_limits<double>::infinity();
    double body_v_min = std::numeric_limits<double>::infinity();
    double body_v_max = -std::numeric_limits<double>::infinity();
    for (const Vec2& p : body_corners_um) {
        const Vec2 uv = to_uv(p);
        body_u_max = std::max(body_u_max, uv.x);
        body_v_min = std::min(body_v_min, uv.y);
        body_v_max = std::max(body_v_max, uv.y);
    }
    double cu_u_min = std::numeric_limits<double>::infinity();
    double cu_u_max = -std::numeric_limits<double>::infinity();
    double cu_v_min = std::numeric_limits<double>::infinity();
    double cu_v_max = -std::numeric_limits<double>::infinity();
    for (const Vec2& p : copper_corners_um) {
        const Vec2 uv = to_uv(p);
        cu_u_min = std::min(cu_u_min, uv.x);
        cu_u_max = std::max(cu_u_max, uv.x);
        cu_v_min = std::min(cu_v_min, uv.y);
        cu_v_max = std::max(cu_v_max, uv.y);
    }

    const double clr = std::max(0.0, plug_clearance_um);
    const double body_width = std::max(0.0, body_v_max - body_v_min);
    const double required_width = body_width + clr;
    const double half_clr = 0.5 * clr;
    const double v_lo = body_v_min - half_clr;
    const double v_hi = body_v_max + half_clr;
    const double v_mid = 0.5 * (body_v_min + body_v_max);
    const double u_origin = 0.5 * (cu_u_min + cu_u_max);

    res.corridor_width_um = required_width;
    res.available_opening_um = required_width;

    std::vector<Vec2> poly_uv;
    poly_uv.reserve(outline_um.size());
    double outline_u_max = -std::numeric_limits<double>::infinity();
    for (const Vec2& p : outline_um) {
        const Vec2 uv = to_uv(p);
        outline_u_max = std::max(outline_u_max, uv.x);
        poly_uv.push_back(uv);
    }
    const double far_u = outline_u_max + std::max(5000.0, required_width);

    // 1. Cast the centerline ray from the copper center along +u to find edge crossings.
    auto ray_hits = [&](double vy) {
        std::vector<double> hits;
        const std::size_t n = poly_uv.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 a = poly_uv[i];
            const Vec2 b = poly_uv[(i + 1) % n];
            if ((a.y > vy) == (b.y > vy)) continue;
            const double ux = a.x + (vy - a.y) / (b.y - a.y) * (b.x - a.x);
            if (ux > u_origin - kEps) hits.push_back(ux);
        }
        std::sort(hits.begin(), hits.end());
        return hits;
    };

    std::vector<double> hits = ray_hits(v_mid);
    if (hits.empty() || (hits.size() % 2 == 0)) {
        const auto h_plus = ray_hits(v_mid + 0.25);
        const auto h_minus = ray_hits(v_mid - 0.25);
        if (h_plus.size() % 2 == 1) hits = h_plus;
        else if (h_minus.size() % 2 == 1) hits = h_minus;
    }

    if (hits.empty()) {
        res.free_path = false;
        res.available_opening_um = 0.0;
        res.reason = "The mating face has no crossing to the board exterior.";
        return res;
    }

    const double u_exit = hits.front();
    res.in_recess = (u_exit < outline_u_max - 50.0);

    if (hits.size() >= 3) {
        res.free_path = false;
        res.in_recess = true;
        res.available_opening_um = 0.0;
        res.blocker_um = to_world(hits[1], v_mid);
        res.reason = "The board outline blocks the path from the mating face to the outside.";
        return res;
    }

    // 2. Check the full corridor of width (body width + plug clearance) past the mating edge.
    auto first_ray_hit = [&](double vy) -> double {
        const auto h = ray_hits(vy);
        return h.empty() ? std::numeric_limits<double>::infinity() : h.front();
    };
    const double near_center = std::min(first_ray_hit(v_mid - 1.0), first_ray_hit(v_mid + 1.0));
    double min_cu_exit = u_exit;
    for (double vy : {cu_v_min + 1.0, cu_v_max - 1.0, body_v_min + 1.0, body_v_max - 1.0}) {
        min_cu_exit = std::min(min_cu_exit, first_ray_hit(vy));
    }

    double u_start = u_exit + kCorridorEdgeEpsUm;
    if (near_center < u_exit - 50.0) {
        u_start = std::min(u_start, near_center + kCorridorEdgeEpsUm);
    }
    if (body_u_max > min_cu_exit + kCorridorEdgeEpsUm && body_u_max < u_exit - kCorridorEdgeEpsUm) {
        u_start = std::min(u_start, body_u_max + kCorridorEdgeEpsUm);
    }
    if (u_start >= outline_u_max - kEps) {
        res.free_path = true;
        return res;
    }

    // Inflate transversely by 1 um so an opening equal to body + clearance (not strictly wider) fails.
    const Box corridor_strict{u_start, v_lo - kStrictOpeningPadUm, far_u, v_hi + kStrictOpeningPadUm};
    if (!box_intersects_poly_uv(corridor_strict, poly_uv)) {
        res.free_path = true;
        return res;
    }

    // Measure the available unobstructed opening width and locate the first blocker.
    res.free_path = false;
    bool centerline_blocked = false;
    double max_lo = -std::numeric_limits<double>::infinity();
    double min_hi = std::numeric_limits<double>::infinity();
    double best_blocker_u = std::numeric_limits<double>::infinity();
    Vec2 best_blocker_uv{u_start, v_mid};

    const std::size_t n = poly_uv.size();
    for (std::size_t i = 0; i < n; ++i) {
        Vec2 a = poly_uv[i];
        Vec2 b = poly_uv[(i + 1) % n];
        if (a.x < u_start && b.x < u_start) continue;
        // Clip segment (a, b) to half-space x >= u_start.
        if (a.x < u_start && b.x >= u_start) {
            const double t = (u_start - a.x) / (b.x - a.x);
            a = {u_start, a.y + t * (b.y - a.y)};
        } else if (b.x < u_start && a.x >= u_start) {
            const double t = (u_start - b.x) / (a.x - b.x);
            b = {u_start, b.y + t * (a.y - b.y)};
        }

        // Check if this clipped outline edge crosses the centerline v = v_mid.
        if ((a.y <= v_mid && b.y >= v_mid) || (b.y <= v_mid && a.y >= v_mid)) {
            centerline_blocked = true;
            double ux = std::min(a.x, b.x);
            if (std::abs(b.y - a.y) > 1e-9) {
                ux = a.x + (v_mid - a.y) / (b.y - a.y) * (b.x - a.x);
            }
            if (ux < best_blocker_u) {
                best_blocker_u = ux;
                best_blocker_uv = {ux, v_mid};
            }
        } else if (a.y < v_mid && b.y < v_mid) {
            const double hi_end = std::max(a.y, b.y);
            if (hi_end > max_lo) max_lo = hi_end;
            if (hi_end >= v_lo - kStrictOpeningPadUm) {
                const Vec2 hit_pt = (a.y >= b.y) ? a : b;
                if (hit_pt.x < best_blocker_u) {
                    best_blocker_u = hit_pt.x;
                    best_blocker_uv = hit_pt;
                }
            }
        } else if (a.y > v_mid && b.y > v_mid) {
            const double lo_end = std::min(a.y, b.y);
            if (lo_end < min_hi) min_hi = lo_end;
            if (lo_end <= v_hi + kStrictOpeningPadUm) {
                const Vec2 hit_pt = (a.y <= b.y) ? a : b;
                if (hit_pt.x < best_blocker_u) {
                    best_blocker_u = hit_pt.x;
                    best_blocker_uv = hit_pt;
                }
            }
        }
    }

    if (centerline_blocked || point_in_polygon({u_start + 1.0, v_mid}, poly_uv)) {
        res.available_opening_um = 0.0;
    } else if (std::isfinite(max_lo) && std::isfinite(min_hi)) {
        res.available_opening_um = std::max(0.0, min_hi - max_lo);
    } else if (std::isfinite(max_lo)) {
        res.available_opening_um = std::max(0.0, (body_v_max - max_lo) + half_clr);
    } else if (std::isfinite(min_hi)) {
        res.available_opening_um = std::max(0.0, (min_hi - body_v_min) + half_clr);
    } else {
        res.available_opening_um = 0.0;
    }
    res.blocker_um = to_world(best_blocker_uv.x, best_blocker_uv.y);
    res.reason = "The opening (" + format_num_trim(res.available_opening_um / 1000.0, 3) +
                 " mm) is too narrow for the connector body and plug clearance (" +
                 format_num_trim(res.corridor_width_um / 1000.0, 3) + " mm).";
    return res;
}

const char* connector_mating_code_name(ConnectorMatingIssue issue) {
    switch (issue) {
        case ConnectorMatingIssue::MatingFaceBlocked: return "connector.mating_face_blocked";
    }
    throw std::logic_error("Unknown connector mating issue");
}

ConnectorMatingReport audit_connector_mating_access(const KiCadPcb& pcb,
                                                    const ConnectorMatingAuditOptions& options) {
    ConnectorMatingReport report;
    const PlacementBoard pboard = extract_placement_board(pcb);
    if (!pboard.has_outline()) return report;

    // Pick the largest outer outline polygon (KiCad Y-down frame).
    std::size_t best_idx = 0;
    double best_area = -1.0;
    for (std::size_t i = 0; i < pboard.outlines.size(); ++i) {
        const double area = std::abs(poly_signed_area(pboard.outlines[i]));
        if (area > best_area) {
            best_area = area;
            best_idx = i;
        }
    }
    const std::vector<Vec2>& outline = pboard.outlines[best_idx];
    if (outline.size() < 3) return report;

    std::vector<std::vector<Vec2>> cutouts;
    for (const Shape& cut : pboard.cutouts) {
        if (cut.kind == Shape::Kind::Polygon && cut.pts.size() >= 3) {
            cutouts.push_back(cut.pts);
        }
    }

    // Map footprint top_level_index to DNP flag.
    auto is_dnp = [&](const PlacementPart& part) {
        for (const auto& fp : pcb.footprints) {
            if (fp.top_level_index == part.top_level_index && fp.reference == part.reference) {
                return fp.dnp;
            }
        }
        return false;
    };

    for (const PlacementPart& part : pboard.parts) {
        if (is_dnp(part)) continue;

        // Same connector classification as the placer (item 103).
        std::string id;
        for (char c : part.footprint + " " + part.value) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != '_' && c != '-' && c != ' ') id += c;
        }
        const auto has = [&](std::string_view token) { return id.find(token) != std::string::npos; };
        const bool header = has("pinheader") || has("pinsocket");
        const bool named = part.reference.size() > 1 &&
                           (part.reference[0] == 'J' || part.reference[0] == 'P') &&
                           part.reference[1] >= '0' && part.reference[1] <= '9';
        if ((!named && !header && !has("connector")) ||
            has("button") || has("push") || has("switch") || has("tactile")) {
            continue;
        }
        const bool vertical = header && !has("horizontal") && !has("rightangle") && !has("angled");
        if (vertical) continue;

        // Build local copper bounds from copper pads (in KiCad footprint local frame).
        Box local_copper;
        bool has_copper_pad = false;
        for (const auto& pad : part.pads) {
            if (!pad.has_copper()) continue;
            has_copper_pad = true;
            const double rel_deg = pad.rotation_deg - part.angle_deg;
            const Vec2 axis = kicad_rot({1.0, 0.0}, -rel_deg);
            const double hx = 0.5 * (std::abs(axis.x) * pad.size_um.x + std::abs(axis.y) * pad.size_um.y);
            const double hy = 0.5 * (std::abs(axis.y) * pad.size_um.x + std::abs(axis.x) * pad.size_um.y);
            local_copper.add(pad.local_position_um - Vec2{hx, hy});
            local_copper.add(pad.local_position_um + Vec2{hx, hy});
        }
        if (!has_copper_pad || local_copper.empty()) continue;

        // Require explicit fabrication body outline with a unique mating face extension.
        Box local_body = part.local_body_um;
        if (local_body.empty()) continue;

        const int face = detect_local_mating_face(local_body, local_copper);
        if (face < 0) continue;

        const std::array<Vec2, 4> local_dirs = {{{1.0, 0.0}, {0.0, 1.0}, {-1.0, 0.0}, {0.0, -1.0}}};
        const Vec2 mating_dir = kicad_rot(local_dirs[static_cast<std::size_t>(face)], part.angle_deg);

        const std::vector<Vec2> body_corners = {
            kicad_local_to_world(part, {local_body.x0, local_body.y0}),
            kicad_local_to_world(part, {local_body.x1, local_body.y0}),
            kicad_local_to_world(part, {local_body.x1, local_body.y1}),
            kicad_local_to_world(part, {local_body.x0, local_body.y1}),
        };
        const std::vector<Vec2> copper_corners = {
            kicad_local_to_world(part, {local_copper.x0, local_copper.y0}),
            kicad_local_to_world(part, {local_copper.x1, local_copper.y0}),
            kicad_local_to_world(part, {local_copper.x1, local_copper.y1}),
            kicad_local_to_world(part, {local_copper.x0, local_copper.y1}),
        };

        // Determine if the connector mating face meets the board edge (not an internal connector).
        const Vec2 u = mating_dir * (1.0 / norm(mating_dir));
        const Vec2 v{-u.y, u.x};
        double body_u_max = -std::numeric_limits<double>::infinity();
        double body_v_min = std::numeric_limits<double>::infinity();
        double body_v_max = -std::numeric_limits<double>::infinity();
        for (const Vec2& p : body_corners) {
            body_u_max = std::max(body_u_max, dot(p, u));
            body_v_min = std::min(body_v_min, dot(p, v));
            body_v_max = std::max(body_v_max, dot(p, v));
        }
        double cu_u_min = std::numeric_limits<double>::infinity();
        double cu_u_max = -std::numeric_limits<double>::infinity();
        for (const Vec2& p : copper_corners) {
            cu_u_min = std::min(cu_u_min, dot(p, u));
            cu_u_max = std::max(cu_u_max, dot(p, u));
        }
        const double u_origin = 0.5 * (cu_u_min + cu_u_max);
        const double v_mid = 0.5 * (body_v_min + body_v_max);

        // Find first crossing of the board outline along +u from copper center.
        double first_exit_u = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < outline.size(); ++i) {
            const Vec2 a{dot(outline[i], u), dot(outline[i], v)};
            const Vec2 b{dot(outline[(i + 1) % outline.size()], u),
                         dot(outline[(i + 1) % outline.size()], v)};
            if ((a.y > v_mid) == (b.y > v_mid)) continue;
            const double ux = a.x + (v_mid - a.y) / (b.y - a.y) * (b.x - a.x);
            if (ux > u_origin - kEps && ux < first_exit_u) first_exit_u = ux;
        }
        if (!std::isfinite(first_exit_u)) continue;
        // Skip internal connectors whose mating face is far from the board edge.
        if (first_exit_u - body_u_max > options.max_edge_distance_um) continue;

        ++report.connectors_checked;
        const MatingCorridorResult corridor = check_connector_mating_corridor(
            outline, cutouts, body_corners, copper_corners, mating_dir, options.plug_clearance_um);
        if (!corridor.free_path) {
            ConnectorMatingFinding f;
            f.issue = ConnectorMatingIssue::MatingFaceBlocked;
            f.reference = part.reference;
            f.footprint = part.footprint;
            f.layer = (part.side == PlacementSide::Back) ? "B.Cu" : "F.Cu";
            f.position_um = {part.x_um, part.y_um};
            f.mating_dir = u;
            f.body_width_um = std::max(0.0, body_v_max - body_v_min);
            f.required_opening_um = corridor.corridor_width_um;
            f.available_opening_um = corridor.available_opening_um;
            f.blocker_um = corridor.blocker_um;
            f.reason = "Connector " + part.reference + " has no free path from its mating face to the outside. " +
                       corridor.reason;
            report.findings.push_back(std::move(f));
        }
    }

    std::sort(report.findings.begin(), report.findings.end(),
              [](const ConnectorMatingFinding& a, const ConnectorMatingFinding& b) {
                  return std::tie(a.reference, a.position_um.x, a.position_um.y, a.layer) <
                         std::tie(b.reference, b.position_um.x, b.position_um.y, b.layer);
              });
    return report;
}

std::string format_connector_mating_json(const ConnectorMatingReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"connectors_checked\":" << report.connectors_checked
      << ",\"passed\":" << (report.passed() ? "true" : "false")
      << ",\"findings\":[";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        if (i) o << ",";
        o << "\n    {\"code\":" << json_escape_str(connector_mating_code_name(f.issue))
          << ",\"reference\":" << json_escape_str(f.reference)
          << ",\"footprint\":" << json_escape_str(f.footprint)
          << ",\"layer\":" << json_escape_str(f.layer)
          << ",\"position_mm\":[" << format_num_trim(f.position_um.x / 1000.0, 4) << ","
          << format_num_trim(f.position_um.y / 1000.0, 4) << "]"
          << ",\"mating_dir\":[" << format_num_trim(f.mating_dir.x, 4) << ","
          << format_num_trim(f.mating_dir.y, 4) << "]"
          << ",\"body_width_mm\":" << format_num_trim(f.body_width_um / 1000.0, 4)
          << ",\"required_opening_mm\":" << format_num_trim(f.required_opening_um / 1000.0, 4)
          << ",\"available_opening_mm\":" << format_num_trim(f.available_opening_um / 1000.0, 4)
          << ",\"blocker_mm\":";
        if (f.blocker_um) {
            o << "[" << format_num_trim(f.blocker_um->x / 1000.0, 4) << ","
              << format_num_trim(f.blocker_um->y / 1000.0, 4) << "]";
        } else {
            o << "null";
        }
        o << ",\"reason\":" << json_escape_str(f.reason) << "}";
    }
    o << "]}";
    return o.str();
}

}  // namespace kr
