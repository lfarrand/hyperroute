// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/designator_placement.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kAngleTolDeg = 1e-6;
constexpr double kPoseTolUm = 1e-6;
constexpr double kEpsUm = 1e-3;

std::string normalize_silk_layer(std::string_view raw) {
    if (raw == "F.Silkscreen") return "F.SilkS";
    if (raw == "B.Silkscreen") return "B.SilkS";
    return std::string(raw);
}

bool is_silk_layer(std::string_view layer) {
    return layer == "F.SilkS" || layer == "B.SilkS";
}

bool is_mask_layer(std::string_view layer) {
    return layer == "F.Mask" || layer == "B.Mask";
}

double normalize_angle_deg(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (a < kAngleTolDeg || std::abs(a - 360.0) < kAngleTolDeg) a = 0.0;
    return a;
}

double angular_diff_deg(double a, double b) {
    double d = std::abs(normalize_angle_deg(a) - normalize_angle_deg(b));
    if (d > 180.0) d = 360.0 - d;
    return d;
}

// KiCad board-frame rotation (+X right, +Y down; positive angle is CCW on screen: +X -> -Y).
Vec2 kicad_rotate_vec(Vec2 p, double deg) {
    const double rem = normalize_angle_deg(deg);
    auto near_deg = [&](double target) { return std::abs(rem - target) < 1e-9; };
    if (near_deg(0.0)) return p;
    if (near_deg(90.0)) return {p.y, -p.x};
    if (near_deg(180.0)) return {-p.x, -p.y};
    if (near_deg(270.0)) return {-p.y, p.x};
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

std::string format_double_classic(double v, int max_decimals = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[96];
    auto res = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, max_decimals);
    std::string s;
    if (res.ec == std::errc{}) {
        s.assign(buf, res.ptr);
    } else {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os.setf(std::ios::fixed, std::ios::floatfield);
        os.precision(max_decimals);
        os << v;
        s = os.str();
    }
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0" || s.empty()) s = "0";
    return s;
}

std::string format_mm_classic(double um) { return format_double_classic(um / 1000.0, 6); }

std::string format_angle_classic(double deg) {
    return format_double_classic(normalize_angle_deg(deg), 6);
}

std::string escape_json(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0x0Fu]);
                    out.push_back(kHex[c & 0x0Fu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

bool read_yes_no_atom(std::string_view atom, bool& out) {
    if (atom == "yes" || atom == "true") {
        out = true;
        return true;
    }
    if (atom == "no" || atom == "false") {
        out = false;
        return true;
    }
    return false;
}

bool sexpr_is_locked(const KiCadSExpr& node) {
    for (std::size_t i = 1; i < node.size(); ++i) {
        if (!node.items[i].is_list && node.items[i].atom == "locked") return true;
        if (node.items[i].is_list && node.items[i].head() == "locked") {
            if (node.items[i].size() == 1) return true;
            if (node.items[i].size() >= 2 && !node.items[i].items[1].is_list) {
                bool b = false;
                if (read_yes_no_atom(node.items[i].items[1].atom, b)) return b;
            }
        }
    }
    return false;
}

bool sexpr_is_hidden(const KiCadSExpr& node) {
    if (const auto* hn = node.find("hide")) {
        if (hn->size() == 1) return true;
        if (hn->size() >= 2 && !hn->items[1].is_list) {
            bool b = false;
            if (read_yes_no_atom(hn->items[1].atom, b)) return b;
        }
    }
    if (const auto* eff = node.find("effects")) {
        if (const auto* eh = eff->find("hide")) {
            if (eh->size() == 1) return true;
            if (eh->size() >= 2 && !eh->items[1].is_list) {
                bool b = false;
                if (read_yes_no_atom(eh->items[1].atom, b)) return b;
            }
        }
    }
    for (std::size_t k = 1; k < node.size(); ++k) {
        if (!node.items[k].is_list && node.items[k].atom == "hide") return true;
    }
    return false;
}

struct ParsedAt {
    double x_um = 0.0;
    double y_um = 0.0;
    double angle_deg = 0.0;
    bool has_angle = false;
    std::vector<std::string> trailing_raw;
};

bool parse_at_node(const KiCadSExpr& at, std::string_view raw_text, ParsedAt& out) {
    if (!at.is_list || at.size() < 3) return false;
    if (at.items[1].is_list || at.items[2].is_list) return false;
    double xmm = 0.0, ymm = 0.0;
    if (!parse_number(at.items[1].atom, xmm) || !parse_number(at.items[2].atom, ymm)) return false;
    out.x_um = xmm * 1000.0;
    out.y_um = ymm * 1000.0;
    out.angle_deg = 0.0;
    out.has_angle = false;
    out.trailing_raw.clear();
    std::size_t idx = 3;
    if (idx < at.size() && !at.items[idx].is_list) {
        double ang = 0.0;
        if (parse_number(at.items[idx].atom, ang)) {
            out.angle_deg = ang;
            out.has_angle = true;
            ++idx;
        }
    }
    for (; idx < at.size(); ++idx) {
        const auto& item = at.items[idx];
        out.trailing_raw.emplace_back(raw_text.substr(item.byte_start, item.byte_end - item.byte_start));
    }
    return true;
}

std::string format_at_node(double x_um, double y_um, double angle_deg, bool include_angle,
                           const std::vector<std::string>& trailing_raw) {
    std::string s = "(at " + format_mm_classic(x_um) + " " + format_mm_classic(y_um);
    const double norm_ang = normalize_angle_deg(angle_deg);
    if (include_angle || norm_ang != 0.0) {
        s += " " + format_angle_classic(norm_ang);
    }
    for (const auto& t : trailing_raw) {
        s += " " + t;
    }
    s += ")";
    return s;
}

struct TextMetrics {
    double font_h_um = 1000.0;
    double font_w_um = 1000.0;
    double stroke_um = 150.0;
    double total_w_um = 1150.0;
    double total_h_um = 1400.0;
    // Text-local extents relative to anchor (before rotation by text angle).
    double x0 = -575.0;
    double x1 = 575.0;
    double y0 = -700.0;
    double y1 = 700.0;
    Vec2 local_center{0.0, 0.0};
};

TextMetrics compute_text_metrics(const KiCadSExpr& node, std::string_view text_val) {
    TextMetrics m;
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
                const double h_mm = sz->number_at(1);
                const double w_mm = sz->number_at(2);
                if (std::isfinite(h_mm) && h_mm > 0.0) font_h = std::max(200.0, h_mm * 1000.0);
                if (std::isfinite(w_mm) && w_mm > 0.0) font_w = std::max(200.0, w_mm * 1000.0);
            }
            if (const auto* th = fn->find("thickness"); th && th->size() >= 2) {
                const double v = th->number_at(1) * 1000.0;
                if (std::isfinite(v) && v >= 0.0) stroke_th = v;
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

    std::size_t num_lines = 1;
    std::size_t cur_len = 0;
    std::size_t max_len = 0;
    for (std::size_t ci = 0; ci < text_val.size(); ++ci) {
        if (text_val[ci] == '\n') {
            max_len = std::max(max_len, cur_len);
            cur_len = 0;
            ++num_lines;
        } else if (text_val[ci] == '\\' && ci + 1 < text_val.size() && text_val[ci + 1] == 'n') {
            max_len = std::max(max_len, cur_len);
            cur_len = 0;
            ++num_lines;
            ++ci;
        } else if (text_val[ci] != '\r') {
            ++cur_len;
        }
    }
    max_len = std::max(max_len, cur_len);

    // Enclose KiCad 10 stroke glyphs (including wide chars and descenders) safely.
    const double total_w = static_cast<double>(std::max<std::size_t>(1, max_len)) * font_w * 1.02 + stroke_th;
    const double total_h = font_h * 1.25 + static_cast<double>(num_lines - 1) * (1.5 * font_h) + stroke_th;

    double x0 = -0.5 * total_w;
    double x1 = 0.5 * total_w;
    if (j_left && !j_right) {
        x0 = -0.5 * stroke_th;
        x1 = total_w - 0.5 * stroke_th;
    } else if (j_right && !j_left) {
        x0 = -total_w + 0.5 * stroke_th;
        x1 = 0.5 * stroke_th;
    }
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

    m.font_h_um = font_h;
    m.font_w_um = font_w;
    m.stroke_um = stroke_th;
    m.total_w_um = total_w;
    m.total_h_um = total_h;
    m.x0 = x0;
    m.x1 = x1;
    m.y0 = y0;
    m.y1 = y1;
    m.local_center = {0.5 * (x0 + x1), 0.5 * (y0 + y1)};
    return m;
}

Shape make_text_shape(const TextMetrics& m, Vec2 anchor_world, double text_rot_deg) {
    std::vector<Vec2> corners = {
        anchor_world + kicad_rotate_vec({m.x0, m.y0}, text_rot_deg),
        anchor_world + kicad_rotate_vec({m.x1, m.y0}, text_rot_deg),
        anchor_world + kicad_rotate_vec({m.x1, m.y1}, text_rot_deg),
        anchor_world + kicad_rotate_vec({m.x0, m.y1}, text_rot_deg),
    };
    return Shape::polygon(std::move(corners));
}

double parse_stroke_width_um(const KiCadSExpr& node, double default_um = 120.0) {
    if (const auto* st = node.find("stroke")) {
        if (const auto* wn = st->find("width"); wn && wn->size() >= 2) {
            const double v = wn->number_at(1) * 1000.0;
            if (std::isfinite(v) && v >= 0.0) return v;
        }
    }
    if (const auto* wn = node.find("width"); wn && wn->size() >= 2) {
        const double v = wn->number_at(1) * 1000.0;
        if (std::isfinite(v) && v >= 0.0) return v;
    }
    return default_um;
}

bool parse_is_filled(const KiCadSExpr& node, bool default_filled) {
    if (const auto* fn = node.find("fill"); fn && fn->size() >= 2) {
        const std::string& v = fn->atom_at(1);
        if (v == "solid" || v == "yes" || v == "true") return true;
        if (v == "none" || v == "no" || v == "false") return false;
    }
    return default_filled;
}

Vec2 parse_xy_mm(const KiCadSExpr* node) {
    if (!node || node->size() < 3) return {0.0, 0.0};
    return {node->number_at(1) * 1000.0, node->number_at(2) * 1000.0};
}

struct ObstacleItem {
    Shape shape;
    Box bbox;
    double clearance_um = 0.0;
};

void append_obstacle(std::vector<ObstacleItem>& list, Shape sh, double clearance_um) {
    Box bb = sh.bbox();
    if (bb.empty()) return;
    list.push_back({std::move(sh), bb, clearance_um});
}

void append_arc_obstacles(Vec2 s, Vec2 m, Vec2 e, double cap_r, double clr,
                          std::vector<ObstacleItem>& out) {
    const double d = 2.0 * (s.x * (m.y - e.y) + m.x * (e.y - s.y) + e.x * (s.y - m.y));
    if (std::abs(d) < 1e-6) {
        append_obstacle(out, Shape::capsule(s, m, cap_r), clr);
        append_obstacle(out, Shape::capsule(m, e, cap_r), clr);
        return;
    }
    const double s2 = s.x * s.x + s.y * s.y;
    const double m2 = m.x * m.x + m.y * m.y;
    const double e2 = e.x * e.x + e.y * e.y;
    const Vec2 center{
        (s2 * (m.y - e.y) + m2 * (e.y - s.y) + e2 * (s.y - m.y)) / d,
        (s2 * (e.x - m.x) + m2 * (s.x - e.x) + e2 * (m.x - s.x)) / d,
    };
    const double r = norm(s - center);
    if (!(r > 1e-3) || !std::isfinite(r)) {
        append_obstacle(out, Shape::capsule(s, e, cap_r), clr);
        return;
    }
    auto wrap = [](double a) {
        double v = std::fmod(a, 2.0 * kPi);
        if (v < 0.0) v += 2.0 * kPi;
        return v;
    };
    const double a0 = std::atan2(s.y - center.y, s.x - center.x);
    const double am = std::atan2(m.y - center.y, m.x - center.x);
    const double a1 = std::atan2(e.y - center.y, e.x - center.x);
    const double ccw_se = wrap(a1 - a0);
    const double ccw_sm = wrap(am - a0);
    const double sweep = (ccw_sm <= ccw_se + 1e-9) ? ccw_se : -(2.0 * kPi - ccw_se);
    const int steps = std::clamp(static_cast<int>(std::ceil(std::abs(sweep) / (kPi / 8.0))), 2, 24);
    Vec2 prev = s;
    for (int i = 1; i <= steps; ++i) {
        const double ang = a0 + sweep * (static_cast<double>(i) / static_cast<double>(steps));
        const Vec2 next = (i == steps) ? e : Vec2{center.x + r * std::cos(ang), center.y + r * std::sin(ang)};
        append_obstacle(out, Shape::capsule(prev, next, cap_r), clr);
        prev = next;
    }
}

void append_circle_outline_obstacles(Vec2 c, double rad, double cap_r, double clr,
                                     std::vector<ObstacleItem>& out) {
    if (rad <= 1e-3) {
        append_obstacle(out, Shape::circle(c, cap_r), clr);
        return;
    }
    constexpr int kSteps = 16;
    Vec2 prev{c.x + rad, c.y};
    for (int i = 1; i <= kSteps; ++i) {
        const double ang = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kSteps);
        const Vec2 next{c.x + rad * std::cos(ang), c.y + rad * std::sin(ang)};
        append_obstacle(out, Shape::capsule(prev, next, cap_r), clr);
        prev = next;
    }
}

void collect_graphic_obstacles(const KiCadSExpr& node, bool in_fp, Vec2 fp_pos, double fp_rot,
                               double clr_um, std::vector<ObstacleItem>& out, Box* track_bbox = nullptr) {
    const std::string& h = node.head();
    auto to_world = [&](Vec2 p) -> Vec2 {
        return in_fp ? (fp_pos + kicad_rotate_vec(p, fp_rot)) : p;
    };
    const std::size_t before = out.size();

    if (h == "gr_line" || h == "fp_line") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (st && en) {
            const double r = 0.5 * parse_stroke_width_um(node);
            append_obstacle(out, Shape::capsule(to_world(parse_xy_mm(st)), to_world(parse_xy_mm(en)), r), clr_um);
        }
    } else if (h == "gr_rect" || h == "fp_rect") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (st && en) {
            const Vec2 a = parse_xy_mm(st);
            const Vec2 b = parse_xy_mm(en);
            std::vector<Vec2> corners = {
                to_world({a.x, a.y}),
                to_world({b.x, a.y}),
                to_world({b.x, b.y}),
                to_world({a.x, b.y}),
            };
            const bool filled = parse_is_filled(node, false);
            const double r = 0.5 * parse_stroke_width_um(node, filled ? 0.0 : 120.0);
            if (filled) append_obstacle(out, Shape::polygon(corners), clr_um);
            if (!filled || r > 0.0) {
                for (std::size_t i = 0; i < 4; ++i) {
                    append_obstacle(out, Shape::capsule(corners[i], corners[(i + 1) % 4], r), clr_um);
                }
            }
        }
    } else if (h == "gr_poly" || h == "fp_poly") {
        if (const auto* pts_node = node.find("pts")) {
            std::vector<Vec2> pts;
            for (const auto* xy : pts_node->find_all("xy")) {
                pts.push_back(to_world(parse_xy_mm(xy)));
            }
            if (pts.size() >= 3) {
                const bool filled = parse_is_filled(node, true);
                const double r = 0.5 * parse_stroke_width_um(node, filled ? 0.0 : 120.0);
                if (filled) append_obstacle(out, Shape::polygon(pts), clr_um);
                if (!filled || r > 0.0) {
                    for (std::size_t i = 0; i < pts.size(); ++i) {
                        append_obstacle(out, Shape::capsule(pts[i], pts[(i + 1) % pts.size()], r), clr_um);
                    }
                }
            }
        }
    } else if (h == "gr_circle" || h == "fp_circle") {
        const auto* cen = node.find("center");
        const auto* en = node.find("end");
        if (cen && en) {
            const Vec2 cw = to_world(parse_xy_mm(cen));
            const Vec2 ew = to_world(parse_xy_mm(en));
            const double rad = norm(ew - cw);
            const bool filled = parse_is_filled(node, false);
            const double r = 0.5 * parse_stroke_width_um(node, filled ? 0.0 : 120.0);
            if (filled) {
                append_obstacle(out, Shape::circle(cw, rad + r), clr_um);
            } else {
                append_circle_outline_obstacles(cw, rad, r, clr_um, out);
            }
        }
    } else if (h == "gr_arc" || h == "fp_arc") {
        const auto* st = node.find("start");
        const auto* md = node.find("mid");
        const auto* en = node.find("end");
        if (st && en) {
            const double r = 0.5 * parse_stroke_width_um(node);
            if (md) {
                append_arc_obstacles(to_world(parse_xy_mm(st)), to_world(parse_xy_mm(md)),
                                     to_world(parse_xy_mm(en)), r, clr_um, out);
            } else {
                append_obstacle(out, Shape::capsule(to_world(parse_xy_mm(st)), to_world(parse_xy_mm(en)), r), clr_um);
            }
        }
    }
    if (track_bbox) {
        for (std::size_t k = before; k < out.size(); ++k) {
            track_bbox->add(out[k].bbox);
        }
    }
}

bool boxes_within(const Box& a, const Box& b, double margin) {
    return !(a.x1 + margin < b.x0 || b.x1 + margin < a.x0 ||
             a.y1 + margin < b.y0 || b.y1 + margin < a.y0);
}

bool hits_any_obstacle(const Shape& cand, const Box& cand_bb,
                       const std::vector<ObstacleItem>& items) {
    for (const auto& item : items) {
        if (!boxes_within(cand_bb, item.bbox, item.clearance_um + 1.0)) continue;
        if (dist_shape_shape(cand, item.shape) < item.clearance_um - kEpsUm) {
            return true;
        }
    }
    return false;
}

bool point_inside_box_strict(Vec2 p, const Box& b) {
    return !b.empty() &&
           p.x >= b.x0 + kEpsUm && p.x <= b.x1 - kEpsUm &&
           p.y >= b.y0 + kEpsUm && p.y <= b.y1 - kEpsUm;
}

double box_gap_um(const Box& a, const Box& b) {
    const double dx = std::max(0.0, std::max(a.x0 - b.x1, b.x0 - a.x1));
    const double dy = std::max(0.0, std::max(a.y0 - b.y1, b.y0 - a.y1));
    return std::hypot(dx, dy);
}

struct BoardEdgeConstraints {
    const PlacementBoard* pboard = nullptr;
    double min_edge_dist_um = 250.0;

    bool ok(const Shape& cand, const Box& cand_bb) const {
        if (!pboard || !pboard->has_outline()) return true;
        // Every corner and the center of the text polygon must lie inside the board outline.
        Vec2 center{0.0, 0.0};
        for (const Vec2& pt : cand.pts) {
            if (!pboard->inside_outline(pt)) return false;
            center = center + pt;
        }
        if (!cand.pts.empty()) {
            center = center * (1.0 / static_cast<double>(cand.pts.size()));
            if (!pboard->inside_outline(center)) return false;
        }
        // Check distance to outer outline edges.
        for (const auto& poly : pboard->outlines) {
            if (poly.size() < 3) continue;
            for (std::size_t i = 0; i < poly.size(); ++i) {
                const Vec2 a = poly[i];
                const Vec2 b = poly[(i + 1) % poly.size()];
                Box seg_bb;
                seg_bb.add(a);
                seg_bb.add(b);
                if (!boxes_within(cand_bb, seg_bb, min_edge_dist_um + 1.0)) continue;
                if (dist_shape_shape(cand, Shape::capsule(a, b, 0.0)) < min_edge_dist_um - kEpsUm) {
                    return false;
                }
            }
        }
        // Check distance to interior cutouts.
        for (const auto& cut : pboard->cutouts) {
            if (!boxes_within(cand_bb, cut.bbox(), min_edge_dist_um + 1.0)) continue;
            if (dist_shape_shape(cand, cut) < min_edge_dist_um - kEpsUm) {
                return false;
            }
        }
        return true;
    }
};

struct BytePatch {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string replacement;
};

struct RefNodeInfo {
    const KiCadSExpr* text_node = nullptr;
    const KiCadSExpr* at_node = nullptr;
    std::string text_value;
    std::string layer;       // normalized ("F.SilkS", "B.SilkS", or other)
    bool locked = false;
    bool hidden = false;
    ParsedAt parsed_at;
    TextMetrics metrics;
    Vec2 world_anchor;
    Vec2 world_center;
    Shape world_shape;
    Box world_bbox;
};

// Locate the Reference property (KiCad 8+) or fp_text reference (KiCad 6-7) of a footprint.
bool extract_reference_node(const KiCadSExpr& fp_node, std::string_view raw_text,
                            Vec2 fp_pos, double fp_rot, RefNodeInfo& out) {
    const KiCadSExpr* chosen = nullptr;
    for (std::size_t ci = 1; ci < fp_node.size(); ++ci) {
        const KiCadSExpr& ch = fp_node.items[ci];
        if (!ch.is_list || ch.size() < 3) continue;
        const std::string& h = ch.head();
        if (h == "property" && ch.atom_at(1) == "Reference") {
            chosen = &ch;
            break;
        }
        if (h == "fp_text" && ch.atom_at(1) == "reference" && !chosen) {
            chosen = &ch;
        }
    }
    if (!chosen) return false;

    const auto* at = chosen->find("at");
    if (!at) return false;
    ParsedAt pat;
    if (!parse_at_node(*at, raw_text, pat)) return false;

    out.text_node = chosen;
    out.at_node = at;
    out.text_value = chosen->atom_at(2);
    if (const auto* ln = chosen->find("layer"); ln && ln->size() >= 2) {
        out.layer = normalize_silk_layer(ln->atom_at(1));
    }
    out.locked = sexpr_is_locked(*chosen);
    out.hidden = sexpr_is_hidden(*chosen);
    out.parsed_at = std::move(pat);
    out.metrics = compute_text_metrics(*chosen, out.text_value);
    out.world_anchor = fp_pos + kicad_rotate_vec({out.parsed_at.x_um, out.parsed_at.y_um}, fp_rot);
    out.world_center = out.world_anchor + kicad_rotate_vec(out.metrics.local_center, out.parsed_at.angle_deg);
    out.world_shape = make_text_shape(out.metrics, out.world_anchor, out.parsed_at.angle_deg);
    out.world_bbox = out.world_shape.bbox();
    return true;
}

// Compute a footprint's F.Fab / B.Fab body bounding box in world coordinates.
Box extract_fp_fab_bbox(const KiCadSExpr& fp_node, Vec2 fp_pos, double fp_rot, std::string_view fab_layer) {
    Box bb;
    auto add_local = [&](double lx_mm, double ly_mm) {
        bb.add(fp_pos + kicad_rotate_vec({lx_mm * 1000.0, ly_mm * 1000.0}, fp_rot));
    };
    for (std::size_t ci = 1; ci < fp_node.size(); ++ci) {
        const KiCadSExpr& ch = fp_node.items[ci];
        if (!ch.is_list) continue;
        const std::string& h = ch.head();
        if (h != "fp_line" && h != "fp_rect" && h != "fp_poly" && h != "fp_circle" && h != "fp_arc") continue;
        const auto* ln = ch.find("layer");
        if (!ln || ln->size() < 2 || ln->atom_at(1) != fab_layer) continue;
        if (h == "fp_line" || h == "fp_rect" || h == "fp_arc") {
            const auto* sn = ch.find("start");
            const auto* en = ch.find("end");
            if (sn && en && sn->size() >= 3 && en->size() >= 3) {
                const double x0 = sn->number_at(1), y0 = sn->number_at(2);
                const double x1 = en->number_at(1), y1 = en->number_at(2);
                add_local(x0, y0);
                add_local(x1, y1);
                if (h == "fp_rect") {
                    add_local(x0, y1);
                    add_local(x1, y0);
                }
            }
            if (h == "fp_arc") {
                if (const auto* mn = ch.find("mid"); mn && mn->size() >= 3) {
                    add_local(mn->number_at(1), mn->number_at(2));
                }
            }
        } else if (h == "fp_circle") {
            const auto* cn = ch.find("center");
            const auto* en = ch.find("end");
            if (cn && en && cn->size() >= 3 && en->size() >= 3) {
                const Vec2 c{cn->number_at(1) * 1000.0, cn->number_at(2) * 1000.0};
                const Vec2 e{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
                const double r = norm(e - c);
                const Vec2 wc = fp_pos + kicad_rotate_vec(c, fp_rot);
                bb.add(Box{wc.x - r, wc.y - r, wc.x + r, wc.y + r});
            }
        } else if (h == "fp_poly") {
            if (const auto* pts = ch.find("pts")) {
                for (const auto* xy : pts->find_all("xy")) {
                    if (xy->size() >= 3) add_local(xy->number_at(1), xy->number_at(2));
                }
            }
        }
    }
    return bb;
}

Shape make_pad_drill_shape(const KiCadPad& pad, const KiCadSExpr* pad_node) {
    if (!(pad.drill_um > 0.0)) return {};
    if (pad_node) {
        if (const auto* dr = pad_node->find("drill")) {
            bool is_oval = false;
            double dx_mm = 0.0, dy_mm = 0.0;
            int nums = 0;
            for (std::size_t i = 1; i < dr->size(); ++i) {
                if (dr->items[i].is_list) continue;
                if (dr->items[i].atom == "oval") {
                    is_oval = true;
                    continue;
                }
                double v = 0.0;
                if (parse_number(dr->items[i].atom, v)) {
                    if (nums == 0) dx_mm = v;
                    else if (nums == 1) dy_mm = v;
                    ++nums;
                }
            }
            if (is_oval && nums >= 2 && dx_mm > 0.0 && dy_mm > 0.0) {
                const double rx = dx_mm * 500.0;
                const double ry = dy_mm * 500.0;
                if (std::abs(rx - ry) > 1.0) {
                    const double r = std::min(rx, ry);
                    const double half_span = std::max(rx, ry) - r;
                    const Vec2 axis = (rx >= ry) ? Vec2{half_span, 0.0} : Vec2{0.0, half_span};
                    const Vec2 delta = kicad_rotate_vec(axis, pad.rotation_deg);
                    return Shape::capsule(pad.position_um - delta, pad.position_um + delta, r);
                }
            }
        }
    }
    return Shape::circle(pad.position_um, 0.5 * pad.drill_um);
}

struct SideObstacles {
    std::vector<ObstacleItem> hard;       // pads, mask openings, holes, static silk graphics, static silk text
    std::vector<ObstacleItem> bodies;     // F.Fab/B.Fab (or courtyard fallback) boxes
    std::vector<ObstacleItem> courtyards; // F.CrtYd/B.CrtYd (or body fallback) shapes
    std::vector<Box> body_bboxes;
    std::vector<Box> courtyard_bboxes;
    std::vector<ObstacleItem> placed_text;
};

bool is_center_hidden_under_part(Vec2 p, const SideObstacles& obs) {
    for (const auto& b : obs.body_bboxes) {
        if (point_inside_box_strict(p, b)) return true;
    }
    for (const auto& c : obs.courtyard_bboxes) {
        if (point_inside_box_strict(p, c)) return true;
    }
    return false;
}

}  // namespace

std::string DesignatorPlacementReport::to_json() const {
    std::string out = "{\"enabled\":";
    out += enabled ? "true" : "false";
    out += ",\"total_moved_parts\":" + std::to_string(total_moved_parts);
    out += ",\"placed_count\":" + std::to_string(placed_count);
    out += ",\"kept_count\":" + std::to_string(kept_count);
    out += ",\"unplaced_count\":" + std::to_string(unplaced_count);
    out += ",\"locked_count\":" + std::to_string(locked_count);
    out += ",\"hidden_count\":" + std::to_string(hidden_count);
    out += ",\"skipped_non_silk_count\":" + std::to_string(skipped_non_silk_count);
    out += ",\"hidden_under_body_before\":" + std::to_string(hidden_under_body_before);
    out += ",\"hidden_under_body_after\":" + std::to_string(hidden_under_body_after);

    auto append_entry = [&](const DesignatorPlacementEntry& e) {
        out += "{\"ref\":" + escape_json(e.ref);
        out += ",\"uuid\":" + escape_json(e.uuid);
        out += ",\"layer\":" + escape_json(e.layer);
        out += ",\"status\":" + escape_json(e.status);
        out += ",\"old_pos_mm\":[" + format_mm_classic(e.old_pos_um.x) + "," +
               format_mm_classic(e.old_pos_um.y) + "]";
        out += ",\"old_angle_deg\":" + format_angle_classic(e.old_angle_deg);
        out += ",\"new_pos_mm\":[" + format_mm_classic(e.new_pos_um.x) + "," +
               format_mm_classic(e.new_pos_um.y) + "]";
        out += ",\"new_angle_deg\":" + format_angle_classic(e.new_angle_deg);
        out += ",\"candidate_index\":" + std::to_string(e.candidate_index);
        out += ",\"reason\":" + escape_json(e.reason) + "}";
    };

    out += ",\"unplaced\":[";
    for (std::size_t i = 0; i < unplaced.size(); ++i) {
        if (i > 0) out.push_back(',');
        append_entry(unplaced[i]);
    }
    out += "],\"dense_groups\":[";
    for (std::size_t i = 0; i < dense_groups.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& g = dense_groups[i];
        out += "{\"layer\":" + escape_json(g.layer) + ",\"refs\":[";
        for (std::size_t r = 0; r < g.refs.size(); ++r) {
            if (r > 0) out.push_back(',');
            out += escape_json(g.refs[r]);
        }
        out += "],\"bbox_mm\":[" + format_mm_classic(g.bbox_um.x0) + "," +
               format_mm_classic(g.bbox_um.y0) + "," + format_mm_classic(g.bbox_um.x1) + "," +
               format_mm_classic(g.bbox_um.y1) + "]";
        out += ",\"suggestion\":" + escape_json(g.suggestion) + "}";
    }
    out += "],\"entries\":[";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) out.push_back(',');
        append_entry(entries[i]);
    }
    out += "]}";
    return out;
}

DesignatorPlacementResult place_reference_designators(
    std::string_view pcb_text,
    const std::vector<PlacementMove>& moved_parts,
    const DesignatorPlacementOptions& options) {
    DesignatorPlacementResult result;
    result.report.enabled = options.enabled;

    if (!options.enabled || moved_parts.empty()) {
        result.ok = true;
        result.pcb_text.assign(pcb_text.data(), pcb_text.size());
        return result;
    }

    KiCadPcb pcb;
    try {
        pcb = read_kicad_pcb(pcb_text, UnknownBoardToken::Preserve);
    } catch (const std::exception& ex) {
        result.ok = false;
        result.errors.push_back(std::string("failed to parse .kicad_pcb: ") + ex.what());
        return result;
    }

    const PlacementBoard pboard = extract_placement_board(pcb);

    // Match moved_parts to footprint indices deterministically.
    std::map<std::string, std::size_t> fp_by_uuid;
    std::map<std::string, std::vector<std::size_t>> fp_by_ref;
    for (std::size_t i = 0; i < pcb.footprints.size(); ++i) {
        const auto& fp = pcb.footprints[i];
        if (!fp.uuid.empty()) fp_by_uuid[fp.uuid] = i;
        if (!fp.reference.empty()) fp_by_ref[fp.reference].push_back(i);
    }

    std::set<std::size_t> moved_fp_indices;
    for (const auto& m : moved_parts) {
        if (!m.uuid.empty()) {
            if (auto it = fp_by_uuid.find(m.uuid); it != fp_by_uuid.end()) {
                moved_fp_indices.insert(it->second);
                continue;
            }
        }
        if (!m.ref.empty()) {
            if (auto it = fp_by_ref.find(m.ref); it != fp_by_ref.end() && it->second.size() == 1) {
                moved_fp_indices.insert(it->second[0]);
            }
        }
    }

    if (moved_fp_indices.empty()) {
        result.ok = true;
        result.pcb_text.assign(pcb_text.data(), pcb_text.size());
        return result;
    }

    // Read board default solder-mask expansion.
    double board_mask_margin_um = 0.0;
    if (pcb.root.is_list) {
        if (const auto* setup = pcb.root.find("setup")) {
            if (const auto* pmc = setup->find("pad_to_mask_clearance"); pmc && pmc->size() >= 2) {
                const double v = pmc->number_at(1) * 1000.0;
                if (std::isfinite(v)) board_mask_margin_um = v;
            }
        }
    }

    SideObstacles front_obs;
    SideObstacles back_obs;
    auto obs_for = [&](std::string_view silk_layer) -> SideObstacles& {
        return (silk_layer == "B.SilkS") ? back_obs : front_obs;
    };

    // Track unmoved vertical text angles on each side so placed vertical designators stay within 2 directions.
    bool front_unmoved_has_90 = false;
    bool front_unmoved_has_270 = false;
    bool back_unmoved_has_90 = false;
    bool back_unmoved_has_270 = false;
    auto record_unmoved_angle = [&](std::string_view lay, double angle_deg) {
        const int deg = static_cast<int>(std::llround(normalize_angle_deg(angle_deg))) % 360;
        if (lay == "F.SilkS") {
            if (deg == 90) front_unmoved_has_90 = true;
            else if (deg == 270) front_unmoved_has_270 = true;
        } else if (lay == "B.SilkS") {
            if (deg == 90) back_unmoved_has_90 = true;
            else if (deg == 270) back_unmoved_has_270 = true;
        }
    };

    // Pre-extract Reference node info and per-footprint envelopes.
    std::vector<std::optional<RefNodeInfo>> fp_ref_info(pcb.footprints.size());
    std::vector<Box> fp_env_bbox(pcb.footprints.size());
    std::vector<bool> fp_will_attempt_move(pcb.footprints.size(), false);

    // Match PlacementBoard parts by top_level_index so skipped footprints never misalign indices.
    std::map<std::size_t, const PlacementPart*> ppart_by_tli;
    for (const auto& pp : pboard.parts) {
        ppart_by_tli[pp.top_level_index] = &pp;
    }

    // 1. Collect per-footprint pads, holes, bodies, courtyards, silk graphics, and static text.
    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const auto& fp = pcb.footprints[fi];
        const bool is_back = (fp.layer == "B.Cu");
        const std::string silk_layer = is_back ? "B.SilkS" : "F.SilkS";
        const std::string fab_layer = is_back ? "B.Fab" : "F.Fab";
        const KiCadSExpr* fp_node =
            (pcb.root.is_list && fp.top_level_index > 0 && fp.top_level_index < pcb.root.size())
                ? &pcb.root.items[fp.top_level_index]
                : nullptr;

        RefNodeInfo rinfo;
        const bool has_ref = fp_node && extract_reference_node(*fp_node, pcb.raw_text, fp.position_um,
                                                               fp.rotation_deg, rinfo);
        if (has_ref) {
            fp_ref_info[fi] = rinfo;
            const bool is_moved = moved_fp_indices.count(fi) > 0;
            const bool fp_locked = fp.locked || (fp_node && sexpr_is_locked(*fp_node));
            if (is_moved && !fp_locked && !rinfo.locked && !rinfo.hidden && is_silk_layer(rinfo.layer)) {
                fp_will_attempt_move[fi] = true;
            }
        }

        Box env_bb;
        double fp_mask_margin = board_mask_margin_um;
        std::vector<const KiCadSExpr*> pad_nodes;
        if (fp_node) {
            pad_nodes = fp_node->find_all("pad");
            if (const auto* sm = fp_node->find("solder_mask_margin"); sm && sm->size() >= 2) {
                const double v = sm->number_at(1) * 1000.0;
                if (std::isfinite(v)) fp_mask_margin = v;
            }
        }

        // Pads & drill holes.
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const auto& p = fp.pads[pi];
            const KiCadSExpr* pn = (pi < pad_nodes.size()) ? pad_nodes[pi] : nullptr;
            double pad_margin = fp_mask_margin;
            bool has_f_mask = false;
            bool has_b_mask = false;
            if (pn) {
                if (const auto* ln = pn->find("layers")) {
                    for (std::size_t li = 1; li < ln->size(); ++li) {
                        const std::string& tok = ln->atom_at(li);
                        if (tok == "F.Mask") has_f_mask = true;
                        else if (tok == "B.Mask") has_b_mask = true;
                        else if (tok == "*.Mask" || tok == "F&B.Mask") {
                            has_f_mask = true;
                            has_b_mask = true;
                        }
                    }
                }
                if (const auto* sm = pn->find("solder_mask_margin"); sm && sm->size() >= 2) {
                    const double v = sm->number_at(1) * 1000.0;
                    if (std::isfinite(v)) pad_margin = v;
                }
            }

            const bool on_f = p.on_layer("F.Cu") || has_f_mask;
            const bool on_b = p.on_layer("B.Cu") || has_b_mask;
            if (p.pad_type != "np_thru_hole" && (on_f || on_b)) {
                const Shape psh = p.copper_shape_world();
                const double clr = std::max(0.0, pad_margin) + options.pad_mask_clearance_um;
                if (on_f) append_obstacle(front_obs.hard, psh, clr);
                if (on_b) append_obstacle(back_obs.hard, psh, clr);
                if ((!is_back && on_f) || (is_back && on_b)) {
                    env_bb.add(psh.bbox());
                }
            }
            if (p.drill_um > 0.0) {
                const Shape hsh = make_pad_drill_shape(p, pn);
                if (!hsh.bbox().empty()) {
                    append_obstacle(front_obs.hard, hsh, options.hole_clearance_um);
                    append_obstacle(back_obs.hard, hsh, options.hole_clearance_um);
                    env_bb.add(hsh.bbox());
                }
            }
        }

        // Courtyards and bodies from PlacementBoard + F.Fab / B.Fab.
        auto& side_obs = obs_for(silk_layer);
        Box crtyd_bb;
        if (auto pit = ppart_by_tli.find(fp.top_level_index); pit != ppart_by_tli.end()) {
            const auto& pp = *pit->second;
            const auto& cy = pp.active_courtyard();
            if (!cy.empty()) {
                crtyd_bb = cy.bbox_um;
                side_obs.courtyard_bboxes.push_back(cy.bbox_um);
                env_bb.add(cy.bbox_um);
                for (const auto& sh : cy.shapes_world) {
                    append_obstacle(side_obs.courtyards, sh, options.body_clearance_um);
                }
            }
        }
        Box fab_bb = fp_node ? extract_fp_fab_bbox(*fp_node, fp.position_um, fp.rotation_deg, fab_layer) : Box{};
        const Box body_bb = !fab_bb.empty() ? fab_bb : crtyd_bb;
        if (!body_bb.empty()) {
            side_obs.body_bboxes.push_back(body_bb);
            env_bb.add(body_bb);
            append_obstacle(side_obs.bodies,
                            Shape::rect(body_bb.x0, body_bb.y0, body_bb.x1, body_bb.y1),
                            options.body_clearance_um);
            if (crtyd_bb.empty()) {
                side_obs.courtyard_bboxes.push_back(body_bb);
                append_obstacle(side_obs.courtyards,
                                Shape::rect(body_bb.x0, body_bb.y0, body_bb.x1, body_bb.y1),
                                options.body_clearance_um);
            }
        }

        // Footprint-level graphics and non-movable text on silkscreen / solder mask.
        if (fp_node) {
            for (std::size_t ci = 1; ci < fp_node->size(); ++ci) {
                const KiCadSExpr& ch = fp_node->items[ci];
                if (!ch.is_list) continue;
                const std::string& h = ch.head();
                const auto* ln = ch.find("layer");
                if (!ln || ln->size() < 2) continue;
                const std::string lay = normalize_silk_layer(ln->atom_at(1));

                if (h == "fp_line" || h == "fp_rect" || h == "fp_poly" || h == "fp_circle" || h == "fp_arc") {
                    if (is_silk_layer(lay)) {
                        Box* track = (lay == silk_layer) ? &env_bb : nullptr;
                        collect_graphic_obstacles(ch, true, fp.position_um, fp.rotation_deg,
                                                  options.silk_clearance_um, obs_for(lay).hard, track);
                    } else if (is_mask_layer(lay)) {
                        auto& target = (lay == "B.Mask") ? back_obs.hard : front_obs.hard;
                        collect_graphic_obstacles(ch, true, fp.position_um, fp.rotation_deg,
                                                  options.pad_mask_clearance_um, target, nullptr);
                    }
                } else if (h == "property" || h == "fp_text") {
                    if (!is_silk_layer(lay) || sexpr_is_hidden(ch)) continue;
                    // Skip the Reference node if we are going to place it.
                    if (fp_will_attempt_move[fi] && fp_ref_info[fi] && fp_ref_info[fi]->text_node == &ch) {
                        continue;
                    }
                    const auto* at = ch.find("at");
                    ParsedAt pat;
                    if (!at || !parse_at_node(*at, pcb.raw_text, pat)) continue;
                    const std::string tval = (ch.size() >= 3) ? ch.atom_at(2) : std::string();
                    if (tval.empty()) continue;
                    const TextMetrics tm = compute_text_metrics(ch, tval);
                    const Vec2 anchor_w = fp.position_um + kicad_rotate_vec({pat.x_um, pat.y_um}, fp.rotation_deg);
                    append_obstacle(obs_for(lay).hard, make_text_shape(tm, anchor_w, pat.angle_deg),
                                    options.silk_clearance_um);
                    record_unmoved_angle(lay, pat.angle_deg);
                }
            }
        }

        if (env_bb.empty()) {
            env_bb = Box{fp.position_um.x - 500.0, fp.position_um.y - 500.0,
                         fp.position_um.x + 500.0, fp.position_um.y + 500.0};
        }
        fp_env_bbox[fi] = env_bb;
    }

    // 2. Collect board-level graphics, text, and vias (holes + untented mask openings).
    if (pcb.root.is_list) {
        for (std::size_t i = 1; i < pcb.root.size(); ++i) {
            const KiCadSExpr& item = pcb.root.items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if (h == "gr_line" || h == "gr_rect" || h == "gr_poly" || h == "gr_circle" || h == "gr_arc") {
                const auto* ln = item.find("layer");
                if (!ln || ln->size() < 2) continue;
                const std::string lay = normalize_silk_layer(ln->atom_at(1));
                if (is_silk_layer(lay)) {
                    collect_graphic_obstacles(item, false, {0.0, 0.0}, 0.0,
                                              options.silk_clearance_um, obs_for(lay).hard);
                } else if (is_mask_layer(lay)) {
                    auto& target = (lay == "B.Mask") ? back_obs.hard : front_obs.hard;
                    collect_graphic_obstacles(item, false, {0.0, 0.0}, 0.0,
                                              options.pad_mask_clearance_um, target);
                }
            } else if (h == "gr_text") {
                if (sexpr_is_hidden(item)) continue;
                const auto* ln = item.find("layer");
                if (!ln || ln->size() < 2) continue;
                const std::string lay = normalize_silk_layer(ln->atom_at(1));
                if (!is_silk_layer(lay)) continue;
                const auto* at = item.find("at");
                ParsedAt pat;
                if (!at || !parse_at_node(*at, pcb.raw_text, pat)) continue;
                const std::string tval = (item.size() >= 2) ? item.atom_at(1) : std::string();
                if (tval.empty()) continue;
                const TextMetrics tm = compute_text_metrics(item, tval);
                append_obstacle(obs_for(lay).hard,
                                make_text_shape(tm, {pat.x_um, pat.y_um}, pat.angle_deg),
                                options.silk_clearance_um);
                record_unmoved_angle(lay, pat.angle_deg);
            }
        }
    }

    for (const auto& v : pcb.vias) {
        const bool on_f = v.spans_layer("F.Cu");
        const bool on_b = v.spans_layer("B.Cu");
        if (v.drill_um > 0.0) {
            const Shape drill_sh = Shape::circle(v.position_um, 0.5 * v.drill_um);
            if (on_f) append_obstacle(front_obs.hard, drill_sh, options.hole_clearance_um);
            if (on_b) append_obstacle(back_obs.hard, drill_sh, options.hole_clearance_um);
        }
        bool tent_f = false;
        bool tent_b = false;
        double via_margin = board_mask_margin_um;
        if (pcb.root.is_list && v.top_level_index > 0 && v.top_level_index < pcb.root.size()) {
            const KiCadSExpr& vn = pcb.root.items[v.top_level_index];
            if (const auto* tn = vn.find("tenting")) {
                for (std::size_t ti = 1; ti < tn->size(); ++ti) {
                    const auto& face = tn->items[ti];
                    if (face.is_list) {
                        if (face.size() >= 2 && face.atom_at(1) == "yes") {
                            if (face.head() == "front") tent_f = true;
                            if (face.head() == "back") tent_b = true;
                        }
                        continue;
                    }
                    const std::string& tok = tn->atom_at(ti);
                    if (tok == "front" || tok == "yes") tent_f = true;
                    if (tok == "back" || tok == "yes") tent_b = true;
                }
            }
            if (const auto* sm = vn.find("solder_mask_margin"); sm && sm->size() >= 2) {
                const double val = sm->number_at(1) * 1000.0;
                if (std::isfinite(val)) via_margin = val;
            }
        }
        if (on_f && !tent_f && v.size_um > 0.0) {
            append_obstacle(front_obs.hard, Shape::circle(v.position_um, 0.5 * v.size_um),
                            std::max(0.0, via_margin) + options.pad_mask_clearance_um);
        }
        if (on_b && !tent_b && v.size_um > 0.0) {
            append_obstacle(back_obs.hard, Shape::circle(v.position_um, 0.5 * v.size_um),
                            std::max(0.0, via_margin) + options.pad_mask_clearance_um);
        }
    }

    // Count hidden visible silkscreen designators across the whole board before placement.
    auto count_hidden_all = [&](const std::map<std::size_t, Vec2>& overrides) -> int {
        int count = 0;
        for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
            if (!fp_ref_info[fi]) continue;
            const auto& ri = *fp_ref_info[fi];
            if (ri.hidden || !is_silk_layer(ri.layer)) continue;
            Vec2 pos = ri.world_center;
            if (auto it = overrides.find(fi); it != overrides.end()) pos = it->second;
            if (is_center_hidden_under_part(pos, obs_for(ri.layer))) ++count;
        }
        return count;
    };
    result.report.hidden_under_body_before = count_hidden_all({});

    const BoardEdgeConstraints edge_check{&pboard,
                                          options.edge_clearance_um + 0.5 * pboard.edge_line_width_um};

    // Determine deterministic reading directions per side.
    const double front_vert_deg = (front_unmoved_has_270 && !front_unmoved_has_90) ? 270.0 : 90.0;
    const double back_vert_deg = (back_unmoved_has_90 && !back_unmoved_has_270) ? 90.0 : 270.0;
    auto allowed_angles_for = [&](std::string_view silk_layer) -> std::vector<double> {
        if (!options.allow_vertical) return {0.0};
        if (silk_layer == "B.SilkS") return {0.0, back_vert_deg};
        return {0.0, front_vert_deg};
    };

    // Order moved footprints deterministically: by (side, quantized envelope area asc, ref, uuid)
    // so small dense passives get tight adjacent slots before large ICs with wide perimeters.
    std::vector<std::size_t> ordered_moved(moved_fp_indices.begin(), moved_fp_indices.end());
    std::sort(ordered_moved.begin(), ordered_moved.end(), [&](std::size_t a, std::size_t b) {
        const auto& fa = pcb.footprints[a];
        const auto& fb = pcb.footprints[b];
        const int sa = (fa.layer == "B.Cu") ? 1 : 0;
        const int sb = (fb.layer == "B.Cu") ? 1 : 0;
        if (sa != sb) return sa < sb;
        const Box& ba = fp_env_bbox[a];
        const Box& bb = fp_env_bbox[b];
        const std::int64_t area_a = std::llround((ba.x1 - ba.x0) * (ba.y1 - ba.y0) / 1000.0);
        const std::int64_t area_b = std::llround((bb.x1 - bb.x0) * (bb.y1 - bb.y0) / 1000.0);
        if (area_a != area_b) return area_a < area_b;
        if (fa.reference != fb.reference) return fa.reference < fb.reference;
        return fa.uuid < fb.uuid;
    });

    result.report.total_moved_parts = static_cast<int>(ordered_moved.size());

    // Fixed candidate rings outside the footprint envelope (um).
    static constexpr std::array<double, 10> kRingGapsUm = {
        100.0, 250.0, 500.0, 850.0, 1250.0, 1750.0, 2400.0, 3200.0, 4200.0, 5400.0,
    };

    // Bounded fixed-point pass: if a later moved part stays unplaced and its kept fallback
    // position overlaps an earlier placed designator, freeze the unplaced fallback into
    // `side_obs.hard` and re-run so no placed designator overlaps any unplaced designator.
    std::set<std::size_t> frozen_unplaced;
    std::vector<BytePatch> patches;
    std::map<std::size_t, Vec2> new_centers;
    std::vector<std::size_t> unplaced_fp_indices;
    std::vector<DesignatorPlacementEntry> entries;

    for (int pass = 0; pass < 4; ++pass) {
        front_obs.placed_text.clear();
        back_obs.placed_text.clear();
        patches.clear();
        new_centers.clear();
        unplaced_fp_indices.clear();
        entries.clear();
        entries.reserve(ordered_moved.size());
        result.report.placed_count = 0;
        result.report.kept_count = 0;
        result.report.unplaced_count = 0;
        result.report.locked_count = 0;
        result.report.hidden_count = 0;
        result.report.skipped_non_silk_count = 0;
        result.report.unplaced.clear();

        std::vector<std::pair<std::string, Shape>> newly_unplaced_shapes;
        std::vector<std::size_t> newly_unplaced_fis;

        for (std::size_t fi : ordered_moved) {
            const auto& fp = pcb.footprints[fi];
            DesignatorPlacementEntry entry;
            entry.ref = fp.reference;
            entry.uuid = fp.uuid;

            if (!fp_ref_info[fi]) {
                entry.status = "not_silkscreen";
                entry.reason = "footprint has no Reference text";
                ++result.report.skipped_non_silk_count;
                entries.push_back(std::move(entry));
                continue;
            }

            const RefNodeInfo& ri = *fp_ref_info[fi];
            entry.layer = ri.layer;
            entry.old_pos_um = ri.world_anchor;
            entry.old_angle_deg = normalize_angle_deg(ri.parsed_at.angle_deg);
            entry.new_pos_um = entry.old_pos_um;
            entry.new_angle_deg = entry.old_angle_deg;

            const KiCadSExpr& fp_node = pcb.root.items[fp.top_level_index];
            if (fp.locked || sexpr_is_locked(fp_node) || ri.locked) {
                entry.status = "locked";
                entry.reason = "reference designator is locked";
                ++result.report.locked_count;
                entries.push_back(std::move(entry));
                continue;
            }
            if (ri.hidden) {
                entry.status = "hidden";
                entry.reason = "reference designator is hidden";
                ++result.report.hidden_count;
                entries.push_back(std::move(entry));
                continue;
            }
            if (!is_silk_layer(ri.layer)) {
                entry.status = "not_silkscreen";
                entry.reason = "reference designator is on " + ri.layer;
                ++result.report.skipped_non_silk_count;
                entries.push_back(std::move(entry));
                continue;
            }

            if (frozen_unplaced.count(fi) > 0) {
                entry.status = "unplaced";
                entry.reason =
                    "no free candidate position clear of pads, mask openings, bodies, holes, board edge and silkscreen; "
                    "left in place at original text size";
                ++result.report.unplaced_count;
                unplaced_fp_indices.push_back(fi);
                result.report.unplaced.push_back(entry);
                entries.push_back(std::move(entry));
                continue;
            }

            auto& side_obs = obs_for(ri.layer);
            const std::vector<double> angles = allowed_angles_for(ri.layer);
            const Box& env = fp_env_bbox[fi];
            const double cx = 0.5 * (env.x0 + env.x1);
            const double cy = 0.5 * (env.y0 + env.y1);

            struct Candidate {
                Vec2 target_center_w;
                double angle_deg = 0.0;
                bool is_current_pos = false;
            };
            std::vector<Candidate> candidates;
            candidates.reserve(2 + kRingGapsUm.size() * angles.size() * 16);

            // Candidate 0..1: current position at allowed reading angles (try current angle first if valid).
            const double cur_norm_ang = normalize_angle_deg(ri.parsed_at.angle_deg);
            for (double ang : angles) {
                if (angular_diff_deg(cur_norm_ang, ang) < 1.0) {
                    candidates.push_back({ri.world_center, ang, true});
                }
            }
            for (double ang : angles) {
                if (angular_diff_deg(cur_norm_ang, ang) >= 1.0) {
                    candidates.push_back({ri.world_center, ang, true});
                }
            }

            // Fixed candidate list around the footprint envelope.
            for (double gap : kRingGapsUm) {
                for (double ang : angles) {
                    const bool vertical = (angular_diff_deg(ang, 90.0) < 1.0 || angular_diff_deg(ang, 270.0) < 1.0);
                    const double tw = vertical ? ri.metrics.total_h_um : ri.metrics.total_w_um;
                    const double th = vertical ? ri.metrics.total_w_um : ri.metrics.total_h_um;
                    const double htw = 0.5 * tw;
                    const double hth = 0.5 * th;

                    const double top_y = env.y0 - gap - hth;
                    const double bot_y = env.y1 + gap + hth;
                    const double right_x = env.x1 + gap + htw;
                    const double left_x = env.x0 - gap - htw;

                    // 4 cardinal edge centers: top, bottom, right, left.
                    candidates.push_back({{cx, top_y}, ang, false});
                    candidates.push_back({{cx, bot_y}, ang, false});
                    candidates.push_back({{right_x, cy}, ang, false});
                    candidates.push_back({{left_x, cy}, ang, false});

                    // 8 edge-aligned offsets (shifted left/right along top/bottom, up/down along right/left).
                    const double shift_x = std::max(htw, 0.35 * (env.x1 - env.x0));
                    const double shift_y = std::max(hth, 0.35 * (env.y1 - env.y0));
                    candidates.push_back({{cx - shift_x, top_y}, ang, false});
                    candidates.push_back({{cx + shift_x, top_y}, ang, false});
                    candidates.push_back({{cx - shift_x, bot_y}, ang, false});
                    candidates.push_back({{cx + shift_x, bot_y}, ang, false});
                    candidates.push_back({{right_x, cy - shift_y}, ang, false});
                    candidates.push_back({{right_x, cy + shift_y}, ang, false});
                    candidates.push_back({{left_x, cy - shift_y}, ang, false});
                    candidates.push_back({{left_x, cy + shift_y}, ang, false});

                    // 4 diagonal corners (also serve 45-degree rotated parts cleanly).
                    candidates.push_back({{right_x, top_y}, ang, false});
                    candidates.push_back({{left_x, top_y}, ang, false});
                    candidates.push_back({{right_x, bot_y}, ang, false});
                    candidates.push_back({{left_x, bot_y}, ang, false});
                }
            }

            auto eval_candidate = [&](const Candidate& c, bool require_outside_courtyard,
                                      Vec2& out_anchor_w, Shape& out_shape, Box& out_bb) -> bool {
                out_anchor_w = c.target_center_w - kicad_rotate_vec(ri.metrics.local_center, c.angle_deg);
                out_shape = make_text_shape(ri.metrics, out_anchor_w, c.angle_deg);
                out_bb = out_shape.bbox();
                if (!edge_check.ok(out_shape, out_bb)) return false;
                if (hits_any_obstacle(out_shape, out_bb, side_obs.hard)) return false;
                if (hits_any_obstacle(out_shape, out_bb, side_obs.placed_text)) return false;
                if (hits_any_obstacle(out_shape, out_bb, side_obs.bodies)) return false;
                if (require_outside_courtyard) {
                    if (hits_any_obstacle(out_shape, out_bb, side_obs.courtyards)) return false;
                } else {
                    // Tier 2: body-free and center outside all courtyards.
                    for (const auto& cb : side_obs.courtyard_bboxes) {
                        if (point_inside_box_strict(c.target_center_w, cb)) return false;
                    }
                }
                return true;
            };

            int best_tier1 = -1;
            Vec2 best_tier1_anchor;
            Shape best_tier1_shape;

            int best_tier2 = -1;
            Vec2 best_tier2_anchor;
            Shape best_tier2_shape;

            for (std::size_t ci = 0; ci < candidates.size(); ++ci) {
                Vec2 anchor_w;
                Shape sh;
                Box bb;
                if (eval_candidate(candidates[ci], true, anchor_w, sh, bb)) {
                    best_tier1 = static_cast<int>(ci);
                    best_tier1_anchor = anchor_w;
                    best_tier1_shape = std::move(sh);
                    break;
                }
                if (best_tier2 < 0 && eval_candidate(candidates[ci], false, anchor_w, sh, bb)) {
                    best_tier2 = static_cast<int>(ci);
                    best_tier2_anchor = anchor_w;
                    best_tier2_shape = std::move(sh);
                }
            }

            const int chosen_idx = (best_tier1 >= 0) ? best_tier1 : best_tier2;
            if (chosen_idx >= 0) {
                const Candidate& win = candidates[static_cast<std::size_t>(chosen_idx)];
                const Vec2 win_anchor = (best_tier1 >= 0) ? best_tier1_anchor : best_tier2_anchor;
                Shape win_shape = (best_tier1 >= 0) ? std::move(best_tier1_shape) : std::move(best_tier2_shape);

                const Vec2 new_local = kicad_rotate_vec(win_anchor - fp.position_um, -fp.rotation_deg);
                const bool pos_changed = std::abs(new_local.x - ri.parsed_at.x_um) > kPoseTolUm ||
                                         std::abs(new_local.y - ri.parsed_at.y_um) > kPoseTolUm;
                const bool ang_changed = angular_diff_deg(win.angle_deg, ri.parsed_at.angle_deg) > kAngleTolDeg;

                if (pos_changed || ang_changed) {
                    patches.push_back({ri.at_node->byte_start, ri.at_node->byte_end,
                                       format_at_node(new_local.x, new_local.y, win.angle_deg,
                                                      ri.parsed_at.has_angle || ang_changed,
                                                      ri.parsed_at.trailing_raw)});
                }

                append_obstacle(side_obs.placed_text, std::move(win_shape), options.silk_clearance_um);
                new_centers[fi] = win.target_center_w;

                entry.new_pos_um = win_anchor;
                entry.new_angle_deg = normalize_angle_deg(win.angle_deg);
                entry.candidate_index = chosen_idx;
                if (win.is_current_pos && !pos_changed && !ang_changed) {
                    entry.status = "kept";
                    entry.reason = "current position is readable and clear";
                    ++result.report.kept_count;
                } else {
                    entry.status = "placed";
                    entry.reason = (best_tier1 >= 0)
                                       ? "placed outside courtyards, bodies, pads, mask, holes, edge and silkscreen"
                                       : "placed outside bodies, pads, mask, holes, edge and silkscreen";
                    ++result.report.placed_count;
                }
            } else {
                // No free position: leave the designator in place, keep text size, and report it.
                newly_unplaced_fis.push_back(fi);
                newly_unplaced_shapes.emplace_back(ri.layer, ri.world_shape);
                entry.status = "unplaced";
                entry.reason =
                    "no free candidate position clear of pads, mask openings, bodies, holes, board edge and silkscreen; "
                    "left in place at original text size";
                ++result.report.unplaced_count;
                unplaced_fp_indices.push_back(fi);
                result.report.unplaced.push_back(entry);
            }

            entries.push_back(std::move(entry));
        }

        if (newly_unplaced_fis.empty()) break;

        bool any_collision_with_placed = false;
        for (const auto& [lay, sh] : newly_unplaced_shapes) {
            const Box bb = sh.bbox();
            if (hits_any_obstacle(sh, bb, obs_for(lay).placed_text)) {
                any_collision_with_placed = true;
            }
        }
        if (!any_collision_with_placed) break;

        for (std::size_t k = 0; k < newly_unplaced_fis.size(); ++k) {
            frozen_unplaced.insert(newly_unplaced_fis[k]);
            append_obstacle(obs_for(newly_unplaced_shapes[k].first).hard,
                            newly_unplaced_shapes[k].second,
                            options.silk_clearance_um);
        }
    }

    // Sort report entries and unplaced list canonically by (ref, uuid).
    auto entry_less = [](const DesignatorPlacementEntry& a, const DesignatorPlacementEntry& b) {
        if (a.ref != b.ref) return a.ref < b.ref;
        return a.uuid < b.uuid;
    };
    std::sort(entries.begin(), entries.end(), entry_less);
    std::sort(result.report.unplaced.begin(), result.report.unplaced.end(), entry_less);
    result.report.entries = std::move(entries);

    // Detect dense groups among unplaced moved parts (connected components within dense_group_gap_um on one side).
    if (unplaced_fp_indices.size() >= 2) {
        std::vector<bool> visited(unplaced_fp_indices.size(), false);
        for (std::size_t i = 0; i < unplaced_fp_indices.size(); ++i) {
            if (visited[i]) continue;
            const std::string& lay = fp_ref_info[unplaced_fp_indices[i]]->layer;
            std::vector<std::size_t> queue = {i};
            visited[i] = true;
            for (std::size_t q = 0; q < queue.size(); ++q) {
                const std::size_t cur_fi = unplaced_fp_indices[queue[q]];
                for (std::size_t j = 0; j < unplaced_fp_indices.size(); ++j) {
                    if (visited[j]) continue;
                    const std::size_t other_fi = unplaced_fp_indices[j];
                    if (fp_ref_info[other_fi]->layer != lay) continue;
                    if (box_gap_um(fp_env_bbox[cur_fi], fp_env_bbox[other_fi]) <=
                        options.dense_group_gap_um + kEpsUm) {
                        visited[j] = true;
                        queue.push_back(j);
                    }
                }
            }
            if (queue.size() >= 2) {
                DesignatorDenseGroup grp;
                grp.layer = lay;
                for (std::size_t qi : queue) {
                    const std::size_t ufi = unplaced_fp_indices[qi];
                    grp.refs.push_back(pcb.footprints[ufi].reference);
                    grp.bbox_um.add(fp_env_bbox[ufi]);
                }
                std::sort(grp.refs.begin(), grp.refs.end());
                grp.suggestion = "Draw a labeled silkscreen box near the group and list the references in order.";
                result.report.dense_groups.push_back(std::move(grp));
            }
        }
        std::sort(result.report.dense_groups.begin(), result.report.dense_groups.end(),
                  [](const DesignatorDenseGroup& a, const DesignatorDenseGroup& b) {
                      if (a.layer != b.layer) return a.layer < b.layer;
                      return a.refs < b.refs;
                  });
    }

    result.report.hidden_under_body_after = count_hidden_all(new_centers);

    if (patches.empty()) {
        result.ok = true;
        result.pcb_text.assign(pcb_text.data(), pcb_text.size());
        return result;
    }

    std::stable_sort(patches.begin(), patches.end(), [](const BytePatch& a, const BytePatch& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.end < b.end;
    });
    for (std::size_t i = 0; i < patches.size(); ++i) {
        if (patches[i].start > patches[i].end || patches[i].end > pcb.raw_text.size()) {
            result.ok = false;
            result.errors.push_back("internal error: invalid byte patch span in designator placement");
            return result;
        }
        if (i > 0 && patches[i - 1].end > patches[i].start) {
            result.ok = false;
            result.errors.push_back("internal error: overlapping byte patch spans in designator placement");
            return result;
        }
    }

    std::string out;
    out.reserve(pcb.raw_text.size() + 256);
    std::size_t cursor = 0;
    for (const auto& p : patches) {
        out.append(pcb.raw_text, cursor, p.start - cursor);
        out.append(p.replacement);
        cursor = p.end;
    }
    out.append(pcb.raw_text, cursor, pcb.raw_text.size() - cursor);

    result.ok = true;
    result.pcb_text = std::move(out);
    return result;
}

}  // namespace kr
