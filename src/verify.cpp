// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Exact clearance verifier for routed copper. Independent of the grid model so it
// can catch router bugs; KiCad's DRC remains the final authority.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>

#include "kr/router.hpp"
#include "kr/via_spans.hpp"
#include "existing.hpp"
#include "obstacles.hpp"

namespace kr {

using detail::SpatialIndex;
using detail::StaticItem;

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

// Span-aware static and routed items used only when a board declares partial-span vias or
// active ViaSpanRules. Legacy through-via-only boards bypass all of this with zero overhead.
struct SpanStaticItem {
    StaticItem::Kind kind = StaticItem::Kind::Pad;
    LayerSpan span;
    int net = -1;
    double clearance = 0;
    bool multilayer = false;
    double drill = 0;
    Shape shape;
    double mask_via_clearance = 0;
    double pad_floor = 0;
    bool pad_hole = false;
    int pad_index = -1;
    bool is_fixed_via = false;
    ViaKind via_kind = ViaKind::Through;
    double fixed_via_drill = 0;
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

void effective_micro_limits(const Board& b, int net, LayerSpan sa, LayerSpan sb,
                            bool& allow_stack, int& max_stack, double& min_stagger) {
    const int nl = static_cast<int>(b.layers.size());
    const std::string nc =
        (net >= 0 && static_cast<std::size_t>(net) < b.nets.size())
            ? b.nets[static_cast<std::size_t>(net)].class_name
            : std::string{};
    const DrillPairRule* ra = match_drill_pair(b.via_span_rules, ViaKind::Micro, sa, nc, nl);
    const DrillPairRule* rb = match_drill_pair(b.via_span_rules, ViaKind::Micro, sb, nc, nl);
    allow_stack = b.via_span_rules.allow_stacked_microvias;
    max_stack = b.via_span_rules.max_stacked_microvias;
    min_stagger = b.via_span_rules.min_stagger_um;
    for (const DrillPairRule* r : {ra, rb}) {
        if (!r) continue;
        allow_stack = allow_stack && r->allow_stacked;
        max_stack = std::min(max_stack, r->max_stacked_microvias);
        min_stagger = std::max(min_stagger, r->min_stagger_um);
    }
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
            it.multilayer = count > 1;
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
        it.clearance = std::max(it.clearance, opt.hole_clearance_um);
        for (const auto& hole : pad.holes) {
            it.shape = hole;
            items.push_back(it);
        }
    }
    for (const auto& ko : b.keepouts) {
        if (ko.kind == Keepout::Kind::Mask && ko.claimable) continue;
        SpanStaticItem it;
        it.kind = ko.kind == Keepout::Kind::Via    ? StaticItem::Kind::ViaKeepout
                  : ko.kind == Keepout::Kind::Wire ? StaticItem::Kind::WireKeepout
                  : ko.kind == Keepout::Kind::Mask ? StaticItem::Kind::MaskKeepout
                  : ko.allowed_net >= 0            ? StaticItem::Kind::FixedCopper
                                                   : StaticItem::Kind::Keepout;
        it.span = layer_to_span(ko.layer);
        it.net = ko.allowed_net;
        if (ko.kind == Keepout::Kind::Mask) {
            it.mask_via_clearance = std::max(ko.via_clearance, ko.clearance) + opt.clearance_margin_um;
            it.clearance = std::max(0.0, ko.clearance) + opt.clearance_margin_um;
        } else if (it.net >= 0) {
            it.clearance = detail::net_clearance(b, it.net, opt);
        }
        it.shape = ko.shape;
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
        const LayerSpan feff = (v.layer_from >= 0 || v.layer_to >= 0) ? fraw : effective_via_span(b, vp);
        const ViaKind fkind = resolve_via_kind(b, v);
        SpanStaticItem it;
        it.kind = StaticItem::Kind::FixedCopper;
        it.span = feff.valid(nl) ? feff : fraw;
        it.net = v.net;
        it.clearance = detail::net_clearance(b, v.net, opt);
        it.multilayer = true;
        it.is_fixed_via = true;
        it.via_kind = fkind;
        it.fixed_via_drill = vp.drill;
        it.shape = Shape::circle(v.pos, vp.diameter / 2);
        items.push_back(it);
        if (vp.drill > 0) {
            it.span = fraw;
            it.shape = Shape::circle(v.pos, vp.drill / 2);
            it.clearance = opt.hole_clearance_um;
            it.drill = vp.drill;
            items.push_back(it);
        }
    }
    for (const auto& poly : b.boundaries)
        for (std::size_t i = 0; i < poly.size(); ++i) {
            SpanStaticItem it;
            it.kind = StaticItem::Kind::Edge;
            it.span = all_layers;
            it.net = -1;
            it.clearance = opt.edge_clearance_um;
            it.shape = Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0);
            items.push_back(std::move(it));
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

std::vector<Violation> verify_routes_span_aware(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    constexpr double kTol = 1e-3;  // 1 nm
    const int nl = static_cast<int>(b.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    std::vector<Violation> out;
    std::vector<SpanRItem> items;

    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        for (const auto& w : nr.wires) {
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
            items.push_back({static_cast<int>(ni), eff_sp.valid(nl) ? eff_sp : all_layers,
                             raw_sp.valid(nl) ? raw_sp : all_layers, true, vp.kind, v.padstack,
                             Shape::circle(v.pos, vp.diameter / 2), vp.drill, vp.plugged_or_capped});
        }
    }

    const double align_tol = std::max(kTol, b.via_span_rules.stack_alignment_tol_um);
    double max_stagger = b.via_span_rules.min_stagger_um;
    for (const auto& dp : b.via_span_rules.drill_pairs) max_stagger = std::max(max_stagger, dp.min_stagger_um);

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
        for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
        max_c = std::max({max_c, opt.hole_clearance_um + max_drill / 2, opt.hole_to_hole_um + max_drill, max_stagger});
        for (const auto& s : statics)
            if (s.pad_floor > 0) max_c = std::max(max_c, s.clearance + max_drill / 2);

        // 1. Routed vs Static (span-aware copper, drill-span, stacked/staggered micro-via, via-in-pad).
        for (const auto& it : items) {
            const double c = detail::net_clearance(b, it.net, opt);
            if (!b.boundaries.empty()) {
                const Vec2 probe = it.shape.a;
                if (!b.inside_outline(probe) ||
                    (it.shape.kind == Shape::Kind::Capsule && !b.inside_outline(it.shape.b)))
                    out.push_back({describe(b, "copper outside board outline", it.net, -1), it.net, -1, probe});
            }
            std::set<int> checked_pads;
            const Box q = it.shape.bbox().inflated(max_c + 1);
            sidx.query(q, [&](int si) {
                const SpanStaticItem& s = statics[static_cast<std::size_t>(si)];
                const bool copper_hit = spans_overlap(it.span, s.span);
                const bool drill_hit = spans_overlap(it.drill_span, s.span);
                if (!copper_hit && !drill_hit) return;
                double need = 0;
                switch (s.kind) {
                    case StaticItem::Kind::Edge:
                        need = opt.edge_clearance_um;
                        break;
                    case StaticItem::Kind::Keepout:
                        need = c;
                        break;
                    case StaticItem::Kind::WireKeepout:
                        if (it.via) return;
                        need = c;
                        break;
                    case StaticItem::Kind::ViaKeepout:
                        if (!it.via) return;
                        need = c;
                        break;
                    case StaticItem::Kind::MaskKeepout:
                        if (!copper_hit || (s.net == it.net && s.net >= 0)) return;
                        need = it.via ? std::max(s.clearance, s.mask_via_clearance) : s.clearance;
                        break;
                    case StaticItem::Kind::Pad:
                    case StaticItem::Kind::FixedCopper:
                        // Same-net adjacent micro-via against fixed micro-via: check stack/stagger once on copper item.
                        if (it.via && s.is_fixed_via && it.net == s.net && it.kind == ViaKind::Micro &&
                            s.via_kind == ViaKind::Micro && spans_adjacent(it.drill_span, s.span)) {
                            if (s.drill > 0) return;  // copper item handles the pair once
                            bool allow_stack = true;
                            int max_stack = 2;
                            double min_stagger = 0.0;
                            effective_micro_limits(b, it.net, it.drill_span, s.span, allow_stack, max_stack, min_stagger);
                            const double dist = norm(it.shape.a - s.shape.a);
                            if (dist <= align_tol) {
                                if (!allow_stack || max_stack < 2)
                                    out.push_back({describe(b, "stacked micro-vias forbidden", it.net, s.net),
                                                   it.net, s.net, it.shape.a});
                            } else {
                                const double drill_req =
                                    (it.drill > 0.0 && s.fixed_via_drill > 0.0)
                                        ? (it.drill + s.fixed_via_drill) / 2.0 + opt.hole_to_hole_um
                                        : 0.0;
                                const double req = std::max({min_stagger, it.shape.r + s.shape.r, drill_req});
                                if (dist < req - kTol)
                                    out.push_back({describe(b, "staggered micro-vias too close", it.net, s.net),
                                                   it.net, s.net, it.shape.a});
                            }
                            return;
                        }
                        if (drill_hit && it.via && it.drill > 0 && s.drill > 0 &&
                            norm(it.shape.a - s.shape.a) < (it.drill + s.drill) / 2 + opt.hole_to_hole_um - kTol) {
                            out.push_back({describe(b, "via holes too close", it.net, s.net), it.net, s.net, it.shape.a});
                            return;
                        }
                        if (drill_hit && s.pad_hole && it.via && it.drill > 0 &&
                            dist_point_shape(it.shape.a, s.shape) < it.drill / 2 + opt.hole_to_hole_um - kTol) {
                            out.push_back({describe(b, "via hole too close to pad hole", it.net, s.net),
                                           it.net, s.net, it.shape.a});
                            return;
                        }
                        if (s.net == it.net && s.net >= 0) {
                            if (copper_hit && it.via && s.kind == StaticItem::Kind::Pad && s.pad_index >= 0 &&
                                b.via_span_rules.via_in_pad.active()) {
                                const double drill_r = it.drill > 0 ? it.drill / 2.0 : 0.0;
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
                            if (it.via && s.multilayer && !s.is_fixed_via && dist_shape_shape(it.shape, s.shape) < kTol)
                                out.push_back({describe(b, "via drilled into a through-hole pad", it.net, s.net),
                                               it.net, s.net, it.shape.a});
                            else if (it.via && s.is_fixed_via && s.drill == 0 &&
                                     dist_shape_shape(it.shape, s.shape) < kTol)
                                out.push_back({describe(b, "overlapping vias", it.net, s.net),
                                               it.net, s.net, it.shape.a});
                            return;
                        }
                        need = std::max(c, s.clearance);
                        break;
                }
                const bool check_copper =
                    copper_hit || s.kind == StaticItem::Kind::Edge || s.kind == StaticItem::Kind::ViaKeepout ||
                    s.kind == StaticItem::Kind::Keepout;
                const Shape& check_shape =
                    (!copper_hit && it.via) ? Shape::circle(it.shape.a, it.drill / 2) : it.shape;
                const double d = check_copper ? dist_shape_shape(check_shape, s.shape) : 1e300;
                if (check_copper && too_close(d, need, kTol)) {
                    std::ostringstream ss;
                    ss << "clearance " << d << " um < " << need << " um";
                    out.push_back({describe(b, ss.str(), it.net, s.net), it.net, s.net, it.shape.a});
                } else if (drill_hit && it.via && it.drill > 0 && s.kind != StaticItem::Kind::Edge &&
                           s.kind != StaticItem::Kind::ViaKeepout && s.kind != StaticItem::Kind::WireKeepout &&
                           s.kind != StaticItem::Kind::MaskKeepout &&
                           dist_point_shape(it.shape.a, s.shape) <
                               it.drill / 2 + std::max(opt.hole_clearance_um, s.pad_floor) - kTol) {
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
                if (a.via && o.via && a.net == o.net && a.kind == ViaKind::Micro && o.kind == ViaKind::Micro &&
                    spans_adjacent(a.drill_span, o.drill_span)) {
                    bool allow_stack = true;
                    int max_stack = 2;
                    double min_stagger = 0.0;
                    effective_micro_limits(b, a.net, a.drill_span, o.drill_span, allow_stack, max_stack, min_stagger);
                    const double dist = norm(a.shape.a - o.shape.a);
                    if (dist <= align_tol) {
                        if (!allow_stack || max_stack < 2)
                            out.push_back({describe(b, "stacked micro-vias forbidden", a.net, o.net),
                                           a.net, o.net, a.shape.a});
                    } else {
                        const double drill_req =
                            (a.drill > 0.0 && o.drill > 0.0) ? (a.drill + o.drill) / 2.0 + opt.hole_to_hole_um : 0.0;
                        const double req = std::max({min_stagger, a.shape.r + o.shape.r, drill_req});
                        if (dist < req - kTol)
                            out.push_back({describe(b, "staggered micro-vias too close", a.net, o.net),
                                           a.net, o.net, a.shape.a});
                    }
                    return;
                }
                if (drill_hit && a.via && o.via && a.drill > 0 && o.drill > 0 &&
                    norm(a.shape.a - o.shape.a) < (a.drill + o.drill) / 2 + opt.hole_to_hole_um - kTol) {
                    out.push_back({describe(b, "via holes too close", a.net, o.net), a.net, o.net, a.shape.a});
                    return;
                }
                if (a.net == o.net) {
                    if ((copper_hit || drill_hit) && a.via && o.via &&
                        norm(a.shape.a - o.shape.a) < a.shape.r + o.shape.r - kTol)
                        out.push_back({describe(b, "overlapping vias", a.net, o.net), a.net, o.net, a.shape.a});
                    return;
                }
                auto hole_hit = [&](const SpanRItem& v, const SpanRItem& other) {
                    return v.via && v.drill > 0 && spans_overlap(v.drill_span, other.span) &&
                           dist_point_shape(v.shape.a, other.shape) < v.drill / 2 + opt.hole_clearance_um - kTol;
                };
                if (hole_hit(a, o) || hole_hit(o, a)) {
                    out.push_back({describe(b, "via hole too close to copper", a.net, o.net), a.net, o.net, a.shape.a});
                    return;
                }
                if (!copper_hit) return;
                const double need = std::max(ca, detail::routed_clearance(b, o.net, opt));
                const double d = dist_shape_shape(a.shape, o.shape);
                if (too_close(d, need, kTol)) {
                    std::ostringstream ss;
                    ss << "clearance " << d << " um < " << need << " um";
                    out.push_back({describe(b, ss.str(), a.net, o.net), a.net, o.net, a.shape.a});
                }
            });
        }
    }

    // 3. Drill-pair rules, micro-via stack chain depth, backdrill & stub-span rules on routed vias.
    const std::vector<ViaSpanIssue> issues = validate_via_span_rules(b, r, b.via_span_rules);
    for (const auto& iss : issues) {
        if (iss.code == "via_in_pad" || iss.code == "microvia_stack_forbidden" || iss.code == "microvia_stagger" ||
            iss.code == "invalid_padstack")
            continue;  // already emitted above with exact net_a / net_b
        if (iss.net < 0 && iss.code != "invalid_rule")
            continue;  // unused library padstacks in b.vias do not fail routed verification
        out.push_back({iss.message, iss.net, -1, iss.where});
    }

    detail::check_mask_claims(b, r, opt, out);
    return out;
}
}  // namespace

std::vector<Violation> verify_routes(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    // Existing copper the result removed (incremental routing) is not on the board any more.
    if (!r.fixed_wire_removed.empty() || !r.fixed_via_removed.empty())
        return detail::verify_routes_raw(detail::board_as_written(b, r), r, detail::with_margin(opt));
    return detail::verify_routes_raw(b, r, detail::with_margin(opt));
}

detail::StaticChecker::StaticChecker(const Board& b, const RouterOptions& opt)
    : b_(b), opt_(opt), statics_(build_static_items(b, opt)), sidx_(new SpatialIndex) {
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
    max_c_ = std::max({max_c_, opt.hole_clearance_um + max_drill / 2, opt.hole_to_hole_um + max_drill});
    for (const auto& s : statics_)
        if (s.pad_floor > 0) max_c_ = std::max(max_c_, s.clearance + max_drill / 2);
}

detail::StaticChecker::~StaticChecker() { delete sidx_; }

void detail::StaticChecker::check(int net, int layer, bool via, const Shape& shape, double drill,
                                  std::vector<Violation>& out) const {
    constexpr double kTol = 1e-3;  // 1 nm
    const Board& b = b_;
    const RouterOptions& opt = opt_;
    double c = net_clearance(b, net, opt);
    Box q = shape.bbox().inflated(max_c_ + 1);
    // outline containment
    if (!b.boundaries.empty()) {
        Vec2 probe = shape.a;
        if (!b.inside_outline(probe) || (shape.kind == Shape::Kind::Capsule && !b.inside_outline(shape.b)))
            out.push_back({describe(b, "copper outside board outline", net, -1), net, -1, probe});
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
                if (via) return;  // vias may pass through a wire keepout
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
                // new via hole vs an existing via hole: hole-to-hole applies to any nets
                if (via && drill > 0 && s.drill > 0 && norm(shape.a - s.shape.a) < (drill + s.drill) / 2 + opt.hole_to_hole_um - kTol) {
                    out.push_back({describe(b, "via holes too close", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.pad_hole && via && drill > 0 &&
                    dist_point_shape(shape.a, s.shape) < drill / 2 + opt.hole_to_hole_um - kTol) {
                    out.push_back({describe(b, "via hole too close to pad hole", net, s.net), net, s.net, shape.a});
                    return;
                }
                if (s.net == net && s.net >= 0) {
                    // same net: only forbid drilling a via through a multi-layer pad/via
                    if (via && s.multilayer && dist_shape_shape(shape, s.shape) < kTol)
                        out.push_back({describe(b, "via drilled into a through-hole pad", net, s.net), net, s.net, shape.a});
                    return;
                }
                need = std::max(c, s.clearance);
                break;
        }
        double d = dist_shape_shape(shape, s.shape);
        if (too_close(d, need, kTol)) {
            std::ostringstream ss;
            ss << "clearance " << d << " um < " << need << " um";
            out.push_back({describe(b, ss.str(), net, s.net), net, s.net, shape.a});
        } else if (via && drill > 0 && s.kind != StaticItem::Kind::Edge && s.kind != StaticItem::Kind::ViaKeepout &&
                   s.kind != StaticItem::Kind::WireKeepout && s.kind != StaticItem::Kind::MaskKeepout &&
                   dist_point_shape(shape.a, s.shape) < drill / 2 + std::max(opt.hole_clearance_um, s.pad_floor) - kTol) {
            out.push_back({describe(b, "via hole too close to copper", net, s.net), net, s.net, shape.a});
        }
    });
}

std::vector<Violation> detail::verify_routes_raw(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    // Fast path: when all vias are default full-stackup through vias and no ViaSpanRules are
    // enabled, run the original through-via verifier untouched (zero overhead, 100% identical).
    if (!is_through_only_board(b)) return verify_routes_span_aware(b, r, opt);

    constexpr double kTol = 1e-3;  // 1 nm
    std::vector<Violation> out;
    std::vector<RItem> items;
    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const NetRoute& nr = r.nets[ni];
        for (const auto& w : nr.wires) {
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
    if (items.empty()) return out;

    const StaticChecker statics(b, opt);
    for (const auto& it : items) statics.check(it.net, it.layer, it.via, it.shape, it.drill, out);
    double max_c = opt.edge_clearance_um;
    for (std::size_t i = 0; i < b.nets.size(); ++i) max_c = std::max(max_c, detail::net_clearance(b, int(i), opt));
    max_c = std::max(max_c, b.default_clearance);
    double max_drill = 0;
    for (const auto& v : b.vias) max_drill = std::max(max_drill, v.drill);
    max_c = std::max({max_c, opt.hole_clearance_um + max_drill / 2, opt.hole_to_hole_um + max_drill});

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
            if (a.via && o.via && a.drill > 0 && o.drill > 0 &&
                norm(a.shape.a - o.shape.a) < (a.drill + o.drill) / 2 + opt.hole_to_hole_um - kTol) {
                out.push_back({describe(b, "via holes too close", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            if (a.net == o.net) {
                if (a.via && o.via && norm(a.shape.a - o.shape.a) < a.shape.r + o.shape.r - kTol)
                    out.push_back({describe(b, "overlapping vias", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            auto hole_hit = [&](const RItem& v, const RItem& other) {
                return v.via && v.drill > 0 && dist_point_shape(v.shape.a, other.shape) < v.drill / 2 + opt.hole_clearance_um - kTol;
            };
            if (hole_hit(a, o) || hole_hit(o, a)) {
                out.push_back({describe(b, "via hole too close to copper", a.net, o.net), a.net, o.net, a.shape.a});
                return;
            }
            double need = std::max(ca, detail::routed_clearance(b, o.net, opt));
            double d = dist_shape_shape(a.shape, o.shape);
            if (too_close(d, need, kTol)) {
                std::ostringstream ss;
                ss << "clearance " << d << " um < " << need << " um";
                out.push_back({describe(b, ss.str(), a.net, o.net), a.net, o.net, a.shape.a});
            }
        });
    }
    check_mask_claims(b, r, opt, out);
    return out;
}

std::vector<detail::MaskClaim> detail::contested_mask_claims(const Board& b, const RouteResult& r, const RouterOptions& opt) {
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
            if (v.net >= 0 && touches(-1, Shape::circle(v.pos, via_radius(v.padstack)), true, resolve_via_span(b, v)))
                existing[v.net] = true;
        std::map<int, Vec2> routed;  // net -> where it first touches
        for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
            const NetRoute& nr = r.nets[ni];
            Vec2 at;
            bool hit = std::any_of(nr.wires.begin(), nr.wires.end(), [&](const auto& w) { return wire_contact(w, at); });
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
