// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Rip-up repair, its undo log, and parallel wave evaluation (plan item 64, Step S6).
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/unrouted_explain.hpp"

#include <cstring>
#include <limits>
#include <queue>
#include <unordered_set>

namespace kr::grid_router {

void GridRouter::ov_stamp_net(Ctx& cx, int net, int delta) const {
    RepairOverlay& ov = *cx.ov;
    const NetState& st_ref = state_of(cx, net);
    if (st_ref.conns.empty()) return;
    RepairOverlay::OvNet& entry = ov.ensure(net, states_, net_box_, net_stamped_);
    entry.stamped = delta > 0 ? 1 : 0;
    if (delta > 0) build_exact_items_state(net, entry.st, entry.exact_items);
    else entry.exact_items.clear();
    ++ov.epoch;
    ++ov.stamps;
    ov.begin_stamp();
    auto stamp_exact = [&](std::size_t i, std::size_t c, int x, int y) {
        uint8_t& mk = ov.stamp_mark_at(i);
        if (mk == 3) return;
        const int de = (mk & 1) ? 0 : delta;
        const int dm = (mk & 2) ? 0 : delta;
        mk = 3;
        ov_add_node_delta(cx, ov, i, de, dm);
        ov_touch_site_blk(cx, ov, c, blk_idx(x, y));
    };
    auto stamp_margin = [&](std::size_t i, std::size_t c, int x, int y) {
        uint8_t& mk = ov.stamp_mark_at(i);
        if (mk & 2) return;
        mk |= 2;
        ov_add_node_delta(cx, ov, i, 0, delta);
        ov_touch_site_blk(cx, ov, c, blk_idx(x, y));
    };
    visit_stamp_state(net, entry.st, stamp_exact, stamp_margin);
    if (delta > 0) {
        int bx0 = nx_, by0 = ny_, bx1 = -1, by1 = -1;
        for (const auto& c : entry.st.conns)
            for (int n : c.nodes) {
                const int x = node_x(n), y = node_y(n);
                bx0 = std::min(bx0, x);
                by0 = std::min(by0, y);
                bx1 = std::max(bx1, x);
                by1 = std::max(by1, y);
            }
        entry.box = {bx0, by0, bx1, by1};
    }
}

bool GridRouter::repair_extra_left(Ctx& cx) {
    if (!cx.ov) return extra_left();
    const long long spent = cx.expansions + cx.heur_expansions - cx.known_fail_expansions;
    const bool left = spent < cx.ov->budget_rem;
    if (!left) {
        cx.ov->starved = true;
        ++cx.ov->inner_denials;
    }
    return left;
}

void GridRouter::change_begin(Ctx& cx, int net) {
    if (cx.ov) {
        ov_stamp_net(cx, net, -1);
        cx.ov->undo.push_back({net, state_of(cx, net)});
        return;
    }
    stamp_net(net, -1);
    undo_.push_back({net, states_[net]});
}

void GridRouter::undo_to(Ctx& cx, std::size_t mark) {
    if (cx.ov) {
        auto& ulog = cx.ov->undo;
        while (ulog.size() > mark) {
            Undo u = std::move(ulog.back());
            ulog.pop_back();
            ov_stamp_net(cx, u.net, -1);
            state_mut(cx, u.net) = std::move(u.st);
            ov_stamp_net(cx, u.net, +1);
        }
        return;
    }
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

long long GridRouter::total_routed(const Ctx& cx) const {
    if (!cx.ov) return total_routed();
    long long t = cx.ov->base_total_routed;
    for (const auto& e : cx.ov->nets)
        t += static_cast<long long>(e.st.routed) - static_cast<long long>(states_[static_cast<std::size_t>(e.net)].routed);
    return t;
}

bool GridRouter::change_box(const Ctx& cx, std::size_t mark, int bx[4]) const {
    const auto& ulog = cx.ov ? cx.ov->undo : undo_;
    empty_box(bx);
    for (std::size_t i = mark; i < ulog.size(); ++i) {
        grow_box(ulog[i].st, bx);
        grow_box(state_of(cx, ulog[i].net), bx);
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

bool GridRouter::touches(const Ctx& cx, int net, const int bx[4]) const {
    const NetState& st = state_of(cx, net);
    if (st.conns.empty() || !boxes_overlap(net_box_of(&cx, net).data(), bx)) return false;
    for (const auto& c : st.conns)
        for (int n : c.nodes) {
            const int x = node_x(n), y = node_y(n);
            if (x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3]) return true;
        }
    return false;
}

std::vector<int> GridRouter::conflicts_in_box(const Ctx& cx, const int bx[4]) const {
    std::vector<int> c(states_.size(), 0);
    for (std::size_t o = 0; o < states_.size(); ++o) {
        const int oi = static_cast<int>(o);
        if (!state_of(cx, oi).conns.empty() && touches(cx, oi, bx)) c[o] = conflicts_in(oi, bx, &cx);
    }
    return c;
}

bool GridRouter::clean_since(const Ctx& cx, std::size_t mark) const {
    int bx[4];
    if (!change_box(cx, mark, bx)) return true;
    for (std::size_t o = 0; o < states_.size(); ++o) {
        const int oi = static_cast<int>(o);
        if (!state_of(cx, oi).conns.empty() && touches(cx, oi, bx) && conflicts_in(oi, bx, &cx) > 0)
            return false;
    }
    return true;
}

bool GridRouter::reroute(Ctx& cx, int net, int mode) {
    if (cx.ov) ++cx.ov->reroutes;
    else ++repair_reroutes_;
    std::vector<Conn> seed;
    std::vector<uint8_t> pads;
    const bool from_seed = mode == 0 || mode == 2;
    if (from_seed && !clean_seed(net, seed, pads, /*need_conflict=*/false, &cx)) return false;
    change_begin(cx, net);
    const bool penalised = mode >= 2;
    if (cx.ov) {
        if (penalised) {
            cx.ov->hard = false;
            cx.ov->pres = kPenalisedPres;
            cx.ov->penalised = true;
        }
        if (from_seed) route_net_from(cx, net, seed, pads);
        else route_net(cx, net);
        cx.ov->hard = true;
        cx.ov->pres = 0;
        cx.ov->penalised = false;
        ov_stamp_net(cx, net, +1);
        return true;
    }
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
        if (cx.ov && (cx.ov->aborted || cx.ov->cancelled())) {
            cx.ov->aborted = true;
            return false;
        }
        if (out_of_time() || !repair_extra_left(cx)) break;
        const std::size_t mk = cx.ov ? cx.ov->undo.size() : undo_.size();
        if (!reroute(cx, b, mode)) continue;
        if (cx.ov && cx.ov->aborted) {
            undo_to(cx, mk);
            return false;
        }
        int bx[4];
        change_box(cx, mk, bx);
        const std::vector<int> after = conflicts_in_box(cx, bx);
        const int r = state_of(cx, b).routed;
        undo_to(cx, mk);
        const std::vector<int> before = conflicts_in_box(cx, bx);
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
    return !(cx.ov && cx.ov->aborted);
}

bool GridRouter::repair_waits(int n) const {
    if (static_cast<std::size_t>(n) >= repair_fail_.size() || repair_fail_[n].seq < 0) return false;
    const RepairBox& f = repair_fail_[n];
    for (std::size_t i = static_cast<std::size_t>(f.seq); i < repair_wins_.size(); ++i)
        if (boxes_overlap(f.box, repair_wins_[i].box)) return false;
    return true;
}

GridRouter::RepairAttemptResult GridRouter::run_repair_attempt(Ctx& cx, int net, long long base_routed,
                                                               long long budget_rem, std::size_t my_k,
                                                               const std::atomic<std::size_t>* cancel_at) {
    RepairAttemptResult res;
    res.skipped = false;
    if (cancel_at && my_k > cancel_at->load(std::memory_order_relaxed)) {
        res.aborted = true;
        return res;
    }
    if (!cx.repair_ov) cx.repair_ov = std::make_unique<RepairOverlay>();
    RepairOverlay& ov = *cx.repair_ov;
    ov.init(states_.size(), static_cast<std::size_t>(blk_nx_) * static_cast<std::size_t>(blk_ny_));
    ov.hard = true;
    ov.pres = 0.0f;
    ov.penalised = false;
    ov.epoch = 1;
    ov.base_total_routed = base_routed;
    ov.budget_rem = budget_rem;
    ov.starved = false;
    ov.aborted = false;
    ov.inner_denials = 0;
    ov.attempts = 0;
    ov.reroutes = 0;
    ov.locked_rejects = 0;
    ov.many_rejects = 0;
    ov.barred_searches = 0;
    ov.stamps = 0;
    ov.conflict_calls = 0;
    ov.forbid_seq = 0;
    ov.result_box = RepairBox{};
    ov.my_k = my_k;
    ov.cancel_at = cancel_at;

    std::array<long long, kSpecCountN> before{};
    for (std::size_t i = 0; i < kSpecCountN; ++i) {
        before[i] = cx.*kSpecCounts[i];
        cx.*kSpecCounts[i] = 0;
    }
    const SearchRepeats rep0 = cx.rep;
    const LegalityCounts leg0 = cx.legality;
    const TargetFailureCounts tf0 = cx.target_failures;
    const bool prev_spec_record = cx.spec_record;
    const bool prev_concurrent = cx.concurrent;
    const bool prev_clipped = cx.clipped;
    const bool prev_clip_failed = cx.clip_failed;
    cx.rep = {};
    cx.legality = {};
    cx.target_failures = {};
    cx.spec_attempts.counts.clear();
    cx.spec_seen.clear();
    cx.spec_top.clear();
    cx.spec_record = true;
    cx.concurrent = false;
    cx.clipped = false;
    cx.clip_failed = false;
    cx.hcache_valid = false;
    cx.occ_epoch = -1;
    cx.ov = &ov;

    struct Guard {
        Ctx& cx;
        RepairOverlay& ov;
        const std::array<long long, kSpecCountN>& before;
        const SearchRepeats& rep0;
        const LegalityCounts& leg0;
        const TargetFailureCounts& tf0;
        bool prev_spec_record, prev_concurrent, prev_clipped, prev_clip_failed;
        ~Guard() {
            for (std::size_t i = 0; i < kSpecCountN; ++i) cx.*kSpecCounts[i] = before[i];
            cx.rep = rep0;
            cx.legality = leg0;
            cx.target_failures = tf0;
            cx.spec_attempts.counts.clear();
            cx.spec_seen.clear();
            cx.spec_top.clear();
            cx.spec_record = prev_spec_record;
            cx.concurrent = prev_concurrent;
            cx.clipped = prev_clipped;
            cx.clip_failed = prev_clip_failed;
            ov_clear(cx, ov);
            cx.ov = nullptr;
            maybe_recycle_scratch(cx);
        }
    } guard{cx, ov, before, rep0, leg0, tf0, prev_spec_record, prev_concurrent, prev_clipped, prev_clip_failed};

    const bool won = try_rip_up(cx, net);
    res.aborted = ov.aborted;
    res.stopped = stopped_early_.load(std::memory_order_relaxed);
    res.starved = ov.starved;
    res.won = won && !ov.aborted;
    res.used = cx.expansions + cx.heur_expansions - cx.known_fail_expansions;
    res.inner_denials = ov.inner_denials;
    res.attempts = ov.attempts;
    res.reroutes = ov.reroutes;
    res.locked_rejects = ov.locked_rejects;
    res.many_rejects = ov.many_rejects;
    res.barred_searches = ov.barred_searches;
    res.stamps = ov.stamps;
    res.conflict_calls = ov.conflict_calls;
    res.forbid_seq = ov.forbid_seq;
    res.box = ov.result_box;
    if (res.won) {
        for (auto& e : ov.nets) {
            if (!(e.st == states_[static_cast<std::size_t>(e.net)]))
                res.changes.push_back({e.net, std::move(e.st)});
        }
    }
    for (std::size_t i = 0; i < kSpecCountN; ++i) res.counts[i] = cx.*kSpecCounts[i];
    res.rep = cx.rep;
    res.legality = cx.legality;
    res.target_failures = cx.target_failures;
    res.connections = std::move(cx.spec_attempts);
    res.seen.swap(cx.spec_seen);
    res.top.swap(cx.spec_top);
    return res;
}

int GridRouter::repair_round_parallel(Ctx& cx, const std::vector<int>& order, int round) {
    // Fixed wave size independent of thread count so batch profile counts and output are
    // identical across 1..N threads and byte-identical to sequential repair_round.
    constexpr std::size_t kRepairWave = 64;
    int gained = 0;
    std::size_t at = 0;
    while (at < order.size()) {
        if (out_of_time()) break;
        if (!extra_left()) {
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
        const int first_net = order[at];
        if (states_[first_net].routed >= states_[first_net].connections || plans_[first_net].fanout) {
            ++at;
            continue;
        }
        if (repair_waits(first_net)) {
            budget_unit(first_net, round, PhaseProfile::BudgetUnit::admitted);
            ++at;
            continue;
        }
        struct WaveItem {
            std::size_t order_idx = 0;
            int net = -1;
        };
        std::vector<WaveItem> wave;
        wave.reserve(kRepairWave);
        std::size_t scan = at;
        while (scan < order.size() && wave.size() < kRepairWave) {
            const int n = order[scan];
            if (states_[n].routed < states_[n].connections && !plans_[n].fanout && !repair_waits(n))
                wave.push_back({scan, n});
            ++scan;
        }
        if (wave.size() == 1) {
            const int n = wave[0].net;
            budget_unit(n, round, PhaseProfile::BudgetUnit::admitted);
            extra_begin();
            const bool won = try_rip_up(cx, n);
            extra_end();
            ++phase_open_.batches;
            ++phase_open_.batched_nets;
            if (won) ++gained;
            at = wave[0].order_idx + 1;
            continue;
        }

        const long long base_routed = total_routed();
        const long long used0 = extra_used_;
        const long long rem0 = extra_budget_ - used0;
        std::vector<RepairAttemptResult> results(wave.size());
        std::atomic<std::size_t> cancel_at{wave.size()};
        const bool shuffled = opt_.pool_shuffle != 0;
        pool_->run(
            wave.size(),
            [&](std::size_t ti, std::size_t k) {
                if (k > cancel_at.load(std::memory_order_relaxed)) {
                    results[k].skipped = false;
                    results[k].aborted = true;
                    return;
                }
                Ctx& wcx = worker_ctx(ti);
                RepairAttemptResult r = run_repair_attempt(wcx, wave[k].net, base_routed, rem0, k, &cancel_at);
                if (r.won) {
                    std::size_t cur = cancel_at.load(std::memory_order_relaxed);
                    while (k < cur && !cancel_at.compare_exchange_weak(cur, k, std::memory_order_relaxed)) {}
                }
                results[k] = std::move(r);
            },
            [&] { return out_of_time(); },
            WorkerPool::Deal::Spread,
            shuffled ? opt_.pool_shuffle + 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t>(pool_->tasks_run() + 1) : 0);

        int committed_in_wave = 0;
        long long wave_committed_exp = 0;
        for (std::size_t k = 0; k < wave.size(); ++k) {
            bool stop_wave = false;
            while (at < wave[k].order_idx) {
                if (out_of_time() || !extra_left()) {
                    stop_wave = true;
                    break;
                }
                const int m = order[at];
                if (states_[m].routed < states_[m].connections && !plans_[m].fanout)
                    budget_unit(m, round, PhaseProfile::BudgetUnit::admitted);
                ++at;
            }
            if (stop_wave || out_of_time() || !extra_left()) break;

            const int n = wave[k].net;
            RepairAttemptResult& r = results[k];
            const bool exact_budget = (extra_used_ == used0);
            const bool budget_ok = exact_budget || (!r.starved && extra_used_ + r.used < extra_budget_);
            const bool valid = !r.skipped && !r.aborted && !r.stopped && budget_ok;
            if (!valid) {
                // Budget boundary crossed mid-wave (or a stop interrupted the worker): run this
                // net serially against the exact remaining budget, then re-evaluate.
                budget_unit(n, round, PhaseProfile::BudgetUnit::admitted);
                extra_begin();
                const bool won = try_rip_up(cx, n);
                extra_end();
                if (won) ++gained;
                at = wave[k].order_idx + 1;
                break;
            }

            budget_unit(n, round, PhaseProfile::BudgetUnit::admitted);
            if (phase_open_.budget_limit >= 0) {
                phase_open_.budget_units.back().spent = r.used;
                phase_open_.budget_units.back().inner_denials = r.inner_denials;
            }
            extra_used_ += r.used;
            for (std::size_t i = 0; i < kSpecCountN; ++i) cx.*kSpecCounts[i] += r.counts[i];
            cx.attempts.merge(r.connections);
            cx.rep += r.rep;
            cx.legality += r.legality;
            cx.target_failures += r.target_failures;
            for (const auto& e : r.seen) {
                detail::SearchKey kx, kc;
                const uint32_t fg = e.forbid_on ? (repair_forbid_base_ + e.forbid_seq) : 0;
                key_finish(e.pre, e.net, e.forbid_on, fg, e.forbid_bars, e.win[0], e.win[1], e.win[2], e.win[3], kx, kc);
                note_seen(cx, kx, kc, seen_exact_.find(kx), seen_content_.find(kc), e.found, e.expansions);
            }
            repair_forbid_base_ += r.forbid_seq;
            if (opt_.profile_searches > 0)
                for (const auto& rec : r.top) keep_top(cx.top, rec, static_cast<std::size_t>(opt_.profile_searches));
            repair_attempts_ += r.attempts;
            repair_reroutes_ += r.reroutes;
            repair_locked_rejects_ += r.locked_rejects;
            repair_many_rejects_ += r.many_rejects;
            repair_barred_searches_ += r.barred_searches;
            conflict_calls_ += r.conflict_calls;
            ++committed_in_wave;
            wave_committed_exp += r.counts[0] + r.counts[4];

            if (r.won) {
                const long long stamps0 = stamps_;
                for (auto& ch : r.changes) {
                    const bool copper = !(states_[static_cast<std::size_t>(ch.net)].conns == ch.st.conns);
                    if (copper) stamp_net(ch.net, -1);
                    states_[static_cast<std::size_t>(ch.net)] = std::move(ch.st);
                    if (copper) stamp_net(ch.net, +1);
                }
                stamps_ = stamps0 + r.stamps;
                repair_wins_.push_back(r.box);
                ++gained;
                at = wave[k].order_idx + 1;
                break;  // board changed: remaining prefetched attempts in this wave are stale
            }
            stamps_ += r.stamps;
            if (repair_fail_.size() != states_.size()) repair_fail_.assign(states_.size(), RepairBox{});
            r.box.seq = static_cast<int>(repair_wins_.size());
            repair_fail_[static_cast<std::size_t>(n)] = r.box;
            at = wave[k].order_idx + 1;
        }
        if (committed_in_wave > 0) {
            ++phase_open_.batches;
            phase_open_.batched_nets += committed_in_wave;
            phase_open_.parallel_expansions += wave_committed_exp;
        }
    }
    if (gained == 0 && !spec_master_ && witnessed_repair_mode_ != 0 && witnessed_repair_passes_ < 2 &&
        extra_left() && !out_of_time()) {
        gained += witnessed_repair_pass(cx, order, round);
    }
    return gained;
}

int GridRouter::repair_round(Ctx& cx, const std::vector<int>& order, int round) {
    if (opt_.wide_batch && !spec_master_ && pool_)
        return repair_round_parallel(cx, order, round);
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
    if (gained == 0 && !spec_master_ && witnessed_repair_mode_ != 0 && witnessed_repair_passes_ < 2 &&
        extra_left() && !out_of_time()) {
        gained += witnessed_repair_pass(cx, order, round);
    }
    return gained;
}

bool GridRouter::try_rip_up(Ctx& cx, int n) {
    // A net whose last attempt failed is only retried once a later repair changed the
    // board where that attempt worked.
    if (repair_waits(n)) return false;
    if (cx.ov && (cx.ov->aborted || cx.ov->cancelled())) {
        cx.ov->aborted = true;
        return false;
    }
    if (cx.ov) ++cx.ov->attempts;
    else ++repair_attempts_;
    const std::size_t mark = cx.ov ? cx.ov->undo.size() : undo_.size();
    const long long base = total_routed(cx);
    std::vector<int> locked{n};
    if (repair_net(cx, n, kRepairDepth, locked)) {
        // Moving nets may have freed room for other incomplete nets nearby: a repair that
        // costs a blocker one connection can still pay off when it lets two others in.
        int bx[4];
        if (change_box(cx, mark, bx))
            for (std::size_t o = 0; o < states_.size(); ++o) {
                const int oi = static_cast<int>(o);
                const NetState& st = state_of(cx, oi);
                if (cx.ov && (cx.ov->aborted || cx.ov->cancelled())) {
                    cx.ov->aborted = true;
                    break;
                }
                if (out_of_time() || !repair_extra_left(cx)) break;
                if (oi == n || st.routed >= st.connections || plans_[o].fanout) continue;
                bool near = touches(cx, oi, bx);
                for (std::size_t k = 0; !near && k < plans_[o].terms.size(); ++k)
                    for (int t : plans_[o].terms[k])
                        if (node_x(t) >= bx[0] && node_x(t) <= bx[2] && node_y(t) >= bx[1] && node_y(t) <= bx[3]) {
                            near = true;
                            break;
                        }
                if (near) place_net(cx, oi, st.connections, st.routed);
            }
    }
    if (cx.ov && cx.ov->aborted) {
        undo_to(cx, mark);
        return false;
    }
    RepairBox rb;
    const bool changed = change_box(cx, mark, rb.box);
    if (total_routed(cx) > base && clean_since(cx, mark)) {
        if (cx.ov) {
            cx.ov->undo.resize(mark);
            cx.ov->result_box = rb;
            return true;
        }
        undo_.resize(mark);
        repair_wins_.push_back(rb);
        return true;
    }
    undo_to(cx, mark);
    if (!changed) {
        // Nothing was kept even briefly: the net's own copper and pads bound the area.
        empty_box(rb.box);
        grow_box(state_of(cx, n), rb.box);
        for (const auto& t : plans_[n].terms)
            for (int node : t) {
                rb.box[0] = std::min(rb.box[0], node_x(node));
                rb.box[1] = std::min(rb.box[1], node_y(node));
                rb.box[2] = std::max(rb.box[2], node_x(node));
                rb.box[3] = std::max(rb.box[3], node_y(node));
            }
        widen_box(rb.box);
    }
    if (cx.ov) {
        cx.ov->result_box = rb;
        return false;
    }
    if (repair_fail_.size() != states_.size()) repair_fail_.assign(states_.size(), RepairBox{});
    rb.seq = static_cast<int>(repair_wins_.size());
    repair_fail_[n] = rb;
    return false;
}

bool GridRouter::boxes_overlap(const int a[4], const int b[4]) {
    return a[0] <= b[2] && b[0] <= a[2] && a[1] <= b[3] && b[1] <= a[3];
}

bool GridRouter::repair_net(Ctx& cx, int n, int depth, std::vector<int>& locked) {
    if (cx.ov && (cx.ov->aborted || cx.ov->cancelled())) {
        cx.ov->aborted = true;
        return false;
    }
    const std::size_t m0 = cx.ov ? cx.ov->undo.size() : undo_.size();
    const int routed0 = state_of(cx, n).routed;
    // A move that crosses a net already moved (or the net that started the repair) is undone
    // below; with repair_bar_locked the search goes round them instead.
    const bool barred = bar_locked_copper(cx, n, locked) > 0;
    if (barred) {
        if (cx.ov) ++cx.ov->barred_searches;
        else ++repair_barred_searches_;
    }
    if (!reroute(cx, n, 2)) reroute(cx, n, 3);
    if (barred) cx.forbid_on = false;
    if (cx.ov && cx.ov->aborted) {
        undo_to(cx, m0);
        return false;
    }
    if (state_of(cx, n).routed <= routed0) {
        undo_to(cx, m0);
        return false;
    }
    // The board was clean: every net in conflict now conflicts with n's new copper.
    std::vector<int> blockers;
    int bx[4];
    if (change_box(cx, m0, bx))
        for (std::size_t o = 0; o < states_.size(); ++o) {
            const int oi = static_cast<int>(o);
            if (oi != n && !state_of(cx, oi).conns.empty() && touches(cx, oi, bx) &&
                conflicts_in(oi, bx, &cx) > 0)
                blockers.push_back(oi);
        }
    bool ok = static_cast<int>(blockers.size()) <= kRepairMaxBlockers;
    if (!ok) {
        if (cx.ov) ++cx.ov->many_rejects;
        else ++repair_many_rejects_;
    }
    for (int b : blockers)
        if (ok && std::find(locked.begin(), locked.end(), b) != locked.end()) {
            ok = false;
            if (cx.ov) ++cx.ov->locked_rejects;
            else ++repair_locked_rejects_;
        }
    if (!ok) {
        undo_to(cx, m0);
        return false;
    }
    for (int b : blockers) locked.push_back(b);
    // Move each blocker off n: from its clean part first (keeping most of it), then
    // afresh, without and then with penalised sharing; keep the first clean full
    // restore, else the best clean partial one, else rip it up.
    std::vector<int> target;  // what each blocker had routed
    for (int b : blockers) target.push_back(state_of(cx, b).routed);
    for (std::size_t i = 0; i < blockers.size(); ++i) {
        const int b = blockers[i];
        if (cx.ov && (cx.ov->aborted || cx.ov->cancelled())) {
            cx.ov->aborted = true;
            undo_to(cx, m0);
            return false;
        }
        if (!place_net(cx, b, target[i], -1)) {
            if (cx.ov && cx.ov->aborted) {
                undo_to(cx, m0);
                return false;
            }
            change_begin(cx, b);
            NetState& bst = state_mut(cx, b);
            bst.conns.clear();
            bst.junctions.clear();
            bst.routed = routed_count(b, {});  // what existing copper still joins
        }
    }
    if (cx.ov && cx.ov->aborted) {
        undo_to(cx, m0);
        return false;
    }
    if (!clean_since(cx, m0)) {
        undo_to(cx, m0);
        return false;
    }
    // Blockers that lost connections may in turn push others aside.
    for (std::size_t i = 0; i < blockers.size(); ++i) {
        if (cx.ov && (cx.ov->aborted || cx.ov->cancelled())) {
            cx.ov->aborted = true;
            undo_to(cx, m0);
            return false;
        }
        if (state_of(cx, blockers[i]).routed < target[i] && depth > 0 && !out_of_time() && repair_extra_left(cx))
            repair_net(cx, blockers[i], depth - 1, locked);
    }
    if (cx.ov && cx.ov->aborted) {
        undo_to(cx, m0);
        return false;
    }
    return true;
}

// =============================================================================
// Steps C4 & C5 (Plan items 14 & 53):
//   - Witnessed-neighbourhood legal-approach repair with strict width-floor
//     enforcement and atomic rollback.
//   - Bounded multi-tree local rip and outside-tree reconnection / regional
//     re-negotiation for open connections remaining after ordinary rip-up repair.
// =============================================================================

namespace {

constexpr int kWitnessMaxTargets = 8;
constexpr int kWitnessMaxBlockers = 6;
constexpr int kWitnessMaxApproaches = 4;
constexpr int kWitnessMaxSeedTerms = 4;
constexpr int kWitnessMaxStubSteps = 4;
constexpr int kRegionNegPasses = 10;
constexpr long long kRegionMaxLayerCells = 1'500'000;
constexpr long long kWitnessBudgetFloor = 35'000;
constexpr double kWitnessBudgetShare = 0.02;

inline bool node_in_box(int x, int y, const int bx[4]) {
    return x >= bx[0] && x <= bx[2] && y >= bx[1] && y <= bx[3];
}

inline double box_dist(const int a[4], const int b[4]) {
    const double dx = static_cast<double>(std::max({0, a[0] - b[2], b[0] - a[2]}));
    const double dy = static_cast<double>(std::max({0, a[1] - b[3], b[1] - a[3]}));
    return std::sqrt(dx * dx + dy * dy);
}

struct SearchModeGuard {
    bool& hard;
    bool& exact_hard;
    float& pres;
    bool& penalised;
    bool& want_clean;
    bool& forbid_on;
    long long& exp_limit;
    bool& no_heur;
    double& search_weight;
    double& via_cost;
    bool& clipped;
    bool& clip_failed;
    bool s_hard, s_exact_hard, s_penalised, s_want_clean, s_forbid_on, s_no_heur, s_clipped, s_clip_failed;
    float s_pres;
    long long s_exp_limit;
    double s_search_weight, s_via_cost;
    SearchModeGuard(bool& h, bool& eh, float& pr, bool& pen, bool& wc, bool& fo, long long& el, bool& nh, double& sw,
                    double& vc, bool& cl, bool& cf)
        : hard(h), exact_hard(eh), pres(pr), penalised(pen), want_clean(wc), forbid_on(fo), exp_limit(el),
          no_heur(nh), search_weight(sw), via_cost(vc), clipped(cl), clip_failed(cf), s_hard(h), s_exact_hard(eh),
          s_penalised(pen), s_want_clean(wc), s_forbid_on(fo), s_no_heur(nh), s_clipped(cl), s_clip_failed(cf),
          s_pres(pr), s_exp_limit(el), s_search_weight(sw), s_via_cost(vc) {}
    ~SearchModeGuard() {
        hard = s_hard;
        exact_hard = s_exact_hard;
        pres = s_pres;
        penalised = s_penalised;
        want_clean = s_want_clean;
        forbid_on = s_forbid_on;
        exp_limit = s_exp_limit;
        no_heur = s_no_heur;
        search_weight = s_search_weight;
        via_cost = s_via_cost;
        clipped = s_clipped;
        clip_failed = s_clip_failed;
    }
};

}  // namespace

double GridRouter::effective_min_width(int net) const {
    const Net& bn = b_.nets[static_cast<std::size_t>(net)];
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double base_min = p.has_neck ? w_def_ : p.w;
    return std::max({bn.min_width, base_min, w_def_});
}

bool GridRouter::conn_width_floor_ok(int net, const Conn& c) const {
    if (c.nodes.size() != c.narrow.size()) return false;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const double min_w = effective_min_width(net);
    const double neck_w = w_def_;
    for (std::size_t k = 0; k < c.nodes.size(); ++k) {
        if (c.narrow[k] && (!p.has_neck || policy_.is_neckdown_forbidden(net))) return false;
        const bool is_via_step = (k + 1 < c.nodes.size() && node_l(c.nodes[k]) != node_l(c.nodes[k + 1]));
        const bool seg_narrow =
            c.narrow[k] != 0 || (!is_via_step && k + 1 < c.nodes.size() && c.narrow[k + 1] != 0);
        const double seg_w = (p.has_neck && seg_narrow) ? neck_w : p.w;
        if (!(seg_w > 0.0) || seg_w + 1e-6 < min_w) return false;
    }
    return true;
}

bool GridRouter::state_width_floor_ok(int net, const NetState& st) const {
    for (const auto& c : st.conns)
        if (!conn_width_floor_ok(net, c)) return false;
    return true;
}

std::vector<int> GridRouter::pad_components(int net, const NetState& st) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const std::size_t np = p.terms.size();
    const std::size_t nc = st.conns.size();
    std::vector<int> parent(np + nc);
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    auto find = [&](int a) {
        while (parent[static_cast<std::size_t>(a)] != a)
            a = parent[static_cast<std::size_t>(a)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(a)])];
        return a;
    };
    auto unite = [&](int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
    };
    const bool groups = p.group.size() == np;
    if (groups) {
        for (std::size_t k = 0; k < np; ++k)
            if (!p.off(k) && p.group[k] >= 0 && !p.off(static_cast<std::size_t>(p.rep[k])))
                unite(static_cast<int>(k), p.rep[k]);
    }
    RouteMap<int, int> owner;
    auto touch = [&](int node, int elem) {
        auto [it, fresh] = owner.emplace(node, elem);
        if (!fresh) unite(it->second, elem);
    };
    for (std::size_t k = 0; k < np; ++k) {
        if (p.off(k)) continue;
        for (int n : p.terms[k]) touch(n, static_cast<int>(k));
    }
    for (std::size_t i = 0; i < nc; ++i)
        for (int n : st.conns[i].nodes) touch(n, static_cast<int>(np + i));

    std::vector<int> comp(np, -1);
    for (std::size_t k = 0; k < np; ++k)
        if (!p.off(k)) comp[k] = find(static_cast<int>(k));
    return comp;
}

int GridRouter::routed_count_from_state(int net, const NetState& st) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    if (p.fanout) return p.existing;
    const std::vector<int> comp = pad_components(net, st);
    std::vector<int> roots;
    int on = 0;
    for (std::size_t k = 0; k < comp.size(); ++k) {
        if (comp[k] < 0) continue;
        ++on;
        roots.push_back(comp[k]);
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    return std::max(0, on - static_cast<int>(roots.size()));
}

bool GridRouter::preserves_joined_components(int net, const std::vector<int>& before_comp,
                                             const std::vector<int>& after_comp) const {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    if (before_comp.size() != after_comp.size()) return false;
    RouteMap<int, int> mapped;
    for (std::size_t k = 0; k < before_comp.size(); ++k) {
        if (p.off(k) || before_comp[k] < 0) continue;
        auto [it, fresh] = mapped.emplace(before_comp[k], after_comp[k]);
        if (!fresh && it->second != after_comp[k]) return false;
    }
    return true;
}

void GridRouter::local_rip_conns(int net, const NetState& st, const int rbox[4], std::vector<Conn>& kept_conns) const {
    kept_conns.clear();
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const std::size_t np = p.terms.size();
    const std::size_t nc = st.conns.size();
    if (nc == 0) return;

    std::vector<uint8_t> ripped(nc, 0);
    for (std::size_t i = 0; i < nc; ++i) {
        for (int n : st.conns[i].nodes) {
            if (node_in_box(node_x(n), node_y(n), rbox)) {
                ripped[i] = 1;
                break;
            }
        }
    }

    // Iteratively drop any remaining Conn whose surviving connected component holds fewer than
    // 2 on-board pads, so local ripping never leaves dangling antenna stubs.
    const bool groups = p.group.size() == np;
    bool pruned = true;
    while (pruned) {
        pruned = false;
        std::vector<int> parent(np + nc);
        for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
        auto find = [&](int a) {
            while (parent[static_cast<std::size_t>(a)] != a)
                a = parent[static_cast<std::size_t>(a)] =
                    parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(a)])];
            return a;
        };
        auto unite = [&](int a, int b) {
            a = find(a);
            b = find(b);
            if (a != b) parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
        };
        if (groups) {
            for (std::size_t k = 0; k < np; ++k)
                if (!p.off(k) && p.group[k] >= 0 && !p.off(static_cast<std::size_t>(p.rep[k])))
                    unite(static_cast<int>(k), p.rep[k]);
        }
        RouteMap<int, int> owner;
        auto touch = [&](int node, int elem) {
            auto [it, fresh] = owner.emplace(node, elem);
            if (!fresh) unite(it->second, elem);
        };
        for (std::size_t k = 0; k < np; ++k) {
            if (p.off(k)) continue;
            for (int n : p.terms[k]) touch(n, static_cast<int>(k));
        }
        for (std::size_t i = 0; i < nc; ++i)
            if (!ripped[i])
                for (int n : st.conns[i].nodes) touch(n, static_cast<int>(np + i));
        std::vector<int> pad_cnt(np + nc, 0);
        for (std::size_t k = 0; k < np; ++k)
            if (!p.off(k)) ++pad_cnt[static_cast<std::size_t>(find(static_cast<int>(k)))];
        for (std::size_t i = 0; i < nc; ++i) {
            if (ripped[i]) continue;
            if (pad_cnt[static_cast<std::size_t>(find(static_cast<int>(np + i)))] < 2) {
                ripped[i] = 1;
                pruned = true;
            }
        }
    }

    for (std::size_t i = 0; i < nc; ++i)
        if (!ripped[i]) kept_conns.push_back(st.conns[i]);
}

bool GridRouter::reconnect_multi_tree(Ctx& cx, int net, const std::vector<Conn>& kept_conns,
                                      const std::vector<int>& before_comp, int before_routed, bool connect_open,
                                      long long search_cap, bool allow_sharing, bool exact_hard_mode,
                                      const int* focus_box, int& merges_done) {
    merges_done = 0;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    if (p.fanout || !p.routable) return false;
    NetState& st = states_[static_cast<std::size_t>(net)];
    const std::size_t np = p.terms.size();
    const bool groups = p.group.size() == np;
    auto group_terms = [&](std::size_t k) -> const std::vector<int>& {
        return groups ? p.terms[static_cast<std::size_t>(p.rep[k])] : p.terms[k];
    };

    // Start from the kept outside connections (all non-dangling outside trees).
    st.conns = kept_conns;
    st.junctions.clear();
    for (const auto& c : st.conns) {
        if (!c.nodes.empty()) {
            st.junctions.push_back(c.nodes.front());
            st.junctions.push_back(c.nodes.back());
        }
    }

    clear_flag(cx, cx.marked_targets, kFlagTarget);
    mark_net_terms(cx, net);
    for (const auto& c : st.conns) {
        if (partial_vias_active_) mark_own_partial_vias(cx, net, c.nodes, c.via_padstacks);
        else mark_own_vias(cx, net, c.nodes);
    }

    // Compute current components over pads + kept_conns.
    const std::size_t nc = st.conns.size();
    std::vector<int> parent(np + nc);
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    auto find = [&](int a) {
        while (parent[static_cast<std::size_t>(a)] != a)
            a = parent[static_cast<std::size_t>(a)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(a)])];
        return a;
    };
    auto unite = [&](int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
    };
    if (groups) {
        for (std::size_t k = 0; k < np; ++k)
            if (!p.off(k) && p.group[k] >= 0 && !p.off(static_cast<std::size_t>(p.rep[k])))
                unite(static_cast<int>(k), p.rep[k]);
    }
    RouteMap<int, int> owner;
    auto touch = [&](int node, int elem) {
        auto [it, fresh] = owner.emplace(node, elem);
        if (!fresh) unite(it->second, elem);
    };
    for (std::size_t k = 0; k < np; ++k) {
        if (p.off(k)) continue;
        for (int n : p.terms[k]) touch(n, static_cast<int>(k));
    }
    for (std::size_t i = 0; i < nc; ++i)
        for (int n : st.conns[i].nodes) touch(n, static_cast<int>(np + i));

    struct Comp {
        int root = -1;
        int orig_comp = -1;
        int first_pad = -1;
        int pad_count = 0;
        bool has_reachable_pad = false;
        std::vector<int> nodes;
        int box[4] = {0, 0, -1, -1};
    };
    RouteMap<int, std::size_t> comp_idx;
    std::vector<Comp> comps;
    for (std::size_t k = 0; k < np; ++k) {
        if (p.off(k)) continue;
        const int r = find(static_cast<int>(k));
        auto [it, fresh] = comp_idx.emplace(r, comps.size());
        if (fresh) {
            Comp cp;
            cp.root = r;
            cp.orig_comp = (k < before_comp.size()) ? before_comp[k] : static_cast<int>(k);
            cp.first_pad = static_cast<int>(k);
            empty_box(cp.box);
            comps.push_back(std::move(cp));
        }
        Comp& cp = comps[it->second];
        ++cp.pad_count;
        const auto& gt = group_terms(k);
        if (!gt.empty() && !(k < st.unreachable.size() && st.unreachable[k])) cp.has_reachable_pad = true;
        for (int n : p.terms[k]) cp.nodes.push_back(n);
    }
    for (std::size_t i = 0; i < nc; ++i) {
        const int r = find(static_cast<int>(np + i));
        auto it = comp_idx.find(r);
        if (it == comp_idx.end()) continue;
        Comp& cp = comps[it->second];
        for (int n : st.conns[i].nodes) cp.nodes.push_back(n);
    }
    for (auto& cp : comps) {
        std::sort(cp.nodes.begin(), cp.nodes.end());
        cp.nodes.erase(std::unique(cp.nodes.begin(), cp.nodes.end()), cp.nodes.end());
        for (int n : cp.nodes) {
            const int x = node_x(n), y = node_y(n);
            cp.box[0] = std::min(cp.box[0], x);
            cp.box[1] = std::min(cp.box[1], y);
            cp.box[2] = std::max(cp.box[2], x);
            cp.box[3] = std::max(cp.box[3], y);
        }
    }

    // Group components into merge buckets:
    //   - connect_open == true (target net): merge all reachable components into one tree.
    //   - connect_open == false (blocker net): merge components sharing the same pre-rip orig_comp.
    std::map<int, std::vector<std::size_t>> buckets;
    for (std::size_t ci = 0; ci < comps.size(); ++ci) {
        if (comps[ci].nodes.empty()) continue;
        if (connect_open && !comps[ci].has_reachable_pad && comps[ci].pad_count == 1) continue;
        const int key = connect_open ? 0 : comps[ci].orig_comp;
        buckets[key].push_back(ci);
    }

    const double min_w = effective_min_width(net);
    const bool neck_allowed = p.has_neck && !policy_.is_neckdown_forbidden(net) && (w_def_ + 1e-6 >= min_w);
    const long long exp0 = total_expansions();

    // Always keep st.routed synchronized with st.conns on every return path.
    struct RoutedSync {
        const GridRouter* self;
        int net;
        NetState& st;
        ~RoutedSync() { st.routed = self->routed_count_from_state(net, st); }
    } sync_routed{this, net, st};

    SearchModeGuard guard(hard_, exact_hard_, pres_, penalised_, want_clean_, cx.forbid_on, cx.exp_limit, cx.no_heur,
                          cx.search_weight, via_cost_, cx.clipped, cx.clip_failed);
    if (allow_sharing) {
        hard_ = false;
        exact_hard_ = false;
        penalised_ = false;
        want_clean_ = false;
        cx.search_weight = 1.35;
    } else {
        hard_ = true;
        exact_hard_ = exact_hard_mode;
        pres_ = 0.0f;
        penalised_ = false;
        want_clean_ = false;
        cx.search_weight = 1.25;
    }
    cx.no_heur = true;
    cx.clipped = false;
    cx.clip_failed = false;

    for (auto& [bkey, indices] : buckets) {
        (void)bkey;
        if (indices.size() < 2) continue;
        // Pick the largest component (tie-break lowest first_pad) as the base tree.
        std::size_t base_pos = 0;
        for (std::size_t i = 1; i < indices.size(); ++i) {
            const Comp& a = comps[indices[i]];
            const Comp& b = comps[indices[base_pos]];
            if (a.pad_count > b.pad_count || (a.pad_count == b.pad_count && a.first_pad < b.first_pad)) base_pos = i;
        }
        std::vector<uint8_t> merged(indices.size(), 0);
        merged[base_pos] = 1;
        int mbox[4];
        std::copy_n(comps[indices[base_pos]].box, 4, mbox);

        clear_flag(cx, cx.marked_targets, kFlagTarget);
        std::vector<int> tree_nodes;
        auto add_target = [&](int n) {
            NodeRec& nr = cx.nodes.mut_idx(static_cast<std::size_t>(n));
            if (nr.flags & kFlagTarget) return;
            nr.flags |= kFlagTarget;
            cx.marked_targets.push_back(n);
            tree_nodes.push_back(n);
            cx.hcache_valid = false;
        };
        for (int n : comps[indices[base_pos]].nodes) add_target(n);

        std::size_t left = indices.size() - 1;
        while (left > 0) {
            std::size_t best_pos = indices.size();
            double best_d = 1e300;
            for (std::size_t i = 0; i < indices.size(); ++i) {
                if (merged[i]) continue;
                const Comp& cp = comps[indices[i]];
                const double d = box_dist(cp.box, mbox);
                if (best_pos == indices.size() || d < best_d - 1e-9 ||
                    (std::abs(d - best_d) <= 1e-9 && cp.first_pad < comps[indices[best_pos]].first_pad)) {
                    best_d = d;
                    best_pos = i;
                }
            }
            if (best_pos == indices.size()) break;
            merged[best_pos] = 1;
            --left;

            const Comp& cp = comps[indices[best_pos]];
            // Already touching the growing tree on a shared node?
            bool touching = false;
            for (int n : cp.nodes) {
                if (cx.nodes.get_idx(static_cast<std::size_t>(n)).flags & kFlagTarget) {
                    touching = true;
                    break;
                }
            }
            if (touching) {
                for (int n : cp.nodes) add_target(n);
                mbox[0] = std::min(mbox[0], cp.box[0]);
                mbox[1] = std::min(mbox[1], cp.box[1]);
                mbox[2] = std::max(mbox[2], cp.box[2]);
                mbox[3] = std::max(mbox[3], cp.box[3]);
                continue;
            }

            if (out_of_time()) return false;
            const long long spent = total_expansions() - exp0;
            if (search_cap > 0 && spent >= search_cap) {
                if (!connect_open) return false;
                continue;
            }
            const long long rem = search_cap > 0 ? std::max(1LL, search_cap - spent) : 0LL;

            std::vector<int> path;
            bool ok = false;
            // For large outside trees, try anchoring near the local rip box first to keep the
            // A* window compact before falling back to the full component node set.
            if (focus_box && cp.nodes.size() > 16) {
                const int fb[4] = {std::max(0, focus_box[0] - 24), std::max(0, focus_box[1] - 24),
                                   std::min(nx_ - 1, focus_box[2] + 24), std::min(ny_ - 1, focus_box[3] + 24)};
                std::vector<int> local_src;
                for (int n : cp.nodes)
                    if (node_in_box(node_x(n), node_y(n), fb)) local_src.push_back(n);
                if (!local_src.empty() && local_src.size() < cp.nodes.size()) {
                    cx.exp_limit = rem > 0 ? std::max(1LL, rem / 5) : 0LL;
                    cx.note_attempt(net, cp.first_pad);
                    ok = route_connection(cx, net, local_src, tree_nodes, path);
                }
            }
            if (!ok) {
                const long long spent2 = total_expansions() - exp0;
                if (search_cap > 0 && spent2 >= search_cap) {
                    if (!connect_open) return false;
                    continue;
                }
                cx.exp_limit = search_cap > 0 ? std::max(1LL, (search_cap - spent2) / 3) : 0LL;
                cx.note_attempt(net, cp.first_pad);
                ok = route_connection(cx, net, cp.nodes, tree_nodes, path);
            }
            if (!ok) {
                if (!connect_open && !allow_sharing) return false;
                continue;
            }
            if (!path.empty()) {
                std::vector<uint8_t> narrow(path.size(), 0);
                if (neck_allowed)
                    for (std::size_t k = 0; k < path.size(); ++k) narrow[k] = in_neck(cx, path[k]) ? 1 : 0;
                Conn nc_item{std::move(path), std::move(narrow), {}};
                if (partial_vias_active_ && cx.last_path_vias.size() == nc_item.nodes.size())
                    nc_item.via_padstacks = cx.last_path_vias;
                if (!conn_width_floor_ok(net, nc_item)) {
                    ++witnessed_stats_.width_floor_rejects;
                    return false;
                }
                if (partial_vias_active_) mark_own_partial_vias(cx, net, nc_item.nodes, nc_item.via_padstacks);
                else mark_own_vias(cx, net, nc_item.nodes);
                st.junctions.push_back(nc_item.nodes.front());
                st.junctions.push_back(nc_item.nodes.back());
                for (int n : nc_item.nodes) {
                    add_target(n);
                    const int x = node_x(n), y = node_y(n);
                    mbox[0] = std::min(mbox[0], x);
                    mbox[1] = std::min(mbox[1], y);
                    mbox[2] = std::max(mbox[2], x);
                    mbox[3] = std::max(mbox[3], y);
                }
                st.conns.push_back(std::move(nc_item));
                ++merges_done;
            }
            for (int n : cp.nodes) add_target(n);
            mbox[0] = std::min(mbox[0], cp.box[0]);
            mbox[1] = std::min(mbox[1], cp.box[1]);
            mbox[2] = std::max(mbox[2], cp.box[2]);
            mbox[3] = std::max(mbox[3], cp.box[3]);
        }
    }

    st.routed = routed_count_from_state(net, st);
    if (!state_width_floor_ok(net, st)) {
        ++witnessed_stats_.width_floor_rejects;
        return false;
    }
    if (st.routed < before_routed) return false;
    if (!preserves_joined_components(net, before_comp, pad_components(net, st))) return false;
    return true;
}

void GridRouter::collect_path_blockers(int net, const std::vector<int>& path, const std::vector<uint8_t>& narrow,
                                       std::vector<int>& blockers_out, int cbox[4]) const {
    blockers_out.clear();
    empty_box(cbox);
    if (path.empty()) return;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    std::vector<std::size_t> bad;
    for (std::size_t k = 0; k < path.size(); ++k) {
        const int n = path[k];
        int l, x, y;
        decode(n, l, x, y);
        const bool is_via = (k + 1 < path.size() && node_l(path[k + 1]) != l);
        const bool nar = (k < narrow.size() && narrow[k] != 0);
        bool hit = track_occupancy(net, l, x, y, nar, /*exact_only=*/true) > 0;
        if (!hit && is_via) hit = via_exact_occ(net, x, y) > 0;
        if (!hit && k > 0) {
            const int a = path[k - 1];
            int al, ax, ay;
            decode(a, al, ax, ay);
            const bool seg_nar = nar || (k - 1 < narrow.size() && narrow[k - 1] != 0);
            if (al == l && ax != x && ay != y &&
                segment_exact_conflict(net, l, ax, ay, x, y, (p.has_neck && seg_nar) ? w_def_ : p.w))
                hit = true;
        }
        if (hit) {
            bad.push_back(k);
            cbox[0] = std::min(cbox[0], x);
            cbox[1] = std::min(cbox[1], y);
            cbox[2] = std::max(cbox[2], x);
            cbox[3] = std::max(cbox[3], y);
        }
    }
    if (bad.empty()) return;
    const int qbx[4] = {std::max(0, cbox[0] - exact_reach_cells_ - kExplainReach),
                        std::max(0, cbox[1] - exact_reach_cells_ - kExplainReach),
                        std::min(nx_ - 1, cbox[2] + exact_reach_cells_ + kExplainReach),
                        std::min(ny_ - 1, cbox[3] + exact_reach_cells_ + kExplainReach)};
    std::vector<std::pair<int, int>> hits;  // (count, net)
    for (std::size_t other = 0; other < plans_.size(); ++other) {
        if (static_cast<int>(other) == net || !net_stamped_[other] || !net_has_exact_items(other)) continue;
        if (!boxes_overlap(net_box_[other].data(), qbx)) continue;
        int covered = 0;
        for (std::size_t ks : bad) {
            const int n = path[ks];
            int l, x, y;
            decode(n, l, x, y);
            const bool is_via = (ks + 1 < path.size() && node_l(path[ks + 1]) != l);
            const bool nar = (ks < narrow.size() && narrow[ks] != 0);
            const double w = (p.has_neck && nar) ? w_def_ : p.w;
            bool hit = net_exact_conflict(net, l, x, y, w, is_via, /*check_track=*/true, 0.0, static_cast<int>(other));
            if (!hit && ks > 0) {
                const int a = path[ks - 1];
                int al, ax, ay;
                decode(a, al, ax, ay);
                const bool seg_nar = nar || (ks - 1 < narrow.size() && narrow[ks - 1] != 0);
                if (al == l && ax != x && ay != y)
                    hit = segment_exact_conflict_with(net, l, ax, ay, x, y, (p.has_neck && seg_nar) ? w_def_ : p.w,
                                                      static_cast<int>(other));
            }
            if (hit) ++covered;
        }
        if (covered > 0) hits.emplace_back(covered, static_cast<int>(other));
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second < b.second;
    });
    for (const auto& [cnt, o] : hits) {
        (void)cnt;
        blockers_out.push_back(o);
    }
}

void GridRouter::enumerate_legal_approaches(Ctx& cx, int net, std::size_t pad_k, std::vector<WitnessApproach>& out) {
    out.clear();
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const bool groups = p.group.size() == p.terms.size();
    const std::vector<int>& raw_terms = groups ? p.terms[static_cast<std::size_t>(p.rep[pad_k])] : p.terms[pad_k];
    if (raw_terms.empty()) return;

    const double min_w = effective_min_width(net);
    const bool neck_allowed = p.has_neck && !policy_.is_neckdown_forbidden(net) && (w_def_ + 1e-6 >= min_w);
    if (p.w + 1e-6 < min_w) {
        ++witnessed_stats_.width_floor_rejects;
        return;
    }

    // Canonical deterministic ordering of pad terminals: (layer, y, x).
    std::vector<int> terms = raw_terms;
    std::sort(terms.begin(), terms.end(), [&](int a, int b) {
        int la, xa, ya, lb, xb, yb;
        decode(a, la, xa, ya);
        decode(b, lb, xb, yb);
        return std::tie(la, ya, xa) < std::tie(lb, yb, xb);
    });
    terms.erase(std::unique(terms.begin(), terms.end()), terms.end());

    std::vector<int> seeds;
    if (static_cast<int>(terms.size()) <= kWitnessMaxSeedTerms) {
        seeds = terms;
    } else {
        for (int i = 0; i < kWitnessMaxSeedTerms; ++i) {
            const std::size_t pos = static_cast<std::size_t>(i) * (terms.size() - 1) / (kWitnessMaxSeedTerms - 1);
            seeds.push_back(terms[pos]);
        }
    }

    // Orthogonal directions first, then 45-degree diagonals.
    static constexpr int kDirOrder[8] = {0, 2, 4, 6, 1, 3, 5, 7};
    static constexpr int kOrthoDirs[4] = {0, 2, 4, 6};

    std::vector<WitnessApproach> raw;
    auto push_candidate = [&](std::vector<int> nodes, std::vector<uint8_t> narrow, int vias) {
        if (nodes.size() < 2) return;
        Conn chk{nodes, narrow};
        if (!conn_width_floor_ok(net, chk)) {
            ++witnessed_stats_.width_floor_rejects;
            return;
        }
        std::vector<int> blks;
        int cbox[4];
        collect_path_blockers(net, nodes, narrow, blks, cbox);
        for (int b : blks) {
            if (!plans_[static_cast<std::size_t>(b)].routable || plans_[static_cast<std::size_t>(b)].fanout ||
                plans_[static_cast<std::size_t>(b)].not_selected) {
                ++witnessed_stats_.locked_or_static_rejects;
                return;
            }
        }
        if (static_cast<int>(blks.size()) > kWitnessMaxBlockers) return;
        WitnessApproach wa;
        wa.pad = static_cast<int>(pad_k);
        wa.nodes = std::move(nodes);
        wa.narrow = std::move(narrow);
        wa.blockers = std::move(blks);
        wa.vias = vias;
        raw.push_back(std::move(wa));
    };

    auto step_static_ok = [&](int l, int x0, int y0, int x1, int y1, uint8_t n0, uint8_t n1) -> bool {
        if (x1 < 0 || x1 >= nx_ || y1 < 0 || y1 >= ny_) return false;
        const double w = (neck_allowed && (n0 || n1)) ? w_def_ : p.w;
        if (w + 1e-6 < min_w) {
            ++witnessed_stats_.width_floor_rejects;
            return false;
        }
        const std::size_t ni = idx(l, x1, y1);
        const bool dst_term = is_term(cx, static_cast<int>(ni));
        if (!dst_term && !cell_track_ok(static_cell_[ni], static_cast<uint32_t>(net))) return false;
        return exact_ok(cx, net, l, center(x0, y0), center(x1, y1), w);
    };

    for (int seed : seeds) {
        int sl, sx, sy;
        decode(seed, sl, sx, sy);
        const uint8_t sn = (neck_allowed && in_neck(cx, seed)) ? 1 : 0;

        // 1. Same-layer orthogonal & 45-degree escape stubs.
        for (int d : kDirOrder) {
            std::vector<int> path{seed};
            std::vector<uint8_t> nar{sn};
            int cx_i = sx, cy_i = sy;
            for (int step = 1; step <= kWitnessMaxStubSteps; ++step) {
                const int nx_i = cx_i + kDx[d], ny_i = cy_i + kDy[d];
                if (nx_i < 0 || nx_i >= nx_ || ny_i < 0 || ny_i >= ny_) {
                    if (step == 1) ++witnessed_stats_.locked_or_static_rejects;
                    break;
                }
                const int nxt = static_cast<int>(idx(sl, nx_i, ny_i));
                const uint8_t nn = (neck_allowed && in_neck(cx, nxt)) ? 1 : 0;
                if (!step_static_ok(sl, cx_i, cy_i, nx_i, ny_i, nar.back(), nn)) {
                    if (step == 1) ++witnessed_stats_.locked_or_static_rejects;
                    break;
                }
                path.push_back(nxt);
                nar.push_back(nn);
                cx_i = nx_i;
                cy_i = ny_i;
                // Record step 2 and max step (or step 1 if blocked on next) to keep set compact.
                if (step == 2 || step == kWitnessMaxStubSteps) push_candidate(path, nar, 0);
            }
            if (path.size() == 2) push_candidate(path, nar, 0);
        }

        // 2. Via-adjacent escape stubs (0..3 orthogonal steps -> legal via -> 1..2 step exit).
        if (!partial_vias_active_ && p.via >= 0 && nl_ >= 2) {
            auto try_via_at = [&](const std::vector<int>& prefix, const std::vector<uint8_t>& pnar, int vx, int vy) {
                if (!via_static_ok(net, vx, vy)) return;
                if (cx.sites.get(vx, vy).own) return;
                for (int l2 = 0; l2 < nl_; ++l2) {
                    if (l2 == sl) continue;
                    if (policy_.net_layers_active && !policy_.is_layer_allowed(net, l2)) continue;
                    if ((policy_.dru_active || policy_.keep_away_hard_active) &&
                        !via_policy_static_ok(cx.qs, net, center(vx, vy), b_.vias[static_cast<std::size_t>(p.via)].diameter,
                                              b_.vias[static_cast<std::size_t>(p.via)].drill, sl, l2, ViaKind::Through))
                        continue;
                    const int vdst = static_cast<int>(idx(l2, vx, vy));
                    const uint8_t vn2 = (neck_allowed && in_neck(cx, vdst)) ? 1 : 0;
                    if (!is_term(cx, vdst) && !cell_track_ok(static_cell_[static_cast<std::size_t>(vdst)],
                                                             static_cast<uint32_t>(net)))
                        continue;
                    std::vector<int> vpath = prefix;
                    std::vector<uint8_t> vnar = pnar;
                    vpath.push_back(vdst);
                    vnar.push_back(vn2);
                    push_candidate(vpath, vnar, 1);
                    for (int d2 : kOrthoDirs) {
                        const int ex = vx + kDx[d2], ey = vy + kDy[d2];
                        if (ex < 0 || ex >= nx_ || ey < 0 || ey >= ny_) continue;
                        const int enode = static_cast<int>(idx(l2, ex, ey));
                        const uint8_t en = (neck_allowed && in_neck(cx, enode)) ? 1 : 0;
                        if (!step_static_ok(l2, vx, vy, ex, ey, vn2, en)) continue;
                        std::vector<int> epath = vpath;
                        std::vector<uint8_t> enar = vnar;
                        epath.push_back(enode);
                        enar.push_back(en);
                        push_candidate(std::move(epath), std::move(enar), 1);
                    }
                }
            };
            try_via_at({seed}, {sn}, sx, sy);
            for (int d : kOrthoDirs) {
                std::vector<int> pref{seed};
                std::vector<uint8_t> pnar{sn};
                int cx_i = sx, cy_i = sy;
                for (int step = 1; step <= 3; ++step) {
                    const int nx_i = cx_i + kDx[d], ny_i = cy_i + kDy[d];
                    if (nx_i < 0 || nx_i >= nx_ || ny_i < 0 || ny_i >= ny_) break;
                    const int nxt = static_cast<int>(idx(sl, nx_i, ny_i));
                    const uint8_t nn = (neck_allowed && in_neck(cx, nxt)) ? 1 : 0;
                    if (!step_static_ok(sl, cx_i, cy_i, nx_i, ny_i, pnar.back(), nn)) break;
                    pref.push_back(nxt);
                    pnar.push_back(nn);
                    cx_i = nx_i;
                    cy_i = ny_i;
                    try_via_at(pref, pnar, cx_i, cy_i);
                }
            }
        }
    }

    // Canonical deterministic ranking: fewest blockers, fewest vias, shortest stub, canonical nodes.
    std::stable_sort(raw.begin(), raw.end(), [](const WitnessApproach& a, const WitnessApproach& b) {
        if (a.blockers.size() != b.blockers.size()) return a.blockers.size() < b.blockers.size();
        if (a.vias != b.vias) return a.vias < b.vias;
        if (a.nodes.size() != b.nodes.size()) return a.nodes.size() < b.nodes.size();
        return a.nodes < b.nodes;
    });

    for (auto& cand : raw) {
        bool dup = false;
        const int dx = node_x(cand.nodes.back()) - node_x(cand.nodes.front());
        const int dy = node_y(cand.nodes.back()) - node_y(cand.nodes.front());
        const int qx = (dx > 0) - (dx < 0), qy = (dy > 0) - (dy < 0);
        for (const auto& kept : out) {
            const int kdx = node_x(kept.nodes.back()) - node_x(kept.nodes.front());
            const int kdy = node_y(kept.nodes.back()) - node_y(kept.nodes.front());
            const int kqx = (kdx > 0) - (kdx < 0), kqy = (kdy > 0) - (kdy < 0);
            if (kept.vias == cand.vias && kqx == qx && kqy == qy && kept.blockers == cand.blockers) {
                dup = true;
                break;
            }
        }
        if (dup) continue;
        out.push_back(std::move(cand));
        if (static_cast<int>(out.size()) >= kWitnessMaxApproaches) break;
    }
    witnessed_stats_.approaches_generated += static_cast<long long>(out.size());
}

bool GridRouter::try_witnessed_approach_repair(Ctx& cx, int target, const std::vector<int>& target_before_comp,
                                               int target_before_routed, const std::vector<std::size_t>& open_pads,
                                               const std::vector<int>& witness_blockers, const int wbox[4],
                                               long long budget_end) {
    const NetPlan& tp = plans_[static_cast<std::size_t>(target)];
    const double min_w = effective_min_width(target);
    const bool neck_allowed = tp.has_neck && !policy_.is_neckdown_forbidden(target) && (w_def_ + 1e-6 >= min_w);

    // Collect target's current main tree nodes (largest component).
    RouteMap<int, int> comp_sz;
    int main_root = -1;
    for (std::size_t k = 0; k < target_before_comp.size(); ++k) {
        if (target_before_comp[k] < 0) continue;
        const int sz = ++comp_sz[target_before_comp[k]];
        if (main_root < 0 || sz > comp_sz[main_root] ||
            (sz == comp_sz[main_root] && target_before_comp[k] < main_root))
            main_root = target_before_comp[k];
    }
    if (main_root < 0) return false;

    std::vector<int> main_tree_nodes;
    for (std::size_t k = 0; k < tp.terms.size(); ++k)
        if (target_before_comp[k] == main_root)
            for (int n : tp.terms[k]) main_tree_nodes.push_back(n);
    for (const auto& c : states_[static_cast<std::size_t>(target)].conns)
        for (int n : c.nodes) main_tree_nodes.push_back(n);
    std::sort(main_tree_nodes.begin(), main_tree_nodes.end());
    main_tree_nodes.erase(std::unique(main_tree_nodes.begin(), main_tree_nodes.end()), main_tree_nodes.end());
    if (main_tree_nodes.empty()) return false;

    // Mark target terms & own vias once for approach enumeration.
    clear_flag(cx, cx.marked_targets, kFlagTarget);
    mark_net_terms(cx, target);
    for (const auto& c : states_[static_cast<std::size_t>(target)].conns) {
        if (partial_vias_active_) mark_own_partial_vias(cx, target, c.nodes, c.via_padstacks);
        else mark_own_vias(cx, target, c.nodes);
    }

    std::vector<WitnessApproach> approaches;
    for (std::size_t pk : open_pads) {
        std::vector<WitnessApproach> pad_apps;
        enumerate_legal_approaches(cx, target, pk, pad_apps);
        for (auto& a : pad_apps) approaches.push_back(std::move(a));
        if (static_cast<int>(approaches.size()) >= kWitnessMaxApproaches) break;
    }
    if (approaches.empty()) return false;

    for (const WitnessApproach& app : approaches) {
        if (out_of_time() || !extra_left() || total_expansions() >= budget_end) break;
        ++witnessed_stats_.candidates_tried;

        // Combine approach blockers with witness blockers (capped at kWitnessMaxBlockers).
        std::vector<int> blockers = app.blockers;
        for (int wb : witness_blockers) {
            if (wb == target || std::find(blockers.begin(), blockers.end(), wb) != blockers.end()) continue;
            if (!plans_[static_cast<std::size_t>(wb)].routable || plans_[static_cast<std::size_t>(wb)].fanout ||
                plans_[static_cast<std::size_t>(wb)].not_selected)
                continue;
            blockers.push_back(wb);
            if (static_cast<int>(blockers.size()) >= kWitnessMaxBlockers) break;
        }
        if (blockers.empty()) continue;

        int lbox[4] = {wbox[0], wbox[1], wbox[2], wbox[3]};
        for (int n : app.nodes) {
            const int x = node_x(n), y = node_y(n);
            lbox[0] = std::min(lbox[0], x);
            lbox[1] = std::min(lbox[1], y);
            lbox[2] = std::max(lbox[2], x);
            lbox[3] = std::max(lbox[3], y);
        }
        widen_box(lbox);
        lbox[0] = std::max(0, lbox[0] - 4);
        lbox[1] = std::max(0, lbox[1] - 4);
        lbox[2] = std::min(nx_ - 1, lbox[2] + 4);
        lbox[3] = std::min(ny_ - 1, lbox[3] + 4);

        const std::size_t mark = undo_.size();
        const long long base = total_routed();

        struct RipInfo {
            int net = -1;
            int before_routed = 0;
            std::vector<int> before_comp;
            std::vector<Conn> kept_conns;
        };
        std::vector<RipInfo> ripped;
        ripped.reserve(blockers.size());
        for (int b : blockers) {
            RipInfo ri;
            ri.net = b;
            ri.before_routed = states_[static_cast<std::size_t>(b)].routed;
            ri.before_comp = pad_components(b, states_[static_cast<std::size_t>(b)]);
            local_rip_conns(b, states_[static_cast<std::size_t>(b)], lbox, ri.kept_conns);
            change_begin(cx, b);
            NetState& bst = states_[static_cast<std::size_t>(b)];
            bst.conns = ri.kept_conns;
            bst.junctions.clear();
            for (const auto& c : bst.conns)
                if (!c.nodes.empty()) {
                    bst.junctions.push_back(c.nodes.front());
                    bst.junctions.push_back(c.nodes.back());
                }
            bst.routed = routed_count_from_state(b, bst);
            stamp_net(b, +1);
            ripped.push_back(std::move(ri));
        }

        // Route target's open pad through the candidate approach stub into target's main tree.
        change_begin(cx, target);
        bool target_ok = false;
        {
            SearchModeGuard guard(hard_, exact_hard_, pres_, penalised_, want_clean_, cx.forbid_on, cx.exp_limit,
                                  cx.no_heur, cx.search_weight, via_cost_, cx.clipped, cx.clip_failed);
            cx.no_heur = true;
            cx.search_weight = 1.25;
            cx.clipped = false;
            cx.clip_failed = false;
            clear_flag(cx, cx.marked_targets, kFlagTarget);
            mark_net_terms(cx, target);
            for (const auto& c : states_[static_cast<std::size_t>(target)].conns) {
                if (partial_vias_active_) mark_own_partial_vias(cx, target, c.nodes, c.via_padstacks);
                else mark_own_vias(cx, target, c.nodes);
            }
            if (!partial_vias_active_) mark_own_vias(cx, target, app.nodes);

            for (int n : main_tree_nodes) set_flag(cx, cx.marked_targets, n, kFlagTarget);
            const std::vector<int> tip_src{app.nodes.back()};
            for (int pass = 0; pass < 2 && !target_ok; ++pass) {
                if (out_of_time() || total_expansions() >= budget_end) break;
                hard_ = true;
                exact_hard_ = (pass == 1);
                pres_ = 0.0f;
                penalised_ = false;
                want_clean_ = false;
                cx.exp_limit = std::max(1LL, (budget_end - total_expansions()) / 6);
                std::vector<int> tail;
                cx.note_attempt(target, app.pad);
                if (!route_connection(cx, target, tip_src, main_tree_nodes, tail)) continue;
                // Assemble full connection: app.nodes + tail (deduplicating the shared tip node).
                Conn full;
                full.nodes = app.nodes;
                full.narrow = app.narrow;
                const bool keep_pv = partial_vias_active_ && cx.last_path_vias.size() == tail.size();
                if (keep_pv) full.via_padstacks.assign(app.nodes.size(), -1);
                if (!tail.empty()) {
                    bool reversed = false;
                    if (tail.front() != app.nodes.back() && tail.back() == app.nodes.back()) {
                        std::reverse(tail.begin(), tail.end());
                        reversed = true;
                    }
                    const std::size_t start_k = (!tail.empty() && tail.front() == full.nodes.back()) ? 1 : 0;
                    if (keep_pv && start_k == 1 && !full.via_padstacks.empty()) {
                        full.via_padstacks.back() =
                            reversed ? (tail.size() >= 2 ? cx.last_path_vias[tail.size() - 2] : -1)
                                     : cx.last_path_vias[0];
                    }
                    for (std::size_t k = start_k; k < tail.size(); ++k) {
                        full.nodes.push_back(tail[k]);
                        full.narrow.push_back((neck_allowed && in_neck(cx, tail[k])) ? 1 : 0);
                        if (keep_pv) {
                            const int pv = reversed
                                               ? (k + 1 < tail.size() ? cx.last_path_vias[tail.size() - 2 - k] : -1)
                                               : cx.last_path_vias[k];
                            full.via_padstacks.push_back(pv);
                        }
                    }
                }
                if (!partial_vias_active_ && bad_via_in_path(target, full.nodes) >= 0) continue;
                if (!conn_width_floor_ok(target, full)) {
                    ++witnessed_stats_.width_floor_rejects;
                    continue;
                }
                NetState& tst = states_[static_cast<std::size_t>(target)];
                tst.conns.push_back(std::move(full));
                tst.junctions.push_back(tst.conns.back().nodes.front());
                tst.junctions.push_back(tst.conns.back().nodes.back());
                tst.routed = routed_count_from_state(target, tst);
                if (tst.routed > target_before_routed &&
                    preserves_joined_components(target, target_before_comp, pad_components(target, tst))) {
                    target_ok = true;
                } else {
                    tst.conns.pop_back();
                    if (tst.junctions.size() >= 2) {
                        tst.junctions.pop_back();
                        tst.junctions.pop_back();
                    } else {
                        tst.junctions.clear();
                    }
                    tst.routed = target_before_routed;
                }
            }
        }
        stamp_net(target, +1);

        if (!target_ok || !clean_since(cx, mark)) {
            if (!target_ok) ++witnessed_stats_.no_gain_rejects;
            else ++witnessed_stats_.conflict_rejects;
            undo_to(cx, mark);
            ++witnessed_stats_.rollbacks;
            continue;
        }

        // Try connecting any additional open pads of target while blockers are locally open.
        if (states_[static_cast<std::size_t>(target)].routed < states_[static_cast<std::size_t>(target)].connections &&
            !out_of_time() && total_expansions() < budget_end) {
            const std::size_t mk_extra = undo_.size();
            const NetState cur_t = states_[static_cast<std::size_t>(target)];
            const std::vector<int> cur_comp = pad_components(target, cur_t);
            change_begin(cx, target);
            int extra_merges = 0;
            const long long cap = std::max(1LL, (budget_end - total_expansions()) / 4);
            const bool more_ok = reconnect_multi_tree(cx, target, cur_t.conns, cur_comp, cur_t.routed,
                                                      /*connect_open=*/true, cap, /*allow_sharing=*/false,
                                                      /*exact_hard_mode=*/true, lbox, extra_merges);
            stamp_net(target, +1);
            if (!more_ok || states_[static_cast<std::size_t>(target)].routed <= cur_t.routed ||
                !clean_since(cx, mk_extra)) {
                undo_to(cx, mk_extra);
            }
        }

        // Reconnect every locally ripped blocking net back to its outside trees (try forward
        // order, and reversed order if >= 2 blockers failed in forward order).
        bool reconnected_all = false;
        int total_mt_merges = 0;
        const int order_tries = ripped.size() >= 2 ? 2 : 1;
        for (int ord = 0; ord < order_tries && !reconnected_all; ++ord) {
            if (out_of_time() || total_expansions() >= budget_end) break;
            const std::size_t mk_rec = undo_.size();
            bool ok_ord = true;
            int merges_ord = 0;
            for (std::size_t idx_r = 0; idx_r < ripped.size() && ok_ord; ++idx_r) {
                const RipInfo& ri = ripped[ord == 0 ? idx_r : (ripped.size() - 1 - idx_r)];
                const long long rem = budget_end - total_expansions();
                if (rem <= 0 || out_of_time()) {
                    ok_ord = false;
                    break;
                }
                const long long per_cap = std::max(1LL, rem / static_cast<long long>(ripped.size() - idx_r));
                bool b_ok = false;
                for (int exact_mode = 0; exact_mode < 2 && !b_ok; ++exact_mode) {
                    const std::size_t mk_b = undo_.size();
                    change_begin(cx, ri.net);
                    int m_done = 0;
                    const bool rec = reconnect_multi_tree(cx, ri.net, ri.kept_conns, ri.before_comp, ri.before_routed,
                                                          /*connect_open=*/false, per_cap, /*allow_sharing=*/false,
                                                          /*exact_hard_mode=*/exact_mode == 1, lbox, m_done);
                    stamp_net(ri.net, +1);
                    if (rec && clean_since(cx, mark)) {
                        b_ok = true;
                        merges_ord += m_done;
                    } else {
                        undo_to(cx, mk_b);
                    }
                }
                if (!b_ok) ok_ord = false;
            }
            if (ok_ord && total_routed() > base && clean_since(cx, mark)) {
                reconnected_all = true;
                total_mt_merges = merges_ord;
            } else {
                undo_to(cx, mk_rec);
            }
        }

        if (reconnected_all) {
            RepairBox rb;
            change_box(cx, mark, rb.box);
            undo_.resize(mark);
            repair_wins_.push_back(rb);
            ++witnessed_stats_.recoveries;
            witnessed_stats_.connections_gained += total_routed() - base;
            if (total_mt_merges > 0) witnessed_stats_.multi_tree_reconnections += total_mt_merges;
            witnessed_stats_.walled_in_pins += count_walled_in_pins(cx, rb.box, target);
            return true;
        }
        ++witnessed_stats_.reconnect_failures;
        undo_to(cx, mark);
        ++witnessed_stats_.rollbacks;
    }
    return false;
}

bool GridRouter::try_regional_multitree_repair(Ctx& cx, int target, const std::vector<int>& witness_blockers,
                                               const int conflict_box[4], const int path_box[4], long long budget_end) {
    if (witness_blockers.empty() || conflict_box[2] < 0) return false;

    std::vector<int> base_blockers;
    for (int b : witness_blockers) {
        if (b == target) continue;
        if (!plans_[static_cast<std::size_t>(b)].routable || plans_[static_cast<std::size_t>(b)].fanout ||
            plans_[static_cast<std::size_t>(b)].not_selected)
            continue;
        base_blockers.push_back(b);
        if (static_cast<int>(base_blockers.size()) >= kWitnessMaxBlockers) break;
    }
    if (base_blockers.empty()) return false;

    // Build two deterministic region boxes: compact witness box and widened witness box.
    auto make_rbox = [&](const int src[4], int pad, int out[4]) -> bool {
        if (src[2] < 0) return false;
        out[0] = std::max(0, src[0] - reach_cells_ - pad);
        out[1] = std::max(0, src[1] - reach_cells_ - pad);
        out[2] = std::min(nx_ - 1, src[2] + reach_cells_ + pad);
        out[3] = std::min(ny_ - 1, src[3] + reach_cells_ + pad);
        const long long lcells =
            static_cast<long long>(out[2] - out[0] + 1) * static_cast<long long>(out[3] - out[1] + 1) * nl_;
        return lcells > 0 && lcells <= kRegionMaxLayerCells;
    };

    struct TrialCfg {
        int rbox[4];
        std::vector<int> members;
    };
    std::vector<TrialCfg> trials;
    int small_box[4], wide_box[4];
    const bool has_small = make_rbox(conflict_box, 14, small_box);
    const bool has_wide = make_rbox(path_box[2] >= 0 ? path_box : conflict_box, 24, wide_box);

    // Keep the trial schedule compact (2-3 high-value trials) so each trial gets enough
    // expansion budget for multi-pass negotiation and clean multi-tree reconnection.
    if (has_small) {
        // Trial 0: blockers first, then target (lets a blocker claim a via/escape while target wraps).
        TrialCfg t0;
        std::copy_n(small_box, 4, t0.rbox);
        t0.members = base_blockers;
        t0.members.push_back(target);
        trials.push_back(std::move(t0));

        // Trial 1: target first, then blockers (lets target claim its lane while blockers detour/flip).
        TrialCfg t1;
        std::copy_n(small_box, 4, t1.rbox);
        t1.members.push_back(target);
        t1.members.insert(t1.members.end(), base_blockers.begin(), base_blockers.end());
        trials.push_back(std::move(t1));
    }
    if (has_wide && (!has_small || std::memcmp(small_box, wide_box, sizeof(small_box)) != 0)) {
        // Trial 2: widened region box with reversed blocker order for multi-blocker symmetry breaking.
        TrialCfg t2;
        std::copy_n(wide_box, 4, t2.rbox);
        if (base_blockers.size() >= 2)
            t2.members.assign(base_blockers.rbegin(), base_blockers.rend());
        else
            t2.members = base_blockers;
        t2.members.push_back(target);
        trials.push_back(std::move(t2));
    }
    if (trials.empty()) return false;

    for (std::size_t ti = 0; ti < trials.size(); ++ti) {
        if (out_of_time() || !extra_left() || total_expansions() >= budget_end) break;
        const long long rem_total = budget_end - total_expansions();
        const long long trial_budget = std::max(1LL, rem_total / static_cast<long long>(trials.size() - ti));
        const long long trial_end = total_expansions() + trial_budget;
        const TrialCfg& tc = trials[ti];
        ++witnessed_stats_.candidates_tried;

        const std::size_t mark = undo_.size();
        const long long base = total_routed();

        struct MemberSeed {
            int net = -1;
            int before_routed = 0;
            std::vector<int> before_comp;
            std::vector<Conn> kept_conns;
        };
        std::vector<MemberSeed> seeds;
        seeds.reserve(tc.members.size());
        for (int m : tc.members) {
            MemberSeed ms;
            ms.net = m;
            ms.before_routed = states_[static_cast<std::size_t>(m)].routed;
            ms.before_comp = pad_components(m, states_[static_cast<std::size_t>(m)]);
            local_rip_conns(m, states_[static_cast<std::size_t>(m)], tc.rbox, ms.kept_conns);
            change_begin(cx, m);
            NetState& mst = states_[static_cast<std::size_t>(m)];
            mst.conns = ms.kept_conns;
            mst.junctions.clear();
            for (const auto& c : mst.conns)
                if (!c.nodes.empty()) {
                    mst.junctions.push_back(c.nodes.front());
                    mst.junctions.push_back(c.nodes.back());
                }
            mst.routed = routed_count_from_state(m, mst);
            stamp_net(m, +1);
            seeds.push_back(std::move(ms));
        }

        // Save and zero existing negotiation history inside tc.rbox so local negotiation starts
        // fresh; restore every touched history entry atomically on exit (accept or rollback).
        RouteMap<std::size_t, float> saved_hist;
        auto touch_hist = [&](std::size_t ni, float val) {
            saved_hist.emplace(ni, hist_[ni]);
            set_history(ni, val);
        };
        const int bx0 = tc.rbox[0] >> 3, bx1 = tc.rbox[2] >> 3;
        const int by0 = tc.rbox[1] >> 3, by1 = tc.rbox[3] >> 3;
        for (int by = by0; by <= by1; ++by) {
            for (int bx = bx0; bx <= bx1; ++bx) {
                if (blk_nz_h_[static_cast<std::size_t>(by) * blk_nx_ + static_cast<std::size_t>(bx)] == 0) continue;
                const int x0 = std::max(tc.rbox[0], bx << 3);
                const int x1 = std::min(tc.rbox[2], (bx << 3) + 7);
                const int y0 = std::max(tc.rbox[1], by << 3);
                const int y1 = std::min(tc.rbox[3], (by << 3) + 7);
                for (int l = 0; l < nl_; ++l) {
                    const std::size_t loff = static_cast<std::size_t>(l) * layer_cells_;
                    for (int y = y0; y <= y1; ++y) {
                        const std::size_t row = loff + static_cast<std::size_t>(y) * nx_;
                        for (int x = x0; x <= x1; ++x)
                            if (hist_[row + static_cast<std::size_t>(x)] != 0.0f)
                                touch_hist(row + static_cast<std::size_t>(x), 0.0f);
                    }
                }
            }
        }
        if (!saved_hist.empty()) {
            grid_stamp_.flush();
            cx.hcache_valid = false;
        }

        auto restore_history = [&]() {
            if (saved_hist.empty()) return;
            for (const auto& [ni, orig] : saved_hist) set_history(ni, orig);
            grid_stamp_.flush();
            cx.hcache_valid = false;
            saved_hist.clear();
        };

        int merges_this_trial = 0;
        {
            SearchModeGuard guard(hard_, exact_hard_, pres_, penalised_, want_clean_, cx.forbid_on, cx.exp_limit,
                                  cx.no_heur, cx.search_weight, via_cost_, cx.clipped, cx.clip_failed);
            via_cost_ = std::min(via_cost_, 1.5);
            // Bar every fixed outside (non-member) net's copper around tc.rbox inside cx.forbid so
            // local sharing negotiation only shares cells among region members and never wastes
            // expansions crossing fixed outside nets (plan items 14 & 53).
            std::vector<uint8_t> is_member(states_.size(), 0);
            std::unordered_set<int> member_keep;
            for (const MemberSeed& ms : seeds) {
                is_member[static_cast<std::size_t>(ms.net)] = 1;
                for (const auto& tvec : plans_[static_cast<std::size_t>(ms.net)].terms)
                    for (int tn : tvec) member_keep.insert(tn);
                for (const auto& c : ms.kept_conns)
                    for (int kn : c.nodes) member_keep.insert(kn);
            }
            const int bar_box[4] = {std::max(0, tc.rbox[0] - reach_cells_ - 16),
                                    std::max(0, tc.rbox[1] - reach_cells_ - 16),
                                    std::min(nx_ - 1, tc.rbox[2] + reach_cells_ + 16),
                                    std::min(ny_ - 1, tc.rbox[3] + reach_cells_ + 16)};
            begin_forbid(cx);
            int barred_outside = 0;
            auto bar_exact = [&](std::size_t i, std::size_t, int x, int y) {
                if (!node_in_box(x, y, bar_box)) return;
                const int ni = static_cast<int>(i);
                if (cx.forbid.get_idx(i) == cx.forbid_gen || member_keep.count(ni) > 0) return;
                cx.forbid.mut_idx(i) = cx.forbid_gen;
                ++barred_outside;
            };
            auto skip_margin = [](std::size_t, std::size_t, int, int) {};
            for (std::size_t o = 0; o < states_.size(); ++o) {
                if (is_member[o] || states_[o].conns.empty()) continue;
                if (!boxes_overlap(net_box_[o].data(), bar_box)) continue;
                visit_stamp_state(static_cast<int>(o), states_[o], bar_exact, skip_margin);
            }
            if (barred_outside > 0) {
                cx.forbid_any = true;
                ++cx.forbid_bars;
            } else {
                cx.forbid_on = false;
            }

            // Local multi-tree PathFinder negotiation passes inside the bounded witness region.
            // Escalate local congestion & history rapidly so competing members quickly pivot
            // to via escapes or alternate lanes within the tight local expansion budget.
            float local_pres = 4.0f;
            const float local_hist_step = std::max(3.0f, static_cast<float>(opt_.hist_increment) * 6.0f);
            for (int pass = 0; pass < kRegionNegPasses && !out_of_time() && total_expansions() < trial_end; ++pass) {
                const bool first_pass = (pass == 0);
                std::vector<std::size_t> active;
                if (first_pass) {
                    active.resize(seeds.size());
                    std::iota(active.begin(), active.end(), std::size_t{0});
                } else {
                    for (std::size_t si = 0; si < seeds.size(); ++si) {
                        const int m = seeds[si].net;
                        std::vector<int> ccells;
                        const int nc_m = conflicts(m, &ccells);
                        const bool incomplete_target = (m == target && states_[static_cast<std::size_t>(m)].routed <
                                                                           states_[static_cast<std::size_t>(m)].connections);
                        const bool lost_blocker =
                            (m != target && states_[static_cast<std::size_t>(m)].routed < seeds[si].before_routed);
                        if (nc_m > 0 || incomplete_target || lost_blocker) {
                            active.push_back(si);
                            for (int cell : ccells) {
                                int cl, cx_c, cy_c;
                                decode(cell, cl, cx_c, cy_c);
                                if (!node_in_box(cx_c, cy_c, tc.rbox)) continue;
                                touch_hist(static_cast<std::size_t>(cell),
                                           hist_[static_cast<std::size_t>(cell)] + local_hist_step);
                                for (int d = 0; d < 8; d += 2) {
                                    const int nx_c = cx_c + kDx[d], ny_c = cy_c + kDy[d];
                                    if (!node_in_box(nx_c, ny_c, tc.rbox)) continue;
                                    const std::size_t nni = idx(cl, nx_c, ny_c);
                                    touch_hist(nni, hist_[nni] + local_hist_step * 0.5f);
                                }
                            }
                        }
                    }
                    if (!active.empty()) {
                        grid_stamp_.flush();
                        cx.hcache_valid = false;
                    }
                }
                if (active.empty()) break;

                pres_ = first_pass ? 0.5f : local_pres;
                for (std::size_t si : active) {
                    if (out_of_time() || total_expansions() >= trial_end) break;
                    const MemberSeed& ms = seeds[si];
                    const long long rem_t = trial_end - total_expansions();
                    const long long per_cap =
                        std::max(1LL, rem_t / std::max<long long>(1, static_cast<long long>(active.size())));
                    const NetState prev_m = states_[static_cast<std::size_t>(ms.net)];
                    stamp_net(ms.net, -1);
                    int md = 0;
                    const bool rec_ok = reconnect_multi_tree(cx, ms.net, ms.kept_conns, ms.before_comp, ms.before_routed,
                                                             /*connect_open=*/ms.net == target, per_cap,
                                                             /*allow_sharing=*/true, /*exact_hard_mode=*/false, tc.rbox,
                                                             md);
                    if (!first_pass && !rec_ok &&
                        states_[static_cast<std::size_t>(ms.net)].routed < prev_m.routed) {
                        states_[static_cast<std::size_t>(ms.net)] = prev_m;
                    } else {
                        merges_this_trial += md;
                    }
                    stamp_net(ms.net, +1);
                }
                if (!first_pass) local_pres = std::min(local_pres * 2.0f, 1e6f);

                // Early exit if already completely clean and improved!
                if (total_routed() > base && clean_since(cx, mark)) {
                    bool intact = true;
                    for (const MemberSeed& ms : seeds) {
                        const NetState& mst = states_[static_cast<std::size_t>(ms.net)];
                        if (mst.routed < ms.before_routed ||
                            !preserves_joined_components(ms.net, ms.before_comp, pad_components(ms.net, mst))) {
                            intact = false;
                            break;
                        }
                    }
                    if (intact) break;
                }
            }
            cx.forbid_on = false;

            // Hard / exact-hard clean settlement for any member still in conflict or incomplete.
            for (int settle_exact = 0; settle_exact < 2 && !out_of_time() && total_expansions() < trial_end;
                 ++settle_exact) {
                if (total_routed() > base && clean_since(cx, mark)) break;
                for (const MemberSeed& ms : seeds) {
                    if (out_of_time() || total_expansions() >= trial_end) break;
                    const int m = ms.net;
                    const bool need = conflicts(m) > 0 ||
                                      (m != target && states_[static_cast<std::size_t>(m)].routed < ms.before_routed) ||
                                      (m == target && states_[static_cast<std::size_t>(m)].routed <= ms.before_routed);
                    if (!need) continue;
                    const long long per_cap = std::max(1LL, (trial_end - total_expansions()) / 2);
                    const NetState snap = states_[static_cast<std::size_t>(m)];
                    stamp_net(m, -1);
                    int md = 0;
                    const bool ok = reconnect_multi_tree(cx, m, ms.kept_conns, ms.before_comp, ms.before_routed,
                                                         /*connect_open=*/m == target, per_cap, /*allow_sharing=*/false,
                                                         /*exact_hard_mode=*/settle_exact == 1, tc.rbox, md);
                    stamp_net(m, +1);
                    if (!ok || conflicts(m) > 0) {
                        stamp_net(m, -1);
                        states_[static_cast<std::size_t>(m)] = snap;
                        stamp_net(m, +1);
                    } else {
                        merges_this_trial += md;
                    }
                }
            }
        }

        restore_history();

        // Strict atomic acceptance check: strictly more routed, exact zero conflicts, every
        // member keeps all previously joined pad groups and strict width floor.
        bool all_ok = (total_routed() > base) && clean_since(cx, mark);
        if (all_ok) {
            for (const MemberSeed& ms : seeds) {
                const NetState& mst = states_[static_cast<std::size_t>(ms.net)];
                if (mst.routed < ms.before_routed || !state_width_floor_ok(ms.net, mst) ||
                    !preserves_joined_components(ms.net, ms.before_comp, pad_components(ms.net, mst))) {
                    all_ok = false;
                    break;
                }
            }
        }

        if (all_ok) {
            RepairBox rb;
            change_box(cx, mark, rb.box);
            undo_.resize(mark);
            repair_wins_.push_back(rb);
            ++witnessed_stats_.recoveries;
            witnessed_stats_.connections_gained += total_routed() - base;
            if (merges_this_trial > 0) witnessed_stats_.multi_tree_reconnections += merges_this_trial;
            witnessed_stats_.walled_in_pins += count_walled_in_pins(cx, rb.box, target);
            return true;
        }

        if (total_routed() <= base) ++witnessed_stats_.no_gain_rejects;
        else ++witnessed_stats_.conflict_rejects;
        undo_to(cx, mark);
        ++witnessed_stats_.rollbacks;
    }
    return false;
}

bool GridRouter::try_witnessed_net(Ctx& cx, int net, long long budget_end) {
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const NetState& st = states_[static_cast<std::size_t>(net)];
    if (!p.routable || p.fanout || st.routed >= st.connections) return false;
    ++witnessed_stats_.targets_considered;
    if (p.w + 1e-6 < effective_min_width(net)) {
        ++witnessed_stats_.width_floor_rejects;
        return false;
    }

    // Identify open pads (not in the largest connected component, on-board, with terminals,
    // and not already marked statically unreachable).
    const std::vector<int> comp = pad_components(net, st);
    RouteMap<int, int> comp_sz;
    int main_root = -1;
    for (std::size_t k = 0; k < comp.size(); ++k) {
        if (comp[k] < 0) continue;
        const int sz = ++comp_sz[comp[k]];
        if (main_root < 0 || sz > comp_sz[main_root] || (sz == comp_sz[main_root] && comp[k] < main_root))
            main_root = comp[k];
    }
    const bool groups = p.group.size() == p.terms.size();
    auto group_terms = [&](std::size_t k) -> const std::vector<int>& {
        return groups ? p.terms[static_cast<std::size_t>(p.rep[k])] : p.terms[k];
    };
    std::vector<std::size_t> open_pads;
    for (std::size_t k = 0; k < p.terms.size(); ++k) {
        if (p.off(k) || comp[k] == main_root) continue;
        if (group_terms(k).empty()) continue;
        if (k < st.unreachable.size() && st.unreachable[k]) continue;
        open_pads.push_back(k);
    }
    if (open_pads.empty()) {
        ++witnessed_stats_.structural_skips;
        return false;
    }

    // Main tree nodes for the bounded witness probe.
    std::vector<int> main_nodes;
    for (std::size_t k = 0; k < p.terms.size(); ++k)
        if (comp[k] == main_root)
            for (int n : p.terms[k]) main_nodes.push_back(n);
    for (const auto& c : st.conns)
        for (int n : c.nodes) main_nodes.push_back(n);
    std::sort(main_nodes.begin(), main_nodes.end());
    main_nodes.erase(std::unique(main_nodes.begin(), main_nodes.end()), main_nodes.end());
    if (main_nodes.empty()) {
        ++witnessed_stats_.structural_skips;
        return false;
    }

    // Bounded witness probe: skip structurally impossible (static / fixed-copper walled-in)
    // connections before generating candidates.
    std::vector<std::size_t> routable_open;
    std::vector<Conn> zero_blocker_paths;
    std::map<int, int> blocker_scores;
    int conflict_box[4], path_box[4];
    empty_box(conflict_box);
    empty_box(path_box);
    {
        SearchModeGuard guard(hard_, exact_hard_, pres_, penalised_, want_clean_, cx.forbid_on, cx.exp_limit,
                              cx.no_heur, cx.search_weight, via_cost_, cx.clipped, cx.clip_failed);
        stamp_net(net, -1);
        hard_ = false;
        exact_hard_ = false;
        pres_ = kPenalisedPres;
        penalised_ = true;
        want_clean_ = true;
        cx.no_heur = true;
        cx.search_weight = 1.25;
        cx.clipped = false;
        cx.clip_failed = false;

        clear_flag(cx, cx.marked_targets, kFlagTarget);
        mark_net_terms(cx, net);
        for (const auto& c : st.conns) {
            if (partial_vias_active_) mark_own_partial_vias(cx, net, c.nodes, c.via_padstacks);
            else mark_own_vias(cx, net, c.nodes);
        }
        for (int n : main_nodes) set_flag(cx, cx.marked_targets, n, kFlagTarget);

        const long long probe_budget = std::max(1LL, (budget_end - total_expansions()) / 4);
        const long long probe_end = total_expansions() + probe_budget;
        const double min_w = effective_min_width(net);
        const bool neck_allowed = p.has_neck && !policy_.is_neckdown_forbidden(net) && (w_def_ + 1e-6 >= min_w);

        for (std::size_t pk : open_pads) {
            if (out_of_time() || total_expansions() >= probe_end) break;
            cx.exp_limit = std::max(1LL, (probe_end - total_expansions()) / 2);
            std::vector<int> wpath;
            cx.note_attempt(net, static_cast<int>(pk));
            if (!route_connection(cx, net, group_terms(pk), main_nodes, wpath)) continue;
            routable_open.push_back(pk);
            for (int n : wpath) {
                const int x = node_x(n), y = node_y(n);
                path_box[0] = std::min(path_box[0], x);
                path_box[1] = std::min(path_box[1], y);
                path_box[2] = std::max(path_box[2], x);
                path_box[3] = std::max(path_box[3], y);
            }
            std::vector<uint8_t> wnar(wpath.size(), 0);
            if (neck_allowed)
                for (std::size_t i = 0; i < wpath.size(); ++i) wnar[i] = in_neck(cx, wpath[i]) ? 1 : 0;
            std::vector<int> pblks;
            int cb[4];
            collect_path_blockers(net, wpath, wnar, pblks, cb);
            if (pblks.empty() && !wpath.empty()) {
                Conn zc{std::move(wpath), std::move(wnar), {}};
                if (partial_vias_active_ && cx.last_path_vias.size() == zc.nodes.size())
                    zc.via_padstacks = cx.last_path_vias;
                if ((partial_vias_active_ || bad_via_in_path(net, zc.nodes) < 0) && conn_width_floor_ok(net, zc))
                    zero_blocker_paths.push_back(std::move(zc));
            }
            if (cb[2] >= 0) {
                conflict_box[0] = std::min(conflict_box[0], cb[0]);
                conflict_box[1] = std::min(conflict_box[1], cb[1]);
                conflict_box[2] = std::max(conflict_box[2], cb[2]);
                conflict_box[3] = std::max(conflict_box[3], cb[3]);
            }
            for (std::size_t bi = 0; bi < pblks.size(); ++bi)
                blocker_scores[pblks[bi]] += static_cast<int>(pblks.size() - bi);
        }
        stamp_net(net, +1);
    }

    // If a witness probe already found a zero-blocker legal path, verify and commit it directly.
    if (!zero_blocker_paths.empty()) {
        for (const Conn& zc : zero_blocker_paths) {
            const std::size_t mark = undo_.size();
            const long long base = total_routed();
            change_begin(cx, net);
            NetState& tst = states_[static_cast<std::size_t>(net)];
            tst.conns.push_back(zc);
            tst.junctions.push_back(zc.nodes.front());
            tst.junctions.push_back(zc.nodes.back());
            tst.routed = routed_count_from_state(net, tst);
            stamp_net(net, +1);
            if (total_routed() > base && clean_since(cx, mark) && state_width_floor_ok(net, tst) &&
                preserves_joined_components(net, comp, pad_components(net, tst))) {
                RepairBox rb;
                change_box(cx, mark, rb.box);
                undo_.resize(mark);
                repair_wins_.push_back(rb);
                ++witnessed_stats_.recoveries;
                witnessed_stats_.connections_gained += total_routed() - base;
                witnessed_stats_.walled_in_pins += count_walled_in_pins(cx, rb.box, net);
                return true;
            }
            undo_to(cx, mark);
        }
    }

    if (routable_open.empty()) {
        ++witnessed_stats_.structural_skips;
        return false;
    }

    // Order witness blockers deterministically by score descending, then net index ascending.
    std::vector<std::pair<int, int>> ranked_blks;
    for (const auto& [b, sc] : blocker_scores) ranked_blks.emplace_back(sc, b);
    std::stable_sort(ranked_blks.begin(), ranked_blks.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second < b.second;
    });
    std::vector<int> witness_blockers;
    for (const auto& [sc, b] : ranked_blks) {
        (void)sc;
        witness_blockers.push_back(b);
    }

    // Ensure witness box covers open pad terminals even when witness path was near-clean.
    if (conflict_box[2] < 0) {
        for (std::size_t pk : routable_open)
            for (int n : group_terms(pk)) {
                const int x = node_x(n), y = node_y(n);
                conflict_box[0] = std::min(conflict_box[0], x);
                conflict_box[1] = std::min(conflict_box[1], y);
                conflict_box[2] = std::max(conflict_box[2], x);
                conflict_box[3] = std::max(conflict_box[3], y);
            }
    }

    const int before_routed = st.routed;

    // Tier 1 (Step C5, Item 53): Witnessed-neighbourhood legal-approach repair (up to 25% of target budget).
    const long long tier1_end = total_expansions() + std::max(1LL, (budget_end - total_expansions()) / 4);
    if (try_witnessed_approach_repair(cx, net, comp, before_routed, routable_open, witness_blockers, conflict_box,
                                      tier1_end)) {
        return true;
    }

    // Tier 2 (Step C4, Item 14): Bounded multi-tree regional re-negotiation.
    if (!out_of_time() && extra_left() && total_expansions() < budget_end) {
        if (try_regional_multitree_repair(cx, net, witness_blockers, conflict_box, path_box, budget_end)) {
            return true;
        }
    }

    return false;
}

long long GridRouter::count_walled_in_pins(Ctx& cx, const int bx[4], int skip_net) {
    if (bx[2] < 0) return 0;
    long long walled = 0;
    for (std::size_t o = 0; o < states_.size(); ++o) {
        const int oi = static_cast<int>(o);
        if (oi == skip_net || !plans_[o].routable || plans_[o].fanout) continue;
        const NetState& ost = states_[o];
        if (ost.routed >= ost.connections) continue;
        const NetPlan& op = plans_[o];
        const std::vector<int> comp = pad_components(oi, ost);
        RouteMap<int, int> csz;
        int mroot = -1;
        for (int c : comp) {
            if (c < 0) continue;
            const int s = ++csz[c];
            if (mroot < 0 || s > csz[mroot] || (s == csz[mroot] && c < mroot)) mroot = c;
        }
        for (std::size_t k = 0; k < op.terms.size(); ++k) {
            if (op.off(k) || comp[k] == mroot || op.terms[k].empty()) continue;
            bool in_bx = false;
            for (int n : op.terms[k])
                if (node_in_box(node_x(n), node_y(n), bx)) {
                    in_bx = true;
                    break;
                }
            if (!in_bx) continue;
            // Count an open pad as walled-in if every immediate 8-neighbour of every terminal is
            // blocked by static obstacles or hard occupancy.
            bool any_exit = false;
            for (int n : op.terms[k]) {
                int l, x, y;
                decode(n, l, x, y);
                for (int d = 0; d < 8 && !any_exit; ++d) {
                    const int nx_i = x + kDx[d], ny_i = y + kDy[d];
                    if (nx_i < 0 || nx_i >= nx_ || ny_i < 0 || ny_i >= ny_) continue;
                    const std::size_t ni = idx(l, nx_i, ny_i);
                    if (cell_track_ok(static_cell_[ni], static_cast<uint32_t>(oi)) && count_m_[ni] == 0)
                        any_exit = true;
                }
                if (!any_exit && op.via >= 0 && via_static_ok(oi, x, y) &&
                    site_m_nz_[static_cast<std::size_t>(y) * nx_ + static_cast<std::size_t>(x)] == 0)
                    any_exit = true;
                if (any_exit) break;
            }
            if (!any_exit) ++walled;
        }
    }
    (void)cx;
    return walled;
}

int GridRouter::witnessed_repair_pass(Ctx& cx, const std::vector<int>& order, int round) {
    ++witnessed_repair_passes_;
    std::vector<int> targets;
    for (int n : order) {
        if (states_[static_cast<std::size_t>(n)].routed < states_[static_cast<std::size_t>(n)].connections &&
            !plans_[static_cast<std::size_t>(n)].fanout) {
            targets.push_back(n);
            if (static_cast<int>(targets.size()) >= kWitnessMaxTargets) break;
        }
    }
    if (targets.empty()) return 0;

    const long long rem_extra = extra_budget_ - extra_spent();
    if (rem_extra <= 0) return 0;
    const long long neg_est = std::max(1LL, total_expansions() - extra_spent());
    const long long default_total = std::max(
        kWitnessBudgetFloor, static_cast<long long>(kWitnessBudgetShare * static_cast<double>(neg_est)));
    const long long default_cap = std::min(rem_extra, std::max(0LL, default_total - witnessed_stats_.expansions_spent));
    const long long pass_budget =
        test_witnessed_budget_ >= 0 ? std::min(rem_extra, test_witnessed_budget_) : default_cap;
    if (pass_budget <= 0) return 0;

    // Start and leave class-occupancy memo clean so speculative / parallel repair rounds and
    // subsequent speculative cleanup replicas observe identical class_occupancy_misses.
    cx.occ_epoch = -1;
    cx.occ_net = -1;
    const long long pass_start = total_expansions();
    const long long pass_end = pass_start + pass_budget;
    int gained = 0;

    for (std::size_t ti = 0; ti < targets.size(); ++ti) {
        if (out_of_time() || !extra_left() || total_expansions() >= pass_end) break;
        const int n = targets[ti];
        if (states_[static_cast<std::size_t>(n)].routed >= states_[static_cast<std::size_t>(n)].connections) continue;
        const long long target_budget =
            std::max(1LL, (pass_end - total_expansions()) / static_cast<long long>(targets.size() - ti));
        const long long target_end = total_expansions() + target_budget;
        budget_unit(n, round, PhaseProfile::BudgetUnit::admitted);
        extra_begin();
        const bool won = try_witnessed_net(cx, n, target_end);
        extra_end();
        if (won) {
            ++gained;
            // Clear stale repair failure boxes that overlap the new win so subsequent repair can
            // pick up newly freed neighbours.
            if (!repair_wins_.empty() && repair_fail_.size() == states_.size()) {
                const RepairBox& win = repair_wins_.back();
                for (auto& rf : repair_fail_)
                    if (rf.seq >= 0 && boxes_overlap(rf.box, win.box)) rf.seq = -1;
            }
        }
    }
    cx.occ_epoch = -1;
    cx.occ_net = -1;
    witnessed_stats_.expansions_spent += total_expansions() - pass_start;
    return gained;
}

// The search may cross routed copper. Restore the original maps before testing a proposal.
bool GridRouter::repair_candidate(Ctx& cx, int n, const int* box, bool share, long long cap, NetState& candidate) {
    NetState& st = states_[n];
    const auto before = pad_components(n, st);
    std::vector<Conn> kept;
    if (box) local_rip_conns(n, st, box, kept);
    else kept = st.conns;
    stamp_net(n, -1);
    NetState saved = st;
    const float old_pres = pres_;
    if (share) pres_ = kPenalisedPres;
    int merges = 0;
    cx.conflict_end = cx.expansions + cap;
    const bool ok = reconnect_multi_tree(cx, n, kept, before, saved.routed, true, cap, share, true, box, merges);
    cx.conflict_end = 0;
    pres_ = old_pres;
    candidate = std::move(st);
    st = std::move(saved);
    stamp_net(n, +1);
    return ok;
}

bool GridRouter::shove_eligible(int n) const {
    const auto& p = plans_[n];
    // plan_nets excludes protected nets and nets outside the selection.
    return p.routable && !p.not_selected && !p.fanout && !policy_.is_kelvin_net(n) &&
           (net_guide_.empty() || !net_guide_[n]);
}

// Slide a straight run sideways. Leave both anchors in place and use 45-degree bends.
// Try a short move near the contact, then extend the move towards the ends of the run.
// A pad or branch that loses contact disqualifies the whole proposal at certification.
std::vector<NetState> GridRouter::shove_choices(int n, const int box[4]) const {
    const NetState& st = states_[n];
    const int x = box[0] + (box[2] - box[0]) / 2;
    const int y = box[1] + (box[3] - box[1]) / 2;
    long long best = std::numeric_limits<long long>::max();
    std::size_t conn = 0, mid = 0;
    int dx = 0, dy = 0;
    for (std::size_t i = 0; i < st.conns.size(); ++i) {
        const auto& c = st.conns[i];
        for (std::size_t k = 1; k + 1 < c.nodes.size(); ++k) {
            const int a = c.nodes[k - 1], b = c.nodes[k], z = c.nodes[k + 1];
            if (node_l(a) != node_l(b) || node_l(b) != node_l(z) || c.narrow[k]) continue;
            const int u = node_x(b) - node_x(a), v = node_y(b) - node_y(a);
            if (std::abs(u) + std::abs(v) != 1 || node_x(z) - node_x(b) != u || node_y(z) - node_y(b) != v)
                continue;
            const long long dist = std::abs(node_x(b) - x) + static_cast<long long>(std::abs(node_y(b) - y));
            if (dist >= best) continue;
            best = dist;
            conn = i;
            mid = k;
            dx = u;
            dy = v;
        }
    }
    if (!mid) return {};
    const auto& c = st.conns[conn];
    const int layer = node_l(c.nodes[mid]);
    auto straight = [&](std::size_t k) {
        const int a = c.nodes[k], b = c.nodes[k + 1];
        return !c.narrow[k] && !c.narrow[k + 1] && node_l(a) == layer && node_l(b) == layer &&
               node_x(b) - node_x(a) == dx && node_y(b) - node_y(a) == dy;
    };
    std::vector<NetState> choices;
    for (std::size_t reach : {4u, 8u}) {
        std::size_t lo = mid, hi = mid;
        while (lo > 0 && mid - lo < reach && straight(lo - 1)) --lo;
        while (hi + 1 < c.nodes.size() && hi - mid < reach && straight(hi)) ++hi;
        if (lo == mid || hi == mid) continue;
        for (int offset : {2, -2, 4, -4}) {
            auto nodes = c.nodes;
            bool valid = true;
            for (std::size_t k = lo + 1; k < hi; ++k) {
                const int step = std::min({std::abs(offset), static_cast<int>(k - lo), static_cast<int>(hi - k)});
                const int shift = offset > 0 ? step : -step;
                const int px = node_x(nodes[k]) - dy * shift, py = node_y(nodes[k]) + dx * shift;
                if (px < 0 || py < 0 || px >= nx_ || py >= ny_) {
                    valid = false;
                    break;
                }
                nodes[k] = static_cast<int>(idx(layer, px, py));
            }
            if (!valid || std::any_of(choices.begin(), choices.end(), [&](const NetState& prev) {
                    return prev.conns[conn].nodes == nodes;
                })) continue;
            choices.push_back(st);
            choices.back().conns[conn].nodes = std::move(nodes);
        }
    }
    return choices;
}

bool GridRouter::try_shove(RouteResult& res, int target, NetState witness) {
    if (!shove_eligible(target) || res.nets[target].complete() ||
        witness.routed != res.nets[target].connections ||
        witness.conns.size() != states_[target].conns.size() + 1) return false;
    const Conn& path = witness.conns.back();
    std::vector<int> blockers;
    int box[4];
    stamp_net(target, -1);
    collect_path_blockers(target, path.nodes, path.narrow, blockers, box);
    stamp_net(target, +1);
    if (blockers.empty() || blockers.size() > 2) return false;
    for (int n : blockers)
        if (!shove_eligible(n) || !res.nets[n].complete()) return false;

    // Fixed wires and vias never enter states_. Only the new grid paths can move.
    auto first = shove_choices(blockers[0], box);
    if (first.empty()) return false;
    std::vector<NetState> second;
    if (blockers.size() == 2) {
        second = shove_choices(blockers[1], box);
        if (second.empty()) return false;
    }
    auto attempt = [&](NetState& a, NetState* b) {
        ConflictZone zone;
        auto add = [&](int n, const NetState& st) {
            if (!state_width_floor_ok(n, st)) return false;
            NetRoute route;
            export_copper(n, st, route);
            const double scale = b_.units_per_um();
            if (!(scale > 0.0) || !std::isfinite(scale)) return false;
            for (const auto& w : route.wires) {
                const double floor = std::max(effective_min_width(n), policy_.layer_width(n, w.layer, 0.0));
                if (!std::isfinite(w.width) || w.width + 1e-6 < floor ||
                    std::round(w.width * scale) / scale + 1e-6 < floor) return false;
            }
            const int required = res.nets[n].connections;
            zone.nets.push_back({n, {{0, std::move(route.wires), std::move(route.vias), required}}, required});
            return true;
        };
        if (!add(target, witness) || !add(blockers[0], a) || (b && !add(blockers[1], *b))) return false;
        const auto solution = solve_conflict_zone(b_, raw_opt_, zone);
        if (solution.status != ConflictSatStatus::Sat || out_of_time() || live_stop_requested()) return false;
        // The adapter checks every pad of each changed net and clearance against the
        // entire board at SES precision. A failure leaves the result and all maps intact.
        if (!certify_and_apply_conflict_solution(b_, raw_opt_, zone, solution, res, false).committed) return false;
        auto commit = [&](int n, NetState& st) {
            stamp_net(n, -1);
            states_[n] = std::move(st);
            stamp_net(n, +1);
        };
        commit(target, witness);
        commit(blockers[0], a);
        if (b) commit(blockers[1], *b);
        return true;
    };
    for (auto& a : first) {
        for (std::size_t i = 0; i < std::max<std::size_t>(1, second.size()); ++i) {
            if (out_of_time() || live_stop_requested()) return false;
            ++res.shove.attempts;
            if (attempt(a, second.empty() ? nullptr : &second[i])) {
                ++res.shove.verified_recoveries;
                return true;
            }
            ++res.shove.rollbacks;
        }
    }
    return false;
}

void GridRouter::shove_pass(RouteResult& res) {
    Ctx& cx = ctx_[0];
    int probes = 0;
    for (int n = 0; n < static_cast<int>(states_.size()); ++n) {
        if (probes == 16 || !extra_left() || out_of_time() || live_stop_requested()) break;
        if (!shove_eligible(n) || res.nets[n].connections - res.nets[n].connections_routed != 1) continue;
        ++probes;
        budget_unit(n, 0, PhaseProfile::BudgetUnit::admitted);
        extra_begin();
        const long long cap = std::min(240'000LL, extra_budget_ - extra_spent());
        NetState witness;
        const bool ok = repair_candidate(cx, n, nullptr, true, cap, witness);
        res.shove.expansions += extra_spent() - extra_used_;
        extra_end();
        if (ok && !out_of_time() && !live_stop_requested()) try_shove(res, n, std::move(witness));
    }
}

// MC10 Track B. The first complete route for the open net can cross other nets.
// A minimal UNSAT core identifies the nets that need alternative routes.
void GridRouter::conflict_repair_pass(RouteResult& res) {
    constexpr int max_probes = 16;
    constexpr int max_members = 20;
    constexpr int max_trials = 24;
    constexpr long long max_work = 2'000'000;
    constexpr long long probe_work = 240'000;
    Ctx& cx = ctx_[0];
    const long long start = cx.expansions;
    const long long end = start + max_work;
    auto& stats = res.conflict_repair;
    conflict_repair_cores_.assign(states_.size(), ScopedUnroutedCore{});
    auto cell_box_to_um = [&](const int bx[4]) -> WindowBoxUm {
        if (bx[2] < bx[0] || bx[3] < bx[1]) return {};
        const Vec2 p0 = center(bx[0], bx[1]);
        const Vec2 p1 = center(bx[2], bx[3]);
        return WindowBoxUm{p0.x, p0.y, p1.x, p1.y, true};
    };
    auto stop = [&] { return cx.expansions >= end || out_of_time() || live_stop_requested(); };
    auto eligible = [&](int n) {
        const auto& p = plans_[n];
        return p.routable && !p.fanout && !p.not_selected && !policy_.is_kelvin_net(n) &&
               (net_guide_.empty() || !net_guide_[n]);
    };
    // The export can count pad contacts along a via span that the grid path misses.
    auto open = [&](int n) { return res.nets[n].connections - res.nets[n].connections_routed; };
    std::vector<int> targets;
    for (int n = 0; n < static_cast<int>(states_.size()); ++n) {
        if (res.nets[n].connections > 0 && !res.nets[n].complete()) {
            if (eligible(n)) {
                targets.push_back(n);
            } else {
                conflict_repair_cores_[static_cast<std::size_t>(n)] = make_scoped_no_core_explanation(
                    plans_[static_cast<std::size_t>(n)].fanout ? "plane_fanout_only" : "not_eligible_for_window_model");
            }
        }
    }
    std::stable_sort(targets.begin(), targets.end(), [&](int a, int b) { return open(a) < open(b); });

    // Remove only this net from the maps. Restore the maps before the caller uses the candidate.
    auto generate = [&](int n, const int* box, bool share, NetState& candidate) {
        if (stop()) return false;
        const long long cap = std::min(probe_work, end - cx.expansions);
        return repair_candidate(cx, n, box, share, cap, candidate) &&
               candidate.routed == res.nets[n].connections && !stop();
    };

    for (std::size_t ti = 0; ti < targets.size(); ++ti) {
        const int target = targets[ti];
        if (stop() || stats.probes == max_probes) {
            const std::string why = stop() ? "time_limit_reached" : "window_candidate_cap_exceeded";
            for (std::size_t rj = ti; rj < targets.size(); ++rj) {
                conflict_repair_cores_[static_cast<std::size_t>(targets[rj])] = make_scoped_no_core_explanation(why);
            }
            break;
        }
        ++stats.probes;
        NetState witness;
        if (!generate(target, nullptr, true, witness)) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                make_scoped_no_core_explanation(stop() ? "time_limit_reached" : "window_candidate_cap_exceeded");
            continue;
        }

        // The probe kept all old connections. Only the new paths can introduce conflicts.
        std::vector<int> members{target};
        int box[4];
        empty_box(box);
        stamp_net(target, -1);
        for (std::size_t i = states_[target].conns.size(); i < witness.conns.size(); ++i) {
            const auto& c = witness.conns[i];
            int hit[4];
            std::vector<int> blockers;
            collect_path_blockers(target, c.nodes, c.narrow, blockers, hit);
            if (blockers.empty()) continue;
            box[0] = std::min(box[0], hit[0]);
            box[1] = std::min(box[1], hit[1]);
            box[2] = std::max(box[2], hit[2]);
            box[3] = std::max(box[3], hit[3]);
            for (int n : blockers)
                if (std::find(members.begin(), members.end(), n) == members.end()) members.push_back(n);
        }
        stamp_net(target, +1);
        auto movable = [&](int n) { return eligible(n) && res.nets[n].complete(); };
        if (members.size() < 2) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                make_scoped_no_core_explanation("no_contending_blockers", cell_box_to_um(box));
            continue;
        }
        if (members.size() > max_members) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                make_scoped_no_core_explanation("window_member_cap_exceeded", cell_box_to_um(box));
            continue;
        }
        if (!std::all_of(members.begin() + 1, members.end(), movable)) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                make_scoped_no_core_explanation("immovable_blocker", cell_box_to_um(box));
            continue;
        }

        // Nearby copper can block a detour. Include only nets with copper inside the local window.
        // Keep the outside trees when only a short bridge crosses the new path.
        int bridge_box[4];
        std::copy_n(box, 4, bridge_box);
        const int pad = reach_cells_ + 14;
        box[0] = std::max(0, box[0] - pad);
        box[1] = std::max(0, box[1] - pad);
        box[2] = std::min(nx_ - 1, box[2] + pad);
        box[3] = std::min(ny_ - 1, box[3] + pad);
        const WindowBoxUm win_um = cell_box_to_um(box);
        if (1LL * (box[2] - box[0] + 1) * (box[3] - box[1] + 1) * nl_ > kRegionMaxLayerCells) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                make_scoped_no_core_explanation("window_cell_limit_exceeded", win_um);
            continue;
        }
        for (int n = 0; n < static_cast<int>(states_.size()) && members.size() < max_members; ++n)
            if (movable(n) && touches(cx, n, box) &&
                std::find(members.begin(), members.end(), n) == members.end()) members.push_back(n);
        if (members.size() < 5) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                make_scoped_no_core_explanation("below_conflict_repair_zone_min", win_um);
            continue;
        }

        ++stats.zones;
        ConflictZone zone;
        std::map<int, std::vector<NetState>> choices;
        auto add = [&](ConflictZoneNet& zn, const NetState& st) {
            auto& v = choices[zn.net_id];
            if (v.size() >= 4 || std::any_of(v.begin(), v.end(), [&](const NetState& other) {
                    return other.conns == st.conns;
                })) return false;
            NetRoute route;
            export_copper(zn.net_id, st, route);
            // Only the original copper can use the exported count. Each alternative must qualify on its own.
            const int routed = v.empty() && zn.net_id != target ? res.nets[zn.net_id].connections_routed : st.routed;
            zn.candidates.push_back({static_cast<int>(v.size()), std::move(route.wires), std::move(route.vias), routed});
            v.push_back(st);
            ++stats.candidates;
            return true;
        };
        for (int n : members) {
            zone.nets.push_back({n, {}, res.nets[n].connections});
            add(zone.nets.back(), n == target ? witness : states_[n]);
        }

        ConflictSatOptions sat;
        sat.max_decisions = 4096;
        sat.max_conflict_edges = 2048;
        bool committed_target = false;
        bool has_last_unsat = false;
        ConflictSatResult last_unsat;
        ConflictSatResult last_sol;
        bool has_last_sol = false;
        for (int trial = 0; trial < max_trials && !stop(); ++trial) {
            const auto solution = solve_conflict_zone(b_, raw_opt_, zone, sat);
            stats.decisions += solution.report.decisions;
            last_sol = solution;
            has_last_sol = true;
            if (stop()) break;
            if (solution.status == ConflictSatStatus::Sat) {
                // The adapter checks all copper at SES resolution and all pads of each zone net.
                // It changes the result only after both checks pass. Do not accept a partial model.
                const auto cert = certify_and_apply_conflict_solution(b_, raw_opt_, zone, solution, res, false);
                if (!cert.committed) {
                    ++stats.rejected;
                    break;
                }
                for (const auto& [n, id] : solution.assignment) {
                    if (n != target && id == 0) continue;
                    stamp_net(n, -1);
                    states_[n] = std::move(choices.at(n).at(id));
                    stamp_net(n, +1);
                }
                ++stats.commits;
                stats.gained += cert.objective_delta.routed_connections_delta;
                committed_target = true;
                break;
            }
            if (solution.status != ConflictSatStatus::Unsat || !solution.report.minimal_unsat_core_proved) break;
            ++stats.cores;
            last_unsat = solution;
            has_last_unsat = true;
            const auto& core = solution.minimal_unsat_core_net_ids;
            bool grew = false;
            for (auto& zn : zone.nets) {
                const int n = zn.net_id;
                if (stop() || zn.candidates.size() >= 4 || !std::binary_search(core.begin(), core.end(), n)) continue;
                // Two blockers can choose the same detour. Each search sees the latest
                // alternatives for the other nets. The solver keeps all earlier choices.
                const std::size_t mark = undo_.size();
                for (int other : members) {
                    if (other == n || (other != target && choices.at(other).size() == 1)) continue;
                    change_begin(cx, other);
                    states_[other] = choices.at(other).back();
                    stamp_net(other, +1);
                }
                NetState alt;
                if ((generate(n, bridge_box, false, alt) && add(zn, alt)) ||
                    (generate(n, box, false, alt) && add(zn, alt))) {
                    grew = true;
                } else {
                    for (int other : members) {
                        if (other == n || other == target) continue;
                        if (n == target && std::binary_search(core.begin(), core.end(), other)) continue;
                        change_begin(cx, other);
                        states_[other].conns.clear();
                    }
                    if (generate(n, box, false, alt) && add(zn, alt)) grew = true;
                }
                undo_to(cx, mark);
            }
            if (!grew) break;
        }
        if (committed_target) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] = ScopedUnroutedCore{};
        } else if (has_last_sol && last_sol.status == ConflictSatStatus::Sat) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                build_scoped_unsat_core_explanation_from_result(b_, raw_opt_, zone, last_sol, win_um);
        } else if (has_last_unsat) {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                build_scoped_unsat_core_explanation_from_result(b_, raw_opt_, zone, last_unsat, win_um);
        } else {
            conflict_repair_cores_[static_cast<std::size_t>(target)] =
                make_scoped_no_core_explanation(stop() ? "time_limit_reached" : "solver_budget_exceeded", win_um);
        }
    }
    stats.expansions = cx.expansions - start;
}

void GridRouter::attach_conflict_repair_explanations(RouteResult& res) {
    const WindowBoxUm board_window{center(0, 0).x, center(0, 0).y, center(nx_ - 1, ny_ - 1).x,
                                   center(nx_ - 1, ny_ - 1).y, nx_ > 0 && ny_ > 0};
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        const NetPlan& p = plans_[ni];
        if (!p.routable || res.nets[ni].connections_routed >= res.nets[ni].connections) continue;
        const int net = static_cast<int>(ni);
        const auto joined = joined_pads(net);
        const auto reasons = pad_reasons(net, joined);
        if (reasons.empty()) continue;
        std::vector<UnroutedExplain> out;
        out.reserve(reasons.size());
        for (const auto& [k, why] : reasons) {
            const Pad& pad = b_.pads[b_.nets[ni].pads[k]];
            const WindowBoxUm pad_window{pad.pos.x, pad.pos.y, pad.pos.x, pad.pos.y, true};
            UnroutedExplain e;
            e.pad = pad.ref + "-" + pad.pin;
            e.stage = why;
            e.where = pad.pos;
            if (p.terms[k].empty()) {
                e.kind = "no terminal";
                e.scoped_core = make_scoped_no_core_explanation("no_terminal_pad_access", pad_window);
            } else if (p.fanout) {
                e.kind = "plane fan-out";
                e.scoped_core = make_scoped_no_core_explanation("plane_fanout_only", pad_window);
            } else if (k < states_[ni].unreachable.size() && states_[ni].unreachable[k]) {
                e.kind = "static";
                std::vector<int> tree_nodes;
                for (std::size_t j = 0; j < p.terms.size(); ++j) {
                    if (joined[j]) {
                        for (int tn : p.terms[j]) tree_nodes.push_back(tn);
                    }
                }
                std::vector<BareBoardObstacle> obs;
                if (!p.terms[k].empty() && !tree_nodes.empty()) {
                    obs = explain_bare_board_obstacles(net, k, p.terms[k], tree_nodes);
                }
                e.scoped_core = make_bare_board_no_path_explanation(board_window, std::move(obs));
            } else if (ni < conflict_repair_cores_.size() && conflict_repair_cores_[ni].present) {
                e.kind = "blocked by other nets";
                e.scoped_core = conflict_repair_cores_[ni];
            } else {
                e.kind = "blocked by other nets";
                e.scoped_core = make_scoped_no_core_explanation("not_computed", pad_window);
            }
            out.push_back(std::move(e));
        }
        res.nets[ni].explain = std::move(out);
    }
}

void GridRouter::explain_scoped_window_core(int net,
                                            std::size_t pad_idx,
                                            const std::vector<int>& tree,
                                            const std::vector<int>& path,
                                            const std::vector<uint8_t>& narrow,
                                            UnroutedExplain& e,
                                            const std::vector<ContendedResource>& grid_cells) {
    // Reuse a proven minimal UNSAT core from conflict_repair_pass when available.
    if (static_cast<std::size_t>(net) < conflict_repair_cores_.size() &&
        conflict_repair_cores_[static_cast<std::size_t>(net)].has_core) {
        ScopedUnroutedCore reused = conflict_repair_cores_[static_cast<std::size_t>(net)];
        if (!grid_cells.empty()) {
            std::set<std::string> core_names(reused.core_nets.begin(), reused.core_nets.end());
            for (const auto& gc : grid_cells) {
                if (reused.contended.size() >= 64) break;
                if (core_names.size() >= 2 && gc.nets.size() < 2) continue;
                bool ok = !gc.nets.empty();
                for (const auto& nm : gc.nets) {
                    if (core_names.count(nm) == 0) {
                        ok = false;
                        break;
                    }
                }
                if (ok && std::find(reused.contended.begin(), reused.contended.end(), gc) == reused.contended.end()) {
                    reused.contended.push_back(gc);
                }
            }
        }
        e.scoped_core = std::move(reused);
        return;
    }

    auto cell_box_to_um = [&](const int bx[4]) -> WindowBoxUm {
        if (bx[2] < bx[0] || bx[3] < bx[1]) return {};
        const Vec2 p0 = center(bx[0], bx[1]);
        const Vec2 p1 = center(bx[2], bx[3]);
        return WindowBoxUm{p0.x, p0.y, p1.x, p1.y, true};
    };

    int wbox[4];
    empty_box(wbox);
    for (int n : path) {
        const int x = node_x(n), y = node_y(n);
        wbox[0] = std::min(wbox[0], x);
        wbox[1] = std::min(wbox[1], y);
        wbox[2] = std::max(wbox[2], x);
        wbox[3] = std::max(wbox[3], y);
    }
    const int pad = reach_cells_ + 14;
    if (wbox[2] >= 0) {
        wbox[0] = std::max(0, wbox[0] - pad);
        wbox[1] = std::max(0, wbox[1] - pad);
        wbox[2] = std::min(nx_ - 1, wbox[2] + pad);
        wbox[3] = std::min(ny_ - 1, wbox[3] + pad);
    }
    const WindowBoxUm win_um = cell_box_to_um(wbox);

    if (e.blockers.empty()) {
        e.scoped_core = make_scoped_no_core_explanation("no_contending_blockers", win_um, {}, grid_cells);
        return;
    }
    if (wbox[2] < 0 || 1LL * (wbox[2] - wbox[0] + 1) * (wbox[3] - wbox[1] + 1) * nl_ > kRegionMaxLayerCells) {
        e.scoped_core = make_scoped_no_core_explanation("window_cell_limit_exceeded", win_um, {}, grid_cells);
        return;
    }

    constexpr std::size_t kExplainMaxMembers = 12;
    constexpr std::size_t kExplainMaxCands = 3;
    constexpr int kExplainMaxTrials = 4;
    constexpr long long kExplainCoreWork = 40'000;
    constexpr long long kExplainSingleCap = 8'000;

    // Resolve blocker net IDs in deterministic board order.
    std::vector<int> members{net};
    for (const auto& blk : e.blockers) {
        for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
            if (static_cast<int>(ni) == net) continue;
            if (b_.nets[ni].name == blk.net && !states_[ni].conns.empty()) {
                if (std::find(members.begin(), members.end(), static_cast<int>(ni)) == members.end()) {
                    members.push_back(static_cast<int>(ni));
                }
                break;
            }
        }
        if (members.size() >= kExplainMaxMembers) break;
    }
    if (members.size() < 2) {
        e.scoped_core = make_scoped_no_core_explanation("immovable_blocker", win_um, {}, grid_cells);
        return;
    }

    Ctx& cx = ctx_[0];
    // Include other nearby routed nets whose copper enters wbox so multi-net bottlenecks
    // (e.g. 3 nets sharing 2 tracks) are captured even when path 0 only hits one of them.
    for (std::size_t ni = 0; ni < states_.size() && members.size() < kExplainMaxMembers; ++ni) {
        const int oi = static_cast<int>(ni);
        if (oi == net || states_[ni].conns.empty()) continue;
        if (touches(cx, oi, wbox) && std::find(members.begin(), members.end(), oi) == members.end()) {
            members.push_back(oi);
        }
    }

    // Build initial ConflictZone: candidate 0 for target is the witness connection `path`;
    // candidate 0 for every other member is its current routed copper.
    ConflictZone zone;
    std::map<int, std::vector<NetState>> choices;
    auto add_choice = [&](ConflictZoneNet& zn, const NetState& st, int routed_val) -> bool {
        auto& v = choices[zn.net_id];
        if (v.size() >= kExplainMaxCands) return false;
        for (const auto& existing : v) {
            if (existing.conns == st.conns) return false;
        }
        NetRoute route;
        // The path of the open pad ends on the tree of its net, and the tree is not in this state.
        export_copper(zn.net_id, st, route, /*trim=*/zn.net_id != net);
        if (route.wires.empty() && route.vias.empty()) return false;
        zn.candidates.push_back(
            CandidateRoute{static_cast<int>(v.size()), std::move(route.wires), std::move(route.vias), routed_val});
        v.push_back(st);
        return true;
    };

    NetState witness_st;
    witness_st.connections = 1;
    witness_st.routed = 1;
    {
        Conn wc{path, narrow, {}};
        if (partial_vias_active_ && cx.last_path_vias.size() == path.size()) wc.via_padstacks = cx.last_path_vias;
        witness_st.conns.push_back(std::move(wc));
    }
    for (int m : members) {
        if (m == net) {
            zone.nets.push_back(ConflictZoneNet{m, {}, 1});
            if (!add_choice(zone.nets.back(), witness_st, 1)) {
                e.scoped_core = make_scoped_no_core_explanation("window_candidate_cap_exceeded", win_um, {}, grid_cells);
                return;
            }
        } else {
            const int req = std::max(1, states_[static_cast<std::size_t>(m)].routed);
            zone.nets.push_back(ConflictZoneNet{m, {}, req});
            add_choice(zone.nets.back(), states_[static_cast<std::size_t>(m)], req);
        }
    }

    const long long core_end = cx.expansions + kExplainCoreWork;
    auto stop = [&]() { return cx.expansions >= core_end || out_of_time() || live_stop_requested(); };

    // Save search mode and undo stack; target `net` is unstamped on entry and must remain
    // unstamped with identical states_ and maps on exit.
    SearchModeGuard guard(hard_, exact_hard_, pres_, penalised_, want_clean_, cx.forbid_on, cx.exp_limit, cx.no_heur,
                          cx.search_weight, via_cost_, cx.clipped, cx.clip_failed);
    const std::size_t mark = undo_.size();

    auto bar_nodes_in_box = [&](const std::vector<int>& nodes, const std::unordered_set<int>& keep_unbarred) {
        begin_forbid(cx);
        int barred = 0;
        for (int nd : nodes) {
            if (keep_unbarred.count(nd) > 0) continue;
            const int x = node_x(nd), y = node_y(nd);
            if (!node_in_box(x, y, wbox)) continue;
            const std::size_t ni = static_cast<std::size_t>(nd);
            if (cx.forbid.get_idx(ni) != cx.forbid_gen) {
                cx.forbid.mut_idx(ni) = cx.forbid_gen;
                ++barred;
            }
        }
        if (barred > 0) {
            cx.forbid_any = true;
            ++cx.forbid_bars;
            return true;
        }
        cx.forbid_on = false;
        return false;
    };

    ConflictSatOptions sat;
    sat.max_decisions = 4096;
    sat.max_conflict_edges = 2048;
    sat.allow_partial = false;
    sat.optimize_objective = false;
    sat.extract_unsat_core = true;

    bool has_last_unsat = false;
    ConflictSatResult last_unsat;
    ConflictSatResult last_sol;
    bool has_last_sol = false;

    for (int trial = 0; trial < kExplainMaxTrials; ++trial) {
        const ConflictSatResult sol = solve_conflict_zone(b_, raw_opt_, zone, sat);
        last_sol = sol;
        has_last_sol = true;
        if (sol.status != ConflictSatStatus::Unsat || !sol.report.minimal_unsat_core_proved) break;
        last_unsat = sol;
        has_last_unsat = true;
        if (stop()) break;

        const auto& core_ids = sol.minimal_unsat_core_net_ids;
        bool grew = false;
        for (auto& zn : zone.nets) {
            const int m = zn.net_id;
            if (stop() || zn.candidates.size() >= kExplainMaxCands ||
                !std::binary_search(core_ids.begin(), core_ids.end(), m)) {
                continue;
            }

            if (m == net) {
                // Restore net's terminal/target/neck flags in case an earlier blocker detour cleared them.
                clear_flag(cx, cx.marked_terms, kFlagTerm);
                clear_flag(cx, cx.marked_targets, kFlagTarget);
                clear_own_sites(cx);
                clear_flag(cx, cx.marked_necks, kFlagNeck);
                for (const auto& tvec : plans_[static_cast<std::size_t>(net)].terms)
                    for (int t : tvec) set_flag(cx, cx.marked_terms, t, kFlagTerm);
                if (plans_[static_cast<std::size_t>(net)].has_neck) mark_neck_zone(cx, net);
                for (int t : tree) set_flag(cx, cx.marked_targets, t, kFlagTarget);
                // Search an alternate path for `net` barring non-terminal vertices of earlier candidates.
                std::unordered_set<int> keep_unbarred;
                for (int t : plans_[static_cast<std::size_t>(net)].terms[pad_idx]) keep_unbarred.insert(t);
                for (int t : tree) keep_unbarred.insert(t);
                std::vector<int> prev_nodes;
                for (const auto& st_prev : choices[net]) {
                    for (const auto& c : st_prev.conns) {
                        prev_nodes.insert(prev_nodes.end(), c.nodes.begin(), c.nodes.end());
                    }
                }
                const bool barred = bar_nodes_in_box(prev_nodes, keep_unbarred);
                if (!barred) continue;
                hard_ = false;
                exact_hard_ = false;
                pres_ = kPenalisedPres;
                penalised_ = true;
                want_clean_ = true;
                cx.clipped = false;
                const long long cap = std::min(kExplainSingleCap, std::max(1LL, core_end - cx.expansions));
                cx.exp_limit = cap;
                cx.conflict_end = cx.expansions + cap;
                std::vector<int> alt_path;
                const bool ok = route_connection(cx, net, plans_[static_cast<std::size_t>(net)].terms[pad_idx], tree,
                                                 alt_path);
                cx.conflict_end = 0;
                cx.exp_limit = 0;
                cx.forbid_on = false;
                if (ok && !alt_path.empty()) {
                    std::vector<uint8_t> alt_nar(alt_path.size(), 0);
                    if (plans_[static_cast<std::size_t>(net)].has_neck) {
                        for (std::size_t i = 0; i < alt_path.size(); ++i) {
                            alt_nar[i] = in_neck(cx, alt_path[i]) ? 1 : 0;
                        }
                    }
                    NetState alt_st;
                    alt_st.connections = 1;
                    alt_st.routed = 1;
                    Conn ac{std::move(alt_path), std::move(alt_nar), {}};
                    if (partial_vias_active_ && cx.last_path_vias.size() == ac.nodes.size()) {
                        ac.via_padstacks = cx.last_path_vias;
                    }
                    alt_st.conns.push_back(std::move(ac));
                    if (add_choice(zn, alt_st, 1)) grew = true;
                }
            } else {
                // Search an alternate detour for blocker `m` inside `wbox` while target's latest
                // witness candidate is temporarily stamped.
                const std::size_t um = undo_.size();
                NetState saved_target = states_[static_cast<std::size_t>(net)];
                states_[static_cast<std::size_t>(net)] = choices[net].back();
                stamp_net(net, +1);

                NetState& mst = states_[static_cast<std::size_t>(m)];
                const auto before_comp = pad_components(m, mst);
                const int before_routed = mst.routed;
                std::vector<Conn> kept;
                local_rip_conns(m, mst, wbox, kept);

                std::unordered_set<int> keep_unbarred;
                for (const auto& tvec : plans_[static_cast<std::size_t>(m)].terms)
                    for (int t : tvec) keep_unbarred.insert(t);
                for (const auto& c : kept)
                    for (int kn : c.nodes) keep_unbarred.insert(kn);
                std::vector<int> prev_nodes;
                for (const auto& st_prev : choices[m]) {
                    for (const auto& c : st_prev.conns) {
                        prev_nodes.insert(prev_nodes.end(), c.nodes.begin(), c.nodes.end());
                    }
                }

                stamp_net(m, -1);
                NetState saved_m = mst;
                const long long cap = std::min(kExplainSingleCap, std::max(1LL, core_end - cx.expansions));
                // First try clean detour around target, then penalised detour barring previous lane.
                bool added_m = false;
                for (int mode = 0; mode < 2 && !added_m && !stop(); ++mode) {
                    mst = saved_m;
                    const bool share = (mode == 1);
                    if (share) {
                        bar_nodes_in_box(prev_nodes, keep_unbarred);
                        pres_ = kPenalisedPres;
                    } else {
                        cx.forbid_on = false;
                        pres_ = 0.0f;
                    }
                    int merges = 0;
                    cx.conflict_end = cx.expansions + cap;
                    const bool ok = reconnect_multi_tree(cx, m, kept, before_comp, before_routed,
                                                         /*connect_open=*/false, cap, share,
                                                         /*exact_hard_mode=*/!share, wbox, merges);
                    cx.conflict_end = 0;
                    cx.forbid_on = false;
                    if (ok && mst.routed >= before_routed) {
                        if (add_choice(zn, mst, std::max(1, mst.routed))) {
                            added_m = true;
                            grew = true;
                        }
                    }
                }
                mst = std::move(saved_m);
                stamp_net(m, +1);

                // Unstamp temporary target witness and restore target's original state.
                stamp_net(net, -1);
                states_[static_cast<std::size_t>(net)] = std::move(saved_target);
                net_box_[static_cast<std::size_t>(net)] = box_of(net);
                undo_to(cx, um);
            }
        }
        if (!grew) break;
    }

    undo_to(cx, mark);
    cx.conflict_end = 0;
    cx.exp_limit = 0;
    cx.forbid_on = false;

    if (has_last_sol && last_sol.status == ConflictSatStatus::Sat) {
        e.scoped_core =
            build_scoped_unsat_core_explanation_from_result(b_, raw_opt_, zone, last_sol, win_um, grid_cells);
    } else if (has_last_unsat) {
        e.scoped_core =
            build_scoped_unsat_core_explanation_from_result(b_, raw_opt_, zone, last_unsat, win_um, grid_cells);
    } else {
        e.scoped_core = make_scoped_no_core_explanation(
            out_of_time() ? "time_limit_reached" : "solver_budget_exceeded", win_um, {}, grid_cells);
    }
}

namespace {

bool shape_matches_cutout(const Shape& a, const Shape& b) {
    if (a.kind != b.kind) return false;
    const Box ba = a.bbox();
    const Box bb = b.bbox();
    if (std::fabs(ba.x0 - bb.x0) > 1e-3 || std::fabs(ba.y0 - bb.y0) > 1e-3 ||
        std::fabs(ba.x1 - bb.x1) > 1e-3 || std::fabs(ba.y1 - bb.y1) > 1e-3) {
        return false;
    }
    if (a.kind == Shape::Kind::Circle) {
        return std::fabs(a.r - b.r) <= 1e-3 && norm(a.a - b.a) <= 1e-3;
    }
    if (a.kind == Shape::Kind::Capsule) {
        return std::fabs(a.r - b.r) <= 1e-3 &&
               ((norm(a.a - b.a) <= 1e-3 && norm(a.b - b.b) <= 1e-3) ||
                (norm(a.a - b.b) <= 1e-3 && norm(a.b - b.a) <= 1e-3));
    }
    if (a.pts.size() != b.pts.size()) return false;
    for (std::size_t i = 0; i < a.pts.size(); ++i) {
        if (norm(a.pts[i] - b.pts[i]) > 1e-3) return false;
    }
    return true;
}

Vec2 shape_center(const Shape& s) {
    if (s.kind == Shape::Kind::Circle) return s.a;
    if (s.kind == Shape::Kind::Capsule) return (s.a + s.b) * 0.5;
    const Box bb = s.bbox();
    if (bb.empty()) return {0.0, 0.0};
    return {(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
}

}  // namespace

void GridRouter::ensure_bare_obstacle_table() {
    if (bare_obs_table_.built) return;
    BareObstacleTable& tbl = bare_obs_table_;
    tbl.built = true;
    tbl.objects.clear();
    tbl.item_to_obj.assign(items_.size(), -1);
    tbl.boundary_holes = detail::classify_boundary_holes(b_);

    auto add_obj = [&](BareLogicalObstacle obj) -> int {
        const int id = static_cast<int>(tbl.objects.size());
        tbl.objects.push_back(std::move(obj));
        return id;
    };

    // Rule and board-wide logical objects.
    {
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::BoardEdge;
        o.id = "board_edge";
        o.detail = "outline_clearance";
        tbl.board_edge_obj = add_obj(std::move(o));
    }
    {
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::ViaRule;
        o.id = "no_via_padstack";
        o.detail = "no_via_padstack";
        tbl.no_via_padstack_obj = add_obj(std::move(o));
    }
    {
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::ViaRule;
        o.id = "vias_forbidden";
        o.detail = "vias_forbidden";
        tbl.vias_forbidden_obj = add_obj(std::move(o));
    }
    {
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::ViaRule;
        o.id = "via_in_pad_rule";
        o.detail = b_.forbid_via_in_pad ? "forbid_via_in_pad" : "through_hole_pad";
        tbl.via_in_pad_obj = add_obj(std::move(o));
    }
    {
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::ViaRule;
        o.id = "via_span_rule";
        o.detail = "via_span_rule";
        tbl.via_span_obj = add_obj(std::move(o));
    }
    {
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::ViaRule;
        o.id = "via_dru_rule";
        o.detail = "via_dru_rule";
        tbl.via_dru_obj = add_obj(std::move(o));
    }
    tbl.power_layer_obj.resize(static_cast<std::size_t>(nl_), -1);
    tbl.net_layer_obj.resize(static_cast<std::size_t>(nl_), -1);
    tbl.dru_layer_obj.resize(static_cast<std::size_t>(nl_), -1);
    for (int l = 0; l < nl_; ++l) {
        const std::string& lname = b_.layers[static_cast<std::size_t>(l)].name;
        {
            BareLogicalObstacle o;
            o.kind = BareLogicalObstacle::Kind::LayerLimit;
            o.id = "no_track_layer:" + lname;
            o.layer = l;
            o.detail = "no_track_layer";
            tbl.power_layer_obj[static_cast<std::size_t>(l)] = add_obj(std::move(o));
        }
        {
            BareLogicalObstacle o;
            o.kind = BareLogicalObstacle::Kind::LayerLimit;
            o.id = "net_layer_limit:" + lname;
            o.layer = l;
            o.detail = "net_layers";
            tbl.net_layer_obj[static_cast<std::size_t>(l)] = add_obj(std::move(o));
        }
        {
            BareLogicalObstacle o;
            o.kind = BareLogicalObstacle::Kind::LayerLimit;
            o.id = "dru_layer_rule:" + lname;
            o.layer = l;
            o.detail = "dru_disallow";
            tbl.dru_layer_obj[static_cast<std::size_t>(l)] = add_obj(std::move(o));
        }
    }

    // Cutouts: b_.cutouts followed by inner boundary hole loops.
    for (std::size_t ci = 0; ci < b_.cutouts.size(); ++ci) {
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::Hole;
        o.id = "cutout#" + std::to_string(ci);
        o.pos = shape_center(b_.cutouts[ci]);
        o.has_pos = true;
        o.detail = "cutout";
        tbl.cutout_obj_ids.push_back(add_obj(std::move(o)));
    }
    for (std::size_t bi = 0; bi < b_.boundaries.size(); ++bi) {
        if (bi < tbl.boundary_holes.size() && tbl.boundary_holes[bi] != 0) {
            Box bb;
            for (const Vec2& p : b_.boundaries[bi]) bb.add(p);
            BareLogicalObstacle o;
            o.kind = BareLogicalObstacle::Kind::Hole;
            o.id = "cutout#" + std::to_string(tbl.cutout_obj_ids.size());
            if (!bb.empty()) {
                o.pos = {(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
                o.has_pos = true;
            }
            o.detail = "cutout";
            tbl.cutout_obj_ids.push_back(add_obj(std::move(o)));
        }
    }

    // Helper: find nearest physical pad within 5 um (for pad_clearances / escape stubs).
    auto find_matching_pad = [&](Vec2 pos, int net_id, bool require_same_net) -> int {
        int best = -1;
        double best_d = 5.0;
        for (std::size_t pi = 0; pi < b_.pads.size(); ++pi) {
            const Pad& pad = b_.pads[pi];
            if (require_same_net && net_id >= 0 && pad.net != net_id) continue;
            const double d = norm(pad.pos - pos);
            if (d <= best_d) {
                best_d = d;
                best = static_cast<int>(pi);
            }
        }
        return best;
    };

    std::vector<int> pad_to_obj(b_.pads.size(), -1);
    auto get_pad_obj = [&](int pad_idx) -> int {
        if (pad_idx < 0 || static_cast<std::size_t>(pad_idx) >= b_.pads.size()) return -1;
        int& slot = pad_to_obj[static_cast<std::size_t>(pad_idx)];
        if (slot >= 0) return slot;
        const Pad& pad = b_.pads[static_cast<std::size_t>(pad_idx)];
        BareLogicalObstacle o;
        o.kind = BareLogicalObstacle::Kind::Pad;
        o.id = pad.ref.empty() ? ("pad#" + std::to_string(pad_idx)) : (pad.ref + "-" + pad.pin);
        o.ref = pad.ref;
        o.net = pad.net;
        o.pos = pad.pos;
        o.has_pos = true;
        o.pad_index = pad_idx;
        int sole_layer = -2;
        for (const auto& cs : pad.copper) {
            if (cs.layer < 0) {
                sole_layer = -1;
                break;
            }
            if (sole_layer == -2) sole_layer = cs.layer;
            else if (sole_layer != cs.layer) {
                sole_layer = -1;
                break;
            }
        }
        o.layer = (sole_layer == -2) ? -1 : sole_layer;
        o.detail = (o.layer < 0) ? "through_hole" : "smd";
        slot = add_obj(std::move(o));
        return slot;
    };

    std::map<int, int> pad_hole_obj;
    std::map<int, int> pad_clearance_cu_obj;
    std::map<std::pair<std::int64_t, std::int64_t>, int> via_hole_obj;
    std::map<int, int> keepout_obj;
    int fixed_seq = 0;

    for (std::size_t i = 0; i < items_.size(); ++i) {
        const StaticItem& it = items_[i];
        int oid = -1;
        switch (it.kind) {
            case StaticItem::Kind::Pad: {
                if (it.pad_hole) {
                    const int key = it.pad_clearance_index >= 0 ? it.pad_clearance_index : -static_cast<int>(i) - 1;
                    auto fit = pad_hole_obj.find(key);
                    if (fit != pad_hole_obj.end()) {
                        oid = fit->second;
                    } else {
                        const Vec2 cen = shape_center(it.shape);
                        const int mp = find_matching_pad(cen, it.net, false);
                        BareLogicalObstacle o;
                        o.kind = BareLogicalObstacle::Kind::Hole;
                        if (mp >= 0) {
                            const Pad& pad = b_.pads[static_cast<std::size_t>(mp)];
                            o.id = "pad_hole:" + pad.ref + "-" + pad.pin;
                            o.ref = pad.ref;
                            o.pad_index = mp;
                        } else {
                            o.id = "pad_hole#" +
                                   std::to_string(it.pad_clearance_index >= 0 ? it.pad_clearance_index
                                                                              : static_cast<int>(i));
                        }
                        o.net = it.net;
                        o.layer = -1;
                        o.pos = cen;
                        o.has_pos = true;
                        o.detail = "pad_hole";
                        oid = add_obj(std::move(o));
                        pad_hole_obj[key] = oid;
                    }
                } else if (it.pad_index >= 0) {
                    oid = get_pad_obj(it.pad_index);
                } else {
                    const Vec2 cen = shape_center(it.shape);
                    const int mp = find_matching_pad(cen, it.net, true);
                    if (mp >= 0) {
                        oid = get_pad_obj(mp);
                    } else {
                        const int key = it.pad_clearance_index >= 0 ? it.pad_clearance_index : -static_cast<int>(i) - 1;
                        auto fit = pad_clearance_cu_obj.find(key);
                        if (fit != pad_clearance_cu_obj.end()) {
                            oid = fit->second;
                        } else {
                            BareLogicalObstacle o;
                            o.kind = BareLogicalObstacle::Kind::Pad;
                            o.id = "pad_clearance#" +
                                   std::to_string(it.pad_clearance_index >= 0 ? it.pad_clearance_index
                                                                              : static_cast<int>(i));
                            o.net = it.net;
                            o.layer = it.layer;
                            o.pos = cen;
                            o.has_pos = true;
                            o.detail = "pad_clearance";
                            oid = add_obj(std::move(o));
                            pad_clearance_cu_obj[key] = oid;
                        }
                    }
                }
                break;
            }
            case StaticItem::Kind::Edge: {
                if (it.is_cutout && it.cutout_index >= 0 &&
                    static_cast<std::size_t>(it.cutout_index) < tbl.cutout_obj_ids.size()) {
                    oid = tbl.cutout_obj_ids[static_cast<std::size_t>(it.cutout_index)];
                } else {
                    oid = tbl.board_edge_obj;
                }
                break;
            }
            case StaticItem::Kind::Keepout:
            case StaticItem::Kind::WireKeepout:
            case StaticItem::Kind::ViaKeepout:
            case StaticItem::Kind::MaskKeepout: {
                if (it.kind == StaticItem::Kind::Keepout && it.layer < 0) {
                    for (std::size_t ci = 0; ci < b_.cutouts.size(); ++ci) {
                        if (shape_matches_cutout(it.shape, b_.cutouts[ci])) {
                            oid = tbl.cutout_obj_ids[ci];
                            break;
                        }
                    }
                }
                if (oid < 0) {
                    const int kkey = it.keepout_index >= 0 ? it.keepout_index : -static_cast<int>(i) - 1;
                    auto fit = keepout_obj.find(kkey);
                    if (fit != keepout_obj.end()) {
                        oid = fit->second;
                    } else {
                        BareLogicalObstacle o;
                        if (it.is_hole) {
                            o.kind = BareLogicalObstacle::Kind::Hole;
                            o.detail = "npth_hole";
                            o.id = "npth_hole#" +
                                   std::to_string(it.keepout_index >= 0 ? it.keepout_index : static_cast<int>(i));
                        } else {
                            o.kind = BareLogicalObstacle::Kind::Keepout;
                            o.detail = it.kind == StaticItem::Kind::ViaKeepout    ? "via_keepout"
                                       : it.kind == StaticItem::Kind::WireKeepout ? "wire_keepout"
                                       : it.kind == StaticItem::Kind::MaskKeepout ? "mask_keepout"
                                                                                  : "keepout";
                            o.id = !it.name.empty()
                                       ? it.name
                                       : (o.detail + "#" +
                                          std::to_string(it.keepout_index >= 0 ? it.keepout_index
                                                                               : static_cast<int>(i)));
                        }
                        o.net = it.net;
                        o.layer = it.layer;
                        o.pos = shape_center(it.shape);
                        o.has_pos = true;
                        oid = add_obj(std::move(o));
                        keepout_obj[kkey] = oid;
                    }
                }
                break;
            }
            case StaticItem::Kind::FixedCopper: {
                if (it.drill > 0.0) {
                    const std::pair<std::int64_t, std::int64_t> qpos{
                        static_cast<std::int64_t>(std::llround(it.shape.a.x * 1000.0)),
                        static_cast<std::int64_t>(std::llround(it.shape.a.y * 1000.0))};
                    auto fit = via_hole_obj.find(qpos);
                    if (fit != via_hole_obj.end()) {
                        oid = fit->second;
                    } else {
                        BareLogicalObstacle o;
                        o.kind = BareLogicalObstacle::Kind::Hole;
                        o.id = "via_hole#" + std::to_string(via_hole_obj.size());
                        o.net = it.net;
                        o.layer = -1;
                        o.pos = it.shape.a;
                        o.has_pos = true;
                        o.detail = "via_drill";
                        oid = add_obj(std::move(o));
                        via_hole_obj[qpos] = oid;
                    }
                } else if (it.keepout_index >= 0) {
                    auto fit = keepout_obj.find(it.keepout_index);
                    if (fit != keepout_obj.end()) {
                        oid = fit->second;
                    } else {
                        BareLogicalObstacle o;
                        o.kind = BareLogicalObstacle::Kind::Keepout;
                        o.id = !it.name.empty() ? it.name : ("copper_graphic#" + std::to_string(it.keepout_index));
                        o.net = it.net;
                        o.layer = it.layer;
                        o.pos = shape_center(it.shape);
                        o.has_pos = true;
                        o.detail = "copper_graphic";
                        oid = add_obj(std::move(o));
                        keepout_obj[it.keepout_index] = oid;
                    }
                } else {
                    // Pre-planned pad escape stub or fixed wire/via: map back to its originating pad if possible.
                    int mp = -1;
                    if (it.shape.kind == Shape::Kind::Capsule) {
                        mp = find_matching_pad(it.shape.a, it.net, true);
                        if (mp < 0) mp = find_matching_pad(it.shape.b, it.net, true);
                    } else {
                        mp = find_matching_pad(shape_center(it.shape), it.net, true);
                    }
                    if (mp >= 0) {
                        oid = get_pad_obj(mp);
                    } else {
                        BareLogicalObstacle o;
                        o.kind = BareLogicalObstacle::Kind::Pad;
                        o.id = "fixed_copper#" + std::to_string(fixed_seq++);
                        o.net = it.net;
                        o.layer = it.layer;
                        o.pos = shape_center(it.shape);
                        o.has_pos = true;
                        o.detail = "fixed_copper";
                        oid = add_obj(std::move(o));
                    }
                }
                break;
            }
        }
        tbl.item_to_obj[i] = oid;
    }
}

std::vector<BareBoardObstacle> GridRouter::explain_bare_board_obstacles(int net,
                                                                        std::size_t pad_idx,
                                                                        const std::vector<int>& pad_terms,
                                                                        const std::vector<int>& tree) {
    std::vector<BareBoardObstacle> out;
    if (net < 0 || static_cast<std::size_t>(net) >= b_.nets.size() || pad_terms.empty() || tree.empty()) {
        return out;
    }
    ensure_bare_obstacle_table();
    const BareObstacleTable& tbl = bare_obs_table_;
    const NetPlan& p = plans_[static_cast<std::size_t>(net)];
    const Net& bn = b_.nets[static_cast<std::size_t>(net)];
    const Ctx& cx = ctx_[0];
    const uint32_t u_net = static_cast<uint32_t>(net);
    const int layer_stride = static_cast<int>(layer_cells_);
    const int step_n[8] = {1, 1 + nx_, nx_, -1 + nx_, -1, -1 - nx_, -nx_, 1 - nx_};
    const float step_len[8] = {1.0f, 1.41421356f, 1.0f, 1.41421356f, 1.0f, 1.41421356f, 1.0f, 1.41421356f};
    const float via_step_cost = 4.0f;

    // Fast lookup sets for terminal nodes of `net` and goal/source sets.
    std::unordered_set<int> net_term_set;
    for (const auto& tvec : p.terms) {
        for (int tn : tvec) net_term_set.insert(tn);
    }

    auto in_neck_pos = [&](Vec2 pos) -> bool {
        if (!p.has_neck || opt_.neckdown_um <= 0.0) return false;
        for (int pi : bn.pads) {
            if (norm(pos - b_.pads[static_cast<std::size_t>(pi)].pos) <= opt_.neckdown_um + 1e-6) return true;
        }
        return false;
    };

    // True iff `pos` is inside an outer board outline loop (allowing cutout interiors, never outside the PCB).
    auto inside_outer_boundary = [&](Vec2 pos) -> bool {
        if (b_.boundaries.empty()) return true;
        for (std::size_t bi = 0; bi < b_.boundaries.size(); ++bi) {
            if (bi < tbl.boundary_holes.size() && tbl.boundary_holes[bi] != 0) continue;
            if (point_in_polygon(pos, b_.boundaries[bi])) return true;
        }
        return false;
    };

    auto cutout_obj_at = [&](Vec2 pos) -> int {
        for (std::size_t ci = 0; ci < b_.cutouts.size(); ++ci) {
            if (point_in_shape(pos, b_.cutouts[ci])) return tbl.cutout_obj_ids[ci];
        }
        std::size_t hi = b_.cutouts.size();
        for (std::size_t bi = 0; bi < b_.boundaries.size(); ++bi) {
            if (bi < tbl.boundary_holes.size() && tbl.boundary_holes[bi] != 0) {
                if (point_in_polygon(pos, b_.boundaries[bi]) && hi < tbl.cutout_obj_ids.size()) {
                    return tbl.cutout_obj_ids[hi];
                }
                ++hi;
            }
        }
        return -1;
    };

    detail::QueryScratch qs;
    auto push_unique = [](std::vector<int>& v, int id) {
        if (id < 0) return;
        for (int x : v) {
            if (x == id) return;
        }
        v.push_back(id);
    };

    // Query static blockers of planar step (l, x, y) -> (l, xx, yy) in direction d.
    // Returns false if the move leaves the grid or outer board perimeter.
    auto planar_blockers = [&](int n, int l, int x, int y, int d, std::vector<int>& blockers) -> bool {
        blockers.clear();
        const int xx = x + kDx[d];
        const int yy = y + kDy[d];
        if (xx < 0 || xx >= nx_ || yy < 0 || yy >= ny_) return false;
        const Vec2 a = center(x, y);
        const Vec2 b = center(xx, yy);
        if (!inside_outer_boundary(b)) return false;

        const bool layer_no_track = (l < 32 && (cx.no_track_layers & (1u << l)) != 0);
        const bool layer_disallowed = policy_.net_layers_active && !policy_.is_layer_allowed(net, l);
        if (layer_no_track) push_unique(blockers, tbl.power_layer_obj[static_cast<std::size_t>(l)]);
        if (layer_disallowed) push_unique(blockers, tbl.net_layer_obj[static_cast<std::size_t>(l)]);

        const int nb = n + step_n[d];
        const bool term_n = net_term_set.count(n) > 0;
        const bool term_nb = net_term_set.count(nb) > 0;
        const bool narrow = p.has_neck && (in_neck_pos(a) || in_neck_pos(b));
        const double w = narrow ? w_def_ : net_layer_width(net, l, false);
        const DiskSpans& disk = disk_of(narrow ? p.neck_disk : p.track_disk);

        // Fast O(1) free check matching GridRouter::search when no layer limit applies.
        bool router_allows = false;
        if (!layer_no_track && !layer_disallowed) {
            if (disk.single && !policy_.dru_active && !policy_.keep_away_hard_active) {
                if (term_nb || cell_track_ok(static_cell_[static_cast<std::size_t>(nb)], u_net)) {
                    if (!(term_n || term_nb) &&
                        !((static_cell_[static_cast<std::size_t>(n)] | static_cell_[static_cast<std::size_t>(nb)]) &
                          kStaticNear)) {
                        router_allows = true;
                    } else if (term_n || term_nb) {
                        router_allows = exact_ok_ro(qs, net, l, a, b, w);
                    } else {
                        router_allows = edge_ok_ro(qs, net, n, d);
                    }
                }
            } else {
                const bool cell_ok = term_nb || (disk.single
                                                     ? cell_track_ok(static_cell_[static_cast<std::size_t>(nb)], u_net)
                                                     : static_and_wire_ok(net, l, xx, yy, disk));
                if (cell_ok && exact_ok_ro(qs, net, l, a, b, w)) router_allows = true;
            }
        }
        if (router_allows) return true;

        // Collect all static objects blocking this step.
        const int ca = cutout_obj_at(a);
        const int cb = cutout_obj_at(b);
        if (ca >= 0) push_unique(blockers, ca);
        if (cb >= 0) push_unique(blockers, cb);

        const double base_reach =
            std::max({p.c + sx_, opt_.edge_clearance_um, c_def_ + sx_, max_item_clearance_}) + w / 2.0 + 2.0 * g_;
        double reach = base_reach;
        if (policy_.keep_away_hard_active || policy_.dru_active) {
            const double extra = std::max(
                policy_.net_has_hard_keep_away(net) ? policy_.net_max_hard_ka[static_cast<std::size_t>(net)] : 0.0,
                policy_.global_max_dru_clearance);
            reach = std::max(reach, extra + opt_.clearance_margin_um + w / 2.0 + 2.0 * g_);
        }
        const double seg_x0 = std::min(a.x, b.x), seg_x1 = std::max(a.x, b.x);
        const double seg_y0 = std::min(a.y, b.y), seg_y1 = std::max(a.y, b.y);
        const Box qq{seg_x0 - reach, seg_y0 - reach, seg_x1 + reach, seg_y1 + reach};

        auto scan_items = [&](double pad_extra) {
            index_.query(qq.inflated(pad_extra), qs, [&](int i) {
                const StaticItem& it = items_[static_cast<std::size_t>(i)];
                if (it.layer >= 0 && it.layer != l) return;
                if (it.kind == StaticItem::Kind::ViaKeepout) return;
                if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
                     it.kind == StaticItem::Kind::MaskKeepout) &&
                    it.net == net) {
                    return;
                }
                double need = it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w / 2.0
                              : it.kind == StaticItem::Kind::MaskKeepout ? it.clearance + w / 2.0
                              : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout)
                                    ? std::max(p.c + sx_, c_def_ + sx_) + w / 2.0
                                    : std::max({p.c + sx_, c_def_ + sx_, it.clearance}) + w / 2.0;
                if ((policy_.keep_away_hard_active || policy_.dru_active) &&
                    (it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper)) {
                    const double bc = std::max(p.c + sx_, it.clearance);
                    need = std::max(need,
                                    policy_.effective_pair_clearance(net, it.net, l, a, b, bc,
                                                                     opt_.clearance_margin_um) +
                                        w / 2.0);
                }
                const double test_need = need + pad_extra;
                const Box& ib = index_.box(i);
                if (ib.x1 < seg_x0 - test_need || ib.x0 > seg_x1 + test_need || ib.y1 < seg_y0 - test_need ||
                    ib.y0 > seg_y1 + test_need) {
                    return;
                }
                if (segment_closer_than(a, b, it.shape, test_need - 1e-6)) {
                    push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                }
            });
        };

        scan_items(0.0);
        // If router rejected via conservative disk padding (!single) while exact segment was clear,
        // widen by the grid quantization of the padded disk to name the actual nearby obstacle(s).
        if (blockers.empty() && !disk.single) {
            scan_items(static_cast<double>(disk.reach) * g_ + 1.0);
        }
        if (blockers.empty() && policy_.dru_active &&
            !policy_.check_dru_segment(net, l, a, b, w, opt_.clearance_margin_um)) {
            push_unique(blockers, tbl.dru_layer_obj[static_cast<std::size_t>(l)]);
        }
        if (blockers.empty() && !b_.boundaries.empty() && (!b_.inside_outline(a) || !b_.inside_outline(b))) {
            push_unique(blockers, tbl.board_edge_obj);
        }
        // Fallback safety: if static_cell_ rejected due to boundary rounding, widen slightly.
        if (blockers.empty()) {
            scan_items(g_ + 1.0);
        }
        return true;
    };

    // Query static blockers of a via transition (l1, x, y) -> (l2, x, y).
    auto via_blockers = [&](int l1, int l2, int x, int y, std::vector<int>& blockers) -> bool {
        blockers.clear();
        if (l1 == l2) return false;
        const Vec2 pos = center(x, y);
        if (!inside_outer_boundary(pos)) return false;

        const bool l1_disallowed = policy_.net_layers_active && !policy_.is_layer_allowed(net, l1);
        const bool l2_disallowed = policy_.net_layers_active && !policy_.is_layer_allowed(net, l2);
        if (l1_disallowed) push_unique(blockers, tbl.net_layer_obj[static_cast<std::size_t>(l1)]);
        if (l2_disallowed) push_unique(blockers, tbl.net_layer_obj[static_cast<std::size_t>(l2)]);
        if (cx.forbid_vias) push_unique(blockers, tbl.vias_forbidden_obj);

        const bool has_via = net_can_via(net);
        if (!has_via) {
            push_unique(blockers, tbl.no_via_padstack_obj);
        } else if (partial_vias_active_ && p.partial_pair_cands[partial_pair_index(l1, l2)].empty()) {
            push_unique(blockers, tbl.via_span_obj);
        }

        const int nb = static_cast<int>(idx(l2, x, y));
        const bool term_nb = net_term_set.count(nb) > 0;
        const bool narrow_nb = p.has_neck && in_neck_pos(pos);
        const double w_nb = narrow_nb ? w_def_ : net_layer_width(net, l2, false);
        const DiskSpans& disk_nb = disk_of(narrow_nb ? p.neck_disk : p.track_disk);
        const bool dest_track_ok =
            term_nb || (disk_nb.single ? cell_track_ok(static_cell_[static_cast<std::size_t>(nb)], u_net)
                                       : static_and_wire_ok(net, l2, x, y, disk_nb));

        // Fast free check when no rule blocker fired and destination cell is track-legal.
        if (blockers.empty() && !partial_vias_active_ && dest_track_ok && via_static_ok(net, x, y) &&
            !quiet_via_blocked(cx, net, x, y)) {
            return true;
        }
        if (blockers.empty() && partial_vias_active_ && dest_track_ok) {
            for (int ti : p.partial_pair_cands[partial_pair_index(l1, l2)]) {
                const PartialTransition& tr = p.partial_transitions[static_cast<std::size_t>(ti)];
                bool ok = true;
                for (int hpvi : tr.hops) {
                    const auto& via = p.partial_vias[static_cast<std::size_t>(hpvi)];
                    if (quiet_via_blocked(cx, pos, via.eff_span, via.diameter) ||
                        !partial_via_static_ok(qs, net, via, pos)) {
                        ok = false;
                        break;
                    }
                }
                if (ok) return true;
            }
        }

        const int cobj = cutout_obj_at(pos);
        if (cobj >= 0) push_unique(blockers, cobj);

        // If destination cell on l2 is track-blocked, include the static item(s) blocking l2.
        if (!dest_track_ok) {
            const double treach =
                std::max({p.c + sx_, opt_.edge_clearance_um, c_def_ + sx_, max_item_clearance_}) + w_nb / 2.0 + g_;
            const Box tq{pos.x - treach, pos.y - treach, pos.x + treach, pos.y + treach};
            index_.query(tq, qs, [&](int i) {
                const StaticItem& it = items_[static_cast<std::size_t>(i)];
                if (it.layer >= 0 && it.layer != l2) return;
                if (it.kind == StaticItem::Kind::ViaKeepout) return;
                if ((it.kind == StaticItem::Kind::Pad || it.kind == StaticItem::Kind::FixedCopper ||
                     it.kind == StaticItem::Kind::MaskKeepout) &&
                    it.net == net) {
                    return;
                }
                const double need =
                    it.kind == StaticItem::Kind::Edge ? opt_.edge_clearance_um + w_nb / 2.0
                    : it.kind == StaticItem::Kind::MaskKeepout ? it.clearance + w_nb / 2.0
                    : (it.kind == StaticItem::Kind::Keepout || it.kind == StaticItem::Kind::WireKeepout)
                          ? std::max(p.c + sx_, c_def_ + sx_) + w_nb / 2.0
                          : std::max({p.c + sx_, c_def_ + sx_, it.clearance}) + w_nb / 2.0;
                if (dist_point_shape(pos, it.shape) < need + (disk_nb.single ? 1e-6 : disk_nb.reach * g_ + 1.0)) {
                    push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                }
            });
        }

        // Check static obstacles blocking the via itself (when the net has a via padstack).
        if (has_via && !cx.forbid_vias &&
            !(partial_vias_active_ && p.partial_pair_cands[partial_pair_index(l1, l2)].empty())) {
            double vdia = p.via_dia;
            double vdrill = p.via_drill;
            int span_lo = 0;
            int span_hi = nl_ - 1;
            if (partial_vias_active_) {
                const auto& cands = p.partial_pair_cands[partial_pair_index(l1, l2)];
                const PartialTransition& tr = p.partial_transitions[static_cast<std::size_t>(cands.front())];
                const auto& pv = p.partial_vias[static_cast<std::size_t>(tr.hops.front())];
                vdia = pv.diameter;
                vdrill = pv.drill;
                span_lo = std::min(l1, l2);
                span_hi = std::max(l1, l2);
            }
            const double r_via = vdia * 0.5;
            const double c_stat = p.c + sx_;
            const double vreach = via_exact_reach(vdia, vdrill, p.c);
            auto scan_via = [&](double pad_extra) {
                const double qr = vreach + pad_extra + 1.0;
                const Box qq{pos.x - qr, pos.y - qr, pos.x + qr, pos.y + qr};
                index_.query(qq, qs, [&](int i) {
                    const StaticItem& it = items_[static_cast<std::size_t>(i)];
                    if (it.kind == StaticItem::Kind::WireKeepout) return;
                    if (it.layer >= 0 && (it.layer < span_lo || it.layer > span_hi)) return;
                    const Box& ib = index_.box(i);
                    switch (it.kind) {
                        case StaticItem::Kind::WireKeepout: return;
                        case StaticItem::Kind::Edge: {
                            const double need = r_via + std::max(opt_.edge_clearance_um, kZeroGap) + pad_extra + 1e-6;
                            if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need ||
                                ib.y0 > pos.y + need)
                                return;
                            if (dist_point_shape(pos, it.shape) <= need) {
                                push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                            }
                            return;
                        }
                        case StaticItem::Kind::ViaKeepout: {
                            const double need = r_via + std::max(c_stat, kZeroGap) + pad_extra + 1e-6;
                            if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need ||
                                ib.y0 > pos.y + need)
                                return;
                            if (dist_point_shape(pos, it.shape) <= need) {
                                push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                            }
                            return;
                        }
                        case StaticItem::Kind::Keepout: {
                            const double need =
                                std::max(r_via + std::max(c_stat, kZeroGap),
                                         vdrill > 0.0 ? vdrill * 0.5 + opt_.hole_clearance_um : 0.0) +
                                pad_extra + 1e-6;
                            if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need ||
                                ib.y0 > pos.y + need)
                                return;
                            if (dist_point_shape(pos, it.shape) <= need) {
                                push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                            }
                            return;
                        }
                        case StaticItem::Kind::MaskKeepout: {
                            if (it.net == net && it.net >= 0) return;
                            const double need =
                                r_via + std::max({it.clearance, it.mask_via_clearance, kZeroGap}) + pad_extra + 1e-6;
                            if (ib.x1 < pos.x - need || ib.x0 > pos.x + need || ib.y1 < pos.y - need ||
                                ib.y0 > pos.y + need)
                                return;
                            if (dist_point_shape(pos, it.shape) <= need) {
                                push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                            }
                            return;
                        }
                        case StaticItem::Kind::Pad:
                        case StaticItem::Kind::FixedCopper: {
                            const double need_cu = r_via + std::max({c_stat, it.clearance, kZeroGap}) + pad_extra + 1e-6;
                            const double need_h =
                                vdrill > 0.0 ? vdrill * 0.5 + std::max(opt_.hole_clearance_um, it.pad_floor) + pad_extra + 1e-6
                                             : 0.0;
                            const double need_h2h =
                                (vdrill > 0.0 && (it.drill > 0.0 || it.pad_hole))
                                    ? vdrill * 0.5 + opt_.hole_to_hole_um + pad_extra + 1e-6
                                    : 0.0;
                            const double need_ml = it.multilayer ? r_via + 1e-3 + pad_extra + 1e-6 : 0.0;
                            const double max_need = std::max({need_cu, need_h, need_h2h, need_ml});
                            if (ib.x1 < pos.x - max_need || ib.x0 > pos.x + max_need || ib.y1 < pos.y - max_need ||
                                ib.y0 > pos.y + max_need)
                                return;
                            const double d = dist_point_shape(pos, it.shape);
                            if (it.net == net && it.net >= 0) {
                                // Own-net copper never blocks a via unless the via-in-pad or drill rule forbids it.
                                if (vdrill > 0.0 && it.drill > 0.0 &&
                                    norm(pos - it.shape.a) <= (vdrill + it.drill) * 0.5 + opt_.hole_to_hole_um + pad_extra + 1e-6) {
                                    push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                                } else if (it.pad_hole && vdrill > 0.0 && d <= need_h2h) {
                                    push_unique(blockers, tbl.via_in_pad_obj);
                                } else if (it.multilayer && d <= need_ml) {
                                    push_unique(blockers, tbl.via_in_pad_obj);
                                }
                                return;
                            }
                            if ((vdrill > 0.0 && it.drill > 0.0 &&
                                 norm(pos - it.shape.a) <= (vdrill + it.drill) * 0.5 + opt_.hole_to_hole_um + pad_extra + 1e-6) ||
                                (it.pad_hole && vdrill > 0.0 && d <= need_h2h) ||
                                (it.multilayer && d <= need_ml) || d <= std::max(need_cu, need_h)) {
                                push_unique(blockers, tbl.item_to_obj[static_cast<std::size_t>(i)]);
                            }
                            return;
                        }
                    }
                });
            };

            const std::size_t before = blockers.size();
            scan_via(0.0);
            if (blockers.size() == before && policy_.dru_active &&
                !policy_.check_dru_via(net, pos, vdia, vdrill, span_lo, span_hi, ViaKind::Through,
                                       opt_.clearance_margin_um)) {
                push_unique(blockers, tbl.via_dru_obj);
            }
            if (blockers.size() == before && !b_.boundaries.empty() && !b_.inside_outline(pos)) {
                push_unique(blockers, tbl.board_edge_obj);
            }
            // Conservative via-disk fallback: only when no rule or exact physical blocker was
            // found yet (e.g. via_static_ok rejected due to padded grid disk no_via_ / vdisk).
            if (blockers.empty()) {
                scan_via(m_ + g_ + 1.0);
            }
            if (blockers.empty()) {
                push_unique(blockers, tbl.board_edge_obj);
            }
        }
        return true;
    };

    // Step 1: Bounded bidirectional bare-board legal-only flood to detect the enclosed side
    // and determine enclosed part references for same_part_pad vs other_part_pad classification.
    static constexpr std::size_t kSideFloodCap = 8192;
    std::unordered_set<int> flood_s;
    std::unordered_set<int> flood_t;
    std::vector<int> q_s;
    std::vector<int> q_t;
    q_s.reserve(256);
    q_t.reserve(256);
    for (int sn : pad_terms) {
        if (flood_s.insert(sn).second) q_s.push_back(sn);
    }
    for (int tn : tree) {
        if (flood_t.insert(tn).second) q_t.push_back(tn);
    }

    std::vector<int> tmp_blk;
    auto step_flood = [&](std::vector<int>& q, std::size_t& head, std::unordered_set<int>& vis) {
        if (head >= q.size()) return;
        const int u = q[head++];
        int l = 0, x = 0, y = 0;
        decode(u, l, x, y);
        for (int d = 0; d < 8; ++d) {
            if (!planar_blockers(u, l, x, y, d, tmp_blk) || !tmp_blk.empty()) continue;
            const int v = u + step_n[d];
            if (vis.insert(v).second) q.push_back(v);
        }
        if (nl_ > 1) {
            for (int l2 = 0; l2 < nl_; ++l2) {
                if (l2 == l) continue;
                if (!via_blockers(l, l2, x, y, tmp_blk) || !tmp_blk.empty()) continue;
                const int v = u + (l2 - l) * layer_stride;
                if (vis.insert(v).second) q.push_back(v);
            }
        }
    };

    std::size_t head_s = 0;
    std::size_t head_t = 0;
    while (head_s < q_s.size() && head_t < q_t.size() &&
           flood_s.size() < kSideFloodCap && flood_t.size() < kSideFloodCap) {
        step_flood(q_s, head_s, flood_s);
        step_flood(q_t, head_t, flood_t);
    }
    const bool s_enclosed = (head_s == q_s.size());
    const bool t_enclosed = (!s_enclosed && head_t == q_t.size());

    // Determine enclosed part references for same_part_pad vs other_part_pad.
    std::set<std::string> enclosed_refs;
    if (t_enclosed) {
        for (std::size_t j = 0; j < p.terms.size(); ++j) {
            if (j == pad_idx) continue;
            bool in_t = false;
            for (int tn : p.terms[j]) {
                if (flood_t.count(tn) > 0) {
                    in_t = true;
                    break;
                }
            }
            if (in_t) {
                const std::string& r = b_.pads[static_cast<std::size_t>(bn.pads[j])].ref;
                if (!r.empty()) enclosed_refs.insert(r);
            }
        }
    }
    if (enclosed_refs.empty() && pad_idx < bn.pads.size()) {
        const std::string& r = b_.pads[static_cast<std::size_t>(bn.pads[pad_idx])].ref;
        if (!r.empty()) enclosed_refs.insert(r);
    }

    // Search from the smaller/enclosed side toward the other side.
    const bool search_from_t = t_enclosed;
    const std::vector<int>& start_nodes = search_from_t ? q_t : (s_enclosed ? q_s : pad_terms);
    const std::vector<int>& goal_list = search_from_t ? pad_terms : tree;
    std::unordered_set<int> goal_set(goal_list.begin(), goal_list.end());

    // Goal bounding box in grid coordinates for admissible octilinear heuristic.
    int gx0 = nx_, gy0 = ny_, gx1 = -1, gy1 = -1;
    for (int gn : goal_list) {
        int gl = 0, gx = 0, gy = 0;
        decode(gn, gl, gx, gy);
        gx0 = std::min(gx0, gx);
        gx1 = std::max(gx1, gx);
        gy0 = std::min(gy0, gy);
        gy1 = std::max(gy1, gy);
    }
    auto heur = [&](int x, int y) -> float {
        const int dx = x < gx0 ? (gx0 - x) : (x > gx1 ? (x - gx1) : 0);
        const int dy = y < gy0 ? (gy0 - y) : (y > gy1 ? (y - gy1) : 0);
        const int mn = std::min(dx, dy);
        const int mx = std::max(dx, dy);
        return static_cast<float>(mx - mn) + 1.41421356f * static_cast<float>(mn);
    };

    // Step 2: Minimum-obstacle A* search over distinct logical obstacle sets.
    // Interned sorted obstacle sets: index 0 = {}.
    std::vector<std::vector<int>> obs_sets;
    obs_sets.emplace_back();
    std::map<std::vector<int>, uint32_t> obs_intern;
    obs_intern[{}] = 0u;

    auto merge_obs = [&](uint32_t base_id, const std::vector<int>& extra) -> uint32_t {
        if (extra.empty()) return base_id;
        const auto& base = obs_sets[base_id];
        bool all_present = true;
        for (int e : extra) {
            if (!std::binary_search(base.begin(), base.end(), e)) {
                all_present = false;
                break;
            }
        }
        if (all_present) return base_id;
        std::vector<int> merged = base;
        for (int e : extra) merged.push_back(e);
        std::sort(merged.begin(), merged.end());
        merged.erase(std::unique(merged.begin(), merged.end()), merged.end());
        auto it = obs_intern.find(merged);
        if (it != obs_intern.end()) return it->second;
        const uint32_t nid = static_cast<uint32_t>(obs_sets.size());
        obs_intern.emplace(merged, nid);
        obs_sets.push_back(std::move(merged));
        return nid;
    };

    struct VisitRec {
        uint32_t obs_count = 0xFFFFFFFFu;
        uint32_t obs_id = 0u;
        float geo_g = 1e30f;
    };
    struct HeapEntry {
        double score = 0.0;
        uint32_t obs_count = 0u;
        float geo_g = 0.0f;
        uint32_t obs_id = 0u;
        int node = -1;
        bool operator>(const HeapEntry& o) const {
            if (score != o.score) return score > o.score;
            if (obs_count != o.obs_count) return obs_count > o.obs_count;
            if (geo_g != o.geo_g) return geo_g > o.geo_g;
            return node > o.node;
        }
    };

    // When one side is enclosed (<= kSideFloodCap), prioritize obs_count strictly so minimum
    // cardinality is guaranteed; when both sides are open half-boards, weight each distinct
    // obstacle by 4 * board perimeter so A* stays inside a compact ellipse while preferring
    // fewer distinct obstacles over any feasible detour.
    const double obs_weight = (s_enclosed || t_enclosed)
                                  ? 1.0e9
                                  : std::max(1.0e5, 4.0 * static_cast<double>(nx_ + ny_));

    std::unordered_map<int, VisitRec> best;
    best.reserve(std::min<std::size_t>(start_nodes.size() * 4 + 256, 65536));
    std::priority_queue<HeapEntry, std::vector<HeapEntry>, std::greater<HeapEntry>> pq;

    for (int sn : start_nodes) {
        int sl = 0, sx = 0, sy = 0;
        decode(sn, sl, sx, sy);
        best[sn] = VisitRec{0u, 0u, 0.0f};
        pq.push(HeapEntry{static_cast<double>(heur(sx, sy)), 0u, 0.0f, 0u, sn});
    }

    static constexpr std::size_t kMaxAttrExpansions = 250000;
    static constexpr uint32_t kMaxObsCardinality = 32;
    std::vector<int> candidate_objs;
    bool found_cut = false;
    std::size_t expansions = 0;

    while (!pq.empty() && expansions < kMaxAttrExpansions) {
        const HeapEntry cur = pq.top();
        pq.pop();
        auto bit = best.find(cur.node);
        if (bit == best.end() || bit->second.obs_count != cur.obs_count || bit->second.obs_id != cur.obs_id ||
            cur.geo_g > bit->second.geo_g + 1e-5f) {
            continue;
        }
        if (goal_set.count(cur.node) > 0) {
            candidate_objs = obs_sets[cur.obs_id];
            found_cut = true;
            break;
        }
        ++expansions;
        int l = 0, x = 0, y = 0;
        decode(cur.node, l, x, y);

        auto relax = [&](int nb, int nbx, int nby, float step_c, const std::vector<int>& edge_blk) {
            const uint32_t new_obs_id = merge_obs(cur.obs_id, edge_blk);
            const uint32_t new_cnt = static_cast<uint32_t>(obs_sets[new_obs_id].size());
            if (new_cnt > kMaxObsCardinality) return;
            const float new_g = cur.geo_g + step_c;
            auto it = best.find(nb);
            if (it != best.end()) {
                if (new_cnt > it->second.obs_count) return;
                if (new_cnt == it->second.obs_count && new_g >= it->second.geo_g - 1e-5f) return;
            }
            best[nb] = VisitRec{new_cnt, new_obs_id, new_g};
            const double sc = static_cast<double>(new_cnt) * obs_weight + static_cast<double>(new_g + heur(nbx, nby));
            pq.push(HeapEntry{sc, new_cnt, new_g, new_obs_id, nb});
        };

        for (int d = 0; d < 8; ++d) {
            if (!planar_blockers(cur.node, l, x, y, d, tmp_blk)) continue;
            const int nb = cur.node + step_n[d];
            relax(nb, x + kDx[d], y + kDy[d], step_len[d], tmp_blk);
        }
        if (nl_ > 1) {
            for (int l2 = 0; l2 < nl_; ++l2) {
                if (l2 == l) continue;
                if (!via_blockers(l, l2, x, y, tmp_blk)) continue;
                const int nb = cur.node + (l2 - l) * layer_stride;
                relax(nb, x, y, via_step_cost, tmp_blk);
            }
        }
    }

    // Fallback if expansion budget was exceeded before reaching goal: gather direct frontier blockers
    // of the enclosed side so no bare-board proof is ever left unnamed.
    if (!found_cut && (s_enclosed || t_enclosed)) {
        for (int u : start_nodes) {
            int l = 0, x = 0, y = 0;
            decode(u, l, x, y);
            for (int d = 0; d < 8; ++d) {
                if (!planar_blockers(u, l, x, y, d, tmp_blk)) continue;
                for (int oid : tmp_blk) push_unique(candidate_objs, oid);
            }
            if (nl_ > 1) {
                for (int l2 = 0; l2 < nl_; ++l2) {
                    if (l2 == l) continue;
                    if (!via_blockers(l, l2, x, y, tmp_blk)) continue;
                    for (int oid : tmp_blk) push_unique(candidate_objs, oid);
                }
            }
        }
    }

    // Step 3: Exact inclusion-minimality shrink.
    // Remove any object whose absence still leaves a bare-board path from start_nodes to goal_set.
    if (found_cut && candidate_objs.size() > 1) {
        auto reachable_with_ignored = [&](const std::vector<int>& ignored) -> bool {
            auto all_ignored = [&](const std::vector<int>& blk) -> bool {
                for (int b_id : blk) {
                    if (!std::binary_search(ignored.begin(), ignored.end(), b_id)) return false;
                }
                return true;
            };
            struct SHeap {
                float f = 0.0f;
                float g = 0.0f;
                int node = -1;
                bool operator>(const SHeap& o) const {
                    if (f != o.f) return f > o.f;
                    return node > o.node;
                }
            };
            std::unordered_map<int, float> sg;
            sg.reserve(start_nodes.size() * 2 + 128);
            std::priority_queue<SHeap, std::vector<SHeap>, std::greater<SHeap>> spq;
            for (int sn : start_nodes) {
                int sl = 0, sx = 0, sy = 0;
                decode(sn, sl, sx, sy);
                sg[sn] = 0.0f;
                spq.push(SHeap{heur(sx, sy), 0.0f, sn});
            }
            static constexpr std::size_t kShrinkCap = 80000;
            std::size_t sexp = 0;
            while (!spq.empty() && sexp < kShrinkCap) {
                const SHeap cur = spq.top();
                spq.pop();
                auto it = sg.find(cur.node);
                if (it == sg.end() || cur.g > it->second + 1e-5f) continue;
                if (goal_set.count(cur.node) > 0) return true;
                ++sexp;
                int l = 0, x = 0, y = 0;
                decode(cur.node, l, x, y);
                for (int d = 0; d < 8; ++d) {
                    if (!planar_blockers(cur.node, l, x, y, d, tmp_blk) || !all_ignored(tmp_blk)) continue;
                    const int nb = cur.node + step_n[d];
                    const float ng = cur.g + step_len[d];
                    auto nit = sg.find(nb);
                    if (nit != sg.end() && ng >= nit->second - 1e-5f) continue;
                    sg[nb] = ng;
                    spq.push(SHeap{ng + heur(x + kDx[d], y + kDy[d]), ng, nb});
                }
                if (nl_ > 1) {
                    for (int l2 = 0; l2 < nl_; ++l2) {
                        if (l2 == l) continue;
                        if (!via_blockers(l, l2, x, y, tmp_blk) || !all_ignored(tmp_blk)) continue;
                        const int nb = cur.node + (l2 - l) * layer_stride;
                        const float ng = cur.g + via_step_cost;
                        auto nit = sg.find(nb);
                        if (nit != sg.end() && ng >= nit->second - 1e-5f) continue;
                        sg[nb] = ng;
                        spq.push(SHeap{ng + heur(x, y), ng, nb});
                    }
                }
            }
            return false;
        };

        std::sort(candidate_objs.begin(), candidate_objs.end());
        candidate_objs.erase(std::unique(candidate_objs.begin(), candidate_objs.end()), candidate_objs.end());
        std::vector<int> active = candidate_objs;
        for (std::size_t i = active.size(); i-- > 0;) {
            if (active.size() <= 1) break;
            std::vector<int> trial;
            trial.reserve(active.size() - 1);
            for (std::size_t j = 0; j < active.size(); ++j) {
                if (j != i) trial.push_back(active[j]);
            }
            if (reachable_with_ignored(trial)) {
                active.swap(trial);
            }
        }
        candidate_objs.swap(active);
    }

    // Materialize classified BareBoardObstacle records.
    out.reserve(candidate_objs.size());
    for (int oid : candidate_objs) {
        if (oid < 0 || static_cast<std::size_t>(oid) >= tbl.objects.size()) continue;
        const BareLogicalObstacle& lo = tbl.objects[static_cast<std::size_t>(oid)];
        BareBoardObstacle ob;
        switch (lo.kind) {
            case BareLogicalObstacle::Kind::Pad: {
                const bool same = !lo.ref.empty() && enclosed_refs.count(lo.ref) > 0;
                ob.obstacle_class = bare_board_obstacle_class_name(
                    same ? BareBoardObstacleClass::SamePartPad : BareBoardObstacleClass::OtherPartPad);
                break;
            }
            case BareLogicalObstacle::Kind::Keepout:
                ob.obstacle_class = bare_board_obstacle_class_name(BareBoardObstacleClass::Keepout);
                break;
            case BareLogicalObstacle::Kind::Hole:
                ob.obstacle_class = bare_board_obstacle_class_name(BareBoardObstacleClass::Hole);
                break;
            case BareLogicalObstacle::Kind::BoardEdge:
                ob.obstacle_class = bare_board_obstacle_class_name(BareBoardObstacleClass::BoardEdge);
                break;
            case BareLogicalObstacle::Kind::ViaRule:
                ob.obstacle_class = bare_board_obstacle_class_name(BareBoardObstacleClass::ViaRule);
                break;
            case BareLogicalObstacle::Kind::LayerLimit:
                ob.obstacle_class = bare_board_obstacle_class_name(BareBoardObstacleClass::LayerLimit);
                break;
        }
        ob.id = lo.id;
        ob.ref = lo.ref;
        if (lo.net >= 0 && static_cast<std::size_t>(lo.net) < b_.nets.size()) {
            ob.net = b_.nets[static_cast<std::size_t>(lo.net)].name;
        }
        ob.layer = lo.layer;
        if (lo.layer >= 0 && static_cast<std::size_t>(lo.layer) < b_.layers.size()) {
            ob.layer_name = b_.layers[static_cast<std::size_t>(lo.layer)].name;
        }
        ob.x_um = lo.pos.x;
        ob.y_um = lo.pos.y;
        ob.has_position = lo.has_pos;
        ob.detail = lo.detail;
        out.push_back(std::move(ob));
    }
    return out;
}

}  // namespace kr::grid_router
