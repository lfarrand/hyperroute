// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/wide_corridors.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/router.hpp"

namespace kr {
namespace {

constexpr int kWidthLadderLevels = 8;
constexpr double kInfDist = 1e30;

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string json_esc(std::string_view s) {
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

std::string json_num(double v, int prec = 3) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(prec) << v;
    return os.str();
}

std::string pad_id_str(const Pad& pad) {
    return pad.ref + "-" + pad.pin;
}

bool pad_touches_layer_idx(const Pad& pad, int layer_idx) {
    for (const auto& cs : pad.copper) {
        if (cs.layer == -1 || cs.layer == layer_idx) return true;
    }
    return false;
}

bool pad_is_smd(const Pad& pad, int num_layers) {
    if (pad.copper.empty()) return true;
    bool has_all = false;
    int first_layer = -2;
    bool multi_layer = false;
    for (const auto& cs : pad.copper) {
        if (cs.layer < 0) {
            has_all = true;
            break;
        }
        if (first_layer == -2) first_layer = cs.layer;
        else if (cs.layer != first_layer) multi_layer = true;
    }
    if (has_all || multi_layer) return false;
    (void)num_layers;
    return true;
}

Box pad_bbox_on_layer(const Pad& pad, int layer_idx) {
    Box bb;
    for (const auto& cs : pad.copper) {
        if (cs.layer == -1 || cs.layer == layer_idx) {
            bb.add(cs.shape.bbox());
        }
    }
    if (bb.empty()) {
        bb.add(Vec2{pad.pos.x - 150.0, pad.pos.y - 150.0});
        bb.add(Vec2{pad.pos.x + 150.0, pad.pos.y + 150.0});
    }
    return bb;
}

double poly_signed_area(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % poly.size()];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * area2;
}

// Felzenszwalb & Huttenlocher exact 1D squared Euclidean distance transform.
void edt_1d(const std::vector<double>& f, int n, std::vector<double>& out) {
    std::vector<int> v(static_cast<std::size_t>(n), 0);
    std::vector<double> z(static_cast<std::size_t>(n + 1), 0.0);
    int k = 0;
    v[0] = 0;
    z[0] = -std::numeric_limits<double>::infinity();
    z[1] = std::numeric_limits<double>::infinity();
    for (int q = 1; q < n; ++q) {
        double s = 0.0;
        while (true) {
            const int r = v[static_cast<std::size_t>(k)];
            s = ((f[static_cast<std::size_t>(q)] + static_cast<double>(q * q)) -
                 (f[static_cast<std::size_t>(r)] + static_cast<double>(r * r))) /
                static_cast<double>(2 * (q - r));
            if (s <= z[static_cast<std::size_t>(k)] && k > 0) {
                --k;
            } else {
                break;
            }
        }
        ++k;
        v[static_cast<std::size_t>(k)] = q;
        z[static_cast<std::size_t>(k)] = s;
        z[static_cast<std::size_t>(k + 1)] = std::numeric_limits<double>::infinity();
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[static_cast<std::size_t>(k + 1)] < static_cast<double>(q)) ++k;
        const int r = v[static_cast<std::size_t>(k)];
        const double dq = static_cast<double>(q - r);
        out[static_cast<std::size_t>(q)] = dq * dq + f[static_cast<std::size_t>(r)];
    }
}

// Compute exact Euclidean distance (in micrometres) from every cell to the nearest 0-cell
// (treating cells outside [0, nx) x [0, ny) as 0-cells as well).
std::vector<double> compute_edt_um(
    const std::vector<std::uint8_t>& mask,
    int nx,
    int ny,
    double cell_um) {
    const int px = nx + 2;
    const int py = ny + 2;
    std::vector<double> tmp(static_cast<std::size_t>(px * py), 0.0);
    std::vector<double> row_in(static_cast<std::size_t>(px), 0.0);
    std::vector<double> row_out(static_cast<std::size_t>(px), 0.0);

    for (int y = 0; y < py; ++y) {
        for (int x = 0; x < px; ++x) {
            const bool inside = (x >= 1 && x <= nx && y >= 1 && y <= ny);
            const bool on = inside && mask[static_cast<std::size_t>((y - 1) * nx + (x - 1))] != 0;
            row_in[static_cast<std::size_t>(x)] = on ? kInfDist : 0.0;
        }
        edt_1d(row_in, px, row_out);
        for (int x = 0; x < px; ++x) {
            tmp[static_cast<std::size_t>(y * px + x)] = row_out[static_cast<std::size_t>(x)];
        }
    }

    std::vector<double> col_in(static_cast<std::size_t>(py), 0.0);
    std::vector<double> col_out(static_cast<std::size_t>(py), 0.0);
    std::vector<double> result(static_cast<std::size_t>(nx * ny), 0.0);
    for (int x = 1; x <= nx; ++x) {
        for (int y = 0; y < py; ++y) {
            col_in[static_cast<std::size_t>(y)] = tmp[static_cast<std::size_t>(y * px + x)];
        }
        edt_1d(col_in, py, col_out);
        for (int y = 1; y <= ny; ++y) {
            const double d2 = col_out[static_cast<std::size_t>(y)];
            result[static_cast<std::size_t>((y - 1) * nx + (x - 1))] =
                (d2 > 0.0 && d2 < kInfDist * 0.5) ? std::sqrt(d2) * cell_um : 0.0;
        }
    }
    return result;
}

std::vector<Vec2> extract_outer_loop_from_component(
    const std::vector<std::uint8_t>& comp_mask,
    int nx,
    int ny,
    double x0,
    double y0,
    double cell_um) {
    struct GridPt {
        int x = 0;
        int y = 0;
        bool operator<(const GridPt& o) const {
            return x != o.x ? x < o.x : y < o.y;
        }
        bool operator==(const GridPt& o) const = default;
    };

    // Resolve diagonal pinch vertices so boundary trace never self-intersects.
    std::vector<std::uint8_t> clean = comp_mask;
    for (int pass = 0; pass < 4; ++pass) {
        bool changed = false;
        for (int gy = 0; gy + 1 < ny; ++gy) {
            for (int gx = 0; gx + 1 < nx; ++gx) {
                const std::size_t i00 = static_cast<std::size_t>(gy * nx + gx);
                const std::size_t i10 = static_cast<std::size_t>(gy * nx + gx + 1);
                const std::size_t i01 = static_cast<std::size_t>((gy + 1) * nx + gx);
                const std::size_t i11 = static_cast<std::size_t>((gy + 1) * nx + gx + 1);
                if (clean[i00] && clean[i11] && !clean[i10] && !clean[i01]) {
                    clean[i10] = 1;
                    changed = true;
                } else if (clean[i10] && clean[i01] && !clean[i00] && !clean[i11]) {
                    clean[i00] = 1;
                    changed = true;
                }
            }
        }
        if (!changed) break;
    }

    auto cat = [&](int gx, int gy) -> bool {
        if (gx < 0 || gy < 0 || gx >= nx || gy >= ny) return false;
        return clean[static_cast<std::size_t>(gy * nx + gx)] != 0;
    };

    std::map<GridPt, std::vector<GridPt>> edges;
    for (int gy = 0; gy < ny; ++gy) {
        for (int gx = 0; gx < nx; ++gx) {
            if (!cat(gx, gy)) continue;
            if (!cat(gx, gy - 1)) edges[{gx, gy}].push_back({gx + 1, gy});
            if (!cat(gx + 1, gy)) edges[{gx + 1, gy}].push_back({gx + 1, gy + 1});
            if (!cat(gx, gy + 1)) edges[{gx + 1, gy + 1}].push_back({gx, gy + 1});
            if (!cat(gx - 1, gy)) edges[{gx, gy + 1}].push_back({gx, gy});
        }
    }
    if (edges.empty()) return {};

    std::vector<Vec2> best_poly;
    double best_area = 0.0;
    while (!edges.empty()) {
        const GridPt start = edges.begin()->first;
        GridPt cur = start;
        std::vector<GridPt> loop;
        while (true) {
            auto it = edges.find(cur);
            if (it == edges.end() || it->second.empty()) break;
            const GridPt nxt = it->second.back();
            it->second.pop_back();
            if (it->second.empty()) edges.erase(it);
            loop.push_back(cur);
            cur = nxt;
            if (cur == start) break;
        }
        if (loop.size() < 4) continue;
        std::vector<Vec2> poly;
        poly.reserve(loop.size());
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const GridPt& prev = loop[(i + loop.size() - 1) % loop.size()];
            const GridPt& p = loop[i];
            const GridPt& nxt = loop[(i + 1) % loop.size()];
            const int dx1 = p.x - prev.x;
            const int dy1 = p.y - prev.y;
            const int dx2 = nxt.x - p.x;
            const int dy2 = nxt.y - p.y;
            if (dx1 * dy2 - dy1 * dx2 != 0) {
                poly.push_back({x0 + static_cast<double>(p.x) * cell_um,
                                y0 + static_cast<double>(p.y) * cell_um});
            }
        }
        const double area = poly_signed_area(poly);
        if (area > best_area) {
            best_area = area;
            best_poly = std::move(poly);
        }
    }
    return best_poly;
}

bool segments_properly_intersect(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    auto orient = [](Vec2 p, Vec2 q, Vec2 r) -> double {
        return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    };
    const double o1 = orient(a, b, c);
    const double o2 = orient(a, b, d);
    const double o3 = orient(c, d, a);
    const double o4 = orient(c, d, b);
    if (((o1 > 1e-6 && o2 < -1e-6) || (o1 < -1e-6 && o2 > 1e-6)) &&
        ((o3 > 1e-6 && o4 < -1e-6) || (o3 < -1e-6 && o4 > 1e-6))) {
        return true;
    }
    return false;
}

bool polygon_is_simple(const std::vector<Vec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3) return false;
    if (poly_signed_area(poly) <= 1.0) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[(i + 1) % n];
        for (std::size_t j = i + 2; j < n; ++j) {
            if (i == 0 && j + 1 == n) continue;
            if (segments_properly_intersect(a, b, poly[j], poly[(j + 1) % n])) {
                return false;
            }
        }
    }
    return true;
}

struct ObsItem {
    Shape shape;
    Box inflated_bb;
};

std::vector<Vec2> simplify_polygon_checked(
    const std::vector<Vec2>& poly,
    double tol_um,
    const Board& board,
    double edge_inset_um,
    const std::vector<ObsItem>& obstacles,
    double clr_guard_um,
    const std::vector<Vec2>& must_contain_pts) {
    if (poly.size() <= 4) return poly;

    // Deterministic Douglas-Peucker simplification on the closed ring starting from the
    // canonical lexicographically smallest vertex.
    std::size_t start_idx = 0;
    for (std::size_t i = 1; i < poly.size(); ++i) {
        if (poly[i].x < poly[start_idx].x - 1e-6 ||
            (std::abs(poly[i].x - poly[start_idx].x) <= 1e-6 && poly[i].y < poly[start_idx].y)) {
            start_idx = i;
        }
    }
    std::vector<Vec2> ring;
    ring.reserve(poly.size() + 1);
    for (std::size_t i = 0; i < poly.size(); ++i) {
        ring.push_back(poly[(start_idx + i) % poly.size()]);
    }
    ring.push_back(ring.front());

    auto chord_clear = [&](Vec2 a, Vec2 b) -> bool {
        const Vec2 mid{0.5 * (a.x + b.x), 0.5 * (a.y + b.y)};
        if (!board.inside_outline(mid) || board.dist_to_outline(mid) < edge_inset_um) return false;
        Box seg_bb;
        seg_bb.add(a);
        seg_bb.add(b);
        const Shape seg = Shape::capsule(a, b, 0.0);
        for (const ObsItem& obs : obstacles) {
            if (seg_bb.x1 < obs.inflated_bb.x0 || obs.inflated_bb.x1 < seg_bb.x0 ||
                seg_bb.y1 < obs.inflated_bb.y0 || obs.inflated_bb.y1 < seg_bb.y0) {
                continue;
            }
            if (dist_shape_shape(seg, obs.shape) < clr_guard_um) {
                return false;
            }
        }
        return true;
    };

    std::vector<std::uint8_t> keep(ring.size(), 0);
    keep.front() = 1;
    keep.back() = 1;
    // Also pin the farthest vertex from start_idx so a closed loop never collapses to 2 points.
    std::size_t opp_idx = ring.size() / 2;
    double best_d2 = -1.0;
    for (std::size_t i = 1; i + 1 < ring.size(); ++i) {
        const double dx = ring[i].x - ring.front().x;
        const double dy = ring[i].y - ring.front().y;
        const double d2 = dx * dx + dy * dy;
        if (d2 > best_d2) {
            best_d2 = d2;
            opp_idx = i;
        }
    }
    keep[opp_idx] = 1;

    std::vector<std::pair<std::size_t, std::size_t>> stack;
    stack.emplace_back(0, opp_idx);
    stack.emplace_back(opp_idx, ring.size() - 1);
    while (!stack.empty()) {
        const auto [lo, hi] = stack.back();
        stack.pop_back();
        if (hi <= lo + 1) continue;
        double max_d = -1.0;
        std::size_t max_i = lo;
        for (std::size_t i = lo + 1; i < hi; ++i) {
            const double d = dist_point_segment(ring[i], ring[lo], ring[hi]);
            if (d > max_d + 1e-6) {
                max_d = d;
                max_i = i;
            }
        }
        if (max_d > tol_um || !chord_clear(ring[lo], ring[hi])) {
            keep[max_i] = 1;
            stack.emplace_back(lo, max_i);
            stack.emplace_back(max_i, hi);
        }
    }

    std::vector<Vec2> simplified;
    simplified.reserve(poly.size());
    for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
        if (keep[i]) simplified.push_back(ring[i]);
    }
    if (simplified.size() < 3 || !polygon_is_simple(simplified)) return poly;
    for (const Vec2& pt : must_contain_pts) {
        if (point_in_polygon(pt, poly) && !point_in_polygon(pt, simplified)) {
            return poly;
        }
    }
    return simplified;
}

struct PlacedCorridorPoly {
    int net = -1;
    int layer = -1;
    std::vector<Vec2> outline_dsn;
    Shape shape;
    Box bbox;
};

struct CorridorVia {
    int net = -1;
    Vec2 pos{};
    double diameter_um = 750.0;
    double drill_um = 350.0;
};

bool point_inside_poly_inset(Vec2 pt, const std::vector<Vec2>& poly, double inset_um) {
    if (poly.size() < 3) return false;
    if (!point_in_polygon(pt, poly)) return false;
    return dist_point_polyline_closed(pt, poly) >= inset_um - 1e-6;
}

// Compute bottleneck neck width (um) between connected target pad clusters across the
// synthesized 1-side or 2-side copper strip mask (using exact EDT inside the strip).
double measure_strip_bottleneck_um(
    const std::array<std::vector<std::uint8_t>, 2>& strip_mask,
    const std::array<std::vector<std::uint8_t>, 2>& pad_footprint_mask,
    const std::vector<std::pair<int, int>>& pad_seeds,  // (side, cell_idx)
    int nx,
    int ny,
    double cell_um,
    int num_sides,
    const std::vector<std::pair<int, int>>& transition_cells,  // (gx, gy) where F.Cu & B.Cu overlap
    double target_width_um) {
    if (pad_seeds.size() < 2) return target_width_um;
    const std::size_t ncells = static_cast<std::size_t>(nx * ny);
    std::array<std::vector<double>, 2> width_um;
    for (int s = 0; s < num_sides; ++s) {
        const std::vector<double> edt = compute_edt_um(strip_mask[static_cast<std::size_t>(s)], nx, ny, cell_um);
        width_um[static_cast<std::size_t>(s)].assign(ncells, 0.0);
        for (std::size_t idx = 0; idx < ncells; ++idx) {
            if (!strip_mask[static_cast<std::size_t>(s)][idx]) continue;
            // Inside a target pad's own footprint, the pad copper itself carries the load so do not
            // report narrow pad geometry as a corridor neck constriction.
            if (pad_footprint_mask[static_cast<std::size_t>(s)][idx]) {
                width_um[static_cast<std::size_t>(s)][idx] = target_width_um;
            } else {
                const double w = 2.0 * std::max(0.0, edt[idx] - 0.5 * cell_um) + cell_um;
                width_um[static_cast<std::size_t>(s)][idx] = std::min(target_width_um, w);
            }
        }
    }

    std::vector<std::uint8_t> can_cross(ncells, 0);
    if (num_sides == 2) {
        for (const auto& [gx, gy] : transition_cells) {
            if (gx >= 0 && gx < nx && gy >= 0 && gy < ny) {
                const std::size_t idx = static_cast<std::size_t>(gy * nx + gx);
                if (strip_mask[0][idx] && strip_mask[1][idx]) can_cross[idx] = 1;
            }
        }
        // Any cell where both F.Cu and B.Cu strip masks overlap can conduct through the overlap stitch.
        for (std::size_t idx = 0; idx < ncells; ++idx) {
            if (strip_mask[0][idx] && strip_mask[1][idx]) can_cross[idx] = 1;
        }
    }

    // Widest-path Dijkstra from seed 0 to all other seeds across the synthesized strip.
    const std::size_t total_nodes = static_cast<std::size_t>(num_sides) * ncells;
    std::vector<double> best_w(total_nodes, 0.0);
    struct QItem {
        std::int64_t qwidth;
        int node;
        bool operator<(const QItem& o) const {
            if (qwidth != o.qwidth) return qwidth < o.qwidth;  // max-heap on qwidth
            return node > o.node;                              // deterministic lower node index first
        }
    };
    std::priority_queue<QItem> pq;
    const int s0 = pad_seeds[0].first;
    const int c0 = pad_seeds[0].second;
    const int n0 = s0 * static_cast<int>(ncells) + c0;
    best_w[static_cast<std::size_t>(n0)] = width_um[static_cast<std::size_t>(s0)][static_cast<std::size_t>(c0)];
    pq.push({static_cast<std::int64_t>(std::llround(best_w[static_cast<std::size_t>(n0)] * 100.0)), n0});

    static constexpr std::array<std::pair<int, int>, 4> kDirs4 = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    while (!pq.empty()) {
        const QItem top = pq.top();
        pq.pop();
        const double cur_w = best_w[static_cast<std::size_t>(top.node)];
        if (top.qwidth < static_cast<std::int64_t>(std::llround(cur_w * 100.0)) - 1) continue;
        const int s = top.node / static_cast<int>(ncells);
        const int idx = top.node % static_cast<int>(ncells);
        const int gx = idx % nx;
        const int gy = idx / nx;

        for (const auto& [dx, dy] : kDirs4) {
            const int ngx = gx + dx;
            const int ngy = gy + dy;
            if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
            const int nidx = ngy * nx + ngx;
            if (!strip_mask[static_cast<std::size_t>(s)][static_cast<std::size_t>(nidx)]) continue;
            const double nw = std::min(cur_w, width_um[static_cast<std::size_t>(s)][static_cast<std::size_t>(nidx)]);
            const int nnode = s * static_cast<int>(ncells) + nidx;
            if (nw > best_w[static_cast<std::size_t>(nnode)] + 1e-6) {
                best_w[static_cast<std::size_t>(nnode)] = nw;
                pq.push({static_cast<std::int64_t>(std::llround(nw * 100.0)), nnode});
            }
        }
        if (num_sides == 2 && can_cross[static_cast<std::size_t>(idx)]) {
            const int os = 1 - s;
            if (strip_mask[static_cast<std::size_t>(os)][static_cast<std::size_t>(idx)]) {
                const double nw = std::min(cur_w, width_um[static_cast<std::size_t>(os)][static_cast<std::size_t>(idx)]);
                const int nnode = os * static_cast<int>(ncells) + idx;
                if (nw > best_w[static_cast<std::size_t>(nnode)] + 1e-6) {
                    best_w[static_cast<std::size_t>(nnode)] = nw;
                    pq.push({static_cast<std::int64_t>(std::llround(nw * 100.0)), nnode});
                }
            }
        }
    }

    double min_achieved = target_width_um;
    for (std::size_t k = 1; k < pad_seeds.size(); ++k) {
        const int node = pad_seeds[k].first * static_cast<int>(ncells) + pad_seeds[k].second;
        min_achieved = std::min(min_achieved, best_w[static_cast<std::size_t>(node)]);
    }
    return min_achieved;
}

// Diagnostic probe: find the widest legal bottleneck width (um) across `free_mask` when the
// rule failed to find a path at `required_min_width_um`. Returns 0 if completely disconnected.
double probe_widest_free_neck_um(
    const std::array<std::vector<std::uint8_t>, 2>& free_mask,
    const std::array<std::vector<double>, 2>& edt_um,
    const std::array<std::vector<std::uint8_t>, 2>& pad_fp_mask,
    const std::vector<std::uint8_t>& transition_ok,
    const std::vector<std::pair<int, int>>& pad_seeds,
    int nx,
    int ny,
    double cell_um,
    int num_sides,
    double target_width_um) {
    if (pad_seeds.size() < 2) return 0.0;
    const std::size_t ncells = static_cast<std::size_t>(nx * ny);
    const std::size_t total_nodes = static_cast<std::size_t>(num_sides) * ncells;
    std::vector<double> best_w(total_nodes, 0.0);

    auto cell_cap_um = [&](int s, int idx) -> double {
        const std::size_t u = static_cast<std::size_t>(idx);
        if (!free_mask[static_cast<std::size_t>(s)][u]) return 0.0;
        if (pad_fp_mask[static_cast<std::size_t>(s)][u]) return target_width_um;
        return std::min(target_width_um,
                        2.0 * std::max(0.0, edt_um[static_cast<std::size_t>(s)][u] - 0.5 * cell_um) + cell_um);
    };

    struct QItem {
        std::int64_t qw;
        int node;
        bool operator<(const QItem& o) const {
            if (qw != o.qw) return qw < o.qw;
            return node > o.node;
        }
    };
    std::priority_queue<QItem> pq;
    const int n0 = pad_seeds[0].first * static_cast<int>(ncells) + pad_seeds[0].second;
    best_w[static_cast<std::size_t>(n0)] = cell_cap_um(pad_seeds[0].first, pad_seeds[0].second);
    if (best_w[static_cast<std::size_t>(n0)] <= 0.0) return 0.0;
    pq.push({static_cast<std::int64_t>(std::llround(best_w[static_cast<std::size_t>(n0)] * 100.0)), n0});

    static constexpr std::array<std::pair<int, int>, 4> kDirs4 = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    while (!pq.empty()) {
        const QItem top = pq.top();
        pq.pop();
        const double cur_w = best_w[static_cast<std::size_t>(top.node)];
        if (top.qw < static_cast<std::int64_t>(std::llround(cur_w * 100.0)) - 1) continue;
        const int s = top.node / static_cast<int>(ncells);
        const int idx = top.node % static_cast<int>(ncells);
        const int gx = idx % nx;
        const int gy = idx / nx;

        for (const auto& [dx, dy] : kDirs4) {
            const int ngx = gx + dx;
            const int ngy = gy + dy;
            if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
            const int nidx = ngy * nx + ngx;
            const double cap = cell_cap_um(s, nidx);
            if (cap <= 0.0) continue;
            const double nw = std::min(cur_w, cap);
            const int nnode = s * static_cast<int>(ncells) + nidx;
            if (nw > best_w[static_cast<std::size_t>(nnode)] + 1e-6) {
                best_w[static_cast<std::size_t>(nnode)] = nw;
                pq.push({static_cast<std::int64_t>(std::llround(nw * 100.0)), nnode});
            }
        }
        if (num_sides == 2 && transition_ok[static_cast<std::size_t>(idx)]) {
            const int os = 1 - s;
            const double cap = cell_cap_um(os, idx);
            if (cap > 0.0) {
                const double nw = std::min(cur_w, cap);
                const int nnode = os * static_cast<int>(ncells) + idx;
                if (nw > best_w[static_cast<std::size_t>(nnode)] + 1e-6) {
                    best_w[static_cast<std::size_t>(nnode)] = nw;
                    pq.push({static_cast<std::int64_t>(std::llround(nw * 100.0)), nnode});
                }
            }
        }
    }

    double min_neck = target_width_um;
    for (std::size_t k = 1; k < pad_seeds.size(); ++k) {
        const int node = pad_seeds[k].first * static_cast<int>(ncells) + pad_seeds[k].second;
        min_neck = std::min(min_neck, best_w[static_cast<std::size_t>(node)]);
    }
    return min_neck;
}

struct SingleRuleRunOutput {
    WideCorridorRuleReport report;
    std::vector<PlannedPlaneZone> zones;
    std::optional<PowerStageTransferCluster> cluster;
    std::vector<PlacedCorridorPoly> placed_polys;
    std::vector<CorridorVia> placed_vias;
};

SingleRuleRunOutput synthesize_one_rule(
    const Board& board,
    const RouterOptions& opt,
    const KiCadStackup& stackup,
    const WideCorridorRuleSpec& rule,
    std::size_t rule_ordinal,
    const std::vector<PlacedCorridorPoly>& prior_polys,
    const std::vector<CorridorVia>& prior_vias) {
    SingleRuleRunOutput out;
    WideCorridorRuleReport& rep = out.report;
    rep.id = rule.id.empty() ? ("wide_" + std::to_string(rule_ordinal) + "_" + rule.net) : rule.id;
    rep.net = rule.net;
    rep.side = rule.side;
    rep.via_in_pad = rule.via_in_pad;
    rep.target_current_a = rule.target_current_a;
    rep.temp_rise_c = rule.temp_rise_c > 0.0 ? rule.temp_rise_c : opt.temp_rise_c;
    rep.via_diameter_um = rule.stitch_via_diameter_mm * 1000.0;
    rep.via_drill_um = rule.stitch_via_drill_mm * 1000.0;

    auto fail_rule = [&](WideCorridorRefusalCode code, std::string reason) -> SingleRuleRunOutput {
        rep.passed = false;
        rep.refusal_code = code;
        rep.refusal_reason = std::move(reason);
        return out;
    };

    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2 || board.boundaries.empty()) {
        return fail_rule(WideCorridorRefusalCode::InvalidLayers,
                         "board requires at least 2 copper layers and a valid outline");
    }

    const int net_idx = board.net_index(rule.net);
    if (net_idx < 0) {
        return fail_rule(WideCorridorRefusalCode::NetNotFound,
                         "net '" + rule.net + "' not found on board");
    }
    rep.net_index = net_idx;

    const int front_li = 0;
    const int back_li = nl - 1;
    std::array<int, 2> side_layer = {front_li, back_li};
    int num_sides = 1;
    if (rule.side == WideCorridorSide::Front) {
        side_layer[0] = front_li;
        num_sides = 1;
    } else if (rule.side == WideCorridorSide::Back) {
        side_layer[0] = back_li;
        num_sides = 1;
    } else {
        side_layer[0] = front_li;
        side_layer[1] = back_li;
        num_sides = 2;
    }

    // Collect target pads deterministically.
    std::vector<int> target_pads;
    if (!rule.pads.empty()) {
        for (const std::string& pid : rule.pads) {
            const int pi = match_pad_on_net(board, net_idx, pid);
            if (pi >= 0 && board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) {
                target_pads.push_back(pi);
            }
        }
    } else {
        std::set<std::string> part_filter(rule.parts.begin(), rule.parts.end());
        for (int pi : board.nets[static_cast<std::size_t>(net_idx)].pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            if (board.pad_place(pad) != PadPlace::OnBoard) continue;
            if (!part_filter.empty() && !part_filter.count(pad.ref)) continue;
            bool touches_allowed = false;
            for (int s = 0; s < num_sides; ++s) {
                if (pad_touches_layer_idx(pad, side_layer[static_cast<std::size_t>(s)])) {
                    touches_allowed = true;
                    break;
                }
            }
            if (touches_allowed) target_pads.push_back(pi);
        }
    }
    std::sort(target_pads.begin(), target_pads.end(), [&](int a, int b) {
        const Pad& pa = board.pads[static_cast<std::size_t>(a)];
        const Pad& pb = board.pads[static_cast<std::size_t>(b)];
        const std::string ida = pad_id_str(pa);
        const std::string idb = pad_id_str(pb);
        if (ida != idb) return ida < idb;
        const auto ax = static_cast<std::int64_t>(std::llround(pa.pos.x * 10.0));
        const auto bx = static_cast<std::int64_t>(std::llround(pb.pos.x * 10.0));
        if (ax != bx) return ax < bx;
        const auto ay = static_cast<std::int64_t>(std::llround(pa.pos.y * 10.0));
        const auto by = static_cast<std::int64_t>(std::llround(pb.pos.y * 10.0));
        return ay < by;
    });
    target_pads.erase(std::unique(target_pads.begin(), target_pads.end()), target_pads.end());
    if (target_pads.size() < 2) {
        return fail_rule(WideCorridorRefusalCode::TooFewPads,
                         "wide corridor '" + rep.id + "' on net '" + rule.net +
                             "' matched fewer than 2 on-board pads on allowed side(s)");
    }

    // Resolve copper thickness and mandatory IPC-2152 electrical floors.
    CurrentSizingConfig cfg;
    cfg.use_current_planes(opt.current_planes);
    cfg.delta_t_c = rep.temp_rise_c;
    cfg.ambient_temp_c = rule.ambient_temp_c;

    double worst_ipc_width_um = 0.0;
    double governing_thick_um = kDefaultOuterThicknessUm;
    std::string governing_thick_src = "default";
    for (int s = 0; s < num_sides; ++s) {
        const int li = side_layer[static_cast<std::size_t>(s)];
        const std::string& lname = board.layers[static_cast<std::size_t>(li)].name;
        const LayerCopperThickness lt = resolve_layer_copper_thickness_um(stackup, lname, /*is_outer=*/true);
        const double thick = lt.finished_thickness_um > 0.0 ? lt.finished_thickness_um : kDefaultOuterThicknessUm;
        if (s == 0 || thick < governing_thick_um) {
            governing_thick_um = thick;
            governing_thick_src = (lt.source == ThicknessSource::Stackup) ? "stackup" : "default";
        }
        if (rule.target_current_a > 0.0) {
            const TraceSizingResult tsr =
                required_width_for_layer_um(rule.target_current_a, stackup, lname, /*is_outer=*/true, cfg);
            if (!tsr.resolved) {
                return fail_rule(WideCorridorRefusalCode::IpcUnresolved,
                                 "IPC-2152 width unresolved for " + std::to_string(rule.target_current_a) +
                                     " A on " + lname + ": " + tsr.unresolved_reason);
            }
            const WidthFloorResult wf =
                apply_width_floors_and_ses_ceil(0.0, 0.0, tsr.width_um, board.units_per_um());
            if (!wf.resolved) {
                return fail_rule(WideCorridorRefusalCode::IpcUnresolved,
                                 "width floor rounding failed: " + wf.unresolved_reason);
            }
            if (wf.encoded_um > worst_ipc_width_um) {
                worst_ipc_width_um = wf.encoded_um;
                governing_thick_um = thick;
                governing_thick_src = (lt.source == ThicknessSource::Stackup) ? "stackup" : "default";
            }
        }
    }
    rep.copper_thickness_um = governing_thick_um;
    rep.thickness_source = governing_thick_src;
    rep.ipc_required_width_um = worst_ipc_width_um;

    // Resolve IPC-2152 transfer-via barrel ampacity for dual-side mode.
    int ipc_required_vias = 0;
    if (num_sides == 2) {
        const ViaBarrelSpec barrel = make_via_barrel_spec(
            stackup,
            board.layers[static_cast<std::size_t>(front_li)].name,
            board.layers[static_cast<std::size_t>(back_li)].name,
            rep.via_drill_um,
            rule.via_plating_um);
        const ViaBarrelAmpacityResult single = via_barrel_ampacity_a(barrel, cfg);
        if (single.resolved) {
            rep.ipc_per_via_ampacity_a = single.ampacity_a;
        }
        if (rule.target_current_a > 0.0) {
            const ViaCountResult vcr =
                required_via_count(rule.target_current_a, barrel, cfg, rule.parallel_sharing_factor);
            if (!vcr.resolved) {
                return fail_rule(WideCorridorRefusalCode::IpcUnresolved,
                                 "IPC-2152 transfer via count unresolved: " + vcr.unresolved_reason);
            }
            ipc_required_vias = vcr.required_vias;
        }
    }

    const double net_clr = board.nets[static_cast<std::size_t>(net_idx)].clearance > 0.0
                               ? board.nets[static_cast<std::size_t>(net_idx)].clearance
                               : board.default_clearance;
    const double base_clr_um = std::max({
        rule.clearance_mm > 0.0 ? rule.clearance_mm * 1000.0 : 0.0,
        net_clr,
        board.default_clearance,
        opt.min_clearance_um,
        150.0
    });
    const double margin_um = std::max(opt.clearance_margin_um, 10.0);
    const double edge_inset_um = std::max(opt.edge_clearance_um, 250.0) + margin_um;

    const double board_min_w_um = std::max(150.0, board.nets[static_cast<std::size_t>(net_idx)].min_width);
    const double explicit_min_w_um = rule.min_width_mm > 0.0 ? rule.min_width_mm * 1000.0 : 0.0;
    const double required_min_w_um = std::max({explicit_min_w_um, worst_ipc_width_um, board_min_w_um});
    const double target_w_um = std::max(rule.target_width_mm * 1000.0, required_min_w_um);

    rep.target_width_um = target_w_um;
    rep.required_min_width_um = required_min_w_um;

    // Build deterministic grid over board outline bounding box.
    const Box board_bb = board.outline_bbox();
    if (board_bb.empty()) {
        return fail_rule(WideCorridorRefusalCode::InvalidLayers, "empty board outline");
    }
    const double span_x = board_bb.x1 - board_bb.x0;
    const double span_y = board_bb.y1 - board_bb.y0;
    if (!(span_x > 100.0) || !(span_y > 100.0)) {
        return fail_rule(WideCorridorRefusalCode::InvalidLayers, "degenerate board outline");
    }

    double cell_um = 100.0;
    if ((span_x / cell_um) * (span_y / cell_um) > 40000.0) {
        cell_um = std::ceil(std::sqrt((span_x * span_y) / 40000.0) / 10.0) * 10.0;
    }
    const int nx = std::max(2, static_cast<int>(std::ceil(span_x / cell_um)));
    const int ny = std::max(2, static_cast<int>(std::ceil(span_y / cell_um)));
    const std::size_t ncells = static_cast<std::size_t>(nx * ny);

    // Collect foreign obstacles per active side.
    const double clr_guard = base_clr_um + margin_um + 0.5 * cell_um;
    const double hole_clr_guard = opt.hole_clearance_um + margin_um + 0.5 * cell_um;
    std::array<std::vector<ObsItem>, 2> side_obs;
    std::array<std::vector<ObsItem>, 2> side_holes;

    auto add_obs_on_side = [&](int s, const Shape& sh, double guard) {
        side_obs[static_cast<std::size_t>(s)].push_back({sh, sh.bbox().inflated(guard)});
    };

    for (int s = 0; s < num_sides; ++s) {
        const int li = side_layer[static_cast<std::size_t>(s)];
        for (const Pad& pad : board.pads) {
            if (pad.net == net_idx) continue;
            for (const auto& cs : pad.copper) {
                if (cs.layer != -1 && cs.layer != li) continue;
                add_obs_on_side(s, cs.shape, clr_guard);
            }
        }
        for (const FixedWire& fw : board.fixed_wires) {
            if (fw.net == net_idx || fw.layer != li) continue;
            const double hw = 0.5 * fw.width;
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                add_obs_on_side(s, Shape::capsule(fw.pts[k], fw.pts[k + 1], hw), clr_guard);
            }
        }
        for (const FixedVia& fv : board.fixed_vias) {
            if (fv.net == net_idx) continue;
            if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
            const ViaPadstack& vps = board.vias[static_cast<std::size_t>(fv.padstack)];
            if (vps.top >= 0 && vps.bot >= 0 && (li < vps.top || li > vps.bot)) continue;
            add_obs_on_side(s, Shape::circle(fv.pos, 0.5 * vps.diameter), clr_guard);
        }
        for (const Keepout& ko : board.keepouts) {
            if (ko.kind == Keepout::Kind::Mask || ko.kind == Keepout::Kind::Via) continue;
            if (ko.allowed_net == net_idx) continue;
            if (ko.layer != -1 && ko.layer != li) continue;
            add_obs_on_side(s, ko.shape, margin_um + 0.5 * cell_um);
        }
        if (opt.obstacle_zones) {
            for (const Plane& pl : board.planes) {
                if (pl.net == net_idx || pl.layer != li || pl.outline.size() < 3) continue;
                add_obs_on_side(s, Shape::polygon(pl.outline), clr_guard);
            }
        }
        for (const PlacedCorridorPoly& pp : prior_polys) {
            if (pp.net == net_idx || pp.layer != li) continue;
            add_obs_on_side(s, pp.shape, clr_guard);
        }
        for (const CorridorVia& pv : prior_vias) {
            if (pv.net == net_idx) continue;
            add_obs_on_side(s, Shape::circle(pv.pos, 0.5 * pv.diameter_um), clr_guard);
        }
        for (const auto& pc : board.pad_clearances) {
            if (pc.net == net_idx) continue;
            for (const Shape& h : pc.holes) {
                side_holes[static_cast<std::size_t>(s)].push_back({h, h.bbox().inflated(hole_clr_guard)});
            }
        }
    }

    // Build free masks and exact distance transforms per active side.
    std::array<std::vector<std::uint8_t>, 2> free_mask;
    std::array<std::vector<double>, 2> edt_um;
    for (int s = 0; s < num_sides; ++s) {
        free_mask[static_cast<std::size_t>(s)].assign(ncells, 0);
        for (int gy = 0; gy < ny; ++gy) {
            const double cy = board_bb.y0 + (static_cast<double>(gy) + 0.5) * cell_um;
            for (int gx = 0; gx < nx; ++gx) {
                const double cx = board_bb.x0 + (static_cast<double>(gx) + 0.5) * cell_um;
                const Vec2 pt{cx, cy};
                if (!board.inside_outline(pt)) continue;
                if (board.dist_to_outline(pt) < edge_inset_um + 0.5 * cell_um) continue;
                bool blocked = false;
                for (const ObsItem& obs : side_obs[static_cast<std::size_t>(s)]) {
                    if (cx < obs.inflated_bb.x0 || cx > obs.inflated_bb.x1 ||
                        cy < obs.inflated_bb.y0 || cy > obs.inflated_bb.y1) {
                        continue;
                    }
                    if (dist_point_shape(pt, obs.shape) < clr_guard) {
                        blocked = true;
                        break;
                    }
                }
                if (!blocked) {
                    for (const ObsItem& h : side_holes[static_cast<std::size_t>(s)]) {
                        if (cx < h.inflated_bb.x0 || cx > h.inflated_bb.x1 ||
                            cy < h.inflated_bb.y0 || cy > h.inflated_bb.y1) {
                            continue;
                        }
                        if (dist_point_shape(pt, h.shape) < hole_clr_guard) {
                            blocked = true;
                            break;
                        }
                    }
                }
                if (!blocked) {
                    free_mask[static_cast<std::size_t>(s)][static_cast<std::size_t>(gy * nx + gx)] = 1;
                }
            }
        }
        edt_um[static_cast<std::size_t>(s)] =
            compute_edt_um(free_mask[static_cast<std::size_t>(s)], nx, ny, cell_um);
    }

    // Build transition legality mask for dual-side ("both") mode: respects via_in_pad=false,
    // board edge, drill clearances, keepouts, and ALL copper layers (including inner layers).
    std::vector<std::uint8_t> transition_ok(ncells, 0);
    std::vector<double> trans_edt_um(ncells, 0.0);
    if (num_sides == 2) {
        const double via_r = 0.5 * rep.via_diameter_um;
        const double drill_r = 0.5 * rep.via_drill_um;
        const double via_edge = std::max(opt.edge_clearance_um, 250.0) + via_r + margin_um;
        const double via_cu_clr = base_clr_um + margin_um + via_r;
        const double smd_pad_guard = via_r + margin_um;

        std::vector<ObsItem> all_layer_obs;
        std::vector<ObsItem> smd_pads;
        std::vector<ObsItem> all_holes_same;
        std::vector<ObsItem> all_holes_diff;
        for (const Pad& pad : board.pads) {
            if (pad.net != net_idx) {
                for (const auto& cs : pad.copper) {
                    all_layer_obs.push_back({cs.shape, cs.shape.bbox().inflated(via_cu_clr)});
                }
            } else if (!rule.via_in_pad && pad_is_smd(pad, nl)) {
                for (const auto& cs : pad.copper) {
                    smd_pads.push_back({cs.shape, cs.shape.bbox().inflated(smd_pad_guard)});
                }
            }
        }
        for (const FixedWire& fw : board.fixed_wires) {
            if (fw.net == net_idx) continue;
            const double hw = 0.5 * fw.width;
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                const Shape cap = Shape::capsule(fw.pts[k], fw.pts[k + 1], hw);
                all_layer_obs.push_back({cap, cap.bbox().inflated(via_cu_clr)});
            }
        }
        for (const FixedVia& fv : board.fixed_vias) {
            if (fv.net == net_idx) continue;
            if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
            const ViaPadstack& vps = board.vias[static_cast<std::size_t>(fv.padstack)];
            const Shape c = Shape::circle(fv.pos, 0.5 * vps.diameter);
            all_layer_obs.push_back({c, c.bbox().inflated(via_cu_clr)});
        }
        for (const Keepout& ko : board.keepouts) {
            if (ko.kind == Keepout::Kind::Mask || ko.kind == Keepout::Kind::Wire) continue;
            if (ko.allowed_net == net_idx) continue;
            all_layer_obs.push_back({ko.shape, ko.shape.bbox().inflated(via_r + margin_um)});
        }
        for (const PlacedCorridorPoly& pp : prior_polys) {
            if (pp.net == net_idx) continue;
            all_layer_obs.push_back({pp.shape, pp.shape.bbox().inflated(via_cu_clr)});
        }
        for (const CorridorVia& pv : prior_vias) {
            const double gap = (pv.net == net_idx)
                                   ? std::max(0.5 * pv.diameter_um + via_r + 50.0,
                                              0.5 * pv.drill_um + drill_r + opt.hole_gap(true) + margin_um)
                                   : std::max(0.5 * pv.diameter_um + via_cu_clr,
                                              0.5 * pv.drill_um + drill_r + opt.hole_gap(false) + margin_um);
            const Shape c = Shape::circle(pv.pos, 0.0);
            all_layer_obs.push_back({c, c.bbox().inflated(gap)});
        }
        const double same_h_clr = opt.hole_gap(true) + margin_um + drill_r;
        const double diff_h_clr = opt.hole_gap(false) + margin_um + drill_r;
        for (const auto& pc : board.pad_clearances) {
            const bool same = (pc.net == net_idx);
            const double g = same ? same_h_clr : diff_h_clr;
            for (const Shape& h : pc.holes) {
                (same ? all_holes_same : all_holes_diff).push_back({h, h.bbox().inflated(g)});
            }
        }

        for (int gy = 0; gy < ny; ++gy) {
            const double cy = board_bb.y0 + (static_cast<double>(gy) + 0.5) * cell_um;
            for (int gx = 0; gx < nx; ++gx) {
                const std::size_t idx = static_cast<std::size_t>(gy * nx + gx);
                if (!free_mask[0][idx] || !free_mask[1][idx]) continue;
                const double cx = board_bb.x0 + (static_cast<double>(gx) + 0.5) * cell_um;
                const Vec2 pt{cx, cy};
                if (!board.inside_outline(pt) || board.dist_to_outline(pt) < via_edge) continue;
                bool ok = true;
                for (const ObsItem& obs : all_layer_obs) {
                    if (cx < obs.inflated_bb.x0 || cx > obs.inflated_bb.x1 ||
                        cy < obs.inflated_bb.y0 || cy > obs.inflated_bb.y1) {
                        continue;
                    }
                    const double req = obs.shape.kind == Shape::Kind::Circle && obs.shape.r == 0.0
                                           ? (obs.inflated_bb.x1 - obs.shape.a.x)
                                           : via_cu_clr;
                    if (dist_point_shape(pt, obs.shape) < req) {
                        ok = false;
                        break;
                    }
                }
                if (ok && !rule.via_in_pad) {
                    for (const ObsItem& sp : smd_pads) {
                        if (cx < sp.inflated_bb.x0 || cx > sp.inflated_bb.x1 ||
                            cy < sp.inflated_bb.y0 || cy > sp.inflated_bb.y1) {
                            continue;
                        }
                        if (dist_point_shape(pt, sp.shape) < smd_pad_guard) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (ok) {
                    for (const ObsItem& h : all_holes_same) {
                        if (cx < h.inflated_bb.x0 || cx > h.inflated_bb.x1 ||
                            cy < h.inflated_bb.y0 || cy > h.inflated_bb.y1) {
                            continue;
                        }
                        if (dist_point_shape(pt, h.shape) < same_h_clr) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (ok) {
                    for (const ObsItem& h : all_holes_diff) {
                        if (cx < h.inflated_bb.x0 || cx > h.inflated_bb.x1 ||
                            cy < h.inflated_bb.y0 || cy > h.inflated_bb.y1) {
                            continue;
                        }
                        if (dist_point_shape(pt, h.shape) < diff_h_clr) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (ok) transition_ok[idx] = 1;
            }
        }
        trans_edt_um = compute_edt_um(transition_ok, nx, ny, cell_um);
    }

    // Build deterministic multi-radius width ladder from target_w_um down to required_min_w_um.
    std::vector<double> levels;
    if (target_w_um <= required_min_w_um + 1.0) {
        levels.push_back(required_min_w_um);
    } else {
        levels.reserve(kWidthLadderLevels);
        for (int k = 0; k < kWidthLadderLevels; ++k) {
            const double t = static_cast<double>(k) / static_cast<double>(kWidthLadderLevels - 1);
            levels.push_back(target_w_um * (1.0 - t) + required_min_w_um * t);
        }
    }
    const int n_levels = static_cast<int>(levels.size());

    // Precompute best legal width level per cell and per-level step cost multiplier (int64 scaled by 1000).
    std::vector<std::int64_t> level_mult(static_cast<std::size_t>(n_levels), 1000);
    for (int lv = 0; lv < n_levels; ++lv) {
        const double ratio = target_w_um / std::max(1.0, levels[static_cast<std::size_t>(lv)]);
        const double penalty = 1.0 + 3.5 * (ratio - 1.0) * (ratio - 1.0) + 0.15 * static_cast<double>(lv);
        level_mult[static_cast<std::size_t>(lv)] = static_cast<std::int64_t>(std::llround(penalty * 1000.0));
    }

    std::array<std::vector<std::int8_t>, 2> best_level;
    std::array<std::vector<std::uint8_t>, 2> pad_fp_mask;
    for (int s = 0; s < num_sides; ++s) {
        best_level[static_cast<std::size_t>(s)].assign(ncells, -1);
        pad_fp_mask[static_cast<std::size_t>(s)].assign(ncells, 0);
        for (std::size_t idx = 0; idx < ncells; ++idx) {
            if (!free_mask[static_cast<std::size_t>(s)][idx]) continue;
            const double cap_w =
                2.0 * std::max(0.0, edt_um[static_cast<std::size_t>(s)][idx] - 0.5 * cell_um) + cell_um;
            for (int lv = 0; lv < n_levels; ++lv) {
                if (cap_w + 1e-6 >= levels[static_cast<std::size_t>(lv)]) {
                    best_level[static_cast<std::size_t>(s)][idx] = static_cast<std::int8_t>(lv);
                    break;
                }
            }
        }
    }

    // Seed each target pad on the active side(s) it physically touches.
    struct PadSeedInfo {
        int pad_idx = -1;
        int primary_side = 0;
        int primary_cell = -1;
        std::vector<std::pair<int, int>> all_cells;  // (side, cell_idx)
        bool touches_front = false;
        bool touches_back = false;
    };
    std::vector<PadSeedInfo> pad_seeds;
    pad_seeds.reserve(target_pads.size());
    for (int pi : target_pads) {
        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
        PadSeedInfo psi;
        psi.pad_idx = pi;
        psi.touches_front = pad_touches_layer_idx(pad, front_li);
        psi.touches_back = pad_touches_layer_idx(pad, back_li);
        double best_score = std::numeric_limits<double>::infinity();
        for (int s = 0; s < num_sides; ++s) {
            const int li = side_layer[static_cast<std::size_t>(s)];
            if (!pad_touches_layer_idx(pad, li)) continue;
            const Box pb = pad_bbox_on_layer(pad, li);
            const Box expanded = pb.inflated(0.5 * cell_um);
            const int gx0 = std::max(0, static_cast<int>(std::floor((expanded.x0 - board_bb.x0) / cell_um)));
            const int gx1 = std::min(nx - 1, static_cast<int>(std::ceil((expanded.x1 - board_bb.x0) / cell_um)));
            const int gy0 = std::max(0, static_cast<int>(std::floor((expanded.y0 - board_bb.y0) / cell_um)));
            const int gy1 = std::min(ny - 1, static_cast<int>(std::ceil((expanded.y1 - board_bb.y0) / cell_um)));
            for (int gy = gy0; gy <= gy1; ++gy) {
                const double cy = board_bb.y0 + (static_cast<double>(gy) + 0.5) * cell_um;
                for (int gx = gx0; gx <= gx1; ++gx) {
                    const int idx = gy * nx + gx;
                    const std::size_t u = static_cast<std::size_t>(idx);
                    if (!free_mask[static_cast<std::size_t>(s)][u]) continue;
                    pad_fp_mask[static_cast<std::size_t>(s)][u] = 1;
                    // Allow entry/exit inside the target pad's own copper footprint even if the pad
                    // itself is narrower than the corridor body.
                    if (best_level[static_cast<std::size_t>(s)][u] < 0) {
                        best_level[static_cast<std::size_t>(s)][u] = static_cast<std::int8_t>(n_levels - 1);
                    }
                    psi.all_cells.emplace_back(s, idx);
                    const double cx = board_bb.x0 + (static_cast<double>(gx) + 0.5) * cell_um;
                    const double d = std::hypot(cx - pad.pos.x, cy - pad.pos.y);
                    const double lv_pen =
                        static_cast<double>(best_level[static_cast<std::size_t>(s)][u]) * 0.25 * cell_um;
                    const double sc = d + lv_pen;
                    if (sc < best_score - 1e-6) {
                        best_score = sc;
                        psi.primary_side = s;
                        psi.primary_cell = idx;
                    }
                }
            }
        }
        if (psi.primary_cell < 0) {
            return fail_rule(WideCorridorRefusalCode::NoLegalPath,
                             "target pad '" + pad_id_str(pad) + "' has no legal free grid cell on allowed side(s)");
        }
        pad_seeds.push_back(std::move(psi));
    }

    // Compute desired overlap patch half-radius for dual-side transitions.
    const double eff_pitch_um = std::max({
        rule.stitch_via_pitch_mm * 1000.0,
        rep.via_diameter_um + base_clr_um + margin_um,
        rep.via_drill_um + opt.hole_to_hole_um + margin_um + 20.0
    });
    const int min_vias_target = std::max({1, rule.min_transfer_vias, ipc_required_vias});
    const int patch_grid_n = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(min_vias_target)))));
    const double overlap_patch_r_um = std::max(
        0.5 * target_w_um,
        0.5 * (static_cast<double>(patch_grid_n) * eff_pitch_um + rep.via_diameter_um) + 1.5 * cell_um);

    // Deterministic width-preferring multi-source Dijkstra connecting all target pads.
    std::array<std::vector<std::uint8_t>, 2> strip_mask;
    for (int s = 0; s < num_sides; ++s) strip_mask[static_cast<std::size_t>(s)].assign(ncells, 0);

    auto stamp_disk = [&](int s, int cx_i, int cy_i, double radius_um) {
        const int r_cells = std::max(0, static_cast<int>(std::ceil(radius_um / cell_um)));
        const double r_eff = std::max(0.5 * cell_um, radius_um);
        const double r2_um = r_eff * r_eff + 1e-6;
        for (int dy = -r_cells; dy <= r_cells; ++dy) {
            const int ny_i = cy_i + dy;
            if (ny_i < 0 || ny_i >= ny) continue;
            for (int dx = -r_cells; dx <= r_cells; ++dx) {
                const int nx_i = cx_i + dx;
                if (nx_i < 0 || nx_i >= nx) continue;
                const double dist2 = (static_cast<double>(dx) * cell_um) * (static_cast<double>(dx) * cell_um) +
                                     (static_cast<double>(dy) * cell_um) * (static_cast<double>(dy) * cell_um);
                if (dist2 <= r2_um) {
                    const std::size_t u = static_cast<std::size_t>(ny_i * nx + nx_i);
                    if (free_mask[static_cast<std::size_t>(s)][u]) {
                        strip_mask[static_cast<std::size_t>(s)][u] = 1;
                    }
                }
            }
        }
    };

    // Seed initial pad 0 into the growing strip.
    std::vector<std::uint8_t> pad_connected(pad_seeds.size(), 0);
    pad_connected[0] = 1;
    for (const auto& [s, idx] : pad_seeds[0].all_cells) {
        strip_mask[static_cast<std::size_t>(s)][static_cast<std::size_t>(idx)] = 1;
    }

    const std::size_t total_nodes = static_cast<std::size_t>(num_sides) * ncells;
    const std::int64_t kInfCost = std::numeric_limits<std::int64_t>::max() / 4;
    const std::int64_t base_trans_cost =
        static_cast<std::int64_t>(std::llround(std::max(0.5, rule.side_transition_cost) * 1000.0));

    static constexpr std::array<std::tuple<int, int, std::int64_t>, 8> kDirs8 = {{
        {1, 0, 1000}, {-1, 0, 1000}, {0, 1, 1000}, {0, -1, 1000},
        {1, 1, 1414}, {1, -1, 1414}, {-1, 1, 1414}, {-1, -1, 1414}
    }};

    std::vector<std::pair<int, int>> transition_cells;
    int side_transitions = 0;

    std::vector<std::int64_t> dist(total_nodes, kInfCost);
    std::vector<int> prev(total_nodes, -1);
    std::vector<int> target_owner(total_nodes, -1);

    for (std::size_t step = 1; step < pad_seeds.size(); ++step) {
        std::fill(dist.begin(), dist.end(), kInfCost);
        std::fill(prev.begin(), prev.end(), -1);
        std::fill(target_owner.begin(), target_owner.end(), -1);

        for (std::size_t pi = 0; pi < pad_seeds.size(); ++pi) {
            if (pad_connected[pi]) continue;
            for (const auto& [s, idx] : pad_seeds[pi].all_cells) {
                const int node = s * static_cast<int>(ncells) + idx;
                if (target_owner[static_cast<std::size_t>(node)] < 0) {
                    target_owner[static_cast<std::size_t>(node)] = static_cast<int>(pi);
                }
            }
        }

        struct DNode {
            std::int64_t d;
            int node;
            bool operator>(const DNode& o) const {
                if (d != o.d) return d > o.d;
                return node > o.node;
            }
        };
        std::priority_queue<DNode, std::vector<DNode>, std::greater<DNode>> pq;
        for (int s = 0; s < num_sides; ++s) {
            for (std::size_t idx = 0; idx < ncells; ++idx) {
                if (!strip_mask[static_cast<std::size_t>(s)][idx]) continue;
                const int node = s * static_cast<int>(ncells) + static_cast<int>(idx);
                dist[static_cast<std::size_t>(node)] = 0;
                pq.push({0, node});
            }
        }

        int hit_node = -1;
        int hit_pad = -1;
        while (!pq.empty()) {
            const DNode cur = pq.top();
            pq.pop();
            if (cur.d != dist[static_cast<std::size_t>(cur.node)]) continue;
            if (target_owner[static_cast<std::size_t>(cur.node)] >= 0) {
                hit_node = cur.node;
                hit_pad = target_owner[static_cast<std::size_t>(cur.node)];
                break;
            }

            const int s = cur.node / static_cast<int>(ncells);
            const int idx = cur.node % static_cast<int>(ncells);
            const int gx = idx % nx;
            const int gy = idx / nx;

            for (const auto& [ddx, ddy, step_len] : kDirs8) {
                const int ngx = gx + ddx;
                const int ngy = gy + ddy;
                if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
                const int nidx = ngy * nx + ngx;
                const std::int8_t lv = best_level[static_cast<std::size_t>(s)][static_cast<std::size_t>(nidx)];
                if (lv < 0) continue;
                if (ddx != 0 && ddy != 0) {
                    const int ox1 = gy * nx + ngx;
                    const int ox2 = ngy * nx + gx;
                    if (best_level[static_cast<std::size_t>(s)][static_cast<std::size_t>(ox1)] < 0 ||
                        best_level[static_cast<std::size_t>(s)][static_cast<std::size_t>(ox2)] < 0) {
                        continue;
                    }
                }
                const std::int64_t edge_cost = (step_len * level_mult[static_cast<std::size_t>(lv)]) / 1000;
                const std::int64_t nd = cur.d + std::max<std::int64_t>(1, edge_cost);
                const int nnode = s * static_cast<int>(ncells) + nidx;
                if (nd < dist[static_cast<std::size_t>(nnode)]) {
                    dist[static_cast<std::size_t>(nnode)] = nd;
                    prev[static_cast<std::size_t>(nnode)] = cur.node;
                    pq.push({nd, nnode});
                }
            }

            if (num_sides == 2 && transition_ok[static_cast<std::size_t>(idx)]) {
                const int os = 1 - s;
                const std::int8_t olv = best_level[static_cast<std::size_t>(os)][static_cast<std::size_t>(idx)];
                if (olv >= 0) {
                    // Prefer transitions centered in open via-stitching space rather than tight corners.
                    const double room = trans_edt_um[static_cast<std::size_t>(idx)];
                    const double deficit = std::max(0.0, overlap_patch_r_um - room);
                    const std::int64_t room_pen = static_cast<std::int64_t>(std::llround((deficit / cell_um) * 1500.0));
                    const std::int64_t nd = cur.d + base_trans_cost + room_pen;
                    const int nnode = os * static_cast<int>(ncells) + idx;
                    if (nd < dist[static_cast<std::size_t>(nnode)]) {
                        dist[static_cast<std::size_t>(nnode)] = nd;
                        prev[static_cast<std::size_t>(nnode)] = cur.node;
                        pq.push({nd, nnode});
                    }
                }
            }
        }

        if (hit_node < 0 || hit_pad < 0) {
            // Diagnose whether a narrower geometric path exists below the mandatory ampacity/min floor.
            std::vector<std::pair<int, int>> seed_pairs;
            seed_pairs.reserve(pad_seeds.size());
            for (const auto& ps : pad_seeds) seed_pairs.emplace_back(ps.primary_side, ps.primary_cell);
            const double max_geo_neck_um = probe_widest_free_neck_um(
                free_mask, edt_um, pad_fp_mask, transition_ok, seed_pairs, nx, ny, cell_um, num_sides, target_w_um);
            rep.achieved_min_width_um = max_geo_neck_um;
            if (max_geo_neck_um > 0.0 && max_geo_neck_um + 1e-3 < required_min_w_um) {
                std::ostringstream msg;
                msg.imbue(std::locale::classic());
                msg << std::fixed << std::setprecision(3)
                    << "corridor '" << rep.id << "' on net '" << rule.net
                    << "' cannot meet mandatory minimum width floor: widest unobstructed bottleneck is "
                    << (max_geo_neck_um / 1000.0) << " mm < required " << (required_min_w_um / 1000.0) << " mm";
                if (rule.target_current_a > 0.0) {
                    msg << " (IPC-2152 floor for " << rule.target_current_a << " A @ " << rep.temp_rise_c << " C)";
                }
                return fail_rule(WideCorridorRefusalCode::NeckBelowAmpacity, msg.str());
            }
            return fail_rule(WideCorridorRefusalCode::NoLegalPath,
                             "corridor '" + rep.id + "' on net '" + rule.net +
                                 "' has no legal obstacle-free path connecting all target pads");
        }

        // Backtrack and stamp variable-width copper along the optimal path.
        int cur = hit_node;
        while (cur >= 0) {
            const int s = cur / static_cast<int>(ncells);
            const int idx = cur % static_cast<int>(ncells);
            const int gx = idx % nx;
            const int gy = idx / nx;
            const std::int8_t lv = best_level[static_cast<std::size_t>(s)][static_cast<std::size_t>(idx)];
            const double w_um = (lv >= 0 && lv < n_levels) ? levels[static_cast<std::size_t>(lv)] : required_min_w_um;
            stamp_disk(s, gx, gy, 0.5 * w_um);

            const int pnode = prev[static_cast<std::size_t>(cur)];
            if (pnode >= 0) {
                const int ps = pnode / static_cast<int>(ncells);
                if (ps != s) {
                    ++side_transitions;
                    transition_cells.emplace_back(gx, gy);
                    // Stamp dual-side overlap patch on BOTH F.Cu and B.Cu for stitching via array.
                    stamp_disk(0, gx, gy, overlap_patch_r_um);
                    stamp_disk(1, gx, gy, overlap_patch_r_um);
                }
            }
            cur = pnode;
        }
        for (const auto& [s, idx] : pad_seeds[static_cast<std::size_t>(hit_pad)].all_cells) {
            strip_mask[static_cast<std::size_t>(s)][static_cast<std::size_t>(idx)] = 1;
        }
        pad_connected[static_cast<std::size_t>(hit_pad)] = 1;
    }

    rep.side_transitions = side_transitions;

    // Measure actual surviving minimum neck width along the rasterized corridor strip.
    std::vector<std::pair<int, int>> seed_pairs;
    seed_pairs.reserve(pad_seeds.size());
    for (const auto& ps : pad_seeds) seed_pairs.emplace_back(ps.primary_side, ps.primary_cell);
    rep.achieved_min_width_um = measure_strip_bottleneck_um(
        strip_mask, pad_fp_mask, seed_pairs, nx, ny, cell_um, num_sides, transition_cells, target_w_um);

    // Hard IPC-2152 / min-width electrical sign-off gate: NEVER silently narrow below floor!
    if (rep.achieved_min_width_um + 1e-3 < required_min_w_um) {
        std::ostringstream msg;
        msg.imbue(std::locale::classic());
        msg << std::fixed << std::setprecision(3)
            << "corridor '" << rep.id << "' on net '" << rule.net
            << "' achieved minimum neck " << (rep.achieved_min_width_um / 1000.0)
            << " mm < required floor " << (required_min_w_um / 1000.0) << " mm";
        if (rule.target_current_a > 0.0) {
            msg << " (IPC-2152 for " << rule.target_current_a << " A @ " << rep.temp_rise_c << " C)";
        }
        return fail_rule(WideCorridorRefusalCode::NeckBelowAmpacity, msg.str());
    }

    // Extract clean simplified KiCad zone polygons for each connected component on each active side.
    std::array<std::vector<std::vector<Vec2>>, 2> side_polys;
    static constexpr std::array<std::pair<int, int>, 4> kDirs4 = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};

    for (int s = 0; s < num_sides; ++s) {
        std::vector<Vec2> must_pts;
        const int li = side_layer[static_cast<std::size_t>(s)];
        for (const auto& ps : pad_seeds) {
            const Pad& pad = board.pads[static_cast<std::size_t>(ps.pad_idx)];
            if (pad_touches_layer_idx(pad, li)) must_pts.push_back(pad.pos);
        }

        std::vector<std::uint8_t> vis(ncells, 0);
        for (int gy = 0; gy < ny; ++gy) {
            for (int gx = 0; gx < nx; ++gx) {
                const std::size_t start_u = static_cast<std::size_t>(gy * nx + gx);
                if (!strip_mask[static_cast<std::size_t>(s)][start_u] || vis[start_u]) continue;
                std::vector<std::uint8_t> comp(ncells, 0);
                std::queue<int> q;
                vis[start_u] = 1;
                comp[start_u] = 1;
                q.push(static_cast<int>(start_u));
                int count = 0;
                while (!q.empty()) {
                    const int c = q.front();
                    q.pop();
                    ++count;
                    const int cx = c % nx;
                    const int cy = c / nx;
                    for (const auto& [ddx, ddy] : kDirs4) {
                        const int ngx = cx + ddx;
                        const int ngy = cy + ddy;
                        if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
                        const std::size_t nu = static_cast<std::size_t>(ngy * nx + ngx);
                        if (!strip_mask[static_cast<std::size_t>(s)][nu] || vis[nu]) continue;
                        vis[nu] = 1;
                        comp[nu] = 1;
                        q.push(static_cast<int>(nu));
                    }
                }
                if (count < 2) continue;

                // Close interior free-only holes inside this component so outer loop is clean.
                std::vector<std::uint8_t> ext(ncells, 0);
                std::queue<int> eq;
                for (int x = 0; x < nx; ++x) {
                    for (int y : {0, ny - 1}) {
                        const std::size_t u = static_cast<std::size_t>(y * nx + x);
                        if (!comp[u] && !ext[u]) {
                            ext[u] = 1;
                            eq.push(static_cast<int>(u));
                        }
                    }
                }
                for (int y = 0; y < ny; ++y) {
                    for (int x : {0, nx - 1}) {
                        const std::size_t u = static_cast<std::size_t>(y * nx + x);
                        if (!comp[u] && !ext[u]) {
                            ext[u] = 1;
                            eq.push(static_cast<int>(u));
                        }
                    }
                }
                while (!eq.empty()) {
                    const int c = eq.front();
                    eq.pop();
                    const int cx = c % nx;
                    const int cy = c / nx;
                    for (const auto& [ddx, ddy] : kDirs4) {
                        const int ngx = cx + ddx;
                        const int ngy = cy + ddy;
                        if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
                        const std::size_t nu = static_cast<std::size_t>(ngy * nx + ngx);
                        if (comp[nu] || ext[nu]) continue;
                        ext[nu] = 1;
                        eq.push(static_cast<int>(nu));
                    }
                }
                for (std::size_t u = 0; u < ncells; ++u) {
                    if (!comp[u] && !ext[u] && free_mask[static_cast<std::size_t>(s)][u]) comp[u] = 1;
                }

                std::vector<Vec2> raw_poly =
                    extract_outer_loop_from_component(comp, nx, ny, board_bb.x0, board_bb.y0, cell_um);
                if (raw_poly.size() < 3) continue;
                std::vector<Vec2> simp = simplify_polygon_checked(
                    raw_poly, 0.45 * cell_um, board, edge_inset_um,
                    side_obs[static_cast<std::size_t>(s)], base_clr_um + margin_um, must_pts);
                side_polys[static_cast<std::size_t>(s)].push_back(std::move(simp));
            }
        }
    }

    // Dual-side 3x3 phase-optimized overlap via stitching & IPC-2152 transfer-via sign-off.
    const bool needs_transfer_vias = (num_sides == 2 && !side_polys[0].empty() && !side_polys[1].empty());
    if (needs_transfer_vias) {
        rep.required_transfer_vias = std::max({1, rule.min_transfer_vias, ipc_required_vias});
        std::vector<std::pair<int, std::vector<Vec2>>> foreign_polys;
        foreign_polys.reserve(prior_polys.size());
        for (const auto& pp : prior_polys) {
            if (pp.net != net_idx) foreign_polys.emplace_back(pp.layer, pp.outline_dsn);
        }
        std::vector<Vec2> existing_vias;
        existing_vias.reserve(prior_vias.size());
        for (const auto& pv : prior_vias) existing_vias.push_back(pv.pos);

        double total_overlap_mm2 = 0.0;
        std::array<int, 9> agg_phase_counts{};
        int best_px = 0;
        int best_py = 0;
        int best_patch_vias = -1;
        std::vector<Vec2> all_stitched_vias;

        for (const auto& fpoly : side_polys[0]) {
            Box fbb;
            for (const Vec2& p : fpoly) fbb.add(p);
            for (const auto& bpoly : side_polys[1]) {
                Box bbb;
                for (const Vec2& p : bpoly) bbb.add(p);
                if (fbb.x1 < bbb.x0 || bbb.x1 < fbb.x0 || fbb.y1 < bbb.y0 || bbb.y1 < fbb.y0) continue;

                OverlapStitchResult osr = optimize_overlap_via_stitching(
                    board, opt, net_idx, fpoly, bpoly, foreign_polys, existing_vias,
                    rep.via_diameter_um, rep.via_drill_um, eff_pitch_um, base_clr_um, rule.via_in_pad);
                total_overlap_mm2 += osr.overlap_area_mm2;
                for (std::size_t k = 0; k < 9; ++k) agg_phase_counts[k] += osr.phase_via_counts[k];
                if (static_cast<int>(osr.via_positions_dsn.size()) > best_patch_vias) {
                    best_patch_vias = static_cast<int>(osr.via_positions_dsn.size());
                    best_px = osr.best_phase_x;
                    best_py = osr.best_phase_y;
                }
                for (const Vec2& vp : osr.via_positions_dsn) {
                    all_stitched_vias.push_back(vp);
                    existing_vias.push_back(vp);
                }
            }
        }

        rep.overlap_area_mm2 = total_overlap_mm2;
        rep.best_phase_x = best_px;
        rep.best_phase_y = best_py;
        rep.phase_via_counts = agg_phase_counts;
        rep.via_positions_dsn = all_stitched_vias;
        rep.achieved_transfer_vias = static_cast<int>(all_stitched_vias.size());
        rep.achieved_via_ampacity_a =
            static_cast<double>(rep.achieved_transfer_vias) * rep.ipc_per_via_ampacity_a *
            rule.parallel_sharing_factor;

        if (rep.achieved_transfer_vias < rep.required_transfer_vias) {
            std::ostringstream msg;
            msg.imbue(std::locale::classic());
            msg << std::fixed << std::setprecision(3)
                << "corridor '" << rep.id << "' on net '" << rule.net
                << "' placed " << rep.achieved_transfer_vias
                << " legal overlap stitching vias < required " << rep.required_transfer_vias;
            if (rule.target_current_a > 0.0) {
                msg << " (achieved " << rep.achieved_via_ampacity_a
                    << " A < declared " << rule.target_current_a << " A)";
            }
            return fail_rule(WideCorridorRefusalCode::TransferViaShortfall, msg.str());
        }

        PowerStageTransferCluster cl;
        cl.family_id = "wide_corridor_" + rep.id;
        cl.net = net_idx;
        cl.net_name = rule.net;
        cl.source_zone_name = rep.id + "_" + board.layers[static_cast<std::size_t>(front_li)].name;
        cl.target_zone_name = rep.id + "_" + board.layers[static_cast<std::size_t>(back_li)].name;
        cl.target_layers = {board.layers[static_cast<std::size_t>(back_li)].name};
        cl.declared_current_a = rule.target_current_a;
        cl.ipc_per_via_ampacity_a = rep.ipc_per_via_ampacity_a;
        cl.required_vias = rep.required_transfer_vias;
        cl.placed_vias = rep.achieved_transfer_vias;
        cl.via_diameter_um = rep.via_diameter_um;
        cl.via_drill_um = rep.via_drill_um;
        cl.via_positions_dsn = all_stitched_vias;
        out.cluster = std::move(cl);

        for (const Vec2& vp : all_stitched_vias) {
            out.placed_vias.push_back({net_idx, vp, rep.via_diameter_um, rep.via_drill_um});
        }
    }

    // Build PlannedPlaneZone records for every synthesized polygon component.
    for (int s = 0; s < num_sides; ++s) {
        if (side_polys[static_cast<std::size_t>(s)].empty()) continue;
        const int li = side_layer[static_cast<std::size_t>(s)];
        const std::string& lname = board.layers[static_cast<std::size_t>(li)].name;
        rep.layers.push_back(lname);

        const LayerCopperThickness lt = resolve_layer_copper_thickness_um(stackup, lname, /*is_outer=*/true);
        const double thick_um = lt.finished_thickness_um > 0.0 ? lt.finished_thickness_um : kDefaultOuterThicknessUm;
        const std::string thick_src = (lt.source == ThicknessSource::Stackup) ? "stackup" : "default";

        for (std::size_t ci = 0; ci < side_polys[static_cast<std::size_t>(s)].size(); ++ci) {
            const std::vector<Vec2>& poly = side_polys[static_cast<std::size_t>(s)][ci];
            PlannedPlaneZone pz;
            pz.net = net_idx;
            pz.net_name = rule.net;
            pz.layer = li;
            pz.layer_name = lname;
            pz.layers = {li};
            pz.layer_names = {lname};
            pz.topology = PlaneTopology::Local;
            pz.priority = rule.priority;
            pz.clearance_um = base_clr_um;
            pz.min_thickness_um = std::min(180.0, std::max(100.0, 0.5 * required_min_w_um));
            pz.connect_pads_mode = rule.connect_pads_mode;
            pz.copper_thickness_um = thick_um;
            pz.copper_thickness_source = thick_src;
            pz.outline_dsn = poly;
            pz.area_mm2 = std::abs(poly_signed_area(poly)) / 1e6;
            pz.declared_current_a = rule.target_current_a;
            pz.required_vias = rep.required_transfer_vias;
            pz.min_neck_um = required_min_w_um;
            pz.family_id = "wide_corridor_" + rep.id;
            pz.zone_name = rep.id + "_" + lname + (ci > 0 ? ("_" + std::to_string(ci)) : "");
            for (int pi : target_pads) {
                const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                if (pad_touches_layer_idx(pad, li) && point_in_polygon(pad.pos, poly)) {
                    pz.required_pads.push_back(pad_id_str(pad));
                    ++pz.direct_pads;
                }
            }
            pz.total_pads = static_cast<int>(board.nets[static_cast<std::size_t>(net_idx)].pads.size());
            pz.served_pads = pz.direct_pads;

            rep.zone_count += 1;
            rep.vertex_count += static_cast<int>(poly.size());

            PlacedCorridorPoly pcp;
            pcp.net = net_idx;
            pcp.layer = li;
            pcp.outline_dsn = poly;
            pcp.shape = Shape::polygon(poly);
            pcp.bbox = pcp.shape.bbox();
            out.placed_polys.push_back(std::move(pcp));
            out.zones.push_back(std::move(pz));
        }
    }

    if (out.zones.empty()) {
        return fail_rule(WideCorridorRefusalCode::NoLegalPath,
                         "corridor '" + rep.id + "' produced no valid copper polygon");
    }

    rep.passed = true;
    rep.refusal_code = WideCorridorRefusalCode::None;
    return out;
}

}  // namespace

const char* wide_corridor_side_name(WideCorridorSide side) {
    switch (side) {
        case WideCorridorSide::Front: return "front";
        case WideCorridorSide::Back: return "back";
        case WideCorridorSide::Both: return "both";
    }
    return "front";
}

std::optional<WideCorridorSide> parse_wide_corridor_side(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low == "front" || low == "f.cu" || low == "top") return WideCorridorSide::Front;
    if (low == "back" || low == "b.cu" || low == "bottom") return WideCorridorSide::Back;
    if (low == "both") return WideCorridorSide::Both;
    return std::nullopt;
}

const char* wide_corridor_refusal_code_name(WideCorridorRefusalCode code) {
    switch (code) {
        case WideCorridorRefusalCode::None: return "none";
        case WideCorridorRefusalCode::NetNotFound: return "wide_corridor.net_not_found";
        case WideCorridorRefusalCode::TooFewPads: return "wide_corridor.too_few_pads";
        case WideCorridorRefusalCode::InvalidLayers: return "wide_corridor.invalid_layers";
        case WideCorridorRefusalCode::IpcUnresolved: return "wide_corridor.ipc_unresolved";
        case WideCorridorRefusalCode::NoLegalPath: return "wide_corridor.no_legal_path";
        case WideCorridorRefusalCode::NeckBelowAmpacity: return "wide_corridor.neck_below_ampacity";
        case WideCorridorRefusalCode::TransferViaShortfall: return "wide_corridor.transfer_via_shortfall";
    }
    return "none";
}

std::vector<WideCorridorRuleSpec> infer_wide_corridor_rules(
    const Board& board,
    const RouterOptions& opt) {
    std::vector<WideCorridorRuleSpec> rules;
    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2 || board.nets.empty()) return rules;

    const KiCadStackup stackup = build_effective_stackup(board, opt);
    std::map<int, std::pair<double, double>> declared_cur;  // net_idx -> (max_current_a, temp_rise_c)
    for (const NetCurrentSpec& spec : opt.net_currents) {
        const int ni = board.net_index(spec.net);
        if (ni < 0 || !(spec.current_a > 0.0)) continue;
        auto it = declared_cur.find(ni);
        const double dt = spec.temp_rise_c > 0.0 ? spec.temp_rise_c : opt.temp_rise_c;
        if (it == declared_cur.end() || spec.current_a > it->second.first) {
            declared_cur[ni] = {spec.current_a, dt};
        }
    }

    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const Net& net = board.nets[ni];
        if (classify_power_rail(board, static_cast<int>(ni)) == PowerRailKind::Ground) continue;
        int on_board = 0;
        bool has_front_only = false;
        bool has_back_only = false;
        bool has_front = false;
        bool has_back = false;
        for (int pi : net.pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            if (board.pad_place(pad) != PadPlace::OnBoard) continue;
            ++on_board;
            const bool f = pad_touches_layer_idx(pad, 0);
            const bool b = pad_touches_layer_idx(pad, nl - 1);
            if (f) has_front = true;
            if (b) has_back = true;
            if (f && !b) has_front_only = true;
            if (b && !f) has_back_only = true;
        }
        if (on_board < 2 || (!has_front && !has_back)) continue;

        double cur_a = 0.0;
        double dt_c = opt.temp_rise_c;
        auto dit = declared_cur.find(static_cast<int>(ni));
        if (dit != declared_cur.end()) {
            cur_a = dit->second.first;
            dt_c = dit->second.second;
        }
        const bool wide_net = (net.width >= 1000.0);
        const bool high_cur = (cur_a >= 2.0);
        if (!wide_net && !high_cur) continue;

        WideCorridorRuleSpec r;
        r.id = "auto_" + net.name;
        r.net = net.name;
        if (has_front_only && has_back_only) r.side = WideCorridorSide::Both;
        else if (has_back && !has_front) r.side = WideCorridorSide::Back;
        else r.side = WideCorridorSide::Front;

        r.target_current_a = cur_a;
        r.temp_rise_c = dt_c;
        double target_mm = std::max(1.5, net.width / 1000.0);
        if (cur_a > 0.0) {
            CurrentSizingConfig cfg;
            cfg.delta_t_c = dt_c;
            const auto tsr = required_width_for_layer_um(cur_a, stackup, board.layers[0].name, true, cfg);
            if (tsr.resolved) {
                target_mm = std::max(target_mm, (tsr.width_um / 1000.0) * 1.25);
            }
        }
        r.target_width_mm = target_mm;
        rules.push_back(std::move(r));
    }
    return rules;
}

OverlapStitchResult optimize_overlap_via_stitching(
    const Board& board,
    const RouterOptions& opt,
    int net_idx,
    const std::vector<Vec2>& front_poly_dsn,
    const std::vector<Vec2>& back_poly_dsn,
    const std::vector<std::pair<int, std::vector<Vec2>>>& foreign_corridor_polys,
    const std::vector<Vec2>& existing_corridor_vias,
    double via_diameter_um,
    double via_drill_um,
    double via_pitch_um,
    double clearance_um,
    bool via_in_pad) {
    OverlapStitchResult res;
    if (front_poly_dsn.size() < 3 || back_poly_dsn.size() < 3) return res;

    const int nl = static_cast<int>(board.layers.size());
    const double via_r = 0.5 * via_diameter_um;
    const double drill_r = 0.5 * via_drill_um;
    const double margin_um = std::max(opt.clearance_margin_um, 10.0);
    const double zone_inset = via_r + 25.0;
    const double edge_inset = std::max(opt.edge_clearance_um, 250.0) + via_r + margin_um;
    const double pad_clr = clearance_um + margin_um + via_r;
    const double smd_guard = via_r + margin_um;
    const double same_hole_clr = opt.hole_gap(true) + margin_um + drill_r;
    const double diff_hole_clr = opt.hole_gap(false) + margin_um + drill_r;
    const double eff_pitch = std::max({
        via_pitch_um,
        via_diameter_um + clearance_um + margin_um,
        via_drill_um + opt.hole_to_hole_um + margin_um + 20.0
    });

    Box fbb, bbb;
    for (const Vec2& p : front_poly_dsn) fbb.add(p);
    for (const Vec2& p : back_poly_dsn) bbb.add(p);
    Box obb;
    obb.x0 = std::max(fbb.x0, bbb.x0) + zone_inset;
    obb.y0 = std::max(fbb.y0, bbb.y0) + zone_inset;
    obb.x1 = std::min(fbb.x1, bbb.x1) - zone_inset;
    obb.y1 = std::min(fbb.y1, bbb.y1) - zone_inset;
    if (obb.x1 < obb.x0 - 1e-6 || obb.y1 < obb.y0 - 1e-6) return res;

    // Estimate overlap area deterministically on a bounded grid over the intersection bbox.
    {
        const double raw_x0 = std::max(fbb.x0, bbb.x0);
        const double raw_y0 = std::max(fbb.y0, bbb.y0);
        const double raw_x1 = std::min(fbb.x1, bbb.x1);
        const double raw_y1 = std::min(fbb.y1, bbb.y1);
        const double sx = raw_x1 - raw_x0;
        const double sy = raw_y1 - raw_y0;
        if (sx > 0.0 && sy > 0.0) {
            const int sn = 40;
            const double dx = sx / static_cast<double>(sn);
            const double dy = sy / static_cast<double>(sn);
            int hits = 0;
            for (int iy = 0; iy < sn; ++iy) {
                const double cy = raw_y0 + (static_cast<double>(iy) + 0.5) * dy;
                for (int ix = 0; ix < sn; ++ix) {
                    const double cx = raw_x0 + (static_cast<double>(ix) + 0.5) * dx;
                    const Vec2 pt{cx, cy};
                    if (point_in_polygon(pt, front_poly_dsn) && point_in_polygon(pt, back_poly_dsn)) {
                        ++hits;
                    }
                }
            }
            res.overlap_area_mm2 = (static_cast<double>(hits) * dx * dy) / 1e6;
        }
    }

    // Collect all obstacles affecting through-vias across ALL copper layers (including inner layers).
    struct ViaObs {
        Shape shape;
        Box bb;
        double min_dist;
    };
    std::vector<ViaObs> obs;
    const Box query_bb = obb.inflated(std::max({pad_clr, diff_hole_clr, via_r + 500.0}));
    auto maybe_add = [&](const Shape& sh, double min_d) {
        const Box b = sh.bbox().inflated(min_d);
        if (b.x1 < query_bb.x0 || query_bb.x1 < b.x0 || b.y1 < query_bb.y0 || query_bb.y1 < b.y0) return;
        obs.push_back({sh, b, min_d});
    };

    for (const Pad& pad : board.pads) {
        if (pad.net != net_idx) {
            for (const auto& cs : pad.copper) {
                maybe_add(cs.shape, pad_clr);
            }
        } else if (!via_in_pad && pad_is_smd(pad, nl)) {
            for (const auto& cs : pad.copper) {
                maybe_add(cs.shape, smd_guard);
            }
        }
    }
    for (const FixedWire& fw : board.fixed_wires) {
        if (fw.net == net_idx) continue;
        const double hw = 0.5 * fw.width;
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            maybe_add(Shape::capsule(fw.pts[k], fw.pts[k + 1], hw), pad_clr);
        }
    }
    for (const FixedVia& fv : board.fixed_vias) {
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vps = board.vias[static_cast<std::size_t>(fv.padstack)];
        const double other_r = 0.5 * vps.diameter;
        const double other_dr = 0.5 * vps.drill;
        if (fv.net != net_idx) {
            const double req = std::max(other_r + pad_clr, other_dr + diff_hole_clr);
            maybe_add(Shape::circle(fv.pos, 0.0), req);
        } else {
            const double req = std::max(other_r + via_r + 50.0, other_dr + same_hole_clr);
            maybe_add(Shape::circle(fv.pos, 0.0), req);
        }
    }
    for (const Keepout& ko : board.keepouts) {
        if (ko.kind == Keepout::Kind::Mask || ko.kind == Keepout::Kind::Wire) continue;
        if (ko.allowed_net == net_idx) continue;
        maybe_add(ko.shape, via_r + margin_um);
    }
    for (const auto& [layer_idx, fpoly] : foreign_corridor_polys) {
        (void)layer_idx;
        if (fpoly.size() < 3) continue;
        maybe_add(Shape::polygon(fpoly), pad_clr);
    }
    for (const Vec2& ev : existing_corridor_vias) {
        maybe_add(Shape::circle(ev, 0.0), eff_pitch);
    }
    for (const auto& pc : board.pad_clearances) {
        const double req = (pc.net == net_idx) ? same_hole_clr : diff_hole_clr;
        for (const Shape& h : pc.holes) {
            maybe_add(h, req);
        }
    }

    auto via_legal = [&](Vec2 cand, double& out_margin) -> bool {
        if (!point_inside_poly_inset(cand, front_poly_dsn, zone_inset)) return false;
        if (!point_inside_poly_inset(cand, back_poly_dsn, zone_inset)) return false;
        if (!board.inside_outline(cand)) return false;
        const double ed = board.dist_to_outline(cand) - edge_inset;
        if (ed < 0.0) return false;
        double min_m = std::min({
            ed,
            dist_point_polyline_closed(cand, front_poly_dsn) - zone_inset,
            dist_point_polyline_closed(cand, back_poly_dsn) - zone_inset
        });
        for (const ViaObs& o : obs) {
            if (cand.x < o.bb.x0 || cand.x > o.bb.x1 || cand.y < o.bb.y0 || cand.y > o.bb.y1) continue;
            const double d = dist_point_shape(cand, o.shape);
            if (d < o.min_dist - 1e-6) return false;
            min_m = std::min(min_m, d - o.min_dist);
        }
        out_margin = min_m;
        return true;
    };

    int best_count = -1;
    std::int64_t best_margin_q = std::numeric_limits<std::int64_t>::min();
    int best_px = 0;
    int best_py = 0;
    std::vector<Vec2> best_vias;

    // Evaluate all 3x3 = 9 deterministic sub-pitch (px/3, py/3) grid phase offsets.
    static constexpr int kMaxLatticeAxis = 64;
    for (int py = 0; py < 3; ++py) {
        const double oy = obb.y0 + (static_cast<double>(py) / 3.0) * eff_pitch;
        for (int px = 0; px < 3; ++px) {
            const double ox = obb.x0 + (static_cast<double>(px) / 3.0) * eff_pitch;
            std::vector<Vec2> phase_vias;
            double phase_min_margin = 1e9;
            for (int iy = 0; iy < kMaxLatticeAxis; ++iy) {
                const double y = oy + static_cast<double>(iy) * eff_pitch;
                if (y > obb.y1 + 1e-6) break;
                for (int ix = 0; ix < kMaxLatticeAxis; ++ix) {
                    const double x = ox + static_cast<double>(ix) * eff_pitch;
                    if (x > obb.x1 + 1e-6) break;
                    const Vec2 cand{x, y};
                    double m = 0.0;
                    if (!via_legal(cand, m)) continue;
                    bool spaced = true;
                    for (const Vec2& placed : phase_vias) {
                        if (norm(cand - placed) < eff_pitch - 1e-3) {
                            spaced = false;
                            break;
                        }
                    }
                    if (!spaced) continue;
                    phase_vias.push_back(cand);
                    phase_min_margin = std::min(phase_min_margin, m);
                }
            }
            const int cnt = static_cast<int>(phase_vias.size());
            res.phase_via_counts[static_cast<std::size_t>(py * 3 + px)] = cnt;
            const std::int64_t margin_q =
                cnt > 0 ? static_cast<std::int64_t>(std::llround(phase_min_margin * 10.0)) : -1;
            if (cnt > best_count || (cnt == best_count && margin_q > best_margin_q)) {
                best_count = cnt;
                best_margin_q = margin_q;
                best_px = px;
                best_py = py;
                best_vias = std::move(phase_vias);
            }
        }
    }

    res.best_phase_x = best_px;
    res.best_phase_y = best_py;
    res.via_positions_dsn = std::move(best_vias);
    return res;
}

WideCorridorSynthesisResult synthesize_wide_corridors(
    const Board& board,
    const RouterOptions& opt,
    const std::vector<WideCorridorRuleSpec>& explicit_rules) {
    WideCorridorSynthesisResult final_out;
    std::vector<WideCorridorRuleSpec> rules = explicit_rules;

    if (opt.wide_corridors) {
        std::set<std::string> covered_nets;
        for (const auto& r : rules) covered_nets.insert(r.net);
        auto inferred = infer_wide_corridor_rules(board, opt);
        for (auto& r : inferred) {
            if (!covered_nets.count(r.net)) {
                covered_nets.insert(r.net);
                rules.push_back(std::move(r));
            }
        }
    }

    if (rules.empty()) return final_out;

    // Assign deterministic IDs for any unnamed rules.
    for (std::size_t i = 0; i < rules.size(); ++i) {
        if (rules[i].id.empty()) {
            rules[i].id = "wide_" + std::to_string(i) + "_" + rules[i].net;
        }
    }

    int pass_cap = 1;
    if (rules.size() > 1) {
        pass_cap = 4;
        for (const auto& r : rules) {
            if (r.max_passes > 0) pass_cap = std::max(pass_cap, std::min(8, r.max_passes));
        }
    }

    const KiCadStackup stackup = build_effective_stackup(board, opt);

    struct PassAttempt {
        int pass_index = 0;
        std::vector<std::size_t> order;
        WideCorridorSynthesisResult result;
        int rules_passed = 0;
        int via_shortfalls = 0;
        std::int64_t min_ratio_q = 0;
        std::int64_t sum_neck_q = 0;
        int total_vias = 0;
    };

    auto run_pass = [&](int pass_idx, const std::vector<std::size_t>& order) -> PassAttempt {
        PassAttempt att;
        att.pass_index = pass_idx;
        att.order = order;
        att.result.report.enabled = true;
        att.result.report.passed = true;

        std::vector<PlacedCorridorPoly> placed_polys;
        std::vector<CorridorVia> placed_vias;
        double worst_ratio = 1.0;
        double sum_neck = 0.0;

        for (std::size_t ri : order) {
            const WideCorridorRuleSpec& rule = rules[ri];
            att.result.report.rule_order.push_back(rule.id);
            SingleRuleRunOutput one = synthesize_one_rule(board, opt, stackup, rule, ri, placed_polys, placed_vias);
            if (one.report.passed) {
                ++att.rules_passed;
                const double ratio = one.report.target_width_um > 0.0
                                         ? std::min(1.0, one.report.achieved_min_width_um / one.report.target_width_um)
                                         : 1.0;
                worst_ratio = std::min(worst_ratio, ratio);
                sum_neck += one.report.achieved_min_width_um;
                att.total_vias += one.report.achieved_transfer_vias;
                for (auto& pp : one.placed_polys) placed_polys.push_back(std::move(pp));
                for (auto& pv : one.placed_vias) placed_vias.push_back(std::move(pv));
                for (auto& z : one.zones) att.result.zones.push_back(std::move(z));
                if (one.cluster) att.result.transfer_clusters.push_back(std::move(*one.cluster));
            } else {
                att.result.report.passed = false;
                worst_ratio = 0.0;
                if (one.report.refusal_code == WideCorridorRefusalCode::TransferViaShortfall) {
                    ++att.via_shortfalls;
                }
                att.result.report.refusals.push_back(
                    std::string(wide_corridor_refusal_code_name(one.report.refusal_code)) + ": " +
                    one.report.refusal_reason);
            }
            att.result.report.corridors.push_back(std::move(one.report));
        }

        att.min_ratio_q = static_cast<std::int64_t>(std::llround(worst_ratio * 10000.0));
        att.sum_neck_q = static_cast<std::int64_t>(std::llround(sum_neck));
        return att;
    };

    auto attempt_better = [](const PassAttempt& cand, const PassAttempt& best) -> bool {
        if (cand.rules_passed != best.rules_passed) return cand.rules_passed > best.rules_passed;
        if (cand.via_shortfalls != best.via_shortfalls) return cand.via_shortfalls < best.via_shortfalls;
        if (cand.min_ratio_q != best.min_ratio_q) return cand.min_ratio_q > best.min_ratio_q;
        if (cand.sum_neck_q != best.sum_neck_q) return cand.sum_neck_q > best.sum_neck_q;
        if (cand.total_vias != best.total_vias) return cand.total_vias > best.total_vias;
        return cand.pass_index < best.pass_index;
    };

    std::vector<std::size_t> cur_order(rules.size());
    std::iota(cur_order.begin(), cur_order.end(), 0);
    std::set<std::vector<std::size_t>> tried_orders;

    PassAttempt best_attempt = run_pass(0, cur_order);
    tried_orders.insert(cur_order);
    int passes_run = 1;

    for (int p = 1; p < pass_cap; ++p) {
        // Check if any rule failed or was pinched below target width.
        bool any_pinched = false;
        std::vector<std::tuple<int, std::int64_t, std::size_t>> rank;
        rank.reserve(cur_order.size());
        for (std::size_t pos = 0; pos < cur_order.size(); ++pos) {
            const WideCorridorRuleReport& rr = best_attempt.result.report.corridors[pos];
            const std::size_t orig_idx = cur_order[pos];
            const double ratio = rr.target_width_um > 0.0
                                     ? std::min(1.0, rr.achieved_min_width_um / rr.target_width_um)
                                     : 1.0;
            const bool pinched = !rr.passed || ratio < 0.99;
            if (pinched) any_pinched = true;
            const int sev = !rr.passed ? 0 : (pinched ? 1 : 2);
            const std::int64_t rq = static_cast<std::int64_t>(std::llround(ratio * 10000.0));
            rank.emplace_back(sev, rq, orig_idx);
        }
        if (!any_pinched) break;

        // Deterministic reordering: failed first, then most pinched, then canonical rule index.
        std::stable_sort(rank.begin(), rank.end(), [](const auto& a, const auto& b) {
            if (std::get<0>(a) != std::get<0>(b)) return std::get<0>(a) < std::get<0>(b);
            if (std::get<1>(a) != std::get<1>(b)) return std::get<1>(a) < std::get<1>(b);
            return std::get<2>(a) < std::get<2>(b);
        });
        std::vector<std::size_t> next_order;
        next_order.reserve(rank.size());
        for (const auto& t : rank) next_order.push_back(std::get<2>(t));

        if (!tried_orders.insert(next_order).second) {
            // Try rotating the worst pinched rule to the very front if the exact sort repeated.
            std::size_t worst_orig = std::get<2>(rank.front());
            std::vector<std::size_t> rotated;
            rotated.push_back(worst_orig);
            for (std::size_t idx : cur_order) {
                if (idx != worst_orig) rotated.push_back(idx);
            }
            if (!tried_orders.insert(rotated).second) break;
            next_order = std::move(rotated);
        }

        cur_order = next_order;
        PassAttempt cand = run_pass(p, cur_order);
        ++passes_run;
        if (attempt_better(cand, best_attempt)) {
            best_attempt = std::move(cand);
        }
    }

    final_out = std::move(best_attempt.result);
    final_out.report.passes_run = passes_run;
    final_out.report.winning_pass = best_attempt.pass_index;
    final_out.report.notes.push_back(
        "wide corridors: synthesized " + std::to_string(final_out.zones.size()) +
        " zone(s) across " + std::to_string(passes_run) + " pass(es) (winning pass " +
        std::to_string(best_attempt.pass_index) + ")");
    return final_out;
}

std::string format_wide_corridor_report_json(const WideCorridorReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"enabled\": " << (report.enabled ? "true" : "false")
      << ", \"passed\": " << (report.passed ? "true" : "false")
      << ", \"passes_run\": " << report.passes_run
      << ", \"winning_pass\": " << report.winning_pass
      << ", \"rule_order\": [";
    for (std::size_t i = 0; i < report.rule_order.size(); ++i) {
        if (i) o << ", ";
        o << json_esc(report.rule_order[i]);
    }
    o << "], \"corridors\": [";
    for (std::size_t i = 0; i < report.corridors.size(); ++i) {
        const auto& c = report.corridors[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"id\": " << json_esc(c.id)
          << ", \"net\": " << json_esc(c.net)
          << ", \"side\": " << json_esc(wide_corridor_side_name(c.side))
          << ", \"passed\": " << (c.passed ? "true" : "false")
          << ", \"refusal_code\": " << json_esc(wide_corridor_refusal_code_name(c.refusal_code))
          << ", \"refusal_reason\": " << json_esc(c.refusal_reason)
          << ", \"target_width_um\": " << json_num(c.target_width_um)
          << ", \"required_min_width_um\": " << json_num(c.required_min_width_um)
          << ", \"ipc_required_width_um\": " << json_num(c.ipc_required_width_um)
          << ", \"achieved_min_width_um\": " << json_num(c.achieved_min_width_um)
          << ", \"target_current_a\": " << json_num(c.target_current_a)
          << ", \"temp_rise_c\": " << json_num(c.temp_rise_c)
          << ", \"copper_thickness_um\": " << json_num(c.copper_thickness_um)
          << ", \"thickness_source\": " << json_esc(c.thickness_source)
          << ", \"side_transitions\": " << c.side_transitions
          << ", \"overlap_area_mm2\": " << json_num(c.overlap_area_mm2)
          << ", \"via_in_pad\": " << (c.via_in_pad ? "true" : "false")
          << ", \"required_transfer_vias\": " << c.required_transfer_vias
          << ", \"achieved_transfer_vias\": " << c.achieved_transfer_vias
          << ", \"ipc_per_via_ampacity_a\": " << json_num(c.ipc_per_via_ampacity_a)
          << ", \"achieved_via_ampacity_a\": " << json_num(c.achieved_via_ampacity_a)
          << ", \"best_phase_x\": " << c.best_phase_x
          << ", \"best_phase_y\": " << c.best_phase_y
          << ", \"phase_via_counts\": [";
        for (std::size_t k = 0; k < 9; ++k) {
            if (k) o << ", ";
            o << c.phase_via_counts[k];
        }
        o << "], \"layers\": [";
        for (std::size_t k = 0; k < c.layers.size(); ++k) {
            if (k) o << ", ";
            o << json_esc(c.layers[k]);
        }
        o << "], \"zone_count\": " << c.zone_count
          << ", \"vertex_count\": " << c.vertex_count << "}";
    }
    o << (report.corridors.empty() ? "]" : "\n  ]") << ", \"refusals\": [";
    for (std::size_t i = 0; i < report.refusals.size(); ++i) {
        if (i) o << ", ";
        o << json_esc(report.refusals[i]);
    }
    o << "], \"notes\": [";
    for (std::size_t i = 0; i < report.notes.size(); ++i) {
        if (i) o << ", ";
        o << json_esc(report.notes[i]);
    }
    o << "]}";
    return o.str();
}

}  // namespace kr
