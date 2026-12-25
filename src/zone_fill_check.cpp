// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_fill_check.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "board_shapes.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/thermal_dc.hpp"

namespace kr {

namespace {

// 0.5 nm integer units: every KiCad nanometre coordinate and every half-width
// of an integer-nanometre track, via, or pad is an exact integer.
constexpr double kHalfNmPerUm = 2000.0;
constexpr std::int64_t kMinBucketSize = 2'000'000;  // 1000 um in half-nm units
constexpr std::size_t kIndexEdgeThreshold = 32;
constexpr int kMaxGridDim = 128;
constexpr int kMaxYStrips = 256;

inline std::int64_t to_exact(double um) {
    return static_cast<std::int64_t>(std::llround(um * kHalfNmPerUm));
}

inline exact::Point to_exact_pt(Vec2 p) {
    return {to_exact(p.x), to_exact(p.y)};
}

inline Vec2 from_exact_pt(exact::Point p) {
    return {static_cast<double>(p.x) / kHalfNmPerUm, static_cast<double>(p.y) / kHalfNmPerUm};
}

struct ExactBox {
    std::int64_t x0 = std::numeric_limits<std::int64_t>::max();
    std::int64_t y0 = std::numeric_limits<std::int64_t>::max();
    std::int64_t x1 = std::numeric_limits<std::int64_t>::min();
    std::int64_t y1 = std::numeric_limits<std::int64_t>::min();

    bool empty() const { return x0 > x1 || y0 > y1; }

    void add(exact::Point p) {
        if (p.x < x0) x0 = p.x;
        if (p.y < y0) y0 = p.y;
        if (p.x > x1) x1 = p.x;
        if (p.y > y1) y1 = p.y;
    }

    void add(const ExactBox& b) {
        if (b.empty()) return;
        if (b.x0 < x0) x0 = b.x0;
        if (b.y0 < y0) y0 = b.y0;
        if (b.x1 > x1) x1 = b.x1;
        if (b.y1 > y1) y1 = b.y1;
    }

    ExactBox inflated(std::int64_t r) const {
        if (empty()) return *this;
        return {x0 - r, y0 - r, x1 + r, y1 + r};
    }

    bool overlaps(const ExactBox& o) const {
        return !(x1 < o.x0 || o.x1 < x0 || y1 < o.y0 || o.y1 < y0);
    }

    bool contains(exact::Point p) const {
        return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1;
    }
};

struct ExactEdge {
    exact::Point a;
    exact::Point b;
    std::int64_t x0 = 0;
    std::int64_t y0 = 0;
    std::int64_t x1 = 0;
    std::int64_t y1 = 0;
};

struct QueryScratch {
    std::vector<std::uint32_t> seen;
    std::vector<std::size_t> hits;
    std::uint32_t stamp = 0;

    void begin(std::size_t edge_count) {
        if (seen.size() < edge_count) seen.assign(edge_count, 0);
        hits.clear();
        ++stamp;
        if (stamp == 0) {
            std::fill(seen.begin(), seen.end(), 0);
            stamp = 1;
        }
    }

    bool mark(std::size_t idx) {
        if (seen[idx] == stamp) return false;
        seen[idx] = stamp;
        return true;
    }
};

inline bool point_on_segment(exact::Point a, exact::Point b, exact::Point p) {
    if (p.x < std::min(a.x, b.x) || p.x > std::max(a.x, b.x) ||
        p.y < std::min(a.y, b.y) || p.y > std::max(a.y, b.y)) {
        return false;
    }
    return exact::orientation(a, b, p) == 0;
}

struct ExactPoly {
    std::vector<exact::Point> pts;
    std::vector<ExactEdge> edges;
    ExactBox box;

    // Horizontal Y-strip acceleration for exact ray-casting.
    int num_strips = 0;
    std::uint64_t strip_h = 1;
    std::vector<std::vector<std::size_t>> y_strips;

    // 2D grid acceleration for exact edge proximity queries.
    int gx = 0;
    int gy = 0;
    std::uint64_t cell_size = static_cast<std::uint64_t>(kMinBucketSize);
    std::vector<std::vector<std::size_t>> grid;

    static ExactPoly build(const std::vector<Vec2>& raw_pts, bool build_indices) {
        ExactPoly poly;
        poly.pts.reserve(raw_pts.size());
        for (const Vec2& p : raw_pts) {
            const exact::Point ep = to_exact_pt(p);
            if (!poly.pts.empty() && poly.pts.back() == ep) continue;
            poly.pts.push_back(ep);
        }
        while (poly.pts.size() > 1 && poly.pts.front() == poly.pts.back()) {
            poly.pts.pop_back();
        }
        if (poly.pts.size() < 3) {
            poly.pts.clear();
            return poly;
        }
        poly.edges.reserve(poly.pts.size());
        for (std::size_t i = 0; i < poly.pts.size(); ++i) {
            const exact::Point a = poly.pts[i];
            const exact::Point b = poly.pts[(i + 1) % poly.pts.size()];
            poly.box.add(a);
            if (a == b) continue;
            poly.edges.push_back({a, b, std::min(a.x, b.x), std::min(a.y, b.y),
                                  std::max(a.x, b.x), std::max(a.y, b.y)});
        }
        if (build_indices && poly.edges.size() > kIndexEdgeThreshold && !poly.box.empty()) {
            poly.build_acceleration();
        }
        return poly;
    }

    bool valid() const { return !edges.empty(); }

    void build_acceleration() {
        const std::uint64_t span_x = static_cast<std::uint64_t>(box.x1 - box.x0);
        const std::uint64_t span_y = static_cast<std::uint64_t>(box.y1 - box.y0);

        // Build Y strips.
        num_strips = std::min(kMaxYStrips, std::max(1, static_cast<int>(edges.size() / 8)));
        strip_h = std::max<std::uint64_t>(1, span_y / static_cast<std::uint64_t>(num_strips) + 1);
        y_strips.assign(static_cast<std::size_t>(num_strips), {});
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            const int s0 = strip_for_y(edges[ei].y0);
            const int s1 = strip_for_y(edges[ei].y1);
            for (int s = s0; s <= s1; ++s) {
                y_strips[static_cast<std::size_t>(s)].push_back(ei);
            }
        }

        // Build 2D cell grid.
        const std::uint64_t max_span = std::max(span_x, span_y);
        cell_size = std::max<std::uint64_t>(
            static_cast<std::uint64_t>(kMinBucketSize),
            max_span / static_cast<std::uint64_t>(kMaxGridDim) + 1);
        gx = static_cast<int>(span_x / cell_size) + 1;
        gy = static_cast<int>(span_y / cell_size) + 1;
        grid.assign(static_cast<std::size_t>(gx) * static_cast<std::size_t>(gy), {});
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            const int cx0 = cell_for_x(edges[ei].x0);
            const int cx1 = cell_for_x(edges[ei].x1);
            const int cy0 = cell_for_y(edges[ei].y0);
            const int cy1 = cell_for_y(edges[ei].y1);
            for (int cy = cy0; cy <= cy1; ++cy) {
                const std::size_t row = static_cast<std::size_t>(cy) * static_cast<std::size_t>(gx);
                for (int cx = cx0; cx <= cx1; ++cx) {
                    grid[row + static_cast<std::size_t>(cx)].push_back(ei);
                }
            }
        }
    }

    int strip_for_y(std::int64_t y) const {
        if (y <= box.y0) return 0;
        if (y >= box.y1) return num_strips - 1;
        const std::uint64_t dy = static_cast<std::uint64_t>(y - box.y0);
        return std::min(num_strips - 1, static_cast<int>(dy / strip_h));
    }

    int cell_for_x(std::int64_t x) const {
        if (x <= box.x0) return 0;
        if (x >= box.x1) return gx - 1;
        return std::min(gx - 1, static_cast<int>(static_cast<std::uint64_t>(x - box.x0) / cell_size));
    }

    int cell_for_y(std::int64_t y) const {
        if (y <= box.y0) return 0;
        if (y >= box.y1) return gy - 1;
        return std::min(gy - 1, static_cast<int>(static_cast<std::uint64_t>(y - box.y0) / cell_size));
    }

    // Exact integer point-in-or-on-polygon test (even-odd rule; boundary counts as inside).
    // KiCad keyhole bridges (traversed twice in opposite directions) cancel for strict interior
    // holes and count as solid copper if the point lies directly on the bridge.
    bool contains_or_on_edge(exact::Point p, bool* out_on_edge = nullptr) const {
        if (out_on_edge) *out_on_edge = false;
        if (!box.contains(p)) return false;
        bool inside = false;
        auto visit = [&](std::size_t ei) -> bool {
            const ExactEdge& e = edges[ei];
            if (p.y < e.y0 || p.y > e.y1 || p.x > e.x1) return false;
            if (p.x >= e.x0 && point_on_segment(e.a, e.b, p)) {
                if (out_on_edge) *out_on_edge = true;
                return true;
            }
            if ((e.a.y > p.y) != (e.b.y > p.y)) {
                const int o = exact::orientation(e.a, e.b, p);
                if (e.a.y < e.b.y ? (o > 0) : (o < 0)) inside = !inside;
            }
            return false;
        };
        if (num_strips > 0) {
            for (const std::size_t ei : y_strips[static_cast<std::size_t>(strip_for_y(p.y))]) {
                if (visit(ei)) return true;
            }
        } else {
            for (std::size_t ei = 0; ei < edges.size(); ++ei) {
                if (visit(ei)) return true;
            }
        }
        return inside;
    }

    void collect_edges_in_box(const ExactBox& query, QueryScratch& scratch) const {
        scratch.hits.clear();
        if (!box.overlaps(query)) return;
        if (gx > 0 && gy > 0) {
            const int cx0 = cell_for_x(query.x0);
            const int cx1 = cell_for_x(query.x1);
            const int cy0 = cell_for_y(query.y0);
            const int cy1 = cell_for_y(query.y1);
            scratch.begin(edges.size());
            for (int cy = cy0; cy <= cy1; ++cy) {
                const std::size_t row = static_cast<std::size_t>(cy) * static_cast<std::size_t>(gx);
                for (int cx = cx0; cx <= cx1; ++cx) {
                    for (const std::size_t ei : grid[row + static_cast<std::size_t>(cx)]) {
                        if (!scratch.mark(ei)) continue;
                        const ExactEdge& e = edges[ei];
                        if (e.x1 < query.x0 || e.x0 > query.x1 ||
                            e.y1 < query.y0 || e.y0 > query.y1) {
                            continue;
                        }
                        scratch.hits.push_back(ei);
                    }
                }
            }
            return;
        }
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            const ExactEdge& e = edges[ei];
            if (e.x1 < query.x0 || e.x0 > query.x1 ||
                e.y1 < query.y0 || e.y0 > query.y1) {
                continue;
            }
            scratch.hits.push_back(ei);
        }
    }
};

// Optional holes support (used by the ThermalDcBoard overload).
struct ExactPour {
    ExactPoly outer;
    std::vector<ExactPoly> holes;

    bool point_in_solid(exact::Point p) const {
        if (!outer.contains_or_on_edge(p)) return false;
        for (const ExactPoly& h : holes) {
            bool on_edge = false;
            if (h.contains_or_on_edge(p, &on_edge) && !on_edge) return false;
        }
        return true;
    }
};

bool edges_touch_circle(const ExactPoly& poly, exact::Point c, std::int64_t r,
                        QueryScratch& scratch, Vec2& hit_um) {
    const ExactBox qb{c.x - r, c.y - r, c.x + r, c.y + r};
    poly.collect_edges_in_box(qb, scratch);
    for (const std::size_t ei : scratch.hits) {
        const ExactEdge& e = poly.edges[ei];
        if (exact::contact(e.a, e.b, c, r) != exact::Contact::Apart) {
            hit_um = from_exact_pt(c);
            return true;
        }
    }
    return false;
}

bool edges_touch_capsule(const ExactPoly& poly, exact::Point p0, exact::Point p1,
                         std::int64_t r, QueryScratch& scratch, Vec2& hit_um) {
    ExactBox qb;
    qb.add(p0);
    qb.add(p1);
    qb = qb.inflated(r);
    poly.collect_edges_in_box(qb, scratch);
    for (const std::size_t ei : scratch.hits) {
        const ExactEdge& e = poly.edges[ei];
        if (exact::crossing(e.a, e.b, p0, p1) != exact::Crossing::Apart) {
            hit_um = from_exact_pt(e.a);
            return true;
        }
        if (exact::contact(e.a, e.b, p0, r) != exact::Contact::Apart) {
            hit_um = from_exact_pt(p0);
            return true;
        }
        if (exact::contact(e.a, e.b, p1, r) != exact::Contact::Apart) {
            hit_um = from_exact_pt(p1);
            return true;
        }
        if (exact::contact(p0, p1, e.a, r) != exact::Contact::Apart) {
            hit_um = from_exact_pt(e.a);
            return true;
        }
        if (exact::contact(p0, p1, e.b, r) != exact::Contact::Apart) {
            hit_um = from_exact_pt(e.b);
            return true;
        }
    }
    return false;
}

bool edges_cross_poly(const ExactPoly& a, const ExactPoly& b,
                      QueryScratch& scratch, Vec2& hit_um) {
    const bool b_smaller = b.edges.size() <= a.edges.size();
    const ExactPoly& small = b_smaller ? b : a;
    const ExactPoly& big = b_smaller ? a : b;
    for (const ExactEdge& se : small.edges) {
        const ExactBox eb{se.x0, se.y0, se.x1, se.y1};
        big.collect_edges_in_box(eb, scratch);
        for (const std::size_t ei : scratch.hits) {
            const ExactEdge& be = big.edges[ei];
            if (exact::crossing(be.a, be.b, se.a, se.b) != exact::Crossing::Apart) {
                hit_um = from_exact_pt(se.a);
                return true;
            }
        }
    }
    return false;
}

bool poly_touches_circle(const ExactPoly& poly, exact::Point c, std::int64_t r,
                         QueryScratch& scratch, Vec2& hit_um) {
    const ExactBox qb{c.x - r, c.y - r, c.x + r, c.y + r};
    if (!poly.box.overlaps(qb)) return false;
    if (poly.contains_or_on_edge(c)) {
        hit_um = from_exact_pt(c);
        return true;
    }
    return edges_touch_circle(poly, c, r, scratch, hit_um);
}

bool poly_touches_capsule(const ExactPoly& poly, exact::Point p0, exact::Point p1,
                          std::int64_t r, QueryScratch& scratch, Vec2& hit_um) {
    ExactBox qb;
    qb.add(p0);
    qb.add(p1);
    qb = qb.inflated(r);
    if (!poly.box.overlaps(qb)) return false;
    if (poly.contains_or_on_edge(p0)) {
        hit_um = from_exact_pt(p0);
        return true;
    }
    if (p1 != p0 && poly.contains_or_on_edge(p1)) {
        hit_um = from_exact_pt(p1);
        return true;
    }
    return edges_touch_capsule(poly, p0, p1, r, scratch, hit_um);
}

bool poly_touches_poly(const ExactPoly& a, const ExactPoly& b,
                       QueryScratch& scratch, Vec2& hit_um) {
    if (!a.box.overlaps(b.box)) return false;
    if (edges_cross_poly(a, b, scratch, hit_um)) return true;
    if (!b.pts.empty() && a.contains_or_on_edge(b.pts.front())) {
        hit_um = from_exact_pt(b.pts.front());
        return true;
    }
    if (!a.pts.empty() && b.contains_or_on_edge(a.pts.front())) {
        hit_um = from_exact_pt(a.pts.front());
        return true;
    }
    return false;
}

bool poly_touches_shape(const ExactPoly& poly, const Shape& shape,
                        QueryScratch& scratch, Vec2& hit_um) {
    if (shape.kind == Shape::Kind::Circle) {
        return poly_touches_circle(poly, to_exact_pt(shape.a),
                                   std::max<std::int64_t>(0, to_exact(shape.r)), scratch, hit_um);
    }
    if (shape.kind == Shape::Kind::Capsule) {
        return poly_touches_capsule(poly, to_exact_pt(shape.a), to_exact_pt(shape.b),
                                    std::max<std::int64_t>(0, to_exact(shape.r)), scratch, hit_um);
    }
    const ExactPoly sp = ExactPoly::build(shape.pts, false);
    if (!sp.valid()) return false;
    return poly_touches_poly(poly, sp, scratch, hit_um);
}

bool poly_touches_arc(const ExactPoly& poly, const KiCadArc& arc,
                      QueryScratch& scratch, Vec2& hit_um) {
    const exact::Point s = to_exact_pt(arc.start_um);
    const exact::Point m = to_exact_pt(arc.mid_um);
    const exact::Point e = to_exact_pt(arc.end_um);
    const std::int64_t half_w = std::max<std::int64_t>(0, to_exact(0.5 * arc.width_um));

    if (exact::orientation(s, m, e) == 0) {
        return poly_touches_capsule(poly, s, e, half_w, scratch, hit_um);
    }

    // Fast exact checks at endpoints and midpoint.
    if (poly_touches_circle(poly, s, half_w, scratch, hit_um)) return true;
    if (poly_touches_circle(poly, e, half_w, scratch, hit_um)) return true;
    if (poly_touches_circle(poly, m, half_w, scratch, hit_um)) return true;

    // Two-sided exact integer chord filter:
    // - outer chords (enclose_copper=true) strictly enclose the arc copper -> no hit proves apart.
    // - inner chords (shrunk by sagitta) lie strictly inside the arc copper -> hit proves touch.
    const auto outer_chords = arc.chords(true);
    const auto plain_chords = arc.chords(false);
    ExactBox arc_outer_box;
    bool any_outer_hit = false;
    for (std::size_t i = 0; i < outer_chords.size(); ++i) {
        const auto& oc = outer_chords[i];
        const exact::Point c0 = to_exact_pt(oc.start_um);
        const exact::Point c1 = to_exact_pt(oc.end_um);
        const std::int64_t r_outer = std::max<std::int64_t>(0, to_exact(0.5 * oc.width_um)) + 1;
        arc_outer_box.add(c0);
        arc_outer_box.add(c1);
        if (!poly_touches_capsule(poly, c0, c1, r_outer, scratch, hit_um)) continue;
        any_outer_hit = true;
        if (i < plain_chords.size()) {
            const double sagitta = std::max(0.0, 0.5 * (oc.width_um - plain_chords[i].width_um));
            const std::int64_t r_inner = to_exact(0.5 * arc.width_um - sagitta) - 1;
            if (r_inner >= 0 && poly_touches_capsule(poly, c0, c1, r_inner, scratch, hit_um)) {
                return true;
            }
        }
    }
    if (!any_outer_hit) return false;

    // Ambiguous band (within <= kArcChordErrorUm of touching): resolve with analytical arc distance.
    const std::int64_t margin = half_w + to_exact(kArcChordErrorUm) + 2;
    const ExactBox query = arc_outer_box.inflated(margin);
    const double half_w_um = 0.5 * arc.width_um;
    poly.collect_edges_in_box(query, scratch);
    for (const std::size_t ei : scratch.hits) {
        const ExactEdge& edge = poly.edges[ei];
        std::vector<double> ts;
        Vec2 closest;
        const Vec2 u = from_exact_pt(edge.a);
        const Vec2 v = from_exact_pt(edge.b);
        const double dist = arc.edge_intersections(u, v, ts, &closest);
        if (dist <= half_w_um + 1e-9) {
            hit_um = closest;
            return true;
        }
    }
    return false;
}

bool pour_touches_circle(const ExactPour& pour, exact::Point c, std::int64_t r,
                         QueryScratch& scratch, Vec2& hit_um) {
    if (pour.holes.empty()) return poly_touches_circle(pour.outer, c, r, scratch, hit_um);
    if (!pour.outer.box.overlaps({c.x - r, c.y - r, c.x + r, c.y + r})) return false;
    if (pour.point_in_solid(c)) {
        hit_um = from_exact_pt(c);
        return true;
    }
    if (edges_touch_circle(pour.outer, c, r, scratch, hit_um)) return true;
    for (const ExactPoly& h : pour.holes) {
        if (edges_touch_circle(h, c, r, scratch, hit_um)) return true;
    }
    return false;
}

bool pour_touches_capsule(const ExactPour& pour, exact::Point p0, exact::Point p1,
                          std::int64_t r, QueryScratch& scratch, Vec2& hit_um) {
    if (pour.holes.empty()) return poly_touches_capsule(pour.outer, p0, p1, r, scratch, hit_um);
    ExactBox qb;
    qb.add(p0);
    qb.add(p1);
    qb = qb.inflated(r);
    if (!pour.outer.box.overlaps(qb)) return false;
    if (pour.point_in_solid(p0)) {
        hit_um = from_exact_pt(p0);
        return true;
    }
    if (p1 != p0 && pour.point_in_solid(p1)) {
        hit_um = from_exact_pt(p1);
        return true;
    }
    if (edges_touch_capsule(pour.outer, p0, p1, r, scratch, hit_um)) return true;
    for (const ExactPoly& h : pour.holes) {
        if (edges_touch_capsule(h, p0, p1, r, scratch, hit_um)) return true;
    }
    return false;
}

bool pour_touches_poly(const ExactPour& pour, const ExactPoly& other,
                       QueryScratch& scratch, Vec2& hit_um) {
    if (pour.holes.empty()) return poly_touches_poly(pour.outer, other, scratch, hit_um);
    if (!pour.outer.box.overlaps(other.box)) return false;
    if (edges_cross_poly(pour.outer, other, scratch, hit_um)) return true;
    for (const ExactPoly& h : pour.holes) {
        if (edges_cross_poly(h, other, scratch, hit_um)) return true;
    }
    if (!other.pts.empty() && pour.point_in_solid(other.pts.front())) {
        hit_um = from_exact_pt(other.pts.front());
        return true;
    }
    if (!pour.outer.pts.empty() && other.contains_or_on_edge(pour.outer.pts.front())) {
        hit_um = from_exact_pt(pour.outer.pts.front());
        return true;
    }
    return false;
}

bool pour_touches_shape(const ExactPour& pour, const Shape& shape,
                        QueryScratch& scratch, Vec2& hit_um) {
    if (shape.kind == Shape::Kind::Circle) {
        return pour_touches_circle(pour, to_exact_pt(shape.a),
                                   std::max<std::int64_t>(0, to_exact(shape.r)), scratch, hit_um);
    }
    if (shape.kind == Shape::Kind::Capsule) {
        return pour_touches_capsule(pour, to_exact_pt(shape.a), to_exact_pt(shape.b),
                                    std::max<std::int64_t>(0, to_exact(shape.r)), scratch, hit_um);
    }
    const ExactPoly sp = ExactPoly::build(shape.pts, false);
    if (!sp.valid()) return false;
    return pour_touches_poly(pour, sp, scratch, hit_um);
}

bool zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& z) {
    if (z.name == "$teardrop_padvia$") return true;
    if (z.top_level_index > 0 && z.top_level_index < pcb.root.size()) {
        const auto& znode = pcb.root.items[z.top_level_index];
        if (const auto* attr = znode.find("attr"); attr && attr->find("teardrop")) return true;
    }
    return false;
}

bool node_yes(const KiCadSExpr* node) {
    return node && (node->size() < 2 || node->atom_at(1) == "yes");
}

std::string zone_display_name(const KiCadZone& z, std::size_t index) {
    if (!z.name.empty()) return z.name;
    if (!z.uuid.empty()) return z.uuid;
    return "zone_" + std::to_string(index + 1);
}

std::string format_zone_label(const std::string& name, const std::string& net) {
    std::string out = "zone '" + name + "'";
    if (!net.empty()) out += " (net " + net + ")";
    return out;
}

std::string format_net_suffix(const std::string& net) {
    return net.empty() ? " (no net)" : (" on net " + net);
}

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if (c < 0x20u) {
                    o << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                      << static_cast<int>(c) << std::dec;
                } else {
                    o << static_cast<char>(c);
                }
                break;
        }
    }
    o << '"';
    return o.str();
}

struct TieGroup {
    int footprint = -1;
    std::set<std::string> pads;
    std::set<std::string> nets;
};

void read_footprint_ties(const KiCadSExpr& fp_node, int fp_index, std::vector<TieGroup>& ties) {
    const auto* groups = fp_node.find("net_tie_pad_groups");
    if (!groups) return;
    for (std::size_t i = 1; i < groups->size(); ++i) {
        auto& tie = ties.emplace_back();
        tie.footprint = fp_index;
        std::string name;
        for (const char c : groups->atom_at(i) + ",") {
            if (c == ',') {
                if (!name.empty()) tie.pads.insert(name);
                name.clear();
            } else if (c != ' ') {
                name.push_back(c);
            }
        }
    }
}

struct ForeignCopper {
    enum class Kind { Track, Arc, Via, Pad, ZoneFill };
    Kind kind = Kind::Track;
    std::string net;
    std::string label;
    int zone_index = -1;
    std::vector<std::size_t> ties;  // net-tie groups containing this pad

    // Geometry payload.
    exact::Point a{};
    exact::Point b{};
    std::int64_t r = 0;
    const KiCadArc* arc = nullptr;
    std::vector<Shape> pad_shapes;
    const ExactPoly* zone_poly = nullptr;
    ExactBox box;
};

bool is_other_net(const std::string& fill_net, int fill_zone_idx,
                  const ForeignCopper& other, const std::vector<TieGroup>& ties) {
    if (other.zone_index >= 0 && other.zone_index == fill_zone_idx) return false;
    if (!fill_net.empty() && other.net == fill_net) return false;
    if (!fill_net.empty() && !other.ties.empty()) {
        for (const std::size_t t : other.ties) {
            if (ties[t].nets.contains(fill_net)) return false;
        }
    }
    return true;
}

const char* foreign_kind_str(ForeignCopper::Kind k) {
    switch (k) {
        case ForeignCopper::Kind::Track:    return "track";
        case ForeignCopper::Kind::Arc:      return "arc";
        case ForeignCopper::Kind::Via:      return "via";
        case ForeignCopper::Kind::Pad:      return "pad";
        case ForeignCopper::Kind::ZoneFill: return "zone";
    }
    return "track";
}

void finalize_report(ZoneFillCheckReport& report) {
    std::sort(report.missing_fills.begin(), report.missing_fills.end(),
              [](const MissingZoneFill& a, const MissingZoneFill& b) {
                  return std::tie(a.net, a.layer, a.zone_name, a.zone_uuid) <
                         std::tie(b.net, b.layer, b.zone_name, b.zone_uuid);
              });
    report.missing_fills.erase(
        std::unique(report.missing_fills.begin(), report.missing_fills.end(),
                    [](const MissingZoneFill& a, const MissingZoneFill& b) {
                        return std::tie(a.net, a.layer, a.zone_name, a.zone_uuid) ==
                               std::tie(b.net, b.layer, b.zone_name, b.zone_uuid);
                    }),
        report.missing_fills.end());

    std::sort(report.stale_fills.begin(), report.stale_fills.end(),
              [](const StaleZoneFill& a, const StaleZoneFill& b) {
                  return std::tie(a.net, a.layer, a.zone_name, a.zone_uuid,
                                  a.other_kind, a.other_object, a.other_net,
                                  a.location_um.x, a.location_um.y) <
                         std::tie(b.net, b.layer, b.zone_name, b.zone_uuid,
                                  b.other_kind, b.other_object, b.other_net,
                                  b.location_um.x, b.location_um.y);
              });
    report.stale_fills.erase(
        std::unique(report.stale_fills.begin(), report.stale_fills.end(),
                    [](const StaleZoneFill& a, const StaleZoneFill& b) {
                        return std::tie(a.net, a.layer, a.zone_name, a.zone_uuid,
                                        a.other_kind, a.other_object, a.other_net) ==
                               std::tie(b.net, b.layer, b.zone_name, b.zone_uuid,
                                        b.other_kind, b.other_object, b.other_net);
                    }),
        report.stale_fills.end());

    report.ok = report.stale_fills.empty();
}

}  // namespace

std::vector<std::string> ZoneFillCheckReport::warning_messages() const {
    std::vector<std::string> out;
    out.reserve(missing_fills.size());
    for (const auto& m : missing_fills) {
        out.push_back("Zone '" + m.zone_name + "'" +
                      (m.net.empty() ? "" : (" (net " + m.net + ")")) +
                      " has no saved fill on layer " + m.layer + ".");
    }
    return out;
}

std::string ZoneFillCheckReport::refusal_message() const {
    if (stale_fills.empty()) return {};
    const auto& first = stale_fills.front();
    std::string msg = "old zone fill on layer " + first.layer + ": " +
                      format_zone_label(first.zone_name, first.net) +
                      " touches " + first.other_object;
    if (stale_fills.size() > 1) {
        msg += " (+" + std::to_string(stale_fills.size() - 1) + " more)";
    }
    msg += ". Refill all zones in KiCad and save the board before you run this command.";
    return msg;
}

std::string ZoneFillCheckReport::missing_fill_message() const {
    if (missing_fills.empty()) return {};
    std::string msg;
    const std::size_t limit = std::min<std::size_t>(missing_fills.size(), 4);
    for (std::size_t i = 0; i < limit; ++i) {
        if (i > 0) msg += "; ";
        const auto& m = missing_fills[i];
        msg += format_zone_label(m.zone_name, m.net) + " has no saved fill on layer " + m.layer;
    }
    if (missing_fills.size() > limit) {
        msg += " (+" + std::to_string(missing_fills.size() - limit) + " more)";
    }
    msg += ". Refill the zones in KiCad if this layer must have copper.";
    return msg;
}

std::string ZoneFillCheckReport::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(12);
    const char* status = has_stale_fills() ? "stale" : (has_warnings() ? "warning" : "ok");
    o << "{\"status\":" << json_escape(status)
      << ",\"zones_checked\":" << zones_checked
      << ",\"fills_checked\":" << fills_checked
      << ",\"nets_checked\":[";
    for (std::size_t i = 0; i < nets_checked.size(); ++i) {
        if (i) o << ',';
        o << json_escape(nets_checked[i]);
    }
    o << "],\"warnings\":[";
    const auto warnings = warning_messages();
    for (std::size_t i = 0; i < warnings.size(); ++i) {
        if (i) o << ',';
        o << json_escape(warnings[i]);
    }
    o << "],\"missing_fills\":[";
    for (std::size_t i = 0; i < missing_fills.size(); ++i) {
        if (i) o << ',';
        const auto& m = missing_fills[i];
        o << "{\"zone\":" << json_escape(m.zone_name)
          << ",\"zone_uuid\":" << json_escape(m.zone_uuid)
          << ",\"net\":" << json_escape(m.net)
          << ",\"layer\":" << json_escape(m.layer) << '}';
    }
    o << "],\"stale_fills\":[";
    for (std::size_t i = 0; i < stale_fills.size(); ++i) {
        if (i) o << ',';
        const auto& s = stale_fills[i];
        o << "{\"zone\":" << json_escape(s.zone_name)
          << ",\"zone_uuid\":" << json_escape(s.zone_uuid)
          << ",\"net\":" << json_escape(s.net)
          << ",\"layer\":" << json_escape(s.layer)
          << ",\"other_object\":" << json_escape(s.other_object)
          << ",\"other_kind\":" << json_escape(s.other_kind)
          << ",\"other_net\":" << json_escape(s.other_net)
          << ",\"x_um\":" << s.location_um.x
          << ",\"y_um\":" << s.location_um.y << '}';
    }
    o << "],\"limitation\":" << json_escape(limitation) << '}';
    return o.str();
}

ZoneFillCheckReport check_zone_fills(const KiCadPcb& pcb,
                                     const std::vector<std::string>& nets) {
    ZoneFillCheckReport report;
    std::set<std::string> filter(nets.begin(), nets.end());
    report.nets_checked.assign(filter.begin(), filter.end());

    const auto copper_names_vec = pcb.copper_layer_names();
    std::set<std::string> copper_layers(copper_names_vec.begin(), copper_names_vec.end());
    auto is_copper_layer = [&](const std::string& layer) {
        return copper_layers.contains(layer) || layer.ends_with(".Cu");
    };

    // 1. Identify target zones and build exact polygons for all filled zones.
    struct TargetFill {
        std::size_t zone_index = 0;
        std::string zone_name;
        std::string zone_uuid;
        std::string net;
        std::string layer;
        ExactPoly poly;
    };

    std::vector<TargetFill> targets;
    std::set<std::string> active_layers;

    // Also keep non-target filled zone polygons on active layers so we detect fill-vs-fill overlaps.
    struct StoredFill {
        std::size_t zone_index = 0;
        std::string zone_name;
        std::string net;
        std::string layer;
        ExactPoly poly;
    };
    std::vector<StoredFill> other_fills;

    for (std::size_t zi = 0; zi < pcb.zones.size(); ++zi) {
        const KiCadZone& z = pcb.zones[zi];
        if (z.is_keepout) continue;
        const bool teardrop = zone_is_teardrop(pcb, z);
        const bool selected = filter.empty() || filter.contains(z.net_name);
        if (!selected) continue;

        if (!teardrop) {
            ++report.zones_checked;
            if (z.outline_um.size() >= 3) {
                for (const std::string& layer : z.layers) {
                    if (!is_copper_layer(layer)) continue;
                    const bool has_fill = std::any_of(
                        z.filled_polygons.begin(), z.filled_polygons.end(),
                        [&](const KiCadFilledPolygon& fp) {
                            return fp.layer == layer && fp.pts_um.size() >= 3;
                        });
                    if (!has_fill) {
                        report.missing_fills.push_back(
                            {zone_display_name(z, zi), z.uuid, z.net_name, layer});
                    }
                }
            }
        }

        for (const KiCadFilledPolygon& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3 || !is_copper_layer(fp.layer)) continue;
            ExactPoly ep = ExactPoly::build(fp.pts_um, true);
            if (!ep.valid()) continue;
            const std::string net = fp.net_name.empty() ? z.net_name : fp.net_name;
            active_layers.insert(fp.layer);
            ++report.fills_checked;
            targets.push_back({zi, zone_display_name(z, zi), z.uuid, net, fp.layer, std::move(ep)});
        }
    }

    if (targets.empty()) {
        finalize_report(report);
        return report;
    }

    // Collect filled polygons of non-selected zones on active layers.
    for (std::size_t zi = 0; zi < pcb.zones.size(); ++zi) {
        const KiCadZone& z = pcb.zones[zi];
        if (z.is_keepout) continue;
        if (filter.empty() || filter.contains(z.net_name)) continue;
        for (const KiCadFilledPolygon& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3 || !active_layers.contains(fp.layer)) continue;
            ExactPoly ep = ExactPoly::build(fp.pts_um, false);
            if (!ep.valid()) continue;
            const std::string net = fp.net_name.empty() ? z.net_name : fp.net_name;
            other_fills.push_back({zi, zone_display_name(z, zi), net, fp.layer, std::move(ep)});
        }
    }

    // 2. Collect all copper primitives on active layers.
    std::map<std::string, std::vector<ForeignCopper>> copper_by_layer;
    std::vector<TieGroup> ties;

    for (const KiCadSegment& seg : pcb.segments) {
        if (!active_layers.contains(seg.layer) || !(seg.width_um > 0.0)) continue;
        ForeignCopper fc;
        fc.kind = ForeignCopper::Kind::Track;
        fc.net = seg.net_name;
        fc.label = "track" + format_net_suffix(seg.net_name);
        fc.a = to_exact_pt(seg.start_um);
        fc.b = to_exact_pt(seg.end_um);
        fc.r = std::max<std::int64_t>(0, to_exact(0.5 * seg.width_um));
        fc.box.add(fc.a);
        fc.box.add(fc.b);
        fc.box = fc.box.inflated(fc.r);
        copper_by_layer[seg.layer].push_back(std::move(fc));
    }

    for (const KiCadArc& arc : pcb.arcs) {
        if (!active_layers.contains(arc.layer) || !(arc.width_um > 0.0)) continue;
        ForeignCopper fc;
        fc.kind = ForeignCopper::Kind::Arc;
        fc.net = arc.net_name;
        fc.label = "arc" + format_net_suffix(arc.net_name);
        fc.arc = &arc;
        const std::int64_t r = std::max<std::int64_t>(0, to_exact(0.5 * arc.width_um));
        for (const auto& ch : arc.chords(true)) {
            const std::int64_t rc = std::max<std::int64_t>(r, to_exact(0.5 * ch.width_um)) + 1;
            ExactBox cb;
            cb.add(to_exact_pt(ch.start_um));
            cb.add(to_exact_pt(ch.end_um));
            fc.box.add(cb.inflated(rc));
        }
        copper_by_layer[arc.layer].push_back(std::move(fc));
    }

    const auto pad_geoms = detail::exact_pad_geometry(pcb);
    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const KiCadFootprint& fp = pcb.footprints[fi];
        const KiCadSExpr* fp_node =
            (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size())
                ? &pcb.root.items[fp.top_level_index]
                : nullptr;
        const auto pad_nodes = fp_node ? fp_node->find_all("pad") : std::vector<const KiCadSExpr*>{};
        const std::size_t first_tie = ties.size();
        if (fp_node) read_footprint_ties(*fp_node, static_cast<int>(fi), ties);

        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const KiCadPad& pad = fp.pads[pi];
            if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
            const KiCadSExpr* pn = pi < pad_nodes.size() ? pad_nodes[pi] : nullptr;
            const bool has_padstack = pn && pn->find("padstack") != nullptr;
            const bool removable = pn && node_yes(pn->find("remove_unused_layers"));
            const bool keep_ends = pn && node_yes(pn->find("keep_end_layers"));

            std::vector<std::size_t> pad_ties;
            for (std::size_t t = first_tie; t < ties.size(); ++t) {
                if (!ties[t].pads.contains(pad.pad_number)) continue;
                if (!pad.net_name.empty()) ties[t].nets.insert(pad.net_name);
                pad_ties.push_back(t);
            }

            const auto git = pad_geoms.find(&pad);
            if (git == pad_geoms.end() || git->second.shapes.empty()) continue;
            const std::string ref = pad.footprint_ref.empty() ? fp.reference : pad.footprint_ref;
            const std::string label =
                "pad " + ref + "-" + pad.pad_number + format_net_suffix(pad.net_name);

            for (const std::string& layer : pad.copper_layers) {
                if (!active_layers.contains(layer)) continue;
                const bool use_drill_only =
                    has_padstack ||
                    (removable && !(keep_ends && pcb.is_outer_copper_layer(layer)));
                if (use_drill_only) {
                    if (!(pad.drill_um > 0.0)) continue;
                    ForeignCopper fc;
                    fc.kind = ForeignCopper::Kind::Pad;
                    fc.net = pad.net_name;
                    fc.label = label;
                    fc.ties = pad_ties;
                    const Shape hole = Shape::circle(pad.position_um, 0.5 * pad.drill_um);
                    fc.pad_shapes.push_back(hole);
                    const exact::Point c = to_exact_pt(pad.position_um);
                    const std::int64_t r = std::max<std::int64_t>(0, to_exact(0.5 * pad.drill_um));
                    fc.box = {c.x - r, c.y - r, c.x + r, c.y + r};
                    copper_by_layer[layer].push_back(std::move(fc));
                    continue;
                }
                ForeignCopper fc;
                fc.kind = ForeignCopper::Kind::Pad;
                fc.net = pad.net_name;
                fc.label = label;
                fc.ties = pad_ties;
                fc.pad_shapes = git->second.shapes;
                for (const Shape& sh : fc.pad_shapes) {
                    const Box sb = sh.bbox();
                    fc.box.add(to_exact_pt({sb.x0, sb.y0}));
                    fc.box.add(to_exact_pt({sb.x1, sb.y1}));
                }
                // Pad shapes in exact_pad_geometry come from floating-point rotation; inflate
                // bbox slightly (by 1 um) for filtering only (intersection itself stays exact).
                fc.box = fc.box.inflated(to_exact(1.0));
                copper_by_layer[layer].push_back(std::move(fc));
            }
        }
    }

    for (const KiCadVia& via : pcb.vias) {
        if (!(via.size_um > 0.0) && !(via.drill_um > 0.0)) continue;
        const auto& span = via.span_layers.empty() ? copper_names_vec : via.span_layers;
        const bool has_padstack = !via.padstack_raw.empty();
        for (const std::string& layer : span) {
            if (!active_layers.contains(layer)) continue;
            const bool is_end = !span.empty() && (layer == span.front() || layer == span.back());
            const bool use_drill_only =
                has_padstack || (via.remove_unused_layers && !(via.keep_end_layers && is_end));
            const double diam = use_drill_only ? via.drill_um : via.size_um;
            if (!(diam > 0.0)) continue;
            ForeignCopper fc;
            fc.kind = ForeignCopper::Kind::Via;
            fc.net = via.net_name;
            fc.label = "via" + format_net_suffix(via.net_name);
            fc.a = to_exact_pt(via.position_um);
            fc.r = std::max<std::int64_t>(0, to_exact(0.5 * diam));
            fc.box = {fc.a.x - fc.r, fc.a.y - fc.r, fc.a.x + fc.r, fc.a.y + fc.r};
            copper_by_layer[layer].push_back(std::move(fc));
        }
    }

    // Add filled polygons of all zones (targets + other_fills) so fill-vs-fill overlaps are caught.
    for (const TargetFill& tf : targets) {
        ForeignCopper fc;
        fc.kind = ForeignCopper::Kind::ZoneFill;
        fc.net = tf.net;
        fc.label = format_zone_label(tf.zone_name, tf.net);
        fc.zone_index = static_cast<int>(tf.zone_index);
        fc.zone_poly = &tf.poly;
        fc.box = tf.poly.box;
        copper_by_layer[tf.layer].push_back(std::move(fc));
    }
    for (const StoredFill& sf : other_fills) {
        ForeignCopper fc;
        fc.kind = ForeignCopper::Kind::ZoneFill;
        fc.net = sf.net;
        fc.label = format_zone_label(sf.zone_name, sf.net);
        fc.zone_index = static_cast<int>(sf.zone_index);
        fc.zone_poly = &sf.poly;
        fc.box = sf.poly.box;
        copper_by_layer[sf.layer].push_back(std::move(fc));
    }

    // 3. Compare each target fill against every foreign copper object on its layer.
    QueryScratch scratch;
    for (const TargetFill& tf : targets) {
        const auto it = copper_by_layer.find(tf.layer);
        if (it == copper_by_layer.end()) continue;
        for (const ForeignCopper& fc : it->second) {
            if (!tf.poly.box.overlaps(fc.box)) continue;
            if (!is_other_net(tf.net, static_cast<int>(tf.zone_index), fc, ties)) continue;

            Vec2 hit_um;
            bool hit = false;
            switch (fc.kind) {
                case ForeignCopper::Kind::Track:
                    hit = poly_touches_capsule(tf.poly, fc.a, fc.b, fc.r, scratch, hit_um);
                    break;
                case ForeignCopper::Kind::Arc:
                    hit = poly_touches_arc(tf.poly, *fc.arc, scratch, hit_um);
                    break;
                case ForeignCopper::Kind::Via:
                    hit = poly_touches_circle(tf.poly, fc.a, fc.r, scratch, hit_um);
                    break;
                case ForeignCopper::Kind::Pad:
                    for (const Shape& sh : fc.pad_shapes) {
                        if (poly_touches_shape(tf.poly, sh, scratch, hit_um)) {
                            hit = true;
                            break;
                        }
                    }
                    break;
                case ForeignCopper::Kind::ZoneFill:
                    if (fc.zone_poly != nullptr) {
                        hit = poly_touches_poly(tf.poly, *fc.zone_poly, scratch, hit_um);
                    }
                    break;
            }
            if (hit) {
                report.stale_fills.push_back({
                    tf.zone_name,
                    tf.zone_uuid,
                    tf.net,
                    tf.layer,
                    fc.label,
                    foreign_kind_str(fc.kind),
                    fc.net,
                    hit_um,
                });
            }
        }
    }

    finalize_report(report);
    return report;
}

ZoneFillCheckReport check_zone_fills(const ThermalDcBoard& board,
                                     const std::vector<std::string>& nets) {
    ZoneFillCheckReport report;
    std::set<std::string> filter(nets.begin(), nets.end());
    report.nets_checked.assign(filter.begin(), filter.end());

    auto layer_name = [&](int idx) -> std::string {
        if (idx >= 0 && static_cast<std::size_t>(idx) < board.stackup.layer_names.size()) {
            return board.stackup.layer_names[static_cast<std::size_t>(idx)];
        }
        return "layer_" + std::to_string(idx);
    };

    struct TargetPour {
        std::size_t pour_index = 0;
        std::string name;
        std::string net;
        int layer = 0;
        ExactPour pour;
    };

    std::vector<TargetPour> targets;
    std::set<int> active_layers;
    std::vector<std::pair<std::size_t, ExactPoly>> other_pours;

    for (std::size_t i = 0; i < board.pours.size(); ++i) {
        const CopperPour& p = board.pours[i];
        const bool selected = filter.empty() || filter.contains(p.net);
        if (!selected) continue;
        ExactPoly outer = ExactPoly::build(p.outline_um, true);
        if (!outer.valid()) continue;
        ExactPour ep;
        ep.outer = std::move(outer);
        for (const auto& hole : p.holes_um) {
            ExactPoly hp = ExactPoly::build(hole, false);
            if (hp.valid()) ep.holes.push_back(std::move(hp));
        }
        const std::string name = p.id.empty() ? ("pour_" + std::to_string(i + 1)) : p.id;
        ++report.zones_checked;
        ++report.fills_checked;
        active_layers.insert(p.layer);
        targets.push_back({i, name, p.net, p.layer, std::move(ep)});
    }

    if (targets.empty()) {
        finalize_report(report);
        return report;
    }

    for (std::size_t i = 0; i < board.pours.size(); ++i) {
        const CopperPour& p = board.pours[i];
        if (!active_layers.contains(p.layer)) continue;
        if (filter.empty() || filter.contains(p.net)) continue;
        ExactPoly poly = ExactPoly::build(p.outline_um, false);
        if (poly.valid()) other_pours.emplace_back(i, std::move(poly));
    }

    QueryScratch scratch;
    for (const TargetPour& tp : targets) {
        const std::string lname = layer_name(tp.layer);
        auto record = [&](const std::string& label, const char* kind,
                          const std::string& other_net, Vec2 hit_um) {
            report.stale_fills.push_back(
                {tp.name, {}, tp.net, lname, label, kind, other_net, hit_um});
        };

        for (const CopperTrack& tr : board.tracks) {
            if (tr.layer != tp.layer || !(tr.width_um > 0.0)) continue;
            if (!tp.net.empty() && tr.net == tp.net) continue;
            Vec2 hit_um;
            if (pour_touches_capsule(tp.pour, to_exact_pt(tr.start_um), to_exact_pt(tr.end_um),
                                     std::max<std::int64_t>(0, to_exact(0.5 * tr.width_um)),
                                     scratch, hit_um)) {
                record("track" + format_net_suffix(tr.net), "track", tr.net, hit_um);
            }
        }
        for (const CopperVia& v : board.vias) {
            if (tp.layer < v.top_layer || tp.layer > v.bot_layer) continue;
            const double d = std::max(v.diameter_um, v.drill_um);
            if (!(d > 0.0)) continue;
            if (!tp.net.empty() && v.net == tp.net) continue;
            Vec2 hit_um;
            if (pour_touches_circle(tp.pour, to_exact_pt(v.pos_um),
                                    std::max<std::int64_t>(0, to_exact(0.5 * d)),
                                    scratch, hit_um)) {
                record("via" + format_net_suffix(v.net), "via", v.net, hit_um);
            }
        }
        for (const CopperPad& pad : board.pads) {
            const int lo = pad.top_layer >= 0 ? pad.top_layer : pad.layer;
            const int hi = (pad.top_layer >= 0 && pad.bot_layer >= pad.top_layer) ? pad.bot_layer : pad.layer;
            if (tp.layer < lo || tp.layer > hi) continue;
            if (!tp.net.empty() && pad.net == tp.net) continue;
            Vec2 hit_um;
            if (pour_touches_shape(tp.pour, pad.shape_um, scratch, hit_um)) {
                record("pad " + pad.ref + "-" + pad.pin + format_net_suffix(pad.net),
                       "pad", pad.net, hit_um);
            }
        }
        for (const TargetPour& op : targets) {
            if (op.pour_index == tp.pour_index || op.layer != tp.layer) continue;
            if (!tp.net.empty() && op.net == tp.net) continue;
            Vec2 hit_um;
            if (pour_touches_poly(tp.pour, op.pour.outer, scratch, hit_um)) {
                record(format_zone_label(op.name, op.net), "zone", op.net, hit_um);
            }
        }
        for (const auto& [oi, opoly] : other_pours) {
            const CopperPour& op = board.pours[oi];
            if (op.layer != tp.layer) continue;
            if (!tp.net.empty() && op.net == tp.net) continue;
            Vec2 hit_um;
            if (pour_touches_poly(tp.pour, opoly, scratch, hit_um)) {
                const std::string oname = op.id.empty() ? ("pour_" + std::to_string(oi + 1)) : op.id;
                record(format_zone_label(oname, op.net), "zone", op.net, hit_um);
            }
        }
    }

    finalize_report(report);
    return report;
}

}  // namespace kr
