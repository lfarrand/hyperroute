// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/signal_boundary_audit.hpp"

#include "board_shapes.hpp"
#include "kr/board_audit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace kr {

const char* signal_edge_code_name(SignalEdgeKind kind) {
    switch (kind) {
        case SignalEdgeKind::PlaneEdge: return "si.plane-edge-proximity";
        case SignalEdgeKind::BoardEdge: return "si.board-edge-proximity";
    }
    return "si.plane-edge-proximity";
}

const char* foreign_region_code_name() { return "si.foreign-region-crossing"; }

namespace {

constexpr double kEpsUm = 1e-6;
constexpr double kEdgeProbeUm = 0.5;
constexpr double kOwnAntipadMarginUm = 150.0;

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

void push_unique(std::vector<std::string>& dst, const std::string& val) {
    if (val.empty()) return;
    if (std::find(dst.begin(), dst.end(), val) == dst.end()) dst.push_back(val);
}

std::string format_num(double v, int decimals = 3) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(decimals) << v;
    std::string s = o.str();
    if (s.find('.') != std::string::npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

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
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

std::string json_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(decimals) << v;
    return o.str();
}

bool is_common_reference_net_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low.empty()) return false;
    return low == "gnd" || low == "agnd" || low == "dgnd" || low == "pgnd" || low == "vss" ||
           low == "0v" || low.find("gnd") != std::string::npos ||
           low.find("vss") != std::string::npos || low.rfind("vcc", 0) == 0 ||
           low.rfind("vdd", 0) == 0 || low.rfind("+3", 0) == 0 || low.rfind("+5", 0) == 0 ||
           low.rfind("+1", 0) == 0 || low.rfind("+2", 0) == 0;
}

std::set<std::string> detect_reference_nets(const KiCadPcb& pcb,
                                            const std::vector<std::string>& explicit_refs) {
    std::set<std::string> refs(explicit_refs.begin(), explicit_refs.end());
    if (!refs.empty()) return refs;
    std::set<std::string> power_layers;
    for (const auto& l : pcb.layers) {
        if (l.kind == KiCadLayerKind::Power) power_layers.insert(l.canonical_name);
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        bool on_power = false;
        for (const auto& l : z.layers) {
            if (power_layers.count(l)) on_power = true;
        }
        if (on_power || is_common_reference_net_name(z.net_name)) refs.insert(z.net_name);
    }
    for (const auto& n : pcb.nets) {
        if (is_common_reference_net_name(n.name)) refs.insert(n.name);
    }
    return refs;
}

std::vector<std::string> adjacent_layers_for_signal(const KiCadPcb& pcb, std::string_view sig_layer) {
    std::pair<std::string, std::string> adj;
    if (pcb.stackup.has_stackup && !pcb.stackup.copper_layers.empty()) {
        adj = pcb.stackup.adjacent_copper_layers(sig_layer);
    }
    if (adj.first.empty() && adj.second.empty()) {
        const auto cu = pcb.copper_layer_names();
        for (std::size_t i = 0; i < cu.size(); ++i) {
            if (cu[i] == sig_layer) {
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

std::optional<double> dielectric_height_um(const KiCadStackup& stackup,
                                           std::string_view layer_a,
                                           std::string_view layer_b) {
    if (!stackup.has_stackup || stackup.copper_layers.empty()) return std::nullopt;
    const auto dies = stackup.dielectrics_between(layer_a, layer_b);
    if (dies.empty()) return std::nullopt;
    double h_sum = 0.0;
    for (const auto* d : dies) {
        if (!d->thickness_um || !std::isfinite(*d->thickness_um) || *d->thickness_um <= 0.0) {
            return std::nullopt;
        }
        h_sum += *d->thickness_um;
    }
    if (!std::isfinite(h_sum) || h_sum <= kEpsUm) return std::nullopt;
    return h_sum;
}

bool segment_crossing_t(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double& t_out) {
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double denom = cross(r, s);
    if (std::abs(denom) < 1e-12) return false;
    const Vec2 qp = c - a;
    const double t = cross(qp, s) / denom;
    const double u = cross(qp, r) / denom;
    if (t > 1e-7 && t < 1.0 - 1e-7 && u >= -1e-7 && u <= 1.0 + 1e-7) {
        t_out = t;
        return true;
    }
    return false;
}

bool point_in_filled_poly(Vec2 p, const KiCadFilledPolygon& poly) {
    if (poly.pts_um.size() < 3) return false;
    if (!poly.bbox_um.empty() && !poly.bbox_um.inflated(1.0).contains(p)) return false;
    return point_in_polygon(p, poly.pts_um);
}

// Exact closest point on segment (a, b) to point p.
Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double l2 = dot(ab, ab);
    if (l2 <= 1e-18) return a;
    const double t = std::clamp(dot(p - a, ab) / l2, 0.0, 1.0);
    return a + ab * t;
}

// Exact closest pair of points between segment (a, b) and segment (c, e).
struct ClosestSegPair {
    double dist_um = std::numeric_limits<double>::infinity();
    Vec2 on_ab{};
    Vec2 on_ce{};
};

ClosestSegPair closest_points_segments(Vec2 a, Vec2 b, Vec2 c, Vec2 e) {
    if (segments_intersect(a, b, c, e)) {
        const Vec2 r = b - a;
        const Vec2 s = e - c;
        const double denom = cross(r, s);
        if (std::abs(denom) > 1e-12) {
            const double t = std::clamp(cross(c - a, s) / denom, 0.0, 1.0);
            const Vec2 pt = a + r * t;
            return {0.0, pt, pt};
        }
        // Collinear overlap: return midpoint of overlapping interval.
        const double l2 = dot(r, r);
        if (l2 > 1e-18) {
            double tc = dot(c - a, r) / l2;
            double te = dot(e - a, r) / l2;
            if (tc > te) std::swap(tc, te);
            const double lo = std::max(0.0, tc);
            const double hi = std::min(1.0, te);
            const Vec2 pt = a + r * (0.5 * (lo + hi));
            return {0.0, pt, pt};
        }
        return {0.0, a, a};
    }
    ClosestSegPair best;
    auto consider = [&](Vec2 p_ab, Vec2 p_ce) {
        const double d = norm(p_ab - p_ce);
        if (d < best.dist_um) {
            best.dist_um = d;
            best.on_ab = p_ab;
            best.on_ce = p_ce;
        }
    };
    consider(a, closest_point_on_segment(a, c, e));
    consider(b, closest_point_on_segment(b, c, e));
    consider(closest_point_on_segment(c, a, b), c);
    consider(closest_point_on_segment(e, a, b), e);
    return best;
}

// Exact parameter interval [lo, hi] subset of [0, 1] where dist(a + t*(b-a), seg(c, e)) < radius.
std::optional<std::pair<double, double>> segment_capsule_interval(
    Vec2 a, Vec2 b, Vec2 c, Vec2 e, double radius) {
    if (!(radius > 0.0)) return std::nullopt;
    const Vec2 d = b - a;
    const double qa = dot(d, d);

    bool any = false;
    double out_lo = 1.0;
    double out_hi = 0.0;
    auto merge_iv = [&](double lo, double hi) {
        lo = std::clamp(lo, 0.0, 1.0);
        hi = std::clamp(hi, 0.0, 1.0);
        if (hi <= lo + 1e-12) return;
        if (!any) {
            out_lo = lo;
            out_hi = hi;
            any = true;
        } else {
            out_lo = std::min(out_lo, lo);
            out_hi = std::max(out_hi, hi);
        }
    };

    auto add_disk = [&](Vec2 center) {
        const Vec2 oc = a - center;
        const double qc = dot(oc, oc) - radius * radius;
        if (qa <= 1e-18) {
            if (qc < 0.0) merge_iv(0.0, 1.0);
            return;
        }
        const double qb = 2.0 * dot(oc, d);
        const double disc = qb * qb - 4.0 * qa * qc;
        if (disc <= 0.0) return;
        const double sq = std::sqrt(disc);
        merge_iv((-qb - sq) / (2.0 * qa), (-qb + sq) / (2.0 * qa));
    };

    add_disk(c);
    add_disk(e);

    const Vec2 ce = e - c;
    const double len_ce = norm(ce);
    if (len_ce > 1e-9) {
        const Vec2 u = ce * (1.0 / len_ce);
        const Vec2 n{-u.y, u.x};
        double lo = 0.0, hi = 1.0;
        auto clip_linear = [&](double alpha, double beta, double min_v, double max_v, bool strict) -> bool {
            if (std::abs(beta) <= 1e-15) {
                if (strict) return alpha > min_v && alpha < max_v;
                return alpha >= min_v && alpha <= max_v;
            }
            double t0 = (min_v - alpha) / beta;
            double t1 = (max_v - alpha) / beta;
            if (t0 > t1) std::swap(t0, t1);
            lo = std::max(lo, t0);
            hi = std::min(hi, t1);
            return hi > lo + 1e-12;
        };
        const Vec2 ac = a - c;
        if (clip_linear(dot(ac, u), dot(d, u), 0.0, len_ce, false) &&
            clip_linear(dot(ac, n), dot(d, n), -radius, radius, true)) {
            merge_iv(lo, hi);
        }
    }

    if (!any) return std::nullopt;
    return std::make_pair(out_lo, out_hi);
}

// Merge sorted/unsorted [lo, hi] intervals and return total fractional length.
double merge_interval_length(std::vector<std::pair<double, double>>& ivs) {
    if (ivs.empty()) return 0.0;
    std::sort(ivs.begin(), ivs.end());
    double total = 0.0;
    double cur_lo = ivs.front().first;
    double cur_hi = ivs.front().second;
    for (std::size_t i = 1; i < ivs.size(); ++i) {
        if (ivs[i].first <= cur_hi) {
            cur_hi = std::max(cur_hi, ivs[i].second);
        } else {
            total += cur_hi - cur_lo;
            cur_lo = ivs[i].first;
            cur_hi = ivs[i].second;
        }
    }
    total += cur_hi - cur_lo;
    return total;
}

// Spatial index over boundary line segments (used for reference plane boundaries and board edges).
struct EdgeSpatialIndex {
    struct Edge {
        Vec2 a;
        Vec2 b;
        Box bbox;
        std::string net_name;
    };
    Box bounds;
    double cell_um = 2000.0;
    int nx = 1;
    int ny = 1;
    std::vector<Edge> edges;
    std::vector<std::vector<std::size_t>> cells;
    mutable std::vector<int> stamp;
    mutable int cur_stamp = 0;

    void build_grid() {
        bounds = Box{};
        for (const auto& e : edges) bounds.add(e.bbox);
        if (bounds.empty() || edges.empty()) return;
        const double span_x = std::max(1.0, bounds.x1 - bounds.x0);
        const double span_y = std::max(1.0, bounds.y1 - bounds.y0);
        cell_um = std::clamp(std::max(span_x, span_y) / 32.0, 500.0, 10000.0);
        nx = std::clamp(static_cast<int>(std::ceil(span_x / cell_um)) + 1, 1, 64);
        ny = std::clamp(static_cast<int>(std::ceil(span_y / cell_um)) + 1, 1, 64);
        cells.assign(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny), {});
        auto cx = [&](double x) {
            return std::clamp(static_cast<int>(std::floor((x - bounds.x0) / cell_um)), 0, nx - 1);
        };
        auto cy = [&](double y) {
            return std::clamp(static_cast<int>(std::floor((y - bounds.y0) / cell_um)), 0, ny - 1);
        };
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            const auto& eb = edges[ei].bbox;
            const int x0 = cx(eb.x0 - 1.0), x1 = cx(eb.x1 + 1.0);
            const int y0 = cy(eb.y0 - 1.0), y1 = cy(eb.y1 + 1.0);
            for (int gy = y0; gy <= y1; ++gy) {
                for (int gx = x0; gx <= x1; ++gx) {
                    cells[static_cast<std::size_t>(gy * nx + gx)].push_back(ei);
                }
            }
        }
        stamp.assign(edges.size(), 0);
    }

    template <typename Fn>
    void query(const Box& qbox, Fn&& fn) const {
        if (edges.empty() || bounds.empty()) return;
        if (qbox.x1 < bounds.x0 - 1.0 || qbox.x0 > bounds.x1 + 1.0 ||
            qbox.y1 < bounds.y0 - 1.0 || qbox.y0 > bounds.y1 + 1.0) {
            return;
        }
        const int x0 = std::clamp(static_cast<int>(std::floor((qbox.x0 - 1.0 - bounds.x0) / cell_um)), 0, nx - 1);
        const int x1 = std::clamp(static_cast<int>(std::floor((qbox.x1 + 1.0 - bounds.x0) / cell_um)), 0, nx - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor((qbox.y0 - 1.0 - bounds.y0) / cell_um)), 0, ny - 1);
        const int y1 = std::clamp(static_cast<int>(std::floor((qbox.y1 + 1.0 - bounds.y0) / cell_um)), 0, ny - 1);
        ++cur_stamp;
        for (int gy = y0; gy <= y1; ++gy) {
            for (int gx = x0; gx <= x1; ++gx) {
                for (std::size_t ei : cells[static_cast<std::size_t>(gy * nx + gx)]) {
                    if (stamp[ei] == cur_stamp) continue;
                    stamp[ei] = cur_stamp;
                    const auto& e = edges[ei];
                    if (qbox.x1 < e.bbox.x0 - 1.0 || qbox.x0 > e.bbox.x1 + 1.0 ||
                        qbox.y1 < e.bbox.y0 - 1.0 || qbox.y0 > e.bbox.y1 + 1.0) {
                        continue;
                    }
                    fn(e);
                }
            }
        }
    }
};

// Spatial index over filled reference polygons on one layer for point containment,
// crossing cuts, and keyhole-bridge filtering.
struct RefLayerSpatialIndex {
    Box bounds;
    double cell_um = 2000.0;
    int nx = 1;
    int ny = 1;
    std::vector<const KiCadFilledPolygon*> polys;
    std::vector<std::vector<std::size_t>> poly_cells;
    EdgeSpatialIndex all_edges;
    EdgeSpatialIndex boundary_edges;  // real copper-to-void boundaries (excludes keyhole slits)

    bool point_in_same_net(Vec2 pt, std::string_view net_name) const {
        if (polys.empty() || bounds.empty() || !bounds.inflated(1.0).contains(pt)) return false;
        const int gx = std::clamp(static_cast<int>(std::floor((pt.x - bounds.x0) / cell_um)), 0, nx - 1);
        const int gy = std::clamp(static_cast<int>(std::floor((pt.y - bounds.y0) / cell_um)), 0, ny - 1);
        for (std::size_t pi : poly_cells[static_cast<std::size_t>(gy * nx + gx)]) {
            if (polys[pi]->net_name == net_name && point_in_filled_poly(pt, *polys[pi])) return true;
        }
        return false;
    }

    std::string find_covering_net(Vec2 pt) const {
        if (polys.empty() || bounds.empty() || !bounds.inflated(1.0).contains(pt)) return {};
        const int gx = std::clamp(static_cast<int>(std::floor((pt.x - bounds.x0) / cell_um)), 0, nx - 1);
        const int gy = std::clamp(static_cast<int>(std::floor((pt.y - bounds.y0) / cell_um)), 0, ny - 1);
        for (std::size_t pi : poly_cells[static_cast<std::size_t>(gy * nx + gx)]) {
            if (point_in_filled_poly(pt, *polys[pi])) return polys[pi]->net_name;
        }
        return {};
    }

    void collect_crossing_cuts(Vec2 a, Vec2 b, std::vector<double>& cuts) const {
        Box sb;
        sb.add(a);
        sb.add(b);
        all_edges.query(sb, [&](const EdgeSpatialIndex::Edge& e) {
            double t = 0.0;
            if (segment_crossing_t(a, b, e.a, e.b, t)) cuts.push_back(t);
        });
    }

    static RefLayerSpatialIndex build(const std::vector<const KiCadFilledPolygon*>& layer_polys) {
        RefLayerSpatialIndex idx;
        idx.polys = layer_polys;
        for (const KiCadFilledPolygon* poly : layer_polys) {
            if (poly->pts_um.size() < 3) continue;
            if (!poly->bbox_um.empty()) idx.bounds.add(poly->bbox_um);
            else {
                for (Vec2 pt : poly->pts_um) idx.bounds.add(pt);
            }
        }
        if (idx.bounds.empty()) return idx;
        const double span_x = std::max(1.0, idx.bounds.x1 - idx.bounds.x0);
        const double span_y = std::max(1.0, idx.bounds.y1 - idx.bounds.y0);
        idx.cell_um = std::clamp(std::max(span_x, span_y) / 32.0, 500.0, 10000.0);
        idx.nx = std::clamp(static_cast<int>(std::ceil(span_x / idx.cell_um)) + 1, 1, 64);
        idx.ny = std::clamp(static_cast<int>(std::ceil(span_y / idx.cell_um)) + 1, 1, 64);
        idx.poly_cells.resize(static_cast<std::size_t>(idx.nx) * static_cast<std::size_t>(idx.ny));

        auto cx = [&](double x) {
            return std::clamp(static_cast<int>(std::floor((x - idx.bounds.x0) / idx.cell_um)), 0, idx.nx - 1);
        };
        auto cy = [&](double y) {
            return std::clamp(static_cast<int>(std::floor((y - idx.bounds.y0) / idx.cell_um)), 0, idx.ny - 1);
        };

        for (std::size_t pi = 0; pi < layer_polys.size(); ++pi) {
            const KiCadFilledPolygon* poly = layer_polys[pi];
            const std::size_t npts = poly->pts_um.size();
            if (npts < 3) continue;
            Box pb = poly->bbox_um;
            if (pb.empty()) {
                for (Vec2 pt : poly->pts_um) pb.add(pt);
            }
            const int x0 = cx(pb.x0 - 1.0), x1 = cx(pb.x1 + 1.0);
            const int y0 = cy(pb.y0 - 1.0), y1 = cy(pb.y1 + 1.0);
            for (int gy = y0; gy <= y1; ++gy) {
                for (int gx = x0; gx <= x1; ++gx) {
                    idx.poly_cells[static_cast<std::size_t>(gy * idx.nx + gx)].push_back(pi);
                }
            }
            for (std::size_t i = 0; i < npts; ++i) {
                const Vec2 a = poly->pts_um[i];
                const Vec2 b = poly->pts_um[(i + 1) % npts];
                if (norm(b - a) <= 1e-3) continue;
                Box eb;
                eb.add(a);
                eb.add(b);
                idx.all_edges.edges.push_back({a, b, eb, poly->net_name});
            }
        }
        idx.all_edges.build_grid();

        // Filter out internal KiCad keyhole bridge edges and touching same-net seams:
        // an edge with same-net copper on both sides is internal, not a plane edge.
        for (const auto& e : idx.all_edges.edges) {
            const Vec2 d = e.b - e.a;
            const double len = norm(d);
            if (len <= 1e-3) continue;
            const Vec2 n{-d.y / len, d.x / len};
            const double probe = std::min(kEdgeProbeUm, 0.25 * len);
            const Vec2 mid = (e.a + e.b) * 0.5;
            const bool side_pos = idx.point_in_same_net(mid + n * probe, e.net_name);
            const bool side_neg = idx.point_in_same_net(mid - n * probe, e.net_name);
            if (side_pos && side_neg) continue;
            idx.boundary_edges.edges.push_back(e);
        }
        idx.boundary_edges.build_grid();
        return idx;
    }
};

// Andrew's monotone chain convex hull (CCW in standard math coordinates; area > 0 for non-degenerate).
std::vector<Vec2> convex_hull(std::vector<Vec2> pts) {
    if (pts.size() < 3) return {};
    std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    });
    pts.erase(std::unique(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) {
        return norm(a - b) <= 1e-3;
    }), pts.end());
    if (pts.size() < 3) return {};
    std::vector<Vec2> hull;
    hull.reserve(pts.size() * 2);
    for (int pass = 0; pass < 2; ++pass) {
        const std::size_t start = hull.size();
        for (Vec2 p : pts) {
            while (hull.size() >= start + 2 &&
                   cross(hull.back() - hull[hull.size() - 2], p - hull.back()) <= 0.0) {
                hull.pop_back();
            }
            hull.push_back(p);
        }
        if (!hull.empty()) hull.pop_back();
        std::reverse(pts.begin(), pts.end());
    }
    return hull;
}

double polygon_abs_area_um2(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double twice = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        twice += cross(poly[i] - poly[0], poly[(i + 1) % poly.size()] - poly[0]);
    }
    return std::abs(twice) * 0.5;
}

// Clip segment a + t*(b-a), t in [0, 1], against convex polygon `hull` (CCW or CW).
// Returns [t0, t1] inside the hull, or nullopt if outside / zero length.
std::optional<std::pair<double, double>> clip_segment_convex_polygon(
    Vec2 a, Vec2 b, const std::vector<Vec2>& hull, bool ccw) {
    if (hull.size() < 3) return std::nullopt;
    const Vec2 d = b - a;
    double t0 = 0.0;
    double t1 = 1.0;
    const double sign = ccw ? 1.0 : -1.0;
    const std::size_t n = hull.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p0 = hull[i];
        const Vec2 p1 = hull[(i + 1) % n];
        const Vec2 edge = p1 - p0;
        // Inside half-plane: sign * cross(edge, p - p0) >= 0.
        const double num = sign * cross(edge, a - p0);
        const double den = sign * cross(edge, d);
        if (std::abs(den) <= 1e-15) {
            if (num < 0.0) return std::nullopt;
        } else {
            const double t = -num / den;
            if (den > 0.0) {
                t0 = std::max(t0, t);
            } else {
                t1 = std::min(t1, t);
            }
            if (t0 >= t1 - 1e-12) return std::nullopt;
        }
    }
    if (t1 <= t0 + 1e-12) return std::nullopt;
    return std::make_pair(t0, t1);
}

// Build board-edge spatial index from Edge.Cuts (BoardEdge arcs tessellated to <= 0.5 um chord error).
EdgeSpatialIndex build_board_edge_index(const KiCadPcb& pcb, std::vector<Box>& skipped_shapes) {
    EdgeSpatialIndex idx;
    const auto edges = detail::board_edges(pcb, skipped_shapes, kArcChordErrorUm);
    for (const auto& be : edges) {
        if (!be.mid) {
            if (norm(be.b - be.a) <= 1e-3) continue;
            Box eb;
            eb.add(be.a);
            eb.add(be.b);
            idx.edges.push_back({be.a, be.b, eb, {}});
            continue;
        }
        KiCadArc arc;
        arc.start_um = be.a;
        arc.mid_um = *be.mid;
        arc.end_um = be.b;
        for (const auto& ch : arc.chords(false)) {
            if (norm(ch.end_um - ch.start_um) <= 1e-3) continue;
            Box eb;
            eb.add(ch.start_um);
            eb.add(ch.end_um);
            idx.edges.push_back({ch.start_um, ch.end_um, eb, {}});
        }
    }
    idx.build_grid();
    return idx;
}

bool is_concrete_region_kind(RegionKind k) {
    return k == RegionKind::Power || k == RegionKind::Digital || k == RegionKind::AnalogRf;
}

std::string plane_edge_source_text(const SignalBoundaryAuditOptions& opt) {
    if (opt.plane_edge_limit_user_set) {
        return "User limit (" + format_num(opt.plane_edge_limit_h, 2) +
               " H above reference plane; Sierra Circuits, High-Speed PCB Design Guide, 2020 "
               "also advises 3 track widths of reference plane on each side)";
    }
    return format_num(opt.plane_edge_limit_h, 2) +
           " H above reference plane (Texas Instruments SCAA082A, 2017 / SZZA009, 1999; "
           "Sierra Circuits, High-Speed PCB Design Guide, 2020 also advises 3 track widths "
           "of reference plane on each side)";
}

std::string board_edge_source_text(const SignalBoundaryAuditOptions& opt) {
    if (opt.board_edge_limit_user_set) {
        return "User limit (" + format_num(opt.board_edge_limit_h, 2) +
               " H above reference plane; Texas Instruments SCAA082A, 2017 / SZZA009, 1999)";
    }
    return format_num(opt.board_edge_limit_h, 2) +
           " H above reference plane (Texas Instruments SCAA082A, 2017 / SZZA009, 1999; "
           "Sierra Circuits, High-Speed PCB Design Guide, 2020 advises keeping fast signals "
           "clear of plane and board edges)";
}

constexpr const char* kForeignRegionSource =
    "Analog Devices, Basic Linear Design, ch. 12 (2007); Texas Instruments, "
    "PCB Design Guidelines for Reduced EMI (SZZA009, 1999)";

}  // namespace

SignalBoundaryAuditReport audit_signal_boundaries(const KiCadPcb& pcb,
                                                  const KiCadDesignRules* rules,
                                                  const SignalBoundaryAuditOptions& options) {
    SignalBoundaryAuditReport report;
    report.plane_edge_limit_h = options.plane_edge_limit_h;
    report.board_edge_limit_h = options.board_edge_limit_h;

    const bool run_plane_edge = std::isfinite(options.plane_edge_limit_h) && options.plane_edge_limit_h > 0.0;
    const bool run_board_edge = std::isfinite(options.board_edge_limit_h) && options.board_edge_limit_h > 0.0;
    if (!run_plane_edge) report.plane_edge_status = "disabled";
    if (!run_board_edge) report.board_edge_status = "disabled";
    if (!options.check_foreign_regions) report.foreign_region_status = "disabled";

    // Infer functional regions and net roles once (read-only).
    const InferBoard infer_board = build_infer_board_from_kicad_pcb(pcb, rules);
    const RegionInferReport region_rep = discover_functional_regions(infer_board, options.region_options);

    // Index all routed tracks (straight segments + routed copper arc chords) by net.
    const std::vector<KiCadSegment> arc_segs = extract_routed_copper_arc_segments(pcb);
    std::map<std::string, std::vector<const KiCadSegment*>> segs_by_net;
    for (const auto& s : pcb.segments) {
        if (!s.net_name.empty()) segs_by_net[s.net_name].push_back(&s);
    }
    for (const auto& s : arc_segs) {
        if (!s.net_name.empty()) segs_by_net[s.net_name].push_back(&s);
    }

    // -----------------------------------------------------------------------
    // Part 1: Fast signals near a reference-plane edge or board edge
    // -----------------------------------------------------------------------
    if (run_plane_edge || run_board_edge) {
        const std::set<std::string> ref_nets = detect_reference_nets(pcb, options.reference_nets);

        // Identify fast nets deterministically (including track-only nets absent from footprint pads).
        std::map<std::string, std::string> fast_nets;  // net_name -> evidence
        std::set<std::string> classified_nets;
        for (const auto& nc : region_rep.nets) {
            if (nc.net_name.empty()) continue;
            classified_nets.insert(nc.net_name);
            if (ref_nets.count(nc.net_name)) continue;
            if (nc.role == RegionNetRole::ClockOrHighSpeed) {
                fast_nets[nc.net_name] = nc.evidence.empty() ? "clock/high-speed net" : nc.evidence;
            }
        }
        for (const auto& [net_name, _] : segs_by_net) {
            if (ref_nets.count(net_name) || classified_nets.count(net_name)) continue;
            InferBoard single;
            InferNet inet;
            inet.name = net_name;
            single.nets.push_back(std::move(inet));
            const auto nc = classify_infer_net(single, 0);
            if (nc.role == RegionNetRole::ClockOrHighSpeed) {
                fast_nets[net_name] = nc.evidence.empty() ? "clock/high-speed net" : nc.evidence;
            }
        }
        for (const auto& p : read_pair_intents_from_pcb(pcb)) {
            if (!p.net_p.empty() && !ref_nets.count(p.net_p)) fast_nets.try_emplace(p.net_p, "declared differential pair");
            if (!p.net_n.empty() && !ref_nets.count(p.net_n)) fast_nets.try_emplace(p.net_n, "declared differential pair");
        }
        for (const auto& p : discover_diff_pairs_by_name(pcb)) {
            if (!p.net_p.empty() && !ref_nets.count(p.net_p)) fast_nets.try_emplace(p.net_p, "differential pair name");
            if (!p.net_n.empty() && !ref_nets.count(p.net_n)) fast_nets.try_emplace(p.net_n, "differential pair name");
        }
        for (const auto& pat : options.extra_fast_nets) {
            if (pat.empty()) continue;
            for (const auto& [net_name, _] : segs_by_net) {
                if (ref_nets.count(net_name)) continue;
                if (glob_match(pat, net_name)) fast_nets.try_emplace(net_name, "explicit fast net");
            }
        }

        // Keep only fast nets that have routed tracks.
        std::map<std::string, std::string> routed_fast_nets;
        for (const auto& [net_name, ev] : fast_nets) {
            if (auto it = segs_by_net.find(net_name); it != segs_by_net.end() && !it->second.empty()) {
                routed_fast_nets.emplace(net_name, ev);
            }
        }
        report.fast_nets_checked = static_cast<int>(routed_fast_nets.size());

        // Index reference polygons per layer.
        std::map<std::string, std::vector<const KiCadFilledPolygon*>> ref_polys_by_layer;
        for (const auto& z : pcb.zones) {
            if (z.is_keepout) continue;
            for (const auto& fp : z.filled_polygons) {
                if (ref_nets.count(fp.net_name)) ref_polys_by_layer[fp.layer].push_back(&fp);
            }
        }
        std::map<std::string, RefLayerSpatialIndex> ref_index_by_layer;
        for (const auto& [layer, polys] : ref_polys_by_layer) {
            ref_index_by_layer.emplace(layer, RefLayerSpatialIndex::build(polys));
        }

        // Build board-edge index if needed.
        std::vector<Box> skipped_outline_shapes;
        EdgeSpatialIndex board_edge_index;
        if (run_board_edge) {
            board_edge_index = build_board_edge_index(pcb, skipped_outline_shapes);
            if (!skipped_outline_shapes.empty()) {
                push_unique(report.unavailable_reasons,
                            "Board outline has unsupported Edge.Cuts shape(s); board-edge distances may be partial.");
            }
        }

        // Antipad clearance for excluding a fast net's own touching via/PTH antipad cutouts.
        double antipad_clr_um = 250.0;
        if (rules && rules->board_rules.min_hole_clearance_um) {
            antipad_clr_um = std::max(antipad_clr_um, *rules->board_rules.min_hole_clearance_um);
        } else if (rules && rules->board_rules.min_clearance_um) {
            antipad_clr_um = std::max(antipad_clr_um, *rules->board_rules.min_clearance_um);
        }

        // Collect per-net barrels (vias + PTH pads).
        struct SignalBarrel {
            Vec2 pos_um;
            double antipad_r_um = 0.0;
            std::vector<std::string> span_layers;
            bool spans(std::string_view l) const {
                return std::find(span_layers.begin(), span_layers.end(), l) != span_layers.end();
            }
        };
        std::map<std::string, std::vector<SignalBarrel>> barrels_by_net;
        if (run_plane_edge && !routed_fast_nets.empty()) {
            for (const auto& v : pcb.vias) {
                if (!routed_fast_nets.count(v.net_name)) continue;
                const double r = 0.5 * std::max(v.size_um, v.drill_um) + antipad_clr_um;
                barrels_by_net[v.net_name].push_back({v.position_um, r, v.span_layers});
            }
            for (const auto& fp : pcb.footprints) {
                for (const auto& p : fp.pads) {
                    if (p.pad_type == "thru_hole" && p.copper_layers.size() >= 2 &&
                        routed_fast_nets.count(p.net_name)) {
                        const double sz = std::max(p.size_um.x, p.size_um.y);
                        const double r = 0.5 * std::max(sz, p.drill_um) + antipad_clr_um;
                        barrels_by_net[p.net_name].push_back({p.position_um, r, p.copper_layers});
                    }
                }
            }
        }

        int plane_eval_count = 0;
        int plane_unavail_count = 0;
        int board_eval_count = 0;
        int board_unavail_count = 0;

        struct EdgeAccum {
            std::string net_role_evidence;
            std::string reference_layer;
            std::string reference_net;
            double reference_height_um = 0.0;
            double limit_h = 0.0;
            double limit_um = 0.0;
            double length_below_um = 0.0;
            double total_checked_um = 0.0;
            double min_dist_um = std::numeric_limits<double>::infinity();
            double worst_width_um = 0.0;
            Vec2 worst_pos_um{};
            Vec2 worst_edge_pos_um{};
        };
        std::map<std::tuple<std::string, std::string, std::string>, EdgeAccum> plane_accum;
        std::map<std::pair<std::string, std::string>, EdgeAccum> board_accum;

        for (const auto& [net_name, role_ev] : routed_fast_nets) {
            const auto& segs = segs_by_net.at(net_name);
            const auto bit = barrels_by_net.find(net_name);
            const std::vector<SignalBarrel>* net_barrels = (bit != barrels_by_net.end()) ? &bit->second : nullptr;

            for (const KiCadSegment* seg : segs) {
                const double seg_len = seg->length_um();
                if (seg_len <= kEpsUm) continue;
                const Vec2 d = seg->end_um - seg->start_um;
                const double half_w = 0.5 * std::max(0.0, seg->width_um);
                const auto adj_layers = adjacent_layers_for_signal(pcb, seg->layer);

                // --- 1a. Plane-edge check ---
                if (run_plane_edge) {
                    bool any_ref_candidate = false;
                    for (const auto& ref_layer : adj_layers) {
                        const auto rit = ref_index_by_layer.find(ref_layer);
                        if (rit == ref_index_by_layer.end() || rit->second.polys.empty()) continue;
                        any_ref_candidate = true;
                        const auto h_opt = dielectric_height_um(pcb.stackup, seg->layer, ref_layer);
                        if (!h_opt) {
                            ++plane_unavail_count;
                            push_unique(report.unavailable_reasons,
                                        "Dielectric height between '" + seg->layer + "' and '" + ref_layer +
                                            "' is missing from the stackup.");
                            continue;
                        }
                        const double h_um = *h_opt;
                        const double limit_um = options.plane_edge_limit_h * h_um;
                        const double query_r = limit_um + half_w;
                        const auto& ridx = rit->second;

                        // Split segment at reference polygon crossings to get covered sub-intervals.
                        std::vector<double> cuts = {0.0, 1.0};
                        ridx.collect_crossing_cuts(seg->start_um, seg->end_um, cuts);
                        std::sort(cuts.begin(), cuts.end());
                        std::vector<double> uniq;
                        for (double t : cuts) {
                            if (uniq.empty() || (t - uniq.back()) * seg_len > 1.0) uniq.push_back(t);
                        }
                        if (uniq.back() < 1.0 - 1e-6) uniq.push_back(1.0);

                        auto is_own_antipad_edge = [&](const EdgeSpatialIndex::Edge& e) -> bool {
                            if (!net_barrels) return false;
                            const double elen = norm(e.b - e.a);
                            for (const auto& b : *net_barrels) {
                                if (!b.spans(seg->layer) || !b.spans(ref_layer)) continue;
                                const double max_r = b.antipad_r_um * 1.45 + kOwnAntipadMarginUm;
                                if (elen > 2.0 * max_r) continue;
                                if (norm(e.a - b.pos_um) <= max_r && norm(e.b - b.pos_um) <= max_r) {
                                    return true;
                                }
                            }
                            return false;
                        };

                        auto key = std::make_tuple(net_name, seg->layer, ref_layer);
                        EdgeAccum* acc = nullptr;
                        bool evaluated_this_seg = false;

                        for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
                            const double u0 = uniq[k];
                            const double u1 = uniq[k + 1];
                            if ((u1 - u0) * seg_len <= kEpsUm) continue;
                            const Vec2 pm = seg->start_um + d * (0.5 * (u0 + u1));
                            const std::string cov_net = ridx.find_covering_net(pm);
                            if (cov_net.empty()) continue;  // Over void: reference_splits reports voids.

                            evaluated_this_seg = true;
                            if (!acc) {
                                acc = &plane_accum[key];
                                if (acc->net_role_evidence.empty()) {
                                    acc->net_role_evidence = role_ev;
                                    acc->reference_layer = ref_layer;
                                    acc->reference_height_um = h_um;
                                    acc->limit_h = options.plane_edge_limit_h;
                                    acc->limit_um = limit_um;
                                }
                            }
                            const Vec2 sa = seg->start_um + d * u0;
                            const Vec2 sb = seg->start_um + d * u1;
                            const double sub_len = (u1 - u0) * seg_len;
                            acc->total_checked_um += sub_len;

                            Box qbox;
                            qbox.add(sa);
                            qbox.add(sb);
                            qbox = qbox.inflated(query_r);

                            std::vector<std::pair<double, double>> ivs;
                            ridx.boundary_edges.query(qbox, [&](const EdgeSpatialIndex::Edge& e) {
                                if (e.net_name != cov_net) return;
                                if (is_own_antipad_edge(e)) return;
                                const auto iv = segment_capsule_interval(sa, sb, e.a, e.b, query_r);
                                if (!iv) return;
                                ivs.push_back(*iv);
                                const auto cp = closest_points_segments(sa, sb, e.a, e.b);
                                const double edge_d = std::max(0.0, cp.dist_um - half_w);
                                if (edge_d < acc->min_dist_um) {
                                    acc->min_dist_um = edge_d;
                                    acc->worst_width_um = seg->width_um;
                                    acc->worst_pos_um = cp.on_ab;
                                    acc->worst_edge_pos_um = cp.on_ce;
                                    acc->reference_net = cov_net;
                                }
                            });
                            if (!ivs.empty()) {
                                acc->length_below_um += merge_interval_length(ivs) * sub_len;
                            }
                        }
                        if (evaluated_this_seg) ++plane_eval_count;
                    }
                    if (!any_ref_candidate) {
                        ++plane_unavail_count;
                        push_unique(report.unavailable_reasons,
                                    "No filled reference copper polygon on layer adjacent to '" + seg->layer + "'.");
                    }
                }

                // --- 1b. Board-edge check ---
                if (run_board_edge) {
                    if (board_edge_index.edges.empty()) {
                        ++board_unavail_count;
                        push_unique(report.unavailable_reasons,
                                    "Board has no readable Edge.Cuts outline for board-edge distance check.");
                    } else {
                        // Select nearest adjacent reference layer with known dielectric height H.
                        // Prefer adjacent layers that have reference fill or Power kind.
                        std::optional<double> best_h;
                        std::string best_ref_layer;
                        auto try_layers = [&](bool require_ref_or_power) {
                            for (const auto& rl : adj_layers) {
                                const auto* li = pcb.find_layer(rl);
                                const bool has_fill = ref_index_by_layer.count(rl) &&
                                                      !ref_index_by_layer.at(rl).polys.empty();
                                const bool is_pwr = li && li->kind == KiCadLayerKind::Power;
                                if (require_ref_or_power && !has_fill && !is_pwr) continue;
                                const auto h_opt = dielectric_height_um(pcb.stackup, seg->layer, rl);
                                if (!h_opt) continue;
                                if (!best_h || *h_opt < *best_h) {
                                    best_h = *h_opt;
                                    best_ref_layer = rl;
                                }
                            }
                        };
                        try_layers(true);
                        if (!best_h) try_layers(false);

                        if (!best_h) {
                            ++board_unavail_count;
                            push_unique(report.unavailable_reasons,
                                        "Dielectric height above the reference plane for '" + seg->layer +
                                            "' is missing from the stackup.");
                        } else {
                            ++board_eval_count;
                            const double h_um = *best_h;
                            const double limit_um = options.board_edge_limit_h * h_um;
                            const double query_r = limit_um + half_w;

                            auto key = std::make_pair(net_name, seg->layer);
                            auto& acc = board_accum[key];
                            if (acc.net_role_evidence.empty()) {
                                acc.net_role_evidence = role_ev;
                                acc.reference_layer = best_ref_layer;
                                acc.reference_height_um = h_um;
                                acc.limit_h = options.board_edge_limit_h;
                                acc.limit_um = limit_um;
                            }
                            acc.total_checked_um += seg_len;

                            Box qbox;
                            qbox.add(seg->start_um);
                            qbox.add(seg->end_um);
                            qbox = qbox.inflated(query_r);

                            std::vector<std::pair<double, double>> ivs;
                            board_edge_index.query(qbox, [&](const EdgeSpatialIndex::Edge& e) {
                                const auto iv =
                                    segment_capsule_interval(seg->start_um, seg->end_um, e.a, e.b, query_r);
                                if (!iv) return;
                                ivs.push_back(*iv);
                                const auto cp = closest_points_segments(seg->start_um, seg->end_um, e.a, e.b);
                                const double edge_d = std::max(0.0, cp.dist_um - half_w);
                                if (edge_d < acc.min_dist_um) {
                                    acc.min_dist_um = edge_d;
                                    acc.worst_width_um = seg->width_um;
                                    acc.worst_pos_um = cp.on_ab;
                                    acc.worst_edge_pos_um = cp.on_ce;
                                }
                            });
                            if (!ivs.empty()) {
                                acc.length_below_um += merge_interval_length(ivs) * seg_len;
                            }
                        }
                    }
                }
            }
        }

        const std::string plane_src = plane_edge_source_text(options);
        for (const auto& [key, acc] : plane_accum) {
            if (acc.length_below_um < options.min_length_um || !std::isfinite(acc.min_dist_um)) continue;
            SignalEdgeFinding f;
            f.kind = SignalEdgeKind::PlaneEdge;
            f.net_name = std::get<0>(key);
            f.net_role_evidence = acc.net_role_evidence;
            f.signal_layer = std::get<1>(key);
            f.reference_layer = std::get<2>(key);
            f.reference_net = acc.reference_net;
            f.length_below_limit_um = acc.length_below_um;
            f.total_checked_length_um = acc.total_checked_um;
            f.min_distance_um = acc.min_dist_um;
            f.reference_height_um = acc.reference_height_um;
            f.min_distance_h = acc.min_dist_um / acc.reference_height_um;
            f.length_below_limit_h = acc.length_below_um / acc.reference_height_um;
            f.limit_h = acc.limit_h;
            f.limit_um = acc.limit_um;
            f.track_width_um = acc.worst_width_um;
            f.min_distance_w = (acc.worst_width_um > kEpsUm) ? (acc.min_dist_um / acc.worst_width_um) : 0.0;
            f.sierra_3w_limit_um = 3.0 * acc.worst_width_um;
            f.worst_pos_um = acc.worst_pos_um;
            f.worst_edge_pos_um = acc.worst_edge_pos_um;
            f.limit_source = plane_src;
            f.reason = "Fast net '" + f.net_name + "' on " + f.signal_layer + " runs " +
                       format_num(f.length_below_limit_um / 1000.0, 3) + " mm (" +
                       format_num(f.length_below_limit_h, 2) + " H) closer than " +
                       format_num(f.limit_h, 2) + " H (" + format_num(f.limit_um / 1000.0, 3) +
                       " mm) to the reference copper edge on " + f.reference_layer +
                       " (minimum " + format_num(f.min_distance_h, 2) + " H / " +
                       format_num(f.min_distance_um / 1000.0, 3) + " mm; H = " +
                       format_num(f.reference_height_um / 1000.0, 3) + " mm). Source: " + f.limit_source + ".";
            report.edge_findings.push_back(std::move(f));
        }

        const std::string board_src = board_edge_source_text(options);
        for (const auto& [key, acc] : board_accum) {
            if (acc.length_below_um < options.min_length_um || !std::isfinite(acc.min_dist_um)) continue;
            SignalEdgeFinding f;
            f.kind = SignalEdgeKind::BoardEdge;
            f.net_name = key.first;
            f.net_role_evidence = acc.net_role_evidence;
            f.signal_layer = key.second;
            f.reference_layer = acc.reference_layer;
            f.length_below_limit_um = acc.length_below_um;
            f.total_checked_length_um = acc.total_checked_um;
            f.min_distance_um = acc.min_dist_um;
            f.reference_height_um = acc.reference_height_um;
            f.min_distance_h = acc.min_dist_um / acc.reference_height_um;
            f.length_below_limit_h = acc.length_below_um / acc.reference_height_um;
            f.limit_h = acc.limit_h;
            f.limit_um = acc.limit_um;
            f.track_width_um = acc.worst_width_um;
            f.min_distance_w = (acc.worst_width_um > kEpsUm) ? (acc.min_dist_um / acc.worst_width_um) : 0.0;
            f.sierra_3w_limit_um = 3.0 * acc.worst_width_um;
            f.worst_pos_um = acc.worst_pos_um;
            f.worst_edge_pos_um = acc.worst_edge_pos_um;
            f.limit_source = board_src;
            f.reason = "Fast net '" + f.net_name + "' on " + f.signal_layer + " runs " +
                       format_num(f.length_below_limit_um / 1000.0, 3) + " mm (" +
                       format_num(f.length_below_limit_h, 2) + " H) closer than " +
                       format_num(f.limit_h, 2) + " H (" + format_num(f.limit_um / 1000.0, 3) +
                       " mm) to the board edge (minimum " + format_num(f.min_distance_h, 2) + " H / " +
                       format_num(f.min_distance_um / 1000.0, 3) + " mm; H = " +
                       format_num(f.reference_height_um / 1000.0, 3) + " mm to " + f.reference_layer +
                       "). Source: " + f.limit_source + ".";
            report.edge_findings.push_back(std::move(f));
        }

        if (run_plane_edge) {
            if (routed_fast_nets.empty()) report.plane_edge_status = "not_run";
            else if (plane_eval_count == 0) report.plane_edge_status = "not_run";
            else if (plane_unavail_count > 0) report.plane_edge_status = "partial";
            else report.plane_edge_status = "complete";
        }
        if (run_board_edge) {
            if (routed_fast_nets.empty()) report.board_edge_status = "not_run";
            else if (board_eval_count == 0) report.board_edge_status = "not_run";
            else if (board_unavail_count > 0 || !skipped_outline_shapes.empty()) report.board_edge_status = "partial";
            else report.board_edge_status = "complete";
        }
    }

    // -----------------------------------------------------------------------
    // Part 2: Signals that cross a foreign functional region
    // -----------------------------------------------------------------------
    if (options.check_foreign_regions) {
        std::map<std::string, std::vector<const KiCadFootprint*>> fps_by_ref;
        for (const auto& fp : pcb.footprints) {
            if (!fp.reference.empty() && !fp.dnp) fps_by_ref[fp.reference].push_back(&fp);
        }

        struct SpatialRegion {
            std::string name;
            RegionKind kind = RegionKind::Digital;
            RegionSource source = RegionSource::NetlistCluster;
            std::vector<Vec2> hull;
            Box bbox;
            bool ccw = true;
            std::set<std::string> member_nets;
        };
        std::vector<SpatialRegion> spatial_regions;
        std::map<std::string, std::set<RegionKind>> net_pin_region_kinds;

        for (const auto& reg : region_rep.regions) {
            if (!is_concrete_region_kind(reg.kind)) continue;
            if (!options.include_inferred_regions && reg.source == RegionSource::NetlistCluster) continue;
            std::vector<Vec2> pts;
            std::set<std::string> member_nets;
            for (const auto& ref : reg.member_refs) {
                const auto it = fps_by_ref.find(ref);
                if (it == fps_by_ref.end()) continue;
                for (const KiCadFootprint* fp : it->second) {
                    if (std::isfinite(fp->position_um.x) && std::isfinite(fp->position_um.y)) {
                        pts.push_back(fp->position_um);
                    }
                    for (const auto& pad : fp->pads) {
                        if (!pad.net_name.empty()) {
                            member_nets.insert(pad.net_name);
                            net_pin_region_kinds[pad.net_name].insert(reg.kind);
                        }
                        if (pad.pad_type == "np_thru_hole") continue;
                        const Box pb = pad.copper_shape_world().bbox();
                        if (!pb.empty()) {
                            pts.push_back({pb.x0, pb.y0});
                            pts.push_back({pb.x1, pb.y0});
                            pts.push_back({pb.x1, pb.y1});
                            pts.push_back({pb.x0, pb.y1});
                        }
                    }
                }
            }
            auto hull = convex_hull(std::move(pts));
            if (hull.size() < 3 || polygon_abs_area_um2(hull) < 1000.0) continue;
            double signed2 = 0.0;
            for (std::size_t i = 0; i < hull.size(); ++i) {
                signed2 += cross(hull[i] - hull[0], hull[(i + 1) % hull.size()] - hull[0]);
            }
            SpatialRegion sr;
            sr.name = reg.name;
            sr.kind = reg.kind;
            sr.source = reg.source;
            sr.hull = std::move(hull);
            sr.ccw = (signed2 >= 0.0);
            for (Vec2 p : sr.hull) sr.bbox.add(p);
            sr.member_nets = std::move(member_nets);
            spatial_regions.push_back(std::move(sr));
        }

        report.regions_with_geometry = static_cast<int>(spatial_regions.size());

        if (spatial_regions.empty()) {
            report.foreign_region_status = "not_run";
        } else {
            report.foreign_region_status = "complete";

            std::map<std::string, RegionNetRole> role_by_net;
            for (const auto& nc : region_rep.nets) {
                if (!nc.net_name.empty()) role_by_net[nc.net_name] = nc.role;
            }

            for (const auto& [net_name, segs] : segs_by_net) {
                if (segs.empty()) continue;
                const auto rit = role_by_net.find(net_name);
                const RegionNetRole role = (rit != role_by_net.end()) ? rit->second : RegionNetRole::DigitalSignal;
                if (role == RegionNetRole::GroundRail) continue;

                RegionKind net_kind = RegionKind::Digital;
                if (role == RegionNetRole::SwitchingNode || role == RegionNetRole::PowerRail) {
                    net_kind = RegionKind::Power;
                } else if (role == RegionNetRole::AnalogOrRf) {
                    net_kind = RegionKind::AnalogRf;
                } else if (role == RegionNetRole::ClockOrHighSpeed) {
                    net_kind = RegionKind::Digital;
                } else {
                    const auto pit = net_pin_region_kinds.find(net_name);
                    if (pit != net_pin_region_kinds.end() && pit->second.size() == 1) {
                        net_kind = *pit->second.begin();
                    } else {
                        net_kind = RegionKind::Digital;
                    }
                }

                double total_net_len = 0.0;
                for (const KiCadSegment* s : segs) total_net_len += s->length_um();
                if (total_net_len <= kEpsUm) continue;
                ++report.nets_checked_for_regions;

                for (const auto& sr : spatial_regions) {
                    if (sr.kind == net_kind) continue;
                    if (sr.member_nets.count(net_name)) continue;

                    double inside_len = 0.0;
                    double best_sub_len = -1.0;
                    Vec2 best_a{}, best_b{};
                    std::vector<std::string> layers;

                    for (const KiCadSegment* seg : segs) {
                        const double slen = seg->length_um();
                        if (slen <= kEpsUm) continue;
                        Box sb;
                        sb.add(seg->start_um);
                        sb.add(seg->end_um);
                        if (sb.x1 < sr.bbox.x0 || sb.x0 > sr.bbox.x1 ||
                            sb.y1 < sr.bbox.y0 || sb.y0 > sr.bbox.y1) {
                            continue;
                        }
                        const auto iv = clip_segment_convex_polygon(seg->start_um, seg->end_um, sr.hull, sr.ccw);
                        if (!iv) continue;
                        const double sub_len = (iv->second - iv->first) * slen;
                        if (sub_len <= kEpsUm) continue;
                        inside_len += sub_len;
                        push_unique(layers, seg->layer);
                        if (sub_len > best_sub_len) {
                            best_sub_len = sub_len;
                            const Vec2 d = seg->end_um - seg->start_um;
                            best_a = seg->start_um + d * iv->first;
                            best_b = seg->start_um + d * iv->second;
                        }
                    }

                    if (inside_len < options.min_length_um) continue;
                    std::sort(layers.begin(), layers.end());

                    ForeignRegionFinding f;
                    f.net_name = net_name;
                    f.net_kind = region_kind_name(net_kind);
                    f.net_role = region_net_role_name(role);
                    f.region_name = sr.name;
                    f.region_kind = region_kind_name(sr.kind);
                    f.region_source = region_source_name(sr.source);
                    f.layers = std::move(layers);
                    f.length_inside_um = inside_len;
                    f.total_net_length_um = total_net_len;
                    f.sample_pos_um = (best_a + best_b) * 0.5;
                    f.sample_end_um = best_b;
                    f.limit_source = kForeignRegionSource;
                    f.reason = "Net '" + f.net_name + "' (" + f.net_kind + ") runs " +
                               format_num(f.length_inside_um / 1000.0, 3) + " mm inside " +
                               f.region_kind + " region '" + f.region_name +
                               "' without a pin in that region. This crossing is a review point and not an error.";
                    report.foreign_region_findings.push_back(std::move(f));
                }
            }
        }
    }

    std::sort(report.unavailable_reasons.begin(), report.unavailable_reasons.end());
    std::sort(report.edge_findings.begin(), report.edge_findings.end(),
              [](const SignalEdgeFinding& a, const SignalEdgeFinding& b) {
                  return std::tie(a.kind, a.net_name, a.signal_layer, a.reference_layer) <
                         std::tie(b.kind, b.net_name, b.signal_layer, b.reference_layer);
              });
    std::sort(report.foreign_region_findings.begin(), report.foreign_region_findings.end(),
              [](const ForeignRegionFinding& a, const ForeignRegionFinding& b) {
                  return std::tie(a.net_name, a.region_name) < std::tie(b.net_name, b.region_name);
              });

    return report;
}

std::string format_signal_boundary_audit_json(const SignalBoundaryAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "    \"plane_edge_status\": " << json_escape(report.plane_edge_status) << ",\n";
    o << "    \"board_edge_status\": " << json_escape(report.board_edge_status) << ",\n";
    o << "    \"foreign_region_status\": " << json_escape(report.foreign_region_status) << ",\n";
    o << "    \"plane_edge_limit_h\": " << json_num(report.plane_edge_limit_h, 3) << ",\n";
    o << "    \"board_edge_limit_h\": " << json_num(report.board_edge_limit_h, 3) << ",\n";
    o << "    \"fast_nets_checked\": " << report.fast_nets_checked << ",\n";
    o << "    \"nets_checked_for_regions\": " << report.nets_checked_for_regions << ",\n";
    o << "    \"regions_with_geometry\": " << report.regions_with_geometry << ",\n";
    o << "    \"unavailable_reasons\": [";
    for (std::size_t i = 0; i < report.unavailable_reasons.size(); ++i) {
        if (i) o << ",";
        o << json_escape(report.unavailable_reasons[i]);
    }
    o << "],\n";
    o << "    \"edge_findings\": [";
    for (std::size_t i = 0; i < report.edge_findings.size(); ++i) {
        const auto& f = report.edge_findings[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"code\":" << json_escape(signal_edge_code_name(f.kind)) << ","
          << "\"net\":" << json_escape(f.net_name) << ","
          << "\"net_role_evidence\":" << json_escape(f.net_role_evidence) << ","
          << "\"signal_layer\":" << json_escape(f.signal_layer) << ","
          << "\"reference_layer\":" << json_escape(f.reference_layer) << ","
          << "\"reference_net\":" << (f.reference_net.empty() ? "null" : json_escape(f.reference_net)) << ","
          << "\"length_below_limit_mm\":" << json_num(f.length_below_limit_um / 1000.0, 4) << ","
          << "\"length_below_limit_h\":" << json_num(f.length_below_limit_h, 3) << ","
          << "\"total_checked_length_mm\":" << json_num(f.total_checked_length_um / 1000.0, 4) << ","
          << "\"min_distance_mm\":" << json_num(f.min_distance_um / 1000.0, 4) << ","
          << "\"min_distance_h\":" << json_num(f.min_distance_h, 3) << ","
          << "\"min_distance_w\":" << json_num(f.min_distance_w, 3) << ","
          << "\"reference_height_mm\":" << json_num(f.reference_height_um / 1000.0, 4) << ","
          << "\"limit_h\":" << json_num(f.limit_h, 3) << ","
          << "\"limit_mm\":" << json_num(f.limit_um / 1000.0, 4) << ","
          << "\"track_width_mm\":" << json_num(f.track_width_um / 1000.0, 4) << ","
          << "\"sierra_3w_limit_mm\":" << json_num(f.sierra_3w_limit_um / 1000.0, 4) << ","
          << "\"pos_mm\":[" << json_num(f.worst_pos_um.x / 1000.0, 4) << ","
          << json_num(f.worst_pos_um.y / 1000.0, 4) << "],"
          << "\"edge_pos_mm\":[" << json_num(f.worst_edge_pos_um.x / 1000.0, 4) << ","
          << json_num(f.worst_edge_pos_um.y / 1000.0, 4) << "],"
          << "\"limit_source\":" << json_escape(f.limit_source) << ","
          << "\"reason\":" << json_escape(f.reason)
          << "}";
    }
    if (!report.edge_findings.empty()) o << "\n    ";
    o << "],\n";
    o << "    \"foreign_region_findings\": [";
    for (std::size_t i = 0; i < report.foreign_region_findings.size(); ++i) {
        const auto& f = report.foreign_region_findings[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"code\":" << json_escape(foreign_region_code_name()) << ","
          << "\"net\":" << json_escape(f.net_name) << ","
          << "\"net_kind\":" << json_escape(f.net_kind) << ","
          << "\"net_role\":" << json_escape(f.net_role) << ","
          << "\"region_name\":" << json_escape(f.region_name) << ","
          << "\"region_kind\":" << json_escape(f.region_kind) << ","
          << "\"region_source\":" << json_escape(f.region_source) << ","
          << "\"layers\":[";
        for (std::size_t li = 0; li < f.layers.size(); ++li) {
            if (li) o << ",";
            o << json_escape(f.layers[li]);
        }
        o << "],"
          << "\"length_inside_mm\":" << json_num(f.length_inside_um / 1000.0, 4) << ","
          << "\"total_net_length_mm\":" << json_num(f.total_net_length_um / 1000.0, 4) << ","
          << "\"pos_mm\":[" << json_num(f.sample_pos_um.x / 1000.0, 4) << ","
          << json_num(f.sample_pos_um.y / 1000.0, 4) << "],"
          << "\"end_mm\":[" << json_num(f.sample_end_um.x / 1000.0, 4) << ","
          << json_num(f.sample_end_um.y / 1000.0, 4) << "],"
          << "\"review_only\":true,"
          << "\"limit_source\":" << json_escape(f.limit_source) << ","
          << "\"reason\":" << json_escape(f.reason)
          << "}";
    }
    if (!report.foreign_region_findings.empty()) o << "\n    ";
    o << "]\n  }";
    return o.str();
}

}  // namespace kr
