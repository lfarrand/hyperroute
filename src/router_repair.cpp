// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Rip-up repair and its undo log.
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

namespace kr::grid_router {

void GridRouter::change_begin(int net) {
    stamp_net(net, -1);
    undo_.push_back({net, states_[net]});
}

void GridRouter::undo_to(std::size_t mark) {
    while (undo_.size() > mark) {
        Undo u = std::move(undo_.back());
        undo_.pop_back();
        stamp_net(u.net, -1);
        states_[u.net] = std::move(u.st);
        stamp_net(u.net, +1);
    }
}

long long GridRouter::total_routed() const {
    long long t = 0;
    for (const auto& st : states_) t += st.routed;
    return t;
}

bool GridRouter::change_box(std::size_t mark, int bx[4]) const {
    empty_box(bx);
    for (std::size_t i = mark; i < undo_.size(); ++i) {
        grow_box(undo_[i].st, bx);
        grow_box(states_[undo_[i].net], bx);
    }
    return widen_box(bx);
}

void GridRouter::grow_box(const NetState& st, int bx[4]) const {
    for (const auto& c : st.conns)
        for (int n : c.nodes) {
            bx[0] = std::min(bx[0], node_x(n));
            bx[1] = std::min(bx[1], node_y(n));
            bx[2] = std::max(bx[2], node_x(n));
            bx[3] = std::max(bx[3], node_y(n));
        }
}

bool GridRouter::widen_box(int bx[4]) const {
    if (bx[2] < 0) return false;
    bx[0] = std::max(0, bx[0] - reach_cells_);
    bx[1] = std::max(0, bx[1] - reach_cells_);
    bx[2] = std::min(nx_ - 1, bx[2] + reach_cells_);
    bx[3] = std::min(ny_ - 1, bx[3] + reach_cells_);
    return true;
}

bool GridRouter::touches(int net, const int bx[4]) const {
    if (states_[net].conns.empty() || !boxes_overlap(net_box_[static_cast<std::size_t>(net)].data(), bx)) return false;
    for (const auto& c : states_[net].conns)
        for (int n : c.nodes) {
            const int x = node_x(n), y = node_y(n);
            if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3]) return true;
        }
    return false;
}

std::vector<int> GridRouter::conflicts_in_box(const int bx[4]) const {
    std::vector<int> c(states_.size(), 0);
    for (std::size_t o = 0; o < states_.size(); ++o)
        if (!states_[o].conns.empty() && touches(static_cast<int>(o), bx)) c[o] = conflicts_in(static_cast<int>(o), bx);
    return c;
}

bool GridRouter::clean_since(std::size_t mark) const {
    int bx[4];
    if (!change_box(mark, bx)) return true;
    for (std::size_t o = 0; o < states_.size(); ++o)
        if (!states_[o].conns.empty() && touches(static_cast<int>(o), bx) && conflicts_in(static_cast<int>(o), bx) > 0)
            return false;
    return true;
}

bool GridRouter::reroute(Ctx& cx, int net, int mode) {
    ++repair_reroutes_;
    std::vector<Conn> seed;
    std::vector<uint8_t> pads;
    const bool from_seed = mode == 0 || mode == 2;
    if (from_seed && !clean_seed(net, seed, pads, /*need_conflict=*/false)) return false;
    change_begin(net);
    const bool penalised = mode >= 2;
    if (penalised) {
        hard_ = false;
        pres_ = kPenalisedPres;
        penalised_ = true;
    }
    if (from_seed) route_net_from(cx, net, seed, pads);
    else route_net(cx, net);
    hard_ = true;
    pres_ = 0;
    penalised_ = false;
    stamp_net(net, +1);
    return true;
}

bool GridRouter::place_net(Ctx& cx, int b, int target, int floor) {
    int best_mode = -1, best_routed = floor;
    for (int mode : {0, 2, 1, 3}) {
        if (out_of_time() || !extra_left()) break;
        const std::size_t mk = undo_.size();
        if (!reroute(cx, b, mode)) continue;
        int bx[4];
        change_box(mk, bx);
        const std::vector<int> after = conflicts_in_box(bx);
        const int r = states_[b].routed;
        undo_to(mk);
        const std::vector<int> before = conflicts_in_box(bx);
        bool clean = after[static_cast<std::size_t>(b)] == 0;
        for (std::size_t o = 0; clean && o < after.size(); ++o)
            if (static_cast<int>(o) != b && after[o] > before[o]) clean = false;
        if (clean && r > best_routed) {
            best_routed = r;
            best_mode = mode;
        }
        if (clean && r >= target) break;
    }
    if (best_mode < 0) return false;
    reroute(cx, b, best_mode);  // deterministic: the same result again
    return true;
}

bool GridRouter::repair_waits(int n) const {
    if (static_cast<std::size_t>(n) >= repair_fail_.size() || repair_fail_[n].seq < 0) return false;
    const RepairBox& f = repair_fail_[n];
    for (std::size_t i = static_cast<std::size_t>(f.seq); i < repair_wins_.size(); ++i)
        if (boxes_overlap(f.box, repair_wins_[i].box)) return false;
    return true;
}

int GridRouter::repair_round(Ctx& cx, const std::vector<int>& order, int round) {
    int gained = 0;
    for (std::size_t at = 0; at < order.size(); ++at) {
        const int n = order[at];
        if (out_of_time()) break;
        if (!extra_left()) {
            // The real loop stops here, before testing eligibility. Report the incomplete
            // non-fanout nets left in this round, without predicting their searches.
            if (phase_open_.budget_limit >= 0) {
                for (std::size_t i = at; i < order.size(); ++i) {
                    const int pending = order[i];
                    if (states_[pending].routed < states_[pending].connections && !plans_[pending].fanout)
                        budget_unit(pending, round, i == at ? PhaseProfile::BudgetUnit::denied
                                                            : PhaseProfile::BudgetUnit::unvisited);
                }
            }
            break;
        }
        if (states_[n].routed >= states_[n].connections || plans_[n].fanout) continue;
        budget_unit(n, round, PhaseProfile::BudgetUnit::admitted);
        bool won = false;
        // One net's attempt is a unit of plan item 13 (router_speculate.cpp).
        spec_unit(
            SpecKey{kSpecRepair, n, round, 0},
            [&](std::vector<SpecKey>& out, std::size_t max) { predict_repair(order, at, round, out, max); },
            [&] {
                extra_begin();
                won = try_rip_up(cx, n);
                extra_end();
            });
        if (won) {
            ++gained;
            spec_drop_all();  // the board changed: nothing started ahead of this holds
        }
    }
    spec_finish();  // nothing started ahead outlives the round
    return gained;
}

bool GridRouter::try_rip_up(Ctx& cx, int n) {
    // A net whose last attempt failed is only retried once a later repair changed the
    // board where that attempt worked.
    if (repair_waits(n)) return false;
    ++repair_attempts_;
    const std::size_t mark = undo_.size();
    const long long base = total_routed();
    std::vector<int> locked{n};
    if (repair_net(cx, n, kRepairDepth, locked)) {
        // Moving nets may have freed room for other incomplete nets nearby: a repair that
        // costs a blocker one connection can still pay off when it lets two others in.
        int bx[4];
        if (change_box(mark, bx))
            for (std::size_t o = 0; o < states_.size(); ++o) {
                const NetState& st = states_[o];
                if (out_of_time() || !extra_left()) break;
                if (static_cast<int>(o) == n || st.routed >= st.connections || plans_[o].fanout) continue;
                bool near = touches(static_cast<int>(o), bx);
                for (std::size_t k = 0; !near && k < plans_[o].terms.size(); ++k)
                    for (int t : plans_[o].terms[k])
                        if (node_x(t) >= bx[0] && node_x(t) <= bx[2] && node_y(t) >= bx[1] && node_y(t) <= bx[3]) {
                            near = true;
                            break;
                        }
                if (near) place_net(cx, static_cast<int>(o), st.connections, st.routed);
            }
    }
    RepairBox rb;
    const bool changed = change_box(mark, rb.box);
    if (total_routed() > base && clean_since(mark)) {
        undo_.resize(mark);
        repair_wins_.push_back(rb);
        return true;
    }
    undo_to(mark);
    if (repair_fail_.size() != states_.size()) repair_fail_.assign(states_.size(), RepairBox{});
    if (!changed) {
        // Nothing was kept even briefly: the net's own copper and pads bound the area.
        empty_box(rb.box);
        grow_box(states_[n], rb.box);
        for (const auto& t : plans_[n].terms)
            for (int node : t) {
                rb.box[0] = std::min(rb.box[0], node_x(node));
                rb.box[1] = std::min(rb.box[1], node_y(node));
                rb.box[2] = std::max(rb.box[2], node_x(node));
                rb.box[3] = std::max(rb.box[3], node_y(node));
            }
        widen_box(rb.box);
    }
    rb.seq = static_cast<int>(repair_wins_.size());
    repair_fail_[n] = rb;
    return false;
}

bool GridRouter::boxes_overlap(const int a[4], const int b[4]) {
    return a[0] <= b[2] && b[0] <= a[2] && a[1] <= b[3] && b[1] <= a[3];
}

bool GridRouter::repair_net(Ctx& cx, int n, int depth, std::vector<int>& locked) {
    const std::size_t m0 = undo_.size();
    const int routed0 = states_[n].routed;
    // A move that crosses a net already moved (or the net that started the repair) is undone
    // below; with repair_bar_locked the search goes round them instead.
    const bool barred = bar_locked_copper(cx, n, locked) > 0;
    if (barred) ++repair_barred_searches_;
    if (!reroute(cx, n, 2)) reroute(cx, n, 3);
    if (barred) cx.forbid_on = false;
    if (states_[n].routed <= routed0) {
        undo_to(m0);
        return false;
    }
    // The board was clean: every net in conflict now conflicts with n's new copper.
    std::vector<int> blockers;
    int bx[4];
    if (change_box(m0, bx))
        for (std::size_t o = 0; o < states_.size(); ++o)
            if (static_cast<int>(o) != n && !states_[o].conns.empty() && touches(static_cast<int>(o), bx) &&
                conflicts_in(static_cast<int>(o), bx) > 0)
                blockers.push_back(static_cast<int>(o));
    bool ok = static_cast<int>(blockers.size()) <= kRepairMaxBlockers;
    if (!ok) ++repair_many_rejects_;
    for (int b : blockers)
        if (ok && std::find(locked.begin(), locked.end(), b) != locked.end()) {
            ok = false;
            ++repair_locked_rejects_;
        }
    if (!ok) {
        undo_to(m0);
        return false;
    }
    for (int b : blockers) locked.push_back(b);
    // Move each blocker off n: from its clean part first (keeping most of it), then
    // afresh, without and then with penalised sharing; keep the first clean full
    // restore, else the best clean partial one, else rip it up.
    std::vector<int> target;  // what each blocker had routed
    for (int b : blockers) target.push_back(states_[b].routed);
    for (std::size_t i = 0; i < blockers.size(); ++i) {
        const int b = blockers[i];
        if (!place_net(cx, b, target[i], -1)) {
            change_begin(b);
            states_[b].conns.clear();
            states_[b].junctions.clear();
            states_[b].routed = routed_count(b, {});  // what existing copper still joins
        }
    }
    if (!clean_since(m0)) {
        undo_to(m0);
        return false;
    }
    // Blockers that lost connections may in turn push others aside.
    for (std::size_t i = 0; i < blockers.size(); ++i)
        if (states_[blockers[i]].routed < target[i] && depth > 0 && !out_of_time() && extra_left())
            repair_net(cx, blockers[i], depth - 1, locked);
    return true;
}

}  // namespace kr::grid_router
