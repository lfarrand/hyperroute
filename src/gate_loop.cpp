// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/gate_loop.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/region_infer.hpp"

namespace kr {

namespace {

constexpr double kEpsUm = 1e-3;
constexpr double kConnectTolUm = 5.0;

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) out.push_back(static_cast<char>(std::toupper(c)));
    return out;
}

std::string strip_leading_slash(std::string_view sv) {
    while (!sv.empty() && sv.front() == '/') sv.remove_prefix(1);
    return std::string(sv);
}

bool starts_with_prefix_digit(std::string_view ref, char letter) {
    if (ref.size() < 2) return false;
    const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(ref[0])));
    return c0 == letter && std::isdigit(static_cast<unsigned char>(ref[1])) != 0;
}

bool is_ground_net_name(std::string_view raw) {
    const std::string s = to_upper_ascii(strip_leading_slash(raw));
    if (s.empty()) return false;
    if (s == "GND" || s == "PGND" || s == "AGND" || s == "DGND" || s == "SGND" ||
        s == "VSS" || s == "COM" || s == "RTN" || s == "GND_PWR" || s == "PWR_GND") {
        return true;
    }
    return s.ends_with("_GND") || s.ends_with("_PGND") || s.ends_with("_VSS") ||
           s.starts_with("GND_") || s.starts_with("PGND_");
}

bool is_supply_net_name(std::string_view raw) {
    const std::string s = to_upper_ascii(strip_leading_slash(raw));
    if (s.empty()) return false;
    if (s.front() == '+' || s.front() == '-') return true;
    return s == "VIN" || s == "PVIN" || s == "VBUS" || s == "VCC" || s == "VDD" ||
           s == "VOUT" || s == "PVDD" || s == "VBAT" || s == "BST" || s == "BOOT" ||
           s == "VBST" || s == "VDRV" || s == "VREG" ||
           s.starts_with("VIN_") || s.starts_with("VOUT_") || s.starts_with("VDD_") ||
           s.starts_with("VCC_");
}

bool is_switch_net_name(std::string_view raw) {
    const std::string s = to_upper_ascii(strip_leading_slash(raw));
    if (s.empty()) return false;
    return s == "SW" || s == "VS" || s == "TS" || s == "LX" || s == "PH" || s == "PHASE" ||
           s == "SH" || s == "HS" || s.starts_with("SW_") || s.ends_with("_SW") ||
           s.starts_with("PHASE_") || s.ends_with("_PHASE") || s.starts_with("LX_");
}

bool is_gate_drive_net_name(std::string_view raw) {
    const std::string s = to_upper_ascii(strip_leading_slash(raw));
    if (s.empty()) return false;
    return s == "HG" || s == "HO" || s == "LG" || s == "LO" || s == "GH" || s == "GL" ||
           s == "TG" || s == "BG" || s == "HDRV" || s == "LDRV" || s == "GATE" ||
           s.starts_with("HG_") || s.starts_with("HO_") || s.starts_with("LG_") ||
           s.starts_with("LO_") || s.starts_with("GATE_") || s.ends_with("_GATE") ||
           s.ends_with("_HG") || s.ends_with("_LG") || s.ends_with("_DRV") ||
           s.find("GATE") != std::string::npos;
}

bool is_fet_gate_pin_fn(std::string_view raw) {
    const std::string s = to_upper_ascii(raw);
    return s == "G" || s == "GATE" || s == "G1" || s == "G2";
}

bool is_fet_source_pin_fn(std::string_view raw) {
    const std::string s = to_upper_ascii(raw);
    return s == "S" || s == "SOURCE" || s == "SRC" || s == "KS" || s == "KELVIN_S" ||
           s == "S1" || s == "S2";
}

bool is_driver_gate_pin_fn(std::string_view raw) {
    const std::string s = to_upper_ascii(raw);
    return s == "HO" || s == "HG" || s == "HDRV" || s == "GH" || s == "TG" ||
           s == "LO" || s == "LG" || s == "LDRV" || s == "GL" || s == "BG" ||
           s == "DRV" || s == "OUT" || s == "GATE" || s.starts_with("HG") ||
           s.starts_with("LG") || s.starts_with("HO") || s.starts_with("LO");
}

bool is_driver_return_pin_fn(std::string_view raw, bool low_side) {
    const std::string s = to_upper_ascii(raw);
    if (low_side) {
        return s == "PGND" || s == "GND" || s == "COM" || s == "VSS" || s == "LGND" ||
               s == "RTN" || s.ends_with("GND");
    }
    return s == "SW" || s == "VS" || s == "TS" || s == "HS" || s == "SH" ||
           s == "PHASE" || s == "PH" || s == "SRC" || s == "LX";
}

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b"; break;
            case '\f': o << "\\f"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if (c < 0x20) {
                    o << "\\u00" << std::hex << std::setw(2) << std::setfill('0')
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

std::string json_num(double v, int prec = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    return o.str();
}

// ---------------------------------------------------------------------------
// Exact 2D geometry helpers
// ---------------------------------------------------------------------------

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    if (len2 <= 1e-12) return a;
    const double t = std::clamp(dot(p - a, ab) / len2, 0.0, 1.0);
    return a + ab * t;
}

bool point_in_or_on_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3) return false;
    bool inside = false;
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const Vec2& a = poly[j];
        const Vec2& b = poly[i];
        if (dist_point_segment(p, a, b) <= 1e-3) return true;
        const bool spans_y = (a.y > p.y) != (b.y > p.y);
        if (spans_y) {
            const double x_int = a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y);
            if (p.x < x_int) inside = !inside;
        }
    }
    return inside;
}

Vec2 closest_point_on_polygon(Vec2 p, const std::vector<Vec2>& poly, bool* inside_out = nullptr) {
    if (poly.empty()) {
        if (inside_out) *inside_out = false;
        return p;
    }
    if (poly.size() >= 3 && point_in_or_on_polygon(p, poly)) {
        if (inside_out) *inside_out = true;
        return p;
    }
    if (inside_out) *inside_out = false;
    Vec2 best = poly.front();
    double best_d2 = std::numeric_limits<double>::infinity();
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % n];
        const Vec2 q = closest_point_on_segment(p, a, b);
        const Vec2 d = p - q;
        const double d2 = dot(d, d);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = q;
        }
    }
    return best;
}

double dist_point_to_filled_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    bool inside = false;
    const Vec2 q = closest_point_on_polygon(p, poly, &inside);
    return inside ? 0.0 : norm(p - q);
}

std::vector<Vec2> clean_closed_polygon(const std::vector<Vec2>& raw) {
    std::vector<Vec2> pts;
    pts.reserve(raw.size());
    for (const Vec2& p : raw) {
        if (pts.empty() || norm(p - pts.back()) > kEpsUm) {
            pts.push_back(p);
        }
    }
    while (pts.size() >= 2 && norm(pts.front() - pts.back()) <= kEpsUm) {
        pts.pop_back();
    }
    return pts;
}

double shoelace_abs_area_um2(const std::vector<Vec2>& pts) {
    const std::size_t n = pts.size();
    if (n < 3) return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& a = pts[i];
        const Vec2& b = pts[(i + 1) % n];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * std::abs(sum);
}

bool loop_intersection(Vec2 a, Vec2 b, Vec2 c, Vec2 d, Vec2& point) {
    // Include a shared vertex and the end of a collinear overlap.
    for (Vec2 p : {a, b, c, d}) {
        if (dist_point_segment(p, a, b) <= kEpsUm && dist_point_segment(p, c, d) <= kEpsUm) {
            point = p;
            return true;
        }
    }
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double denom = cross(r, s);
    if (std::abs(denom) <= 1e-9) return false;
    const double t = cross(c - a, s) / denom;
    const double u = cross(c - a, r) / denom;
    if (t <= 0 || t >= 1 || u <= 0 || u >= 1) return false;
    point = a + r * t;
    return true;
}

// Split each crossing before taking absolute areas. Each split removes at
// least one edge from each child. A retraced spur has zero area.
double unsigned_loop_area_um2(const std::vector<Vec2>& raw) {
    std::vector<std::vector<Vec2>> pending{clean_closed_polygon(raw)};
    double area = 0.0;
    while (!pending.empty()) {
        auto pts = std::move(pending.back());
        pending.pop_back();
        const std::size_t n = pts.size();
        bool split = false;
        for (std::size_t i = 0; i < n && !split; ++i) {
            for (std::size_t j = i + 2; j < n; ++j) {
                if ((j + 1) % n == i) continue;
                Vec2 x;
                if (!loop_intersection(pts[i], pts[i + 1], pts[j], pts[(j + 1) % n], x)) continue;
                std::vector<Vec2> a{x}, b{x};
                for (std::size_t k = i + 1; k <= j; ++k) a.push_back(pts[k]);
                for (std::size_t k = j + 1; k < n; ++k) b.push_back(pts[k]);
                for (std::size_t k = 0; k <= i; ++k) b.push_back(pts[k]);
                pending.push_back(clean_closed_polygon(a));
                pending.push_back(clean_closed_polygon(b));
                split = true;
                break;
            }
        }
        if (!split) area += shoelace_abs_area_um2(pts);
    }
    return area;
}

// ---------------------------------------------------------------------------
// Copper graph and path extraction on KiCadPcb
// ---------------------------------------------------------------------------

struct CopperPathResult {
    bool found = false;
    std::vector<Vec2> pts_um;
    std::set<std::string> layers;
    std::vector<Vec2> transition_vias_um;
    std::vector<std::pair<std::string, std::string>> transitions;
    std::vector<std::pair<Vec2, std::vector<std::string>>> connected_vias;
};

std::vector<KiCadSegment> collect_net_segments_with_arcs(const KiCadPcb& pcb,
                                                         std::string_view net_name) {
    std::vector<KiCadSegment> out;
    for (const auto& s : pcb.segments) {
        if (s.net_name == net_name) out.push_back(s);
    }
    for (const auto& a : pcb.arcs) {
        if (a.net_name != net_name) continue;
        const auto chords = a.chords(false);
        out.insert(out.end(), chords.begin(), chords.end());
    }
    return out;
}

std::vector<const KiCadFilledPolygon*> collect_net_filled_polygons(const KiCadPcb& pcb,
                                                                   std::string_view net_name) {
    std::vector<const KiCadFilledPolygon*> out;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.net_name == net_name && fp.pts_um.size() >= 3) {
                out.push_back(&fp);
            }
        }
    }
    return out;
}

const KiCadPad* find_kicad_pad(const KiCadPcb& pcb, const GateLoopPinRef& ref) {
    if (ref.ref.empty() || ref.pin.empty()) return nullptr;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference != ref.ref) continue;
        for (const auto& pad : fp.pads) {
            if (pad.pad_number == ref.pin) return &pad;
        }
    }
    return nullptr;
}

const KiCadPad* find_pad_on_footprint_by_net(const KiCadPcb& pcb, std::string_view fp_ref,
                                             std::string_view net_name) {
    if (fp_ref.empty() || net_name.empty()) return nullptr;
    const KiCadPad* best = nullptr;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference != fp_ref) continue;
        for (const auto& pad : fp.pads) {
            if (pad.net_name != net_name) continue;
            if (!best || pad.pad_number < best->pad_number) best = &pad;
        }
    }
    return best;
}

bool layers_overlap(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    for (const auto& la : a) {
        for (const auto& lb : b) {
            if (la == lb) return true;
        }
    }
    return false;
}

bool layer_in_list(std::string_view layer, const std::vector<std::string>& layers) {
    for (const auto& l : layers) {
        if (l == layer) return true;
    }
    return false;
}

std::vector<std::string> effective_via_layers(const KiCadPcb& pcb, const KiCadVia& v) {
    if (!v.span_layers.empty()) return v.span_layers;
    std::vector<std::string> all = pcb.copper_layer_names();
    if (all.empty()) {
        if (!v.start_layer.empty()) all.push_back(v.start_layer);
        if (!v.end_layer.empty() && v.end_layer != v.start_layer) all.push_back(v.end_layer);
        return all;
    }
    if (v.start_layer.empty() || v.end_layer.empty())
        return v.via_type == "through" ? all : std::vector<std::string>{};
    auto it_a = std::find(all.begin(), all.end(), v.start_layer);
    auto it_b = std::find(all.begin(), all.end(), v.end_layer);
    if (it_a == all.end() || it_b == all.end()) return {};
    if (it_a > it_b) std::swap(it_a, it_b);
    return std::vector<std::string>(it_a, it_b + 1);
}

// The two graphs use different layer identifiers. Split the trunk at
// same-layer branch endpoints, in distance order from its start.
template <class Segment>
std::vector<Segment> split_junctions(const std::vector<Segment>& input) {
    std::vector<Segment> result;
    for (const auto& trunk : input) {
        const Vec2 a = trunk.start_um, b = trunk.end_um;
        std::vector<Vec2> cuts;
        for (const auto& branch : input) {
            if (trunk.layer != branch.layer || &branch == &trunk) continue;
            for (Vec2 p : {branch.start_um, branch.end_um}) {
                const Vec2 q = closest_point_on_segment(p, a, b);
                if (norm(p - q) <= kConnectTolUm && norm(q - a) > kEpsUm && norm(q - b) > kEpsUm)
                    cuts.push_back(q);
            }
        }
        std::sort(cuts.begin(), cuts.end(), [&](Vec2 p, Vec2 q) {
            return dot(p - a, b - a) < dot(q - a, b - a);
        });
        auto part = trunk;
        for (Vec2 q : cuts) {
            if (norm(q - part.start_um) <= kEpsUm) continue;
            part.end_um = q;
            result.push_back(part);
            part.start_um = q;
        }
        part.end_um = b;
        result.push_back(part);
    }
    return result;
}

// The return runs from the FET to the driver. Project the drive in reverse
// order, only between the two contacts that the graph used on this pour.
void append_pour_path(std::vector<Vec2>& path, Vec2 end, const KiCadFilledPolygon& pour,
                      const std::vector<Vec2>& drive) {
    const Vec2 start = path.back();
    const Vec2 axis = end - start;
    const double length2 = dot(axis, axis);
    if (length2 <= kEpsUm * kEpsUm) return;
    for (std::size_t i = drive.size(); i > 1; --i) {
        const Vec2 a = drive[i - 1], b = drive[i - 2];
        const double u = dot(a - start, axis) / length2;
        const double v = dot(b - start, axis) / length2;
        if (std::max(u, v) < 0 || std::min(u, v) > 1) continue;
        const auto project = [&](Vec2 p) {
            const Vec2 q = closest_point_on_polygon(p, pour.pts_um);
            if (norm(q - path.back()) > kEpsUm) path.push_back(q);
        };
        if (u == v) {
            project(a);
            project(b);
        } else {
            for (double t : {u, v})
                project(a + (b - a) * ((std::clamp(t, 0.0, 1.0) - u) / (v - u)));
        }
    }
}

CopperPathResult trace_copper_path_kicad(const KiCadPcb& pcb, std::string_view net_name,
                                         const KiCadPad& start_pad, const KiCadPad& end_pad,
                                         const std::vector<Vec2>* drive = nullptr) {
    CopperPathResult res;
    if (net_name.empty()) return res;

    struct Node {
        Vec2 pos;
        std::vector<std::string> layers;
        double radius = 0.0;
        bool is_via = false;
        const KiCadPad* pad = nullptr;
    };
    struct Edge {
        int to = -1;
        double cost = 0.0;
        std::string layer;
        const KiCadFilledPolygon* pour = nullptr;
    };

    const auto segs = split_junctions(collect_net_segments_with_arcs(pcb, net_name));
    const auto polys = collect_net_filled_polygons(pcb, net_name);

    std::vector<Node> nodes;
    nodes.push_back({start_pad.position_um, start_pad.copper_layers,
                     0.5 * std::max(start_pad.size_um.x, start_pad.size_um.y), false, &start_pad});
    nodes.push_back({end_pad.position_um, end_pad.copper_layers,
                     0.5 * std::max(end_pad.size_um.x, end_pad.size_um.y), false, &end_pad});

    // Include intermediate pads on the same net (for through-hole or stitch pads).
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name != net_name) continue;
            if (&pad == &start_pad || &pad == &end_pad) continue;
            nodes.push_back({pad.position_um, pad.copper_layers,
                             0.5 * std::max(pad.size_um.x, pad.size_um.y), false, &pad});
        }
    }

    const int via_begin = static_cast<int>(nodes.size());
    for (const auto& v : pcb.vias) {
        if (v.net_name != net_name) continue;
        nodes.push_back({v.position_um, effective_via_layers(pcb, v), 0.5 * v.size_um, true, nullptr});
    }
    const int via_end = static_cast<int>(nodes.size());

    const int seg_begin = static_cast<int>(nodes.size());
    std::vector<std::pair<int, int>> seg_node_pairs;
    seg_node_pairs.reserve(segs.size());
    for (const auto& s : segs) {
        const int u = static_cast<int>(nodes.size());
        nodes.push_back({s.start_um, {s.layer}, 0.5 * s.width_um, false, nullptr});
        const int w = static_cast<int>(nodes.size());
        nodes.push_back({s.end_um, {s.layer}, 0.5 * s.width_um, false, nullptr});
        seg_node_pairs.emplace_back(u, w);
    }

    std::vector<std::vector<Edge>> adj(nodes.size());
    auto add_edge = [&](int a, int b, double cost, const std::string& layer,
                        const KiCadFilledPolygon* pour = nullptr) {
        adj[static_cast<std::size_t>(a)].push_back({b, cost, layer, pour});
        adj[static_cast<std::size_t>(b)].push_back({a, cost, layer, pour});
    };

    // More than one pad or via can touch the interior of a single trunk.
    std::vector<std::vector<std::pair<double, int>>> contacts(segs.size());

    // Precompute pad copper shapes for exact touch tests.
    std::vector<Shape> pad_shapes;
    pad_shapes.resize(static_cast<std::size_t>(via_begin));
    for (int i = 0; i < via_begin; ++i) {
        pad_shapes[static_cast<std::size_t>(i)] = nodes[static_cast<std::size_t>(i)].pad->copper_shape_world();
    }

    // 2. Connect pads and vias to segments whose bodies touch them.
    for (int i = 0; i < via_end; ++i) {
        const Node ni = nodes[static_cast<std::size_t>(i)];
        for (std::size_t si = 0; si < segs.size(); ++si) {
            const auto& s = segs[si];
            if (!layer_in_list(s.layer, ni.layers)) continue;
            bool touches = false;
            if (ni.pad != nullptr) {
                touches = dist_segment_shape(s.start_um, s.end_um, pad_shapes[static_cast<std::size_t>(i)]) <=
                          0.5 * s.width_um + kConnectTolUm;
            } else {
                touches = dist_point_segment(ni.pos, s.start_um, s.end_um) <=
                          ni.radius + 0.5 * s.width_um + kConnectTolUm;
            }
            if (touches) {
                const auto [u, w] = seg_node_pairs[si];
                // Enter the track at the contact. A diagonal edge from a
                // pad to the far end of the trunk cuts across empty space.
                const Vec2 contact = closest_point_on_segment(ni.pos, s.start_um, s.end_um);
                const double gap = norm(ni.pos - contact);
                if (norm(contact - s.start_um) <= kEpsUm) {
                    add_edge(i, u, gap, s.layer);
                } else if (norm(contact - s.end_um) <= kEpsUm) {
                    add_edge(i, w, gap, s.layer);
                } else {
                    const int junction = static_cast<int>(nodes.size());
                    nodes.push_back({contact, {s.layer}, 0.5 * s.width_um, false, nullptr});
                    adj.emplace_back();
                    add_edge(i, junction, gap, s.layer);
                    contacts[si].emplace_back(norm(contact - s.start_um), junction);
                }
            }
        }
    }

    for (std::size_t si = 0; si < segs.size(); ++si) {
        auto [from, end] = seg_node_pairs[si];
        auto& cuts = contacts[si];
        std::sort(cuts.begin(), cuts.end());
        double last = 0;
        for (const auto& [distance, to] : cuts) {
            add_edge(from, to, distance - last, segs[si].layer);
            from = to;
            last = distance;
        }
        add_edge(from, end, segs[si].length_um() - last, segs[si].layer);
    }

    // 3. Connect touching segment endpoints to each other on the same layer.
    const int total_nodes = static_cast<int>(nodes.size());
    for (int a = seg_begin; a < total_nodes; ++a) {
        const Node& na = nodes[static_cast<std::size_t>(a)];
        for (int b = a + 1; b < total_nodes; ++b) {
            const Node& nb = nodes[static_cast<std::size_t>(b)];
            if (na.layers.front() != nb.layers.front()) continue;
            const double d = norm(na.pos - nb.pos);
            if (d <= na.radius + nb.radius + kConnectTolUm) {
                add_edge(a, b, d, na.layers.front());
            }
        }
    }

    // 4. Connect touching pads and vias directly.
    for (int a = 0; a < via_end; ++a) {
        const Node& na = nodes[static_cast<std::size_t>(a)];
        for (int b = a + 1; b < via_end; ++b) {
            const Node& nb = nodes[static_cast<std::size_t>(b)];
            if (!layers_overlap(na.layers, nb.layers)) continue;
            double d = 0.0;
            bool touches = false;
            if (na.pad && nb.pad) {
                touches = dist_shape_shape(pad_shapes[static_cast<std::size_t>(a)],
                                           pad_shapes[static_cast<std::size_t>(b)]) <= kConnectTolUm;
                d = norm(na.pos - nb.pos);
            } else if (na.pad) {
                touches = dist_shape_shape(pad_shapes[static_cast<std::size_t>(a)],
                                           Shape::circle(nb.pos, nb.radius)) <= kConnectTolUm;
                d = norm(na.pos - nb.pos);
            } else if (nb.pad) {
                touches = dist_shape_shape(Shape::circle(na.pos, na.radius),
                                           pad_shapes[static_cast<std::size_t>(b)]) <= kConnectTolUm;
                d = norm(na.pos - nb.pos);
            } else {
                d = norm(na.pos - nb.pos);
                touches = d <= na.radius + nb.radius + kConnectTolUm;
            }
            if (touches) {
                std::string common;
                for (const auto& la : na.layers) {
                    if (layer_in_list(la, nb.layers)) {
                        common = la;
                        break;
                    }
                }
                add_edge(a, b, d, common);
            }
        }
    }

    // 5. Connect nodes touching the same filled polygon on that layer.
    for (const KiCadFilledPolygon* fp : polys) {
        std::vector<int> members;
        for (int i = 0; i < total_nodes; ++i) {
            const Node& ni = nodes[static_cast<std::size_t>(i)];
            if (!layer_in_list(fp->layer, ni.layers)) continue;
            if (dist_point_to_filled_polygon(ni.pos, fp->pts_um) <= ni.radius + kConnectTolUm) {
                members.push_back(i);
            }
        }
        for (std::size_t a = 0; a < members.size(); ++a) {
            for (std::size_t b = a + 1; b < members.size(); ++b) {
                const int ia = members[a];
                const int ib = members[b];
                add_edge(ia, ib,
                         norm(nodes[static_cast<std::size_t>(ia)].pos -
                              nodes[static_cast<std::size_t>(ib)].pos),
                         fp->layer, fp);
            }
        }
    }

    // Deterministic Dijkstra from 0 (start_pad) to 1 (end_pad).
    constexpr double kInf = std::numeric_limits<double>::infinity();
    std::vector<double> dist(nodes.size(), kInf);
    std::vector<int> prev(nodes.size(), -1);
    std::vector<std::string> prev_layer(nodes.size());
    std::vector<const KiCadFilledPolygon*> prev_pour(nodes.size());

    using QItem = std::pair<double, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    dist[0] = 0.0;
    pq.push({0.0, 0});

    while (!pq.empty()) {
        const auto [d, u] = pq.top();
        pq.pop();
        if (d > dist[static_cast<std::size_t>(u)] + 1e-9) continue;
        if (u == 1 && !drive) break;
        for (const Edge& e : adj[static_cast<std::size_t>(u)]) {
            const double nd = d + std::max(0.0, e.cost);
            if (nd + 1e-9 < dist[static_cast<std::size_t>(e.to)]) {
                dist[static_cast<std::size_t>(e.to)] = nd;
                prev[static_cast<std::size_t>(e.to)] = u;
                prev_layer[static_cast<std::size_t>(e.to)] = e.layer;
                prev_pour[static_cast<std::size_t>(e.to)] = e.pour;
                pq.push({nd, e.to});
            }
        }
    }

    if (!std::isfinite(dist[1])) return res;

    std::vector<int> path_nodes;
    for (int cur = 1; cur >= 0; cur = prev[static_cast<std::size_t>(cur)]) {
        path_nodes.push_back(cur);
        if (cur == 0) break;
    }
    std::reverse(path_nodes.begin(), path_nodes.end());

    res.found = true;
    if (drive) {
        for (int i = 0; i < via_end; ++i) {
            const auto index = static_cast<std::size_t>(i);
            const Node& node = nodes[index];
            if (std::isfinite(dist[index]) && (node.is_via ||
                (node.pad && node.pad->pad_type == "thru_hole" && node.pad->drill_um > 0)))
                res.connected_vias.emplace_back(node.pos, node.layers);
        }
    }
    for (std::size_t k = 0; k < path_nodes.size(); ++k) {
        const int ni = path_nodes[k];
        const Node& nd = nodes[static_cast<std::size_t>(ni)];
        const auto* pour = prev_pour[static_cast<std::size_t>(ni)];
        if (drive && pour) append_pour_path(res.pts_um, nd.pos, *pour, *drive);
        if (res.pts_um.empty() || norm(nd.pos - res.pts_um.back()) > kEpsUm) {
            res.pts_um.push_back(nd.pos);
        }
        if (k > 0) {
            const std::string& el = prev_layer[static_cast<std::size_t>(ni)];
            if (!el.empty()) res.layers.insert(el);
        }
        if (nd.is_via && k > 0 && k + 1 < path_nodes.size()) {
            const std::string& l_in = prev_layer[static_cast<std::size_t>(ni)];
            const std::string& l_out = prev_layer[static_cast<std::size_t>(path_nodes[k + 1])];
            if (!l_in.empty() && !l_out.empty() && l_in != l_out) {
                res.transition_vias_um.push_back(nd.pos);
                res.transitions.emplace_back(l_in, l_out);
            }
        }
    }
    if (res.pts_um.size() == 1) res.pts_um.push_back(end_pad.position_um);
    return res;
}

std::vector<Vec2> sample_polyline_um(const std::vector<Vec2>& pts, double max_step_um = 100.0) {
    std::vector<Vec2> out;
    if (pts.empty()) return out;
    out.push_back(pts.front());
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const Vec2 a = pts[i];
        const Vec2 b = pts[i + 1];
        const double len = norm(b - a);
        const int steps = std::max(1, static_cast<int>(std::ceil(len / std::max(10.0, max_step_um))));
        for (int s = 1; s <= steps; ++s) {
            const double t = static_cast<double>(s) / static_cast<double>(steps);
            out.push_back(a + (b - a) * t);
        }
    }
    return out;
}

bool find_series_resistor_pads(const KiCadPcb& pcb, std::string_view ref_hint,
                               std::string_view drive_net, std::string_view gate_net,
                               const KiCadPad*& out_drv_pad, const KiCadPad*& out_gate_pad) {
    out_drv_pad = nullptr;
    out_gate_pad = nullptr;
    for (const auto& fp : pcb.footprints) {
        if (!ref_hint.empty() && fp.reference != ref_hint) continue;
        const KiCadPad* p_drv = nullptr;
        const KiCadPad* p_gate = nullptr;
        for (const auto& pad : fp.pads) {
            if (pad.net_name == drive_net && !p_drv) p_drv = &pad;
            if (pad.net_name == gate_net && !p_gate) p_gate = &pad;
        }
        if (p_drv && p_gate) {
            out_drv_pad = p_drv;
            out_gate_pad = p_gate;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Router corridor Board-frame helpers
// ---------------------------------------------------------------------------

int find_board_net(const Board& board, std::string_view name) {
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        if (board.nets[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

const Pad* find_board_pad(const Board& board, const GateLoopPinRef& ref) {
    if (ref.ref.empty() || ref.pin.empty()) return nullptr;
    for (const auto& pad : board.pads) {
        if (pad.ref == ref.ref && pad.pin == ref.pin) return &pad;
    }
    return nullptr;
}

struct BoardReturnCopper {
    struct Seg {
        Vec2 start_um;
        Vec2 end_um;
        int layer = 0;
        double width = 0.0;
    };
    std::vector<Seg> segs;
    std::vector<Vec2> via_positions;
    std::vector<const Plane*> planes;
    std::vector<const Pad*> pads;
    std::map<int, double> layer_length_um;
    std::set<int> layers;

    bool empty() const {
        return segs.empty() && via_positions.empty() && planes.empty() && pads.empty();
    }

    double distance_to_point(Vec2 p) const {
        double best = std::numeric_limits<double>::infinity();
        for (const Seg& s : segs) {
            best = std::min(best, dist_point_segment(p, s.start_um, s.end_um));
        }
        for (const Vec2& vp : via_positions) {
            best = std::min(best, norm(p - vp));
        }
        for (const Plane* pl : planes) {
            if (pl->outline.size() >= 3) {
                best = std::min(best, dist_point_to_filled_polygon(p, pl->outline));
                if (best <= 0.0) return 0.0;
            }
        }
        for (const Pad* pad : pads) {
            best = std::min(best, norm(p - pad->pos));
        }
        return best;
    }

    Vec2 closest_point(Vec2 p) const {
        Vec2 best_pt = p;
        double best_d = std::numeric_limits<double>::infinity();
        for (const Seg& s : segs) {
            const Vec2 q = closest_point_on_segment(p, s.start_um, s.end_um);
            const double d = norm(p - q);
            if (d < best_d) {
                best_d = d;
                best_pt = q;
            }
        }
        for (const Plane* pl : planes) {
            if (pl->outline.size() < 3) continue;
            bool inside = false;
            const Vec2 q = closest_point_on_polygon(p, pl->outline, &inside);
            const double d = inside ? 0.0 : norm(p - q);
            if (d < best_d) {
                best_d = d;
                best_pt = q;
            }
        }
        for (const Vec2& vp : via_positions) {
            const double d = norm(p - vp);
            if (d < best_d) {
                best_d = d;
                best_pt = vp;
            }
        }
        for (const Pad* pad : pads) {
            const double d = norm(p - pad->pos);
            if (d < best_d) {
                best_d = d;
                best_pt = pad->pos;
            }
        }
        return best_pt;
    }
};

BoardReturnCopper collect_board_return_copper(const Board& board, int return_net_idx) {
    BoardReturnCopper rc;
    if (return_net_idx < 0 || return_net_idx >= static_cast<int>(board.nets.size())) return rc;
    for (const FixedWire& fw : board.fixed_wires) {
        if (fw.net != return_net_idx || fw.pts.size() < 2) continue;
        rc.layers.insert(fw.layer);
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            const double len = norm(fw.pts[k + 1] - fw.pts[k]);
            rc.segs.push_back({fw.pts[k], fw.pts[k + 1], fw.layer, fw.width});
            rc.layer_length_um[fw.layer] += len;
        }
    }
    for (const FixedVia& fv : board.fixed_vias) {
        if (fv.net == return_net_idx) rc.via_positions.push_back(fv.pos);
    }
    for (const Plane& pl : board.planes) {
        if (pl.net == return_net_idx && pl.outline.size() >= 3) {
            rc.planes.push_back(&pl);
            if (pl.layer >= 0) rc.layers.insert(pl.layer);
        }
    }
    for (int pi : board.nets[static_cast<std::size_t>(return_net_idx)].pads) {
        if (pi < 0 || pi >= static_cast<int>(board.pads.size())) continue;
        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
        rc.pads.push_back(&pad);
        for (const LayerShape& cs : pad.copper) {
            if (cs.layer >= 0) rc.layers.insert(cs.layer);
        }
    }
    return rc;
}

std::vector<Vec2> trace_return_guide_points(const BoardReturnCopper& rc, Vec2 start_pos, Vec2 end_pos) {
    if (rc.segs.empty()) {
        std::vector<Vec2> pts;
        pts.push_back(start_pos);
        const Vec2 mid = (start_pos + end_pos) * 0.5;
        if (!rc.planes.empty()) {
            pts.push_back(rc.closest_point(mid));
        } else {
            pts.push_back(mid);
        }
        pts.push_back(end_pos);
        return pts;
    }

    // Build vertex graph on return_net segments to trace shortest centerline path.
    std::vector<Vec2> verts;
    std::vector<std::vector<std::pair<int, double>>> adj;
    auto find_or_add = [&](Vec2 p) -> int {
        for (std::size_t i = 0; i < verts.size(); ++i) {
            if (norm(verts[i] - p) <= 5.0) return static_cast<int>(i);
        }
        const int id = static_cast<int>(verts.size());
        verts.push_back(p);
        adj.emplace_back();
        return id;
    };
    for (const auto& s : split_junctions(rc.segs)) {
        const int u = find_or_add(s.start_um);
        const int v = find_or_add(s.end_um);
        if (u == v) continue;
        const double len = norm(s.end_um - s.start_um);
        adj[static_cast<std::size_t>(u)].push_back({v, len});
        adj[static_cast<std::size_t>(v)].push_back({u, len});
    }
    if (verts.empty()) return {start_pos, end_pos};

    auto nearest_vertex = [&](Vec2 q) -> int {
        int best = 0;
        double best_d = norm(verts[0] - q);
        for (std::size_t i = 1; i < verts.size(); ++i) {
            const double d = norm(verts[i] - q);
            if (d < best_d) {
                best_d = d;
                best = static_cast<int>(i);
            }
        }
        return best;
    };

    const int src = nearest_vertex(start_pos);
    const int dst = nearest_vertex(end_pos);

    constexpr double kInf = std::numeric_limits<double>::infinity();
    std::vector<double> dist(verts.size(), kInf);
    std::vector<int> prev(verts.size(), -1);
    using QItem = std::pair<double, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    dist[static_cast<std::size_t>(src)] = 0.0;
    pq.push({0.0, src});
    while (!pq.empty()) {
        const auto [d, u] = pq.top();
        pq.pop();
        if (d > dist[static_cast<std::size_t>(u)] + 1e-9) continue;
        if (u == dst) break;
        for (const auto& [v, w] : adj[static_cast<std::size_t>(u)]) {
            if (d + w + 1e-9 < dist[static_cast<std::size_t>(v)]) {
                dist[static_cast<std::size_t>(v)] = d + w;
                prev[static_cast<std::size_t>(v)] = u;
                pq.push({d + w, v});
            }
        }
    }

    std::vector<Vec2> out;
    out.push_back(start_pos);
    if (std::isfinite(dist[static_cast<std::size_t>(dst)])) {
        std::vector<Vec2> mid_pts;
        for (int cur = dst; cur >= 0; cur = prev[static_cast<std::size_t>(cur)]) {
            mid_pts.push_back(verts[static_cast<std::size_t>(cur)]);
            if (cur == src) break;
        }
        std::reverse(mid_pts.begin(), mid_pts.end());
        for (const Vec2& mp : mid_pts) {
            if (norm(mp - out.back()) > kEpsUm) out.push_back(mp);
        }
    }
    if (norm(end_pos - out.back()) > kEpsUm) out.push_back(end_pos);
    return out;
}

std::string join_reasons(const std::vector<std::string>& reasons) {
    std::string out;
    for (std::size_t i = 0; i < reasons.size(); ++i) {
        if (i > 0) out += " ";
        out += reasons[i];
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Topological Gate-Loop Recognition
// ---------------------------------------------------------------------------

std::vector<GateLoopSpec> infer_gate_loops(const InferBoard& board,
                                           const GateLoopInferOptions& opt) {
    std::map<std::string, const InferNet*> net_by_name;
    for (const InferNet& n : board.nets) {
        net_by_name[n.name] = &n;
    }

    auto is_ground = [&](std::string_view net_name) {
        if (is_ground_net_name(net_name)) return true;
        auto it = net_by_name.find(std::string(net_name));
        return it != net_by_name.end() && it->second->is_ground_rail;
    };

    auto is_supply = [&](std::string_view net_name) {
        if (is_supply_net_name(net_name)) return true;
        auto it = net_by_name.find(std::string(net_name));
        return it != net_by_name.end() && it->second->is_power_rail && !it->second->is_ground_rail;
    };

    auto is_fet_part = [](const InferPart& p) {
        if (p.is_dnp) return false;
        if (starts_with_prefix_digit(p.refdes, 'Q')) return true;
        const std::string val = to_upper_ascii(p.value);
        const std::string lib = to_upper_ascii(p.footprint_lib_id);
        if (val.find("MOSFET") != std::string::npos || val.find("NMOS") != std::string::npos ||
            val.find("PMOS") != std::string::npos || val.find("GAN") != std::string::npos ||
            lib.find("MOSFET") != std::string::npos || lib.find("POWERPAK") != std::string::npos) {
            return true;
        }
        bool has_g = false;
        bool has_s = false;
        for (const auto& pin : p.pins) {
            if (is_fet_gate_pin_fn(pin.pin_function)) has_g = true;
            if (is_fet_source_pin_fn(pin.pin_function)) has_s = true;
        }
        return has_g && has_s;
    };

    auto is_resistor_part = [](const InferPart& p) {
        if (p.is_dnp) return false;
        if (!starts_with_prefix_digit(p.refdes, 'R')) return false;
        std::set<std::string> nets;
        for (const auto& pin : p.pins) {
            if (!pin.net_name.empty()) nets.insert(pin.net_name);
        }
        return nets.size() == 2;
    };

    auto is_driver_part = [&](const InferPart& p) {
        if (p.is_dnp || is_fet_part(p) || is_resistor_part(p)) return false;
        if (starts_with_prefix_digit(p.refdes, 'U')) return true;
        const std::string up = to_upper_ascii(p.refdes);
        if (up.size() >= 3 && up[0] == 'I' && up[1] == 'C' &&
            std::isdigit(static_cast<unsigned char>(up[2])) != 0) {
            return true;
        }
        return p.pad_count >= 4 && !starts_with_prefix_digit(p.refdes, 'J') &&
               !starts_with_prefix_digit(p.refdes, 'P');
    };

    // Index pin incidences by net name for deterministic lookup.
    struct NetPinHit {
        std::size_t part_idx = 0;
        const InferPinIncidence* pin = nullptr;
    };
    std::map<std::string, std::vector<NetPinHit>> net_hits;
    for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
        for (const auto& pin : board.parts[pi].pins) {
            if (!pin.net_name.empty()) {
                net_hits[pin.net_name].push_back({pi, &pin});
            }
        }
    }

    auto find_driver_return_pin = [&](const InferPart& drv, std::string_view ret_net,
                                      bool low_side) -> const InferPinIncidence* {
        const InferPinIncidence* best = nullptr;
        int best_rank = -1;
        for (const auto& pin : drv.pins) {
            if (pin.net_name != ret_net) continue;
            const int rank = is_driver_return_pin_fn(pin.pin_function, low_side) ? 2 : 1;
            if (!best || rank > best_rank ||
                (rank == best_rank && pin.pad_number < best->pad_number)) {
                best = &pin;
                best_rank = rank;
            }
        }
        return best;
    };

    std::vector<GateLoopSpec> specs;
    for (std::size_t fi = 0; fi < board.parts.size(); ++fi) {
        const InferPart& fet = board.parts[fi];
        if (!is_fet_part(fet)) continue;

        const InferPinIncidence* gate_pin = nullptr;
        const InferPinIncidence* source_pin = nullptr;
        for (const auto& pin : fet.pins) {
            if (!gate_pin && is_fet_gate_pin_fn(pin.pin_function)) gate_pin = &pin;
            if (!source_pin && is_fet_source_pin_fn(pin.pin_function)) source_pin = &pin;
        }
        // Fallback when pin_function metadata is absent: match gate and return net roles.
        if (!gate_pin) {
            for (const auto& pin : fet.pins) {
                if (is_gate_drive_net_name(pin.net_name) && !is_ground(pin.net_name) &&
                    !is_supply(pin.net_name)) {
                    gate_pin = &pin;
                    break;
                }
            }
        }
        if (!source_pin) {
            for (const auto& pin : fet.pins) {
                if (&pin == gate_pin) continue;
                if (is_ground(pin.net_name) || is_switch_net_name(pin.net_name)) {
                    source_pin = &pin;
                    break;
                }
            }
        }
        if (!gate_pin || !source_pin) continue;
        if (gate_pin->net_name.empty() || source_pin->net_name.empty()) continue;
        if (gate_pin->net_name == source_pin->net_name) continue;
        if (is_ground(gate_pin->net_name) || is_supply(gate_pin->net_name)) continue;

        const std::string& fet_gate_net = gate_pin->net_name;
        const std::string& return_net = source_pin->net_name;
        const bool low_side = is_ground(return_net);

        struct DriverCandidate {
            std::string drive_net;
            std::string gate_net;
            std::string resistor_ref;
            std::string drv_ref;
            std::string drv_gate_pad;
            std::string drv_ret_pad;
            int score = 0;
        };
        std::vector<DriverCandidate> candidates;

        auto collect_drivers_on_net = [&](const std::string& net_name,
                                          const std::string& second_gate_net,
                                          const std::string& res_ref) {
            auto hit_it = net_hits.find(net_name);
            if (hit_it == net_hits.end()) return;
            for (const NetPinHit& h : hit_it->second) {
                if (h.part_idx == fi) continue;
                const InferPart& drv = board.parts[h.part_idx];
                if (!is_driver_part(drv)) continue;
                const InferPinIncidence* ret_pin = find_driver_return_pin(drv, return_net, low_side);
                if (!ret_pin) continue;
                int sc = 10;
                if (is_driver_gate_pin_fn(h.pin->pin_function)) sc += 5;
                if (is_driver_return_pin_fn(ret_pin->pin_function, low_side)) sc += 3;
                if (!res_ref.empty()) sc += 1;
                candidates.push_back({net_name, second_gate_net, res_ref, drv.refdes,
                                      h.pin->pad_number, ret_pin->pad_number, sc});
            }
        };

        // 1. Direct driver-to-FET gate connection.
        collect_drivers_on_net(fet_gate_net, "", "");

        // 2. Series gate resistor (R_g) bridging driver net to FET gate net.
        auto gate_hit_it = net_hits.find(fet_gate_net);
        if (gate_hit_it != net_hits.end()) {
            for (const NetPinHit& h : gate_hit_it->second) {
                const InferPart& rpart = board.parts[h.part_idx];
                if (!is_resistor_part(rpart)) continue;
                for (const auto& rpin : rpart.pins) {
                    if (rpin.net_name.empty() || rpin.net_name == fet_gate_net) continue;
                    if (rpin.net_name == return_net || is_ground(rpin.net_name) ||
                        is_supply(rpin.net_name)) {
                        continue;
                    }
                    collect_drivers_on_net(rpin.net_name, fet_gate_net, rpart.refdes);
                }
            }
        }

        if (candidates.empty()) continue;
        std::sort(candidates.begin(), candidates.end(),
                  [](const DriverCandidate& a, const DriverCandidate& b) {
                      return std::tie(b.score, a.drv_ref, a.drive_net, a.gate_net, a.resistor_ref,
                                      a.drv_gate_pad, a.drv_ret_pad) <
                             std::tie(a.score, b.drv_ref, b.drive_net, b.gate_net, b.resistor_ref,
                                      b.drv_gate_pad, b.drv_ret_pad);
                  });

        const DriverCandidate& best = candidates.front();
        GateLoopSpec spec;
        spec.name = best.drv_ref + ":" + best.drv_gate_pad + "->" + fet.refdes + ":" +
                    gate_pin->pad_number + "(" + return_net + ")";
        spec.drive_net = best.drive_net;
        spec.gate_net = best.gate_net;
        spec.series_resistor_ref = best.resistor_ref;
        spec.return_net = return_net;
        spec.driver_pad = {best.drv_ref, best.drv_gate_pad};
        spec.gate_pad = {fet.refdes, gate_pin->pad_number};
        spec.source_pad = {fet.refdes, source_pin->pad_number};
        spec.driver_return_pad = {best.drv_ref, best.drv_ret_pad};
        spec.max_separation_um = opt.default_max_separation_um;
        spec.same_layer_only = low_side ? opt.low_side_same_layer_only : opt.high_side_same_layer_only;
        spec.endpoint_return_via_radius_um = opt.default_endpoint_return_via_radius_um;
        specs.push_back(std::move(spec));
    }

    std::sort(specs.begin(), specs.end(), [](const GateLoopSpec& a, const GateLoopSpec& b) {
        return std::tie(a.name, a.drive_net, a.gate_net, a.return_net, a.driver_pad.ref,
                        a.driver_pad.pin, a.gate_pad.ref, a.gate_pad.pin) <
               std::tie(b.name, b.drive_net, b.gate_net, b.return_net, b.driver_pad.ref,
                        b.driver_pad.pin, b.gate_pad.ref, b.gate_pad.pin);
    });
    specs.erase(std::unique(specs.begin(), specs.end()), specs.end());
    return specs;
}

std::vector<GateLoopSpec> infer_gate_loops(const KiCadPcb& pcb, const KiCadDesignRules* rules,
                                           const GateLoopInferOptions& opt) {
    const InferBoard ib = build_infer_board_from_kicad_pcb(pcb, rules);
    return infer_gate_loops(ib, opt);
}

// ---------------------------------------------------------------------------
// 2. Gate-Loop Audits (GateLoopHazard)
// ---------------------------------------------------------------------------

BootstrapGateAudit audit_bootstrap_gate_loop(const GateLoopSpec& loop,
    std::span<const BootstrapRelation> links, std::string_view cap_ref,
    const gate_drive::Bootstrap& drive, const MlccCharge* capacitor) {
    // Do not assign the full charge of a shared capacitor to each driver.
    const BootstrapRelation* selected = nullptr;
    for (const auto& link : links) {
        if (link.cap_ref != cap_ref) continue;
        if (selected) {
            selected = nullptr;
            break;
        }
        selected = &link;
    }
    const bool matched = selected && !cap_ref.empty() && !selected->driver_ref.empty() &&
        selected->driver_ref == loop.driver_pad.ref && selected->driver_ref == loop.driver_return_pad.ref &&
        !selected->supply_net.empty() && !is_ground_net_name(selected->supply_net) &&
        selected->supply_net != selected->switch_net && selected->switch_net == loop.return_net &&
        !loop.return_net.empty() && !is_ground_net_name(loop.return_net);

    BootstrapGateAudit out;
    out.balance = gate_drive::bootstrap(drive, matched ? capacitor : nullptr);
    if (!out.balance.findings.empty()) {
        auto& hazard = out.hazard.emplace();
        hazard.loop_name = loop.name.empty() ? loop.drive_net + "->" + loop.return_net : loop.name;
        hazard.drive_net = loop.drive_net;
        hazard.gate_net = loop.gate_net;
        hazard.series_resistor_ref = loop.series_resistor_ref;
        hazard.return_net = loop.return_net;
        hazard.reasons = out.balance.findings;
        hazard.reason = join_reasons(hazard.reasons);
    }
    if (!out.balance.assessed) return out;

    const double c = out.balance.biased_f;
    const double tau = c * drive.path_ohm;
    const double ceiling = drive.drive_v - *drive.diode_v;
    const double required = drive.uvlo_v + out.balance.maximum.charge_c / c;
    const double headroom = ceiling - required;
    if (headroom <= 0) return out;

    // At startup the capacitor must charge from zero to the required voltage.
    const double startup = tau * std::log1p(required / headroom);
    if (std::isfinite(startup)) out.startup_limit_s = startup;
    if (drive.off_min_s == 0) return out;

    // The pump can replace charge after the gate edge. Use the net loss
    // of the burst for refill and the peak loss above for the UVLO test.
    const double draw = *drive.quiescent_a + *drive.leakage_a - drive.pump_a.value_or(0);
    const double cycle = out.balance.maximum.gate_dip_v * c + draw * drive.on_max_s;
    const double loss = std::max(0., *drive.recovery_c + (1. + drive.skipped_refreshes) * cycle);
    // At the cyclic limit the remaining deficit equals the headroom.
    // The deficit before refill is larger by loss / C.
    const double refill = tau * std::log1p((loss / c) / headroom);
    if (std::isfinite(refill)) out.refresh_limit_s = refill;
    return out;
}

GateLoopAuditResult audit_gate_loops(const KiCadPcb& pcb,
                                     const std::vector<GateLoopSpec>& specs) {
    GateLoopAuditResult out;
    if (specs.empty()) {
        out.status = CheckStatus::Unavailable;
        return out;
    }

    std::vector<GateLoopSpec> ordered = specs;
    std::sort(ordered.begin(), ordered.end(), [](const GateLoopSpec& a, const GateLoopSpec& b) {
        return std::tie(a.name, a.drive_net, a.gate_net, a.return_net, a.driver_pad.ref,
                        a.driver_pad.pin, a.gate_pad.ref, a.gate_pad.pin) <
               std::tie(b.name, b.drive_net, b.gate_net, b.return_net, b.driver_pad.ref,
                        b.driver_pad.pin, b.gate_pad.ref, b.gate_pad.pin);
    });

    bool any_fail = false;
    bool any_pass = false;

    for (const GateLoopSpec& spec : ordered) {
        GateLoopAuditSummary s;
        s.loop_name = spec.name.empty() ? (spec.drive_net + "->" + spec.return_net) : spec.name;
        s.drive_net = spec.drive_net;
        s.gate_net = spec.gate_net;
        s.series_resistor_ref = spec.series_resistor_ref;
        s.return_net = spec.return_net;
        s.max_allowed_separation_mm = spec.max_separation_um / 1000.0;
        s.max_allowed_loop_area_mm2 = spec.max_loop_area_mm2;
        s.same_layer_only = spec.same_layer_only;
        s.endpoint_return_via_radius_mm = spec.endpoint_return_via_radius_um / 1000.0;

        // Resolve the four loop endpoint pads.
        const std::string& gate_side_net = spec.gate_net.empty() ? spec.drive_net : spec.gate_net;
        const KiCadPad* driver_pad = find_kicad_pad(pcb, spec.driver_pad);
        const KiCadPad* gate_pad = find_kicad_pad(pcb, spec.gate_pad);
        const KiCadPad* source_pad = find_kicad_pad(pcb, spec.source_pad);
        const KiCadPad* driver_ret_pad = find_kicad_pad(pcb, spec.driver_return_pad);

        // Fallback endpoint lookup when explicit pins were omitted.
        if (!driver_pad || !gate_pad) {
            std::vector<const KiCadPad*> drv_candidates;
            std::vector<const KiCadPad*> gate_candidates;
            for (const auto& fp : pcb.footprints) {
                if (!spec.series_resistor_ref.empty() && fp.reference == spec.series_resistor_ref) {
                    continue;
                }
                for (const auto& pad : fp.pads) {
                    if (pad.net_name == spec.drive_net) drv_candidates.push_back(&pad);
                    if (pad.net_name == gate_side_net) gate_candidates.push_back(&pad);
                }
            }
            if (!driver_pad && !drv_candidates.empty()) driver_pad = drv_candidates.front();
            if (!gate_pad && !gate_candidates.empty()) {
                for (const KiCadPad* cand : gate_candidates) {
                    if (cand != driver_pad) {
                        gate_pad = cand;
                        break;
                    }
                }
            }
        }
        if (!source_pad && gate_pad) {
            source_pad = find_pad_on_footprint_by_net(pcb, gate_pad->footprint_ref, spec.return_net);
        }
        if (!driver_ret_pad && driver_pad) {
            driver_ret_pad = find_pad_on_footprint_by_net(pcb, driver_pad->footprint_ref, spec.return_net);
        }

        if (!driver_pad || !gate_pad || !source_pad || !driver_ret_pad) {
            s.status = CheckStatus::Fail;
            s.reasons.push_back("Required driver, gate, or return endpoint pad is missing on the board.");
            s.reason = join_reasons(s.reasons);
            GateLoopHazard hz;
            hz.loop_name = s.loop_name;
            hz.drive_net = s.drive_net;
            hz.gate_net = s.gate_net;
            hz.series_resistor_ref = s.series_resistor_ref;
            hz.return_net = s.return_net;
            hz.max_allowed_separation_mm = s.max_allowed_separation_mm;
            hz.max_allowed_loop_area_mm2 = s.max_allowed_loop_area_mm2;
            hz.same_layer_only = s.same_layer_only;
            hz.endpoint_return_via_radius_mm = s.endpoint_return_via_radius_mm;
            hz.pos_um = driver_pad ? driver_pad->position_um : (gate_pad ? gate_pad->position_um : Vec2{});
            hz.reason = s.reason;
            hz.reasons = s.reasons;
            out.loops.push_back(std::move(s));
            out.hazards.push_back(std::move(hz));
            any_fail = true;
            continue;
        }

        // 1. Extract the drive path polyline (direct or across series R_g).
        CopperPathResult drive_path;
        if (spec.gate_net.empty()) {
            drive_path = trace_copper_path_kicad(pcb, spec.drive_net, *driver_pad, *gate_pad);
        } else {
            const KiCadPad* rg_drv = nullptr;
            const KiCadPad* rg_gate = nullptr;
            if (find_series_resistor_pads(pcb, spec.series_resistor_ref, spec.drive_net, spec.gate_net,
                                          rg_drv, rg_gate)) {
                const CopperPathResult p1 =
                    trace_copper_path_kicad(pcb, spec.drive_net, *driver_pad, *rg_drv);
                const CopperPathResult p2 =
                    trace_copper_path_kicad(pcb, spec.gate_net, *rg_gate, *gate_pad);
                if (p1.found && p2.found) {
                    drive_path.found = true;
                    drive_path.pts_um = p1.pts_um;
                    for (const Vec2& pt : p2.pts_um) {
                        if (drive_path.pts_um.empty() || norm(pt - drive_path.pts_um.back()) > kEpsUm) {
                            drive_path.pts_um.push_back(pt);
                        }
                    }
                    drive_path.layers = p1.layers;
                    drive_path.layers.insert(p2.layers.begin(), p2.layers.end());
                    drive_path.transitions = p1.transitions;
                    drive_path.transitions.insert(drive_path.transitions.end(), p2.transitions.begin(), p2.transitions.end());
                    drive_path.transition_vias_um = p1.transition_vias_um;
                    drive_path.transition_vias_um.insert(drive_path.transition_vias_um.end(),
                                                         p2.transition_vias_um.begin(),
                                                         p2.transition_vias_um.end());
                }
            }
        }

        s.drive_layers.assign(drive_path.layers.begin(), drive_path.layers.end());

        // Use only copper on the connected source-to-driver path.
        const auto ret = trace_copper_path_kicad(pcb, spec.return_net, *source_pad, *driver_ret_pad,
                                                  &drive_path.pts_um);
        s.return_layers.assign(ret.layers.begin(), ret.layers.end());

        if (!drive_path.found) {
            s.reasons.push_back("Drive net copper does not connect the driver pad to the FET gate pad.");
        }
        if (!ret.found) {
            s.reasons.push_back("Return net copper does not connect the FET source pad to the driver return pad.");
        }

        if (drive_path.found && ret.found) {
            // Measure separation from the same path that closes the loop.
            const std::vector<Vec2> drive_samples = sample_polyline_um(drive_path.pts_um, 100.0);
            double max_sep_um = 0.0;
            Vec2 max_sep_pos = drive_path.pts_um.front();
            for (const Vec2& q : drive_samples) {
                double d_um = std::numeric_limits<double>::infinity();
                for (std::size_t i = 1; i < ret.pts_um.size(); ++i)
                    d_um = std::min(d_um, dist_point_segment(q, ret.pts_um[i - 1], ret.pts_um[i]));
                if (d_um > max_sep_um) {
                    max_sep_um = d_um;
                    max_sep_pos = q;
                }
            }
            s.max_separation_mm = max_sep_um / 1000.0;
            s.max_separation_pos_um = max_sep_pos;

            // 4. Compute exact enclosed geometric loop area (mm^2).
            std::vector<Vec2> loop_pts = drive_path.pts_um;
            loop_pts.insert(loop_pts.end(), ret.pts_um.begin(), ret.pts_um.end());
            s.loop_area_mm2 = unsigned_loop_area_um2(loop_pts) / 1e6;

            // 5. Check same_layer_only obligation.
            s.drive_changes_layer =
                (drive_path.layers.size() > 1) || !drive_path.transition_vias_um.empty();
            if (spec.same_layer_only) {
                if (s.drive_changes_layer || drive_path.layers.size() != 1 ||
                    ret.layers != drive_path.layers) {
                    s.same_layer_violation = true;
                    s.reasons.push_back(
                        "Drive net does not remain on the return copper layer as required by same_layer_only.");
                }
            }

            // 6. Check maximum separation and optional loop area thresholds.
            if (max_sep_um > spec.max_separation_um + kEpsUm) {
                std::ostringstream oss;
                oss.imbue(std::locale::classic());
                oss << "Maximum drive-to-return separation " << json_num(s.max_separation_mm, 3)
                    << " mm exceeds limit " << json_num(s.max_allowed_separation_mm, 3) << " mm.";
                s.reasons.push_back(oss.str());
            }
            if (spec.max_loop_area_mm2 > 0.0 && s.loop_area_mm2 > spec.max_loop_area_mm2 + 1e-6) {
                std::ostringstream oss;
                oss.imbue(std::locale::classic());
                oss << "Enclosed drive-return loop area " << json_num(s.loop_area_mm2, 3)
                    << " mm^2 exceeds limit " << json_num(spec.max_loop_area_mm2, 3) << " mm^2.";
                s.reasons.push_back(oss.str());
            }

            // 7. Check driver-end and FET-end return vias when drive_net changes layers.
            if (s.drive_changes_layer) {
                s.driver_transition_pos_um = !drive_path.transition_vias_um.empty()
                                                 ? drive_path.transition_vias_um.front()
                                                 : driver_pad->position_um;
                s.fet_transition_pos_um = !drive_path.transition_vias_um.empty()
                                              ? drive_path.transition_vias_um.back()
                                              : gate_pad->position_um;

                auto nearest_ret_via_um = [&](Vec2 pos, bool driver) -> std::optional<double> {
                    double best = std::numeric_limits<double>::infinity();
                    for (const auto& [vp, span] : ret.connected_vias) {
                        if (span.size() < 2) continue;
                        if (!drive_path.transitions.empty()) {
                            const auto& [from, to] = driver ? drive_path.transitions.front()
                                                           : drive_path.transitions.back();
                            if (!layer_in_list(from, span) || !layer_in_list(to, span)) continue;
                        }
                        if (std::none_of(ret.layers.begin(), ret.layers.end(),
                                         [&](const auto& layer) { return layer_in_list(layer, span); })) continue;
                        best = std::min(best, norm(pos - vp));
                    }
                    if (!std::isfinite(best)) return std::nullopt;
                    return best;
                };

                const auto drv_via_um = nearest_ret_via_um(s.driver_transition_pos_um, true);
                const auto fet_via_um = nearest_ret_via_um(s.fet_transition_pos_um, false);
                if (drv_via_um) s.driver_return_via_mm = *drv_via_um / 1000.0;
                if (fet_via_um) s.fet_return_via_mm = *fet_via_um / 1000.0;

                if (!drv_via_um || *drv_via_um > spec.endpoint_return_via_radius_um + kEpsUm) {
                    std::ostringstream oss;
                    oss.imbue(std::locale::classic());
                    oss << "Driver-end return via on " << spec.return_net;
                    if (s.driver_return_via_mm) {
                        oss << " is " << json_num(*s.driver_return_via_mm, 3)
                            << " mm away (limit " << json_num(s.endpoint_return_via_radius_mm, 3)
                            << " mm).";
                    } else {
                        oss << " is missing (limit " << json_num(s.endpoint_return_via_radius_mm, 3)
                            << " mm).";
                    }
                    s.reasons.push_back(oss.str());
                }
                if (!fet_via_um || *fet_via_um > spec.endpoint_return_via_radius_um + kEpsUm) {
                    std::ostringstream oss;
                    oss.imbue(std::locale::classic());
                    oss << "FET-end return via on " << spec.return_net;
                    if (s.fet_return_via_mm) {
                        oss << " is " << json_num(*s.fet_return_via_mm, 3)
                            << " mm away (limit " << json_num(s.endpoint_return_via_radius_mm, 3)
                            << " mm).";
                    } else {
                        oss << " is missing (limit " << json_num(s.endpoint_return_via_radius_mm, 3)
                            << " mm).";
                    }
                    s.reasons.push_back(oss.str());
                }
            }
        }

        if (s.reasons.empty()) {
            s.status = CheckStatus::Pass;
            s.reason = "Gate-drive loop meets separation, layer, and return-via limits.";
            any_pass = true;
        } else {
            s.status = CheckStatus::Fail;
            s.reason = join_reasons(s.reasons);
            any_fail = true;

            GateLoopHazard hz;
            hz.loop_name = s.loop_name;
            hz.drive_net = s.drive_net;
            hz.gate_net = s.gate_net;
            hz.series_resistor_ref = s.series_resistor_ref;
            hz.return_net = s.return_net;
            hz.drive_layers = s.drive_layers;
            hz.return_layers = s.return_layers;
            hz.loop_area_mm2 = s.loop_area_mm2;
            hz.max_separation_mm = s.max_separation_mm;
            hz.max_allowed_separation_mm = s.max_allowed_separation_mm;
            hz.max_allowed_loop_area_mm2 = s.max_allowed_loop_area_mm2;
            hz.drive_changes_layer = s.drive_changes_layer;
            hz.same_layer_only = s.same_layer_only;
            hz.same_layer_violation = s.same_layer_violation;
            hz.driver_return_via_mm = s.driver_return_via_mm;
            hz.fet_return_via_mm = s.fet_return_via_mm;
            hz.endpoint_return_via_radius_mm = s.endpoint_return_via_radius_mm;
            hz.driver_transition_pos_um = s.driver_transition_pos_um;
            hz.fet_transition_pos_um = s.fet_transition_pos_um;
            hz.pos_um = s.max_separation_pos_um;
            hz.reason = s.reason;
            hz.reasons = s.reasons;
            out.hazards.push_back(std::move(hz));
        }

        out.loops.push_back(std::move(s));
    }

    if (any_fail) {
        out.status = CheckStatus::Fail;
    } else if (any_pass) {
        out.status = CheckStatus::Pass;
    } else {
        out.status = CheckStatus::Unavailable;
    }
    return out;
}

// ---------------------------------------------------------------------------
// 3. Deterministic JSON Serializers
// ---------------------------------------------------------------------------

namespace {

void write_str_array(std::ostringstream& o, const std::vector<std::string>& vals) {
    o << "[";
    for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i) o << ",";
        o << json_escape(vals[i]);
    }
    o << "]";
}

void write_opt_mm(std::ostringstream& o, const std::optional<double>& v) {
    if (v) {
        o << json_num(*v, 4);
    } else {
        o << "null";
    }
}

}  // namespace

std::string format_gate_loop_summaries_json(const std::vector<GateLoopAuditSummary>& loops) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "[";
    for (std::size_t i = 0; i < loops.size(); ++i) {
        const auto& s = loops[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"drive_changes_layer\":" << (s.drive_changes_layer ? "true" : "false") << ","
          << "\"drive_layers\":";
        write_str_array(o, s.drive_layers);
        o << ",\"drive_net\":" << json_escape(s.drive_net) << ","
          << "\"driver_return_via_mm\":";
        write_opt_mm(o, s.driver_return_via_mm);
        o << ",\"endpoint_return_via_radius_mm\":" << json_num(s.endpoint_return_via_radius_mm, 4) << ","
          << "\"fet_return_via_mm\":";
        write_opt_mm(o, s.fet_return_via_mm);
        o << ",\"gate_net\":" << json_escape(s.gate_net) << ","
          << "\"loop_area_mm2\":" << json_num(s.loop_area_mm2, 4) << ","
          << "\"loop_name\":" << json_escape(s.loop_name) << ","
          << "\"max_allowed_loop_area_mm2\":" << json_num(s.max_allowed_loop_area_mm2, 4) << ","
          << "\"max_allowed_separation_mm\":" << json_num(s.max_allowed_separation_mm, 4) << ","
          << "\"max_separation_mm\":" << json_num(s.max_separation_mm, 4) << ","
          << "\"reason\":" << json_escape(s.reason) << ","
          << "\"return_layers\":";
        write_str_array(o, s.return_layers);
        o << ",\"return_net\":" << json_escape(s.return_net) << ","
          << "\"same_layer_only\":" << (s.same_layer_only ? "true" : "false") << ","
          << "\"same_layer_violation\":" << (s.same_layer_violation ? "true" : "false") << ","
          << "\"series_resistor_ref\":" << json_escape(s.series_resistor_ref) << ","
          << "\"status\":" << json_escape(check_status_name(s.status))
          << "}";
    }
    if (!loops.empty()) o << "\n    ";
    o << "]";
    return o.str();
}

std::string format_gate_loop_hazards_json(const std::vector<GateLoopHazard>& hazards) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "[";
    for (std::size_t i = 0; i < hazards.size(); ++i) {
        const auto& h = hazards[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"drive_changes_layer\":" << (h.drive_changes_layer ? "true" : "false") << ","
          << "\"drive_layers\":";
        write_str_array(o, h.drive_layers);
        o << ",\"drive_net\":" << json_escape(h.drive_net) << ","
          << "\"driver_return_via_mm\":";
        write_opt_mm(o, h.driver_return_via_mm);
        o << ",\"driver_transition_mm\":[" << json_num(h.driver_transition_pos_um.x / 1000.0, 4)
          << "," << json_num(h.driver_transition_pos_um.y / 1000.0, 4) << "],"
          << "\"endpoint_return_via_radius_mm\":" << json_num(h.endpoint_return_via_radius_mm, 4) << ","
          << "\"fet_return_via_mm\":";
        write_opt_mm(o, h.fet_return_via_mm);
        o << ",\"fet_transition_mm\":[" << json_num(h.fet_transition_pos_um.x / 1000.0, 4)
          << "," << json_num(h.fet_transition_pos_um.y / 1000.0, 4) << "],"
          << "\"finding_code\":" << json_escape(h.finding_code) << ","
          << "\"gate_net\":" << json_escape(h.gate_net) << ","
          << "\"loop_area_mm2\":" << json_num(h.loop_area_mm2, 4) << ","
          << "\"loop_name\":" << json_escape(h.loop_name) << ","
          << "\"max_allowed_loop_area_mm2\":" << json_num(h.max_allowed_loop_area_mm2, 4) << ","
          << "\"max_allowed_separation_mm\":" << json_num(h.max_allowed_separation_mm, 4) << ","
          << "\"max_separation_mm\":" << json_num(h.max_separation_mm, 4) << ","
          << "\"pos_mm\":[" << json_num(h.pos_um.x / 1000.0, 4) << ","
          << json_num(h.pos_um.y / 1000.0, 4) << "],"
          << "\"reason\":" << json_escape(h.reason) << ","
          << "\"return_layers\":";
        write_str_array(o, h.return_layers);
        o << ",\"return_net\":" << json_escape(h.return_net) << ","
          << "\"same_layer_only\":" << (h.same_layer_only ? "true" : "false") << ","
          << "\"same_layer_violation\":" << (h.same_layer_violation ? "true" : "false") << ","
          << "\"series_resistor_ref\":" << json_escape(h.series_resistor_ref)
          << "}";
    }
    if (!hazards.empty()) o << "\n    ";
    o << "]";
    return o.str();
}

// ---------------------------------------------------------------------------
// 4. Router Corridor Helpers
// ---------------------------------------------------------------------------

GateLoopRoutingPlan plan_gate_loop_routing(const Board& board,
                                           const std::vector<GateLoopSpec>& specs,
                                           const std::vector<std::string>& only_nets,
                                           const std::vector<std::string>& only_parts) {
    GateLoopRoutingPlan plan;
    if (specs.empty()) return plan;

    std::set<int> selected_nets;
    const bool has_filter = !only_nets.empty() || !only_parts.empty();
    if (has_filter) {
        std::set<std::string> net_names(only_nets.begin(), only_nets.end());
        std::set<std::string> part_refs(only_parts.begin(), only_parts.end());
        for (const Pad& p : board.pads) {
            if (p.net >= 0 && part_refs.count(p.ref) > 0) {
                net_names.insert(board.nets[static_cast<std::size_t>(p.net)].name);
            }
        }
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            if (net_names.count(board.nets[ni].name) > 0) {
                selected_nets.insert(static_cast<int>(ni));
            }
        }
    }

    auto net_allowed = [&](int ni) {
        if (ni < 0 || ni >= static_cast<int>(board.nets.size())) return false;
        return !has_filter || selected_nets.count(ni) > 0;
    };

    std::set<int> drive_set;
    std::set<int> return_set;

    for (std::size_t si = 0; si < specs.size(); ++si) {
        const GateLoopSpec& sp = specs[si];
        const int ret_idx = find_board_net(board, sp.return_net);
        const int drv_idx = find_board_net(board, sp.drive_net);
        const int gate_idx = sp.gate_net.empty() ? -1 : find_board_net(board, sp.gate_net);

        bool added_any = false;
        if (drv_idx >= 0 && drv_idx != ret_idx && net_allowed(drv_idx) &&
            drive_set.insert(drv_idx).second) {
            plan.targets.push_back({static_cast<int>(si), drv_idx, ret_idx, false});
            added_any = true;
        }
        if (gate_idx >= 0 && gate_idx != ret_idx && net_allowed(gate_idx) &&
            drive_set.insert(gate_idx).second) {
            plan.targets.push_back({static_cast<int>(si), gate_idx, ret_idx, true});
            added_any = true;
        }
        if (added_any && ret_idx >= 0) {
            return_set.insert(ret_idx);
        }
    }

    for (int d : drive_set) return_set.erase(d);
    plan.drive_net_indices.assign(drive_set.begin(), drive_set.end());
    plan.return_net_indices.assign(return_set.begin(), return_set.end());
    return plan;
}

GateLoopDriveCorridor build_gate_loop_drive_corridor(const Board& work_board,
                                                     const GateLoopSpec& spec,
                                                     int drive_net_index,
                                                     int return_net_index,
                                                     double clearance_margin_um) {
    GateLoopDriveCorridor out;
    if (drive_net_index < 0 || drive_net_index >= static_cast<int>(work_board.nets.size())) {
        return out;
    }

    const Net& drive_net = work_board.nets[static_cast<std::size_t>(drive_net_index)];
    const BoardReturnCopper rc = collect_board_return_copper(work_board, return_net_index);
    out.has_return_copper = !rc.empty();

    // Collect drive_net pads.
    std::vector<const Pad*> drive_pads;
    for (int pi : drive_net.pads) {
        if (pi >= 0 && pi < static_cast<int>(work_board.pads.size())) {
            drive_pads.push_back(&work_board.pads[static_cast<std::size_t>(pi)]);
        }
    }
    if (drive_pads.size() < 2) return out;

    const Pad* start_pad = find_board_pad(work_board, spec.driver_pad);
    const Pad* end_pad = find_board_pad(work_board, spec.gate_pad);
    if (!start_pad || start_pad->net != drive_net_index) start_pad = drive_pads.front();
    if (!end_pad || end_pad->net != drive_net_index || end_pad == start_pad) {
        for (const Pad* p : drive_pads) {
            if (p != start_pad) {
                end_pad = p;
                break;
            }
        }
    }

    // Determine target layer for same_layer_only.
    if (spec.same_layer_only && !work_board.layers.empty()) {
        int chosen = -1;
        double best_len = -1.0;
        for (int layer = 0; layer < static_cast<int>(work_board.layers.size()); ++layer) {
            if (work_board.layers[static_cast<std::size_t>(layer)].power) continue;
            if (!std::all_of(drive_pads.begin(), drive_pads.end(),
                             [layer](const Pad* pad) { return pad->on_layer(layer); })) continue;
            const auto it = rc.layer_length_um.find(layer);
            const double len = it != rc.layer_length_um.end() ? it->second : 0.0;
            if (len > best_len || (len == best_len && rc.layers.contains(layer) && !rc.layers.contains(chosen))) {
                chosen = layer;
                best_len = len;
            }
        }
        if (chosen >= 0) {
            out.target_layer = chosen;
            const Box bb = work_board.outline_bbox().inflated(2000.0);
            const Shape full_rect = Shape::rect(bb.x0, bb.y0, bb.x1, bb.y1);
            for (int l = 0; l < static_cast<int>(work_board.layers.size()); ++l) {
                if (l == chosen) continue;
                Keepout k;
                k.kind = Keepout::Kind::Wire;
                k.layer = l;
                k.shape = full_rect;
                k.allowed_net = -1;
                k.name = "gate_loop_same_layer";
                out.layer_keepouts.push_back(k);
            }
            Keepout kv;
            kv.kind = Keepout::Kind::Via;
            kv.layer = -1;
            kv.shape = full_rect;
            kv.allowed_net = -1;
            kv.name = "gate_loop_no_via";
            out.layer_keepouts.push_back(kv);
        }
    }

    // Build return-guided polyline for drive_net.
    out.guide.guide_id = drive_net_index + 1;
    out.guide.layer = "User.Eco1";
    out.guide.tag = "gate_loop:" + drive_net.name;
    out.guide.matched_net = drive_net.name;
    out.guide.pts_um = trace_return_guide_points(rc, start_pad->pos, end_pad->pos);
    out.guide.total_length_um = 0.0;
    for (std::size_t i = 0; i + 1 < out.guide.pts_um.size(); ++i) {
        out.guide.total_length_um += norm(out.guide.pts_um[i + 1] - out.guide.pts_um[i]);
    }

    // Build bounded corridor wall keepouts outside max_separation_um of return copper.
    out.hard_keepouts = out.layer_keepouts;
    if (!rc.empty() && spec.max_separation_um > 0.0 && std::isfinite(spec.max_separation_um)) {
        const Box bb = work_board.outline_bbox();
        const double w_drive = drive_net.width > 0.0 ? drive_net.width : work_board.default_width;
        const double c_drive =
            drive_net.clearance > 0.0 ? drive_net.clearance : work_board.default_clearance;
        // Account for the router's wire-to-keepout clearance inflation so the corridor
        // interior allows track centerlines up to spec.max_separation_um.
        const double wall_offset = spec.max_separation_um + 0.5 * w_drive + c_drive +
                                   std::max(0.0, clearance_margin_um);
        const double cell = std::clamp(spec.max_separation_um * 0.25, 250.0, 500.0);
        const int nx = std::max(1, static_cast<int>(std::ceil((bb.x1 - bb.x0) / cell)));
        const int ny = std::max(1, static_cast<int>(std::ceil((bb.y1 - bb.y0) / cell)));

        // Guard against huge keepout counts on very large boards.
        if (static_cast<long long>(nx) * static_cast<long long>(ny) <= 40000) {
            auto pad_halo_radius = [&](const Pad* p) {
                Box pb;
                for (const LayerShape& cs : p->copper) pb.add(cs.shape.bbox());
                const double half_diag =
                    !pb.empty() ? 0.5 * norm(Vec2{pb.x1 - pb.x0, pb.y1 - pb.y0}) : 250.0;
                return std::max(half_diag + w_drive + c_drive + clearance_margin_um + 250.0, 600.0);
            };
            auto cell_outside = [&](double x0, double y0, double x1, double y1) {
                const Vec2 pts[5] = {
                    {x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}, {0.5 * (x0 + x1), 0.5 * (y0 + y1)}};
                for (const Vec2& p : pts) {
                    if (rc.distance_to_point(p) <= wall_offset) return false;
                    for (const Pad* dp : drive_pads) {
                        if (norm(p - dp->pos) <= pad_halo_radius(dp)) return false;
                    }
                }
                return true;
            };

            for (int iy = 0; iy < ny; ++iy) {
                const double y0 = bb.y0 + iy * cell;
                const double y1 = std::min(bb.y1, y0 + cell);
                int run_start = -1;
                auto flush_run = [&](int run_end) {
                    if (run_start < 0) return;
                    const double rx0 = bb.x0 + run_start * cell;
                    const double rx1 = std::min(bb.x1, bb.x0 + run_end * cell);
                    Keepout k;
                    k.kind = Keepout::Kind::Wire;
                    k.layer = -1;
                    k.shape = Shape::rect(rx0, y0, rx1, y1);
                    k.allowed_net = -1;
                    k.name = "gate_loop_corridor";
                    out.hard_keepouts.push_back(std::move(k));
                    run_start = -1;
                };
                for (int ix = 0; ix < nx; ++ix) {
                    const double x0 = bb.x0 + ix * cell;
                    const double x1 = std::min(bb.x1, x0 + cell);
                    if (cell_outside(x0, y0, x1, y1)) {
                        if (run_start < 0) run_start = ix;
                    } else {
                        flush_run(ix);
                    }
                }
                flush_run(nx);
            }
        }
    }

    return out;
}

}  // namespace kr
