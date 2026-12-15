// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/teardrops.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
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
    constexpr int kSteps = 16;
    std::vector<Vec2> pts;
    pts.reserve(kSteps + 1);
    for (int i = 0; i <= kSteps; ++i) {
        const double ang = a0 + sweep * (static_cast<double>(i) / static_cast<double>(kSteps));
        pts.push_back({center.x + r * std::cos(ang), center.y + r * std::sin(ang)});
    }
    append_polyline_edges(pts, false, radius, layer, out);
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
                          std::vector<GraphicObstacle>& edge_cuts,
                          std::vector<GraphicObstacle>& copper_graphics,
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
    const bool is_edge = (layer == "Edge.Cuts");
    const bool is_copper = copper_layers.count(layer) > 0;
    if (!is_edge && !is_copper) return;

    auto xform = [&](Vec2 p) -> Vec2 {
        return is_fp_local ? (fp_pos + kicad_rotate(p, fp_rot)) : p;
    };
    auto& dst = is_edge ? edge_cuts : copper_graphics;
    const double stroke_r = is_edge ? 0.0 : 0.5 * read_stroke_width_um(item);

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
            if (!is_edge && node_is_filled(item)) {
                Shape sh = Shape::polygon(std::move(corners));
                dst.push_back({layer, sh, sh.bbox()});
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
                if (!is_edge && node_is_filled(item)) {
                    Shape sh = Shape::polygon(std::move(pts));
                    dst.push_back({layer, sh, sh.bbox()});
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
                if (!is_edge && node_is_filled(item)) {
                    Shape sh = Shape::circle(c, r + stroke_r);
                    dst.push_back({layer, sh, sh.bbox()});
                } else {
                    constexpr int kSteps = 24;
                    std::vector<Vec2> pts;
                    pts.reserve(kSteps);
                    for (int i = 0; i < kSteps; ++i) {
                        const double ang = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kSteps);
                        pts.push_back({c.x + r * std::cos(ang), c.y + r * std::sin(ang)});
                    }
                    append_polyline_edges(pts, true, stroke_r, layer, dst);
                }
            }
        }
    }
}

void collect_graphics(const KiCadPcb& pcb,
                      std::vector<GraphicObstacle>& edge_cuts,
                      std::vector<GraphicObstacle>& copper_graphics) {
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
            for (std::size_t k = 1; k < item.size(); ++k) {
                if (item.items[k].is_list) {
                    extract_graphic_item(item.items[k], true, fp_pos, fp_rot,
                                         edge_cuts, copper_graphics, copper_layers);
                }
            }
        } else {
            extract_graphic_item(item, false, {0.0, 0.0}, 0.0,
                                 edge_cuts, copper_graphics, copper_layers);
        }
    }
}

// ---------------------------------------------------------------------------
// Clearance resolution helpers
// ---------------------------------------------------------------------------

double net_clearance_um(const KiCadDesignRules* rules, std::string_view net_name,
                        std::string_view layer, double fallback_um) {
    double clr = fallback_um;
    if (!rules) return clr;
    if (rules->board_rules.min_clearance_um) {
        clr = std::max(clr, *rules->board_rules.min_clearance_um);
    }
    if (!net_name.empty()) {
        for (const auto& nc_name : rules->net_classes_for_net(net_name)) {
            if (const auto* nc = rules->find_net_class(nc_name); nc && nc->clearance_um) {
                clr = std::max(clr, *nc->clearance_um);
            }
        }
    }
    for (const auto& lc : rules->layer_constraints) {
        if (!lc.min_clearance_um) continue;
        if (lc.layer_pattern.empty() || lc.layer_pattern == layer || lc.layer_pattern == "*") {
            clr = std::max(clr, *lc.min_clearance_um);
        }
    }
    return clr;
}

bool zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& z) {
    if (z.name.find("teardrop") != std::string::npos) return true;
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

    if (pad.pad_shape == "circle") {
        const double r = std::min(hx, hy);
        const Vec2 rel = anchor_pt - pad.position_um;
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
    const Vec2 rel_loc = kicad_rotate(anchor_pt - pad.position_um, -pad.rotation_deg);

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

struct ClearanceContext {
    const KiCadPcb& pcb;
    const TeardropOptions& opt;
    const KiCadDesignRules* rules = nullptr;
    std::vector<GraphicObstacle> edge_cuts;
    std::vector<GraphicObstacle> copper_graphics;

    struct PadCacheEntry {
        const KiCadPad* pad = nullptr;
        Shape copper_shape;
        Box copper_bbox;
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

    struct ExistingTdZone {
        std::string layer;
        std::string net_name;
        Box bbox;
        Shape shape;
    };
    std::vector<ExistingTdZone> existing_teardrops;

    ClearanceContext(const KiCadPcb& p, const TeardropOptions& o, const KiCadDesignRules* r)
        : pcb(p), opt(o), rules(r) {
        collect_graphics(pcb, edge_cuts, copper_graphics);
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                PadCacheEntry e;
                e.pad = &pad;
                e.copper_shape = pad.copper_shape_world();
                e.copper_bbox = e.copper_shape.bbox();
                if (pad.drill_um > 0.0) {
                    e.has_drill = true;
                    e.drill_shape = Shape::circle(pad.position_um, 0.5 * pad.drill_um);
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
                Shape sh = Shape::polygon(z.outline_um);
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
                               std::string_view layer, std::string_view net_name) const {
        const double base_clr = net_clearance_um(rules, net_name, layer, opt.min_clearance_um);
        double hole_clr = opt.min_hole_clearance_um;
        if (rules && rules->board_rules.min_hole_clearance_um) {
            hole_clr = std::max(hole_clr, *rules->board_rules.min_hole_clearance_um);
        }
        double edge_clr = opt.min_edge_clearance_um;
        if (rules && rules->board_rules.min_copper_edge_clearance_um) {
            edge_clr = std::max(edge_clr, *rules->board_rules.min_copper_edge_clearance_um);
        }

        // 1. Foreign-net pads (same layer) and foreign / NPTH drill holes (all layers).
        for (const auto& pe : pads) {
            const KiCadPad& pad = *pe.pad;
            const bool same_net = (!net_name.empty() && pad.net_name == net_name);
            if (!same_net && pad.pad_type != "np_thru_hole" && pad.on_layer(layer)) {
                const double other_clr = net_clearance_um(rules, pad.net_name, layer, opt.min_clearance_um);
                const double req = std::max(base_clr, other_clr) + opt.clearance_margin_um;
                if (boxes_within(pbox, pe.copper_bbox, req)) {
                    const double d = dist_shape_shape(poly, pe.copper_shape);
                    if (d < req - kEpsUm) {
                        return {false, TeardropSkipReason::ClearanceForeignPad, req, d,
                                "foreign pad " + pad.footprint_ref + ":" + pad.pad_number +
                                    " (" + pad.net_name + ")"};
                    }
                }
            }
            if (pe.has_drill && (!same_net || pad.pad_type == "np_thru_hole")) {
                const double req = std::max(base_clr, hole_clr) + opt.clearance_margin_um;
                if (boxes_within(pbox, pe.drill_bbox, req)) {
                    const double d = dist_shape_shape(poly, pe.drill_shape);
                    if (d < req - kEpsUm) {
                        return {false, TeardropSkipReason::ClearanceHole, req, d,
                                "hole " + pad.footprint_ref + ":" + pad.pad_number};
                    }
                }
            }
        }

        // 2. Foreign-net tracks on same layer.
        for (const auto& se : segs) {
            const KiCadSegment& seg = *se.seg;
            if (seg.layer != layer) continue;
            if (!net_name.empty() && seg.net_name == net_name) continue;
            const double other_clr = net_clearance_um(rules, seg.net_name, layer, opt.min_clearance_um);
            const double req = std::max(base_clr, other_clr) + opt.clearance_margin_um;
            if (!boxes_within(pbox, se.bbox, req)) continue;
            const double d = dist_shape_shape(poly, se.shape);
            if (d < req - kEpsUm) {
                return {false, TeardropSkipReason::ClearanceForeignTrack, req, d,
                        "foreign track on net " + seg.net_name};
            }
        }

        // 3. Foreign-net vias (copper on same layer, drill on all layers).
        for (const auto& ve : vias) {
            const KiCadVia& via = *ve.via;
            if (!net_name.empty() && via.net_name == net_name) continue;
            const double other_clr = net_clearance_um(rules, via.net_name, layer, opt.min_clearance_um);
            const double req = std::max(base_clr, other_clr) + opt.clearance_margin_um;
            if (via.spans_layer(layer) && boxes_within(pbox, ve.copper_bbox, req)) {
                const double d = dist_shape_shape(poly, ve.copper_shape);
                if (d < req - kEpsUm) {
                    return {false, TeardropSkipReason::ClearanceForeignVia, req, d,
                            "foreign via on net " + via.net_name};
                }
            }
            if (via.drill_um > 0.0) {
                const double hreq = std::max(req, hole_clr + opt.clearance_margin_um);
                if (boxes_within(pbox, ve.drill_bbox, hreq)) {
                    const double d = dist_shape_shape(poly, ve.drill_shape);
                    if (d < hreq - kEpsUm) {
                        return {false, TeardropSkipReason::ClearanceHole, hreq, d,
                                "foreign via drill on net " + via.net_name};
                    }
                }
            }
        }

        // 4. Foreign-net filled zones and keepout zones on same layer.
        for (const auto& z : pcb.zones) {
            const bool on_layer = std::find(z.layers.begin(), z.layers.end(), layer) != z.layers.end();
            if (z.is_keepout) {
                if (!on_layer || z.outline_um.size() < 3) continue;
                const Shape ksh = Shape::polygon(z.outline_um);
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
            const double other_clr = std::max(
                net_clearance_um(rules, z.net_name, layer, opt.min_clearance_um), z.clearance_um);
            const double req = std::max(base_clr, other_clr) + opt.clearance_margin_um;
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
        const double req_gfx = base_clr + opt.clearance_margin_um;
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
        std::string desired;
        if (!target_multiline) {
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

// ---------------------------------------------------------------------------
// Reference-designator & net-name classification for decoupling audit
// ---------------------------------------------------------------------------

bool is_active_ic_reference(std::string_view ref) {
    if (ref.size() < 2) return false;
    const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(ref[0])));
    if (c0 == 'U' && std::isdigit(static_cast<unsigned char>(ref[1]))) return true;
    if (ref.size() >= 3 && c0 == 'I' &&
        static_cast<char>(std::toupper(static_cast<unsigned char>(ref[1]))) == 'C' &&
        std::isdigit(static_cast<unsigned char>(ref[2]))) {
        return true;
    }
    return false;
}

bool is_capacitor_reference(std::string_view ref) {
    if (ref.size() < 2) return false;
    const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(ref[0])));
    return c0 == 'C' && std::isdigit(static_cast<unsigned char>(ref[1]));
}

std::string strip_hierarchy_prefix(std::string_view net_name) {
    const std::size_t slash = net_name.rfind('/');
    std::string_view leaf = (slash == std::string_view::npos) ? net_name : net_name.substr(slash + 1);
    while (!leaf.empty() && leaf.front() == '~') leaf.remove_prefix(1);
    return to_upper_ascii(leaf);
}

std::vector<std::string> split_net_tokens(std::string_view upper_leaf) {
    std::vector<std::string> toks;
    std::string cur;
    for (char c : upper_leaf) {
        if (c == '_' || c == '-' || c == ' ' || c == '.' || c == '(' || c == ')') {
            if (!cur.empty()) {
                toks.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) toks.push_back(cur);
    return toks;
}

bool has_non_rail_signal_token(const std::vector<std::string>& toks) {
    static const std::set<std::string> kSignalSuffixes = {
        "EN", "ENABLE", "PG", "PGOOD", "PGD", "FLT", "FAULT", "FB", "SENSE", "SW", "BST", "BOOT",
        "COMP", "SS", "LIM", "MON", "DET", "DETECT", "STAT", "RST", "RESET", "CLK", "SDA", "SCL",
        "TX", "RX", "INT", "IRQ", "CS", "MOSI", "MISO", "SCK", "PWM", "ADC", "DAC", "P", "N",
        "DP", "DM", "DN", "D+", "D-", "SHDN", "ALERT", "GOOD", "OK", "CTRL", "SEL", "MODE",
    };
    for (std::size_t i = 1; i < toks.size(); ++i) {
        if (kSignalSuffixes.count(toks[i]) > 0) return true;
    }
    return false;
}

// Shortest routed copper path length along `net_name` from `start_pos` to each target position
// in `target_positions`. Returns std::nullopt if no target is reachable via routed copper.
std::optional<std::pair<std::size_t, double>> shortest_routed_copper_distance(
    const KiCadPcb& pcb, std::string_view net_name, Vec2 start_pos,
    const std::vector<Vec2>& target_positions) {
    const auto segs = pcb.segments_on_net(net_name);
    if (segs.empty() || target_positions.empty()) return std::nullopt;
    const auto vias = pcb.vias_on_net(net_name);

    // Deterministic quantized node table: (layer, round_um(x), round_um(y)).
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
    std::vector<std::vector<std::pair<std::size_t, double>>> adj;

    auto get_or_add = [&](const std::string& layer, Vec2 p) -> std::size_t {
        NodeKey k{layer, static_cast<long long>(std::llround(p.x)), static_cast<long long>(std::llround(p.y))};
        auto it = key_to_id.find(k);
        if (it != key_to_id.end()) return it->second;
        const std::size_t id = node_pos.size();
        key_to_id.emplace(std::move(k), id);
        node_pos.push_back(p);
        node_layer.push_back(layer);
        adj.emplace_back();
        return id;
    };

    for (const auto* seg : segs) {
        const std::size_t u = get_or_add(seg->layer, seg->start_um);
        const std::size_t v = get_or_add(seg->layer, seg->end_um);
        const double w = seg->length_um();
        adj[u].push_back({v, w});
        adj[v].push_back({u, w});
    }

    // Connect co-located layer nodes through vias on this net (0 planar distance).
    for (const auto* via : vias) {
        std::vector<std::size_t> via_nodes;
        for (const auto& l : via->span_layers) {
            const std::size_t id = get_or_add(l, via->position_um);
            via_nodes.push_back(id);
        }
        // Also link any existing segment endpoint within via radius on a spanned layer.
        const double via_r = std::max(kConnectTolUm, 0.5 * via->size_um);
        for (std::size_t id = 0; id < node_pos.size(); ++id) {
            if (!via->spans_layer(node_layer[id])) continue;
            if (norm(node_pos[id] - via->position_um) <= via_r) {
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

    // Connect pad positions (start + targets) to nearby segment endpoints or interior segment projections.
    auto attach_pad_nodes = [&](Vec2 pos, double snap_um) -> std::vector<std::pair<std::size_t, double>> {
        std::vector<std::pair<std::size_t, double>> hits;
        for (std::size_t id = 0; id < node_pos.size(); ++id) {
            const double d = norm(node_pos[id] - pos);
            if (d <= snap_um) hits.push_back({id, d});
        }
        return hits;
    };

    constexpr double kPadSnapUm = 500.0;
    const auto start_hits = attach_pad_nodes(start_pos, kPadSnapUm);
    if (start_hits.empty()) return std::nullopt;

    // Map each node to the target indices it snaps to.
    std::vector<std::vector<std::pair<std::size_t, double>>> node_targets(node_pos.size());
    bool any_target_attached = false;
    for (std::size_t ti = 0; ti < target_positions.size(); ++ti) {
        const auto thits = attach_pad_nodes(target_positions[ti], kPadSnapUm);
        for (const auto& [nid, d] : thits) {
            node_targets[nid].push_back({ti, d});
            any_target_attached = true;
        }
    }
    if (!any_target_attached) return std::nullopt;

    // Deterministic Dijkstra (ties broken by node id).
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

    double best_dist = kInf;
    std::size_t best_target = 0;
    while (!pq.empty()) {
        const auto [du, u] = pq.top();
        pq.pop();
        if (du > dist[u] + 1e-9) continue;
        if (du >= best_dist) break;
        for (const auto& [ti, td] : node_targets[u]) {
            const double total = du + td;
            if (total < best_dist - 1e-9 || (std::abs(total - best_dist) <= 1e-9 && ti < best_target)) {
                best_dist = total;
                best_target = ti;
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

    if (!std::isfinite(best_dist)) return std::nullopt;
    return std::make_pair(best_target, best_dist);
}

}  // namespace

// ---------------------------------------------------------------------------
// Public enum name helpers
// ---------------------------------------------------------------------------

const char* teardrop_anchor_kind_name(TeardropAnchorKind kind) {
    switch (kind) {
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

    auto emit_pts = [&](std::ostringstream& os) {
        os << ind3 << "(pts" << nl;
        for (std::size_t i = 0; i < td.polygon_um.size(); ++i) {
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
    os << ind2 << "(name \"$teardrop_padvia$\")" << nl;
    os << ind2 << "(hatch none 0.1)" << nl;
    os << ind2 << "(priority " << priority << ")" << nl;
    os << ind2 << "(attr" << nl;
    os << ind3 << "(teardrop" << nl;
    os << ind4 << "(type padvia)" << nl;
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
    emit_pts(os);
    os << ind2 << ")" << nl;
    os << ind2 << "(filled_polygon" << nl;
    os << ind3 << "(layer " << quote_kicad_string(td.layer) << ")" << nl;
    emit_pts(os);
    os << ind2 << ")" << nl;
    os << ind << ")";
    return os.str();
}

TeardropPlanResult plan_teardrops(const KiCadPcb& pcb,
                                  const TeardropOptions& opt,
                                  const KiCadDesignRules* rules) {
    TeardropPlanResult res;
    res.options = opt;

    if (!opt.emit_zones || pcb.segments.empty()) {
        return res;
    }

    ClearanceContext clr_ctx(pcb, opt, rules);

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

    auto evaluate_junction = [&](TeardropAnchorKind kind, const std::string& fp_ref,
                                 const std::string& pad_num, const std::string& anchor_uuid,
                                 const std::string& net_name, int net_id,
                                 const std::string& layer, Vec2 anchor_pt,
                                 double diam_perp_um, double radius_along_um,
                                 const KiCadSegment& seg, Vec2 far_pt, bool enabled) {
        ++res.junctions_evaluated;
        if (!enabled) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::Disabled, 0.0, 0.0, "target toggle disabled");
            return;
        }

        const Vec2 dv = far_pt - anchor_pt;
        const double seg_len = norm(dv);
        if (seg_len <= 1.0) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::TooShort, 0.0, 0.0, "zero-length segment");
            return;
        }
        const Vec2 u = dv * (1.0 / seg_len);

        if (diam_perp_um <= 1.0 || seg.width_um / diam_perp_um >= opt.filter_ratio) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::FilterRatio, 0.0, 0.0,
                        "track width ratio >= filter_ratio");
            return;
        }

        const double max_w = std::max(0.0, opt.max_width_mm) * 1000.0;
        const double desired_base_w = std::min({diam_perp_um * opt.best_width_ratio,
                                                max_w,
                                                diam_perp_um * 0.96});
        if (desired_base_w <= seg.width_um + 2.0) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::FilterRatio, 0.0, 0.0,
                        "base width does not exceed track width");
            return;
        }

        const double max_l = std::max(0.0, opt.max_length_mm) * 1000.0;
        const double desired_protrusion = std::min(diam_perp_um * opt.best_length_ratio, max_l);
        if (desired_protrusion <= 10.0) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::TooShort, 0.0, 0.0, "desired length <= 10 um");
            return;
        }

        double avail_len = seg_len;
        bool used_two = false;
        const double desired_total = radius_along_um + desired_protrusion;
        if (avail_len < desired_total && opt.allow_two_segments) {
            const double cont = find_continuation_length(pcb, seg, far_pt, u, kConnectTolUm);
            if (cont > 1.0) {
                avail_len += cont;
                used_two = true;
            }
        }

        const double total_len = std::min(desired_total, avail_len);
        const double actual_protrusion = total_len - radius_along_um;
        if (actual_protrusion < 15.0) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::TooShort, 0.0, 0.0,
                        "segment too short past anchor boundary");
            return;
        }

        const Vec2 tip_pos = anchor_pt + u * total_len;
        if (clr_ctx.has_existing_teardrop_at(layer, net_name, anchor_pt, tip_pos)) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::ExistingTeardrop, 0.0, 0.0,
                        "teardrop zone already present at junction");
            return;
        }

        auto poly_pts = build_teardrop_polygon(anchor_pt, u, desired_base_w, seg.width_um,
                                               total_len, opt.curved_edges, opt.curved_edge_steps);
        if (poly_pts.size() < 4) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, TeardropSkipReason::InvalidGeometry, 0.0, 0.0,
                        "degenerate teardrop polygon");
            return;
        }

        const Shape poly_shape = Shape::polygon(poly_pts);
        const Box poly_box = poly_shape.bbox();
        const auto check = clr_ctx.check_polygon(poly_shape, poly_box, layer, net_name);
        if (!check.ok) {
            record_skip(kind, fp_ref, pad_num, anchor_uuid, net_name, layer,
                        anchor_pt, check.reason, check.required_um, check.observed_um, check.detail);
            return;
        }

        // Deterministic RFC-4122 UUIDv5 keyed on junction geometry and net/layer identity.
        std::ostringstream key;
        key << "teardrop|" << layer << "|" << teardrop_anchor_kind_name(kind) << "|"
            << fp_ref << ":" << pad_num << "|"
            << format_mm(anchor_pt.x) << "," << format_mm(anchor_pt.y) << "|"
            << format_mm(tip_pos.x) << "," << format_mm(tip_pos.y);

        GeneratedTeardrop td;
        td.anchor_kind = kind;
        td.footprint_ref = fp_ref;
        td.pad_number = pad_num;
        td.anchor_uuid = anchor_uuid;
        td.zone_uuid = deterministic_zone_uuid(net_name, key.str(), 0);
        td.net_name = net_name;
        td.net_id = net_id;
        td.layer = layer;
        td.anchor_pos_um = anchor_pt;
        td.tip_pos_um = tip_pos;
        td.length_um = total_len;
        td.base_width_um = desired_base_w;
        td.track_width_um = seg.width_um;
        td.used_two_segments = used_two;
        td.curved = opt.curved_edges;
        td.polygon_um = std::move(poly_pts);

        res.generated.push_back(std::move(td));
        ++res.teardrops_generated;
        if (kind == TeardropAnchorKind::Pad) ++res.pad_teardrops_generated;
        else ++res.via_teardrops_generated;
    };

    // 1. Evaluate all pad-to-track junctions.
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty() || pad.pad_type == "np_thru_hole") continue;
            const bool is_pth = (pad.pad_type == "thru_hole");
            const bool is_smd = (pad.pad_type == "smd" || pad.pad_type == "connect");
            const bool pad_enabled = opt.enable_pads &&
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
                                      diam_perp, rad_along, *seg, far_pt, pad_enabled);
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
                                  via.size_um, via_r, *seg, far_pt, opt.enable_vias);
            }
        }
    }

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
    TeardropPlanResult plan = plan_teardrops(pcb, opt, rules);
    KiCadEditSet edits;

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
                    if (padn->size() < 4) continue;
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
                if (via.locked) continue;  // preserve locked vias verbatim
                if (via.top_level_index == 0 || via.top_level_index >= pcb.root.size()) continue;
                const auto& via_node = pcb.root.items[via.top_level_index];
                if (node_has_locked_yes(via_node)) continue;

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

    if (out_plan) *out_plan = plan;
    return pcb.write_with_edits(edits);
}

// ---------------------------------------------------------------------------
// 2. Copperhead `fab-rules.max-drill` & `min-drill` Audit
// ---------------------------------------------------------------------------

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

    auto check_limits = [&](DrillEntityKind kind, const std::string& fp_ref,
                            const std::string& pad_num, const std::string& net_name,
                            const std::string& uuid, Vec2 pos,
                            double d_primary, double d_secondary) {
        const double d_min = (d_secondary > 0.0) ? std::min(d_primary, d_secondary) : d_primary;
        const double d_max = (d_secondary > 0.0) ? std::max(d_primary, d_secondary) : d_primary;
        observe_drill(d_min, d_max);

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

            check_limits(kind, fp.reference, pad.pad_number, pad.net_name,
                         pad.uuid, pad.position_um, d1, d2);
        }
    }

    // Inspect all vias.
    for (const auto& via : pcb.vias) {
        if (via.drill_um <= 0.0) continue;
        ++rep.total_drills_checked;
        ++rep.via_drills_checked;
        check_limits(DrillEntityKind::Via, "", "", via.net_name, via.uuid,
                     via.position_um, via.drill_um, 0.0);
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
// 3. Copperhead `decoupling-review.net-uncoupled` & Proximity PI Audit
// ---------------------------------------------------------------------------

bool is_canonical_ground_net(std::string_view net_name) {
    if (net_name.empty()) return false;
    const std::string leaf = strip_hierarchy_prefix(net_name);
    if (leaf.empty()) return false;
    if (leaf.rfind("UNCONNECTED-", 0) == 0 || leaf.rfind("NET-(", 0) == 0) return false;

    const auto toks = split_net_tokens(leaf);
    if (toks.empty()) return false;
    if (has_non_rail_signal_token(toks)) return false;

    static const std::set<std::string> kExactGnd = {
        "GND", "AGND", "DGND", "PGND", "SGND", "CGND", "FGND", "MGND",
        "GNDA", "GNDD", "GNDP", "GNDS", "GNDREF", "GND1", "GND2", "GND3",
        "VSS", "AVSS", "DVSS", "PVSS", "VSSA", "VSSD", "VSSIO", "0V", "EARTH",
    };
    if (kExactGnd.count(leaf) > 0) return true;
    for (const auto& t : toks) {
        if (t == "GND" || t == "AGND" || t == "DGND" || t == "PGND" || t == "VSS" || t == "AVSS" || t == "DVSS") {
            return true;
        }
    }
    return false;
}

bool is_canonical_supply_net(std::string_view net_name) {
    if (net_name.empty()) return false;
    if (is_canonical_ground_net(net_name)) return false;
    const std::string leaf = strip_hierarchy_prefix(net_name);
    if (leaf.empty()) return false;
    if (leaf.rfind("UNCONNECTED-", 0) == 0 || leaf.rfind("NET-(", 0) == 0) return false;

    const auto toks = split_net_tokens(leaf);
    if (toks.empty()) return false;
    if (has_non_rail_signal_token(toks)) return false;

    // Voltage-prefixed rails: +3V3, +5V, +1V8, +1V2, +5V_USB, +3.3V, -5V, +12V, etc.
    if ((leaf[0] == '+' || leaf[0] == '-') && leaf.size() >= 2 &&
        std::isdigit(static_cast<unsigned char>(leaf[1]))) {
        return true;
    }

    const std::string& first = toks[0];
    // Bare voltage token like "3V3", "5V", "1V8", "1V2", "2V5", "12V", "3V3_DIG".
    if (first.size() >= 2 && std::isdigit(static_cast<unsigned char>(first[0]))) {
        const std::size_t vpos = first.find('V');
        if (vpos != std::string::npos && vpos >= 1) {
            bool all_digits_before = true;
            for (std::size_t i = 0; i < vpos; ++i) {
                if (!std::isdigit(static_cast<unsigned char>(first[i]))) {
                    all_digits_before = false;
                    break;
                }
            }
            if (all_digits_before) return true;
        }
    }

    static const std::set<std::string> kSupplyTokens = {
        "VCC", "VDD", "VCCA", "VCCD", "VCCP", "VCCIO", "VCCINT", "VCCAUX",
        "VDDA", "VDDD", "VDDP", "VDDQ", "VDDIO", "VDDCORE", "VDDC", "VDDUSB", "VDDMCU",
        "AVCC", "DVCC", "AVDD", "DVDD", "PVDD", "IOVDD", "CVDD", "SVDD",
        "VBUS", "VUSB", "VBAT", "VBATT", "VIN", "VOUT", "VSYS", "VREF", "VPP", "VEE", "VAA",
        "V3V3", "V5V", "V1V8", "V1V2", "V2V5", "V3V", "PWR", "POWER",
    };
    if (kSupplyTokens.count(first) > 0) return true;

    // Prefix match for VDD*, VCC* (e.g. VDD3V3, VCC5V, VDD1V8) where suffix is numeric/voltage.
    if ((first.rfind("VDD", 0) == 0 || first.rfind("VCC", 0) == 0) && first.size() > 3) {
        const char next = first[3];
        if (std::isdigit(static_cast<unsigned char>(next))) return true;
    }
    return false;
}

DecouplingAuditReport audit_decoupling_proximity(const KiCadPcb& pcb,
                                                 const DecouplingAuditOptions& opt) {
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
    std::map<std::string, std::vector<DecouplingCapacitor>> caps_by_supply;
    for (const auto& fp : pcb.footprints) {
        if (!is_capacitor_reference(fp.reference)) continue;
        std::vector<const KiCadPad*> cu_pads;
        std::set<std::string> uniq_nums;
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole") continue;
            cu_pads.push_back(&pad);
            uniq_nums.insert(pad.pad_number);
        }
        if (uniq_nums.size() != 2 || cu_pads.size() < 2) continue;

        const KiCadPad* p0 = cu_pads[0];
        const KiCadPad* p1 = nullptr;
        for (std::size_t i = 1; i < cu_pads.size(); ++i) {
            if (cu_pads[i]->pad_number != p0->pad_number) {
                p1 = cu_pads[i];
                break;
            }
        }
        if (!p1) continue;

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

        caps_by_supply[cap.supply_net].push_back(cap);
        rep.capacitors.push_back(std::move(cap));
    }

    std::sort(rep.capacitors.begin(), rep.capacitors.end(),
              [](const DecouplingCapacitor& a, const DecouplingCapacitor& b) {
                  return std::tie(a.supply_net, a.reference) < std::tie(b.supply_net, b.reference);
              });
    for (auto& [net, vec] : caps_by_supply) {
        std::sort(vec.begin(), vec.end(), [](const DecouplingCapacitor& a, const DecouplingCapacitor& b) {
            return a.reference < b.reference;
        });
    }
    rep.decoupling_caps_found = static_cast<int>(rep.capacitors.size());

    const double max_euclid_um = opt.max_distance_mm * 1000.0;
    const double max_routed_um = opt.max_routed_distance_mm.has_value()
                                     ? (*opt.max_routed_distance_mm * 1000.0)
                                     : max_euclid_um;

    // 2. Audit every supply pin on every active IC (`U*` / `IC*` with >= min_ic_pins copper pads).
    for (const auto& fp : pcb.footprints) {
        if (!is_active_ic_reference(fp.reference)) continue;
        int cu_pin_count = 0;
        for (const auto& pad : fp.pads) {
            if (pad.pad_type != "np_thru_hole") ++cu_pin_count;
        }
        if (cu_pin_count < opt.min_ic_pins) continue;
        ++rep.active_ics_checked;

        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole" || pad.net_name.empty()) continue;
            if (!is_supply(pad.net_name)) continue;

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
            std::vector<Vec2> cap_supply_positions;
            cap_supply_positions.reserve(caps.size());

            for (std::size_t i = 0; i < caps.size(); ++i) {
                cap_supply_positions.push_back(caps[i].supply_pad_pos_um);
                const double d = norm(pad.position_um - caps[i].supply_pad_pos_um);
                if (d < best_euclid - 1e-9 ||
                    (std::abs(d - best_euclid) <= 1e-9 && caps[i].reference < caps[best_idx].reference)) {
                    best_euclid = d;
                    best_idx = i;
                }
            }

            std::optional<double> routed_dist;
            std::size_t routed_cap_idx = best_idx;
            if (opt.check_routed_path_distance) {
                const auto rd = shortest_routed_copper_distance(
                    pcb, pad.net_name, pad.position_um, cap_supply_positions);
                if (rd.has_value()) {
                    routed_cap_idx = rd->first;
                    routed_dist = rd->second;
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
                f.nearest_cap_ref = caps[best_idx].reference;
                f.nearest_cap_ground_net = caps[best_idx].ground_net;
                f.euclidean_distance_um = best_euclid;
                f.routed_distance_um = routed_dist;
                f.threshold_um = max_euclid_um;
                f.distance_basis = "euclidean";
                f.message = "IC " + fp.reference + " pin " + pad.pad_number + " (" + pad.net_name +
                            ") nearest decoupling capacitor " + caps[best_idx].reference + " is " +
                            format_mm(best_euclid) + " mm away (limit " + format_mm(max_euclid_um) + " mm)";
                rep.findings.push_back(std::move(f));
                ++rep.distant_decoupling_findings;
            } else if (routed_dist.has_value() && *routed_dist > max_routed_um + kEpsUm) {
                DecouplingFinding f;
                f.rule_id = "decoupling-review.decoupling-too-far";
                f.severity = "major";
                f.kind = DecouplingIssueKind::DecouplingTooFar;
                f.ic_ref = fp.reference;
                f.pin_number = pad.pad_number;
                f.pin_function = pad.pin_function;
                f.net_name = pad.net_name;
                f.pin_pos_um = pad.position_um;
                f.nearest_cap_ref = caps[routed_cap_idx].reference;
                f.nearest_cap_ground_net = caps[routed_cap_idx].ground_net;
                f.euclidean_distance_um = best_euclid;
                f.routed_distance_um = routed_dist;
                f.threshold_um = max_routed_um;
                f.distance_basis = "routed_copper";
                f.message = "IC " + fp.reference + " pin " + pad.pad_number + " (" + pad.net_name +
                            ") routed copper path to decoupling capacitor " + caps[routed_cap_idx].reference +
                            " is " + format_mm(*routed_dist) + " mm (limit " + format_mm(max_routed_um) + " mm)";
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
        os << "]\n";
        os << "  },\n";
    }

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
