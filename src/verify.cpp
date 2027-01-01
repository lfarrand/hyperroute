// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Exact clearance verifier for routed copper. Independent of the grid model so it
// can catch router bugs; KiCad's DRC remains the final authority.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>

#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"
#include "existing.hpp"
#include "obstacles.hpp"

namespace kr {

using detail::SpatialIndex;
using detail::StaticItem;

bool in_pad_notch(Vec2 p, const Shape& copper) {
    if (copper.kind != Shape::Kind::Polygon || copper.pts.size() < 4 || point_in_shape(p, copper)) return false;
    // A point outside the copper lies in a notch if the vertices surround it:
    // no open half-plane through p contains them all. Measure the extreme
    // rays on either side of the first ray without angles or a new polygon.
    const Vec2 first = copper.pts.front() - p;
    Vec2 left = first, right = first;
    for (Vec2 vertex : copper.pts) {
        const Vec2 ray = vertex - p;
        const double side = cross(first, ray);
        if (side == 0 && dot(first, ray) < 0) return true;
        if (side > 0 && cross(left, ray) > 0) left = ray;
        if (side < 0 && cross(right, ray) < 0) right = ray;
    }
    const double turn = cross(right, left);
    return turn < 0 || (turn == 0 && dot(right, left) < 0);
}

namespace {
struct RItem {
    int net;
    int layer;  // -1 = all (via)
    bool via;
    Shape shape;
    double drill = 0;  // via drill if known
};

// Shape distances are clamped at 0, so a zero requirement would accept overlap; touching or
// overlapping copper (or copper touching a keepout or the board edge) always violates, and a gap
// within kZeroGap is touching: an exact tangency may compute as either.
bool too_close(double d, double need, double tol) { return d < need - tol || d <= kZeroGap; }

std::string describe(const Board& b, const std::string& what, int na, int nb) {
    std::ostringstream ss;
    ss << what << " between " << (na >= 0 ? b.nets[na].name : std::string("<none>")) << " and "
       << (nb >= 0 ? b.nets[nb].name : std::string("<obstacle>"));
    return ss.str();
}

int common_layer(LayerSpan a, LayerSpan b) {
    const int first = std::max(a.from, b.from);
    return first == std::min(a.to, b.to) ? first : -1;
}

// KiCad identifies a pad by its pin origin. A polygon has no centre in Shape::a.
std::optional<Vec2> item_origin(const Board& b, int pad_index, const Shape& shape, bool pad) {
    if (pad_index >= 0) return b.pads[static_cast<std::size_t>(pad_index)].pos;
    if (pad || shape.kind == Shape::Kind::Polygon) return std::nullopt;
    return shape.a;
}

// Span-aware static and routed items used only when a board declares partial-span vias or
// active ViaSpanRules. Legacy through-via-only boards bypass all of this with zero overhead.
struct SpanStaticItem {
    StaticItem::Kind kind = StaticItem::Kind::Pad;
    LayerSpan span;
    int net = -1;
    double clearance = 0;
    bool rule_area = false;
    bool multilayer = false;
    double drill = 0;
    Shape shape;
    double mask_via_clearance = 0;
    double pad_floor = 0;
    bool pad_hole = false;
    int pad_index = -1;
    bool is_fixed_via = false;
    bool outer_edge = false;
    ViaKind via_kind = ViaKind::Through;
    double via_radius = 0;
    LayerSpan fixed_drill_span;
};

struct SpanRItem {
    int net = -1;
    LayerSpan span;        // active copper span (effective_via_span for vias)
    LayerSpan drill_span;  // physical drilled barrel span (resolve_via_span for vias)
    bool via = false;
    ViaKind kind = ViaKind::Through;
    int padstack = -1;
    Shape shape;
    double drill = 0;
    bool plugged_or_capped = false;
};

// Only the layers that the tool enters have the larger hole.
LayerSpan backdrill_span(const ViaPadstack& vp) {
    return normalize_span(vp.backdrill_from, vp.backdrill_to);
}

double drill_on(const ViaPadstack& vp, LayerSpan span) {
    const auto bd = backdrill_span(vp);
    if (!bd.well_formed() || !spans_overlap(bd, span) || !valid_length_um(vp.backdrill_diameter)) return vp.drill;
    return std::max(vp.drill, vp.backdrill_diameter);
}

double hole_pitch(const Board& board, const SpanRItem& a, const SpanRItem& b) {
    const auto& pa = board.vias[static_cast<std::size_t>(a.padstack)];
    const auto& pb = board.vias[static_cast<std::size_t>(b.padstack)];
    const double da = drill_on(pa, b.drill_span);
    const double db = drill_on(pb, a.drill_span);
    // Opposite backdrills can both enter the common span without sharing a layer.
    if (da > a.drill && db > b.drill && !spans_overlap(backdrill_span(pa), backdrill_span(pb)))
        return std::max(da + b.drill, a.drill + db) / 2;
    return (da + db) / 2;
}

std::vector<SpanStaticItem> build_span_static_items(const Board& b, const RouterOptions& opt) {
    std::vector<SpanStaticItem> items;
    const int nl = static_cast<int>(b.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    auto layer_to_span = [&](int layer) {
        return layer < 0 ? all_layers : LayerSpan{layer, layer};
    };

    for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
        const Pad& pad = b.pads[pi];
        std::vector<bool> on(static_cast<std::size_t>(std::max(0, nl)), false);
        for (const auto& c : pad.copper) {
            if (c.layer == -1) std::fill(on.begin(), on.end(), true);
            else if (c.layer >= 0 && c.layer < nl) on[static_cast<std::size_t>(c.layer)] = true;
        }
        int count = 0;
        for (bool v : on) count += v ? 1 : 0;
        for (const auto& c : pad.copper) {
            SpanStaticItem it;
            it.kind = StaticItem::Kind::Pad;
            it.span = layer_to_span(c.layer);
            it.net = pad.net;
            it.clearance = detail::net_clearance(b, pad.net, opt);
            it.multilayer = count > 1 || b.forbid_via_in_pad;
            it.shape = c.shape;
            it.pad_index = static_cast<int>(pi);
            items.push_back(std::move(it));
        }
    }
    for (const auto& pad : b.pad_clearances) {
        SpanStaticItem it;
        it.kind = StaticItem::Kind::Pad;
        it.net = pad.net;
        it.pad_floor = pad.floor + opt.clearance_margin_um;
        it.clearance = std::max(it.pad_floor, detail::net_clearance(b, pad.net, opt));
        for (const auto& copper : pad.copper) {
            it.span = layer_to_span(copper.layer);
            it.shape = copper.shape;
            items.push_back(it);
        }
        it.span = all_layers;
        it.multilayer = it.pad_hole = true;
        it.clearance = std::max(it.clearance, detail::pad_hole_clearance(pad, opt));
        for (const auto& hole : pad.holes) {
            it.shape = hole;
            items.push_back(it);
        }
    }
    for (const auto& ko : b.keepouts) {
        if (ko.kind == Keepout::Kind::Mask && ko.claimable) continue;
        SpanStaticItem it;
        detail::set_keepout(it, ko, b, opt);
        it.span = layer_to_span(ko.layer);
        items.push_back(std::move(it));
    }
    for (const auto& w : b.fixed_wires) {
        for (std::size_t i = 0; i < w.pts.size(); ++i) {
            if (i + 1 == w.pts.size() && w.pts.size() > 1) break;
            const Vec2 a = w.pts[i], c = w.pts.size() > 1 ? w.pts[i + 1] : w.pts[i];
            SpanStaticItem it;
            it.kind = StaticItem::Kind::FixedCopper;
            it.span = layer_to_span(w.layer);
            it.net = w.net;
            it.clearance = detail::net_clearance(b, w.net, opt);
            it.shape = Shape::capsule(a, c, w.width / 2);
            items.push_back(std::move(it));
        }
    }
    for (const auto& v : b.fixed_vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b.vias.size()) continue;
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan fraw = resolve_via_span(b, v);
        const LayerSpan feff = effective_via_span(b, v);
        const ViaKind fkind = resolve_via_kind(b, v);
        SpanStaticItem it;
        it.kind = StaticItem::Kind::FixedCopper;
        it.span = feff.valid(nl) ? feff : fraw;
        it.net = v.net;
        it.clearance = detail::net_clearance(b, v.net, opt);
        it.multilayer = true;
        it.is_fixed_via = true;
        it.via_kind = fkind;
        it.via_radius = vp.diameter / 2;
        it.fixed_drill_span = fraw;
        it.shape = Shape::circle(v.pos, vp.diameter / 2);
        items.push_back(it);
        auto add_hole = [&](LayerSpan span, double diameter) {
            if (!(diameter > 0)) return;
            it.span = span;
            it.shape = Shape::circle(v.pos, diameter / 2);
            it.clearance = opt.hole_clearance_um;
            it.drill = diameter;
            items.push_back(it);
        };
        add_hole(it.span, vp.drill);
        if (feff != fraw) add_hole(backdrill_span(vp), drill_on(vp, fraw));
    }
    const auto holes = opt.edge_pad_windows ? detail::classify_boundary_holes(b) : std::vector<uint8_t>{};
    for (std::size_t bi = 0; bi < b.boundaries.size(); ++bi) {
        const auto& poly = b.boundaries[bi];
        for (std::size_t i = 0; i < poly.size(); ++i) {
            SpanStaticItem it;
            it.outer_edge = !holes.empty() && !holes[bi];
            it.kind = StaticItem::Kind::Edge;
            it.span = all_layers;
            it.net = -1;
            it.clearance = opt.edge_clearance_um;
            it.shape = Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0);
            items.push_back(std::move(it));
        }
    }
    for (const auto& cutout : b.cutouts) {
        SpanStaticItem it;
        it.kind = StaticItem::Kind::Edge;
        it.span = all_layers;
        it.net = -1;
        it.clearance = opt.edge_clearance_um;
        it.shape = cutout;
        items.push_back(std::move(it));
    }
    return items;
}

bool has_any_routed_arcs(const RouteResult& r) {
    for (const auto& nr : r.nets)
        if (!nr.arcs.empty()) return true;
    return false;
}

void verify_routed_arcs(const Board& b, const RouteResult& r, const RouterOptions& opt,
                        const detail::PolicyContext* pol, std::vector<Violation>& out) {
    if (!has_any_routed_arcs(r)) return;
    constexpr double kTol = 1e-3;
    const int nl = static_cast<int>(b.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    const bool pol_on = pol && pol->active;
    const double rm = detail::routed_margin(b, opt);

    struct ArcEntry {
        int net = -1;
        int layer = 0;
        KiCadArc arc;
        std::vector<KiCadSegment> enclosed;
        Box bbox{};
    };
    std::vector<ArcEntry> arcs;
    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const Net& bn = b.nets[ni];
        for (const RoutedArc& ra : r.nets[ni].arcs) {
            if (pol_on && !pol->is_layer_allowed(static_cast<int>(ni), ra.layer)) {
                out.push_back({describe(b, "arc on forbidden layer", static_cast<int>(ni), -1),
                               static_cast<int>(ni), -1, ra.start});
            }
            if (pol_on && pol->is_neckdown_forbidden(static_cast<int>(ni))) {
                const double base_w = bn.width > 0.0 ? bn.width : b.default_width;
                const double req_w = pol->layer_width(static_cast<int>(ni), ra.layer, base_w);
                if (ra.width + kTol < req_w) {
                    std::ostringstream ss;
                    ss << "neckdown forbidden on class: arc width " << ra.width << " um < " << req_w << " um";
                    out.push_back({describe(b, ss.str(), static_cast<int>(ni), -1), static_cast<int>(ni), -1, ra.start});
                }
            } else if (r.used_fab_floor_escalation && opt.escalation.mode == EscalationMode::StrictSizes) {
                const double base_w = bn.width > 0.0 ? bn.width : b.default_width;
                const double strict_min = bn.min_width > 0.0 ? bn.min_width : std::min(base_w, b.default_width);
                if (strict_min > 0.0 && ra.width + kTol < strict_min) {
                    std::ostringstream ss;
                    ss << "arc width " << ra.width << " um < strict size floor " << strict_min << " um";
                    out.push_back({describe(b, ss.str(), static_cast<int>(ni), -1), static_cast<int>(ni), -1, ra.start});
                }
            }
            ArcEntry ae;
            ae.net = static_cast<int>(ni);
            ae.layer = ra.layer;
            ae.arc.start_um = ra.start;
            ae.arc.mid_um = ra.mid;
            ae.arc.end_um = ra.end;
            ae.arc.width_um = ra.width;
            ae.enclosed = ae.arc.chords(true);
            for (const auto& c : ae.enclosed) {
                ae.bbox.add(Shape::capsule(c.start_um, c.end_um, c.width_um * 0.5).bbox());
            }
            arcs.push_back(std::move(ae));
        }
    }
    if (arcs.empty()) return;

    const std::vector<SpanStaticItem> statics = build_span_static_items(b, opt);
    SpatialIndex sidx;
    {
        std::vector<Box> sboxes;
        sboxes.reserve(statics.size());
        for (const auto& s : statics) sboxes.push_back(s.shape.bbox());
        sidx.build(sboxes, 2000);
    }
    double max_c = opt.edge_clearance_um;
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        max_c = std::max(max_c, detail::net_clearance(b, static_cast<int>(i), opt));
    for (const auto& s : statics) max_c = std::max({max_c, s.clearance, s.mask_via_clearance});
    max_c = std::max(max_c, b.default_clearance);
    double max_drill = 0.0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, drill_on(v, all_layers));
    max_c = std::max(max_c, opt.hole_clearance_um + max_drill * 0.5);
    if (pol_on) {
        max_c = std::max(max_c, std::max(pol->global_max_hard_ka, pol->global_max_dru_clearance) +
                                    opt.clearance_margin_um);
    }

    const auto windows = opt.edge_pad_windows ? detail::edge_pad_outline_windows(b, opt.edge_clearance_um)
                                              : std::vector<detail::EdgePadOutlineWindow>{};

    // 1. Arcs vs Static items (outline, DRU, edges, keepouts, pads, fixed copper, holes).
    for (const ArcEntry& ae : arcs) {
        const double hw = ae.arc.width_um * 0.5;
        const double c = detail::net_clearance(b, ae.net, opt);
        const LayerSpan asp{ae.layer, ae.layer};
        if (!b.boundaries.empty()) {
            auto pt_ok = [&](Vec2 p) -> bool {
                if (b.inside_outline(p)) return true;
                if (!windows.empty()) {
                    return detail::shape_outline_ok_with_windows(b, windows, ae.net, ae.layer, false,
                                                                 Shape::circle(p, hw));
                }
                return false;
            };
            if (!pt_ok(ae.arc.start_um) || !pt_ok(ae.arc.mid_um) || !pt_ok(ae.arc.end_um)) {
                out.push_back({describe(b, "arc outside board outline", ae.net, -1), ae.net, -1, ae.arc.mid_um});
            }
        }
        if (pol_on && pol->dru_active) {
            std::string dru_reason;
            for (const auto& ec : ae.enclosed) {
                if (!pol->check_dru_segment(ae.net, ae.layer, ec.start_um, ec.end_um, ec.width_um,
                                            opt.clearance_margin_um, &dru_reason)) {
                    out.push_back({describe(b, dru_reason, ae.net, -1), ae.net, -1, ae.arc.mid_um});
                    break;
                }
            }
        }
        sidx.query(ae.bbox.inflated(max_c + 1.0), [&](int si) {
            const SpanStaticItem& s = statics[static_cast<std::size_t>(si)];
            if (!spans_overlap(asp, s.span)) return;
            double need = 0.0;
            switch (s.kind) {
                case StaticItem::Kind::ViaKeepout:
                    return;
                case StaticItem::Kind::Edge:
                    if (s.outer_edge && !windows.empty()) {
                        bool all_exempt = true;
                        for (const auto& ec : ae.enclosed) {
                            const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                            if (!detail::edge_window_exempts(windows, ae.net, ae.layer, false, ecs, s.shape.a,
                                                             s.shape.b, opt.edge_clearance_um)) {
                                all_exempt = false;
                                break;
                            }
                        }
                        if (all_exempt) return;
                    }
                    need = opt.edge_clearance_um;
                    break;
                case StaticItem::Kind::Keepout:
                case StaticItem::Kind::WireKeepout:
                    need = s.rule_area ? s.clearance : c;
                    break;
                case StaticItem::Kind::MaskKeepout:
                    if (s.net == ae.net && s.net >= 0) return;
                    need = s.clearance;
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    if (s.net == ae.net && s.net >= 0) return;
                    need = std::max(c, s.clearance);
                    if (pol_on) {
                        for (const auto& ec : ae.enclosed) {
                            const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                            need = std::max(need, pol->effective_pair_clearance_span(ae.net, s.net, ae.layer, ae.layer,
                                                                                     ecs, s.shape, need,
                                                                                     opt.clearance_margin_um));
                        }
                    }
                    if (s.drill > 0.0) {
                        const double eff_hc =
                            pol_on ? pol->dru_hole_clearance(s.net, ae.layer, s.shape.a,
                                                             std::max(opt.hole_clearance_um, s.pad_floor),
                                                             opt.clearance_margin_um)
                                   : std::max(opt.hole_clearance_um, s.pad_floor);
                        if (ae.arc.distance_um(s.shape.a) - hw < s.drill * 0.5 + eff_hc - kTol) {
                            out.push_back({describe(b, "arc too close to hole", ae.net, s.net), ae.net, s.net,
                                           ae.arc.mid_um});
                            return;
                        }
                    }
                    break;
            }
            const double d = std::max(0.0, ae.arc.distance_to_shape_um(s.shape) - hw);
            if (too_close(d, need, kTol)) {
                std::ostringstream ss;
                ss << "arc clearance " << d << " um < " << need << " um";
                out.push_back({describe(b, ss.str(), ae.net, s.net), ae.net, s.net, ae.arc.mid_um});
            }
        });
    }

    // 2. Arcs vs Routed wires and vias.
    struct WireViaItem {
        int net = -1;
        LayerSpan copper_span;
        LayerSpan drill_span;
        const ViaPadstack* padstack = nullptr;
        Shape shape;
    };
    std::vector<WireViaItem> ritems;
    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        for (const auto& w : nr.wires) {
            const LayerSpan wsp{w.layer, w.layer};
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                ritems.push_back(
                    {static_cast<int>(ni), wsp, wsp, nullptr, Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5)});
            }
        }
        for (const auto& v : nr.vias) {
            if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b.vias.size()) continue;
            const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
            const LayerSpan eff = effective_via_span(vp, nl);
            const LayerSpan raw = resolve_via_span(vp, nl);
            ritems.push_back({static_cast<int>(ni), eff.valid(nl) ? eff : all_layers, raw.valid(nl) ? raw : all_layers,
                              &vp, Shape::circle(v.pos, vp.diameter * 0.5)});
        }
    }
    if (!ritems.empty()) {
        SpatialIndex ridx;
        std::vector<Box> rboxes;
        rboxes.reserve(ritems.size());
        for (const auto& ri : ritems) rboxes.push_back(ri.shape.bbox());
        ridx.build(rboxes, 2000);
        for (const ArcEntry& ae : arcs) {
            const double hw = ae.arc.width_um * 0.5;
            const double ca = detail::routed_clearance(b, ae.net, opt);
            const LayerSpan asp{ae.layer, ae.layer};
            ridx.query(ae.bbox.inflated(max_c + 1.0), [&](int ri) {
                const WireViaItem& o = ritems[static_cast<std::size_t>(ri)];
                if (o.net == ae.net) return;
                const bool copper_hit = spans_overlap(asp, o.copper_span);
                const double drill = o.padstack ? drill_on(*o.padstack, asp) : 0;
                const bool drill_hit = drill > 0 && spans_overlap(asp, o.drill_span);
                if (!copper_hit && !drill_hit) return;
                if (drill_hit) {
                    const double hc = pol_on ? pol->dru_hole_clearance(o.net, ae.layer, o.shape.a,
                                                                       opt.hole_clearance_um, rm)
                                             : opt.hole_clearance_um;
                    if (ae.arc.distance_um(o.shape.a) - hw < drill * 0.5 + hc - kTol) {
                        out.push_back(
                            {describe(b, "via hole too close to arc", ae.net, o.net), ae.net, o.net, ae.arc.mid_um});
                        return;
                    }
                }
                if (!copper_hit) return;
                double need = std::max(ca, detail::routed_clearance(b, o.net, opt));
                if (pol_on) {
                    for (const auto& ec : ae.enclosed) {
                        const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                        need = std::max(need, pol->effective_pair_clearance_span(ae.net, o.net, ae.layer, ae.layer, ecs,
                                                                                 o.shape, need, rm));
                    }
                }
                const double d = std::max(0.0, ae.arc.distance_to_shape_um(o.shape) - hw);
                if (too_close(d, need, kTol)) {
                    std::ostringstream ss;
                    ss << "arc clearance " << d << " um < " << need << " um";
                    out.push_back({describe(b, ss.str(), ae.net, o.net), ae.net, o.net, ae.arc.mid_um});
                }
            });
        }
    }

    // 3. Arcs vs Arcs.
    if (arcs.size() >= 2) {
        SpatialIndex aidx;
        std::vector<Box> aboxes;
        aboxes.reserve(arcs.size());
        for (const auto& ae : arcs) aboxes.push_back(ae.bbox);
        aidx.build(aboxes, 2000);
        for (std::size_t i = 0; i < arcs.size(); ++i) {
            const ArcEntry& a = arcs[i];
            const double ca = detail::routed_clearance(b, a.net, opt);
            aidx.query(a.bbox.inflated(max_c + 1.0), [&](int j) {
                if (j <= static_cast<int>(i)) return;
                const ArcEntry& o = arcs[static_cast<std::size_t>(j)];
                if (a.net == o.net || a.layer != o.layer) return;
                double need = std::max(ca, detail::routed_clearance(b, o.net, opt));
                if (pol_on) {
                    for (const auto& ec : a.enclosed) {
                        const Shape ecs = Shape::capsule(ec.start_um, ec.end_um, ec.width_um * 0.5);
                        for (const auto& oc : o.enclosed) {
                            const Shape ocs = Shape::capsule(oc.start_um, oc.end_um, oc.width_um * 0.5);
                            need = std::max(need, pol->effective_pair_clearance_span(a.net, o.net, a.layer, a.layer,
                                                                                     ecs, ocs, need, rm));
                        }
                    }
                }
                const double d = std::max(0.0, a.arc.arc_distance_um(o.arc) - 0.5 * (a.arc.width_um + o.arc.width_um));
                if (too_close(d, need, kTol)) {
                    std::ostringstream ss;
                    ss << "arc-to-arc clearance " << d << " um < " << need << " um";
                    out.push_back({describe(b, ss.str(), a.net, o.net), a.net, o.net, a.arc.mid_um});
                }
            });
        }
    }
}

std::vector<Violation> verify_routes_span_aware(const Board& b, const RouteResult& r, const RouterOptions& opt,
                                                const detail::PolicyContext* ext_policy = nullptr) {
    constexpr double kTol = 1e-3;  // 1 nm
    const int nl = static_cast<int>(b.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    std::vector<Violation> out;
    detail::PolicyContext local_pol;
    const detail::PolicyContext* pol = ext_policy;
    if (!pol && (opt.dru_engine || !opt.layer_cost_multipliers.empty() || !opt.net_layer_restrictions.empty() ||
                 !opt.keep_away_rules.empty() || !opt.no_neckdown_classes.empty() ||
                 std::any_of(b.layers.begin(), b.layers.end(), [](const Layer& layer) { return layer.power; }))) {
        local_pol = detail::PolicyContext::build(b, opt);
        pol = &local_pol;
    }
    const bool pol_on = pol && pol->active;
    const double rm = detail::routed_margin(b, opt);
    std::vector<SpanRItem> items;

    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        const Net& bn = b.nets[ni];
        for (const auto& w : nr.wires) {
            if (pol_on && !pol->is_layer_allowed(static_cast<int>(ni), w.layer)) {
                out.push_back({describe(b, "wire on forbidden layer", static_cast<int>(ni), -1),
                               static_cast<int>(ni), -1, w.pts.empty() ? Vec2{} : w.pts.front()});
            }
            if (pol_on && pol->is_neckdown_forbidden(static_cast<int>(ni))) {
                const double base_w = bn.width > 0.0 ? bn.width : b.default_width;
                const double req_w = pol->layer_width(static_cast<int>(ni), w.layer, base_w);
                if (w.width + kTol < req_w) {
                    std::ostringstream ss;
                    ss << "neckdown forbidden on class: width " << w.width << " um < " << req_w << " um";
                    out.push_back({describe(b, ss.str(), static_cast<int>(ni), -1), static_cast<int>(ni), -1,
                                   w.pts.empty() ? Vec2{} : w.pts.front()});
                }
            } else if (r.used_fab_floor_escalation && opt.escalation.mode == EscalationMode::StrictSizes) {
                const double base_w = bn.width > 0.0 ? bn.width : b.default_width;
                const double strict_min = bn.min_width > 0.0 ? bn.min_width : std::min(base_w, b.default_width);
                if (strict_min > 0.0 && w.width + kTol < strict_min) {
                    std::ostringstream ss;
                    ss << "track width " << w.width << " um < strict size floor " << strict_min << " um";
                    out.push_back({describe(b, ss.str(), static_cast<int>(ni), -1), static_cast<int>(ni), -1,
                                   w.pts.empty() ? Vec2{} : w.pts.front()});
                }
            }
            const LayerSpan wsp{w.layer, w.layer};
            if (w.pts.size() == 1)
                items.push_back({static_cast<int>(ni), wsp, wsp, false, ViaKind::Through, -1,
                                 Shape::capsule(w.pts[0], w.pts[0], w.width / 2), 0.0, false});
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                items.push_back({static_cast<int>(ni), wsp, wsp, false, ViaKind::Through, -1,
                                 Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), 0.0, false});
        }
        for (const auto& v : nr.vias) {
            const bool known = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size();
            if (!known) {
                out.push_back({describe(b, "invalid via padstack", static_cast<int>(ni), -1),
                               static_cast<int>(ni), -1, v.pos});
                continue;
            }
            const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
            const LayerSpan raw_sp = resolve_via_span(vp, nl);
            const LayerSpan eff_sp = effective_via_span(vp, nl);
            if (pol_on && pol->net_layers_active && pol->allowed_layer_count(static_cast<int>(ni)) < 2) {
                out.push_back({describe(b, "via on net restricted to a single layer", static_cast<int>(ni), -1),
                               static_cast<int>(ni), -1, v.pos});
            }
            items.push_back({static_cast<int>(ni), eff_sp.valid(nl) ? eff_sp : all_layers,
                             raw_sp.valid(nl) ? raw_sp : all_layers, true, vp.kind, v.padstack,
                             Shape::circle(v.pos, vp.diameter / 2), vp.drill, vp.plugged_or_capped});
        }
    }

    if (!items.empty()) {
        const std::vector<SpanStaticItem> statics = build_span_static_items(b, opt);
        SpatialIndex sidx;
        {
            std::vector<Box> boxes;
            boxes.reserve(statics.size());
            for (const auto& s : statics) boxes.push_back(s.shape.bbox());
            sidx.build(boxes, 2000);
        }
        double max_c = opt.edge_clearance_um;
        for (std::size_t i = 0; i < b.nets.size(); ++i)
            max_c = std::max(max_c, detail::net_clearance(b, static_cast<int>(i), opt));
        for (const auto& s : statics) max_c = std::max({max_c, s.clearance, s.mask_via_clearance});
        max_c = std::max(max_c, b.default_clearance);
        double max_drill = 0;
        for (const auto& v : b.vias) max_drill = std::max(max_drill, drill_on(v, all_layers));
        max_c = std::max({max_c, opt.hole_clearance_um + max_drill / 2, opt.hole_gap(false) + max_drill});
        for (const auto& s : statics)
            if (s.pad_floor > 0) max_c = std::max(max_c, s.clearance + max_drill / 2);
        if (pol_on) {
            max_c = std::max(max_c, std::max(pol->global_max_hard_ka, pol->global_max_dru_clearance) +
                                        opt.clearance_margin_um);
        }

        const auto windows = opt.edge_pad_windows ? detail::edge_pad_outline_windows(b, opt.edge_clearance_um)
                                                  : std::vector<detail::EdgePadOutlineWindow>{};
        // 1. Routed vs Static (span-aware copper, drill-span, stacked/staggered micro-via, via-in-pad).
        for (const auto& it : items) {
            const double c = detail::net_clearance(b, it.net, opt);
            if (!b.boundaries.empty()) {
                const Vec2 probe = it.shape.a;
                if ((!b.inside_outline(probe) ||
                     (it.shape.kind == Shape::Kind::Capsule && !b.inside_outline(it.shape.b))) &&
                    (windows.empty() || !detail::shape_outline_ok_with_windows(b, windows, it.net, it.span.from,
                                                                                it.via, it.shape)))
                    out.push_back({describe(b, "copper outside board outline", it.net, -1), it.net, -1, probe});
            }
            if (pol_on && pol->dru_active) {
                std::string dru_reason;
                if (it.via) {
                    if (!pol->check_dru_via(it.net, it.shape.a, it.shape.r * 2.0, it.drill, it.drill_span.from,
                                            it.drill_span.to, it.kind, opt.clearance_margin_um, &dru_reason)) {
                        out.push_back({describe(b, dru_reason, it.net, -1), it.net, -1, it.shape.a});
                    }
                } else {
                    if (!pol->check_dru_segment(it.net, it.span.from, it.shape.a, it.shape.b, it.shape.r * 2.0,
                                                opt.clearance_margin_um, &dru_reason)) {
                        out.push_back({describe(b, dru_reason, it.net, -1), it.net, -1, it.shape.a});
                    }
                }
            }
            std::set<int> checked_pads;
            const Box q = it.shape.bbox().inflated(max_c + 1);
            sidx.query(q, [&](int si) {
                const SpanStaticItem& s = statics[static_cast<std::size_t>(si)];
                const bool copper_hit = spans_overlap(it.span, s.span);
                const bool drill_hit = spans_overlap(it.drill_span, s.span);
                if (!copper_hit && !drill_hit) return;
                auto hole_gap = [&] {
                    const double base = opt.hole_gap(it.net == s.net);
                    if (s.pad_hole || !pol_on || !pol->custom_hole_bound) return base;
                    const detail::HoleSpacingScope scope{{it.shape.a, it.shape.r}, {s.shape.a, s.via_radius},
                        std::max(it.drill_span.from, s.span.from), std::min(it.drill_span.to, s.span.to)};
                    return scope.minimum(*pol, it.net == s.net, base, opt.clearance_margin_um);
                };
                const double drill = it.via ? drill_on(b.vias[static_cast<std::size_t>(it.padstack)], s.span) : 0;
                double need = 0;
                switch (s.kind) {
                    case StaticItem::Kind::Edge:
                        if (s.outer_edge && detail::edge_window_exempts(windows, it.net, it.span.from, it.via,
                                                                       it.shape, s.shape.a, s.shape.b, opt.edge_clearance_um))
                            return;
                        need = opt.edge_clearance_um;
                        break;
                    case StaticItem::Kind::Keepout:
                        need = s.rule_area ? s.clearance : c;
                        break;
                    case StaticItem::Kind::WireKeepout:
                        if (it.via) return;
                        need = s.rule_area ? s.clearance : c;
                        break;
                    case StaticItem::Kind::ViaKeepout:
                        if (!it.via) return;
                        need = s.rule_area ? s.clearance : c;
                        break;
                    case StaticItem::Kind::MaskKeepout:
                        if (!copper_hit || (s.net == it.net && s.net >= 0)) return;
                        need = it.via ? std::max(s.clearance, s.mask_via_clearance) : s.clearance;
                        break;
                    case StaticItem::Kind::Pad:
                    case StaticItem::Kind::FixedCopper:
                        // The span validator checks every adjacent pair once, including fixed pairs.
                        if (it.via && s.is_fixed_via && it.net == s.net && it.kind == ViaKind::Micro &&
                            s.via_kind == ViaKind::Micro && spans_adjacent(it.drill_span, s.fixed_drill_span)) return;
                        if (drill_hit && it.via && drill > 0 && s.drill > 0 &&
                            norm(it.shape.a - s.shape.a) < (drill + s.drill) / 2 + hole_gap() - kTol) {
                            out.push_back({describe(b, "via holes too close", it.net, s.net), it.net, s.net, it.shape.a});
                            return;
                        }
                        if (drill_hit && s.pad_hole && it.via && drill > 0 &&
                            dist_point_shape(it.shape.a, s.shape) < drill / 2 + hole_gap() - kTol) {
                            out.push_back({describe(b, "via hole too close to pad hole", it.net, s.net),
                                           it.net, s.net, it.shape.a});
                            return;
                        }
                        if (s.net == it.net && s.net >= 0) {
                            if (copper_hit && it.via && s.kind == StaticItem::Kind::Pad && s.pad_index >= 0 &&
                                b.via_span_rules.via_in_pad.active()) {
                                const double drill_r = drill > 0 ? drill / 2.0 : 0.0;
                                const bool hits = dist_point_shape(it.shape.a, s.shape) < drill_r + kTol ||
                                                  (s.multilayer && dist_shape_shape(it.shape, s.shape) < kTol);
                                if (hits && checked_pads.insert(s.pad_index).second) {
                                    const ViaInPadDecision dec = evaluate_via_in_pad(
                                        b, b.pads[static_cast<std::size_t>(s.pad_index)], it.net, s.multilayer,
                                        it.plugged_or_capped, b.via_span_rules.via_in_pad);
                                    if (!dec.allowed)
                                        out.push_back({describe(b, dec.reason, it.net, s.net),
                                                       it.net, s.net, it.shape.a});
                                }
                                return;
                            }
                            if (copper_hit && it.via && s.multilayer && !s.is_fixed_via && dist_shape_shape(it.shape, s.shape) < kTol)
                                out.push_back({describe(b, detail::via_on_pad_reason(b), it.net, s.net),
                                               it.net, s.net, it.shape.a});
                            else if (copper_hit && it.via && s.is_fixed_via && s.drill == 0 &&
                                     dist_shape_shape(it.shape, s.shape) < kTol)
                                out.push_back({describe(b, "overlapping vias", it.net, s.net),
                                               it.net, s.net, it.shape.a});
                            return;
                        }
                        need = std::max(c, s.clearance);
                        if (pol_on) {
                            const int l_lo = std::max(it.span.from, s.span.from);
                            const int l_hi = std::min(it.span.to, s.span.to);
                            const DruItemType ta = it.via ? DruItemType::Via : DruItemType::Track;
                            const DruItemType tb = detail::static_item_dru_type(
                                s.kind, s.multilayer, s.is_fixed_via, s.drill, s.pad_hole);
                            need = pol->effective_pair_clearance_span(it.net, s.net, l_lo, l_hi, it.shape, s.shape,
                                                                      need, opt.clearance_margin_um, ta, tb);
                        }
                        break;
                }
                const bool check_copper =
                    copper_hit || s.kind == StaticItem::Kind::Edge || s.kind == StaticItem::Kind::ViaKeepout ||
                    s.kind == StaticItem::Kind::Keepout;
                const Shape& check_shape =
                    (!copper_hit && it.via) ? Shape::circle(it.shape.a, drill / 2) : it.shape;
                const double d = check_copper ? dist_shape_shape(check_shape, s.shape) : 1e300;
                if (check_copper && too_close(d, need, kTol)) {
                    std::ostringstream ss;
                    ss << "clearance " << d << " um < " << need << " um";
                    out.push_back({describe(b, ss.str(), it.net, s.net), it.net, s.net, it.shape.a});
                    if (s.kind == StaticItem::Kind::FixedCopper || (s.kind == StaticItem::Kind::Pad && !s.pad_hole))
                        out.back().clearance = ClearanceMeasurement{
                            d, item_origin(b, s.pad_index, s.shape, s.kind == StaticItem::Kind::Pad),
                            common_layer(it.span, s.span)};
                } else if (drill_hit && it.via && drill > 0 && !s.rule_area && s.kind != StaticItem::Kind::Edge &&
                           s.kind != StaticItem::Kind::ViaKeepout && s.kind != StaticItem::Kind::WireKeepout &&
                           s.kind != StaticItem::Kind::MaskKeepout &&
                           dist_point_shape(it.shape.a, s.shape) <
                               drill / 2 + std::max(opt.hole_clearance_um, s.pad_floor) - kTol) {
                    out.push_back({describe(b, "via hole too close to copper", it.net, s.net),
                                   it.net, s.net, it.shape.a});
                }
            });
        }

        // 2. Routed vs Routed (span-aware copper, drill-span, stacked/staggered micro-vias).
        SpatialIndex ridx;
        {
            std::vector<Box> boxes;
            boxes.reserve(items.size());
            for (const auto& it : items) boxes.push_back(it.shape.bbox());
            ridx.build(boxes, 2000);
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            const SpanRItem& a = items[i];
            const double ca = detail::routed_clearance(b, a.net, opt);
            ridx.query(a.shape.bbox().inflated(max_c + 1), [&](int j) {
                if (j <= static_cast<int>(i)) return;
                const SpanRItem& o = items[static_cast<std::size_t>(j)];
                const bool copper_hit = spans_overlap(a.span, o.span);
                const bool drill_hit = spans_overlap(a.drill_span, o.drill_span);
                if (!copper_hit && !drill_hit) return;
                auto hole_gap = [&] {
                    const double base = opt.hole_gap(a.net == o.net);
                    if (!pol_on || !pol->custom_hole_bound) return base;
                    const detail::HoleSpacingScope scope{{a.shape.a, a.shape.r}, {o.shape.a, o.shape.r},
                        std::max(a.drill_span.from, o.drill_span.from), std::min(a.drill_span.to, o.drill_span.to)};
                    return scope.minimum(*pol, a.net == o.net, base, rm);
                };
                if (a.via && o.via && a.net == o.net && a.kind == ViaKind::Micro && o.kind == ViaKind::Micro &&
                    spans_adjacent(a.drill_span, o.drill_span)) return;
                if (drill_hit && a.via && o.via && a.drill > 0 && o.drill > 0 &&
                    norm(a.shape.a - o.shape.a) < hole_pitch(b, a, o) + hole_gap() - kTol) {
                    out.push_back({describe(b, "via holes too close", a.net, o.net), a.net, o.net, a.shape.a});
                    return;
                }
                if (a.net == o.net) {
                    if (copper_hit && a.via && o.via &&
                        norm(a.shape.a - o.shape.a) < a.shape.r + o.shape.r - kTol)
                        out.push_back({describe(b, "overlapping vias", a.net, o.net), a.net, o.net, a.shape.a});
                    return;
                }
                auto hole_hit = [&](const SpanRItem& v, const SpanRItem& other) {
                    if (!v.via || !spans_overlap(v.drill_span, other.span)) return false;
                    const double drill = drill_on(b.vias[static_cast<std::size_t>(v.padstack)], other.span);
                    return drill > 0 && dist_point_shape(v.shape.a, other.shape) < drill / 2 + opt.hole_clearance_um - kTol;
                };
                if (hole_hit(a, o) || hole_hit(o, a)) {
                    out.push_back({describe(b, "via hole too close to copper", a.net, o.net), a.net, o.net, a.shape.a});
                    return;
                }
                if (!copper_hit) return;
                double need = std::max(ca, detail::routed_clearance(b, o.net, opt));
                if (pol_on) {
                    const int l_lo = std::max(a.span.from, o.span.from);
                    const int l_hi = std::min(a.span.to, o.span.to);
                    const DruItemType ta = a.via ? DruItemType::Via : DruItemType::Track;
                    const DruItemType tb = o.via ? DruItemType::Via : DruItemType::Track;
                    need = pol->effective_pair_clearance_span(a.net, o.net, l_lo, l_hi, a.shape, o.shape, need, rm, ta,
                                                              tb);
                }
                const double d = dist_shape_shape(a.shape, o.shape);
                if (too_close(d, need, kTol)) {
                    std::ostringstream ss;
                    ss << "clearance " << d << " um < " << need << " um";
                    out.push_back({describe(b, ss.str(), a.net, o.net), a.net, o.net, a.shape.a,
                                   ClearanceMeasurement{d, o.shape.a, common_layer(a.span, o.span)}});
                }
            });
        }
    }

    // 3. The board already contains only the fixed copper that remains.
    for (const auto& iss : detail::validate_written_via_spans(b, r, opt.hole_gap(true))) {
        if (iss.code == "invalid_padstack") continue;  // Reported when we built the routed items.
        if (iss.net < 0 && iss.code != "invalid_rule") continue;  // Ignore unused library padstacks.
        const bool same_net = iss.code == "via_in_pad" || iss.code == "microvia_stack_forbidden" ||
                              iss.code == "microvia_stagger";
        if (same_net && static_cast<std::size_t>(iss.net) < b.nets.size())
            out.push_back({describe(b, iss.message, iss.net, iss.net), iss.net, iss.net, iss.where});
        else
            out.push_back({iss.message, iss.net, -1, iss.where});
    }

    verify_routed_arcs(b, r, opt, pol, out);
    detail::check_mask_claims(b, r, opt, out);
    if (pol_on && pol->kelvin_active) detail::audit_kelvin_routes(b, r, *pol, &out);
    if (!opt.sense_taps.empty()) detail::audit_sense_taps_board_into_violations(b, r, opt.sense_taps, out);
    return out;
}

// A track can end in a notch at a junction. Only the cap at that end
// counts, not a contact farther back along the same segment.
bool terminal_contact(const Board& b, int net, const NetRoute& route, const RoutedWire& wire, bool start) {
    const std::size_t segment = start ? 1 : wire.pts.size() - 1;
    const Vec2 p = start ? wire.pts.front() : wire.pts.back();
    const Vec2 opposite = start ? wire.pts[1] : wire.pts[segment - 1];
    const Shape cap = Shape::circle(p, wire.width * 0.5);
    for (int pi : b.nets[net].pads)
        for (const auto& cs : b.pads[pi].copper)
            if ((cs.layer < 0 || cs.layer == wire.layer) && shapes_connect(cap, cs.shape)) return true;
    // A short terminal segment can overlap its neighbor at both ends.
    // KiCad credits only the nearer end, and the second end on an exact tie.
    auto nearer = [&](Vec2 a, Vec2 z) {
        auto nearest = [&](Vec2 q) { return std::min(norm(q - a), norm(q - z)); };
        return start ? nearest(p) < nearest(opposite) - kZeroGap : nearest(p) <= nearest(opposite) + kZeroGap;
    };
    auto touches_track = [&](const auto& other, bool same) {
        if (other.layer != wire.layer) return false;
        for (std::size_t k = 1; k < other.pts.size(); ++k) {
            if (same && k == segment) continue;
            const Vec2 a = other.pts[k - 1], z = other.pts[k];
            const double reach = cap.r + other.width * 0.5 - kZeroGap;
            if (dist_point_segment(p, a, z) >= reach) continue;
            if (dist_point_segment(opposite, a, z) >= reach || nearer(a, z)) return true;
        }
        return false;
    };
    for (const auto& w : route.wires)
        if (touches_track(w, &w == &wire)) return true;
    for (const auto& w : b.fixed_wires)
        if (w.net == net && touches_track(w, false)) return true;
    for (const auto& a : route.arcs) {
        if (a.layer != wire.layer) continue;
        KiCadArc arc;
        arc.start_um = a.start;
        arc.mid_um = a.mid;
        arc.end_um = a.end;
        const double reach = cap.r + a.width * 0.5 - kZeroGap;
        if (arc.distance_um(p) < reach && (arc.distance_um(opposite) >= reach || nearer(a.start, a.end))) return true;
    }
    auto touches_via = [&](int ps, Vec2 center, const FixedVia* fixed) {
        if (ps < 0 || ps >= static_cast<int>(b.vias.size())) return false;
        const auto& via = b.vias[ps];
        const LayerSpan span = fixed ? effective_via_span(b, *fixed) : effective_via_span(b, via);
        return span.contains(wire.layer) && norm(p - center) < cap.r + via.diameter * 0.5 - kZeroGap;
    };
    for (const auto& v : route.vias)
        if (touches_via(v.padstack, v.pos, nullptr)) return true;
    for (const auto& v : b.fixed_vias)
        if (v.net == net && touches_via(v.padstack, v.pos, &v)) return true;
    return false;
}

void verify_pad_notches(const Board& b, const RouteResult& r, std::vector<Violation>& out) {
    for (std::size_t ni = 0; ni < std::min(b.nets.size(), r.nets.size()); ++ni) {
        const auto& route = r.nets[ni];
        if (route.wires.empty()) continue;
        for (int pi : b.nets[ni].pads) {
            const auto& pad = b.pads[pi];
            for (const auto& cs : pad.copper) {
                const auto& pts = cs.shape.pts;
                if (pts.size() < 4) continue;
                bool left = false, right = false;
                for (std::size_t i = 0; i < pts.size(); ++i) {
                    const Vec2 v = pts[(i + 1) % pts.size()];
                    const double turn = cross(v - pts[i], pts[(i + 2) % pts.size()] - v);
                    left |= turn > 0;
                    right |= turn < 0;
                }
                if (!left || !right) continue;
                const Box bounds = cs.shape.bbox();
                for (const auto& w : route.wires) {
                    if (w.pts.size() < 2 || (cs.layer >= 0 && cs.layer != w.layer)) continue;
                    const auto check = [&](bool start) {
                        const Vec2 p = start ? w.pts.front() : w.pts.back();
                        if (!bounds.contains(p) || !in_pad_notch(p, cs.shape)) return;
                        const int net = static_cast<int>(ni);
                        if (!terminal_contact(b, net, route, w, start))
                            out.push_back({"track_dangling in notch of " + pad.ref + "-" + pad.pin, net, net, p});
                    };
                    check(true);
                    check(false);
                }
            }
        }
    }
}
}  // namespace

std::vector<Violation> verify_routes(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    if (!opt.protected_areas.empty()) {
        Board protected_board = b;
        apply_protected_areas(protected_board, opt.protected_areas);
        RouterOptions clean = opt;
        clean.protected_areas.clear();
        return verify_routes(protected_board, r, clean);
    }
    // Existing copper the result removed (incremental routing) is not on the board any more.
    if (!r.fixed_wire_removed.empty() || !r.fixed_via_removed.empty())
        return detail::verify_routes_raw(detail::board_as_written(b, r), r, detail::with_margin(opt));
    return detail::verify_routes_raw(b, r, detail::with_margin(opt));
}

FabRuleCheck check_fab_rules(const Board& board, const RouteResult& result, const RouterOptions& opt) {
    FabRuleCheck check;
    if (opt.escalation.mode != EscalationMode::Disclosed) return check;
    check.requested = opt.escalation.fab_tier;
    check.escalated_nets = result.escalated_nets;
    check.disclosure_json = result.escalation_report_json;
    RouterOptions strict = opt;
    strict.escalation = {};
    for (const Violation& v : verify_routes(board, result, strict))
        check.original_findings.push_back(v.what);
    if (result.used_fab_floor_escalation) {
        for (const Violation& v : verify_routes(board, result, opt))
            check.disclosed_findings.push_back(v.what);
    }
    return check;
}

detail::StaticChecker::StaticChecker(const Board& b, const RouterOptions& opt, const PolicyContext* policy)
    : b_(b), opt_(opt), statics_(build_static_items(b, opt)),
      edge_windows_(opt.edge_pad_windows ? edge_pad_outline_windows(b, opt.edge_clearance_um)
                                         : std::vector<EdgePadOutlineWindow>{}),
      sidx_(new SpatialIndex) {
    if (policy) {
        policy_ptr_ = policy;
    } else if (opt.dru_engine || !opt.layer_cost_multipliers.empty() || !opt.net_layer_restrictions.empty() ||
               !opt.keep_away_rules.empty() || !opt.no_neckdown_classes.empty() ||
               std::any_of(b.layers.begin(), b.layers.end(), [](const Layer& layer) { return layer.power; })) {
        owned_policy_ = std::make_unique<PolicyContext>(PolicyContext::build(b, opt));
        policy_ptr_ = owned_policy_.get();
    }
    std::vector<Box> boxes;
    for (const auto& s : statics_) boxes.push_back(s.shape.bbox());
    sidx_->build(boxes, 2000);
    max_c_ = opt.edge_clearance_um;
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c_ = std::max(max_c_, net_clearance(b, int(i), opt));
    for (const auto& s : statics_) max_c_ = std::max({max_c_, s.clearance, s.mask_via_clearance});
    max_c_ = std::max(max_c_, b.default_clearance);
    // Hole rules can reach further than copper clearances.
    double max_drill = 0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c_ = std::max({max_c_, opt.hole_clearance_um + max_drill / 2, opt.hole_gap(false) + max_drill});
    for (const auto& s : statics_)
        if (s.pad_floor > 0) max_c_ = std::max(max_c_, s.clearance + max_drill / 2);
    if (policy_ptr_ && policy_ptr_->active) {
        max_c_ = std::max(max_c_, std::max(policy_ptr_->global_max_hard_ka, policy_ptr_->global_max_dru_clearance) +
                                      opt.clearance_margin_um);
    }
}

detail::StaticChecker::~StaticChecker() { delete sidx_; }

void detail::StaticChecker::check(int net, int layer, bool via, const Shape& shape, double drill,
                                  std::vector<Violation>& out, std::vector<ClearanceHit>* hits) const {
    constexpr double kTol = 1e-3;  // 1 nm
    const Board& b = b_;
    const RouterOptions& opt = opt_;
    const PolicyContext* pol = policy_ptr_;
    const bool pol_on = pol && pol->active;
    double c = net_clearance(b, net, opt);
    Box q = shape.bbox().inflated(max_c_ + 1);
    // outline containment
    if (!b.boundaries.empty()) {
        Vec2 probe = shape.a;
        if ((!b.inside_outline(probe) || (shape.kind == Shape::Kind::Capsule && !b.inside_outline(shape.b))) &&
            (edge_windows_.empty() || !shape_outline_ok_with_windows(b, edge_windows_, net, layer, via, shape))) {
            if (hits) hits->push_back({nullptr, "outside_outline", -b.dist_to_outline(probe) - shape.r, opt.edge_clearance_um});
            out.push_back({describe(b, "copper outside board outline", net, -1), net, -1, probe});
        }
    }
    if (pol_on) {
        if (!via && layer >= 0 && !pol->is_layer_allowed(net, layer)) {
            out.push_back({describe(b, "wire on forbidden layer", net, -1), net, -1, shape.a});
        }
        if (via && pol->net_layers_active && pol->allowed_layer_count(net) < 2) {
            out.push_back({describe(b, "via on net restricted to a single layer", net, -1), net, -1, shape.a});
        }
        if (pol->dru_active) {
            std::string dru_reason;
            if (via) {
                const int l0 = layer >= 0 ? layer : 0;
                const int l1 = layer >= 0 ? layer : std::max(0, static_cast<int>(b.layers.size()) - 1);
                if (!pol->check_dru_via(net, shape.a, shape.r * 2.0, drill, l0, l1, ViaKind::Through,
                                        opt.clearance_margin_um, &dru_reason)) {
                    out.push_back({describe(b, dru_reason, net, -1), net, -1, shape.a});
                }
            } else if (layer >= 0) {
                const Vec2 sa = shape.a;
                const Vec2 sb = shape.kind == Shape::Kind::Capsule ? shape.b : shape.a;
                if (!pol->check_dru_segment(net, layer, sa, sb, shape.r * 2.0, opt.clearance_margin_um, &dru_reason)) {
                    out.push_back({describe(b, dru_reason, net, -1), net, -1, sa});
                }
            }
        }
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
                need = s.rule_area ? s.clearance : c;
                break;
            case StaticItem::Kind::WireKeepout:
                if (via) return;  // vias may pass through a wire keepout
                need = s.rule_area ? s.clearance : c;
                break;
            case StaticItem::Kind::ViaKeepout:
                if (!via) return;
                need = s.rule_area ? s.clearance : c;
                break;
            case StaticItem::Kind::MaskKeepout:
                if (s.net == net && s.net >= 0) return;
                need = via ? std::max(s.clearance, s.mask_via_clearance) : s.clearance;
                break;
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper: {
                const bool same_net = s.net == net;
                const detail::HoleSpacingScope scope{{shape.a, shape.r}, {s.shape.a, s.via_radius},
                    layer >= 0 ? layer : s.drill_first, layer >= 0 ? layer : s.drill_last};
                const double eff_h2h = pol_on && via && drill > 0 && s.drill > 0
                    ? scope.minimum(*pol, same_net, opt.hole_gap(same_net), opt.clearance_margin_um)
                    : opt.hole_gap(same_net);
                // new via hole vs an existing via hole: hole-to-hole applies to any nets
                if (via && drill > 0 && s.drill > 0 && norm(shape.a - s.shape.a) < (drill + s.drill) / 2 + eff_h2h - kTol) {
                    if (hits) hits->push_back({&s, "hole_to_hole", norm(shape.a - s.shape.a) - (drill + s.drill) / 2, eff_h2h});
                    out.push_back({describe(b, "via holes too close", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.pad_hole && via && drill > 0 &&
                    dist_point_shape(shape.a, s.shape) < drill / 2 + eff_h2h - kTol) {
                    if (hits) hits->push_back({&s, "hole_to_hole", dist_point_shape(shape.a, s.shape) - drill / 2, eff_h2h});
                    out.push_back({describe(b, "via hole too close to pad hole", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.net == net && s.net >= 0) {
                    // same net: only forbid drilling a via through a multi-layer pad/via
                    if (via && s.multilayer && dist_shape_shape(shape, s.shape) < kTol) {
                        if (hits) hits->push_back({&s, "drill_overlap", dist_shape_shape(shape, s.shape), kTol});
                        out.push_back({describe(b, detail::via_on_pad_reason(b), net, s.net), net, s.net, shape.a});
                    }
                    return;
                }
                need = std::max(c, s.clearance);
                if (pol_on) {
                    const int nl = static_cast<int>(b.layers.size());
                    const int l_lo = layer >= 0 ? layer : (s.layer >= 0 ? s.layer : 0);
                    const int l_hi = layer >= 0 ? layer : (s.layer >= 0 ? s.layer : std::max(0, nl - 1));
                    const DruItemType ta = via ? DruItemType::Via : DruItemType::Track;
                    const DruItemType tb = detail::static_item_dru_type(
                        s.kind, s.multilayer, s.is_fixed_via, s.drill, s.pad_hole);
                    need = pol->effective_pair_clearance_span(net, s.net, l_lo, l_hi, shape, s.shape, need,
                                                              opt.clearance_margin_um, ta, tb);
                }
                break;
            }
        }
        double d = dist_shape_shape(shape, s.shape);
        if (too_close(d, need, kTol)) {
            if (!edge_windows_.empty() && s.kind == StaticItem::Kind::Edge && !s.is_cutout &&
                edge_window_exempts(edge_windows_, net, layer, via, shape, s.shape.a, s.shape.b, opt.edge_clearance_um))
                return;
            if (hits) hits->push_back({&s, d <= kZeroGap ? "contact" : "clearance", d, need});
            std::ostringstream ss;
            ss << "clearance " << d << " um < " << need << " um";
            out.push_back({describe(b, ss.str(), net, s.net), net, s.net, shape.a});
            if (s.kind == StaticItem::Kind::FixedCopper || (s.kind == StaticItem::Kind::Pad && !s.pad_hole))
                out.back().clearance = ClearanceMeasurement{
                    d, item_origin(b, s.pad_index, s.shape, s.kind == StaticItem::Kind::Pad),
                    layer >= 0 ? layer : s.layer};
        } else if (via && drill > 0 && !s.rule_area && s.kind != StaticItem::Kind::Edge && s.kind != StaticItem::Kind::ViaKeepout &&
                   s.kind != StaticItem::Kind::WireKeepout && s.kind != StaticItem::Kind::MaskKeepout) {
            const int eff_l = layer >= 0 ? layer : (s.layer >= 0 ? s.layer : 0);
            const double eff_hc = pol_on
                                      ? pol->dru_hole_clearance(net, eff_l, shape.a,
                                                                std::max(opt.hole_clearance_um, s.pad_floor),
                                                                opt.clearance_margin_um)
                                      : std::max(opt.hole_clearance_um, s.pad_floor);
            if (dist_point_shape(shape.a, s.shape) < drill / 2 + eff_hc - kTol) {
                if (hits) hits->push_back({&s, "hole_to_copper", dist_point_shape(shape.a, s.shape) - drill / 2, eff_hc});
                out.push_back({describe(b, "via hole too close to copper", net, s.net), net, s.net, shape.a});
            }
        }
    });
}

namespace {

std::vector<Violation> verify_routes_through_impl(const Board& b, const RouteResult& r, const RouterOptions& opt,
                                                  const detail::PolicyContext& pol) {
    const bool pol_on = pol.active;
    const double rm = detail::routed_margin(b, opt);

    constexpr double kTol = 1e-3;  // 1 nm
    std::vector<Violation> out;
    std::vector<RItem> items;
    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        const Net& bn = b.nets[ni];
        for (const auto& w : nr.wires) {
            if (pol_on && pol.is_neckdown_forbidden(static_cast<int>(ni))) {
                const double base_w = bn.width > 0.0 ? bn.width : b.default_width;
                const double req_w = pol.layer_width(static_cast<int>(ni), w.layer, base_w);
                if (w.width + kTol < req_w) {
                    std::ostringstream ss;
                    ss << "neckdown forbidden on class: width " << w.width << " um < " << req_w << " um";
                    out.push_back({describe(b, ss.str(), static_cast<int>(ni), -1), static_cast<int>(ni), -1,
                                   w.pts.empty() ? Vec2{} : w.pts.front()});
                }
            } else if (r.used_fab_floor_escalation && opt.escalation.mode == EscalationMode::StrictSizes) {
                const double base_w = bn.width > 0.0 ? bn.width : b.default_width;
                const double strict_min = bn.min_width > 0.0 ? bn.min_width : std::min(base_w, b.default_width);
                if (strict_min > 0.0 && w.width + kTol < strict_min) {
                    std::ostringstream ss;
                    ss << "track width " << w.width << " um < strict size floor " << strict_min << " um";
                    out.push_back({describe(b, ss.str(), static_cast<int>(ni), -1), static_cast<int>(ni), -1,
                                   w.pts.empty() ? Vec2{} : w.pts.front()});
                }
            }
            if (w.pts.size() == 1) items.push_back({int(ni), w.layer, false, Shape::capsule(w.pts[0], w.pts[0], w.width / 2)});
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                items.push_back({int(ni), w.layer, false, Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2)});
        }
        for (const auto& v : nr.vias) {
            bool known = v.padstack >= 0 && v.padstack < int(b.vias.size());
            double d = known ? b.vias[v.padstack].diameter : 0;
            double dr = known ? b.vias[v.padstack].drill : 0;
            items.push_back({int(ni), -1, true, Shape::circle(v.pos, d / 2), dr});
        }
    }
    if (items.empty() && !has_any_routed_arcs(r)) return out;
    if (items.empty()) {
        verify_routed_arcs(b, r, opt, pol_on ? &pol : nullptr, out);
        detail::check_mask_claims(b, r, opt, out);
        if (pol_on && pol.kelvin_active) detail::audit_kelvin_routes(b, r, pol, &out);
        if (!opt.sense_taps.empty()) detail::audit_sense_taps_board_into_violations(b, r, opt.sense_taps, out);
        return out;
    }

    const detail::StaticChecker statics(b, opt, pol_on ? &pol : nullptr);
    for (const auto& it : items) statics.check(it.net, it.layer, it.via, it.shape, it.drill, out);
    double max_c = opt.edge_clearance_um;
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c = std::max(max_c, detail::net_clearance(b, int(i), opt));
    max_c = std::max(max_c, b.default_clearance);
    double max_drill = 0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c = std::max({max_c, opt.hole_clearance_um + max_drill / 2, opt.hole_gap(false) + max_drill});
    if (pol_on) {
        max_c = std::max(max_c, std::max(pol.global_max_hard_ka, pol.global_max_dru_clearance) + opt.clearance_margin_um);
    }

    // routed vs routed
    SpatialIndex ridx;
    {
        std::vector<Box> boxes;
        for (const auto& it : items) boxes.push_back(it.shape.bbox());
        ridx.build(boxes, 2000);
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        const RItem& a = items[i];
        double ca = detail::routed_clearance(b, a.net, opt);
        ridx.query(a.shape.bbox().inflated(max_c + 1), [&](int j) {
            if (j <= static_cast<int>(i)) return;
            const RItem& o = items[j];
            if (a.layer >= 0 && o.layer >= 0 && a.layer != o.layer) return;
            if (a.via && o.via && a.drill > 0 && o.drill > 0) {
                const bool same_net = a.net == o.net;
                const detail::HoleSpacingScope scope{{a.shape.a, a.shape.r}, {o.shape.a, o.shape.r}};
                const double h2h = pol_on ? scope.minimum(pol, same_net, opt.hole_gap(same_net), rm)
                                          : opt.hole_gap(same_net);
                if (norm(a.shape.a - o.shape.a) < (a.drill + o.drill) / 2 + h2h - kTol) {
                    out.push_back({describe(b, "via holes too close", a.net, o.net), a.net, o.net, a.shape.a});
                    return;
                }
            }
            if (a.net == o.net) {
                if (a.via && o.via && norm(a.shape.a - o.shape.a) < a.shape.r + o.shape.r - kTol)
                    out.push_back({describe(b, "overlapping vias", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            auto hole_hit = [&](const RItem& v, const RItem& other) {
                if (!v.via || v.drill <= 0) return false;
                const int eff_l = other.layer >= 0 ? other.layer : 0;
                const double hc = pol_on ? pol.dru_hole_clearance(v.net, eff_l, v.shape.a, opt.hole_clearance_um, rm)
                                         : opt.hole_clearance_um;
                return dist_point_shape(v.shape.a, other.shape) < v.drill / 2 + hc - kTol;
            };
            if (hole_hit(a, o) || hole_hit(o, a)) {
                out.push_back({describe(b, "via hole too close to copper", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            double need = std::max(ca, detail::routed_clearance(b, o.net, opt));
            if (pol_on) {
                const int nl = static_cast<int>(b.layers.size());
                const int l_lo = a.layer >= 0 ? a.layer : (o.layer >= 0 ? o.layer : 0);
                const int l_hi = a.layer >= 0 ? a.layer : (o.layer >= 0 ? o.layer : std::max(0, nl - 1));
                const DruItemType ta = a.via ? DruItemType::Via : DruItemType::Track;
                const DruItemType tb = o.via ? DruItemType::Via : DruItemType::Track;
                need = pol.effective_pair_clearance_span(a.net, o.net, l_lo, l_hi, a.shape, o.shape, need, rm, ta, tb);
            }
            double d = dist_shape_shape(a.shape, o.shape);
            if (too_close(d, need, kTol)) {
                std::ostringstream ss;
                ss << "clearance " << d << " um < " << need << " um";
                out.push_back({describe(b, ss.str(), a.net, o.net), a.net, o.net, a.shape.a,
                               ClearanceMeasurement{d, o.shape.a, a.layer >= 0 ? a.layer : o.layer}});
            }
        });
    }
    verify_routed_arcs(b, r, opt, pol_on ? &pol : nullptr, out);
    detail::check_mask_claims(b, r, opt, out);
    if (pol_on && pol.kelvin_active) detail::audit_kelvin_routes(b, r, pol, &out);
    if (!opt.sense_taps.empty()) detail::audit_sense_taps_board_into_violations(b, r, opt.sense_taps, out);
    return out;
}

}  // namespace

std::vector<Violation> detail::verify_routes_raw(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    auto finish = [&](std::vector<Violation> out) {
        verify_pad_notches(b, r, out);
        return out;
    };
    // Disclosed recovery ladder: if this result used disclosed fab-floor escalation and caller
    // opted into Disclosed mode, verify escalated nets against their disclosed fab floors while
    // keeping non-escalated nets strictly at original board/DRU rules.
    const EscalatedNetFloorMap esc_floors = build_escalated_floors_from_result(b, r, opt);
    if (!esc_floors.empty()) {
        Board eb = b;
        RouterOptions eopt = opt;
        double min_esc_c = eopt.min_clearance_um;
        for (auto& bn : eb.nets) {
            auto it = esc_floors.find(bn.name);
            if (it == esc_floors.end()) {
                bn.clearance = std::max(bn.clearance > 0.0 ? bn.clearance : eb.default_clearance, opt.min_clearance_um);
            } else {
                if (it->second.width_um > 0.0) {
                    bn.width = std::min(bn.width > 0.0 ? bn.width : eb.default_width, it->second.width_um);
                    bn.min_width = std::min(bn.min_width > 0.0 ? bn.min_width : bn.width, bn.width);
                }
                if (it->second.clearance_um > 0.0) {
                    bn.clearance = std::min(bn.clearance > 0.0 ? bn.clearance : eb.default_clearance,
                                            it->second.clearance_um);
                    min_esc_c = std::min(min_esc_c, bn.clearance);
                }
            }
        }
        eopt.min_clearance_um = min_esc_c;
        const PolicyContext epol = PolicyContext::build(eb, eopt, &esc_floors);
        if (!is_through_only_board(eb)) return finish(verify_routes_span_aware(eb, r, eopt, &epol));
        RouteResult r_view = r;
        r_view.used_fab_floor_escalation = false;
        r_view.escalated_nets.clear();
        return finish(verify_routes_through_impl(eb, r_view, eopt, epol));
    }

    // Fast path: when all vias are default full-stackup through vias and no ViaSpanRules are
    // enabled, run the original through-via verifier untouched (zero overhead, 100% identical).
    if (!is_through_only_board(b)) return finish(verify_routes_span_aware(b, r, opt));

    const PolicyContext pol = PolicyContext::build(b, opt);
    return finish(verify_routes_through_impl(b, r, opt, pol));
}

std::vector<detail::MaskClaim> detail::contested_mask_claims(const Board& b, const RouteResult& r,
                                                              const RouterOptions& opt, bool fixed_owners) {
    constexpr double kTol = 1e-3;  // 1 nm
    std::vector<MaskClaim> claims;
    for (std::size_t ki = 0; ki < b.keepouts.size(); ++ki) {
        const Keepout& ko = b.keepouts[ki];
        if (ko.kind != Keepout::Kind::Mask || !ko.claimable) continue;
        // Copper on the aperture's face within the mask-to-copper reach touches it. A via has
        // copper on every layer; an untented one also has its own opening, which reaches as
        // far as the mask web (Keepout::via_clearance).
        const double reach = std::max(0.0, ko.clearance) + opt.clearance_margin_um;
        const double via_reach = std::max(reach, ko.via_clearance + opt.clearance_margin_um);
        const Box box = ko.shape.bbox().inflated(via_reach + 1);
        auto touches = [&](int layer, const Shape& s, bool via, LayerSpan vspan = {-1, -1}) {
            if (!via && layer >= 0 && ko.layer >= 0 && layer != ko.layer) return false;
            if (via && ko.layer >= 0 && !via_touches_layer(vspan, ko.layer)) return false;
            const Box sb = s.bbox();
            if (sb.x1 < box.x0 || sb.x0 > box.x1 || sb.y1 < box.y0 || sb.y0 > box.y1) return false;
            return too_close(dist_shape_shape(s, ko.shape), via ? via_reach : reach, kTol);
        };
        // DSN fixed wires and routed wires can both be a single copper dot.
        auto wire_contact = [&](const auto& w, Vec2& at) {
            for (std::size_t k = 0; k < w.pts.size(); ++k) {
                if (k + 1 == w.pts.size() && k != 0) break;
                const Vec2 a = w.pts[k], end = w.pts.size() == 1 ? a : w.pts[k + 1];
                if (touches(w.layer, Shape::capsule(a, end, w.width / 2), false)) {
                    at = a;
                    return true;
                }
            }
            return false;
        };
        auto via_radius = [&](int padstack) {
            return padstack >= 0 && padstack < static_cast<int>(b.vias.size()) ? b.vias[padstack].diameter / 2 : 0.0;
        };
        // Existing copper claims first: it cannot be rolled back.
        std::map<int, bool> existing;
        for (const auto& w : b.fixed_wires) {
            Vec2 at;
            if (w.net >= 0 && wire_contact(w, at)) existing[w.net] = true;
        }
        for (const auto& v : b.fixed_vias)
            if (v.net >= 0 && touches(-1, Shape::circle(v.pos, via_radius(v.padstack)), true, effective_via_span(b, v)))
                existing[v.net] = true;
        std::map<int, Vec2> routed;  // net -> where it first touches
        for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
            const NetRoute& nr = r.nets[ni];
            Vec2 at;
            bool hit = std::any_of(nr.wires.begin(), nr.wires.end(), [&](const auto& w) { return wire_contact(w, at); });
            for (std::size_t k = 0; !hit && k < nr.arcs.size(); ++k) {
                const RoutedArc& a = nr.arcs[k];
                if (ko.layer >= 0 && a.layer != ko.layer) continue;
                KiCadArc ka;
                ka.start_um = a.start;
                ka.mid_um = a.mid;
                ka.end_um = a.end;
                ka.width_um = a.width;
                const double d = std::max(0.0, ka.distance_to_shape_um(ko.shape) - a.width * 0.5);
                if (too_close(d, reach, kTol)) {
                    hit = true;
                    at = a.mid;
                }
            }
            for (std::size_t k = 0; !hit && k < nr.vias.size(); ++k) {
                const int ps = nr.vias[k].padstack;
                const LayerSpan vspan = (ps >= 0 && static_cast<std::size_t>(ps) < b.vias.size())
                                            ? effective_via_span(b, b.vias[static_cast<std::size_t>(ps)])
                                            : LayerSpan{-1, -1};
                if (touches(-1, Shape::circle(nr.vias[k].pos, via_radius(ps)), true, vspan)) {
                    hit = true;
                    at = nr.vias[k].pos;
                }
            }
            if (hit) routed.emplace(static_cast<int>(ni), at);
        }
        if (fixed_owners && !existing.empty() && routed.empty()) {
            claims.push_back({ki, existing.begin()->first, {}});
            continue;
        }
        if (routed.size() + existing.size() < 2) continue;
        // The claimant kept: existing copper's net, else the routed net with the most routed
        // connections (ties: the lower index). Both orders are fixed, so the outcome is too.
        int keep = -1;
        if (!existing.empty()) {
            keep = existing.begin()->first;
        } else {
            for (const auto& entry : routed) {
                const int net = entry.first;
                if (keep < 0 || r.nets[net].connections_routed > r.nets[keep].connections_routed) keep = net;
            }
        }
        MaskClaim c{ki, keep, {}};
        for (const auto& [net, at] : routed)
            if (net != keep) c.extra.push_back({net, at});
        if (!c.extra.empty()) claims.push_back(std::move(c));
    }
    return claims;
}

void detail::check_mask_claims(const Board& b, const RouteResult& r, const RouterOptions& opt, std::vector<Violation>& out) {
    for (const MaskClaim& c : contested_mask_claims(b, r, opt)) {
        const Keepout& ko = b.keepouts[c.keepout];
        for (const auto& [net, at] : c.extra) {
            std::ostringstream ss;
            ss << "solder-mask aperture " << (ko.name.empty() ? std::string("<unnamed>") : ko.name)
               << " already claimed by net " << b.nets[c.keep].name;
            out.push_back({describe(b, ss.str(), net, -1), net, -1, at});
        }
    }
}

}  // namespace kr
