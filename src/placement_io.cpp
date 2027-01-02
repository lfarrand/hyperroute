// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "board_shapes.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_reuse.hpp"
#include "kr/placement_rules.hpp"
#include "kr/thermal_dc.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kArcSagittaUm = 1.0;
constexpr double kChainTolUm = 10.0;
constexpr double kPoseTolUm = 1e-6;
constexpr double kAngleTolDeg = 1e-6;

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// Locale-independent fixed-point formatter using C++20 std::to_chars.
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

std::string format_angle_classic(double deg) {
    return format_double_classic(normalize_angle_deg(deg), 6);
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

Vec2 local_to_world(Vec2 fp_pos, double fp_rot_deg, Vec2 local_um) {
    return fp_pos + kicad_rotate_vec(local_um, fp_rot_deg);
}

bool read_xy_um(const KiCadSExpr* node, Vec2& out_um) {
    if (!node || !node->is_list || node->size() < 3) return false;
    if (node->items[1].is_list || node->items[2].is_list) return false;
    double x = 0.0, y = 0.0;
    if (!parse_number(node->items[1].atom, x) || !parse_number(node->items[2].atom, y)) return false;
    out_um = {x * 1000.0, y * 1000.0};
    return true;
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

std::string read_node_uuid(const KiCadSExpr& node) {
    for (const char* key : {"uuid", "id", "tstamp"}) {
        if (const auto* u = node.find(key); u && u->size() >= 2 && !u->items[1].is_list) {
            return u->items[1].atom;
        }
    }
    return {};
}

std::string read_node_layer(const KiCadSExpr& node) {
    if (const auto* ln = node.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
        return ln->items[1].atom;
    }
    return {};
}

double wrap_0_2pi(double a) {
    double r = std::fmod(a, kTwoPi);
    if (r < 0.0) r += kTwoPi;
    return r;
}

std::vector<Vec2> tessellate_arc_3pt(Vec2 start, Vec2 mid, Vec2 end) {
    const double d =
        2.0 * (start.x * (mid.y - end.y) + mid.x * (end.y - start.y) + end.x * (start.y - mid.y));
    if (std::abs(d) < 1e-6) {
        return {start, mid, end};
    }
    const double s2 = start.x * start.x + start.y * start.y;
    const double m2 = mid.x * mid.x + mid.y * mid.y;
    const double e2 = end.x * end.x + end.y * end.y;
    const Vec2 center{
        (s2 * (mid.y - end.y) + m2 * (end.y - start.y) + e2 * (start.y - mid.y)) / d,
        (s2 * (end.x - mid.x) + m2 * (start.x - end.x) + e2 * (mid.x - start.x)) / d,
    };
    const double r = norm(start - center);
    if (!(r > 1e-6) || !std::isfinite(r)) {
        return {start, mid, end};
    }
    const double ang_s = std::atan2(start.y - center.y, start.x - center.x);
    const double ang_m = std::atan2(mid.y - center.y, mid.x - center.x);
    const double ang_e = std::atan2(end.y - center.y, end.x - center.x);

    const double ccw_se = wrap_0_2pi(ang_e - ang_s);
    const double ccw_sm = wrap_0_2pi(ang_m - ang_s);
    double sweep = (ccw_sm <= ccw_se + 1e-9) ? ccw_se : -(kTwoPi - ccw_se);
    if (std::abs(sweep) < 1e-9) return {start, end};

    const int segs = arc_chord_count(r, sweep, kArcSagittaUm, 8);

    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(segs) + 1u);
    pts.push_back(start);
    for (int i = 1; i < segs; ++i) {
        const double ang = ang_s + sweep * (static_cast<double>(i) / static_cast<double>(segs));
        pts.push_back({center.x + r * std::cos(ang), center.y + r * std::sin(ang)});
    }
    pts.push_back(end);
    return pts;
}

std::vector<Vec2> tessellate_arc_legacy(Vec2 center, Vec2 arc_start, double sweep_deg) {
    const double r = norm(arc_start - center);
    if (!(r > 1e-6) || std::abs(sweep_deg) < 1e-9) return {arc_start};
    const double ang0 = std::atan2(arc_start.y - center.y, arc_start.x - center.x);
    const double sweep = sweep_deg * (kPi / 180.0);
    const int segs = arc_chord_count(r, sweep, kArcSagittaUm, 8);
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(segs) + 1u);
    for (int i = 0; i <= segs; ++i) {
        const double ang = ang0 + sweep * (static_cast<double>(i) / static_cast<double>(segs));
        pts.push_back({center.x + r * std::cos(ang), center.y + r * std::sin(ang)});
    }
    return pts;
}

std::vector<Vec2> tessellate_circle(Vec2 center, double radius) {
    if (!(radius > 1e-6)) return {};
    const int segs = arc_chord_count(radius, kTwoPi, kArcSagittaUm, 24);
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(segs));
    for (int i = 0; i < segs; ++i) {
        const double ang = kTwoPi * (static_cast<double>(i) / static_cast<double>(segs));
        pts.push_back({center.x + radius * std::cos(ang), center.y + radius * std::sin(ang)});
    }
    return pts;
}

std::vector<Vec2> dedup_ring(const std::vector<Vec2>& raw) {
    std::vector<Vec2> out;
    out.reserve(raw.size());
    for (const Vec2& p : raw) {
        if (out.empty() || norm(p - out.back()) > 1e-3) {
            out.push_back(p);
        }
    }
    while (out.size() >= 2 && norm(out.front() - out.back()) <= 1e-3) {
        out.pop_back();
    }
    return out;
}

double polygon_abs_area(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double area2 = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % n];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * std::abs(area2);
}

struct ChainResult {
    std::vector<std::vector<Vec2>> closed_loops;
    std::vector<std::vector<Vec2>> open_polylines;
};

ChainResult chain_polylines_into_loops(const std::vector<std::vector<Vec2>>& polylines) {
    ChainResult result;
    std::vector<std::uint8_t> used(polylines.size(), std::uint8_t{0});

    for (std::size_t seed = 0; seed < polylines.size(); ++seed) {
        if (used[seed]) continue;
        if (polylines[seed].size() < 2) {
            used[seed] = std::uint8_t{1};
            continue;
        }
        used[seed] = std::uint8_t{1};
        std::vector<Vec2> chain = polylines[seed];

        bool closed = (chain.size() >= 3 && norm(chain.front() - chain.back()) <= kChainTolUm);
        while (!closed) {
            double best_dist = kChainTolUm + 1.0;
            std::size_t best_idx = polylines.size();
            bool best_reverse = false;
            bool best_prepend = false;

            for (std::size_t j = 0; j < polylines.size(); ++j) {
                if (used[j] || polylines[j].size() < 2) continue;
                const Vec2& jf = polylines[j].front();
                const Vec2& jb = polylines[j].back();
                const double d_back_f = norm(chain.back() - jf);
                if (d_back_f < best_dist) {
                    best_dist = d_back_f;
                    best_idx = j;
                    best_reverse = false;
                    best_prepend = false;
                }
                const double d_back_b = norm(chain.back() - jb);
                if (d_back_b < best_dist) {
                    best_dist = d_back_b;
                    best_idx = j;
                    best_reverse = true;
                    best_prepend = false;
                }
                const double d_front_b = norm(chain.front() - jb);
                if (d_front_b < best_dist) {
                    best_dist = d_front_b;
                    best_idx = j;
                    best_reverse = false;
                    best_prepend = true;
                }
                const double d_front_f = norm(chain.front() - jf);
                if (d_front_f < best_dist) {
                    best_dist = d_front_f;
                    best_idx = j;
                    best_reverse = true;
                    best_prepend = true;
                }
            }
            if (best_idx == polylines.size() || best_dist > kChainTolUm) break;

            used[best_idx] = std::uint8_t{1};
            std::vector<Vec2> seg = polylines[best_idx];
            if (best_reverse) std::reverse(seg.begin(), seg.end());

            if (best_prepend) {
                if (!seg.empty() && norm(seg.back() - chain.front()) <= kChainTolUm) {
                    seg.pop_back();
                }
                seg.insert(seg.end(), chain.begin(), chain.end());
                chain = std::move(seg);
            } else {
                const std::size_t start_k =
                    (!seg.empty() && norm(chain.back() - seg.front()) <= kChainTolUm) ? 1u : 0u;
                chain.insert(chain.end(), seg.begin() + static_cast<std::ptrdiff_t>(start_k), seg.end());
            }

            if (chain.size() >= 3 && norm(chain.front() - chain.back()) <= kChainTolUm) {
                closed = true;
            }
        }

        if (closed) {
            auto ring = dedup_ring(chain);
            if (ring.size() >= 3 && polygon_abs_area(ring) > 1e-3) {
                result.closed_loops.push_back(std::move(ring));
            }
        } else {
            result.open_polylines.push_back(std::move(chain));
        }
    }
    return result;
}

struct GraphicLoopCandidate {
    std::vector<Vec2> poly;
    std::optional<Shape> exact_circle;
    double area = 0.0;
};

// Extract graphic primitives from an AST node (`gr_*` or `fp_*`) on `target_layer`.
// If `transform_world` is true, coordinates are transformed from footprint-local to world.
void collect_graphic_node(const KiCadSExpr& node, bool transform_world, Vec2 fp_pos, double fp_rot_deg,
                          std::vector<std::vector<Vec2>>& open_polylines,
                          std::vector<GraphicLoopCandidate>& closed_candidates) {
    const std::string& h = node.head();
    auto xform = [&](Vec2 p) -> Vec2 {
        return transform_world ? local_to_world(fp_pos, fp_rot_deg, p) : p;
    };

    if (h == "gr_line" || h == "fp_line") {
        Vec2 s, e;
        if (read_xy_um(node.find("start"), s) && read_xy_um(node.find("end"), e)) {
            open_polylines.push_back({xform(s), xform(e)});
        }
    } else if (h == "gr_arc" || h == "fp_arc") {
        Vec2 s, m, e;
        if (read_xy_um(node.find("start"), s) && read_xy_um(node.find("mid"), m) &&
            read_xy_um(node.find("end"), e)) {
            open_polylines.push_back(tessellate_arc_3pt(xform(s), xform(m), xform(e)));
        } else if (read_xy_um(node.find("start"), s) && read_xy_um(node.find("end"), e)) {
            if (const auto* ang_node = node.find("angle");
                ang_node && ang_node->size() >= 2 && !ang_node->items[1].is_list) {
                double ang_deg = 0.0;
                if (parse_number(ang_node->items[1].atom, ang_deg)) {
                    auto pts = tessellate_arc_legacy(s, e, ang_deg);
                    for (auto& pt : pts) pt = xform(pt);
                    if (pts.size() >= 2) open_polylines.push_back(std::move(pts));
                }
            }
        }
    } else if (h == "gr_rect" || h == "fp_rect") {
        Vec2 s, e;
        if (read_xy_um(node.find("start"), s) && read_xy_um(node.find("end"), e)) {
            std::vector<Vec2> rect = {
                xform({s.x, s.y}),
                xform({e.x, s.y}),
                xform({e.x, e.y}),
                xform({s.x, e.y}),
            };
            rect = dedup_ring(rect);
            const double area = polygon_abs_area(rect);
            if (rect.size() >= 3 && area > 1e-3) {
                closed_candidates.push_back({std::move(rect), std::nullopt, area});
            }
        }
    } else if (h == "gr_poly" || h == "fp_poly") {
        if (const auto* pts_node = node.find("pts")) {
            std::vector<Vec2> pts;
            for (std::size_t k = 1; k < pts_node->size(); ++k) {
                const auto& pt = pts_node->items[k];
                if (!pt.is_list) continue;
                if (pt.head() == "xy") {
                    Vec2 p;
                    if (read_xy_um(&pt, p)) pts.push_back(xform(p));
                } else if (pt.head() == "arc") {
                    Vec2 s, m, e;
                    if (read_xy_um(pt.find("start"), s) && read_xy_um(pt.find("mid"), m) &&
                        read_xy_um(pt.find("end"), e)) {
                        auto arc_pts = tessellate_arc_3pt(xform(s), xform(m), xform(e));
                        pts.insert(pts.end(), arc_pts.begin(), arc_pts.end());
                    }
                }
            }
            pts = dedup_ring(pts);
            const double area = polygon_abs_area(pts);
            if (pts.size() >= 3 && area > 1e-3) {
                closed_candidates.push_back({std::move(pts), std::nullopt, area});
            }
        }
    } else if (h == "gr_circle" || h == "fp_circle") {
        Vec2 c, e;
        if (read_xy_um(node.find("center"), c) && read_xy_um(node.find("end"), e)) {
            const Vec2 wc = xform(c);
            const Vec2 we = xform(e);
            const double r = norm(we - wc);
            if (r > 1e-3) {
                auto poly = tessellate_circle(wc, r);
                const double area = kPi * r * r;
                closed_candidates.push_back({std::move(poly), Shape::circle(wc, r), area});
            }
        }
    }
}

// KiCad 6 and older files give the width without the stroke node.
double read_line_width_um(const KiCadSExpr& node) {
    const auto* stroke = node.find("stroke");
    const auto* width = (stroke ? *stroke : node).find("width");
    double mm = 0.0;
    if (width == nullptr || width->size() < 2 || !parse_number(width->items[1].atom, mm)) return 0.0;
    return std::max(0.0, mm * 1000.0);
}

// Extract one shape of the board edge. Arcs and curves become chords with an error of at most
// kArcSagittaUm. A cutout from a full circle stays exact.
void collect_edge_node(const KiCadSExpr& node, bool transform_world, Vec2 fp_pos, double fp_rot_deg,
                       std::vector<std::vector<Vec2>>& open_polylines,
                       std::vector<GraphicLoopCandidate>& closed_candidates, std::vector<Box>& skipped,
                       double& line_width_um) {
    using Kind = detail::OutlineShape::Kind;
    const auto shape = detail::read_outline_shape(
        node, [&](Vec2 p) { return transform_world ? local_to_world(fp_pos, fp_rot_deg, p) : p; });
    if (shape.kind == Kind::NotEdge) return;
    const std::size_t before = open_polylines.size() + closed_candidates.size();
    if (shape.kind == Kind::Curve) {
        double error = 0.0;
        open_polylines.push_back(detail::curve_points(shape.control, kArcSagittaUm, error));
    } else if (shape.kind == Kind::Circle) {
        closed_candidates.push_back({tessellate_circle(shape.center, shape.radius_um),
                                     Shape::circle(shape.center, shape.radius_um),
                                     kPi * shape.radius_um * shape.radius_um});
    } else if (shape.kind == Kind::Unsupported) {
        if (detail::is_old_arc(node))
            collect_graphic_node(node, transform_world, fp_pos, fp_rot_deg, open_polylines, closed_candidates);
    } else {
        std::vector<Vec2> pts;
        for (const auto& e : shape.edges) {
            const auto part = e.mid ? tessellate_arc_3pt(e.a, *e.mid, e.b) : std::vector<Vec2>{e.a, e.b};
            pts.insert(pts.end(), part.begin(), part.end());
        }
        if (shape.kind == Kind::Open) {
            open_polylines.push_back(std::move(pts));
        } else {
            pts = dedup_ring(pts);
            const double area = polygon_abs_area(pts);
            if (pts.size() >= 3 && area > 1e-3) closed_candidates.push_back({std::move(pts), std::nullopt, area});
        }
    }
    if (open_polylines.size() + closed_candidates.size() == before) {
        skipped.push_back(shape.box);
    } else {
        line_width_um = std::max(line_width_um, read_line_width_um(node));
    }
}

bool is_courtyard_layer(std::string_view layer, PlacementSide& out_side) {
    if (layer == "F.CrtYd" || layer == "F.Courtyard") {
        out_side = PlacementSide::Front;
        return true;
    }
    if (layer == "B.CrtYd" || layer == "B.Courtyard") {
        out_side = PlacementSide::Back;
        return true;
    }
    return false;
}

void build_courtyard_from_primitives(const std::vector<std::vector<Vec2>>& open_polylines,
                                     const std::vector<GraphicLoopCandidate>& closed_candidates,
                                     PlacementCourtyard& cy) {
    for (const auto& cand : closed_candidates) {
        if (cand.exact_circle) {
            cy.shapes_world.push_back(*cand.exact_circle);
            cy.bbox_um.add(cand.exact_circle->bbox());
        } else if (cand.poly.size() >= 3) {
            cy.polygons_world.push_back(cand.poly);
            Shape s = Shape::polygon(cand.poly);
            cy.bbox_um.add(s.bbox());
            cy.shapes_world.push_back(std::move(s));
        }
    }
    auto chained = chain_polylines_into_loops(open_polylines);
    for (auto& ring : chained.closed_loops) {
        cy.polygons_world.push_back(ring);
        Shape s = Shape::polygon(std::move(ring));
        cy.bbox_um.add(s.bbox());
        cy.shapes_world.push_back(std::move(s));
    }
    for (const auto& open : chained.open_polylines) {
        for (const Vec2& p : open) cy.bbox_um.add(p);
    }
    // Fallback for unclosed corner-bracket courtyards when no closed loop was formed.
    if (cy.shapes_world.empty() && !cy.bbox_um.empty()) {
        if (cy.bbox_um.x1 - cy.bbox_um.x0 > kZeroGap && cy.bbox_um.y1 - cy.bbox_um.y0 > kZeroGap) {
            Shape rect = Shape::rect(cy.bbox_um.x0, cy.bbox_um.y0, cy.bbox_um.x1, cy.bbox_um.y1);
            cy.polygons_world.push_back(rect.pts);
            cy.shapes_world.push_back(std::move(rect));
        } else {
            for (const auto& open : chained.open_polylines) {
                for (std::size_t i = 0; i + 1 < open.size(); ++i) {
                    cy.shapes_world.push_back(Shape::capsule(open[i], open[i + 1], 0.0));
                }
            }
        }
    }
    cy.open_polylines_world = std::move(chained.open_polylines);
}

}  // namespace

std::vector<Shape> extract_pad_copper_shapes(const KiCadPad& kpad, const KiCadSExpr* pad_node,
                                             bool& bounds_complete) {
    // The placement reader uses the nominal rectangle for trapezoids and
    // does not read layer-specific pad stacks. These cannot set an edge gap.
    bounds_complete = pad_node && !pad_node->find("padstack") && !pad_node->find("rect_delta") &&
                      (kpad.pad_shape == "circle" || kpad.pad_shape == "oval" ||
                       kpad.pad_shape == "rect" || kpad.pad_shape == "roundrect" ||
                       kpad.pad_shape == "custom") && kpad.size_um.x > 0 && kpad.size_um.y > 0;
    std::vector<Shape> shapes;
    if (kpad.pad_shape == "custom" && pad_node) {
        if (const auto* prims = pad_node->find("primitives")) {
            for (std::size_t i = 1; i < prims->size(); ++i) {
                const auto& pn = prims->items[i];
                if (!pn.is_list) continue;
                const std::string& ph = pn.head();
                const auto before = shapes.size();
                // Only gr_line below includes the stroke in the copper shape.
                const auto* width = pn.find("width");
                if (pn.find("stroke") || (ph != "gr_line" && width && width->number_at(1) != 0)) {
                    bounds_complete = false;
                }
                auto to_board = [&](Vec2 lp) -> Vec2 {
                    return kpad.position_um + kicad_rotate_vec(lp, kpad.rotation_deg);
                };
                if (ph == "gr_poly") {
                    if (const auto* pts = pn.find("pts")) {
                        if (pts->find("arc")) bounds_complete = false;
                        std::vector<Vec2> ring;
                        for (std::size_t k = 1; k < pts->size(); ++k) {
                            if (pts->items[k].is_list && pts->items[k].head() == "xy") {
                                Vec2 p;
                                if (read_xy_um(&pts->items[k], p)) ring.push_back(to_board(p));
                            }
                        }
                        ring = dedup_ring(ring);
                        if (ring.size() >= 3) shapes.push_back(Shape::polygon(std::move(ring)));
                    }
                } else if (ph == "gr_rect") {
                    Vec2 s, e;
                    if (read_xy_um(pn.find("start"), s) && read_xy_um(pn.find("end"), e)) {
                        shapes.push_back(Shape::polygon(
                            {to_board({s.x, s.y}), to_board({e.x, s.y}), to_board({e.x, e.y}), to_board({s.x, e.y})}));
                    }
                } else if (ph == "gr_circle") {
                    Vec2 c, e;
                    if (read_xy_um(pn.find("center"), c) && read_xy_um(pn.find("end"), e)) {
                        const double r = norm(e - c);
                        shapes.push_back(Shape::circle(to_board(c), r));
                    }
                } else if (ph == "gr_line") {
                    Vec2 s, e;
                    if (read_xy_um(pn.find("start"), s) && read_xy_um(pn.find("end"), e)) {
                        double w_um = 0.0;
                        if (const auto* wn = pn.find("width"); wn && wn->size() >= 2 && !wn->items[1].is_list) {
                            double wmm = 0.0;
                            if (parse_number(wn->items[1].atom, wmm)) w_um = wmm * 1000.0;
                        }
                        shapes.push_back(Shape::capsule(to_board(s), to_board(e), w_um * 0.5));
                    }
                }
                if (shapes.size() == before) bounds_complete = false;
            }
        }
    }
    if (kpad.size_um.x > 0.0 || kpad.size_um.y > 0.0) {
        shapes.push_back(kpad.copper_shape_world());
    } else if (shapes.empty()) {
        shapes.push_back(Shape::circle(kpad.position_um, std::max(0.0, kpad.drill_um * 0.5)));
    }
    return shapes;
}

namespace {

std::vector<std::string> expand_zone_layers(const KiCadSExpr& zone_node,
                                            const std::vector<std::string>& board_copper) {
    std::vector<std::string> out;
    auto add_unique = [&](const std::string& l) {
        if (std::find(out.begin(), out.end(), l) == out.end()) out.push_back(l);
    };
    auto add_token = [&](const std::string& tok) {
        if (tok == "*.Cu") {
            for (const auto& c : board_copper) add_unique(c);
        } else if (tok == "F&B.Cu") {
            add_unique("F.Cu");
            add_unique("B.Cu");
        } else if (tok.find('*') != std::string::npos || tok.find('?') != std::string::npos) {
            for (const auto& c : board_copper) {
                if (glob_match(tok, c)) add_unique(c);
            }
        } else {
            add_unique(tok);
        }
    };
    if (const auto* ln = zone_node.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
        add_token(ln->items[1].atom);
    }
    if (const auto* lns = zone_node.find("layers")) {
        for (std::size_t i = 1; i < lns->size(); ++i) {
            if (!lns->items[i].is_list) add_token(lns->items[i].atom);
        }
    }
    return out;
}

bool shape_representative_point(const Shape& s, Vec2& out) {
    if (s.kind == Shape::Kind::Polygon) {
        if (s.pts.empty()) return false;
        out = s.pts[0];
        return true;
    }
    out = s.a;
    return true;
}

// Exact Item 36 outline/cutout containment test for a single shape.
PadPlace judge_shape_against_board(const PlacementBoard& board, const Shape& s) {
    if (board.outlines.empty()) return PadPlace::OnBoard;
    Vec2 at;
    if (!shape_representative_point(s, at)) return PadPlace::OnBoard;

    bool edge = false;
    const Box bb = s.bbox().inflated(kZeroGap);
    for (const auto& poly : board.outlines) {
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n && !edge; ++i) {
            const Vec2 a = poly[i];
            const Vec2 b = poly[(i + 1) % n];
            if (std::max(a.x, b.x) < bb.x0 || std::min(a.x, b.x) > bb.x1 ||
                std::max(a.y, b.y) < bb.y0 || std::min(a.y, b.y) > bb.y1) {
                continue;
            }
            if (dist_segment_shape(a, b, s) <= kZeroGap) edge = true;
        }
    }
    if (edge) return PadPlace::AcrossEdge;

    // Even-odd parity over outlines (without cutouts, which are checked separately below).
    bool in_outer = false;
    for (const auto& poly : board.outlines) {
        if (poly.size() >= 3 && point_in_polygon(at, poly)) in_outer = !in_outer;
    }
    if (!in_outer) return PadPlace::Outside;

    for (const auto& cut : board.cutouts) {
        if (dist_shape_shape(s, cut) <= kZeroGap) return PadPlace::InCutout;
    }
    return PadPlace::OnBoard;
}

PadPlace judge_shapes_against_board(const PlacementBoard& board, const std::vector<Shape>& shapes) {
    if (board.outlines.empty()) return PadPlace::OnBoard;
    bool any_in = false;
    bool any_out = false;
    bool any_edge = false;
    bool any_cut = false;
    for (const auto& s : shapes) {
        const PadPlace p = judge_shape_against_board(board, s);
        if (p == PadPlace::AcrossEdge) any_edge = true;
        else if (p == PadPlace::Outside) any_out = true;
        else if (p == PadPlace::InCutout) any_cut = true;
        else any_in = true;
    }
    if (any_edge || (any_in && any_out)) return PadPlace::AcrossEdge;
    if (any_out) return PadPlace::Outside;
    if (any_cut) return PadPlace::InCutout;
    return PadPlace::OnBoard;
}

// Strict interior overlap helpers for courtyard-to-courtyard and keepout checks.
// Boundary-only touching (0 um interior penetration) returns false.
bool point_strictly_in_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return false;
    if (!point_in_polygon(p, poly)) return false;
    return dist_point_polyline_closed(p, poly) > kZeroGap;
}

bool segments_properly_cross(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    const double c1 = cross(b - a, c - a);
    const double c2 = cross(b - a, d - a);
    const double c3 = cross(d - c, a - c);
    const double c4 = cross(d - c, b - c);
    const double scale_ab = std::max(norm(b - a), 1.0);
    const double scale_cd = std::max(norm(d - c), 1.0);
    const double tol_ab = kZeroGap * scale_ab;
    const double tol_cd = kZeroGap * scale_cd;
    return ((c1 > tol_ab && c2 < -tol_ab) || (c1 < -tol_ab && c2 > tol_ab)) &&
           ((c3 > tol_cd && c4 < -tol_cd) || (c3 < -tol_cd && c4 > tol_cd));
}

bool polygons_strictly_overlap(const std::vector<Vec2>& a, const std::vector<Vec2>& b) {
    if (a.size() < 3 || b.size() < 3) return false;
    Box ba, bb;
    for (const Vec2& p : a) ba.add(p);
    for (const Vec2& p : b) bb.add(p);
    if (ba.x1 <= bb.x0 + kZeroGap || bb.x1 <= ba.x0 + kZeroGap ||
        ba.y1 <= bb.y0 + kZeroGap || bb.y1 <= ba.y0 + kZeroGap) {
        return false;
    }
    for (const Vec2& p : a) {
        if (point_strictly_in_polygon(p, b)) return true;
    }
    for (const Vec2& p : b) {
        if (point_strictly_in_polygon(p, a)) return true;
    }
    const std::size_t na = a.size();
    const std::size_t nb = b.size();
    for (std::size_t i = 0; i < na; ++i) {
        const Vec2 a0 = a[i];
        const Vec2 a1 = a[(i + 1) % na];
        const Vec2 amid = (a0 + a1) * 0.5;
        if (point_strictly_in_polygon(amid, b)) return true;
        for (std::size_t j = 0; j < nb; ++j) {
            if (segments_properly_cross(a0, a1, b[j], b[(j + 1) % nb])) return true;
        }
    }
    for (std::size_t j = 0; j < nb; ++j) {
        const Vec2 bmid = (b[j] + b[(j + 1) % nb]) * 0.5;
        if (point_strictly_in_polygon(bmid, a)) return true;
    }
    // Check centroid of A (handles congruent/identical polygons sharing all edges).
    Vec2 ca{0.0, 0.0};
    for (const Vec2& p : a) ca = ca + p;
    ca = ca * (1.0 / static_cast<double>(na));
    if (point_strictly_in_polygon(ca, a) && point_strictly_in_polygon(ca, b)) return true;

    Vec2 cb{0.0, 0.0};
    for (const Vec2& p : b) cb = cb + p;
    cb = cb * (1.0 / static_cast<double>(nb));
    if (point_strictly_in_polygon(cb, b) && point_strictly_in_polygon(cb, a)) return true;

    return false;
}

// Is the shape in the ring? It can touch the ring.
bool shape_in_polygon(const Shape& s, const std::vector<Vec2>& ring) {
    const std::size_t n = ring.size();
    if (s.kind != Shape::Kind::Polygon) {
        const Vec2 end = s.kind == Shape::Kind::Circle ? s.a : s.b;
        if (!point_in_polygon(s.a, ring)) return false;
        for (std::size_t i = 0; i < n; ++i)
            if (dist_segment_segment(s.a, end, ring[i], ring[(i + 1) % n]) < s.r - kZeroGap) return false;
        return true;
    }
    const auto in_or_on = [&](Vec2 p) {
        return point_in_polygon(p, ring) || dist_point_polyline_closed(p, ring) <= kZeroGap;
    };
    for (const Vec2& p : ring)
        if (point_strictly_in_polygon(p, s.pts)) return false;
    for (std::size_t k = 0; k < s.pts.size(); ++k) {
        const Vec2 a = s.pts[k];
        const Vec2 b = s.pts[(k + 1) % s.pts.size()];
        if (!in_or_on(a) || !in_or_on((a + b) * 0.5)) return false;
        for (std::size_t i = 0; i < n; ++i)
            if (segments_properly_cross(a, b, ring[i], ring[(i + 1) % n])) return false;
    }
    return true;
}

}  // namespace

bool shapes_strictly_overlap(const Shape& s, const Shape& t) {
    const Box bs = s.bbox();
    const Box bt = t.bbox();
    if (bs.x1 <= bt.x0 + kZeroGap || bt.x1 <= bs.x0 + kZeroGap ||
        bs.y1 <= bt.y0 + kZeroGap || bt.y1 <= bs.y0 + kZeroGap) {
        return false;
    }
    if (s.kind == Shape::Kind::Polygon && t.kind == Shape::Kind::Polygon) {
        return polygons_strictly_overlap(s.pts, t.pts);
    }
    if (s.kind == Shape::Kind::Circle && t.kind == Shape::Kind::Circle) {
        return norm(s.a - t.a) < s.r + t.r - kZeroGap;
    }
    if (s.kind == Shape::Kind::Circle && t.kind == Shape::Kind::Polygon) {
        if (point_strictly_in_polygon(s.a, t.pts)) return true;
        return dist_point_polyline_closed(s.a, t.pts) < s.r - kZeroGap;
    }
    if (t.kind == Shape::Kind::Circle && s.kind == Shape::Kind::Polygon) {
        if (point_strictly_in_polygon(t.a, s.pts)) return true;
        return dist_point_polyline_closed(t.a, s.pts) < t.r - kZeroGap;
    }
    // Capsule fallback: shrink by kZeroGap or test distance.
    if (s.kind == Shape::Kind::Capsule) {
        if (s.r > kZeroGap) {
            Shape shrunk = Shape::capsule(s.a, s.b, s.r - kZeroGap);
            return dist_shape_shape(shrunk, t) <= 0.0;
        }
        return t.kind == Shape::Kind::Polygon &&
               (point_strictly_in_polygon(s.a, t.pts) || point_strictly_in_polygon(s.b, t.pts) ||
                point_strictly_in_polygon((s.a + s.b) * 0.5, t.pts));
    }
    if (t.kind == Shape::Kind::Capsule) {
        return shapes_strictly_overlap(t, s);
    }
    return false;
}

namespace {

bool courtyards_overlap(const PlacementCourtyard& a, const PlacementCourtyard& b) {
    if (a.empty() || b.empty()) return false;
    if (a.bbox_um.x1 <= b.bbox_um.x0 + kZeroGap || b.bbox_um.x1 <= a.bbox_um.x0 + kZeroGap ||
        a.bbox_um.y1 <= b.bbox_um.y0 + kZeroGap || b.bbox_um.y1 <= a.bbox_um.y0 + kZeroGap) {
        return false;
    }
    for (const auto& sa : a.shapes_world) {
        for (const auto& sb : b.shapes_world) {
            if (shapes_strictly_overlap(sa, sb)) return true;
        }
    }
    return false;
}

// JSON escaping helper (locale-independent).
std::string escape_json_string(std::string_view s) {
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

void append_json_string_array(std::string& out, const std::vector<std::string>& vals) {
    out.push_back('[');
    for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += escape_json_string(vals[i]);
    }
    out.push_back(']');
}

// ---------------------------------------------------------------------------
// Surgical byte-span patching for lossless write-back
// ---------------------------------------------------------------------------

struct BytePatch {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string replacement;
};

std::string flip_layer_name(std::string_view layer) {
    static constexpr std::pair<std::string_view, std::string_view> kPairs[] = {
        {"F.Cu", "B.Cu"},
        {"F.Mask", "B.Mask"},
        {"F.Paste", "B.Paste"},
        {"F.SilkS", "B.SilkS"},
        {"F.Silkscreen", "B.Silkscreen"},
        {"F.CrtYd", "B.CrtYd"},
        {"F.Courtyard", "B.Courtyard"},
        {"F.Fab", "B.Fab"},
        {"F.Adhes", "B.Adhes"},
        {"F.Adhesive", "B.Adhesive"},
    };
    for (const auto& [front, back] : kPairs) {
        if (layer == front) return std::string(back);
        if (layer == back) return std::string(front);
    }
    return std::string(layer);
}

std::string format_atom_preserving_quotes(const KiCadSExpr& orig, std::string_view value) {
    if (orig.quoted) return quote_kicad_string(value);
    for (char c : value) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '(' || c == ')' || c == '"') {
            return quote_kicad_string(value);
        }
    }
    return std::string(value);
}

struct ParsedAtNode {
    double x_um = 0.0;
    double y_um = 0.0;
    double angle_deg = 0.0;
    bool has_angle = false;
    std::vector<std::string> trailing_raw;
};

bool parse_at_node(const KiCadSExpr& at, std::string_view raw_text, ParsedAtNode& out) {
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

void patch_layer_children(const KiCadSExpr& node, std::vector<BytePatch>& patches) {
    if (const auto* ln = node.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
        const std::string flipped = flip_layer_name(ln->items[1].atom);
        if (flipped != ln->items[1].atom) {
            patches.push_back({ln->items[1].byte_start, ln->items[1].byte_end,
                               format_atom_preserving_quotes(ln->items[1], flipped)});
        }
    }
    if (const auto* lns = node.find("layers")) {
        for (std::size_t i = 1; i < lns->size(); ++i) {
            if (lns->items[i].is_list) continue;
            const std::string flipped = flip_layer_name(lns->items[i].atom);
            if (flipped != lns->items[i].atom) {
                patches.push_back({lns->items[i].byte_start, lns->items[i].byte_end,
                                   format_atom_preserving_quotes(lns->items[i], flipped)});
            }
        }
    }
}

void patch_xy_negate_y(const KiCadSExpr& xy_node, std::vector<BytePatch>& patches) {
    Vec2 p;
    if (!read_xy_um(&xy_node, p)) return;
    if (std::abs(p.y) < 1e-9) return;
    patches.push_back({xy_node.items[2].byte_start, xy_node.items[2].byte_end, format_mm_classic(-p.y)});
}

void patch_graphic_flip_y(const KiCadSExpr& gnode, std::vector<BytePatch>& patches) {
    patch_layer_children(gnode, patches);
    const std::string& h = gnode.head();
    if (h == "fp_arc" || h == "gr_arc") {
        const auto* st = gnode.find("start");
        const auto* md = gnode.find("mid");
        const auto* en = gnode.find("end");
        Vec2 ps, pm, pe;
        if (st && md && en && read_xy_um(st, ps) && read_xy_um(md, pm) && read_xy_um(en, pe)) {
            // Mirror Y and swap start/end to preserve canonical arc winding, matching KiCad 10.
            patches.push_back({st->byte_start, st->byte_end,
                               "(start " + format_mm_classic(pe.x) + " " + format_mm_classic(-pe.y) + ")"});
            patch_xy_negate_y(*md, patches);
            patches.push_back({en->byte_start, en->byte_end,
                               "(end " + format_mm_classic(ps.x) + " " + format_mm_classic(-ps.y) + ")"});
            return;
        }
    }
    for (const char* tag : {"start", "end", "mid", "center"}) {
        if (const auto* n = gnode.find(tag)) patch_xy_negate_y(*n, patches);
    }
    if (const auto* pts = gnode.find("pts")) {
        for (std::size_t k = 1; k < pts->size(); ++k) {
            const auto& pt = pts->items[k];
            if (!pt.is_list) continue;
            if (pt.head() == "xy") {
                patch_xy_negate_y(pt, patches);
            } else if (pt.head() == "arc") {
                patch_graphic_flip_y(pt, patches);
            }
        }
    }
}

void patch_effects_toggle_mirror(const KiCadSExpr& node, std::string_view raw_text,
                                 std::vector<BytePatch>& patches) {
    const auto* effects = node.find("effects");
    if (!effects || !effects->is_list || effects->byte_end == 0) return;
    const auto* justify = effects->find("justify");
    if (!justify) {
        patches.push_back({effects->byte_end - 1, effects->byte_end - 1, " (justify mirror)"});
        return;
    }
    bool has_mirror = false;
    std::vector<std::string> other_tokens;
    for (std::size_t i = 1; i < justify->size(); ++i) {
        if (!justify->items[i].is_list && justify->items[i].atom == "mirror") {
            has_mirror = true;
        } else {
            other_tokens.emplace_back(raw_text.substr(justify->items[i].byte_start,
                                                      justify->items[i].byte_end - justify->items[i].byte_start));
        }
    }
    if (has_mirror) {
        if (other_tokens.empty()) {
            // Remove entire (justify mirror) node (trimming preceding horizontal whitespace on same line if alone).
            std::size_t s = justify->byte_start;
            std::size_t e = justify->byte_end;
            std::size_t ls = s;
            while (ls > 0 && (raw_text[ls - 1] == ' ' || raw_text[ls - 1] == '\t')) --ls;
            std::size_t le = e;
            while (le < raw_text.size() && (raw_text[le] == ' ' || raw_text[le] == '\t')) ++le;
            if (ls > 0 && raw_text[ls - 1] == '\n') {
                if (le + 1 < raw_text.size() && raw_text[le] == '\r' && raw_text[le + 1] == '\n') {
                    s = ls;
                    e = le + 2;
                } else if (le < raw_text.size() && raw_text[le] == '\n') {
                    s = ls;
                    e = le + 1;
                }
            }
            patches.push_back({s, e, ""});
        } else {
            std::string rep = "(justify";
            for (const auto& t : other_tokens) rep += " " + t;
            rep += ")";
            patches.push_back({justify->byte_start, justify->byte_end, std::move(rep)});
        }
    } else {
        patches.push_back({justify->byte_end - 1, justify->byte_end - 1, " mirror"});
    }
}

// A footprint zone uses board coordinates, including the inner rings and
// the three points of each arc. Keep the original polygon and arc records.
void move_zone(const KiCadSExpr& zone, const KiCadFootprint& owner, const PlacementMove& move,
               bool flip, std::vector<BytePatch>& patches) {
    if (flip) patch_layer_children(zone, patches);
    const auto point = [&](const KiCadSExpr& node) {
        Vec2 p;
        if (!read_xy_um(&node, p)) throw std::invalid_argument("Invalid footprint zone point");
        Vec2 local = kicad_rotate_vec(p - owner.position_um, -owner.rotation_deg);
        if (flip) local.y = -local.y;
        p = local_to_world({move.new_x_um, move.new_y_um}, move.new_angle_deg, local);
        patches.push_back({node.items[1].byte_start, node.items[2].byte_end,
                           format_mm_classic(p.x) + " " + format_mm_classic(p.y)});
    };
    for (const auto* polygon : zone.find_all("polygon")) {
        for (const auto* pts : polygon->find_all("pts")) {
            for (const auto& pt : pts->items) {
                if (pt.head() == "xy") point(pt);
                if (pt.head() == "arc")
                    for (const auto& v : pt.items)
                        if (v.is_list) point(v);
            }
        }
    }
}

void collect_footprint_move_patches(const KiCadSExpr& fp_node, std::string_view raw_text,
                                    double old_fp_angle_deg, const PlacementMove& move, bool flip_side,
                                    bool angle_changed, std::vector<BytePatch>& patches) {
    const double delta_angle = move.new_angle_deg - old_fp_angle_deg;

    // 1. Footprint (at x y [angle])
    if (const auto* at = fp_node.find("at")) {
        ParsedAtNode pat;
        if (parse_at_node(*at, raw_text, pat)) {
            patches.push_back({at->byte_start, at->byte_end,
                               format_at_node(move.new_x_um, move.new_y_um, move.new_angle_deg,
                                              pat.has_angle, pat.trailing_raw)});
        }
    } else if (fp_node.size() >= 2) {
        const std::size_t ins = fp_node.items[1].byte_end;
        patches.push_back({ins, ins, " " + format_at_node(move.new_x_um, move.new_y_um, move.new_angle_deg, false, {})});
    }

    // 2. Footprint (layer "F.Cu"|"B.Cu")
    if (flip_side) {
        if (const auto* ln = fp_node.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
            const char* target = (move.new_side == PlacementSide::Front) ? "F.Cu" : "B.Cu";
            patches.push_back({ln->items[1].byte_start, ln->items[1].byte_end,
                               format_atom_preserving_quotes(ln->items[1], target)});
        }
    }

    // 3. Direct children: pads, graphics, properties / fp_text
    for (std::size_t i = 1; i < fp_node.size(); ++i) {
        const auto& child = fp_node.items[i];
        if (!child.is_list) continue;
        const std::string& ch = child.head();

        if (ch == "pad") {
            if (flip_side || angle_changed) {
                if (const auto* pat_node = child.find("at")) {
                    ParsedAtNode pat;
                    if (parse_at_node(*pat_node, raw_text, pat)) {
                        const double new_ly = flip_side ? -pat.y_um : pat.y_um;
                        const double new_pad_ang =
                            flip_side ? normalize_angle_deg(move.new_angle_deg - (pat.angle_deg - old_fp_angle_deg))
                                      : normalize_angle_deg(pat.angle_deg + delta_angle);
                        const bool ly_changed = std::abs(new_ly - pat.y_um) > kPoseTolUm;
                        const bool ang_diff = angular_diff_deg(new_pad_ang, pat.angle_deg) > kAngleTolDeg;
                        if (ly_changed || ang_diff) {
                            patches.push_back({pat_node->byte_start, pat_node->byte_end,
                                               format_at_node(pat.x_um, new_ly, new_pad_ang,
                                                              pat.has_angle, pat.trailing_raw)});
                        }
                    }
                }
            }
            if (flip_side) {
                patch_layer_children(child, patches);
                if (const auto* rd = child.find("rect_delta")) patch_xy_negate_y(*rd, patches);
                if (const auto* dr = child.find("drill")) {
                    if (const auto* off = dr->find("offset")) patch_xy_negate_y(*off, patches);
                }
                if (const auto* prims = child.find("primitives")) {
                    for (std::size_t k = 1; k < prims->size(); ++k) {
                        if (prims->items[k].is_list) patch_graphic_flip_y(prims->items[k], patches);
                    }
                }
            }
        } else if (ch == "fp_line" || ch == "fp_rect" || ch == "fp_poly" ||
                   ch == "fp_circle" || ch == "fp_arc" || ch == "fp_curve") {
            if (flip_side) {
                patch_graphic_flip_y(child, patches);
            }
        } else if (ch == "property" || ch == "fp_text" || ch == "fp_text_box") {
            if (flip_side || angle_changed) {
                if (const auto* tat_node = child.find("at")) {
                    ParsedAtNode tat;
                    if (parse_at_node(*tat_node, raw_text, tat)) {
                        const double new_ly = flip_side ? -tat.y_um : tat.y_um;
                        const double new_txt_ang =
                            flip_side ? normalize_angle_deg(move.new_angle_deg - (tat.angle_deg - old_fp_angle_deg))
                                      : normalize_angle_deg(tat.angle_deg + delta_angle);
                        const bool ly_changed = std::abs(new_ly - tat.y_um) > kPoseTolUm;
                        const bool ang_diff = angular_diff_deg(new_txt_ang, tat.angle_deg) > kAngleTolDeg;
                        if (ly_changed || ang_diff) {
                            patches.push_back({tat_node->byte_start, tat_node->byte_end,
                                               format_at_node(tat.x_um, new_ly, new_txt_ang,
                                                              tat.has_angle, tat.trailing_raw)});
                        }
                    }
                }
            }
            if (flip_side) {
                patch_layer_children(child, patches);
                patch_effects_toggle_mirror(child, raw_text, patches);
            }
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum formatting and parsing
// ---------------------------------------------------------------------------

const char* placement_mode_to_string(PlacementMode mode) {
    switch (mode) {
        case PlacementMode::Off: return "off";
        case PlacementMode::Missing: return "missing";
        case PlacementMode::All: return "all";
    }
    return "off";
}

std::optional<PlacementMode> parse_placement_mode(std::string_view text) {
    if (text == "off") return PlacementMode::Off;
    if (text == "missing") return PlacementMode::Missing;
    if (text == "all") return PlacementMode::All;
    return std::nullopt;
}

const char* placement_side_to_string(PlacementSide side) {
    switch (side) {
        case PlacementSide::Front: return "front";
        case PlacementSide::Back: return "back";
    }
    return "front";
}

std::optional<PlacementSide> parse_placement_side(std::string_view text) {
    if (text == "front") return PlacementSide::Front;
    if (text == "back") return PlacementSide::Back;
    return std::nullopt;
}

const char* placement_class_to_string(PlacementClass cls) {
    switch (cls) {
        case PlacementClass::OnBoard: return "on_board";
        case PlacementClass::OffBoard: return "off_board";
        case PlacementClass::LockedOnBoard: return "locked_on_board";
        case PlacementClass::LockedOffBoard: return "locked_off_board";
    }
    return "on_board";
}

const char* placement_violation_kind_to_string(PlacementViolationKind kind) {
    switch (kind) {
        case PlacementViolationKind::NoBoardOutline: return "no_board_outline";
        case PlacementViolationKind::OutsideBoardOutline: return "outside_board_outline";
        case PlacementViolationKind::FootprintKeepoutCollision: return "footprint_keepout_collision";
        case PlacementViolationKind::CourtyardOverlap: return "courtyard_overlap";
        case PlacementViolationKind::CourtyardGap: return "courtyard_gap";
        case PlacementViolationKind::EdgeGap: return "edge_gap";
        case PlacementViolationKind::RuleNotEvaluated: return "rule_not_evaluated";
    }
    return "outside_board_outline";
}

// ---------------------------------------------------------------------------
// PlacementKeepout / PlacementBoard query helpers
// ---------------------------------------------------------------------------

const char* placement_rule_area_source_name(PlacementRuleAreaSource source) {
    switch (source) {
        case PlacementRuleAreaSource::None: return "none";
        case PlacementRuleAreaSource::Sheet: return "sheet";
        case PlacementRuleAreaSource::ComponentClass: return "component_class";
        case PlacementRuleAreaSource::Group: return "group";
    }
    return "none";
}

bool sheet_matches_or_child(std::string_view area_sheet, std::string_view part_sheet) {
    if (area_sheet.empty()) return false;
    auto normalize = [](std::string_view s) {
        std::string out(s);
        if (out.empty()) return std::string("/");
        if (out.back() != '/') out.push_back('/');
        return out;
    };
    const std::string area = normalize(area_sheet);
    const std::string part = normalize(part_sheet);
    if (area == "/") return part.starts_with('/');
    return part == area || part.starts_with(area);
}

bool PlacementKeepout::applies_to_side(PlacementSide side) const {
    if (layers.empty()) return true;
    const char* target = (side == PlacementSide::Front) ? "F.Cu" : "B.Cu";
    for (const auto& l : layers) {
        if (l == target || l == "*.Cu" || l == "F&B.Cu") return true;
    }
    return false;
}

bool PlacementKeepout::matches_placement_part(const PlacementPart& part) const {
    if (!is_placement_rule_area || placement_source.empty()) return false;
    switch (placement_source_type) {
        case PlacementRuleAreaSource::None:
            return false;
        case PlacementRuleAreaSource::Sheet:
            return sheet_matches_or_child(placement_source, part.sheetname);
        case PlacementRuleAreaSource::ComponentClass:
            return std::find(part.component_classes.begin(), part.component_classes.end(),
                             placement_source) != part.component_classes.end();
        case PlacementRuleAreaSource::Group:
            return std::find(part.group_names.begin(), part.group_names.end(),
                             placement_source) != part.group_names.end();
    }
    return false;
}

Box PlacementBoard::outline_bbox() const {
    Box b;
    for (const auto& poly : outlines) {
        for (const Vec2& p : poly) b.add(p);
    }
    return b;
}

bool PlacementBoard::inside_outline(Vec2 p) const {
    if (outlines.empty()) return false;
    bool in_outer = false;
    for (const auto& poly : outlines) {
        if (poly.size() >= 3 && point_in_polygon(p, poly)) in_outer = !in_outer;
    }
    if (!in_outer) return false;
    for (const auto& cut : cutouts) {
        if (dist_point_shape(p, cut) <= kZeroGap) return false;
    }
    return true;
}

std::set<std::string> PlacementBoard::locked_group_members() const {
    std::set<std::string> locked;
    for (const auto& g : groups) {
        if (g.locked) locked.insert(g.member_uuids.begin(), g.member_uuids.end());
    }
    // A group can contain another group.
    std::size_t count;
    do {
        count = locked.size();
        for (const auto& g : groups) {
            if (locked.contains(g.uuid)) locked.insert(g.member_uuids.begin(), g.member_uuids.end());
        }
    } while (count != locked.size());
    return locked;
}

const PlacementPart* PlacementBoard::find_part(std::string_view ref) const {
    for (const auto& p : parts) {
        if (p.reference == ref) return &p;
    }
    return nullptr;
}

const PlacementPart* PlacementBoard::find_part_by_uuid(std::string_view uuid) const {
    if (uuid.empty()) return nullptr;
    for (const auto& p : parts) {
        if (p.uuid == uuid) return &p;
    }
    return nullptr;
}

std::optional<double> PlacementBoard::copper_thickness_um(std::string_view layer_name) const {
    for (const auto& ct : copper_thicknesses) {
        if (ct.layer_name == layer_name) return ct.thickness_um;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Extraction: KiCadPcb -> PlacementBoard
// ---------------------------------------------------------------------------

PlacementBoard extract_placement_board(const KiCadPcb& pcb) {
    PlacementBoard board;
    board.format_version = pcb.format_version;

    // 1. Per-layer copper thickness from KiCadStackup
    const std::vector<std::string> board_copper = pcb.copper_layer_names();
    for (const auto& layer : pcb.layers) {
        if (!layer.is_copper) continue;
        PlacementCopperLayerThickness entry;
        entry.layer_name = layer.canonical_name;
        entry.copper_order = layer.copper_order;
        if (const auto* cl = pcb.stackup.find_copper(layer.canonical_name)) {
            entry.thickness_um = cl->thickness_um;
        }
        board.copper_thicknesses.push_back(std::move(entry));
    }

    // 2. Edge.Cuts collection (top-level gr_* plus footprint-level fp_* on Edge.Cuts)
    std::vector<std::vector<Vec2>> edge_open;
    std::vector<GraphicLoopCandidate> edge_closed;
    std::vector<Box> edge_skipped;

    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list) continue;
        collect_edge_node(item, false, {0.0, 0.0}, 0.0, edge_open, edge_closed, edge_skipped,
                          board.edge_line_width_um);
    }

    // 3. Footprints -> PlacementPart (with pads, courtyards, text fields, sheet path)
    std::map<std::string, std::vector<std::size_t>> uuid_to_part_indices;
    for (const auto& fp : pcb.footprints) {
        if (fp.top_level_index == 0 || fp.top_level_index >= pcb.root.size()) continue;
        const auto& fp_node = pcb.root.items[fp.top_level_index];

        PlacementPart part;
        part.reference = fp.reference;
        part.value = fp.value;
        part.footprint = fp.library_id;
        part.uuid = fp.uuid;
        part.x_um = fp.position_um.x;
        part.y_um = fp.position_um.y;
        part.angle_deg = normalize_angle_deg(fp.rotation_deg);
        part.side = (fp.layer == "B.Cu") ? PlacementSide::Back : PlacementSide::Front;
        part.locked = fp.locked;
        part.top_level_index = fp.top_level_index;
        part.byte_start = fp.byte_start;
        part.byte_end = fp.byte_end;
        part.front_courtyard.layer = "F.CrtYd";
        part.back_courtyard.layer = "B.CrtYd";

        // Direct sheet hierarchy tags
        if (const auto* pn = fp_node.find("path"); pn && pn->size() >= 2 && !pn->items[1].is_list) {
            part.sheet_path = pn->items[1].atom;
            part.fields["path"] = part.sheet_path;
        }
        if (const auto* sn = fp_node.find("sheetname"); sn && sn->size() >= 2 && !sn->items[1].is_list) {
            part.sheetname = sn->items[1].atom;
            part.fields["Sheetname"] = part.sheetname;
        }
        if (const auto* sf = fp_node.find("sheetfile"); sf && sf->size() >= 2 && !sf->items[1].is_list) {
            part.sheetfile = sf->items[1].atom;
            part.fields["Sheetfile"] = part.sheetfile;
        }

        part.operating_power = read_footprint_power(pcb, fp);

        // KiCad 8-10 (property "Key" "Value" ...)
        for (const auto* prop : fp_node.find_all("property")) {
            if (prop->size() >= 3 && !prop->items[1].is_list && !prop->items[2].is_list) {
                const std::string& k = prop->items[1].atom;
                const std::string& v = prop->items[2].atom;
                part.fields[k] = v;
                if (k == "Reference" && part.reference.empty()) part.reference = v;
                else if (k == "Value" && part.value.empty()) part.value = v;
                else if (k == "Footprint" && part.footprint.empty()) part.footprint = v;
                else if (k == "Datasheet" && part.datasheet.empty()) part.datasheet = v;
                else if (k == "MPN" && part.mpn.empty()) part.mpn = v;
                else if (k == "Sheetname" && part.sheetname.empty()) part.sheetname = v;
                else if (k == "Sheetfile" && part.sheetfile.empty()) part.sheetfile = v;
                else if ((k == "path" || k == "Path") && part.sheet_path.empty()) part.sheet_path = v;
            }
        }

        // KiCad 6-7 (fp_text type "Value" ...)
        for (const auto* ft : fp_node.find_all("fp_text")) {
            if (ft->size() >= 3 && !ft->items[1].is_list && !ft->items[2].is_list) {
                const std::string& t = ft->items[1].atom;
                const std::string& v = ft->items[2].atom;
                if (t == "reference") {
                    if (part.reference.empty()) part.reference = v;
                    part.fields.try_emplace("Reference", v);
                } else if (t == "value") {
                    if (part.value.empty()) part.value = v;
                    part.fields.try_emplace("Value", v);
                } else {
                    part.fields.try_emplace(t, v);
                }
            }
        }

        // Ensure canonical fields exist in the map
        if (!part.reference.empty()) part.fields.try_emplace("Reference", part.reference);
        if (!part.value.empty()) part.fields.try_emplace("Value", part.value);
        if (!part.footprint.empty()) part.fields.try_emplace("Footprint", part.footprint);

        // Fallback MPN aliases if explicit "MPN" property was absent
        if (part.mpn.empty()) {
            for (const auto& [k, v] : part.fields) {
                if (v.empty()) continue;
                const std::string kl = to_lower_ascii(k);
                if (kl == "mpn" || kl == "part number" || kl == "part_number" ||
                    kl == "manufacturer_part_number" || kl == "mfr. part #") {
                    part.mpn = v;
                    break;
                }
            }
        }

        // Pads (align with parsed KiCadPad entries + AST pad nodes for custom primitives)
        const auto ast_pads = fp_node.find_all("pad");
        part.pads.reserve(fp.pads.size());
        std::size_t ast_cursor = 0;
        for (const auto& kpad : fp.pads) {
            const KiCadSExpr* matched_ast = nullptr;
            while (ast_cursor < ast_pads.size()) {
                const auto* cand = ast_pads[ast_cursor++];
                if (cand->size() >= 4) {
                    matched_ast = cand;
                    break;
                }
            }
            PlacementPad pp;
            pp.pad_number = kpad.pad_number;
            pp.exposed = is_exposed_thermal_pad(kpad);
            pp.uuid = kpad.uuid;
            pp.net_name = kpad.net_name;
            pp.net_id = kpad.net_id;
            pp.pad_type = kpad.pad_type;
            pp.pad_shape = kpad.pad_shape;
            pp.position_um = kpad.position_um;
            pp.local_position_um = kpad.local_position_um;
            pp.rotation_deg = normalize_angle_deg(kpad.rotation_deg);
            pp.size_um = kpad.size_um;
            pp.drill_um = kpad.drill_um;
            pp.zone_connect = kpad.zone_connect;
            pp.clearance_um = kpad.effective_clearance_um(fp);
            pp.solder_mask_margin_um = kpad.effective_solder_mask_margin_um(fp);
            pp.pad_property = kpad.pad_property;
            pp.copper_layers = kpad.copper_layers;
            pp.mask_layers = kpad.mask_layers;
            pp.has_layer_list = kpad.has_layer_list;
            pp.pin_type = kpad.pin_type;
            pp.copper_shapes_world = extract_pad_copper_shapes(kpad, matched_ast, pp.copper_bounds_complete);
            part.pads.push_back(std::move(pp));
        }

        for (const auto* classes : fp_node.find_all("component_classes")) {
            for (const auto* cls : classes->find_all("class")) {
                if (cls->size() >= 2 && !cls->items[1].is_list && !cls->items[1].atom.empty()) {
                    const std::string& name = cls->items[1].atom;
                    if (std::find(part.component_classes.begin(), part.component_classes.end(), name) ==
                        part.component_classes.end()) {
                        part.component_classes.push_back(name);
                    }
                }
            }
        }

        // Footprint graphics: courtyards (F.CrtYd / B.CrtYd), body (F.Fab / B.Fab), and Edge.Cuts
        std::vector<std::vector<Vec2>> body_lines;
        std::vector<GraphicLoopCandidate> body_loops;
        std::vector<std::vector<Vec2>> body_world_open;
        std::vector<GraphicLoopCandidate> body_world_closed;
        std::vector<std::vector<Vec2>> f_cy_open, b_cy_open;
        std::vector<GraphicLoopCandidate> f_cy_closed, b_cy_closed;
        part.body_world.layer = (part.side == PlacementSide::Front) ? "F.Fab" : "B.Fab";
        for (std::size_t i = 1; i < fp_node.size(); ++i) {
            const auto& child = fp_node.items[i];
            if (!child.is_list) continue;
            const std::string& ch = child.head();
            collect_edge_node(child, true, fp.position_um, fp.rotation_deg, edge_open, edge_closed, edge_skipped,
                              board.edge_line_width_um);
            if (ch != "fp_line" && ch != "fp_rect" && ch != "fp_poly" &&
                ch != "fp_circle" && ch != "fp_arc") {
                continue;
            }
            const std::string layer = read_node_layer(child);
            PlacementSide cy_side = PlacementSide::Front;
            if (is_courtyard_layer(layer, cy_side)) {
                auto& cy = cy_side == PlacementSide::Front ? part.front_courtyard : part.back_courtyard;
                cy.line_width_um = std::max(cy.line_width_um, read_line_width_um(child));
                if (cy_side == PlacementSide::Front) {
                    collect_graphic_node(child, true, fp.position_um, fp.rotation_deg, f_cy_open, f_cy_closed);
                } else {
                    collect_graphic_node(child, true, fp.position_um, fp.rotation_deg, b_cy_open, b_cy_closed);
                }
            } else if (layer == part.body_world.layer) {
                collect_graphic_node(child, false, {}, 0.0, body_lines, body_loops);
                collect_graphic_node(child, true, fp.position_um, fp.rotation_deg,
                                     body_world_open, body_world_closed);
            }
        }
        for (const auto& line : body_lines) {
            for (Vec2 pt : line) part.local_body_um.add(pt);
        }
        for (const auto& loop : body_loops) {
            for (Vec2 pt : loop.poly) part.local_body_um.add(pt);
        }
        build_courtyard_from_primitives(body_world_open, body_world_closed, part.body_world);
        build_courtyard_from_primitives(f_cy_open, f_cy_closed, part.front_courtyard);
        build_courtyard_from_primitives(b_cy_open, b_cy_closed, part.back_courtyard);

        const std::size_t p_idx = board.parts.size();
        if (!part.uuid.empty()) uuid_to_part_indices[part.uuid].push_back(p_idx);
        board.parts.push_back(std::move(part));
    }

    // 4. Finalize Edge.Cuts outlines and interior cut-outs by nesting parity
    auto edge_chained = chain_polylines_into_loops(edge_open);
    for (auto& ring : edge_chained.closed_loops) {
        const double area = polygon_abs_area(ring);
        if (ring.size() >= 3 && area > 1e-3) {
            edge_closed.push_back({std::move(ring), std::nullopt, area});
        }
    }
    if (!edge_chained.open_polylines.empty()) {
        board.warnings.push_back("Edge.Cuts contains unclosed graphic segment(s)");
    }
    for (auto& note : detail::outline_notes(edge_skipped)) board.warnings.push_back(std::move(note));
    std::stable_sort(edge_closed.begin(), edge_closed.end(),
                     [](const GraphicLoopCandidate& a, const GraphicLoopCandidate& b) {
                         return a.area > b.area;
                     });
    for (std::size_t i = 0; i < edge_closed.size(); ++i) {
        int depth = 0;
        if (!edge_closed[i].poly.empty()) {
            const Vec2 probe = edge_closed[i].poly[0];
            for (std::size_t j = 0; j < i; ++j) {
                if (edge_closed[j].poly.size() >= 3 && point_in_polygon(probe, edge_closed[j].poly)) {
                    ++depth;
                }
            }
        }
        if ((depth % 2) == 0) {
            board.outlines.push_back(edge_closed[i].poly);
        } else {
            if (edge_closed[i].exact_circle) {
                board.cutouts.push_back(*edge_closed[i].exact_circle);
            } else {
                board.cutouts.push_back(Shape::polygon(edge_closed[i].poly));
            }
        }
    }

    // 5. KiCad (group ...) memberships
    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list || item.head() != "group") continue;
        PlacementGroup grp;
        if (item.size() >= 2 && !item.items[1].is_list) grp.name = item.items[1].atom;
        grp.uuid = read_node_uuid(item);
        grp.locked = sexpr_is_locked(item);
        if (const auto* members = item.find("members")) {
            for (std::size_t k = 1; k < members->size(); ++k) {
                if (members->items[k].is_list) continue;
                const std::string& muuid = members->items[k].atom;
                grp.member_uuids.push_back(muuid);
                auto it = uuid_to_part_indices.find(muuid);
                if (it != uuid_to_part_indices.end()) {
                    for (std::size_t p_idx : it->second) {
                        auto& part = board.parts[p_idx];
                        grp.member_refs.push_back(part.reference);
                        if (!grp.uuid.empty()) part.group_ids.push_back(grp.uuid);
                        part.group_names.push_back(grp.name);
                    }
                }
            }
        }
        board.groups.push_back(std::move(grp));
    }

    // 6. Rule areas / keepouts with granular forbid flags
    auto add_zone = [&](const KiCadSExpr& item, int owner) {
        const auto* ko = item.find("keepout");
        const auto* pl = owner >= 0 ? nullptr : item.find("placement");
        if (!ko && !pl) return;

        PlacementKeepout pk;
        pk.owner_index = owner;
        if (const auto* nm = item.find("name"); nm && nm->size() >= 2 && !nm->items[1].is_list) {
            pk.name = nm->items[1].atom;
        }
        pk.uuid = read_node_uuid(item);
        pk.layers = expand_zone_layers(item, board_copper);
        if (ko) {
            auto is_forbidden = [&](std::string_view key) -> bool {
                const auto* sub = ko->find(key);
                return sub && sub->size() >= 2 && !sub->items[1].is_list &&
                       sub->items[1].atom == "not_allowed";
            };
            pk.forbid_footprints = is_forbidden("footprints");
            pk.forbid_tracks = is_forbidden("tracks");
            pk.forbid_vias = is_forbidden("vias");
            pk.forbid_pads = is_forbidden("pads");
            pk.forbid_copperpour = is_forbidden("copperpour");
        }
        if (pl) {
            bool enabled = false;
            if (const auto* en = pl->find("enabled"); en && en->size() >= 2 && !en->items[1].is_list) {
                read_yes_no_atom(en->items[1].atom, enabled);
            }
            if (const auto* sn = pl->find("sheetname"); sn && sn->size() >= 2 && !sn->items[1].is_list) {
                pk.placement_sheetname = sn->items[1].atom;
                if (!pk.placement_sheetname.empty()) {
                    pk.placement_source_type = PlacementRuleAreaSource::Sheet;
                    pk.placement_source = pk.placement_sheetname;
                }
            }
            if (const auto* cc = pl->find("component_class"); cc && cc->size() >= 2 && !cc->items[1].is_list) {
                pk.placement_component_class = cc->items[1].atom;
                if (!pk.placement_component_class.empty()) {
                    pk.placement_source_type = PlacementRuleAreaSource::ComponentClass;
                    pk.placement_source = pk.placement_component_class;
                }
            }
            if (const auto* gr = pl->find("group"); gr && gr->size() >= 2 && !gr->items[1].is_list) {
                pk.placement_group = gr->items[1].atom;
                if (!pk.placement_group.empty()) {
                    pk.placement_source_type = PlacementRuleAreaSource::Group;
                    pk.placement_source = pk.placement_group;
                }
            }
            // A keepout that forbids footprints is not a placement rule area.
            if (enabled && !pk.forbid_footprints &&
                pk.placement_source_type != PlacementRuleAreaSource::None) {
                pk.is_placement_rule_area = true;
            }
        }
        auto rings = read_zone_rings(item);
        pk.outline_um = std::move(rings.outline_um);
        pk.cutouts_um = std::move(rings.cutouts_um);
        for (const Vec2& p : pk.outline_um) pk.bbox_um.add(p);
        board.keepouts.push_back(std::move(pk));
    };
    for (const auto* zone : pcb.root.find_all("zone")) add_zone(*zone, -1);
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& owner = pcb.root.items.at(board.parts[i].top_level_index);
        for (const auto* zone : owner.find_all("zone")) add_zone(*zone, static_cast<int>(i));
    }

    return board;
}

PlacementBoard extract_placement_board_from_text(std::string_view pcb_text) {
    return extract_placement_board(read_kicad_pcb(pcb_text, UnknownBoardToken::Preserve));
}

bool is_mounting_hole_placement_pad(const PlacementPart& part,
                                    const PlacementPad& pad,
                                    double min_drill_um) {
    if (pad.pad_type != "thru_hole" && pad.pad_type != "np_thru_hole") return false;
    const std::string fp_low = to_lower_ascii(part.footprint);
    const std::string ref_low = to_lower_ascii(part.reference);
    const bool explicit_mh_fp =
        fp_low.find("mountinghole") != std::string::npos ||
        fp_low.find("mounting_hole") != std::string::npos ||
        fp_low.find("standoff") != std::string::npos ||
        ref_low.rfind("mh", 0) == 0;

    if (explicit_mh_fp && pad.drill_um > 0.0) {
        double max_drill = 0.0;
        for (const auto& other : part.pads) {
            if (other.drill_um > max_drill) max_drill = other.drill_um;
        }
        // Exclude small satellite stitching-via pads inside MountingHole_*_Pad_Via footprints.
        if (pad.drill_um >= min_drill_um) return true;
        return pad.drill_um >= 1000.0 && pad.drill_um >= 0.8 * max_drill;
    }
    if (pad.drill_um < min_drill_um) return false;
    if (pad.pad_type == "np_thru_hole") return true;

    // A plated through-hole pad with drill >= min_drill_um on a standalone mounting
    // footprint (single pad, or all pads are large drills without electrical signal pins)
    // is a mechanical mounting hole. Multi-pin connectors with electrical leads are excluded.
    std::size_t electrical_non_mh_pads = 0;
    for (const auto& other : part.pads) {
        if (other.pad_type == "np_thru_hole") continue;
        if (other.drill_um < min_drill_um) ++electrical_non_mh_pads;
    }
    if (electrical_non_mh_pads > 0) return false;
    return part.pads.size() == 1 || pad.net_name.empty();
}

bool is_global_fiducial_placement_part(const PlacementPart& part) {
    bool has_connected = false;
    bool has_glob = false;
    for (const auto& pad : part.pads) {
        if (pad.pad_property == "pad_prop_fiducial_loc") return false;
        if (pad.pad_property == "pad_prop_fiducial_glob") has_glob = true;
        if (!pad.net_name.empty()) has_connected = true;
    }
    if (has_glob) return !has_connected || part.pads.size() <= 1;
    if (has_connected || part.pads.size() > 1) return false;
    const std::string fp_low = to_lower_ascii(part.footprint);
    const std::string ref_low = to_lower_ascii(part.reference);
    const std::string val_low = to_lower_ascii(part.value);
    auto has_local_tag = [](const std::string& s) {
        return s.find("local") != std::string::npos || s.find("_loc") != std::string::npos ||
               s.find("-loc") != std::string::npos || s.find("ic_fid") != std::string::npos ||
               s.find("bga_fid") != std::string::npos;
    };
    if (has_local_tag(fp_low) || has_local_tag(ref_low) || has_local_tag(val_low)) return false;
    if (fp_low.find("fiducial") != std::string::npos || val_low.find("fiducial") != std::string::npos) {
        return true;
    }
    if (ref_low.rfind("fid", 0) == 0 &&
        (ref_low.size() == 3 || std::isdigit(static_cast<unsigned char>(ref_low[3])) ||
         ref_low[3] == '_' || ref_low[3] == '-')) {
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Exact part classification (Decision 35 + Item 36 semantics)
// ---------------------------------------------------------------------------

PlacementClassificationReport classify_placement_parts(const PlacementBoard& board,
                                                       PlacementMode mode) {
    PlacementClassificationReport report;
    report.mode = mode;
    report.total_parts = board.parts.size();

    if (!board.has_outline() && (mode == PlacementMode::Missing || mode == PlacementMode::All)) {
        report.ok = false;
        report.error_code = "no_board_outline";
        report.error_message =
            "board has no closed Edge.Cuts outline; placement mode '" +
            std::string(placement_mode_to_string(mode)) + "' requires a board outline";
        return report;
    }

    report.ok = true;
    report.parts.reserve(board.parts.size());
    const auto locked = board.locked_group_members();

    for (const auto& part : board.parts) {
        PlacementPartClassification entry;
        entry.reference = part.reference;
        entry.uuid = part.uuid;
        entry.total_pad_count = part.pads.size();
        entry.has_pads = !part.pads.empty();

        bool geometrically_off_board = false;
        std::string first_off_reason;

        if (board.has_outline()) {
            // Check whether part has any copper pads.
            bool has_copper_pad = false;
            for (const auto& pad : part.pads) {
                if (pad.has_copper()) {
                    has_copper_pad = true;
                    break;
                }
            }

            if (has_copper_pad) {
                for (const auto& pad : part.pads) {
                    if (!pad.has_copper()) continue;
                    const PadPlace pp = judge_shapes_against_board(board, pad.copper_shapes_world);
                    if (pp != PadPlace::OnBoard) {
                        geometrically_off_board = true;
                        ++entry.off_board_pad_count;
                        entry.off_board_pad_numbers.push_back(pad.pad_number);
                        if (first_off_reason.empty()) {
                            first_off_reason = "pad " + pad.pad_number + " " + pad_place_text(pp);
                        }
                    }
                }
            } else if (!part.pads.empty()) {
                // Footprint has only non-copper pads (e.g. NPTH mounting holes).
                for (const auto& pad : part.pads) {
                    const PadPlace pp = judge_shapes_against_board(board, pad.copper_shapes_world);
                    if (pp != PadPlace::OnBoard) {
                        geometrically_off_board = true;
                        ++entry.off_board_pad_count;
                        entry.off_board_pad_numbers.push_back(pad.pad_number);
                        if (first_off_reason.empty()) {
                            first_off_reason = "pad " + pad.pad_number + " " + pad_place_text(pp);
                        }
                    }
                }
            } else {
                // Zero-pad footprint (mounting hole without pad, logo, fiducial):
                // classify by courtyard if present, otherwise by anchor point.
                const PlacementCourtyard* cy = nullptr;
                if (!part.active_courtyard().empty()) cy = &part.active_courtyard();
                else if (!part.front_courtyard.empty()) cy = &part.front_courtyard;
                else if (!part.back_courtyard.empty()) cy = &part.back_courtyard;

                if (cy && !cy->shapes_world.empty()) {
                    const PadPlace pp = judge_shapes_against_board(board, cy->shapes_world);
                    if (pp != PadPlace::OnBoard) {
                        geometrically_off_board = true;
                        first_off_reason = std::string("courtyard ") + pad_place_text(pp);
                    }
                } else {
                    const PadPlace pp =
                        judge_shape_against_board(board, Shape::circle({part.x_um, part.y_um}, 0.0));
                    if (pp != PadPlace::OnBoard) {
                        geometrically_off_board = true;
                        first_off_reason = std::string("anchor ") + pad_place_text(pp);
                    }
                }
            }
        }

        if (part.locked || (!part.uuid.empty() && locked.contains(part.uuid))) {
            if (geometrically_off_board) {
                entry.classification = PlacementClass::LockedOffBoard;
                entry.reason = "locked off board: " + first_off_reason;
                ++report.locked_off_board_count;
                report.locked_off_board_refs.push_back(part.reference);
            } else {
                entry.classification = PlacementClass::LockedOnBoard;
                entry.reason = "locked on board";
                ++report.locked_on_board_count;
            }
            entry.movable = false;
        } else {
            if (geometrically_off_board) {
                entry.classification = PlacementClass::OffBoard;
                entry.reason = first_off_reason;
                ++report.off_board_count;
                report.off_board_refs.push_back(part.reference);
                entry.movable = (mode == PlacementMode::Missing || mode == PlacementMode::All);
            } else {
                entry.classification = PlacementClass::OnBoard;
                ++report.on_board_count;
                entry.movable = (mode == PlacementMode::All);
            }
            if (entry.movable) {
                ++report.movable_count;
                report.movable_refs.push_back(part.reference);
            }
        }

        report.parts.push_back(std::move(entry));
    }

    return report;
}

std::string PlacementClassificationReport::to_json() const {
    std::string out;
    out.reserve(512 + parts.size() * 128);
    out += "{";
    out += "\"mode\":" + escape_json_string(placement_mode_to_string(mode));
    out += ",\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"error_code\":" + escape_json_string(error_code);
    out += ",\"error_message\":" + escape_json_string(error_message);
    out += ",\"counts\":{";
    out += "\"total\":" + std::to_string(total_parts);
    out += ",\"on_board\":" + std::to_string(on_board_count);
    out += ",\"off_board\":" + std::to_string(off_board_count);
    out += ",\"locked_on_board\":" + std::to_string(locked_on_board_count);
    out += ",\"locked_off_board\":" + std::to_string(locked_off_board_count);
    out += ",\"movable\":" + std::to_string(movable_count);
    out += "}";
    out += ",\"off_board_refs\":";
    append_json_string_array(out, off_board_refs);
    out += ",\"locked_off_board_refs\":";
    append_json_string_array(out, locked_off_board_refs);
    out += ",\"movable_refs\":";
    append_json_string_array(out, movable_refs);
    out += ",\"parts\":[";
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& p = parts[i];
        out += "{";
        out += "\"reference\":" + escape_json_string(p.reference);
        out += ",\"uuid\":" + escape_json_string(p.uuid);
        out += ",\"classification\":" + escape_json_string(placement_class_to_string(p.classification));
        out += ",\"movable\":";
        out += p.movable ? "true" : "false";
        out += ",\"has_pads\":";
        out += p.has_pads ? "true" : "false";
        out += ",\"total_pad_count\":" + std::to_string(p.total_pad_count);
        out += ",\"off_board_pad_count\":" + std::to_string(p.off_board_pad_count);
        out += ",\"off_board_pad_numbers\":";
        append_json_string_array(out, p.off_board_pad_numbers);
        out += ",\"reason\":" + escape_json_string(p.reason);
        out += "}";
    }
    out += "]}";
    return out;
}

// ---------------------------------------------------------------------------
// Basic placement legality validation
// ---------------------------------------------------------------------------

namespace {

double courtyard_distance(const PlacementCourtyard& cy, const Shape& other) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& s : cy.shapes_world) best = std::min(best, dist_shape_shape(s, other));
    return best;
}

double courtyard_distance(const PlacementCourtyard& a, const PlacementCourtyard& b) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& s : b.shapes_world) best = std::min(best, courtyard_distance(a, s));
    return best;
}

std::string mm_text(double um) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(3) << um / 1000.0 << " mm";
    return os.str();
}

// Compare the courtyards with the custom gap rules, with the tolerances of KiCad 10.
class GapRuleCheck {
public:
    GapRuleCheck(const PlacementBoard& board, const KiCadDesignRules* rules, PlacementLegalityReport& report)
        : board_(board), report_(report) {
        if (rules == nullptr || rules->placement_rules.empty()) return;
        rules_ = &rules->placement_rules;
        checker_.emplace(board, *rules);
    }

    // Return true if the pair needs no further overlap check.
    bool pair(std::size_t a, std::size_t b, bool back) {
        if (!checker_) return false;
        const auto& pa = board_.parts[a];
        const auto& pb = board_.parts[b];
        const auto& ca = back ? pa.back_courtyard : pa.front_courtyard;
        const auto& cb = back ? pb.back_courtyard : pb.front_courtyard;
        const Box near = ca.bbox_um.inflated(checker_->reach_um());
        if (near.x1 < cb.bbox_um.x0 || near.x0 > cb.bbox_um.x1 || near.y1 < cb.bbox_um.y0 ||
            near.y0 > cb.bbox_um.y1) return true;
        const bool overlap = courtyards_overlap(ca, cb);
        if (!overlap && checker_->reach_um() <= 0.0) return true;
        const double gap = overlap ? 0.0 : courtyard_distance(ca, cb);
        const std::string who = "courtyards of '" + pa.reference + "' and '" + pb.reference + "'";
        bool without_rule = false;
        for (const auto& hit : checker_->pair(a, b, back, gap, overlap)) {
            if (hit.rule < 0) {
                without_rule = true;
                continue;
            }
            report(overlap ? PlacementViolationKind::CourtyardOverlap : PlacementViolationKind::CourtyardGap, hit, pa, &pb,
                   back, overlap ? std::string(back ? "back " : "front ") + who + " overlap"
                                 : gap_text("the gap between the " + who, gap, hit, 2 * kKiCadCourtyardSlackUm));
        }
        return !without_rule;
    }

    void edges() {
        if (!checker_) return;
        for (std::size_t i = 0; i < board_.parts.size() && checker_->reach_um() > 0.0; ++i) {
            const auto& part = board_.parts[i];
            for (const bool back : {false, true}) {
                const auto& cy = back ? part.back_courtyard : part.front_courtyard;
                // A gap of 0 breaks each rule, so this finds the rules for the part before it measures.
                if (cy.empty() || checker_->edge(i, back, 0.0).empty()) continue;
                double gap = std::numeric_limits<double>::infinity();
                const auto ring = [&](const std::vector<Vec2>& pts) {
                    for (std::size_t k = 0; k < pts.size(); ++k) {
                        gap = std::min(gap, courtyard_distance(
                            cy, Shape::capsule(pts[k], pts[(k + 1) % pts.size()], 0.0)));
                    }
                };
                for (const auto& outline : board_.outlines) ring(outline);
                for (const auto& cut : board_.cutouts) {
                    if (cut.kind == Shape::Kind::Polygon) ring(cut.pts);
                    else gap = std::min(gap, courtyard_distance(cy, cut));
                }
                for (const auto& hit : checker_->edge(i, back, gap)) {
                    report(PlacementViolationKind::EdgeGap, hit, part, nullptr, back,
                           gap_text("the gap between the courtyard of '" + part.reference + "' and the board edge",
                                    gap, hit, kKiCadCourtyardSlackUm));
                }
            }
        }
        for (const auto& rule : *rules_) {
            if (!rule.problem.empty()) {
                add(PlacementViolationKind::RuleNotEvaluated, rule.name, "", {}, nullptr,
                    "rule '" + rule.name + "' was not checked: " + rule.problem);
            }
        }
        for (const auto& [id, found] : unknown_) {
            const auto& name = (*rules_)[static_cast<std::size_t>(id)].name;
            add(PlacementViolationKind::RuleNotEvaluated, name, found.side, *found.a, found.b,
                "HyperRoute cannot evaluate rule '" + name + "' in " + std::to_string(found.count) +
                    (found.count == 1 ? " case: " : " cases. The first case: ") + found.text);
        }
    }

private:
    struct Unknown {
        int count = 0;
        const PlacementPart* a = nullptr;
        const PlacementPart* b = nullptr;
        std::string side;
        std::string text;
    };
    const PlacementBoard& board_;
    PlacementLegalityReport& report_;
    const std::vector<KiCadPlacementRule>* rules_ = nullptr;
    std::optional<PlacementRuleChecker> checker_;
    std::map<int, Unknown> unknown_;  // one message for each rule

    static std::string gap_text(const std::string& what, double gap, const PlacementRuleHit& hit, double slack) {
        return what + " is " + mm_text(gap) + (hit.evaluated ? ", the rule needs " : ", KiCad can need ") +
               mm_text(hit.limit_um + slack);
    }
    void add(PlacementViolationKind kind, const std::string& rule, const std::string& side,
             const PlacementPart& a, const PlacementPart* b, std::string text,
             const std::string& severity = "error") {
        if (severity != "warning") report_.legal = false;
        report_.violations.push_back({kind, a.reference, a.uuid, b ? b->reference : "", b ? b->uuid : "",
                                      side, std::move(text), rule, severity});
    }
    void report(PlacementViolationKind kind, const PlacementRuleHit& hit, const PlacementPart& a,
                const PlacementPart* b, bool back, const std::string& text) {
        if (!hit.evaluated) {
            auto& entry = unknown_[hit.rule];
            if (entry.count++ == 0) entry = {1, &a, b, back ? "back" : "front", text};
            return;
        }
        const auto& rule = (*rules_)[static_cast<std::size_t>(hit.rule)];
        add(kind, rule.name, back ? "back" : "front", a, b, "rule '" + rule.name + "': " + text,
            rule.severity == "warning" ? "warning" : "error");
    }
};

}  // namespace

PlacementLegalityReport check_placement_legality(const PlacementBoard& board, const KiCadDesignRules* rules,
                                                 bool allow_offboard_global_fiducials) {
    PlacementLegalityReport report;
    GapRuleCheck gaps(board, rules, report);

    // 1. Board outline containment
    if (!board.has_outline()) {
        report.legal = false;
        report.violations.push_back({
            PlacementViolationKind::NoBoardOutline,
            "",
            "",
            "",
            "",
            "",
            "board has no closed Edge.Cuts outline",
        });
    } else {
        const auto cls = classify_placement_parts(board, PlacementMode::Missing);
        for (std::size_t idx = 0; idx < cls.parts.size(); ++idx) {
            const auto& p = cls.parts[idx];
            if (p.classification == PlacementClass::OffBoard ||
                p.classification == PlacementClass::LockedOffBoard) {
                if (allow_offboard_global_fiducials && idx < board.parts.size() &&
                    is_global_fiducial_placement_part(board.parts[idx])) {
                    continue;
                }
                report.legal = false;
                report.violations.push_back({
                    PlacementViolationKind::OutsideBoardOutline,
                    p.reference,
                    p.uuid,
                    "",
                    "",
                    "",
                    p.reason,
                });
            }
        }
    }

    // 2. Footprint-forbid rule area collisions (ignoring routing-only keepouts)
    for (const auto& ko : board.keepouts) {
        if (!ko.forbid_footprints || ko.outline_um.size() < 3) continue;
        const Shape ko_shape = Shape::polygon(ko.outline_um);
        const auto hits = [&](const Shape& s) {
            if (!shapes_strictly_overlap(s, ko_shape)) return false;
            if (ko.cutouts_um.empty()) return true;
            for (const auto& ring : ko.cutouts_um)
                if (shape_in_polygon(s, ring)) return false;

            // Area of (courtyard intersect keepout) minus the union of the cutouts.
            // A courtyard can span two windows or cross an opening in the outside edge.
            std::vector<Shape> shapes;
            for (const auto& ring : ko.cutouts_um) shapes.push_back(Shape::polygon(ring));
            const double holes = solid_union_area(shapes);
            shapes.push_back(s);
            const double part_area = solid_union_area(shapes);
            shapes.back() = ko_shape;
            const double keepout_area = solid_union_area(shapes);
            shapes.push_back(s);
            return (part_area - holes) - (solid_union_area(shapes) - keepout_area) > kZeroGap;
        };
        for (const auto& part : board.parts) {
            if (ko.owner_index >= 0 && &part == &board.parts.at(static_cast<std::size_t>(ko.owner_index))) continue;
            if (!ko.applies_to_side(part.side)) continue;
            // KiCad tests only the courtyard. Pads have a separate rule.
            const auto& cy = part.active_courtyard();
            if (cy.empty()) continue;
            const bool collides = std::any_of(cy.shapes_world.begin(), cy.shapes_world.end(), hits);
            if (collides) {
                report.legal = false;
                const std::string ko_label = !ko.name.empty() ? ko.name : ko.uuid;
                report.violations.push_back({
                    PlacementViolationKind::FootprintKeepoutCollision,
                    part.reference,
                    part.uuid,
                    ko_label,
                    ko.uuid,
                    placement_side_to_string(part.side),
                    "part '" + part.reference + "' collides with footprint-forbid rule area '" + ko_label + "'",
                });
            }
        }
    }

    // 3. Same-side courtyard-to-courtyard overlap detection
    const std::size_t n = board.parts.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto& a = board.parts[i];
        for (std::size_t j = i + 1; j < n; ++j) {
            const auto& b = board.parts[j];
            if (!a.front_courtyard.empty() && !b.front_courtyard.empty() && !gaps.pair(i, j, false) &&
                courtyards_overlap(a.front_courtyard, b.front_courtyard)) {
                report.legal = false;
                report.violations.push_back({
                    PlacementViolationKind::CourtyardOverlap,
                    a.reference,
                    a.uuid,
                    b.reference,
                    b.uuid,
                    "front",
                    "front courtyards of '" + a.reference + "' and '" + b.reference + "' overlap",
                });
            }
            if (!a.back_courtyard.empty() && !b.back_courtyard.empty() && !gaps.pair(i, j, true) &&
                courtyards_overlap(a.back_courtyard, b.back_courtyard)) {
                report.legal = false;
                report.violations.push_back({
                    PlacementViolationKind::CourtyardOverlap,
                    a.reference,
                    a.uuid,
                    b.reference,
                    b.uuid,
                    "back",
                    "back courtyards of '" + a.reference + "' and '" + b.reference + "' overlap",
                });
            }
        }
    }

    // 4. Gap between a courtyard and the board edge, and rules without a result
    gaps.edges();

    return report;
}

const PlacementLegalityViolation* PlacementLegalityReport::first_error() const {
    const auto it = std::find_if(violations.begin(), violations.end(),
                                 [](const auto& v) { return v.severity != "warning"; });
    return it == violations.end() ? nullptr : &*it;
}

int PlacementLegalityReport::error_count() const {
    return static_cast<int>(std::count_if(violations.begin(), violations.end(),
                                          [](const auto& v) { return v.severity != "warning"; }));
}

std::string PlacementLegalityReport::to_json() const {
    std::string out;
    out.reserve(128 + violations.size() * 128);
    out += "{\"legal\":";
    out += legal ? "true" : "false";
    out += ",\"violation_count\":" + std::to_string(violations.size());
    out += ",\"violations\":[";
    for (std::size_t i = 0; i < violations.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& v = violations[i];
        out += "{";
        out += "\"kind\":" + escape_json_string(placement_violation_kind_to_string(v.kind));
        out += ",\"part_ref\":" + escape_json_string(v.part_ref);
        out += ",\"part_uuid\":" + escape_json_string(v.part_uuid);
        out += ",\"other_ref\":" + escape_json_string(v.other_ref);
        out += ",\"other_uuid\":" + escape_json_string(v.other_uuid);
        out += ",\"side\":" + escape_json_string(v.side);
        out += ",\"detail\":" + escape_json_string(v.detail);
        out += "}";
    }
    out += "]}";
    return out;
}

// ---------------------------------------------------------------------------
// Lossless .kicad_pcb pose / rotation / side write-back
// ---------------------------------------------------------------------------

PlacementWriteResult apply_placement_moves_to_pcb_text(std::string_view pcb_text,
                                                       const std::vector<PlacementMove>& moves) {
    PlacementWriteResult result;

    KiCadPcb pcb;
    try {
        pcb = read_kicad_pcb(pcb_text, UnknownBoardToken::Preserve);
    } catch (const std::exception& ex) {
        result.ok = false;
        result.errors.push_back(std::string("failed to parse .kicad_pcb: ") + ex.what());
        return result;
    }

    if (moves.empty()) {
        result.ok = true;
        result.pcb_text.assign(pcb_text.data(), pcb_text.size());
        return result;
    }

    // Build deterministic lookup indices over footprints
    std::map<std::string, std::vector<std::size_t>> by_uuid;
    std::map<std::string, std::vector<std::size_t>> by_ref;
    for (std::size_t i = 0; i < pcb.footprints.size(); ++i) {
        const auto& fp = pcb.footprints[i];
        if (!fp.uuid.empty()) by_uuid[fp.uuid].push_back(i);
        if (!fp.reference.empty()) by_ref[fp.reference].push_back(i);
    }

    struct ResolvedMove {
        std::size_t fp_index = 0;
        PlacementMove move;
    };
    std::vector<ResolvedMove> resolved;
    resolved.reserve(moves.size());
    std::set<std::size_t> seen_fp_indices;

    // Atomic preflight validation: collect every error before touching a single byte.
    for (std::size_t mi = 0; mi < moves.size(); ++mi) {
        const auto& m = moves[mi];
        const std::string label = !m.ref.empty() ? m.ref : (!m.uuid.empty() ? m.uuid : ("move#" + std::to_string(mi)));

        if (!std::isfinite(m.new_x_um) || !std::isfinite(m.new_y_um) || !std::isfinite(m.new_angle_deg)) {
            result.errors.push_back("non-finite coordinate or angle for '" + label + "'");
            continue;
        }
        if (m.ref.empty() && m.uuid.empty() && !m.footprint_index.has_value()) {
            result.errors.push_back("move#" + std::to_string(mi) + " specifies neither ref nor uuid");
            continue;
        }

        std::optional<std::size_t> target_idx;
        if (m.footprint_index.has_value()) {
            const std::size_t idx = *m.footprint_index;
            if (idx >= pcb.footprints.size()) {
                result.errors.push_back("footprint_index " + std::to_string(idx) + " out of range");
                continue;
            }
            if (!m.uuid.empty() && pcb.footprints[idx].uuid != m.uuid) {
                result.errors.push_back("move uuid '" + m.uuid + "' does not match footprint at index " +
                                        std::to_string(idx));
                continue;
            }
            if (!m.ref.empty() && pcb.footprints[idx].reference != m.ref) {
                result.errors.push_back("move ref '" + m.ref + "' does not match footprint '" +
                                        pcb.footprints[idx].reference + "' at index " + std::to_string(idx));
                continue;
            }
            target_idx = idx;
        } else if (!m.uuid.empty()) {
            auto it = by_uuid.find(m.uuid);
            if (it == by_uuid.end() || it->second.empty()) {
                result.errors.push_back("unknown footprint uuid '" + m.uuid + "'");
                continue;
            }
            if (it->second.size() > 1) {
                result.errors.push_back("ambiguous footprint uuid '" + m.uuid +
                                        "' matches multiple footprints; specify footprint_index");
                continue;
            }
            if (!m.ref.empty() && pcb.footprints[it->second[0]].reference != m.ref) {
                result.errors.push_back("move ref '" + m.ref + "' does not match footprint '" +
                                        pcb.footprints[it->second[0]].reference + "' for uuid '" + m.uuid + "'");
                continue;
            }
            target_idx = it->second[0];
        } else {
            auto it = by_ref.find(m.ref);
            if (it == by_ref.end() || it->second.empty()) {
                result.errors.push_back("unknown footprint ref '" + m.ref + "'");
                continue;
            }
            if (it->second.size() > 1) {
                result.errors.push_back("ambiguous footprint ref '" + m.ref +
                                        "' matches multiple footprints; specify uuid");
                continue;
            }
            target_idx = it->second[0];
        }

        const std::size_t fpi = *target_idx;
        if (!seen_fp_indices.insert(fpi).second) {
            result.errors.push_back("duplicate move target for footprint '" +
                                    pcb.footprints[fpi].reference + "'");
            continue;
        }
        if (pcb.footprints[fpi].locked) {
            result.errors.push_back("refused to move locked footprint '" +
                                    pcb.footprints[fpi].reference + "'");
            continue;
        }
        resolved.push_back({fpi, m});
    }

    if (!result.errors.empty()) {
        result.ok = false;
        result.pcb_text.clear();
        return result;
    }

    // Collect surgical byte-span patches for every non-no-op move.
    std::vector<BytePatch> patches;
    for (const auto& rm : resolved) {
        const auto& fp = pcb.footprints[rm.fp_index];
        const PlacementSide old_side = (fp.layer == "B.Cu") ? PlacementSide::Back : PlacementSide::Front;
        const bool pos_changed = std::abs(rm.move.new_x_um - fp.position_um.x) > kPoseTolUm ||
                                 std::abs(rm.move.new_y_um - fp.position_um.y) > kPoseTolUm;
        const bool angle_changed = angular_diff_deg(rm.move.new_angle_deg, fp.rotation_deg) > kAngleTolDeg;
        const bool flip_side = (rm.move.new_side != old_side);

        if (!pos_changed && !angle_changed && !flip_side) {
            ++result.noop_moves;
            continue;
        }

        const auto& fp_node = pcb.root.items[fp.top_level_index];
        for (const auto* zone : fp_node.find_all("zone"))
            if (zone->find("keepout")) move_zone(*zone, fp, rm.move, flip_side, patches);
        collect_footprint_move_patches(fp_node, pcb.raw_text, fp.rotation_deg, rm.move, flip_side,
                                       angle_changed, patches);
        ++result.applied_moves;
    }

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
            result.errors.push_back("internal error: invalid byte patch span");
            return result;
        }
        if (i > 0 && patches[i - 1].end > patches[i].start) {
            result.ok = false;
            result.errors.push_back("internal error: overlapping byte patch spans");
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

std::string LayoutReuseResult::to_json() const {
    std::string out = "{\"schema_version\":1,\"ok\":";
    out += ok() ? "true" : "false";
    out += ",\"error\":" + escape_json_string(error);
    out += ",\"variant\":";
    out += variant == ReuseVariant::Keep ? "\"keep\"" : variant == ReuseVariant::Pull ? "\"pull\"" : "\"ignore\"";
    out += ",\"transform\":";
    if (!fitted) {
        out += "null";
    } else {
        out += "{\"basis\":";
        out += anchors.size() >= 2 ? "\"anchors\"" : "\"outline\"";
        out += ",\"anchors\":";
        append_json_string_array(out, anchors);
        out += ",\"rotation_deg\":" + std::to_string(rotation_deg);
        out += ",\"translation_um\":[" + format_double_classic(translation_um.x) + "," +
               format_double_classic(translation_um.y) + "]}";
    }
    out += ",\"matches\":[";
    for (const auto& match : matches) {
        if (&match != &matches.front()) out += ',';
        out += "{\"reference\":" + escape_json_string(match.reference) +
               ",\"target\":" + escape_json_string(match.target) +
               ",\"tier\":" + std::to_string(match.tier) +
               ",\"old_footprint\":" + escape_json_string(match.old_footprint) +
               ",\"new_footprint\":" + escape_json_string(match.new_footprint) + "}";
    }
    out += "],\"added\":";
    append_json_string_array(out, added);
    out += ",\"removed\":";
    append_json_string_array(out, removed);
    out += ",\"ambiguous\":";
    append_json_string_array(out, ambiguous);
    out += ",\"changed_footprints\":";
    append_json_string_array(out, changed_footprints);
    out += ",\"changed_nets\":";
    append_json_string_array(out, changed_nets);
    out += ",\"kept\":";
    append_json_string_array(out, kept);
    out += ",\"unplaced\":";
    append_json_string_array(out, unplaced);
    if (!floorplan_rules.rules.empty()) out += ",\"floorplan_rules\":" + floorplan_rules.to_json();
    return out + "}\n";
}

std::vector<FloorplanChannelArray> extract_channel_arrays(
    const PlacementBoard& board, const ChannelArrayDiscoverOptions& options) {
    return discover_channel_arrays(board, options);
}

std::string serialize_channel_array_floorplan_json(
    const std::vector<FloorplanChannelArray>& arrays) {
    return "{\"schema_version\": 1, \"channel_arrays\": " + channel_arrays_to_json(arrays) + "}\n";
}

}  // namespace kr
