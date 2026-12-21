// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antipad_sliver_audit.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace kr {

const char* antipad_slot_source_name(AntipadSlotSource source) {
    switch (source) {
        case AntipadSlotSource::RefilledZonePolygon: return "refilled_zone_polygon";
        case AntipadSlotSource::UnrefilledAntipadUnion: return "unrefilled_antipad_union";
    }
    return "refilled_zone_polygon";
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEps = 1e-6;

// ---------------------------------------------------------------------------
// Deterministic locale-independent string, JSON, and HTML helpers
// ---------------------------------------------------------------------------

std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string fmt_fixed(double v, int prec) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    return o.str();
}

std::string json_num(double v, int prec) {
    if (!std::isfinite(v)) return "null";
    return fmt_fixed(v, prec);
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;";  break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

// KiCad board-frame rotation (+X right, +Y down; positive angle rotates +X toward -Y).
Vec2 kicad_rotate_um(Vec2 p, double deg) {
    if (std::abs(deg) <= 1e-9) return p;
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

bool boxes_overlap(const Box& a, const Box& b, double pad = 0.0) {
    return !(a.x1 + pad < b.x0 || b.x1 + pad < a.x0 ||
             a.y1 + pad < b.y0 || b.y1 + pad < a.y0);
}

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 <= 1e-18) return a;
    const double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return a + ab * t;
}

struct ParallelSpan {
    bool valid = false;
    double t0 = 0.0;
    double t1 = 0.0;
};

// Compute closest points (out_p on ab, out_q on cd) and optional parallel overlap [t0, t1] on ab.
double closest_points_seg_seg(Vec2 a, Vec2 b, Vec2 c, Vec2 d,
                              Vec2& out_p, Vec2& out_q,
                              ParallelSpan* parallel_span = nullptr) {
    if (parallel_span) *parallel_span = {};
    if (segments_intersect(a, b, c, d)) {
        out_p = a;
        out_q = a;
        return 0.0;
    }

    const Vec2 ab = b - a;
    const Vec2 cd = d - c;
    const double len_ab = norm(ab);
    const double len_cd = norm(cd);
    if (len_ab > kEps && len_cd > kEps &&
        std::abs(cross(ab, cd)) <= 1e-5 * len_ab * len_cd) {
        const double inv_ab2 = 1.0 / dot(ab, ab);
        const double tc = dot(c - a, ab) * inv_ab2;
        const double td = dot(d - a, ab) * inv_ab2;
        const double lo = std::max(0.0, std::min(tc, td));
        const double hi = std::min(1.0, std::max(tc, td));
        if (lo <= hi) {
            const double tmid = 0.5 * (lo + hi);
            out_p = a + ab * tmid;
            out_q = closest_point_on_segment(out_p, c, d);
            if (parallel_span && hi - lo > 1e-6) {
                *parallel_span = {true, lo, hi};
            }
            return norm(out_q - out_p);
        }
    }

    struct Cand {
        Vec2 p;
        Vec2 q;
        double d;
    };
    const Vec2 q_a = closest_point_on_segment(a, c, d);
    const Vec2 q_b = closest_point_on_segment(b, c, d);
    const Vec2 p_c = closest_point_on_segment(c, a, b);
    const Vec2 p_d = closest_point_on_segment(d, a, b);
    const std::array<Cand, 4> cands = {{
        {a, q_a, norm(q_a - a)},
        {b, q_b, norm(q_b - b)},
        {p_c, c, norm(c - p_c)},
        {p_d, d, norm(d - p_d)},
    }};
    const Cand* best = &cands[0];
    for (std::size_t i = 1; i < cands.size(); ++i) {
        if (cands[i].d < best->d - 1e-9) best = &cands[i];
    }
    out_p = best->p;
    out_q = best->q;
    return best->d;
}

double closest_point_on_shape(Vec2 p, const Shape& s, Vec2& out_q) {
    if (point_in_shape(p, s)) {
        out_q = p;
        return 0.0;
    }
    if (s.kind == Shape::Kind::Circle) {
        const Vec2 v = p - s.a;
        const double d = norm(v);
        if (d <= s.r + kEps) {
            out_q = p;
            return 0.0;
        }
        out_q = s.a + v * (s.r / d);
        return d - s.r;
    }
    if (s.kind == Shape::Kind::Capsule) {
        const Vec2 q = closest_point_on_segment(p, s.a, s.b);
        const Vec2 v = p - q;
        const double d = norm(v);
        if (d <= s.r + kEps) {
            out_q = p;
            return 0.0;
        }
        out_q = q + v * (s.r / d);
        return d - s.r;
    }
    double best_d = 1e300;
    Vec2 best_q = p;
    const std::size_t n = s.pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 q = closest_point_on_segment(p, s.pts[i], s.pts[(i + 1) % n]);
        const double d = norm(p - q);
        if (d < best_d) {
            best_d = d;
            best_q = q;
        }
    }
    out_q = best_q;
    return best_d;
}

double closest_points_seg_shape(Vec2 a, Vec2 b, const Shape& s,
                                Vec2& out_seg, Vec2& out_shape,
                                ParallelSpan* parallel_span = nullptr) {
    if (parallel_span) *parallel_span = {};
    if (dist_segment_shape(a, b, s) <= kZeroGap) {
        out_seg = a;
        out_shape = a;
        return 0.0;
    }
    if (s.kind == Shape::Kind::Circle) {
        out_seg = closest_point_on_segment(s.a, a, b);
        const Vec2 v = out_seg - s.a;
        const double d = norm(v);
        out_shape = (d > kEps) ? (s.a + v * (s.r / d)) : s.a;
        return std::max(0.0, d - s.r);
    }
    if (s.kind == Shape::Kind::Capsule) {
        Vec2 q_cap;
        const double d = closest_points_seg_seg(a, b, s.a, s.b, out_seg, q_cap, parallel_span);
        const Vec2 v = out_seg - q_cap;
        const double dv = norm(v);
        out_shape = (dv > kEps) ? (q_cap + v * (s.r / dv)) : q_cap;
        return std::max(0.0, d - s.r);
    }
    double best_d = 1e300;
    Vec2 best_p = a;
    Vec2 best_q = a;
    bool has_best_span = false;
    double best_t0 = 0.0;
    double best_t1 = 0.0;
    const std::size_t n = s.pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        Vec2 p, q;
        ParallelSpan span;
        const double d = closest_points_seg_seg(a, b, s.pts[i], s.pts[(i + 1) % n], p, q, &span);
        if (d < best_d - 1e-9 || (std::abs(d - best_d) <= 1e-9 && span.valid && !has_best_span)) {
            best_d = d;
            best_p = p;
            best_q = q;
            has_best_span = span.valid;
            best_t0 = span.t0;
            best_t1 = span.t1;
        }
    }
    out_seg = best_p;
    out_shape = best_q;
    if (parallel_span) *parallel_span = {has_best_span, best_t0, best_t1};
    return best_d;
}

// ---------------------------------------------------------------------------
// Exact pad copper shape extraction (supports circle, oval, rect, roundrect, trapezoid, custom)
// ---------------------------------------------------------------------------

struct ExactPad {
    const KiCadPad* pad = nullptr;
    std::string ref_label;
    std::vector<Shape> shapes;
    Box bbox;
};

double read_stroke_width_um(const KiCadSExpr& node) {
    if (const auto* st = node.find("stroke")) {
        if (const auto* w = st->find("width"); w && w->size() >= 2) {
            return std::max(0.0, w->number_at(1) * 1000.0);
        }
    }
    if (const auto* w = node.find("width"); w && w->size() >= 2) {
        return std::max(0.0, w->number_at(1) * 1000.0);
    }
    return 0.0;
}

bool prim_filled(const KiCadSExpr& node) {
    if (const auto* fl = node.find("fill"); fl && fl->size() >= 2 && !fl->items[1].is_list) {
        const std::string& v = fl->items[1].atom;
        return v != "no" && v != "none";
    }
    return true;
}

std::vector<Shape> build_exact_pad_shapes(const KiCadPad& pad, const KiCadSExpr* pad_node) {
    std::vector<Shape> out;
    const Vec2 center = pad.position_um + kicad_rotate_um(pad.drill_offset_um, pad.rotation_deg);
    const double hx = std::max(0.0, pad.size_um.x * 0.5);
    const double hy = std::max(0.0, pad.size_um.y * 0.5);

    if (pad.pad_shape == "roundrect") {
        double rratio = 0.25;
        if (pad_node) {
            if (const auto* rr = pad_node->find("roundrect_rratio"); rr && rr->size() >= 2) {
                const double parsed = rr->number_at(1);
                if (std::isfinite(parsed)) rratio = std::clamp(parsed, 0.0, 0.5);
            }
        }
        const double r = rratio * std::min(pad.size_um.x, pad.size_um.y);
        if (r > kEps) {
            const double ix = std::max(0.0, hx - r);
            const double iy = std::max(0.0, hy - r);
            if (ix <= kEps && iy <= kEps) {
                out.push_back(Shape::circle(center, r));
                return out;
            }
            constexpr int kSteps = 8;
            const Vec2 cc[4] = {{ix, iy}, {-ix, iy}, {-ix, -iy}, {ix, -iy}};
            const double sa[4] = {0.0, 0.5 * kPi, kPi, 1.5 * kPi};
            std::vector<Vec2> pts;
            pts.reserve(4 * (kSteps + 1));
            for (int q = 0; q < 4; ++q) {
                for (int k = 0; k <= kSteps; ++k) {
                    const double ang = sa[q] + (0.5 * kPi * static_cast<double>(k)) / kSteps;
                    const Vec2 local{cc[q].x + r * std::cos(ang), cc[q].y + r * std::sin(ang)};
                    pts.push_back(center + kicad_rotate_um(local, pad.rotation_deg));
                }
            }
            out.push_back(Shape::polygon(std::move(pts)));
            return out;
        }
    } else if (pad.pad_shape == "trapezoid") {
        double dx = 0.0;
        double dy = 0.0;
        if (pad_node) {
            if (const auto* rd = pad_node->find("rect_delta"); rd && rd->size() >= 3) {
                dx = rd->number_at(1) * 1000.0;
                dy = rd->number_at(2) * 1000.0;
            }
        }
        std::vector<Vec2> corners = {
            center + kicad_rotate_um({-hx - 0.5 * dy, -hy - 0.5 * dx}, pad.rotation_deg),
            center + kicad_rotate_um({hx + 0.5 * dy, -hy + 0.5 * dx}, pad.rotation_deg),
            center + kicad_rotate_um({hx - 0.5 * dy, hy - 0.5 * dx}, pad.rotation_deg),
            center + kicad_rotate_um({-hx + 0.5 * dy, hy + 0.5 * dx}, pad.rotation_deg),
        };
        out.push_back(Shape::polygon(std::move(corners)));
        return out;
    } else if (pad.pad_shape == "custom") {
        if (pad.size_um.x > 0.0 && pad.size_um.y > 0.0) {
            out.push_back(pad.copper_shape_world());
        }
        if (const KiCadSExpr* prims = pad_node ? pad_node->find("primitives") : nullptr) {
            auto xform = [&](Vec2 p_local) -> Vec2 {
                return pad.position_um + kicad_rotate_um(p_local, pad.rotation_deg);
            };
            for (std::size_t i = 1; i < prims->size(); ++i) {
                const auto& item = prims->items[i];
                if (!item.is_list) continue;
                const std::string& h = item.head();
                const double sr = 0.5 * read_stroke_width_um(item);
                if (h == "gr_poly") {
                    if (const auto* pts_node = item.find("pts")) {
                        std::vector<Vec2> pts;
                        for (std::size_t k = 1; k < pts_node->size(); ++k) {
                            const auto& pt = pts_node->items[k];
                            if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                                pts.push_back(xform({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0}));
                            }
                        }
                        if (pts.size() >= 3 && prim_filled(item)) out.push_back(Shape::polygon(std::move(pts)));
                    }
                } else if (h == "gr_rect") {
                    const auto* st = item.find("start");
                    const auto* en = item.find("end");
                    if (st && en && st->size() >= 3 && en->size() >= 3 && prim_filled(item)) {
                        const double x0 = st->number_at(1) * 1000.0;
                        const double y0 = st->number_at(2) * 1000.0;
                        const double x1 = en->number_at(1) * 1000.0;
                        const double y1 = en->number_at(2) * 1000.0;
                        out.push_back(Shape::polygon({xform({x0, y0}), xform({x1, y0}), xform({x1, y1}), xform({x0, y1})}));
                    }
                } else if (h == "gr_line") {
                    const auto* st = item.find("start");
                    const auto* en = item.find("end");
                    if (st && en && st->size() >= 3 && en->size() >= 3) {
                        out.push_back(Shape::capsule(
                            xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0}),
                            xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}), sr));
                    }
                } else if (h == "gr_circle") {
                    const auto* ct = item.find("center");
                    const auto* en = item.find("end");
                    if (ct && en && ct->size() >= 3 && en->size() >= 3) {
                        const Vec2 c = xform({ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0});
                        const Vec2 e = xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0});
                        const double r = norm(e - c);
                        if (r > kEps) out.push_back(Shape::circle(c, r + sr));
                    }
                }
            }
        }
        if (!out.empty()) return out;
    }

    out.push_back(pad.copper_shape_world());
    return out;
}

std::vector<ExactPad> collect_exact_pads(const KiCadPcb& pcb) {
    std::vector<ExactPad> out;
    for (const auto& fp : pcb.footprints) {
        std::vector<const KiCadSExpr*> pad_nodes;
        if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
            pad_nodes = pcb.root.items[fp.top_level_index].find_all("pad");
        }
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const KiCadPad& pad = fp.pads[pi];
            const KiCadSExpr* pn = (pi < pad_nodes.size()) ? pad_nodes[pi] : nullptr;
            ExactPad ep;
            ep.pad = &pad;
            ep.ref_label = fp.reference.empty() ? ("pad:" + pad.pad_number) : (fp.reference + ":" + pad.pad_number);
            ep.shapes = build_exact_pad_shapes(pad, pn);
            for (const auto& sh : ep.shapes) ep.bbox.add(sh.bbox());
            out.push_back(std::move(ep));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Reference-plane, layer, and signal classification helpers
// ---------------------------------------------------------------------------

bool zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& z) {
    if (z.name == "$teardrop_padvia$") return true;
    if (z.top_level_index > 0 && z.top_level_index < pcb.root.size()) {
        const auto& znode = pcb.root.items[z.top_level_index];
        if (const auto* attr = znode.find("attr"); attr && attr->find("teardrop")) return true;
    }
    return false;
}

std::vector<std::string> expand_zone_copper_layers(const KiCadPcb& pcb,
                                                   const std::vector<std::string>& declared) {
    const auto board_cu = pcb.copper_layer_names();
    std::vector<std::string> out;
    auto push_u = [&](const std::string& l) {
        if (std::find(out.begin(), out.end(), l) == out.end()) out.push_back(l);
    };
    for (const auto& tok : declared) {
        if (tok == "*.Cu") {
            for (const auto& l : board_cu) push_u(l);
        } else if (tok == "F&B.Cu") {
            for (const auto& l : board_cu) {
                if (pcb.is_outer_copper_layer(l)) push_u(l);
            }
        } else if (tok == "*.Inner.Cu") {
            for (const auto& l : board_cu) {
                if (pcb.is_inner_copper_layer(l)) push_u(l);
            }
        } else {
            push_u(tok);
        }
    }
    return out;
}

std::vector<std::string> adjacent_copper_layers(const KiCadPcb& pcb, std::string_view layer) {
    std::pair<std::string, std::string> adj;
    if (pcb.stackup.has_stackup && !pcb.stackup.copper_layers.empty()) {
        adj = pcb.stackup.adjacent_copper_layers(layer);
    }
    if (adj.first.empty() && adj.second.empty()) {
        const auto cu = pcb.copper_layer_names();
        for (std::size_t i = 0; i < cu.size(); ++i) {
            if (cu[i] == layer) {
                if (i > 0) adj.first = cu[i - 1];
                if (i + 1 < cu.size()) adj.second = cu[i + 1];
                break;
            }
        }
    }
    std::vector<std::string> out;
    if (!adj.first.empty()) out.push_back(adj.first);
    if (!adj.second.empty()) out.push_back(adj.second);
    return out;
}

std::vector<std::string> tokenize_upper(std::string_view name) {
    std::string up = to_upper_ascii(name);
    std::vector<std::string> toks;
    std::string cur;
    for (char c : up) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-') {
            cur.push_back(c);
        } else if (!cur.empty()) {
            toks.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) toks.push_back(cur);
    return toks;
}

std::string leaf_upper(std::string_view name) {
    const std::size_t pos = name.find_last_of('/');
    return to_upper_ascii(pos == std::string_view::npos ? name : name.substr(pos + 1));
}

bool is_reference_net_name(std::string_view name) {
    const std::string up = leaf_upper(name);
    if (up.empty()) return false;
    if (up == "GND" || up == "AGND" || up == "DGND" || up == "PGND" || up == "GNDREF" ||
        up == "VSS" || up == "AVSS" || up == "DVSS" || up == "0V" || up == "EARTH" ||
        up == "VCC" || up == "VDD" || up == "VBUS" || up == "VBAT" || up == "VIN" ||
        up == "VOUT" || up == "3V3" || up == "5V" || up == "12V" || up == "1V8" || up == "1V2" ||
        up == "2V5" || up == "+3V3" || up == "+3.3V" || up == "+5V" || up == "+12V" ||
        up == "+1V8" || up == "+1.8V" || up == "+1V2" || up == "+2V5" || up == "PWR") {
        return true;
    }
    if (up.find("GND") != std::string::npos || up.find("VSS") != std::string::npos ||
        up.rfind("VCC", 0) == 0 || up.rfind("VDD", 0) == 0 || up.rfind("+3V", 0) == 0 ||
        up.rfind("+5V", 0) == 0 || up.rfind("+12V", 0) == 0 || up.rfind("+3.3", 0) == 0) {
        return true;
    }
    return false;
}

std::set<std::string> detect_reference_nets(const KiCadPcb& pcb,
                                            const AntipadSlotAuditOptions& options) {
    if (!options.reference_nets.empty()) {
        return std::set<std::string>(options.reference_nets.begin(), options.reference_nets.end());
    }
    std::set<std::string> power_layers;
    for (const auto& l : pcb.layers) {
        if (l.kind == KiCadLayerKind::Power) power_layers.insert(l.canonical_name);
    }
    std::set<std::string> refs;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty() || zone_is_teardrop(pcb, z)) continue;
        bool on_power = false;
        for (const auto& l : expand_zone_copper_layers(pcb, z.layers)) {
            if (power_layers.count(l)) on_power = true;
        }
        if (on_power || is_reference_net_name(z.net_name)) {
            refs.insert(z.net_name);
        }
    }
    return refs;
}

bool is_switching_loop_net(std::string_view net_name) {
    const std::string up = leaf_upper(net_name);
    const auto toks = tokenize_upper(up);
    static constexpr std::string_view kSwExact[] = {
        "SW", "SW1", "SW2", "SW3", "LX", "LX1", "LX2", "LXO", "PH", "PHASE", "PHASE1",
        "PHASE2", "VSW", "BOOT", "BST", "VBST", "SWNODE", "HDRV", "LDRV", "UGATE",
        "LGATE", "HGATE", "DRAIN",
    };
    for (std::string_view k : kSwExact) {
        if (up == k) return true;
    }
    for (const std::string& t : toks) {
        if (t == "SW" || t == "LX" || t == "LXO" || t == "VSW" || t == "BST" || t == "VBST" ||
            t == "SWNODE" || t == "BOOT" || t == "PHASE" || t == "HDRV" || t == "LDRV" ||
            t == "UGATE" || t == "LGATE") {
            return true;
        }
    }
    return false;
}

bool is_clock_or_high_speed_net(std::string_view net_name) {
    const std::string up = leaf_upper(net_name);
    const auto toks = tokenize_upper(up);
    static constexpr std::string_view kHsTok[] = {
        "CLK", "CLOCK", "MCLK", "SCLK", "BCLK", "LRCLK", "PCLK", "HCLK", "FCLK",
        "REFCLK", "SYSCLK", "SWCLK", "TCK", "XIN", "XOUT", "XTAL", "OSC", "TCXO",
        "PLL", "DQS", "DDR", "LPDDR", "SDRAM", "DRAM", "DIFF", "USB", "HDMI", "TMDS",
        "ETH", "RGMII", "RMII", "PCIE", "LVDS", "MIPI", "CSI", "DSI", "QSPI", "OSPI",
        "SDIO", "EMMC", "SATA", "SFP", "SGMII", "SERDES", "ULPI", "DP", "DM", "D+", "D-",
    };
    for (const std::string& t : toks) {
        for (std::string_view k : kHsTok) {
            if (t == k) return true;
        }
        if (t.rfind("CLK", 0) == 0 || t.rfind("DQS", 0) == 0 || t.rfind("DDR", 0) == 0 ||
            t.rfind("XTAL", 0) == 0 || t.rfind("LVDS", 0) == 0 || t.rfind("HDMI", 0) == 0 ||
            t.rfind("PCIE", 0) == 0 || t.rfind("TMDS", 0) == 0 || t.rfind("USB", 0) == 0) {
            return true;
        }
    }
    return false;
}

std::string classify_signal_net(const std::string& net_name,
                                const std::set<std::string>& diff_pair_nets,
                                const KiCadDesignRules* rules) {
    if (diff_pair_nets.count(net_name)) return "diff_pair";
    if (is_switching_loop_net(net_name)) return "switching_loop";
    if (is_clock_or_high_speed_net(net_name)) return "clock_high_speed";
    if (rules) {
        for (const auto& cls : rules->net_classes_for_net(net_name)) {
            const std::string up = to_upper_ascii(cls);
            if (up.find("DIFF") != std::string::npos || up.find("USB") != std::string::npos ||
                up.find("PCIE") != std::string::npos || up.find("HDMI") != std::string::npos ||
                up.find("LVDS") != std::string::npos) {
                return "diff_pair";
            }
            if (up.find("CLK") != std::string::npos || up.find("HIGH") != std::string::npos ||
                up.find("DDR") != std::string::npos) {
                return "clock_high_speed";
            }
            if (up.find("SW") != std::string::npos || up.find("BUCK") != std::string::npos) {
                return "switching_loop";
            }
        }
    }
    return "signal";
}

bool is_critical_classification(std::string_view cls) {
    return cls == "diff_pair" || cls == "clock_high_speed" || cls == "switching_loop";
}

// ---------------------------------------------------------------------------
// Spatial polygon grid for fast refilled-plane copper queries
// ---------------------------------------------------------------------------

bool segment_crossing_t(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double& t_out) {
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double denom = cross(r, s);
    if (std::abs(denom) < 1e-12) return false;
    const Vec2 qp = c - a;
    const double t = cross(qp, s) / denom;
    const double u = cross(qp, r) / denom;
    if (t >= -1e-9 && t <= 1.0 + 1e-9 && u >= -1e-7 && u <= 1.0 + 1e-7) {
        t_out = std::clamp(t, 0.0, 1.0);
        return true;
    }
    return false;
}

struct FilledPolyGrid {
    struct Edge {
        Vec2 a;
        Vec2 b;
        Box bbox;
    };
    Box bounds;
    double cell_um = 2000.0;
    int nx = 1;
    int ny = 1;
    std::vector<const KiCadFilledPolygon*> polys;
    std::vector<Box> poly_boxes;
    std::vector<Edge> edges;
    std::vector<std::vector<std::size_t>> poly_cells;
    std::vector<std::vector<std::size_t>> edge_cells;
    mutable std::vector<int> edge_stamp;
    mutable int cur_stamp = 0;

    static FilledPolyGrid build(const std::vector<const KiCadFilledPolygon*>& input) {
        FilledPolyGrid g;
        for (const auto* poly : input) {
            if (!poly || poly->pts_um.size() < 3) continue;
            Box pb = poly->bbox_um;
            if (pb.empty()) {
                for (const Vec2& p : poly->pts_um) pb.add(p);
            }
            g.polys.push_back(poly);
            g.poly_boxes.push_back(pb);
            g.bounds.add(pb);
        }
        if (g.polys.empty() || g.bounds.empty()) return g;
        const double sx = std::max(1.0, g.bounds.x1 - g.bounds.x0);
        const double sy = std::max(1.0, g.bounds.y1 - g.bounds.y0);
        g.cell_um = std::clamp(std::max(sx, sy) / 32.0, 500.0, 10000.0);
        g.nx = std::clamp(static_cast<int>(std::ceil(sx / g.cell_um)) + 1, 1, 64);
        g.ny = std::clamp(static_cast<int>(std::ceil(sy / g.cell_um)) + 1, 1, 64);
        const std::size_t ncells = static_cast<std::size_t>(g.nx) * static_cast<std::size_t>(g.ny);
        g.poly_cells.resize(ncells);
        g.edge_cells.resize(ncells);

        for (std::size_t pi = 0; pi < g.polys.size(); ++pi) {
            const Box& pb = g.poly_boxes[pi];
            const int x0 = g.cx(pb.x0 - 1.0);
            const int x1 = g.cx(pb.x1 + 1.0);
            const int y0 = g.cy(pb.y0 - 1.0);
            const int y1 = g.cy(pb.y1 + 1.0);
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    g.poly_cells[static_cast<std::size_t>(y * g.nx + x)].push_back(pi);
                }
            }
            const auto& pts = g.polys[pi]->pts_um;
            const std::size_t n = pts.size();
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 a = pts[i];
                const Vec2 b = pts[(i + 1) % n];
                Box eb;
                eb.add(a);
                eb.add(b);
                const std::size_t ei = g.edges.size();
                g.edges.push_back({a, b, eb});
                const int ex0 = g.cx(eb.x0 - 1.0);
                const int ex1 = g.cx(eb.x1 + 1.0);
                const int ey0 = g.cy(eb.y0 - 1.0);
                const int ey1 = g.cy(eb.y1 + 1.0);
                for (int y = ey0; y <= ey1; ++y) {
                    for (int x = ex0; x <= ex1; ++x) {
                        g.edge_cells[static_cast<std::size_t>(y * g.nx + x)].push_back(ei);
                    }
                }
            }
        }
        g.edge_stamp.assign(g.edges.size(), 0);
        return g;
    }

    int cx(double x) const {
        return std::clamp(static_cast<int>(std::floor((x - bounds.x0) / cell_um)), 0, nx - 1);
    }
    int cy(double y) const {
        return std::clamp(static_cast<int>(std::floor((y - bounds.y0) / cell_um)), 0, ny - 1);
    }

    bool point_in_copper(Vec2 p) const {
        if (polys.empty() || !bounds.contains(p)) return false;
        const std::size_t cid = static_cast<std::size_t>(cy(p.y) * nx + cx(p.x));
        for (std::size_t pi : poly_cells[cid]) {
            if (!poly_boxes[pi].contains(p)) continue;
            if (point_in_polygon(p, polys[pi]->pts_um)) return true;
        }
        return false;
    }

    std::vector<double> collect_segment_ts(Vec2 a, Vec2 b) const {
        std::vector<double> ts = {0.0, 1.0};
        if (edges.empty()) return ts;
        Box sb;
        sb.add(a);
        sb.add(b);
        if (!boxes_overlap(sb, bounds, 1.0)) return ts;
        ++cur_stamp;
        const int x0 = cx(sb.x0 - 1.0);
        const int x1 = cx(sb.x1 + 1.0);
        const int y0 = cy(sb.y0 - 1.0);
        const int y1 = cy(sb.y1 + 1.0);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                for (std::size_t ei : edge_cells[static_cast<std::size_t>(y * nx + x)]) {
                    if (edge_stamp[ei] == cur_stamp) continue;
                    edge_stamp[ei] = cur_stamp;
                    const Edge& e = edges[ei];
                    if (!boxes_overlap(sb, e.bbox, 1.0)) continue;
                    double t = 0.0;
                    if (segment_crossing_t(a, b, e.a, e.b, t)) {
                        ts.push_back(t);
                    }
                }
            }
        }
        std::sort(ts.begin(), ts.end());
        std::vector<double> uniq;
        uniq.reserve(ts.size());
        for (double t : ts) {
            if (uniq.empty() || t - uniq.back() > 1e-8) uniq.push_back(t);
        }
        return uniq;
    }

    // Maximum contiguous filled copper run length along segment (a, b).
    double max_copper_web_along_segment(Vec2 a, Vec2 b) const {
        const double total_len = norm(b - a);
        if (total_len <= kEps || polys.empty()) return 0.0;
        const std::vector<double> ts = collect_segment_ts(a, b);
        double best_run = 0.0;
        double cur_run = 0.0;
        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            const double dt = ts[i + 1] - ts[i];
            const double sub_len = dt * total_len;
            if (sub_len <= 0.5) continue;  // Ignore zero-width keyhole bridges.
            const Vec2 mid = a + (b - a) * (0.5 * (ts[i] + ts[i + 1]));
            if (point_in_copper(mid)) {
                cur_run += sub_len;
                best_run = std::max(best_run, cur_run);
            } else {
                cur_run = 0.0;
            }
        }
        return best_run;
    }

    // Sub-intervals along (a, b) that lie OUTSIDE refilled copper (i.e. over a void).
    std::vector<std::pair<double, double>> void_intervals_along_segment(Vec2 a, Vec2 b) const {
        std::vector<std::pair<double, double>> out;
        const double total_len = norm(b - a);
        if (total_len <= kEps) return out;
        if (polys.empty()) {
            out.emplace_back(0.0, 1.0);
            return out;
        }
        const std::vector<double> ts = collect_segment_ts(a, b);
        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            const double dt = ts[i + 1] - ts[i];
            if (dt * total_len <= 0.5) continue;
            const Vec2 mid = a + (b - a) * (0.5 * (ts[i] + ts[i + 1]));
            if (!point_in_copper(mid)) {
                if (!out.empty() && ts[i] - out.back().second <= 1e-5) {
                    out.back().second = ts[i + 1];
                } else {
                    out.emplace_back(ts[i], ts[i + 1]);
                }
            }
        }
        return out;
    }

    // Distance from `origin` along unit `dir` until entering refilled copper (up to `max_dist`).
    std::optional<double> ray_to_copper_distance(Vec2 origin, Vec2 dir, double max_dist) const {
        if (max_dist <= kEps || polys.empty()) return std::nullopt;
        const Vec2 end = origin + dir * max_dist;
        const std::vector<double> ts = collect_segment_ts(origin, end);
        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            const double sub_len = (ts[i + 1] - ts[i]) * max_dist;
            if (sub_len <= 0.5) continue;
            const Vec2 mid = origin + dir * (0.5 * (ts[i] + ts[i + 1]) * max_dist);
            if (point_in_copper(mid)) {
                return ts[i] * max_dist;
            }
        }
        return std::nullopt;
    }
};

// ---------------------------------------------------------------------------
// 1D interval utilities in [0, 1]
// ---------------------------------------------------------------------------

void merge_intervals(std::vector<std::pair<double, double>>& ivs) {
    if (ivs.empty()) return;
    std::sort(ivs.begin(), ivs.end());
    std::vector<std::pair<double, double>> out;
    out.reserve(ivs.size());
    for (const auto& iv : ivs) {
        if (iv.second <= iv.first + 1e-9) continue;
        if (out.empty() || iv.first > out.back().second + 1e-7) {
            out.push_back(iv);
        } else {
            out.back().second = std::max(out.back().second, iv.second);
        }
    }
    ivs = std::move(out);
}

std::vector<std::pair<double, double>> intersect_intervals(
    const std::vector<std::pair<double, double>>& a,
    const std::vector<std::pair<double, double>>& b) {
    std::vector<std::pair<double, double>> out;
    for (const auto& ia : a) {
        for (const auto& ib : b) {
            const double lo = std::max(ia.first, ib.first);
            const double hi = std::min(ia.second, ib.second);
            if (hi > lo + 1e-9) out.emplace_back(lo, hi);
        }
    }
    merge_intervals(out);
    return out;
}

std::vector<std::pair<double, double>> subtract_intervals(
    const std::vector<std::pair<double, double>>& a,
    const std::vector<std::pair<double, double>>& b) {
    if (b.empty()) return a;
    std::vector<std::pair<double, double>> cur = a;
    for (const auto& ib : b) {
        std::vector<std::pair<double, double>> next;
        for (const auto& ia : cur) {
            if (ib.second <= ia.first + 1e-9 || ib.first >= ia.second - 1e-9) {
                next.push_back(ia);
            } else {
                if (ib.first > ia.first + 1e-9) next.emplace_back(ia.first, ib.first);
                if (ib.second < ia.second - 1e-9) next.emplace_back(ib.second, ia.second);
            }
        }
        cur = std::move(next);
    }
    merge_intervals(cur);
    return cur;
}

bool segment_circle_interval(Vec2 a, Vec2 b, Vec2 center, double radius,
                             double& t0_out, double& t1_out) {
    const Vec2 d = b - a;
    const double A = dot(d, d);
    if (A <= 1e-18) {
        if (norm(a - center) <= radius) {
            t0_out = 0.0;
            t1_out = 1.0;
            return true;
        }
        return false;
    }
    const Vec2 f = a - center;
    const double B = 2.0 * dot(f, d);
    const double C = dot(f, f) - radius * radius;
    const double disc = B * B - 4.0 * A * C;
    if (disc < 0.0) return false;
    const double sq = std::sqrt(std::max(0.0, disc));
    const double r0 = (-B - sq) / (2.0 * A);
    const double r1 = (-B + sq) / (2.0 * A);
    const double lo = std::max(0.0, r0);
    const double hi = std::min(1.0, r1);
    if (hi <= lo + 1e-9) return false;
    t0_out = lo;
    t1_out = hi;
    return true;
}

// Exact interval along segment (a, b) inside the oriented rectangle connecting two merged holes.
bool segment_oriented_box_interval(Vec2 a, Vec2 b, Vec2 origin, Vec2 u, Vec2 v,
                                   double u_min, double u_max, double v_min, double v_max,
                                   double& t0_out, double& t1_out) {
    double t0 = 0.0;
    double t1 = 1.0;
    const Vec2 d = b - a;
    auto clip = [&](double p0, double dp, double lo, double hi) -> bool {
        if (std::abs(dp) <= 1e-12) {
            return p0 >= lo && p0 <= hi;
        }
        double ta = (lo - p0) / dp;
        double tb = (hi - p0) / dp;
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        return t1 > t0 + 1e-9;
    };
    if (!clip(dot(a - origin, u), dot(d, u), u_min, u_max)) return false;
    if (!clip(dot(a - origin, v), dot(d, v), v_min, v_max)) return false;
    t0_out = t0;
    t1_out = t1;
    return true;
}

struct Dsu {
    std::vector<int> parent;
    explicit Dsu(std::size_t n) : parent(n) {
        std::iota(parent.begin(), parent.end(), 0);
    }
    int find(int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[static_cast<std::size_t>(b)] = a;
    }
};

struct RoutedSeg {
    Vec2 a;
    Vec2 b;
    double half_w = 0.0;
    std::string layer;
    std::string net_name;
    int arc_id = -1;
    std::size_t orig_idx = 0;
    std::string ref_label;
    Box bbox;
};

std::vector<RoutedSeg> collect_routed_segments(const KiCadPcb& pcb) {
    std::vector<RoutedSeg> out;
    out.reserve(pcb.segments.size() + pcb.arcs.size() * 8);
    for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
        const auto& s = pcb.segments[i];
        if (norm(s.end_um - s.start_um) <= kEps) continue;
        RoutedSeg rs;
        rs.a = s.start_um;
        rs.b = s.end_um;
        rs.half_w = 0.5 * std::max(0.0, s.width_um);
        rs.layer = s.layer;
        rs.net_name = s.net_name;
        rs.arc_id = -1;
        rs.orig_idx = i;
        rs.ref_label = "track#" + std::to_string(i);
        rs.bbox.add(rs.a);
        rs.bbox.add(rs.b);
        rs.bbox = rs.bbox.inflated(rs.half_w);
        out.push_back(std::move(rs));
    }
    for (std::size_t ai = 0; ai < pcb.arcs.size(); ++ai) {
        const auto chords = pcb.arcs[ai].chords();
        for (const auto& ch : chords) {
            if (norm(ch.end_um - ch.start_um) <= kEps) continue;
            RoutedSeg rs;
            rs.a = ch.start_um;
            rs.b = ch.end_um;
            rs.half_w = 0.5 * std::max(0.0, ch.width_um);
            rs.layer = ch.layer;
            rs.net_name = ch.net_name;
            rs.arc_id = static_cast<int>(ai);
            rs.orig_idx = ai;
            rs.ref_label = "arc#" + std::to_string(ai);
            rs.bbox.add(rs.a);
            rs.bbox.add(rs.b);
            rs.bbox = rs.bbox.inflated(rs.half_w);
            out.push_back(std::move(rs));
        }
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Merged Plane Antipad Slot Audit (`merged_plane_antipad_slot`)
// ---------------------------------------------------------------------------

std::vector<MergedPlaneAntipadSlotFinding> audit_merged_plane_antipad_slots(
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules,
    const AntipadSlotAuditOptions& options,
    int* out_planes_checked,
    int* out_slots_evaluated) {
    if (out_planes_checked) *out_planes_checked = 0;
    if (out_slots_evaluated) *out_slots_evaluated = 0;

    std::vector<MergedPlaneAntipadSlotFinding> findings;
    const std::set<std::string> ref_nets = detect_reference_nets(pcb, options);
    if (ref_nets.empty()) return findings;

    // Group non-keepout, non-teardrop reference zones by (layer, net_name).
    struct PlaneZoneGroup {
        std::string layer;
        std::string net_name;
        double clearance_um = 0.0;
        double min_thickness_um = 0.0;
        std::vector<const KiCadZone*> zones;
        std::vector<const KiCadFilledPolygon*> filled_polys;
    };
    std::map<std::pair<std::string, std::string>, PlaneZoneGroup> planes;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty() || zone_is_teardrop(pcb, z)) continue;
        if (!ref_nets.count(z.net_name)) continue;
        const auto zlayers = expand_zone_copper_layers(pcb, z.layers);
        for (const auto& l : zlayers) {
            auto& grp = planes[{l, z.net_name}];
            grp.layer = l;
            grp.net_name = z.net_name;
            grp.clearance_um = std::max(grp.clearance_um, z.clearance_um);
            grp.min_thickness_um = std::max(grp.min_thickness_um, z.min_thickness_um);
            grp.zones.push_back(&z);
        }
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            auto& grp = planes[{fp.layer, z.net_name}];
            grp.layer = fp.layer;
            grp.net_name = z.net_name;
            grp.clearance_um = std::max(grp.clearance_um, z.clearance_um);
            grp.min_thickness_um = std::max(grp.min_thickness_um, z.min_thickness_um);
            if (std::find(grp.zones.begin(), grp.zones.end(), &z) == grp.zones.end()) {
                grp.zones.push_back(&z);
            }
            grp.filled_polys.push_back(&fp);
        }
    }
    if (planes.empty()) return findings;

    // Discover differential-pair nets deterministically for crossed-trace classification.
    std::set<std::string> diff_pair_nets;
    for (const auto& p : read_pair_intents_from_pcb(pcb)) {
        diff_pair_nets.insert(p.net_p);
        diff_pair_nets.insert(p.net_n);
    }
    for (const auto& p : discover_diff_pairs_by_name(pcb)) {
        diff_pair_nets.insert(p.net_p);
        diff_pair_nets.insert(p.net_n);
    }

    const std::vector<ExactPad> exact_pads = collect_exact_pads(pcb);
    const std::vector<RoutedSeg> all_routed = collect_routed_segments(pcb);
    std::map<std::string, std::vector<const RoutedSeg*>> routed_by_layer;
    for (const auto& rs : all_routed) {
        if (!rs.net_name.empty()) routed_by_layer[rs.layer].push_back(&rs);
    }

    const double rules_clr = (rules && rules->board_rules.min_clearance_um)
                                 ? *rules->board_rules.min_clearance_um
                                 : 0.0;
    const double rules_hole_clr = (rules && rules->board_rules.min_hole_clearance_um)
                                      ? *rules->board_rules.min_hole_clearance_um
                                      : 0.0;

    for (const auto& [key, grp] : planes) {
        (void)key;
        if (out_planes_checked) ++(*out_planes_checked);

        const bool has_filled = !grp.filled_polys.empty();
        const AntipadSlotSource source =
            has_filled ? AntipadSlotSource::RefilledZonePolygon : AntipadSlotSource::UnrefilledAntipadUnion;
        const double plane_clr =
            std::max({grp.clearance_um > 0.0 ? grp.clearance_um : options.default_plane_clearance_um,
                      rules_clr});
        const double hole_clr = std::max(plane_clr, rules_hole_clr);

        FilledPolyGrid grid;
        if (has_filled) grid = FilledPolyGrid::build(grp.filled_polys);

        // Compute zone footprint test (outline polygons if present, else filled-polygon bbox).
        std::vector<const std::vector<Vec2>*> outlines;
        Box zone_bbox;
        for (const KiCadZone* z : grp.zones) {
            if (z->outline_um.size() >= 3) {
                outlines.push_back(&z->outline_um);
                for (const Vec2& p : z->outline_um) zone_bbox.add(p);
            }
        }
        if (outlines.empty()) {
            zone_bbox = grid.bounds;
        }
        if (zone_bbox.empty()) continue;

        auto in_zone_footprint = [&](Vec2 c, double r_ap) -> bool {
            if (!boxes_overlap(Box{c.x - r_ap, c.y - r_ap, c.x + r_ap, c.y + r_ap}, zone_bbox)) {
                return false;
            }
            if (outlines.empty()) return true;
            for (const auto* poly : outlines) {
                if (point_in_polygon(c, *poly) || dist_point_polyline_closed(c, *poly) <= r_ap) {
                    return true;
                }
            }
            return false;
        };

        struct AntipadHole {
            Vec2 pos;
            double base_radius = 0.0;
            double antipad_radius = 0.0;
            std::vector<Shape> copper_shapes;
            std::string net_name;
        };
        std::vector<AntipadHole> holes;

        // 1. Foreign vias piercing this plane layer.
        for (const auto& via : pcb.vias) {
            const bool spans = via.span_layers.empty() ? (via.via_type == "through")
                                                       : via.spans_layer(grp.layer);
            if (!spans) continue;
            if (!via.free && !via.net_name.empty() && via.net_name == grp.net_name) continue;
            double base_d = std::max(via.size_um, via.drill_um);
            if (via.remove_unused_layers && pcb.is_inner_copper_layer(grp.layer) && via.drill_um > 0.0) {
                base_d = via.drill_um;
            }
            const double base_r = 0.5 * base_d;
            const double r_ap = base_r + plane_clr;
            if (!in_zone_footprint(via.position_um, r_ap)) continue;
            if (has_filled && grid.point_in_copper(via.position_um)) continue;
            AntipadHole h;
            h.pos = via.position_um;
            h.base_radius = base_r;
            h.antipad_radius = r_ap;
            h.copper_shapes.push_back(Shape::circle(via.position_um, base_r));
            h.net_name = via.net_name;
            holes.push_back(std::move(h));
        }

        // 2. Foreign PTH pads and all NPTH holes piercing this plane layer.
        for (const auto& ep : exact_pads) {
            const KiCadPad& pad = *ep.pad;
            const bool is_npth = (pad.pad_type == "np_thru_hole");
            const bool is_pth = (pad.pad_type == "thru_hole");
            if (!is_npth && !is_pth) continue;
            if (is_pth && !pad.net_name.empty() && pad.net_name == grp.net_name) {
                const bool disconnected = (pad.zone_connect.has_value() && *pad.zone_connect == 0);
                if (!disconnected) continue;
            }
            const Vec2 c = pad.position_um + kicad_rotate_um(pad.drill_offset_um, pad.rotation_deg);
            const double max_dim = std::max({pad.drill_um, pad.size_um.x, pad.size_um.y});
            const double base_r = 0.5 * max_dim;
            const double clr = is_npth ? hole_clr : plane_clr;
            const double r_ap = base_r + clr;
            if (!in_zone_footprint(c, r_ap)) continue;
            if (has_filled && grid.point_in_copper(c)) continue;
            AntipadHole h;
            h.pos = c;
            h.base_radius = base_r;
            h.antipad_radius = r_ap;
            h.copper_shapes = is_npth ? std::vector<Shape>{Shape::circle(c, base_r)} : ep.shapes;
            h.net_name = is_npth ? std::string{} : pad.net_name;
            holes.push_back(std::move(h));
        }

        if (holes.size() < 2) continue;

        // Sort holes canonically by (x, y, net_name) for deterministic clustering.
        std::sort(holes.begin(), holes.end(), [](const AntipadHole& a, const AntipadHole& b) {
            return std::tie(a.pos.x, a.pos.y, a.net_name) < std::tie(b.pos.x, b.pos.y, b.net_name);
        });

        double max_antipad_r = 0.0;
        for (const auto& h : holes) max_antipad_r = std::max(max_antipad_r, h.antipad_radius);
        const double extra_search = std::max(options.min_web_um, grp.min_thickness_um) + 150.0;
        const double sweep_x_limit = 2.0 * max_antipad_r + extra_search;

        Dsu dsu(holes.size());
        struct MergedPair {
            std::size_t i = 0;
            std::size_t j = 0;
            double web_um = 0.0;
        };
        std::vector<MergedPair> merged_pairs;

        for (std::size_t i = 0; i < holes.size(); ++i) {
            const auto& hi = holes[i];
            for (std::size_t j = i + 1; j < holes.size(); ++j) {
                const auto& hj = holes[j];
                if (hj.pos.x - hi.pos.x > sweep_x_limit) break;
                const double dist = norm(hj.pos - hi.pos);
                const double pair_limit = hi.antipad_radius + hj.antipad_radius + extra_search;
                if (dist > pair_limit) continue;

                double web_um = 0.0;
                if (has_filled) {
                    web_um = grid.max_copper_web_along_segment(hi.pos, hj.pos);
                } else {
                    double best_shape_d = 1e300;
                    for (const auto& sa : hi.copper_shapes) {
                        for (const auto& sb : hj.copper_shapes) {
                            best_shape_d = std::min(best_shape_d, dist_shape_shape(sa, sb));
                        }
                    }
                    const double clr_a = hi.antipad_radius - hi.base_radius;
                    const double clr_b = hj.antipad_radius - hj.base_radius;
                    web_um = std::max(0.0, best_shape_d - (clr_a + clr_b));
                }

                if (web_um + kEps < options.min_web_um) {
                    dsu.unite(static_cast<int>(i), static_cast<int>(j));
                    merged_pairs.push_back({i, j, web_um});
                }
            }
        }

        // Collect clusters of size >= 2.
        std::map<int, std::vector<std::size_t>> clusters;
        for (std::size_t i = 0; i < holes.size(); ++i) {
            clusters[dsu.find(static_cast<int>(i))].push_back(i);
        }

        std::map<int, std::vector<MergedPair>> cluster_pairs;
        for (const auto& mp : merged_pairs) {
            cluster_pairs[dsu.find(static_cast<int>(mp.i))].push_back(mp);
        }

        const auto adj_layers = adjacent_copper_layers(pcb, grp.layer);

        for (const auto& [root, members] : clusters) {
            if (members.size() < 2) continue;
            if (out_slots_evaluated) ++(*out_slots_evaluated);

            // Compute centroid and principal slot axis u (canonical sign).
            Vec2 centroid{0.0, 0.0};
            for (std::size_t idx : members) centroid = centroid + holes[idx].pos;
            centroid = centroid * (1.0 / static_cast<double>(members.size()));

            double sxx = 0.0, sxy = 0.0, syy = 0.0;
            for (std::size_t idx : members) {
                const Vec2 d = holes[idx].pos - centroid;
                sxx += d.x * d.x;
                sxy += d.x * d.y;
                syy += d.y * d.y;
            }
            Vec2 u{1.0, 0.0};
            if (std::abs(sxy) > 1e-9 || std::abs(sxx - syy) > 1e-9) {
                const double theta = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
                u = {std::cos(theta), std::sin(theta)};
            } else {
                double max_d = -1.0;
                for (std::size_t a = 0; a < members.size(); ++a) {
                    for (std::size_t b = a + 1; b < members.size(); ++b) {
                        const Vec2 diff = holes[members[b]].pos - holes[members[a]].pos;
                        const double d = norm(diff);
                        if (d > max_d) {
                            max_d = d;
                            u = (d > kEps) ? (diff * (1.0 / d)) : Vec2{1.0, 0.0};
                        }
                    }
                }
            }
            if (u.x < -1e-9 || (std::abs(u.x) <= 1e-9 && u.y < 0.0)) {
                u = u * -1.0;
            }
            const Vec2 v{-u.y, u.x};

            double u_min = 1e300, u_max = -1e300;
            double v_min = 1e300, v_max = -1e300;
            std::size_t min_u_idx = members.front();
            std::size_t max_u_idx = members.front();
            double min_u_center = 1e300;
            double max_u_center = -1e300;
            Box cluster_bbox;

            for (std::size_t idx : members) {
                const auto& h = holes[idx];
                const double pu = dot(h.pos - centroid, u);
                const double pv = dot(h.pos - centroid, v);
                if (pu < min_u_center) {
                    min_u_center = pu;
                    min_u_idx = idx;
                }
                if (pu > max_u_center) {
                    max_u_center = pu;
                    max_u_idx = idx;
                }
                u_min = std::min(u_min, pu - h.antipad_radius);
                u_max = std::max(u_max, pu + h.antipad_radius);
                v_min = std::min(v_min, pv - h.antipad_radius);
                v_max = std::max(v_max, pv + h.antipad_radius);
                Box hb;
                hb.add(h.pos);
                cluster_bbox.add(hb.inflated(h.antipad_radius + 200.0));
            }

            // Refine slot boundaries directly from refilled polygon edges when available.
            if (has_filled) {
                const auto& hmin = holes[min_u_idx];
                const auto& hmax = holes[max_u_idx];
                const double ray_lo_max = hmin.antipad_radius + 400.0;
                const double ray_hi_max = hmax.antipad_radius + 400.0;
                if (auto d_lo = grid.ray_to_copper_distance(hmin.pos, u * -1.0, ray_lo_max);
                    d_lo && *d_lo >= 0.5 * hmin.base_radius) {
                    u_min = dot(hmin.pos - centroid, u) - *d_lo;
                }
                if (auto d_hi = grid.ray_to_copper_distance(hmax.pos, u, ray_hi_max);
                    d_hi && *d_hi >= 0.5 * hmax.base_radius) {
                    u_max = dot(hmax.pos - centroid, u) + *d_hi;
                }
                std::size_t mid_idx = members.front();
                double best_mid_d = 1e300;
                for (std::size_t idx : members) {
                    const double d = norm(holes[idx].pos - centroid);
                    if (d < best_mid_d) {
                        best_mid_d = d;
                        mid_idx = idx;
                    }
                }
                const auto& hmid = holes[mid_idx];
                const double ray_v_max = hmid.antipad_radius + 400.0;
                if (auto d_vn = grid.ray_to_copper_distance(hmid.pos, v * -1.0, ray_v_max);
                    d_vn && *d_vn >= 0.5 * hmid.base_radius) {
                    v_min = std::min(v_min, dot(hmid.pos - centroid, v) - *d_vn);
                }
                if (auto d_vp = grid.ray_to_copper_distance(hmid.pos, v, ray_v_max);
                    d_vp && *d_vp >= 0.5 * hmid.base_radius) {
                    v_max = std::max(v_max, dot(hmid.pos - centroid, v) + *d_vp);
                }
            }

            const Vec2 slot_start = centroid + u * u_min;
            const Vec2 slot_end = centroid + u * u_max;
            const double slot_length_um = std::max(0.0, u_max - u_min);
            const double slot_width_um = std::max(0.0, v_max - v_min);

            double min_web = options.min_web_um;
            const auto& cpairs = cluster_pairs[root];
            for (const auto& mp : cpairs) {
                min_web = std::min(min_web, mp.web_um);
            }
            if (cpairs.empty()) min_web = 0.0;

            // Identify adjacent-layer traces crossing over this merged antipad slot.
            std::map<std::pair<std::string, std::string>, CrossedSignalTrace> crossed_by_net_layer;
            for (const std::string& adj_layer : adj_layers) {
                const auto it = routed_by_layer.find(adj_layer);
                if (it == routed_by_layer.end()) continue;
                for (const RoutedSeg* rs : it->second) {
                    if (rs->net_name == grp.net_name) continue;
                    if (!boxes_overlap(rs->bbox, cluster_bbox)) continue;

                    const double seg_len = norm(rs->b - rs->a);
                    if (seg_len <= kEps) continue;

                    std::vector<std::pair<double, double>> slot_ivs;
                    std::vector<std::pair<double, double>> own_hole_ivs;
                    for (std::size_t idx : members) {
                        const auto& h = holes[idx];
                        double t0 = 0.0, t1 = 0.0;
                        if (segment_circle_interval(rs->a, rs->b, h.pos, h.antipad_radius, t0, t1)) {
                            slot_ivs.emplace_back(t0, t1);
                            if (!h.net_name.empty() && h.net_name == rs->net_name) {
                                own_hole_ivs.emplace_back(t0, t1);
                            }
                        }
                    }
                    for (const auto& mp : cpairs) {
                        const auto& ha = holes[mp.i];
                        const auto& hb = holes[mp.j];
                        const Vec2 diff = hb.pos - ha.pos;
                        const double pd = norm(diff);
                        if (pd <= kEps) continue;
                        const Vec2 pu = diff * (1.0 / pd);
                        const Vec2 pv{-pu.y, pu.x};
                        const double half_w = std::min(ha.antipad_radius, hb.antipad_radius);
                        double t0 = 0.0, t1 = 0.0;
                        if (segment_oriented_box_interval(rs->a, rs->b, ha.pos, pu, pv,
                                                          0.0, pd, -half_w, half_w, t0, t1)) {
                            slot_ivs.emplace_back(t0, t1);
                        }
                    }
                    merge_intervals(slot_ivs);
                    if (slot_ivs.empty()) continue;

                    if (has_filled) {
                        const auto void_ivs = grid.void_intervals_along_segment(rs->a, rs->b);
                        slot_ivs = intersect_intervals(slot_ivs, void_ivs);
                        if (slot_ivs.empty()) continue;
                    }

                    // Exclude segments that only touch their own via's antipad without crossing other holes.
                    if (!own_hole_ivs.empty()) {
                        merge_intervals(own_hole_ivs);
                        const auto non_own = subtract_intervals(slot_ivs, own_hole_ivs);
                        double non_own_len = 0.0;
                        for (const auto& iv : non_own) non_own_len += (iv.second - iv.first) * seg_len;
                        if (non_own_len < options.min_crossing_length_um) continue;
                    }

                    double total_cross = 0.0;
                    std::pair<double, double> best_iv = slot_ivs.front();
                    for (const auto& iv : slot_ivs) {
                        const double len = (iv.second - iv.first) * seg_len;
                        total_cross += len;
                        if (len > (best_iv.second - best_iv.first) * seg_len) best_iv = iv;
                    }
                    if (total_cross < options.min_crossing_length_um) continue;

                    const std::string cls = classify_signal_net(rs->net_name, diff_pair_nets, rules);
                    if (!options.include_general_adjacent_signals && !is_critical_classification(cls)) {
                        continue;
                    }

                    const Vec2 entry = rs->a + (rs->b - rs->a) * best_iv.first;
                    const Vec2 exit = rs->a + (rs->b - rs->a) * best_iv.second;
                    auto map_key = std::make_pair(rs->net_name, adj_layer);
                    auto existing = crossed_by_net_layer.find(map_key);
                    if (existing == crossed_by_net_layer.end()) {
                        crossed_by_net_layer.emplace(
                            map_key, CrossedSignalTrace{rs->net_name, adj_layer, cls, entry, exit, total_cross});
                    } else {
                        existing->second.crossing_length_um += total_cross;
                    }
                }
            }

            std::vector<CrossedSignalTrace> crossed_traces;
            std::set<std::string> crossed_net_set;
            bool has_critical = false;
            for (auto& [k, ct] : crossed_by_net_layer) {
                (void)k;
                if (is_critical_classification(ct.classification)) has_critical = true;
                crossed_net_set.insert(ct.net_name);
                crossed_traces.push_back(std::move(ct));
            }

            const bool exceeds_length = (slot_length_um > options.max_slot_length_um + kEps);
            const bool emit = has_critical ||
                              (exceeds_length && !crossed_traces.empty()) ||
                              (options.flag_uncrossed_slots && exceeds_length);
            if (!emit) continue;

            MergedPlaneAntipadSlotFinding f;
            f.code = "merged_plane_antipad_slot";
            f.severity = has_critical ? "error" : "warning";
            f.source = source;
            f.reference_layer = grp.layer;
            f.reference_net = grp.net_name;
            f.start_um = slot_start;
            f.end_um = slot_end;
            f.centroid_um = centroid;
            f.slot_length_um = slot_length_um;
            f.slot_width_um = slot_width_um;
            f.min_web_um = min_web;
            f.required_web_um = options.min_web_um;
            f.max_slot_length_um = options.max_slot_length_um;
            f.hole_count = static_cast<int>(members.size());
            f.hole_positions_um.reserve(members.size());
            for (std::size_t idx : members) f.hole_positions_um.push_back(holes[idx].pos);
            f.crossed_traces = std::move(crossed_traces);
            f.crossed_nets.assign(crossed_net_set.begin(), crossed_net_set.end());

            std::ostringstream rs;
            rs.imbue(std::locale::classic());
            rs << f.hole_count << " holes merge plane antipads on " << grp.layer << " (" << grp.net_name
               << ") into a " << fmt_fixed(slot_length_um / 1000.0, 2) << " x "
               << fmt_fixed(slot_width_um / 1000.0, 2) << " mm slot (min web "
               << fmt_fixed(min_web, 1) << " um < " << fmt_fixed(options.min_web_um, 1) << " um)";
            if (!f.crossed_nets.empty()) {
                rs << " crossed by ";
                for (std::size_t ci = 0; ci < f.crossed_nets.size(); ++ci) {
                    if (ci > 0) rs << ", ";
                    rs << f.crossed_nets[ci];
                }
            }
            f.reason = rs.str();
            findings.push_back(std::move(f));
        }
    }

    return sorted_merged_plane_antipad_slots(findings);
}

// ---------------------------------------------------------------------------
// 2. Same-Net Etching-Sliver Audit (`same_net_etch_sliver`)
// ---------------------------------------------------------------------------

std::vector<SameNetEtchSliverFinding> audit_same_net_etch_slivers(
    const KiCadPcb& pcb,
    const SameNetEtchSliverOptions& options,
    int* out_nets_checked) {
    if (out_nets_checked) *out_nets_checked = 0;

    std::vector<SameNetEtchSliverFinding> findings;
    if (options.min_etch_gap_um <= options.touch_tolerance_um) return findings;

    struct ViaPrim {
        Vec2 pos;
        double radius = 0.0;
        std::size_t orig_idx = 0;
        std::string ref_label;
        Box bbox;
    };
    struct NetLayerBucket {
        std::vector<RoutedSeg> segs;
        std::vector<ViaPrim> vias;
        std::vector<const ExactPad*> pads;
        std::vector<const KiCadFilledPolygon*> filled_polys;
    };

    const std::vector<ExactPad> exact_pads = collect_exact_pads(pcb);
    const std::vector<RoutedSeg> all_routed = collect_routed_segments(pcb);

    std::map<std::pair<std::string, std::string>, NetLayerBucket> buckets;
    std::set<std::string> unique_nets;

    for (const auto& rs : all_routed) {
        if (rs.net_name.empty()) continue;
        unique_nets.insert(rs.net_name);
        buckets[{rs.layer, rs.net_name}].segs.push_back(rs);
    }
    const auto board_cu = pcb.copper_layer_names();
    for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
        const auto& v = pcb.vias[vi];
        if (v.net_name.empty() || v.free) continue;
        unique_nets.insert(v.net_name);
        const auto& layers = v.span_layers.empty() ? board_cu : v.span_layers;
        for (const auto& l : layers) {
            ViaPrim vp;
            vp.pos = v.position_um;
            vp.radius = 0.5 * std::max(0.0, v.size_um);
            vp.orig_idx = vi;
            vp.ref_label = "via#" + std::to_string(vi);
            vp.bbox.add(vp.pos);
            vp.bbox = vp.bbox.inflated(vp.radius);
            buckets[{l, v.net_name}].vias.push_back(std::move(vp));
        }
    }
    for (const auto& ep : exact_pads) {
        if (ep.pad->pad_type == "np_thru_hole" || ep.pad->net_name.empty()) continue;
        unique_nets.insert(ep.pad->net_name);
        for (const auto& l : ep.pad->copper_layers) {
            buckets[{l, ep.pad->net_name}].pads.push_back(&ep);
        }
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            auto it = buckets.find({fp.layer, z.net_name});
            if (it != buckets.end()) {
                it->second.filled_polys.push_back(&fp);
            }
        }
    }

    if (out_nets_checked) *out_nets_checked = static_cast<int>(unique_nets.size());

    const double min_gap = options.touch_tolerance_um;
    const double max_gap = options.min_etch_gap_um;

    for (auto& [key, b] : buckets) {
        const std::string& layer = key.first;
        const std::string& net_name = key.second;
        if (b.segs.empty() && b.vias.empty()) continue;

        std::sort(b.segs.begin(), b.segs.end(), [](const RoutedSeg& x, const RoutedSeg& y) {
            return std::tie(x.bbox.x0, x.bbox.y0, x.orig_idx) < std::tie(y.bbox.x0, y.bbox.y0, y.orig_idx);
        });
        std::sort(b.vias.begin(), b.vias.end(), [](const ViaPrim& x, const ViaPrim& y) {
            return std::tie(x.bbox.x0, x.bbox.y0, x.orig_idx) < std::tie(y.bbox.x0, y.bbox.y0, y.orig_idx);
        });
        std::sort(b.pads.begin(), b.pads.end(), [](const ExactPad* x, const ExactPad* y) {
            return std::tie(x->bbox.x0, x->bbox.y0, x->ref_label) < std::tie(y->bbox.x0, y->bbox.y0, y->ref_label);
        });

        FilledPolyGrid poly_grid;
        if (!b.filled_polys.empty()) poly_grid = FilledPolyGrid::build(b.filled_polys);

        enum class PrimKind { None, Seg, Via, Pad };

        auto point_covered_by_other = [&](Vec2 p, PrimKind ka, std::size_t ia,
                                          PrimKind kb, std::size_t ib) -> bool {
            if (!b.filled_polys.empty() && poly_grid.point_in_copper(p)) return true;

            for (std::size_t si = 0; si < b.segs.size(); ++si) {
                if ((ka == PrimKind::Seg && ia == si) || (kb == PrimKind::Seg && ib == si)) continue;
                const auto& s = b.segs[si];
                if (s.bbox.x0 > p.x + kZeroGap) break;
                if (s.bbox.x1 < p.x - kZeroGap || s.bbox.y0 > p.y + kZeroGap || s.bbox.y1 < p.y - kZeroGap) continue;
                if (dist_point_segment(p, s.a, s.b) <= s.half_w + kZeroGap) return true;
            }
            for (std::size_t vi = 0; vi < b.vias.size(); ++vi) {
                if ((ka == PrimKind::Via && ia == vi) || (kb == PrimKind::Via && ib == vi)) continue;
                const auto& v = b.vias[vi];
                if (v.bbox.x0 > p.x + kZeroGap) break;
                if (v.bbox.x1 < p.x - kZeroGap || v.bbox.y0 > p.y + kZeroGap || v.bbox.y1 < p.y - kZeroGap) continue;
                if (norm(p - v.pos) <= v.radius + kZeroGap) return true;
            }
            for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
                if ((ka == PrimKind::Pad && ia == pi) || (kb == PrimKind::Pad && ib == pi)) continue;
                const auto& pd = *b.pads[pi];
                if (pd.bbox.x0 > p.x + kZeroGap) break;
                if (pd.bbox.x1 < p.x - kZeroGap || pd.bbox.y0 > p.y + kZeroGap || pd.bbox.y1 < p.y - kZeroGap) continue;
                for (const auto& sh : pd.shapes) {
                    if (point_in_shape(p, sh)) return true;
                }
            }
            return false;
        };

        std::map<std::string, SameNetEtchSliverFinding> best_by_dedup_key;

        auto record_sliver = [&](const std::string& dedup_key,
                                 const std::string& pair_kind,
                                 Vec2 pt_a, Vec2 pt_b, double gap_um,
                                 const std::string& ref_a, const std::string& ref_b) {
            auto it = best_by_dedup_key.find(dedup_key);
            if (it != best_by_dedup_key.end() && it->second.gap_um <= gap_um) return;

            SameNetEtchSliverFinding f;
            f.code = "same_net_etch_sliver";
            f.severity = "warning";
            f.pair_kind = pair_kind;
            f.net_name = net_name;
            f.layer = layer;
            f.pos_um = (pt_a + pt_b) * 0.5;
            f.point_a_um = pt_a;
            f.point_b_um = pt_b;
            f.gap_um = gap_um;
            f.min_etch_gap_um = max_gap;
            f.reference_a = ref_a;
            f.reference_b = ref_b;

            std::ostringstream rs;
            rs.imbue(std::locale::classic());
            rs << "same-net etch sliver (" << pair_kind << ") on " << net_name << " (" << layer
               << "): " << fmt_fixed(gap_um, 1) << " um gap (" << fmt_fixed(gap_um / 1000.0, 4)
               << " mm) < " << fmt_fixed(max_gap, 1) << " um between " << ref_a << " and " << ref_b;
            f.reason = rs.str();
            best_by_dedup_key[dedup_key] = std::move(f);
        };

        // 1. Track/Arc vs Track/Arc.
        for (std::size_t i = 0; i < b.segs.size(); ++i) {
            const auto& sa = b.segs[i];
            for (std::size_t j = i + 1; j < b.segs.size(); ++j) {
                const auto& sb = b.segs[j];
                if (sb.bbox.x0 > sa.bbox.x1 + max_gap) break;
                if (sa.arc_id >= 0 && sa.arc_id == sb.arc_id) continue;
                if (!boxes_overlap(sa.bbox, sb.bbox, max_gap)) continue;

                Vec2 p, q;
                ParallelSpan span;
                const double d = closest_points_seg_seg(sa.a, sa.b, sb.a, sb.b, p, q, &span);
                const double gap = d - (sa.half_w + sb.half_w);
                if (gap <= min_gap || gap >= max_gap) continue;

                auto check_witness = [&](Vec2 cp, Vec2 cq) -> bool {
                    const Vec2 diff = cq - cp;
                    const double dn = norm(diff);
                    if (dn <= kEps) return false;
                    const Vec2 u = diff * (1.0 / dn);
                    const Vec2 pa = cp + u * sa.half_w;
                    const Vec2 pb = cq - u * sb.half_w;
                    const Vec2 mid = (pa + pb) * 0.5;
                    if (point_covered_by_other(mid, PrimKind::Seg, i, PrimKind::Seg, j)) return false;
                    const std::string k1 = std::min(sa.ref_label, sb.ref_label);
                    const std::string k2 = std::max(sa.ref_label, sb.ref_label);
                    record_sliver("tt:" + k1 + ":" + k2, "track_track", pa, pb, gap, sa.ref_label, sb.ref_label);
                    return true;
                };

                if (!check_witness(p, q) && span.valid) {
                    const double t0 = span.t0;
                    const double t1 = span.t1;
                    for (double frac : {0.25, 0.75}) {
                        const Vec2 tp = sa.a + (sa.b - sa.a) * (t0 + (t1 - t0) * frac);
                        const Vec2 tq = closest_point_on_segment(tp, sb.a, sb.b);
                        if (check_witness(tp, tq)) break;
                    }
                }
            }
        }

        // 2. Track/Arc vs same-net Pad.
        for (std::size_t i = 0; i < b.segs.size(); ++i) {
            const auto& sa = b.segs[i];
            for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
                const auto& pd = *b.pads[pi];
                if (!boxes_overlap(sa.bbox, pd.bbox, max_gap)) continue;

                double best_d = 1e300;
                Vec2 best_ps, best_pq;
                bool has_best_span = false;
                double best_t0 = 0.0;
                double best_t1 = 0.0;
                for (const auto& sh : pd.shapes) {
                    Vec2 ps, pq;
                    ParallelSpan span;
                    const double d = closest_points_seg_shape(sa.a, sa.b, sh, ps, pq, &span);
                    if (d < best_d) {
                        best_d = d;
                        best_ps = ps;
                        best_pq = pq;
                        has_best_span = span.valid;
                        best_t0 = span.t0;
                        best_t1 = span.t1;
                    }
                }
                const double gap = best_d - sa.half_w;
                if (gap <= min_gap || gap >= max_gap) continue;

                auto check_witness = [&](Vec2 cp, Vec2 cq) -> bool {
                    const Vec2 diff = cq - cp;
                    const double dn = norm(diff);
                    if (dn <= kEps) return false;
                    const Vec2 u = diff * (1.0 / dn);
                    const Vec2 pa = cp + u * sa.half_w;
                    const Vec2 mid = (pa + cq) * 0.5;
                    if (point_covered_by_other(mid, PrimKind::Seg, i, PrimKind::Pad, pi)) return false;
                    record_sliver("tp:" + sa.ref_label + ":" + pd.ref_label, "track_pad",
                                  pa, cq, gap, sa.ref_label, pd.ref_label);
                    return true;
                };

                if (!check_witness(best_ps, best_pq) && has_best_span) {
                    const double t0 = best_t0;
                    const double t1 = best_t1;
                    for (double frac : {0.25, 0.75}) {
                        const Vec2 tp = sa.a + (sa.b - sa.a) * (t0 + (t1 - t0) * frac);
                        Vec2 tq = best_pq;
                        double td = 1e300;
                        for (const auto& sh : pd.shapes) {
                            Vec2 cand_q;
                            const double cd = closest_point_on_shape(tp, sh, cand_q);
                            if (cd < td) {
                                td = cd;
                                tq = cand_q;
                            }
                        }
                        if (std::abs((td - sa.half_w) - gap) <= 1.0 && check_witness(tp, tq)) break;
                    }
                }
            }
        }

        // 3. Same-net Via vs Track/Arc.
        for (std::size_t vi = 0; vi < b.vias.size(); ++vi) {
            const auto& v = b.vias[vi];
            for (std::size_t si = 0; si < b.segs.size(); ++si) {
                const auto& s = b.segs[si];
                if (s.bbox.x0 > v.bbox.x1 + max_gap) break;
                if (!boxes_overlap(v.bbox, s.bbox, max_gap)) continue;

                const Vec2 q = closest_point_on_segment(v.pos, s.a, s.b);
                const Vec2 diff = q - v.pos;
                const double d = norm(diff);
                const double gap = d - (v.radius + s.half_w);
                if (gap <= min_gap || gap >= max_gap || d <= kEps) continue;

                const Vec2 u = diff * (1.0 / d);
                const Vec2 pa = v.pos + u * v.radius;
                const Vec2 pb = q - u * s.half_w;
                const Vec2 mid = (pa + pb) * 0.5;
                if (point_covered_by_other(mid, PrimKind::Via, vi, PrimKind::Seg, si)) continue;
                record_sliver("vt:" + v.ref_label + ":" + s.ref_label, "via_track",
                              pa, pb, gap, v.ref_label, s.ref_label);
            }
        }

        // 4. Same-net Via vs Pad.
        for (std::size_t vi = 0; vi < b.vias.size(); ++vi) {
            const auto& v = b.vias[vi];
            for (std::size_t pi = 0; pi < b.pads.size(); ++pi) {
                const auto& pd = *b.pads[pi];
                if (pd.bbox.x0 > v.bbox.x1 + max_gap) break;
                if (!boxes_overlap(v.bbox, pd.bbox, max_gap)) continue;

                double best_d = 1e300;
                Vec2 best_q = v.pos;
                for (const auto& sh : pd.shapes) {
                    Vec2 q;
                    const double d = closest_point_on_shape(v.pos, sh, q);
                    if (d < best_d) {
                        best_d = d;
                        best_q = q;
                    }
                }
                const double gap = best_d - v.radius;
                if (gap <= min_gap || gap >= max_gap || best_d <= kEps) continue;

                const Vec2 u = (best_q - v.pos) * (1.0 / best_d);
                const Vec2 pa = v.pos + u * v.radius;
                const Vec2 mid = (pa + best_q) * 0.5;
                if (point_covered_by_other(mid, PrimKind::Via, vi, PrimKind::Pad, pi)) continue;
                record_sliver("vp:" + v.ref_label + ":" + pd.ref_label, "via_pad",
                              pa, best_q, gap, v.ref_label, pd.ref_label);
            }
        }

        // 5. Same-net Via vs Via.
        for (std::size_t i = 0; i < b.vias.size(); ++i) {
            const auto& va = b.vias[i];
            for (std::size_t j = i + 1; j < b.vias.size(); ++j) {
                const auto& vb = b.vias[j];
                if (vb.bbox.x0 > va.bbox.x1 + max_gap) break;
                if (!boxes_overlap(va.bbox, vb.bbox, max_gap)) continue;

                const Vec2 diff = vb.pos - va.pos;
                const double d = norm(diff);
                const double gap = d - (va.radius + vb.radius);
                if (gap <= min_gap || gap >= max_gap || d <= kEps) continue;

                const Vec2 u = diff * (1.0 / d);
                const Vec2 pa = va.pos + u * va.radius;
                const Vec2 pb = vb.pos - u * vb.radius;
                const Vec2 mid = (pa + pb) * 0.5;
                if (point_covered_by_other(mid, PrimKind::Via, i, PrimKind::Via, j)) continue;
                record_sliver("vv:" + va.ref_label + ":" + vb.ref_label, "via_via",
                              pa, pb, gap, va.ref_label, vb.ref_label);
            }
        }

        for (auto& [dk, f] : best_by_dedup_key) {
            (void)dk;
            findings.push_back(std::move(f));
        }
    }

    return sorted_same_net_etch_slivers(findings);
}

AntipadSliverAuditReport audit_antipad_slots_and_etch_slivers(
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules,
    const AntipadSliverAuditOptions& options) {
    AntipadSliverAuditReport rep;
    rep.merged_plane_antipad_slots = audit_merged_plane_antipad_slots(
        pcb, rules, options.antipad_slots, &rep.reference_planes_checked, &rep.slots_evaluated);
    rep.same_net_etch_slivers = audit_same_net_etch_slivers(
        pcb, options.etch_slivers, &rep.nets_checked);
    return rep;
}

// ---------------------------------------------------------------------------
// 3. Deterministic Sorters, JSON Serializer, and HTML Renderer
// ---------------------------------------------------------------------------

std::vector<MergedPlaneAntipadSlotFinding> sorted_merged_plane_antipad_slots(
    const std::vector<MergedPlaneAntipadSlotFinding>& in) {
    auto out = in;
    for (auto& f : out) {
        std::sort(f.crossed_nets.begin(), f.crossed_nets.end());
        f.crossed_nets.erase(std::unique(f.crossed_nets.begin(), f.crossed_nets.end()),
                             f.crossed_nets.end());
        std::sort(f.crossed_traces.begin(), f.crossed_traces.end(),
                  [](const CrossedSignalTrace& a, const CrossedSignalTrace& b) {
                      return std::tie(a.net_name, a.signal_layer, a.classification, a.entry_um.x, a.entry_um.y) <
                             std::tie(b.net_name, b.signal_layer, b.classification, b.entry_um.x, b.entry_um.y);
                  });
        std::sort(f.hole_positions_um.begin(), f.hole_positions_um.end(),
                  [](Vec2 a, Vec2 b) { return std::tie(a.x, a.y) < std::tie(b.x, b.y); });
    }
    std::sort(out.begin(), out.end(),
              [](const MergedPlaneAntipadSlotFinding& a, const MergedPlaneAntipadSlotFinding& b) {
                  return std::tie(a.reference_layer, a.reference_net, a.centroid_um.x, a.centroid_um.y,
                                  a.slot_length_um, a.hole_count) <
                         std::tie(b.reference_layer, b.reference_net, b.centroid_um.x, b.centroid_um.y,
                                  b.slot_length_um, b.hole_count);
              });
    return out;
}

std::vector<SameNetEtchSliverFinding> sorted_same_net_etch_slivers(
    const std::vector<SameNetEtchSliverFinding>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(),
              [](const SameNetEtchSliverFinding& a, const SameNetEtchSliverFinding& b) {
                  return std::tie(a.layer, a.net_name, a.pair_kind, a.pos_um.x, a.pos_um.y,
                                  a.gap_um, a.reference_a, a.reference_b) <
                         std::tie(b.layer, b.net_name, b.pair_kind, b.pos_um.x, b.pos_um.y,
                                  b.gap_um, b.reference_a, b.reference_b);
              });
    return out;
}

std::string format_antipad_sliver_audit_json(const AntipadSliverAuditReport& report,
                                             int base_indent) {
    const auto slots = sorted_merged_plane_antipad_slots(report.merged_plane_antipad_slots);
    const auto slivers = sorted_same_net_etch_slivers(report.same_net_etch_slivers);
    const std::string ind(static_cast<std::size_t>(std::max(0, base_indent)), ' ');
    const std::string ind2 = ind + "  ";
    const std::string ind4 = ind + "    ";

    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << ind2 << "\"counts\": {"
      << "\"merged_plane_antipad_slots\":" << slots.size() << ","
      << "\"same_net_etch_slivers\":" << slivers.size() << ","
      << "\"total\":" << (slots.size() + slivers.size())
      << "},\n";

    o << ind2 << "\"merged_plane_antipad_slots\": [";
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const auto& s = slots[i];
        if (i) o << ",";
        o << "\n" << ind4 << "{"
          << "\"centroid_mm\":[" << json_num(s.centroid_um.x / 1000.0, 4) << ","
          << json_num(s.centroid_um.y / 1000.0, 4) << "],"
          << "\"code\":" << json_escape(s.code) << ","
          << "\"crossed_nets\":[";
        for (std::size_t ci = 0; ci < s.crossed_nets.size(); ++ci) {
            if (ci) o << ",";
            o << json_escape(s.crossed_nets[ci]);
        }
        o << "],\"crossed_traces\":[";
        for (std::size_t ti = 0; ti < s.crossed_traces.size(); ++ti) {
            const auto& ct = s.crossed_traces[ti];
            if (ti) o << ",";
            o << "{"
              << "\"classification\":" << json_escape(ct.classification) << ","
              << "\"crossing_length_mm\":" << json_num(ct.crossing_length_um / 1000.0, 4) << ","
              << "\"entry_mm\":[" << json_num(ct.entry_um.x / 1000.0, 4) << ","
              << json_num(ct.entry_um.y / 1000.0, 4) << "],"
              << "\"exit_mm\":[" << json_num(ct.exit_um.x / 1000.0, 4) << ","
              << json_num(ct.exit_um.y / 1000.0, 4) << "],"
              << "\"net\":" << json_escape(ct.net_name) << ","
              << "\"signal_layer\":" << json_escape(ct.signal_layer)
              << "}";
        }
        o << "],\"end_mm\":[" << json_num(s.end_um.x / 1000.0, 4) << ","
          << json_num(s.end_um.y / 1000.0, 4) << "],"
          << "\"hole_count\":" << s.hole_count << ","
          << "\"hole_positions_mm\":[";
        for (std::size_t hi = 0; hi < s.hole_positions_um.size(); ++hi) {
            if (hi) o << ",";
            o << "[" << json_num(s.hole_positions_um[hi].x / 1000.0, 4) << ","
              << json_num(s.hole_positions_um[hi].y / 1000.0, 4) << "]";
        }
        o << "],\"max_slot_length_mm\":" << json_num(s.max_slot_length_um / 1000.0, 4) << ","
          << "\"min_web_mm\":" << json_num(s.min_web_um / 1000.0, 4) << ","
          << "\"min_web_um\":" << json_num(s.min_web_um, 2) << ","
          << "\"reason\":" << json_escape(s.reason) << ","
          << "\"reference_layer\":" << json_escape(s.reference_layer) << ","
          << "\"reference_net\":" << json_escape(s.reference_net) << ","
          << "\"required_web_mm\":" << json_num(s.required_web_um / 1000.0, 4) << ","
          << "\"severity\":" << json_escape(s.severity) << ","
          << "\"slot_length_mm\":" << json_num(s.slot_length_um / 1000.0, 4) << ","
          << "\"slot_width_mm\":" << json_num(s.slot_width_um / 1000.0, 4) << ","
          << "\"source\":" << json_escape(antipad_slot_source_name(s.source)) << ","
          << "\"start_mm\":[" << json_num(s.start_um.x / 1000.0, 4) << ","
          << json_num(s.start_um.y / 1000.0, 4) << "]"
          << "}";
    }
    if (!slots.empty()) o << "\n" << ind2;
    o << "],\n";

    o << ind2 << "\"nets_checked\": " << report.nets_checked << ",\n";
    o << ind2 << "\"reference_planes_checked\": " << report.reference_planes_checked << ",\n";

    o << ind2 << "\"same_net_etch_slivers\": [";
    for (std::size_t i = 0; i < slivers.size(); ++i) {
        const auto& sl = slivers[i];
        if (i) o << ",";
        o << "\n" << ind4 << "{"
          << "\"code\":" << json_escape(sl.code) << ","
          << "\"gap_mm\":" << json_num(sl.gap_um / 1000.0, 4) << ","
          << "\"gap_um\":" << json_num(sl.gap_um, 2) << ","
          << "\"layer\":" << json_escape(sl.layer) << ","
          << "\"min_etch_gap_mm\":" << json_num(sl.min_etch_gap_um / 1000.0, 4) << ","
          << "\"min_etch_gap_um\":" << json_num(sl.min_etch_gap_um, 2) << ","
          << "\"net\":" << json_escape(sl.net_name) << ","
          << "\"pair_kind\":" << json_escape(sl.pair_kind) << ","
          << "\"point_a_mm\":[" << json_num(sl.point_a_um.x / 1000.0, 4) << ","
          << json_num(sl.point_a_um.y / 1000.0, 4) << "],"
          << "\"point_b_mm\":[" << json_num(sl.point_b_um.x / 1000.0, 4) << ","
          << json_num(sl.point_b_um.y / 1000.0, 4) << "],"
          << "\"pos_mm\":[" << json_num(sl.pos_um.x / 1000.0, 4) << ","
          << json_num(sl.pos_um.y / 1000.0, 4) << "],"
          << "\"reason\":" << json_escape(sl.reason) << ","
          << "\"reference_a\":" << json_escape(sl.reference_a) << ","
          << "\"reference_b\":" << json_escape(sl.reference_b) << ","
          << "\"severity\":" << json_escape(sl.severity)
          << "}";
    }
    if (!slivers.empty()) o << "\n" << ind2;
    o << "],\n";
    o << ind2 << "\"slots_evaluated\": " << report.slots_evaluated << "\n";
    o << ind << "}";
    return o.str();
}

std::string render_antipad_sliver_audit_html(const AntipadSliverAuditReport& report) {
    const auto slots = sorted_merged_plane_antipad_slots(report.merged_plane_antipad_slots);
    const auto slivers = sorted_same_net_etch_slivers(report.same_net_etch_slivers);

    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<h2>Plane Antipad Slots &amp; Same-Net Etching Slivers</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">Reference planes checked: " << report.reference_planes_checked
      << " &middot; Merged antipad slots: " << slots.size()
      << " &middot; Nets checked: " << report.nets_checked
      << " &middot; Same-net etch slivers: " << slivers.size() << "</p>\n";

    o << "<h3>Merged Plane Antipad Slots (<code>merged_plane_antipad_slot</code>)</h3>\n";
    if (slots.empty()) {
        o << "<p class=\"empty\">No merged plane antipad slots detected.</p>\n";
    } else {
        o << "<table><thead><tr><th>Ref Layer</th><th>Ref Net</th><th>Source</th><th>Holes</th>"
          << "<th>Span (mm)</th><th>Size (mm)</th><th>Min Web (&micro;m)</th>"
          << "<th>Crossed Nets</th><th>Severity</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& s : slots) {
            std::string crossed;
            for (std::size_t i = 0; i < s.crossed_nets.size(); ++i) {
                if (i) crossed += ", ";
                crossed += s.crossed_nets[i];
            }
            if (crossed.empty()) crossed = "-";
            o << "<tr><td><code>" << html_escape(s.reference_layer) << "</code></td>"
              << "<td><code>" << html_escape(s.reference_net) << "</code></td>"
              << "<td><code>" << html_escape(antipad_slot_source_name(s.source)) << "</code></td>"
              << "<td class=\"num\">" << s.hole_count << "</td>"
              << "<td class=\"num\">(" << fmt_fixed(s.start_um.x / 1000.0, 3) << ", "
              << fmt_fixed(s.start_um.y / 1000.0, 3) << ") &rarr; ("
              << fmt_fixed(s.end_um.x / 1000.0, 3) << ", "
              << fmt_fixed(s.end_um.y / 1000.0, 3) << ")</td>"
              << "<td class=\"num\">" << fmt_fixed(s.slot_length_um / 1000.0, 3) << " &times; "
              << fmt_fixed(s.slot_width_um / 1000.0, 3) << "</td>"
              << "<td class=\"num\">" << fmt_fixed(s.min_web_um, 1) << "</td>"
              << "<td><code>" << html_escape(crossed) << "</code></td>"
              << "<td>" << html_escape(s.severity) << "</td>"
              << "<td>" << html_escape(s.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    o << "<h3>Same-Net Etching Slivers (<code>same_net_etch_sliver</code>)</h3>\n";
    if (slivers.empty()) {
        o << "<p class=\"empty\">No same-net etching slivers detected.</p>\n";
    } else {
        o << "<table><thead><tr><th>Pair</th><th>Net</th><th>Layer</th><th>Position (mm)</th>"
          << "<th>Gap (&micro;m / mm)</th><th>Limit (&micro;m)</th><th>Elements</th>"
          << "<th>Reason</th></tr></thead><tbody>\n";
        for (const auto& sl : slivers) {
            o << "<tr><td><code>" << html_escape(sl.pair_kind) << "</code></td>"
              << "<td><code>" << html_escape(sl.net_name) << "</code></td>"
              << "<td><code>" << html_escape(sl.layer) << "</code></td>"
              << "<td class=\"num\">(" << fmt_fixed(sl.pos_um.x / 1000.0, 3) << ", "
              << fmt_fixed(sl.pos_um.y / 1000.0, 3) << ")</td>"
              << "<td class=\"num\">" << fmt_fixed(sl.gap_um, 1) << " / "
              << fmt_fixed(sl.gap_um / 1000.0, 4) << "</td>"
              << "<td class=\"num\">" << fmt_fixed(sl.min_etch_gap_um, 1) << "</td>"
              << "<td><code>" << html_escape(sl.reference_a) << "</code> &harr; <code>"
              << html_escape(sl.reference_b) << "</code></td>"
              << "<td>" << html_escape(sl.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";
    return o.str();
}

}  // namespace kr
