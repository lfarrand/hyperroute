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
    for (const auto& poly : b.boundaries)
        for (std::size_t i = 0; i < poly.size(); ++i) {
            StaticItem it;
            it.kind = StaticItem::Kind::Edge;
            it.layer = -1;
            it.net = -1;
            it.clearance = opt.edge_clearance_um;
            it.shape = Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0);
            items.push_back(std::move(it));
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

bool shape_has_on_board_copper(const Board& b, const Shape& s) {
    constexpr double kDiag = 0.70710678118654752440;
    static constexpr Vec2 kDirs[8] = {
        {1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0},
        {kDiag, kDiag}, {-kDiag, kDiag}, {kDiag, -kDiag}, {-kDiag, -kDiag},
    };
    switch (s.kind) {
        case Shape::Kind::Circle: {
            if (point_strictly_on_board(b, s.a)) return true;
            if (s.r > kZeroGap) {
                for (double frac : {0.5, 0.9})
                    for (Vec2 d : kDirs)
                        if (point_strictly_on_board(b, s.a + d * (s.r * frac))) return true;
            }
            return false;
        }
        case Shape::Kind::Capsule: {
            const Vec2 mid = (s.a + s.b) * 0.5;
            for (Vec2 c : {s.a, s.b, mid}) {
                if (point_strictly_on_board(b, c)) return true;
                if (s.r > kZeroGap) {
                    for (Vec2 d : kDirs)
                        if (point_strictly_on_board(b, c + d * (s.r * 0.5))) return true;
                }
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
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 edge_mid = (s.pts[i] + s.pts[(i + 1) % n]) * 0.5;
                if (point_strictly_on_board(b, edge_mid)) return true;
                const Vec2 inward = s.pts[i] + (cen - s.pts[i]) * 0.25;
                if (point_in_shape(inward, s) && point_strictly_on_board(b, inward)) return true;
            }
            return false;
        }
    }
    return false;
}

bool shape_touches_cutout(const Board& b, const Shape& s) {
    for (const auto& cut : b.cutouts)
        if (dist_shape_shape(s, cut) <= kZeroGap) return true;
    return false;
}

double shape_dist_to_boundaries(const Board& b, const Shape& s) {
    double best = 1e300;
    for (const auto& poly : b.boundaries) {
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

bool point_in_edge_pad_window(const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, Vec2 p) {
    for (const EdgePadOutlineWindow& w : windows) {
        if (w.net != net) continue;
        if (layer >= 0 && w.layer >= 0 && w.layer != layer) continue;
        if (dist_point_shape(p, w.pad_shape) <= kZeroGap) return true;
    }
    return false;
}

}  // namespace

std::vector<EdgePadOutlineWindow> edge_pad_outline_windows(const Board& b, double edge_clearance_um) {
    std::vector<EdgePadOutlineWindow> out;
    if (b.boundaries.empty()) return out;
    const double clear = std::max(0.0, edge_clearance_um);
    for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
        const Pad& pad = b.pads[pi];
        if (pad.net < 0) continue;
        for (const LayerShape& c : pad.copper) {
            if (shape_touches_cutout(b, c.shape)) continue;
            const double d = shape_dist_to_boundaries(b, c.shape);
            if (d > clear + kZeroGap) continue;
            if (!shape_has_on_board_copper(b, c.shape)) continue;

            const Box pb = c.shape.bbox();
            Box win = pb;
            const Vec2 pb_center{(pb.x0 + pb.x1) * 0.5, (pb.y0 + pb.y1) * 0.5};
            for (const auto& poly : b.boundaries) {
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

bool edge_window_exempts(const std::vector<EdgePadOutlineWindow>& windows, int net, int layer, bool via,
                         const Shape& shape, Vec2 edge_a, Vec2 edge_b, double edge_clearance_um) {
    constexpr double kTol = 1e-3;
    if (via || net < 0 || windows.empty()) return false;
    const Vec2 ed = edge_b - edge_a;
    const double elen = norm(ed);
    if (elen <= kZeroGap) return false;
    const Vec2 T{ed.x / elen, ed.y / elen};
    const double clear = std::max(0.0, edge_clearance_um);

    // Collect the endpoints (or polygon vertices) of the sub-region of `shape` that lies within
    // edge_clearance_um of `[edge_a, edge_b]`.
    std::vector<Vec2> probes;
    double sr = 0.0;
    if (shape.kind == Shape::Kind::Circle) {
        sr = shape.r;
        probes.push_back(shape.a);
    } else if (shape.kind == Shape::Kind::Capsule) {
        sr = shape.r;
        const double thresh = sr + clear + kZeroGap;
        const Vec2 ab = shape.b - shape.a;
        if (norm(ab) <= kZeroGap) {
            probes.push_back(shape.a);
        } else {
            auto f = [&](double t) { return dist_point_segment(shape.a + ab * t, edge_a, edge_b); };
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
            probes.push_back(shape.a + ab * t0);
            probes.push_back(shape.a + ab * t1);
        }
    } else {
        for (Vec2 p : shape.pts)
            if (dist_point_segment(p, edge_a, edge_b) <= clear + kZeroGap) probes.push_back(p);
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
            if (tp < t_min - kTol || tp > t_max + kTol || !win.contains(p) ||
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
    if (!b.boundaries.empty()) {
        auto point_ok = [&](Vec2 pt) {
            return b.inside_outline(pt) || (!via && point_in_edge_pad_window(windows, net, layer, pt));
        };
        const Vec2 probe = shape.a;
        if (!point_ok(probe) || (shape.kind == Shape::Kind::Capsule && !point_ok(shape.b)))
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
