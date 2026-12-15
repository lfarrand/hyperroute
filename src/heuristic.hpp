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
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "astar_heap.hpp"
#include "paged_grid.hpp"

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
// 2. Direction-free fine-grid backward A* (Stage-2 escalation)
// -----------------------------------------------------------------------------
class FineBackwardHeuristic {
public:
    static constexpr std::size_t kDefaultRetainBytes = 32u * 1024u * 1024u;
    static constexpr std::size_t kDefaultRecycleTiles = (16u * 1024u * 1024u) / (kTileCells * 8u);

    void init(int nl, int nx, int ny, bool flat = false, std::size_t recycle_tiles = kDefaultRecycleTiles,
              std::size_t retain_bytes = kDefaultRetainBytes) {
        nl_ = nl;
        nx_ = nx;
        ny_ = ny;
        layer_cells_ = static_cast<std::size_t>(nx) * ny;
        recycle_tiles_ = recycle_tiles;
        retain_bytes_ = retain_bytes;
        if (flat) cells_.init_flat(nl, nx, ny);
        else cells_.init(nl, nx, ny);
        gen_ = 0;
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        stop_f_ = 0.0f;
    }

    bool initialized() const { return !cells_.empty(); }
    bool active() const { return active_; }
    bool exhausted() const { return exhausted_; }
    bool met_window_edge() const { return met_window_edge_; }
    bool recycle() noexcept {
        if (!cells_.is_flat() && cells_.allocated_tiles() >= recycle_tiles_) {
            cells_.recycle_warm(retain_bytes_);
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
            if (std::isfinite(lookup(l, x, y))) return true;
        }
        return false;
    }

    template <typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn>
    bool build(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
               uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add,
               const std::vector<std::array<float, 8>>& dir_step, DecodeFn&& decode_fn,
               NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok, NodeViaCostFn&& node_via_cost,
               long long& expansions_out, long long max_expansions = 0) {
        if (cells_.is_flat()) {
            return build_impl<false>(goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias, cap_mult, cap_add,
                                     dir_step, decode_fn, node_pass_cost, track_edge_ok, node_via_cost, expansions_out,
                                     max_expansions);
        }
        return build_impl<true>(goals, sources, rx0, ry0, rx1, ry1, no_track_layers, allow_vias, cap_mult, cap_add,
                                dir_step, decode_fn, node_pass_cost, track_edge_ok, node_via_cost, expansions_out,
                                max_expansions);
    }

    template <bool Paged>
    inline float lookup_t([[maybe_unused]] int n, [[maybe_unused]] int l, int x, int y) const {
        const Cell& c = [&]() -> const Cell& {
            if constexpr (Paged) return cells_.get(l, x, y);
            else return cells_.flat_data()[static_cast<std::size_t>(n)];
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
        const Cell& c = cells_.get(l, x, y);
        if ((c.tag & (kGenMask | kBitSettled)) == (gen_ | kBitSettled)) {
            const float v = c.d * kHeurRoundSlack - kHeurAbsSlack;
            return v > 0.0f ? v : 0.0f;
        }
        if (exhausted_) return kHeurInf;
        const float lb = stop_f_ - box_octile(x, y, sx0_, sy0_, sx1_, sy1_);
        const float v = lb * kHeurRoundSlack - kHeurAbsSlack;
        return v > 0.0f ? v : 0.0f;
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

    template <bool Paged, typename DecodeFn, typename NodePassCostFn, typename TrackEdgeOkFn, typename NodeViaCostFn>
    bool build_impl(const std::vector<int>& goals, const std::vector<int>& sources, int rx0, int ry0, int rx1, int ry1,
                    uint32_t no_track_layers, bool allow_vias, float cap_mult, float cap_add,
                    const std::vector<std::array<float, 8>>& dir_step, DecodeFn&& decode_fn,
                    NodePassCostFn&& node_pass_cost, TrackEdgeOkFn&& track_edge_ok, NodeViaCostFn&& node_via_cost,
                    long long& expansions_out, long long max_expansions) {
        active_ = false;
        exhausted_ = false;
        met_window_edge_ = false;
        stop_f_ = 0.0f;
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

        Cell* const cflat = Paged ? nullptr : cells_.flat_data();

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
            else cflat[sn].tag = g | kBitSrc;
        }
        if (marked_sources == 0) return false;

        int seeded_goals = 0;
        for (int gn : goals) {
            int l, x, y;
            decode_fn(gn, l, x, y);
            if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
            Cell& c = [&]() -> Cell& {
                if constexpr (Paged) return cells_.mut(l, x, y);
                else return cflat[gn];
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
                cv_ptr = cflat + v;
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
                        Cell& cu = cflat[u];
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
                            Cell& cu = cflat[u];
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

    void next_gen() {
        if (!cells_.is_flat() && cells_.allocated_tiles() >= recycle_tiles_) cells_.recycle_warm(retain_bytes_);
        gen_ += 8u;
        if (gen_ == 0u) {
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
    int rx0_ = 0, ry0_ = 0, rx1_ = 0, ry1_ = 0;
    int sx0_ = 0, sy0_ = 0, sx1_ = 0, sy1_ = 0;
    uint32_t gen_ = 0;
    bool active_ = false;
    bool exhausted_ = false;
    bool met_window_edge_ = false;
    float stop_f_ = 0.0f;
    PagedGrid3D<Cell> cells_;
    RadixHeap heap_;
};

}  // namespace kr::detail
