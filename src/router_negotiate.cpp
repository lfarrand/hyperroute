// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Negotiated congestion: stamping, conflicts and the batched routing passes.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

void GridRouter::stamp_net(int net, int delta) {
    const NetPlan& p = plans_[net];
    const NetState& st = states_[net];
    if (st.conns.empty()) return;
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
    auto apply_track = [&](const std::vector<StampOff>& offs, bool exact, std::size_t loff, std::size_t base_c,
                           int x, int y, bool interior) {
        for (const auto& o : offs) {
            const int xx = x + o.dx, yy = y + o.dy;
            if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
            const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
            if (exact) stamp_exact(loff + cc, cc, xx, yy);
            else stamp_margin(loff + cc, cc, xx, yy);
        }
    };
    auto apply_via = [&](const std::vector<StampOff>& offs, bool exact, std::size_t base_c, int x, int y, bool interior) {
        for (const auto& o : offs) {
            const int xx = x + o.dx, yy = y + o.dy;
            if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
            const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
            for (int ll = 0; ll < nl_; ++ll) {
                const std::size_t i = static_cast<std::size_t>(ll) * layer_cells_ + cc;
                if (exact) stamp_exact(i, cc, xx, yy);
                else stamp_margin(i, cc, xx, yy);
            }
        }
    };
    int bx0 = nx_, by0 = ny_, bx1 = -1, by1 = -1;
    const TrackStampClass& tc_wide = track_stamp_classes_[static_cast<std::size_t>(p.track_stamp_class)];
    const TrackStampClass& tc_neck = track_stamp_classes_[static_cast<std::size_t>(p.neck_stamp_class)];
    const ViaStampClass* vc = p.via_stamp_class >= 0 ? &via_stamp_classes_[static_cast<std::size_t>(p.via_stamp_class)] : nullptr;
    for (const auto& c : st.conns) {
        const std::size_t sz = c.nodes.size();
        for (std::size_t k = 0; k < sz; ++k) {
            const int n = c.nodes[k];
            int l, x, y;
            decode(n, l, x, y);
            if (delta > 0) {
                bx0 = std::min(bx0, x);
                by0 = std::min(by0, y);
                bx1 = std::max(bx1, x);
                by1 = std::max(by1, y);
            }
            int nn = k + 1 < sz ? c.nodes[k + 1] : n;
            int l2 = l, x2 = x, y2 = y;
            if (nn != n) decode(nn, l2, x2, y2);
            const std::size_t base_c = static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x);
            if (l2 != l) {
                // via: stamp on every layer
                const bool interior = x >= vc->reach && x < nx_ - vc->reach && y >= vc->reach && y < ny_ - vc->reach;
                apply_via(vc->exact, true, base_c, x, y, interior);
                apply_via(vc->margin, false, base_c, x, y, interior);
                nn = n;
                x2 = x;
                y2 = y;
            }
            // a segment touching a neck-down zone is routed (and stamped) narrow
            const bool narrow = c.narrow[k] || (k + 1 < sz && nn != n && c.narrow[k + 1]);
            const TrackStampClass& tc = narrow ? tc_neck : tc_wide;
            if (static_cast<unsigned>(x2 - x + 1) > 2u || static_cast<unsigned>(y2 - y + 1) > 2u) {
                // The tables hold the nine steps of the search (a neighbour, or none). Every path
                // is the search's today; a longer step is stamped by the rule the tables are
                // built from instead of indexing outside them.
                stamp_segment_by_distance(l, x, y, x2, y2, tc.rs, tc.tx, [&](std::size_t i, std::size_t cc, int xx, int yy, bool exact) {
                    if (exact) stamp_exact(i, cc, xx, yy);
                    else stamp_margin(i, cc, xx, yy);
                });
                continue;
            }
            const int s = (y2 - y + 1) * 3 + (x2 - x + 1);
            const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
            const bool interior = x >= tc.reach && x < nx_ - tc.reach && y >= tc.reach && y < ny_ - tc.reach;
            apply_track(tc.exact[s], true, loff, base_c, x, y, interior);
            apply_track(tc.margin[s], false, loff, base_c, x, y, interior);
        }
    }
    if (delta > 0) net_box_[static_cast<std::size_t>(net)] = {bx0, by0, bx1, by1};
    for (std::size_t i : stamp_touched_) stamp_mark_[i] = 0;
    stamp_touched_.clear();
    grid_stamp_.flush();
}

int GridRouter::conflicts(int net, std::vector<int>* cells) const {
    Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
    int bad = 0;
    for (const auto& c : states_[net].conns) bad += conn_conflicts(net, c, cells);
    return bad;
}

int GridRouter::conn_conflicts(int net, const Conn& c, std::vector<int>* cells) const {
    int bad = 0;
    for (std::size_t k = 0; k < c.nodes.size(); ++k)
        if (vertex_conflict(net, c, k)) {
            ++bad;
            if (cells) cells->push_back(c.nodes[k]);
        }
    return bad;
}

bool GridRouter::vertex_conflict(int net, const Conn& c, std::size_t k) const {
    const NetPlan& p = plans_[net];
    const int n = c.nodes[k];
    const int l = node_l(n), x = node_x(n), y = node_y(n);
    const bool is_via = k + 1 < c.nodes.size() && node_l(c.nodes[k + 1]) != l;
    int occ = occupancy_exact(l, x, y, c.narrow[k] ? p.neck_disk : p.track_disk) - 1;
    if (is_via)
        for (int ll = 0; ll < nl_; ++ll) occ = std::max(occ, occupancy_exact(ll, x, y, p.via_disk) - 1);
    return occ > 0;
}

int GridRouter::conflicts_in(int net, const int bx[4]) const {
    Timed timed(conflict_calls_, conflict_seconds_, conflict_depth_);
    int bad = 0;
    for (const auto& c : states_[net].conns)
        for (std::size_t k = 0; k < c.nodes.size(); ++k) {
            const int x = node_x(c.nodes[k]), y = node_y(c.nodes[k]);
            if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3] && vertex_conflict(net, c, k)) ++bad;
        }
    return bad;
}

template <class Visit>
Box GridRouter::net_window(int net, Visit visit) const {
    Box b;
    for (const auto& t : plans_[net].terms) {
        visit();
        for (int n : t) {
            visit();
            b.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});
        }
    }
    if (b.empty()) return b;
    double span = std::max(b.x1 - b.x0, b.y1 - b.y0);
    double reach = std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_;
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

void GridRouter::run_global_route(const std::vector<int>& order) {
    if (!global_router_.ready() || cf_ <= 0 || out_of_time()) return;
    const auto t0 = std::chrono::steady_clock::now();
    global_inputs_.clear();
    net_to_global_.assign(plans_.size(), -1);
    const double track_pitch = std::max(1.0, w_def_ + c_def_);
    double via_pitch_def = track_pitch;
    if (!b_.vias.empty()) {
        double best = 1e300;
        for (const auto& v : b_.vias) {
            const double vp = std::max(v.diameter + c_def_, v.drill > 0 ? v.drill + opt_.hole_to_hole_um : 0.0);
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
        in.allow_via = p.via >= 0 && nl_ > 1;
        in.via_demand = 1.0f;
        if (p.via >= 0 && static_cast<std::size_t>(p.via) < b_.vias.size()) {
            const auto& vd = b_.vias[static_cast<std::size_t>(p.via)];
            const double vp = std::max(vd.diameter + p.c, vd.drill > 0 ? vd.drill + opt_.hole_to_hole_um : 0.0);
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
        const int gi = static_cast<int>(global_inputs_.size());
        global_inputs_.push_back(std::move(in));
        net_to_global_[static_cast<std::size_t>(net)] = gi;
        g_order.push_back(gi);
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
    const int stamp_reach = static_cast<int>(std::ceil(std::max(plans_[net].stamp_r, plans_[net].via_stamp_r) / g_));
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
    // experiment's groups (snapshot_apart forms them from routes the pass itself lays);
    // conflict-graph coloring passes; a pass that starts with copper to rip up, which the
    // ordinary pass does batch by batch; and a run guided by the global router (plan item 11),
    // with which this has not been checked.
    if (!opt_.first_pass_at_once || partial || hard_ || pres_ != 0.0f || snapshot_group() != 0 ||
        opt_.conflict_color >= 0 || global_on_)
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
    batch_seeds_.clear();  // no clean seeds in a free pass (route_batch_net)
    auto one = [&](Ctx& cx, std::size_t i) {
        const int net = net_of[i];
        const bool clip = batches[entry[i][0]].nets.size() > 1;
        cx.clipped = clip;
        cx.concurrent = cx.keys_later = true;
        cx.clip_failed = false;
        if (clip) batch_clip(net, cx.clip);
        const long long e0 = cx.expansions + cx.coarse_expansions;
        cx.read_box[0] = cx.read_box[1] = 0, cx.read_box[2] = cx.read_box[3] = -1;
        started[i] = 1;
        route_net(cx, net);
        expansions[i] = cx.expansions + cx.coarse_expansions - e0;
        read[i] = {cx.read_box[0], cx.read_box[1], cx.read_box[2], cx.read_box[3]};
        deferred[i] = cx.clip_failed ? 1 : 0;
        cx.clipped = cx.clip_failed = cx.concurrent = cx.keys_later = false;
    };
    const bool shuffled = opt_.pool_shuffle != 0;
    pool_->run(
        entry.size(), [&](std::size_t t, std::size_t i) { one(worker_ctx(t), i); }, [&] { return out_of_time(); },
        shuffled ? WorkerPool::Deal::FirstWorker : WorkerPool::Deal::Spread,
        shuffled ? opt_.pool_shuffle + 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1) : 0);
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
                const long long s0 = c0.expansions + c0.coarse_expansions;
                c0.read_box[0] = read[i0 + k][0], c0.read_box[1] = read[i0 + k][1];
                c0.read_box[2] = read[i0 + k][2], c0.read_box[3] = read[i0 + k][3];
                route_net(c0, b.nets[k]);
                solo_expansions[k] = c0.expansions + c0.coarse_expansions - s0;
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

namespace {
constexpr long long kDefaultConflictGraphBudget = 20'000'000;
constexpr long long kConflictPollChunk = 4096;
constexpr long long kMaxWorkEst = 1LL << 50;

long long add_sat(long long a, long long b) {
    if (b <= 0) return a;
    return a >= kMaxWorkEst - b ? kMaxWorkEst : a + b;
}
}  // namespace

// Work is charged in program order. Library sorts have implementation-dependent comparison
// counts, so use the same bottom-up merge passes everywhere. Each emitted record costs one.
template <class T, class Less, class Tick>
static void conflict_sort(std::vector<T>& values, Less less, Tick tick) {
    const std::size_t n = values.size();
    std::vector<T> merged;
    if (n < 2) return;
    merged.reserve(n);
    for (std::size_t width = 1; width < n; width *= 2) {
        merged.clear();
        for (std::size_t lo = 0; lo < n;) {
            const std::size_t mid = lo + std::min(width, n - lo);
            const std::size_t end = mid + std::min(width, n - mid);
            std::size_t i = lo, j = mid;
            while (i < mid || j < end) {
                tick();
                if (j < end && (i == mid || less(values[j], values[i]))) merged.push_back(values[j++]);
                else merged.push_back(values[i++]);
            }
            lo = end;
        }
        values.swap(merged);
    }
}

struct GridRouter::ConflictWork {
    const GridRouter& router;
    long long& used;
    const long long limit;

    ConflictWork(const GridRouter& owner, long long& count)
        : router(owner), used(count), limit(owner.opt_.conflict_graph_budget > 0
              ? owner.opt_.conflict_graph_budget : kDefaultConflictGraphBudget) {}

    void tick() const {
        if (used >= limit) throw ConflictGraphStatus::BudgetExceeded;
        ++used;
        if (used % kConflictPollChunk == 0 && router.out_of_time()) throw ConflictGraphStatus::Aborted;
    }
};

GridRouter::ConflictGraph GridRouter::build_conflict_graph(const std::vector<int>& todo, long long& work_used) try {
    ConflictGraph g;
    const std::size_t n = todo.size();
    if (n < 2) return g;
    const ConflictWork budget{*this, work_used};
    if (n > static_cast<unsigned long long>(budget.limit - budget.used)) throw ConflictGraphStatus::BudgetExceeded;
    g.adj.resize(n);

    // RAII guard restores stamp_mark_ and stamp_touched_ on normal return, cancel, budget exit,
    // or exception. We push to stamp_touched_ BEFORE setting stamp_mark_[i] so a bad_alloc on
    // push_back never leaves an untracked mark.
    struct MarkGuard {
        GridRouter& self;
        void clear() {
            for (std::size_t i : self.stamp_touched_) self.stamp_mark_[i] = 0;
            self.stamp_touched_.clear();
        }
        ~MarkGuard() { clear(); }
    } guard{*this};

    // Walk each net's exact stamped footprint and collect only cells where count_[i] > 1
    // (shared by at least two stamped nets; includes both direct conflicts and close legal
    // parallel lines whose exclusion stamps intersect). Every cell visit and stored record is
    // charged to `work_used` and polled in bounded chunks.
    std::vector<std::pair<std::size_t, int>> cell_nets;
    for (std::size_t u = 0; u < n; ++u) {
        if (out_of_time()) throw ConflictGraphStatus::Aborted;
        const int net = todo[u];
        const NetPlan& p = plans_[static_cast<std::size_t>(net)];
        const NetState& st = states_[static_cast<std::size_t>(net)];
        budget.tick();
        if (st.conns.empty()) continue;
        auto visit = [&](std::size_t i) {
            if (count_[i] <= 1 || stamp_mark_[i] != 0) return;
            budget.tick();  // store a distinct (cell, net)
            stamp_touched_.push_back(i);
            stamp_mark_[i] = 1;
            cell_nets.emplace_back(i, static_cast<int>(u));
        };
        const TrackStampClass& tc_wide = track_stamp_classes_[static_cast<std::size_t>(p.track_stamp_class)];
        const TrackStampClass& tc_neck = track_stamp_classes_[static_cast<std::size_t>(p.neck_stamp_class)];
        const ViaStampClass* vc =
            p.via_stamp_class >= 0 ? &via_stamp_classes_[static_cast<std::size_t>(p.via_stamp_class)] : nullptr;
        for (const auto& c : st.conns) {
            budget.tick();
            const std::size_t sz = c.nodes.size();
            for (std::size_t k = 0; k < sz; ++k) {
                budget.tick();
                const int node = c.nodes[k];
                int l, x, y;
                decode(node, l, x, y);
                int nn = k + 1 < sz ? c.nodes[k + 1] : node;
                int l2 = l, x2 = x, y2 = y;
                if (nn != node) decode(nn, l2, x2, y2);
                const std::size_t base_c = static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x);
                if (l2 != l) {
                    if (vc) {
                        const bool interior = x >= vc->reach && x < nx_ - vc->reach && y >= vc->reach && y < ny_ - vc->reach;
                        for (const auto& o : vc->exact) {
                            budget.tick();
                            const int xx = x + o.dx, yy = y + o.dy;
                            if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
                            const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
                            for (int ll = 0; ll < nl_; ++ll) {
                                budget.tick();
                                visit(static_cast<std::size_t>(ll) * layer_cells_ + cc);
                            }
                        }
                    }
                    nn = node;
                    x2 = x;
                    y2 = y;
                }
                const bool narrow = c.narrow[k] || (k + 1 < sz && nn != node && c.narrow[k + 1]);
                const TrackStampClass& tc = narrow ? tc_neck : tc_wide;
                if (static_cast<unsigned>(x2 - x + 1) > 2u || static_cast<unsigned>(y2 - y + 1) > 2u) {
                    stamp_segment_by_distance(l, x, y, x2, y2, tc.rs, tc.tx,
                                              [&](std::size_t i, std::size_t, int, int, bool exact) {
                                                  if (exact) visit(i);
                                              }, [&] { budget.tick(); });
                    continue;
                }
                const int s = (y2 - y + 1) * 3 + (x2 - x + 1);
                const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
                const bool interior = x >= tc.reach && x < nx_ - tc.reach && y >= tc.reach && y < ny_ - tc.reach;
                for (const auto& o : tc.exact[s]) {
                    budget.tick();
                    const int xx = x + o.dx, yy = y + o.dy;
                    if (!interior && (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_)) continue;
                    const std::size_t cc = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base_c) + o.lin);
                    visit(loff + cc);
                }
            }
        }
        while (!stamp_touched_.empty()) {
            budget.tick();
            stamp_mark_[stamp_touched_.back()] = 0;
            stamp_touched_.pop_back();
        }
    }
    if (cell_nets.size() < 2) return g;

    if (out_of_time()) throw ConflictGraphStatus::Aborted;
    conflict_sort(cell_nets, std::less<>{}, [&] { budget.tick(); });

    // Build per-net run index (linear in cell_nets.size()) with chunk polling and budget charge
    // even for singleton runs (cells shared only with stamped nets outside todo).
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> net_runs(n);
    for (std::size_t a = 0; a < cell_nets.size();) {
        std::size_t b = a + 1;
        budget.tick();
        while (b < cell_nets.size() && cell_nets[b].first == cell_nets[a].first) {
            budget.tick();
            ++b;
        }
        if (b - a >= 2) {
            for (std::size_t i = a; i + 1 < b; ++i) {
                budget.tick();
                net_runs[static_cast<std::size_t>(cell_nets[i].second)].emplace_back(i, b);
            }
        }
        a = b;
    }

    // Aggregate exact shared-cell counts per unique pair (u < v). Exceeding the budget returns
    // BudgetExceeded rather than emitting a silently truncated partial graph.
    std::vector<long long> acc(n, 0);
    std::vector<int> touched;
    for (std::size_t u = 0; u < n; ++u) {
        if (out_of_time()) throw ConflictGraphStatus::Aborted;
        for (const auto& [pos, run_end] : net_runs[u]) {
            for (std::size_t j = pos + 1; j < run_end; ++j) {
                budget.tick();
                const int v = cell_nets[j].second;
                const std::size_t vi = static_cast<std::size_t>(v);
                if (acc[vi] == 0) touched.push_back(v);
                ++acc[vi];
            }
        }
        if (touched.empty()) continue;
        conflict_sort(touched, std::less<>{}, [&] { budget.tick(); });
        for (int v : touched) {
            budget.tick();
            const std::size_t vi = static_cast<std::size_t>(v);
            const long long w = acc[vi];
            acc[vi] = 0;
            g.adj[u].emplace_back(v, w);
            g.adj[vi].emplace_back(static_cast<int>(u), w);
            ++g.edges;
        }
        touched.clear();
    }
    return g;
} catch (ConflictGraphStatus status) {
    return {{}, 0, status};
}

long long GridRouter::net_work_estimate(int net) const {
    const std::size_t ni = static_cast<std::size_t>(net);
    if (ni < prev_net_exp_.size() && prev_net_exp_[ni] >= 0) return std::min(prev_net_exp_[ni], kMaxWorkEst);
    const long long pads =
        static_cast<long long>(std::min<std::size_t>(1'000'000, std::max<std::size_t>(1, plans_[ni].terms.size())));
    const double h = plans_[ni].hpwl;
    const double clamped = (std::isfinite(h) && h > 0.0) ? std::min(h, 1e12) : 1.0;
    const long long span = std::max<long long>(1, static_cast<long long>(std::llround(clamped)));
    if (pads > kMaxWorkEst / span) return kMaxWorkEst;
    return pads * span;
}

std::vector<GridRouter::PassBatch> GridRouter::color_conflict_graph(const std::vector<int>& todo, const ConflictGraph& g,
                                                                    long long& work_used, long long& cut_out,
                                                                    int& colors_out,
                                                                    ConflictGraphStatus& status_out) const try {
    cut_out = 0;
    colors_out = 0;
    status_out = ConflictGraphStatus::Ok;
    const std::size_t n = todo.size();
    if (n == 0) return {};

    const ConflictWork budget{*this, work_used};

    if (pres_ == 0.0f || opt_.conflict_color == 1 || n == 1 || g.edges == 0) {
        // Free first pass, explicit K=1 control, or zero mutual overlap among todo nets:
        // every net runs in one macro-batch with LPT dispatch (O(n), never scans adjacency).
        cut_out = 0;
        colors_out = 1;
        if (n > static_cast<unsigned long long>(budget.limit - budget.used)) throw ConflictGraphStatus::BudgetExceeded;
        std::vector<PassBatch> batches(1);
        batches[0].nets.reserve(n);
        batches[0].boxes.reserve(n);
        batches[0].orders.reserve(n);
        for (std::size_t k = 0; k < n; ++k) {
            budget.tick();
            batches[0].nets.push_back(todo[k]);
            batches[0].boxes.push_back(net_window(todo[k], [&] { budget.tick(); }));
            batches[0].orders.push_back(static_cast<int>(k));
        }
        return batches;
    }

    static const std::vector<std::pair<int, long long>> kEmptyAdj;
    auto adj_of = [&](std::size_t u) -> const std::vector<std::pair<int, long long>>& {
        return u < g.adj.size() ? g.adj[u] : kEmptyAdj;
    };

    std::vector<long long> work(n, 0), total_w(n, 0);
    std::size_t max_deg = 0;
    for (std::size_t u = 0; u < n; ++u) {
        budget.tick();
        work[u] = net_work_estimate(todo[u]);
        max_deg = std::max(max_deg, adj_of(u).size());
        for (const auto& [v, w] : adj_of(u)) {
            budget.tick();
            (void)v;
            total_w[u] = add_sat(total_w[u], w);
        }
    }

    std::vector<int> color(n, 0);
    int num_colors = 1;
    if (opt_.conflict_color == 0) {
        // Greedy load-balanced DSATUR proper coloring (upper bound on chi(G_conf)): every
        // overlapping pair gets distinct colors. Run DSATUR only on vertices with degree > 0 so
        // sparse graphs with many isolated vertices stay O(n) instead of O(n^2).
        color.assign(n, -1);
        num_colors = 0;
        std::vector<std::size_t> active, isolated;
        active.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            budget.tick();
            (adj_of(i).empty() ? isolated : active).push_back(i);
        }

        std::vector<std::vector<int>> sat(n);
        std::vector<int> color_forbid;
        std::vector<long long> color_work;
        std::vector<int> color_count;
        auto better_vert = [&](std::size_t a, std::size_t b) {
            if (sat[a].size() != sat[b].size()) return sat[a].size() > sat[b].size();
            if (total_w[a] != total_w[b]) return total_w[a] > total_w[b];
            if (adj_of(a).size() != adj_of(b).size()) return adj_of(a).size() > adj_of(b).size();
            if (work[a] != work[b]) return work[a] > work[b];
            return a < b;
        };
        for (std::size_t step = 1; step <= active.size(); ++step) {
            std::size_t u = n;
            for (std::size_t i : active) {
                budget.tick();
                if (color[i] >= 0) continue;
                if (u == n || better_vert(i, u)) u = i;
            }
            for (int fc : sat[u]) {
                budget.tick();
                color_forbid[static_cast<std::size_t>(fc)] = static_cast<int>(step);
            }
            int chosen = -1;
            for (int c = 0; c < num_colors; ++c) {
                budget.tick();
                const std::size_t ci = static_cast<std::size_t>(c);
                if (color_forbid[ci] == static_cast<int>(step)) continue;
                if (chosen < 0 || color_work[ci] < color_work[static_cast<std::size_t>(chosen)] ||
                    (color_work[ci] == color_work[static_cast<std::size_t>(chosen)] &&
                     color_count[ci] < color_count[static_cast<std::size_t>(chosen)])) {
                    chosen = c;
                }
            }
            if (chosen < 0) {
                chosen = num_colors++;
                color_forbid.push_back(0);
                color_work.push_back(0);
                color_count.push_back(0);
            }
            color[u] = chosen;
            color_work[static_cast<std::size_t>(chosen)] =
                add_sat(color_work[static_cast<std::size_t>(chosen)], work[u]);
            ++color_count[static_cast<std::size_t>(chosen)];
            for (const auto& [v, w] : adj_of(u)) {
                budget.tick();
                (void)w;
                const std::size_t vi = static_cast<std::size_t>(v);
                if (color[vi] >= 0) continue;
                bool seen = false;
                for (int existing : sat[vi]) {
                    budget.tick();
                    if (existing == chosen) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) sat[vi].push_back(chosen);
            }
        }
        // Assign isolated vertices greedily to the lightest existing color (descending work).
        if (!isolated.empty()) {
            conflict_sort(isolated, [&](std::size_t a, std::size_t b) { return work[a] != work[b] ? work[a] > work[b] : a < b; },
                          [&] { budget.tick(); });
            if (num_colors == 0) {
                num_colors = 1;
                color_work.push_back(0);
                color_count.push_back(0);
            }
            for (std::size_t u : isolated) {
                budget.tick();
                int chosen = 0;
                for (int c = 1; c < num_colors; ++c) {
                    budget.tick();
                    const std::size_t ci = static_cast<std::size_t>(c), bi = static_cast<std::size_t>(chosen);
                    if (color_work[ci] < color_work[bi] ||
                        (color_work[ci] == color_work[bi] && color_count[ci] < color_count[bi]))
                        chosen = c;
                }
                color[u] = chosen;
                color_work[static_cast<std::size_t>(chosen)] =
                    add_sat(color_work[static_cast<std::size_t>(chosen)], work[u]);
                ++color_count[static_cast<std::size_t>(chosen)];
            }
        }
    } else {
        // Bounded min-overlap K-coloring (weighted max-K-cut) + 1 deterministic local-swap pass.
        // At most max_deg + 1 colors are ever needed for a zero-clash coloring, bounding K on
        // sparse graphs even when the user passes a large --conflict-color value.
        const int K = std::min<int>(
            {opt_.conflict_color, static_cast<int>(n), static_cast<int>(std::min<std::size_t>(max_deg + 1, n))});
        std::vector<std::size_t> verts(n);
        for (std::size_t i = 0; i < n; ++i) {
            budget.tick();
            verts[i] = i;
        }
        conflict_sort(verts, [&](std::size_t a, std::size_t b) {
            if (total_w[a] != total_w[b]) return total_w[a] > total_w[b];
            if (adj_of(a).size() != adj_of(b).size()) return adj_of(a).size() > adj_of(b).size();
            if (work[a] != work[b]) return work[a] > work[b];
            return a < b;
        }, [&] { budget.tick(); });
        color.assign(n, -1);
        std::vector<long long> color_work(static_cast<std::size_t>(K), 0);
        std::vector<int> color_count(static_cast<std::size_t>(K), 0);
        std::vector<long long> clash_w(static_cast<std::size_t>(K), 0);
        std::vector<int> clash_e(static_cast<std::size_t>(K), 0);
        for (std::size_t u : verts) {
            budget.tick();
            for (int c = 0; c < K; ++c) {
                budget.tick();
                clash_w[c] = 0;
                clash_e[c] = 0;
            }
            for (const auto& [v, w] : adj_of(u)) {
                budget.tick();
                const int cv = color[static_cast<std::size_t>(v)];
                if (cv >= 0) {
                    clash_w[static_cast<std::size_t>(cv)] = add_sat(clash_w[static_cast<std::size_t>(cv)], w);
                    ++clash_e[static_cast<std::size_t>(cv)];
                }
            }
            int best = 0;
            for (int c = 1; c < K; ++c) {
                budget.tick();
                const std::size_t ci = static_cast<std::size_t>(c), bi = static_cast<std::size_t>(best);
                const bool better =
                    clash_w[ci] != clash_w[bi] ? clash_w[ci] < clash_w[bi]
                    : clash_e[ci] != clash_e[bi] ? clash_e[ci] < clash_e[bi]
                    : color_work[ci] != color_work[bi] ? color_work[ci] < color_work[bi]
                                                       : color_count[ci] < color_count[bi];
                if (better) best = c;
            }
            color[u] = best;
            color_work[static_cast<std::size_t>(best)] = add_sat(color_work[static_cast<std::size_t>(best)], work[u]);
            ++color_count[static_cast<std::size_t>(best)];
        }
        for (std::size_t u : verts) {
            budget.tick();
            if (adj_of(u).empty()) continue;  // isolated vertices have 0 clashes in every color
            for (int c = 0; c < K; ++c) {
                budget.tick();
                clash_w[c] = 0;
                clash_e[c] = 0;
            }
            for (const auto& [v, w] : adj_of(u)) {
                budget.tick();
                const int cv = color[static_cast<std::size_t>(v)];
                clash_w[static_cast<std::size_t>(cv)] = add_sat(clash_w[static_cast<std::size_t>(cv)], w);
                ++clash_e[static_cast<std::size_t>(cv)];
            }
            const int cur = color[u];
            int best = cur;
            for (int c = 0; c < K; ++c) {
                budget.tick();
                const std::size_t ci = static_cast<std::size_t>(c), bi = static_cast<std::size_t>(best);
                const long long cw = color_work[ci] - (c == cur ? std::min(color_work[ci], work[u]) : 0);
                const long long bw = color_work[bi] - (best == cur ? std::min(color_work[bi], work[u]) : 0);
                const int cc = color_count[ci] - (c == cur ? 1 : 0);
                const int bc = color_count[bi] - (best == cur ? 1 : 0);
                const bool better =
                    clash_w[ci] != clash_w[bi] ? clash_w[ci] < clash_w[bi]
                    : clash_e[ci] != clash_e[bi] ? clash_e[ci] < clash_e[bi]
                    : cw != bw ? cw < bw
                    : cc != bc ? cc < bc
                               : c < best;
                if (better) best = c;
            }
            const std::size_t cur_i = static_cast<std::size_t>(cur), best_i = static_cast<std::size_t>(best);
            if (best != cur &&
                (clash_w[best_i] < clash_w[cur_i] ||
                 (clash_w[best_i] == clash_w[cur_i] && clash_e[best_i] < clash_e[cur_i]))) {
                color[u] = best;
                color_work[cur_i] -= std::min(color_work[cur_i], work[u]);
                --color_count[cur_i];
                color_work[best_i] = add_sat(color_work[best_i], work[u]);
                ++color_count[best_i];
            }
        }
        // Compact non-empty color classes in ascending order.
        std::vector<int> remap(static_cast<std::size_t>(K), -1);
        num_colors = 0;
        for (int c = 0; c < K; ++c) {
            budget.tick();
            if (color_count[static_cast<std::size_t>(c)] > 0) remap[static_cast<std::size_t>(c)] = num_colors++;
        }
        for (std::size_t u = 0; u < n; ++u) {
            budget.tick();
            color[u] = remap[static_cast<std::size_t>(color[u])];
        }
    }

    long long cut = 0;
    for (std::size_t u = 0; u < n; ++u) {
        budget.tick();
        for (const auto& [v, w] : adj_of(u)) {
            budget.tick();
            (void)w;
            if (static_cast<int>(u) < v && color[u] != color[static_cast<std::size_t>(v)]) ++cut;
        }
    }
    cut_out = cut;
    colors_out = num_colors;

    std::vector<PassBatch> batches(static_cast<std::size_t>(num_colors));
    for (std::size_t k = 0; k < n; ++k) {
        budget.tick();
        PassBatch& b = batches[static_cast<std::size_t>(color[k])];
        b.nets.push_back(todo[k]);
        b.boxes.push_back(net_window(todo[k], [&] { budget.tick(); }));
        b.orders.push_back(static_cast<int>(k));
    }
    return batches;
} catch (ConflictGraphStatus status) {
    status_out = status;
    colors_out = 0;
    cut_out = 0;
    return {};
}

void GridRouter::route_pass_colored(const std::vector<int>& todo, bool partial) {
    if (todo.empty() || out_of_time()) return;
    long long work_used = 0;
    ConflictGraph cg;
    if (pres_ > 0.0f) cg = build_conflict_graph(todo, work_used);
    if (cg.status == ConflictGraphStatus::Aborted || out_of_time()) return;  // no stamps changed on abort
    if (cg.status == ConflictGraphStatus::BudgetExceeded) {
        // Explicit, deterministic conservative fallback: disjoint-window batching.
        phase_open_.conflict_graph_fallback = true;
        route_pass_disjoint(todo, partial, /*snapshot=*/false, /*track_started=*/true);
        return;
    }

    long long cut = 0;
    int colors = 0;
    ConflictGraphStatus color_st = ConflictGraphStatus::Ok;
    const std::vector<PassBatch> batches = color_conflict_graph(todo, cg, work_used, cut, colors, color_st);
    if (color_st == ConflictGraphStatus::Aborted || out_of_time()) return;  // no stamps changed on abort
    if (color_st == ConflictGraphStatus::BudgetExceeded) {
        phase_open_.conflict_graph_fallback = true;
        route_pass_disjoint(todo, partial, /*snapshot=*/false, /*track_started=*/true);
        return;
    }

    // Prepare every dispatch order before removing copper. A sort that exhausts the
    // remaining budget must fall back with the entire pass still at its original state.
    const ConflictWork dispatch_work{*this, work_used};
    std::vector<std::vector<std::size_t>> dispatches(batches.size());
    try {
        for (std::size_t bi = 0; bi < batches.size(); ++bi) {
            const auto& nets = batches[bi].nets;
            auto& order = dispatches[bi];
            order.reserve(nets.size());
            for (std::size_t k = 0; k < nets.size(); ++k) {
                dispatch_work.tick();
                order.push_back(k);
            }
            conflict_sort(order, [&](std::size_t a, std::size_t b) {
                const long long ea = net_work_estimate(nets[a]), eb = net_work_estimate(nets[b]);
                return ea != eb ? ea > eb : a < b;
            }, [&] { dispatch_work.tick(); });
        }
    } catch (ConflictGraphStatus status) {
        if (status == ConflictGraphStatus::BudgetExceeded && !out_of_time()) {
            phase_open_.conflict_graph_fallback = true;
            route_pass_disjoint(todo, partial, /*snapshot=*/false, /*track_started=*/true);
        }
        return;
    }

    phase_open_.conflict_graph_edges = cg.edges;
    phase_open_.conflict_graph_cut = cut;
    phase_open_.conflict_graph_colors = colors;

    const int big = pass_index_ > 0 && !hard_ ? opt_.convergence.big_partial : 0;
    for (std::size_t bi = 0; bi < batches.size(); ++bi) {
        if (out_of_time()) break;
        const PassBatch& pb = batches[bi];
        const std::vector<int>& batch = pb.nets;
        batch_seeds_.assign(batch.size(), {});
        if (partial || big > 0)
            for (std::size_t k = 0; k < batch.size(); ++k) {
                if (!partial && states_[batch[k]].connections < big) continue;
                Seed& sd = batch_seeds_[k];
                sd.ok = clean_seed(batch[k], sd.conns, sd.pads);
            }
        std::vector<std::array<int, 4>> old_boxes;
        if (opt_.profile_nets)
            for (int n : batch) old_boxes.push_back(states_[n].conns.empty() ? std::array<int, 4>{0, 0, -1, -1} : box_of(n));
        for (int n : batch) stamp_net(n, -1);
        const long long e0 = batch.size() > 1 ? work_now().expansions : 0;
        run_batch(batch, /*clip_nets=*/false, &dispatches[bi], /*track_started=*/true);
        commit_search_tables();
        int started = 0;
        for (std::size_t k = 0; k < batch.size(); ++k) {
            if (batch_started_[k]) {
                ++started;
                prev_net_exp_[static_cast<std::size_t>(batch[k])] = batch_expansions_[k];
            }
            // Every net in the batch was unstamped before run_batch; unstarted nets keep their
            // prior routing and must be restamped so occupancy stays consistent.
            stamp_net(batch[k], +1);
        }
        if (started > 0) {
            ++phase_open_.batches;
            phase_open_.batched_nets += started;
            if (batch.size() > 1) phase_open_.parallel_expansions += work_now().expansions - e0;
            if (opt_.profile_nets)
                for (std::size_t k = 0; k < batch.size(); ++k)
                    if (batch_started_[k])
                        profile_batch_net(pb, k, static_cast<int>(bi), batch_expansions_[k], 0, false, batch_read_[k],
                                          old_boxes[k]);
        }
    }
}

ConflictGraphProbe probe_conflict_graph(const Board& board, const RouterOptions& opt,
                                        const std::vector<std::vector<std::array<int, 3>>>& net_paths,
                                        int cancel_after_polls) {
    ConflictGraphProbe out;
    if (net_paths.empty()) return out;
    RouterOptions o = opt;
    std::atomic<bool> armed{false};
    std::atomic<int> polls{0};
    if (cancel_after_polls > 0) {
        o.cancel_poll_ms = 0;
        o.cancel = [&]() {
            if (!armed.load(std::memory_order_relaxed)) return false;
            return polls.fetch_add(1, std::memory_order_relaxed) + 1 >= cancel_after_polls;
        };
    }
    GridRouter r(board, detail::with_margin(o), o);
    RouteResult res;
    if (!r.prepare(res)) return out;
    std::vector<int> todo;
    for (std::size_t i = 0; i < r.plans_.size() && todo.size() < net_paths.size(); ++i)
        if (r.plans_[i].routable) todo.push_back(static_cast<int>(i));
    if (todo.size() < net_paths.size() || todo.empty()) return out;
    out.grid_um = r.g_;
    out.stamp_r_um = r.plans_[static_cast<std::size_t>(todo[0])].stamp_r;
    for (std::size_t u = 0; u < todo.size(); ++u) {
        Conn c;
        for (const auto& pt : net_paths[u]) c.nodes.push_back(static_cast<int>(r.idx(pt[0], pt[1], pt[2])));
        c.narrow.assign(c.nodes.size(), 0);
        r.states_[static_cast<std::size_t>(todo[u])].conns.assign(1, std::move(c));
        r.stamp_net(todo[u], +1);
    }
    for (int net : todo) out.net_conflicts.push_back(r.conflicts(net));
    std::vector<uint16_t> saved_c(r.count_.begin(), r.count_.end());
    std::vector<uint16_t> saved_cm(r.count_m_.begin(), r.count_m_.end());
    if (cancel_after_polls > 0) armed.store(true, std::memory_order_relaxed);
    long long work_used = 0;
    const GridRouter::ConflictGraph cg = r.build_conflict_graph(todo, work_used);
    out.edges = cg.edges;
    out.work_used = work_used;
    out.aborted = cg.status == GridRouter::ConflictGraphStatus::Aborted;
    out.budget_exceeded = cg.status == GridRouter::ConflictGraphStatus::BudgetExceeded;
    out.scratch_clean = r.stamp_touched_.empty();
    for (std::size_t i = 0; i < r.stamp_mark_.size() && out.scratch_clean; ++i)
        if (r.stamp_mark_[i] != 0) out.scratch_clean = false;
    for (std::size_t i = 0; i < saved_c.size() && out.maps_unchanged; ++i)
        if (r.count_[i] != saved_c[i] || r.count_m_[i] != saved_cm[i]) out.maps_unchanged = false;
    for (std::size_t u = 0; u < cg.adj.size(); ++u)
        for (const auto& [v, w] : cg.adj[u])
            if (static_cast<int>(u) < v) out.weighted_edges.emplace_back(static_cast<int>(u), v, w);
    return out;
}

bool probe_work_estimate_zero(const Board& board, const RouterOptions& opt) {
    // 1. Default mode (-1): neither prev_net_exp_ nor batch_started_ is allocated.
    RouterOptions off = opt;
    off.conflict_color = -1;
    GridRouter r_off(board, detail::with_margin(off), off);
    RouteResult res_off;
    if (!r_off.prepare(res_off)) return false;
    r_off.negotiate(res_off);
    if (!r_off.prev_net_exp_.empty() || !r_off.batch_started_.empty()) return false;

    // 2. Production route_pass_colored path: after a positive-expansion pass, a net whose
    // reroute starts and takes 0 expansions (e.g. clean seed keeps all connections or all pads
    // unreachable) overwrites prev_net_exp_ with 0 rather than keeping the stale positive count;
    // plus boundary clamping of huge HPWL stays representable and saturating.
    RouterOptions on = opt;
    on.conflict_color = 2;
    GridRouter r_on(board, detail::with_margin(on), on);
    RouteResult res_on;
    if (!r_on.prepare(res_on)) return false;
    int net = -1;
    for (std::size_t i = 0; i < r_on.plans_.size(); ++i)
        if (r_on.plans_[i].routable) {
            net = static_cast<int>(i);
            break;
        }
    if (net < 0) return false;
    r_on.prev_net_exp_.assign(r_on.plans_.size(), -1);
    const double saved_hpwl = r_on.plans_[static_cast<std::size_t>(net)].hpwl;
    r_on.plans_[static_cast<std::size_t>(net)].hpwl = 1e30;  // boundary test: huge HPWL saturates cleanly
    const long long sat = r_on.net_work_estimate(net);
    r_on.plans_[static_cast<std::size_t>(net)].hpwl = saved_hpwl;
    if (sat <= 0 || sat > kMaxWorkEst) return false;

    // Run pass 1 through real route_pass_colored -> positive expansions recorded.
    r_on.pres_ = 0.0f;
    r_on.pass_index_ = 0;
    r_on.route_pass_colored({net}, false);
    const long long after_p1 = r_on.net_work_estimate(net);
    if (after_p1 <= 0) return false;

    // Now mark every pad of `net` unreachable so the next real route_pass_colored call starts
    // the net and spends 0 A* expansions -> must overwrite prev_net_exp_[net] with 0!
    r_on.states_[static_cast<std::size_t>(net)].unreachable.assign(
        r_on.plans_[static_cast<std::size_t>(net)].terms.size(), 1);
    r_on.pres_ = 0.5f;
    r_on.pass_index_ = 1;
    r_on.route_pass_colored({net}, false);
    return r_on.net_work_estimate(net) == 0;
}

void GridRouter::route_pass_disjoint(const std::vector<int>& todo, bool partial, bool snapshot, bool track_started) {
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
        const int big = pass_index_ > 0 && !hard_ ? opt_.convergence.big_partial : 0;
        if (partial || big > 0)
            for (std::size_t k = 0; k < batch.size(); ++k) {
                if (!partial && states_[batch[k]].connections < big) continue;
                Seed& sd = batch_seeds_[k];
                sd.ok = clean_seed(batch[k], sd.conns, sd.pads);
            }
        // The cells each net's route holds before it is ripped up (profile_nets).
        std::vector<std::array<int, 4>> old_boxes;
        if (opt_.profile_nets)
            for (int n : batch) old_boxes.push_back(states_[n].conns.empty() ? std::array<int, 4>{0, 0, -1, -1} : box_of(n));
        for (int n : batch) stamp_net(n, -1);
        const long long e0 = batch.size() > 1 ? work_now().expansions : 0;
        std::vector<char> deferred = run_batch(batch, !snapshot, nullptr, track_started);
        commit_search_tables();
        const auto started = track_started ? std::count(batch_started_.begin(), batch_started_.end(), 1)
                                           : static_cast<std::ptrdiff_t>(batch.size());
        if (started > 0) ++phase_open_.batches;
        phase_open_.batched_nets += static_cast<int>(started);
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
                const long long s0 = c0.expansions + c0.coarse_expansions;
                c0.read_box[0] = batch_read_[k][0], c0.read_box[1] = batch_read_[k][1];
                c0.read_box[2] = batch_read_[k][2], c0.read_box[3] = batch_read_[k][3];
                route_batch_net(c0, batch, k);
                solo_expansions[k] = c0.expansions + c0.coarse_expansions - s0;
                batch_read_[k] = {c0.read_box[0], c0.read_box[1], c0.read_box[2], c0.read_box[3]};
            }
            stamp_net(batch[k], +1);
        }
        if (track_started || opt_.profile_nets) {
            for (std::size_t k = 0; k < batch.size(); ++k) {
                if (track_started) {
                    if (!batch_started_[k]) continue;
                    prev_net_exp_[static_cast<std::size_t>(batch[k])] = batch_expansions_[k] + solo_expansions[k];
                }
                if (opt_.profile_nets)
                    profile_batch_net(pb, k, batch_index, batch_expansions_[k], solo_expansions[k], deferred[k] != 0,
                                      batch_read_[k], old_boxes[k]);
            }
        }
        ++batch_index;
    }
}

void GridRouter::route_pass(const std::vector<int>& todo, bool partial) {
    if (pass_is_free(todo, partial)) {
        route_pass_at_once(todo);
        return;
    }
    const bool snapshot = snapshot_group() != 0;
    if (!snapshot && !hard_ && opt_.conflict_color >= 0) {
        route_pass_colored(todo, partial);
        return;
    }
    route_pass_disjoint(todo, partial, snapshot);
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

std::vector<char> GridRouter::run_batch(const std::vector<int>& batch, bool clip_nets,
                                        const std::vector<std::size_t>* dispatch, bool track_started) {
    std::vector<char> deferred(batch.size(), 0);
    batch_expansions_.assign(batch.size(), 0);
    batch_read_.assign(batch.size(), {0, 0, -1, -1});
    if (track_started) batch_started_.assign(batch.size(), 0);
    const bool several = batch.size() > 1;
    const bool clip = several && clip_nets;
    const bool use_dispatch = dispatch != nullptr && dispatch->size() == batch.size();
    auto one = [&](Ctx& cx, std::size_t k) {
        cx.clipped = clip;
        cx.concurrent = several;
        cx.clip_failed = false;
        if (clip) batch_clip(batch[k], cx.clip);
        const long long e0 = cx.expansions + cx.coarse_expansions;
        cx.read_box[0] = cx.read_box[1] = 0, cx.read_box[2] = cx.read_box[3] = -1;
        if (track_started) batch_started_[k] = 1;
        route_batch_net(cx, batch, k);
        batch_expansions_[k] = cx.expansions + cx.coarse_expansions - e0;
        batch_read_[k] = {cx.read_box[0], cx.read_box[1], cx.read_box[2], cx.read_box[3]};
        deferred[k] = cx.clip_failed ? 1 : 0;
        cx.clipped = cx.clip_failed = cx.concurrent = false;
    };
    // The run's one pool (scheduler.hpp): up to min(threads, nets) workers, none created here.
    // A net that is not started because time ran out keeps deferred 0, as before the pool.
    const bool shuffled = opt_.pool_shuffle != 0;
    pool_->run(
        batch.size(), [&](std::size_t t, std::size_t i) { one(worker_ctx(t), use_dispatch ? (*dispatch)[i] : i); },
        [&] { return out_of_time(); }, shuffled ? WorkerPool::Deal::FirstWorker : WorkerPool::Deal::Spread,
        // A different order for every batch, and the same ones on every run.
        shuffled ? opt_.pool_shuffle + 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1) : 0);
    return deferred;
}

void GridRouter::spread_history(const std::vector<std::pair<int, std::vector<int>>>& found, float step) {
    std::vector<std::size_t> vertices, cells;
    for (const auto& f : found) {
        const NetPlan& p = plans_[static_cast<std::size_t>(f.first)];
        // The cells a track standing at a vertex keeps other nets' centre lines out of.
        const auto& offs = track_stamp_classes_[static_cast<std::size_t>(p.track_stamp_class)].exact[4];
        for (int n : f.second) {
            int l, x, y;
            decode(n, l, x, y);
            vertices.push_back(static_cast<std::size_t>(n));
            const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
            for (const auto& o : offs) {
                const int xx = x + o.dx, yy = y + o.dy;
                if (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_) continue;
                cells.push_back(loff + static_cast<std::size_t>(yy) * nx_ + static_cast<std::size_t>(xx));
            }
        }
    }
    std::sort(vertices.begin(), vertices.end());
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    for (std::size_t i : cells)
        if (!std::binary_search(vertices.begin(), vertices.end(), i)) add_history(i, step);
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

void GridRouter::negotiate(RouteResult& res) {
    Ctx& cx = ctx_[0];
    // Negotiation gets 70% of the time budget; the endgame needs the rest to reroute
    // conflicting nets instead of just deleting them.
    std::chrono::steady_clock::time_point final_deadline{};
    if (opt_.time_limit_s > 0) {
        has_deadline_ = true;
        auto now = std::chrono::steady_clock::now();
        final_deadline = now + std::chrono::milliseconds(static_cast<long long>(opt_.time_limit_s * 1000));
        deadline_ = now + std::chrono::milliseconds(static_cast<long long>(opt_.time_limit_s * 700));
    }
    std::vector<int> order;
    for (std::size_t i = 0; i < plans_.size(); ++i)
        if (plans_[i].routable) order.push_back(static_cast<int>(i));
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return plans_[a].hpwl < plans_[b].hpwl; });
    res.nets_to_route = static_cast<int>(order.size());

    std::vector<int> todo = order;
    if (opt_.conflict_color >= 0) prev_net_exp_.assign(plans_.size(), -1);
    else prev_net_exp_.clear();
    if (opt_.global_route && global_router_.ready() && !out_of_time()) {
        phase("global route");
        run_global_route(order);
        global_on_ = !out_of_time();
    }
    float pres = 0.5f;
    int iter = 0;
    std::size_t best_conflicts = std::numeric_limits<std::size_t>::max();
    int since_best = 0;
    // Plan item 28's experiments (ConvergenceOptions; all off by default).
    const ConvergenceOptions& cv = opt_.convergence;
    std::vector<int> streak(cv.conflict_order ? plans_.size() : 0, 0);  // passes in a row in conflict
    std::size_t prev_conflicts = std::numeric_limits<std::size_t>::max();
    bool slow_phase = false;  // two_phase: conflicts have stopped falling
    std::vector<std::pair<int, std::vector<int>>> found;  // each net in conflict, with its conflicting vertices
    for (; iter < std::max(1, opt_.max_iterations) && !todo.empty(); ++iter) {
        pres_ = iter == 0 ? 0.0f : pres;
        hard_ = false;
        soft_margin_on_ = cv.soft_margin;
        phase("negotiate " + std::to_string(iter + 1));
        pass_index_ = iter;
        const bool tail = cv.tail_partial > 0 && iter > 0 && todo.size() <= static_cast<std::size_t>(cv.tail_partial);
        route_pass(todo, (opt_.partial_negotiation || tail) && iter > 0);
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
        ss << "iteration " << iter + 1 << ": " << todo.size() << " nets routed, " << next.size()
           << " still in conflict (" << searches << " searches, " << expansions / 1000 << "k expansions, "
           << corridor_hits << "/" << corridors << " corridor hits, "
           << std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count() << " s)";
        log(ss.str());
        progress("negotiate", iter + 1, static_cast<int>(next.size()));
        if (next.size() < best_conflicts) {
            best_conflicts = next.size();
            since_best = 0;
        } else if (++since_best >= opt_.stall_iterations && opt_.stall_iterations > 0) {
            note(res, "negotiation stopped after " + std::to_string(iter + 1) + " passes without progress");
            ++iter;
            break;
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
            iter + 1 < std::max(1, opt_.max_iterations) && !out_of_time()) {
            phase("global replan");
            replan_global(order, next);
        }
        if (opt_.reroute_all && !next.empty())
            todo = order;
        else
            todo.swap(next);
        // The nets in conflict longest go first; ties keep the order by size.
        if (cv.conflict_order)
            std::stable_sort(todo.begin(), todo.end(), [&](int x, int y) {
                return streak[static_cast<std::size_t>(x)] > streak[static_cast<std::size_t>(y)];
            });
        // Cap stops unbounded growth over long runs (lower caps measurably hurt completion).
        const double growth = cv.two_phase && slow_phase ? std::sqrt(opt_.pres_growth) : opt_.pres_growth;
        pres = std::min(pres * static_cast<float>(growth), 1e9f);
        if (out_of_time()) {
            if (!cancelled()) note(res, "time limit reached during negotiation");
            ++iter;
            break;
        }
    }
    soft_margin_on_ = false;
    global_on_ = false;
    res.iterations = iter;

    if (has_deadline_) deadline_ = final_deadline;
    phase("endgame");
    progress("endgame");
    check_maps();
    // The penalised second chance and rip-up repair may spend at most this much search
    // work (A* expansions, a deterministic measure) in total, relative to negotiation.
    extra_budget_ = std::max(kExtraWorkFloor, static_cast<long long>(kExtraWorkShare * static_cast<double>(total_expansions())));
    extra_used_ = 0;
    // Endgame (settle_conflicts), then the second chance for incomplete nets.
    hard_ = true;
    pres_ = 0;
    EndgameTally t;
    settle_conflicts(cx, order, t);
    phase("second chance");
    second_chance(cx, order, 0, t);
    check_maps();

    // Rip-up repair: an incomplete net takes its least-conflicting path through the nets in
    // its way, which are then rerouted around it. Kept only if the board routes more
    // connections in total and stays conflict-free; otherwise everything is restored.
    int repairs = 0;
    if (opt_.repair_rounds > 0) {
        phase("repair");
        progress("repair");
    }
    for (int round = 0; round < opt_.repair_rounds; ++round) {
        const int gained = repair_round(cx, order, round);
        repairs += gained;
        log("repair round " + std::to_string(round + 1) + ": " + std::to_string(gained) + " nets improved, " +
            std::to_string(repair_attempts_) + " attempts, " + std::to_string(repair_reroutes_) + " reroutes, " +
            std::to_string(std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start_).count()) + " s");
        if (gained == 0) break;
    }
    if (!extra_left() && opt_.repair_rounds > 0) note(res, "rip-up repair stopped at its work budget");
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
        phase("cleanup");
        progress("cleanup");
        cleanup(res, order);
        check_maps();
        // Clean-up moves nets (shorter, fewer vias): room a long detour needed may now be
        // free, so incomplete nets get the whole-board detour once more.
        phase("cleanup second chance");
        second_chance(cx, order, 2, t);
        check_maps();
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
    if (t.resolved > 0)
        note(res, std::to_string(t.resolved) + " conflicting nets were rerouted without sharing after negotiation" +
                      (t.partial ? " (" + std::to_string(t.partial) + " kept their clean connections)" : std::string()) +
                      (t.trimmed ? " (" + std::to_string(t.trimmed) + " lost only their conflicting connections)" : std::string()) +
                      (t.clashes ? " (" + std::to_string(t.clashes) + " clashed and were removed)" : std::string()));
}

}  // namespace kr::grid_router
