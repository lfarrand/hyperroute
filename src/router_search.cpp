// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// A*: the search itself, corridors, and routing a net connection by connection.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"
#include "router_surface.hpp"
#include "kr/regional_stack_si.hpp"

#include <new>

namespace kr::grid_router {

int32_t GridRouter::edge_blocker(Ctx& cx, int n, int d) {
    ++cx.edge_lookups;
    // The edge n->nb is cached under n (direction d) or, if n is not a near node, under
    // nb (opposite direction): the clearance of a segment doesn't depend on its direction.
    std::atomic<int32_t>* v = nullptr;
    if (edge_slot_[n] >= 0) {
        v = &edge_val_[static_cast<std::size_t>(edge_slot_[n]) * 8 + d];
    } else {
        int nb2 = n + kDy[d] * nx_ + kDx[d];
        if (edge_slot_[nb2] >= 0) v = &edge_val_[static_cast<std::size_t>(edge_slot_[nb2]) * 8 + ((d + 4) & 7)];
    }
    if (v) {
        int32_t cached = v->load(std::memory_order_relaxed);
        if (cached != kUnknown) return cached;
#ifdef KR_PERSISTENT_RT
        if (ray_tiles_) {
            query_ray_tile(edge_slot_[n] >= 0 ? n : n + kDy[d] * nx_ + kDx[d]);
            cached = v->load(std::memory_order_relaxed);
            if (cached != kUnknown) return cached;
        }
#endif
    }
    // A miss runs its own exact query. The cache is shared between threads, so two
    // workers may both miss one edge: unlike every other count, this one can vary.
    ++cx.edge_misses;
    // Canonical endpoint order: the cached value must not depend on which end (and so
    // which thread) computed it first, or results would vary with scheduling.
    int nb = n + kDy[d] * nx_ + kDx[d];
    int lo = std::min(n, nb), hi = std::max(n, nb);
    int l = node_l(lo);
    Vec2 a = center(node_x(lo), node_y(lo)), b = center(node_x(hi), node_y(hi));
    double reach = std::max(opt_.edge_clearance_um, max_item_clearance_) + w_def_ / 2;
    const double seg_x0 = std::min(a.x, b.x), seg_x1 = std::max(a.x, b.x);
    const double seg_y0 = std::min(a.y, b.y), seg_y1 = std::max(a.y, b.y);
    Box q{seg_x0, seg_y0, seg_x1, seg_y1};
    int32_t res = kFree;
    index_.query(q.inflated(reach), cx.qs, [&](int i) -> bool {
        const StaticItem& it = items_[i];
        if (it.layer >= 0 && it.layer != l) return true;
        if (it.kind == StaticItem::Kind::ViaKeepout) return true;
        double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w_def_ / 2
                      : (it.rule_area || it.kind == StaticItem::Kind::MaskKeepout) ? it.clearance + w_def_ / 2
                      : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout)
                            ? c_def_ + sx_ + w_def_ / 2
                            : std::max(it.clearance, c_def_ + sx_) + w_def_ / 2;
        const Box& ib = index_.box(i);
        if (ib.x1 < seg_x0 - need || ib.x0 > seg_x1 + need || ib.y1 < seg_y0 - need || ib.y0 > seg_y1 + need) return true;
        if (!segment_closer_than(a, b, it.shape, need - 1e-6)) return true;
        int owner = ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
                      it.kind == StaticItem::Kind::MaskKeepout) &&
                     it.net >= 0)
                        ? it.net
                        : -1;
        if (owner < 0 || (res != kFree && res != owner)) {
            res = kBlocked;
            return false;
        }
        res = owner;
        return true;
    });
    if (v) v->store(res, std::memory_order_relaxed);
    return res;
}

int32_t GridRouter::edge_blocker_ro(detail::QueryScratch& qs, int n, int d, long long& lookups, long long& misses) {
    ++lookups;
    std::atomic<int32_t>* v = nullptr;
    if (edge_slot_[n] >= 0) {
        v = &edge_val_[static_cast<std::size_t>(edge_slot_[n]) * 8 + d];
    } else {
        const int nb2 = n + kDy[d] * nx_ + kDx[d];
        if (edge_slot_[nb2] >= 0) v = &edge_val_[static_cast<std::size_t>(edge_slot_[nb2]) * 8 + ((d + 4) & 7)];
    }
    if (v) {
        const int32_t cached = v->load(std::memory_order_relaxed);
        if (cached != kUnknown) return cached;
    }
    ++misses;
    const int nb = n + kDy[d] * nx_ + kDx[d];
    const int lo = std::min(n, nb), hi = std::max(n, nb);
    const int l = node_l(lo);
    const Vec2 a = center(node_x(lo), node_y(lo)), b = center(node_x(hi), node_y(hi));
    const double reach = std::max(opt_.edge_clearance_um, max_item_clearance_) + w_def_ / 2;
    const double seg_x0 = std::min(a.x, b.x), seg_x1 = std::max(a.x, b.x);
    const double seg_y0 = std::min(a.y, b.y), seg_y1 = std::max(a.y, b.y);
    const Box q{seg_x0, seg_y0, seg_x1, seg_y1};
    int32_t res = kFree;
    index_.query(q.inflated(reach), qs, [&](int i) -> bool {
        const StaticItem& it = items_[i];
        if (it.layer >= 0 && it.layer != l) return true;
        if (it.kind == StaticItem::Kind::ViaKeepout) return true;
        const double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w_def_ / 2
                            : (it.rule_area || it.kind == StaticItem::Kind::MaskKeepout) ? it.clearance + w_def_ / 2
                            : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout)
                                  ? c_def_ + sx_ + w_def_ / 2
                                  : std::max(it.clearance, c_def_ + sx_) + w_def_ / 2;
        const Box& ib = index_.box(i);
        if (ib.x1 < seg_x0 - need || ib.x0 > seg_x1 + need || ib.y1 < seg_y0 - need || ib.y0 > seg_y1 + need) return true;
        if (!segment_closer_than(a, b, it.shape, need - 1e-6)) return true;
        const int owner = ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
                            it.kind == StaticItem::Kind::MaskKeepout) &&
                           it.net >= 0)
                              ? it.net
                              : -1;
        if (owner < 0 || (res != kFree && res != owner)) {
            res = kBlocked;
            return false;
        }
        res = owner;
        return true;
    });
    if (v) v->store(res, std::memory_order_relaxed);
    return res;
}

bool GridRouter::exact_ok(Ctx& cx, int net, int layer, Vec2 a, Vec2 b, double width) const {
    ++cx.exact_checks;
    return exact_ok_ro(cx.qs, net, layer, a, b, width);
}

bool GridRouter::exact_ok_ro(detail::QueryScratch& qs, int net, int layer, Vec2 a, Vec2 b, double width) const {
    const NetPlan& p = plans_[net];
    const double w = width > 0 ? width : net_layer_width(net, layer, false);
    if (policy_.active) {
        if (opt_.regional_stacks && !detail::regional_track_allowed(*opt_.regional_stacks, b_.layers[layer].name, a, b, w))
            return false;
        if (policy_.net_layers_active && !policy_.is_layer_allowed(net, layer)) return false;
        if (policy_.dru_active && !policy_.check_dru_segment(net, layer, a, b, w, opt_.clearance_margin_um))
            return false;
    }
    double reach = std::max({p.c + sx_, opt_.edge_clearance_um, c_def_ + sx_, max_item_clearance_}) + w / 2 + 2 * g_;
    if (policy_.keep_away_hard_active || policy_.dru_active) {
        reach = std::max(reach, base_max_pair_c_ + opt_.clearance_margin_um + w / 2 + 2 * g_);
    }
    bool ok = true;
    const double seg_x0 = std::min(a.x, b.x), seg_x1 = std::max(a.x, b.x);
    const double seg_y0 = std::min(a.y, b.y), seg_y1 = std::max(a.y, b.y);
    auto check_static_item = [&](int i) -> bool {
        const StaticItem& it = items_[static_cast<std::size_t>(i)];
        if (it.layer >= 0 && it.layer != layer) return true;
        if (it.kind == StaticItem::Kind::ViaKeepout) return true;
        if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
             it.kind == StaticItem::Kind::MaskKeepout) &&
            it.net == net)
            return true;
        double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w / 2
                      : (it.rule_area || it.kind == StaticItem::Kind::MaskKeepout) ? it.clearance + w / 2
                      : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout)
                          ? p.c + sx_ + w / 2
                          : std::max(p.c + sx_, it.clearance) + w / 2;
        if ((policy_.keep_away_hard_active || policy_.dru_active) &&
            (it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper)) {
            const double base_c = std::max(p.c + sx_, it.clearance);
            const DruItemType tb = detail::static_item_dru_type(
                it.kind, it.multilayer, it.is_fixed_via, it.drill, it.pad_hole);
            need = policy_.effective_pair_clearance(net, it.net, layer, a, b, base_c, opt_.clearance_margin_um,
                                                    DruItemType::Track, tb) +
                   w / 2;
        }
        const Box& ib = index_.box(i);
        if (ib.x1 < seg_x0 - need || ib.x0 > seg_x1 + need || ib.y1 < seg_y0 - need || ib.y0 > seg_y1 + need) return true;
        if (segment_closer_than(a, b, it.shape, need - 1e-6)) {
            ok = false;
            return false;
        }
        return true;
    };
    Box qq{seg_x0 - reach, seg_y0 - reach, seg_x1 + reach, seg_y1 + reach};
    index_.query(qq, qs, check_static_item);
    if (!ok) return false;
    if (static_cast<std::size_t>(net) < has_wide_peer_.size() && has_wide_peer_[static_cast<std::size_t>(net)]) {
        for (int other : wide_peers_[static_cast<std::size_t>(net)]) {
            const auto oi = static_cast<std::size_t>(other);
            if (oi >= static_items_by_net_.size() || static_items_by_net_[oi].empty()) continue;
            const double pad_r = policy_.pair_clearance_upper_bound(net, other) + opt_.clearance_margin_um + w / 2;
            const Box& nb = static_net_box_[oi];
            if (nb.x1 < seg_x0 - pad_r || nb.x0 > seg_x1 + pad_r || nb.y1 < seg_y0 - pad_r || nb.y0 > seg_y1 + pad_r)
                continue;
            for (int si : static_items_by_net_[oi]) {
                if (!check_static_item(si)) return false;
            }
        }
    }
    if (static_cast<std::size_t>(net) < net_has_wide_netless_.size() &&
        net_has_wide_netless_[static_cast<std::size_t>(net)]) {
        for (int si : wide_netless_static_items_) {
            if (!check_static_item(si)) return false;
        }
    }
    if (!b_.boundaries.empty() && (!b_.inside_outline(a) || !b_.inside_outline(b))) return false;
    return true;
}

bool GridRouter::via_policy_static_ok(detail::QueryScratch& qs, int net, Vec2 pos, double diameter, double drill,
                                      int l_from, int l_to, ViaKind kind) const {
    if (!policy_.dru_active && !policy_.keep_away_hard_active) return true;
    if (policy_.dru_active &&
        !policy_.check_dru_via(net, pos, diameter, drill, l_from, l_to, kind, opt_.clearance_margin_um))
        return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double vr = diameter * 0.5;
    const double dr = drill > 0.0 ? drill * 0.5 : 0.0;
    const double extra_c = std::max(base_max_pair_c_, p.c);
    if (extra_c <= 0.0 && !policy_.dru_active &&
        !(static_cast<std::size_t>(net) < has_wide_peer_.size() && has_wide_peer_[static_cast<std::size_t>(net)]))
        return true;
    const double qreach = std::max(vr + extra_c + opt_.clearance_margin_um,
                                   dr > 0.0 ? dr + std::max(opt_.hole_clearance_um + extra_c, policy_.custom_hole_bound) : 0.0) + 1.0;
    const Box qq{pos.x - qreach, pos.y - qreach, pos.x + qreach, pos.y + qreach};
    const int lo = std::max(0, std::min(l_from, l_to));
    const int hi = std::min(nl_ - 1, std::max(l_from, l_to));
    bool ok = true;
    auto check_via_static = [&](int i) -> bool {
        const StaticItem& it = items_[static_cast<std::size_t>(i)];
        if (it.kind != StaticItem::Kind::Pad && it.kind != StaticItem::Kind::FixedCopper) return true;
        if (it.layer >= 0 && (it.layer < lo || it.layer > hi)) return true;
        // Drill spacing also applies to the net's own holes. The span check handles stacked microvias.
        if (policy_.custom_hole_bound > 0 && dr > 0 && it.drill > 0 &&
            !(kind == ViaKind::Micro && it.net == net && norm(pos - it.shape.a) <=
                std::max(1e-3, b_.via_span_rules.stack_alignment_tol_um))) {
            const detail::HoleSpacingScope scope{{pos, vr}, {it.shape.a, it.via_radius},
                                                 std::max(lo, it.drill_first), std::min(hi, it.drill_last)};
            const bool same = it.net == net;
            const double need = scope.minimum(policy_, same, opt_.hole_gap(same), opt_.clearance_margin_um);
            if (dist_point_shape(pos, it.shape) < dr + need - 1e-3) {
                ok = false;
                return false;
            }
        }
        if (it.net == net && it.net >= 0) return true;
        const int eff_l = it.layer >= 0 ? it.layer : lo;
        const double base_c = std::max(p.c + sx_, it.clearance);
        const DruItemType tb =
            detail::static_item_dru_type(it.kind, it.multilayer, it.is_fixed_via, it.drill, it.pad_hole);
        const double need_c = policy_.effective_pair_clearance(net, it.net, eff_l, pos, pos, base_c,
                                                               opt_.clearance_margin_um, DruItemType::Via, tb);
        const double need_cu = vr + std::max(need_c, kZeroGap) + 1e-6;
        const double eff_hc =
            dr > 0.0 ? policy_.dru_hole_clearance(net, eff_l, pos, std::max(opt_.hole_clearance_um, it.pad_floor),
                                                  opt_.clearance_margin_um)
                     : 0.0;
        const double need_h = dr > 0.0 ? dr + eff_hc + 1e-6 : 0.0;
        const double max_need = std::max(need_cu, need_h);
        const Box& ib = index_.box(i);
        if (ib.x1 < pos.x - max_need || ib.x0 > pos.x + max_need || ib.y1 < pos.y - max_need ||
            ib.y0 > pos.y + max_need)
            return true;
        if (dist_point_shape(pos, it.shape) <= max_need) {
            ok = false;
            return false;
        }
        return true;
    };
    index_.query(qq, qs, check_via_static);
    if (!ok) return false;
    if (static_cast<std::size_t>(net) < has_wide_peer_.size() && has_wide_peer_[static_cast<std::size_t>(net)]) {
        for (int other : wide_peers_[static_cast<std::size_t>(net)]) {
            const auto oi = static_cast<std::size_t>(other);
            if (oi >= static_items_by_net_.size() || static_items_by_net_[oi].empty()) continue;
            const double pad_r = vr + policy_.pair_clearance_upper_bound(net, other) + opt_.clearance_margin_um + 1.0;
            const Box& nb = static_net_box_[oi];
            if (nb.x1 < pos.x - pad_r || nb.x0 > pos.x + pad_r || nb.y1 < pos.y - pad_r || nb.y0 > pos.y + pad_r)
                continue;
            for (int si : static_items_by_net_[oi]) {
                if (!check_via_static(si)) return false;
            }
        }
    }
    if (static_cast<std::size_t>(net) < net_has_wide_netless_.size() &&
        net_has_wide_netless_[static_cast<std::size_t>(net)]) {
        for (int si : wide_netless_static_items_) {
            if (!check_via_static(si)) return false;
        }
    }
    return ok;
}

float GridRouter::soft_keep_away_penalty(int net, int layer, int x, int y, Ctx& cx) const {
    if (!policy_.net_has_soft_keep_away(net)) return 0.0f;
    const Vec2 pt = center(x, y);
    const double max_sd = policy_.net_max_soft_dist[static_cast<std::size_t>(net)];
    double total_pen = 0.0;

    // 1. Static pads and fixed copper of soft keep-away partner nets.
    const Box qq{pt.x - max_sd - g_, pt.y - max_sd - g_, pt.x + max_sd + g_, pt.y + max_sd + g_};
    index_.query(qq, cx.qs, [&](int i) {
        const StaticItem& it = items_[static_cast<std::size_t>(i)];
        if (it.kind != StaticItem::Kind::Pad && it.kind != StaticItem::Kind::FixedCopper) return;
        if (it.layer >= 0 && it.layer != layer) return;
        if (it.net < 0 || it.net == net) return;
        double sd = 0.0, sp = 0.0;
        if (!policy_.pair_soft_keep_away(net, it.net, sd, sp)) return;
        const double d = dist_point_shape(pt, it.shape);
        if (d < sd) total_pen += sp * (1.0 - d / sd);
    });

    // 2. Currently routed copper of soft keep-away partner nets (canonical sorted adjacency).
    for (const auto& edge : policy_.keep_away_adj[static_cast<std::size_t>(net)]) {
        if (edge.soft_dist_um <= 0.0 || edge.soft_penalty <= 0.0) continue;
        const int other = edge.other;
        const NetState& ost = state_of(cx, other);
        if (ost.conns.empty()) continue;
        const int r_cells = detail::ceil_to_cell(edge.soft_dist_um / g_) + 1;
        if ((!cx.ov || !cx.ov->has_net(other)) && net_stamped_[static_cast<std::size_t>(other)]) {
            const auto& ob = net_box_[static_cast<std::size_t>(other)];
            if (x + r_cells < ob[0] || x - r_cells > ob[2] || y + r_cells < ob[1] || y - r_cells > ob[3]) continue;
        }
        double min_d = edge.soft_dist_um;
        for (const auto& c : ost.conns) {
            const std::size_t sz = c.nodes.size();
            for (std::size_t k = 0; k < sz; ++k) {
                int l0, x0, y0;
                decode(c.nodes[k], l0, x0, y0);
                const bool is_via = (k + 1 < sz && node_l(c.nodes[k + 1]) != l0);
                if (is_via) {
                    const double d = len2(x0 - x, y0 - y) * g_;
                    if (d < min_d) min_d = d;
                    continue;
                }
                if (l0 != layer) continue;
                if (k + 1 < sz) {
                    int l1, x1, y1;
                    decode(c.nodes[k + 1], l1, x1, y1);
                    if (l1 == layer) {
                        const double d = dist_point_segment(pt, center(x0, y0), center(x1, y1));
                        if (d < min_d) min_d = d;
                        continue;
                    }
                }
                const double d = len2(x0 - x, y0 - y) * g_;
                if (d < min_d) min_d = d;
            }
        }
        if (min_d < edge.soft_dist_um) {
            total_pen += edge.soft_penalty * (1.0 - min_d / edge.soft_dist_um);
        }
    }

    // 3. Soft quiet_keep_away static pour/pad envelopes (including adjacent-layer projection).
    if (policy_.sense_quiet_active) {
        auto score_quiet_rules = [&](const std::vector<detail::PolicyContext::QuietRuleResolved>& qrules) {
            for (const auto& qr : qrules) {
                if (qr.hard || qr.min_clearance_um <= 0.0 || qr.soft_penalty <= 0.0) continue;
                for (const auto& ss : qr.static_shapes) {
                    const bool layer_ok =
                        (layer >= ss.from_layer && layer <= ss.to_layer) || qr.all_layers_projection ||
                        (qr.adjacent_layer_guard &&
                         (std::abs(layer - ss.from_layer) <= 1 || std::abs(layer - ss.to_layer) <= 1));
                    if (!layer_ok) continue;
                    const double d = dist_point_shape(pt, ss.shape);
                    if (d < qr.min_clearance_um) total_pen += qr.soft_penalty * (1.0 - d / qr.min_clearance_um);
                }
            }
        };
        if (policy_.net_has_quiet_rules(net)) score_quiet_rules(policy_.quiet_rules_by_net[static_cast<std::size_t>(net)]);
        if (policy_.is_sense_tap_net(net)) {
            for (const auto& si : policy_.sense_tap_by_net[static_cast<std::size_t>(net)]) {
                if (cx.route_pad == si.sense_pad_k) score_quiet_rules(si.quiet_rules);
            }
        }
    }
    return static_cast<float>(total_pen);
}

bool GridRouter::edge_ok_ro(detail::QueryScratch& qs, int net, int n, int d) const {
    const int nb = n + kDy[d] * nx_ + kDx[d];
    if (edge_slot_[n] >= 0) {
        const int32_t cached = edge_val_[static_cast<std::size_t>(edge_slot_[n]) * 8 + d].load(std::memory_order_relaxed);
        if (cached != kUnknown) return cached == kFree || cached == net;
    } else if (edge_slot_[nb] >= 0) {
        const int32_t cached =
            edge_val_[static_cast<std::size_t>(edge_slot_[nb]) * 8 + ((d + 4) & 7)].load(std::memory_order_relaxed);
        if (cached != kUnknown) return cached == kFree || cached == net;
    }
    const int lo = std::min(n, nb), hi = std::max(n, nb);
    return exact_ok_ro(qs, net, node_l(lo), center(node_x(lo), node_y(lo)), center(node_x(hi), node_y(hi)), w_def_);
}

int32_t GridRouter::exact_via_blocker_at(detail::QueryScratch& qs, Vec2 pos, double diameter, double drill,
                                         double clearance, double exact_reach) const {
    if (!b_.boundaries.empty() && !b_.inside_outline(pos)) return kBlocked;
    const double r_via = diameter / 2.0;
    const double c = clearance + sx_;
    const Box qq{pos.x - exact_reach, pos.y - exact_reach, pos.x + exact_reach, pos.y + exact_reach};
    int32_t res = kFree;
    index_.query(qq, qs, [&](int i) -> bool {
        const StaticItem& it = items_[i];
        const Box& ib = index_.box(i);
        if (it.rule_area) {
            if (it.kind == StaticItem::Kind::WireKeepout ||
                dist_point_shape(pos, it.shape) >= r_via + it.clearance - 1e-6)
                return true;
            res = kBlocked;
            return false;
        }
        switch (it.kind) {
            case StaticItem::Kind::WireKeepout:
                return true;  // vias may pass through wire keepouts
            case StaticItem::Kind::Edge: {
                const double need = r_via + std::max(opt_.edge_clearance_um, kZeroGap) + 1e-6;
                if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need || ib.y0 > pos.y + need)
                    return true;
                if (dist_point_shape(pos, it.shape) <= need) {
                    res = kBlocked;
                    return false;
                }
                return true;
            }
            case StaticItem::Kind::ViaKeepout: {
                const double need = r_via + std::max(c, kZeroGap) + 1e-6;
                if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need || ib.y0 > pos.y + need)
                    return true;
                if (dist_point_shape(pos, it.shape) <= need) {
                    res = kBlocked;
                    return false;
                }
                return true;
            }
            case StaticItem::Kind::Keepout: {
                const double need =
                    std::max(r_via + std::max(c, kZeroGap), drill > 0 ? drill / 2.0 + opt_.hole_clearance_um : 0.0) + 1e-6;
                if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need || ib.y0 > pos.y + need)
                    return true;
                if (dist_point_shape(pos, it.shape) <= need) {
                    res = kBlocked;
                    return false;
                }
                return true;
            }
            case StaticItem::Kind::MaskKeepout: {
                const double need = r_via + std::max({it.clearance, it.mask_via_clearance, kZeroGap}) + 1e-6;
                if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need || ib.y0 > pos.y + need)
                    return true;
                if (dist_point_shape(pos, it.shape) > need) return true;
                const int owner = it.net >= 0 ? it.net : -1;
                if (owner < 0 || (res != kFree && res != owner)) {
                    res = kBlocked;
                    return false;
                }
                res = owner;
                return true;
            }
            case StaticItem::Kind::Pad:
            case StaticItem::Kind::FixedCopper: {
                const double need_cu = r_via + std::max({c, it.clearance, kZeroGap}) + 1e-6;
                const double need_h = drill > 0 ? drill / 2.0 + std::max(opt_.hole_clearance_um, it.pad_floor) + 1e-6 : 0.0;
                const double need_h2h = (drill > 0 && (it.drill > 0 || it.pad_hole)) ? drill / 2.0 + opt_.hole_gap(false) + 1e-6 : 0.0;
                const double need_ml = it.multilayer ? r_via + 1e-3 + 1e-6 : 0.0;
                const double max_need = std::max({need_cu, need_h, need_h2h, need_ml});
                if (ib.x1 < pos.x - max_need || ib.x0 > pos.x + max_need || ib.y1 < pos.y - max_need || ib.y0 > pos.y + max_need)
                    return true;
                if (drill > 0 && it.drill > 0 &&
                    norm(pos - it.shape.a) <= (drill + it.drill) / 2.0 + opt_.hole_to_hole_um + 1e-6) {
                    res = kBlocked;
                    return false;
                }
                const double d = dist_point_shape(pos, it.shape);
                if (it.pad_hole && drill > 0 && d <= drill / 2.0 + opt_.hole_to_hole_um + 1e-6) {
                    res = kBlocked;
                    return false;
                }
                if (it.multilayer && d <= r_via + 1e-3 + 1e-6) {
                    res = kBlocked;
                    return false;
                }
                const bool near_hole =
                    drill > 0 && ((it.drill > 0 && norm(pos - it.shape.a) <= (drill + it.drill) / 2.0 + opt_.hole_gap(false) + 1e-6) ||
                                  (it.pad_hole && d <= drill / 2.0 + opt_.hole_gap(false) + 1e-6));
                if (!near_hole && d > std::max(need_cu, need_h)) return true;
                const int owner = it.net >= 0 ? it.net : -1;
                if (owner < 0 || (res != kFree && res != owner)) {
                    res = kBlocked;
                    return false;
                }
                res = owner;
                return true;
            }
        }
        return true;
    });
    return res;
}

bool GridRouter::via_static_ok(int net, int x, int y) const {
    if (policy_.net_layers_active && policy_.allowed_layer_count(net) < 2) return false;
    const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
    const NetPlan& p = plans_[net];
    const ViaClass& vc = via_classes_[p.via_class];
    const ViaClass::Site st = vc.sites[c];
    bool ok = false;
    if (st == ViaClass::Site::Free) {
        ok = true;
    } else if (st == ViaClass::Site::ExactStatic) {
        ok = vc.exact_permits(c, net);
    } else {
        if (no_via_[c] || !vc.mask_permits(c, net)) return false;
        const DiskSpans& vdisk = disk_of(p.via_disk);
        ok = true;
        for (int l = 0; l < nl_; ++l) {
            if (!static_ok(net, l, x, y, vdisk)) {
                ok = false;
                break;
            }
        }
    }
    if (!ok) return false;
    if (opt_.regional_stacks && !opt_.regional_stacks->check(make_kicad_via(b_, net, p.via, center(x, y))).legal())
        return false;
    if (policy_.dru_active || policy_.keep_away_hard_active) {
        // A new scratch for each site would clear a mark for each static item.
        thread_local detail::QueryScratch qs;
        if (!via_policy_static_ok(qs, net, center(x, y), p.via_dia, p.via_drill, 0, nl_ - 1, ViaKind::Through))
            return false;
    }
    return true;
}

// A via can cross a guarded layer even if neither endpoint is on it.
bool GridRouter::quiet_via_blocked(const Ctx& cx, Vec2 pos, LayerSpan span, double diameter) const {
    for (const auto& obstacle : cx.quiet_via_obstacles) {
        if (span.to < obstacle.layers.from || span.from > obstacle.layers.to) continue;
        const double reach = obstacle.clearance + 0.5 * diameter;
        if (obstacle.bounds.inflated(reach).contains(pos) && dist_point_shape(pos, obstacle.shape) <= reach)
            return true;
    }
    return false;
}

bool GridRouter::quiet_via_blocked(const Ctx& cx, int net, int x, int y) const {
    if (cx.quiet_via_obstacles.empty()) return false;
    const auto& via = b_.vias[plans_[net].via];
    return quiet_via_blocked(cx, center(x, y), effective_via_span(b_, via), via.diameter);
}

bool GridRouter::via_ok_ro(const Ctx& cx, int net, int x, int y) const {
    const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
    if (no_via_[c] || cx.sites.get(x, y).own) return false;
    const NetPlan& p = plans_[net];
    const ViaClass& vc = via_classes_[p.via_class];
    const bool ok = via_static_ok(net, x, y) && !quiet_via_blocked(cx, net, x, y);
    if (!ok || !is_hard(cx)) return ok;
    const int bx0 = std::max(0, x - vc.r) >> 3;
    const int bx1 = std::min(nx_ - 1, x + vc.r) >> 3;
    const int by0 = std::max(0, y - vc.r) >> 3;
    const int by1 = std::min(ny_ - 1, y + vc.r) >> 3;
    const uint8_t* ov_blk = cx.ov ? cx.ov->blk_dirty.data() : nullptr;
    bool any_blk = false;
    const bool um = use_margin(cx);
    const uint16_t* blk = um ? blk_nz_m_.data() : blk_nz_.data();
    for (int by = by0; by <= by1 && !any_blk; ++by) {
        const std::size_t broff = static_cast<std::size_t>(by) * blk_nx_;
        const uint16_t* brow = blk + broff;
        for (int bx = bx0; bx <= bx1; ++bx)
            if (brow[bx] != 0 || (ov_blk && ov_blk[broff + static_cast<std::size_t>(bx)] != 0)) {
                any_blk = true;
                break;
            }
    }
    if (!any_blk) {
        if (extra_via_hole_check())
            return !vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx);
        return true;
    }
    const bool center_hit = p.via_dia >= w_def_ - 1e-9 && site_occ_exact_ctx(cx, c, x, y) > 0;
    if (center_hit) return false;
    bool hit = um ? site_occ_margin_ctx(cx, c, x, y) : (site_occ_exact_ctx(cx, c, x, y) > 0);
    if (!hit) {
        const bool interior = x >= vc.r && y >= vc.r && x < nx_ - vc.r && y < ny_ - vc.r;
        for (const auto& sp : via_spans(vc)) {
            const int yy = y + sp.dy;
            if (!interior && (yy < 0 || yy >= ny_)) continue;
            const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
            const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
            const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
            for (int xx = x0; xx <= x1; ++xx) {
                const std::size_t cc = rbase + static_cast<std::size_t>(xx);
                if (um ? site_occ_margin_ctx(cx, cc, xx, yy) : (site_occ_exact_ctx(cx, cc, xx, yy) > 0)) {
                    hit = true;
                    break;
                }
            }
            if (hit) break;
        }
    }
    if (!hit) {
        if (extra_via_hole_check())
            return !vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx);
        return true;
    }
    if (p.via_padded || p.via_dia < w_def_ - 1e-9)
        return !vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx);
    return false;
}

void GridRouter::record_target_failure(Ctx& cx, int net, int rx0, int ry0, int rx1, int ry1,
                                       long long search_exp) const {
    static constexpr long long kTargetFloodCap = 100'000;
    const std::size_t total_nodes = static_cast<std::size_t>(nl_) * layer_cells_;
    if (cx.tflood_seen.size() != total_nodes) {
        cx.tflood_seen.assign(total_nodes, 0);
        cx.tflood_gen = 0;
    }
    if (++cx.tflood_gen == 0) {
        std::fill(cx.tflood_seen.begin(), cx.tflood_seen.end(), 0);
        cx.tflood_gen = 1;
    }
    const uint32_t gen = cx.tflood_gen;
    const NetPlan& p = plans_[net];
    const uint32_t u_net = static_cast<uint32_t>(net);
    const bool single = disk_single(p.track_disk);
    const int layer_stride = static_cast<int>(layer_cells_);
    const int step_n[8] = {1, nx_ + 1, nx_, nx_ - 1, -1, -nx_ - 1, -nx_, -nx_ + 1};

    auto cell_legal = [&](int n, int l, int x, int y) -> bool {
        if (cx.corr_on &&
            cx.corr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(y))) * cnx_ +
                    div_cf_.div(static_cast<uint32_t>(x))] != cx.corr_gen)
            return false;
        if (cx.forbid_on && cx.forbid.get(l, x, y) == cx.forbid_gen) return false;
        const uint8_t nf = cx.nodes.get(l, x, y).flags;
        const bool term = (nf & kFlagTerm) != 0;
        const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
        const auto& disk = disk_of(narrow ? p.neck_disk : p.track_disk);
        const bool one = narrow ? disk.single : single;
        const uint32_t sc = static_cell_[n];
        if (!term) {
            if (one) {
                if (!cell_track_ok(sc, u_net)) return false;
            } else {
                const bool near_obs = !has_wide_ ? (narrow && ((sc & kStaticNear) != 0)) : ((sc & kStaticNearWide) != 0);
                if (!near_obs && !static_and_wire_ok(net, l, x, y, disk)) return false;
            }
        }
        if (is_hard(cx)) {
            const int occ = one ? cell_occ_ctx(cx, static_cast<std::size_t>(n))
                                : track_occupancy(net, l, x, y, narrow, false, &cx);
            if (occ > 0) return false;
        }
        return true;
    };

    auto track_move_legal = [&](int u, int d_uv, int v, int l, int ux, int uy, int vx, int vy) -> bool {
        if (!cell_legal(u, l, ux, uy)) return false;
        const uint8_t uf = cx.nodes.get(l, ux, uy).flags, vf = cx.nodes.get(l, vx, vy).flags;
        const bool term_u = (uf & kFlagTerm) != 0, term_v = (vf & kFlagTerm) != 0;
        const bool narrow_u = p.has_neck && ((uf & kFlagNeck) != 0);
        const bool narrow_v = p.has_neck && ((vf & kFlagNeck) != 0);
        const bool narrow_seg = narrow_u || narrow_v;
        const bool one_v = narrow_v ? disk_single(p.neck_disk) : single;
        const uint32_t sc_or = static_cell_[u] | static_cell_[v];
        const bool exact_narrow =
            !one_v && (!has_wide_ ? (narrow_seg && ((sc_or & kStaticNear) != 0)) : ((sc_or & kStaticNearWide) != 0));
        if (term_u || term_v || exact_narrow)
            return exact_ok_ro(cx.tflood_qs, net, l, center(ux, uy), center(vx, vy), narrow_seg ? w_def_ : p.w);
        if ((narrow_seg ? p.neck_exact_edges : p.exact_edges) && (sc_or & kStaticNear))
            return edge_ok_ro(cx.tflood_qs, net, u, d_uv);
        return true;
    };

    cx.tflood_q.clear();
    long long reached = 0;
    for (int gn : cx.marked_goals) {
        int gl, gx, gy;
        decode(gn, gl, gx, gy);
        if (gx < rx0 || gx > rx1 || gy < ry0 || gy > ry1) continue;
        if (cx.tflood_seen[gn] == gen) continue;
        if (!cell_legal(gn, gl, gx, gy)) continue;
        cx.tflood_seen[gn] = gen;
        cx.tflood_q.push_back({gn, -1, 0});
        if (++reached > kTargetFloodCap) break;
    }

    const int via_steps = p.via >= 0 ? detail::ceil_to_cell(p.via_spacing / g_) + 2 : 0;
    auto flood_via_near = [&](int start_idx, int x, int y) -> bool {
        int steps = via_steps;
        for (int idx = start_idx; idx >= 0 && steps-- > 0;) {
            const Ctx::TFloodNode& fn = cx.tflood_q[static_cast<std::size_t>(idx)];
            if (fn.via && len2(node_x(fn.node) - x, node_y(fn.node) - y) * g_ <
                              own_via_spacing(p, x, y, node_x(fn.node), node_y(fn.node))) return true;
            idx = fn.parent_idx;
        }
        return false;
    };

    std::size_t head = 0;
    while (head < cx.tflood_q.size() && reached <= kTargetFloodCap) {
        const std::size_t cur = head++;
        const int v = cx.tflood_q[cur].node;
        const uint8_t cur_via = cx.tflood_q[cur].via;
        int l, x, y;
        decode(v, l, x, y);
        if (l >= 32 || !(cx.no_track_layers & (1u << l))) {
            for (int d = 0; d < 8; ++d) {
                const int ux = x + kDx[d], uy = y + kDy[d];
                if (ux < rx0 || ux > rx1 || uy < ry0 || uy > ry1) continue;
                const int u = v + step_n[d];
                if (cx.tflood_seen[u] == gen) continue;
                if (!track_move_legal(u, (d + 4) & 7, v, l, ux, uy, x, y)) continue;
                cx.tflood_seen[u] = gen;
                cx.tflood_q.push_back({u, static_cast<int>(cur), 0});
                if (++reached > kTargetFloodCap) break;
            }
        }
        if (!cx.forbid_vias && reached <= kTargetFloodCap && p.via >= 0 && nl_ > 1 && !cur_via && via_ok_ro(cx, net, x, y) &&
            !flood_via_near(static_cast<int>(cur), x, y)) {
            const uint8_t vf = cx.nodes.get(l, x, y).flags;
            const bool term_v = (vf & kFlagTerm) != 0;
            const bool narrow_v = p.has_neck && ((vf & kFlagNeck) != 0);
            const bool one_v = narrow_v ? disk_single(p.neck_disk) : single;
            bool dest_ok = true;
            if (!term_v && !one_v)
                dest_ok = static_and_wire_ok(net, l, x, y, disk_of(narrow_v ? p.neck_disk : p.track_disk));
            if (dest_ok) {
                for (int lu = 0; lu < nl_; ++lu) {
                    if (lu == l) continue;
                    const int u = v + (lu - l) * layer_stride;
                    if (cx.tflood_seen[u] == gen) continue;
                    if (!cell_legal(u, lu, x, y)) continue;
                    cx.tflood_seen[u] = gen;
                    cx.tflood_q.push_back({u, static_cast<int>(cur), 1});
                    if (++reached > kTargetFloodCap) break;
                }
            }
        }
    }

    TargetFailureCounts& tf = cx.target_failures;
    ++tf.failed_searches;
    tf.failed_expansions += search_exp;
    if (reached <= 1'000) {
        ++tf.under_1k;
        tf.under_1k_expansions += search_exp;
    }
    if (reached <= 10'000) {
        ++tf.under_10k;
        tf.under_10k_expansions += search_exp;
    }
    if (reached <= kTargetFloodCap) {
        ++tf.under_100k;
        tf.under_100k_expansions += search_exp;
    } else {
        ++tf.over_100k;
        tf.over_100k_expansions += search_exp;
    }
}

int32_t GridRouter::exact_blocker(Ctx& cx, int layer, Vec2 a, Vec2 b, double w, double c) const {
    // exact_ok's own query and distances, kept in step with it: what differs is that every item
    // in reach is looked at, so that the answer serves any net of the class.
    const double reach = std::max({c + sx_, opt_.edge_clearance_um, c_def_ + sx_, max_item_clearance_}) + w / 2 + 2 * g_;
    const double seg_x0 = std::min(a.x, b.x), seg_x1 = std::max(a.x, b.x);
    const double seg_y0 = std::min(a.y, b.y), seg_y1 = std::max(a.y, b.y);
    Box qq{seg_x0 - reach, seg_y0 - reach, seg_x1 + reach, seg_y1 + reach};
    int32_t res = kFree;
    index_.query(qq, cx.qs, [&](int i) -> bool {
        const StaticItem& it = items_[i];
        if (it.layer >= 0 && it.layer != layer) return true;
        if (it.kind == StaticItem::Kind::ViaKeepout) return true;
        const double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w / 2
                            : (it.rule_area || it.kind == StaticItem::Kind::MaskKeepout) ? it.clearance + w / 2
                            : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout)
                                ? c + sx_ + w / 2
                                : std::max(c + sx_, it.clearance) + w / 2;
        const Box& ib = index_.box(i);
        if (ib.x1 < seg_x0 - need || ib.x0 > seg_x1 + need || ib.y1 < seg_y0 - need || ib.y0 > seg_y1 + need) return true;
        if (!segment_closer_than(a, b, it.shape, need - 1e-6)) return true;
        // exact_ok lets a net past its own pads, fixed copper and single-net mask openings, and nothing else.
        const int owner = ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
                            it.kind == StaticItem::Kind::MaskKeepout) &&
                           it.net >= 0)
                              ? it.net
                              : -1;
        if (owner < 0 || (res != kFree && res != owner)) {
            res = kBlocked;
            return false;
        }
        res = owner;
        return true;
    });
    if (res == kBlocked) return res;
    if (!b_.boundaries.empty() && (!b_.inside_outline(a) || !b_.inside_outline(b))) return kBlocked;
    return res;
}

bool GridRouter::class_edge_ok(Ctx& cx, int net, int n, int d, bool narrow) const {
    const NetPlan& p = plans_[net];
    const int k = narrow ? p.neck_exact_class : p.exact_class;
    const int nb = n + kDy[d] * nx_ + kDx[d];
    // A net with no class here (a default-class net taken through the general loop by
    // --count-cost-first) keeps nothing: it asks exact_ok as it always did, which stops at the
    // first obstacle in the way and counts itself.
    if (k < 0)
        return exact_ok(cx, net, node_l(n), center(node_x(n), node_y(n)), center(node_x(nb), node_y(nb)), narrow ? w_def_ : p.w);
    ++cx.exact_checks;
    std::atomic<int32_t>* v = nullptr;
    if (k >= 0) {
        ExactClass& ec = exact_classes_[static_cast<std::size_t>(k)];
        const int32_t sn = class_slot(n);
        if (sn >= 0) {
            v = &ec.val[static_cast<std::size_t>(sn) * 8 + d];
        } else {
            const int32_t sb = class_slot(nb);
            if (sb >= 0) v = &ec.val[static_cast<std::size_t>(sb) * 8 + ((d + 4) & 7)];
        }
        if (v && !opt_.self_check) {
            const int32_t r = v->load(std::memory_order_relaxed);
            if (r != kUnknown) return r == kFree || r == net;
        }
    }
    if (opt_.self_check) {
        // The answer kept (or made now, the ends in the kept order) against exact_ok as the
        // search called it before there was anything kept: from n to its neighbour.
        int32_t r = v ? v->load(std::memory_order_relaxed) : kUnknown;
        if (r == kUnknown) {
            ++cx.class_edge_misses;
            const int lo = std::min(n, nb), hi = std::max(n, nb);
            r = exact_blocker(cx, node_l(lo), center(node_x(lo), node_y(lo)), center(node_x(hi), node_y(hi)),
                              narrow ? w_def_ : p.w, p.c);
            if (v) v->store(r, std::memory_order_relaxed);
        }
        const bool kept = r == kFree || r == net;
        const long long before = cx.exact_checks;
        const bool fresh = exact_ok(cx, net, node_l(n), center(node_x(n), node_y(n)), center(node_x(nb), node_y(nb)),
                                    narrow ? w_def_ : p.w);
        cx.exact_checks = before;
        ++cx.self_class_compared;
        cx.self_class_bad += kept != fresh ? 1 : 0;
        return kept;
    }
    ++cx.class_edge_misses;
    // The ends in one order whoever asks, as edge_blocker: the answer kept must not depend on
    // the direction of the move that first needed it.
    const int lo = std::min(n, nb), hi = std::max(n, nb);
    const Vec2 a = center(node_x(lo), node_y(lo)), b = center(node_x(hi), node_y(hi));
    const int32_t r = exact_blocker(cx, node_l(lo), a, b, narrow ? w_def_ : p.w, p.c);
    if (v) v->store(r, std::memory_order_relaxed);
    return r == kFree || r == net;
}

int32_t GridRouter::disk_blocker(int l, int x, int y, const DiskSpans& disk) const {
    int32_t res = kFree;
    const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
    for (const auto& sp : disk.spans) {
        const int yy = y + sp.dy;
        if (yy < 0 || yy >= ny_) return kBlocked;
        const int x0 = x + sp.dx0, x1 = x + sp.dx1;
        if (x0 < 0 || x1 >= nx_) return kBlocked;
        const uint32_t* row = static_cell_.data() + lbase + static_cast<std::size_t>(yy) * nx_;
        for (int xx = x0; xx <= x1; ++xx) {
            const uint32_t sc = row[xx];
            if (sc & kStaticWireBlock) return kBlocked;
            const uint32_t own = cell_owner(sc);
            if (own == kCellFree) continue;
            if (own == kCellBlocked) return kBlocked;
            if (res != kFree && res != static_cast<int32_t>(own)) return kBlocked;
            res = static_cast<int32_t>(own);
        }
    }
    return res;
}

int32_t GridRouter::disk_value(Ctx& cx, int k, int l, int x, int y) const {
    DiskClass& dc = disk_classes_[static_cast<std::size_t>(k)];
    std::atomic<int32_t>& v = dc.val[idx(l, x, y)];
    int32_t r = v.load(std::memory_order_relaxed);
    if (r == kUnknown) {
        ++cx.disk_misses;
        r = disk_blocker(l, x, y, disk_of(dc.disk_id));
        v.store(r, std::memory_order_relaxed);
    }
    return r;
}

bool GridRouter::class_disk_ok(Ctx& cx, int net, int l, int x, int y, bool narrow) const {
    const NetPlan& p = plans_[net];
    const int k = narrow ? p.neck_disk_class : p.disk_class;
    const DiskSpans& disk = disk_of(narrow ? p.neck_disk : p.track_disk);
    if (k < 0) return static_and_wire_ok(net, l, x, y, disk);
    ++cx.disk_lookups;
    DiskClass& dc = disk_classes_[static_cast<std::size_t>(k)];
    std::atomic<int32_t>& v = dc.val[idx(l, x, y)];
    int32_t r = v.load(std::memory_order_relaxed);
    if (r == kUnknown) {
        ++cx.disk_misses;
        r = disk_blocker(l, x, y, disk_of(dc.disk_id));
        v.store(r, std::memory_order_relaxed);
    }
    if (opt_.self_check) {
        ++cx.self_class_compared;
        cx.self_class_bad += (r == kFree || r == net) != static_and_wire_ok(net, l, x, y, disk) ? 1 : 0;
    }
    return r == kFree || r == net;
}

void GridRouter::begin_class_memo(Ctx& cx, int net) const {
    const NetPlan& p = plans_[net];
    const bool want[2] = {!disk_single(p.track_disk), p.has_neck && !disk_single(p.neck_disk)};
    for (int which = 0; which < 2; ++which)
        if (want[which] && cx.occ_memo[which].empty()) {
            if (use_paged_scratch_) cx.occ_memo[which].init(nl_, nx_, ny_, &pages_, "class_occ");
            else cx.occ_memo[which].init_flat(nl_, nx_, ny_, &pages_, "class_occ");
        }
    // A new generation whenever what the answers were read from may have changed: the maps (a
    // stamp), which of the two maps is read (hard_), or the net (its disks).
    const long long epoch = cx.ov ? cx.ov->epoch : map_epoch_;
    const bool margin = use_margin(cx);
    if (!cx.own_stamp_on && cx.occ_epoch == epoch && cx.occ_hard == margin && cx.occ_net == net) return;
    cx.occ_epoch = epoch;
    cx.occ_hard = margin;
    cx.occ_net = net;
    if (use_paged_scratch_) {
        for (auto& memo : cx.occ_memo)
            if (memo.allocated_tiles() >= cx.limits.occ_recycle_tiles)
                memo.recycle_warm(cx.limits.occ_retain_bytes, cx.limits.occ_high_water_bytes);
    }
    if (++cx.occ_gen == 0) {
        for (auto& memo : cx.occ_memo) memo.clear_values();
        cx.occ_gen = 1;
    }
}

int GridRouter::class_occupancy(Ctx& cx, int net, int l, int x, int y, int which, bool narrow) const {
    // Reached for a cell not yet asked about in this generation (and for every cell under the
    // self-check, which compares what is kept with the walk).
    Ctx::OccMemo& m = cx.occ_memo[which].mut(l, x, y);
    if (m.gen == cx.occ_gen) {
        ++cx.self_class_compared;
        cx.self_class_bad += m.val != track_occupancy(net, l, x, y, narrow, false, &cx) ? 1 : 0;
        return m.val;
    }
    ++cx.occ_misses;
    const int occ = track_occupancy(net, l, x, y, narrow, false, &cx);
    m.gen = cx.occ_gen;
    m.val = static_cast<uint16_t>(occ);
    return occ;
}

void GridRouter::allocate() {
#ifdef KR_NATIVE_GPU
    gpu_prices_.configure();
#endif
    std::size_t n = static_cast<std::size_t>(nl_) * nx_ * ny_;
    std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
    layer_cells_ = layer_cells;
    count_.assign(n, 0);
    count_m_.assign(n, 0);
    site_occ_.assign(layer_cells, 0);
    site_m_nz_.assign(layer_cells, 0);
    blk_nx_ = (nx_ + 7) >> 3;
    blk_ny_ = (ny_ + 7) >> 3;
    blk_nz_.assign(static_cast<std::size_t>(blk_nx_) * blk_ny_, 0);
    blk_nz_m_.assign(static_cast<std::size_t>(blk_nx_) * blk_ny_, 0);
    blk_nz_h_.assign(static_cast<std::size_t>(blk_nx_) * blk_ny_, 0);
    stamp_mark_.assign(n, 0);
    stamp_touched_.clear();
    net_box_.assign(states_.size(), {nx_, ny_, -1, -1});
    net_stamped_.assign(states_.size(), 0);
    allocate_exact_index();
    net_conflicts_.assign(states_.size(), 0);
    hist_.assign(n, 0.0f);
    ++monotonic_reset_gen_;
    // Plan item 23: a fresh change stamp and tables of identities for this run.
    grid_stamp_.reset(nx_, ny_, search_read_reach());
    seen_exact_.reset(kSearchTableBits);
    seen_content_.reset(kSearchTableBits);
    // Hybrid flat vs 32x32 tile-paged per-worker search scratch (plan item 75, Step MC3b):
    // compute exact flat whole-board worker capacity first. Use flat scratch whenever flat_fit
    // already satisfies `want` (zero indirection overhead on 1t and small/medium boards); activate
    // tile-paged scratch only when flat scratch would clamp worker concurrency below `want` (or
    // under RouterOptions::force_paged_scratch in unit tests) and paging actually unlocks more
    // workers.
    int occ_tables = 0;
    {
        bool track = false, neck = false;
        for (const auto& p : plans_)
            if (p.routable) {
                track = track || !disk_single(p.track_disk);
                neck = neck || !disk_single(p.neck_disk);
            }
        occ_tables = (track ? 1 : 0) + (neck ? 1 : 0);
    }
    int want = opt_.threads > 0 ? opt_.threads : detail::default_wave_threads();
    // No more contexts than can ever be busy: a batch holds at most batch_size nets. A first
    // pass routed at once (first_pass_at_once) is not held to its batches: every net of it can
    // be busy, whatever the batch size, so there the nets alone are the limit. (Whether that
    // pass will be routed at once is not known here; a context no worker uses is never filled.)
    int routable = 0;
    for (const auto& p : plans_) routable += p.routable ? 1 : 0;
    want = std::min(want, std::max(1, routable));
    if (!opt_.first_pass_at_once && !opt_.wide_batch) want = std::min(want, std::max(1, opt_.batch_size));

    detail::PagedScratchInput ps_in;
    ps_in.nl = nl_;
    ps_in.nx = nx_;
    ps_in.ny = ny_;
    ps_in.cf = cf_;
    ps_in.cnx = cnx_;
    ps_in.cny = cny_;
    ps_in.hsx = hsx_;
    ps_in.hsy = hsy_;
    ps_in.occ_tables = occ_tables;
    ps_in.want = want;
    ps_in.max_scratch_mb = opt_.max_scratch_mb;
    ps_in.force_paged = opt_.force_paged_scratch;
    ps_in.global_route = opt_.global_route;
    ps_in.worker_heur = opt_.wide_batch || opt_.parallel_endgame || opt_.rnd_decompose ||
                        opt_.explain_unrouted || !boxed_via_cells_.empty();
    ps_in.node_sizeof = sizeof(NodeRec) + (partial_vias_active_ ? sizeof(Ctx::PartialViaMeta) : 0u);
    ps_in.site_sizeof = sizeof(SiteRec);
    ps_in.occ_sizeof = sizeof(Ctx::OccMemo);
    ps_in.forbid_sizeof = sizeof(uint32_t);
    ps_in.fheur_sizeof = 8u;

    const detail::PagedScratchPlan plan = detail::plan_paged_scratch(ps_in);
    use_paged_scratch_ = plan.use_paged;
    threads_ = plan.workers;

    auto copy_limits = [](const detail::PagedScratchLimits& src) -> Ctx::ScratchLimits {
        Ctx::ScratchLimits dst;
        dst.node_recycle_tiles = src.node_recycle_tiles;
        dst.node_retain_bytes = src.node_retain_bytes;
        dst.node_high_water_bytes = src.node_high_water_bytes;
        dst.site_recycle_tiles = src.site_recycle_tiles;
        dst.site_retain_bytes = src.site_retain_bytes;
        dst.site_high_water_bytes = src.site_high_water_bytes;
        dst.occ_recycle_tiles = src.occ_recycle_tiles;
        dst.occ_retain_bytes = src.occ_retain_bytes;
        dst.occ_high_water_bytes = src.occ_high_water_bytes;
        dst.forbid_recycle_tiles = src.forbid_recycle_tiles;
        dst.forbid_retain_bytes = src.forbid_retain_bytes;
        dst.forbid_high_water_bytes = src.forbid_high_water_bytes;
        dst.fheur_recycle_tiles = src.fheur_recycle_tiles;
        dst.fheur_retain_bytes = src.fheur_retain_bytes;
        dst.fheur_high_water_bytes = src.fheur_high_water_bytes;
        return dst;
    };
    scratch_limits_ = copy_limits(plan.worker_limits);
    ctx_.clear();
    ctx_.resize(static_cast<std::size_t>(threads_));
    // Only the routing thread's context is filled here. Each other one is 20 bytes or more a
    // node, and a worker that never routes a net (a board whose batches are small) never pays
    // for it: worker_ctx fills it on first use. Backward heuristic tables (`heur`, `hterm_sq`,
    // `fheur`) initialize lazily on first activation inside activate_coarse_heuristic_impl().
    init_ctx(ctx_[0]);
    ctx_[0].limits = copy_limits(plan.ctx0_limits);
    pool_ = std::make_unique<WorkerPool>(static_cast<std::size_t>(threads_));
    phase_pool_tasks0_ = phase_pool_stolen0_ = 0;
    phase_pool_busy0_.assign(static_cast<std::size_t>(threads_), 0.0);
}

void GridRouter::init_ctx(Ctx& cx) const {
    cx.ready = true;
    cx.limits = scratch_limits_;
    if (use_paged_scratch_) {
        cx.nodes.init(nl_, nx_, ny_, &pages_, "nodes");
        cx.sites.init(nx_, ny_, &pages_, "sites");
        if (partial_vias_active_) cx.via_meta.init(nl_, nx_, ny_, &pages_, "via_meta");
    } else {
        cx.nodes.init_flat(nl_, nx_, ny_, &pages_, "nodes");
        cx.sites.init_flat(nx_, ny_, &pages_, "sites");
        if (partial_vias_active_) cx.via_meta.init_flat(nl_, nx_, ny_, &pages_, "via_meta");
    }
    if (cf_ > 0) {
        std::size_t cn = static_cast<std::size_t>(nl_) * cnx_ * cny_;
        cx.cgcost.assign(cn, 0.0f);
        cx.cparent.assign(cn, -1);
        cx.cseen.assign(cn, 0);
        cx.cgoal.assign(cn, 0);
        cx.corr.assign(static_cast<std::size_t>(cnx_) * cny_, 0);
        if (opt_.global_route) cx.layer_pref.assign(static_cast<std::size_t>(cnx_) * cny_, 0);
    }
    cx.hcache_valid = false;
    cx.heur_mono_valid = false;
    cx.fheur_mono_valid = false;
}

bool GridRouter::static_ok(int net, int l, int x, int y, const DiskSpans& disk) const {
    const uint32_t u_net = static_cast<uint32_t>(net);
    const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
    for (const auto& sp : disk.spans) {
        const int yy = y + sp.dy;
        if (yy < 0 || yy >= ny_) return false;
        const int x0 = x + sp.dx0, x1 = x + sp.dx1;
        if (x0 < 0 || x1 >= nx_) return false;
        const uint32_t* row = static_cell_.data() + lbase + static_cast<std::size_t>(yy) * nx_;
        for (int xx = x0; xx <= x1; ++xx)
            if (!cell_static_ok(row[xx], u_net)) return false;
    }
    return true;
}

bool GridRouter::static_and_wire_ok(int net, int l, int x, int y, const DiskSpans& disk) const {
    const uint32_t u_net = static_cast<uint32_t>(net);
    const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
    for (const auto& sp : disk.spans) {
        const int yy = y + sp.dy;
        if (yy < 0 || yy >= ny_) return false;
        const int x0 = x + sp.dx0, x1 = x + sp.dx1;
        if (x0 < 0 || x1 >= nx_) return false;
        const uint32_t* row = static_cell_.data() + lbase + static_cast<std::size_t>(yy) * nx_;
        for (int xx = x0; xx <= x1; ++xx)
            if (!cell_track_ok(row[xx], u_net)) return false;
    }
    return true;
}

int GridRouter::occupancy(int l, int x, int y, const DiskSpans& disk) const {
    const uint16_t* base = (margin_map() ? count_m_ : count_).data() + static_cast<std::size_t>(l) * layer_cells_;
    const bool interior = x >= disk.reach && y >= disk.reach && x < nx_ - disk.reach && y < ny_ - disk.reach;
    int best = 0;
    for (const auto& sp : disk.spans) {
        const int yy = y + sp.dy;
        if (!interior && (yy < 0 || yy >= ny_)) continue;
        const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
        const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
        const uint16_t* row = base + static_cast<std::size_t>(yy) * nx_;
        for (int xx = x0; xx <= x1; ++xx) best = std::max(best, static_cast<int>(row[xx]));
    }
    return best;
}

int GridRouter::occupancy_exact(int l, int x, int y, const DiskSpans& disk) const {
    const uint16_t* base = count_.data() + static_cast<std::size_t>(l) * layer_cells_;
    const bool interior = x >= disk.reach && y >= disk.reach && x < nx_ - disk.reach && y < ny_ - disk.reach;
    int best = 0;
    for (const auto& sp : disk.spans) {
        const int yy = y + sp.dy;
        if (!interior && (yy < 0 || yy >= ny_)) continue;
        const int x0 = interior ? (x + sp.dx0) : std::max(0, x + sp.dx0);
        const int x1 = interior ? (x + sp.dx1) : std::min(nx_ - 1, x + sp.dx1);
        const uint16_t* row = base + static_cast<std::size_t>(yy) * nx_;
        for (int xx = x0; xx <= x1; ++xx) best = std::max(best, static_cast<int>(row[xx]));
    }
    return best;
}

int GridRouter::track_occupancy(int net, int l, int x, int y, bool narrow, bool exact_only, const Ctx* cx) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const DiskSpans& disk = disk_of(narrow ? p.neck_disk : p.track_disk);
    const bool um = !exact_only && (cx ? use_margin(*cx) : margin_map());
    const bool ctx_mod = cx && (cx->own_stamp_on || cx->ov);
    const std::size_t node = idx(l, x, y);
    if (disk.single) {
        if (ctx_mod) return um ? cell_occ_margin_ctx(*cx, node) : cell_occ_exact_ctx(*cx, node);
        return static_cast<int>((um ? count_m_ : count_)[node]);
    }
    const int occ = um ? (ctx_mod ? occupancy_ctx(*cx, l, x, y, disk) : occupancy(l, x, y, disk))
                       : (ctx_mod ? occupancy_exact_ctx(*cx, l, x, y, disk) : occupancy_exact(l, x, y, disk));
    if (occ == 0) return 0;
    if (!um) {
        if ((ctx_mod ? cell_occ_exact_ctx(*cx, node) : static_cast<int>(count_[node])) > 0) return occ;
        if (!vertex_exact_conflict(net, l, x, y, narrow ? w_def_ : p.w, /*is_via=*/false, /*check_track=*/true, 0.0, cx))
            return 0;
        return occ;
    }
    if ((ctx_mod ? cell_occ_margin_ctx(*cx, node) : static_cast<int>(count_m_[node])) > 0) return occ;
    if (!vertex_exact_conflict(net, l, x, y, narrow ? w_def_ : p.w, /*is_via=*/false, /*check_track=*/true, m_, cx))
        return 0;
    return occ;
}

template <bool Paged>
int GridRouter::via_check_impl(Ctx& cx, int net, int x, int y) {
    const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
    SiteRec& sr = [&]() -> SiteRec& {
        if constexpr (Paged) return cx.sites.mut(x, y);
        else return cx.sites.flat_data()[c];
    }();
    if (sr.seen == cx.search_gen) return sr.occ == 0xFFFF ? -1 : sr.occ;
    sr.seen = cx.search_gen;
    ++cx.via_checks;
    const NetPlan& p = plans_[net];
    const ViaClass& vc = via_classes_[p.via_class];
    // Free sites clear the whole disk on every layer and have no mask restriction; ExactStatic
    // sites (boxed-in SMD pad pockets) use precomputed exact static clearance; other sites check
    // the padded via disk and mask ownership.
    const bool ok = via_static_ok(net, x, y) && !quiet_via_blocked(cx, net, x, y);
    int occ = 0;
    // Occupancy only matters when it can change the outcome: never while sharing is free
    // (pres_ == 0), and in no-sharing mode the first hit decides.
    const bool hard = is_hard(cx);
    const float pres = cur_pres(cx);
    if (ok && (hard || pres > 0)) {
        const int bx0 = std::max(0, x - vc.r) >> 3;
        const int bx1 = std::min(nx_ - 1, x + vc.r) >> 3;
        const int by0 = std::max(0, y - vc.r) >> 3;
        const int by1 = std::min(ny_ - 1, y + vc.r) >> 3;
        const uint16_t* blk = use_margin(cx) ? blk_nz_m_.data() : blk_nz_.data();
        const uint8_t* ov_blk = cx.ov ? cx.ov->blk_dirty.data() : nullptr;
        bool any_blk = false;
        for (int by = by0; by <= by1 && !any_blk; ++by) {
            const std::size_t broff = static_cast<std::size_t>(by) * blk_nx_;
            const uint16_t* brow = blk + broff;
            for (int bx = bx0; bx <= bx1; ++bx)
                if (brow[bx] != 0 || (ov_blk && ov_blk[broff + static_cast<std::size_t>(bx)] != 0)) {
                    any_blk = true;
                    break;
                }
        }
        if (any_blk) {
            const auto& spans = via_spans(vc);
            const bool interior = x >= vc.r && y >= vc.r && x < nx_ - vc.r && y < ny_ - vc.r;
            if (!hard && soft_margin_on_) {
                if (!cx.own_stamp_on && !cx.ov) {
                    occ = detail::disk_max_count(count_m_.data(), site_m_nz_.data(), spans.data(), spans.size(), nl_, nx_,
                                                 ny_, layer_cells_, x, y);
                } else {
                    int m = 0;
                    for (const auto& sp : spans) {
                        const int yy = y + sp.dy;
                        if (!interior && (yy < 0 || yy >= ny_)) continue;
                        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
                        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
                        const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
                        for (int xx = x0; xx <= x1; ++xx) {
                            const std::size_t cc = rbase + xx;
                            const uint8_t os = [&]() {
                                if constexpr (Paged) return cx.sites.get(xx, yy).own_stamp;
                                else return cx.sites.flat_data()[cc].own_stamp;
                            }();
                            if (site_m_nz_[cc] == 0 && !(cx.ov && (os & kSiteOvDirty))) continue;
                            for (int ll = 0; ll < nl_; ++ll) {
                                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                                const int v = cell_occ_margin_ctx_t<Paged>(cx, ii, ll, xx, yy);
                                if (v > m) m = v;
                            }
                        }
                    }
                    occ = m;
                }
            } else if (hard && !is_exact_hard(cx)) {
                if (site_occ_margin_ctx_t<Paged>(cx, c, x, y)) {
                    occ = 1;
                } else {
                    for (const auto& sp : spans) {
                        const int yy = y + sp.dy;
                        if (!interior && (yy < 0 || yy >= ny_)) continue;
                        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
                        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
                        const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
                        for (int xx = x0; xx <= x1; ++xx)
                            if (site_occ_margin_ctx_t<Paged>(cx, rbase + xx, xx, yy)) {
                                occ = 1;
                                break;
                            }
                        if (occ) break;
                    }
                }
                if (occ > 0 && (p.via_padded || p.via_dia < w_def_ - 1e-9)) {
                    const bool center_hit = p.via_dia >= w_def_ - 1e-9 && site_occ_exact_ctx_t<Paged>(cx, c, x, y) > 0;
                    if (!center_hit &&
                        !vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx))
                        occ = 0;
                }
            } else {
                int m = 0;
                const uint16_t* base = site_occ_.data();
                const bool own = cx.own_stamp_on;
                const bool has_ov = cx.ov != nullptr;
                for (const auto& sp : spans) {
                    const int yy = y + sp.dy;
                    if (!interior && (yy < 0 || yy >= ny_)) continue;
                    const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
                    const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
                    const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
                    if (!own && !has_ov) {
                        for (int xx = x0; xx <= x1; ++xx) {
                            const int v = static_cast<int>(base[rbase + xx]);
                            if (v > m) m = v;
                        }
                    } else if (!has_ov) {
                        if constexpr (!Paged) {
                            const SiteRec* const sflat = cx.sites.flat_data();
                            const NodeRec* const nflat = cx.nodes.flat_data();
                            for (int xx = x0; xx <= x1; ++xx) {
                                const std::size_t cc = rbase + xx;
                                int v = static_cast<int>(base[cc]);
                                if (v <= m) continue;
                                if (sflat[cc].own_stamp & 1u) {
                                    v = 0;
                                    for (int ll = 0; ll < nl_; ++ll) {
                                        const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                                        const int lv = static_cast<int>(count_[ii]) -
                                                       ((nflat[ii].flags & kFlagOwnExact) ? 1 : 0);
                                        if (lv > v) v = lv;
                                    }
                                }
                                if (v > m) m = v;
                            }
                        } else {
                            const SiteRec* const* const sdir = cx.sites.dir_data();
                            const std::size_t stx = static_cast<std::size_t>(cx.sites.tx());
                            const std::size_t srow_tile = static_cast<std::size_t>(yy >> detail::kTileShift) * stx;
                            const std::size_t sy_off = static_cast<std::size_t>(yy & detail::kTileMask) << detail::kTileShift;
                            for (int xx = x0; xx <= x1; ++xx) {
                                const std::size_t cc = rbase + xx;
                                int v = static_cast<int>(base[cc]);
                                if (v <= m) continue;
                                const SiteRec* st = sdir[srow_tile + static_cast<std::size_t>(xx >> detail::kTileShift)];
                                if (st && (st[sy_off | static_cast<std::size_t>(xx & detail::kTileMask)].own_stamp & 1u)) {
                                    v = 0;
                                    for (int ll = 0; ll < nl_; ++ll) {
                                        const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                                        const int lv = static_cast<int>(count_[ii]) -
                                                       ((cx.nodes.get(ll, xx, yy).flags & kFlagOwnExact) ? 1 : 0);
                                        if (lv > v) v = lv;
                                    }
                                }
                                if (v > m) m = v;
                            }
                        }
                    } else {
                        for (int xx = x0; xx <= x1; ++xx) {
                            const std::size_t cc = rbase + xx;
                            int v = static_cast<int>(base[cc]);
                            const uint8_t os = [&]() {
                                if constexpr (Paged) return cx.sites.get(xx, yy).own_stamp;
                                else return cx.sites.flat_data()[cc].own_stamp;
                            }();
                            if (os & kSiteOvDirty) {
                                v = site_occ_exact_ctx_t<Paged>(cx, cc, xx, yy);
                            } else if (v > m && own && (os & 1u)) {
                                v = 0;
                                for (int ll = 0; ll < nl_; ++ll) {
                                    const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                                    const uint8_t fl = [&]() {
                                        if constexpr (Paged) return cx.nodes.get(ll, xx, yy).flags;
                                        else return cx.nodes.flat_data()[ii].flags;
                                    }();
                                    const int lv = static_cast<int>(count_[ii]) - ((fl & kFlagOwnExact) ? 1 : 0);
                                    if (lv > v) v = lv;
                                }
                            }
                            if (v > m) m = v;
                        }
                    }
                }
                if (m > 0 && (p.via_padded || p.via_dia < w_def_ - 1e-9)) {
                    const bool center_hit = p.via_dia >= w_def_ - 1e-9 && site_occ_exact_ctx_t<Paged>(cx, c, x, y) > 0;
                    if (!center_hit &&
                        !vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx))
                        m = 0;
                }
                occ = m;
            }
        }
        if ((policy_.dru_active || policy_.keep_away_hard_active || extra_via_hole_check()) && occ == 0 &&
            vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx)) {
            occ = 1;
        }
    }
    sr.occ = ok ? static_cast<uint16_t>(std::min(occ, 0xFFFE)) : 0xFFFF;
    return ok ? occ : -1;
}

template <bool Paged>
int GridRouter::via_check_ro(const Ctx& cx, int net, int x, int y, uint32_t sgen, bool& missed) const {
    const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
    if constexpr (Paged) {
        if (const SiteRec* sr = cx.sites.try_get(x, y); sr && sr->seen == sgen) {
            missed = false;
            return sr->occ == 0xFFFF ? -1 : sr->occ;
        }
    } else {
        const SiteRec& sr = cx.sites.flat_data()[c];
        if (sr.seen == sgen) {
            missed = false;
            return sr.occ == 0xFFFF ? -1 : sr.occ;
        }
    }
    missed = true;
    const NetPlan& p = plans_[net];
    const ViaClass& vc = via_classes_[p.via_class];
    const bool ok = via_static_ok(net, x, y) && !quiet_via_blocked(cx, net, x, y);
    int occ = 0;
    const bool hard = is_hard(cx);
    const float pres = cur_pres(cx);
    if (ok && (hard || pres > 0)) {
        const int bx0 = std::max(0, x - vc.r) >> 3;
        const int bx1 = std::min(nx_ - 1, x + vc.r) >> 3;
        const int by0 = std::max(0, y - vc.r) >> 3;
        const int by1 = std::min(ny_ - 1, y + vc.r) >> 3;
        const uint16_t* blk = use_margin(cx) ? blk_nz_m_.data() : blk_nz_.data();
        bool any_blk = false;
        for (int by = by0; by <= by1 && !any_blk; ++by) {
            const uint16_t* brow = blk + static_cast<std::size_t>(by) * blk_nx_;
            for (int bx = bx0; bx <= bx1; ++bx)
                if (brow[bx] != 0) {
                    any_blk = true;
                    break;
                }
        }
        if (any_blk) {
            const auto& spans = via_spans(vc);
            const bool interior = x >= vc.r && y >= vc.r && x < nx_ - vc.r && y < ny_ - vc.r;
            if (!hard && soft_margin_on_) {
                if (!cx.own_stamp_on) {
                    occ = detail::disk_max_count(count_m_.data(), site_m_nz_.data(), spans.data(), spans.size(), nl_, nx_,
                                                 ny_, layer_cells_, x, y);
                } else {
                    int m = 0;
                    for (const auto& sp : spans) {
                        const int yy = y + sp.dy;
                        if (!interior && (yy < 0 || yy >= ny_)) continue;
                        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
                        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
                        const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
                        for (int xx = x0; xx <= x1; ++xx) {
                            const std::size_t cc = rbase + xx;
                            if (site_m_nz_[cc] == 0) continue;
                            for (int ll = 0; ll < nl_; ++ll) {
                                const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                                const int v = cell_occ_margin_ctx_t<Paged>(cx, ii, ll, xx, yy);
                                if (v > m) m = v;
                            }
                        }
                    }
                    occ = m;
                }
            } else if (hard && !is_exact_hard(cx)) {
                if (site_occ_margin_ctx_t<Paged>(cx, c, x, y)) {
                    occ = 1;
                } else {
                    for (const auto& sp : spans) {
                        const int yy = y + sp.dy;
                        if (!interior && (yy < 0 || yy >= ny_)) continue;
                        const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
                        const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
                        const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
                        for (int xx = x0; xx <= x1; ++xx)
                            if (site_occ_margin_ctx_t<Paged>(cx, rbase + xx, xx, yy)) {
                                occ = 1;
                                break;
                            }
                        if (occ) break;
                    }
                }
                if (occ > 0 && (p.via_padded || p.via_dia < w_def_ - 1e-9)) {
                    const bool center_hit = p.via_dia >= w_def_ - 1e-9 && site_occ_exact_ctx_t<Paged>(cx, c, x, y) > 0;
                    if (!center_hit &&
                        !vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx))
                        occ = 0;
                }
            } else {
                int m = 0;
                const uint16_t* base = site_occ_.data();
                const bool own = cx.own_stamp_on;
                for (const auto& sp : spans) {
                    const int yy = y + sp.dy;
                    if (!interior && (yy < 0 || yy >= ny_)) continue;
                    const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
                    const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
                    const std::size_t rbase = static_cast<std::size_t>(yy) * nx_;
                    if (!own) {
                        for (int xx = x0; xx <= x1; ++xx) {
                            const int v = static_cast<int>(base[rbase + xx]);
                            if (v > m) m = v;
                        }
                    } else if constexpr (!Paged) {
                        const SiteRec* const sflat = cx.sites.flat_data();
                        const NodeRec* const nflat = cx.nodes.flat_data();
                        for (int xx = x0; xx <= x1; ++xx) {
                            const std::size_t cc = rbase + xx;
                            int v = static_cast<int>(base[cc]);
                            if (v <= m) continue;
                            if (sflat[cc].own_stamp & 1u) {
                                v = 0;
                                for (int ll = 0; ll < nl_; ++ll) {
                                    const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                                    const int lv = static_cast<int>(count_[ii]) -
                                                   ((nflat[ii].flags & kFlagOwnExact) ? 1 : 0);
                                    if (lv > v) v = lv;
                                }
                            }
                            if (v > m) m = v;
                        }
                    } else {
                        const SiteRec* const* const sdir = cx.sites.dir_data();
                        const std::size_t stx = static_cast<std::size_t>(cx.sites.tx());
                        const std::size_t srow_tile = static_cast<std::size_t>(yy >> detail::kTileShift) * stx;
                        const std::size_t sy_off = static_cast<std::size_t>(yy & detail::kTileMask) << detail::kTileShift;
                        for (int xx = x0; xx <= x1; ++xx) {
                            const std::size_t cc = rbase + xx;
                            int v = static_cast<int>(base[cc]);
                            if (v <= m) continue;
                            const SiteRec* st = sdir[srow_tile + static_cast<std::size_t>(xx >> detail::kTileShift)];
                            if (st && (st[sy_off | static_cast<std::size_t>(xx & detail::kTileMask)].own_stamp & 1u)) {
                                v = 0;
                                for (int ll = 0; ll < nl_; ++ll) {
                                    const std::size_t ii = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                                    const int lv = static_cast<int>(count_[ii]) -
                                                   ((cx.nodes.get(ll, xx, yy).flags & kFlagOwnExact) ? 1 : 0);
                                    if (lv > v) v = lv;
                                }
                            }
                            if (v > m) m = v;
                        }
                    }
                }
                if (m > 0 && (p.via_padded || p.via_dia < w_def_ - 1e-9)) {
                    const bool center_hit = p.via_dia >= w_def_ - 1e-9 && site_occ_exact_ctx_t<Paged>(cx, c, x, y) > 0;
                    if (!center_hit &&
                        !vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx))
                        m = 0;
                }
                occ = m;
            }
        }
        if (extra_via_hole_check() && occ == 0 &&
            vertex_exact_conflict(net, -1, x, y, 0.0, /*is_via=*/true, /*check_track=*/false, 0.0, &cx)) {
            occ = 1;
        }
    }
    return ok ? occ : -1;
}

int GridRouter::via_check(Ctx& cx, int net, int x, int y) {
    if (use_paged_scratch_) return via_check_impl<true>(cx, net, x, y);
    return via_check_impl<false>(cx, net, x, y);
}

template <bool Paged>
int GridRouter::partial_via_occ_impl(const Ctx& cx, int net, const PartialViaInfo& pv, int x, int y) const {
    const bool hard = is_hard(cx);
    const float pres = cur_pres(cx);
    if (!hard && pres <= 0.0f) return 0;
    const DiskSpans& disk = disk_of(pv.via_disk);
    const int r = disk.reach;
    const int bx0 = std::max(0, x - r) >> 3;
    const int bx1 = std::min(nx_ - 1, x + r) >> 3;
    const int by0 = std::max(0, y - r) >> 3;
    const int by1 = std::min(ny_ - 1, y + r) >> 3;
    const bool margin_mode = use_margin(cx);
    const uint16_t* blk = margin_mode ? blk_nz_m_.data() : blk_nz_.data();
    const uint8_t* ov_blk = cx.ov ? cx.ov->blk_dirty.data() : nullptr;
    bool any_blk = false;
    for (int by = by0; by <= by1 && !any_blk; ++by) {
        const std::size_t broff = static_cast<std::size_t>(by) * blk_nx_;
        const uint16_t* brow = blk + broff;
        for (int bx = bx0; bx <= bx1; ++bx) {
            if (brow[bx] != 0 || (ov_blk && ov_blk[broff + static_cast<std::size_t>(bx)] != 0)) {
                any_blk = true;
                break;
            }
        }
    }
    if (!any_blk) {
        return partial_via_only_exact_conflict(net, pv, x, y, margin_mode ? m_ : 0.0, &cx) ? 1 : 0;
    }
    const bool interior = x >= r && y >= r && x < nx_ - r && y < ny_ - r;
    const bool hard_margin = hard && !is_exact_hard(cx);
    int m = 0;
    for (int ll = pv.raw_span.from; ll <= pv.raw_span.to; ++ll) {
        const std::size_t lbase = static_cast<std::size_t>(ll) * layer_cells_;
        for (const auto& sp : disk.spans) {
            const int yy = y + sp.dy;
            if (!interior && (yy < 0 || yy >= ny_)) continue;
            const int x0 = interior ? x + sp.dx0 : std::max(0, x + sp.dx0);
            const int x1 = interior ? x + sp.dx1 : std::min(nx_ - 1, x + sp.dx1);
            const std::size_t row = lbase + static_cast<std::size_t>(yy) * nx_;
            for (int xx = x0; xx <= x1; ++xx) {
                const std::size_t ii = row + static_cast<std::size_t>(xx);
                const int v = margin_mode ? cell_occ_margin_ctx_t<Paged>(cx, ii, ll, xx, yy)
                                          : cell_occ_exact_ctx_t<Paged>(cx, ii, ll, xx, yy);
                if (v > m) {
                    m = v;
                    if (hard_margin) return 1;
                }
            }
        }
    }
    if (m == 0) return partial_via_only_exact_conflict(net, pv, x, y, margin_mode ? m_ : 0.0, &cx) ? 1 : 0;
    if (margin_mode) return m;
    return partial_via_exact_conflict(net, pv, x, y, 0.0, &cx) ? m : 0;
}

bool GridRouter::partial_via_pair_conflicts(int net, int x1, int y1, const PartialViaInfo& a, int x2, int y2,
                                            const PartialViaInfo& b) const {
    if (!spans_overlap(a.raw_span, b.raw_span)) return false;
    const double align_tol = std::max(1e-3, b_.via_span_rules.stack_alignment_tol_um);
    const double dist = len2(x1 - x2, y1 - y2) * g_;
    const double hole_gap = via_hole_gap(true, center(x1, y1), center(x2, y2), a.diameter / 2, b.diameter / 2,
                                         std::max(a.raw_span.from, b.raw_span.from), std::min(a.raw_span.to, b.raw_span.to));
    if (a.kind == ViaKind::Micro && b.kind == ViaKind::Micro && spans_adjacent(a.raw_span, b.raw_span)) {
        const std::string& nc = b_.nets[static_cast<std::size_t>(net)].class_name;
        const DrillPairRule* ra = match_drill_pair(b_.via_span_rules, ViaKind::Micro, a.raw_span, nc, nl_);
        const DrillPairRule* rb = match_drill_pair(b_.via_span_rules, ViaKind::Micro, b.raw_span, nc, nl_);
        bool allow_stack = b_.via_span_rules.allow_stacked_microvias;
        int max_stack = b_.via_span_rules.max_stacked_microvias;
        double min_stagger = b_.via_span_rules.min_stagger_um;
        for (const DrillPairRule* r : {ra, rb}) {
            if (!r) continue;
            allow_stack = allow_stack && r->allow_stacked;
            max_stack = std::min(max_stack, r->max_stacked_microvias);
            min_stagger = std::max(min_stagger, r->min_stagger_um);
        }
        if (dist <= align_tol) return !allow_stack || max_stack < 2;
        const double base_req = std::max(0.5 * (a.diameter + b.diameter),
                                         (a.drill > 0.0 && b.drill > 0.0)
                                             ? 0.5 * (a.drill + b.drill) + hole_gap
                                             : 0.0);
        const double req = std::max(min_stagger, base_req);
        return dist < req - 1e-3 + 1e-6;
    }
    // Finding #14: enforce both copper-annulus separation and hole-to-hole separation for overlapping
    // same-net ordinary vias so search agrees with verify_routes().
    if (dist <= align_tol) return true;
    if (spans_overlap(a.eff_span, b.eff_span) && dist < 0.5 * (a.diameter + b.diameter) - 1e-3 + 1e-6) return true;
    const double pitch = b_.vias[a.padstack].hole_pitch(a.raw_span, b_.vias[b.padstack], b.raw_span);
    if (a.drill > 0.0 && b.drill > 0.0 && dist < pitch + hole_gap + 1e-6) return true;
    return false;
}

bool GridRouter::partial_transition_own_conflict(const Ctx& cx, int net, int cur_node, int x, int y,
                                                 const PartialTransition& tr) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const std::size_t cell = static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x);
    for (int hpvi : tr.hops) {
        const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(hpvi)];
        for (const auto& bs : cx.bad_partial_sites) {
            if (bs.first == cell && (bs.second < 0 || bs.second == pv.padstack)) return true;
        }
    }
    const double align_tol = std::max(1e-3, b_.via_span_rules.stack_alignment_tol_um);
    std::vector<LayerSpan> stack_spans;
    auto check_other_pv = [&](int ox, int oy, const PartialViaInfo& opv) -> bool {
        for (int hpvi : tr.hops) {
            const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(hpvi)];
            if (partial_via_pair_conflicts(net, x, y, pv, ox, oy, opv)) return true;
            if (pv.kind == ViaKind::Micro && opv.kind == ViaKind::Micro && len2(x - ox, y - oy) * g_ <= align_tol) {
                if (opv.raw_span == pv.raw_span) return true;
            }
        }
        if (opv.kind == ViaKind::Micro && len2(x - ox, y - oy) * g_ <= align_tol) {
            stack_spans.push_back(opv.raw_span);
        }
        return false;
    };
    auto check_other_ps = [&](int ox, int oy, int ops) -> bool {
        const int opvi = p.partial_via_idx(ops);
        if (opvi < 0) return false;
        return check_other_pv(ox, oy, p.partial_vias[static_cast<std::size_t>(opvi)]);
    };
    for (const auto& ov : cx.own_partial_vias) {
        if (check_other_ps(ov.x, ov.y, ov.padstack)) return true;
    }
    // Round-2 #14: jump directly across prior via nodes via `via_meta.prev_via_p1` (O(vias_on_path),
    // never walking planar track nodes).
    const NodeRec* const nflat = use_paged_scratch_ ? nullptr : cx.nodes.flat_data();
    const Ctx::PartialViaMeta* const vm_flat = use_paged_scratch_ ? nullptr : cx.via_meta.flat_data();
    auto meta_of = [&](int nd) -> Ctx::PartialViaMeta {
        return use_paged_scratch_ ? cx.via_meta.get_idx(static_cast<std::size_t>(nd)) : vm_flat[nd];
    };
    const NodeRec& cur_nr = use_paged_scratch_ ? cx.nodes.get_idx(static_cast<std::size_t>(cur_node)) : nflat[cur_node];
    int cur_via = (cur_nr.dir == kDirVia) ? cur_node : (meta_of(cur_node).prev_via_p1 - 1);
    int via_guard = 0;
    while (cur_via >= 0 && via_guard < 4096) {
        const Ctx::PartialViaMeta vm = meta_of(cur_via);
        const int prev_tr = static_cast<int>(vm.trans_p1) - 1;
        if (prev_tr >= 0 && static_cast<std::size_t>(prev_tr) < p.partial_transitions.size()) {
            const int vx = node_x(cur_via), vy = node_y(cur_via);
            for (int opvi : p.partial_transitions[static_cast<std::size_t>(prev_tr)].hops) {
                if (check_other_pv(vx, vy, p.partial_vias[static_cast<std::size_t>(opvi)])) return true;
            }
        }
        cur_via = vm.prev_via_p1 - 1;
        ++via_guard;
    }
    // Round-2 #8: for backdrilled candidates, reject landing on already-committed or in-path
    // same-net tracks on layers removed by backdrilling (`backdrill_cuts_copper`).
    for (int hpvi : tr.hops) {
        const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(hpvi)];
        if (pv.raw_span == pv.eff_span) continue;
        auto cut_radius = [&](int layer) {
            return (std::max(pv.diameter, b_.vias[pv.padstack].drill_on({layer, layer})) + p.w) * 0.5 + 1e-3 + 1e-6;
        };
        const Vec2 vpos = center(x, y);
        const NetState& nst = state_of(&cx, net);
        for (const auto& oc : nst.conns) {
            const std::size_t sz = oc.nodes.size();
            for (std::size_t j = 0; j < sz; ++j) {
                int ul, ux, uy;
                decode(oc.nodes[j], ul, ux, uy);
                if (!pv.raw_span.contains(ul) || pv.eff_span.contains(ul)) continue;
                const double bd_r = cut_radius(ul);
                const Vec2 a = center(ux, uy);
                if (j + 1 < sz && node_l(oc.nodes[j + 1]) == ul) {
                    const Vec2 b = center(node_x(oc.nodes[j + 1]), node_y(oc.nodes[j + 1]));
                    if (dist_point_segment(vpos, a, b) <= bd_r) return true;
                } else if (!is_stack_mid(oc, j)) {
                    if (norm(vpos - a) <= bd_r) return true;
                }
            }
        }
        int pc = cur_node;
        int pguard = 0;
        while (pc >= 0 && pguard < 100000) {
            const NodeRec& nr = use_paged_scratch_ ? cx.nodes.get_idx(static_cast<std::size_t>(pc)) : nflat[pc];
            const int par = nr.parent;
            if (par < 0) break;
            const int pl = node_l(pc);
            if (nr.dir != kDirVia && pv.raw_span.contains(pl) && !pv.eff_span.contains(pl)) {
                const Vec2 a = center(node_x(pc), node_y(pc));
                const Vec2 b = center(node_x(par), node_y(par));
                if (dist_point_segment(vpos, a, b) <= cut_radius(pl)) return true;
            }
            pc = par;
            ++pguard;
        }
    }
    // Include aligned same-net fixed micro-vias in the connected stack-depth check together with
    // committed, in-path, and newly proposed micro-vias.
    bool has_micro = false;
    for (int hpvi : tr.hops) {
        if (p.partial_vias[static_cast<std::size_t>(hpvi)].kind == ViaKind::Micro) {
            has_micro = true;
            break;
        }
    }
    if (has_micro && !b_.fixed_vias.empty()) {
        const Vec2 pos = center(x, y);
        for (const FixedVia& fv : b_.fixed_vias) {
            if (fv.net != net || resolve_via_kind(b_, fv) != ViaKind::Micro) continue;
            if (norm(pos - fv.pos) <= align_tol) {
                const LayerSpan fspan = resolve_via_span(b_, fv);
                for (int hpvi : tr.hops) {
                    if (p.partial_vias[static_cast<std::size_t>(hpvi)].raw_span == fspan) return true;
                }
                stack_spans.push_back(fspan);
            }
        }
    }
    if (has_micro && (!stack_spans.empty() || tr.hops.size() >= 2)) {
        std::vector<LayerSpan> chain;
        for (int hpvi : tr.hops) {
            const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(hpvi)];
            if (pv.kind == ViaKind::Micro) chain.push_back(pv.raw_span);
        }
        std::vector<uint8_t> used(stack_spans.size(), 0);
        bool progress = true;
        while (progress) {
            progress = false;
            for (std::size_t i = 0; i < stack_spans.size(); ++i) {
                if (used[i]) continue;
                for (const LayerSpan& c : chain) {
                    if (spans_adjacent(c, stack_spans[i])) {
                        used[i] = 1;
                        chain.push_back(stack_spans[i]);
                        progress = true;
                        break;
                    }
                }
            }
        }
        if (chain.size() >= 2) {
            const std::string& nc = b_.nets[static_cast<std::size_t>(net)].class_name;
            bool allow_stack = b_.via_span_rules.allow_stacked_microvias;
            int max_stack = b_.via_span_rules.max_stacked_microvias;
            for (const LayerSpan& s : chain) {
                if (const DrillPairRule* r = match_drill_pair(b_.via_span_rules, ViaKind::Micro, s, nc, nl_)) {
                    allow_stack = allow_stack && r->allow_stacked;
                    max_stack = std::min(max_stack, r->max_stacked_microvias);
                }
            }
            if (!allow_stack || static_cast<int>(chain.size()) > max_stack) return true;
        }
    }
    return false;
}

int GridRouter::resolve_path_via_padstack(const NetPlan& p, const std::vector<int>& path,
                                          const std::vector<int>& path_vias, std::size_t k) const {
    if (path_vias.size() == path.size() && path_vias[k] >= 0) return path_vias[k];
    const auto& cands = p.partial_pair_cands[partial_pair_index(node_l(path[k]), node_l(path[k + 1]))];
    for (int ti : cands) {
        const PartialTransition& tr = p.partial_transitions[static_cast<std::size_t>(ti)];
        if (tr.hops.size() == 1) return p.partial_vias[static_cast<std::size_t>(tr.hops[0])].padstack;
    }
    return p.via;
}

void GridRouter::mark_own_partial_vias(Ctx& cx, int net, const std::vector<int>& path,
                                       const std::vector<int>& path_vias) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        if (node_l(path[k]) == node_l(path[k + 1])) continue;
        const int x = node_x(path[k]), y = node_y(path[k]);
        const int ps = resolve_path_via_padstack(p, path, path_vias, k);
        cx.own_partial_vias.push_back({x, y, ps});
        const int pvi = p.partial_via_idx(ps);
        if (pvi >= 0) {
            const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(pvi)];
            for (const auto& cut : b_.vias[ps].cuts()) {
                if (!cut.span.well_formed()) continue;
                cx.own_backdrills.push_back({x, y, static_cast<int8_t>(cut.span.from), static_cast<int8_t>(cut.span.to),
                                             (std::max(pv.diameter, cut.diameter) + p.w) * 0.5 + 1e-3 + 1e-6});
            }
        }
        const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(y)) << 32) ^
                             (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 12) ^
                             static_cast<uint64_t>(ps + 1);
        cx.own_hash += detail::set_term(0x6f776e76, key);
    }
}

int GridRouter::bad_via_in_path_partial(int net, const std::vector<int>& path,
                                        const std::vector<int>& path_vias, const Ctx* cx) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double align_tol = std::max(1e-3, b_.via_span_rules.stack_alignment_tol_um);
    struct SeenVia {
        int x, y;
        std::size_t k;
        const PartialViaInfo* pv;
    };
    std::vector<SeenVia> seen;
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        if (node_l(path[k]) == node_l(path[k + 1])) continue;
        const int x = node_x(path[k]), y = node_y(path[k]);
        const int pvi = p.partial_via_idx(resolve_path_via_padstack(p, path, path_vias, k));
        if (pvi < 0) continue;
        const PartialViaInfo& pv = p.partial_vias[static_cast<std::size_t>(pvi)];
        for (const auto& sv : seen) {
            if (partial_via_pair_conflicts(net, x, y, pv, sv.x, sv.y, *sv.pv)) return static_cast<int>(k);
        }
        seen.push_back({x, y, k, &pv});
    }
    // Full connected-chain micro-via stack-depth check across all reconstructed path vias at the
    // same XY, plus committed same-net micro-vias and aligned same-net fixed micro-vias.
    for (std::size_t si = 0; si < seen.size(); ++si) {
        if (seen[si].pv->kind != ViaKind::Micro) continue;
        const int x = seen[si].x, y = seen[si].y;
        const Vec2 pos = center(x, y);
        std::vector<LayerSpan> peers;
        for (std::size_t sj = 0; sj < seen.size(); ++sj) {
            if (sj == si || seen[sj].pv->kind != ViaKind::Micro) continue;
            if (len2(x - seen[sj].x, y - seen[sj].y) * g_ <= align_tol) peers.push_back(seen[sj].pv->raw_span);
        }
        if (cx) {
            for (const auto& ov : cx->own_partial_vias) {
                if (len2(x - ov.x, y - ov.y) * g_ > align_tol) continue;
                const int opvi = p.partial_via_idx(ov.padstack);
                if (opvi >= 0 && p.partial_vias[static_cast<std::size_t>(opvi)].kind == ViaKind::Micro)
                    peers.push_back(p.partial_vias[static_cast<std::size_t>(opvi)].raw_span);
            }
        }
        for (const FixedVia& fv : b_.fixed_vias) {
            if (fv.net != net || resolve_via_kind(b_, fv) != ViaKind::Micro) continue;
            if (norm(pos - fv.pos) <= align_tol) peers.push_back(resolve_via_span(b_, fv));
        }
        if (peers.empty()) continue;
        std::vector<LayerSpan> chain{seen[si].pv->raw_span};
        std::vector<uint8_t> used(peers.size(), 0);
        bool progress = true;
        while (progress) {
            progress = false;
            for (std::size_t i = 0; i < peers.size(); ++i) {
                if (used[i]) continue;
                for (const LayerSpan& c : chain) {
                    if (spans_adjacent(c, peers[i])) {
                        used[i] = 1;
                        chain.push_back(peers[i]);
                        progress = true;
                        break;
                    }
                }
            }
        }
        if (chain.size() >= 2) {
            const std::string& nc = b_.nets[static_cast<std::size_t>(net)].class_name;
            bool allow_stack = b_.via_span_rules.allow_stacked_microvias;
            int max_stack = b_.via_span_rules.max_stacked_microvias;
            for (const LayerSpan& s : chain) {
                if (const DrillPairRule* r = match_drill_pair(b_.via_span_rules, ViaKind::Micro, s, nc, nl_)) {
                    allow_stack = allow_stack && r->allow_stacked;
                    max_stack = std::min(max_stack, r->max_stacked_microvias);
                }
            }
            if (!allow_stack || static_cast<int>(chain.size()) > max_stack) return static_cast<int>(seen[si].k);
        }
    }
    return -1;
}

bool GridRouter::reject_bad_partial_via(Ctx& cx, int net, const std::vector<int>& path) const {
    const int bad = bad_via_in_path_partial(net, path, cx.last_path_vias, &cx);
    if (bad < 0) return false;
    const std::size_t bi = static_cast<std::size_t>(bad);
    const std::size_t bcell =
        static_cast<std::size_t>(node_y(path[bi])) * nx_ + static_cast<std::size_t>(node_x(path[bi]));
    const int bps = (bi < cx.last_path_vias.size()) ? cx.last_path_vias[bi] : -1;
    cx.bad_partial_sites.push_back({bcell, bps});
    cx.own_hash += detail::set_term(0x6f776e70, (static_cast<uint64_t>(bcell) << 16) ^ static_cast<uint64_t>(bps + 1));
    return true;
}

float GridRouter::node_cost(int n, int occ) const {
    return (1.0f + hist_[n]) * (1.0f + pres_ * static_cast<float>(occ));
}

bool GridRouter::search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1, int ry1,
                        std::vector<int>& path) {
    cx.met_edge = false;  // nothing expanded yet (a window the clip leaves empty stays so)
    // Each corridor or via retry starts a new window. All windows share one candidate budget.
    if (cx.conflict_end > 0) {
        const long long left = cx.conflict_end - cx.expansions;
        if (left <= 0) {
            cx.limit_hit = true;
            return false;
        }
        cx.exp_limit = std::min(cx.exp_limit, left);
    }
    const int orig_rx0 = rx0, orig_ry0 = ry0, orig_rx1 = rx1, orig_ry1 = ry1;
    if (cx.clipped) {
        rx0 = std::max(rx0, cx.clip[0]);
        ry0 = std::max(ry0, cx.clip[1]);
        rx1 = std::min(rx1, cx.clip[2]);
        ry1 = std::min(ry1, cx.clip[3]);
        if (rx0 > rx1 || ry0 > ry1) {
            if (pass_corr_prof_ && cx.corr_pass_order >= 0 && cx.corr_on) {
                cx.corr_expanded_raw.clear();
                record_corridor_search(cx, net, {}, {}, false, orig_rx0, orig_ry0, orig_rx1, orig_ry1, cx.corr_pending_coarse);
            }
            if (pass_corr_prof_) cx.corr_pending_coarse = 0;
            return false;
        }
    }
    if (cx.read_box[2] < cx.read_box[0]) {
        cx.read_box[0] = rx0, cx.read_box[1] = ry0, cx.read_box[2] = rx1, cx.read_box[3] = ry1;
    } else {
        cx.read_box[0] = std::min(cx.read_box[0], rx0), cx.read_box[1] = std::min(cx.read_box[1], ry0);
        cx.read_box[2] = std::max(cx.read_box[2], rx1), cx.read_box[3] = std::max(cx.read_box[3], ry1);
    }
    // The search's identity, taken before it runs. In a pass routed at once the maps' part of
    // it is not known yet (Ctx::keys_later): only the rest is taken here.
    const detail::SeqHash pre = key_prefix(cx, net, sources, tbox, rx0, ry0, rx1, ry1);
    detail::SearchKey kx, kc;
    uint8_t sx = detail::SearchTable::kUnseen, sc = detail::SearchTable::kUnseen;
    if (!cx.keys_later && !cx.spec_record) {
        key_finish(pre, net, cx.forbid_on, cx.forbid_gen, cx.forbid_bars, rx0, ry0, rx1, ry1, kx, kc);
        // Seen before: in the shared tables, or earlier in this worker's part of the batch.
        sx = seen_exact_.find(kx), sc = seen_content_.find(kc);
        for (const auto& e : cx.seen_later) {
            if (e.net != net) continue;  // another net's: which worker had it must not matter
            if (sx == detail::SearchTable::kUnseen && e.exact == kx) sx = e.found ? detail::SearchTable::kFound : detail::SearchTable::kFailed;
            if (sc == detail::SearchTable::kUnseen && e.content == kc) sc = e.found ? detail::SearchTable::kFound : detail::SearchTable::kFailed;
        }
    }
    const long long e0 = cx.expansions, he0 = cx.heur_expansions, ce0 = cx.coarse_expansions;
    if (cx.wave_log) log_wave_search(cx, net, sources, rx0, ry0, rx1, ry1);
    cx.live_last = -1;
    const long long before = contract_on() ? cx.search_nodes : e0;
    const bool found = search_window(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path);
    if (cx.live_heat) {
        auto& attempt = live_attempts_[net];
        attempt.expansions += cx.expansions - e0;
        if (!found) {
            attempt.limited |= cx.limit_hit;
            auto& trace = attempt.failed_path;
            trace.clear();
            for (int n = cx.live_last; n >= 0 && trace.size() <= 65536; n = cx.nodes.get_idx(n).parent)
                trace.push_back(n);
            std::reverse(trace.begin(), trace.end());
        }
    }
    if (!found && is_hard(cx))
        cx.failed_strict_expansions += (contract_on() ? cx.search_nodes : cx.expansions) - before;
    if (cx.wave_log) cx.wave_log->searches.back().result = wave_result(cx, found, path, cx.expansions - e0);
    if (pass_corr_prof_ && cx.corr_pass_order >= 0) {
        const long long total_ex = (cx.expansions - e0) + (cx.coarse_expansions - ce0) + cx.corr_pending_coarse;
        record_corridor_search(cx, net, sources, path, found, rx0, ry0, rx1, ry1, total_ex);
    }
    if (pass_corr_prof_) cx.corr_pending_coarse = 0;
    if (!found && opt_.count_target_failures)
        record_target_failure(cx, net, rx0, ry0, rx1, ry1, (cx.expansions - e0) + (cx.heur_expansions - he0));
    {
        const long long ex = cx.expansions - e0;
        SearchRepeats& r = cx.rep;
        if (!found) {
            ++r.failed;
            r.failed_expansions += ex;
            if (cx.role == kRoleCorridor) ++r.corridor_failed, r.corridor_failed_expansions += ex;
            if (cx.role == kRoleWindow) ++r.window_failed, r.window_failed_expansions += ex;
            if (cx.role == kRoleFallback) ++r.fallback_failed, r.fallback_failed_expansions += ex;
        }
        if (cx.keys_later) {
            // Counted as seen or not, and added to the tables, by route_pass_at_once: once the
            // batches before this net's are stamped.
            cx.asked_later.push_back({net, pre, cx.forbid_on, cx.forbid_gen, cx.forbid_bars, {rx0, ry0, rx1, ry1}, ex, found});
        } else if (cx.spec_record) {
            // A replica: the routing thread finishes the identity and meets the tables with it,
            // at the search's turn (spec_replay_call).
            Ctx::SpecSeen e;
            e.pre = pre;
            e.net = net;
            e.forbid_on = cx.forbid_on;
            e.forbid_seq = cx.ov ? cx.ov->forbid_seq : 0;
            e.forbid_bars = cx.forbid_bars;
            e.win[0] = rx0, e.win[1] = ry0, e.win[2] = rx1, e.win[3] = ry1;
            e.found = found;
            e.expansions = ex;
            cx.spec_seen.push_back(e);
        } else if (cx.concurrent) {
            count_repeat(r, sx != detail::SearchTable::kUnseen, sc != detail::SearchTable::kUnseen, found, ex);
            cx.seen_later.push_back({net, kx, kc, found});
        } else {
            note_seen(cx, kx, kc, sx, sc, found, ex);
        }
    }
    if (opt_.profile_searches > 0) {
        SearchRec r;
        r.expansions = cx.expansions - e0;
        r.window = static_cast<long long>(rx1 - rx0 + 1) * (ry1 - ry0 + 1);
        r.path = found ? static_cast<int>(path.size()) : 0;
        r.net = net;
        r.phase = phase_index_;
        r.found = found;
        r.corridor = cx.corr_on;
        if (cx.spec_record) cx.spec_top.push_back(r);
        else keep_top(cx.top, r, static_cast<std::size_t>(opt_.profile_searches));
    }
    return found;
}

void GridRouter::keep_top(std::vector<SearchRec>& top, const SearchRec& r, std::size_t n) {
    if (top.size() < n) {
        top.push_back(r);
        std::push_heap(top.begin(), top.end(), costlier);
    } else if (costlier(r, top.front())) {
        std::pop_heap(top.begin(), top.end(), costlier);
        top.back() = r;
        std::push_heap(top.begin(), top.end(), costlier);
    }
}

GridRouter::Ctx::HCacheKey GridRouter::make_hcache_key(const Ctx& cx, int net, int rx0, int ry0, int rx1, int ry1,
                                                       bool fine_stage) const {
    Ctx::HCacheKey key;
    key.net = net;
    key.rx0 = rx0;
    key.ry0 = ry0;
    key.rx1 = rx1;
    key.ry1 = ry1;
    key.goal_hash = cx.goal_hash;
    key.own_hash = cx.own_hash;
    key.corr_hash = cx.corr_on ? cx.corr_hash : 0;
    key.forbid_key = cx.forbid_on ? ((static_cast<uint64_t>(cx.forbid_gen) << 32) | cx.forbid_bars) : 0;
    key.stamp_events = cx.ov ? static_cast<uint64_t>(cx.ov->epoch) : grid_stamp_.window(rx0, ry0, rx1, ry1).events;
    key.no_track_layers = cx.no_track_layers;
    key.mode_flags = (is_hard(cx) ? 1u : 0u) | (cx.corr_on ? 2u : 0u) | (cx.forbid_on ? 4u : 0u) |
                     (soft_margin_on_ ? 8u : 0u) | (fine_stage ? 16u : 0u) | via_search_flags(cx.forbid_vias, cx.wide_route) |
                     (cx.search_weight > 0.0 ? 128u : 0u) | (is_exact_hard(cx) ? 256u : 0u) |
                     (contract_on() && cx.ov != nullptr ? 512u : 0u);
    key.via_cost_bits = detail::double_bits(cur_via_cost(cx));
    key.heur_cap = cx.search_weight > 0.0 ? cx.heur_cap : 0;
    key.pres_bits = static_cast<uint32_t>(detail::float_bits(cur_pres(cx)));
    return key;
}

detail::MonotonicHeurKey GridRouter::make_monotonic_heur_key(const Ctx& cx, int net, int rx0, int ry0, int rx1,
                                                             int ry1) const {
    detail::MonotonicHeurKey k;
    k.net = net;
    k.rx0 = rx0;
    k.ry0 = ry0;
    k.rx1 = rx1;
    k.ry1 = ry1;
    k.goal_hash = cx.goal_hash;
    k.own_hash = cx.own_hash;
    k.corr_hash = cx.corr_on ? cx.corr_hash : 0;
    k.forbid_gen = cx.forbid_on ? cx.forbid_gen : 0;
    k.forbid_bars = cx.forbid_on ? cx.forbid_bars : 0;
    k.monotonic_reset_gen = monotonic_reset_gen_;
    k.ov_monotonic_reset_gen = cx.ov ? cx.ov->monotonic_reset_gen : 0;
    k.no_track_layers = cx.no_track_layers;
    k.pres = cur_pres(cx);
    k.via_cost = cur_via_cost(cx);
    k.hard = is_hard(cx);
    k.use_margin = use_margin(cx);
    k.allow_vias = !cx.forbid_vias && plans_[net].via >= 0;
    k.corr_on = cx.corr_on;
    k.forbid_on = cx.forbid_on;
    k.own_stamp_on = cx.own_stamp_on;
    k.weighted = cx.search_weight > 0.0;
    k.in_overlay = cx.ov != nullptr;
    return k;
}

static uint64_t source_set_hash(const std::vector<int>& sources) {
    detail::SeqHash h(0x7372637365740001ULL);
    h.add(sources.size());
    for (int s : sources) h.add(static_cast<uint64_t>(s));
    return h.h;
}

namespace {
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // Keep the worker counters on separate cache lines.
#endif
struct alignas(detail::wave_line) FheurShardWork {
    std::vector<detail::ShardedSearchState::SiteWrite> site_writes;
    long long exact_checks = 0;
    long long edge_lookups = 0;
    long long edge_misses = 0;
    long long via_checks = 0;
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif
static_assert(alignof(FheurShardWork) == detail::wave_line);

int parallel_search_threads(int requested) {
    int count;
    if (requested > 0) {
        const auto available = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
        count = std::min(requested, available);
    } else {
        count = detail::default_wave_threads();
    }
    return std::clamp(count, 1, detail::SingleCcdPool::kMaxThreads);
}
}  // namespace

template <bool Paged>
bool GridRouter::activate_coarse_heuristic_impl(Ctx& cx, int net, const std::vector<int>& sources, int rx0, int ry0,
                                                int rx1, int ry1, bool fine_stage, detail::SingleCcdPool* par_pool,
                                                const detail::FineBackwardHeuristic::UnitsConfig* units_cfg,
                                                long long coarse_max_exp) {
    const Ctx::HCacheKey key = make_hcache_key(cx, net, rx0, ry0, rx1, ry1, fine_stage);
    const uint64_t src_hash = source_set_hash(sources);
    const uint32_t req_max_f = units_cfg ? units_cfg->max_f_u : detail::kNoCost;
    auto decode_fn = [this](int n, int& l, int& x, int& y) { decode(n, l, x, y); };
    if (cx.hcache_valid && cx.hcache_key == key && (!fine_stage || cx.hcache_source_hash == src_hash)) {
        if (contract_on()) {
            const bool stopped_max_f = fine_stage ? cx.fheur.stopped_on_max_f() : cx.cheur.stopped_on_max_f();
            const uint32_t stop_u = fine_stage ? cx.fheur.stop_f_units() : cx.cheur.stop_f_units();
            if (!stopped_max_f || req_max_f < stop_u) {
                const bool exh = fine_stage ? cx.fheur.exhausted() : cx.cheur.exhausted();
                if (exh) {
                    return fine_stage ? cx.fheur.any_source_reachable(sources, decode_fn)
                                      : cx.cheur.any_source_reachable(sources, decode_fn);
                }
                if (cx.hcache_source_hash == src_hash) return true;
            }
        } else {
            const bool exh = fine_stage ? cx.fheur.exhausted() : cx.heur.exhausted();
            if (exh) {
                return fine_stage ? cx.fheur.any_source_reachable(sources, decode_fn)
                                  : cx.heur.any_source_reachable(sources, decode_fn);
            }
            if (cx.hcache_source_hash == src_hash) return true;
        }
    }

    const detail::MonotonicHeurKey mkey = make_monotonic_heur_key(cx, net, rx0, ry0, rx1, ry1);
    if (opt_.parallel_astar && !contract_on()) {
        const bool mvalid = fine_stage ? cx.fheur_mono_valid : cx.heur_mono_valid;
        const auto& ckey = fine_stage ? cx.fheur_mono_key : cx.heur_mono_key;
        const uint64_t csrc = fine_stage ? cx.fheur_mono_src_hash : cx.heur_mono_src_hash;
        const bool exh = fine_stage ? cx.fheur.exhausted() : cx.heur.exhausted();
        if (mvalid && detail::can_reuse_monotonic(mkey, ckey, exh, src_hash, csrc, fine_stage)) {
            if (fine_stage) ++cx.fheur_mono_hits;
            else ++cx.heur_mono_hits;
            if (exh) {
                return fine_stage ? cx.fheur.any_source_reachable(sources, decode_fn)
                                  : cx.heur.any_source_reachable(sources, decode_fn);
            }
            return true;
        }
    } else if (contract_on()) {
        const bool mvalid = fine_stage ? cx.fheur_mono_valid : cx.heur_mono_valid;
        const auto& ckey = fine_stage ? cx.fheur_mono_key : cx.heur_mono_key;
        const uint64_t csrc = fine_stage ? cx.fheur_mono_src_hash : cx.heur_mono_src_hash;
        const bool stopped_max_f = fine_stage ? cx.fheur.stopped_on_max_f() : cx.cheur.stopped_on_max_f();
        const uint32_t stop_u = fine_stage ? cx.fheur.stop_f_units() : cx.cheur.stop_f_units();
        const bool exh = fine_stage ? cx.fheur.exhausted() : cx.cheur.exhausted();
        if (mvalid && (!stopped_max_f || req_max_f < stop_u) &&
            detail::can_reuse_monotonic_contract(mkey, ckey, exh, src_hash, csrc, fine_stage)) {
            if (fine_stage) ++cx.fheur_mono_hits;
            else ++cx.heur_mono_hits;
            if (exh) {
                return fine_stage ? cx.fheur.any_source_reachable(sources, decode_fn)
                                  : cx.cheur.any_source_reachable(sources, decode_fn);
            }
            return true;
        }
    }

    const NetPlan& p = plans_[net];
    const uint32_t u_net = static_cast<uint32_t>(net);
    const bool single = disk_single(p.track_disk);
    const float vc_f = static_cast<float>(cur_via_cost(cx));
    // The contract limits the price of a cell, so its lower bounds use the same limit.
    const float cell_cap = contract_on() ? detail::kMaxCellCost : detail::kHeurInf;
    const std::size_t hs_plane = static_cast<std::size_t>(hsx_) * hsy_;
    const NodeRec* const nodes_flat = Paged ? nullptr : cx.nodes.flat_data();
    const SiteRec* const sites_flat = Paged ? nullptr : cx.sites.flat_data();
    const uint32_t* const forbid_flat = (!Paged && cx.forbid_on) ? cx.forbid.flat_data() : nullptr;

    // Exact point clearance check for a non-default-class cell near obstacles: if the cell center
    // itself violates exact clearance (using w_def_ when on/adjacent to a neck zone, else p.w),
    // no segment ending at this cell can pass exact_ok().
    auto wide_cell_ok = [&]([[maybe_unused]] std::size_t ni, int l, int x, int y, uint32_t sc) -> bool {
        const uint8_t nf = [&]() {
            if constexpr (Paged) return cx.nodes.get(l, x, y).flags;
            else return nodes_flat[ni].flags;
        }();
        const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
        const bool one = narrow ? disk_single(p.neck_disk) : single;
        if (one) return cell_track_ok(sc, u_net);
        const bool near_obs = !has_wide_ ? (narrow && ((sc & kStaticNear) != 0)) : ((sc & kStaticNearWide) != 0);
        if (!near_obs) return static_and_wire_ok(net, l, x, y, disk_of(narrow ? p.neck_disk : p.track_disk));
        double w = p.w;
        if (p.has_neck) {
            if (narrow) {
                w = w_def_;
            } else {
                // Any neighbor in a neck zone makes a segment entering (x, y) use w_def_.
                for (int d = 0; d < 8; ++d) {
                    const int xx = x + kDx[d], yy = y + kDy[d];
                    if (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_) continue;
                    const uint8_t df = [&]() {
                        if constexpr (Paged) return cx.nodes.get(l, xx, yy).flags;
                        else return nodes_flat[idx(l, xx, yy)].flags;
                    }();
                    if (df & kFlagNeck) {
                        w = w_def_;
                        break;
                    }
                }
            }
        }
        const Vec2 c = center(x, y);
        return exact_ok(cx, net, l, c, c, w);
    };

    if (fine_stage) {
        if (!cx.fheur.initialized())
            cx.fheur.init(nl_, nx_, ny_, !Paged, cx.limits.fheur_recycle_tiles, cx.limits.fheur_retain_bytes,
                          cx.limits.fheur_high_water_bytes);
        const uint32_t* const sc_arr = static_cell_.data();
        const float* const hist_arr = hist_.data();
        const uint8_t* const no_via_arr = no_via_.data();
        const bool hard = is_hard(cx);
        const float pres = cur_pres(cx);
        const bool corr_on = cx.corr_on;
        const uint32_t corr_gen = cx.corr_gen;
        const uint32_t* const corr_arr = corr_on ? cx.corr.data() : nullptr;
        const bool forbid_on = cx.forbid_on;
        const uint32_t forbid_gen = cx.forbid_gen;
        auto node_pass_cost = [&](int n, int l, int x, int y) -> float {
            if (corr_on && corr_arr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(y))) * cnx_ +
                                    div_cf_.div(static_cast<uint32_t>(x))] != corr_gen)
                return detail::kHeurInf;
            if constexpr (Paged) {
                if (forbid_on && cx.forbid.get(l, x, y) == forbid_gen) return detail::kHeurInf;
            } else {
                if (forbid_flat && forbid_flat[n] == forbid_gen) return detail::kHeurInf;
            }
            const uint32_t sc = sc_arr[n];
            const uint8_t nf = [&]() {
                if constexpr (Paged) return cx.nodes.get(l, x, y).flags;
                else return nodes_flat[n].flags;
            }();
            const bool term = (nf & kFlagTerm) != 0;
            const bool fanout_goal = contract_on() && p.fanout && ((nf & kFlagGoal) != 0);
            const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
            const bool one = narrow ? disk_single(p.neck_disk) : single;
            if (!term && !fanout_goal) {
                if (one) {
                    if (!cell_track_ok(sc, u_net)) return detail::kHeurInf;
                } else {
                    if (!wide_cell_ok(static_cast<std::size_t>(n), l, x, y, sc)) return detail::kHeurInf;
                }
            }
            const int occ = one ? cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(n), l, x, y)
                                : track_occupancy(net, l, x, y, narrow, false, &cx);
            if (hard) {
                if (occ > 0) return detail::kHeurInf;
                return std::min(1.0f + hist_arr[n], cell_cap);
            }
            const float ht = 1.0f + hist_arr[n];
            return std::min(occ == 0 ? ht : ht * (1.0f + pres * static_cast<float>(occ)), cell_cap);
        };
        auto track_edge_ok = [&](int v, int d, int u, int l, int vx, int vy, int ux, int uy) -> bool {
            const uint8_t vf = [&]() {
                if constexpr (Paged) return cx.nodes.get(l, vx, vy).flags;
                else return nodes_flat[v].flags;
            }();
            const uint8_t uf = [&]() {
                if constexpr (Paged) return cx.nodes.get(l, ux, uy).flags;
                else return nodes_flat[u].flags;
            }();
            const bool term_v = (vf & kFlagTerm) != 0;
            const bool term_u = (uf & kFlagTerm) != 0;
            if (term_v || term_u) {
                const bool narrow_seg = p.has_neck && (((vf | uf) & kFlagNeck) != 0);
                return exact_ok(cx, net, l, center(ux, uy), center(vx, vy), narrow_seg ? w_def_ : p.w);
            }
            if (!single || p.has_neck) return true;
            if (!((sc_arr[v] | sc_arr[u]) & kStaticNear)) return true;
            const int32_t bl = edge_blocker(cx, v, d);
            return bl == kFree || bl == net;
        };
        auto node_via_cost = [&](int n, int l, int x, int y) -> float {
            const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
            const uint8_t s_own = [&]() {
                if constexpr (Paged) return cx.sites.get(x, y).own;
                else return sites_flat[c].own;
            }();
            if (no_via_arr[c] || s_own) return detail::kHeurInf;
            if constexpr (Paged) {
                if (forbid_on && cx.forbid.get(l, x, y) == forbid_gen) return detail::kHeurInf;
            } else {
                if (forbid_flat && forbid_flat[n] == forbid_gen) return detail::kHeurInf;
            }
            const uint8_t nf = [&]() {
                if constexpr (Paged) return cx.nodes.get(l, x, y).flags;
                else return nodes_flat[n].flags;
            }();
            const bool term = (nf & kFlagTerm) != 0;
            const bool fanout_goal = contract_on() && p.fanout && ((nf & kFlagGoal) != 0);
            const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
            const bool one = narrow ? disk_single(p.neck_disk) : single;
            if (!term && !fanout_goal) {
                if (one) {
                    if (!cell_track_ok(sc_arr[n], u_net)) return detail::kHeurInf;
                } else {
                    if (!static_and_wire_ok(net, l, x, y, disk_of(narrow ? p.neck_disk : p.track_disk))) return detail::kHeurInf;
                }
            }
            const int tocc = one ? cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(n), l, x, y)
                                 : track_occupancy(net, l, x, y, narrow, false, &cx);
            if (hard && tocc > 0) return detail::kHeurInf;
            const int vocc = via_check_impl<Paged>(cx, net, x, y);
            if (vocc < 0 || (hard && vocc > 0)) return detail::kHeurInf;
            const int occ = std::max(tocc, vocc);
            const float ht = 1.0f + hist_arr[n];
            return vc_f * std::min(occ == 0 ? ht : ht * (1.0f + pres * static_cast<float>(occ)), cell_cap);
        };
        long long hexp = 0;
        const bool use_par_fheur =
            opt_.parallel_astar && !contract_on() && !spec_master_ && !cx.concurrent && !cx.ov && !cx.spec_record && single &&
            !p.has_neck && cx.search_weight <= 0.0 && opt_.hist_increment >= 0.0 && opt_.astar_weight <= 1.0 + 1e-9;
        bool ok = false;
        if (use_par_fheur) {
            using ParState = detail::ShardedSearchState;
            constexpr int kShards = ParState::kShards;
            if (!cx.par_state) cx.par_state = std::make_unique<ParState>();
            std::array<FheurShardWork, kShards> swork{};
            SiteRec* const sites_flat_mut = Paged ? nullptr : cx.sites.flat_data();
            const uint32_t sgen = cx.search_gen;

            auto node_pass_cost_par = [&](int /*sh*/, int n, int l, int x, int y) -> float {
                if (corr_on && corr_arr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(y))) * cnx_ +
                                        div_cf_.div(static_cast<uint32_t>(x))] != corr_gen)
                    return detail::kHeurInf;
                if constexpr (Paged) {
                    if (forbid_on && cx.forbid.get(l, x, y) == forbid_gen) return detail::kHeurInf;
                } else {
                    if (forbid_flat && forbid_flat[n] == forbid_gen) return detail::kHeurInf;
                }
                const uint32_t sc = sc_arr[n];
                const uint8_t nf = [&]() {
                    if constexpr (Paged) return cx.nodes.get(l, x, y).flags;
                    else return nodes_flat[n].flags;
                }();
                if (!(nf & kFlagTerm) && !cell_track_ok(sc, u_net)) return detail::kHeurInf;
                const int occ = cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(n), l, x, y);
                if (hard) {
                    if (occ > 0) return detail::kHeurInf;
                    return 1.0f + hist_arr[n];
                }
                const float ht = 1.0f + hist_arr[n];
                return occ == 0 ? ht : ht * (1.0f + pres * static_cast<float>(occ));
            };
            auto track_edge_ok_par = [&](int sh, int v, int d, int u, int l, int vx, int vy, int ux, int uy) -> bool {
                const uint8_t vf = [&]() {
                    if constexpr (Paged) return cx.nodes.get(l, vx, vy).flags;
                    else return nodes_flat[v].flags;
                }();
                const uint8_t uf = [&]() {
                    if constexpr (Paged) return cx.nodes.get(l, ux, uy).flags;
                    else return nodes_flat[u].flags;
                }();
                auto& sw = swork[static_cast<std::size_t>(sh)];
                auto& qs = cx.par_state->shards[static_cast<std::size_t>(sh)].qs;
                if ((vf | uf) & kFlagTerm) {
                    ++sw.exact_checks;
                    return exact_ok_ro(qs, net, l, center(ux, uy), center(vx, vy), p.w);
                }
                if (!((sc_arr[v] | sc_arr[u]) & kStaticNear)) return true;
                const int32_t bl = edge_blocker_ro(qs, v, d, sw.edge_lookups, sw.edge_misses);
                return bl == kFree || bl == net;
            };
            auto node_via_cost_par = [&](int sh, int n, int l, int x, int y) -> float {
                const std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
                const uint8_t s_own = [&]() {
                    if constexpr (Paged) return cx.sites.get(x, y).own;
                    else return sites_flat[c].own;
                }();
                if (no_via_arr[c] || s_own) return detail::kHeurInf;
                if constexpr (Paged) {
                    if (forbid_on && cx.forbid.get(l, x, y) == forbid_gen) return detail::kHeurInf;
                } else {
                    if (forbid_flat && forbid_flat[n] == forbid_gen) return detail::kHeurInf;
                }
                const uint8_t nf = [&]() {
                    if constexpr (Paged) return cx.nodes.get(l, x, y).flags;
                    else return nodes_flat[n].flags;
                }();
                if (!(nf & kFlagTerm) && !cell_track_ok(sc_arr[n], u_net)) return detail::kHeurInf;
                const int tocc = cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(n), l, x, y);
                if (hard && tocc > 0) return detail::kHeurInf;
                bool via_missed = false;
                const int vocc = via_check_ro<Paged>(cx, net, x, y, sgen, via_missed);
                if (via_missed) {
                    auto& sw = swork[static_cast<std::size_t>(sh)];
                    ++sw.via_checks;
                    sw.site_writes.push_back({x, y, vocc});
                }
                if (vocc < 0 || (hard && vocc > 0)) return detail::kHeurInf;
                const int occ = std::max(tocc, vocc);
                const float ht = 1.0f + hist_arr[n];
                return vc_f * (occ == 0 ? ht : ht * (1.0f + pres * static_cast<float>(occ)));
            };
            auto master_sync = [&]() {
                for (int s = 0; s < kShards; ++s) {
                    auto& sw = swork[static_cast<std::size_t>(s)];
                    cx.exact_checks += sw.exact_checks;
                    cx.edge_lookups += sw.edge_lookups;
                    cx.edge_misses += sw.edge_misses;
                    cx.via_checks += sw.via_checks;
                    sw.exact_checks = 0;
                    sw.edge_lookups = 0;
                    sw.edge_misses = 0;
                    sw.via_checks = 0;
                    for (const auto& w : sw.site_writes) {
                        SiteRec& sr = [&]() -> SiteRec& {
                            if constexpr (Paged) return cx.sites.mut(w.x, w.y);
                            else return sites_flat_mut[static_cast<std::size_t>(w.y) * nx_ + w.x];
                        }();
                        sr.seen = sgen;
                        sr.occ = static_cast<uint16_t>(w.occ < 0 ? 0xFFFF : std::min(w.occ, 0xFFFE));
                    }
                    sw.site_writes.clear();
                }
            };

            detail::SingleCcdPool* use_pool = par_pool;
            int local_want = 1;
            if (!use_pool) {
                local_want = parallel_search_threads(opt_.threads);
                if (local_want > 1) {
                    if (!par_pool_ || par_pool_->max_threads() < local_want) {
                        par_pool_ = std::make_unique<detail::SingleCcdPool>(local_want);
                    }
                    use_pool = par_pool_.get();
                }
            }
            if (!par_pool && use_pool && local_want > 1) {
                detail::SingleCcdPool::ActiveGuard guard(use_pool, local_want);
                ok = cx.fheur.build_parallel(use_pool, cx.marked_goals, sources, rx0, ry0, rx1, ry1,
                                             cx.no_track_layers, !cx.forbid_vias && p.via >= 0, kHeurCapMult,
                                             kHeurCapAdd, dir_step_, decode_fn, node_pass_cost_par, track_edge_ok_par,
                                             node_via_cost_par, hexp, kHeurFineMaxExp, master_sync);
            } else {
                ok = cx.fheur.build_parallel(use_pool, cx.marked_goals, sources, rx0, ry0, rx1, ry1,
                                             cx.no_track_layers, !cx.forbid_vias && p.via >= 0, kHeurCapMult,
                                             kHeurCapAdd, dir_step_, decode_fn, node_pass_cost_par, track_edge_ok_par,
                                             node_via_cost_par, hexp, kHeurFineMaxExp, master_sync);
            }
        } else if (contract_on()) {
            const detail::FineBackwardHeuristic::UnitsConfig ucfg =
                units_cfg ? *units_cfg : detail::FineBackwardHeuristic::UnitsConfig{};
            ok = cx.fheur.build_units(cx.marked_goals, sources, rx0, ry0, rx1, ry1, cx.no_track_layers,
                                      !cx.forbid_vias && p.via >= 0, kHeurCapMult, kHeurCapAdd, dir_step_, decode_fn,
                                      node_pass_cost, track_edge_ok, node_via_cost, hexp, kHeurFineMaxExp, ucfg);
        } else {
            ok = cx.fheur.build(cx.marked_goals, sources, rx0, ry0, rx1, ry1, cx.no_track_layers,
                                !cx.forbid_vias && p.via >= 0, kHeurCapMult, kHeurCapAdd, dir_step_, decode_fn,
                                node_pass_cost, track_edge_ok, node_via_cost, hexp, kHeurFineMaxExp);
        }
        if (contract_on()) {
            cx.search_nodes += hexp;  // the bound changes no path, so it has no charge
        } else {
            cx.coarse_expansions += hexp;
            cx.heur_expansions += hexp;
        }
        cx.hcache_key = key;
        cx.hcache_source_hash = src_hash;
        cx.hcache_valid = ok || cx.fheur.exhausted();
        cx.fheur_mono_key = mkey;
        cx.fheur_mono_src_hash = src_hash;
        cx.fheur_mono_valid = ok || cx.fheur.exhausted();
        return ok;
    }

    if (contract_on()) {
        if (cx.cheur.sx() == 0) cx.cheur.init(nl_, nx_, ny_);
        if (cx.hterm_sq.empty() && nx_ > 0 && ny_ > 0 && nl_ > 0) {
            cx.hterm_sq.assign(static_cast<std::size_t>(nl_) * hs_plane, 0);
            cx.hterm_gen = 1;
            for (int n : cx.marked_terms) {
                int tl, tx, ty;
                decode(n, tl, tx, ty);
                cx.hterm_sq[static_cast<std::size_t>(tl) * hs_plane +
                            static_cast<std::size_t>(ty >> kHeurShift) * hsx_ + (tx >> kHeurShift)] = cx.hterm_gen;
            }
        }
        const bool hard = is_hard(cx);
        const float pres = cur_pres(cx);
        auto blk_clean_range = [&](int fx0, int fy0, int fx1, int fy1, bool check_occ, bool check_hist) -> bool {
            const int bx0 = fx0 >> 3, bx1 = fx1 >> 3, by0 = fy0 >> 3, by1 = fy1 >> 3;
            const uint16_t* ob = use_margin(cx) ? blk_nz_m_.data() : blk_nz_.data();
            const uint8_t* ov_blk = cx.ov ? cx.ov->blk_dirty.data() : nullptr;
            for (int by = by0; by <= by1; ++by) {
                const std::size_t row = static_cast<std::size_t>(by) * blk_nx_;
                for (int bx = bx0; bx <= bx1; ++bx) {
                    if (check_occ && (ob[row + bx] != 0 || (ov_blk && ov_blk[row + bx] != 0))) return false;
                    if (check_hist && blk_nz_h_[row + bx] != 0) return false;
                }
            }
            return true;
        };
        auto eval_sq_c = [&](int l, int X, int Y, int fx0, int fy0, int fx1, int fy1) -> float {
            const int X1 = std::min(hsx_ - 1, fx1 >> kHeurShift);
            const int Y1 = std::min(hsy_ - 1, fy1 >> kHeurShift);
            bool all_free = true;
            bool all_blocked = true;
            for (int yy = Y; yy <= Y1; ++yy) {
                for (int xx = X; xx <= X1; ++xx) {
                    const std::size_t si = static_cast<std::size_t>(l) * hs_plane + static_cast<std::size_t>(yy) * hsx_ + xx;
                    const uint8_t kind = h_stat_kind_[si];
                    if (kind != 1) all_free = false;
                    if (kind != 0 || (!cx.hterm_sq.empty() && cx.hterm_sq[si] == cx.hterm_gen)) all_blocked = false;
                }
            }
            if (all_blocked && single && !p.fanout) return detail::kHeurInf;
            if (single && !p.has_neck && !cx.forbid_on && !cx.corr_on && all_free) {
                if (blk_clean_range(fx0, fy0, fx1, fy1, hard || pres > 0.0f, true)) return 1.0f;
            }
            const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
            const bool one_tile = Paged && ((fx0 >> detail::kTileShift) == (fx1 >> detail::kTileShift)) &&
                                  ((fy0 >> detail::kTileShift) == (fy1 >> detail::kTileShift));
            const NodeRec* nt = nullptr;
            const uint32_t* ft = nullptr;
            if constexpr (Paged) {
                if (one_tile) {
                    nt = cx.nodes.tile_ptr(l, fx0, fy0);
                    ft = cx.forbid_on ? cx.forbid.tile_ptr(l, fx0, fy0) : nullptr;
                }
            }
            float best = detail::kHeurInf;
            for (int y = fy0; y <= fy1; ++y) {
                const std::size_t crow =
                    cx.corr_on ? static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(y))) * cnx_ : 0;
                const std::size_t row = lbase + static_cast<std::size_t>(y) * nx_;
                const std::size_t yoff =
                    one_tile ? (static_cast<std::size_t>(y & detail::kTileMask) << detail::kTileShift) : 0;
                for (int x = fx0; x <= fx1; ++x) {
                    if (cx.corr_on && cx.corr[crow + div_cf_.div(static_cast<uint32_t>(x))] != cx.corr_gen) continue;
                    const std::size_t ni = row + x;
                    uint8_t nf = 0u;
                    if constexpr (Paged) {
                        if (one_tile) {
                            const std::size_t toff = yoff | static_cast<std::size_t>(x & detail::kTileMask);
                            if (ft && ft[toff] == cx.forbid_gen) continue;
                            nf = nt ? nt[toff].flags : 0u;
                        } else {
                            if (cx.forbid_on && cx.forbid.get(l, x, y) == cx.forbid_gen) continue;
                            nf = cx.nodes.get(l, x, y).flags;
                        }
                    } else {
                        if (forbid_flat && forbid_flat[ni] == cx.forbid_gen) continue;
                        nf = nodes_flat[ni].flags;
                    }
                    const uint32_t sc = static_cell_[ni];
                    const bool term = (nf & kFlagTerm) != 0;
                    const bool fanout_goal = p.fanout && ((nf & kFlagGoal) != 0);
                    if (!term && !fanout_goal && !wide_cell_ok(ni, l, x, y, sc)) continue;
                    const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
                    const bool one = narrow ? disk_single(p.neck_disk) : single;
                    const int occ = one ? cell_occ_ctx_t<Paged>(cx, ni, l, x, y)
                                        : track_occupancy(net, l, x, y, narrow, false, &cx);
                    if (hard && occ > 0) continue;
                    const float nc = std::min(hard ? (1.0f + hist_[ni]) : node_cost(cx, static_cast<int>(ni), occ), cell_cap);
                    if (nc < best) {
                        best = nc;
                        if (best <= 1.0f) return 1.0f;
                    }
                }
            }
            return best;
        };
        auto eval_via_c = [&](int dest_l, int X, int Y, int fx0, int fy0, int fx1, int fy1) -> float {
            const int X1 = std::min(hsx_ - 1, fx1 >> kHeurShift);
            const int Y1 = std::min(hsy_ - 1, fy1 >> kHeurShift);
            bool any_via_stat = false;
            bool all_blocked = true;
            for (int yy = Y; yy <= Y1; ++yy) {
                for (int xx = X; xx <= X1; ++xx) {
                    if (h_stat_via_[static_cast<std::size_t>(yy) * hsx_ + xx] != 0) any_via_stat = true;
                    const std::size_t si =
                        static_cast<std::size_t>(dest_l) * hs_plane + static_cast<std::size_t>(yy) * hsx_ + xx;
                    if (h_stat_kind_[si] != 0 || (!cx.hterm_sq.empty() && cx.hterm_sq[si] == cx.hterm_gen))
                        all_blocked = false;
                }
            }
            if (!any_via_stat) return detail::kHeurInf;
            if (all_blocked && single && !p.fanout) return detail::kHeurInf;
            const std::size_t lbase = static_cast<std::size_t>(dest_l) * layer_cells_;
            const std::size_t si0 = static_cast<std::size_t>(dest_l) * hs_plane + static_cast<std::size_t>(Y) * hsx_ + X;
            if (single && !p.has_neck && !cx.forbid_on && !cx.corr_on && h_stat_kind_[si0] == 1) {
                const ViaClass& vc = via_classes_[p.via_class];
                const std::size_t c0 = static_cast<std::size_t>(fy0) * nx_ + fx0;
                const uint8_t own0 = [&]() {
                    if constexpr (Paged) return cx.sites.get(fx0, fy0).own;
                    else return sites_flat[c0].own;
                }();
                if (!own0 && vc.sites[c0] == ViaClass::Site::Free && cell_track_ok(static_cell_[lbase + c0], u_net)) {
                    if (blk_clean_range(std::max(0, fx0 - vc.r), std::max(0, fy0 - vc.r),
                                        std::min(nx_ - 1, fx0 + vc.r), std::min(ny_ - 1, fy0 + vc.r),
                                        hard || pres > 0.0f, true))
                        return vc_f;
                }
            }
            const bool one_tile = Paged && ((fx0 >> detail::kTileShift) == (fx1 >> detail::kTileShift)) &&
                                  ((fy0 >> detail::kTileShift) == (fy1 >> detail::kTileShift));
            const NodeRec* nt = nullptr;
            const SiteRec* st = nullptr;
            const uint32_t* ft = nullptr;
            if constexpr (Paged) {
                if (one_tile) {
                    nt = cx.nodes.tile_ptr(dest_l, fx0, fy0);
                    st = cx.sites.tile_ptr(fx0, fy0);
                    ft = cx.forbid_on ? cx.forbid.tile_ptr(dest_l, fx0, fy0) : nullptr;
                }
            }
            float best = detail::kHeurInf;
            for (int y = fy0; y <= fy1; ++y) {
                const std::size_t crow =
                    cx.corr_on ? static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(y))) * cnx_ : 0;
                const std::size_t srow = static_cast<std::size_t>(y) * nx_;
                const std::size_t yoff =
                    one_tile ? (static_cast<std::size_t>(y & detail::kTileMask) << detail::kTileShift) : 0;
                for (int x = fx0; x <= fx1; ++x) {
                    if (cx.corr_on && cx.corr[crow + div_cf_.div(static_cast<uint32_t>(x))] != cx.corr_gen) continue;
                    const std::size_t c = srow + x;
                    const std::size_t ni = lbase + c;
                    uint8_t nf = 0u;
                    if constexpr (Paged) {
                        if (one_tile) {
                            const std::size_t toff = yoff | static_cast<std::size_t>(x & detail::kTileMask);
                            if (no_via_[c] || (st && st[toff].own)) continue;
                            if (ft && ft[toff] == cx.forbid_gen) continue;
                            nf = nt ? nt[toff].flags : 0u;
                        } else {
                            if (no_via_[c] || cx.sites.get(x, y).own) continue;
                            if (cx.forbid_on && cx.forbid.get(dest_l, x, y) == cx.forbid_gen) continue;
                            nf = cx.nodes.get(dest_l, x, y).flags;
                        }
                    } else {
                        if (no_via_[c] || sites_flat[c].own) continue;
                        if (forbid_flat && forbid_flat[ni] == cx.forbid_gen) continue;
                        nf = nodes_flat[ni].flags;
                    }
                    const uint32_t sc = static_cell_[ni];
                    const bool term = (nf & kFlagTerm) != 0;
                    const bool fanout_goal = p.fanout && ((nf & kFlagGoal) != 0);
                    const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
                    const bool one = narrow ? disk_single(p.neck_disk) : single;
                    if (!term && !fanout_goal && !cell_track_ok(sc, u_net) && !(!one && (sc & (kStaticNear | kStaticNearWide))))
                        continue;
                    const int tocc = one ? cell_occ_ctx_t<Paged>(cx, ni, dest_l, x, y)
                                         : track_occupancy(net, dest_l, x, y, narrow, false, &cx);
                    if (hard && tocc > 0) continue;
                    const int vocc = via_check_impl<Paged>(cx, net, x, y);
                    if (vocc < 0 || (hard && vocc > 0)) continue;
                    const float nc = vc_f * std::min(hard ? (1.0f + hist_[ni])
                                                          : node_cost(cx, static_cast<int>(ni), std::max(tocc, vocc)),
                                                     cell_cap);
                    if (nc < best) {
                        best = nc;
                        if (best <= vc_f) return vc_f;
                    }
                }
            }
            return best;
        };
        long long hexp = 0;
        const bool ok = cx.cheur.build_units(cx.marked_goals, sources, rx0, ry0, rx1, ry1, cx.no_track_layers,
                                             !cx.forbid_vias && p.via >= 0, kHeurCapMult, kHeurCapAdd, dir_step_,
                                             decode_fn, eval_sq_c, eval_via_c, hexp, coarse_max_exp, req_max_f);
        cx.search_nodes += hexp;
        cx.hcache_key = key;
        cx.hcache_source_hash = src_hash;
        cx.hcache_valid = ok || cx.cheur.exhausted();
        cx.heur_mono_key = mkey;
        cx.heur_mono_src_hash = src_hash;
        cx.heur_mono_valid = ok || cx.cheur.exhausted();
        return ok;
    }

    if (cx.heur.sx() == 0) cx.heur.init(nl_, nx_, ny_, kHeurShift);
    if (cx.hterm_sq.empty() && nx_ > 0 && ny_ > 0 && nl_ > 0) {
        cx.hterm_sq.assign(static_cast<std::size_t>(nl_) * hs_plane, 0);
        cx.hterm_gen = 1;
        for (int n : cx.marked_terms) {
            int tl, tx, ty;
            decode(n, tl, tx, ty);
            cx.hterm_sq[static_cast<std::size_t>(tl) * hs_plane +
                        static_cast<std::size_t>(ty >> kHeurShift) * hsx_ + (tx >> kHeurShift)] = cx.hterm_gen;
        }
    }
    const bool hard = is_hard(cx);
    const float pres = cur_pres(cx);
    auto blk_clean_range = [&](int fx0, int fy0, int fx1, int fy1, bool check_occ, bool check_hist) -> bool {
        const int bx0 = fx0 >> 3, bx1 = fx1 >> 3, by0 = fy0 >> 3, by1 = fy1 >> 3;
        const uint16_t* ob = use_margin(cx) ? blk_nz_m_.data() : blk_nz_.data();
        const uint8_t* ov_blk = cx.ov ? cx.ov->blk_dirty.data() : nullptr;
        for (int by = by0; by <= by1; ++by) {
            const std::size_t row = static_cast<std::size_t>(by) * blk_nx_;
            for (int bx = bx0; bx <= bx1; ++bx) {
                if (check_occ && (ob[row + bx] != 0 || (ov_blk && ov_blk[row + bx] != 0))) return false;
                if (check_hist && blk_nz_h_[row + bx] != 0) return false;
            }
        }
        return true;
    };

    auto eval_sq = [&](int l, int X, int Y, int fx0, int fy0, int fx1, int fy1) -> float {
        const std::size_t si = static_cast<std::size_t>(l) * hs_plane + static_cast<std::size_t>(Y) * hsx_ + X;
        const bool has_term = !cx.hterm_sq.empty() && cx.hterm_sq[si] == cx.hterm_gen;
        const uint8_t kind = h_stat_kind_[si];
        if (kind == 0 && !has_term && single) return detail::kHeurInf;
        const bool interior = (fx0 == (X << kHeurShift)) && (fy0 == (Y << kHeurShift)) &&
                              (fx1 == std::min(nx_ - 1, ((X + 1) << kHeurShift) - 1)) &&
                              (fy1 == std::min(ny_ - 1, ((Y + 1) << kHeurShift) - 1));
        if (single && !p.has_neck && interior && !cx.forbid_on && !cx.corr_on && kind == 1) {
            const bool check_occ = hard || pres > 0.0f;
            if (blk_clean_range(fx0, fy0, fx1, fy1, check_occ, true)) return 1.0f;
        }
        const std::size_t lbase = static_cast<std::size_t>(l) * layer_cells_;
        const NodeRec* nt = nullptr;
        const uint32_t* ft = nullptr;
        if constexpr (Paged) {
            // A B=4 square sits wholly inside one 32x32 tile (4 divides 32): resolve tile pointers once.
            nt = cx.nodes.tile_ptr(l, fx0, fy0);
            ft = cx.forbid_on ? cx.forbid.tile_ptr(l, fx0, fy0) : nullptr;
        }
        float best = detail::kHeurInf;
        for (int y = fy0; y <= fy1; ++y) {
            const std::size_t crow = cx.corr_on ? static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(y))) * cnx_ : 0;
            const std::size_t row = lbase + static_cast<std::size_t>(y) * nx_;
            const std::size_t yoff = Paged ? (static_cast<std::size_t>(y & detail::kTileMask) << detail::kTileShift) : 0;
            for (int x = fx0; x <= fx1; ++x) {
                if (cx.corr_on && cx.corr[crow + div_cf_.div(static_cast<uint32_t>(x))] != cx.corr_gen) continue;
                const std::size_t ni = row + x;
                uint8_t nf = 0u;
                if constexpr (Paged) {
                    const std::size_t toff = yoff | static_cast<std::size_t>(x & detail::kTileMask);
                    if (ft && ft[toff] == cx.forbid_gen) continue;
                    nf = nt ? nt[toff].flags : 0u;
                } else {
                    if (forbid_flat && forbid_flat[ni] == cx.forbid_gen) continue;
                    nf = nodes_flat[ni].flags;
                }
                const uint32_t sc = static_cell_[ni];
                const bool term = (nf & kFlagTerm) != 0;
                if (!term && !wide_cell_ok(ni, l, x, y, sc)) continue;
                const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
                const bool one = narrow ? disk_single(p.neck_disk) : single;
                const int occ = one ? cell_occ_ctx_t<Paged>(cx, ni, l, x, y)
                                    : track_occupancy(net, l, x, y, narrow, false, &cx);
                if (hard && occ > 0) continue;
                const float nc = hard ? (1.0f + hist_[ni]) : node_cost(cx, static_cast<int>(ni), occ);
                if (nc < best) {
                    best = nc;
                    if (best <= 1.0f) return 1.0f;
                }
            }
        }
        return best;
    };

    auto eval_via = [&](int dest_l, int X, int Y, int fx0, int fy0, int fx1, int fy1) -> float {
        if (h_stat_via_[static_cast<std::size_t>(Y) * hsx_ + X] == 0) return detail::kHeurInf;
        const std::size_t si = static_cast<std::size_t>(dest_l) * hs_plane + static_cast<std::size_t>(Y) * hsx_ + X;
        const bool has_term = !cx.hterm_sq.empty() && cx.hterm_sq[si] == cx.hterm_gen;
        const uint8_t kind = h_stat_kind_[si];
        if (kind == 0 && !has_term && single) return detail::kHeurInf;
        const std::size_t lbase = static_cast<std::size_t>(dest_l) * layer_cells_;
        // O(1) fast path for open squares: if one corner cell is statically free for both track
        // and via and its 8x8 occupancy/history neighborhood is clean, via cost is exactly vc_f.
        if (single && !p.has_neck && !cx.forbid_on && !cx.corr_on && kind == 1) {
            const ViaClass& vc = via_classes_[p.via_class];
            const std::size_t c0 = static_cast<std::size_t>(fy0) * nx_ + fx0;
            const uint8_t own0 = [&]() {
                if constexpr (Paged) return cx.sites.get(fx0, fy0).own;
                else return sites_flat[c0].own;
            }();
            if (!own0 && vc.sites[c0] == ViaClass::Site::Free && cell_track_ok(static_cell_[lbase + c0], u_net)) {
                const bool check_occ = hard || pres > 0.0f;
                if (blk_clean_range(std::max(0, fx0 - vc.r), std::max(0, fy0 - vc.r),
                                    std::min(nx_ - 1, fx0 + vc.r), std::min(ny_ - 1, fy0 + vc.r), check_occ, true))
                    return vc_f;
            }
        }
        const NodeRec* nt = nullptr;
        const SiteRec* st = nullptr;
        const uint32_t* ft = nullptr;
        if constexpr (Paged) {
            nt = cx.nodes.tile_ptr(dest_l, fx0, fy0);
            st = cx.sites.tile_ptr(fx0, fy0);
            ft = cx.forbid_on ? cx.forbid.tile_ptr(dest_l, fx0, fy0) : nullptr;
        }
        float best = detail::kHeurInf;
        for (int y = fy0; y <= fy1; ++y) {
            const std::size_t crow = cx.corr_on ? static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(y))) * cnx_ : 0;
            const std::size_t srow = static_cast<std::size_t>(y) * nx_;
            const std::size_t yoff = Paged ? (static_cast<std::size_t>(y & detail::kTileMask) << detail::kTileShift) : 0;
            for (int x = fx0; x <= fx1; ++x) {
                if (cx.corr_on && cx.corr[crow + div_cf_.div(static_cast<uint32_t>(x))] != cx.corr_gen) continue;
                const std::size_t c = srow + x;
                const std::size_t ni = lbase + c;
                uint8_t nf = 0u;
                if constexpr (Paged) {
                    const std::size_t toff = yoff | static_cast<std::size_t>(x & detail::kTileMask);
                    if (no_via_[c] || (st && st[toff].own)) continue;
                    if (ft && ft[toff] == cx.forbid_gen) continue;
                    nf = nt ? nt[toff].flags : 0u;
                } else {
                    if (no_via_[c] || sites_flat[c].own) continue;
                    if (forbid_flat && forbid_flat[ni] == cx.forbid_gen) continue;
                    nf = nodes_flat[ni].flags;
                }
                const uint32_t sc = static_cell_[ni];
                const bool term = (nf & kFlagTerm) != 0;
                const bool narrow = p.has_neck && ((nf & kFlagNeck) != 0);
                const bool one = narrow ? disk_single(p.neck_disk) : single;
                if (!term && !cell_track_ok(sc, u_net) && !(!one && (sc & (kStaticNear | kStaticNearWide)))) continue;
                const int tocc = one ? cell_occ_ctx_t<Paged>(cx, ni, dest_l, x, y)
                                     : track_occupancy(net, dest_l, x, y, narrow, false, &cx);
                if (hard && tocc > 0) continue;
                const int vocc = via_check_impl<Paged>(cx, net, x, y);
                if (vocc < 0 || (hard && vocc > 0)) continue;
                const float nc = hard ? (vc_f * (1.0f + hist_[ni]))
                                      : (vc_f * node_cost(cx, static_cast<int>(ni), std::max(tocc, vocc)));
                if (nc < best) {
                    best = nc;
                    if (best <= vc_f) return vc_f;
                }
            }
        }
        return best;
    };

    long long hexp = 0;
    const bool via_weighted = cx.search_weight > 0.0;
    const float cmult = via_weighted ? 1.02f : kHeurCapMult;
    const float cadd = via_weighted ? 8.0f : kHeurCapAdd;
    const long long cmax = via_weighted ? (cx.heur_cap > 0 ? cx.heur_cap : 16000LL) : 0LL;
    const bool ok = cx.heur.build(cx.marked_goals, sources, rx0, ry0, rx1, ry1, cx.no_track_layers,
                                  !cx.forbid_vias && p.via >= 0,
                                  cmult, cadd, decode_fn, eval_sq, eval_via, hexp, &dir_step_, cmax);
    cx.coarse_expansions += hexp;
    cx.heur_expansions += hexp;
    cx.hcache_key = key;
    cx.hcache_source_hash = src_hash;
    cx.hcache_valid = ok || cx.heur.exhausted();
    cx.heur_mono_key = mkey;
    cx.heur_mono_src_hash = src_hash;
    cx.heur_mono_valid = ok || cx.heur.exhausted();
    if (cx.wave_log) cx.wave_log->heuristic_sources = sources;
    return ok;
}

bool GridRouter::activate_coarse_heuristic(Ctx& cx, int net, const std::vector<int>& sources, int rx0, int ry0, int rx1,
                                           int ry1, bool fine_stage) {
    if (use_paged_scratch_)
        return activate_coarse_heuristic_impl<true>(cx, net, sources, rx0, ry0, rx1, ry1, fine_stage);
    return activate_coarse_heuristic_impl<false>(cx, net, sources, rx0, ry0, rx1, ry1, fine_stage);
}

// Search a superset of the A* graph. Ignore bends, diagonal restrictions,
// edge clearances and previous vias. A meeting proves nothing. Only an
// empty frontier proves that the two terminal sets cannot connect.
template <class Decode, class Allow, class Via>
static bool disconnected(const std::vector<int>& sources, const std::vector<int>& goals,
                         int x0, int y0, int x1, int y1, int layers, int stride, int plane,
                         Decode decode, Allow allow, Via via) {
    const int width = x1 - x0 + 1;
    const int height = y1 - y0 + 1;
    const auto cells = static_cast<std::size_t>(width) * height * layers;
    // Two queues grow towards each other. Each cell enters one queue at most once.
    std::unique_ptr<uint8_t[]> seen(new (std::nothrow) uint8_t[cells]{});
    std::unique_ptr<int[]> queue(new (std::nothrow) int[cells]);
    if (!seen || !queue) return false;  // Without a proof, continue A*.

    std::size_t head[2] = {}, tail[2] = {};
    auto slot = [&](int side, std::size_t pos) { return side ? cells - 1 - pos : pos; };
    auto visit = [&](int side, int n, int l, int x, int y, bool seed) {
        if (x < x0 || x > x1 || y < y0 || y > y1) return true;
        auto& mark = seen[(static_cast<std::size_t>(l) * height + (y - y0)) * width + (x - x0)];
        if (mark) return mark == side + 1;
        if (!seed && !allow(n, l, x, y)) return true;
        mark = static_cast<uint8_t>(side + 1);
        queue[slot(side, tail[side]++)] = n;
        return true;
    };
    for (int side : {0, 1}) {
        for (int n : side ? goals : sources) {
            int l, x, y;
            decode(n, l, x, y);
            if (!visit(side, n, l, x, y, true)) return false;
        }
    }
    int side = 0;
    while (head[0] < tail[0] && head[1] < tail[1]) {
        const int n = queue[slot(side, head[side]++)];
        int l, x, y;
        decode(n, l, x, y);
        for (int d = 0; d < 8; ++d) {
            const int xx = x + kDx[d], yy = y + kDy[d];
            if (xx < x0 || xx > x1 || yy < y0 || yy > y1) continue;
            if (!visit(side, n + kDy[d] * stride + kDx[d], l, xx, yy, false)) return false;
        }
        if (layers > 1 && via(x, y)) {
            for (int other = 0; other < layers; ++other)
                if (other != l && !visit(side, n + (other - l) * plane, other, x, y, false)) return false;
        }
        side ^= 1;
    }
    return true;
}

namespace {

// A* stores one best heading in each NodeRec. Its queue can still hold
// older offers from other headings. Under pressure keep the lowest key
// per node. Keep the same (cost, node) order as the ordinary heap.
template <class Heap>
class WindowHeap {
    Heap& ordinary_;
    uint64_t* keys_;
    std::size_t size_ = 0, limit_;

public:
    WindowHeap(Heap& heap, uint64_t* keys, std::size_t limit) : ordinary_(heap), keys_(keys), limit_(limit) {}
    void clear() {
        size_ = 0;
        ordinary_.clear();
    }
    bool empty() const { return keys_ ? !size_ : ordinary_.empty(); }
    uint64_t top() const { return keys_ ? keys_[0] : ordinary_.top(); }
    uint64_t pop() {
        if (!keys_) return ordinary_.pop();
        std::pop_heap(keys_, keys_ + size_, std::greater<>{});
        return keys_[--size_];
    }
    void push(uint64_t key) {
        if (!keys_) return ordinary_.push(key);
        auto* first = keys_;
        if (size_ == limit_) {
            auto node = [](uint64_t k) { return static_cast<uint32_t>(k); };
            std::sort(first, first + size_, [&](uint64_t a, uint64_t b) {
                return node(a) != node(b) ? node(a) < node(b) : a < b;
            });
            std::size_t kept = 0;
            for (std::size_t i = 0; i < size_; ++i) {
                if (node(first[i]) == node(key)) key = std::min(key, first[i]);
                else if (!kept || node(first[i]) != node(first[kept - 1])) first[kept++] = first[i];
            }
            // The buffer has at least one slot for every node in the window.
            assert(kept < limit_);
            size_ = kept;
            std::make_heap(first, first + size_, std::greater<>{});
        }
        first[size_++] = key;
        std::push_heap(first, first + size_, std::greater<>{});
    }
};

}  // namespace

template <bool Paged, bool Contract>
bool GridRouter::search_window_impl(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0,
                                    int rx1, int ry1, std::vector<int>& path) {
    ++cx.search_gen;
    if (cx.search_gen == 0) {
        clear_marks(cx, &NodeRec::seen);
        clear_sites(cx, &SiteRec::seen);
        cx.search_gen = 1;
    }
    const NetPlan& p = plans_[net];
    ++cx.searches;
    const bool prof_corr = pass_corr_prof_ && cx.corr_pass_order >= 0;
    if (prof_corr) cx.corr_expanded_raw.clear();
    // Count the active records, both queues and the optional flood before allocation.
    // The worker owns the grid. A capped search uses no extra distance tables.
    const bool hard_check = is_hard(cx) && opt_.reachability_abort;
    std::size_t slots = 0;
    std::unique_ptr<uint64_t[]> keys;
    if (opt_.search_mem_mb > 0) {
        const std::uint64_t budget = static_cast<std::uint64_t>(opt_.search_mem_mb) << 20;
        const std::uint64_t state = sizeof(NodeRec) + (partial_vias_active_ ? sizeof(Ctx::PartialViaMeta) : 0) +
                                    (hard_check ? sizeof(int) + sizeof(uint8_t) : 0);
        const std::uint64_t key = sizeof(uint64_t) * (Contract ? 2 : 1);
        const auto area = [&] { return static_cast<std::uint64_t>(rx1 - rx0 + 1) * (ry1 - ry0 + 1); };
        const auto bytes = [&](unsigned headings) { return sizeof(SiteRec) + nl_ * (state + headings * key); };
        unsigned headings = 8;
        if (area() > budget / bytes(headings)) {
            ++cx.search_mem_caps;
            headings = area() <= budget / bytes(4) ? 4 : 1;
        }
        if (area() > budget / bytes(headings)) {
            // Keep all endpoints in this window. Add the largest uniform margin that fits.
            int left = rx1, top = ry1, right = rx0, bottom = ry0;
            auto include = [&](const std::vector<int>& end) {
                for (int n : end) {
                    const int x = node_x(n), y = node_y(n);
                    if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
                    left = std::min(left, x);
                    right = std::max(right, x);
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                }
            };
            include(sources);
            include(cx.marked_goals);
            const auto fits = [&](int margin) {
                const auto w = (right + std::min(margin, rx1 - right)) - std::max(rx0, left - margin) + 1;
                const auto h = (bottom + std::min(margin, ry1 - bottom)) - std::max(ry0, top - margin) + 1;
                return static_cast<std::uint64_t>(w) * h <= budget / bytes(headings);
            };
            if (left > right || !fits(0)) {
                cx.limit_hit = cx.met_edge = true;
                ++cx.search_mem_refusals;
                return false;
            }
            int lo = 0, hi = std::max(rx1 - rx0, ry1 - ry0);
            while (hi - lo > 1) {
                const int mid = lo + (hi - lo) / 2;
                if (fits(mid)) lo = mid;
                else hi = mid;
            }
            rx0 = std::max(rx0, left - lo);
            rx1 = right + std::min(lo, rx1 - right);
            ry0 = std::max(ry0, top - lo);
            ry1 = bottom + std::min(lo, ry1 - bottom);
            ++cx.search_mem_windows;
        }
        slots = area() * nl_ * headings;
        keys.reset(new (std::nothrow) uint64_t[slots * (Contract ? 2 : 1)]);
        if (!keys) {
            cx.limit_hit = cx.met_edge = true;
            ++cx.search_mem_refusals;
            return false;
        }
        cx.search_peak_bytes = std::max(cx.search_peak_bytes, area() * bytes(headings));
    }
    WindowHeap open(cx.heap, keys.get(), slots);
    open.clear();
    auto push = [&open](float f, int node) { open.push(detail::heap_key(f, node)); };
    // The contract finds the path of least cost, so its bound has no weight.
    const double hw = Contract ? 1.0 : cx.search_weight > 0.0 ? cx.search_weight : opt_.astar_weight;
    const bool hard = is_hard(cx);
    const float pres = cur_pres(cx);
    const bool um = use_margin(cx);
    const bool post_neg = hard || is_penalised(cx);
    const std::vector<int>* fringe = nullptr;
    if (!post_neg && pass_index_ == 0 && !escape_fringe_.empty() && !escape_fringe_[net].empty())
        fringe = &escape_fringe_[net];
    cx.limit_hit = false;
    NodeRec* const nodes_flat = Paged ? nullptr : cx.nodes.flat_data();
    const SiteRec* const sites_flat = Paged ? nullptr : cx.sites.flat_data();
    const uint32_t* const forbid_flat = (!Paged && cx.forbid_on) ? cx.forbid.flat_data() : nullptr;
    // Tighten the target bounding box to goals actually reachable inside this window/corridor.
    int tx0 = nx_, ty0 = ny_, tx1 = -1, ty1 = -1;
    uint64_t goal_layers = 0;
    for (int gn : cx.marked_goals) {
        int gl, gx, gy;
        decode(gn, gl, gx, gy);
        if (gx < rx0 || gx > rx1 || gy < ry0 || gy > ry1) continue;
        if (cx.corr_on &&
            cx.corr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(gy))) * cnx_ +
                    div_cf_.div(static_cast<uint32_t>(gx))] != cx.corr_gen)
            continue;
        if constexpr (Paged) {
            if (cx.forbid_on && cx.forbid.get(gl, gx, gy) == cx.forbid_gen) continue;
        } else {
            if (forbid_flat && forbid_flat[gn] == cx.forbid_gen) continue;
        }
        if (hard && cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(gn), gl, gx, gy) > 0) continue;
        if (gx < tx0) tx0 = gx;
        if (gx > tx1) tx1 = gx;
        if (gy < ty0) ty0 = gy;
        if (gy > ty1) ty1 = gy;
        if (gl < 64) goal_layers |= uint64_t{1} << gl;
    }
    if (tx1 < tx0) {
        // No legal goal inside this window/corridor; leave met_edge true so a wider fallback still runs.
        cx.met_edge = true;
        return false;
    }
    (void)tbox;
    const bool via_weighted = !Contract && cx.search_weight > 0.0;
    const bool layer_via_lb =
        !partial_vias_active_ && (Contract || cx.wide_route) && !cx.forbid_vias && opt_.hist_increment >= 0.0 && goal_layers != 0;
    const float via_lb_f = static_cast<float>(cur_via_cost(cx));
    const float hw_f = static_cast<float>(hw);
    const bool lcost_on = policy_.layer_cost_active;
    const double min_lscale = lcost_on ? policy_.min_allowed_layer_cost(net) : 1.0;
    auto octile_h = [=](int l, int x, int y) {
        const int dx = x < tx0 ? tx0 - x : (x > tx1 ? x - tx1 : 0);
        const int dy = y < ty0 ? ty0 - y : (y > ty1 ? y - ty1 : 0);
        const double mn = static_cast<double>(dx < dy ? dx : dy);
        const double mx = static_cast<double>(dx < dy ? dy : dx);
        const double base_d = lcost_on ? ((mx - mn + mn * kSqrt2) * min_lscale) : (mx - mn + mn * kSqrt2);
        if (via_weighted) {
            float d = static_cast<float>(base_d);
            if (layer_via_lb && l < 64 && !(goal_layers & (uint64_t{1} << l))) d += via_lb_f;
            return d;
        }
        return static_cast<float>(base_d * hw);
    };
    // Obstacle- and congestion-aware backward A* activates in post-negotiation when a search
    // reaches its expansion trigger (and stays off when astar_weight > 1.0, except in via
    // reduction where the B=4 coarse heuristic guides the weighted search around walls).
    // On boards with unlocked boxed-in SMD/BGA via pockets, dense multi-ring via congestion
    // builds steep negotiation walls; enabling the same admissible heuristic lazily on
    // runaway penalized negotiation searches avoids multi-million-expansion floods while
    // leaving non-boxed boards and ordinary negotiation searches untouched.
    const auto distance = !slots && distance_bound_active_ ? static_distances(cx, net) : std::vector<double>{};
    const bool neg_boxed_heur = !post_neg && pres > 0.0f && !boxed_via_cells_.empty();
    const bool base_use_heur = !slots && distance.empty() && !partial_vias_active_ && !policy_.active && !cx.no_heur &&
                               (post_neg || neg_boxed_heur) &&
                               (Contract || via_weighted || opt_.astar_weight <= 1.0 + 1e-9) &&
                               opt_.bend_cost >= 0.0 && opt_.layer_direction_cost >= 0.0 && opt_.hist_increment >= 0.0;
    const bool use_heur = base_use_heur && !(Contract && opt_.contract_no_bound);
    const bool use_coarse = !Contract || kHeurContractCoarseTrigger > 0 || opt_.heuristic_trigger >= 0;
    const long long s2_trig = opt_.heuristic_stage2_trigger >= 0 ? opt_.heuristic_stage2_trigger
                              : Contract ? kHeurContractFineTrigger
                                         : (hard ? kHeurFineHardTrigger : (neg_boxed_heur ? 262144LL : kHeurFinePenTrigger));
    long long active_trigger = opt_.heuristic_trigger >= 0 ? opt_.heuristic_trigger
                               : Contract ? kHeurContractCoarseTrigger
                                          : (via_weighted ? 512LL : (neg_boxed_heur ? 131072LL : kHeurTrigger));
    if (Contract && use_coarse && opt_.heuristic_stage2_trigger >= 0 && opt_.heuristic_trigger < 0 && s2_trig > 0 &&
        active_trigger > s2_trig)
        active_trigger = s2_trig;
    const long long coarse_max_exp = kHeurContractCoarseMaxExp;
    bool heur_b4_active = false;
    bool heur_fine_active = false;
    bool lazy_trigger = use_heur && use_coarse && active_trigger > 0;
    bool stage2_pending = use_heur && !via_weighted && s2_trig > 0;
    auto h = [&]([[maybe_unused]] int node_idx, int l, int x, int y) -> float {
        if (!distance.empty()) return static_cast<float>(distance[node_idx]);
        float best = octile_h(l, x, y);
        if (heur_b4_active) {
            const float h1 = cx.heur.lookup(l, x, y);
            if (!std::isfinite(h1)) return detail::kHeurInf;
            if (h1 > best) best = h1;
        }
        if (heur_fine_active) {
            const float h2 = cx.fheur.lookup_t<Paged>(node_idx, l, x, y);
            if (!std::isfinite(h2)) return detail::kHeurInf;
            if (h2 > best) best = h2;
        }
        return via_weighted ? best * hw_f : best;
    };
    // Plan item 207: with Contract, NodeRec::g holds the bits of an integer cost (search_contract.hpp).
    const SearchContract rule = opt_.search_contract;
    const uint32_t straight_u = detail::cost_units(static_cast<float>(min_lscale));
    const uint32_t diagonal_u = std::min(detail::cost_units(static_cast<float>(kSqrt2) * static_cast<float>(min_lscale)),
                                         detail::add_cost(straight_u, straight_u));
    const uint32_t via_lb_u = layer_via_lb ? detail::cost_units(via_lb_f) : 0;
    const bool hist_nonneg_c = opt_.hist_increment >= 0.0;
    const bool no_vias_c = cx.forbid_vias || nl_ <= 1 || (!partial_vias_active_ && p.via < 0);
    std::array<std::array<uint32_t, 3>, 64> layer_aniso{};
    std::array<uint32_t, 3> all_aniso{straight_u, straight_u, diagonal_u};
    if constexpr (Contract) {
        if (hist_nonneg_c) {
            uint32_t ah = detail::kNoCost, av = detail::kNoCost, ad = detail::kNoCost;
            for (int l = 0; l < nl_; ++l) {
                const auto& dr = dir_step_[static_cast<std::size_t>(l)];
                uint32_t lh = std::min(detail::cost_units(dr[0]), detail::cost_units(dr[4]));
                uint32_t lv = std::min(detail::cost_units(dr[2]), detail::cost_units(dr[6]));
                uint32_t ld = std::min({detail::cost_units(dr[1]), detail::cost_units(dr[3]),
                                        detail::cost_units(dr[5]), detail::cost_units(dr[7])});
                detail::clamp_aniso_units(lh, lv, ld);
                if (l < 64) layer_aniso[static_cast<std::size_t>(l)] = {lh, lv, ld};
                const bool allowed = (l >= 32 || !(cx.no_track_layers & (1u << l))) &&
                                     (!policy_.net_layers_active || policy_.is_layer_allowed(net, l));
                if (allowed) {
                    ah = std::min(ah, lh);
                    av = std::min(av, lv);
                    ad = std::min(ad, ld);
                }
            }
            if (ah != detail::kNoCost) {
                detail::clamp_aniso_units(ah, av, ad);
                all_aniso = {ah, av, ad};
                // Keep every layer at or above all_aniso so via steps stay consistent.
                for (int l = 0; l < nl_ && l < 64; ++l) {
                    const bool allowed = (l >= 32 || !(cx.no_track_layers & (1u << l))) &&
                                         (!policy_.net_layers_active || policy_.is_layer_allowed(net, l));
                    if (!allowed) layer_aniso[static_cast<std::size_t>(l)] = all_aniso;
                }
            } else {
                for (int l = 0; l < nl_ && l < 64; ++l) layer_aniso[static_cast<std::size_t>(l)] = all_aniso;
            }
        } else {
            for (int l = 0; l < nl_ && l < 64; ++l) layer_aniso[static_cast<std::size_t>(l)] = all_aniso;
        }
    }
    [[maybe_unused]] auto box_units = [&](int l, int x, int y) -> uint32_t {
        const uint32_t planar =
            detail::aniso_box_octile_units(x, y, tx0, ty0, tx1, ty1, straight_u, straight_u, diagonal_u);
        const uint32_t lv = l < 64 && !(goal_layers & (uint64_t{1} << l)) ? via_lb_u : 0;
        return detail::add_cost(planar, lv);
    };
    [[maybe_unused]] auto tight_box_units = [&](int l, int x, int y) -> uint32_t {
        if (no_vias_c) {
            if (nl_ <= 64 && goal_layers != 0 && !(goal_layers & (uint64_t{1} << l))) return detail::kNoCost;
            const auto& la = l < 64 ? layer_aniso[static_cast<std::size_t>(l)] : all_aniso;
            return detail::aniso_box_octile_units(x, y, tx0, ty0, tx1, ty1, la[0], la[1], la[2]);
        }
        const uint32_t hall =
            detail::aniso_box_octile_units(x, y, tx0, ty0, tx1, ty1, all_aniso[0], all_aniso[1], all_aniso[2]);
        if (layer_via_lb && nl_ <= 64) {
            const uint32_t hvia = std::min(detail::add_cost(via_lb_u, hall), detail::kNoCost - 1);
            if (goal_layers & (uint64_t{1} << l)) {
                const auto& la = layer_aniso[static_cast<std::size_t>(l)];
                const uint32_t hsame = detail::aniso_box_octile_units(x, y, tx0, ty0, tx1, ty1, la[0], la[1], la[2]);
                return std::min(hsame, hvia);
            }
            return hvia;
        }
        return hall;
    };
    detail::LearnedPotential potential;
    if constexpr (Contract) {
        if (opt_.learned_potential)
            potential = detail::LearnedPotential(nx_, ny_, cx.marked_goals, std::min(all_aniso[0], all_aniso[1]),
                                                 all_aniso[2], hist_nonneg_c && pres >= 0 && !opt_.contract_no_bound, cx);
    }
    // A consistent lower bound on the units from a cell to a goal; kNoCost: there is no path.
    [[maybe_unused]] auto bound = [&]([[maybe_unused]] int node_idx, int l, int x, int y) -> uint32_t {
        if (opt_.contract_no_bound) return 0;
        uint32_t best = tight_box_units(l, x, y);
        if (best == detail::kNoCost) return detail::kNoCost;
        if (heur_b4_active) {
            const uint32_t coarse = cx.cheur.lookup_units(l, x, y);
            if (coarse == detail::kNoCost) return detail::kNoCost;
            if (coarse > best) best = coarse;
        }
        if (heur_fine_active) {
            const uint32_t fine = cx.fheur.lookup_units_t<Paged>(node_idx, l, x, y);
            if (fine == detail::kNoCost) return detail::kNoCost;
            if (fine > best) best = fine;
        }
        return potential.active() ? potential.bound(x, y, best) : best;
    };
    [[maybe_unused]] auto units_of = [](const NodeRec& r) { return std::bit_cast<uint32_t>(r.g); };
    [[maybe_unused]] auto cell_price = [](float cells) { return std::min(cells, detail::kMaxCellCost); };
    WindowHeap ties(cx.contract_ties, Contract && keys ? keys.get() + slots : nullptr, slots);
    if constexpr (Contract) ties.clear();
    uint32_t tie_f = 0;  // the bound of every cell in `ties`
    uint32_t max_cost = detail::kNoCost;
    const uint32_t flip = opt_.contract_reverse_heap ? ~0u : 0u;
    [[maybe_unused]] auto push_units = [&](uint32_t f, uint32_t g, int node) {
        const uint32_t low = static_cast<uint32_t>(node) ^ flip;
        if (!ties.empty() && f == tie_f) ties.push((static_cast<uint64_t>(g) << 32) | low);
        else open.push((static_cast<uint64_t>(f) << 32) | low);
    };
    [[maybe_unused]] auto rec_of = [&](int node) -> NodeRec& {
        if constexpr (Paged) return cx.nodes.mut_idx(static_cast<std::size_t>(node));
        else return nodes_flat[node];
    };
    // Offer cell `nb` the cost `ng` from cell `from`, reached in direction `dir`. True: it took it.
    [[maybe_unused]] auto offer = [&](int nb, int l, int x, int y, NodeRec* nr_ptr, uint32_t ng, int from,
                                      uint8_t from_dir, uint8_t dir, uint8_t since) -> bool {
        if (ng == detail::kNoCost) return false;
        const bool seen = nr_ptr != nullptr && nr_ptr->seen == cx.search_gen;
        const uint32_t old = seen ? units_of(*nr_ptr) : detail::kNoCost;
        if (ng > old) return false;
        if (ng == old) {
            const bool old_straight =
                rule == SearchContract::Straight && nr_ptr->parent >= 0 && rec_of(nr_ptr->parent).dir == nr_ptr->dir;
            if (!detail::tie_wins(rule, from, from_dir == dir, nr_ptr->parent, old_straight)) return false;
        }
        const uint32_t hu = bound(nb, l, x, y);
        if (hu == detail::kNoCost) return false;
        const uint32_t fu = detail::add_cost(ng, hu);
        if (fu > max_cost || fu == detail::kNoCost) return false;
        NodeRec& nr = nr_ptr ? *nr_ptr : cx.nodes.mut(l, x, y);
        // A cell that was expanded has its final label (search_contract.hpp).
        if (seen && (nr.flags & kFlagExpanded))
            throw std::logic_error("search contract: the lower bound of the search is not consistent");
        nr.seen = cx.search_gen;
        nr.g = std::bit_cast<float>(ng);
        nr.parent = from;
        nr.dir = dir;
        nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
        nr.since_via = since;
        if (ng != old) push_units(fu, ng, nb);
        return true;
    };
    // Single-cell checks (default-class nets) skip the disk loops; neighbours are
    // already inside the search window, which is inside the grid.
    const bool single = disk_single(p.track_disk);
    const auto& cnt = um ? count_m_ : count_;
    const bool count_dom = opt_.count_cost_first;
    const bool hist_nonneg = opt_.hist_increment >= 0.0;
#ifdef KR_NATIVE_GPU
    // All workers read frozen maps. Only worker zero owns the native queue.
    bool gpu_pending = !Contract && &cx == &ctx_[0] && !cx.own_stamp_on && !cx.ov && single && !p.has_neck && !count_dom && hist_nonneg &&
        pres >= 0 && !cx.spec_record &&
        gpu_prices_.begin(cx.expansions, rx0, ry0, rx1, ry1, nl_, nx_, ny_, hist_.data(), cnt.data(), pres);
    const float* gpu_prices = nullptr;
    unsigned gpu_poll = 0;
#endif
    const float vc_f = static_cast<float>(cur_via_cost(cx));
    // A trial can only raise the landing cost. The ordinary heuristic and
    // cost-first checks therefore remain lower bounds for every layer.
    const float* prices = opt_.trial_via_prices ? detail::trial_via_row(*opt_.trial_via_prices, net) : nullptr;
    const auto landing_cost = [&](int layer) { return prices ? vc_f * prices[layer] : vc_f; };
    const uint32_t via_u = detail::cost_units(vc_f);
    const int via_steps = p.via >= 0 ? detail::ceil_to_cell(p.via_spacing / g_) + 2 : 0;
    bool via_cache_valid = true;
    const int step_n[8] = {1, nx_ + 1, nx_, nx_ - 1, -1, -nx_ - 1, -nx_, -nx_ + 1};
    LegalityCounts& lc = cx.legality;
    float bend_tab[9][8];
    uint32_t bend_u[9][8];
    for (int a = 0; a < 9; ++a)
        for (int d = 0; d < 8; ++d) {
            float bc = static_cast<float>(opt_.bend_cost);
            int diff = std::abs(a - d);
            diff = std::min(diff, 8 - diff);
            bend_tab[a][d] = (a >= 8 || a == d) ? 0.0f : diff == 1 ? bc : diff == 2 ? 2 * bc : 8 * bc;
            bend_u[a][d] = bend_tab[a][d] > 0.0f ? detail::cost_units(bend_tab[a][d]) : 0u;
        }
    // Plan item 10: what a class net's tests already keep, read here; a first asking and the
    // self-check go to the functions. Each gives exactly what its function gives.
    const bool general = !single || p.has_neck;
    if (general) begin_class_memo(cx, net);
    const bool self_check = opt_.self_check;
    const uint32_t occ_gen = cx.occ_gen;
    const Ctx::OccMemo* const occ_flat[2] = {
        Paged ? nullptr : cx.occ_memo[0].flat_data(),
        Paged ? nullptr : cx.occ_memo[1].flat_data()};
    const auto* wave = wave_class_of_.empty() || cx.ov || um != margin_map() ? nullptr : wave_class_of_[net].data();
    auto occ_kept = [&](int node_idx, int l, int x, int y, int which, bool narrow) -> int {
        ++cx.occ_lookups;
        if (wave && wave[which]) {
            ++cx.bounds.wave_lookups;
            const int value = wave[which]->occupancy[node_idx];
            // Removing own copper can only lower occupancy. Only positive
            // answers on a stamped net need the ordinary corrected disk walk.
            if (!value || !cx.own_stamp_on) {
                if (self_check) {
                    ++cx.self_class_compared;
                    cx.self_class_bad += value != track_occupancy(net, l, x, y, narrow, false, &cx);
                }
                return value;
            }
            ++cx.bounds.own_corrections;
        }
        if constexpr (Paged) {
            const Ctx::OccMemo* m = cx.occ_memo[which].try_get(l, x, y);
            if (m && m->gen == occ_gen && !self_check) return m->val;
        } else {
            const Ctx::OccMemo& m = occ_flat[which][node_idx];
            if (m.gen == occ_gen && !self_check) return m.val;
        }
        return class_occupancy(cx, net, l, x, y, which, narrow);
    };
    const std::atomic<int32_t>* const disk_tab[2] = {
        p.disk_class >= 0 ? disk_classes_[static_cast<std::size_t>(p.disk_class)].val.data() : nullptr,
        p.neck_disk_class >= 0 ? disk_classes_[static_cast<std::size_t>(p.neck_disk_class)].val.data() : nullptr};
    auto disk_kept = [&](int l, int x, int y, int node, bool narrow) -> bool {
        if (wave && wave[narrow]) {
            const int32_t r = wave[narrow]->blocker[node];
            return r == kFree || r == net;
        }
        const std::atomic<int32_t>* const tab = disk_tab[narrow ? 1 : 0];
        if (tab && !self_check) {
            const int32_t r = tab[node].load(std::memory_order_relaxed);
            if (r != kUnknown) {
                ++cx.disk_lookups;
                return r == kFree || r == net;
            }
        }
        return class_disk_ok(cx, net, l, x, y, narrow);
    };
    const std::atomic<int32_t>* const edge_tab[2] = {
        p.exact_class >= 0 ? exact_classes_[static_cast<std::size_t>(p.exact_class)].val.data() : nullptr,
        p.neck_exact_class >= 0 ? exact_classes_[static_cast<std::size_t>(p.neck_exact_class)].val.data() : nullptr};
    const float* const gap_arr = near_gap_.empty() ? nullptr : near_gap_.data();
    const double near_thr = p.near_thr;
    const bool free_skip = free_skip_;
    auto edge_kept = [&](int n, int nb, int d, bool narrow) -> bool {
        const std::atomic<int32_t>* const tab = edge_tab[narrow ? 1 : 0];
        if (tab && !self_check) {
            const int32_t sn = class_slot(n);
            const std::atomic<int32_t>* v = nullptr;
            if (sn >= 0) {
                v = &tab[static_cast<std::size_t>(sn) * 8 + d];
            } else {
                const int32_t sb = class_slot(nb);
                if (sb >= 0) v = &tab[static_cast<std::size_t>(sb) * 8 + ((d + 4) & 7)];
            }
            if (v) {
                const int32_t r = v->load(std::memory_order_relaxed);
                if (r != kUnknown) {
                    ++cx.exact_checks;
                    return r == kFree || r == net;
                }
            }
        }
        return class_edge_ok(cx, net, n, d, narrow);
    };
    std::vector<int> valid_sources;
    if (use_heur || base_use_heur) valid_sources.reserve(sources.size());
    for (int s : sources) {
        int l, x, y;
        decode(s, l, x, y);
        if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
        if (policy_.net_layers_active && !policy_.is_layer_allowed(net, l)) continue;
        // Start cells are subject to the same sharing rules as any other cell.
        const uint8_t sf = [&]() {
            if constexpr (Paged) return cx.nodes.get(l, x, y).flags;
            else return nodes_flat[s].flags;
        }();
        const bool neck_s = p.has_neck && ((sf & kFlagNeck) != 0);
        const int disk_id_s = neck_s ? p.neck_disk : p.track_disk;
        int occ = !disk_single(disk_id_s) ? occ_kept(s, l, x, y, neck_s ? 1 : 0, neck_s)
                                          : cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(s), l, x, y);
        if (hard && occ > 0) continue;
        if (use_heur || base_use_heur) valid_sources.push_back(s);
        NodeRec& sr = [&]() -> NodeRec& {
            if constexpr (Paged) return cx.nodes.mut(l, x, y);
            else return nodes_flat[s];
        }();
        sr.seen = cx.search_gen;
        if constexpr (Contract) {
            const float extra = cell_price(node_cost(cx, s, occ)) - 1.0f;
            sr.g = std::bit_cast<float>(extra > 0.0f ? detail::cost_units(extra) : 0u);
        } else {
            sr.g = node_cost(cx, s, occ) - 1.0f;
        }
        sr.parent = -1;
        sr.dir = kDirNone;
        sr.flags &= static_cast<uint8_t>(~kFlagExpanded);
        sr.since_via = 255;
    }
    cx.met_edge = false;
    if (base_use_heur && valid_sources.empty()) return false;
    // Reuse a cached distance map immediately at zero build cost when the net tree, window and
    // grid state match (and either the map is exhausted for the whole window or the sources match).
    const uint64_t src_hash = use_heur ? source_set_hash(valid_sources) : 0;
    const bool cache_hit_ready =
        !Contract && use_heur && cx.hcache_valid && active_trigger > 0 &&
        cx.hcache_key == make_hcache_key(cx, net, rx0, ry0, rx1, ry1, false) &&
        (cx.heur.exhausted() || cx.hcache_source_hash == src_hash);
    bool mono_b4_ready = false;
    bool mono_fine_ready = false;
    if (!Contract && opt_.parallel_astar && use_heur && active_trigger > 0) {
        const detail::MonotonicHeurKey mkey = make_monotonic_heur_key(cx, net, rx0, ry0, rx1, ry1);
        mono_b4_ready = !cache_hit_ready && cx.heur_mono_valid &&
                        detail::can_reuse_monotonic(mkey, cx.heur_mono_key, cx.heur.exhausted(), src_hash,
                                                    cx.heur_mono_src_hash);
        mono_fine_ready = stage2_pending && cx.fheur_mono_valid &&
                          detail::can_reuse_monotonic(mkey, cx.fheur_mono_key, cx.fheur.exhausted(), src_hash,
                                                      cx.fheur_mono_src_hash, true);
    }
    if (!Contract && use_heur && (active_trigger == 0 || cache_hit_ready || mono_b4_ready)) {
        if (!activate_coarse_heuristic_impl<Paged>(cx, net, valid_sources, rx0, ry0, rx1, ry1, false)) {
            if (opt_.heuristic_fail_test) {
                if (cx.heur.met_window_edge()) cx.met_edge = true;
                return false;
            }
        } else {
            heur_b4_active = true;
        }
        lazy_trigger = false;
    }
    if (mono_fine_ready) {
        if (!activate_coarse_heuristic_impl<Paged>(cx, net, valid_sources, rx0, ry0, rx1, ry1, true)) {
            if (opt_.heuristic_fail_test) {
                if (cx.fheur.met_window_edge()) cx.met_edge = true;
                return false;
            }
        } else {
            heur_fine_active = true;
        }
        stage2_pending = false;
    }
    uint32_t contract_base = detail::kNoCost;  // the least cost of a path on an empty board
    if constexpr (Contract) {
        for (int s : sources) {
            int l, x, y;
            decode(s, l, x, y);
            const uint32_t seen_s = [&]() {
                if constexpr (Paged) return cx.nodes.get(l, x, y).seen;
                else return nodes_flat[s].seen;
            }();
            if (seen_s != cx.search_gen) continue;
            const uint32_t g = units_of(rec_of(s));
            contract_base = std::min(contract_base, detail::add_cost(g, box_units(l, x, y)));
        }
    }
    // The limit on expansions as a limit on cost. The charge of the search goes to cx.expansions
    // when it ends: from the length of its path, or the constant charge of a failure.
    const long long window_cells = static_cast<long long>(rx1 - rx0 + 1) * (ry1 - ry0 + 1) * nl_;
    max_cost = (Contract && cx.exp_limit > 0 && contract_base != detail::kNoCost)
                   ? detail::cost_limit(cx.exp_limit, contract_base, window_cells)
                   : detail::kNoCost;
    const long long fail_charge = cx.exp_limit > 0 ? std::min(cx.exp_limit, kContractFailCharge) : kContractFailCharge;
    if constexpr (Contract) {
        cx.expansions += fail_charge;
        // A failure counts as a stop at the limit when the limit is less than four times the half
        // perimeter of the window. What the search expanded does not decide it.
        const long long around = 4LL * ((rx1 - rx0 + 1) + (ry1 - ry0 + 1)) * detail::kUnitsPerCell;
        cx.limit_hit = cx.exp_limit > 0 && static_cast<long long>(max_cost) < around;
    }
    detail::FineBackwardHeuristic::UnitsConfig units_cfg{all_aniso[0], all_aniso[1], all_aniso[2], max_cost};
    if constexpr (Contract) {
        if (use_heur) {
            const detail::MonotonicHeurKey mkey = make_monotonic_heur_key(cx, net, rx0, ry0, rx1, ry1);
            const bool fine_ok_max = !cx.fheur.stopped_on_max_f() || max_cost < cx.fheur.stop_f_units();
            const bool fine_exact =
                stage2_pending && fine_ok_max && cx.hcache_valid &&
                cx.hcache_key == make_hcache_key(cx, net, rx0, ry0, rx1, ry1, true) &&
                cx.hcache_source_hash == src_hash;
            const bool fine_mono =
                stage2_pending && !fine_exact && fine_ok_max && cx.fheur_mono_valid &&
                detail::can_reuse_monotonic_contract(mkey, cx.fheur_mono_key, cx.fheur.exhausted(), src_hash,
                                                     cx.fheur_mono_src_hash, true);
            if (fine_exact || fine_mono) {
                if (!activate_coarse_heuristic_impl<Paged>(cx, net, valid_sources, rx0, ry0, rx1, ry1, true, nullptr,
                                                           &units_cfg, coarse_max_exp)) {
                    if (opt_.heuristic_fail_test) {
                        if (cx.exp_limit > 0 || cx.fheur.met_window_edge()) cx.met_edge = true;
                        return false;
                    }
                } else {
                    heur_fine_active = true;
                    lazy_trigger = false;
                }
                stage2_pending = false;
            }
            if (!heur_fine_active && use_coarse && (active_trigger == 0 || lazy_trigger)) {
                const bool coarse_ok_max = !cx.cheur.stopped_on_max_f() || max_cost < cx.cheur.stop_f_units();
                const bool coarse_exact =
                    coarse_ok_max && cx.hcache_valid &&
                    cx.hcache_key == make_hcache_key(cx, net, rx0, ry0, rx1, ry1, false) &&
                    (cx.cheur.exhausted() || cx.hcache_source_hash == src_hash);
                const bool coarse_mono =
                    !coarse_exact && coarse_ok_max && cx.heur_mono_valid &&
                    detail::can_reuse_monotonic_contract(mkey, cx.heur_mono_key, cx.cheur.exhausted(), src_hash,
                                                         cx.heur_mono_src_hash);
                if (active_trigger == 0 || coarse_exact || coarse_mono) {
                    if (!activate_coarse_heuristic_impl<Paged>(cx, net, valid_sources, rx0, ry0, rx1, ry1, false,
                                                               nullptr, &units_cfg, coarse_max_exp)) {
                        if (opt_.heuristic_fail_test) {
                            if (cx.exp_limit > 0 || cx.cheur.met_window_edge()) cx.met_edge = true;
                            return false;
                        }
                    } else {
                        heur_b4_active = true;
                    }
                    lazy_trigger = false;
                }
            }
        }
    }
    for (int s : sources) {
        int l, x, y;
        decode(s, l, x, y);
        const uint32_t seen_s = [&]() {
            if constexpr (Paged) return cx.nodes.get(l, x, y).seen;
            else return nodes_flat[s].seen;
        }();
        if (seen_s != cx.search_gen) continue;
        if (partial_vias_active_) {
            if constexpr (Paged) cx.via_meta.mut(l, x, y) = {0, 0};
            else cx.via_meta.flat_data()[s] = {0, 0};
        }
        if constexpr (Contract) {
            const uint32_t g = units_of(rec_of(s));
            const uint32_t hu = bound(s, l, x, y);
            if (hu == detail::kNoCost) continue;
            const uint32_t fu = detail::add_cost(g, hu);
            if (fu > max_cost || fu == detail::kNoCost) continue;
            push_units(fu, g, s);
        } else {
            const float hv = h(s, l, x, y);
            if (!std::isfinite(hv)) continue;
            push(hv, s);
        }
    }
    const int layer_stride = nx_ * ny_;
    if (partial_vias_active_) {
        cx.last_path_vias.clear();
    }
    long long& nodes_done = Contract ? cx.search_nodes : cx.expansions;
    const long long e_start = nodes_done;
    long long fwd_nodes = 0;
    NodeRec* const* const node_dir = Paged ? cx.nodes.dir_data() : nullptr;
    const std::size_t node_tx = Paged ? static_cast<std::size_t>(cx.nodes.tx()) : 0;
    const std::size_t node_tpl = Paged ? cx.nodes.tiles_per_layer() : 0;
    const SiteRec* const* const site_dir = Paged ? cx.sites.dir_data() : nullptr;
    const bool has_own_sites = !cx.marked_own_sites.empty();
    const uint32_t* const* const forbid_dir = (Paged && cx.forbid_on) ? cx.forbid.dir_data() : nullptr;
    while (!open.empty() || (Contract && !ties.empty())) {
        auto trigger_rekey = [&](bool fine_stage) -> bool {
            if (!activate_coarse_heuristic_impl<Paged>(cx, net, valid_sources, rx0, ry0, rx1, ry1, fine_stage, nullptr,
                                                       Contract ? &units_cfg : nullptr, coarse_max_exp)) {
                if (opt_.heuristic_fail_test) {
                    const bool h_edge =
                        fine_stage ? cx.fheur.met_window_edge() : (Contract ? cx.cheur.met_window_edge() : cx.heur.met_window_edge());
                    if ((Contract && cx.exp_limit > 0) || h_edge) cx.met_edge = true;
                    return false;
                }
                return true;
            }
            cx.rekey_buf.clear();
            while (!open.empty() || (Contract && !ties.empty())) {
                const uint64_t entry = Contract && !ties.empty() ? ties.pop() : open.pop();
                const int en = static_cast<int>(static_cast<uint32_t>(entry) ^ (Contract ? flip : 0u));
                const uint8_t ef = [&]() {
                    if constexpr (Paged) return cx.nodes.get_idx(static_cast<std::size_t>(en)).flags;
                    else return nodes_flat[en].flags;
                }();
                if (ef & kFlagExpanded) continue;
                cx.rekey_buf.push_back(en);
            }
            if (fine_stage) heur_fine_active = true;
            else heur_b4_active = true;
            std::sort(cx.rekey_buf.begin(), cx.rekey_buf.end());
            cx.rekey_buf.erase(std::unique(cx.rekey_buf.begin(), cx.rekey_buf.end()), cx.rekey_buf.end());
            open.clear();
            for (int en : cx.rekey_buf) {
                int el, ex, ey;
                decode(en, el, ex, ey);
                if constexpr (Contract) {
                    const uint32_t hu = bound(en, el, ex, ey);
                    if (hu == detail::kNoCost) continue;
                    const uint32_t eg_u = units_of(rec_of(en));
                    const uint32_t fu = detail::add_cost(eg_u, hu);
                    if (fu <= max_cost && fu != detail::kNoCost) push_units(fu, eg_u, en);
                    continue;
                }
                const float hv = h(en, el, ex, ey);
                if (!std::isfinite(hv)) continue;
                const float eg = [&]() {
                    if constexpr (Paged) return cx.nodes.get(el, ex, ey).g;
                    else return nodes_flat[en].g;
                }();
                push(eg + hv, en);
            }
            if (open.empty()) {
                const bool h_edge =
                    fine_stage ? cx.fheur.met_window_edge() : (Contract ? cx.cheur.met_window_edge() : cx.heur.met_window_edge());
                if ((Contract && cx.exp_limit > 0) || h_edge) cx.met_edge = true;
                return false;
            }
            return true;
        };
        if (lazy_trigger && (Contract ? fwd_nodes : (nodes_done - e_start)) >= active_trigger) {
            lazy_trigger = false;
            if (!trigger_rekey(false)) return false;
        }
        if (!Contract && distance.empty() && opt_.parallel_astar && !opt_.search_mem_mb &&
            !(hard_check && fwd_nodes < opt_.reachability_threshold) && !partial_vias_active_ &&
            !policy_.active && !spec_master_ && !fringe &&
            !cx.concurrent && !cx.ov && !cx.spec_record && !prof_corr && !count_dom && !self_check &&
            cx.exp_limit == 0 && single && !p.has_neck && !via_weighted && hist_nonneg &&
            opt_.astar_weight <= 1.0 + 1e-9 &&
            (nodes_done - e_start) >=
                (test_parallel_threshold_ >= 0 ? test_parallel_threshold_ : detail::ShardedSearchState::kDefaultThreshold)) {
            return search_window_parallel_impl<Paged>(cx, net, valid_sources, rx0, ry0, rx1, ry1, tx0, ty0, tx1, ty1,
                                                      hw, heur_b4_active, heur_fine_active, lazy_trigger,
                                                      active_trigger, stage2_pending, s2_trig, e_start,
                                                      via_cache_valid, path);
        }
        if constexpr (Contract) {
            // Take every open cell with the smallest bound, then the least cost of these.
            if (ties.empty()) {
                tie_f = static_cast<uint32_t>(open.top() >> 32);
                while (!open.empty() && static_cast<uint32_t>(open.top() >> 32) == tie_f) {
                    const uint32_t low = static_cast<uint32_t>(open.pop());
                    ties.push((static_cast<uint64_t>(units_of(rec_of(static_cast<int>(low ^ flip)))) << 32) | low);
                }
            }
        }
        const uint64_t top = Contract ? ties.pop() : open.pop();
        const int n = static_cast<int>(static_cast<uint32_t>(top) ^ (Contract ? flip : 0u));
        const float f_pop = detail::heap_f(top);
        if (stage2_pending && !lazy_trigger && (Contract ? fwd_nodes : (nodes_done - e_start)) >= s2_trig) {
            // Put `top` back before rekeying so it is not lost.
            if constexpr (Contract) ties.push(top);
            else open.push(top);
            stage2_pending = false;
            if (!trigger_rekey(true)) return false;
            continue;
        }
        int l, x, y;
        decode(n, l, x, y);
        int lx = 0, ly = 0;
        std::size_t tid2d = 0, off = 0;
        NodeRec* cur_nr = nullptr;
        if constexpr (Paged) {
            lx = x & detail::kTileMask;
            ly = y & detail::kTileMask;
            tid2d = static_cast<std::size_t>(y >> detail::kTileShift) * node_tx +
                    static_cast<std::size_t>(x >> detail::kTileShift);
            const std::size_t lbase_tile = static_cast<std::size_t>(l) * node_tpl;
            off = (static_cast<std::size_t>(ly) << detail::kTileShift) | static_cast<std::size_t>(lx);
            NodeRec* const tptr = node_dir[lbase_tile + tid2d];
            assert(tptr != nullptr);
            cur_nr = tptr + off;
        } else {
            cur_nr = nodes_flat + n;
        }
        NodeRec& nrec = *cur_nr;
        float gn = nrec.g;
        const uint32_t gn_u = std::bit_cast<uint32_t>(gn);
        if constexpr (Contract) {
            if (nrec.flags & kFlagExpanded) continue;
            if (tie_f > max_cost || tie_f == detail::kNoCost) break;
        } else {
            const float hn = h(n, l, x, y);
            if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;
        }
        if (!Contract && cx.exp_limit > 0 && (nodes_done - e_start) >= cx.exp_limit) {
            cx.limit_hit = true;
            return false;
        }
        ++nodes_done;
        ++fwd_nodes;
        if (hard_check && fwd_nodes == opt_.reachability_threshold) {
            ++cx.reachability_checks;
            auto decode_node = [&](int u, int& z, int& i, int& j) { decode(u, z, i, j); };
            auto allow = [&](int u, int z, int i, int j) {
                if (cx.forbid_on && cx.forbid.get(z, i, j) == cx.forbid_gen) return false;
                if (cx.corr_on && cx.corr[(j / cf_) * cnx_ + i / cf_] != cx.corr_gen) return false;
                // Partial vias and local width rules can admit extra cells.
                if (partial_vias_active_ || policy_.active) return true;
                const auto flags = cx.nodes.get(z, i, j).flags;
                const bool neck = p.has_neck && (flags & kFlagNeck);
                if (!(neck ? disk_single(p.neck_disk) : single))
                    return track_occupancy(net, z, i, j, neck, false, &cx) == 0;
                if (cell_occ_ctx_t<Paged>(cx, u, z, i, j) > 0) return false;
                return (flags & (kFlagTerm | kFlagGoal)) || cell_track_ok(static_cell_[u], static_cast<uint32_t>(net));
            };
            auto via = [&](int i, int j) {
                return !cx.forbid_vias && (partial_vias_active_ ||
                       (p.via >= 0 && via_check_impl<Paged>(cx, net, i, j) == 0));
            };
            if (disconnected(sources, cx.marked_goals, rx0, ry0, rx1, ry1, nl_, nx_, layer_stride,
                             decode_node, allow, via)) {
                ++cx.reachability_aborts;
                cx.met_edge = true;  // A wider window can still connect.
                return false;
            }
        }
#ifdef KR_NATIVE_GPU
        if (gpu_pending && (gpu_poll++ & 63u) == 0) {
            gpu_prices = gpu_prices_.poll();
            gpu_pending = gpu_prices == nullptr;
        }
#endif
        if (prof_corr) cx.corr_expanded_raw.push_back({y, x, x});
        if (cx.live_heat) {
            cx.live_heat->add_cell(x, y, nx_, ny_, 1, 0);
            cx.live_last = n;
        }
        // A replica (plan item 13) or parallel repair worker (plan item 64): its unit is no
        // longer wanted, so the search stops. What it leaves behind is thrown away with the unit.
        if ((nodes_done & 1023) == 0) {
            if (cx.spec_record && spec_cancel_ && spec_cancel_->load(std::memory_order_relaxed)) return false;
            if (cx.ov && cx.ov->cancelled()) {
                cx.ov->aborted = true;
                return false;
            }
            if (has_deadline_ && deadline_expired()) {
                cx.limit_hit = true;
                return false;
            }
        }
        if (x == rx0 || x == rx1 || y == ry0 || y == ry1) cx.met_edge = true;
        if (nrec.flags & kFlagGoal) {
            int goal = n;
            if constexpr (Contract) {
                // Of the goals with the least cost, the smallest cell index.
                while (!ties.empty() && static_cast<uint32_t>(ties.top() >> 32) == gn_u) {
                    const int m = static_cast<int>(static_cast<uint32_t>(ties.pop()) ^ flip);
                    if (m < goal && (rec_of(m).flags & kFlagGoal)) goal = m;
                }
                cx.limit_hit = false;
            }
            path.clear();
            if constexpr (Paged) {
                for (int c = goal; c >= 0; c = cx.nodes.get_idx(static_cast<std::size_t>(c)).parent) path.push_back(c);
            } else {
                for (int c = goal; c >= 0; c = nodes_flat[c].parent) path.push_back(c);
            }
            std::reverse(path.begin(), path.end());
            // Every suffix is a witness. Compare the static label with even
            // the unpenalised cost of the actual moves, in reverse sum order.
            if (!distance.empty()) {
                double suffix = 0;
                for (std::size_t i = path.size(); i-- > 0;) {
                    const int u = path[i];
                    if (distance[u] > suffix) throw std::logic_error("static distance exceeds routed cost");
                    if (!i) break;
                    const auto dir = rec_of(u).dir;
                    if (dir != kDirVia) suffix += dir_step_[node_l(u)][dir];
                    else if (!partial_vias_active_) suffix += vc_f;
                    else {
                        const int tr = cx.via_meta.get_idx(u).trans_p1 - 1;
                        suffix += vc_f * p.partial_transitions[tr].cost_mult;
                    }
                }
            }
            if constexpr (Contract)
                cx.expansions += detail::path_charge(static_cast<long long>(path.size()), window_cells) - fail_charge;
            if (partial_vias_active_) {
                std::vector<int> exp_path;
                std::vector<int> exp_vias;
                exp_path.reserve(path.size() + 4);
                exp_vias.reserve(path.size() + 4);
                for (std::size_t k = 0; k + 1 < path.size(); ++k) {
                    const int n0 = path[k], n1 = path[k + 1];
                    const int l0 = node_l(n0), l1 = node_l(n1);
                    if (l0 == l1) {
                        exp_path.push_back(n0);
                        exp_vias.push_back(-1);
                        continue;
                    }
                    const Ctx::PartialViaMeta vm = [&]() {
                        if constexpr (Paged) return cx.via_meta.get_idx(static_cast<std::size_t>(n1));
                        else return cx.via_meta.flat_data()[n1];
                    }();
                    const int tr_idx = static_cast<int>(vm.trans_p1) - 1;
                    if (tr_idx >= 0 && static_cast<std::size_t>(tr_idx) < p.partial_transitions.size()) {
                        const PartialTransition& tr = p.partial_transitions[static_cast<std::size_t>(tr_idx)];
                        const int vx = node_x(n0), vy = node_y(n0);
                        if (tr.hops.size() == 1) {
                            exp_path.push_back(n0);
                            exp_vias.push_back(p.partial_vias[static_cast<std::size_t>(tr.hops[0])].padstack);
                        } else if (l0 < l1) {
                            for (std::size_t hi = 0; hi < tr.hops.size(); ++hi) {
                                const PartialViaInfo& hpv = p.partial_vias[static_cast<std::size_t>(tr.hops[hi])];
                                const int hop_l = (hi == 0) ? l0 : hpv.raw_span.from;
                                exp_path.push_back(static_cast<int>(idx(hop_l, vx, vy)));
                                exp_vias.push_back(hpv.padstack);
                            }
                        } else {
                            for (std::size_t rev = tr.hops.size(); rev-- > 0;) {
                                const PartialViaInfo& hpv = p.partial_vias[static_cast<std::size_t>(tr.hops[rev])];
                                const int hop_l = (rev + 1 == tr.hops.size()) ? l0 : hpv.raw_span.to;
                                exp_path.push_back(static_cast<int>(idx(hop_l, vx, vy)));
                                exp_vias.push_back(hpv.padstack);
                            }
                        }
                    } else {
                        exp_path.push_back(n0);
                        exp_vias.push_back(-1);
                    }
                }
                if (!path.empty()) {
                    exp_path.push_back(path.back());
                    exp_vias.push_back(-1);
                }
                path = std::move(exp_path);
                cx.last_path_vias = std::move(exp_vias);
            }
            return true;
        }
        nrec.flags |= kFlagExpanded;
        const bool do_pathmax = !via_weighted && (heur_b4_active || heur_fine_active);
        const uint8_t pd = nrec.dir;
        const uint8_t n_since_via = nrec.since_via;
        const uint8_t next_since_via = n_since_via < 255 ? static_cast<uint8_t>(n_since_via + 1) : 255;
        const bool term_n = (nrec.flags & kFlagTerm) != 0;
        const bool tracks_here =
            (l >= 32 || !(cx.no_track_layers & (1u << l))) && (!policy_.net_layers_active || policy_.is_layer_allowed(net, l));
        const uint32_t sc_n = static_cell_[n];
        const uint32_t u_net = static_cast<uint32_t>(net);
        const float* bend_row = bend_tab[pd < 8 ? pd : 8];
        const uint32_t* bend_units = bend_u[pd < 8 ? pd : 8];
        const auto& dir_row = dir_step_[static_cast<std::size_t>(l)];
        const bool tile_interior = Paged && lx > 0 && lx < detail::kTileMask && ly > 0 && ly < detail::kTileMask;
        const int32_t cur_prev_via_p1 = [&]() -> int32_t {
            if (!partial_vias_active_) return 0;
            if (pd == kDirVia) return static_cast<int32_t>(n + 1);
            if constexpr (Paged) return cx.via_meta.get(l, x, y).prev_via_p1;
            else return cx.via_meta.flat_data()[n].prev_via_p1;
        }();
        auto hits_own_backdrill = [&](int xx, int yy) -> bool {
            if (!partial_vias_active_ || cx.own_backdrills.empty()) return false;
            const Vec2 sb{static_cast<double>(xx - x) * g_, static_cast<double>(yy - y) * g_};
            for (const auto& ob : cx.own_backdrills) {
                if (l < ob.lo || l > ob.hi) continue;
                const Vec2 pt{static_cast<double>(ob.x - x) * g_, static_cast<double>(ob.y - y) * g_};
                if (dist_point_segment(pt, Vec2{0.0, 0.0}, sb) <= ob.r) return true;
            }
            return false;
        };
        if (tracks_here) {
            if (single && !p.has_neck && !count_dom && !policy_.active && !fringe) {
                // Fast specialized track loop for default-class nets (the dominant case).
                // When !Paged, indexes flat_data() directly with zero tile overhead;
                // when Paged, 87.9% of cells (tile_interior) share `tptr` with all 8 planar neighbors.
                const uint32_t* const sc_arr = static_cell_.data();
                const uint16_t* const cnt_arr = cnt.data();
                const uint16_t* const cnt_m_arr = count_m_.data();
                const float* const hist_arr = hist_.data();
                const uint32_t sgen = cx.search_gen;
                const bool diag_exact = (!hard && !soft_margin_on_ && pres > 0.0f) || is_exact_hard(cx);
                const bool corr_on = cx.corr_on;
                const uint32_t corr_gen = cx.corr_gen;
                const uint32_t* const corr_arr = corr_on ? cx.corr.data() : nullptr;
                const bool forbid_on = cx.forbid_on;
                const uint32_t forbid_gen = cx.forbid_gen;
                const uint8_t own_bit = cx.own_stamp_on ? (um ? kFlagOwnMargin : kFlagOwnExact) : 0u;
                const uint8_t own_m_bit = cx.own_stamp_on ? kFlagOwnMargin : 0u;
                const bool has_ov = cx.ov != nullptr;
                for (int d = 0; d < 8; ++d) {
                    const int xx = x + kDx[d], yy = y + kDy[d];
                    if (xx < rx0 || xx > rx1 || yy < ry0 || yy > ry1) continue;
                    if (corr_on &&
                        corr_arr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(yy))) * cnx_ +
                                 div_cf_.div(static_cast<uint32_t>(xx))] != corr_gen)
                        continue;
                    const int nb = n + step_n[d];
                    if constexpr (Paged) {
                        if (forbid_on && cx.forbid.get(l, xx, yy) == forbid_gen) continue;
                    } else {
                        if (forbid_flat && forbid_flat[nb] == forbid_gen) continue;
                    }
                    NodeRec* nr_ptr = nullptr;
                    if constexpr (Paged) {
                        nr_ptr = cur_nr + detail::kTileStep[d];
                        if (!tile_interior) [[unlikely]] {
                            if ((((static_cast<unsigned>(xx) ^ static_cast<unsigned>(x)) |
                                  (static_cast<unsigned>(yy) ^ static_cast<unsigned>(y))) &
                                 ~static_cast<unsigned>(detail::kTileMask)) != 0u) [[unlikely]] {
                                nr_ptr = cx.nodes.try_get_mut(l, xx, yy);
                            }
                        }
                    } else {
                        nr_ptr = nodes_flat + nb;
                    }
                    const float step = dir_row[static_cast<std::size_t>(d)];
                    const float bend = bend_row[d];
                    const bool seen = Paged ? (nr_ptr != nullptr && nr_ptr->seen == sgen) : (nr_ptr->seen == sgen);
                    if constexpr (Contract) {
                        // An equal cost is not skipped: the tie rule decides.
                        const uint32_t least = detail::add_cost(detail::cost_units(step), bend_units[d]);
                        if (seen && detail::add_cost(gn_u, least) > units_of(*nr_ptr)) continue;
                    } else if (seen) {
                        if (hist_nonneg && gn + (step + bend) >= nr_ptr->g) continue;
                        if (gn + (step * (1.0f + hist_arr[nb]) + bend) >= nr_ptr->g) continue;
                    }
                    const uint8_t nrf = Paged ? (nr_ptr ? nr_ptr->flags : 0u) : nr_ptr->flags;
                    const bool term_nb = (nrf & kFlagTerm) != 0;
                    const uint32_t sc_nb = sc_arr[nb];
                    if (!term_nb && !cell_track_ok(sc_nb, u_net)) continue;
                    if (hits_own_backdrill(xx, yy)) continue;
                    if (term_n || term_nb) {
                        if (!exact_ok(cx, net, l, center(x, y), center(xx, yy), p.w)) continue;
                    } else if ((sc_n | sc_nb) & kStaticNear) {
                        const int32_t bl = edge_blocker(cx, n, d);
                        if (bl != kFree && bl != net) continue;
                    }
                    int occ = static_cast<int>(cnt_arr[nb]) - ((nrf & own_bit) ? 1 : 0);
                    if (has_ov && (nrf & kFlagOvDirty))
                        occ += um ? ov_delta_margin(cx, static_cast<std::size_t>(nb), *nr_ptr)
                                  : ov_delta_exact(cx, static_cast<std::size_t>(nb), *nr_ptr);
                    if (hard && occ > 0) continue;
                    [[maybe_unused]] bool diag_hit = false;
                    if (diag_exact && (d & 1) && occ == 0) {
                        const bool margin_hit = has_ov
                            ? (cell_occ_margin_ctx_t<Paged>(cx, static_cast<std::size_t>(nb), l, xx, yy) > 0)
                            : (static_cast<int>(cnt_m_arr[nb]) > ((nrf & own_m_bit) ? 1 : 0));
                        if (margin_hit) {
                            const int d1 = (d + 7) & 7, d2 = (d + 1) & 7;
                            const int s1 = n + step_n[d1], s2 = n + step_n[d2];
                            bool side_hit;
                            if (has_ov) {
                                side_hit =
                                    cell_occ_exact_ctx_t<Paged>(cx, static_cast<std::size_t>(s1), l, x + kDx[d1], y + kDy[d1]) > 0 ||
                                    cell_occ_exact_ctx_t<Paged>(cx, static_cast<std::size_t>(s2), l, x + kDx[d2], y + kDy[d2]) > 0;
                            } else if constexpr (!Paged) {
                                side_hit =
                                    static_cast<int>(cnt_arr[s1]) > ((nodes_flat[s1].flags & own_bit) ? 1 : 0) ||
                                    static_cast<int>(cnt_arr[s2]) > ((nodes_flat[s2].flags & own_bit) ? 1 : 0);
                            } else {
                                const uint8_t f1 = own_bit
                                    ? (tile_interior ? cur_nr[detail::kTileStep[d1]].flags
                                                     : cx.nodes.get(l, x + kDx[d1], y + kDy[d1]).flags)
                                    : 0u;
                                const uint8_t f2 = own_bit
                                    ? (tile_interior ? cur_nr[detail::kTileStep[d2]].flags
                                                     : cx.nodes.get(l, x + kDx[d2], y + kDy[d2]).flags)
                                    : 0u;
                                side_hit = static_cast<int>(cnt_arr[s1]) > ((f1 & own_bit) ? 1 : 0) ||
                                           static_cast<int>(cnt_arr[s2]) > ((f2 & own_bit) ? 1 : 0);
                            }
                            if (side_hit && segment_exact_conflict(net, l, x, y, xx, yy, p.w, has_ov ? &cx : nullptr)) {
                                if (hard) continue;
                                occ = 1;
                                diag_hit = true;
                            }
                        }
                    }
                    float nc;
#ifdef KR_NATIVE_GPU
                    if (gpu_prices && !diag_hit) {
                        const auto index = (l * (ry1 - ry0 + 1) + (yy - ry0)) * (rx1 - rx0 + 1) + (xx - rx0);
                        nc = gpu_prices[index];
                        ++gpu_prices_.consumed;
                        if (gpu_prices_.verify || self_check) {
                            const float h_term = 1.0f + hist_arr[nb];
                            const float ref = occ == 0 ? h_term : h_term * (1.0f + pres * static_cast<float>(occ));
                            if (std::bit_cast<uint32_t>(nc) != std::bit_cast<uint32_t>(ref))
                                throw std::runtime_error("native GPU cell price differs from CPU: history_bits=" +
                                    std::to_string(std::bit_cast<uint32_t>(hist_arr[nb])) +
                                    " occupancy=" + std::to_string(occ) +
                                    " pressure_bits=" + std::to_string(std::bit_cast<uint32_t>(pres)) +
                                    " expected_bits=" + std::to_string(std::bit_cast<uint32_t>(ref)) +
                                    " actual_bits=" + std::to_string(std::bit_cast<uint32_t>(nc)));
                        }
                    } else
#endif
                    {
                        const float h_term = 1.0f + hist_arr[nb];
                        nc = occ == 0 ? h_term : h_term * (1.0f + pres * static_cast<float>(occ));
                    }
                    if constexpr (Contract) {
                        const uint32_t w = detail::add_cost(detail::cost_units(step * cell_price(nc)), bend_units[d]);
                        if (offer(nb, l, xx, yy, nr_ptr, detail::add_cost(gn_u, w), n, pd, static_cast<uint8_t>(d), next_since_via) &&
                            partial_vias_active_)
                            cx.via_meta.mut(l, xx, yy) = {cur_prev_via_p1, 0};
                        continue;
                    }
                    const float ng = gn + (step * nc + bend);
                    if (!seen) {
                        const float hv = h(nb, l, xx, yy);
                        if (!std::isfinite(hv)) continue;
                        NodeRec& nr = [&]() -> NodeRec& {
                            if constexpr (Paged) return nr_ptr ? *nr_ptr : cx.nodes.mut(l, xx, yy);
                            else return *nr_ptr;
                        }();
                        nr.seen = sgen;
                        nr.g = ng;
                        nr.parent = n;
                        nr.dir = static_cast<uint8_t>(d);
                        nr.flags = static_cast<uint8_t>(nrf & ~kFlagExpanded);
                        nr.since_via = next_since_via;
                        if (partial_vias_active_) {
                            if constexpr (Paged) cx.via_meta.mut(l, xx, yy) = {cur_prev_via_p1, 0};
                            else cx.via_meta.flat_data()[nb] = {cur_prev_via_p1, 0};
                        }
                        const float fn = ng + hv;
                        push(do_pathmax && f_pop > fn ? f_pop : fn, nb);
                    } else if (ng < nr_ptr->g) {
                        const float hv = h(nb, l, xx, yy);
                        if (!std::isfinite(hv)) continue;
                        NodeRec& nr = *nr_ptr;
                        nr.g = ng;
                        nr.parent = n;
                        nr.dir = static_cast<uint8_t>(d);
                        if (nrf & kFlagExpanded) {
                            if (next_since_via < nr.since_via) via_cache_valid = false;
                            nr.flags = static_cast<uint8_t>(nrf & ~kFlagExpanded);
                        } else {
                            nr.since_via = next_since_via;
                        }
                        if (partial_vias_active_) {
                            if constexpr (Paged) cx.via_meta.mut(l, xx, yy) = {cur_prev_via_p1, 0};
                            else cx.via_meta.flat_data()[nb] = {cur_prev_via_p1, 0};
                        }
                        const float fn = ng + hv;
                        push(do_pathmax && f_pop > fn ? f_pop : fn, nb);
                    }
                }
            } else {
                const bool neck_n = p.has_neck && ((nrec.flags & kFlagNeck) != 0);
                const double gap_n = gap_arr ? static_cast<double>(gap_arr[n]) : 0.0;
                for (int d = 0; d < 8; ++d) {
                    int xx = x + kDx[d], yy = y + kDy[d];
                    if (xx < rx0 || xx > rx1 || yy < ry0 || yy > ry1) continue;
                    if (cx.corr_on &&
                        cx.corr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(yy))) * cnx_ +
                                div_cf_.div(static_cast<uint32_t>(xx))] != cx.corr_gen)
                        continue;
                    int nb = n + step_n[d];
                    if constexpr (Paged) {
                        if (cx.forbid_on && cx.forbid.get(l, xx, yy) == cx.forbid_gen) continue;
                    } else {
                        if (forbid_flat && forbid_flat[nb] == cx.forbid_gen) continue;
                    }
                    NodeRec* nr_ptr = nullptr;
                    if constexpr (Paged) {
                        nr_ptr = cur_nr + detail::kTileStep[d];
                        if (!tile_interior) [[unlikely]] {
                            if ((((static_cast<unsigned>(xx) ^ static_cast<unsigned>(x)) |
                                  (static_cast<unsigned>(yy) ^ static_cast<unsigned>(y))) &
                                 ~static_cast<unsigned>(detail::kTileMask)) != 0u) [[unlikely]] {
                                nr_ptr = cx.nodes.try_get_mut(l, xx, yy);
                            }
                        }
                    } else {
                        nr_ptr = nodes_flat + nb;
                    }
                    // Plan item 33 (count 1 built): test the lower-bound cost before any legality check.
                    // node_cost(nb, 0) is the least the cell can cost, so gn + step * node_cost(nb, 0) + bend
                    // is a lower bound of `ng` in the same float operations (rounding is monotone).
                    // When --count-cost-first is on, run the legality checks to audit skippable_relaxed == 0.
                    bool dom = false;
                    const bool seen = Paged ? (nr_ptr != nullptr && nr_ptr->seen == cx.search_gen)
                                            : (nr_ptr->seen == cx.search_gen);
                    if constexpr (Contract) {
                        const uint32_t least =
                            detail::add_cost(detail::cost_units(dir_row[static_cast<std::size_t>(d)]), bend_units[d]);
                        if (seen && detail::add_cost(gn_u, least) > units_of(*nr_ptr)) continue;
                    } else if (seen) {
                        const float step = dir_row[static_cast<std::size_t>(d)];
                        const float bend = bend_row[d];
                        if (!count_dom && hist_nonneg && gn + (step + bend) >= nr_ptr->g) continue;
                        dom = gn + (step * node_cost(nb, 0) + bend) >= nr_ptr->g;
                        if (dom && !count_dom) continue;
                    }
                    const uint8_t nrf = Paged ? (nr_ptr ? nr_ptr->flags : 0u) : nr_ptr->flags;
                    const bool term_nb = (nrf & kFlagTerm) != 0;
                    // Inside a neck-down zone the net uses the narrow width (and its own clearance).
                    const bool narrow_nb = p.has_neck && ((nrf & kFlagNeck) != 0);
                    const bool narrow_seg = narrow_nb || neck_n;
                    const DiskSpans& disk = disk_of(narrow_nb ? p.neck_disk : p.track_disk);
                    const bool one = narrow_nb ? disk.single : single;
                    const uint32_t sc_nb = static_cell_[nb];
                    const uint32_t sc_or = sc_n | sc_nb;
                    // Narrow segments next to obstacles are checked exactly (net width + clearance):
                    // the conservative disk is too coarse at fine pitch, where neck-down is needed.
                    // Tracks with a padded disk (wider class, or narrow with a higher clearance) are
                    // checked exactly near obstacles: the padded disk is too coarse to pass between
                    // pins it really fits between (e.g. a 0.5 mm power track through a 0.1" PGA).
                    const bool in_zone =
                        !one && (!has_wide_ ? (narrow_seg && ((sc_or & kStaticNear) != 0)) : ((sc_or & kStaticNearWide) != 0));
                    // Plan item 10: within the board-wide zone, a net needs the exact check only
                    // within its own class's reach of an obstacle (near_gap_); beyond it the
                    // disk test below gives the same answer.
                    bool exact_narrow = in_zone;
                    if (in_zone && gap_arr && !(gap_n < near_thr || static_cast<double>(gap_arr[nb]) < near_thr)) {
                        exact_narrow = false;
                        // (Not counted for a neighbour --count-cost-first tests only to count it.)
                        if (!term_n && !term_nb && !dom) {
                            ++cx.zone_skips;
                            if (self_check) {
                                ++cx.self_class_compared;
                                const long long before = cx.exact_checks;
                                const bool fresh = exact_ok(cx, net, l, center(x, y), center(xx, yy), narrow_seg ? w_def_ : p.w);
                                cx.exact_checks = before;
                                cx.self_class_bad += fresh != static_and_wire_ok(net, l, xx, yy, disk) ? 1 : 0;
                            }
                        }
                    }
                    const bool pol_exact = opt_.regional_stacks || policy_.dru_active || policy_.net_has_hard_keep_away(net);
                    const double seg_w = pol_exact ? net_layer_width(net, l, narrow_seg) : (narrow_seg ? w_def_ : p.w);
                    if (pol_exact) {
                        if (!exact_ok(cx, net, l, center(x, y), center(xx, yy), seg_w)) continue;
                    } else {
                        if (!term_nb && !exact_narrow) {
                            if (one) {
                                if (count_dom) { ++lc.cell; lc.cell_skippable += dom ? 1 : 0; }
                                if (!cell_track_ok(sc_nb, u_net)) continue;
                            } else {
                                if (count_dom) { ++lc.disk; lc.disk_skippable += dom ? 1 : 0; }
                                if (!disk_kept(l, xx, yy, nb, narrow_nb)) continue;
                            }
                        }
                        // Plan item 10: with the padded disks entirely free at both ends, no obstacle
                        // is close enough to the edge for the exact check to fail (free_skip_).
                        bool disks_free = false;
                        // A neighbour that --count-cost-first tests only to count it takes the exact
                        // check as before, so that the audit's counts and this run's own do not move.
                        if (free_skip && exact_narrow && !term_n && !term_nb && !dom) {
                            const int kn = neck_n ? p.neck_disk_class : p.disk_class;
                            const int kb = narrow_nb ? p.neck_disk_class : p.disk_class;
                            if (kn >= 0 && kb >= 0) {
                                ++cx.disk_lookups;
                                if (disk_value(cx, kn, l, x, y) == kFree) {
                                    ++cx.disk_lookups;
                                    disks_free = disk_value(cx, kb, l, xx, yy) == kFree;
                                }
                            }
                            if (disks_free) {
                                ++cx.free_skips;
                                if (self_check) {
                                    ++cx.self_class_compared;
                                    const long long before = cx.exact_checks;
                                    cx.self_class_bad += exact_ok(cx, net, l, center(x, y), center(xx, yy), narrow_seg ? w_def_ : p.w) ? 0 : 1;
                                    cx.exact_checks = before;
                                }
                            }
                        }
                        if (disks_free) {
                            // nothing to ask
                        } else if (term_n || term_nb || exact_narrow) {
                            if (count_dom) { ++lc.exact; lc.exact_skippable += dom ? 1 : 0; }
                            if (!edge_kept(n, nb, d, narrow_seg)) continue;
                        } else if ((narrow_seg ? p.neck_exact_edges : p.exact_edges) && (sc_or & kStaticNear)) {
                            if (count_dom) { ++lc.edge; lc.edge_skippable += dom ? 1 : 0; }
                            int32_t bl = edge_blocker(cx, n, d);
                            if (bl != kFree && bl != net) continue;
                        }
                    }
                    if (hits_own_backdrill(xx, yy)) continue;
                    int occ = one ? cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(nb), l, xx, yy)
                                  : occ_kept(nb, l, xx, yy, narrow_nb ? 1 : 0, narrow_nb);
                    if (hard && occ > 0) continue;
                    if (pol_exact && occ == 0 && (hard || pres > 0.0f)) {
                        if (vertex_exact_conflict(net, l, xx, yy, seg_w, /*is_via=*/false, /*check_track=*/true, 0.0,
                                                  &cx) ||
                            segment_exact_conflict(net, l, x, y, xx, yy, seg_w, &cx)) {
                            if (hard) continue;
                            occ = 1;
                        }
                    }
                    if (((!hard && !soft_margin_on_ && pres > 0.0f) || is_exact_hard(cx)) && (d & 1) && occ == 0 &&
                        (one ? (cell_occ_margin_ctx_t<Paged>(cx, static_cast<std::size_t>(nb), l, xx, yy) > 0 &&
                                (cell_occ_exact_ctx_t<Paged>(cx, static_cast<std::size_t>(n + step_n[(d + 7) & 7]), l,
                                                             x + kDx[(d + 7) & 7], y + kDy[(d + 7) & 7]) |
                                 cell_occ_exact_ctx_t<Paged>(cx, static_cast<std::size_t>(n + step_n[(d + 1) & 7]), l,
                                                             x + kDx[(d + 1) & 7], y + kDy[(d + 1) & 7])) != 0)
                             : occupancy_exact_ctx(cx, l, xx, yy, disk) > 0) &&
                        segment_exact_conflict(net, l, x, y, xx, yy, seg_w, &cx)) {
                        if (hard) continue;
                        occ = 1;
                    }
                    float step = dir_row[static_cast<std::size_t>(d)];
                    float cost = step * (Contract ? cell_price(node_cost(cx, nb, occ)) : node_cost(cx, nb, occ));
                    // One extra step beside a proposed corridor. Leave all moves
                    // legal and keep the normal lower bound on the cost.
                    if (fringe && std::binary_search(fringe->begin(), fringe->end(), nb)) cost += step;
                    if (policy_.net_has_soft_keep_away(net)) {
                        cost += step * soft_keep_away_penalty(net, l, xx, yy, cx);
                    }
                    if constexpr (Contract) {
                        const uint32_t w = detail::add_cost(detail::cost_units(cost), bend_units[d]);
                        if (offer(nb, l, xx, yy, nr_ptr, detail::add_cost(gn_u, w), n, pd, static_cast<uint8_t>(d), next_since_via) &&
                            partial_vias_active_)
                            cx.via_meta.mut(l, xx, yy) = {cur_prev_via_p1, 0};
                        continue;
                    }
                    cost += bend_row[d];
                    float ng = gn + cost;
                    if (!seen) {
                        const float hv = h(nb, l, xx, yy);
                        if (!std::isfinite(hv)) continue;
                        NodeRec& nr = [&]() -> NodeRec& {
                            if constexpr (Paged) return nr_ptr ? *nr_ptr : cx.nodes.mut(l, xx, yy);
                            else return *nr_ptr;
                        }();
                        nr.seen = cx.search_gen;
                        nr.g = ng;
                        nr.parent = n;
                        nr.dir = static_cast<uint8_t>(d);
                        nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                        nr.since_via = next_since_via;
                        if (partial_vias_active_) {
                            if constexpr (Paged) cx.via_meta.mut(l, xx, yy) = {cur_prev_via_p1, 0};
                            else cx.via_meta.flat_data()[nb] = {cur_prev_via_p1, 0};
                        }
                        const float fn = ng + hv;
                        push(do_pathmax && f_pop > fn ? f_pop : fn, nb);
                    } else if (ng < nr_ptr->g) {
                        if (dom) ++lc.skippable_relaxed;  // never: `dom` implies ng >= g
                        const float hv = h(nb, l, xx, yy);
                        if (!std::isfinite(hv)) continue;
                        NodeRec& nr = *nr_ptr;
                        nr.g = ng;
                        nr.parent = n;
                        nr.dir = static_cast<uint8_t>(d);
                        if (nr.flags & kFlagExpanded) {
                            if (next_since_via < nr.since_via) via_cache_valid = false;
                            nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                        } else {
                            nr.since_via = next_since_via;
                        }
                        if (partial_vias_active_) {
                            if constexpr (Paged) cx.via_meta.mut(l, xx, yy) = {cur_prev_via_p1, 0};
                            else cx.via_meta.flat_data()[nb] = {cur_prev_via_p1, 0};
                        }
                        const float fn = ng + hv;
                        push(do_pathmax && f_pop > fn ? f_pop : fn, nb);
                    }
                }
            }
        }
        const bool own_site_blocked = [&]() {
            if (!has_own_sites) return false;
            if constexpr (Paged) return site_dir[tid2d] != nullptr && site_dir[tid2d][off].own != 0;
            else return sites_flat[static_cast<std::size_t>(y) * nx_ + x].own != 0;
        }();
        if (partial_vias_active_) {
            if (!cx.forbid_vias && !p.partial_transitions.empty() && nl_ > 1 && pd != kDirVia && !own_site_blocked) {
                const Vec2 pos = center(x, y);
                for (int l2 = 0; l2 < nl_; ++l2) {
                    if (l2 == l) continue;
                    if (policy_.net_layers_active && !policy_.is_layer_allowed(net, l2)) continue;
                    const auto& cands = p.partial_pair_cands[partial_pair_index(l, l2)];
                    if (cands.empty()) continue;
                    const int nb = n + (l2 - l) * layer_stride;
                    std::size_t tid2 = 0;
                    NodeRec* nr_ptr = nullptr;
                    if constexpr (Paged) {
                        tid2 = static_cast<std::size_t>(l2) * node_tpl + tid2d;
                        if (forbid_dir) {
                            const uint32_t* ft = forbid_dir[tid2];
                            if (ft && ft[off] == cx.forbid_gen) continue;
                        }
                        NodeRec* const t2 = node_dir[tid2];
                        nr_ptr = t2 ? (t2 + off) : nullptr;
                    } else {
                        if (forbid_flat && forbid_flat[nb] == cx.forbid_gen) continue;
                        nr_ptr = nodes_flat + nb;
                    }
                    const uint8_t nrf = Paged ? (nr_ptr ? nr_ptr->flags : 0u) : nr_ptr->flags;
                    const bool narrow_nb = p.has_neck && ((nrf & kFlagNeck) != 0);
                    const bool one = narrow_nb ? disk_single(p.neck_disk) : single;
                    if (!(nrf & kFlagTerm) && !(p.fanout && (nrf & kFlagGoal))) {
                        if (one) {
                            if (!cell_track_ok(static_cell_[nb], u_net)) continue;
                        } else {
                            if (!disk_kept(l2, x, y, nb, narrow_nb)) continue;
                        }
                    }
                    const int tocc = one ? cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(nb), l2, x, y)
                                         : occ_kept(nb, l2, x, y, narrow_nb ? 1 : 0, narrow_nb);
                    if (hard && tocc > 0) continue;
                    const bool unseen = Paged ? (nr_ptr == nullptr || nr_ptr->seen != cx.search_gen)
                                              : (nr_ptr->seen != cx.search_gen);
                    float best_ng = unseen || Contract ? std::numeric_limits<float>::infinity() : nr_ptr->g;
                    int best_tr = -1;
                    for (int ti : cands) {
                        const PartialTransition& tr = p.partial_transitions[static_cast<std::size_t>(ti)];
                        const float from_g = Contract ? 0.0f : gn;  // the contract adds its integer cost below
                        const float price = landing_cost(l2) * tr.cost_mult;
                        const float min_ng = from_g + price * node_cost(cx, nb, tocc);
                        if (min_ng >= best_ng) continue;
                        ++cx.via_checks;
                        bool hops_ok = true;
                        for (int hpvi : tr.hops) {
                            const auto& via = p.partial_vias[static_cast<std::size_t>(hpvi)];
                            if (quiet_via_blocked(cx, pos, via.eff_span, via.diameter) ||
                                !partial_via_static_ok(cx.qs, net, via, pos)) {
                                hops_ok = false;
                                break;
                            }
                        }
                        if (!hops_ok) continue;
                        if (partial_transition_own_conflict(cx, net, n, x, y, tr)) continue;
                        int vocc = 0;
                        for (int hpvi : tr.hops) {
                            const int ho =
                                partial_via_occ_impl<Paged>(cx, net, p.partial_vias[static_cast<std::size_t>(hpvi)], x,
                                                            y);
                            if (ho > vocc) vocc = ho;
                            if (hard && vocc > 0) break;
                        }
                        if (hard && vocc > 0) continue;
                        const float ng = from_g + price * node_cost(cx, nb, std::max(vocc, tocc));
                        if (ng < best_ng) {
                            best_ng = ng;
                            best_tr = ti;
                        }
                    }
                    if (best_tr < 0) continue;
                    if constexpr (Contract) {
                        const uint32_t w = detail::cost_units(std::min(best_ng, vc_f * detail::kMaxCellCost));
                        if (offer(nb, l2, x, y, nr_ptr, detail::add_cost(gn_u, w), n, pd, kDirVia, 0))
                            cx.via_meta.mut(l2, x, y) = {cur_prev_via_p1, static_cast<int32_t>(best_tr + 1)};
                        continue;
                    }
                    const float hv = h(nb, l2, x, y);
                    if (!std::isfinite(hv)) continue;
                    NodeRec& nr = [&]() -> NodeRec& {
                        if constexpr (Paged) return nr_ptr ? *nr_ptr : cx.nodes.mut_at_tid(tid2, off);
                        else return *nr_ptr;
                    }();
                    if (unseen) {
                        nr.seen = cx.search_gen;
                        nr.g = best_ng;
                        nr.parent = n;
                        nr.dir = kDirVia;
                        nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                        nr.since_via = 0;
                    } else {
                        nr.g = best_ng;
                        nr.parent = n;
                        nr.dir = kDirVia;
                        if (nr.flags & kFlagExpanded) {
                            if (0 < nr.since_via) via_cache_valid = false;
                            nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                        } else {
                            nr.since_via = 0;
                        }
                    }
                    const Ctx::PartialViaMeta vm{cur_prev_via_p1, static_cast<int32_t>(best_tr + 1)};
                    if constexpr (Paged) cx.via_meta.mut(l2, x, y) = vm;
                    else cx.via_meta.flat_data()[nb] = vm;
                    const float fn = best_ng + hv;
                    push(do_pathmax && f_pop > fn ? f_pop : fn, nb);
                }
            }
        } else if (!cx.forbid_vias && p.via >= 0 && nl_ > 1 && pd != kDirVia && !own_site_blocked) {
            // Cost-first (and for default class, static/hard-occupancy) check on destination
            // layers before via_check() and recent_via_near().
            bool any_cand = false;
            uint64_t cand_mask = 0;
            for (int l2 = 0; l2 < nl_; ++l2) {
                if (l2 == l) continue;
                if (policy_.net_layers_active && !policy_.is_layer_allowed(net, l2)) continue;
                const int nb = n + (l2 - l) * layer_stride;
                uint8_t nrf2 = 0u;
                if constexpr (Paged) {
                    const std::size_t tid2 = static_cast<std::size_t>(l2) * node_tpl + tid2d;
                    if (forbid_dir) {
                        const uint32_t* ft = forbid_dir[tid2];
                        if (ft && ft[off] == cx.forbid_gen) continue;
                    }
                    const NodeRec* const t2 = node_dir[tid2];
                    if (t2) {
                        const NodeRec& nr = t2[off];
                        if constexpr (Contract) {
                            if (nr.seen == cx.search_gen && detail::add_cost(gn_u, via_u) > units_of(nr)) continue;
                        } else if (nr.seen == cx.search_gen) {
                            if (hist_nonneg && gn + vc_f >= nr.g) continue;
                            if (gn + vc_f * node_cost(nb, 0) >= nr.g) continue;
                        }
                        nrf2 = nr.flags;
                    }
                } else {
                    if (forbid_flat && forbid_flat[nb] == cx.forbid_gen) continue;
                    const NodeRec& nr = nodes_flat[nb];
                    if constexpr (Contract) {
                        if (nr.seen == cx.search_gen && detail::add_cost(gn_u, via_u) > units_of(nr)) continue;
                    } else if (nr.seen == cx.search_gen) {
                        if (hist_nonneg && gn + vc_f >= nr.g) continue;
                        if (gn + vc_f * node_cost(nb, 0) >= nr.g) continue;
                    }
                    nrf2 = nr.flags;
                }
                if (single && !p.has_neck && l2 < 64) {
                    if (!(nrf2 & kFlagTerm) && !(p.fanout && (nrf2 & kFlagGoal)) && !cell_track_ok(static_cell_[nb], u_net)) continue;
                    if (hard && cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(nb), l2, x, y) > 0) continue;
                }
                any_cand = true;
                if (l2 < 64) cand_mask |= uint64_t{1} << l2;
            }
            if (any_cand) {
                int occ = via_check_impl<Paged>(cx, net, x, y);
                if (occ >= 0 && !(hard && occ > 0)) {
                    const bool via_near = !(via_cache_valid && static_cast<int>(n_since_via) >= via_steps) &&
                                          recent_via_near(cx, n, x, y, p);
                    if (!via_near) {
                        for (int l2 = 0; l2 < nl_; ++l2) {
                            if (l2 == l || (l2 < 64 && !(cand_mask & (uint64_t{1} << l2)))) continue;
                            const int nb = n + (l2 - l) * layer_stride;
                            std::size_t tid2 = 0;
                            NodeRec* nr_ptr = nullptr;
                            if constexpr (Paged) {
                                tid2 = static_cast<std::size_t>(l2) * node_tpl + tid2d;
                                if (forbid_dir) {
                                    const uint32_t* ft = forbid_dir[tid2];
                                    if (ft && ft[off] == cx.forbid_gen) continue;
                                }
                                NodeRec* const t2 = node_dir[tid2];
                                nr_ptr = t2 ? (t2 + off) : nullptr;
                            } else {
                                if (forbid_flat && forbid_flat[nb] == cx.forbid_gen) continue;
                                nr_ptr = nodes_flat + nb;
                            }
                            const uint8_t nrf = Paged ? (nr_ptr ? nr_ptr->flags : 0u) : nr_ptr->flags;
                            int tocc = 0;
                            if (single && !p.has_neck && l2 < 64) {
                                tocc = cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(nb), l2, x, y);
                            } else {
                                const bool narrow_nb = p.has_neck && ((nrf & kFlagNeck) != 0);
                                const bool one = narrow_nb ? disk_single(p.neck_disk) : single;
                                if (!(nrf & kFlagTerm) && !(p.fanout && (nrf & kFlagGoal))) {
                                    if (one) {
                                        if (!cell_track_ok(static_cell_[nb], u_net)) continue;
                                    } else {
                                        if (!disk_kept(l2, x, y, nb, narrow_nb)) continue;
                                    }
                                }
                                tocc = one ? cell_occ_ctx_t<Paged>(cx, static_cast<std::size_t>(nb), l2, x, y)
                                           : occ_kept(nb, l2, x, y, narrow_nb ? 1 : 0, narrow_nb);
                                if (hard && tocc > 0) continue;
                            }
                            if constexpr (Contract) {
                                const float cells = cell_price(node_cost(cx, nb, std::max(occ, tocc)));
                                offer(nb, l2, x, y, nr_ptr, detail::add_cost(gn_u, detail::cost_units(vc_f * cells)), n, pd, kDirVia, 0);
                                continue;
                            }
                            const float ng = gn + landing_cost(l2) * node_cost(cx, nb, std::max(occ, tocc));
                            const bool unseen = Paged ? (nr_ptr == nullptr || nr_ptr->seen != cx.search_gen)
                                                      : (nr_ptr->seen != cx.search_gen);
                            if (unseen) {
                                const float hv = h(nb, l2, x, y);
                                if (!std::isfinite(hv)) continue;
                                NodeRec& nr = [&]() -> NodeRec& {
                                    if constexpr (Paged) return nr_ptr ? *nr_ptr : cx.nodes.mut_at_tid(tid2, off);
                                    else return *nr_ptr;
                                }();
                                nr.seen = cx.search_gen;
                                nr.g = ng;
                                nr.parent = n;
                                nr.dir = kDirVia;
                                nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                                nr.since_via = 0;
                                const float fn = ng + hv;
                                push(do_pathmax && f_pop > fn ? f_pop : fn, nb);
                            } else if (ng < nr_ptr->g) {
                                const float hv = h(nb, l2, x, y);
                                if (!std::isfinite(hv)) continue;
                                NodeRec& nr = *nr_ptr;
                                nr.g = ng;
                                nr.parent = n;
                                nr.dir = kDirVia;
                                if (nr.flags & kFlagExpanded) {
                                    if (0 < nr.since_via) via_cache_valid = false;
                                    nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                                } else {
                                    nr.since_via = 0;
                                }
                                const float fn = ng + hv;
                                push(do_pathmax && f_pop > fn ? f_pop : fn, nb);
                            }
                        }
                    }
                }
            }
        }
    }
    // With a limit or an active heuristic that touched the edge, a failure does not prove the
    // window edge was out of reach.
    if (Contract && (cx.exp_limit > 0 || (heur_b4_active && cx.cheur.met_window_edge()) ||
                     (heur_fine_active && cx.fheur.met_window_edge())))
        cx.met_edge = true;
    return false;
}

template <bool Paged>
bool GridRouter::search_window_parallel_impl(Ctx& cx, int net, const std::vector<int>& valid_sources, int rx0, int ry0,
                                             int rx1, int ry1, int tx0, int ty0, int tx1, int ty1, double hw,
                                             bool heur_b4_active, bool heur_fine_active, bool lazy_trigger,
                                             long long active_trigger, bool stage2_pending, long long s2_trig,
                                             long long e_start, bool via_cache_valid, std::vector<int>& path) {
    using State = detail::ShardedSearchState;
    constexpr int kShards = State::kShards;
    constexpr int kPopPerShard = State::kPopPerShard;
    constexpr float kDeltaF = State::kDeltaF;

    if (!cx.par_state) cx.par_state = std::make_unique<State>();
    State& state = *cx.par_state;
    state.reset();

    const NetPlan& p = plans_[net];
    const bool hard = is_hard(cx);
    const float pres = cur_pres(cx);
    const bool um = use_margin(cx);
    const auto& cnt = um ? count_m_ : count_;
    const uint32_t sgen = cx.search_gen;
    const uint32_t u_net = static_cast<uint32_t>(net);
    const float vc_f = static_cast<float>(cur_via_cost(cx));
    const int via_steps = p.via >= 0 ? detail::ceil_to_cell(p.via_spacing / g_) + 2 : 0;
    const int layer_stride = nx_ * ny_;
    const int step_n[8] = {1, nx_ + 1, nx_, nx_ - 1, -1, -nx_ - 1, -nx_, -nx_ + 1};
    const bool diag_exact = (!hard && !soft_margin_on_ && pres > 0.0f) || is_exact_hard(cx);
    const bool corr_on = cx.corr_on;
    const uint32_t corr_gen = cx.corr_gen;
    const uint32_t* const corr_arr = corr_on ? cx.corr.data() : nullptr;
    const bool forbid_on = cx.forbid_on;
    const uint32_t forbid_gen = cx.forbid_gen;
    const uint32_t* const forbid_flat = (!Paged && forbid_on) ? cx.forbid.flat_data() : nullptr;
    const uint32_t* const* const forbid_dir = (Paged && forbid_on) ? cx.forbid.dir_data() : nullptr;
    const uint8_t own_bit = cx.own_stamp_on ? (um ? kFlagOwnMargin : kFlagOwnExact) : 0u;
    const uint8_t own_m_bit = cx.own_stamp_on ? kFlagOwnMargin : 0u;
    const bool has_own_sites = !cx.marked_own_sites.empty();
    const uint32_t* const sc_arr = static_cell_.data();
    const uint16_t* const cnt_arr = cnt.data();
    const uint16_t* const cnt_m_arr = count_m_.data();
    const float* const hist_arr = hist_.data();

    NodeRec* const nodes_flat = Paged ? nullptr : cx.nodes.flat_data();
    SiteRec* const sites_flat_mut = Paged ? nullptr : cx.sites.flat_data();
    NodeRec* const* const node_dir = Paged ? cx.nodes.dir_data() : nullptr;
    const std::size_t node_tx = Paged ? static_cast<std::size_t>(cx.nodes.tx()) : 0;
    const std::size_t node_tpl = Paged ? cx.nodes.tiles_per_layer() : 0;
    const SiteRec* const* const site_dir = Paged ? cx.sites.dir_data() : nullptr;

    float bend_tab[9][8];
    for (int a = 0; a < 9; ++a) {
        for (int d = 0; d < 8; ++d) {
            const float bc = static_cast<float>(opt_.bend_cost);
            int diff = std::abs(a - d);
            diff = std::min(diff, 8 - diff);
            bend_tab[a][d] = (a >= 8 || a == d) ? 0.0f : diff == 1 ? bc : diff == 2 ? 2 * bc : 8 * bc;
        }
    }

    auto octile_h = [tx0, ty0, tx1, ty1, hw](int x, int y) -> float {
        const int dx = x < tx0 ? tx0 - x : (x > tx1 ? x - tx1 : 0);
        const int dy = y < ty0 ? ty0 - y : (y > ty1 ? y - ty1 : 0);
        const double mn = static_cast<double>(dx < dy ? dx : dy);
        const double mx = static_cast<double>(dx < dy ? dy : dx);
        return static_cast<float>((mx - mn + mn * kSqrt2) * hw);
    };

    // Pre-warm CoarseHeuristic::sq_h_ over the search window on the master thread so parallel
    // workers execute only the read-only fast path (sh.gen == gen_) with zero data races.
    auto prewarm_heur = [&]() {
        if (!heur_b4_active) return;
        const int X0 = rx0 >> kHeurShift, X1 = rx1 >> kHeurShift;
        const int Y0 = ry0 >> kHeurShift, Y1 = ry1 >> kHeurShift;
        for (int l = 0; l < nl_; ++l)
            for (int Y = Y0; Y <= Y1; ++Y)
                for (int X = X0; X <= X1; ++X) (void)cx.heur.lookup(l, X << kHeurShift, Y << kHeurShift);
    };

    auto h_ro = [&]([[maybe_unused]] int node_idx, int l, int x, int y) -> float {
        float best = octile_h(x, y);
        if (heur_b4_active) {
            const float h1 = cx.heur.lookup(l, x, y);
            if (!std::isfinite(h1)) return detail::kHeurInf;
            if (h1 > best) best = h1;
        }
        if (heur_fine_active) {
            const float h2 = cx.fheur.lookup_t<Paged>(node_idx, l, x, y);
            if (!std::isfinite(h2)) return detail::kHeurInf;
            if (h2 > best) best = h2;
        }
        return best;
    };

    prewarm_heur();

    // Drain serial open heap into the Q = 8 ownership shards.
    detail::RadixHeap& open = cx.heap;
    while (!open.empty()) {
        const uint64_t entry = open.pop();
        const int en = detail::heap_node(entry);
        int el, ex, ey;
        decode(en, el, ex, ey);
        const uint8_t ef = [&]() {
            if constexpr (Paged) return cx.nodes.get(el, ex, ey).flags;
            else return nodes_flat[en].flags;
        }();
        if (ef & kFlagExpanded) continue;
        const int sh = State::shard_of_2d(ex, ey);
        state.shards[static_cast<std::size_t>(sh)].heap.push(entry);
    }
    uint64_t global_min_key = UINT64_MAX;
    for (int s = 0; s < kShards; ++s) {
        const uint64_t mk = state.shards[static_cast<std::size_t>(s)].heap.peek_min();
        state.shards[static_cast<std::size_t>(s)].min_key = mk;
        if (mk < global_min_key) global_min_key = mk;
    }
    if (global_min_key == UINT64_MAX) return false;

    const int want_t = parallel_search_threads(opt_.threads);
    detail::SingleCcdPool* pool = nullptr;
    if (want_t > 1) {
        if (!par_pool_ || par_pool_->max_threads() < want_t) {
            par_pool_ = std::make_unique<detail::SingleCcdPool>(want_t);
        }
        pool = par_pool_.get();
    }
    bool pool_active = false;
    auto activate_pool = [&]() {
        if (pool && !pool_active) {
            pool->enter_active(want_t);
            pool_active = true;
        }
    };
    auto park_pool = [&]() {
        if (pool && pool_active) {
            pool->leave_active();
            pool_active = false;
        }
    };
    struct ScopePark {
        detail::SingleCcdPool* p;
        bool& active;
        ~ScopePark() {
            if (p && active) {
                p->leave_active();
                active = false;
            }
        }
    } scope_park{pool, pool_active};

    auto par_dispatch = [&](void (*fn)(void*, int, int), void* arg) {
        if (pool && pool_active) pool->dispatch(fn, arg);
        else fn(arg, 0, 1);
    };

    uint64_t best_goal_key = UINT64_MAX;
    float cutoff_f = 0.0f;

    auto rekey_shards = [&](bool fine_stage) -> bool {
        if (!fine_stage) park_pool();
        if (!activate_coarse_heuristic_impl<Paged>(cx, net, valid_sources, rx0, ry0, rx1, ry1, fine_stage,
                                                   fine_stage ? pool : nullptr)) {
            if (opt_.heuristic_fail_test) {
                if (fine_stage ? cx.fheur.met_window_edge() : cx.heur.met_window_edge()) cx.met_edge = true;
                return false;
            }
            if (!fine_stage) activate_pool();
            return true;
        }
        if (fine_stage) {
            heur_fine_active = true;
        } else {
            heur_b4_active = true;
            prewarm_heur();
            activate_pool();
        }
        struct RekeyArg {
            GridRouter* self;
            const Ctx* cx;
            State* state;
            const NodeRec* nodes_flat;
            std::remove_reference_t<decltype(h_ro)>* h_fn;
        } rarg{this, &cx, &state, nodes_flat, &h_ro};
        auto rekey_fn = [](void* raw, int tid, int nt) {
            auto& ra = *static_cast<RekeyArg*>(raw);
            for (int s = tid; s < kShards; s += nt) {
                auto& sh = ra.state->shards[static_cast<std::size_t>(s)];
                sh.rekey_buf.clear();
                while (!sh.heap.empty()) {
                    const uint64_t entry = sh.heap.pop();
                    const int en = detail::heap_node(entry);
                    const uint8_t ef = [&]() {
                        if constexpr (Paged) return ra.cx->nodes.get_idx(static_cast<std::size_t>(en)).flags;
                        else return ra.nodes_flat[en].flags;
                    }();
                    if (ef & kFlagExpanded) continue;
                    sh.rekey_buf.push_back(en);
                }
                std::sort(sh.rekey_buf.begin(), sh.rekey_buf.end());
                sh.rekey_buf.erase(std::unique(sh.rekey_buf.begin(), sh.rekey_buf.end()), sh.rekey_buf.end());
                sh.heap.clear();
                for (int en : sh.rekey_buf) {
                    int el, ex, ey;
                    ra.self->decode(en, el, ex, ey);
                    const float hv = (*ra.h_fn)(en, el, ex, ey);
                    if (!std::isfinite(hv)) continue;
                    const float eg = [&]() {
                        if constexpr (Paged) return ra.cx->nodes.get(el, ex, ey).g;
                        else return ra.nodes_flat[en].g;
                    }();
                    sh.heap.push(detail::heap_key(eg + hv, en));
                }
                sh.min_key = sh.heap.peek_min();
            }
        };
        par_dispatch(rekey_fn, &rarg);
        global_min_key = UINT64_MAX;
        for (int s = 0; s < kShards; ++s) {
            const uint64_t mk = state.shards[static_cast<std::size_t>(s)].min_key;
            if (mk < global_min_key) global_min_key = mk;
        }
        if (global_min_key == UINT64_MAX && best_goal_key == UINT64_MAX) {
            if (fine_stage ? cx.fheur.met_window_edge() : cx.heur.met_window_edge()) cx.met_edge = true;
            return false;
        }
        return true;
    };

    // Shared epoch context captured by both static dispatch trampolines.
    struct EpochCtx {
        GridRouter* self;
        Ctx* cx;
        State* state;
        const NetPlan* p;
        int net, rx0, ry0, rx1, ry1;
        bool hard, um, diag_exact, corr_on, forbid_on, has_own_sites;
        float pres, vc_f;
        uint32_t sgen, u_net, corr_gen, forbid_gen;
        uint8_t own_bit, own_m_bit;
        int via_steps, layer_stride;
        int step_n[8];
        float bend_tab[9][8];
        const uint32_t* sc_arr;
        const uint16_t* cnt_arr;
        const uint16_t* cnt_m_arr;
        const float* hist_arr;
        const uint32_t* corr_arr;
        const uint32_t* forbid_flat;
        const uint32_t* const* forbid_dir;
        NodeRec* nodes_flat;
        const SiteRec* sites_flat;
        NodeRec* const* node_dir;
        std::size_t node_tx, node_tpl;
        const SiteRec* const* site_dir;
        // Per-epoch changing parameters (read-only during Phase 1+2 and Phase 3):
        bool heur_b4_active, heur_fine_active, via_cache_valid;
        uint64_t best_goal_key;
        float cutoff_f;
        decltype(h_ro)* h_fn;
    };

    EpochCtx ectx{};
    ectx.self = this;
    ectx.cx = &cx;
    ectx.state = &state;
    ectx.p = &p;
    ectx.net = net;
    ectx.rx0 = rx0;
    ectx.ry0 = ry0;
    ectx.rx1 = rx1;
    ectx.ry1 = ry1;
    ectx.hard = hard;
    ectx.um = um;
    ectx.diag_exact = diag_exact;
    ectx.corr_on = corr_on;
    ectx.forbid_on = forbid_on;
    ectx.has_own_sites = has_own_sites;
    ectx.pres = pres;
    ectx.vc_f = vc_f;
    ectx.sgen = sgen;
    ectx.u_net = u_net;
    ectx.corr_gen = corr_gen;
    ectx.forbid_gen = forbid_gen;
    ectx.own_bit = own_bit;
    ectx.own_m_bit = own_m_bit;
    ectx.via_steps = via_steps;
    ectx.layer_stride = layer_stride;
    for (int i = 0; i < 8; ++i) ectx.step_n[i] = step_n[i];
    for (int a = 0; a < 9; ++a)
        for (int d = 0; d < 8; ++d) ectx.bend_tab[a][d] = bend_tab[a][d];
    ectx.sc_arr = sc_arr;
    ectx.cnt_arr = cnt_arr;
    ectx.cnt_m_arr = cnt_m_arr;
    ectx.hist_arr = hist_arr;
    ectx.corr_arr = corr_arr;
    ectx.forbid_flat = forbid_flat;
    ectx.forbid_dir = forbid_dir;
    ectx.nodes_flat = nodes_flat;
    ectx.sites_flat = sites_flat_mut;
    ectx.node_dir = node_dir;
    ectx.node_tx = node_tx;
    ectx.node_tpl = node_tpl;
    ectx.site_dir = site_dir;
    ectx.h_fn = &h_ro;

    auto phase12_fn = [](void* raw, int tid, int nt) {
        auto& ec = *static_cast<EpochCtx*>(raw);
        GridRouter& self = *ec.self;
        const Ctx& cx_ro = *ec.cx;
        const NetPlan& np = *ec.p;
        const bool do_pathmax = ec.heur_b4_active || ec.heur_fine_active;
        const uint64_t goal_lim = ec.best_goal_key;
        const float cut_f = ec.cutoff_f;

        for (int s = tid; s < kShards; s += nt) {
            auto& sh = ec.state->shards[static_cast<std::size_t>(s)];
            for (int d = 0; d < kShards; ++d) sh.inbox[static_cast<std::size_t>(d)].clear();
            sh.n_popped = 0;
            sh.cold_nodes.clear();
            sh.site_writes.clear();
            sh.best_goal = UINT64_MAX;
            sh.exp_added = 0;
            sh.exact_checks = 0;
            sh.edge_lookups = 0;
            sh.edge_misses = 0;
            sh.via_checks = 0;
            sh.met_edge = false;

            while (sh.n_popped < kPopPerShard) {
                const uint64_t pk = sh.heap.peek_min();
                if (pk == UINT64_MAX) break;
                if (goal_lim != UINT64_MAX && pk > goal_lim) break;
                if (detail::heap_f(pk) > cut_f) break;
                const uint64_t top = sh.heap.pop();
                const int n = detail::heap_node(top);
                const float f_pop = detail::heap_f(top);

                int l, x, y;
                self.decode(n, l, x, y);
                int lx = 0, ly = 0;
                std::size_t tid2d = 0, off = 0;
                const NodeRec* cur_nr = nullptr;
                if constexpr (Paged) {
                    lx = x & detail::kTileMask;
                    ly = y & detail::kTileMask;
                    tid2d = static_cast<std::size_t>(y >> detail::kTileShift) * ec.node_tx +
                            static_cast<std::size_t>(x >> detail::kTileShift);
                    off = (static_cast<std::size_t>(ly) << detail::kTileShift) | static_cast<std::size_t>(lx);
                    const NodeRec* const tptr = ec.node_dir[static_cast<std::size_t>(l) * ec.node_tpl + tid2d];
                    assert(tptr != nullptr);
                    cur_nr = tptr + off;
                } else {
                    cur_nr = ec.nodes_flat + n;
                }
                const NodeRec& nrec = *cur_nr;
                if (nrec.flags & kFlagExpanded) continue;
                bool dup = false;
                for (int i = 0; i < sh.n_popped; ++i) {
                    if (sh.popped[static_cast<std::size_t>(i)] == n) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                const float hn = (*ec.h_fn)(n, l, x, y);
                if (!std::isfinite(hn)) continue;

                sh.popped[static_cast<std::size_t>(sh.n_popped++)] = n;
                ++sh.exp_added;
                if (x == ec.rx0 || x == ec.rx1 || y == ec.ry0 || y == ec.ry1) sh.met_edge = true;

                const float gn = nrec.g;
                if (nrec.flags & kFlagGoal) {
                    const uint64_t gkey = detail::heap_key(gn, n);
                    if (gkey < sh.best_goal) sh.best_goal = gkey;
                    continue;
                }

                const uint8_t pd = nrec.dir;
                const uint8_t n_since_via = nrec.since_via;
                const uint8_t next_since_via = n_since_via < 255 ? static_cast<uint8_t>(n_since_via + 1) : 255;
                const bool term_n = (nrec.flags & kFlagTerm) != 0;
                const bool tracks_here = l >= 32 || !(cx_ro.no_track_layers & (1u << l));
                const uint32_t sc_n = ec.sc_arr[n];
                const float* const bend_row = ec.bend_tab[pd < 8 ? pd : 8];
                const auto& dir_row = self.dir_step_[static_cast<std::size_t>(l)];
                const bool tile_interior =
                    Paged && lx > 0 && lx < detail::kTileMask && ly > 0 && ly < detail::kTileMask;

                if (tracks_here) {
                    for (int d = 0; d < 8; ++d) {
                        const int xx = x + kDx[d], yy = y + kDy[d];
                        if (xx < ec.rx0 || xx > ec.rx1 || yy < ec.ry0 || yy > ec.ry1) continue;
                        if (ec.corr_on &&
                            ec.corr_arr[static_cast<std::size_t>(self.div_cf_.div(static_cast<uint32_t>(yy))) *
                                            self.cnx_ +
                                        self.div_cf_.div(static_cast<uint32_t>(xx))] != ec.corr_gen)
                            continue;
                        const int nb = n + ec.step_n[d];
                        if constexpr (Paged) {
                            if (ec.forbid_on && cx_ro.forbid.get(l, xx, yy) == ec.forbid_gen) continue;
                        } else {
                            if (ec.forbid_flat && ec.forbid_flat[nb] == ec.forbid_gen) continue;
                        }
                        const NodeRec* nr_ptr = nullptr;
                        if constexpr (Paged) {
                            nr_ptr = cur_nr + detail::kTileStep[d];
                            if (!tile_interior) [[unlikely]] {
                                if ((((static_cast<unsigned>(xx) ^ static_cast<unsigned>(x)) |
                                      (static_cast<unsigned>(yy) ^ static_cast<unsigned>(y))) &
                                     ~static_cast<unsigned>(detail::kTileMask)) != 0u) [[unlikely]] {
                                    nr_ptr = cx_ro.nodes.try_get(l, xx, yy);
                                }
                            }
                        } else {
                            nr_ptr = ec.nodes_flat + nb;
                        }
                        const float step = dir_row[static_cast<std::size_t>(d)];
                        const float bend = bend_row[d];
                        const bool seen = Paged ? (nr_ptr != nullptr && nr_ptr->seen == ec.sgen) : (nr_ptr->seen == ec.sgen);
                        if (seen) {
                            if (gn + (step + bend) >= nr_ptr->g) continue;
                            if (gn + (step * (1.0f + ec.hist_arr[nb]) + bend) >= nr_ptr->g) continue;
                        }
                        const uint8_t nrf = Paged ? (nr_ptr ? nr_ptr->flags : 0u) : nr_ptr->flags;
                        const bool term_nb = (nrf & kFlagTerm) != 0;
                        const uint32_t sc_nb = ec.sc_arr[nb];
                        if (!term_nb && !cell_track_ok(sc_nb, ec.u_net)) continue;
                        if (term_n || term_nb) {
                            ++sh.exact_checks;
                            if (!self.exact_ok_ro(sh.qs, ec.net, l, self.center(x, y), self.center(xx, yy), np.w))
                                continue;
                        } else if ((sc_n | sc_nb) & kStaticNear) {
                            const int32_t bl = self.edge_blocker_ro(sh.qs, n, d, sh.edge_lookups, sh.edge_misses);
                            if (bl != kFree && bl != ec.net) continue;
                        }
                        int occ = static_cast<int>(ec.cnt_arr[nb]) - ((nrf & ec.own_bit) ? 1 : 0);
                        if (ec.hard && occ > 0) continue;
                        if (ec.diag_exact && (d & 1) && occ == 0) {
                            const bool margin_hit =
                                static_cast<int>(ec.cnt_m_arr[nb]) > ((nrf & ec.own_m_bit) ? 1 : 0);
                            if (margin_hit) {
                                const int d1 = (d + 7) & 7, d2 = (d + 1) & 7;
                                const int s1 = n + ec.step_n[d1], s2 = n + ec.step_n[d2];
                                bool side_hit;
                                if constexpr (!Paged) {
                                    side_hit = static_cast<int>(ec.cnt_arr[s1]) > ((ec.nodes_flat[s1].flags & ec.own_bit) ? 1 : 0) ||
                                               static_cast<int>(ec.cnt_arr[s2]) > ((ec.nodes_flat[s2].flags & ec.own_bit) ? 1 : 0);
                                } else {
                                    const uint8_t f1 = ec.own_bit
                                        ? (tile_interior ? cur_nr[detail::kTileStep[d1]].flags
                                                         : cx_ro.nodes.get(l, x + kDx[d1], y + kDy[d1]).flags)
                                        : 0u;
                                    const uint8_t f2 = ec.own_bit
                                        ? (tile_interior ? cur_nr[detail::kTileStep[d2]].flags
                                                         : cx_ro.nodes.get(l, x + kDx[d2], y + kDy[d2]).flags)
                                        : 0u;
                                    side_hit = static_cast<int>(ec.cnt_arr[s1]) > ((f1 & ec.own_bit) ? 1 : 0) ||
                                               static_cast<int>(ec.cnt_arr[s2]) > ((f2 & ec.own_bit) ? 1 : 0);
                                }
                                if (side_hit && self.segment_exact_conflict(ec.net, l, x, y, xx, yy, np.w, nullptr)) {
                                    if (ec.hard) continue;
                                    occ = 1;
                                }
                            }
                        }
                        const float h_term = 1.0f + ec.hist_arr[nb];
                        const float nc = occ == 0 ? h_term : h_term * (1.0f + ec.pres * static_cast<float>(occ));
                        const float ng = gn + (step * nc + bend);
                        if (seen && ng >= nr_ptr->g) continue;
                        const float hv = (*ec.h_fn)(nb, l, xx, yy);
                        if (!std::isfinite(hv)) continue;
                        if constexpr (Paged) {
                            if (nr_ptr == nullptr) sh.cold_nodes.push_back({l, xx, yy});
                        }
                        const float fn = ng + hv;
                        const float push_f = (do_pathmax && f_pop > fn) ? f_pop : fn;
                        const int dst = State::shard_of_2d(xx, yy);
                        sh.inbox[static_cast<std::size_t>(dst)].push_back(
                            {nb, n, ng, push_f, static_cast<uint8_t>(d), next_since_via, 0});
                    }
                }

                const bool own_site_blocked = [&]() {
                    if (!ec.has_own_sites) return false;
                    if constexpr (Paged) return ec.site_dir[tid2d] != nullptr && ec.site_dir[tid2d][off].own != 0;
                    else return ec.sites_flat[static_cast<std::size_t>(y) * self.nx_ + x].own != 0;
                }();
                if (!cx_ro.forbid_vias && np.via >= 0 && self.nl_ > 1 && pd != kDirVia && !own_site_blocked) {
                    bool any_cand = false;
                    uint64_t cand_mask = 0;
                    for (int l2 = 0; l2 < self.nl_; ++l2) {
                        if (l2 == l) continue;
                        const int nb = n + (l2 - l) * ec.layer_stride;
                        uint8_t nrf2 = 0u;
                        if constexpr (Paged) {
                            const std::size_t tid2 = static_cast<std::size_t>(l2) * ec.node_tpl + tid2d;
                            if (ec.forbid_dir) {
                                const uint32_t* ft = ec.forbid_dir[tid2];
                                if (ft && ft[off] == ec.forbid_gen) continue;
                            }
                            const NodeRec* const t2 = ec.node_dir[tid2];
                            if (t2) {
                                const NodeRec& nr = t2[off];
                                if (nr.seen == ec.sgen) {
                                    if (gn + ec.vc_f >= nr.g) continue;
                                    if (gn + ec.vc_f * (1.0f + ec.hist_arr[nb]) >= nr.g) continue;
                                }
                                nrf2 = nr.flags;
                            }
                        } else {
                            if (ec.forbid_flat && ec.forbid_flat[nb] == ec.forbid_gen) continue;
                            const NodeRec& nr = ec.nodes_flat[nb];
                            if (nr.seen == ec.sgen) {
                                if (gn + ec.vc_f >= nr.g) continue;
                                if (gn + ec.vc_f * (1.0f + ec.hist_arr[nb]) >= nr.g) continue;
                            }
                            nrf2 = nr.flags;
                        }
                        if (l2 < 64) {
                            if (!(nrf2 & kFlagTerm) && !cell_track_ok(ec.sc_arr[nb], ec.u_net)) continue;
                            if (ec.hard && self.cell_occ_ctx_t<Paged>(cx_ro, static_cast<std::size_t>(nb), l2, x, y) > 0)
                                continue;
                        }
                        any_cand = true;
                        if (l2 < 64) cand_mask |= uint64_t{1} << l2;
                    }
                    if (any_cand) {
                        bool via_missed = false;
                        const int occ = self.via_check_ro<Paged>(cx_ro, ec.net, x, y, ec.sgen, via_missed);
                        if (via_missed) {
                            ++sh.via_checks;
                            sh.site_writes.push_back({x, y, occ});
                        }
                        if (occ >= 0 && !(ec.hard && occ > 0)) {
                            const bool via_near =
                                !(ec.via_cache_valid && static_cast<int>(n_since_via) >= ec.via_steps) &&
                                self.recent_via_near(cx_ro, n, x, y, np);
                            if (!via_near) {
                                for (int l2 = 0; l2 < self.nl_; ++l2) {
                                    if (l2 == l || (l2 < 64 && !(cand_mask & (uint64_t{1} << l2)))) continue;
                                    const int nb = n + (l2 - l) * ec.layer_stride;
                                    const NodeRec* nr_ptr = nullptr;
                                    if constexpr (Paged) {
                                        const std::size_t tid2 = static_cast<std::size_t>(l2) * ec.node_tpl + tid2d;
                                        if (ec.forbid_dir) {
                                            const uint32_t* ft = ec.forbid_dir[tid2];
                                            if (ft && ft[off] == ec.forbid_gen) continue;
                                        }
                                        const NodeRec* const t2 = ec.node_dir[tid2];
                                        nr_ptr = t2 ? (t2 + off) : nullptr;
                                    } else {
                                        if (ec.forbid_flat && ec.forbid_flat[nb] == ec.forbid_gen) continue;
                                        nr_ptr = ec.nodes_flat + nb;
                                    }
                                    const uint8_t nrf = Paged ? (nr_ptr ? nr_ptr->flags : 0u) : nr_ptr->flags;
                                    if (l2 >= 64) {
                                        if (!(nrf & kFlagTerm) && !cell_track_ok(ec.sc_arr[nb], ec.u_net)) continue;
                                    }
                                    const int tocc =
                                        self.cell_occ_ctx_t<Paged>(cx_ro, static_cast<std::size_t>(nb), l2, x, y);
                                    if (ec.hard && tocc > 0) continue;
                                    const int mocc = std::max(occ, tocc);
                                    const float h_term = 1.0f + ec.hist_arr[nb];
                                    const float nc =
                                        mocc == 0 ? h_term : h_term * (1.0f + ec.pres * static_cast<float>(mocc));
                                    const float ng = gn + ec.vc_f * nc;
                                    const bool seen = Paged ? (nr_ptr != nullptr && nr_ptr->seen == ec.sgen)
                                                            : (nr_ptr->seen == ec.sgen);
                                    if (seen && ng >= nr_ptr->g) continue;
                                    const float hv = (*ec.h_fn)(nb, l2, x, y);
                                    if (!std::isfinite(hv)) continue;
                                    if constexpr (Paged) {
                                        if (nr_ptr == nullptr) sh.cold_nodes.push_back({l2, x, y});
                                    }
                                    const float fn = ng + hv;
                                    const float push_f = (do_pathmax && f_pop > fn) ? f_pop : fn;
                                    // All layers at (x, y) map to shard s (100% shard-local).
                                    sh.inbox[static_cast<std::size_t>(s)].push_back(
                                        {nb, n, ng, push_f, kDirVia, 0, 0});
                                }
                            }
                        }
                    }
                }
            }
        }
    };

    auto phase3_fn = [](void* raw, int tid, int nt) {
        auto& ec = *static_cast<EpochCtx*>(raw);
        Ctx& cx_mut = *ec.cx;
        for (int d = tid; d < kShards; d += nt) {
            auto& dst = ec.state->shards[static_cast<std::size_t>(d)];
            dst.via_cache_invalid = false;
            for (int i = 0; i < dst.n_popped; ++i) {
                const int pn = dst.popped[static_cast<std::size_t>(i)];
                NodeRec& pr = [&]() -> NodeRec& {
                    if constexpr (Paged) {
                        NodeRec* ptr = cx_mut.nodes.try_get_mut_idx(static_cast<std::size_t>(pn));
                        assert(ptr != nullptr);
                        return *ptr;
                    } else {
                        return ec.nodes_flat[pn];
                    }
                }();
                pr.flags |= kFlagExpanded;
            }
            dst.n_popped = 0;

            for (int s = 0; s < kShards; ++s) {
                const auto& box = ec.state->shards[static_cast<std::size_t>(s)].inbox[static_cast<std::size_t>(d)];
                for (const auto& m : box) {
                    NodeRec& nr = [&]() -> NodeRec& {
                        if constexpr (Paged) {
                            NodeRec* ptr = cx_mut.nodes.try_get_mut_idx(static_cast<std::size_t>(m.nb));
                            assert(ptr != nullptr);
                            return *ptr;
                        } else {
                            return ec.nodes_flat[m.nb];
                        }
                    }();
                    if (nr.seen != ec.sgen) {
                        nr.seen = ec.sgen;
                        nr.g = m.ng;
                        nr.parent = m.parent;
                        nr.dir = m.dir;
                        nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                        nr.since_via = m.since_via;
                        dst.heap.push(detail::heap_key(m.fn, m.nb));
                    } else if (m.ng < nr.g) {
                        nr.g = m.ng;
                        nr.parent = m.parent;
                        nr.dir = m.dir;
                        if (nr.flags & kFlagExpanded) {
                            if (m.since_via < nr.since_via) dst.via_cache_invalid = true;
                            nr.flags &= static_cast<uint8_t>(~kFlagExpanded);
                        } else {
                            nr.since_via = m.since_via;
                        }
                        dst.heap.push(detail::heap_key(m.fn, m.nb));
                    }
                }
            }
            dst.min_key = dst.heap.peek_min();
        }
    };

    activate_pool();

    while (global_min_key != UINT64_MAX && (best_goal_key == UINT64_MAX || global_min_key <= best_goal_key)) {
        if (best_goal_key == UINT64_MAX) {
            if (lazy_trigger && (cx.expansions - e_start) >= active_trigger) {
                lazy_trigger = false;
                if (!rekey_shards(false)) return false;
                if (global_min_key == UINT64_MAX) break;
            }
            if (stage2_pending && !lazy_trigger && (cx.expansions - e_start) >= s2_trig) {
                stage2_pending = false;
                if (!rekey_shards(true)) return false;
                if (global_min_key == UINT64_MAX) break;
            }
        }

        cutoff_f = detail::heap_f(global_min_key) + kDeltaF;
        ectx.heur_b4_active = heur_b4_active;
        ectx.heur_fine_active = heur_fine_active;
        ectx.via_cache_valid = via_cache_valid;
        ectx.best_goal_key = best_goal_key;
        ectx.cutoff_f = cutoff_f;

        par_dispatch(phase12_fn, &ectx);

        // Master sync between barriers: allocate any cold paged tiles, commit via-site memos,
        // and reduce deterministic counters & goal bound.
        for (int s = 0; s < kShards; ++s) {
            auto& sh = state.shards[static_cast<std::size_t>(s)];
            cx.expansions += sh.exp_added;
            cx.exact_checks += sh.exact_checks;
            cx.edge_lookups += sh.edge_lookups;
            cx.edge_misses += sh.edge_misses;
            cx.via_checks += sh.via_checks;
            if (sh.met_edge) cx.met_edge = true;
            if (sh.best_goal < best_goal_key) best_goal_key = sh.best_goal;
            if constexpr (Paged) {
                for (const auto& cn : sh.cold_nodes) (void)cx.nodes.mut(cn.l, cn.x, cn.y);
            }
            for (const auto& sw : sh.site_writes) {
                SiteRec& sr = [&]() -> SiteRec& {
                    if constexpr (Paged) return cx.sites.mut(sw.x, sw.y);
                    else return sites_flat_mut[static_cast<std::size_t>(sw.y) * nx_ + sw.x];
                }();
                sr.seen = sgen;
                sr.occ = static_cast<uint16_t>(sw.occ < 0 ? 0xFFFF : std::min(sw.occ, 0xFFFE));
            }
        }

        par_dispatch(phase3_fn, &ectx);

        global_min_key = UINT64_MAX;
        for (int s = 0; s < kShards; ++s) {
            const auto& sh = state.shards[static_cast<std::size_t>(s)];
            if (sh.min_key < global_min_key) global_min_key = sh.min_key;
            if (sh.via_cache_invalid) via_cache_valid = false;
        }
    }

    park_pool();

    if (best_goal_key == UINT64_MAX) return false;
    const int goal_n = detail::heap_node(best_goal_key);
    path.clear();
    if constexpr (Paged) {
        for (int c = goal_n; c >= 0; c = cx.nodes.get_idx(static_cast<std::size_t>(c)).parent) path.push_back(c);
    } else {
        for (int c = goal_n; c >= 0; c = nodes_flat[c].parent) path.push_back(c);
    }
    std::reverse(path.begin(), path.end());
    return true;
}

bool GridRouter::search_window(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1,
                               int ry1, std::vector<int>& path) {
    if (contract_on()) {
        return use_paged_scratch_ ? search_window_impl<true, true>(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path)
                                  : search_window_impl<false, true>(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path);
    }
    if (use_paged_scratch_)
        return search_window_impl<true, false>(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path);
    return search_window_impl<false, false>(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path);
}

void GridRouter::mark_neck_zone(Ctx& cx, int net) {
    const NetPlan& p = plans_[net];
    const Net& bn = b_.nets[net];
    for (std::size_t k = 0; k < bn.pads.size(); ++k) {
        if (!p.neck_pad[k]) continue;
        const Pad& pad = b_.pads[bn.pads[k]];
        for (int l = 0; l < nl_; ++l) {
            Box bb;
            for (const auto& c : pad.copper)
                if (c.layer == -1 || c.layer == l) bb.add(c.shape.bbox());
            if (bb.empty()) continue;
            bb = bb.inflated(opt_.neckdown_um);
            int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
            int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    set_flag(cx, cx.marked_necks, l, x, y, static_cast<int>(idx(l, x, y)), kFlagNeck);
        }
    }
}

bool GridRouter::recent_via_near(const Ctx& cx, int n, int x, int y, const NetPlan& p) const {
    int steps = detail::ceil_to_cell(p.via_spacing / g_) + 2;
    auto near = [&](int c) {
        return len2(node_x(c) - x, node_y(c) - y) * g_ < own_via_spacing(p, x, y, node_x(c), node_y(c));
    };
    if (cx.nodes.is_flat()) {
        const NodeRec* const nflat = cx.nodes.flat_data();
        for (int c = n; c >= 0 && steps-- > 0;) {
            const NodeRec& r = nflat[static_cast<std::size_t>(c)];
            if (r.dir == kDirVia && near(c)) return true;
            c = r.parent;
        }
        return false;
    }
    for (int c = n; c >= 0 && steps-- > 0;) {
        const NodeRec& r = cx.nodes.get_idx(static_cast<std::size_t>(c));
        if (r.dir == kDirVia && near(c)) return true;
        c = r.parent;
    }
    return false;
}

void GridRouter::mark_own_vias(Ctx& cx, int net, const std::vector<int>& path) {
    const NetPlan& p = plans_[net];
    if (p.via_spacing_disk < 0) return;
    const DiskSpans& disk = disk_of(p.via_spacing_disk);
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        if (node_l(path[k]) == node_l(path[k + 1])) continue;
        const int x = node_x(path[k]), y = node_y(path[k]);
        for (const auto& sp : disk.spans) {
            const int yy = y + sp.dy;
            if (yy < 0 || yy >= ny_) continue;
            const int x0 = std::max(0, x + sp.dx0), x1 = std::min(nx_ - 1, x + sp.dx1);
            const std::size_t row = static_cast<std::size_t>(yy) * nx_;
            for (int xx = x0; xx <= x1; ++xx) {
                if (policy_.custom_hole_bound > 0 && len2(xx - x, yy - y) * g_ >= own_via_spacing(p, xx, yy, x, y) - 1e-9)
                    continue;
                mark_own_site(cx, xx, yy, row + static_cast<std::size_t>(xx));
            }
        }
    }
}

void GridRouter::mark_net_terms(Ctx& cx, int net) {
    const NetPlan& p = plans_[net];
    clear_flag(cx, cx.marked_terms, kFlagTerm);
    clear_own_sites(cx);
    clear_flag(cx, cx.marked_necks, kFlagNeck);
    cx.marks_net = net;
    // A stolen task must see the same caches as one run on a fresh worker.
    cx.hcache_valid = false;
    cx.heur_mono_valid = false;
    cx.fheur_mono_valid = false;
    if (!cx.hterm_sq.empty()) {
        if (++cx.hterm_gen == 0) {
            std::fill(cx.hterm_sq.begin(), cx.hterm_sq.end(), 0);
            cx.hterm_gen = 1;
        }
    }
    const std::size_t hs_plane = static_cast<std::size_t>(hsx_) * hsy_;
    for (const auto& t : p.terms)
        for (int n : t) {
            set_flag(cx, cx.marked_terms, n, kFlagTerm);
            if (!cx.hterm_sq.empty()) {
                int tl, tx, ty;
                decode(n, tl, tx, ty);
                cx.hterm_sq[static_cast<std::size_t>(tl) * hs_plane +
                            static_cast<std::size_t>(ty >> kHeurShift) * hsx_ + (tx >> kHeurShift)] = cx.hterm_gen;
            }
        }
    if (p.has_neck) mark_neck_zone(cx, net);
}

// A repair can already have a live forbid generation. Give each change to its
// temporary rules a distinct search key, including the return to the outer set.
struct GridRouter::QuietForbidGuard {
    Ctx& cx;
    bool had_forbid;
    bool had_any;
    std::vector<int> added;

    QuietForbidGuard(const GridRouter& router, Ctx& context)
        : cx(context), had_forbid(cx.forbid_on), had_any(cx.forbid_any) {
        if (!had_forbid) router.begin_forbid(cx);
    }

    void bar(int nd) {
        if (cx.forbid.get_idx(static_cast<std::size_t>(nd)) == cx.forbid_gen) return;
        cx.forbid.mut_idx(static_cast<std::size_t>(nd)) = cx.forbid_gen;
        cx.forbid_any = true;
        if (had_forbid) added.push_back(nd);
    }

    void mark_change() const {
        if (had_forbid ? added.empty() && cx.quiet_via_obstacles.empty() : !cx.forbid_any) return;
        ++cx.forbid_bars;
        if (cx.ov) ++cx.ov->forbid_seq;
    }

    ~QuietForbidGuard() {
        for (int nd : added) cx.forbid.mut_idx(static_cast<std::size_t>(nd)) = 0;
        mark_change();
        cx.quiet_via_obstacles.clear();
        cx.forbid_on = had_forbid;
        cx.forbid_any = had_any;
    }
};

void GridRouter::route_net_work(Ctx& cx, int net, std::vector<Conn> seed_conns, std::vector<uint8_t> seed_pads) {
    NetState& st = state_mut(cx, net);
    const NetPlan& p = plans_[net];
    // Preserve prior copper via O(1) move so an out_of_time()/cancel interrupt mid-net never
    // leaves a previously routed net wiped empty (zero heap copy on uninterrupted runs).
    std::vector<Conn> prev_conns = std::move(st.conns);
    std::vector<int> prev_junctions = std::move(st.junctions);
    const int prev_routed = st.routed;
    st.conns.clear();
    st.junctions.clear();
    const auto& terms = p.terms;
    std::size_t np = terms.size();
    if (st.unreachable.size() != np) st.unreachable.assign(np, 0);
    st.connections = std::max(0, p.on_board - 1);  // plan item 36: between pads on the board
    st.routed = 0;
    maybe_recycle_scratch(cx);
    clear_flag(cx, cx.marked_targets, kFlagTarget);
    mark_net_terms(cx, net);
    if (p.fanout) {
        route_fanout(cx, net);
        if (out_of_time() && st.routed < prev_routed) {
            st.conns = std::move(prev_conns);
            st.junctions = std::move(prev_junctions);
            st.routed = prev_routed;
        }
        return;
    }
    if (policy_.is_kelvin_net(net)) {
        route_kelvin_net_work(cx, net);
        if (out_of_time() && st.routed < prev_routed) {
            st.conns = std::move(prev_conns);
            st.junctions = std::move(prev_junctions);
            st.routed = prev_routed;
        }
        return;
    }
    if (policy_.is_sense_tap_net(net)) {
        route_sense_tap_net_work(cx, net);
        if (out_of_time() && st.routed < prev_routed) {
            st.conns = std::move(prev_conns);
            st.junctions = std::move(prev_junctions);
            st.routed = prev_routed;
        }
        return;
    }

    // For dedicated quiet sense nets (for example "/FB"), bar hard quiet keep-away
    // envelopes around switching copper/pours for the duration of this net's searches.
    std::optional<QuietForbidGuard> quiet_guard;
    if (policy_.net_has_quiet_rules(net)) {
        const auto& qrules = policy_.quiet_rules_by_net[static_cast<std::size_t>(net)];
        bool any_hard = false;
        for (const auto& qr : qrules) {
            if (qr.hard && qr.min_clearance_um > 0.0) {
                any_hard = true;
                break;
            }
        }
        if (any_hard) {
            quiet_guard.emplace(*this, cx);
            std::vector<int> exempt;
            for (const auto& tvec : terms) exempt.insert(exempt.end(), tvec.begin(), tvec.end());
            bar_quiet_keep_away_envelopes(cx, net, qrules, exempt, quiet_guard->added, quiet_guard->had_forbid);
            quiet_guard->mark_change();
        }
    }

    // Prim order over pad positions.
    const Net& bn = b_.nets[net];
    std::vector<bool> in_tree(np, false);    // visited: in the tree, or tried and failed
    std::vector<uint8_t> connected(np, 0);  // in the tree
    std::vector<int> tree_nodes;
    TreeScanState tree_state;
    auto add_target = [&](int n) {
        NodeRec& nr = cx.nodes.mut_idx(static_cast<std::size_t>(n));
        if (nr.flags & kFlagTarget) return;
        nr.flags |= kFlagTarget;
        cx.marked_targets.push_back(n);
        tree_nodes.push_back(n);
        int tl, tx, ty;
        decode(n, tl, tx, ty);
        tree_state.box.add(Vec2{static_cast<double>(tx), static_cast<double>(ty)});
        cx.hcache_valid = false;
    };
    // Prim's distances, cached: each pad's distance to the nearest tree point so far, updated
    // as points join (the same norm() values, so the same choice as recomputing them).
    std::vector<Vec2> pad_pos(np);
    for (std::size_t k = 0; k < np; ++k) pad_pos[k] = b_.pads[bn.pads[k]].pos;
    std::vector<double> near_d(np, std::numeric_limits<double>::infinity());
    auto add_tree_pt = [&](Vec2 tp) {
        for (std::size_t k = 0; k < np; ++k) {
            if (in_tree[k]) continue;
            const double d = norm(pad_pos[k] - tp);
            if (d < near_d[k]) near_d[k] = d;
        }
    };
    // Incremental routing: a pad joined to others by existing copper connects with them all,
    // from any of the group's terminals (all held by the group's first pad).
    const bool groups = p.group.size() == np;
    auto group_terms = [&](std::size_t k) -> const std::vector<int>& {
        return groups ? terms[static_cast<std::size_t>(p.rep[k])] : terms[k];
    };
    auto join = [&](std::size_t k) {
        for (std::size_t m = 0; m < np; ++m) {
            const bool mate = m == k || (groups && p.group[k] >= 0 && p.rep[m] == p.rep[k]);
            if (!mate || connected[m]) continue;
            connected[m] = 1;
            in_tree[m] = true;
            for (int n : terms[m]) add_target(n);
            add_tree_pt(pad_pos[m]);
        }
    };
    std::size_t in_count = 0;
    // A partial seed can join a later load before its predecessor. Rebuild a
    // constrained tree from its root. Retained board copper still uses groups.
    const PinTree* tree = static_cast<std::size_t>(net) < opt_.pin_trees.size()
        ? &opt_.pin_trees[static_cast<std::size_t>(net)] : nullptr;
    if (tree && tree->order.empty()) tree = nullptr;
    if (tree && (tree->order.size() != np ||
                 std::any_of(tree->order.begin(), tree->order.end(), [np](auto k) { return k >= np; })))
        return;
    if (!tree && !seed_pads.empty()) {
        for (std::size_t k = 0; k < np; ++k)
            if (seed_pads[k] && !terms[k].empty()) {
                ++in_count;
                join(k);
            }
        auto add_conn_targets = [&](const std::vector<int>& nodes, const std::vector<int>& pvias) {
            for (int nd : nodes) add_target(nd);
            // Round-2 #11: register routing-tree targets on every electrically spanned layer
            // (`eff_span.from .. eff_span.to`) of each committed/restored partial via barrel.
            if (partial_vias_active_) {
                for (std::size_t k = 0; k + 1 < nodes.size(); ++k) {
                    if (node_l(nodes[k]) == node_l(nodes[k + 1])) continue;
                    const int ps = resolve_path_via_padstack(p, nodes, pvias, k);
                    const int pvi = p.partial_via_idx(ps);
                    if (pvi < 0) continue;
                    const LayerSpan eff = p.partial_vias[static_cast<std::size_t>(pvi)].eff_span;
                    const int vx = node_x(nodes[k]), vy = node_y(nodes[k]);
                    for (int ll = eff.from; ll <= eff.to; ++ll) add_target(static_cast<int>(idx(ll, vx, vy)));
                }
            }
        };
        for (auto& c : seed_conns) {
            if (partial_vias_active_) mark_own_partial_vias(cx, net, c.nodes, c.via_padstacks);
            else mark_own_vias(cx, net, c.nodes);
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
            add_conn_targets(c.nodes, c.via_padstacks);
            st.conns.push_back(std::move(c));
        }
    }
    if (in_count == 0) {
        std::size_t first = np;
        for (std::size_t k = 0; k < np; ++k)
            if (!group_terms(k).empty()) {
                first = k;
                break;
            }
        if (tree) {
            first = tree->order.front();
            if (group_terms(first).empty()) first = np;
        }
        if (first == np) {
            st.routed = routed_count(net, connected);
            return;
        }
        join(first);
    }
    int vias_so_far = 0;
    if (cx.via_budget >= 0) {
        for (const auto& c : st.conns)
            for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k)
                if (node_l(c.nodes[k]) != node_l(c.nodes[k + 1])) ++vias_so_far;
    }
    for (;;) {
        // Choose the next pad not yet in the tree (default: Prim's nearest-first; plan item 33
        // count 3 also measures farthest-first and DSN order).
        std::size_t best = np;
        if (tree) {
            const auto& order = tree->order;
            std::size_t i = 1;
            while (i < np && in_tree[order[i]]) ++i;
            if (i == np) break;
            best = order[i];
            // A chain can target only the preceding pad. Each star arm
            // goes to the hub. A tee joins the second load to the trunk.
            const auto parent = tree->kind == PinTree::Kind::Chain ? order[i - 1] : order.front();
            if (!connected[parent]) break;
            clear_flag(cx, cx.marked_targets, kFlagTarget);
            tree_nodes.clear();
            tree_state = {};
            if (tree->kind == PinTree::Kind::Tee && i == 2) {
                if (!connected[order[1]]) break;
                // Neither end pad can be the junction of the tee.
                for (const auto& trunk : st.conns) {
                    for (int n : trunk.nodes) {
                        const auto& a = group_terms(parent);
                        const auto& b = group_terms(order[1]);
                        if (std::find(a.begin(), a.end(), n) == a.end() &&
                            std::find(b.begin(), b.end(), n) == b.end()) add_target(n);
                    }
                }
                if (tree_nodes.empty()) break;
            } else {
                for (int n : group_terms(parent)) add_target(n);
            }
        } else if (opt_.pin_order == PinOrder::Dsn) {
            for (std::size_t k = 0; k < np; ++k) {
                if (!in_tree[k]) {
                    best = k;
                    break;
                }
            }
        } else if (opt_.pin_order == PinOrder::Farthest) {
            double bd = -1.0;
            for (std::size_t k = 0; k < np; ++k) {
                if (in_tree[k]) continue;
                if (near_d[k] > bd) {
                    bd = near_d[k];
                    best = k;
                }
            }
        } else {
            double bd = 1e300;
            for (std::size_t k = 0; k < np; ++k) {
                if (in_tree[k]) continue;
                if (near_d[k] < bd) {
                    bd = near_d[k];
                    best = k;
                }
            }
        }
        if (best == np) break;
        in_tree[best] = true;
        const std::vector<int>& src = group_terms(best);
        if (src.empty()) continue;
        if (out_of_time()) continue;  // remaining connections stay unrouted
        if (cx.ov && cx.ov->cancelled()) {
            cx.ov->aborted = true;
            continue;
        }
        // Already touching the tree (overlapping pads)?
        bool touching = false;
        for (int n : src)
            if (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagTarget) touching = true;
        std::vector<int> path;
        bool ok = touching;
        if (!ok && !st.unreachable[best]) {
            cx.route_pad = static_cast<int>(best);
            cx.note_attempt(net, cx.route_pad);
            ok = route_connection(cx, net, src, tree_nodes, path, &tree_state);
            cx.route_pad = -1;
            if (!ok && cx.clipped) cx.clip_failed = true;
            // A memory limit can exclude a legal detour. Do not mark that pad as boxed in.
            else if (!ok && !opt_.search_mem_mb && !(cx.ov && cx.ov->aborted) &&
                     detail::may_mark_unreachable(is_hard(cx), cx.forbid_on, cx.forbid_any))
                st.unreachable[best] = 1;
        }
        if (ok) {
            if (!path.empty()) {
                if (cx.via_budget >= 0) {
                    for (std::size_t k = 0; k + 1 < path.size(); ++k)
                        if (node_l(path[k]) != node_l(path[k + 1])) ++vias_so_far;
                }
                if (partial_vias_active_) mark_own_partial_vias(cx, net, path, cx.last_path_vias);
                else mark_own_vias(cx, net, path);
                st.junctions.push_back(path.back());
                st.junctions.push_back(path.front());
                for (int n : path) add_target(n);
                if (partial_vias_active_) {
                    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
                        if (node_l(path[k]) == node_l(path[k + 1])) continue;
                        const int ps = resolve_path_via_padstack(p, path, cx.last_path_vias, k);
                        const int pvi = p.partial_via_idx(ps);
                        if (pvi < 0) continue;
                        const LayerSpan eff = p.partial_vias[static_cast<std::size_t>(pvi)].eff_span;
                        const int vx = node_x(path[k]), vy = node_y(path[k]);
                        for (int ll = eff.from; ll <= eff.to; ++ll) add_target(static_cast<int>(idx(ll, vx, vy)));
                    }
                }
                std::vector<uint8_t> narrow(path.size(), 0);
                if (p.has_neck)
                    for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                Conn nc;
                nc.nodes = std::move(path);
                nc.narrow = std::move(narrow);
                if (partial_vias_active_ && cx.last_path_vias.size() == nc.nodes.size())
                    nc.via_padstacks = std::move(cx.last_path_vias);
                st.conns.push_back(std::move(nc));
            }
            join(best);
            if (cx.via_budget >= 0 && vias_so_far > cx.via_budget) break;
        } else if (cx.must_join && best < cx.must_join->size() && (*cx.must_join)[best]) {
            break;
        }
    }
    st.routed = routed_count(net, connected);
    if (out_of_time() && st.routed < prev_routed) {
        st.conns = std::move(prev_conns);
        st.junctions = std::move(prev_junctions);
        st.routed = prev_routed;
    }
}

void GridRouter::route_kelvin_net_work(Ctx& cx, int net) {
    NetState& st = state_mut(cx, net);
    const NetPlan& p = plans_[net];
    const Net& bn = b_.nets[net];
    const auto& terms = p.terms;
    const std::size_t np = terms.size();
    const auto& kinfos = policy_.kelvin_by_net[static_cast<std::size_t>(net)];
    if (kinfos.empty()) return;
    const auto& kinfo = kinfos.front();
    const int star_k = kinfo.star_pad_k;
    if (star_k < 0 || static_cast<std::size_t>(star_k) >= np || terms[static_cast<std::size_t>(star_k)].empty()) {
        st.routed = 0;
        return;
    }

    // Collect all sense pads across all Kelvin rules on this net.
    std::vector<uint8_t> is_sense(np, 0);
    for (const auto& ki : kinfos) {
        for (int sk : ki.sense_pad_ks) {
            if (sk >= 0 && static_cast<std::size_t>(sk) < np) is_sense[static_cast<std::size_t>(sk)] = 1;
        }
    }

    std::vector<uint8_t> connected(np, 0);
    std::vector<int> power_tree_nodes;
    std::vector<int> power_copper_nodes;
    auto add_target = [&](int n, std::vector<int>& dst) {
        NodeRec& nr = cx.nodes.mut_idx(static_cast<std::size_t>(n));
        if (nr.flags & kFlagTarget) return;
        nr.flags |= kFlagTarget;
        cx.marked_targets.push_back(n);
        dst.push_back(n);
        cx.hcache_valid = false;
    };

    // Phase A: route star pad + all power pads first (excluding sense pads).
    connected[static_cast<std::size_t>(star_k)] = 1;
    for (int n : terms[static_cast<std::size_t>(star_k)]) add_target(n, power_tree_nodes);

    std::vector<int> remaining_power;
    for (std::size_t k = 0; k < np; ++k) {
        if (static_cast<int>(k) == star_k || is_sense[k] || p.off(k) || terms[k].empty()) continue;
        remaining_power.push_back(static_cast<int>(k));
    }
    while (!remaining_power.empty() && !out_of_time()) {
        // Nearest-first to any connected power pad.
        std::size_t best_idx = 0;
        double best_d = 1e300;
        for (std::size_t i = 0; i < remaining_power.size(); ++i) {
            const Vec2 pos = b_.pads[static_cast<std::size_t>(bn.pads[static_cast<std::size_t>(remaining_power[i])])].pos;
            for (std::size_t m = 0; m < np; ++m) {
                if (!connected[m]) continue;
                const double d = norm(pos - b_.pads[static_cast<std::size_t>(bn.pads[m])].pos);
                if (d < best_d) {
                    best_d = d;
                    best_idx = i;
                }
            }
        }
        const std::size_t pk = static_cast<std::size_t>(remaining_power[best_idx]);
        remaining_power.erase(remaining_power.begin() + static_cast<std::ptrdiff_t>(best_idx));
        const std::vector<int>& src = terms[pk];
        bool touching = false;
        for (int n : src)
            if (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagTarget) touching = true;
        std::vector<int> path;
        bool ok = touching;
        if (!ok) {
            cx.route_pad = static_cast<int>(pk);
            cx.note_attempt(net, cx.route_pad);
            ok = route_connection(cx, net, src, power_tree_nodes, path);
            cx.route_pad = -1;
        }
        if (ok) {
            connected[pk] = 1;
            for (int n : src) {
                add_target(n, power_tree_nodes);
                power_copper_nodes.push_back(n);
            }
            if (!path.empty()) {
                if (partial_vias_active_) mark_own_partial_vias(cx, net, path, cx.last_path_vias);
                else mark_own_vias(cx, net, path);
                st.junctions.push_back(path.front());
                st.junctions.push_back(path.back());
                for (int n : path) {
                    add_target(n, power_tree_nodes);
                    power_copper_nodes.push_back(n);
                }
                std::vector<uint8_t> narrow(path.size(), 0);
                if (p.has_neck)
                    for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                Conn nc;
                nc.nodes = std::move(path);
                nc.narrow = std::move(narrow);
                if (partial_vias_active_ && cx.last_path_vias.size() == nc.nodes.size())
                    nc.via_padstacks = std::move(cx.last_path_vias);
                st.conns.push_back(std::move(nc));
            }
        }
    }

    // Phase B: route each sense pad strictly to the star pad terminals on star_layer_mask,
    // barring all power-branch copper outside the star pad so sense copper cannot T-junction
    // onto the power branch.
    for (const auto& ki : kinfos) {
        const int sk_star = ki.star_pad_k;
        if (sk_star < 0 || static_cast<std::size_t>(sk_star) >= np) continue;
        std::vector<int> star_only;
        for (int n : terms[static_cast<std::size_t>(sk_star)]) {
            const int l = node_l(n);
            if (ki.star_layer_mask == 0 || (l < 64 && (ki.star_layer_mask & (uint64_t{1} << l)) != 0))
                star_only.push_back(n);
        }
        if (star_only.empty()) star_only = terms[static_cast<std::size_t>(sk_star)];
        if (star_only.empty()) continue;

        auto in_star_pad = [&](int l, int x, int y) -> bool {
            if (ki.star_layer_mask != 0 && (l >= 64 || (ki.star_layer_mask & (uint64_t{1} << l)) == 0)) return false;
            return point_in_shape(center(x, y), ki.star_shape_board);
        };

        // Mark ONLY star_only as kFlagTarget for sense routing.
        clear_flag(cx, cx.marked_targets, kFlagTarget);
        std::vector<int> star_targets;
        for (int n : star_only) add_target(n, star_targets);

        // Bar power-branch copper + clearance buffer outside the star pad.
        const bool had_forbid = cx.forbid_on;
        const bool had_forbid_any = cx.forbid_any;
        std::vector<int> temp_barred;
        if (!had_forbid) begin_forbid(cx);
        const int bar_r = std::max(1, detail::ceil_to_cell((p.w + p.c) / g_));
        auto bar_node_if_outside = [&](int l, int x, int y) {
            if (x < 0 || x >= nx_ || y < 0 || y >= ny_ || l < 0 || l >= nl_) return;
            if (in_star_pad(l, x, y)) return;
            const int nd = static_cast<int>(idx(l, x, y));
            if (std::find(star_only.begin(), star_only.end(), nd) != star_only.end()) return;
            if (cx.forbid.get_idx(static_cast<std::size_t>(nd)) != cx.forbid_gen) {
                cx.forbid.mut_idx(static_cast<std::size_t>(nd)) = cx.forbid_gen;
                cx.forbid_any = true;
                if (had_forbid) temp_barred.push_back(nd);
            }
        };
        for (int pn : power_copper_nodes) {
            int pl, px, py;
            decode(pn, pl, px, py);
            if (in_star_pad(pl, px, py)) continue;
            for (int dy = -bar_r; dy <= bar_r; ++dy) {
                for (int dx = -bar_r; dx <= bar_r; ++dx) {
                    if (dx * dx + dy * dy <= bar_r * bar_r + 1) bar_node_if_outside(pl, px + dx, py + dy);
                }
            }
        }
        // Also bar power pad copper directly.
        for (int pki : ki.power_pad_ks) {
            if (pki < 0 || static_cast<std::size_t>(pki) >= np) continue;
            for (int pn : terms[static_cast<std::size_t>(pki)]) {
                int pl, px, py;
                decode(pn, pl, px, py);
                for (int dy = -bar_r; dy <= bar_r; ++dy) {
                    for (int dx = -bar_r; dx <= bar_r; ++dx) {
                        if (dx * dx + dy * dy <= bar_r * bar_r + 1) bar_node_if_outside(pl, px + dx, py + dy);
                    }
                }
            }
        }

        for (int sk : ki.sense_pad_ks) {
            if (sk < 0 || static_cast<std::size_t>(sk) >= np || out_of_time()) continue;
            const std::vector<int>& src = terms[static_cast<std::size_t>(sk)];
            if (src.empty()) continue;
            std::vector<int> path;
            cx.route_pad = sk;
            cx.note_attempt(net, cx.route_pad);
            const bool ok = route_connection(cx, net, src, star_targets, path);
            cx.route_pad = -1;
            if (ok) {
                connected[static_cast<std::size_t>(sk)] = 1;
                if (!path.empty()) {
                    if (partial_vias_active_) mark_own_partial_vias(cx, net, path, cx.last_path_vias);
                    else mark_own_vias(cx, net, path);
                    st.junctions.push_back(path.front());
                    st.junctions.push_back(path.back());
                    std::vector<uint8_t> narrow(path.size(), 0);
                    if (p.has_neck)
                        for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                    Conn nc;
                    nc.nodes = std::move(path);
                    nc.narrow = std::move(narrow);
                    if (partial_vias_active_ && cx.last_path_vias.size() == nc.nodes.size())
                        nc.via_padstacks = std::move(cx.last_path_vias);
                    st.conns.push_back(std::move(nc));
                }
            }
        }

        if (!had_forbid) {
            cx.forbid_on = false;
            cx.forbid_any = had_forbid_any;
        } else {
            for (int nd : temp_barred) cx.forbid.mut_idx(static_cast<std::size_t>(nd)) = 0;
        }
    }

    st.routed = routed_count(net, connected);
}

void GridRouter::bar_quiet_keep_away_envelopes(
    Ctx& cx, int net, const std::vector<detail::PolicyContext::QuietRuleResolved>& rules,
    const std::vector<int>& exempt_nodes, std::vector<int>& temp_barred, bool had_forbid) const {
    const NetPlan& p = plans_[net];
    auto is_exempt = [&](int nd) {
        return std::find(exempt_nodes.begin(), exempt_nodes.end(), nd) != exempt_nodes.end();
    };
    auto bar_node = [&](int l, int gx, int gy) {
        if (gx < 0 || gx >= nx_ || gy < 0 || gy >= ny_ || l < 0 || l >= nl_) return;
        const int nd = static_cast<int>(idx(l, gx, gy));
        if (is_exempt(nd)) return;
        if (cx.forbid.get_idx(static_cast<std::size_t>(nd)) != cx.forbid_gen) {
            cx.forbid.mut_idx(static_cast<std::size_t>(nd)) = cx.forbid_gen;
            cx.forbid_any = true;
            if (had_forbid) temp_barred.push_back(nd);
        }
    };

    for (const auto& qr : rules) {
        if (!qr.hard || qr.min_clearance_um <= 0.0) continue;
        const double clearance = qr.min_clearance_um + g_ * 0.85;
        const double reach = clearance + 0.5 * p.w;
        auto bar_shape = [&](const Shape& sh, int l0, int l1) {
            const int extra = qr.adjacent_layer_guard ? 1 : 0;
            const int first = qr.all_layers_projection ? 0 : std::max(0, l0 - extra);
            const int last = qr.all_layers_projection ? nl_ - 1 : std::min(nl_ - 1, l1 + extra);
            const Box bounds = sh.bbox();
            cx.quiet_via_obstacles.push_back({sh, bounds, {first, last}, clearance});
            cx.forbid_any = true;
            const Box bb = bounds.inflated(reach);
            const int gx0 = std::max(0, static_cast<int>(std::floor((bb.x0 - origin_.x) / g_)));
            const int gx1 = std::min(nx_ - 1, static_cast<int>(std::ceil((bb.x1 - origin_.x) / g_)));
            const int gy0 = std::max(0, static_cast<int>(std::floor((bb.y0 - origin_.y) / g_)));
            const int gy1 = std::min(ny_ - 1, static_cast<int>(std::ceil((bb.y1 - origin_.y) / g_)));
            if (gx0 > gx1 || gy0 > gy1) return;
            for (int l = first; l <= last; ++l) {
                for (int gy = gy0; gy <= gy1; ++gy) {
                    for (int gx = gx0; gx <= gx1; ++gx) {
                        if (dist_point_shape(center(gx, gy), sh) <= reach) bar_node(l, gx, gy);
                    }
                }
            }
        };

        for (const auto& ss : qr.static_shapes) {
            bar_shape(ss.shape, ss.from_layer, ss.to_layer);
        }
        for (int agg : qr.aggressor_nets) {
            if (agg < 0 || static_cast<std::size_t>(agg) >= plans_.size()) continue;
            const NetState& ost = state_of(cx, agg);
            const NetPlan& ap = plans_[static_cast<std::size_t>(agg)];
            for (const auto& c : ost.conns) {
                const std::size_t sz = c.nodes.size();
                for (std::size_t k = 0; k < sz; ++k) {
                    int l0, x0, y0;
                    decode(c.nodes[k], l0, x0, y0);
                    if (k + 1 < sz) {
                        int l1, x1, y1;
                        decode(c.nodes[k + 1], l1, x1, y1);
                        if (l1 != l0) {
                            const int ps = partial_vias_active_
                                               ? resolve_path_via_padstack(ap, c.nodes, c.via_padstacks, k)
                                               : ap.via;
                            if (ps < 0 || static_cast<std::size_t>(ps) >= b_.vias.size()) continue;
                            const auto& via = b_.vias[ps];
                            const auto span = effective_via_span(b_, via);
                            bar_shape(Shape::circle(center(x0, y0), 0.5 * via.diameter), span.from, span.to);
                        } else {
                            bar_shape(Shape::capsule(center(x0, y0), center(x1, y1), 0.5 * ap.w), l0, l0);
                        }
                    } else if (sz == 1) {
                        bar_shape(Shape::circle(center(x0, y0), 0.5 * ap.w), l0, l0);
                    }
                }
            }
        }
    }
}

// Follow kept copper from the sense pad. A load wire can belong to the
// same group, but the search must stop where the two branches meet at a tap.
template <class AtTap, class Protect>
static void protect_sense_branch(const Board& board, const detail::ExistingCopper& existing,
                                 const std::vector<FixedVia>& vias, int group, const Pad& sense,
                                 AtTap at_tap, Protect protect) {
    struct Piece {
        LayerSpan span;
        Shape shape;
        bool seen = false;
    };
    std::vector<Piece> pieces;
    std::vector<Box> boxes;
    for (std::size_t i = 0; i < existing.segs.size(); ++i) {
        if (existing.seg_group[i] != group) continue;
        const auto& seg = existing.segs[i];
        pieces.push_back({{seg.layer, seg.layer}, Shape::capsule(seg.a, seg.b, 0.5 * seg.width)});
    }
    const int layers = static_cast<int>(board.layers.size());
    for (std::size_t i = 0; i < vias.size(); ++i) {
        if (existing.via_group[i] != group) continue;
        const auto& fv = vias[i];
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
        const auto span = effective_via_span(board, fv);
        if (span.valid(layers))
            pieces.push_back({span, Shape::circle(fv.pos, 0.5 * board.vias[fv.padstack].diameter)});
    }
    for (const auto& piece : pieces) boxes.push_back(piece.shape.bbox());
    SpatialIndex index;
    index.build(boxes, 2000);
    std::vector<int> pending;
    auto follow = [&](int layer, const Shape& shape, bool from_pad) {
        index.query(shape.bbox().inflated(detail::kTouchTol), [&](int i) {
            auto& next = pieces[i];
            if (next.seen || !next.span.contains(layer) || !shapes_connect(shape, next.shape)) return;
            // An endpoint on the tap joins both branches. Do not follow it
            // onto the load side. Interior crossings elsewhere stay protected.
            if (!from_pad) {
                for (Vec2 end : {shape.a, shape.b})
                    if (at_tap(layer, end) && shapes_connect(Shape::circle(end, shape.r), next.shape))
                        return;
            }
            next.seen = true;
            pending.push_back(i);
        });
    };
    for (const auto& cs : sense.copper)
        for (int l = 0; l < layers; ++l)
            if (cs.layer < 0 || cs.layer == l) follow(l, cs.shape, true);
    while (!pending.empty()) {
        const auto& cur = pieces[pending.back()];
        pending.pop_back();
        for (int l = cur.span.from; l <= cur.span.to; ++l) {
            protect(l, cur.shape);
            follow(l, cur.shape, false);
        }
    }
}

void GridRouter::route_sense_tap_net_work(Ctx& cx, int net) {
    NetState& st = state_mut(cx, net);
    const NetPlan& p = plans_[net];
    const Net& bn = b_.nets[net];
    const auto& terms = p.terms;
    const std::size_t np = terms.size();
    const auto& sinfos = policy_.sense_tap_by_net[static_cast<std::size_t>(net)];
    if (sinfos.empty()) return;

    // Collect all sense pads across all sense-tap contracts on this net.
    std::vector<uint8_t> is_sense(np, 0);
    for (const auto& si : sinfos) {
        if (si.sense_pad_k >= 0 && static_cast<std::size_t>(si.sense_pad_k) < np) {
            is_sense[static_cast<std::size_t>(si.sense_pad_k)] = 1;
        }
    }

    std::vector<uint8_t> connected(np, 0);
    std::vector<int> power_tree_nodes;
    std::vector<int> power_copper_nodes;
    auto add_target = [&](int n, std::vector<int>& dst) {
        NodeRec& nr = cx.nodes.mut_idx(static_cast<std::size_t>(n));
        if (nr.flags & kFlagTarget) return;
        nr.flags |= kFlagTarget;
        cx.marked_targets.push_back(n);
        dst.push_back(n);
        cx.hcache_valid = false;
    };

    // Phase A: route all non-sense power/load pads first, rooted at an allowed tap pad if available.
    int root_k = -1;
    for (const auto& si : sinfos) {
        for (int ak : si.allowed_pad_ks) {
            if (ak >= 0 && static_cast<std::size_t>(ak) < np && !is_sense[static_cast<std::size_t>(ak)] &&
                !terms[static_cast<std::size_t>(ak)].empty()) {
                root_k = ak;
                break;
            }
        }
        if (root_k >= 0) break;
    }
    if (root_k < 0) {
        for (std::size_t k = 0; k < np; ++k) {
            if (!is_sense[k] && !p.off(k) && !terms[k].empty()) {
                root_k = static_cast<int>(k);
                break;
            }
        }
    }
    if (root_k < 0) {
        st.routed = 0;
        return;
    }

    // A group representative can also contain terminals on distant pads and tracks.
    // Use the physical pad footprint to select local terminals.
    auto pad_distance = [&](std::size_t k, int l, Vec2 pt) {
        const Pad& pad = b_.pads[static_cast<std::size_t>(bn.pads[k])];
        double distance = std::numeric_limits<double>::infinity();
        for (const auto& cs : pad.copper)
            if (cs.layer < 0 || cs.layer == l) distance = std::min(distance, dist_point_shape(pt, cs.shape));
        return distance;
    };
    auto on_pad = [&](std::size_t k, int n) {
        int l, x, y;
        decode(n, l, x, y);
        return pad_distance(k, l, center(x, y)) <= 1e-6;
    };

    auto visit_shape = [&](const Shape& shape, auto visit) {
        const double reach = 0.5 * p.w + p.c + g_;
        const Box bb = shape.bbox().inflated(reach);
        const int x0 = std::max(0, to_cx(bb.x0)), x1 = std::min(nx_ - 1, to_cx(bb.x1));
        const int y0 = std::max(0, to_cy(bb.y0)), y1 = std::min(ny_ - 1, to_cy(bb.y1));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const double d = dist_point_shape(center(x, y), shape);
                if (d <= reach) visit(x, y, d);
            }
        }
    };
    auto group_of = [&](int k) { return p.group.size() == np ? p.group[k] : -1; };
    auto in_window = [&](const auto& si, int l, Vec2 pos, double margin) {
        for (int ak : si.allowed_pad_ks)
            if (pad_distance(ak, l, pos) <= margin) return true;
        return false;
    };

    // A representative can contain sense copper in any group, including one
    // that is still waiting for its first connection to the load tree.
    std::vector<uint8_t> sense_group(np, 0);
    for (const auto& si : sinfos)
        if (group_of(si.sense_pad_k) >= 0) sense_group[p.rep[si.sense_pad_k]] = 1;
    auto mixed = [&](int k) { return group_of(k) >= 0 && sense_group[p.rep[k]]; };
    auto connect_power = [&](int pk) {
        const bool local_only = mixed(pk);
        auto add_pad = [&](int k) {
            connected[k] = 1;
            for (int n : terms[k]) {
                if (local_only && !on_pad(k, n)) continue;
                add_target(n, power_tree_nodes);
                if (pk != root_k) power_copper_nodes.push_back(n);
            }
        };
        add_pad(pk);
        if (!local_only) return;
        for (std::size_t k = 0; k < np; ++k)
            if (!is_sense[k] && !connected[k] && p.group[k] == p.group[pk]) add_pad(static_cast<int>(k));
    };
    connect_power(root_k);
    std::vector<int> remaining_power;
    for (std::size_t k = 0; k < np; ++k)
        if (!connected[k] && !is_sense[k] && !p.off(k) && !terms[k].empty())
            remaining_power.push_back(static_cast<int>(k));

    // Same-net copper is normally passable. Protect the sense side during
    // load searches, then restore the caller's restrictions before Phase B.
    std::optional<QuietForbidGuard> load_guard;
    if (!remaining_power.empty()) {
        load_guard.emplace(*this, cx);
        for (const auto& si : sinfos) {
            const int sk = si.sense_pad_k;
            auto protect = [&](int layer, const Shape& shape) {
                visit_shape(shape, [&](int x, int y, double) {
                    if (!in_window(si, layer, center(x, y), si.tap_radius_um))
                        load_guard->bar(static_cast<int>(idx(layer, x, y)));
                });
            };
            for (const auto& cs : b_.pads[bn.pads[sk]].copper)
                for (int l = 0; l < nl_; ++l)
                    if (cs.layer < 0 || cs.layer == l) protect(l, cs.shape);

            const int group = group_of(sk);
            if (group < 0) continue;
            auto at_tap = [&](int layer, Vec2 pos) { return in_window(si, layer, pos, 0.0); };
            protect_sense_branch(b_, existing_, existing_vias_, group, b_.pads[bn.pads[sk]], at_tap, protect);
        }
        load_guard->mark_change();
    }
    while (!remaining_power.empty() && !out_of_time()) {
        std::size_t best_idx = 0;
        double best_d = 1e300;
        for (std::size_t i = 0; i < remaining_power.size(); ++i) {
            const Vec2 pos =
                b_.pads[static_cast<std::size_t>(bn.pads[static_cast<std::size_t>(remaining_power[i])])].pos;
            for (std::size_t m = 0; m < np; ++m) {
                if (!connected[m]) continue;
                const double d = norm(pos - b_.pads[static_cast<std::size_t>(bn.pads[m])].pos);
                if (d < best_d) {
                    best_d = d;
                    best_idx = i;
                }
            }
        }
        const int pk = remaining_power[best_idx];
        remaining_power.erase(remaining_power.begin() + static_cast<std::ptrdiff_t>(best_idx));
        if (connected[pk]) continue;
        std::vector<int> local;
        if (mixed(pk))
            for (int n : terms[pk])
                if (on_pad(pk, n)) local.push_back(n);
        const auto& src = mixed(pk) ? local : terms[pk];
        if (src.empty()) continue;
        bool touching = false;
        for (int n : src)
            if (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagTarget) touching = true;
        std::vector<int> path;
        bool ok = touching;
        if (!ok) {
            cx.route_pad = pk;
            cx.note_attempt(net, cx.route_pad);
            ok = route_connection(cx, net, src, power_tree_nodes, path);
            cx.route_pad = -1;
        }
        if (ok) {
            connect_power(pk);
            if (!path.empty()) {
                if (partial_vias_active_) mark_own_partial_vias(cx, net, path, cx.last_path_vias);
                else mark_own_vias(cx, net, path);
                st.junctions.push_back(path.front());
                st.junctions.push_back(path.back());
                for (int n : path) {
                    add_target(n, power_tree_nodes);
                    power_copper_nodes.push_back(n);
                }
                std::vector<uint8_t> narrow(path.size(), 0);
                if (p.has_neck)
                    for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                Conn nc;
                nc.nodes = std::move(path);
                nc.narrow = std::move(narrow);
                if (partial_vias_active_ && cx.last_path_vias.size() == nc.nodes.size())
                    nc.via_padstacks = std::move(cx.last_path_vias);
                st.conns.push_back(std::move(nc));
            }
        }
    }
    load_guard.reset();

    // Phase B: route each sense_pin strictly to its allowed_tap_pads while barring
    // forbidden load pads, main load-branch copper outside allowed_tap_pads, and
    // any hard quiet_keep_away envelopes around switching copper/pours.
    for (const auto& si : sinfos) {
        const int sk = si.sense_pad_k;
        if (sk < 0 || static_cast<std::size_t>(sk) >= np || out_of_time()) continue;
        const int group = group_of(sk);
        if (group >= 0 && std::any_of(si.allowed_pad_ks.begin(), si.allowed_pad_ks.end(),
                                     [&](int ak) { return p.group[ak] == group; })) {
            // The kept branch already reaches its tap. Do not duplicate the trace.
            continue;
        }
        // Only a group exclusive to the sense pad can supply extra start cells.
        bool stub = group >= 0 && !existing_.group_pour[group];
        for (std::size_t k = 0; stub && k < np; ++k)
            if (static_cast<int>(k) != sk && p.group[k] == group) stub = false;
        std::vector<int> src;
        for (int n : terms[sk])
            if (stub || on_pad(sk, n)) src.push_back(n);
        if (src.empty()) continue;

        std::vector<int> allowed_targets;
        clear_flag(cx, cx.marked_targets, kFlagTarget);
        std::vector<uint8_t> is_allowed_pad(np, 0);
        for (int ak : si.allowed_pad_ks) {
            if (ak < 0 || static_cast<std::size_t>(ak) >= np) continue;
            is_allowed_pad[static_cast<std::size_t>(ak)] = 1;
            for (int n : terms[ak])
                if (on_pad(ak, n)) add_target(n, allowed_targets);
        }
        if (allowed_targets.empty()) continue;

        auto in_tap_window = [&](int l, int gx, int gy, double margin) {
            return in_window(si, l, center(gx, gy), margin);
        };

        std::vector<int> exempt_nodes = allowed_targets;
        exempt_nodes.insert(exempt_nodes.end(), src.begin(), src.end());

        QuietForbidGuard guard(*this, cx);

        const int bar_r = std::max(1, detail::ceil_to_cell((p.w + p.c) / g_));
        auto bar_outside_allowed = [&](int l, int gx, int gy, bool halo) {
            if (gx < 0 || gx >= nx_ || gy < 0 || gy >= ny_ || l < 0 || l >= nl_) return;
            // Inside the tap radius, keep the actual load cells barred but leave
            // room for a sense trace to exit the opposite side of a small pad.
            if (in_tap_window(l, gx, gy, halo ? si.tap_radius_um : 0.0)) return;
            const int nd = static_cast<int>(idx(l, gx, gy));
            if (std::find(exempt_nodes.begin(), exempt_nodes.end(), nd) != exempt_nodes.end()) return;
            guard.bar(nd);
        };

        // Bar main power-branch copper outside allowed_tap_pads.
        for (int pn : power_copper_nodes) {
            int pl, px, py;
            decode(pn, pl, px, py);
            if (in_tap_window(pl, px, py, 0.0)) continue;
            for (int dy = -bar_r; dy <= bar_r; ++dy) {
                for (int dx = -bar_r; dx <= bar_r; ++dx) {
                    if (dx * dx + dy * dy <= bar_r * bar_r + 1)
                        bar_outside_allowed(pl, px + dx, py + dy, dx != 0 || dy != 0);
                }
            }
        }
        auto bar_shape = [&](int layer, const Shape& shape, bool load_copper) {
            visit_shape(shape, [&](int x, int y, double d) {
                bar_outside_allowed(layer, x, y, load_copper && d > 0.0);
            });
        };
        // Use the physical pad shapes here. A representative can include the tap pad.
        for (std::size_t k = 0; k < np; ++k) {
            if (static_cast<int>(k) == sk || is_allowed_pad[k]) continue;
            for (const auto& cs : b_.pads[bn.pads[k]].copper)
                for (int l = 0; l < nl_; ++l)
                    if (cs.layer < 0 || cs.layer == l) bar_shape(l, cs.shape, false);
        }
        auto bar_via = [&](const FixedVia& fv) {
            if (fv.net != net || fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b_.vias.size()) return;
            const auto span = effective_via_span(b_, fv);
            if (!span.valid(nl_)) return;
            const Shape disk = Shape::circle(fv.pos, 0.5 * b_.vias[fv.padstack].diameter);
            for (int l = span.from; l <= span.to; ++l) bar_shape(l, disk, true);
        };
        // Group indices refer to the original segments and vias, before removals.
        // The escape planner appends its copper after the kept part of the board.
        if (stub) {
            for (std::size_t i = 0; i < existing_.segs.size(); ++i) {
                const auto& seg = existing_.segs[i];
                if (seg.net == net && existing_.seg_removed[i] == detail::Removal::Kept &&
                    existing_.seg_group[i] != group)
                    bar_shape(seg.layer, Shape::capsule(seg.a, seg.b, 0.5 * seg.width), true);
            }
            for (std::size_t i = 0; i < existing_vias_.size(); ++i)
                if (existing_.via_removed[i] == detail::Removal::Kept && existing_.via_group[i] != group)
                    bar_via(existing_vias_[i]);
        }
        for (std::size_t i = stub ? base_wires_ : 0; i < work_.fixed_wires.size(); ++i) {
            const auto& fw = work_.fixed_wires[i];
            if (fw.net != net) continue;
            for (std::size_t k = 1; k < fw.pts.size(); ++k)
                bar_shape(fw.layer, Shape::capsule(fw.pts[k - 1], fw.pts[k], 0.5 * fw.width), true);
        }
        for (std::size_t i = stub ? base_vias_ : 0; i < work_.fixed_vias.size(); ++i)
            bar_via(work_.fixed_vias[i]);
        for (const auto& ko : b_.keepouts) {
            if (ko.kind != Keepout::Kind::All || ko.allowed_net != net) continue;
            for (int l = 0; l < nl_; ++l)
                if (ko.layer < 0 || ko.layer == l) bar_shape(l, ko.shape, true);
        }
        for (const auto& pl : b_.planes) {
            if (pl.net != net || pl.outline.size() < 3) continue;
            Shape copper = Shape::polygon(pl.outline);
            for (const auto& win : pl.windows)
                if (win.size() >= 3) copper.holes.push_back(Shape::polygon(win));
            bar_shape(pl.layer, copper, true);
        }

        // Bar hard quiet_keep_away envelopes around switching copper and pours.
        if (!si.quiet_rules.empty()) {
            bar_quiet_keep_away_envelopes(cx, net, si.quiet_rules, exempt_nodes, guard.added, guard.had_forbid);
        }
        guard.mark_change();

        std::vector<int> path;
        cx.route_pad = sk;
        cx.note_attempt(net, cx.route_pad);
        const bool ok = route_connection(cx, net, src, allowed_targets, path);
        cx.route_pad = -1;
        if (ok) {
            connected[static_cast<std::size_t>(sk)] = 1;
            if (!path.empty()) {
                if (partial_vias_active_) mark_own_partial_vias(cx, net, path, cx.last_path_vias);
                else mark_own_vias(cx, net, path);
                st.junctions.push_back(path.front());
                st.junctions.push_back(path.back());
                std::vector<uint8_t> narrow(path.size(), 0);
                if (p.has_neck)
                    for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                Conn nc;
                nc.nodes = std::move(path);
                nc.narrow = std::move(narrow);
                if (partial_vias_active_ && cx.last_path_vias.size() == nc.nodes.size())
                    nc.via_padstacks = std::move(cx.last_path_vias);
                st.conns.push_back(std::move(nc));
            }
        }
    }

    st.routed = routed_count(net, connected);
}

void GridRouter::route_fanout(Ctx& cx, int net) {
    NetState& st = state_mut(cx, net);
    const NetPlan& p = plans_[net];
    st.connections = p.fanout_count;
    st.routed = p.existing + p.pad_via_fanout_count;  // pads existing copper or pad via arrays already take to the pour
    const double base_reach_um = p.planned_plane ? std::max(opt_.plane_fanout_um, 1500.0) : opt_.plane_fanout_um;
    const int reach = std::max(4, detail::ceil_to_cell(base_reach_um / g_));
    double via_r = p.via >= 0 ? b_.vias[p.via].diameter / 2 : 0;
    if (partial_vias_active_ && via_r <= 0.0 && !p.partial_vias.empty()) {
        via_r = p.partial_vias.front().diameter * 0.5;
        for (const auto& pv : p.partial_vias) via_r = std::min(via_r, pv.diameter * 0.5);
    }
    const double inset = via_r + p.c + sx_;
    const int dru_net = (policy_.dru_active && policy_.dru && net >= 0 && net < policy_.nn)
                            ? policy_.board_to_dru_net[static_cast<std::size_t>(net)]
                            : -1;
    auto pour_blocked = [&](Vec2 c, int layer, double margin) -> bool {
        if (!policy_.dru_active || !policy_.dru || layer < 0 || layer >= policy_.nl) return false;
        const int dl = policy_.board_to_dru_layer[static_cast<std::size_t>(layer)];
        if (dl < 0) return false;
        return policy_.dru->is_pour_blocked_at(Vec2{c.x, -c.y}, margin, dl, dru_net);
    };
    auto far_inside = [&](Vec2 c, const std::vector<Vec2>& poly, double margin) {
        for (std::size_t i = 0; i < poly.size(); ++i)
            if (dist_point_shape(c, Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0)) < margin) return false;
        return true;
    };
    uint32_t plane_mask = 0;
    for (const auto& pl : b_.planes)
        if (pl.net == net && pl.layer < 32) plane_mask |= 1u << pl.layer;
    const Net& bn = b_.nets[net];

    // Legacy --skip-net DSN pour fanout path (unchanged for zero regression).
    if (!p.planned_plane) {
        for (std::size_t k = 0; k < p.terms.size(); ++k) {
            if (!p.fanout_pad[k] || p.terms[k].empty() || out_of_time()) continue;
            if (cx.ov && cx.ov->cancelled()) {
                cx.ov->aborted = true;
                continue;
            }
            if (k < p.fanout_existing.size() && p.fanout_existing[k]) continue;
            if (k < p.fanout_pad_via.size() && p.fanout_pad_via[k]) continue;
            if (!is_hard(cx) && st.unreachable[k]) continue;
            const Pad& pad = b_.pads[bn.pads[k]];
            auto near_pad = [&](Vec2 c) {
                for (const auto& cs : pad.copper)
                    if (dist_point_shape(c, cs.shape) <= opt_.plane_fanout_um) return true;
                return false;
            };
            Box pb;
            for (int t : p.terms[k]) pb.add(Vec2{static_cast<double>(node_x(t)), static_cast<double>(node_y(t))});
            int x0 = std::max(0, static_cast<int>(pb.x0) - reach), x1 = std::min(nx_ - 1, static_cast<int>(pb.x1) + reach);
            int y0 = std::max(0, static_cast<int>(pb.y0) - reach), y1 = std::min(ny_ - 1, static_cast<int>(pb.y1) + reach);
            clear_flag(cx, cx.marked_goals, kFlagGoal);
            int goals = 0;
            cx.goal_hash = 0;
            for (const auto& pl : b_.planes) {
                if (pl.net != net) continue;
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        Vec2 c = center(x, y);
                        if (!near_pad(c) || !point_in_polygon(c, pl.outline) || !far_inside(c, pl.outline, inset)) continue;
                        bool in_hole = false;
                        for (const auto& w : pl.windows)
                            if (point_in_polygon(c, w) || !far_inside(c, w, inset)) in_hole = true;
                        if (in_hole || pour_blocked(c, pl.layer, inset)) continue;
                        const std::size_t gn = idx(pl.layer, x, y);
                        NodeRec& gr = cx.nodes.mut(pl.layer, x, y);
                        if (!(gr.flags & kFlagGoal)) {
                            gr.flags |= kFlagGoal;
                            cx.marked_goals.push_back(static_cast<int>(gn));
                            cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(gn));
                        }
                        ++goals;
                    }
            }
            std::vector<int> path;
            bool ok = false;
            Box all{static_cast<double>(x0), static_cast<double>(y0), static_cast<double>(x1), static_cast<double>(y1)};
            cx.no_track_layers = plane_mask;
            if (goals > 0) cx.note_attempt(net, static_cast<int>(k));
            for (int attempt = 0; goals > 0 && attempt < 32; ++attempt) {
                if (!search(cx, net, p.terms[k], all, x0, y0, x1, y1, path)) break;
                if (partial_vias_active_) {
                    if (!reject_bad_partial_via(cx, net, path)) { ok = true; break; }
                    continue;
                }
                int bad = bad_via_in_path(net, path);
                if (bad < 0) {
                    ok = true;
                    break;
                }
                mark_own_site(cx, static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad));
            }
            cx.no_track_layers = 0;
            if (!ok) {
                if (cx.clipped) cx.clip_failed = true;
                else if (!opt_.search_mem_mb && !(cx.ov && cx.ov->aborted) &&
                         detail::may_mark_unreachable(is_hard(cx), cx.forbid_on, cx.forbid_any))
                    st.unreachable[k] = 1;
                continue;
            }
            ++st.routed;
            if (partial_vias_active_) mark_own_partial_vias(cx, net, path, cx.last_path_vias);
            else mark_own_vias(cx, net, path);
            st.junctions.push_back(path.front());
            st.junctions.push_back(path.back());
            std::vector<uint8_t> narrow(path.size(), 0);
            if (p.has_neck)
                for (std::size_t q = 0; q < path.size(); ++q) narrow[q] = in_neck(cx, path[q]) ? 1 : 0;
            Conn fc;
            fc.nodes = std::move(path);
            fc.narrow = std::move(narrow);
            if (partial_vias_active_ && cx.last_path_vias.size() == fc.nodes.size())
                fc.via_padstacks = std::move(cx.last_path_vias);
            st.conns.push_back(std::move(fc));
        }
        return;
    }

    // Planned power-plane fanout: supports off-layer stubs/vias, outside split-plane / local-pour
    // routing, existing stitching vias, and 3-level hierarchical leader/follower --plane-share R.
    struct TapSite {
        int layer = 0;
        int gx = 0;
        int gy = 0;
        Vec2 pos;
    };
    std::vector<TapSite> shared_taps;
    const double share_r = std::max(0.0, opt_.plane_share_um);

    // Seed existing fixed/locked stitching vias of this net inside any of its planned zones as
    // valid shared plane taps (Level-2 anchors when --plane-share R > 0).
    if (share_r > 0.0) {
        for (const FixedVia& fv : b_.fixed_vias) {
            if (fv.net != net || fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b_.vias.size()) continue;
            const LayerSpan span = effective_via_span(b_, fv);
            if (!span.valid(nl_)) continue;
            bool hits_zone = false;
            for (const auto& pl : b_.planes) {
                if (pl.net != net) continue;
                if (!span.contains(pl.layer)) continue;
                if (point_in_polygon(fv.pos, pl.outline) && !pour_blocked(fv.pos, pl.layer, via_r)) {
                    hits_zone = true;
                    break;
                }
            }
            if (!hits_zone) continue;
            const int vx = std::clamp(to_cx(fv.pos.x), 0, nx_ - 1);
            const int vy = std::clamp(to_cy(fv.pos.y), 0, ny_ - 1);
            const Vec2 vc = center(vx, vy);
            for (int l = span.from; l <= span.to; ++l) {
                if (l >= 0 && l < 32 && (plane_mask & (1u << l))) continue;
                if (exact_ok(cx, net, l, vc, vc, p.w)) {
                    shared_taps.push_back({l, vx, vy, vc});
                }
            }
        }
    }

    struct FanoutPadItem {
        std::size_t k = 0;
        int pad_layer = 0;
        Vec2 pos;
        bool mandatory_leader = false;
        bool exclusive_leader = false;
        bool is_leader = true;
    };

    // Per-pad current protection for --plane-share: small high-current pads must not be demoted to
    // followers sharing another pad's single via and narrow stub (Thread #4).
    std::map<int, std::vector<EffectiveThermalDemand>> pad_cur_demands;
    KiCadStackup eff_stackup;
    const bool check_pad_current = (share_r > 0.0 && !raw_opt_.net_currents.empty());
    if (check_pad_current) {
        ReconciledNetDemands rd = reconcile_net_current_demands(b_, net, raw_opt_);
        for (auto& [pi, dlist] : rd.pad_demands) {
            pad_cur_demands.emplace(pi, std::move(dlist));
        }
        if (!pad_cur_demands.empty()) eff_stackup = build_effective_stackup(b_, raw_opt_);
    }

    auto pad_needs_dedicated_via = [&](int pad_idx, int pad_layer) -> bool {
        if (!check_pad_current) return false;
        auto it = pad_cur_demands.find(pad_idx);
        if (it == pad_cur_demands.end() || it->second.empty()) return false;
        const bool is_outer_pl = (pad_layer == 0 || pad_layer == nl_ - 1);
        const std::string& pl_name = b_.layers[static_cast<std::size_t>(pad_layer)].name;
        const bool has_via = (p.via >= 0 && static_cast<std::size_t>(p.via) < b_.vias.size());
        ViaBarrelSpec vspec;
        if (has_via) {
            const ViaPadstack& vps = b_.vias[static_cast<std::size_t>(p.via)];
            const double drill = vps.drill > 0.0 ? vps.drill : std::max(150.0, vps.diameter * 0.5);
            const std::string& to_l = (pl_name != b_.layers.back().name) ? b_.layers.back().name : b_.layers.front().name;
            vspec = make_via_barrel_spec(eff_stackup, pl_name, to_l, drill, kDefaultViaPlatingUm);
        }
        for (const auto& dem : it->second) {
            if (dem.current_a >= 1.0) return true;
            CurrentSizingConfig cfg;
            cfg.delta_t_c = dem.temp_rise_c;
            cfg.ambient_temp_c = dem.ambient_temp_c;
            const TraceSizingResult tsr = required_width_for_layer_um(dem.current_a, eff_stackup, pl_name, is_outer_pl, cfg);
            if (!tsr.resolved || tsr.width_um > p.w + 1e-6) return true;
            if (has_via) {
                const ViaCountResult vcr = required_via_count(2.0 * dem.current_a, vspec, cfg, 0.85);
                if (!vcr.resolved || vcr.required_vias >= 2) return true;
            }
        }
        return false;
    };

    std::vector<FanoutPadItem> items;
    for (std::size_t k = 0; k < p.terms.size(); ++k) {
        if (!p.fanout_pad[k] || p.terms[k].empty()) continue;
        if (k < p.fanout_existing.size() && p.fanout_existing[k]) continue;
        if (k < p.fanout_pad_via.size() && p.fanout_pad_via[k]) continue;
        if (!is_hard(cx) && st.unreachable[k]) continue;
        const int pad_idx = bn.pads[k];
        const Pad& pad = b_.pads[pad_idx];
        const int pl = node_l(p.terms[k].front());
        Box cbb;
        for (const auto& cs : pad.copper) cbb.add(cs.shape.bbox());
        const double area_um2 = cbb.empty() ? 0.0 : (cbb.x1 - cbb.x0) * (cbb.y1 - cbb.y0);
        const bool outside = (k < p.fanout_outside.size() && p.fanout_outside[k] != 0);
        const bool high_cur = pad_needs_dedicated_via(pad_idx, pl);
        // P1-6: --plane-solid-nets controls KiCad zone pad-connection style ONLY; small non-high-current
        // pads still share plane vias under --plane-share while high-current / thermal / outside pads
        // remain Level-1 mandatory leaders.
        const bool mandatory = (area_um2 >= 2.0e6) || outside || high_cur;
        items.push_back({k, pl, pad.pos, mandatory, high_cur, true});
    }

    // Hierarchical 3-level leader/follower ordering when --plane-share R > 0:
    //   Level 1: mandatory leaders (solid-connect / high-current / outside pads) -> dedicated vias
    //   Level 2: primary leaders spaced >= 2.4 * R from existing taps and prior leaders -> dedicated vias
    //   Level 3: followers within <= R of a leader or existing tap -> join leader via if cheaper, else drop via
    std::vector<FanoutPadItem> ordered;
    if (share_r > 0.0 && !items.empty()) {
        std::sort(items.begin(), items.end(), [](const FanoutPadItem& a, const FanoutPadItem& b) {
            if (a.pad_layer != b.pad_layer) return a.pad_layer < b.pad_layer;
            const long long ax = std::llround(a.pos.x * 1e3), bx = std::llround(b.pos.x * 1e3);
            if (ax != bx) return ax < bx;
            const long long ay = std::llround(a.pos.y * 1e3), by = std::llround(b.pos.y * 1e3);
            if (ay != by) return ay < by;
            return a.k < b.k;
        });

        const double leader_sep = 2.4 * share_r;
        std::vector<std::pair<int, Vec2>> anchors;  // (layer, pos) of existing taps + chosen leaders
        for (const auto& stp : shared_taps) anchors.push_back({stp.layer, stp.pos});

        std::vector<uint8_t> role(items.size(), 0);  // 0 = undecided, 1 = leader, 2 = follower
        // Level 1: mandatory leaders
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].mandatory_leader) {
                role[i] = 1;
                if (!items[i].exclusive_leader) {
                    anchors.push_back({items[i].pad_layer, items[i].pos});
                }
            }
        }
        // Level 2: primary leaders spaced >= 2.4 * R
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (role[i] != 0) continue;
            bool far_enough = true;
            for (const auto& [al, apos] : anchors) {
                if (al == items[i].pad_layer && norm(items[i].pos - apos) < leader_sep) {
                    far_enough = false;
                    break;
                }
            }
            if (far_enough) {
                role[i] = 1;
                anchors.push_back({items[i].pad_layer, items[i].pos});
            }
        }
        // Level 3: assign followers within <= R of any anchor, promoting intermediate pads in (R, 2.4 R)
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (role[i] != 0) continue;
            bool near_anchor = false;
            for (const auto& [al, apos] : anchors) {
                if (al == items[i].pad_layer && norm(items[i].pos - apos) <= share_r + 1e-6) {
                    near_anchor = true;
                    break;
                }
            }
            if (near_anchor) {
                role[i] = 2;
            } else {
                role[i] = 1;
                anchors.push_back({items[i].pad_layer, items[i].pos});
            }
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (role[i] == 1) {
                items[i].is_leader = true;
                ordered.push_back(items[i]);
            }
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (role[i] == 2) {
                items[i].is_leader = false;
                ordered.push_back(items[i]);
            }
        }
    } else {
        ordered = std::move(items);
    }

    auto mark_goal_node = [&](int l, int x, int y, int& goals, Box& goal_box) {
        const std::size_t gn = idx(l, x, y);
        NodeRec& gr = cx.nodes.mut(l, x, y);
        if (!(gr.flags & kFlagGoal)) {
            gr.flags |= kFlagGoal;
            cx.marked_goals.push_back(static_cast<int>(gn));
            cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(gn));
            goal_box.add(Vec2{static_cast<double>(x), static_cast<double>(y)});
            ++goals;
        }
    };

    for (const FanoutPadItem& item : ordered) {
        if (out_of_time()) break;
        if (cx.ov && cx.ov->cancelled()) {
            cx.ov->aborted = true;
            continue;
        }
        const std::size_t k = item.k;
        const Pad& pad = b_.pads[bn.pads[k]];
        const bool is_outside = (k < p.fanout_outside.size() && p.fanout_outside[k] != 0);

        auto near_pad = [&](Vec2 c, double max_d) {
            for (const auto& cs : pad.copper)
                if (dist_point_shape(c, cs.shape) <= max_d) return true;
            return false;
        };

        Box pb;
        for (int t : p.terms[k]) pb.add(Vec2{static_cast<double>(node_x(t)), static_cast<double>(node_y(t))});
        int x0 = std::max(0, static_cast<int>(pb.x0) - reach), x1 = std::min(nx_ - 1, static_cast<int>(pb.x1) + reach);
        int y0 = std::max(0, static_cast<int>(pb.y0) - reach), y1 = std::min(ny_ - 1, static_cast<int>(pb.y1) + reach);

        clear_flag(cx, cx.marked_goals, kFlagGoal);
        int goals = 0;
        cx.goal_hash = 0;
        Box goal_box;

        auto collect_plane_goals = [&](int gx0, int gy0, int gx1, int gy1, double max_dist_um, double margin_um) {
            for (const auto& pl : b_.planes) {
                if (pl.net != net) continue;
                for (int y = gy0; y <= gy1; ++y)
                    for (int x = gx0; x <= gx1; ++x) {
                        const Vec2 c = center(x, y);
                        if (max_dist_um > 0.0 && !near_pad(c, max_dist_um)) continue;
                        if (!point_in_polygon(c, pl.outline) || !far_inside(c, pl.outline, margin_um)) continue;
                        bool in_hole = false;
                        for (const auto& w : pl.windows)
                            if (point_in_polygon(c, w) || !far_inside(c, w, margin_um)) in_hole = true;
                        if (in_hole || pour_blocked(c, pl.layer, margin_um)) continue;
                        mark_goal_node(pl.layer, x, y, goals, goal_box);
                    }
            }
        };

        // 1. Local plane goals inside base_reach_um.
        if (!is_outside) {
            collect_plane_goals(x0, y0, x1, y1, base_reach_um, inset);
            if (goals == 0) {
                const double relaxed = via_r + std::min(p.c, 150.0);
                collect_plane_goals(x0, y0, x1, y1, base_reach_um, relaxed);
            }
        }

        // 2. Outside pad (split plane / local pour): find nearest legal interior point of this
        //    net's zone polygon and expand the search window to reach it cleanly.
        if (goals == 0) {
            double best_d = std::numeric_limits<double>::infinity();
            int best_gx = -1, best_gy = -1;
            const double relaxed = via_r + std::min(p.c, 150.0);
            auto find_nearest = [&](double margin_um) {
                for (const auto& pl : b_.planes) {
                    if (pl.net != net || pl.outline.size() < 3) continue;
                    Box obb;
                    for (const Vec2& v : pl.outline) obb.add(v);
                    const int ox0 = std::max(0, to_cx(obb.x0)), ox1 = std::min(nx_ - 1, to_cx(obb.x1));
                    const int oy0 = std::max(0, to_cy(obb.y0)), oy1 = std::min(ny_ - 1, to_cy(obb.y1));
                    const int stride = std::max(1, std::max(ox1 - ox0, oy1 - oy0) / 80);
                    for (int y = oy0; y <= oy1; y += stride)
                        for (int x = ox0; x <= ox1; x += stride) {
                            const Vec2 c = center(x, y);
                            if (!point_in_polygon(c, pl.outline) || !far_inside(c, pl.outline, margin_um)) continue;
                            if (pour_blocked(c, pl.layer, margin_um)) continue;
                            const double d = norm(c - pad.pos);
                            if (d < best_d) {
                                best_d = d;
                                best_gx = x;
                                best_gy = y;
                            }
                        }
                }
            };
            find_nearest(inset);
            double use_margin = inset;
            if (best_gx < 0) {
                find_nearest(relaxed);
                use_margin = relaxed;
            }
            if (best_gx >= 0) {
                const int pad_cells = std::max(reach, detail::ceil_to_cell(4000.0 / g_));
                x0 = std::max(0, std::min(static_cast<int>(pb.x0), best_gx) - pad_cells);
                x1 = std::min(nx_ - 1, std::max(static_cast<int>(pb.x1), best_gx) + pad_cells);
                y0 = std::max(0, std::min(static_cast<int>(pb.y0), best_gy) - pad_cells);
                y1 = std::min(ny_ - 1, std::max(static_cast<int>(pb.y1), best_gy) + pad_cells);
                // Mark legal plane interior cells near the nearest entry region so A* has ample via sites.
                const int gpad = std::max(reach, detail::ceil_to_cell(3000.0 / g_));
                const int gx0 = std::max(x0, best_gx - gpad), gx1 = std::min(x1, best_gx + gpad);
                const int gy0 = std::max(y0, best_gy - gpad), gy1 = std::min(y1, best_gy + gpad);
                collect_plane_goals(gx0, gy0, gx1, gy1, 0.0, use_margin);
            }
        }

        // 3. Follower via-sharing goals (--plane-share R > 0): let followers join a nearby routed
        //    leader via or existing stitching via on the same pad layer if cheaper than a new via.
        if (share_r > 0.0 && !item.is_leader) {
            for (const TapSite& tap : shared_taps) {
                if (tap.layer != item.pad_layer) continue;
                if (norm(tap.pos - pad.pos) > share_r + 1e-6) continue;
                x0 = std::min(x0, std::max(0, tap.gx - 4));
                x1 = std::max(x1, std::min(nx_ - 1, tap.gx + 4));
                y0 = std::min(y0, std::max(0, tap.gy - 4));
                y1 = std::max(y1, std::min(ny_ - 1, tap.gy + 4));
                mark_goal_node(tap.layer, tap.gx, tap.gy, goals, goal_box);
            }
        }

        std::vector<int> path;
        bool ok = false;
        Box tbox = goal_box.empty()
                       ? Box{static_cast<double>(x0), static_cast<double>(y0), static_cast<double>(x1), static_cast<double>(y1)}
                       : goal_box;
        // Forbid tracks on plane layers OTHER than this pad's own layer (so an outside pad on an
        // outer layer with a local pour can still route across its own layer into the pour).
        cx.no_track_layers = plane_mask & ~((item.pad_layer >= 0 && item.pad_layer < 32) ? (1u << item.pad_layer) : 0u);
        if (goals > 0) cx.note_attempt(net, static_cast<int>(k));
        for (int attempt = 0; goals > 0 && attempt < 32; ++attempt) {
            if (!search(cx, net, p.terms[k], tbox, x0, y0, x1, y1, path)) break;
            if (partial_vias_active_) {
                if (!reject_bad_partial_via(cx, net, path)) { ok = true; break; }
                continue;
            }
            int bad = bad_via_in_path(net, path);
            if (bad < 0) {
                ok = true;
                break;
            }
            mark_own_site(cx, static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad));
        }
        cx.no_track_layers = 0;
        if (!ok) {
            if (cx.clipped) cx.clip_failed = true;
            else if (!opt_.search_mem_mb && !(cx.ov && cx.ov->aborted) &&
                     detail::may_mark_unreachable(is_hard(cx), cx.forbid_on, cx.forbid_any))
                st.unreachable[k] = 1;
            continue;
        }
        ++st.routed;
        if (partial_vias_active_) mark_own_partial_vias(cx, net, path, cx.last_path_vias);
        else mark_own_vias(cx, net, path);
        // If this path dropped a via into a plane layer, register its pad-layer landing cell as a
        // leader tap site for subsequent followers when --plane-share R > 0.
        if (share_r > 0.0 && !item.exclusive_leader && path.size() >= 2) {
            const int end_l = node_l(path.back());
            if (end_l >= 0 && end_l < 32 && (plane_mask & (1u << end_l))) {
                const int vx = node_x(path.back()), vy = node_y(path.back());
                // Find the layer the via departed from.
                int from_l = item.pad_layer;
                for (std::size_t pi = path.size(); pi-- > 1;) {
                    if (node_l(path[pi - 1]) != end_l) {
                        from_l = node_l(path[pi - 1]);
                        break;
                    }
                }
                shared_taps.push_back({from_l, vx, vy, center(vx, vy)});
            }
        }
        st.junctions.push_back(path.front());
        st.junctions.push_back(path.back());
        std::vector<uint8_t> narrow(path.size(), 0);
        if (p.has_neck)
            for (std::size_t q = 0; q < path.size(); ++q) narrow[q] = in_neck(cx, path[q]) ? 1 : 0;
        Conn fc;
        fc.nodes = std::move(path);
        fc.narrow = std::move(narrow);
        if (partial_vias_active_ && cx.last_path_vias.size() == fc.nodes.size())
            fc.via_padstacks = std::move(cx.last_path_vias);
        st.conns.push_back(std::move(fc));
    }
}

// The coarse path of make_corridor under the search contract: the path of least integer cost, and
// of equal offers the one from the smaller cell. The price of a step does not read the label, so an
// equal offer can change the cell before a cell that was expanded. The reported expansions include
// the coarse search, so it has a charge too.
int GridRouter::contract_corridor_path(Ctx& cx, int net, const std::vector<int>& pad_terms, const Box& goals, int cx0,
                                       int cy0, int cx1, int cy1) {
    const NetPlan& p = plans_[net];
    const int cl = cnx_ * cny_;
    const uint32_t pass = static_cast<uint32_t>(cf_);
    constexpr uint32_t step_u[2] = {detail::kUnitsPerCell, detail::kDiagUnits};
    const uint32_t via_w = detail::cost_units(static_cast<float>(cur_via_cost(cx) / cf_));
    const int gx0 = static_cast<int>(goals.x0), gy0 = static_cast<int>(goals.y0);
    const int gx1 = static_cast<int>(goals.x1), gy1 = static_cast<int>(goals.y1);
    const uint32_t flip = opt_.contract_reverse_heap ? ~0u : 0u;
    detail::RadixHeap& open = cx.cheap;
    open.clear();
    auto units_of = [&cx](int c) { return std::bit_cast<uint32_t>(cx.cgcost[static_cast<std::size_t>(c)]); };
    auto box_units = [&](int c) {
        const int X = c % cnx_, Y = (c % cl) / cnx_;
        return detail::box_octile_units(X, Y, gx0, gy0, gx1, gy1);
    };
    auto put = [&](int c, uint32_t g, int parent) {
        const std::size_t u = static_cast<std::size_t>(c);
        const bool seen = cx.cseen[u] == cx.cseen_gen;
        if (seen && (g > units_of(c) || (g == units_of(c) && parent >= cx.cparent[u]))) return;
        // At saturation, another step has the same cost. Two cells could then name each
        // other as parents. Keep unreachable cells out of the path and the heap.
        const uint32_t f = detail::add_cost(g, opt_.contract_no_bound ? 0 : box_units(c));
        if (f == detail::kNoCost) return;
        const bool lower = !seen || g < units_of(c);
        cx.cseen[u] = cx.cseen_gen;
        cx.cgcost[u] = std::bit_cast<float>(g);
        cx.cparent[u] = parent;
        if (!lower) return;
        open.push((static_cast<uint64_t>(f) << 32) | (static_cast<uint32_t>(c) ^ flip));
    };
    uint32_t base = detail::kNoCost;
    for (int t : pad_terms) {
        const int c = (node_l(t) * cny_ + node_y(t) / cf_) * cnx_ + node_x(t) / cf_;
        base = std::min(base, box_units(c));
        put(c, 0, -1);
    }
    int found = -1;
    while (!open.empty()) {
        const uint64_t top = open.pop();
        // Every cell with this bound can still change a label on the path or give a smaller goal.
        if (found >= 0 && static_cast<uint32_t>(top >> 32) > units_of(found)) break;
        const int c = static_cast<int>(static_cast<uint32_t>(top) ^ flip);
        const int L = c / cl, Y = (c % cl) / cnx_, X = c % cnx_;
        const uint32_t g = units_of(c);
        ++cx.search_nodes;
        if (cx.cgoal[static_cast<std::size_t>(c)] == cx.cgoal_gen) {
            if (found < 0 || g < units_of(found) || (g == units_of(found) && c < found)) found = c;
            continue;
        }
        auto open_cell = [&](int nc) {
            return cfree_[static_cast<std::size_t>(nc)] >= pass || cx.cgoal[static_cast<std::size_t>(nc)] == cx.cgoal_gen;
        };
        for (int d = 0; d < 8; ++d) {
            const int NX = X + kDx[d], NY = Y + kDy[d];
            if (NX < cx0 || NX > cx1 || NY < cy0 || NY > cy1) continue;
            const int nc = (L * cny_ + NY) * cnx_ + NX;
            if (open_cell(nc)) put(nc, detail::add_cost(g, step_u[d & 1]), c);
        }
        if (!net_can_via(net) || cfree_[static_cast<std::size_t>(c)] < pass) continue;
        for (int L2 = 0; L2 < nl_; ++L2) {
            if (L2 == L) continue;
            if (partial_vias_active_ && p.partial_pair_cands[partial_pair_index(L, L2)].empty()) continue;
            const int nc = (L2 * cny_ + Y) * cnx_ + X;
            if (open_cell(nc)) put(nc, detail::add_cost(g, via_w), c);
        }
    }
    const long long cells = static_cast<long long>(cx1 - cx0 + 1) * (cy1 - cy0 + 1) * nl_;
    cx.coarse_expansions += found >= 0 ? detail::search_charge(units_of(found), base, cells)
                                       : std::min<long long>(cells, kContractFailCharge);
    return found;
}

bool GridRouter::make_corridor(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree, int win[4]) {
    if (policy_.active && !opt_.bus_corridors && opt_.guide_polylines.empty()) return false;
    const NetPlan& p = plans_[net];
    const int cl = cnx_ * cny_;
    auto cnode = [&](int n) { return (node_l(n) * cny_ + node_y(n) / cf_) * cnx_ + node_x(n) / cf_; };
    if (++cx.cseen_gen == 0) {
        std::fill(cx.cseen.begin(), cx.cseen.end(), 0);
        cx.cseen_gen = 1;
    }
    if (++cx.cgoal_gen == 0) {
        std::fill(cx.cgoal.begin(), cx.cgoal.end(), 0);
        cx.cgoal_gen = 1;
    }
    // Coarse cells the clip box (batched routing) allows.
    int cx0 = 0, cy0 = 0, cx1 = cnx_ - 1, cy1 = cny_ - 1;
    if (cx.clipped) {
        cx0 = cx.clip[0] / cf_, cy0 = cx.clip[1] / cf_, cx1 = cx.clip[2] / cf_, cy1 = cx.clip[3] / cf_;
    }
    Box gb;
    for (int n : tree) {
        int c = cnode(n);
        cx.cgoal[c] = cx.cgoal_gen;
        const int gx = node_x(n) / cf_, gy = node_y(n) / cf_;
        gb.add(Vec2{static_cast<double>(gx), static_cast<double>(gy)});
    }
    auto h = [&gb](int X, int Y) {
        const double dx = std::max(0.0, std::max(gb.x0 - X, X - gb.x1));
        const double dy = std::max(0.0, std::max(gb.y0 - Y, Y - gb.y1));
        return static_cast<float>(std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy));
    };
    const uint32_t pass = static_cast<uint32_t>(cf_);  // at least a row's worth of free cells
    detail::RadixHeap& open = cx.cheap;
    open.clear();
    int found = -1;
    if (contract_on()) {
        found = contract_corridor_path(cx, net, pad_terms, gb, cx0, cy0, cx1, cy1);
        open.clear();
    } else for (int t : pad_terms) {
        int c = cnode(t);
        if (cx.cseen[c] == cx.cseen_gen) continue;
        cx.cseen[c] = cx.cseen_gen;
        cx.cgcost[c] = 0;
        cx.cparent[c] = -1;
        open.push(detail::heap_key(h(node_x(t) / cf_, node_y(t) / cf_), c));
    }
    const float via_c = static_cast<float>(cur_via_cost(cx) / cf_);
    while (!open.empty()) {
        const uint64_t top = open.pop();
        int c = detail::heap_node(top), L = c / cl, Y = (c % cl) / cnx_, X = c % cnx_;
        float gc = cx.cgcost[c];
        if (detail::heap_f(top) > gc + h(X, Y) + 1e-4f) continue;
        ++cx.coarse_expansions;
        if (cx.cgoal[c] == cx.cgoal_gen) {
            found = c;
            break;
        }
        auto relax = [&](int nc, float ng, int NX, int NY) {
            if (cx.cseen[nc] == cx.cseen_gen && ng >= cx.cgcost[nc]) return;
            cx.cseen[nc] = cx.cseen_gen;
            cx.cgcost[nc] = ng;
            cx.cparent[nc] = c;
            open.push(detail::heap_key(ng + h(NX, NY), nc));
        };
        for (int d = 0; d < 8; ++d) {
            int NX = X + kDx[d], NY = Y + kDy[d];
            if (NX < cx0 || NX > cx1 || NY < cy0 || NY > cy1) continue;
            int nc = (L * cny_ + NY) * cnx_ + NX;
            if (cfree_[nc] < pass && cx.cgoal[nc] != cx.cgoal_gen) continue;
            relax(nc, gc + ((d & 1) ? static_cast<float>(kSqrt2) : 1.0f), NX, NY);
        }
        if (net_can_via(net) && cfree_[c] >= pass)
            for (int L2 = 0; L2 < nl_; ++L2) {
                if (L2 == L) continue;
                if (partial_vias_active_ && p.partial_pair_cands[partial_pair_index(L, L2)].empty()) continue;
                int nc = (L2 * cny_ + Y) * cnx_ + X;
                if (cfree_[nc] < pass && cx.cgoal[nc] != cx.cgoal_gen) continue;
                relax(nc, gc + via_c, X, Y);
            }
    }
    if (found < 0) return false;
    if (++cx.corr_gen == 0) {
        std::fill(cx.corr.begin(), cx.corr.end(), 0);
        cx.corr_gen = 1;
    }
    int bx0 = cnx_, by0 = cny_, bx1 = -1, by1 = -1;
    cx.corr_hash = 0;
    for (int c = found; c >= 0; c = cx.cparent[c]) {
        int Y = (c % cl) / cnx_, X = c % cnx_;
        for (int dy = -kCorridorR; dy <= kCorridorR; ++dy)
            for (int dx = -kCorridorR; dx <= kCorridorR; ++dx) {
                int XX = X + dx, YY = Y + dy;
                if (XX < 0 || YY < 0 || XX >= cnx_ || YY >= cny_) continue;
                const std::size_t cc = static_cast<std::size_t>(YY) * cnx_ + XX;
                if (cx.corr[cc] != cx.corr_gen) cx.corr_hash += detail::set_term(0x636f7272, cc);
                cx.corr[cc] = cx.corr_gen;
                bx0 = std::min(bx0, XX), by0 = std::min(by0, YY), bx1 = std::max(bx1, XX), by1 = std::max(by1, YY);
            }
    }
    win[0] = bx0 * cf_;
    win[1] = by0 * cf_;
    win[2] = std::min(nx_ - 1, (bx1 + 1) * cf_ - 1);
    win[3] = std::min(ny_ - 1, (by1 + 1) * cf_ - 1);
    return true;
}

bool GridRouter::global_corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox,
                                        const std::vector<int>& pad_terms, double max_win_cells, std::vector<int>& path) {
    if (!global_on_ || cf_ == 0 || static_cast<std::size_t>(net) >= net_to_global_.size()) return false;
    const int gi = net_to_global_[static_cast<std::size_t>(net)];
    if (gi < 0) return false;
    const detail::GlobalNetRoute* gr = global_router_.route_of(static_cast<std::size_t>(gi));
    if (!gr) return false;
    const std::vector<int>* cpath = nullptr;
    if (cx.route_pad >= 0 && static_cast<std::size_t>(cx.route_pad) < gr->pad_paths.size() &&
        !gr->pad_paths[static_cast<std::size_t>(cx.route_pad)].empty()) {
        cpath = &gr->pad_paths[static_cast<std::size_t>(cx.route_pad)];
    } else if (!gr->all_cells.empty()) {
        cpath = &gr->all_cells;
    } else {
        return false;
    }
    // Skip local connections inside a single coarse cell: the small fine window is already fast.
    const int cl = cnx_ * cny_;
    int first_2d = -1;
    bool multi_cell = false;
    for (int c : *cpath) {
        const int c2 = c % cl;
        if (first_2d < 0) first_2d = c2;
        else if (c2 != first_2d) {
            multi_cell = true;
            break;
        }
    }
    if (!multi_cell) return false;

    if (++cx.corr_gen == 0) {
        std::fill(cx.corr.begin(), cx.corr.end(), 0);
        cx.corr_gen = 1;
    }
    int win[4];
    uint64_t lhash = 0;
    const std::size_t un = static_cast<std::size_t>(net);
    const bool net_has_guide = un < net_guide_.size() && net_guide_[un] != nullptr;
    const bool net_has_bus = un < net_bus_ref_.size() && net_bus_ref_[un].first >= 0;
    const bool force_guided = net_has_guide || net_has_bus;
    const bool tight_corridor = net_has_guide && opt_.guide_options.mode == GuideCorridorMode::Hard;
    const int marked = detail::GlobalRouter::expand_corridor(global_graph_, *cpath, kGlobalCorridorR, cx.corr, cx.corr_gen,
                                                             cx.corr_hash, cx.layer_pref, lhash, win, &global_congested_,
                                                             force_guided, tight_corridor);
    if (marked <= 0) return false;
    // Skip when the normal local window is already no larger than this corridor.
    if (max_win_cells > 0.0 &&
        static_cast<double>(marked) * static_cast<double>(cf_) * static_cast<double>(cf_) >= max_win_cells)
        return false;

    // Always include every coarse cell of pad_terms so multi-cell pads can enter the corridor.
    for (int t : pad_terms) {
        int l, x, y;
        decode(t, l, x, y);
        const int X = x / cf_, Y = y / cf_;
        const std::size_t cc = static_cast<std::size_t>(Y) * cnx_ + X;
        if (cx.corr[cc] != cx.corr_gen) {
            cx.corr[cc] = cx.corr_gen;
            cx.corr_hash += detail::set_term(0x636f7272, cc);
            win[0] = std::min(win[0], X * cf_);
            win[1] = std::min(win[1], Y * cf_);
            win[2] = std::max(win[2], std::min(nx_ - 1, (X + 1) * cf_ - 1));
            win[3] = std::max(win[3], std::min(ny_ - 1, (Y + 1) * cf_ - 1));
        }
    }

    // Filter sources to those inside the marked corridor and verify at least one goal sits inside.
    std::vector<int> corr_sources;
    corr_sources.reserve(sources.size());
    for (int s : sources) {
        const std::size_t cc = static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(node_y(s)))) * cnx_ +
                               div_cf_.div(static_cast<uint32_t>(node_x(s)));
        if (cx.corr[cc] == cx.corr_gen) corr_sources.push_back(s);
    }
    if (corr_sources.empty()) return false;
    bool any_goal = false;
    for (int g : cx.marked_goals) {
        const std::size_t cc = static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(node_y(g)))) * cnx_ +
                               div_cf_.div(static_cast<uint32_t>(node_x(g)));
        if (cx.corr[cc] == cx.corr_gen) {
            any_goal = true;
            break;
        }
    }
    if (!any_goal) return false;

    ++cx.global_corridor_searches;
    cx.corr_on = true;
    const int role = cx.role;
    cx.role = kRoleCorridor;
    const bool ok = search(cx, net, corr_sources, tbox, win[0], win[1], win[2], win[3], path);
    cx.role = role;
    cx.corr_on = false;
    if (ok) ++cx.global_corridor_hits;
    return ok;
}

bool GridRouter::corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, const std::vector<int>& pad_terms,
                                 const std::vector<int>& tree, std::vector<int>& path) {
    if (cf_ == 0) return false;
    int win[4];
    ++cx.corridor_searches;
    const long long ce0 = cx.coarse_expansions;
    if (!make_corridor(cx, net, pad_terms, tree, win)) {
        if (pass_corr_prof_ && cx.corr_pass_order >= 0 && cx.coarse_expansions > ce0)
            record_failed_coarse_corridor(cx, net, cx.coarse_expansions - ce0);
        return false;
    }
    if (pass_corr_prof_) cx.corr_pending_coarse = cx.coarse_expansions - ce0;
    cx.corr_on = true;
    const int role = cx.role;
    cx.role = kRoleCorridor;
    bool ok = search(cx, net, sources, tbox, win[0], win[1], win[2], win[3], path);
    if (pass_corr_prof_) cx.corr_pending_coarse = 0;
    cx.role = role;
    cx.corr_on = false;
    if (ok) ++cx.corridor_hits;
    return ok;
}

void GridRouter::build_corridor_pad_disks() {
    corr_pad_hw_.clear();
    if (!opt_.profile_corridors) return;
    corr_pad_hw_.resize(plans_.size(), {0});
    const double soft_extra = opt_.convergence.soft_margin ? sx_ : 0.0;
    for (std::size_t u = 0; u < plans_.size(); ++u) {
        const NetPlan& p = plans_[u];
        if (!p.routable) continue;
        const double r_um = std::max(0.0, std::max(p.stamp_r, p.via_stamp_r) - 0.5 * w_def_) + soft_extra + m_;
        corr_pad_hw_[u] = detail::disk_half_widths(r_um, g_, nx_, ny_);
    }
}

detail::Footprint2D GridRouter::marked_corridor_footprint(const Ctx& cx, int rx0, int ry0, int rx1, int ry1,
                                                          const std::vector<int>& hw) const {
    if (cf_ <= 0 || rx0 > rx1 || ry0 > ry1) return {};
    const int cy0 = std::max(0, ry0 / cf_);
    const int cy1 = std::min(cny_ - 1, ry1 / cf_);
    const int cx0 = std::max(0, rx0 / cf_);
    const int cx1 = std::min(cnx_ - 1, rx1 / cf_);
    std::vector<detail::RowSpan> raw;
    for (int Y = cy0; Y <= cy1; ++Y) {
        const int fy0 = std::max(ry0, Y * cf_);
        const int fy1 = std::min(ry1, (Y + 1) * cf_ - 1);
        if (fy0 > fy1) continue;
        const std::size_t crow = static_cast<std::size_t>(Y) * static_cast<std::size_t>(cnx_);
        int X = cx0;
        while (X <= cx1) {
            while (X <= cx1 && cx.corr[crow + static_cast<std::size_t>(X)] != cx.corr_gen) ++X;
            if (X > cx1) break;
            const int X0 = X;
            while (X <= cx1 && cx.corr[crow + static_cast<std::size_t>(X)] == cx.corr_gen) ++X;
            const int X1 = X - 1;
            const int fx0 = std::max(rx0, X0 * cf_);
            const int fx1 = std::min(rx1, (X1 + 1) * cf_ - 1);
            if (fx0 <= fx1) {
                for (int y = fy0; y <= fy1; ++y) raw.push_back({y, fx0, fx1});
            }
        }
    }
    return detail::make_padded_footprint(nx_, ny_, raw, hw);
}

void GridRouter::record_failed_coarse_corridor(Ctx& cx, int net, long long coarse_exp) const {
    const auto& hw = corr_pad_hw_[static_cast<std::size_t>(net)];
    int fx0 = 0, fy0 = 0, fx1 = nx_ - 1, fy1 = ny_ - 1;
    if (cx.clipped) {
        if (cx.clip[0] > cx.clip[2] || cx.clip[1] > cx.clip[3]) {
            fx0 = 0, fy0 = 0, fx1 = -1, fy1 = -1;
        } else {
            fx0 = std::max(0, (std::max(0, cx.clip[0]) / cf_) * cf_);
            fy0 = std::max(0, (std::max(0, cx.clip[1]) / cf_) * cf_);
            fx1 = std::min(nx_ - 1, (std::max(0, cx.clip[2]) / cf_ + 1) * cf_ - 1);
            fy1 = std::min(ny_ - 1, (std::max(0, cx.clip[3]) / cf_ + 1) * cf_ - 1);
        }
    }
    const bool is_full = fx0 == 0 && fy0 == 0 && fx1 == nx_ - 1 && fy1 == ny_ - 1;
    const int cl = cnx_ * cny_;
    std::vector<detail::RowSpan> raw;
    for (int Y = 0; Y < cny_; ++Y) {
        const int y0 = Y * cf_;
        const int y1 = std::min(ny_ - 1, (Y + 1) * cf_ - 1);
        for (int X = 0; X < cnx_; ++X) {
            bool any = false;
            for (int L = 0; L < nl_; ++L) {
                if (cx.cseen[static_cast<std::size_t>(L * cl + Y * cnx_ + X)] == cx.cseen_gen) {
                    any = true;
                    break;
                }
            }
            if (!any) continue;
            const int x0 = X * cf_;
            const int x1 = std::min(nx_ - 1, (X + 1) * cf_ - 1);
            for (int y = y0; y <= y1; ++y) raw.push_back({y, x0, x1});
        }
    }
    detail::CorridorSearchRec rec;
    rec.pass_order = cx.corr_pass_order;
    rec.attempt_phase = cx.corr_attempt_phase;
    rec.seq = cx.corr_seq++;
    rec.net = net;
    rec.expansions = coarse_exp;
    rec.kind = 2;
    rec.strict_confined = false;
    rec.strict_fp = detail::make_full_footprint(nx_, ny_);
    rec.domain_confined = !is_full;
    rec.domain_fp = detail::make_box_footprint(nx_, ny_, fx0, fy0, fx1, fy1, hw);
    rec.expanded_fp = raw.empty() ? rec.domain_fp : detail::make_padded_footprint(nx_, ny_, raw, hw);
    rec.expanded_confined = !rec.expanded_fp.full_board && !rec.expanded_fp.empty();
    rec.path_fp = rec.expanded_fp;
    rec.path_confined = rec.expanded_confined;
    cx.corr_recs.push_back(std::move(rec));
}

void GridRouter::record_corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const std::vector<int>& path,
                                        bool found, int rx0, int ry0, int rx1, int ry1, long long total_exp) const {
    const auto& hw = corr_pad_hw_[static_cast<std::size_t>(net)];
    detail::CorridorSearchRec rec;
    rec.pass_order = cx.corr_pass_order;
    rec.attempt_phase = cx.corr_attempt_phase;
    rec.seq = cx.corr_seq++;
    rec.net = net;
    rec.expansions = total_exp;
    if (cx.corr_on) {
        rec.kind = 0;
        rec.strict_confined = true;
        rec.domain_confined = true;
        rec.strict_fp = marked_corridor_footprint(cx, rx0, ry0, rx1, ry1, hw);
        rec.domain_fp = rec.strict_fp;
    } else {
        const bool is_full = rx0 == 0 && ry0 == 0 && rx1 == nx_ - 1 && ry1 == ny_ - 1;
        rec.kind = is_full ? 2 : 1;
        rec.strict_confined = false;
        rec.strict_fp = detail::make_full_footprint(nx_, ny_);
        rec.domain_confined = !is_full;
        rec.domain_fp = detail::make_box_footprint(nx_, ny_, rx0, ry0, rx1, ry1, hw);
    }
    if (!cx.corr_expanded_raw.empty()) {
        rec.expanded_fp = detail::make_padded_footprint(nx_, ny_, cx.corr_expanded_raw, hw);
    } else if (total_exp > 0) {
        std::vector<detail::RowSpan> sraw;
        sraw.reserve(sources.size());
        for (int s : sources) {
            const int x = node_x(s), y = node_y(s);
            if (x >= rx0 && x <= rx1 && y >= ry0 && y <= ry1) sraw.push_back({y, x, x});
        }
        rec.expanded_fp = sraw.empty() ? rec.domain_fp : detail::make_padded_footprint(nx_, ny_, sraw, hw);
    }
    rec.expanded_confined = !rec.expanded_fp.full_board && !rec.expanded_fp.empty();
    if (found && !path.empty()) {
        std::vector<detail::RowSpan> praw;
        praw.reserve(path.size());
        for (int n : path) praw.push_back({node_y(n), node_x(n), node_x(n)});
        rec.path_fp = detail::make_padded_footprint(nx_, ny_, praw, hw);
        rec.path_confined = !rec.path_fp.full_board && !rec.path_fp.empty();
    } else {
        rec.path_fp = rec.expanded_fp;
        rec.path_confined = rec.expanded_confined;
    }
    cx.corr_recs.push_back(std::move(rec));
}

bool GridRouter::route_connection(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree,
                                  std::vector<int>& path, TreeScanState* tree_state) {
    auto accept = [&] {
        if (!opt_.surface_routing || path.size() < 2) return true;
        // Use the writer's layer transitions, via padstacks and full (unnecked) widths.
        NetState proposed;
        auto& connection = proposed.conns.emplace_back();
        connection.nodes = path;
        connection.narrow.resize(path.size());
        NetRoute candidate;
        export_copper(net, proposed, candidate, false);
        std::vector<NetRoute> live(states_.size());
        for (std::size_t n = 0; n < live.size(); ++n)
            export_copper(n, state_of(cx, static_cast<int>(n)), live[n], false);
        return opt_.surface_routing->accepts(net, candidate, live);
    };
    Box pbox;
    for (int t : pad_terms) {
        int l, x, y;
        decode(t, l, x, y);
        pbox.add(Vec2{static_cast<double>(x), static_cast<double>(y)});
    }
    auto decode_xy = [&](int n, int& x, int& y) {
        int l;
        decode(n, l, x, y);
    };
    TreePlan plan = plan_connection_tree(pbox, tree, decode_xy, tree_state ? &tree_state->box : nullptr,
                                         cx.rc_dist, cx.rc_near);
    if (opt_.crowded_source && is_hard(cx) && !pad_terms.empty() && !tree.empty()) {
        // Sample the same square at each terminal. Count the board edge as an obstacle.
        auto density = [&](const std::vector<int>& end, TreeScanState* state) {
            // The tree only grows while this net sees the same occupancy map.
            std::uint64_t blocked = state ? state->blocked_samples : 0;
            for (std::size_t k = state ? state->density_synced : 0; k < end.size(); ++k) {
                const int n = end[k];
                int l, x, y;
                decode(n, l, x, y);
                for (int j = y - 8; j <= y + 8; j += 2) {
                    for (int i = x - 8; i <= x + 8; i += 2) {
                        if (i < 0 || i >= nx_ || j < 0 || j >= ny_) {
                            ++blocked;
                            continue;
                        }
                        const auto u = idx(l, i, j);
                        blocked += !cell_track_ok(static_cell_[u], static_cast<uint32_t>(net)) ||
                                   cell_occ_ctx(cx, u, l, i, j) > 0;
                    }
                }
            }
            if (state) {
                state->density_synced = end.size();
                state->blocked_samples = blocked;
            }
            return blocked * 1'000'000 / end.size();
        };
        const auto pad_score = density(pad_terms, nullptr);
        const auto tree_score = density(tree, tree_state);
        // Keep the net's original pad order on a tie.
        if (pad_score != tree_score && plan.forward != (pad_score > tree_score)) {
            ++cx.crowded_source_reversals;
            plan.forward = !plan.forward;
            if (!plan.forward) {
                cx.rc_near = tree;
                plan.sb = plan.tb;
                plan.sb.add(pbox);
            }
        }
    }
    // wide_route: the elevated via-cost / single-layer via-reduction pass. Open the window
    // enough to see a long same-layer detour; the per-search expansion cap bounds the work.
    const int via_room = cx.wide_route ? std::max(400, static_cast<int>(std::ceil(cur_via_cost(cx) * 2.0))) : 0;
    // A* may re-open nodes, so the in-search via spacing test is advisory: re-check the
    // final path and forbid the offending via site until the path is clean.
    // Forward search (pad -> tree) explores less when the tree's bounding box is a good
    // heuristic; for sprawling trees (GND...) the box says "distance 0" and A* degrades to
    // Dijkstra, so search backwards from the nearby tree to the pad instead.
    if (plan.forward) {
        std::size_t start = 0;
        if (tree_state && tree_state->goal_synced > 0) {
            start = tree_state->goal_synced;
        } else {
            clear_flag(cx, cx.marked_goals, kFlagGoal);
            cx.goal_hash = 0;
        }
        for (std::size_t i = start; i < tree.size(); ++i) {
            const int n = tree[i];
            NodeRec& gr = cx.nodes.mut_idx(static_cast<std::size_t>(n));
            if (!(gr.flags & kFlagGoal)) {
                gr.flags |= kFlagGoal;
                cx.marked_goals.push_back(n);
                cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(n));
            }
        }
        if (tree_state) tree_state->goal_synced = tree.size();
        const Box& tb = plan.tb;
        Box sb2 = tb;
        sb2.add(pbox);
        double sp2 = std::max(sb2.x1 - sb2.x0, sb2.y1 - sb2.y0);
        int mg = static_cast<int>(std::max(30.0, 0.5 * sp2)) + via_room;
        int ax0 = std::max(0, int(sb2.x0) - mg), ax1 = std::min(nx_ - 1, int(sb2.x1) + mg);
        int ay0 = std::max(0, int(sb2.y0) - mg), ay1 = std::min(ny_ - 1, int(sb2.y1) + mg);
        for (int attempt = 0; attempt < 32; ++attempt) {
            // Large windows (or active congestion-aware global routes): try the corridor first.
            const double wcells = static_cast<double>(ax1 - ax0 + 1) * (ay1 - ay0 + 1);
            const bool big = wcells > kCorridorFirstCells;
            bool found = !cx.wide_route && global_on_ && global_corridor_search(cx, net, pad_terms, tb, pad_terms, wcells, path);
            if (!found && big && !cx.wide_route) found = corridor_search(cx, net, pad_terms, tb, pad_terms, tree, path);
            bool interior = false, window_ran = false;
            if (!found) {
                cx.role = kRoleWindow;
                found = search(cx, net, pad_terms, tb, ax0, ay0, ax1, ay1, path);
                window_ran = true;
                interior = !found && !cx.met_edge;
            }
            if (!found && !big && !cx.wide_route) found = corridor_search(cx, net, pad_terms, tb, pad_terms, tree, path);
            if (!found && !cx.limit_hit) {
                int w[4];
                fallback_window(cx, sb2, w);
                const int a[4] = {ax0, ay0, ax1, ay1};
                const detail::KnownFailure kf = detail::known_failure(window_ran, interior, a, w);
                if (!fallback_known_to_fail(cx, kf, false)) {
                    cx.role = kRoleFallback;
                    const long long e0 = cx.expansions, he0 = cx.heur_expansions;
                    found = search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], path);
                    if (kf != detail::KnownFailure::None)
                        cx.known_fail_expansions += (cx.expansions - e0) + (cx.heur_expansions - he0);
                    if (interior && contains(w, a)) count_interior(cx, found, e0);
                }
            } else if (found && is_penalised(cx) && want_clean_ && path_crosses(cx, net, path)) {
                // A crossing path from a corridor or window: a legal detour beyond it may exist.
                int w[4];
                fallback_window(cx, sb2, w);
                std::vector<int> alt;
                std::vector<int> saved_vias;
                if (partial_vias_active_) saved_vias = cx.last_path_vias;
                cx.role = kRoleDetour;
                if (search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], alt) && !path_crosses(cx, net, alt)) {
                    path.swap(alt);
                } else if (partial_vias_active_) {
                    cx.last_path_vias = std::move(saved_vias);
                }
            }
            cx.role = kRoleOther;
            if (!found) return false;
            if (partial_vias_active_) {
                if (!reject_bad_partial_via(cx, net, path)) return accept();
                continue;
            }
            int bad = bad_via_in_path(net, path);
            if (bad < 0) return accept();
            mark_own_site(cx, static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad));
        }
        return false;
    }
    if (tree_state) tree_state->goal_synced = 0;
    clear_flag(cx, cx.marked_goals, kFlagGoal);
    cx.goal_hash = 0;
    for (int t : pad_terms) {
        NodeRec& gr = cx.nodes.mut_idx(static_cast<std::size_t>(t));
        if (!(gr.flags & kFlagGoal)) {
            gr.flags |= kFlagGoal;
            cx.marked_goals.push_back(t);
            cx.goal_hash += detail::set_term(0x676f616c, static_cast<uint64_t>(t));
        }
    }
    const std::vector<int>& near_tree = cx.rc_near;
    const Box& sb = plan.sb;
    double span = std::max(sb.x1 - sb.x0, sb.y1 - sb.y0);
    int margin = static_cast<int>(std::max(30.0, 0.5 * span)) + via_room;
    int rx0 = std::max(0, static_cast<int>(sb.x0) - margin), rx1 = std::min(nx_ - 1, static_cast<int>(sb.x1) + margin);
    int ry0 = std::max(0, static_cast<int>(sb.y0) - margin), ry1 = std::min(ny_ - 1, static_cast<int>(sb.y1) + margin);
    bool full = rx0 == 0 && ry0 == 0 && rx1 == nx_ - 1 && ry1 == ny_ - 1 && near_tree.size() == tree.size();
    for (int attempt = 0; attempt < 32; ++attempt) {
        const double wcells = static_cast<double>(rx1 - rx0 + 1) * (ry1 - ry0 + 1);
        const bool big = wcells > kCorridorFirstCells;
        bool found = !cx.wide_route && global_on_ && global_corridor_search(cx, net, tree, pbox, pad_terms, wcells, path);
        if (!found && big && !cx.wide_route) found = corridor_search(cx, net, near_tree, pbox, pad_terms, near_tree, path);
        bool interior = false, window_ran = false;
        if (!found) {
            cx.role = kRoleWindow;
            found = search(cx, net, near_tree, pbox, rx0, ry0, rx1, ry1, path);
            // The fallback searches from the whole tree: the same sources only if all of it is
            // near (near_tree keeps tree's order, so the same size is the same list).
            window_ran = near_tree.size() == tree.size();
            interior = !found && !cx.met_edge && window_ran;
        }
        if (!found && !full && !big && !cx.wide_route) found = corridor_search(cx, net, tree, pbox, pad_terms, tree, path);
        if (!found && !full && !cx.limit_hit) {
            int w[4];
            fallback_window(cx, sb, w);
            const int a[4] = {rx0, ry0, rx1, ry1};
            const detail::KnownFailure kf = detail::known_failure(window_ran, interior, a, w);
            if (!fallback_known_to_fail(cx, kf, true)) {
                cx.role = kRoleFallback;
                const long long e0 = cx.expansions, he0 = cx.heur_expansions;
                found = search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], path);
                if (kf != detail::KnownFailure::None)
                    cx.known_fail_expansions += (cx.expansions - e0) + (cx.heur_expansions - he0);
                if (interior && contains(w, a)) count_interior(cx, found, e0);
            }
        } else if (found && !full && is_penalised(cx) && want_clean_ && path_crosses(cx, net, path)) {
            int w[4];
            fallback_window(cx, sb, w);
            std::vector<int> alt;
            std::vector<int> saved_vias;
            if (partial_vias_active_) saved_vias = cx.last_path_vias;
            cx.role = kRoleDetour;
            if (search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], alt) && !path_crosses(cx, net, alt)) {
                path.swap(alt);
            } else if (partial_vias_active_) {
                cx.last_path_vias = std::move(saved_vias);
            }
        }
        cx.role = kRoleOther;
        if (!found) return false;
        if (partial_vias_active_) {
            if (!reject_bad_partial_via(cx, net, path)) return accept();
            continue;
        }
        int bad = bad_via_in_path(net, path);
        if (bad < 0) return accept();
        mark_own_site(cx, static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad));
    }
    return false;
}

void GridRouter::search_keys(const Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0,
                             int rx1, int ry1, detail::SearchKey& exact, detail::SearchKey& content) const {
    key_finish(key_prefix(cx, net, sources, tbox, rx0, ry0, rx1, ry1), net, cx.forbid_on, cx.forbid_gen, cx.forbid_bars, rx0,
               ry0, rx1, ry1, exact, content);
}

detail::SeqHash GridRouter::key_prefix(const Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0,
                                       int ry0, int rx1, int ry1) const {
    // Everything search_window reads besides the shared maps: the arguments, the mode, and the
    // per-context marks (terminals and neck zone come with marks_net; goals, own vias and
    // corridor with their hashes). The barred cells come in key_finish.
    detail::SeqHash h(0x7365617263680001ULL);
    h.add(static_cast<uint64_t>(net));
    h.add(static_cast<uint64_t>(static_cast<int64_t>(cx.marks_net)));
    h.add(static_cast<uint64_t>(rx0) | (static_cast<uint64_t>(ry0) << 32));
    h.add(static_cast<uint64_t>(rx1) | (static_cast<uint64_t>(ry1) << 32));
    h.add(detail::double_bits(tbox.x0));
    h.add(detail::double_bits(tbox.y0));
    h.add(detail::double_bits(tbox.x1));
    h.add(detail::double_bits(tbox.y1));
    h.add((is_hard(cx) ? 1u : 0u) | (cx.corr_on ? 2u : 0u) | (cx.forbid_on ? 4u : 0u) | (soft_margin_on_ ? 8u : 0u) |
          via_search_flags(cx.forbid_vias, cx.wide_route) | (cx.no_heur ? 128u : 0u) | (is_exact_hard(cx) ? 256u : 0u));
    h.add(detail::float_bits(cur_pres(cx)));
    h.add(detail::double_bits(cur_via_cost(cx)));
    h.add(detail::double_bits(cx.search_weight));
    h.add(static_cast<uint64_t>(cx.exp_limit));
    h.add(static_cast<uint64_t>(cx.heur_cap));
    h.add(cx.no_track_layers);
    h.add(cx.goal_hash);
    h.add(cx.own_hash);
    h.add(cx.corr_on ? cx.corr_hash : 0);
    h.add(sources.size());
    for (int v : sources) h.add(static_cast<uint64_t>(v));
    return h;
}

void GridRouter::key_finish(detail::SeqHash h, int net, bool forbid_on, uint32_t forbid_gen, uint64_t forbid_bars, int rx0,
                            int ry0, int rx1, int ry1, detail::SearchKey& exact, detail::SearchKey& content) const {
    // The barred cells by their generation and how often cells were barred in it, both counted
    // by the context that searches: a replica's generation is not the routing thread's.
    h.add(forbid_on ? (static_cast<uint64_t>(forbid_gen) << 32 | forbid_bars) : 0);
    const detail::GridStamp::Value st = grid_stamp_.window(rx0, ry0, rx1, ry1);
    detail::SeqHash ex = h, co = h;
    ex.add(st.events);
    co.add(st.content);
    // A second, independent hash of the same fields makes each key 128 bits.
    detail::SeqHash ex2(ex.h ^ 0x0123456789abcdefULL), co2(co.h ^ 0xfedcba9876543210ULL);
    ex2.add(st.events ^ static_cast<uint64_t>(net));
    co2.add(st.content ^ static_cast<uint64_t>(net));
    exact = {ex.h, ex2.h};
    content = {co.h, co2.h};
}

void GridRouter::count_repeat(SearchRepeats& r, bool seen_exact, bool seen_content, bool found, long long ex) {
    if (seen_exact) {
        if (found) ++r.repeat_found, r.repeat_found_expansions += ex;
        else ++r.repeat_failed, r.repeat_failed_expansions += ex;
    }
    if (seen_content) {
        if (found) ++r.content_repeat_found, r.content_repeat_found_expansions += ex;
        else ++r.content_repeat_failed, r.content_repeat_failed_expansions += ex;
    }
}

void GridRouter::note_seen(Ctx& cx, const detail::SearchKey& kx, const detail::SearchKey& kc, uint8_t sx, uint8_t sc,
                           bool found, long long expansions) {
    count_repeat(cx.rep, sx != detail::SearchTable::kUnseen, sc != detail::SearchTable::kUnseen, found, expansions);
    seen_exact_.insert(kx, found);
    seen_content_.insert(kc, found);
}

void GridRouter::commit_search_tables() {
    std::vector<Ctx::Seen> all;
    for (auto& c : ctx_) {
        all.insert(all.end(), c.seen_later.begin(), c.seen_later.end());
        c.seen_later.clear();
    }
    // A net of the batch is routed by one worker, in order: a stable sort by net keeps each
    // net's own order, and no order depends on which worker took which net.
    std::stable_sort(all.begin(), all.end(), [](const Ctx::Seen& a, const Ctx::Seen& b) { return a.net < b.net; });
    for (const auto& e : all) {
        seen_exact_.insert(e.exact, e.found);
        seen_content_.insert(e.content, e.found);
    }
}

int GridRouter::search_read_reach() const {
    int r = 0;
    for (const auto& p : plans_) {
        if (!p.routable) continue;
        r = std::max({r, disk_reach(p.track_disk), disk_reach(p.via_disk), disk_reach(p.neck_disk)});
        if (partial_vias_active_) {
            for (const auto& pv : p.partial_vias) r = std::max(r, disk_reach(pv.via_disk));
        }
    }
    return r + 1;
}

void GridRouter::begin_forbid(Ctx& cx) const {
    if (cx.forbid.empty()) {
        if (use_paged_scratch_) cx.forbid.init(nl_, nx_, ny_, &pages_, "forbid");
        else cx.forbid.init_flat(nl_, nx_, ny_, &pages_, "forbid");
    } else if (use_paged_scratch_ && cx.forbid.allocated_tiles() >= cx.limits.forbid_recycle_tiles) {
        cx.forbid.recycle_warm(cx.limits.forbid_retain_bytes, cx.limits.forbid_high_water_bytes);
    }
    if (++cx.forbid_gen == 0) {
        cx.forbid.clear_values();
        cx.forbid_gen = 1;
    }
    if (cx.ov) ++cx.ov->forbid_seq;
    cx.forbid_on = true;
    cx.forbid_any = false;
    cx.forbid_bars = 0;
}

int GridRouter::bar_reverse_conflicts(Ctx& cx, int net, const std::vector<int>& before) {
    if (conflicts(net) > 0) return 0;  // its own crossing: barring won't make it clean
    std::vector<int> cells;
    std::vector<detail::ReverseHit> hits;
    // A vertex of another net conflicts when its disk reaches this net's stamp, which
    // itself reaches past this net's path cells.
    const NetPlan& p = plans_[net];
    const int own = detail::ceil_to_cell(std::max(p.stamp_r, p.via_stamp_r) / g_) + 1;
    int bx[4];
    if (!net_widen_box(net, bx)) return 0;
    for (std::size_t o = 0; o < states_.size(); ++o) {
        if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
        if (!boxes_overlap(net_box_[o].data(), bx)) continue;
        if (before[o] == 0 ? conflicts_in(static_cast<int>(o), bx) == 0 : conflicts(static_cast<int>(o)) <= before[o]) continue;
        cells.clear();
        conflicts(static_cast<int>(o), &cells);
        const NetPlan& op = plans_[o];
        const int reach = std::max({disk_reach(op.track_disk), disk_reach(op.via_disk), disk_reach(op.neck_disk)}) + own;
        for (int v : cells) hits.push_back({v, reach, false});
    }
    if (hits.empty()) return 0;
    // Which hit vertices are vias (copper on every layer) of any other net.
    {
        std::set<int> hs;
        for (const auto& h : hits) hs.insert(h.node);
        std::set<int> vias;
        for (std::size_t o = 0; o < states_.size(); ++o) {
            if (static_cast<int>(o) == net) continue;
            for (const auto& c : states_[o].conns)
                for (std::size_t k = 0; k + 1 < c.nodes.size(); ++k)
                    if (node_l(c.nodes[k + 1]) != node_l(c.nodes[k])) {
                        if (hs.count(c.nodes[k])) vias.insert(c.nodes[k]);
                        if (hs.count(c.nodes[k + 1])) vias.insert(c.nodes[k + 1]);
                    }
        }
        for (auto& h : hits) h.via = vias.count(h.node) > 0;
    }
    std::set<int> terms;
    for (const auto& t : p.terms) terms.insert(t.begin(), t.end());
    const int barred = detail::bar_near_hits(nx_, ny_, states_[net].conns, terms, hits, cx.forbid, cx.forbid_gen);
    if (barred > 0) {
        cx.forbid_any = true;
        ++cx.forbid_bars;
    }
    return barred;
}

bool GridRouter::path_crosses(const Ctx& cx, int net, const std::vector<int>& path) const {
    const NetPlan& p = plans_[net];
    for (std::size_t k = 0; k < path.size(); ++k) {
        const int n = path[k];
        const int l = node_l(n), x = node_x(n), y = node_y(n);
        if (track_occupancy(net, l, x, y, /*narrow=*/false, /*exact_only=*/true, &cx) > 0) return true;
        if (k + 1 < path.size() && node_l(path[k + 1]) != l) {
            if (partial_vias_active_) {
                const int ps = resolve_path_via_padstack(p, path, cx.last_path_vias, k);
                if (ps >= 0 && partial_via_exact_occ(net, ps, x, y, &cx) > 0) return true;
            } else if (via_exact_occ(net, x, y, &cx) > 0) {
                return true;
            }
        }
        if (k > 0) {
            const int a = path[k - 1];
            const int al = node_l(a), ax = node_x(a), ay = node_y(a);
            if (al == l && ax != x && ay != y && segment_exact_conflict(net, l, ax, ay, x, y, p.w, &cx)) return true;
        }
    }
    return false;
}

void GridRouter::fallback_window(const Box& b, int w[4]) const {
    if (!hard_ || exact_hard_) {
        w[0] = 0, w[1] = 0, w[2] = nx_ - 1, w[3] = ny_ - 1;
        return;
    }
    double span = std::max(b.x1 - b.x0, b.y1 - b.y0);
    int m = static_cast<int>(std::max(120.0, 1.5 * span));
    w[0] = std::max(0, static_cast<int>(b.x0) - m);
    w[1] = std::max(0, static_cast<int>(b.y0) - m);
    w[2] = std::min(nx_ - 1, static_cast<int>(b.x1) + m);
    w[3] = std::min(ny_ - 1, static_cast<int>(b.y1) + m);
}

void GridRouter::fallback_window(const Ctx& cx, const Box& b, int w[4]) const {
    if (!is_hard(cx) || is_exact_hard(cx)) {
        w[0] = 0, w[1] = 0, w[2] = nx_ - 1, w[3] = ny_ - 1;
        return;
    }
    double span = std::max(b.x1 - b.x0, b.y1 - b.y0);
    int m = static_cast<int>(std::max(120.0, 1.5 * span));
    w[0] = std::max(0, static_cast<int>(b.x0) - m);
    w[1] = std::max(0, static_cast<int>(b.y0) - m);
    w[2] = std::min(nx_ - 1, static_cast<int>(b.x1) + m);
    w[3] = std::min(ny_ - 1, static_cast<int>(b.y1) + m);
}

int GridRouter::bad_via_in_path(int net, const std::vector<int>& path) const {
    const auto& p = plans_[net];
    std::vector<int> vias;
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        if (node_l(path[k]) == node_l(path[k + 1])) continue;
        int n = path[k];
        for (int v : vias) {
            const double sp = own_via_spacing(p, node_x(n), node_y(n), node_x(v), node_y(v));
            if (len2(node_x(v) - node_x(n), node_y(v) - node_y(n)) * g_ < sp - 1e-9) return n;
        }
        vias.push_back(n);
    }
    return -1;
}

}  // namespace kr::grid_router

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kr::detail {

std::vector<int> detect_local_ccd_cpus(int max_cores) {
    std::vector<int> cpus;
#ifdef _WIN32
    if (GetActiveProcessorGroupCount() != 1) return cpus;
    PROCESSOR_NUMBER pn{};
    GetCurrentProcessorNumberEx(&pn);
    const WORD my_group = pn.Group;
    const KAFFINITY my_bit = KAFFINITY{1} << pn.Number;

    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &len);
    if (len == 0) return cpus;
    std::vector<uint8_t> buf(len);
    if (!GetLogicalProcessorInformationEx(RelationCache,
                                          reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),
                                          &len)) {
        return cpus;
    }
    KAFFINITY l3_mask = 0;
    for (DWORD off = 0; off < len;) {
        auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + off);
        if (info->Relationship == RelationCache && info->Cache.Level == 3) {
            const WORD gcount = info->Cache.GroupCount > 0 ? info->Cache.GroupCount : WORD{1};
            for (WORD g = 0; g < gcount; ++g) {
                const GROUP_AFFINITY& ga = info->Cache.GroupMasks[g];
                if (ga.Group == my_group && (ga.Mask & my_bit) != 0) {
                    l3_mask = ga.Mask;
                    break;
                }
            }
            if (l3_mask != 0) break;
        }
        if (info->Size == 0) break;
        off += info->Size;
    }
    if (l3_mask == 0) return cpus;

    DWORD clen = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &clen);
    if (clen == 0) return cpus;
    std::vector<uint8_t> cbuf(clen);
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
                                          reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(cbuf.data()),
                                          &clen)) {
        return cpus;
    }
    std::vector<int> others;
    for (DWORD off = 0; off < clen;) {
        auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(cbuf.data() + off);
        if (info->Relationship == RelationProcessorCore) {
            for (WORD g = 0; g < info->Processor.GroupCount; ++g) {
                const GROUP_AFFINITY& ga = info->Processor.GroupMask[g];
                if (ga.Group != my_group) continue;
                const KAFFINITY inter = ga.Mask & l3_mask;
                if (inter == 0) continue;
                if ((inter & my_bit) != 0) {
                    cpus.push_back(static_cast<int>(pn.Number));
                } else {
                    const int first_cpu = static_cast<int>(std::countr_zero(static_cast<uint64_t>(inter)));
                    others.push_back(first_cpu);
                }
            }
        }
        if (info->Size == 0) break;
        off += info->Size;
    }
    std::sort(others.begin(), others.end());
    for (int c : others) {
        if (static_cast<int>(cpus.size()) >= max_cores) break;
        cpus.push_back(c);
    }
    if (cpus.size() < 2) cpus.clear();
#else
    (void)max_cores;
#endif
    return cpus;
}

uint64_t pin_thread_to_cpu(int cpu) noexcept {
#ifdef _WIN32
    if (cpu >= 0 && cpu < 64) {
        return static_cast<uint64_t>(SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR{1} << cpu));
    }
#else
    (void)cpu;
#endif
    return 0;
}

void restore_thread_affinity(uint64_t mask) noexcept {
#ifdef _WIN32
    if (mask != 0) {
        SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(mask));
    }
#else
    (void)mask;
#endif
}

}  // namespace kr::detail
