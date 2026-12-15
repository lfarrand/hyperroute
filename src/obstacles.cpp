// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "obstacles.hpp"

#include <cmath>
#include <sstream>

namespace kr::detail {

double net_clearance(const Board& b, int net, const RouterOptions& opt) {
    double c = (net >= 0 && net < static_cast<int>(b.nets.size())) ? b.nets[net].clearance : b.default_clearance;
    return std::max(c, opt.min_clearance_um) + opt.clearance_margin_um;
}

double routed_margin(const Board& b, const RouterOptions& opt) {
    const double upu = b.units_per_um();
    const double unit_um = upu > 0 ? 1.0 / upu : 0.0;
    const double m = std::max(std::max(0.0, opt.routed_margin_um), 2.0 * unit_um);
    return std::min(m, std::max(0.0, opt.clearance_margin_um));
}

double static_extra_margin(const Board& b, const RouterOptions& opt) {
    return std::max(0.0, opt.clearance_margin_um - routed_margin(b, opt));
}

double routed_clearance(const Board& b, int net, const RouterOptions& opt) {
    return net_clearance(b, net, opt) - static_extra_margin(b, opt);
}

RouterOptions with_margin(const RouterOptions& opt) {
    RouterOptions o = opt;
    o.edge_clearance_um += opt.clearance_margin_um;
    o.hole_clearance_um += opt.clearance_margin_um;
    o.hole_to_hole_um += opt.clearance_margin_um;
    return o;
}

namespace {

// Classify each loop in Board::boundaries using the same even-odd nesting rule as
// Board::inside_outline(): a loop enclosed by an odd number of other boundary loops is an
// inner board-hole (cutout) loop, while even nesting depth is an outer board outline.
std::vector<uint8_t> classify_boundary_holes(const Board& b) {
    const std::size_t nb = b.boundaries.size();
    std::vector<uint8_t> is_hole(nb, 0);
    if (nb < 2) return is_hole;
    std::vector<Box> bboxes(nb);
    for (std::size_t i = 0; i < nb; ++i)
        for (Vec2 p : b.boundaries[i]) bboxes[i].add(p);
    for (std::size_t i = 0; i < nb; ++i) {
        const auto& poly = b.boundaries[i];
        if (poly.size() < 3) continue;
        int depth = 0;
        for (std::size_t j = 0; j < nb; ++j) {
            if (i == j || b.boundaries[j].size() < 3) continue;
            if (bboxes[j].x0 > bboxes[i].x0 + kZeroGap || bboxes[j].x1 < bboxes[i].x1 - kZeroGap ||
                bboxes[j].y0 > bboxes[i].y0 + kZeroGap || bboxes[j].y1 < bboxes[i].y1 - kZeroGap)
                continue;
            Vec2 probe = poly[0];
            bool picked = false;
            for (std::size_t k = 0; k < poly.size(); ++k) {
                if (dist_point_polyline_closed(poly[k], b.boundaries[j]) > kZeroGap) {
                    probe = poly[k];
                    picked = true;
                    break;
                }
            }
            if (!picked) {
                for (std::size_t k = 0; k < poly.size(); ++k) {
                    const Vec2 mid = (poly[k] + poly[(k + 1) % poly.size()]) * 0.5;
                    if (dist_point_polyline_closed(mid, b.boundaries[j]) > kZeroGap) {
                        probe = mid;
                        break;
                    }
                }
            }
            if (point_in_polygon(probe, b.boundaries[j])) ++depth;
        }
        is_hole[i] = (depth % 2 == 1) ? 1 : 0;
    }
    return is_hole;
}

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 <= 0.0) return a;
    const double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return a + ab * t;
}

// Return the point `q` on segment `[e0, e1]` closest to segment `[a, b]`, and the exact distance.
std::pair<Vec2, double> closest_on_edge_to_segment(Vec2 a, Vec2 b, Vec2 e0, Vec2 e1) {
    if (segments_intersect(a, b, e0, e1)) {
        const Vec2 d = b - a, ev = e1 - e0;
        const double denom = cross(d, ev);
        const double scale = std::max(std::max(std::fabs(d.x), std::fabs(d.y)),
                                      std::max(std::max(std::fabs(ev.x), std::fabs(ev.y)), 1.0));
        if (std::fabs(denom) > 1e-12 * scale * scale) {
            const double s = std::clamp(cross(e0 - a, d) / denom, 0.0, 1.0);
            return {e0 + ev * s, 0.0};
        }
        // Collinear overlap: project segment [a, b] onto [e0, e1] and pick overlap midpoint.
        const double len2 = dot(ev, ev);
        if (len2 > 0.0) {
            const double sa = std::clamp(dot(a - e0, ev) / len2, 0.0, 1.0);
            const double sb = std::clamp(dot(b - e0, ev) / len2, 0.0, 1.0);
            return {e0 + ev * (0.5 * (sa + sb)), 0.0};
        }
        return {e0, 0.0};
    }
    Vec2 best_q = e0;
    double best_d = 1e300;
    auto consider = [&](Vec2 q, double d) {
        if (d < best_d) {
            best_d = d;
            best_q = q;
        }
    };
    const Vec2 qa = closest_point_on_segment(a, e0, e1);
    consider(qa, norm(a - qa));
    const Vec2 qb = closest_point_on_segment(b, e0, e1);
    consider(qb, norm(b - qb));
    consider(e0, dist_point_segment(e0, a, b));
    consider(e1, dist_point_segment(e1, a, b));
    return {best_q, best_d};
}

}  // namespace

std::vector<StaticItem> build_static_items(const Board& b, const RouterOptions& opt, bool claimable_masks) {
    std::vector<StaticItem> items;
    int nl = static_cast<int>(b.layers.size());
    for (const auto& pad : b.pads) {
        std::vector<bool> on(nl, false);
        for (const auto& c : pad.copper) {
            if (c.layer == -1)
                std::fill(on.begin(), on.end(), true);
            else if (c.layer < nl)
                on[c.layer] = true;
        }
        int count = 0;
        for (bool v : on) count += v ? 1 : 0;
        for (const auto& c : pad.copper) {
            StaticItem it;
            it.kind = StaticItem::Kind::Pad;
            it.layer = c.layer;
            it.net = pad.net;
            it.clearance = net_clearance(b, pad.net, opt);
            it.multilayer = count > 1;
            it.shape = c.shape;
            items.push_back(std::move(it));
        }
    }
    for (const auto& pad : b.pad_clearances) {
        StaticItem it;
        it.net = pad.net;
        it.pad_floor = pad.floor + opt.clearance_margin_um;
        it.clearance = std::max(it.pad_floor, net_clearance(b, pad.net, opt));
        for (const auto& copper : pad.copper) {
            it.layer = copper.layer;
            it.shape = copper.shape;
            items.push_back(it);
        }
        it.layer = -1;
        it.multilayer = it.pad_hole = true;
        it.clearance = std::max(it.clearance, opt.hole_clearance_um);
        for (const auto& hole : pad.holes) {
            it.shape = hole;
            items.push_back(it);
        }
    }
    for (const auto& ko : b.keepouts) {
        if (ko.kind == Keepout::Kind::Mask && ko.claimable && !claimable_masks) continue;
        StaticItem it;
        it.kind = ko.kind == Keepout::Kind::Via    ? StaticItem::Kind::ViaKeepout
                  : ko.kind == Keepout::Kind::Wire ? StaticItem::Kind::WireKeepout
                  : ko.kind == Keepout::Kind::Mask ? StaticItem::Kind::MaskKeepout
                  : ko.allowed_net >= 0 ? StaticItem::Kind::FixedCopper
                                                   : StaticItem::Kind::Keepout;
        it.layer = ko.layer;
        it.net = ko.allowed_net;
        if (ko.kind == Keepout::Kind::Mask) {
            it.mask_via_clearance = std::max(ko.via_clearance, ko.clearance) + opt.clearance_margin_um;
            it.clearance = std::max(0.0, ko.clearance) + opt.clearance_margin_um;
        } else if (it.net >= 0)
            it.clearance = net_clearance(b, it.net, opt);
        it.shape = ko.shape;
        it.name = ko.name;
        items.push_back(std::move(it));
    }
    for (const auto& w : b.fixed_wires) {
        for (std::size_t i = 0; i < w.pts.size(); ++i) {
            if (i + 1 == w.pts.size() && w.pts.size() > 1) break;
            Vec2 a = w.pts[i], c = w.pts.size() > 1 ? w.pts[i + 1] : w.pts[i];
            StaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.layer = w.layer;
            it.net = w.net;
            it.clearance = net_clearance(b, w.net, opt);
            it.shape = Shape::capsule(a, c, w.width / 2);
            items.push_back(std::move(it));
        }
    }
    for (const auto& v : b.fixed_vias) {
        StaticItem it;
        it.kind = StaticItem::Kind::FixedCopper;
        it.layer = -1;
        it.net = v.net;
        it.clearance = net_clearance(b, v.net, opt);
        it.multilayer = true;
        it.shape = Shape::circle(v.pos, b.vias[v.padstack].diameter / 2);
        items.push_back(it);
        // Its hole, with hole clearance: keeps other nets' copper (and new vias' holes)
        // away from the drill as well as from the annular ring.
        double drill = b.vias[v.padstack].drill;
        if (drill > 0) {
            it.shape = Shape::circle(v.pos, drill / 2);
            it.clearance = opt.hole_clearance_um;
            it.drill = drill;
            items.push_back(it);
        }
    }
    const std::vector<uint8_t> boundary_holes = classify_boundary_holes(b);
    for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
        const auto& poly = b.boundaries[bi];
        const bool hole_loop = boundary_holes[bi] != 0;
        for (std::size_t i = 0; i < poly.size(); ++i) {
            StaticItem it;
            it.kind = StaticItem::Kind::Edge;
            it.layer = -1;
            it.net = -1;
            it.clearance = opt.edge_clearance_um;
            it.shape = Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0);
            it.is_cutout = hole_loop;
            items.push_back(std::move(it));
        }
    }
    // Board cut-outs (holes in Edge.Cuts, exported by KiCad as solid signal keepouts) are real
    // board edges and must enforce copper-to-edge clearance, not only ordinary keepout clearance.
    for (const auto& cutout : b.cutouts) {
        StaticItem it;
        it.kind = StaticItem::Kind::Edge;
        it.layer = -1;
        it.net = -1;
        it.clearance = opt.edge_clearance_um;
        it.shape = cutout;
        it.is_cutout = true;
        items.push_back(std::move(it));
    }
    return items;
}

namespace {

bool point_strictly_on_board(const Board& b, Vec2 p) {
    if (!b.inside_outline(p) || b.dist_to_outline(p) <= kZeroGap) return false;
    for (const auto& cut : b.cutouts)
        if (dist_point_shape(p, cut) <= kZeroGap) return false;
    return true;
}

// Given a point `q` on boundary edge `[e0, e1]` that lies strictly inside a shape with margin
// `pen > kZeroGap` to the shape's rim, test whether stepping inward from `q` within the open
// ball of radius `pen` lands strictly inside the board (handles arbitrarily thin overlaps and
// convex corners without fixed-fraction sampling).
bool edge_penetration_enters_board(const Board& b, Vec2 q, Vec2 e0, Vec2 e1, double pen) {
    if (!(pen > kZeroGap)) return false;
    const Vec2 ed = e1 - e0;
    const double elen = norm(ed);
    if (elen <= kZeroGap) return false;
    const Vec2 t_unit{ed.x / elen, ed.y / elen};
    const Vec2 n1{-t_unit.y, t_unit.x};
    const Vec2 n2{t_unit.y, -t_unit.x};
    const double s_norm = std::min(0.5 * pen, 1.0);
    const double s_diag = std::min(0.35 * pen, 0.5);
    for (Vec2 ni : {n1, n2}) {
        if (point_strictly_on_board(b, q + ni * s_norm)) return true;
        if (point_strictly_on_board(b, q + ni * (0.25 * pen))) return true;
        // If `q` sits at a board corner (e0 or e1), stepping purely along the edge normal can
        // stay on the adjacent edge; combine with a tangential step toward the edge interior.
        if (point_strictly_on_board(b, q + ni * s_diag + t_unit * s_diag)) return true;
        if (point_strictly_on_board(b, q + ni * s_diag - t_unit * s_diag)) return true;
    }
    return false;
}

// Exact geometric test for whether solid shape `s` has positive copper area strictly inside the
// board (inside Board::boundaries under even-odd and outside Board::cutouts).
bool shape_has_on_board_copper(const Board& b, const Shape& s) {
    switch (s.kind) {
        case Shape::Kind::Circle: {
            if (point_strictly_on_board(b, s.a)) return true;
            if (s.r <= kZeroGap) return false;
            for (const auto& poly : b.boundaries) {
                const std::size_t n = poly.size();
                for (std::size_t i = 0; i < n; ++i) {
                    const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
                    const Vec2 q = closest_point_on_segment(s.a, e0, e1);
                    const double d = norm(s.a - q);
                    if (d < s.r - kZeroGap && edge_penetration_enters_board(b, q, e0, e1, s.r - d)) return true;
                }
            }
            return false;
        }
        case Shape::Kind::Capsule: {
            if (point_strictly_on_board(b, s.a) || point_strictly_on_board(b, s.b) ||
                point_strictly_on_board(b, (s.a + s.b) * 0.5))
                return true;
            // Check centerline intersections chording across the board (even when r == 0).
            const Vec2 ab = s.b - s.a;
            const double ab_len = norm(ab);
            std::vector<double> ts{0.0, 1.0};
            for (const auto& poly : b.boundaries) {
                const std::size_t n = poly.size();
                for (std::size_t i = 0; i < n; ++i) {
                    const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
                    if (s.r > kZeroGap) {
                        const auto [q, d] = closest_on_edge_to_segment(s.a, s.b, e0, e1);
                        if (d < s.r - kZeroGap && edge_penetration_enters_board(b, q, e0, e1, s.r - d)) return true;
                    }
                    if (ab_len > kZeroGap && segments_intersect(s.a, s.b, e0, e1)) {
                        const Vec2 ev = e1 - e0;
                        const double denom = cross(ab, ev);
                        if (std::fabs(denom) > 1e-12) {
                            const double t = cross(e0 - s.a, ev) / denom;
                            if (t > 0.0 && t < 1.0) ts.push_back(t);
                        }
                    }
                }
            }
            if (ts.size() > 2) {
                std::sort(ts.begin(), ts.end());
                for (std::size_t i = 0; i + 1 < ts.size(); ++i)
                    if (point_strictly_on_board(b, s.a + ab * (0.5 * (ts[i] + ts[i + 1])))) return true;
            }
            return false;
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = s.pts.size();
            if (n == 0) return false;
            Vec2 cen{0.0, 0.0};
            for (Vec2 p : s.pts) {
                if (point_strictly_on_board(b, p)) return true;
                cen = cen + p;
            }
            cen = cen * (1.0 / static_cast<double>(n));
            if (point_in_shape(cen, s) && point_strictly_on_board(b, cen)) return true;
            // Check every polygon edge against all boundary edges for interior segments.
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 p0 = s.pts[i], p1 = s.pts[(i + 1) % n];
                const Vec2 d = p1 - p0;
                std::vector<double> ts{0.0, 1.0};
                for (const auto& poly : b.boundaries) {
                    const std::size_t m = poly.size();
                    for (std::size_t j = 0; j < m; ++j) {
                        const Vec2 e0 = poly[j], e1 = poly[(j + 1) % m];
                        if (!segments_intersect(p0, p1, e0, e1)) continue;
                        const Vec2 ev = e1 - e0;
                        const double denom = cross(d, ev);
                        if (std::fabs(denom) > 1e-12) {
                            const double t = cross(e0 - p0, ev) / denom;
                            if (t > 0.0 && t < 1.0) ts.push_back(t);
                        }
                    }
                }
                std::sort(ts.begin(), ts.end());
                for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
                    if (point_strictly_on_board(b, p0 + d * (0.5 * (ts[k] + ts[k + 1])))) return true;
                }
            }
            // Check whether any board boundary edge or vertex enters the interior of polygon `s`.
            if (n >= 3) {
                for (const auto& poly : b.boundaries) {
                    const std::size_t m = poly.size();
                    for (std::size_t j = 0; j < m; ++j) {
                        const Vec2 e0 = poly[j], e1 = poly[(j + 1) % m];
                        const Vec2 ev = e1 - e0;
                        std::vector<double> ts{0.0, 1.0};
                        for (std::size_t i = 0; i < n; ++i) {
                            const Vec2 p0 = s.pts[i], p1 = s.pts[(i + 1) % n];
                            if (!segments_intersect(e0, e1, p0, p1)) continue;
                            const Vec2 d = p1 - p0;
                            const double denom = cross(ev, d);
                            if (std::fabs(denom) > 1e-12) {
                                const double t = cross(p0 - e0, d) / denom;
                                if (t > 0.0 && t < 1.0) ts.push_back(t);
                            }
                        }
                        std::sort(ts.begin(), ts.end());
                        for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
                            const Vec2 mid = e0 + ev * (0.5 * (ts[k] + ts[k + 1]));
                            if (point_in_polygon(mid, s.pts)) {
                                const double pen = dist_point_polyline_closed(mid, s.pts);
                                if (pen > kZeroGap && edge_penetration_enters_board(b, mid, e0, e1, pen)) return true;
                            }
                        }
                        if (point_in_polygon(e0, s.pts)) {
                            const double pen = dist_point_polyline_closed(e0, s.pts);
                            if (pen > kZeroGap && edge_penetration_enters_board(b, e0, e0, e1, pen)) return true;
                        }
                    }
                }
            }
            return false;
        }
    }
    return false;
}

bool shape_touches_cutout_or_hole(const Board& b, const std::vector<uint8_t>& boundary_holes, const Shape& s) {
    for (const auto& cut : b.cutouts)
        if (dist_shape_shape(s, cut) <= kZeroGap) return true;
    for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
        if (!boundary_holes[bi]) continue;
        const auto& poly = b.boundaries[bi];
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i)
            if (dist_segment_shape(poly[i], poly[(i + 1) % n], s) <= kZeroGap) return true;
    }
    return false;
}

double shape_dist_to_outer_boundaries(const Board& b, const std::vector<uint8_t>& boundary_holes, const Shape& s) {
    double best = 1e300;
    for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
        if (boundary_holes[bi]) continue;
        const auto& poly = b.boundaries[bi];
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i)
            best = std::min(best, dist_segment_shape(poly[i], poly[(i + 1) % n], s));
    }
    return best;
}

std::pair<double, double> project_shape_on_axis(const Shape& s, Vec2 origin, Vec2 axis) {
    switch (s.kind) {
        case Shape::Kind::Circle: {
            const double c = dot(s.a - origin, axis);
            return {c - s.r, c + s.r};
        }
        case Shape::Kind::Capsule: {
            const double pa = dot(s.a - origin, axis);
            const double pb = dot(s.b - origin, axis);
            return {std::min(pa, pb) - s.r, std::max(pa, pb) + s.r};
        }
        case Shape::Kind::Polygon: {
            double lo = 1e300, hi = -1e300;
            for (Vec2 p : s.pts) {
                const double t = dot(p - origin, axis);
                lo = std::min(lo, t);
                hi = std::max(hi, t);
            }
            return {lo, hi};
        }
    }
    return {1e300, -1e300};
}

bool too_close_exact(double d, double need, double tol) { return d < need - tol || d <= kZeroGap; }

std::string describe_static(const Board& b, const std::string& what, int na, int nb) {
    std::ostringstream ss;
    ss << what << " between " << (na >= 0 && na < static_cast<int>(b.nets.size()) ? b.nets[na].name : std::string("<none>"))
       << " and " << (nb >= 0 && nb < static_cast<int>(b.nets.size()) ? b.nets[nb].name : std::string("<obstacle>"));
    return ss.str();
}

}  // namespace

std::vector<EdgePadOutlineWindow> edge_pad_outline_windows(const Board& b, double edge_clearance_um) {
    std::vector<EdgePadOutlineWindow> out;
    if (b.boundaries.empty()) return out;
    const std::vector<uint8_t> boundary_holes = classify_boundary_holes(b);
    const double clear = std::max(0.0, edge_clearance_um);
    for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
        const Pad& pad = b.pads[pi];
        if (pad.net < 0) continue;
        for (const LayerShape& c : pad.copper) {
            if (shape_touches_cutout_or_hole(b, boundary_holes, c.shape)) continue;
            const double d = shape_dist_to_outer_boundaries(b, boundary_holes, c.shape);
            if (d > clear + kZeroGap) continue;
            if (!shape_has_on_board_copper(b, c.shape)) continue;

            const Box pb = c.shape.bbox();
            Box win = pb;
            const Vec2 pb_center{(pb.x0 + pb.x1) * 0.5, (pb.y0 + pb.y1) * 0.5};
            for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
                if (boundary_holes[bi]) continue;
                const auto& poly = b.boundaries[bi];
                const std::size_t n = poly.size();
                for (std::size_t i = 0; i < n; ++i) {
                    const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
                    if (dist_segment_shape(e0, e1, c.shape) > clear + kZeroGap) continue;
                    const Vec2 ed = e1 - e0;
                    const double elen = norm(ed);
                    if (elen <= kZeroGap) continue;
                    const double t = std::clamp(dot(pb_center - e0, ed) / dot(ed, ed), 0.0, 1.0);
                    const Vec2 anchor = e0 + ed * t;
                    const Vec2 n1{-ed.y / elen, ed.x / elen};
                    const Vec2 n2{ed.y / elen, -ed.x / elen};
                    for (Vec2 ni : {n1, n2}) {
                        bool inward = false;
                        for (double step : {1.0, 0.1, 0.01}) {
                            if (b.inside_outline(anchor + ni * step)) {
                                inward = true;
                                break;
                            }
                        }
                        if (inward) {
                            const Vec2 shift = ni * clear;
                            win.add(Vec2{pb.x0, pb.y0} + shift);
                            win.add(Vec2{pb.x1, pb.y0} + shift);
                            win.add(Vec2{pb.x1, pb.y1} + shift);
                            win.add(Vec2{pb.x0, pb.y1} + shift);
                        }
                    }
                }
            }
            EdgePadOutlineWindow w;
            w.pad = static_cast<int>(pi);
            w.net = pad.net;
            w.layer = c.layer;
            w.pad_shape = c.shape;
            w.window = win;
            w.crosses_outline = (d <= kZeroGap);
            out.push_back(std::move(w));
        }
    }
    return out;
}

namespace {

// Clip segment `[a, b]` to the convex sub-interval where `dist_point_segment(p, edge_a, edge_b) <= thresh`.
// Returns true and appends the clipped endpoints to `probes` if any point on `[a, b]` enters the band.
bool collect_segment_band_probes(Vec2 a, Vec2 b, Vec2 edge_a, Vec2 edge_b, double thresh, std::vector<Vec2>& probes) {
    const Vec2 ab = b - a;
    if (norm(ab) <= kZeroGap) {
        if (dist_point_segment(a, edge_a, edge_b) <= thresh) {
            probes.push_back(a);
            return true;
        }
        return false;
    }
    auto f = [&](double t) { return dist_point_segment(a + ab * t, edge_a, edge_b); };
    double lo = 0.0, hi = 1.0;
    for (int it = 0; it < 48; ++it) {
        const double m1 = lo + (hi - lo) / 3.0;
        const double m2 = hi - (hi - lo) / 3.0;
        if (f(m1) < f(m2)) hi = m2;
        else lo = m1;
    }
    const double t_mid = 0.5 * (lo + hi);
    if (f(t_mid) > thresh) return false;
    double t0 = 0.0;
    if (f(0.0) > thresh) {
        double a0 = 0.0, b0 = t_mid;
        for (int it = 0; it < 44; ++it) {
            const double m = 0.5 * (a0 + b0);
            if (f(m) <= thresh) b0 = m;
            else a0 = m;
        }
        t0 = b0;
    }
    double t1 = 1.0;
    if (f(1.0) > thresh) {
        double a1 = t_mid, b1 = 1.0;
        for (int it = 0; it < 44; ++it) {
            const double m = 0.5 * (a1 + b1);
            if (f(m) <= thresh) a1 = m;
            else b1 = m;
        }
        t1 = a1;
    }
    probes.push_back(a + ab * t0);
    probes.push_back(a + ab * t1);
    return true;
}

bool off_board_points_in_window(const std::vector<EdgePadOutlineWindow>& windows, int net, int layer,
                                const std::vector<Vec2>& pts) {
    constexpr double kTol = 1e-3;
    if (pts.empty()) return true;
    for (const EdgePadOutlineWindow& w : windows) {
        if (w.net != net) continue;
        if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
        bool ok = true;
        for (Vec2 p : pts) {
            if (dist_point_shape(p, w.pad_shape) > kTol) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

// Check that every off-board copper point of the disk `(center, r)` (including outward end caps
// protruding across any outline edge) lies within a single matching EdgePadOutlineWindow.
bool disk_off_board_ok(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                       Vec2 center, double r) {
    constexpr double kTol = 1e-3;
    const bool center_in = b.inside_outline(center);
    if (center_in && b.dist_to_outline(center) >= r - kTol) return true;
    if (via) return false;

    std::vector<Vec2> off_pts;
    auto record_if_off = [&](Vec2 pt) {
        if (!b.inside_outline(pt)) off_pts.push_back(pt);
    };
    if (!center_in) off_pts.push_back(center);
    if (r > kZeroGap) {
        constexpr double kPi = 3.14159265358979323846;
        for (int k = 0; k < 16; ++k) {
            const double ang = (2.0 * kPi * k) / 16.0;
            record_if_off({center.x + r * std::cos(ang), center.y + r * std::sin(ang)});
        }
        for (const auto& poly : b.boundaries) {
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
                const Vec2 q = closest_point_on_segment(center, e0, e1);
                const double d = norm(center - q);
                if (d >= r - kTol) continue;
                const Vec2 ed = e1 - e0;
                const double elen = norm(ed);
                if (elen <= kZeroGap) continue;
                const Vec2 T{ed.x / elen, ed.y / elen};
                const Vec2 n1{-T.y, T.x};
                const Vec2 n2{T.y, -T.x};
                for (Vec2 ni : {n1, n2}) {
                    bool outward = false;
                    for (double step : {1.0, 0.1, 0.01}) {
                        if (!b.inside_outline(q + ni * step)) {
                            outward = true;
                            break;
                        }
                    }
                    if (!outward) continue;
                    // Exact outward apex and 45-deg rim points of the bulging cap.
                    off_pts.push_back(center + ni * r);
                    constexpr double kDiag = 0.70710678118654752440;
                    record_if_off(center + (ni * kDiag + T * kDiag) * r);
                    record_if_off(center + (ni * kDiag - T * kDiag) * r);
                    // Exact circle-edge intersection points where the copper rim crosses the outline.
                    const double chord = std::sqrt(std::max(0.0, r * r - d * d));
                    const double t_q = dot(q - e0, T);
                    const double s_lo = std::clamp(t_q - chord, 0.0, elen);
                    const double s_hi = std::clamp(t_q + chord, 0.0, elen);
                    off_pts.push_back(e0 + T * s_lo);
                    off_pts.push_back(e0 + T * s_hi);
                }
            }
        }
    }
    return off_board_points_in_window(windows, net, layer, off_pts);
}

// Validate that a segment `[a, b]` (with optional copper radius `r`) has no off-board centerline
// or outward copper outside a matching EdgePadOutlineWindow.
bool segment_off_board_ok(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net, int layer,
                          bool via, Vec2 a, Vec2 b_pt, double r) {
    constexpr double kTol = 1e-3;
    if (!disk_off_board_ok(b, windows, net, layer, via, a, r)) return false;
    const Vec2 ab = b_pt - a;
    if (norm(ab) <= kZeroGap) return true;
    if (!disk_off_board_ok(b, windows, net, layer, via, b_pt, r)) return false;

    // 1. Split centerline [a, b] against all boundary edges: every off-board sub-segment must lie
    //    wholly (with its lateral copper +/- r) inside a single matching pad window.
    std::vector<double> ts{0.0, 1.0};
    for (const auto& poly : b.boundaries) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
            if (!segments_intersect(a, b_pt, e0, e1)) continue;
            const Vec2 ev = e1 - e0;
            const double denom = cross(ab, ev);
            if (std::fabs(denom) > 1e-12) {
                const double t = cross(e0 - a, ev) / denom;
                if (t > 1e-9 && t < 1.0 - 1e-9) ts.push_back(t);
            }
        }
    }
    std::sort(ts.begin(), ts.end());
    const double ab_len = norm(ab);
    const Vec2 perp{-ab.y / ab_len, ab.x / ab_len};
    for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
        if (ts[k + 1] - ts[k] <= 1e-12) continue;
        const Vec2 p0 = a + ab * ts[k];
        const Vec2 p1 = a + ab * ts[k + 1];
        const Vec2 mid = (p0 + p1) * 0.5;
        if (b.inside_outline(mid)) continue;
        if (via) return false;
        std::vector<Vec2> sub_pts{p0, mid, p1};
        if (r > kZeroGap) {
            for (Vec2 p : {p0, mid, p1}) {
                const Vec2 lo = p - perp * r;
                const Vec2 hi = p + perp * r;
                if (!b.inside_outline(lo)) sub_pts.push_back(lo);
                if (!b.inside_outline(hi)) sub_pts.push_back(hi);
            }
        }
        if (!off_board_points_in_window(windows, net, layer, sub_pts)) return false;
    }

    // 2. Check any interior sub-segment where an on-board centerline passes within r of an edge
    //    so its side copper bulges off-board across that boundary edge.
    if (r > kZeroGap) {
        std::vector<Vec2> bulge;
        for (const auto& poly : b.boundaries) {
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                bulge.clear();
                if (!collect_segment_band_probes(a, b_pt, poly[i], poly[(i + 1) % n], r - kTol, bulge)) continue;
                for (Vec2 q : bulge)
                    if (!disk_off_board_ok(b, windows, net, layer, via, q, r)) return false;
                if (bulge.size() >= 2 &&
                    !disk_off_board_ok(b, windows, net, layer, via, (bulge[0] + bulge[1]) * 0.5, r))
                    return false;
            }
        }
    }
    return true;
}

bool shape_outline_ok_with_windows(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net,
                                   int layer, bool via, const Shape& shape) {
    if (shape.kind == Shape::Kind::Circle)
        return disk_off_board_ok(b, windows, net, layer, via, shape.a, shape.r);
    if (shape.kind == Shape::Kind::Capsule)
        return segment_off_board_ok(b, windows, net, layer, via, shape.a, shape.b, shape.r);
    const std::size_t n = shape.pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (!segment_off_board_ok(b, windows, net, layer, via, shape.pts[i], shape.pts[(i + 1) % n], 0.0))
            return false;
    }
    return true;
}

}  // namespace

bool edge_window_exempts(const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                         const Shape& shape, Vec2 edge_a, Vec2 edge_b, double edge_clearance_um) {
    constexpr double kTol = 1e-3;
    if (via || net < 0 || windows.empty()) return false;
    const Vec2 ed = edge_b - edge_a;
    const double elen = norm(ed);
    if (elen <= kZeroGap) return false;
    const Vec2 T{ed.x / elen, ed.y / elen};
    const double clear = std::max(0.0, edge_clearance_um);

    // Collect the clipped endpoints of every sub-region of `shape` that enters within
    // edge_clearance_um of `[edge_a, edge_b]`.
    std::vector<Vec2> probes;
    double sr = 0.0;
    if (shape.kind == Shape::Kind::Circle) {
        sr = shape.r;
        probes.push_back(shape.a);
    } else if (shape.kind == Shape::Kind::Capsule) {
        sr = shape.r;
        if (!collect_segment_band_probes(shape.a, shape.b, edge_a, edge_b, sr + clear + kZeroGap, probes))
            return false;
    } else {
        const std::size_t n = shape.pts.size();
        for (std::size_t i = 0; i < n; ++i)
            collect_segment_band_probes(shape.pts[i], shape.pts[(i + 1) % n], edge_a, edge_b, clear + kZeroGap, probes);
        if (point_in_shape(edge_a, shape)) probes.push_back(edge_a);
        if (point_in_shape(edge_b, shape)) probes.push_back(edge_b);
        if (probes.empty()) return false;
    }

    for (const EdgePadOutlineWindow& w : windows) {
        if (w.net != net) continue;
        if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
        if (dist_segment_shape(edge_a, edge_b, w.pad_shape) > clear + kZeroGap) continue;
        const auto [t_min, t_max] = project_shape_on_axis(w.pad_shape, edge_a, T);
        const Box win = w.window.inflated(sr + kTol);
        bool all_inside = true;
        for (Vec2 p : probes) {
            const double tp = dot(p - edge_a, T);
            if (tp - sr < t_min - kTol || tp + sr > t_max + kTol || !win.contains(p) ||
                dist_point_shape(p, w.pad_shape) > sr + clear + kTol) {
                all_inside = false;
                break;
            }
        }
        if (all_inside) return true;
    }
    return false;
}

void StaticChecker::check_with_edge_windows(int net, int layer, bool via, const Shape& shape, double drill,
                                            const std::vector<EdgePadOutlineWindow>& windows,
                                            std::vector<Violation>& out) const {
    if (windows.empty()) {
        check(net, layer, via, shape, drill, out);
        return;
    }
    constexpr double kTol = 1e-3;
    const Board& b = b_;
    const RouterOptions& opt = opt_;
    const double c = net_clearance(b, net, opt);
    const Box q = shape.bbox().inflated(max_c_ + 1);
    if (!b.boundaries.empty() && !shape_outline_ok_with_windows(b, windows, net, layer, via, shape)) {
        const Vec2 probe = shape.kind == Shape::Kind::Polygon && !shape.pts.empty() ? shape.pts[0] : shape.a;
        out.push_back({describe_static(b, "copper outside board outline", net, -1), net, -1, probe});
    }
    sidx_->query(q, [&](int si) {
        const StaticItem& s = statics_[si];
        if (layer >= 0 && s.layer >= 0 && s.layer != layer) return;
        double need = 0;
        switch (s.kind) {
            case StaticItem::Kind::Edge:
                need = opt.edge_clearance_um;
                break;
            case StaticItem::Kind::Keepout:
                need = c;
                break;
            case StaticItem::Kind::WireKeepout:
                if (via) return;
                need = c;
                break;
            case StaticItem::Kind::ViaKeepout:
                if (!via) return;
                need = c;
                break;
            case StaticItem::Kind::MaskKeepout:
                if (s.net == net && s.net >= 0) return;
                need = via ? std::max(s.clearance, s.mask_via_clearance) : s.clearance;
                break;
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper:
                if (via && drill > 0 && s.drill > 0 &&
                    norm(shape.a - s.shape.a) < (drill + s.drill) / 2 + opt.hole_to_hole_um - kTol) {
                    out.push_back({describe_static(b, "via holes too close", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.pad_hole && via && drill > 0 &&
                    dist_point_shape(shape.a, s.shape) < drill / 2 + opt.hole_to_hole_um - kTol) {
                    out.push_back({describe_static(b, "via hole too close to pad hole", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.net == net && s.net >= 0) {
                    if (via && s.multilayer && dist_shape_shape(shape, s.shape) < kTol)
                        out.push_back({describe_static(b, "via drilled into a through-hole pad", net, s.net), net, s.net,
                                       shape.a});
                    return;
                }
                need = std::max(c, s.clearance);
                break;
        }
        const double d = dist_shape_shape(shape, s.shape);
        if (too_close_exact(d, need, kTol)) {
            if (s.kind == StaticItem::Kind::Edge && !s.is_cutout && s.shape.kind == Shape::Kind::Capsule &&
                edge_window_exempts(windows, net, layer, via, shape, s.shape.a, s.shape.b, opt.edge_clearance_um))
                return;
            std::ostringstream ss;
            ss << "clearance " << d << " um < " << need << " um";
            out.push_back({describe_static(b, ss.str(), net, s.net), net, s.net, shape.a});
        } else if (via && drill > 0 && s.kind != StaticItem::Kind::Edge && s.kind != StaticItem::Kind::ViaKeepout &&
                   s.kind != StaticItem::Kind::WireKeepout && s.kind != StaticItem::Kind::MaskKeepout &&
                   dist_point_shape(shape.a, s.shape) < drill / 2 + std::max(opt.hole_clearance_um, s.pad_floor) - kTol) {
            out.push_back({describe_static(b, "via hole too close to copper", net, s.net), net, s.net, shape.a});
        }
    });
}

double bucket_grid(const Box& area, double bucket, int& nx, int& ny) {
    if (!(bucket > 0) || !std::isfinite(bucket)) bucket = 1000;
    const double w = area.x1 - area.x0, h = area.y1 - area.y0;
    nx = ny = 1;
    if (!std::isfinite(w) || !std::isfinite(h) || w < 0 || h < 0) return bucket;
    // Counted in doubles: an extent of many kilometres must not overflow an int on the way.
    auto count = [&](double extent) { return std::ceil(extent / bucket) + 1; };
    while (count(w) * count(h) > kMaxBuckets) bucket *= 2;
    nx = static_cast<int>(count(w));
    ny = static_cast<int>(count(h));
    return bucket;
}

void SpatialIndex::build(const std::vector<Box>& boxes, double bucket) {
    boxes_ = boxes;
    area_ = Box{};
    for (const auto& b : boxes_) area_.add(b);
    if (area_.empty()) area_ = Box{0, 0, 1, 1};
    bucket_ = bucket_grid(area_, bucket, nx_, ny_);  // bounded for huge sparse layouts
    const std::size_t ncells = static_cast<std::size_t>(nx_) * ny_;
    cell_off_.assign(ncells + 1, 0u);
    own_ = QueryScratch{};
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        const Box& b = boxes_[i];
        if (b.empty()) continue;
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = x0; x <= x1; ++x) ++cell_off_[row + static_cast<std::size_t>(x) + 1];
        }
    }
    for (std::size_t c = 0; c < ncells; ++c) cell_off_[c + 1] += cell_off_[c];
    cell_items_.resize(cell_off_[ncells]);
    std::vector<uint32_t> cur = cell_off_;
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        const Box& b = boxes_[i];
        if (b.empty()) continue;
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * nx_;
            for (int x = x0; x <= x1; ++x)
                cell_items_[cur[row + static_cast<std::size_t>(x)]++] = static_cast<int>(i);
        }
    }
}

int SpatialIndex::cx(double x) const {
    int v = floor_to_cell((x - area_.x0) / bucket_);
    return std::clamp(v, 0, nx_ - 1);
}

int SpatialIndex::cy(double y) const {
    int v = floor_to_cell((y - area_.y0) / bucket_);
    return std::clamp(v, 0, ny_ - 1);
}

}  // namespace kr::detail
