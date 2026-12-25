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
#include <map>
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
    template <class F>
    void query_ids(const Box& q, F&& f) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit_cells(q, [&](std::vector<int>& cell) {
            for (int id : cell) {
                if (seen_[id] == stamp_ || !items_[id].alive) continue;
                seen_[id] = stamp_;
                f(id, items_[id]);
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

using PtKey = std::pair<long long, long long>;

PtKey key(Vec2 p) { return {std::llround(p.x * 1000), std::llround(p.y * 1000)}; }

// Merge degree-2 same-layer, same-width wire-to-wire junctions (no via and no third wire at the
// shared endpoint) so pull-tight can straighten doglegs and corners across connection splices.
void merge_degree2_wires(NetRoute& nr) {
    if (nr.wires.size() < 2) return;
    std::set<PtKey> via_pts;
    for (const auto& v : nr.vias) via_pts.insert(key(v.pos));

    for (;;) {
        std::map<std::pair<int, PtKey>, int> ep_count, int_count;
        for (const auto& w : nr.wires) {
            if (w.pts.size() < 2) continue;
            ++ep_count[{w.layer, key(w.pts.front())}];
            ++ep_count[{w.layer, key(w.pts.back())}];
            for (std::size_t k = 1; k + 1 < w.pts.size(); ++k) ++int_count[{w.layer, key(w.pts[k])}];
        }
        bool merged_any = false;
        for (std::size_t i = 0; i < nr.wires.size() && !merged_any; ++i) {
            RoutedWire& wi = nr.wires[i];
            if (wi.pts.size() < 2) continue;
            const PtKey ki0 = key(wi.pts.front()), ki1 = key(wi.pts.back());
            if (ki0 == ki1) continue;
            for (std::size_t j = i + 1; j < nr.wires.size() && !merged_any; ++j) {
                RoutedWire& wj = nr.wires[j];
                if (wj.pts.size() < 2 || wj.layer != wi.layer || std::abs(wj.width - wi.width) > 1e-9) continue;
                const PtKey kj0 = key(wj.pts.front()), kj1 = key(wj.pts.back());
                if (kj0 == kj1) continue;
                // Do not collapse a 2-wire closed cycle into a self-loop.
                if ((ki0 == kj0 && ki1 == kj1) || (ki0 == kj1 && ki1 == kj0)) continue;
                PtKey shared{};
                bool found = false;
                if (ki1 == kj0) {
                    shared = ki1;
                    found = true;
                } else if (ki1 == kj1) {
                    shared = ki1;
                    found = true;
                } else if (ki0 == kj0) {
                    shared = ki0;
                    found = true;
                } else if (ki0 == kj1) {
                    shared = ki0;
                    found = true;
                }
                if (!found) continue;
                if (via_pts.count(shared)) continue;
                if (ep_count[{wi.layer, shared}] != 2 || int_count[{wi.layer, shared}] != 0) continue;
                if (key(wi.pts.front()) == shared) std::reverse(wi.pts.begin(), wi.pts.end());
                if (key(wj.pts.back()) == shared) std::reverse(wj.pts.begin(), wj.pts.end());
                wi.pts.insert(wi.pts.end(), wj.pts.begin() + 1, wj.pts.end());
                wj.pts.clear();
                merged_any = true;
            }
        }
        if (!merged_any) break;
        nr.wires.erase(std::remove_if(nr.wires.begin(), nr.wires.end(), [](const RoutedWire& w) { return w.pts.size() < 2; }),
                       nr.wires.end());
    }
}

// Candidate octilinear attachment points on segment (u, v) reachable from B by one octilinear segment.
std::vector<Vec2> octilinear_projections(Vec2 b_pt, Vec2 u, Vec2 v) {
    std::vector<Vec2> out;
    auto push_unique = [&](Vec2 p) {
        if (!octilinear(b_pt, p)) return;
        if (norm(p - u) > 1e-6 && !octilinear(u, p)) return;
        if (norm(v - p) > 1e-6 && !octilinear(p, v)) return;
        for (const Vec2& q : out)
            if (norm(q - p) < 1e-5) return;
        out.push_back(p);
    };
    push_unique(u);
    push_unique(v);
    const Vec2 d = v - u;
    const double normals[4][2] = {{0.0, 1.0}, {1.0, 0.0}, {1.0, -1.0}, {1.0, 1.0}};
    for (const auto& nm : normals) {
        const double denom = d.x * nm[0] + d.y * nm[1];
        if (std::abs(denom) < 1e-9) continue;
        const double num = (b_pt.x - u.x) * nm[0] + (b_pt.y - u.y) * nm[1];
        const double t = num / denom;
        if (t < -1e-9 || t > 1.0 + 1e-9) continue;
        const double tc = std::clamp(t, 0.0, 1.0);
        push_unique(u + d * tc);
    }
    return out;
}

}  // namespace

int pull_tight(const Board& b, RouteResult& r, const RouterOptions& opt,
               const std::vector<uint8_t>* skip_nets) {
    auto is_skipped = [skip_nets](std::size_t ni) {
        return skip_nets != nullptr && ni < skip_nets->size() && (*skip_nets)[ni] != 0;
    };
    // Stage 1: join degree-2 same-layer same-width wire-to-wire junctions before building the
    // dynamic index so straightening can pull tight across connection splices.
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni)
        if (!is_skipped(ni)) merge_degree2_wires(r.nets[ni]);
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
    const PolicyContext pol = PolicyContext::build(b, opt);
    const bool pol_on = pol.active;
    const double rm = routed_margin(b, opt);
    double max_c = opt.edge_clearance_um;
    for (const auto& s : statics)
        if (s.pad_floor > 0) max_c = std::max(max_c, s.clearance);
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c = std::max(max_c, net_clearance(b, static_cast<int>(i), opt));
    for (const auto& s : statics) max_c = std::max(max_c, s.clearance);
    double max_drill = 0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c = std::max({max_c, opt.hole_clearance_um + max_drill / 2});
    if (pol_on) {
        max_c = std::max(max_c, std::max(pol.global_max_hard_ka, pol.global_max_dru_clearance) + opt.clearance_margin_um);
    }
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
        if (pol_on) {
            if (!pol.is_layer_allowed(net, layer)) return false;
            if (pol.dru_active &&
                !pol.check_dru_segment(net, layer, seg.a, seg.b, seg.r * 2.0, opt.clearance_margin_um))
                return false;
        }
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
                    if (s.rule_area) need = s.clearance;
                    break;
                case StaticItem::Kind::MaskKeepout:
                    if (s.net == net && net >= 0) return;
                    need = s.clearance;
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    if (s.net == net && net >= 0) return;
                    need = std::max(c, s.clearance);
                    if (pol_on) {
                        need = pol.effective_pair_clearance(net, s.net, layer, seg.a, seg.b, need, opt.clearance_margin_um);
                    }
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
            if (pol_on) {
                need = pol.effective_pair_clearance(net, o.net, layer, seg.a, seg.b, need, rm);
            }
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

    auto replace_wire_in_idx = [&](std::size_t ni, std::size_t wi) {
        const int net = static_cast<int>(ni);
        const RoutedWire& w = r.nets[ni].wires[wi];
        const double hw = w.width / 2;
        for (int id : seg_ids[ni][wi]) idx.remove(id);
        seg_ids[ni][wi].clear();
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            seg_ids[ni][wi].push_back(idx.add({net, w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], hw), 0, true}));
    };

    auto touches = [&](const std::vector<Shape>& segs, const LayerShape* cs, double tol) {
        for (const auto& s : segs)
            if (dist_shape_shape(s, cs->shape) <= tol) return true;
        return false;
    };

    int improved = 0;
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        if (is_skipped(ni)) continue;
        NetRoute& nr = r.nets[ni];
        const int net = static_cast<int>(ni);
        // Preserve Kelvin star-point branch isolation and soft keep-away detours untouched.
        if (pol_on && (pol.is_kelvin_net(net) || pol.is_sense_tap_net(net) || pol.net_has_quiet_rules(net) ||
                       pol.is_quiet_aggressor(net) || pol.net_has_soft_keep_away(net)))
            continue;
        // Same-net attachment points: wire ends on each layer, and vias on every layer.
        std::set<PtKey> via_pts;
        for (const auto& v : nr.vias) via_pts.insert(key(v.pos));
        std::vector<const LayerShape*> pads;
        if (net < static_cast<int>(b.nets.size()))
            for (int pi : b.nets[net].pads)
                for (const auto& cs : b.pads[pi].copper) pads.push_back(&cs);
        for (const auto& fs : own_fixed[ni]) pads.push_back(&fs);

        // Stage 2: straighten runs between fixed anchors on each wire.
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            RoutedWire& w = nr.wires[wi];
            const std::size_t m = w.pts.size();
            if (m < 3) continue;
            std::set<PtKey> ends = via_pts;
            for (std::size_t o = 0; o < nr.wires.size(); ++o)
                if (o != wi && nr.wires[o].layer == w.layer && !nr.wires[o].pts.empty()) {
                    ends.insert(key(nr.wires[o].pts.front()));
                    ends.insert(key(nr.wires[o].pts.back()));
                }
            std::vector<char> anchor(m, 0);
            anchor[0] = anchor[m - 1] = 1;
            for (std::size_t k = 1; k + 1 < m; ++k) anchor[k] = ends.count(key(w.pts[k])) ? 1 : 0;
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
            w.pts = std::move(out);
            replace_wire_in_idx(ni, wi);
        }

        // Stage 3: pull-tight across degree-3 T-junctions when moving the junction along an
        // octilinear shortcut strictly reduces total wire length (main run + attached branch).
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            RoutedWire& w = nr.wires[wi];
            if (w.pts.size() < 3) continue;
            bool wire_changed = false;
            for (int iter = 0; iter < 4; ++iter) {
                const std::size_t m = w.pts.size();
                if (m < 3) break;
                // Count attachments from every other wire on this layer.
                std::map<PtKey, std::vector<std::size_t>> end_wires;
                std::set<PtKey> other_int;
                for (std::size_t o = 0; o < nr.wires.size(); ++o) {
                    if (o == wi || nr.wires[o].layer != w.layer || nr.wires[o].pts.size() < 2) continue;
                    end_wires[key(nr.wires[o].pts.front())].push_back(o);
                    end_wires[key(nr.wires[o].pts.back())].push_back(o);
                    for (std::size_t k = 1; k + 1 < nr.wires[o].pts.size(); ++k)
                        other_int.insert(key(nr.wires[o].pts[k]));
                }
                std::vector<char> anchor(m, 0);
                anchor[0] = anchor[m - 1] = 1;
                for (std::size_t k = 1; k + 1 < m; ++k) {
                    const PtKey pk = key(w.pts[k]);
                    if (via_pts.count(pk) || end_wires.count(pk) || other_int.count(pk)) anchor[k] = 1;
                }
                bool moved = false;
                for (std::size_t k = 1; k + 1 < m && !moved; ++k) {
                    const PtKey jk = key(w.pts[k]);
                    if (via_pts.count(jk) || other_int.count(jk)) continue;
                    auto it_e = end_wires.find(jk);
                    if (it_e == end_wires.end() || it_e->second.size() != 1) continue;
                    const std::size_t wj = it_e->second[0];
                    RoutedWire& br = nr.wires[wj];
                    if (br.pts.size() < 2) continue;
                    const bool br_front = key(br.pts.front()) == jk;
                    const bool br_back = key(br.pts.back()) == jk;
                    if (br_front == br_back) continue;  // self-loop or malformed
                    const Vec2 J = w.pts[k];
                    const Vec2 B = br_front ? br.pts[1] : br.pts[br.pts.size() - 2];
                    // Walk outward from k to the nearest anchors on each side (at most 16 vertices).
                    std::size_t i_lo = k - 1;
                    while (i_lo > 0 && !anchor[i_lo] && k - i_lo < 16) --i_lo;
                    std::size_t j_hi = k + 1;
                    while (j_hi + 1 < m && !anchor[j_hi] && j_hi - k < 16) ++j_hi;
                    std::vector<std::pair<std::size_t, std::size_t>> spans{{i_lo, j_hi}};
                    if (i_lo != k - 1 || j_hi != k + 1) spans.push_back({k - 1, k + 1});

                    const double hw = w.width / 2;
                    const double bhw = br.width / 2;
                    double best_gain = 1e-3;
                    std::size_t best_i = 0, best_j = 0;
                    std::vector<Vec2> best_poly;
                    Vec2 best_jpt{};
                    for (const auto& [si, sj] : spans) {
                        const Vec2 a = w.pts[si], e = w.pts[sj];
                        std::vector<std::vector<Vec2>> cands;
                        if (octilinear(a, e))
                            cands.push_back({a, e});
                        else {
                            double dx = e.x - a.x, dy = e.y - a.y;
                            double s = std::min(std::abs(dx), std::abs(dy));
                            Vec2 diag{std::copysign(s, dx), std::copysign(s, dy)};
                            cands.push_back({a, a + diag, e});
                            cands.push_back({a, e - diag, e});
                        }
                        const double old_len = path_len(w.pts, si, sj) + norm(J - B);
                        std::vector<Shape> old_segs;
                        for (std::size_t p = si; p < sj; ++p)
                            old_segs.push_back(Shape::capsule(w.pts[p], w.pts[p + 1], hw));
                        old_segs.push_back(Shape::capsule(J, B, bhw));

                        for (const auto& poly : cands) {
                            if (!b.boundaries.empty() && poly.size() > 2 && !b.inside_outline(poly[1])) continue;
                            const double poly_len = path_len(poly, 0, poly.size() - 1);
                            if (poly_len >= old_len - best_gain) continue;
                            bool poly_clear = true;
                            std::vector<Shape> poly_segs;
                            for (std::size_t s = 0; s + 1 < poly.size(); ++s) {
                                poly_segs.push_back(Shape::capsule(poly[s], poly[s + 1], hw));
                                if (!clear(net, w.layer, poly_segs.back())) {
                                    poly_clear = false;
                                    break;
                                }
                            }
                            if (!poly_clear) continue;
                            for (std::size_t s = 0; s + 1 < poly.size(); ++s) {
                                for (const Vec2& jpt : octilinear_projections(B, poly[s], poly[s + 1])) {
                                    const double br_len = norm(jpt - B);
                                    if (br_len < 1e-3 && br.pts.size() == 2) continue;
                                    const double gain = old_len - (poly_len + br_len);
                                    if (gain <= best_gain) continue;
                                    if (!b.boundaries.empty() && !b.inside_outline(jpt)) continue;
                                    const Shape br_seg = Shape::capsule(jpt, B, bhw);
                                    if (br_len >= 1e-6 && !clear(net, w.layer, br_seg)) continue;
                                    std::vector<Shape> new_segs = poly_segs;
                                    if (br_len >= 1e-6) new_segs.push_back(br_seg);
                                    bool pads_ok = true;
                                    for (const LayerShape* cs : pads) {
                                        if (cs->layer != -1 && cs->layer != w.layer) continue;
                                        if (touches(old_segs, cs, kZeroGap) && !touches(new_segs, cs, 0.0)) {
                                            pads_ok = false;
                                            break;
                                        }
                                    }
                                    if (!pads_ok) continue;
                                    std::vector<Vec2> spliced;
                                    for (std::size_t q = 0; q <= s; ++q) spliced.push_back(poly[q]);
                                    if (norm(jpt - spliced.back()) > 1e-5 && norm(jpt - poly[s + 1]) > 1e-5)
                                        spliced.push_back(jpt);
                                    for (std::size_t q = s + 1; q < poly.size(); ++q) spliced.push_back(poly[q]);
                                    best_gain = gain;
                                    best_i = si;
                                    best_j = sj;
                                    best_poly = std::move(spliced);
                                    best_jpt = jpt;
                                }
                            }
                        }
                    }
                    if (!best_poly.empty()) {
                        std::vector<Vec2> next_pts;
                        next_pts.insert(next_pts.end(), w.pts.begin(), w.pts.begin() + static_cast<std::ptrdiff_t>(best_i));
                        next_pts.insert(next_pts.end(), best_poly.begin(), best_poly.end());
                        next_pts.insert(next_pts.end(), w.pts.begin() + static_cast<std::ptrdiff_t>(best_j + 1), w.pts.end());
                        w.pts = std::move(next_pts);
                        if (norm(best_jpt - B) < 1e-6 && br.pts.size() > 2) {
                            if (br_front) br.pts.erase(br.pts.begin());
                            else br.pts.pop_back();
                        } else {
                            if (br_front) br.pts.front() = best_jpt;
                            else br.pts.back() = best_jpt;
                        }
                        replace_wire_in_idx(ni, wi);
                        replace_wire_in_idx(ni, wj);
                        moved = true;
                        wire_changed = true;
                    }
                }
                if (!moved) break;
            }
            if (wire_changed) ++improved;
        }
    }

    // Stage 4: parallel track spacing. Slide interior octilinear segments that hug another net's
    // parallel track toward open space on the opposite side, keeping exact clearance, octilinear
    // geometry, and all same-net pad/fixed-copper contacts.
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        if (is_skipped(ni)) continue;
        NetRoute& nr = r.nets[ni];
        const int net = static_cast<int>(ni);
        if (pol_on && (pol.is_kelvin_net(net) || pol.is_sense_tap_net(net) || pol.net_has_quiet_rules(net) ||
                       pol.is_quiet_aggressor(net) || pol.net_has_soft_keep_away(net)))
            continue;
        std::set<PtKey> via_pts;
        for (const auto& v : nr.vias) via_pts.insert(key(v.pos));
        std::vector<const LayerShape*> pads;
        if (net < static_cast<int>(b.nets.size()))
            for (int pi : b.nets[net].pads)
                for (const auto& cs : b.pads[pi].copper) pads.push_back(&cs);
        for (const auto& fs : own_fixed[ni]) pads.push_back(&fs);
        const double rc = routed_clearance(b, net, opt);
        const double sc = net_clearance(b, net, opt);

        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            RoutedWire& w = nr.wires[wi];
            const std::size_t m = w.pts.size();
            if (m < 4) continue;
            std::set<PtKey> ends = via_pts;
            for (std::size_t o = 0; o < nr.wires.size(); ++o) {
                if (o == wi || nr.wires[o].layer != w.layer) continue;
                for (const Vec2& pt : nr.wires[o].pts) ends.insert(key(pt));
            }
            std::vector<char> anchor(m, 0);
            anchor[0] = anchor[m - 1] = 1;
            for (std::size_t k = 1; k + 1 < m; ++k) anchor[k] = ends.count(key(w.pts[k])) ? 1 : 0;

            const double hw = w.width / 2;
            bool wire_spaced = false;
            for (std::size_t k = 1; k + 2 < m; ++k) {
                if (anchor[k] || anchor[k + 1]) continue;
                const Vec2 p0 = w.pts[k - 1], p1 = w.pts[k], p2 = w.pts[k + 1], p3 = w.pts[k + 2];
                const Vec2 seg_v = p2 - p1;
                const double L = norm(seg_v);
                if (L < 1.0 || !octilinear(p1, p2) || !octilinear(p0, p1) || !octilinear(p2, p3)) continue;
                const Vec2 t = seg_v * (1.0 / L);
                const Vec2 n_l{-t.y, t.x};
                const double L_in = norm(p1 - p0), L_out = norm(p3 - p2);
                if (L_in < 1e-3 || L_out < 1e-3) continue;
                const Vec2 t_in = (p1 - p0) * (1.0 / L_in);
                const Vec2 t_out = (p3 - p2) * (1.0 / L_out);
                const double c_in = dot(t_in, n_l);
                const double c_out = dot(t_out, n_l);
                if (std::abs(c_in) < 0.5 || std::abs(c_out) < 0.5) continue;

                const double band = std::max(w.width, sc) * 2.0 + reach;
                const Box q = Shape::capsule(p1, p2, hw).bbox().inflated(band);
                const int self_prev = seg_ids[ni][wi][k - 1];
                const int self_cur = seg_ids[ni][wi][k];
                const int self_next = seg_ids[ni][wi][k + 1];

                double min_left = 1e300, min_right = 1e300;
                bool close_left = false, close_right = false;
                auto inspect_parallel = [&](const Shape& sh, double need_o, bool foreign) {
                    if (sh.kind != Shape::Kind::Capsule) return;
                    const Vec2 ov = sh.b - sh.a;
                    const double oL = norm(ov);
                    if (oL < 1.0) return;
                    const Vec2 ot = ov * (1.0 / oL);
                    if (std::abs(cross(t, ot)) > 1e-4) return;
                    const double u0 = dot(sh.a - p1, t), u1 = dot(sh.b - p1, t);
                    const double lo = std::max(0.0, std::min(u0, u1));
                    const double hi = std::min(L, std::max(u0, u1));
                    if (hi - lo <= 0.5 * w.width) return;
                    const double sn = dot(sh.a - p1, n_l);
                    const double slack = std::abs(sn) - hw - sh.r - need_o;
                    if (sn > 0.0) {
                        min_left = std::min(min_left, slack);
                        if (foreign && slack < 0.5 * std::min(w.width, need_o)) close_left = true;
                    } else if (sn < 0.0) {
                        min_right = std::min(min_right, slack);
                        if (foreign && slack < 0.5 * std::min(w.width, need_o)) close_right = true;
                    }
                };
                idx.query_ids(q, [&](int id, const Item& o) {
                    if (o.layer != w.layer) return;
                    if (o.net == net) {
                        if (id == self_prev || id == self_cur || id == self_next) return;
                        inspect_parallel(o.shape, rc, false);
                    } else {
                        const double need_o = std::max(rc, routed_clearance(b, o.net, opt));
                        inspect_parallel(o.shape, need_o, true);
                    }
                });
                sidx.query(q, [&](int si) {
                    const StaticItem& s = statics[si];
                    if (s.kind != StaticItem::Kind::FixedCopper || s.net == net) return;
                    if (s.layer >= 0 && s.layer != w.layer) return;
                    inspect_parallel(s.shape, std::max(sc, s.clearance), true);
                });

                if (!close_left && !close_right) continue;
                const double near_slack = std::min(min_left, min_right);
                const double far_slack = std::max(min_left, min_right);
                if (far_slack - near_slack <= 4.0) continue;
                const double dir = (min_right < min_left) ? 1.0 : -1.0;
                double max_shift = std::min(w.width * 0.5, sc);
                if (far_slack < 1e100) max_shift = std::min(max_shift, (far_slack - near_slack) * 0.5);
                if (max_shift < 2.0) continue;

                const double old_3len = L_in + L + L_out;
                const std::vector<Shape> old_segs{Shape::capsule(p0, p1, hw), Shape::capsule(p1, p2, hw),
                                                  Shape::capsule(p2, p3, hw)};
                const double tries[3] = {max_shift, max_shift * 0.5, max_shift * 0.25};
                for (double delta : tries) {
                    if (delta < 2.0) break;
                    const double sn = dir * delta;
                    const Vec2 p1n = p1 + t_in * (sn / c_in);
                    const Vec2 p2n = p2 + t_out * (sn / c_out);
                    if (dot(p1n - p0, t_in) <= 1.0 || dot(p3 - p2n, t_out) <= 1.0 || dot(p2n - p1n, t) <= 1.0) continue;
                    if (!octilinear(p0, p1n) || !octilinear(p1n, p2n) || !octilinear(p2n, p3)) continue;
                    const double new_3len = norm(p1n - p0) + norm(p2n - p1n) + norm(p3 - p2n);
                    if (new_3len > old_3len + w.width + 1e-6) continue;
                    if (!b.boundaries.empty() && (!b.inside_outline(p1n) || !b.inside_outline(p2n))) continue;
                    const std::vector<Shape> new_segs{Shape::capsule(p0, p1n, hw), Shape::capsule(p1n, p2n, hw),
                                                      Shape::capsule(p2n, p3, hw)};
                    bool ok = true;
                    for (const auto& s : new_segs)
                        if (!clear(net, w.layer, s)) {
                            ok = false;
                            break;
                        }
                    // Also avoid sliding into non-adjacent tracks of the same net on this layer.
                    if (ok) {
                        Box nq = new_segs[1].bbox().inflated(rc + w.width + 1.0);
                        idx.query_ids(nq, [&](int id, const Item& o) {
                            if (!ok || o.net != net || o.layer != w.layer) return;
                            if (id == self_prev || id == self_cur || id == self_next) return;
                            if (dist_shape_shape(new_segs[1], o.shape) < rc) ok = false;
                        });
                    }
                    for (std::size_t p = 0; ok && p < pads.size(); ++p) {
                        const LayerShape* cs = pads[p];
                        if (cs->layer != -1 && cs->layer != w.layer) continue;
                        if (touches(old_segs, cs, kZeroGap) && !touches(new_segs, cs, 0.0)) ok = false;
                    }
                    if (!ok) continue;
                    w.pts[k] = p1n;
                    w.pts[k + 1] = p2n;
                    replace_wire_in_idx(ni, wi);
                    wire_spaced = true;
                    break;
                }
            }
            if (wire_spaced) ++improved;
        }
    }
    return improved;
}

CopperAudit audit_copper(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    CopperAudit out;
    if (r.nets.empty()) return out;

    const RouterOptions mopt = with_margin(opt);
    const std::size_t n_nets = std::min(b.nets.size(), r.nets.size());

    // Precompute single-layer (SMD) pad flags and per-net kept fixed copper.
    std::vector<uint8_t> smd_pad(b.pads.size(), 0);
    for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
        int single_layer = -2;
        bool ok = !b.pads[pi].copper.empty();
        for (const auto& cs : b.pads[pi].copper) {
            if (cs.layer < 0) {
                ok = false;
                break;
            }
            if (single_layer == -2) single_layer = cs.layer;
            else if (single_layer != cs.layer) {
                ok = false;
                break;
            }
        }
        if (ok && single_layer >= 0) smd_pad[pi] = 1;
    }

    std::vector<std::vector<LayerShape>> own_fixed(n_nets);
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& fw = b.fixed_wires[i];
        if (fw.net < 0 || static_cast<std::size_t>(fw.net) >= n_nets) continue;
        if (i < r.fixed_wire_removed.size() && r.fixed_wire_removed[i]) continue;
        const double hw = fw.width * 0.5;
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k)
            own_fixed[static_cast<std::size_t>(fw.net)].push_back({fw.layer, Shape::capsule(fw.pts[k], fw.pts[k + 1], hw)});
    }
    for (const auto& [src, fw] : r.fixed_wire_kept_parts) {
        (void)src;
        if (fw.net < 0 || static_cast<std::size_t>(fw.net) >= n_nets) continue;
        const double hw = fw.width * 0.5;
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k)
            own_fixed[static_cast<std::size_t>(fw.net)].push_back({fw.layer, Shape::capsule(fw.pts[k], fw.pts[k + 1], hw)});
    }
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const FixedVia& fv = b.fixed_vias[i];
        if (fv.net < 0 || static_cast<std::size_t>(fv.net) >= n_nets) continue;
        if (i < r.fixed_via_removed.size() && r.fixed_via_removed[i]) continue;
        const bool known = fv.padstack >= 0 && fv.padstack < static_cast<int>(b.vias.size());
        own_fixed[static_cast<std::size_t>(fv.net)].push_back({-1, Shape::circle(fv.pos, known ? b.vias[fv.padstack].diameter / 2 : 0.0)});
    }

    // Build static & routed dynamic indices for close-run room checks (matching Stage 4).
    auto statics = build_static_items(b, mopt, true);
    SpatialIndex sidx;
    Box area;
    {
        std::vector<Box> sboxes;
        sboxes.reserve(statics.size());
        for (const auto& s : statics) {
            sboxes.push_back(s.shape.bbox());
            area.add(sboxes.back());
        }
        sidx.build(sboxes, 2000);
    }
    for (const auto& nr : r.nets) {
        for (const auto& w : nr.wires)
            for (const auto& p : w.pts) area.add(p);
        for (const auto& v : nr.vias) area.add(v.pos);
    }
    if (area.empty()) area = Box{0, 0, 1000, 1000};
    double max_c = mopt.edge_clearance_um;
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c = std::max(max_c, net_clearance(b, static_cast<int>(i), mopt));
    for (const auto& s : statics) max_c = std::max(max_c, s.clearance);
    double max_drill = 0.0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c = std::max(max_c, mopt.hole_clearance_um + max_drill / 2.0);
    double max_w = 0.0;
    for (const auto& nr : r.nets)
        for (const auto& w : nr.wires) max_w = std::max(max_w, w.width);
    const double reach = max_c + max_w + max_drill + 1.0;

    DynamicIndex idx(area.inflated(reach), 2000);
    std::vector<std::vector<std::vector<int>>> seg_ids(r.nets.size());
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        seg_ids[ni].resize(nr.wires.size());
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            const RoutedWire& w = nr.wires[wi];
            const double hw = w.width * 0.5;
            if (w.pts.size() >= 2) seg_ids[ni][wi].resize(w.pts.size() - 1, -1);
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                if (norm(w.pts[k + 1] - w.pts[k]) <= 1e-9) continue;
                seg_ids[ni][wi][k] = idx.add({static_cast<int>(ni), w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], hw), 0.0, true});
            }
        }
        for (const auto& v : nr.vias) {
            const bool known = v.padstack >= 0 && v.padstack < static_cast<int>(b.vias.size());
            idx.add({static_cast<int>(ni), -1, Shape::circle(v.pos, known ? b.vias[v.padstack].diameter / 2 : 0.0),
                     known ? b.vias[v.padstack].drill : 0.0, true});
        }
    }

    auto clear_shifted = [&](int net, int layer, const Shape& sh, int skip_a, int skip_b, int skip_c, Vec2 ep1, Vec2 ep2) {
        const double c = net_clearance(b, net, mopt);
        const double rc = routed_clearance(b, net, mopt);
        const Box q = sh.bbox().inflated(reach);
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
                    need = mopt.edge_clearance_um;
                    break;
                case StaticItem::Kind::Keepout:
                case StaticItem::Kind::WireKeepout:
                    if (s.rule_area) need = s.clearance;
                    break;
                case StaticItem::Kind::MaskKeepout:
                    if (s.net == net && net >= 0) return;
                    need = s.clearance;
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    if (s.net == net && net >= 0) return;
                    need = std::max(c, s.clearance);
                    if (s.drill > 0.0 && dist_point_shape(s.shape.a, sh) < s.drill / 2.0 + mopt.hole_clearance_um) ok = false;
                    break;
            }
            const double d = dist_shape_shape(sh, s.shape);
            if (d < need || d <= kZeroGap) ok = false;
        });
        if (!ok) return false;
        idx.query_ids(q, [&](int id, const Item& o) {
            if (!ok) return;
            if (o.layer >= 0 && o.layer != layer) return;
            if (o.net == net) {
                if (id == skip_a || id == skip_b || id == skip_c) return;
                if (o.layer == -1) return;  // own via is part of the same net
                if (o.shape.kind == Shape::Kind::Capsule &&
                    (norm(o.shape.a - ep1) < 1e-3 || norm(o.shape.b - ep1) < 1e-3 ||
                     norm(o.shape.a - ep2) < 1e-3 || norm(o.shape.b - ep2) < 1e-3))
                    return;
                if (dist_shape_shape(sh, o.shape) < rc) ok = false;
                return;
            }
            const double need = std::max(rc, routed_clearance(b, o.net, mopt));
            const double d = dist_shape_shape(sh, o.shape);
            if (d < need || d <= kZeroGap) ok = false;
            if (ok && o.drill > 0.0 && dist_point_shape(o.shape.a, sh) < o.drill / 2.0 + mopt.hole_clearance_um) ok = false;
        });
        return ok;
    };

    constexpr double kSin5 = 0.08715574274765817;   // sin(5 deg): right-angle tolerance [85, 95] deg
    constexpr double kRad85 = 85.0 * 3.14159265358979323846 / 180.0;
    constexpr double kTwoPi = 6.28318530717958647692;
    double total_um = 0.0;
    double close_um = 0.0;

    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        const int net = static_cast<int>(ni);
        out.vias += static_cast<int>(nr.vias.size());

        // Vias in single-layer (SMD) pads of their net.
        if (ni < n_nets) {
            for (const auto& v : nr.vias) {
                bool in_smd = false;
                for (int pi : b.nets[ni].pads) {
                    if (!smd_pad[static_cast<std::size_t>(pi)]) continue;
                    for (const auto& cs : b.pads[static_cast<std::size_t>(pi)].copper) {
                        if (dist_point_shape(v.pos, cs.shape) <= 1e-6) {
                            in_smd = true;
                            break;
                        }
                    }
                    if (in_smd) break;
                }
                if (in_smd) ++out.vias_in_smd_pads;
            }
        }

        // Collect all non-degenerate routed segments per layer for corner, stub, width-change audits.
        struct Seg {
            Vec2 a, b;
            double width;
            double len;
            Shape shape;
        };
        std::map<int, std::vector<Seg>> by_layer;
        for (const auto& w : nr.wires) {
            const double hw = w.width * 0.5;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                const double L = norm(w.pts[k + 1] - w.pts[k]);
                if (L <= 1e-9) continue;
                ++out.segments;
                total_um += L;
                by_layer[w.layer].push_back({w.pts[k], w.pts[k + 1], w.width, L, Shape::capsule(w.pts[k], w.pts[k + 1], hw)});
            }
        }

        for (const auto& [layer, segs] : by_layer) {
            struct Inc {
                Vec2 dir;
                double width;
                std::size_t seg_idx;
            };
            struct Node {
                Vec2 pt;
                std::vector<Inc> inc;
            };
            std::map<PtKey, Node> nodes;
            auto add_end = [&](Vec2 p, Vec2 other, double width, double L, std::size_t si) {
                PtKey pk = key(p);
                auto& nd = nodes[pk];
                if (nd.inc.empty()) nd.pt = p;
                nd.inc.push_back({(other - p) * (1.0 / L), width, si});
            };
            for (std::size_t si = 0; si < segs.size(); ++si) {
                add_end(segs[si].a, segs[si].b, segs[si].width, segs[si].len, si);
                add_end(segs[si].b, segs[si].a, segs[si].width, segs[si].len, si);
            }
            // Account for T-junctions where a segment endpoint lands strictly inside another segment.
            for (auto& [pk, nd] : nodes) {
                (void)pk;
                const std::size_t orig_n = nd.inc.size();
                for (std::size_t si = 0; si < segs.size(); ++si) {
                    bool mine = false;
                    for (std::size_t k = 0; k < orig_n; ++k)
                        if (nd.inc[k].seg_idx == si) {
                            mine = true;
                            break;
                        }
                    if (mine) continue;
                    const double da = norm(nd.pt - segs[si].a);
                    const double db = norm(nd.pt - segs[si].b);
                    if (da <= 1e-3 || db <= 1e-3) continue;
                    if (dist_point_shape(nd.pt, Shape::capsule(segs[si].a, segs[si].b, 0.0)) <= 1e-3) {
                        nd.inc.push_back({(segs[si].a - nd.pt) * (1.0 / da), segs[si].width, si});
                        nd.inc.push_back({(segs[si].b - nd.pt) * (1.0 / db), segs[si].width, si});
                    }
                }
            }

            for (const auto& [pk, nd] : nodes) {
                (void)pk;
                const std::size_t deg = nd.inc.size();
                if (deg == 1) {
                    const double hw = nd.inc[0].width * 0.5;
                    const std::size_t own_si = nd.inc[0].seg_idx;
                    bool anchored = false;
                    for (const auto& v : nr.vias) {
                        const double vr = (v.padstack >= 0 && v.padstack < static_cast<int>(b.vias.size()))
                                              ? b.vias[v.padstack].diameter * 0.5
                                              : 0.0;
                        if (norm(nd.pt - v.pos) <= vr + hw + kZeroGap) {
                            anchored = true;
                            break;
                        }
                    }
                    if (!anchored && ni < n_nets) {
                        for (int pi : b.nets[ni].pads) {
                            for (const auto& cs : b.pads[static_cast<std::size_t>(pi)].copper) {
                                if (cs.layer != -1 && cs.layer != layer) continue;
                                if (dist_point_shape(nd.pt, cs.shape) <= hw + kZeroGap) {
                                    anchored = true;
                                    break;
                                }
                            }
                            if (anchored) break;
                        }
                    }
                    if (!anchored && ni < n_nets) {
                        for (const auto& fs : own_fixed[ni]) {
                            if (fs.layer != -1 && fs.layer != layer) continue;
                            if (dist_point_shape(nd.pt, fs.shape) <= hw + kZeroGap) {
                                anchored = true;
                                break;
                            }
                        }
                    }
                    if (!anchored) {
                        const Shape end_c = Shape::circle(nd.pt, hw);
                        for (std::size_t si = 0; si < segs.size(); ++si) {
                            if (si == own_si) continue;
                            if (dist_shape_shape(end_c, segs[si].shape) <= kZeroGap) {
                                anchored = true;
                                break;
                            }
                        }
                    }
                    if (!anchored) ++out.stubs;
                } else if (deg >= 2) {
                    double nd_min_w = nd.inc[0].width, nd_max_w = nd.inc[0].width;
                    for (const auto& ic : nd.inc) {
                        nd_min_w = std::min(nd_min_w, ic.width);
                        nd_max_w = std::max(nd_max_w, ic.width);
                    }
                    if (nd_max_w - nd_min_w > 1e-6) {
                        bool in_neck = false;
                        if (opt.neckdown_um > 0.0 && ni < n_nets) {
                            for (int pi : b.nets[ni].pads) {
                                for (const auto& cs : b.pads[static_cast<std::size_t>(pi)].copper) {
                                    if (cs.layer != -1 && cs.layer != layer) continue;
                                    if (dist_point_shape(nd.pt, cs.shape) <= opt.neckdown_um + kZeroGap) {
                                        in_neck = true;
                                        break;
                                    }
                                }
                                if (in_neck) break;
                            }
                        }
                        if (in_neck) ++out.width_changes_neckdown;
                        else ++out.width_changes_other;
                    }
                    if (deg == 2) {
                        const double d = std::clamp(dot(nd.inc[0].dir, nd.inc[1].dir), -1.0, 1.0);
                        if (std::abs(d) <= kSin5) ++out.right_angle_corners;
                        else if (d > kSin5) ++out.acute_corners;
                    } else {
                        std::vector<double> ang;
                        ang.reserve(deg);
                        for (const auto& ic : nd.inc) ang.push_back(std::atan2(ic.dir.y, ic.dir.x));
                        std::sort(ang.begin(), ang.end());
                        for (std::size_t i = 0; i < deg; ++i) {
                            double gap = (i + 1 < deg ? ang[i + 1] : ang[0] + kTwoPi) - ang[i];
                            if (gap > 1e-4 && gap < kRad85) ++out.acute_corners;
                        }
                    }
                }
            }
        }

        // Close-run length: parallel spans hugging a foreign track while room exists on the opposite side.
        // Room test: shifting the overlapping span opposite the close neighbour by min(w/4, clearance/2)
        // clears static obstacles, foreign copper, non-adjacent same-net copper, and the board outline.
        const double rc = routed_clearance(b, net, mopt);
        const double sc = net_clearance(b, net, mopt);
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            const RoutedWire& w = nr.wires[wi];
            if (w.pts.size() < 2) continue;
            const double hw = w.width * 0.5;
            const double shift = std::min(w.width * 0.25, sc * 0.5);
            if (shift < 1.0) continue;
            const double band = std::max(w.width, sc) * 2.0 + reach;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                const Vec2 p1 = w.pts[k], p2 = w.pts[k + 1];
                const double L = norm(p2 - p1);
                if (L < 1.0) continue;
                const Vec2 t = (p2 - p1) * (1.0 / L);
                const Vec2 n_l{-t.y, t.x};
                const Box q = Shape::capsule(p1, p2, hw).bbox().inflated(band);

                std::vector<std::pair<double, double>> close_left, close_right;
                auto inspect = [&](const Shape& sh, double need_o) {
                    if (sh.kind != Shape::Kind::Capsule) return;
                    const Vec2 ov = sh.b - sh.a;
                    const double oL = norm(ov);
                    if (oL < 1.0) return;
                    const Vec2 ot = ov * (1.0 / oL);
                    if (std::abs(cross(t, ot)) > 1e-4) return;
                    const double u0 = dot(sh.a - p1, t), u1 = dot(sh.b - p1, t);
                    const double lo = std::max(0.0, std::min(u0, u1));
                    const double hi = std::min(L, std::max(u0, u1));
                    if (hi - lo <= 0.5 * w.width) return;
                    const double sn = dot(sh.a - p1, n_l);
                    const double slack = std::abs(sn) - hw - sh.r - need_o;
                    if (slack < 0.5 * std::min(w.width, need_o)) {
                        if (sn > 0.0) close_left.emplace_back(lo, hi);
                        else if (sn < 0.0) close_right.emplace_back(lo, hi);
                    }
                };
                idx.query_ids(q, [&](int id, const Item& o) {
                    (void)id;
                    if (o.net == net || o.layer != w.layer) return;
                    inspect(o.shape, std::max(rc, routed_clearance(b, o.net, mopt)));
                });
                sidx.query(q, [&](int si) {
                    const StaticItem& s = statics[si];
                    if (s.kind != StaticItem::Kind::FixedCopper || s.net == net) return;
                    if (s.layer >= 0 && s.layer != w.layer) return;
                    inspect(s.shape, std::max(sc, s.clearance));
                });

                const int skip_a = k > 0 ? seg_ids[ni][wi][k - 1] : -1;
                const int skip_b = seg_ids[ni][wi][k];
                const int skip_c = k + 2 < w.pts.size() ? seg_ids[ni][wi][k + 1] : -1;
                auto count_side = [&](std::vector<std::pair<double, double>>& spans, double away_dir) {
                    if (spans.empty()) return;
                    std::sort(spans.begin(), spans.end());
                    std::vector<std::pair<double, double>> merged;
                    for (const auto& sp : spans) {
                        if (merged.empty() || sp.first > merged.back().second) merged.push_back(sp);
                        else merged.back().second = std::max(merged.back().second, sp.second);
                    }
                    for (const auto& [a, b_end] : merged) {
                        const Vec2 q1 = p1 + t * a + n_l * (away_dir * shift);
                        const Vec2 q2 = p1 + t * b_end + n_l * (away_dir * shift);
                        if (!b.boundaries.empty() && (!b.inside_outline(q1) || !b.inside_outline(q2))) continue;
                        if (clear_shifted(net, w.layer, Shape::capsule(q1, q2, hw), skip_a, skip_b, skip_c, p1, p2))
                            close_um += (b_end - a);
                    }
                };
                count_side(close_left, -1.0);
                count_side(close_right, +1.0);
            }
        }
    }
    out.track_mm = total_um / 1000.0;
    out.close_run_mm = close_um / 1000.0;
    return out;
}

}  // namespace kr::detail
