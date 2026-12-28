// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: obstacle- and congestion-aware admissible heuristics (plan item 9).
//
// Two provably admissible backward A* heuristics for post-negotiation search:
//   1. CoarseHeuristic (3D corner-lattice coarse backward A*, B = 1 << shift):
//      Partitions each layer into B x B squares with vertices at lattice corners (l, VX, VY).
//      Runs goal-directed backward A* from the target set toward the source box using consistent
//      Chebyshev L_inf distance, evaluating coarse squares lazily at current obstacle/congestion
//      costs. Because every cell traversal inside a square pays at least its minimum cell cost,
//      any path from a cell to a goal costs at least the minimum distance of its four corners.
//      When the backward pass exhausts the window without reaching any source, no fine path
//      exists (exact failure test).
//   2. FineBackwardHeuristic (direction-free fine-grid backward A*):
//      Stage-2 escalation for searches that still expand heavily after CoarseHeuristic (e.g. a
//      target sealed behind a narrow routed track in exact-occupancy mode). Runs direction-free
//      backward A* on the fine grid (8 bytes/node) with consistent octile L_inf/diagonal guidance
//      and a hard expansion cap so open-space searches cannot blow up. Because bend costs are
//      omitted and stopping early at key `fu` preserves d*(u) >= fu - octile(u, sbox), the
//      bound is strictly admissible and exact when exhausted.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "astar_heap.hpp"
#include "paged_grid.hpp"
#include "parallel_astar.hpp"
#include "search_contract.hpp"

namespace kr::detail {

constexpr float kHeurSqrt2F = 1.41421356237309504880f;
constexpr float kHeurInf = std::numeric_limits<float>::infinity();
// Relative and small additive slack absorbing float accumulation across long paths so h never
// rounds above h*.
constexpr float kHeurRoundSlack = 1.0f - 1e-4f;
constexpr float kHeurAbsSlack = 1e-2f;

inline float coarse_diag_len_dir(int bw, int bh, float ch, float cv, float cd, float cmin) {
    const int mn = bw < bh ? bw : bh;
    const int mx = bw < bh ? bh : bw;
    const float long_c = bw >= bh ? ch : cv;
    return static_cast<float>(mx - mn) * long_c + static_cast<float>(mn - 1) * cd + cmin;
}

inline float box_octile(int x, int y, int x0, int y0, int x1, int y1) {
    const int dx = x < x0 ? x0 - x : (x > x1 ? x - x1 : 0);
    const int dy = y < y0 ? y0 - y : (y > y1 ? y - y1 : 0);
    const int mn = dx < dy ? dx : dy;
    const int mx = dx < dy ? dy : dx;
    return static_cast<float>(mx - mn) + static_cast<float>(mn) * kHeurSqrt2F;
}

inline float box_chebyshev(int x, int y, int x0, int y0, int x1, int y1) {
    const int dx = x < x0 ? x0 - x : (x > x1 ? x - x1 : 0);
    const int dy = y < y0 ? y0 - y : (y > y1 ? y - y1 : 0);
    return static_cast<float>(dx > dy ? dx : dy);
}

// -----------------------------------------------------------------------------
// Monotonic-tightening admissible heuristic cache key (plan item 79, Step MC7)
// -----------------------------------------------------------------------------
// A previously solved admissible backward field H0 stays mathematically admissible
// (h_cached(u) <= h_true(u) for every u in W1) whenever every graph constraint only
// tightened and no cell cost decreased:
//   - same net and goal set,
//   - window subset W1 <= W0 (any path inside W1 is also valid in W0),
//   - no occupancy or history cell decreased since H0 was built (reset generations match),
//   - track/via/corridor/forbid/own-via/mode constraints only tightened,
//   - pres, hard, use_margin, and via_cost are monotonically non-decreasing.
struct MonotonicHeurKey {
    int net = -1;
    int rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0;
    uint64_t goal_hash = 0;
    uint64_t own_hash = 0;
    uint64_t corr_hash = 0;
    uint64_t forbid_gen = 0;
    uint64_t forbid_bars = 0;
    uint64_t monotonic_reset_gen = 0;
    uint64_t ov_monotonic_reset_gen = 0;
    uint32_t no_track_layers = 0;
    float pres = 0.0f;
    double via_cost = 0.0;
    bool hard = false;
    bool use_margin = false;
    bool allow_vias = false;
    bool corr_on = false;
    bool forbid_on = false;
    bool own_stamp_on = false;
    bool weighted = false;
    bool in_overlay = false;
};

inline bool can_reuse_monotonic(const MonotonicHeurKey& cur, const MonotonicHeurKey& cached,
                                bool cached_exhausted, uint64_t cur_src_hash,
                                uint64_t cached_src_hash, bool fine_stage = false) noexcept {
    if (cur.net != cached.net) return false;
    if (cur.goal_hash != cached.goal_hash) return false;
    if (cur.weighted || cached.weighted) return false;
    if (cur.own_stamp_on || cached.own_stamp_on) return false;
    if (cur.monotonic_reset_gen != cached.monotonic_reset_gen) return false;
    if (cur.ov_monotonic_reset_gen != cached.ov_monotonic_reset_gen) return false;
    if (cur.rx0 < cached.rx0 || cur.ry0 < cached.ry0 || cur.rx1 > cached.rx1 || cur.ry1 > cached.ry1) return false;
    if ((cur.no_track_layers & cached.no_track_layers) != cached.no_track_layers) return false;
    if (cur.allow_vias && !cached.allow_vias) return false;
    if (cur.via_cost < cached.via_cost || cur.via_cost < 0.0 || cached.via_cost < 0.0) return false;
    if (cached.own_hash != 0 && cur.own_hash != cached.own_hash) return false;
    if (cached.corr_on && (!cur.corr_on || cur.corr_hash != cached.corr_hash)) return false;
    if (cached.forbid_on &&
        (!cur.forbid_on || cur.forbid_gen != cached.forbid_gen || cur.forbid_bars < cached.forbid_bars))
        return false;
    if (cached.hard && !cur.hard) return false;
    if (cached.use_margin && !cur.use_margin) return false;
    if (cached.pres < 0.0f || cur.pres < 0.0f) return false;
    if (!cur.hard && cur.pres < cached.pres) return false;
    // Hard via checks can waive a margin-only penalty. Fine fields also admit
    // barred source cells, even when the previous search exhausted its window.
    if (fine_stage && !cached.hard && cached.use_margin && cur.hard) return false;
    if ((fine_stage || !cached_exhausted) && cur_src_hash != cached_src_hash) return false;
    return true;
}

// Strict monotonic reuse check for the search contract.
// Rejects repair overlays and forbid-bar removals so the cached bound stays consistent.
inline bool can_reuse_monotonic_contract(const MonotonicHeurKey& cur, const MonotonicHeurKey& cached,
                                         bool cached_exhausted, uint64_t cur_src_hash,
                                         uint64_t cached_src_hash, bool fine_stage = false) noexcept {
    if (cur.in_overlay || cached.in_overlay) return false;
    if (cached.forbid_on && cur.forbid_bars != cached.forbid_bars) return false;
    return can_reuse_monotonic(cur, cached, cached_exhausted, cur_src_hash, cached_src_hash, fine_stage);
}

// -----------------------------------------------------------------------------
// 1. Corner-lattice 3D coarse backward A*
// -----------------------------------------------------------------------------
class CoarseHeuristic {
public:
    void init(int nl, int nx, int ny, int shift) {
        nl_ = nl;
        nx_ = nx;
        ny_ = ny;
        shift_ = shift;
        b_ = 1 << shift;
        sx_ = (nx + b_ - 1) >> shift;
        sy_ = (ny + b_ - 1) >> shift;
        vx_ = sx_ + 1;
        vy_ = sy_ + 1;
        const std::size_t nv = static_cast<std::size_t>(nl_) * vx_ * vy_;
        const std::size_t ns = static_cast<std::size_t>(nl_) * sx_ * sy_;
        corners_.assign(nv, Corner{});
        sq_eval_.assign(ns, SqEval{});
        sq_h_.assign(ns, SqH{});
        via_eval_.assign(ns, ViaEval{});
        sq_goal_.assign(ns, 0);
        gen_ = 0;
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        stop_f_ = 0.0f;
    }

    std::size_t table_bytes() const noexcept {
        return corners_.capacity() * sizeof(Corner) + sq_eval_.capacity() * sizeof(SqEval) +
               via_eval_.capacity() * sizeof(ViaEval) + sq_h_.capacity() * sizeof(SqH) +
               sq_goal_.capacity() * sizeof(uint32_t);
    }
    int shift() const { return shift_; }
    int sx() const { return sx_; }
    int sy() const { return sy_; }
    bool active() const { return active_; }
    bool exhausted() const { return exhausted_; }
    bool met_window_edge() const { return met_window_edge_; }

    template <typename DecodeFn>
    bool any_source_reachable(const std::vector<int>& sources, DecodeFn&& decode_fn) {
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0_ || x > rx1_ || y < ry0_ || y > ry1_) continue;
            if (std::isfinite(lookup(l, x, y))) return true;
        }
        return false;
    }

    template <typename DecodeFn, typename EvalSqFn, typename EvalViaFn>
    bool build(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
               uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add, DecodeFn&& decode_fn,
               EvalSqFn&& eval_sq, EvalViaFn&& eval_via, long long& expansions_out,
               const std::vector<std::array<float, 8>>* dir_step = nullptr, long long max_exp = 0) {
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        stop_f_ = 0.0f;
        rx0_ = rx0;
        ry0_ = ry0;
        rx1_ = rx1;
        ry1_ = ry1;
        cx0_ = rx0 >> shift_;
        cy0_ = ry0 >> shift_;
        cx1_ = rx1 >> shift_;
        cy1_ = ry1 >> shift_;
        next_gen();

        const uint32_t g = gen_;
        const std::size_t v_plane = static_cast<std::size_t>(vx_) * vy_;
        heap_.clear();

        auto v_idx = [&](int l, int vx, int vy) -> int {
            return static_cast<int>((static_cast<std::size_t>(l) * vy_ + vy) * vx_ + vx);
        };
        auto s_idx = [&](int l, int X, int Y) -> std::size_t {
            return (static_cast<std::size_t>(l) * sy_ + Y) * sx_ + X;
        };

        int marked_sources = 0;
        sbox_x0_ = nx_ + b_;
        sbox_y0_ = ny_ + b_;
        sbox_x1_ = -1;
        sbox_y1_ = -1;
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            const int X = x >> shift_, Y = y >> shift_;
            ++marked_sources;
            sbox_x0_ = std::min(sbox_x0_, vx_coord(X));
            sbox_y0_ = std::min(sbox_y0_, vy_coord(Y));
            sbox_x1_ = std::max(sbox_x1_, vx_coord(X + 1));
            sbox_y1_ = std::max(sbox_y1_, vy_coord(Y + 1));
            for (int dy = 0; dy <= 1; ++dy)
                for (int dx = 0; dx <= 1; ++dx) corners_[v_idx(l, X + dx, Y + dy)].tag = g | kBitSrc;
        }
        if (marked_sources == 0) return false;

        // Chebyshev L_inf on clipped corner coordinates (vx_coord, vy_coord) is consistent on
        // every corner-lattice edge, including partial boundary squares where bw < B or bh < B.
        auto hs_corner = [&](int VX, int VY) -> float {
            return box_chebyshev(vx_coord(VX), vy_coord(VY), sbox_x0_, sbox_y0_, sbox_x1_, sbox_y1_);
        };

        int seeded_goals = 0;
        for (int gn : goals) {
            int l, x, y;
            decode_fn(gn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            const int X = x >> shift_, Y = y >> shift_;
            const std::size_t si = s_idx(l, X, Y);
            if (sq_goal_[si] == g) continue;
            sq_goal_[si] = g;
            ++seeded_goals;
            for (int dy = 0; dy <= 1; ++dy)
                for (int dx = 0; dx <= 1; ++dx) {
                    const int VX = X + dx, VY = Y + dy;
                    const int vi = v_idx(l, VX, VY);
                    Corner& cr = corners_[vi];
                    const bool cur = (cr.tag & kGenMask) == g;
                    if (!cur || !(cr.tag & kBitSeen)) {
                        cr.d = 0.0f;
                        cr.tag = g | (cur ? (cr.tag & kBitSrc) : 0u) | kBitSeen;
                        heap_.push(heap_key(hs_corner(VX, VY), vi));
                    }
                }
        }
        if (seeded_goals == 0) return false;

        auto get_sq = [&](int l, int X, int Y, int& bw, int& bh) -> float {
            const int fx0 = std::max(rx0_, X << shift_);
            const int fy0 = std::max(ry0_, Y << shift_);
            const int fx1 = std::min(rx1_, ((X + 1) << shift_) - 1);
            const int fy1 = std::min(ry1_, ((Y + 1) << shift_) - 1);
            bw = fx1 - fx0 + 1;
            bh = fy1 - fy0 + 1;
            const std::size_t si = s_idx(l, X, Y);
            SqEval& se = sq_eval_[si];
            if (se.gen == g) return se.w;
            se.gen = g;
            se.w = eval_sq(l, X, Y, fx0, fy0, fx1, fy1);
            return se.w;
        };
        auto get_via = [&](int dest_l, int X, int Y) -> float {
            const std::size_t si = s_idx(dest_l, X, Y);
            ViaEval& ve = via_eval_[si];
            if (ve.gen == g) return ve.w;
            ve.gen = g;
            const int fx0 = std::max(rx0_, X << shift_);
            const int fy0 = std::max(ry0_, Y << shift_);
            const int fx1 = std::min(rx1_, ((X + 1) << shift_) - 1);
            const int fy1 = std::min(ry1_, ((Y + 1) << shift_) - 1);
            ve.w = eval_via(dest_l, X, Y, fx0, fy0, fx1, fy1);
            return ve.w;
        };

        auto relax = [&](int vi, int VX, int VY, float nd) {
            Corner& cr = corners_[vi];
            const bool cur = (cr.tag & kGenMask) == g;
            if (cur && (cr.tag & kBitSeen) && nd >= cr.d) return;
            cr.d = nd;
            cr.tag = g | (cur ? (cr.tag & kBitSrc) : 0u) | kBitSeen;
            heap_.push(heap_key(nd + hs_corner(VX, VY), vi));
        };

        bool source_reached = false;
        bool has_cap = false;
        float cap_f = kHeurInf;
        const bool do_vias = allow_vias && nl_ > 1;
        const bool use_cap = cap_mult > 0.0f;

        while (!heap_.empty()) {
            const uint64_t top = heap_.pop();
            const int vi = heap_node(top);
            const float fu = heap_f(top);
            Corner& cr = corners_[vi];
            if ((cr.tag & (kGenMask | kBitSettled)) == (g | kBitSettled)) continue;
            if ((has_cap && fu >= cap_f) || (max_exp > 0 && expansions_out >= max_exp)) {
                stop_f_ = fu;
                exhausted_ = false;
                active_ = true;
                return true;
            }
            cr.tag |= kBitSettled;
            const float du = cr.d;
            ++expansions_out;
            if (!source_reached && (cr.tag & kBitSrc)) {
                source_reached = true;
                if (use_cap) {
                    cap_f = std::max(fu * cap_mult + cap_add, fu + cap_add);
                    has_cap = true;
                }
            }
            const int l = static_cast<int>(static_cast<std::size_t>(vi) / v_plane);
            const std::size_t rem = static_cast<std::size_t>(vi) - static_cast<std::size_t>(l) * v_plane;
            const int VY = static_cast<int>(rem / static_cast<std::size_t>(vx_));
            const int VX = static_cast<int>(rem - static_cast<std::size_t>(VY) * vx_);
            if ((rx0_ > 0 && VX == cx0_) || (rx1_ < nx_ - 1 && VX == cx1_ + 1) ||
                (ry0_ > 0 && VY == cy0_) || (ry1_ < ny_ - 1 && VY == cy1_ + 1)) {
                met_window_edge_ = true;
            }

            const bool tracks_ok = l >= 32 || !(no_track_layers & (1u << l));
            const int x_lo = std::max(cx0_, VX - 1);
            const int x_hi = std::min(cx1_, VX);
            const int y_lo = std::max(cy0_, VY - 1);
            const int y_hi = std::min(cy1_, VY);

            if (tracks_ok) {
                float ch = 1.0f, cv = 1.0f, cd = kHeurSqrt2F, cmin = 1.0f;
                if (dir_step && static_cast<std::size_t>(l) < dir_step->size()) {
                    const auto& dr = (*dir_step)[static_cast<std::size_t>(l)];
                    ch = std::min(dr[0], dr[1]);
                    cv = std::min(dr[2], dr[1]);
                    cd = std::min(dr[1], ch + cv);
                    cmin = std::min(ch, cv);
                }
                for (int Y = y_lo; Y <= y_hi; ++Y) {
                    for (int X = x_lo; X <= x_hi; ++X) {
                        int bw = 0, bh = 0;
                        const float w = get_sq(l, X, Y, bw, bh);
                        if (!std::isfinite(w)) continue;
                        const int ox = (VX == X) ? (X + 1) : X;
                        const int oy = (VY == Y) ? (Y + 1) : Y;
                        relax(v_idx(l, ox, VY), ox, VY, du + static_cast<float>(bw) * ch * w);
                        relax(v_idx(l, VX, oy), VX, oy, du + static_cast<float>(bh) * cv * w);
                        relax(v_idx(l, ox, oy), ox, oy, du + coarse_diag_len_dir(bw, bh, ch, cv, cd, cmin) * w);
                    }
                }
            }
            if (do_vias) {
                for (int Y = y_lo; Y <= y_hi; ++Y) {
                    for (int X = x_lo; X <= x_hi; ++X) {
                        const float vw = get_via(l, X, Y);
                        if (!std::isfinite(vw)) continue;
                        const float nd = du + vw;
                        for (int lp = 0; lp < nl_; ++lp) {
                            if (lp == l) continue;
                            const int dvi = v_idx(lp, VX, VY);
                            const bool dst_src = (corners_[dvi].tag & (kGenMask | kBitSrc)) == (g | kBitSrc);
                            int bw = 0, bh = 0;
                            if (!dst_src && !std::isfinite(get_sq(lp, X, Y, bw, bh))) continue;
                            relax(dvi, VX, VY, nd);
                        }
                    }
                }
            }
        }
        exhausted_ = true;
        stop_f_ = kHeurInf;
        if (!source_reached) return false;
        active_ = true;
        return true;
    }

    inline float lookup(int l, int x, int y) {
        const int X = x >> shift_;
        const int Y = y >> shift_;
        const std::size_t si = (static_cast<std::size_t>(l) * sy_ + Y) * sx_ + X;
        SqH& sh = sq_h_[si];
        if (sh.gen == gen_) return sh.h;
        sh.gen = gen_;
        if (sq_goal_[si] == gen_) {
            sh.h = 0.0f;
            return 0.0f;
        }
        const std::size_t base = (static_cast<std::size_t>(l) * vy_ + Y) * vx_ + X;
        auto cd = [&](std::size_t idx, int VX, int VY) -> float {
            const Corner& c = corners_[idx];
            if ((c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled)) return c.d;
            if (exhausted_) return kHeurInf;
            const float lb = stop_f_ - box_chebyshev(vx_coord(VX), vy_coord(VY), sbox_x0_, sbox_y0_, sbox_x1_, sbox_y1_);
            return lb > 0.0f ? lb : 0.0f;
        };
        const float mn = std::min({cd(base, X, Y), cd(base + 1, X + 1, Y), cd(base + vx_, X, Y + 1),
                                   cd(base + vx_ + 1, X + 1, Y + 1)});
        if (!std::isfinite(mn)) {
            sh.h = kHeurInf;
        } else {
            const float v = mn * kHeurRoundSlack - kHeurAbsSlack;
            sh.h = v > 0.0f ? v : 0.0f;
        }
        return sh.h;
    }

private:
    static constexpr uint32_t kBitSrc = 1u;
    static constexpr uint32_t kBitSeen = 2u;
    static constexpr uint32_t kBitSettled = 4u;
    static constexpr uint32_t kGenMask = ~7u;

    struct Corner {
        float d = 0.0f;
        uint32_t tag = 0;
    };
    struct SqEval {
        float w = 0.0f;
        uint32_t gen = 0;
    };
    struct ViaEval {
        float w = 0.0f;
        uint32_t gen = 0;
    };
    struct SqH {
        float h = 0.0f;
        uint32_t gen = 0;
    };

    inline int vx_coord(int VX) const {
        if (VX <= cx0_) return rx0_;
        if (VX > cx1_) return rx1_ + 1;
        return VX << shift_;
    }
    inline int vy_coord(int VY) const {
        if (VY <= cy0_) return ry0_;
        if (VY > cy1_) return ry1_ + 1;
        return VY << shift_;
    }

    void next_gen() {
        gen_ += 8u;
        if (gen_ == 0u) {
            for (auto& c : corners_) c.tag = 0;
            for (auto& s : sq_eval_) s.gen = 0;
            for (auto& v : via_eval_) v.gen = 0;
            for (auto& h : sq_h_) h.gen = 0;
            std::fill(sq_goal_.begin(), sq_goal_.end(), 0);
            gen_ = 8u;
        }
    }

    int nl_ = 0, nx_ = 0, ny_ = 0;
    int shift_ = 2, b_ = 4;
    int sx_ = 0, sy_ = 0, vx_ = 0, vy_ = 0;
    int rx0_ = 0, ry0_ = 0, rx1_ = 0, ry1_ = 0;
    int cx0_ = 0, cy0_ = 0, cx1_ = 0, cy1_ = 0;
    int sbox_x0_ = 0, sbox_y0_ = 0, sbox_x1_ = 0, sbox_y1_ = 0;
    uint32_t gen_ = 0;
    bool active_ = false;
    bool exhausted_ = false;
    bool met_window_edge_ = false;
    float stop_f_ = 0.0f;
    std::vector<Corner> corners_;
    std::vector<SqEval> sq_eval_;
    std::vector<ViaEval> via_eval_;
    std::vector<SqH> sq_h_;
    std::vector<uint32_t> sq_goal_;
    RadixHeap heap_;
};

// -----------------------------------------------------------------------------
// 1b. Exact integer consistent 4-triangle B=4 coarse backward A* (plan item 207)
// -----------------------------------------------------------------------------
// Each B=4 square covers the closed 5x5 cell box [4X..4X+4] x [4Y..4Y+4] clipped to the search
// window, so every 8-way fine step lies wholly inside at least one square. Four triangles meet
// at the square center M(4X+2, 4Y+2) and interpolate distances with exact integer weights that
// sum to 4. Edge weights E_h = 4*w_h, E_v = 4*w_v, and E_m = 2*min(w_h, w_v, w_d) keep the
// interpolated floor bound consistent on every fine planar step and via step.
class CoarseTriangleHeuristic {
public:
    void init(int nl, int nx, int ny) {
        nl_ = nl;
        nx_ = nx;
        ny_ = ny;
        sx_ = (nx + 3) >> 2;
        sy_ = (ny + 3) >> 2;
        vx_ = sx_ + 1;
        vy_ = sy_ + 1;
        v_plane_ = static_cast<std::size_t>(vx_) * vy_;
        s_plane_ = static_cast<std::size_t>(sx_) * sy_;
        n_corners_ = static_cast<std::size_t>(nl_) * v_plane_;
        n_centers_ = static_cast<std::size_t>(nl_) * s_plane_;
        verts_.assign(n_corners_ + n_centers_, Vertex{});
        sq_eval_.assign(n_centers_, SqEval{});
        via_eval_.assign(n_centers_, ViaEval{});
        gen_ = 0;
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        stopped_on_max_f_ = false;
        stop_f_u_ = 0;
        c_min_ = kUnitsPerCell;
    }

    std::size_t table_bytes() const noexcept {
        return verts_.capacity() * sizeof(Vertex) + sq_eval_.capacity() * sizeof(SqEval) +
               via_eval_.capacity() * sizeof(ViaEval);
    }
    int sx() const noexcept { return sx_; }
    bool active() const noexcept { return active_; }
    bool exhausted() const noexcept { return exhausted_; }
    bool met_window_edge() const noexcept { return met_window_edge_; }
    bool stopped_on_max_f() const noexcept { return stopped_on_max_f_; }
    uint32_t stop_f_units() const noexcept { return stop_f_u_; }

    template <typename DecodeFn>
    bool any_source_reachable(const std::vector<int>& sources, DecodeFn&& decode_fn) const {
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0_ || x > rx1_ || y < ry0_ || y > ry1_) continue;
            if (lookup_units(l, x, y) != kNoCost) return true;
        }
        return false;
    }

    template <typename DecodeFn, typename EvalSqFn, typename EvalViaFn>
    bool build_units(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
                     uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add,
                     const std::vector<std::array<float, 8>>& dir_step, DecodeFn&& decode_fn, EvalSqFn&& eval_sq,
                     EvalViaFn&& eval_via, long long& expansions_out, long long max_exp = 0,
                     uint32_t max_f_u = kNoCost) {
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        stopped_on_max_f_ = false;
        stop_f_u_ = 0;
        rx0_ = rx0;
        ry0_ = ry0;
        rx1_ = rx1;
        ry1_ = ry1;
        cx0_ = rx0 >> 2;
        cy0_ = ry0 >> 2;
        cx1_ = rx1 >> 2;
        cy1_ = ry1 >> 2;
        next_gen();

        // Compute the minimum step unit across all track-allowed layers for Chebyshev guidance.
        uint32_t cmin = kNoCost;
        for (int l = 0; l < nl_; ++l) {
            if (l < 32 && (no_track_layers & (1u << l))) continue;
            const auto& dr = dir_step[static_cast<std::size_t>(l)];
            for (int d = 0; d < 8; ++d) cmin = std::min(cmin, cost_units(dr[static_cast<std::size_t>(d)]));
        }
        c_min_ = (cmin == kNoCost) ? 0u : cmin;

        const uint32_t g = gen_;
        heap_.clear();

        auto c_idx = [&](int l, int VX, int VY) -> std::size_t {
            return (static_cast<std::size_t>(l) * vy_ + VY) * vx_ + VX;
        };
        auto m_idx = [&](int l, int X, int Y) -> std::size_t {
            return n_corners_ + (static_cast<std::size_t>(l) * sy_ + Y) * sx_ + X;
        };
        auto s_idx = [&](int l, int X, int Y) -> std::size_t {
            return (static_cast<std::size_t>(l) * sy_ + Y) * sx_ + X;
        };

        int marked_sources = 0;
        sx0_ = nx_ + 4;
        sy0_ = ny_ + 4;
        sx1_ = -1;
        sy1_ = -1;
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            const int X = x >> 2, Y = y >> 2;
            ++marked_sources;
            sx0_ = std::min(sx0_, X << 2);
            sy0_ = std::min(sy0_, Y << 2);
            sx1_ = std::max(sx1_, (X << 2) + 4);
            sy1_ = std::max(sy1_, (Y << 2) + 4);
            verts_[c_idx(l, X, Y)].tag = g | kBitSrc;
            verts_[c_idx(l, X + 1, Y)].tag = g | kBitSrc;
            verts_[c_idx(l, X, Y + 1)].tag = g | kBitSrc;
            verts_[c_idx(l, X + 1, Y + 1)].tag = g | kBitSrc;
            verts_[m_idx(l, X, Y)].tag = g | kBitSrc;
        }
        if (marked_sources == 0) return false;

        auto hs_pt = [&](int px, int py) -> uint32_t {
            return box_chebyshev_units(px, py, sx0_, sy0_, sx1_, sy1_, c_min_);
        };

        auto seed_vert = [&](std::size_t vid, int px, int py) {
            Vertex& v = verts_[vid];
            const bool cur = (v.tag & kGenMask) == g;
            if (cur && (v.tag & kBitSeen)) return;
            v.d = 0u;
            v.tag = g | (cur ? (v.tag & kBitSrc) : 0u) | kBitSeen;
            const uint32_t hb = hs_pt(px, py);
            heap_.push((static_cast<uint64_t>(hb) << 32) | static_cast<uint32_t>(vid));
        };

        int seeded_goals = 0;
        for (int gn : goals) {
            int l, x, y;
            decode_fn(gn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            const int X = x >> 2, Y = y >> 2;
            const int bx = X << 2, by = Y << 2;
            ++seeded_goals;
            seed_vert(c_idx(l, X, Y), bx, by);
            seed_vert(c_idx(l, X + 1, Y), bx + 4, by);
            seed_vert(c_idx(l, X, Y + 1), bx, by + 4);
            seed_vert(c_idx(l, X + 1, Y + 1), bx + 4, by + 4);
            seed_vert(m_idx(l, X, Y), bx + 2, by + 2);
        }
        if (seeded_goals == 0) return false;

        bool saturated = false;
        auto mul_u32 = [](uint32_t v, uint32_t k) -> uint32_t {
            const uint64_t p = static_cast<uint64_t>(v) * k;
            return p >= kNoCost ? kNoCost : static_cast<uint32_t>(p);
        };
        auto get_sq = [&](int l, int X, int Y) -> float {
            const std::size_t si = s_idx(l, X, Y);
            SqEval& se = sq_eval_[si];
            if (se.gen == g) return se.w;
            se.gen = g;
            const int fx0 = std::max(rx0_, X << 2);
            const int fy0 = std::max(ry0_, Y << 2);
            const int fx1 = std::min(rx1_, (X << 2) + 4);
            const int fy1 = std::min(ry1_, (Y << 2) + 4);
            se.w = eval_sq(l, X, Y, fx0, fy0, fx1, fy1);
            return se.w;
        };
        auto get_via = [&](int dest_l, int X, int Y) -> uint32_t {
            const std::size_t si = s_idx(dest_l, X, Y);
            ViaEval& ve = via_eval_[si];
            if (ve.gen == g) return ve.w;
            ve.gen = g;
            const int fx0 = std::max(rx0_, X << 2);
            const int fy0 = std::max(ry0_, Y << 2);
            const int fx1 = std::min(rx1_, (X << 2) + 4);
            const int fy1 = std::min(ry1_, (Y << 2) + 4);
            const float vw = eval_via(dest_l, X, Y, fx0, fy0, fx1, fy1);
            if (!std::isfinite(vw)) {
                ve.w = kNoCost;
            } else {
                ve.w = cost_units(vw);
                if (ve.w == kNoCost) saturated = true;
            }
            return ve.w;
        };
        auto relax = [&](std::size_t vid, int px, int py, uint32_t nd) {
            if (nd == kNoCost) {
                saturated = true;
                return;
            }
            Vertex& v = verts_[vid];
            const bool cur = (v.tag & kGenMask) == g;
            if (cur && (v.tag & kBitSeen) && nd >= v.d) return;
            v.d = nd;
            v.tag = g | (cur ? (v.tag & kBitSrc) : 0u) | kBitSeen;
            const uint32_t fu = add_cost(nd, hs_pt(px, py));
            heap_.push((static_cast<uint64_t>(fu) << 32) | static_cast<uint32_t>(vid));
        };

        bool source_reached = false;
        bool has_cap = false;
        uint32_t cap_u = kNoCost;
        const bool do_vias = allow_vias && nl_ > 1;
        const bool use_cap = cap_mult > 0.0f;
        const uint32_t cap_add_u = cap_add > 0.0f ? cost_units(cap_add) : 0u;
        long long my_exp = 0;

        while (!heap_.empty()) {
            const uint64_t top = heap_.pop();
            const uint32_t fu = static_cast<uint32_t>(top >> 32);
            const std::size_t vid = static_cast<std::size_t>(static_cast<uint32_t>(top));
            Vertex& v = verts_[vid];
            if ((v.tag & (kGenMask | kBitSettled)) == (g | kBitSettled)) continue;
            const bool hit_cap = has_cap && fu >= cap_u;
            const bool hit_exp = max_exp > 0 && my_exp >= max_exp;
            const bool hit_max_f = max_f_u < kNoCost && fu > max_f_u;
            if (fu == kNoCost || hit_cap || hit_exp || hit_max_f) {
                stopped_on_max_f_ = hit_max_f && !hit_cap && !hit_exp && fu != kNoCost;
                stop_f_u_ = fu;
                exhausted_ = false;
                active_ = true;
                return true;
            }
            v.tag |= kBitSettled;
            const uint32_t du = v.d;
            ++expansions_out;
            ++my_exp;
            if (!source_reached && (v.tag & kBitSrc)) {
                source_reached = true;
                if (use_cap) {
                    uint32_t mult_u = fu;
                    if (cap_mult > 1.0f) {
                        const double scaled = static_cast<double>(fu) * static_cast<double>(cap_mult);
                        mult_u = scaled >= static_cast<double>(kNoCost) ? kNoCost : static_cast<uint32_t>(scaled);
                    }
                    cap_u = add_cost(std::max(mult_u, fu), cap_add_u);
                    has_cap = true;
                }
            }

            if (vid < n_corners_) {
                const int l = static_cast<int>(vid / v_plane_);
                const std::size_t rem = vid - static_cast<std::size_t>(l) * v_plane_;
                const int VY = static_cast<int>(rem / static_cast<std::size_t>(vx_));
                const int VX = static_cast<int>(rem - static_cast<std::size_t>(VY) * vx_);
                const int px = VX << 2, py = VY << 2;
                if ((rx0_ > 0 && px <= rx0_) || (rx1_ < nx_ - 1 && px >= rx1_) ||
                    (ry0_ > 0 && py <= ry0_) || (ry1_ < ny_ - 1 && py >= ry1_)) {
                    met_window_edge_ = true;
                }
                const bool tracks_ok = l >= 32 || !(no_track_layers & (1u << l));
                const int x_lo = std::max(cx0_, VX - 1);
                const int x_hi = std::min(cx1_, VX);
                const int y_lo = std::max(cy0_, VY - 1);
                const int y_hi = std::min(cy1_, VY);
                if (tracks_ok) {
                    const auto& dr = dir_step[static_cast<std::size_t>(l)];
                    const float sh = std::min(dr[0], dr[4]);
                    const float sv = std::min(dr[2], dr[6]);
                    const float sd = std::min({dr[1], dr[3], dr[5], dr[7]});
                    for (int Y = y_lo; Y <= y_hi; ++Y) {
                        for (int X = x_lo; X <= x_hi; ++X) {
                            const float w = get_sq(l, X, Y);
                            if (!std::isfinite(w)) continue;
                            const uint32_t wh = cost_units(sh * w);
                            const uint32_t wv = cost_units(sv * w);
                            const uint32_t wd = cost_units(sd * w);
                            const uint32_t eh = mul_u32(wh, 4u);
                            const uint32_t ev = mul_u32(wv, 4u);
                            const uint32_t em = mul_u32(std::min({wh, wv, wd}), 2u);
                            const int ox = (VX == X) ? (X + 1) : X;
                            const int oy = (VY == Y) ? (Y + 1) : Y;
                            relax(c_idx(l, ox, VY), ox << 2, py, eh == kNoCost ? kNoCost : add_cost(du, eh));
                            relax(c_idx(l, VX, oy), px, oy << 2, ev == kNoCost ? kNoCost : add_cost(du, ev));
                            relax(m_idx(l, X, Y), (X << 2) + 2, (Y << 2) + 2,
                                  em == kNoCost ? kNoCost : add_cost(du, em));
                        }
                    }
                }
                if (do_vias) {
                    uint32_t min_vw = kNoCost;
                    for (int Y = y_lo; Y <= y_hi; ++Y)
                        for (int X = x_lo; X <= x_hi; ++X) min_vw = std::min(min_vw, get_via(l, X, Y));
                    if (min_vw != kNoCost) {
                        const uint32_t nd = add_cost(du, min_vw);
                        if (nd == kNoCost) {
                            saturated = true;
                        } else {
                            for (int lp = 0; lp < nl_; ++lp) {
                                if (lp == l) continue;
                                relax(c_idx(lp, VX, VY), px, py, nd);
                            }
                        }
                    }
                }
            } else {
                const std::size_t mid = vid - n_corners_;
                const int l = static_cast<int>(mid / s_plane_);
                const std::size_t rem = mid - static_cast<std::size_t>(l) * s_plane_;
                const int Y = static_cast<int>(rem / static_cast<std::size_t>(sx_));
                const int X = static_cast<int>(rem - static_cast<std::size_t>(Y) * sx_);
                const int bx = X << 2, by = Y << 2;
                const int px = bx + 2, py = by + 2;
                if ((rx0_ > 0 && px <= rx0_) || (rx1_ < nx_ - 1 && px >= rx1_) ||
                    (ry0_ > 0 && py <= ry0_) || (ry1_ < ny_ - 1 && py >= ry1_)) {
                    met_window_edge_ = true;
                }
                const bool tracks_ok = l >= 32 || !(no_track_layers & (1u << l));
                if (tracks_ok) {
                    const float w = get_sq(l, X, Y);
                    if (std::isfinite(w)) {
                        const auto& dr = dir_step[static_cast<std::size_t>(l)];
                        const uint32_t wh = cost_units(std::min(dr[0], dr[4]) * w);
                        const uint32_t wv = cost_units(std::min(dr[2], dr[6]) * w);
                        const uint32_t wd = cost_units(std::min({dr[1], dr[3], dr[5], dr[7]}) * w);
                        const uint32_t em = mul_u32(std::min({wh, wv, wd}), 2u);
                        const uint32_t nd = em == kNoCost ? kNoCost : add_cost(du, em);
                        relax(c_idx(l, X, Y), bx, by, nd);
                        relax(c_idx(l, X + 1, Y), bx + 4, by, nd);
                        relax(c_idx(l, X, Y + 1), bx, by + 4, nd);
                        relax(c_idx(l, X + 1, Y + 1), bx + 4, by + 4, nd);
                    }
                }
                if (do_vias) {
                    const uint32_t vw = get_via(l, X, Y);
                    if (vw != kNoCost) {
                        const uint32_t nd = add_cost(du, vw);
                        if (nd == kNoCost) {
                            saturated = true;
                        } else {
                            for (int lp = 0; lp < nl_; ++lp) {
                                if (lp == l) continue;
                                relax(m_idx(lp, X, Y), px, py, nd);
                            }
                        }
                    }
                }
            }
        }
        if (saturated) {
            exhausted_ = false;
            stop_f_u_ = kNoCost;
            active_ = true;
            return true;
        }
        exhausted_ = true;
        stop_f_u_ = kNoCost;
        if (!source_reached) return false;
        active_ = true;
        return true;
    }

    inline uint32_t lookup_units(int l, int x, int y) const {
        const int X = x >> 2;
        const int Y = y >> 2;
        const int lx = x & 3;
        const int ly = y & 3;
        const std::size_t cbase = (static_cast<std::size_t>(l) * vy_ + Y) * vx_ + X;
        const std::size_t midx = n_corners_ + (static_cast<std::size_t>(l) * sy_ + Y) * sx_ + X;
        const int bx = X << 2;
        const int by = Y << 2;
        auto vd = [&](std::size_t idx, int px, int py) -> uint32_t {
            const Vertex& v = verts_[idx];
            if ((v.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled)) return v.d;
            if (exhausted_) return kNoCost;
            return unsettled_bound_units(stop_f_u_, box_chebyshev_units(px, py, sx0_, sy0_, sx1_, sy1_, c_min_));
        };
        if (lx == 0 && ly == 0) return vd(cbase, bx, by);
        uint64_t sum = 0;
        auto add_term = [&](uint32_t w, std::size_t idx, int px, int py) -> bool {
            if (w == 0) return true;
            const uint32_t d = vd(idx, px, py);
            if (d == kNoCost) return false;
            sum += static_cast<uint64_t>(w) * d;
            return true;
        };
        if (ly <= lx) {
            if (lx + ly <= 4) {
                if (!add_term(static_cast<uint32_t>(4 - lx - ly), cbase, bx, by)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(lx - ly), cbase + 1, bx + 4, by)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(2 * ly), midx, bx + 2, by + 2)) return kNoCost;
            } else {
                if (!add_term(static_cast<uint32_t>(lx - ly), cbase + 1, bx + 4, by)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(lx + ly - 4), cbase + vx_ + 1, bx + 4, by + 4)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(2 * (4 - lx)), midx, bx + 2, by + 2)) return kNoCost;
            }
        } else {
            if (lx + ly <= 4) {
                if (!add_term(static_cast<uint32_t>(4 - lx - ly), cbase, bx, by)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(ly - lx), cbase + vx_, bx, by + 4)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(2 * lx), midx, bx + 2, by + 2)) return kNoCost;
            } else {
                if (!add_term(static_cast<uint32_t>(ly - lx), cbase + vx_, bx, by + 4)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(lx + ly - 4), cbase + vx_ + 1, bx + 4, by + 4)) return kNoCost;
                if (!add_term(static_cast<uint32_t>(2 * (4 - ly)), midx, bx + 2, by + 2)) return kNoCost;
            }
        }
        const uint64_t res = sum >> 2;
        return res >= kNoCost ? (kNoCost - 1) : static_cast<uint32_t>(res);
    }

private:
    static constexpr uint32_t kBitSrc = 1u;
    static constexpr uint32_t kBitSeen = 2u;
    static constexpr uint32_t kBitSettled = 4u;
    static constexpr uint32_t kGenMask = ~7u;

    struct Vertex {
        uint32_t d = 0;
        uint32_t tag = 0;
    };
    struct SqEval {
        float w = 0.0f;
        uint32_t gen = 0;
    };
    struct ViaEval {
        uint32_t w = kNoCost;
        uint32_t gen = 0;
    };

    void next_gen() {
        gen_ += 8u;
        if (gen_ == 0u) {
            for (auto& v : verts_) v.tag = 0;
            for (auto& s : sq_eval_) s.gen = 0;
            for (auto& v : via_eval_) v.gen = 0;
            gen_ = 8u;
        }
    }

    int nl_ = 0, nx_ = 0, ny_ = 0;
    int sx_ = 0, sy_ = 0, vx_ = 0, vy_ = 0;
    std::size_t v_plane_ = 0, s_plane_ = 0, n_corners_ = 0, n_centers_ = 0;
    int rx0_ = 0, ry0_ = 0, rx1_ = 0, ry1_ = 0;
    int cx0_ = 0, cy0_ = 0, cx1_ = 0, cy1_ = 0;
    int sx0_ = 0, sy0_ = 0, sx1_ = 0, sy1_ = 0;
    uint32_t gen_ = 0;
    uint32_t c_min_ = kUnitsPerCell;
    bool active_ = false;
    bool exhausted_ = false;
    bool met_window_edge_ = false;
    bool stopped_on_max_f_ = false;
    uint32_t stop_f_u_ = 0;
    std::vector<Vertex> verts_;
    std::vector<SqEval> sq_eval_;
    std::vector<ViaEval> via_eval_;
    RadixHeap heap_;
};

// Step-unit configuration and early-stop cost limit for FineBackwardHeuristic::build_units().
struct FineUnitsConfig {
    uint32_t ch = kUnitsPerCell;
    uint32_t cv = kUnitsPerCell;
    uint32_t cd = kDiagUnits;
    uint32_t max_f_u = kNoCost;
};

// -----------------------------------------------------------------------------
// 2. Direction-free fine-grid backward A* (Stage-2 escalation)
// -----------------------------------------------------------------------------
class FineBackwardHeuristic {
public:
    static constexpr std::size_t kDefaultRetainBytes = 32u * 1024u * 1024u;
    static constexpr std::size_t kDefaultHighWaterBytes = 48u * 1024u * 1024u;
    static constexpr std::size_t kAutoHighWater = ~std::size_t{0};
    static constexpr std::size_t kDefaultRecycleTiles = (16u * 1024u * 1024u) / (kTileCells * 8u);

    void init(int nl, int nx, int ny, bool flat = false, std::size_t recycle_tiles = kDefaultRecycleTiles,
              std::size_t retain_bytes = kDefaultRetainBytes,
              std::size_t high_water_bytes = kAutoHighWater) {
        nl_ = nl;
        nx_ = nx;
        ny_ = ny;
        layer_cells_ = static_cast<std::size_t>(nx) * ny;
        recycle_tiles_ = recycle_tiles;
        retain_bytes_ = retain_bytes;
        if (high_water_bytes == kAutoHighWater) {
            const std::size_t half = retain_bytes / 2u;
            high_water_bytes_ = retain_bytes <= (~std::size_t{0}) - half ? (retain_bytes + half) : (~std::size_t{0});
        } else {
            high_water_bytes_ = std::max(retain_bytes, high_water_bytes);
        }
        if (flat) {
            cells_ = {};
            lines_per_row_ = (static_cast<std::size_t>(nx) + 7) / 8;
            flat_.assign(lines_per_row_ * ny * nl, Line{});
        } else {
            flat_ = std::vector<Line>{};
            cells_.init(nl, nx, ny);
        }
        gen_ = 0;
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        units_mode_ = false;
        stopped_on_max_f_ = false;
        stop_f_ = 0.0f;
        stop_f_u_ = 0;
        ch_b_ = kUnitsPerCell;
        cv_b_ = kUnitsPerCell;
        cd_b_ = kDiagUnits;
    }

    // Step-unit configuration and early-stop cost limit for build_units().
    using UnitsConfig = FineUnitsConfig;

    bool initialized() const { return !flat_.empty() || !cells_.empty(); }
    bool active() const { return active_; }
    bool exhausted() const { return exhausted_; }
    bool met_window_edge() const { return met_window_edge_; }
    bool stopped_on_max_f() const noexcept { return stopped_on_max_f_; }
    float stop_f() const noexcept { return stop_f_; }
    uint32_t stop_f_units() const noexcept { return stop_f_u_; }
    std::size_t allocated_tiles() const noexcept { return cells_.allocated_tiles(); }
    std::size_t table_bytes() const noexcept { return flat_.capacity() * sizeof(Line) + cells_.storage_bytes(); }
    std::size_t slab_bytes() const noexcept { return cells_.slab_bytes(); }
    std::size_t slab_allocs() const noexcept { return cells_.slab_allocs(); }
    std::size_t slab_frees() const noexcept { return cells_.slab_frees(); }
    std::size_t recycle_count() const noexcept { return cells_.recycle_count(); }
    float settled_distance(int l, int x, int y) const {
        const Cell& c = flat_.empty() ? cells_.get(l, x, y) : flat_cell(l, x, y);
        return (c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled) ? c.d : kHeurInf;
    }
    uint32_t settled_distance_units(int l, int x, int y) const {
        const Cell& c = flat_.empty() ? cells_.get(l, x, y) : flat_cell(l, x, y);
        return (c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled) ? std::bit_cast<uint32_t>(c.d) : kNoCost;
    }
    bool recycle() noexcept {
        if (flat_.empty() &&
            (cells_.allocated_tiles() >= recycle_tiles_ ||
             cells_.slab_bytes() > std::max(retain_bytes_, high_water_bytes_))) {
            cells_.recycle_warm(retain_bytes_, high_water_bytes_);
            active_ = false;
            exhausted_ = false;
            return true;
        }
        return false;
    }

    template <typename DecodeFn>
    bool any_source_reachable(const std::vector<int>& sources, DecodeFn&& decode_fn) const {
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0_ || x > rx1_ || y < ry0_ || y > ry1_) continue;
            if (units_mode_ ? (lookup_units(l, x, y) != kNoCost) : std::isfinite(lookup(l, x, y))) return true;
        }
        return false;
    }

    template <typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn>
    bool build_units(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
                     uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add,
                     const std::vector<std::array<float, 8>>& dir_step, DecodeFn&& decode_fn,
                     NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok, NodeViaCostFn&& node_via_cost,
                     long long& expansions_out, long long max_expansions = 0, UnitsConfig cfg = {}) {
        clamp_aniso_units(cfg.ch, cfg.cv, cfg.cd);
        if (!flat_.empty()) {
            return build_units_impl<false>(goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias, cap_mult,
                                           cap_add, dir_step, decode_fn, node_pass_cost, track_edge_ok, node_via_cost,
                                           expansions_out, max_expansions, cfg);
        }
        return build_units_impl<true>(goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias, cap_mult,
                                      cap_add, dir_step, decode_fn, node_pass_cost, track_edge_ok, node_via_cost,
                                      expansions_out, max_expansions, cfg);
    }

    template <typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn>
    bool build(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
               uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add,
               const std::vector<std::array<float, 8>>& dir_step, DecodeFn&& decode_fn,
               NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok, NodeViaCostFn&& node_via_cost,
               long long& expansions_out, long long max_expansions = 0) {
        if (!flat_.empty()) {
            return build_impl<false>(goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias, cap_mult, cap_add,
                                     dir_step, decode_fn, node_pass_cost, track_edge_ok, node_via_cost, expansions_out,
                                     max_expansions);
        }
        return build_impl<true>(goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias, cap_mult, cap_add,
                                dir_step, decode_fn, node_pass_cost, track_edge_ok, node_via_cost, expansions_out,
                                max_expansions);
    }

    // Plan item 79 (Step MC7): exact deterministic Q = 8 sharded-ownership parallel backward A*
    // on SingleCcdPool. Because FineBackwardHeuristic is direction-free (bend_cost == 0), every
    // settled cell with d + octile <= stop_f_ is mathematically exact (0 distance error vs serial),
    // early stops preserve strict admissibility by unsettling speculative nodes with f > stop_f_,
    // and fixed Q = 8 shard ownership makes 1t == 2t == 4t == 8t bit-identical.
    template <typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn,
              typename MasterSyncFn>
    bool build_parallel(SingleCcdPool* pool, const std::vector<int>& goals, const std::vector<int>& sources,
                        int rx0, int ry0, int rx1, int ry1, uint32_t no_track_layers, bool allow_vias,
                        float cap_mult, float cap_add, const std::vector<std::array<float, 8>>& dir_step,
                        DecodeFn&& decode_fn, NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok,
                        NodeViaCostFn&& node_via_cost, long long& expansions_out, long long max_expansions,
                        MasterSyncFn&& master_sync) {
        if (!flat_.empty()) {
            return build_parallel_impl<false>(pool, goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias,
                                              cap_mult, cap_add, dir_step, decode_fn, node_pass_cost, track_edge_ok,
                                              node_via_cost, expansions_out, max_expansions, master_sync);
        }
        return build_parallel_impl<true>(pool, goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias,
                                         cap_mult, cap_add, dir_step, decode_fn, node_pass_cost, track_edge_ok,
                                         node_via_cost, expansions_out, max_expansions, master_sync);
    }

    template <typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn>
    bool build_parallel(SingleCcdPool* pool, const std::vector<int>& goals, const std::vector<int>& sources,
                        int rx0, int ry0, int rx1, int ry1, uint32_t no_track_layers, bool allow_vias,
                        float cap_mult, float cap_add, const std::vector<std::array<float, 8>>& dir_step,
                        DecodeFn&& decode_fn, NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok,
                        NodeViaCostFn&& node_via_cost, long long& expansions_out, long long max_expansions = 0) {
        auto noop = []() noexcept {};
        return build_parallel(pool, goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias, cap_mult,
                              cap_add, dir_step, decode_fn, node_pass_cost, track_edge_ok, node_via_cost,
                              expansions_out, max_expansions, noop);
    }

    template <bool Paged>
    inline float lookup_t([[maybe_unused]] int n, [[maybe_unused]] int l, int x, int y) const {
        const Cell& c = [&]() -> const Cell& {
            if constexpr (Paged) return cells_.get(l, x, y);
            else return flat_cell(l, x, y);
        }();
        if ((c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled)) {
            const float v = c.d * kHeurRoundSlack - kHeurAbsSlack;
            return v > 0.0f ? v : 0.0f;
        }
        if (exhausted_) return kHeurInf;
        const float lb = stop_f_ - box_octile(x, y, sx0_, sy0_, sx1_, sy1_);
        const float v = lb * kHeurRoundSlack - kHeurAbsSlack;
        return v > 0.0f ? v : 0.0f;
    }

    inline float lookup(int l, int x, int y) const {
        const Cell& c = flat_.empty() ? cells_.get(l, x, y) : flat_cell(l, x, y);
        if ((c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled)) {
            const float v = c.d * kHeurRoundSlack - kHeurAbsSlack;
            return v > 0.0f ? v : 0.0f;
        }
        if (exhausted_) return kHeurInf;
        const float lb = stop_f_ - box_octile(x, y, sx0_, sy0_, sx1_, sy1_);
        const float v = lb * kHeurRoundSlack - kHeurAbsSlack;
        return v > 0.0f ? v : 0.0f;
    }

    template <bool Paged>
    inline uint32_t lookup_units_t([[maybe_unused]] int n, [[maybe_unused]] int l, int x, int y) const {
        const Cell& c = [&]() -> const Cell& {
            if constexpr (Paged) return cells_.get(l, x, y);
            else return flat_cell(l, x, y);
        }();
        if ((c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled)) return std::bit_cast<uint32_t>(c.d);
        if (exhausted_) return kNoCost;
        return unsettled_bound_units(stop_f_u_, aniso_box_octile_units(x, y, sx0_, sy0_, sx1_, sy1_, ch_b_, cv_b_, cd_b_));
    }

    inline uint32_t lookup_units(int l, int x, int y) const {
        const Cell& c = flat_.empty() ? cells_.get(l, x, y) : flat_cell(l, x, y);
        if ((c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled)) return std::bit_cast<uint32_t>(c.d);
        if (exhausted_) return kNoCost;
        return unsettled_bound_units(stop_f_u_, aniso_box_octile_units(x, y, sx0_, sy0_, sx1_, sy1_, ch_b_, cv_b_, cd_b_));
    }

private:
    static constexpr uint32_t kBitSrc = 1u;
    static constexpr uint32_t kBitSeen = 2u;
    static constexpr uint32_t kBitSettled = 4u;
    static constexpr uint32_t kGenMask = ~7u;

    struct Cell {
        float d = 0.0f;
        uint32_t tag = 0;
    };

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // intentional cache-line padding for false-sharing isolation
#endif
    // Node IDs keep the board stride. Only the storage rounds each row up to
    // a whole number of eight-cell strips, the unit of shard ownership.
    struct alignas(64) Line {
        Cell cells[8];
    };
    static_assert(sizeof(Line) == 64);
    std::vector<Line> flat_;
    std::size_t lines_per_row_ = 0;

    std::size_t line_index(int l, int x, int y) const {
        return (static_cast<std::size_t>(l) * ny_ + y) * lines_per_row_ + (x >> 3);
    }
    Cell& flat_cell(int l, int x, int y) { return flat_[line_index(l, x, y)].cells[x & 7]; }
    const Cell& flat_cell(int l, int x, int y) const { return flat_[line_index(l, x, y)].cells[x & 7]; }

    struct ParState {
        static constexpr int kShards = ShardedSearchState::kShards;
        static constexpr int kPopPerShard = 64;
        static constexpr float kDeltaF = 2.0f;

        struct Cand {
            int32_t u;
            float nd;
            float fu;
        };
        struct PopRec {
            int32_t v;
            float fu;
        };
        struct ColdCell {
            int l, x, y;
        };

        struct alignas(64) Shard {
            ShardedRadixHeap heap;
            std::array<std::vector<Cand>, kShards> inbox;
            std::array<PopRec, kPopPerShard> popped{};
            int n_popped = 0;
            int quota = kPopPerShard;
            std::vector<PopRec> pending_exact;
            std::vector<ColdCell> cold_cells;
            uint64_t min_key = UINT64_MAX;
            float best_src_f = kHeurInf;
            long long exp_added = 0;
            bool met_edge = false;
        };

        std::array<Shard, kShards> shards;

        void reset() {
            for (auto& s : shards) {
                s.heap.clear();
                for (auto& v : s.inbox) v.clear();
                s.n_popped = 0;
                s.pending_exact.clear();
                s.cold_cells.clear();
                s.min_key = UINT64_MAX;
                s.best_src_f = kHeurInf;
                s.exp_added = 0;
                s.met_edge = false;
            }
        }
    };
#ifdef _MSC_VER
#pragma warning(pop)
#endif

    template <bool Paged, typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn,
              typename MasterSyncFn>
    bool build_parallel_impl(SingleCcdPool* pool, const std::vector<int>& goals, const std::vector<int>& sources,
                             int rx0, int ry0, int rx1, int ry1, uint32_t no_track_layers, bool allow_vias,
                             float cap_mult, float cap_add, const std::vector<std::array<float, 8>>& dir_step,
                             DecodeFn&& decode_fn, NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok,
                             NodeViaCostFn&& node_via_cost, long long& expansions_out, long long max_expansions,
                             MasterSyncFn&& master_sync) {
        constexpr int kShards = ParState::kShards;
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        units_mode_ = false;
        stop_f_ = 0.0f;
        stop_f_u_ = 0;
        rx0_ = rx0;
        ry0_ = ry0;
        rx1_ = rx1;
        ry1_ = ry1;
        next_gen();

        if (!par_state_) par_state_ = std::make_unique<ParState>();
        ParState& ps = *par_state_;
        ps.reset();

        const uint32_t g = gen_;
        const int layer_stride = static_cast<int>(layer_cells_);
        const int step_n[8] = {1, nx_ + 1, nx_, nx_ - 1, -1, -nx_ - 1, -nx_, -nx_ + 1};
        static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
        static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};


        int marked_sources = 0;
        sx0_ = nx_;
        sy0_ = ny_;
        sx1_ = -1;
        sy1_ = -1;
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            ++marked_sources;
            sx0_ = std::min(sx0_, x);
            sy0_ = std::min(sy0_, y);
            sx1_ = std::max(sx1_, x);
            sy1_ = std::max(sy1_, y);
            if constexpr (Paged) cells_.mut(l, x, y).tag = g | kBitSrc;
            else flat_cell(l, x, y).tag = g | kBitSrc;
        }
        if (marked_sources == 0) return false;

        int seeded_goals = 0;
        for (int gn : goals) {
            int l, x, y;
            decode_fn(gn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            Cell& c = [&]() -> Cell& {
                if constexpr (Paged) return cells_.mut(l, x, y);
                else return flat_cell(l, x, y);
            }();
            const bool cur = (c.tag & kGenMask) == g;
            if (cur && (c.tag & kBitSeen)) continue;
            c.d = 0.0f;
            c.tag = g | (cur ? (c.tag & kBitSrc) : 0u) | kBitSeen;
            const int sh = ShardedSearchState::shard_of_2d(x, y);
            ps.shards[static_cast<std::size_t>(sh)].heap.push(
                heap_key(box_octile(x, y, sx0_, sy0_, sx1_, sy1_), gn));
            ++seeded_goals;
        }
        if (seeded_goals == 0) return false;

        uint64_t global_min_key = UINT64_MAX;
        for (int s = 0; s < kShards; ++s) {
            auto& sh = ps.shards[static_cast<std::size_t>(s)];
            sh.min_key = sh.heap.peek_min();
            if (sh.min_key < global_min_key) global_min_key = sh.min_key;
        }

        float best_src_f = kHeurInf;
        bool has_cap = false;
        float cap_f = kHeurInf;
        const bool do_vias = allow_vias && nl_ > 1;
        const bool use_cap = cap_mult > 0.0f;
        long long my_exp = 0;

        Cell* const* const cdir = Paged ? cells_.dir_data() : nullptr;
        const std::size_t ctx = Paged ? static_cast<std::size_t>(cells_.tx()) : 0;
        const std::size_t ctpl = Paged ? cells_.tiles_per_layer() : 0;

        struct EpochArg {
            FineBackwardHeuristic* self;
            ParState* ps;
            const std::vector<std::array<float, 8>>* dir_step;
            std::remove_reference_t<DecodeFn>* decode_fn;
            std::remove_reference_t<NodePassCostFn>* node_pass_cost;
            std::remove_reference_t<TrackEdgeOkFn>* track_edge_ok;
            std::remove_reference_t<NodeViaCostFn>* node_via_cost;
            Cell* const* cdir;
            std::size_t ctx, ctpl;
            uint32_t g;
            uint32_t no_track_layers;
            int layer_stride;
            int step_n[8];
            bool do_vias;
            float global_min_f;
            float cutoff_f;
        };

        EpochArg earg{};
        earg.self = this;
        earg.ps = &ps;
        earg.dir_step = &dir_step;
        earg.decode_fn = &decode_fn;
        earg.node_pass_cost = &node_pass_cost;
        earg.track_edge_ok = &track_edge_ok;
        earg.node_via_cost = &node_via_cost;
        earg.cdir = cdir;
        earg.ctx = ctx;
        earg.ctpl = ctpl;
        earg.g = g;
        earg.no_track_layers = no_track_layers;
        earg.layer_stride = layer_stride;
        for (int i = 0; i < 8; ++i) earg.step_n[i] = step_n[i];
        earg.do_vias = do_vias;

        auto phase12_fn = [](void* raw, int tid, int nt) {
            auto& ea = *static_cast<EpochArg*>(raw);
            const FineBackwardHeuristic& self = *ea.self;
            const float cut_f = ea.cutoff_f;
            const uint32_t gen = ea.g;
            const int rx0_l = self.rx0_, ry0_l = self.ry0_, rx1_l = self.rx1_, ry1_l = self.ry1_;
            const int sx0_l = self.sx0_, sy0_l = self.sy0_, sx1_l = self.sx1_, sy1_l = self.sy1_;
            const int nx_l = self.nx_, ny_l = self.ny_, nl_l = self.nl_;

            for (int s = tid; s < kShards; s += nt) {
                auto& sh = ea.ps->shards[static_cast<std::size_t>(s)];
                for (int d = 0; d < kShards; ++d) sh.inbox[static_cast<std::size_t>(d)].clear();
                sh.n_popped = 0;
                sh.cold_cells.clear();
                sh.exp_added = 0;
                sh.met_edge = false;
                sh.best_src_f = kHeurInf;

                while (sh.n_popped < sh.quota) {
                    const uint64_t pk = sh.heap.peek_min();
                    if (pk == UINT64_MAX) break;
                    if (heap_f(pk) > cut_f) break;
                    const uint64_t top = sh.heap.pop();
                    const int v = heap_node(top);
                    const float fu = heap_f(top);

                    int l, x, y;
                    (*ea.decode_fn)(v, l, x, y);
                    int lx = 0, ly = 0;
                    std::size_t tid2d = 0, ltile = 0, off = 0;
                    const Cell* tptr = nullptr;
                    const Cell* cv_ptr = nullptr;
                    if constexpr (Paged) {
                        lx = x & kTileMask;
                        ly = y & kTileMask;
                        tid2d = static_cast<std::size_t>(y >> kTileShift) * ea.ctx +
                                static_cast<std::size_t>(x >> kTileShift);
                        ltile = static_cast<std::size_t>(l) * ea.ctpl;
                        off = (static_cast<std::size_t>(ly) << kTileShift) | static_cast<std::size_t>(lx);
                        tptr = ea.cdir[ltile + tid2d];
                        cv_ptr = tptr + off;
                    } else {
                        cv_ptr = &self.flat_cell(l, x, y);
                    }
                    if ((cv_ptr->tag & (kGenMask | kBitSettled)) == (gen | kBitSettled)) continue;
                    bool dup = false;
                    for (int i = 0; i < sh.n_popped; ++i) {
                        if (sh.popped[static_cast<std::size_t>(i)].v == v) {
                            dup = true;
                            break;
                        }
                    }
                    if (dup) continue;

                    sh.popped[static_cast<std::size_t>(sh.n_popped++)] = {v, fu};
                    ++sh.exp_added;
                    const float du = cv_ptr->d;
                    if ((cv_ptr->tag & kBitSrc) && fu < sh.best_src_f) sh.best_src_f = fu;
                    if ((rx0_l > 0 && x == rx0_l) || (rx1_l < nx_l - 1 && x == rx1_l) ||
                        (ry0_l > 0 && y == ry0_l) || (ry1_l < ny_l - 1 && y == ry1_l)) {
                        sh.met_edge = true;
                    }

                    const float wv = (*ea.node_pass_cost)(s, v, l, x, y);
                    if (std::isfinite(wv) && (l >= 32 || !(ea.no_track_layers & (1u << l)))) {
                        const auto& drow = (*ea.dir_step)[static_cast<std::size_t>(l)];
                        const bool tile_interior =
                            Paged && tptr != nullptr && lx > 0 && lx < kTileMask && ly > 0 && ly < kTileMask;
                        for (int d = 0; d < 8; ++d) {
                            const int ux = x + kDx[d], uy = y + kDy[d];
                            if (ux < rx0_l || ux > rx1_l || uy < ry0_l || uy > ry1_l) continue;
                            const int u = v + ea.step_n[d];
                            const Cell* cu_ptr = nullptr;
                            if constexpr (Paged) {
                                if (tile_interior) {
                                    cu_ptr = tptr + static_cast<std::ptrdiff_t>(off) + kTileStep[d];
                                } else {
                                    const std::size_t utid = ltile +
                                                             static_cast<std::size_t>(uy >> kTileShift) * ea.ctx +
                                                             static_cast<std::size_t>(ux >> kTileShift);
                                    const Cell* ut = ea.cdir[utid];
                                    if (ut) cu_ptr = ut + PagedGrid3D<Cell>::tile_off(ux, uy);
                                }
                            } else {
                                cu_ptr = &self.flat_cell(l, ux, uy);
                            }
                            const bool cur = cu_ptr != nullptr && (cu_ptr->tag & kGenMask) == gen;
                            const float nd = du + drow[static_cast<std::size_t>(d)] * wv;
                            if (cur && (cu_ptr->tag & kBitSeen) && nd >= cu_ptr->d) continue;
                            const bool u_src = cur && ((cu_ptr->tag & kBitSrc) != 0);
                            if (!u_src && !std::isfinite((*ea.node_pass_cost)(s, u, l, ux, uy))) continue;
                            if (!(*ea.track_edge_ok)(s, v, d, u, l, x, y, ux, uy)) continue;
                            if constexpr (Paged) {
                                if (cu_ptr == nullptr) sh.cold_cells.push_back({l, ux, uy});
                            }
                            const float fn = nd + box_octile(ux, uy, sx0_l, sy0_l, sx1_l, sy1_l);
                            const int dst = ShardedSearchState::shard_of_2d(ux, uy);
                            sh.inbox[static_cast<std::size_t>(dst)].push_back({u, nd, fn});
                        }
                    }

                    if (ea.do_vias) {
                        const float vw = (*ea.node_via_cost)(s, v, l, x, y);
                        if (std::isfinite(vw)) {
                            const float nd = du + vw;
                            const float hs_xy = box_octile(x, y, sx0_l, sy0_l, sx1_l, sy1_l);
                            for (int lu = 0; lu < nl_l; ++lu) {
                                if (lu == l) continue;
                                const int u = v + (lu - l) * ea.layer_stride;
                                const Cell* cu_ptr = nullptr;
                                if constexpr (Paged) {
                                    const std::size_t utid = static_cast<std::size_t>(lu) * ea.ctpl + tid2d;
                                    const Cell* ut = ea.cdir[utid];
                                    if (ut) cu_ptr = ut + off;
                                } else {
                                    cu_ptr = &self.flat_cell(lu, x, y);
                                }
                                const bool cur = cu_ptr != nullptr && (cu_ptr->tag & kGenMask) == gen;
                                if (cur && (cu_ptr->tag & kBitSeen) && nd >= cu_ptr->d) continue;
                                const bool u_src = cur && ((cu_ptr->tag & kBitSrc) != 0);
                                if (!u_src && !std::isfinite((*ea.node_pass_cost)(s, u, lu, x, y))) continue;
                                if constexpr (Paged) {
                                    if (cu_ptr == nullptr) sh.cold_cells.push_back({lu, x, y});
                                }
                                sh.inbox[static_cast<std::size_t>(s)].push_back({u, nd, nd + hs_xy});
                            }
                        }
                    }
                }
            }
        };

        auto phase3_fn = [](void* raw, int tid, int nt) {
            auto& ea = *static_cast<EpochArg*>(raw);
            FineBackwardHeuristic& self = *ea.self;
            const uint32_t gen = ea.g;
            const float gmin_f = ea.global_min_f;

            for (int d = tid; d < kShards; d += nt) {
                auto& dst = ea.ps->shards[static_cast<std::size_t>(d)];
                for (int i = 0; i < dst.n_popped; ++i) {
                    const auto& pr = dst.popped[static_cast<std::size_t>(i)];
                    Cell& cv = [&]() -> Cell& {
                        if constexpr (Paged) return *self.cells_.try_get_mut_idx(static_cast<std::size_t>(pr.v));
                        int l, x, y;
                        (*ea.decode_fn)(pr.v, l, x, y);
                        return self.flat_cell(l, x, y);
                    }();
                    cv.tag |= kBitSettled;
                    if (pr.fu > gmin_f) dst.pending_exact.push_back(pr);
                }
                dst.n_popped = 0;
                if (dst.pending_exact.size() > 2048) {
                    const float prune_lim = gmin_f - 1e-2f;
                    dst.pending_exact.erase(
                        std::remove_if(dst.pending_exact.begin(), dst.pending_exact.end(),
                                       [prune_lim](const ParState::PopRec& r) { return r.fu <= prune_lim; }),
                        dst.pending_exact.end());
                }

                for (int s = 0; s < kShards; ++s) {
                    for (const auto& cand : ea.ps->shards[static_cast<std::size_t>(s)].inbox[static_cast<std::size_t>(d)]) {
                        Cell& cu = [&]() -> Cell& {
                            if constexpr (Paged) return *self.cells_.try_get_mut_idx(static_cast<std::size_t>(cand.u));
                            int l, x, y;
                            (*ea.decode_fn)(cand.u, l, x, y);
                            return self.flat_cell(l, x, y);
                        }();
                        const bool cur = (cu.tag & kGenMask) == gen;
                        if (cur && (cu.tag & kBitSeen) && cand.nd >= cu.d) continue;
                        cu.d = cand.nd;
                        cu.tag = gen | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                        dst.heap.push(heap_key(cand.fu, cand.u));
                    }
                }
                dst.min_key = dst.heap.peek_min();
            }
        };

        auto par_dispatch = [pool](void (*fn)(void*, int, int), void* arg) {
            if (pool && pool->is_active()) pool->dispatch(fn, arg);
            else fn(arg, 0, 1);
        };

        while (global_min_key != UINT64_MAX) {
            const float global_min_f = heap_f(global_min_key);
            if ((has_cap && global_min_f >= best_src_f && global_min_f >= cap_f) ||
                (max_expansions > 0 && my_exp >= max_expansions)) {
                stop_f_ = global_min_f;
                for (int s = 0; s < kShards; ++s) {
                    for (const auto& pr : ps.shards[static_cast<std::size_t>(s)].pending_exact) {
                        if (pr.fu <= stop_f_) continue;
                        int l, x, y;
                        decode_fn(pr.v, l, x, y);
                        Cell* cp = Paged ? cells_.try_get_mut(l, x, y) : &flat_cell(l, x, y);
                        if (!cp || (cp->tag & (kGenMask | kBitSettled)) != (g | kBitSettled)) continue;
                        if (cp->d + box_octile(x, y, sx0_, sy0_, sx1_, sy1_) > stop_f_) {
                            cp->tag &= ~kBitSettled;
                        }
                    }
                }
                exhausted_ = false;
                active_ = true;
                return true;
            }

            earg.global_min_f = global_min_f;
            earg.cutoff_f = global_min_f + ParState::kDeltaF;
            // Divide the remaining budget among eligible heaps in shard order.
            // Reclaim unused slots next epoch. At least one eligible heap can pop.
            int eligible = 0;
            for (const auto& sh : ps.shards)
                if (sh.min_key != UINT64_MAX && heap_f(sh.min_key) <= earg.cutoff_f) ++eligible;
            long long remaining = max_expansions > 0 ? max_expansions - my_exp : kShards * ParState::kPopPerShard;
            for (auto& sh : ps.shards) {
                sh.quota = 0;
                if (sh.min_key == UINT64_MAX || heap_f(sh.min_key) > earg.cutoff_f) continue;
                sh.quota = static_cast<int>(std::min<long long>(ParState::kPopPerShard,
                                                                remaining / eligible + (remaining % eligible != 0)));
                remaining -= sh.quota;
                --eligible;
            }
            par_dispatch(phase12_fn, &earg);

            for (int s = 0; s < kShards; ++s) {
                auto& sh = ps.shards[static_cast<std::size_t>(s)];
                my_exp += sh.exp_added;
                expansions_out += sh.exp_added;
                if (sh.met_edge) met_window_edge_ = true;
                if (sh.best_src_f < best_src_f) {
                    best_src_f = sh.best_src_f;
                    if (use_cap) {
                        cap_f = std::max(best_src_f * cap_mult + cap_add, best_src_f + cap_add);
                        has_cap = true;
                    }
                }
                if constexpr (Paged) {
                    for (const auto& cc : sh.cold_cells) (void)cells_.mut(cc.l, cc.x, cc.y);
                }
            }
            master_sync();

            par_dispatch(phase3_fn, &earg);

            global_min_key = UINT64_MAX;
            for (int s = 0; s < kShards; ++s) {
                const uint64_t mk = ps.shards[static_cast<std::size_t>(s)].min_key;
                if (mk < global_min_key) global_min_key = mk;
            }
        }

        exhausted_ = true;
        stop_f_ = kHeurInf;
        if (!std::isfinite(best_src_f)) return false;
        active_ = true;
        return true;
    }

    template <bool Paged, typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn>
    bool build_impl(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
                    uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add,
                    const std::vector<std::array<float, 8>>& dir_step, DecodeFn&& decode_fn,
                    NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok, NodeViaCostFn&& node_via_cost,
                    long long& expansions_out, long long max_expansions) {
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        units_mode_ = false;
        stop_f_ = 0.0f;
        stop_f_u_ = 0;
        rx0_ = rx0;
        ry0_ = ry0;
        rx1_ = rx1;
        ry1_ = ry1;
        next_gen();

        const uint32_t g = gen_;
        const int layer_stride = static_cast<int>(layer_cells_);
        const int step_n[8] = {1, nx_ + 1, nx_, nx_ - 1, -1, -nx_ - 1, -nx_, -nx_ + 1};
        static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
        static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
        heap_.clear();

        int marked_sources = 0;
        sx0_ = nx_;
        sy0_ = ny_;
        sx1_ = -1;
        sy1_ = -1;
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            ++marked_sources;
            sx0_ = std::min(sx0_, x);
            sy0_ = std::min(sy0_, y);
            sx1_ = std::max(sx1_, x);
            sy1_ = std::max(sy1_, y);
            if constexpr (Paged) cells_.mut(l, x, y).tag = g | kBitSrc;
            else flat_cell(l, x, y).tag = g | kBitSrc;
        }
        if (marked_sources == 0) return false;

        int seeded_goals = 0;
        for (int gn : goals) {
            int l, x, y;
            decode_fn(gn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            Cell& c = [&]() -> Cell& {
                if constexpr (Paged) return cells_.mut(l, x, y);
                else return flat_cell(l, x, y);
            }();
            const bool cur = (c.tag & kGenMask) == g;
            if (cur && (c.tag & kBitSeen)) continue;
            c.d = 0.0f;
            c.tag = g | (cur ? (c.tag & kBitSrc) : 0u) | kBitSeen;
            heap_.push(heap_key(box_octile(x, y, sx0_, sy0_, sx1_, sy1_), gn));
            ++seeded_goals;
        }
        if (seeded_goals == 0) return false;

        bool source_reached = false;
        bool has_cap = false;
        float cap_f = kHeurInf;
        const bool do_vias = allow_vias && nl_ > 1;
        const bool use_cap = cap_mult > 0.0f;
        long long my_exp = 0;

        Cell* const* const cdir = Paged ? cells_.dir_data() : nullptr;
        const std::size_t ctx = Paged ? static_cast<std::size_t>(cells_.tx()) : 0;
        const std::size_t ctpl = Paged ? cells_.tiles_per_layer() : 0;

        while (!heap_.empty()) {
            const uint64_t top = heap_.pop();
            const int v = heap_node(top);
            const float fu = heap_f(top);
            int l, x, y;
            decode_fn(v, l, x, y);
            int lx = 0, ly = 0;
            std::size_t tid2d = 0, ltile = 0, off = 0;
            Cell* tptr = nullptr;
            Cell* cv_ptr = nullptr;
            if constexpr (Paged) {
                lx = x & kTileMask;
                ly = y & kTileMask;
                tid2d = static_cast<std::size_t>(y >> kTileShift) * ctx + static_cast<std::size_t>(x >> kTileShift);
                ltile = static_cast<std::size_t>(l) * ctpl;
                off = (static_cast<std::size_t>(ly) << kTileShift) | static_cast<std::size_t>(lx);
                tptr = cdir[ltile + tid2d];
                cv_ptr = tptr ? (tptr + off) : &cells_.mut_at_tid(ltile + tid2d, off);
            } else {
                cv_ptr = &flat_cell(l, x, y);
            }
            Cell& cv = *cv_ptr;
            if ((cv.tag & (kGenMask | kBitSettled)) == (g | kBitSettled)) continue;
            if ((has_cap && fu >= cap_f) || (max_expansions > 0 && my_exp >= max_expansions)) {
                stop_f_ = fu;
                exhausted_ = false;
                active_ = true;
                return true;
            }
            cv.tag |= kBitSettled;
            const float du = cv.d;
            ++expansions_out;
            ++my_exp;
            if (!source_reached && (cv.tag & kBitSrc)) {
                source_reached = true;
                if (use_cap) {
                    cap_f = std::max(fu * cap_mult + cap_add, fu + cap_add);
                    has_cap = true;
                }
            }
            if ((rx0_ > 0 && x == rx0_) || (rx1_ < nx_ - 1 && x == rx1_) ||
                (ry0_ > 0 && y == ry0_) || (ry1_ < ny_ - 1 && y == ry1_)) {
                met_window_edge_ = true;
            }

            const float wv = node_pass_cost(v, l, x, y);
            if (std::isfinite(wv) && (l >= 32 || !(no_track_layers & (1u << l)))) {
                const auto& drow = dir_step[static_cast<std::size_t>(l)];
                const bool tile_interior = Paged && tptr != nullptr && lx > 0 && lx < kTileMask && ly > 0 && ly < kTileMask;
                for (int d = 0; d < 8; ++d) {
                    const int ux = x + kDx[d], uy = y + kDy[d];
                    if (ux < rx0_ || ux > rx1_ || uy < ry0_ || uy > ry1_) continue;
                    const int u = v + step_n[d];
                    if constexpr (Paged) {
                        Cell* cu_ptr = nullptr;
                        std::size_t utid = 0;
                        std::size_t uoff = 0;
                        if (tile_interior) {
                            cu_ptr = tptr + static_cast<std::ptrdiff_t>(off) + kTileStep[d];
                        } else {
                            utid = ltile + static_cast<std::size_t>(uy >> kTileShift) * ctx + static_cast<std::size_t>(ux >> kTileShift);
                            uoff = PagedGrid3D<Cell>::tile_off(ux, uy);
                            Cell* ut = cdir[utid];
                            if (ut) cu_ptr = ut + uoff;
                        }
                        const bool cur = cu_ptr != nullptr && (cu_ptr->tag & kGenMask) == g;
                        const float nd = du + drow[static_cast<std::size_t>(d)] * wv;
                        if (cur && (cu_ptr->tag & kBitSeen) && nd >= cu_ptr->d) continue;
                        const bool u_src = cur && ((cu_ptr->tag & kBitSrc) != 0);
                        if (!u_src && !std::isfinite(node_pass_cost(u, l, ux, uy))) continue;
                        if (!track_edge_ok(v, d, u, l, x, y, ux, uy)) continue;
                        Cell& cu = cu_ptr ? *cu_ptr : cells_.mut_at_tid(utid, uoff);
                        cu.d = nd;
                        cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                        heap_.push(heap_key(nd + box_octile(ux, uy, sx0_, sy0_, sx1_, sy1_), u));
                    } else {
                        Cell& cu = flat_cell(l, ux, uy);
                        const bool cur = (cu.tag & kGenMask) == g;
                        const float nd = du + drow[static_cast<std::size_t>(d)] * wv;
                        if (cur && (cu.tag & kBitSeen) && nd >= cu.d) continue;
                        const bool u_src = cur && ((cu.tag & kBitSrc) != 0);
                        if (!u_src && !std::isfinite(node_pass_cost(u, l, ux, uy))) continue;
                        if (!track_edge_ok(v, d, u, l, x, y, ux, uy)) continue;
                        cu.d = nd;
                        cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                        heap_.push(heap_key(nd + box_octile(ux, uy, sx0_, sy0_, sx1_, sy1_), u));
                    }
                }
            }
            if (do_vias) {
                const float vw = node_via_cost(v, l, x, y);
                if (std::isfinite(vw)) {
                    const float nd = du + vw;
                    const float hs_xy = box_octile(x, y, sx0_, sy0_, sx1_, sy1_);
                    for (int lu = 0; lu < nl_; ++lu) {
                        if (lu == l) continue;
                        const int u = v + (lu - l) * layer_stride;
                        if constexpr (Paged) {
                            const std::size_t utid = static_cast<std::size_t>(lu) * ctpl + tid2d;
                            Cell* ut = cdir[utid];
                            Cell* cu_ptr = ut ? (ut + off) : nullptr;
                            const bool cur = cu_ptr != nullptr && (cu_ptr->tag & kGenMask) == g;
                            if (cur && (cu_ptr->tag & kBitSeen) && nd >= cu_ptr->d) continue;
                            const bool u_src = cur && ((cu_ptr->tag & kBitSrc) != 0);
                            if (!u_src && !std::isfinite(node_pass_cost(u, lu, x, y))) continue;
                            Cell& cu = cu_ptr ? *cu_ptr : cells_.mut_at_tid(utid, off);
                            cu.d = nd;
                            cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                            heap_.push(heap_key(nd + hs_xy, u));
                        } else {
                            Cell& cu = flat_cell(lu, x, y);
                            const bool cur = (cu.tag & kGenMask) == g;
                            if (cur && (cu.tag & kBitSeen) && nd >= cu.d) continue;
                            const bool u_src = cur && ((cu.tag & kBitSrc) != 0);
                            if (!u_src && !std::isfinite(node_pass_cost(u, lu, x, y))) continue;
                            cu.d = nd;
                            cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                            heap_.push(heap_key(nd + hs_xy, u));
                        }
                    }
                }
            }
        }
        exhausted_ = true;
        stop_f_ = kHeurInf;
        if (!source_reached) return false;
        active_ = true;
        return true;
    }

    // Plan item 372: exact integer-unit backward A* for the search contract.
    // Every edge weight uses cost_units() and add_cost() with kNoCost as infinity, so distances
    // never round, never clamp at 4,096 cells, and stay consistent up to the 32-bit limit.
    template <bool Paged, typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn>
    bool build_units_impl(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1,
                          int ry1, uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add,
                          const std::vector<std::array<float, 8>>& dir_step, DecodeFn&& decode_fn,
                          NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok,
                          NodeViaCostFn&& node_via_cost, long long& expansions_out, long long max_expansions,
                          const UnitsConfig& cfg) {
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        units_mode_ = true;
        stopped_on_max_f_ = false;
        stop_f_ = 0.0f;
        stop_f_u_ = 0;
        ch_b_ = cfg.ch;
        cv_b_ = cfg.cv;
        cd_b_ = cfg.cd;
        rx0_ = rx0;
        ry0_ = ry0;
        rx1_ = rx1;
        ry1_ = ry1;
        next_gen();

        const uint32_t g = gen_;
        const int layer_stride = static_cast<int>(layer_cells_);
        const int step_n[8] = {1, nx_ + 1, nx_, nx_ - 1, -1, -nx_ - 1, -nx_, -nx_ + 1};
        static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
        static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
        heap_.clear();

        int marked_sources = 0;
        sx0_ = nx_;
        sy0_ = ny_;
        sx1_ = -1;
        sy1_ = -1;
        for (int sn : sources) {
            int l, x, y;
            decode_fn(sn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            ++marked_sources;
            sx0_ = std::min(sx0_, x);
            sy0_ = std::min(sy0_, y);
            sx1_ = std::max(sx1_, x);
            sy1_ = std::max(sy1_, y);
            if constexpr (Paged) cells_.mut(l, x, y).tag = g | kBitSrc;
            else flat_cell(l, x, y).tag = g | kBitSrc;
        }
        if (marked_sources == 0) return false;

        int seeded_goals = 0;
        for (int gn : goals) {
            int l, x, y;
            decode_fn(gn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            Cell& c = [&]() -> Cell& {
                if constexpr (Paged) return cells_.mut(l, x, y);
                else return flat_cell(l, x, y);
            }();
            const bool cur = (c.tag & kGenMask) == g;
            if (cur && (c.tag & kBitSeen)) continue;
            c.d = std::bit_cast<float>(uint32_t{0});
            c.tag = g | (cur ? (c.tag & kBitSrc) : 0u) | kBitSeen;
            const uint32_t hb = aniso_box_octile_units(x, y, sx0_, sy0_, sx1_, sy1_, ch_b_, cv_b_, cd_b_);
            heap_.push((static_cast<uint64_t>(hb) << 32) | static_cast<uint32_t>(gn));
            ++seeded_goals;
        }
        if (seeded_goals == 0) return false;

        bool source_reached = false;
        bool has_cap = false;
        uint32_t cap_u = kNoCost;
        const bool do_vias = allow_vias && nl_ > 1;
        const bool use_cap = cap_mult > 0.0f;
        const uint32_t cap_add_u = cap_add > 0.0f ? cost_units(cap_add) : 0u;
        long long my_exp = 0;

        Cell* const* const cdir = Paged ? cells_.dir_data() : nullptr;
        const std::size_t ctx = Paged ? static_cast<std::size_t>(cells_.tx()) : 0;
        const std::size_t ctpl = Paged ? cells_.tiles_per_layer() : 0;

        while (!heap_.empty()) {
            const uint64_t top = heap_.pop();
            const uint32_t fu = static_cast<uint32_t>(top >> 32);
            const int v = static_cast<int>(static_cast<uint32_t>(top));
            int l, x, y;
            decode_fn(v, l, x, y);
            int lx = 0, ly = 0;
            std::size_t tid2d = 0, ltile = 0, off = 0;
            Cell* tptr = nullptr;
            Cell* cv_ptr = nullptr;
            if constexpr (Paged) {
                lx = x & kTileMask;
                ly = y & kTileMask;
                tid2d = static_cast<std::size_t>(y >> kTileShift) * ctx + static_cast<std::size_t>(x >> kTileShift);
                ltile = static_cast<std::size_t>(l) * ctpl;
                off = (static_cast<std::size_t>(ly) << kTileShift) | static_cast<std::size_t>(lx);
                tptr = cdir[ltile + tid2d];
                cv_ptr = tptr ? (tptr + off) : &cells_.mut_at_tid(ltile + tid2d, off);
            } else {
                cv_ptr = &flat_cell(l, x, y);
            }
            Cell& cv = *cv_ptr;
            if ((cv.tag & (kGenMask | kBitSettled)) == (g | kBitSettled)) continue;
            // Never settle a node whose f saturated at kNoCost: stopping here keeps every settled
            // node strictly below kNoCost (no saturation error in d + h <= stop_f_u_).
            const bool hit_cap = has_cap && fu >= cap_u;
            const bool hit_exp = max_expansions > 0 && my_exp >= max_expansions;
            const bool hit_max_f = cfg.max_f_u < kNoCost && fu > cfg.max_f_u;
            if (fu == kNoCost || hit_cap || hit_exp || hit_max_f) {
                stopped_on_max_f_ = hit_max_f && !hit_cap && !hit_exp && fu != kNoCost;
                stop_f_u_ = fu;
                exhausted_ = false;
                active_ = true;
                return true;
            }
            cv.tag |= kBitSettled;
            const uint32_t du = std::bit_cast<uint32_t>(cv.d);
            ++expansions_out;
            ++my_exp;
            if (!source_reached && (cv.tag & kBitSrc)) {
                source_reached = true;
                if (use_cap) {
                    uint32_t mult_u = fu;
                    if (cap_mult > 1.0f) {
                        const double scaled = static_cast<double>(fu) * static_cast<double>(cap_mult);
                        mult_u = scaled >= static_cast<double>(kNoCost) ? kNoCost : static_cast<uint32_t>(scaled);
                    }
                    cap_u = add_cost(std::max(mult_u, fu), cap_add_u);
                    has_cap = true;
                }
            }
            if ((rx0_ > 0 && x == rx0_) || (rx1_ < nx_ - 1 && x == rx1_) ||
                (ry0_ > 0 && y == ry0_) || (ry1_ < ny_ - 1 && y == ry1_)) {
                met_window_edge_ = true;
            }

            const float wv = node_pass_cost(v, l, x, y);
            if (std::isfinite(wv) && (l >= 32 || !(no_track_layers & (1u << l)))) {
                const auto& drow = dir_step[static_cast<std::size_t>(l)];
                const bool tile_interior = Paged && tptr != nullptr && lx > 0 && lx < kTileMask && ly > 0 && ly < kTileMask;
                for (int d = 0; d < 8; ++d) {
                    const int ux = x + kDx[d], uy = y + kDy[d];
                    if (ux < rx0_ || ux > rx1_ || uy < ry0_ || uy > ry1_) continue;
                    const uint32_t step_u = cost_units(drow[static_cast<std::size_t>(d)] * wv);
                    const uint32_t nd = add_cost(du, step_u);
                    if (nd == kNoCost) continue;
                    const int u = v + step_n[d];
                    if constexpr (Paged) {
                        Cell* cu_ptr = nullptr;
                        std::size_t utid = 0;
                        std::size_t uoff = 0;
                        if (tile_interior) {
                            cu_ptr = tptr + static_cast<std::ptrdiff_t>(off) + kTileStep[d];
                        } else {
                            utid = ltile + static_cast<std::size_t>(uy >> kTileShift) * ctx + static_cast<std::size_t>(ux >> kTileShift);
                            uoff = PagedGrid3D<Cell>::tile_off(ux, uy);
                            Cell* ut = cdir[utid];
                            if (ut) cu_ptr = ut + uoff;
                        }
                        const bool cur = cu_ptr != nullptr && (cu_ptr->tag & kGenMask) == g;
                        if (cur && (cu_ptr->tag & kBitSeen) && nd >= std::bit_cast<uint32_t>(cu_ptr->d)) continue;
                        const bool u_src = cur && ((cu_ptr->tag & kBitSrc) != 0);
                        if (!u_src && !std::isfinite(node_pass_cost(u, l, ux, uy))) continue;
                        if (!track_edge_ok(v, d, u, l, x, y, ux, uy)) continue;
                        Cell& cu = cu_ptr ? *cu_ptr : cells_.mut_at_tid(utid, uoff);
                        cu.d = std::bit_cast<float>(nd);
                        cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                        const uint32_t f_u = add_cost(nd, aniso_box_octile_units(ux, uy, sx0_, sy0_, sx1_, sy1_, ch_b_, cv_b_, cd_b_));
                        heap_.push((static_cast<uint64_t>(f_u) << 32) | static_cast<uint32_t>(u));
                    } else {
                        Cell& cu = flat_cell(l, ux, uy);
                        const bool cur = (cu.tag & kGenMask) == g;
                        if (cur && (cu.tag & kBitSeen) && nd >= std::bit_cast<uint32_t>(cu.d)) continue;
                        const bool u_src = cur && ((cu.tag & kBitSrc) != 0);
                        if (!u_src && !std::isfinite(node_pass_cost(u, l, ux, uy))) continue;
                        if (!track_edge_ok(v, d, u, l, x, y, ux, uy)) continue;
                        cu.d = std::bit_cast<float>(nd);
                        cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                        const uint32_t f_u = add_cost(nd, aniso_box_octile_units(ux, uy, sx0_, sy0_, sx1_, sy1_, ch_b_, cv_b_, cd_b_));
                        heap_.push((static_cast<uint64_t>(f_u) << 32) | static_cast<uint32_t>(u));
                    }
                }
            }
            if (do_vias) {
                const float vw = node_via_cost(v, l, x, y);
                if (std::isfinite(vw)) {
                    const uint32_t vw_u = cost_units(vw);
                    const uint32_t nd = add_cost(du, vw_u);
                    if (nd != kNoCost) {
                        const uint32_t hs_xy = aniso_box_octile_units(x, y, sx0_, sy0_, sx1_, sy1_, ch_b_, cv_b_, cd_b_);
                        const uint32_t f_u = add_cost(nd, hs_xy);
                        for (int lu = 0; lu < nl_; ++lu) {
                            if (lu == l) continue;
                            const int u = v + (lu - l) * layer_stride;
                            if constexpr (Paged) {
                                const std::size_t utid = static_cast<std::size_t>(lu) * ctpl + tid2d;
                                Cell* ut = cdir[utid];
                                Cell* cu_ptr = ut ? (ut + off) : nullptr;
                                const bool cur = cu_ptr != nullptr && (cu_ptr->tag & kGenMask) == g;
                                if (cur && (cu_ptr->tag & kBitSeen) && nd >= std::bit_cast<uint32_t>(cu_ptr->d)) continue;
                                const bool u_src = cur && ((cu_ptr->tag & kBitSrc) != 0);
                                if (!u_src && !std::isfinite(node_pass_cost(u, lu, x, y))) continue;
                                Cell& cu = cu_ptr ? *cu_ptr : cells_.mut_at_tid(utid, off);
                                cu.d = std::bit_cast<float>(nd);
                                cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                                heap_.push((static_cast<uint64_t>(f_u) << 32) | static_cast<uint32_t>(u));
                            } else {
                                Cell& cu = flat_cell(lu, x, y);
                                const bool cur = (cu.tag & kGenMask) == g;
                                if (cur && (cu.tag & kBitSeen) && nd >= std::bit_cast<uint32_t>(cu.d)) continue;
                                const bool u_src = cur && ((cu.tag & kBitSrc) != 0);
                                if (!u_src && !std::isfinite(node_pass_cost(u, lu, x, y))) continue;
                                cu.d = std::bit_cast<float>(nd);
                                cu.tag = g | (cur ? (cu.tag & kBitSrc) : 0u) | kBitSeen;
                                heap_.push((static_cast<uint64_t>(f_u) << 32) | static_cast<uint32_t>(u));
                            }
                        }
                    }
                }
            }
        }
        exhausted_ = true;
        stop_f_u_ = kNoCost;
        if (!source_reached) return false;
        active_ = true;
        return true;
    }

    void next_gen() {
        if (flat_.empty() &&
            (cells_.allocated_tiles() >= recycle_tiles_ ||
             cells_.slab_bytes() > std::max(retain_bytes_, high_water_bytes_))) {
            cells_.recycle_warm(retain_bytes_, high_water_bytes_);
        }
        gen_ += 8u;
        if (gen_ == 0u) {
            std::fill(flat_.begin(), flat_.end(), Line{});
            cells_.for_each_initialized_tile([](Cell* tile, std::size_t count) {
                for (std::size_t i = 0; i < count; ++i) tile[i].tag = 0;
            });
            gen_ = 8u;
        }
    }

    int nl_ = 0, nx_ = 0, ny_ = 0;
    std::size_t layer_cells_ = 0;
    std::size_t recycle_tiles_ = kDefaultRecycleTiles;
    std::size_t retain_bytes_ = kDefaultRetainBytes;
    std::size_t high_water_bytes_ = kDefaultHighWaterBytes;
    int rx0_ = 0, ry0_ = 0, rx1_ = 0, ry1_ = 0;
    int sx0_ = 0, sy0_ = 0, sx1_ = 0, sy1_ = 0;
    uint32_t gen_ = 0;
    bool active_ = false;
    bool exhausted_ = false;
    bool met_window_edge_ = false;
    bool units_mode_ = false;
    bool stopped_on_max_f_ = false;
    float stop_f_ = 0.0f;
    uint32_t stop_f_u_ = 0;
    uint32_t ch_b_ = kUnitsPerCell;
    uint32_t cv_b_ = kUnitsPerCell;
    uint32_t cd_b_ = kDiagUnits;
    PagedGrid3D<Cell> cells_;
    RadixHeap heap_;
    std::unique_ptr<ParState> par_state_;
};

}  // namespace kr::detail
