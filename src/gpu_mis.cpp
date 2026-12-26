// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_mis.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>

#include "kr/geometry.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"
#ifdef KR_ENABLE_GPU_MIS_HIP
#include "gpu_mis_hip.hpp"
#endif

namespace kr {
namespace {

std::int64_t sat_add_i64(std::int64_t a, std::int64_t b) {
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    if (b > 0 && a > kMax - b) return kMax;
    if (b < 0 && a < kMin - b) return kMin;
    return a + b;
}

std::int64_t sat_mul_i64(std::int64_t a, std::int64_t b) {
    if (a == 0 || b == 0) return 0;
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    const bool neg = (a < 0) != (b < 0);
    const std::uint64_t ua =
        a < 0 ? (0ULL - static_cast<std::uint64_t>(a)) : static_cast<std::uint64_t>(a);
    const std::uint64_t ub =
        b < 0 ? (0ULL - static_cast<std::uint64_t>(b)) : static_cast<std::uint64_t>(b);
    const std::uint64_t limit =
        neg ? (static_cast<std::uint64_t>(kMax) + 1ULL) : static_cast<std::uint64_t>(kMax);
    if (ua > limit / ub) return neg ? kMin : kMax;
    const std::uint64_t prod = ua * ub;
    if (neg) {
        if (prod == limit) return kMin;
        return -static_cast<std::int64_t>(prod);
    }
    return static_cast<std::int64_t>(prod);
}

std::int64_t quantize_raw_score(double raw, double scale, std::int64_t fallback,
                                int& non_finite_count) {
    if (!std::isfinite(raw)) {
        ++non_finite_count;
        return fallback;
    }
    const double eff_scale = (std::isfinite(scale) && scale > 0.0) ? scale : 1000.0;
    const double scaled = raw * eff_scale;
    constexpr double kMaxDoubleI64 = 9.0e18;
    if (!std::isfinite(scaled)) {
        return std::signbit(scaled) ? std::numeric_limits<std::int64_t>::min()
                                    : std::numeric_limits<std::int64_t>::max();
    }
    if (scaled >= kMaxDoubleI64) {
        return std::numeric_limits<std::int64_t>::max();
    }
    if (scaled <= -kMaxDoubleI64) {
        return std::numeric_limits<std::int64_t>::min();
    }
    const double norm_zero = (scaled == 0.0) ? 0.0 : scaled;
    return static_cast<std::int64_t>(std::llround(norm_zero));
}

struct CanonicalGraph {
    int n = 0;
    std::vector<int> canon_to_orig;
    std::vector<int> orig_to_canon;
    std::vector<CandidateKey> keys;
    std::vector<std::vector<int>> adj;
    int edge_count = 0;
};

CanonicalGraph canonicalize_graph(const MisConflictGraph& graph) {
    CanonicalGraph cg;
    cg.n = static_cast<int>(graph.keys.size());
    cg.canon_to_orig.resize(static_cast<std::size_t>(cg.n));
    std::iota(cg.canon_to_orig.begin(), cg.canon_to_orig.end(), 0);
    std::sort(cg.canon_to_orig.begin(), cg.canon_to_orig.end(), [&](int a, int b) {
        if (graph.keys[static_cast<std::size_t>(a)] != graph.keys[static_cast<std::size_t>(b)]) {
            return graph.keys[static_cast<std::size_t>(a)] < graph.keys[static_cast<std::size_t>(b)];
        }
        return a < b;
    });

    cg.orig_to_canon.assign(static_cast<std::size_t>(cg.n), -1);
    cg.keys.resize(static_cast<std::size_t>(cg.n));
    for (int c = 0; c < cg.n; ++c) {
        const int orig = cg.canon_to_orig[static_cast<std::size_t>(c)];
        cg.orig_to_canon[static_cast<std::size_t>(orig)] = c;
        cg.keys[static_cast<std::size_t>(c)] = graph.keys[static_cast<std::size_t>(orig)];
    }

    cg.adj.resize(static_cast<std::size_t>(cg.n));
    for (const auto& [u, v] : graph.edges) {
        if (u < 0 || u >= cg.n || v < 0 || v >= cg.n || u == v) continue;
        const int cu = cg.orig_to_canon[static_cast<std::size_t>(u)];
        const int cv = cg.orig_to_canon[static_cast<std::size_t>(v)];
        if (cu == cv) continue;
        cg.adj[static_cast<std::size_t>(cu)].push_back(cv);
        cg.adj[static_cast<std::size_t>(cv)].push_back(cu);
    }

    long long deg_sum = 0;
    for (auto& nbrs : cg.adj) {
        std::sort(nbrs.begin(), nbrs.end());
        nbrs.erase(std::unique(nbrs.begin(), nbrs.end()), nbrs.end());
        deg_sum += static_cast<long long>(nbrs.size());
    }
    cg.edge_count = static_cast<int>(deg_sum / 2);
    return cg;
}

int clamp_tdr_limit_ms(int requested_ms) {
    if (requested_ms < 1) return 1;
    if (requested_ms > kWddmTdrHardLimitMs) return kWddmTdrHardLimitMs;
    return requested_ms;
}

int estimate_chunk_ms(int cand_count, int edge_count, const TdrChunkConfig& cfg) {
    const std::int64_t ns_cand = std::max<std::int64_t>(0, cfg.estimated_ns_per_candidate);
    const std::int64_t ns_edge = std::max<std::int64_t>(0, cfg.estimated_ns_per_edge);
    const std::int64_t total_ns = sat_add_i64(sat_mul_i64(cand_count, ns_cand),
                                              sat_mul_i64(edge_count, ns_edge));
    if (total_ns <= 0) return 0;
    const std::int64_t ms = sat_add_i64(total_ns, 999'999) / 1'000'000;
    if (ms > std::numeric_limits<int>::max()) return std::numeric_limits<int>::max();
    return static_cast<int>(ms);
}

std::vector<DispatchChunk> build_chunks_from_canonical(const CanonicalGraph& cg,
                                                       const TdrChunkConfig& cfg) {
    std::vector<DispatchChunk> chunks;
    if (cg.n == 0) return chunks;

    const int max_cands = std::max(1, cfg.max_chunk_candidates);
    const int max_edges = std::max(1, cfg.max_chunk_edges);
    const int tdr_ms = clamp_tdr_limit_ms(cfg.tdr_limit_ms);

    std::vector<int> chunk_id_of(static_cast<std::size_t>(cg.n), -1);
    DispatchChunk cur;
    cur.chunk_index = 0;

    auto finalize_chunk = [&]() {
        if (cur.candidate_indices.empty()) return;
        const int cid = cur.chunk_index;
        int internal_twice = 0;
        for (int orig : cur.candidate_indices) {
            const int cu = cg.orig_to_canon[static_cast<std::size_t>(orig)];
            for (int cv : cg.adj[static_cast<std::size_t>(cu)]) {
                if (chunk_id_of[static_cast<std::size_t>(cv)] == cid) ++internal_twice;
            }
        }
        cur.internal_edge_count = internal_twice / 2;
        cur.estimated_ms = estimate_chunk_ms(static_cast<int>(cur.candidate_indices.size()),
                                             cur.incident_edge_count, cfg);
        chunks.push_back(std::move(cur));
        cur = DispatchChunk{};
        cur.chunk_index = static_cast<int>(chunks.size());
    };

    for (int cu = 0; cu < cg.n; ++cu) {
        const int deg = static_cast<int>(cg.adj[static_cast<std::size_t>(cu)].size());
        const int next_cands = static_cast<int>(cur.candidate_indices.size()) + 1;
        const int next_edges = cur.incident_edge_count + deg;
        const int next_ms = estimate_chunk_ms(next_cands, next_edges, cfg);
        const bool overflows = !cur.candidate_indices.empty() &&
                               (next_cands > max_cands || next_edges > max_edges || next_ms > tdr_ms);
        if (overflows) finalize_chunk();

        chunk_id_of[static_cast<std::size_t>(cu)] = cur.chunk_index;
        cur.candidate_indices.push_back(cg.canon_to_orig[static_cast<std::size_t>(cu)]);
        cur.incident_edge_count += deg;
    }
    finalize_chunk();
    return chunks;
}

std::uint64_t hash_selection(const std::vector<CandidateKey>& keys) {
    std::uint64_t h = 14695981039346656037ULL;  // FNV-1a 64-bit offset basis
    auto mix = [&](std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (i * 8)) & 0xFFULL;
            h *= 1099511628211ULL;
        }
    };
    mix(static_cast<std::uint64_t>(keys.size()));
    for (const auto& k : keys) {
        mix(static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.net_id)));
        mix(static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.cand_id)));
    }
    return h;
}

double quantize_ses_um(double um, double upu) {
    if (!std::isfinite(um) || !std::isfinite(upu) || upu <= 0.0) return um;
    constexpr double kMaxSafe = 4.0e15;
    if (std::abs(um * upu) >= kMaxSafe) return um;
    return static_cast<double>(std::llround(um * upu)) / upu;
}

// Quantize wire widths, wire points, and via positions to exact SES resolution ticks
// (matching src/ses_writer.cpp) while preserving non-finite values so validation rejects them.
NetRoute quantize_route_to_ses(const Board& board, const NetRoute& route) {
    const double upu = board.units_per_um();
    if (!std::isfinite(upu) || upu <= 0.0) return route;
    NetRoute q = route;
    for (auto& w : q.wires) {
        w.width = quantize_ses_um(w.width, upu);
        for (auto& p : w.pts) {
            p.x = quantize_ses_um(p.x, upu);
            p.y = quantize_ses_um(p.y, upu);
        }
    }
    for (auto& v : q.vias) {
        v.pos.x = quantize_ses_um(v.pos.x, upu);
        v.pos.y = quantize_ses_um(v.pos.y, upu);
    }
    return q;
}

void effective_micro_limits(const Board& b, int net, LayerSpan sa, LayerSpan sb,
                            bool& allow_stack, int& max_stack, double& min_stagger) {
    const int nl = static_cast<int>(b.layers.size());
    const std::string nc =
        (net >= 0 && static_cast<std::size_t>(net) < b.nets.size())
            ? b.nets[static_cast<std::size_t>(net)].class_name
            : std::string{};
    const DrillPairRule* ra = match_drill_pair(b.via_span_rules, ViaKind::Micro, sa, nc, nl);
    const DrillPairRule* rb = match_drill_pair(b.via_span_rules, ViaKind::Micro, sb, nc, nl);
    allow_stack = b.via_span_rules.allow_stacked_microvias;
    max_stack = b.via_span_rules.max_stacked_microvias;
    min_stagger = b.via_span_rules.min_stagger_um;
    for (const DrillPairRule* r : {ra, rb}) {
        if (!r) continue;
        allow_stack = allow_stack && r->allow_stacked;
        max_stack = std::min(max_stack, r->max_stacked_microvias);
        min_stagger = std::max(min_stagger, r->min_stagger_um);
    }
}

struct CandidateGeometry {
    struct Item {
        LayerSpan span{-1, -1};
        bool via = false;
        ViaKind kind = ViaKind::Through;
        Shape shape;
        double drill = 0.0;
    };
    int net_id = -1;
    std::vector<Item> items;
    Box bbox;
    double routed_clearance = 0.0;
    double max_drill = 0.0;
    double max_via_radius = 0.0;
};

CandidateGeometry extract_candidate_geometry(const Board& board, const MisCandidateRoute& cand,
                                             const RouterOptions& opt) {
    CandidateGeometry geom;
    geom.net_id = cand.key.net_id;
    geom.routed_clearance = detail::routed_clearance(board, cand.key.net_id, opt);
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    const double upu = board.units_per_um();
    // Build conflict geometry from the same SES-quantized routes and via diameters used by
    // commit_advisory_mis() and write_ses(), so rounding never introduces post-MIS conflicts.
    const NetRoute qroute = quantize_route_to_ses(board, cand.route);
    for (const auto& w : qroute.wires) {
        const double radius = std::max(0.0, w.width * 0.5);
        const LayerSpan wsp{w.layer, w.layer};
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            Shape s = Shape::capsule(w.pts[k], w.pts[k + 1], radius);
            geom.bbox.add(s.bbox());
            geom.items.push_back({wsp, false, ViaKind::Through, std::move(s), 0.0});
        }
    }
    for (const auto& v : qroute.vias) {
        if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) continue;
        const auto& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        // Use verifier's raw via span (before backdrill subtraction) for clearance conflict
        // geometry, matching src/verify.cpp:241-242.
        const LayerSpan raw_sp = resolve_via_span(vp, nl);
        const LayerSpan vsp = raw_sp.valid(nl) ? raw_sp : all_layers;
        const double qdia = quantize_ses_um(vp.diameter, upu);
        const double vr = std::max(0.0, qdia * 0.5);
        Shape s = Shape::circle(v.pos, vr);
        geom.bbox.add(s.bbox());
        geom.max_drill = std::max(geom.max_drill, vp.drill);
        geom.max_via_radius = std::max(geom.max_via_radius, vr);
        geom.items.push_back({vsp, true, vp.kind, std::move(s), vp.drill});
    }
    return geom;
}

bool boxes_overlap_within(const Box& a, const Box& b, double pad) {
    return a.x0 - pad <= b.x1 && b.x0 - pad <= a.x1 && a.y0 - pad <= b.y1 && b.y0 - pad <= a.y1;
}

struct ClaimableMaskInfo {
    std::size_t keepout_index = 0;
    int layer = -1;
    double reach = 0.0;
    double via_reach = 0.0;
    Box inflated_bbox;
};

std::vector<ClaimableMaskInfo> collect_claimable_masks(const Board& board,
                                                       const RouterOptions& opt) {
    std::vector<ClaimableMaskInfo> masks;
    for (std::size_t ki = 0; ki < board.keepouts.size(); ++ki) {
        const Keepout& ko = board.keepouts[ki];
        if (ko.kind != Keepout::Kind::Mask || !ko.claimable) continue;
        ClaimableMaskInfo info;
        info.keepout_index = ki;
        info.layer = ko.layer;
        info.reach = std::max(0.0, ko.clearance) + opt.clearance_margin_um;
        info.via_reach = std::max(info.reach, ko.via_clearance + opt.clearance_margin_um);
        info.inflated_bbox = ko.shape.bbox().inflated(info.via_reach + 1.0);
        masks.push_back(info);
    }
    return masks;
}

bool geom_touches_claimable_mask(const Board& board, const CandidateGeometry& g,
                                 const ClaimableMaskInfo& m) {
    if (g.items.empty() || !boxes_overlap_within(g.bbox, m.inflated_bbox, 0.0)) return false;
    const Keepout& ko = board.keepouts[m.keepout_index];
    for (const auto& it : g.items) {
        if (m.layer >= 0 && !via_touches_layer(it.span, m.layer)) continue;
        if (!boxes_overlap_within(it.shape.bbox(), m.inflated_bbox, 0.0)) continue;
        const double need = it.via ? m.via_reach : m.reach;
        const double d = dist_shape_shape(it.shape, ko.shape);
        if (d < need - 1e-3 || d <= kZeroGap) return true;
    }
    return false;
}

bool shares_sorted_mask(const std::vector<std::size_t>& a, const std::vector<std::size_t>& b) {
    std::size_t ia = 0;
    std::size_t ib = 0;
    while (ia < a.size() && ib < b.size()) {
        if (a[ia] == b[ib]) return true;
        if (a[ia] < b[ib]) {
            ++ia;
        } else {
            ++ib;
        }
    }
    return false;
}

bool geometries_conflict(const Board& board, const CandidateGeometry& a,
                         const CandidateGeometry& b, const RouterOptions& opt, bool same_net) {
    if (a.items.empty() || b.items.empty()) return false;
    const double align_tol = std::max(1e-3, board.via_span_rules.stack_alignment_tol_um);
    double max_stagger = board.via_span_rules.min_stagger_um;
    for (const auto& dp : board.via_span_rules.drill_pairs) {
        max_stagger = std::max(max_stagger, dp.min_stagger_um);
    }
    const double copper_need = std::max(a.routed_clearance, b.routed_clearance);
    const double hole_need =
        std::max({copper_need,
                  opt.hole_clearance_um + std::max(a.max_drill, b.max_drill) * 0.5 +
                      opt.clearance_margin_um,
                  opt.hole_gap(same_net) + (a.max_drill + b.max_drill) * 0.5 +
                      opt.clearance_margin_um,
                  a.max_via_radius + b.max_via_radius,
                  max_stagger});

    const Box qa = a.bbox.inflated(hole_need + 1.0);
    if (qa.x1 < b.bbox.x0 || b.bbox.x1 < qa.x0 || qa.y1 < b.bbox.y0 || b.bbox.y1 < qa.y0) {
        return false;
    }

    for (const auto& ia : a.items) {
        for (const auto& ib : b.items) {
            if (!spans_overlap(ia.span, ib.span)) continue;
            // Match src/verify.cpp:398-418: same-net adjacent micro-vias follow stack/stagger
            // rules before ordinary hole-to-hole / overlapping-via checks.
            if (same_net && ia.via && ib.via && ia.kind == ViaKind::Micro &&
                ib.kind == ViaKind::Micro && spans_adjacent(ia.span, ib.span)) {
                bool allow_stack = true;
                int max_stack = 2;
                double min_stagger = 0.0;
                effective_micro_limits(board, a.net_id, ia.span, ib.span, allow_stack, max_stack,
                                       min_stagger);
                const double dist = norm(ia.shape.a - ib.shape.a);
                if (dist <= align_tol) {
                    if (!allow_stack || max_stack < 2) return true;
                } else {
                    const double req =
                        min_stagger > 0.0
                            ? min_stagger
                            : std::max(ia.shape.r + ib.shape.r,
                                       (ia.drill + ib.drill) * 0.5 + opt.hole_gap(same_net));
                    if (dist < req - 1e-3) return true;
                }
                continue;
            }
            if (ia.via && ib.via && ia.drill > 0.0 && ib.drill > 0.0) {
                const double need_hh =
                    (ia.drill + ib.drill) * 0.5 + opt.hole_gap(same_net) + opt.clearance_margin_um;
                if (norm(ia.shape.a - ib.shape.a) < need_hh - 1e-3) return true;
            }
            if (same_net) {
                // Match src/verify.cpp:425-429: same-net wire contacts are legal, while
                // overlapping or too-close same-net vias are forbidden.
                if (ia.via && ib.via && norm(ia.shape.a - ib.shape.a) < ia.shape.r + ib.shape.r - 1e-3) {
                    return true;
                }
                continue;
            }
            auto hole_hit = [&](const CandidateGeometry::Item& v,
                                const CandidateGeometry::Item& other) {
                if (!v.via || v.drill <= 0.0) return false;
                const double need_hc =
                    v.drill * 0.5 + opt.hole_clearance_um + opt.clearance_margin_um;
                return dist_point_shape(v.shape.a, other.shape) < need_hc - 1e-3;
            };
            if (hole_hit(ia, ib) || hole_hit(ib, ia)) return true;
            const double d = dist_shape_shape(ia.shape, ib.shape);
            if (d < copper_need - 1e-3 || d <= kZeroGap) return true;
        }
    }
    return false;
}

struct NetWidthLimits {
    double nominal = 0.0;
    double neck_floor = 0.0;
    bool neckdown_allowed = false;
};

NetWidthLimits compute_net_width_limits(const Board& board, int net_id, const RouterOptions& opt) {
    const Net& net = board.nets[static_cast<std::size_t>(net_id)];
    const double base_w = (net.width > 0.0) ? net.width : board.default_width;
    NetWidthLimits lim;
    lim.nominal = std::max(base_w, net.min_width);
    if (opt.neckdown_um <= 0.0) {
        lim.neck_floor = lim.nominal;
        lim.neckdown_allowed = false;
        return lim;
    }
    double w_def = board.default_width;
    for (const auto& bn : board.nets) {
        if (bn.width > 0.0 && bn.width < w_def) w_def = bn.width;
    }
    lim.neck_floor = std::max(net.min_width, std::min(lim.nominal, w_def));
    lim.neckdown_allowed = lim.neck_floor + 1e-6 < lim.nominal;
    return lim;
}

// Estimate the router's octilinear grid exit step matching GridRouter::choose_grid()
// (src/router_grid.cpp:1649-1665) so bounded CPU-router neckdown boundary segments
// (src/router.cpp:606-607: narrow when either endpoint is in a pad neck zone) are accepted
// without permitting long sub-nominal trunks.
double neckdown_boundary_exit_um(const Board& board, const RouterOptions& opt) {
    double g = opt.grid_um;
    if (g <= 0.0) {
        double w_def = board.default_width;
        double c_def = std::max(board.default_clearance, opt.min_clearance_um);
        for (const auto& bn : board.nets) {
            if (bn.width > 0.0 && bn.width < w_def) w_def = bn.width;
            if (bn.clearance > 0.0 && bn.clearance < c_def) c_def = bn.clearance;
        }
        const double sx = detail::static_extra_margin(board, opt);
        g = std::max(10.0, (w_def + c_def + sx) * 0.25);
    }
    return g * 1.4142135623730951 + 1e-3;
}

// Match GridRouter::mark_neck_zone (src/router_search.cpp:3585-3601) and emit_wires()
// (src/router.cpp:606-607): a sub-nominal segment is legal when both endpoints lie inside
// the same pad's neckdown zone, OR when one endpoint lies inside the pad's neckdown zone
// and the other exits by at most one diagonal grid step (bounded boundary transition).
bool segment_in_pad_neck_zone(const Board& board, int net_id, int layer, Vec2 p0, Vec2 p1,
                              const RouterOptions& opt) {
    if (opt.neckdown_um <= 0.0) return false;
    const Net& net = board.nets[static_cast<std::size_t>(net_id)];
    const double pad_inflate = opt.neckdown_um + 1e-6;
    const double exit_step = neckdown_boundary_exit_um(board, opt);
    for (int pad_idx : net.pads) {
        if (pad_idx < 0 || pad_idx >= static_cast<int>(board.pads.size())) continue;
        const Pad& pad = board.pads[static_cast<std::size_t>(pad_idx)];
        Box bb;
        for (const auto& cs : pad.copper) {
            if (cs.layer == -1 || cs.layer == layer) bb.add(cs.shape.bbox());
        }
        if (bb.empty()) continue;
        const Box zone = bb.inflated(pad_inflate);
        const bool in0 = zone.contains(p0);
        const bool in1 = zone.contains(p1);
        if (in0 && in1) return true;
        if (in0 || in1) {
            const Box exit_zone = zone.inflated(exit_step);
            if (exit_zone.contains(in0 ? p1 : p0)) return true;
        }
    }
    return false;
}

struct PlaneRegion {
    int layer = -1;
    Shape shape;  // polygon with subtracted window holes
    bool planned = false;
};

Shape make_plane_shape(const std::vector<Vec2>& outline,
                       const std::vector<std::vector<Vec2>>& windows) {
    Shape s = Shape::polygon(outline);
    for (const auto& win : windows) {
        if (win.size() >= 3) s.holes.push_back(Shape::polygon(win));
    }
    return s;
}

struct NetConnectivitySummary {
    int required_connections = 0;
    int actual_routed = 0;
    int existing_connections = 0;
    int off_board_connections = 0;
    bool is_plane_fanout = false;
    bool fanout = false;
    std::vector<std::uint8_t> fanout_pads;
    bool not_selected = false;
    bool skipped_routable = false;
};

// Match GridRouter::plan_nets() selection predicate (src/router_grid.cpp:1518-1546).
bool net_is_selected(const Board& board, const RouterOptions& opt, int net_id) {
    const bool select = !opt.only_nets.empty() || !opt.only_parts.empty();
    if (!select) return true;
    const Net& n = board.nets[static_cast<std::size_t>(net_id)];
    auto named = [](const std::vector<std::string>& v, const std::string& s) {
        return std::find(v.begin(), v.end(), s) != v.end();
    };
    if (named(opt.only_nets, n.name) || named(opt.reroute_nets, n.name)) return true;
    for (int pi : n.pads) {
        if (pi < 0 || pi >= static_cast<int>(board.pads.size())) continue;
        if (named(opt.only_parts, board.pads[static_cast<std::size_t>(pi)].ref)) return true;
    }
    return false;
}

int compute_realized_connections(const Board& board, const RouteResult& state, int net_id,
                                 const NetRoute& cand_route,
                                 const std::vector<PlaneRegion>& net_planes,
                                 bool is_plane_fanout, const std::vector<int>& on_board_pads,
                                 const std::vector<int>& fanout_pad_slots) {
    if (is_plane_fanout) {
        if (fanout_pad_slots.empty()) return 0;
    } else {
        if (on_board_pads.size() < 2) return 0;
    }

    const double upu = board.units_per_um();
    auto qpt = [upu](Vec2 p) -> Vec2 { return {quantize_ses_um(p.x, upu), quantize_ses_um(p.y, upu)}; };

    struct ConnItem {
        LayerSpan span{-1, -1};
        Shape shape;
        int pad_slot = -1;
        bool touches_plane = false;
    };
    auto layer_span = [](int layer) {
        return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
    };

    auto copper_hits_plane = [&](const Shape& copper, LayerSpan span) {
        if (!is_plane_fanout) return false;
        for (const auto& pl : net_planes) {
            if (pl.shape.pts.size() < 3) continue;
            if (!via_touches_layer(span, pl.layer)) continue;
            if (dist_shape_shape(copper, pl.shape) <= kZeroGap) return true;
        }
        return false;
    };

    std::vector<ConnItem> items;
    for (std::size_t slot = 0; slot < on_board_pads.size(); ++slot) {
        const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[slot])];
        for (const auto& cs : pad.copper) {
            const LayerSpan sp = layer_span(cs.layer);
            items.push_back(
                {sp, cs.shape, static_cast<int>(slot), copper_hits_plane(cs.shape, sp)});
        }
    }

    // Use SES-serialized geometry for ALL routed and retained copper (wire widths/points,
    // via positions, and via padstack diameters), matching write_ses() and skipping
    // zero-length segments dropped by session importers (tools/session_copper.py:265-267).
    for (const auto& w : cand_route.wires) {
        const LayerSpan sp = layer_span(w.layer);
        const double qw = quantize_ses_um(w.width, upu);
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const Vec2 a = qpt(w.pts[k]);
            const Vec2 b = qpt(w.pts[k + 1]);
            if (norm(b - a) == 0.0) continue;
            Shape cap = Shape::capsule(a, b, qw * 0.5);
            const bool hits = copper_hits_plane(cap, sp);
            items.push_back({sp, std::move(cap), -1, hits});
        }
    }
    for (const auto& v : cand_route.vias) {
        if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan vspan = effective_via_span(board, vp);
        const double qdia = quantize_ses_um(vp.diameter, upu);
        Shape vc = Shape::circle(qpt(v.pos), qdia * 0.5);
        const bool hits = copper_hits_plane(vc, vspan);
        items.push_back({vspan, std::move(vc), -1, hits});
    }

    // Ignore unwritable 1-point fixed wires, matching src/ses_writer.cpp:70 and
    // tests/test_incremental.cpp:291-305, and quantize retained copper to SES ticks.
    auto add_fixed_wire = [&](const FixedWire& fw) {
        if (fw.net != net_id || fw.pts.size() < 2) return;
        const LayerSpan sp = layer_span(fw.layer);
        const double qw = quantize_ses_um(fw.width, upu);
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            const Vec2 a = qpt(fw.pts[k]);
            const Vec2 b = qpt(fw.pts[k + 1]);
            if (norm(b - a) == 0.0) continue;
            Shape cap = Shape::capsule(a, b, qw * 0.5);
            const bool hits = copper_hits_plane(cap, sp);
            items.push_back({sp, std::move(cap), -1, hits});
        }
    };
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) {
        if (i >= state.fixed_wire_removed.size() || !state.fixed_wire_removed[i]) {
            add_fixed_wire(board.fixed_wires[i]);
        }
    }
    for (const auto& part : state.fixed_wire_kept_parts) {
        add_fixed_wire(part.second);
    }
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) {
        const FixedVia& fv = board.fixed_vias[i];
        if (fv.net != net_id) continue;
        if (i < state.fixed_via_removed.size() && state.fixed_via_removed[i]) continue;
        if (fv.padstack < 0 || fv.padstack >= static_cast<int>(board.vias.size())) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
        const bool has_override =
            fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
        const LayerSpan vspan =
            has_override ? resolve_via_span(board, fv) : effective_via_span(board, vp);
        const double qdia = quantize_ses_um(vp.diameter, upu);
        Shape vc = Shape::circle(qpt(fv.pos), qdia * 0.5);
        const bool hits = copper_hits_plane(vc, vspan);
        items.push_back({vspan, std::move(vc), -1, hits});
    }

    const int plane_node = static_cast<int>(items.size());
    std::vector<int> parent(items.size() + 1);
    std::iota(parent.begin(), parent.end(), 0);
    auto find_root = [&](int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    };
    auto unite = [&](int a_idx, int b_idx) {
        const int ra = find_root(a_idx);
        const int rb = find_root(b_idx);
        if (ra != rb) parent[static_cast<std::size_t>(ra)] = rb;
    };

    std::vector<int> first_pad_item(on_board_pads.size(), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].touches_plane) unite(static_cast<int>(i), plane_node);
        const int slot = items[i].pad_slot;
        if (slot < 0) continue;
        if (first_pad_item[static_cast<std::size_t>(slot)] < 0) {
            first_pad_item[static_cast<std::size_t>(slot)] = static_cast<int>(i);
        } else {
            unite(static_cast<int>(i), first_pad_item[static_cast<std::size_t>(slot)]);
        }
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            if (!spans_overlap(items[i].span, items[j].span)) continue;
            if (dist_shape_shape(items[i].shape, items[j].shape) <= kZeroGap) {
                unite(static_cast<int>(i), static_cast<int>(j));
            }
        }
    }

    if (is_plane_fanout) {
        const int proot = find_root(plane_node);
        int connected_fanout = 0;
        for (int slot : fanout_pad_slots) {
            const int idx = first_pad_item[static_cast<std::size_t>(slot)];
            if (idx >= 0 && find_root(idx) == proot) ++connected_fanout;
        }
        return connected_fanout;
    }

    std::vector<int> roots;
    roots.reserve(on_board_pads.size());
    for (std::size_t slot = 0; slot < on_board_pads.size(); ++slot) {
        const int idx = first_pad_item[slot];
        if (idx >= 0) {
            roots.push_back(find_root(idx));
        } else {
            roots.push_back(-1 - static_cast<int>(slot));
        }
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    return static_cast<int>(on_board_pads.size()) - static_cast<int>(roots.size());
}

// Compute CPU-authoritative required, actual, existing, and off-board connections
// for `net_id` (covering standard multi-pad nets as well as skipped/planned plane
// nets including zero-fanout all-on-plane nets and single-pad plane drops).
NetConnectivitySummary analyze_net_connectivity(const Board& board, const RouterOptions& opt,
                                                const RouteResult& state, int net_id,
                                                const NetRoute& cand_route) {
    NetConnectivitySummary summary;
    const Net& net = board.nets[static_cast<std::size_t>(net_id)];

    if (!net_is_selected(board, opt, net_id)) {
        summary.not_selected = true;
        return summary;
    }

    std::vector<PlaneRegion> net_planes;
    bool has_planned_plane = false;
    for (const auto& pl : board.planes) {
        if (pl.net == net_id && pl.outline.size() >= 3) {
            net_planes.push_back({pl.layer, make_plane_shape(pl.outline, pl.windows), false});
        }
    }
    for (const auto& pz : state.power_planes.zones) {
        if (pz.net_name == net.name && pz.outline_dsn.size() >= 3) {
            const int li = board.layer_index(pz.layer_name);
            if (li >= 0) {
                net_planes.push_back({li, make_plane_shape(pz.outline_dsn, {}), true});
                has_planned_plane = true;
            }
        }
    }
    const bool net_skipped =
        std::find(opt.skip_nets.begin(), opt.skip_nets.end(), net.name) != opt.skip_nets.end();
    const bool is_plane_net = !net_planes.empty() && (net_skipped || has_planned_plane);
    const bool fanout_active =
        is_plane_net && (has_planned_plane || opt.plane_fanout_um > 0.0) && net.via >= 0;

    std::vector<int> on_board_pads;
    on_board_pads.reserve(net.pads.size());
    std::vector<int> fanout_pad_slots;
    std::vector<std::uint8_t> fanout_mask(net.pads.size(), 0);
    int valid_pad_count = 0;
    int off_board_fanout = 0;

    for (std::size_t k = 0; k < net.pads.size(); ++k) {
        const int pad_idx = net.pads[k];
        if (pad_idx < 0 || pad_idx >= static_cast<int>(board.pads.size())) continue;
        ++valid_pad_count;
        const Pad& pad = board.pads[static_cast<std::size_t>(pad_idx)];
        const bool on_board = (board.pad_place(pad) == PadPlace::OnBoard);

        if (is_plane_net) {
            // Derive on-plane status from physical pad-copper overlap with the plane
            // polygon (including subtracted window cutouts) for both DSN and planned planes.
            bool on_plane = false;
            for (const auto& pl : net_planes) {
                if (pl.shape.pts.size() < 3) continue;
                for (const auto& cs : pad.copper) {
                    if (cs.layer != -1 && cs.layer != pl.layer) continue;
                    if (dist_shape_shape(cs.shape, pl.shape) <= kZeroGap) {
                        on_plane = true;
                        break;
                    }
                }
                if (on_plane) break;
            }
            if (!on_board) {
                if (fanout_active && !on_plane && !pad.copper.empty()) ++off_board_fanout;
                continue;
            }
            const int slot = static_cast<int>(on_board_pads.size());
            on_board_pads.push_back(pad_idx);
            if (fanout_active && !on_plane && !pad.copper.empty()) {
                fanout_pad_slots.push_back(slot);
                fanout_mask[k] = 1;
            }
        } else {
            if (!on_board) continue;
            on_board_pads.push_back(pad_idx);
        }
    }

    if (net_skipped && on_board_pads.size() >= 2) {
        summary.skipped_routable = true;
    }

    if (is_plane_net) {
        // Preserve plane-fanout accounting even when every pad already lies on the plane
        // layers (fanout_pad_slots empty -> required_connections == 0, never pad_count - 1).
        summary.is_plane_fanout = true;
        summary.required_connections = fanout_active ? static_cast<int>(fanout_pad_slots.size()) : 0;
        summary.off_board_connections = off_board_fanout;
        if (summary.required_connections > 0) {
            summary.fanout = true;
            summary.fanout_pads = std::move(fanout_mask);
        }
    } else if (net_skipped) {
        summary.required_connections = 0;
        summary.off_board_connections = 0;
    } else {
        summary.required_connections =
            on_board_pads.size() >= 2 ? static_cast<int>(on_board_pads.size()) - 1 : 0;
        const int total_conns = valid_pad_count >= 2 ? valid_pad_count - 1 : 0;
        summary.off_board_connections = std::max(0, total_conns - summary.required_connections);
    }

    if (summary.required_connections == 0) return summary;

    summary.actual_routed = compute_realized_connections(
        board, state, net_id, cand_route, net_planes, summary.is_plane_fanout, on_board_pads,
        fanout_pad_slots);
    const NetRoute empty_route{};
    summary.existing_connections = compute_realized_connections(
        board, state, net_id, empty_route, net_planes, summary.is_plane_fanout, on_board_pads,
        fanout_pad_slots);
    return summary;
}

struct ViolationKey {
    int net_a = -1;
    int net_b = -1;
    std::int64_t x_nm = 0;
    std::int64_t y_nm = 0;
    std::string what;

    bool operator<(const ViolationKey& o) const {
        return std::tie(net_a, net_b, x_nm, y_nm, what) <
               std::tie(o.net_a, o.net_b, o.x_nm, o.y_nm, o.what);
    }
};

std::map<ViolationKey, int> count_violations(const std::vector<Violation>& viols) {
    std::map<ViolationKey, int> out;
    for (const auto& v : viols) {
        ViolationKey k;
        k.net_a = v.net_a;
        k.net_b = v.net_b;
        k.x_nm = std::isfinite(v.where.x) ? static_cast<std::int64_t>(std::llround(v.where.x * 1000.0))
                                          : 0;
        k.y_nm = std::isfinite(v.where.y) ? static_cast<std::int64_t>(std::llround(v.where.y * 1000.0))
                                          : 0;
        k.what = v.what;
        ++out[std::move(k)];
    }
    return out;
}

bool validate_candidate_route(const Board& board, const RouterOptions& opt,
                              const RouteResult& state, int net_id, const NetRoute& route,
                              NetConnectivitySummary& out_conn, std::string& reason) {
    if (net_id < 0 || net_id >= static_cast<int>(board.nets.size())) {
        reason = "invalid net_id";
        return false;
    }
    const Net& net = board.nets[static_cast<std::size_t>(net_id)];
    const NetWidthLimits wlim = compute_net_width_limits(board, net_id, opt);
    const int nl = static_cast<int>(board.layers.size());
    for (const auto& w : route.wires) {
        if (w.layer < 0 || w.layer >= nl) {
            reason = "wire layer out of range";
            return false;
        }
        if (!std::isfinite(w.width) || w.width <= 0.0) {
            reason = "non-positive or non-finite wire width";
            return false;
        }
        if (wlim.neck_floor > 0.0 && w.width + 1e-6 < wlim.neck_floor) {
            reason = "wire width below net min_width floor";
            return false;
        }
        if (w.pts.size() < 2) {
            reason = "wire has fewer than 2 points";
            return false;
        }
        for (const auto& p : w.pts) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
                reason = "non-finite wire coordinate";
                return false;
            }
        }
        bool has_nonzero_seg = false;
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            if (norm(w.pts[k + 1] - w.pts[k]) > 0.0) {
                has_nonzero_seg = true;
                break;
            }
        }
        if (!has_nonzero_seg) {
            reason = "wire has no non-zero-length segment after SES quantization";
            return false;
        }
        if (wlim.nominal > 0.0 && w.width + 1e-6 < wlim.nominal) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                if (!segment_in_pad_neck_zone(board, net_id, w.layer, w.pts[k], w.pts[k + 1],
                                              opt)) {
                    reason = "sub-nominal neckdown wire extends outside pad neckdown zone";
                    return false;
                }
            }
        }
    }
    if (!route.vias.empty() && net.via < 0) {
        reason = "vias not permitted on net with Net::via == -1";
        return false;
    }
    const int nv = static_cast<int>(board.vias.size());
    for (const auto& v : route.vias) {
        if (v.padstack < 0 || v.padstack >= nv) {
            reason = "via padstack out of range";
            return false;
        }
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y)) {
            reason = "non-finite via coordinate";
            return false;
        }
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        const LayerSpan raw_sp = resolve_via_span(vp, nl);
        const bool is_plain_through =
            vp.kind == ViaKind::Through && vp.backdrill_from < 0 && vp.backdrill_to < 0 &&
            (nl <= 1 || (raw_sp.from == 0 && raw_sp.to == nl - 1));
        if (is_plain_through && net.via >= 0 && v.padstack != net.via) {
            reason = "through via padstack does not match net's assigned via class";
            return false;
        }
        const DrillPairRule* matched_dp =
            match_drill_pair(board.via_span_rules, vp.kind, raw_sp, net.class_name, nl);
        if (matched_dp && matched_dp->min_diameter_um > 0.0) {
            const double qdia = quantize_ses_um(vp.diameter, board.units_per_um());
            if (qdia < matched_dp->min_diameter_um - 1e-3) {
                reason = "serialized via diameter below drill-pair minimum";
                return false;
            }
        }
    }
    if (route.connections < 0 || route.connections_routed < 0 ||
        route.connections_routed > route.connections) {
        reason = "invalid claimed connection counts";
        return false;
    }
    out_conn = analyze_net_connectivity(board, opt, state, net_id, route);
    if (out_conn.not_selected) {
        reason = "net excluded by only_nets/only_parts selection";
        return false;
    }
    if (route.connections != out_conn.required_connections) {
        reason = "candidate connections does not match required net connection count";
        return false;
    }
    if (route.connections_routed > out_conn.actual_routed) {
        reason = "claimed connections_routed exceeds physical copper connectivity";
        return false;
    }
    if (route.connections_routed != out_conn.actual_routed) {
        reason = "claimed connections_routed under-reports physical copper connectivity";
        return false;
    }
    if (static_cast<std::size_t>(net_id) < state.nets.size()) {
        const NetConnectivitySummary base_conn = analyze_net_connectivity(
            board, opt, state, net_id, state.nets[static_cast<std::size_t>(net_id)]);
        if (out_conn.actual_routed < base_conn.actual_routed) {
            reason = "candidate reduces physical routed connectivity below base route";
            return false;
        }
    }
    return true;
}

struct ScopedThreadPool {
    std::vector<std::thread> threads;
    ~ScopedThreadPool() { join_all(); }
    void join_all() {
        for (auto& t : threads) {
            if (t.joinable()) t.join();
        }
    }
};

std::string escape_json_str(const std::string& raw) {
    std::string out;
    out.reserve(raw.size() + 2);
    out.push_back('"');
    for (unsigned char ch : raw) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(ch >> 4) & 0x0f]);
                    out.push_back(kHex[ch & 0x0f]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

bool arch_matches_prefix(const std::string& arch, const std::string& preferred) {
    if (preferred.empty()) return false;
    if (arch.size() < preferred.size()) return false;
    if (arch.compare(0, preferred.size(), preferred) != 0) return false;
    if (arch.size() == preferred.size()) return true;
    const char next = arch[preferred.size()];
    return next == ':' || next == '-' || next == '_' || next == ' ';
}

}  // namespace

bool gpu_mis_hip_compiled() {
#ifdef KR_ENABLE_GPU_MIS_HIP
    return true;
#else
    return false;
#endif
}

std::vector<GpuAdapterInfo> probe_gpu_mis_adapters() {
#ifdef KR_ENABLE_GPU_MIS_HIP
    return detail::gpu_mis_hip_probe_adapters();
#else
    return {};
#endif
}

GpuAdapterSelection select_gpu_mis_adapter(const std::vector<GpuAdapterInfo>& adapters,
                                           const AdapterSelectorOptions& opt) {
    GpuAdapterSelection sel;
    sel.adapters_probed = static_cast<int>(adapters.size());
    if (adapters.empty()) {
        sel.selection_reason = "cpu_fallback:no_adapters";
        return sel;
    }

    bool saw_valid_adapter = false;
    bool saw_discrete_adapter = false;
    const GpuAdapterInfo* best = nullptr;

    auto better_adapter = [&](const GpuAdapterInfo& a, const GpuAdapterInfo& b) -> bool {
        const bool a_pref = arch_matches_prefix(a.arch, opt.preferred_arch);
        const bool b_pref = arch_matches_prefix(b.arch, opt.preferred_arch);
        if (a_pref != b_pref) return a_pref;
        if (a.integrated != b.integrated) return !a.integrated;
        if (a.compute_units != b.compute_units) return a.compute_units > b.compute_units;
        if (a.vram_bytes != b.vram_bytes) return a.vram_bytes > b.vram_bytes;
        const bool a_pcie = a.pci_bus_id >= 0;
        const bool b_pcie = b.pci_bus_id >= 0;
        if (a_pcie != b_pcie) return a_pcie;
        return a.ordinal < b.ordinal;
    };

    for (const GpuAdapterInfo& ad : adapters) {
        if (ad.ordinal < 0) continue;
        saw_valid_adapter = true;
        if (!ad.integrated) saw_discrete_adapter = true;
        if (opt.require_discrete && ad.integrated) continue;
        if (!ad.supports_int64_atomics) continue;
        if (ad.compute_units < std::max(1, opt.min_compute_units)) continue;
        if (ad.vram_bytes < opt.min_vram_bytes) continue;
        if (!best || better_adapter(ad, *best)) {
            best = &ad;
        }
    }

    if (!best) {
        if (!saw_valid_adapter) {
            sel.selection_reason = "cpu_fallback:no_valid_adapter";
        } else if (opt.require_discrete && !saw_discrete_adapter) {
            sel.selection_reason = "cpu_fallback:no_discrete_adapter";
        } else {
            sel.selection_reason = "cpu_fallback:below_capability_threshold";
        }
        return sel;
    }

    sel.gpu_selected = true;
    sel.cpu_fallback = false;
    sel.ordinal = best->ordinal;
    sel.name = best->name;
    sel.arch = best->arch;
    sel.compute_units = best->compute_units;
    sel.vram_bytes = best->vram_bytes;
    sel.integrated = best->integrated;
    const bool pref = arch_matches_prefix(best->arch, opt.preferred_arch);
    if (!best->integrated && pref) {
        sel.selection_reason = "discrete_preferred_arch";
    } else if (!best->integrated) {
        sel.selection_reason = "discrete_capability_rank";
    } else if (pref) {
        sel.selection_reason = "integrated_preferred_arch";
    } else {
        sel.selection_reason = "integrated_capability_rank";
    }
    return sel;
}

GpuBackendDispatchResult dispatch_gpu_mis_advisory(
    const MisConflictGraph& graph,
    const std::vector<CandidateMetrics>& metrics,
    const FixedPointWeights& weights,
    const MisOptions& opt,
    const AdapterSelectorOptions& adapter_opt,
    const std::vector<GpuAdapterInfo>* injected_adapters) {
    GpuBackendDispatchResult out;
    out.hip_compiled = gpu_mis_hip_compiled();
    const std::vector<GpuAdapterInfo> probed =
        injected_adapters ? *injected_adapters : probe_gpu_mis_adapters();
    out.device = select_gpu_mis_adapter(probed, adapter_opt);

    if (!out.device.gpu_selected) {
        out.fallback_reason = out.device.selection_reason;
        return out;
    }
    // The HIP object contains code for gfx1201 only.
    if (!arch_matches_prefix(out.device.arch, "gfx1201")) {
        out.device.gpu_selected = false;
        out.device.cpu_fallback = true;
        out.fallback_reason = out.device.selection_reason = "cpu_fallback:unsupported_arch";
        return out;
    }
    const auto chunks = plan_tdr_chunks(graph, opt.chunking);
    const int tdr_ms = clamp_tdr_limit_ms(opt.chunking.tdr_limit_ms);
    for (const auto& chunk : chunks) {
        if (chunk.estimated_ms > tdr_ms || chunk.incident_edge_count > std::max(1, opt.chunking.max_chunk_edges)) {
            out.device.cpu_fallback = true;
            out.tdr_guard_satisfied = false;
            out.fallback_reason = out.device.selection_reason = "cpu_fallback:chunk_limit";
            return out;
        }
    }
    if (injected_adapters != nullptr || chunks.empty()) {
        // Test adapters have no physical device.
        out.device.cpu_fallback = true;
        out.fallback_reason = injected_adapters ? "cpu_fallback:injected_adapters" : "cpu_fallback:empty_graph";
        return out;
    }
#ifdef KR_ENABLE_GPU_MIS_HIP
    std::string hip_err;
    if (detail::gpu_mis_hip_score_and_propose(out.device.ordinal, graph, metrics, weights, chunks,
                                              tdr_ms, out.advisory, out.hip_chunks_dispatched,
                                              out.tdr_guard_satisfied, hip_err)) {
        out.hip_dispatched = true;
        return out;
    }
    out.advisory.fixed_scores.clear();
    out.advisory.proposed_mis.clear();
    out.fallback_reason = hip_err.empty() ? "cpu_fallback:hip_dispatch_failed"
                                          : ("cpu_fallback:" + hip_err);
    out.device.cpu_fallback = true;
    out.device.selection_reason = out.fallback_reason;
#else
    (void)metrics;
    (void)weights;
#endif
    return out;
}

MisResult select_conflict_mis_with_backend(
    const MisConflictGraph& graph,
    const std::vector<CandidateMetrics>& metrics,
    const FixedPointWeights& weights,
    const MisOptions& opt,
    const AdapterSelectorOptions& adapter_opt,
    const std::vector<GpuAdapterInfo>* injected_adapters) {
    const std::vector<std::int64_t> baseline = score_candidates_fixed_point(metrics, weights);
    const GpuBackendDispatchResult dispatch =
        dispatch_gpu_mis_advisory(graph, metrics, weights, opt, adapter_opt, injected_adapters);
    MisOptions checked = opt;
    checked.require_cpu_priority = true;
    MisResult res = select_conflict_mis(graph, baseline, dispatch.advisory, checked);
    res.report.selected_device = dispatch.device;
    res.report.tdr_guard_satisfied = res.report.tdr_guard_satisfied && dispatch.tdr_guard_satisfied;
    res.report.hip_dispatched = dispatch.hip_dispatched;
    res.report.hip_chunks_dispatched = dispatch.hip_chunks_dispatched;
    return res;
}

std::int64_t score_candidate_fixed_point(const CandidateMetrics& m, const FixedPointWeights& w) {
    std::int64_t acc = 0;
    acc = sat_add_i64(acc, sat_mul_i64(m.wire_length_nm, w.length_weight));
    acc = sat_add_i64(acc, sat_mul_i64(m.via_count, w.via_weight));
    acc = sat_add_i64(acc, sat_mul_i64(m.bend_count, w.bend_weight));
    acc = sat_add_i64(acc, sat_mul_i64(m.congestion_cost_fp, w.congestion_weight));
    acc = sat_add_i64(acc, sat_mul_i64(m.history_cost_fp, w.history_weight));
    acc = sat_add_i64(acc, sat_mul_i64(m.conflict_degree, w.degree_weight));
    acc = sat_add_i64(acc, sat_mul_i64(m.priority_bonus_fp, w.priority_weight));
    return acc;
}

std::vector<std::int64_t> score_candidates_fixed_point(const std::vector<CandidateMetrics>& metrics,
                                                       const FixedPointWeights& w) {
    std::vector<std::int64_t> out;
    out.reserve(metrics.size());
    for (const auto& m : metrics) {
        out.push_back(score_candidate_fixed_point(m, w));
    }
    return out;
}

CandidateMetrics candidate_metrics_from_route(int net_id, int cand_id, const NetRoute& route,
                                              std::int32_t congestion_cost_fp,
                                              std::int32_t history_cost_fp,
                                              std::int32_t conflict_degree,
                                              std::int32_t priority_bonus_fp) {
    CandidateMetrics m;
    m.key = {net_id, cand_id};
    double total_um = 0.0;
    std::int32_t bends = 0;
    for (const auto& w : route.wires) {
        bool has_prev_dir = false;
        Vec2 prev_dir{0.0, 0.0};
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const Vec2 delta = w.pts[k + 1] - w.pts[k];
            const double len = norm(delta);
            total_um += len;
            // Count actual direction changes only; ignore duplicate/zero-length points
            // and forward-collinear subdivisions so identical geometry gets identical scores.
            if (!std::isfinite(len) || len <= 1e-9) continue;
            const Vec2 dir{delta.x / len, delta.y / len};
            if (has_prev_dir) {
                const double dot = prev_dir.x * dir.x + prev_dir.y * dir.y;
                if (dot < 1.0 - 1e-9) {
                    ++bends;
                }
            }
            prev_dir = dir;
            has_prev_dir = true;
        }
    }
    if (!std::isfinite(total_um)) {
        m.wire_length_nm = std::numeric_limits<std::int64_t>::max();
    } else {
        const double scaled_nm = total_um * 1000.0;
        constexpr double kMaxDoubleI64 = 9.0e18;
        if (!std::isfinite(scaled_nm) || scaled_nm >= kMaxDoubleI64) {
            m.wire_length_nm = std::numeric_limits<std::int64_t>::max();
        } else if (scaled_nm <= 0.0) {
            m.wire_length_nm = 0;
        } else {
            m.wire_length_nm = static_cast<std::int64_t>(std::llround(scaled_nm));
        }
    }
    m.via_count = static_cast<std::int32_t>(route.vias.size());
    m.bend_count = bends;
    m.congestion_cost_fp = congestion_cost_fp;
    m.history_cost_fp = history_cost_fp;
    m.conflict_degree = conflict_degree;
    m.priority_bonus_fp = priority_bonus_fp;
    return m;
}

std::vector<DispatchChunk> plan_tdr_chunks(const MisConflictGraph& graph, const TdrChunkConfig& cfg) {
    const CanonicalGraph cg = canonicalize_graph(graph);
    return build_chunks_from_canonical(cg, cfg);
}

std::string GpuMisReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::boolalpha;
    os << "{";
    os << "\"candidate_count\":" << candidate_count << ",";
    os << "\"edge_count\":" << edge_count << ",";
    os << "\"chunk_count\":" << chunk_count << ",";
    os << "\"max_chunk_candidates_observed\":" << max_chunk_candidates_observed << ",";
    os << "\"max_chunk_edges_observed\":" << max_chunk_edges_observed << ",";
    os << "\"tdr_limit_ms\":" << tdr_limit_ms << ",";
    os << "\"max_chunk_estimated_ms\":" << max_chunk_estimated_ms << ",";
    os << "\"edge_cap_exceeded\":" << edge_cap_exceeded << ",";
    os << "\"tdr_guard_satisfied\":" << tdr_guard_satisfied << ",";
    os << "\"luby_rounds\":" << luby_rounds << ",";
    os << "\"selected_count\":" << selected_count << ",";
    os << "\"sanitized_non_finite_scores\":" << sanitized_non_finite_scores << ",";
    os << "\"advisory_conflicts_rejected\":" << advisory_conflicts_rejected << ",";
    os << "\"advisory_invalid_indices_rejected\":" << advisory_invalid_indices_rejected << ",";
    os << "\"advisory_fallback_used\":" << advisory_fallback_used << ",";
    os << "\"independent_verified\":" << independent_verified << ",";
    os << "\"maximal_verified\":" << maximal_verified << ",";
    os << "\"committed_count\":" << committed_count << ",";
    os << "\"clearance_rejected_count\":" << clearance_rejected_count << ",";
    os << "\"final_violations\":" << final_violations << ",";
    os << "\"hip_dispatched\":" << hip_dispatched << ",";
    os << "\"hip_chunks_dispatched\":" << hip_chunks_dispatched << ",";
    os << "\"selected_device\":{";
    os << "\"gpu_selected\":" << selected_device.gpu_selected << ",";
    os << "\"cpu_fallback\":" << selected_device.cpu_fallback << ",";
    os << "\"ordinal\":" << selected_device.ordinal << ",";
    os << "\"name\":" << escape_json_str(selected_device.name) << ",";
    os << "\"arch\":" << escape_json_str(selected_device.arch) << ",";
    os << "\"compute_units\":" << selected_device.compute_units << ",";
    os << "\"vram_bytes\":" << selected_device.vram_bytes << ",";
    os << "\"integrated\":" << selected_device.integrated << ",";
    os << "\"selection_reason\":" << escape_json_str(selected_device.selection_reason) << ",";
    os << "\"adapters_probed\":" << selected_device.adapters_probed << "},";
    os << "\"selection_hash\":\"0x" << std::hex << std::setw(16) << std::setfill('0')
       << selection_hash << std::dec << "\"";
    os << "}";
    return os.str();
}

bool verify_mis_independent(const MisConflictGraph& graph, const std::vector<int>& selected_indices,
                            std::string* reason) {
    const int n = static_cast<int>(graph.keys.size());
    std::vector<std::uint8_t> picked(static_cast<std::size_t>(n), 0);
    std::unordered_map<int, int> picked_by_net;

    for (int idx : selected_indices) {
        if (idx < 0 || idx >= n) {
            if (reason) *reason = "selected index out of range";
            return false;
        }
        if (picked[static_cast<std::size_t>(idx)]) {
            if (reason) *reason = "duplicate selected index";
            return false;
        }
        picked[static_cast<std::size_t>(idx)] = 1;
        if (graph.enforce_one_per_net) {
            const int net = graph.keys[static_cast<std::size_t>(idx)].net_id;
            if (net >= 0) {
                auto [it, inserted] = picked_by_net.emplace(net, idx);
                if (!inserted) {
                    if (reason) *reason = "multiple candidates selected for the same net";
                    return false;
                }
            }
        }
    }

    for (const auto& [u, v] : graph.edges) {
        if (u < 0 || u >= n || v < 0 || v >= n || u == v) continue;
        if (picked[static_cast<std::size_t>(u)] && picked[static_cast<std::size_t>(v)]) {
            if (reason) *reason = "adjacent conflicting candidates both selected";
            return false;
        }
    }
    return true;
}

bool verify_mis_maximal(const MisConflictGraph& graph, const std::vector<int>& selected_indices,
                        std::string* reason) {
    if (!verify_mis_independent(graph, selected_indices, reason)) return false;

    const int n = static_cast<int>(graph.keys.size());
    std::vector<std::uint8_t> covered(static_cast<std::size_t>(n), 0);
    std::unordered_map<int, std::uint8_t> covered_nets;
    for (int idx : selected_indices) {
        covered[static_cast<std::size_t>(idx)] = 1;
        if (graph.enforce_one_per_net) {
            const int net = graph.keys[static_cast<std::size_t>(idx)].net_id;
            if (net >= 0) covered_nets[net] = 1;
        }
    }
    std::vector<std::uint8_t> picked(static_cast<std::size_t>(n), 0);
    for (int idx : selected_indices) picked[static_cast<std::size_t>(idx)] = 1;
    for (const auto& [u, v] : graph.edges) {
        if (u < 0 || u >= n || v < 0 || v >= n || u == v) continue;
        if (picked[static_cast<std::size_t>(u)]) covered[static_cast<std::size_t>(v)] = 1;
        if (picked[static_cast<std::size_t>(v)]) covered[static_cast<std::size_t>(u)] = 1;
    }

    for (int i = 0; i < n; ++i) {
        if (covered[static_cast<std::size_t>(i)]) continue;
        if (graph.enforce_one_per_net) {
            const int net = graph.keys[static_cast<std::size_t>(i)].net_id;
            if (net >= 0 && covered_nets.find(net) != covered_nets.end()) continue;
        }
        if (reason) *reason = "unselected candidate has no selected conflict neighbor";
        return false;
    }
    return true;
}

MisResult select_conflict_mis(const MisConflictGraph& graph,
                              const std::vector<std::int64_t>& cpu_baseline_scores,
                              const GpuAdvisory& advisory, const MisOptions& opt) {
    MisResult result;
    const CanonicalGraph cg = canonicalize_graph(graph);
    const int n = cg.n;
    const int tdr_limit_ms = clamp_tdr_limit_ms(opt.chunking.tdr_limit_ms);

    result.report.candidate_count = n;
    result.report.edge_count = cg.edge_count;
    result.report.tdr_limit_ms = tdr_limit_ms;
    result.effective_scores.assign(static_cast<std::size_t>(n), 0);

    // Build CPU baseline in original index order (default 0 if omitted/mismatched).
    std::vector<std::int64_t> baseline_orig(static_cast<std::size_t>(n), 0);
    if (static_cast<int>(cpu_baseline_scores.size()) == n) {
        baseline_orig = cpu_baseline_scores;
    }

    // Sanitize untrusted GPU advisory scores into CPU-authoritative int64_t.
    if (!advisory.fixed_scores.empty()) {
        if (static_cast<int>(advisory.fixed_scores.size()) == n) {
            result.effective_scores = advisory.fixed_scores;
        } else {
            result.report.advisory_fallback_used = true;
            result.effective_scores = baseline_orig;
        }
    } else if (!advisory.raw_scores.empty()) {
        if (static_cast<int>(advisory.raw_scores.size()) == n) {
            for (int i = 0; i < n; ++i) {
                result.effective_scores[static_cast<std::size_t>(i)] =
                    quantize_raw_score(advisory.raw_scores[static_cast<std::size_t>(i)],
                                       advisory.raw_score_scale,
                                       baseline_orig[static_cast<std::size_t>(i)],
                                       result.report.sanitized_non_finite_scores);
            }
        } else {
            result.report.advisory_fallback_used = true;
            result.effective_scores = baseline_orig;
        }
    } else {
        result.effective_scores = baseline_orig;
    }

    if (opt.require_cpu_priority && result.effective_scores != baseline_orig) {
        result.report.advisory_fallback_used = true;
        result.effective_scores = baseline_orig;
    }

    // Map effective scores to canonical order.
    std::vector<std::int64_t> canon_scores(static_cast<std::size_t>(n), 0);
    for (int cu = 0; cu < n; ++cu) {
        canon_scores[static_cast<std::size_t>(cu)] =
            result.effective_scores[static_cast<std::size_t>(cg.canon_to_orig[static_cast<std::size_t>(cu)])];
    }

    // Group canonical vertices by non-negative net_id for O(1) same-net exclusion.
    std::unordered_map<int, std::vector<int>> net_members;
    if (graph.enforce_one_per_net) {
        for (int cu = 0; cu < n; ++cu) {
            const int net = cg.keys[static_cast<std::size_t>(cu)].net_id;
            if (net >= 0) net_members[net].push_back(cu);
        }
    }

    // Strict total priority order: higher score wins; exact ties break by smaller
    // canonical index (smaller (net_id, cand_id)).
    auto higher_priority = [&](int ca, int cb) -> bool {
        const std::int64_t sa = canon_scores[static_cast<std::size_t>(ca)];
        const std::int64_t sb = canon_scores[static_cast<std::size_t>(cb)];
        if (sa != sb) return sa > sb;
        return ca < cb;
    };

    // Plan WDDM TDR chunks (or single monolithic chunk when chunking disabled).
    if (opt.use_chunked_dispatch) {
        result.chunks = build_chunks_from_canonical(cg, opt.chunking);
    } else if (n > 0) {
        DispatchChunk single;
        single.chunk_index = 0;
        single.candidate_indices = cg.canon_to_orig;
        single.internal_edge_count = cg.edge_count;
        single.incident_edge_count = cg.edge_count * 2;
        single.estimated_ms = estimate_chunk_ms(n, single.incident_edge_count, opt.chunking);
        result.chunks.push_back(std::move(single));
    }

    const int max_edges_cap = std::max(1, opt.chunking.max_chunk_edges);
    result.report.chunk_count = static_cast<int>(result.chunks.size());
    for (const auto& ch : result.chunks) {
        result.report.max_chunk_candidates_observed =
            std::max(result.report.max_chunk_candidates_observed,
                     static_cast<int>(ch.candidate_indices.size()));
        result.report.max_chunk_edges_observed =
            std::max(result.report.max_chunk_edges_observed, ch.incident_edge_count);
        result.report.max_chunk_estimated_ms =
            std::max(result.report.max_chunk_estimated_ms, ch.estimated_ms);
        if (opt.use_chunked_dispatch && ch.incident_edge_count > max_edges_cap) {
            result.report.edge_cap_exceeded = true;
            result.report.tdr_guard_satisfied = false;
        }
        if (ch.estimated_ms > tdr_limit_ms) {
            result.report.tdr_guard_satisfied = false;
        }
    }

    std::vector<std::uint8_t> active(static_cast<std::size_t>(n), 1);
    std::vector<std::uint8_t> selected_canon(static_cast<std::size_t>(n), 0);

    auto accept_canonical = [&](int cu) {
        selected_canon[static_cast<std::size_t>(cu)] = 1;
        active[static_cast<std::size_t>(cu)] = 0;
        for (int cv : cg.adj[static_cast<std::size_t>(cu)]) {
            active[static_cast<std::size_t>(cv)] = 0;
        }
        if (graph.enforce_one_per_net) {
            const int net = cg.keys[static_cast<std::size_t>(cu)].net_id;
            if (net >= 0) {
                const auto it = net_members.find(net);
                if (it != net_members.end()) {
                    for (int sib : it->second) active[static_cast<std::size_t>(sib)] = 0;
                }
            }
        }
    };

    // Phase A: CPU-authoritative filter of untrusted GPU-proposed MIS (if supplied).
    if (!advisory.proposed_mis.empty()) {
        std::vector<std::uint8_t> seen_prop(static_cast<std::size_t>(n), 0);
        std::vector<int> valid_prop;
        valid_prop.reserve(advisory.proposed_mis.size());
        for (int orig : advisory.proposed_mis) {
            if (orig < 0 || orig >= n) {
                ++result.report.advisory_invalid_indices_rejected;
                continue;
            }
            const int cu = cg.orig_to_canon[static_cast<std::size_t>(orig)];
            if (seen_prop[static_cast<std::size_t>(cu)]) {
                ++result.report.advisory_invalid_indices_rejected;
                continue;
            }
            seen_prop[static_cast<std::size_t>(cu)] = 1;
            valid_prop.push_back(cu);
        }
        std::sort(valid_prop.begin(), valid_prop.end(), higher_priority);
        // A partial proposal cannot displace an active candidate of higher priority.
        auto blocked = [&](int cu) {
            const auto higher = [&](int cv) { return active[cv] && higher_priority(cv, cu); };
            const auto& neighbors = cg.adj[cu];
            if (std::any_of(neighbors.begin(), neighbors.end(), higher)) return true;
            const auto group = net_members.find(cg.keys[cu].net_id);
            return group != net_members.end() && std::any_of(group->second.begin(), group->second.end(), higher);
        };
        for (int cu : valid_prop) {
            if (active[static_cast<std::size_t>(cu)] && (!opt.require_cpu_priority || !blocked(cu))) {
                accept_canonical(cu);
            } else {
                ++result.report.advisory_conflicts_rejected;
            }
        }
    }

    // Phase B: Globally synchronized Blelloch/Luby MIS rounds using an O(V + E)
    // incremental local-maxima frontier. Round-1 higher-neighbor degrees are computed
    // chunk-by-chunk across WDDM-TDR-bounded chunks (in parallel when requested_threads > 1);
    // subsequent rounds track only vertices newly unlocked by deactivated neighbors or
    // displaced same-net leaders, avoiding quadratic re-scans on long fixed-priority chains
    // while preserving bit-identical round-by-round selection and chunked == unchunked invariance.
    const int requested_threads = std::max(1, opt.threads);
    std::vector<std::vector<int>> chunk_canon_verts;
    chunk_canon_verts.reserve(result.chunks.size());
    for (const auto& ch : result.chunks) {
        std::vector<int> verts;
        verts.reserve(ch.candidate_indices.size());
        for (int orig : ch.candidate_indices) {
            verts.push_back(cg.orig_to_canon[static_cast<std::size_t>(orig)]);
        }
        chunk_canon_verts.push_back(std::move(verts));
    }

    std::unordered_map<int, std::size_t> net_cursor;
    if (graph.enforce_one_per_net) {
        for (auto& [net, members] : net_members) {
            std::sort(members.begin(), members.end(), higher_priority);
            std::size_t cur = 0;
            while (cur < members.size() && !active[static_cast<std::size_t>(members[cur])]) {
                ++cur;
            }
            net_cursor[net] = cur;
        }
    }
    auto net_best = [&](int net) -> int {
        const auto mit = net_members.find(net);
        if (mit == net_members.end()) return -1;
        const auto cit = net_cursor.find(net);
        if (cit == net_cursor.end() || cit->second >= mit->second.size()) return -1;
        return mit->second[cit->second];
    };
    auto is_net_leader = [&](int cu) -> bool {
        if (!graph.enforce_one_per_net) return true;
        const int net = cg.keys[static_cast<std::size_t>(cu)].net_id;
        if (net < 0) return true;
        return net_best(net) == cu;
    };

    std::vector<int> higher_deg(static_cast<std::size_t>(n), 0);
    for (const auto& verts : chunk_canon_verts) {
        std::vector<int> chunk_active;
        chunk_active.reserve(verts.size());
        for (int cu : verts) {
            if (active[static_cast<std::size_t>(cu)]) chunk_active.push_back(cu);
        }
        if (chunk_active.empty()) continue;

        const std::size_t m = chunk_active.size();
        auto eval_range = [&](std::size_t lo, std::size_t hi) {
            for (std::size_t idx = lo; idx < hi; ++idx) {
                const int cu = chunk_active[idx];
                int hd = 0;
                for (int cv : cg.adj[static_cast<std::size_t>(cu)]) {
                    if (active[static_cast<std::size_t>(cv)] && higher_priority(cv, cu)) {
                        ++hd;
                    }
                }
                higher_deg[static_cast<std::size_t>(cu)] = hd;
            }
        };

        if (requested_threads > 1 && m >= 64) {
            const std::size_t workers = std::min<std::size_t>(
                static_cast<std::size_t>(requested_threads), std::max<std::size_t>(1, m / 32));
            ScopedThreadPool pool;
            pool.threads.reserve(workers - 1);
            for (std::size_t w = 0; w < workers; ++w) {
                const std::size_t lo = (m * w) / workers;
                const std::size_t hi = (m * (w + 1)) / workers;
                if (w + 1 == workers) {
                    eval_range(lo, hi);
                } else {
                    pool.threads.emplace_back(eval_range, lo, hi);
                }
            }
            pool.join_all();
        } else {
            eval_range(0, m);
        }
    }

    std::vector<int> frontier;
    frontier.reserve(static_cast<std::size_t>(n));
    for (int cu = 0; cu < n; ++cu) {
        if (active[static_cast<std::size_t>(cu)] && higher_deg[static_cast<std::size_t>(cu)] == 0 &&
            is_net_leader(cu)) {
            frontier.push_back(cu);
        }
    }

    std::vector<std::uint8_t> queued(static_cast<std::size_t>(n), 0);
    std::vector<int> touched;
    auto deactivate_vertex = [&](int w) {
        if (!active[static_cast<std::size_t>(w)]) return;
        active[static_cast<std::size_t>(w)] = 0;
        for (int x : cg.adj[static_cast<std::size_t>(w)]) {
            if (!active[static_cast<std::size_t>(x)]) continue;
            if (higher_priority(w, x)) {
                --higher_deg[static_cast<std::size_t>(x)];
                if (higher_deg[static_cast<std::size_t>(x)] == 0 &&
                    !queued[static_cast<std::size_t>(x)]) {
                    queued[static_cast<std::size_t>(x)] = 1;
                    touched.push_back(x);
                }
            }
        }
        if (graph.enforce_one_per_net) {
            const int net = cg.keys[static_cast<std::size_t>(w)].net_id;
            if (net >= 0) {
                const auto mit = net_members.find(net);
                const auto cit = net_cursor.find(net);
                if (mit != net_members.end() && cit != net_cursor.end() &&
                    cit->second < mit->second.size() && mit->second[cit->second] == w) {
                    std::size_t cur = cit->second + 1;
                    while (cur < mit->second.size() &&
                           !active[static_cast<std::size_t>(mit->second[cur])]) {
                        ++cur;
                    }
                    cit->second = cur;
                    if (cur < mit->second.size()) {
                        const int next_best = mit->second[cur];
                        if (higher_deg[static_cast<std::size_t>(next_best)] == 0 &&
                            !queued[static_cast<std::size_t>(next_best)]) {
                            queued[static_cast<std::size_t>(next_best)] = 1;
                            touched.push_back(next_best);
                        }
                    }
                }
            }
        }
    };

    while (!frontier.empty()) {
        ++result.report.luby_rounds;
        touched.clear();
        for (int cu : frontier) {
            selected_canon[static_cast<std::size_t>(cu)] = 1;
            if (graph.enforce_one_per_net) {
                const int net = cg.keys[static_cast<std::size_t>(cu)].net_id;
                if (net >= 0) {
                    const auto mit = net_members.find(net);
                    if (mit != net_members.end()) {
                        net_cursor[net] = mit->second.size();
                    }
                }
            }
            deactivate_vertex(cu);
            for (int cv : cg.adj[static_cast<std::size_t>(cu)]) {
                deactivate_vertex(cv);
            }
            if (graph.enforce_one_per_net) {
                const int net = cg.keys[static_cast<std::size_t>(cu)].net_id;
                if (net >= 0) {
                    const auto mit = net_members.find(net);
                    if (mit != net_members.end()) {
                        for (int sib : mit->second) deactivate_vertex(sib);
                    }
                }
            }
        }
        std::vector<int> next_frontier;
        for (int x : touched) {
            queued[static_cast<std::size_t>(x)] = 0;
            if (active[static_cast<std::size_t>(x)] &&
                higher_deg[static_cast<std::size_t>(x)] == 0 && is_net_leader(x)) {
                next_frontier.push_back(x);
            }
        }
        frontier = std::move(next_frontier);
    }

    // Collect selected candidates in strict canonical (net_id, cand_id) order.
    for (int cu = 0; cu < n; ++cu) {
        if (!selected_canon[static_cast<std::size_t>(cu)]) continue;
        result.selected_indices.push_back(cg.canon_to_orig[static_cast<std::size_t>(cu)]);
        result.selected_keys.push_back(cg.keys[static_cast<std::size_t>(cu)]);
    }

    result.report.selected_count = static_cast<int>(result.selected_indices.size());
    result.report.independent_verified = verify_mis_independent(graph, result.selected_indices);
    result.report.maximal_verified = verify_mis_maximal(graph, result.selected_indices);
    result.report.selection_hash = hash_selection(result.selected_keys);
    return result;
}

MisConflictGraph build_conflict_graph_from_candidates(const Board& board,
                                                   const std::vector<MisCandidateRoute>& candidates,
                                                   const RouterOptions& opt,
                                                   bool enforce_one_per_net) {
    MisConflictGraph g;
    g.enforce_one_per_net = enforce_one_per_net;
    g.keys.reserve(candidates.size());
    const auto claimable_masks = collect_claimable_masks(board, opt);
    std::vector<CandidateGeometry> geoms;
    geoms.reserve(candidates.size());
    std::vector<std::vector<std::size_t>> mask_claims(candidates.size());
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& c = candidates[i];
        g.keys.push_back(c.key);
        geoms.push_back(extract_candidate_geometry(board, c, opt));
        for (std::size_t mi = 0; mi < claimable_masks.size(); ++mi) {
            if (geom_touches_claimable_mask(board, geoms.back(), claimable_masks[mi])) {
                mask_claims[i].push_back(mi);
            }
        }
    }

    const int n = static_cast<int>(candidates.size());
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            const int ni = candidates[static_cast<std::size_t>(i)].key.net_id;
            const int nj = candidates[static_cast<std::size_t>(j)].key.net_id;
            const bool same_net = (ni >= 0 && ni == nj);
            if (same_net && enforce_one_per_net) continue;
            const bool mask_clash =
                !same_net && !claimable_masks.empty() &&
                shares_sorted_mask(mask_claims[static_cast<std::size_t>(i)],
                                   mask_claims[static_cast<std::size_t>(j)]);
            if (mask_clash || geometries_conflict(board, geoms[static_cast<std::size_t>(i)],
                                                  geoms[static_cast<std::size_t>(j)], opt,
                                                  same_net)) {
                g.edges.emplace_back(i, j);
            }
        }
    }
    return g;
}

CommitResult commit_advisory_mis(const Board& board, const RouterOptions& opt,
                                 const RouteResult& base_result,
                                 const std::vector<MisCandidateRoute>& candidates,
                                 const MisResult& mis, const CommitOptions& commit_opt) {
    CommitResult out;
    out.committed = base_result;
    if (out.committed.nets.size() < board.nets.size()) {
        out.committed.nets.resize(board.nets.size());
    }
    out.report = mis.report;
    out.report.committed_count = 0;
    out.report.clearance_rejected_count = 0;

    auto current_viols = count_violations(verify_routes(board, out.committed, opt));
    const int n_cands = static_cast<int>(candidates.size());

    // Canonicalize commit order by (net_id, cand_id, index) so commit order never
    // depends on GPU advisory ordering or worker scheduling.
    std::vector<int> ordered_selected;
    ordered_selected.reserve(mis.selected_indices.size());
    for (int idx : mis.selected_indices) {
        if (idx < 0 || idx >= n_cands) {
            out.rejected_candidates.push_back({idx, {-1, -1}, "candidate index out of range", 0});
            ++out.report.clearance_rejected_count;
            continue;
        }
        ordered_selected.push_back(idx);
    }
    std::sort(ordered_selected.begin(), ordered_selected.end(), [&](int a, int b) {
        const auto& ka = candidates[static_cast<std::size_t>(a)].key;
        const auto& kb = candidates[static_cast<std::size_t>(b)].key;
        if (ka != kb) return ka < kb;
        return a < b;
    });

    struct StagedCandidate {
        int idx = -1;
        CandidateKey key;
        NetRoute normalized;
        std::string last_reason;
        int last_viols = 0;
    };

    auto prepare_candidate = [&](int idx, StagedCandidate& staged, std::string& invalid_reason) -> bool {
        const auto& cand = candidates[static_cast<std::size_t>(idx)];
        NetRoute quantized = quantize_route_to_ses(board, cand.route);
        NetConnectivitySummary conn;
        if (!validate_candidate_route(board, opt, out.committed, cand.key.net_id, quantized, conn,
                                      invalid_reason)) {
            return false;
        }
        // Normalize all CPU-owned per-net metadata on the committed route.
        quantized.connections = conn.required_connections;
        quantized.connections_routed = std::min(conn.actual_routed, conn.required_connections);
        quantized.connections_off_board = conn.off_board_connections;
        quantized.connections_existing =
            std::min(quantized.connections_routed, conn.existing_connections);
        quantized.fanout = conn.fanout;
        quantized.fanout_pads = std::move(conn.fanout_pads);

        staged.idx = idx;
        staged.key = cand.key;
        staged.normalized = std::move(quantized);
        return true;
    };

    auto verify_batch_replacement = [&](const std::vector<StagedCandidate>& batch,
                                        RouteResult& next_state,
                                        std::map<ViolationKey, int>& next_viols,
                                        std::vector<std::uint8_t>& blamed_nets,
                                        std::string& fail_reason, int& fail_viols) -> bool {
        next_state = out.committed;
        std::vector<std::uint8_t> touched(board.nets.size(), 0);
        blamed_nets.assign(board.nets.size(), 0);
        for (const auto& sc : batch) {
            const int nid = sc.key.net_id;
            next_state.nets[static_cast<std::size_t>(nid)] = sc.normalized;
            touched[static_cast<std::size_t>(nid)] = 1;
        }
        const auto raw_viols = verify_routes(board, next_state, opt);
        int touched_net_viols = 0;
        std::string first_new_what;
        for (const auto& v : raw_viols) {
            const bool hits_a = v.net_a >= 0 && static_cast<std::size_t>(v.net_a) < touched.size() &&
                                touched[static_cast<std::size_t>(v.net_a)] != 0;
            const bool hits_b = v.net_b >= 0 && static_cast<std::size_t>(v.net_b) < touched.size() &&
                                touched[static_cast<std::size_t>(v.net_b)] != 0;
            if (hits_a || hits_b) {
                ++touched_net_viols;
                if (hits_a) blamed_nets[static_cast<std::size_t>(v.net_a)] = 1;
                if (hits_b) blamed_nets[static_cast<std::size_t>(v.net_b)] = 1;
                if (first_new_what.empty()) first_new_what = v.what;
            }
        }
        next_viols = count_violations(raw_viols);
        int new_other_viols = 0;
        for (const auto& [vk, cnt] : next_viols) {
            const bool hits_a = vk.net_a >= 0 && static_cast<std::size_t>(vk.net_a) < touched.size() &&
                                touched[static_cast<std::size_t>(vk.net_a)] != 0;
            const bool hits_b = vk.net_b >= 0 && static_cast<std::size_t>(vk.net_b) < touched.size() &&
                                touched[static_cast<std::size_t>(vk.net_b)] != 0;
            if (hits_a || hits_b) continue;
            const auto it = current_viols.find(vk);
            const int prev_cnt = (it != current_viols.end()) ? it->second : 0;
            if (cnt > prev_cnt) {
                new_other_viols += (cnt - prev_cnt);
                if (first_new_what.empty()) first_new_what = vk.what;
            }
        }
        fail_viols = touched_net_viols + new_other_viols;
        if (fail_viols > 0) {
            fail_reason = first_new_what.empty() ? "exact clearance violation" : first_new_what;
            return false;
        }
        return true;
    };

    auto try_commit_single_staged = [&](StagedCandidate& sc) -> bool {
        const int net_id = sc.key.net_id;
        NetRoute prev = out.committed.nets[static_cast<std::size_t>(net_id)];
        out.committed.nets[static_cast<std::size_t>(net_id)] = sc.normalized;

        const auto raw_viols = verify_routes(board, out.committed, opt);
        int touched_net_viols = 0;
        std::string first_new_what;
        for (const auto& v : raw_viols) {
            if (v.net_a == net_id || v.net_b == net_id) {
                ++touched_net_viols;
                if (first_new_what.empty()) first_new_what = v.what;
            }
        }
        auto cand_viols = count_violations(raw_viols);
        int new_other_viols = 0;
        for (const auto& [vk, cnt] : cand_viols) {
            if (vk.net_a == net_id || vk.net_b == net_id) continue;
            const auto it = current_viols.find(vk);
            const int prev_cnt = (it != current_viols.end()) ? it->second : 0;
            if (cnt > prev_cnt) {
                new_other_viols += (cnt - prev_cnt);
                if (first_new_what.empty()) first_new_what = vk.what;
            }
        }
        const int reject_viols = touched_net_viols + new_other_viols;
        if (reject_viols > 0) {
            out.committed.nets[static_cast<std::size_t>(net_id)] = std::move(prev);
            sc.last_reason = first_new_what.empty() ? "exact clearance violation" : first_new_what;
            sc.last_viols = reject_viols;
            return false;
        }

        current_viols = std::move(cand_viols);
        out.accepted_candidates.push_back(sc.idx);
        ++out.report.committed_count;
        return true;
    };

    std::unordered_map<int, bool> net_seen_in_mis;
    std::unordered_map<int, bool> net_settled;
    std::vector<int> rejected_nets;
    std::vector<StagedCandidate> staged;
    staged.reserve(ordered_selected.size());

    for (int idx : ordered_selected) {
        const auto& cand = candidates[static_cast<std::size_t>(idx)];
        const int net_id = cand.key.net_id;
        if (net_id >= 0 && net_seen_in_mis[net_id]) {
            out.rejected_candidates.push_back({idx, cand.key, "duplicate net in MIS payload", 0});
            ++out.report.clearance_rejected_count;
            continue;
        }
        StagedCandidate sc;
        std::string invalid_reason;
        if (!prepare_candidate(idx, sc, invalid_reason)) {
            out.rejected_candidates.push_back({idx, cand.key, invalid_reason, 0});
            ++out.report.clearance_rejected_count;
            if (net_id >= 0 && net_id < static_cast<int>(board.nets.size())) {
                rejected_nets.push_back(net_id);
            }
            continue;
        }
        net_seen_in_mis[net_id] = true;
        staged.push_back(std::move(sc));
    }

    // Transactional batch staging: apply the entire validated MIS batch onto a copy and
    // verify once so nets shifting or swapping into space freed by sibling replacements commit
    // atomically without colliding against obsolete routes.
    std::vector<StagedCandidate> pending = std::move(staged);
    if (pending.size() >= 2) {
        RouteResult batch_state;
        std::map<ViolationKey, int> batch_viols;
        std::vector<std::uint8_t> blamed_nets;
        std::string batch_reason;
        int batch_fail_viols = 0;
        if (verify_batch_replacement(pending, batch_state, batch_viols, blamed_nets, batch_reason,
                                     batch_fail_viols)) {
            out.committed = std::move(batch_state);
            current_viols = std::move(batch_viols);
            for (const auto& sc : pending) {
                net_settled[sc.key.net_id] = true;
                out.accepted_candidates.push_back(sc.idx);
                ++out.report.committed_count;
            }
            pending.clear();
        } else {
            // Peel unblamed subset and try committing it atomically (preserves legal swaps/shifts
            // even when an unrelated sibling candidate had a violation).
            std::vector<StagedCandidate> clean_sub;
            std::vector<StagedCandidate> blamed_sub;
            for (auto& sc : pending) {
                const bool blamed =
                    static_cast<std::size_t>(sc.key.net_id) < blamed_nets.size() &&
                    blamed_nets[static_cast<std::size_t>(sc.key.net_id)] != 0;
                if (blamed) {
                    blamed_sub.push_back(std::move(sc));
                } else {
                    clean_sub.push_back(std::move(sc));
                }
            }
            if (!clean_sub.empty() && !blamed_sub.empty()) {
                std::vector<std::uint8_t> sub_blamed;
                if (verify_batch_replacement(clean_sub, batch_state, batch_viols, sub_blamed,
                                             batch_reason, batch_fail_viols)) {
                    out.committed = std::move(batch_state);
                    current_viols = std::move(batch_viols);
                    for (const auto& sc : clean_sub) {
                        net_settled[sc.key.net_id] = true;
                        out.accepted_candidates.push_back(sc.idx);
                        ++out.report.committed_count;
                    }
                    pending = std::move(blamed_sub);
                } else {
                    pending.clear();
                    for (auto& sc : clean_sub) pending.push_back(std::move(sc));
                    for (auto& sc : blamed_sub) pending.push_back(std::move(sc));
                    std::sort(pending.begin(), pending.end(),
                              [](const StagedCandidate& a, const StagedCandidate& b) {
                                  if (a.key != b.key) return a.key < b.key;
                                  return a.idx < b.idx;
                              });
                }
            } else {
                pending = clean_sub.empty() ? std::move(blamed_sub) : std::move(clean_sub);
            }
        }
    }

    if (!pending.empty()) {
        // Partial-failure fallback: commit individually in canonical order with fixed-point
        // retries so candidates initially blocked by another selected net's obsolete route
        // succeed once that sibling commits.
        while (!pending.empty()) {
            bool progressed = false;
            std::vector<StagedCandidate> next_pending;
            next_pending.reserve(pending.size());
            for (auto& sc : pending) {
                if (try_commit_single_staged(sc)) {
                    net_settled[sc.key.net_id] = true;
                    progressed = true;
                } else {
                    next_pending.push_back(std::move(sc));
                }
            }
            pending = std::move(next_pending);
            if (!progressed) break;
        }
        for (const auto& sc : pending) {
            out.rejected_candidates.push_back(
                {sc.idx, sc.key,
                 sc.last_reason.empty() ? "exact clearance violation" : sc.last_reason,
                 sc.last_viols});
            ++out.report.clearance_rejected_count;
            rejected_nets.push_back(sc.key.net_id);
        }
    }

    if (commit_opt.fallback_on_reject && !rejected_nets.empty()) {
        std::sort(rejected_nets.begin(), rejected_nets.end());
        rejected_nets.erase(std::unique(rejected_nets.begin(), rejected_nets.end()),
                            rejected_nets.end());

        std::vector<std::uint8_t> tried(static_cast<std::size_t>(n_cands), 0);
        for (int idx : ordered_selected) tried[static_cast<std::size_t>(idx)] = 1;

        for (int net_id : rejected_nets) {
            if (net_settled[net_id]) continue;
            std::vector<int> alts;
            for (int i = 0; i < n_cands; ++i) {
                if (!tried[static_cast<std::size_t>(i)] &&
                    candidates[static_cast<std::size_t>(i)].key.net_id == net_id) {
                    alts.push_back(i);
                }
            }
            std::sort(alts.begin(), alts.end(), [&](int a, int b) {
                const std::int64_t sa =
                    (static_cast<std::size_t>(a) < mis.effective_scores.size())
                        ? mis.effective_scores[static_cast<std::size_t>(a)]
                        : 0;
                const std::int64_t sb =
                    (static_cast<std::size_t>(b) < mis.effective_scores.size())
                        ? mis.effective_scores[static_cast<std::size_t>(b)]
                        : 0;
                if (sa != sb) return sa > sb;
                const auto& ka = candidates[static_cast<std::size_t>(a)].key;
                const auto& kb = candidates[static_cast<std::size_t>(b)].key;
                if (ka != kb) return ka < kb;
                return a < b;
            });
            for (int alt_idx : alts) {
                StagedCandidate sc;
                std::string invalid_reason;
                if (!prepare_candidate(alt_idx, sc, invalid_reason)) {
                    out.rejected_candidates.push_back(
                        {alt_idx, candidates[static_cast<std::size_t>(alt_idx)].key, invalid_reason,
                         0});
                    ++out.report.clearance_rejected_count;
                    continue;
                }
                if (try_commit_single_staged(sc)) {
                    net_settled[net_id] = true;
                    break;
                }
                out.rejected_candidates.push_back(
                    {sc.idx, sc.key,
                     sc.last_reason.empty() ? "exact clearance violation" : sc.last_reason,
                     sc.last_viols});
                ++out.report.clearance_rejected_count;
            }
        }
    }

    // Keep accepted_candidates in strict canonical (net_id, cand_id, index) order regardless of
    // retry pass order.
    std::sort(out.accepted_candidates.begin(), out.accepted_candidates.end(), [&](int a, int b) {
        const auto& ka = candidates[static_cast<std::size_t>(a)].key;
        const auto& kb = candidates[static_cast<std::size_t>(b)].key;
        if (ka != kb) return ka < kb;
        return a < b;
    });

    // Rebuild all aggregate RouteResult summary totals from CPU-owned per-net counters
    // (respecting only_nets/only_parts/reroute_nets selection and fanout metadata).
    int total_connections = 0;
    int total_routed = 0;
    int total_existing = 0;
    int total_off_board = 0;
    int nets_to_route = 0;
    int complete_nets = 0;
    int nets_not_selected = 0;
    int nets_skipped = 0;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        NetRoute& nr = out.committed.nets[ni];
        const NetConnectivitySummary conn =
            analyze_net_connectivity(board, opt, out.committed, static_cast<int>(ni), nr);
        if (conn.not_selected) {
            nr.connections = 0;
            nr.connections_routed = 0;
            nr.connections_existing = 0;
            nr.connections_off_board = 0;
            nr.fanout = false;
            nr.fanout_pads.clear();
            if (board.nets[ni].pads.size() >= 2) ++nets_not_selected;
            continue;
        }
        if (conn.skipped_routable) ++nets_skipped;
        nr.connections = conn.required_connections;
        nr.connections_off_board = conn.off_board_connections;
        nr.connections_routed = std::clamp(conn.actual_routed, 0, nr.connections);
        nr.connections_existing = std::min(nr.connections_routed, conn.existing_connections);
        nr.fanout = conn.fanout;
        nr.fanout_pads = conn.fanout_pads;

        total_connections += nr.connections;
        total_routed += nr.connections_routed;
        total_existing += nr.connections_existing;
        total_off_board += nr.connections_off_board;
        if (nr.connections > 0) {
            ++nets_to_route;
            if (nr.complete()) ++complete_nets;
        }
    }
    out.committed.connections = total_connections;
    out.committed.connections_routed = total_routed;
    out.committed.connections_existing = total_existing;
    out.committed.connections_off_board = total_off_board;
    out.committed.nets_to_route = nets_to_route;
    out.committed.nets_complete = complete_nets;
    out.committed.nets_not_selected = nets_not_selected;
    out.committed.nets_skipped = nets_skipped;
    out.report.final_violations = static_cast<int>(verify_routes(board, out.committed, opt).size());
    return out;
}

}  // namespace kr
