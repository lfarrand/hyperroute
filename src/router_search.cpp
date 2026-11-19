// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// A*: the search itself, corridors, and routing a net connection by connection.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

bool GridRouter::wire_ok(int l, int x, int y, const std::vector<Offset>& disk) const {
    for (const auto& o : disk) {
        int xx = x + o.dx, yy = y + o.dy;
        if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) return false;
        if (wire_block_[idx(l, xx, yy)]) return false;
    }
    return true;
}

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
    Box q;
    q.add(a);
    q.add(b);
    int32_t res = kFree;
    index_.query(q.inflated(reach), cx.qs, [&](int i) {
        if (res == kBlocked) return;
        const StaticItem& it = items_[i];
        if (it.layer >= 0 && it.layer != l) return;
        if (it.kind == StaticItem::Kind::ViaKeepout) return;
        double need = it.kind == StaticItem::Kind::Edge      ? opt_.edge_clearance_um + w_def_ / 2
                      : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout) ? c_def_ + sx_ + w_def_ / 2
                                                             : std::max(it.clearance, c_def_ + sx_) + w_def_ / 2;
        if (dist_segment_shape(a, b, it.shape) >= need - 1e-6) return;
        int owner = ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net >= 0)
                        ? it.net
                        : -1;
        if (owner < 0 || (res != kFree && res != owner))
            res = kBlocked;
        else
            res = owner;
    });
    if (v) v->store(res, std::memory_order_relaxed);
    return res;
}

bool GridRouter::exact_ok(Ctx& cx, int net, int layer, Vec2 a, Vec2 b, double width) const {
    ++cx.exact_checks;
    const NetPlan& p = plans_[net];
    const double w = width > 0 ? width : p.w;
    // Query far enough for the largest clearance any obstacle may demand.
    double reach = std::max({p.c + sx_, opt_.edge_clearance_um, c_def_ + sx_, max_item_clearance_}) + w / 2 + 2 * g_;
    bool ok = true;
    Box qq;
    qq.add(a);
    qq.add(b);
    qq = qq.inflated(reach);
    index_.query(qq, cx.qs, [&](int i) {
        if (!ok) return;
        const StaticItem& it = items_[i];
        if (it.layer >= 0 && it.layer != layer) return;
        if (it.kind == StaticItem::Kind::ViaKeepout) return;
        if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper) && it.net == net) return;
        double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w / 2
                      : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout) ? p.c + sx_ + w / 2
                                                             : std::max(p.c + sx_, it.clearance) + w / 2;
        if (dist_segment_shape(a, b, it.shape) < need - 1e-6) ok = false;
    });
    if (!ok) return false;
    if (!b_.boundaries.empty() && (!b_.inside_outline(a) || !b_.inside_outline(b))) return false;
    return true;
}

void GridRouter::allocate() {
    std::size_t n = static_cast<std::size_t>(nl_) * nx_ * ny_;
    count_.assign(n, 0);
    count_m_.assign(n, 0);
    stamp_gen_.assign(n, 0);
    stamp_gen_m_.assign(n, 0);
    hist_.assign(n, 0.0f);
    // Each worker needs full-grid search state; size the pool to the hardware and the budget.
    std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
    double per_ctx = static_cast<double>(n) * (4 + 4 + 1 + 4 + 4 + 4 + 4 + 4) + static_cast<double>(layer_cells) * (4 + 4 + 2);
    int want = opt_.threads > 0 ? opt_.threads : static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    // No more contexts than can ever be busy: a batch holds at most batch_size nets.
    int routable = 0;
    for (const auto& p : plans_) routable += p.routable ? 1 : 0;
    want = std::min({want, std::max(1, opt_.batch_size), std::max(1, routable)});
    // Only ctx_[0] runs penalised searches (endgame, second chance, explain), and it alone
    // allocates the full-grid `forbid` array (4 bytes a node) on first use: reserve that
    // once from the budget rather than per context.
    const double budget = opt_.max_scratch_mb * 1048576.0 - static_cast<double>(n) * 4;
    int fit = static_cast<int>(std::max(1.0, budget / per_ctx));
    threads_ = std::max(1, std::min({want, fit, 256}));
    ctx_.clear();
    ctx_.resize(static_cast<std::size_t>(threads_));
    for (auto& w : ctx_) init_ctx(w);
}

void GridRouter::init_ctx(Ctx& cx) const {
    std::size_t n = static_cast<std::size_t>(nl_) * nx_ * ny_;
    cx.gcost.assign(n, 0.0f);
    cx.parent.assign(n, -1);
    cx.dir.assign(n, kDirNone);
    cx.seen.assign(n, 0);
    cx.target.assign(n, 0);
    cx.goal.assign(n, 0);
    cx.term.assign(n, 0);
    cx.neck.assign(n, 0);
    std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
    cx.via_seen.assign(layer_cells, 0);
    cx.own_via.assign(layer_cells, 0);
    cx.via_occ.assign(layer_cells, 0);
    if (cf_ > 0) {
        std::size_t cn = static_cast<std::size_t>(nl_) * cnx_ * cny_;
        cx.cgcost.assign(cn, 0.0f);
        cx.cparent.assign(cn, -1);
        cx.cseen.assign(cn, 0);
        cx.cgoal.assign(cn, 0);
        cx.corr.assign(static_cast<std::size_t>(cnx_) * cny_, 0);
    }
}

bool GridRouter::static_ok(int net, int l, int x, int y, const std::vector<Offset>& disk) const {
    for (const auto& o : disk) {
        int xx = x + o.dx, yy = y + o.dy;
        if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) return false;
        int32_t s = static_[idx(l, xx, yy)];
        if (s != kFree && s != net) return false;
    }
    return true;
}

int GridRouter::occupancy(int l, int x, int y, const std::vector<Offset>& disk) const {
    const std::vector<uint16_t>& cnt = hard_ ? count_m_ : count_;
    int best = 0;
    for (const auto& o : disk) {
        int xx = x + o.dx, yy = y + o.dy;
        if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
        best = std::max(best, static_cast<int>(cnt[idx(l, xx, yy)]));
    }
    return best;
}

int GridRouter::occupancy_exact(int l, int x, int y, const std::vector<Offset>& disk) const {
    int best = 0;
    for (const auto& o : disk) {
        int xx = x + o.dx, yy = y + o.dy;
        if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
        best = std::max(best, static_cast<int>(count_[idx(l, xx, yy)]));
    }
    return best;
}

bool GridRouter::track_ok(const Ctx& cx, int net, int n) const {
    if (is_term(cx, n)) return true;
    int l = node_l(n), x = node_x(n), y = node_y(n);
    const NetPlan& p = plans_[net];
    const auto& disk = (p.has_neck && in_neck(cx, n)) ? p.neck_disk : p.track_disk;
    return static_ok(net, l, x, y, disk) && wire_ok(l, x, y, disk);
}

int GridRouter::via_check(Ctx& cx, int net, int x, int y) {
    std::size_t c = static_cast<std::size_t>(y) * nx_ + x;
    if (cx.via_seen[c] == cx.search_gen) return cx.via_occ[c] == 0xFFFF ? -1 : cx.via_occ[c];
    cx.via_seen[c] = cx.search_gen;
    ++cx.via_checks;
    const NetPlan& p = plans_[net];
    const ViaClass& vc = via_classes_[p.via_class];
    bool ok = !no_via_[c];
    // Static part: cached as "clear for every net" away from obstacles; exact per-net check otherwise.
    if (ok && !vc.free[c])
        for (int l = 0; ok && l < nl_; ++l) ok = static_ok(net, l, x, y, p.via_disk);
    int occ = 0;
    // Occupancy only matters when it can change the outcome: never while sharing is free
    // (pres_ == 0), and in no-sharing mode the first hit decides.
    if (ok && (hard_ || pres_ > 0)) {
        const std::vector<uint16_t>& cnt = hard_ ? count_m_ : count_;
        const std::size_t layer_cells = static_cast<std::size_t>(nx_) * ny_;
        const bool interior = x >= vc.r && y >= vc.r && x < nx_ - vc.r && y < ny_ - vc.r;
        for (int l = 0; l < nl_ && !(hard_ && occ > 0); ++l) {
            if (interior) {
                const std::size_t base = l * layer_cells + c;
                for (int o : vc.lin) {
                    int v = cnt[base + o];
                    if (v > occ) {
                        occ = v;
                        if (hard_) break;
                    }
                }
            } else {
                occ = std::max(occ, occupancy(l, x, y, p.via_disk));
            }
        }
    }
    cx.via_occ[c] = ok ? static_cast<uint16_t>(std::min(occ, 0xFFFE)) : 0xFFFF;
    return ok ? occ : -1;
}

float GridRouter::node_cost(int n, int occ) const {
    return (1.0f + hist_[n]) * (1.0f + pres_ * static_cast<float>(occ));
}

bool GridRouter::search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1, int ry1,
                        std::vector<int>& path) {
    if (cx.clipped) {
        rx0 = std::max(rx0, cx.clip[0]);
        ry0 = std::max(ry0, cx.clip[1]);
        rx1 = std::min(rx1, cx.clip[2]);
        ry1 = std::min(ry1, cx.clip[3]);
        if (rx0 > rx1 || ry0 > ry1) return false;
    }
    const long long e0 = cx.expansions;
    const bool found = search_window(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path);
    if (opt_.profile_searches > 0) {
        SearchRec r;
        r.expansions = cx.expansions - e0;
        r.window = static_cast<long long>(rx1 - rx0 + 1) * (ry1 - ry0 + 1);
        r.path = found ? static_cast<int>(path.size()) : 0;
        r.net = net;
        r.phase = phase_index_;
        r.found = found;
        r.corridor = cx.corr_on;
        keep_top(cx.top, r, static_cast<std::size_t>(opt_.profile_searches));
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

bool GridRouter::search_window(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1,
                               int ry1, std::vector<int>& path) {
    ++cx.search_gen;
    if (cx.search_gen == 0) {
        std::fill(cx.seen.begin(), cx.seen.end(), 0);
        std::fill(cx.via_seen.begin(), cx.via_seen.end(), 0);
        cx.search_gen = 1;
    }
    const NetPlan& p = plans_[net];
    ++cx.searches;
    // Binary heap on a buffer reused across searches (same ordering as std::priority_queue).
    std::vector<QItem>& open = cx.heap;
    open.clear();
    auto push = [&open](QItem q) {
        open.push_back(q);
        std::push_heap(open.begin(), open.end());
    };
    const double hw = opt_.astar_weight;
    auto h = [&tbox, hw](int x, int y) {
        double dx = tbox.x0 - x > 0 ? tbox.x0 - x : (x - tbox.x1 > 0 ? x - tbox.x1 : 0.0);
        double dy = tbox.y0 - y > 0 ? tbox.y0 - y : (y - tbox.y1 > 0 ? y - tbox.y1 : 0.0);
        double mn = dx < dy ? dx : dy, mx = dx < dy ? dy : dx;
        return static_cast<float>((mx - mn + mn * kSqrt2) * hw);
    };
    // Single-cell checks (default-class nets) skip the disk loops; neighbours are
    // already inside the search window, which is inside the grid.
    const bool single = p.track_disk.size() == 1 && p.track_disk[0].dx == 0 && p.track_disk[0].dy == 0;
    const std::vector<uint16_t>& cnt = hard_ ? count_m_ : count_;
    float bend_tab[9][8];
    for (int a = 0; a < 9; ++a)
        for (int d = 0; d < 8; ++d) {
            float bc = static_cast<float>(opt_.bend_cost);
            int diff = std::abs(a - d);
            diff = std::min(diff, 8 - diff);
            bend_tab[a][d] = (a >= 8 || a == d) ? 0.0f : diff == 1 ? bc : diff == 2 ? 2 * bc : 8 * bc;
        }
    for (int s : sources) {
        int x = node_x(s), y = node_y(s);
        if (x < rx0 || x > rx1 || y < ry0 || y > ry1) continue;
        // Start cells are subject to the same sharing rules as any other cell.
        int occ = occupancy(node_l(s), x, y, (p.has_neck && in_neck(cx, s)) ? p.neck_disk : p.track_disk);
        if (hard_ && occ > 0) continue;
        cx.seen[s] = cx.search_gen;
        cx.gcost[s] = node_cost(s, occ) - 1.0f;
        cx.parent[s] = -1;
        cx.dir[s] = kDirNone;
        push({h(x, y), s});
    }
    const int layer_stride = nx_ * ny_;
    while (!open.empty()) {
        std::pop_heap(open.begin(), open.end());
        QItem top = open.back();
        open.pop_back();
        int n = top.node;
        int x = node_x(n), y = node_y(n), l = node_l(n);
        float gn = cx.gcost[n];
        if (top.f > gn + h(x, y) + 1e-4f) continue;  // stale entry
        ++cx.expansions;
        if (cx.goal[n] == cx.goal_gen) {
            path.clear();
            for (int c = n; c >= 0; c = cx.parent[c]) path.push_back(c);
            std::reverse(path.begin(), path.end());
            return true;
        }
        uint8_t pd = cx.dir[n];
        const bool term_n = is_term(cx, n);
        const bool tracks_here = !(cx.no_track_layers & (1u << l));
        const bool near_n = near_[n] != 0;
        const float* bend_row = bend_tab[pd < 8 ? pd : 8];
        for (int d = 0; d < 8 && tracks_here; ++d) {
            int xx = x + kDx[d], yy = y + kDy[d];
            if (xx < rx0 || xx > rx1 || yy < ry0 || yy > ry1) continue;
            if (cx.corr_on && cx.corr[static_cast<std::size_t>(yy / cf_) * cnx_ + xx / cf_] != cx.corr_gen) continue;
            int nb = n + kDy[d] * nx_ + kDx[d];
            if (cx.forbid_on && cx.forbid[nb] == cx.forbid_gen) continue;
            const bool term_nb = is_term(cx, nb);
            // Inside a neck-down zone the net uses the narrow width (and its own clearance).
            const bool narrow_nb = p.has_neck && in_neck(cx, nb);
            const bool narrow_seg = narrow_nb || (p.has_neck && in_neck(cx, n));
            const auto& disk = narrow_nb ? p.neck_disk : p.track_disk;
            const bool one = narrow_nb ? (p.neck_disk.size() == 1) : single;
            // Narrow segments next to obstacles are checked exactly (net width + clearance):
            // the conservative disk is too coarse at fine pitch, where neck-down is needed.
            // Tracks with a padded disk (wider class, or narrow with a higher clearance) are
            // checked exactly near obstacles: the padded disk is too coarse to pass between
            // pins it really fits between (e.g. a 0.5 mm power track through a 0.1" PGA).
            const bool exact_narrow = !one && (near_wide_.empty() ? (narrow_seg && (near_n || near_[nb]))
                                                                  : (near_wide_[n] || near_wide_[nb]));
            if (!term_nb && !exact_narrow) {
                if (one) {
                    int32_t s = static_[nb];
                    if ((s != kFree && s != net) || wire_block_[nb]) continue;
                } else if (!static_ok(net, l, xx, yy, disk) || !wire_ok(l, xx, yy, disk)) {
                    continue;
                }
            }
            if (term_n || term_nb || exact_narrow) {
                if (!exact_ok(cx, net, l, center(x, y), center(xx, yy), narrow_seg ? w_def_ : p.w)) continue;
            } else if ((narrow_seg ? p.neck_exact_edges : p.exact_edges) && (near_n || near_[nb])) {
                int32_t bl = edge_blocker(cx, n, d);
                if (bl != kFree && bl != net) continue;
            }
            int occ = one ? static_cast<int>(cnt[nb]) : occupancy(l, xx, yy, disk);
            if (hard_ && occ > 0) continue;
            float step = dir_step_[l][d];
            float cost = step * node_cost(nb, occ);
            cost += bend_row[d];
            float ng = gn + cost;
            if (cx.seen[nb] != cx.search_gen || ng < cx.gcost[nb]) {
                cx.seen[nb] = cx.search_gen;
                cx.gcost[nb] = ng;
                cx.parent[nb] = n;
                cx.dir[nb] = static_cast<uint8_t>(d);
                push({ng + h(xx, yy), nb});
            }
        }
        if (p.via >= 0 && nl_ > 1 && pd != kDirVia && cx.own_via[static_cast<std::size_t>(y) * nx_ + x] != cx.own_via_gen) {
            // memoised legality first; the parent-chain walk only for legal sites
            int occ = via_check(cx, net, x, y);
            if (occ >= 0 && !(hard_ && occ > 0) && !recent_via_near(cx, n, x, y, p.via_spacing)) {
                for (int l2 = 0; l2 < nl_; ++l2) {
                    if (l2 == l) continue;
                    int nb = n + (l2 - l) * layer_stride;
                    if (cx.forbid_on && cx.forbid[nb] == cx.forbid_gen) continue;
                    if (!track_ok(cx, net, nb)) continue;
                    int tocc = occupancy(l2, x, y, (p.has_neck && in_neck(cx, nb)) ? p.neck_disk : p.track_disk);
                    if (hard_ && tocc > 0) continue;
                    float ng = gn + static_cast<float>(via_cost_) * node_cost(nb, std::max(occ, tocc));
                    if (cx.seen[nb] != cx.search_gen || ng < cx.gcost[nb]) {
                        cx.seen[nb] = cx.search_gen;
                        cx.gcost[nb] = ng;
                        cx.parent[nb] = n;
                        cx.dir[nb] = kDirVia;
                        push({ng + h(x, y), nb});
                    }
                }
            }
        }
    }
    return false;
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
                for (int x = x0; x <= x1; ++x) cx.neck[idx(l, x, y)] = cx.neck_gen;
        }
    }
}

bool GridRouter::recent_via_near(const Ctx& cx, int n, int x, int y, double spacing) const {
    int steps = static_cast<int>(std::ceil(spacing / g_)) + 2;
    for (int c = n; c >= 0 && steps-- > 0; c = cx.parent[c])
        if (cx.dir[c] == kDirVia && len2(node_x(c) - x, node_y(c) - y) * g_ < spacing) return true;
    return false;
}

void GridRouter::mark_own_vias(Ctx& cx, int net, const std::vector<int>& path) {
    const NetPlan& p = plans_[net];
    auto disk = disk_offsets(p.via_spacing, g_);
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        if (node_l(path[k]) == node_l(path[k + 1])) continue;
        int x = node_x(path[k]), y = node_y(path[k]);
        for (const auto& o : disk) {
            int xx = x + o.dx, yy = y + o.dy;
            if (xx < 0 || yy < 0 || xx >= nx_ || yy >= ny_) continue;
            if (len2(o.dx, o.dy) * g_ >= p.via_spacing - 1e-9) continue;
            cx.own_via[static_cast<std::size_t>(yy) * nx_ + xx] = cx.own_via_gen;
        }
    }
}

void GridRouter::route_net_from(Ctx& cx, int net, std::vector<Conn> seed_conns, std::vector<uint8_t> seed_pads) {
    NetState& st = states_[net];
    const NetPlan& p = plans_[net];
    st.conns.clear();
    st.junctions.clear();
    const auto& terms = p.terms;
    std::size_t np = terms.size();
    if (st.unreachable.size() != np) st.unreachable.assign(np, 0);
    st.connections = static_cast<int>(np) - 1;
    st.routed = 0;
    ++cx.term_gen;
    ++cx.target_gen;
    ++cx.own_via_gen;
    if (cx.term_gen == 0 || cx.target_gen == 0 || cx.own_via_gen == 0) {
        std::fill(cx.term.begin(), cx.term.end(), 0);
        std::fill(cx.target.begin(), cx.target.end(), 0);
        std::fill(cx.own_via.begin(), cx.own_via.end(), 0);
        cx.term_gen = cx.target_gen = cx.own_via_gen = 1;
    }
    for (const auto& t : terms)
        for (int n : t) cx.term[n] = cx.term_gen;
    if (++cx.neck_gen == 0) {
        std::fill(cx.neck.begin(), cx.neck.end(), 0);
        cx.neck_gen = 1;
    }
    if (p.has_neck) mark_neck_zone(cx, net);
    if (p.fanout) {
        route_fanout(cx, net);
        return;
    }

    // Prim order over pad positions.
    const Net& bn = b_.nets[net];
    std::vector<bool> in_tree(np, false);    // visited: in the tree, or tried and failed
    std::vector<uint8_t> connected(np, 0);  // in the tree
    std::vector<int> tree_nodes;
    auto add_target = [&](int n) {
        if (cx.target[n] == cx.target_gen) return;
        cx.target[n] = cx.target_gen;
        tree_nodes.push_back(n);
    };
    std::vector<Vec2> tree_pts;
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
            tree_pts.push_back(b_.pads[bn.pads[m]].pos);
        }
    };
    std::size_t in_count = 0;
    if (!seed_pads.empty()) {
        for (std::size_t k = 0; k < np; ++k)
            if (seed_pads[k] && !terms[k].empty()) {
                ++in_count;
                join(k);
            }
        for (auto& c : seed_conns) {
            mark_own_vias(cx, net, c.nodes);
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
            for (int n : c.nodes) add_target(n);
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
        if (first == np) {
            st.routed = routed_count(net, connected);
            return;
        }
        join(first);
    }
    for (;;) {
        // choose the closest pad not yet in the tree
        std::size_t best = np;
        double bd = 1e300;
        for (std::size_t k = 0; k < np; ++k) {
            if (in_tree[k]) continue;
            Vec2 pp = b_.pads[bn.pads[k]].pos;
            for (auto tp : tree_pts) {
                double d = norm(pp - tp);
                if (d < bd) {
                    bd = d;
                    best = k;
                }
            }
        }
        if (best == np) break;
        in_tree[best] = true;
        const std::vector<int>& src = group_terms(best);
        if (src.empty()) continue;
        if (out_of_time()) continue;  // remaining connections stay unrouted
        // Already touching the tree (overlapping pads)?
        bool touching = false;
        for (int n : src)
            if (cx.target[n] == cx.target_gen) touching = true;
        std::vector<int> path;
        bool ok = touching;
        if (!ok && !st.unreachable[best]) {
            ok = route_connection(cx, net, src, tree_nodes, path);
            if (!ok && cx.clipped) cx.clip_failed = true;
            else if (!ok && detail::may_mark_unreachable(hard_, cx.forbid_on, cx.forbid_any)) st.unreachable[best] = 1;
        }
        if (ok) {
            if (!path.empty()) {
                mark_own_vias(cx, net, path);
                st.junctions.push_back(path.back());
                st.junctions.push_back(path.front());
                for (int n : path) add_target(n);
                std::vector<uint8_t> narrow(path.size(), 0);
                if (p.has_neck)
                    for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                st.conns.push_back({std::move(path), std::move(narrow)});
            }
            join(best);
        }
    }
    st.routed = routed_count(net, connected);
}

void GridRouter::route_fanout(Ctx& cx, int net) {
    NetState& st = states_[net];
    const NetPlan& p = plans_[net];
    st.connections = p.fanout_count;
    st.routed = p.existing;  // pads existing copper already takes to the pour (incremental)
    const int reach = std::max(4, static_cast<int>(std::ceil(opt_.plane_fanout_um / g_)));
    const double via_r = p.via >= 0 ? b_.vias[p.via].diameter / 2 : 0;
    const double inset = via_r + p.c + sx_;
    auto far_inside = [&](Vec2 c, const std::vector<Vec2>& poly) {
        for (std::size_t i = 0; i < poly.size(); ++i)
            if (dist_point_shape(c, Shape::capsule(poly[i], poly[(i + 1) % poly.size()], 0)) < inset) return false;
        return true;
    };
    uint32_t plane_mask = 0;
    for (const auto& pl : b_.planes)
        if (pl.net == net && pl.layer < 32) plane_mask |= 1u << pl.layer;
    const Net& bn = b_.nets[net];
    for (std::size_t k = 0; k < p.terms.size(); ++k) {
        if (!p.fanout_pad[k] || p.terms[k].empty() || out_of_time()) continue;
        if (k < p.fanout_existing.size() && p.fanout_existing[k]) continue;
        if (!hard_ && st.unreachable[k]) continue;
        const Pad& pad = b_.pads[bn.pads[k]];
        // The via must be within plane_fanout_um of the pad's copper (the box below is
        // only a search bound).
        auto near_pad = [&](Vec2 c) {
            for (const auto& cs : pad.copper)
                if (dist_point_shape(c, cs.shape) <= opt_.plane_fanout_um) return true;
            return false;
        };
        Box pb;
        for (int t : p.terms[k]) pb.add(Vec2{static_cast<double>(node_x(t)), static_cast<double>(node_y(t))});
        int x0 = std::max(0, static_cast<int>(pb.x0) - reach), x1 = std::min(nx_ - 1, static_cast<int>(pb.x1) + reach);
        int y0 = std::max(0, static_cast<int>(pb.y0) - reach), y1 = std::min(ny_ - 1, static_cast<int>(pb.y1) + reach);
        if (++cx.goal_gen == 0) {
            std::fill(cx.goal.begin(), cx.goal.end(), 0);
            cx.goal_gen = 1;
        }
        int goals = 0;
        for (const auto& pl : b_.planes) {
            if (pl.net != net) continue;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    Vec2 c = center(x, y);
                    if (!near_pad(c) || !point_in_polygon(c, pl.outline) || !far_inside(c, pl.outline)) continue;
                    bool in_hole = false;
                    for (const auto& w : pl.windows)
                        if (point_in_polygon(c, w) || !far_inside(c, w)) in_hole = true;
                    if (in_hole) continue;
                    cx.goal[idx(pl.layer, x, y)] = cx.goal_gen;
                    ++goals;
                }
        }
        std::vector<int> path;
        bool ok = false;
        Box all{static_cast<double>(x0), static_cast<double>(y0), static_cast<double>(x1), static_cast<double>(y1)};
        // No tracks on the pour layers: a goal there is only reached by a via landing on it,
        // so the via itself sits at a checked site.
        cx.no_track_layers = plane_mask;
        for (int attempt = 0; goals > 0 && attempt < 32; ++attempt) {
            if (!search(cx, net, p.terms[k], all, x0, y0, x1, y1, path)) break;
            int bad = bad_via_in_path(net, path);
            if (bad < 0) {
                ok = true;
                break;
            }
            cx.own_via[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = cx.own_via_gen;
        }
        cx.no_track_layers = 0;
        if (!ok) {
            if (cx.clipped) cx.clip_failed = true;
            else if (detail::may_mark_unreachable(hard_, cx.forbid_on, cx.forbid_any)) st.unreachable[k] = 1;
            continue;
        }
        ++st.routed;
        mark_own_vias(cx, net, path);
        st.junctions.push_back(path.front());
        st.junctions.push_back(path.back());
        std::vector<uint8_t> narrow(path.size(), 0);
        if (p.has_neck)
            for (std::size_t q = 0; q < path.size(); ++q) narrow[q] = in_neck(cx, path[q]) ? 1 : 0;
        st.conns.push_back({std::move(path), std::move(narrow)});
    }
}

bool GridRouter::make_corridor(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree, int win[4]) {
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
        gb.add(Vec2{static_cast<double>(node_x(n) / cf_), static_cast<double>(node_y(n) / cf_)});
    }
    auto h = [&gb](int X, int Y) {
        double dx = std::max({0.0, gb.x0 - X, X - gb.x1}), dy = std::max({0.0, gb.y0 - Y, Y - gb.y1});
        return static_cast<float>(std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy));
    };
    const uint32_t pass = static_cast<uint32_t>(cf_);  // at least a row's worth of free cells
    std::vector<QItem>& open = cx.cheap;
    open.clear();
    for (int t : pad_terms) {
        int c = cnode(t);
        if (cx.cseen[c] == cx.cseen_gen) continue;
        cx.cseen[c] = cx.cseen_gen;
        cx.cgcost[c] = 0;
        cx.cparent[c] = -1;
        open.push_back({h(node_x(t) / cf_, node_y(t) / cf_), c});
        std::push_heap(open.begin(), open.end());
    }
    const float via_c = static_cast<float>(via_cost_ / cf_);
    int found = -1;
    while (!open.empty()) {
        std::pop_heap(open.begin(), open.end());
        QItem top = open.back();
        open.pop_back();
        int c = top.node, L = c / cl, Y = (c % cl) / cnx_, X = c % cnx_;
        float gc = cx.cgcost[c];
        if (top.f > gc + h(X, Y) + 1e-4f) continue;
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
            open.push_back({ng + h(NX, NY), nc});
            std::push_heap(open.begin(), open.end());
        };
        for (int d = 0; d < 8; ++d) {
            int NX = X + kDx[d], NY = Y + kDy[d];
            if (NX < cx0 || NX > cx1 || NY < cy0 || NY > cy1) continue;
            int nc = (L * cny_ + NY) * cnx_ + NX;
            if (cfree_[nc] < pass && cx.cgoal[nc] != cx.cgoal_gen) continue;
            relax(nc, gc + ((d & 1) ? static_cast<float>(kSqrt2) : 1.0f), NX, NY);
        }
        if (p.via >= 0 && cfree_[c] >= pass)
            for (int L2 = 0; L2 < nl_; ++L2) {
                if (L2 == L) continue;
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
    for (int c = found; c >= 0; c = cx.cparent[c]) {
        int Y = (c % cl) / cnx_, X = c % cnx_;
        for (int dy = -kCorridorR; dy <= kCorridorR; ++dy)
            for (int dx = -kCorridorR; dx <= kCorridorR; ++dx) {
                int XX = X + dx, YY = Y + dy;
                if (XX < 0 || YY < 0 || XX >= cnx_ || YY >= cny_) continue;
                cx.corr[static_cast<std::size_t>(YY) * cnx_ + XX] = cx.corr_gen;
                bx0 = std::min(bx0, XX), by0 = std::min(by0, YY), bx1 = std::max(bx1, XX), by1 = std::max(by1, YY);
            }
    }
    win[0] = bx0 * cf_;
    win[1] = by0 * cf_;
    win[2] = std::min(nx_ - 1, (bx1 + 1) * cf_ - 1);
    win[3] = std::min(ny_ - 1, (by1 + 1) * cf_ - 1);
    return true;
}

bool GridRouter::corridor_search(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, const std::vector<int>& pad_terms,
                                 const std::vector<int>& tree, std::vector<int>& path) {
    if (cf_ == 0) return false;
    int win[4];
    ++cx.corridor_searches;
    if (!make_corridor(cx, net, pad_terms, tree, win)) return false;
    cx.corr_on = true;
    bool ok = search(cx, net, sources, tbox, win[0], win[1], win[2], win[3], path);
    cx.corr_on = false;
    if (ok) ++cx.corridor_hits;
    return ok;
}

bool GridRouter::route_connection(Ctx& cx, int net, const std::vector<int>& pad_terms, const std::vector<int>& tree, std::vector<int>& path) {
    ++cx.goal_gen;
    if (cx.goal_gen == 0) {
        std::fill(cx.goal.begin(), cx.goal.end(), 0);
        cx.goal_gen = 1;
    }
    Box pbox;
    for (int t : pad_terms) {
        cx.goal[t] = cx.goal_gen;
        pbox.add(Vec2{static_cast<double>(node_x(t)), static_cast<double>(node_y(t))});
    }
    auto dist_to_pad = [&](int n) {
        double dx = std::max({0.0, pbox.x0 - node_x(n), node_x(n) - pbox.x1});
        double dy = std::max({0.0, pbox.y0 - node_y(n), node_y(n) - pbox.y1});
        return std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy);
    };
    double dmin = 1e300;
    for (int n : tree) dmin = std::min(dmin, dist_to_pad(n));
    std::vector<int> near_tree;
    Box sb = pbox;
    for (int n : tree)
        if (dist_to_pad(n) <= dmin * 1.5 + 40) {
            near_tree.push_back(n);
            sb.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
        }
    double span = std::max(sb.x1 - sb.x0, sb.y1 - sb.y0);
    int margin = static_cast<int>(std::max(30.0, 0.5 * span));
    int rx0 = std::max(0, static_cast<int>(sb.x0) - margin), rx1 = std::min(nx_ - 1, static_cast<int>(sb.x1) + margin);
    int ry0 = std::max(0, static_cast<int>(sb.y0) - margin), ry1 = std::min(ny_ - 1, static_cast<int>(sb.y1) + margin);
    bool full = rx0 == 0 && ry0 == 0 && rx1 == nx_ - 1 && ry1 == ny_ - 1 && near_tree.size() == tree.size();
    // A* may re-open nodes, so the in-search via spacing test is advisory: re-check the
    // final path and forbid the offending via site until the path is clean.
    // Forward search (pad -> tree) explores less when the tree's bounding box is a good
    // heuristic; for sprawling trees (GND...) the box says "distance 0" and A* degrades to
    // Dijkstra, so search backwards from the nearby tree to the pad instead.
    Box tb;
    for (int n : tree) tb.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
    double box_d = std::max({0.0, tb.x0 - pbox.x1, pbox.x0 - tb.x1, tb.y0 - pbox.y1, pbox.y0 - tb.y1});
    bool forward = box_d >= 0.5 * dmin || dmin < 80;
    if (forward) {
        ++cx.goal_gen;
        if (cx.goal_gen == 0) {
            std::fill(cx.goal.begin(), cx.goal.end(), 0);
            cx.goal_gen = 1;
        }
        for (int n : tree) cx.goal[n] = cx.goal_gen;
        Box sb2 = tb;
        sb2.add(pbox);
        double sp2 = std::max(sb2.x1 - sb2.x0, sb2.y1 - sb2.y0);
        int mg = static_cast<int>(std::max(30.0, 0.5 * sp2));
        int ax0 = std::max(0, int(sb2.x0) - mg), ax1 = std::min(nx_ - 1, int(sb2.x1) + mg);
        int ay0 = std::max(0, int(sb2.y0) - mg), ay1 = std::min(ny_ - 1, int(sb2.y1) + mg);
        for (int attempt = 0; attempt < 32; ++attempt) {
            // Large windows: try the corridor first, it is far cheaper when it works.
            const bool big = static_cast<double>(ax1 - ax0 + 1) * (ay1 - ay0 + 1) > kCorridorFirstCells;
            bool found = big && corridor_search(cx, net, pad_terms, tb, pad_terms, tree, path);
            if (!found) found = search(cx, net, pad_terms, tb, ax0, ay0, ax1, ay1, path);
            if (!found && !big) found = corridor_search(cx, net, pad_terms, tb, pad_terms, tree, path);
            if (!found) {
                int w[4];
                fallback_window(sb2, w);
                found = search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], path);
            } else if (penalised() && want_clean_ && path_crosses(net, path)) {
                // A crossing path from a corridor or window: a legal detour beyond it may exist.
                int w[4];
                fallback_window(sb2, w);
                std::vector<int> alt;
                if (search(cx, net, pad_terms, tb, w[0], w[1], w[2], w[3], alt) && !path_crosses(net, alt)) path.swap(alt);
            }
            if (!found) return false;
            int bad = bad_via_in_path(net, path);
            if (bad < 0) return true;
            cx.own_via[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = cx.own_via_gen;
        }
        return false;
    }
    for (int attempt = 0; attempt < 32; ++attempt) {
        const bool big = static_cast<double>(rx1 - rx0 + 1) * (ry1 - ry0 + 1) > kCorridorFirstCells;
        bool found = big && corridor_search(cx, net, near_tree, pbox, pad_terms, near_tree, path);
        if (!found) found = search(cx, net, near_tree, pbox, rx0, ry0, rx1, ry1, path);
        if (!found && !full && !big) found = corridor_search(cx, net, tree, pbox, pad_terms, tree, path);
        if (!found && !full) {
            int w[4];
            fallback_window(sb, w);
            found = search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], path);
        } else if (found && !full && penalised() && want_clean_ && path_crosses(net, path)) {
            int w[4];
            fallback_window(sb, w);
            std::vector<int> alt;
            if (search(cx, net, tree, pbox, w[0], w[1], w[2], w[3], alt) && !path_crosses(net, alt)) path.swap(alt);
        }
        if (!found) return false;
        int bad = bad_via_in_path(net, path);
        if (bad < 0) return true;
        cx.own_via[static_cast<std::size_t>(node_y(bad)) * nx_ + node_x(bad)] = cx.own_via_gen;
    }
    return false;
}

void GridRouter::begin_forbid(Ctx& cx) const {
    detail::next_generation(cx.forbid, cx.forbid_gen, static_cast<std::size_t>(nl_) * nx_ * ny_);
    cx.forbid_on = true;
    cx.forbid_any = false;
}

int GridRouter::bar_reverse_conflicts(Ctx& cx, int net, const std::vector<int>& before) {
    if (conflicts(net) > 0) return 0;  // its own crossing: barring won't make it clean
    std::vector<int> cells;
    std::vector<detail::ReverseHit> hits;
    // A vertex of another net conflicts when its disk reaches this net's stamp, which
    // itself reaches past this net's path cells.
    const NetPlan& p = plans_[net];
    const int own = static_cast<int>(std::ceil(std::max(p.stamp_r, p.via_stamp_r) / g_)) + 1;
    for (std::size_t o = 0; o < states_.size(); ++o) {
        if (static_cast<int>(o) == net || states_[o].conns.empty()) continue;
        if (conflicts(static_cast<int>(o)) <= before[o]) continue;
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
    if (barred > 0) cx.forbid_any = true;
    return barred;
}

bool GridRouter::path_crosses(int net, const std::vector<int>& path) const {
    const NetPlan& p = plans_[net];
    for (std::size_t k = 0; k < path.size(); ++k) {
        const int n = path[k];
        const int l = node_l(n), x = node_x(n), y = node_y(n);
        if (occupancy_exact(l, x, y, p.track_disk) > 0) return true;
        if (k + 1 < path.size() && node_l(path[k + 1]) != l)
            for (int ll = 0; ll < nl_; ++ll)
                if (occupancy_exact(ll, x, y, p.via_disk) > 0) return true;
    }
    return false;
}

void GridRouter::fallback_window(const Box& b, int w[4]) const {
    if (!hard_) {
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
    double sp = plans_[net].via_spacing;
    std::vector<int> vias;
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        if (node_l(path[k]) == node_l(path[k + 1])) continue;
        int n = path[k];
        for (int v : vias)
            if (len2(node_x(v) - node_x(n), node_y(v) - node_y(n)) * g_ < sp - 1e-9) return n;
        vias.push_back(n);
    }
    return -1;
}

}  // namespace kr::grid_router
