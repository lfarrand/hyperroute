// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "obstacles.hpp"

#include <cmath>
#include <sstream>

#include "kr/via_spans.hpp"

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
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b.vias.size()) continue;
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
        LayerSpan raw_span{-1, -1};
        LayerSpan eff_span{-1, -1};
        if (v.layer_from >= 0 || v.layer_to >= 0) {
            raw_span = resolve_via_span(b, v);
            eff_span = raw_span;
        } else {
            const bool has_explicit = vp.layer_from >= 0 || vp.layer_to >= 0 || vp.backdrill_from >= 0 ||
                                      vp.backdrill_to >= 0 || vp.kind != ViaKind::Through;
            if (has_explicit) {
                raw_span = resolve_via_span(b, vp);
                eff_span = effective_via_span(b, vp);
            } else if (vp.top >= 0 && vp.bot >= 0 && vp.top != vp.bot) {
                raw_span = normalize_span(vp.top, vp.bot);
                eff_span = raw_span;
            } else {
                raw_span = resolve_via_span(b, vp);
                eff_span = effective_via_span(b, vp);
            }
        }
        auto emit_copper = [&](int layer) {
            StaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.layer = layer;
            it.net = v.net;
            it.clearance = net_clearance(b, v.net, opt);
            it.multilayer = true;
            it.shape = Shape::circle(v.pos, vp.diameter / 2);
            items.push_back(std::move(it));
        };
        auto emit_drill = [&](int layer) {
            if (vp.drill <= 0) return;
            StaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.layer = layer;
            it.net = v.net;
            it.clearance = opt.hole_clearance_um;
            it.multilayer = true;
            it.drill = vp.drill;
            it.shape = Shape::circle(v.pos, vp.drill / 2);
            items.push_back(std::move(it));
        };
        const bool eff_partial = eff_span.valid(nl) && !eff_span.is_full_through(nl);
        const bool raw_partial = raw_span.valid(nl) && !raw_span.is_full_through(nl);
        if (!eff_partial) {
            emit_copper(-1);
        } else {
            for (int l = eff_span.from; l <= eff_span.to; ++l) emit_copper(l);
        }
        if (!raw_partial) {
            emit_drill(-1);
        } else {
            for (int l = raw_span.from; l <= raw_span.to; ++l) emit_drill(l);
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

// Smallest positive distance t in (kZeroGap, max_t] where ray `origin + dir * t` intersects
// any edge of Board::boundaries, or `max_t` if none hits within max_t.
double ray_boundary_hit_dist(const Board& b, Vec2 origin, Vec2 dir, double max_t) {
    double best = max_t;
    for (const auto& poly : b.boundaries) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
            const Vec2 ev = e1 - e0;
            const double denom = cross(dir, ev);
            if (std::fabs(denom) <= 1e-12) continue;
            const double t = cross(e0 - origin, ev) / denom;
            const double s = cross(e0 - origin, dir) / denom;
            if (t > kZeroGap && t < best && s >= -1e-9 && s <= 1.0 + 1e-9) best = t;
        }
    }
    return best;
}

// Given a boundary corner `v = poly[i]` with incident neighbours `prev` and `next` that lies
// strictly inside a shape with margin `pen > kZeroGap`, derive the exact interior angle-bisector
// direction (handles arbitrarily acute or reflex board corners without fixed angle probes).
bool vertex_bisector_enters_board(const Board& b, Vec2 prev, Vec2 v, Vec2 next, double pen) {
    if (!(pen > kZeroGap)) return false;
    const Vec2 d1 = prev - v;
    const Vec2 d2 = next - v;
    const double l1 = norm(d1), l2 = norm(d2);
    if (l1 <= kZeroGap || l2 <= kZeroGap) return false;
    const Vec2 u1{d1.x / l1, d1.y / l1};
    const Vec2 u2{d2.x / l2, d2.y / l2};
    Vec2 bis = u1 + u2;
    const double bl = norm(bis);
    if (bl <= 1e-9) return false;
    bis = bis * (1.0 / bl);
    const double max_step = std::min(0.9 * pen, 100.0);
    for (Vec2 dir : {bis, Vec2{-bis.x, -bis.y}}) {
        const double hit = ray_boundary_hit_dist(b, v, dir, max_step);
        if (hit > kZeroGap && point_strictly_on_board(b, v + dir * (0.5 * hit))) return true;
    }
    return false;
}

// Given a point `q` on boundary edge `[e0, e1]` that lies strictly inside a shape with margin
// `pen > kZeroGap` to the shape's rim, test whether stepping inward from `q` within the open
// ball of radius `pen` lands strictly inside the board (using exact ray-exit clamping so thin
// wedges and acute corners are never overshot).
bool edge_penetration_enters_board(const Board& b, Vec2 q, Vec2 e0, Vec2 e1, double pen) {
    if (!(pen > kZeroGap)) return false;
    const Vec2 ed = e1 - e0;
    const double elen = norm(ed);
    if (elen <= kZeroGap) return false;
    const Vec2 t_unit{ed.x / elen, ed.y / elen};
    const Vec2 n1{-t_unit.y, t_unit.x};
    const Vec2 n2{t_unit.y, -t_unit.x};
    const double max_step = std::min(0.9 * pen, 100.0);
    for (Vec2 ni : {n1, n2}) {
        const double hit = ray_boundary_hit_dist(b, q, ni, max_step);
        if (hit > kZeroGap && point_strictly_on_board(b, q + ni * (0.5 * hit))) return true;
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
                    const double dv = norm(s.a - e0);
                    if (dv < s.r - kZeroGap &&
                        vertex_bisector_enters_board(b, poly[(i + n - 1) % n], e0, e1, s.r - dv))
                        return true;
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
                        const double dv = dist_point_segment(e0, s.a, s.b);
                        if (dv < s.r - kZeroGap &&
                            vertex_bisector_enters_board(b, poly[(i + n - 1) % n], e0, e1, s.r - dv))
                            return true;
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
                            if (pen > kZeroGap &&
                                (vertex_bisector_enters_board(b, poly[(j + m - 1) % m], e0, e1, pen) ||
                                 edge_penetration_enters_board(b, e0, e0, e1, pen)))
                                return true;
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
// Rejects disjoint segment/edge bounding boxes in O(1) before running ternary search.
// Returns true and appends the clipped endpoints to `probes` if any point on `[a, b]` enters the band.
bool collect_segment_band_probes(Vec2 a, Vec2 b, Vec2 edge_a, Vec2 edge_b, double thresh, std::vector<Vec2>& probes) {
    if (thresh < 0.0) return false;
    if (std::max(a.x, b.x) + thresh < std::min(edge_a.x, edge_b.x) ||
        std::max(edge_a.x, edge_b.x) + thresh < std::min(a.x, b.x) ||
        std::max(a.y, b.y) + thresh < std::min(edge_a.y, edge_b.y) ||
        std::max(edge_a.y, edge_b.y) + thresh < std::min(a.y, b.y))
        return false;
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

bool is_convex_polygon(const std::vector<Vec2>& pts) {
    const std::size_t n = pts.size();
    if (n < 3) return false;
    int sign = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = pts[i];
        const Vec2 b = pts[(i + 1) % n];
        const Vec2 c = pts[(i + 2) % n];
        const double z = cross(b - a, c - b);
        if (std::fabs(z) <= 1e-9) continue;
        const int s = (z > 0.0) ? 1 : -1;
        if (sign == 0) sign = s;
        else if (s != sign) return false;
    }
    return sign != 0;
}

bool disk_wholly_in_shape(Vec2 center, double r, const Shape& pad, double tol) {
    if (!pad.holes.empty()) return false;
    switch (pad.kind) {
        case Shape::Kind::Circle:
            return norm(center - pad.a) + r <= pad.r + tol;
        case Shape::Kind::Capsule:
            return dist_point_segment(center, pad.a, pad.b) + r <= pad.r + tol;
        case Shape::Kind::Polygon:
            if (pad.pts.size() < 3 || !point_in_polygon(center, pad.pts)) return false;
            return dist_point_polyline_closed(center, pad.pts) >= r - tol;
    }
    return false;
}

// Exact analytical proof that every off-board point of disk `(center, r)` lies inside `pad`.
// Uses exact circle-outline arc decomposition plus the exact radial/normal support maximizers
// of Circle, Capsule, and convex Polygon pads (conservatively rejects non-convex polygons unless
// wholly contained).
bool disk_off_board_in_pad(const Board& b, Vec2 center, double r, const Shape& pad) {
    constexpr double kTol = 1e-3;
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kTwoPi = 2.0 * kPi;
    if (disk_wholly_in_shape(center, r, pad, kTol)) return true;
    if (r <= kZeroGap) return dist_point_shape(center, pad) <= kTol;
    if (!pad.holes.empty()) return false;
    if (pad.kind == Shape::Kind::Polygon && !is_convex_polygon(pad.pts)) return false;

    const bool center_in = b.inside_outline(center);
    if (!center_in && dist_point_shape(center, pad) > kTol) return false;

    // Collect all exact angles where Circle(center, r) crosses any edge of Board::boundaries.
    std::vector<double> angs;
    std::vector<Vec2> corner_pts;
    for (const auto& poly : b.boundaries) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 e0 = poly[i], e1 = poly[(i + 1) % n];
            if (std::max(e0.x, e1.x) + r + kTol < center.x || std::min(e0.x, e1.x) - r - kTol > center.x ||
                std::max(e0.y, e1.y) + r + kTol < center.y || std::min(e0.y, e1.y) - r - kTol > center.y)
                continue;
            if (norm(e0 - center) < r - kTol) corner_pts.push_back(e0);
            const Vec2 d = e1 - e0;
            const double A = dot(d, d);
            if (A <= 0.0) continue;
            const Vec2 f = e0 - center;
            const double B = dot(f, d);
            const double C = dot(f, f) - r * r;
            const double disc = B * B - A * C;
            if (disc < 0.0) continue;
            const double sd = std::sqrt(disc);
            for (double s : {(-B - sd) / A, (-B + sd) / A}) {
                if (s >= -1e-9 && s <= 1.0 + 1e-9) {
                    const Vec2 pt = e0 + d * std::clamp(s, 0.0, 1.0);
                    double ang = std::atan2(pt.y - center.y, pt.x - center.x);
                    if (ang < 0.0) ang += kTwoPi;
                    angs.push_back(ang);
                }
            }
        }
    }
    std::sort(angs.begin(), angs.end());
    std::vector<double> uniq;
    for (double a : angs)
        if (uniq.empty() || a - uniq.back() > 1e-9) uniq.push_back(a);
    if (uniq.size() >= 2 && uniq.front() + kTwoPi - uniq.back() <= 1e-9) uniq.pop_back();

    if (uniq.size() < 2) {
        // Circle does not properly cross the outline: either wholly on-board (when center_in) or
        // wholly off-board (already checked by disk_wholly_in_shape above -> false).
        return center_in;
    }

    // Exact maximizer directions of distance-to-pad on Circle(center, r).
    std::vector<double> max_angs;
    auto push_dir = [&](Vec2 v) {
        if (norm(v) <= kZeroGap) return;
        double a = std::atan2(v.y, v.x);
        if (a < 0.0) a += kTwoPi;
        max_angs.push_back(a);
    };
    if (pad.kind == Shape::Kind::Circle) {
        push_dir(center - pad.a);
    } else if (pad.kind == Shape::Kind::Capsule) {
        push_dir(center - pad.a);
        push_dir(center - pad.b);
        const Vec2 ab = pad.b - pad.a;
        push_dir({-ab.y, ab.x});
        push_dir({ab.y, -ab.x});
    } else {
        const std::size_t m = pad.pts.size();
        for (std::size_t i = 0; i < m; ++i) {
            const Vec2 e = pad.pts[(i + 1) % m] - pad.pts[i];
            push_dir({-e.y, e.x});
            push_dir({e.y, -e.x});
        }
    }

    auto rim_pt = [&](double ang) { return Vec2{center.x + r * std::cos(ang), center.y + r * std::sin(ang)}; };
    auto angle_in_arc = [&](double ang, double a0, double a1) {
        double d = std::fmod(ang - a0, kTwoPi);
        if (d < 0.0) d += kTwoPi;
        return d <= (a1 - a0) + 1e-9;
    };

    bool any_off_arc = false;
    for (std::size_t k = 0; k < uniq.size(); ++k) {
        const double a0 = uniq[k];
        const double a1 = (k + 1 < uniq.size()) ? uniq[k + 1] : (uniq[0] + kTwoPi);
        const double amid = 0.5 * (a0 + a1);
        const Vec2 pmid = rim_pt(amid);
        if (b.inside_outline(pmid)) continue;
        any_off_arc = true;
        if (dist_point_shape(rim_pt(a0), pad) > kTol || dist_point_shape(rim_pt(a1), pad) > kTol ||
            dist_point_shape(pmid, pad) > kTol)
            return false;
        for (double ma : max_angs) {
            if (angle_in_arc(ma, a0, a1) && dist_point_shape(rim_pt(ma), pad) > kTol) return false;
        }
    }
    if (any_off_arc) {
        for (Vec2 v : corner_pts)
            if (dist_point_shape(v, pad) > kTol) return false;
    }
    return true;
}

// Check that every off-board copper point of the disk `(center, r)` (including outward end caps
// protruding across any outline edge) is proven to lie inside a single matching EdgePadOutlineWindow.
bool disk_off_board_ok(const Board& b, const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                       Vec2 center, double r) {
    constexpr double kTol = 1e-3;
    if (b.inside_outline(center) && b.dist_to_outline(center) >= r - kTol) return true;
    if (via) return false;
    for (const EdgePadOutlineWindow& w : windows) {
        if (w.net != net) continue;
        if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
        if (disk_off_board_in_pad(b, center, r, w.pad_shape)) return true;
    }
    return false;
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
    //    wholly (both endpoint disks and midpoint) inside a single matching convex pad shape.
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
    for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
        if (ts[k + 1] - ts[k] <= 1e-12) continue;
        const Vec2 p0 = a + ab * ts[k];
        const Vec2 p1 = a + ab * ts[k + 1];
        const Vec2 mid = (p0 + p1) * 0.5;
        if (b.inside_outline(mid)) continue;
        if (via) return false;
        bool covered = false;
        for (const EdgePadOutlineWindow& w : windows) {
            if (w.net != net) continue;
            if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
            if (disk_off_board_in_pad(b, p0, r, w.pad_shape) && disk_off_board_in_pad(b, mid, r, w.pad_shape) &&
                disk_off_board_in_pad(b, p1, r, w.pad_shape)) {
                covered = true;
                break;
            }
        }
        if (!covered) return false;
    }

    // 2. Check any interior sub-segment where an on-board centerline passes within r of an edge
    //    so its side copper bulges off-board across that boundary edge (disjoint bboxes rejected
    //    in O(1) inside collect_segment_band_probes()).
    if (r > kZeroGap) {
        std::vector<Vec2> bulge;
        for (const auto& poly : b.boundaries) {
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                bulge.clear();
                if (!collect_segment_band_probes(a, b_pt, poly[i], poly[(i + 1) % n], r - kTol, bulge)) continue;
                bool covered = false;
                const Vec2 q0 = bulge[0];
                const Vec2 q1 = bulge.size() >= 2 ? bulge[1] : bulge[0];
                const Vec2 qm = (q0 + q1) * 0.5;
                for (const EdgePadOutlineWindow& w : windows) {
                    if (w.net != net) continue;
                    if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
                    if (disk_off_board_in_pad(b, q0, r, w.pad_shape) && disk_off_board_in_pad(b, qm, r, w.pad_shape) &&
                        disk_off_board_in_pad(b, q1, r, w.pad_shape)) {
                        covered = true;
                        break;
                    }
                }
                if (!covered) return false;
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

    const Shape edge_seg = Shape::capsule(edge_a, edge_b, 0.0);
    const double shape_edge_dist = dist_shape_shape(shape, edge_seg);

    for (const EdgePadOutlineWindow& w : windows) {
        if (w.net != net) continue;
        if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
        const double pad_edge_dist = dist_segment_shape(edge_a, edge_b, w.pad_shape);
        if (pad_edge_dist > clear + kZeroGap) continue;
        // For edge-adjacent pads that do not cross the outline, track copper may never come closer
        // to the board edge than the pad itself.
        if (!w.crosses_outline && pad_edge_dist > kZeroGap && shape_edge_dist < pad_edge_dist - kTol) continue;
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

void build_obstacle_zone_keepouts(const Board& board, std::size_t plane_count,
                                  std::vector<Keepout>& out_keepouts,
                                  std::vector<std::string>* out_notes) {
    const int nl = static_cast<int>(board.layers.size());
    if (plane_count == 0 || nl <= 0) return;
    const Box board_bb = board.outline_bbox();
    const double board_area = board_bb.empty() ? 0.0 : (board_bb.x1 - board_bb.x0) * (board_bb.y1 - board_bb.y0);
    auto poly_area = [](const std::vector<Vec2>& pts) {
        if (pts.size() < 3) return 0.0;
        double a = 0.0;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const Vec2& p = pts[i];
            const Vec2& q = pts[(i + 1) % pts.size()];
            a += p.x * q.y - q.x * p.y;
        }
        return std::abs(0.5 * a);
    };
    for (std::size_t pi = 0; pi < plane_count && pi < board.planes.size(); ++pi) {
        const Plane& pl = board.planes[pi];
        if (pl.outline.size() < 3 || pl.layer < 0 || pl.layer >= nl) continue;
        const bool is_inner = (pl.layer > 0 && pl.layer < nl - 1);
        const double zarea = poly_area(pl.outline);
        bool encloses_foreign_tht_pad = false;
        bool encloses_foreign_sole_layer_pad = false;
        std::string stranded_pad_label;
        for (const Pad& pad : board.pads) {
            if (pad.net == pl.net && pl.net >= 0) continue;
            if (!pad.on_layer(pl.layer)) continue;
            if (!point_in_polygon(pad.pos, pl.outline)) continue;
            bool in_win = false;
            for (const auto& w : pl.windows) {
                if (point_in_polygon(pad.pos, w)) {
                    in_win = true;
                    break;
                }
            }
            if (in_win) continue;
            bool has_other_layer = false;
            for (int l2 = 0; l2 < nl; ++l2) {
                if (l2 != pl.layer && pad.on_layer(l2)) {
                    has_other_layer = true;
                    break;
                }
            }
            if (has_other_layer) {
                encloses_foreign_tht_pad = true;
            } else {
                encloses_foreign_sole_layer_pad = true;
                if (stranded_pad_label.empty()) stranded_pad_label = pad.ref + "-" + pad.pin;
            }
        }
        Keepout ko;
        ko.layer = pl.layer;
        ko.shape = Shape::polygon(pl.outline);
        for (const auto& w : pl.windows) {
            if (w.size() >= 3) ko.shape.holes.push_back(Shape::polygon(w));
        }
        const std::string net_lbl =
            (pl.net >= 0 && static_cast<std::size_t>(pl.net) < board.nets.size())
                ? board.nets[static_cast<std::size_t>(pl.net)].name
                : std::string("netless");
        ko.name = "obstacle_zone_" + board.layers[static_cast<std::size_t>(pl.layer)].name + "_" + net_lbl;
        if (is_inner && board_area > 0.0 && zarea > 0.65 * board_area) {
            // Whole-board inner pour: bar foreign tracks from slicing it while allowing through-vias with antipads.
            ko.kind = Keepout::Kind::Wire;
            ko.allowed_net = -1;
        } else if (!encloses_foreign_sole_layer_pad && !encloses_foreign_tht_pad) {
            // Local/partial copper pour zone: hard copper obstacle owned by pl.net (blocks foreign tracks and vias).
            ko.kind = Keepout::Kind::All;
            ko.allowed_net = pl.net;
        } else if (!encloses_foreign_sole_layer_pad && encloses_foreign_tht_pad) {
            // Pour encloses only foreign through-hole/multi-layer pads (which escape on other layers):
            // keep Wire keepout so foreign tracks cannot slice the kept pour while allowing THT/vias.
            ko.kind = Keepout::Kind::Wire;
            ko.allowed_net = pl.net;
        } else {
            // Foreign sole-layer pad lies inside this zone without a cutout window: cannot block its sole layer
            // without stranding it; record explicit diagnostic note.
            if (out_notes) {
                out_notes->push_back(
                    "obstacle-zones: skipped obstacle for zone '" + ko.name +
                    "' because foreign sole-layer pad '" + stranded_pad_label + "' lies inside its outline");
            }
            continue;
        }
        out_keepouts.push_back(std::move(ko));
    }
}

}  // namespace kr::detail
