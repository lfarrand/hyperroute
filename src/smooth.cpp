// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Pull-tight: straighten routed wires after export. A run of grid steps between two fixed
// vertices is replaced by one octilinear segment, or by a 45-degree dogleg (one straight and
// one diagonal segment), when that is shorter, or as long with fewer segments, and keeps
// exact clearance to everything else. Fixed vertices are wire endpoints, junctions (where
// another wire or a via of the same net attaches) and anything that would lose contact
// with a pad. Every candidate is checked with exact geometry, so the result is as safe as
// the input; the verifier still re-checks it afterwards.
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "kr/exact_geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/route_tidy.hpp"
#include "kr/ses_writer.hpp"
#include "kr/via_spans.hpp"
#include "existing.hpp"
#include "obstacles.hpp"
#include "route_quality.hpp"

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
               const std::vector<uint8_t>* skip_nets,
               const std::function<bool()>& should_stop) {
    auto stop = [&]() { return should_stop && should_stop(); };
    if (stop()) return 0;
    auto is_skipped = [skip_nets](std::size_t ni) {
        return skip_nets != nullptr && ni < skip_nets->size() && (*skip_nets)[ni] != 0;
    };
    // Stage 1: join degree-2 same-layer same-width wire-to-wire junctions before building the
    // dynamic index so straightening can pull tight across connection splices.
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        if (stop()) return 0;
        if (!is_skipped(ni)) merge_degree2_wires(r.nets[ni]);
    }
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
                        const DruItemType tb = detail::static_item_dru_type(
                            s.kind, s.multilayer, s.is_fixed_via, s.drill, s.pad_hole);
                        need = pol.effective_pair_clearance(net, s.net, layer, seg.a, seg.b, need,
                                                            opt.clearance_margin_um, DruItemType::Track, tb);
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
                const DruItemType tb = (o.layer < 0 || o.drill > 0.0) ? DruItemType::Via : DruItemType::Track;
                need = pol.effective_pair_clearance(net, o.net, layer, seg.a, seg.b, need, rm, DruItemType::Track, tb);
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

    auto connects = [&](const std::vector<Shape>& segs, const LayerShape* cs) {
        for (const auto& s : segs)
            if (shapes_connect(s, cs->shape)) return true;
        return false;
    };

    int improved = 0;
    for (std::size_t ni = 0; ni < r.nets.size(); ++ni) {
        if (stop()) return improved;
        if (is_skipped(ni)) continue;
        NetRoute& nr = r.nets[ni];
        const int net = static_cast<int>(ni);
        // Preserve Kelvin star-point branch isolation and soft keep-away detours untouched.
        if (pol_on && (pol.is_kelvin_net(net) || pol.is_sense_tap_net(net) || pol.net_has_quiet_rules(net) ||
                       pol.is_quiet_aggressor(net) || pol.net_has_soft_keep_away(net)))
            continue;
        // Same-net attachment points: wire ends on each layer, and vias on every layer.
        std::set<PtKey> via_pts;
        const int nl = static_cast<int>(b.layers.size());
        struct OwnVia {
            Vec2 pos;
            double r = 0.0;
            LayerSpan span{0, 0};
        };
        std::vector<OwnVia> own_vias;
        for (const auto& v : nr.vias) {
            via_pts.insert(key(v.pos));
            if (v.padstack >= 0 && v.padstack < static_cast<int>(b.vias.size())) {
                const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
                if (vp.diameter > 0.0) own_vias.push_back({v.pos, vp.diameter * 0.5, effective_via_span(vp, nl)});
            }
        }
        for (const auto& fv : b.fixed_vias) {
            if (fv.net != net) continue;
            if (fv.padstack >= 0 && fv.padstack < static_cast<int>(b.vias.size())) {
                const ViaPadstack& vp = b.vias[static_cast<std::size_t>(fv.padstack)];
                if (vp.diameter > 0.0) own_vias.push_back({fv.pos, vp.diameter * 0.5, effective_via_span(vp, nl)});
            }
        }
        auto off_center_via_hit = [&](const std::vector<Shape>& run, int layer, const OwnVia& ov) -> bool {
            if (!via_touches_layer(ov.span, layer)) return false;
            for (const auto& s : run) {
                if (norm(ov.pos - s.a) <= 1.0 || norm(ov.pos - s.b) <= 1.0) continue;
                const double d = dist_point_segment(ov.pos, s.a, s.b);
                if (d > 1.0 && d < ov.r + s.r - 1e-3) return true;
            }
            return false;
        };
        std::vector<const LayerShape*> pads;
        if (net < static_cast<int>(b.nets.size()))
            for (int pi : b.nets[net].pads)
                for (const auto& cs : b.pads[pi].copper) pads.push_back(&cs);
        for (const auto& fs : own_fixed[ni]) pads.push_back(&fs);

        // Stage 2: straighten runs between fixed anchors on each wire.
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            if (stop()) return improved;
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
                        // Keep contact with every same-net pad or fixed copper the old run connected to.
                        for (std::size_t p = 0; ok && p < pads.size(); ++p) {
                            const LayerShape* cs = pads[p];
                            if (cs->layer != -1 && cs->layer != w.layer) continue;
                            if (connects(old_segs, cs) && !connects(segs, cs)) ok = false;
                        }
                        // Do not pull a segment off-center across a same-net via annular ring
                        // (KiCad DRC `track_not_centered_on_via`).
                        for (const auto& ov : own_vias) {
                            if (!ok) break;
                            if (off_center_via_hit(segs, w.layer, ov) && !off_center_via_hit(old_segs, w.layer, ov))
                                ok = false;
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
            if (stop()) return improved;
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
                                        if (connects(old_segs, cs) && !connects(new_segs, cs)) {
                                            pads_ok = false;
                                            break;
                                        }
                                    }
                                    if (!pads_ok) continue;
                                    bool vias_ok = true;
                                    for (const auto& ov : own_vias) {
                                        if (off_center_via_hit(new_segs, w.layer, ov) &&
                                            !off_center_via_hit(old_segs, w.layer, ov)) {
                                            vias_ok = false;
                                            break;
                                        }
                                    }
                                    if (!vias_ok) continue;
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
        if (stop()) return improved;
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
                        if (connects(old_segs, cs) && !connects(new_segs, cs)) ok = false;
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
        for (const auto& a : nr.arcs) {
            KiCadArc ka;
            ka.start_um = a.start;
            ka.mid_um = a.mid;
            ka.end_um = a.end;
            ka.width_um = a.width;
            total_um += ka.length_um();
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
                    if (!anchored && !nr.arcs.empty()) {
                        for (const auto& a : nr.arcs) {
                            if (a.layer != layer) continue;
                            if (norm(nd.pt - a.start) <= hw + a.width * 0.5 + kZeroGap ||
                                norm(nd.pt - a.end) <= hw + a.width * 0.5 + kZeroGap) {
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

namespace kr {

namespace {

using detail::DynamicIndex;
using detail::PolicyContext;
using detail::SpatialIndex;
using detail::StaticItem;

struct TautItem {
    int net = -1;
    LayerSpan copper_span{-1, -1};
    LayerSpan drill_span{-1, -1};
    Shape shape;
    double drill = 0.0;
    bool via = false;
    bool alive = true;
};

class TautDynamicIndex {
public:
    TautDynamicIndex(const Box& area, double bucket) : area_(area), bucket_(bucket) {
        bucket_ = detail::bucket_grid(area, bucket, nx_, ny_);
        cells_.resize(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_));
    }

    int add(const TautItem& it) {
        const int id = static_cast<int>(items_.size());
        items_.push_back(it);
        seen_.push_back(0);
        visit_cells(it.shape.bbox(), [&](std::vector<int>& cell) { cell.push_back(id); });
        return id;
    }

    void remove(int id) {
        if (id >= 0 && static_cast<std::size_t>(id) < items_.size()) {
            items_[static_cast<std::size_t>(id)].alive = false;
        }
    }

    template <class F>
    void query(const Box& q, F&& f) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit_cells(q, [&](const std::vector<int>& cell) {
            for (int id : cell) {
                const std::size_t uid = static_cast<std::size_t>(id);
                if (seen_[uid] == stamp_ || !items_[uid].alive) continue;
                seen_[uid] = stamp_;
                f(items_[uid]);
            }
        });
    }

private:
    template <class F>
    void visit_cells(const Box& b, F&& f) {
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                f(cells_[static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(x)]);
            }
        }
    }

    int cx(double x) const { return std::clamp(detail::floor_to_cell((x - area_.x0) / bucket_), 0, nx_ - 1); }
    int cy(double y) const { return std::clamp(detail::floor_to_cell((y - area_.y0) / bucket_), 0, ny_ - 1); }

    Box area_;
    double bucket_;
    int nx_ = 1, ny_ = 1;
    std::vector<std::vector<int>> cells_;
    std::vector<TautItem> items_;
    std::vector<uint32_t> seen_;
    uint32_t stamp_ = 0;
};

using TautPtKey = std::pair<long long, long long>;

long long taut_clamp_ll(double v) {
    if (!std::isfinite(v)) return 0;
    constexpr double kLim = 4.0e18;
    return std::llround(std::clamp(v, -kLim, kLim));
}

TautPtKey taut_pt_key(Vec2 p) { return {taut_clamp_ll(p.x * 1000.0), taut_clamp_ll(p.y * 1000.0)}; }

Vec2 taut_quantize(Vec2 p, double upu) {
    if (upu <= 0.0 || !std::isfinite(p.x) || !std::isfinite(p.y)) return p;
    return {static_cast<double>(taut_clamp_ll(p.x * upu)) / upu,
            static_cast<double>(taut_clamp_ll(p.y * upu)) / upu};
}

exact::Point taut_to_exact(Vec2 p, double scale) {
    return {static_cast<std::int64_t>(taut_clamp_ll(p.x * scale)),
            static_cast<std::int64_t>(taut_clamp_ll(p.y * scale))};
}

bool taut_point_in_exact_poly(exact::Point p, const std::vector<exact::Point>& poly) {
    const std::size_t n = poly.size();
    if (n < 3) return false;
    int winding = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const exact::Point a = poly[i];
        const exact::Point b = poly[(i + 1) % n];
        if (a.y <= p.y) {
            if (b.y > p.y && exact::orientation(a, b, p) > 0) ++winding;
        } else {
            if (b.y <= p.y && exact::orientation(a, b, p) < 0) --winding;
        }
    }
    return winding != 0;
}

Vec2 taut_rotate(Vec2 v, double angle_rad) {
    const double c = std::cos(angle_rad);
    const double s = std::sin(angle_rad);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

double taut_poly_len(const std::vector<Vec2>& pts, std::size_t from, std::size_t to) {
    double s = 0.0;
    for (std::size_t k = from; k < to; ++k) s += norm(pts[k + 1] - pts[k]);
    return s;
}

double taut_total_len(const std::vector<Vec2>& pts) {
    return pts.size() >= 2 ? taut_poly_len(pts, 0, pts.size() - 1) : 0.0;
}

// Compute the Fermat-Torricelli point minimizing |A-P| + |B-P| + |C-P| (when all triangle angles < 120 deg).
std::optional<Vec2> fermat_point(Vec2 a, Vec2 b, Vec2 c) {
    auto angle_at = [](Vec2 v, Vec2 p1, Vec2 p2) -> double {
        const Vec2 u1 = p1 - v, u2 = p2 - v;
        const double l1 = norm(u1), l2 = norm(u2);
        if (l1 <= 1e-6 || l2 <= 1e-6) return 4.0;
        return std::acos(std::clamp(dot(u1, u2) / (l1 * l2), -1.0, 1.0));
    };
    constexpr double k120 = 2.0943951023931953;  // 120 deg
    if (angle_at(a, b, c) >= k120 - 1e-4) return std::nullopt;
    if (angle_at(b, a, c) >= k120 - 1e-4) return std::nullopt;
    if (angle_at(c, a, b) >= k120 - 1e-4) return std::nullopt;
    // Construct equilateral triangles outward on AB and BC, then intersect C-E_ab and A-E_bc.
    const double sgn = cross(b - a, c - a) >= 0.0 ? -1.0 : 1.0;
    constexpr double kCos60 = 0.5;
    constexpr double kSin60 = 0.8660254037844386;
    auto rot60 = [&](Vec2 v, double s) -> Vec2 {
        return {v.x * kCos60 - v.y * (s * kSin60), v.x * (s * kSin60) + v.y * kCos60};
    };
    const Vec2 e_ab = a + rot60(b - a, sgn);
    const Vec2 e_bc = b + rot60(c - b, sgn);
    const Vec2 d1 = e_ab - c;
    const Vec2 d2 = e_bc - a;
    const double denom = cross(d1, d2);
    if (std::abs(denom) <= 1e-9) return std::nullopt;
    const double t = cross(a - c, d2) / denom;
    return c + d1 * t;
}

bool taut_protected_point(const ProtectedIntent& intent, int net, int layer, Vec2 p) {
    for (const auto& j : intent.teardrop_junctions) {
        if (j.net >= 0 && j.net != net) continue;
        if (j.layer >= 0 && layer >= 0 && j.layer != layer) continue;
        if (norm(p - j.pos) <= j.radius_um + kZeroGap) return true;
    }
    for (const auto& j : intent.locked_junctions) {
        if (j.net >= 0 && j.net != net) continue;
        if (j.layer >= 0 && layer >= 0 && j.layer != layer) continue;
        if (norm(p - j.pos) <= j.radius_um + kZeroGap) return true;
    }
    return false;
}

bool taut_protected_segment(const ProtectedIntent& intent, int net, int layer, Vec2 a, Vec2 b) {
    if (taut_protected_point(intent, net, layer, a) || taut_protected_point(intent, net, layer, b)) return true;
    auto hits = [&](const ProtectedSegment& ps) -> bool {
        if (ps.net >= 0 && ps.net != net) return false;
        if (ps.layer >= 0 && layer >= 0 && ps.layer != layer) return false;
        return dist_segment_segment(a, b, ps.a, ps.b) <= ps.tol_um + kZeroGap;
    };
    for (const auto& ps : intent.tuned_segments)
        if (hits(ps)) return true;
    for (const auto& ps : intent.coupled_pair_segments)
        if (hits(ps)) return true;
    for (const auto& ps : intent.locked_segments)
        if (hits(ps)) return true;
    return false;
}

bool taut_merge_degree2_wires(NetRoute& nr, const ProtectedIntent& intent, int net) {
    if (nr.wires.size() < 2) return false;
    std::set<TautPtKey> via_pts;
    for (const auto& v : nr.vias) via_pts.insert(taut_pt_key(v.pos));

    bool any_merged = false;
    for (;;) {
        std::map<std::pair<int, TautPtKey>, int> ep_count, int_count;
        for (const auto& w : nr.wires) {
            if (w.pts.size() < 2) continue;
            ++ep_count[{w.layer, taut_pt_key(w.pts.front())}];
            ++ep_count[{w.layer, taut_pt_key(w.pts.back())}];
            for (std::size_t k = 1; k + 1 < w.pts.size(); ++k) ++int_count[{w.layer, taut_pt_key(w.pts[k])}];
        }
        bool merged_step = false;
        for (std::size_t i = 0; i < nr.wires.size() && !merged_step; ++i) {
            RoutedWire& wi = nr.wires[i];
            if (wi.pts.size() < 2) continue;
            const TautPtKey ki0 = taut_pt_key(wi.pts.front()), ki1 = taut_pt_key(wi.pts.back());
            if (ki0 == ki1) continue;
            for (std::size_t j = i + 1; j < nr.wires.size() && !merged_step; ++j) {
                RoutedWire& wj = nr.wires[j];
                if (wj.pts.size() < 2 || wj.layer != wi.layer || std::abs(wj.width - wi.width) > 1e-9) continue;
                const TautPtKey kj0 = taut_pt_key(wj.pts.front()), kj1 = taut_pt_key(wj.pts.back());
                if (kj0 == kj1) continue;
                if ((ki0 == kj0 && ki1 == kj1) || (ki0 == kj1 && ki1 == kj0)) continue;
                TautPtKey shared{};
                Vec2 shared_pt{};
                bool found = false;
                if (ki1 == kj0) {
                    shared = ki1;
                    shared_pt = wi.pts.back();
                    found = true;
                } else if (ki1 == kj1) {
                    shared = ki1;
                    shared_pt = wi.pts.back();
                    found = true;
                } else if (ki0 == kj0) {
                    shared = ki0;
                    shared_pt = wi.pts.front();
                    found = true;
                } else if (ki0 == kj1) {
                    shared = ki0;
                    shared_pt = wi.pts.front();
                    found = true;
                }
                if (!found) continue;
                if (via_pts.count(shared) != 0) continue;
                if (ep_count[{wi.layer, shared}] != 2 || int_count[{wi.layer, shared}] != 0) continue;
                if (taut_protected_point(intent, net, wi.layer, shared_pt)) continue;
                if (taut_pt_key(wi.pts.front()) == shared) std::reverse(wi.pts.begin(), wi.pts.end());
                if (taut_pt_key(wj.pts.back()) == shared) std::reverse(wj.pts.begin(), wj.pts.end());
                wi.pts.insert(wi.pts.end(), wj.pts.begin() + 1, wj.pts.end());
                wj.pts.clear();
                merged_step = true;
                any_merged = true;
            }
        }
        if (!merged_step) break;
        nr.wires.erase(std::remove_if(nr.wires.begin(), nr.wires.end(),
                                      [](const RoutedWire& w) { return w.pts.size() < 2; }),
                       nr.wires.end());
    }
    return any_merged;
}

bool net_routes_exact_equal(const NetRoute& a, const NetRoute& b) {
    if (a.wires.size() != b.wires.size() || a.vias.size() != b.vias.size()) return false;
    for (std::size_t i = 0; i < a.wires.size(); ++i) {
        if (a.wires[i].layer != b.wires[i].layer || a.wires[i].width != b.wires[i].width ||
            a.wires[i].pts.size() != b.wires[i].pts.size())
            return false;
        for (std::size_t k = 0; k < a.wires[i].pts.size(); ++k) {
            if (a.wires[i].pts[k].x != b.wires[i].pts[k].x || a.wires[i].pts[k].y != b.wires[i].pts[k].y)
                return false;
        }
    }
    for (std::size_t i = 0; i < a.vias.size(); ++i) {
        if (a.vias[i].padstack != b.vias[i].padstack || a.vias[i].pos.x != b.vias[i].pos.x ||
            a.vias[i].pos.y != b.vias[i].pos.y)
            return false;
    }
    return true;
}

}  // namespace

TautCorridorStats taut_corridor_shorten(const Board& board,
                                        RouteResult& result,
                                        const RouterOptions& router_opt,
                                        const ProtectedIntent& user_intent,
                                        const KiCadPcb* pcb,
                                        const TautVerifierFn& verifier_override) {
    TautCorridorStats stats;
    const bool has_removals = !result.fixed_wire_removed.empty() || !result.fixed_via_removed.empty();
    const Board written_board = has_removals ? detail::board_as_written(board, result) : Board{};
    const Board& b = has_removals ? written_board : board;
    const std::size_t n_nets = std::min(b.nets.size(), result.nets.size());

    auto measure_totals = [&](double& len_um, int& segs, int& bends, int& vias) {
        const detail::RouteQuality rq = detail::route_quality(b, result);
        len_um = rq.board.length;
        segs = rq.board.segments;
        bends = rq.board.bends;
        vias = 0;
        for (std::size_t ni = 0; ni < n_nets; ++ni) vias += static_cast<int>(result.nets[ni].vias.size());
    };
    measure_totals(stats.length_before_um, stats.segments_before, stats.bends_before, stats.vias_before);
    stats.length_after_um = stats.length_before_um;
    stats.segments_after = stats.segments_before;
    stats.bends_after = stats.bends_before;
    stats.vias_after = stats.vias_before;
    if (n_nets == 0) return stats;

    // Collect protected intent (tuned lengths, diff pairs, locked/kept copper, teardrops, policy nets).
    const ProtectedIntent intent = collect_protected_intent(b, result, router_opt, user_intent, pcb);
    const RouterOptions opt = detail::with_margin(router_opt);
    const PolicyContext pol = PolicyContext::build(b, opt);
    const bool pol_on = pol.active;
    const double rm = detail::routed_margin(b, opt);
    const double upu = b.units_per_um();
    const double exact_scale = upu > 0.0 ? upu : 1000.0;
    const double q_pad = upu > 0.0 ? std::max(0.5, 1.5 / upu) : 0.5;
    const int nl = static_cast<int>(b.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};

    // Build whole-net exemption mask: matched lengths, differential pairs, locked/protected, policy nets.
    std::vector<uint8_t> skip_net(n_nets, 0);
    std::map<std::string, std::size_t> name_to_idx;
    for (std::size_t ni = 0; ni < n_nets; ++ni) name_to_idx.emplace(b.nets[ni].name, ni);
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        const int net = static_cast<int>(ni);
        const std::string& nm = b.nets[ni].name;
        bool exempt = false;
        if (intent.tuned_nets.count(net) != 0 || intent.tuned_net_names.count(nm) != 0) exempt = true;
        if (intent.diff_pair_nets.count(net) != 0 || intent.diff_pair_net_names.count(nm) != 0) exempt = true;
        if (intent.locked_nets.count(net) != 0 || intent.locked_net_names.count(nm) != 0) exempt = true;
        if (pol_on && (pol.is_kelvin_net(net) || pol.is_sense_tap_net(net) || pol.net_has_quiet_rules(net) ||
                       pol.is_quiet_aggressor(net) || pol.net_has_soft_keep_away(net)))
            exempt = true;
        if (!exempt && intent.auto_detect_diff_pairs) {
            std::string mate;
            if (nm.ends_with("_P")) mate = nm.substr(0, nm.size() - 1) + "N";
            else if (nm.ends_with("_N")) mate = nm.substr(0, nm.size() - 1) + "P";
            else if (nm.ends_with('+')) mate = nm.substr(0, nm.size() - 1) + "-";
            else if (nm.ends_with('-')) mate = nm.substr(0, nm.size() - 1) + "+";
            if (!mate.empty() && name_to_idx.count(mate) != 0) exempt = true;
        }
        if (exempt) skip_net[ni] = 1;
    }

    // Build static obstacle index (claimable masks closed: never claim a new mask aperture).
    const std::vector<StaticItem> statics = detail::build_static_items(b, opt, true);
    const std::vector<detail::EdgePadOutlineWindow> edge_windows =
        opt.edge_pad_windows ? detail::edge_pad_outline_windows(b, opt.edge_clearance_um)
                             : std::vector<detail::EdgePadOutlineWindow>{};
    SpatialIndex sidx;
    Box area;
    {
        std::vector<Box> sboxes;
        sboxes.reserve(statics.size());
        for (const auto& s : statics) {
            sboxes.push_back(s.shape.bbox());
            area.add(sboxes.back());
        }
        sidx.build(sboxes, 2000.0);
    }
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        for (const auto& w : result.nets[ni].wires)
            for (const Vec2& p : w.pts) area.add(p);
        for (const auto& v : result.nets[ni].vias) area.add(v.pos);
    }
    if (area.empty()) return stats;

    double max_c = opt.edge_clearance_um;
    for (const auto& s : statics) max_c = std::max(max_c, s.clearance);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
        max_c = std::max(max_c, detail::net_clearance(b, static_cast<int>(ni), opt));
    double max_drill = 0.0;
    for (const auto& vp : b.vias) max_drill = std::max(max_drill, vp.drill);
    max_c = std::max(max_c, opt.hole_clearance_um + max_drill * 0.5);
    if (pol_on) {
        max_c = std::max(max_c, std::max(pol.global_max_hard_ka, pol.global_max_dru_clearance) +
                                    opt.clearance_margin_um);
    }
    double max_w = b.default_width;
    for (std::size_t ni = 0; ni < n_nets; ++ni)
        for (const auto& w : result.nets[ni].wires) max_w = std::max(max_w, w.width);
    const double reach = max_c + max_w + max_drill + 1.0;

    TautDynamicIndex didx(area.inflated(reach), 2000.0);
    std::vector<std::vector<int>> net_dids(n_nets);
    auto index_net = [&](std::size_t ni) {
        const int net = static_cast<int>(ni);
        const NetRoute& nr = result.nets[ni];
        for (const auto& w : nr.wires) {
            const LayerSpan wsp{w.layer, w.layer};
            const double hw = w.width * 0.5;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                net_dids[ni].push_back(
                    didx.add({net, wsp, wsp, Shape::capsule(w.pts[k], w.pts[k + 1], hw), 0.0, false, true}));
            }
        }
        for (const auto& v : nr.vias) {
            const bool known = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size();
            const double rad = known ? b.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5 : 0.0;
            const double drill = known ? b.vias[static_cast<std::size_t>(v.padstack)].drill : 0.0;
            LayerSpan csp = all_layers;
            LayerSpan dsp = all_layers;
            if (known) {
                const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
                const LayerSpan eff = effective_via_span(vp, nl);
                const LayerSpan raw = resolve_via_span(vp, nl);
                if (eff.valid(nl)) csp = eff;
                if (raw.valid(nl)) dsp = raw;
            }
            net_dids[ni].push_back(didx.add({net, csp, dsp, Shape::circle(v.pos, rad), drill, true, true}));
        }
    };
    auto reindex_net = [&](std::size_t ni) {
        for (int id : net_dids[ni]) didx.remove(id);
        net_dids[ni].clear();
        index_net(ni);
    };
    for (std::size_t ni = 0; ni < n_nets; ++ni) index_net(ni);

    // Precompute per-net fixed copper contacts (pads + fixed wires + fixed vias).
    std::vector<std::vector<LayerShape>> own_fixed(n_nets);
    for (const auto& fw : b.fixed_wires) {
        if (fw.net >= 0 && static_cast<std::size_t>(fw.net) < n_nets) {
            const double hw = fw.width * 0.5;
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k)
                own_fixed[static_cast<std::size_t>(fw.net)].push_back(
                    {fw.layer, Shape::capsule(fw.pts[k], fw.pts[k + 1], hw)});
        }
    }
    for (const auto& fv : b.fixed_vias) {
        if (fv.net < 0 || static_cast<std::size_t>(fv.net) >= n_nets) continue;
        const bool known = fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < b.vias.size();
        const double rad = known ? b.vias[static_cast<std::size_t>(fv.padstack)].diameter * 0.5 : 0.0;
        own_fixed[static_cast<std::size_t>(fv.net)].push_back({-1, Shape::circle(fv.pos, rad)});
    }

    // Exact rule-aware clearance test for one candidate track segment.
    auto segment_clear = [&](int net, int layer, Vec2 a, Vec2 b_pt, double width) -> bool {
        if (norm(b_pt - a) <= 1e-6) return true;
        const Shape seg = Shape::capsule(a, b_pt, width * 0.5);
        if (!b.boundaries.empty()) {
            if ((!b.inside_outline(a) || !b.inside_outline(b_pt)) &&
                (edge_windows.empty() || !detail::shape_outline_ok_with_windows(b, edge_windows, net, layer, false, seg)))
                return false;
        }
        if (pol_on) {
            if (!pol.is_layer_allowed(net, layer)) return false;
            if (pol.dru_active && !pol.check_dru_segment(net, layer, a, b_pt, width, opt.clearance_margin_um))
                return false;
        }
        const double c = detail::net_clearance(b, net, opt);
        const Box q = seg.bbox().inflated(reach);
        bool ok = true;
        sidx.query(q, [&](int si) {
            if (!ok) return;
            const StaticItem& s = statics[static_cast<std::size_t>(si)];
            if (s.layer >= 0 && s.layer != layer) return;
            double need = c;
            switch (s.kind) {
                case StaticItem::Kind::ViaKeepout:
                    return;
                case StaticItem::Kind::Edge:
                    if (!edge_windows.empty() && !s.is_cutout &&
                        detail::edge_window_exempts(edge_windows, net, layer, false, seg, s.shape.a, s.shape.b,
                                                    opt.edge_clearance_um))
                        return;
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
                    if (pol_on) {
                        const DruItemType tb = detail::static_item_dru_type(
                            s.kind, s.multilayer, s.is_fixed_via, s.drill, s.pad_hole);
                        need = pol.effective_pair_clearance_span(net, s.net, layer, layer, seg, s.shape, need,
                                                                 opt.clearance_margin_um, DruItemType::Track, tb);
                    }
                    if (s.drill > 0.0) {
                        const double eff_hc = pol_on
                                                  ? pol.dru_hole_clearance(s.net, layer, s.shape.a,
                                                                           std::max(opt.hole_clearance_um, s.pad_floor),
                                                                           opt.clearance_margin_um)
                                                  : std::max(opt.hole_clearance_um, s.pad_floor);
                        if (dist_point_shape(s.shape.a, seg) < s.drill * 0.5 + eff_hc) ok = false;
                    }
                    break;
            }
            const double d = dist_shape_shape(seg, s.shape);
            if (d < need || d <= kZeroGap) ok = false;
        });
        if (!ok) return false;

        const LayerSpan lsp{layer, layer};
        const double rc = detail::routed_clearance(b, net, opt);
        didx.query(q, [&](const TautItem& o) {
            if (!ok || o.net == net) return;
            const bool copper_hit = spans_overlap(lsp, o.copper_span);
            const bool drill_hit = o.via && o.drill > 0.0 && spans_overlap(lsp, o.drill_span);
            if (!copper_hit && !drill_hit) return;
            if (drill_hit) {
                const double hc = pol_on ? pol.dru_hole_clearance(o.net, layer, o.shape.a, opt.hole_clearance_um, rm)
                                         : opt.hole_clearance_um;
                if (dist_point_shape(o.shape.a, seg) < o.drill * 0.5 + hc) {
                    ok = false;
                    return;
                }
            }
            if (!copper_hit) return;
            double need = std::max(rc, detail::routed_clearance(b, o.net, opt));
            if (pol_on) {
                const DruItemType tb = o.via ? DruItemType::Via : DruItemType::Track;
                need = pol.effective_pair_clearance_span(net, o.net, layer, layer, seg, o.shape, need, rm,
                                                         DruItemType::Track, tb);
            }
            const double d = dist_shape_shape(seg, o.shape);
            if (d < need || d <= kZeroGap) ok = false;
        });
        return ok;
    };

    // Exact integer winding-number homotopy check: no foreign obstacle may lie strictly inside the
    // polygon swept between old_pts and new_pts, keeping the taut path inside the free corridor.
    auto swept_corridor_free = [&](int net, int layer, const std::vector<Vec2>& old_pts,
                                   const std::vector<Vec2>& new_pts) -> bool {
        if (old_pts.size() < 2 || new_pts.size() < 2) return true;
        std::vector<exact::Point> poly;
        poly.reserve(old_pts.size() + new_pts.size());
        Box bb;
        auto push_pt = [&](Vec2 p) {
            bb.add(p);
            const exact::Point ep = taut_to_exact(p, exact_scale);
            if (poly.empty() || poly.back() != ep) poly.push_back(ep);
        };
        for (const Vec2& p : old_pts) push_pt(p);
        for (std::size_t k = new_pts.size(); k-- > 0;) push_pt(new_pts[k]);
        while (poly.size() >= 2 && poly.back() == poly.front()) poly.pop_back();
        if (poly.size() < 3) return true;

        bool free = true;
        const Box q = bb.inflated(1.0);
        auto check_shape = [&](const Shape& sh) {
            if (!free) return;
            switch (sh.kind) {
                case Shape::Kind::Circle:
                    if (taut_point_in_exact_poly(taut_to_exact(sh.a, exact_scale), poly)) free = false;
                    break;
                case Shape::Kind::Capsule:
                    if (taut_point_in_exact_poly(taut_to_exact(sh.a, exact_scale), poly) ||
                        taut_point_in_exact_poly(taut_to_exact(sh.b, exact_scale), poly))
                        free = false;
                    break;
                case Shape::Kind::Polygon:
                    for (const Vec2& vp : sh.pts) {
                        if (taut_point_in_exact_poly(taut_to_exact(vp, exact_scale), poly)) {
                            free = false;
                            break;
                        }
                    }
                    break;
            }
        };

        sidx.query(q, [&](int si) {
            if (!free) return;
            const StaticItem& s = statics[static_cast<std::size_t>(si)];
            if (s.layer >= 0 && s.layer != layer) return;
            if (s.kind == StaticItem::Kind::ViaKeepout) return;
            if ((s.kind == StaticItem::Kind::Pad || s.kind == StaticItem::Kind::FixedCopper ||
                 s.kind == StaticItem::Kind::MaskKeepout) &&
                s.net == net && net >= 0)
                return;
            check_shape(s.shape);
        });
        if (!free) return false;

        const LayerSpan lsp{layer, layer};
        didx.query(q, [&](const TautItem& o) {
            if (!free || o.net == net) return;
            if (!spans_overlap(lsp, o.copper_span) && !(o.via && o.drill > 0.0 && spans_overlap(lsp, o.drill_span)))
                return;
            check_shape(o.shape);
        });
        return free;
    };

    // Collect rule-inflated obstacle disks intruding into a turn polygon for Stage T2 tangent wrapping.
    struct InflatedDisk {
        Vec2 center;
        double radius;
    };
    auto collect_intruding_disks = [&](int net, int layer, double hw, const std::vector<Vec2>& arc_pts,
                                       std::vector<InflatedDisk>& out_disks) {
        out_disks.clear();
        if (arc_pts.size() < 3) return;
        const Vec2 a = arc_pts.front();
        const Vec2 c = arc_pts.back();
        Box bb;
        std::vector<exact::Point> arc_poly;
        arc_poly.reserve(arc_pts.size());
        for (const Vec2& p : arc_pts) {
            bb.add(p);
            const exact::Point ep = taut_to_exact(p, exact_scale);
            if (arc_poly.empty() || arc_poly.back() != ep) arc_poly.push_back(ep);
        }
        const Box q = bb.inflated(reach);
        const double net_c = detail::net_clearance(b, net, opt);
        const double net_rc = detail::routed_clearance(b, net, opt);

        auto add_disk = [&](Vec2 ctr, double r_eff) {
            if (norm(ctr - a) <= r_eff + 1e-3 || norm(ctr - c) <= r_eff + 1e-3) return;
            const double d_chord = dist_point_segment(ctr, a, c);
            if (d_chord >= r_eff && !taut_point_in_exact_poly(taut_to_exact(ctr, exact_scale), arc_poly)) return;
            out_disks.push_back({ctr, r_eff});
        };

        auto emit_shape_disks = [&](const Shape& sh, double need_gap, double drill_r_req) {
            const double base_r = hw + need_gap + q_pad;
            switch (sh.kind) {
                case Shape::Kind::Circle:
                    add_disk(sh.a, std::max(sh.r + base_r, drill_r_req));
                    break;
                case Shape::Kind::Capsule:
                    add_disk(sh.a, sh.r + base_r);
                    add_disk(sh.b, sh.r + base_r);
                    break;
                case Shape::Kind::Polygon:
                    for (const Vec2& vp : sh.pts) add_disk(vp, base_r);
                    for (const Shape& hole : sh.holes)
                        for (const Vec2& vp : hole.pts) add_disk(vp, base_r);
                    break;
            }
        };

        const Shape chord_probe = Shape::capsule(a, c, hw);
        sidx.query(q, [&](int si) {
            const StaticItem& s = statics[static_cast<std::size_t>(si)];
            if (s.layer >= 0 && s.layer != layer) return;
            if (s.kind == StaticItem::Kind::ViaKeepout) return;
            double need = net_c;
            double drill_req = 0.0;
            switch (s.kind) {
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
                    need = std::max(net_c, s.clearance);
                    if (pol_on) {
                        const DruItemType tb = detail::static_item_dru_type(
                            s.kind, s.multilayer, s.is_fixed_via, s.drill, s.pad_hole);
                        need = pol.effective_pair_clearance_span(net, s.net, layer, layer, chord_probe, s.shape, need,
                                                                 opt.clearance_margin_um, DruItemType::Track, tb);
                    }
                    if (s.drill > 0.0) {
                        const double eff_hc = pol_on
                                                  ? pol.dru_hole_clearance(s.net, layer, s.shape.a,
                                                                           std::max(opt.hole_clearance_um, s.pad_floor),
                                                                           opt.clearance_margin_um)
                                                  : std::max(opt.hole_clearance_um, s.pad_floor);
                        drill_req = s.drill * 0.5 + eff_hc + hw + q_pad;
                    }
                    break;
                case StaticItem::Kind::ViaKeepout:
                    return;
            }
            emit_shape_disks(s.shape, need, drill_req);
        });

        const LayerSpan lsp{layer, layer};
        didx.query(q, [&](const TautItem& o) {
            if (o.net == net) return;
            const bool copper_hit = spans_overlap(lsp, o.copper_span);
            const bool drill_hit = o.via && o.drill > 0.0 && spans_overlap(lsp, o.drill_span);
            if (!copper_hit && !drill_hit) return;
            double need = std::max(net_rc, detail::routed_clearance(b, o.net, opt));
            if (pol_on) {
                const DruItemType tb = o.via ? DruItemType::Via : DruItemType::Track;
                need = pol.effective_pair_clearance_span(net, o.net, layer, layer, chord_probe, o.shape, need, rm,
                                                         DruItemType::Track, tb);
            }
            double drill_req = 0.0;
            if (drill_hit) {
                const double hc = pol_on ? pol.dru_hole_clearance(o.net, layer, o.shape.a, opt.hole_clearance_um, rm)
                                         : opt.hole_clearance_um;
                drill_req = o.drill * 0.5 + hc + hw + q_pad;
            }
            emit_shape_disks(o.shape, copper_hit ? need : 0.0, drill_req);
        });
    };

    // Count eligible nets once.
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        if (result.nets[ni].wires.empty()) continue;
        if (skip_net[ni]) {
            ++stats.nets_skipped_protected;
        } else {
            ++stats.nets_considered;
        }
    }

    auto touches_any = [&](const std::vector<Shape>& segs, const LayerShape& cs, bool replacement) -> bool {
        // DSN polygons can extend beyond a rounded pad. Do not trade a real contact
        // for an overlap that exists only on the exported corner (glasgow_revC).
        const double inset = replacement && cs.shape.kind == Shape::Kind::Polygon
                                 ? opt.clearance_margin_um : 0.0;
        for (const auto& s : segs) {
            const double reach = std::max(0.0, s.r - inset) + (replacement ? 0.0 : kZeroGap);
            if (dist_segment_shape(s.a, s.b, cs.shape) <= reach) return true;
        }
        return false;
    };

    // Check that candidate segments on wire `wi` do not cross non-adjacent segments of the same wire.
    auto self_crossing_free = [&](const std::vector<Vec2>& full_pts, std::size_t rep_from, std::size_t rep_to,
                                  const std::vector<Vec2>& repl) -> bool {
        if (repl.size() < 2) return true;
        // Check repl internal segments against each other (non-adjacent).
        for (std::size_t a = 0; a + 1 < repl.size(); ++a) {
            const exact::Point p0 = taut_to_exact(repl[a], exact_scale);
            const exact::Point p1 = taut_to_exact(repl[a + 1], exact_scale);
            for (std::size_t c = a + 2; c + 1 < repl.size(); ++c) {
                const exact::Crossing cr =
                    exact::crossing(p0, p1, taut_to_exact(repl[c], exact_scale), taut_to_exact(repl[c + 1], exact_scale));
                if (cr != exact::Crossing::Apart) return false;
            }
        }
        // Check repl segments against remaining segments of full_pts outside [rep_from, rep_to].
        for (std::size_t a = 0; a + 1 < repl.size(); ++a) {
            const exact::Point p0 = taut_to_exact(repl[a], exact_scale);
            const exact::Point p1 = taut_to_exact(repl[a + 1], exact_scale);
            for (std::size_t k = 0; k + 1 < full_pts.size(); ++k) {
                if (k >= rep_from && k < rep_to) continue;
                const bool share_start = (a == 0 && k + 1 == rep_from);
                const bool share_end = (a + 2 == repl.size() && k == rep_to);
                const exact::Crossing cr = exact::crossing(p0, p1, taut_to_exact(full_pts[k], exact_scale),
                                                           taut_to_exact(full_pts[k + 1], exact_scale));
                if (share_start || share_end) {
                    if (cr == exact::Crossing::Cross || cr == exact::Crossing::Overlap) return false;
                } else {
                    if (cr != exact::Crossing::Apart) return false;
                }
            }
        }
        return true;
    };

    std::vector<uint8_t> net_was_shortened(n_nets, 0);
    constexpr int kMaxOuterPasses = 4;

    for (int outer = 0; outer < kMaxOuterPasses; ++outer) {
        double pass_saved_um = 0.0;
        std::vector<std::pair<std::size_t, NetRoute>> pass_backups;
        std::vector<int> pass_wires_shortened(n_nets, 0);

        for (std::size_t ni = 0; ni < n_nets; ++ni) {
            if (skip_net[ni]) continue;
            NetRoute& nr = result.nets[ni];
            if (nr.wires.empty()) continue;

            const int net = static_cast<int>(ni);
            const std::string& net_name = b.nets[ni].name;
            const NetRoute saved_net = nr;
            double net_len_before = 0.0;
            for (const auto& w : nr.wires) net_len_before += taut_total_len(w.pts);

            // Build required same-net contacts (pads, fixed copper, vias) for net `ni`.
            std::vector<LayerShape> own_contacts;
            for (int pi : b.nets[ni].pads)
                for (const auto& cs : b.pads[static_cast<std::size_t>(pi)].copper) own_contacts.push_back(cs);
            for (const auto& fs : own_fixed[ni]) own_contacts.push_back(fs);
            std::set<TautPtKey> via_pts;
            for (const auto& v : nr.vias) {
                via_pts.insert(taut_pt_key(v.pos));
                const bool known = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size();
                const double rad = known ? b.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5 : 0.0;
                own_contacts.push_back({-1, Shape::circle(v.pos, rad)});
            }

            // Stage 0 (first pass only): merge degree-2 same-layer same-width wire splices at non-protected junctions.
            if (outer == 0) taut_merge_degree2_wires(nr, intent, net);

            int wires_changed_this_net = 0;

            auto contacts_preserved = [&](int layer, double hw, const std::vector<Vec2>& old_sub,
                                          const std::vector<Vec2>& new_sub) -> bool {
                std::vector<Shape> old_segs, new_segs;
                old_segs.reserve(old_sub.size());
                new_segs.reserve(new_sub.size());
                for (std::size_t k = 0; k + 1 < old_sub.size(); ++k)
                    old_segs.push_back(Shape::capsule(old_sub[k], old_sub[k + 1], hw));
                for (std::size_t k = 0; k + 1 < new_sub.size(); ++k)
                    new_segs.push_back(Shape::capsule(new_sub[k], new_sub[k + 1], hw));
                for (const LayerShape& cs : own_contacts) {
                    if (cs.layer != -1 && cs.layer != layer) continue;
                    if (touches_any(old_segs, cs, false) && !touches_any(new_segs, cs, true)) return false;
                }
                return true;
            };

            auto build_anchors = [&](std::size_t wi) -> std::vector<char> {
                const RoutedWire& w = nr.wires[wi];
                const std::size_t m = w.pts.size();
                std::vector<char> anchor(m, 0);
                if (m == 0) return anchor;
                anchor[0] = anchor[m - 1] = 1;
                std::set<TautPtKey> other_pts;
                std::vector<std::pair<Vec2, double>> other_ends;
                for (std::size_t o = 0; o < nr.wires.size(); ++o) {
                    if (o == wi || nr.wires[o].layer != w.layer || nr.wires[o].pts.size() < 2) continue;
                    other_ends.emplace_back(nr.wires[o].pts.front(), nr.wires[o].width * 0.5);
                    other_ends.emplace_back(nr.wires[o].pts.back(), nr.wires[o].width * 0.5);
                    for (const Vec2& pt : nr.wires[o].pts) other_pts.insert(taut_pt_key(pt));
                }
                for (std::size_t k = 1; k + 1 < m; ++k) {
                    const TautPtKey pk = taut_pt_key(w.pts[k]);
                    if (via_pts.count(pk) != 0 || other_pts.count(pk) != 0 ||
                        taut_protected_point(intent, net, w.layer, w.pts[k])) {
                        anchor[k] = 1;
                    }
                }
                // Protect segments touching protected intent or mid-segment T-junctions from other wires.
                const double hw = w.width * 0.5;
                for (std::size_t k = 0; k + 1 < m; ++k) {
                    if (taut_protected_segment(intent, net, w.layer, w.pts[k], w.pts[k + 1])) {
                        anchor[k] = 1;
                        anchor[k + 1] = 1;
                        continue;
                    }
                    const Shape seg = Shape::capsule(w.pts[k], w.pts[k + 1], hw);
                    for (const auto& [ep, ehw] : other_ends) {
                        if (dist_point_shape(ep, seg) <= ehw + kZeroGap) {
                            anchor[k] = 1;
                            anchor[k + 1] = 1;
                            break;
                        }
                    }
                }
                return anchor;
            };

            // Stage T1 + T2 per wire.
            std::vector<InflatedDisk> disks;
            for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
                RoutedWire& w = nr.wires[wi];
                if (w.pts.size() < 3) continue;
                bool wire_modified = false;
                const double hw = w.width * 0.5;

                // Stage T1: Free-angle visibility shortcut DP between fixed anchors.
                {
                    const std::vector<char> anchor = build_anchors(wi);
                    const std::size_t m = w.pts.size();
                    std::vector<Vec2> next_pts;
                    next_pts.reserve(m);
                    next_pts.push_back(w.pts[0]);
                    std::size_t run_start = 0;
                    while (run_start + 1 < m) {
                        std::size_t run_end = run_start + 1;
                        while (run_end + 1 < m && !anchor[run_end]) ++run_end;
                        const std::size_t sub_n = run_end - run_start + 1;
                        if (sub_n < 3) {
                            next_pts.push_back(w.pts[run_end]);
                            run_start = run_end;
                            continue;
                        }
                        // Exact shortest-path DP on the visibility graph of sub-chain [run_start .. run_end].
                        std::vector<double> dp(sub_n, 1e300);
                        std::vector<int> dp_hops(sub_n, 1'000'000);
                        std::vector<std::size_t> prev(sub_n, 0);
                        dp[0] = 0.0;
                        dp_hops[0] = 0;
                        constexpr std::size_t kWindow = 64;
                        for (std::size_t u = 0; u + 1 < sub_n; ++u) {
                            // Step u -> u + 1 is always available.
                            const double step_len = norm(w.pts[run_start + u + 1] - w.pts[run_start + u]);
                            if (dp[u] + step_len < dp[u + 1] - 1e-6 ||
                                (std::abs(dp[u] + step_len - dp[u + 1]) <= 1e-6 && dp_hops[u] + 1 < dp_hops[u + 1])) {
                                dp[u + 1] = dp[u] + step_len;
                                dp_hops[u + 1] = dp_hops[u] + 1;
                                prev[u + 1] = u;
                            }
                            const Vec2 pu = (u == 0) ? w.pts[run_start] : taut_quantize(w.pts[run_start + u], upu);
                            const std::size_t v_max = std::min(sub_n - 1, u + kWindow);
                            auto try_chord = [&](std::size_t v) {
                                const Vec2 pv = (v == sub_n - 1) ? w.pts[run_end] : taut_quantize(w.pts[run_start + v], upu);
                                const double chord_len = norm(pv - pu);
                                const double cand_cost = dp[u] + chord_len;
                                const int cand_hops = dp_hops[u] + 1;
                                if (!(cand_cost < dp[v] - 1e-4 ||
                                      (cand_cost <= dp[v] + 1e-4 && cand_hops < dp_hops[v])))
                                    return;
                                const double old_sub_len = taut_poly_len(w.pts, run_start + u, run_start + v);
                                if (chord_len > old_sub_len + 1e-4) return;
                                if (!segment_clear(net, w.layer, pu, pv, w.width)) return;
                                std::vector<Vec2> old_sub(w.pts.begin() + static_cast<std::ptrdiff_t>(run_start + u),
                                                          w.pts.begin() + static_cast<std::ptrdiff_t>(run_start + v + 1));
                                const std::vector<Vec2> new_sub{pu, pv};
                                if (!swept_corridor_free(net, w.layer, old_sub, new_sub)) return;
                                if (!contacts_preserved(w.layer, hw, old_sub, new_sub)) return;
                                if (!self_crossing_free(w.pts, run_start + u, run_start + v, new_sub)) return;
                                dp[v] = cand_cost;
                                dp_hops[v] = cand_hops;
                                prev[v] = u;
                            };
                            for (std::size_t v = u + 2; v <= v_max; ++v) try_chord(v);
                            if (u == 0 && sub_n - 1 > v_max) try_chord(sub_n - 1);
                        }
                        // Reconstruct shortest path for this sub-chain.
                        std::vector<std::size_t> chain;
                        for (std::size_t cur = sub_n - 1; cur > 0; cur = prev[cur]) chain.push_back(cur);
                        std::reverse(chain.begin(), chain.end());
                        if (chain.size() + 1 < sub_n) {
                            wire_modified = true;
                            for (std::size_t idx_c : chain) {
                                const Vec2 qpt = (idx_c == sub_n - 1) ? w.pts[run_end]
                                                                      : taut_quantize(w.pts[run_start + idx_c], upu);
                                next_pts.push_back(qpt);
                            }
                        } else {
                            for (std::size_t k = run_start + 1; k <= run_end; ++k) next_pts.push_back(w.pts[k]);
                        }
                        run_start = run_end;
                    }
                    if (next_pts.size() != w.pts.size()) {
                        w.pts = std::move(next_pts);
                        reindex_net(ni);
                    }
                }

                // Stage T2: Elastic-string obstacle-tangent wrap + inward bisection pull + leg slides.
                for (int t2_iter = 0; t2_iter < 2; ++t2_iter) {
                    bool t2_moved = false;
                    const std::vector<char> anchor = build_anchors(wi);
                    std::size_t i = 0;
                    while (i + 2 < w.pts.size()) {
                        if (anchor[i + 1]) {
                            ++i;
                            continue;
                        }
                        // First check 2-corner same-turn arc [i .. i+3] if interior vertices are free.
                        bool applied = false;
                        for (std::size_t span : {std::size_t{3}, std::size_t{2}}) {
                            if (i + span >= w.pts.size()) continue;
                            if (span == 3 && (anchor[i + 1] || anchor[i + 2])) continue;
                            const std::size_t j = i + span;
                            const Vec2 a = w.pts[i];
                            const Vec2 c = w.pts[j];
                            const Vec2 v_ac = c - a;
                            const double L_ac = norm(v_ac);
                            if (L_ac < 1.0) continue;
                            const exact::Point ea = taut_to_exact(a, exact_scale);
                            const exact::Point ec = taut_to_exact(c, exact_scale);
                            const int s_side = exact::orientation(ea, ec, taut_to_exact(w.pts[i + 1], exact_scale));
                            if (s_side == 0) continue;
                            if (span == 3) {
                                const exact::Point eb1 = taut_to_exact(w.pts[i + 1], exact_scale);
                                const exact::Point eb2 = taut_to_exact(w.pts[i + 2], exact_scale);
                                if (exact::orientation(ea, ec, eb2) != s_side) continue;
                                const int t1 = exact::orientation(ea, eb1, eb2);
                                const int t2 = exact::orientation(eb1, eb2, ec);
                                if (t1 == 0 || t1 != t2) continue;
                            }

                            const std::vector<Vec2> old_sub(w.pts.begin() + static_cast<std::ptrdiff_t>(i),
                                                            w.pts.begin() + static_cast<std::ptrdiff_t>(j + 1));
                            const double old_len = taut_total_len(old_sub);

                            std::vector<exact::Candidate> exact_cands;
                            std::vector<std::vector<Vec2>> cand_paths;
                            auto evaluate_candidate = [&](const std::vector<Vec2>& cand) {
                                if (cand.size() < 2) return;
                                const double clen = taut_total_len(cand);
                                if (clen >= old_len - 0.5) return;  // require at least 0.5 um real shortening
                                for (std::size_t k = 0; k + 1 < cand.size(); ++k) {
                                    if (norm(cand[k + 1] - cand[k]) <= 1e-3) return;
                                    if (!segment_clear(net, w.layer, cand[k], cand[k + 1], w.width)) return;
                                }
                                if (!swept_corridor_free(net, w.layer, old_sub, cand)) return;
                                if (!contacts_preserved(w.layer, hw, old_sub, cand)) return;
                                if (!self_crossing_free(w.pts, i, j, cand)) return;
                                exact::Candidate ecand;
                                ecand.net = net_name;
                                ecand.path.reserve(cand.size());
                                for (const Vec2& p : cand) ecand.path.push_back(taut_to_exact(p, exact_scale));
                                exact_cands.push_back(std::move(ecand));
                                cand_paths.push_back(cand);
                            };

                            // Candidate A: Circumscribed outer-tangent wrap around the most protruding obstacle disk.
                            collect_intruding_disks(net, w.layer, hw, old_sub, disks);
                            if (!disks.empty()) {
                                const Vec2 u_ac = v_ac * (1.0 / L_ac);
                                const Vec2 n_b = s_side > 0 ? Vec2{-u_ac.y, u_ac.x} : Vec2{u_ac.y, -u_ac.x};
                                int best_d = -1;
                                double best_h = -1e300;
                                for (std::size_t di = 0; di < disks.size(); ++di) {
                                    const double proj = dot(disks[di].center - a, u_ac);
                                    if (proj < -disks[di].radius || proj > L_ac + disks[di].radius) continue;
                                    const double h = dot(disks[di].center - a, n_b) + disks[di].radius;
                                    if (h > best_h + 1e-9 ||
                                        (std::abs(h - best_h) <= 1e-9 && best_d >= 0 &&
                                         std::tie(disks[di].center.x, disks[di].center.y, disks[di].radius) <
                                             std::tie(disks[static_cast<std::size_t>(best_d)].center.x,
                                                      disks[static_cast<std::size_t>(best_d)].center.y,
                                                      disks[static_cast<std::size_t>(best_d)].radius))) {
                                        best_h = h;
                                        best_d = static_cast<int>(di);
                                    }
                                }
                                if (best_d >= 0) {
                                    const Vec2 C = disks[static_cast<std::size_t>(best_d)].center;
                                    const double R = disks[static_cast<std::size_t>(best_d)].radius;
                                    const double da = norm(a - C);
                                    const double dc = norm(c - C);
                                    if (da > R + 1e-3 && dc > R + 1e-3) {
                                        const double alpha_a = std::acos(std::clamp(R / da, -1.0, 1.0));
                                        const double alpha_c = std::acos(std::clamp(R / dc, -1.0, 1.0));
                                        const Vec2 ua = (a - C) * (1.0 / da);
                                        const Vec2 uc = (c - C) * (1.0 / dc);
                                        const Vec2 ra = taut_rotate(ua, -static_cast<double>(s_side) * alpha_a);
                                        const Vec2 rc = taut_rotate(uc, +static_cast<double>(s_side) * alpha_c);
                                        const double cos_phi = std::clamp(dot(ra, rc), -1.0, 1.0);
                                        const double sin_phi = -static_cast<double>(s_side) * cross(ra, rc);
                                        if (sin_phi > 1e-5) {
                                            const double phi = std::atan2(sin_phi, cos_phi);
                                            std::vector<int> try_nv;
                                            if (phi <= 0.87) try_nv = {1};
                                            else if (phi <= 1.40) try_nv = {1, 2};
                                            else if (phi <= 1.92) try_nv = {2};
                                            else try_nv = {2, 3};
                                            for (int nv : try_nv) {
                                                const double step = phi / static_cast<double>(nv);
                                                const double half = step * 0.5;
                                                const double cos_half = std::cos(half);
                                                if (cos_half <= 0.2) continue;
                                                const double rv = R / cos_half;
                                                std::vector<Vec2> wrap;
                                                wrap.reserve(static_cast<std::size_t>(nv) + 2);
                                                wrap.push_back(a);
                                                for (int vi = 0; vi < nv; ++vi) {
                                                    const double ang = -static_cast<double>(s_side) *
                                                                       (static_cast<double>(vi) + 0.5) * step;
                                                    wrap.push_back(taut_quantize(C + taut_rotate(ra, ang) * rv, upu));
                                                }
                                                wrap.push_back(c);
                                                evaluate_candidate(wrap);
                                            }
                                        }
                                    }
                                }
                            }

                            // Candidate B (1-corner only): binary-search inward pull toward chord foot + leg slides.
                            if (span == 2) {
                                const Vec2 b_pt = w.pts[i + 1];
                                const double t_proj = std::clamp(dot(b_pt - a, v_ac) / (L_ac * L_ac), 0.0, 1.0);
                                const Vec2 foot = a + v_ac * t_proj;
                                auto bisect_vertex = [&](Vec2 target, double max_t) {
                                    double lo = 0.0, hi = max_t;
                                    Vec2 best_v = b_pt;
                                    bool found_v = false;
                                    for (int step = 0; step < 10; ++step) {
                                        const double mid = 0.5 * (lo + hi);
                                        const Vec2 cand_v = taut_quantize(b_pt + (target - b_pt) * mid, upu);
                                        if (norm(cand_v - a) <= 1e-3 || norm(c - cand_v) <= 1e-3) {
                                            hi = mid;
                                            continue;
                                        }
                                        const std::vector<Vec2> tri{a, cand_v, c};
                                        if (taut_total_len(tri) < old_len - 0.5 &&
                                            segment_clear(net, w.layer, a, cand_v, w.width) &&
                                            segment_clear(net, w.layer, cand_v, c, w.width) &&
                                            swept_corridor_free(net, w.layer, old_sub, tri) &&
                                            contacts_preserved(w.layer, hw, old_sub, tri) &&
                                            self_crossing_free(w.pts, i, j, tri)) {
                                            lo = mid;
                                            best_v = cand_v;
                                            found_v = true;
                                        } else {
                                            hi = mid;
                                        }
                                    }
                                    if (found_v) evaluate_candidate({a, best_v, c});
                                };
                                bisect_vertex(foot, 0.99);
                                bisect_vertex(a, 0.95);
                                bisect_vertex(c, 0.95);
                            }

                            if (!exact_cands.empty()) {
                                // Rank deterministically with Item 239's exact integer order_candidates().
                                std::vector<exact::Candidate> ordered = exact_cands;
                                exact::order_candidates(ordered);
                                const exact::Candidate& winner = ordered.front();
                                std::size_t win_idx = 0;
                                for (std::size_t ci = 0; ci < exact_cands.size(); ++ci) {
                                    if (exact_cands[ci] == winner) {
                                        win_idx = ci;
                                        break;
                                    }
                                }
                                const std::vector<Vec2>& chosen = cand_paths[win_idx];
                                std::vector<Vec2> updated;
                                updated.reserve(w.pts.size() - span + chosen.size() - 1);
                                updated.insert(updated.end(), w.pts.begin(), w.pts.begin() + static_cast<std::ptrdiff_t>(i));
                                updated.insert(updated.end(), chosen.begin(), chosen.end());
                                updated.insert(updated.end(), w.pts.begin() + static_cast<std::ptrdiff_t>(j + 1), w.pts.end());
                                w.pts = std::move(updated);
                                reindex_net(ni);
                                wire_modified = true;
                                t2_moved = true;
                                applied = true;
                                break;
                            }
                        }
                        if (applied) break;  // rebuild anchors after structural edit
                        ++i;
                    }
                    if (!t2_moved) break;
                }

                // Stage T1 cleanup pass after T2 if any vertex became redundant.
                if (wire_modified && w.pts.size() >= 3) {
                    const std::vector<char> anchor = build_anchors(wi);
                    const std::size_t m = w.pts.size();
                    std::vector<Vec2> cleaned{w.pts[0]};
                    std::size_t k = 0;
                    while (k + 1 < m) {
                        std::size_t best_j = k + 1;
                        if (k + 2 < m && !anchor[k + 1]) {
                            const Vec2 pk = w.pts[k];
                            for (std::size_t j = std::min(m - 1, k + 8); j >= k + 2; --j) {
                                bool inner_anchored = false;
                                for (std::size_t t = k + 1; t < j; ++t) {
                                    if (anchor[t]) {
                                        inner_anchored = true;
                                        break;
                                    }
                                }
                                if (inner_anchored) continue;
                                const Vec2 pj = w.pts[j];
                                const double old_l = taut_poly_len(w.pts, k, j);
                                const double new_l = norm(pj - pk);
                                if (new_l > old_l + 1e-4) continue;
                                if (!segment_clear(net, w.layer, pk, pj, w.width)) continue;
                                std::vector<Vec2> old_sub(w.pts.begin() + static_cast<std::ptrdiff_t>(k),
                                                          w.pts.begin() + static_cast<std::ptrdiff_t>(j + 1));
                                const std::vector<Vec2> new_sub{pk, pj};
                                if (!swept_corridor_free(net, w.layer, old_sub, new_sub)) continue;
                                if (!contacts_preserved(w.layer, hw, old_sub, new_sub)) continue;
                                if (!self_crossing_free(w.pts, k, j, new_sub)) continue;
                                best_j = j;
                                break;
                            }
                        }
                        cleaned.push_back(w.pts[best_j]);
                        k = best_j;
                    }
                    if (cleaned.size() < w.pts.size()) {
                        w.pts = std::move(cleaned);
                        reindex_net(ni);
                    }
                }

                if (wire_modified) ++wires_changed_this_net;
            }

            // Stage T3: Free-angle degree-3 T-junction relaxation (Fermat-Torricelli / projection).
            for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
                RoutedWire& w = nr.wires[wi];
                if (w.pts.size() < 3) continue;
                std::map<TautPtKey, std::vector<std::size_t>> end_wires;
                std::set<TautPtKey> other_int;
                for (std::size_t o = 0; o < nr.wires.size(); ++o) {
                    if (o == wi || nr.wires[o].layer != w.layer || nr.wires[o].pts.size() < 2) continue;
                    end_wires[taut_pt_key(nr.wires[o].pts.front())].push_back(o);
                    end_wires[taut_pt_key(nr.wires[o].pts.back())].push_back(o);
                    for (std::size_t k = 1; k + 1 < nr.wires[o].pts.size(); ++k)
                        other_int.insert(taut_pt_key(nr.wires[o].pts[k]));
                }
                const double hw = w.width * 0.5;
                for (std::size_t k = 1; k + 1 < w.pts.size(); ++k) {
                    const Vec2 J = w.pts[k];
                    const TautPtKey jk = taut_pt_key(J);
                    if (via_pts.count(jk) != 0 || other_int.count(jk) != 0) continue;
                    if (taut_protected_point(intent, net, w.layer, J)) continue;
                    const auto it_e = end_wires.find(jk);
                    if (it_e == end_wires.end() || it_e->second.size() != 1) continue;
                    const std::size_t wj = it_e->second[0];
                    RoutedWire& br = nr.wires[wj];
                    if (br.pts.size() < 2) continue;
                    const bool br_front = taut_pt_key(br.pts.front()) == jk;
                    const bool br_back = taut_pt_key(br.pts.back()) == jk;
                    if (br_front == br_back) continue;
                    const Vec2 a = w.pts[k - 1];
                    const Vec2 c = w.pts[k + 1];
                    const Vec2 B = br_front ? br.pts[1] : br.pts[br.pts.size() - 2];
                    if (taut_protected_segment(intent, net, w.layer, a, J) ||
                        taut_protected_segment(intent, net, w.layer, J, c) ||
                        taut_protected_segment(intent, net, w.layer, J, B))
                        continue;

                    const double bhw = br.width * 0.5;
                    const double old_3len = norm(J - a) + norm(c - J) + norm(B - J);
                    std::vector<Vec2> targets;
                    if (const auto fp = fermat_point(a, c, B); fp.has_value()) targets.push_back(*fp);
                    const Vec2 v_ac = c - a;
                    const double l2_ac = dot(v_ac, v_ac);
                    if (l2_ac > 1.0) {
                        const double tp = std::clamp(dot(B - a, v_ac) / l2_ac, 0.0, 1.0);
                        targets.push_back(a + v_ac * tp);
                    }
                    Vec2 best_j = J;
                    double best_len = old_3len - 0.5;
                    const std::vector<Shape> old_segs{Shape::capsule(a, J, hw), Shape::capsule(J, c, hw),
                                                      Shape::capsule(J, B, bhw)};
                    for (const Vec2& tgt : targets) {
                        for (double frac : {1.0, 0.5, 0.25}) {
                            const Vec2 cand = taut_quantize(J + (tgt - J) * frac, upu);
                            const double clen = norm(cand - a) + norm(c - cand) + norm(B - cand);
                            if (clen >= best_len) continue;
                            if (norm(cand - a) <= 1e-3 || norm(c - cand) <= 1e-3 || norm(B - cand) <= 1e-3) continue;
                            if (!segment_clear(net, w.layer, a, cand, w.width) ||
                                !segment_clear(net, w.layer, cand, c, w.width) ||
                                !segment_clear(net, w.layer, cand, B, br.width))
                                continue;
                            if (!swept_corridor_free(net, w.layer, {a, J, c}, {a, cand, c})) continue;
                            if (!swept_corridor_free(net, w.layer, {a, J, B}, {a, cand, B})) continue;
                            if (!swept_corridor_free(net, w.layer, {c, J, B}, {c, cand, B})) continue;
                            const std::vector<Shape> new_segs{Shape::capsule(a, cand, hw), Shape::capsule(cand, c, hw),
                                                              Shape::capsule(cand, B, bhw)};
                            bool contacts_ok = true;
                            for (const LayerShape& cs : own_contacts) {
                                if (cs.layer != -1 && cs.layer != w.layer) continue;
                                if (touches_any(old_segs, cs, false) && !touches_any(new_segs, cs, true)) {
                                    contacts_ok = false;
                                    break;
                                }
                            }
                            if (!contacts_ok) continue;
                            if (!self_crossing_free(w.pts, k - 1, k + 1, {a, cand, c})) continue;
                            best_len = clen;
                            best_j = cand;
                        }
                    }
                    if (best_len < old_3len - 0.5) {
                        w.pts[k] = best_j;
                        if (br_front) br.pts.front() = best_j;
                        else br.pts.back() = best_j;
                        reindex_net(ni);
                        ++wires_changed_this_net;
                    }
                }
            }

            if (net_routes_exact_equal(nr, saved_net)) continue;

            double net_len_after = 0.0;
            for (const auto& w : nr.wires) net_len_after += taut_total_len(w.pts);
            if (net_len_after >= net_len_before - 1e-3) {
                nr = saved_net;
                reindex_net(ni);
                continue;
            }

            // Connectivity gate: verify physical pad & plane connectivity for net `ni`.
            RouteResult before_one;
            before_one.nets.resize(result.nets.size());
            before_one.nets[ni] = saved_net;
            if (!route_tidy_connectivity_preserved(b, before_one, result, net)) {
                nr = saved_net;
                reindex_net(ni);
                ++stats.nets_rejected_connectivity;
                continue;
            }

            // Custom verifier override (used by rollback unit tests): verify immediately per net.
            if (verifier_override) {
                if (!verifier_override(board, result, router_opt).empty()) {
                    nr = saved_net;
                    reindex_net(ni);
                    ++stats.nets_rejected_verifier;
                    continue;
                }
            }

            pass_saved_um += (net_len_before - net_len_after);
            pass_backups.emplace_back(ni, saved_net);
            pass_wires_shortened[ni] = std::max(1, wires_changed_this_net);
        }

        if (pass_backups.empty()) break;

        // Whole-board exact verifier gate after each pass: roll back any violating net byte for byte.
        if (!verifier_override) {
            for (;;) {
                const std::vector<Violation> viols = verify_routes(b, result, router_opt);
                if (viols.empty()) break;
                std::set<std::size_t> bad_nets;
                for (const Violation& v : viols) {
                    if (v.net_a >= 0 && static_cast<std::size_t>(v.net_a) < n_nets)
                        bad_nets.insert(static_cast<std::size_t>(v.net_a));
                    if (v.net_b >= 0 && static_cast<std::size_t>(v.net_b) < n_nets)
                        bad_nets.insert(static_cast<std::size_t>(v.net_b));
                }
                bool reverted_any = false;
                for (auto it = pass_backups.begin(); it != pass_backups.end();) {
                    if (bad_nets.count(it->first) != 0) {
                        result.nets[it->first] = std::move(it->second);
                        reindex_net(it->first);
                        pass_wires_shortened[it->first] = 0;
                        ++stats.nets_rejected_verifier;
                        it = pass_backups.erase(it);
                        reverted_any = true;
                    } else {
                        ++it;
                    }
                }
                if (!reverted_any) {
                    // Fallback: revert every net modified in this pass to guarantee zero violations.
                    for (auto& [ni, saved_net] : pass_backups) {
                        result.nets[ni] = std::move(saved_net);
                        reindex_net(ni);
                        pass_wires_shortened[ni] = 0;
                        ++stats.nets_rejected_verifier;
                    }
                    pass_backups.clear();
                    break;
                }
            }
        }

        for (const auto& [ni, _] : pass_backups) {
            net_was_shortened[ni] = 1;
            stats.wires_shortened += pass_wires_shortened[ni];
        }
        if (pass_saved_um < 1.0) break;
    }

    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        if (net_was_shortened[ni]) ++stats.nets_shortened;
    }
    measure_totals(stats.length_after_um, stats.segments_after, stats.bends_after, stats.vias_after);
    return stats;
}

// Both reports use three decimal places. A sub-nanometre reduction can print as -0.000.
static double report_value(double value) {
    return std::abs(value) < 0.0005 ? 0.0 : value;
}

std::string taut_corridor_report_json(const TautCorridorStats& s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3);
    const double delta_um = s.length_after_um - s.length_before_um;
    const double pct = s.length_before_um > 0.0 ? (-100.0 * delta_um / s.length_before_um) : 0.0;
    o << "{\"nets_considered\": " << s.nets_considered
      << ", \"nets_skipped_protected\": " << s.nets_skipped_protected
      << ", \"nets_shortened\": " << s.nets_shortened
      << ", \"nets_rejected_verifier\": " << s.nets_rejected_verifier
      << ", \"nets_rejected_connectivity\": " << s.nets_rejected_connectivity
      << ", \"wires_shortened\": " << s.wires_shortened
      << ", \"length_before_um\": " << s.length_before_um
      << ", \"length_after_um\": " << s.length_after_um
      << ", \"length_delta_um\": " << report_value(delta_um)
      << ", \"length_reduction_pct\": " << report_value(pct)
      << ", \"segments_before\": " << s.segments_before
      << ", \"segments_after\": " << s.segments_after
      << ", \"bends_before\": " << s.bends_before
      << ", \"bends_after\": " << s.bends_after
      << ", \"vias_before\": " << s.vias_before
      << ", \"vias_after\": " << s.vias_after << "}";
    return o.str();
}

namespace {

struct FilletItem {
    int net = -1;
    LayerSpan copper_span{-1, -1};
    LayerSpan drill_span{-1, -1};
    Shape shape;
    KiCadArc arc;
    std::vector<Shape> qchords;
    Box bbox{};
    double drill = 0.0;
    bool via = false;
    bool is_arc = false;
    bool alive = true;
};

class FilletDynamicIndex {
public:
    FilletDynamicIndex(const Box& area, double bucket) : area_(area), bucket_(bucket) {
        bucket_ = detail::bucket_grid(area, bucket, nx_, ny_);
        cells_.resize(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_));
    }

    int add(FilletItem it) {
        const int id = static_cast<int>(items_.size());
        const Box bb = it.bbox;
        items_.push_back(std::move(it));
        seen_.push_back(0);
        visit_cells(bb, [&](std::vector<int>& cell) { cell.push_back(id); });
        return id;
    }

    void remove(int id) {
        if (id >= 0 && static_cast<std::size_t>(id) < items_.size()) {
            items_[static_cast<std::size_t>(id)].alive = false;
        }
    }

    template <class F>
    void query(const Box& q, F&& f) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit_cells(q, [&](const std::vector<int>& cell) {
            for (int id : cell) {
                const std::size_t uid = static_cast<std::size_t>(id);
                if (seen_[uid] == stamp_ || !items_[uid].alive) continue;
                seen_[uid] = stamp_;
                f(items_[uid]);
            }
        });
    }

private:
    template <class F>
    void visit_cells(const Box& b, F&& f) {
        const int x0 = cx(b.x0), x1 = cx(b.x1), y0 = cy(b.y0), y1 = cy(b.y1);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                f(cells_[static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(x)]);
            }
        }
    }

    int cx(double x) const { return std::clamp(detail::floor_to_cell((x - area_.x0) / bucket_), 0, nx_ - 1); }
    int cy(double y) const { return std::clamp(detail::floor_to_cell((y - area_.y0) / bucket_), 0, ny_ - 1); }

    Box area_;
    double bucket_;
    int nx_ = 1, ny_ = 1;
    std::vector<std::vector<int>> cells_;
    std::vector<FilletItem> items_;
    std::vector<uint32_t> seen_;
    uint32_t stamp_ = 0;
};

Vec2 round_nm_pt(Vec2 p) {
    return {static_cast<double>(taut_clamp_ll(p.x * 1000.0)) / 1000.0,
            static_cast<double>(taut_clamp_ll(p.y * 1000.0)) / 1000.0};
}

double quantize_um_scalar(double v, double upu) {
    if (upu <= 0.0 || !std::isfinite(v)) return v;
    return static_cast<double>(taut_clamp_ll(v * upu)) / upu;
}

Box arc_enclosing_bbox(const KiCadArc& ka) {
    Box bb;
    for (const auto& c : ka.chords(true)) {
        bb.add(Shape::capsule(c.start_um, c.end_um, c.width_um * 0.5).bbox());
    }
    return bb;
}

bool compute_arc_radius_sweep(const KiCadArc& ka, double& radius_out, double& sweep_out) {
    const Vec2 da = ka.mid_um - ka.start_um;
    const Vec2 db = ka.end_um - ka.start_um;
    const double det = 2.0 * cross(da, db);
    if (std::abs(det) <= 1e-12) return false;
    const Vec2 off{(dot(da, da) * db.y - dot(db, db) * da.y) / det,
                   (dot(db, db) * da.x - dot(da, da) * db.x) / det};
    const double rad = norm(off);
    const double sw = 2.0 * std::atan2(cross(da, db), dot(da, db - da));
    if (!std::isfinite(rad) || !std::isfinite(sw) || rad <= 0.0) return false;
    radius_out = rad;
    sweep_out = sw;
    return true;
}

// A signed radius selects the side of a directed tangent. The endpoints have radius zero.
struct TangentDisk {
    Vec2 center;
    double radius;
    double station;
};

struct TangentPath {
    std::vector<RoutedWire> wires;
    std::vector<RoutedArc> arcs;
};

std::optional<TangentPath> tangent_path(const RoutedWire& w, std::vector<TangentDisk> disks) {
    const Vec2 start = w.pts.front(), end = w.pts.back(), axis = end - start;
    if (disks.empty()) return std::nullopt;
    std::sort(disks.begin(), disks.end(), [](const TangentDisk& a, const TangentDisk& b) {
        return std::tie(a.station, a.center.x, a.center.y, a.radius) <
               std::tie(b.station, b.center.x, b.center.y, b.radius);
    });
    disks.push_back({end, 0.0, dot(axis, axis)});
    TangentPath path;
    TangentDisk prev{start, 0.0, 0.0};
    for (const auto& disk : disks) {
        // For unit left normal n the two points of contact differ by a vector perpendicular to n.
        const Vec2 delta = disk.center - prev.center;
        const double d2 = dot(delta, delta), dr = prev.radius - disk.radius;
        if (d2 <= dr * dr) return std::nullopt;
        const Vec2 normal = (delta * dr + Vec2{-delta.y, delta.x} * std::sqrt(d2 - dr * dr)) * (1.0 / d2);
        const Vec2 a = path.wires.empty() ? start : round_nm_pt(prev.center + normal * prev.radius);
        const Vec2 z = disk.radius == 0.0 ? end : round_nm_pt(disk.center + normal * disk.radius);
        if (dot(z - a, axis) <= 0.0) return std::nullopt;
        if (!path.wires.empty()) {
            const Vec2 t = path.wires.back().pts.back();
            const Vec2 u = t - prev.center, v = a - prev.center;
            // Reject a turn on the wrong side or a loop. The minor arc must advance along the axis.
            if (cross(u, v) * prev.radius >= 0.0 || dot(a - t, axis) <= 0.0) return std::nullopt;
            const Vec2 mid = round_nm_pt(prev.center + (u + v) * (std::abs(prev.radius) / norm(u + v)));
            // Nanometre rounding can flatten or reverse a very shallow turn.
            if (cross(mid - t, a - t) * std::copysign(1.0, prev.radius) >= -1e-9) return std::nullopt;
            path.arcs.push_back({w.layer, w.width, t, mid, a});
        }
        path.wires.push_back({w.layer, w.width, {a, z}});
        prev = disk;
    }
    return path;
}

}  // namespace

ArcFilletStats apply_arc_fillets(const Board& board,
                                 RouteResult& result,
                                 const RouterOptions& router_opt,
                                 const ProtectedIntent& user_intent,
                                 const KiCadPcb* pcb,
                                 const ArcFilletVerifierFn& verifier_override) {
    ArcFilletStats stats;
    const bool has_removals = !result.fixed_wire_removed.empty() || !result.fixed_via_removed.empty();
    const Board written_board = has_removals ? detail::board_as_written(board, result) : Board{};
    const Board& b = has_removals ? written_board : board;
    const std::size_t n_nets = std::min(b.nets.size(), result.nets.size());

    auto measure_length_vias = [&](double& len_um, int& vias) {
        len_um = 0.0;
        vias = 0;
        for (std::size_t ni = 0; ni < n_nets; ++ni) {
            const NetRoute& nr = result.nets[ni];
            vias += static_cast<int>(nr.vias.size());
            for (const auto& w : nr.wires) len_um += taut_total_len(w.pts);
            for (const auto& a : nr.arcs) {
                KiCadArc ka;
                ka.start_um = a.start;
                ka.mid_um = a.mid;
                ka.end_um = a.end;
                ka.width_um = a.width;
                len_um += ka.length_um();
            }
        }
    };
    measure_length_vias(stats.length_before_um, stats.vias_before);
    stats.length_after_um = stats.length_before_um;
    stats.vias_after = stats.vias_before;
    if (n_nets == 0) return stats;

    // Collect protected intent (matched lengths, differential pairs, locked/kept copper, teardrops, policy nets).
    const ProtectedIntent intent = collect_protected_intent(b, result, router_opt, user_intent, pcb);
    const RouterOptions opt = detail::with_margin(router_opt);
    const PolicyContext pol = PolicyContext::build(b, opt);
    const bool pol_on = pol.active;
    const double rm = detail::routed_margin(b, opt);
    const double upu = b.units_per_um();
    const double exact_scale = upu > 0.0 ? std::max(upu, 1000.0) : 1000.0;
    const int nl = static_cast<int>(b.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};

    std::vector<uint8_t> skip_net(n_nets, 0);
    std::map<std::string, std::size_t> name_to_idx;
    for (std::size_t ni = 0; ni < n_nets; ++ni) name_to_idx.emplace(b.nets[ni].name, ni);
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        const int net = static_cast<int>(ni);
        const std::string& nm = b.nets[ni].name;
        bool exempt = false;
        if (intent.tuned_nets.count(net) != 0 || intent.tuned_net_names.count(nm) != 0) exempt = true;
        if (intent.diff_pair_nets.count(net) != 0 || intent.diff_pair_net_names.count(nm) != 0) exempt = true;
        if (intent.locked_nets.count(net) != 0 || intent.locked_net_names.count(nm) != 0) exempt = true;
        if (pol_on && (pol.is_kelvin_net(net) || pol.is_sense_tap_net(net) || pol.net_has_quiet_rules(net) ||
                       pol.is_quiet_aggressor(net) || pol.net_has_soft_keep_away(net)))
            exempt = true;
        if (!exempt && intent.auto_detect_diff_pairs) {
            std::string mate;
            if (nm.ends_with("_P")) mate = nm.substr(0, nm.size() - 1) + "N";
            else if (nm.ends_with("_N")) mate = nm.substr(0, nm.size() - 1) + "P";
            else if (nm.ends_with('+')) mate = nm.substr(0, nm.size() - 1) + "-";
            else if (nm.ends_with('-')) mate = nm.substr(0, nm.size() - 1) + "+";
            if (!mate.empty() && name_to_idx.count(mate) != 0) exempt = true;
        }
        if (exempt) skip_net[ni] = 1;
    }

    // Build static obstacle index with claimable mask apertures closed.
    const std::vector<StaticItem> statics = detail::build_static_items(b, opt, true);
    const std::vector<detail::EdgePadOutlineWindow> edge_windows =
        opt.edge_pad_windows ? detail::edge_pad_outline_windows(b, opt.edge_clearance_um)
                             : std::vector<detail::EdgePadOutlineWindow>{};
    SpatialIndex sidx;
    Box area;
    {
        std::vector<Box> sboxes;
        sboxes.reserve(statics.size());
        for (const auto& s : statics) {
            sboxes.push_back(s.shape.bbox());
            area.add(sboxes.back());
        }
        sidx.build(sboxes, 2000.0);
    }
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        for (const auto& w : result.nets[ni].wires)
            for (const Vec2& p : w.pts) area.add(p);
        for (const auto& a : result.nets[ni].arcs) {
            area.add(a.start);
            area.add(a.mid);
            area.add(a.end);
        }
        for (const auto& v : result.nets[ni].vias) area.add(v.pos);
    }
    if (area.empty()) return stats;

    double max_c = opt.edge_clearance_um;
    for (const auto& s : statics) max_c = std::max(max_c, s.clearance);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
        max_c = std::max(max_c, detail::net_clearance(b, static_cast<int>(ni), opt));
    double max_drill = 0.0;
    for (const auto& vp : b.vias) max_drill = std::max(max_drill, vp.drill);
    max_c = std::max(max_c, opt.hole_clearance_um + max_drill * 0.5);
    if (pol_on) {
        max_c = std::max(max_c, std::max(pol.global_max_hard_ka, pol.global_max_dru_clearance) +
                                    opt.clearance_margin_um);
    }
    double max_w = b.default_width;
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        for (const auto& w : result.nets[ni].wires) max_w = std::max(max_w, w.width);
        for (const auto& a : result.nets[ni].arcs) max_w = std::max(max_w, a.width);
    }
    const double reach = max_c + max_w + max_drill + 2.0;

    auto build_qchords = [&](const KiCadArc& ka) -> std::vector<Shape> {
        const auto chords = ka.chords(false);
        const double eff_w = std::max(ka.width_um, quantize_um_scalar(ka.width_um, upu));
        const double hw = eff_w * 0.5;
        std::vector<Shape> out;
        out.reserve(chords.size());
        for (const auto& c : chords) {
            out.push_back(Shape::capsule(taut_quantize(c.start_um, upu), taut_quantize(c.end_um, upu), hw));
        }
        return out;
    };

    FilletDynamicIndex didx(area.inflated(reach), 2000.0);
    std::vector<std::vector<int>> net_dids(n_nets);
    auto index_net = [&](std::size_t ni) {
        const int net = static_cast<int>(ni);
        const NetRoute& nr = result.nets[ni];
        for (const auto& w : nr.wires) {
            const LayerSpan wsp{w.layer, w.layer};
            const double hw = w.width * 0.5;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                FilletItem it;
                it.net = net;
                it.copper_span = wsp;
                it.drill_span = wsp;
                it.shape = Shape::capsule(w.pts[k], w.pts[k + 1], hw);
                it.bbox = it.shape.bbox();
                net_dids[ni].push_back(didx.add(std::move(it)));
            }
        }
        for (const auto& a : nr.arcs) {
            const LayerSpan asp{a.layer, a.layer};
            FilletItem it;
            it.net = net;
            it.copper_span = asp;
            it.drill_span = asp;
            it.is_arc = true;
            it.arc.start_um = a.start;
            it.arc.mid_um = a.mid;
            it.arc.end_um = a.end;
            it.arc.width_um = a.width;
            it.qchords = build_qchords(it.arc);
            it.bbox = arc_enclosing_bbox(it.arc);
            for (const auto& qc : it.qchords) it.bbox.add(qc.bbox());
            net_dids[ni].push_back(didx.add(std::move(it)));
        }
        for (const auto& v : nr.vias) {
            const bool known = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size();
            const double rad = known ? b.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5 : 0.0;
            const double drill = known ? b.vias[static_cast<std::size_t>(v.padstack)].drill : 0.0;
            LayerSpan csp = all_layers;
            LayerSpan dsp = all_layers;
            if (known) {
                const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
                const LayerSpan eff = effective_via_span(vp, nl);
                const LayerSpan raw = resolve_via_span(vp, nl);
                if (eff.valid(nl)) csp = eff;
                if (raw.valid(nl)) dsp = raw;
            }
            FilletItem it;
            it.net = net;
            it.copper_span = csp;
            it.drill_span = dsp;
            it.shape = Shape::circle(v.pos, rad);
            it.bbox = it.shape.bbox();
            it.drill = drill;
            it.via = true;
            net_dids[ni].push_back(didx.add(std::move(it)));
        }
    };
    auto reindex_net = [&](std::size_t ni) {
        for (int id : net_dids[ni]) didx.remove(id);
        net_dids[ni].clear();
        index_net(ni);
    };
    for (std::size_t ni = 0; ni < n_nets; ++ni) index_net(ni);

    std::vector<std::vector<LayerShape>> own_fixed(n_nets);
    for (const auto& fw : b.fixed_wires) {
        if (fw.net >= 0 && static_cast<std::size_t>(fw.net) < n_nets) {
            const double hw = fw.width * 0.5;
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                own_fixed[static_cast<std::size_t>(fw.net)].push_back(
                    {fw.layer, Shape::capsule(fw.pts[k], fw.pts[k + 1], hw)});
            }
        }
    }
    for (const auto& fv : b.fixed_vias) {
        if (fv.net < 0 || static_cast<std::size_t>(fv.net) >= n_nets) continue;
        const bool known = fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < b.vias.size();
        const double rad = known ? b.vias[static_cast<std::size_t>(fv.padstack)].diameter * 0.5 : 0.0;
        own_fixed[static_cast<std::size_t>(fv.net)].push_back({-1, Shape::circle(fv.pos, rad)});
    }

    struct ArcStaticGeom {
        const KiCadArc& ka;
        const std::vector<KiCadSegment>& enclosed;
    };

    // Shared static-item clearance check for either a straight segment or an exact circular arc.
    auto check_static_item = [&](int net, int layer, double c, const StaticItem& s, const auto& geom) -> bool {
        constexpr bool is_seg = std::is_same_v<std::decay_t<decltype(geom)>, Shape>;
        if (s.layer >= 0 && s.layer != layer) return true;
        double need = c;
        switch (s.kind) {
            case StaticItem::Kind::ViaKeepout:
                return true;
            case StaticItem::Kind::Edge:
                if (!edge_windows.empty() && !s.is_cutout) {
                    if constexpr (is_seg) {
                        if (detail::edge_window_exempts(edge_windows, net, layer, false, geom, s.shape.a, s.shape.b,
                                                        opt.edge_clearance_um))
                            return true;
                    } else {
                        bool all_exempt = true;
                        for (const auto& ec : geom.enclosed) {
                            const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                            if (!detail::edge_window_exempts(edge_windows, net, layer, false, ecs, s.shape.a, s.shape.b,
                                                             opt.edge_clearance_um)) {
                                all_exempt = false;
                                break;
                            }
                        }
                        if (all_exempt) return true;
                    }
                }
                need = opt.edge_clearance_um;
                break;
            case StaticItem::Kind::Keepout:
            case StaticItem::Kind::WireKeepout:
                if (s.rule_area) need = s.clearance;
                break;
            case StaticItem::Kind::MaskKeepout:
                if (s.net == net && net >= 0) return true;
                need = s.clearance;
                break;
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper:
                if (s.net == net && net >= 0) return true;
                need = std::max(c, s.clearance);
                if (pol_on) {
                    if constexpr (is_seg) {
                        need = pol.effective_pair_clearance_span(net, s.net, layer, layer, geom, s.shape, need,
                                                                 opt.clearance_margin_um);
                    } else {
                        for (const auto& ec : geom.enclosed) {
                            const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                            need = std::max(need, pol.effective_pair_clearance_span(net, s.net, layer, layer, ecs,
                                                                                    s.shape, need, opt.clearance_margin_um));
                        }
                    }
                }
                if (s.drill > 0.0) {
                    const double base_hc = std::max(opt.hole_clearance_um, s.pad_floor);
                    const double eff_hc =
                        pol_on ? pol.dru_hole_clearance(s.net, layer, s.shape.a, base_hc, opt.clearance_margin_um)
                               : base_hc;
                    double hole_d = 0.0;
                    if constexpr (is_seg) {
                        hole_d = dist_point_shape(s.shape.a, geom);
                    } else {
                        hole_d = geom.ka.distance_um(s.shape.a) - geom.ka.width_um * 0.5;
                    }
                    if (hole_d < s.drill * 0.5 + eff_hc) return false;
                }
                break;
        }
        double d = 0.0;
        if constexpr (is_seg) {
            d = dist_shape_shape(geom, s.shape);
        } else {
            d = std::max(0.0, geom.ka.distance_to_shape_um(s.shape) - geom.ka.width_um * 0.5);
        }
        return d >= need && d > kZeroGap;
    };

    // Exact clearance test for one straight segment against statics and dynamic copper (including arcs).
    auto seg_clear = [&](int net, int layer, Vec2 a, Vec2 b_pt, double width) -> bool {
        if (norm(b_pt - a) <= 1e-6) return true;
        const Shape seg = Shape::capsule(a, b_pt, width * 0.5);
        if (!b.boundaries.empty()) {
            if ((!b.inside_outline(a) || !b.inside_outline(b_pt)) &&
                (edge_windows.empty() || !detail::shape_outline_ok_with_windows(b, edge_windows, net, layer, false, seg)))
                return false;
        }
        if (pol_on) {
            if (!pol.is_layer_allowed(net, layer)) return false;
            if (pol.dru_active && !pol.check_dru_segment(net, layer, a, b_pt, width, opt.clearance_margin_um))
                return false;
        }
        const double c = detail::net_clearance(b, net, opt);
        const Box q = seg.bbox().inflated(reach);
        bool ok = true;
        sidx.query(q, [&](int si) {
            if (ok && !check_static_item(net, layer, c, statics[static_cast<std::size_t>(si)], seg))
                ok = false;
        });
        if (!ok) return false;

        const LayerSpan lsp{layer, layer};
        const double rc = detail::routed_clearance(b, net, opt);
        didx.query(q, [&](const FilletItem& o) {
            if (!ok || o.net == net) return;
            const bool copper_hit = spans_overlap(lsp, o.copper_span);
            const bool drill_hit = o.via && o.drill > 0.0 && spans_overlap(lsp, o.drill_span);
            if (!copper_hit && !drill_hit) return;
            if (drill_hit) {
                const double hc = pol_on ? pol.dru_hole_clearance(o.net, layer, o.shape.a, opt.hole_clearance_um, rm)
                                         : opt.hole_clearance_um;
                if (dist_point_shape(o.shape.a, seg) < o.drill * 0.5 + hc) {
                    ok = false;
                    return;
                }
            }
            if (!copper_hit) return;
            double need = std::max(rc, detail::routed_clearance(b, o.net, opt));
            if (o.is_arc) {
                if (pol_on) {
                    for (const auto& qc : o.qchords) {
                        need = std::max(need, pol.effective_pair_clearance_span(net, o.net, layer, layer, seg, qc, need, rm));
                    }
                }
                const double d_exact = std::max(0.0, o.arc.distance_to_shape_um(seg) - o.arc.width_um * 0.5);
                if (d_exact < need || d_exact <= kZeroGap) {
                    ok = false;
                    return;
                }
                for (const auto& qc : o.qchords) {
                    const double dc = dist_shape_shape(seg, qc);
                    if (dc < need || dc <= kZeroGap) {
                        ok = false;
                        return;
                    }
                }
            } else {
                if (pol_on) {
                    need = pol.effective_pair_clearance_span(net, o.net, layer, layer, seg, o.shape, need, rm);
                }
                const double d = dist_shape_shape(seg, o.shape);
                if (d < need || d <= kZeroGap) ok = false;
            }
        });
        return ok;
    };

    // Exact clearance test for one candidate arc (both exact circular arc AND its quantized SES chords).
    auto arc_and_chords_clear = [&](int net, int layer, const KiCadArc& ka, const std::vector<Shape>& qchords) -> bool {
        const double hw = ka.width_um * 0.5;
        const auto enclosed = ka.chords(true);
        if (enclosed.empty() || qchords.empty()) return false;
        if (!b.boundaries.empty()) {
            auto pt_ok = [&](Vec2 p) -> bool {
                if (b.inside_outline(p)) return true;
                if (!edge_windows.empty()) {
                    return detail::shape_outline_ok_with_windows(b, edge_windows, net, layer, false,
                                                                 Shape::circle(p, hw));
                }
                return false;
            };
            if (!pt_ok(ka.start_um) || !pt_ok(ka.mid_um) || !pt_ok(ka.end_um)) return false;
            for (const auto& c : enclosed) {
                if (!pt_ok(c.end_um)) return false;
            }
        }
        if (pol_on) {
            if (!pol.is_layer_allowed(net, layer)) return false;
            if (pol.dru_active) {
                for (const auto& c : enclosed) {
                    if (!pol.check_dru_segment(net, layer, c.start_um, c.end_um, c.width_um, opt.clearance_margin_um))
                        return false;
                }
            }
        }

        const double c = detail::net_clearance(b, net, opt);
        const Box bb = arc_enclosing_bbox(ka);
        const Box q = bb.inflated(reach);
        bool ok = true;
        sidx.query(q, [&](int si) {
            if (ok && !check_static_item(net, layer, c, statics[static_cast<std::size_t>(si)], ArcStaticGeom{ka, enclosed}))
                ok = false;
        });
        if (!ok) return false;

        const LayerSpan lsp{layer, layer};
        const double rc = detail::routed_clearance(b, net, opt);
        didx.query(q, [&](const FilletItem& o) {
            if (!ok || o.net == net) return;
            const bool copper_hit = spans_overlap(lsp, o.copper_span);
            const bool drill_hit = o.via && o.drill > 0.0 && spans_overlap(lsp, o.drill_span);
            if (!copper_hit && !drill_hit) return;
            if (drill_hit) {
                const double hc = pol_on ? pol.dru_hole_clearance(o.net, layer, o.shape.a, opt.hole_clearance_um, rm)
                                         : opt.hole_clearance_um;
                if (ka.distance_um(o.shape.a) - hw < o.drill * 0.5 + hc) {
                    ok = false;
                    return;
                }
            }
            if (!copper_hit) return;
            double need = std::max(rc, detail::routed_clearance(b, o.net, opt));
            if (o.is_arc) {
                if (pol_on) {
                    for (const auto& ec : enclosed) {
                        const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                        for (const auto& oqc : o.qchords) {
                            need = std::max(need, pol.effective_pair_clearance_span(net, o.net, layer, layer, ecs, oqc, need, rm));
                        }
                    }
                }
                const double d = std::max(0.0, ka.arc_distance_um(o.arc) - (hw + o.arc.width_um * 0.5));
                if (d < need || d <= kZeroGap) ok = false;
            } else {
                if (pol_on) {
                    for (const auto& ec : enclosed) {
                        const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                        need = std::max(need, pol.effective_pair_clearance_span(net, o.net, layer, layer, ecs, o.shape, need, rm));
                    }
                }
                const double d = std::max(0.0, ka.distance_to_shape_um(o.shape) - hw);
                if (d < need || d <= kZeroGap) ok = false;
            }
        });
        if (!ok) return false;

        // Also verify every quantized Specctra SES chord with the same rules so SES export stays DRC-clean.
        for (const auto& qc : qchords) {
            if (!seg_clear(net, layer, qc.a, qc.b, qc.r * 2.0)) return false;
        }
        return true;
    };

    // Compare the old path with the reverse of the new path by integer winding number.
    auto swept_free = [&](int net, int layer, const std::vector<Vec2>& polygon) -> bool {
        std::vector<exact::Point> outline;
        Box bb;
        for (const Vec2 p : polygon) {
            outline.push_back(taut_to_exact(p, exact_scale));
            bb.add(p);
        }
        if (outline.size() == 3 && exact::orientation(outline[0], outline[1], outline[2]) == 0) return true;
        const Box q = bb.inflated(1.0);
        bool free = true;
        auto check_sh = [&](const Shape& sh) {
            if (!free) return;
            switch (sh.kind) {
                case Shape::Kind::Circle:
                    if (taut_point_in_exact_poly(taut_to_exact(sh.a, exact_scale), outline)) free = false;
                    break;
                case Shape::Kind::Capsule:
                    if (taut_point_in_exact_poly(taut_to_exact(sh.a, exact_scale), outline) ||
                        taut_point_in_exact_poly(taut_to_exact(sh.b, exact_scale), outline))
                        free = false;
                    break;
                case Shape::Kind::Polygon:
                    for (const Vec2& vp : sh.pts) {
                        if (taut_point_in_exact_poly(taut_to_exact(vp, exact_scale), outline)) {
                            free = false;
                            break;
                        }
                    }
                    break;
            }
        };
        sidx.query(q, [&](int si) {
            if (!free) return;
            const StaticItem& s = statics[static_cast<std::size_t>(si)];
            if (s.layer >= 0 && s.layer != layer) return;
            if (s.kind == StaticItem::Kind::ViaKeepout) return;
            if ((s.kind == StaticItem::Kind::Pad || s.kind == StaticItem::Kind::FixedCopper ||
                 s.kind == StaticItem::Kind::MaskKeepout) &&
                s.net == net && net >= 0)
                return;
            check_sh(s.shape);
        });
        if (!free) return false;
        const LayerSpan lsp{layer, layer};
        didx.query(q, [&](const FilletItem& o) {
            if (!free || o.net == net) return;
            if (!spans_overlap(lsp, o.copper_span) && !(o.via && o.drill > 0.0 && spans_overlap(lsp, o.drill_span)))
                return;
            if (o.is_arc) {
                if (taut_point_in_exact_poly(taut_to_exact(o.arc.start_um, exact_scale), outline) ||
                    taut_point_in_exact_poly(taut_to_exact(o.arc.mid_um, exact_scale), outline) ||
                    taut_point_in_exact_poly(taut_to_exact(o.arc.end_um, exact_scale), outline))
                    free = false;
            } else {
                check_sh(o.shape);
            }
        });
        return free;
    };

    // Compare the complete span between fixed anchors with the straight and filleted alternatives.
    struct TangentCounts {
        int paths = 0;
        int arcs = 0;
    };
    std::map<int, TangentCounts> tangent_counts;
    auto try_tangents = [&](int net, const RoutedWire& w, const std::vector<LayerShape>& contacts,
                            std::vector<RoutedWire>& wires, std::vector<RoutedArc>& arcs,
                            std::size_t first_wire, std::size_t first_arc) {
        const Vec2 start = w.pts.front(), end = w.pts.back(), axis = end - start;
        Box bounds;
        for (std::size_t i = 1; i < w.pts.size(); ++i) {
            if (dot(w.pts[i] - w.pts[i - 1], axis) <= 0.0) return;
            bounds.add(w.pts[i - 1]);
        }
        bounds.add(end);
        // An interior contact is another anchor. Do not move it.
        const double hw = w.width * 0.5;
        for (const auto& cs : contacts) {
            if (cs.layer >= 0 && cs.layer != w.layer) continue;
            if (dist_point_shape(start, cs.shape) <= hw || dist_point_shape(end, cs.shape) <= hw) continue;
            for (std::size_t i = 1; i < w.pts.size(); ++i)
                if (dist_shape_shape(Shape::capsule(w.pts[i - 1], w.pts[i], hw), cs.shape) <= kZeroGap) return;
        }

        std::vector<TangentDisk> disks;
        const double clearance = detail::net_clearance(b, net, opt);
        sidx.query(bounds.inflated(reach), [&](int si) {
            const auto& s = statics[static_cast<std::size_t>(si)];
            if (s.kind != StaticItem::Kind::Pad || s.net == net || (s.layer >= 0 && s.layer != w.layer) ||
                s.shape.kind != Shape::Kind::Circle || s.pad_hole) return;
            const Vec2 center = s.shape.a;
            const double station = dot(center - start, axis);
            if (station <= 0.0 || station >= dot(axis, axis)) return;
            // Reserve the sagitta plus the coordinate and width rounding allowance for the session.
            const double radius = hw + s.shape.r + std::max(clearance, s.clearance) +
                                  kArcChordErrorUm + 1.0 / upu + 0.002;
            if (dist_point_segment(center, start, end) >= radius) return;
            for (std::size_t i = 1; i < w.pts.size(); ++i) {
                if (dot(w.pts[i] - start, axis) < station) continue;
                const double side = cross(w.pts[i] - w.pts[i - 1], center - w.pts[i - 1]);
                disks.push_back({center, side < 0.0 ? radius : -radius, station});
                break;
            }
        });
        auto path = tangent_path(w, std::move(disks));
        if (!path) return;
        auto lengths = [&](const auto& legs, const auto& turns, std::size_t l, std::size_t t) {
            double native = 0.0, session = 0.0;
            for (; l < legs.size(); ++l) {
                const auto& pts = legs[l].pts;
                native += taut_total_len(pts);
                for (std::size_t i = 1; i < pts.size(); ++i)
                    session += norm(taut_quantize(pts[i], upu) - taut_quantize(pts[i - 1], upu));
            }
            for (; t < turns.size(); ++t) {
                KiCadArc arc;
                arc.start_um = turns[t].start;
                arc.mid_um = turns[t].mid;
                arc.end_um = turns[t].end;
                arc.width_um = w.width;
                native += arc.length_um();
                for (const auto& c : build_qchords(arc)) session += norm(c.b - c.a);
            }
            return std::pair{native, session};
        };
        const auto [old_native, old_session] = lengths(wires, arcs, first_wire, first_arc);
        const auto [native, session] = lengths(path->wires, path->arcs, 0, 0);
        double straight_session = 0.0;
        for (std::size_t i = 1; i < w.pts.size(); ++i)
            straight_session += norm(taut_quantize(w.pts[i], upu) - taut_quantize(w.pts[i - 1], upu));
        if (!(native < std::min(old_native, taut_total_len(w.pts)) - 0.001 &&
              session < std::min(old_session, straight_session) - 0.001)) return;

        std::vector<Vec2> swept = w.pts;
        for (std::size_t i = path->wires.size(); i-- > 0;) {
            const auto& leg = path->wires[i].pts;
            const double eff_w = std::max(w.width, quantize_um_scalar(w.width, upu));
            if (dot(taut_quantize(leg[1], upu) - taut_quantize(leg[0], upu), axis) <= 0.0) return;
            if (!seg_clear(net, w.layer, leg[0], leg[1], w.width) ||
                !seg_clear(net, w.layer, taut_quantize(leg[0], upu), taut_quantize(leg[1], upu), eff_w)) return;
            swept.push_back(leg[0]);
            if (i == 0) break;
            const auto& turn = path->arcs[i - 1];
            KiCadArc arc;
            arc.start_um = turn.start;
            arc.mid_um = turn.mid;
            arc.end_um = turn.end;
            arc.width_um = w.width;
            double radius = 0.0, sweep = 0.0;
            if (!compute_arc_radius_sweep(arc, radius, sweep)) return;
            const int count = arc_chord_count(radius, sweep, kArcChordErrorUm, 2);
            if (arc_chord_error(radius, sweep, count) > kArcChordErrorUm) return;
            const auto chords = build_qchords(arc);
            for (const auto& chord : chords)
                if (dot(chord.b - chord.a, axis) <= 0.0) return;
            if (!arc_and_chords_clear(net, w.layer, arc, chords)) return;
            for (auto it = chords.rbegin(); it != chords.rend(); ++it) swept.push_back(it->a);
        }
        if (!swept_free(net, w.layer, swept)) return;
        auto& counts = tangent_counts[net];
        ++counts.paths;
        counts.arcs += static_cast<int>(path->arcs.size());
        wires.resize(first_wire);
        arcs.resize(first_arc);
        wires.insert(wires.end(), path->wires.begin(), path->wires.end());
        arcs.insert(arcs.end(), path->arcs.begin(), path->arcs.end());
    };

    const double min_straight = std::max(2.0, upu > 0.0 ? 2.0 / upu : 2.0);
    std::vector<std::pair<std::size_t, NetRoute>> filleted_backups;

    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        NetRoute& nr = result.nets[ni];
        if (nr.wires.empty()) continue;
        if (skip_net[ni]) {
            ++stats.nets_skipped_protected;
            continue;
        }
        ++stats.nets_considered;

        const int net = static_cast<int>(ni);
        const NetRoute saved_net = nr;

        // Gather required same-net contacts (pads, fixed copper, vias).
        std::vector<LayerShape> own_contacts;
        for (int pi : b.nets[ni].pads) {
            for (const auto& cs : b.pads[static_cast<std::size_t>(pi)].copper) own_contacts.push_back(cs);
        }
        for (const auto& fs : own_fixed[ni]) own_contacts.push_back(fs);
        std::set<TautPtKey> via_pts;
        for (const auto& v : nr.vias) {
            via_pts.insert(taut_pt_key(v.pos));
            const bool known = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size();
            const double rad = known ? b.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5 : 0.0;
            own_contacts.push_back({-1, Shape::circle(v.pos, rad)});
        }

        // Merge degree-2 same-layer same-width wire splices so corners across splices can be filleted.
        taut_merge_degree2_wires(nr, intent, net);

        int net_arcs_added = 0;
        std::vector<RoutedWire> replacement_wires;
        replacement_wires.reserve(nr.wires.size());
        std::vector<RoutedArc> replacement_arcs = nr.arcs;

        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            const RoutedWire& w = nr.wires[wi];
            const std::size_t m = w.pts.size();
            if (m < 3 || w.width <= 0.0) {
                replacement_wires.push_back(w);
                continue;
            }

            // Build anchors: endpoints, vias, shared wire vertices, protected intent, mid-segment T-junctions.
            std::vector<char> anchor(m, 0);
            anchor[0] = anchor[m - 1] = 1;
            std::set<TautPtKey> other_pts;
            std::vector<std::pair<Vec2, double>> other_ends;
            for (std::size_t o = 0; o < nr.wires.size(); ++o) {
                if (o == wi || nr.wires[o].layer != w.layer || nr.wires[o].pts.size() < 2) continue;
                other_ends.emplace_back(nr.wires[o].pts.front(), nr.wires[o].width * 0.5);
                other_ends.emplace_back(nr.wires[o].pts.back(), nr.wires[o].width * 0.5);
                for (const Vec2& pt : nr.wires[o].pts) other_pts.insert(taut_pt_key(pt));
            }
            for (const auto& existing_arc : nr.arcs) {
                if (existing_arc.layer != w.layer) continue;
                other_pts.insert(taut_pt_key(existing_arc.start));
                other_pts.insert(taut_pt_key(existing_arc.end));
            }
            for (std::size_t k = 1; k + 1 < m; ++k) {
                const TautPtKey pk = taut_pt_key(w.pts[k]);
                if (via_pts.count(pk) != 0 || other_pts.count(pk) != 0 ||
                    taut_protected_point(intent, net, w.layer, w.pts[k])) {
                    anchor[k] = 1;
                }
            }
            const double hw = w.width * 0.5;
            for (std::size_t k = 0; k + 1 < m; ++k) {
                if (taut_protected_segment(intent, net, w.layer, w.pts[k], w.pts[k + 1])) {
                    anchor[k] = 1;
                    anchor[k + 1] = 1;
                    continue;
                }
                const Shape seg = Shape::capsule(w.pts[k], w.pts[k + 1], hw);
                for (const auto& [ep, ehw] : other_ends) {
                    if (dist_point_shape(ep, seg) <= ehw + kZeroGap) {
                        anchor[k] = 1;
                        anchor[k + 1] = 1;
                        break;
                    }
                }
            }

            std::vector<double> seg_len(m - 1, 0.0);
            for (std::size_t k = 0; k + 1 < m; ++k) seg_len[k] = norm(w.pts[k + 1] - w.pts[k]);

            struct CornerFillet {
                bool active = false;
                double setback = 0.0;
                Vec2 t1{};
                Vec2 mid{};
                Vec2 t2{};
            };
            std::vector<CornerFillet> fillets(m);
            double prev_cut_start = 0.0;
            bool wire_has_fillet = false;

            for (std::size_t k = 1; k + 1 < m; ++k) {
                if (anchor[k]) {
                    prev_cut_start = 0.0;
                    continue;
                }
                const double l1 = seg_len[k - 1];
                const double l2 = seg_len[k];
                if (l1 <= min_straight || l2 <= min_straight) {
                    prev_cut_start = 0.0;
                    continue;
                }
                const Vec2 pt_a = w.pts[k - 1];
                const Vec2 pt_b = w.pts[k];
                const Vec2 pt_c = w.pts[k + 1];
                const Vec2 u1 = (pt_a - pt_b) * (1.0 / l1);
                const Vec2 u2 = (pt_c - pt_b) * (1.0 / l2);
                const double cos_theta = std::clamp(dot(u1, u2), -1.0, 1.0);
                // Nearly straight (< ~5 deg turn): not a corner.
                if (cos_theta < -0.996) {
                    prev_cut_start = 0.0;
                    continue;
                }
                ++stats.corners_considered;
                // Skip very sharp acute hairpins (< 30 deg interior angle).
                if (cos_theta > 0.866) {
                    ++stats.corners_rejected;
                    prev_cut_start = 0.0;
                    continue;
                }

                const double theta = std::acos(cos_theta);
                const double half_theta = 0.5 * theta;
                const double tan_half = std::tan(half_theta);
                const double cos_half = std::cos(half_theta);
                if (tan_half <= 1e-6 || cos_half <= 1e-6) {
                    ++stats.corners_rejected;
                    prev_cut_start = 0.0;
                    continue;
                }

                const double avail_in = l1 - prev_cut_start;
                const double max_t_in = avail_in - min_straight;
                const double max_t_out = (k + 1 < m - 1 && !anchor[k + 1])
                                             ? std::min(0.45 * l2, l2 - min_straight)
                                             : std::min(0.90 * l2, l2 - min_straight);
                const double target_r = std::clamp(4.0 * w.width, 250.0, 2000.0);
                const double max_t_r = target_r / tan_half;
                const double t_cap = std::min({max_t_in, max_t_out, max_t_r});
                const double r_min = std::max(50.0, 0.5 * w.width);
                const double t_min = std::max({25.0, 0.25 * w.width, r_min / tan_half});
                if (t_cap < t_min) {
                    ++stats.corners_rejected;
                    prev_cut_start = 0.0;
                    continue;
                }

                const Vec2 bis_raw = u1 + u2;
                const double bis_len = norm(bis_raw);
                if (bis_len <= 1e-9) {
                    ++stats.corners_rejected;
                    prev_cut_start = 0.0;
                    continue;
                }
                const Vec2 bis = bis_raw * (1.0 / bis_len);
                const Vec2 prev_seg_start = fillets[k - 1].active ? fillets[k - 1].t2 : pt_a;

                const Shape old_s1 = Shape::capsule(pt_a, pt_b, hw);
                const Shape old_s2 = Shape::capsule(pt_b, pt_c, hw);

                bool accepted = false;
                for (double scale : {1.0, 0.7, 0.5, 0.35, 0.25}) {
                    const double t = t_cap * scale;
                    if (t < t_min) break;
                    const double rad = t * tan_half;
                    if (rad < r_min || rad > 50000.0) continue;

                    const Vec2 t1 = round_nm_pt(pt_b + u1 * t);
                    const Vec2 t2 = round_nm_pt(pt_b + u2 * t);
                    const Vec2 mid = round_nm_pt(pt_b + bis * (t / cos_half - rad));
                    if (norm(t1 - prev_seg_start) < min_straight || norm(pt_c - t2) < min_straight) continue;
                    if (dist_point_segment(mid, t1, t2) < 5.0) continue;

                    KiCadArc ka;
                    ka.start_um = t1;
                    ka.mid_um = mid;
                    ka.end_um = t2;
                    ka.width_um = w.width;
                    double actual_r = 0.0, actual_sw = 0.0;
                    if (!compute_arc_radius_sweep(ka, actual_r, actual_sw)) continue;
                    if (actual_r < r_min * 0.9 || actual_r > 55000.0) continue;
                    const double arc_len = ka.length_um();
                    const double old_corner_len = norm(t1 - pt_b) + norm(pt_b - t2);
                    if (!std::isfinite(arc_len) || arc_len < std::max(50.0, 0.5 * w.width) ||
                        arc_len >= old_corner_len - 1e-3)
                        continue;

                    const std::vector<Shape> qchords = build_qchords(ka);
                    if (qchords.size() < 2) continue;

                    // Verify quantized SES endpoints do not collapse straight legs or arc ends.
                    const Vec2 qp_prev = taut_quantize(prev_seg_start, upu);
                    const Vec2 qt1 = taut_quantize(t1, upu);
                    const Vec2 qt2 = taut_quantize(t2, upu);
                    const Vec2 qp_next = taut_quantize(pt_c, upu);
                    if (norm(qt1 - qp_prev) <= 1e-3 || norm(qp_next - qt2) <= 1e-3 || norm(qt1 - qt2) <= 1e-3)
                        continue;

                    // Exact arc + quantized SES chords clearance checks.
                    if (!arc_and_chords_clear(net, w.layer, ka, qchords)) continue;

                    // Check shortened straight legs (both exact 1 nm and SES-quantized).
                    const double eff_w = std::max(w.width, quantize_um_scalar(w.width, upu));
                    if (!seg_clear(net, w.layer, prev_seg_start, t1, w.width) ||
                        !seg_clear(net, w.layer, t2, pt_c, w.width) ||
                        !seg_clear(net, w.layer, qp_prev, qt1, eff_w) ||
                        !seg_clear(net, w.layer, qt2, qp_next, eff_w))
                        continue;

                    // Homotopy guard: no foreign obstacle strictly inside corner triangle (t1, B, t2).
                    if (!swept_free(net, w.layer, {t1, pt_b, t2})) continue;

                    // Self-intersection guard against non-adjacent segments of this wire.
                    bool self_ok = true;
                    for (std::size_t s = 0; s + 1 < m; ++s) {
                        if (s == k - 1 || s == k) continue;
                        const Shape oseg = Shape::capsule(w.pts[s], w.pts[s + 1], hw);
                        if (ka.distance_to_shape_um(oseg) <= hw + kZeroGap) {
                            self_ok = false;
                            break;
                        }
                    }
                    if (!self_ok) continue;

                    // Same-net contact preservation: every pad, fixed copper, or via touching the old corner
                    // must still touch the replacement straight legs or arc (both exact and chorded).
                    const double session_hw = quantize_um_scalar(w.width, upu) * 0.5;
                    bool contacts_ok = true;
                    for (const LayerShape& cs : own_contacts) {
                        if (cs.layer != -1 && cs.layer != w.layer) continue;
                        const bool old_hit = (dist_shape_shape(old_s1, cs.shape) <= kZeroGap) ||
                                             (dist_shape_shape(old_s2, cs.shape) <= kZeroGap);
                        if (!old_hit) continue;
                        // Keep the same allowance for rounded pad corners as the taut pass.
                        const double inset = cs.shape.kind == Shape::Kind::Polygon ? opt.clearance_margin_um : 0.0;
                        const double contact = std::max(0.0, hw - inset);
                        // KiCad 10 can miss an overlap between a pad corner and the
                        // middle of a native arc (ulx3s). Keep a leg on the polygon.
                        const bool exact_hit = dist_segment_shape(prev_seg_start, t1, cs.shape) <= contact ||
                                               dist_segment_shape(t2, pt_c, cs.shape) <= contact ||
                                               (cs.shape.kind != Shape::Kind::Polygon &&
                                                ka.distance_to_shape_um(cs.shape) <= contact);
                        if (!exact_hit) {
                            contacts_ok = false;
                            break;
                        }
                        const double qcontact = std::max(0.0, session_hw - inset);
                        bool chord_hit = dist_segment_shape(qp_prev, qt1, cs.shape) <= qcontact ||
                                         dist_segment_shape(qt2, qp_next, cs.shape) <= qcontact;
                        for (const auto& qc : qchords) {
                            if (chord_hit) break;
                            if (dist_segment_shape(qc.a, qc.b, cs.shape) <= qcontact) chord_hit = true;
                        }
                        if (!chord_hit) {
                            contacts_ok = false;
                            break;
                        }
                    }
                    if (!contacts_ok) continue;

                    fillets[k] = {true, t, t1, mid, t2};
                    prev_cut_start = t;
                    wire_has_fillet = true;
                    accepted = true;
                    ++stats.corners_filleted;
                    break;
                }
                if (!accepted) {
                    ++stats.corners_rejected;
                    prev_cut_start = 0.0;
                }
            }

            const auto first_wire = replacement_wires.size(), first_arc = replacement_arcs.size();
            if (!wire_has_fillet) {
                replacement_wires.push_back(w);
            } else {
                std::vector<Vec2> cur{w.pts[0]};
                for (std::size_t k = 1; k + 1 < m; ++k) {
                    if (!fillets[k].active) {
                        cur.push_back(w.pts[k]);
                    } else {
                        if (norm(fillets[k].t1 - cur.back()) > 1e-6) cur.push_back(fillets[k].t1);
                        if (cur.size() >= 2) replacement_wires.push_back({w.layer, w.width, std::move(cur)});
                        replacement_arcs.push_back({w.layer, w.width, fillets[k].t1, fillets[k].mid, fillets[k].t2});
                        cur = {fillets[k].t2};
                    }
                }
                if (norm(w.pts.back() - cur.back()) > 1e-6) cur.push_back(w.pts.back());
                if (cur.size() >= 2) replacement_wires.push_back({w.layer, w.width, std::move(cur)});
            }
            if (router_opt.tangent_paths && upu > 0.0 && nr.complete() && !nr.fanout &&
                nr.arcs.empty() && std::none_of(anchor.begin() + 1, anchor.end() - 1, [](char a) { return a; })) {
                try_tangents(net, w, own_contacts, replacement_wires, replacement_arcs, first_wire, first_arc);
            }
            net_arcs_added += static_cast<int>(replacement_arcs.size() - first_arc);
        }

        if (net_arcs_added == 0) {
            nr = saved_net;
            continue;
        }

        nr.wires = std::move(replacement_wires);
        nr.arcs = std::move(replacement_arcs);
        reindex_net(ni);

        // Connectivity gate on both exact arcs and SES-chorded copper.
        RouteResult before_one;
        before_one.nets.resize(result.nets.size());
        before_one.nets[ni] = saved_net;
        bool conn_ok = route_tidy_connectivity_preserved(b, before_one, result, net);
        if (conn_ok) {
            RouteResult chorded_one;
            chorded_one.nets.resize(result.nets.size());
            chorded_one.nets[ni].vias = nr.vias;
            for (auto& via : chorded_one.nets[ni].vias) via.pos = taut_quantize(via.pos, upu);
            for (const auto& w : nr.wires) {
                RoutedWire qw;
                qw.layer = w.layer;
                qw.width = quantize_um_scalar(w.width, upu);
                qw.pts.reserve(w.pts.size());
                for (const Vec2& p : w.pts) qw.pts.push_back(taut_quantize(p, upu));
                chorded_one.nets[ni].wires.push_back(std::move(qw));
            }
            for (const auto& a : nr.arcs) {
                KiCadArc ka;
                ka.start_um = a.start;
                ka.mid_um = a.mid;
                ka.end_um = a.end;
                ka.width_um = a.width;
                const auto chords = ka.chords(false);
                if (!chords.empty()) {
                    RoutedWire cw;
                    cw.layer = a.layer;
                    cw.width = quantize_um_scalar(a.width, upu);
                    cw.pts.reserve(chords.size() + 1);
                    cw.pts.push_back(taut_quantize(chords.front().start_um, upu));
                    for (const auto& c : chords) cw.pts.push_back(taut_quantize(c.end_um, upu));
                    chorded_one.nets[ni].wires.push_back(std::move(cw));
                }
            }
            conn_ok = route_tidy_connectivity_preserved(b, before_one, chorded_one, net);
        }
        if (!conn_ok) {
            nr = saved_net;
            reindex_net(ni);
            ++stats.nets_rejected_connectivity;
            continue;
        }

        if (verifier_override) {
            if (!verifier_override(board, result, router_opt).empty()) {
                nr = saved_net;
                reindex_net(ni);
                ++stats.nets_rejected_verifier;
                continue;
            }
        }

        filleted_backups.emplace_back(ni, saved_net);
    }

    // Whole-board exact verifier gate (rolls back any violating net byte for byte).
    if (!verifier_override && !filleted_backups.empty()) {
        for (;;) {
            const std::vector<Violation> viols = verify_routes(b, result, router_opt);
            if (viols.empty()) break;
            std::set<std::size_t> bad_nets;
            for (const Violation& v : viols) {
                if (v.net_a >= 0 && static_cast<std::size_t>(v.net_a) < n_nets)
                    bad_nets.insert(static_cast<std::size_t>(v.net_a));
                if (v.net_b >= 0 && static_cast<std::size_t>(v.net_b) < n_nets)
                    bad_nets.insert(static_cast<std::size_t>(v.net_b));
            }
            bool reverted_any = false;
            for (auto it = filleted_backups.begin(); it != filleted_backups.end();) {
                if (bad_nets.count(it->first) != 0) {
                    result.nets[it->first] = std::move(it->second);
                    ++stats.nets_rejected_verifier;
                    it = filleted_backups.erase(it);
                    reverted_any = true;
                } else {
                    ++it;
                }
            }
            if (!reverted_any) {
                for (auto& [ni, saved_net] : filleted_backups) {
                    result.nets[ni] = std::move(saved_net);
                    ++stats.nets_rejected_verifier;
                }
                filleted_backups.clear();
                break;
            }
        }
    }

    // Whole-board Specctra SES clearance-preservation gate (Item 244): roll back any net whose
    // chorded arcs or coordinate rounding would break clearance on SES export.
    while (!filleted_backups.empty()) {
        std::vector<SesArc> all_ses_arcs;
        for (std::size_t ni = 0; ni < n_nets; ++ni) {
            for (const auto& a : result.nets[ni].arcs) {
                all_ses_arcs.push_back({static_cast<int>(ni), a.layer, a.width, a.start, a.mid, a.end});
            }
        }
        const SesClearanceCheckResult ses_chk = check_ses_clearance_preservation(b, result, &all_ses_arcs);
        if (ses_chk.ok) break;
        bool reverted_any = false;
        for (auto it = filleted_backups.begin(); it != filleted_backups.end();) {
            const std::string needle = "'" + b.nets[it->first].name + "'";
            if (ses_chk.reason.find(needle) != std::string::npos) {
                result.nets[it->first] = std::move(it->second);
                ++stats.nets_rejected_ses;
                it = filleted_backups.erase(it);
                reverted_any = true;
            } else {
                ++it;
            }
        }
        if (!reverted_any) {
            for (auto& [ni, saved_net] : filleted_backups) {
                result.nets[ni] = std::move(saved_net);
                ++stats.nets_rejected_ses;
            }
            filleted_backups.clear();
        }
    }

    // Tally final surviving arcs, chord counts, and Item 315 error bound.
    stats.nets_filleted = static_cast<int>(filleted_backups.size());
    stats.arcs_created = 0;
    stats.ses_chords_total = 0;
    stats.max_chord_error_um = 0.0;
    int tangent_arcs = 0;
    for (const auto& [ni, _] : filleted_backups) {
        const auto count = tangent_counts.find(static_cast<int>(ni));
        if (count != tangent_counts.end()) {
            stats.tangent_paths += count->second.paths;
            tangent_arcs += count->second.arcs;
        }
        for (const auto& a : result.nets[ni].arcs) {
            ++stats.arcs_created;
            KiCadArc ka;
            ka.start_um = a.start;
            ka.mid_um = a.mid;
            ka.end_um = a.end;
            ka.width_um = a.width;
            double rad = 0.0, sw = 0.0;
            if (compute_arc_radius_sweep(ka, rad, sw)) {
                const int n_chords = arc_chord_count(rad, sw, kArcChordErrorUm, 2);
                const double err = arc_chord_error(rad, sw, n_chords);
                stats.ses_chords_total += n_chords;
                stats.max_chord_error_um = std::max(stats.max_chord_error_um, err);
            }
        }
    }
    stats.corners_filleted = stats.arcs_created - tangent_arcs;
    measure_length_vias(stats.length_after_um, stats.vias_after);
    return stats;
}

std::string arc_fillets_report_json(const ArcFilletStats& s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3);
    const double delta_um = s.length_after_um - s.length_before_um;
    o << "{\"nets_considered\": " << s.nets_considered
      << ", \"nets_skipped_protected\": " << s.nets_skipped_protected
      << ", \"nets_filleted\": " << s.nets_filleted
      << ", \"nets_rejected_verifier\": " << s.nets_rejected_verifier
      << ", \"nets_rejected_connectivity\": " << s.nets_rejected_connectivity
      << ", \"nets_rejected_ses\": " << s.nets_rejected_ses
      << ", \"corners_considered\": " << s.corners_considered
      << ", \"corners_filleted\": " << s.corners_filleted
      << ", \"corners_rejected\": " << s.corners_rejected
      << ", \"tangent_paths\": " << s.tangent_paths
      << ", \"arcs_created\": " << s.arcs_created
      << ", \"ses_chords_total\": " << s.ses_chords_total
      << ", \"max_chord_error_um\": " << s.max_chord_error_um
      << ", \"length_before_um\": " << s.length_before_um
      << ", \"length_after_um\": " << s.length_after_um
      << ", \"length_delta_um\": " << report_value(delta_um)
      << ", \"vias_before\": " << s.vias_before
      << ", \"vias_after\": " << s.vias_after << "}";
    return o.str();
}

}  // namespace kr
