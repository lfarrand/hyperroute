// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/commutation_loop.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

#include "kr/board_audit.hpp"
#include "kr/finding_witness.hpp"
#include "kr/region_infer.hpp"
#include "kr/teardrops.hpp"
#include "strict_json.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMu0NhPerMm = 4.0 * kPi * 1e-1;  // 1.2566370614359173 nH/mm
constexpr double kConnectTolUm = 2.0;
constexpr double kGeomEps = 1e-9;

// 8-point Gauss-Legendre nodes and weights mapped to [0, 1].
constexpr std::array<double, 8> kGlX = {
    0.019855071751231884, 0.10166676129318663, 0.23723379504183550, 0.40828267875217510,
    0.59171732124782490,  0.76276620495816450, 0.89833323870681340, 0.98014492824876810,
};
constexpr std::array<double, 8> kGlW = {
    0.050614268145188130, 0.11119051722668723, 0.15685332293894364, 0.18134189168918100,
    0.18134189168918100,  0.15685332293894364, 0.11119051722668723, 0.050614268145188130,
};

// ---------------------------------------------------------------------------
// Deterministic JSON & HTML formatting helpers
// ---------------------------------------------------------------------------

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

std::string json_opt_num(const std::optional<double>& v, int prec) {
    if (!v.has_value() || !std::isfinite(*v)) return "null";
    return fmt_fixed(*v, prec);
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

std::string html_opt_num(const std::optional<double>& v, int prec, std::string_view suffix = {}) {
    if (!v.has_value() || !std::isfinite(*v)) return "-";
    return fmt_fixed(*v, prec) + std::string(suffix);
}

// ---------------------------------------------------------------------------
// 3D Vector & Geometry helpers
// ---------------------------------------------------------------------------

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator*(const Vec3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot3(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double norm3(const Vec3& a) { return std::sqrt(dot3(a, a)); }

double x_ln_x(double x) {
    return (x > 1e-12) ? (x * std::log(x)) : 0.0;
}

// Exact analytical mutual partial inductance of two collinear filaments of lengths l1, l2
// with signed direction dot product sign_dir in {+1, -1} and non-negative gap >= 0.
double collinear_mutual_nh(double l1, double l2, double gap, double sign_dir) {
    const double term = x_ln_x(l1 + l2 + gap) - x_ln_x(l1 + gap) - x_ln_x(l2 + gap) + x_ln_x(gap);
    return sign_dir * (kMu0NhPerMm / (4.0 * kPi)) * term;
}

bool zone_is_teardrop_local(const KiCadPcb& pcb, const KiCadZone& z) {
    if (z.name == "$teardrop_padvia$") return true;
    if (z.top_level_index > 0 && z.top_level_index < pcb.root.size()) {
        const auto& znode = pcb.root.items[z.top_level_index];
        if (const auto* attr = znode.find("attr"); attr && attr->find("teardrop")) return true;
    }
    return false;
}

// Compute signed polygon area in mm^2 using shoelace formula (input points in um).
double polygon_area_mm2(const std::vector<Vec2>& pts_um) {
    if (pts_um.size() < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < pts_um.size(); ++i) {
        const Vec2& a = pts_um[i];
        const Vec2& b = pts_um[(i + 1) % pts_um.size()];
        area2 += a.x * b.y - b.x * a.y;
    }
    return std::abs(area2) * 0.5 * 1e-6;
}

// Check if point lies inside or on the boundary of a filled polygon (within tol_um).
bool point_in_or_on_polygon(Vec2 p, const Shape& poly_shape, double tol_um) {
    if (point_in_shape(p, poly_shape)) return true;
    return dist_point_shape(p, poly_shape) <= tol_um;
}

// Check if straight segment (a, b) lies wholly inside a filled polygon (edge-crossing + sample check).
bool segment_inside_polygon(Vec2 a, Vec2 b, const std::vector<Vec2>& poly_pts, const Shape& poly_shape) {
    if (poly_pts.size() < 3) return false;
    if (!point_in_or_on_polygon(a, poly_shape, kConnectTolUm) ||
        !point_in_or_on_polygon(b, poly_shape, kConnectTolUm)) {
        return false;
    }
    const double len = norm(b - a);
    if (len <= kConnectTolUm) return true;

    // Sample interior points along the chord; every sample must lie inside the polygon.
    const int samples = std::clamp(static_cast<int>(std::ceil(len / 250.0)), 4, 32);
    for (int k = 1; k < samples; ++k) {
        const double t = static_cast<double>(k) / static_cast<double>(samples);
        const Vec2 q = a + (b - a) * t;
        if (!point_in_or_on_polygon(q, poly_shape, kConnectTolUm)) return false;
    }

    // Reject proper boundary crossings (strictly interior to both segments).
    const Vec2 dir = b - a;
    const std::size_t n = poly_pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 c = poly_pts[i];
        const Vec2 d = poly_pts[(i + 1) % n];
        const Vec2 e = d - c;
        const double denom = cross(dir, e);
        if (std::abs(denom) <= 1e-9) continue;
        const double t = cross(c - a, e) / denom;
        const double u = cross(c - a, dir) / denom;
        if (t > 1e-4 && t < 1.0 - 1e-4 && u > 1e-4 && u < 1.0 - 1e-4) {
            return false;
        }
    }
    return true;
}

// Estimate local pour sheet width perpendicular to chord (a, b) at its midpoint.
double estimate_pour_local_width_um(const std::vector<Vec2>& poly_pts, Vec2 a, Vec2 b, double fallback_um) {
    const Vec2 ab = b - a;
    const double len = norm(ab);
    if (len <= 1e-6 || poly_pts.size() < 3) return std::max(fallback_um, 200.0);
    const Vec2 mid = (a + b) * 0.5;
    const Vec2 nrm{-ab.y / len, ab.x / len};

    double pos_hit = std::numeric_limits<double>::infinity();
    double neg_hit = std::numeric_limits<double>::infinity();
    const std::size_t n = poly_pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 c = poly_pts[i];
        const Vec2 d = poly_pts[(i + 1) % n];
        const Vec2 e = d - c;
        const double denom = cross(nrm, e);
        if (std::abs(denom) <= 1e-9) continue;
        const double s = cross(c - mid, e) / denom;
        const double u = cross(c - mid, nrm) / denom;
        if (u < -1e-6 || u > 1.0 + 1e-6) continue;
        if (s > 1e-6) pos_hit = std::min(pos_hit, s);
        if (s < -1e-6) neg_hit = std::min(neg_hit, -s);
    }
    if (std::isfinite(pos_hit) && std::isfinite(neg_hit)) {
        const double span = pos_hit + neg_hit;
        // Clamp to a realistic effective AC current-spreading width (cannot exceed length + 4 mm).
        return std::clamp(span, std::max(fallback_um, 200.0), std::max(len + 4000.0, 2000.0));
    }
    return std::max(fallback_um, 500.0);
}

// Compute vertical height in um between two copper layers from KiCadStackup::dielectrics_between.
// Returns (height_um, source_string).
std::pair<std::optional<double>, std::string> stackup_height_between_um(
    const KiCadPcb& pcb,
    std::string_view layer_a,
    std::string_view layer_b,
    double default_cu_um) {
    if (layer_a == layer_b) return {0.0, "same_layer"};
    const auto plies = pcb.stackup.dielectrics_between(layer_a, layer_b);
    if (!plies.empty()) {
        double sum_um = 0.0;
        bool all_present = true;
        for (const StackupDielectricLayer* ply : plies) {
            if (!ply || !ply->thickness_um.has_value() || *ply->thickness_um <= 0.0) {
                all_present = false;
                break;
            }
            sum_um += *ply->thickness_um;
        }
        if (all_present && sum_um > 0.0) {
            // Add thickness of any intermediate copper layers strictly between layer_a and layer_b.
            const auto* ca = pcb.stackup.find_copper(layer_a);
            const auto* cb = pcb.stackup.find_copper(layer_b);
            if (ca && cb) {
                const int lo = std::min(ca->copper_order, cb->copper_order);
                const int hi = std::max(ca->copper_order, cb->copper_order);
                for (const auto& cu : pcb.stackup.copper_layers) {
                    if (cu.copper_order > lo && cu.copper_order < hi) {
                        sum_um += cu.thickness_um.value_or(default_cu_um);
                    }
                }
            }
            return {sum_um, "stackup_dielectrics_between"};
        }
    }

    // Fallback for boards that specify total board_thickness_um across outer layers.
    const auto copper_names = pcb.copper_layer_names();
    if (pcb.stackup.board_thickness_um.has_value() && *pcb.stackup.board_thickness_um > 0.0 &&
        copper_names.size() >= 2) {
        const auto ita = std::find(copper_names.begin(), copper_names.end(), layer_a);
        const auto itb = std::find(copper_names.begin(), copper_names.end(), layer_b);
        if (ita != copper_names.end() && itb != copper_names.end()) {
            const double span_steps = static_cast<double>(std::abs(itb - ita));
            const double total_steps = static_cast<double>(copper_names.size() - 1);
            const double usable = std::max(50.0, *pcb.stackup.board_thickness_um - 2.0 * default_cu_um);
            return {usable * (span_steps / total_steps), "board_thickness_fallback"};
        }
    }
    return {std::nullopt, "unavailable"};
}

double copper_thickness_for_layer_mm(const KiCadPcb& pcb,
                                     std::string_view layer,
                                     double default_cu_um) {
    if (const auto* cu = pcb.stackup.find_copper(layer);
        cu && cu->thickness_um.has_value() && *cu->thickness_um > 0.0) {
        return *cu->thickness_um * 1e-3;
    }
    return std::max(default_cu_um, 1.0) * 1e-3;
}

double layer_z_coord_mm(const KiCadPcb& pcb, std::string_view layer, double default_cu_um) {
    const auto names = pcb.copper_layer_names();
    if (names.empty() || layer == names.front()) return 0.0;
    const auto [h_um, src] = stackup_height_between_um(pcb, names.front(), layer, default_cu_um);
    if (h_um.has_value()) return *h_um * 1e-3;
    const auto it = std::find(names.begin(), names.end(), layer);
    if (it != names.end()) {
        return static_cast<double>(it - names.begin()) * 0.4;
    }
    return 0.0;
}

// ---------------------------------------------------------------------------
// Stage 1: Minimum-Impedance Copper Path Extractor on a Single Net
// ---------------------------------------------------------------------------

struct CopperPathSegment {
    Vec2 start_um;
    Vec2 end_um;
    std::string layer;
    std::string to_layer;  // differs from layer for via edges
    double width_um = 500.0;
    double drill_um = 0.0;
    double via_size_um = 0.0;
    double via_height_mm = 0.0;
    std::string kind;  // "trace", "pour", "via"
};

struct CopperBranchPath {
    bool connected = false;
    Vec2 start_pad_um;
    Vec2 end_pad_um;
    std::string start_layer;
    std::string end_layer;
    std::vector<CopperPathSegment> segments;
    std::vector<std::string> notes;
    std::string failure_reason;
};

struct GraphNode {
    std::string layer;
    Vec2 pos_um;
};

struct GraphEdge {
    int to = -1;
    double cost = 0.0;
    double length_um = 0.0;
    double width_um = 500.0;
    double drill_um = 0.0;
    double via_size_um = 0.0;
    double via_height_mm = 0.0;
    std::string kind;  // "trace", "pour", "via"
};

// Build a deterministic copper connectivity + impedance graph on `net_name` and find the
// minimum-impedance AC path from any pad in `src_pads` to any pad in `dst_pads`.
CopperBranchPath trace_copper_branch(
    const KiCadPcb& pcb,
    const std::vector<KiCadSegment>& all_arc_segs,
    std::string_view net_name,
    const std::vector<const KiCadPad*>& src_pads,
    const std::vector<const KiCadPad*>& dst_pads,
    double default_cu_um,
    std::string_view preferred_return_layer = {}) {
    CopperBranchPath result;
    if (src_pads.empty() || dst_pads.empty()) {
        result.failure_reason = "missing source or target terminal pads on net " + std::string(net_name);
        return result;
    }

    // Collect all copper tracks & arcs on `net_name`.
    std::vector<KiCadSegment> net_segs;
    for (const auto& s : pcb.segments) {
        if (s.net_name == net_name) net_segs.push_back(s);
    }
    for (const auto& s : all_arc_segs) {
        if (s.net_name == net_name) net_segs.push_back(s);
    }

    // Collect all vias on `net_name`.
    std::vector<const KiCadVia*> net_vias;
    for (const auto& v : pcb.vias) {
        if (v.net_name == net_name) net_vias.push_back(&v);
    }

    // Collect filled zone polygons on `net_name` (excluding teardrops and keepouts).
    struct NetPour {
        std::string layer;
        double min_thickness_um = 200.0;
        const std::vector<Vec2>* pts_um = nullptr;
        Shape shape;
        Box bbox;
    };
    std::vector<NetPour> net_pours;
    bool saw_unrefilled_zone = false;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name != net_name || zone_is_teardrop_local(pcb, z)) continue;
        if (z.filled_polygons.empty()) {
            if (z.outline_um.size() >= 3) saw_unrefilled_zone = true;
            continue;
        }
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            NetPour np;
            np.layer = fp.layer;
            np.min_thickness_um = std::max(z.min_thickness_um, 150.0);
            np.pts_um = &fp.pts_um;
            np.shape = Shape::polygon(fp.pts_um);
            np.bbox = np.shape.bbox();
            net_pours.push_back(std::move(np));
        }
    }
    if (saw_unrefilled_zone) {
        result.notes.push_back("unrefilled_zone_ignored:" + std::string(net_name));
    }

    std::vector<GraphNode> nodes;
    std::vector<std::vector<GraphEdge>> adj;

    // Quantized (layer, x_nm, y_nm) deduplication map for canonical deterministic node IDs.
    std::map<std::tuple<std::string, long long, long long>, int> node_map;
    auto get_or_add_node = [&](const std::string& layer, Vec2 p) -> int {
        const long long qx = static_cast<long long>(std::llround(p.x * 2.0));  // 0.5 um grid
        const long long qy = static_cast<long long>(std::llround(p.y * 2.0));
        const auto key = std::make_tuple(layer, qx, qy);
        auto it = node_map.find(key);
        if (it != node_map.end()) return it->second;
        const int id = static_cast<int>(nodes.size());
        node_map.emplace(key, id);
        nodes.push_back({layer, p});
        adj.emplace_back();
        return id;
    };

    auto add_undirected_edge = [&](int u, int v, double cost, double len_um, double w_um,
                                   const std::string& kind, double drill_um = 0.0,
                                   double via_sz_um = 0.0, double via_h_mm = 0.0) {
        if (u == v) return;
        adj[static_cast<std::size_t>(u)].push_back(
            {v, cost, len_um, w_um, drill_um, via_sz_um, via_h_mm, kind});
        adj[static_cast<std::size_t>(v)].push_back(
            {u, cost, len_um, w_um, drill_um, via_sz_um, via_h_mm, kind});
    };

    // 1. Add pad nodes (source, target, and any intermediate pads on the same net).
    std::vector<int> src_nodes;
    std::vector<int> dst_nodes;
    std::set<int> dst_node_set;

    auto register_pad = [&](const KiCadPad* pad, bool is_src, bool is_dst) {
        std::vector<int> layer_nodes;
        for (const auto& l : pad->copper_layers) {
            const int id = get_or_add_node(l, pad->position_um);
            layer_nodes.push_back(id);
            if (is_src) src_nodes.push_back(id);
            if (is_dst) {
                dst_nodes.push_back(id);
                dst_node_set.insert(id);
            }
        }
        // Through-hole pad barrel connects its copper layers vertically.
        if (pad->pad_type == "thru_hole" && layer_nodes.size() >= 2) {
            for (std::size_t i = 0; i + 1 < layer_nodes.size(); ++i) {
                const int u = layer_nodes[i];
                const int v = layer_nodes[i + 1];
                const auto [h_um, h_src] = stackup_height_between_um(
                    pcb, nodes[static_cast<std::size_t>(u)].layer,
                    nodes[static_cast<std::size_t>(v)].layer, default_cu_um);
                const double h_mm = h_um.value_or(400.0) * 1e-3;
                const double cost = 0.5 + h_mm * 2.0;
                add_undirected_edge(u, v, cost, h_mm * 1000.0, std::max(pad->size_um.x, 300.0),
                                    "via", pad->drill_um, std::max(pad->size_um.x, pad->size_um.y), h_mm);
            }
        }
    };

    std::set<const KiCadPad*> src_set(src_pads.begin(), src_pads.end());
    std::set<const KiCadPad*> dst_set(dst_pads.begin(), dst_pads.end());
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name != net_name || pad.pad_type == "np_thru_hole") continue;
            register_pad(&pad, src_set.count(&pad) > 0, dst_set.count(&pad) > 0);
        }
    }

    // 2. Add via nodes & vertical barrel edges.
    for (const KiCadVia* via : net_vias) {
        std::vector<int> vnodes;
        for (const auto& l : via->span_layers) {
            vnodes.push_back(get_or_add_node(l, via->position_um));
        }
        for (std::size_t i = 0; i + 1 < vnodes.size(); ++i) {
            const int u = vnodes[i];
            const int v = vnodes[i + 1];
            const auto [h_um, h_src] = stackup_height_between_um(
                pcb, nodes[static_cast<std::size_t>(u)].layer,
                nodes[static_cast<std::size_t>(v)].layer, default_cu_um);
            const double h_mm = h_um.value_or(400.0) * 1e-3;
            // Realistic via transition impedance weight (prefers same-layer direct wide copper,
            // while allowing short return vias into a close In1.Cu reference plane).
            const double via_cost = 1.2 + h_mm * 3.5;
            add_undirected_edge(u, v, via_cost, h_mm * 1000.0, std::max(via->size_um, 250.0),
                                "via", via->drill_um, via->size_um, h_mm);
        }
    }

    // 3. Collect split parameters on every track segment (endpoints, segment intersections,
    //    touching pads, and touching vias).
    std::vector<std::vector<double>> seg_splits(net_segs.size());
    for (std::size_t i = 0; i < net_segs.size(); ++i) {
        seg_splits[i].push_back(0.0);
        seg_splits[i].push_back(1.0);
    }

    auto add_touch_split = [&](std::size_t si, Vec2 pt, double radius_um) {
        const auto& s = net_segs[si];
        const Vec2 ab = s.end_um - s.start_um;
        const double len2 = dot(ab, ab);
        if (len2 <= 1e-9) return;
        const double t = std::clamp(dot(pt - s.start_um, ab) / len2, 0.0, 1.0);
        const Vec2 closest = s.start_um + ab * t;
        if (norm(pt - closest) <= 0.5 * s.width_um + radius_um + kConnectTolUm) {
            seg_splits[si].push_back(t);
        }
    };

    // Segment-segment intersections on the same layer.
    for (std::size_t i = 0; i < net_segs.size(); ++i) {
        for (std::size_t j = i + 1; j < net_segs.size(); ++j) {
            if (net_segs[i].layer != net_segs[j].layer) continue;
            const auto& sa = net_segs[i];
            const auto& sb = net_segs[j];
            const Vec2 da = sa.end_um - sa.start_um;
            const Vec2 db = sb.end_um - sb.start_um;
            const double denom = cross(da, db);
            if (std::abs(denom) > 1e-9) {
                const double ta = cross(sb.start_um - sa.start_um, db) / denom;
                const double tb = cross(sb.start_um - sa.start_um, da) / denom;
                if (ta >= -1e-4 && ta <= 1.0 + 1e-4 && tb >= -1e-4 && tb <= 1.0 + 1e-4) {
                    seg_splits[i].push_back(std::clamp(ta, 0.0, 1.0));
                    seg_splits[j].push_back(std::clamp(tb, 0.0, 1.0));
                }
            }
            add_touch_split(i, sb.start_um, 0.5 * sb.width_um);
            add_touch_split(i, sb.end_um, 0.5 * sb.width_um);
            add_touch_split(j, sa.start_um, 0.5 * sa.width_um);
            add_touch_split(j, sa.end_um, 0.5 * sa.width_um);
        }
    }

    // Pad and via contacts on segments.
    for (std::size_t si = 0; si < net_segs.size(); ++si) {
        const auto& s = net_segs[si];
        for (const KiCadVia* via : net_vias) {
            if (via->spans_layer(s.layer)) add_touch_split(si, via->position_um, 0.5 * via->size_um);
        }
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.net_name != net_name || !pad.on_layer(s.layer)) continue;
                const double r_pad = 0.5 * std::max(pad.size_um.x, pad.size_um.y);
                add_touch_split(si, pad.position_um, r_pad);
            }
        }
    }

    // Emit subdivided track edges and zero-cost short jumpers from touching pads/vias.
    for (std::size_t si = 0; si < net_segs.size(); ++si) {
        auto& ts = seg_splits[si];
        std::sort(ts.begin(), ts.end());
        std::vector<double> uniq_ts;
        for (double t : ts) {
            if (uniq_ts.empty() || t - uniq_ts.back() > 1e-4) uniq_ts.push_back(t);
        }
        const auto& s = net_segs[si];
        const double eff_w = std::max(s.width_um, 50.0);
        for (std::size_t k = 0; k + 1 < uniq_ts.size(); ++k) {
            const Vec2 p0 = s.start_um + (s.end_um - s.start_um) * uniq_ts[k];
            const Vec2 p1 = s.start_um + (s.end_um - s.start_um) * uniq_ts[k + 1];
            const double len = norm(p1 - p0);
            if (len <= 1e-6) continue;
            const int u = get_or_add_node(s.layer, p0);
            const int v = get_or_add_node(s.layer, p1);
            const double cost = len / eff_w;
            add_undirected_edge(u, v, cost, len, s.width_um, "trace");
        }
    }

    // Link pad/via nodes directly to track nodes within their copper landing area.
    const std::size_t num_base_nodes = nodes.size();
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name != net_name || pad.pad_type == "np_thru_hole") continue;
            const Shape pshape = pad.copper_shape_world();
            const Box pbox = pshape.bbox().inflated(kConnectTolUm + 250.0);
            for (const auto& l : pad.copper_layers) {
                const int pnode = get_or_add_node(l, pad.position_um);
                for (std::size_t ni = 0; ni < num_base_nodes; ++ni) {
                    if (static_cast<int>(ni) == pnode || nodes[ni].layer != l) continue;
                    const Vec2 q = nodes[ni].pos_um;
                    if (q.x < pbox.x0 || q.x > pbox.x1 || q.y < pbox.y0 || q.y > pbox.y1) continue;
                    if (dist_point_shape(q, pshape) <= kConnectTolUm + 100.0) {
                        const double d = norm(q - pad.position_um);
                        const double w = std::max(std::min(pad.size_um.x, pad.size_um.y), 200.0);
                        add_undirected_edge(pnode, static_cast<int>(ni), d / std::max(w, 200.0), d, w, "trace");
                    }
                }
            }
        }
    }
    for (const KiCadVia* via : net_vias) {
        const double vr = 0.5 * via->size_um + kConnectTolUm;
        for (const auto& l : via->span_layers) {
            const int vnode = get_or_add_node(l, via->position_um);
            for (std::size_t ni = 0; ni < num_base_nodes; ++ni) {
                if (static_cast<int>(ni) == vnode || nodes[ni].layer != l) continue;
                const double d = norm(nodes[ni].pos_um - via->position_um);
                if (d <= vr + 100.0) {
                    add_undirected_edge(vnode, static_cast<int>(ni), d / std::max(via->size_um, 200.0),
                                        d, std::max(via->size_um, 200.0), "trace");
                }
            }
        }
    }

    // 4. Connect nodes touching filled zone polygons (pours / planes) via interior sheet chords
    //    and bounded visibility waypoints around cutouts/concavities.
    Box loop_roi;
    for (const KiCadPad* p : src_pads) loop_roi.add(p->position_um);
    for (const KiCadPad* p : dst_pads) loop_roi.add(p->position_um);
    loop_roi = loop_roi.inflated(15000.0);  // 15 mm halo around loop terminals

    for (const NetPour& pour : net_pours) {
        std::vector<int> pour_nodes;
        for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
            if (nodes[ni].layer != pour.layer) continue;
            const Vec2 q = nodes[ni].pos_um;
            if (q.x < pour.bbox.x0 - 200.0 || q.x > pour.bbox.x1 + 200.0 ||
                q.y < pour.bbox.y0 - 200.0 || q.y > pour.bbox.y1 + 200.0) {
                continue;
            }
            if (point_in_or_on_polygon(q, pour.shape, kConnectTolUm + 50.0)) {
                pour_nodes.push_back(static_cast<int>(ni));
            }
        }
        if (pour_nodes.size() < 2) continue;

        // First check direct interior chords between contact nodes.
        bool any_blocked = false;
        const bool is_pref_plane = (!preferred_return_layer.empty() && pour.layer == preferred_return_layer);
        const double plane_bonus = is_pref_plane ? 0.5 : 1.0;

        for (std::size_t i = 0; i < pour_nodes.size(); ++i) {
            for (std::size_t j = i + 1; j < pour_nodes.size(); ++j) {
                const int u = pour_nodes[i];
                const int v = pour_nodes[j];
                const Vec2 pu = nodes[static_cast<std::size_t>(u)].pos_um;
                const Vec2 pv = nodes[static_cast<std::size_t>(v)].pos_um;
                if (segment_inside_polygon(pu, pv, *pour.pts_um, pour.shape)) {
                    const double len = norm(pv - pu);
                    const double w_eff = estimate_pour_local_width_um(*pour.pts_um, pu, pv, pour.min_thickness_um);
                    add_undirected_edge(u, v, plane_bonus * (len / w_eff), len, w_eff, "pour");
                } else {
                    any_blocked = true;
                }
            }
        }

        // If any chord crosses outside the polygon (concave pour or slot cutout), add bounded
        // polygon-boundary waypoints inside loop_roi so Dijkstra finds the interior geodesic detour.
        if (any_blocked && pour.pts_um->size() >= 4) {
            std::vector<int> vis_nodes = pour_nodes;
            const std::size_t max_wp = 96;
            std::size_t added = 0;
            const auto& pts = *pour.pts_um;
            const std::size_t stride = std::max<std::size_t>(1, pts.size() / max_wp);
            for (std::size_t pi = 0; pi < pts.size() && added < max_wp; pi += stride) {
                const Vec2& vtx = pts[pi];
                if (vtx.x < loop_roi.x0 || vtx.x > loop_roi.x1 ||
                    vtx.y < loop_roi.y0 || vtx.y > loop_roi.y1) {
                    continue;
                }
                const int wid = get_or_add_node(pour.layer, vtx);
                if (std::find(vis_nodes.begin(), vis_nodes.end(), wid) == vis_nodes.end()) {
                    vis_nodes.push_back(wid);
                    ++added;
                }
            }
            for (std::size_t i = 0; i < vis_nodes.size(); ++i) {
                for (std::size_t j = i + 1; j < vis_nodes.size(); ++j) {
                    if (i < pour_nodes.size() && j < pour_nodes.size()) continue;
                    const int u = vis_nodes[i];
                    const int v = vis_nodes[j];
                    const Vec2 pu = nodes[static_cast<std::size_t>(u)].pos_um;
                    const Vec2 pv = nodes[static_cast<std::size_t>(v)].pos_um;
                    if (segment_inside_polygon(pu, pv, pts, pour.shape)) {
                        const double len = norm(pv - pu);
                        const double w_eff = estimate_pour_local_width_um(pts, pu, pv, pour.min_thickness_um);
                        add_undirected_edge(u, v, plane_bonus * (len / w_eff), len, w_eff, "pour");
                    }
                }
            }
        }
    }

    // 5. Deterministic Dijkstra from src_nodes to dst_nodes (tie-broken by cost, length, node id).
    struct State {
        double cost = 0.0;
        double len_um = 0.0;
        int node = -1;
        bool operator>(const State& o) const {
            if (std::abs(cost - o.cost) > 1e-12) return cost > o.cost;
            if (std::abs(len_um - o.len_um) > 1e-9) return len_um > o.len_um;
            return node > o.node;
        }
    };

    const std::size_t n_nodes = nodes.size();
    std::vector<double> best_cost(n_nodes, std::numeric_limits<double>::infinity());
    std::vector<double> best_len(n_nodes, std::numeric_limits<double>::infinity());
    std::vector<int> parent_node(n_nodes, -1);
    std::vector<GraphEdge> parent_edge(n_nodes);

    std::priority_queue<State, std::vector<State>, std::greater<State>> pq;
    std::sort(src_nodes.begin(), src_nodes.end());
    src_nodes.erase(std::unique(src_nodes.begin(), src_nodes.end()), src_nodes.end());
    for (int sn : src_nodes) {
        best_cost[static_cast<std::size_t>(sn)] = 0.0;
        best_len[static_cast<std::size_t>(sn)] = 0.0;
        pq.push({0.0, 0.0, sn});
    }

    int best_dst = -1;
    while (!pq.empty()) {
        const State cur = pq.top();
        pq.pop();
        const std::size_t u = static_cast<std::size_t>(cur.node);
        if (cur.cost > best_cost[u] + 1e-12) continue;
        if (dst_node_set.count(cur.node)) {
            best_dst = cur.node;
            break;
        }
        for (const GraphEdge& e : adj[u]) {
            const double nc = cur.cost + e.cost;
            const double nl = cur.len_um + e.length_um;
            const std::size_t v = static_cast<std::size_t>(e.to);
            if (nc + 1e-12 < best_cost[v] ||
                (std::abs(nc - best_cost[v]) <= 1e-12 && nl + 1e-9 < best_len[v])) {
                best_cost[v] = nc;
                best_len[v] = nl;
                parent_node[v] = cur.node;
                parent_edge[v] = e;
                pq.push({nc, nl, e.to});
            }
        }
    }

    if (best_dst < 0) {
        result.failure_reason = "no continuous copper path found on net " + std::string(net_name);
        return result;
    }

    // Reconstruct ordered path from source to best_dst.
    std::vector<int> path_nodes;
    for (int cur = best_dst; cur >= 0; cur = parent_node[static_cast<std::size_t>(cur)]) {
        path_nodes.push_back(cur);
    }
    std::reverse(path_nodes.begin(), path_nodes.end());

    result.connected = true;
    result.start_pad_um = nodes[static_cast<std::size_t>(path_nodes.front())].pos_um;
    result.end_pad_um = nodes[static_cast<std::size_t>(path_nodes.back())].pos_um;
    result.start_layer = nodes[static_cast<std::size_t>(path_nodes.front())].layer;
    result.end_layer = nodes[static_cast<std::size_t>(path_nodes.back())].layer;

    for (std::size_t k = 0; k + 1 < path_nodes.size(); ++k) {
        const int u = path_nodes[k];
        const int v = path_nodes[k + 1];
        const GraphEdge& pe = parent_edge[static_cast<std::size_t>(v)];
        CopperPathSegment seg;
        seg.start_um = nodes[static_cast<std::size_t>(u)].pos_um;
        seg.end_um = nodes[static_cast<std::size_t>(v)].pos_um;
        seg.layer = nodes[static_cast<std::size_t>(u)].layer;
        seg.to_layer = nodes[static_cast<std::size_t>(v)].layer;
        seg.width_um = pe.width_um;
        seg.drill_um = pe.drill_um;
        seg.via_size_um = pe.via_size_um;
        seg.via_height_mm = pe.via_height_mm;
        seg.kind = pe.kind;
        result.segments.push_back(std::move(seg));
    }
    return result;
}

// ---------------------------------------------------------------------------
// Reference plane detection & slot/void crossing analysis (links to item 191)
// ---------------------------------------------------------------------------

struct ReturnPlaneInfo {
    bool found = false;
    bool refilled = false;
    std::string layer;
    std::string net_name;
    std::optional<double> height_mm;
    std::string height_source = "unavailable";
    std::vector<Shape> filled_shapes;
    std::vector<const std::vector<Vec2>*> filled_polys;
    std::vector<Box> filled_bboxes;
};

ReturnPlaneInfo find_nearest_return_plane(const KiCadPcb& pcb,
                                          std::string_view forward_layer,
                                          std::string_view return_net,
                                          double default_cu_um) {
    ReturnPlaneInfo info;
    const auto copper_names = pcb.copper_layer_names();
    const auto fwd_it = std::find(copper_names.begin(), copper_names.end(), forward_layer);
    if (fwd_it == copper_names.end()) return info;

    // Order candidate copper layers by ascending physical distance from forward_layer.
    std::vector<std::pair<int, std::string>> candidates;
    const int fwd_idx = static_cast<int>(fwd_it - copper_names.begin());
    for (int i = 0; i < static_cast<int>(copper_names.size()); ++i) {
        if (i == fwd_idx) continue;
        candidates.emplace_back(std::abs(i - fwd_idx), copper_names[static_cast<std::size_t>(i)]);
    }
    std::sort(candidates.begin(), candidates.end());

    for (const auto& [dist_layers, cand_layer] : candidates) {
        (void)dist_layers;
        std::vector<Shape> shapes;
        std::vector<const std::vector<Vec2>*> polys;
        std::vector<Box> bboxes;
        for (const auto& z : pcb.zones) {
            if (z.is_keepout || z.net_name != return_net || zone_is_teardrop_local(pcb, z)) continue;
            for (const auto& fp : z.filled_polygons) {
                if (fp.layer != cand_layer || fp.pts_um.size() < 3) continue;
                Shape sh = Shape::polygon(fp.pts_um);
                bboxes.push_back(sh.bbox());
                shapes.push_back(std::move(sh));
                polys.push_back(&fp.pts_um);
            }
        }
        if (!shapes.empty()) {
            info.found = true;
            info.refilled = true;
            info.layer = cand_layer;
            info.net_name = std::string(return_net);
            const auto [h_um, h_src] = stackup_height_between_um(pcb, forward_layer, cand_layer, default_cu_um);
            if (h_um.has_value()) info.height_mm = *h_um * 1e-3;
            info.height_source = h_src;
            info.filled_shapes = std::move(shapes);
            info.filled_polys = std::move(polys);
            info.filled_bboxes = std::move(bboxes);
            return info;
        }
    }
    return info;
}

bool point_covered_by_plane(Vec2 p, const ReturnPlaneInfo& plane) {
    for (std::size_t i = 0; i < plane.filled_shapes.size(); ++i) {
        const Box& b = plane.filled_bboxes[i];
        if (p.x < b.x0 - 1.0 || p.x > b.x1 + 1.0 || p.y < b.y0 - 1.0 || p.y > b.y1 + 1.0) continue;
        if (point_in_shape(p, plane.filled_shapes[i])) return true;
    }
    return false;
}

// Compute planar shielded fraction and detect plane-void crossings + Item 191 antipad slot crossings.
void evaluate_plane_shielding_and_slots(
    const ReturnPlaneInfo& plane,
    const std::vector<CopperPathSegment>& forward_segs,
    const std::vector<std::string>& forward_seg_nets,
    const AntipadSliverAuditReport* antipad_report,
    double& out_shielded_fraction,
    std::vector<CommutationPlaneSlotCrossing>& out_crossings) {
    out_shielded_fraction = 0.0;
    out_crossings.clear();
    if (!plane.found) return;

    double total_planar_um = 0.0;
    double shielded_um = 0.0;

    // 1. Link directly to Item 191 merged_plane_antipad_slots on the active return plane.
    if (antipad_report) {
        for (const auto& slot : antipad_report->merged_plane_antipad_slots) {
            if (slot.reference_layer != plane.layer) continue;
            if (!plane.net_name.empty() && slot.reference_net != plane.net_name) continue;
            for (std::size_t si = 0; si < forward_segs.size(); ++si) {
                const auto& seg = forward_segs[si];
                if (seg.kind == "via") continue;
                const double dist = dist_segment_segment(seg.start_um, seg.end_um, slot.start_um, slot.end_um);
                const double hit_r = 0.5 * slot.slot_width_um + 0.5 * seg.width_um + 50.0;
                if (dist > hit_r) continue;

                // Estimate crossing location as midpoint of closest overlap or intersection.
                Vec2 cross_pt = (seg.start_um + seg.end_um) * 0.5;
                const Vec2 d1 = seg.end_um - seg.start_um;
                const Vec2 d2 = slot.end_um - slot.start_um;
                const double den = cross(d1, d2);
                if (std::abs(den) > 1e-6) {
                    const double t = std::clamp(cross(slot.start_um - seg.start_um, d2) / den, 0.0, 1.0);
                    cross_pt = seg.start_um + d1 * t;
                }
                const double d_end0 = norm(cross_pt - slot.start_um);
                const double d_end1 = norm(cross_pt - slot.end_um);
                const double min_end_mm = std::min(d_end0, d_end1) * 1e-3;
                const double detour_mm = 2.0 * min_end_mm + std::max(slot.slot_width_um * 1e-3, 0.25);

                CommutationPlaneSlotCrossing cr;
                cr.source = "item191_merged_plane_antipad_slot";
                cr.reference_layer = slot.reference_layer;
                cr.reference_net = slot.reference_net;
                cr.signal_net = forward_seg_nets[si];
                cr.signal_layer = seg.layer;
                cr.crossing_pos_um = cross_pt;
                cr.slot_start_um = slot.start_um;
                cr.slot_end_um = slot.end_um;
                cr.slot_length_mm = slot.slot_length_um * 1e-3;
                cr.slot_width_mm = slot.slot_width_um * 1e-3;
                cr.detour_length_mm = detour_mm;
                cr.hole_count = slot.hole_count;
                cr.reason = "Pulsed commutation path crosses item 191 merged antipad slot on " +
                            slot.reference_layer + " (" + std::to_string(slot.hole_count) + " holes, " +
                            fmt_fixed(cr.slot_length_mm, 2) + " mm long)";
                out_crossings.push_back(std::move(cr));
                break;  // One crossing finding per slot per loop
            }
        }
    }

    // 2. Sample forward segments over refilled plane polygons to measure exact shielded fraction
    //    and catch non-antipad plane splits / voids directly under the switching loop.
    for (std::size_t si = 0; si < forward_segs.size(); ++si) {
        const auto& seg = forward_segs[si];
        if (seg.kind == "via") continue;
        const double len_um = norm(seg.end_um - seg.start_um);
        if (len_um <= 1e-3) continue;
        total_planar_um += len_um;

        const int steps = std::clamp(static_cast<int>(std::ceil(len_um / 100.0)), 8, 128);
        const double step_um = len_um / static_cast<double>(steps);
        bool in_void = false;
        int void_start_k = 0;
        bool saw_covered_before = false;

        for (int k = 0; k < steps; ++k) {
            const double t = (static_cast<double>(k) + 0.5) / static_cast<double>(steps);
            const Vec2 p = seg.start_um + (seg.end_um - seg.start_um) * t;
            const bool cov = point_covered_by_plane(p, plane);
            if (cov) {
                shielded_um += step_um;
                if (in_void && saw_covered_before) {
                    const double t0 = static_cast<double>(void_start_k) / static_cast<double>(steps);
                    const double t1 = static_cast<double>(k) / static_cast<double>(steps);
                    const double gap_um = (t1 - t0) * len_um;
                    if (gap_um >= 150.0) {
                        const Vec2 p0 = seg.start_um + (seg.end_um - seg.start_um) * t0;
                        const Vec2 p1 = seg.start_um + (seg.end_um - seg.start_um) * t1;
                        const Vec2 mid = (p0 + p1) * 0.5;
                        // Avoid duplicating a slot already reported by Item 191 at the same point.
                        bool dup = false;
                        for (const auto& existing : out_crossings) {
                            if (dist_point_segment(mid, existing.slot_start_um, existing.slot_end_um) <=
                                std::max(existing.slot_width_mm * 1000.0, 500.0)) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) {
                            // Measure perpendicular extent of the plane void to estimate return detour.
                            const Vec2 dir = (seg.end_um - seg.start_um) * (1.0 / len_um);
                            const Vec2 perp{-dir.y, dir.x};
                            double ext_pos = 0.0;
                            double ext_neg = 0.0;
                            constexpr double kProbeStepUm = 250.0;
                            constexpr double kMaxProbeUm = 20000.0;
                            for (double d = kProbeStepUm; d <= kMaxProbeUm; d += kProbeStepUm) {
                                if (point_covered_by_plane(mid + perp * d, plane)) break;
                                ext_pos = d;
                            }
                            for (double d = kProbeStepUm; d <= kMaxProbeUm; d += kProbeStepUm) {
                                if (point_covered_by_plane(mid - perp * d, plane)) break;
                                ext_neg = d;
                            }
                            const double slot_len_um = ext_pos + ext_neg + 2.0 * kProbeStepUm;
                            const double min_end_mm = std::min(ext_pos, ext_neg) * 1e-3 + 0.25;
                            CommutationPlaneSlotCrossing cr;
                            cr.source = "refilled_plane_void";
                            cr.reference_layer = plane.layer;
                            cr.reference_net = plane.net_name;
                            cr.signal_net = forward_seg_nets[si];
                            cr.signal_layer = seg.layer;
                            cr.crossing_pos_um = mid;
                            cr.slot_start_um = mid - perp * (ext_neg + kProbeStepUm);
                            cr.slot_end_um = mid + perp * (ext_pos + kProbeStepUm);
                            cr.slot_length_mm = slot_len_um * 1e-3;
                            cr.slot_width_mm = gap_um * 1e-3;
                            cr.detour_length_mm = 2.0 * min_end_mm + cr.slot_width_mm;
                            cr.hole_count = 0;
                            cr.reason = "Pulsed commutation path crosses return-plane void on " + plane.layer +
                                        " (gap " + fmt_fixed(cr.slot_width_mm, 2) + " mm, span " +
                                        fmt_fixed(cr.slot_length_mm, 2) + " mm)";
                            out_crossings.push_back(std::move(cr));
                        }
                    }
                }
                in_void = false;
                saw_covered_before = true;
            } else if (!in_void) {
                in_void = true;
                void_start_k = k;
            }
        }
    }

    if (total_planar_um > 1e-6) {
        out_shielded_fraction = std::clamp(shielded_um / total_planar_um, 0.0, 1.0);
    }

    // Also discount shielded fraction if an Item 191 slot intersects the forward path directly
    // (covers unrefilled antipad-union detections).
    std::sort(out_crossings.begin(), out_crossings.end(),
              [](const CommutationPlaneSlotCrossing& a, const CommutationPlaneSlotCrossing& b) {
                  return std::tie(a.reference_layer, a.source, a.crossing_pos_um.x, a.crossing_pos_um.y) <
                         std::tie(b.reference_layer, b.source, b.crossing_pos_um.x, b.crossing_pos_um.y);
              });
}

// Determine whether a closed loop of 2D filament segments forms a clean 4-sided axis-aligned
// (or orthogonal) rectangle with uniform width, returning (a_mm, b_mm, w_mm, t_mm).
bool detect_clean_rectangle(const std::vector<LoopFilamentSegment>& merged,
                            double& out_a, double& out_b, double& out_w, double& out_t) {
    if (merged.size() != 4) return false;
    double z0 = merged[0].z_start_mm;
    double w0 = merged[0].width_mm;
    double t0 = merged[0].thickness_mm;
    std::array<double, 4> lens{};
    std::array<Vec2, 4> dirs{};
    for (std::size_t i = 0; i < 4; ++i) {
        if (std::abs(merged[i].z_start_mm - z0) > 1e-4 || std::abs(merged[i].z_end_mm - z0) > 1e-4) return false;
        if (std::abs(merged[i].width_mm - w0) > 0.02 * std::max(w0, 0.1)) return false;
        const Vec2 d = merged[i].end_mm - merged[i].start_mm;
        const double l = norm(d);
        if (l <= 1e-6) return false;
        lens[i] = l;
        dirs[i] = d * (1.0 / l);
        const Vec2 next_start = merged[(i + 1) % 4].start_mm;
        if (norm(merged[i].end_mm - next_start) > 1e-3) return false;
    }
    if (std::abs(dot(dirs[0], dirs[1])) > 1e-3 || std::abs(dot(dirs[1], dirs[2])) > 1e-3 ||
        std::abs(dot(dirs[2], dirs[3])) > 1e-3 || std::abs(dot(dirs[3], dirs[0])) > 1e-3) {
        return false;
    }
    if (std::abs(lens[0] - lens[2]) > 1e-3 || std::abs(lens[1] - lens[3]) > 1e-3) return false;
    out_a = lens[0];
    out_b = lens[1];
    out_w = w0;
    out_t = t0;
    return true;
}

// Merge consecutive collinear equal-width 3D segments so arbitrary trace subdivisions never
// perturb Neumann loop inductance.
std::vector<LoopFilamentSegment> merge_collinear_filaments(const std::vector<LoopFilamentSegment>& in) {
    std::vector<LoopFilamentSegment> out;
    for (const auto& seg : in) {
        const Vec3 p0{seg.start_mm.x, seg.start_mm.y, seg.z_start_mm};
        const Vec3 p1{seg.end_mm.x, seg.end_mm.y, seg.z_end_mm};
        const double len = norm3(p1 - p0);
        if (len <= 1e-6) continue;
        if (!out.empty()) {
            auto& prev = out.back();
            const Vec3 q0{prev.start_mm.x, prev.start_mm.y, prev.z_start_mm};
            const Vec3 q1{prev.end_mm.x, prev.end_mm.y, prev.z_end_mm};
            const double plen = norm3(q1 - q0);
            if (norm3(q1 - p0) <= 1e-4 &&
                std::abs(prev.width_mm - seg.width_mm) <= 1e-4 &&
                std::abs(prev.thickness_mm - seg.thickness_mm) <= 1e-4 &&
                prev.layer == seg.layer) {
                const Vec3 u1 = (q1 - q0) * (1.0 / plen);
                const Vec3 u2 = (p1 - p0) * (1.0 / len);
                if (dot3(u1, u2) > 1.0 - 1e-6) {
                    prev.end_mm = seg.end_mm;
                    prev.z_end_mm = seg.z_end_mm;
                    continue;
                }
            }
        }
        out.push_back(seg);
    }
    // Also merge wrap-around if first and last are collinear and equal-width.
    if (out.size() >= 2) {
        auto& first = out.front();
        const auto& last = out.back();
        const Vec3 a0{last.start_mm.x, last.start_mm.y, last.z_start_mm};
        const Vec3 a1{last.end_mm.x, last.end_mm.y, last.z_end_mm};
        const Vec3 b0{first.start_mm.x, first.start_mm.y, first.z_start_mm};
        const Vec3 b1{first.end_mm.x, first.end_mm.y, first.z_end_mm};
        const double la = norm3(a1 - a0);
        const double lb = norm3(b1 - b0);
        if (la > 1e-6 && lb > 1e-6 && norm3(a1 - b0) <= 1e-4 &&
            std::abs(last.width_mm - first.width_mm) <= 1e-4 &&
            std::abs(last.thickness_mm - first.thickness_mm) <= 1e-4 &&
            last.layer == first.layer) {
            const Vec3 ua = (a1 - a0) * (1.0 / la);
            const Vec3 ub = (b1 - b0) * (1.0 / lb);
            if (dot3(ua, ub) > 1.0 - 1e-6) {
                first.start_mm = last.start_mm;
                first.z_start_mm = last.z_start_mm;
                out.pop_back();
            }
        }
    }
    return out;
}

// Resolve terminal pads for a footprint on a net (optionally filtered by pad_number).
std::vector<const KiCadPad*> resolve_terminal_pads(const KiCadPcb& pcb,
                                                   std::string_view refdes,
                                                   std::string_view net_name,
                                                   std::string_view pad_override) {
    std::vector<const KiCadPad*> pads;
    if (refdes.empty()) return pads;  // a stage without an input capacitor
    const KiCadFootprint* fp = pcb.find_footprint(refdes);
    if (!fp) return pads;
    for (const auto& pad : fp->pads) {
        if (pad.pad_type == "np_thru_hole") continue;
        if (!pad_override.empty() && pad.pad_number != pad_override) continue;
        if (!net_name.empty() && pad.net_name != net_name) continue;
        pads.push_back(&pad);
    }
    return pads;
}

// Compute Stage 2 Decision 39 overshoot & package-separation block deterministically.
void finalize_overshoot_and_decision39(CommutationLoopResult& res,
                                       const CommutationLoopSpec& spec) {
    res.validation_status = "unvalidated_closed_form_estimate";
    res.decision_39_disclaimer = commutation_decision_39_disclaimer();
    res.di_dt_a_per_ns = spec.di_dt_a_per_ns;
    res.l_pkg_nh = spec.l_pkg_nh;
    res.l_total_nh = std::nullopt;
    res.v_overshoot_estimate_v = std::nullopt;

    const bool has_di_dt = spec.di_dt_a_per_ns.has_value() &&
                           std::isfinite(*spec.di_dt_a_per_ns) && *spec.di_dt_a_per_ns > 0.0;
    const bool has_l_pkg = spec.l_pkg_nh.has_value() &&
                           std::isfinite(*spec.l_pkg_nh) && *spec.l_pkg_nh >= 0.0;

    if (!has_di_dt || !has_l_pkg) {
        res.overshoot_status = CommutationOvershootStatus::UnassessedMissingEdgeRateOrPkgInductance;
        res.ringing_signoff_verdict = "refused";
        if (!has_di_dt && !has_l_pkg) {
            res.overshoot_refusal_reason =
                "Refused V_overshoot and ringing sign-off: di_dt_a_per_ns and l_pkg_nh are unspecified.";
        } else if (!has_di_dt) {
            res.overshoot_refusal_reason =
                "Refused V_overshoot and ringing sign-off: switching edge rate di_dt_a_per_ns is unspecified.";
        } else {
            res.overshoot_refusal_reason =
                "Refused V_overshoot and ringing sign-off: component package inductance l_pkg_nh is unspecified.";
        }
        return;
    }

    if (!res.inductance_ok || !res.l_pcb_nh.has_value()) {
        res.overshoot_status = CommutationOvershootStatus::UnassessedMissingPcbInductance;
        res.ringing_signoff_verdict = "refused";
        res.overshoot_refusal_reason =
            "Refused V_overshoot estimate: PCB partial inductance l_pcb_nh is unavailable.";
        return;
    }

    // Both l_pcb_nh and l_pkg_nh and di_dt_a_per_ns are available:
    // keep l_pcb_nh and l_pkg_nh strictly separate, report analytical V = (L_pcb + L_pkg) * di/dt,
    // and never emit a hardware-validated pass/fail verdict per plan decision 39.
    res.l_total_nh = *res.l_pcb_nh + *spec.l_pkg_nh;
    res.v_overshoot_estimate_v = (*res.l_total_nh) * (*spec.di_dt_a_per_ns);
    res.overshoot_status = CommutationOvershootStatus::EstimatedOnlyNotValidated;
    res.ringing_signoff_verdict = "unvalidated_estimate_only";
    res.overshoot_refusal_reason.clear();
}

// Evaluate one commutation loop (Stage 1 + Stage 2).
CommutationLoopResult evaluate_single_loop(
    const KiCadPcb& pcb,
    const std::vector<KiCadSegment>& all_arc_segs,
    const CommutationLoopSpec& spec,
    const std::string& source_label,
    const CommutationLoopAuditOptions& options,
    const AntipadSliverAuditReport* antipad_report) {
    CommutationLoopResult res;
    res.name = spec.name.empty() ? (spec.topology + ":" + spec.supply_net + "/" + spec.return_net) : spec.name;
    res.topology = spec.topology;
    res.source = source_label;
    res.input_cap_ref = spec.input_cap_ref;
    res.high_switch_ref = spec.high_switch_ref;
    res.low_switch_ref = spec.low_switch_ref.empty() ? spec.high_switch_ref : spec.low_switch_ref;
    res.supply_net = spec.supply_net;
    res.switch_net = spec.switch_net;
    res.return_net = spec.return_net;
    res.switch_bridge_internal = (res.high_switch_ref == res.low_switch_ref);

    // 1. Resolve all terminal pads.
    const auto cap_pos = resolve_terminal_pads(pcb, res.input_cap_ref, res.supply_net, spec.cap_pos_pad);
    const auto cap_neg = resolve_terminal_pads(pcb, res.input_cap_ref, res.return_net, spec.cap_neg_pad);
    const auto hi_in = resolve_terminal_pads(pcb, res.high_switch_ref, res.supply_net, spec.high_in_pad);
    const auto lo_ret = resolve_terminal_pads(pcb, res.low_switch_ref, res.return_net, spec.low_ret_pad);

    std::vector<const KiCadPad*> hi_sw;
    std::vector<const KiCadPad*> lo_sw;
    if (!res.switch_bridge_internal) {
        hi_sw = resolve_terminal_pads(pcb, res.high_switch_ref, res.switch_net, spec.high_sw_pad);
        lo_sw = resolve_terminal_pads(pcb, res.low_switch_ref, res.switch_net, spec.low_sw_pad);
    }

    if (cap_pos.empty() || cap_neg.empty() || hi_in.empty() || lo_ret.empty() ||
        (!res.switch_bridge_internal && (hi_sw.empty() || lo_sw.empty()))) {
        res.geometry_ok = false;
        std::ostringstream why;
        why << "missing loop terminal pads:";
        const std::string cap_name = res.input_cap_ref.empty() ? "input capacitor" : res.input_cap_ref;
        if (cap_pos.empty()) why << " " << cap_name << "(" << res.supply_net << ")";
        if (cap_neg.empty()) why << " " << cap_name << "(" << res.return_net << ")";
        if (hi_in.empty()) why << " " << res.high_switch_ref << "(" << res.supply_net << ")";
        if (lo_ret.empty()) why << " " << res.low_switch_ref << "(" << res.return_net << ")";
        if (!res.switch_bridge_internal && hi_sw.empty()) {
            why << " " << res.high_switch_ref << "(" << res.switch_net << ")";
        }
        if (!res.switch_bridge_internal && lo_sw.empty()) {
            why << " " << res.low_switch_ref << "(" << res.switch_net << ")";
        }
        res.geometry_refusal_reason = why.str();
        res.inductance_ok = false;
        res.inductance_refusal_reason = res.geometry_refusal_reason;
        finalize_overshoot_and_decision39(res, spec);
        return res;
    }

    // 2. Trace forward copper branches (`supply_net`, and `switch_net` if discrete).
    const CopperBranchPath supply_path = trace_copper_branch(
        pcb, all_arc_segs, res.supply_net, cap_pos, hi_in, options.default_copper_thickness_um);
    CopperBranchPath switch_path;
    if (!res.switch_bridge_internal) {
        switch_path = trace_copper_branch(
            pcb, all_arc_segs, res.switch_net, hi_sw, lo_sw, options.default_copper_thickness_um);
    } else {
        switch_path.connected = true;
    }

    if (!supply_path.connected || !switch_path.connected) {
        res.geometry_ok = false;
        res.geometry_refusal_reason = !supply_path.connected ? supply_path.failure_reason : switch_path.failure_reason;
        res.inductance_ok = false;
        res.inductance_refusal_reason = res.geometry_refusal_reason;
        finalize_overshoot_and_decision39(res, spec);
        return res;
    }

    // Determine dominant forward copper layer (longest planar length).
    std::map<std::string, double> fwd_layer_len;
    std::vector<CopperPathSegment> forward_segs;
    std::vector<std::string> forward_seg_nets;
    auto collect_fwd = [&](const CopperBranchPath& bp, const std::string& net) {
        for (const auto& s : bp.segments) {
            forward_segs.push_back(s);
            forward_seg_nets.push_back(net);
            if (s.kind != "via") {
                fwd_layer_len[s.layer] += norm(s.end_um - s.start_um);
            }
        }
        for (const auto& n : bp.notes) res.notes.push_back(n);
    };
    collect_fwd(supply_path, res.supply_net);
    if (!res.switch_bridge_internal) collect_fwd(switch_path, res.switch_net);

    res.forward_layer = supply_path.start_layer;
    double best_layer_len = -1.0;
    for (const auto& [lname, llen] : fwd_layer_len) {
        if (llen > best_layer_len) {
            best_layer_len = llen;
            res.forward_layer = lname;
        }
    }

    // 3. Find nearest continuous return plane (e.g. In1.Cu) and trace return copper branch.
    const ReturnPlaneInfo plane = find_nearest_return_plane(
        pcb, res.forward_layer, res.return_net, options.default_copper_thickness_um);
    res.return_plane_layer = plane.layer;
    res.return_plane_net = plane.net_name;
    res.return_plane_refilled = plane.refilled;
    res.return_plane_height_mm = plane.height_mm;
    res.stackup_height_source = plane.height_source;

    const CopperBranchPath return_path = trace_copper_branch(
        pcb, all_arc_segs, res.return_net, lo_ret, cap_neg, options.default_copper_thickness_um,
        plane.found ? std::string_view(plane.layer) : std::string_view{});
    for (const auto& n : return_path.notes) res.notes.push_back(n);

    if (!return_path.connected) {
        res.geometry_ok = false;
        res.geometry_refusal_reason = return_path.failure_reason;
        res.inductance_ok = false;
        res.inductance_refusal_reason = res.geometry_refusal_reason;
        finalize_overshoot_and_decision39(res, spec);
        return res;
    }

    // 4. Evaluate return-plane shielding and slot/void crossings (linking Item 191).
    evaluate_plane_shielding_and_slots(
        plane, forward_segs, forward_seg_nets, antipad_report,
        res.shielded_fraction, res.slot_crossings);
    res.return_plane_continuous = plane.found && (res.shielded_fraction >= 0.80) && res.slot_crossings.empty();

    // 5. Extract via transitions, planar copper lengths, effective width, and closed loop polygon.
    res.geometry_ok = true;
    std::vector<Vec2> loop_poly_um;
    auto push_poly_pt = [&](Vec2 p) {
        if (loop_poly_um.empty() || norm(loop_poly_um.back() - p) > 1.0) {
            loop_poly_um.push_back(p);
        }
    };

    double weighted_width_sum = 0.0;
    double planar_len_sum_mm = 0.0;

    auto append_branch_to_loop = [&](const CopperBranchPath& bp, const std::string& net,
                                     const std::string& via_role, bool is_forward) {
        push_poly_pt(bp.start_pad_um);
        std::size_t si = 0;
        while (si < bp.segments.size()) {
            const auto& s = bp.segments[si];
            if (s.kind == "via") {
                // Coalesce consecutive vertical barrel segments of the same physical via
                // (e.g. F.Cu -> In1.Cu -> In2.Cu -> B.Cu) into one physical via transition.
                CommutationViaTransition vt;
                vt.net_name = net;
                vt.role = via_role;
                vt.pos_um = s.start_um;
                vt.from_layer = s.layer;
                vt.to_layer = s.to_layer;
                vt.height_mm = s.via_height_mm;
                vt.drill_mm = s.drill_um * 1e-3;
                vt.size_mm = s.via_size_um * 1e-3;
                std::size_t sj = si + 1;
                while (sj < bp.segments.size() && bp.segments[sj].kind == "via" &&
                       norm(bp.segments[sj].start_um - vt.pos_um) <= 1.0) {
                    vt.to_layer = bp.segments[sj].to_layer;
                    vt.height_mm += bp.segments[sj].via_height_mm;
                    ++sj;
                }
                res.via_transitions.push_back(vt);
                if (is_forward) ++res.pulsed_forward_via_count;
                else ++res.return_path_via_count;

                LoopFilamentSegment fs;
                fs.start_mm = vt.pos_um * 1e-3;
                fs.end_mm = vt.pos_um * 1e-3;
                fs.z_start_mm = layer_z_coord_mm(pcb, vt.from_layer, options.default_copper_thickness_um);
                fs.z_end_mm = layer_z_coord_mm(pcb, vt.to_layer, options.default_copper_thickness_um);
                fs.width_mm = std::max(vt.drill_mm, 0.15);
                fs.thickness_mm = fs.width_mm;
                fs.layer = vt.from_layer + "->" + vt.to_layer;
                fs.net_name = net;
                fs.kind = "via";
                res.copper_segments.push_back(std::move(fs));
                si = sj;
            } else {
                const double l_mm = norm(s.end_um - s.start_um) * 1e-3;
                if (l_mm > 1e-6) {
                    const double w_mm = std::max(s.width_um * 1e-3, 0.05);
                    if (is_forward) res.forward_path_length_mm += l_mm;
                    else res.return_path_length_mm += l_mm;
                    planar_len_sum_mm += l_mm;
                    weighted_width_sum += l_mm * w_mm;
                    push_poly_pt(s.start_um);
                    push_poly_pt(s.end_um);

                    LoopFilamentSegment fs;
                    fs.start_mm = s.start_um * 1e-3;
                    fs.end_mm = s.end_um * 1e-3;
                    fs.z_start_mm = layer_z_coord_mm(pcb, s.layer, options.default_copper_thickness_um);
                    fs.z_end_mm = fs.z_start_mm;
                    fs.width_mm = w_mm;
                    fs.thickness_mm = copper_thickness_for_layer_mm(pcb, s.layer, options.default_copper_thickness_um);
                    fs.layer = s.layer;
                    fs.net_name = net;
                    fs.kind = s.kind;
                    res.copper_segments.push_back(std::move(fs));
                }
                ++si;
            }
        }
        push_poly_pt(bp.end_pad_um);
    };

    auto add_terminal_closure = [&](Vec2 a_um, Vec2 b_um, const std::string& layer_a,
                                    const std::string& layer_b, const std::string& label) {
        if (norm(b_um - a_um) <= 1.0) return;
        LoopFilamentSegment fs;
        fs.start_mm = a_um * 1e-3;
        fs.end_mm = b_um * 1e-3;
        fs.z_start_mm = layer_z_coord_mm(pcb, layer_a, options.default_copper_thickness_um);
        fs.z_end_mm = layer_z_coord_mm(pcb, layer_b, options.default_copper_thickness_um);
        fs.width_mm = 0.8;
        fs.thickness_mm = copper_thickness_for_layer_mm(pcb, layer_a, options.default_copper_thickness_um);
        fs.layer = layer_a;
        fs.net_name = label;
        fs.kind = "terminal_closure";
        res.copper_segments.push_back(std::move(fs));
    };

    append_branch_to_loop(supply_path, res.supply_net, "pulsed_forward", true);
    if (!res.switch_bridge_internal) {
        add_terminal_closure(supply_path.end_pad_um, switch_path.start_pad_um,
                             supply_path.end_layer, switch_path.start_layer, res.high_switch_ref);
        append_branch_to_loop(switch_path, res.switch_net, "pulsed_forward", true);
        add_terminal_closure(switch_path.end_pad_um, return_path.start_pad_um,
                             switch_path.end_layer, return_path.start_layer, res.low_switch_ref);
    } else {
        add_terminal_closure(supply_path.end_pad_um, return_path.start_pad_um,
                             supply_path.end_layer, return_path.start_layer, res.high_switch_ref);
    }
    append_branch_to_loop(return_path, res.return_net, "return_path", false);
    add_terminal_closure(return_path.end_pad_um, supply_path.start_pad_um,
                         return_path.end_layer, supply_path.start_layer, res.input_cap_ref);

    res.total_loop_via_count = res.pulsed_forward_via_count + res.return_path_via_count;
    res.total_copper_path_length_mm = res.forward_path_length_mm + res.return_path_length_mm;
    res.effective_trace_width_mm = (planar_len_sum_mm > 1e-6) ? (weighted_width_sum / planar_len_sum_mm) : 0.5;

    // Exact planar loop area (mm^2) from the closed copper polyline.
    if (loop_poly_um.size() >= 2 && norm(loop_poly_um.front() - loop_poly_um.back()) <= 1.0) {
        loop_poly_um.pop_back();
    }
    res.planar_loop_area_mm2 = polygon_area_mm2(loop_poly_um);

    // Exact vertical loop flux area (mm^2 = forward_length_mm * h_mm over return plane,
    // plus any vertical flux area from forward segments on another layer).
    if (plane.found && plane.height_mm.has_value()) {
        res.vertical_loop_flux_area_mm2 =
            res.forward_path_length_mm * res.shielded_fraction * (*plane.height_mm);
    } else if (return_path.start_layer != res.forward_layer) {
        const auto [h_um, h_src] = stackup_height_between_um(
            pcb, res.forward_layer, return_path.start_layer, options.default_copper_thickness_um);
        (void)h_src;
        if (h_um.has_value()) {
            res.vertical_loop_flux_area_mm2 =
                std::min(res.forward_path_length_mm, res.return_path_length_mm) * (*h_um * 1e-3);
        }
    }

    // 6. Stage 2: Calibrated closed-form PCB partial inductance (L_pcb_nh).
    //    Check whether a continuous adjacent return plane shields the loop, whether slots/vias
    //    break the return path, or whether the loop is unshielded coplanar / 2-layer.
    const double t_fwd_mm = copper_thickness_for_layer_mm(pcb, res.forward_layer, options.default_copper_thickness_um);

    // Helper: compute via inductance contribution for a list of via transitions.
    auto compute_vias_nh = [&](const std::vector<CommutationViaTransition>& vts,
                               const std::string& role_filter,
                               CommutationValidityBounds& bounds) -> double {
        std::vector<const CommutationViaTransition*> sel;
        for (const auto& vt : vts) {
            if (vt.role == role_filter) sel.push_back(&vt);
        }
        if (sel.empty()) return 0.0;
        double l_v = 0.0;
        std::size_t idx = 0;
        while (idx + 1 < sel.size()) {
            const auto* a = sel[idx];
            const auto* b = sel[idx + 1];
            const double h_mm = std::max(0.5 * (a->height_mm + b->height_mm), 0.05);
            const double r_mm = std::max(0.25 * (a->drill_mm + b->drill_mm), 0.075);
            const double d_mm = norm(a->pos_um - b->pos_um) * 1e-3;
            if (d_mm > 2.0 * r_mm + 1e-3) {
                const auto est = estimate_via_pair_inductance_nh(h_mm, d_mm, r_mm);
                if (est.ok) {
                    l_v += est.inductance_nh;
                    if (!est.within_bounds) {
                        bounds.within_bounds = false;
                        for (const auto& r : est.out_of_bounds_reasons) bounds.out_of_bounds_reasons.push_back(r);
                    }
                }
            } else {
                const auto e1 = estimate_single_via_inductance_nh(h_mm, r_mm);
                const auto e2 = estimate_single_via_inductance_nh(h_mm, r_mm);
                if (e1.ok) l_v += e1.inductance_nh;
                if (e2.ok) l_v += e2.inductance_nh;
            }
            idx += 2;
        }
        if (idx < sel.size()) {
            const auto* a = sel[idx];
            const double h_mm = std::max(a->height_mm, 0.05);
            const double r_mm = std::max(0.5 * a->drill_mm, 0.075);
            const auto est = estimate_single_via_inductance_nh(h_mm, r_mm);
            if (est.ok) l_v += est.inductance_nh;
        }
        return l_v;
    };

    // Always evaluate the unshielded 3D Neumann filament loop (used for unshielded loops and as
    // upper-bound/coplanar comparator).
    std::vector<LoopFilamentSegment> neumann_segs;
    for (const auto& fs : res.copper_segments) {
        if (fs.kind != "via") neumann_segs.push_back(fs);
    }
    const auto merged_neumann = merge_collinear_filaments(neumann_segs);
    double rect_a = 0.0, rect_b = 0.0, rect_w = 0.0, rect_t = 0.0;
    const bool is_clean_rect = detect_clean_rectangle(merged_neumann, rect_a, rect_b, rect_w, rect_t);
    const AnalyticalInductanceEstimate coplanar_est =
        is_clean_rect ? estimate_rectangular_loop_inductance_nh(rect_a, rect_b, rect_w, rect_t)
                      : estimate_polygonal_loop_inductance_nh(merged_neumann);

    // Check whether the return plane is split completely across the loop (preventing image
    // current from closing on the plane: slot crossing present AND return_path could not use plane).
    bool return_path_uses_plane = false;
    if (plane.found) {
        for (const auto& s : return_path.segments) {
            if (s.kind != "via" && s.layer == plane.layer) {
                return_path_uses_plane = true;
                break;
            }
        }
    }
    const bool plane_split_broken = !res.slot_crossings.empty() && !return_path_uses_plane;

    if (plane.found && plane.height_mm.has_value() && *plane.height_mm > 0.0 &&
        res.shielded_fraction >= 0.50 && !plane_split_broken) {
        // Shielded microstrip image-return regime (possibly degraded by slot crossings or pulsed vias).
        const double h_mm = *plane.height_mm;
        double l_ms = 0.0;
        CommutationValidityBounds bounds;
        for (const auto& s : forward_segs) {
            if (s.kind == "via") continue;
            const double l_mm = norm(s.end_um - s.start_um) * 1e-3;
            if (l_mm <= 1e-6) continue;
            const double w_mm = std::max(s.width_um * 1e-3, 0.05);
            double seg_h_mm = h_mm;
            if (s.layer != res.forward_layer) {
                const auto [sh_um, sh_src] = stackup_height_between_um(
                    pcb, s.layer, plane.layer, options.default_copper_thickness_um);
                (void)sh_src;
                if (sh_um.has_value() && *sh_um > 0.0) seg_h_mm = *sh_um * 1e-3;
            }
            const auto est = estimate_microstrip_image_inductance_nh(l_mm, w_mm, seg_h_mm, t_fwd_mm);
            if (est.ok) {
                l_ms += est.inductance_nh * res.shielded_fraction;
                if (!est.within_bounds) {
                    bounds.within_bounds = false;
                    for (const auto& r : est.out_of_bounds_reasons) bounds.out_of_bounds_reasons.push_back(r);
                }
            }
        }
        // Unshielded fraction (if < 1.0) adds coplanar self-inductance proportional to unshielded share.
        if (res.shielded_fraction < 0.999 && coplanar_est.ok) {
            l_ms += (1.0 - res.shielded_fraction) * coplanar_est.inductance_nh;
        }

        const double l_ret_via = compute_vias_nh(res.via_transitions, "return_path", bounds);
        const double l_fwd_via = compute_vias_nh(res.via_transitions, "pulsed_forward", bounds);

        // Slot detour inductance for every plane slot/void crossing (Item 191 or plane void).
        double l_slot = 0.0;
        for (const auto& cr : res.slot_crossings) {
            const double half_span_mm = std::max(0.5 * (cr.detour_length_mm - cr.slot_width_mm), 0.25);
            const double gap_mm = std::max(cr.slot_width_mm, 0.25);
            const double edge_w_mm = std::min(std::max(res.effective_trace_width_mm, 0.25), 0.4 * std::min(half_span_mm, gap_mm) + 0.25);
            const auto detour_est = estimate_rectangular_loop_inductance_nh(
                std::max(half_span_mm, 0.5), std::max(gap_mm, 0.5), std::min(edge_w_mm, 0.5), t_fwd_mm);
            if (detour_est.ok) {
                l_slot += detour_est.inductance_nh;
            }
        }

        // If the pulsed forward path jumps through vias away from the shielded outer layer,
        // those non-shielded segments also contribute their full loop inductance!
        double l_unshielded_via_detour = 0.0;
        if (res.pulsed_forward_via_count > 0 && coplanar_est.ok) {
            double off_layer_len = 0.0;
            for (const auto& s : forward_segs) {
                if (s.kind != "via" && s.layer != res.forward_layer) {
                    off_layer_len += norm(s.end_um - s.start_um) * 1e-3;
                }
            }
            const double frac = (res.forward_path_length_mm > 1e-6)
                                    ? std::clamp(off_layer_len / res.forward_path_length_mm, 0.25, 1.0)
                                    : 0.5;
            l_unshielded_via_detour = frac * coplanar_est.inductance_nh;
        }

        res.l_pcb_planar_or_microstrip_nh = l_ms + l_unshielded_via_detour;
        res.l_pcb_via_nh = l_ret_via + l_fwd_via;
        res.l_pcb_slot_detour_nh = l_slot;
        const double l_shielded_total =
            res.l_pcb_planar_or_microstrip_nh + res.l_pcb_via_nh + res.l_pcb_slot_detour_nh;

        // If there are NO slot crossings and NO pulsed forward vias, choose the lower-inductance
        // parallel path between image return and pure same-layer coplanar return when no return vias
        // were needed.
        if (res.slot_crossings.empty() && res.pulsed_forward_via_count == 0) {
            res.equation_family = (res.return_path_via_count > 0)
                                      ? "microstrip_image_return_v1+via_pair_loop_v1"
                                      : "microstrip_image_return_v1";
            res.l_pcb_nh = l_shielded_total;
        } else {
            res.equation_family = "hybrid_microstrip_slot_detour_via_v1";
            res.l_pcb_nh = l_shielded_total;
        }
        bounds.equation_family = res.equation_family;
        res.validity_bounds = std::move(bounds);
        res.inductance_ok = true;
    } else if (coplanar_est.ok) {
        // Unshielded coplanar or 2-layer loop (no continuous adjacent return plane).
        CommutationValidityBounds bounds;
        const double l_vias = compute_vias_nh(res.via_transitions, "pulsed_forward", bounds) +
                              compute_vias_nh(res.via_transitions, "return_path", bounds);
        double l_slot = 0.0;
        for (const auto& cr : res.slot_crossings) {
            const double half_span_mm = std::max(0.5 * (cr.detour_length_mm - cr.slot_width_mm), 0.5);
            const double gap_mm = std::max(cr.slot_width_mm, 0.5);
            const auto detour_est = estimate_rectangular_loop_inductance_nh(half_span_mm, gap_mm, 0.35, t_fwd_mm);
            if (detour_est.ok) l_slot += detour_est.inductance_nh;
        }

        res.l_pcb_planar_or_microstrip_nh = coplanar_est.inductance_nh;
        res.l_pcb_via_nh = l_vias;
        res.l_pcb_slot_detour_nh = l_slot;
        res.l_pcb_nh = coplanar_est.inductance_nh + l_vias + l_slot;
        res.equation_family = (l_vias > 0.0 || l_slot > 0.0)
                                  ? (coplanar_est.equation_id + "+via_pair_loop_v1")
                                  : coplanar_est.equation_id;
        bounds.equation_family = res.equation_family;
        if (!coplanar_est.within_bounds) {
            bounds.within_bounds = false;
            for (const auto& r : coplanar_est.out_of_bounds_reasons) bounds.out_of_bounds_reasons.push_back(r);
        }
        res.validity_bounds = std::move(bounds);
        res.inductance_ok = true;
    } else {
        res.inductance_ok = false;
        res.inductance_refusal_reason = coplanar_est.refusal_reason;
    }

    // Deduplicate out-of-bounds reasons deterministically.
    std::sort(res.validity_bounds.out_of_bounds_reasons.begin(),
              res.validity_bounds.out_of_bounds_reasons.end());
    res.validity_bounds.out_of_bounds_reasons.erase(
        std::unique(res.validity_bounds.out_of_bounds_reasons.begin(),
                    res.validity_bounds.out_of_bounds_reasons.end()),
        res.validity_bounds.out_of_bounds_reasons.end());

    finalize_overshoot_and_decision39(res, spec);
    return res;
}

// ---------------------------------------------------------------------------
// Input capacitor of a step-down converter (plan item 380)
// ---------------------------------------------------------------------------

std::string mm_text(double mm) { return fmt_fixed(mm, 1) + " mm"; }

// Find the nearest capacitor of each kind between the supply net and the return net. Compare its
// distance along the copper with the limit.
InputCapacitorCheck check_input_capacitor(
    const KiCadPcb& pcb,
    const std::vector<KiCadSegment>& all_arc_segs,
    const CommutationLoopSpec& spec,
    const CommutationLoopResult& loop,
    ConverterInputEvidence evidence,
    const std::string& evidence_reason,
    const std::vector<std::string>& stage_pads,
    const CommutationLoopAuditOptions& options,
    const AntipadSliverAuditReport* antipad_report) {
    InputCapacitorCheck out;
    out.converter_ref = loop.high_switch_ref;
    if (!loop.switch_bridge_internal) out.external_diode_ref = loop.low_switch_ref;
    out.limit_mm = spec.input_cap_max_mm.value_or(options.input_cap_max_mm.value_or(kDefaultConverterInputCapMm));
    out.limit_source = spec.input_cap_max_mm ? "user" : (options.input_cap_max_mm ? "option" : "default");
    out.rule = !spec.input_cap_rule.empty()
                   ? spec.input_cap_rule
                   : "Put a ceramic capacitor between the input and the return of a step-down converter, "
                     "as near as possible to its pins.";
    if (out.limit_mm <= 0.0) {
        out.reason = "the option sets the limit to 0";
        return out;
    }
    if (evidence != ConverterInputEvidence::StepDownInput) {
        out.state = evidence == ConverterInputEvidence::NotKnown ? InputCapacitorState::NotKnown
                                                                 : InputCapacitorState::NotChecked;
        out.reason = evidence_reason;
        return out;
    }

    // Use the pins that name the power input. An enable pin on the same net is not the input.
    std::vector<const KiCadPad*> input_pads;
    int best_rank = 0;
    for (const KiCadPad* pad : resolve_terminal_pads(pcb, loop.high_switch_ref, loop.supply_net,
                                                     stage_pads.empty() ? spec.high_in_pad : std::string())) {
        // The other input pads of the converter are the inputs of its other stages.
        if (!stage_pads.empty() && !std::binary_search(stage_pads.begin(), stage_pads.end(), pad->pad_number)) continue;
        const int rank = converter_input_pin_rank(pad->pin_function, pad->pad_number);
        if (rank > best_rank) input_pads.clear();
        if (rank >= best_rank) {
            best_rank = rank;
            input_pads.push_back(pad);
        }
    }
    const KiCadFootprint* converter = pcb.find_footprint(loop.high_switch_ref);
    if (input_pads.empty() || !converter) {
        out.state = InputCapacitorState::NotKnown;
        out.reason = loop.high_switch_ref + " has no pad on " + loop.supply_net;
        return out;
    }

    struct Found {
        InputCapacitorCandidate cand;
        std::vector<const KiCadPad*> supply_pads;
    };
    std::map<CapacitorKind, std::vector<Found>> by_kind;
    std::string other_return;  // a near capacitor that returns to a different ground net
    std::string near_array;    // a near capacitor with more than two nets
    for (const auto& fp : pcb.footprints) {
        if (fp.dnp || !is_capacitor_part(fp.reference, fp.library_id)) continue;
        Found f;
        std::set<std::string> other_nets;
        double straight_um = std::numeric_limits<double>::infinity();
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole" || pad.net_name.empty()) continue;
            if (pad.net_name != loop.supply_net) {
                other_nets.insert(pad.net_name);
                continue;
            }
            f.supply_pads.push_back(&pad);
            for (const KiCadPad* in : input_pads) straight_um = std::min(straight_um, norm(pad.position_um - in->position_um));
        }
        if (f.supply_pads.empty() || other_nets.empty()) continue;
        if (other_nets.size() > 1) {
            if (other_nets.count(loop.return_net) && straight_um * 1e-3 <= out.limit_mm &&
                (near_array.empty() || fp.reference < near_array)) {
                near_array = fp.reference;
            }
            continue;
        }
        f.cand.reference = fp.reference;
        f.cand.kind = classify_capacitor_kind(fp, &f.cand.kind_evidence);
        f.cand.straight_mm = straight_um * 1e-3;
        f.cand.other_side = fp.layer != converter->layer;
        if (*other_nets.begin() != loop.return_net) {
            if (is_canonical_ground_net(*other_nets.begin()) && f.cand.kind != CapacitorKind::Electrolytic &&
                f.cand.straight_mm <= out.limit_mm && (other_return.empty() || fp.reference < other_return)) {
                other_return = fp.reference;
            }
            continue;
        }
        ++out.capacitors_found;
        by_kind[f.cand.kind].push_back(std::move(f));
    }

    // A copper path is never shorter than the straight line between the pads. Thus trace in the order
    // of the straight distance, and stop when no other capacitor can be nearer.
    const auto measure = [&](const std::vector<const KiCadPad*>& from, const std::vector<const KiCadPad*>& to,
                             InputCapacitorCandidate& cand, Vec2& end_um) {
        const CopperBranchPath path = trace_copper_branch(
            pcb, all_arc_segs, loop.supply_net, from, to, options.default_copper_thickness_um);
        if (!path.connected) return false;
        double length_um = 0.0;
        bool in_via = false;
        for (const auto& s : path.segments) {
            if (s.kind != "via") length_um += norm(s.end_um - s.start_um);
            else if (!in_via) ++cand.path_via_count;
            in_via = s.kind == "via";
        }
        cand.path_mm = length_um * 1e-3;
        end_um = path.end_pad_um;
        return true;
    };
    std::map<CapacitorKind, InputCapacitorCandidate> nearest;
    std::string near_without_path;
    Vec2 path_end_um = input_pads.front()->position_um;
    std::map<std::string, Vec2> path_ends;
    for (auto& [kind, list] : by_kind) {
        std::sort(list.begin(), list.end(), [](const Found& a, const Found& b) {
            return std::tie(a.cand.straight_mm, a.cand.reference) < std::tie(b.cand.straight_mm, b.cand.reference);
        });
        for (auto& f : list) {
            const auto it = nearest.find(kind);
            if (it != nearest.end() && f.cand.straight_mm >= it->second.distance_mm() &&
                (it->second.path_mm || f.cand.straight_mm > out.limit_mm)) {
                break;
            }
            Vec2 end_um;
            if (measure(f.supply_pads, input_pads, f.cand, end_um)) {
                path_ends[f.cand.reference] = end_um;
            } else if (kind != CapacitorKind::Electrolytic && f.cand.straight_mm <= out.limit_mm &&
                       near_without_path.empty()) {
                near_without_path = f.cand.reference;
            }
            if (it == nearest.end() || (f.cand.path_mm && !it->second.path_mm) ||
                (f.cand.path_mm && f.cand.distance_mm() < it->second.distance_mm())) {
                nearest[kind] = f.cand;
            }
        }
    }

    const auto get = [&](CapacitorKind kind) -> const InputCapacitorCandidate* {
        const auto it = nearest.find(kind);
        return it == nearest.end() ? nullptr : &it->second;
    };
    const InputCapacitorCandidate* ceramic = get(CapacitorKind::Ceramic);
    const InputCapacitorCandidate* unknown = get(CapacitorKind::NotKnown);
    const InputCapacitorCandidate* electrolytic = get(CapacitorKind::Electrolytic);
    const auto within = [&](const InputCapacitorCandidate* c) {
        return c && c->path_mm && *c->path_mm <= out.limit_mm + 1e-6;
    };
    // Each input pin must have a near ceramic capacitor. The board does not show if the pins have a
    // connection inside the part. The pads of a transistor are one terminal.
    const auto pin_without_ceramic = [&]() -> std::string {
        if (best_rank == 0 && loop.high_switch_ref.starts_with("Q")) return {};
        std::map<std::string, std::vector<const KiCadPad*>> pins;
        for (const KiCadPad* pad : input_pads) pins[pad->pad_number].push_back(pad);
        if (pins.size() < 2) return {};
        const std::vector<Found>& list = by_kind[CapacitorKind::Ceramic];
        for (const auto& pin : pins) {
            const std::vector<const KiCadPad*>& pads = pin.second;
            const bool near = std::any_of(list.begin(), list.end(), [&](const Found& f) {
                double straight_um = std::numeric_limits<double>::infinity();
                for (const KiCadPad* a : f.supply_pads)
                    for (const KiCadPad* b : pads) straight_um = std::min(straight_um, norm(a->position_um - b->position_um));
                InputCapacitorCandidate cand;
                Vec2 end_um;
                return straight_um * 1e-3 <= out.limit_mm && measure(f.supply_pads, pads, cand, end_um) && within(&cand);
            });
            if (!near) return pin.first;
        }
        return {};
    };
    const InputCapacitorCandidate* shown = nullptr;
    if (within(ceramic)) {
        const std::string far_pin = pin_without_ceramic();
        out.state = far_pin.empty() ? InputCapacitorState::Pass : InputCapacitorState::NotKnown;
        if (!far_pin.empty()) {
            out.reason = ceramic->reference + " is near one input pin of " + loop.high_switch_ref + ", but pad " + far_pin +
                         " has no ceramic capacitor within " + mm_text(out.limit_mm);
        }
        shown = ceramic;
    } else if (within(unknown)) {
        out.state = InputCapacitorState::NotKnown;
        out.reason = "the kind of " + unknown->reference + " is not known";
        shown = unknown;
    } else if (!near_without_path.empty()) {
        out.state = InputCapacitorState::NotKnown;
        out.reason = "no copper path goes from " + near_without_path + " to " + loop.high_switch_ref;
        shown = ceramic ? ceramic : unknown;
    } else if (!other_return.empty()) {
        out.state = InputCapacitorState::NotKnown;
        out.reason = other_return + " is near, but it returns to a different ground net";
        shown = ceramic ? ceramic : (unknown ? unknown : electrolytic);
    } else if (!near_array.empty()) {
        out.state = InputCapacitorState::NotKnown;
        out.reason = near_array + " is near, but it has more than two nets, thus its capacitors are not known";
        shown = ceramic ? ceramic : (unknown ? unknown : electrolytic);
    } else {
        out.state = InputCapacitorState::Warning;
        shown = ceramic ? ceramic : (unknown ? unknown : electrolytic);
        out.code = (ceramic || unknown) ? "converter-review.input-capacitor-too-far"
                                        : "converter-review.no-ceramic-input-capacitor";
    }
    if (shown) out.capacitor = *shown;

    if (shown) {
        const auto end = path_ends.find(shown->reference);
        if (end != path_ends.end()) path_end_um = end->second;
    }
    const KiCadPad* at = input_pads.front();
    for (const KiCadPad* pad : input_pads) {
        if (norm(pad->position_um - path_end_um) < norm(at->position_um - path_end_um)) at = pad;
    }
    out.input_pad = at->pad_number;
    out.input_pad_pos_um = at->position_um;
    out.input_pad_layer = at->copper_layers.empty() ? converter->layer : at->copper_layers.front();

    // Measure the loop through the capacitor of the message.
    if (shown) {
        if (shown->reference == loop.input_cap_ref) {
            if (loop.geometry_ok) out.loop_length_mm = loop.total_copper_path_length_mm;
        } else {
            CommutationLoopSpec other = spec;
            other.input_cap_ref = shown->reference;
            other.cap_pos_pad.clear();
            other.cap_neg_pad.clear();
            if (!stage_pads.empty()) other.high_in_pad = out.input_pad;
            const CommutationLoopResult r = evaluate_single_loop(
                pcb, all_arc_segs, other, loop.source, options, antipad_report);
            if (r.geometry_ok) {
                out.loop_length_mm = r.total_copper_path_length_mm;
                out.loop_segments = r.copper_segments;
            }
        }
    }

    if (out.state != InputCapacitorState::Warning) return out;
    const auto distance = [&](const InputCapacitorCandidate& c) {
        // Show sufficient decimals to see that the distance is more than the limit.
        int decimals = 1;
        while (decimals < 6 && c.distance_mm() > out.limit_mm &&
               fmt_fixed(c.distance_mm(), decimals) == fmt_fixed(out.limit_mm, decimals)) {
            ++decimals;
        }
        std::string text = fmt_fixed(c.distance_mm(), decimals) +
                           (c.path_mm ? " mm along the copper" : " mm in a straight line, without a copper path");
        if (c.path_via_count > 0)
            text += " with " + std::to_string(c.path_via_count) + (c.path_via_count == 1 ? " layer change" : " layer changes");
        if (c.other_side) text += ", on the other side of the board";
        return text;
    };
    std::string& m = out.message;
    m = out.converter_ref + " has no ceramic capacitor between " + loop.supply_net + " and " + loop.return_net +
        " within " + mm_text(out.limit_mm) + " of its input (pad " + out.input_pad + ").";
    if (!shown) {
        m += " These nets have no capacitor between them.";
    } else {
        const char* noun = shown == ceramic ? "ceramic capacitor" : "capacitor";
        m += std::string(" The nearest ") + noun + " is " + shown->reference;
        if (shown == unknown) m += " (kind not known)";
        if (shown == electrolytic) m += " (electrolytic)";
        m += ", " + distance(*shown) + ".";
        if (shown != electrolytic && electrolytic && electrolytic->distance_mm() < shown->distance_mm())
            m += " The electrolytic capacitor " + electrolytic->reference + " is nearer, " + distance(*electrolytic) + ".";
    }
    if (out.loop_length_mm) {
        m += " The loop of " + shown->reference + ", " + out.converter_ref +
             (out.external_diode_ref.empty() ? "" : " and " + out.external_diode_ref) + " has " +
             mm_text(*out.loop_length_mm) + " of copper.";
    }
    m += " Rule: " + out.rule;
    if (out.limit_source == "default") {
        m += " The limit is the default of HyperRoute, not a value from the datasheet of " + out.converter_ref + ".";
    } else if (out.limit_source == "option") {
        m += " The limit comes from --converter-input-cap-mm.";
    } else {
        m += " The limit comes from the declared loop.";
    }
    return out;
}

// ---------------------------------------------------------------------------
// Drawing of a loop on the board
// ---------------------------------------------------------------------------

struct LoopView {
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
};

std::string loop_view_svg(const std::vector<LoopFilamentSegment>& segments, const BoardGeometrySnapshot& geometry,
                          const std::set<std::string>& parts, const LoopView& v, bool detail, const std::string& title) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const auto mm = [](double value) { return fmt_fixed(value, 3); };
    const double span = std::max(v.x1 - v.x0, v.y1 - v.y0);
    o << "<svg class=\"hr-w-svg hr-loop-svg\" role=\"img\" data-view=\"" << (detail ? "detail" : "board")
      << "\" viewBox=\"" << mm(v.x0) << " " << mm(v.y0) << " " << mm(v.x1 - v.x0) << " " << mm(v.y1 - v.y0)
      << "\"><title>" << html_escape(title) << "</title>\n";
    for (const auto& c : geometry.outlines) {
        o << "<polygon points=\"";
        for (const Vec2& p : c.polygon_um) o << mm(p.x * 1e-3) << "," << mm(p.y * 1e-3) << " ";
        o << "\" fill=\"" << (c.is_cutout ? "#0b1220" : "#1e293b") << "\" stroke=\"#eab308\" stroke-width=\""
          << mm(span * 0.004) << "\"/>\n";
    }
    std::map<std::string, Vec2> labels;
    if (detail) {
        for (const auto& obj : geometry.objects) {
            const Vec2 a = obj.pos_um * 1e-3;
            const Vec2 b = obj.end_um.value_or(obj.pos_um) * 1e-3;
            if (std::max(a.x, b.x) < v.x0 || std::min(a.x, b.x) > v.x1 || std::max(a.y, b.y) < v.y0 ||
                std::min(a.y, b.y) > v.y1) {
                continue;
            }
            if (obj.object_type == "track" && obj.end_um) {
                o << "<line x1=\"" << mm(a.x) << "\" y1=\"" << mm(a.y) << "\" x2=\"" << mm(b.x) << "\" y2=\""
                  << mm(b.y) << "\" stroke=\"#64748b\" stroke-opacity=\"0.35\" stroke-width=\""
                  << mm(std::max(0.1, obj.width_um * 1e-3)) << "\" stroke-linecap=\"round\"/>\n";
            } else if (obj.object_type == "pad") {
                const std::string ref = obj.reference.substr(0, obj.reference.rfind(':'));
                const bool of_loop = parts.count(ref) > 0;
                double size_um = obj.height_um > 0.0 ? std::min(obj.width_um, obj.height_um) : obj.width_um;
                size_um = std::max(size_um, obj.diameter_um);
                o << "<circle cx=\"" << mm(a.x) << "\" cy=\"" << mm(a.y) << "\" r=\""
                  << mm(std::max(0.1, size_um * 0.5e-3)) << "\" fill=\"" << (of_loop ? "#f8fafc" : "#64748b")
                  << "\" fill-opacity=\"" << (of_loop ? "0.8" : "0.35") << "\"/>\n";
                if (of_loop && !labels.count(ref)) labels[ref] = a;
            }
        }
    }
    // Forward copper is red and return copper is blue. A dashed line is the path inside a part.
    const std::string return_net = segments.empty() ? std::string() : [&] {
        for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
            if (it->kind != "terminal_closure") return it->net_name;
        }
        return std::string();
    }();
    for (const auto& s : segments) {
        const bool inside = s.kind == "terminal_closure";
        const char* color = inside ? "#facc15" : (s.net_name == return_net ? "#38bdf8" : "#f87171");
        if (s.kind == "via") {
            o << "<circle cx=\"" << mm(s.start_mm.x) << "\" cy=\"" << mm(s.start_mm.y) << "\" r=\"" << mm(span * 0.012)
              << "\" fill=\"none\" stroke=\"" << color << "\" stroke-width=\"" << mm(span * 0.005) << "\"/>\n";
            continue;
        }
        o << "<line class=\"hr-loop-seg\" data-kind=\"" << html_escape(s.kind) << "\" x1=\"" << mm(s.start_mm.x)
          << "\" y1=\"" << mm(s.start_mm.y) << "\" x2=\"" << mm(s.end_mm.x) << "\" y2=\"" << mm(s.end_mm.y)
          << "\" stroke=\"" << color << "\" stroke-width=\"" << mm(span * (detail ? 0.012 : 0.008))
          << "\" stroke-linecap=\"round\"";
        if (inside) o << " stroke-dasharray=\"" << mm(span * 0.02) << " " << mm(span * 0.02) << "\"";
        o << "/>\n";
    }
    for (const auto& [ref, pos] : labels) {
        o << "<text x=\"" << mm(pos.x) << "\" y=\"" << mm(pos.y - span * 0.02) << "\" fill=\"#f8fafc\" font-size=\""
          << mm(span * 0.045) << "\">" << html_escape(ref) << "</text>\n";
    }
    o << "</svg>\n";
    return o.str();
}

// The complete board with the loop, and the area of the loop.
std::string loop_figure(const CommutationLoopResult& r, const std::string& cap_ref,
                        const std::vector<LoopFilamentSegment>& segments, const BoardGeometrySnapshot& geometry,
                        double length_mm, bool open) {
    if (segments.empty()) return {};
    LoopView zoom{segments.front().start_mm.x, segments.front().start_mm.y,
                  segments.front().start_mm.x, segments.front().start_mm.y};
    const auto add = [](LoopView& v, Vec2 p) {
        v.x0 = std::min(v.x0, p.x); v.x1 = std::max(v.x1, p.x);
        v.y0 = std::min(v.y0, p.y); v.y1 = std::max(v.y1, p.y);
    };
    for (const auto& s : segments) {
        add(zoom, s.start_mm);
        add(zoom, s.end_mm);
    }
    LoopView board = zoom;
    for (const auto& c : geometry.outlines) {
        for (const Vec2& p : c.polygon_um) add(board, p * 1e-3);
    }
    const auto grow = [](LoopView& v, double factor, double least) {
        const double by = std::max(least, factor * std::max(v.x1 - v.x0, v.y1 - v.y0));
        v.x0 -= by; v.y0 -= by; v.x1 += by; v.y1 += by;
    };
    grow(zoom, 0.15, 1.5);
    grow(board, 0.05, 1.0);
    std::set<std::string> parts = {cap_ref, r.high_switch_ref, r.low_switch_ref};
    const std::string names = r.high_switch_ref + (r.switch_bridge_internal ? "" : ", " + r.low_switch_ref) + ", " + cap_ref;
    std::ostringstream o;
    o << "<details class=\"hr-loop-figure\" data-loop=\"" << html_escape(r.name) << "\" data-parts=\""
      << html_escape(names) << "\"" << (open ? " open" : "") << "><summary>Loop on the board: " << html_escape(names) << " ("
      << fmt_fixed(length_mm, 1) << " mm of copper)</summary>\n<div class=\"hr-w-grid\">\n"
      << loop_view_svg(segments, geometry, parts, board, false, "Loop " + names + " on the complete board")
      << loop_view_svg(segments, geometry, parts, zoom, true, "Loop " + names + ", near view")
      << "</div>\n<p class=\"meta\">Red: supply and switching copper. Blue: return copper. "
         "Dashed yellow: the path through a part. Pads are circles.</p></details>\n";
    return o.str();
}

}  // namespace

const char* capacitor_kind_str(CapacitorKind kind) {
    switch (kind) {
        case CapacitorKind::Ceramic: return "ceramic";
        case CapacitorKind::Electrolytic: return "electrolytic";
        case CapacitorKind::NotKnown: break;
    }
    return "not_known";
}

const char* input_capacitor_state_str(InputCapacitorState state) {
    switch (state) {
        case InputCapacitorState::NotKnown: return "not_known";
        case InputCapacitorState::Pass: return "pass";
        case InputCapacitorState::Warning: return "warning";
        case InputCapacitorState::NotChecked: break;
    }
    return "not_checked";
}

CapacitorKind classify_capacitor_kind(const KiCadFootprint& footprint, std::string* evidence) {
    const auto upper = [](std::string_view s) {
        std::string t(s);
        for (char& c : t) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        return t;
    };
    const auto words = [](const std::string& s) {
        std::vector<std::string> list(1);
        for (char c : s) {
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) list.back() += c;
            else if (!list.back().empty()) list.emplace_back();
        }
        return list;
    };
    // Dielectric codes of EIA-198 class 1 and class 2, and words for the type.
    static const std::set<std::string> kCeramic = {
        "C0G", "COG", "NP0", "NPO", "U2J", "X5R", "X5S", "X5T", "X6R", "X6S", "X6T", "X7R", "X7S", "X7T",
        "X7U", "X8G", "X8L", "X8M", "X8R", "Y5U", "Y5V", "Z5U", "Z5V", "MLCC", "CERAMIC"};
    static const std::set<std::string> kElectrolytic = {
        "ELECTROLYTIC", "ELEC", "ELKO", "TANTALUM", "TANTAL", "TANT", "POLYMER", "ALUMINUM", "ALUMINIUM"};

    std::string ceramic, electrolytic;
    for (const auto& w : words(upper(footprint.value))) {
        if (kCeramic.count(w) && ceramic.empty()) ceramic = "value " + w;
        if (kElectrolytic.count(w) && electrolytic.empty()) electrolytic = "value " + w;
    }
    const std::string lib = upper(footprint.library_id);
    const std::string leaf = lib.substr(lib.rfind(':') + 1);
    const auto lib_words = words(lib);
    for (const auto& w : lib_words) {
        if ((w == "MLCC" || w == "CERAMIC") && ceramic.empty()) ceramic = "footprint " + footprint.library_id;
        if ((kElectrolytic.count(w) || w == "CAPAE" || w == "CAPMP") && electrolytic.empty())
            electrolytic = "footprint " + footprint.library_id;
    }
    if (leaf.starts_with("C_DISC") && ceramic.empty()) ceramic = "footprint " + footprint.library_id;
    if ((leaf.starts_with("CP_") || leaf.starts_with("CPOL") || leaf.starts_with("CAPPR") || leaf.starts_with("CAPAE") ||
         leaf.starts_with("CAPMP")) && electrolytic.empty()) {
        electrolytic = "footprint " + footprint.library_id;
    }
    for (const auto& pad : footprint.pads) {
        std::string f = pad.pin_function;
        const std::string suffix = "_" + pad.pad_number;
        if (f.size() > suffix.size() && f.ends_with(suffix)) f.resize(f.size() - suffix.size());
        if ((f == "+" || f == "-") && electrolytic.empty()) electrolytic = "polarity of pad " + pad.pad_number;
    }

    CapacitorKind kind = CapacitorKind::NotKnown;
    std::string why = "the value, the footprint and the pins do not show the kind";
    if (!ceramic.empty() && !electrolytic.empty()) {
        why = "conflict: " + ceramic + " and " + electrolytic;
    } else if (!ceramic.empty()) {
        kind = CapacitorKind::Ceramic;
        why = ceramic;
    } else if (!electrolytic.empty()) {
        kind = CapacitorKind::Electrolytic;
        why = electrolytic;
    }
    if (evidence) *evidence = why;
    return kind;
}

// ---------------------------------------------------------------------------
// Public API Implementations
// ---------------------------------------------------------------------------

const char* commutation_overshoot_status_name(CommutationOvershootStatus status) {
    switch (status) {
        case CommutationOvershootStatus::UnassessedMissingEdgeRateOrPkgInductance:
            return "unassessed_missing_edge_rate_or_pkg_inductance";
        case CommutationOvershootStatus::UnassessedMissingPcbInductance:
            return "unassessed_missing_pcb_inductance";
        case CommutationOvershootStatus::EstimatedOnlyNotValidated:
            return "estimated_only_not_validated";
    }
    return "unassessed_missing_edge_rate_or_pkg_inductance";
}

const char* commutation_decision_39_disclaimer() {
    return "Unvalidated closed-form electromagnetic estimate per plan decision 39. "
           "No bench measurement or 3D field-solver calibration was performed. "
           "Use for layout ranking under identical assumptions only; do not use as hardware ringing or EMI sign-off.";
}

AnalyticalInductanceEstimate estimate_rectangular_loop_inductance_nh(
    double a_mm, double b_mm, double width_mm, double thickness_mm) {
    AnalyticalInductanceEstimate out;
    out.equation_id = "grover_rectangular_strip_loop_v1";
    if (!std::isfinite(a_mm) || !std::isfinite(b_mm) || !std::isfinite(width_mm) ||
        !std::isfinite(thickness_mm) || a_mm <= 0.0 || b_mm <= 0.0 ||
        width_mm <= 0.0 || thickness_mm <= 0.0) {
        out.ok = false;
        out.within_bounds = false;
        out.refusal_reason = "rectangular loop dimensions (a, b, width, thickness) must be finite and > 0";
        return out;
    }

    const double rg = 0.2235 * (width_mm + thickness_mm);
    const double min_side = std::min(a_mm, b_mm);
    if (rg >= 0.5 * min_side) {
        out.within_bounds = false;
        out.out_of_bounds_reasons.push_back("strip_gmd_exceeds_half_loop_side");
    }
    const double d = std::hypot(a_mm, b_mm);
    const double arg_a = (2.0 * a_mm * b_mm) / (rg * (a_mm + d));
    const double arg_b = (2.0 * a_mm * b_mm) / (rg * (b_mm + d));
    if (arg_a <= 1.0 || arg_b <= 1.0) {
        out.ok = false;
        out.within_bounds = false;
        out.refusal_reason = "trace width too wide relative to rectangular loop dimensions";
        return out;
    }

    const double bracket =
        a_mm * std::log(arg_a) + b_mm * std::log(arg_b) + 2.0 * (d - a_mm - b_mm);
    out.inductance_nh = std::max(0.0, (kMu0NhPerMm / kPi) * bracket);
    out.ok = true;
    return out;
}

AnalyticalInductanceEstimate estimate_polygonal_loop_inductance_nh(
    const std::vector<LoopFilamentSegment>& segments) {
    AnalyticalInductanceEstimate out;
    out.equation_id = "neumann_strip_filament_loop_v1";
    const auto merged = merge_collinear_filaments(segments);
    if (merged.size() < 2) {
        out.ok = false;
        out.within_bounds = false;
        out.refusal_reason = "closed copper filament loop requires at least 2 non-degenerate segments";
        return out;
    }

    double total_nh = 0.0;
    const std::size_t m = merged.size();
    for (std::size_t i = 0; i < m; ++i) {
        const auto& si = merged[i];
        const Vec3 p0{si.start_mm.x, si.start_mm.y, si.z_start_mm};
        const Vec3 p1{si.end_mm.x, si.end_mm.y, si.z_end_mm};
        const Vec3 di = p1 - p0;
        const double li = norm3(di);
        if (li <= kGeomEps) continue;
        const double wi = std::max(si.width_mm, 0.05);
        const double ti = std::max(si.thickness_mm, 0.01);
        const double rgi = 0.2235 * (wi + ti);
        if (rgi >= 0.5 * li) {
            out.within_bounds = false;
            out.out_of_bounds_reasons.push_back("short_segment_width_to_length_ratio");
        }
        const double ratio = std::max((2.0 * li) / rgi, 1.0001);
        total_nh += (kMu0NhPerMm * li / (2.0 * kPi)) * (std::log(ratio) - 1.0);

        const Vec3 ui = di * (1.0 / li);
        for (std::size_t j = i + 1; j < m; ++j) {
            const auto& sj = merged[j];
            const Vec3 q0{sj.start_mm.x, sj.start_mm.y, sj.z_start_mm};
            const Vec3 q1{sj.end_mm.x, sj.end_mm.y, sj.z_end_mm};
            const Vec3 dj = q1 - q0;
            const double lj = norm3(dj);
            if (lj <= kGeomEps) continue;
            const double dp = dot3(di, dj);
            if (std::abs(dp) <= 1e-12 * li * lj) continue;

            const Vec3 uj = dj * (1.0 / lj);
            const double cos_ang = dot3(ui, uj);
            const double wj = std::max(sj.width_mm, 0.05);
            const double tj = std::max(sj.thickness_mm, 0.01);
            const double rg_pair = 0.5 * 0.2235 * (wi + ti + wj + tj);

            // Check exact collinear case first (preserves additivity under subdivision).
            if (std::abs(std::abs(cos_ang) - 1.0) <= 1e-6) {
                const Vec3 delta = q0 - p0;
                const double proj = dot3(delta, ui);
                const Vec3 perp = delta - ui * proj;
                if (norm3(perp) <= 1e-4) {
                    const double s0 = proj;
                    const double s1 = dot3(q1 - p0, ui);
                    const double qmin = std::min(s0, s1);
                    const double qmax = std::max(s0, s1);
                    double gap = 0.0;
                    if (qmin >= li) gap = qmin - li;
                    else if (qmax <= 0.0) gap = -qmax;
                    else gap = 0.0;
                    if (qmin >= li - 1e-4 || qmax <= 1e-4) {
                        total_nh += 2.0 * collinear_mutual_nh(li, lj, std::max(gap, 0.0), (cos_ang > 0.0) ? 1.0 : -1.0);
                        continue;
                    }
                }
            }

            // General 3D Gauss-Legendre double quadrature (subdivided up to 4x4 for accuracy).
            const double ref_len = std::max(0.5, std::min(li, lj));
            const int n1 = std::clamp(static_cast<int>(std::ceil(li / ref_len)), 1, 4);
            const int n2 = std::clamp(static_cast<int>(std::ceil(lj / ref_len)), 1, 4);
            double integral = 0.0;
            for (int a = 0; a < n1; ++a) {
                for (int b = 0; b < n2; ++b) {
                    for (std::size_t kx = 0; kx < kGlX.size(); ++kx) {
                        const double u = (static_cast<double>(a) + kGlX[kx]) / static_cast<double>(n1);
                        const Vec3 rp = p0 + di * u;
                        const double wu = kGlW[kx] / static_cast<double>(n1);
                        for (std::size_t lx = 0; lx < kGlX.size(); ++lx) {
                            const double v = (static_cast<double>(b) + kGlX[lx]) / static_cast<double>(n2);
                            const Vec3 rq = q0 + dj * v;
                            const double wv = kGlW[lx] / static_cast<double>(n2);
                            double r = norm3(rp - rq);
                            if (r < rg_pair) r = rg_pair;
                            integral += (wu * wv) / r;
                        }
                    }
                }
            }
            total_nh += 2.0 * (kMu0NhPerMm / (4.0 * kPi)) * dp * integral;
        }
    }

    out.inductance_nh = std::max(0.0, total_nh);
    out.ok = std::isfinite(out.inductance_nh);
    return out;
}

AnalyticalInductanceEstimate estimate_microstrip_image_inductance_nh(
    double length_mm, double width_mm, double height_mm, double thickness_mm) {
    AnalyticalInductanceEstimate out;
    out.equation_id = "microstrip_image_return_v1";
    if (!std::isfinite(length_mm) || !std::isfinite(width_mm) || !std::isfinite(height_mm) ||
        !std::isfinite(thickness_mm) || length_mm <= 0.0 || width_mm <= 0.0 ||
        height_mm <= 0.0 || thickness_mm < 0.0) {
        out.ok = false;
        out.within_bounds = false;
        out.refusal_reason = "microstrip dimensions (length, width, height) must be finite and > 0";
        return out;
    }

    const double raw_u = width_mm / height_mm;
    if (raw_u < 0.05) {
        out.within_bounds = false;
        out.out_of_bounds_reasons.push_back("w_over_h_below_0.05");
    }
    if (raw_u > 100.0) {
        out.within_bounds = false;
        out.out_of_bounds_reasons.push_back("w_over_h_above_100");
    }
    if (thickness_mm / height_mm > 0.5) {
        out.within_bounds = false;
        out.out_of_bounds_reasons.push_back("t_over_h_above_0.5");
    }

    // Wheeler / Hammerstad-Jensen copper thickness correction.
    double dw_mm = 0.0;
    if (thickness_mm > 1e-6 && raw_u >= 1.0 / (2.0 * kPi)) {
        const double arg = std::max(2.0 * height_mm / thickness_mm, 1.0);
        dw_mm = (thickness_mm / kPi) * (1.0 + std::log(arg));
        dw_mm = std::min(dw_mm, 0.5 * width_mm);
    }
    const double w_eff = width_mm + dw_mm;
    const double u = w_eff / height_mm;

    double l_per_mm = 0.0;
    if (u >= 1.0) {
        // Wide microstrip / parallel-plate with Hammerstad-Jensen fringing factor k(u):
        // L' = mu_0 * h / (w_eff + h * (1.393 + 0.667 * ln(u + 1.444))).
        const double k_fringe = 1.393 + 0.667 * std::log(u + 1.444);
        l_per_mm = (kMu0NhPerMm * height_mm) / (w_eff + k_fringe * height_mm);
    } else {
        // Narrow microstrip over continuous plane: L' = (mu_0 / (2*pi)) * ln(8/u + u/4).
        l_per_mm = (kMu0NhPerMm / (2.0 * kPi)) * std::log(8.0 / u + 0.25 * u);
    }

    out.inductance_nh = std::max(0.0, l_per_mm * length_mm);
    out.ok = std::isfinite(out.inductance_nh);
    return out;
}

AnalyticalInductanceEstimate estimate_via_pair_inductance_nh(
    double height_mm, double pitch_mm, double barrel_radius_mm) {
    AnalyticalInductanceEstimate out;
    out.equation_id = "via_pair_loop_v1";
    if (!std::isfinite(height_mm) || !std::isfinite(pitch_mm) || !std::isfinite(barrel_radius_mm) ||
        height_mm <= 0.0 || pitch_mm <= 0.0 || barrel_radius_mm <= 0.0) {
        out.ok = false;
        out.within_bounds = false;
        out.refusal_reason = "via-pair dimensions (height, pitch, radius) must be finite and > 0";
        return out;
    }
    if (pitch_mm <= 2.0 * barrel_radius_mm) {
        out.ok = false;
        out.within_bounds = false;
        out.out_of_bounds_reasons.push_back("via_pitch_not_greater_than_diameter");
        out.refusal_reason = "via-pair pitch must exceed via barrel diameter (d > 2*r)";
        return out;
    }
    out.inductance_nh = (kMu0NhPerMm * height_mm / kPi) * std::log(pitch_mm / barrel_radius_mm);
    out.ok = std::isfinite(out.inductance_nh);
    return out;
}

AnalyticalInductanceEstimate estimate_single_via_inductance_nh(
    double height_mm, double barrel_radius_mm) {
    AnalyticalInductanceEstimate out;
    out.equation_id = "via_single_barrel_v1";
    if (!std::isfinite(height_mm) || !std::isfinite(barrel_radius_mm) ||
        height_mm <= 0.0 || barrel_radius_mm <= 0.0) {
        out.ok = false;
        out.within_bounds = false;
        out.refusal_reason = "single-via dimensions (height, radius) must be finite and > 0";
        return out;
    }
    const double hyp = std::hypot(height_mm, barrel_radius_mm);
    const double bracket =
        std::log((height_mm + hyp) / barrel_radius_mm) + (barrel_radius_mm - hyp) / height_mm + 0.25;
    out.inductance_nh = std::max(0.0, (kMu0NhPerMm * height_mm / (2.0 * kPi)) * bracket);
    out.ok = std::isfinite(out.inductance_nh);
    return out;
}

std::vector<CommutationLoopSpec> parse_commutation_loops_json(std::string_view text) {
    detail::JsonValue root;
    std::string error;
    detail::StrictJsonParser parser(text);
    if (!parser.parse(root, error)) {
        throw std::invalid_argument("commutation loops JSON: " + error);
    }

    const std::vector<detail::JsonValue>* arr = nullptr;
    if (root.kind == detail::JsonValue::Kind::Array) {
        arr = &root.arr_val;
    } else if (root.kind == detail::JsonValue::Kind::Object) {
        if (root.obj_val.size() != 1 || !root.obj_val.count("loops") ||
            root.obj_val.at("loops").kind != detail::JsonValue::Kind::Array) {
            throw std::invalid_argument(
                "commutation loops JSON object must contain only a 'loops' array");
        }
        arr = &root.obj_val.at("loops").arr_val;
    } else {
        throw std::invalid_argument("commutation loops JSON must be an array or {\"loops\": [...]}");
    }

    static const std::set<std::string> kAllowedKeys = {
        "name", "topology", "input_cap_ref", "high_switch_ref", "low_switch_ref",
        "supply_net", "switch_net", "return_net",
        "cap_pos_pad", "cap_neg_pad", "high_in_pad", "high_sw_pad", "low_sw_pad", "low_ret_pad",
        "di_dt_a_per_ns", "l_pkg_nh", "input_cap_max_mm", "input_cap_rule",
    };

    std::vector<CommutationLoopSpec> out;
    out.reserve(arr->size());
    for (std::size_t idx = 0; idx < arr->size(); ++idx) {
        const auto& item = (*arr)[idx];
        if (item.kind != detail::JsonValue::Kind::Object) {
            throw std::invalid_argument("commutation loop entry " + std::to_string(idx) + " must be an object");
        }
        for (const auto& [k, v] : item.obj_val) {
            (void)v;
            if (!kAllowedKeys.count(k)) {
                throw std::invalid_argument("unknown commutation loop key '" + k + "'");
            }
        }

        auto req_str = [&](const char* key) -> std::string {
            auto it = item.obj_val.find(key);
            if (it == item.obj_val.end() || it->second.kind != detail::JsonValue::Kind::String ||
                it->second.str_val.empty()) {
                throw std::invalid_argument(std::string("missing or empty required string '") + key + "'");
            }
            return it->second.str_val;
        };
        auto opt_str = [&](const char* key, const std::string& def = {}) -> std::string {
            auto it = item.obj_val.find(key);
            if (it == item.obj_val.end() || it->second.kind == detail::JsonValue::Kind::Null) return def;
            if (it->second.kind != detail::JsonValue::Kind::String) {
                throw std::invalid_argument(std::string("field '") + key + "' must be a string");
            }
            return it->second.str_val;
        };
        auto opt_num = [&](const char* key, bool allow_zero) -> std::optional<double> {
            auto it = item.obj_val.find(key);
            if (it == item.obj_val.end() || it->second.kind == detail::JsonValue::Kind::Null) {
                return std::nullopt;
            }
            if (it->second.kind != detail::JsonValue::Kind::Number || !std::isfinite(it->second.num_val)) {
                throw std::invalid_argument(std::string("field '") + key + "' must be a finite number");
            }
            if ((allow_zero && it->second.num_val < 0.0) || (!allow_zero && it->second.num_val <= 0.0)) {
                throw std::invalid_argument(std::string("field '") + key + "' out of range");
            }
            return it->second.num_val;
        };

        CommutationLoopSpec spec;
        spec.input_cap_ref = req_str("input_cap_ref");
        spec.high_switch_ref = req_str("high_switch_ref");
        spec.low_switch_ref = opt_str("low_switch_ref", spec.high_switch_ref);
        if (spec.low_switch_ref.empty()) spec.low_switch_ref = spec.high_switch_ref;
        spec.supply_net = req_str("supply_net");
        spec.return_net = req_str("return_net");
        spec.switch_net = opt_str("switch_net");
        spec.topology = opt_str("topology",
                                (spec.high_switch_ref == spec.low_switch_ref) ? "buck_monolithic" : "buck_discrete");
        spec.name = opt_str("name");
        if (spec.high_switch_ref != spec.low_switch_ref && spec.switch_net.empty()) {
            throw std::invalid_argument("discrete commutation loop requires non-empty 'switch_net'");
        }
        spec.cap_pos_pad = opt_str("cap_pos_pad");
        spec.cap_neg_pad = opt_str("cap_neg_pad");
        spec.high_in_pad = opt_str("high_in_pad");
        spec.high_sw_pad = opt_str("high_sw_pad");
        spec.low_sw_pad = opt_str("low_sw_pad");
        spec.low_ret_pad = opt_str("low_ret_pad");
        spec.di_dt_a_per_ns = opt_num("di_dt_a_per_ns", false);
        spec.l_pkg_nh = opt_num("l_pkg_nh", true);
        spec.input_cap_max_mm = opt_num("input_cap_max_mm", false);
        spec.input_cap_rule = opt_str("input_cap_rule");
        out.push_back(std::move(spec));
    }
    return out;
}

CommutationLoopAuditReport audit_commutation_loops(
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules,
    const CommutationLoopAuditOptions& options,
    const AntipadSliverAuditReport* antipad_report) {
    CommutationLoopAuditReport report;
    report.schema_version = kCommutationLoopSchemaVersion;
    report.validation_status = "unvalidated_closed_form_estimate";
    report.decision_39_disclaimer = commutation_decision_39_disclaimer();

    const std::vector<KiCadSegment> all_arc_segs = extract_routed_copper_arc_segments(pcb);

    // Ensure Item 191 antipad slot report is available when caller did not pass one.
    AntipadSliverAuditReport local_antipad;
    const AntipadSliverAuditReport* effective_antipad = antipad_report;
    if (!effective_antipad) {
        local_antipad = audit_antipad_slots_and_etch_slivers(pcb, rules);
        effective_antipad = &local_antipad;
    }

    // Track already-declared (high_switch, low_switch, supply_net, return_net) tuples so
    // topology-inferred loops never duplicate an explicitly declared loop. A converter can have more
    // than one stage with the same parts and rails, thus keep the switching nets of each tuple.
    std::map<std::tuple<std::string, std::string, std::string, std::string>, std::set<std::string>> seen_stages;

    // 1. Evaluate explicitly declared loops first.
    for (const auto& spec : options.declared_loops) {
        const std::string lo = spec.low_switch_ref.empty() ? spec.high_switch_ref : spec.low_switch_ref;
        seen_stages[{spec.high_switch_ref, lo, spec.supply_net, spec.return_net}].insert(spec.switch_net);
        report.loops.push_back(evaluate_single_loop(
            pcb, all_arc_segs, spec, "declared", options, effective_antipad));
        // The user names the supply net and the converter. A limit in the declaration requests the check.
        const bool step_down = spec.input_cap_max_mm || spec.topology.starts_with("buck");
        report.loops.back().input_capacitor = check_input_capacitor(
            pcb, all_arc_segs, spec, report.loops.back(),
            step_down ? ConverterInputEvidence::StepDownInput : ConverterInputEvidence::NotAnInput,
            step_down ? "" : "the declared stage is not a step-down stage", {}, options, effective_antipad);
        ++report.declared_loops_evaluated;
    }

    // 2. Evaluate topology-inferred half-bridge / buck / boost loops when enabled.
    if (options.auto_infer_loops) {
        const InferBoard ib = build_infer_board_from_kicad_pcb(pcb, rules);
        const RegionInferReport reg = discover_functional_regions(ib);
        for (const auto& inf : reg.commutation_loops) {
            // A stage without an inductor, or a declared loop without a switching net, gives one loop.
            const auto seen = [&](const std::string& low_ref) {
                const auto it = seen_stages.find({inf.high_switch_ref, low_ref, inf.supply_net, inf.return_net});
                return it != seen_stages.end() &&
                       (inf.inductor_ref.empty() || it->second.count("") || it->second.count(inf.switch_net));
            };
            if (seen(inf.low_switch_ref)) continue;
            // A declared loop without a diode replaces the inferred loop with an external diode.
            if (inf.topology == "buck_external_diode" && seen(inf.high_switch_ref)) continue;
            seen_stages[{inf.high_switch_ref, inf.low_switch_ref, inf.supply_net, inf.return_net}].insert(inf.switch_net);

            // Among candidate bypass caps bridging (supply_net, return_net), pick the physically
            // closest fitted capacitor to the switching stage (deterministic tie-break by refdes).
            std::string chosen_cap = inf.input_cap_ref;
            const KiCadFootprint* fp_hi = pcb.find_footprint(inf.high_switch_ref);
            const KiCadFootprint* fp_lo = pcb.find_footprint(inf.low_switch_ref);
            if (fp_hi && fp_lo && inf.candidate_input_cap_refs.size() > 1) {
                const Vec2 sw_center = (fp_hi->position_um + fp_lo->position_um) * 0.5;
                double best_dist = std::numeric_limits<double>::infinity();
                for (const auto& cref : inf.candidate_input_cap_refs) {
                    const KiCadFootprint* cfp = pcb.find_footprint(cref);
                    if (!cfp) continue;
                    const double d = norm(cfp->position_um - sw_center);
                    if (d + 1e-6 < best_dist || (std::abs(d - best_dist) <= 1e-6 && cref < chosen_cap)) {
                        best_dist = d;
                        chosen_cap = cref;
                    }
                }
            }

            CommutationLoopSpec spec;
            spec.name = inf.name;
            spec.topology = inf.topology;
            spec.input_cap_ref = chosen_cap;
            spec.high_switch_ref = inf.high_switch_ref;
            spec.low_switch_ref = inf.low_switch_ref;
            spec.supply_net = inf.supply_net;
            spec.switch_net = inf.switch_net;
            spec.return_net = inf.return_net;
            // The loop starts at the input pad of this stage that is the nearest to the capacitor.
            const KiCadFootprint* cap_fp = pcb.find_footprint(chosen_cap);
            double pad_dist = std::numeric_limits<double>::infinity();
            for (const std::string& number : inf.input_pads) {
                for (const KiCadPad* pad : resolve_terminal_pads(pcb, inf.high_switch_ref, inf.supply_net, number)) {
                    const double d = cap_fp ? norm(pad->position_um - cap_fp->position_um) : 0.0;
                    if (d < pad_dist) {
                        pad_dist = d;
                        spec.high_in_pad = number;
                    }
                }
            }

            report.loops.push_back(evaluate_single_loop(
                pcb, all_arc_segs, spec, "topology_discovered", options, effective_antipad));
            report.loops.back().low_switch_evidence = inf.low_switch_evidence;
            report.loops.back().input_capacitor = check_input_capacitor(
                pcb, all_arc_segs, spec, report.loops.back(), inf.input_evidence, inf.input_evidence_reason,
                inf.input_pads, options, effective_antipad);
            ++report.topology_loops_evaluated;
        }
    }

    // Canonical deterministic ordering of loop results.
    std::sort(report.loops.begin(), report.loops.end(),
              [](const CommutationLoopResult& a, const CommutationLoopResult& b) {
                  return std::tie(a.source, a.name, a.input_cap_ref, a.high_switch_ref, a.low_switch_ref) <
                         std::tie(b.source, b.name, b.input_cap_ref, b.high_switch_ref, b.low_switch_ref);
              });

    for (const auto& lr : report.loops) {
        if (!lr.slot_crossings.empty()) ++report.loops_with_slot_crossings;
        if (lr.pulsed_forward_via_count > 0) ++report.loops_with_pulsed_vias;
        if (lr.input_capacitor.state == InputCapacitorState::Warning) ++report.input_capacitor_findings;
        if (lr.input_capacitor.state == InputCapacitorState::NotKnown) ++report.input_capacitors_not_known;
        if (lr.overshoot_status != CommutationOvershootStatus::EstimatedOnlyNotValidated) {
            ++report.overshoot_refusals;
        }
    }
    return report;
}

std::string format_commutation_loop_audit_json(const CommutationLoopAuditReport& report,
                                               int base_indent) {
    const std::string p0(static_cast<std::size_t>(base_indent), ' ');
    const std::string p1 = p0 + "  ";
    const std::string p2 = p1 + "  ";
    const std::string p3 = p2 + "  ";

    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << p1 << "\"decision_39_disclaimer\": " << json_escape(report.decision_39_disclaimer) << ",\n";
    o << p1 << "\"declared_loops_evaluated\": " << report.declared_loops_evaluated << ",\n";
    o << p1 << "\"input_capacitor_findings\": " << report.input_capacitor_findings << ",\n";
    o << p1 << "\"input_capacitors_not_known\": " << report.input_capacitors_not_known << ",\n";
    o << p1 << "\"loops\": [";
    for (std::size_t i = 0; i < report.loops.size(); ++i) {
        const auto& r = report.loops[i];
        if (i) o << ",";
        o << "\n" << p2 << "{\n";
        o << p3 << "\"decision_39_disclaimer\": " << json_escape(r.decision_39_disclaimer) << ",\n";
        o << p3 << "\"di_dt_a_per_ns\": " << json_opt_num(r.di_dt_a_per_ns, 4) << ",\n";
        o << p3 << "\"effective_trace_width_mm\": " << json_num(r.effective_trace_width_mm, 4) << ",\n";
        o << p3 << "\"equation_family\": " << json_escape(r.equation_family) << ",\n";
        o << p3 << "\"forward_layer\": " << json_escape(r.forward_layer) << ",\n";
        o << p3 << "\"forward_path_length_mm\": " << json_num(r.forward_path_length_mm, 4) << ",\n";
        o << p3 << "\"geometry_ok\": " << (r.geometry_ok ? "true" : "false") << ",\n";
        o << p3 << "\"geometry_refusal_reason\": " << json_escape(r.geometry_refusal_reason) << ",\n";
        o << p3 << "\"high_switch_ref\": " << json_escape(r.high_switch_ref) << ",\n";
        o << p3 << "\"inductance_ok\": " << (r.inductance_ok ? "true" : "false") << ",\n";
        o << p3 << "\"inductance_refusal_reason\": " << json_escape(r.inductance_refusal_reason) << ",\n";
        o << p3 << "\"input_cap_ref\": " << json_escape(r.input_cap_ref) << ",\n";
        const InputCapacitorCheck& ic = r.input_capacitor;
        const InputCapacitorCandidate* cap = ic.capacitor ? &*ic.capacitor : nullptr;
        o << p3 << "\"input_capacitor\": {"
          << "\"capacitor_kind\":" << (cap ? json_escape(capacitor_kind_str(cap->kind)) : "null") << ","
          << "\"capacitor_ref\":" << (cap ? json_escape(cap->reference) : "null") << ","
          << "\"capacitors_found\":" << ic.capacitors_found << ","
          << "\"code\":" << json_escape(ic.code) << ","
          << "\"converter_ref\":" << json_escape(ic.converter_ref) << ","
          << "\"external_diode_ref\":" << json_escape(ic.external_diode_ref) << ","
          << "\"input_pad\":" << json_escape(ic.input_pad) << ","
          << "\"kind_evidence\":" << json_escape(cap ? cap->kind_evidence : "") << ","
          << "\"limit_mm\":" << json_num(ic.limit_mm, 4) << ","
          << "\"limit_source\":" << json_escape(ic.limit_source) << ","
          << "\"loop_length_mm\":" << json_opt_num(ic.loop_length_mm, 4) << ","
          << "\"message\":" << json_escape(ic.message) << ","
          << "\"other_side\":" << (cap && cap->other_side ? "true" : "false") << ","
          << "\"path_length_mm\":" << json_opt_num(cap ? cap->path_mm : std::nullopt, 4) << ","
          << "\"path_via_count\":" << (cap ? cap->path_via_count : 0) << ","
          << "\"reason\":" << json_escape(ic.reason) << ","
          << "\"rule\":" << json_escape(ic.rule) << ","
          << "\"state\":" << json_escape(input_capacitor_state_str(ic.state)) << ","
          << "\"straight_distance_mm\":" << (cap ? json_num(cap->straight_mm, 4) : "null") << "},\n";
        o << p3 << "\"l_pcb_nh\": " << json_opt_num(r.l_pcb_nh, 4) << ",\n";
        o << p3 << "\"l_pcb_planar_or_microstrip_nh\": " << json_num(r.l_pcb_planar_or_microstrip_nh, 4) << ",\n";
        o << p3 << "\"l_pcb_slot_detour_nh\": " << json_num(r.l_pcb_slot_detour_nh, 4) << ",\n";
        o << p3 << "\"l_pcb_via_nh\": " << json_num(r.l_pcb_via_nh, 4) << ",\n";
        o << p3 << "\"l_pkg_nh\": " << json_opt_num(r.l_pkg_nh, 4) << ",\n";
        o << p3 << "\"l_total_nh\": " << json_opt_num(r.l_total_nh, 4) << ",\n";
        o << p3 << "\"low_switch_evidence\": " << json_escape(r.low_switch_evidence) << ",\n";
        o << p3 << "\"low_switch_ref\": " << json_escape(r.low_switch_ref) << ",\n";
        o << p3 << "\"name\": " << json_escape(r.name) << ",\n";
        o << p3 << "\"overshoot_refusal_reason\": " << json_escape(r.overshoot_refusal_reason) << ",\n";
        o << p3 << "\"overshoot_status\": " << json_escape(commutation_overshoot_status_name(r.overshoot_status)) << ",\n";
        o << p3 << "\"planar_loop_area_mm2\": " << json_num(r.planar_loop_area_mm2, 4) << ",\n";
        o << p3 << "\"pulsed_forward_via_count\": " << r.pulsed_forward_via_count << ",\n";
        o << p3 << "\"return_net\": " << json_escape(r.return_net) << ",\n";
        o << p3 << "\"return_path_length_mm\": " << json_num(r.return_path_length_mm, 4) << ",\n";
        o << p3 << "\"return_path_via_count\": " << r.return_path_via_count << ",\n";
        o << p3 << "\"return_plane_continuous\": " << (r.return_plane_continuous ? "true" : "false") << ",\n";
        o << p3 << "\"return_plane_height_mm\": " << json_opt_num(r.return_plane_height_mm, 4) << ",\n";
        o << p3 << "\"return_plane_layer\": " << json_escape(r.return_plane_layer) << ",\n";
        o << p3 << "\"return_plane_net\": " << json_escape(r.return_plane_net) << ",\n";
        o << p3 << "\"return_plane_refilled\": " << (r.return_plane_refilled ? "true" : "false") << ",\n";
        o << p3 << "\"ringing_signoff_verdict\": " << json_escape(r.ringing_signoff_verdict) << ",\n";
        o << p3 << "\"shielded_fraction\": " << json_num(r.shielded_fraction, 4) << ",\n";
        o << p3 << "\"slot_crossings\": [";
        for (std::size_t si = 0; si < r.slot_crossings.size(); ++si) {
            const auto& sc = r.slot_crossings[si];
            if (si) o << ",";
            o << "{"
              << "\"crossing_pos_mm\":[" << json_num(sc.crossing_pos_um.x * 1e-3, 4) << ","
              << json_num(sc.crossing_pos_um.y * 1e-3, 4) << "],"
              << "\"detour_length_mm\":" << json_num(sc.detour_length_mm, 4) << ","
              << "\"hole_count\":" << sc.hole_count << ","
              << "\"reason\":" << json_escape(sc.reason) << ","
              << "\"reference_layer\":" << json_escape(sc.reference_layer) << ","
              << "\"reference_net\":" << json_escape(sc.reference_net) << ","
              << "\"signal_layer\":" << json_escape(sc.signal_layer) << ","
              << "\"signal_net\":" << json_escape(sc.signal_net) << ","
              << "\"slot_length_mm\":" << json_num(sc.slot_length_mm, 4) << ","
              << "\"slot_width_mm\":" << json_num(sc.slot_width_mm, 4) << ","
              << "\"source\":" << json_escape(sc.source) << "}";
        }
        o << "],\n";
        o << p3 << "\"source\": " << json_escape(r.source) << ",\n";
        o << p3 << "\"stackup_height_source\": " << json_escape(r.stackup_height_source) << ",\n";
        o << p3 << "\"supply_net\": " << json_escape(r.supply_net) << ",\n";
        o << p3 << "\"switch_bridge_internal\": " << (r.switch_bridge_internal ? "true" : "false") << ",\n";
        o << p3 << "\"switch_net\": " << json_escape(r.switch_net) << ",\n";
        o << p3 << "\"topology\": " << json_escape(r.topology) << ",\n";
        o << p3 << "\"total_copper_path_length_mm\": " << json_num(r.total_copper_path_length_mm, 4) << ",\n";
        o << p3 << "\"total_loop_via_count\": " << r.total_loop_via_count << ",\n";
        o << p3 << "\"v_overshoot_estimate_v\": " << json_opt_num(r.v_overshoot_estimate_v, 4) << ",\n";
        o << p3 << "\"validation_status\": " << json_escape(r.validation_status) << ",\n";
        o << p3 << "\"validity_bounds\": {"
          << "\"equation_family\":" << json_escape(r.validity_bounds.equation_family) << ","
          << "\"max_t_over_h\":" << json_num(r.validity_bounds.max_t_over_h, 3) << ","
          << "\"max_w_over_h\":" << json_num(r.validity_bounds.max_w_over_h, 3) << ","
          << "\"min_via_d_over_r\":" << json_num(r.validity_bounds.min_via_d_over_r, 3) << ","
          << "\"min_w_over_h\":" << json_num(r.validity_bounds.min_w_over_h, 3) << ","
          << "\"out_of_bounds_reasons\":[";
        for (std::size_t ri = 0; ri < r.validity_bounds.out_of_bounds_reasons.size(); ++ri) {
            if (ri) o << ",";
            o << json_escape(r.validity_bounds.out_of_bounds_reasons[ri]);
        }
        o << "],\"within_bounds\":" << (r.validity_bounds.within_bounds ? "true" : "false") << "},\n";
        o << p3 << "\"vertical_loop_flux_area_mm2\": " << json_num(r.vertical_loop_flux_area_mm2, 4) << ",\n";
        o << p3 << "\"via_transitions\": [";
        for (std::size_t vi = 0; vi < r.via_transitions.size(); ++vi) {
            const auto& vt = r.via_transitions[vi];
            if (vi) o << ",";
            o << "{"
              << "\"drill_mm\":" << json_num(vt.drill_mm, 4) << ","
              << "\"from_layer\":" << json_escape(vt.from_layer) << ","
              << "\"height_mm\":" << json_num(vt.height_mm, 4) << ","
              << "\"net_name\":" << json_escape(vt.net_name) << ","
              << "\"pos_mm\":[" << json_num(vt.pos_um.x * 1e-3, 4) << ","
              << json_num(vt.pos_um.y * 1e-3, 4) << "],"
              << "\"role\":" << json_escape(vt.role) << ","
              << "\"size_mm\":" << json_num(vt.size_mm, 4) << ","
              << "\"to_layer\":" << json_escape(vt.to_layer) << "}";
        }
        o << "]\n";
        o << p2 << "}";
    }
    if (!report.loops.empty()) o << "\n" << p1;
    o << "],\n";
    o << p1 << "\"loops_with_pulsed_vias\": " << report.loops_with_pulsed_vias << ",\n";
    o << p1 << "\"loops_with_slot_crossings\": " << report.loops_with_slot_crossings << ",\n";
    o << p1 << "\"overshoot_refusals\": " << report.overshoot_refusals << ",\n";
    o << p1 << "\"schema_version\": " << report.schema_version << ",\n";
    o << p1 << "\"topology_loops_evaluated\": " << report.topology_loops_evaluated << ",\n";
    o << p1 << "\"validation_status\": " << json_escape(report.validation_status) << "\n";
    o << p0 << "}";
    return o.str();
}

std::string render_commutation_loop_audit_html(const CommutationLoopAuditReport& report,
                                               const BoardGeometrySnapshot* geometry) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<h2>Switching Commutation-Loop Audit (Unvalidated Closed-Form Estimate)</h2>\n"
      << "<div class=\"panel\">\n"
      << "<p class=\"meta\">Declared: " << report.declared_loops_evaluated
      << " &middot; Topology: " << report.topology_loops_evaluated
      << " &middot; Slot Crossings: " << report.loops_with_slot_crossings
      << " &middot; Pulsed-Path Vias: " << report.loops_with_pulsed_vias
      << " &middot; Overshoot Refusals: " << report.overshoot_refusals << "</p>\n"
      << "<p class=\"meta\"><strong>Decision 39 notice:</strong> "
      << html_escape(report.decision_39_disclaimer) << "</p>\n";

    if (report.loops.empty()) {
        o << "<p class=\"empty\">No declared or topology-inferred switching commutation loops found.</p>\n";
    } else {
        o << "<table><thead><tr>"
          << "<th>Loop</th><th>Topology</th><th>Parts</th><th>Return Plane (h)</th>"
          << "<th>Planar Area (mm&sup2;)</th><th>Vertical Flux (mm&sup2;)</th>"
          << "<th>Vias (Fwd/Ret)</th><th>Slot Crossings</th>"
          << "<th>L_pcb (nH)</th><th>L_pkg (nH)</th><th>Equation Family</th>"
          << "<th>Overshoot Status</th></tr></thead><tbody>\n";
        for (const auto& r : report.loops) {
            const std::string parts = html_escape(r.input_cap_ref.empty() ? "none" : r.input_cap_ref) + " &rarr; " +
                                      html_escape(r.high_switch_ref) +
                                      (r.switch_bridge_internal ? "" : (" &rarr; " + html_escape(r.low_switch_ref)));
            const std::string plane_str =
                r.return_plane_layer.empty()
                    ? "none"
                    : (r.return_plane_layer + " (" + html_opt_num(r.return_plane_height_mm, 3, " mm") + ")");
            o << "<tr><td><code>" << html_escape(r.name) << "</code></td>"
              << "<td>" << html_escape(r.topology) << "</td>"
              << "<td>" << parts << "</td>"
              << "<td>" << html_escape(plane_str) << "</td>"
              << "<td class=\"num\">" << fmt_fixed(r.planar_loop_area_mm2, 3) << "</td>"
              << "<td class=\"num\">" << fmt_fixed(r.vertical_loop_flux_area_mm2, 3) << "</td>"
              << "<td class=\"num\">" << r.pulsed_forward_via_count << " / " << r.return_path_via_count << "</td>"
              << "<td class=\"num\">" << r.slot_crossings.size() << "</td>"
              << "<td class=\"num\">" << html_opt_num(r.l_pcb_nh, 3) << "</td>"
              << "<td class=\"num\">" << html_opt_num(r.l_pkg_nh, 3) << "</td>"
              << "<td><code>" << html_escape(r.equation_family) << "</code></td>"
              << "<td><code>" << html_escape(commutation_overshoot_status_name(r.overshoot_status)) << "</code>";
            if (r.v_overshoot_estimate_v.has_value()) {
                o << " (" << fmt_fixed(*r.v_overshoot_estimate_v, 2) << " V est.)";
            }
            o << "</td></tr>\n";
        }
        o << "</tbody></table>\n"
          << "<h3>Input Capacitors of Step-Down Converters</h3>\n"
          << "<table><thead><tr><th>Converter</th><th>External Diode</th><th>Capacitor</th><th>Kind</th>"
          << "<th>Path (mm)</th><th>Limit (mm)</th><th>Loop (mm)</th><th>State</th><th>Message</th></tr></thead><tbody>\n";
        for (const auto& r : report.loops) {
            const InputCapacitorCheck& ic = r.input_capacitor;
            const InputCapacitorCandidate* cap = ic.capacitor ? &*ic.capacitor : nullptr;
            const bool warning = ic.state == InputCapacitorState::Warning;
            const char* pill = warning ? "pill-err" : (ic.state == InputCapacitorState::Pass ? "pill-ok" : "pill-warn");
            o << "<tr><td>" << html_escape(ic.converter_ref) << "</td><td>"
              << html_escape(ic.external_diode_ref.empty() ? "none" : ic.external_diode_ref) << "</td><td>"
              << html_escape(cap ? cap->reference : "none") << "</td><td>"
              << (cap ? capacitor_kind_str(cap->kind) : "") << "</td><td class=\"num\">"
              << html_opt_num(cap ? cap->path_mm : std::nullopt, 3) << "</td><td class=\"num\">"
              << fmt_fixed(ic.limit_mm, 3) << " (" << html_escape(ic.limit_source) << ")</td><td class=\"num\">"
              << html_opt_num(ic.loop_length_mm, 3) << "</td><td><span class=\"pill " << pill << "\">"
              << input_capacitor_state_str(ic.state) << "</span></td><td>";
            if (!ic.code.empty()) o << "<code>" << html_escape(ic.code) << "</code> ";
            o << html_escape(warning ? ic.message : ic.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
        if (geometry) {
            for (const auto& r : report.loops) {
                const InputCapacitorCheck& ic = r.input_capacitor;
                const bool warning = ic.state == InputCapacitorState::Warning;
                if (r.geometry_ok) {
                    o << loop_figure(r, r.input_cap_ref, r.copper_segments, *geometry, r.total_copper_path_length_mm,
                                     warning && ic.loop_segments.empty());
                }
                if (!ic.loop_segments.empty() && ic.capacitor && ic.loop_length_mm) {
                    o << loop_figure(r, ic.capacitor->reference, ic.loop_segments, *geometry, *ic.loop_length_mm, warning);
                }
            }
        }
    }
    o << "</div>\n";
    return o.str();
}

}  // namespace kr
