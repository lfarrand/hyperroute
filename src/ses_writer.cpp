// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ses_writer.hpp"
#include "kr/board_input.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/swap_change_record.hpp"
#include "kr/version.hpp"
#include "kr/via_spans.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace kr {

std::string ses_token(const std::string& s) {
    bool plain = !s.empty();
    for (char c : s)
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '(' || c == ')' || c == '"') plain = false;
    if (plain) return s;
    // Specctra strings have no escapes, so a name containing the quote character cannot be
    // written faithfully. Refuse rather than silently rename it to a different net/layer.
    if (s.find('"') != std::string::npos)
        throw std::invalid_argument("cannot write identifier '" + s + "' to a session: it contains a double quote");
    return "\"" + s + "\"";
}

namespace {

long long coord(double um, double upu) { return std::llround(um * upu); }

double quantize_um(double um, double upu) { return static_cast<double>(coord(um, upu)) / upu; }

Vec2 quantize_pt(Vec2 p, double upu) { return {quantize_um(p.x, upu), quantize_um(p.y, upu)}; }

std::int64_t to_pm(double um) { return static_cast<std::int64_t>(std::llround(um * 1e6)); }

exact::Point to_pm_pt(Vec2 p) { return {to_pm(p.x), to_pm(p.y)}; }

bool valid_pm_coord(double um) { return std::isfinite(um) && std::abs(um) <= 1e9; }

bool exact_segments_clear(Vec2 a, Vec2 b, double wa, Vec2 c, Vec2 d, double wb, double min_clr_um) {
    if (!valid_pm_coord(a.x) || !valid_pm_coord(a.y) || !valid_pm_coord(b.x) || !valid_pm_coord(b.y) ||
        !valid_pm_coord(c.x) || !valid_pm_coord(c.y) || !valid_pm_coord(d.x) || !valid_pm_coord(d.y)) {
        return dist_shape_shape(Shape::capsule(a, b, wa * 0.5), Shape::capsule(c, d, wb * 0.5)) >= min_clr_um;
    }
    const exact::Point pa = to_pm_pt(a), pb = to_pm_pt(b);
    const exact::Point pc = to_pm_pt(c), pd = to_pm_pt(d);
    if (exact::crossing(pa, pb, pc, pd) != exact::Crossing::Apart) return false;
    const std::int64_t r_pm = to_pm(0.5 * (wa + wb) + min_clr_um);
    if (r_pm <= 0) return true;
    if (exact::contact(pa, pb, pc, r_pm) == exact::Contact::Inside) return false;
    if (exact::contact(pa, pb, pd, r_pm) == exact::Contact::Inside) return false;
    if (exact::contact(pc, pd, pa, r_pm) == exact::Contact::Inside) return false;
    if (exact::contact(pc, pd, pb, r_pm) == exact::Contact::Inside) return false;
    return true;
}

bool exact_segment_circle_clear(Vec2 a, Vec2 b, double wa, Vec2 c, double rc, double min_clr_um) {
    if (!valid_pm_coord(a.x) || !valid_pm_coord(a.y) || !valid_pm_coord(b.x) || !valid_pm_coord(b.y) ||
        !valid_pm_coord(c.x) || !valid_pm_coord(c.y)) {
        return dist_shape_shape(Shape::capsule(a, b, wa * 0.5), Shape::circle(c, rc)) >= min_clr_um;
    }
    const std::int64_t r_pm = to_pm(0.5 * wa + rc + min_clr_um);
    if (r_pm <= 0) return true;
    return exact::contact(to_pm_pt(a), to_pm_pt(b), to_pm_pt(c), r_pm) != exact::Contact::Inside;
}

bool exact_circles_clear(Vec2 a, double ra, Vec2 b, double rb, double min_clr_um) {
    if (!valid_pm_coord(a.x) || !valid_pm_coord(a.y) || !valid_pm_coord(b.x) || !valid_pm_coord(b.y)) {
        return dist_shape_shape(Shape::circle(a, ra), Shape::circle(b, rb)) >= min_clr_um;
    }
    const std::int64_t r_pm = to_pm(ra + rb + min_clr_um);
    if (r_pm <= 0) return true;
    const exact::Point pa = to_pm_pt(a), pb = to_pm_pt(b);
    return exact::contact(pa, pa, pb, r_pm) != exact::Contact::Inside;
}

double exact_arc_to_shape_gap(const KiCadArc& arc, const Shape& s) {
    const double hr = arc.width_um * 0.5;
    if (s.kind == Shape::Kind::Circle) {
        return std::max(0.0, arc.distance_um(s.a) - hr - s.r);
    }
    if (s.kind == Shape::Kind::Capsule) {
        std::vector<double> crossings;
        return std::max(0.0, arc.edge_intersections(s.a, s.b, crossings) - hr - s.r);
    }
    if (s.kind == Shape::Kind::Polygon && !s.pts.empty()) {
        if (point_in_polygon(arc.start_um, s.pts) || point_in_polygon(arc.mid_um, s.pts) ||
            point_in_polygon(arc.end_um, s.pts)) {
            return 0.0;
        }
        double d = 1e300;
        std::vector<double> crossings;
        for (std::size_t i = 0; i < s.pts.size(); ++i) {
            const Vec2& p0 = s.pts[i];
            const Vec2& p1 = s.pts[(i + 1) % s.pts.size()];
            d = std::min(d, arc.edge_intersections(p0, p1, crossings));
        }
        return std::max(0.0, d - hr);
    }
    return 1e300;
}

struct CheckItem {
    enum class Kind { Segment, Circle, ShapeOnly, Arc };
    Kind kind = Kind::Segment;
    int net = -1;
    LayerSpan span{0, 0};
    bool unchanged = true;
    // Source geometry
    Vec2 a{}, b{};
    double width = 0.0;
    double radius = 0.0;
    Shape src_shape;
    KiCadArc src_arc;
    // Quantized SES output geometry
    Vec2 qa{}, qb{};
    double qwidth = 0.0;
    double qradius = 0.0;
    std::vector<KiCadSegment> qchords;
    Box bbox{};
};

double item_pair_source_gap(const CheckItem& x, const CheckItem& y) {
    if (x.kind == CheckItem::Kind::Arc && y.kind == CheckItem::Kind::Arc) {
        return std::max(0.0, x.src_arc.arc_distance_um(y.src_arc) - 0.5 * (x.src_arc.width_um + y.src_arc.width_um));
    }
    if (x.kind == CheckItem::Kind::Arc) return exact_arc_to_shape_gap(x.src_arc, y.src_shape);
    if (y.kind == CheckItem::Kind::Arc) return exact_arc_to_shape_gap(y.src_arc, x.src_shape);
    return dist_shape_shape(x.src_shape, y.src_shape);
}

bool item_pair_source_clear(const CheckItem& x, const CheckItem& y, double need_um) {
    if (x.kind == CheckItem::Kind::Segment && y.kind == CheckItem::Kind::Segment) {
        return exact_segments_clear(x.a, x.b, x.width, y.a, y.b, y.width, need_um);
    }
    if (x.kind == CheckItem::Kind::Segment && y.kind == CheckItem::Kind::Circle) {
        return exact_segment_circle_clear(x.a, x.b, x.width, y.a, y.radius, need_um);
    }
    if (x.kind == CheckItem::Kind::Circle && y.kind == CheckItem::Kind::Segment) {
        return exact_segment_circle_clear(y.a, y.b, y.width, x.a, x.radius, need_um);
    }
    if (x.kind == CheckItem::Kind::Circle && y.kind == CheckItem::Kind::Circle) {
        return exact_circles_clear(x.a, x.radius, y.a, y.radius, need_um);
    }
    return item_pair_source_gap(x, y) >= need_um - 1e-9;
}

bool chord_pair_clear(const KiCadSegment& seg, const CheckItem& other, double need_um, double& gap_out) {
    if (other.kind == CheckItem::Kind::Segment) {
        gap_out = dist_shape_shape(Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5),
                                   Shape::capsule(other.qa, other.qb, other.qwidth * 0.5));
        return exact_segments_clear(seg.start_um, seg.end_um, seg.width_um, other.qa, other.qb, other.qwidth, need_um);
    }
    if (other.kind == CheckItem::Kind::Circle) {
        gap_out = dist_shape_shape(Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5),
                                   Shape::circle(other.qa, other.qradius));
        return exact_segment_circle_clear(seg.start_um, seg.end_um, seg.width_um, other.qa, other.qradius, need_um);
    }
    if (other.kind == CheckItem::Kind::Arc) {
        gap_out = 1e300;
        bool ok = true;
        for (const auto& oc : other.qchords) {
            const double d = dist_shape_shape(Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5),
                                              Shape::capsule(oc.start_um, oc.end_um, oc.width_um * 0.5));
            gap_out = std::min(gap_out, d);
            if (!exact_segments_clear(seg.start_um, seg.end_um, seg.width_um, oc.start_um, oc.end_um, oc.width_um,
                                      need_um)) {
                ok = false;
            }
        }
        return ok;
    }
    gap_out = dist_shape_shape(Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5), other.src_shape);
    return gap_out >= need_um - 1e-9;
}

bool item_pair_output_clear(const CheckItem& x, const CheckItem& y, double need_um, double& gap_out) {
    if (x.kind == CheckItem::Kind::Arc) {
        gap_out = 1e300;
        bool ok = true;
        for (const auto& c : x.qchords) {
            double g = 1e300;
            if (!chord_pair_clear(c, y, need_um, g)) ok = false;
            gap_out = std::min(gap_out, g);
        }
        return ok;
    }
    if (y.kind == CheckItem::Kind::Arc) {
        return item_pair_output_clear(y, x, need_um, gap_out);
    }
    if (x.kind == CheckItem::Kind::Segment && y.kind == CheckItem::Kind::Segment) {
        gap_out = dist_shape_shape(Shape::capsule(x.qa, x.qb, x.qwidth * 0.5),
                                   Shape::capsule(y.qa, y.qb, y.qwidth * 0.5));
        return exact_segments_clear(x.qa, x.qb, x.qwidth, y.qa, y.qb, y.qwidth, need_um);
    }
    if (x.kind == CheckItem::Kind::Segment && y.kind == CheckItem::Kind::Circle) {
        gap_out = dist_shape_shape(Shape::capsule(x.qa, x.qb, x.qwidth * 0.5), Shape::circle(y.qa, y.qradius));
        return exact_segment_circle_clear(x.qa, x.qb, x.qwidth, y.qa, y.qradius, need_um);
    }
    if (x.kind == CheckItem::Kind::Circle && y.kind == CheckItem::Kind::Segment) {
        gap_out = dist_shape_shape(Shape::capsule(y.qa, y.qb, y.qwidth * 0.5), Shape::circle(x.qa, x.qradius));
        return exact_segment_circle_clear(y.qa, y.qb, y.qwidth, x.qa, x.qradius, need_um);
    }
    if (x.kind == CheckItem::Kind::Circle && y.kind == CheckItem::Kind::Circle) {
        gap_out = dist_shape_shape(Shape::circle(x.qa, x.qradius), Shape::circle(y.qa, y.qradius));
        return exact_circles_clear(x.qa, x.qradius, y.qa, y.qradius, need_um);
    }
    const Shape xs = x.kind == CheckItem::Kind::Segment  ? Shape::capsule(x.qa, x.qb, x.qwidth * 0.5)
                     : x.kind == CheckItem::Kind::Circle ? Shape::circle(x.qa, x.qradius)
                                                         : x.src_shape;
    const Shape ys = y.kind == CheckItem::Kind::Segment  ? Shape::capsule(y.qa, y.qb, y.qwidth * 0.5)
                     : y.kind == CheckItem::Kind::Circle ? Shape::circle(y.qa, y.qradius)
                                                         : y.src_shape;
    gap_out = dist_shape_shape(xs, ys);
    return gap_out >= need_um - 1e-9;
}

uint64_t hash_cell(std::int64_t cx, std::int64_t cy) {
    uint64_t h = 0xcbf29ce484222325ULL;
    h ^= static_cast<uint64_t>(cx) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h ^= static_cast<uint64_t>(cy) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

bool boxes_overlap(const Box& a, const Box& b) {
    return !(a.x1 < b.x0 || b.x1 < a.x0 || a.y1 < b.y0 || b.y1 < a.y0);
}

void write_ses_impl(std::ostream& os, const Board& b, const RouteResult& r, const std::string& session_name,
                    const std::string& base_design, const std::vector<SwapMove>& was_is_moves = {}) {
    const double upu = b.units_per_um();
    auto L = [&](int layer) { return ses_token(b.layers.at(static_cast<std::size_t>(layer)).name); };
    os << "(session " << ses_token(session_name) << "\n";
    os << "  (base_design " << ses_token(base_design) << ")\n";
    if (!was_is_moves.empty()) {
        const std::string was_is = format_ses_was_is(was_is_moves);
        if (!was_is.empty()) os << was_is;
    }
    os << "  (routes\n";
    os << "    (resolution " << b.resolution_unit << " " << b.resolution_value << ")\n";
    os << "    (parser\n      (host_cad \"hyperroute\")\n      (host_version \"" KR_VERSION "\")\n    )\n";

    // Existing copper the router removed (RouteResult::fixed_wire_removed) is left out; a wire
    // removed in part is written as the pieces of it that remain.
    auto wire_kept = [&](std::size_t i) { return i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]; };
    auto via_kept = [&](std::size_t i) { return i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]; };
    const int nl = static_cast<int>(b.layers.size());
    // Resolve a ViaPadstack's SES layer span: use effective_via_span() when explicit span,
    // backdrill, or non-through kind metadata is present; otherwise preserve non-degenerate
    // legacy DSN top/bot bounds (e.g. blind/buried padstacks parsed from DSN), expanding only
    // degenerate default-through bounds (top == bot) to the full stackup.
    auto padstack_ses_span = [&](const ViaPadstack& vp) -> LayerSpan {
        const bool has_explicit = vp.layer_from >= 0 || vp.layer_to >= 0 || vp.backdrill_from >= 0 ||
                                  vp.backdrill_to >= 0 || vp.kind != ViaKind::Through;
        if (has_explicit) {
            const LayerSpan sp = effective_via_span(b, vp);
            if (sp.valid(nl)) return sp;
        }
        if (vp.top >= 0 && vp.bot >= 0 && vp.top != vp.bot) {
            const LayerSpan sp = normalize_span(vp.top, vp.bot);
            if (sp.valid(nl)) return sp;
        }
        const LayerSpan sp = effective_via_span(b, vp);
        if (sp.valid(nl)) return sp;
        return normalize_span(vp.top, vp.bot);
    };
    auto fixed_via_ses_span = [&](const FixedVia& fv, const ViaPadstack& vp) -> LayerSpan {
        if (fv.layer_from >= 0 || fv.layer_to >= 0) {
            const LayerSpan sp = resolve_via_span(b, fv);
            if (sp.valid(nl)) return sp;
        }
        return padstack_ses_span(vp);
    };

    std::set<int> used_vias;
    for (const auto& n : r.nets)
        for (const auto& v : n.vias)
            if (v.padstack >= 0) used_vias.insert(v.padstack);

    // Track kept FixedVia instances whose resolved span overrides their base padstack so each
    // distinct (padstack, span) pair gets its own SES padstack definition and reference.
    std::set<std::string> used_names;
    for (const auto& vp : b.vias) used_names.insert(vp.name);
    using SpanOverrideKey = std::tuple<int, int, int>;  // (padstack_idx, from, to)
    std::map<SpanOverrideKey, std::string> override_names;
    std::vector<std::string> fixed_via_ps_name(b.fixed_vias.size());
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const FixedVia& fv = b.fixed_vias[i];
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b.vias.size() || !via_kept(i)) continue;
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(fv.padstack)];
        const LayerSpan base_sp = padstack_ses_span(vp);
        const LayerSpan inst_sp = fixed_via_ses_span(fv, vp);
        if (inst_sp == base_sp) {
            used_vias.insert(fv.padstack);
            fixed_via_ps_name[i] = vp.name;
        } else {
            const SpanOverrideKey key{fv.padstack, inst_sp.from, inst_sp.to};
            auto it = override_names.find(key);
            if (it == override_names.end()) {
                const std::string stem =
                    vp.name + "__span_" + std::to_string(inst_sp.from) + "_" + std::to_string(inst_sp.to);
                std::string cand = stem;
                for (int suffix = 1; used_names.count(cand) != 0; ++suffix)
                    cand = stem + "_" + std::to_string(suffix);
                used_names.insert(cand);
                it = override_names.emplace(key, std::move(cand)).first;
            }
            fixed_via_ps_name[i] = it->second;
        }
    }

    os << "    (library_out\n";
    auto write_padstack = [&](const std::string& name, double diameter, LayerSpan span, int fallback_top,
                              int fallback_bot) {
        const int l_from = span.valid(nl) ? span.from : fallback_top;
        const int l_to = span.valid(nl) ? span.to : fallback_bot;
        os << "      (padstack " << ses_token(name) << "\n";
        for (int l = l_from; l <= l_to; ++l)
            os << "        (shape (circle " << L(l) << " " << coord(diameter, upu) << " 0 0))\n";
        os << "        (attach off)\n      )\n";
    };
    for (int vi : used_vias) {
        const ViaPadstack& v = b.vias.at(static_cast<std::size_t>(vi));
        if (v.backdrill_from >= 0 || v.backdrill_to >= 0) {
            throw std::invalid_argument(
                "write_ses: padstack '" + v.name +
                "' uses backdrilling, which Specctra SES cannot represent; use native .kicad_pcb write-back");
        }
        write_padstack(v.name, v.diameter, padstack_ses_span(v), v.top, v.bot);
    }
    for (const auto& [key, name] : override_names) {
        const auto [vi, l_from, l_to] = key;
        const ViaPadstack& v = b.vias.at(static_cast<std::size_t>(vi));
        write_padstack(name, v.diameter, LayerSpan{l_from, l_to}, l_from, l_to);
    }
    os << "    )\n";

    os << "    (network_out\n";
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const NetRoute* nr = ni < r.nets.size() ? &r.nets[ni] : nullptr;
        const int net = static_cast<int>(ni);
        bool has_fixed = false;
        for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) has_fixed |= b.fixed_wires[i].net == net && wire_kept(i);
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) has_fixed |= b.fixed_vias[i].net == net && via_kept(i);
        for (const auto& [src, part] : r.fixed_wire_kept_parts) has_fixed |= part.net == net;
        if (!has_fixed && (!nr || (nr->wires.empty() && nr->vias.empty()))) continue;
        os << "      (net " << ses_token(b.nets[ni].name) << "\n";
        auto wire = [&](int layer, double width, const std::vector<Vec2>& pts) {
            if (pts.size() < 2) return;
            os << "        (wire (path " << L(layer) << " " << coord(width, upu);
            for (const auto& p : pts) os << "  " << coord(p.x, upu) << " " << coord(p.y, upu);
            os << "))\n";
        };
        for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
            const FixedWire& w = b.fixed_wires[i];
            if (w.net != net) continue;
            if (wire_kept(i)) {
                wire(w.layer, w.width, w.pts);
                continue;
            }
            for (const auto& [src, part] : r.fixed_wire_kept_parts)
                if (src == static_cast<int>(i)) wire(part.layer, part.width, part.pts);
        }
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
            const FixedVia& v = b.fixed_vias[i];
            if (v.net == net && via_kept(i) && !fixed_via_ps_name[i].empty())
                os << "        (via " << ses_token(fixed_via_ps_name[i]) << " " << coord(v.pos.x, upu) << " "
                   << coord(v.pos.y, upu) << ")\n";
        }
        if (nr) {
            for (const auto& w : nr->wires) wire(w.layer, w.width, w.pts);
            for (const auto& v : nr->vias)
                if (v.padstack >= 0)
                    os << "        (via " << ses_token(b.vias[v.padstack].name) << " " << coord(v.pos.x, upu) << " "
                       << coord(v.pos.y, upu) << ")\n";
        }
        os << "      )\n";
    }
    os << "    )\n  )\n)\n";
}

}  // namespace

SesClearanceCheckResult check_ses_clearance_preservation(const Board& b, const RouteResult& r,
                                                       const std::vector<SesArc>* arcs) {
    SesClearanceCheckResult res;
    const double upu = b.units_per_um();
    if (!(upu > 0.0) || !std::isfinite(upu) || b.layers.empty()) return res;

    const int nl = static_cast<int>(b.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    auto wire_kept = [&](std::size_t i) { return i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]; };
    auto via_kept = [&](std::size_t i) { return i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]; };
    auto net_clr = [&](int net) -> double {
        if (net >= 0 && static_cast<std::size_t>(net) < b.nets.size() &&
            b.nets[static_cast<std::size_t>(net)].clearance > 0.0) {
            return b.nets[static_cast<std::size_t>(net)].clearance;
        }
        return b.default_clearance;
    };

    double max_clr = std::max(0.0, b.default_clearance);
    for (const auto& n : b.nets) max_clr = std::max(max_clr, n.clearance);
    if (max_clr <= 0.0) return res;

    std::vector<CheckItem> items;
    bool any_changed = false;

    auto add_segment = [&](int net, int layer, double width, Vec2 a, Vec2 c) {
        if (layer < 0 || layer >= nl || !(width > 0.0)) return;
        CheckItem it;
        it.kind = CheckItem::Kind::Segment;
        it.net = net;
        it.span = {layer, layer};
        it.a = a;
        it.b = c;
        it.width = width;
        it.src_shape = Shape::capsule(a, c, width * 0.5);
        it.qa = quantize_pt(a, upu);
        it.qb = quantize_pt(c, upu);
        it.qwidth = quantize_um(width, upu);
        it.unchanged = (to_pm(a.x) == to_pm(it.qa.x) && to_pm(a.y) == to_pm(it.qa.y) &&
                        to_pm(c.x) == to_pm(it.qb.x) && to_pm(c.y) == to_pm(it.qb.y) &&
                        to_pm(width) == to_pm(it.qwidth));
        if (!it.unchanged) any_changed = true;
        const Box sb = it.src_shape.bbox();
        const Box qb = Shape::capsule(it.qa, it.qb, it.qwidth * 0.5).bbox();
        it.bbox = {std::min(sb.x0, qb.x0), std::min(sb.y0, qb.y0), std::max(sb.x1, qb.x1), std::max(sb.y1, qb.y1)};
        items.push_back(std::move(it));
    };

    auto add_via = [&](int net, int ps_idx, Vec2 pos, LayerSpan sp) {
        if (ps_idx < 0 || static_cast<std::size_t>(ps_idx) >= b.vias.size()) return;
        const double dia = b.vias[static_cast<std::size_t>(ps_idx)].diameter;
        if (!(dia > 0.0)) return;
        CheckItem it;
        it.kind = CheckItem::Kind::Circle;
        it.net = net;
        it.span = sp.valid(nl) ? sp : all_layers;
        it.a = pos;
        it.radius = dia * 0.5;
        it.src_shape = Shape::circle(pos, it.radius);
        it.qa = quantize_pt(pos, upu);
        it.qradius = quantize_um(dia, upu) * 0.5;
        it.unchanged = (to_pm(pos.x) == to_pm(it.qa.x) && to_pm(pos.y) == to_pm(it.qa.y) &&
                        to_pm(it.radius) == to_pm(it.qradius));
        if (!it.unchanged) any_changed = true;
        const Box sb = it.src_shape.bbox();
        const Box qb = Shape::circle(it.qa, it.qradius).bbox();
        it.bbox = {std::min(sb.x0, qb.x0), std::min(sb.y0, qb.y0), std::max(sb.x1, qb.x1), std::max(sb.y1, qb.y1)};
        items.push_back(std::move(it));
    };

    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& w = b.fixed_wires[i];
        if (w.net < 0) continue;
        if (wire_kept(i)) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) add_segment(w.net, w.layer, w.width, w.pts[k], w.pts[k + 1]);
        } else {
            for (const auto& [src, part] : r.fixed_wire_kept_parts) {
                if (src != static_cast<int>(i)) continue;
                for (std::size_t k = 0; k + 1 < part.pts.size(); ++k)
                    add_segment(part.net, part.layer, part.width, part.pts[k], part.pts[k + 1]);
            }
        }
    }
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const FixedVia& fv = b.fixed_vias[i];
        if (fv.net < 0 || !via_kept(i)) continue;
        add_via(fv.net, fv.padstack, fv.pos, resolve_via_span(b, fv));
    }
    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const int net = static_cast<int>(ni);
        for (const auto& w : r.nets[ni].wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) add_segment(net, w.layer, w.width, w.pts[k], w.pts[k + 1]);
        }
        for (const auto& v : r.nets[ni].vias) {
            const LayerSpan sp = (v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size())
                                     ? effective_via_span(b, b.vias[static_cast<std::size_t>(v.padstack)])
                                     : all_layers;
            add_via(net, v.padstack, v.pos, sp);
        }
    }
    std::vector<SesArc> embedded_arcs;
    if (!arcs) {
        for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
            for (const RoutedArc& a : r.nets[ni].arcs) {
                embedded_arcs.push_back({static_cast<int>(ni), a.layer, a.width, a.start, a.mid, a.end});
            }
        }
        if (!embedded_arcs.empty()) arcs = &embedded_arcs;
    }
    if (arcs) {
        for (const SesArc& sa : *arcs) {
            if (sa.net < 0 || sa.layer < 0 || sa.layer >= nl || !(sa.width > 0.0)) continue;
            CheckItem it;
            it.kind = CheckItem::Kind::Arc;
            it.net = sa.net;
            it.span = {sa.layer, sa.layer};
            it.unchanged = false;
            any_changed = true;
            it.src_arc.start_um = sa.start;
            it.src_arc.mid_um = sa.mid;
            it.src_arc.end_um = sa.end;
            it.src_arc.width_um = sa.width;
            const auto chords = it.src_arc.chords(false);
            Box bb;
            bool has_bb = false;
            const double qwidth = quantize_um(sa.width, upu);
            for (const auto& c : chords) {
                KiCadSegment qc = c;
                qc.start_um = quantize_pt(c.start_um, upu);
                qc.end_um = quantize_pt(c.end_um, upu);
                qc.width_um = qwidth;
                const Box cb = Shape::capsule(c.start_um, c.end_um, sa.width * 0.5 + kArcChordErrorUm).bbox();
                const Box qcb = Shape::capsule(qc.start_um, qc.end_um, qwidth * 0.5).bbox();
                const Box uni{std::min(cb.x0, qcb.x0), std::min(cb.y0, qcb.y0),
                              std::max(cb.x1, qcb.x1), std::max(cb.y1, qcb.y1)};
                if (!has_bb) {
                    bb = uni;
                    has_bb = true;
                } else {
                    bb = {std::min(bb.x0, uni.x0), std::min(bb.y0, uni.y0),
                          std::max(bb.x1, uni.x1), std::max(bb.y1, uni.y1)};
                }
                it.qchords.push_back(std::move(qc));
            }
            if (!has_bb) continue;
            it.bbox = bb;
            items.push_back(std::move(it));
        }
    }

    if (!any_changed) return res;

    // Include board pads as fixed copper obstacles so rounding into a foreign pad is also caught.
    for (const Pad& pad : b.pads) {
        for (const auto& cs : pad.copper) {
            CheckItem it;
            it.net = pad.net;
            it.span = cs.layer < 0 ? all_layers : LayerSpan{cs.layer, cs.layer};
            it.unchanged = true;
            it.src_shape = cs.shape;
            if (cs.shape.kind == Shape::Kind::Circle) {
                it.kind = CheckItem::Kind::Circle;
                it.a = it.qa = cs.shape.a;
                it.radius = it.qradius = cs.shape.r;
            } else if (cs.shape.kind == Shape::Kind::Capsule) {
                it.kind = CheckItem::Kind::Segment;
                it.a = it.qa = cs.shape.a;
                it.b = it.qb = cs.shape.b;
                it.width = it.qwidth = cs.shape.r * 2.0;
            } else {
                it.kind = CheckItem::Kind::ShapeOnly;
            }
            it.bbox = cs.shape.bbox();
            items.push_back(std::move(it));
        }
    }

    // Spatial bucket grid so large boards check in O(N) time.
    constexpr double kCellUm = 2000.0;
    constexpr std::int64_t kMaxCells = 64;
    std::unordered_map<uint64_t, std::vector<std::size_t>> grid;
    std::vector<std::size_t> large_items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Box& bb = items[i].bbox;
        const double fx0 = std::floor(bb.x0 / kCellUm), fx1 = std::floor(bb.x1 / kCellUm);
        const double fy0 = std::floor(bb.y0 / kCellUm), fy1 = std::floor(bb.y1 / kCellUm);
        const double span_cells = (fx1 - fx0 + 1.0) * (fy1 - fy0 + 1.0);
        if (!std::isfinite(span_cells) || span_cells > static_cast<double>(kMaxCells) ||
            fx0 < -2e9 || fx1 > 2e9 || fy0 < -2e9 || fy1 > 2e9) {
            large_items.push_back(i);
            continue;
        }
        for (auto cx = static_cast<std::int64_t>(fx0); cx <= static_cast<std::int64_t>(fx1); ++cx)
            for (auto cy = static_cast<std::int64_t>(fy0); cy <= static_cast<std::int64_t>(fy1); ++cy)
                grid[hash_cell(cx, cy)].push_back(i);
    }

    std::vector<std::uint32_t> visited(items.size(), 0);
    std::uint32_t stamp = 0;
    const double query_pad = max_clr + 2.0 / upu + 2.0;

    auto test_pair = [&](std::size_t i, std::size_t j) {
        const CheckItem& x = items[i];
        const CheckItem& y = items[j];
        if (x.unchanged && y.unchanged) return;
        if (x.net == y.net) return;
        if (x.net < 0 && y.net < 0) return;
        if (!spans_overlap(x.span, y.span)) return;
        const double need_um = (x.net >= 0 && y.net >= 0) ? std::max(net_clr(x.net), net_clr(y.net))
                                                          : net_clr(x.net >= 0 ? x.net : y.net);
        if (need_um <= 0.0) return;
        if (!boxes_overlap(x.bbox.inflated(need_um + 1.0), y.bbox)) return;

        if (!item_pair_source_clear(x, y, need_um)) return;
        double out_gap = 1e300;
        if (item_pair_output_clear(x, y, need_um, out_gap)) return;

        const double src_gap = item_pair_source_gap(x, y);
        const double shortfall = need_um - out_gap;
        const double prev_shortfall = res.ok ? -1.0 : (res.required_clearance_um - res.worst_output_gap_um);
        if (res.ok || shortfall > prev_shortfall) {
            res.ok = false;
            res.worst_source_gap_um = src_gap;
            res.worst_output_gap_um = out_gap;
            res.required_clearance_um = need_um;
            const std::string na = x.net >= 0 ? b.nets[static_cast<std::size_t>(x.net)].name : "<pad>";
            const std::string nb = y.net >= 0 ? b.nets[static_cast<std::size_t>(y.net)].name : "<pad>";
            std::ostringstream ss;
            ss << std::fixed << std::setprecision(4) << "Specctra SES rounding breaks clearance between '" << na
               << "' and '" << nb << "' (source " << src_gap << " um >= " << need_um << " um, output " << out_gap
               << " um)";
            res.reason = ss.str();
        }
    };

    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].unchanged) continue;
        if (++stamp == 0) {
            std::fill(visited.begin(), visited.end(), 0);
            stamp = 1;
        }
        visited[i] = stamp;
        const Box q = items[i].bbox.inflated(query_pad);
        const double fx0 = std::floor(q.x0 / kCellUm), fx1 = std::floor(q.x1 / kCellUm);
        const double fy0 = std::floor(q.y0 / kCellUm), fy1 = std::floor(q.y1 / kCellUm);
        const double span_cells = (fx1 - fx0 + 1.0) * (fy1 - fy0 + 1.0);
        if (!std::isfinite(span_cells) || span_cells > 1024.0 || fx0 < -2e9 || fx1 > 2e9 || fy0 < -2e9 || fy1 > 2e9) {
            for (std::size_t j = 0; j < items.size(); ++j) {
                if (j == i) continue;
                if (!items[j].unchanged && j < i) continue;
                test_pair(i, j);
            }
            continue;
        }
        for (std::size_t j : large_items) {
            if (visited[j] == stamp) continue;
            visited[j] = stamp;
            if (!items[j].unchanged && j < i) continue;
            test_pair(i, j);
        }
        for (auto cx = static_cast<std::int64_t>(fx0); cx <= static_cast<std::int64_t>(fx1); ++cx) {
            for (auto cy = static_cast<std::int64_t>(fy0); cy <= static_cast<std::int64_t>(fy1); ++cy) {
                auto it = grid.find(hash_cell(cx, cy));
                if (it == grid.end()) continue;
                for (std::size_t j : it->second) {
                    if (visited[j] == stamp) continue;
                    visited[j] = stamp;
                    if (!items[j].unchanged && j < i) continue;
                    test_pair(i, j);
                }
            }
        }
    }

    return res;
}

void write_ses(std::ostream& os, const Board& b, const RouteResult& r, const std::string& session_name,
               const std::string& base_design) {
    write_ses(os, b, r, session_name, base_design, {});
}

void write_ses(std::ostream& os, const Board& b, const RouteResult& r, const std::string& session_name,
               const std::string& base_design, const std::vector<SwapMove>& was_is_moves) {
    if (was_is_moves.empty()) {
        std::vector<SesArc> arcs;
        for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
            for (const RoutedArc& a : r.nets[ni].arcs) {
                arcs.push_back({static_cast<int>(ni), a.layer, a.width, a.start, a.mid, a.end});
            }
        }
        if (!arcs.empty()) {
            write_ses_with_arcs(os, b, r, arcs, session_name, base_design);
            return;
        }
    }
    // An empty session carries no copper. Check before the first byte of any other session.
    if (!r.nets.empty() || !b.fixed_wires.empty() || !b.fixed_vias.empty() || !r.fixed_wire_kept_parts.empty()) {
        require_routing_input(b);
        const SesClearanceCheckResult chk = check_ses_clearance_preservation(b, r, nullptr);
        if (!chk.ok) throw std::invalid_argument("ses.clearance_broken: " + chk.reason);
    }
    write_ses_impl(os, b, r, session_name, base_design, was_is_moves);
}

void write_ses_with_arcs(std::ostream& os, const Board& b, const RouteResult& r, const std::vector<SesArc>& arcs,
                         const std::string& session_name, const std::string& base_design) {
    if (!arcs.empty() || !r.nets.empty() || !b.fixed_wires.empty() || !b.fixed_vias.empty() ||
        !r.fixed_wire_kept_parts.empty()) {
        require_routing_input(b);
        const SesClearanceCheckResult chk = check_ses_clearance_preservation(b, r, arcs.empty() ? nullptr : &arcs);
        if (!chk.ok) throw std::invalid_argument("ses.clearance_broken: " + chk.reason);
    }
    if (arcs.empty()) {
        write_ses_impl(os, b, r, session_name, base_design);
        return;
    }
    RouteResult with_chords = r;
    if (with_chords.nets.size() < b.nets.size()) with_chords.nets.resize(b.nets.size());
    for (const SesArc& sa : arcs) {
        if (sa.net < 0 || static_cast<std::size_t>(sa.net) >= b.nets.size()) continue;
        KiCadArc ka;
        ka.start_um = sa.start;
        ka.mid_um = sa.mid;
        ka.end_um = sa.end;
        ka.width_um = sa.width;
        const auto chords = ka.chords(false);
        if (chords.empty()) continue;
        RoutedWire w;
        w.layer = sa.layer;
        w.width = sa.width;
        w.pts.reserve(chords.size() + 1);
        w.pts.push_back(chords.front().start_um);
        for (const auto& c : chords) w.pts.push_back(c.end_um);
        with_chords.nets[static_cast<std::size_t>(sa.net)].wires.push_back(std::move(w));
    }
    write_ses_impl(os, b, with_chords, session_name, base_design);
}

}  // namespace kr
