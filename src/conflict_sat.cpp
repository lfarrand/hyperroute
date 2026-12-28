// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/conflict_sat.hpp"
#include "kr/via_spans.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "obstacles.hpp"

namespace kr {

namespace {

constexpr double kVerifyTolUm = 1e-3;  // 1 nm, matching src/verify.cpp

bool too_close_um(double gap_um, double need_um) {
    return gap_um < need_um - kVerifyTolUm || gap_um <= kZeroGap;
}

double wires_length_um(const std::vector<RoutedWire>& wires) {
    double total = 0.0;
    for (const auto& w : wires) {
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            total += norm(w.pts[k + 1] - w.pts[k]);
        }
    }
    return total;
}

std::int64_t quantize_um(double v) {
    if (!(v > 0.0)) return 0;
    return static_cast<std::int64_t>(std::llround(v));
}

double quantize_ses_scalar(double um, double upu) {
    if (!(upu > 0.0)) return um;
    return static_cast<double>(std::llround(um * upu)) / upu;
}

Vec2 quantize_ses_vec(Vec2 p, double upu) {
    return {quantize_ses_scalar(p.x, upu), quantize_ses_scalar(p.y, upu)};
}

bool valid_ses_wire_width(double width_um, double upu, double min_width = 0.0) {
    if (!std::isfinite(width_um) || width_um <= 0.0) return false;
    const double width = quantize_ses_scalar(width_um, upu);
    return width > 0.0 && width >= min_width;
}

// Conflict/clearance via span matching verify.cpp:241-243 (resolve_via_span, keeping full drilled
// barrel for backdrilled vias and full stackup for default-Through padstacks).
LayerSpan verifier_via_span(const Board& board, const ViaPadstack& vp) {
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    const LayerSpan raw = resolve_via_span(board, vp);
    return raw.valid(nl) ? raw : all_layers;
}

// Copper connectivity via span respecting backdrills (effective_via_span) and serialized top..bot.
LayerSpan connectivity_via_span(const Board& board, const ViaPadstack& vp) {
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    if (vp.layer_from >= 0 || vp.layer_to >= 0 || vp.kind != ViaKind::Through || vp.backdrill_from >= 0) {
        const LayerSpan eff = effective_via_span(board, vp);
        if (eff.valid(nl)) return eff;
    }
    // A DSN padstack with copper on only one layer cannot join different layers.
    if (vp.top >= 0 && vp.bot >= 0) {
        const LayerSpan tb = normalize_span(vp.top, vp.bot);
        if (tb.valid(nl)) return tb;
    }
    const LayerSpan raw = resolve_via_span(board, vp);
    return raw.valid(nl) ? raw : all_layers;
}

LayerSpan fixed_via_connectivity_span(const Board& board, const FixedVia& fv) {
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    if (fv.layer_from >= 0 && fv.layer_to >= 0) {
        const LayerSpan sp = normalize_span(fv.layer_from, fv.layer_to);
        return sp.valid(nl) ? sp : all_layers;
    }
    if (fv.padstack >= 0 && fv.padstack < static_cast<int>(board.vias.size())) {
        return connectivity_via_span(board, board.vias[static_cast<std::size_t>(fv.padstack)]);
    }
    return all_layers;
}

struct GeomItem {
    LayerSpan span;  // inclusive copper/drill layer span matching verify_routes()
    LayerSpan mask_span;  // backdrilled layers do not claim mask apertures
    bool via = false;
    Vec2 p0;
    Vec2 p1;
    double radius = 0.0;
    double drill = 0.0;
    Box bbox;
};

struct CandidateGeom {
    std::vector<GeomItem> items;
    Box bbox;
    double max_drill = 0.0;
};

CandidateGeom extract_candidate_geom(const Board& board, const CandidateRoute& cand) {
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    const double upu = board.units_per_um();
    CandidateGeom g;
    g.items.reserve(cand.wires.size() * 2 + cand.vias.size());
    for (const auto& w : cand.wires) {
        const double q_width = quantize_ses_scalar(w.width, upu);
        const double r = std::max(0.0, q_width * 0.5);
        const LayerSpan wsp{w.layer, w.layer};
        if (w.pts.size() == 1) {
            GeomItem it;
            it.span = it.mask_span = wsp;
            it.via = false;
            it.p0 = quantize_ses_vec(w.pts[0], upu);
            it.p1 = it.p0;
            it.radius = r;
            it.bbox.add(it.p0);
            it.bbox = it.bbox.inflated(r);
            g.bbox.add(it.bbox);
            g.items.push_back(it);
        } else {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                GeomItem it;
                it.span = it.mask_span = wsp;
                it.via = false;
                it.p0 = quantize_ses_vec(w.pts[k], upu);
                it.p1 = quantize_ses_vec(w.pts[k + 1], upu);
                it.radius = r;
                it.bbox.add(it.p0);
                it.bbox.add(it.p1);
                it.bbox = it.bbox.inflated(r);
                g.bbox.add(it.bbox);
                g.items.push_back(it);
            }
        }
    }
    for (const auto& v : cand.vias) {
        const ViaPadstack* vp = v.padstack >= 0 && v.padstack < static_cast<int>(board.vias.size())
                                    ? &board.vias[static_cast<std::size_t>(v.padstack)] : nullptr;
        const Vec2 q_pos = quantize_ses_vec(v.pos, upu);
        GeomItem it;
        it.span = vp ? verifier_via_span(board, *vp) : all_layers;
        it.mask_span = vp ? effective_via_span(board, *vp) : all_layers;
        it.via = true;
        it.p0 = q_pos;
        it.p1 = q_pos;
        if (vp) {
            it.radius = std::max(0.0, quantize_ses_scalar(vp->diameter, upu) * 0.5);
            it.drill = std::max(0.0, vp->drill);
        }
        it.bbox.add(q_pos);
        it.bbox = it.bbox.inflated(std::max(it.radius, it.drill * 0.5));
        g.bbox.add(it.bbox);
        g.max_drill = std::max(g.max_drill, it.drill);
        g.items.push_back(it);
    }
    return g;
}

bool boxes_within(const Box& a, const Box& b, double reach) {
    if (a.empty() || b.empty()) return false;
    return !(a.x1 + reach < b.x0 || b.x1 + reach < a.x0 || a.y1 + reach < b.y0 || b.y1 + reach < a.y0);
}

bool geoms_conflict(const CandidateGeom& ga,
                    const CandidateGeom& gb,
                    double copper_need,
                    const RouterOptions& opt_m) {
    if (ga.items.empty() || gb.items.empty()) return false;
    const double max_drill = std::max(ga.max_drill, gb.max_drill);
    const double reach =
        std::max({copper_need, opt_m.hole_clearance_um + max_drill * 0.5, opt_m.hole_gap(false) + max_drill}) + 1.0;
    if (!boxes_within(ga.bbox, gb.bbox, reach)) return false;

    for (const auto& a : ga.items) {
        for (const auto& b : gb.items) {
            if (!spans_overlap(a.span, b.span)) continue;
            if (!boxes_within(a.bbox, b.bbox, reach)) continue;

            // Via hole-to-hole rule (matches verify.cpp:180-184).
            if (a.via && b.via && a.drill > 0.0 && b.drill > 0.0 &&
                norm(a.p0 - b.p0) < (a.drill + b.drill) * 0.5 + opt_m.hole_gap(false) - kVerifyTolUm) {
                return true;
            }

            // Via hole-to-copper rule (matches verify.cpp:190-196).
            if (a.via && a.drill > 0.0) {
                const double dist_to_copper =
                    b.via ? std::max(0.0, norm(a.p0 - b.p0) - b.radius)
                          : std::max(0.0, dist_point_segment(a.p0, b.p0, b.p1) - b.radius);
                if (dist_to_copper < a.drill * 0.5 + opt_m.hole_clearance_um - kVerifyTolUm) return true;
            }
            if (b.via && b.drill > 0.0) {
                const double dist_to_copper =
                    a.via ? std::max(0.0, norm(b.p0 - a.p0) - a.radius)
                          : std::max(0.0, dist_point_segment(b.p0, a.p0, a.p1) - a.radius);
                if (dist_to_copper < b.drill * 0.5 + opt_m.hole_clearance_um - kVerifyTolUm) return true;
            }

            // Copper-to-copper clearance rule (matches verify.cpp:197-203).
            double center_dist = 0.0;
            if (a.via && b.via) {
                center_dist = norm(a.p0 - b.p0);
            } else if (a.via) {
                center_dist = dist_point_segment(a.p0, b.p0, b.p1);
            } else if (b.via) {
                center_dist = dist_point_segment(b.p0, a.p0, a.p1);
            } else {
                center_dist = dist_segment_segment(a.p0, a.p1, b.p0, b.p1);
            }
            const double gap = std::max(0.0, center_dist - (a.radius + b.radius));
            if (too_close_um(gap, copper_need)) return true;
        }
    }
    return false;
}

struct ClaimableMaskInfo {
    std::size_t keepout_index = 0;
    int layer = -1;
    double reach = 0.0;
    double via_reach = 0.0;
    Box inflated_bbox;
};

std::vector<ClaimableMaskInfo> collect_claimable_masks(const Board& board, const RouterOptions& router_opt) {
    std::vector<ClaimableMaskInfo> masks;
    for (std::size_t ki = 0; ki < board.keepouts.size(); ++ki) {
        const Keepout& ko = board.keepouts[ki];
        if (ko.kind != Keepout::Kind::Mask || !ko.claimable) continue;
        ClaimableMaskInfo info;
        info.keepout_index = ki;
        info.layer = ko.layer;
        info.reach = std::max(0.0, ko.clearance) + router_opt.clearance_margin_um;
        info.via_reach = std::max(info.reach, ko.via_clearance + router_opt.clearance_margin_um);
        info.inflated_bbox = ko.shape.bbox().inflated(info.via_reach + 1.0);
        masks.push_back(info);
    }
    return masks;
}

bool geom_touches_claimable_mask(const Board& board, const CandidateGeom& g, const ClaimableMaskInfo& m) {
    if (g.items.empty() || !boxes_within(g.bbox, m.inflated_bbox, 0.0)) return false;
    const Keepout& ko = board.keepouts[m.keepout_index];
    for (const auto& it : g.items) {
        if (m.layer >= 0 && !via_touches_layer(it.mask_span, m.layer)) continue;
        if (!boxes_within(it.bbox, m.inflated_bbox, 0.0)) continue;
        const Shape s = it.via ? Shape::circle(it.p0, it.radius) : Shape::capsule(it.p0, it.p1, it.radius);
        if (too_close_um(dist_shape_shape(s, ko.shape), it.via ? m.via_reach : m.reach)) return true;
    }
    return false;
}

bool geoms_share_claimable_mask(const Board& board,
                                const CandidateGeom& ga,
                                const CandidateGeom& gb,
                                const std::vector<ClaimableMaskInfo>& masks) {
    for (const auto& m : masks) {
        if (geom_touches_claimable_mask(board, ga, m) && geom_touches_claimable_mask(board, gb, m)) return true;
    }
    return false;
}

std::int64_t luby_value(int idx) {
    if (idx <= 1) return 1;
    int k = 1;
    while (k < 30 && ((1LL << k) - 1) < static_cast<std::int64_t>(idx)) ++k;
    const std::int64_t full = (1LL << k) - 1;
    if (static_cast<std::int64_t>(idx) == full) return 1LL << (k - 1);
    return luby_value(idx - static_cast<int>(1LL << (k - 1)) + 1);
}

// ---------------------------------------------------------------------------
// Bounded Deterministic CDCL SAT Core (2WL + 1-UIP + Backjumping + Luby + Assumptions)
// ---------------------------------------------------------------------------

class CdclSolver {
public:
    enum class SolveOutcome {
        Sat,
        Unsat,
        BudgetExceeded,
    };

    explicit CdclSolver(int num_vars, int restart_base)
        : restart_base_(std::max(1, restart_base)),
          watches_(static_cast<std::size_t>(num_vars) * 2),
          assign_(static_cast<std::size_t>(num_vars), -1),
          level_(static_cast<std::size_t>(num_vars), 0),
          reason_(static_cast<std::size_t>(num_vars), -1),
          saved_phase_(static_cast<std::size_t>(num_vars), 1),
          activity_(static_cast<std::size_t>(num_vars), 0),
          seen_(static_cast<std::size_t>(num_vars), 0) {}

    static constexpr int pos_lit(int v) { return v << 1; }
    static constexpr int neg_lit(int v) { return (v << 1) | 1; }
    static constexpr int lit_var(int l) { return l >> 1; }
    static constexpr bool lit_sign(int l) { return (l & 1) != 0; }
    static constexpr int neg(int l) { return l ^ 1; }

    void set_branch_order(std::vector<int> order) { branch_order_ = std::move(order); }

    void add_clause(std::vector<int> lits) {
        if (!ok_) return;
        std::sort(lits.begin(), lits.end());
        lits.erase(std::unique(lits.begin(), lits.end()), lits.end());
        for (std::size_t i = 0; i + 1 < lits.size(); ++i) {
            if (lits[i] == neg(lits[i + 1])) return;  // tautology
        }
        if (lits.empty()) {
            ok_ = false;
            return;
        }
        if (lits.size() == 1) {
            const int l = lits[0];
            if (is_false(l)) {
                ok_ = false;
                return;
            }
            if (is_undef(l)) enqueue(l, -1);
            return;
        }
        const int ci = static_cast<int>(clauses_.size());
        watches_[static_cast<std::size_t>(lits[0])].push_back(ci);
        watches_[static_cast<std::size_t>(lits[1])].push_back(ci);
        clauses_.push_back(Clause{std::move(lits), false});
    }

    SolveOutcome solve(const std::vector<int>& assumptions,
                       std::int64_t max_decisions_total,
                       std::vector<int>& out_model,
                       std::vector<int>& out_core) {
        out_model.clear();
        out_core.clear();
        backtrack_to(0);
        if (!ok_) return SolveOutcome::Unsat;

        if (propagate() != -1) {
            ok_ = false;
            return SolveOutcome::Unsat;
        }

        int luby_idx = 1;
        std::int64_t conflicts_since_restart = 0;
        std::int64_t restart_limit = luby_value(luby_idx) * static_cast<std::int64_t>(restart_base_);
        std::vector<int> learned;

        while (true) {
            const int confl = propagate();
            if (confl != -1) {
                ++conflicts_;
                ++conflicts_since_restart;
                const int cur_lvl = current_level();
                if (cur_lvl == 0) {
                    ok_ = false;
                    return SolveOutcome::Unsat;
                }
                int bt_level = 0;
                analyze(confl, learned, bt_level);
                if (bt_level < cur_lvl - 1) ++backjumps_;
                backtrack_to(bt_level);
                if (learned.size() == 1) {
                    enqueue(learned[0], -1);
                } else {
                    const int ci = static_cast<int>(clauses_.size());
                    watches_[static_cast<std::size_t>(learned[0])].push_back(ci);
                    watches_[static_cast<std::size_t>(learned[1])].push_back(ci);
                    clauses_.push_back(Clause{learned, true});
                    ++learned_clauses_;
                    enqueue(learned[0], ci);
                }
                decay_var_activity();
                continue;
            }

            if (conflicts_since_restart >= restart_limit && current_level() > 0) {
                backtrack_to(0);
                ++restarts_;
                ++luby_idx;
                conflicts_since_restart = 0;
                restart_limit = luby_value(luby_idx) * static_cast<std::int64_t>(restart_base_);
            }

            // Apply assumptions in canonical order before free branching.
            bool assumption_branched = false;
            while (static_cast<std::size_t>(current_level()) < assumptions.size()) {
                const int a = assumptions[static_cast<std::size_t>(current_level())];
                if (is_true(a)) {
                    new_decision_level();  // dummy level keeps level aligned with assumption index
                } else if (is_false(a)) {
                    analyze_final(a, out_core);
                    backtrack_to(0);
                    return SolveOutcome::Unsat;
                } else {
                    new_decision_level();
                    enqueue(a, -1);
                    assumption_branched = true;
                    break;
                }
            }
            if (assumption_branched) continue;

            const int next_lit = pick_branch_lit();
            if (next_lit == -1) {
                out_model = assign_;
                backtrack_to(0);
                return SolveOutcome::Sat;
            }

            if (decisions_ >= max_decisions_total) {
                backtrack_to(0);
                return SolveOutcome::BudgetExceeded;
            }
            ++decisions_;
            new_decision_level();
            enqueue(next_lit, -1);
        }
    }

    std::int64_t decisions() const { return decisions_; }
    std::int64_t propagations() const { return propagations_; }
    std::int64_t conflicts() const { return conflicts_; }
    std::int64_t learned_clauses() const { return learned_clauses_; }
    std::int64_t restarts() const { return restarts_; }
    std::int64_t backjumps() const { return backjumps_; }

private:
    struct Clause {
        std::vector<int> lits;
        bool learned = false;
    };

    int current_level() const { return static_cast<int>(trail_lim_.size()); }

    int lit_val(int l) const {
        const int a = assign_[static_cast<std::size_t>(lit_var(l))];
        if (a == -1) return -1;
        return lit_sign(l) ? (1 - a) : a;
    }

    bool is_true(int l) const { return lit_val(l) == 1; }
    bool is_false(int l) const { return lit_val(l) == 0; }
    bool is_undef(int l) const { return lit_val(l) == -1; }

    void new_decision_level() { trail_lim_.push_back(trail_.size()); }

    void enqueue(int lit, int reason_ci) {
        const int v = lit_var(lit);
        assign_[static_cast<std::size_t>(v)] = lit_sign(lit) ? 0 : 1;
        level_[static_cast<std::size_t>(v)] = current_level();
        reason_[static_cast<std::size_t>(v)] = reason_ci;
        trail_.push_back(lit);
    }

    void backtrack_to(int target_level) {
        if (current_level() <= target_level) return;
        const std::size_t lim = trail_lim_[static_cast<std::size_t>(target_level)];
        for (std::size_t i = trail_.size(); i-- > lim;) {
            const int v = lit_var(trail_[i]);
            saved_phase_[static_cast<std::size_t>(v)] = assign_[static_cast<std::size_t>(v)];
            assign_[static_cast<std::size_t>(v)] = -1;
            reason_[static_cast<std::size_t>(v)] = -1;
            level_[static_cast<std::size_t>(v)] = 0;
        }
        trail_.resize(lim);
        trail_lim_.resize(static_cast<std::size_t>(target_level));
        qhead_ = trail_.size();
    }

    void bump_var_activity(int v) {
        activity_[static_cast<std::size_t>(v)] += var_inc_;
        if (activity_[static_cast<std::size_t>(v)] > (1ULL << 50)) {
            for (auto& a : activity_) a >>= 20;
            var_inc_ = std::max<std::uint64_t>(1ULL, var_inc_ >> 20);
        }
    }

    void decay_var_activity() {
        var_inc_ = var_inc_ + (var_inc_ >> 4) + 1ULL;
        if (var_inc_ > (1ULL << 46)) {
            for (auto& a : activity_) a >>= 20;
            var_inc_ = std::max<std::uint64_t>(1ULL, var_inc_ >> 20);
        }
    }

    int propagate() {
        while (qhead_ < trail_.size()) {
            const int p = trail_[qhead_++];
            ++propagations_;
            const int false_lit = neg(p);
            auto& ws = watches_[static_cast<std::size_t>(false_lit)];
            std::size_t i = 0;
            std::size_t j = 0;
            while (i < ws.size()) {
                const int ci = ws[i++];
                auto& lits = clauses_[static_cast<std::size_t>(ci)].lits;
                if (lits[0] == false_lit) std::swap(lits[0], lits[1]);
                const int first = lits[0];
                if (is_true(first)) {
                    ws[j++] = ci;
                    continue;
                }
                bool moved = false;
                for (std::size_t k = 2; k < lits.size(); ++k) {
                    if (!is_false(lits[k])) {
                        lits[1] = lits[k];
                        lits[k] = false_lit;
                        watches_[static_cast<std::size_t>(lits[1])].push_back(ci);
                        moved = true;
                        break;
                    }
                }
                if (moved) continue;
                ws[j++] = ci;
                if (is_false(first)) {
                    while (i < ws.size()) ws[j++] = ws[i++];
                    ws.resize(j);
                    qhead_ = trail_.size();
                    return ci;
                }
                enqueue(first, ci);
            }
            ws.resize(j);
        }
        return -1;
    }

    void analyze(int confl_ci, std::vector<int>& out_learned, int& out_bt_level) {
        out_learned.clear();
        out_learned.push_back(-1);
        const int cur_lvl = current_level();
        int path_c = 0;
        int p = -1;
        int ci = confl_ci;
        std::size_t idx = trail_.size();
        if (++seen_stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            seen_stamp_ = 1;
        }

        do {
            const auto& lits = clauses_[static_cast<std::size_t>(ci)].lits;
            for (const int q : lits) {
                if (p != -1 && lit_var(q) == lit_var(p)) continue;
                const int v = lit_var(q);
                if (seen_[static_cast<std::size_t>(v)] != seen_stamp_ &&
                    level_[static_cast<std::size_t>(v)] > 0) {
                    bump_var_activity(v);
                    seen_[static_cast<std::size_t>(v)] = seen_stamp_;
                    if (level_[static_cast<std::size_t>(v)] >= cur_lvl) {
                        ++path_c;
                    } else {
                        out_learned.push_back(q);
                    }
                }
            }
            while (true) {
                --idx;
                p = trail_[idx];
                if (seen_[static_cast<std::size_t>(lit_var(p))] == seen_stamp_) break;
            }
            ci = reason_[static_cast<std::size_t>(lit_var(p))];
            seen_[static_cast<std::size_t>(lit_var(p))] = 0;
            --path_c;
        } while (path_c > 0);

        out_learned[0] = neg(p);
        if (out_learned.size() == 1) {
            out_bt_level = 0;
        } else {
            std::size_t max_i = 1;
            int max_lvl = level_[static_cast<std::size_t>(lit_var(out_learned[1]))];
            for (std::size_t k = 2; k < out_learned.size(); ++k) {
                const int lvl = level_[static_cast<std::size_t>(lit_var(out_learned[k]))];
                if (lvl > max_lvl) {
                    max_lvl = lvl;
                    max_i = k;
                }
            }
            std::swap(out_learned[1], out_learned[max_i]);
            out_bt_level = max_lvl;
        }
    }

    void analyze_final(int false_assumption, std::vector<int>& out_core) {
        out_core.clear();
        out_core.push_back(false_assumption);
        const int av = lit_var(false_assumption);
        if (trail_lim_.empty() || level_[static_cast<std::size_t>(av)] == 0) return;

        if (++seen_stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            seen_stamp_ = 1;
        }
        seen_[static_cast<std::size_t>(av)] = seen_stamp_;
        const std::size_t stop = trail_lim_[0];
        for (std::size_t i = trail_.size(); i-- > stop;) {
            const int lit = trail_[i];
            const int x = lit_var(lit);
            if (seen_[static_cast<std::size_t>(x)] == seen_stamp_) {
                const int r = reason_[static_cast<std::size_t>(x)];
                if (r == -1) {
                    out_core.push_back(lit);
                } else {
                    for (const int q : clauses_[static_cast<std::size_t>(r)].lits) {
                        const int qv = lit_var(q);
                        if (qv != x && level_[static_cast<std::size_t>(qv)] > 0) {
                            seen_[static_cast<std::size_t>(qv)] = seen_stamp_;
                        }
                    }
                }
                seen_[static_cast<std::size_t>(x)] = 0;
            }
        }
    }

    int pick_branch_lit() const {
        int best_var = -1;
        std::uint64_t best_act = 0;
        for (const int v : branch_order_) {
            if (assign_[static_cast<std::size_t>(v)] != -1) continue;
            const std::uint64_t act = activity_[static_cast<std::size_t>(v)];
            if (best_var == -1 || act > best_act) {
                best_var = v;
                best_act = act;
            }
        }
        if (best_var == -1) return -1;
        return saved_phase_[static_cast<std::size_t>(best_var)] ? pos_lit(best_var) : neg_lit(best_var);
    }

    int restart_base_ = 32;
    bool ok_ = true;
    std::vector<Clause> clauses_;
    std::vector<std::vector<int>> watches_;
    std::vector<int> assign_;
    std::vector<int> level_;
    std::vector<int> reason_;
    std::vector<int> saved_phase_;
    std::vector<int> trail_;
    std::vector<std::size_t> trail_lim_;
    std::size_t qhead_ = 0;
    std::vector<std::uint64_t> activity_;
    std::uint64_t var_inc_ = 1ULL << 16;
    std::vector<std::uint32_t> seen_;
    std::uint32_t seen_stamp_ = 0;
    std::vector<int> branch_order_;

    std::int64_t decisions_ = 0;
    std::int64_t propagations_ = 0;
    std::int64_t conflicts_ = 0;
    std::int64_t learned_clauses_ = 0;
    std::int64_t restarts_ = 0;
    std::int64_t backjumps_ = 0;
};

CdclSolver build_cdcl_for_graph(const ConflictGraph& graph, int restart_base) {
    const int n = static_cast<int>(graph.nets.size());
    // Linear-size Sinz sequential counter auxiliary variables for nets with k > 4 candidates.
    int aux_vars = 0;
    for (int i = 0; i < n; ++i) {
        const int k = static_cast<int>(graph.nets[static_cast<std::size_t>(i)].candidates.size());
        if (k > 4) aux_vars += (k - 1);
    }
    const int num_vars = graph.total_vars + n + aux_vars;
    CdclSolver solver(num_vars, restart_base);

    // Build deterministic cost-first canonical variable preference order.
    std::vector<int> branch_order;
    branch_order.reserve(static_cast<std::size_t>(graph.total_vars));
    for (int i = 0; i < n; ++i) {
        const auto& cands = graph.nets[static_cast<std::size_t>(i)].candidates;
        std::vector<int> local_idx(cands.size());
        std::iota(local_idx.begin(), local_idx.end(), 0);
        std::sort(local_idx.begin(), local_idx.end(), [&](int a, int b) {
            const auto& ca = cands[static_cast<std::size_t>(a)];
            const auto& cb = cands[static_cast<std::size_t>(b)];
            if (ca.via_count != cb.via_count) return ca.via_count < cb.via_count;
            if (ca.track_um != cb.track_um) return ca.track_um < cb.track_um;
            return ca.candidate_id < cb.candidate_id;
        });
        for (const int p : local_idx) {
            branch_order.push_back(graph.var_offset[static_cast<std::size_t>(i)] + p);
        }
    }
    solver.set_branch_order(std::move(branch_order));

    // Per-net clauses: conditional At-Least-One, deactivation implications, and At-Most-One.
    int next_aux = graph.total_vars + n;
    for (int i = 0; i < n; ++i) {
        const int act_v = graph.total_vars + i;
        const int base = graph.var_offset[static_cast<std::size_t>(i)];
        const int k = static_cast<int>(graph.nets[static_cast<std::size_t>(i)].candidates.size());

        std::vector<int> alo;
        alo.reserve(static_cast<std::size_t>(k) + 1);
        alo.push_back(CdclSolver::neg_lit(act_v));
        for (int p = 0; p < k; ++p) {
            const int v = base + p;
            alo.push_back(CdclSolver::pos_lit(v));
            // (~x_{i,p} v act_i): deactivating net i forces all its candidates false.
            solver.add_clause({CdclSolver::neg_lit(v), CdclSolver::pos_lit(act_v)});
        }
        solver.add_clause(std::move(alo));

        if (k <= 4) {
            // Pairwise At-Most-One for small k (at most 6 binary clauses, 0 aux vars).
            for (int p = 0; p < k; ++p) {
                for (int q = p + 1; q < k; ++q) {
                    solver.add_clause({CdclSolver::neg_lit(base + p), CdclSolver::neg_lit(base + q)});
                }
            }
        } else {
            // Sinz sequential counter linear-size O(k) At-Most-One encoding (arc-consistent under UP).
            const int s_base = next_aux;
            next_aux += (k - 1);
            for (int p = 0; p < k - 1; ++p) {
                // (~s_p v act_i): deactivating net i forces all aux vars false immediately.
                solver.add_clause({CdclSolver::neg_lit(s_base + p), CdclSolver::pos_lit(act_v)});
            }
            solver.add_clause({CdclSolver::neg_lit(base), CdclSolver::pos_lit(s_base)});
            for (int p = 1; p < k - 1; ++p) {
                solver.add_clause({CdclSolver::neg_lit(base + p), CdclSolver::pos_lit(s_base + p)});
                solver.add_clause({CdclSolver::neg_lit(s_base + p - 1), CdclSolver::pos_lit(s_base + p)});
                solver.add_clause({CdclSolver::neg_lit(base + p), CdclSolver::neg_lit(s_base + p - 1)});
            }
            solver.add_clause({CdclSolver::neg_lit(base + k - 1), CdclSolver::neg_lit(s_base + k - 2)});
        }
    }

    // Pairwise inter-net conflict clauses (~v_a v ~v_b), each added once for v_a < v_b.
    for (int va = 0; va < graph.total_vars; ++va) {
        for (const int vb : graph.adj[static_cast<std::size_t>(va)]) {
            if (va < vb) {
                solver.add_clause({CdclSolver::neg_lit(va), CdclSolver::neg_lit(vb)});
            }
        }
    }

    return solver;
}

std::vector<int> core_lits_to_net_indices(const std::vector<int>& core_lits, int total_vars, int num_nets) {
    std::vector<int> idxs;
    idxs.reserve(core_lits.size());
    for (const int lit : core_lits) {
        if (CdclSolver::lit_sign(lit)) continue;  // only positive activation assumptions
        const int v = CdclSolver::lit_var(lit);
        if (v >= total_vars && v < total_vars + num_nets) {
            idxs.push_back(v - total_vars);
        }
    }
    std::sort(idxs.begin(), idxs.end());
    idxs.erase(std::unique(idxs.begin(), idxs.end()), idxs.end());
    return idxs;
}

// Extract minimal UNSAT core (in normalized net indices) using an existing CdclSolver
// (reusing its learned clauses soundly) starting from an initial UNSAT core `initial_core`.
bool minimize_unsat_core_indices(const ConflictGraph& graph,
                                 CdclSolver& solver,
                                 std::vector<int>& core_indices,
                                 std::int64_t max_decisions_total) {
    const int n = static_cast<int>(graph.nets.size());
    if (core_indices.size() <= 1) return true;

    std::vector<std::uint8_t> in_core(static_cast<std::size_t>(n), 0);
    for (const int idx : core_indices) in_core[static_cast<std::size_t>(idx)] = 1;

    const std::vector<int> snapshot = core_indices;  // already sorted ascending by net_id
    std::vector<int> model;
    std::vector<int> sub_core_lits;
    std::vector<int> assumptions;
    assumptions.reserve(static_cast<std::size_t>(n));
    bool proved_minimal = true;

    for (const int drop_idx : snapshot) {
        if (!in_core[static_cast<std::size_t>(drop_idx)]) continue;

        assumptions.clear();
        for (int i = 0; i < n; ++i) {
            if (i != drop_idx && in_core[static_cast<std::size_t>(i)]) {
                assumptions.push_back(CdclSolver::pos_lit(graph.total_vars + i));
            }
        }
        for (int i = 0; i < n; ++i) {
            if (i == drop_idx || !in_core[static_cast<std::size_t>(i)]) {
                assumptions.push_back(CdclSolver::neg_lit(graph.total_vars + i));
            }
        }

        const auto outcome = solver.solve(assumptions, max_decisions_total, model, sub_core_lits);
        if (outcome == CdclSolver::SolveOutcome::BudgetExceeded) {
            proved_minimal = false;
            break;
        }
        if (outcome == CdclSolver::SolveOutcome::Unsat) {
            // drop_idx is redundant; shrink in_core to the even tighter returned core if non-empty.
            in_core[static_cast<std::size_t>(drop_idx)] = 0;
            const auto tighter = core_lits_to_net_indices(sub_core_lits, graph.total_vars, n);
            if (!tighter.empty()) {
                std::fill(in_core.begin(), in_core.end(), std::uint8_t{0});
                for (const int idx : tighter) in_core[static_cast<std::size_t>(idx)] = 1;
            }
        }
        // If SAT, drop_idx is necessary; keep in_core[drop_idx] == 1.
    }

    core_indices.clear();
    for (int i = 0; i < n; ++i) {
        if (in_core[static_cast<std::size_t>(i)]) core_indices.push_back(i);
    }
    return proved_minimal;
}

// ---------------------------------------------------------------------------
// Connected-Component Weighted Branch-and-Bound (Full Optimal & MaxSAT Partial)
// ---------------------------------------------------------------------------

std::vector<std::vector<int>> net_connected_components(const ConflictGraph& graph) {
    const int n = static_cast<int>(graph.nets.size());
    std::vector<int> var_to_net(static_cast<std::size_t>(graph.total_vars), -1);
    for (int i = 0; i < n; ++i) {
        const int b = graph.var_offset[static_cast<std::size_t>(i)];
        const int e = graph.var_offset[static_cast<std::size_t>(i + 1)];
        for (int v = b; v < e; ++v) var_to_net[static_cast<std::size_t>(v)] = i;
    }
    std::vector<std::vector<int>> net_adj(static_cast<std::size_t>(n));
    for (int v = 0; v < graph.total_vars; ++v) {
        const int na = var_to_net[static_cast<std::size_t>(v)];
        for (const int u : graph.adj[static_cast<std::size_t>(v)]) {
            const int nb = var_to_net[static_cast<std::size_t>(u)];
            if (na != nb) net_adj[static_cast<std::size_t>(na)].push_back(nb);
        }
    }
    for (auto& row : net_adj) {
        std::sort(row.begin(), row.end());
        row.erase(std::unique(row.begin(), row.end()), row.end());
    }

    std::vector<std::uint8_t> visited(static_cast<std::size_t>(n), 0);
    std::vector<std::vector<int>> comps;
    for (int i = 0; i < n; ++i) {
        if (visited[static_cast<std::size_t>(i)]) continue;
        std::vector<int> comp;
        std::queue<int> q;
        visited[static_cast<std::size_t>(i)] = 1;
        q.push(i);
        while (!q.empty()) {
            const int u = q.front();
            q.pop();
            comp.push_back(u);
            for (const int w : net_adj[static_cast<std::size_t>(u)]) {
                if (!visited[static_cast<std::size_t>(w)]) {
                    visited[static_cast<std::size_t>(w)] = 1;
                    q.push(w);
                }
            }
        }
        std::sort(comp.begin(), comp.end());
        comps.push_back(std::move(comp));
    }
    return comps;
}

struct ComponentBnB {
    const ConflictGraph& graph;
    const std::vector<int>& comp;  // sorted ascending normalized net indices
    std::vector<int> net_to_local;
    std::vector<std::vector<int>> cand_order;  // per local net: candidate indices sorted by cost
    std::vector<int> conflict_degree;          // per local net
    std::vector<int> var_to_local_net;

    // Search state
    std::vector<int> chosen;          // -1 = unfixed, -2 = explicitly unrouted, >= 0 = cand_idx
    std::vector<int> avail_count;     // surviving candidates per local net
    std::vector<int> elim_count;      // > 0 means candidate var eliminated
    std::vector<int> elim_trail;      // trail of eliminated candidate vars (for O(touched) undo)
    std::vector<int> core_local;      // local indices of known UNSAT core inside this component (if any)

    // Best incumbent
    int best_routed = -1;
    int best_vias = std::numeric_limits<int>::max();
    std::int64_t best_track = std::numeric_limits<std::int64_t>::max();
    std::vector<int> best_choice;     // -1 = unrouted, >= 0 = cand_idx

    std::int64_t& decisions;
    std::int64_t max_decisions;
    bool budget_hit = false;

    ComponentBnB(const ConflictGraph& g,
                 const std::vector<int>& c,
                 const std::vector<int>& unsat_core_net_indices,
                 std::int64_t& dec_counter,
                 std::int64_t max_dec)
        : graph(g),
          comp(c),
          net_to_local(g.nets.size(), -1),
          cand_order(c.size()),
          conflict_degree(c.size(), 0),
          var_to_local_net(static_cast<std::size_t>(g.total_vars), -1),
          chosen(c.size(), -1),
          avail_count(c.size(), 0),
          elim_count(static_cast<std::size_t>(g.total_vars), 0),
          best_choice(c.size(), -1),
          decisions(dec_counter),
          max_decisions(max_dec) {
        const int m = static_cast<int>(comp.size());
        for (int li = 0; li < m; ++li) {
            const int ni = comp[static_cast<std::size_t>(li)];
            net_to_local[static_cast<std::size_t>(ni)] = li;
            const auto& cands = graph.nets[static_cast<std::size_t>(ni)].candidates;
            avail_count[static_cast<std::size_t>(li)] = static_cast<int>(cands.size());
            cand_order[static_cast<std::size_t>(li)].resize(cands.size());
            std::iota(cand_order[static_cast<std::size_t>(li)].begin(),
                      cand_order[static_cast<std::size_t>(li)].end(), 0);
            std::sort(cand_order[static_cast<std::size_t>(li)].begin(),
                      cand_order[static_cast<std::size_t>(li)].end(), [&](int a, int b) {
                          const auto& ca = cands[static_cast<std::size_t>(a)];
                          const auto& cb = cands[static_cast<std::size_t>(b)];
                          if (ca.via_count != cb.via_count) return ca.via_count < cb.via_count;
                          if (ca.track_um != cb.track_um) return ca.track_um < cb.track_um;
                          if (ca.candidate_id != cb.candidate_id) return ca.candidate_id < cb.candidate_id;
                          return ca.source_candidate_index < cb.source_candidate_index;
                      });
            const int base = graph.var_offset[static_cast<std::size_t>(ni)];
            for (std::size_t p = 0; p < cands.size(); ++p) {
                const int v = base + static_cast<int>(p);
                var_to_local_net[static_cast<std::size_t>(v)] = li;
                conflict_degree[static_cast<std::size_t>(li)] += static_cast<int>(graph.adj[static_cast<std::size_t>(v)].size());
            }
        }
        // Check if the entire known UNSAT core lies inside this component.
        if (!unsat_core_net_indices.empty()) {
            bool all_in = true;
            std::vector<int> local_core;
            for (const int ni : unsat_core_net_indices) {
                const int li = net_to_local[static_cast<std::size_t>(ni)];
                if (li < 0) {
                    all_in = false;
                    break;
                }
                local_core.push_back(li);
            }
            if (all_in) core_local = std::move(local_core);
        }
    }

    bool canonical_better(const std::vector<int>& a, const std::vector<int>& b) const {
        const int m = static_cast<int>(comp.size());
        for (int li = 0; li < m; ++li) {
            const int pa = a[static_cast<std::size_t>(li)] >= 0 ? a[static_cast<std::size_t>(li)] : -1;
            const int pb = b[static_cast<std::size_t>(li)] >= 0 ? b[static_cast<std::size_t>(li)] : -1;
            if (pa == pb) continue;
            if (pa >= 0 && pb < 0) return true;
            if (pa < 0 && pb >= 0) return false;
            const auto& cands = graph.nets[static_cast<std::size_t>(comp[static_cast<std::size_t>(li)])].candidates;
            const auto& ca = cands[static_cast<std::size_t>(pa)];
            const auto& cb = cands[static_cast<std::size_t>(pb)];
            if (ca.candidate_id != cb.candidate_id) return ca.candidate_id < cb.candidate_id;
            return ca.source_candidate_index < cb.source_candidate_index;
        }
        return false;
    }

    void consider_incumbent(int routed, int vias, std::int64_t track, const std::vector<int>& cand_choice) {
        bool better = false;
        if (routed != best_routed) {
            better = routed > best_routed;
        } else if (vias != best_vias) {
            better = vias < best_vias;
        } else if (track != best_track) {
            better = track < best_track;
        } else {
            better = canonical_better(cand_choice, best_choice);
        }
        if (better) {
            best_routed = routed;
            best_vias = vias;
            best_track = track;
            best_choice.resize(comp.size());
            for (std::size_t li = 0; li < comp.size(); ++li) {
                best_choice[li] = cand_choice[li] >= 0 ? cand_choice[li] : -1;
            }
        }
    }

    void apply_choice_eliminations(int li, int cand_idx) {
        const int ni = comp[static_cast<std::size_t>(li)];
        const int v = graph.var_offset[static_cast<std::size_t>(ni)] + cand_idx;
        for (const int u : graph.adj[static_cast<std::size_t>(v)]) {
            const int lj = var_to_local_net[static_cast<std::size_t>(u)];
            if (lj < 0) continue;
            if (elim_count[static_cast<std::size_t>(u)]++ == 0) {
                --avail_count[static_cast<std::size_t>(lj)];
            }
            elim_trail.push_back(u);
        }
    }

    void undo_eliminations(std::size_t saved_trail_size) {
        while (elim_trail.size() > saved_trail_size) {
            const int u = elim_trail.back();
            elim_trail.pop_back();
            const int lj = var_to_local_net[static_cast<std::size_t>(u)];
            if (--elim_count[static_cast<std::size_t>(u)] == 0) {
                ++avail_count[static_cast<std::size_t>(lj)];
            }
        }
    }

    // Exact full-routing branch-and-bound (all nets in `comp` must be routed).
    void dfs_full(int fixed_count, int cur_vias, std::int64_t cur_track) {
        if (budget_hit) return;
        const int m = static_cast<int>(comp.size());
        const std::size_t saved_trail = elim_trail.size();
        std::vector<int> forced_locals;

        // Unit propagation: any unfixed net with 1 surviving candidate is forced.
        while (true) {
            bool propagated = false;
            for (int li = 0; li < m; ++li) {
                if (chosen[static_cast<std::size_t>(li)] != -1) continue;
                const int av = avail_count[static_cast<std::size_t>(li)];
                if (av == 0) {
                    for (const int fl : forced_locals) chosen[static_cast<std::size_t>(fl)] = -1;
                    undo_eliminations(saved_trail);
                    return;
                }
                if (av == 1) {
                    const int ni = comp[static_cast<std::size_t>(li)];
                    const int base = graph.var_offset[static_cast<std::size_t>(ni)];
                    int sole_p = -1;
                    for (const int p : cand_order[static_cast<std::size_t>(li)]) {
                        if (elim_count[static_cast<std::size_t>(base + p)] == 0) {
                            sole_p = p;
                            break;
                        }
                    }
                    const auto& c = graph.nets[static_cast<std::size_t>(ni)].candidates[static_cast<std::size_t>(sole_p)];
                    chosen[static_cast<std::size_t>(li)] = sole_p;
                    forced_locals.push_back(li);
                    ++fixed_count;
                    cur_vias += c.via_count;
                    cur_track += c.track_um;
                    apply_choice_eliminations(li, sole_p);
                    propagated = true;
                }
            }
            if (!propagated) break;
        }

        if (fixed_count == m) {
            consider_incumbent(m, cur_vias, cur_track, chosen);
            for (const int fl : forced_locals) chosen[static_cast<std::size_t>(fl)] = -1;
            undo_eliminations(saved_trail);
            return;
        }

        // Admissible lower bound over unfixed nets.
        int lb_vias = 0;
        std::int64_t lb_track_at_min_via = 0;
        int pick_li = -1;
        int pick_av = std::numeric_limits<int>::max();
        int pick_deg = -1;

        for (int li = 0; li < m; ++li) {
            if (chosen[static_cast<std::size_t>(li)] != -1) continue;
            const int av = avail_count[static_cast<std::size_t>(li)];
            const int ni = comp[static_cast<std::size_t>(li)];
            const int base = graph.var_offset[static_cast<std::size_t>(ni)];
            const auto& cands = graph.nets[static_cast<std::size_t>(ni)].candidates;
            // cand_order is sorted ascending by (via_count, track_um, ...), so the first
            // surviving candidate achieves both the minimum via_count and the minimum track_um
            // at that minimum via_count!
            for (const int p : cand_order[static_cast<std::size_t>(li)]) {
                if (elim_count[static_cast<std::size_t>(base + p)] == 0) {
                    lb_vias += cands[static_cast<std::size_t>(p)].via_count;
                    lb_track_at_min_via += cands[static_cast<std::size_t>(p)].track_um;
                    break;
                }
            }
            const int deg = conflict_degree[static_cast<std::size_t>(li)];
            if (av < pick_av || (av == pick_av && deg > pick_deg)) {
                pick_av = av;
                pick_deg = deg;
                pick_li = li;
            }
        }

        if (cur_vias + lb_vias > best_vias ||
            (cur_vias + lb_vias == best_vias && cur_track + lb_track_at_min_via > best_track)) {
            for (const int fl : forced_locals) chosen[static_cast<std::size_t>(fl)] = -1;
            undo_eliminations(saved_trail);
            return;
        }

        const int pick_ni = comp[static_cast<std::size_t>(pick_li)];
        const int pick_base = graph.var_offset[static_cast<std::size_t>(pick_ni)];
        const auto& pick_cands = graph.nets[static_cast<std::size_t>(pick_ni)].candidates;
        // Subtract pick_li's own contribution from lower bound for per-branch bound check.
        int pick_min_vias = 0;
        std::int64_t pick_min_track = 0;
        for (const int p : cand_order[static_cast<std::size_t>(pick_li)]) {
            if (elim_count[static_cast<std::size_t>(pick_base + p)] == 0) {
                pick_min_vias = pick_cands[static_cast<std::size_t>(p)].via_count;
                pick_min_track = pick_cands[static_cast<std::size_t>(p)].track_um;
                break;
            }
        }
        const int rest_lb_vias = lb_vias - pick_min_vias;
        const std::int64_t rest_lb_track = lb_track_at_min_via - pick_min_track;

        for (const int p : cand_order[static_cast<std::size_t>(pick_li)]) {
            if (elim_count[static_cast<std::size_t>(pick_base + p)] != 0) continue;
            const auto& c = pick_cands[static_cast<std::size_t>(p)];
            const int next_vias = cur_vias + c.via_count;
            const std::int64_t next_track = cur_track + c.track_um;
            if (next_vias + rest_lb_vias > best_vias) break;  // cand_order is non-decreasing in via_count
            if (next_vias + rest_lb_vias == best_vias && next_track + rest_lb_track > best_track) continue;

            if (decisions >= max_decisions) {
                budget_hit = true;
                break;
            }
            ++decisions;
            const std::size_t branch_trail = elim_trail.size();
            chosen[static_cast<std::size_t>(pick_li)] = p;
            apply_choice_eliminations(pick_li, p);
            dfs_full(fixed_count + 1, next_vias, next_track);
            chosen[static_cast<std::size_t>(pick_li)] = -1;
            undo_eliminations(branch_trail);
            if (budget_hit) break;
        }

        for (const int fl : forced_locals) chosen[static_cast<std::size_t>(fl)] = -1;
        undo_eliminations(saved_trail);
    }

    void seed_greedy_partial() {
        const int m = static_cast<int>(comp.size());
        std::vector<int> order(static_cast<std::size_t>(m));
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            if (avail_count[static_cast<std::size_t>(a)] != avail_count[static_cast<std::size_t>(b)]) {
                return avail_count[static_cast<std::size_t>(a)] < avail_count[static_cast<std::size_t>(b)];
            }
            return a < b;
        });

        const std::size_t saved_trail = elim_trail.size();
        std::vector<int> greedy_choice(static_cast<std::size_t>(m), -1);
        int routed = 0;
        int vias = 0;
        std::int64_t track = 0;
        for (const int li : order) {
            const int ni = comp[static_cast<std::size_t>(li)];
            const int base = graph.var_offset[static_cast<std::size_t>(ni)];
            const auto& cands = graph.nets[static_cast<std::size_t>(ni)].candidates;
            for (const int p : cand_order[static_cast<std::size_t>(li)]) {
                if (elim_count[static_cast<std::size_t>(base + p)] == 0) {
                    greedy_choice[static_cast<std::size_t>(li)] = p;
                    ++routed;
                    vias += cands[static_cast<std::size_t>(p)].via_count;
                    track += cands[static_cast<std::size_t>(p)].track_um;
                    apply_choice_eliminations(li, p);
                    break;
                }
            }
        }
        consider_incumbent(routed, vias, track, greedy_choice);
        undo_eliminations(saved_trail);
    }

    // Exact MaxSAT partial branch-and-bound: maximize routed nets, then minimize (vias, track_um).
    void dfs_partial(int cur_routed, int cur_vias, std::int64_t cur_track) {
        if (budget_hit) return;
        const int m = static_cast<int>(comp.size());

        int rem_possible = 0;
        int lb_vias_all = 0;
        std::int64_t lb_track_all = 0;
        int pick_li = -1;
        int pick_av = std::numeric_limits<int>::max();
        int pick_deg = -1;

        for (int li = 0; li < m; ++li) {
            if (chosen[static_cast<std::size_t>(li)] != -1) continue;
            const int av = avail_count[static_cast<std::size_t>(li)];
            if (av == 0) continue;
            ++rem_possible;
            const int ni = comp[static_cast<std::size_t>(li)];
            const int base = graph.var_offset[static_cast<std::size_t>(ni)];
            const auto& cands = graph.nets[static_cast<std::size_t>(ni)].candidates;
            for (const int p : cand_order[static_cast<std::size_t>(li)]) {
                if (elim_count[static_cast<std::size_t>(base + p)] == 0) {
                    lb_vias_all += cands[static_cast<std::size_t>(p)].via_count;
                    lb_track_all += cands[static_cast<std::size_t>(p)].track_um;
                    break;
                }
            }
            const int deg = conflict_degree[static_cast<std::size_t>(li)];
            if (av < pick_av || (av == pick_av && deg > pick_deg)) {
                pick_av = av;
                pick_deg = deg;
                pick_li = li;
            }
        }

        if (rem_possible == 0) {
            consider_incumbent(cur_routed, cur_vias, cur_track, chosen);
            return;
        }

        int ub_routed = cur_routed + rem_possible;
        bool core_active = false;
        if (!core_local.empty()) {
            core_active = true;
            for (const int cl : core_local) {
                const int st = chosen[static_cast<std::size_t>(cl)];
                if (st == -2 || (st == -1 && avail_count[static_cast<std::size_t>(cl)] == 0)) {
                    core_active = false;
                    break;
                }
            }
            if (core_active) --ub_routed;
        }

        if (ub_routed < best_routed) return;
        if (!core_active && ub_routed == best_routed) {
            // Every remaining routable net must be routed to match best_routed.
            if (cur_vias + lb_vias_all > best_vias ||
                (cur_vias + lb_vias_all == best_vias && cur_track + lb_track_all > best_track)) {
                return;
            }
        }

        const int pick_ni = comp[static_cast<std::size_t>(pick_li)];
        const int pick_base = graph.var_offset[static_cast<std::size_t>(pick_ni)];
        const auto& pick_cands = graph.nets[static_cast<std::size_t>(pick_ni)].candidates;

        // Branch 1..K: route pick_li using each surviving candidate in ascending cost order.
        for (const int p : cand_order[static_cast<std::size_t>(pick_li)]) {
            if (elim_count[static_cast<std::size_t>(pick_base + p)] != 0) continue;
            if (decisions >= max_decisions) {
                budget_hit = true;
                return;
            }
            ++decisions;
            const auto& c = pick_cands[static_cast<std::size_t>(p)];
            const std::size_t saved_trail = elim_trail.size();
            chosen[static_cast<std::size_t>(pick_li)] = p;
            apply_choice_eliminations(pick_li, p);
            dfs_partial(cur_routed + 1, cur_vias + c.via_count, cur_track + c.track_um);
            chosen[static_cast<std::size_t>(pick_li)] = -1;
            undo_eliminations(saved_trail);
            if (budget_hit) return;
        }

        // Branch K+1: leave pick_li unrouted, only if skipping it can still match best_routed.
        if (cur_routed + (rem_possible - 1) >= best_routed) {
            if (decisions >= max_decisions) {
                budget_hit = true;
                return;
            }
            ++decisions;
            chosen[static_cast<std::size_t>(pick_li)] = -2;
            dfs_partial(cur_routed, cur_vias, cur_track);
            chosen[static_cast<std::size_t>(pick_li)] = -1;
        }
    }
};

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (const char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

int count_on_board_pads(const Board& board, int net_id) {
    int count = 0;
    for (const int pad_idx : board.nets[static_cast<std::size_t>(net_id)].pads) {
        if (pad_idx >= 0 && pad_idx < static_cast<int>(board.pads.size()) &&
            board.pad_place(board.pads[static_cast<std::size_t>(pad_idx)]) == PadPlace::OnBoard) {
            ++count;
        }
    }
    return count;
}

struct ConnectionRequirement {
    int count;
    bool fanout;
};

// Compute default required connections matching GridRouter::plan_fanout() / export_result().
ConnectionRequirement default_required_connections(const Board& board, const RouterOptions& router_opt, int net_id) {
    const Net& net = board.nets[static_cast<std::size_t>(net_id)];
    const bool skipped =
        std::find(router_opt.skip_nets.begin(), router_opt.skip_nets.end(), net.name) != router_opt.skip_nets.end();
    if (skipped && router_opt.plane_fanout_um > 0.0 && net.via >= 0) {
        std::vector<const Plane*> net_planes;
        for (const auto& pl : board.planes) {
            if (pl.net == net_id) net_planes.push_back(&pl);
        }
        if (!net_planes.empty()) {
            int fanout_count = 0;
            for (const int pad_idx : net.pads) {
                if (pad_idx < 0 || pad_idx >= static_cast<int>(board.pads.size())) continue;
                const Pad& pad = board.pads[static_cast<std::size_t>(pad_idx)];
                if (board.pad_place(pad) != PadPlace::OnBoard || pad.copper.empty()) continue;
                bool on_plane = false;
                for (const auto& cs : pad.copper) {
                    for (const Plane* pl : net_planes) {
                        if (cs.layer == -1 || cs.layer == pl->layer) on_plane = true;
                    }
                }
                if (!on_plane) ++fanout_count;
            }
            return {fanout_count, fanout_count > 0};
        }
    }
    return {skipped ? 0 : std::max(0, count_on_board_pads(board, net_id) - 1), false};
}

bool polyline_boundary_closer_than(const std::vector<Vec2>& a, const std::vector<Vec2>& b, double limit) {
    const std::size_t na = a.size();
    const std::size_t nb = b.size();
    for (std::size_t i = 0; i < na; ++i) {
        const Vec2 a0 = a[i];
        const Vec2 a1 = a[(i + 1) % na];
        for (std::size_t j = 0; j < nb; ++j) {
            if (dist_segment_segment(a0, a1, b[j], b[(j + 1) % nb]) <= limit) return true;
        }
    }
    return false;
}

bool segment_hits_polyline(Vec2 p0, Vec2 p1, const std::vector<Vec2>& poly, double limit) {
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (dist_segment_segment(p0, p1, poly[i], poly[(i + 1) % n]) <= limit) return true;
    }
    return false;
}

bool point_strictly_in_plane(Vec2 p, const Plane& pl) {
    if (!point_in_polygon(p, pl.outline) || dist_point_polyline_closed(p, pl.outline) <= kZeroGap) return false;
    for (const auto& win : pl.windows) {
        if (win.size() < 3) continue;
        if (point_in_polygon(p, win) || dist_point_polyline_closed(p, win) <= kZeroGap) return false;
    }
    return true;
}

bool segment_strictly_in_plane(Vec2 a, Vec2 b, const Plane& pl) {
    if (!point_strictly_in_plane(a, pl) || !point_strictly_in_plane(b, pl)) return false;
    if (segment_hits_polyline(a, b, pl.outline, kZeroGap)) return false;
    for (const auto& win : pl.windows) {
        if (win.size() < 3) continue;
        if (segment_hits_polyline(a, b, win, kZeroGap)) return false;
    }
    return true;
}

// True iff `pl.outline \ union(pl.windows)` is provably a single path-connected island:
// no windows, or every window lies strictly inside `pl.outline` and all windows are pairwise
// strictly disjoint. When false (e.g., an edge-to-edge splitting window), plane contacts are
// joined only along verified interior-staying segments inside the plane copper.
bool plane_is_provably_single_island(const Plane& pl) {
    std::vector<const std::vector<Vec2>*> wins;
    for (const auto& w : pl.windows) {
        if (w.size() >= 3) wins.push_back(&w);
    }
    if (wins.empty()) return true;
    for (const auto* w : wins) {
        for (const Vec2& v : *w) {
            if (!point_in_polygon(v, pl.outline)) return false;
        }
        if (polyline_boundary_closer_than(*w, pl.outline, kZeroGap)) return false;
    }
    for (std::size_t i = 0; i < wins.size(); ++i) {
        for (std::size_t j = i + 1; j < wins.size(); ++j) {
            if (polyline_boundary_closer_than(*wins[i], *wins[j], kZeroGap)) return false;
            if (point_in_polygon((*wins[i])[0], *wins[j]) || point_in_polygon((*wins[j])[0], *wins[i])) return false;
        }
    }
    return true;
}

bool shape_interior_point_in_plane(const Shape& s, const Plane& pl, Vec2& out_pt) {
    // A vertex average can fall in a concavity, and a hole can remove any sample.
    auto contact = [&](Vec2 p) {
        if (!point_strictly_in_plane(p, pl) || !point_in_shape(p, s)) return false;
        out_pt = p;
        return true;
    };
    switch (s.kind) {
        case Shape::Kind::Circle:
            return contact(s.a);
        case Shape::Kind::Capsule: {
            const Vec2 mid{(s.a.x + s.b.x) * 0.5, (s.a.y + s.b.y) * 0.5};
            return contact(s.a) || contact(s.b) || contact(mid);
        }
        case Shape::Kind::Polygon: {
            if (s.pts.empty()) return false;
            Vec2 c{0.0, 0.0};
            for (const Vec2& p : s.pts) c = c + p;
            c = c * (1.0 / static_cast<double>(s.pts.size()));
            if (contact(c)) return true;
            for (const Vec2& p : s.pts) {
                if (contact(p)) return true;
            }
            return false;
        }
    }
    return false;
}

// Compute per-on-board-pad physical copper component IDs and routed connection count at
// SES-quantized precision. Returns false if the net has no on-board pads or any on-board pad
// lacks copper shapes.
bool net_copper_pad_components(const Board& board,
                               const RouteResult& candidate,
                               int net_id,
                               std::vector<int>& out_pad_comp,
                               int& out_routed_pairs,
                               bool& out_all_connected) {
    out_pad_comp.clear();
    out_routed_pairs = 0;
    out_all_connected = false;

    struct CopperPiece {
        int layer_top = 0;  // inclusive copper layer span [layer_top, layer_bot]
        int layer_bot = 0;
        Shape shape;
        Box bbox;
        int pad = -1;       // 0..on_board_pads-1 for pad shapes, -1 otherwise
        bool is_plane = false;
    };

    const NetRoute& nr = candidate.nets[static_cast<std::size_t>(net_id)];
    if (nr.connections <= 0) {
        out_all_connected = true;
        return true;
    }

    const Net& net = board.nets[static_cast<std::size_t>(net_id)];
    std::vector<int> on_board_pads;
    on_board_pads.reserve(net.pads.size());
    for (const int pad_idx : net.pads) {
        if (pad_idx >= 0 && pad_idx < static_cast<int>(board.pads.size()) &&
            board.pad_place(board.pads[static_cast<std::size_t>(pad_idx)]) == PadPlace::OnBoard) {
            on_board_pads.push_back(pad_idx);
        }
    }
    if (on_board_pads.empty()) return false;

    const int nl = static_cast<int>(board.layers.size());
    const int max_layer = std::max(0, nl - 1);
    const double upu = board.units_per_um();

    std::vector<CopperPiece> items;
    auto push_span_shape = [&](int lo, int hi, Shape s, int pad_local, bool is_plane = false) {
        if (lo > hi) std::swap(lo, hi);
        const Box bb = s.bbox();
        items.push_back(CopperPiece{lo, hi, std::move(s), bb, pad_local, is_plane});
    };

    for (std::size_t k = 0; k < on_board_pads.size(); ++k) {
        const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[k])];
        // Pads with missing DSN padstack copper cannot be certified as connected.
        if (pad.copper.empty()) return false;
        for (const auto& cs : pad.copper) {
            const int lo = cs.layer < 0 ? 0 : cs.layer;
            const int hi = cs.layer < 0 ? max_layer : cs.layer;
            push_span_shape(lo, hi, cs.shape, static_cast<int>(k), false);
        }
    }

    auto add_wire_segments = [&](int layer, double width, const std::vector<Vec2>& pts) {
        // Matches src/ses_writer.cpp:70: wires with fewer than 2 points or non-positive SES width are invalid.
        if (pts.size() < 2 || layer < 0 || layer >= nl || !valid_ses_wire_width(width, upu)) return;
        const double q_width = quantize_ses_scalar(width, upu);
        const double r = std::max(0.0, q_width * 0.5);
        for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
            const Vec2 a = quantize_ses_vec(pts[k], upu);
            const Vec2 b = quantize_ses_vec(pts[k + 1], upu);
            push_span_shape(layer, layer, Shape::capsule(a, b, r), -1, false);
        }
    };

    auto add_via_conductor = [&](int padstack, Vec2 pos, LayerSpan sp) {
        if (padstack < 0 || padstack >= static_cast<int>(board.vias.size())) return;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(padstack)];
        const Vec2 q_pos = quantize_ses_vec(pos, upu);
        push_span_shape(sp.from, sp.to, Shape::circle(q_pos, std::max(0.0, vp.diameter * 0.5)), -1, false);
    };

    for (const auto& w : nr.wires) add_wire_segments(w.layer, w.width, w.pts);
    for (const auto& v : nr.vias) {
        if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) continue;
        add_via_conductor(v.padstack, v.pos,
                          connectivity_via_span(board, board.vias[static_cast<std::size_t>(v.padstack)]));
    }

    auto add_fixed_wire = [&](const FixedWire& fw) {
        if (fw.net != net_id) return;
        add_wire_segments(fw.layer, fw.width, fw.pts);
    };
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) {
        if (i >= candidate.fixed_wire_removed.size() || !candidate.fixed_wire_removed[i]) {
            add_fixed_wire(board.fixed_wires[i]);
        }
    }
    for (const auto& part : candidate.fixed_wire_kept_parts) add_fixed_wire(part.second);
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) {
        const FixedVia& fv = board.fixed_vias[i];
        if (fv.net == net_id && (i >= candidate.fixed_via_removed.size() || !candidate.fixed_via_removed[i])) {
            add_via_conductor(fv.padstack, fv.pos, fixed_via_connectivity_span(board, fv));
        }
    }

    const std::size_t non_plane_count = items.size();

    // Same-net copper planes (Board::planes). Whole / strictly-interior-window planes are provably
    // a single connected island; potentially split planes (e.g., edge-to-edge window cuts) only join
    // contacts connected by verified interior-staying segments inside the remaining plane copper.
    std::vector<const Plane*> split_planes;
    for (const auto& pl : board.planes) {
        if (pl.net != net_id || pl.layer < 0 || pl.layer >= nl || pl.outline.size() < 3) continue;
        if (plane_is_provably_single_island(pl)) {
            Shape poly = Shape::polygon(pl.outline);
            for (const auto& win : pl.windows) {
                if (win.size() >= 3) poly.holes.push_back(Shape::polygon(win));
            }
            push_span_shape(pl.layer, pl.layer, std::move(poly), -1, true);
        } else {
            split_planes.push_back(&pl);
        }
    }

    std::vector<int> parent(items.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto find_root = [&](int x) {
        int r = x;
        while (parent[static_cast<std::size_t>(r)] != r) r = parent[static_cast<std::size_t>(r)];
        while (parent[static_cast<std::size_t>(x)] != r) {
            const int nxt = parent[static_cast<std::size_t>(x)];
            parent[static_cast<std::size_t>(x)] = r;
            x = nxt;
        }
        return r;
    };
    auto unite = [&](int a, int b) {
        const int ra = find_root(a);
        const int rb = find_root(b);
        if (ra != rb) parent[static_cast<std::size_t>(ra)] = rb;
    };

    // All copper shapes of one pad form a single conductor.
    std::vector<int> first_pad_shape(on_board_pads.size(), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const int p = items[i].pad;
        if (p < 0) continue;
        if (first_pad_shape[static_cast<std::size_t>(p)] < 0) {
            first_pad_shape[static_cast<std::size_t>(p)] = static_cast<int>(i);
        } else {
            unite(static_cast<int>(i), first_pad_shape[static_cast<std::size_t>(p)]);
        }
    }

    std::vector<std::uint8_t> touches_plane(items.size(), 0);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].is_plane) touches_plane[i] = 1;
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            const auto& a = items[i];
            const auto& b = items[j];
            if (std::max(a.layer_top, b.layer_top) > std::min(a.layer_bot, b.layer_bot)) continue;
            if (!boxes_within(a.bbox, b.bbox, kZeroGap)) continue;
            if (dist_shape_shape(a.shape, b.shape) <= kZeroGap) {
                unite(static_cast<int>(i), static_cast<int>(j));
            }
        }
    }

    // For potentially split planes, conservatively connect only contacts on the same island
    // joined by an interior-staying segment wholly inside `pl.outline \ union(pl.windows)`.
    for (const Plane* pl : split_planes) {
        std::vector<std::pair<std::size_t, Vec2>> contacts;
        for (std::size_t i = 0; i < non_plane_count; ++i) {
            if (pl->layer < items[i].layer_top || pl->layer > items[i].layer_bot) continue;
            Vec2 pt{};
            if (shape_interior_point_in_plane(items[i].shape, *pl, pt)) {
                touches_plane[i] = 1;
                contacts.emplace_back(i, pt);
            }
        }
        for (std::size_t a = 0; a < contacts.size(); ++a) {
            for (std::size_t b = a + 1; b < contacts.size(); ++b) {
                if (segment_strictly_in_plane(contacts[a].second, contacts[b].second, *pl)) {
                    unite(static_cast<int>(contacts[a].first), static_cast<int>(contacts[b].first));
                }
            }
        }
    }

    std::vector<std::uint8_t> comp_reaches_plane(items.size(), 0);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (touches_plane[i]) comp_reaches_plane[static_cast<std::size_t>(find_root(static_cast<int>(i)))] = 1;
    }

    out_pad_comp.resize(first_pad_shape.size(), -1);
    std::vector<int> unique_roots;
    unique_roots.reserve(first_pad_shape.size());
    int plane_connected = 0;
    for (std::size_t k = 0; k < first_pad_shape.size(); ++k) {
        const int r = find_root(first_pad_shape[k]);
        out_pad_comp[k] = r;
        unique_roots.push_back(r);
        if (comp_reaches_plane[static_cast<std::size_t>(r)]) ++plane_connected;
    }
    std::sort(unique_roots.begin(), unique_roots.end());
    unique_roots.erase(std::unique(unique_roots.begin(), unique_roots.end()), unique_roots.end());
    const int distinct_roots = static_cast<int>(unique_roots.size());

    const bool fanout_net = nr.fanout || on_board_pads.size() == 1 ||
                            nr.connections >= static_cast<int>(on_board_pads.size());
    if (fanout_net) {
        out_routed_pairs = plane_connected;
        out_all_connected = (distinct_roots == 1 && plane_connected == static_cast<int>(on_board_pads.size()));
    } else {
        out_routed_pairs = static_cast<int>(on_board_pads.size()) - distinct_roots;
        out_all_connected = (distinct_roots == 1);
    }
    return true;
}

bool verify_net_copper_connected(const Board& board, const RouteResult& candidate, int net_id) {
    std::vector<int> pad_comp;
    int routed_pairs = 0;
    bool all_connected = false;
    return net_copper_pad_components(board, candidate, net_id, pad_comp, routed_pairs, all_connected) && all_connected;
}

struct ZoneObjective {
    int routed_nets = 0;
    int routed_connections = 0;
    int vias = 0;
    std::int64_t track_um = 0;
};

ZoneObjective measure_zone_objective(const RouteResult& result, const ConflictZone& zone) {
    ZoneObjective obj;
    for (const auto& zn : zone.nets) {
        if (zn.net_id < 0 || zn.net_id >= static_cast<int>(result.nets.size())) continue;
        const NetRoute& nr = result.nets[static_cast<std::size_t>(zn.net_id)];
        if (nr.connections > 0 && nr.complete()) ++obj.routed_nets;
        obj.routed_connections += nr.connections_routed;
        obj.vias += static_cast<int>(nr.vias.size());
        obj.track_um += quantize_um(wires_length_um(nr.wires));
    }
    return obj;
}

std::int64_t count_graph_edges(const ConflictGraph& graph) {
    std::int64_t edges = 0;
    for (int va = 0; va < graph.total_vars && va < static_cast<int>(graph.adj.size()); ++va) {
        for (const int vb : graph.adj[static_cast<std::size_t>(va)]) {
            if (va < vb) ++edges;
        }
    }
    return std::max<std::int64_t>(edges, graph.conflict_edges);
}

void populate_solution_outputs(const ConflictGraph& graph,
                               const std::vector<int>& chosen_cand_idx,
                               ConflictSatResult& res) {
    const int n = static_cast<int>(graph.nets.size());
    res.assignment.clear();
    res.assignment.reserve(static_cast<std::size_t>(n));
    res.report.chosen_candidates.clear();
    res.report.routed_nets = 0;
    res.report.total_vias = 0;
    res.report.total_track_um = 0;

    for (int i = 0; i < n; ++i) {
        const auto& net = graph.nets[static_cast<std::size_t>(i)];
        const int p = chosen_cand_idx[static_cast<std::size_t>(i)];
        if (p >= 0 && p < static_cast<int>(net.candidates.size())) {
            const auto& c = net.candidates[static_cast<std::size_t>(p)];
            res.assignment.emplace_back(net.net_id, c.candidate_id);
            res.report.chosen_candidates.push_back(ChosenCandidate{
                net.net_id, c.candidate_id, c.source_candidate_index, c.via_count, c.track_um});
            ++res.report.routed_nets;
            res.report.total_vias += c.via_count;
            res.report.total_track_um += c.track_um;
        } else {
            res.assignment.emplace_back(net.net_id, -1);
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

const char* conflict_sat_status_name(ConflictSatStatus status) {
    switch (status) {
        case ConflictSatStatus::Sat: return "SAT";
        case ConflictSatStatus::Unsat: return "UNSAT";
        case ConflictSatStatus::BudgetExceeded: return "BUDGET_EXCEEDED";
    }
    return "UNSAT";
}

std::string ConflictSatReport::to_json() const { return conflict_sat_report_to_json(*this); }

std::string conflict_sat_report_to_json(const ConflictSatReport& r) {
    std::ostringstream os;
    os << "{"
       << "\"schema_version\":" << json_escape(r.schema_version) << ","
       << "\"status\":" << json_escape(conflict_sat_status_name(r.status)) << ","
       << "\"proved_optimal\":" << (r.proved_optimal ? "true" : "false") << ","
       << "\"partial_solution\":" << (r.partial_solution ? "true" : "false") << ","
       << "\"total_nets\":" << r.total_nets << ","
       << "\"routed_nets\":" << r.routed_nets << ","
       << "\"total_candidates\":" << r.total_candidates << ","
       << "\"conflict_edges\":" << r.conflict_edges << ","
       << "\"decisions\":" << r.decisions << ","
       << "\"propagations\":" << r.propagations << ","
       << "\"conflicts\":" << r.conflicts << ","
       << "\"learned_clauses\":" << r.learned_clauses << ","
       << "\"restarts\":" << r.restarts << ","
       << "\"backjumps\":" << r.backjumps << ","
       << "\"max_decisions\":" << r.max_decisions << ","
       << "\"total_vias\":" << r.total_vias << ","
       << "\"total_track_um\":" << r.total_track_um << ","
       << "\"minimal_unsat_core_proved\":" << (r.minimal_unsat_core_proved ? "true" : "false") << ","
       << "\"minimal_unsat_core_net_ids\":[";
    for (std::size_t i = 0; i < r.minimal_unsat_core_net_ids.size(); ++i) {
        if (i > 0) os << ",";
        os << r.minimal_unsat_core_net_ids[i];
    }
    os << "],\"chosen_candidates\":[";
    for (std::size_t i = 0; i < r.chosen_candidates.size(); ++i) {
        if (i > 0) os << ",";
        const auto& c = r.chosen_candidates[i];
        os << "{"
           << "\"net_id\":" << c.net_id << ","
           << "\"candidate_id\":" << c.candidate_id << ","
           << "\"candidate_index\":" << c.candidate_index << ","
           << "\"via_count\":" << c.via_count << ","
           << "\"track_um\":" << c.track_um
           << "}";
    }
    os << "],\"objective_delta\":{"
       << "\"routed_nets_delta\":" << r.objective_delta.routed_nets_delta << ","
       << "\"routed_connections_delta\":" << r.objective_delta.routed_connections_delta << ","
       << "\"vias_delta\":" << r.objective_delta.vias_delta << ","
       << "\"track_um_delta\":" << r.objective_delta.track_um_delta
       << "},"
       << "\"certified\":" << (r.certified ? "true" : "false") << ","
       << "\"certification_violations\":" << r.certification_violations
       << "}";
    return os.str();
}

std::int64_t candidate_track_um(const CandidateRoute& cand) {
    if (cand.track_um >= 0) return cand.track_um;
    return quantize_um(wires_length_um(cand.wires));
}

bool candidates_conflict(const Board& board,
                         const RouterOptions& router_opt,
                         int net_a,
                         const CandidateRoute& cand_a,
                         int net_b,
                         const CandidateRoute& cand_b) {
    if (net_a == net_b) return true;
    const RouterOptions opt_m = detail::with_margin(router_opt);
    const double need =
        std::max(detail::routed_clearance(board, net_a, opt_m), detail::routed_clearance(board, net_b, opt_m));
    const CandidateGeom ga = extract_candidate_geom(board, cand_a);
    const CandidateGeom gb = extract_candidate_geom(board, cand_b);
    if (geoms_conflict(ga, gb, need, opt_m)) return true;
    const auto masks = collect_claimable_masks(board, router_opt);
    return !masks.empty() && geoms_share_claimable_mask(board, ga, gb, masks);
}

namespace {

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double ab2 = dot(ab, ab);
    if (ab2 <= 1e-12) return a;
    const double t = std::clamp(dot(p - a, ab) / ab2, 0.0, 1.0);
    return a + ab * t;
}

std::pair<Vec2, Vec2> segment_conflict_span(Vec2 a0, Vec2 a1, Vec2 b0, Vec2 b1) {
    const Vec2 da = a1 - a0;
    const Vec2 db = b1 - b0;
    const double la = norm(da);
    const double lb = norm(db);
    // Parallel overlapping segments: report the shared projection span along the centerline.
    if (la > 1e-6 && lb > 1e-6) {
        const Vec2 ua = da * (1.0 / la);
        const Vec2 ub = db * (1.0 / lb);
        if (std::abs(cross(ua, ub)) <= 1e-4) {
            const double tb0 = dot(b0 - a0, ua);
            const double tb1 = dot(b1 - a0, ua);
            const double t_lo = std::max(0.0, std::min(tb0, tb1));
            const double t_hi = std::min(la, std::max(tb0, tb1));
            if (t_hi - t_lo > 1e-3) {
                const Vec2 pa0 = a0 + ua * t_lo;
                const Vec2 pa1 = a0 + ua * t_hi;
                const Vec2 pb0 = closest_point_on_segment(pa0, b0, b1);
                const Vec2 pb1 = closest_point_on_segment(pa1, b0, b1);
                return {(pa0 + pb0) * 0.5, (pa1 + pb1) * 0.5};
            }
        }
    }
    // Crossing segments: compute the intersection point when non-parallel.
    const double denom = cross(da, db);
    if (std::abs(denom) > 1e-9 && segments_intersect(a0, a1, b0, b1)) {
        const double t = std::clamp(cross(b0 - a0, db) / denom, 0.0, 1.0);
        const Vec2 hit = a0 + da * t;
        return {hit, hit};
    }
    // General closest endpoint-to-segment pair.
    Vec2 best_a = a0;
    Vec2 best_b = closest_point_on_segment(a0, b0, b1);
    double best_d = norm(best_a - best_b);
    auto try_pair = [&](Vec2 pa, Vec2 pb) {
        const double d = norm(pa - pb);
        if (d < best_d) {
            best_d = d;
            best_a = pa;
            best_b = pb;
        }
    };
    try_pair(a1, closest_point_on_segment(a1, b0, b1));
    try_pair(closest_point_on_segment(b0, a0, a1), b0);
    try_pair(closest_point_on_segment(b1, a0, a1), b1);
    return {best_a, best_b};
}

}  // namespace

std::vector<CandidateConflictSite> find_candidate_conflict_sites(const Board& board,
                                                                 const RouterOptions& router_opt,
                                                                 int net_a,
                                                                 const CandidateRoute& cand_a,
                                                                 int net_b,
                                                                 const CandidateRoute& cand_b,
                                                                 int max_sites) {
    std::vector<CandidateConflictSite> out;
    if (net_a == net_b || max_sites == 0) return out;
    const RouterOptions opt_m = detail::with_margin(router_opt);
    const double copper_need =
        std::max(detail::routed_clearance(board, net_a, opt_m), detail::routed_clearance(board, net_b, opt_m));
    const CandidateGeom ga = extract_candidate_geom(board, cand_a);
    const CandidateGeom gb = extract_candidate_geom(board, cand_b);

    auto push_site = [&](CandidateConflictSite site) {
        if (max_sites > 0 && static_cast<int>(out.size()) >= max_sites) return;
        if (site.kind == "track" &&
            (site.x2_um < site.x_um - 1e-6 ||
             (std::abs(site.x2_um - site.x_um) <= 1e-6 && site.y2_um < site.y_um - 1e-6))) {
            std::swap(site.x_um, site.x2_um);
            std::swap(site.y_um, site.y2_um);
        }
        out.push_back(std::move(site));
    };

    if (!ga.items.empty() && !gb.items.empty()) {
        const double max_drill = std::max(ga.max_drill, gb.max_drill);
        const double reach =
            std::max({copper_need, opt_m.hole_clearance_um + max_drill * 0.5, opt_m.hole_gap(false) + max_drill}) +
            1.0;
        if (boxes_within(ga.bbox, gb.bbox, reach)) {
            for (const auto& a : ga.items) {
                for (const auto& b : gb.items) {
                    if (max_sites > 0 && static_cast<int>(out.size()) >= max_sites) break;
                    if (!spans_overlap(a.span, b.span)) continue;
                    if (!boxes_within(a.bbox, b.bbox, reach)) continue;

                    bool clash = false;
                    if (a.via && b.via && a.drill > 0.0 && b.drill > 0.0 &&
                        norm(a.p0 - b.p0) < (a.drill + b.drill) * 0.5 + opt_m.hole_gap(false) - kVerifyTolUm) {
                        clash = true;
                    }
                    if (!clash && a.via && a.drill > 0.0) {
                        const double dist_to_copper =
                            b.via ? std::max(0.0, norm(a.p0 - b.p0) - b.radius)
                                  : std::max(0.0, dist_point_segment(a.p0, b.p0, b.p1) - b.radius);
                        if (dist_to_copper < a.drill * 0.5 + opt_m.hole_clearance_um - kVerifyTolUm) clash = true;
                    }
                    if (!clash && b.via && b.drill > 0.0) {
                        const double dist_to_copper =
                            a.via ? std::max(0.0, norm(b.p0 - a.p0) - a.radius)
                                  : std::max(0.0, dist_point_segment(b.p0, a.p0, a.p1) - a.radius);
                        if (dist_to_copper < b.drill * 0.5 + opt_m.hole_clearance_um - kVerifyTolUm) clash = true;
                    }
                    if (!clash) {
                        double center_dist = 0.0;
                        if (a.via && b.via) {
                            center_dist = norm(a.p0 - b.p0);
                        } else if (a.via) {
                            center_dist = dist_point_segment(a.p0, b.p0, b.p1);
                        } else if (b.via) {
                            center_dist = dist_point_segment(b.p0, a.p0, a.p1);
                        } else {
                            center_dist = dist_segment_segment(a.p0, a.p1, b.p0, b.p1);
                        }
                        const double gap = std::max(0.0, center_dist - (a.radius + b.radius));
                        if (too_close_um(gap, copper_need)) clash = true;
                    }
                    if (!clash) continue;

                    if (a.via && b.via) {
                        const int layer = std::max(a.span.from, b.span.from);
                        const Vec2 mid = (a.p0 + b.p0) * 0.5;
                        push_site(CandidateConflictSite{"via", layer, mid.x, mid.y, mid.x, mid.y});
                    } else if (a.via) {
                        push_site(CandidateConflictSite{"via", b.span.from, a.p0.x, a.p0.y, a.p0.x, a.p0.y});
                    } else if (b.via) {
                        push_site(CandidateConflictSite{"via", a.span.from, b.p0.x, b.p0.y, b.p0.x, b.p0.y});
                    } else {
                        const auto [p0, p1] = segment_conflict_span(a.p0, a.p1, b.p0, b.p1);
                        push_site(CandidateConflictSite{"track", a.span.from, p0.x, p0.y, p1.x, p1.y});
                    }
                }
                if (max_sites > 0 && static_cast<int>(out.size()) >= max_sites) break;
            }
        }
    }

    if (max_sites < 0 || static_cast<int>(out.size()) < max_sites) {
        const auto masks = collect_claimable_masks(board, router_opt);
        for (const auto& m : masks) {
            if (max_sites > 0 && static_cast<int>(out.size()) >= max_sites) break;
            if (geom_touches_claimable_mask(board, ga, m) && geom_touches_claimable_mask(board, gb, m)) {
                const Box bb = board.keepouts[m.keepout_index].shape.bbox();
                const Vec2 mid{(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
                push_site(CandidateConflictSite{"cell", m.layer, mid.x, mid.y, mid.x, mid.y});
            }
        }
    }
    return out;
}

bool ConflictGraph::conflicts(int net_idx_a, int cand_idx_a, int net_idx_b, int cand_idx_b) const {
    if (net_idx_a < 0 || net_idx_a >= static_cast<int>(nets.size()) || net_idx_b < 0 ||
        net_idx_b >= static_cast<int>(nets.size())) {
        return false;
    }
    if (cand_idx_a < 0 || cand_idx_a >= static_cast<int>(nets[static_cast<std::size_t>(net_idx_a)].candidates.size()) ||
        cand_idx_b < 0 || cand_idx_b >= static_cast<int>(nets[static_cast<std::size_t>(net_idx_b)].candidates.size())) {
        return false;
    }
    if (net_idx_a == net_idx_b) return cand_idx_a != cand_idx_b;
    const int va = var_offset[static_cast<std::size_t>(net_idx_a)] + cand_idx_a;
    const int vb = var_offset[static_cast<std::size_t>(net_idx_b)] + cand_idx_b;
    const auto& row = adj[static_cast<std::size_t>(va)];
    return std::binary_search(row.begin(), row.end(), vb);
}

ConflictGraph build_conflict_graph(const Board& board,
                                   const RouterOptions& router_opt,
                                   const ConflictZone& zone,
                                   int max_conflict_edges) {
    if (static_cast<int>(zone.nets.size()) > kMaxConflictZoneNets) {
        throw std::invalid_argument("ConflictZone exceeds kMaxConflictZoneNets (" +
                                    std::to_string(kMaxConflictZoneNets) + ")");
    }

    const double upu = board.units_per_um();
    ConflictGraph graph;
    const int n = static_cast<int>(zone.nets.size());
    graph.nets.reserve(static_cast<std::size_t>(n));

    std::vector<int> order(static_cast<std::size_t>(n));
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        if (zone.nets[static_cast<std::size_t>(a)].net_id != zone.nets[static_cast<std::size_t>(b)].net_id) {
            return zone.nets[static_cast<std::size_t>(a)].net_id < zone.nets[static_cast<std::size_t>(b)].net_id;
        }
        return a < b;
    });

    for (std::size_t idx = 0; idx < order.size(); ++idx) {
        const int src_i = order[idx];
        const auto& zn = zone.nets[static_cast<std::size_t>(src_i)];
        if (zn.net_id < 0 || zn.net_id >= static_cast<int>(board.nets.size())) {
            throw std::invalid_argument("ConflictZone net_id out of range: " + std::to_string(zn.net_id));
        }
        if (idx > 0 && zn.net_id == graph.nets.back().net_id) {
            throw std::invalid_argument("ConflictZone contains duplicate net_id: " + std::to_string(zn.net_id));
        }
        if (static_cast<int>(zn.candidates.size()) > kMaxCandidatesPerNet) {
            throw std::invalid_argument("ConflictZone net_id " + std::to_string(zn.net_id) +
                                        " exceeds kMaxCandidatesPerNet (" + std::to_string(kMaxCandidatesPerNet) + ")");
        }
        int req_conns = zn.required_connections;
        if (req_conns <= 0) {
            const int required = default_required_connections(board, router_opt, zn.net_id).count;
            if (req_conns == 0 && required > 0) {
                throw std::invalid_argument("ConflictZone cannot set required_connections to zero for net_id " +
                                            std::to_string(zn.net_id));
            }
            req_conns = required;
        }
        ConflictGraph::NormalizedNet nn;
        nn.net_id = zn.net_id;
        nn.source_net_index = src_i;
        nn.candidates.reserve(zn.candidates.size());
        std::vector<int> seen_ids;
        seen_ids.reserve(zn.candidates.size());
        for (std::size_t ci = 0; ci < zn.candidates.size(); ++ci) {
            const auto& c = zn.candidates[ci];
            if (c.candidate_id < 0) {
                throw std::invalid_argument("ConflictZone net_id " + std::to_string(zn.net_id) +
                                            " contains reserved negative candidate_id: " +
                                            std::to_string(c.candidate_id));
            }
            seen_ids.push_back(c.candidate_id);
            const int nl = static_cast<int>(board.layers.size());
            for (const auto& w : c.wires) {
                if (w.layer < 0 || w.layer >= nl) {
                    throw std::invalid_argument("ConflictZone net_id " + std::to_string(zn.net_id) +
                                                " candidate_id " + std::to_string(c.candidate_id) +
                                                " references out-of-range wire layer " + std::to_string(w.layer));
                }
                if (!valid_ses_wire_width(w.width, upu, board.nets[static_cast<std::size_t>(zn.net_id)].min_width)) {
                    throw std::invalid_argument("ConflictZone net_id " + std::to_string(zn.net_id) +
                                                " candidate_id " + std::to_string(c.candidate_id) +
                                                " has invalid wire width or violates min_width after SES rounding");
                }
            }
            if (c.connections_routed > req_conns) {
                throw std::invalid_argument("ConflictZone net_id " + std::to_string(zn.net_id) +
                                            " candidate_id " + std::to_string(c.candidate_id) +
                                            " has connections_routed (" + std::to_string(c.connections_routed) +
                                            ") exceeding required connections (" + std::to_string(req_conns) + ")");
            }
            // Exclude explicitly incomplete candidates so they cannot masquerade as full routes.
            if (c.connections_routed >= 0 && c.connections_routed < req_conns) continue;
            ConflictGraph::NormalizedCandidate nc;
            nc.candidate_id = c.candidate_id;
            nc.source_candidate_index = static_cast<int>(ci);
            nc.via_count = c.via_count >= 0 ? c.via_count : static_cast<int>(c.vias.size());
            nc.track_um = candidate_track_um(c);
            nn.candidates.push_back(nc);
        }
        std::sort(seen_ids.begin(), seen_ids.end());
        for (std::size_t k = 1; k < seen_ids.size(); ++k) {
            if (seen_ids[k] == seen_ids[k - 1]) {
                throw std::invalid_argument("ConflictZone net_id " + std::to_string(zn.net_id) +
                                            " contains duplicate candidate_id: " + std::to_string(seen_ids[k]));
            }
        }
        std::sort(nn.candidates.begin(), nn.candidates.end(), [](const auto& a, const auto& b) {
            return a.candidate_id < b.candidate_id;
        });
        graph.nets.push_back(std::move(nn));
    }

    graph.var_offset.resize(static_cast<std::size_t>(n) + 1, 0);
    for (int i = 0; i < n; ++i) {
        graph.var_offset[static_cast<std::size_t>(i + 1)] =
            graph.var_offset[static_cast<std::size_t>(i)] +
            static_cast<int>(graph.nets[static_cast<std::size_t>(i)].candidates.size());
    }
    graph.total_vars = graph.var_offset[static_cast<std::size_t>(n)];
    graph.adj.resize(static_cast<std::size_t>(graph.total_vars));

    // Pre-extract continuous geometry and claimable mask touches for every candidate once.
    const RouterOptions opt_m = detail::with_margin(router_opt);
    const auto claimable_masks = collect_claimable_masks(board, router_opt);
    std::vector<CandidateGeom> geoms(static_cast<std::size_t>(graph.total_vars));
    std::vector<std::vector<std::size_t>> mask_claims(static_cast<std::size_t>(graph.total_vars));
    std::vector<double> net_clear(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        const auto& nn = graph.nets[static_cast<std::size_t>(i)];
        net_clear[static_cast<std::size_t>(i)] = detail::routed_clearance(board, nn.net_id, opt_m);
        const auto& src_cands = zone.nets[static_cast<std::size_t>(nn.source_net_index)].candidates;
        const int base = graph.var_offset[static_cast<std::size_t>(i)];
        for (std::size_t p = 0; p < nn.candidates.size(); ++p) {
            const int src_p = nn.candidates[p].source_candidate_index;
            const std::size_t v = static_cast<std::size_t>(base) + p;
            geoms[v] = extract_candidate_geom(board, src_cands[static_cast<std::size_t>(src_p)]);
            for (std::size_t mi = 0; mi < claimable_masks.size(); ++mi) {
                if (geom_touches_claimable_mask(board, geoms[v], claimable_masks[mi])) {
                    mask_claims[v].push_back(mi);
                }
            }
        }
    }

    auto shares_sorted_mask = [](const std::vector<std::size_t>& a, const std::vector<std::size_t>& b) {
        std::size_t ia = 0;
        std::size_t ib = 0;
        while (ia < a.size() && ib < b.size()) {
            if (a[ia] == b[ib]) return true;
            if (a[ia] < b[ib]) ++ia;
            else ++ib;
        }
        return false;
    };

    // Build exact pairwise continuous-geometry and claimable-mask incompatibility edges.
    for (int i = 0; i < n; ++i) {
        const int base_i = graph.var_offset[static_cast<std::size_t>(i)];
        const int ki = static_cast<int>(graph.nets[static_cast<std::size_t>(i)].candidates.size());
        for (int j = i + 1; j < n; ++j) {
            const int base_j = graph.var_offset[static_cast<std::size_t>(j)];
            const int kj = static_cast<int>(graph.nets[static_cast<std::size_t>(j)].candidates.size());
            const double copper_need = std::max(net_clear[static_cast<std::size_t>(i)],
                                                net_clear[static_cast<std::size_t>(j)]);
            for (int p = 0; p < ki; ++p) {
                const int va = base_i + p;
                for (int q = 0; q < kj; ++q) {
                    const int vb = base_j + q;
                    const bool clash =
                        geoms_conflict(geoms[static_cast<std::size_t>(va)], geoms[static_cast<std::size_t>(vb)],
                                       copper_need, opt_m) ||
                        (!claimable_masks.empty() &&
                         shares_sorted_mask(mask_claims[static_cast<std::size_t>(va)],
                                            mask_claims[static_cast<std::size_t>(vb)]));
                    if (clash) {
                        if (max_conflict_edges >= 0 && graph.conflict_edges >= max_conflict_edges) {
                            graph.edge_budget_exceeded = true;
                            for (auto& row : graph.adj) std::sort(row.begin(), row.end());
                            return graph;
                        }
                        graph.adj[static_cast<std::size_t>(va)].push_back(vb);
                        graph.adj[static_cast<std::size_t>(vb)].push_back(va);
                        ++graph.conflict_edges;
                    }
                }
            }
        }
    }

    for (auto& row : graph.adj) std::sort(row.begin(), row.end());
    return graph;
}

ConflictSatResult solve_conflict_graph(const ConflictGraph& graph, const ConflictSatOptions& sat_opt) {
    ConflictSatResult res;
    const int n = static_cast<int>(graph.nets.size());
    const std::int64_t max_dec = std::max<std::int64_t>(0, sat_opt.max_decisions);

    res.report.schema_version = kConflictSatSchemaVersion;
    res.report.total_nets = n;
    res.report.total_candidates = graph.total_vars;
    res.report.conflict_edges = graph.conflict_edges;
    res.report.max_decisions = max_dec;

    if (n == 0) {
        res.status = ConflictSatStatus::Sat;
        res.report.status = ConflictSatStatus::Sat;
        res.report.proved_optimal = true;
        return res;
    }

    const std::int64_t actual_edges = count_graph_edges(graph);
    res.report.conflict_edges = static_cast<int>(std::min<std::int64_t>(
        actual_edges, static_cast<std::int64_t>(std::numeric_limits<int>::max())));
    if (graph.edge_budget_exceeded ||
        (sat_opt.max_conflict_edges >= 0 && actual_edges > sat_opt.max_conflict_edges)) {
        res.status = ConflictSatStatus::BudgetExceeded;
        res.report.status = ConflictSatStatus::BudgetExceeded;
        res.report.proved_optimal = false;
        for (int i = 0; i < n; ++i) {
            res.assignment.emplace_back(graph.nets[static_cast<std::size_t>(i)].net_id, -1);
        }
        return res;
    }

    CdclSolver cdcl = build_cdcl_for_graph(graph, sat_opt.restart_base);
    std::vector<int> all_active;
    all_active.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) all_active.push_back(CdclSolver::pos_lit(graph.total_vars + i));

    std::vector<int> model;
    std::vector<int> core_lits;
    const auto outcome = cdcl.solve(all_active, max_dec, model, core_lits);

    std::int64_t total_decisions = cdcl.decisions();
    std::vector<int> chosen_cand_idx(static_cast<std::size_t>(n), -1);

    if (outcome == CdclSolver::SolveOutcome::Sat) {
        res.status = ConflictSatStatus::Sat;
        res.report.status = ConflictSatStatus::Sat;
        for (int i = 0; i < n; ++i) {
            const int base = graph.var_offset[static_cast<std::size_t>(i)];
            const int k = static_cast<int>(graph.nets[static_cast<std::size_t>(i)].candidates.size());
            for (int p = 0; p < k; ++p) {
                if (model[static_cast<std::size_t>(base + p)] == 1) {
                    chosen_cand_idx[static_cast<std::size_t>(i)] = p;
                    break;
                }
            }
        }

        if (sat_opt.optimize_objective) {
            bool all_optimal = true;
            const auto comps = net_connected_components(graph);
            for (const auto& comp : comps) {
                if (comp.size() == 1) {
                    const int ni = comp[0];
                    const auto& cands = graph.nets[static_cast<std::size_t>(ni)].candidates;
                    int best_p = 0;
                    for (int p = 1; p < static_cast<int>(cands.size()); ++p) {
                        const auto& ca = cands[static_cast<std::size_t>(p)];
                        const auto& cb = cands[static_cast<std::size_t>(best_p)];
                        if (ca.via_count < cb.via_count ||
                            (ca.via_count == cb.via_count && ca.track_um < cb.track_um) ||
                            (ca.via_count == cb.via_count && ca.track_um == cb.track_um &&
                             ca.candidate_id < cb.candidate_id)) {
                            best_p = p;
                        }
                    }
                    chosen_cand_idx[static_cast<std::size_t>(ni)] = best_p;
                    continue;
                }

                ComponentBnB bnb(graph, comp, {}, total_decisions, max_dec);
                // Seed incumbent from the CDCL SAT model.
                std::vector<int> seed(comp.size(), -1);
                int seed_vias = 0;
                std::int64_t seed_track = 0;
                for (std::size_t li = 0; li < comp.size(); ++li) {
                    const int ni = comp[li];
                    const int p = chosen_cand_idx[static_cast<std::size_t>(ni)];
                    seed[li] = p;
                    const auto& c = graph.nets[static_cast<std::size_t>(ni)].candidates[static_cast<std::size_t>(p)];
                    seed_vias += c.via_count;
                    seed_track += c.track_um;
                }
                bnb.consider_incumbent(static_cast<int>(comp.size()), seed_vias, seed_track, seed);

                // Quick check if seed already hits global per-net minimum.
                int min_vias = 0;
                std::int64_t min_track = 0;
                std::vector<int> ideal(comp.size(), -1);
                for (std::size_t li = 0; li < comp.size(); ++li) {
                    const int ni = comp[li];
                    const int best_p = bnb.cand_order[li][0];
                    ideal[li] = best_p;
                    const auto& c = graph.nets[static_cast<std::size_t>(ni)].candidates[static_cast<std::size_t>(best_p)];
                    min_vias += c.via_count;
                    min_track += c.track_um;
                }
                const bool already_ideal =
                    (seed_vias == min_vias && seed_track == min_track && !bnb.canonical_better(ideal, seed));

                if (!already_ideal) {
                    bnb.dfs_full(0, 0, 0);
                    if (bnb.budget_hit) all_optimal = false;
                }
                for (std::size_t li = 0; li < comp.size(); ++li) {
                    chosen_cand_idx[static_cast<std::size_t>(comp[li])] = bnb.best_choice[li];
                }
            }
            res.report.proved_optimal = all_optimal;
        }
        populate_solution_outputs(graph, chosen_cand_idx, res);
    } else if (outcome == CdclSolver::SolveOutcome::Unsat) {
        res.status = ConflictSatStatus::Unsat;
        res.report.status = ConflictSatStatus::Unsat;

        std::vector<int> core_indices = core_lits_to_net_indices(core_lits, graph.total_vars, n);
        if (sat_opt.extract_unsat_core) {
            const bool core_proved_minimal = minimize_unsat_core_indices(graph, cdcl, core_indices, max_dec);
            total_decisions = cdcl.decisions();
            res.report.minimal_unsat_core_proved = core_proved_minimal;
            if (core_proved_minimal) {
                for (const int idx : core_indices) {
                    res.minimal_unsat_core_net_ids.push_back(graph.nets[static_cast<std::size_t>(idx)].net_id);
                }
                res.report.minimal_unsat_core_net_ids = res.minimal_unsat_core_net_ids;
            }
        }

        if (sat_opt.allow_partial) {
            bool all_optimal = true;
            const auto comps = net_connected_components(graph);
            for (const auto& comp : comps) {
                if (comp.size() == 1) {
                    const int ni = comp[0];
                    const auto& cands = graph.nets[static_cast<std::size_t>(ni)].candidates;
                    if (cands.empty()) {
                        chosen_cand_idx[static_cast<std::size_t>(ni)] = -1;
                        continue;
                    }
                    int best_p = 0;
                    for (int p = 1; p < static_cast<int>(cands.size()); ++p) {
                        const auto& ca = cands[static_cast<std::size_t>(p)];
                        const auto& cb = cands[static_cast<std::size_t>(best_p)];
                        if (ca.via_count < cb.via_count ||
                            (ca.via_count == cb.via_count && ca.track_um < cb.track_um) ||
                            (ca.via_count == cb.via_count && ca.track_um == cb.track_um &&
                             ca.candidate_id < cb.candidate_id)) {
                            best_p = p;
                        }
                    }
                    chosen_cand_idx[static_cast<std::size_t>(ni)] = best_p;
                    continue;
                }

                ComponentBnB bnb(graph, comp, core_indices, total_decisions, max_dec);
                bnb.seed_greedy_partial();
                bnb.dfs_partial(0, 0, 0);
                if (bnb.budget_hit) all_optimal = false;
                for (std::size_t li = 0; li < comp.size(); ++li) {
                    chosen_cand_idx[static_cast<std::size_t>(comp[li])] = bnb.best_choice[li];
                }
            }
            res.report.partial_solution = true;
            res.report.proved_optimal = all_optimal;
            populate_solution_outputs(graph, chosen_cand_idx, res);
        } else {
            for (int i = 0; i < n; ++i) {
                res.assignment.emplace_back(graph.nets[static_cast<std::size_t>(i)].net_id, -1);
            }
        }
    } else {
        res.status = ConflictSatStatus::BudgetExceeded;
        res.report.status = ConflictSatStatus::BudgetExceeded;
        res.report.proved_optimal = false;
        for (int i = 0; i < n; ++i) {
            res.assignment.emplace_back(graph.nets[static_cast<std::size_t>(i)].net_id, -1);
        }
    }

    res.report.decisions = total_decisions;
    res.report.propagations = cdcl.propagations();
    res.report.conflicts = cdcl.conflicts();
    res.report.learned_clauses = cdcl.learned_clauses();
    res.report.restarts = cdcl.restarts();
    res.report.backjumps = cdcl.backjumps();
    return res;
}

ConflictSatResult solve_conflict_zone(const Board& board,
                                      const RouterOptions& router_opt,
                                      const ConflictZone& zone,
                                      const ConflictSatOptions& sat_opt) {
    const ConflictGraph graph = build_conflict_graph(board, router_opt, zone, sat_opt.max_conflict_edges);
    return solve_conflict_graph(graph, sat_opt);
}

UnsatCoreResult extract_minimal_unsat_core(const ConflictGraph& graph,
                                           std::int64_t max_decisions,
                                           int max_conflict_edges) {
    UnsatCoreResult out;
    const int n = static_cast<int>(graph.nets.size());
    const std::int64_t max_dec = std::max<std::int64_t>(0, max_decisions);
    if (n == 0) {
        out.status = ConflictSatStatus::Sat;
        out.proved_minimal = true;
        return out;
    }
    if (graph.edge_budget_exceeded ||
        (max_conflict_edges >= 0 && count_graph_edges(graph) > max_conflict_edges)) {
        out.status = ConflictSatStatus::BudgetExceeded;
        out.proved_minimal = false;
        return out;
    }

    CdclSolver cdcl = build_cdcl_for_graph(graph, 32);
    std::vector<int> all_active;
    all_active.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) all_active.push_back(CdclSolver::pos_lit(graph.total_vars + i));

    std::vector<int> model;
    std::vector<int> core_lits;
    const auto outcome = cdcl.solve(all_active, max_dec, model, core_lits);
    if (outcome == CdclSolver::SolveOutcome::Sat) {
        out.status = ConflictSatStatus::Sat;
        out.proved_minimal = true;
    } else if (outcome == CdclSolver::SolveOutcome::BudgetExceeded) {
        out.status = ConflictSatStatus::BudgetExceeded;
        out.proved_minimal = false;
    } else {
        out.status = ConflictSatStatus::Unsat;
        std::vector<int> core_indices = core_lits_to_net_indices(core_lits, graph.total_vars, n);
        out.proved_minimal = minimize_unsat_core_indices(graph, cdcl, core_indices, max_dec);
        for (const int idx : core_indices) {
            out.core_net_ids.push_back(graph.nets[static_cast<std::size_t>(idx)].net_id);
        }
    }
    out.decisions = cdcl.decisions();
    out.conflicts = cdcl.conflicts();
    out.learned_clauses = cdcl.learned_clauses();
    return out;
}

UnsatCoreResult extract_minimal_unsat_core(const Board& board,
                                           const RouterOptions& router_opt,
                                           const ConflictZone& zone,
                                           std::int64_t max_decisions,
                                           int max_conflict_edges) {
    const ConflictGraph graph = build_conflict_graph(board, router_opt, zone, max_conflict_edges);
    return extract_minimal_unsat_core(graph, max_decisions, max_conflict_edges);
}

ConflictCertificationResult certify_and_apply_conflict_solution(const Board& board,
                                                                const RouterOptions& router_opt,
                                                                const ConflictZone& zone,
                                                                const ConflictSatResult& solution,
                                                                RouteResult& result,
                                                                bool allow_partial_commit) {
    ConflictCertificationResult cert;
    cert.report = solution.report;
    cert.report.certified = false;
    cert.report.certification_violations = 0;

    if (static_cast<int>(zone.nets.size()) > kMaxConflictZoneNets) {
        cert.reject_reason = "ConflictZone exceeds kMaxConflictZoneNets";
        return cert;
    }

    // Validate zone net_ids, candidate limits, and unique non-negative candidate_ids.
    std::vector<std::uint8_t> seen_net(board.nets.size(), 0);
    for (const auto& zn : zone.nets) {
        if (zn.net_id < 0 || zn.net_id >= static_cast<int>(board.nets.size())) {
            cert.reject_reason = "ConflictZone contains out-of-range net_id " + std::to_string(zn.net_id);
            return cert;
        }
        if (seen_net[static_cast<std::size_t>(zn.net_id)]) {
            cert.reject_reason = "ConflictZone contains duplicate net_id " + std::to_string(zn.net_id);
            return cert;
        }
        if (static_cast<int>(zn.candidates.size()) > kMaxCandidatesPerNet) {
            cert.reject_reason = "ConflictZone net_id " + std::to_string(zn.net_id) +
                                 " exceeds kMaxCandidatesPerNet";
            return cert;
        }
        std::vector<int> cand_ids;
        cand_ids.reserve(zn.candidates.size());
        for (const auto& c : zn.candidates) {
            if (c.candidate_id < 0) {
                cert.reject_reason = "ConflictZone net_id " + std::to_string(zn.net_id) +
                                     " contains reserved negative candidate_id " + std::to_string(c.candidate_id);
                return cert;
            }
            cand_ids.push_back(c.candidate_id);
        }
        std::sort(cand_ids.begin(), cand_ids.end());
        for (std::size_t k = 1; k < cand_ids.size(); ++k) {
            if (cand_ids[k] == cand_ids[k - 1]) {
                cert.reject_reason = "ConflictZone net_id " + std::to_string(zn.net_id) +
                                     " contains duplicate candidate_id " + std::to_string(cand_ids[k]);
                return cert;
            }
        }
        seen_net[static_cast<std::size_t>(zn.net_id)] = 1;
    }

    if (solution.report.chosen_candidates.empty()) {
        cert.reject_reason = "no routed candidates in solution to commit";
        return cert;
    }
    if (!allow_partial_commit && solution.status != ConflictSatStatus::Sat) {
        cert.reject_reason = "non-SAT solution rejected because allow_partial_commit is false";
        return cert;
    }

    // Build lookup from net_id -> ChosenCandidate, rejecting out-of-zone or duplicate choices.
    std::vector<const ChosenCandidate*> chosen_by_net(board.nets.size(), nullptr);
    std::size_t matched_zone_nets = 0;
    for (const auto& cc : solution.report.chosen_candidates) {
        if (cc.net_id < 0 || cc.net_id >= static_cast<int>(board.nets.size())) {
            cert.reject_reason = "solution references out-of-range net_id " + std::to_string(cc.net_id);
            return cert;
        }
        if (!seen_net[static_cast<std::size_t>(cc.net_id)]) {
            cert.reject_reason = "solution references net_id " + std::to_string(cc.net_id) + " outside ConflictZone";
            return cert;
        }
        if (cc.candidate_id < 0) {
            cert.reject_reason = "solution references reserved negative candidate_id for net_id " +
                                 std::to_string(cc.net_id);
            return cert;
        }
        if (chosen_by_net[static_cast<std::size_t>(cc.net_id)] != nullptr) {
            cert.reject_reason = "solution contains duplicate choice for net_id " + std::to_string(cc.net_id);
            return cert;
        }
        chosen_by_net[static_cast<std::size_t>(cc.net_id)] = &cc;
        ++matched_zone_nets;
    }
    if (!allow_partial_commit && matched_zone_nets != zone.nets.size()) {
        cert.reject_reason = "incomplete zone coverage rejected because allow_partial_commit is false";
        return cert;
    }

    RouteResult candidate = result;
    if (candidate.nets.size() < board.nets.size()) candidate.nets.resize(board.nets.size());

    const ZoneObjective before_obj = measure_zone_objective(candidate, zone);
    const double upu = board.units_per_um();

    for (const auto& zn : zone.nets) {
        NetRoute& nr = candidate.nets[static_cast<std::size_t>(zn.net_id)];
        const auto default_req = default_required_connections(board, router_opt, zn.net_id);
        if (zn.required_connections == 0 && (default_req.count > 0 || nr.connections > 0)) {
            cert.reject_reason = "cannot set required_connections to zero for net_id " + std::to_string(zn.net_id);
            return cert;
        }
        nr.fanout = nr.fanout || default_req.fanout;
        if (zn.required_connections >= 0) {
            nr.connections = zn.required_connections;
        } else if (nr.connections <= 0) {
            nr.connections = default_req.count;
        }

        const ChosenCandidate* cc = chosen_by_net[static_cast<std::size_t>(zn.net_id)];
        if (cc != nullptr) {
            int cidx = cc->candidate_index;
            if (cidx < 0 || cidx >= static_cast<int>(zn.candidates.size()) ||
                zn.candidates[static_cast<std::size_t>(cidx)].candidate_id != cc->candidate_id) {
                // Match by unique candidate_id when candidate_index is absent or stale.
                cidx = -1;
                for (std::size_t k = 0; k < zn.candidates.size(); ++k) {
                    if (zn.candidates[k].candidate_id == cc->candidate_id) {
                        cidx = static_cast<int>(k);
                        break;
                    }
                }
            }
            if (cidx < 0 || cidx >= static_cast<int>(zn.candidates.size())) {
                cert.reject_reason = "chosen candidate not found for net_id " + std::to_string(zn.net_id);
                return cert;
            }
            const CandidateRoute& cr = zn.candidates[static_cast<std::size_t>(cidx)];
            if (cr.connections_routed > nr.connections) {
                cert.reject_reason = "chosen candidate for net_id " + std::to_string(zn.net_id) +
                                     " has connections_routed (" + std::to_string(cr.connections_routed) +
                                     ") exceeding required connections (" + std::to_string(nr.connections) + ")";
                return cert;
            }
            if (cr.connections_routed >= 0 && cr.connections_routed < nr.connections) {
                cert.reject_reason = "chosen candidate for net_id " + std::to_string(zn.net_id) +
                                     " is explicitly incomplete";
                return cert;
            }
            const int nl = static_cast<int>(board.layers.size());
            for (const auto& w : cr.wires) {
                if (w.layer < 0 || w.layer >= nl) {
                    cert.reject_reason = "chosen candidate for net_id " + std::to_string(zn.net_id) +
                                         " references out-of-range wire layer " + std::to_string(w.layer);
                    return cert;
                }
                if (!valid_ses_wire_width(w.width, upu, board.nets[static_cast<std::size_t>(zn.net_id)].min_width)) {
                    cert.reject_reason = "chosen candidate for net_id " + std::to_string(zn.net_id) +
                                         " has invalid wire width or violates min_width after SES rounding";
                    return cert;
                }
            }
            for (const auto& v : cr.vias) {
                if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) {
                    cert.reject_reason = "chosen candidate for net_id " + std::to_string(zn.net_id) +
                                         " references invalid via padstack " + std::to_string(v.padstack);
                    return cert;
                }
            }
            // Quantize wire widths/endpoints and via positions to SES resolution ticks before
            // certifying clearance and connectivity so write_ses() rounding cannot open a joint.
            nr.wires.clear();
            nr.wires.reserve(cr.wires.size());
            for (const auto& w : cr.wires) {
                RoutedWire qw;
                qw.layer = w.layer;
                qw.width = quantize_ses_scalar(w.width, upu);
                qw.pts.reserve(w.pts.size());
                for (const auto& p : w.pts) qw.pts.push_back(quantize_ses_vec(p, upu));
                nr.wires.push_back(std::move(qw));
            }
            nr.vias.clear();
            nr.vias.reserve(cr.vias.size());
            for (const auto& v : cr.vias) {
                nr.vias.push_back(RoutedVia{v.padstack, quantize_ses_vec(v.pos, upu)});
            }
            nr.explain.clear();
            const int target_routed = cr.connections_routed >= 0 ? cr.connections_routed : nr.connections;
            nr.connections_routed = std::max(nr.connections_existing, target_routed);
            if (nr.connections > 0) nr.connections_routed = std::min(nr.connections_routed, nr.connections);
            if (!allow_partial_commit && nr.connections > 0 && !nr.complete()) {
                cert.reject_reason = "incomplete route for net_id " + std::to_string(zn.net_id) +
                                     " rejected because allow_partial_commit is false";
                return cert;
            }
            if (nr.complete()) nr.issues.clear();
        } else {
            nr.wires.clear();
            nr.vias.clear();
            nr.explain.clear();
            nr.connections_routed = std::clamp(nr.connections_existing, 0, nr.connections);
            if (!nr.complete()) {
                nr.issues = {"left unrouted by conflict-zone partial assignment"};
            } else {
                nr.issues.clear();
            }
        }
    }

    // Recompute aggregate RouteResult summary counters from candidate.nets.
    int total_conns = 0;
    int total_routed = 0;
    int nets_to_route = 0;
    int nets_complete = 0;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const NetRoute& nr = candidate.nets[ni];
        total_conns += nr.connections;
        total_routed += nr.connections_routed;
        if (nr.connections > 0) {
            ++nets_to_route;
            if (nr.complete()) ++nets_complete;
        }
    }
    candidate.connections = total_conns;
    candidate.connections_routed = total_routed;
    candidate.nets_to_route = nets_to_route;
    candidate.nets_complete = nets_complete;

    const ZoneObjective after_obj = measure_zone_objective(candidate, zone);
    cert.objective_delta.routed_nets_delta = after_obj.routed_nets - before_obj.routed_nets;
    cert.objective_delta.routed_connections_delta = after_obj.routed_connections - before_obj.routed_connections;
    cert.objective_delta.vias_delta = after_obj.vias - before_obj.vias;
    cert.objective_delta.track_um_delta = after_obj.track_um - before_obj.track_um;
    cert.report.objective_delta = cert.objective_delta;

    if (cert.objective_delta.routed_nets_delta < 0 || cert.objective_delta.routed_connections_delta < 0) {
        cert.committed = false;
        cert.report.certified = false;
        cert.reject_reason = "solution regresses routed zone nets/connections (routed_nets_delta=" +
                             std::to_string(cert.objective_delta.routed_nets_delta) + ", routed_connections_delta=" +
                             std::to_string(cert.objective_delta.routed_connections_delta) + "); rolled back cleanly";
        return cert;
    }

    // Verify a serialization-equivalent SES-quantized view of ALL emitted copper (selected zone
    // routes, unchanged routes, retained fixed copper, and via padstack diameters) so SES rounding
    // on unchanged copper cannot hide a clearance violation or open a hairline connection.
    Board verify_board = board;
    for (auto& vp : verify_board.vias) vp.diameter = quantize_ses_scalar(vp.diameter, upu);
    for (auto& fw : verify_board.fixed_wires) {
        fw.width = quantize_ses_scalar(fw.width, upu);
        for (auto& p : fw.pts) p = quantize_ses_vec(p, upu);
    }
    for (auto& fv : verify_board.fixed_vias) fv.pos = quantize_ses_vec(fv.pos, upu);

    RouteResult verify_candidate = candidate;
    for (auto& nr : verify_candidate.nets) {
        for (auto& w : nr.wires) {
            w.width = quantize_ses_scalar(w.width, upu);
            for (auto& p : w.pts) p = quantize_ses_vec(p, upu);
        }
        for (auto& v : nr.vias) v.pos = quantize_ses_vec(v.pos, upu);
    }
    for (auto& part : verify_candidate.fixed_wire_kept_parts) {
        part.second.width = quantize_ses_scalar(part.second.width, upu);
        for (auto& p : part.second.pts) p = quantize_ses_vec(p, upu);
    }

    std::vector<Violation> violations = verify_routes(verify_board, verify_candidate, router_opt);
    for (const auto& zn : zone.nets) {
        const NetRoute& nr = verify_candidate.nets[static_cast<std::size_t>(zn.net_id)];
        const bool check_connectivity =
            nr.connections > 0 && (nr.complete() || chosen_by_net[static_cast<std::size_t>(zn.net_id)] != nullptr);
        if (check_connectivity && !verify_net_copper_connected(verify_board, verify_candidate, zn.net_id)) {
            Vec2 where{};
            const auto& pads = board.nets[static_cast<std::size_t>(zn.net_id)].pads;
            if (!pads.empty() && pads[0] >= 0 && pads[0] < static_cast<int>(board.pads.size())) {
                where = board.pads[static_cast<std::size_t>(pads[0])].pos;
            }
            violations.push_back(Violation{
                "disconnected copper for net " + board.nets[static_cast<std::size_t>(zn.net_id)].name,
                zn.net_id,
                -1,
                where,
            });
        }
    }
    cert.report.certification_violations = static_cast<int>(violations.size());
    if (!violations.empty()) {
        cert.committed = false;
        cert.report.certified = false;
        cert.violations = std::move(violations);
        cert.reject_reason = "certification reported " + std::to_string(cert.violations.size()) +
                             " violation(s) (verify_routes / copper connectivity); rolled back cleanly";
        return cert;
    }

    result = std::move(candidate);
    cert.committed = true;
    cert.report.certified = true;
    return cert;
}

ConflictCertificationResult certify_and_apply_core_grow_solution(const Board& board,
                                                                 const RouterOptions& router_opt,
                                                                 const ConflictZone& zone,
                                                                 const ConflictSatResult& solution,
                                                                 int target_net_id,
                                                                 RouteResult& result) {
    ConflictCertificationResult cert;
    cert.report = solution.report;
    cert.report.certified = false;
    cert.report.certification_violations = 0;

    if (solution.status != ConflictSatStatus::Sat || solution.report.chosen_candidates.size() != zone.nets.size()) {
        cert.reject_reason = "core-grow commit requires a complete SAT assignment";
        return cert;
    }
    if (target_net_id < 0 || target_net_id >= static_cast<int>(board.nets.size()) ||
        static_cast<std::size_t>(target_net_id) >= result.nets.size()) {
        cert.reject_reason = "invalid target_net_id";
        return cert;
    }

    // When target completes all its connections, delegate directly to strict conflict certification.
    if (result.nets[static_cast<std::size_t>(target_net_id)].connections > 0 &&
        result.nets[static_cast<std::size_t>(target_net_id)].connections_routed + 1 >=
            result.nets[static_cast<std::size_t>(target_net_id)].connections) {
        ConflictZone full_zone = zone;
        for (auto& zn : full_zone.nets) {
            if (zn.net_id == target_net_id && zn.required_connections != 0) {
                zn.required_connections = result.nets[static_cast<std::size_t>(target_net_id)].connections;
            }
        }
        return certify_and_apply_conflict_solution(board, router_opt, full_zone, solution, result, false);
    }

    // Partial target net (2+ missing connections): verify exact SES-quantized clearance, full
    // connectivity for every non-target zone net, preservation of every existing pad pair on
    // target_net_id, and strictly more physically connected pads on target_net_id.
    std::vector<std::uint8_t> seen_net(board.nets.size(), 0);
    for (const auto& zn : zone.nets) {
        if (zn.net_id < 0 || zn.net_id >= static_cast<int>(board.nets.size()) ||
            static_cast<std::size_t>(zn.net_id) >= result.nets.size() || seen_net[static_cast<std::size_t>(zn.net_id)]) {
            cert.reject_reason = "invalid or duplicate net_id in ConflictZone";
            return cert;
        }
        if (zn.required_connections == 0 &&
            (default_required_connections(board, router_opt, zn.net_id).count > 0 ||
             result.nets[static_cast<std::size_t>(zn.net_id)].connections > 0)) {
            cert.reject_reason = "cannot set required_connections to zero for net_id " + std::to_string(zn.net_id);
            return cert;
        }
        seen_net[static_cast<std::size_t>(zn.net_id)] = 1;
    }
    if (!seen_net[static_cast<std::size_t>(target_net_id)]) {
        cert.reject_reason = "target_net_id is missing from ConflictZone";
        return cert;
    }

    std::vector<const ChosenCandidate*> chosen_by_net(board.nets.size(), nullptr);
    for (const auto& cc : solution.report.chosen_candidates) {
        if (cc.net_id < 0 || cc.net_id >= static_cast<int>(board.nets.size()) ||
            !seen_net[static_cast<std::size_t>(cc.net_id)] || cc.candidate_id < 0 ||
            chosen_by_net[static_cast<std::size_t>(cc.net_id)] != nullptr) {
            cert.reject_reason = "invalid solution choice in core-grow commit";
            return cert;
        }
        chosen_by_net[static_cast<std::size_t>(cc.net_id)] = &cc;
    }

    const double upu = board.units_per_um();
    auto quantize_board = [&]() {
        Board qb = board;
        for (auto& vp : qb.vias) vp.diameter = quantize_ses_scalar(vp.diameter, upu);
        for (auto& fw : qb.fixed_wires) {
            fw.width = quantize_ses_scalar(fw.width, upu);
            for (auto& p : fw.pts) p = quantize_ses_vec(p, upu);
        }
        for (auto& fv : qb.fixed_vias) fv.pos = quantize_ses_vec(fv.pos, upu);
        return qb;
    };
    auto quantize_result = [&](const RouteResult& src) {
        RouteResult qr = src;
        for (auto& nr : qr.nets) {
            for (auto& w : nr.wires) {
                w.width = quantize_ses_scalar(w.width, upu);
                for (auto& p : w.pts) p = quantize_ses_vec(p, upu);
            }
            for (auto& v : nr.vias) v.pos = quantize_ses_vec(v.pos, upu);
        }
        for (auto& part : qr.fixed_wire_kept_parts) {
            part.second.width = quantize_ses_scalar(part.second.width, upu);
            for (auto& p : part.second.pts) p = quantize_ses_vec(p, upu);
        }
        return qr;
    };

    const Board verify_board = quantize_board();
    const RouteResult verify_before = quantize_result(result);
    std::vector<int> before_target_comp;
    int before_target_pairs = 0;
    bool before_target_all = false;
    if (!net_copper_pad_components(verify_board, verify_before, target_net_id, before_target_comp,
                                   before_target_pairs, before_target_all)) {
        cert.reject_reason = "target net pads lack copper shapes for connectivity check";
        return cert;
    }

    RouteResult candidate = result;
    const ZoneObjective before_obj = measure_zone_objective(candidate, zone);
    const int nl = static_cast<int>(board.layers.size());

    for (const auto& zn : zone.nets) {
        const ChosenCandidate* cc = chosen_by_net[static_cast<std::size_t>(zn.net_id)];
        if (cc == nullptr) {
            cert.reject_reason = "missing chosen candidate for zone net";
            return cert;
        }
        int cidx = cc->candidate_index;
        if (cidx < 0 || cidx >= static_cast<int>(zn.candidates.size()) ||
            zn.candidates[static_cast<std::size_t>(cidx)].candidate_id != cc->candidate_id) {
            cidx = -1;
            for (std::size_t k = 0; k < zn.candidates.size(); ++k) {
                if (zn.candidates[k].candidate_id == cc->candidate_id) {
                    cidx = static_cast<int>(k);
                    break;
                }
            }
        }
        if (cidx < 0) {
            cert.reject_reason = "chosen candidate not found for zone net";
            return cert;
        }
        const CandidateRoute& cr = zn.candidates[static_cast<std::size_t>(cidx)];
        for (const auto& w : cr.wires) {
            if (w.layer < 0 || w.layer >= nl ||
                !valid_ses_wire_width(w.width, upu, board.nets[static_cast<std::size_t>(zn.net_id)].min_width)) {
                cert.reject_reason = "invalid wire layer or width in core-grow candidate";
                return cert;
            }
        }
        for (const auto& v : cr.vias) {
            if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) {
                cert.reject_reason = "invalid via padstack in core-grow candidate";
                return cert;
            }
        }
        NetRoute& nr = candidate.nets[static_cast<std::size_t>(zn.net_id)];
        nr.wires.clear();
        nr.wires.reserve(cr.wires.size());
        for (const auto& w : cr.wires) {
            RoutedWire qw;
            qw.layer = w.layer;
            qw.width = quantize_ses_scalar(w.width, upu);
            qw.pts.reserve(w.pts.size());
            for (const auto& p : w.pts) qw.pts.push_back(quantize_ses_vec(p, upu));
            nr.wires.push_back(std::move(qw));
        }
        nr.vias.clear();
        nr.vias.reserve(cr.vias.size());
        for (const auto& v : cr.vias) {
            nr.vias.push_back(RoutedVia{v.padstack, quantize_ses_vec(v.pos, upu)});
        }
        nr.explain.clear();
        if (zn.net_id != target_net_id) {
            if (cr.connections_routed >= 0 && cr.connections_routed < nr.connections) {
                cert.reject_reason = "moved blocker candidate is incomplete";
                return cert;
            }
            nr.connections_routed = nr.connections;
            nr.issues.clear();
        }
    }

    const RouteResult verify_candidate = quantize_result(candidate);
    std::vector<int> after_target_comp;
    int after_target_pairs = 0;
    bool after_target_all = false;
    if (!net_copper_pad_components(verify_board, verify_candidate, target_net_id, after_target_comp,
                                   after_target_pairs, after_target_all) ||
        after_target_comp.size() != before_target_comp.size()) {
        cert.reject_reason = "target net copper connectivity check failed";
        return cert;
    }
    for (std::size_t a = 0; a < before_target_comp.size(); ++a) {
        for (std::size_t b = a + 1; b < before_target_comp.size(); ++b) {
            if (before_target_comp[a] == before_target_comp[b] && after_target_comp[a] != after_target_comp[b]) {
                cert.reject_reason = "target net lost an existing pad connection";
                return cert;
            }
        }
    }
    if (after_target_pairs <= before_target_pairs) {
        cert.reject_reason = "target net did not gain a verified physical pad connection";
        return cert;
    }

    {
        NetRoute& tnr = candidate.nets[static_cast<std::size_t>(target_net_id)];
        tnr.connections_routed = std::clamp(std::max(tnr.connections_existing, after_target_pairs), 0, tnr.connections);
        if (tnr.complete()) tnr.issues.clear();
    }

    std::vector<Violation> violations = verify_routes(verify_board, verify_candidate, router_opt);
    for (const auto& zn : zone.nets) {
        if (zn.net_id == target_net_id) continue;
        if (!verify_net_copper_connected(verify_board, verify_candidate, zn.net_id)) {
            Vec2 where{};
            const auto& pads = board.nets[static_cast<std::size_t>(zn.net_id)].pads;
            if (!pads.empty() && pads[0] >= 0 && pads[0] < static_cast<int>(board.pads.size())) {
                where = board.pads[static_cast<std::size_t>(pads[0])].pos;
            }
            violations.push_back(Violation{
                "disconnected copper for moved net " + board.nets[static_cast<std::size_t>(zn.net_id)].name,
                zn.net_id,
                -1,
                where,
            });
        }
    }

    cert.report.certification_violations = static_cast<int>(violations.size());
    if (!violations.empty()) {
        cert.committed = false;
        cert.report.certified = false;
        cert.violations = std::move(violations);
        cert.reject_reason = "certification reported " + std::to_string(cert.violations.size()) +
                             " violation(s); rolled back cleanly";
        return cert;
    }

    int total_conns = 0;
    int total_routed = 0;
    int nets_to_route = 0;
    int nets_complete = 0;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const NetRoute& nr = candidate.nets[ni];
        total_conns += nr.connections;
        total_routed += nr.connections_routed;
        if (nr.connections > 0) {
            ++nets_to_route;
            if (nr.complete()) ++nets_complete;
        }
    }
    candidate.connections = total_conns;
    candidate.connections_routed = total_routed;
    candidate.nets_to_route = nets_to_route;
    candidate.nets_complete = nets_complete;

    const ZoneObjective after_obj = measure_zone_objective(candidate, zone);
    cert.objective_delta.routed_nets_delta = after_obj.routed_nets - before_obj.routed_nets;
    cert.objective_delta.routed_connections_delta = after_obj.routed_connections - before_obj.routed_connections;
    cert.objective_delta.vias_delta = after_obj.vias - before_obj.vias;
    cert.objective_delta.track_um_delta = after_obj.track_um - before_obj.track_um;
    cert.report.objective_delta = cert.objective_delta;

    result = std::move(candidate);
    cert.committed = true;
    cert.report.certified = true;
    return cert;
}

}  // namespace kr
