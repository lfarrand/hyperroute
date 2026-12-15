// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Rip-up repair, its undo log, and parallel wave evaluation (plan item 64, Step S6).
// Part of GridRouter: see router_internal.hpp.
#include "router_internal.hpp"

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

}  // namespace kr::grid_router
