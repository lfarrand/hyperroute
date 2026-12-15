// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_mis.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
#include <thread>
#include <unordered_map>

#include "kr/geometry.hpp"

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
    if (!std::isfinite(scaled) || scaled >= kMaxDoubleI64) {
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

CanonicalGraph canonicalize_graph(const ConflictGraph& graph) {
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

struct CandidateGeometry {
    struct Item {
        int layer = -1;
        bool via = false;
        Shape shape;
        double drill = 0.0;
    };
    std::vector<Item> items;
    Box bbox;
    double clearance = 0.0;
    double max_drill = 0.0;
};

double effective_net_clearance(const Board& board, int net_id, const RouterOptions& opt) {
    double c = board.default_clearance;
    if (net_id >= 0 && net_id < static_cast<int>(board.nets.size()) &&
        board.nets[static_cast<std::size_t>(net_id)].clearance > 0.0) {
        c = board.nets[static_cast<std::size_t>(net_id)].clearance;
    }
    return std::max(c, opt.min_clearance_um);
}

CandidateGeometry extract_candidate_geometry(const Board& board, const CandidateRoute& cand,
                                             const RouterOptions& opt) {
    CandidateGeometry geom;
    geom.clearance = effective_net_clearance(board, cand.key.net_id, opt);
    for (const auto& w : cand.route.wires) {
        const double radius = std::max(0.0, w.width * 0.5);
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            Shape s = Shape::capsule(w.pts[k], w.pts[k + 1], radius);
            geom.bbox.add(s.bbox());
            geom.items.push_back({w.layer, false, std::move(s), 0.0});
        }
    }
    for (const auto& v : cand.route.vias) {
        if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) continue;
        const auto& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        Shape s = Shape::circle(v.pos, vp.diameter * 0.5);
        geom.bbox.add(s.bbox());
        geom.max_drill = std::max(geom.max_drill, vp.drill);
        geom.items.push_back({-1, true, std::move(s), vp.drill});
    }
    return geom;
}

bool geometries_conflict(const CandidateGeometry& a, const CandidateGeometry& b,
                         const RouterOptions& opt) {
    if (a.items.empty() || b.items.empty()) return false;
    const double routed_margin = std::min(opt.routed_margin_um, opt.clearance_margin_um);
    const double copper_need = std::max(a.clearance, b.clearance) + std::max(0.0, routed_margin);
    const double hole_need =
        std::max({copper_need,
                  opt.hole_clearance_um + std::max(a.max_drill, b.max_drill) * 0.5 +
                      opt.clearance_margin_um,
                  opt.hole_to_hole_um + (a.max_drill + b.max_drill) * 0.5 +
                      opt.clearance_margin_um});

    const Box qa = a.bbox.inflated(hole_need + 1.0);
    if (qa.x1 < b.bbox.x0 || b.bbox.x1 < qa.x0 || qa.y1 < b.bbox.y0 || b.bbox.y1 < qa.y0) {
        return false;
    }

    for (const auto& ia : a.items) {
        for (const auto& ib : b.items) {
            if (ia.via && ib.via && ia.drill > 0.0 && ib.drill > 0.0) {
                const double need_hh =
                    (ia.drill + ib.drill) * 0.5 + opt.hole_to_hole_um + opt.clearance_margin_um;
                if (norm(ia.shape.a - ib.shape.a) < need_hh - 1e-3) return true;
            }
            if (ia.layer >= 0 && ib.layer >= 0 && ia.layer != ib.layer) continue;
            const double d = dist_shape_shape(ia.shape, ib.shape);
            if (d < copper_need - 1e-3 || d <= kZeroGap) return true;
        }
    }
    return false;
}

bool validate_candidate_route(const Board& board, const CandidateRoute& cand, std::string& reason) {
    if (cand.key.net_id < 0 || cand.key.net_id >= static_cast<int>(board.nets.size())) {
        reason = "invalid net_id";
        return false;
    }
    const int nl = static_cast<int>(board.layers.size());
    for (const auto& w : cand.route.wires) {
        if (w.layer < 0 || w.layer >= nl) {
            reason = "wire layer out of range";
            return false;
        }
        if (!std::isfinite(w.width) || w.width <= 0.0) {
            reason = "non-positive or non-finite wire width";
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
    }
    const int nv = static_cast<int>(board.vias.size());
    for (const auto& v : cand.route.vias) {
        if (v.padstack < 0 || v.padstack >= nv) {
            reason = "via padstack out of range";
            return false;
        }
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y)) {
            reason = "non-finite via coordinate";
            return false;
        }
    }
    return true;
}

}  // namespace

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
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            total_um += norm(w.pts[k + 1] - w.pts[k]);
        }
        if (w.pts.size() > 2) {
            bends += static_cast<std::int32_t>(w.pts.size() - 2);
        }
    }
    const double scaled_nm = std::isfinite(total_um) ? (total_um * 1000.0) : 0.0;
    constexpr double kMaxDoubleI64 = 9.0e18;
    if (scaled_nm >= kMaxDoubleI64) {
        m.wire_length_nm = std::numeric_limits<std::int64_t>::max();
    } else if (scaled_nm <= 0.0) {
        m.wire_length_nm = 0;
    } else {
        m.wire_length_nm = static_cast<std::int64_t>(std::llround(scaled_nm));
    }
    m.via_count = static_cast<std::int32_t>(route.vias.size());
    m.bend_count = bends;
    m.congestion_cost_fp = congestion_cost_fp;
    m.history_cost_fp = history_cost_fp;
    m.conflict_degree = conflict_degree;
    m.priority_bonus_fp = priority_bonus_fp;
    return m;
}

std::vector<DispatchChunk> plan_tdr_chunks(const ConflictGraph& graph, const TdrChunkConfig& cfg) {
    const CanonicalGraph cg = canonicalize_graph(graph);
    return build_chunks_from_canonical(cg, cfg);
}

std::string GpuMisReport::to_json() const {
    std::ostringstream os;
    os << std::boolalpha;
    os << "{";
    os << "\"candidate_count\":" << candidate_count << ",";
    os << "\"edge_count\":" << edge_count << ",";
    os << "\"chunk_count\":" << chunk_count << ",";
    os << "\"max_chunk_candidates_observed\":" << max_chunk_candidates_observed << ",";
    os << "\"max_chunk_edges_observed\":" << max_chunk_edges_observed << ",";
    os << "\"tdr_limit_ms\":" << tdr_limit_ms << ",";
    os << "\"max_chunk_estimated_ms\":" << max_chunk_estimated_ms << ",";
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
    os << "\"selection_hash\":\"0x" << std::hex << std::setw(16) << std::setfill('0')
       << selection_hash << std::dec << "\"";
    os << "}";
    return os.str();
}

bool verify_mis_independent(const ConflictGraph& graph, const std::vector<int>& selected_indices,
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

bool verify_mis_maximal(const ConflictGraph& graph, const std::vector<int>& selected_indices,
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

MisResult select_conflict_mis(const ConflictGraph& graph,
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

    result.report.chunk_count = static_cast<int>(result.chunks.size());
    for (const auto& ch : result.chunks) {
        result.report.max_chunk_candidates_observed =
            std::max(result.report.max_chunk_candidates_observed,
                     static_cast<int>(ch.candidate_indices.size()));
        result.report.max_chunk_edges_observed =
            std::max(result.report.max_chunk_edges_observed, ch.incident_edge_count);
        result.report.max_chunk_estimated_ms =
            std::max(result.report.max_chunk_estimated_ms, ch.estimated_ms);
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
        for (int cu : valid_prop) {
            if (active[static_cast<std::size_t>(cu)]) {
                accept_canonical(cu);
            } else {
                ++result.report.advisory_conflicts_rejected;
            }
        }
    }

    // Phase B: Chunked deterministic Blelloch/Luby parallel-friendly MIS completion.
    const int requested_threads = std::max(1, opt.threads);
    std::vector<std::uint8_t> in_chunk(static_cast<std::size_t>(n), 0);

    for (const auto& ch : result.chunks) {
        std::vector<int> chunk_active;
        chunk_active.reserve(ch.candidate_indices.size());
        for (int orig : ch.candidate_indices) {
            const int cu = cg.orig_to_canon[static_cast<std::size_t>(orig)];
            in_chunk[static_cast<std::size_t>(cu)] = 1;
            if (active[static_cast<std::size_t>(cu)]) chunk_active.push_back(cu);
        }

        while (!chunk_active.empty()) {
            ++result.report.luby_rounds;

            std::unordered_map<int, int> best_active_net;
            if (graph.enforce_one_per_net) {
                for (int cu : chunk_active) {
                    const int net = cg.keys[static_cast<std::size_t>(cu)].net_id;
                    if (net < 0) continue;
                    auto [it, inserted] = best_active_net.emplace(net, cu);
                    if (!inserted && higher_priority(cu, it->second)) it->second = cu;
                }
            }

            const std::size_t m = chunk_active.size();
            std::vector<std::uint8_t> is_winner(m, 0);

            auto eval_range = [&](std::size_t lo, std::size_t hi) {
                for (std::size_t idx = lo; idx < hi; ++idx) {
                    const int cu = chunk_active[idx];
                    if (graph.enforce_one_per_net) {
                        const int net = cg.keys[static_cast<std::size_t>(cu)].net_id;
                        if (net >= 0) {
                            const auto it = best_active_net.find(net);
                            if (it != best_active_net.end() && it->second != cu) continue;
                        }
                    }
                    bool local_max = true;
                    for (int cv : cg.adj[static_cast<std::size_t>(cu)]) {
                        if (active[static_cast<std::size_t>(cv)] &&
                            in_chunk[static_cast<std::size_t>(cv)] && higher_priority(cv, cu)) {
                            local_max = false;
                            break;
                        }
                    }
                    if (local_max) is_winner[idx] = 1;
                }
            };

            if (requested_threads > 1 && m >= 64) {
                const std::size_t workers = std::min<std::size_t>(
                    static_cast<std::size_t>(requested_threads), std::max<std::size_t>(1, m / 32));
                std::vector<std::thread> pool;
                pool.reserve(workers - 1);
                for (std::size_t w = 0; w < workers; ++w) {
                    const std::size_t lo = (m * w) / workers;
                    const std::size_t hi = (m * (w + 1)) / workers;
                    if (w + 1 == workers) {
                        eval_range(lo, hi);
                    } else {
                        pool.emplace_back(eval_range, lo, hi);
                    }
                }
                for (auto& t : pool) t.join();
            } else {
                eval_range(0, m);
            }

            // Commit round winners synchronously (canonical order within chunk).
            for (std::size_t idx = 0; idx < m; ++idx) {
                if (is_winner[idx]) accept_canonical(chunk_active[idx]);
            }

            // Compact remaining active vertices in this chunk.
            chunk_active.erase(
                std::remove_if(chunk_active.begin(), chunk_active.end(),
                               [&](int cu) { return !active[static_cast<std::size_t>(cu)]; }),
                chunk_active.end());
        }

        for (int orig : ch.candidate_indices) {
            in_chunk[static_cast<std::size_t>(cg.orig_to_canon[static_cast<std::size_t>(orig)])] = 0;
        }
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

ConflictGraph build_conflict_graph_from_candidates(const Board& board,
                                                   const std::vector<CandidateRoute>& candidates,
                                                   const RouterOptions& opt,
                                                   bool enforce_one_per_net) {
    ConflictGraph g;
    g.enforce_one_per_net = enforce_one_per_net;
    g.keys.reserve(candidates.size());
    std::vector<CandidateGeometry> geoms;
    geoms.reserve(candidates.size());
    for (const auto& c : candidates) {
        g.keys.push_back(c.key);
        geoms.push_back(extract_candidate_geometry(board, c, opt));
    }

    const int n = static_cast<int>(candidates.size());
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            const int ni = candidates[static_cast<std::size_t>(i)].key.net_id;
            const int nj = candidates[static_cast<std::size_t>(j)].key.net_id;
            if (ni >= 0 && ni == nj) continue;
            if (geometries_conflict(geoms[static_cast<std::size_t>(i)],
                                    geoms[static_cast<std::size_t>(j)], opt)) {
                g.edges.emplace_back(i, j);
            }
        }
    }
    return g;
}

CommitResult commit_advisory_mis(const Board& board, const RouterOptions& opt,
                                 const RouteResult& base_result,
                                 const std::vector<CandidateRoute>& candidates,
                                 const MisResult& mis, const CommitOptions& commit_opt) {
    CommitResult out;
    out.committed = base_result;
    if (out.committed.nets.size() < board.nets.size()) {
        out.committed.nets.resize(board.nets.size());
    }
    out.report = mis.report;
    out.report.committed_count = 0;
    out.report.clearance_rejected_count = 0;

    const std::size_t baseline_viols = verify_routes(board, out.committed, opt).size();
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

    auto try_commit = [&](int idx) -> bool {
        const auto& cand = candidates[static_cast<std::size_t>(idx)];
        std::string invalid_reason;
        if (!validate_candidate_route(board, cand, invalid_reason)) {
            out.rejected_candidates.push_back({idx, cand.key, invalid_reason, 0});
            ++out.report.clearance_rejected_count;
            return false;
        }
        const int net_id = cand.key.net_id;
        NetRoute prev = out.committed.nets[static_cast<std::size_t>(net_id)];
        out.committed.nets[static_cast<std::size_t>(net_id)] = cand.route;

        const auto viols = verify_routes(board, out.committed, opt);
        if (viols.size() > baseline_viols) {
            out.committed.nets[static_cast<std::size_t>(net_id)] = std::move(prev);
            out.rejected_candidates.push_back(
                {idx, cand.key,
                 viols.empty() ? "exact clearance violation" : viols.front().what,
                 static_cast<int>(viols.size() - baseline_viols)});
            ++out.report.clearance_rejected_count;
            return false;
        }

        out.accepted_candidates.push_back(idx);
        ++out.report.committed_count;
        return true;
    };

    std::unordered_map<int, bool> net_settled;
    std::vector<int> rejected_nets;

    for (int idx : ordered_selected) {
        const auto& cand = candidates[static_cast<std::size_t>(idx)];
        const int net_id = cand.key.net_id;
        if (net_id >= 0 && net_settled[net_id]) {
            out.rejected_candidates.push_back({idx, cand.key, "duplicate net in MIS payload", 0});
            ++out.report.clearance_rejected_count;
            continue;
        }
        if (try_commit(idx)) {
            net_settled[net_id] = true;
        } else if (net_id >= 0 && net_id < static_cast<int>(board.nets.size())) {
            rejected_nets.push_back(net_id);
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
                if (try_commit(alt_idx)) {
                    net_settled[net_id] = true;
                    break;
                }
            }
        }
    }

    // Recompute summary counts deterministically from committed nets.
    int total_routed = 0;
    int complete_nets = 0;
    for (const auto& nr : out.committed.nets) {
        total_routed += nr.connections_routed;
        if (nr.connections > 0 && nr.complete()) ++complete_nets;
    }
    out.committed.connections_routed = total_routed;
    out.committed.nets_complete = complete_nets;
    out.report.final_violations = static_cast<int>(verify_routes(board, out.committed, opt).size());
    return out;
}

}  // namespace kr
