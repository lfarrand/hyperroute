// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/route_tidy.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>
#include <vector>

#include "kr/diff_pair_tuner.hpp"
#include "kr/dru_rules.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/via_spans.hpp"
#include "existing.hpp"
#include "obstacles.hpp"
#include "route_quality.hpp"

namespace kr {

namespace {

constexpr double kSin5 = 0.08715574274765817;
constexpr double kCos5 = 0.9961946980917455;
constexpr double kMetricEps = 1e-6;

using PtKey = std::pair<long long, long long>;

PtKey pt_key(Vec2 p) { return {std::llround(p.x * 1000.0), std::llround(p.y * 1000.0)}; }

Vec2 quantize_pt(Vec2 p, double upu) {
    if (upu <= 0.0) return p;
    return {static_cast<double>(std::llround(p.x * upu)) / upu,
            static_cast<double>(std::llround(p.y * upu)) / upu};
}

bool octilinear_seg(Vec2 a, Vec2 b, double tol) {
    const double dx = std::abs(b.x - a.x);
    const double dy = std::abs(b.y - a.y);
    return dx <= tol || dy <= tol || std::abs(dx - dy) <= tol;
}

bool unit_vec(Vec2 v, Vec2& out) {
    const double len = norm(v);
    if (len <= kZeroGap) return false;
    out = v * (1.0 / len);
    return true;
}

bool corner_is_acute(Vec2 a, Vec2 b, Vec2 c) {
    Vec2 u, v;
    if (!unit_vec(a - b, u) || !unit_vec(c - b, v)) return false;
    return dot(u, v) > kSin5;
}

bool corner_is_right(Vec2 a, Vec2 b, Vec2 c) {
    Vec2 u, v;
    if (!unit_vec(a - b, u) || !unit_vec(c - b, v)) return false;
    return std::abs(dot(u, v)) <= kSin5;
}

std::string json_escape(const std::string& src) {
    std::string out;
    out.reserve(src.size() + 4);
    for (char ch : src) {
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
            out.push_back(ch);
        } else if (ch == '\n') {
            out += "\\n";
        } else if (ch == '\r') {
            out += "\\r";
        } else if (ch == '\t') {
            out += "\\t";
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

// Compute pad center, principal axes, and shape classification on `layer`.
struct PadAxisInfo {
    bool valid = false;
    bool is_round = true;
    Vec2 center{};
    double min_dim = 0.0;
    std::vector<Vec2> axes;  // unit vectors along valid principal entry directions
    std::vector<const Shape*> shapes;
};

PadAxisInfo analyze_pad_on_layer(const Pad& pad, int layer) {
    PadAxisInfo info;
    for (const auto& cs : pad.copper) {
        if (cs.layer == -1 || cs.layer == layer) info.shapes.push_back(&cs.shape);
    }
    if (info.shapes.empty()) return info;
    info.valid = true;
    bool pos_inside = false;
    for (const Shape* sh : info.shapes) {
        if (point_in_shape(pad.pos, *sh)) {
            pos_inside = true;
            break;
        }
    }
    const Shape& primary = *info.shapes.front();
    const Box bb = primary.bbox();
    info.center = pos_inside ? pad.pos : Vec2{(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};

    if (primary.kind == Shape::Kind::Circle) {
        info.is_round = true;
        info.min_dim = 2.0 * primary.r;
        info.axes = {{1.0, 0.0}, {0.0, 1.0}};
        return info;
    }
    if (primary.kind == Shape::Kind::Capsule) {
        const Vec2 diff = primary.b - primary.a;
        const double span = norm(diff);
        info.min_dim = 2.0 * primary.r;
        if (span > 1e-3) {
            info.is_round = false;
            info.axes = {diff * (1.0 / span)};
        } else {
            info.is_round = true;
            info.axes = {{1.0, 0.0}, {0.0, 1.0}};
        }
        return info;
    }
    // Polygon (axis-aligned or rotated rectangular/oblong SMD pad).
    Vec2 best_edge{1.0, 0.0};
    double best_len = 0.0;
    const std::size_t nv = primary.pts.size();
    for (std::size_t idx = 0; idx < nv; ++idx) {
        const Vec2 e = primary.pts[(idx + 1) % nv] - primary.pts[idx];
        const double elen = norm(e);
        if (elen > best_len) {
            best_len = elen;
            best_edge = e * (1.0 / elen);
        }
    }
    const Vec2 perp{-best_edge.y, best_edge.x};
    double lo1 = 1e300, hi1 = -1e300, lo2 = 1e300, hi2 = -1e300;
    for (const Vec2& vp : primary.pts) {
        const double p1 = dot(vp, best_edge);
        const double p2 = dot(vp, perp);
        lo1 = std::min(lo1, p1);
        hi1 = std::max(hi1, p1);
        lo2 = std::min(lo2, p2);
        hi2 = std::max(hi2, p2);
    }
    const double span1 = std::max(0.0, hi1 - lo1);
    const double span2 = std::max(0.0, hi2 - lo2);
    info.min_dim = std::min(span1, span2);
    info.is_round = false;
    if (span1 > 1.15 * span2) {
        info.axes = {best_edge};
    } else if (span2 > 1.15 * span1) {
        info.axes = {perp};
    } else {
        info.axes = {best_edge, perp};
    }
    return info;
}

struct PadEntryVerdict {
    bool at_pad = false;
    int pad_idx = -1;
    bool off_center = false;
    bool acute_entry = false;
    bool axis_aligned = false;
    bool is_straight = false;
};

PadEntryVerdict classify_wire_end_at_pad(const Board& board,
                                         int net_idx,
                                         const RoutedWire& wire,
                                         bool at_back,
                                         const std::set<PtKey>& via_keys,
                                         const std::map<std::pair<int, PtKey>, int>& ep_degree) {
    PadEntryVerdict v;
    if (wire.pts.size() < 2 || net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return v;
    const Vec2 end_pt = at_back ? wire.pts.back() : wire.pts.front();
    const Vec2 prev_pt = at_back ? wire.pts[wire.pts.size() - 2] : wire.pts[1];
    const PtKey ek = pt_key(end_pt);
    if (via_keys.count(ek) != 0) return v;
    const auto deg_it = ep_degree.find({wire.layer, ek});
    if (deg_it != ep_degree.end() && deg_it->second > 1) return v;

    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    int matched_pad = -1;
    double best_center_dist = 1e300;
    for (int pi : net.pads) {
        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
        bool hits = false;
        for (const auto& cs : pad.copper) {
            if (cs.layer != -1 && cs.layer != wire.layer) continue;
            if (dist_point_shape(end_pt, cs.shape) <= wire.width * 0.5 + kZeroGap) {
                hits = true;
                break;
            }
        }
        if (!hits) continue;
        const double dc = norm(end_pt - pad.pos);
        if (dc < best_center_dist) {
            best_center_dist = dc;
            matched_pad = pi;
        }
    }
    if (matched_pad < 0) return v;

    const PadAxisInfo pinfo = analyze_pad_on_layer(board.pads[static_cast<std::size_t>(matched_pad)], wire.layer);
    if (!pinfo.valid) return v;

    v.at_pad = true;
    v.pad_idx = matched_pad;
    const double center_tol = std::max(10.0, 0.08 * pinfo.min_dim);
    v.off_center = norm(end_pt - pinfo.center) > center_tol;
    if (wire.pts.size() >= 3) {
        const Vec2 prev2_pt = at_back ? wire.pts[wire.pts.size() - 3] : wire.pts[2];
        v.acute_entry = corner_is_acute(prev2_pt, prev_pt, end_pt);
    }
    Vec2 dir;
    if (unit_vec(end_pt - prev_pt, dir)) {
        if (pinfo.is_round) {
            v.axis_aligned = !v.off_center;
        } else {
            for (const Vec2& ax : pinfo.axes) {
                if (std::abs(dot(dir, ax)) >= kCos5) {
                    v.axis_aligned = true;
                    break;
                }
            }
        }
    }
    v.is_straight = !v.off_center && !v.acute_entry && v.axis_aligned;
    return v;
}

PadEntryMetrics measure_net_pad_entries(const Board& board, const NetRoute& nr, int net_idx) {
    PadEntryMetrics m;
    std::set<PtKey> via_keys;
    for (const auto& v : nr.vias) via_keys.insert(pt_key(v.pos));
    std::map<std::pair<int, PtKey>, int> ep_degree;
    for (const auto& w : nr.wires) {
        if (w.pts.size() < 2) continue;
        ++ep_degree[{w.layer, pt_key(w.pts.front())}];
        ++ep_degree[{w.layer, pt_key(w.pts.back())}];
    }
    for (const auto& w : nr.wires) {
        if (w.pts.size() < 2) continue;
        for (bool at_back : {false, true}) {
            const PadEntryVerdict ev = classify_wire_end_at_pad(board, net_idx, w, at_back, via_keys, ep_degree);
            if (!ev.at_pad) continue;
            ++m.total_entries;
            if (ev.is_straight) {
                ++m.straight_entries;
            } else {
                ++m.non_straight_entries;
            }
            if (ev.acute_entry) ++m.acute_entries;
            if (ev.off_center) ++m.off_center_entries;
        }
    }
    return m;
}

// Per-net exact metrics (matching Item 138's route_quality.cpp definitions + pad entry).
struct NetTidyMetrics {
    int jogs = 0;
    int bends = 0;
    int right_angles = 0;
    int acute_corners = 0;
    int segments = 0;
    int vias = 0;
    double length_um = 0.0;
    PadEntryMetrics pad_entry{};
};

NetTidyMetrics measure_net_metrics(const Board& board, const NetRoute& nr, int net_idx) {
    NetTidyMetrics out;
    out.vias = static_cast<int>(nr.vias.size());
    struct Seg {
        int layer;
        Vec2 a, b, unit;
        double length, width;
    };
    using JKey = std::tuple<int, double, double>;
    std::vector<Seg> segs;
    std::map<JKey, std::vector<Vec2>> joints;
    for (const auto& w : nr.wires) {
        for (std::size_t idx = 1; idx < w.pts.size(); ++idx) {
            const Vec2 a = w.pts[idx - 1];
            const Vec2 b = w.pts[idx];
            const double len = norm(b - a);
            if (len <= 0.0) continue;
            const Vec2 u = (b - a) * (1.0 / len);
            segs.push_back({w.layer, a, b, u, len, w.width});
            ++out.segments;
            out.length_um += len;
            joints[{w.layer, a.x, a.y}].push_back(u);
            joints[{w.layer, b.x, b.y}].push_back(u * -1.0);
        }
    }
    for (const auto& [pt, arms] : joints) {
        (void)pt;
        if (arms.size() != 2) continue;
        const double d = dot(arms[0], arms[1]);
        if (d > -kCos5) ++out.bends;
        if (std::abs(d) <= kSin5) ++out.right_angles;
        if (d > kSin5) ++out.acute_corners;
    }
    for (const auto& s : segs) {
        if (s.length > 2.0 * s.width + kZeroGap) continue;
        const auto& ja = joints.at({s.layer, s.a.x, s.a.y});
        const auto& jb = joints.at({s.layer, s.b.x, s.b.y});
        if (ja.size() != 2 || jb.size() != 2) continue;
        const Vec2 u = ja[0] + ja[1] - s.unit;
        const Vec2 v = jb[0] + jb[1] + s.unit;
        if (dot(u, v) <= -kCos5 && std::abs(dot(u, s.unit)) < kCos5 && std::abs(dot(v, s.unit)) < kCos5) {
            ++out.jogs;
        }
    }
    out.pad_entry = measure_net_pad_entries(board, nr, net_idx);
    return out;
}

// Compute connected components of pads and touched same-net planes for a single net.
struct NetConnectivitySig {
    std::vector<int> pad_root;
    std::vector<int> plane_root;
    std::vector<bool> plane_touched;
    // A slide can move the opposite end of the same track. Count open ends at each position.
    std::multiset<std::pair<int, PtKey>> open_ends;
};

Shape make_plane_poly(const Plane& pl) {
    Shape sh = Shape::polygon(pl.outline);
    for (const auto& win : pl.windows) {
        if (win.size() >= 3) sh.holes.push_back(Shape::polygon(win));
    }
    return sh;
}

NetConnectivitySig compute_net_connectivity(const Board& board, const RouteResult& result, int net_idx) {
    NetConnectivitySig sig;
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size() ||
        static_cast<std::size_t>(net_idx) >= result.nets.size()) {
        return sig;
    }
    struct Item {
        LayerSpan span;
        Shape shape;
        KiCadArc arc;
        Box bbox{};
        int pad = -1;
        bool is_arc = false;
        bool track = false;
        bool at_start = false;
        bool at_end = false;

        Vec2 start() const { return is_arc ? arc.start_um : shape.a; }
        Vec2 end() const { return is_arc ? arc.end_um : shape.b; }
        double radius() const { return is_arc ? arc.width_um * 0.5 : shape.r; }
        bool overlaps_cap(Vec2 p, double r) const {
            if (is_arc) return arc.distance_um(p) < r + radius() - kZeroGap;
            return dist_point_shape(p, shape) < r - kZeroGap;
        }
    };
    auto make_layer_span = [](int lyr) -> LayerSpan {
        return lyr < 0 ? LayerSpan{-1, -1} : LayerSpan{lyr, lyr};
    };
    std::vector<Item> items;
    auto push_shape = [&](LayerSpan sp, Shape sh, int pad, bool track = false) {
        Item it;
        it.span = sp;
        it.bbox = sh.bbox();
        it.shape = std::move(sh);
        it.pad = pad;
        it.track = track;
        items.push_back(std::move(it));
    };
    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    const NetRoute& nr = result.nets[static_cast<std::size_t>(net_idx)];

    for (std::size_t pi = 0; pi < net.pads.size(); ++pi) {
        for (const auto& cs : board.pads[static_cast<std::size_t>(net.pads[pi])].copper) {
            push_shape(make_layer_span(cs.layer), cs.shape, static_cast<int>(pi));
        }
    }
    for (const auto& w : nr.wires) {
        for (std::size_t idx = 0; idx + 1 < w.pts.size(); ++idx) {
            push_shape(make_layer_span(w.layer), Shape::capsule(w.pts[idx], w.pts[idx + 1], w.width * 0.5), -1, true);
        }
    }
    for (const auto& a : nr.arcs) {
        Item it;
        it.span = make_layer_span(a.layer);
        it.is_arc = true;
        it.track = true;
        it.arc.start_um = a.start;
        it.arc.mid_um = a.mid;
        it.arc.end_um = a.end;
        it.arc.width_um = a.width;
        for (const auto& c : it.arc.chords(true)) {
            it.bbox.add(Shape::capsule(c.start_um, c.end_um, c.width_um * 0.5).bbox());
        }
        items.push_back(std::move(it));
    }
    for (const auto& v : nr.vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        push_shape(effective_via_span(board, vp), Shape::circle(v.pos, vp.diameter * 0.5), -1);
    }
    if (!board.fixed_wires.empty() || !board.fixed_vias.empty() || !result.fixed_wire_kept_parts.empty()) {
        auto add_fixed_wire = [&](const FixedWire& fw) {
            if (fw.net != net_idx || fw.pts.empty()) return;
            for (std::size_t idx = 0; idx == 0 || idx + 1 < fw.pts.size(); ++idx) {
                const Vec2 pt_end = fw.pts.size() > 1 ? fw.pts[idx + 1] : fw.pts[idx];
                push_shape(make_layer_span(fw.layer), Shape::capsule(fw.pts[idx], pt_end, fw.width * 0.5),
                           -1, fw.pts.size() > 1);
            }
        };
        for (std::size_t fi = 0; fi < board.fixed_wires.size(); ++fi) {
            if (fi >= result.fixed_wire_removed.size() || !result.fixed_wire_removed[fi]) {
                add_fixed_wire(board.fixed_wires[fi]);
            }
        }
        for (const auto& part : result.fixed_wire_kept_parts) add_fixed_wire(part.second);
        for (std::size_t fi = 0; fi < board.fixed_vias.size(); ++fi) {
            const FixedVia& fv = board.fixed_vias[fi];
            if (fv.net != net_idx) continue;
            if (fi < result.fixed_via_removed.size() && result.fixed_via_removed[fi]) continue;
            if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
            const bool has_override = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
            const LayerSpan vspan = has_override ? resolve_via_span(board, fv) : effective_via_span(board, vp);
            push_shape(vspan, Shape::circle(fv.pos, vp.diameter * 0.5), -1);
        }
    }

    // Each plane can connect separate groups of pads.
    const std::size_t first_plane = items.size();
    for (const auto& pl : board.planes) {
        if (pl.net != net_idx || pl.outline.size() < 3) continue;
        push_shape(make_layer_span(pl.layer), make_plane_poly(pl), -1);
    }
    sig.plane_touched.resize(items.size() - first_plane);

    std::vector<int> parent(items.size());
    for (std::size_t idx = 0; idx < parent.size(); ++idx) parent[idx] = static_cast<int>(idx);
    std::function<int(int)> find_root = [&](int x) -> int {
        return parent[static_cast<std::size_t>(x)] == x
                   ? x
                   : (parent[static_cast<std::size_t>(x)] = find_root(parent[static_cast<std::size_t>(x)]));
    };
    auto unite = [&](int a, int b) {
        const int ra = find_root(a);
        const int rb = find_root(b);
        if (ra != rb) parent[static_cast<std::size_t>(ra)] = rb;
    };

    std::vector<int> first_pad_item(net.pads.size(), -1);
    for (std::size_t idx = 0; idx < items.size(); ++idx) {
        const int p = items[idx].pad;
        if (p < 0) continue;
        if (first_pad_item[static_cast<std::size_t>(p)] < 0) {
            first_pad_item[static_cast<std::size_t>(p)] = static_cast<int>(idx);
        } else {
            unite(static_cast<int>(idx), first_pad_item[static_cast<std::size_t>(p)]);
        }
    }
    // KiCad needs an overlap at each end. Use the actual curve for an arc.
    // If a track overlaps both ends, count only the nearer end. For equal distances, count the second end.
    auto check_ends = [](Item& t, const Item& other) {
        if (!t.track || (t.at_start && t.at_end)) return;
        const bool start = other.overlaps_cap(t.start(), t.radius());
        const bool end = other.overlaps_cap(t.end(), t.radius());
        if (start && end && other.track) {
            auto nearest = [&](Vec2 p) { return std::min(norm(p - other.start()), norm(p - other.end())); };
            if (nearest(t.start()) < nearest(t.end()) - kZeroGap) t.at_start = true;
            else t.at_end = true;
        } else {
            t.at_start |= start;
            t.at_end |= end;
        }
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Box bi = items[i].bbox.inflated(1e-5);
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            if (!spans_overlap(items[i].span, items[j].span)) continue;
            const Box bj = items[j].bbox;
            if (bi.x1 < bj.x0 || bi.x0 > bj.x1 || bi.y1 < bj.y0 || bi.y0 > bj.y1) continue;
            bool connected = false;
            if (items[i].is_arc && items[j].is_arc) {
                connected = std::max(0.0, items[i].arc.arc_distance_um(items[j].arc) -
                                              0.5 * (items[i].arc.width_um + items[j].arc.width_um)) <= 1e-6;
            } else if (items[i].is_arc) {
                connected = std::max(0.0, items[i].arc.distance_to_shape_um(items[j].shape) -
                                              items[i].arc.width_um * 0.5) <= 1e-6;
            } else if (items[j].is_arc) {
                connected = std::max(0.0, items[j].arc.distance_to_shape_um(items[i].shape) -
                                              items[j].arc.width_um * 0.5) <= 1e-6;
            } else {
                connected = shapes_connect(items[i].shape, items[j].shape);
            }
            if (connected) {
                if (j < first_plane) {
                    check_ends(items[i], items[j]);
                    check_ends(items[j], items[i]);
                }
                unite(static_cast<int>(i), static_cast<int>(j));
                if (i < first_plane && j >= first_plane) sig.plane_touched[j - first_plane] = true;
            }
        }
    }

    for (const auto& t : items) {
        if (!t.track) continue;
        if (!t.at_start) sig.open_ends.emplace(t.span.from, pt_key(t.start()));
        if (!t.at_end) sig.open_ends.emplace(t.span.from, pt_key(t.end()));
    }
    sig.pad_root.assign(net.pads.size(), -1);
    for (std::size_t pi = 0; pi < net.pads.size(); ++pi) {
        if (first_pad_item[pi] >= 0) sig.pad_root[pi] = find_root(first_pad_item[pi]);
    }

    for (std::size_t i = first_plane; i < items.size(); ++i) {
        sig.plane_root.push_back(find_root(static_cast<int>(i)));
    }
    return sig;
}

bool connectivity_sig_preserved(const NetConnectivitySig& before, const NetConnectivitySig& after) {
    // A partial route can already have open ends. Reject each new open end.
    if (!std::includes(before.open_ends.begin(), before.open_ends.end(),
                       after.open_ends.begin(), after.open_ends.end())) return false;
    if (before.pad_root.size() != after.pad_root.size()) return false;
    if (before.plane_touched.size() != after.plane_touched.size()) return false;
    for (std::size_t i = 0; i < before.pad_root.size(); ++i) {
        if (before.pad_root[i] < 0) continue;
        for (std::size_t j = i + 1; j < before.pad_root.size(); ++j) {
            if (before.pad_root[i] == before.pad_root[j] && after.pad_root[i] != after.pad_root[j]) {
                return false;
            }
        }
        for (std::size_t p = 0; p < before.plane_root.size(); ++p) {
            if (before.pad_root[i] == before.plane_root[p] && after.pad_root[i] != after.plane_root[p]) {
                return false;
            }
        }
    }
    for (std::size_t pi = 0; pi < before.plane_touched.size(); ++pi) {
        if (before.plane_touched[pi] && !after.plane_touched[pi]) return false;
    }
    return true;
}

// Protected-intent guard evaluator.
enum class GuardBlock { None, Tuned, DiffPair, LockedOrKept, Teardrop };

void record_guard_block(ProtectedGuardCounts& counts, GuardBlock blk) {
    switch (blk) {
        case GuardBlock::None:
            break;
        case GuardBlock::Tuned:
            ++counts.refused_tuned;
            break;
        case GuardBlock::DiffPair:
            ++counts.refused_diff_pair;
            break;
        case GuardBlock::LockedOrKept:
            ++counts.refused_locked_or_kept;
            break;
        case GuardBlock::Teardrop:
            ++counts.refused_teardrop;
            break;
    }
}

class GuardEvaluator {
public:
    GuardEvaluator(const Board& board, const ProtectedIntent& intent) : intent_(intent) {
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            const std::string& nm = board.nets[ni].name;
            const int nidx = static_cast<int>(ni);
            if (intent.tuned_nets.count(nidx) != 0 || intent.tuned_net_names.count(nm) != 0) {
                tuned_nets_.insert(nidx);
            }
            if (intent.diff_pair_nets.count(nidx) != 0 || intent.diff_pair_net_names.count(nm) != 0) {
                diff_pair_nets_.insert(nidx);
            }
            if (intent.locked_nets.count(nidx) != 0 || intent.locked_net_names.count(nm) != 0) {
                locked_nets_.insert(nidx);
            }
        }
    }

    GuardBlock check_net(int net_idx) const {
        if (tuned_nets_.count(net_idx) != 0) return GuardBlock::Tuned;
        if (diff_pair_nets_.count(net_idx) != 0) return GuardBlock::DiffPair;
        if (locked_nets_.count(net_idx) != 0) return GuardBlock::LockedOrKept;
        return GuardBlock::None;
    }

    GuardBlock check_point(int net_idx, int layer, Vec2 p) const {
        for (const auto& j : intent_.teardrop_junctions) {
            if (j.net >= 0 && j.net != net_idx) continue;
            if (j.layer >= 0 && layer >= 0 && j.layer != layer) continue;
            if (norm(p - j.pos) <= j.radius_um + kZeroGap) return GuardBlock::Teardrop;
        }
        for (const auto& j : intent_.locked_junctions) {
            if (j.net >= 0 && j.net != net_idx) continue;
            if (j.layer >= 0 && layer >= 0 && j.layer != layer) continue;
            if (norm(p - j.pos) <= j.radius_um + kZeroGap) return GuardBlock::LockedOrKept;
        }
        return GuardBlock::None;
    }

    GuardBlock check_segment(int net_idx, int layer, Vec2 a, Vec2 b) const {
        const GuardBlock pa = check_point(net_idx, layer, a);
        if (pa != GuardBlock::None) return pa;
        const GuardBlock pb = check_point(net_idx, layer, b);
        if (pb != GuardBlock::None) return pb;
        auto matches_seg = [&](const ProtectedSegment& ps) -> bool {
            if (ps.net >= 0 && ps.net != net_idx) return false;
            if (ps.layer >= 0 && layer >= 0 && ps.layer != layer) return false;
            return dist_segment_segment(a, b, ps.a, ps.b) <= ps.tol_um + kZeroGap;
        };
        for (const auto& ps : intent_.tuned_segments) {
            if (matches_seg(ps)) return GuardBlock::Tuned;
        }
        for (const auto& ps : intent_.coupled_pair_segments) {
            if (matches_seg(ps)) return GuardBlock::DiffPair;
        }
        for (const auto& ps : intent_.locked_segments) {
            if (matches_seg(ps)) return GuardBlock::LockedOrKept;
        }
        return GuardBlock::None;
    }

    GuardBlock check_wire_range(int net_idx, int layer, const std::vector<Vec2>& pts, std::size_t from,
                                std::size_t to) const {
        for (std::size_t idx = from; idx <= to && idx < pts.size(); ++idx) {
            const GuardBlock gp = check_point(net_idx, layer, pts[idx]);
            if (gp != GuardBlock::None) return gp;
        }
        for (std::size_t idx = from; idx < to && idx + 1 < pts.size(); ++idx) {
            const GuardBlock gs = check_segment(net_idx, layer, pts[idx], pts[idx + 1]);
            if (gs != GuardBlock::None) return gs;
        }
        return GuardBlock::None;
    }

private:
    const ProtectedIntent& intent_;
    std::set<int> tuned_nets_;
    std::set<int> diff_pair_nets_;
    std::set<int> locked_nets_;
};

// Dynamic bucketed spatial index for fast exact Tier-1 clearance pre-filtering.
class TidyDynamicIndex {
public:
    struct Entry {
        int net = -1;
        int layer = -1;  // -1: via
        Shape shape;
        double drill = 0.0;
        bool alive = true;
    };

    TidyDynamicIndex(const Box& area, double bucket) : area_(area), bucket_(bucket) {
        bucket_ = detail::bucket_grid(area, bucket, nx_, ny_);
        cells_.resize(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_));
    }

    int add(const Entry& e) {
        const int id = static_cast<int>(entries_.size());
        entries_.push_back(e);
        seen_.push_back(0);
        visit(e.shape.bbox(), [&](std::vector<int>& cell) { cell.push_back(id); });
        return id;
    }

    void remove(int id) {
        if (id >= 0 && static_cast<std::size_t>(id) < entries_.size()) {
            entries_[static_cast<std::size_t>(id)].alive = false;
        }
    }

    template <typename Fn>
    void query(const Box& q, Fn&& fn) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit(q, [&](const std::vector<int>& cell) {
            for (int id : cell) {
                const std::size_t uid = static_cast<std::size_t>(id);
                if (seen_[uid] == stamp_ || !entries_[uid].alive) continue;
                seen_[uid] = stamp_;
                fn(entries_[uid]);
            }
        });
    }

private:
    template <typename Fn>
    void visit(const Box& b, Fn&& fn) {
        const int x0 = cell_x(b.x0);
        const int x1 = cell_x(b.x1);
        const int y0 = cell_y(b.y0);
        const int y1 = cell_y(b.y1);
        for (int cy = y0; cy <= y1; ++cy) {
            for (int cx = x0; cx <= x1; ++cx) {
                fn(cells_[static_cast<std::size_t>(cy) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(cx)]);
            }
        }
    }

    int cell_x(double x) const {
        return std::clamp(detail::floor_to_cell((x - area_.x0) / bucket_), 0, nx_ - 1);
    }
    int cell_y(double y) const {
        return std::clamp(detail::floor_to_cell((y - area_.y0) / bucket_), 0, ny_ - 1);
    }

    Box area_;
    double bucket_;
    int nx_ = 1;
    int ny_ = 1;
    std::vector<std::vector<int>> cells_;
    std::vector<Entry> entries_;
    std::vector<uint32_t> seen_;
    uint32_t stamp_ = 0;
};

class LocalClearanceOracle {
public:
    LocalClearanceOracle(const Board& board, const RouteResult& result, const RouterOptions& raw_opt)
        : board_(board),
          opt_(detail::with_margin(raw_opt)),
          pol_(detail::PolicyContext::build(board, opt_)),
          pol_on_(pol_.active),
          rm_(detail::routed_margin(board, opt_)) {
        if (result.fixed_wire_removed.empty() && result.fixed_via_removed.empty()) {
            statics_ = detail::build_static_items(board_, opt_, true);
        } else {
            statics_ = detail::build_static_items(detail::board_as_written(board_, result), opt_, true);
        }
        std::vector<Box> sboxes;
        sboxes.reserve(statics_.size());
        Box area;
        for (const auto& st : statics_) {
            sboxes.push_back(st.shape.bbox());
            area.add(sboxes.back());
        }
        sidx_.build(sboxes, 2000.0);
        for (const auto& nr : result.nets) {
            for (const auto& w : nr.wires) {
                for (const Vec2& p : w.pts) area.add(p);
            }
            for (const auto& v : nr.vias) area.add(v.pos);
        }
        if (area.empty()) area = {-1000.0, -1000.0, 1000.0, 1000.0};

        double max_c = opt_.edge_clearance_um;
        for (const auto& st : statics_) max_c = std::max(max_c, st.clearance);
        for (std::size_t ni = 0; ni < board_.nets.size(); ++ni) {
            max_c = std::max(max_c, detail::net_clearance(board_, static_cast<int>(ni), opt_));
        }
        double max_drill = 0.0;
        for (const auto& vp : board_.vias) max_drill = std::max(max_drill, vp.drill);
        max_c = std::max(max_c, opt_.hole_clearance_um + max_drill * 0.5);
        if (pol_on_) {
            max_c = std::max(max_c, std::max(pol_.global_max_hard_ka, pol_.global_max_dru_clearance) +
                                        opt_.clearance_margin_um);
        }
        double max_w = board_.default_width;
        for (const auto& nr : result.nets) {
            for (const auto& w : nr.wires) max_w = std::max(max_w, w.width);
        }
        reach_ = max_c + max_w + max_drill + 1.0;

        didx_ = std::make_unique<TidyDynamicIndex>(area.inflated(reach_), 2000.0);
        net_ids_.resize(result.nets.size());
        for (std::size_t ni = 0; ni < result.nets.size(); ++ni) {
            index_net(static_cast<int>(ni), result.nets[ni]);
        }
    }

    void update_net(int net_idx, const NetRoute& nr) {
        const std::size_t uni = static_cast<std::size_t>(net_idx);
        if (uni >= net_ids_.size()) return;
        for (int id : net_ids_[uni]) didx_->remove(id);
        net_ids_[uni].clear();
        index_net(net_idx, nr);
    }

    bool segment_clear(int net_idx, int layer, Vec2 a, Vec2 b, double width) const {
        if (!board_.boundaries.empty() && (!board_.inside_outline(a) || !board_.inside_outline(b))) return false;
        if (pol_on_) {
            if (!pol_.is_layer_allowed(net_idx, layer)) return false;
            if (pol_.dru_active &&
                !pol_.check_dru_segment(net_idx, layer, a, b, width, opt_.clearance_margin_um)) {
                return false;
            }
        }
        const Shape seg = Shape::capsule(a, b, width * 0.5);
        const double c = detail::net_clearance(board_, net_idx, opt_);
        const Box q = seg.bbox().inflated(reach_);
        bool ok = true;
        sidx_.query(q, [&](int si) {
            if (!ok) return;
            const detail::StaticItem& st = statics_[static_cast<std::size_t>(si)];
            if (st.layer >= 0 && st.layer != layer) return;
            double need = c;
            switch (st.kind) {
                case detail::StaticItem::Kind::ViaKeepout:
                    return;
                case detail::StaticItem::Kind::Edge:
                    need = opt_.edge_clearance_um;
                    break;
                case detail::StaticItem::Kind::Keepout:
                case detail::StaticItem::Kind::WireKeepout:
                    if (st.rule_area) need = st.clearance;
                    break;
                case detail::StaticItem::Kind::MaskKeepout:
                    if (st.net == net_idx && net_idx >= 0) return;
                    need = st.clearance;
                    break;
                case detail::StaticItem::Kind::Pad:
                case detail::StaticItem::Kind::FixedCopper:
                    if (st.net == net_idx && net_idx >= 0) return;
                    need = std::max(c, st.clearance);
                    if (pol_on_) {
                        const DruItemType tb = detail::static_item_dru_type(
                            st.kind, st.multilayer, st.is_fixed_via, st.drill, st.pad_hole);
                        need = pol_.effective_pair_clearance(net_idx, st.net, layer, a, b, need,
                                                             opt_.clearance_margin_um, DruItemType::Track, tb);
                    }
                    if (st.drill > 0.0 && dist_point_shape(st.shape.a, seg) < st.drill * 0.5 + opt_.hole_clearance_um) {
                        ok = false;
                    }
                    break;
            }
            const double d = dist_shape_shape(seg, st.shape);
            if (d < need || d <= kZeroGap) ok = false;
        });
        if (!ok) return false;
        didx_->query(q, [&](const TidyDynamicIndex::Entry& other) {
            if (!ok || other.net == net_idx) return;
            if (other.layer >= 0 && other.layer != layer) return;
            double need = std::max(detail::routed_clearance(board_, net_idx, opt_),
                                   detail::routed_clearance(board_, other.net, opt_));
            if (pol_on_) {
                const DruItemType tb = (other.layer < 0 || other.drill > 0.0) ? DruItemType::Via : DruItemType::Track;
                need = pol_.effective_pair_clearance(net_idx, other.net, layer, a, b, need, rm_, DruItemType::Track, tb);
            }
            const double d = dist_shape_shape(seg, other.shape);
            if (d < need || d <= kZeroGap) ok = false;
            if (other.drill > 0.0 && dist_point_shape(other.shape.a, seg) < other.drill * 0.5 + opt_.hole_clearance_um) {
                ok = false;
            }
        });
        return ok;
    }

    bool net_wires_clear(int net_idx, const NetRoute& nr) const {
        for (const auto& w : nr.wires) {
            for (std::size_t idx = 0; idx + 1 < w.pts.size(); ++idx) {
                if (!segment_clear(net_idx, w.layer, w.pts[idx], w.pts[idx + 1], w.width)) return false;
            }
        }
        return true;
    }

    bool is_layer_allowed(int net_idx, int layer) const {
        return !pol_on_ || pol_.is_layer_allowed(net_idx, layer);
    }

    double required_layer_width(int net_idx, int layer, double fallback) const {
        return pol_on_ ? pol_.layer_width(net_idx, layer, fallback) : fallback;
    }

private:
    void index_net(int net_idx, const NetRoute& nr) {
        const std::size_t uni = static_cast<std::size_t>(net_idx);
        for (const auto& w : nr.wires) {
            for (std::size_t idx = 0; idx + 1 < w.pts.size(); ++idx) {
                net_ids_[uni].push_back(didx_->add(
                    {net_idx, w.layer, Shape::capsule(w.pts[idx], w.pts[idx + 1], w.width * 0.5), 0.0, true}));
            }
        }
        for (const auto& v : nr.vias) {
            const bool known = v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < board_.vias.size();
            const double rad = known ? board_.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5 : 0.0;
            const double drl = known ? board_.vias[static_cast<std::size_t>(v.padstack)].drill : 0.0;
            net_ids_[uni].push_back(didx_->add({net_idx, -1, Shape::circle(v.pos, rad), drl, true}));
        }
    }

    const Board& board_;
    RouterOptions opt_;
    detail::PolicyContext pol_;
    bool pol_on_ = false;
    double rm_ = 0.0;
    double reach_ = 1000.0;
    std::vector<detail::StaticItem> statics_;
    detail::SpatialIndex sidx_;
    std::unique_ptr<TidyDynamicIndex> didx_;
    std::vector<std::vector<int>> net_ids_;
};

// Clean up duplicate and collinear vertices on a wire while preserving explicit anchors.
void normalize_wire_pts(std::vector<Vec2>& pts, const std::set<PtKey>& keep_keys, double upu) {
    if (upu > 0.0) {
        for (Vec2& p : pts) p = quantize_pt(p, upu);
    }
    std::vector<Vec2> dedup;
    dedup.reserve(pts.size());
    for (const Vec2& p : pts) {
        if (dedup.empty() || norm(p - dedup.back()) > kZeroGap) dedup.push_back(p);
    }
    if (dedup.size() < 3) {
        pts = std::move(dedup);
        return;
    }
    std::vector<Vec2> out;
    out.reserve(dedup.size());
    out.push_back(dedup.front());
    for (std::size_t idx = 1; idx + 1 < dedup.size(); ++idx) {
        const Vec2 prev = out.back();
        const Vec2 cur = dedup[idx];
        const Vec2 next = dedup[idx + 1];
        if (keep_keys.count(pt_key(cur)) == 0) {
            Vec2 u1, u2;
            if (unit_vec(cur - prev, u1) && unit_vec(next - cur, u2) &&
                dot(u1, u2) >= 1.0 - 1e-6 && std::abs(cross(u1, u2)) <= 1e-4) {
                continue;
            }
        }
        out.push_back(cur);
    }
    out.push_back(dedup.back());
    pts = std::move(out);
}

// Merge degree-2 same-layer same-width wire-to-wire junctions on a net (excluding vias and protected points).
void merge_safe_degree2_wires(NetRoute& nr, int net_idx, const GuardEvaluator& guard) {
    if (nr.wires.size() < 2) return;
    std::set<PtKey> via_keys;
    for (const auto& v : nr.vias) via_keys.insert(pt_key(v.pos));

    for (;;) {
        std::map<std::pair<int, PtKey>, int> ep_count;
        std::map<std::pair<int, PtKey>, int> int_count;
        for (const auto& w : nr.wires) {
            if (w.pts.size() < 2) continue;
            ++ep_count[{w.layer, pt_key(w.pts.front())}];
            ++ep_count[{w.layer, pt_key(w.pts.back())}];
            for (std::size_t k = 1; k + 1 < w.pts.size(); ++k) ++int_count[{w.layer, pt_key(w.pts[k])}];
        }
        bool merged = false;
        for (std::size_t i = 0; i < nr.wires.size() && !merged; ++i) {
            RoutedWire& wi = nr.wires[i];
            if (wi.pts.size() < 2) continue;
            const PtKey ki0 = pt_key(wi.pts.front());
            const PtKey ki1 = pt_key(wi.pts.back());
            if (ki0 == ki1) continue;
            for (std::size_t j = i + 1; j < nr.wires.size() && !merged; ++j) {
                RoutedWire& wj = nr.wires[j];
                if (wj.pts.size() < 2 || wj.layer != wi.layer || std::abs(wj.width - wi.width) > 1e-9) continue;
                const PtKey kj0 = pt_key(wj.pts.front());
                const PtKey kj1 = pt_key(wj.pts.back());
                if (kj0 == kj1) continue;
                if ((ki0 == kj0 && ki1 == kj1) || (ki0 == kj1 && ki1 == kj0)) continue;
                PtKey shared{};
                Vec2 shared_pt{};
                bool found = false;
                if (ki1 == kj0 || ki1 == kj1) {
                    shared = ki1;
                    shared_pt = wi.pts.back();
                    found = true;
                } else if (ki0 == kj0 || ki0 == kj1) {
                    shared = ki0;
                    shared_pt = wi.pts.front();
                    found = true;
                }
                if (!found) continue;
                if (via_keys.count(shared) != 0) continue;
                if (ep_count[{wi.layer, shared}] != 2 || int_count[{wi.layer, shared}] != 0) continue;
                if (guard.check_point(net_idx, wi.layer, shared_pt) != GuardBlock::None) continue;
                if (pt_key(wi.pts.front()) == shared) std::reverse(wi.pts.begin(), wi.pts.end());
                if (pt_key(wj.pts.back()) == shared) std::reverse(wj.pts.begin(), wj.pts.end());
                wi.pts.insert(wi.pts.end(), wj.pts.begin() + 1, wj.pts.end());
                wj.pts.clear();
                merged = true;
            }
        }
        if (!merged) break;
        nr.wires.erase(std::remove_if(nr.wires.begin(), nr.wires.end(),
                                      [](const RoutedWire& w) { return w.pts.size() < 2; }),
                       nr.wires.end());
    }
}

bool intersect_lines(Vec2 p1, Vec2 p2, Vec2 p3, Vec2 p4, Vec2& out) {
    const Vec2 d1 = p2 - p1;
    const Vec2 d2 = p4 - p3;
    const double denom = cross(d1, d2);
    if (std::abs(denom) <= 1e-9) return false;
    const double t = cross(p3 - p1, d2) / denom;
    if (!std::isfinite(t)) return false;
    out = p1 + d1 * t;
    return std::isfinite(out.x) && std::isfinite(out.y);
}

int count_net_violations(const std::vector<Violation>& viols, int net_idx) {
    int count = 0;
    for (const auto& v : viols) {
        if (v.net_a == net_idx || v.net_b == net_idx) ++count;
    }
    return count;
}

// Compute anchors on a wire: endpoints, vias, branches to other wires, pads, kept fixed copper, protected points.
std::set<PtKey> build_wire_anchor_keys(const Board& board,
                                       const RouteResult& result,
                                       int net_idx,
                                       std::size_t wire_idx,
                                       const GuardEvaluator& guard) {
    std::set<PtKey> anchors;
    const NetRoute& nr = result.nets[static_cast<std::size_t>(net_idx)];
    const RoutedWire& w = nr.wires[wire_idx];
    if (w.pts.empty()) return anchors;
    anchors.insert(pt_key(w.pts.front()));
    anchors.insert(pt_key(w.pts.back()));
    for (const auto& v : nr.vias) anchors.insert(pt_key(v.pos));
    for (std::size_t oi = 0; oi < nr.wires.size(); ++oi) {
        if (oi == wire_idx || nr.wires[oi].layer != w.layer || nr.wires[oi].pts.empty()) continue;
        anchors.insert(pt_key(nr.wires[oi].pts.front()));
        anchors.insert(pt_key(nr.wires[oi].pts.back()));
        for (const Vec2& vp : nr.wires[oi].pts) anchors.insert(pt_key(vp));
    }
    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    for (std::size_t idx = 1; idx + 1 < w.pts.size(); ++idx) {
        const Vec2 p = w.pts[idx];
        if (guard.check_point(net_idx, w.layer, p) != GuardBlock::None) {
            anchors.insert(pt_key(p));
            continue;
        }
        for (int pi : net.pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            for (const auto& cs : pad.copper) {
                if (cs.layer != -1 && cs.layer != w.layer) continue;
                if (dist_point_shape(p, cs.shape) <= w.width * 0.5 + kZeroGap) {
                    anchors.insert(pt_key(p));
                    break;
                }
            }
        }
    }
    return anchors;
}

// Shared transactional commit helper for a single net edit.
struct TransactionCtx {
    const Board& board;
    const RouterOptions& raw_opt;
    const RouteTidyOptions& tidy_opt;
    const GuardEvaluator& guard;
    LocalClearanceOracle& oracle;
    TidyPassSummary& summary;
    int baseline_total_viols = 0;
    double upu = 0.0;
};

template <typename MetricImprovedFn>
bool try_commit_net_edit(TransactionCtx& ctx,
                         RouteResult& result,
                         int net_idx,
                         NetRoute candidate_net,
                         const NetConnectivitySig& before_conn,
                         const NetTidyMetrics& before_m,
                         int before_net_viols,
                         MetricImprovedFn&& metric_improved) {
    ++ctx.summary.candidates_tried;
    if (ctx.tidy_opt.quantize_ses && ctx.upu > 0.0) {
        std::set<PtKey> via_keys;
        for (auto& v : candidate_net.vias) {
            v.pos = quantize_pt(v.pos, ctx.upu);
            via_keys.insert(pt_key(v.pos));
        }
        std::map<std::pair<int, PtKey>, int> ep_count;
        for (auto& w : candidate_net.wires) {
            for (Vec2& p : w.pts) p = quantize_pt(p, ctx.upu);
            if (w.pts.size() >= 2) {
                ++ep_count[{w.layer, pt_key(w.pts.front())}];
                ++ep_count[{w.layer, pt_key(w.pts.back())}];
            }
        }
        for (auto& w : candidate_net.wires) {
            std::set<PtKey> keep = via_keys;
            for (const auto& [kpair, cnt] : ep_count) {
                if (kpair.first == w.layer && cnt > 1) keep.insert(kpair.second);
            }
            normalize_wire_pts(w.pts, keep, ctx.upu);
        }
        candidate_net.wires.erase(
            std::remove_if(candidate_net.wires.begin(), candidate_net.wires.end(),
                           [](const RoutedWire& w) { return w.pts.size() < 2; }),
            candidate_net.wires.end());
    }

    const NetTidyMetrics after_m = measure_net_metrics(ctx.board, candidate_net, net_idx);
    if (!metric_improved(before_m, after_m)) {
        ++ctx.summary.edits_rolled_back_metric;
        return false;
    }

    // Tier-1 fast exact spatial clearance check.
    if (!ctx.oracle.net_wires_clear(net_idx, candidate_net)) {
        ++ctx.summary.edits_rolled_back_clearance;
        return false;
    }

    // Snapshot and swap candidate net into result for connectivity + full verify_routes check.
    NetRoute saved = std::move(result.nets[static_cast<std::size_t>(net_idx)]);
    result.nets[static_cast<std::size_t>(net_idx)] = std::move(candidate_net);

    // Exact physical pad-component and plane-contact parity check.
    const NetConnectivitySig after_conn = compute_net_connectivity(ctx.board, result, net_idx);
    if (!connectivity_sig_preserved(before_conn, after_conn)) {
        result.nets[static_cast<std::size_t>(net_idx)] = std::move(saved);
        ++ctx.summary.edits_rolled_back_connectivity;
        return false;
    }

    // Tier-2 exact continuous clearance check via verify_routes() at SES quantization.
    if (ctx.tidy_opt.verify_each_edit) {
        const auto viols = verify_routes(ctx.board, result, ctx.raw_opt);
        const int after_total = static_cast<int>(viols.size());
        const int after_net = count_net_violations(viols, net_idx);
        if (after_total > ctx.baseline_total_viols || after_net > before_net_viols) {
            result.nets[static_cast<std::size_t>(net_idx)] = std::move(saved);
            ++ctx.summary.edits_rolled_back_clearance;
            return false;
        }
        ctx.baseline_total_viols = after_total;
    }

    ctx.oracle.update_net(net_idx, result.nets[static_cast<std::size_t>(net_idx)]);
    ++ctx.summary.edits_committed;
    return true;
}

// ============================================================================
// Pass 1: Jog removal
// ============================================================================
bool jog_metric_improved(const NetTidyMetrics& before, const NetTidyMetrics& after) {
    if (after.jogs > before.jogs) return false;
    if (after.acute_corners > before.acute_corners) return false;
    if (after.bends > before.bends) return false;
    if (after.segments > before.segments) return false;
    if (after.jogs < before.jogs) return true;
    if (after.acute_corners < before.acute_corners) return true;
    if (after.right_angles < before.right_angles && after.length_um <= before.length_um + 1.0) return true;
    if (after.bends < before.bends && after.length_um <= before.length_um + 1.0) return true;
    if (after.segments < before.segments && after.length_um <= before.length_um + 1.0) return true;
    return after.length_um < before.length_um - 1.0;
}

void run_jog_removal_step(TransactionCtx& ctx, RouteResult& result) {
    const double oct_tol = std::max(1e-4, ctx.upu > 0.0 ? 2.0 / ctx.upu : 1e-4);
    const int max_rounds = std::max(1, ctx.tidy_opt.max_rounds_per_pass);

    for (std::size_t ni = 0; ni < result.nets.size() && ni < ctx.board.nets.size(); ++ni) {
        const int net_idx = static_cast<int>(ni);
        if (result.nets[ni].wires.empty()) continue;

        const GuardBlock net_blk = ctx.guard.check_net(net_idx);
        if (net_blk != GuardBlock::None) {
            const NetTidyMetrics nm = measure_net_metrics(ctx.board, result.nets[ni], net_idx);
            if (nm.jogs > 0 || nm.bends > 0) record_guard_block(ctx.summary.guard, net_blk);
            continue;
        }

        const auto init_viols = ctx.tidy_opt.verify_each_edit
                                    ? verify_routes(ctx.board, result, ctx.raw_opt)
                                    : std::vector<Violation>{};
        const int before_net_viols = count_net_violations(init_viols, net_idx);

        for (int round = 0; round < max_rounds; ++round) {
            bool round_changed = false;
            NetRoute merged_view = result.nets[ni];
            merge_safe_degree2_wires(merged_view, net_idx, ctx.guard);
            const NetConnectivitySig before_conn = compute_net_connectivity(ctx.board, result, net_idx);

            for (std::size_t wi = 0; wi < merged_view.wires.size(); ++wi) {
                const RoutedWire& w = merged_view.wires[wi];
                const std::size_t m = w.pts.size();
                if (m < 3) continue;

                RouteResult view_res = result;
                view_res.nets[ni] = merged_view;
                const std::set<PtKey> anchors = build_wire_anchor_keys(ctx.board, view_res, net_idx, wi, ctx.guard);
                const NetTidyMetrics before_m = measure_net_metrics(ctx.board, result.nets[ni], net_idx);

                auto try_replace_subpath = [&](std::size_t from, std::size_t to,
                                               const std::vector<Vec2>& mid_pts) -> bool {
                    const GuardBlock seg_blk = ctx.guard.check_wire_range(net_idx, w.layer, w.pts, from, to);
                    if (seg_blk != GuardBlock::None) {
                        record_guard_block(ctx.summary.guard, seg_blk);
                        return false;
                    }
                    NetRoute cand = merged_view;
                    std::vector<Vec2> npts;
                    npts.reserve(m - (to - from) + mid_pts.size());
                    for (std::size_t idx = 0; idx <= from; ++idx) npts.push_back(w.pts[idx]);
                    for (const Vec2& mp : mid_pts) npts.push_back(mp);
                    for (std::size_t idx = to; idx < m; ++idx) npts.push_back(w.pts[idx]);
                    cand.wires[wi].pts = std::move(npts);
                    return try_commit_net_edit(ctx, result, net_idx, std::move(cand), before_conn, before_m,
                                               before_net_viols, jog_metric_improved);
                };

                bool wire_changed = false;
                for (std::size_t idx = 0; idx + 2 < m && !wire_changed; ++idx) {
                    // 1) 4-point jog / S-step / U-detour starting at idx: P[idx]..P[idx+3].
                    if (idx + 3 < m) {
                        const Vec2 p0 = w.pts[idx];
                        const Vec2 p1 = w.pts[idx + 1];
                        const Vec2 p2 = w.pts[idx + 2];
                        const Vec2 p3 = w.pts[idx + 3];
                        const bool p1_free = anchors.count(pt_key(p1)) == 0;
                        const bool p2_free = anchors.count(pt_key(p2)) == 0;
                        const double step_len = norm(p2 - p1);
                        Vec2 u01, u12, u23;
                        const bool ok_dirs = unit_vec(p1 - p0, u01) && unit_vec(p2 - p1, u12) && unit_vec(p3 - p2, u23);
                        const bool is_jog_step = ok_dirs && step_len <= 2.0 * w.width + kZeroGap &&
                                                 dot(u01, u23) >= kCos5 && std::abs(dot(u01, u12)) < kCos5;
                        const bool is_short_or_u = ok_dirs && (step_len <= 4.0 * w.width + kZeroGap ||
                                                               dot(u01, u23) <= -kCos5 ||
                                                               corner_is_acute(p0, p1, p2) ||
                                                               corner_is_acute(p1, p2, p3) ||
                                                               corner_is_right(p0, p1, p2) ||
                                                               corner_is_right(p1, p2, p3));
                        if (p1_free && p2_free && (is_jog_step || is_short_or_u)) {
                            // (a) Direct octilinear bridge p0 -> p3.
                            if (octilinear_seg(p0, p3, oct_tol) && try_replace_subpath(idx, idx + 3, {})) {
                                wire_changed = true;
                                break;
                            }
                            // (b) 2-segment 45-degree dogleg p0 -> M -> p3 (both orientations).
                            const double dx = p3.x - p0.x;
                            const double dy = p3.y - p0.y;
                            const double diag_s = std::min(std::abs(dx), std::abs(dy));
                            const Vec2 diag{std::copysign(diag_s, dx), std::copysign(diag_s, dy)};
                            if (try_replace_subpath(idx, idx + 3, {p0 + diag})) {
                                wire_changed = true;
                                break;
                            }
                            if (try_replace_subpath(idx, idx + 3, {p3 - diag})) {
                                wire_changed = true;
                                break;
                            }
                            // (c) Backward line-slide: intersect line(P[idx-1], P[idx]) with line(P[idx+2], P[idx+3]).
                            if (idx > 0 && anchors.count(pt_key(p0)) == 0) {
                                Vec2 hit;
                                if (intersect_lines(w.pts[idx - 1], p0, p2, p3, hit) &&
                                    octilinear_seg(w.pts[idx - 1], hit, oct_tol) &&
                                    octilinear_seg(hit, p3, oct_tol) &&
                                    norm(hit - p0) <= 6.0 * w.width + norm(p1 - p0) + norm(p2 - p1)) {
                                    if (try_replace_subpath(idx - 1, idx + 3, {hit})) {
                                        wire_changed = true;
                                        break;
                                    }
                                }
                            }
                            // (d) Forward line-slide: intersect line(P[idx], P[idx+1]) with line(P[idx+3], P[idx+4]).
                            if (idx + 4 < m && anchors.count(pt_key(p3)) == 0) {
                                Vec2 hit;
                                if (intersect_lines(p0, p1, p3, w.pts[idx + 4], hit) &&
                                    octilinear_seg(p0, hit, oct_tol) &&
                                    octilinear_seg(hit, w.pts[idx + 4], oct_tol) &&
                                    norm(hit - p3) <= 6.0 * w.width + norm(p3 - p2) + norm(p2 - p1)) {
                                    if (try_replace_subpath(idx, idx + 4, {hit})) {
                                        wire_changed = true;
                                        break;
                                    }
                                }
                            }
                            // (e) Extended window collapse around the jog (multi-step staircase/U-bump).
                            const std::size_t a_min = idx >= 2 ? idx - 2 : 0;
                            const std::size_t b_max = std::min(m - 1, idx + 5);
                            for (std::size_t a = idx; a >= a_min && !wire_changed; --a) {
                                if (a < idx && anchors.count(pt_key(w.pts[a + 1])) != 0) break;
                                for (std::size_t b = idx + 3; b <= b_max && !wire_changed; ++b) {
                                    if (a == idx && b == idx + 3) continue;
                                    if (b > idx + 3 && anchors.count(pt_key(w.pts[b - 1])) != 0) break;
                                    const Vec2 pa = w.pts[a];
                                    const Vec2 pb = w.pts[b];
                                    if (octilinear_seg(pa, pb, oct_tol) && try_replace_subpath(a, b, {})) {
                                        wire_changed = true;
                                        break;
                                    }
                                    const double edx = pb.x - pa.x;
                                    const double edy = pb.y - pa.y;
                                    const double es = std::min(std::abs(edx), std::abs(edy));
                                    const Vec2 ed{std::copysign(es, edx), std::copysign(es, edy)};
                                    if (try_replace_subpath(a, b, {pa + ed}) || try_replace_subpath(a, b, {pb - ed})) {
                                        wire_changed = true;
                                        break;
                                    }
                                }
                                if (a == 0) break;
                            }
                            if (wire_changed) break;

                            // (f) Pad-end straight projection: eliminate a jog right at a pad endpoint.
                            if (idx + 3 == m - 1 && ctx.guard.check_point(net_idx, w.layer, p3) == GuardBlock::None) {
                                const Net& net = ctx.board.nets[static_cast<std::size_t>(net_idx)];
                                for (int pi : net.pads) {
                                    const Pad& pad = ctx.board.pads[static_cast<std::size_t>(pi)];
                                    bool hits_pad = false;
                                    for (const auto& cs : pad.copper) {
                                        if (cs.layer != -1 && cs.layer != w.layer) continue;
                                        if (dist_point_shape(p3, cs.shape) <= w.width * 0.5 + kZeroGap) {
                                            hits_pad = true;
                                            break;
                                        }
                                    }
                                    if (!hits_pad) continue;
                                    const double proj_t = dot(pad.pos - p0, u01);
                                    if (proj_t <= kZeroGap) continue;
                                    const Vec2 proj_pt = p0 + u01 * proj_t;
                                    bool proj_inside = false;
                                    for (const auto& cs : pad.copper) {
                                        if (cs.layer != -1 && cs.layer != w.layer) continue;
                                        if (point_in_shape(proj_pt, cs.shape)) {
                                            proj_inside = true;
                                            break;
                                        }
                                    }
                                    if (!proj_inside) continue;
                                    const GuardBlock seg_blk =
                                        ctx.guard.check_wire_range(net_idx, w.layer, w.pts, idx, idx + 3);
                                    if (seg_blk != GuardBlock::None) {
                                        record_guard_block(ctx.summary.guard, seg_blk);
                                        continue;
                                    }
                                    NetRoute cand = merged_view;
                                    std::vector<Vec2> npts(w.pts.begin(),
                                                           w.pts.begin() + static_cast<std::ptrdiff_t>(idx + 1));
                                    npts.push_back(proj_pt);
                                    cand.wires[wi].pts = std::move(npts);
                                    if (try_commit_net_edit(ctx, result, net_idx, std::move(cand), before_conn,
                                                            before_m, before_net_viols, jog_metric_improved)) {
                                        wire_changed = true;
                                        break;
                                    }
                                }
                            }
                            if (wire_changed) break;
                        }
                    }

                    // 2) 3-point acute or right-angle corner shortcut P[idx] -> P[idx+1] -> P[idx+2].
                    const Vec2 q0 = w.pts[idx];
                    const Vec2 q1 = w.pts[idx + 1];
                    const Vec2 q2 = w.pts[idx + 2];
                    if (anchors.count(pt_key(q1)) == 0 &&
                        (corner_is_acute(q0, q1, q2) || corner_is_right(q0, q1, q2))) {
                        if (octilinear_seg(q0, q2, oct_tol) && try_replace_subpath(idx, idx + 2, {})) {
                            wire_changed = true;
                            break;
                        }
                        const double dx = q2.x - q0.x;
                        const double dy = q2.y - q0.y;
                        const double ds = std::min(std::abs(dx), std::abs(dy));
                        if (ds > kZeroGap && std::abs(std::abs(dx) - std::abs(dy)) > kZeroGap) {
                            const Vec2 diag{std::copysign(ds, dx), std::copysign(ds, dy)};
                            if (try_replace_subpath(idx, idx + 2, {q0 + diag}) ||
                                try_replace_subpath(idx, idx + 2, {q2 - diag})) {
                                wire_changed = true;
                                break;
                            }
                        }
                    }
                }
                if (wire_changed) {
                    round_changed = true;
                    break;
                }
            }
            if (!round_changed) break;
        }
    }
}

// ============================================================================
// Pass 2: Needless via-pair removal
// ============================================================================
bool via_pair_metric_improved(const NetTidyMetrics& before, const NetTidyMetrics& after) {
    return after.vias < before.vias;
}

void run_via_pair_removal_step(TransactionCtx& ctx, RouteResult& result) {
    const double oct_tol = std::max(1e-4, ctx.upu > 0.0 ? 2.0 / ctx.upu : 1e-4);
    const int max_rounds = std::max(1, ctx.tidy_opt.max_rounds_per_pass);

    for (std::size_t ni = 0; ni < result.nets.size() && ni < ctx.board.nets.size(); ++ni) {
        const int net_idx = static_cast<int>(ni);
        if (result.nets[ni].vias.size() < 2) continue;

        const GuardBlock net_blk = ctx.guard.check_net(net_idx);
        if (net_blk != GuardBlock::None) {
            record_guard_block(ctx.summary.guard, net_blk);
            continue;
        }

        const auto init_viols = ctx.tidy_opt.verify_each_edit
                                    ? verify_routes(ctx.board, result, ctx.raw_opt)
                                    : std::vector<Violation>{};
        const int before_net_viols = count_net_violations(init_viols, net_idx);

        for (int round = 0; round < max_rounds; ++round) {
            bool round_changed = false;
            const NetRoute& nr = result.nets[ni];
            if (nr.vias.size() < 2) break;

            // Map each via to the layers of wires touching it.
            std::vector<std::set<int>> via_layers(nr.vias.size());
            std::vector<std::vector<std::size_t>> wire_vias(nr.wires.size());
            for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
                const RoutedWire& w = nr.wires[wi];
                if (w.pts.size() < 2) continue;
                for (std::size_t vi = 0; vi < nr.vias.size(); ++vi) {
                    const Vec2 vp = nr.vias[vi].pos;
                    bool touches = false;
                    for (std::size_t pk = 0; pk + 1 < w.pts.size(); ++pk) {
                        if (dist_point_segment(vp, w.pts[pk], w.pts[pk + 1]) <= w.width * 0.5 + 1.0) {
                            touches = true;
                            break;
                        }
                    }
                    if (touches) {
                        via_layers[vi].insert(w.layer);
                        wire_vias[wi].push_back(vi);
                    }
                }
            }

            // Build connected components of wires per layer to find out-and-back bridges.
            std::vector<bool> wire_visited(nr.wires.size(), false);
            const NetConnectivitySig before_conn = compute_net_connectivity(ctx.board, result, net_idx);
            const NetTidyMetrics before_m = measure_net_metrics(ctx.board, nr, net_idx);

            for (std::size_t start_w = 0; start_w < nr.wires.size() && !round_changed; ++start_w) {
                if (wire_visited[start_w] || nr.wires[start_w].pts.size() < 2) continue;
                const int hop_layer = nr.wires[start_w].layer;
                std::vector<std::size_t> comp_wires;
                std::vector<std::size_t> stack{start_w};
                wire_visited[start_w] = true;
                while (!stack.empty()) {
                    const std::size_t cur = stack.back();
                    stack.pop_back();
                    comp_wires.push_back(cur);
                    const RoutedWire& cw = nr.wires[cur];
                    for (std::size_t ow = 0; ow < nr.wires.size(); ++ow) {
                        if (wire_visited[ow] || nr.wires[ow].layer != hop_layer || nr.wires[ow].pts.size() < 2) continue;
                        const RoutedWire& nw = nr.wires[ow];
                        bool adjacent = false;
                        for (std::size_t a = 0; a + 1 < cw.pts.size() && !adjacent; ++a) {
                            const Shape sa = Shape::capsule(cw.pts[a], cw.pts[a + 1], cw.width * 0.5);
                            for (std::size_t b = 0; b + 1 < nw.pts.size() && !adjacent; ++b) {
                                const Shape sb = Shape::capsule(nw.pts[b], nw.pts[b + 1], nw.width * 0.5);
                                if (shapes_connect(sa, sb)) adjacent = true;
                            }
                        }
                        if (adjacent) {
                            wire_visited[ow] = true;
                            stack.push_back(ow);
                        }
                    }
                }

                // Collect unique vias touching this same-layer component.
                std::set<std::size_t> comp_vias;
                for (std::size_t cw : comp_wires) {
                    for (std::size_t vi : wire_vias[cw]) comp_vias.insert(vi);
                }
                if (comp_vias.size() != 2) continue;
                const std::size_t v1 = *comp_vias.begin();
                const std::size_t v2 = *std::next(comp_vias.begin());

                // Both vias must connect ONLY hop_layer and the SAME original layer `orig_layer`.
                if (via_layers[v1].size() != 2 || via_layers[v2].size() != 2) continue;
                if (via_layers[v1] != via_layers[v2]) continue;
                int orig_layer = -1;
                for (int lyr : via_layers[v1]) {
                    if (lyr != hop_layer) orig_layer = lyr;
                }
                if (orig_layer < 0 || !ctx.oracle.is_layer_allowed(net_idx, orig_layer)) continue;

                // Protected-intent guard on both vias and all segments of the hop bridge.
                GuardBlock blk = ctx.guard.check_point(net_idx, -1, nr.vias[v1].pos);
                if (blk == GuardBlock::None) blk = ctx.guard.check_point(net_idx, -1, nr.vias[v2].pos);
                for (std::size_t cw : comp_wires) {
                    if (blk != GuardBlock::None) break;
                    const RoutedWire& w = nr.wires[cw];
                    blk = ctx.guard.check_wire_range(net_idx, w.layer, w.pts, 0, w.pts.size() - 1);
                }
                if (blk != GuardBlock::None) {
                    record_guard_block(ctx.summary.guard, blk);
                    continue;
                }

                const std::set<std::size_t> comp_set(comp_wires.begin(), comp_wires.end());
                double base_width = nr.wires[comp_wires.front()].width;
                for (std::size_t cw : comp_wires) base_width = std::max(base_width, nr.wires[cw].width);
                const double bridge_w = ctx.oracle.required_layer_width(net_idx, orig_layer, base_width);

                auto build_base_without_pair = [&]() -> NetRoute {
                    NetRoute cand;
                    cand.connections = nr.connections;
                    cand.connections_routed = nr.connections_routed;
                    cand.connections_existing = nr.connections_existing;
                    cand.issues = nr.issues;
                    cand.explain = nr.explain;
                    for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
                        if (comp_set.count(wi) == 0) cand.wires.push_back(nr.wires[wi]);
                    }
                    for (std::size_t vi = 0; vi < nr.vias.size(); ++vi) {
                        if (vi != v1 && vi != v2) cand.vias.push_back(nr.vias[vi]);
                    }
                    return cand;
                };

                const Vec2 p1 = nr.vias[v1].pos;
                const Vec2 p2 = nr.vias[v2].pos;
                auto try_bridge_candidate = [&](const std::vector<RoutedWire>& replacement_wires) -> bool {
                    NetRoute cand = build_base_without_pair();
                    for (const auto& rw : replacement_wires) cand.wires.push_back(rw);
                    merge_safe_degree2_wires(cand, net_idx, ctx.guard);
                    return try_commit_net_edit(ctx, result, net_idx, std::move(cand), before_conn, before_m,
                                               before_net_viols, via_pair_metric_improved);
                };

                // Candidate 1: direct octilinear bridge on orig_layer.
                if (octilinear_seg(p1, p2, oct_tol) &&
                    try_bridge_candidate({RoutedWire{orig_layer, bridge_w, {p1, p2}}})) {
                    round_changed = true;
                    break;
                }
                // Candidate 2 & 3: 45-degree dogleg bridges on orig_layer.
                const double dx = p2.x - p1.x;
                const double dy = p2.y - p1.y;
                const double ds = std::min(std::abs(dx), std::abs(dy));
                const Vec2 diag{std::copysign(ds, dx), std::copysign(ds, dy)};
                if (norm(p2 - p1) > kZeroGap &&
                    (try_bridge_candidate({RoutedWire{orig_layer, bridge_w, {p1, p1 + diag, p2}}}) ||
                     try_bridge_candidate({RoutedWire{orig_layer, bridge_w, {p1, p2 - diag, p2}}}))) {
                    round_changed = true;
                    break;
                }
                // Candidate 4: move the exact hop polyline onto orig_layer.
                std::vector<RoutedWire> shifted;
                shifted.reserve(comp_wires.size());
                for (std::size_t cw : comp_wires) {
                    RoutedWire rw = nr.wires[cw];
                    rw.layer = orig_layer;
                    rw.width = std::max(rw.width, bridge_w);
                    shifted.push_back(std::move(rw));
                }
                if (try_bridge_candidate(shifted)) {
                    round_changed = true;
                    break;
                }
            }
            if (!round_changed) break;
        }
    }
}

// ============================================================================
// Pass 3: Straight pad entry
// ============================================================================
bool pad_entry_metric_improved(const NetTidyMetrics& before, const NetTidyMetrics& after) {
    if (after.vias > before.vias) return false;
    if (after.acute_corners > before.acute_corners) return false;
    if (after.jogs > before.jogs) return false;
    if (after.pad_entry.acute_entries > before.pad_entry.acute_entries) return false;
    if (after.pad_entry.non_straight_entries > before.pad_entry.non_straight_entries) return false;
    if (after.pad_entry.acute_entries < before.pad_entry.acute_entries) return true;
    if (after.pad_entry.non_straight_entries < before.pad_entry.non_straight_entries) return true;
    return after.pad_entry.off_center_entries < before.pad_entry.off_center_entries;
}

void run_straight_pad_entry_step(TransactionCtx& ctx, RouteResult& result) {
    const double oct_tol = std::max(1e-4, ctx.upu > 0.0 ? 2.0 / ctx.upu : 1e-4);
    const int max_rounds = std::max(1, ctx.tidy_opt.max_rounds_per_pass);

    for (std::size_t ni = 0; ni < result.nets.size() && ni < ctx.board.nets.size(); ++ni) {
        const int net_idx = static_cast<int>(ni);
        if (result.nets[ni].wires.empty()) continue;

        const GuardBlock net_blk = ctx.guard.check_net(net_idx);
        if (net_blk != GuardBlock::None) {
            const NetTidyMetrics nm = measure_net_metrics(ctx.board, result.nets[ni], net_idx);
            if (nm.pad_entry.non_straight_entries > 0 || nm.pad_entry.acute_entries > 0 ||
                nm.pad_entry.off_center_entries > 0) {
                record_guard_block(ctx.summary.guard, net_blk);
            }
            continue;
        }

        const auto init_viols = ctx.tidy_opt.verify_each_edit
                                    ? verify_routes(ctx.board, result, ctx.raw_opt)
                                    : std::vector<Violation>{};
        const int before_net_viols = count_net_violations(init_viols, net_idx);

        for (int round = 0; round < max_rounds; ++round) {
            bool round_changed = false;
            const NetRoute& nr = result.nets[ni];
            std::set<PtKey> via_keys;
            for (const auto& v : nr.vias) via_keys.insert(pt_key(v.pos));
            std::map<std::pair<int, PtKey>, int> ep_degree;
            for (const auto& w : nr.wires) {
                if (w.pts.size() < 2) continue;
                ++ep_degree[{w.layer, pt_key(w.pts.front())}];
                ++ep_degree[{w.layer, pt_key(w.pts.back())}];
            }
            const NetConnectivitySig before_conn = compute_net_connectivity(ctx.board, result, net_idx);
            const NetTidyMetrics before_m = measure_net_metrics(ctx.board, nr, net_idx);

            for (std::size_t wi = 0; wi < nr.wires.size() && !round_changed; ++wi) {
                const RoutedWire& w = nr.wires[wi];
                if (w.pts.size() < 2) continue;
                const std::set<PtKey> anchors = build_wire_anchor_keys(ctx.board, result, net_idx, wi, ctx.guard);

                for (bool at_back : {false, true}) {
                    if (round_changed) break;
                    const PadEntryVerdict ev = classify_wire_end_at_pad(ctx.board, net_idx, w, at_back, via_keys, ep_degree);
                    if (!ev.at_pad || ev.is_straight) continue;

                    // Orient locally so the pad endpoint is always at `pts.back()`.
                    std::vector<Vec2> pts = w.pts;
                    if (!at_back) std::reverse(pts.begin(), pts.end());
                    const std::size_t last = pts.size() - 1;

                    // Protected-intent guard on the pad junction and final stub.
                    const std::size_t check_from = last >= 2 ? last - 2 : 0;
                    const GuardBlock gblk = ctx.guard.check_wire_range(net_idx, w.layer, pts, check_from, last);
                    if (gblk != GuardBlock::None) {
                        record_guard_block(ctx.summary.guard, gblk);
                        continue;
                    }

                    const Pad& pad = ctx.board.pads[static_cast<std::size_t>(ev.pad_idx)];
                    const PadAxisInfo pinfo = analyze_pad_on_layer(pad, w.layer);
                    if (!pinfo.valid) continue;
                    const Vec2 center = ctx.tidy_opt.quantize_ses ? quantize_pt(pinfo.center, ctx.upu) : pinfo.center;

                    auto try_tail = [&](std::size_t anchor_idx, const std::vector<Vec2>& tail_after_anchor) -> bool {
                        std::vector<Vec2> npts(pts.begin(),
                                               pts.begin() + static_cast<std::ptrdiff_t>(anchor_idx + 1));
                        for (const Vec2& tp : tail_after_anchor) npts.push_back(tp);
                        if (!at_back) std::reverse(npts.begin(), npts.end());
                        NetRoute cand = nr;
                        cand.wires[wi].pts = std::move(npts);
                        return try_commit_net_edit(ctx, result, net_idx, std::move(cand), before_conn, before_m,
                                                   before_net_viols, pad_entry_metric_improved);
                    };

                    // Prefer rewriting last 2 segments (if pts[last-1] is free) to clear acute hooks,
                    // then fall back to rewriting the final segment from pts[last-1].
                    std::vector<std::size_t> anchor_indices;
                    if (last >= 2 && anchors.count(pt_key(pts[last - 1])) == 0) anchor_indices.push_back(last - 2);
                    anchor_indices.push_back(last - 1);

                    for (std::size_t anc : anchor_indices) {
                        if (round_changed) break;
                        const Vec2 a_pt = pts[anc];

                        if (pinfo.is_round) {
                            if (octilinear_seg(a_pt, center, oct_tol) && try_tail(anc, {center})) {
                                round_changed = true;
                                break;
                            }
                            const double dx = center.x - a_pt.x;
                            const double dy = center.y - a_pt.y;
                            const double ds = std::min(std::abs(dx), std::abs(dy));
                            const Vec2 diag{std::copysign(ds, dx), std::copysign(ds, dy)};
                            if (try_tail(anc, {a_pt + diag, center}) || try_tail(anc, {center - diag, center})) {
                                round_changed = true;
                                break;
                            }
                            continue;
                        }

                        // Rectangular / oblong pad: align final approach along a principal axis to center.
                        for (const Vec2& raw_ax : pinfo.axes) {
                            if (round_changed) break;
                            const Vec2 delta = center - a_pt;
                            const Vec2 u = dot(delta, raw_ax) >= 0.0 ? raw_ax : (raw_ax * -1.0);
                            const Vec2 n{-u.y, u.x};
                            const double p = dot(delta, u);
                            const double q = dot(delta, n);

                            // (a) Anchor already sits on the principal axis.
                            if (std::abs(q) <= std::max(1.0, oct_tol) && p > kZeroGap) {
                                if (try_tail(anc, {center})) {
                                    round_changed = true;
                                    break;
                                }
                            }
                            auto mid_outside_pad = [&](Vec2 pt) -> bool {
                                for (const Shape* sh : pinfo.shapes) {
                                    if (point_in_shape(pt, *sh)) return false;
                                }
                                return true;
                            };
                            // (b) 45-degree approach to the axis followed by an axial stub into center (135-deg corner).
                            if (p > std::abs(q) + kZeroGap) {
                                const Vec2 mid = center - u * (p - std::abs(q));
                                if (mid_outside_pad(mid) && try_tail(anc, {mid, center})) {
                                    round_changed = true;
                                    break;
                                }
                            }
                            // (c) Orthogonal approach to the axis followed by an axial stub into center (90-deg corner).
                            if (p > kZeroGap && std::abs(q) > kZeroGap) {
                                const Vec2 mid = center - u * p;
                                if (mid_outside_pad(mid) && try_tail(anc, {mid, center})) {
                                    round_changed = true;
                                    break;
                                }
                            }
                            // (d) Slide along the preceding segment onto the pad axis when approaching from the side.
                            if (anc >= 1 && anchors.count(pt_key(a_pt)) == 0) {
                                const GuardBlock slide = ctx.guard.check_wire_range(net_idx, w.layer, pts, anc - 1, last);
                                if (slide != GuardBlock::None) {
                                    record_guard_block(ctx.summary.guard, slide);
                                    continue;
                                }
                                const Vec2 prev = pts[anc - 1];
                                Vec2 hit;
                                if (intersect_lines(prev, a_pt, center, center + u, hit) &&
                                    dot(hit - prev, a_pt - prev) > 0.0 &&
                                    norm(hit - a_pt) <= 6.0 * w.width && mid_outside_pad(hit) &&
                                    octilinear_seg(prev, hit, oct_tol) &&
                                    octilinear_seg(hit, center, oct_tol) &&
                                    norm(hit - center) > kZeroGap) {
                                    if (try_tail(anc - 1, {hit, center})) {
                                        round_changed = true;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (!round_changed) break;
        }
    }
}

double pass_objective_score(TidyPassId id, const TidyMetricSnapshot& m) {
    switch (id) {
        case TidyPassId::JogRemoval:
            return 1e6 * m.jogs + 1e4 * m.acute_corners + 1e3 * m.right_angles + 1e2 * m.bends +
                   10.0 * m.segments + 1e-3 * m.length_um;
        case TidyPassId::ViaPairRemoval:
            return 1e7 * m.vias + 1e3 * m.bends + 10.0 * m.segments + 1e-3 * m.length_um;
        case TidyPassId::StraightPadEntry:
            return 1e6 * m.pad_entry.acute_entries + 1e5 * m.pad_entry.non_straight_entries +
                   1e4 * m.pad_entry.off_center_entries + 1e3 * m.acute_corners + 1e2 * m.jogs +
                   10.0 * m.bends + 1e-3 * m.length_um;
    }
    return 0.0;
}

int count_lost_connectivity_nets(const Board& board,
                                 const std::vector<NetConnectivitySig>& baseline_sigs,
                                 const RouteResult& candidate) {
    int lost = 0;
    const std::size_t n = std::min({board.nets.size(), baseline_sigs.size(), candidate.nets.size()});
    for (std::size_t ni = 0; ni < n; ++ni) {
        const NetConnectivitySig after_sig = compute_net_connectivity(board, candidate, static_cast<int>(ni));
        if (!connectivity_sig_preserved(baseline_sigs[ni], after_sig)) ++lost;
    }
    return lost;
}

}  // namespace

const char* tidy_pass_label(TidyPassId id) {
    switch (id) {
        case TidyPassId::JogRemoval:
            return "jog_removal";
        case TidyPassId::ViaPairRemoval:
            return "via_pair_removal";
        case TidyPassId::StraightPadEntry:
            return "straight_pad_entry";
    }
    return "unknown";
}

ProtectedIntent collect_protected_intent(const Board& board,
                                         const RouteResult& result,
                                         const RouterOptions& router_opt,
                                         const ProtectedIntent& user_intent,
                                         const KiCadPcb* pcb) {
    ProtectedIntent out = user_intent;
    out.locked_net_names.insert(router_opt.protected_nets.begin(), router_opt.protected_nets.end());

    // 1. Auto-protect policy Kelvin and soft keep-away nets.
    if (out.auto_protect_policy_nets) {
        const detail::PolicyContext pol = detail::PolicyContext::build(board, detail::with_margin(router_opt));
        if (pol.active) {
            for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
                const int nidx = static_cast<int>(ni);
                if (pol.is_kelvin_net(nidx) || pol.net_has_soft_keep_away(nidx)) {
                    out.locked_nets.insert(nidx);
                }
            }
        }
    }

    // 2. Auto-protect DRU differential-pair nets and geometrically coupled pair segments.
    if (out.auto_detect_diff_pairs) {
        if (router_opt.dru_engine) {
            for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
                if (router_opt.dru_engine->is_diff_pair_net(static_cast<int>(ni))) {
                    out.diff_pair_nets.insert(static_cast<int>(ni));
                }
            }
        }
        std::map<std::string, std::size_t> name_to_idx;
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) name_to_idx.emplace(board.nets[ni].name, ni);

        auto protect_coupled_pair = [&](std::size_t ia, std::size_t ib) {
            if (ia >= result.nets.size() || ib >= result.nets.size()) return;
            for (const auto& wa : result.nets[ia].wires) {
                for (std::size_t ka = 1; ka < wa.pts.size(); ++ka) {
                    const Vec2 a0 = wa.pts[ka - 1];
                    const Vec2 a1 = wa.pts[ka];
                    Vec2 ua;
                    const double la = norm(a1 - a0);
                    if (la <= kZeroGap || !unit_vec(a1 - a0, ua)) continue;
                    bool coupled = false;
                    for (const auto& wb : result.nets[ib].wires) {
                        if (wb.layer != wa.layer) continue;
                        for (std::size_t kb = 1; kb < wb.pts.size() && !coupled; ++kb) {
                            const Vec2 b0 = wb.pts[kb - 1];
                            const Vec2 b1 = wb.pts[kb];
                            Vec2 ub;
                            if (!unit_vec(b1 - b0, ub)) continue;
                            if (std::abs(cross(ua, ub)) > 1e-4) continue;
                            const double gap = std::abs(cross(ua, b0 - a0));
                            if (gap > 2.0 * (wa.width + wb.width) + kZeroGap) continue;
                            const double x0 = dot(ua, b0 - a0);
                            const double x1 = dot(ua, b1 - a0);
                            const double lo = std::max(0.0, std::min(x0, x1));
                            const double hi = std::min(la, std::max(x0, x1));
                            if (hi - lo > kZeroGap) coupled = true;
                        }
                        if (coupled) break;
                    }
                    if (coupled) {
                        out.coupled_pair_segments.push_back(
                            {static_cast<int>(ia), wa.layer, a0, a1, std::max(1.0, wa.width * 0.25)});
                    }
                }
            }
        };

        for (const auto& [nm, ia] : name_to_idx) {
            std::string mate;
            if (nm.ends_with("_P")) {
                mate = nm.substr(0, nm.size() - 1) + "N";
            } else if (nm.ends_with('+')) {
                mate = nm.substr(0, nm.size() - 1) + "-";
            }
            if (mate.empty()) continue;
            const auto it = name_to_idx.find(mate);
            if (it == name_to_idx.end()) continue;
            protect_coupled_pair(ia, it->second);
            protect_coupled_pair(it->second, ia);
        }
    }

    // 3. Auto-protect pre-existing kept fixed copper contacts.
    if (out.auto_protect_existing_copper) {
        auto add_fixed_wire = [&](const FixedWire& fw) {
            for (std::size_t idx = 0; idx + 1 < fw.pts.size(); ++idx) {
                out.locked_segments.push_back(
                    {fw.net, fw.layer, fw.pts[idx], fw.pts[idx + 1], std::max(1.0, fw.width * 0.5)});
            }
            for (const Vec2& pt : fw.pts) {
                out.locked_junctions.push_back(
                    {fw.net, fw.layer, pt, std::max(1.0, fw.width * 0.5), false, true});
            }
        };
        for (std::size_t fi = 0; fi < board.fixed_wires.size(); ++fi) {
            if (fi >= result.fixed_wire_removed.size() || !result.fixed_wire_removed[fi]) {
                add_fixed_wire(board.fixed_wires[fi]);
            }
        }
        for (const auto& part : result.fixed_wire_kept_parts) add_fixed_wire(part.second);
        for (std::size_t fi = 0; fi < board.fixed_vias.size(); ++fi) {
            if (fi < result.fixed_via_removed.size() && result.fixed_via_removed[fi]) continue;
            const FixedVia& fv = board.fixed_vias[fi];
            const double rad = (fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < board.vias.size())
                                   ? board.vias[static_cast<std::size_t>(fv.padstack)].diameter * 0.5
                                   : 10.0;
            out.locked_junctions.push_back({fv.net, -1, fv.pos, std::max(1.0, rad), false, true});
        }
    }

    // 4. Optional native KiCad PCB extraction: tuned meander spans, locked copper, teardrop junctions.
    if (pcb != nullptr) {
        auto to_dsn_pos = [](Vec2 kicad_um) -> Vec2 { return {kicad_um.x, -kicad_um.y}; };
        for (const auto& group : read_protected_nets_from_pcb(*pcb)) {
            out.tuned_net_names.insert(group.nets.begin(), group.nets.end());
        }
        const auto tuned_spans = read_tuned_spans_from_pcb(*pcb);
        std::set<std::string> tuned_uuids;
        for (const auto& ts : tuned_spans) {
            if (!ts.tuned_net.empty()) out.tuned_net_names.insert(ts.tuned_net);
            for (const auto& uid : ts.locked_segment_uuids) tuned_uuids.insert(uid);
        }
        for (const auto& seg : pcb->segments) {
            const int nidx = board.net_index(seg.net_name);
            const int lyr = board.layer_index(seg.layer);
            if (nidx < 0 || lyr < 0) continue;
            const Vec2 a = to_dsn_pos(seg.start_um);
            const Vec2 b = to_dsn_pos(seg.end_um);
            if (!seg.uuid.empty() && tuned_uuids.count(seg.uuid) != 0) {
                out.tuned_segments.push_back({nidx, lyr, a, b, std::max(1.0, seg.width_um * 0.5)});
            } else if (seg.locked) {
                out.locked_segments.push_back({nidx, lyr, a, b, std::max(1.0, seg.width_um * 0.5)});
            }
        }
        for (const auto& via : pcb->vias) {
            const int nidx = board.net_index(via.net_name);
            const bool single = via.span_layers.size() == 1;
            const int lyr = single ? board.layer_index(via.span_layers.front()) : -1;
            if (nidx < 0 || (single && lyr < 0)) continue;
            const Vec2 pos = to_dsn_pos(via.position_um);
            const double rad = std::max(10.0, via.size_um * 0.5);
            if (via.locked) {
                out.locked_junctions.push_back({nidx, lyr, pos, rad, false, true});
            }
            if (via.byte_end > via.byte_start && via.byte_end <= pcb->raw_text.size()) {
                const std::string_view slice(pcb->raw_text.data() + via.byte_start, via.byte_end - via.byte_start);
                if (slice.find("(teardrops") != std::string_view::npos) {
                    out.teardrop_junctions.push_back({nidx, lyr, pos, rad + 10.0, true, false});
                }
            }
        }
        for (const auto& fp : pcb->footprints) {
            for (const auto& pad : fp.pads) {
                const int nidx = board.net_index(pad.net_name);
                const bool single = pad.copper_layers.size() == 1;
                const int lyr = single ? board.layer_index(pad.copper_layers.front()) : -1;
                if (nidx < 0 || (single && lyr < 0)) continue;
                const Vec2 pos = to_dsn_pos(pad.position_um);
                const double rad = std::max(10.0, 0.5 * std::max(pad.size_um.x, pad.size_um.y));
                if (pad.locked) {
                    out.locked_junctions.push_back({nidx, lyr, pos, rad, false, true});
                }
                if (pad.byte_end > pad.byte_start && pad.byte_end <= pcb->raw_text.size()) {
                    const std::string_view slice(pcb->raw_text.data() + pad.byte_start,
                                                 pad.byte_end - pad.byte_start);
                    if (slice.find("(teardrops") != std::string_view::npos) {
                        out.teardrop_junctions.push_back({nidx, lyr, pos, rad + 10.0, true, false});
                    }
                }
            }
        }
        for (const auto& zone : pcb->zones) {
            if (zone.byte_end <= zone.byte_start || zone.byte_end > pcb->raw_text.size()) continue;
            const std::string_view slice(pcb->raw_text.data() + zone.byte_start, zone.byte_end - zone.byte_start);
            if (slice.find("(teardrop") == std::string_view::npos) continue;
            if (zone.outline_um.empty()) continue;
            Box zbb;
            for (const Vec2& zp : zone.outline_um) zbb.add(to_dsn_pos(zp));
            const Vec2 center{(zbb.x0 + zbb.x1) * 0.5, (zbb.y0 + zbb.y1) * 0.5};
            const double rad = 0.5 * norm(Vec2{zbb.x1 - zbb.x0, zbb.y1 - zbb.y0}) + 10.0;
            const int nidx = board.net_index(zone.net_name);
            const bool single = zone.layers.size() == 1;
            const int lyr = single ? board.layer_index(zone.layers.front()) : -1;
            if (nidx < 0 || (single && lyr < 0)) continue;
            out.teardrop_junctions.push_back({nidx, lyr, center, rad, true, false});
        }
    }

    return out;
}

bool route_tidy_connectivity_preserved(const Board& board,
                                       const RouteResult& before,
                                       const RouteResult& after,
                                       int net_index) {
    const NetConnectivitySig bsig = compute_net_connectivity(board, before, net_index);
    const NetConnectivitySig asig = compute_net_connectivity(board, after, net_index);
    return connectivity_sig_preserved(bsig, asig);
}

TidyMetricSnapshot measure_tidy_metrics(const Board& board, const RouteResult& result) {
    TidyMetricSnapshot snap;
    const detail::RouteQuality rq = detail::route_quality(board, result);
    snap.jogs = rq.board.jogs;
    snap.bends = rq.board.bends;
    snap.right_angles = rq.board.right;
    snap.acute_corners = rq.board.acute;
    snap.segments = rq.board.segments;
    snap.length_um = rq.board.length;
    const std::size_t n = std::min(board.nets.size(), result.nets.size());
    for (std::size_t ni = 0; ni < n; ++ni) {
        snap.vias += static_cast<int>(result.nets[ni].vias.size());
        const PadEntryMetrics pm = measure_net_pad_entries(board, result.nets[ni], static_cast<int>(ni));
        snap.pad_entry.total_entries += pm.total_entries;
        snap.pad_entry.straight_entries += pm.straight_entries;
        snap.pad_entry.non_straight_entries += pm.non_straight_entries;
        snap.pad_entry.acute_entries += pm.acute_entries;
        snap.pad_entry.off_center_entries += pm.off_center_entries;
    }
    return snap;
}

RouteTidyReport run_route_tidy(const Board& board,
                               RouteResult& result,
                               const RouterOptions& router_opt,
                               const RouteTidyOptions& tidy_opt,
                               const KiCadPcb* pcb) {
    RouteTidyReport report;
    report.before = measure_tidy_metrics(board, result);

    const ProtectedIntent intent = collect_protected_intent(board, result, router_opt, tidy_opt.intent, pcb);
    const GuardEvaluator guard(board, intent);
    const double upu = tidy_opt.quantize_ses ? board.units_per_um() : 0.0;

    std::vector<NetConnectivitySig> baseline_sigs;
    const std::size_t num_nets = std::min(board.nets.size(), result.nets.size());
    baseline_sigs.reserve(num_nets);
    for (std::size_t ni = 0; ni < num_nets; ++ni) {
        baseline_sigs.push_back(compute_net_connectivity(board, result, static_cast<int>(ni)));
    }

    GatePolicy policy;
    policy.allow_equal_objective = false;
    policy.objective_epsilon = kMetricEps;
    ImprovementGate gate(policy);

    const std::pair<TidyPassId, bool> schedule[3] = {
        {TidyPassId::JogRemoval, tidy_opt.run_jog_removal},
        {TidyPassId::ViaPairRemoval, tidy_opt.run_via_pair_removal},
        {TidyPassId::StraightPadEntry, tidy_opt.run_straight_pad_entry},
    };

    for (const auto& [pass_id, enabled] : schedule) {
        TidyPassSummary summary;
        summary.id = pass_id;
        summary.name = tidy_pass_label(pass_id);
        summary.enabled = enabled;
        summary.before = measure_tidy_metrics(board, result);

        if (enabled && (!tidy_opt.should_stop || !tidy_opt.should_stop())) {
            auto grade_fn = [&](const RouteResult& state) -> BoardGrade {
                BoardGrade gr;
                gr.drc_violations = static_cast<int>(verify_routes(board, state, router_opt).size());
                gr.unrouted_connections = count_lost_connectivity_nets(board, baseline_sigs, state);
                gr.objective_score = pass_objective_score(pass_id, measure_tidy_metrics(board, state));
                return gr;
            };

            auto step_fn = [&](RouteResult& state) {
                LocalClearanceOracle oracle(board, state, router_opt);
                const int init_viols = static_cast<int>(verify_routes(board, state, router_opt).size());
                TransactionCtx ctx{board, router_opt, tidy_opt, guard, oracle, summary, init_viols, upu};
                switch (pass_id) {
                    case TidyPassId::JogRemoval:
                        run_jog_removal_step(ctx, state);
                        break;
                    case TidyPassId::ViaPairRemoval:
                        run_via_pair_removal_step(ctx, state);
                        break;
                    case TidyPassId::StraightPadEntry:
                        run_straight_pad_entry_step(ctx, state);
                        break;
                }
            };

            summary.gate = gate.run_step(summary.name, result, step_fn, grade_fn);
        }

        summary.after = measure_tidy_metrics(board, result);
        report.total_guard.refused_tuned += summary.guard.refused_tuned;
        report.total_guard.refused_diff_pair += summary.guard.refused_diff_pair;
        report.total_guard.refused_locked_or_kept += summary.guard.refused_locked_or_kept;
        report.total_guard.refused_teardrop += summary.guard.refused_teardrop;
        if (summary.gate.accepted) {
            report.total_edits_committed += summary.edits_committed;
        }
        report.total_edits_rolled_back += summary.edits_rolled_back_clearance +
                                          summary.edits_rolled_back_connectivity +
                                          summary.edits_rolled_back_metric;
        report.passes.push_back(std::move(summary));
    }

    report.after = measure_tidy_metrics(board, result);
    return report;
}

std::string route_tidy_report_json(const RouteTidyReport& report) {
    auto snap_json = [](const TidyMetricSnapshot& s) -> std::string {
        std::ostringstream o;
        o << std::fixed << std::setprecision(3);
        o << "{\"jogs\": " << s.jogs
          << ", \"bends\": " << s.bends
          << ", \"right_angles\": " << s.right_angles
          << ", \"acute_corners\": " << s.acute_corners
          << ", \"segments\": " << s.segments
          << ", \"vias\": " << s.vias
          << ", \"length_um\": " << s.length_um
          << ", \"pad_entry\": {\"total\": " << s.pad_entry.total_entries
          << ", \"straight\": " << s.pad_entry.straight_entries
          << ", \"non_straight\": " << s.pad_entry.non_straight_entries
          << ", \"acute\": " << s.pad_entry.acute_entries
          << ", \"off_center\": " << s.pad_entry.off_center_entries << "}}";
        return o.str();
    };
    auto guard_json = [](const ProtectedGuardCounts& g) -> std::string {
        std::ostringstream o;
        o << "{\"tuned\": " << g.refused_tuned
          << ", \"diff_pair\": " << g.refused_diff_pair
          << ", \"locked_or_kept\": " << g.refused_locked_or_kept
          << ", \"teardrop\": " << g.refused_teardrop
          << ", \"total\": " << g.total() << "}";
        return o.str();
    };

    std::ostringstream o;
    o << "{\"before\": " << snap_json(report.before)
      << ", \"after\": " << snap_json(report.after)
      << ", \"edits_committed\": " << report.total_edits_committed
      << ", \"edits_rolled_back\": " << report.total_edits_rolled_back
      << ", \"protected_refusals\": " << guard_json(report.total_guard)
      << ", \"passes\": [";
    for (std::size_t idx = 0; idx < report.passes.size(); ++idx) {
        if (idx > 0) o << ", ";
        const auto& ps = report.passes[idx];
        o << "{\"name\": \"" << json_escape(ps.name) << "\""
          << ", \"enabled\": " << (ps.enabled ? "true" : "false")
          << ", \"candidates_tried\": " << ps.candidates_tried
          << ", \"edits_committed\": " << ps.edits_committed
          << ", \"rolled_back_clearance\": " << ps.edits_rolled_back_clearance
          << ", \"rolled_back_connectivity\": " << ps.edits_rolled_back_connectivity
          << ", \"rolled_back_metric\": " << ps.edits_rolled_back_metric
          << ", \"protected_refusals\": " << guard_json(ps.guard)
          << ", \"gate_accepted\": " << (ps.gate.accepted ? "true" : "false")
          << ", \"gate_rolled_back\": " << (ps.gate.rolled_back ? "true" : "false")
          << ", \"before\": " << snap_json(ps.before)
          << ", \"after\": " << snap_json(ps.after) << "}";
    }
    o << "]}";
    return o.str();
}

}  // namespace kr
