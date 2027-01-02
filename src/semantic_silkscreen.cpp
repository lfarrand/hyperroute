// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/semantic_silkscreen.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <locale>
#include <sstream>
#include <tuple>
#include <utility>

namespace kr {

const char* semantic_silkscreen_kind_name(SemanticSilkscreenKind kind) {
    switch (kind) {
        case SemanticSilkscreenKind::HiddenPin1Marker:      return "HiddenPin1Marker";
        case SemanticSilkscreenKind::MissingPin1Marker:     return "MissingPin1Marker";
        case SemanticSilkscreenKind::MisplacedPin1Marker:   return "MisplacedPin1Marker";
        case SemanticSilkscreenKind::PolarityLabelMismatch: return "PolarityLabelMismatch";
    }
    return "MissingPin1Marker";
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEpsUm = 1e-6;

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string trim_ascii(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

std::string fmt_mm(double um) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3) << (um / 1000.0);
    return o.str();
}

bool parse_double_strict(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double val = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(val)) return false;
    out = val;
    return true;
}

Vec2 kicad_rotate_um(Vec2 p, double deg) {
    double rem = std::fmod(deg, 360.0);
    if (rem < 0.0) rem += 360.0;
    auto near_deg = [&](double target) {
        return std::abs(rem - target) < 1e-9 || std::abs(rem - (target + 360.0)) < 1e-9;
    };
    if (near_deg(0.0)) return p;
    if (near_deg(90.0)) return {p.y, -p.x};
    if (near_deg(180.0)) return {-p.x, -p.y};
    if (near_deg(270.0)) return {-p.y, p.x};
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

std::string normalize_layer_name(std::string_view raw) {
    if (raw == "F.Silkscreen") return "F.SilkS";
    if (raw == "B.Silkscreen") return "B.SilkS";
    return std::string(raw);
}

std::string read_node_uuid(const KiCadSExpr& node) {
    if (const auto* u = node.find("uuid"); u && u->size() >= 2 && !u->items[1].is_list) {
        return u->items[1].atom;
    }
    if (const auto* t = node.find("tstamp"); t && t->size() >= 2 && !t->items[1].is_list) {
        return t->items[1].atom;
    }
    return {};
}

bool node_has_hide_flag(const KiCadSExpr& node) {
    for (std::size_t i = 1; i < node.size(); ++i) {
        const auto& it = node.items[i];
        if (!it.is_list && it.atom == "hide") return true;
        if (it.is_list && it.head() == "hide") {
            if (it.size() == 1) return true;
            if (it.size() >= 2 && it.atom_at(1) == "yes") return true;
        }
    }
    if (const auto* eff = node.find("effects")) {
        for (std::size_t i = 1; i < eff->size(); ++i) {
            const auto& it = eff->items[i];
            if (!it.is_list && it.atom == "hide") return true;
            if (it.is_list && it.head() == "hide") {
                if (it.size() == 1) return true;
                if (it.size() >= 2 && it.atom_at(1) == "yes") return true;
            }
        }
    }
    return false;
}

Vec2 parse_xy_um(const KiCadSExpr* node) {
    if (!node || node->size() < 3) return {0.0, 0.0};
    return {node->number_at(1) * 1000.0, node->number_at(2) * 1000.0};
}

double parse_stroke_width_um(const KiCadSExpr& node, double default_um = 120.0) {
    if (const auto* st = node.find("stroke")) {
        if (const auto* w = st->find("width"); w && w->size() >= 2) {
            const double val = w->number_at(1) * 1000.0;
            if (std::isfinite(val) && val >= 0.0) return val;
        }
    }
    if (const auto* w = node.find("width"); w && w->size() >= 2) {
        const double val = w->number_at(1) * 1000.0;
        if (std::isfinite(val) && val >= 0.0) return val;
    }
    return default_um;
}

bool parse_filled(const KiCadSExpr& node, bool default_filled) {
    if (const auto* fl = node.find("fill"); fl && fl->size() >= 2 && !fl->items[1].is_list) {
        const std::string& v = fl->items[1].atom;
        return v == "solid" || v == "yes";
    }
    return default_filled;
}

// ---------------------------------------------------------------------------
// 2D convex hull (monotone chain) for opaque F.Fab/B.Fab body outlines
// ---------------------------------------------------------------------------

std::vector<Vec2> convex_hull(std::vector<Vec2> pts) {
    if (pts.size() < 3) return pts;
    std::sort(pts.begin(), pts.end(), [](const Vec2& a, const Vec2& b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    });
    std::vector<Vec2> uniq;
    uniq.reserve(pts.size());
    for (const auto& p : pts) {
        if (uniq.empty() || norm(p - uniq.back()) > 1e-3) uniq.push_back(p);
    }
    if (uniq.size() < 3) return uniq;
    auto cross_z = [](Vec2 o, Vec2 a, Vec2 b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    std::vector<Vec2> h(2 * uniq.size());
    std::size_t k = 0;
    for (const auto& p : uniq) {
        while (k >= 2 && cross_z(h[k - 2], h[k - 1], p) <= 0.0) --k;
        h[k++] = p;
    }
    const std::size_t lower_sz = k + 1;
    for (std::size_t i = uniq.size() - 1; i > 0; --i) {
        const auto& p = uniq[i - 1];
        while (k >= lower_sz && cross_z(h[k - 2], h[k - 1], p) <= 0.0) --k;
        h[k++] = p;
    }
    h.resize(k > 1 ? k - 1 : k);
    return h;
}

// ---------------------------------------------------------------------------
// Silkscreen primitive representation
// ---------------------------------------------------------------------------

enum class SilkPrimKind {
    Circle,
    Line,
    Arc,
    Poly,
    Rect,
    Text,
};

struct SilkPrimitive {
    SilkPrimKind prim_kind = SilkPrimKind::Circle;
    std::string kind_tag;   // "gr_circle", "fp_circle", "gr_text", "fp_text", "property", etc.
    std::string layer;      // "F.SilkS" or "B.SilkS"
    std::string uuid;
    std::string text;       // populated for Text
    bool is_reference_or_value = false;
    Vec2 rep_point_um;
    double radius_um = 0.0;       // for Circle
    double length_um = 0.0;       // for Line
    double stroke_width_um = 0.0; // for Line / Circle / Arc
    Box bbox;
    std::vector<Shape> shapes;

    void add_shape(Shape sh) {
        bbox.add(sh.bbox());
        shapes.push_back(std::move(sh));
    }
};

void parse_silk_node(const KiCadSExpr& node,
                     bool in_footprint,
                     Vec2 fp_pos,
                     double fp_rot_deg,
                     std::vector<SilkPrimitive>& out) {
    const std::string& h = node.head();
    const auto* layer_node = node.find("layer");
    if (!layer_node || layer_node->size() < 2) return;
    const std::string layer = normalize_layer_name(layer_node->atom_at(1));
    if (layer != "F.SilkS" && layer != "B.SilkS") return;

    auto to_world = [&](Vec2 p) -> Vec2 {
        return in_footprint ? (fp_pos + kicad_rotate_um(p, fp_rot_deg)) : p;
    };

    SilkPrimitive sp;
    sp.kind_tag = h;
    sp.layer = layer;
    sp.uuid = read_node_uuid(node);

    if (h == "gr_circle" || h == "fp_circle") {
        const auto* cen = node.find("center");
        const auto* en = node.find("end");
        if (!cen || !en) return;
        const Vec2 c_w = to_world(parse_xy_um(cen));
        const Vec2 e_w = to_world(parse_xy_um(en));
        const double rad = norm(e_w - c_w);
        const double sw = parse_stroke_width_um(node, 120.0);
        sp.prim_kind = SilkPrimKind::Circle;
        sp.rep_point_um = c_w;
        sp.radius_um = rad;
        sp.stroke_width_um = sw;
        sp.add_shape(Shape::circle(c_w, rad + 0.5 * sw));
        out.push_back(std::move(sp));
    } else if (h == "gr_line" || h == "fp_line") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (!st || !en) return;
        const Vec2 a = to_world(parse_xy_um(st));
        const Vec2 b = to_world(parse_xy_um(en));
        const double sw = parse_stroke_width_um(node, 120.0);
        sp.prim_kind = SilkPrimKind::Line;
        sp.rep_point_um = (a + b) * 0.5;
        sp.length_um = norm(b - a);
        sp.stroke_width_um = sw;
        sp.add_shape(Shape::capsule(a, b, 0.5 * sw));
        out.push_back(std::move(sp));
    } else if (h == "gr_arc" || h == "fp_arc") {
        const auto* st = node.find("start");
        const auto* md = node.find("mid");
        const auto* en = node.find("end");
        if (!st || !en) return;
        const Vec2 a = to_world(parse_xy_um(st));
        const Vec2 b = to_world(parse_xy_um(en));
        const Vec2 m = md ? to_world(parse_xy_um(md)) : (a + b) * 0.5;
        const double sw = parse_stroke_width_um(node, 120.0);
        sp.prim_kind = SilkPrimKind::Arc;
        sp.rep_point_um = m;
        sp.length_um = norm(m - a) + norm(b - m);
        sp.stroke_width_um = sw;
        KiCadArc arc;
        arc.start_um = a;
        arc.mid_um = m;
        arc.end_um = b;
        arc.width_um = sw;
        for (const auto& c : arc.chords(true)) sp.add_shape(Shape::capsule(c.start_um, c.end_um, 0.5 * c.width_um));
        out.push_back(std::move(sp));
    } else if (h == "gr_rect" || h == "fp_rect") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (!st || !en) return;
        const Vec2 p0 = parse_xy_um(st);
        const Vec2 p1 = parse_xy_um(en);
        std::vector<Vec2> corners = {
            to_world({p0.x, p0.y}),
            to_world({p1.x, p0.y}),
            to_world({p1.x, p1.y}),
            to_world({p0.x, p1.y}),
        };
        const bool filled = parse_filled(node, false);
        const double sw = parse_stroke_width_um(node, filled ? 0.0 : 120.0);
        sp.prim_kind = SilkPrimKind::Rect;
        sp.rep_point_um = (corners[0] + corners[2]) * 0.5;
        sp.stroke_width_um = sw;
        if (filled) {
            sp.add_shape(Shape::polygon(corners));
        } else {
            for (std::size_t i = 0; i < 4; ++i) {
                sp.add_shape(Shape::capsule(corners[i], corners[(i + 1) % 4], 0.5 * sw));
            }
        }
        out.push_back(std::move(sp));
    } else if (h == "gr_poly" || h == "fp_poly") {
        const auto* pts_node = node.find("pts");
        if (!pts_node) return;
        std::vector<Vec2> pts;
        for (const auto* xy : pts_node->find_all("xy")) {
            pts.push_back(to_world(parse_xy_um(xy)));
        }
        if (pts.size() < 3) return;
        Vec2 sum{0.0, 0.0};
        for (const auto& pt : pts) sum = sum + pt;
        const bool filled = parse_filled(node, true);
        const double sw = parse_stroke_width_um(node, filled ? 0.0 : 120.0);
        sp.prim_kind = SilkPrimKind::Poly;
        sp.rep_point_um = sum * (1.0 / static_cast<double>(pts.size()));
        sp.stroke_width_um = sw;
        if (filled) {
            sp.add_shape(Shape::polygon(pts));
        } else {
            for (std::size_t i = 0; i < pts.size(); ++i) {
                sp.add_shape(Shape::capsule(pts[i], pts[(i + 1) % pts.size()], 0.5 * sw));
            }
        }
        out.push_back(std::move(sp));
    } else if (h == "gr_text" || h == "fp_text" || h == "property") {
        if (node_has_hide_flag(node)) return;
        const auto* at = node.find("at");
        if (!at || at->size() < 3) return;
        std::string text_val;
        bool ref_or_val = false;
        if (h == "gr_text" && node.size() >= 2) {
            text_val = node.atom_at(1);
        } else if (h == "fp_text" && node.size() >= 3) {
            const std::string kind_atom = to_upper_ascii(node.atom_at(1));
            ref_or_val = (kind_atom == "REFERENCE" || kind_atom == "VALUE");
            text_val = node.atom_at(2);
        } else if (h == "property" && node.size() >= 3) {
            const std::string key_atom = to_upper_ascii(node.atom_at(1));
            ref_or_val = (key_atom == "REFERENCE" || key_atom == "VALUE" ||
                          key_atom == "DATASHEET" || key_atom == "DESCRIPTION" ||
                          key_atom == "FOOTPRINT");
            text_val = node.atom_at(2);
        }
        if (trim_ascii(text_val).empty()) return;

        double font_h = 1000.0;
        double font_w = 1000.0;
        double stroke_th = -1.0;
        bool j_left = false;
        bool j_right = false;
        bool j_top = false;
        bool j_bottom = false;
        bool j_mirror = false;
        if (const auto* eff = node.find("effects")) {
            if (const auto* fn = eff->find("font")) {
                if (const auto* sz = fn->find("size"); sz && sz->size() >= 3) {
                    font_h = std::max(200.0, sz->number_at(1) * 1000.0);
                    font_w = std::max(200.0, sz->number_at(2) * 1000.0);
                }
                if (const auto* th = fn->find("thickness"); th && th->size() >= 2) {
                    const double tv = th->number_at(1) * 1000.0;
                    if (std::isfinite(tv) && tv >= 0.0) stroke_th = tv;
                }
            }
            if (const auto* just = eff->find("justify")) {
                for (std::size_t ji = 1; ji < just->size(); ++ji) {
                    const std::string& tok = just->atom_at(ji);
                    if (tok == "left") j_left = true;
                    else if (tok == "right") j_right = true;
                    else if (tok == "top") j_top = true;
                    else if (tok == "bottom") j_bottom = true;
                    else if (tok == "mirror") j_mirror = true;
                }
            }
        }
        if (stroke_th < 0.0) stroke_th = 0.15 * font_h;

        const std::size_t len = std::max<std::size_t>(1, trim_ascii(text_val).size());
        const double total_w = static_cast<double>(len) * font_w * 0.85 + stroke_th;
        const double total_h = font_h + stroke_th;

        double x0 = -0.5 * total_w;
        double x1 = 0.5 * total_w;
        if (j_left && !j_right) {
            x0 = -0.5 * stroke_th;
            x1 = total_w - 0.5 * stroke_th;
        } else if (j_right && !j_left) {
            x0 = -total_w + 0.5 * stroke_th;
            x1 = 0.5 * stroke_th;
        }
        // Horizontal mirror transform (KiCad B.SilkS text mirror across anchor).
        if (j_mirror) {
            const double nx0 = -x1;
            const double nx1 = -x0;
            x0 = nx0;
            x1 = nx1;
        }
        double y0 = -0.5 * total_h;
        double y1 = 0.5 * total_h;
        if (j_top && !j_bottom) {
            y0 = -0.5 * stroke_th;
            y1 = total_h - 0.5 * stroke_th;
        } else if (j_bottom && !j_top) {
            y0 = -total_h + 0.5 * stroke_th;
            y1 = 0.5 * stroke_th;
        }

        const Vec2 anchor = to_world(parse_xy_um(at));
        double text_rot = 0.0;
        if (at->size() >= 4 && !at->items[3].is_list) {
            (void)parse_double_strict(at->items[3].atom, text_rot);
        }
        const Vec2 local_center{0.5 * (x0 + x1), 0.5 * (y0 + y1)};
        std::vector<Vec2> corners = {
            anchor + kicad_rotate_um({x0, y0}, text_rot),
            anchor + kicad_rotate_um({x1, y0}, text_rot),
            anchor + kicad_rotate_um({x1, y1}, text_rot),
            anchor + kicad_rotate_um({x0, y1}, text_rot),
        };
        sp.prim_kind = SilkPrimKind::Text;
        sp.text = trim_ascii(text_val);
        sp.is_reference_or_value = ref_or_val;
        sp.rep_point_um = anchor + kicad_rotate_um(local_center, text_rot);
        sp.add_shape(Shape::polygon(std::move(corners)));
        out.push_back(std::move(sp));
    }
}

// ---------------------------------------------------------------------------
// Opaque component body extraction (F.Fab / B.Fab with pad-envelope fallback)
// ---------------------------------------------------------------------------

std::vector<Shape> extract_opaque_body_shapes(const KiCadPcb& pcb,
                                              const KiCadFootprint& fp,
                                              const std::string& fab_layer) {
    std::vector<Shape> body;
    std::vector<Vec2> line_pts;
    auto to_world = [&](Vec2 p) -> Vec2 {
        return fp.position_um + kicad_rotate_um(p, fp.rotation_deg);
    };

    if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
        const KiCadSExpr& fp_node = pcb.root.items[fp.top_level_index];
        for (std::size_t i = 1; i < fp_node.size(); ++i) {
            const KiCadSExpr& sub = fp_node.items[i];
            if (!sub.is_list) continue;
            const auto* ln = sub.find("layer");
            if (!ln || ln->size() < 2 || ln->atom_at(1) != fab_layer) continue;
            const std::string& sh = sub.head();
            if (sh == "fp_rect") {
                const auto* st = sub.find("start");
                const auto* en = sub.find("end");
                if (!st || !en) continue;
                const Vec2 p0 = parse_xy_um(st);
                const Vec2 p1 = parse_xy_um(en);
                body.push_back(Shape::polygon({
                    to_world({p0.x, p0.y}),
                    to_world({p1.x, p0.y}),
                    to_world({p1.x, p1.y}),
                    to_world({p0.x, p1.y}),
                }));
            } else if (sh == "fp_poly") {
                const auto* pts_node = sub.find("pts");
                if (!pts_node) continue;
                std::vector<Vec2> pts;
                for (const auto* xy : pts_node->find_all("xy")) {
                    pts.push_back(to_world(parse_xy_um(xy)));
                }
                if (pts.size() >= 3) body.push_back(Shape::polygon(std::move(pts)));
            } else if (sh == "fp_circle") {
                const auto* cen = sub.find("center");
                const auto* en = sub.find("end");
                if (!cen || !en) continue;
                const Vec2 cw = to_world(parse_xy_um(cen));
                const Vec2 ew = to_world(parse_xy_um(en));
                const double rad = norm(ew - cw);
                if (rad > 100.0) body.push_back(Shape::circle(cw, rad));
            } else if (sh == "fp_line") {
                const auto* st = sub.find("start");
                const auto* en = sub.find("end");
                if (!st || !en) continue;
                line_pts.push_back(to_world(parse_xy_um(st)));
                line_pts.push_back(to_world(parse_xy_um(en)));
            } else if (sh == "fp_arc") {
                const auto* st = sub.find("start");
                const auto* md = sub.find("mid");
                const auto* en = sub.find("end");
                if (st) line_pts.push_back(to_world(parse_xy_um(st)));
                if (md) line_pts.push_back(to_world(parse_xy_um(md)));
                if (en) line_pts.push_back(to_world(parse_xy_um(en)));
            }
        }
    }

    if (line_pts.size() >= 3) {
        std::vector<Vec2> hull = convex_hull(std::move(line_pts));
        if (hull.size() >= 3) body.push_back(Shape::polygon(std::move(hull)));
    }

    // Fallback: pad-center envelope when no F.Fab/B.Fab body outline is present.
    if (body.empty()) {
        std::vector<Vec2> pad_centers;
        for (const auto& p : fp.pads) {
            if (p.pad_type == "np_thru_hole") continue;
            pad_centers.push_back(p.position_um);
        }
        if (pad_centers.size() >= 3) {
            std::vector<Vec2> hull = convex_hull(std::move(pad_centers));
            if (hull.size() >= 3) body.push_back(Shape::polygon(std::move(hull)));
        }
    }
    return body;
}

// ---------------------------------------------------------------------------
// Component classification helpers
// ---------------------------------------------------------------------------

bool ref_has_prefix_digit(std::string_view ref_upper, std::string_view prefix) {
    if (ref_upper.size() <= prefix.size()) return false;
    if (ref_upper.compare(0, prefix.size(), prefix) != 0) return false;
    return std::isdigit(static_cast<unsigned char>(ref_upper[prefix.size()])) != 0;
}

bool footprint_is_unfitted(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    if (fp.dnp) return true;
    const std::string val_up = to_upper_ascii(trim_ascii(fp.value));
    if (val_up == "DNP" || val_up == "DNI" || val_up == "NM" || val_up == "NOT_FITTED" ||
        val_up.rfind("DNP ", 0) == 0 || val_up.rfind("DNP_", 0) == 0) {
        return true;
    }
    if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
        const auto& fp_node = pcb.root.items[fp.top_level_index];
        if (const auto* attr = fp_node.find("attr")) {
            for (std::size_t i = 1; i < attr->size(); ++i) {
                const std::string a = to_upper_ascii(attr->atom_at(i));
                if (a == "DNP" || a == "BOARD_ONLY" || a == "VIRTUAL") return true;
            }
        }
    }
    return false;
}

bool footprint_is_connector(const KiCadFootprint& fp) {
    const std::string ref_up = to_upper_ascii(trim_ascii(fp.reference));
    if (ref_has_prefix_digit(ref_up, "J") || ref_has_prefix_digit(ref_up, "P") ||
        ref_has_prefix_digit(ref_up, "CN") || ref_has_prefix_digit(ref_up, "TB") ||
        ref_has_prefix_digit(ref_up, "CON") || ref_has_prefix_digit(ref_up, "PWR") ||
        ref_has_prefix_digit(ref_up, "USB")) {
        return true;
    }
    const std::string lib_up = to_upper_ascii(fp.library_id);
    return lib_up.find("CONNECTOR") != std::string::npos ||
           lib_up.find("TERMINALBLOCK") != std::string::npos ||
           lib_up.find("TERMINAL_BLOCK") != std::string::npos ||
           lib_up.find("BARRELJACK") != std::string::npos ||
           lib_up.find("BARREL_JACK") != std::string::npos;
}

enum class PolarizedRole {
    None,
    MultiPinIc,
    TransistorMosfet,
    DiodeOrLed,
    PolarizedCapacitor,
};

bool contains_any(std::string_view hay, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (hay.find(n) != std::string_view::npos) return true;
    }
    return false;
}

bool is_auxiliary_pad_number(std::string_view pad_num_up) {
    return pad_num_up == "EP" || pad_num_up == "PAD" || pad_num_up == "TAB" ||
           pad_num_up == "SHIELD" || pad_num_up == "MP" || pad_num_up == "0" ||
           pad_num_up == "MH";
}

std::size_t count_distinct_electrical_pins(const KiCadFootprint& fp) {
    std::vector<std::string> nums;
    for (const auto& p : fp.pads) {
        if (p.pad_type == "np_thru_hole" || p.copper_layers.empty()) continue;
        const std::string nu = to_upper_ascii(p.pad_number);
        if (is_auxiliary_pad_number(nu)) continue;
        if (std::find(nums.begin(), nums.end(), nu) == nums.end()) nums.push_back(nu);
    }
    return nums.size();
}

PolarizedRole classify_polarized_role(const KiCadFootprint& fp) {
    const std::string ref_up = to_upper_ascii(trim_ascii(fp.reference));
    const std::string lib_up = to_upper_ascii(fp.library_id);
    const std::string val_up = to_upper_ascii(fp.value);
    const std::size_t n_pins = count_distinct_electrical_pins(fp);
    if (n_pins < 2) return PolarizedRole::None;

    if (footprint_is_connector(fp)) return PolarizedRole::None;
    if (ref_has_prefix_digit(ref_up, "R") || ref_has_prefix_digit(ref_up, "RN") ||
        ref_has_prefix_digit(ref_up, "L") || ref_has_prefix_digit(ref_up, "FB") ||
        ref_has_prefix_digit(ref_up, "F") || ref_has_prefix_digit(ref_up, "TP") ||
        ref_has_prefix_digit(ref_up, "MH") || ref_has_prefix_digit(ref_up, "FID") ||
        ref_has_prefix_digit(ref_up, "JP") || ref_has_prefix_digit(ref_up, "H")) {
        return PolarizedRole::None;
    }

    if (ref_has_prefix_digit(ref_up, "D") || ref_has_prefix_digit(ref_up, "LED") ||
        ref_has_prefix_digit(ref_up, "CR") || ref_has_prefix_digit(ref_up, "VD")) {
        if (contains_any(lib_up, {"BIDIR", "BI-DIR"}) || contains_any(val_up, {"BIDIR", "BI-DIR"})) {
            return PolarizedRole::None;
        }
        return PolarizedRole::DiodeOrLed;
    }

    if (ref_has_prefix_digit(ref_up, "C")) {
        bool pol_pad = false;
        for (const auto& p : fp.pads) {
            const std::string pn = trim_ascii(p.pad_number);
            const std::string pf = to_upper_ascii(p.pin_function);
            if (pn == "+" || pn == "-" || pf == "+" || pf == "-" ||
                pf.find("ANOD") != std::string::npos || pf.find("CATH") != std::string::npos) {
                pol_pad = true;
                break;
            }
        }
        if (pol_pad ||
            contains_any(lib_up, {"CP_", "C_ELEC", "C_TANT", "C_POL", "TANTAL", "ELECTROLYT",
                                  "RADIAL_D", "AXIAL_D", "POLAR"}) ||
            contains_any(val_up, {"TANT", "ELEC", "POL"})) {
            return PolarizedRole::PolarizedCapacitor;
        }
        return PolarizedRole::None;
    }

    if (ref_has_prefix_digit(ref_up, "Q")) {
        if (n_pins >= 3 || contains_any(lib_up, {"MOSFET", "FET", "SOT", "DPAK", "TO-", "POWERPAK", "LFPAK"})) {
            return PolarizedRole::TransistorMosfet;
        }
        return PolarizedRole::None;
    }

    if (ref_has_prefix_digit(ref_up, "U") || ref_has_prefix_digit(ref_up, "IC") ||
        contains_any(lib_up, {"QFN", "DFN", "SON", "SOIC", "TSSOP", "SSOP", "MSOP", "QFP",
                              "LQFP", "TQFP", "BGA", "WLCSP", "LGA", "DIP-", "PLCC"})) {
        if (n_pins >= 3) return PolarizedRole::MultiPinIc;
    }

    return PolarizedRole::None;
}

// ---------------------------------------------------------------------------
// Polarity token & net classification
// ---------------------------------------------------------------------------

enum class PolarityClass {
    None,
    Positive,
    Ground,
    Negative,
};

bool is_voltage_number_token(std::string_view s) {
    // Matches forms like "5V", "3V3", "3.3V", "12V", "24V", "1V8", "5.0V", "5VDC", "12VDC".
    if (s.size() < 2) return false;
    if (s.size() >= 3 && s.substr(s.size() - 2) == "DC") s = s.substr(0, s.size() - 2);
    if (s.empty() || !std::isdigit(static_cast<unsigned char>(s.front()))) return false;
    std::size_t v_pos = s.find('V');
    if (v_pos == std::string_view::npos || v_pos == 0) return false;
    bool saw_dot = false;
    for (std::size_t i = 0; i < v_pos; ++i) {
        const char c = s[i];
        if (c == '.') {
            if (saw_dot) return false;
            saw_dot = true;
        } else if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    for (std::size_t i = v_pos + 1; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    return true;
}

PolarityClass classify_polarity_token(std::string_view raw) {
    std::string s = to_upper_ascii(trim_ascii(raw));
    if (s.empty()) return PolarityClass::None;
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    if (s.empty()) return PolarityClass::None;

    // Exclude multi-spec / range rating banners such as "18-30 V IN" or "5 V / 5 A OUT".
    if (s.find('/') != std::string::npos) return PolarityClass::None;
    for (std::size_t i = 1; i + 1 < s.size(); ++i) {
        if (s[i] == '-' && std::isdigit(static_cast<unsigned char>(s[i - 1])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            return PolarityClass::None;
        }
    }

    // Tokenize on spaces to handle compact labels like "+5V IN", "12V OUT", "GND IN".
    std::vector<std::string> toks;
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) toks.push_back(tok);
    if (toks.empty() || toks.size() > 2) return PolarityClass::None;
    if (toks.size() == 2) {
        const std::string& second = toks[1];
        if (second != "IN" && second != "OUT" && second != "DC" && second != "PWR" && second != "RAIL") {
            return PolarityClass::None;
        }
        s = toks[0];
    } else {
        s = toks[0];
    }

    // Exact polarity glyphs.
    if (s == "+" || s == "(+)" || s == "POS" || s == "V+" || s == "PWR+" || s == "IN+" ||
        s == "OUT+" || s == "DC+" || s == "BAT+" || s == "VBAT+" || s == "VCC+" || s == "B+") {
        return PolarityClass::Positive;
    }
    if (s == "-" || s == "(-)" || s == "NEG" || s == "V-" || s == "PWR-" || s == "IN-" ||
        s == "OUT-" || s == "DC-" || s == "BAT-" || s == "VBAT-" || s == "B-" ||
        s == "VEE" || s == "VNEG") {
        return PolarityClass::Negative;
    }
    if (s == "GND" || s == "PGND" || s == "AGND" || s == "DGND" || s == "SGND" ||
        s == "CGND" || s == "VSS" || s == "0V" || s == "COM" || s == "RTN" ||
        s == "RETURN" || s == "EARTH" || s == "GND_IN" || s == "GND_OUT") {
        return PolarityClass::Ground;
    }
    if (s == "VIN" || s == "VOUT" || s == "VBUS" || s == "VCC" || s == "VDD" ||
        s == "VBAT" || s == "VSYS" || s == "VPP" || s == "VPWR" || s == "VSUP" ||
        s == "V_IN" || s == "V_OUT" || s == "V_BUS" || s == "V_BAT" || s == "VPOS") {
        return PolarityClass::Positive;
    }

    if (s.front() == '+' && is_voltage_number_token(std::string_view(s).substr(1))) {
        return PolarityClass::Positive;
    }
    if (s.front() == '-' && is_voltage_number_token(std::string_view(s).substr(1))) {
        return PolarityClass::Negative;
    }
    if (is_voltage_number_token(s)) {
        return PolarityClass::Positive;
    }
    return PolarityClass::None;
}

PolarityClass classify_net_polarity(std::string_view net_name) {
    if (net_name.empty()) return PolarityClass::None;
    // Strip KiCad hierarchical sheet path prefix (e.g. "/Power/VIN" -> "VIN").
    const std::size_t slash = net_name.rfind('/');
    const std::string_view leaf = (slash == std::string_view::npos) ? net_name : net_name.substr(slash + 1);
    const std::string u = to_upper_ascii(trim_ascii(leaf));
    if (u.empty()) return PolarityClass::None;

    if (const PolarityClass direct = classify_polarity_token(u); direct != PolarityClass::None) {
        return direct;
    }

    // Ground net prefixes/suffixes.
    if (u.rfind("GND", 0) == 0 || u.rfind("PGND", 0) == 0 || u.rfind("AGND", 0) == 0 ||
        u.rfind("DGND", 0) == 0 || u.rfind("VSS", 0) == 0 ||
        (u.size() >= 4 && u.compare(u.size() - 4, 4, "_GND") == 0) ||
        (u.size() >= 5 && u.compare(u.size() - 5, 5, "_PGND") == 0) ||
        (u.size() >= 5 && u.compare(u.size() - 5, 5, "_AGND") == 0)) {
        return PolarityClass::Ground;
    }

    // Explicit negative supply rails (avoid false matches on "Net-(J1-Pad1)").
    if (u.front() == '-' && (u.size() >= 2 && (std::isdigit(static_cast<unsigned char>(u[1])) || u[1] == 'V'))) {
        return PolarityClass::Negative;
    }
    if (u.rfind("VEE", 0) == 0 || u.rfind("VNEG", 0) == 0 || u.rfind("V_NEG", 0) == 0 ||
        (u.size() >= 4 && u.compare(u.size() - 4, 4, "_NEG") == 0) ||
        (u.back() == '-' && (u.rfind("VIN", 0) == 0 || u.rfind("VOUT", 0) == 0 ||
                             u.rfind("VBAT", 0) == 0 || u.rfind("BAT", 0) == 0 ||
                             u.rfind("PWR", 0) == 0 || u.rfind("DC", 0) == 0))) {
        return PolarityClass::Negative;
    }

    // Positive supply rails.
    if (u.front() == '+' ||
        u.rfind("VIN", 0) == 0 || u.rfind("VOUT", 0) == 0 || u.rfind("VBUS", 0) == 0 ||
        u.rfind("VCC", 0) == 0 || u.rfind("VDD", 0) == 0 || u.rfind("AVDD", 0) == 0 ||
        u.rfind("DVDD", 0) == 0 || u.rfind("AVCC", 0) == 0 || u.rfind("VBAT", 0) == 0 ||
        u.rfind("VSYS", 0) == 0 || u.rfind("VPWR", 0) == 0 || u.rfind("PWR_IN", 0) == 0 ||
        u.rfind("PWR_OUT", 0) == 0 || u.rfind("V_IN", 0) == 0 || u.rfind("V_OUT", 0) == 0 ||
        u.rfind("V_BUS", 0) == 0 || u.rfind("VPOS", 0) == 0) {
        return PolarityClass::Positive;
    }
    // Check leading voltage prefix before '_' (e.g. "5V_IN", "3V3_REG", "12V_RAIL").
    const std::size_t us = u.find('_');
    if (us != std::string::npos && is_voltage_number_token(std::string_view(u).substr(0, us))) {
        return PolarityClass::Positive;
    }
    return PolarityClass::None;
}

bool polarity_contradicts(PolarityClass label, PolarityClass pad_net) {
    if (label == PolarityClass::None || pad_net == PolarityClass::None) return false;
    if (label == PolarityClass::Positive) {
        return pad_net == PolarityClass::Ground || pad_net == PolarityClass::Negative;
    }
    if (label == PolarityClass::Ground) {
        return pad_net == PolarityClass::Positive || pad_net == PolarityClass::Negative;
    }
    // Label == Negative: valid on Negative or Ground return, contradictory on Positive supply.
    return pad_net == PolarityClass::Positive;
}

// ---------------------------------------------------------------------------
// Pin-1 / cathode glyph semantic classification
// ---------------------------------------------------------------------------

enum class MarkerTargetRole {
    None,
    Pin1,
    AnodeOrPositive,
    CathodeOrNegative,
};

MarkerTargetRole classify_pin1_text_glyph(std::string_view raw, PolarizedRole comp_role) {
    const std::string s = to_upper_ascii(trim_ascii(raw));
    if (s.empty()) return MarkerTargetRole::None;
    if (s == "1" || s == "P1" || s == "PIN1" || s == "*" || s == "." || s == "O" ||
        s == "\xE2\x80\xA2") {
        return MarkerTargetRole::Pin1;
    }
    if (comp_role == PolarizedRole::DiodeOrLed || comp_role == PolarizedRole::PolarizedCapacitor) {
        if (s == "+" || s == "A" || s == "ANODE") return MarkerTargetRole::AnodeOrPositive;
        if (s == "-" || s == "K" || s == "C" || s == "CATH" || s == "CATHODE") {
            return MarkerTargetRole::CathodeOrNegative;
        }
    }
    return MarkerTargetRole::None;
}

// ---------------------------------------------------------------------------
// Geometry helpers
// ---------------------------------------------------------------------------

double dist_point_to_shapes(Vec2 pt, const std::vector<Shape>& shapes) {
    double best = 1e300;
    for (const auto& sh : shapes) {
        best = std::min(best, dist_point_shape(pt, sh));
    }
    return best;
}

double dist_prim_to_pad_shapes(const SilkPrimitive& prim,
                               const std::vector<std::pair<Box, Shape>>& face_pads,
                               double pad_margin) {
    double best = 1e300;
    const Box query_box = prim.bbox.inflated(pad_margin + 10.0);
    for (const auto& [pbox, pshape] : face_pads) {
        if (pbox.x1 < query_box.x0 || pbox.x0 > query_box.x1 ||
            pbox.y1 < query_box.y0 || pbox.y0 > query_box.y1) {
            continue;
        }
        for (const auto& msh : prim.shapes) {
            best = std::min(best, dist_shape_shape(msh, pshape));
        }
    }
    return best;
}

// A supply net alone cannot identify a diode or capacitor terminal.
PolarityClass terminal_polarity(std::string_view raw) {
    const std::string name = to_upper_ascii(trim_ascii(raw));
    if (name == "K" || name == "CATH" || name == "CATHODE" || name == "-")
        return PolarityClass::Negative;
    if (name == "A" || name == "ANODE" || name == "+") return PolarityClass::Positive;
    return PolarityClass::None;
}

PolarityClass record_polarity(SemanticSilkscreenReport& report, const KiCadFootprint& fp,
                              const KiCadPad& pad, PolarizedRole role, const SilkPrimitive* label = nullptr) {
    PolarityDecision d;
    d.component_ref = fp.reference;
    d.component_uuid = fp.uuid;
    d.pad_name = pad.pad_number;
    d.pin_uuid = pad.uuid;
    d.pin_function = pad.pin_function;
    d.net_name = pad.net_name;
    if (label) {
        d.glyph_text = label->text;
        d.glyph_uuid = label->uuid;
    }
    const auto classify = label ? classify_polarity_token : terminal_polarity;
    const auto name = classify(pad.pad_number);
    const auto function = classify(pad.pin_function);
    const auto net = label ? classify_net_polarity(pad.net_name) : PolarityClass::None;
    auto polarity = name != PolarityClass::None ? name : function;
    if (name != PolarityClass::None && function != PolarityClass::None && name != function) {
        polarity = PolarityClass::None;
        d.reason = "Pad name and schematic pin function conflict.";
    } else if (polarity_contradicts(polarity, net)) {
        polarity = PolarityClass::None;
        d.reason = "Terminal polarity and connector net conflict.";
    } else if (net != PolarityClass::None) {
        polarity = net;
        d.reason = "The connector net identifies the rail.";
    } else if (polarity == PolarityClass::None) {
        d.reason = label ? "No polarity in pad name, schematic pin function or connector net."
                         : "No polarity in pad name or schematic pin function.";
    } else {
        d.reason = name != PolarityClass::None ? "The pad name identifies the terminal."
                                              : "The schematic pin function identifies the terminal.";
    }
    const bool diode = role == PolarizedRole::DiodeOrLed;
    switch (polarity) {
        case PolarityClass::None: d.polarity = "unassessed"; break;
        case PolarityClass::Positive: d.polarity = diode ? "anode" : "positive"; break;
        case PolarityClass::Negative: d.polarity = diode ? "cathode" : "negative"; break;
        case PolarityClass::Ground: d.polarity = "ground"; break;
    }
    report.polarity_decisions.push_back(std::move(d));
    return polarity;
}

struct TargetPinInfo {
    std::string pin1;
    std::string positive;
    std::string negative;
};

TargetPinInfo resolve_target_pins(const KiCadFootprint& fp, PolarizedRole role,
                                  const std::vector<const KiCadPad*>& pads,
                                  SemanticSilkscreenReport& report) {
    TargetPinInfo info;
    for (const auto* pad : pads) {
        const auto name = to_upper_ascii(pad->pad_number);
        if (name == "1" || (name == "A1" && info.pin1.empty())) info.pin1 = pad->pad_number;
    }
    if (role != PolarizedRole::DiodeOrLed && role != PolarizedRole::PolarizedCapacitor) return info;

    const auto first = report.polarity_decisions.size();
    bool ambiguous = false;
    for (const auto* pad : pads) {
        const auto polarity = record_polarity(report, fp, *pad, role);
        if (polarity == PolarityClass::None) continue;
        auto& target = polarity == PolarityClass::Positive ? info.positive : info.negative;
        if (!target.empty() && target != pad->pad_number) ambiguous = true;
        target = pad->pad_number;
    }
    if (ambiguous || (!info.positive.empty() && info.positive == info.negative)) {
        for (auto i = first; i < report.polarity_decisions.size(); ++i) {
            auto& d = report.polarity_decisions[i];
            if (d.polarity == "unassessed") continue;
            d.polarity = "unassessed";
            d.reason = "The terminal names do not identify a unique polarity target.";
        }
        info.positive.clear();
        info.negative.clear();
    }
    return info;
}

void add_finding(SemanticSilkscreenReport& report, SemanticSilkscreenFinding f) {
    switch (f.kind) {
        case SemanticSilkscreenKind::HiddenPin1Marker:      ++report.counts.hidden_pin1_markers; break;
        case SemanticSilkscreenKind::MissingPin1Marker:     ++report.counts.missing_pin1_markers; break;
        case SemanticSilkscreenKind::MisplacedPin1Marker:   ++report.counts.misplaced_pin1_markers; break;
        case SemanticSilkscreenKind::PolarityLabelMismatch: ++report.counts.polarity_label_mismatches; break;
    }
    report.findings.push_back(std::move(f));
}

}  // namespace

SemanticSilkscreenReport SemanticSilkscreenAudit::run(const KiCadPcb& pcb) const {
    SemanticSilkscreenReport report;

    // 1. Collect all F.SilkS / B.SilkS primitives (board-level and footprint-level).
    std::vector<SilkPrimitive> board_prims;
    std::vector<std::vector<SilkPrimitive>> fp_prims(pcb.footprints.size());

    if (pcb.root.is_list) {
        for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
            const KiCadSExpr& item = pcb.root.items[idx];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if (h == "gr_circle" || h == "gr_line" || h == "gr_arc" ||
                h == "gr_poly" || h == "gr_rect" || h == "gr_text") {
                parse_silk_node(item, false, {0.0, 0.0}, 0.0, board_prims);
            }
        }
    }
    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const KiCadFootprint& fp = pcb.footprints[fi];
        if (fp.top_level_index == 0 || fp.top_level_index >= pcb.root.size()) continue;
        const KiCadSExpr& fp_node = pcb.root.items[fp.top_level_index];
        for (std::size_t j = 1; j < fp_node.size(); ++j) {
            const KiCadSExpr& sub = fp_node.items[j];
            if (!sub.is_list) continue;
            const std::string& sh = sub.head();
            if (sh == "fp_circle" || sh == "fp_line" || sh == "fp_arc" ||
                sh == "fp_poly" || sh == "fp_rect" || sh == "fp_text" || sh == "property") {
                parse_silk_node(sub, true, fp.position_um, fp.rotation_deg, fp_prims[fi]);
            }
        }
    }

    // 2. Collect exposed copper pad shapes per outer side for pad-overlap visibility checks.
    std::vector<std::pair<Box, Shape>> f_cu_pads;
    std::vector<std::pair<Box, Shape>> b_cu_pads;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
            const Shape sh = pad.copper_shape_world();
            const Box bb = sh.bbox();
            if (pad.on_layer("F.Cu")) f_cu_pads.emplace_back(bb, sh);
            if (pad.on_layer("B.Cu")) b_cu_pads.emplace_back(bb, sh);
        }
    }

    // 3. Identify fitted polarized components and fitted connectors.
    struct PolarizedComp {
        std::size_t fp_idx = 0;
        PolarizedRole role = PolarizedRole::None;
        std::string silk_layer;
        std::string fab_layer;
        std::vector<Shape> body_shapes;
        Box envelope_box;
        Vec2 pad_centroid;
    };
    std::vector<PolarizedComp> pol_comps;

    struct ConnectorComp {
        std::size_t fp_idx = 0;
        bool accessible_front = false;
        bool accessible_back = false;
        std::vector<const KiCadPad*> elec_pads;
    };
    std::vector<ConnectorComp> connectors;

    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const KiCadFootprint& fp = pcb.footprints[fi];
        if (footprint_is_unfitted(pcb, fp)) continue;

        if (footprint_is_connector(fp)) {
            ConnectorComp cc;
            cc.fp_idx = fi;
            std::vector<const KiCadPad*> all_cu_pads;
            for (const auto& p : fp.pads) {
                if (p.pad_type == "np_thru_hole" || p.copper_layers.empty()) continue;
                all_cu_pads.push_back(&p);
                if (!is_auxiliary_pad_number(to_upper_ascii(p.pad_number))) {
                    cc.elec_pads.push_back(&p);
                }
                if (p.on_layer("F.Cu")) cc.accessible_front = true;
                if (p.on_layer("B.Cu")) cc.accessible_back = true;
            }
            if (cc.elec_pads.size() < 2) cc.elec_pads = std::move(all_cu_pads);
            if (cc.elec_pads.size() >= 2) {
                if (fp.layer == "B.Cu") cc.accessible_back = true;
                else cc.accessible_front = true;
                connectors.push_back(std::move(cc));
            }
            continue;
        }

        const PolarizedRole role = classify_polarized_role(fp);
        if (role == PolarizedRole::None) continue;

        PolarizedComp pc;
        pc.fp_idx = fi;
        pc.role = role;
        const bool is_back = (fp.layer == "B.Cu");
        pc.silk_layer = is_back ? "B.SilkS" : "F.SilkS";
        pc.fab_layer = is_back ? "B.Fab" : "F.Fab";
        pc.body_shapes = extract_opaque_body_shapes(pcb, fp, pc.fab_layer);

        Vec2 psum{0.0, 0.0};
        int pcnt = 0;
        for (const auto& p : fp.pads) {
            if (p.pad_type == "np_thru_hole" || p.copper_layers.empty()) continue;
            pc.envelope_box.add(p.copper_shape_world().bbox());
            if (!is_auxiliary_pad_number(to_upper_ascii(p.pad_number))) {
                psum = psum + p.position_um;
                ++pcnt;
            }
        }
        for (const auto& bsh : pc.body_shapes) pc.envelope_box.add(bsh.bbox());
        pc.pad_centroid = (pcnt > 0) ? (psum * (1.0 / static_cast<double>(pcnt))) : fp.position_um;
        pol_comps.push_back(std::move(pc));
    }

    report.polarized_components_checked = static_cast<int>(pol_comps.size());
    report.connectors_checked = static_cast<int>(connectors.size());

    // 4. Pin-1 / cathode orientation audit for each fitted polarized component.
    for (std::size_t pci = 0; pci < pol_comps.size(); ++pci) {
        const auto& pc = pol_comps[pci];
        const KiCadFootprint& fp = pcb.footprints[pc.fp_idx];
        const auto& face_pads = (pc.silk_layer == "B.SilkS") ? b_cu_pads : f_cu_pads;

        // Gather electrical pads of this component for distance comparisons.
        std::vector<const KiCadPad*> elec_pads;
        for (const auto& p : fp.pads) {
            if (p.pad_type == "np_thru_hole" || p.copper_layers.empty()) continue;
            if (is_auxiliary_pad_number(to_upper_ascii(p.pad_number))) continue;
            elec_pads.push_back(&p);
        }
        if (elec_pads.size() < 2) continue;

        const auto targets = resolve_target_pins(fp, pc.role, elec_pads, report);
        auto nearest_pad_dists = [&](Vec2 pt, const std::string& want_pin) {
            double d_target = 1e300;
            const KiCadPad* target_pad = nullptr;
            double d_other = 1e300;
            const KiCadPad* other_pad = nullptr;
            for (const auto* p : elec_pads) {
                const double d = norm(pt - p->position_um);
                if (p->pad_number == want_pin) {
                    if (d < d_target - kEpsUm ||
                        (std::abs(d - d_target) <= kEpsUm && target_pad && p->uuid < target_pad->uuid)) {
                        d_target = d;
                        target_pad = p;
                    }
                } else {
                    if (d < d_other - kEpsUm ||
                        (std::abs(d - d_other) <= kEpsUm && other_pad &&
                         std::tie(p->pad_number, p->uuid) < std::tie(other_pad->pad_number, other_pad->uuid))) {
                        d_other = d;
                        other_pad = p;
                    }
                }
            }
            return std::make_tuple(d_target, target_pad, d_other, other_pad);
        };

        // Mark footprint-local symmetric outline pairs so symmetric silkscreen boxes
        // do not masquerade as orientation witnesses.
        const auto& local_prims = fp_prims[pc.fp_idx];
        std::vector<bool> is_symmetric_outline(local_prims.size(), false);
        for (std::size_t a = 0; a < local_prims.size(); ++a) {
            const auto& pa = local_prims[a];
            if (pa.layer != pc.silk_layer) continue;
            if (pa.prim_kind == SilkPrimKind::Rect) {
                if (norm(pa.rep_point_um - pc.pad_centroid) <= 150.0) {
                    is_symmetric_outline[a] = true;
                }
            } else if (pa.prim_kind == SilkPrimKind::Circle) {
                // Large body outline circle centered on component (e.g., radial cap can).
                if (pa.radius_um > 1250.0 && norm(pa.rep_point_um - pc.pad_centroid) <= 250.0) {
                    is_symmetric_outline[a] = true;
                }
            } else if (pa.prim_kind == SilkPrimKind::Line) {
                for (std::size_t b = a + 1; b < local_prims.size(); ++b) {
                    const auto& pb = local_prims[b];
                    if (pb.layer != pc.silk_layer || pb.prim_kind != SilkPrimKind::Line) continue;
                    if (std::abs(pa.length_um - pb.length_um) > 50.0) continue;
                    if (std::abs(pa.stroke_width_um - pb.stroke_width_um) > 25.0) continue;
                    const Vec2 mid_ab = (pa.rep_point_um + pb.rep_point_um) * 0.5;
                    if (norm(mid_ab - pc.pad_centroid) <= 150.0 && norm(pa.rep_point_um - pb.rep_point_um) > 50.0) {
                        is_symmetric_outline[a] = true;
                        is_symmetric_outline[b] = true;
                    }
                }
            }
        }

        // Collect candidate markers (footprint-local + nearest board-level on assembly side).
        struct CandidateEval {
            const SilkPrimitive* prim = nullptr;
            MarkerTargetRole role = MarkerTargetRole::None;
            std::string target_pin;
            const KiCadPad* target_pad = nullptr;
            const KiCadPad* other_pad = nullptr;
            double d_target = 1e300;
            double d_other = 1e300;
            bool under_body = false;
            bool on_pad = false;
            bool strictly_closer = false;
        };

        std::vector<CandidateEval> candidates;
        bool unresolved_marker = false;

        auto consider_prim = [&](const SilkPrimitive& sp) {
            if (sp.layer != pc.silk_layer) return;
            MarkerTargetRole trole = MarkerTargetRole::None;
            if (sp.prim_kind == SilkPrimKind::Text) {
                if (sp.is_reference_or_value) return;
                trole = classify_pin1_text_glyph(sp.text, pc.role);
                if (trole == MarkerTargetRole::None) return;
            } else if (sp.prim_kind == SilkPrimKind::Circle) {
                if (sp.radius_um > 1250.0) return;
                trole = MarkerTargetRole::Pin1;
            } else {
                // A diode bar denotes the cathode. Dots and "1" denote pin identity.
                const bool bar = sp.prim_kind == SilkPrimKind::Line || sp.prim_kind == SilkPrimKind::Rect;
                trole = bar && pc.role == PolarizedRole::DiodeOrLed
                            ? MarkerTargetRole::CathodeOrNegative : MarkerTargetRole::Pin1;
            }

            const auto& want_pin = trole == MarkerTargetRole::Pin1 ? targets.pin1 :
                                   trole == MarkerTargetRole::AnodeOrPositive ? targets.positive : targets.negative;
            if (want_pin.empty()) {
                unresolved_marker = true;
                return;
            }

            auto [dt, tpad, d_oth, opad] = nearest_pad_dists(sp.rep_point_um, want_pin);
            if (!tpad || !opad) return;

            // Ignore symmetric/equidistant outline lines or arcs (midpoints equally close to two pins).
            if ((sp.prim_kind == SilkPrimKind::Line || sp.prim_kind == SilkPrimKind::Arc ||
                 sp.prim_kind == SilkPrimKind::Rect) &&
                std::abs(dt - d_oth) <= options_.pin1_strict_margin_um) {
                return;
            }

            CandidateEval ev;
            ev.prim = &sp;
            ev.role = trole;
            ev.target_pin = want_pin;
            ev.target_pad = tpad;
            ev.other_pad = opad;
            ev.d_target = dt;
            ev.d_other = d_oth;
            if (!pc.body_shapes.empty()) {
                ev.under_body = (dist_point_to_shapes(sp.rep_point_um, pc.body_shapes) <=
                                 options_.body_visibility_margin_um + kEpsUm);
            }
            ev.on_pad = (dist_prim_to_pad_shapes(sp, face_pads, options_.pad_overlap_clearance_um) <=
                         options_.pad_overlap_clearance_um + kEpsUm);
            ev.strictly_closer = (dt + options_.pin1_strict_margin_um < d_oth);
            candidates.push_back(std::move(ev));
        };

        for (std::size_t li = 0; li < local_prims.size(); ++li) {
            if (is_symmetric_outline[li]) continue;
            consider_prim(local_prims[li]);
        }

        // Associate board-level gr_* primitives that sit within pin1_search_margin_um and
        // are strictly closer to this polarized component than any other polarized component.
        const Box search_box = pc.envelope_box.inflated(options_.pin1_search_margin_um);
        for (const auto& bp : board_prims) {
            if (bp.layer != pc.silk_layer) continue;
            if (bp.bbox.x1 < search_box.x0 || bp.bbox.x0 > search_box.x1 ||
                bp.bbox.y1 < search_box.y0 || bp.bbox.y0 > search_box.y1) {
                continue;
            }
            // Skip if another polarized component on the same side is closer to this board primitive.
            const double my_d = norm(bp.rep_point_um - pc.pad_centroid);
            bool closer_to_other = false;
            for (std::size_t oi = 0; oi < pol_comps.size(); ++oi) {
                if (oi == pci || pol_comps[oi].silk_layer != pc.silk_layer) continue;
                const double od = norm(bp.rep_point_um - pol_comps[oi].pad_centroid);
                if (od + kEpsUm < my_d) {
                    closer_to_other = true;
                    break;
                }
            }
            if (closer_to_other) continue;
            consider_prim(bp);
        }

        // A valid pin-1 mark must never hide an incorrect polarity glyph, or vice versa.
        auto check_markers = [&](MarkerTargetRole role) {
            const CandidateEval* best_hidden = nullptr;
            const CandidateEval* best_misplaced = nullptr;
            for (const auto& cand : candidates) {
                if (cand.role != role) continue;
                const bool visible = !cand.under_body && !cand.on_pad;
                if (visible && cand.strictly_closer) return;
                if (!visible) {
                    if (!best_hidden || cand.d_target < best_hidden->d_target - kEpsUm) best_hidden = &cand;
                } else if (!best_misplaced || cand.d_other < best_misplaced->d_other - kEpsUm) {
                    best_misplaced = &cand;
                }
            }

            const std::string marker = role == MarkerTargetRole::Pin1 ? "pin-1 marker" : "polarity marker";
            if (best_hidden) {
                SemanticSilkscreenFinding f;
                f.kind = SemanticSilkscreenKind::HiddenPin1Marker;
                f.severity = "error";
                f.component_ref = fp.reference;
                f.component_uuid = fp.uuid;
                f.pin_number = best_hidden->target_pin;
                f.pin_uuid = best_hidden->target_pad->uuid;
                f.pin_function = best_hidden->target_pad->pin_function;
                f.net_name = best_hidden->target_pad->net_name;
                f.glyph_kind = best_hidden->prim->kind_tag;
                f.glyph_text = best_hidden->prim->text;
                f.glyph_uuid = best_hidden->prim->uuid;
                f.layer = pc.silk_layer;
                f.position_um = best_hidden->prim->rep_point_um;
                f.pin_position_um = best_hidden->target_pad->position_um;
                f.distance_to_target_um = best_hidden->d_target;
                f.distance_to_nearest_other_um = best_hidden->d_other;
                std::string cause;
                if (best_hidden->under_body && best_hidden->on_pad) {
                    cause = "lies under opaque body and overlaps an exposed solder pad";
                } else if (best_hidden->under_body) {
                    cause = "lies under opaque component body (" + pc.fab_layer + ")";
                } else {
                    cause = "overlaps an exposed solder pad";
                }
                f.reason = marker + " (" + f.glyph_kind + ") for " + fp.reference +
                           " pin " + f.pin_number + " on " + pc.silk_layer + " " + cause;
                add_finding(report, std::move(f));
            } else if (best_misplaced) {
                SemanticSilkscreenFinding f;
                f.kind = SemanticSilkscreenKind::MisplacedPin1Marker;
                f.severity = "error";
                f.component_ref = fp.reference;
                f.component_uuid = fp.uuid;
                f.pin_number = best_misplaced->target_pin;
                f.pin_uuid = best_misplaced->target_pad->uuid;
                f.pin_function = best_misplaced->target_pad->pin_function;
                f.net_name = best_misplaced->target_pad->net_name;
                f.glyph_kind = best_misplaced->prim->kind_tag;
                f.glyph_text = best_misplaced->prim->text;
                f.glyph_uuid = best_misplaced->prim->uuid;
                f.layer = pc.silk_layer;
                f.position_um = best_misplaced->prim->rep_point_um;
                f.pin_position_um = best_misplaced->target_pad->position_um;
                f.distance_to_target_um = best_misplaced->d_target;
                f.distance_to_nearest_other_um = best_misplaced->d_other;
                f.reason = marker + " (" + f.glyph_kind + ") for " + fp.reference +
                           " on " + pc.silk_layer + " is not strictly closer to target pin " +
                           f.pin_number + " (" + fmt_mm(best_misplaced->d_target) + " mm) than to pin " +
                           best_misplaced->other_pad->pad_number + " (" +
                           fmt_mm(best_misplaced->d_other) + " mm)";
                add_finding(report, std::move(f));
            }
        };
        check_markers(MarkerTargetRole::Pin1);
        check_markers(MarkerTargetRole::AnodeOrPositive);
        check_markers(MarkerTargetRole::CathodeOrNegative);

        if (candidates.empty() && !unresolved_marker) {
            const auto& target = !targets.pin1.empty() ? targets.pin1 :
                                 !targets.negative.empty() ? targets.negative : targets.positive;
            if (target.empty()) continue;
            const auto* tpad = *std::find_if(elec_pads.begin(), elec_pads.end(), [&](const KiCadPad* p) {
                return p->pad_number == target;
            });
            SemanticSilkscreenFinding f;
            f.kind = SemanticSilkscreenKind::MissingPin1Marker;
            f.severity = "error";
            f.component_ref = fp.reference;
            f.component_uuid = fp.uuid;
            f.pin_number = tpad->pad_number;
            f.pin_uuid = tpad->uuid;
            f.pin_function = tpad->pin_function;
            f.net_name = tpad->net_name;
            f.glyph_kind = "none";
            f.layer = pc.silk_layer;
            f.position_um = tpad->position_um;
            f.pin_position_um = tpad->position_um;
            f.reason = "missing visible external silkscreen pin-1/orientation marker for " +
                       fp.reference + " pin " + f.pin_number + " on " + pc.silk_layer;
            add_finding(report, std::move(f));
        }
    }

    // 5. Connector terminal polarity witness audit.
    auto check_connector_label = [&](const ConnectorComp& cc,
                                     const SilkPrimitive& label,
                                     PolarityClass label_pol) {
        const KiCadFootprint& fp = pcb.footprints[cc.fp_idx];
        ++report.polarity_labels_checked;

        double d1 = 1e300;
        const KiCadPad* p1 = nullptr;
        for (const auto* p : cc.elec_pads) {
            const double d = norm(label.rep_point_um - p->position_um);
            if (d < d1 - kEpsUm ||
                (std::abs(d - d1) <= kEpsUm && p1 &&
                 std::tie(p->pad_number, p->position_um.x, p->position_um.y, p->uuid) <
                     std::tie(p1->pad_number, p1->position_um.x, p1->position_um.y, p1->uuid))) {
                d1 = d;
                p1 = p;
            }
        }
        if (!p1) return;
        const auto pad_pol = record_polarity(report, fp, *p1, PolarizedRole::None, &label);

        // Nearest pad on a different net (or nearest other pad if all pads have empty net).
        double d2 = 1e300;
        const KiCadPad* p2 = nullptr;
        for (const auto* p : cc.elec_pads) {
            if (p == p1) continue;
            if (!p1->net_name.empty() && p->net_name == p1->net_name) continue;
            const double d = norm(label.rep_point_um - p->position_um);
            if (d < d2 - kEpsUm ||
                (std::abs(d - d2) <= kEpsUm && p2 &&
                 std::tie(p->pad_number, p->position_um.x, p->position_um.y, p->uuid) <
                     std::tie(p2->pad_number, p2->position_um.x, p2->position_um.y, p2->uuid))) {
                d2 = d;
                p2 = p;
            }
        }

        if (p2 && (d2 - d1) <= options_.polarity_tie_margin_um + kEpsUm) {
            auto& d = report.polarity_decisions.back();
            d.polarity = "unassessed";
            d.reason = "Ambiguous pad attribution: distance margin " + fmt_mm(d2 - d1) +
                       " mm <= " + fmt_mm(options_.polarity_tie_margin_um) +
                       " mm between pad " + p1->pad_number + " and pad " + p2->pad_number + ".";
            SemanticSilkscreenFinding f;
            f.kind = SemanticSilkscreenKind::PolarityLabelMismatch;
            f.severity = "error";
            f.component_ref = fp.reference;
            f.component_uuid = fp.uuid;
            f.pin_number = p1->pad_number;
            f.pin_uuid = p1->uuid;
            f.pin_function = p1->pin_function;
            f.net_name = p1->net_name;
            f.glyph_kind = label.kind_tag;
            f.glyph_text = label.text;
            f.glyph_uuid = label.uuid;
            f.layer = label.layer;
            f.position_um = label.rep_point_um;
            f.pin_position_um = p1->position_um;
            f.distance_to_target_um = d1;
            f.distance_to_nearest_other_um = d2;
            f.reason = "ambiguous polarity label '" + label.text + "' on " + label.layer +
                       " near " + fp.reference + ": distance to pad " + p1->pad_number +
                       " (" + p1->net_name + ") is " + fmt_mm(d1) + " mm vs pad " +
                       p2->pad_number + " (" + p2->net_name + ") at " + fmt_mm(d2) +
                       " mm (margin " + fmt_mm(d2 - d1) + " mm <= " +
                       fmt_mm(options_.polarity_tie_margin_um) + " mm)";
            add_finding(report, std::move(f));
            return;
        }

        if (polarity_contradicts(label_pol, pad_pol)) {
            SemanticSilkscreenFinding f;
            f.kind = SemanticSilkscreenKind::PolarityLabelMismatch;
            f.severity = "error";
            f.component_ref = fp.reference;
            f.component_uuid = fp.uuid;
            f.pin_number = p1->pad_number;
            f.pin_uuid = p1->uuid;
            f.pin_function = p1->pin_function;
            f.net_name = p1->net_name;
            f.glyph_kind = label.kind_tag;
            f.glyph_text = label.text;
            f.glyph_uuid = label.uuid;
            f.layer = label.layer;
            f.position_um = label.rep_point_um;
            f.pin_position_um = p1->position_um;
            f.distance_to_target_um = d1;
            if (p2) f.distance_to_nearest_other_um = d2;
            f.reason = "polarity label '" + label.text + "' on " + label.layer +
                       " is nearest " + fp.reference + " pad " + p1->pad_number +
                       " with contradictory polarity on net '" + p1->net_name + "' (" + fmt_mm(d1) + " mm)";
            add_finding(report, std::move(f));
        }
    };

    // 5a. Footprint-local polarity text inside connectors.
    for (const auto& cc : connectors) {
        for (const auto& lp : fp_prims[cc.fp_idx]) {
            if (lp.prim_kind != SilkPrimKind::Text || lp.is_reference_or_value) continue;
            const PolarityClass pol = classify_polarity_token(lp.text);
            if (pol == PolarityClass::None) continue;
            check_connector_label(cc, lp, pol);
        }
    }

    // 5b. Board-level gr_text polarity labels associated with the nearest accessible connector.
    if (!connectors.empty()) {
        for (const auto& bp : board_prims) {
            if (bp.prim_kind != SilkPrimKind::Text) continue;
            const PolarityClass pol = classify_polarity_token(bp.text);
            if (pol == PolarityClass::None) continue;

            const bool on_back = (bp.layer == "B.SilkS");
            double best_d = options_.connector_label_max_dist_um + kEpsUm;
            const ConnectorComp* best_cc = nullptr;
            for (const auto& cc : connectors) {
                if (on_back ? !cc.accessible_back : !cc.accessible_front) continue;
                double min_pad_d = 1e300;
                for (const auto* p : cc.elec_pads) {
                    min_pad_d = std::min(min_pad_d, norm(bp.rep_point_um - p->position_um));
                }
                if (min_pad_d < best_d - kEpsUm ||
                    (std::abs(min_pad_d - best_d) <= kEpsUm && best_cc &&
                     pcb.footprints[cc.fp_idx].reference < pcb.footprints[best_cc->fp_idx].reference)) {
                    best_d = min_pad_d;
                    best_cc = &cc;
                }
            }
            if (best_cc) {
                check_connector_label(*best_cc, bp, pol);
            }
        }
    }

    // 6. Deterministic total-order sorting of findings.
    std::stable_sort(report.findings.begin(), report.findings.end(),
              [](const SemanticSilkscreenFinding& a, const SemanticSilkscreenFinding& b) {
                  return std::tie(a.kind, a.component_ref, a.pin_number, a.layer,
                                  a.glyph_kind, a.glyph_text, a.position_um.x, a.position_um.y,
                                  a.reason) <
                         std::tie(b.kind, b.component_ref, b.pin_number, b.layer,
                                  b.glyph_kind, b.glyph_text, b.position_um.x, b.position_um.y,
                                  b.reason);
              });

    return report;
}

SemanticSilkscreenReport audit_semantic_silkscreen(const KiCadPcb& pcb,
                                                   const SemanticSilkscreenOptions& options) {
    return SemanticSilkscreenAudit(options).run(pcb);
}

}  // namespace kr
