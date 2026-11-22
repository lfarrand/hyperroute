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
        struct Call {
            std::remove_reference_t<Task>* task;
            std::remove_reference_t<Stop>* stop;
        } call{&task, &stop};
        run_ctx_ = &call;
        run_task_ = [](void* c, std::size_t w, std::size_t k) { (*static_cast<Call*>(c)->task)(w, k); };
        run_stop_ = [](void* c) -> bool { return static_cast<bool>((*static_cast<Call*>(c)->stop)()); };
        active_ = active;
        abort_.store(false, std::memory_order_relaxed);
        error_ = nullptr;
        // Whatever happens below, no queue keeps a task of this run for the next one.
        struct Clear {
            WorkerPool& pool;
            ~Clear() {
                for (auto& s : pool.slots_) {
                    std::lock_guard<std::mutex> lock(s->queue_m);
                    s->queue.clear();
                    s->head = 0;
                }
            }
        } clear{*this};
        deal_tasks(count, active, deal, shuffle);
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
        work(0);
        if (active > 1) {
            std::unique_lock<std::mutex> lock(done_m_);
            done_.wait(lock, [&] { return running_ == 0; });
        }
        if (error_) std::rethrow_exception(error_);
    }

   private:
    struct Slot {
        // The worker's queue: it takes from the back, thieves take from `head`.
        std::mutex queue_m;
        std::vector<std::size_t> queue;
        std::size_t head = 0;
        // Parking: `asked` counts the runs this worker was woken for.
        std::mutex wake_m;
        std::condition_variable wake;
        std::uint64_t asked = 0;
        bool quit = false;
        std::thread thread;
        bool started = false;
        // Written by the worker inside a run, read by the caller between runs (run() waits for
        // every worker under done_m_ before it returns, which orders the two).
        long long tasks = 0;
        long long stolen = 0;
        double busy_s = 0;
    };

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

    void start(std::size_t w) {
        Slot& s = *slots_[w];
        if (s.started) return;
        s.thread = std::thread([this, w] { park(w); });
        s.started = true;
    }

    void park(std::size_t w) {
        Slot& s = *slots_[w];
        std::uint64_t seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(s.wake_m);
                s.wake.wait(lock, [&] { return s.quit || s.asked != seen; });
                if (s.quit) return;
                seen = s.asked;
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

    bool steal(std::size_t self, std::size_t& k) {
        for (std::size_t i = 1; i < active_; ++i) {
            Slot& v = *slots_[(self + i) % active_];
            std::lock_guard<std::mutex> lock(v.queue_m);
            if (v.head >= v.queue.size()) continue;
            k = v.queue[v.head++];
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
            if (!take_own(s, k)) {
                if (!steal(self, k)) return;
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
        }
    }

    std::vector<std::unique_ptr<Slot>> slots_;
    // The run under way. Set by run() before any worker is woken (a worker reads them after
    // taking its wake_m, which run() took after writing them).
    void* run_ctx_ = nullptr;
    void (*run_task_)(void*, std::size_t, std::size_t) = nullptr;
    bool (*run_stop_)(void*) = nullptr;
    std::size_t active_ = 0;
    std::atomic<bool> abort_{false};
    std::mutex error_m_;
    std::exception_ptr error_;
    std::mutex done_m_;
    std::condition_variable done_;
    std::size_t running_ = 0;
};

}  // namespace kr
