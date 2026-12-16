// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rnd_tree.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "obstacles.hpp"

namespace kr {

const char* rnd_cut_axis_name(RndCutAxis axis) {
    switch (axis) {
        case RndCutAxis::Vertical: return "vertical";
        case RndCutAxis::Horizontal: return "horizontal";
        case RndCutAxis::None: return "none";
    }
    return "none";
}

namespace {

constexpr double kSeamEps = 1e-6;
constexpr double kClearanceGuardUm = 1e-3;  // 1 nm safety guard matching verify.cpp's kTol

double snap_to_dsn(double v, double upu) {
    if (upu > 0.0 && std::isfinite(upu)) return std::round(v * upu) / upu;
    return v;
}

bool via_spans_layer(const ViaPadstack& vp, int layer) {
    const int lo = std::min(vp.top, vp.bot);
    const int hi = std::max(vp.top, vp.bot);
    return layer >= lo && layer <= hi;
}

// Compute reachable signal layers for a 2-terminal connection and whether its net can switch
// layers between hops using `Net::via`.
void compute_conn_layer_constraints(const Board& board, int net_idx, int pad_a_idx, int pad_b_idx,
                                    std::vector<int>& out_allowed_layers, bool& out_can_switch) {
    out_allowed_layers.clear();
    out_can_switch = false;
    const int nl = static_cast<int>(board.layers.size());
    if (nl <= 0 || net_idx < 0 || net_idx >= static_cast<int>(board.nets.size())) return;

    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    const Pad& pad_a = board.pads[static_cast<std::size_t>(pad_a_idx)];
    const Pad& pad_b = board.pads[static_cast<std::size_t>(pad_b_idx)];

    const bool has_via = net.via >= 0 && net.via < static_cast<int>(board.vias.size());
    const int v_lo = has_via ? std::min(board.vias[static_cast<std::size_t>(net.via)].top,
                                        board.vias[static_cast<std::size_t>(net.via)].bot)
                             : 1;
    const int v_hi = has_via ? std::max(board.vias[static_cast<std::size_t>(net.via)].top,
                                        board.vias[static_cast<std::size_t>(net.via)].bot)
                             : 0;

    auto pad_touches_layer = [&](const Pad& pad, int l) {
        if (pad.copper.empty()) return true;
        return pad.on_layer(l);
    };
    auto build_reachable = [&](const Pad& pad, bool& out_hits_via) {
        std::vector<uint8_t> reach(static_cast<std::size_t>(nl), 0u);
        out_hits_via = false;
        for (int l = 0; l < nl; ++l) {
            if (!pad_touches_layer(pad, l)) continue;
            reach[static_cast<std::size_t>(l)] = 1u;
            if (has_via && l >= v_lo && l <= v_hi) out_hits_via = true;
        }
        if (out_hits_via) {
            const int lo = std::clamp(v_lo, 0, nl - 1);
            const int hi = std::clamp(v_hi, 0, nl - 1);
            for (int l = lo; l <= hi; ++l) reach[static_cast<std::size_t>(l)] = 1u;
        }
        return reach;
    };

    bool a_via = false, b_via = false;
    const auto ra = build_reachable(pad_a, a_via);
    const auto rb = build_reachable(pad_b, b_via);
    out_can_switch = has_via && a_via && b_via && (v_hi > v_lo);

    for (int l = 0; l < nl; ++l) {
        if (board.layers[static_cast<std::size_t>(l)].power) continue;
        if (ra[static_cast<std::size_t>(l)] && rb[static_cast<std::size_t>(l)]) out_allowed_layers.push_back(l);
    }
}

double effective_net_width(const Board& board, int net_idx) {
    double w = board.default_width;
    if (net_idx >= 0 && net_idx < static_cast<int>(board.nets.size()) && board.nets[static_cast<std::size_t>(net_idx)].width > 0.0)
        w = board.nets[static_cast<std::size_t>(net_idx)].width;
    return w > 0.0 ? w : 250.0;
}

struct CanonicalPad {
    int pad_idx = -1;
    Vec2 pos;
    std::string ref;
    std::string pin;
};

bool canonical_pad_less(const CanonicalPad& a, const CanonicalPad& b) {
    if (a.pos.x != b.pos.x) return a.pos.x < b.pos.x;
    if (a.pos.y != b.pos.y) return a.pos.y < b.pos.y;
    if (a.ref != b.ref) return a.ref < b.ref;
    if (a.pin != b.pin) return a.pin < b.pin;
    return a.pad_idx < b.pad_idx;
}

bool vec2_less(Vec2 a, Vec2 b) {
    if (a.x != b.x) return a.x < b.x;
    return a.y < b.y;
}

std::vector<CanonicalPad> collect_onboard_net_pads(const Board& board, int net_idx) {
    std::vector<CanonicalPad> out;
    if (net_idx < 0 || net_idx >= static_cast<int>(board.nets.size())) return out;
    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    std::set<int> seen;
    for (int pi : net.pads) {
        if (pi < 0 || pi >= static_cast<int>(board.pads.size())) continue;
        if (!seen.insert(pi).second) continue;
        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
        if (board.pad_place(pad) != PadPlace::OnBoard) continue;
        out.push_back({pi, pad.pos, pad.ref, pad.pin});
    }
    std::sort(out.begin(), out.end(), canonical_pad_less);
    return out;
}

int choose_auto_depth(int routable_nets, int requested_depth) {
    if (requested_depth > 0) return std::clamp(requested_depth, 1, 4);
    if (routable_nets >= 4500) return 4;  // 16 leaves (e.g. video-16x: 5936 nets)
    if (routable_nets >= 2000) return 3;  // 8 leaves (e.g. video-8x: 2968 nets)
    return 2;                             // 4 leaves (e.g. video-4x: 1484 nets)
}

std::vector<int> signal_layers_for_axis(const Board& board, RndCutAxis axis) {
    std::vector<int> preferred, fallback;
    const int nl = static_cast<int>(board.layers.size());
    for (int l = 0; l < nl; ++l) {
        if (board.layers[static_cast<std::size_t>(l)].power) continue;
        // Even layers prefer horizontal tracks (cross vertical cuts);
        // odd layers prefer vertical tracks (cross horizontal cuts).
        const bool is_even = (l % 2) == 0;
        const bool prefer = (axis == RndCutAxis::Vertical) ? is_even : !is_even;
        if (prefer)
            preferred.push_back(l);
        else
            fallback.push_back(l);
    }
    preferred.insert(preferred.end(), fallback.begin(), fallback.end());
    return preferred;
}

std::string json_escape(const std::string& s) {
    std::ostringstream o;
    o << '"';
    for (char c : s) {
        switch (c) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default: o << c; break;
        }
    }
    o << '"';
    return o.str();
}

// Compute deterministic Prim MST edges over canonically sorted pads.
// Returns pairs of indices into `pads` oriented canonically (smaller index first).
// Polls `stop` during construction and sets `*cancelled = true` if stopped early.
std::vector<std::pair<int, int>> build_canonical_mst(const std::vector<CanonicalPad>& pads,
                                                     const std::function<bool()>& stop = {},
                                                     bool* cancelled = nullptr) {
    const int n = static_cast<int>(pads.size());
    std::vector<std::pair<int, int>> edges;
    if (n < 2) return edges;
    edges.reserve(static_cast<std::size_t>(n - 1));
    std::vector<uint8_t> in_tree(static_cast<std::size_t>(n), 0u);
    std::vector<double> best_d(static_cast<std::size_t>(n), std::numeric_limits<double>::infinity());
    std::vector<int> best_u(static_cast<std::size_t>(n), -1);
    in_tree[0] = 1u;
    for (int v = 1; v < n; ++v) {
        best_d[static_cast<std::size_t>(v)] = norm(pads[static_cast<std::size_t>(v)].pos - pads[0].pos);
        best_u[static_cast<std::size_t>(v)] = 0;
    }
    for (int step = 1; step < n; ++step) {
        if (stop && stop()) {
            if (cancelled) *cancelled = true;
            return {};
        }
        int pick_v = -1;
        double pick_d = std::numeric_limits<double>::infinity();
        int pick_u = -1;
        for (int v = 0; v < n; ++v) {
            if (in_tree[static_cast<std::size_t>(v)]) continue;
            const double d = best_d[static_cast<std::size_t>(v)];
            const int u = best_u[static_cast<std::size_t>(v)];
            if (pick_v < 0 || d < pick_d || (d == pick_d && (u < pick_u || (u == pick_u && v < pick_v)))) {
                pick_v = v;
                pick_d = d;
                pick_u = u;
            }
        }
        in_tree[static_cast<std::size_t>(pick_v)] = 1u;
        const int a = std::min(pick_u, pick_v);
        const int b = std::max(pick_u, pick_v);
        edges.push_back({a, b});
        for (int v = 0; v < n; ++v) {
            if (in_tree[static_cast<std::size_t>(v)]) continue;
            const double d = norm(pads[static_cast<std::size_t>(v)].pos - pads[static_cast<std::size_t>(pick_v)].pos);
            if (d < best_d[static_cast<std::size_t>(v)] ||
                (d == best_d[static_cast<std::size_t>(v)] && pick_v < best_u[static_cast<std::size_t>(v)])) {
                best_d[static_cast<std::size_t>(v)] = d;
                best_u[static_cast<std::size_t>(v)] = pick_v;
            }
        }
    }
    std::sort(edges.begin(), edges.end());
    return edges;
}

// Compute a clean cut coordinate for `axis` inside node `bbox` using `pts`.
// Returns false if no valid split exists along `axis`.
bool compute_cut_coord(const std::vector<Vec2>& pts, const Box& bbox, RndCutAxis axis, RndCutStrategy strategy,
                       double min_extent, double upu, double& out_cut) {
    const double lo = (axis == RndCutAxis::Vertical) ? bbox.x0 : bbox.y0;
    const double hi = (axis == RndCutAxis::Vertical) ? bbox.x1 : bbox.y1;
    if (!(hi - lo >= min_extent)) return false;

    if (strategy == RndCutStrategy::Midpoint || pts.size() < 2) {
        const double c = snap_to_dsn(0.5 * (lo + hi), upu);
        if (!(c > lo + kSeamEps && c < hi - kSeamEps)) return false;
        out_cut = c;
        return true;
    }

    std::vector<double> coords;
    coords.reserve(pts.size());
    for (Vec2 p : pts) coords.push_back(axis == RndCutAxis::Vertical ? p.x : p.y);
    std::sort(coords.begin(), coords.end());

    const std::size_t n = coords.size();
    const std::size_t mid = n / 2;
    // Prefer a DSN-representable cut strictly between two adjacent pad coordinates closest to `mid`.
    // If no strictly interior representable gap exists (e.g. coarse resolution where adjacent pads
    // are 1 DSN unit apart), accept a representable cut at the upper coordinate so `< cut` still
    // separates the pads without emitting an unrepresentable half-unit coordinate.
    std::size_t best_strict_dist = n;
    double best_strict_cut = 0.0;
    bool have_strict = false;
    std::size_t best_edge_dist = n;
    double best_edge_cut = 0.0;
    bool have_edge = false;

    for (std::size_t i = 1; i < n; ++i) {
        if (coords[i] - coords[i - 1] <= kSeamEps) continue;
        const std::size_t d = (i >= mid) ? (i - mid) : (mid - i);
        const double raw_mid = 0.5 * (coords[i - 1] + coords[i]);
        double snapped = snap_to_dsn(raw_mid, upu);
        if (snapped > coords[i - 1] + kSeamEps && snapped < coords[i] - kSeamEps &&
            snapped > lo + kSeamEps && snapped < hi - kSeamEps) {
            if (d < best_strict_dist) {
                best_strict_dist = d;
                best_strict_cut = snapped;
                have_strict = true;
            }
            continue;
        }
        if (upu > 0.0 && std::isfinite(upu) && snapped <= coords[i - 1] + kSeamEps) {
            snapped = (std::round(coords[i - 1] * upu) + 1.0) / upu;
        }
        if (snapped > coords[i - 1] + kSeamEps && snapped <= coords[i] + kSeamEps &&
            snapped > lo + kSeamEps && snapped < hi - kSeamEps) {
            if (d < best_edge_dist) {
                best_edge_dist = d;
                best_edge_cut = snapped;
                have_edge = true;
            }
        }
    }
    if (have_strict) {
        out_cut = best_strict_cut;
        return true;
    }
    if (have_edge) {
        out_cut = best_edge_cut;
        return true;
    }
    return false;
}

// Descend from subtree root `start_node` to the leaf adjacent to `cur_leaf` at point `q`.
// On perpendicular cut ties (`q` right on a T-junction/corner), bias toward `cur_leaf`'s interior
// midpoint so the returned leaf shares a full 1D seam edge with `cur_leaf`.
int descend_adjacent_leaf(const RndRegionTree& tree, int start_node, Vec2 q, const RndTreeNode& cur_leaf_node) {
    const Vec2 ref_mid{0.5 * (cur_leaf_node.bbox.x0 + cur_leaf_node.bbox.x1),
                       0.5 * (cur_leaf_node.bbox.y0 + cur_leaf_node.bbox.y1)};
    int u = start_node;
    while (u >= 0 && !tree.nodes[static_cast<std::size_t>(u)].is_leaf()) {
        const RndTreeNode& node = tree.nodes[static_cast<std::size_t>(u)];
        const double coord = (node.cut_axis == RndCutAxis::Vertical) ? q.x : q.y;
        const double ref_c = (node.cut_axis == RndCutAxis::Vertical) ? ref_mid.x : ref_mid.y;
        if (std::abs(coord - node.cut_coord) <= 1e-6) {
            u = (ref_c < node.cut_coord) ? node.left : node.right;
        } else {
            u = (coord < node.cut_coord) ? node.left : node.right;
        }
    }
    return u >= 0 ? tree.nodes[static_cast<std::size_t>(u)].leaf_id : -1;
}

struct SeamCrossing {
    int conn_idx = -1;
    int hop_index = 0;
    int net = -1;
    std::string net_name;
    int seam_node = -1;
    RndCutAxis cut_axis = RndCutAxis::None;
    int left_leaf = -1;
    int right_leaf = -1;
    double seg_lo = 0.0;
    double seg_hi = 0.0;
    double ideal_coord = 0.0;
    double low_side_perp = 0.0;
    double high_side_perp = 0.0;
    double width = 0.0;
    double clearance = 0.0;
    double stub_um = 0.0;
    std::vector<int> allowed_layers;
    int portal_id = -1;  // filled during allocation, -1 if unallocated
};

// Trace straight segment `p0 -> p1` through the BSP leaves, emitting one SeamCrossing per cut.
bool trace_bsp_crossings(const RndRegionTree& tree, const Box& board_usable, Vec2 p0, Vec2 p1, int leaf_a, int leaf_b,
                         std::vector<SeamCrossing>& out_hops) {
    out_hops.clear();
    if (leaf_a == leaf_b || leaf_a < 0 || leaf_b < 0) return true;

    std::vector<uint8_t> visited(static_cast<std::size_t>(tree.leaf_count), 0u);
    int cur_leaf = leaf_a;
    visited[static_cast<std::size_t>(cur_leaf)] = 1u;
    double t_cur = 0.0;
    const Vec2 d = p1 - p0;
    const int max_steps = tree.leaf_count + 2;

    for (int step = 0; step < max_steps && cur_leaf != leaf_b; ++step) {
        const RndTreeNode& ln = tree.nodes[static_cast<std::size_t>(tree.leaf_node_ids[static_cast<std::size_t>(cur_leaf)])];
        int best_face_node = -1;
        double best_t = 2.0;
        bool cross_to_right = true;

        auto consider_face = [&](int face_node, double bound, double origin, double dir, bool to_right) {
            if (face_node < 0) return;
            if (to_right && !(dir > 0.0)) return;
            if (!to_right && !(dir < 0.0)) return;
            const double t = (bound - origin) / dir;
            if (t < t_cur - 1e-9 || t > 1.0 + 1e-9) return;
            const double tc = std::clamp(t, t_cur, 1.0);
            if (best_face_node < 0 || tc < best_t - 1e-12 ||
                (std::abs(tc - best_t) <= 1e-12 && face_node < best_face_node)) {
                best_face_node = face_node;
                best_t = tc;
                cross_to_right = to_right;
            }
        };

        consider_face(ln.face_node_x0, ln.dom_x0, p0.x, d.x, false);
        consider_face(ln.face_node_x1, ln.dom_x1, p0.x, d.x, true);
        consider_face(ln.face_node_y0, ln.dom_y0, p0.y, d.y, false);
        consider_face(ln.face_node_y1, ln.dom_y1, p0.y, d.y, true);

        if (best_face_node < 0) return false;

        const RndTreeNode& seam = tree.nodes[static_cast<std::size_t>(best_face_node)];
        Vec2 q = p0 + d * best_t;
        if (seam.cut_axis == RndCutAxis::Vertical)
            q.x = seam.cut_coord;
        else
            q.y = seam.cut_coord;

        const int opp_child = cross_to_right ? seam.right : seam.left;
        const int next_leaf = descend_adjacent_leaf(tree, opp_child, q, ln);
        if (next_leaf < 0 || next_leaf == cur_leaf || visited[static_cast<std::size_t>(next_leaf)]) return false;
        visited[static_cast<std::size_t>(next_leaf)] = 1u;

        const RndTreeNode& nn = tree.nodes[static_cast<std::size_t>(tree.leaf_node_ids[static_cast<std::size_t>(next_leaf)])];
        const int left_leaf = cross_to_right ? cur_leaf : next_leaf;
        const int right_leaf = cross_to_right ? next_leaf : cur_leaf;

        double seg_lo = 0.0, seg_hi = 0.0, ideal = 0.0, low_perp = 0.0, high_perp = 0.0;
        if (seam.cut_axis == RndCutAxis::Vertical) {
            seg_lo = std::max({ln.dom_y0, nn.dom_y0, board_usable.y0});
            seg_hi = std::min({ln.dom_y1, nn.dom_y1, board_usable.y1});
            if (seg_hi < seg_lo) return false;
            ideal = std::clamp(q.y, seg_lo, seg_hi);
            low_perp = cross_to_right ? p0.y : p1.y;
            high_perp = cross_to_right ? p1.y : p0.y;
        } else {
            seg_lo = std::max({ln.dom_x0, nn.dom_x0, board_usable.x0});
            seg_hi = std::min({ln.dom_x1, nn.dom_x1, board_usable.x1});
            if (seg_hi < seg_lo) return false;
            ideal = std::clamp(q.x, seg_lo, seg_hi);
            low_perp = cross_to_right ? p0.x : p1.x;
            high_perp = cross_to_right ? p1.x : p0.x;
        }

        SeamCrossing hop;
        hop.hop_index = step;
        hop.seam_node = best_face_node;
        hop.cut_axis = seam.cut_axis;
        hop.left_leaf = left_leaf;
        hop.right_leaf = right_leaf;
        hop.seg_lo = seg_lo;
        hop.seg_hi = seg_hi;
        hop.ideal_coord = ideal;
        hop.low_side_perp = low_perp;
        hop.high_side_perp = high_perp;
        out_hops.push_back(std::move(hop));

        cur_leaf = next_leaf;
        t_cur = best_t;
    }

    return cur_leaf == leaf_b;
}

Shape make_portal_capsule(Vec2 pos, RndCutAxis axis, double width, double stub_um) {
    const double half = stub_um > 0.0 ? stub_um : 0.5 * width;
    if (axis == RndCutAxis::Vertical)
        return Shape::capsule({pos.x - half, pos.y}, {pos.x + half, pos.y}, 0.5 * width);
    return Shape::capsule({pos.x, pos.y - half}, {pos.x, pos.y + half}, 0.5 * width);
}

double portal_pair_spacing(double w_a, double clr_a, double w_b, double clr_b) {
    return 0.5 * w_a + 0.5 * w_b + std::max(clr_a, clr_b) + kClearanceGuardUm;
}

bool fragment_reaches_portal(const Board& board, const RndFragmentRoute& route, const RndPortal& portal) {
    const Shape pt = Shape::circle(portal.pos, 0.0);
    for (const auto& w : route.wires) {
        if (w.layer != portal.layer) continue;
        const double r = 0.5 * w.width;
        if (w.pts.size() == 1) {
            if (dist_shape_shape(pt, Shape::circle(w.pts[0], r)) <= kZeroGap) return true;
        }
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            if (dist_shape_shape(pt, Shape::capsule(w.pts[k], w.pts[k + 1], r)) <= kZeroGap) return true;
        }
    }
    for (const auto& v : route.vias) {
        if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        if (!via_spans_layer(vp, portal.layer)) continue;
        const double r = 0.5 * vp.diameter;
        if (norm(v.pos - portal.pos) <= r + kZeroGap) return true;
    }
    return false;
}

void simplify_polyline(std::vector<Vec2>& pts) {
    if (pts.size() < 2) return;
    std::vector<Vec2> clean;
    clean.reserve(pts.size());
    for (Vec2 p : pts) {
        if (clean.empty() || norm(p - clean.back()) > kZeroGap) clean.push_back(p);
    }
    // Collapse redundant collinear interior vertices and collinear Z-overlaps while preserving
    // all non-collinear pad spurs (`P1 -> J -> P2 -> J -> P3`).
    std::vector<Vec2> simp;
    simp.reserve(clean.size());
    for (Vec2 p : clean) {
        while (simp.size() >= 2) {
            const Vec2 a = simp[simp.size() - 2];
            const Vec2 b = simp.back();
            const Vec2 ab = b - a;
            const Vec2 bp = p - b;
            const double lab = norm(ab);
            const double lbp = norm(bp);
            if (lab > kZeroGap && lbp > kZeroGap && std::abs(cross(ab, bp)) <= 1e-6 * lab * lbp && dot(ab, bp) > 0.0) {
                simp.pop_back();  // collinear forward continuation A -> B -> P collapses B
                continue;
            }
            if (simp.size() >= 3) {
                const Vec2 z = simp[simp.size() - 3];
                const Vec2 zp = p - z;
                const double lzp = norm(zp);
                if (lzp > kZeroGap) {
                    const auto on_seg_zp = [&](Vec2 q) {
                        const Vec2 zq = q - z;
                        const Vec2 qp = p - q;
                        return std::abs(cross(zp, zq)) <= 1e-6 * lzp * std::max(1.0, norm(zq)) && dot(zq, qp) >= -kZeroGap;
                    };
                    if (on_seg_zp(a) && on_seg_zp(b)) {
                        simp.pop_back();
                        simp.pop_back();
                        continue;
                    }
                }
            }
            break;
        }
        if (simp.empty() || norm(p - simp.back()) > kZeroGap) simp.push_back(p);
    }
    pts = std::move(simp);
}

bool stitch_wire_pair(RoutedWire& a, const RoutedWire& b) {
    constexpr double kJoinTol = 1e-3;
    if (a.layer != b.layer || std::abs(a.width - b.width) > 1e-6) return false;
    if (a.pts.size() < 2 || b.pts.size() < 2) return false;

    if (norm(a.pts.back() - b.pts.front()) <= kJoinTol) {
        a.pts.insert(a.pts.end(), b.pts.begin() + 1, b.pts.end());
        simplify_polyline(a.pts);
        return true;
    }
    if (norm(a.pts.back() - b.pts.back()) <= kJoinTol) {
        a.pts.insert(a.pts.end(), b.pts.rbegin() + 1, b.pts.rend());
        simplify_polyline(a.pts);
        return true;
    }
    if (norm(a.pts.front() - b.pts.back()) <= kJoinTol) {
        std::vector<Vec2> merged = b.pts;
        merged.insert(merged.end(), a.pts.begin() + 1, a.pts.end());
        simplify_polyline(merged);
        a.pts = std::move(merged);
        return true;
    }
    if (norm(a.pts.front() - b.pts.front()) <= kJoinTol) {
        std::vector<Vec2> merged(b.pts.rbegin(), b.pts.rend());
        merged.insert(merged.end(), a.pts.begin() + 1, a.pts.end());
        simplify_polyline(merged);
        a.pts = std::move(merged);
        return true;
    }
    return false;
}

int count_routed_connections_exact(const Board& board, int net_idx, const NetRoute& nr, const RouteResult& res,
                                   int& out_conns, int& out_off_board, int& out_existing) {
    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    std::set<int> seen_pads;
    std::vector<int> all_pads;
    std::vector<int> on_board_pads;
    all_pads.reserve(net.pads.size());
    on_board_pads.reserve(net.pads.size());
    for (int pi : net.pads) {
        if (pi < 0 || pi >= static_cast<int>(board.pads.size())) continue;
        if (!seen_pads.insert(pi).second) continue;
        all_pads.push_back(pi);
        if (board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard)
            on_board_pads.push_back(pi);
    }
    const int orig_conns = all_pads.size() >= 2 ? static_cast<int>(all_pads.size()) - 1 : 0;
    out_conns = on_board_pads.size() >= 2 ? static_cast<int>(on_board_pads.size()) - 1 : 0;
    out_off_board = orig_conns - out_conns;
    out_existing = 0;
    if (out_conns == 0) return 0;

    struct CopperItem {
        int layer = -1;
        Shape shape;
        int pad_local = -1;
        int via_group = -1;
    };

    const int nl = static_cast<int>(board.layers.size());
    auto append_via_items = [&](std::vector<CopperItem>& items, int& next_via_group, int padstack, Vec2 pos) {
        if (padstack < 0 || padstack >= static_cast<int>(board.vias.size())) return;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(padstack)];
        const double r = 0.5 * vp.diameter;
        int lo = std::min(vp.top, vp.bot);
        int hi = std::max(vp.top, vp.bot);
        if (nl > 0) {
            lo = std::clamp(lo, 0, nl - 1);
            hi = std::clamp(hi, 0, nl - 1);
        }
        const int vg = next_via_group++;
        const Shape disk = Shape::circle(pos, r);
        for (int l = lo; l <= hi; ++l) items.push_back({l, disk, -1, vg});
    };

    auto append_fixed_wire_items = [&](std::vector<CopperItem>& items, const FixedWire& w) {
        if (w.net != net_idx || w.pts.empty()) return;
        if (w.pts.size() == 1) {
            items.push_back({w.layer, Shape::capsule(w.pts[0], w.pts[0], 0.5 * w.width), -1, -1});
            return;
        }
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], 0.5 * w.width), -1, -1});
    };

    auto score_items = [&](const std::vector<CopperItem>& items, int num_via_groups) -> int {
        if (items.empty()) return 0;
        std::vector<int> up(items.size());
        std::iota(up.begin(), up.end(), 0);
        auto find = [&](int x) {
            int r = x;
            while (up[static_cast<std::size_t>(r)] != r) r = up[static_cast<std::size_t>(r)];
            while (up[static_cast<std::size_t>(x)] != r) {
                const int nxt = up[static_cast<std::size_t>(x)];
                up[static_cast<std::size_t>(x)] = r;
                x = nxt;
            }
            return r;
        };
        auto unite = [&](int a, int b) {
            a = find(a);
            b = find(b);
            if (a != b) up[static_cast<std::size_t>(a)] = b;
        };

        // All copper shapes of one pad belong to one conductor.
        std::vector<int> first_pad_item(on_board_pads.size(), -1);
        // All spanned layer circles of one via belong to one conductor.
        std::vector<int> first_via_item(static_cast<std::size_t>(num_via_groups), -1);
        for (std::size_t i = 0; i < items.size(); ++i) {
            const int p = items[i].pad_local;
            if (p >= 0) {
                if (first_pad_item[static_cast<std::size_t>(p)] < 0)
                    first_pad_item[static_cast<std::size_t>(p)] = static_cast<int>(i);
                else
                    unite(static_cast<int>(i), first_pad_item[static_cast<std::size_t>(p)]);
            }
            const int vg = items[i].via_group;
            if (vg >= 0) {
                if (first_via_item[static_cast<std::size_t>(vg)] < 0)
                    first_via_item[static_cast<std::size_t>(vg)] = static_cast<int>(i);
                else
                    unite(static_cast<int>(i), first_via_item[static_cast<std::size_t>(vg)]);
            }
        }

        // Use SpatialIndex so union-find stays fast even on high-fanout nets.
        std::vector<Box> boxes;
        boxes.reserve(items.size());
        for (const auto& it : items) boxes.push_back(it.shape.bbox());
        detail::SpatialIndex idx;
        idx.build(boxes, 2000.0);
        detail::QueryScratch scratch;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto& a = items[i];
            idx.query(boxes[i].inflated(1.0), scratch, [&](int j) {
                if (j <= static_cast<int>(i)) return;
                const auto& b = items[static_cast<std::size_t>(j)];
                if (a.layer >= 0 && b.layer >= 0 && a.layer != b.layer) return;
                if (dist_shape_shape(a.shape, b.shape) <= kZeroGap) unite(static_cast<int>(i), j);
            });
        }

        std::set<int> roots;
        int isolated_pads = 0;
        for (std::size_t k = 0; k < on_board_pads.size(); ++k) {
            const int item_i = first_pad_item[k];
            if (item_i < 0)
                ++isolated_pads;
            else
                roots.insert(find(item_i));
        }
        const int components = static_cast<int>(roots.size()) + isolated_pads;
        return std::max(0, static_cast<int>(on_board_pads.size()) - components);
    };

    std::vector<CopperItem> items;
    int next_via_group = 0;
    for (std::size_t k = 0; k < on_board_pads.size(); ++k) {
        const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[k])];
        for (const auto& cs : pad.copper) items.push_back({cs.layer, cs.shape, static_cast<int>(k), -1});
    }

    // Include retained same-net fixed copper (Board::fixed_wires / fixed_vias).
    const std::size_t pad_item_count = items.size();
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) {
        if (i < res.fixed_wire_removed.size() && res.fixed_wire_removed[i]) continue;
        append_fixed_wire_items(items, board.fixed_wires[i]);
    }
    for (const auto& part : res.fixed_wire_kept_parts) append_fixed_wire_items(items, part.second);
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) {
        if (i < res.fixed_via_removed.size() && res.fixed_via_removed[i]) continue;
        const FixedVia& fv = board.fixed_vias[i];
        if (fv.net == net_idx) append_via_items(items, next_via_group, fv.padstack, fv.pos);
    }
    if (items.size() > pad_item_count) out_existing = score_items(items, next_via_group);

    // Add newly routed wires and vias (modeled on their actual top..bot layer span).
    for (const auto& w : nr.wires) {
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], 0.5 * w.width), -1, -1});
    }
    for (const auto& v : nr.vias) append_via_items(items, next_via_group, v.padstack, v.pos);

    return score_items(items, next_via_group);
}

}  // namespace

int RndRegionTree::locate_leaf(Vec2 p) const {
    if (nodes.empty()) return -1;
    int u = 0;
    while (!nodes[static_cast<std::size_t>(u)].is_leaf()) {
        const RndTreeNode& node = nodes[static_cast<std::size_t>(u)];
        const double coord = (node.cut_axis == RndCutAxis::Vertical) ? p.x : p.y;
        u = (coord < node.cut_coord) ? node.left : node.right;
    }
    return nodes[static_cast<std::size_t>(u)].leaf_id;
}

int RndRegionTree::lca_node(int leaf_a, int leaf_b) const {
    if (leaf_a < 0 || leaf_a >= leaf_count || leaf_b < 0 || leaf_b >= leaf_count) return -1;
    int u = leaf_node_ids[static_cast<std::size_t>(leaf_a)];
    int v = leaf_node_ids[static_cast<std::size_t>(leaf_b)];
    while (nodes[static_cast<std::size_t>(u)].depth > nodes[static_cast<std::size_t>(v)].depth)
        u = nodes[static_cast<std::size_t>(u)].parent;
    while (nodes[static_cast<std::size_t>(v)].depth > nodes[static_cast<std::size_t>(u)].depth)
        v = nodes[static_cast<std::size_t>(v)].parent;
    while (u != v) {
        u = nodes[static_cast<std::size_t>(u)].parent;
        v = nodes[static_cast<std::size_t>(v)].parent;
    }
    return u;
}

std::string RndDecompositionStats::to_json() const {
    std::ostringstream o;
    o << std::fixed << std::setprecision(4);
    o << "{"
      << "\"activated\":" << (activated ? "true" : "false")
      << ",\"deactivation_reason\":" << json_escape(deactivation_reason)
      << ",\"leaf_count\":" << leaf_count
      << ",\"tree_depth\":" << tree_depth
      << ",\"routable_nets\":" << routable_nets
      << ",\"local_nets\":" << local_nets
      << ",\"spanning_nets\":" << spanning_nets
      << ",\"total_connections\":" << total_connections
      << ",\"local_connections\":" << local_connections
      << ",\"split_connections\":" << split_connections
      << ",\"fallback_direct_connections\":" << fallback_direct_connections
      << ",\"portals_allocated\":" << portals_allocated
      << ",\"fragments_total\":" << fragments_total
      << ",\"seam_inversions\":" << seam_inversions
      << ",\"min_leaf_fragments\":" << min_leaf_fragments
      << ",\"max_leaf_fragments\":" << max_leaf_fragments
      << ",\"balance_ratio\":" << balance_ratio
      << ",\"fragments_per_leaf\":[";
    for (std::size_t i = 0; i < fragments_per_leaf.size(); ++i) {
        if (i > 0) o << ",";
        o << fragments_per_leaf[i];
    }
    o << "]}";
    return o.str();
}

RndRegionTree build_rnd_tree(const Board& board, const RndOptions& opt, const std::function<bool()>& stop) {
    RndRegionTree tree;
    auto stopped = [&]() { return stop && stop(); };
    if (stopped()) return tree;
    // Collect on-board pads of routable nets (sorted canonically so the tree is 100% independent
    // of net and pad input order).
    int routable_nets = 0;
    std::vector<Vec2> pad_pts;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        auto pads = collect_onboard_net_pads(board, static_cast<int>(ni));
        if (pads.size() < 2) continue;
        ++routable_nets;
        for (const auto& p : pads) pad_pts.push_back(p.pos);
    }
    if (pad_pts.empty()) {
        for (const auto& pad : board.pads) {
            if (board.pad_place(pad) == PadPlace::OnBoard) pad_pts.push_back(pad.pos);
        }
    }
    std::sort(pad_pts.begin(), pad_pts.end(), vec2_less);

    Box pad_bbox;
    for (Vec2 p : pad_pts) pad_bbox.add(p);
    const Box outline = board.outline_bbox();
    if (pad_bbox.empty()) {
        if (outline.empty()) return tree;
        pad_bbox = outline;
    } else if (!outline.empty()) {
        // Expand a degenerate (e.g. collinear) axis of the pad bounding box to the board outline.
        if (pad_bbox.x1 - pad_bbox.x0 < opt.min_region_extent_um) {
            pad_bbox.x0 = std::min(pad_bbox.x0, outline.x0);
            pad_bbox.x1 = std::max(pad_bbox.x1, outline.x1);
        }
        if (pad_bbox.y1 - pad_bbox.y0 < opt.min_region_extent_um) {
            pad_bbox.y0 = std::min(pad_bbox.y0, outline.y0);
            pad_bbox.y1 = std::max(pad_bbox.y1, outline.y1);
        }
    }

    const int target_depth = choose_auto_depth(routable_nets, opt.max_depth);
    const double upu = board.units_per_um();

    tree.root_bbox = pad_bbox;
    RndTreeNode root;
    root.id = 0;
    root.depth = 0;
    root.bbox = pad_bbox;
    tree.nodes.push_back(root);

    std::vector<std::vector<Vec2>> node_pts(1);
    node_pts[0] = std::move(pad_pts);

    for (std::size_t idx = 0; idx < tree.nodes.size(); ++idx) {
        if (stopped()) return {};
        const int depth = tree.nodes[idx].depth;
        if (depth >= target_depth) continue;
        if (opt.cut_strategy == RndCutStrategy::Median &&
            static_cast<int>(node_pts[idx].size()) < std::max(2, opt.min_pads_to_split))
            continue;

        const Box bbox = tree.nodes[idx].bbox;
        const double dx = bbox.x1 - bbox.x0;
        const double dy = bbox.y1 - bbox.y0;
        const int parent_id = tree.nodes[idx].parent;
        const RndCutAxis parent_axis =
            (parent_id >= 0) ? tree.nodes[static_cast<std::size_t>(parent_id)].cut_axis : RndCutAxis::None;

        RndCutAxis first_axis = RndCutAxis::Vertical;
        if (dx > dy * 1.05) {
            first_axis = RndCutAxis::Vertical;
        } else if (dy > dx * 1.05) {
            first_axis = RndCutAxis::Horizontal;
        } else {
            first_axis = (parent_axis == RndCutAxis::Vertical) ? RndCutAxis::Horizontal : RndCutAxis::Vertical;
        }
        const RndCutAxis second_axis =
            (first_axis == RndCutAxis::Vertical) ? RndCutAxis::Horizontal : RndCutAxis::Vertical;

        RndCutAxis chosen_axis = RndCutAxis::None;
        double cut_coord = 0.0;
        if (compute_cut_coord(node_pts[idx], bbox, first_axis, opt.cut_strategy, opt.min_region_extent_um, upu,
                              cut_coord)) {
            chosen_axis = first_axis;
        } else if (compute_cut_coord(node_pts[idx], bbox, second_axis, opt.cut_strategy, opt.min_region_extent_um, upu,
                                     cut_coord)) {
            chosen_axis = second_axis;
        } else {
            continue;
        }

        const int left_id = static_cast<int>(tree.nodes.size());
        const int right_id = left_id + 1;
        tree.nodes[idx].cut_axis = chosen_axis;
        tree.nodes[idx].cut_coord = cut_coord;
        tree.nodes[idx].left = left_id;
        tree.nodes[idx].right = right_id;

        const RndTreeNode cur = tree.nodes[idx];  // copy before push_back reallocates
        RndTreeNode left_node;
        left_node.id = left_id;
        left_node.parent = cur.id;
        left_node.depth = cur.depth + 1;
        left_node.bbox = cur.bbox;
        left_node.dom_x0 = cur.dom_x0;
        left_node.dom_x1 = cur.dom_x1;
        left_node.dom_y0 = cur.dom_y0;
        left_node.dom_y1 = cur.dom_y1;
        left_node.face_node_x0 = cur.face_node_x0;
        left_node.face_node_x1 = cur.face_node_x1;
        left_node.face_node_y0 = cur.face_node_y0;
        left_node.face_node_y1 = cur.face_node_y1;

        RndTreeNode right_node = left_node;
        right_node.id = right_id;

        if (chosen_axis == RndCutAxis::Vertical) {
            left_node.bbox.x1 = cut_coord;
            left_node.dom_x1 = cut_coord;
            left_node.face_node_x1 = cur.id;
            right_node.bbox.x0 = cut_coord;
            right_node.dom_x0 = cut_coord;
            right_node.face_node_x0 = cur.id;
        } else {
            left_node.bbox.y1 = cut_coord;
            left_node.dom_y1 = cut_coord;
            left_node.face_node_y1 = cur.id;
            right_node.bbox.y0 = cut_coord;
            right_node.dom_y0 = cut_coord;
            right_node.face_node_y0 = cur.id;
        }

        std::vector<Vec2> left_pts, right_pts;
        for (Vec2 p : node_pts[idx]) {
            const double c = (chosen_axis == RndCutAxis::Vertical) ? p.x : p.y;
            if (c < cut_coord)
                left_pts.push_back(p);
            else
                right_pts.push_back(p);
        }

        tree.nodes.push_back(left_node);
        tree.nodes.push_back(right_node);
        node_pts.push_back(std::move(left_pts));
        node_pts.push_back(std::move(right_pts));
        tree.max_depth_reached = std::max(tree.max_depth_reached, cur.depth + 1);
    }

    // Assign deterministic leaf IDs in tree DFS order (left subtree before right subtree).
    std::vector<int> stack = {0};
    while (!stack.empty()) {
        const int u = stack.back();
        stack.pop_back();
        auto& node = tree.nodes[static_cast<std::size_t>(u)];
        if (node.is_leaf()) {
            node.leaf_id = static_cast<int>(tree.leaf_node_ids.size());
            tree.leaf_node_ids.push_back(u);
        } else {
            stack.push_back(node.right);
            stack.push_back(node.left);
        }
    }
    tree.leaf_count = static_cast<int>(tree.leaf_node_ids.size());

    // Build bottom-up scheduling levels: level 0 = all leaves, then internal nodes by descending depth.
    tree.bottom_up_levels.clear();
    tree.bottom_up_levels.push_back(tree.leaf_node_ids);
    for (int d = tree.max_depth_reached - 1; d >= 0; --d) {
        std::vector<int> level;
        for (const auto& node : tree.nodes) {
            if (!node.is_leaf() && node.depth == d) level.push_back(node.id);
        }
        if (!level.empty()) tree.bottom_up_levels.push_back(std::move(level));
    }

    return tree;
}

RndDecomposition decompose_board_rnd(const Board& board, const RouterOptions& router_opt, const RndOptions& rnd_opt,
                                     const std::function<bool()>& stop) {
    RndDecomposition out;
    auto stopped = [&]() { return stop && stop(); };
    auto cancelled_out = [&]() {
        RndDecomposition c;
        c.stats.deactivation_reason = "cancelled";
        return c;
    };
    if (stopped()) return cancelled_out();

    // Filter skip_nets and collect routable nets in canonical name order.
    std::set<std::string> skip_set(router_opt.skip_nets.begin(), router_opt.skip_nets.end());
    out.skipped_nets.assign(board.nets.size(), 0u);
    struct NetWork {
        int net_idx = -1;
        std::string name;
        std::vector<CanonicalPad> pads;
    };
    std::vector<NetWork> net_works;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const Net& net = board.nets[ni];
        if (skip_set.count(net.name)) {
            out.skipped_nets[ni] = 1u;
            continue;
        }
        auto pads = collect_onboard_net_pads(board, static_cast<int>(ni));
        if (pads.size() < 2) continue;
        net_works.push_back({static_cast<int>(ni), net.name, std::move(pads)});
    }
    std::sort(net_works.begin(), net_works.end(), [](const NetWork& a, const NetWork& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.net_idx < b.net_idx;
    });

    out.stats.routable_nets = static_cast<int>(net_works.size());
    for (const auto& nw : net_works) out.stats.total_connections += static_cast<int>(nw.pads.size()) - 1;

    // Gate 1: Signal layer availability.
    const auto v_layers = signal_layers_for_axis(board, RndCutAxis::Vertical);
    if (v_layers.empty()) {
        out.stats.deactivation_reason = "no_signal_layers";
        return out;
    }

    // Gate 2: Net-count size threshold (zero overhead on small boards like video-1x).
    if (!rnd_opt.force_enable && out.stats.routable_nets < rnd_opt.min_nets_for_rnd) {
        out.stats.deactivation_reason = "below_min_nets";
        return out;
    }

    // Build fixed spatial region tree.
    RndRegionTree tree = build_rnd_tree(board, rnd_opt, stop);
    if (stopped()) return cancelled_out();
    if (tree.leaf_count < 2) {
        out.stats.deactivation_reason = "cannot_subdivide";
        return out;
    }

    // Extract canonical MST connections and count cross-region connections.
    std::vector<RndConnection> conns;
    std::vector<RndNetClass> net_classes;
    net_classes.reserve(net_works.size());
    int spanning_conns = 0;

    for (const auto& nw : net_works) {
        if (stopped()) return cancelled_out();
        RndNetClass nc;
        nc.net = nw.net_idx;
        nc.net_name = nw.name;
        int first_leaf = -1;
        bool all_same = true;
        int net_lca = -1;
        for (const auto& p : nw.pads) {
            const int lf = tree.locate_leaf(p.pos);
            if (first_leaf < 0) {
                first_leaf = lf;
                net_lca = tree.leaf_node_ids[static_cast<std::size_t>(lf)];
            } else {
                if (lf != first_leaf) all_same = false;
                const int lca = tree.lca_node(first_leaf, lf);
                if (tree.nodes[static_cast<std::size_t>(lca)].depth < tree.nodes[static_cast<std::size_t>(net_lca)].depth)
                    net_lca = lca;
            }
        }
        nc.leaf_local = all_same;
        nc.home_leaf = all_same ? first_leaf : -1;
        nc.lca_node = net_lca;

        bool mst_cancelled = false;
        const auto mst = build_canonical_mst(nw.pads, stop, &mst_cancelled);
        if (mst_cancelled || stopped()) return cancelled_out();
        for (const auto& [ua, ub] : mst) {
            RndConnection c;
            c.id = static_cast<int>(conns.size());
            c.net = nw.net_idx;
            c.net_name = nw.name;
            c.pad_a = nw.pads[static_cast<std::size_t>(ua)].pad_idx;
            c.pad_b = nw.pads[static_cast<std::size_t>(ub)].pad_idx;
            c.leaf_a = tree.locate_leaf(nw.pads[static_cast<std::size_t>(ua)].pos);
            c.leaf_b = tree.locate_leaf(nw.pads[static_cast<std::size_t>(ub)].pos);
            c.lca_node = tree.lca_node(c.leaf_a, c.leaf_b);
            if (c.leaf_a == c.leaf_b) {
                c.kind = RndConnKind::LeafLocal;
            } else {
                c.kind = RndConnKind::PortalSplit;  // tentative until portals are verified
                ++spanning_conns;
            }
            nc.conn_ids.push_back(c.id);
            conns.push_back(std::move(c));
        }
        net_classes.push_back(std::move(nc));
    }

    // Gate 3: Spanning connection threshold.
    if (!rnd_opt.force_enable && spanning_conns < rnd_opt.min_spanning_conns) {
        out.stats.deactivation_reason = "below_min_spanning_conns";
        return out;
    }

    // Board usable box for clamping unbounded outer seam faces.
    const RouterOptions opt_m = detail::with_margin(router_opt);
    Box usable = board.outline_bbox();
    if (usable.empty()) {
        usable = tree.root_bbox;
    } else {
        const double inset = std::max(0.0, opt_m.edge_clearance_um);
        if (usable.x1 - usable.x0 > 2.0 * inset) {
            usable.x0 += inset;
            usable.x1 -= inset;
        }
        if (usable.y1 - usable.y0 > 2.0 * inset) {
            usable.y0 += inset;
            usable.y1 -= inset;
        }
    }

    // Trace BSP seam crossings for every cross-region connection.
    std::vector<SeamCrossing> all_hops;
    std::vector<std::vector<int>> conn_hop_indices(conns.size());
    std::vector<uint8_t> conn_can_switch(conns.size(), 1u);
    for (std::size_t ci = 0; ci < conns.size(); ++ci) {
        if (stopped()) return cancelled_out();
        auto& c = conns[ci];
        if (c.kind == RndConnKind::LeafLocal) continue;
        const Vec2 p0 = board.pads[static_cast<std::size_t>(c.pad_a)].pos;
        const Vec2 p1 = board.pads[static_cast<std::size_t>(c.pad_b)].pos;
        std::vector<SeamCrossing> hops;
        if (!trace_bsp_crossings(tree, usable, p0, p1, c.leaf_a, c.leaf_b, hops) || hops.empty()) {
            c.kind = RndConnKind::DirectCrossRegion;
            continue;
        }
        std::vector<int> allowed_layers;
        bool can_switch = false;
        compute_conn_layer_constraints(board, c.net, c.pad_a, c.pad_b, allowed_layers, can_switch);
        if (allowed_layers.empty()) {
            c.kind = RndConnKind::DirectCrossRegion;
            continue;
        }
        conn_can_switch[ci] = can_switch ? 1u : 0u;
        // For multi-hop connections that cannot switch layers (no usable via), pin all hops to one
        // deterministic reachable layer so fragments stay electrically continuous without vias.
        if (!can_switch && hops.size() > 1 && allowed_layers.size() > 1) {
            int v_count = 0, h_count = 0;
            for (const auto& h : hops) {
                if (h.cut_axis == RndCutAxis::Vertical)
                    ++v_count;
                else
                    ++h_count;
            }
            const bool prefer_even = v_count >= h_count;
            int pinned = allowed_layers[0];
            for (int l : allowed_layers) {
                if (((l % 2) == 0) == prefer_even) {
                    pinned = l;
                    break;
                }
            }
            allowed_layers = {pinned};
        }
        const double w = effective_net_width(board, c.net);
        const double clr = detail::net_clearance(board, c.net, opt_m);
        const double stub_um = rnd_opt.portal_stub_um > 0.0 ? rnd_opt.portal_stub_um : 0.5 * w;
        for (auto& h : hops) {
            h.conn_idx = static_cast<int>(ci);
            h.net = c.net;
            h.net_name = c.net_name;
            h.width = w;
            h.clearance = clr;
            h.stub_um = stub_um;
            h.allowed_layers = allowed_layers;
            const int hop_global_id = static_cast<int>(all_hops.size());
            conn_hop_indices[ci].push_back(hop_global_id);
            all_hops.push_back(std::move(h));
        }
    }

    // Group seam crossings by canonical seam face (seam_node, left_leaf, right_leaf).
    using SeamFaceKey = std::tuple<int, int, int>;
    std::map<SeamFaceKey, std::vector<int>> face_hops;
    for (std::size_t hi = 0; hi < all_hops.size(); ++hi) {
        const auto& h = all_hops[hi];
        face_hops[{h.seam_node, h.left_leaf, h.right_leaf}].push_back(static_cast<int>(hi));
    }

    // Determine automatic seam step size from board design rules.
    double min_w = board.default_width > 0.0 ? board.default_width : 250.0;
    double min_c = board.default_clearance > 0.0 ? board.default_clearance : 200.0;
    for (const auto& nw : net_works) {
        const Net& net = board.nets[static_cast<std::size_t>(nw.net_idx)];
        if (net.width > 0.0) min_w = std::min(min_w, net.width);
        if (net.clearance > 0.0) min_c = std::min(min_c, net.clearance);
    }
    const double auto_step = std::clamp(0.5 * std::min(min_w, min_c), 50.0, 250.0);
    const double upu = board.units_per_um();

    const detail::StaticChecker checker(board, opt_m);
    std::vector<RndPortal> tentative_portals;
    // Per-layer list of committed portals across all seams for 2D corner clearance checks.
    std::vector<std::vector<int>> portals_by_layer(board.layers.size());

    auto clear_of_committed = [&](int layer, const Shape& cap_a, double clr_a) {
        for (int pid : portals_by_layer[static_cast<std::size_t>(layer)]) {
            const RndPortal& ep = tentative_portals[static_cast<std::size_t>(pid)];
            const Shape cap_b = make_portal_capsule(ep.pos, ep.cut_axis, ep.width, ep.stub_um);
            const double need_gap = std::max(clr_a, ep.clearance) + kClearanceGuardUm;
            if (dist_shape_shape(cap_a, cap_b) < need_gap) return false;
        }
        return true;
    };

    for (auto& [face_key, hop_ids] : face_hops) {
        if (stopped()) return cancelled_out();
        const int seam_node = std::get<0>(face_key);
        const int left_leaf = std::get<1>(face_key);
        const int right_leaf = std::get<2>(face_key);
        const RndTreeNode& seam = tree.nodes[static_cast<std::size_t>(seam_node)];
        const RndCutAxis axis = seam.cut_axis;
        const double cut_coord = seam.cut_coord;

        // Sort crossings along the seam by projection to minimize planar crossing inversions.
        std::sort(hop_ids.begin(), hop_ids.end(), [&](int a, int b) {
            const auto& ha = all_hops[static_cast<std::size_t>(a)];
            const auto& hb = all_hops[static_cast<std::size_t>(b)];
            if (ha.ideal_coord != hb.ideal_coord) return ha.ideal_coord < hb.ideal_coord;
            if (ha.low_side_perp != hb.low_side_perp) return ha.low_side_perp < hb.low_side_perp;
            if (ha.high_side_perp != hb.high_side_perp) return ha.high_side_perp < hb.high_side_perp;
            if (ha.net_name != hb.net_name) return ha.net_name < hb.net_name;
            if (ha.conn_idx != hb.conn_idx) return ha.conn_idx < hb.conn_idx;
            return ha.hop_index < hb.hop_index;
        });

        const double seg_lo = all_hops[static_cast<std::size_t>(hop_ids[0])].seg_lo;
        const double seg_hi = all_hops[static_cast<std::size_t>(hop_ids[0])].seg_hi;
        const double span = std::max(0.0, seg_hi - seg_lo);

        // Build deterministic sorted DSN-representable candidate coordinates along [seg_lo, seg_hi].
        double step = (rnd_opt.seam_step_um > 0.0) ? rnd_opt.seam_step_um : auto_step;
        if (span > 0.0 && span / step > 1200.0) step = span / 1200.0;
        std::vector<double> cands;
        auto push_representable = [&](double raw_c) {
            const double snapped = snap_to_dsn(raw_c, upu);
            if (snapped >= seg_lo - kSeamEps && snapped <= seg_hi + kSeamEps) cands.push_back(snapped);
        };
        if (step > 0.0) {
            const int n_steps = static_cast<int>(std::floor(span / step));
            cands.reserve(static_cast<std::size_t>(n_steps + 2) + hop_ids.size());
            for (int s = 0; s <= n_steps; ++s) push_representable(seg_lo + s * step);
            push_representable(seg_hi);
        }
        for (int hid : hop_ids) push_representable(all_hops[static_cast<std::size_t>(hid)].ideal_coord);
        std::sort(cands.begin(), cands.end());
        std::vector<double> uniq_cands;
        uniq_cands.reserve(cands.size());
        for (double c : cands) {
            if (uniq_cands.empty() || c - uniq_cands.back() > kSeamEps) uniq_cands.push_back(c);
        }
        if (uniq_cands.empty()) continue;

        const auto layer_order = signal_layers_for_axis(board, axis);
        std::vector<int> remaining = hop_ids;

        for (int layer : layer_order) {
            if (stopped()) return cancelled_out();
            if (remaining.empty()) break;

            auto make_pos = [&](double t) -> Vec2 {
                return (axis == RndCutAxis::Vertical) ? Vec2{cut_coord, t} : Vec2{t, cut_coord};
            };
            auto candidate_legal = [&](const SeamCrossing& h, double t) -> bool {
                const Vec2 pos = make_pos(t);
                const Shape cap = make_portal_capsule(pos, axis, h.width, h.stub_um);
                if (!clear_of_committed(layer, cap, h.clearance)) return false;
                return checker.clear(h.net, layer, false, cap, 0.0);
            };

            // Pass 1 (left-to-right): select maximal monotonic subsequence `fit` with earliest legal indices.
            std::vector<int> fit;
            std::vector<std::size_t> earliest;
            std::vector<int> spill;
            fit.reserve(remaining.size());
            earliest.reserve(remaining.size());

            std::size_t prev_idx = 0;
            bool has_prev = false;
            double prev_w = 0.0, prev_c = 0.0;

            for (int hid : remaining) {
                if (stopped()) return cancelled_out();
                const auto& h = all_hops[static_cast<std::size_t>(hid)];
                if (!std::binary_search(h.allowed_layers.begin(), h.allowed_layers.end(), layer)) {
                    spill.push_back(hid);
                    continue;
                }
                std::size_t scan = 0;
                if (has_prev) {
                    const double min_t = uniq_cands[prev_idx] + portal_pair_spacing(prev_w, prev_c, h.width, h.clearance);
                    scan = static_cast<std::size_t>(
                        std::lower_bound(uniq_cands.begin() + static_cast<std::ptrdiff_t>(prev_idx + 1),
                                         uniq_cands.end(), min_t) -
                        uniq_cands.begin());
                }
                std::size_t found = uniq_cands.size();
                for (std::size_t k = scan; k < uniq_cands.size(); ++k) {
                    if (candidate_legal(h, uniq_cands[k])) {
                        found = k;
                        break;
                    }
                }
                if (found < uniq_cands.size()) {
                    fit.push_back(hid);
                    earliest.push_back(found);
                    prev_idx = found;
                    prev_w = h.width;
                    prev_c = h.clearance;
                    has_prev = true;
                } else {
                    spill.push_back(hid);
                }
            }

            if (fit.empty()) {
                remaining = std::move(spill);
                continue;
            }

            // Pass 2 (right-to-left): compute latest legal candidate index for every crossing in `fit`.
            const std::size_t m = fit.size();
            std::vector<std::size_t> latest(m, 0);
            for (std::size_t j = m; j-- > 0;) {
                if (stopped()) return cancelled_out();
                const auto& h = all_hops[static_cast<std::size_t>(fit[j])];
                std::size_t hi_scan = uniq_cands.size();
                if (j + 1 < m) {
                    const auto& h_next = all_hops[static_cast<std::size_t>(fit[j + 1])];
                    const double max_t = uniq_cands[latest[j + 1]] -
                                         portal_pair_spacing(h.width, h.clearance, h_next.width, h_next.clearance) -
                                         1e-9;
                    hi_scan = static_cast<std::size_t>(
                        std::upper_bound(uniq_cands.begin(),
                                         uniq_cands.begin() + static_cast<std::ptrdiff_t>(latest[j + 1]), max_t) -
                        uniq_cands.begin());
                }
                std::size_t found = earliest[j];
                for (std::size_t k = hi_scan; k-- > earliest[j];) {
                    if (candidate_legal(h, uniq_cands[k])) {
                        found = k;
                        break;
                    }
                }
                latest[j] = found;
            }

            // Pass 3 (target-centered monotonic placement): place each portal as close to ideal_coord
            // as possible within [max(earliest[j], prev_placed + spacing), latest[j]].
            std::size_t placed_prev_idx = 0;
            for (std::size_t j = 0; j < m; ++j) {
                if (stopped()) return cancelled_out();
                const int hid = fit[j];
                auto& h = all_hops[static_cast<std::size_t>(hid)];
                std::size_t lo_idx = earliest[j];
                if (j > 0) {
                    const auto& h_prev = all_hops[static_cast<std::size_t>(fit[j - 1])];
                    const double min_t = uniq_cands[placed_prev_idx] +
                                         portal_pair_spacing(h_prev.width, h_prev.clearance, h.width, h.clearance);
                    const std::size_t req_idx = static_cast<std::size_t>(
                        std::lower_bound(uniq_cands.begin() + static_cast<std::ptrdiff_t>(placed_prev_idx + 1),
                                         uniq_cands.end(), min_t) -
                        uniq_cands.begin());
                    lo_idx = std::min(std::max(lo_idx, req_idx), latest[j]);
                }
                const std::size_t hi_idx = latest[j];

                // Outward two-pointer search from ideal_coord inside [lo_idx, hi_idx].
                auto it = std::lower_bound(uniq_cands.begin() + static_cast<std::ptrdiff_t>(lo_idx),
                                           uniq_cands.begin() + static_cast<std::ptrdiff_t>(hi_idx + 1),
                                           h.ideal_coord);
                std::size_t right_ptr = static_cast<std::size_t>(it - uniq_cands.begin());
                std::size_t left_ptr = (right_ptr > lo_idx) ? (right_ptr - 1) : hi_idx + 1;
                if (right_ptr > hi_idx) right_ptr = hi_idx + 1;

                std::size_t chosen = hi_idx;
                while (left_ptr <= hi_idx || right_ptr <= hi_idx) {
                    bool pick_left = false;
                    if (left_ptr <= hi_idx && right_ptr <= hi_idx) {
                        const double dl = std::abs(h.ideal_coord - uniq_cands[left_ptr]);
                        const double dr = std::abs(uniq_cands[right_ptr] - h.ideal_coord);
                        pick_left = (dl <= dr);
                    } else {
                        pick_left = (left_ptr <= hi_idx);
                    }
                    const std::size_t cand_i = pick_left ? left_ptr : right_ptr;
                    if (pick_left) {
                        if (left_ptr > lo_idx)
                            --left_ptr;
                        else
                            left_ptr = hi_idx + 1;
                    } else {
                        if (right_ptr < hi_idx)
                            ++right_ptr;
                        else
                            right_ptr = hi_idx + 1;
                    }
                    if (candidate_legal(h, uniq_cands[cand_i])) {
                        chosen = cand_i;
                        break;
                    }
                }

                placed_prev_idx = chosen;
                RndPortal portal;
                portal.id = static_cast<int>(tentative_portals.size());
                portal.net = h.net;
                portal.net_name = h.net_name;
                portal.conn_id = h.conn_idx;
                portal.seam_node = seam_node;
                portal.cut_axis = axis;
                portal.left_leaf = left_leaf;
                portal.right_leaf = right_leaf;
                portal.layer = layer;
                portal.pos = make_pos(uniq_cands[chosen]);
                portal.width = h.width;
                portal.clearance = h.clearance;
                portal.stub_um = h.stub_um;
                portal.ideal_coord = h.ideal_coord;

                h.portal_id = portal.id;
                portals_by_layer[static_cast<std::size_t>(layer)].push_back(portal.id);
                tentative_portals.push_back(std::move(portal));
            }

            remaining = std::move(spill);
        }
    }

    // Roll back any multi-hop connection where one or more seams had zero legal portal slots,
    // or where a no-via connection could not keep a consistent layer across all hops.
    std::vector<uint8_t> portal_keep(tentative_portals.size(), 1u);
    for (std::size_t ci = 0; ci < conns.size(); ++ci) {
        if (stopped()) return cancelled_out();
        auto& c = conns[ci];
        if (c.kind != RndConnKind::PortalSplit) continue;
        bool all_ok = !conn_hop_indices[ci].empty();
        int first_layer = -1;
        for (int hid : conn_hop_indices[ci]) {
            const int pid = all_hops[static_cast<std::size_t>(hid)].portal_id;
            if (pid < 0) {
                all_ok = false;
                break;
            }
            const int pl = tentative_portals[static_cast<std::size_t>(pid)].layer;
            if (first_layer < 0)
                first_layer = pl;
            else if (!conn_can_switch[ci] && pl != first_layer) {
                all_ok = false;
                break;
            }
        }
        if (!all_ok) {
            c.kind = RndConnKind::DirectCrossRegion;
            for (int hid : conn_hop_indices[ci]) {
                const int pid = all_hops[static_cast<std::size_t>(hid)].portal_id;
                if (pid >= 0) portal_keep[static_cast<std::size_t>(pid)] = 0u;
            }
        }
    }

    // Compact kept portals and renumber IDs deterministically.
    std::vector<int> old_to_new(tentative_portals.size(), -1);
    out.portals.reserve(tentative_portals.size());
    for (std::size_t i = 0; i < tentative_portals.size(); ++i) {
        if (!portal_keep[i]) continue;
        old_to_new[i] = static_cast<int>(out.portals.size());
        RndPortal p = std::move(tentative_portals[i]);
        p.id = old_to_new[i];
        out.portals.push_back(std::move(p));
    }

    // Count same-layer seam inversions (should always be 0 under our monotonic allocator).
    int seam_inversions = 0;
    {
        using FaceLayerKey = std::tuple<int, int, int, int>;
        std::map<FaceLayerKey, std::vector<int>> grouped;
        for (const auto& p : out.portals) {
            grouped[{p.seam_node, p.left_leaf, p.right_leaf, p.layer}].push_back(p.id);
        }
        for (auto& [k, pids] : grouped) {
            std::sort(pids.begin(), pids.end(), [&](int a, int b) {
                const auto& pa = out.portals[static_cast<std::size_t>(a)];
                const auto& pb = out.portals[static_cast<std::size_t>(b)];
                if (pa.ideal_coord != pb.ideal_coord) return pa.ideal_coord < pb.ideal_coord;
                return pa.id < pb.id;
            });
            for (std::size_t i = 0; i < pids.size(); ++i) {
                const auto& pi = out.portals[static_cast<std::size_t>(pids[i])];
                const double ci_val = (pi.cut_axis == RndCutAxis::Vertical) ? pi.pos.y : pi.pos.x;
                for (std::size_t j = i + 1; j < pids.size(); ++j) {
                    const auto& pj = out.portals[static_cast<std::size_t>(pids[j])];
                    const double cj_val = (pj.cut_axis == RndCutAxis::Vertical) ? pj.pos.y : pj.pos.x;
                    if (ci_val > cj_val + kSeamEps) ++seam_inversions;
                }
            }
        }
    }

    // Build leaf sub-problems, fragments, and per-internal-node direct connections.
    // Intersect each leaf's cut-defined domain with board bounds so every allocated seam portal
    // and on-board pad lies inside its subproblem's `region_box`.
    out.activated = true;
    out.tree = std::move(tree);
    Box domain_bounds = board.outline_bbox();
    if (domain_bounds.empty())
        domain_bounds = out.tree.root_bbox;
    else
        domain_bounds.add(out.tree.root_bbox);
    out.subproblems.resize(static_cast<std::size_t>(out.tree.leaf_count));
    for (int lf = 0; lf < out.tree.leaf_count; ++lf) {
        auto& sp = out.subproblems[static_cast<std::size_t>(lf)];
        sp.leaf_id = lf;
        sp.tree_node_id = out.tree.leaf_node_ids[static_cast<std::size_t>(lf)];
        const RndTreeNode& ln = out.tree.nodes[static_cast<std::size_t>(sp.tree_node_id)];
        sp.region_box = Box{
            std::max(ln.dom_x0, domain_bounds.x0),
            std::max(ln.dom_y0, domain_bounds.y0),
            std::min(ln.dom_x1, domain_bounds.x1),
            std::min(ln.dom_y1, domain_bounds.y1),
        };
    }
    out.node_direct_conns.resize(out.tree.nodes.size());

    std::vector<uint8_t> is_local_net(board.nets.size(), 0u);
    for (const auto& nc : net_classes) {
        if (nc.leaf_local) {
            is_local_net[static_cast<std::size_t>(nc.net)] = 1u;
            out.subproblems[static_cast<std::size_t>(nc.home_leaf)].local_nets.push_back(nc.net);
        }
    }

    for (std::size_t ci = 0; ci < conns.size(); ++ci) {
        if (stopped()) return cancelled_out();
        auto& c = conns[ci];
        if (c.kind == RndConnKind::LeafLocal) {
            RndFragment f;
            f.id = static_cast<int>(out.fragments.size());
            f.net = c.net;
            f.net_name = c.net_name;
            f.conn_id = c.id;
            f.leaf_id = c.leaf_a;
            f.is_local_net = is_local_net[static_cast<std::size_t>(c.net)] != 0u;
            f.start = {RndTerminal::Kind::Pad, c.pad_a, -1, -1, board.pads[static_cast<std::size_t>(c.pad_a)].pos};
            f.end = {RndTerminal::Kind::Pad, c.pad_b, -1, -1, board.pads[static_cast<std::size_t>(c.pad_b)].pos};
            c.fragment_ids.push_back(f.id);
            out.subproblems[static_cast<std::size_t>(f.leaf_id)].fragment_ids.push_back(f.id);
            out.fragments.push_back(std::move(f));
        } else if (c.kind == RndConnKind::PortalSplit) {
            const auto& hops = conn_hop_indices[ci];
            c.portal_ids.reserve(hops.size());
            for (int hid : hops) c.portal_ids.push_back(old_to_new[static_cast<std::size_t>(all_hops[static_cast<std::size_t>(hid)].portal_id)]);

            // Chain: pad_a (leaf_a) -> portal_0 -> ... -> portal_{k-1} -> pad_b (leaf_b).
            int cur_leaf = c.leaf_a;
            RndTerminal cur_term{RndTerminal::Kind::Pad, c.pad_a, -1, -1,
                                 board.pads[static_cast<std::size_t>(c.pad_a)].pos};
            for (std::size_t h = 0; h < c.portal_ids.size(); ++h) {
                const RndPortal& p = out.portals[static_cast<std::size_t>(c.portal_ids[h])];
                RndTerminal next_term{RndTerminal::Kind::Portal, -1, p.id, p.layer, p.pos};
                RndFragment f;
                f.id = static_cast<int>(out.fragments.size());
                f.net = c.net;
                f.net_name = c.net_name;
                f.conn_id = c.id;
                f.leaf_id = cur_leaf;
                f.is_local_net = false;
                f.start = cur_term;
                f.end = next_term;
                c.fragment_ids.push_back(f.id);
                out.subproblems[static_cast<std::size_t>(f.leaf_id)].fragment_ids.push_back(f.id);
                out.fragments.push_back(std::move(f));

                cur_leaf = (cur_leaf == p.left_leaf) ? p.right_leaf : p.left_leaf;
                cur_term = next_term;
            }
            // Final fragment into pad_b.
            RndFragment last_f;
            last_f.id = static_cast<int>(out.fragments.size());
            last_f.net = c.net;
            last_f.net_name = c.net_name;
            last_f.conn_id = c.id;
            last_f.leaf_id = c.leaf_b;
            last_f.is_local_net = false;
            last_f.start = cur_term;
            last_f.end = {RndTerminal::Kind::Pad, c.pad_b, -1, -1, board.pads[static_cast<std::size_t>(c.pad_b)].pos};
            c.fragment_ids.push_back(last_f.id);
            out.subproblems[static_cast<std::size_t>(last_f.leaf_id)].fragment_ids.push_back(last_f.id);
            out.fragments.push_back(std::move(last_f));
        } else {
            out.node_direct_conns[static_cast<std::size_t>(c.lca_node)].push_back(c.id);
        }
    }

    out.nets = std::move(net_classes);
    out.connections = std::move(conns);

    // Populate telemetry stats.
    auto& st = out.stats;
    st.activated = true;
    st.leaf_count = out.tree.leaf_count;
    st.tree_depth = out.tree.max_depth_reached;
    st.local_nets = 0;
    st.spanning_nets = 0;
    for (const auto& nc : out.nets) {
        if (nc.leaf_local)
            ++st.local_nets;
        else
            ++st.spanning_nets;
    }
    st.local_connections = 0;
    st.split_connections = 0;
    st.fallback_direct_connections = 0;
    for (const auto& c : out.connections) {
        if (c.kind == RndConnKind::LeafLocal)
            ++st.local_connections;
        else if (c.kind == RndConnKind::PortalSplit)
            ++st.split_connections;
        else
            ++st.fallback_direct_connections;
    }
    st.portals_allocated = static_cast<int>(out.portals.size());
    st.fragments_total = static_cast<int>(out.fragments.size());
    st.seam_inversions = seam_inversions;
    st.fragments_per_leaf.reserve(out.subproblems.size());
    int min_lf = std::numeric_limits<int>::max();
    int max_lf = 0;
    for (const auto& sp : out.subproblems) {
        const int cnt = static_cast<int>(sp.fragment_ids.size());
        st.fragments_per_leaf.push_back(cnt);
        min_lf = std::min(min_lf, cnt);
        max_lf = std::max(max_lf, cnt);
    }
    st.min_leaf_fragments = out.subproblems.empty() ? 0 : min_lf;
    st.max_leaf_fragments = max_lf;
    if (st.fragments_total > 0 && st.leaf_count > 0) {
        const double mean = static_cast<double>(st.fragments_total) / static_cast<double>(st.leaf_count);
        st.balance_ratio = static_cast<double>(st.max_leaf_fragments) / mean;
    } else {
        st.balance_ratio = 1.0;
    }

    return out;
}

bool verify_rnd_portals(const Board& board, const RndDecomposition& decomp, const RouterOptions& router_opt,
                        std::vector<std::string>* errors) {
    auto record = [&](const std::string& msg) {
        if (errors) errors->push_back(msg);
    };
    bool ok = true;
    const RouterOptions opt_m = detail::with_margin(router_opt);
    const detail::StaticChecker checker(board, opt_m);
    const double upu = board.units_per_um();

    for (const auto& p : decomp.portals) {
        if (p.layer < 0 || p.layer >= static_cast<int>(board.layers.size()) ||
            board.layers[static_cast<std::size_t>(p.layer)].power) {
            record("portal " + std::to_string(p.id) + " on invalid or power layer " + std::to_string(p.layer));
            ok = false;
            continue;
        }
        if (p.seam_node < 0 || p.seam_node >= static_cast<int>(decomp.tree.nodes.size())) {
            record("portal " + std::to_string(p.id) + " has invalid seam_node " + std::to_string(p.seam_node));
            ok = false;
            continue;
        }
        const auto& seam = decomp.tree.nodes[static_cast<std::size_t>(p.seam_node)];
        const double on_seam = (seam.cut_axis == RndCutAxis::Vertical) ? p.pos.x : p.pos.y;
        if (std::abs(on_seam - seam.cut_coord) > 1e-3) {
            record("portal " + std::to_string(p.id) + " does not lie on seam cut_coord");
            ok = false;
        }
        const Vec2 snapped{snap_to_dsn(p.pos.x, upu), snap_to_dsn(p.pos.y, upu)};
        if (norm(snapped - p.pos) > kClearanceGuardUm) {
            record("portal " + std::to_string(p.id) + " is not representable in DSN resolution units");
            ok = false;
        }
        if (p.conn_id >= 0 && p.conn_id < static_cast<int>(decomp.connections.size())) {
            const auto& conn = decomp.connections[static_cast<std::size_t>(p.conn_id)];
            std::vector<int> allowed;
            bool can_switch = false;
            compute_conn_layer_constraints(board, conn.net, conn.pad_a, conn.pad_b, allowed, can_switch);
            if (!std::binary_search(allowed.begin(), allowed.end(), p.layer)) {
                record("portal " + std::to_string(p.id) + " (" + p.net_name + ") on unreachable layer " +
                       std::to_string(p.layer));
                ok = false;
            }
        }
        const Shape cap = make_portal_capsule(p.pos, p.cut_axis, p.width, p.stub_um);
        std::vector<Violation> vs;
        checker.check(p.net, p.layer, false, cap, 0.0, vs);
        if (!vs.empty()) {
            record("portal " + std::to_string(p.id) + " (" + p.net_name + ") static violation: " + vs[0].what);
            ok = false;
        }
    }

    // Exact pairwise capsule clearance check across all portals sharing a layer (handles both
    // same-seam parallel portals and perpendicular seam portals meeting near a corner).
    for (std::size_t i = 0; i < decomp.portals.size(); ++i) {
        const auto& a = decomp.portals[i];
        const Shape cap_a = make_portal_capsule(a.pos, a.cut_axis, a.width, a.stub_um);
        for (std::size_t j = i + 1; j < decomp.portals.size(); ++j) {
            const auto& b = decomp.portals[j];
            if (a.layer != b.layer) continue;
            const Shape cap_b = make_portal_capsule(b.pos, b.cut_axis, b.width, b.stub_um);
            const double need_gap = std::max(a.clearance, b.clearance);
            const double gap = dist_shape_shape(cap_a, cap_b);
            if (gap < need_gap - kClearanceGuardUm || gap <= kZeroGap) {
                std::ostringstream ss;
                ss << "portal clearance violation between portal " << a.id << " (" << a.net_name << ") and portal "
                   << b.id << " (" << b.net_name << ") on layer " << a.layer << ": capsule gap " << gap << " um < "
                   << need_gap << " um";
                record(ss.str());
                ok = false;
            }
        }
    }
    return ok;
}

RndStitchResult stitch_rnd_fragments(const Board& board, const RndDecomposition& decomp,
                                     const std::vector<RndFragmentRoute>& fragment_routes,
                                     const std::vector<RndDirectRoute>& direct_routes) {
    RndStitchResult out;
    out.route_result.nets.resize(board.nets.size());

    // Index routes by canonical ID so stitch output is independent of submission order.
    std::vector<const RndFragmentRoute*> frag_map(decomp.fragments.size(), nullptr);
    for (const auto& fr : fragment_routes) {
        if (fr.fragment_id >= 0 && fr.fragment_id < static_cast<int>(frag_map.size()))
            frag_map[static_cast<std::size_t>(fr.fragment_id)] = &fr;
    }
    std::vector<const RndDirectRoute*> direct_map(decomp.connections.size(), nullptr);
    for (const auto& dr : direct_routes) {
        if (dr.conn_id >= 0 && dr.conn_id < static_cast<int>(direct_map.size()))
            direct_map[static_cast<std::size_t>(dr.conn_id)] = &dr;
    }

    std::vector<std::vector<RoutedWire>> net_wires(board.nets.size());
    std::vector<std::vector<RoutedVia>> net_vias(board.nets.size());

    auto append_copper = [&](int net_idx, const std::vector<RoutedWire>& wires, const std::vector<RoutedVia>& vias) {
        if (net_idx < 0 || net_idx >= static_cast<int>(board.nets.size())) return;
        auto& nw = net_wires[static_cast<std::size_t>(net_idx)];
        auto& nv = net_vias[static_cast<std::size_t>(net_idx)];
        nw.insert(nw.end(), wires.begin(), wires.end());
        nv.insert(nv.end(), vias.begin(), vias.end());
    };

    for (const auto& conn : decomp.connections) {
        if (conn.kind == RndConnKind::LeafLocal) {
            if (conn.fragment_ids.empty()) continue;
            const RndFragmentRoute* fr = frag_map[static_cast<std::size_t>(conn.fragment_ids[0])];
            if (fr && fr->routed) {
                append_copper(conn.net, fr->wires, fr->vias);
                ++out.fragments_merged;
            }
        } else if (conn.kind == RndConnKind::DirectCrossRegion) {
            const RndDirectRoute* dr = direct_map[static_cast<std::size_t>(conn.id)];
            if (dr && dr->routed) append_copper(conn.net, dr->wires, dr->vias);
        } else {
            // PortalSplit: merge only if every fragment in the chain routed and reached its portal(s).
            bool chain_ok = !conn.fragment_ids.empty();
            int routed_in_chain = 0;
            for (int fid : conn.fragment_ids) {
                const RndFragment& frag = decomp.fragments[static_cast<std::size_t>(fid)];
                const RndFragmentRoute* fr = frag_map[static_cast<std::size_t>(fid)];
                if (!fr || !fr->routed) {
                    chain_ok = false;
                    continue;
                }
                ++routed_in_chain;
                if (frag.start.kind == RndTerminal::Kind::Portal &&
                    !fragment_reaches_portal(board, *fr, decomp.portals[static_cast<std::size_t>(frag.start.portal_id)])) {
                    chain_ok = false;
                }
                if (frag.end.kind == RndTerminal::Kind::Portal &&
                    !fragment_reaches_portal(board, *fr, decomp.portals[static_cast<std::size_t>(frag.end.portal_id)])) {
                    chain_ok = false;
                }
            }
            if (chain_ok) {
                for (int fid : conn.fragment_ids) {
                    const RndFragmentRoute* fr = frag_map[static_cast<std::size_t>(fid)];
                    append_copper(conn.net, fr->wires, fr->vias);
                    ++out.fragments_merged;
                }
                out.portals_stitched += static_cast<int>(conn.portal_ids.size());
            } else if (routed_in_chain > 0) {
                // Drop partial portal-chain fragments so zero dangling stubs remain at any portal.
                out.dangling_stubs_removed += routed_in_chain;
                ++out.incomplete_portal_chains_dropped;
            }
        }
    }

    // Per-net polyline stitching, via deduplication, canonical ordering, and connectivity scoring.
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        if (ni < decomp.skipped_nets.size() && decomp.skipped_nets[ni] != 0u) {
            ++out.route_result.nets_skipped;
            continue;
        }
        NetRoute& nr = out.route_result.nets[ni];

        // 1. Clean individual wires and drop degenerate zero-length wires.
        std::vector<RoutedWire> wires;
        wires.reserve(net_wires[ni].size());
        for (auto& w : net_wires[ni]) {
            simplify_polyline(w.pts);
            if (w.pts.size() < 2) {
                if (!w.pts.empty()) ++out.dangling_stubs_removed;
                continue;
            }
            if (vec2_less(w.pts.back(), w.pts.front())) std::reverse(w.pts.begin(), w.pts.end());
            wires.push_back(std::move(w));
        }

        // Canonical sort before pairwise stitching so merge order is deterministic.
        auto wire_less = [](const RoutedWire& a, const RoutedWire& b) {
            if (a.layer != b.layer) return a.layer < b.layer;
            if (a.width != b.width) return a.width < b.width;
            if (a.pts.front().x != b.pts.front().x) return a.pts.front().x < b.pts.front().x;
            if (a.pts.front().y != b.pts.front().y) return a.pts.front().y < b.pts.front().y;
            if (a.pts.back().x != b.pts.back().x) return a.pts.back().x < b.pts.back().x;
            if (a.pts.back().y != b.pts.back().y) return a.pts.back().y < b.pts.back().y;
            return a.pts.size() < b.pts.size();
        };
        std::sort(wires.begin(), wires.end(), wire_less);

        // 2. Iteratively stitch polylines meeting at shared endpoints (including portal seams).
        std::vector<RoutedWire> stitched;
        for (const auto& w : wires) {
            stitched.push_back(w);
            bool merged = true;
            while (merged && stitched.size() >= 2) {
                merged = false;
                for (std::size_t i = 0; i + 1 < stitched.size(); ++i) {
                    if (stitch_wire_pair(stitched[i], stitched.back())) {
                        stitched.pop_back();
                        // Re-check whether stitched[i] now connects to another existing chain.
                        RoutedWire updated = std::move(stitched[i]);
                        stitched.erase(stitched.begin() + static_cast<std::ptrdiff_t>(i));
                        if (updated.pts.size() >= 2) stitched.push_back(std::move(updated));
                        merged = true;
                        break;
                    }
                }
            }
        }
        for (auto& w : stitched) {
            if (vec2_less(w.pts.back(), w.pts.front())) std::reverse(w.pts.begin(), w.pts.end());
        }
        std::sort(stitched.begin(), stitched.end(), wire_less);
        nr.wires = std::move(stitched);

        // 3. Sort and deduplicate identical co-located same-net vias only (never discard distinct
        //    overlapping vias whose tracks might not reach the retained via).
        auto& vias = net_vias[ni];
        auto via_span_width = [&](int padstack) {
            if (padstack < 0 || padstack >= static_cast<int>(board.vias.size())) return 0;
            const auto& vp = board.vias[static_cast<std::size_t>(padstack)];
            return std::abs(vp.bot - vp.top) + 1;
        };
        auto via_diam = [&](int padstack) {
            if (padstack < 0 || padstack >= static_cast<int>(board.vias.size())) return 0.0;
            return board.vias[static_cast<std::size_t>(padstack)].diameter;
        };
        std::sort(vias.begin(), vias.end(), [&](const RoutedVia& a, const RoutedVia& b) {
            if (a.pos.x != b.pos.x) return a.pos.x < b.pos.x;
            if (a.pos.y != b.pos.y) return a.pos.y < b.pos.y;
            const int sa = via_span_width(a.padstack), sb = via_span_width(b.padstack);
            if (sa != sb) return sa > sb;
            const double da = via_diam(a.padstack), db = via_diam(b.padstack);
            if (da != db) return da > db;
            return a.padstack < b.padstack;
        });
        std::vector<RoutedVia> uniq_vias;
        uniq_vias.reserve(vias.size());
        for (const auto& v : vias) {
            bool dup = false;
            for (const auto& k : uniq_vias) {
                if (norm(v.pos - k.pos) > 1e-3) continue;
                if (v.padstack == k.padstack) {
                    dup = true;
                    break;
                }
                if (v.padstack >= 0 && v.padstack < static_cast<int>(board.vias.size()) &&
                    k.padstack >= 0 && k.padstack < static_cast<int>(board.vias.size())) {
                    const auto& vp = board.vias[static_cast<std::size_t>(v.padstack)];
                    const auto& kp = board.vias[static_cast<std::size_t>(k.padstack)];
                    const int v_lo = std::min(vp.top, vp.bot), v_hi = std::max(vp.top, vp.bot);
                    const int k_lo = std::min(kp.top, kp.bot), k_hi = std::max(kp.top, kp.bot);
                    if (k_lo <= v_lo && k_hi >= v_hi && kp.diameter >= vp.diameter - kZeroGap) {
                        dup = true;
                        break;
                    }
                }
            }
            if (dup)
                ++out.duplicate_vias_removed;
            else
                uniq_vias.push_back(v);
        }
        nr.vias = std::move(uniq_vias);

        // 4. Exact copper connectivity accounting (including retained fixed copper and via spans).
        int conns = 0, off_board = 0, existing = 0;
        const int routed =
            count_routed_connections_exact(board, static_cast<int>(ni), nr, out.route_result, conns, off_board, existing);
        nr.connections = conns;
        nr.connections_routed = routed;
        nr.connections_off_board = off_board;
        nr.connections_existing = existing;
        if (conns > 0) {
            ++out.route_result.nets_to_route;
            out.route_result.connections += conns;
            out.route_result.connections_routed += routed;
            out.route_result.connections_existing += existing;
            if (nr.complete()) ++out.route_result.nets_complete;
        }
        out.route_result.connections_off_board += off_board;
    }

    return out;
}

}  // namespace kr
