// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "board_shapes.hpp"
#include "kr/teardrops.hpp"
#include "kr/finding_witness.hpp"
#include "kr/via_spans.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kConnectTolUm = 5.0;
constexpr double kEpsUm = 1e-6;

// ---------------------------------------------------------------------------
// Formatting & string helpers
// ---------------------------------------------------------------------------

std::string format_clean_double(double v, int decimals = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string format_mm(double um) { return format_clean_double(um / 1000.0, 6); }

std::string json_escape(std::string_view s) {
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
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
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

std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::toupper(c)));
    return out;
}

bool parse_number_strict(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

// KiCad board-frame rotation (+X right, +Y down, positive angle CCW on screen: +X -> -Y).
Vec2 kicad_rotate(Vec2 p, double deg) {
    double rem = std::fmod(deg, 360.0);
    if (rem < 0.0) rem += 360.0;
    auto near = [&](double target) {
        return std::abs(rem - target) < 1e-9 || std::abs(rem - (target + 360.0)) < 1e-9;
    };
    if (near(0.0)) return p;
    if (near(90.0)) return {p.y, -p.x};
    if (near(180.0)) return {-p.x, -p.y};
    if (near(270.0)) return {-p.y, p.x};
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

bool boxes_within(const Box& a, const Box& b, double margin) {
    if (a.empty() || b.empty()) return false;
    return a.x0 - margin <= b.x1 && b.x0 - margin <= a.x1 &&
           a.y0 - margin <= b.y1 && b.y0 - margin <= a.y1;
}

// ---------------------------------------------------------------------------
// Board outline (Edge.Cuts) & copper graphic extraction from KiCadSExpr
// ---------------------------------------------------------------------------

struct GraphicObstacle {
    std::string layer;
    Shape shape;
    Box bbox;
};

void append_polyline_edges(const std::vector<Vec2>& pts, bool closed, double radius,
                           const std::string& layer, std::vector<GraphicObstacle>& out) {
    if (pts.size() < 2) return;
    const std::size_t count = closed ? pts.size() : pts.size() - 1;
    for (std::size_t i = 0; i < count; ++i) {
        const Vec2 a = pts[i];
        const Vec2 b = pts[(i + 1) % pts.size()];
        if (norm(b - a) <= 1e-9 && radius <= 0.0) continue;
        Shape sh = Shape::capsule(a, b, radius);
        out.push_back({layer, sh, sh.bbox()});
    }
}

void sample_arc_edges(Vec2 start, Vec2 mid, Vec2 end, double radius,
                      const std::string& layer, std::vector<GraphicObstacle>& out) {
    // Circumcenter of three points; fall back to two chords if collinear.
    const double d = 2.0 * (start.x * (mid.y - end.y) + mid.x * (end.y - start.y) + end.x * (start.y - mid.y));
    if (std::abs(d) < 1e-9) {
        append_polyline_edges({start, mid, end}, false, radius, layer, out);
        return;
    }
    const double s2 = start.x * start.x + start.y * start.y;
    const double m2 = mid.x * mid.x + mid.y * mid.y;
    const double e2 = end.x * end.x + end.y * end.y;
    const Vec2 center{
        (s2 * (mid.y - end.y) + m2 * (end.y - start.y) + e2 * (start.y - mid.y)) / d,
        (s2 * (end.x - mid.x) + m2 * (start.x - end.x) + e2 * (mid.x - start.x)) / d,
    };
    const double r = norm(start - center);
    if (r <= 1e-6 || !std::isfinite(r)) {
        append_polyline_edges({start, mid, end}, false, radius, layer, out);
        return;
    }
    const double a0 = std::atan2(start.y - center.y, start.x - center.x);
    const double am = std::atan2(mid.y - center.y, mid.x - center.x);
    const double a1 = std::atan2(end.y - center.y, end.x - center.x);
    auto wrap_pos = [](double ang) {
        double v = std::fmod(ang, 2.0 * kPi);
        if (v < 0.0) v += 2.0 * kPi;
        return v;
    };
    const double ccw_m = wrap_pos(am - a0);
    const double ccw_1 = wrap_pos(a1 - a0);
    const double sweep = (ccw_m <= ccw_1) ? ccw_1 : (ccw_1 - 2.0 * kPi);
    const int steps = std::clamp(static_cast<int>(std::ceil(std::abs(sweep) / 0.15)), 16, 128);
    // Exact maximum sagitta on the convex side of each chord: inflate capsule radius so
    // the chord approximation is a provably conservative upper envelope of the true arc.
    const double half_dtheta = std::abs(sweep) / (2.0 * static_cast<double>(steps));
    const double sagitta = r * (1.0 - std::cos(half_dtheta));
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(steps + 1));
    for (int i = 0; i <= steps; ++i) {
        const double ang = a0 + sweep * (static_cast<double>(i) / static_cast<double>(steps));
        pts.push_back({center.x + r * std::cos(ang), center.y + r * std::sin(ang)});
    }
    append_polyline_edges(pts, false, radius + sagitta, layer, out);
}

void append_circle_edges(Vec2 c, double r, double stroke_r, const std::string& layer,
                         std::vector<GraphicObstacle>& out) {
    constexpr int kSteps = 32;
    const double sagitta = r * (1.0 - std::cos(kPi / static_cast<double>(kSteps)));
    std::vector<Vec2> pts;
    pts.reserve(kSteps);
    for (int i = 0; i < kSteps; ++i) {
        const double ang = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kSteps);
        pts.push_back({c.x + r * std::cos(ang), c.y + r * std::sin(ang)});
    }
    append_polyline_edges(pts, true, stroke_r + sagitta, layer, out);
}

// The board edge has no width. The capsules of arcs and curves enclose the true edge.
void extract_edge_item(const KiCadSExpr& item, const std::function<Vec2(Vec2)>& world,
                       std::vector<GraphicObstacle>& edge_cuts, std::vector<Box>& skipped) {
    static const std::string kLayer = "Edge.Cuts";
    const auto shape = detail::read_outline_shape(item, world);
    if (shape.kind == detail::OutlineShape::Kind::Unsupported) skipped.push_back(shape.box);
    for (const auto& s : detail::outline_segments(shape, 0.0)) {
        edge_cuts.push_back({kLayer, Shape::capsule(s.a, s.b, s.half_stroke_um), s.bbox});
    }
}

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

bool node_is_filled(const KiCadSExpr& node) {
    if (const auto* fl = node.find("fill"); fl && fl->size() >= 2 && !fl->items[1].is_list) {
        const std::string& v = fl->items[1].atom;
        return v == "yes" || v == "solid";
    }
    return false;
}

void extract_graphic_item(const KiCadSExpr& item, bool is_fp_local, Vec2 fp_pos, double fp_rot,
                          std::vector<GraphicObstacle>& dst,
                          const std::set<std::string>& copper_layers) {
    const std::string& h = item.head();
    const bool is_line = (h == "gr_line" || h == "fp_line");
    const bool is_rect = (h == "gr_rect" || h == "fp_rect");
    const bool is_poly = (h == "gr_poly" || h == "fp_poly");
    const bool is_arc = (h == "gr_arc" || h == "fp_arc");
    const bool is_circle = (h == "gr_circle" || h == "fp_circle");
    if (!is_line && !is_rect && !is_poly && !is_arc && !is_circle) return;

    const auto* ln = item.find("layer");
    if (!ln || ln->size() < 2 || ln->items[1].is_list) return;
    const std::string& layer = ln->items[1].atom;
    if (!copper_layers.count(layer)) return;

    auto xform = [&](Vec2 p) -> Vec2 {
        return is_fp_local ? (fp_pos + kicad_rotate(p, fp_rot)) : p;
    };
    const double stroke_r = 0.5 * read_stroke_width_um(item);

    if (is_line) {
        const auto* st = item.find("start");
        const auto* en = item.find("end");
        if (st && en && st->size() >= 3 && en->size() >= 3) {
            const Vec2 a = xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0});
            const Vec2 b = xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0});
            Shape sh = Shape::capsule(a, b, stroke_r);
            dst.push_back({layer, sh, sh.bbox()});
        }
    } else if (is_rect) {
        const auto* st = item.find("start");
        const auto* en = item.find("end");
        if (st && en && st->size() >= 3 && en->size() >= 3) {
            const double x0 = st->number_at(1) * 1000.0;
            const double y0 = st->number_at(2) * 1000.0;
            const double x1 = en->number_at(1) * 1000.0;
            const double y1 = en->number_at(2) * 1000.0;
            std::vector<Vec2> corners = {
                xform({x0, y0}), xform({x1, y0}), xform({x1, y1}), xform({x0, y1}),
            };
            if (node_is_filled(item)) {
                Shape sh = Shape::polygon(corners);
                dst.push_back({layer, sh, sh.bbox()});
                if (stroke_r > 0.0) {
                    append_polyline_edges(corners, true, stroke_r, layer, dst);
                }
            } else {
                append_polyline_edges(corners, true, stroke_r, layer, dst);
            }
        }
    } else if (is_poly) {
        const auto* pts_node = item.find("pts");
        if (pts_node) {
            std::vector<Vec2> pts;
            for (std::size_t k = 1; k < pts_node->size(); ++k) {
                const auto& pt = pts_node->items[k];
                if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                    pts.push_back(xform({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0}));
                }
            }
            if (pts.size() >= 3) {
                if (node_is_filled(item)) {
                    Shape sh = Shape::polygon(pts);
                    dst.push_back({layer, sh, sh.bbox()});
                    if (stroke_r > 0.0) {
                        append_polyline_edges(pts, true, stroke_r, layer, dst);
                    }
                } else {
                    append_polyline_edges(pts, true, stroke_r, layer, dst);
                }
            }
        }
    } else if (is_arc) {
        const auto* st = item.find("start");
        const auto* md = item.find("mid");
        const auto* en = item.find("end");
        if (st && md && en && st->size() >= 3 && md->size() >= 3 && en->size() >= 3) {
            const Vec2 a = xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0});
            const Vec2 m = xform({md->number_at(1) * 1000.0, md->number_at(2) * 1000.0});
            const Vec2 b = xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0});
            sample_arc_edges(a, m, b, stroke_r, layer, dst);
        }
    } else if (is_circle) {
        const auto* ct = item.find("center");
        const auto* en = item.find("end");
        if (ct && en && ct->size() >= 3 && en->size() >= 3) {
            const Vec2 c = xform({ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0});
            const Vec2 e = xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0});
            const double r = norm(e - c);
            if (r > 1e-6) {
                if (node_is_filled(item)) {
                    Shape sh = Shape::circle(c, r + stroke_r);
                    dst.push_back({layer, sh, sh.bbox()});
                } else {
                    append_circle_edges(c, r, stroke_r, layer, dst);
                }
            }
        }
    }
}

void collect_graphics(const KiCadPcb& pcb,
                      std::vector<GraphicObstacle>& edge_cuts,
                      std::vector<GraphicObstacle>& copper_graphics,
                      std::vector<Box>& skipped_edges) {
    std::set<std::string> copper_layers;
    for (const auto& l : pcb.copper_layer_names()) copper_layers.insert(l);

    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list) continue;
        if (item.head() == "footprint" || item.head() == "module") {
            Vec2 fp_pos{0.0, 0.0};
            double fp_rot = 0.0;
            if (const auto* at = item.find("at"); at && at->size() >= 3) {
                fp_pos = {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
                if (at->size() >= 4 && !at->items[3].is_list) {
                    parse_number_strict(at->items[3].atom, fp_rot);
                }
            }
            const auto world = [&](Vec2 p) { return fp_pos + kicad_rotate(p, fp_rot); };
            for (std::size_t k = 1; k < item.size(); ++k) {
                if (item.items[k].is_list) {
                    extract_edge_item(item.items[k], world, edge_cuts, skipped_edges);
                    extract_graphic_item(item.items[k], true, fp_pos, fp_rot, copper_graphics, copper_layers);
                }
            }
        } else {
            extract_edge_item(item, [](Vec2 p) { return p; }, edge_cuts, skipped_edges);
            extract_graphic_item(item, false, {0.0, 0.0}, 0.0, copper_graphics, copper_layers);
        }
    }
}

// ---------------------------------------------------------------------------
// Clearance resolution helpers (scoped layer constraints & .kicad_dru rules)
// ---------------------------------------------------------------------------

bool glob_match(std::string_view pat, std::string_view text) {
    std::size_t pi = 0, ti = 0;
    std::size_t star_p = std::string_view::npos;
    std::size_t star_t = 0;
    while (ti < text.size()) {
        if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pat.size() && pat[pi] == '*') {
            star_p = pi++;
            star_t = ti;
        } else if (star_p != std::string_view::npos) {
            pi = star_p + 1;
            ti = ++star_t;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

bool layer_pattern_matches(const KiCadPcb& pcb, std::string_view pattern, std::string_view layer) {
    if (pattern.empty() || pattern == "*" || pattern == "*.Cu") return true;
    const std::string up = to_upper_ascii(pattern);
    if (up == "OUTER") return pcb.is_outer_copper_layer(layer);
    if (up == "INNER") return pcb.is_inner_copper_layer(layer);
    return glob_match(pattern, layer);
}

bool net_class_list_matches(std::string_view pattern, const std::vector<std::string>& classes) {
    if (pattern.empty()) return true;
    for (const auto& c : classes) {
        if (glob_match(pattern, c)) return true;
    }
    return false;
}

double net_clearance_um(const KiCadPcb& pcb, const KiCadDesignRules* rules,
                        std::string_view net_name, std::string_view layer, double fallback_um) {
    double clr = fallback_um;
    if (!rules) return clr;
    if (rules->board_rules.min_clearance_um) {
        clr = std::max(clr, *rules->board_rules.min_clearance_um);
    }
    std::vector<std::string> classes;
    if (!net_name.empty()) {
        classes = rules->net_classes_for_net(net_name);
        for (const auto& nc_name : classes) {
            if (const auto* nc = rules->find_net_class(nc_name); nc && nc->clearance_um) {
                clr = std::max(clr, *nc->clearance_um);
            }
        }
    }
    for (const auto& lc : rules->layer_constraints) {
        if (!lc.min_clearance_um) continue;
        if (!layer_pattern_matches(pcb, lc.layer_pattern, layer)) continue;
        if (!lc.net_pattern.empty() && !glob_match(lc.net_pattern, net_name)) continue;
        if (!lc.net_class_pattern.empty() && !net_class_list_matches(lc.net_class_pattern, classes)) {
            continue;
        }
        clr = std::max(clr, *lc.min_clearance_um);
    }
    return clr;
}

enum class DruTri { False, True, Unknown };

DruTri dru_not(DruTri v) {
    if (v == DruTri::True) return DruTri::False;
    if (v == DruTri::False) return DruTri::True;
    return DruTri::Unknown;
}

DruTri dru_and(DruTri a, DruTri b) {
    if (a == DruTri::False || b == DruTri::False) return DruTri::False;
    if (a == DruTri::True && b == DruTri::True) return DruTri::True;
    return DruTri::Unknown;
}

DruTri dru_or(DruTri a, DruTri b) {
    if (a == DruTri::True || b == DruTri::True) return DruTri::True;
    if (a == DruTri::False && b == DruTri::False) return DruTri::False;
    return DruTri::Unknown;
}

struct DruPairContext {
    std::string_view layer;
    std::string_view a_net;
    std::vector<std::string> a_classes;
    std::string_view a_type;
    std::string_view b_net;
    std::vector<std::string> b_classes;
    std::string_view b_type;
};

struct DruTok {
    enum class Kind { Ident, String, Op, LParen, RParen, End };
    Kind kind = Kind::End;
    std::string text;
};

std::vector<DruTok> tokenize_dru_expr(std::string_view s) {
    std::vector<DruTok> out;
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isspace(c)) {
            ++i;
            continue;
        }
        if (c == '(') {
            out.push_back({DruTok::Kind::LParen, "("});
            ++i;
        } else if (c == ')') {
            out.push_back({DruTok::Kind::RParen, ")"});
            ++i;
        } else if (c == '\'' || c == '"') {
            const char q = static_cast<char>(c);
            ++i;
            std::string val;
            while (i < s.size() && s[i] != q) {
                if (s[i] == '\\' && i + 1 < s.size()) ++i;
                val.push_back(s[i++]);
            }
            if (i < s.size() && s[i] == q) ++i;
            out.push_back({DruTok::Kind::String, std::move(val)});
        } else if (i + 1 < s.size() &&
                   ((s[i] == '&' && s[i + 1] == '&') || (s[i] == '|' && s[i + 1] == '|') ||
                    (s[i] == '=' && s[i + 1] == '=') || (s[i] == '!' && s[i + 1] == '='))) {
            out.push_back({DruTok::Kind::Op, std::string(s.substr(i, 2))});
            i += 2;
        } else if (c == '!') {
            out.push_back({DruTok::Kind::Op, "!"});
            ++i;
        } else if ((c == '+' || c == '-') && i + 1 < s.size() &&
                   (std::isdigit(static_cast<unsigned char>(s[i + 1])) || s[i + 1] == '.')) {
            const std::size_t start = i++;
            while (i < s.size() &&
                   (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_' || s[i] == '.')) {
                ++i;
            }
            out.push_back({DruTok::Kind::Op, std::string(s.substr(start, i - start))});
        } else if (std::isalnum(c) || c == '_' || c == '.') {
            const std::size_t start = i;
            while (i < s.size() &&
                   (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_' || s[i] == '.')) {
                ++i;
            }
            out.push_back({DruTok::Kind::Ident, std::string(s.substr(start, i - start))});
        } else {
            out.push_back({DruTok::Kind::Op, std::string(1, static_cast<char>(c))});
            ++i;
        }
    }
    out.push_back({DruTok::Kind::End, ""});
    return out;
}

class DruCondParser {
public:
    DruCondParser(const std::vector<DruTok>& toks, const DruPairContext& ctx)
        : toks_(toks), ctx_(ctx) {}

    DruTri eval() {
        if (peek().kind == DruTok::Kind::End) return DruTri::True;
        const DruTri r = parse_or();
        if (peek().kind != DruTok::Kind::End) return DruTri::Unknown;
        return r;
    }

private:
    const std::vector<DruTok>& toks_;
    const DruPairContext& ctx_;
    std::size_t pos_ = 0;

    const DruTok& peek() const { return toks_[std::min(pos_, toks_.size() - 1)]; }
    const DruTok& next() { return toks_[pos_ < toks_.size() - 1 ? pos_++ : toks_.size() - 1]; }

    DruTri parse_or() {
        DruTri v = parse_and();
        while (peek().kind == DruTok::Kind::Op && peek().text == "||") {
            next();
            v = dru_or(v, parse_and());
        }
        return v;
    }

    DruTri parse_and() {
        DruTri v = parse_unary();
        while (peek().kind == DruTok::Kind::Op && peek().text == "&&") {
            next();
            v = dru_and(v, parse_unary());
        }
        return v;
    }

    DruTri parse_unary() {
        if (peek().kind == DruTok::Kind::Op && peek().text == "!") {
            next();
            return dru_not(parse_unary());
        }
        if (peek().kind == DruTok::Kind::LParen) {
            next();
            const DruTri v = parse_or();
            if (peek().kind == DruTok::Kind::RParen) next();
            else return DruTri::Unknown;
            return v;
        }
        return parse_atom();
    }

    void skip_balanced_parens() {
        if (peek().kind != DruTok::Kind::LParen) return;
        int depth = 0;
        do {
            if (peek().kind == DruTok::Kind::LParen) ++depth;
            else if (peek().kind == DruTok::Kind::RParen) --depth;
            next();
        } while (depth > 0 && peek().kind != DruTok::Kind::End);
    }

    DruTri eval_prop_eq(std::string_view lhs, const DruTok& rhs, bool eq) const {
        if (lhs == "A.Net" && rhs.kind == DruTok::Kind::Ident && rhs.text == "B.Net") {
            const bool same = (!ctx_.a_net.empty() && ctx_.a_net == ctx_.b_net);
            return (same == eq) ? DruTri::True : DruTri::False;
        }
        if (rhs.kind != DruTok::Kind::String) return DruTri::Unknown;
        const std::string_view pat = rhs.text;
        auto match_val = [&](std::string_view val) -> DruTri {
            const bool m = glob_match(pat, val);
            return (m == eq) ? DruTri::True : DruTri::False;
        };
        if (lhs == "A.NetName") return match_val(ctx_.a_net);
        if (lhs == "B.NetName") return match_val(ctx_.b_net);
        if (lhs == "A.Type") return match_val(ctx_.a_type);
        if (lhs == "B.Type") return match_val(ctx_.b_type);
        if (lhs == "A.Layer" || lhs == "B.Layer") return match_val(ctx_.layer);
        if (lhs == "A.NetClass") {
            const bool m = net_class_list_matches(pat, ctx_.a_classes);
            return (m == eq) ? DruTri::True : DruTri::False;
        }
        if (lhs == "B.NetClass") {
            const bool m = net_class_list_matches(pat, ctx_.b_classes);
            return (m == eq) ? DruTri::True : DruTri::False;
        }
        return DruTri::Unknown;
    }

    DruTri parse_atom() {
        const DruTok& t = peek();
        if (t.kind != DruTok::Kind::Ident) return DruTri::Unknown;
        const std::string ident = next().text;
        const std::string up = to_upper_ascii(ident);
        if (up == "TRUE" || up == "1") return DruTri::True;
        if (up == "FALSE" || up == "0") return DruTri::False;

        // Function call e.g. A.hasNetclass('HV') or unsupported A.insideArea('...')
        if (peek().kind == DruTok::Kind::LParen) {
            if (ident == "A.hasNetclass" || ident == "B.hasNetclass") {
                next();
                if (peek().kind == DruTok::Kind::String) {
                    const std::string cls = next().text;
                    if (peek().kind == DruTok::Kind::RParen) {
                        next();
                        const auto& clist = (ident[0] == 'A') ? ctx_.a_classes : ctx_.b_classes;
                        return net_class_list_matches(cls, clist) ? DruTri::True : DruTri::False;
                    }
                }
                skip_balanced_parens();
                return DruTri::Unknown;
            }
            skip_balanced_parens();
            return DruTri::Unknown;
        }

        if (peek().kind == DruTok::Kind::Op && (peek().text == "==" || peek().text == "!=")) {
            const bool eq = (next().text == "==");
            const DruTok rhs = next();
            return eval_prop_eq(ident, rhs, eq);
        }
        return DruTri::Unknown;
    }
};

// Evaluate all custom .kicad_dru rules for `constraint_kind` on `(td_net/Zone, obs_net/obs_type)`.
// Returns false and populates `out_refusal` if any active custom rule's condition cannot be
// resolved statically (conservative refusal rather than silently certifying clearance).
bool eval_custom_clearance_rules(const KiCadPcb& pcb, const KiCadDesignRules* rules,
                                 std::string_view layer, std::string_view td_net,
                                 const std::vector<std::string>& td_classes,
                                 std::string_view obs_net,
                                 const std::vector<std::string>& obs_classes,
                                 std::string_view obs_type,
                                 std::string_view constraint_kind,
                                 double& io_min_um, std::string& out_refusal) {
    if (!rules || rules->custom_rules.empty()) return true;
    for (const auto& dr : rules->custom_rules) {
        if (dr.severity == "ignore") continue;
        if (!layer_pattern_matches(pcb, dr.layer_filter, layer)) continue;
        double rule_min = 0.0;
        for (const auto& c : dr.constraints) {
            if (c.kind == constraint_kind && c.min_um && *c.min_um > 0.0) {
                rule_min = std::max(rule_min, *c.min_um);
            }
        }
        if (rule_min <= 0.0) continue;

        const auto toks = tokenize_dru_expr(dr.condition);
        DruPairContext ctx_ab{layer, td_net, td_classes, "Zone", obs_net, obs_classes, obs_type};
        DruPairContext ctx_ba{layer, obs_net, obs_classes, obs_type, td_net, td_classes, "Zone"};
        const DruTri m = dru_or(DruCondParser(toks, ctx_ab).eval(),
                                DruCondParser(toks, ctx_ba).eval());
        if (m == DruTri::Unknown) {
            out_refusal = "unsupported custom .kicad_dru rule '" + dr.name +
                          "' (condition: " + dr.condition + ")";
            return false;
        }
        if (m == DruTri::True) {
            io_min_um = std::max(io_min_um, rule_min);
        }
    }
    return true;
}

Vec2 pad_copper_center(const KiCadPad& pad) {
    return pad.position_um + kicad_rotate(pad.drill_offset_um, pad.rotation_deg);
}

struct RoutedArcObstacle {
    std::string layer;
    std::string net_name;
    std::vector<GraphicObstacle> chords;
    Box bbox;
};

void collect_routed_arcs(const KiCadPcb& pcb, std::vector<RoutedArcObstacle>& out) {
    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list || item.head() != "arc") continue;
        const auto* st = item.find("start");
        const auto* md = item.find("mid");
        const auto* en = item.find("end");
        const auto* ln = item.find("layer");
        if (!st || !md || !en || !ln || st->size() < 3 || md->size() < 3 ||
            en->size() < 3 || ln->size() < 2 || ln->items[1].is_list) {
            continue;
        }
        const double width_um = read_stroke_width_um(item);
        const std::string& layer = ln->items[1].atom;
        std::string net_name;
        if (const auto* nn = item.find("net"); nn && nn->size() >= 2 && !nn->items[1].is_list) {
            double nid_val = 0.0;
            if (!nn->items[1].quoted && parse_number_strict(nn->items[1].atom, nid_val)) {
                if (const auto* found = pcb.find_net_by_id(static_cast<int>(std::llround(nid_val)))) {
                    net_name = found->name;
                }
            } else {
                net_name = nn->items[1].atom;
            }
        }
        const Vec2 a{st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
        const Vec2 m{md->number_at(1) * 1000.0, md->number_at(2) * 1000.0};
        const Vec2 b{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
        RoutedArcObstacle obs;
        obs.layer = layer;
        obs.net_name = std::move(net_name);
        sample_arc_edges(a, m, b, 0.5 * width_um, layer, obs.chords);
        for (const auto& ch : obs.chords) obs.bbox.add(ch.bbox);
        if (!obs.chords.empty()) out.push_back(std::move(obs));
    }
}

bool zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& z) {
    if (z.name == "$teardrop_padvia$" || z.name == "$teardrop_trackend$") return true;
    if (z.top_level_index > 0 && z.top_level_index < pcb.root.size()) {
        const auto& node = pcb.root.items[z.top_level_index];
        if (const auto* attr = node.find("attr")) {
            if (attr->find("teardrop") != nullptr) return true;
        }
    }
    return false;
}

// Compute inscribed anchor chord width perpendicular to `u` and distance from `anchor_pt`
// to the pad boundary along `u` (keeps teardrop base strictly inside the pad copper).
bool pad_anchor_metrics(const KiCadPad& pad, Vec2 anchor_pt, Vec2 u,
                        double& out_diam_perp_um, double& out_radius_along_um) {
    const double hx = 0.5 * pad.size_um.x;
    const double hy = 0.5 * pad.size_um.y;
    if (hx <= 1.0 || hy <= 1.0) return false;

    const Vec2 rel = anchor_pt - pad_copper_center(pad);
    if (pad.pad_shape == "circle") {
        const double r = std::min(hx, hy);
        const double off_perp = std::abs(cross(u, rel));
        const double off_along = dot(u, rel);
        if (off_perp >= r - 1.0) return false;
        const double chord_half = std::sqrt(std::max(0.0, r * r - off_perp * off_perp));
        out_diam_perp_um = 2.0 * chord_half;
        out_radius_along_um = std::max(0.0, chord_half - off_along);
        return true;
    }

    // Transform `u` and `rel` into the pad's local frame (inverse rotation = -pad.rotation_deg).
    const Vec2 u_loc = kicad_rotate(u, -pad.rotation_deg);
    const Vec2 n_loc = {-u_loc.y, u_loc.x};
    const Vec2 rel_loc = kicad_rotate(rel, -pad.rotation_deg);

    // Inscribed half-width perpendicular to track direction inside [-hx, hx] x [-hy, hy].
    auto ray_dist_box = [&](Vec2 p, Vec2 dir) -> double {
        double best = 1e30;
        if (std::abs(dir.x) > 1e-12) {
            const double t = ((dir.x > 0.0 ? hx : -hx) - p.x) / dir.x;
            best = std::min(best, t);
        }
        if (std::abs(dir.y) > 1e-12) {
            const double t = ((dir.y > 0.0 ? hy : -hy) - p.y) / dir.y;
            best = std::min(best, t);
        }
        return std::max(0.0, best);
    };

    const double d_left = ray_dist_box(rel_loc, n_loc);
    const double d_right = ray_dist_box(rel_loc, {-n_loc.x, -n_loc.y});
    const double half_perp = std::min(d_left, d_right);
    if (half_perp <= 1.0) return false;
    out_diam_perp_um = 2.0 * half_perp;
    out_radius_along_um = ray_dist_box(rel_loc, u_loc);
    // Oval pad has rounded corners; shrink slightly when angled to remain strictly inside copper.
    if (pad.pad_shape == "oval" || pad.pad_shape == "roundrect") {
        const double diag_factor = 1.0 - 0.12 * std::abs(u_loc.x * u_loc.y) * 2.0;
        out_diam_perp_um *= std::clamp(diag_factor, 0.85, 1.0);
    }
    return true;
}

// Build a deterministic teardrop fillet polygon in KiCad board frame (um, Y-down).
// Guaranteed non-self-intersecting, anchor-centered, and strictly inside straight-edge hull when curved.
std::vector<Vec2> build_teardrop_polygon(Vec2 anchor_pt, Vec2 u, double base_width_um,
                                         double track_width_um, double length_total_um,
                                         bool curved, int curve_steps) {
    const Vec2 n{-u.y, u.x};
    const double r_b = 0.5 * base_width_um;
    const double r_t = 0.5 * track_width_um;
    if (r_b <= r_t + 0.5 || length_total_um <= r_b * 0.25) return {};

    // Tangent shoulder along `u` on circle of radius `r_b` toward tip at `length_total_um`.
    double s_along = 0.0;
    double s_perp = r_b;
    if (length_total_um > r_b + 1e-3) {
        s_along = std::clamp(r_b * (r_b - r_t) / length_total_um, 0.0, r_b * 0.85);
        s_perp = std::sqrt(std::max(0.0, r_b * r_b - s_along * s_along));
    }
    if (s_perp <= r_t + 0.5) return {};

    const Vec2 p_base = anchor_pt;
    const Vec2 b_right = anchor_pt + u * s_along - n * s_perp;
    const Vec2 t_right = anchor_pt + u * length_total_um - n * r_t;
    const Vec2 t_left = anchor_pt + u * length_total_um + n * r_t;
    const Vec2 b_left = anchor_pt + u * s_along + n * s_perp;

    if (!curved) {
        return {p_base, b_right, t_right, t_left, b_left};
    }

    const int steps = std::clamp(curve_steps, 2, 16);
    const double mid_u = s_along + 0.55 * (length_total_um - s_along);
    const double mid_n = r_t + 0.25 * (s_perp - r_t);
    const Vec2 ctrl_right = anchor_pt + u * mid_u - n * mid_n;
    const Vec2 ctrl_left = anchor_pt + u * mid_u + n * mid_n;

    auto qbez = [](Vec2 p0, Vec2 p1, Vec2 p2, double t) -> Vec2 {
        const double omt = 1.0 - t;
        return p0 * (omt * omt) + p1 * (2.0 * omt * t) + p2 * (t * t);
    };

    std::vector<Vec2> poly;
    poly.reserve(static_cast<std::size_t>(2 * steps + 3));
    poly.push_back(p_base);
    for (int i = 0; i <= steps; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(steps);
        poly.push_back(qbez(b_right, ctrl_right, t_right, t));
    }
    for (int i = 0; i <= steps; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(steps);
        poly.push_back(qbez(t_left, ctrl_left, b_left, t));
    }
    return poly;
}

// ---------------------------------------------------------------------------
// Clearance guard against every same-layer foreign copper / hole / keepout / edge
// ---------------------------------------------------------------------------

// Construct the two flanks in the frame of the entry. The fill uses the same
// chords that the clearance check uses. The outline retains the circular arcs.
bool make_flanks(GeneratedTeardrop& td, Vec2 u, double left, double right, const TeardropOptions& opt) {
    const double t = td.track_width_um / 2, length = td.length_um;
    const Vec2 normal{-u.y, u.x};
    td.polygon_um = {td.anchor_pos_um};
    td.sides.clear();
    for (int sign : {-1, 1}) {
        const double b = (sign < 0 ? right : left) / 2;
        if (b <= t || length <= b) return false;
        const Vec2 n = normal * sign;
        if (opt.style == TeardropStyle::Track) {
            // Common external tangent to the two end circles.
            const double x = (b - t) / length;
            const auto radial = u * x + n * std::sqrt(1 - x * x);
            const auto start = td.anchor_pos_um + radial * b, end = td.tip_pos_um + radial * t;
            td.polygon_um.push_back(sign < 0 ? start : end);
            td.polygon_um.push_back(sign < 0 ? end : start);
        } else {
            // |centre| = R + b and centre.y = R + t. The tangent at the tip is parallel to u.
            const double r = (length * length + t * t - b * b) / (2 * (b - t));
            const auto center = td.tip_pos_um + n * (r + t);
            const auto start = td.anchor_pos_um + (center - td.anchor_pos_um) * (b / (r + b));
            const auto end = td.tip_pos_um + n * t;
            const auto bisector = (start - center) + (end - center);
            KiCadArc arc;
            arc.start_um = sign < 0 ? start : end;
            arc.mid_um = center + bisector * (r / norm(bisector));
            arc.end_um = sign < 0 ? end : start;
            td.sides.push_back(arc);
            td.polygon_um.push_back(arc.start_um);
            for (const auto& chord : arc.chords()) td.polygon_um.push_back(chord.end_um);
        }
    }
    return true;
}

// Extract local (clearance <mm>) override from a pad or footprint AST node (0 if absent/inherit).
double read_local_clearance_um(const KiCadSExpr* node) {
    if (!node) return 0.0;
    if (const auto* cl = node->find("clearance"); cl && cl->size() >= 2 && !cl->items[1].is_list) {
        double val = 0.0;
        if (parse_number_strict(cl->items[1].atom, val) && val > 0.0) {
            return val * 1000.0;
        }
    }
    return 0.0;
}

// Expand a zone's (layer ...) / (layers ...) against the board's copper layers.
std::vector<std::string> expand_zone_copper_layers(const KiCadPcb& pcb, const KiCadSExpr& znode) {
    const auto board_cu = pcb.copper_layer_names();
    std::vector<std::string> out;
    auto add_unique = [&](const std::string& l) {
        if (std::find(out.begin(), out.end(), l) == out.end()) out.push_back(l);
    };
    auto add_token = [&](std::string_view tok) {
        if (tok == "*.Cu") {
            for (const auto& l : board_cu) add_unique(l);
        } else if (tok == "F&B.Cu") {
            for (const auto& l : board_cu) {
                if (pcb.is_outer_copper_layer(l)) add_unique(l);
            }
        } else if (tok == "*.Inner.Cu") {
            for (const auto& l : board_cu) {
                if (pcb.is_inner_copper_layer(l)) add_unique(l);
            }
        } else if (std::find(board_cu.begin(), board_cu.end(), tok) != board_cu.end()) {
            add_unique(std::string(tok));
        }
    };
    if (const auto* ln = znode.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
        add_token(ln->items[1].atom);
    }
    if (const auto* lns = znode.find("layers")) {
        for (std::size_t k = 1; k < lns->size(); ++k) {
            if (!lns->items[k].is_list) add_token(lns->items[k].atom);
        }
    }
    return out;
}

// Extract custom pad copper (primitives ...) in KiCad board coordinates.
void extract_custom_pad_primitives(const KiCadPad& pad, const KiCadSExpr* pad_node,
                                   std::vector<Shape>& out_shapes, bool& out_unsupported) {
    if (!pad_node) return;
    const auto* prims = pad_node->find("primitives");
    if (!prims) return;

    const Vec2 center = pad_copper_center(pad);
    auto xform = [&](Vec2 p_local) -> Vec2 {
        return center + kicad_rotate(p_local, pad.rotation_deg);
    };
    auto prim_filled = [](const KiCadSExpr& node) -> bool {
        if (const auto* fl = node.find("fill"); fl && fl->size() >= 2 && !fl->items[1].is_list) {
            const std::string& v = fl->items[1].atom;
            return v != "no" && v != "none";
        }
        return true;  // KiCad custom pad primitives default to filled when (fill ...) is omitted
    };
    auto append_edges = [&](const std::vector<Vec2>& pts, bool closed, double r) {
        if (pts.size() < 2) return;
        const std::size_t n = closed ? pts.size() : pts.size() - 1;
        for (std::size_t i = 0; i < n; ++i) {
            out_shapes.push_back(Shape::capsule(pts[i], pts[(i + 1) % pts.size()], r));
        }
    };

    for (std::size_t i = 1; i < prims->size(); ++i) {
        const auto& item = prims->items[i];
        if (!item.is_list) continue;
        const std::string& h = item.head();
        const double stroke_r = 0.5 * read_stroke_width_um(item);

        if (h == "gr_poly") {
            const auto* pts_node = item.find("pts");
            if (!pts_node) continue;
            std::vector<Vec2> pts;
            for (std::size_t k = 1; k < pts_node->size(); ++k) {
                const auto& pt = pts_node->items[k];
                if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                    pts.push_back(xform({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0}));
                }
            }
            if (pts.size() >= 3) {
                if (prim_filled(item)) out_shapes.push_back(Shape::polygon(pts));
                if (stroke_r > 0.0 || !prim_filled(item)) append_edges(pts, true, stroke_r);
            }
        } else if (h == "gr_rect") {
            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (st && en && st->size() >= 3 && en->size() >= 3) {
                const double x0 = st->number_at(1) * 1000.0;
                const double y0 = st->number_at(2) * 1000.0;
                const double x1 = en->number_at(1) * 1000.0;
                const double y1 = en->number_at(2) * 1000.0;
                std::vector<Vec2> corners = {
                    xform({x0, y0}), xform({x1, y0}), xform({x1, y1}), xform({x0, y1}),
                };
                if (prim_filled(item)) out_shapes.push_back(Shape::polygon(corners));
                if (stroke_r > 0.0 || !prim_filled(item)) append_edges(corners, true, stroke_r);
            }
        } else if (h == "gr_line") {
            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (st && en && st->size() >= 3 && en->size() >= 3) {
                out_shapes.push_back(Shape::capsule(
                    xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0}),
                    xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}),
                    stroke_r));
            }
        } else if (h == "gr_arc") {
            const auto* st = item.find("start");
            const auto* md = item.find("mid");
            const auto* en = item.find("end");
            if (st && md && en && st->size() >= 3 && md->size() >= 3 && en->size() >= 3) {
                std::vector<GraphicObstacle> arc_obs;
                sample_arc_edges(
                    xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0}),
                    xform({md->number_at(1) * 1000.0, md->number_at(2) * 1000.0}),
                    xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}),
                    stroke_r, "", arc_obs);
                for (auto& o : arc_obs) out_shapes.push_back(std::move(o.shape));
            }
        } else if (h == "gr_circle") {
            const auto* ct = item.find("center");
            const auto* en = item.find("end");
            if (ct && en && ct->size() >= 3 && en->size() >= 3) {
                const Vec2 c = xform({ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0});
                const Vec2 e = xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0});
                const double r = norm(e - c);
                if (r > 1e-6) {
                    if (prim_filled(item)) {
                        out_shapes.push_back(Shape::circle(c, r + stroke_r));
                    } else {
                        constexpr int kSteps = 32;
                        const double sagitta = r * (1.0 - std::cos(kPi / static_cast<double>(kSteps)));
                        std::vector<Vec2> pts;
                        pts.reserve(kSteps);
                        for (int k = 0; k < kSteps; ++k) {
                            const double ang = (2.0 * kPi * static_cast<double>(k)) / static_cast<double>(kSteps);
                            pts.push_back({c.x + r * std::cos(ang), c.y + r * std::sin(ang)});
                        }
                        append_edges(pts, true, stroke_r + sagitta);
                    }
                }
            }
        } else {
            out_unsupported = true;
        }
    }
}

struct ClearanceContext {
    const KiCadPcb& pcb;
    const TeardropOptions& opt;
    const KiCadDesignRules* rules = nullptr;
    std::vector<GraphicObstacle> edge_cuts;
    std::vector<std::string> outline_notes;
    std::vector<GraphicObstacle> copper_graphics;
    std::vector<RoutedArcObstacle> routed_arcs;

    struct PadCacheEntry {
        const KiCadPad* pad = nullptr;
        std::vector<Shape> copper_shapes;
        Box copper_bbox;
        bool unsupported_custom_primitive = false;
        double local_clearance_um = 0.0;
        bool has_drill = false;
        Shape drill_shape;
        Box drill_bbox;
    };
    std::vector<PadCacheEntry> pads;

    struct SegCacheEntry {
        const KiCadSegment* seg = nullptr;
        Shape shape;
        Box bbox;
    };
    std::vector<SegCacheEntry> segs;

    struct ViaCacheEntry {
        const KiCadVia* via = nullptr;
        Shape copper_shape;
        Box copper_bbox;
        Shape drill_shape;
        Box drill_bbox;
    };
    std::vector<ViaCacheEntry> vias;

    struct KeepoutObstacle {
        std::string name;
        std::vector<std::string> layers;
        Shape shape;
        Box bbox;
    };
    std::vector<KeepoutObstacle> footprint_keepouts;

    struct ExistingTdZone {
        std::string layer;
        std::string net_name;
        Box bbox;
        Shape shape;
    };
    std::vector<ExistingTdZone> existing_teardrops;

    ClearanceContext(const KiCadPcb& p, const TeardropOptions& o, const KiCadDesignRules* r)
        : pcb(p), opt(o), rules(r) {
        std::vector<Box> skipped_edges;
        collect_graphics(pcb, edge_cuts, copper_graphics, skipped_edges);
        outline_notes = detail::outline_notes(skipped_edges);
        collect_routed_arcs(pcb, routed_arcs);
        for (const auto& fp : pcb.footprints) {
            const KiCadSExpr* fp_node = nullptr;
            std::vector<const KiCadSExpr*> pad_nodes;
            double fp_clearance_um = 0.0;
            if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
                fp_node = &pcb.root.items[fp.top_level_index];
                pad_nodes = fp_node->find_all("pad");
                fp_clearance_um = read_local_clearance_um(fp_node);

                // Collect footprint-nested copper keepout zones (stored in board-absolute coordinates in .kicad_pcb).
                for (const auto* znode : fp_node->find_all("zone")) {
                    const auto* ko = znode->find("keepout");
                    if (!ko) continue;
                    auto forbids = [&](std::string_view key) -> bool {
                        if (const auto* kn = ko->find(key); kn && kn->size() >= 2 && !kn->items[1].is_list) {
                            return kn->items[1].atom == "not_allowed";
                        }
                        return false;
                    };
                    if (!forbids("copperpour") && !forbids("tracks") && !forbids("pads")) continue;
                    auto zlayers = expand_zone_copper_layers(pcb, *znode);
                    if (zlayers.empty()) continue;
                    auto rings = read_zone_rings(*znode);
                    if (rings.outline_um.size() >= 3) {
                        std::string zname = fp.reference;
                        if (const auto* nm = znode->find("name"); nm && nm->size() >= 2 && !nm->items[1].is_list &&
                            !nm->items[1].atom.empty()) {
                            zname = nm->items[1].atom;
                        }
                        Shape ksh = Shape::polygon(std::move(rings.outline_um), rings.cutouts_um);
                        Box kbb = ksh.bbox();
                        footprint_keepouts.push_back({std::move(zname), std::move(zlayers), std::move(ksh), kbb});
                    }
                }
            }
            for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
                const auto& pad = fp.pads[pi];
                const KiCadSExpr* pn = (pi < pad_nodes.size()) ? pad_nodes[pi] : nullptr;
                PadCacheEntry e;
                e.pad = &pad;
                e.copper_shapes.push_back(pad.copper_shape_world());
                if (pad.pad_shape == "custom") {
                    extract_custom_pad_primitives(pad, pn, e.copper_shapes, e.unsupported_custom_primitive);
                }
                for (const auto& sh : e.copper_shapes) e.copper_bbox.add(sh.bbox());
                const double pad_clr = read_local_clearance_um(pn);
                e.local_clearance_um = (pad_clr > 0.0) ? pad_clr : fp_clearance_um;
                if (const auto drill = pad.hole_shape_world()) {
                    e.drill_shape = *drill;
                    e.has_drill = true;
                    e.drill_bbox = e.drill_shape.bbox();
                }
                pads.push_back(std::move(e));
            }
        }
        segs.reserve(pcb.segments.size());
        for (const auto& seg : pcb.segments) {
            Shape sh = Shape::capsule(seg.start_um, seg.end_um, 0.5 * seg.width_um);
            segs.push_back({&seg, sh, sh.bbox()});
        }
        vias.reserve(pcb.vias.size());
        for (const auto& via : pcb.vias) {
            Shape cu = Shape::circle(via.position_um, 0.5 * via.size_um);
            Shape dr = Shape::circle(via.position_um, 0.5 * std::max(0.0, via.drill_um));
            vias.push_back({&via, cu, cu.bbox(), dr, dr.bbox()});
        }
        for (const auto& z : pcb.zones) {
            if (!zone_is_teardrop(pcb, z)) continue;
            if (!z.filled_polygons.empty()) {
                for (const auto& fp : z.filled_polygons) {
                    Shape sh = Shape::polygon(fp.pts_um);
                    existing_teardrops.push_back({fp.layer, z.net_name, fp.bbox_um, std::move(sh)});
                }
            } else if (z.outline_um.size() >= 3 && !z.layers.empty()) {
                Shape sh = z.area();
                Box bb = sh.bbox();
                for (const auto& l : z.layers) {
                    existing_teardrops.push_back({l, z.net_name, bb, sh});
                }
            }
        }
    }

    bool has_existing_teardrop_at(std::string_view layer, std::string_view net_name,
                                  Vec2 anchor_pos, Vec2 tip_pos) const {
        const Vec2 probe = anchor_pos + (tip_pos - anchor_pos) * 0.5;
        for (const auto& et : existing_teardrops) {
            if (et.layer != layer || et.net_name != net_name) continue;
            if (!et.bbox.inflated(10.0).contains(probe)) continue;
            if (dist_point_shape(probe, et.shape) <= 10.0) return true;
        }
        return false;
    }

    struct CheckOutcome {
        bool ok = true;
        TeardropSkipReason reason = TeardropSkipReason::InvalidGeometry;
        double required_um = 0.0;
        double observed_um = 0.0;
        std::string detail;
    };

    CheckOutcome check_polygon(const Shape& poly, const Box& pbox,
                               std::string_view layer, std::string_view net_name,
                               const std::vector<GeneratedTeardrop>& pending) const {
        const double base_clr = net_clearance_um(pcb, rules, net_name, layer, opt.min_clearance_um);
        const std::vector<std::string> td_classes =
            (rules && !net_name.empty()) ? rules->net_classes_for_net(net_name) : std::vector<std::string>{};
        const std::vector<std::string> no_classes;

        double hole_clr = opt.min_hole_clearance_um;
        if (rules && rules->board_rules.min_hole_clearance_um) {
            hole_clr = std::max(hole_clr, *rules->board_rules.min_hole_clearance_um);
        }
        double edge_clr = opt.min_edge_clearance_um;
        if (rules && rules->board_rules.min_copper_edge_clearance_um) {
            edge_clr = std::max(edge_clr, *rules->board_rules.min_copper_edge_clearance_um);
        }

        // Upfront check for unsupported custom .kicad_dru rules targeting clearance/hole/edge on this layer.
        std::string dru_refusal;
        double generic_clr = base_clr;
        if (!eval_custom_clearance_rules(pcb, rules, layer, net_name, td_classes,
                                         "", no_classes, "Track", "clearance", generic_clr, dru_refusal) ||
            !eval_custom_clearance_rules(pcb, rules, layer, net_name, td_classes,
                                         "", no_classes, "Hole", "hole_clearance", hole_clr, dru_refusal) ||
            !eval_custom_clearance_rules(pcb, rules, layer, net_name, td_classes,
                                         "", no_classes, "Edge", "edge_clearance", edge_clr, dru_refusal)) {
            return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
        }

        auto resolve_pair_clr = [&](std::string_view other_net, std::string_view obs_type,
                                    double floor_um, double& out_req_um) -> bool {
            const double other_clr = net_clearance_um(pcb, rules, other_net, layer, opt.min_clearance_um);
            double req_base = std::max({base_clr, other_clr, floor_um});
            const std::vector<std::string> obs_classes =
                (rules && !other_net.empty()) ? rules->net_classes_for_net(other_net)
                                              : std::vector<std::string>{};
            if (!eval_custom_clearance_rules(pcb, rules, layer, net_name, td_classes,
                                             other_net, obs_classes, obs_type, "clearance",
                                             req_base, dru_refusal)) {
                return false;
            }
            out_req_um = req_base + opt.clearance_margin_um;
            return true;
        };

        for (const auto& td : pending) {
            if (td.layer != layer || td.net_name == net_name) continue;
            double gap;
            if (!resolve_pair_clr(td.net_name, "Zone", 0, gap))
                return {false, TeardropSkipReason::UnsupportedCustomRule, 0, 0, dru_refusal};
            const auto distance = dist_shape_shape(poly, Shape::polygon(td.polygon_um));
            if (distance < gap)
                return {false, TeardropSkipReason::ClearanceForeignZone, gap, distance, "new teardrop"};
        }

        // 1. Foreign-net pads (same layer, including custom pad primitives and local clearance overrides)
        //    and foreign / NPTH drill holes (all layers).
        for (const auto& pe : pads) {
            const KiCadPad& pad = *pe.pad;
            const bool same_net = (!net_name.empty() && pad.net_name == net_name);
            if (!same_net && pad.pad_type != "np_thru_hole" && pad.on_layer(layer)) {
                double req = 0.0;
                if (!resolve_pair_clr(pad.net_name, "Pad", pe.local_clearance_um, req)) {
                    return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
                }
                if (pe.unsupported_custom_primitive) {
                    return {false, TeardropSkipReason::ClearanceForeignPad, req, 0.0,
                            "unsupported custom pad primitive on " + pad.footprint_ref + ":" + pad.pad_number};
                }
                if (boxes_within(pbox, pe.copper_bbox, req)) {
                    for (const auto& sh : pe.copper_shapes) {
                        if (!boxes_within(pbox, sh.bbox(), req)) continue;
                        const double d = dist_shape_shape(poly, sh);
                        if (d < req - kEpsUm) {
                            return {false, TeardropSkipReason::ClearanceForeignPad, req, d,
                                    "foreign pad " + pad.footprint_ref + ":" + pad.pad_number +
                                        " (" + pad.net_name + ")"};
                        }
                    }
                }
            }
            if (pe.has_drill && (!same_net || pad.pad_type == "np_thru_hole")) {
                double hfloor = hole_clr;
                const std::vector<std::string> obs_classes =
                    (rules && !pad.net_name.empty()) ? rules->net_classes_for_net(pad.net_name)
                                                     : std::vector<std::string>{};
                if (!eval_custom_clearance_rules(pcb, rules, layer, net_name, td_classes,
                                                 pad.net_name, obs_classes, "Hole", "hole_clearance",
                                                 hfloor, dru_refusal)) {
                    return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
                }
                const double req = std::max({base_clr, hfloor, pe.local_clearance_um}) + opt.clearance_margin_um;
                if (boxes_within(pbox, pe.drill_bbox, req)) {
                    const double d = dist_shape_shape(poly, pe.drill_shape);
                    if (d < req - kEpsUm) {
                        return {false, TeardropSkipReason::ClearanceHole, req, d,
                                "hole " + pad.footprint_ref + ":" + pad.pad_number};
                    }
                }
            }
        }

        // 2. Foreign-net tracks (segments + routed arcs) on same layer.
        for (const auto& se : segs) {
            const KiCadSegment& seg = *se.seg;
            if (seg.layer != layer) continue;
            if (!net_name.empty() && seg.net_name == net_name) continue;
            double req = 0.0;
            if (!resolve_pair_clr(seg.net_name, "Track", 0.0, req)) {
                return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
            }
            if (!boxes_within(pbox, se.bbox, req)) continue;
            const double d = dist_shape_shape(poly, se.shape);
            if (d < req - kEpsUm) {
                return {false, TeardropSkipReason::ClearanceForeignTrack, req, d,
                        "foreign track on net " + seg.net_name};
            }
        }
        for (const auto& ra : routed_arcs) {
            if (ra.layer != layer) continue;
            if (!net_name.empty() && ra.net_name == net_name) continue;
            double req = 0.0;
            if (!resolve_pair_clr(ra.net_name, "Track", 0.0, req)) {
                return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
            }
            if (!boxes_within(pbox, ra.bbox, req)) continue;
            for (const auto& ch : ra.chords) {
                if (!boxes_within(pbox, ch.bbox, req)) continue;
                const double d = dist_shape_shape(poly, ch.shape);
                if (d < req - kEpsUm) {
                    return {false, TeardropSkipReason::ClearanceForeignTrack, req, d,
                            "foreign routed arc on net " + ra.net_name};
                }
            }
        }

        // 3. Foreign-net vias (copper on same layer, drill on all layers with scoped hole_clearance).
        for (const auto& ve : vias) {
            const KiCadVia& via = *ve.via;
            if (!net_name.empty() && via.net_name == net_name) continue;
            double req = 0.0;
            if (!resolve_pair_clr(via.net_name, "Via", 0.0, req)) {
                return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
            }
            if (via.spans_layer(layer) && boxes_within(pbox, ve.copper_bbox, req)) {
                const double d = dist_shape_shape(poly, ve.copper_shape);
                if (d < req - kEpsUm) {
                    return {false, TeardropSkipReason::ClearanceForeignVia, req, d,
                            "foreign via on net " + via.net_name};
                }
            }
            if (via.drill_um > 0.0) {
                double via_hole_clr = hole_clr;
                const std::vector<std::string> obs_classes =
                    (rules && !via.net_name.empty()) ? rules->net_classes_for_net(via.net_name)
                                                     : std::vector<std::string>{};
                if (!eval_custom_clearance_rules(pcb, rules, layer, net_name, td_classes,
                                                 via.net_name, obs_classes, "Hole", "hole_clearance",
                                                 via_hole_clr, dru_refusal)) {
                    return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
                }
                const double hreq = std::max(req, via_hole_clr + opt.clearance_margin_um);
                if (boxes_within(pbox, ve.drill_bbox, hreq)) {
                    const double d = dist_shape_shape(poly, ve.drill_shape);
                    if (d < hreq - kEpsUm) {
                        return {false, TeardropSkipReason::ClearanceHole, hreq, d,
                                "foreign via drill on net " + via.net_name};
                    }
                }
            }
        }

        // 4. Foreign-net filled zones, top-level keepouts, and footprint-nested keepout zones.
        for (const auto& z : pcb.zones) {
            const bool on_layer = std::find(z.layers.begin(), z.layers.end(), layer) != z.layers.end();
            if (z.is_keepout) {
                if (!on_layer || z.outline_um.size() < 3) continue;
                const Shape ksh = z.area();
                const double req = base_clr + opt.clearance_margin_um;
                if (boxes_within(pbox, ksh.bbox(), req)) {
                    const double d = dist_shape_shape(poly, ksh);
                    if (d < req - kEpsUm) {
                        return {false, TeardropSkipReason::ClearanceKeepout, req, d,
                                "keepout zone " + z.name};
                    }
                }
                continue;
            }
            if (!net_name.empty() && z.net_name == net_name) continue;
            double req = 0.0;
            if (!resolve_pair_clr(z.net_name, "Zone", z.clearance_um, req)) {
                return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
            }
            for (const auto& fp : z.filled_polygons) {
                if (fp.layer != layer || fp.pts_um.size() < 3) continue;
                if (!boxes_within(pbox, fp.bbox_um, req)) continue;
                const double d = dist_shape_shape(poly, Shape::polygon(fp.pts_um));
                if (d < req - kEpsUm) {
                    return {false, TeardropSkipReason::ClearanceForeignZone, req, d,
                            "foreign filled zone on net " + z.net_name};
                }
            }
        }
        for (const auto& fko : footprint_keepouts) {
            const bool on_layer = std::find(fko.layers.begin(), fko.layers.end(), layer) != fko.layers.end();
            if (!on_layer) continue;
            const double req = base_clr + opt.clearance_margin_um;
            if (boxes_within(pbox, fko.bbox, req)) {
                const double d = dist_shape_shape(poly, fko.shape);
                if (d < req - kEpsUm) {
                    return {false, TeardropSkipReason::ClearanceKeepout, req, d,
                            "footprint keepout zone " + fko.name};
                }
            }
        }

        // 5. Board outline (Edge.Cuts).
        const double req_edge = edge_clr + opt.clearance_margin_um;
        for (const auto& ec : edge_cuts) {
            if (!boxes_within(pbox, ec.bbox, req_edge)) continue;
            const double d = dist_shape_shape(poly, ec.shape);
            if (d < req_edge - kEpsUm) {
                return {false, TeardropSkipReason::ClearanceBoardEdge, req_edge, d,
                        "board outline Edge.Cuts"};
            }
        }

        // 6. Foreign / netless graphic copper on same layer.
        double req_gfx = 0.0;
        if (!resolve_pair_clr("", "Graphic", 0.0, req_gfx)) {
            return {false, TeardropSkipReason::UnsupportedCustomRule, 0.0, 0.0, dru_refusal};
        }
        for (const auto& gc : copper_graphics) {
            if (gc.layer != layer) continue;
            if (!boxes_within(pbox, gc.bbox, req_gfx)) continue;
            const double d = dist_shape_shape(poly, gc.shape);
            if (d < req_gfx - kEpsUm) {
                return {false, TeardropSkipReason::ClearanceGraphicCopper, req_gfx, d,
                        "copper graphic on " + gc.layer};
            }
        }

        return {true, TeardropSkipReason::InvalidGeometry, 0.0, 0.0, ""};
    }
};

// ---------------------------------------------------------------------------
// Continuation segment lookup when `allow_two_segments` is enabled
// ---------------------------------------------------------------------------

double find_continuation_length(const KiCadPcb& pcb, const KiCadSegment& first_seg,
                                Vec2 far_pt, Vec2 u, double tol_um) {
    double best = 0.0;
    for (const auto& seg : pcb.segments) {
        if (&seg == &first_seg) continue;
        if (seg.layer != first_seg.layer || seg.net_name != first_seg.net_name) continue;
        if (seg.width_um + 1.0 < first_seg.width_um) continue;  // never widen onto a narrower trace
        Vec2 other;
        if (norm(seg.start_um - far_pt) <= tol_um) {
            other = seg.end_um;
        } else if (norm(seg.end_um - far_pt) <= tol_um) {
            other = seg.start_um;
        } else {
            continue;
        }
        const Vec2 dv = other - far_pt;
        const double len = norm(dv);
        if (len <= 1.0) continue;
        const Vec2 u2 = dv * (1.0 / len);
        // Require nearly collinear continuation so the teardrop stays strictly on copper.
        if (dot(u, u2) >= 0.995) {
            best = std::max(best, len);
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Lossless S-expression splicing for pad / via `(teardrops ...)` blocks
// ---------------------------------------------------------------------------

struct BytePatch {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string replacement;
};

std::string apply_local_patches(std::string_view original, std::vector<BytePatch>& patches) {
    if (patches.empty()) return std::string(original);
    std::sort(patches.begin(), patches.end(), [](const BytePatch& a, const BytePatch& b) {
        return std::tie(a.start, a.end) < std::tie(b.start, b.end);
    });
    std::string out;
    out.reserve(original.size() + 256);
    std::size_t cursor = 0;
    for (const auto& p : patches) {
        if (p.start < cursor || p.end > original.size()) continue;
        out.append(original.substr(cursor, p.start - cursor));
        out.append(p.replacement);
        cursor = p.end;
    }
    out.append(original.substr(cursor));
    return out;
}

bool node_has_locked_yes(const KiCadSExpr& node) {
    for (std::size_t i = 1; i < node.size(); ++i) {
        const auto& ch = node.items[i];
        if (!ch.is_list && ch.atom == "locked") return true;
        if (ch.is_list && ch.head() == "locked") {
            if (ch.size() == 1) return true;
            if (ch.size() >= 2 && !ch.items[1].is_list && ch.items[1].atom == "yes") return true;
        }
    }
    return false;
}

std::string detect_line_indent(std::string_view raw, std::size_t pos) {
    std::size_t ls = pos;
    while (ls > 0 && raw[ls - 1] != '\n' && raw[ls - 1] != '\r') --ls;
    std::string ind;
    while (ls < pos && (raw[ls] == ' ' || raw[ls] == '\t')) {
        ind.push_back(raw[ls]);
        ++ls;
    }
    return ind;
}

std::string format_kicad_teardrop_params_inline(const TeardropOptions& opt) {
    std::ostringstream os;
    os << "(teardrops"
       << " (best_length_ratio " << format_clean_double(opt.best_length_ratio, 4) << ")"
       << " (max_length " << format_clean_double(opt.max_length_mm, 4) << ")"
       << " (best_width_ratio " << format_clean_double(opt.best_width_ratio, 4) << ")"
       << " (max_width " << format_clean_double(opt.max_width_mm, 4) << ")"
       << " (curved_edges " << (opt.curved_edges ? "yes" : "no") << ")"
       << " (filter_ratio " << format_clean_double(opt.filter_ratio, 4) << ")"
       << " (enabled yes)"
       << " (allow_two_segments " << (opt.allow_two_segments ? "yes" : "no") << ")"
       << " (prefer_zone_connections " << (opt.prefer_zone_connections ? "yes" : "no") << "))";
    return os.str();
}

bool build_teardrop_param_patch(const KiCadSExpr& target_node, std::size_t base_offset,
                                std::string_view raw_text, const TeardropOptions& opt,
                                std::string_view indent_step, std::string_view newline,
                                BytePatch& out_patch) {
    const std::string_view target_raw =
        raw_text.substr(target_node.byte_start, target_node.byte_end - target_node.byte_start);
    const bool target_multiline = (target_raw.find('\n') != std::string_view::npos);

    const auto* existing_td = target_node.find("teardrops");
    if (existing_td) {
        const std::string_view current = raw_text.substr(
            existing_td->byte_start, existing_td->byte_end - existing_td->byte_start);
        const bool existing_multiline = (current.find('\n') != std::string_view::npos);
        std::string desired;
        if (!existing_multiline) {
            desired = format_kicad_teardrop_params_inline(opt);
        } else {
            const std::string base_ind = detect_line_indent(raw_text, existing_td->byte_start);
            desired = format_kicad_teardrop_params(opt, base_ind, indent_step, newline);
            if (desired.size() >= base_ind.size() &&
                std::string_view(desired).substr(0, base_ind.size()) == base_ind) {
                desired.erase(0, base_ind.size());
            }
        }
        if (current == desired) return false;
        out_patch.start = existing_td->byte_start - base_offset;
        out_patch.end = existing_td->byte_end - base_offset;
        out_patch.replacement = std::move(desired);
        return true;
    }

    // Insert cleanly before `(uuid ...)` when present, else before closing `)`.
    const auto* uuid_node = target_node.find("uuid");
    const std::string node_ind = detect_line_indent(raw_text, target_node.byte_start);
    const std::string child_ind = node_ind + std::string(indent_step);
    const std::string formatted = format_kicad_teardrop_params(opt, child_ind, indent_step, newline);

    if (uuid_node) {
        std::size_t line_start = uuid_node->byte_start;
        while (line_start > target_node.byte_start &&
               (raw_text[line_start - 1] == ' ' || raw_text[line_start - 1] == '\t')) {
            --line_start;
        }
        const bool uuid_on_own_line =
            (line_start > target_node.byte_start &&
             (raw_text[line_start - 1] == '\n' || raw_text[line_start - 1] == '\r'));
        if (uuid_on_own_line) {
            out_patch.start = line_start - base_offset;
            out_patch.end = line_start - base_offset;
            out_patch.replacement = formatted + std::string(newline);
            return true;
        }
        // Single-line `(via ... (uuid ...))`: splice inline with single space.
        out_patch.start = uuid_node->byte_start - base_offset;
        out_patch.end = uuid_node->byte_start - base_offset;
        out_patch.replacement = format_kicad_teardrop_params_inline(opt) + " ";
        return true;
    }

    const std::size_t close_pos = target_node.byte_end > 0 ? target_node.byte_end - 1 : target_node.byte_end;
    out_patch.start = close_pos - base_offset;
    out_patch.end = close_pos - base_offset;
    if (target_multiline) {
        out_patch.replacement = std::string(newline) + formatted + std::string(newline) + node_ind;
    } else {
        out_patch.replacement = " " + format_kicad_teardrop_params_inline(opt);
    }
    return true;
}

// Project point `p` onto segment [a, b], returning parameter t in [0, 1].
double project_param_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 <= 1e-12) return 0.0;
    return std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
}

// Compute exact intersection parameters (t_ab, t_cd) if non-parallel segments intersect.
bool segment_intersection_params(Vec2 a, Vec2 b, Vec2 c, Vec2 d,
                                 double& out_t_ab, double& out_t_cd) {
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double denom = cross(r, s);
    if (std::abs(denom) <= 1e-12) return false;
    const Vec2 qp = c - a;
    const double t = cross(qp, s) / denom;
    const double u = cross(qp, r) / denom;
    if (t < -1e-6 || t > 1.0 + 1e-6 || u < -1e-6 || u > 1.0 + 1e-6) return false;
    out_t_ab = std::clamp(t, 0.0, 1.0);
    out_t_cd = std::clamp(u, 0.0, 1.0);
    return true;
}

// Shortest routed copper path length along `net_name` from `start_pad` to EACH pad in
// `target_pads`. Splits segments at same-layer T-junctions/crossings and via/pad contact
// projections, and attaches pads only on layers they occupy and physically touch.
std::vector<std::optional<double>> routed_copper_distances_to_pads(
    const KiCadPcb& pcb, std::string_view net_name,
    const KiCadPad& start_pad, const std::vector<const KiCadPad*>& target_pads) {
    std::vector<std::optional<double>> result(target_pads.size(), std::nullopt);
    const auto segs = pcb.segments_on_net(net_name);
    if (segs.empty() || target_pads.empty()) return result;
    const auto vias = pcb.vias_on_net(net_name);

    const Shape start_shape = start_pad.copper_shape_world();
    std::vector<Shape> target_shapes;
    target_shapes.reserve(target_pads.size());
    for (const auto* tp : target_pads) target_shapes.push_back(tp->copper_shape_world());

    // 1. Collect split parameters t in [0, 1] for every segment on this net.
    std::vector<std::vector<double>> seg_splits(segs.size());
    for (std::size_t i = 0; i < segs.size(); ++i) {
        seg_splits[i].push_back(0.0);
        seg_splits[i].push_back(1.0);
    }

    // 1a. Same-layer segment-segment crossings and endpoint-to-interior T-junctions.
    for (std::size_t i = 0; i < segs.size(); ++i) {
        const auto* si = segs[i];
        for (std::size_t j = i + 1; j < segs.size(); ++j) {
            const auto* sj = segs[j];
            if (si->layer != sj->layer) continue;
            const double touch = 0.5 * (si->width_um + sj->width_um) + kConnectTolUm;
            if (dist_segment_segment(si->start_um, si->end_um, sj->start_um, sj->end_um) > touch) {
                continue;
            }
            double ti = 0.0, tj = 0.0;
            if (segment_intersection_params(si->start_um, si->end_um, sj->start_um, sj->end_um, ti, tj)) {
                seg_splits[i].push_back(ti);
                seg_splits[j].push_back(tj);
            }
            // Endpoint-to-interior projections handle T-junctions and collinear overlaps.
            if (dist_point_segment(sj->start_um, si->start_um, si->end_um) <= touch) {
                seg_splits[i].push_back(project_param_on_segment(sj->start_um, si->start_um, si->end_um));
            }
            if (dist_point_segment(sj->end_um, si->start_um, si->end_um) <= touch) {
                seg_splits[i].push_back(project_param_on_segment(sj->end_um, si->start_um, si->end_um));
            }
            if (dist_point_segment(si->start_um, sj->start_um, sj->end_um) <= touch) {
                seg_splits[j].push_back(project_param_on_segment(si->start_um, sj->start_um, sj->end_um));
            }
            if (dist_point_segment(si->end_um, sj->start_um, sj->end_um) <= touch) {
                seg_splits[j].push_back(project_param_on_segment(si->end_um, sj->start_um, sj->end_um));
            }
        }
    }

    // 1b. Via center projections onto touching segments on spanned layers.
    for (const auto* via : vias) {
        const double via_r = 0.5 * via->size_um;
        for (std::size_t i = 0; i < segs.size(); ++i) {
            const auto* si = segs[i];
            if (!via->spans_layer(si->layer)) continue;
            const double touch = via_r + 0.5 * si->width_um + kConnectTolUm;
            if (dist_point_segment(via->position_um, si->start_um, si->end_um) <= touch) {
                seg_splits[i].push_back(project_param_on_segment(via->position_um, si->start_um, si->end_um));
            }
        }
    }

    // Collect all same-net plated through-hole pads so multi-layer PTH barrels act as layer transitions.
    std::vector<std::pair<const KiCadPad*, Shape>> same_net_pth_pads;
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (p.pad_type == "thru_hole" && p.net_name == net_name && p.copper_layers.size() >= 2) {
                same_net_pth_pads.emplace_back(&p, p.copper_shape_world());
            }
        }
    }

    // 1c. Start, target, and same-net PTH pad projections onto physically touching segments on matching layers.
    auto add_pad_splits = [&](const KiCadPad& pad, const Shape& psh) {
        for (std::size_t i = 0; i < segs.size(); ++i) {
            const auto* si = segs[i];
            if (!pad.on_layer(si->layer)) continue;
            const double touch = 0.5 * si->width_um + kConnectTolUm;
            if (dist_segment_shape(si->start_um, si->end_um, psh) > touch) continue;
            const double t = project_param_on_segment(pad.position_um, si->start_um, si->end_um);
            const Vec2 proj = si->start_um + (si->end_um - si->start_um) * t;
            if (dist_point_shape(proj, psh) <= touch) {
                seg_splits[i].push_back(t);
            }
        }
    };
    add_pad_splits(start_pad, start_shape);
    for (std::size_t ti = 0; ti < target_pads.size(); ++ti) {
        add_pad_splits(*target_pads[ti], target_shapes[ti]);
    }
    for (const auto& [pth_pad, pth_shape] : same_net_pth_pads) {
        add_pad_splits(*pth_pad, pth_shape);
    }

    // 2. Build deterministic graph from split sub-segments.
    struct NodeKey {
        std::string layer;
        long long x_um = 0;
        long long y_um = 0;
        bool operator<(const NodeKey& o) const {
            return std::tie(layer, x_um, y_um) < std::tie(o.layer, o.x_um, o.y_um);
        }
    };
    std::map<NodeKey, std::size_t> key_to_id;
    std::vector<Vec2> node_pos;
    std::vector<std::string> node_layer;
    std::vector<double> node_half_w;
    std::vector<std::vector<std::pair<std::size_t, double>>> adj;

    auto get_or_add = [&](const std::string& layer, Vec2 p, double half_w) -> std::size_t {
        NodeKey k{layer, static_cast<long long>(std::llround(p.x)), static_cast<long long>(std::llround(p.y))};
        auto it = key_to_id.find(k);
        if (it != key_to_id.end()) {
            node_half_w[it->second] = std::max(node_half_w[it->second], half_w);
            return it->second;
        }
        const std::size_t id = node_pos.size();
        key_to_id.emplace(std::move(k), id);
        node_pos.push_back(p);
        node_layer.push_back(layer);
        node_half_w.push_back(half_w);
        adj.emplace_back();
        return id;
    };

    for (std::size_t i = 0; i < segs.size(); ++i) {
        const auto* seg = segs[i];
        auto& ts = seg_splits[i];
        std::sort(ts.begin(), ts.end());
        const double half_w = 0.5 * seg->width_um;
        const Vec2 delta = seg->end_um - seg->start_um;
        std::size_t prev = get_or_add(seg->layer, seg->start_um, half_w);
        double prev_t = 0.0;
        for (std::size_t k = 1; k < ts.size(); ++k) {
            if (ts[k] - prev_t <= 1e-6 && k + 1 < ts.size()) continue;
            const Vec2 pt = seg->start_um + delta * ts[k];
            const std::size_t cur = get_or_add(seg->layer, pt, half_w);
            if (cur != prev) {
                const double w = norm(node_pos[cur] - node_pos[prev]);
                adj[prev].push_back({cur, w});
                adj[cur].push_back({prev, w});
                prev = cur;
            }
            prev_t = ts[k];
        }
    }

    // Connect distinct same-layer nodes that physically touch within copper half-widths + tol
    // (handles slightly offset T-junctions whose coordinates round 1-2 um apart).
    for (std::size_t u = 0; u < node_pos.size(); ++u) {
        for (std::size_t v = u + 1; v < node_pos.size(); ++v) {
            if (node_layer[u] != node_layer[v]) continue;
            const double touch = node_half_w[u] + node_half_w[v] + kConnectTolUm;
            const double d = norm(node_pos[u] - node_pos[v]);
            if (d <= touch) {
                adj[u].push_back({v, d});
                adj[v].push_back({u, d});
            }
        }
    }

    // 3. Connect layer transitions through vias and same-net plated through-hole pads.
    for (const auto* via : vias) {
        const double via_r = 0.5 * via->size_um;
        std::vector<std::size_t> via_nodes;
        for (const auto& l : via->span_layers) {
            via_nodes.push_back(get_or_add(l, via->position_um, via_r));
        }
        for (std::size_t id = 0; id < node_pos.size(); ++id) {
            if (!via->spans_layer(node_layer[id])) continue;
            const double touch = via_r + node_half_w[id] + kConnectTolUm;
            if (norm(node_pos[id] - via->position_um) <= touch) {
                via_nodes.push_back(id);
            }
        }
        std::sort(via_nodes.begin(), via_nodes.end());
        via_nodes.erase(std::unique(via_nodes.begin(), via_nodes.end()), via_nodes.end());
        for (std::size_t i = 1; i < via_nodes.size(); ++i) {
            const double d = norm(node_pos[via_nodes[i]] - node_pos[via_nodes[0]]);
            adj[via_nodes[0]].push_back({via_nodes[i], d});
            adj[via_nodes[i]].push_back({via_nodes[0], d});
        }
    }

    for (const auto& [pth_pad, pth_shape] : same_net_pth_pads) {
        const double pth_r = 0.5 * std::max(pth_pad->size_um.x, pth_pad->size_um.y);
        std::vector<std::size_t> pth_nodes;
        const std::size_t hub = get_or_add(pth_pad->copper_layers[0], pth_pad->position_um, pth_r);
        for (const auto& l : pth_pad->copper_layers) {
            pth_nodes.push_back(get_or_add(l, pth_pad->position_um, pth_r));
        }
        for (std::size_t id = 0; id < node_pos.size(); ++id) {
            if (!pth_pad->on_layer(node_layer[id])) continue;
            const double touch = node_half_w[id] + kConnectTolUm;
            if (dist_point_shape(node_pos[id], pth_shape) <= touch) {
                pth_nodes.push_back(id);
            }
        }
        std::sort(pth_nodes.begin(), pth_nodes.end());
        pth_nodes.erase(std::unique(pth_nodes.begin(), pth_nodes.end()), pth_nodes.end());
        for (const std::size_t nid : pth_nodes) {
            if (nid == hub) continue;
            const double d = norm(node_pos[nid] - pth_pad->position_um);
            adj[hub].push_back({nid, d});
            adj[nid].push_back({hub, d});
        }
    }

    // 4. Attach start pad and target pads strictly by matching layer AND physical copper contact.
    auto attach_pad_nodes = [&](const KiCadPad& pad, const Shape& psh)
        -> std::vector<std::pair<std::size_t, double>> {
        std::vector<std::pair<std::size_t, double>> hits;
        for (std::size_t id = 0; id < node_pos.size(); ++id) {
            if (!pad.on_layer(node_layer[id])) continue;
            const double touch = node_half_w[id] + kConnectTolUm;
            if (dist_point_shape(node_pos[id], psh) <= touch) {
                hits.push_back({id, norm(node_pos[id] - pad.position_um)});
            }
        }
        return hits;
    };

    const auto start_hits = attach_pad_nodes(start_pad, start_shape);
    if (start_hits.empty()) return result;

    std::vector<std::vector<std::pair<std::size_t, double>>> node_targets(node_pos.size());
    bool any_target_attached = false;
    for (std::size_t ti = 0; ti < target_pads.size(); ++ti) {
        const auto thits = attach_pad_nodes(*target_pads[ti], target_shapes[ti]);
        for (const auto& [nid, d] : thits) {
            node_targets[nid].push_back({ti, d});
            any_target_attached = true;
        }
    }
    if (!any_target_attached) return result;

    // 5. Deterministic Dijkstra yielding exact shortest routed copper path to EVERY target pad.
    constexpr double kInf = std::numeric_limits<double>::infinity();
    std::vector<double> dist(node_pos.size(), kInf);
    using QItem = std::pair<double, std::size_t>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    for (const auto& [nid, d] : start_hits) {
        if (d < dist[nid]) {
            dist[nid] = d;
            pq.push({d, nid});
        }
    }

    while (!pq.empty()) {
        const auto [du, u] = pq.top();
        pq.pop();
        if (du > dist[u] + 1e-9) continue;
        for (const auto& [ti, td] : node_targets[u]) {
            const double total = du + td;
            if (!result[ti].has_value() || total < *result[ti] - 1e-9) {
                result[ti] = total;
            }
        }
        for (const auto& [v, w] : adj[u]) {
            const double nd = du + w;
            if (nd < dist[v] - 1e-9) {
                dist[v] = nd;
                pq.push({nd, v});
            }
        }
    }

    return result;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public enum name helpers
// ---------------------------------------------------------------------------

namespace {
const std::map<std::string, bool TeardropOptions::*> switches = {
    {"curved_edges", &TeardropOptions::curved_edges},
    {"allow_two_segments", &TeardropOptions::allow_two_segments},
    {"prefer_zone_connections", &TeardropOptions::prefer_zone_connections},
    {"only_when_needed", &TeardropOptions::only_when_needed},
    {"td_onpadinzone", &TeardropOptions::td_onpadinzone},
    {"adjust_to_fit", &TeardropOptions::adjust_to_fit},
    {"asymmetric", &TeardropOptions::asymmetric}, {"force_fit", &TeardropOptions::force_fit},
    {"pads", &TeardropOptions::enable_pads}, {"vias", &TeardropOptions::enable_vias},
    {"smd", &TeardropOptions::enable_smd_pads}, {"pth", &TeardropOptions::enable_thru_hole_pads},
    {"npth", &TeardropOptions::enable_npth}, {"tees", &TeardropOptions::enable_tees},
    {"width_changes", &TeardropOptions::enable_width_changes},
    {"include_protected", &TeardropOptions::include_protected}
};
const std::map<std::string, double TeardropOptions::*> dimensions = {
    {"best_length_ratio", &TeardropOptions::best_length_ratio},
    {"best_width_ratio", &TeardropOptions::best_width_ratio},
    {"filter_ratio", &TeardropOptions::filter_ratio},
    {"min_width_mm", &TeardropOptions::min_width_mm}, {"max_width_mm", &TeardropOptions::max_width_mm},
    {"min_length_mm", &TeardropOptions::min_length_mm}, {"max_length_mm", &TeardropOptions::max_length_mm},
    {"length_mm", &TeardropOptions::length_mm}, {"width_mm", &TeardropOptions::width_mm}
};

TeardropOptions target_options(const TeardropOptions& opt, const KiCadDesignRules* rules,
                               const KiCadSExpr* target, const std::string& group) {
    auto result = opt;
    const auto assign = [&](const std::string& key, double value) {
        if (std::find(opt.explicit_keys.begin(), opt.explicit_keys.end(), key) != opt.explicit_keys.end()) return;
        if (auto it = dimensions.find(key); it != dimensions.end()) result.*it->second = value;
        if (auto it = switches.find(key); it != switches.end()) result.*it->second = value != 0;
    };
    if (rules) {
        const auto it = rules->teardrop_defaults.find(group);
        if (it != rules->teardrop_defaults.end())
            for (const auto& [key, value] : it->second) assign(key, value);
    }
    if (target) {
        for (const auto* key : {"best_length_ratio", "best_width_ratio", "filter_ratio", "max_width", "max_length"})
            if (const auto* v = target->find(key))
                assign(std::string(key).starts_with("max_") ? std::string(key) + "_mm" : key, v->number_at(1));
        for (const auto* key : {"curved_edges", "allow_two_segments", "prefer_zone_connections",
                                "only_when_needed", "td_onpadinzone"})
            if (const auto* v = target->find(key)) assign(key, v->atom_at(1) == "yes");
    }
    return result;
}

bool protected_signal(const TeardropOptions& opt, const KiCadDesignRules* rules,
                      const std::string& net, const std::vector<std::string>& classes) {
    if (opt.include_protected) return false;
    for (const auto& mask : opt.protected_nets)
        if (glob_match(mask, net)) return true;
    for (const auto& name : classes) {
        auto* nc = rules ? rules->find_net_class(name) : nullptr;
        if (nc && !nc->tuning_profile.empty()) return true;
        const auto upper = to_upper_ascii(name);
        for (const char* token : {"IMPEDANCE", "OHM", "DIFF", "MATCH", "HIGH SPEED", "HIGH_SPEED"})
            if (upper.find(token) != std::string::npos) return true;
    }
    // A rule can select nets with an expression. Fail closed when the scope is uncertain.
    if (rules)
        for (const auto& rule : rules->custom_rules)
            for (const auto& c : rule.constraints)
                if (c.kind == "length" || c.kind == "skew" || c.kind == "diff_pair_gap" ||
                    c.kind == "diff_pair_uncoupled" || c.kind == "impedance") return true;
    return false;
}
} // namespace

TeardropOptions parse_teardrop_options(std::string_view settings, TeardropOptions o) {
    static const std::map<std::string, std::string TeardropOptions::*> scopes = {
        {"net", &TeardropOptions::net}, {"net_class", &TeardropOptions::net_class},
        {"footprint", &TeardropOptions::footprint}, {"selected", &TeardropOptions::selected},
        {"layer", &TeardropOptions::layer}, {"via_type", &TeardropOptions::via_type},
        {"pad_shape", &TeardropOptions::pad_shape}
    };
    while (!settings.empty()) {
        const auto end = settings.find(',');
        const auto item = settings.substr(0, end);
        const auto eq = item.find('=');
        const std::string key(item.substr(0, eq));
        const std::string bad = "Invalid teardrop setting: " + key;
        if (eq == item.npos || eq + 1 == item.size() || end + 1 == settings.size())
            throw std::invalid_argument(bad);
        std::string value(item.substr(eq + 1));
        if (auto it = switches.find(key); it != switches.end()) {
            if (value == "true" || value == "yes") o.*it->second = true;
            else if (value == "false" || value == "no") o.*it->second = false;
            else throw std::invalid_argument(bad);
        } else if (auto d = dimensions.find(key); d != dimensions.end()) {
            const bool mil = key.ends_with("_mm") && value.ends_with("mil");
            if (mil) value.resize(value.size() - 3);
            else if (key.ends_with("_mm") && value.ends_with("mm")) value.resize(value.size() - 2);
            double v;
            if (!parse_number_strict(value, v) || v < 0 || v > 100000 || (key.ends_with("_ratio") && v > 1))
                throw std::invalid_argument(bad);
            o.*d->second = mil ? v * 0.0254 : v;
        } else if (auto s = scopes.find(key); s != scopes.end()) o.*s->second = value;
        else if (key == "protect") o.protected_nets.push_back(value);
        else if (key == "region") {
            Box b;
            char a, c, d;
            std::istringstream in(value);
            in.imbue(std::locale::classic());
            if (!(in >> b.x0 >> a >> b.y0 >> c >> b.x1 >> d >> b.y1) || !in.eof() ||
                a != ':' || c != ':' || d != ':' || b.empty()) throw std::invalid_argument(bad);
            o.region_um = Box{b.x0 * 1000, b.y0 * 1000, b.x1 * 1000, b.y1 * 1000};
        } else if (key == "style") {
            if (value == "Arc") o.style = TeardropStyle::Arc;
            else if (value == "Track") o.style = TeardropStyle::Track;
            else if (value == "Zone" || value == "SolidRegion") o.style = TeardropStyle::Zone;
            else throw std::invalid_argument(bad);
        } else if (key == "action") {
            if (value == "Add") o.action = TeardropAction::Add;
            else if (value == "Update") o.action = TeardropAction::Update;
            else if (value == "Remove") o.action = TeardropAction::Remove;
            else throw std::invalid_argument(bad);
        } else if (key == "sizing" && (value == "AbsoluteDimension" || value == "PercentageOfDiameter"))
            o.absolute = value == "AbsoluteDimension";
        else throw std::invalid_argument(bad);
        o.explicit_keys.push_back(key);
        if (end == settings.npos) break;
        settings.remove_prefix(end + 1);
    }
    if (o.min_width_mm > o.max_width_mm || o.min_length_mm > o.max_length_mm)
        throw std::invalid_argument("The minimum teardrop dimension exceeds the maximum.");
    return o;
}

const char* teardrop_anchor_kind_name(TeardropAnchorKind kind) {
    switch (kind) {
        case TeardropAnchorKind::Tee: return "tee";
        case TeardropAnchorKind::WidthChange: return "width_change";
        case TeardropAnchorKind::Pad: return "pad";
        case TeardropAnchorKind::Via: return "via";
    }
    return "pad";
}

const char* teardrop_skip_reason_name(TeardropSkipReason reason) {
    switch (reason) {
        case TeardropSkipReason::Disabled: return "disabled";
        case TeardropSkipReason::FilterRatio: return "filter_ratio";
        case TeardropSkipReason::TooShort: return "too_short";
        case TeardropSkipReason::ClearanceForeignPad: return "clearance_foreign_pad";
        case TeardropSkipReason::ClearanceForeignTrack: return "clearance_foreign_track";
        case TeardropSkipReason::ClearanceForeignVia: return "clearance_foreign_via";
        case TeardropSkipReason::ClearanceForeignZone: return "clearance_foreign_zone";
        case TeardropSkipReason::ClearanceHole: return "clearance_hole";
        case TeardropSkipReason::ClearanceKeepout: return "clearance_keepout";
        case TeardropSkipReason::ClearanceBoardEdge: return "clearance_board_edge";
        case TeardropSkipReason::ClearanceGraphicCopper: return "clearance_graphic_copper";
        case TeardropSkipReason::UnsupportedCustomRule: return "unsupported_custom_rule";
        case TeardropSkipReason::ExistingTeardrop: return "existing_teardrop";
        case TeardropSkipReason::InvalidGeometry: return "invalid_geometry";
    }
    return "invalid_geometry";
}

const char* drill_entity_kind_name(DrillEntityKind kind) {
    switch (kind) {
        case DrillEntityKind::PthPad: return "pth_pad";
        case DrillEntityKind::NpthPad: return "npth_pad";
        case DrillEntityKind::Via: return "via";
    }
    return "pth_pad";
}

const char* drill_limit_kind_name(DrillLimitKind kind) {
    switch (kind) {
        case DrillLimitKind::BelowMinDrill: return "min_drill";
        case DrillLimitKind::AboveMaxDrill: return "max_drill";
    }
    return "max_drill";
}

const char* decoupling_issue_kind_name(DecouplingIssueKind kind) {
    switch (kind) {
        case DecouplingIssueKind::NetUncoupled: return "net_uncoupled";
        case DecouplingIssueKind::DecouplingTooFar: return "decoupling_too_far";
    }
    return "net_uncoupled";
}

// ---------------------------------------------------------------------------
// 1. Native KiCad 8/9/10 Teardrop Generator
// ---------------------------------------------------------------------------

std::string format_kicad_teardrop_params(const TeardropOptions& opt,
                                         std::string_view base_indent,
                                         std::string_view indent_step,
                                         std::string_view newline) {
    const std::string bi(base_indent);
    const std::string ci = bi + std::string(indent_step);
    const std::string nl(newline);

    std::ostringstream os;
    os << bi << "(teardrops" << nl;
    os << ci << "(best_length_ratio " << format_clean_double(opt.best_length_ratio, 4) << ")" << nl;
    os << ci << "(max_length " << format_clean_double(opt.max_length_mm, 4) << ")" << nl;
    os << ci << "(best_width_ratio " << format_clean_double(opt.best_width_ratio, 4) << ")" << nl;
    os << ci << "(max_width " << format_clean_double(opt.max_width_mm, 4) << ")" << nl;
    os << ci << "(curved_edges " << (opt.curved_edges ? "yes" : "no") << ")" << nl;
    os << ci << "(filter_ratio " << format_clean_double(opt.filter_ratio, 4) << ")" << nl;
    os << ci << "(enabled yes)" << nl;
    os << ci << "(allow_two_segments " << (opt.allow_two_segments ? "yes" : "no") << ")" << nl;
    os << ci << "(prefer_zone_connections " << (opt.prefer_zone_connections ? "yes" : "no") << ")" << nl;
    os << bi << ")";
    return os.str();
}

std::string format_kicad_teardrop_zone(const GeneratedTeardrop& td,
                                       bool uses_named_nets,
                                       int net_id,
                                       int priority,
                                       std::string_view indent,
                                       std::string_view newline) {
    const std::string ind(indent);
    const std::string ind2 = ind + ind;
    const std::string ind3 = ind2 + ind;
    const std::string ind4 = ind3 + ind;
    const std::string nl(newline);
    const int emit_net_id = (net_id >= 0) ? net_id : std::max(0, td.net_id);
    const std::string uuid = td.zone_uuid.empty()
                                 ? deterministic_zone_uuid(td.net_name, "teardrop|" + td.layer, 0)
                                 : td.zone_uuid;

    const bool track = td.anchor_kind == TeardropAnchorKind::Tee || td.anchor_kind == TeardropAnchorKind::WidthChange;
    auto emit_pts = [&](std::ostringstream& os, bool outline) {
        os << ind3 << "(pts" << nl;
        if (outline && !td.sides.empty()) {
            const auto xy = [](Vec2 p) { return format_mm(p.x) + " " + format_mm(p.y); };
            os << ind4 << "(xy " << xy(td.anchor_pos_um) << ")" << nl;
            for (const auto& side : td.sides)
                os << ind4 << "(arc (start " << xy(side.start_um) << ") (mid " << xy(side.mid_um)
                   << ") (end " << xy(side.end_um) << "))" << nl;
        } else for (std::size_t i = 0; i < td.polygon_um.size(); ++i) {
            if (i % 4 == 0) os << ind4;
            else os << " ";
            os << "(xy " << format_mm(td.polygon_um[i].x) << " " << format_mm(td.polygon_um[i].y) << ")";
            if (i % 4 == 3 || i + 1 == td.polygon_um.size()) os << nl;
        }
        os << ind3 << ")" << nl;
    };

    std::ostringstream os;
    os << ind << "(zone" << nl;
    if (uses_named_nets) {
        os << ind2 << "(net " << quote_kicad_string(td.net_name) << ")" << nl;
    } else {
        os << ind2 << "(net " << emit_net_id << ")" << nl;
        os << ind2 << "(net_name " << quote_kicad_string(td.net_name) << ")" << nl;
    }
    os << ind2 << "(layer " << quote_kicad_string(td.layer) << ")" << nl;
    os << ind2 << "(uuid " << quote_kicad_string(uuid) << ")" << nl;
    os << ind2 << (track ? "(name \"$teardrop_trackend$\")" : "(name \"$teardrop_padvia$\")") << nl;
    os << ind2 << "(hatch none 0.1)" << nl;
    os << ind2 << "(priority " << priority << ")" << nl;
    os << ind2 << "(attr" << nl;
    os << ind3 << "(teardrop" << nl;
    os << ind4 << (track ? "(type trackend)" : "(type padvia)") << nl;
    os << ind3 << ")" << nl;
    os << ind2 << ")" << nl;
    os << ind2 << "(connect_pads yes" << nl;
    os << ind3 << "(clearance 0)" << nl;
    os << ind2 << ")" << nl;
    os << ind2 << "(min_thickness 0.0254)" << nl;
    os << ind2 << "(filled_areas_thickness no)" << nl;
    os << ind2 << "(fill yes" << nl;
    os << ind3 << "(island_removal_mode 1)" << nl;
    os << ind2 << ")" << nl;
    os << ind2 << "(polygon" << nl;
    emit_pts(os, true);
    os << ind2 << ")" << nl;
    os << ind2 << "(filled_polygon" << nl;
    os << ind3 << "(layer " << quote_kicad_string(td.layer) << ")" << nl;
    emit_pts(os, false);
    os << ind2 << ")" << nl;
    os << ind << ")";
    return os.str();
}

TeardropPlanResult plan_teardrops(const KiCadPcb& pcb,
                                  const TeardropOptions& opt,
                                  const KiCadDesignRules* rules) {
    TeardropPlanResult res;
    res.options = opt;
    auto options = opt;
    for (const auto& pair : discover_diff_pairs_by_name(pcb)) {
        options.protected_nets.push_back(pair.net_p);
        options.protected_nets.push_back(pair.net_n);
    }
    if (!opt.emit_zones) {
        return res;
    }

    ClearanceContext clr_ctx(pcb, opt, rules);
    res.notes = clr_ctx.outline_notes;

    auto record_skip = [&](TeardropAnchorKind kind, const std::string& fp_ref,
                           const std::string& pad_num, const std::string& anchor_uuid,
                           const std::string& net_name, const std::string& layer,
                           Vec2 anchor_pos, TeardropSkipReason reason,
                           double req_um = 0.0, double obs_um = 0.0,
                           std::string detail = {}) {
        switch (reason) {
            case TeardropSkipReason::Disabled: ++res.skipped_disabled; break;
            case TeardropSkipReason::FilterRatio: ++res.skipped_by_filter_ratio; break;
            case TeardropSkipReason::TooShort: ++res.skipped_too_short; break;
            case TeardropSkipReason::ExistingTeardrop: ++res.skipped_existing; break;
            case TeardropSkipReason::ClearanceForeignPad:
            case TeardropSkipReason::ClearanceForeignTrack:
            case TeardropSkipReason::ClearanceForeignVia:
            case TeardropSkipReason::ClearanceForeignZone:
            case TeardropSkipReason::ClearanceHole:
            case TeardropSkipReason::ClearanceKeepout:
            case TeardropSkipReason::ClearanceBoardEdge:
            case TeardropSkipReason::ClearanceGraphicCopper:
            case TeardropSkipReason::UnsupportedCustomRule:
                ++res.skipped_for_clearance;
                break;
            case TeardropSkipReason::InvalidGeometry:
                break;
        }
        res.skipped.push_back({kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                               anchor_pos, reason, req_um, obs_um, std::move(detail)});
    };

    // Index segments by (layer, net_name) deterministically.
    struct LayerNetKey {
        std::string layer;
        std::string net_name;
        bool operator<(const LayerNetKey& o) const {
            return std::tie(layer, net_name) < std::tie(o.layer, o.net_name);
        }
    };
    std::map<LayerNetKey, std::vector<const KiCadSegment*>> segs_by_ln;
    for (const auto& seg : pcb.segments) {
        if (seg.net_name.empty() || seg.layer.empty() || seg.width_um <= 0.0) continue;
        segs_by_ln[{seg.layer, seg.net_name}].push_back(&seg);
    }

    std::map<const KiCadSegment*, const KiCadArc*> arcs;
    for (const auto& arc : pcb.arcs) {
        arcs.emplace(&arc, &arc);
        segs_by_ln[{arc.layer, arc.net_name}].push_back(&arc);
    }

    auto evaluate_junction = [&](TeardropAnchorKind kind, const std::string& fp_ref,
                                 const std::string& pad_num, const std::string& anchor_uuid,
                                 const std::string& net_name, int net_id,
                                 const std::string& layer, Vec2 anchor_pt,
                                 double diam_perp_um, double radius_along_um,
                                 const KiCadSegment& seg, Vec2 far_pt, bool enabled,
                                 const KiCadSExpr* target, const std::string& group, std::size_t source_offset) {
        ++res.junctions_evaluated;
        const auto classes = rules ? rules->net_classes_for_net(net_name) : std::vector<std::string>{};
        const auto* block = target ? target->find("teardrops") : nullptr;
        const auto* flag = block ? block->find("enabled") : nullptr;
        const auto opt = target_options(options, rules, block, group);
        enabled &= (!flag || flag->atom_at(1) != "no") &&
                   (opt.net.empty() || glob_match(opt.net, net_name)) &&
                   net_class_list_matches(opt.net_class, classes) &&
                   layer_pattern_matches(pcb, opt.layer, layer) &&
                   (opt.footprint.empty() || (!fp_ref.empty() && glob_match(opt.footprint, fp_ref))) &&
                   (opt.selected.empty() || opt.selected == anchor_uuid || opt.selected == seg.uuid) &&
                   (!opt.region_um || opt.region_um->contains(anchor_pt)) &&
                   !protected_signal(opt, rules, net_name, classes);
        if (enabled && opt.prefer_zone_connections && !opt.td_onpadinzone) {
            for (const auto& zone : pcb.zones) {
                if (zone.is_keepout || zone.net_name != net_name || !zone.on_layer(layer) ||
                    zone_is_teardrop(pcb, zone) || zone.connect_pads_mode == "no") continue;
                bool inside = zone.filled_polygons.empty() && zone.contains(anchor_pt);
                for (const auto& fill : zone.filled_polygons)
                    inside |= fill.layer == layer && point_in_polygon(anchor_pt, fill.pts_um);
                if (inside) {
                    record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer, anchor_pt,
                                TeardropSkipReason::Disabled, 0, 0, "same-net zone connection");
                    return;
                }
            }
        }

        if (!enabled) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::Disabled, 0.0, 0.0, "target toggle disabled");
            return;
        }

        const Vec2 dv = far_pt - anchor_pt;
        const KiCadArc* arc = arcs.contains(&seg) ? arcs.at(&seg) : nullptr;
        const double seg_len = arc ? arc->length_um() : norm(dv);
        if (seg_len <= 1.0 || norm(dv) <= 1) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::TooShort, 0.0, 0.0, "zero-length segment");
            return;
        }
        const Vec2 u = dv * (1.0 / norm(dv));
        std::optional<std::size_t> replace;
        if (opt.action != TeardropAction::Add) {
            for (const auto& zone : pcb.zones) {
                if (!zone_is_teardrop(pcb, zone) || zone.net_name != net_name || !zone.on_layer(layer) ||
                    zone.outline_um.empty() || norm(zone.outline_um.front() - anchor_pt) > kConnectTolUm) continue;
                const auto& node = pcb.root.items[zone.top_level_index];
                if (node_has_locked_yes(node) || zone.layers.size() != 1) continue;
                Vec2 direction{};
                for (auto point : zone.outline_um) direction = direction + (point - anchor_pt);
                if (dot(direction, u) > 0.7 * norm(direction)) {
                    replace = zone.top_level_index;
                    break;
                }
            }
            if (!replace) return;
            if (opt.action == TeardropAction::Remove) {
                res.removed_zones.push_back(*replace);
                return;
            }
        }
        if (diam_perp_um <= 1.0 || (opt.only_when_needed && seg.width_um / diam_perp_um >= opt.filter_ratio)) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::FilterRatio, 0.0, 0.0,
                        "track width ratio >= filter_ratio");
            return;
        }

        const double max_w = std::max(0.0, opt.max_width_mm) * 1000.0;
        const double width = opt.absolute ? opt.width_mm * 1000 : diam_perp_um * opt.best_width_ratio;
        const double desired_base_w = std::min({std::max(width, opt.min_width_mm * 1000), max_w, diam_perp_um * 0.96});
        if (desired_base_w <= seg.width_um + 2.0 || desired_base_w < opt.min_width_mm * 1000) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::FilterRatio, 0.0, 0.0,
                        "base width does not exceed track width");
            return;
        }

        const double max_l = std::max(0.0, opt.max_length_mm) * 1000.0;
        const double requested = opt.absolute ? opt.length_mm * 1000 : diam_perp_um * opt.best_length_ratio;
        const double desired_protrusion = std::min(std::max(requested, opt.min_length_mm * 1000), max_l);
        if (desired_protrusion <= 10.0) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::TooShort, 0.0, 0.0, "desired length <= 10 um");
            return;
        }

        double avail_len = seg_len;
        bool used_two = false;
        const double desired_total = radius_along_um + desired_protrusion;
        if (!arc && avail_len < desired_total && opt.allow_two_segments) {
            const double cont = find_continuation_length(pcb, seg, far_pt, u, kConnectTolUm);
            if (cont > 1.0) {
                avail_len += cont;
                used_two = true;
            }
        }

        const double total_len = std::min(desired_total, avail_len);
        const double actual_protrusion = total_len - radius_along_um;
        if (actual_protrusion < std::max(15.0, opt.min_length_mm * 1000)) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::TooShort, 0.0, 0.0,
                        "segment too short past anchor boundary");
            return;
        }

        if (!replace && clr_ctx.has_existing_teardrop_at(layer, net_name, anchor_pt, anchor_pt + u * total_len)) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::ExistingTeardrop, 0.0, 0.0,
                        "teardrop zone already present at junction");
            return;
        }

        GeneratedTeardrop td;
        td.anchor_pos_um = anchor_pt;
        td.track_width_um = seg.width_um;
        td.source_offset = source_offset;
        td.curved = opt.style == TeardropStyle::Arc || (opt.style == TeardropStyle::Zone && opt.curved_edges);
        ClearanceContext::CheckOutcome check;
        auto try_fit = [&](double scale, int side) {
            const double length = std::max(opt.min_length_mm * 1000, actual_protrusion * scale);
            if (length < 15 || length > actual_protrusion) return false;
            const double along = radius_along_um + length;
            td.tip_pos_um = anchor_pt + u * along;
            if (arc) {
                const double fraction = along / seg_len;
                td.tip_pos_um = arc->point_at(norm(anchor_pt - arc->start_um) < norm(anchor_pt - arc->end_um)
                                               ? fraction : 1 - fraction);
            }
            td.length_um = norm(td.tip_pos_um - anchor_pt);
            if (td.length_um <= radius_along_um) return false;
            const auto axis = (td.tip_pos_um - anchor_pt) * (1 / td.length_um);
            const double reduced = std::max(opt.min_width_mm * 1000,
                                            seg.width_um + (desired_base_w - seg.width_um) * scale);
            const double left = side < 0 ? desired_base_w : reduced;
            const double right = side > 0 ? desired_base_w : reduced;
            td.base_width_um = (left + right) / 2;
            td.shrunk = scale < 1;
            td.asymmetric = left != right;
            if (opt.style == TeardropStyle::Zone) {
                td.polygon_um = build_teardrop_polygon(anchor_pt, axis, std::max(left, right), seg.width_um,
                                                       td.length_um, opt.curved_edges, opt.curved_edge_steps);
                if (td.asymmetric) {
                    const Vec2 n{-axis.y, axis.x};
                    for (auto& point : td.polygon_um) {
                        const double y = dot(point - anchor_pt, n);
                        if (y * side > 0 && std::abs(y) > seg.width_um / 2)
                            point = point - n * ((std::abs(y) - seg.width_um / 2) * side *
                                                 (desired_base_w - reduced) / (desired_base_w - seg.width_um));
                    }
                }
            } else if (!make_flanks(td, axis, left, right, opt)) return false;
            if (td.polygon_um.size() < 4) return false;
            const auto shape = Shape::polygon(td.polygon_um);
            check = clr_ctx.check_polygon(shape, shape.bbox(), layer, net_name, res.generated);
            return check.ok;
        };
        bool fit = try_fit(1, 0);
        const int steps = opt.force_fit ? 32 : opt.adjust_to_fit ? 8 : 1;
        for (int i = steps - 1; !fit && i > 0; --i) {
            const double scale = static_cast<double>(i) / steps;
            fit = (opt.asymmetric && (try_fit(scale, 1) || try_fit(scale, -1))) || try_fit(scale, 0);
        }
        if (!fit) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, check.reason, check.required_um, check.observed_um, check.detail);
            return;
        }
        if (replace) res.removed_zones.push_back(*replace);
        const auto tip_pos = td.tip_pos_um;
        // Deterministic RFC-4122 UUIDv5 keyed on junction geometry and net/layer identity.
        std::ostringstream key;
        key << "teardrop|" << layer << "|" << teardrop_anchor_kind_name(kind) << "|"
            << fp_ref << ":" << pad_num << "|"
            << format_mm(anchor_pt.x) << "," << format_mm(anchor_pt.y) << "|"
            << format_mm(tip_pos.x) << "," << format_mm(tip_pos.y);

        td.anchor_kind = kind;
        td.footprint_ref = fp_ref;
        td.pad_number = pad_num;
        td.anchor_uuid = anchor_uuid;
        td.zone_uuid = deterministic_zone_uuid(net_name, key.str(), 0);
        td.net_name = net_name;
        td.net_id = net_id;
        td.layer = layer;
        td.anchor_pos_um = anchor_pt;
        td.used_two_segments = used_two;
        res.generated.push_back(std::move(td));
        ++res.teardrops_generated;
        if (kind == TeardropAnchorKind::Pad) ++res.pad_teardrops_generated;
        else if (kind == TeardropAnchorKind::Via) ++res.via_teardrops_generated;
    };

    // 1. Evaluate all pad-to-track junctions.
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty() || (pad.pad_type == "np_thru_hole" && !opt.enable_npth)) continue;
            const KiCadSExpr* node = nullptr;
            for (const auto* pad_node : pcb.root.items[fp.top_level_index].find_all("pad"))
                if (pad_node->byte_start == pad.byte_start && pcb.uses_named_nets) node = pad_node;
            const bool is_pth = (pad.pad_type == "thru_hole");
            const bool is_smd = (pad.pad_type == "smd" || pad.pad_type == "connect");
            const bool pad_enabled = opt.enable_pads && !fp.locked && !pad.locked &&
                                     (opt.pad_shape.empty() || opt.pad_shape == pad.pad_shape) &&
                                     ((is_pth && opt.enable_thru_hole_pads) ||
                                      (is_smd && opt.enable_smd_pads) ||
                                      (!is_pth && !is_smd));
            const Shape pad_shape = pad.copper_shape_world();
            const Box pad_box = pad_shape.bbox().inflated(kConnectTolUm);

            for (const auto& layer : pad.copper_layers) {
                const auto it = segs_by_ln.find({layer, pad.net_name});
                if (it == segs_by_ln.end()) continue;
                for (const auto* seg : it->second) {
                    const bool s_in = pad_box.contains(seg->start_um) &&
                                      dist_point_shape(seg->start_um, pad_shape) <= kConnectTolUm;
                    const bool e_in = pad_box.contains(seg->end_um) &&
                                      dist_point_shape(seg->end_um, pad_shape) <= kConnectTolUm;
                    if (s_in == e_in) continue;  // both inside or both outside
                    const Vec2 anchor_pt = s_in ? seg->start_um : seg->end_um;
                    const Vec2 far_pt = s_in ? seg->end_um : seg->start_um;
                    const Vec2 dv = far_pt - anchor_pt;
                    const double len = norm(dv);
                    if (len <= 1.0) continue;
                    const Vec2 u = dv * (1.0 / len);

                    double diam_perp = 0.0;
                    double rad_along = 0.0;
                    if (!pad_anchor_metrics(pad, anchor_pt, u, diam_perp, rad_along)) continue;

                    evaluate_junction(TeardropAnchorKind::Pad, fp.reference, pad.pad_number, pad.uuid,
                                      pad.net_name, pad.net_id, layer, anchor_pt,
                                      diam_perp, rad_along, *seg, far_pt, pad_enabled, node,
                                      pad.pad_shape == "circle" ? "td_round_shape" : "td_rect_shape", pad.byte_start);
                }
            }
        }
    }

    // 2. Evaluate all via-to-track junctions.
    for (const auto& via : pcb.vias) {
        if (via.net_name.empty() || via.size_um <= 1.0) continue;
        const double via_r = 0.5 * via.size_um;
        const double attach_tol = std::max(kConnectTolUm, via_r * 0.5);

        for (const auto& layer : via.span_layers) {
            const auto it = segs_by_ln.find({layer, via.net_name});
            if (it == segs_by_ln.end()) continue;
            for (const auto* seg : it->second) {
                const double ds = norm(seg->start_um - via.position_um);
                const double de = norm(seg->end_um - via.position_um);
                const bool s_in = ds <= attach_tol;
                const bool e_in = de <= attach_tol;
                if (s_in == e_in) continue;
                const Vec2 far_pt = s_in ? seg->end_um : seg->start_um;
                if (norm(far_pt - via.position_um) <= via_r + 1.0) continue;

                evaluate_junction(TeardropAnchorKind::Via, "", "", via.uuid,
                                  via.net_name, via.net_id, layer, via.position_um,
                                  via.size_um, via_r, *seg, far_pt,
                                  opt.enable_vias && !via.locked && (opt.via_type.empty() || opt.via_type == via.via_type ||
                                  (opt.via_type == "blind_buried" && (via.via_type == "blind" || via.via_type == "buried"))),
                                  &pcb.root.items[via.top_level_index], "td_round_shape", via.byte_start);
            }
        }
    }

    // An endpoint on a transverse span is a tee. Two opposite half-spans also form a tee.
    for (const auto& [ln, entries] : segs_by_ln) {
        for (const auto* branch : entries) {
            if (branch->length_um() < 1 || arcs.contains(branch)) continue;
            for (const auto end : {false, true}) {
                const auto p = end ? branch->end_um : branch->start_um;
                const auto far = end ? branch->start_um : branch->end_um;
                const auto axis = (far - p) * (1 / branch->length_um());
                double plus = 0, minus = 0, wide = 0;
                for (const auto* other : entries) {
                    if (branch == other || arcs.contains(other) || other->length_um() < 1) continue;
                    const auto a = other->start_um - p, b = other->end_um - p;
                    const double along = dot((b - a) * (1 / other->length_um()), axis);
                    if (std::abs(along) < 0.01 && dist_point_segment(p, other->start_um, other->end_um) < 1) {
                        const Vec2 n{-axis.y, axis.x};
                        plus = std::max({plus, dot(n, a), dot(n, b)});
                        minus = std::max({minus, -dot(n, a), -dot(n, b)});
                    } else if (std::abs(along) > 0.999 && std::min(norm(a), norm(b)) < 1 &&
                               dot(a + b, axis) < 0) wide = std::max(wide, other->width_um);
                }
                const double span = std::min({plus, minus, branch->width_um * 2});
                const bool tee = span > branch->width_um;
                if (!tee && wide <= branch->width_um) continue;
                const double diameter = tee ? 2 * span : wide;
                evaluate_junction(tee ? TeardropAnchorKind::Tee : TeardropAnchorKind::WidthChange,
                                  "", "", branch->uuid, ln.net_name, branch->net_id, ln.layer, p,
                                  diameter, diameter / 2, *branch, far,
                                  tee ? options.enable_tees : options.enable_width_changes,
                                  nullptr, "td_track_end", 0);
            }
        }
    }

    std::sort(res.removed_zones.begin(), res.removed_zones.end());
    res.removed_zones.erase(std::unique(res.removed_zones.begin(), res.removed_zones.end()), res.removed_zones.end());

    // Deterministic canonical ordering across platforms/runs.
    std::sort(res.generated.begin(), res.generated.end(),
              [](const GeneratedTeardrop& a, const GeneratedTeardrop& b) {
                  return std::tie(a.layer, a.net_name, a.anchor_kind, a.footprint_ref, a.pad_number,
                                  a.anchor_pos_um.x, a.anchor_pos_um.y, a.tip_pos_um.x, a.tip_pos_um.y) <
                         std::tie(b.layer, b.net_name, b.anchor_kind, b.footprint_ref, b.pad_number,
                                  b.anchor_pos_um.x, b.anchor_pos_um.y, b.tip_pos_um.x, b.tip_pos_um.y);
              });
    std::sort(res.skipped.begin(), res.skipped.end(),
              [](const SkippedTeardropJunction& a, const SkippedTeardropJunction& b) {
                  return std::tie(a.layer, a.net_name, a.anchor_kind, a.footprint_ref, a.pad_number,
                                  a.anchor_pos_um.x, a.anchor_pos_um.y, a.reason) <
                         std::tie(b.layer, b.net_name, b.anchor_kind, b.footprint_ref, b.pad_number,
                                  b.anchor_pos_um.x, b.anchor_pos_um.y, b.reason);
              });

    return res;
}

std::string apply_teardrops_to_pcb_text(const KiCadPcb& pcb,
                                        const TeardropOptions& opt,
                                        const KiCadDesignRules* rules,
                                        TeardropPlanResult* out_plan) {
    TeardropPlanResult plan;
    auto edits = teardrop_edits(pcb, opt, rules, plan);
    if (out_plan) *out_plan = std::move(plan);
    return pcb.write_with_edits(edits);
}

KiCadEditSet teardrop_edits(const KiCadPcb& pcb, const TeardropOptions& opt,
                            const KiCadDesignRules* rules, TeardropPlanResult& plan) {
    plan = plan_teardrops(pcb, opt, rules);
    KiCadEditSet edits;
    edits.remove_top_level_indices = plan.removed_zones;
    std::set<std::size_t> affected;
    for (const auto& td : plan.generated) affected.insert(td.source_offset);

    // 1. Optional lossless pad & via `(teardrops ...)` parameter emission/update on unlocked elements.
    if (opt.emit_pad_via_params) {
        if (opt.enable_pads) {
            for (const auto& fp : pcb.footprints) {
                if (fp.locked) continue;  // preserve locked footprints verbatim
                if (fp.top_level_index == 0 || fp.top_level_index >= pcb.root.size()) continue;
                const auto& fp_node = pcb.root.items[fp.top_level_index];
                if (node_has_locked_yes(fp_node)) continue;

                std::vector<BytePatch> local_patches;
                for (const auto* padn : fp_node.find_all("pad")) {
                    if (padn->size() < 4 || !affected.contains(padn->byte_start) || padn->find("teardrops")) continue;
                    const std::string& ptype = padn->atom_at(2);
                    if (ptype == "np_thru_hole") continue;
                    const bool is_pth = (ptype == "thru_hole");
                    const bool is_smd = (ptype == "smd" || ptype == "connect");
                    if (is_pth && !opt.enable_thru_hole_pads) continue;
                    if (is_smd && !opt.enable_smd_pads) continue;
                    if (node_has_locked_yes(*padn)) continue;

                    BytePatch patch;
                    if (build_teardrop_param_patch(*padn, fp_node.byte_start, pcb.raw_text,
                                                   opt, pcb.indent, pcb.newline, patch)) {
                        local_patches.push_back(std::move(patch));
                        ++plan.pad_param_blocks_updated;
                    }
                }
                if (!local_patches.empty()) {
                    const std::string_view fp_raw = std::string_view(pcb.raw_text)
                        .substr(fp_node.byte_start, fp_node.byte_end - fp_node.byte_start);
                    edits.replace_top_level_raw.emplace_back(
                        fp.top_level_index, apply_local_patches(fp_raw, local_patches));
                }
            }
        }

        if (opt.enable_vias) {
            for (const auto& via : pcb.vias) {
                if (via.locked || !affected.contains(via.byte_start)) continue;
                if (via.top_level_index == 0 || via.top_level_index >= pcb.root.size()) continue;
                const auto& via_node = pcb.root.items[via.top_level_index];
                if (node_has_locked_yes(via_node) || via_node.find("teardrops")) continue;

                BytePatch patch;
                if (build_teardrop_param_patch(via_node, via_node.byte_start, pcb.raw_text,
                                               opt, pcb.indent, pcb.newline, patch)) {
                    const std::string_view via_raw = std::string_view(pcb.raw_text)
                        .substr(via_node.byte_start, via_node.byte_end - via_node.byte_start);
                    std::vector<BytePatch> one{std::move(patch)};
                    edits.replace_top_level_raw.emplace_back(
                        via.top_level_index, apply_local_patches(via_raw, one));
                    ++plan.via_param_blocks_updated;
                }
            }
        }
    }

    // 2. Append clearance-verified native KiCad teardrop zones.
    if (opt.emit_zones) {
        int next_priority = 30001;
        for (const auto& td : plan.generated) {
            int nid = td.net_id;
            if (const auto* n = pcb.find_net(td.net_name)) nid = n->id;
            edits.append_raw_elements.push_back(format_kicad_teardrop_zone(
                td, pcb.uses_named_nets, nid, next_priority, pcb.indent, pcb.newline));
            ++next_priority;
        }
    }

    return edits;
}

// ---------------------------------------------------------------------------
// 2. Manufacturing `fab-rules.max-drill` & `min-drill` Audit
// ---------------------------------------------------------------------------

namespace {

// For a partial span, include both end foils and all material between them.
// An absent layer thickness must not make a hole appear easier to plate.
std::optional<double> via_depth_um(const KiCadStackup& stack,
                                   const std::vector<std::string>& layers, const KiCadVia& via) {
    if (!stack.has_stackup) return std::nullopt;
    const auto index = [&](const std::string& name) {
        return static_cast<int>(std::find(layers.begin(), layers.end(), name) - layers.begin());
    };
    const LayerSpan span = normalize_span(index(via.start_layer), index(via.end_layer));
    const int count = static_cast<int>(layers.size());
    if (!span.valid(count) || span.from == span.to) return std::nullopt;
    if (span.is_full_through(count)) return stack.board_thickness_um;

    double depth = 0.0;
    for (int i = span.from; i <= span.to; ++i) {
        const auto* copper = stack.find_copper(layers[i]);
        if (!copper || !(copper->thickness_um.value_or(0) > 0)) return std::nullopt;
        depth += *copper->thickness_um;
        if (i == span.to) break;
        const auto gap = stack.dielectrics_between(layers[i], layers[i + 1]);
        if (gap.empty()) return std::nullopt;
        for (const auto* dielectric : gap) {
            if (!(dielectric->thickness_um.value_or(0) > 0)) return std::nullopt;
            depth += *dielectric->thickness_um;
        }
    }
    return depth;
}

}  // namespace

FabDrillAuditReport audit_fab_drills(const KiCadPcb& pcb,
                                     const FabDrillAuditOptions& opt) {
    FabDrillAuditReport rep;
    rep.options = opt;

    double min_seen = std::numeric_limits<double>::infinity();
    double max_seen = 0.0;

    auto observe_drill = [&](double d_min, double d_max) {
        if (d_min > 0.0) min_seen = std::min(min_seen, d_min);
        if (d_max > 0.0) max_seen = std::max(max_seen, d_max);
    };

    const auto layers = pcb.copper_layer_names();

    auto check_limits = [&](DrillEntityKind kind, const std::string& fp_ref,
                            const std::string& pad_num, const std::string& net_name,
                            const std::string& uuid, Vec2 pos,
                            double d_primary, double d_secondary, std::optional<double> depth,
                            const std::string& layer_span, const std::string& object_id) {
        const double d_min = (d_secondary > 0.0) ? std::min(d_primary, d_secondary) : d_primary;
        const double d_max = (d_secondary > 0.0) ? std::max(d_primary, d_secondary) : d_primary;
        observe_drill(d_min, d_max);

        if (!pcb.stackup.has_stackup || !depth || !std::isfinite(*depth) || *depth <= 0 ||
            !std::isfinite(d_min) || d_min <= 0) {
            ++rep.aspect_skipped;
            DrillAspectUnavailable unavail;
            unavail.kind = kind;
            unavail.position_um = pos;
            unavail.diameter_um = d_min;
            unavail.footprint_ref = fp_ref;
            unavail.pad_number = pad_num;
            unavail.net_name = net_name;
            unavail.layer_span = layer_span;
            unavail.object_id = object_id;
            if (!pcb.stackup.has_stackup) {
                unavail.reason = "missing_stackup_thickness";
            } else if (!depth || !std::isfinite(*depth) || *depth <= 0) {
                unavail.reason = "missing_via_span_thickness";
            } else {
                unavail.reason = "non_positive_drill_diameter";
            }
            rep.aspect_unavailable.push_back(std::move(unavail));
        } else {
            ++rep.aspect_checked;
            const double ratio = *depth / d_min;
            rep.worst_aspect_ratio = std::max(rep.worst_aspect_ratio.value_or(0), ratio);
            if (ratio > opt.max_aspect_ratio + 1e-9) {
                DrillAspectFinding af{kind, pos, *depth, d_min, ratio,
                                      fp_ref, pad_num, net_name, uuid, layer_span,
                                      d_secondary, object_id};
                rep.aspect_findings.push_back(std::move(af));
            }
        }

        if (opt.min_drill_um > 0.0 && d_min < opt.min_drill_um - kEpsUm) {
            FabDrillViolation v;
            v.rule_id = "fab-rules.min-drill";
            v.severity = "major";
            v.limit_kind = DrillLimitKind::BelowMinDrill;
            v.entity_kind = kind;
            v.footprint_ref = fp_ref;
            v.pad_number = pad_num;
            v.net_name = net_name;
            v.uuid = uuid;
            v.position_um = pos;
            v.drill_um = d_min;
            v.drill_secondary_um = d_secondary;
            v.limit_um = opt.min_drill_um;
            std::ostringstream msg;
            msg << drill_entity_kind_name(kind);
            if (!fp_ref.empty()) msg << " " << fp_ref << ":" << pad_num;
            msg << " drill " << format_mm(d_min) << " mm is below fab minimum "
                << format_mm(opt.min_drill_um) << " mm";
            v.message = msg.str();
            rep.violations.push_back(std::move(v));
        }

        if (opt.max_drill_um > 0.0 && d_max > opt.max_drill_um + kEpsUm) {
            FabDrillViolation v;
            v.rule_id = "fab-rules.max-drill";
            v.severity = "major";
            v.limit_kind = DrillLimitKind::AboveMaxDrill;
            v.entity_kind = kind;
            v.footprint_ref = fp_ref;
            v.pad_number = pad_num;
            v.net_name = net_name;
            v.uuid = uuid;
            v.position_um = pos;
            v.drill_um = d_max;
            v.drill_secondary_um = d_secondary;
            v.limit_um = opt.max_drill_um;
            std::ostringstream msg;
            msg << drill_entity_kind_name(kind);
            if (!fp_ref.empty()) msg << " " << fp_ref << ":" << pad_num;
            msg << " drill " << format_mm(d_max) << " mm exceeds fab maximum "
                << format_mm(opt.max_drill_um) << " mm";
            v.message = msg.str();
            rep.violations.push_back(std::move(v));
        }
    };

    // Inspect footprint pads (also reading optional secondary oval drill axis from AST).
    for (const auto& fp : pcb.footprints) {
        std::vector<const KiCadSExpr*> pad_nodes;
        if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
            pad_nodes = pcb.root.items[fp.top_level_index].find_all("pad");
        }
        std::size_t pad_node_idx = 0;
        for (const auto& pad : fp.pads) {
            double d1 = pad.drill_um;
            double d2 = 0.0;
            // Inspect AST for oval drill secondary dimension when aligned.
            if (pad_node_idx < pad_nodes.size()) {
                const KiCadSExpr* pn = pad_nodes[pad_node_idx];
                if (const auto* dr = pn->find("drill"); dr && dr->size() >= 2) {
                    int num_found = 0;
                    for (std::size_t k = 1; k < dr->size(); ++k) {
                        if (!dr->items[k].is_list) {
                            double val = 0.0;
                            if (parse_number_strict(dr->items[k].atom, val)) {
                                if (num_found == 0) d1 = val * 1000.0;
                                else if (num_found == 1) d2 = val * 1000.0;
                                ++num_found;
                            }
                        }
                    }
                }
            }
            ++pad_node_idx;

            if (d1 <= 0.0 && d2 <= 0.0) continue;
            const DrillEntityKind kind =
                (pad.pad_type == "np_thru_hole") ? DrillEntityKind::NpthPad : DrillEntityKind::PthPad;
            ++rep.total_drills_checked;
            if (kind == DrillEntityKind::NpthPad) ++rep.npth_pad_drills_checked;
            else ++rep.pth_pad_drills_checked;

            const std::vector<std::string> pad_layers =
                !pad.copper_layers.empty() ? pad.copper_layers
                                           : (layers.empty() ? std::vector<std::string>{"F.Cu", "B.Cu"} : layers);
            const std::string pad_span = canonical_layer_span(pad_layers, layers);
            const std::string pad_oid =
                make_pad_object_id(pad_span, fp.reference, pad.pad_number, pad.position_um, d1, d2);
            check_limits(kind, fp.reference, pad.pad_number, pad.net_name,
                         pad.uuid, pad.position_um, d1, d2, pcb.stackup.board_thickness_um,
                         pad_span, pad_oid);
        }
    }

    // Inspect all vias.
    for (const auto& via : pcb.vias) {
        std::vector<std::string> vlayers = via.span_layers;
        if (vlayers.empty()) {
            if (!via.start_layer.empty()) vlayers.push_back(via.start_layer);
            if (!via.end_layer.empty()) vlayers.push_back(via.end_layer);
        }
        const std::string via_span = canonical_layer_span(vlayers, layers);
        const std::string via_oid =
            make_via_object_id(via_span, via.net_name, via.position_um, via.drill_um, via.size_um);
        if (via.drill_um <= 0.0) {
            ++rep.aspect_skipped;
            DrillAspectUnavailable unavail;
            unavail.kind = DrillEntityKind::Via;
            unavail.position_um = via.position_um;
            unavail.diameter_um = via.drill_um;
            unavail.net_name = via.net_name;
            unavail.layer_span = via_span;
            unavail.object_id = via_oid;
            unavail.reason = "non_positive_drill_diameter";
            rep.aspect_unavailable.push_back(std::move(unavail));
            continue;
        }
        ++rep.total_drills_checked;
        ++rep.via_drills_checked;
        check_limits(DrillEntityKind::Via, "", "", via.net_name, via.uuid,
                     via.position_um, via.drill_um, 0.0, via_depth_um(pcb.stackup, layers, via),
                     via_span, via_oid);
    }

    if (std::isfinite(min_seen)) rep.observed_min_drill_um = min_seen;
    rep.observed_max_drill_um = max_seen;

    std::sort(rep.violations.begin(), rep.violations.end(),
              [](const FabDrillViolation& a, const FabDrillViolation& b) {
                  return std::tie(a.rule_id, a.entity_kind, a.footprint_ref, a.pad_number,
                                  a.position_um.x, a.position_um.y) <
                         std::tie(b.rule_id, b.entity_kind, b.footprint_ref, b.pad_number,
                                  b.position_um.x, b.position_um.y);
              });

    return rep;
}

// ---------------------------------------------------------------------------
// 3. Decoupling (`decoupling-review.net-uncoupled`) & Proximity PI Audit
// ---------------------------------------------------------------------------

DecouplingAuditReport audit_decoupling_proximity(const KiCadPcb& pcb,
                                                 const DecouplingAuditOptions& opt,
                                                 const KiCadDesignRules* rules) {
    DecouplingAuditReport rep;
    rep.options = opt;

    std::set<std::string> explicit_supply(opt.explicit_supply_nets.begin(), opt.explicit_supply_nets.end());
    std::set<std::string> explicit_ground(opt.explicit_ground_nets.begin(), opt.explicit_ground_nets.end());
    std::set<std::string> excluded(opt.excluded_nets.begin(), opt.excluded_nets.end());

    auto is_ground = [&](const std::string& net) -> bool {
        if (net.empty()) return false;
        if (explicit_ground.count(net) > 0) return true;
        return opt.use_canonical_net_names && is_canonical_ground_net(net);
    };

    auto is_supply = [&](const std::string& net) -> bool {
        if (net.empty() || excluded.count(net) > 0 || is_ground(net)) return false;
        if (explicit_supply.count(net) > 0) return true;
        return opt.use_canonical_net_names && is_canonical_supply_net(net);
    };

    std::set<std::string> supply_set;
    std::set<std::string> ground_set;
    for (const auto& n : pcb.nets) {
        if (is_ground(n.name)) ground_set.insert(n.name);
        else if (is_supply(n.name)) supply_set.insert(n.name);
    }

    // 1. Identify 2-pin decoupling capacitors (`C*`) joining a supply net to a ground net.
    struct CapWithPad {
        DecouplingCapacitor cap;
        const KiCadPad* supply_pad = nullptr;
    };
    std::map<std::string, std::vector<CapWithPad>> caps_by_supply;
    for (const auto& fp : pcb.footprints) {
        if (!is_capacitor_reference(fp.reference)) continue;
        const auto [p0, p1] = decoupling_terminals(fp);
        if (!p0) continue;

        const bool p0_gnd = is_ground(p0->net_name);
        const bool p1_gnd = is_ground(p1->net_name);
        if (p0_gnd == p1_gnd) continue;  // both GND or neither GND

        const KiCadPad* gnd_pad = p0_gnd ? p0 : p1;
        const KiCadPad* sup_pad = p0_gnd ? p1 : p0;
        if (!is_supply(sup_pad->net_name)) continue;

        supply_set.insert(sup_pad->net_name);
        ground_set.insert(gnd_pad->net_name);

        DecouplingCapacitor cap;
        cap.reference = fp.reference;
        cap.value = fp.value;
        cap.supply_net = sup_pad->net_name;
        cap.ground_net = gnd_pad->net_name;
        cap.supply_pad_number = sup_pad->pad_number;
        cap.ground_pad_number = gnd_pad->pad_number;
        cap.supply_pad_pos_um = sup_pad->position_um;
        cap.ground_pad_pos_um = gnd_pad->position_um;
        cap.center_um = fp.position_um;

        caps_by_supply[cap.supply_net].push_back({cap, sup_pad});
        rep.capacitors.push_back(std::move(cap));
    }

    std::sort(rep.capacitors.begin(), rep.capacitors.end(),
              [](const DecouplingCapacitor& a, const DecouplingCapacitor& b) {
                  return std::tie(a.supply_net, a.reference) < std::tie(b.supply_net, b.reference);
              });
    for (auto& [net, vec] : caps_by_supply) {
        std::sort(vec.begin(), vec.end(), [](const CapWithPad& a, const CapWithPad& b) {
            return a.cap.reference < b.cap.reference;
        });
    }
    rep.decoupling_caps_found = static_cast<int>(rep.capacitors.size());

    // 2. Audit every supply pin on every active IC (`U*` / `IC*` with >= min_ic_pins copper pads).
    for (const auto& fp : pcb.footprints) {
        int cu_pin_count = 0;
        for (const auto& pad : fp.pads) {
            if (is_decoupling_copper_pad(pad)) ++cu_pin_count;
        }
        if (!is_decoupling_ic(fp.reference, cu_pin_count, opt.min_ic_pins)) continue;
        ++rep.active_ics_checked;

        for (const auto& pad : fp.pads) {
            if (!is_decoupling_copper_pad(pad) || pad.net_name.empty()) continue;
            if (!is_supply(pad.net_name)) continue;

            // The shortest applicable class limit replaces both global limits.
            std::optional<double> limit;
            if (rules && !opt.max_distance_mm_by_class.empty()) {
                for (const auto& cls : rules->net_classes_for_net(pad.net_name)) {
                    const auto it = opt.max_distance_mm_by_class.find(cls);
                    if (it != opt.max_distance_mm_by_class.end() && (!limit || it->second < *limit))
                        limit = it->second;
                }
            }
            const double max_euclid_um = limit.value_or(opt.max_distance_mm) * 1000.0;
            const double max_routed_um = limit.value_or(opt.max_routed_distance_mm.value_or(opt.max_distance_mm)) * 1000.0;
            supply_set.insert(pad.net_name);
            ++rep.total_ic_supply_pins_checked;

            const auto cap_it = caps_by_supply.find(pad.net_name);
            if (cap_it == caps_by_supply.end() || cap_it->second.empty()) {
                DecouplingFinding f;
                f.rule_id = "decoupling-review.net-uncoupled";
                f.severity = "major";
                f.kind = DecouplingIssueKind::NetUncoupled;
                f.ic_ref = fp.reference;
                f.pin_number = pad.pad_number;
                f.pin_function = pad.pin_function;
                f.net_name = pad.net_name;
                f.pin_pos_um = pad.position_um;
                f.threshold_um = max_euclid_um;
                f.distance_basis = "none";
                f.message = "IC " + fp.reference + " pin " + pad.pad_number +
                            " on supply net " + pad.net_name +
                            " has zero decoupling capacitors to ground on board";
                rep.findings.push_back(std::move(f));
                ++rep.uncoupled_rail_findings;
                continue;
            }

            const auto& caps = cap_it->second;
            std::size_t best_idx = 0;
            double best_euclid = std::numeric_limits<double>::infinity();
            std::vector<const KiCadPad*> cap_supply_pads;
            cap_supply_pads.reserve(caps.size());

            for (std::size_t i = 0; i < caps.size(); ++i) {
                cap_supply_pads.push_back(caps[i].supply_pad);
                const double d = norm(pad.position_um - caps[i].cap.supply_pad_pos_um);
                if (d < best_euclid - 1e-9 ||
                    (std::abs(d - best_euclid) <= 1e-9 &&
                     caps[i].cap.reference < caps[best_idx].cap.reference)) {
                    best_euclid = d;
                    best_idx = i;
                }
            }

            std::vector<std::optional<double>> per_cap_routed(caps.size(), std::nullopt);
            std::optional<double> min_routed_dist;
            std::size_t routed_cap_idx = best_idx;
            if (opt.check_routed_path_distance) {
                per_cap_routed = routed_copper_distances_to_pads(
                    pcb, pad.net_name, pad, cap_supply_pads);
                for (std::size_t i = 0; i < per_cap_routed.size(); ++i) {
                    if (!per_cap_routed[i].has_value()) continue;
                    const double rd = *per_cap_routed[i];
                    if (!min_routed_dist.has_value() || rd < *min_routed_dist - 1e-9 ||
                        (std::abs(rd - *min_routed_dist) <= 1e-9 &&
                         caps[i].cap.reference < caps[routed_cap_idx].cap.reference)) {
                        min_routed_dist = rd;
                        routed_cap_idx = i;
                    }
                }
            }

            if (best_euclid > max_euclid_um + kEpsUm) {
                DecouplingFinding f;
                f.rule_id = "decoupling-review.decoupling-too-far";
                f.severity = "major";
                f.kind = DecouplingIssueKind::DecouplingTooFar;
                f.ic_ref = fp.reference;
                f.pin_number = pad.pad_number;
                f.pin_function = pad.pin_function;
                f.net_name = pad.net_name;
                f.pin_pos_um = pad.position_um;
                f.nearest_cap_ref = caps[best_idx].cap.reference;
                f.nearest_cap_ground_net = caps[best_idx].cap.ground_net;
                f.euclidean_distance_um = best_euclid;
                // Only report the routed distance specifically to the named capacitor `caps[best_idx]`.
                f.routed_distance_um = per_cap_routed[best_idx];
                f.threshold_um = max_euclid_um;
                f.distance_basis = "euclidean";
                f.message = "IC " + fp.reference + " pin " + pad.pad_number + " (" + pad.net_name +
                            ") nearest decoupling capacitor " + caps[best_idx].cap.reference + " is " +
                            format_mm(best_euclid) + " mm away (limit " + format_mm(max_euclid_um) + " mm)";
                rep.findings.push_back(std::move(f));
                ++rep.distant_decoupling_findings;
            } else if (min_routed_dist.has_value() && *min_routed_dist > max_routed_um + kEpsUm) {
                DecouplingFinding f;
                f.rule_id = "decoupling-review.decoupling-too-far";
                f.severity = "major";
                f.kind = DecouplingIssueKind::DecouplingTooFar;
                f.ic_ref = fp.reference;
                f.pin_number = pad.pad_number;
                f.pin_function = pad.pin_function;
                f.net_name = pad.net_name;
                f.pin_pos_um = pad.position_um;
                f.nearest_cap_ref = caps[routed_cap_idx].cap.reference;
                f.nearest_cap_ground_net = caps[routed_cap_idx].cap.ground_net;
                // Compute Euclidean distance specifically to the named capacitor `caps[routed_cap_idx]`.
                f.euclidean_distance_um = norm(pad.position_um - caps[routed_cap_idx].cap.supply_pad_pos_um);
                f.routed_distance_um = min_routed_dist;
                f.threshold_um = max_routed_um;
                f.distance_basis = "routed_copper";
                f.message = "IC " + fp.reference + " pin " + pad.pad_number + " (" + pad.net_name +
                            ") routed copper path to decoupling capacitor " + caps[routed_cap_idx].cap.reference +
                            " is " + format_mm(*min_routed_dist) + " mm (limit " + format_mm(max_routed_um) + " mm)";
                rep.findings.push_back(std::move(f));
                ++rep.distant_decoupling_findings;
            } else {
                ++rep.coupled_ic_supply_pins;
            }
        }
    }

    rep.identified_supply_nets.assign(supply_set.begin(), supply_set.end());
    rep.identified_ground_nets.assign(ground_set.begin(), ground_set.end());

    std::sort(rep.findings.begin(), rep.findings.end(),
              [](const DecouplingFinding& a, const DecouplingFinding& b) {
                  return std::tie(a.rule_id, a.ic_ref, a.pin_number, a.net_name) <
                         std::tie(b.rule_id, b.ic_ref, b.pin_number, b.net_name);
              });

    return rep;
}

// ---------------------------------------------------------------------------
// 4. Deterministic schema_version = 1 JSON report serializer
// ---------------------------------------------------------------------------

std::string format_drill_aspect_json(const FabDrillAuditReport& drills) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const auto number = [](double value) {
        if (!std::isfinite(value)) return std::string("null");
        std::ostringstream text;
        text.imbue(std::locale::classic());
        text << std::fixed << std::setprecision(6) << value;
        return text.str();
    };
    o << "{\"rule_id\":\"fab-rules.max-drill-aspect\","
      << "\"status\":" << json_escape(drills.aspect_status())
      << ",\"checked\":" << drills.aspect_checked << ",\"skipped\":" << drills.aspect_skipped
      << ",\"limit\":" << number(drills.options.max_aspect_ratio)
      << ",\"worst_ratio\":" << (drills.worst_aspect_ratio ? number(*drills.worst_aspect_ratio) : "null")
      << ",\"findings\":[";
    for (std::size_t i = 0; i < drills.aspect_findings.size(); ++i) {
        const auto& f = drills.aspect_findings[i];
        if (i) o << ",";
        o << "{\"entity_kind\":" << json_escape(drill_entity_kind_name(f.kind))
          << ",\"position_mm\":[" << number(f.position_um.x / 1000) << ","
          << number(f.position_um.y / 1000) << "],\"depth_mm\":" << number(f.depth_um / 1000)
          << ",\"diameter_mm\":" << number(f.diameter_um / 1000)
          << ",\"ratio\":" << number(f.ratio)
          << ",\"object_id\":" << json_escape(f.object_id)
          << ",\"layer_span\":" << json_escape(f.layer_span)
          << ",\"units\":\"ratio\"}";
    }
    o << "]";
    if (!drills.aspect_unavailable.empty()) {
        o << ",\"unavailable\":[";
        for (std::size_t i = 0; i < drills.aspect_unavailable.size(); ++i) {
            const auto& u = drills.aspect_unavailable[i];
            if (i) o << ",";
            o << "{\"entity_kind\":" << json_escape(drill_entity_kind_name(u.kind))
              << ",\"object_id\":" << json_escape(u.object_id)
              << ",\"layer_span\":" << json_escape(u.layer_span)
              << ",\"position_mm\":[" << number(u.position_um.x / 1000) << ","
              << number(u.position_um.y / 1000) << "]"
              << ",\"measured_value\":null"
              << ",\"limit\":" << number(drills.options.max_aspect_ratio)
              << ",\"units\":\"ratio\""
              << ",\"unavailable_reason\":" << json_escape(u.reason) << "}";
        }
        o << "]";
    }
    o << "}";
    return o.str();
}

std::string format_teardrop_and_pi_report_json(const TeardropPlanResult* teardrops,
                                               const FabDrillAuditReport* fab_drills,
                                               const DecouplingAuditReport* decoupling,
                                               std::string_view board_name) {
    std::ostringstream os;
    os << "{\n";
    os << "  \"schema_version\": 1,\n";
    os << "  \"board\": " << json_escape(board_name) << ",\n";

    // Teardrops section
    os << "  \"teardrops\": ";
    if (!teardrops) {
        os << "null,\n";
    } else {
        os << "{\n";
        os << "    \"junctions_evaluated\": " << teardrops->junctions_evaluated << ",\n";
        os << "    \"teardrops_generated\": " << teardrops->teardrops_generated << ",\n";
        os << "    \"pad_teardrops_generated\": " << teardrops->pad_teardrops_generated << ",\n";
        os << "    \"via_teardrops_generated\": " << teardrops->via_teardrops_generated << ",\n";
        os << "    \"pad_param_blocks_updated\": " << teardrops->pad_param_blocks_updated << ",\n";
        os << "    \"via_param_blocks_updated\": " << teardrops->via_param_blocks_updated << ",\n";
        os << "    \"skipped_for_clearance\": " << teardrops->skipped_for_clearance << ",\n";
        os << "    \"skipped_by_filter_ratio\": " << teardrops->skipped_by_filter_ratio << ",\n";
        os << "    \"skipped_too_short\": " << teardrops->skipped_too_short << ",\n";
        os << "    \"skipped_existing\": " << teardrops->skipped_existing << ",\n";
        os << "    \"skipped_disabled\": " << teardrops->skipped_disabled << ",\n";
        os << "    \"generated\": [";
        for (std::size_t i = 0; i < teardrops->generated.size(); ++i) {
            const auto& td = teardrops->generated[i];
            if (i > 0) os << ",";
            os << "\n      {"
               << "\"anchor_kind\": " << json_escape(teardrop_anchor_kind_name(td.anchor_kind)) << ", "
               << "\"footprint_ref\": " << json_escape(td.footprint_ref) << ", "
               << "\"pad_number\": " << json_escape(td.pad_number) << ", "
               << "\"zone_uuid\": " << json_escape(td.zone_uuid) << ", "
               << "\"net_name\": " << json_escape(td.net_name) << ", "
               << "\"layer\": " << json_escape(td.layer) << ", "
               << "\"anchor_mm\": [" << format_mm(td.anchor_pos_um.x) << ", " << format_mm(td.anchor_pos_um.y) << "], "
               << "\"length_mm\": " << format_mm(td.length_um) << ", "
               << "\"base_width_mm\": " << format_mm(td.base_width_um) << ", "
               << "\"curved\": " << (td.curved ? "true" : "false") << ", "
               << "\"used_two_segments\": " << (td.used_two_segments ? "true" : "false")
               << "}";
        }
        if (!teardrops->generated.empty()) os << "\n    ";
        os << "],\n";
        os << "    \"skipped\": [";
        for (std::size_t i = 0; i < teardrops->skipped.size(); ++i) {
            const auto& sk = teardrops->skipped[i];
            if (i > 0) os << ",";
            os << "\n      {"
               << "\"anchor_kind\": " << json_escape(teardrop_anchor_kind_name(sk.anchor_kind)) << ", "
               << "\"footprint_ref\": " << json_escape(sk.footprint_ref) << ", "
               << "\"pad_number\": " << json_escape(sk.pad_number) << ", "
               << "\"net_name\": " << json_escape(sk.net_name) << ", "
               << "\"layer\": " << json_escape(sk.layer) << ", "
               << "\"reason\": " << json_escape(teardrop_skip_reason_name(sk.reason)) << ", "
               << "\"required_clearance_mm\": " << format_mm(sk.required_clearance_um) << ", "
               << "\"observed_clearance_mm\": " << format_mm(sk.observed_clearance_um) << ", "
               << "\"detail\": " << json_escape(sk.detail)
               << "}";
        }
        if (!teardrops->skipped.empty()) os << "\n    ";
        os << "]";
        for (std::size_t i = 0; i < teardrops->notes.size(); ++i) {
            os << (i ? ", " : ",\n    \"notes\": [") << json_escape(teardrops->notes[i]);
            if (i + 1 == teardrops->notes.size()) os << "]";
        }
        os << "\n";
        os << "  },\n";
    }

    if (fab_drills) os << "  \"drill_aspect\": " << format_drill_aspect_json(*fab_drills) << ",\n";

    // Fab drills section
    os << "  \"fab_drills\": ";
    if (!fab_drills) {
        os << "null,\n";
    } else {
        os << "{\n";
        os << "    \"passed\": " << (fab_drills->passed() ? "true" : "false") << ",\n";
        os << "    \"min_drill_mm\": " << format_mm(fab_drills->options.min_drill_um) << ",\n";
        os << "    \"max_drill_mm\": " << format_mm(fab_drills->options.max_drill_um) << ",\n";
        os << "    \"total_drills_checked\": " << fab_drills->total_drills_checked << ",\n";
        os << "    \"pth_pad_drills_checked\": " << fab_drills->pth_pad_drills_checked << ",\n";
        os << "    \"npth_pad_drills_checked\": " << fab_drills->npth_pad_drills_checked << ",\n";
        os << "    \"via_drills_checked\": " << fab_drills->via_drills_checked << ",\n";
        os << "    \"observed_min_drill_mm\": " << format_mm(fab_drills->observed_min_drill_um) << ",\n";
        os << "    \"observed_max_drill_mm\": " << format_mm(fab_drills->observed_max_drill_um) << ",\n";
        os << "    \"violations\": [";
        for (std::size_t i = 0; i < fab_drills->violations.size(); ++i) {
            const auto& v = fab_drills->violations[i];
            if (i > 0) os << ",";
            os << "\n      {"
               << "\"rule_id\": " << json_escape(v.rule_id) << ", "
               << "\"severity\": " << json_escape(v.severity) << ", "
               << "\"limit_kind\": " << json_escape(drill_limit_kind_name(v.limit_kind)) << ", "
               << "\"entity_kind\": " << json_escape(drill_entity_kind_name(v.entity_kind)) << ", "
               << "\"footprint_ref\": " << json_escape(v.footprint_ref) << ", "
               << "\"pad_number\": " << json_escape(v.pad_number) << ", "
               << "\"net_name\": " << json_escape(v.net_name) << ", "
               << "\"position_mm\": [" << format_mm(v.position_um.x) << ", " << format_mm(v.position_um.y) << "], "
               << "\"drill_mm\": " << format_mm(v.drill_um) << ", "
               << "\"limit_mm\": " << format_mm(v.limit_um) << ", "
               << "\"message\": " << json_escape(v.message)
               << "}";
        }
        if (!fab_drills->violations.empty()) os << "\n    ";
        os << "]\n";
        os << "  },\n";
    }

    // Decoupling proximity section
    os << "  \"decoupling_review\": ";
    if (!decoupling) {
        os << "null\n";
    } else {
        os << "{\n";
        os << "    \"passed\": " << (decoupling->passed() ? "true" : "false") << ",\n";
        os << "    \"max_distance_mm\": " << format_clean_double(decoupling->options.max_distance_mm, 4) << ",\n";
        os << "    \"active_ics_checked\": " << decoupling->active_ics_checked << ",\n";
        os << "    \"decoupling_caps_found\": " << decoupling->decoupling_caps_found << ",\n";
        os << "    \"total_ic_supply_pins_checked\": " << decoupling->total_ic_supply_pins_checked << ",\n";
        os << "    \"coupled_ic_supply_pins\": " << decoupling->coupled_ic_supply_pins << ",\n";
        os << "    \"uncoupled_rail_findings\": " << decoupling->uncoupled_rail_findings << ",\n";
        os << "    \"distant_decoupling_findings\": " << decoupling->distant_decoupling_findings << ",\n";
        os << "    \"findings\": [";
        for (std::size_t i = 0; i < decoupling->findings.size(); ++i) {
            const auto& f = decoupling->findings[i];
            if (i > 0) os << ",";
            os << "\n      {"
               << "\"rule_id\": " << json_escape(f.rule_id) << ", "
               << "\"severity\": " << json_escape(f.severity) << ", "
               << "\"kind\": " << json_escape(decoupling_issue_kind_name(f.kind)) << ", "
               << "\"ic_ref\": " << json_escape(f.ic_ref) << ", "
               << "\"pin_number\": " << json_escape(f.pin_number) << ", "
               << "\"pin_function\": " << json_escape(f.pin_function) << ", "
               << "\"net_name\": " << json_escape(f.net_name) << ", "
               << "\"pin_position_mm\": [" << format_mm(f.pin_pos_um.x) << ", " << format_mm(f.pin_pos_um.y) << "], "
               << "\"nearest_cap_ref\": " << json_escape(f.nearest_cap_ref) << ", "
               << "\"nearest_cap_ground_net\": " << json_escape(f.nearest_cap_ground_net) << ", "
               << "\"euclidean_distance_mm\": ";
            if (f.euclidean_distance_um.has_value()) os << format_mm(*f.euclidean_distance_um);
            else os << "null";
            os << ", \"routed_distance_mm\": ";
            if (f.routed_distance_um.has_value()) os << format_mm(*f.routed_distance_um);
            else os << "null";
            os << ", \"threshold_mm\": " << format_mm(f.threshold_um) << ", "
               << "\"distance_basis\": " << json_escape(f.distance_basis) << ", "
               << "\"message\": " << json_escape(f.message)
               << "}";
        }
        if (!decoupling->findings.empty()) os << "\n    ";
        os << "]\n";
        os << "  }\n";
    }

    os << "}\n";
    return os.str();
}

}  // namespace kr
