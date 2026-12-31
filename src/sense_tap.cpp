// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/sense_tap.hpp"
#include "kr/shunt_spreading_audit.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "existing.hpp"
#include "kr/board_audit.hpp"
#include "kr/length_match.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"

namespace kr {

namespace {

constexpr double kContactTolUm = 1.0;
constexpr double kEpsilonUm = 1e-3;
constexpr std::size_t kMaxExactVisVerts = 160;

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o << '"';
    for (unsigned char ch : s) {
        switch (ch) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b"; break;
            case '\f': o << "\\f"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if (ch < 0x20) {
                    o << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(ch)
                      << std::dec;
                } else {
                    o << static_cast<char>(ch);
                }
                break;
        }
    }
    o << '"';
    return o.str();
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char ch : s) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string json_num(double v, int prec = 4) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    return o.str();
}

std::string json_opt_num(const std::optional<double>& v, double scale = 1.0, int prec = 4) {
    if (!v || !std::isfinite(*v)) return "null";
    return json_num((*v) * scale, prec);
}

std::string canonical_pad_label(std::string_view ref, std::string_view pin) {
    std::string out(ref);
    out.push_back(':');
    out.append(pin);
    return out;
}

bool layer_span_matches(int from_a, int to_a, int from_b, int to_b,
                        bool adjacent_guard, bool all_layers,
                        int& out_layer_a, int& out_layer_b, bool& out_vertical) {
    int best_diff = std::numeric_limits<int>::max();
    out_layer_a = from_a;
    out_layer_b = from_b;
    for (int la = from_a; la <= to_a; ++la) {
        for (int lb = from_b; lb <= to_b; ++lb) {
            const int diff = std::abs(la - lb);
            if (diff < best_diff) {
                best_diff = diff;
                out_layer_a = la;
                out_layer_b = lb;
            }
        }
    }
    if (best_diff == 0) {
        out_vertical = false;
        return true;
    }
    if (all_layers || (adjacent_guard && best_diff <= 1)) {
        out_vertical = true;
        return true;
    }
    out_vertical = false;
    return false;
}

// ---------------------------------------------------------------------------
// Unified copper model for KiCadPcb and Board + RouteResult
// ---------------------------------------------------------------------------

struct CopperPad {
    std::string ref;
    std::string pin;
    std::string pin_function;
    std::string net;
    Vec2 pos_um;
    std::vector<LayerShape> shapes;
    int primary_layer = 0;

    bool matches(std::string_view spec) const {
        std::string sref, spin;
        if (!split_pad_spec(spec, sref, spin)) return false;
        if (sref != ref) return false;
        if (spin == pin) return true;
        if (!pin_function.empty() && spin == pin_function) return true;
        return false;
    }

    double dist_to_point(Vec2 pt) const {
        if (shapes.empty()) return norm(pt - pos_um);
        double best = std::numeric_limits<double>::infinity();
        for (const auto& ls : shapes) {
            best = std::min(best, dist_point_shape(pt, ls.shape));
        }
        return best;
    }

    bool touches_point_on_layer(int layer, Vec2 pt, double tol_um) const {
        for (const auto& ls : shapes) {
            if (ls.layer >= 0 && ls.layer != layer) continue;
            if (dist_point_shape(pt, ls.shape) <= tol_um) return true;
        }
        return false;
    }

    bool touches_polygon_on_layer(int layer, const Shape& poly_shape, double tol_um) const {
        for (const auto& ls : shapes) {
            if (ls.layer >= 0 && ls.layer != layer) continue;
            if (dist_shape_shape(ls.shape, poly_shape) <= tol_um) return true;
        }
        return false;
    }
};

struct CopperSegment {
    std::string net;
    int layer = 0;
    Vec2 a;
    Vec2 b;
    double width_um = 0.0;
};

struct CopperVia {
    std::string net;
    Vec2 pos_um;
    double diameter_um = 0.0;
    int from_layer = 0;
    int to_layer = 0;
};

struct CopperZonePoly {
    std::string net;
    std::string zone_name;
    int layer = 0;
    std::vector<Vec2> pts;
    Shape shape;
    bool filled_copper = true;
    bool connects_pads = true;
    double thermal_connect_tol_um = kContactTolUm;
};

struct CopperBoardModel {
    std::vector<std::string> layer_names;
    std::vector<double> layer_z_um;
    std::vector<CopperPad> pads;
    std::vector<CopperSegment> segments;
    std::vector<CopperVia> vias;
    std::vector<CopperZonePoly> zones;

    std::string layer_name(int idx) const {
        if (idx >= 0 && static_cast<std::size_t>(idx) < layer_names.size()) {
            return layer_names[static_cast<std::size_t>(idx)];
        }
        return "L" + std::to_string(idx);
    }

    double z_distance_mm(int la, int lb) const {
        if (la == lb) return 0.0;
        if (la >= 0 && lb >= 0 &&
            static_cast<std::size_t>(la) < layer_z_um.size() &&
            static_cast<std::size_t>(lb) < layer_z_um.size()) {
            return std::abs(layer_z_um[static_cast<std::size_t>(la)] -
                            layer_z_um[static_cast<std::size_t>(lb)]) / 1000.0;
        }
        const int nl = std::max(2, static_cast<int>(layer_names.size()));
        const double step_um = estimated_board_thickness_um() / static_cast<double>(nl - 1);
        return std::abs(la - lb) * step_um / 1000.0;
    }
};

std::vector<double> build_layer_z_from_stackup(const std::vector<std::string>& layer_names,
                                               const KiCadStackup* stackup) {
    const std::size_t nl = layer_names.size();
    std::vector<double> z(nl, 0.0);
    if (nl <= 1) return z;

    if (stackup != nullptr && stackup->has_stackup) {
        bool all_ok = true;
        double acc = 0.0;
        for (std::size_t i = 0; i + 1 < nl; ++i) {
            const auto plies = stackup->dielectrics_between(layer_names[i], layer_names[i + 1]);
            double h_um = 0.0;
            bool ply_ok = !plies.empty();
            for (const auto* d : plies) {
                if (d->thickness_um && *d->thickness_um > 0.0) {
                    h_um += *d->thickness_um;
                } else {
                    ply_ok = false;
                }
            }
            if (!ply_ok || h_um <= 0.0) {
                all_ok = false;
                break;
            }
            double cu_half = 0.0;
            if (const auto* cu0 = stackup->find_copper(layer_names[i]); cu0 && cu0->thickness_um)
                cu_half += 0.5 * (*cu0->thickness_um);
            if (const auto* cu1 = stackup->find_copper(layer_names[i + 1]); cu1 && cu1->thickness_um)
                cu_half += 0.5 * (*cu1->thickness_um);
            acc += h_um + cu_half;
            z[i + 1] = acc;
        }
        if (all_ok) return z;
    }

    const double total_um = (stackup != nullptr && stackup->board_thickness_um && *stackup->board_thickness_um > 0.0)
                                ? *stackup->board_thickness_um
                                : estimated_board_thickness_um();
    const double step_um = total_um / static_cast<double>(nl - 1);
    for (std::size_t i = 1; i < nl; ++i) z[i] = static_cast<double>(i) * step_um;
    return z;
}

CopperBoardModel build_model_from_kicad(const KiCadPcb& pcb) {
    CopperBoardModel m;
    std::map<std::string, int> layer_map;
    std::vector<const KiCadLayer*> copper_layers;
    for (const auto& l : pcb.layers) {
        if (l.is_copper) copper_layers.push_back(&l);
    }
    std::sort(copper_layers.begin(), copper_layers.end(),
              [](const KiCadLayer* a, const KiCadLayer* b) {
                  return std::tie(a->copper_order, a->id, a->canonical_name) <
                         std::tie(b->copper_order, b->id, b->canonical_name);
              });
    for (const KiCadLayer* l : copper_layers) {
        const int idx = static_cast<int>(m.layer_names.size());
        m.layer_names.push_back(l->canonical_name);
        layer_map[l->canonical_name] = idx;
    }
    if (m.layer_names.empty()) {
        m.layer_names = {"F.Cu", "B.Cu"};
        layer_map["F.Cu"] = 0;
        layer_map["B.Cu"] = 1;
    }
    const int nl = static_cast<int>(m.layer_names.size());
    m.layer_z_um = build_layer_z_from_stackup(m.layer_names, &pcb.stackup);

    auto resolve_layer = [&](std::string_view name) -> int {
        auto it = layer_map.find(std::string(name));
        if (it != layer_map.end()) return it->second;
        return -1;
    };

    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole") continue;
            CopperPad cp;
            cp.ref = fp.reference;
            cp.pin = pad.pad_number;
            cp.pin_function = pad.pin_function;
            cp.net = pad.net_name;
            cp.pos_um = pad.position_um;
            const Shape world_shape = pad.copper_shape_world();
            int first_l = nl;
            for (const auto& lname : pad.copper_layers) {
                if (lname == "*.Cu") {
                    cp.shapes.push_back({-1, world_shape});
                    first_l = 0;
                    break;
                }
                const int li = resolve_layer(lname);
                if (li >= 0) {
                    cp.shapes.push_back({li, world_shape});
                    first_l = std::min(first_l, li);
                }
            }
            if (cp.shapes.empty()) {
                const int fl = resolve_layer(fp.layer);
                const int li = fl >= 0 ? fl : 0;
                cp.shapes.push_back({li, world_shape});
                first_l = li;
            }
            cp.primary_layer = (first_l < nl) ? first_l : 0;
            m.pads.push_back(std::move(cp));
        }
    }

    for (const auto& seg : pcb.segments) {
        const int li = resolve_layer(seg.layer);
        if (li < 0) continue;
        if (norm(seg.end_um - seg.start_um) <= kZeroGap) continue;
        m.segments.push_back({seg.net_name, li, seg.start_um, seg.end_um, seg.width_um});
    }

    // Include routed copper arcs as chords.
    const std::vector<KiCadSegment> arc_segs = extract_routed_copper_arc_segments(pcb);
    for (const auto& seg : arc_segs) {
        const int li = resolve_layer(seg.layer);
        if (li < 0) continue;
        if (norm(seg.end_um - seg.start_um) <= kZeroGap) continue;
        m.segments.push_back({seg.net_name, li, seg.start_um, seg.end_um, seg.width_um});
    }

    for (const auto& v : pcb.vias) {
        int l_lo = nl;
        int l_hi = -1;
        for (const auto& lname : v.span_layers) {
            const int li = resolve_layer(lname);
            if (li >= 0) {
                l_lo = std::min(l_lo, li);
                l_hi = std::max(l_hi, li);
            }
        }
        if (l_hi < l_lo) {
            const int ls = resolve_layer(v.start_layer);
            const int le = resolve_layer(v.end_layer);
            if (ls >= 0 && le >= 0) {
                l_lo = std::min(ls, le);
                l_hi = std::max(ls, le);
            } else {
                l_lo = 0;
                l_hi = std::max(0, nl - 1);
            }
        }
        m.vias.push_back({v.net_name, v.position_um, v.size_um, l_lo, l_hi});
    }

    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        const bool connects = z.connect_pads_mode != "no";
        const double pad_tol = connects
                                   ? (z.connect_pads_mode == "yes" ? kContactTolUm
                                                                   : std::max(kContactTolUm, z.thermal_gap_um + 25.0))
                                   : 0.0;
        if (!z.filled_polygons.empty()) {
            for (const auto& fp : z.filled_polygons) {
                if (fp.pts_um.size() < 3) continue;
                const int li = resolve_layer(fp.layer);
                if (li < 0) continue;
                CopperZonePoly cz;
                cz.net = fp.net_name.empty() ? z.net_name : fp.net_name;
                cz.zone_name = z.name;
                cz.layer = li;
                cz.pts = fp.pts_um;
                cz.shape = Shape::polygon(fp.pts_um);
                cz.filled_copper = true;
                cz.connects_pads = connects;
                cz.thermal_connect_tol_um = pad_tol;
                m.zones.push_back(std::move(cz));
            }
        } else if (z.outline_um.size() >= 3) {
            for (const auto& lname : z.layers) {
                const int li = resolve_layer(lname);
                if (li < 0) continue;
                CopperZonePoly cz;
                cz.net = z.net_name;
                cz.zone_name = z.name;
                cz.layer = li;
                cz.pts = z.outline_um;
                cz.shape = z.area();
                cz.filled_copper = false;
                cz.connects_pads = connects;
                cz.thermal_connect_tol_um = pad_tol;
                m.zones.push_back(std::move(cz));
            }
        }
    }

    return m;
}

CopperBoardModel build_model_from_board(const Board& b, const RouteResult& r) {
    CopperBoardModel m;
    for (const auto& l : b.layers) m.layer_names.push_back(l.name);
    if (m.layer_names.empty()) m.layer_names = {"F.Cu", "B.Cu"};
    const int nl = static_cast<int>(m.layer_names.size());
    m.layer_z_um = build_layer_z_from_stackup(m.layer_names, nullptr);

    for (const auto& pad : b.pads) {
        CopperPad cp;
        cp.ref = pad.ref;
        cp.pin = pad.pin;
        if (pad.net >= 0 && static_cast<std::size_t>(pad.net) < b.nets.size()) {
            cp.net = b.nets[static_cast<std::size_t>(pad.net)].name;
        }
        cp.pos_um = pad.pos;
        cp.shapes = pad.copper;
        int first_l = nl;
        for (const auto& cs : pad.copper) {
            if (cs.layer < 0) {
                first_l = 0;
                break;
            }
            first_l = std::min(first_l, cs.layer);
        }
        cp.primary_layer = (first_l < nl) ? first_l : 0;
        m.pads.push_back(std::move(cp));
    }

    auto add_wire_pts = [&](const std::string& net_name, int layer, double width, const std::vector<Vec2>& pts) {
        for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
            if (norm(pts[k + 1] - pts[k]) <= kZeroGap) continue;
            m.segments.push_back({net_name, layer, pts[k], pts[k + 1], width});
        }
    };

    for (const auto& fw : b.fixed_wires) {
        if (fw.net < 0 || static_cast<std::size_t>(fw.net) >= b.nets.size()) continue;
        add_wire_pts(b.nets[static_cast<std::size_t>(fw.net)].name, fw.layer, fw.width, fw.pts);
    }
    for (std::size_t ni = 0; ni < r.nets.size() && ni < b.nets.size(); ++ni) {
        const std::string& net_name = b.nets[ni].name;
        for (const auto& w : r.nets[ni].wires) {
            add_wire_pts(net_name, w.layer, w.width, w.pts);
        }
        for (const auto& v : r.nets[ni].vias) {
            if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b.vias.size()) continue;
            const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
            const LayerSpan sp = effective_via_span(b, vp);
            const int l0 = sp.valid(nl) ? sp.from : 0;
            const int l1 = sp.valid(nl) ? sp.to : std::max(0, nl - 1);
            m.vias.push_back({net_name, v.pos, vp.diameter, l0, l1});
        }
    }
    for (const auto& fv : b.fixed_vias) {
        if (fv.net < 0 || static_cast<std::size_t>(fv.net) >= b.nets.size()) continue;
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b.vias.size()) continue;
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(fv.padstack)];
        const bool custom = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
        const LayerSpan sp = custom ? resolve_via_span(b, fv) : effective_via_span(b, vp);
        const int l0 = sp.valid(nl) ? sp.from : 0;
        const int l1 = sp.valid(nl) ? sp.to : std::max(0, nl - 1);
        m.vias.push_back({b.nets[static_cast<std::size_t>(fv.net)].name, fv.pos, vp.diameter, l0, l1});
    }
    for (const auto& pl : b.planes) {
        if (pl.net < 0 || static_cast<std::size_t>(pl.net) >= b.nets.size()) continue;
        if (pl.outline.size() < 3 || pl.layer < 0 || pl.layer >= nl) continue;
        CopperZonePoly cz;
        cz.net = b.nets[static_cast<std::size_t>(pl.net)].name;
        cz.layer = pl.layer;
        cz.pts = pl.outline;
        cz.shape = Shape::polygon(pl.outline);
        for (const auto& win : pl.windows) {
            if (win.size() >= 3) cz.shape.holes.push_back(Shape::polygon(win));
        }
        cz.filled_copper = true;
        cz.connects_pads = true;
        cz.thermal_connect_tol_um = kContactTolUm;
        m.zones.push_back(std::move(cz));
    }
    for (const auto& ko : b.keepouts) {
        if (ko.kind != Keepout::Kind::All || ko.allowed_net < 0 ||
            static_cast<std::size_t>(ko.allowed_net) >= b.nets.size())
            continue;
        if (ko.shape.kind == Shape::Kind::Polygon && ko.shape.pts.size() < 3) continue;
        const int l0 = ko.layer < 0 ? 0 : ko.layer;
        const int l1 = ko.layer < 0 ? std::max(0, nl - 1) : ko.layer;
        for (int l = l0; l <= l1 && l < nl; ++l) {
            CopperZonePoly cz;
            cz.net = b.nets[static_cast<std::size_t>(ko.allowed_net)].name;
            cz.zone_name = ko.name;
            cz.layer = l;
            cz.pts = ko.shape.pts;
            cz.shape = ko.shape;
            cz.filled_copper = true;
            cz.connects_pads = true;
            cz.thermal_connect_tol_um = kContactTolUm;
            m.zones.push_back(std::move(cz));
        }
    }
    return m;
}

// ---------------------------------------------------------------------------
// Polygon interior visibility helper (exact geodesic paths inside pours)
// ---------------------------------------------------------------------------

int orient_sign(Vec2 a, Vec2 b, Vec2 c) {
    const double v = cross(b - a, c - a);
    if (v > 1e-6) return 1;
    if (v < -1e-6) return -1;
    return 0;
}

bool proper_segment_crossing(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    const int o1 = orient_sign(a, b, c);
    const int o2 = orient_sign(a, b, d);
    const int o3 = orient_sign(c, d, a);
    const int o4 = orient_sign(c, d, b);
    return (o1 * o2 < 0) && (o3 * o4 < 0);
}

bool point_in_or_on_zone(Vec2 p, const CopperZonePoly& zone, double tol_um = 1.0) {
    if (point_in_shape(p, zone.shape)) return true;
    return dist_point_shape(p, zone.shape) <= tol_um;
}

bool segment_inside_zone(Vec2 u, Vec2 v, const CopperZonePoly& zone) {
    const Vec2 dir = v - u;
    const double len2_val = dot(dir, dir);
    if (len2_val <= kZeroGap * kZeroGap) return point_in_or_on_zone(u, zone);

    // 1. No polygon boundary edge (or hole edge) may strictly cross segment uv.
    std::vector<double> split_ts{0.0, 1.0};
    auto check_ring = [&](const std::vector<Vec2>& ring) -> bool {
        const std::size_t n = ring.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 e0 = ring[i];
            const Vec2 e1 = ring[(i + 1) % n];
            if (proper_segment_crossing(u, v, e0, e1)) return false;
            // Collect parameter t where a polygon vertex lies on segment uv so we test
            // midpoints between every pair of boundary touches (catches chord across concavity).
            if (dist_point_segment(e0, u, v) <= 1.0) {
                const double t = std::clamp(dot(e0 - u, dir) / len2_val, 0.0, 1.0);
                split_ts.push_back(t);
            }
        }
        return true;
    };
    if (!check_ring(zone.pts)) return false;
    for (const auto& hole : zone.shape.holes) {
        if (hole.kind == Shape::Kind::Polygon && hole.pts.size() >= 3) {
            if (!check_ring(hole.pts)) return false;
        }
    }

    std::sort(split_ts.begin(), split_ts.end());
    for (std::size_t i = 1; i < split_ts.size(); ++i) {
        if (split_ts[i] - split_ts[i - 1] <= 1e-6) continue;
        const double mid_t = 0.5 * (split_ts[i - 1] + split_ts[i]);
        const Vec2 mid = u + dir * mid_t;
        if (!point_in_or_on_zone(mid, zone, 0.5)) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Per-net physical copper graph
// ---------------------------------------------------------------------------

struct NetGraphNode {
    Vec2 pos_um;
    int layer = 0;
    bool is_pad = false;
    int pad_idx = -1;      // index into net_pad_indices
    int zone_idx = -1;     // index into model.zones if created by a filled zone
};

struct NetGraphEdge {
    int to = -1;
    double length_mm = 0.0;
    bool is_via = false;
    int seg_idx = -1;      // index into model.segments
    int via_idx = -1;      // index into model.vias
    int zone_idx = -1;     // index into model.zones
};

struct CopperNetGraph {
    std::string net_name;
    std::vector<int> net_pad_indices;   // model.pads indices belonging to this net
    std::vector<NetGraphNode> nodes;
    std::vector<std::vector<NetGraphEdge>> adj;
    std::map<int, std::vector<int>> zone_nodes;  // model zone_idx -> graph node indices
};

CopperNetGraph build_net_copper_graph(const CopperBoardModel& model, const std::string& net_name) {
    CopperNetGraph g;
    g.net_name = net_name;

    // 1. Pad nodes: indices 0 .. np-1.
    for (std::size_t pi = 0; pi < model.pads.size(); ++pi) {
        if (model.pads[pi].net != net_name) continue;
        const int local_p = static_cast<int>(g.net_pad_indices.size());
        g.net_pad_indices.push_back(static_cast<int>(pi));
        NetGraphNode nd;
        nd.pos_um = model.pads[pi].pos_um;
        nd.layer = model.pads[pi].primary_layer;
        nd.is_pad = true;
        nd.pad_idx = local_p;
        g.nodes.push_back(nd);
        g.adj.emplace_back();
    }

    auto add_edge = [&](int u, int v, double len_mm, bool is_via, int seg_idx, int via_idx, int zone_idx) {
        if (u == v || u < 0 || v < 0) return;
        g.adj[static_cast<std::size_t>(u)].push_back({v, len_mm, is_via, seg_idx, via_idx, zone_idx});
        g.adj[static_cast<std::size_t>(v)].push_back({u, len_mm, is_via, seg_idx, via_idx, zone_idx});
    };

    // Collect this net's segments, vias, and filled zones.
    std::vector<int> seg_ids;
    for (std::size_t si = 0; si < model.segments.size(); ++si) {
        if (model.segments[si].net == net_name) seg_ids.push_back(static_cast<int>(si));
    }
    std::vector<int> via_ids;
    for (std::size_t vi = 0; vi < model.vias.size(); ++vi) {
        if (model.vias[vi].net == net_name) via_ids.push_back(static_cast<int>(vi));
    }
    std::vector<int> zone_ids;
    for (std::size_t zi = 0; zi < model.zones.size(); ++zi) {
        if (model.zones[zi].net == net_name && model.zones[zi].filled_copper) {
            zone_ids.push_back(static_cast<int>(zi));
        }
    }

    // Track per-layer point pools for segment splitting and node deduplication.
    std::map<int, std::vector<Vec2>> layer_points;
    for (int si : seg_ids) {
        const auto& s = model.segments[static_cast<std::size_t>(si)];
        layer_points[s.layer].push_back(s.a);
        layer_points[s.layer].push_back(s.b);
    }
    for (int vi : via_ids) {
        const auto& v = model.vias[static_cast<std::size_t>(vi)];
        for (int l = v.from_layer; l <= v.to_layer; ++l) {
            layer_points[l].push_back(v.pos_um);
        }
    }

    // Split segments at pad contacts, segment-segment crossings, via contacts, and zone boundaries.
    for (std::size_t ii = 0; ii < seg_ids.size(); ++ii) {
        const auto& s = model.segments[static_cast<std::size_t>(seg_ids[ii])];
        const Vec2 ds = s.b - s.a;
        const double ds2 = dot(ds, ds);
        if (ds2 <= kZeroGap * kZeroGap) continue;
        const double hw_s = 0.5 * s.width_um;

        // Pad contacts along segment.
        for (int pi : g.net_pad_indices) {
            const auto& pad = model.pads[static_cast<std::size_t>(pi)];
            const double t = std::clamp(dot(pad.pos_um - s.a, ds) / ds2, 0.0, 1.0);
            const Vec2 foot = s.a + ds * t;
            if (pad.touches_point_on_layer(s.layer, foot, hw_s + kContactTolUm)) {
                layer_points[s.layer].push_back(foot);
            }
        }
        // Via contacts along segment.
        for (int vi : via_ids) {
            const auto& v = model.vias[static_cast<std::size_t>(vi)];
            if (s.layer < v.from_layer || s.layer > v.to_layer) continue;
            const double t = std::clamp(dot(v.pos_um - s.a, ds) / ds2, 0.0, 1.0);
            const Vec2 foot = s.a + ds * t;
            if (norm(foot - v.pos_um) <= hw_s + 0.5 * v.diameter_um + kContactTolUm) {
                layer_points[s.layer].push_back(foot);
            }
        }
        // Segment-segment crossings / T-junctions on the same layer.
        for (std::size_t jj = 0; jj < ii; ++jj) {
            const auto& r = model.segments[static_cast<std::size_t>(seg_ids[jj])];
            if (r.layer != s.layer) continue;
            const Vec2 dr = r.b - r.a;
            const double dr2 = dot(dr, dr);
            if (dr2 <= kZeroGap * kZeroGap) continue;
            const double det = cross(ds, dr);
            if (std::abs(det) > 1e-9) {
                const double t = cross(r.a - s.a, dr) / det;
                const double u = cross(r.a - s.a, ds) / det;
                if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0) {
                    layer_points[s.layer].push_back(s.a + ds * t);
                }
            }
            const double touch_r = hw_s + 0.5 * r.width_um + kContactTolUm;
            for (Vec2 ep : {r.a, r.b}) {
                const double t = std::clamp(dot(ep - s.a, ds) / ds2, 0.0, 1.0);
                const Vec2 foot = s.a + ds * t;
                if (norm(foot - ep) <= touch_r) layer_points[s.layer].push_back(foot);
            }
            for (Vec2 ep : {s.a, s.b}) {
                const double u = std::clamp(dot(ep - r.a, dr) / dr2, 0.0, 1.0);
                const Vec2 foot = r.a + dr * u;
                if (norm(foot - ep) <= touch_r) layer_points[r.layer].push_back(foot);
            }
        }
        // Zone boundary intersections on the same layer.
        for (int zi : zone_ids) {
            const auto& z = model.zones[static_cast<std::size_t>(zi)];
            if (z.layer != s.layer) continue;
            auto split_ring = [&](const std::vector<Vec2>& ring) {
                const std::size_t npts = ring.size();
                for (std::size_t k = 0; k < npts; ++k) {
                    const Vec2 e0 = ring[k];
                    const Vec2 e1 = ring[(k + 1) % npts];
                    const Vec2 de = e1 - e0;
                    const double det = cross(ds, de);
                    if (std::abs(det) <= 1e-9) continue;
                    const double t = cross(e0 - s.a, de) / det;
                    const double u = cross(e0 - s.a, ds) / det;
                    if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0) {
                        layer_points[s.layer].push_back(s.a + ds * t);
                    }
                }
            };
            if (z.shape.kind == Shape::Kind::Polygon) {
                split_ring(z.pts);
            } else {
                // Both ends can be outside a round island. Split at the actual rim.
                std::vector<double> cuts;
                detail::split_round_boundary(s.a, s.b, z.shape, cuts);
                for (double t : cuts) {
                    const Vec2 contact = s.a + ds * t;
                    if (point_in_or_on_zone(contact, z)) layer_points[s.layer].push_back(contact);
                }
            }
            for (const auto& hole : z.shape.holes) split_ring(hole.pts);
        }
    }

    // Deduplicate points per layer and map each point to a graph node (or pad node).
    std::map<int, std::vector<std::pair<Vec2, int>>> layer_nodes;
    auto find_or_create_node = [&](int layer, Vec2 pt, double pad_tol) -> int {
        for (std::size_t lp = 0; lp < g.net_pad_indices.size(); ++lp) {
            const auto& pad = model.pads[static_cast<std::size_t>(g.net_pad_indices[lp])];
            if (pad.touches_point_on_layer(layer, pt, pad_tol)) {
                return static_cast<int>(lp);
            }
        }
        auto& ln = layer_nodes[layer];
        for (const auto& [existing_pt, nid] : ln) {
            if (norm(existing_pt - pt) <= kContactTolUm) return nid;
        }
        const int nid = static_cast<int>(g.nodes.size());
        g.nodes.push_back({pt, layer, false, -1, -1});
        g.adj.emplace_back();
        ln.emplace_back(pt, nid);
        return nid;
    };

    for (auto& [layer, pts] : layer_points) {
        std::sort(pts.begin(), pts.end(),
                  [](Vec2 a, Vec2 b) { return std::tie(a.x, a.y) < std::tie(b.x, b.y); });
        std::vector<Vec2> uniq;
        for (Vec2 p : pts) {
            if (uniq.empty() || norm(p - uniq.back()) > 0.5) uniq.push_back(p);
        }
        pts.swap(uniq);
    }

    // Connect segment edges.
    for (int si : seg_ids) {
        const auto& s = model.segments[static_cast<std::size_t>(si)];
        const double hw_s = 0.5 * s.width_um;
        const auto& pts = layer_points[s.layer];
        std::vector<std::pair<double, Vec2>> cuts;
        for (Vec2 pt : pts) {
            if (dist_point_segment(pt, s.a, s.b) <= hw_s + kContactTolUm) {
                cuts.emplace_back(norm(pt - s.a), pt);
            }
        }
        std::sort(cuts.begin(), cuts.end(),
                  [](const auto& a, const auto& b) {
                      return std::tie(a.first, a.second.x, a.second.y) <
                             std::tie(b.first, b.second.x, b.second.y);
                  });
        for (std::size_t k = 1; k < cuts.size(); ++k) {
            const Vec2 pa = cuts[k - 1].second;
            const Vec2 pb = cuts[k].second;
            const int na = find_or_create_node(s.layer, pa, hw_s + kContactTolUm);
            const int nb = find_or_create_node(s.layer, pb, hw_s + kContactTolUm);
            if (na == nb) continue;
            const double len_mm = norm(pb - pa) / 1000.0;
            add_edge(na, nb, len_mm, false, si, -1, -1);
        }
    }

    // Connect via barrel edges across spanned layers and to nearby same-layer track vertices.
    for (int vi : via_ids) {
        const auto& v = model.vias[static_cast<std::size_t>(vi)];
        const double vr = 0.5 * v.diameter_um;
        int prev_node = -1;
        for (int l = v.from_layer; l <= v.to_layer; ++l) {
            const int cur_node = find_or_create_node(l, v.pos_um, vr + kContactTolUm);
            // Link to any track node on layer l physically inside the via annular ring.
            for (const auto& [pt, nid] : layer_nodes[l]) {
                if (nid != cur_node && norm(pt - v.pos_um) <= vr + kContactTolUm) {
                    add_edge(cur_node, nid, norm(pt - v.pos_um) / 1000.0, false, -1, vi, -1);
                }
            }
            if (prev_node >= 0 && l > v.from_layer) {
                add_edge(prev_node, cur_node, model.z_distance_mm(l - 1, l), true, -1, vi, -1);
            }
            prev_node = cur_node;
        }
    }

    // Connect filled zone polygons using interior visibility / bounded geodesic graphs.
    for (int zi : zone_ids) {
        const auto& z = model.zones[static_cast<std::size_t>(zi)];
        std::vector<int> contacts;

        // 1. Pads touching this filled polygon on z.layer.
        if (z.connects_pads) {
            for (std::size_t lp = 0; lp < g.net_pad_indices.size(); ++lp) {
                const auto& pad = model.pads[static_cast<std::size_t>(g.net_pad_indices[lp])];
                if (pad.touches_polygon_on_layer(z.layer, z.shape, z.thermal_connect_tol_um)) {
                    contacts.push_back(static_cast<int>(lp));
                }
            }
        }
        // 2. Track and via nodes on z.layer touching this filled polygon.
        for (const auto& [pt, nid] : layer_nodes[z.layer]) {
            if (point_in_or_on_zone(pt, z, kContactTolUm)) {
                contacts.push_back(nid);
                if (g.nodes[static_cast<std::size_t>(nid)].zone_idx < 0) {
                    g.nodes[static_cast<std::size_t>(nid)].zone_idx = zi;
                }
            }
        }
        std::sort(contacts.begin(), contacts.end());
        contacts.erase(std::unique(contacts.begin(), contacts.end()), contacts.end());

        auto& znodes = g.zone_nodes[zi];
        for (int nid : contacts) znodes.push_back(nid);
        if (contacts.size() < 2) continue;

        std::size_t vertices = z.pts.size();
        for (const auto& hole : z.shape.holes) vertices += hole.pts.size();
        if (vertices <= kMaxExactVisVerts) {
            // Exact visibility graph over contacts + polygon boundary vertices.
            std::vector<int> vis_nodes = contacts;
            auto add_vertex = [&](Vec2 vpt) {
                for (int cid : vis_nodes) {
                    if (norm(g.nodes[static_cast<std::size_t>(cid)].pos_um - vpt) <= kContactTolUm) {
                        return;
                    }
                }
                const int nid = static_cast<int>(g.nodes.size());
                g.nodes.push_back({vpt, z.layer, false, -1, zi});
                g.adj.emplace_back();
                vis_nodes.push_back(nid);
                znodes.push_back(nid);
            };
            for (Vec2 pt : z.pts) add_vertex(pt);
            for (const auto& hole : z.shape.holes)
                for (Vec2 pt : hole.pts) add_vertex(pt);
            for (std::size_t i = 0; i < vis_nodes.size(); ++i) {
                const int ui = vis_nodes[i];
                const Vec2 pu = g.nodes[static_cast<std::size_t>(ui)].pos_um;
                for (std::size_t j = i + 1; j < vis_nodes.size(); ++j) {
                    const int vi = vis_nodes[j];
                    const Vec2 pv = g.nodes[static_cast<std::size_t>(vi)].pos_um;
                    if (segment_inside_zone(pu, pv, z)) {
                        add_edge(ui, vi, norm(pv - pu) / 1000.0, false, -1, -1, zi);
                    }
                }
            }
        } else {
            // Bounded deterministic 32x32 grid inside the zone bbox for huge polygons.
            const Box bb = z.shape.bbox();
            constexpr int kGridN = 32;
            const double dx = std::max(1.0, (bb.x1 - bb.x0) / static_cast<double>(kGridN));
            const double dy = std::max(1.0, (bb.y1 - bb.y0) / static_cast<double>(kGridN));
            std::vector<int> grid_id(static_cast<std::size_t>((kGridN + 1) * (kGridN + 1)), -1);
            for (int gy = 0; gy <= kGridN; ++gy) {
                for (int gx = 0; gx <= kGridN; ++gx) {
                    const Vec2 pt{bb.x0 + gx * dx, bb.y0 + gy * dy};
                    if (!point_in_or_on_zone(pt, z, 0.5)) continue;
                    const int nid = static_cast<int>(g.nodes.size());
                    g.nodes.push_back({pt, z.layer, false, -1, zi});
                    g.adj.emplace_back();
                    grid_id[static_cast<std::size_t>(gy * (kGridN + 1) + gx)] = nid;
                    znodes.push_back(nid);
                }
            }
            constexpr int kDx[4] = {1, 0, 1, -1};
            constexpr int kDy[4] = {0, 1, 1, 1};
            for (int gy = 0; gy <= kGridN; ++gy) {
                for (int gx = 0; gx <= kGridN; ++gx) {
                    const int u = grid_id[static_cast<std::size_t>(gy * (kGridN + 1) + gx)];
                    if (u < 0) continue;
                    for (int d = 0; d < 4; ++d) {
                        const int nx = gx + kDx[d];
                        const int ny = gy + kDy[d];
                        if (nx < 0 || nx > kGridN || ny < 0 || ny > kGridN) continue;
                        const int v = grid_id[static_cast<std::size_t>(ny * (kGridN + 1) + nx)];
                        if (v < 0) continue;
                        const Vec2 pu = g.nodes[static_cast<std::size_t>(u)].pos_um;
                        const Vec2 pv = g.nodes[static_cast<std::size_t>(v)].pos_um;
                        if (segment_inside_zone(pu, pv, z)) {
                            add_edge(u, v, norm(pv - pu) / 1000.0, false, -1, -1, zi);
                        }
                    }
                }
            }
            for (int cid : contacts) {
                const Vec2 pc = g.nodes[static_cast<std::size_t>(cid)].pos_um;
                // Direct contact-to-contact visibility if unobstructed.
                for (int other : contacts) {
                    if (other <= cid) continue;
                    const Vec2 po = g.nodes[static_cast<std::size_t>(other)].pos_um;
                    if (segment_inside_zone(pc, po, z)) {
                        add_edge(cid, other, norm(po - pc) / 1000.0, false, -1, -1, zi);
                    }
                }
                // Connect contact to nearest visible grid cell.
                int best_g = -1;
                double best_d = std::numeric_limits<double>::infinity();
                for (int gid : grid_id) {
                    if (gid < 0) continue;
                    const double d = norm(g.nodes[static_cast<std::size_t>(gid)].pos_um - pc);
                    if (d < best_d && segment_inside_zone(pc, g.nodes[static_cast<std::size_t>(gid)].pos_um, z)) {
                        best_d = d;
                        best_g = gid;
                    }
                }
                if (best_g >= 0) add_edge(cid, best_g, best_d / 1000.0, false, -1, -1, zi);
            }
        }
    }

    return g;
}

// Compute the set of main load-carrying copper vertices in `g` excluding `sense_pad_node`.
// Uses Tarjan biconnected-component decomposition + leaf pruning on the block-cut tree
// so dangling stubs and sense-branch loops are cleanly excluded while every vertex on
// any simple path between two power/load pads stays in `in_main`.
std::vector<uint8_t> extract_main_load_copper(const CopperNetGraph& g,
                                              int sense_pad_node,
                                              const std::set<int>& allowed_set,
                                              const std::set<int>& forbidden_set) {
    const std::size_t n = g.nodes.size();
    std::vector<uint8_t> in_main(n, 0);
    std::vector<uint8_t> is_power_pad(n, 0);
    int power_pad_count = 0;
    for (std::size_t lp = 0; lp < g.net_pad_indices.size(); ++lp) {
        if (static_cast<int>(lp) == sense_pad_node) continue;
        is_power_pad[lp] = 1;
        in_main[lp] = 1;
        ++power_pad_count;
    }

    // Any filled zone touching a forbidden pad or >= 2 power pads is main load copper.
    for (const auto& [zi, znodes] : g.zone_nodes) {
        (void)zi;
        int pcount = 0;
        bool hits_forbidden = false;
        bool hits_non_allowed_power = false;
        for (int nid : znodes) {
            if (nid >= 0 && static_cast<std::size_t>(nid) < n && is_power_pad[static_cast<std::size_t>(nid)]) {
                ++pcount;
                if (forbidden_set.count(nid)) hits_forbidden = true;
                if (!allowed_set.count(nid)) hits_non_allowed_power = true;
            }
        }
        if (hits_forbidden || pcount >= 2 || (hits_non_allowed_power && pcount >= 1)) {
            for (int nid : znodes) {
                if (nid >= 0 && static_cast<std::size_t>(nid) < n && nid != sense_pad_node) {
                    in_main[static_cast<std::size_t>(nid)] = 1;
                }
            }
        }
    }

    if (power_pad_count < 2) return in_main;

    // Build Tarjan biconnected components of G \ {sense_pad_node}.
    std::vector<int> tin(n, -1);
    std::vector<int> low(n, -1);
    int timer = 0;
    std::vector<std::pair<int, int>> edge_stack;
    std::vector<std::vector<int>> blocks;

    auto dfs = [&](auto& self, int u, int parent) -> void {
        tin[static_cast<std::size_t>(u)] = low[static_cast<std::size_t>(u)] = timer++;
        for (const auto& e : g.adj[static_cast<std::size_t>(u)]) {
            const int v = e.to;
            if (v == sense_pad_node || v == parent) continue;
            if (tin[static_cast<std::size_t>(v)] == -1) {
                edge_stack.emplace_back(u, v);
                self(self, v, u);
                low[static_cast<std::size_t>(u)] =
                    std::min(low[static_cast<std::size_t>(u)], low[static_cast<std::size_t>(v)]);
                if (low[static_cast<std::size_t>(v)] >= tin[static_cast<std::size_t>(u)]) {
                    std::vector<int> comp;
                    while (!edge_stack.empty()) {
                        const auto [a, b] = edge_stack.back();
                        edge_stack.pop_back();
                        comp.push_back(a);
                        comp.push_back(b);
                        if (a == u && b == v) break;
                    }
                    std::sort(comp.begin(), comp.end());
                    comp.erase(std::unique(comp.begin(), comp.end()), comp.end());
                    if (!comp.empty()) blocks.push_back(std::move(comp));
                }
            } else if (tin[static_cast<std::size_t>(v)] < tin[static_cast<std::size_t>(u)]) {
                edge_stack.emplace_back(u, v);
                low[static_cast<std::size_t>(u)] =
                    std::min(low[static_cast<std::size_t>(u)], tin[static_cast<std::size_t>(v)]);
            }
        }
    };

    for (std::size_t i = 0; i < n; ++i) {
        if (static_cast<int>(i) == sense_pad_node || tin[i] != -1) continue;
        dfs(dfs, static_cast<int>(i), -1);
    }

    // Build bipartite block-cut tree: vertex nodes [0..n-1], block nodes [n..n+B-1].
    const std::size_t nb = blocks.size();
    const std::size_t total = n + nb;
    std::vector<std::vector<std::size_t>> bct(total);
    for (std::size_t bi = 0; bi < nb; ++bi) {
        for (int v : blocks[bi]) {
            bct[static_cast<std::size_t>(v)].push_back(n + bi);
            bct[n + bi].push_back(static_cast<std::size_t>(v));
        }
    }

    // Prune leaves of the block-cut tree that are not power pads.
    std::vector<int> deg(total, 0);
    std::vector<uint8_t> removed(total, 0);
    std::queue<std::size_t> q;
    for (std::size_t u = 0; u < total; ++u) {
        deg[u] = static_cast<int>(bct[u].size());
        if (deg[u] == 0) {
            removed[u] = 1;
        } else if (deg[u] == 1 && (u >= n || !is_power_pad[u])) {
            q.push(u);
        }
    }
    while (!q.empty()) {
        const std::size_t u = q.front();
        q.pop();
        if (removed[u]) continue;
        removed[u] = 1;
        for (std::size_t w : bct[u]) {
            if (removed[w]) continue;
            --deg[w];
            if (deg[w] <= 1 && (w >= n || !is_power_pad[w])) {
                q.push(w);
            }
        }
    }

    // Every vertex inside a surviving block lies on a simple path between power pads.
    for (std::size_t bi = 0; bi < nb; ++bi) {
        if (removed[n + bi]) continue;
        for (int v : blocks[bi]) {
            if (v >= 0 && static_cast<std::size_t>(v) < n && v != sense_pad_node) {
                in_main[static_cast<std::size_t>(v)] = 1;
            }
        }
    }

    return in_main;
}

struct ShortestPathResult {
    bool connected = false;
    double length_mm = 0.0;
    double via_barrel_mm = 0.0;
    int vias = 0;
};

ShortestPathResult shortest_copper_path(const CopperNetGraph& g, int src_node, int dst_node) {
    ShortestPathResult res;
    const std::size_t n = g.nodes.size();
    if (src_node < 0 || dst_node < 0 ||
        static_cast<std::size_t>(src_node) >= n ||
        static_cast<std::size_t>(dst_node) >= n) {
        return res;
    }
    if (src_node == dst_node) {
        res.connected = true;
        return res;
    }
    constexpr double kInf = 1e300;
    std::vector<double> dist(n, kInf);
    std::vector<int> prev_node(n, -1);
    std::vector<NetGraphEdge> prev_edge(n);

    using QItem = std::pair<double, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    dist[static_cast<std::size_t>(src_node)] = 0.0;
    pq.emplace(0.0, src_node);

    while (!pq.empty()) {
        const auto [d, u] = pq.top();
        pq.pop();
        if (d > dist[static_cast<std::size_t>(u)] + 1e-12) continue;
        if (u == dst_node) break;
        for (const auto& e : g.adj[static_cast<std::size_t>(u)]) {
            const double nd = d + e.length_mm;
            if (nd + 1e-12 < dist[static_cast<std::size_t>(e.to)]) {
                dist[static_cast<std::size_t>(e.to)] = nd;
                prev_node[static_cast<std::size_t>(e.to)] = u;
                prev_edge[static_cast<std::size_t>(e.to)] = e;
                pq.emplace(nd, e.to);
            }
        }
    }

    if (dist[static_cast<std::size_t>(dst_node)] >= kInf * 0.5) return res;
    res.connected = true;
    res.length_mm = dist[static_cast<std::size_t>(dst_node)];
    std::set<int> used_vias;
    for (int cur = dst_node; cur != src_node && cur >= 0; cur = prev_node[static_cast<std::size_t>(cur)]) {
        const auto& pe = prev_edge[static_cast<std::size_t>(cur)];
        if (pe.is_via) {
            res.via_barrel_mm += pe.length_mm;
            if (pe.via_idx >= 0) used_vias.insert(pe.via_idx);
        }
    }
    res.vias = static_cast<int>(used_vias.size());
    return res;
}

struct QuietPrimitive {
    std::string net;
    std::string zone_name;
    int from_layer = 0;
    int to_layer = 0;
    Shape shape;
};

std::vector<QuietPrimitive> collect_quiet_aggressors(const CopperBoardModel& model,
                                                     const QuietKeepAwaySpec& spec) {
    std::vector<QuietPrimitive> out;
    auto net_ok = [&](const std::string& net_name) -> bool {
        if (spec.net.empty()) return true;
        return glob_match(spec.net, net_name);
    };
    auto zone_ok = [&](const std::string& zname) -> bool {
        if (spec.zone_name.empty()) return true;
        return glob_match(spec.zone_name, zname);
    };

    for (const auto& z : model.zones) {
        if (!net_ok(z.net) || !zone_ok(z.zone_name)) continue;
        out.push_back({z.net, z.zone_name, z.layer, z.layer, z.shape});
    }
    if (!spec.zone_name.empty()) return out;

    for (const auto& s : model.segments) {
        if (!net_ok(s.net)) continue;
        out.push_back({s.net, {}, s.layer, s.layer, Shape::capsule(s.a, s.b, 0.5 * s.width_um)});
    }
    for (const auto& v : model.vias) {
        if (!net_ok(v.net)) continue;
        out.push_back({v.net, {}, v.from_layer, v.to_layer, Shape::circle(v.pos_um, 0.5 * v.diameter_um)});
    }
    for (const auto& pad : model.pads) {
        if (!net_ok(pad.net)) continue;
        const int max_l = std::max(0, static_cast<int>(model.layer_names.size()) - 1);
        for (const auto& ls : pad.shapes) {
            const int l0 = ls.layer < 0 ? 0 : ls.layer;
            const int l1 = ls.layer < 0 ? max_l : ls.layer;
            out.push_back({pad.net, {}, l0, l1, ls.shape});
        }
    }
    return out;
}

SenseTapAuditResult evaluate_sense_tap_contract(const CopperBoardModel& model,
                                                const SenseTapContract& contract,
                                                std::map<std::string, CopperNetGraph>& graph_cache) {
    SenseTapAuditResult res;
    res.contract_name = contract.name.empty() ? contract.sense_pin : contract.name;
    res.sense_pin = contract.sense_pin;
    res.tap_radius_um = contract.tap_radius_um;

    // Locate sense_pin pad.
    int sense_model_pad = -1;
    for (std::size_t pi = 0; pi < model.pads.size(); ++pi) {
        if (!contract.net.empty() && model.pads[pi].net != contract.net) continue;
        if (model.pads[pi].matches(contract.sense_pin)) {
            sense_model_pad = static_cast<int>(pi);
            break;
        }
    }
    if (sense_model_pad < 0) {
        res.passed = false;
        SenseTapViolation v;
        v.contract_name = res.contract_name;
        v.net = contract.net;
        v.sense_pin = contract.sense_pin;
        v.tap_radius_um = contract.tap_radius_um;
        v.reason = "Sense pin not found on board: " + contract.sense_pin;
        res.tap_violations.push_back(std::move(v));
        return res;
    }

    const std::string net_name = contract.net.empty()
                                     ? model.pads[static_cast<std::size_t>(sense_model_pad)].net
                                     : contract.net;
    res.net = net_name;
    if (net_name.empty()) {
        res.passed = false;
        SenseTapViolation v;
        v.contract_name = res.contract_name;
        v.sense_pin = contract.sense_pin;
        v.tap_radius_um = contract.tap_radius_um;
        v.reason = "Sense pin has no assigned net: " + contract.sense_pin;
        res.tap_violations.push_back(std::move(v));
        return res;
    }

    auto git = graph_cache.find(net_name);
    if (git == graph_cache.end()) {
        git = graph_cache.emplace(net_name, build_net_copper_graph(model, net_name)).first;
    }
    const CopperNetGraph& g = git->second;

    int sense_local = -1;
    std::set<int> allowed_local;
    std::set<int> forbidden_local;
    for (std::size_t lp = 0; lp < g.net_pad_indices.size(); ++lp) {
        const int mp = g.net_pad_indices[lp];
        const auto& pad = model.pads[static_cast<std::size_t>(mp)];
        if (mp == sense_model_pad) sense_local = static_cast<int>(lp);
        for (const auto& a : contract.allowed_tap_pads) {
            if (pad.matches(a)) allowed_local.insert(static_cast<int>(lp));
        }
        for (const auto& f : contract.forbidden_shared_load_pads) {
            if (pad.matches(f)) forbidden_local.insert(static_cast<int>(lp));
        }
    }

    // Track sense-branch copper primitives for quiet-zone envelope checking.
    std::set<int> sense_seg_indices;
    std::set<int> sense_via_indices;

    if (!contract.allowed_tap_pads.empty()) {
        res.tap_checked = true;
        if (allowed_local.empty()) {
            res.passed = false;
            SenseTapViolation v;
            v.contract_name = res.contract_name;
            v.net = net_name;
            v.sense_pin = contract.sense_pin;
            v.tap_radius_um = contract.tap_radius_um;
            v.reason = "No allowed tap pad exists on net " + net_name;
            res.tap_violations.push_back(std::move(v));
        } else {
            const std::vector<uint8_t> in_main =
                extract_main_load_copper(g, sense_local, allowed_local, forbidden_local);

            // Walk from sense_local and stop at every first-contact vertex of in_main.
            std::vector<uint8_t> visited(g.nodes.size(), 0);
            std::vector<int> first_junctions;
            std::queue<int> q;
            visited[static_cast<std::size_t>(sense_local)] = 1;
            q.push(sense_local);

            while (!q.empty()) {
                const int u = q.front();
                q.pop();
                for (const auto& e : g.adj[static_cast<std::size_t>(u)]) {
                    if (e.seg_idx >= 0) sense_seg_indices.insert(e.seg_idx);
                    if (e.via_idx >= 0) sense_via_indices.insert(e.via_idx);
                    const int v = e.to;
                    if (in_main[static_cast<std::size_t>(v)]) {
                        first_junctions.push_back(v);
                        continue;  // Stop at the first physical contact with main load copper.
                    }
                    if (!visited[static_cast<std::size_t>(v)]) {
                        visited[static_cast<std::size_t>(v)] = 1;
                        q.push(v);
                    }
                }
            }
            std::sort(first_junctions.begin(), first_junctions.end());
            first_junctions.erase(std::unique(first_junctions.begin(), first_junctions.end()),
                                  first_junctions.end());

            if (first_junctions.empty()) {
                res.passed = false;
                SenseTapViolation v;
                v.contract_name = res.contract_name;
                v.net = net_name;
                v.sense_pin = contract.sense_pin;
                v.junction_um = g.nodes[static_cast<std::size_t>(sense_local)].pos_um;
                v.junction_layer = model.layer_name(g.nodes[static_cast<std::size_t>(sense_local)].layer);
                v.tap_radius_um = contract.tap_radius_um;
                v.reason = "Sense pin " + contract.sense_pin + " is not physically connected to main copper of net " +
                           net_name;
                res.tap_violations.push_back(std::move(v));
            } else {
                // Evaluate every first-contact junction.
                double worst_dist = -1.0;
                for (int jnode : first_junctions) {
                    const NetGraphNode& jn = g.nodes[static_cast<std::size_t>(jnode)];
                    double best_allowed_d = std::numeric_limits<double>::infinity();
                    std::string best_allowed_label;
                    for (int al : allowed_local) {
                        const auto& apad = model.pads[static_cast<std::size_t>(g.net_pad_indices[static_cast<std::size_t>(al)])];
                        const double d = (jnode == al) ? 0.0 : apad.dist_to_point(jn.pos_um);
                        if (d < best_allowed_d) {
                            best_allowed_d = d;
                            best_allowed_label = canonical_pad_label(apad.ref, apad.pin);
                        }
                    }

                    bool hit_forbid = false;
                    std::string attached_label;
                    for (int fl : forbidden_local) {
                        const auto& fpad = model.pads[static_cast<std::size_t>(g.net_pad_indices[static_cast<std::size_t>(fl)])];
                        if (jnode == fl || fpad.dist_to_point(jn.pos_um) <= kContactTolUm) {
                            hit_forbid = true;
                            attached_label = canonical_pad_label(fpad.ref, fpad.pin);
                            break;
                        }
                    }
                    if (attached_label.empty() && jn.is_pad && jn.pad_idx >= 0) {
                        const auto& jpad = model.pads[static_cast<std::size_t>(g.net_pad_indices[static_cast<std::size_t>(jn.pad_idx)])];
                        attached_label = canonical_pad_label(jpad.ref, jpad.pin);
                    }

                    if (best_allowed_d > worst_dist) {
                        worst_dist = best_allowed_d;
                        res.first_junction_um = jn.pos_um;
                        res.first_junction_layer = model.layer_name(jn.layer);
                        res.dist_to_allowed_um = best_allowed_d;
                        res.nearest_allowed_pad = best_allowed_label;
                    }

                    if (hit_forbid || best_allowed_d > contract.tap_radius_um + kEpsilonUm) {
                        res.passed = false;
                        SenseTapViolation v;
                        v.contract_name = res.contract_name;
                        v.net = net_name;
                        v.sense_pin = contract.sense_pin;
                        v.attached_pad = attached_label;
                        v.junction_um = jn.pos_um;
                        v.junction_layer = model.layer_name(jn.layer);
                        v.dist_to_allowed_um = best_allowed_d;
                        v.tap_radius_um = contract.tap_radius_um;
                        v.hit_forbidden_pad = hit_forbid;
                        std::ostringstream msg;
                        msg.imbue(std::locale::classic());
                        msg << std::fixed << std::setprecision(1);
                        if (hit_forbid) {
                            msg << "SenseTapViolation: sense pin " << contract.sense_pin
                                << " taps forbidden shared load pad " << attached_label
                                << " (" << best_allowed_d << " um from allowed tap " << best_allowed_label
                                << ", limit " << contract.tap_radius_um << " um)";
                        } else {
                            msg << "SenseTapViolation: first junction on " << net_name << " is "
                                << best_allowed_d << " um from allowed tap " << best_allowed_label
                                << " (limit " << contract.tap_radius_um << " um)";
                        }
                        v.reason = msg.str();
                        res.tap_violations.push_back(std::move(v));
                    }
                }
            }
        }
    } else {
        // Pure quiet-zone contract on sense_pin's net: check all segments and vias of net_name.
        for (std::size_t si = 0; si < model.segments.size(); ++si) {
            if (model.segments[si].net == net_name) sense_seg_indices.insert(static_cast<int>(si));
        }
        for (std::size_t vi = 0; vi < model.vias.size(); ++vi) {
            if (model.vias[vi].net == net_name) sense_via_indices.insert(static_cast<int>(vi));
        }
    }

    // Add any extra declared quiet_sense_nets (for example "/FB" downstream of a divider on "/VOUT").
    if (!contract.quiet_sense_nets.empty()) {
        for (std::size_t si = 0; si < model.segments.size(); ++si) {
            for (const auto& pat : contract.quiet_sense_nets) {
                if (glob_match(pat, model.segments[si].net)) {
                    sense_seg_indices.insert(static_cast<int>(si));
                    break;
                }
            }
        }
        for (std::size_t vi = 0; vi < model.vias.size(); ++vi) {
            for (const auto& pat : contract.quiet_sense_nets) {
                if (glob_match(pat, model.vias[vi].net)) {
                    sense_via_indices.insert(static_cast<int>(vi));
                    break;
                }
            }
        }
    }

    // Evaluate quiet_keep_away envelopes against all collected sense copper primitives.
    if (!contract.quiet_keep_away.empty()) {
        res.quiet_checked = true;
        double min_measured = std::numeric_limits<double>::infinity();

        for (const auto& qspec : contract.quiet_keep_away) {
            const std::vector<QuietPrimitive> aggressors = collect_quiet_aggressors(model, qspec);
            if (aggressors.empty()) continue;

            auto check_sense_shape = [&](const std::string& snet, int sl0, int sl1,
                                         const Shape& sshape, Vec2 probe_pt) {
                for (const auto& agg : aggressors) {
                    if (agg.net == snet) continue;
                    int hit_sl = sl0;
                    int hit_ql = agg.from_layer;
                    bool is_vert = false;
                    if (!layer_span_matches(sl0, sl1, agg.from_layer, agg.to_layer,
                                            qspec.adjacent_layer_guard, qspec.all_layers_projection,
                                            hit_sl, hit_ql, is_vert)) {
                        continue;
                    }
                    const double d = dist_shape_shape(sshape, agg.shape);
                    if (d < min_measured) min_measured = d;
                    if (d < qspec.min_clearance_um - kEpsilonUm) {
                        res.passed = false;
                        QuietZoneViolation qv;
                        qv.contract_name = res.contract_name;
                        qv.sense_net = snet;
                        qv.quiet_net = agg.net;
                        qv.zone_name = agg.zone_name;
                        qv.sense_layer = model.layer_name(hit_sl);
                        qv.quiet_layer = model.layer_name(hit_ql);
                        qv.vertical_projection = is_vert;
                        qv.where_um = probe_pt;
                        qv.measured_clearance_um = d;
                        qv.min_clearance_um = qspec.min_clearance_um;
                        std::ostringstream msg;
                        msg.imbue(std::locale::classic());
                        msg << std::fixed << std::setprecision(1);
                        msg << "QuietZoneViolation: sense copper on " << snet << " (" << qv.sense_layer << ") "
                            << (is_vert ? "projects within " : "passes within ")
                            << d << " um of quiet keep-away " << agg.net;
                        if (!agg.zone_name.empty()) msg << " [" << agg.zone_name << "]";
                        msg << " (" << qv.quiet_layer << ", limit " << qspec.min_clearance_um << " um)";
                        qv.reason = msg.str();
                        res.quiet_violations.push_back(std::move(qv));
                    }
                }
            };

            for (int si : sense_seg_indices) {
                const auto& s = model.segments[static_cast<std::size_t>(si)];
                const Shape cap = Shape::capsule(s.a, s.b, 0.5 * s.width_um);
                check_sense_shape(s.net, s.layer, s.layer, cap, (s.a + s.b) * 0.5);
            }
            for (int vi : sense_via_indices) {
                const auto& v = model.vias[static_cast<std::size_t>(vi)];
                const Shape cir = Shape::circle(v.pos_um, 0.5 * v.diameter_um);
                check_sense_shape(v.net, v.from_layer, v.to_layer, cir, v.pos_um);
            }
        }

        if (std::isfinite(min_measured)) res.min_quiet_clearance_um = min_measured;
        std::sort(res.quiet_violations.begin(), res.quiet_violations.end(),
                  [](const QuietZoneViolation& a, const QuietZoneViolation& b) {
                      return std::tie(a.measured_clearance_um, a.sense_net, a.quiet_net,
                                      a.sense_layer, a.quiet_layer, a.where_um.x, a.where_um.y) <
                             std::tie(b.measured_clearance_um, b.sense_net, b.quiet_net,
                                      b.sense_layer, b.quiet_layer, b.where_um.x, b.where_um.y);
                  });
    }

    return res;
}

DecouplingLoopResult evaluate_decoupling_loop(const CopperBoardModel& model,
                                              const DecouplingLoopSpec& spec,
                                              std::map<std::string, CopperNetGraph>& graph_cache) {
    DecouplingLoopResult res;
    res.name = spec.name.empty() ? (spec.ic_supply_pin + "->" + spec.cap_supply_pad) : spec.name;
    res.role = spec.role.empty() ? "ic_local_bypass" : spec.role;
    res.ic_supply_pin = spec.ic_supply_pin;
    res.cap_supply_pad = spec.cap_supply_pad;
    res.cap_return_pad = spec.cap_return_pad;
    res.ic_return_pin = spec.ic_return_pin;
    res.max_loop_mm = spec.max_loop_mm;
    res.max_detour_ratio = spec.max_detour_ratio;

    auto find_pad = [&](std::string_view pspec) -> int {
        for (std::size_t i = 0; i < model.pads.size(); ++i) {
            if (model.pads[i].matches(pspec)) return static_cast<int>(i);
        }
        return -1;
    };

    const int p_ic_sup = find_pad(spec.ic_supply_pin);
    const int p_cap_sup = find_pad(spec.cap_supply_pad);
    const int p_cap_ret = find_pad(spec.cap_return_pad);
    const int p_ic_ret = find_pad(spec.ic_return_pin);
    if (p_ic_sup < 0 || p_cap_sup < 0 || p_cap_ret < 0 || p_ic_ret < 0) {
        res.passed = false;
        res.reason = "One or more decoupling loop pads were not found on board";
        return res;
    }

    const auto& pad_ic_sup = model.pads[static_cast<std::size_t>(p_ic_sup)];
    const auto& pad_cap_sup = model.pads[static_cast<std::size_t>(p_cap_sup)];
    const auto& pad_cap_ret = model.pads[static_cast<std::size_t>(p_cap_ret)];
    const auto& pad_ic_ret = model.pads[static_cast<std::size_t>(p_ic_ret)];

    res.supply_net = pad_ic_sup.net;
    res.return_net = pad_ic_ret.net;
    res.euclidean_loop_mm = (norm(pad_ic_sup.pos_um - pad_cap_sup.pos_um) +
                             norm(pad_cap_ret.pos_um - pad_ic_ret.pos_um)) / 1000.0;

    if (pad_ic_sup.net.empty() || pad_ic_sup.net != pad_cap_sup.net) {
        res.passed = false;
        res.reason = "IC supply pin and capacitor supply pad do not share one net";
        return res;
    }
    if (pad_ic_ret.net.empty() || pad_ic_ret.net != pad_cap_ret.net) {
        res.passed = false;
        res.reason = "IC return pin and capacitor return pad do not share one net";
        return res;
    }

    auto solve_leg = [&](const std::string& net_name, int model_pad_a, int model_pad_b) -> ShortestPathResult {
        auto git = graph_cache.find(net_name);
        if (git == graph_cache.end()) {
            git = graph_cache.emplace(net_name, build_net_copper_graph(model, net_name)).first;
        }
        const CopperNetGraph& g = git->second;
        int la = -1;
        int lb = -1;
        for (std::size_t lp = 0; lp < g.net_pad_indices.size(); ++lp) {
            if (g.net_pad_indices[lp] == model_pad_a) la = static_cast<int>(lp);
            if (g.net_pad_indices[lp] == model_pad_b) lb = static_cast<int>(lp);
        }
        return shortest_copper_path(g, la, lb);
    };

    const ShortestPathResult sup = solve_leg(res.supply_net, p_ic_sup, p_cap_sup);
    const ShortestPathResult ret = solve_leg(res.return_net, p_cap_ret, p_ic_ret);

    res.supply_connected = sup.connected;
    res.return_connected = ret.connected;
    res.supply_leg_mm = sup.length_mm;
    res.return_leg_mm = ret.length_mm;
    res.supply_vias = sup.vias;
    res.return_vias = ret.vias;
    res.via_barrel_mm = sup.via_barrel_mm + ret.via_barrel_mm;
    res.total_loop_mm = res.supply_leg_mm + res.return_leg_mm;
    res.detour_ratio = res.total_loop_mm / std::max(res.euclidean_loop_mm, 1e-6);

    if (!res.supply_connected || !res.return_connected) {
        res.passed = false;
        res.reason = !res.supply_connected ? "Supply decoupling leg is not physically connected"
                                           : "Return decoupling leg is not physically connected";
        return res;
    }

    std::ostringstream reason;
    reason.imbue(std::locale::classic());
    reason << std::fixed << std::setprecision(3);
    bool ok = true;
    if (res.total_loop_mm > spec.max_loop_mm + 1e-6) {
        ok = false;
        reason << "Routed decoupling loop " << res.total_loop_mm << " mm exceeds max_loop_mm "
               << spec.max_loop_mm << " mm (Euclidean " << res.euclidean_loop_mm
               << " mm, detour ratio " << res.detour_ratio << "x)";
    }
    if (spec.max_detour_ratio && res.detour_ratio > *spec.max_detour_ratio + 1e-6) {
        if (!ok) reason << "; ";
        ok = false;
        reason << "Decoupling loop detour ratio " << res.detour_ratio << "x exceeds limit "
               << *spec.max_detour_ratio << "x";
    }
    res.passed = ok;
    res.reason = ok ? "OK" : reason.str();
    return res;
}

SenseTapBoardAuditReport run_audit_on_model(const CopperBoardModel& model,
                                            const std::vector<SenseTapContract>& contracts,
                                            const std::vector<DecouplingLoopSpec>& decoupling_loops) {
    SenseTapBoardAuditReport report;
    report.schema_version = kSenseTapSchemaVersion;
    std::map<std::string, CopperNetGraph> graph_cache;

    for (const auto& c : contracts) {
        report.sense_taps.push_back(evaluate_sense_tap_contract(model, c, graph_cache));
    }
    for (const auto& d : decoupling_loops) {
        report.decoupling_loops.push_back(evaluate_decoupling_loop(model, d, graph_cache));
    }
    return report;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

const char* sense_tap_issue_kind_name(SenseTapIssueKind kind) {
    switch (kind) {
        case SenseTapIssueKind::SenseTapViolation: return "SenseTapViolation";
        case SenseTapIssueKind::QuietZoneViolation: return "QuietZoneViolation";
    }
    return "SenseTapViolation";
}

bool split_pad_spec(std::string_view spec, std::string& out_ref, std::string& out_pin) {
    out_ref.clear();
    out_pin.clear();
    if (spec.empty()) return false;
    const std::size_t colon = spec.find(':');
    if (colon != std::string_view::npos) {
        if (colon == 0 || colon + 1 >= spec.size()) return false;
        out_ref = std::string(spec.substr(0, colon));
        out_pin = std::string(spec.substr(colon + 1));
        return true;
    }
    const std::size_t dash = spec.rfind('-');
    if (dash != std::string_view::npos && dash > 0 && dash + 1 < spec.size()) {
        out_ref = std::string(spec.substr(0, dash));
        out_pin = std::string(spec.substr(dash + 1));
        return true;
    }
    return false;
}

bool board_pad_matches(const Pad& pad, std::string_view spec) {
    if (spec == pad.ref + ":" + pad.pin || spec == pad.ref + "-" + pad.pin) return true;
    std::string ref, pin;
    return split_pad_spec(spec, ref, pin) && ref == pad.ref && pin == pad.pin;
}

bool kicad_pad_matches(const KiCadPad& pad, std::string_view spec) {
    std::string ref, pin;
    if (!split_pad_spec(spec, ref, pin)) return false;
    if (ref != pad.footprint_ref) return false;
    if (pin == pad.pad_number) return true;
    if (!pad.pin_function.empty() && pin == pad.pin_function) return true;
    return false;
}

namespace {
// Clip the trace centre line to the foil. The topology graph merges all
// contacts on a pad into one node and cannot give this coordinate.
std::optional<Vec2> foil_entry(const ShuntSide& side, Vec2 a, Vec2 b) {
    const auto inside = [&](Vec2 p) {
        return side.pads.front().contains(p) ||
               std::any_of(side.pours.begin(), side.pours.end(), [&](Box box) { return box.contains(p); });
    };
    if (inside(a) == inside(b)) return std::nullopt;
    if (inside(a)) std::swap(a, b);

    const Vec2 d = b - a;
    if (!std::isfinite(d.x) || !std::isfinite(d.y)) return std::nullopt;
    std::vector<std::pair<double, double>> spans;
    double earliest = std::numeric_limits<double>::infinity();
    Vec2 entry;
    auto clip = [&](Box box) {
        if (!conduction_detail::valid(box)) return;
        double last = 1;
        auto slab = [&](double lo, double hi, double start, double delta) {
            if (delta == 0)
                return lo <= start && start <= hi ? 0.0 : std::numeric_limits<double>::infinity();
            if (delta < 0) std::swap(lo, hi);
            last = std::min(last, (hi - start) / delta);
            return (lo - start) / delta;
        };
        const double tx = slab(box.x0, box.x1, a.x, d.x);
        const double ty = slab(box.y0, box.y1, a.y, d.y);
        const double first = std::max({0., tx, ty});
        if (first > last) return;
        spans.emplace_back(first, last);
        if (first < earliest) {
            earliest = first;
            entry = a + d * first;
            // Use the exact face coordinate to avoid a thin mesh cell from roundoff.
            if (tx == first && d.x != 0) entry.x = d.x > 0 ? box.x0 : box.x1;
            if (ty == first && d.y != 0) entry.y = d.y > 0 ? box.y0 : box.y1;
        }
    };
    clip(side.pads.front());
    for (Box box : side.pours) clip(box);

    // Reject a trace that leaves the foil and enters it again.
    if (spans.empty()) return std::nullopt;
    std::sort(spans.begin(), spans.end());
    double end = spans.front().second;
    for (const auto& span : spans) {
        if (span.first > end) return std::nullopt;
        end = std::max(end, span.second);
    }
    return entry;
}

bool bind_shunt_side(const KiCadPcb& pcb, const ShuntBoardTap& tap, ShuntSide& side) {
    if (!side.pads.empty() || !side.taps.empty() || tap.segment >= pcb.segments.size()) return false;
    const auto& trace = pcb.segments[tap.segment];
    const KiCadPad* land = nullptr;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!kicad_pad_matches(pad, tap.pad)) continue;
            if (land || fp.dnp) return false;
            land = &pad;
        }
    }
    if (!land || land->pad_type != "smd" || land->pad_shape != "rect" ||
        !(land->size_um.x > 0 && land->size_um.y > 0) ||
        std::fmod(land->rotation_deg, 90.0) != 0 || !land->on_layer(trace.layer) ||
        trace.net_name.empty() || trace.net_name != land->net_name ||
        !(trace.width_um > 0) || !std::isfinite(trace.width_um))
        return false;
    side.pads.push_back(land->copper_shape_world().bbox());
    const auto entry = foil_entry(side, trace.start_um, trace.end_um);
    if (!entry) return false;
    side.taps.push_back({*entry, 0});
    return true;
}
}  // namespace

ShuntSpreadingAudit audit_shunt_spreading_kicad(const KiCadPcb& pcb, ShuntFixture fixture,
                                               const ShuntBoardTap& positive, const ShuntBoardTap& negative,
                                               const SenseChain& chain, const LowSidePwm& pwm) {
    if (!bind_shunt_side(pcb, positive, fixture.positive) || !bind_shunt_side(pcb, negative, fixture.negative) ||
        pcb.segments[positive.segment].net_name == pcb.segments[negative.segment].net_name) {
        ShuntSpreadingAudit result;
        result.issue = ShuntIssue::invalid_entry;
        return result;
    }
    return audit_shunt_spreading(fixture, chain, pwm);
}

int SenseTapBoardAuditReport::total_tap_violations() const {
    int count = 0;
    for (const auto& s : sense_taps) count += static_cast<int>(s.tap_violations.size());
    return count;
}

int SenseTapBoardAuditReport::total_quiet_violations() const {
    int count = 0;
    for (const auto& s : sense_taps) count += static_cast<int>(s.quiet_violations.size());
    return count;
}

int SenseTapBoardAuditReport::total_decoupling_failures() const {
    int count = 0;
    for (const auto& d : decoupling_loops) {
        if (!d.passed) ++count;
    }
    return count;
}

bool SenseTapBoardAuditReport::passed() const {
    return total_tap_violations() == 0 && total_quiet_violations() == 0 && total_decoupling_failures() == 0;
}

SenseTapBoardAuditReport audit_sense_taps_kicad(const KiCadPcb& pcb,
                                                const std::vector<SenseTapContract>& contracts,
                                                const std::vector<DecouplingLoopSpec>& decoupling_loops) {
    if (contracts.empty() && decoupling_loops.empty()) return {};
    const CopperBoardModel model = build_model_from_kicad(pcb);
    return run_audit_on_model(model, contracts, decoupling_loops);
}

SenseTapBoardAuditReport audit_sense_taps_board(const Board& board,
                                                const RouteResult& result,
                                                const std::vector<SenseTapContract>& contracts,
                                                const std::vector<DecouplingLoopSpec>& decoupling_loops) {
    if (contracts.empty() && decoupling_loops.empty()) return {};
    if (result.fixed_wire_removed.empty() && result.fixed_via_removed.empty())
        return detail::audit_sense_taps_written(board, result, contracts, decoupling_loops);
    return detail::audit_sense_taps_written(detail::board_as_written(board, result), result, contracts, decoupling_loops);
}

SenseTapBoardAuditReport detail::audit_sense_taps_written(
    const Board& written, const RouteResult& result, const std::vector<SenseTapContract>& contracts,
    const std::vector<DecouplingLoopSpec>& decoupling_loops) {
    const CopperBoardModel model = build_model_from_board(written, result);
    return run_audit_on_model(model, contracts, decoupling_loops);
}

void detail::audit_sense_taps_board_into_violations(
    const Board& board, const RouteResult& result, const std::vector<SenseTapContract>& contracts,
    std::vector<Violation>& out_violations) {
    if (contracts.empty()) return;
    // In verify_routes(), enforce all tap contracts and all hard quiet_keep_away rules;
    // soft quiet_keep_away rules (hard == false) remain advisory in audit_sense_taps_board().
    std::vector<SenseTapContract> hard_contracts;
    hard_contracts.reserve(contracts.size());
    for (const auto& c : contracts) {
        SenseTapContract hc = c;
        hc.quiet_keep_away.erase(
            std::remove_if(hc.quiet_keep_away.begin(), hc.quiet_keep_away.end(),
                           [](const QuietKeepAwaySpec& q) { return !q.hard; }),
            hc.quiet_keep_away.end());
        if (!hc.allowed_tap_pads.empty() || !hc.quiet_keep_away.empty()) {
            hard_contracts.push_back(std::move(hc));
        }
    }
    const SenseTapBoardAuditReport rep = audit_sense_taps_written(board, result, hard_contracts);
    for (const auto& st : rep.sense_taps) {
        const int net_idx = board.net_index(st.net);
        for (const auto& tv : st.tap_violations) {
            out_violations.push_back({tv.reason, net_idx, -1, tv.junction_um});
        }
        for (const auto& qv : st.quiet_violations) {
            const int sna = board.net_index(qv.sense_net);
            const int snb = board.net_index(qv.quiet_net);
            out_violations.push_back({qv.reason, sna, snb, qv.where_um});
        }
    }
}

std::string format_sense_tap_audit_json(const SenseTapBoardAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "    \"schema_version\": " << report.schema_version << ",\n";
    o << "    \"passed\": " << (report.passed() ? "true" : "false") << ",\n";
    o << "    \"tap_violation_count\": " << report.total_tap_violations() << ",\n";
    o << "    \"quiet_violation_count\": " << report.total_quiet_violations() << ",\n";
    o << "    \"decoupling_failure_count\": " << report.total_decoupling_failures() << ",\n";

    o << "    \"sense_taps\": [";
    for (std::size_t i = 0; i < report.sense_taps.size(); ++i) {
        const auto& s = report.sense_taps[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"contract_name\":" << json_escape(s.contract_name) << ","
          << "\"net\":" << json_escape(s.net) << ","
          << "\"sense_pin\":" << json_escape(s.sense_pin) << ","
          << "\"passed\":" << (s.passed ? "true" : "false") << ","
          << "\"tap_checked\":" << (s.tap_checked ? "true" : "false") << ","
          << "\"quiet_checked\":" << (s.quiet_checked ? "true" : "false") << ","
          << "\"nearest_allowed_pad\":" << (s.nearest_allowed_pad.empty() ? "null" : json_escape(s.nearest_allowed_pad)) << ","
          << "\"first_junction_mm\":";
        if (s.first_junction_um) {
            o << "[" << json_num(s.first_junction_um->x / 1000.0, 4) << ","
              << json_num(s.first_junction_um->y / 1000.0, 4) << "]";
        } else {
            o << "null";
        }
        o << ",\"first_junction_layer\":"
          << (s.first_junction_layer.empty() ? "null" : json_escape(s.first_junction_layer))
          << ",\"dist_to_allowed_um\":" << json_opt_num(s.dist_to_allowed_um, 1.0, 2)
          << ",\"tap_radius_um\":" << json_num(s.tap_radius_um, 2)
          << ",\"min_quiet_clearance_um\":" << json_opt_num(s.min_quiet_clearance_um, 1.0, 2)
          << ",\"tap_violations\":[";
        for (std::size_t j = 0; j < s.tap_violations.size(); ++j) {
            const auto& tv = s.tap_violations[j];
            if (j) o << ",";
            o << "{\"kind\":" << json_escape(sense_tap_issue_kind_name(SenseTapIssueKind::SenseTapViolation))
              << ",\"attached_pad\":" << (tv.attached_pad.empty() ? "null" : json_escape(tv.attached_pad))
              << ",\"junction_mm\":[" << json_num(tv.junction_um.x / 1000.0, 4) << ","
              << json_num(tv.junction_um.y / 1000.0, 4) << "]"
              << ",\"junction_layer\":" << json_escape(tv.junction_layer)
              << ",\"dist_to_allowed_um\":" << json_num(tv.dist_to_allowed_um, 2)
              << ",\"tap_radius_um\":" << json_num(tv.tap_radius_um, 2)
              << ",\"hit_forbidden_pad\":" << (tv.hit_forbidden_pad ? "true" : "false")
              << ",\"reason\":" << json_escape(tv.reason) << "}";
        }
        o << "],\"quiet_violations\":[";
        for (std::size_t j = 0; j < s.quiet_violations.size(); ++j) {
            const auto& qv = s.quiet_violations[j];
            if (j) o << ",";
            o << "{\"kind\":" << json_escape(sense_tap_issue_kind_name(SenseTapIssueKind::QuietZoneViolation))
              << ",\"sense_net\":" << json_escape(qv.sense_net)
              << ",\"quiet_net\":" << json_escape(qv.quiet_net)
              << ",\"zone_name\":" << (qv.zone_name.empty() ? "null" : json_escape(qv.zone_name))
              << ",\"sense_layer\":" << json_escape(qv.sense_layer)
              << ",\"quiet_layer\":" << json_escape(qv.quiet_layer)
              << ",\"vertical_projection\":" << (qv.vertical_projection ? "true" : "false")
              << ",\"where_mm\":[" << json_num(qv.where_um.x / 1000.0, 4) << ","
              << json_num(qv.where_um.y / 1000.0, 4) << "]"
              << ",\"measured_clearance_um\":" << json_num(qv.measured_clearance_um, 2)
              << ",\"min_clearance_um\":" << json_num(qv.min_clearance_um, 2)
              << ",\"reason\":" << json_escape(qv.reason) << "}";
        }
        o << "]}";
    }
    if (!report.sense_taps.empty()) o << "\n    ";
    o << "],\n";

    o << "    \"decoupling_loops\": [";
    for (std::size_t i = 0; i < report.decoupling_loops.size(); ++i) {
        const auto& d = report.decoupling_loops[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"name\":" << json_escape(d.name) << ","
          << "\"role\":" << json_escape(d.role) << ","
          << "\"ic_supply_pin\":" << json_escape(d.ic_supply_pin) << ","
          << "\"cap_supply_pad\":" << json_escape(d.cap_supply_pad) << ","
          << "\"cap_return_pad\":" << json_escape(d.cap_return_pad) << ","
          << "\"ic_return_pin\":" << json_escape(d.ic_return_pin) << ","
          << "\"supply_net\":" << json_escape(d.supply_net) << ","
          << "\"return_net\":" << json_escape(d.return_net) << ","
          << "\"supply_connected\":" << (d.supply_connected ? "true" : "false") << ","
          << "\"return_connected\":" << (d.return_connected ? "true" : "false") << ","
          << "\"supply_leg_mm\":" << json_num(d.supply_leg_mm, 4) << ","
          << "\"return_leg_mm\":" << json_num(d.return_leg_mm, 4) << ","
          << "\"via_barrel_mm\":" << json_num(d.via_barrel_mm, 4) << ","
          << "\"total_loop_mm\":" << json_num(d.total_loop_mm, 4) << ","
          << "\"euclidean_loop_mm\":" << json_num(d.euclidean_loop_mm, 4) << ","
          << "\"detour_ratio\":" << json_num(d.detour_ratio, 3) << ","
          << "\"supply_vias\":" << d.supply_vias << ","
          << "\"return_vias\":" << d.return_vias << ","
          << "\"max_loop_mm\":" << json_num(d.max_loop_mm, 4) << ","
          << "\"max_detour_ratio\":" << json_opt_num(d.max_detour_ratio, 1.0, 3) << ","
          << "\"passed\":" << (d.passed ? "true" : "false") << ","
          << "\"reason\":" << json_escape(d.reason) << "}";
    }
    if (!report.decoupling_loops.empty()) o << "\n    ";
    o << "]\n  }";
    return o.str();
}

std::string render_sense_tap_audit_html(const SenseTapBoardAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(2);
    o << "<p class=\"meta\">Status: <code>" << (report.passed() ? "PASS" : "FAIL")
      << "</code> &middot; Sense-tap violations: " << report.total_tap_violations()
      << " &middot; Quiet-zone violations: " << report.total_quiet_violations()
      << " &middot; Decoupling-loop failures: " << report.total_decoupling_failures() << "</p>\n";

    if (!report.sense_taps.empty()) {
        o << "<h3>Kelvin Sense-Tap Contracts</h3>\n"
          << "<table><thead><tr><th>Contract</th><th>Net</th><th>Sense Pin</th><th>Allowed Tap</th>"
          << "<th>Junction Dist (&micro;m)</th><th>Quiet Min (&micro;m)</th><th>Status</th></tr></thead><tbody>\n";
        for (const auto& s : report.sense_taps) {
            o << "<tr><td>" << html_escape(s.contract_name) << "</td><td>" << html_escape(s.net)
              << "</td><td>" << html_escape(s.sense_pin) << "</td><td>"
              << html_escape(s.nearest_allowed_pad.empty() ? "-" : s.nearest_allowed_pad) << "</td><td>";
            if (s.dist_to_allowed_um) o << *s.dist_to_allowed_um << " / " << s.tap_radius_um;
            else o << "-";
            o << "</td><td>";
            if (s.min_quiet_clearance_um) o << *s.min_quiet_clearance_um;
            else o << "-";
            o << "</td><td>" << (s.passed ? "PASS" : "FAIL") << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    if (!report.decoupling_loops.empty()) {
        o << "<h3>Role-Aware Decoupling Copper Loops</h3>\n"
          << "<table><thead><tr><th>Loop</th><th>Role</th><th>Routed Loop (mm)</th>"
          << "<th>Via Barrel (mm)</th><th>Euclidean (mm)</th><th>Detour Ratio</th>"
          << "<th>Limit (mm)</th><th>Status</th></tr></thead><tbody>\n";
        for (const auto& d : report.decoupling_loops) {
            o << "<tr><td>" << html_escape(d.name) << "</td><td>" << html_escape(d.role) << "</td><td>"
              << d.total_loop_mm << "</td><td>" << d.via_barrel_mm << "</td><td>"
              << d.euclidean_loop_mm << "</td><td>" << d.detour_ratio << "x</td><td>"
              << d.max_loop_mm << "</td><td>" << (d.passed ? "PASS" : "FAIL") << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    return o.str();
}

}  // namespace kr
