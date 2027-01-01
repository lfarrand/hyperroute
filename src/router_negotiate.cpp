// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Negotiated congestion: stamping, conflicts and the batched routing passes.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"
#include "kr/ai_route_trace.hpp"
#include "kr/gpu_mis.hpp"

#include <set>

namespace kr::grid_router {

void GridRouter::stamp_net(int net, int delta) {
    const NetState& st = states_[net];
    if (st.conns.empty()) return;
    net_stamped_[static_cast<std::size_t>(net)] = delta > 0 ? 1 : 0;
    if (delta > 0) exact_index_add(net);
    else exact_index_remove(net);
    ++map_epoch_;
    Timed timed(stamps_, stamp_seconds_, stamp_depth_);
    auto stamp_exact = [&](std::size_t i, std::size_t c, int x, int y) {
        uint8_t& mk = stamp_mark_[i];
        if (mk == 3) return;
        if (mk == 0) stamp_touched_.push_back(i);
        if (!(mk & 2)) add_count_m(i, c, x, y, delta);
        if (!(mk & 1)) add_count(i, c, x, y, delta);
        mk = 3;
    };
    auto stamp_margin = [&](std::size_t i, std::size_t c, int x, int y) {
        uint8_t& mk = stamp_mark_[i];
        if (mk & 2) return;
        if (mk == 0) stamp_touched_.push_back(i);
        mk |= 2;
        add_count_m(i, c, x, y, delta);
    };
    visit_stamp(net, stamp_exact, stamp_margin);
    if (delta > 0) {
        int bx0 = nx_, by0 = ny_, bx1 = -1, by1 = -1;
        for (const auto& c : st.conns)
            for (int n : c.nodes) {
                const int x = node_x(n), y = node_y(n);
                bx0 = std::min(bx0, x);
                by0 = std::min(by0, y);
                bx1 = std::max(bx1, x);
                by1 = std::max(by1, y);
            }
        net_box_[static_cast<std::size_t>(net)] = {bx0, by0, bx1, by1};
    }
    for (std::size_t i : stamp_touched_) stamp_mark_[i] = 0;
    stamp_touched_.clear();
    grid_stamp_.flush();
    if (delta > 0) notify_watchdog_commit(net);
}

int GridRouter::bar_locked_copper(Ctx& cx, int net, const std::vector<int>& locked) const {
    if (!opt_.repair_bar_locked) return 0;
    bool any = false;
    for (int o : locked) any = any || (o != net && !state_of(cx, o).conns.empty());
    if (!any || cx.forbid_on) return 0;  // nothing to bar, or inside another series of bars
    begin_forbid(cx);
    int barred = 0;
    const uint32_t u_net = static_cast<uint32_t>(net);
    // The cells where another net's copper puts a track of the default class in conflict:
    // what the counts the search reads hold for that net. A wider class or a via conflicts
    // further out; the check after the search still catches those.
    auto bar = [&](std::size_t i, std::size_t, int, int) {
        if (cx.forbid.get_idx(i) == cx.forbid_gen || cell_owner(static_cell_[i]) == u_net) return;  // its own pads stay open
        cx.forbid.mut_idx(i) = cx.forbid_gen;
        ++barred;
    };
    auto skip = [](std::size_t, std::size_t, int, int) {};
    for (int o : locked) {
        if (o == net) continue;
        const NetState& ost = state_of(cx, o);
        if (!ost.conns.empty()) visit_stamp_state(o, ost, bar, skip);
    }
    if (barred > 0) {
        cx.forbid_any = true;
        ++cx.forbid_bars;
    } else {
        cx.forbid_on = false;  // nothing barred: no series
    }
    return barred;
}

int GridRouter::conflicts(int net, std::vector<int>* cells) const {
    Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
    int bad = 0;
    for (const auto& c : states_[net].conns) bad += conn_conflicts(net, c, cells);
    return bad;
}

int GridRouter::conn_conflicts(int net, const Conn& c, std::vector<int>* cells, const Ctx* cx) const {
    int bad = 0;
    for (std::size_t k = 0; k < c.nodes.size(); ++k)
        if (vertex_conflict(net, c, k, cx)) {
            ++bad;
            if (cells) cells->push_back(c.nodes[k]);
        }
    return bad;
}

namespace {

constexpr double kExactBandHi = 1.0 + 1e-9;
constexpr double kExactBandLo = 1.0 - 1e-9;
constexpr double kExactBandEps = 1e-9;

inline double exact_thr(double radii, double need, double extra_margin, double eps) {
    return std::max(radii + need + extra_margin + eps, radii + kZeroGap);
}

// Fast conservative classification of exact integer d2 against thr_um / g_:
// returns -1 (definitely > thr), +1 (definitely < thr), or 0 (inside 1e-9 band -> run exact).
inline int classify_d2(int64_t d2, double thr_um, double inv_g) {
    const double t = thr_um * inv_g;
    if (t >= 1e7) return 0;
    const double t_hi = t * kExactBandHi + kExactBandEps;
    const double d2d = static_cast<double>(d2);
    if (d2d > t_hi * t_hi) return -1;
    const double t_lo = t * kExactBandLo - kExactBandEps;
    if (t_lo > 0.0 && d2d < t_lo * t_lo) return 1;
    return 0;
}

inline int classify_d2_twice(int64_t d2_twice, double thr_um, double inv_g) {
    const double t = thr_um * inv_g;
    if (t >= 1e7) return 0;
    const double t_hi = t * kExactBandHi + kExactBandEps;
    const double d2d = static_cast<double>(d2_twice);
    if (d2d > 2.0 * t_hi * t_hi) return -1;
    const double t_lo = t * kExactBandLo - kExactBandEps;
    if (t_lo > 0.0 && d2d < 2.0 * t_lo * t_lo) return 1;
    return 0;
}

// Precomputed pure-integer distance bounds for a constant threshold thr_um (default-class tracks).
struct IntBounds {
    bool fast = false;
    int64_t hi_box_d2 = 0;
    int64_t lo_pt_d2 = 0;
    int64_t hi_d2_twice = 0;
    int64_t lo_d2_twice = 0;
};

inline IntBounds make_int_bounds(double thr_um, double inv_g, bool allow_fast) {
    IntBounds b;
    if (!allow_fast) return b;
    const double t = thr_um * inv_g;
    if (!(t < 1e7)) return b;
    const double t_hi = t * kExactBandHi + kExactBandEps;
    const double t_lo = t * kExactBandLo - kExactBandEps;
    b.fast = true;
    b.hi_box_d2 = static_cast<int64_t>(std::floor(t_hi * t_hi));
    b.lo_pt_d2 = t_lo > 0.0 ? static_cast<int64_t>(std::ceil(t_lo * t_lo)) : 0;
    b.hi_d2_twice = static_cast<int64_t>(std::floor(2.0 * t_hi * t_hi));
    b.lo_d2_twice = t_lo > 0.0 ? static_cast<int64_t>(std::ceil(2.0 * t_lo * t_lo)) : 0;
    return b;
}

template <class Vec>
inline void swap_pop_net(Vec& vec, int net) {
    std::size_t i = 0;
    while (i < vec.size()) {
        if (vec[i].net == net) {
            vec[i] = vec.back();
            vec.pop_back();
        } else {
            ++i;
        }
    }
}

}  // namespace

void GridRouter::allocate_exact_index() {
    exact_shift_ = 3;  // 8x8 cells per block
    while (exact_shift_ < 10) {
        const std::size_t bx = static_cast<std::size_t>((nx_ + (1 << exact_shift_) - 1) >> exact_shift_);
        const std::size_t by = static_cast<std::size_t>((ny_ + (1 << exact_shift_) - 1) >> exact_shift_);
        if (static_cast<std::size_t>(nl_) * bx * by <= 1'000'000) break;
        ++exact_shift_;
    }
    exact_bx_ = std::max(1, (nx_ + (1 << exact_shift_) - 1) >> exact_shift_);
    exact_by_ = std::max(1, (ny_ + (1 << exact_shift_) - 1) >> exact_shift_);
    exact_bw_ = (exact_bx_ + 63) >> 6;
    exact_layer_buckets_ = static_cast<std::size_t>(exact_bx_) * static_cast<std::size_t>(exact_by_);
    exact_layer_words_ = static_cast<std::size_t>(exact_by_) * static_cast<std::size_t>(exact_bw_);
    exact_def_buckets_.assign(static_cast<std::size_t>(nl_) * exact_layer_buckets_, {});
    exact_def_bits_.assign(static_cast<std::size_t>(nl_) * exact_layer_words_, 0);
    exact_has_wide_class_ = policy_.keep_away_hard_active || policy_.dru_active;
    if (!exact_has_wide_class_) {
        for (const auto& p : plans_)
            if (p.routable && (p.w != w_def_ || p.c != c_def_)) {
                exact_has_wide_class_ = true;
                break;
            }
    }
    if (exact_has_wide_class_) {
        exact_wide_buckets_.assign(static_cast<std::size_t>(nl_) * exact_layer_buckets_, {});
        exact_wide_bits_.assign(static_cast<std::size_t>(nl_) * exact_layer_words_, 0);
    } else {
        exact_wide_buckets_.clear();
        exact_wide_bits_.clear();
    }
    exact_wide_count_ = 0;
    exact_long_tracks_.assign(static_cast<std::size_t>(nl_), {});
    exact_via_buckets_.assign(exact_layer_buckets_, {});
    exact_via_bits_.assign(exact_layer_words_, 0);
    net_def_buckets_.assign(states_.size(), {});
    net_wide_buckets_.assign(states_.size(), {});
    net_via_buckets_.assign(states_.size(), {});
    net_long_layers_.assign(states_.size(), {});
    wide_net_exact_items_.assign(states_.size(), {});
    partial_exact_via_reset();
}

void GridRouter::build_exact_items_state(int, const NetState& st, std::vector<ExactItem>& out) const {
    // Per-net exact copper list for RepairOverlay::OvNet: a vertex followed by a change of layer
    // is a via; otherwise it runs to the next vertex, narrow when either end is in a neck-down zone.
    out.clear();
    const int sh = exact_shift_;
    for (const auto& c : st.conns) {
        const std::size_t sz = c.nodes.size();
        for (std::size_t j = 0; j < sz; ++j) {
            int ul, ux, uy;
            decode(c.nodes[j], ul, ux, uy);
            ExactItem it{(uy >> sh) * exact_bx_ + (ux >> sh), ux, uy, ux, uy, static_cast<uint8_t>(ul), 0};
            const bool o_via = j + 1 < sz && node_l(c.nodes[j + 1]) != ul;
            const bool has_seg = !o_via && j + 1 < sz;
            if (o_via) it.flags |= kExactVia;
            if (has_seg) {
                int vl;
                decode(c.nodes[j + 1], vl, it.x2, it.y2);
                it.flags |= kExactSeg;
                if (std::abs(it.x2 - ux) > 1 || std::abs(it.y2 - uy) > 1) it.key = -1;
            }
            if (c.narrow[j] || (has_seg && c.narrow[j + 1])) it.flags |= kExactNarrow;
            out.push_back(it);
        }
    }
    // Sorted by block, then by every field, so the order is a function of the copper alone.
    std::sort(out.begin(), out.end(), [](const ExactItem& a, const ExactItem& b) {
        return std::tie(a.key, a.y, a.x, a.l, a.y2, a.x2, a.flags) < std::tie(b.key, b.y, b.x, b.l, b.y2, b.x2, b.flags);
    });
}

bool GridRouter::exact_items_vertex_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                                             double extra_margin, int other, const std::vector<ExactItem>& exact_items,
                                             const int box[4], const NetState* st_for_partial) const {
    if (other == net || exact_items.empty()) return false;
    const int r = pair_exact_reach_cells(net, other);
    const int qbx[4] = {x - r, y - r, x + r, y + r};
    if (!boxes_overlap(box, qbx)) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const NetPlan& q = plans_[static_cast<std::size_t>(other)];
    const double hw = width * 0.5;
    const double vd_half = is_via ? p.via_dia * 0.5 : 0.0;
    const double vdrill = is_via ? p.via_drill : 0.0;
    const Vec2 qpt = center(x, y);
    const double base_c = std::max(p.c, q.c);
    const int eff_l = l >= 0 ? l : 0;
    const double need_tt = check_track ? pair_routed_clearance(net, other, eff_l, qpt, qpt, base_c,
                                                               DruItemType::Track, DruItemType::Track)
                                       : base_c;
    const double need_tv = check_track ? pair_routed_clearance(net, other, eff_l, qpt, qpt, base_c,
                                                               DruItemType::Track, DruItemType::Via)
                                       : base_c;
    const double need_vt = is_via ? pair_routed_clearance(net, other, eff_l, qpt, qpt, base_c,
                                                          DruItemType::Via, DruItemType::Track)
                                  : base_c;
    const double need_vv = is_via ? pair_routed_clearance(net, other, eff_l, qpt, qpt, base_c,
                                                          DruItemType::Via, DruItemType::Via)
                                  : base_c;
    const double qvd_half = q.via_dia * 0.5;
    const double qdrill = q.via_drill;
    const double eps = 1e-9 * g_;
    auto too_near = [&](double d, double radii, double need) {
        return d <= radii + need + extra_margin + eps || d - radii <= kZeroGap;
    };
    if (partial_vias_active_ && st_for_partial &&
        partial_ov_vias_vertex_conflict(net, l, x, y, width, is_via, check_track, extra_margin, other, *st_for_partial,
                                        box))
        return true;
    return any_ov_exact_item(exact_items, x - r - 1, y - r - 1, x + r + 1, y + r + 1, [&](const ExactItem& it) {
        const int ul = it.l, ux = it.x, uy = it.y;
        const bool o_via = (it.flags & kExactVia) != 0;
        const Vec2 du{static_cast<double>(ux - x) * g_, static_cast<double>(uy - y) * g_};
        if (o_via && !partial_vias_active_) {
            const double d = len2(ux - x, uy - y) * g_;
            if (check_track) {
                if (too_near(d, hw + qvd_half, need_tv)) return true;
                if (qdrill > 0 && too_near(d, hw + qdrill * 0.5, opt_.hole_clearance_um)) return true;
            }
            if (is_via) {
                if (too_near(d, vd_half + qvd_half, need_vv)) return true;
                if (vdrill > 0 && too_near(d, vdrill * 0.5 + qvd_half, opt_.hole_clearance_um)) return true;
                if (qdrill > 0 && too_near(d, qdrill * 0.5 + vd_half, opt_.hole_clearance_um)) return true;
                if (vdrill > 0 && qdrill > 0 &&
                    too_near(d, (vdrill + qdrill) * 0.5, via_hole_gap(false, qpt, center(ux, uy), vd_half, qvd_half)))
                    return true;
            }
        }
        if (!is_via && (!check_track || ul != l)) return false;
        const double qhw = ((it.flags & kExactNarrow) ? w_def_ : q.w) * 0.5;
        double d;
        if (it.flags & kExactSeg) {
            const Vec2 dv{static_cast<double>(it.x2 - x) * g_, static_cast<double>(it.y2 - y) * g_};
            d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
        } else {
            d = len2(ux - x, uy - y) * g_;
        }
        if (check_track && ul == l && too_near(d, hw + qhw, need_tt)) return true;
        if (is_via) {
            if (too_near(d, vd_half + qhw, need_vt)) return true;
            if (vdrill > 0 && too_near(d, vdrill * 0.5 + qhw, opt_.hole_clearance_um)) return true;
        }
        return false;
    });
}

bool GridRouter::exact_items_segment_conflict(int net, int l, int x0, int y0, int x1, int y1, double width, int other,
                                              const std::vector<ExactItem>& exact_items, const int box[4],
                                              const NetState* st_for_partial) const {
    if (other == net || exact_items.empty()) return false;
    const int r = pair_exact_reach_cells(net, other);
    const int qbx[4] = {std::min(x0, x1) - r, std::min(y0, y1) - r, std::max(x0, x1) + r, std::max(y0, y1) + r};
    if (!boxes_overlap(box, qbx)) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const NetPlan& q = plans_[static_cast<std::size_t>(other)];
    const double hw = width * 0.5;
    const double base_c = std::max(p.c, q.c);
    const Vec2 pa = center(x0, y0), pb = center(x1, y1);
    const double need_tt = pair_routed_clearance(net, other, l, pa, pb, base_c, DruItemType::Track, DruItemType::Track);
    const double need_tv = pair_routed_clearance(net, other, l, pa, pb, base_c, DruItemType::Track, DruItemType::Via);
    const double qvd_half = q.via_dia * 0.5;
    const double qdrill = q.via_drill;
    const double eps = 1e-9 * g_;
    const Vec2 seg_b{static_cast<double>(x1 - x0) * g_, static_cast<double>(y1 - y0) * g_};
    auto too_near = [&](double d, double radii, double need) {
        return d <= radii + need + eps || d - radii <= kZeroGap;
    };
    if (partial_vias_active_ && st_for_partial &&
        partial_ov_vias_seg_conflict(net, l, x0, y0, x1, y1, width, other, *st_for_partial, box))
        return true;
    return any_ov_exact_item(exact_items, qbx[0] - 1, qbx[1] - 1, qbx[2] + 1, qbx[3] + 1, [&](const ExactItem& it) {
        const int ul = it.l, ux = it.x, uy = it.y;
        const Vec2 du{static_cast<double>(ux - x0) * g_, static_cast<double>(uy - y0) * g_};
        if ((it.flags & kExactVia) && !partial_vias_active_) {
            const double d = dist_point_segment(du, Vec2{0.0, 0.0}, seg_b);
            if (too_near(d, hw + qvd_half, need_tv)) return true;
            if (qdrill > 0 && too_near(d, hw + qdrill * 0.5, opt_.hole_clearance_um)) return true;
        }
        if (ul != l) return false;
        const double qhw = ((it.flags & kExactNarrow) ? w_def_ : q.w) * 0.5;
        double d;
        if (it.flags & kExactSeg) {
            const Vec2 dv{static_cast<double>(it.x2 - x0) * g_, static_cast<double>(it.y2 - y0) * g_};
            d = dist_segment_segment(Vec2{0.0, 0.0}, seg_b, du, dv);
        } else {
            d = dist_point_segment(du, Vec2{0.0, 0.0}, seg_b);
        }
        return too_near(d, hw + qhw, need_tt);
    });
}

bool GridRouter::ov_net_exact_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                                       double extra_margin, const RepairOverlay::OvNet& entry) const {
    if (!entry.stamped) return false;
    return exact_items_vertex_conflict(net, l, x, y, width, is_via, check_track, extra_margin, entry.net,
                                       entry.exact_items, entry.box.data(), &entry.st);
}

bool GridRouter::ov_segment_exact_conflict_with(int net, int l, int x0, int y0, int x1, int y1, double width,
                                                const RepairOverlay::OvNet& entry) const {
    if (!entry.stamped) return false;
    return exact_items_segment_conflict(net, l, x0, y0, x1, y1, width, entry.net, entry.exact_items,
                                        entry.box.data(), &entry.st);
}

void GridRouter::exact_index_add(int net) {
    const std::size_t ni = static_cast<std::size_t>(net);
    if (net_has_exact_items(ni)) exact_index_remove(net);
    const NetPlan& q = plans_[ni];
    const double qvd_half = q.via_dia * 0.5;
    const double qdrill = q.via_drill;
    const double qc = q.c;
    const double def_hw = w_def_ * 0.5;
    auto& db = net_def_buckets_[ni];
    auto& wb = net_wide_buckets_[ni];
    auto& vb = net_via_buckets_[ni];
    auto& ll_list = net_long_layers_[ni];
    const int sh = exact_shift_;
    const bool force_wide = policy_.keep_away_hard_active || policy_.dru_active;
    auto push_track = [&](int ul, int ux, int uy, int8_t dx, int8_t dy, uint8_t fl, double qhw) {
        const int bx = ux >> sh, by = uy >> sh;
        const uint32_t bidx = static_cast<uint32_t>(static_cast<std::size_t>(ul) * exact_layer_buckets_ +
                                                    static_cast<std::size_t>(by) * exact_bx_ +
                                                    static_cast<std::size_t>(bx));
        const std::size_t widx = static_cast<std::size_t>(ul) * exact_layer_words_ +
                                 static_cast<std::size_t>(by) * exact_bw_ + static_cast<std::size_t>(bx >> 6);
        const uint64_t mask = uint64_t{1} << (bx & 63);
        if (!force_wide && qhw == def_hw && qc == c_def_) {
            auto& vec = exact_def_buckets_[bidx];
            if (vec.empty()) exact_def_bits_[widx] |= mask;
            vec.push_back(net, ux, uy, dx, dy, fl);
            if (db.empty() || db.back() != bidx) db.push_back(bidx);
        } else {
            auto& vec = exact_wide_buckets_[bidx];
            if (vec.empty()) exact_wide_bits_[widx] |= mask;
            vec.push_back(net, ux, uy, dx, dy, fl, qhw, qc);
            ++exact_wide_count_;
            if (wb.empty() || wb.back() != bidx) wb.push_back(bidx);
        }
    };
    for (const auto& c : states_[ni].conns) {
        const std::size_t sz = c.nodes.size();
        for (std::size_t j = 0; j < sz; ++j) {
            int ul, ux, uy;
            decode(c.nodes[j], ul, ux, uy);
            const bool o_via = j + 1 < sz && node_l(c.nodes[j + 1]) != ul;
            const bool has_seg = !o_via && j + 1 < sz;
            const bool nar = c.narrow[j] != 0 || (has_seg && c.narrow[j + 1] != 0);
            const double qhw = net_layer_width(net, ul, nar) * 0.5;
            if (o_via) {
                if (partial_vias_active_) {
                    partial_exact_via_add(net, c, j, ux, uy, ul, is_stack_mid(c, j) ? 0.0 : qhw);
                } else {
                    const int bx = ux >> sh, by = uy >> sh;
                    const uint32_t bidx =
                        static_cast<uint32_t>(static_cast<std::size_t>(by) * exact_bx_ + static_cast<std::size_t>(bx));
                    auto& vec = exact_via_buckets_[bidx];
                    if (vec.empty())
                        exact_via_bits_[static_cast<std::size_t>(by) * exact_bw_ + static_cast<std::size_t>(bx >> 6)] |=
                            (uint64_t{1} << (bx & 63));
                    vec.push_back(net, ux, uy, ul, qvd_half, qdrill, qc, qhw);
                    if (vb.empty() || vb.back() != bidx) vb.push_back(bidx);
                }
            } else if (has_seg) {
                int vl, x2, y2;
                decode(c.nodes[j + 1], vl, x2, y2);
                const uint8_t fl = static_cast<uint8_t>(kExactSeg | (nar ? kExactNarrow : 0));
                if (std::abs(x2 - ux) > 1 || std::abs(y2 - uy) > 1) {
                    exact_long_tracks_[static_cast<std::size_t>(ul)].push_back(
                        ExactLongTrack{net, ux, uy, x2, y2, fl, qhw, qc});
                    if (std::find(ll_list.begin(), ll_list.end(), ul) == ll_list.end()) ll_list.push_back(ul);
                } else {
                    push_track(ul, ux, uy, static_cast<int8_t>(x2 - ux), static_cast<int8_t>(y2 - uy), fl, qhw);
                }
            } else {
                push_track(ul, ux, uy, 0, 0, nar ? kExactNarrow : 0, qhw);
            }
        }
    }
    auto dedup = [](std::vector<uint32_t>& v) {
        if (v.size() > 1) {
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
        }
    };
    dedup(db);
    dedup(wb);
    dedup(vb);
    if (ni < has_wide_peer_.size() && has_wide_peer_[ni]) {
        build_exact_items_state(net, states_[ni], wide_net_exact_items_[ni]);
    }
}

void GridRouter::exact_index_remove(int net) {
    const std::size_t ni = static_cast<std::size_t>(net);
    if (ni < wide_net_exact_items_.size()) wide_net_exact_items_[ni].clear();
    auto clear_layer_bit = [&](std::vector<uint64_t>& bits, uint32_t bidx) {
        const std::size_t ul = static_cast<std::size_t>(bidx) / exact_layer_buckets_;
        const std::size_t rem = static_cast<std::size_t>(bidx) - ul * exact_layer_buckets_;
        const std::size_t by = rem / static_cast<std::size_t>(exact_bx_);
        const std::size_t bx = rem - by * static_cast<std::size_t>(exact_bx_);
        bits[ul * exact_layer_words_ + by * exact_bw_ + (bx >> 6)] &= ~(uint64_t{1} << (bx & 63));
    };
    for (uint32_t bidx : net_def_buckets_[ni]) {
        auto& vec = exact_def_buckets_[bidx];
        vec.erase_net(net);
        if (vec.empty()) clear_layer_bit(exact_def_bits_, bidx);
    }
    net_def_buckets_[ni].clear();

    for (uint32_t bidx : net_wide_buckets_[ni]) {
        auto& vec = exact_wide_buckets_[bidx];
        exact_wide_count_ -= vec.erase_net(net);
        if (vec.empty()) clear_layer_bit(exact_wide_bits_, bidx);
    }
    net_wide_buckets_[ni].clear();

    for (uint32_t bidx : net_via_buckets_[ni]) {
        auto& vec = exact_via_buckets_[bidx];
        vec.erase_net(net);
        if (vec.empty()) {
            const std::size_t by = static_cast<std::size_t>(bidx) / static_cast<std::size_t>(exact_bx_);
            const std::size_t bx = static_cast<std::size_t>(bidx) - by * static_cast<std::size_t>(exact_bx_);
            exact_via_bits_[by * exact_bw_ + (bx >> 6)] &= ~(uint64_t{1} << (bx & 63));
        }
    }
    net_via_buckets_[ni].clear();

    for (int ul : net_long_layers_[ni]) swap_pop_net(exact_long_tracks_[static_cast<std::size_t>(ul)], net);
    net_long_layers_[ni].clear();
    if (partial_vias_active_) partial_exact_via_remove(net);
}

double GridRouter::exact_def_max_um(const NetPlan& p, double hw, bool is_via, bool check_track,
                                    double extra_margin) const {
    const double eps = 1e-9 * g_;
    const double qhw = w_def_ * 0.5;
    const double need_c = std::max(p.c, c_def_);
    double d = 0.0;
    if (check_track) d = std::max(d, exact_thr(hw + qhw, need_c, extra_margin, eps));
    if (is_via) {
        d = std::max(d, exact_thr(p.via_dia * 0.5 + qhw, need_c, extra_margin, eps));
        if (p.via_drill > 0.0) d = std::max(d, exact_thr(p.via_drill * 0.5 + qhw, opt_.hole_clearance_um, extra_margin, eps));
    }
    return d;
}

double GridRouter::exact_wide_max_um(const NetPlan& p, double hw, bool is_via, bool check_track,
                                     double extra_margin) const {
    const double eps = 1e-9 * g_;
    const double q_rc = std::max(exact_max_qhw_ + p.c, exact_max_qhw_c_);
    double d = 0.0;
    if (check_track) {
        d = std::max(d, hw + q_rc + extra_margin + eps);
        d = std::max(d, hw + exact_max_qhw_ + kZeroGap);
    }
    if (is_via) {
        const double vd_half = p.via_dia * 0.5;
        d = std::max(d, vd_half + q_rc + extra_margin + eps);
        d = std::max(d, vd_half + exact_max_qhw_ + kZeroGap);
        if (p.via_drill > 0.0) {
            d = std::max(d, p.via_drill * 0.5 + exact_max_qhw_ + opt_.hole_clearance_um + extra_margin + eps);
            d = std::max(d, p.via_drill * 0.5 + exact_max_qhw_ + kZeroGap);
        }
    }
    return d;
}

double GridRouter::exact_via_max_um(const NetPlan& p, double hw, bool is_via, bool check_track,
                                    double extra_margin) const {
    const double eps = 1e-9 * g_;
    const double max_r = std::max(exact_max_qvd_, exact_max_qhw_);
    const double max_rc = std::max(max_r + p.c, std::max(exact_max_qvd_c_, exact_max_qhw_c_));
    double d = 0.0;
    if (check_track) {
        d = std::max(d, hw + max_rc + extra_margin + eps);
        d = std::max(d, hw + max_r + kZeroGap);
        if (exact_has_qdr_) {
            d = std::max(d, hw + exact_max_qdr_ + opt_.hole_clearance_um + extra_margin + eps);
            d = std::max(d, hw + exact_max_qdr_ + kZeroGap);
        }
    }
    if (is_via) {
        const double vd_half = p.via_dia * 0.5;
        d = std::max(d, vd_half + max_rc + extra_margin + eps);
        d = std::max(d, vd_half + max_r + kZeroGap);
        if (p.via_drill > 0.0) {
            d = std::max(d, p.via_drill * 0.5 + max_r + opt_.hole_clearance_um + extra_margin + eps);
            d = std::max(d, p.via_drill * 0.5 + max_r + kZeroGap);
        }
        if (exact_has_qdr_) {
            d = std::max(d, exact_max_qdr_ + vd_half + opt_.hole_clearance_um + extra_margin + eps);
            d = std::max(d, exact_max_qdr_ + vd_half + kZeroGap);
            if (p.via_drill > 0.0) {
                d = std::max(d, p.via_drill * 0.5 + exact_max_qdr_ +
                                std::max(opt_.hole_gap(false), policy_.custom_hole_bound) + extra_margin + eps);
                d = std::max(d, p.via_drill * 0.5 + exact_max_qdr_ + kZeroGap);
            }
        }
    }
    return d;
}

template <bool SingleOther, bool IsVia, bool CheckTrack, bool HasOv>
bool GridRouter::vertex_exact_conflict_core(int net, int l, int x, int y, double width, double extra_margin,
                                            int only_other, const RepairOverlay* ov) const {
    if constexpr (!HasOv) (void)ov;
    if constexpr (!IsVia && !CheckTrack) return false;
    if constexpr (SingleOther) {
        const std::size_t oi = static_cast<std::size_t>(only_other);
        if (only_other == net || !net_stamped_[oi] || !net_has_exact_items(oi)) return false;
        const int r = pair_exact_reach_cells(net, only_other);
        const int qbx[4] = {x - r, y - r, x + r, y + r};
        if (!boxes_overlap(net_box_[oi].data(), qbx)) return false;
    }
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double hw = CheckTrack ? width * 0.5 : 0.0;
    const double vd_half = IsVia ? p.via_dia * 0.5 : 0.0;
    const double vdrill = IsVia ? p.via_drill : 0.0;
    const double eps = 1e-9 * g_;
    const double inv_g = 1.0 / g_;
    const int sh = exact_shift_;
    const bool allow_fast = g_ > 1e-6;
    auto too_near = [&](double d, double radii, double need) {
        return d <= radii + need + extra_margin + eps || d - radii <= kZeroGap;
    };
    auto match_net = [&](int32_t item_net) -> bool {
        if constexpr (SingleOther) return item_net == only_other;
        else if constexpr (HasOv) return item_net != net && !ov->has_net(item_net);
        else return item_net != net;
    };

    const exact_simd::ExactCopperOps& simd = exact_simd::exact_copper_ops();
    const int32_t match_net_id = SingleOther ? static_cast<int32_t>(only_other) : static_cast<int32_t>(net);
    const int32_t* ov_slot = HasOv ? ov->slot.data() : nullptr;

    if (partial_vias_active_ &&
        partial_exact_vias_vertex_conflict(net, l, x, y, width, IsVia, CheckTrack, extra_margin,
                                           SingleOther ? only_other : -1, HasOv ? ov : nullptr))
        return true;

    // 1. Stamped through vias (2D grid with L1-resident bitmap + SIMD SoA filter).
    {
        const double max_um = exact_via_max_um(p, hw, IsVia, CheckTrack, extra_margin);
        const int r_via = std::min(detail::ceil_to_cell(max_um * inv_g) + 1, exact_reach_cells_ + 1);
        const int bx0 = std::max(0, x - r_via) >> sh, bx1 = std::min(nx_ - 1, x + r_via) >> sh;
        const int by0 = std::max(0, y - r_via) >> sh, by1 = std::min(ny_ - 1, y + r_via) >> sh;
        const IntBounds max_b = make_int_bounds(max_um, inv_g, allow_fast);
        const auto vq = exact_simd::make_via_box_query(match_net_id, SingleOther, ov_slot, x, y, 0, 0, 0, 0,
                                                       max_b.fast, max_b.hi_box_d2);
        struct ViaCb {
            const exact_simd::ExactViaBucket* buckets;
            const NetPlan* p;
            const GridRouter* self;
            double hw, vd_half, vdrill, extra_margin, eps, inv_g, g, hole_c, hole2_c;
            int net, l, x, y;
            bool fast, pol_pair;
        } vcb{exact_via_buckets_.data(), &p, this, hw, vd_half, vdrill, extra_margin, eps, inv_g, g_,
              opt_.hole_clearance_um, opt_.hole_gap(false), net, l, x, y, max_b.fast,
              policy_.keep_away_hard_active || policy_.dru_active};
        auto on_via = +[](void* raw, std::size_t bi, uint32_t i, int64_t d2) -> bool {
            const auto& c = *static_cast<const ViaCb*>(raw);
            const auto it = c.buckets[bi].at(i);
            const double base_need = std::max(c.p->c, it.qc);
            const int eff_l = c.l >= 0 ? c.l : it.l;
            const Vec2 qpt = c.self->center(c.x, c.y);
            const double hole_gap = IsVia && c.self->policy_.custom_hole_bound > 0
                ? c.self->via_hole_gap(false, qpt, c.self->center(it.x, it.y), c.vd_half, it.qvd_half)
                : c.hole2_c;
            const double need_tv =
                (CheckTrack && c.pol_pair)
                    ? c.self->pair_routed_clearance(c.net, it.net, eff_l, qpt, qpt, base_need,
                                                    DruItemType::Track, DruItemType::Via)
                    : base_need;
            const double need_tt =
                (CheckTrack && it.l == c.l && c.pol_pair)
                    ? c.self->pair_routed_clearance(c.net, it.net, eff_l, qpt, qpt, base_need,
                                                    DruItemType::Track, DruItemType::Track)
                    : base_need;
            const double need_vv =
                (IsVia && c.pol_pair)
                    ? c.self->pair_routed_clearance(c.net, it.net, eff_l, qpt, qpt, base_need,
                                                    DruItemType::Via, DruItemType::Via)
                    : base_need;
            const double need_vt =
                (IsVia && c.pol_pair)
                    ? c.self->pair_routed_clearance(c.net, it.net, eff_l, qpt, qpt, base_need,
                                                    DruItemType::Via, DruItemType::Track)
                    : base_need;
            if (c.fast) {
                double thr = 0.0;
                if constexpr (CheckTrack) {
                    thr = std::max(thr, exact_thr(c.hw + it.qvd_half, need_tv, c.extra_margin, c.eps));
                    if (it.qdrill > 0.0)
                        thr = std::max(thr, exact_thr(c.hw + it.qdrill * 0.5, c.hole_c, c.extra_margin, c.eps));
                    if (it.l == c.l) thr = std::max(thr, exact_thr(c.hw + it.qhw, need_tt, c.extra_margin, c.eps));
                }
                if constexpr (IsVia) {
                    thr = std::max(thr, exact_thr(c.vd_half + it.qvd_half, need_vv, c.extra_margin, c.eps));
                    if (c.vdrill > 0.0)
                        thr = std::max(thr, exact_thr(c.vdrill * 0.5 + it.qvd_half, c.hole_c, c.extra_margin, c.eps));
                    if (it.qdrill > 0.0)
                        thr = std::max(thr, exact_thr(it.qdrill * 0.5 + c.vd_half, c.hole_c, c.extra_margin, c.eps));
                    if (c.vdrill > 0.0 && it.qdrill > 0.0)
                        thr = std::max(thr, exact_thr((c.vdrill + it.qdrill) * 0.5, hole_gap, c.extra_margin, c.eps));
                    thr = std::max(thr, exact_thr(c.vd_half + it.qhw, need_vt, c.extra_margin, c.eps));
                    if (c.vdrill > 0.0)
                        thr = std::max(thr, exact_thr(c.vdrill * 0.5 + it.qhw, c.hole_c, c.extra_margin, c.eps));
                }
                const int cls = classify_d2(d2, thr, c.inv_g);
                if (cls < 0) return false;
                if (cls > 0) return true;
            }
            const double d = len2(it.x - c.x, it.y - c.y) * c.g;
            auto tn = [&](double radii, double need) {
                return d <= radii + need + c.extra_margin + c.eps || d - radii <= kZeroGap;
            };
            if constexpr (CheckTrack) {
                if (tn(c.hw + it.qvd_half, need_tv)) return true;
                if (it.qdrill > 0.0 && tn(c.hw + it.qdrill * 0.5, c.hole_c)) return true;
                if (it.l == c.l && tn(c.hw + it.qhw, need_tt)) return true;
            }
            if constexpr (IsVia) {
                if (tn(c.vd_half + it.qvd_half, need_vv)) return true;
                if (c.vdrill > 0.0 && tn(c.vdrill * 0.5 + it.qvd_half, c.hole_c)) return true;
                if (it.qdrill > 0.0 && tn(it.qdrill * 0.5 + c.vd_half, c.hole_c)) return true;
                if (c.vdrill > 0.0 && it.qdrill > 0.0 && tn((c.vdrill + it.qdrill) * 0.5, hole_gap)) return true;
                if (tn(c.vd_half + it.qhw, need_vt)) return true;
                if (c.vdrill > 0.0 && tn(c.vdrill * 0.5 + it.qhw, c.hole_c)) return true;
            }
            return false;
        };
        if (simd.scan_via_grid(exact_via_bits_.data(), bx0, bx1, by0, by1, exact_bw_, exact_bx_,
                               exact_via_buckets_.data(), vq, on_via, &vcb))
            return true;
    }

    const int l0 = IsVia ? 0 : l;
    const int l1 = IsVia ? (nl_ - 1) : l;

    // 2. Default-class tracks (SoA ExactDefBucket, tight default radius, SIMD pure-integer hot path).
    {
        const double def_hw = w_def_ * 0.5;
        const double def_need = std::max(p.c, c_def_);
        const double thr_other = exact_def_max_um(p, 0.0, IsVia, false, extra_margin);
        const double thr_same = exact_def_max_um(p, hw, IsVia, CheckTrack, extra_margin);
        const double max_um = std::max(thr_other, thr_same);
        const int r_def = std::min(detail::ceil_to_cell(max_um * inv_g) + 2, exact_reach_cells_ + 1);
        const int bx0 = std::max(0, x - r_def) >> sh, bx1 = std::min(nx_ - 1, x + r_def) >> sh;
        const int by0 = std::max(0, y - r_def) >> sh, by1 = std::min(ny_ - 1, y + r_def) >> sh;
        const IntBounds b_other = make_int_bounds(thr_other, inv_g, allow_fast);
        const IntBounds b_same = (thr_same == thr_other) ? b_other : make_int_bounds(thr_same, inv_g, allow_fast);
        for (int ll = l0; ll <= l1; ++ll) {
            const auto& longs = exact_long_tracks_[static_cast<std::size_t>(ll)];
            if (!longs.empty()) {
                for (const ExactLongTrack& it : longs) {
                    if (!match_net(it.net)) continue;
                    const Vec2 du{static_cast<double>(it.x - x) * g_, static_cast<double>(it.y - y) * g_};
                    const Vec2 dv{static_cast<double>(it.x2 - x) * g_, static_cast<double>(it.y2 - y) * g_};
                    const double d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
                    const Vec2 qpt = center(x, y);
                    const double base_c = std::max(p.c, it.qc);
                    if constexpr (CheckTrack) {
                        const double need_tt =
                            pair_routed_clearance(net, it.net, ll, qpt, qpt, base_c, DruItemType::Track, DruItemType::Track);
                        if (ll == l && too_near(d, hw + it.qhw, need_tt)) return true;
                    }
                    if constexpr (IsVia) {
                        const double need_vt =
                            pair_routed_clearance(net, it.net, ll, qpt, qpt, base_c, DruItemType::Via, DruItemType::Track);
                        if (too_near(d, vd_half + it.qhw, need_vt)) return true;
                        if (vdrill > 0.0 && too_near(d, vdrill * 0.5 + it.qhw, opt_.hole_clearance_um)) return true;
                    }
                }
            }
            const IntBounds& b = (CheckTrack && ll == l) ? b_same : b_other;
            const std::size_t lbuck = static_cast<std::size_t>(ll) * exact_layer_buckets_;
            const uint64_t* lbits = exact_def_bits_.data() + static_cast<std::size_t>(ll) * exact_layer_words_;
            const auto dq = exact_simd::make_def_vertex_query(match_net_id, SingleOther, ov_slot, x, y, b.fast,
                                                              b.hi_box_d2, b.lo_pt_d2, b.hi_d2_twice, b.lo_d2_twice);
            struct DefCb {
                const exact_simd::ExactDefBucket* buckets;
                double hw, def_hw, def_need, vd_half, vdrill, extra_margin, eps, g, hole_c;
                int l, ll, x, y;
            } dcb{exact_def_buckets_.data() + lbuck, hw, def_hw, def_need, vd_half, vdrill, extra_margin, eps, g_,
                  opt_.hole_clearance_um, l, ll, x, y};
            auto on_def_fb = +[](void* raw, std::size_t bi, uint32_t i) -> bool {
                const auto& c = *static_cast<const DefCb*>(raw);
                const auto it = c.buckets[bi].at(i);
                double d;
                if (it.flags & kExactSeg) {
                    const Vec2 du{static_cast<double>(it.x - c.x) * c.g, static_cast<double>(it.y - c.y) * c.g};
                    const Vec2 dv{static_cast<double>(it.x + it.dx - c.x) * c.g,
                                  static_cast<double>(it.y + it.dy - c.y) * c.g};
                    d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
                } else {
                    d = len2(it.x - c.x, it.y - c.y) * c.g;
                }
                auto tn = [&](double radii, double need) {
                    return d <= radii + need + c.extra_margin + c.eps || d - radii <= kZeroGap;
                };
                if constexpr (CheckTrack) {
                    if (c.ll == c.l && tn(c.hw + c.def_hw, c.def_need)) return true;
                }
                if constexpr (IsVia) {
                    if (tn(c.vd_half + c.def_hw, c.def_need)) return true;
                    if (c.vdrill > 0.0 && tn(c.vdrill * 0.5 + c.def_hw, c.hole_c)) return true;
                }
                return false;
            };
            if (simd.scan_def_vertex_grid(lbits, bx0, bx1, by0, by1, exact_bw_, exact_bx_,
                                          exact_def_buckets_.data() + lbuck, dq, on_def_fb, &dcb))
                return true;
        }
    }

    // 3. Non-default (wide / high-clearance) tracks: completely skipped on single-class boards.
    if (exact_wide_count_ > 0) {
        const double max_um = exact_wide_max_um(p, hw, IsVia, CheckTrack, extra_margin);
        const int r_wide = std::min(detail::ceil_to_cell(max_um * inv_g) + 2, exact_reach_cells_ + 1);
        const int bx0 = std::max(0, x - r_wide) >> sh, bx1 = std::min(nx_ - 1, x + r_wide) >> sh;
        const int by0 = std::max(0, y - r_wide) >> sh, by1 = std::min(ny_ - 1, y + r_wide) >> sh;
        const IntBounds max_b = make_int_bounds(max_um, inv_g, allow_fast);
        const auto wq = exact_simd::make_track_box_query(match_net_id, SingleOther, ov_slot, x, y, 0, 0, 0, 0,
                                                         max_b.fast, max_b.hi_box_d2);
        for (int ll = l0; ll <= l1; ++ll) {
            const std::size_t lbuck = static_cast<std::size_t>(ll) * exact_layer_buckets_;
            const uint64_t* lbits = exact_wide_bits_.data() + static_cast<std::size_t>(ll) * exact_layer_words_;
            struct WideCb {
                const exact_simd::ExactWideBucket* buckets;
                const NetPlan* p;
                const GridRouter* self;
                double hw, vd_half, vdrill, extra_margin, eps, inv_g, g, hole_c;
                int net, l, ll, x, y;
                bool fast, pol_pair;
            } wcb{exact_wide_buckets_.data() + lbuck, &p, this, hw, vd_half, vdrill, extra_margin, eps, inv_g, g_,
                  opt_.hole_clearance_um, net, l, ll, x, y, max_b.fast,
                  policy_.keep_away_hard_active || policy_.dru_active};
            auto on_wide = +[](void* raw, std::size_t bi, uint32_t i, int64_t box_d2) -> bool {
                const auto& c = *static_cast<const WideCb*>(raw);
                const auto it = c.buckets[bi].at(i);
                const int64_t ax = static_cast<int64_t>(it.x) - c.x;
                const int64_t ay = static_cast<int64_t>(it.y) - c.y;
                const double base_need = std::max(c.p->c, it.qc);
                const Vec2 qpt = c.self->center(c.x, c.y);
                const double need_tt =
                    (CheckTrack && c.ll == c.l && c.pol_pair)
                        ? c.self->pair_routed_clearance(c.net, it.net, c.ll, qpt, qpt, base_need,
                                                        DruItemType::Track, DruItemType::Track)
                        : base_need;
                const double need_vt =
                    (IsVia && c.pol_pair)
                        ? c.self->pair_routed_clearance(c.net, it.net, c.ll, qpt, qpt, base_need,
                                                        DruItemType::Via, DruItemType::Track)
                        : base_need;
                if (c.fast) {
                    double thr = 0.0;
                    if constexpr (CheckTrack) {
                        if (c.ll == c.l) thr = std::max(thr, exact_thr(c.hw + it.qhw, need_tt, c.extra_margin, c.eps));
                    }
                    if constexpr (IsVia) {
                        thr = std::max(thr, exact_thr(c.vd_half + it.qhw, need_vt, c.extra_margin, c.eps));
                        if (c.vdrill > 0.0)
                            thr = std::max(thr, exact_thr(c.vdrill * 0.5 + it.qhw, c.hole_c, c.extra_margin, c.eps));
                    }
                    const IntBounds ib = make_int_bounds(thr, c.inv_g, true);
                    if (ib.fast) {
                        if (box_d2 > ib.hi_box_d2) return false;
                        if (ax * ax + ay * ay < ib.lo_pt_d2) return true;
                        const int64_t d2_twice = exact_simd::unit_pt_seg_d2_twice(ax, ay, it.dx, it.dy);
                        if (d2_twice > ib.hi_d2_twice) return false;
                        if (d2_twice < ib.lo_d2_twice) return true;
                    }
                }
                double d;
                if (it.flags & kExactSeg) {
                    const Vec2 du{static_cast<double>(it.x - c.x) * c.g, static_cast<double>(it.y - c.y) * c.g};
                    const Vec2 dv{static_cast<double>(it.x + it.dx - c.x) * c.g,
                                  static_cast<double>(it.y + it.dy - c.y) * c.g};
                    d = dist_point_segment(Vec2{0.0, 0.0}, du, dv);
                } else {
                    d = len2(it.x - c.x, it.y - c.y) * c.g;
                }
                auto tn = [&](double radii, double need) {
                    return d <= radii + need + c.extra_margin + c.eps || d - radii <= kZeroGap;
                };
                if constexpr (CheckTrack) {
                    if (c.ll == c.l && tn(c.hw + it.qhw, need_tt)) return true;
                }
                if constexpr (IsVia) {
                    if (tn(c.vd_half + it.qhw, need_vt)) return true;
                    if (c.vdrill > 0.0 && tn(c.vdrill * 0.5 + it.qhw, c.hole_c)) return true;
                }
                return false;
            };
            if (simd.scan_wide_grid(lbits, bx0, bx1, by0, by1, exact_bw_, exact_bx_,
                                    exact_wide_buckets_.data() + lbuck, wq, on_wide, &wcb))
                return true;
        }
    }
    // 4. Wide-clearance peers (e.g. HV isolation > base_max_pair_c_): O(1) net_box_ reject per peer.
    if (static_cast<std::size_t>(net) < has_wide_peer_.size() && has_wide_peer_[static_cast<std::size_t>(net)]) {
        for (int other : wide_peers_[static_cast<std::size_t>(net)]) {
            if constexpr (SingleOther) {
                if (other != only_other) continue;
            }
            if constexpr (HasOv) {
                if (ov->has_net(other)) continue;
            }
            const std::size_t oi = static_cast<std::size_t>(other);
            if (!net_stamped_[oi] || wide_net_exact_items_[oi].empty()) continue;
            if (exact_items_vertex_conflict(net, l, x, y, width, IsVia, CheckTrack, extra_margin, other,
                                            wide_net_exact_items_[oi], net_box_[oi].data(),
                                            partial_vias_active_ ? &states_[oi] : nullptr))
                return true;
        }
    }
    return false;
}

bool GridRouter::net_exact_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                                    double extra_margin, int other, const Ctx* cx) const {
    if (cx && cx->ov && cx->ov->has_net(other)) {
        const int32_t s = cx->ov->slot[static_cast<std::size_t>(other)];
        return ov_net_exact_conflict(net, l, x, y, width, is_via, check_track, extra_margin,
                                     cx->ov->nets[static_cast<std::size_t>(s)]);
    }
    if (is_via) {
        if (check_track)
            return vertex_exact_conflict_core<true, true, true, false>(net, l, x, y, width, extra_margin, other, nullptr);
        return vertex_exact_conflict_core<true, true, false, false>(net, l, x, y, width, extra_margin, other, nullptr);
    }
    if (check_track)
        return vertex_exact_conflict_core<true, false, true, false>(net, l, x, y, width, extra_margin, other, nullptr);
    return false;
}

bool GridRouter::vertex_exact_conflict(int net, int l, int x, int y, double width, bool is_via, bool check_track,
                                       double extra_margin, const Ctx* cx) const {
    if (!cx || !cx->ov || cx->ov->nets.empty()) {
        if (is_via) {
            if (check_track)
                return vertex_exact_conflict_core<false, true, true, false>(net, l, x, y, width, extra_margin, -1, nullptr);
            return vertex_exact_conflict_core<false, true, false, false>(net, l, x, y, width, extra_margin, -1, nullptr);
        }
        if (check_track)
            return vertex_exact_conflict_core<false, false, true, false>(net, l, x, y, width, extra_margin, -1, nullptr);
        return false;
    }
    const RepairOverlay* ov = cx->ov;
    for (const auto& entry : ov->nets)
        if (ov_net_exact_conflict(net, l, x, y, width, is_via, check_track, extra_margin, entry)) return true;
    if (is_via) {
        if (check_track)
            return vertex_exact_conflict_core<false, true, true, true>(net, l, x, y, width, extra_margin, -1, ov);
        return vertex_exact_conflict_core<false, true, false, true>(net, l, x, y, width, extra_margin, -1, ov);
    }
    if (check_track)
        return vertex_exact_conflict_core<false, false, true, true>(net, l, x, y, width, extra_margin, -1, ov);
    return false;
}

template <bool SingleOther, bool HasOv, bool Probe>
bool GridRouter::segment_exact_conflict_core(int net, int l, int x0, int y0, int x1, int y1, double width,
                                             int only_other, const RepairOverlay* ov) const {
    if constexpr (!HasOv) (void)ov;
    // A diagnostic width can exceed the widest class on the board.
    const int reach_limit = Probe ? std::max(nx_, ny_) : exact_reach_cells_ + 1;
    const int min_x = std::min(x0, x1), max_x = std::max(x0, x1);
    const int min_y = std::min(y0, y1), max_y = std::max(y0, y1);
    if constexpr (SingleOther) {
        const std::size_t oi = static_cast<std::size_t>(only_other);
        if (only_other == net || !net_stamped_[oi] || !net_has_exact_items(oi)) return false;
        const int r = pair_exact_reach_cells(net, only_other);
        const int qbx[4] = {min_x - r, min_y - r, max_x + r, max_y + r};
        if (!boxes_overlap(net_box_[oi].data(), qbx)) return false;
    }
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double hw = width * 0.5;
    const double eps = 1e-9 * g_;
    const double inv_g = 1.0 / g_;
    const int sh = exact_shift_;
    const Vec2 seg_b{static_cast<double>(x1 - x0) * g_, static_cast<double>(y1 - y0) * g_};
    const int64_t sdx = static_cast<int64_t>(x1 - x0), sdy = static_cast<int64_t>(y1 - y0);
    const bool unit_query = (std::abs(x1 - x0) <= 1 && std::abs(y1 - y0) <= 1) && g_ > 1e-6;
    const int64_t qx0 = sdx < 0 ? sdx : 0, qx1 = sdx > 0 ? sdx : 0;
    const int64_t qy0 = sdy < 0 ? sdy : 0, qy1 = sdy > 0 ? sdy : 0;
    auto too_near = [&](double d, double radii, double need) {
        return d <= radii + need + eps || d - radii <= kZeroGap;
    };
    auto match_net = [&](int32_t item_net) -> bool {
        if constexpr (SingleOther) return item_net == only_other;
        else if constexpr (HasOv) return item_net != net && !ov->has_net(item_net);
        else return item_net != net;
    };

    const std::size_t lbuck = static_cast<std::size_t>(l) * exact_layer_buckets_;
    const std::size_t lword = static_cast<std::size_t>(l) * exact_layer_words_;

    // 1. Rare long tracks on layer `l`.
    const auto& longs = exact_long_tracks_[static_cast<std::size_t>(l)];
    if (!longs.empty()) {
        for (const ExactLongTrack& it : longs) {
            if (!match_net(it.net)) continue;
            const Vec2 du{static_cast<double>(it.x - x0) * g_, static_cast<double>(it.y - y0) * g_};
            const Vec2 dv{static_cast<double>(it.x2 - x0) * g_, static_cast<double>(it.y2 - y0) * g_};
            const double d = dist_segment_segment(Vec2{0.0, 0.0}, seg_b, du, dv);
            const double need_c =
                pair_routed_clearance(net, it.net, l, center(x0, y0), center(x1, y1), std::max(p.c, it.qc));
            if (too_near(d, hw + it.qhw, need_c)) return true;
        }
    }

    const exact_simd::ExactCopperOps& simd = exact_simd::exact_copper_ops();
    const int32_t match_net_id = SingleOther ? static_cast<int32_t>(only_other) : static_cast<int32_t>(net);
    const int32_t* ov_slot = HasOv ? ov->slot.data() : nullptr;

    // 2. Default-class tracks on layer `l` (SoA ExactDefBucket, SIMD pure-integer hot path).
    {
        const double def_hw = w_def_ * 0.5;
        const double def_need = std::max(p.c, c_def_);
        const double thr = exact_thr(hw + def_hw, def_need, 0.0, eps);
        const int r_def = std::min(detail::ceil_to_cell(thr * inv_g) + 2, reach_limit);
        const int bx0 = std::max(0, min_x - r_def) >> sh, bx1 = std::min(nx_ - 1, max_x + r_def) >> sh;
        const int by0 = std::max(0, min_y - r_def) >> sh, by1 = std::min(ny_ - 1, max_y + r_def) >> sh;
        const IntBounds b = make_int_bounds(thr, inv_g, unit_query);
        const auto dq = exact_simd::make_def_segment_query(match_net_id, SingleOther, ov_slot, x0, y0,
                                                           static_cast<int32_t>(sdx), static_cast<int32_t>(sdy), b.fast,
                                                           b.hi_box_d2, b.lo_pt_d2, b.hi_d2_twice, b.lo_d2_twice);
        struct SegDefCb {
            const exact_simd::ExactDefBucket* buckets;
            Vec2 seg_b;
            double hw, def_hw, def_need, eps, g;
            int x0, y0;
        } dcb{exact_def_buckets_.data() + lbuck, seg_b, hw, def_hw, def_need, eps, g_, x0, y0};
        auto on_def_fb = +[](void* raw, std::size_t bi, uint32_t i) -> bool {
            const auto& c = *static_cast<const SegDefCb*>(raw);
            const auto it = c.buckets[bi].at(i);
            const Vec2 du{static_cast<double>(it.x - c.x0) * c.g, static_cast<double>(it.y - c.y0) * c.g};
            double d;
            if (it.flags & kExactSeg) {
                const Vec2 dv{static_cast<double>(it.x + it.dx - c.x0) * c.g,
                              static_cast<double>(it.y + it.dy - c.y0) * c.g};
                d = dist_segment_segment(Vec2{0.0, 0.0}, c.seg_b, du, dv);
            } else {
                d = dist_point_segment(du, Vec2{0.0, 0.0}, c.seg_b);
            }
            const double radii = c.hw + c.def_hw;
            return d <= radii + c.def_need + c.eps || d - radii <= kZeroGap;
        };
        if (simd.scan_def_segment_grid(exact_def_bits_.data() + lword, bx0, bx1, by0, by1, exact_bw_, exact_bx_,
                                       exact_def_buckets_.data() + lbuck, dq, on_def_fb, &dcb))
            return true;
    }

    // 3. Non-default (wide / high-clearance) tracks on layer `l`.
    if (exact_wide_count_ > 0) {
        const double max_um = exact_wide_max_um(p, hw, /*is_via=*/false, /*check_track=*/true, 0.0);
        const int r_wide = std::min(detail::ceil_to_cell(max_um * inv_g) + 2, reach_limit);
        const int bx0 = std::max(0, min_x - r_wide) >> sh, bx1 = std::min(nx_ - 1, max_x + r_wide) >> sh;
        const int by0 = std::max(0, min_y - r_wide) >> sh, by1 = std::min(ny_ - 1, max_y + r_wide) >> sh;
        const IntBounds max_b = make_int_bounds(max_um, inv_g, unit_query);
        const auto wq = exact_simd::make_track_box_query(match_net_id, SingleOther, ov_slot, x0, y0,
                                                         static_cast<int32_t>(qx0), static_cast<int32_t>(qx1),
                                                         static_cast<int32_t>(qy0), static_cast<int32_t>(qy1),
                                                         max_b.fast, max_b.hi_box_d2);
        struct SegWideCb {
            const exact_simd::ExactWideBucket* buckets;
            const NetPlan* p;
            const GridRouter* self;
            Vec2 seg_b;
            double hw, eps, inv_g, g;
            int64_t sdx, sdy;
            int net, l, x0, y0, x1, y1;
            bool fast, pol_pair;
        } wcb{exact_wide_buckets_.data() + lbuck, &p, this, seg_b, hw, eps, inv_g, g_, sdx, sdy, net, l, x0, y0, x1,
              y1, max_b.fast, policy_.keep_away_hard_active || policy_.dru_active};
        auto on_wide = +[](void* raw, std::size_t bi, uint32_t i, int64_t box_d2) -> bool {
            const auto& c = *static_cast<const SegWideCb*>(raw);
            const auto it = c.buckets[bi].at(i);
            const int64_t ax = static_cast<int64_t>(it.x) - c.x0;
            const int64_t ay = static_cast<int64_t>(it.y) - c.y0;
            const double base_need = std::max(c.p->c, it.qc);
            const double need_c =
                c.pol_pair ? c.self->pair_routed_clearance(c.net, it.net, c.l, c.self->center(c.x0, c.y0),
                                                           c.self->center(c.x1, c.y1), base_need)
                           : base_need;
            if (c.fast) {
                const double thr = exact_thr(c.hw + it.qhw, need_c, 0.0, c.eps);
                const IntBounds ib = make_int_bounds(thr, c.inv_g, true);
                if (ib.fast) {
                    if (box_d2 > ib.hi_box_d2) return false;
                    if (ax * ax + ay * ay < ib.lo_pt_d2) return true;
                    if (box_d2 > 0) {
                        const int64_t d2_twice = exact_simd::unit_seg_seg_d2_twice(c.sdx, c.sdy, ax, ay, it.dx, it.dy);
                        if (d2_twice > ib.hi_d2_twice) return false;
                        if (d2_twice < ib.lo_d2_twice) return true;
                    }
                }
            }
            const Vec2 du{static_cast<double>(it.x - c.x0) * c.g, static_cast<double>(it.y - c.y0) * c.g};
            double d;
            if (it.flags & kExactSeg) {
                const Vec2 dv{static_cast<double>(it.x + it.dx - c.x0) * c.g,
                              static_cast<double>(it.y + it.dy - c.y0) * c.g};
                d = dist_segment_segment(Vec2{0.0, 0.0}, c.seg_b, du, dv);
            } else {
                d = dist_point_segment(du, Vec2{0.0, 0.0}, c.seg_b);
            }
            const double radii = c.hw + it.qhw;
            return d <= radii + need_c + c.eps || d - radii <= kZeroGap;
        };
        if (simd.scan_wide_grid(exact_wide_bits_.data() + lword, bx0, bx1, by0, by1, exact_bw_, exact_bx_,
                                exact_wide_buckets_.data() + lbuck, wq, on_wide, &wcb))
            return true;
    }

    // 4. Stamped through vias (2D grid with L1-resident bitmap + SIMD SoA filter).
    {
        const double max_um = exact_via_max_um(p, hw, /*is_via=*/false, /*check_track=*/true, 0.0);
        const int r_via = std::min(detail::ceil_to_cell(max_um * inv_g) + 1, reach_limit);
        const int bx0 = std::max(0, min_x - r_via) >> sh, bx1 = std::min(nx_ - 1, max_x + r_via) >> sh;
        const int by0 = std::max(0, min_y - r_via) >> sh, by1 = std::min(ny_ - 1, max_y + r_via) >> sh;
        const IntBounds max_b = make_int_bounds(max_um, inv_g, unit_query);
        const auto vq = exact_simd::make_via_box_query(match_net_id, SingleOther, ov_slot, x0, y0,
                                                       static_cast<int32_t>(qx0), static_cast<int32_t>(qx1),
                                                       static_cast<int32_t>(qy0), static_cast<int32_t>(qy1),
                                                       max_b.fast, max_b.hi_box_d2);
        struct SegViaCb {
            const exact_simd::ExactViaBucket* buckets;
            const NetPlan* p;
            const GridRouter* self;
            Vec2 seg_b;
            double hw, eps, inv_g, g, hole_c;
            int64_t sdx, sdy;
            int net, l, x0, y0, x1, y1;
            bool fast, pol_pair;
        } vcb{exact_via_buckets_.data(), &p, this, seg_b, hw, eps, inv_g, g_, opt_.hole_clearance_um, sdx, sdy, net, l,
              x0, y0, x1, y1, max_b.fast, policy_.keep_away_hard_active || policy_.dru_active};
        auto on_via = +[](void* raw, std::size_t bi, uint32_t i, int64_t) -> bool {
            const auto& c = *static_cast<const SegViaCb*>(raw);
            const auto it = c.buckets[bi].at(i);
            const int64_t ax = static_cast<int64_t>(it.x) - c.x0;
            const int64_t ay = static_cast<int64_t>(it.y) - c.y0;
            const double base_need = std::max(c.p->c, it.qc);
            const Vec2 pa = c.self->center(c.x0, c.y0), pb = c.self->center(c.x1, c.y1);
            const double need_tv =
                c.pol_pair ? c.self->pair_routed_clearance(c.net, it.net, c.l, pa, pb, base_need,
                                                           DruItemType::Track, DruItemType::Via)
                           : base_need;
            const double need_tt =
                (it.l == c.l && c.pol_pair)
                    ? c.self->pair_routed_clearance(c.net, it.net, c.l, pa, pb, base_need,
                                                    DruItemType::Track, DruItemType::Track)
                    : base_need;
            if (c.fast) {
                double thr = exact_thr(c.hw + it.qvd_half, need_tv, 0.0, c.eps);
                if (it.qdrill > 0.0) thr = std::max(thr, exact_thr(c.hw + it.qdrill * 0.5, c.hole_c, 0.0, c.eps));
                if (it.l == c.l) thr = std::max(thr, exact_thr(c.hw + it.qhw, need_tt, 0.0, c.eps));
                const int64_t d2_twice = exact_simd::unit_pt_seg_d2_twice(-ax, -ay, c.sdx, c.sdy);
                const int cls = classify_d2_twice(d2_twice, thr, c.inv_g);
                if (cls < 0) return false;
                if (cls > 0) return true;
            }
            const Vec2 du{static_cast<double>(it.x - c.x0) * c.g, static_cast<double>(it.y - c.y0) * c.g};
            const double d = dist_point_segment(du, Vec2{0.0, 0.0}, c.seg_b);
            auto tn = [&](double radii, double need) { return d <= radii + need + c.eps || d - radii <= kZeroGap; };
            if (tn(c.hw + it.qvd_half, need_tv)) return true;
            if (it.qdrill > 0.0 && tn(c.hw + it.qdrill * 0.5, c.hole_c)) return true;
            if (it.l == c.l && tn(c.hw + it.qhw, need_tt)) return true;
            return false;
        };
        if (simd.scan_via_grid(exact_via_bits_.data(), bx0, bx1, by0, by1, exact_bw_, exact_bx_,
                               exact_via_buckets_.data(), vq, on_via, &vcb))
            return true;
    }
    if (partial_vias_active_ &&
        partial_exact_vias_seg_conflict(net, l, x0, y0, x1, y1, width, SingleOther ? only_other : -1,
                                        HasOv ? ov : nullptr))
        return true;
    // 5. Wide-clearance peers (e.g. HV isolation > base_max_pair_c_): O(1) net_box_ reject per peer.
    if (static_cast<std::size_t>(net) < has_wide_peer_.size() && has_wide_peer_[static_cast<std::size_t>(net)]) {
        for (int other : wide_peers_[static_cast<std::size_t>(net)]) {
            if constexpr (SingleOther) {
                if (other != only_other) continue;
            }
            if constexpr (HasOv) {
                if (ov->has_net(other)) continue;
            }
            const std::size_t oi = static_cast<std::size_t>(other);
            if (!net_stamped_[oi] || wide_net_exact_items_[oi].empty()) continue;
            if (exact_items_segment_conflict(net, l, x0, y0, x1, y1, width, other, wide_net_exact_items_[oi],
                                             net_box_[oi].data(), partial_vias_active_ ? &states_[oi] : nullptr))
                return true;
        }
    }
    return false;
}

bool GridRouter::segment_exact_conflict_with(int net, int l, int x0, int y0, int x1, int y1, double width,
                                             int other, const Ctx* cx) const {
    if (cx && cx->ov && cx->ov->has_net(other)) {
        const int32_t s = cx->ov->slot[static_cast<std::size_t>(other)];
        return ov_segment_exact_conflict_with(net, l, x0, y0, x1, y1, width, cx->ov->nets[static_cast<std::size_t>(s)]);
    }
    return segment_exact_conflict_core<true, false>(net, l, x0, y0, x1, y1, width, other, nullptr);
}

bool GridRouter::segment_exact_conflict(int net, int l, int x0, int y0, int x1, int y1, double width,
                                        const Ctx* cx) const {
    if (!cx || !cx->ov || cx->ov->nets.empty())
        return segment_exact_conflict_core<false, false>(net, l, x0, y0, x1, y1, width, -1, nullptr);
    const RepairOverlay* ov = cx->ov;
    for (const auto& entry : ov->nets)
        if (ov_segment_exact_conflict_with(net, l, x0, y0, x1, y1, width, entry)) return true;
    return segment_exact_conflict_core<false, true>(net, l, x0, y0, x1, y1, width, -1, ov);
}

int GridRouter::via_exact_occ(int net, int x, int y, const Ctx* cx) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    if (p.via < 0) return 0;
    const std::size_t cell = static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x);
    const bool ctx_mod = cx && (cx->own_stamp_on || cx->ov);
    auto site_occ = [&](std::size_t cc) -> int { return ctx_mod ? site_occ_exact_ctx(*cx, cc) : static_cast<int>(site_occ_[cc]); };
    if (!p.via_padded) {
        const int occ = site_occ(cell);
        if (occ == 0) return 0;
        if (p.via_dia >= w_def_ - 1e-9) return occ;
        return vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, cx) ? occ : 0;
    }
    const ViaClass& vc = via_classes_[static_cast<std::size_t>(p.via_class)];
    const bool interior = x >= vc.r && y >= vc.r && x < nx_ - vc.r && y < ny_ - vc.r;
    int m = 0;
    for (const auto& sp : via_spans(vc)) {
        const int yy = y + sp.dy;
        if (!interior && (yy < 0 || yy >= ny_)) continue;
        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
        const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
        for (int xx = x0; xx <= x1; ++xx) m = std::max(m, site_occ(rbase + static_cast<std::size_t>(xx)));
    }
    if (m == 0) return 0;
    if (p.via_dia >= w_def_ - 1e-9 && site_occ(cell) > 0) return m;
    return vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, cx) ? m : 0;
}

bool GridRouter::conn_forward_clean(int net, const Conn& c) const {
    const std::size_t sz = c.nodes.size();
    for (std::size_t k = 0; k < sz; ++k) {
        if (vertex_conflict(net, c, k)) return false;
        if (k + 1 < sz) {
            int l0, x0, y0, l1, x1, y1;
            decode(c.nodes[k], l0, x0, y0);
            decode(c.nodes[k + 1], l1, x1, y1);
            const bool check_seg = (l0 == l1) && ((x0 != x1 && y0 != y1) || policy_.dru_active || policy_.net_has_hard_keep_away(net));
            if (check_seg) {
                const bool seg_nar = c.narrow[k] || c.narrow[k + 1];
                if (segment_exact_conflict(net, l0, x0, y0, x1, y1, net_layer_width(net, l0, seg_nar))) return false;
            }
        }
    }
    return true;
}

bool GridRouter::vertex_conflict(int net, const Conn& c, std::size_t k, const Ctx* cx) const {
    const NetPlan& p = plans_[net];
    const int n = c.nodes[k];
    const int l = node_l(n), x = node_x(n), y = node_y(n);
    const bool is_via = k + 1 < c.nodes.size() && node_l(c.nodes[k + 1]) != l;
    if (partial_vias_active_ && is_via) return partial_vertex_conflict(net, c, k, cx);
    const bool narrow = c.narrow[k];
    const bool track_padded = narrow ? !p.neck_exact_edges : !p.exact_edges;
    const bool ov = cx && cx->ov;
    const int n_occ = ov ? cell_occ_exact_ctx(*cx, static_cast<std::size_t>(n)) : static_cast<int>(count_[n]);
    if (n_occ > 1) return true;
    const std::size_t cell = static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x);
    const int s_occ = ov ? site_occ_exact_ctx(*cx, cell) : static_cast<int>(site_occ_[cell]);
    if (is_via && p.via_dia >= w_def_ - 1e-9 && s_occ > 1) return true;
    bool padded_hit = false;
    if (track_padded) {
        const DiskSpans& disk = disk_of(narrow ? p.neck_disk : p.track_disk);
        const int occ = ov ? occupancy_exact_ctx(*cx, l, x, y, disk) : occupancy_exact(l, x, y, disk);
        if (occ > 1) padded_hit = true;
    }
    if (!padded_hit && is_via) {
        if (p.via_padded) {
            const ViaClass& vc = via_classes_[static_cast<std::size_t>(p.via_class)];
            const bool interior = x >= vc.r && y >= vc.r && x < nx_ - vc.r && y < ny_ - vc.r;
            const uint16_t* base = site_occ_.data();
            for (const auto& sp : via_spans(vc)) {
                const int yy = y + sp.dy;
                if (!interior && (yy < 0 || yy >= ny_)) continue;
                const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
                const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
                const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
                const uint16_t* row = base + rbase;
                for (int xx = x0; xx <= x1; ++xx) {
                    const int v = ov ? site_occ_exact_ctx(*cx, rbase + static_cast<std::size_t>(xx)) : static_cast<int>(row[xx]);
                    if (v > 1) {
                        padded_hit = true;
                        break;
                    }
                }
                if (padded_hit) break;
            }
        } else if (s_occ > 1) {
            padded_hit = true;
        }
    }
    if (!padded_hit) {
        if (policy_.dru_active || policy_.net_has_hard_keep_away(net)) {
            return vertex_exact_conflict(net, l, x, y, net_layer_width(net, l, narrow), is_via, /*check_track=*/true,
                                         0.0, cx);
        }
        if (is_via && extra_via_hole_check()) {
            return vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, cx);
        }
        return false;
    }
    // Plan item 40: confirm padded-disk rim hits against exact routed copper geometry so legal
    // tracks in the +2m disk pad do not trigger false reverse conflicts.
    return vertex_exact_conflict(net, l, x, y, net_layer_width(net, l, narrow), is_via, /*check_track=*/true, 0.0, cx);
}

int GridRouter::conflicts_in(int net, const int bx[4], const Ctx* cx) const {
    if (cx && cx->ov) {
        ++cx->ov->conflict_calls;
        int bad = 0;
        for (const auto& c : state_of(cx, net).conns)
            for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                const int x = node_x(c.nodes[k]), y = node_y(c.nodes[k]);
                if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3] && vertex_conflict(net, c, k, cx)) ++bad;
            }
        return bad;
    }
    Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
    int bad = 0;
    for (const auto& c : states_[net].conns)
        for (std::size_t k = 0; k < c.nodes.size(); ++k) {
            const int x = node_x(c.nodes[k]), y = node_y(c.nodes[k]);
            if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3] && vertex_conflict(net, c, k)) ++bad;
        }
    return bad;
}

Box GridRouter::net_window(int net) const {
    Box b;
    for (const auto& t : plans_[net].terms)
        for (int n : t) b.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
    if (b.empty()) return b;
    double span = std::max(b.x1 - b.x0, b.y1 - b.y0);
    double reach = std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_;
    if (policy_.keep_away_active) {
        const double ka_r =
            std::max(policy_.net_max_hard_ka[static_cast<std::size_t>(net)],
                     policy_.net_max_soft_dist[static_cast<std::size_t>(net)]) /
            g_;
        reach = std::max(reach, ka_r);
    }
    Box w = b.inflated(std::max(30.0, 0.5 * span) + reach + 2);
    // Widen net_window only for parallel batch overlap checks and batch_clip (its only two callers;
    // route_connection computes its own per-connection window and detailed fallback from pad/tree
    // boxes, so a detouring global corridor never enlarges the detailed fallback window).
    if (global_on_ && cf_ > 0 && static_cast<std::size_t>(net) < net_to_global_.size()) {
        const int gi = net_to_global_[static_cast<std::size_t>(net)];
        if (gi >= 0) {
            const detail::GlobalNetRoute* gr = global_router_.route_of(static_cast<std::size_t>(gi));
            if (gr && gr->bx1 >= gr->bx0) {
                const int gx0 = std::max(0, (gr->bx0 - kGlobalCorridorR) * cf_);
                const int gy0 = std::max(0, (gr->by0 - kGlobalCorridorR) * cf_);
                const int gx1 = std::min(nx_ - 1, (gr->bx1 + kGlobalCorridorR + 1) * cf_ - 1);
                const int gy1 = std::min(ny_ - 1, (gr->by1 + kGlobalCorridorR + 1) * cf_ - 1);
                const double pad = reach + 2.0;
                w.add(Vec2{static_cast<double>(gx0) - pad, static_cast<double>(gy0) - pad});
                w.add(Vec2{static_cast<double>(gx1) + pad, static_cast<double>(gy1) + pad});
            }
        }
    }
    return w;
}

void GridRouter::plan_bus_and_guides(RouteResult& res, std::vector<int>& order) {
    bus_plan_ = {};
    net_bus_ref_.assign(plans_.size(), {-1, -1});
    net_guide_.assign(plans_.size(), nullptr);
    res.bus_clusters_planned = 0;
    res.bus_nets_guided = 0;
    res.guide_polylines_applied = 0;
    res.bus_stub_layer_swaps = 0;

    if (opt_.bus_corridors || opt_.bus_lane_order_override_active) {
        bus_plan_ = cluster_buses(b_, opt_.bus_options);
        std::vector<int> sig_layers;
        for (int l = 0; l < nl_; ++l) {
            if (!b_.layers[static_cast<std::size_t>(l)].power) sig_layers.push_back(l);
        }
        if (sig_layers.empty()) {
            for (int l = 0; l < nl_; ++l) sig_layers.push_back(l);
        }
        for (std::size_t ci = 0; ci < bus_plan_.clusters.size(); ++ci) {
            BusCluster& cl = bus_plan_.clusters[ci];
            if (opt_.bus_corridors && opt_.bus_optimize_stub_layers && sig_layers.size() >= 2) {
                optimize_bus_stub_layers(cl, sig_layers);
                res.bus_stub_layer_swaps += static_cast<int>(cl.stub_layer_swaps.size());
            }
            int routable_in_cluster = 0;
            for (std::size_t mi = 0; mi < cl.members.size(); ++mi) {
                const int nid = cl.members[mi].net_id;
                if (nid >= 0 && static_cast<std::size_t>(nid) < plans_.size() &&
                    plans_[static_cast<std::size_t>(nid)].routable &&
                    !plans_[static_cast<std::size_t>(nid)].fanout) {
                    net_bus_ref_[static_cast<std::size_t>(nid)] = {static_cast<int>(ci), static_cast<int>(mi)};
                    ++routable_in_cluster;
                }
            }
            if (routable_in_cluster > 0) {
                ++res.bus_clusters_planned;
                res.bus_nets_guided += routable_in_cluster;
            }
        }
        if (res.bus_clusters_planned > 0 && opt_.bus_corridors) {
            note(res, "bus corridors: planned " + std::to_string(res.bus_clusters_planned) + " cluster(s), " +
                          std::to_string(res.bus_nets_guided) + " guided net(s), " +
                          std::to_string(res.bus_stub_layer_swaps) + " stub layer swap(s)");
        }
    }

    if (!opt_.guide_polylines.empty()) {
        auto is_bus_tag = [](const std::string& tag) {
            if (tag.size() < 4) return false;
            return (tag[0] == 'b' || tag[0] == 'B') && (tag[1] == 'u' || tag[1] == 'U') &&
                   (tag[2] == 's' || tag[2] == 'S') && tag[3] == ':';
        };
        const double match_tol = std::max(3000.0, opt_.bus_options.endpoint_radius_um);
        for (const auto& gp : opt_.guide_polylines) {
            if (gp.pts_um.size() < 2) continue;
            bool matched_any = false;
            if (!gp.matched_net.empty()) {
                if (is_bus_tag(gp.tag)) {
                    for (int n : order) {
                        const std::size_t un = static_cast<std::size_t>(n);
                        if (plans_[un].fanout || net_guide_[un] != nullptr) continue;
                        if (glob_match(gp.matched_net, b_.nets[un].name, false)) {
                            net_guide_[un] = &gp;
                            matched_any = true;
                        }
                    }
                } else {
                    for (int n : order) {
                        const std::size_t un = static_cast<std::size_t>(n);
                        if (plans_[un].fanout || net_guide_[un] != nullptr) continue;
                        if (b_.nets[un].name == gp.matched_net) {
                            net_guide_[un] = &gp;
                            matched_any = true;
                            break;
                        }
                    }
                    if (!matched_any) {
                        for (int n : order) {
                            const std::size_t un = static_cast<std::size_t>(n);
                            if (plans_[un].fanout || net_guide_[un] != nullptr) continue;
                            if (glob_match(gp.matched_net, b_.nets[un].name, false)) {
                                net_guide_[un] = &gp;
                                matched_any = true;
                                break;
                            }
                        }
                    }
                }
            } else if (!gp.closed) {
                int best_net = -1;
                double best_score = std::numeric_limits<double>::infinity();
                for (int n : order) {
                    const std::size_t un = static_cast<std::size_t>(n);
                    if (plans_[un].fanout || net_guide_[un] != nullptr) continue;
                    const auto& npads = b_.nets[un].pads;
                    if (npads.size() < 2) continue;
                    for (std::size_t i = 0; i < npads.size(); ++i) {
                        if (plans_[un].off(i)) continue;
                        const Vec2 pi = b_.pads[static_cast<std::size_t>(npads[i])].pos;
                        for (std::size_t j = i + 1; j < npads.size(); ++j) {
                            if (plans_[un].off(j)) continue;
                            const Vec2 pj = b_.pads[static_cast<std::size_t>(npads[j])].pos;
                            const double df = norm(gp.pts_um.front() - pi) + norm(gp.pts_um.back() - pj);
                            if (norm(gp.pts_um.front() - pi) <= match_tol && norm(gp.pts_um.back() - pj) <= match_tol &&
                                df < best_score) {
                                best_score = df;
                                best_net = n;
                            }
                            const double dr = norm(gp.pts_um.front() - pj) + norm(gp.pts_um.back() - pi);
                            if (norm(gp.pts_um.front() - pj) <= match_tol && norm(gp.pts_um.back() - pi) <= match_tol &&
                                dr < best_score) {
                                best_score = dr;
                                best_net = n;
                            }
                        }
                    }
                }
                if (best_net >= 0) {
                    net_guide_[static_cast<std::size_t>(best_net)] = &gp;
                    matched_any = true;
                }
            }
            if (matched_any) ++res.guide_polylines_applied;
        }
        if (res.guide_polylines_applied > 0) {
            note(res, "guide polylines: applied " + std::to_string(res.guide_polylines_applied) + " guide(s)");
        }
    }

    // Apply deterministic pass-1 priority ordering: explicit override first, else middle-out bus order.
    if (!opt_.bus_net_order_override.empty()) {
        std::vector<uint8_t> in_order(plans_.size(), 0);
        for (int n : order) in_order[static_cast<std::size_t>(n)] = 1;
        std::vector<uint8_t> placed(plans_.size(), 0);
        std::vector<int> reordered;
        reordered.reserve(order.size());
        for (int n : opt_.bus_net_order_override) {
            if (n >= 0 && static_cast<std::size_t>(n) < plans_.size() && in_order[static_cast<std::size_t>(n)] &&
                !placed[static_cast<std::size_t>(n)]) {
                placed[static_cast<std::size_t>(n)] = 1;
                reordered.push_back(n);
            }
        }
        for (int n : order) {
            if (!placed[static_cast<std::size_t>(n)]) reordered.push_back(n);
        }
        order.swap(reordered);
    } else if ((opt_.bus_corridors || opt_.bus_lane_order_override_active) && !bus_plan_.clusters.empty()) {
        std::vector<uint8_t> in_order(plans_.size(), 0);
        for (int n : order) in_order[static_cast<std::size_t>(n)] = 1;
        std::vector<uint8_t> placed(plans_.size(), 0);
        std::vector<int> reordered;
        reordered.reserve(order.size());
        for (const auto& cl : bus_plan_.clusters) {
            const std::vector<std::size_t> lane_order =
                opt_.bus_lane_order_override_active ? compute_bus_lane_order(cl, opt_.bus_lane_order)
                                                    : cl.middle_out_order;
            for (std::size_t mi : lane_order) {
                if (mi >= cl.members.size()) continue;
                const int nid = cl.members[mi].net_id;
                if (nid >= 0 && static_cast<std::size_t>(nid) < plans_.size() &&
                    in_order[static_cast<std::size_t>(nid)] && !placed[static_cast<std::size_t>(nid)]) {
                    placed[static_cast<std::size_t>(nid)] = 1;
                    reordered.push_back(nid);
                }
            }
        }
        for (int n : order) {
            if (!placed[static_cast<std::size_t>(n)]) reordered.push_back(n);
        }
        order.swap(reordered);
    }
    // Route switching aggressor nets before quiet sense nets so sense branches see
    // finalized switching copper deterministically across thread counts.
    if (policy_.sense_quiet_active) {
        std::stable_partition(order.begin(), order.end(), [&](int n) {
            return policy_.is_quiet_aggressor(n) && !policy_.is_sense_tap_net(n) && !policy_.net_has_quiet_rules(n);
        });
    }
}

void GridRouter::run_global_route(const std::vector<int>& order) {
    if (!global_router_.ready() || cf_ <= 0 || out_of_time()) return;
    const auto t0 = std::chrono::steady_clock::now();
    const bool any_guidance = opt_.bus_corridors || !opt_.guide_polylines.empty();
    if (any_guidance) {
        global_graph_.origin_x = origin_.x;
        global_graph_.origin_y = origin_.y;
        global_graph_.fine_g = g_;
        global_router_.init(global_graph_);
    }
    auto pick_open_layer = [&](int cx, int cy, int pref) -> int {
        const int pl = std::clamp(pref, 0, nl_ - 1);
        auto layer_open = [&](int l) {
            const std::size_t ni = global_graph_.nidx(l, cx, cy);
            if (cx + 1 < cnx_ && global_graph_.cap_x[ni] >= 0.0f) return true;
            if (cx > 0 && global_graph_.cap_x[global_graph_.nidx(l, cx - 1, cy)] >= 0.0f) return true;
            if (cy + 1 < cny_ && global_graph_.cap_y[ni] >= 0.0f) return true;
            if (cy > 0 && global_graph_.cap_y[global_graph_.nidx(l, cx, cy - 1)] >= 0.0f) return true;
            return false;
        };
        if (layer_open(pl)) return pl;
        for (int l = 0; l < nl_; ++l) {
            if (layer_open(l)) return l;
        }
        return pl;
    };
    global_inputs_.clear();
    net_to_global_.assign(plans_.size(), -1);
    const double track_pitch = std::max(1.0, w_def_ + c_def_);
    double via_pitch_def = track_pitch;
    if (!b_.vias.empty()) {
        double best = 1e300;
        for (const auto& v : b_.vias) {
            const double vp = std::max(v.diameter + c_def_, v.drill > 0 ? v.drill + opt_.hole_gap(false) : 0.0);
            if (vp > 0 && vp < best) best = vp;
        }
        if (best < 1e299) via_pitch_def = best;
    }

    std::vector<int> g_order;
    g_order.reserve(order.size());
    for (int net : order) {
        const NetPlan& p = plans_[static_cast<std::size_t>(net)];
        if (!p.routable || p.fanout) continue;
        const Net& bn = b_.nets[static_cast<std::size_t>(net)];
        const std::size_t np = p.terms.size();
        if (np < 2) continue;

        detail::GlobalNetInput in;
        in.net_id = net;
        in.track_demand = std::max(1.0f, static_cast<float>((p.w + p.c) / track_pitch));
        in.allow_via = net_can_via(net) && nl_ > 1;
        in.via_demand = 1.0f;
        if (p.via >= 0 && static_cast<std::size_t>(p.via) < b_.vias.size()) {
            const auto& vd = b_.vias[static_cast<std::size_t>(p.via)];
            const double vp = std::max(vd.diameter + p.c, vd.drill > 0 ? vd.drill + opt_.hole_gap(false) : 0.0);
            const double ratio = (vp * vp) / std::max(1.0, via_pitch_def * via_pitch_def);
            in.via_demand = std::clamp(static_cast<float>(ratio), 1.0f, 16.0f);
        }
        in.pad_cells.resize(np);
        in.pad_pos.resize(np);
        for (std::size_t k = 0; k < np; ++k) {
            const Pad& pad = b_.pads[bn.pads[k]];
            in.pad_pos[k] = {pad.pos.x, pad.pos.y};
            auto& dst = in.pad_cells[k];
            for (int n : p.terms[k]) {
                int l, x, y;
                decode(n, l, x, y);
                dst.push_back(static_cast<int>(global_graph_.nidx(l, x / cf_, y / cf_)));
            }
            std::sort(dst.begin(), dst.end());
            dst.erase(std::unique(dst.begin(), dst.end()), dst.end());
        }
        if (p.group.size() == np) {
            in.pad_rep.resize(np, -1);
            for (std::size_t k = 0; k < np; ++k)
                if (p.group[k] >= 0) in.pad_rep[k] = p.rep[k];
        }
        if (any_guidance) {
            const std::size_t un = static_cast<std::size_t>(net);
            const GuidePolyline* gp = (un < net_guide_.size()) ? net_guide_[un] : nullptr;
            const auto bus_ref = (un < net_bus_ref_.size()) ? net_bus_ref_[un] : std::pair<int, int>{-1, -1};
            if (bus_ref.first >= 0 && static_cast<std::size_t>(bus_ref.first) < bus_plan_.clusters.size()) {
                const BusCluster& cl = bus_plan_.clusters[static_cast<std::size_t>(bus_ref.first)];
                if (bus_ref.second >= 0 && static_cast<std::size_t>(bus_ref.second) < cl.members.size()) {
                    const BusMember& mem = cl.members[static_cast<std::size_t>(bus_ref.second)];
                    in.bus_cluster = &cl;
                    in.bus_member_index = bus_ref.second;
                    in.bus_attraction = opt_.bus_attraction;
                    in.preferred_layer = std::clamp(mem.assigned_layer, 0, nl_ - 1);
                }
            }
            if (gp != nullptr && gp->pts_um.size() >= 2) {
                in.guide = gp;
                in.guide_opt = opt_.guide_options;
                // Identify the pad pair closest to the guide's start and end points.
                int pad_a = -1, pad_b = -1;
                double best_pair = std::numeric_limits<double>::infinity();
                for (std::size_t ka = 0; ka < np; ++ka) {
                    if (in.pad_cells[ka].empty()) continue;
                    const Vec2 pa{in.pad_pos[ka].first, in.pad_pos[ka].second};
                    for (std::size_t kb = 0; kb < np; ++kb) {
                        if (kb == ka || in.pad_cells[kb].empty()) continue;
                        const Vec2 pb{in.pad_pos[kb].first, in.pad_pos[kb].second};
                        const double d = norm(pa - gp->pts_um.front()) + norm(pb - gp->pts_um.back());
                        if (d < best_pair) {
                            best_pair = d;
                            pad_a = static_cast<int>(ka);
                            pad_b = static_cast<int>(kb);
                        }
                    }
                }
                if (pad_a >= 0 && pad_b >= 0) {
                    const int cl_cells = cnx_ * cny_;
                    const int pref_l =
                        (in.preferred_layer >= 0)
                            ? in.preferred_layer
                            : (!in.pad_cells[static_cast<std::size_t>(pad_a)].empty()
                                   ? std::clamp(in.pad_cells[static_cast<std::size_t>(pad_a)][0] / std::max(1, cl_cells),
                                                0, nl_ - 1)
                                   : 0);
                    const double step_um = std::max(global_graph_.cell_um, 500.0);
                    const std::vector<Vec2> sampled = sample_guide_waypoints(*gp, step_um);
                    detail::GlobalWaypointConn wc;
                    wc.pad_a = pad_a;
                    wc.pad_b = pad_b;
                    for (const Vec2& pt : sampled) {
                        const int px = std::clamp(to_cx(pt.x) / cf_, 0, cnx_ - 1);
                        const int py = std::clamp(to_cy(pt.y) / cf_, 0, cny_ - 1);
                        const int pl = pick_open_layer(px, py, pref_l);
                        const int node = static_cast<int>(global_graph_.nidx(pl, px, py));
                        if (wc.portal_cells.empty() || wc.portal_cells.back() != node) wc.portal_cells.push_back(node);
                    }
                    if (!wc.portal_cells.empty()) in.waypoint_conns.push_back(std::move(wc));
                }
            } else if (in.bus_cluster != nullptr && in.bus_member_index >= 0) {
                const BusMember& mem = in.bus_cluster->members[static_cast<std::size_t>(in.bus_member_index)];
                if (mem.lane_waypoints_um.size() >= 2) {
                    int pad_a = -1, pad_b = -1;
                    double best_a = std::numeric_limits<double>::infinity();
                    double best_b = std::numeric_limits<double>::infinity();
                    for (std::size_t k = 0; k < np; ++k) {
                        if (in.pad_cells[k].empty()) continue;
                        const Vec2 pk{in.pad_pos[k].first, in.pad_pos[k].second};
                        const double da = norm(pk - mem.start_pad.pos_um);
                        if (da < best_a) {
                            best_a = da;
                            pad_a = static_cast<int>(k);
                        }
                        const double db = norm(pk - mem.end_pad.pos_um);
                        if (db < best_b) {
                            best_b = db;
                            pad_b = static_cast<int>(k);
                        }
                    }
                    if (pad_a >= 0 && pad_b >= 0 && pad_a != pad_b) {
                        const int pref_l = std::clamp(mem.assigned_layer, 0, nl_ - 1);
                        detail::GlobalWaypointConn wc;
                        wc.pad_a = pad_a;
                        wc.pad_b = pad_b;
                        // Emit interior lane waypoints (skipping exact pad endpoints so pad cells join cleanly).
                        const std::size_t begin_k = mem.lane_waypoints_um.size() > 2 ? 1 : 0;
                        const std::size_t end_k =
                            mem.lane_waypoints_um.size() > 2 ? (mem.lane_waypoints_um.size() - 1) : mem.lane_waypoints_um.size();
                        for (std::size_t k = begin_k; k < end_k; ++k) {
                            const Vec2& pt = mem.lane_waypoints_um[k];
                            const int px = std::clamp(to_cx(pt.x) / cf_, 0, cnx_ - 1);
                            const int py = std::clamp(to_cy(pt.y) / cf_, 0, cny_ - 1);
                            const int pl = pick_open_layer(px, py, pref_l);
                            const int node = static_cast<int>(global_graph_.nidx(pl, px, py));
                            if (wc.portal_cells.empty() || wc.portal_cells.back() != node) wc.portal_cells.push_back(node);
                        }
                        if (!wc.portal_cells.empty()) in.waypoint_conns.push_back(std::move(wc));
                    }
                }
            }
        }
        const int gi = static_cast<int>(global_inputs_.size());
        global_inputs_.push_back(std::move(in));
        net_to_global_[static_cast<std::size_t>(net)] = gi;
        g_order.push_back(gi);
    }

    // A forced seam waypoint changes congestion for unrelated nets. Keep the coarse
    // paths and their replans unchanged. Use the portals for open connections only.
    if (opt_.rnd_decompose) {
        ensure_rnd_decomp();
        phase_open_.rnd_regions = rnd_decomp_.tree.leaf_count;
        phase_open_.rnd_portals_placed = static_cast<int>(rnd_decomp_.portals.size());
    }
    const long long gexp = global_router_.route_all(global_inputs_, g_order, 10, [this]() { return out_of_time(); });
    global_congested_ = global_router_.congested_cells();
    ctx_[0].coarse_expansions += gexp;
    global_expansions_ += gexp;
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    global_seconds_ += secs;
    std::ostringstream ss;
    ss << "global route: " << global_nodes_ << " coarse nodes, " << g_order.size() << " nets, " << gexp
       << " coarse exp, overflow " << global_router_.total_overflow() << " (" << secs << " s)";
    log(ss.str());
}

void GridRouter::replan_global(const std::vector<int>& order, const std::vector<int>& conflicting) {
    if (!global_router_.ready() || cf_ <= 0 || conflicting.empty() || out_of_time()) return;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<uint8_t> is_conf(plans_.size(), 0);
    std::vector<int> replan_idx;
    replan_idx.reserve(conflicting.size());
    for (int net : conflicting) {
        if (static_cast<std::size_t>(net) >= net_to_global_.size()) continue;
        is_conf[static_cast<std::size_t>(net)] = 1;
        const int gi = net_to_global_[static_cast<std::size_t>(net)];
        if (gi >= 0) replan_idx.push_back(gi);
    }
    if (replan_idx.empty()) return;

    const std::size_t n = global_graph_.node_count();
    const std::size_t p = global_graph_.plane_cells();
    std::vector<float> base_x(n, 0.0f), base_y(n, 0.0f), base_v(p, 0.0f);
    for (int net : order) {
        if (is_conf[static_cast<std::size_t>(net)]) continue;
        const int gi = net_to_global_[static_cast<std::size_t>(net)];
        if (gi < 0) continue;
        const auto& st = states_[static_cast<std::size_t>(net)];
        if (st.conns.empty()) continue;
        const float td = global_inputs_[static_cast<std::size_t>(gi)].track_demand;
        const float vd = global_inputs_[static_cast<std::size_t>(gi)].via_demand;
        for (const auto& c : st.conns) {
            for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k) {
                int lu, xu, yu, lv, xv, yv;
                decode(c.nodes[k], lu, xu, yu);
                decode(c.nodes[k + 1], lv, xv, yv);
                const int Xu = xu / cf_, Yu = yu / cf_;
                if (lu != lv) {
                    base_v[global_graph_.cidx(Xu, Yu)] += vd;
                    continue;
                }
                const int Xv = xv / cf_, Yv = yv / cf_;
                // A 45-degree fine step across a coarse corner updates both crossed boundaries,
                // conservatively over-counting corner crossings slightly in the safe direction.
                if (Xu != Xv) base_x[global_graph_.nidx(lu, std::min(Xu, Xv), Yu)] += td;
                if (Yu != Yv) base_y[global_graph_.nidx(lu, Xv, std::min(Yu, Yv))] += td;
            }
        }
    }

    const long long gexp =
        global_router_.replan(global_inputs_, replan_idx, base_x, base_y, base_v, 4, [this]() { return out_of_time(); });
    global_congested_ = global_router_.congested_cells();
    ctx_[0].coarse_expansions += gexp;
    global_expansions_ += gexp;
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    global_seconds_ += secs;
    std::ostringstream ss;
    ss << "global replan: " << replan_idx.size() << " conflicting nets, " << gexp << " coarse exp, overflow "
       << global_router_.total_overflow() << " (" << secs << " s)";
    log(ss.str());
}

void GridRouter::route_batch_net(Ctx& cx, const std::vector<int>& batch, std::size_t k) {
    if (k < batch_seeds_.size() && batch_seeds_[k].ok)
        route_net_from(cx, batch[k], batch_seeds_[k].conns, batch_seeds_[k].pads);
    else
        route_net(cx, batch[k]);
}

bool GridRouter::net_inside_clip(int net) const {
    int clip[4];
    batch_clip(net, clip);
    for (const auto& c : states_[net].conns)
        for (int n : c.nodes) {
            const int x = node_x(n), y = node_y(n);
            if (x < clip[0] || y < clip[1] || x > clip[2] || y > clip[3]) return false;
        }
    return true;
}

std::size_t GridRouter::snapshot_group() const {
    if (opt_.snapshot_batch <= 0 || hard_) return 0;  // sharing passes only
    std::size_t g = static_cast<std::size_t>(opt_.snapshot_batch);
    if (opt_.snapshot_halve_every > 0) g >>= std::min(30, pass_index_ / opt_.snapshot_halve_every);
    return std::max<std::size_t>(1, g);
}

Box GridRouter::route_box(int net) const {
    Box b;
    const auto& nb = net_box_[static_cast<std::size_t>(net)];
    if (nb[2] >= nb[0] && nb[3] >= nb[1]) {
        b.add(Vec2{static_cast<double>(nb[0]), static_cast<double>(nb[1])});
        b.add(Vec2{static_cast<double>(nb[2]), static_cast<double>(nb[3])});
    } else {
        for (const auto& t : plans_[net].terms)
            for (int n : t) b.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
    }
    if (b.empty()) return b;
    const double reach = std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_;
    return b.inflated(reach + opt_.snapshot_apart);
}

bool GridRouter::form_batch(const std::vector<int>& todo, std::vector<char>& taken, std::size_t& first, PassBatch& b) const {
    const std::size_t snapshot = snapshot_group();
    const bool apart = snapshot && opt_.snapshot_apart >= 0;
    const std::size_t kBatch = snapshot ? snapshot : static_cast<std::size_t>(std::max(1, opt_.batch_size));
    constexpr std::size_t kLookahead = 256;
    b.nets.clear(), b.boxes.clear(), b.orders.clear();
    if (first >= todo.size()) return false;
    std::vector<Box> tests;  // per entry, what the next candidate is tested against
    std::size_t scanned = 0;
    for (std::size_t k = first; k < todo.size() && b.nets.size() < kBatch && scanned < kLookahead; ++k) {
        if (taken[k]) continue;
        ++scanned;
        Box w = net_window(todo[k]);
        // What must not overlap inside a group: the windows (the default), nothing (a
        // snapshot group takes the next nets as they come), or the boxes of the routes
        // the nets hold (snapshot_apart).
        const Box test = apart ? route_box(todo[k]) : w;
        bool clear = true;
        if (!snapshot || apart) {
            for (const auto& o : tests)
                if (!(test.x1 < o.x0 || test.x0 > o.x1 || test.y1 < o.y0 || test.y0 > o.y1)) {
                    clear = false;
                    break;
                }
        }
        if (clear && (policy_.keep_away_active || policy_.sense_quiet_active)) {
            for (int bn : b.nets) {
                if (policy_.are_keep_away_partners(todo[k], bn) || policy_.are_sense_quiet_partners(todo[k], bn)) {
                    clear = false;
                    break;
                }
            }
        }
        if (clear && (opt_.bus_corridors || opt_.bus_serial_pass0) && pass_index_ == 0 && !net_bus_ref_.empty()) {
            const int cid = net_bus_ref_[static_cast<std::size_t>(todo[k])].first;
            if (cid >= 0) {
                for (int existing : b.nets) {
                    if (net_bus_ref_[static_cast<std::size_t>(existing)].first == cid) {
                        clear = false;
                        break;
                    }
                }
            }
        }
        if (!clear) continue;
        taken[k] = 1;
        b.nets.push_back(todo[k]);
        b.boxes.push_back(w);
        tests.push_back(test);
        b.orders.push_back(static_cast<int>(k));
    }
    while (first < todo.size() && taken[first]) ++first;
    return true;
}

std::vector<std::vector<int>> GridRouter::soft_keep_away_groups(const std::vector<int>& nets) const {
    std::vector<std::vector<int>> groups;
    if (nets.empty()) return groups;
    if (!policy_.keep_away_soft_active && !policy_.sense_quiet_active) {
        groups.push_back(nets);
        return groups;
    }
    std::vector<int> ordered = nets;
    if (policy_.sense_quiet_active) {
        std::stable_partition(ordered.begin(), ordered.end(), [&](int n) {
            return policy_.is_quiet_aggressor(n) && !policy_.is_sense_tap_net(n) && !policy_.net_has_quiet_rules(n);
        });
    }
    std::vector<int> group_of(states_.size(), -1);
    std::vector<char> barred;  // per group: it holds a partner of the net being placed
    for (int n : ordered) {
        barred.assign(groups.size(), 0);
        if (policy_.net_has_soft_keep_away(n)) {
            // The edges soft_keep_away_penalty follows to another net's NetState.
            for (const auto& edge : policy_.keep_away_adj[static_cast<std::size_t>(n)]) {
                if (edge.soft_dist_um <= 0.0 || edge.soft_penalty <= 0.0) continue;
                const int og = group_of[static_cast<std::size_t>(edge.other)];
                if (og >= 0) barred[static_cast<std::size_t>(og)] = 1;
            }
        }
        if (policy_.sense_quiet_active && static_cast<std::size_t>(n) < policy_.sense_quiet_adj.size()) {
            for (int other : policy_.sense_quiet_adj[static_cast<std::size_t>(n)]) {
                const int og = group_of[static_cast<std::size_t>(other)];
                if (og >= 0) barred[static_cast<std::size_t>(og)] = 1;
            }
        }
        std::size_t at = 0;
        while (at < groups.size() && barred[at]) ++at;
        if (at == groups.size()) groups.emplace_back();
        groups[at].push_back(n);
        group_of[static_cast<std::size_t>(n)] = static_cast<int>(at);
    }
    return groups;
}

void GridRouter::profile_batch_net(const PassBatch& b, std::size_t k, int batch_index, long long expansions,
                                   long long solo_expansions, bool solo, const std::array<int, 4>& read,
                                   const std::array<int, 4>& old_box) {
    const int net = b.nets[k];
    NetTask t;
    t.order = b.orders[k];
    t.net = net;
    t.batch = batch_index;
    t.window[0] = b.boxes[k].x0, t.window[1] = b.boxes[k].y0, t.window[2] = b.boxes[k].x1, t.window[3] = b.boxes[k].y1;
    t.expansions = expansions;
    t.solo_expansions = solo_expansions;
    t.solo = solo;
    t.inside = !t.solo && net_inside_clip(net);
    t.complete = states_[net].routed >= states_[net].connections;
    const auto grown = [&](std::array<int, 4> bx, int by, int out[4]) {
        if (bx[2] < bx[0]) return;
        out[0] = std::max(0, bx[0] - by), out[1] = std::max(0, bx[1] - by);
        out[2] = std::min(nx_ - 1, bx[2] + by), out[3] = std::min(ny_ - 1, bx[3] + by);
    };
    const int stamp_reach = detail::ceil_to_cell(std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_);
    grown(read, search_read_reach(), t.read);
    grown(old_box, stamp_reach, t.route_old);
    grown(states_[net].conns.empty() ? std::array<int, 4>{0, 0, -1, -1} : box_of(net), stamp_reach, t.route_new);
    phase_open_.nets.push_back(t);
}

bool GridRouter::pass_is_free(const std::vector<int>& todo, bool partial) const {
    // What a net's searches read of the other nets is their occupancy, and a search weighs it
    // by pres_: at 0 (the first pass) it reads none of it. The history is only written between
    // passes. So no net of such a pass can see another's route, and the pass's nets may all be
    // routed side by side with the result of routing them batch after batch.
    //
    // Left to the ordinary pass: no-sharing passes; passes that keep clean connections; the
    // experiment's groups (snapshot_apart forms them from routes the pass itself lays); a pass
    // that starts with copper to rip up, which the ordinary pass does batch by batch; and a
    // run guided by the global router (plan item 11), with which this has not been checked.
    if (!opt_.first_pass_at_once || partial || hard_ || pres_ != 0.0f || snapshot_group() != 0 || global_on_ ||
        policy_.keep_away_active)
        return false;
    for (int n : todo)
        if (!states_[n].conns.empty()) return false;
    return true;
}

void GridRouter::route_pass_at_once(const std::vector<int>& todo) {
    // The batches the ordinary pass would form. They depend on the nets' windows alone (the
    // pads), so they can all be formed before anything is routed.
    std::vector<PassBatch> batches;
    std::vector<std::array<std::size_t, 2>> entry;  // every net of the pass: its batch, its place in it
    {
        std::vector<char> taken(todo.size(), 0);
        std::size_t first = 0;
        PassBatch b;
        while (form_batch(todo, taken, first, b)) {
            for (std::size_t k = 0; k < b.nets.size(); ++k) entry.push_back({batches.size(), k});
            batches.push_back(b);
        }
    }
    // One run of the pool over every net. A net is routed as its batch would have routed it:
    // clipped to its window when the batch holds several nets, unclipped when it is alone.
    // No search is looked up in the shared search tables or added to them here: the ordinary
    // pass does both with the maps as the batches before the net's left them, which are not
    // stamped yet. Every worker keeps what that needs (Ctx::keys_later) for the loop below.
    std::vector<long long> expansions(entry.size(), 0);
    std::vector<std::array<int, 4>> read(entry.size(), {0, 0, -1, -1});
    std::vector<char> deferred(entry.size(), 0), started(entry.size(), 0);
    std::vector<int> net_of(entry.size(), 0);
    for (std::size_t i = 0; i < entry.size(); ++i) net_of[i] = batches[entry[i][0]].nets[entry[i][1]];
    if (ai_trace_) trace_dispatch(net_of, {}, false);
    if (opt_.wave_occupancy_bound) build_wave_classes(net_of);
    batch_seeds_.clear();  // no clean seeds in a free pass (route_batch_net)
    auto* const wave = opt_.profile_nets ? phase_open_.waves.emplace_back(entry.size()).data() : nullptr;
    auto one = [&](Ctx& cx, std::size_t i) {
        const int net = net_of[i];
        const bool clip = batches[entry[i][0]].nets.size() > 1;
        cx.clipped = clip;
        cx.concurrent = cx.keys_later = true;
        cx.clip_failed = false;
        if (clip) batch_clip(net, cx.clip);
        const long long searches_before = cx.searches + cx.corridor_searches;
        const long long e0 = cx.expansions + cx.coarse_expansions;
        cx.read_box[0] = cx.read_box[1] = 0, cx.read_box[2] = cx.read_box[3] = -1;
        if (pass_corr_prof_) {
            cx.corr_pass_order = batches[entry[i][0]].orders[entry[i][1]];
            cx.corr_attempt_phase = 0;
            cx.corr_seq = 0;
        }
        started[i] = 1;
        route_net(cx, net);
        if (pass_corr_prof_) cx.corr_pass_order = -1;
        expansions[i] = cx.expansions + cx.coarse_expansions - e0;
        if (wave) wave[i] = {net, cx.searches + cx.corridor_searches - searches_before, expansions[i]};
        read[i] = {cx.read_box[0], cx.read_box[1], cx.read_box[2], cx.read_box[3]};
        deferred[i] = cx.clip_failed ? 1 : 0;
        cx.clipped = cx.clip_failed = cx.concurrent = cx.keys_later = false;
    };
    const bool shuffled = opt_.pool_shuffle != 0;
    if (!shuffled && pool_->multi_domain() && entry.size() >= detail::kSpatialMinJobs) {
        auto dec = [&](int u, int& x, int& y) { x = node_x(u), y = node_y(u); };
        detail::run_spatial_wave(
            *pool_, entry.size(), static_cast<double>(nx_), static_cast<double>(ny_),
            [&](std::size_t i) {
                const std::size_t n = static_cast<std::size_t>(net_of[i]);
                return detail::net_spatial_centroid(net_stamped_[n] != 0, net_box_[n], plans_[n].terms, nx_, ny_, dec);
            },
            [&](std::size_t i) { return plans_[static_cast<std::size_t>(net_of[i])].hpwl; },
            [&](std::size_t t, std::size_t i) { one(worker_ctx(t), i); }, [&] { return out_of_time(); });
    } else {
        pool_->run(
            entry.size(), [&](std::size_t t, std::size_t i) { one(worker_ctx(t), i); }, [&] { return out_of_time(); },
            shuffled ? WorkerPool::Deal::FirstWorker : WorkerPool::Deal::Spread,
            shuffled ? opt_.pool_shuffle + 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1) : 0);
    }
    // The pool asks whether time is out before every net and drops the rest once it is. The
    // tasks are dealt across the workers, so the nets left out are not the pass's last ones:
    // a batch can be left with some of its nets routed and some not. Only a net that was
    // started is counted, stamped or reported below.
    for (char c : started) phase_open_.at_once_nets += c ? 1 : 0;

    // The searches the workers asked, by net: a net is routed by one worker, so a stable sort
    // keeps each net's own order, and no order depends on which worker took which net.
    std::vector<Ctx::Asked> asked;
    for (auto& c : ctx_) {
        asked.insert(asked.end(), c.asked_later.begin(), c.asked_later.end());
        c.asked_later.clear();
    }
    std::stable_sort(asked.begin(), asked.end(), [](const Ctx::Asked& a, const Ctx::Asked& b) { return a.net < b.net; });
    // What the ordinary pass does about the search tables for one batch, with the maps as
    // they are now (the batches before it stamped, as when the ordinary pass routes it). A
    // net alone in its batch looks each search up and adds it at once. The nets of a batch of
    // several look theirs up in the tables as the batch found them and among the net's own
    // earlier ones, and all are added after the batch, in net order (commit_search_tables).
    SearchRepeats& rep = ctx_[0].rep;
    auto commit_batch = [&](const PassBatch& b) {
        std::vector<int> sorted = b.nets;
        std::sort(sorted.begin(), sorted.end());
        const bool several = b.nets.size() > 1;
        std::vector<Ctx::Seen> later;
        for (int net : sorted) {
            const std::size_t own = later.size();
            auto it = std::lower_bound(asked.begin(), asked.end(), net, [](const Ctx::Asked& e, int n) { return e.net < n; });
            for (; it != asked.end() && it->net == net; ++it) {
                detail::SearchKey kx, kc;
                key_finish(it->pre, net, it->forbid_on, it->forbid_gen, it->forbid_bars, it->window[0], it->window[1],
                           it->window[2], it->window[3], kx, kc);
                bool sx = seen_exact_.find(kx) != detail::SearchTable::kUnseen;
                bool sc = seen_content_.find(kc) != detail::SearchTable::kUnseen;
                for (std::size_t j = own; j < later.size(); ++j) {
                    sx = sx || later[j].exact == kx;
                    sc = sc || later[j].content == kc;
                }
                count_repeat(rep, sx, sc, it->found, it->expansions);
                if (several) {
                    later.push_back({net, kx, kc, it->found});
                } else {
                    seen_exact_.insert(kx, it->found);
                    seen_content_.insert(kc, it->found);
                }
            }
        }
        for (const auto& e : later) {
            seen_exact_.insert(e.exact, e.found);
            seen_content_.insert(e.content, e.found);
        }
    };

    // Then everything the ordinary pass does on the routing thread, batch by batch and in its
    // order: the tables, the counts, the stamps, and a net that left its window routed again
    // alone and unclipped.
    std::size_t i0 = 0;
    for (std::size_t bi = 0; bi < batches.size(); ++bi) {
        const PassBatch& b = batches[bi];
        const std::size_t n = b.nets.size();
        // The ordinary pass stops forming batches once time is out; a batch none of whose
        // nets was started is one it would not have formed.
        int routed = 0;
        for (std::size_t k = 0; k < n; ++k) routed += started[i0 + k] ? 1 : 0;
        if (routed == 0) {
            i0 += n;
            continue;
        }
        commit_batch(b);
        ++phase_open_.batches;
        phase_open_.batched_nets += routed;
        if (n > 1)
            for (std::size_t k = 0; k < n; ++k) phase_open_.parallel_expansions += expansions[i0 + k];
        for (std::size_t k = 0; k < n; ++k)
            if (started[i0 + k] && !deferred[i0 + k]) stamp_net(b.nets[k], +1);
        std::vector<long long> solo_expansions(n, 0);
        for (std::size_t k = 0; k < n; ++k) {
            if (!deferred[i0 + k]) continue;  // set only for a net that was started
            if (!out_of_time()) {
                ++phase_open_.solo_reroutes;
                Ctx& c0 = worker_ctx(0);
                const long long searches_before = c0.searches + c0.corridor_searches;
                const long long s0 = c0.expansions + c0.coarse_expansions;
                c0.read_box[0] = read[i0 + k][0], c0.read_box[1] = read[i0 + k][1];
                c0.read_box[2] = read[i0 + k][2], c0.read_box[3] = read[i0 + k][3];
                if (pass_corr_prof_) {
                    c0.corr_pass_order = b.orders[k];
                    c0.corr_attempt_phase = 1;
                    c0.corr_seq = 0;
                }
                if (opt_.wave_occupancy_bound) build_wave_classes({b.nets[k]});
                route_net(c0, b.nets[k]);
                if (pass_corr_prof_) c0.corr_pass_order = -1;
                solo_expansions[k] = c0.expansions + c0.coarse_expansions - s0;
                if (wave) {
                    auto& task = wave[i0 + k];
                    task.solo_searches = c0.searches + c0.corridor_searches - searches_before;
                    task.solo_expansions = solo_expansions[k];
                }
                read[i0 + k] = {c0.read_box[0], c0.read_box[1], c0.read_box[2], c0.read_box[3]};
            }
            stamp_net(b.nets[k], +1);
        }
        if (opt_.profile_nets)
            for (std::size_t k = 0; k < n; ++k)
                if (started[i0 + k])
                    profile_batch_net(b, k, static_cast<int>(bi), expansions[i0 + k], solo_expansions[k], deferred[i0 + k] != 0,
                                      read[i0 + k], {0, 0, -1, -1});
        i0 += n;
    }
}

void GridRouter::apply_wide_batch_gpu_mis(const std::vector<int>& wave,
                                          std::vector<NetState>& new_states) {
    struct WaveCandidate {
        int wave_idx = 0;
        int net_id = -1;
        int cand_id = 0;  // 0 = new Jacobi candidate, 1 = prior stamped route
        const NetState* state = nullptr;
    };

    std::vector<WaveCandidate> cands;
    cands.reserve(wave.size() * 2);
    for (std::size_t k = 0; k < wave.size(); ++k) {
        const int net_id = wave[k];
        cands.push_back({static_cast<int>(k), net_id, 0, &new_states[k]});
        if (pass_index_ > 0 && !states_[net_id].conns.empty() && states_[net_id] != new_states[k]) {
            cands.push_back({static_cast<int>(k), net_id, 1, &states_[net_id]});
        }
    }

    if (static_cast<int>(cands.size()) < gpu_mis_stats_.min_candidates_threshold) {
        ++gpu_mis_stats_.waves_below_threshold;
        return;
    }

    const std::int64_t ortho_nm =
        std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(g_ * 1000.0)));
    const std::int64_t diag_nm =
        std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(g_ * 1414.2135623730951)));

    MisConflictGraph graph;
    graph.enforce_one_per_net = true;
    graph.keys.reserve(cands.size());

    std::vector<CandidateMetrics> metrics;
    metrics.reserve(cands.size());

    std::vector<std::pair<int, int>> cell_touches;
    for (std::size_t ci = 0; ci < cands.size(); ++ci) {
        const WaveCandidate& wc = cands[ci];
        const NetState& st = *wc.state;
        const CandidateKey key{wc.net_id, wc.cand_id};
        graph.keys.push_back(key);

        CandidateMetrics cm;
        cm.key = key;
        std::int64_t len_nm = 0;
        std::int64_t vias = 0;
        std::int64_t bends = 0;
        std::int64_t cong_fp = 0;
        std::int64_t hist_fp = 0;

        for (const Conn& conn : st.conns) {
            int prev_dx = 0;
            int prev_dy = 0;
            bool has_dir = false;
            for (std::size_t idx = 0; idx < conn.nodes.size(); ++idx) {
                const int node_id = conn.nodes[idx];
                cell_touches.emplace_back(node_id, static_cast<int>(ci));
                const std::size_t uid = static_cast<std::size_t>(node_id);
                if (uid < count_.size()) {
                    cong_fp += static_cast<std::int64_t>(count_[uid]);
                }
                if (uid < hist_.size()) {
                    hist_fp += static_cast<std::int64_t>(std::llround(static_cast<double>(hist_[uid]) * 100.0));
                }
                if (idx == 0) continue;
                const int prev_node = conn.nodes[idx - 1];
                const int l0 = node_l(prev_node);
                const int l1 = node_l(node_id);
                if (l0 != l1) {
                    ++vias;
                    has_dir = false;
                    continue;
                }
                const int dx = node_x(node_id) - node_x(prev_node);
                const int dy = node_y(node_id) - node_y(prev_node);
                if (dx != 0 || dy != 0) {
                    len_nm += (dx != 0 && dy != 0) ? diag_nm : ortho_nm;
                    const int sdx = (dx > 0) ? 1 : (dx < 0 ? -1 : 0);
                    const int sdy = (dy > 0) ? 1 : (dy < 0 ? -1 : 0);
                    if (has_dir && (sdx != prev_dx || sdy != prev_dy)) {
                        ++bends;
                    }
                    prev_dx = sdx;
                    prev_dy = sdy;
                    has_dir = true;
                }
            }
        }

        constexpr std::int64_t kI32Max = std::numeric_limits<std::int32_t>::max();
        cm.wire_length_nm = len_nm;
        cm.via_count = static_cast<std::int32_t>(std::min(vias, kI32Max));
        cm.bend_count = static_cast<std::int32_t>(std::min(bends, kI32Max));
        cm.congestion_cost_fp = static_cast<std::int32_t>(std::min(cong_fp, kI32Max));
        cm.history_cost_fp = static_cast<std::int32_t>(std::min(hist_fp, kI32Max));
        const std::int64_t routed_bonus =
            static_cast<std::int64_t>(st.routed) * 1000LL +
            ((st.connections > 0 && st.routed >= st.connections) ? 500LL : 0LL);
        cm.priority_bonus_fp = static_cast<std::int32_t>(std::min(routed_bonus, kI32Max));
        metrics.push_back(cm);
    }

    // Each pair of routes that use the same grid node has a conflict.
    std::sort(cell_touches.begin(), cell_touches.end());
    cell_touches.erase(std::unique(cell_touches.begin(), cell_touches.end()), cell_touches.end());

    // Keep each pair once, even if the routes share many nodes.
    std::set<std::pair<int, int>> conflicts;
    std::size_t grp_start = 0;
    while (grp_start < cell_touches.size()) {
        const int cell_id = cell_touches[grp_start].first;
        std::size_t grp_end = grp_start + 1;
        while (grp_end < cell_touches.size() && cell_touches[grp_end].first == cell_id) {
            ++grp_end;
        }
        for (std::size_t a = grp_start; a < grp_end; ++a) {
            const int ca = cell_touches[a].second;
            const int net_a = cands[static_cast<std::size_t>(ca)].net_id;
            for (std::size_t b = a + 1; b < grp_end; ++b) {
                const int cb = cell_touches[b].second;
                if (net_a != cands[static_cast<std::size_t>(cb)].net_id) {
                    conflicts.emplace(ca, cb);
                }
            }
        }
        grp_start = grp_end;
    }

    graph.edges.assign(conflicts.begin(), conflicts.end());
    for (const auto& [eu, ev] : graph.edges) {
        if (metrics[static_cast<std::size_t>(eu)].conflict_degree < std::numeric_limits<std::int32_t>::max()) {
            ++metrics[static_cast<std::size_t>(eu)].conflict_degree;
        }
        if (metrics[static_cast<std::size_t>(ev)].conflict_degree < std::numeric_limits<std::int32_t>::max()) {
            ++metrics[static_cast<std::size_t>(ev)].conflict_degree;
        }
    }

    const FixedPointWeights weights;
    const std::vector<std::int64_t> cpu_baseline = score_candidates_fixed_point(metrics, weights);

    MisOptions mis_opt;
    mis_opt.threads = std::max(1, opt_.threads);
    mis_opt.require_cpu_priority = true;

    GpuBackendDispatchResult dispatch = dispatch_gpu_mis_advisory(
        graph, metrics, weights, mis_opt, AdapterSelectorOptions{}, opt_.gpu_mis_adapters_override);
    gpu_mis_stats_.selected_device = dispatch.device;
    gpu_mis_stats_.hip_dispatched |= dispatch.hip_dispatched;
    gpu_mis_stats_.hip_chunks_dispatched += dispatch.hip_chunks_dispatched;
    if (opt_.gpu_mis_advisory_hook) {
        opt_.gpu_mis_advisory_hook(graph, dispatch.advisory);
    }

    const MisResult mis = select_conflict_mis(graph, cpu_baseline, dispatch.advisory, mis_opt);

    std::vector<int> chosen_cand(wave.size(), -1);
    for (int sel_idx : mis.selected_indices) {
        const WaveCandidate& wc = cands[static_cast<std::size_t>(sel_idx)];
        chosen_cand[static_cast<std::size_t>(wc.wave_idx)] = wc.cand_id;
    }

    for (std::size_t k = 0; k < wave.size(); ++k) {
        const int net_id = wave[k];
        const int picked = chosen_cand[k];
        const NetState& prior = states_[net_id];
        if (picked != 0 && !prior.conns.empty() && prior.routed >= new_states[k].routed) {
            new_states[k] = prior;
            ++gpu_mis_stats_.kept_previous_routes;
        }
    }

    ++gpu_mis_stats_.waves_evaluated;
    gpu_mis_stats_.candidates_evaluated += mis.report.candidate_count;
    gpu_mis_stats_.edges_evaluated += mis.report.edge_count;
    gpu_mis_stats_.chunks_planned += mis.report.chunk_count;
    gpu_mis_stats_.max_chunk_candidates_observed =
        std::max(gpu_mis_stats_.max_chunk_candidates_observed, mis.report.max_chunk_candidates_observed);
    gpu_mis_stats_.max_chunk_edges_observed =
        std::max(gpu_mis_stats_.max_chunk_edges_observed, mis.report.max_chunk_edges_observed);
    gpu_mis_stats_.max_chunk_estimated_ms =
        std::max(gpu_mis_stats_.max_chunk_estimated_ms, mis.report.max_chunk_estimated_ms);
    gpu_mis_stats_.tdr_guard_satisfied =
        gpu_mis_stats_.tdr_guard_satisfied && dispatch.tdr_guard_satisfied && mis.report.tdr_guard_satisfied;
    gpu_mis_stats_.selected_candidates += mis.report.selected_count;
    gpu_mis_stats_.sanitized_non_finite_scores += mis.report.sanitized_non_finite_scores;
    gpu_mis_stats_.advisory_conflicts_rejected += mis.report.advisory_conflicts_rejected;
    gpu_mis_stats_.advisory_invalid_indices_rejected += mis.report.advisory_invalid_indices_rejected;
    if (mis.report.advisory_fallback_used || dispatch.device.cpu_fallback) {
        ++gpu_mis_stats_.advisory_fallbacks;
    }
}

RouteSite GridRouter::live_site(int node) const {
    const auto p = center(node_x(node), node_y(node));
    return {std::llround(p.x * 1000), std::llround(p.y * 1000), node_l(node)};
}

PassageProbe GridRouter::live_probe(int net, int node, bool horizontal, detail::QueryScratch& scratch) const {
    int l, x, y;
    decode(node, l, x, y);
    // Probe a complete three-by-three window. A via or a width-dependent
    // rule cannot be diagnosed with this monotone, single-layer test.
    if (x < 1 || x + 1 >= nx_ || y < 1 || y + 1 >= ny_ || policy_.dru_active || partial_vias_active_ ||
        (static_cast<std::size_t>(net) < has_wide_peer_.size() && has_wide_peer_[net])) return {};
    const double width = net_layer_width(net, l, false) * 1000;
    if (!(width > 0 && width < std::numeric_limits<int>::max())) return {};
    const int required = static_cast<int>(std::ceil(width));
    std::vector<PassageCell> cells;
    // Each edge gets its own vertex so a legal endpoint cannot hide a pinch.
    // Stop at 32 mm. Report an open upper bound as unknown.
    constexpr int limit = 32000000;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i)
            cells.push_back({live_site(static_cast<int>(idx(l, x + i, y + j))), limit, limit, {}});
    auto edge = [&](int a, int b) {
        const int ax = x + a % 3 - 1, ay = y + a / 3 - 1, bx = x + b % 3 - 1, by = y + b / 3 - 1;
        auto capacity = [&](bool fixed, int ceiling) {
            const auto fits = [&](int nm) {
                const double w = nm * 0.001;
                return fixed ? exact_ok_ro(scratch, net, l, center(ax, ay), center(bx, by), w)
                             : !segment_exact_conflict_core<false, false, true>(net, l, ax, ay, bx, by, w, -1, nullptr);
            };
            int lo = 0, hi = std::min(required, ceiling);
            while (hi < ceiling && fits(hi)) {
                lo = hi;
                hi = std::min(2 * hi, ceiling);
            }
            while (lo < hi) {
                const int mid = lo + (hi - lo + 1) / 2;
                if (fits(mid)) lo = mid;
                else hi = mid - 1;
            }
            return lo;
        };
        cells[a].neighbours.push_back(cells.size());
        cells[b].neighbours.push_back(cells.size());
        const int fixed = capacity(true, limit);
        cells.push_back({cells[b].site, fixed, capacity(false, fixed),
                         {static_cast<std::size_t>(a), static_cast<std::size_t>(b)}});
    };
    for (int i = 0; i < 9; ++i) {
        if (i % 3 < 2) edge(i, i + 1);
        if (i < 6) edge(i, i + 3);
    }
    const auto probe = probe_passage(cells, horizontal ? 3 : 1, horizontal ? 5 : 7, required, 2 * cells.size());
    return probe.widest_gap_fixed_only_nm == limit ? PassageProbe{} : probe;
}

void GridRouter::publish_attempts(const std::vector<int>& todo,
                                  const std::vector<std::pair<int, std::vector<int>>>& found,
                                  long long expansions, bool interrupted) {
    auto& queue = *opt_.live_events;
    std::vector<const std::vector<int>*> blockers(plans_.size());
    RouteEvent snapshot;
    snapshot.pass = pass_index_ + 1;
    snapshot.kind = RouteEventKind::PassSnapshot;
    snapshot.expansions = expansions;
    snapshot.path = {live_site(0), live_site(static_cast<int>(idx(0, nx_ - 1, ny_ - 1)))};
    auto& heat = snapshot.heat.emplace(std::min(nx_, 128), std::min(ny_, 128));
    for (auto& cx : ctx_) {
        const auto& counts = cx.live_heat->counts(false);
        for (int i = 0; i < heat.columns() * heat.rows(); ++i)
            heat.add(i % heat.columns(), i / heat.columns(), counts[i], 0);
        cx.live_heat.reset();
    }
    for (const auto& [net, cells] : found) {
        blockers[net] = &cells;
        for (int n : cells) heat.add_cell(node_x(n), node_y(n), nx_, ny_, 0, 1);
    }
    queue.publish(std::move(snapshot));
    detail::QueryScratch scratch;
    for (int net : todo) {
        const auto& attempt = live_attempts_[net];
        const auto& st = states_[net];
        const auto* bad = blockers[net];
        RouteEvent e;
        e.net = net;
        e.pass = pass_index_ + 1;
        e.attempt = ++live_serial_;
        e.expansions = attempt.expansions;
        queue.publish(e);
        const bool limited = interrupted || (!bad && attempt.limited);
        const bool failed = bad || st.routed < st.connections;
        if (failed && !limited) {
            const auto* path = &attempt.failed_path;
            if (bad) {
                for (const auto& c : st.conns)
                    if (std::find(c.nodes.begin(), c.nodes.end(), bad->front()) != c.nodes.end()) {
                        path = &c.nodes;
                        break;
                    }
            }
            if (path->size() > 65536) {
                e.kind = RouteEventKind::OverflowResync;
                queue.publish(e);
            } else if (!path->empty()) {
                e.kind = RouteEventKind::RejectedPath;
                for (int n : *path) e.path.push_back(live_site(n));
                const int site = bad ? bad->front() : path->back();
                const auto it = std::find(path->begin(), path->end(), site);
                if (it != path->end() && path->size() > 1) {
                    const int other = it == path->begin() ? it[1] : it[-1];
                    if (node_l(other) == node_l(site))
                        e.probe = live_probe(net, site, node_x(other) != node_x(site), scratch);
                }
                queue.publish(e);
                e.kind = RouteEventKind::BlockerSite;
                e.path = {live_site(site)};
                queue.publish(e);
                e.path.clear();
            }
        }
        const std::pair score{st.routed, bad ? -static_cast<int>(bad->size()) : 0};
        auto& best = live_best_[net];
        const bool improved = best.first >= 0 && score > best;
        if (!limited) best = std::max(best, score);
        e.kind = RouteEventKind::Verdict;
        e.outcome = limited ? AttemptOutcome::BudgetExhausted : !failed ? AttemptOutcome::Success :
                    improved ? AttemptOutcome::Improved : AttemptOutcome::Failed;
        queue.publish(std::move(e));
    }
}

void GridRouter::route_pass(const std::vector<int>& todo, bool partial) {
    if (ai_trace_) trace_pass(todo, partial);
    if (opt_.wide_batch && !hard_) {
        constexpr int kWideBatchWaves = 4;
        constexpr int kWideBatchCoPower = 4;
        constexpr int kWideBatchMinNets = 16;
        if (pass_index_ == 0 || static_cast<int>(todo.size()) >= kWideBatchMinNets) {
            const int waves_n = pass_index_ == 0 ? 1 : std::min(kWideBatchWaves, static_cast<int>(todo.size()));
            std::vector<std::vector<int>> waves;
            if (waves_n == 1) {
                if (opt_.bus_serial_pass0 && !net_bus_ref_.empty()) {
                    // Route bus cluster members sequentially in the candidate lane order so each
                    // member sees the copper stamped by earlier members of its bus; batch non-bus nets.
                    std::vector<int> non_bus;
                    for (int n : todo) {
                        const std::size_t un = static_cast<std::size_t>(n);
                        if (un < net_bus_ref_.size() && net_bus_ref_[un].first >= 0) {
                            if (!non_bus.empty()) {
                                waves.push_back(std::move(non_bus));
                                non_bus.clear();
                            }
                            waves.push_back({n});
                        } else {
                            non_bus.push_back(n);
                        }
                    }
                    if (!non_bus.empty()) waves.push_back(std::move(non_bus));
                } else {
                    waves.resize(1);
                    waves[0] = todo;
                }
            } else {
                waves.resize(static_cast<std::size_t>(waves_n));
                // Co-schedule the top kWideBatchCoPower largest nets together in wave 0 so high-fanout
                // power nets run concurrently on separate cores rather than stalling consecutive waves.
                std::vector<uint8_t> pinned0(todo.size(), 0);
                if (todo.size() > static_cast<std::size_t>(kWideBatchCoPower)) {
                    std::vector<std::size_t> by_hpwl(todo.size());
                    std::iota(by_hpwl.begin(), by_hpwl.end(), std::size_t{0});
                    std::stable_sort(by_hpwl.begin(), by_hpwl.end(), [&](std::size_t a, std::size_t b) {
                        const auto& pa = plans_[todo[a]];
                        const auto& pb = plans_[todo[b]];
                        const double sa = pa.hpwl * static_cast<double>(std::max<std::size_t>(1, pa.terms.size()));
                        const double sb = pb.hpwl * static_cast<double>(std::max<std::size_t>(1, pb.terms.size()));
                        return sa > sb;
                    });
                    for (int c = 0; c < kWideBatchCoPower; ++c) pinned0[by_hpwl[static_cast<std::size_t>(c)]] = 1;
                }
                for (std::size_t i = 0; i < todo.size(); ++i) {
                    const int n = todo[i];
                    int w = 0;
                    if (!pinned0[i]) {
                        uint32_t h = static_cast<uint32_t>(n) * 2654435761u ^
                                     static_cast<uint32_t>(pass_index_ + 1) * 2246822519u;
                        h ^= h >> 16;
                        h *= 0x7feb352du;
                        h ^= h >> 15;
                        w = static_cast<int>(h % static_cast<uint32_t>(waves_n));
                    }
                    waves[static_cast<std::size_t>(w)].push_back(n);
                }
            }
            if (policy_.keep_away_soft_active || policy_.sense_quiet_active) {  // partners take a wave each (soft_keep_away_groups)
                std::vector<std::vector<int>> apart;
                for (const auto& W : waves)
                    for (std::vector<int>& part : soft_keep_away_groups(W)) apart.push_back(std::move(part));
                waves.swap(apart);
            }
            int wave_order_base = 0;
            for (const auto& W : waves) {
                if (W.empty() || out_of_time()) continue;
                const bool use_seed = partial && pass_index_ > 0;
                const bool has_ripup_cap = opt_.prune_unroutable && pass_index_ > 0 && !cap_whole_ripup_.empty();
                std::vector<Seed> seeds(W.size());
                if (use_seed || has_ripup_cap) {
                    for (std::size_t k = 0; k < W.size(); ++k) {
                        const bool capped = has_ripup_cap && cap_whole_ripup_[static_cast<std::size_t>(W[k])] != 0;
                        if (use_seed || capped)
                            seeds[k].ok = clean_seed(W[k], seeds[k].conns, seeds[k].pads, /*need_conflict=*/!capped);
                    }
                }
                if (ai_trace_) trace_dispatch(W, seeds, true);
                if (opt_.wave_occupancy_bound) build_wave_classes(W);
                if (test_wave_hook_) test_wave_hook_("negotiate", W);
                // Plan item 209: the wave to record, its frozen state taken before the pool starts.
                WaveCapture* const cap = opt_.wave_capture;
                std::vector<WaveLog> wave_logs;
                std::optional<WaveRecord> wave_rec;
                if (cap && cap->waves_seen < cap->wave && ++cap->waves_seen == cap->wave) {
                    wave_rec = wave_state();
                    wave_logs.resize(W.size());
                }
                std::vector<NetState> old_states(W.size());
                for (std::size_t k = 0; k < W.size(); ++k) old_states[k] = states_[W[k]];
                const long long e0 = W.size() > 1 ? work_now().expansions : 0;
                auto* const wave = opt_.profile_nets ? phase_open_.waves.emplace_back(W.size()).data() : nullptr;
                auto run_wave_net = [&](std::size_t t, std::size_t k) {
                    Ctx& wcx = worker_ctx(t);
                    const int n = W[k];
                    wcx.concurrent = W.size() > 1;
                    wcx.clipped = false;
                    wcx.clip_failed = false;
                    mark_own_stamp(wcx, n, old_states[k]);
                    wcx.wave_log = wave_rec ? &wave_logs[k] : nullptr;
                    if (pass_corr_prof_) {
                        wcx.corr_pass_order = wave_order_base + static_cast<int>(k);
                        wcx.corr_attempt_phase = 0;
                        wcx.corr_seq = 0;
                        wcx.corr_pending_coarse = 0;
                    }
                    const long long searches_before = wcx.searches + wcx.corridor_searches;
                    const long long expansions_before = wcx.expansions + wcx.coarse_expansions;
                    if (seeds[k].ok) route_net_from(wcx, n, seeds[k].conns, seeds[k].pads);
                    else route_net(wcx, n);
                    if (wave)
                        wave[k] = {n, wcx.searches + wcx.corridor_searches - searches_before,
                                   wcx.expansions + wcx.coarse_expansions - expansions_before};
                    if (pass_corr_prof_) {
                        wcx.corr_pass_order = -1;
                        wcx.corr_pending_coarse = 0;
                    }
                    wcx.wave_log = nullptr;
                    clear_own_stamp(wcx);
                    maybe_recycle_scratch(wcx);
                    wcx.concurrent = false;
                };
                if (pool_->multi_domain() && W.size() >= detail::kSpatialMinJobs) {
                    auto dec = [&](int u, int& x, int& y) { x = node_x(u), y = node_y(u); };
                    detail::run_spatial_wave(
                        *pool_, W.size(), static_cast<double>(nx_), static_cast<double>(ny_),
                        [&](std::size_t k) {
                            const std::size_t n = static_cast<std::size_t>(W[k]);
                            return detail::net_spatial_centroid(net_stamped_[n] != 0, net_box_[n], plans_[n].terms, nx_, ny_, dec);
                        },
                        [&](std::size_t k) { return plans_[static_cast<std::size_t>(W[k])].hpwl; }, run_wave_net,
                        [&] { return out_of_time(); });
                } else {
                    std::vector<std::size_t> disp(W.size());
                    std::iota(disp.begin(), disp.end(), std::size_t{0});
                    std::stable_sort(disp.begin(), disp.end(), [&](std::size_t a, std::size_t b) {
                        return plans_[W[a]].hpwl > plans_[W[b]].hpwl;
                    });
                    pool_->run(
                        W.size(), [&](std::size_t t, std::size_t rk) { run_wave_net(t, disp[rk]); },
                        [&] { return out_of_time(); }, WorkerPool::Deal::Spread, 0);
                }
                if (wave_rec) {
                    finish_wave_record(*wave_rec, wave_logs);
                    if (ai_trace_ && cap->recorded) ai_trace_->searches(*wave_rec);
                }
                commit_search_tables();
                if (pass_corr_prof_) merge_corridor_batch();
                std::vector<NetState> new_states(W.size());
                for (std::size_t k = 0; k < W.size(); ++k) {
                    new_states[k] = std::move(states_[W[k]]);
                    states_[W[k]] = std::move(old_states[k]);
                }
                if (opt_.gpu_mis_advisory) {
                    apply_wide_batch_gpu_mis(W, new_states);
                }
                for (int n : W) stamp_net(n, -1);
                for (std::size_t k = 0; k < W.size(); ++k) {
                    states_[W[k]] = std::move(new_states[k]);
                    stamp_net(W[k], +1);
                }
                ++phase_open_.batches;
                phase_open_.batched_nets += static_cast<int>(W.size());
                if (W.size() > 1) phase_open_.parallel_expansions += work_now().expansions - e0;
                wave_order_base += static_cast<int>(W.size());
            }
            return;
        }
    }

    if (pass_is_free(todo, partial)) {
        route_pass_at_once(todo);
        return;
    }
    const bool snapshot = snapshot_group() != 0;
    std::vector<char> taken(todo.size(), 0);
    std::size_t first = 0;
    int batch_index = 0;
    PassBatch pb;
    while (first < todo.size()) {
        if (out_of_time()) break;
        form_batch(todo, taken, first, pb);
        const std::vector<int>& batch = pb.nets;
        // Connection-level negotiation: after the first pass a conflicting net keeps its
        // clean connections (taken while it is still stamped) and reroutes the rest.
        batch_seeds_.assign(batch.size(), {});
        // Plan item 28 (ConvergenceOptions::big_partial): the same for the large nets alone.
        // Plan item 87 (--prune-unroutable): also cap whole-net rip-up cascades on failing nets.
        const int big = pass_index_ > 0 && !hard_ ? opt_.convergence.big_partial : 0;
        const bool has_ripup_cap = opt_.prune_unroutable && pass_index_ > 0 && !hard_ && !cap_whole_ripup_.empty();
        if (partial || big > 0 || has_ripup_cap)
            for (std::size_t k = 0; k < batch.size(); ++k) {
                const bool capped = has_ripup_cap && cap_whole_ripup_[static_cast<std::size_t>(batch[k])] != 0;
                if (!partial && !capped && !(big > 0 && states_[batch[k]].connections >= big)) continue;
                Seed& sd = batch_seeds_[k];
                sd.ok = clean_seed(batch[k], sd.conns, sd.pads, /*need_conflict=*/!capped);
            }
        if (ai_trace_) trace_dispatch(batch, batch_seeds_, false);
        // The cells each net's route holds before it is ripped up (profile_nets).
        std::vector<std::array<int, 4>> old_boxes;
        if (opt_.profile_nets)
            for (int n : batch) old_boxes.push_back(states_[n].conns.empty() ? std::array<int, 4>{0, 0, -1, -1} : box_of(n));
        for (int n : batch) stamp_net(n, -1);
        const long long e0 = batch.size() > 1 ? work_now().expansions : 0;
        if (opt_.wave_occupancy_bound) build_wave_classes(batch);
        std::vector<char> deferred = run_batch(batch, !snapshot, &pb.orders);
        commit_search_tables();
        ++phase_open_.batches;
        phase_open_.batched_nets += static_cast<int>(batch.size());
        if (batch.size() > 1) phase_open_.parallel_expansions += work_now().expansions - e0;
        for (std::size_t k = 0; k < batch.size(); ++k)
            if (!deferred[k]) stamp_net(batch[k], +1);
        // Nets that didn't fit their window route alone, in batch order, unclipped.
        std::vector<long long> solo_expansions(batch.size(), 0);
        for (std::size_t k = 0; k < batch.size(); ++k) {
            if (!deferred[k]) continue;
            if (!out_of_time()) {
                ++phase_open_.solo_reroutes;
                Ctx& c0 = ctx_[0];
                const long long searches_before = c0.searches + c0.corridor_searches;
                const long long s0 = c0.expansions + c0.coarse_expansions;
                c0.read_box[0] = batch_read_[k][0], c0.read_box[1] = batch_read_[k][1];
                c0.read_box[2] = batch_read_[k][2], c0.read_box[3] = batch_read_[k][3];
                if (pass_corr_prof_) {
                    c0.corr_pass_order = pb.orders[k];
                    c0.corr_attempt_phase = 1;
                    c0.corr_seq = 0;
                }
                if (opt_.wave_occupancy_bound) build_wave_classes({batch[k]});
                route_batch_net(c0, batch, k);
                if (pass_corr_prof_) c0.corr_pass_order = -1;
                solo_expansions[k] = c0.expansions + c0.coarse_expansions - s0;
                if (opt_.profile_nets) {
                    auto& task = phase_open_.waves.back()[k];
                    task.solo_searches = c0.searches + c0.corridor_searches - searches_before;
                    task.solo_expansions = solo_expansions[k];
                }
                batch_read_[k] = {c0.read_box[0], c0.read_box[1], c0.read_box[2], c0.read_box[3]};
            }
            stamp_net(batch[k], +1);
        }
        if (opt_.profile_nets)
            for (std::size_t k = 0; k < batch.size(); ++k)
                profile_batch_net(pb, k, batch_index, batch_expansions_[k], solo_expansions[k], deferred[k] != 0,
                                  batch_read_[k], old_boxes[k]);
        ++batch_index;
    }
}

void GridRouter::batch_clip(int net, int clip[4]) const {
    Box w = net_window(net);
    if (w.empty()) {  // no terminals: nothing will be routed, so don't clip
        clip[0] = 0, clip[1] = 0, clip[2] = nx_ - 1, clip[3] = ny_ - 1;
        return;
    }
    double reach = std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_ + 2;
    clip[0] = std::max(0, static_cast<int>(std::ceil(w.x0 + reach)));
    clip[1] = std::max(0, static_cast<int>(std::ceil(w.y0 + reach)));
    clip[2] = std::min(nx_ - 1, static_cast<int>(std::floor(w.x1 - reach)));
    clip[3] = std::min(ny_ - 1, static_cast<int>(std::floor(w.y1 - reach)));
}

std::vector<char> GridRouter::run_batch(const std::vector<int>& batch, bool clip_nets, const std::vector<int>* orders) {
    std::vector<char> deferred(batch.size(), 0);
    batch_expansions_.assign(batch.size(), 0);
    batch_read_.assign(batch.size(), {0, 0, -1, -1});
    auto* const wave = opt_.profile_nets ? phase_open_.waves.emplace_back(batch.size()).data() : nullptr;
    const bool several = batch.size() > 1;
    const bool clip = several && clip_nets;
    auto one = [&](Ctx& cx, std::size_t k) {
        cx.clipped = clip;
        cx.concurrent = several;
        cx.clip_failed = false;
        if (clip) batch_clip(batch[k], cx.clip);
        const long long searches_before = cx.searches + cx.corridor_searches;
        const long long e0 = cx.expansions + cx.coarse_expansions;
        cx.read_box[0] = cx.read_box[1] = 0, cx.read_box[2] = cx.read_box[3] = -1;
        if (pass_corr_prof_) {
            cx.corr_pass_order = orders ? (*orders)[k] : static_cast<int>(k);
            cx.corr_attempt_phase = 0;
            cx.corr_seq = 0;
        }
        route_batch_net(cx, batch, k);
        if (pass_corr_prof_) cx.corr_pass_order = -1;
        batch_expansions_[k] = cx.expansions + cx.coarse_expansions - e0;
        if (wave) wave[k] = {batch[k], cx.searches + cx.corridor_searches - searches_before, batch_expansions_[k]};
        batch_read_[k] = {cx.read_box[0], cx.read_box[1], cx.read_box[2], cx.read_box[3]};
        deferred[k] = cx.clip_failed ? 1 : 0;
        cx.clipped = cx.clip_failed = cx.concurrent = false;
    };
    // The run's one pool (scheduler.hpp): up to min(threads, nets) workers, none created here.
    // A net that is not started because time ran out keeps deferred 0, as before the pool.
    const bool shuffled = opt_.pool_shuffle != 0;
    if (!shuffled && pool_->multi_domain() && batch.size() >= detail::kSpatialMinJobs) {
        auto dec = [&](int u, int& x, int& y) { x = node_x(u), y = node_y(u); };
        detail::run_spatial_wave(
            *pool_, batch.size(), static_cast<double>(nx_), static_cast<double>(ny_),
            [&](std::size_t k) {
                const std::size_t n = static_cast<std::size_t>(batch[k]);
                return detail::net_spatial_centroid(net_stamped_[n] != 0, net_box_[n], plans_[n].terms, nx_, ny_, dec);
            },
            [&](std::size_t k) { return plans_[static_cast<std::size_t>(batch[k])].hpwl; },
            [&](std::size_t t, std::size_t k) { one(worker_ctx(t), k); }, [&] { return out_of_time(); });
    } else {
        pool_->run(
            batch.size(), [&](std::size_t t, std::size_t k) { one(worker_ctx(t), k); }, [&] { return out_of_time(); },
            shuffled ? WorkerPool::Deal::FirstWorker : WorkerPool::Deal::Spread,
            // A different order for every batch, and the same ones on every run.
            shuffled ? opt_.pool_shuffle + 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1) : 0);
    }
    return deferred;
}

void GridRouter::spread_history(const std::vector<std::pair<int, std::vector<int>>>& found, float step) {
    // Reuse stamp_mark_ (all zero outside stamp_net) so large clearances never allocate an
    // O(vertices * area) temporary list: bit 1 = conflicting vertex (excluded), bit 2 = spread target.
    for (const auto& f : found) {
        for (int n : f.second) {
            const std::size_t i = static_cast<std::size_t>(n);
            if (stamp_mark_[i] == 0) stamp_touched_.push_back(i);
            stamp_mark_[i] |= 1;
        }
    }
    for (const auto& f : found) {
        const NetPlan& p = plans_[static_cast<std::size_t>(f.first)];
        // The cells a track standing at a vertex keeps other nets' centre lines out of.
        const auto& rows = track_stamp_classes_[static_cast<std::size_t>(p.track_stamp_class)].rows[TrackStampClass::kZero];
        for (int n : f.second) {
            int l, x, y;
            decode(n, l, x, y);
            const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
            for (const auto& r : rows) {
                if (r.e0 > r.e1) continue;
                const int yy = y + r.dy;
                if (yy < 0 || yy >= ny_) continue;
                const int x0 = std::max(0, x + r.e0), x1 = std::min(nx_ - 1, x + r.e1);
                const std::size_t row_i = loff + static_cast<std::size_t>(yy) * nx_;
                for (int xx = x0; xx <= x1; ++xx) {
                    const std::size_t i = row_i + static_cast<std::size_t>(xx);
                    if (stamp_mark_[i] == 0) {
                        stamp_mark_[i] = 2;
                        stamp_touched_.push_back(i);
                    }
                }
            }
        }
    }
    for (std::size_t i : stamp_touched_) {
        if (stamp_mark_[i] == 2) add_history(i, step);
        stamp_mark_[i] = 0;
    }
    stamp_touched_.clear();
}

NetConflict GridRouter::conflict_record(int net, std::vector<int> cells) const {
    NetConflict c;
    c.net = net;
    // A via vertex and the track vertex after it can be the same node: count a node once.
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    c.vertices = static_cast<int>(cells.size());
    unsigned long long h = 1469598103934665603ull;
    int x0 = nx_, y0 = ny_, x1 = -1, y1 = -1;
    for (int n : cells) {
        const int x = node_x(n), y = node_y(n);
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
        for (int b = 0; b < 4; ++b) {
            h ^= (static_cast<unsigned long long>(static_cast<unsigned>(n)) >> (8 * b)) & 0xffu;
            h *= 1099511628211ull;
        }
    }
    c.box[0] = x0, c.box[1] = y0, c.box[2] = x1, c.box[3] = y1;
    c.cells_hash = h;
    return c;
}

void GridRouter::merge_corridor_batch() {
    std::size_t added = 0;
    for (const auto& c : ctx_) added += c.corr_recs.size();
    if (added == 0) return;
    const std::size_t start = pass_corr_recs_.size();
    pass_corr_recs_.reserve(start + added);
    for (auto& c : ctx_) {
        for (auto& r : c.corr_recs) pass_corr_recs_.push_back(std::move(r));
        c.corr_recs.clear();
    }
    std::sort(pass_corr_recs_.begin() + static_cast<std::ptrdiff_t>(start), pass_corr_recs_.end(),
              [](const detail::CorridorSearchRec& a, const detail::CorridorSearchRec& b) {
                  return std::tie(a.pass_order, a.attempt_phase, a.seq) <
                         std::tie(b.pass_order, b.attempt_phase, b.seq);
              });
}

void GridRouter::finish_corridor_pass() {
    merge_corridor_batch();
    phase_open_.corridors = detail::analyse_corridor_pass(nx_, ny_, pass_corr_recs_);
    pass_corr_recs_.clear();
}

void GridRouter::restore_all_states(const std::vector<NetState>& target_states) {
    for (std::size_t i = 0; i < states_.size(); ++i) {
        const bool copper_changed = !(states_[i].conns == target_states[i].conns);
        const uint8_t want_stamped = target_states[i].conns.empty() ? 0 : 1;
        if (!copper_changed && net_stamped_[i] == want_stamped) {
            states_[i] = target_states[i];
            continue;
        }
        if (net_stamped_[i]) stamp_net(static_cast<int>(i), -1);
        states_[i] = target_states[i];
        if (!states_[i].conns.empty()) stamp_net(static_cast<int>(i), +1);
    }
}

bool GridRouter::probe_solo_unroutable(Ctx& cx, int net, int& reachable_conns, long long exp_budget,
                                       long long* exp_used, long long* comp_visits) {
    if (exp_used) *exp_used = 0;
    if (comp_visits) *comp_visits = 0;
    // Plan item 66: static BFS probe uses through-via-only via_static_ok(); treat partial-via
    // boards as inconclusive so blind/buried/micro-via pads are never falsely pruned.
    if (partial_vias_active_ || policy_.active) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    if (!p.routable || p.fanout) return false;
    NetState& st = states_[static_cast<std::size_t>(net)];
    const std::size_t np = p.terms.size();
    if (st.unreachable.size() != np) st.unreachable.assign(np, 0);

    // Limit setup separately from BFS pops. Count pad records, terminal
    // cells and routed nodes before allocating per-cell scratch. One pop can
    // examine many neighbors, so allow 64 input records per expansion.
    auto interrupted = [&] {
        std::fill(st.unreachable.begin(), st.unreachable.end(), uint8_t{0});
        return false;
    };
    if (exp_budget <= 0 || out_of_time()) return interrupted();
    const auto cap = static_cast<std::size_t>(kSoloProbePerNetBudget);
    std::size_t left = std::min(cap, static_cast<std::size_t>(std::min(exp_budget, kSoloProbePerNetBudget)) * 64);
    if (np > left) return interrupted();
    left -= np;
    for (std::size_t k = 0; k < np; ++k) {
        if (p.terms[k].size() > left || ((k & 255) == 0 && out_of_time())) return interrupted();
        left -= p.terms[k].size();
    }
    for (const auto& c : st.conns) {
        if (c.nodes.size() > left || out_of_time()) return interrupted();
        left -= c.nodes.size();
    }
    std::size_t inputs = 0;
    auto stop_setup = [&] { return (++inputs & 255) == 0 && out_of_time(); };

    const bool groups = p.group.size() == np;
    auto group_rep = [&](std::size_t k) -> std::size_t {
        return (groups && p.group[k] >= 0) ? static_cast<std::size_t>(p.rep[k]) : k;
    };
    auto group_terms = [&](std::size_t k) -> const std::vector<int>& { return p.terms[group_rep(k)]; };

    // Count on-board pads with at least one legal terminal (including existing-copper group terms).
    std::vector<std::size_t> valid_pads;
    for (std::size_t k = 0; k < np; ++k)
        if (!p.off(k) && !group_terms(k).empty()) valid_pads.push_back(k);
    if (valid_pads.size() < 2) {
        reachable_conns = p.existing;
        return true;
    }

    // Identify pads already joined by current routed connections (or the root pad if empty),
    // checking and appending each existing-copper group's terminal list at most once.
    std::vector<uint8_t> joined_any(np, 0);
    std::vector<uint8_t> rep_joined(np, 0);
    if (st.conns.empty()) {
        const std::size_t root = valid_pads.front();
        joined_any[root] = 1;
        rep_joined[group_rep(root)] = 1;
    } else {
        RouteMap<int, uint8_t> copper_nodes;
        for (const auto& c : st.conns)
            for (int nd : c.nodes) {
                if (stop_setup()) return interrupted();
                copper_nodes[nd] = 1;
            }
        std::vector<uint8_t> rep_checked(np, 0);
        for (std::size_t k : valid_pads) {
            const std::size_t rep = group_rep(k);
            if (!rep_checked[rep]) {
                rep_checked[rep] = 1;
                for (int nd : p.terms[rep]) {
                    if (stop_setup()) return interrupted();
                    if (copper_nodes.count(nd)) {
                        rep_joined[rep] = 1;
                        break;
                    }
                }
            }
            if (rep_joined[rep]) joined_any[k] = 1;
        }
    }
    if (groups) {
        // Propagate joined_any to every pad in a joined existing-copper group without re-appending
        // the group's shared terminal list per pad.
        for (std::size_t k = 0; k < np; ++k)
            if (p.group[k] >= 0 && rep_joined[static_cast<std::size_t>(p.rep[k])]) joined_any[k] = 1;
    }
    // Partition all unjoined valid pads into distinct existing-copper group components in O(P)
    // time via direct representative-to-component lookup.
    // Component 0 is the current routed tree (or root pad/group when st.conns is empty);
    // Components 1..M are the distinct unjoined pad groups, regardless of whether st.conns is empty.
    std::vector<std::size_t> unjoined_valid;
    std::vector<std::size_t> unjoined_reps;
    std::vector<int> pad_comp(np, -1);
    std::vector<int> rep_comp(np, -1);
    for (std::size_t k : valid_pads) {
        if (joined_any[k]) {
            pad_comp[k] = 0;
            continue;
        }
        unjoined_valid.push_back(k);
        const std::size_t rep = group_rep(k);
        int comp = rep_comp[rep];
        if (comp < 0) {
            comp = static_cast<int>(unjoined_reps.size()) + 1;
            rep_comp[rep] = comp;
            unjoined_reps.push_back(rep);
        }
        pad_comp[k] = comp;
    }
    if (unjoined_reps.empty()) {
        reachable_conns = st.routed;
        return true;
    }
    // Bounded conservative multi-component static BFS:
    // - Ignores dynamic occupancy, forbid/corridors, own-via spacing, and path-dependent
    //   recent_via_near(), so competing via arrivals can never mask a statically legal route.
    // - Expands all components round-robin so a small isolated cage exhausts in O(cage) steps
    //   even on a huge board, while all mutually reachable components (including across non-root
    //   pads when st.conns is non-empty) unite in a single traversal.
    // - Enforces exp_budget and polls out_of_time() periodically, treating budget exhaustion or
    //   timeout as inconclusive (clearing unreachable flags for unexhausted components).
    const int num_comps = static_cast<int>(unjoined_reps.size()) + 1;
    std::vector<int> uf(static_cast<std::size_t>(num_comps));
    for (int i = 0; i < num_comps; ++i) uf[static_cast<std::size_t>(i)] = i;
    // Incremental count of nonempty component queues per UF root and distinct active UF roots,
    // updated in O(1) on union and queue exhaustion so exhausted components are never re-scanned.
    std::vector<int> root_nonempty(static_cast<std::size_t>(num_comps), 0);
    int active_roots = 0;
    auto uf_find = [&](int a) {
        while (uf[static_cast<std::size_t>(a)] != a) {
            uf[static_cast<std::size_t>(a)] = uf[static_cast<std::size_t>(uf[static_cast<std::size_t>(a)])];
            a = uf[static_cast<std::size_t>(a)];
        }
        return a;
    };
    auto uf_unite = [&](int a, int b) {
        a = uf_find(a);
        b = uf_find(b);
        if (a == b) return;
        uf[static_cast<std::size_t>(b)] = a;
        const int rb = root_nonempty[static_cast<std::size_t>(b)];
        if (rb > 0) {
            if (root_nonempty[static_cast<std::size_t>(a)] > 0) --active_roots;
            root_nonempty[static_cast<std::size_t>(a)] += rb;
            root_nonempty[static_cast<std::size_t>(b)] = 0;
        }
    };

    if (++cx.search_gen == 0) {
        clear_marks(cx, &NodeRec::seen);
        cx.sites.for_each_initialized_tile([](SiteRec* tile, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) tile[i].seen = 0;
        });
        cx.search_gen = 1;
    }
    const uint32_t gen = cx.search_gen;
    // Mark terminals during the interruptible seed traversal, instead of
    // walking every terminal a second time in mark_net_terms().
    clear_flag(cx, cx.marked_terms, kFlagTerm);
    clear_flag(cx, cx.marked_necks, kFlagNeck);
    clear_own_sites(cx);
    cx.hcache_valid = cx.heur_mono_valid = cx.fheur_mono_valid = false;
    if (p.has_neck) mark_neck_zone(cx, net);
    auto clear_probe_marks = [&] {
        clear_flag(cx, cx.marked_terms, kFlagTerm);
        clear_flag(cx, cx.marked_necks, kFlagNeck);
    };

    std::vector<std::vector<int>> queues(static_cast<std::size_t>(num_comps));
    std::vector<std::size_t> q_head(static_cast<std::size_t>(num_comps), 0);
    auto seed_comp = [&](int cid, const std::vector<int>& nodes, bool terminal) {
        for (int nd : nodes) {
            if (stop_setup()) {
                clear_probe_marks();
                return false;
            }
            if (terminal) set_flag(cx, cx.marked_terms, nd, kFlagTerm);
            NodeRec& nr = cx.nodes.mut_idx(static_cast<std::size_t>(nd));
            if (nr.seen == gen) {
                uf_unite(nr.parent, cid);
            } else {
                nr.seen = gen;
                nr.parent = cid;
                queues[static_cast<std::size_t>(cid)].push_back(nd);
            }
        }
        return true;
    };
    // The generation mark deduplicates nodes without a bulk copy or sort.
    for (const auto& c : st.conns)
        if (!seed_comp(0, c.nodes, false)) return interrupted();
    for (std::size_t rep = 0; rep < np; ++rep)
        if (rep_joined[rep] && !seed_comp(0, p.terms[rep], true)) return interrupted();
    for (std::size_t j = 0; j < unjoined_reps.size(); ++j)
        if (!seed_comp(static_cast<int>(j) + 1, group_terms(unjoined_reps[j]), true)) return interrupted();

    // Compact round-robin list of components with nonempty queues (preserves deterministic order).
    std::vector<int> active_comps;
    active_comps.reserve(static_cast<std::size_t>(num_comps));
    for (int c = 0; c < num_comps; ++c) {
        if (q_head[static_cast<std::size_t>(c)] < queues[static_cast<std::size_t>(c)].size()) {
            active_comps.push_back(c);
            const std::size_t r = static_cast<std::size_t>(uf_find(c));
            if (root_nonempty[r]++ == 0) ++active_roots;
        }
    }

    const uint32_t u_net = static_cast<uint32_t>(net);
    const bool single = disk_single(p.track_disk);
    const int layer_stride = static_cast<int>(layer_cells_);
    const int step_n[8] = {1, 1 + nx_, nx_, -1 + nx_, -1, -1 - nx_, -nx_, 1 - nx_};

    long long probe_exp = 0;
    long long visits = 0;
    bool budget_exhausted = false;
    while (active_roots >= 2) {
        std::size_t write = 0;
        for (std::size_t idx = 0; idx < active_comps.size(); ++idx) {
            if (probe_exp >= exp_budget || ((probe_exp & 255) == 0 && out_of_time())) {
                budget_exhausted = true;
                break;
            }
            const int c = active_comps[idx];
            const std::size_t cu = static_cast<std::size_t>(c);
            ++visits;
            const int n = queues[cu][q_head[cu]++];
            ++probe_exp;
            ++cx.expansions;
            const int l = node_l(n);
            const int x = node_x(n);
            const int y = node_y(n);
            const uint8_t flags_n = cx.nodes.get_idx(static_cast<std::size_t>(n)).flags;
            const bool term_n = (flags_n & kFlagTerm) != 0;
            const bool neck_n = p.has_neck && ((flags_n & kFlagNeck) != 0);
            const uint32_t sc_n = static_cell_[static_cast<std::size_t>(n)];

            // 1. Planar 8-directional static transitions.
            for (int d = 0; d < 8; ++d) {
                const int xx = x + kDx[d], yy = y + kDy[d];
                if (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_) continue;
                const int nb = n + step_n[d];
                NodeRec* nb_ptr = cx.nodes.try_get_mut_idx(static_cast<std::size_t>(nb));
                const bool visited = (nb_ptr != nullptr && nb_ptr->seen == gen);
                if (visited && uf_find(nb_ptr->parent) == uf_find(c)) continue;

                const uint8_t flags_nb = nb_ptr ? nb_ptr->flags : 0u;
                const bool term_nb = (flags_nb & kFlagTerm) != 0;
                const bool narrow_nb = p.has_neck && ((flags_nb & kFlagNeck) != 0);
                const bool narrow_seg = narrow_nb || neck_n;
                const DiskSpans& disk = disk_of(narrow_seg ? p.neck_disk : p.track_disk);
                const bool one = narrow_seg ? disk.single : single;
                const uint32_t sc_nb = static_cell_[static_cast<std::size_t>(nb)];
                const uint32_t sc_or = sc_n | sc_nb;
                const bool exact_narrow =
                    !one && (!has_wide_ ? (narrow_seg && ((sc_or & kStaticNear) != 0)) : ((sc_or & kStaticNearWide) != 0));
                if (!term_nb && !exact_narrow) {
                    if (one) {
                        if (!cell_track_ok(sc_nb, u_net)) continue;
                    } else {
                        if (!static_and_wire_ok(net, l, xx, yy, disk)) continue;
                    }
                }
                if (term_n || term_nb || exact_narrow) {
                    if (!exact_ok(cx, net, l, center(x, y), center(xx, yy), narrow_seg ? w_def_ : p.w)) continue;
                } else if ((narrow_seg ? p.neck_exact_edges : p.exact_edges) && (sc_or & kStaticNear)) {
                    const int32_t bl = edge_blocker(cx, n, d);
                    if (bl != kFree && bl != net) continue;
                }

                if (visited) {
                    uf_unite(nb_ptr->parent, c);
                } else {
                    NodeRec& nr = nb_ptr ? *nb_ptr : cx.nodes.mut_idx(static_cast<std::size_t>(nb));
                    nr.seen = gen;
                    nr.parent = c;
                    queues[cu].push_back(nb);
                }
            }

            // 2. Static via transitions (conservatively symmetric once via_static_ok passes,
            //    ignoring path-dependent recent_via_near(), own sites, and asymmetric
            //    destination-disk rejections so the one-active-root stop stays sound).
            if (p.via >= 0 && nl_ > 1) {
                SiteRec& sr = cx.sites.mut(x, y);
                bool via_ok = false;
                if (sr.seen == gen) {
                    via_ok = (sr.occ != 0xFFFF);
                } else {
                    sr.seen = gen;
                    via_ok = via_static_ok(net, x, y);
                    sr.occ = via_ok ? 0 : 0xFFFF;
                }
                if (via_ok) {
                    for (int l2 = 0; l2 < nl_; ++l2) {
                        if (l2 == l) continue;
                        const int nb = n + (l2 - l) * layer_stride;
                        NodeRec* nb_ptr = cx.nodes.try_get_mut_idx(static_cast<std::size_t>(nb));
                        const bool visited = (nb_ptr != nullptr && nb_ptr->seen == gen);
                        if (visited && uf_find(nb_ptr->parent) == uf_find(c)) continue;

                        if (visited) {
                            uf_unite(nb_ptr->parent, c);
                        } else {
                            NodeRec& nr = nb_ptr ? *nb_ptr : cx.nodes.mut_idx(static_cast<std::size_t>(nb));
                            nr.seen = gen;
                            nr.parent = c;
                            queues[cu].push_back(nb);
                        }
                    }
                }
            }

            if (q_head[cu] < queues[cu].size()) {
                active_comps[write++] = c;
            } else {
                const std::size_t r = static_cast<std::size_t>(uf_find(c));
                if (--root_nonempty[r] == 0) --active_roots;
            }
            if (active_roots < 2) break;
        }
        if (budget_exhausted || active_roots < 2) break;
        active_comps.resize(write);
    }

    clear_probe_marks();
    if (exp_used) *exp_used = probe_exp;
    if (comp_visits) *comp_visits = visits;

    std::vector<int> comp_size(static_cast<std::size_t>(num_comps), 0);
    std::vector<uint8_t> root_exhausted(static_cast<std::size_t>(num_comps), 1);
    for (int c = 0; c < num_comps; ++c) {
        const std::size_t r = static_cast<std::size_t>(uf_find(c));
        ++comp_size[r];
        if (q_head[static_cast<std::size_t>(c)] < queues[static_cast<std::size_t>(c)].size()) root_exhausted[r] = 0;
    }
    bool any_connected = false;
    for (int r = 0; r < num_comps; ++r) {
        if (comp_size[static_cast<std::size_t>(r)] >= 2) {
            any_connected = true;
            break;
        }
    }
    const bool inconclusive = budget_exhausted && active_roots >= 2;
    if (any_connected || inconclusive) {
        // Clear stale unreachable flags for EVERY unjoined pad whose component connected to
        // another component (tree or another unjoined pad) or did not exhaust within budget.
        for (std::size_t k : unjoined_valid) {
            const std::size_t r = static_cast<std::size_t>(uf_find(pad_comp[k]));
            if (comp_size[r] >= 2 || (inconclusive && !root_exhausted[r])) st.unreachable[k] = 0;
        }
        return false;
    }

    for (std::size_t k : unjoined_valid) st.unreachable[k] = 1;
    reachable_conns = st.routed;
    return true;
}

bool GridRouter::probe_solo_unroutable_for_test(RouteResult& res, int net, const std::vector<uint8_t>& init_unreach,
                                                int& reachable_out, std::vector<uint8_t>& unreach_out,
                                                bool route_first, long long exp_budget, long long* exp_used_out,
                                                long long* comp_visits_out) {
    if (!prepare(res)) return false;
    if (net < 0 || static_cast<std::size_t>(net) >= states_.size()) return false;
    NetState& st = states_[static_cast<std::size_t>(net)];
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    st.connections = std::max(0, p.on_board - 1);
    st.routed = p.existing;
    if (route_first) {
        hard_ = true;
        pres_ = 0.0f;
        route_net(ctx_[0], net);
        stamp_net(net, +1);
    }
    if (!init_unreach.empty()) st.unreachable = init_unreach;
    reachable_out = -1;
    const bool pruned = probe_solo_unroutable(ctx_[0], net, reachable_out, exp_budget, exp_used_out, comp_visits_out);
    unreach_out = st.unreachable;
    return pruned;
}

uint64_t GridRouter::hash_net_tree(const NetState& st) {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(static_cast<uint64_t>(st.conns.size()));
    for (const auto& c : st.conns) {
        mix(static_cast<uint64_t>(c.nodes.size()));
        for (int nd : c.nodes) mix(static_cast<uint64_t>(static_cast<uint32_t>(nd)));
    }
    return h;
}

bool GridRouter::solo_probe_cache_matches(const SoloProbeCache& cache, const NetState& st) {
    return cache.valid && cache.routed == st.routed && cache.unreachable == st.unreachable &&
           cache.tree_hash == hash_net_tree(st);
}

void GridRouter::solo_probe_cache_record(SoloProbeCache& cache, const NetState& st) {
    cache.valid = true;
    cache.routed = st.routed;
    cache.tree_hash = hash_net_tree(st);
    cache.unreachable = st.unreachable;
}

GridRouter::PassRollbackAction GridRouter::eval_pass_rollback(PassRollbackState& s, int iter, long long cur_routed,
                                                              std::size_t cur_conflicts, long long cur_vertices) {
    // Evaluate explosion thresholds against the prior saved snapshot BEFORE letting the current
    // pass overwrite rb_states or lower best_conflicts.
    if (iter >= 2 && s.has_snapshot && cur_conflicts > 0) {
        const bool conflict_explosion =
            s.rb_conflicts < std::numeric_limits<std::size_t>::max() && (cur_conflicts * 2 > s.rb_conflicts * 3 + 8);
        const long long drop_thr = s.rb_routed >= 40 ? s.rb_routed / 20 : (s.rb_routed >= 10 ? 2 : 1);
        const bool routed_explosion = s.rb_routed > 0 && cur_routed + drop_thr <= s.rb_routed;
        if (conflict_explosion || routed_explosion) {
            // Recompute progress tracking for the restored snapshot so later conflict drops from
            // rb_conflicts count as genuine progress, while counting rejected passes toward stall.
            s.best_conflicts = s.rb_conflicts;
            s.best_vertices = s.rb_vertices;
            s.since_best = 0;
            ++s.consecutive_rollbacks;
            ++s.no_progress_streak;
            return PassRollbackAction::Rollback;
        }
    }
    const bool conflict_improved = cur_conflicts < s.best_conflicts;
    if (conflict_improved) {
        s.best_conflicts = cur_conflicts;
        s.best_vertices = cur_vertices;
        s.since_best = 0;
    } else {
        ++s.since_best;
    }
    const bool better_rb =
        !s.has_snapshot || cur_routed > s.rb_routed ||
        (cur_routed == s.rb_routed &&
         (cur_conflicts < s.rb_conflicts || (cur_conflicts == s.rb_conflicts && cur_vertices < s.rb_vertices)));
    if (conflict_improved || better_rb) {
        s.consecutive_rollbacks = 0;
        s.no_progress_streak = 0;
    } else {
        ++s.no_progress_streak;
    }
    if (better_rb) {
        s.rb_routed = cur_routed;
        s.rb_conflicts = cur_conflicts;
        s.rb_vertices = cur_vertices;
        s.has_snapshot = true;
        return PassRollbackAction::SaveSnapshot;
    }
    return PassRollbackAction::Keep;
}

bool GridRouter::settle_with_rollback_fallback(Ctx& cx, const std::vector<int>& order,
                                               const std::vector<NetState>& rb_states, long long rb_routed,
                                               std::size_t rb_conflicts, std::size_t last_conflicts,
                                               EndgameTally& t) {
    const long long final_routed = total_routed();
    const bool consider_rb = !rb_states.empty() &&
                             (final_routed < rb_routed || (final_routed == rb_routed && last_conflicts > rb_conflicts));
    hard_ = true;
    pres_ = 0.0f;
    settle_conflicts(cx, order, t);
    if (!consider_rb) return true;

    // A single conflicted net can lose several connections. Compare legal
    // results even when the saved pass has fewer conflicting nets.
    const bool final_clean =
        std::none_of(net_conflicts_.begin(), net_conflicts_.end(), [](int c) { return c > 0; });
    const long long settled_final_routed = total_routed();

    const std::vector<NetState> settled_final_states = states_;
    const std::vector<int> settled_final_conflicts = net_conflicts_;
    const EndgameTally settled_final_t = t;

    restore_all_states(rb_states);
    check_maps();
    EndgameTally rb_t;
    settle_conflicts(cx, order, rb_t);
    const bool rb_clean =
        std::none_of(net_conflicts_.begin(), net_conflicts_.end(), [](int c) { return c > 0; });
    const long long rb_settled_routed = total_routed();
    if (rb_clean && (!final_clean || rb_settled_routed > settled_final_routed)) {
        t = rb_t;
        return false;
    }
    restore_all_states(settled_final_states);
    net_conflicts_ = settled_final_conflicts;
    t = settled_final_t;
    check_maps();
    return true;
}

bool GridRouter::probe_prune_ripup_cap_for_test(RouteResult& res, std::vector<int>& cap_pass_out) {
    if (!prepare(res)) return false;
    negotiate(res, -1);
    cap_pass_out = cap_whole_ripup_iter_;
    return true;
}

bool GridRouter::probe_clean_fallback_for_test(RouteResult& res, const std::vector<int>& clean_nets,
                                               const std::vector<int>& conflicted_nets, long long& settled_routed_out,
                                               bool& fallback_restored_out, bool allow_conflicted_final,
                                               std::size_t* last_conflicts_out) {
    if (!prepare(res)) return false;
    std::vector<int> order;
    for (std::size_t i = 0; i < plans_.size(); ++i)
        if (plans_[i].routable) order.push_back(static_cast<int>(i));

    Ctx& cx = ctx_[0];
    // 1. Build conflicted rollback snapshot (hard_=false, pres_=0 so conflicting nets overlap).
    hard_ = false;
    pres_ = 0.0f;
    for (int n : conflicted_nets) {
        route_net(cx, n);
        stamp_net(n, +1);
    }
    const std::vector<NetState> rb_states = states_;
    const long long rb_routed = total_routed();
    std::size_t rb_conflicts = 0;
    for (int n : order)
        if (!states_[static_cast<std::size_t>(n)].conns.empty() && conflicts(n) > 0) ++rb_conflicts;

    // 2. Replace with final pass containing clean_nets (hard_=true unless allow_conflicted_final).
    std::vector<NetState> empty_states = states_;
    for (auto& st : empty_states) {
        st.conns.clear();
        st.junctions.clear();
        st.routed = 0;
    }
    restore_all_states(empty_states);
    hard_ = !allow_conflicted_final;
    pres_ = 0.0f;
    for (int n : clean_nets) {
        route_net(cx, n);
        stamp_net(n, +1);
    }
    std::size_t last_conflicts = 0;
    for (int n : order)
        if (!states_[static_cast<std::size_t>(n)].conns.empty() && conflicts(n) > 0) ++last_conflicts;
    if (last_conflicts_out) *last_conflicts_out = last_conflicts;
    if (!allow_conflicted_final && last_conflicts != 0) return false;

    EndgameTally t;
    fallback_restored_out =
        settle_with_rollback_fallback(cx, order, rb_states, rb_routed, rb_conflicts, last_conflicts, t);
    settled_routed_out = total_routed();
    export_result(res);
    res.connections_routed = static_cast<int>(settled_routed_out);
    return true;
}

void GridRouter::negotiate(RouteResult& res, long long test_budget) {
    if (opt_.gpu_mis_advisory) {
        gpu_mis_stats_ = {};
        gpu_mis_stats_.enabled = true;
        gpu_mis_stats_.hip_compiled = gpu_mis_hip_compiled();
        gpu_mis_stats_.min_candidates_threshold = std::max(1, opt_.gpu_mis_min_candidates);
    }
    Ctx& cx = ctx_[0];
    // Negotiation gets 70% of the remaining job time budget; the endgame needs the rest to
    // reroute conflicting nets instead of just deleting them (plan item 360: the job clock
    // started in run() / caller so earlier phases already count against final_deadline_).
    if (has_deadline_) {
        const auto now = profile_now();
        if (now < final_deadline_) {
            const auto rem = final_deadline_ - now;
            deadline_ = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                  std::chrono::duration<double>(rem) * 0.7);
        } else {
            deadline_ = final_deadline_;
        }
    }
    std::vector<int> order;
    for (std::size_t i = 0; i < plans_.size(); ++i)
        if (plans_[i].routable) order.push_back(static_cast<int>(i));
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return plans_[a].hpwl < plans_[b].hpwl; });
    if (opt_.bus_corridors || opt_.bus_lane_order_override_active || !opt_.guide_polylines.empty() ||
        !opt_.bus_net_order_override.empty()) {
        plan_bus_and_guides(res, order);
    }
    res.nets_to_route = static_cast<int>(order.size());

    std::vector<int> todo = order;
    bool live_stopped = false;
    auto check_live_stop = [&]() -> bool {
        if (!live_stop_requested()) return false;
        cancelled_.store(true, std::memory_order_relaxed);
        stopped_early_.store(true, std::memory_order_relaxed);
        if (!live_stopped) {
            live_stopped = true;
            note(res, "live viewer: stop requested; keeping best routing so far");
        }
        return true;
    };
    (void)check_live_stop();
    if (!live_stopped && opt_.global_route && global_router_.ready() && !out_of_time()) {
        phase("global route");
        run_global_route(order);
        global_on_ = !out_of_time();
        (void)check_live_stop();
    }
    float pres = 0.5f;
    int iter = 0;
    std::size_t best_conflicts = std::numeric_limits<std::size_t>::max();
    std::size_t last_conflicts = std::numeric_limits<std::size_t>::max();
    long long best_vertices = std::numeric_limits<long long>::max();
    long long saved_best_routed = -1;
    std::size_t saved_best_conflicts = std::numeric_limits<std::size_t>::max();
    long long saved_best_vertices = std::numeric_limits<long long>::max();
    long long last_routed = 0;
    std::vector<NetState> best_states;
    int since_best = 0;
    // Plan item 28's experiments (ConvergenceOptions; all off by default).
    const ConvergenceOptions& cv = opt_.convergence;
    std::vector<int> streak(cv.conflict_order ? plans_.size() : 0, 0);  // passes in a row in conflict
    std::size_t prev_conflicts = std::numeric_limits<std::size_t>::max();
    bool slow_phase = false;  // two_phase: conflicts have stopped falling
    std::vector<std::pair<int, std::vector<int>>> found;  // each net in conflict, with its conflicting vertices
    // Plan item 87 (Step C12): mid-negotiation solo-unroutable pruning and rip-up cascade cap.
    constexpr int kPruneFailThreshold = 2;
    constexpr int kMaxFailingWholeRipups = 2;
    std::vector<int> fail_streak(opt_.prune_unroutable ? plans_.size() : 0, 0);
    std::vector<int> fail_whole_ripups(opt_.prune_unroutable ? plans_.size() : 0, 0);
    std::vector<int> prune_conflict_streak(opt_.prune_unroutable ? plans_.size() : 0, 0);
    // A nonnegative count is the pruning proof for this snapshot's pad flags.
    std::vector<int> rb_reachable, best_reachable;
    std::vector<int> reachable_conns(opt_.prune_unroutable ? plans_.size() : 0, -1);
    std::vector<SoloProbeCache> solo_probe_cache(opt_.prune_unroutable ? plans_.size() : 0);
    cap_whole_ripup_.assign(opt_.prune_unroutable ? plans_.size() : 0, 0);
    cap_whole_ripup_iter_.assign(opt_.prune_unroutable ? plans_.size() : 0, 0);
    long long solo_probe_budget_left = kSoloProbeTotalBudget;
    // Plan item 87 (Step C12): mid-negotiation bad-pass explosion rollback snapshot.
    PassRollbackState rb_state;
    std::vector<NetState> rb_states;
    std::vector<int> rb_next;
    // Step S12 (plan item 40, decision 32): per-pass cumulative negotiation expansions and best
    // conflict counts for the sequential marginal-yield stop rule.
    long long neg_start_exp = 0;
    for (const auto& w : ctx_) neg_start_exp += w.expansions;
    std::vector<long long> cum_neg_exp;
    std::vector<std::size_t> best_history;
    for (; !live_stopped && !out_of_time() && iter < std::max(1, opt_.max_iterations) && !todo.empty(); ++iter) {
        const bool bus_ordered_pass0 = (opt_.bus_corridors || opt_.bus_serial_pass0) && res.bus_clusters_planned > 0;
        pres_ = (iter == 0) ? (bus_ordered_pass0 ? 0.5f : 0.0f) : pres;
        hard_ = false;
        soft_margin_on_ = cv.soft_margin;
        phase("negotiate " + std::to_string(iter + 1));
        pass_index_ = iter;
        const bool tail = cv.tail_partial > 0 && iter > 0 && todo.size() <= static_cast<std::size_t>(cv.tail_partial);
        pass_corr_prof_ = opt_.profile_corridors;
        if (pass_corr_prof_) pass_corr_recs_.clear();
        distance_bound_active_ = opt_.static_distance_bound && !contract_on();
        const bool capture = opt_.live_events && !spec_master_;
        if (capture) {
            live_best_.resize(plans_.size(), {-1, 0});
            live_attempts_.assign(plans_.size(), {});
            for (auto& worker : ctx_) worker.live_heat.emplace(std::min(nx_, 128), std::min(ny_, 128));
        }
        route_pass(todo, (opt_.partial_negotiation || tail) && iter > 0);
        if (opt_.wave_occupancy_bound || distance_bound_active_) finish_bounds();
        const bool pass_interrupted = out_of_time() || live_stop_requested();
        if (pass_corr_prof_) {
            finish_corridor_pass();
            pass_corr_prof_ = false;
        }
        // Plan item 87 (--prune-unroutable): after 2 consecutive passes with unrouted connections,
        // run a static-only solo-board probe and prune nets whose missing connections are proven
        // physically unroutable even alone; also cap whole-net rip-up cascades on failing nets
        // (including pruned nets whose reachable connections still conflict).
        if (opt_.prune_unroutable && !out_of_time()) {
            std::vector<uint8_t> was_routed(plans_.size(), 0);
            for (int n : todo) was_routed[static_cast<std::size_t>(n)] = 1;
            for (int n : order) {
                const std::size_t u = static_cast<std::size_t>(n);
                const NetState& st = states_[u];
                if (st.routed < st.connections) {
                    if (reachable_conns[u] < 0) {
                        if (++fail_streak[u] >= kPruneFailThreshold && !solo_probe_cache_matches(solo_probe_cache[u], st) &&
                            solo_probe_budget_left > 0) {
                            int reach = -1;
                            long long used = 0;
                            const long long cap = std::min(kSoloProbePerNetBudget, solo_probe_budget_left);
                            const bool pruned = probe_solo_unroutable(cx, n, reach, cap, &used);
                            solo_probe_budget_left = std::max(0LL, solo_probe_budget_left - used);
                            if (pruned) {
                                reachable_conns[u] = reach;
                                log("pruned solo-unroutable net " + b_.nets[u].name + " after iteration " +
                                    std::to_string(iter + 1) + " (routed=" + std::to_string(st.routed) + "/" +
                                    std::to_string(st.connections) + ")");
                            } else {
                                solo_probe_cache_record(solo_probe_cache[u], states_[u]);
                            }
                        }
                    }
                    if (was_routed[u] && iter > 0 && !cap_whole_ripup_[u]) {
                        if (++fail_whole_ripups[u] >= kMaxFailingWholeRipups) {
                            cap_whole_ripup_[u] = 1;
                            cap_whole_ripup_iter_[u] = iter + 1;
                        }
                    }
                } else {
                    fail_streak[u] = 0;
                }
            }
        }
        found.clear();
        std::vector<int> cells;
        std::vector<int> next;
        long long conflict_vertices = 0;
        for (int n : order) {
            cells.clear();
            if (conflicts(n, &cells) > 0) {
                next.push_back(n);
                conflict_vertices += static_cast<long long>(cells.size());
                found.emplace_back(n, cells);
            }
        }
        if (opt_.prune_unroutable) {
            std::vector<uint8_t> in_next(plans_.size(), 0);
            for (int n : next) in_next[static_cast<std::size_t>(n)] = 1;
            for (int n : order) {
                const std::size_t u = static_cast<std::size_t>(n);
                if (in_next[u]) {
                    if (++prune_conflict_streak[u] >= 4 && states_[u].routed < states_[u].connections &&
                        !cap_whole_ripup_[u]) {
                        cap_whole_ripup_[u] = 1;
                        cap_whole_ripup_iter_[u] = iter + 1;
                    }
                } else {
                    prune_conflict_streak[u] = 0;
                }
            }
        }
        // The history step of this pass: hist_increment, unless an experiment changes it.
        const float step = detail::history_step(opt_.hist_increment, cv.two_phase && slow_phase, cv.history_decay, iter + 1,
                                                conflict_vertices);
        for (const auto& f : found) {
            for (int cell : f.second) add_history(static_cast<std::size_t>(cell), step);
            if (opt_.profile_nets) phase_open_.conflicts.push_back(conflict_record(f.first, f.second));
        }
        grid_stamp_.flush();
        phase_open_.conflict_nets = static_cast<int>(next.size());
        long long searches = 0, expansions = 0, corridors = 0, corridor_hits = 0;
        for (const auto& w : ctx_) {
            searches += w.searches;
            expansions += w.expansions;
            corridors += w.corridor_searches;
            corridor_hits += w.corridor_hits;
        }
        std::ostringstream ss;
        if (capture) publish_attempts(todo, found, expansions, pass_interrupted);
        ss << "iteration " << iter + 1 << ": " << todo.size() << " nets routed, " << next.size()
           << " still in conflict (" << searches << " searches, " << expansions / 1000 << "k expansions, "
           << corridor_hits << "/" << corridors << " corridor hits, "
           << std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count() << " s)";
        log(ss.str());
        progress("negotiate", iter + 1, static_cast<int>(next.size()));
        live_publish(res, "negotiate", iter + 1, static_cast<int>(next.size()));
        last_conflicts = next.size();
        long long pass_routed = total_routed();
        // Retain the best completed pass whenever cooperative cancellation (SIGINT/SIGTERM/--cancel-file),
        // checkpointing, time-limit, or live-viewing is active. Copies only occur when a completed pass
        // strictly improves (routed -> conflicts -> conflict_vertices) — O(log passes) (~2-6 times total,
        // < 1 ms) — while route_net_work()'s O(1) move-restore protects mid-pass interruptions.
        const bool track_stop_best =
            opt_.checkpoint || has_deadline_ || opt_.cancel || ((opt_.live_view || opt_.live_stop_source) && !spec_master_);
        bool rolled_back_this_pass = false;
        if (opt_.pass_rollback) {
            const std::size_t prev_best_conflicts = rb_state.best_conflicts;
            const long long prev_best_vertices = rb_state.best_vertices;
            const PassRollbackAction act =
                eval_pass_rollback(rb_state, iter, pass_routed, next.size(), conflict_vertices);
            if (act == PassRollbackAction::Rollback) {
                restore_all_states(rb_states);
                reachable_conns = rb_reachable;
                check_maps();
                for (auto& sc : solo_probe_cache) sc.valid = false;
                next = rb_next;
                last_conflicts = next.size();
                pass_routed = rb_state.rb_routed;
                conflict_vertices = rb_state.rb_vertices;
                ++res.pass_rollbacks;
                rolled_back_this_pass = true;
                log("pass rollback at iteration " + std::to_string(iter + 1) + ": restored best pass (" +
                    std::to_string(rb_state.rb_conflicts) + " nets in conflict, " +
                    std::to_string(rb_state.rb_routed) + " routed; kept accumulated history)");
                if (opt_.wide_batch && !pass_interrupted) {
                    best_states = states_;
                    best_reachable = reachable_conns;
                    saved_best_routed = pass_routed;
                    saved_best_conflicts = next.size();
                    saved_best_vertices = conflict_vertices;
                }
            } else {
                if (act == PassRollbackAction::SaveSnapshot && !pass_interrupted) {
                    rb_states = states_;
                    rb_reachable = reachable_conns;
                    rb_next = next;
                }
                if (opt_.wide_batch && !pass_interrupted &&
                    (next.size() < prev_best_conflicts ||
                     (next.size() == prev_best_conflicts && conflict_vertices < prev_best_vertices))) {
                    best_states = states_;
                    best_reachable = reachable_conns;
                    saved_best_routed = pass_routed;
                    saved_best_conflicts = next.size();
                    saved_best_vertices = conflict_vertices;
                    if (next.size() == prev_best_conflicts) rb_state.best_vertices = conflict_vertices;
                }
            }
            last_routed = pass_routed;
            best_conflicts = rb_state.best_conflicts;
            best_vertices = rb_state.best_vertices;
            since_best = rb_state.since_best;
            const int stall_count = std::max(since_best, rb_state.no_progress_streak);
            if (stall_count >= opt_.stall_iterations && opt_.stall_iterations > 0) {
                note(res, "negotiation stopped after " + std::to_string(iter + 1) + " passes without progress");
                ++iter;
                break;
            }
        } else {
            last_routed = pass_routed;
            if (next.size() < best_conflicts) {
                best_conflicts = next.size();
                best_vertices = conflict_vertices;
                since_best = 0;
                if (opt_.wide_batch && !pass_interrupted) {
                    best_states = states_;
                    best_reachable = reachable_conns;
                    saved_best_routed = pass_routed;
                    saved_best_conflicts = next.size();
                    saved_best_vertices = conflict_vertices;
                }
            } else if (opt_.wide_batch && next.size() == best_conflicts && conflict_vertices < best_vertices) {
                best_vertices = conflict_vertices;
                if (!pass_interrupted) {
                    best_states = states_;
                    best_reachable = reachable_conns;
                    saved_best_routed = pass_routed;
                    saved_best_conflicts = next.size();
                    saved_best_vertices = conflict_vertices;
                }
                if (++since_best >= opt_.stall_iterations && opt_.stall_iterations > 0) {
                    note(res, "negotiation stopped after " + std::to_string(iter + 1) + " passes without progress");
                    ++iter;
                    break;
                }
            } else if (++since_best >= opt_.stall_iterations && opt_.stall_iterations > 0) {
                note(res, "negotiation stopped after " + std::to_string(iter + 1) + " passes without progress");
                ++iter;
                break;
            }
        }
        // For cooperative cancellation or live-viewer Stop (without --pass-rollback, which owns
        // snapshot selection via rb_states/settle_with_rollback_fallback), retain the best COMPLETED
        // pass by (most routed connections -> fewest conflicting nets -> fewest conflict vertices)
        // so a mid-pass cancellation that cleared nets can never overwrite a better completed pass.
        if (!opt_.pass_rollback && !opt_.wide_batch && track_stop_best && !pass_interrupted) {
            const bool better_stop =
                best_states.empty() || pass_routed > saved_best_routed ||
                (pass_routed == saved_best_routed && next.size() < saved_best_conflicts) ||
                (pass_routed == saved_best_routed && next.size() == saved_best_conflicts &&
                 conflict_vertices < saved_best_vertices);
            if (better_stop) {
                best_states = states_;
                best_reachable = reachable_conns;
                saved_best_routed = pass_routed;
                saved_best_conflicts = next.size();
                saved_best_vertices = conflict_vertices;
            }
        }
        // Step S12 (plan item 40, decision 32): sequential negotiation marginal-yield stop rule
        // (yield_w4_m40M_p10). Applies to sequential negotiation only (!opt_.wide_batch) so
        // wide-batch mode keeps its own convergence envelope.
        if (!opt_.wide_batch) {
            const long long cur_neg_exp = expansions - neg_start_exp;
            cum_neg_exp.push_back(cur_neg_exp);
            best_history.push_back(best_conflicts);
            const int W = opt_.yield_stop_window;
            const int P_min = opt_.yield_stop_min_pass;
            const long long M = opt_.yield_stop_exp_per_cleared;
            if (M > 0 && W > 0 && iter + 1 >= P_min && iter >= W && !next.empty() && !pass_interrupted) {
                const long long window_exp =
                    cum_neg_exp[static_cast<std::size_t>(iter)] - cum_neg_exp[static_cast<std::size_t>(iter - W)];
                const std::size_t prev_best = best_history[static_cast<std::size_t>(iter - W)];
                if (detail::marginal_yield_exceeded(window_exp, prev_best, best_conflicts, M)) {
                    note(res, "negotiation stopped after " + std::to_string(iter + 1) + " passes on marginal yield");
                    ++iter;
                    break;
                }
            }
        }
        if (cv.endgame_handoff > 0 && !next.empty() && next.size() <= static_cast<std::size_t>(cv.endgame_handoff)) {
            note(res, "negotiation handed " + std::to_string(next.size()) + " nets in conflict to the endgame after " +
                          std::to_string(iter + 1) + " passes");
            ++iter;
            break;
        }
        if (cv.history_spread && since_best > 0 && !next.empty()) {
            spread_history(found, 0.5f * step * static_cast<float>(since_best));
            grid_stamp_.flush();
        }
        if (cv.two_phase && iter > 0 && next.size() >= prev_conflicts) slow_phase = true;
        prev_conflicts = next.size();
        if (cv.conflict_order) {
            std::vector<uint8_t> in_next(plans_.size(), 0);
            for (int n : next) in_next[static_cast<std::size_t>(n)] = 1;
            for (std::size_t n = 0; n < streak.size(); ++n) streak[n] = in_next[n] ? streak[n] + 1 : 0;
        }
        if (global_on_ && iter == 2 && !next.empty() &&
            iter + 1 < std::max(1, opt_.max_iterations) && !check_live_stop() && !out_of_time()) {
            phase("global replan");
            if (!check_live_stop()) replan_global(order, next);
        }
        if (opt_.reroute_all && !next.empty()) {
            if (opt_.prune_unroutable) {
                std::vector<uint8_t> has_conflict(plans_.size(), 0);
                for (int n : next) has_conflict[static_cast<std::size_t>(n)] = 1;
                todo.clear();
                for (int n : order) {
                    const std::size_t u = static_cast<std::size_t>(n);
                    const bool skip_pruned = reachable_conns[u] >= 0 &&
                                             states_[u].routed >= reachable_conns[u] && !has_conflict[u];
                    if (!skip_pruned) todo.push_back(n);
                }
            } else {
                todo = order;
            }
        } else {
            todo.swap(next);
        }
        // The nets in conflict longest go first; ties keep the order by size.
        if (cv.conflict_order)
            std::stable_sort(todo.begin(), todo.end(), [&](int x, int y) {
                return streak[static_cast<std::size_t>(x)] > streak[static_cast<std::size_t>(y)];
            });
        // Cap stops unbounded growth over long runs (lower caps measurably hurt completion).
        const double growth =
            (cv.two_phase && slow_phase) || rolled_back_this_pass ? std::sqrt(opt_.pres_growth) : opt_.pres_growth;
        pres = std::min(pres * static_cast<float>(growth), 1e9f);
        if (opt_.pass_expansions_budget > 0 && expansions >= opt_.pass_expansions_budget && !todo.empty()) {
            res.pass_budget_stopped = true;
            note(res, "negotiation stopped after " + std::to_string(iter + 1) +
                          " passes at the lane-order expansion limit");
            ++iter;
            break;
        }
        if (check_live_stop()) {
            ++iter;
            break;
        }
        if (out_of_time()) {
            if (!cancelled()) note(res, "time limit reached during negotiation");
            ++iter;
            break;
        }
    }
    cap_whole_ripup_.clear();
    if (res.pass_rollbacks > 0)
        note(res, "rolled back " + std::to_string(res.pass_rollbacks) +
                      " exploding negotiation passes to best prior snapshot");
    // Latch any Stop that arrived on a stall or endgame-handoff exit pass before restoring best_states.
    (void)check_live_stop();
    // Under --wide-batch, Jacobi passes can drift into more conflicting nets during the stall
    // tail; restore the lowest-conflict pass before settling so late Jacobi oscillation cannot
    // lose connections already separated earlier (when --pass-rollback is also active,
    // settle_with_rollback_fallback then compares settling this lowest-conflict pass against
    // rb_states and keeps whichever legal result routes more connections). On an early
    // cancel/signal stop or live-viewer Stop (without --pass-rollback), restore the saved
    // completed pass whenever it routed more connections (or tied routed connections with fewer
    // conflicts).
    const bool stopped_now = stopped_early_.load() || live_stopped;
    const bool restore_for_stop =
        !opt_.pass_rollback && stopped_now && !best_states.empty() &&
        (saved_best_routed > last_routed || (saved_best_routed == last_routed && last_conflicts > saved_best_conflicts));
    const bool restore_for_wide =
        opt_.wide_batch && !stopped_now && !best_states.empty() && last_conflicts > saved_best_conflicts;
    if (restore_for_stop || restore_for_wide) {
        restore_all_states(best_states);
        reachable_conns = best_reachable;
        if (restore_for_wide) last_conflicts = saved_best_conflicts;
    }
    soft_margin_on_ = false;
    global_on_ = false;
    res.iterations = iter;

    if (has_deadline_) deadline_ = final_deadline_;
    phase("endgame");
    progress("endgame");
    (void)check_live_stop();
    check_maps();
    // The penalised second chance and rip-up repair may spend at most this much search
    // work (A* expansions, a deterministic measure) in total, relative to negotiation.
    extra_budget_ = std::max(kExtraWorkFloor, static_cast<long long>(kExtraWorkShare * static_cast<double>(total_expansions())));
    if (test_budget >= 0) extra_budget_ = test_budget;
    extra_used_ = 0;
    // Endgame (settle_conflicts), then the second chance for incomplete nets.
    hard_ = true;
    pres_ = 0;
    EndgameTally t;
    if (opt_.pass_rollback) {
        if (!settle_with_rollback_fallback(cx, order, rb_states, rb_state.rb_routed, rb_state.rb_conflicts,
                                           last_conflicts, t))
            reachable_conns = std::move(rb_reachable);
    } else {
        settle_conflicts(cx, order, t);
    }
    res.pruned_unroutable_nets = static_cast<int>(
        std::count_if(reachable_conns.begin(), reachable_conns.end(), [](int count) { return count >= 0; }));
    if (res.pruned_unroutable_nets > 0)
        note(res, "pruned " + std::to_string(res.pruned_unroutable_nets) + " solo-unroutable nets during negotiation");
    auto active_recovery_order = [&]() -> std::vector<int> {
        if (!opt_.prune_unroutable || res.pruned_unroutable_nets == 0) return order;
        std::vector<int> filtered;
        filtered.reserve(order.size());
        for (int n : order) {
            const std::size_t u = static_cast<std::size_t>(n);
            if (reachable_conns[u] >= 0 && states_[u].routed >= reachable_conns[u]) continue;
            filtered.push_back(n);
        }
        return filtered;
    };
    if (!check_live_stop() && !out_of_time()) {
        phase("second chance");
        second_chance(cx, active_recovery_order(), 0, t);
        (void)check_live_stop();
    }
    check_maps();
    live_publish(res, "endgame");

    // Rip-up repair: an incomplete net takes its least-conflicting path through the nets in
    // its way, which are then rerouted around it. Kept only if the board routes more
    // connections in total and stays conflict-free; otherwise everything is restored.
    int repairs = 0;
    if (opt_.repair_rounds > 0 && !check_live_stop() && !out_of_time()) {
        phase("repair");
        progress("repair");
        for (int round = 0; round < opt_.repair_rounds; ++round) {
            if (check_live_stop() || out_of_time()) break;
            const int gained = repair_round(cx, active_recovery_order(), round);
            repairs += gained;
            log("repair round " + std::to_string(round + 1) + ": " + std::to_string(gained) + " nets improved, " +
                std::to_string(repair_attempts_) + " attempts, " + std::to_string(repair_reroutes_) + " reroutes, " +
                std::to_string(repair_locked_rejects_) + " crossed a locked net, " + std::to_string(repair_many_rejects_) +
                " too many blockers, " + std::to_string(std::chrono::duration<double>(profile_now() - t_start_).count()) + " s");
            live_publish(res, "repair", round + 1);
            if (gained > 0) maybe_checkpoint("repair", round + 1);
            if (check_live_stop() || out_of_time() || gained == 0) break;
        }
    }
    if (!extra_left() && opt_.repair_rounds > 0) note(res, "rip-up repair stopped at its work budget");
    if (repair_locked_rejects_ > 0 || repair_many_rejects_ > 0)
        note(res, "rip-up repair undid " + std::to_string(repair_locked_rejects_) + " moves whose new copper crossed a locked net and " +
                      std::to_string(repair_many_rejects_) + " that met more than " + std::to_string(kRepairMaxBlockers) +
                      " blockers" +
                      (opt_.repair_bar_locked ? "; " + std::to_string(repair_barred_searches_) + " searches went round locked nets"
                                              : std::string()));
    if (repairs > 0) {
        note(res, std::to_string(repairs) + " incomplete nets were completed further by ripping up and rerouting the nets in their way");
        // Only the nets that had conflicts are counted again. A net at 0 stays at 0 through
        // repair: try_rip_up keeps a change only if no net is left in conflict, and restores
        // every state it touched otherwise. RouterOptions::self_check compares all of them.
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (net_conflicts_[o] > 0) net_conflicts_[o] = states_[o].conns.empty() ? 0 : conflicts(static_cast<int>(o));
    }
    check_maps();
    if (opt_.cleanup) {
        if (!check_live_stop() && !out_of_time()) {
            std::vector<int> cleanup_order = order;
            if (res.guide_polylines_applied > 0 && !net_guide_.empty()) {
                cleanup_order.erase(std::remove_if(cleanup_order.begin(), cleanup_order.end(),
                                                   [&](int n) {
                                                       return static_cast<std::size_t>(n) < net_guide_.size() &&
                                                              net_guide_[static_cast<std::size_t>(n)] != nullptr;
                                                   }),
                                    cleanup_order.end());
            }
            phase("cleanup");
            progress("cleanup");
            if (!check_live_stop() && !out_of_time()) {
                cleanup(res, cleanup_order);
                check_maps();
            }
            // Clean-up moves nets (shorter, fewer vias): room a long detour needed may now be
            // free, so incomplete nets get the whole-board detour once more.
            long long remaining_reserve = 0;
            if (!check_live_stop() && !out_of_time()) {
                phase("cleanup second chance");
                const long long before = total_expansions();
                if (extra_spent() >= extra_budget_) remaining_reserve = starved_cleanup_reserve();
                second_chance(cx, active_recovery_order(), 2, t);
                remaining_reserve -= total_expansions() - before;
                check_maps();
            }
            // Item 16 removes unnecessary vias after the second chance.
            if (!check_live_stop() && !out_of_time()) {
                const int removed = reduce_layer_changes(res, cleanup_order);
                check_maps();
                // A via can block the last connection to a pad. After via removal, use
                // only the remaining reserve. A gain must complete the net.
                if (removed > 0 && remaining_reserve > 0 && !check_live_stop() && !out_of_time()) {
                    std::vector<int> retry;
                    for (int n : active_recovery_order()) {
                        if (plans_[n].fanout || states_[n].connections - states_[n].routed != 1) continue;
                        if (static_cast<std::size_t>(n) < net_guide_.size() && net_guide_[n]) continue;
                        retry.push_back(n);
                    }
                    if (!retry.empty()) {
                        phase("post-via recovery");
                        starved_clear_pass(cx, retry, t, remaining_reserve);
                        check_maps();
                    }
                }
            }
            (void)check_live_stop();
            live_publish(res, "cleanup");
        }
    }
    if (opt_.rnd_decompose && rnd_decomp_.activated && !check_live_stop() && !out_of_time()) {
        phase("RND portal joins");
        const int gained = repair_rnd_fragments(active_recovery_order());
        if (gained > 0) {
            note(res, "RND portal joins added " + std::to_string(gained) + (gained == 1 ? " connection" : " connections"));
            check_maps();
        }
    }
    // After clean-up's second chance, so its gains are counted too.
    if (t.penalised_wins > 0)
        note(res, std::to_string(t.penalised_wins) + " incomplete nets gained connections from a whole-board detour after the endgame");
    if (t.forbid_retries > 0 || t.forbid_exhausted > 0)
        note(res, "whole-board detours: " + std::to_string(t.forbid_retries) +
                      " re-searches after barring cells inside a wider net's clearance" +
                      (t.forbid_exhausted ? " (" + std::to_string(t.forbid_exhausted) + " still too close after " +
                                              std::to_string(detail::kForbidRounds) + ")"
                                        : std::string()));
    hard_ = false;
    if (cancelled()) note(res, "cancelled: routing stopped early; the result is what was routed by then");
    long long corridors = 0, corridor_hits = 0, gcorridors = 0, gcorridor_hits = 0;
    for (const auto& w : ctx_) {
        corridors += w.corridor_searches;
        corridor_hits += w.corridor_hits;
        gcorridors += w.global_corridor_searches;
        gcorridor_hits += w.global_corridor_hits;
    }
    if (gcorridors > 0)
        note(res, "global-route corridors: " + std::to_string(gcorridor_hits) + " of " + std::to_string(gcorridors) +
                      " searches found a path inside their global corridor");
    if (corridors > 0)
        note(res, "coarse-grid corridors: " + std::to_string(corridor_hits) + " of " + std::to_string(corridors) +
                      " searches found a path inside their corridor");
    if (opt_.gpu_mis_advisory) {
        if (gpu_mis_stats_.waves_evaluated == 0) {
            gpu_mis_stats_.selected_device =
                dispatch_gpu_mis_advisory({}, {}, {}, {}, {}, opt_.gpu_mis_adapters_override).device;
        }
        res.gpu_mis = gpu_mis_stats_;
    }
    if (t.resolved > 0)
        note(res, std::to_string(t.resolved) + " conflicting nets were rerouted without sharing after negotiation" +
                      (t.partial ? " (" + std::to_string(t.partial) + " kept their clean connections)" : std::string()) +
                      (t.trimmed ? " (" + std::to_string(t.trimmed) + " lost only their conflicting connections)" : std::string()) +
                      (t.clashes ? " (" + std::to_string(t.clashes) + " clashed and were removed)" : std::string()));
}

}  // namespace kr::grid_router
