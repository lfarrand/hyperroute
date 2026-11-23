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
        if (out_of_time() || !extra_left()) break;
        if (states_[n].routed >= states_[n].connections || plans_[n].fanout) continue;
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
    if (!reroute(cx, n, 2)) reroute(cx, n, 3);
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
    for (int b : blockers)
        if (std::find(locked.begin(), locked.end(), b) != locked.end()) ok = false;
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


// A losing trial is a transaction over member states. A connection which crosses the
// box stays whole as seed copper. Multiple disconnected fixed trees cannot be seeded by
// route_net_from, so leave that member frozen for this trial.
bool GridRouter::region_attempt(Ctx& cx, int target, const std::vector<int>& members, const int box[4], bool share, std::string& outcome) {
    struct Seed {
        int net;
        int before;
        std::vector<Conn> copper;
        std::vector<uint8_t> pads;
        std::vector<uint8_t> joined;
    };
    std::vector<Seed> seeds;
    for (int net : members) {
        Seed s{net, states_[net].routed, {}, {}, joined_pads(net)};
        if (!clean_seed(net, s.copper, s.pads, false, box)) {
            if (net == target) {
                outcome = "outside copper is not one seedable tree";
                return false;
            }
            continue;
        }
        seeds.push_back(std::move(s));
    }

    const auto mark = undo_.size();
    for (const auto& s : seeds) {
        change_begin(s.net);
        seed_state(s.net, undo_.back().st, s.copper, s.pads);
        stamp_net(s.net, +1);
    }
    // Only the clipped trials get fresh history. Restore the exact float values, including
    // on acceptance, so diagnostics and subsequent targets see the original negotiation history.
    std::vector<std::pair<std::size_t, float>> history;
    for (int l = 0; l < nl_; ++l)
        for (int y = box[1]; y <= box[3]; ++y)
            for (int x = box[0]; x <= box[2]; ++x) {
                const auto i = idx(l, x, y);
                if (hist_[i] != 0) {
                    history.emplace_back(i, hist_[i]);
                    set_history(i, 0.0f);
                }
            }
    cx.clipped = true;
    std::copy_n(box, 4, cx.clip);
    auto place = [&](const Seed& s) {
        stamp_net(s.net, -1);
        route_net_from(cx, s.net, s.copper, s.pads);
        stamp_net(s.net, +1);
    };
    hard_ = !share;
    pres_ = 0;
    penalised_ = share;
    for (const auto& s : seeds) {
        if (cx.region_exhausted() || out_of_time()) break;
        place(s);
    }
    // Fixed outside copper remains stamped. Negotiate only conflicted member trees.
    // Undo every history increment in reverse, then restore the pre-trial history.
    std::vector<std::pair<std::size_t, float>> bumps;
    if (share) {
        pres_ = 1.0f;
        for (int pass = 0; pass < 8 && !cx.region_exhausted() && !out_of_time(); ++pass) {
            std::vector<const Seed*> next;
            for (const auto& s : seeds) {
                std::vector<int> cells;
                if (!conflicts(s.net, &cells) && states_[s.net].routed == states_[s.net].connections) continue;
                next.push_back(&s);
                for (int cell : cells) {
                    const int x = node_x(cell), y = node_y(cell);
                    if (x < box[0] || y < box[1] || x > box[2] || y > box[3]) continue;
                    const auto k = static_cast<std::size_t>(cell);
                    bumps.emplace_back(k, hist_[k]);
                    add_history(k);
                }
            }
            if (next.empty()) break;
            for (const Seed* s : next) {
                if (cx.region_exhausted() || out_of_time()) break;
                place(*s);
            }
            pres_ = static_cast<float>(pres_ * opt_.pres_growth);
        }
    }
    hard_ = true;
    pres_ = 0;
    penalised_ = false;
    if (share) {
        for (const auto& s : seeds) {
            if (cx.region_exhausted() || out_of_time()) break;
            if (conflicts(s.net) > 0) place(s);
        }
    }
    cx.clipped = cx.clip_failed = false;
    for (auto it = bumps.rbegin(); it != bumps.rend(); ++it) set_history(it->first, it->second);
    for (auto [i, old] : history) set_history(i, old);

    bool keep = !out_of_time() && !cx.region_exhausted() && clean_since(mark);
    for (const auto& s : seeds) {
        if (!keep) break;
        const auto joined = joined_pads(s.net);
        keep = states_[s.net].routed >= s.before + (s.net == target ? 1 : 0);
        for (std::size_t k = 0; keep && k < s.joined.size(); ++k)
            if (s.joined[k] && !joined[k]) keep = false;
    }
    outcome = cx.region_exhausted() ? "budget" : (out_of_time() ? "stopped" : (clean_since(mark) ? "clean" : "conflict"));
    for (const auto& s : seeds) {
        outcome += " " + b_.nets[s.net].name + "=" + std::to_string(s.before) + "/" + std::to_string(states_[s.net].routed);
    }
    if (keep) undo_.resize(mark);
    else undo_to(mark);
    return keep;
}

void GridRouter::region_repair_pass(Ctx& cx, const std::vector<int>& order, RouteResult& res) {
    // The ordinary passes, including cleanup second chance, have already spent their work.
    // Divide only the residue, capped again at the item's 20% overhead. Charge fine and
    // coarse expansions. No backward heuristic runs in the bounded searches.
    const auto work = [&] { return cx.expansions + cx.coarse_expansions; };
    long long allowance = std::min(extra_budget_ - extra_spent(), work_now().expansions / 5);
    if (opt_.region_budget > 0) allowance = std::min(allowance, opt_.region_budget);
    std::vector<int> targets;
    for (int n : order) {
        if (states_[n].routed < states_[n].connections && !plans_[n].fanout) targets.push_back(n);
        if (targets.size() == 8) break;
    }
    if (allowance <= 0 || targets.empty()) return;
    const auto start = work(), end = start + allowance;
    for (std::size_t i = 0; i < targets.size() && !out_of_time(); ++i) {
        const int target = targets[i];
        const auto begin = work();
        const long long quota = (end - begin) / static_cast<long long>(targets.size() - i);
        if (quota <= 0) continue;
        int path[4];
        empty_box(path);
        cx.region_limit = begin + std::max(1LL, quota / 3);
        const auto gaps = explain_net(target, path);
        std::vector<int> blockers;
        for (const auto& gap : gaps)
            for (const auto& blocker : gap.blockers)
                for (int n : order)
                    if (b_.nets[n].name == blocker.net && !plans_[n].fanout &&
                        std::find(blockers.begin(), blockers.end(), n) == blockers.end())
                        blockers.push_back(n);
        bool won = false;
        int attempts = 0;
        std::string moved;
        if (path[2] >= 0 && blockers.size() <= 6) {
            for (int trial = 0; trial < 6 && !won && !out_of_time(); ++trial) {
                std::vector<int> members = blockers;
                if (trial <= 3 && members.size() > 2) members.resize(2);
                int envelope[4];
                std::copy_n(path, 4, envelope);
                if (trial >= 3) {
                    for (int n : members) grow_box(states_[n], envelope);
                    grow_box(states_[target], envelope);
                }
                const int margin = trial < 3 ? 16 : 32;
                const int box[4] = {std::max(0, envelope[0] - margin), std::max(0, envelope[1] - margin),
                                    std::min(nx_ - 1, envelope[2] + margin), std::min(ny_ - 1, envelope[3] + margin)};
                if (static_cast<long long>(box[2] - box[0] + 1) * (box[3] - box[1] + 1) * nl_ > 2'000'000) break;
                if (trial % 3 == 1) std::reverse(members.begin(), members.end());
                if (trial == 1 || trial == 5) members.push_back(target);
                else members.insert(members.begin(), target);
                cx.region_limit = work() + (begin + quota - work()) / (6 - trial);
                if (cx.region_exhausted()) continue;
                ++attempts;
                std::string outcome;
                const auto trial_start = work();
                won = region_attempt(cx, target, members, box, trial >= 2, outcome);
                note(res, "region trial " + b_.nets[target].name + " " + std::to_string(trial + 1) + " " +
                          std::to_string(work() - trial_start) + " expansions: " + outcome);
                if (won) {
                    for (int n : members) moved += " " + b_.nets[n].name;
                    const auto lo = center(box[0], box[1]), hi = center(box[2], box[3]);
                    moved += " box_um " + std::to_string(lo.x) + " " + std::to_string(lo.y)
                           + " " + std::to_string(hi.x) + " " + std::to_string(hi.y);
                }
            }
        }
        note(res, "region repair " + b_.nets[target].name + (won ? " accepted" : " unchanged") + ", " +
                  std::to_string(attempts) + " trials, " + std::to_string(work() - begin) + "/" +
                  std::to_string(quota) + " expansions, " + std::to_string(blockers.size()) + " blockers" + moved);
    }
    cx.region_limit = -1;
    extra_used_ += work() - start;
}

}  // namespace kr::grid_router
