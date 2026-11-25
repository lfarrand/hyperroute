// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Pull-tight: straighten routed wires after export. A run of grid steps between two fixed
// vertices is replaced by one octilinear segment, or by a 45-degree dogleg (one straight and
// one diagonal segment), when that is shorter, or as long with fewer segments, and keeps
// exact clearance to everything else. Fixed vertices are wire endpoints, junctions (where
// another wire or a via of the same net attaches) and anything that would lose contact
// with a pad. Every candidate is checked with exact geometry, so the result is as safe as
// the input; the verifier still re-checks it afterwards.
#include <cmath>
#include <set>
#include <utility>

#include "obstacles.hpp"

namespace kr::detail {

namespace {

struct Item {
    int net;
    int layer;  // -1: via (all layers)
    Shape shape;
    double drill;
    bool alive;
};

// Bucket grid that, unlike SpatialIndex, takes insertions and removals.
class DynamicIndex {
public:
    // The table is bounded as SpatialIndex's is: before it was, one existing track 25 m from the
    // board asked for 3.7 GB here (found by the fuzz harness).
    DynamicIndex(const Box& area, double bucket) : area_(area), bucket_(bucket) {
        bucket_ = bucket_grid(area, bucket, nx_, ny_);  // in the body: nx_ and ny_ are set after bucket_
        cells_.resize(static_cast<std::size_t>(nx_) * ny_);
    }
    int add(const Item& it) {
        int id = static_cast<int>(items_.size());
        items_.push_back(it);
        seen_.push_back(0);
        visit_cells(it.shape.bbox(), [&](std::vector<int>& cell) { cell.push_back(id); });
        return id;
    }
    void remove(int id) { items_[id].alive = false; }
    const Item& operator[](int id) const { return items_[id]; }
    template <class F>
    void query(const Box& q, F&& f) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit_cells(q, [&](std::vector<int>& cell) {
            for (int id : cell) {
                if (seen_[id] == stamp_ || !items_[id].alive) continue;
                seen_[id] = stamp_;
                f(items_[id]);
            }
        });
    }

private:
    template <class F>
    void visit_cells(const Box& b, F&& f) {
        int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) f(cells_[static_cast<std::size_t>(y) * nx_ + x]);
    }
    int cx(double x) const { return std::clamp(floor_to_cell((x - area_.x0) / bucket_), 0, nx_ - 1); }
    int cy(double y) const { return std::clamp(floor_to_cell((y - area_.y0) / bucket_), 0, ny_ - 1); }
    Box area_;
    double bucket_;
    int nx_ = 1, ny_ = 1;
    std::vector<std::vector<int>> cells_;
    std::vector<Item> items_;
    std::vector<uint32_t> seen_;
    uint32_t stamp_ = 0;
};

bool octilinear(Vec2 a, Vec2 b) {
    double dx = std::abs(b.x - a.x), dy = std::abs(b.y - a.y);
    constexpr double e = 1e-6;
    return dx < e || dy < e || std::abs(dx - dy) < e;
}

double path_len(const std::vector<Vec2>& p, std::size_t i, std::size_t j) {
    double s = 0;
    for (std::size_t k = i; k < j; ++k) s += norm(p[k + 1] - p[k]);
    return s;
}

std::pair<long long, long long> key(Vec2 p) { return {std::llround(p.x * 1000), std::llround(p.y * 1000)}; }

}  // namespace

int pull_tight(const Board& b, RouteResult& r, const RouterOptions& opt) {
    // Everything the wires must keep clear of.
    // Claimable apertures stay closed here: straightening never makes a new claim.
    auto statics = build_static_items(b, opt, true);
    SpatialIndex sidx;
    Box area;
    {
        std::vector<Box> boxes;
        for (const auto& s : statics) {
            boxes.push_back(s.shape.bbox());
            area.add(boxes.back());
        }
        sidx.build(boxes, 2000);
    }
    for (const auto& nr : r.nets) {
        for (const auto& w : nr.wires)
            for (auto p : w.pts) area.add(p);
        for (const auto& v : nr.vias) area.add(v.pos);
    }
    if (area.empty()) return 0;
    double max_c = opt.edge_clearance_um;
    for (const auto& s : statics)
        if (s.pad_floor > 0) max_c = std::max(max_c, s.clearance);
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c = std::max(max_c, net_clearance(b, static_cast<int>(i), opt));
    for (const auto& s : statics) max_c = std::max(max_c, s.clearance);
    double max_drill = 0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c = std::max({max_c, opt.hole_clearance_um + max_drill / 2});
    double max_w = 0;
    for (const auto& nr : r.nets)
        for (const auto& w : nr.wires) max_w = std::max(max_w, w.width);
    const double reach = max_c + max_w + max_drill + 1;

    DynamicIndex idx(area.inflated(reach), 2000);
    // Index ids of every wire's segments, so a rewritten wire can be swapped out.
    std::vector<std::vector<std::vector<int>>> seg_ids(r.nets.size());
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        seg_ids[ni].resize(nr.wires.size());
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            const auto& w = nr.wires[wi];
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                seg_ids[ni][wi].push_back(
                    idx.add({static_cast<int>(ni), w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), 0, true}));
        }
        for (const auto& v : nr.vias) {
            bool known = v.padstack >= 0 && v.padstack < static_cast<int>(b.vias.size());
            idx.add({static_cast<int>(ni), -1, Shape::circle(v.pos, known ? b.vias[v.padstack].diameter / 2 : 0),
                     known ? b.vias[v.padstack].drill : 0, true});
        }
    }

    // Exact clearance of one new segment of net `net` on `layer`.
    auto clear = [&](int net, int layer, const Shape& seg) {
        const double c = net_clearance(b, net, opt);
        Box q = seg.bbox().inflated(reach);
        bool ok = true;
        sidx.query(q, [&](int si) {
            if (!ok) return;
            const StaticItem& s = statics[si];
            if (s.layer >= 0 && s.layer != layer) return;
            double need = c;
            switch (s.kind) {
                case StaticItem::Kind::ViaKeepout:
                    return;
                case StaticItem::Kind::Edge:
                    need = opt.edge_clearance_um;
                    break;
                case StaticItem::Kind::Keepout:
                case StaticItem::Kind::WireKeepout:
                    break;
                case StaticItem::Kind::MaskKeepout:
                    if (s.net == net && net >= 0) return;
                    need = s.clearance;
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    if (s.net == net && net >= 0) return;
                    need = std::max(c, s.clearance);
                    if (s.drill > 0 && dist_point_shape(s.shape.a, seg) < s.drill / 2 + opt.hole_clearance_um) ok = false;
                    break;
            }
            double d = dist_shape_shape(seg, s.shape);
            if (d < need || d <= kZeroGap) ok = false;
        });
        if (!ok) return false;
        idx.query(q, [&](const Item& o) {
            if (!ok || o.net == net) return;
            if (o.layer >= 0 && o.layer != layer) return;
            double need = std::max(routed_clearance(b, net, opt), routed_clearance(b, o.net, opt));
            double d = dist_shape_shape(seg, o.shape);
            if (d < need || d <= kZeroGap) ok = false;
            if (o.drill > 0 && dist_point_shape(o.shape.a, seg) < o.drill / 2 + opt.hole_clearance_um) ok = false;
        });
        return ok;
    };

    // Each net's fixed copper (existing tracks and vias, and the escape planner's reserved
    // escapes): like its pads, a run that touched it must still touch it, since a path may
    // have reached its pad through it.
    std::vector<std::vector<LayerShape>> own_fixed(r.nets.size());
    for (const auto& fw : b.fixed_wires)
        if (fw.net >= 0 && fw.net < static_cast<int>(own_fixed.size()))
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k)
                own_fixed[fw.net].push_back({fw.layer, Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width / 2)});
    for (const auto& fv : b.fixed_vias) {
        if (fv.net < 0 || fv.net >= static_cast<int>(own_fixed.size())) continue;
        const bool known = fv.padstack >= 0 && fv.padstack < static_cast<int>(b.vias.size());
        own_fixed[fv.net].push_back({-1, Shape::circle(fv.pos, known ? b.vias[fv.padstack].diameter / 2 : 0)});
    }

    int improved = 0;
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        NetRoute& nr = r.nets[ni];
        const int net = static_cast<int>(ni);
        // Same-net attachment points: wire ends on each layer, and vias on every layer.
        std::set<std::pair<long long, long long>> via_pts;
        for (const auto& v : nr.vias) via_pts.insert(key(v.pos));
        std::vector<const LayerShape*> pads;
        if (net < static_cast<int>(b.nets.size()))
            for (int pi : b.nets[net].pads)
                for (const auto& cs : b.pads[pi].copper) pads.push_back(&cs);
        for (const auto& fs : own_fixed[ni]) pads.push_back(&fs);

        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            RoutedWire& w = nr.wires[wi];
            const std::size_t m = w.pts.size();
            if (m < 3) continue;
            std::set<std::pair<long long, long long>> ends = via_pts;
            for (std::size_t o = 0; o < nr.wires.size(); ++o)
                if (o != wi && nr.wires[o].layer == w.layer && !nr.wires[o].pts.empty()) {
                    ends.insert(key(nr.wires[o].pts.front()));
                    ends.insert(key(nr.wires[o].pts.back()));
                }
            std::vector<char> anchor(m, 0);
            anchor[0] = anchor[m - 1] = 1;
            for (std::size_t k = 1; k + 1 < m; ++k) anchor[k] = ends.count(key(w.pts[k])) ? 1 : 0;
            // Whether a run comes within `tol` of a piece of copper. The old run counts as touching
            // within kZeroGap, the new one only when it reaches the copper outright: a contact
            // that is exactly tangent has a gap of zero or of one rounding error, depending on how
            // a length happens to round, and this way it is kept whichever it is.
            auto touches = [&](const std::vector<Shape>& segs, const LayerShape* cs, double tol) {
                for (const auto& s : segs)
                    if (dist_shape_shape(s, cs->shape) <= tol) return true;
                return false;
            };
            const double hw = w.width / 2;
            std::vector<Vec2> out{w.pts[0]};
            std::size_t i = 0;
            bool changed = false;
            while (i + 1 < m) {
                std::size_t limit = i + 1;
                while (limit < m - 1 && !anchor[limit] && limit - i < 64) ++limit;
                bool done = false;
                for (std::size_t j = limit; j >= i + 2 && !done; --j) {
                    const Vec2 a = w.pts[i], e = w.pts[j];
                    std::vector<std::vector<Vec2>> cands;
                    if (octilinear(a, e))
                        cands.push_back({e});
                    else {
                        double dx = e.x - a.x, dy = e.y - a.y;
                        double s = std::min(std::abs(dx), std::abs(dy));
                        Vec2 diag{std::copysign(s, dx), std::copysign(s, dy)};
                        cands.push_back({a + diag, e});  // diagonal first
                        cands.push_back({e - diag, e});  // straight first
                    }
                    const double old_len = path_len(w.pts, i, j);
                    std::vector<Shape> old_segs;
                    for (std::size_t k = i; k < j; ++k) old_segs.push_back(Shape::capsule(w.pts[k], w.pts[k + 1], hw));
                    for (const auto& cand : cands) {
                        std::vector<Vec2> poly{a};
                        poly.insert(poly.end(), cand.begin(), cand.end());
                        // Shorter, or as long with fewer segments (a monotone staircase).
                        const double new_len = path_len(poly, 0, poly.size() - 1);
                        const bool fewer = poly.size() - 1 < j - i;
                        if (!(new_len < old_len - 1e-6 || (fewer && new_len <= old_len + 1e-6))) continue;
                        if (!b.boundaries.empty() && poly.size() > 2 && !b.inside_outline(poly[1])) continue;
                        std::vector<Shape> segs;
                        for (std::size_t k = 0; k + 1 < poly.size(); ++k) segs.push_back(Shape::capsule(poly[k], poly[k + 1], hw));
                        bool ok = true;
                        for (const auto& s : segs)
                            if (!clear(net, w.layer, s)) {
                                ok = false;
                                break;
                            }
                        // Keep contact with every same-net pad or fixed copper the old run touched.
                        for (std::size_t p = 0; ok && p < pads.size(); ++p) {
                            const LayerShape* cs = pads[p];
                            if (cs->layer != -1 && cs->layer != w.layer) continue;
                            if (touches(old_segs, cs, kZeroGap) && !touches(segs, cs, 0.0)) ok = false;
                        }
                        if (!ok) continue;
                        out.insert(out.end(), cand.begin(), cand.end());
                        i = j;
                        done = changed = true;
                        break;
                    }
                }
                if (!done) {
                    out.push_back(w.pts[i + 1]);
                    ++i;
                }
            }
            if (!changed) continue;
            ++improved;
            for (int id : seg_ids[ni][wi]) idx.remove(id);
            seg_ids[ni][wi].clear();
            w.pts = std::move(out);
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                seg_ids[ni][wi].push_back(idx.add({net, w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], hw), 0, true}));
        }
    }
    return improved;
}

}  // namespace kr::detail
