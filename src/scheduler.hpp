// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// One pool of workers for a whole run (docs/PLAN.md item 27, step 1). The standard library only.
//
// - Worker 0 is the thread that calls run(). The others are threads started the first time a
//   run needs them and parked between runs; none is created or joined per run.
// - run(count, task, stop) deals the task indices 0..count-1 to the queues of the first
//   min(workers, count) workers and returns when every one of those workers has stopped. A worker
//   takes the newest task of its own queue and, when that is empty, steals the oldest task of
//   another's. The indices are dealt so that a worker left alone runs its own in rising order.
// - No task is added while a run is under way, so a worker that finds every queue empty is done.
//   (Step 2 of the item, tasks that become ready as others finish, will need more than this.)
// - A task that throws stops the run: no further task is started, and the first exception is
//   rethrown from run() once the workers have stopped. stop() is asked before every task, on the
//   worker about to run it; once it says yes no further task is started and the rest are dropped.
// - Which worker runs which task depends on timing. Nothing a caller computes may depend on it.
//
// Threading: the caller's lambdas are used by every worker of the run at once, so they must be
// safe to call concurrently (run_batch's are: a worker writes only its own Ctx and its own net).
// One run at a time; run() is not re-entrant.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "apple_wave.hpp"
#include "ccd_domains.hpp"

namespace kr {

class WorkerPool {
   public:
    // How a run's tasks are dealt to the queues before it starts.
    enum class Deal {
        Spread,       // task k to worker k mod (workers in the run): the default
        FirstWorker,  // every task to worker 0, so the others have only what they steal (tests)
    };

    explicit WorkerPool(std::size_t workers) {
        slots_.reserve(std::max<std::size_t>(1, workers));
        for (std::size_t i = 0; i < std::max<std::size_t>(1, workers); ++i) slots_.push_back(std::make_unique<Slot>());
    }
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;
    ~WorkerPool() {
        for (auto& s : slots_) {
            if (!s->started) continue;
            {
                std::lock_guard<std::mutex> lock(s->wake_m);
                s->quit = true;
            }
            s->wake.notify_one();
            s->thread.join();
        }
    }

    std::size_t workers() const { return slots_.size(); }
    // Configure L3 / CCD processor domains for spatial job-domain scheduling (plan item 80).
    // Call between runs (while no wave is active).
    void configure_domains(detail::CcdTopology topo, bool pin_workers = false) {
        // Affinity changes need explicit opt-in. The default also preserves an
        // external main-thread pin and the process-wide masks of its workers.
        topo.affinity_clean = topo.affinity_clean && pin_workers;
        // Equal shares of jobs and workers require equal domain capacities.
        if (topo.multi_domain() && std::any_of(topo.domains.begin(), topo.domains.end(), [&](const auto& d) {
                return d.group != topo.domains.front().group || d.logical_cpus != topo.domains.front().logical_cpus;
            }))
            topo = {};
        topology_ = std::move(topo);
        const bool active_multi = topology_.multi_domain() && slots_.size() >= 2;
        const std::size_t dcount = active_multi ? topology_.domain_count() : 1u;
        for (std::size_t w = 0; w < slots_.size(); ++w) {
            slots_[w]->domain = active_multi ? (w % dcount) : 0u;
        }
        ++domain_gen_;
    }
    std::size_t domain_count() const noexcept {
        return (topology_.multi_domain() && slots_.size() >= 2) ? topology_.domain_count() : 1u;
    }
    bool multi_domain() const noexcept { return domain_count() >= 2; }
    bool domain_affinity_clean() const noexcept { return multi_domain() && topology_.affinity_clean; }
    std::size_t worker_domain(std::size_t worker) const noexcept { return slots_[worker]->domain; }
    // Threads started so far (worker 0 is the caller's and is not counted).
    std::size_t threads_started() const {
        std::size_t n = 0;
        for (const auto& s : slots_) n += s->started ? 1 : 0;
        return n;
    }
    // Totals since the pool was made. Read them between runs, on the thread that calls run().
    long long tasks_run() const {
        long long n = 0;
        for (const auto& s : slots_) n += s->tasks;
        return n;
    }
    long long tasks_stolen() const {
        long long n = 0;
        for (const auto& s : slots_) n += s->stolen;
        return n;
    }
    long long tasks_stolen_cross_domain() const {
        long long n = 0;
        for (const auto& s : slots_) n += s->cross_domain_steals;
        return n;
    }
    std::size_t spatial_runs() const noexcept { return spatial_runs_; }
    long long tasks_run(std::size_t worker) const { return slots_[worker]->tasks; }
    // Seconds worker `worker` has spent inside tasks (wall clock: informative only).
    double busy_seconds(std::size_t worker) const { return slots_[worker]->busy_s; }

    // Runs task(worker, k) once for every k in [0, count), on up to min(workers(), count) workers,
    // and returns when they have all stopped. `shuffle`, when not 0, deals the tasks in an order
    // made from it (tests: the result of a run must not depend on who ran what).
    template <class Task, class Stop>
    void run(std::size_t count, Task&& task, Stop&& stop, Deal deal = Deal::Spread, std::uint64_t shuffle = 0) {
        if (count == 0) return;
        const std::size_t active = std::min(slots_.size(), count);
        execute_run(
            active, /*spatial_domains=*/false, [&] { deal_tasks(count, active, deal, shuffle); },
            std::forward<Task>(task), std::forward<Stop>(stop));
    }

    // Runs task(worker, job.index) once for every job in `jobs`, spatially partitioned into
    // L3/CCD-local buckets (median split along the longer board axis, LPT within each bucket)
    // with same-domain-first stealing and cross-domain fallback. Falls back transparently to
    // unified LPT dispatch when < 2 domains are active or jobs.size() < kSpatialMinJobs.
    template <class Task, class Stop>
    void run_spatial(const std::vector<detail::SpatialJob>& jobs, double board_w, double board_h, Task&& task,
                     Stop&& stop) {
        if (jobs.empty()) return;
        const std::size_t count = jobs.size();
        const std::size_t active = std::min(slots_.size(), count);
        const std::size_t eff_domains =
            (multi_domain() && count >= detail::kSpatialMinJobs) ? std::min(domain_count(), active) : 1u;
        auto buckets = detail::partition_spatial_jobs(jobs, eff_domains, board_w, board_h);
        if (eff_domains < 2) {
            const auto& order = buckets[0];
            run(
                count, [&](std::size_t w, std::size_t rk) { task(w, order[rk]); }, std::forward<Stop>(stop),
                Deal::Spread, 0);
            return;
        }
        ++spatial_runs_;
        execute_run(
            active, /*spatial_domains=*/true, [&] { deal_domain_buckets(buckets, active); },
            std::forward<Task>(task), std::forward<Stop>(stop));
    }

   private:
    struct Slot {
        // The worker's queue: it takes from the back, thieves take from `head`.
        std::mutex queue_m;
        std::vector<std::size_t> queue;
        std::size_t head = 0;
        // L3/CCD domain index assigned between runs by configure_domains().
        std::size_t domain = 0;
        // Parking: `asked` counts the runs this worker was woken for.
        std::mutex wake_m;
        std::condition_variable wake;
        std::uint64_t asked = 0;
        bool quit = false;
        std::thread thread;
        bool started = false;
        // Written by the worker inside a run, read by the caller between runs (run() waits for
        // every worker under done_m_ before it returns, which orders the two).
#if defined(KR_APPLE_CPU_TRIAL) && (defined(__aarch64__) || defined(_M_ARM64))
        alignas(detail::wave_line)
#endif
        long long tasks = 0;
        long long stolen = 0;
        long long cross_domain_steals = 0;
        double busy_s = 0;
    };

    template <class DealFn, class Task, class Stop>
    void execute_run(std::size_t active, bool spatial_domains, DealFn&& deal_fn, Task&& task, Stop&& stop) {
        struct Call {
            std::remove_reference_t<Task>* task;
            std::remove_reference_t<Stop>* stop;
        } call{&task, &stop};
        run_ctx_ = &call;
        run_task_ = [](void* c, std::size_t w, std::size_t k) { (*static_cast<Call*>(c)->task)(w, k); };
        run_stop_ = [](void* c) -> bool { return static_cast<bool>((*static_cast<Call*>(c)->stop)()); };
        active_ = active;
        domain_run_active_ = spatial_domains;
        abort_.store(false, std::memory_order_relaxed);
        error_ = nullptr;
        // Whatever happens below, no queue keeps a task of this run for the next one.
        struct Clear {
            WorkerPool& pool;
            ~Clear() {
                pool.domain_run_active_ = false;
                for (auto& s : pool.slots_) {
                    std::lock_guard<std::mutex> lock(s->queue_m);
                    s->queue.clear();
                    s->head = 0;
                }
            }
        } clear{*this};
        deal_fn();
        if (active > 1) {
            for (std::size_t w = 1; w < active; ++w) start(w);  // may throw: nothing is running yet
            {
                std::lock_guard<std::mutex> lock(done_m_);
                running_ = active - 1;
            }
            for (std::size_t w = 1; w < active; ++w) {
                Slot& s = *slots_[w];
                {
                    std::lock_guard<std::mutex> lock(s.wake_m);
                    ++s.asked;
                }
                s.wake.notify_one();
            }
        }
        {
            struct ScopeMainPin {
                uint64_t prev = 0;
                ScopeMainPin(const detail::CcdTopology& topo, bool active_pin) noexcept {
                    if (active_pin && topo.affinity_clean && topo.multi_domain() && !topo.domains.empty()) {
                        prev = detail::apply_domain_affinity(topo.domains[0], true);
                    }
                }
                ~ScopeMainPin() noexcept {
                    if (prev != 0) detail::restore_domain_affinity(prev);
                }
            } main_pin{topology_, spatial_domains};
            work(0);
        }
        if (active > 1) {
            std::unique_lock<std::mutex> lock(done_m_);
            done_.wait(lock, [&] { return running_ == 0; });
        }
        if (error_) std::rethrow_exception(error_);
    }

    static std::uint64_t mix(std::uint64_t& state) {  // splitmix64
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    void deal_tasks(std::size_t count, std::size_t active, Deal deal, std::uint64_t shuffle) {
        std::vector<std::size_t> order(count);
        for (std::size_t k = 0; k < count; ++k) order[k] = k;
        if (shuffle != 0) {
            std::uint64_t state = shuffle;
            for (std::size_t i = count - 1; i > 0; --i) std::swap(order[i], order[mix(state) % (i + 1)]);
        }
        // Pushed last to first: a worker takes its newest, so it runs its own in the dealt order,
        // and a thief takes the one its owner would have reached last.
        for (std::size_t i = count; i-- > 0;) {
            Slot& s = *slots_[deal == Deal::FirstWorker ? 0 : i % active];
            std::lock_guard<std::mutex> lock(s.queue_m);
            s.queue.push_back(order[i]);
        }
    }

    void deal_domain_buckets(const std::vector<std::vector<std::size_t>>& buckets, std::size_t active) {
        const std::size_t dcount = buckets.size();
        std::vector<std::vector<std::size_t>> dworkers(dcount);
        for (std::size_t w = 0; w < active; ++w) {
            const std::size_t d = slots_[w]->domain;
            if (d < dcount) dworkers[d].push_back(w);
        }
        for (std::size_t d = 0; d < dcount; ++d) {
            const auto& b = buckets[d];
            if (b.empty()) continue;
            const auto& ws = dworkers[d];
            const std::size_t nw = ws.empty() ? active : ws.size();
            for (std::size_t i = b.size(); i-- > 0;) {
                const std::size_t w = ws.empty() ? (i % nw) : ws[i % nw];
                Slot& s = *slots_[w];
                std::lock_guard<std::mutex> lock(s.queue_m);
                s.queue.push_back(b[i]);
            }
        }
    }

    void start(std::size_t w) {
        Slot& s = *slots_[w];
        if (s.started) return;
        s.thread = std::thread([this, w] { park(w); });
        s.started = true;
    }

    void park(std::size_t w) {
        detail::start_wave_worker();
        Slot& s = *slots_[w];
        std::uint64_t seen = 0;
        std::uint64_t applied_dom_gen = 0;
        uint64_t orig_mask = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(s.wake_m);
                s.wake.wait(lock, [&] { return s.quit || s.asked != seen; });
                if (s.quit) return;
                seen = s.asked;
            }
            if (applied_dom_gen != domain_gen_) {
                if (topology_.affinity_clean && topology_.multi_domain() && slots_.size() >= 2 &&
                    s.domain < topology_.domains.size()) {
                    const uint64_t prev = detail::apply_domain_affinity(topology_.domains[s.domain], true);
                    if (orig_mask == 0) orig_mask = prev;
                } else if (orig_mask != 0) {
                    detail::restore_domain_affinity(orig_mask);
                    orig_mask = 0;
                }
                applied_dom_gen = domain_gen_;
            }
            work(w);
            {
                std::lock_guard<std::mutex> lock(done_m_);
                --running_;
            }
            done_.notify_one();
        }
    }

    bool take_own(Slot& s, std::size_t& k) {
        std::lock_guard<std::mutex> lock(s.queue_m);
        if (s.head >= s.queue.size()) return false;
        k = s.queue.back();
        s.queue.pop_back();
        return true;
    }

    bool steal(std::size_t self, std::size_t& k, bool& cross_domain) {
        cross_domain = false;
        if (!domain_run_active_) {
            for (std::size_t i = 1; i < active_; ++i) {
                Slot& v = *slots_[(self + i) % active_];
                std::lock_guard<std::mutex> lock(v.queue_m);
                if (v.head >= v.queue.size()) continue;
                k = v.queue[v.head++];
                return true;
            }
            return false;
        }
        const std::size_t my_dom = slots_[self]->domain;
        for (std::size_t i = 1; i < active_; ++i) {
            Slot& v = *slots_[(self + i) % active_];
            if (v.domain != my_dom) continue;
            std::lock_guard<std::mutex> lock(v.queue_m);
            if (v.head >= v.queue.size()) continue;
            k = v.queue[v.head++];
            return true;
        }
        for (std::size_t i = 1; i < active_; ++i) {
            Slot& v = *slots_[(self + i) % active_];
            if (v.domain == my_dom) continue;
            std::lock_guard<std::mutex> lock(v.queue_m);
            if (v.head >= v.queue.size()) continue;
            k = v.queue[v.head++];
            cross_domain = true;
            return true;
        }
        return false;
    }

    // Never throws: a task's exception is kept for run() to rethrow.
    void work(std::size_t self) noexcept {
        Slot& s = *slots_[self];
        for (;;) {
            if (abort_.load(std::memory_order_relaxed)) return;
            std::size_t k = 0;
            bool stolen = false;
            bool cross_domain = false;
            if (!take_own(s, k)) {
                if (!steal(self, k, cross_domain)) return;
                stolen = true;
            }
            const auto t0 = std::chrono::steady_clock::now();
            try {
                if (run_stop_(run_ctx_)) {
                    abort_.store(true, std::memory_order_relaxed);
                    return;
                }
                run_task_(run_ctx_, self, k);
            } catch (...) {
                std::lock_guard<std::mutex> lock(error_m_);
                if (!error_) error_ = std::current_exception();
                abort_.store(true, std::memory_order_relaxed);
            }
            s.busy_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            ++s.tasks;
            s.stolen += stolen ? 1 : 0;
            s.cross_domain_steals += cross_domain ? 1 : 0;
        }
    }

    std::vector<std::unique_ptr<Slot>> slots_;
    detail::CcdTopology topology_;
    std::size_t spatial_runs_ = 0;
    std::uint64_t domain_gen_ = 0;
    // The run under way. Set by run() before any worker is woken (a worker reads them after
    // taking its wake_m, which run() took after writing them).
    void* run_ctx_ = nullptr;
    void (*run_task_)(void*, std::size_t, std::size_t) = nullptr;
    bool (*run_stop_)(void*) = nullptr;
    std::size_t active_ = 0;
    bool domain_run_active_ = false;
    std::atomic<bool> abort_{false};
    std::mutex error_m_;
    std::exception_ptr error_;
    std::mutex done_m_;
    std::condition_variable done_;
    std::size_t running_ = 0;
};

}  // namespace kr
