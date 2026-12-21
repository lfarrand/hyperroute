// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 13: units of the second chance and of repair run ahead on replicas of the router by
// a crew of threads, and taken up by the routing thread in order. Part of GridRouter: see
// router_internal.hpp, which says what a unit, a replica and a log are, why the routes do not
// change, and which thread may touch what.
#include "router_internal.hpp"

#include <condition_variable>
#include <mutex>

namespace kr::grid_router {

// The crew: one thread per replica, taking units from one queue in the order they were foreseen.
// Everything here is under `mu` except a replica, which is its thread's alone.
struct GridRouter::SpecCrew {
    GridRouter& master;
    std::mutex mu;
    std::condition_variable work_cv;    // a unit was queued, or the crew is to stop
    std::condition_variable master_cv;  // something the routing thread may be waiting for changed
    std::deque<std::shared_ptr<SpecTask>> queue;
    struct Slot {
        detail::PageUsage pages;
        bool prepared = false;
        long long prepare_ns = 0, sync_ns = 0, sync_calls = 0;
    };
    std::vector<Slot> slots;  // outlives replicas, including those retired early
    CrewProfile profile;
    std::vector<std::unique_ptr<GridRouter>> replicas;
    std::vector<std::thread> threads;
    int alive = 0;    // threads that have not given up (a replica that could not be built)
    int idle = 0;     // threads waiting for a unit
    int syncing = 0;  // threads that have taken a unit and not yet finished copying the state
    bool quit = false;
    int busy = 0;     // threads that have taken a unit and not yet marked it done
    long long wasted = 0;      // expansions of units cancelled, not yet given to a phase
    // RouterOptions::self_check: the remembered-test comparisons and failures of the calls the
    // routing thread did not take (those it took reach it with the log, once).
    long long untaken_compared = 0, untaken_bad = 0;
    double build_seconds = 0;  // making the replicas
    int built = 0;
    // What the self-check found on replicas since given up and freed (see give_up).
    SelfCheck retired;
    // The options every replica is made from, prepared here on the routing thread: the
    // caller's log and progress are not in them, so no crew thread copies a callback of the
    // caller's while the routing thread may be calling it.
    RouterOptions replica_opt, replica_raw;

    SpecCrew(GridRouter& m, int n) : master(m), slots(m.opt_.profile_residual ? static_cast<std::size_t>(n) : 0), replicas(static_cast<std::size_t>(n)) {
        master.replica_options(replica_opt, replica_raw);
        alive = n;
        // A thread that cannot be started (no memory, no more threads) is one replica fewer,
        // not the end of the run: those already started carry on, and with none the routing
        // thread runs every unit itself. Nothing may escape here with a thread still joinable:
        // unwinding would destroy it unjoined, which ends the program.
        try {
            threads.reserve(static_cast<std::size_t>(n));
            for (int i = 0; i < n; ++i) {
                if (master.opt_.speculate_break == 3 && i > 0) throw std::runtime_error("no thread (test)");
                threads.emplace_back([this, i] { run(static_cast<std::size_t>(i)); });
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(mu);
            alive -= n - static_cast<int>(threads.size());
        }
    }
    ~SpecCrew() {
        {
            std::lock_guard<std::mutex> lock(mu);
            quit = true;
        }
        work_cv.notify_all();
        for (auto& t : threads) t.join();
    }

    // Both callers hold mu. Classify the first discard of each task by its state at that instant.
    void discard(SpecTask& task) {
        if (!slots.empty() && !task.cancel.load(std::memory_order_relaxed)) {
            if (task.done) ++profile.discarded_done;
            else if (task.active) {
                ++profile.cancelled_active;
                task.cancelled_active_at = std::chrono::steady_clock::now();
            } else ++profile.cancelled_queued;
        }
        task.cancel.store(true, std::memory_order_relaxed);
        count_waste(task);
    }
    void finish_task(SpecTask& task) {
        if (task.cancelled_active_at) {
            const auto elapsed = std::chrono::steady_clock::now() - *task.cancelled_active_at;
            profile.cancel_to_done_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        }
        task.active = false;
        task.done = true;
    }

    // A unit that will not be taken: its work, as far as it got, is waste. Under mu.
    void count_waste(SpecTask& t) {
        if (!t.done) return;
        wasted += t.log.work;
        t.log.work = 0;
        for (std::size_t k = t.log.next; k < t.log.calls.size(); ++k) count_untaken(t.log.calls[k]);
        t.log.calls.clear();
    }
    void count_untaken(const SpecCall& c) {
        untaken_compared += c.counts[kSpecSelfCompared];
        untaken_bad += c.counts[kSpecSelfBad];
    }

    // This thread can do no more (its replica could not be built or brought to the router's
    // state: memory, most likely). The units go back to the routing thread, which runs them.
    // Its replica is freed at once: under memory pressure a router that will run nothing more
    // must not stay resident while the routing thread carries on alone. What its self-check
    // found is kept.
    void give_up(std::unique_lock<std::mutex>& lock, const std::shared_ptr<SpecTask>& task, std::size_t i) {
        if (replicas[i]) {
            const SelfCheck& rs = replicas[i]->self_;
            retired.runs += rs.runs;
            retired.conflict_counts += rs.conflict_counts;
            retired.introduced += rs.introduced;
            retired.occupancy += rs.occupancy;
            retired.site_maps += rs.site_maps;
            retired.net_boxes += rs.net_boxes;
            replicas[i].reset();
        }
        if (task) {
            task->log = SpecLog{};
            task->log.stopped = true;
            finish_task(*task);
        }
        if (--alive == 0)
            for (auto& t : queue) {
                t->log.stopped = true;
                t->done = true;
            }
        if (alive == 0) queue.clear();
        (void)lock;
        master_cv.notify_all();
    }

    void run(std::size_t i) {
        std::unique_lock<std::mutex> lock(mu, std::defer_lock);
        try {
            const auto t0 = std::chrono::steady_clock::now();
            if (master.opt_.speculate_break == 1) throw std::runtime_error("no replica (test)");
            replicas[i] = master.make_replica(replica_opt, replica_raw);
            if (!slots.empty()) replicas[i]->pages_.track(slots[i].pages);
            replicas[i]->spec_prepare();
            const auto prepared_at = slots.empty() ? t0 : std::chrono::steady_clock::now();
            lock.lock();
            build_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            ++built;
            if (!slots.empty()) {
                slots[i].prepared = true;
                slots[i].prepare_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(prepared_at - t0).count();
            }
        } catch (...) {
            if (!lock.owns_lock()) lock.lock();
            give_up(lock, nullptr, i);
            return;
        }
        GridRouter& r = *replicas[i];
        for (;;) {
            ++idle;
            master_cv.notify_all();
            work_cv.wait(lock, [&] { return quit || !queue.empty(); });
            --idle;
            if (quit) return;
            std::shared_ptr<SpecTask> task = queue.front();
            queue.pop_front();
            ++busy;
            if (!slots.empty()) task->active = true;
            bool run_it = false;
            if (!task->cancel.load(std::memory_order_relaxed)) {
                ++syncing;
                lock.unlock();
                bool failed = false;
                try {
                    // The routing thread lets this in only while it waits: its state stands still.
                    std::shared_lock<std::shared_mutex> state(master.spec_state_mu_);
                    if (!task->cancel.load(std::memory_order_relaxed)) {
                        if (master.opt_.speculate_break == 2) throw std::runtime_error("no copy (test)");
                        if (slots.empty()) {
                            r.spec_sync(master);
                        } else {
                            const auto start = std::chrono::steady_clock::now();
                            r.spec_sync(master);
                            const auto elapsed = std::chrono::steady_clock::now() - start;
                            slots[i].sync_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
                            ++slots[i].sync_calls;
                        }
                        run_it = true;
                    }
                } catch (...) {
                    failed = true;
                }
                lock.lock();
                --syncing;
                master_cv.notify_all();
                if (failed) {
                    --busy;
                    give_up(lock, task, i);
                    return;
                }
            }
            if (run_it) {
                lock.unlock();
                r.spec_cancel_ = &task->cancel;
                SpecLog log;
                bool failed = false;
                // A unit allocates as it runs (search scratch, the fine heuristic, the log's
                // calls). Out of memory here must not leave this thread by an exception, which
                // would end the program: the unit goes back to the routing thread instead.
                try {
                    if (master.opt_.speculate_break == 4) throw std::runtime_error("no unit (test)");
                    log = r.spec_run(task->key);
                } catch (...) {
                    failed = true;
                }
                r.spec_cancel_ = nullptr;
                lock.lock();
                if (failed) {
                    --busy;
                    give_up(lock, task, i);  // frees the replica, whatever state the unit left it in
                    return;
                }
                task->log = std::move(log);
            }
            finish_task(*task);
            --busy;
            if (task->cancel.load(std::memory_order_relaxed)) count_waste(*task);
            master_cv.notify_all();
        }
    }
};

void GridRouter::SpecCrewDeleter::operator()(SpecCrew* c) const { delete c; }

GridRouter::~GridRouter() {
    spec_finish();
    spec_crew_.reset();  // joins the crew before anything it reads goes
#ifdef KR_PERSISTENT_RT
    stop_ray_worker();
#endif
}

int GridRouter::spec_width() const {
    if (spec_master_ || !pool_) return 1;  // a replica starts nothing ahead itself
    if (opt_.speculate > 0) return opt_.speculate;
    if (threads_ < 2) return 1;
    // A replica is a whole router. By default no more of them than the memory set aside allows.
    const double per_replica = 128.0 * static_cast<double>(nl_) * static_cast<double>(layer_cells_);
    const int fit = per_replica > 0 ? static_cast<int>(std::min(1e6, opt_.speculate_mb * 1048576.0 / per_replica)) : 0;
    return std::max(1, std::min({threads_, kSpecMaxWidth, fit + 1}));
}

void GridRouter::spec_unit(const SpecKey& key, const SpecPredict& predict, const std::function<void()>& body) {
    const int width = spec_width();
    if (width <= 1) {
        body();
        return;
    }
    if (!spec_crew_) {
        // No crew until the units of these phases have cost enough to pay for its replicas.
        if (spec_warm_ < opt_.speculate_after) {
            const long long e0 = work_now().expansions;
            body();
            spec_warm_ += work_now().expansions - e0;
            return;
        }
        spec_crew_.reset(new SpecCrew(*this, width - 1));
    }
    if (!spec_locked_) {
        spec_state_mu_.lock();
        spec_locked_ = true;
    }
    std::shared_ptr<SpecTask> task = spec_take(key);
    // Keep the crew supplied: the units that follow this one if nothing changes, twice as many
    // as there are replicas, less those it already has.
    {
        std::vector<SpecKey> next;
        predict(next, 2 * static_cast<std::size_t>(width - 1));
        std::lock_guard<std::mutex> lock(spec_crew_->mu);
        if (spec_crew_->alive > 0)
            for (const SpecKey& k : next) {
                bool have = false;
                for (const auto& t : spec_pending_) have = have || t->key == k;
                if (have || spec_pending_.size() >= 2 * static_cast<std::size_t>(width - 1) + (task ? 1 : 0)) continue;
                auto t = std::make_shared<SpecTask>();
                t->key = k;
                spec_pending_.push_back(t);
                spec_crew_->queue.push_back(t);
                ++phase_open_.spec_units;
            }
    }
    spec_crew_->work_cv.notify_all();
    spec_yield(task.get());
    if (task) {
        // A log holds only if its unit saw neither a stop nor the end of the budget, and would
        // not have seen the end of the budget from where the budget stands now: a unit's own
        // spending only grows, so if all of it fits, every test of the budget inside it
        // answered as it will answer here. (A pass of the second chance tests the budget before
        // it starts and never inside: the loop does that itself, so its log needs no such test.)
        const SpecLog& l = task->log;
        bool good = !l.stopped && !stopped_early_.load(std::memory_order_relaxed);
        if (good && key.kind == kSpecRepair) good = !l.starved && extra_used_ + l.used < extra_budget_;
        if (!good) {
            spec_drop_all();
            task.reset();
        }
    }
    if (!task) {
        body();
        return;
    }
    SpecLog& log = task->log;
    replay_ = &log;
    body();
    const bool whole = replay_ != nullptr && log.next == log.calls.size();
    replay_ = nullptr;
    ++phase_open_.spec_used;
    long long left = 0;
    for (std::size_t k = 0; k < log.calls.size(); ++k) {
        if (k < log.next) phase_open_.spec_used_expansions += log.calls[k].work();
        else left += log.calls[k].work();
    }
    phase_open_.spec_wasted_expansions += left;
    if (log.next < log.calls.size()) {
        std::lock_guard<std::mutex> lock(spec_crew_->mu);
        for (std::size_t k = log.next; k < log.calls.size(); ++k) spec_crew_->count_untaken(log.calls[k]);
    }
    // Calls left in the log, or a call the log did not hold: the unit did not run here as it
    // ran on the replica. Only a stop (time limit, cancel) may do that.
    if (!whole && !stopped_early_.load(std::memory_order_relaxed)) ++phase_open_.spec_mismatches;
    if (!spec_pending_.empty() && spec_pending_.front() == task) spec_pending_.pop_front();
}

std::shared_ptr<GridRouter::SpecTask> GridRouter::spec_take(const SpecKey& key) {
    std::size_t at = 0;
    while (at < spec_pending_.size() && !(spec_pending_[at]->key == key)) ++at;
    if (at == spec_pending_.size()) return nullptr;  // not foreseen: the units ahead stay as they are
    // The units foreseen before it were passed by (the loop skipped them without changing
    // anything): they are not wanted.
    std::lock_guard<std::mutex> lock(spec_crew_->mu);
    for (; at > 0; --at) {
        spec_crew_->discard(*spec_pending_.front());
        spec_pending_.pop_front();
    }
    return spec_pending_.front();
}

void GridRouter::spec_drop_all() {
    if (!spec_crew_ || spec_pending_.empty()) return;
    std::lock_guard<std::mutex> lock(spec_crew_->mu);
    for (auto& t : spec_pending_) {
        spec_crew_->discard(*t);
    }
    spec_pending_.clear();
}

void GridRouter::spec_yield(const SpecTask* until) {
    SpecCrew& c = *spec_crew_;
    std::unique_lock<std::mutex> lock(c.mu);
    // Nothing to wait for unless a crew thread is copying, or is free to take a queued unit
    // (it must copy this router's state before the state moves on), or `until` is not done.
    const auto settled = [&] {
        return c.syncing == 0 && (c.queue.empty() || c.idle == 0) && (!until || until->done);
    };
    if (settled()) return;
    lock.unlock();
    spec_state_mu_.unlock();
    lock.lock();
    c.master_cv.wait(lock, settled);
    lock.unlock();
    spec_state_mu_.lock();
}

void GridRouter::spec_finish() {
    spec_drop_all();
    if (spec_locked_) {
        spec_state_mu_.unlock();
        spec_locked_ = false;
    }
    if (!spec_crew_) return;
    // Wait for the units under way to stop (a cancelled search stops within 1,024 expansions),
    // so that what they wasted is counted in the phase that started them, whichever phase
    // closes next. A thread still building its replica has taken no unit and is not waited for.
    SpecCrew& c = *spec_crew_;
    std::unique_lock<std::mutex> lock(c.mu);
    const auto drained = [&] { return c.busy == 0 && (c.queue.empty() || c.idle == 0); };
    if (!c.slots.empty() && !drained()) {
        const auto start = std::chrono::steady_clock::now();
        c.master_cv.wait(lock, drained);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        c.profile.phase_drain_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
    } else {
        c.master_cv.wait(lock, drained);
    }
}

void GridRouter::spec_close_phase() {
    if (!spec_crew_) return;
    std::lock_guard<std::mutex> lock(spec_crew_->mu);
    phase_open_.spec_wasted_expansions += spec_crew_->wasted;
    spec_crew_->wasted = 0;
}

void GridRouter::spec_report(RouteResult& res) const {
    if (opt_.profile_residual) {
        res.work.crew_profile.emplace();
        res.work.crew_profile->pages_tracked = opt_.large_pages;
    }
    if (!spec_crew_) return;
    SpecCrew& c = *spec_crew_;
    // Every unit ahead was cancelled when its phase ended: wait for the crew to come to rest,
    // then its replicas can be read.
    std::unique_lock<std::mutex> lock(c.mu);
    const auto settled = [&] { return c.idle == c.alive; };
    if (res.work.crew_profile) {
        auto& profile = *res.work.crew_profile;
        profile.preparing_at_final_wait = c.alive - c.idle - c.busy;
        if (!settled()) {
            const auto start = std::chrono::steady_clock::now();
            c.master_cv.wait(lock, settled);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            profile.final_wait_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        }
        profile.phase_drain_ns = c.profile.phase_drain_ns;
        profile.cancelled_queued = c.profile.cancelled_queued;
        profile.cancelled_active = c.profile.cancelled_active;
        profile.discarded_done = c.profile.discarded_done;
        profile.cancel_to_done_ns = c.profile.cancel_to_done_ns;
        for (std::size_t i = 0; i < c.threads.size(); ++i) {
            auto& result = profile.replicas.emplace_back();
            const auto& slot = c.slots[i];
            result.prepared = slot.prepared;
            result.prepare_ns = slot.prepare_ns;
            result.sync_ns = slot.sync_ns;
            result.sync_calls = slot.sync_calls;
            result.peak_page_bytes = static_cast<long long>(slot.pages.total.peak);
            for (const auto& [name, bytes] : slot.pages.arrays)
                result.peak_by_array.emplace_back(name, static_cast<long long>(bytes.peak));
        }
    } else {
        c.master_cv.wait(lock, settled);
    }
    res.work.spec_replicas = c.built;
    res.work.spec_replica_seconds = c.build_seconds;
    SelfCheck& sc = res.work.self_check;
    // The remembered-test checks of the calls the routing thread took are in its own context
    // (they came with the log); those of the calls it did not take are the crew's to report.
    sc.class_compared += c.untaken_compared;
    sc.class_tests += c.untaken_bad;
    sc.runs += c.retired.runs;
    sc.conflict_counts += c.retired.conflict_counts;
    sc.introduced += c.retired.introduced;
    sc.occupancy += c.retired.occupancy;
    sc.site_maps += c.retired.site_maps;
    sc.net_boxes += c.retired.net_boxes;
    for (const auto& r : c.replicas) {
        if (!r) continue;
        const SelfCheck& rs = r->self_;
        sc.runs += rs.runs;
        sc.conflict_counts += rs.conflict_counts;
        sc.introduced += rs.introduced;
        sc.occupancy += rs.occupancy;
        sc.site_maps += rs.site_maps;
        sc.net_boxes += rs.net_boxes;
    }
}

void GridRouter::replica_options(RouterOptions& o, RouterOptions& raw) const {
    // On the routing thread only: this copies the caller's callbacks before dropping them.
    o = opt_;
    raw = raw_opt_;
    for (RouterOptions* p : {&o, &raw}) {
        p->threads = 1;
        p->speculate = 1;
        p->profile_budget = false;  // admissions and charges belong to the routing thread
        p->verbose = false;
        p->log = nullptr;
        p->progress = nullptr;
        // A replica asks this router, which asks the caller no more often than cancel_poll_ms
        // (cancelled() is safe from any thread, and the caller's cancel may be called from a
        // worker thread: RouterOptions::cancel). While the routing thread waits for a unit it
        // asks nobody, so without this a cancel given then would wait for the unit to finish.
        if (p->cancel) p->cancel = [this] { return cancelled(); };
        p->cancel_poll_ms = 0;
    }
}

std::unique_ptr<GridRouter> GridRouter::make_replica(const RouterOptions& o, const RouterOptions& raw) const {
    // Any thread: the options hold no callback of the caller's (replica_options).
    auto r = std::make_unique<GridRouter>(*input_, o, raw);
    r->spec_master_ = this;
    return r;
}

void GridRouter::spec_prepare() {
    // The same board and options give the same grid, static maps and terminals.
    RouteResult res;
    if (!prepare(res)) throw std::logic_error("a replica of the router has no grid");
    ctx_[0].spec_record = true;
    ctx_[0].count_attempts = true;
}

void GridRouter::spec_sync(const GridRouter& m) {
    if (!spec_synced_) {
        if (states_.size() != m.states_.size() || hist_.size() != m.hist_.size() || nx_ != m.nx_ || ny_ != m.ny_ || nl_ != m.nl_)
            throw std::logic_error("a replica of the router did not come out as the router");
        spec_synced_ = true;
        // History is settled once negotiation ends, and no replica is made before that.
        std::copy(m.hist_.begin(), m.hist_.end(), hist_.begin());
        blk_nz_h_ = m.blk_nz_h_;
    }
    // Every net whose state differs: its copper leaves the maps, the state is copied, its
    // copper goes back. Whatever a unit left here is undone the same way.
    for (std::size_t n = 0; n < states_.size(); ++n) {
        if (states_[n] == m.states_[n]) continue;
        const bool copper = !(states_[n].conns == m.states_[n].conns);
        if (copper) stamp_net(static_cast<int>(n), -1);
        states_[n] = m.states_[n];
        if (copper) stamp_net(static_cast<int>(n), +1);
    }
    undo_.clear();
    net_box_ = m.net_box_;
    net_stamped_ = m.net_stamped_;
    net_conflicts_ = m.net_conflicts_;
    repair_fail_ = m.repair_fail_;
    repair_wins_ = m.repair_wins_;
    dirty_queue_ = m.dirty_queue_;
    dirty_track_ = m.dirty_track_;
    extra_budget_ = m.extra_budget_;
    extra_used_ = m.extra_used_;
    extra_open_ = -1;
    phase_index_ = m.phase_index_;
    via_cost_ = m.via_cost_;
    hard_ = m.hard_;
    pres_ = m.pres_;
    penalised_ = m.penalised_;
    want_clean_ = m.want_clean_;
    has_deadline_ = m.has_deadline_;
    deadline_ = m.deadline_;
}

GridRouter::SpecLog GridRouter::spec_run(const SpecKey& key) {
    SpecLog log;
    log.key = key;
    Ctx& cx = ctx_[0];
    const long long used0 = extra_used_;
    spec_starved_ = false;
    stopped_early_.store(false, std::memory_order_relaxed);
    record_ = &log;
    if (key.kind == kSpecSecond) {
        EndgameTally t;  // the routing thread counts its own when it takes the unit up
        const std::vector<int> one{key.net};
        second_chance_net(cx, one, 0, key.arg, t, key.pass);
    } else {
        extra_begin();
        try_rip_up(cx, key.net);
        extra_end();
    }
    record_ = nullptr;
    log.used = extra_used_ - used0;
    for (const auto& c : log.calls) log.work += c.work();
    log.starved = spec_starved_;
    log.stopped = stopped_early_.load(std::memory_order_relaxed);
    return log;
}

GridRouter::SpecMode GridRouter::spec_mode(const Ctx& cx) const {
    SpecMode m;
    m.hard = hard_;
    m.penalised = penalised_;
    m.want_clean = want_clean_;
    m.forbid_on = cx.forbid_on;
    m.pres = pres_;
    m.via_cost = via_cost_;
    m.forbid_bars = cx.forbid_on ? cx.forbid_bars : 0;
    return m;
}

void GridRouter::spec_record_call(Ctx& cx, int net, std::vector<Conn> seed, std::vector<uint8_t> pads) {
    SpecCall c;
    c.net = net;
    c.mode = spec_mode(cx);
    c.seed = seed;
    c.pads = pads;
    c.unreachable = states_[net].unreachable;
    // The call's own counts: the context's are set aside while it runs.
    std::array<long long, kSpecCountN> before{};
    for (std::size_t i = 0; i < kSpecCountN; ++i) {
        before[i] = cx.*kSpecCounts[i];
        cx.*kSpecCounts[i] = 0;
    }
    const SearchRepeats rep0 = cx.rep;
    const LegalityCounts leg0 = cx.legality;
    const TargetFailureCounts tf0 = cx.target_failures;
    cx.rep = {};
    cx.legality = {};
    cx.target_failures = {};
    cx.spec_attempts.counts.clear();
    cx.spec_dirty.clear();
    cx.spec_seen.clear();
    cx.spec_top.clear();
    route_net_work(cx, net, std::move(seed), std::move(pads));
    c.after = states_[net];
    for (std::size_t i = 0; i < kSpecCountN; ++i) {
        c.counts[i] = cx.*kSpecCounts[i];
        cx.*kSpecCounts[i] += before[i];
    }
    c.rep = cx.rep;
    c.legality = cx.legality;
    c.target_failures = cx.target_failures;
    cx.rep += rep0;
    cx.legality += leg0;
    cx.target_failures += tf0;
    c.connections = std::move(cx.spec_attempts);
    c.dirty_events.swap(cx.spec_dirty);
    // The caller uses the cumulative box and the last search limit for the whole attempt.
    c.dirty_touch_box = cx.dirty_touch_box;
    c.limit_hit = cx.limit_hit;
    c.seen.swap(cx.spec_seen);
    c.top.swap(cx.spec_top);
    record_->calls.push_back(std::move(c));
}

bool GridRouter::spec_replay_call(Ctx& cx, int net, const std::vector<Conn>& seed, const std::vector<uint8_t>& pads) {
    SpecLog& l = *replay_;
    NetState& st = states_[net];
    // Once this router has seen a stop its checks of the clock may have gone another way than
    // the replica's: from there it searches for itself. Otherwise the next call of the log is
    // this call, by the same code from the same state; the arguments are compared all the same.
    bool match = !stopped_early_.load(std::memory_order_relaxed) && l.next < l.calls.size();
    if (match) {
        const SpecCall& c = l.calls[l.next];
        match = c.net == net && c.mode == spec_mode(cx) && c.pads == pads && c.unreachable == st.unreachable && c.seed == seed;
    }
    if (!match) {
        replay_ = nullptr;  // spec_unit counts it
        return false;
    }
    SpecCall& c = l.calls[l.next++];
    st.conns = std::move(c.after.conns);
    st.junctions = std::move(c.after.junctions);
    st.unreachable = std::move(c.after.unreachable);
    st.connections = c.after.connections;
    st.routed = c.after.routed;
    for (std::size_t i = 0; i < kSpecCountN; ++i) cx.*kSpecCounts[i] += c.counts[i];
    cx.attempts.merge(c.connections);
    dirty_replay_events(c.dirty_events);
    cx.dirty_touch_box = c.dirty_touch_box;
    cx.limit_hit = c.limit_hit;
    cx.rep += c.rep;
    cx.legality += c.legality;
    cx.target_failures += c.target_failures;
    // The identities of its searches, finished with this router's stamp of the maps (no stamp
    // falls inside a call, so the stamp now is the stamp each search would have met) and with
    // this context's generation of barred cells.
    for (const auto& e : c.seen) {
        detail::SearchKey kx, kc;
        key_finish(e.pre, net, e.forbid_on, cx.forbid_gen, e.forbid_bars, e.win[0], e.win[1], e.win[2], e.win[3], kx, kc);
        note_seen(cx, kx, kc, seen_exact_.find(kx), seen_content_.find(kc), e.found, e.expansions);
    }
    for (const auto& r : c.top) keep_top(cx.top, r, static_cast<std::size_t>(opt_.profile_searches));
    return true;
}

void GridRouter::predict_second(const std::vector<int>& order, std::size_t at, int pass, bool has_seed, int first_pass,
                                std::vector<SpecKey>& out, std::size_t max) const {
    // What the loop runs next if the pass under way, and each unit foreseen, keeps nothing:
    // the net's remaining passes, then the passes of the incomplete nets after it.
    const bool budget = extra_spent() < extra_budget_;
    const auto add = [&](int net, int p, bool seeded) {
        if ((p == 2 && !seeded) || (p >= 2 && !budget) || out.size() >= max) return;
        out.push_back(SpecKey{kSpecSecond, net, p, first_pass});
    };
    for (int p = pass + 1; p < 4; ++p) add(order[at], p, has_seed);
    std::vector<Conn> seed;
    std::vector<uint8_t> pads;
    for (std::size_t j = at + 1; j < order.size() && out.size() < max; ++j) {
        const int m = order[j];
        if (states_[m].routed >= states_[m].connections) continue;
        seed.clear();
        pads.clear();
        const bool seeded = clean_seed(m, seed, pads, /*need_conflict=*/false);
        for (int p = std::max(first_pass, seeded ? 0 : 1); p < 4; ++p) add(m, p, seeded);
    }
}

void GridRouter::predict_repair(const std::vector<int>& order, std::size_t at, int round, std::vector<SpecKey>& out,
                                std::size_t max) const {
    for (std::size_t j = at + 1; j < order.size() && out.size() < max; ++j) {
        const int m = order[j];
        if (states_[m].routed >= states_[m].connections || plans_[m].fanout || repair_waits(m)) continue;
        out.push_back(SpecKey{kSpecRepair, m, round, 0});
    }
}

}  // namespace kr::grid_router
