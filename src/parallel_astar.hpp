// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: Single-CCD deterministic sharded-ownership Epoch-KBFS parallel A* (plan item 77,
// Step MC5). Accelerates solo searches exceeding the expansion threshold on up to 8 physical
// cores sharing a single L3 cache / CCD while guaranteeing strict thread-count and cross-OS
// determinism (1t == 2t == 4t == 8t == 32t) and preserving exact path optimality.
//
// Design summary:
// - Fixed Q = 8 ownership shards keyed by 8-cell 2D cache-line hash:
//     shard(x, y) = ((((uint32_t)y * 0x9E3779B1u + (uint32_t)(x >> 3) * 0x85EBCA77u) >> 29) & 7)
//   Every layer at (x, y) maps to the same shard (100% of via moves stay shard-local), each
//   8-cell x-strip aligns with 1 SiteRec cache line (64 B) and 2 NodeRec cache lines (128 B)
//   inside both flat and 32x32 paged tiles (zero false sharing), and narrow corridors balance
//   uniformly across all 8 shards.
// - Each epoch executes in two lock-free spin-barrier phases:
//     Phase 1+2 (parallel, read-only on nodes & sites): each worker processes its assigned
//       shards, popping up to K = 32 unexpanded nodes with f <= global_min_f + kDeltaF (and
//       <= best_goal_key), evaluating all 8 planar neighbors and via transitions into
//       per-(src_shard, dst_shard) inbox buffers, and recording any cold paged tiles or
//       via-site memo writes.
//     Between barriers (master): allocates any cold 32x32 paged tiles and commits deferred
//       via-site memo writes so Phase 3 never mutates tile directories concurrently.
//     Phase 3 (parallel, exclusive ownership on dst_shard's nodes & heap): each worker marks
//       its popped nodes expanded, then merges inbox[0..7][d] in strict canonical shard order
//       0..7, relaxing NodeRecs and pushing improvements to shard d's radix heap.
// - Stopping condition: global_min_key == UINT64_MAX || global_min_key > best_goal_key.
//   Because the epoch partition, pop cutoff, and canonical merge order depend only on fixed
//   Q = 8 and never on the worker thread count T, 1t == 4t == 8t produce bit-identical paths
//   and identical expansion counts.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

#include "apple_wave.hpp"
#include "astar_heap.hpp"
#include "obstacles.hpp"

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace kr::detail {

inline void par_cpu_pause() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
#if defined(_MSC_VER)
    __yield();
#else
    __asm__ __volatile__("yield" ::: "memory");
#endif
#else
    std::this_thread::yield();
#endif
}

// Bounded spin-then-yield wait: spin on par_cpu_pause() for `spin_limit` iterations (~2-5 us
// on uncontended Zen 5 where barrier latency is ~181 ns), then yield so preempted workers
// under CPU oversubscription are scheduled immediately instead of starving a full OS quantum.
template <typename Pred>
inline void par_spin_wait(Pred&& done, int spin_limit = 512) noexcept {
    int spins = 0;
    while (!done()) {
        if (spins < spin_limit) {
            par_cpu_pause();
            ++spins;
        } else {
            std::this_thread::yield();
        }
    }
}

// Detect up to `max_cores` distinct physical cores sharing the calling thread's L3 cache / CCD
// on Windows (implemented in router_search.cpp to keep <windows.h> out of headers). Returns an
// empty vector if topology cannot be queried or has fewer than 2 physical cores on the local L3.
std::vector<int> detect_local_ccd_cpus(int max_cores);
// Pin calling thread to logical CPU `cpu` (returns previous affinity mask, or 0 if unsupported).
uint64_t pin_thread_to_cpu(int cpu) noexcept;
// Restore calling thread's affinity mask previously returned by pin_thread_to_cpu().
void restore_thread_affinity(uint64_t mask) noexcept;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // intentional cache-line padding for false-sharing isolation
#endif

// Persistent single-CCD spin-barrier pool for intra-search parallelism (1..8 threads).
// Workers park on a condition_variable between searches (0% idle CPU) and wait on
// cache-line-isolated epoch counters with bounded spin-then-yield backoff while active.
class SingleCcdPool {
public:
    static constexpr int kMaxThreads = 8;

    explicit SingleCcdPool(int max_threads)
        : max_threads_(std::clamp(max_threads, 1, kMaxThreads)) {}

    ~SingleCcdPool() {
        if (started_ <= 1) return;
        {
            std::lock_guard<std::mutex> lk(park_mu_);
            shutdown_.store(true, std::memory_order_release);
            active_threads_.store(started_, std::memory_order_release);
            awake_gen_.fetch_add(1, std::memory_order_release);
        }
        park_cv_.notify_all();
        epoch_.fetch_add(1, std::memory_order_release);
        for (int t = 1; t < started_; ++t) {
            if (workers_[static_cast<std::size_t>(t)].joinable())
                workers_[static_cast<std::size_t>(t)].join();
        }
    }

    SingleCcdPool(const SingleCcdPool&) = delete;
    SingleCcdPool& operator=(const SingleCcdPool&) = delete;

    int max_threads() const { return max_threads_; }
    bool is_active() const noexcept { return cur_threads_ > 1; }
    int active_threads() const noexcept { return cur_threads_; }

    struct ActiveGuard {
        SingleCcdPool* pool = nullptr;
        ActiveGuard(SingleCcdPool* p, int num_threads) : pool(p) {
            if (pool && num_threads > 1) pool->enter_active(num_threads);
        }
        ~ActiveGuard() {
            if (pool) pool->leave_active();
        }
        ActiveGuard(const ActiveGuard&) = delete;
        ActiveGuard& operator=(const ActiveGuard&) = delete;
    };

    void enter_active(int num_threads) {
        num_threads = std::clamp(num_threads, 1, max_threads_);
        cur_threads_ = num_threads;
        if (num_threads <= 1) return;
        if (!ccd_probed_) {
            ccd_cpus_ = detect_local_ccd_cpus(max_threads_);
            ccd_probed_ = true;
        }
        const bool can_pin = static_cast<int>(ccd_cpus_.size()) >= num_threads;
        if (started_ < num_threads) {
            for (int t = started_; t < num_threads; ++t) {
                workers_[static_cast<std::size_t>(t)] = std::thread([this, t]() { worker_main(t); });
            }
            started_ = num_threads;
        }
        prev_master_mask_ = (can_pin && ccd_cpus_[0] >= 0) ? pin_thread_to_cpu(ccd_cpus_[0]) : 0;
        {
            std::lock_guard<std::mutex> lk(park_mu_);
            pin_enabled_ = can_pin;
            parking_.store(false, std::memory_order_release);
            active_threads_.store(num_threads, std::memory_order_release);
            awake_gen_.fetch_add(1, std::memory_order_release);
        }
        park_cv_.notify_all();
        for (int t = 1; t < num_threads; ++t) {
            par_spin_wait([&]() noexcept {
                return worker_ready_[static_cast<std::size_t>(t)].val.load(std::memory_order_acquire);
            });
        }
    }

    void leave_active() noexcept {
        if (cur_threads_ <= 1) return;
        parking_.store(true, std::memory_order_release);
        fn_ = nullptr;
        arg_ = nullptr;
        const uint64_t next = epoch_.load(std::memory_order_relaxed) + 1;
        epoch_.store(next, std::memory_order_release);
        for (int t = 1; t < cur_threads_; ++t) {
            par_spin_wait([&]() noexcept {
                return !worker_ready_[static_cast<std::size_t>(t)].val.load(std::memory_order_acquire);
            });
        }
        if (prev_master_mask_ != 0) {
            restore_thread_affinity(prev_master_mask_);
            prev_master_mask_ = 0;
        }
        cur_threads_ = 1;
    }

    void dispatch(void (*fn)(void*, int, int), void* arg) {
        const int nt = cur_threads_;
        if (nt <= 1) {
            fn(arg, 0, 1);
            return;
        }
        fn_ = fn;
        arg_ = arg;
        const uint64_t next = epoch_.load(std::memory_order_relaxed) + 1;
        epoch_.store(next, std::memory_order_release);
        fn(arg, 0, nt);
        for (int t = 1; t < nt; ++t) {
            par_spin_wait([&]() noexcept {
                return worker_done_[static_cast<std::size_t>(t)].val.load(std::memory_order_acquire) == next;
            });
        }
    }

private:
    struct alignas(wave_line) PaddedU64 {
        std::atomic<uint64_t> val{0};
    };
    struct alignas(wave_line) PaddedBool {
        std::atomic<bool> val{false};
    };

    void worker_main(int tid) {
        start_wave_worker();
        uint64_t my_awake = 0;
        for (;;) {
            bool do_pin = false;
            {
                std::unique_lock<std::mutex> lk(park_mu_);
                park_cv_.wait(lk, [&]() {
                    return shutdown_.load(std::memory_order_acquire) ||
                           (awake_gen_.load(std::memory_order_acquire) != my_awake &&
                            tid < active_threads_.load(std::memory_order_acquire) &&
                            !parking_.load(std::memory_order_acquire));
                });
                if (shutdown_.load(std::memory_order_acquire)) return;
                my_awake = awake_gen_.load(std::memory_order_acquire);
                do_pin = pin_enabled_;
            }
            const uint64_t prev_mask =
                (do_pin && tid < static_cast<int>(ccd_cpus_.size()) && ccd_cpus_[static_cast<std::size_t>(tid)] >= 0)
                    ? pin_thread_to_cpu(ccd_cpus_[static_cast<std::size_t>(tid)])
                    : 0;
            uint64_t seen_ep = epoch_.load(std::memory_order_acquire);
            worker_done_[static_cast<std::size_t>(tid)].val.store(seen_ep, std::memory_order_release);
            worker_ready_[static_cast<std::size_t>(tid)].val.store(true, std::memory_order_release);
            for (;;) {
                uint64_t ep = seen_ep;
                par_spin_wait([&]() noexcept {
                    ep = epoch_.load(std::memory_order_acquire);
                    return ep != seen_ep;
                });
                seen_ep = ep;
                if (shutdown_.load(std::memory_order_acquire)) {
                    if (prev_mask != 0) restore_thread_affinity(prev_mask);
                    worker_ready_[static_cast<std::size_t>(tid)].val.store(false, std::memory_order_release);
                    return;
                }
                if (parking_.load(std::memory_order_acquire)) {
                    if (prev_mask != 0) restore_thread_affinity(prev_mask);
                    worker_ready_[static_cast<std::size_t>(tid)].val.store(false, std::memory_order_release);
                    break;
                }
                auto f = fn_;
                void* a = arg_;
                const int nt = active_threads_.load(std::memory_order_relaxed);
                if (f) f(a, tid, nt);
                worker_done_[static_cast<std::size_t>(tid)].val.store(ep, std::memory_order_release);
            }
        }
    }

    int max_threads_ = 1;
    int started_ = 1;
    int cur_threads_ = 1;
    bool ccd_probed_ = false;
    bool pin_enabled_ = false;
    uint64_t prev_master_mask_ = 0;
    std::vector<int> ccd_cpus_;
    std::array<std::thread, kMaxThreads> workers_{};
    std::mutex park_mu_;
    std::condition_variable park_cv_;
    alignas(wave_line) std::atomic<uint64_t> awake_gen_{0};
    alignas(wave_line) std::atomic<int> active_threads_{1};
    alignas(wave_line) std::atomic<bool> parking_{true};
    alignas(wave_line) std::atomic<bool> shutdown_{false};
    alignas(wave_line) std::atomic<uint64_t> epoch_{0};
    void (*fn_)(void*, int, int) = nullptr;
    void* arg_ = nullptr;
    std::array<PaddedU64, kMaxThreads> worker_done_{};
    std::array<PaddedBool, kMaxThreads> worker_ready_{};
};

// Self-contained base-16 monotone radix heap with exact O(1) peek_min() (including O(1) low_
// min-heap top). Keeps astar_heap.hpp untouched while providing fast epoch cutoff checks.
class ShardedRadixHeap {
public:
    void clear() {
        uint16_t cm = chunk_mask_;
        chunk_mask_ = 0;
        while (cm != 0) {
            const unsigned c = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(cm)));
            cm = static_cast<uint16_t>(cm & (cm - 1u));
            unsigned dm = digit_mask_[c];
            digit_mask_[c] = 0;
            while (dm != 0) {
                const unsigned d = static_cast<unsigned>(std::countr_zero(dm));
                dm &= dm - 1u;
                buckets_[c][d].extra.clear();
            }
        }
        b0_count_ = 0;
        low_.clear();
        last_ = 0;
        size_ = 0;
    }

    bool empty() const { return size_ == 0; }
    std::size_t size() const { return size_; }

    uint64_t peek_min() const {
        if (!low_.empty()) return low_.front();
        if (b0_count_ != 0) return last_;
        if (chunk_mask_ == 0) return UINT64_MAX;
        const unsigned c = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(chunk_mask_)));
        const unsigned d = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(digit_mask_[c])));
        return buckets_[c][d].min_key;
    }

    void push(uint64_t k) {
        ++size_;
        if (k < last_) {
            low_push(k);
        } else if (k == last_) {
            ++b0_count_;
        } else {
            insert_gt(k);
        }
    }

    uint64_t pop() {
        --size_;
        if (!low_.empty()) return low_pop();
        if (b0_count_ != 0) {
            --b0_count_;
            return last_;
        }
        const unsigned c = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(chunk_mask_)));
        uint16_t dm = digit_mask_[c];
        const unsigned d = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(dm)));
        dm = static_cast<uint16_t>(dm & (dm - 1u));
        digit_mask_[c] = dm;
        if (dm == 0) chunk_mask_ = static_cast<uint16_t>(chunk_mask_ & (chunk_mask_ - 1u));

        Bucket& from = buckets_[c][d];
        const uint64_t m = from.min_key;
        last_ = m;
        if (from.extra.empty()) return m;
        if (c == 0) {
            b0_count_ += from.extra.size();
            from.extra.clear();
            return m;
        }
        const uint64_t* const data = from.extra.data();
        const std::size_t n = from.extra.size();
        if (n == 1) {
            const uint64_t k = data[0];
            from.extra.clear();
            if (k == m) ++b0_count_;
            else insert_gt(k);
            return m;
        }
        uint16_t cm = chunk_mask_;
        for (std::size_t i = 0; i < n; ++i) {
            const uint64_t k = data[i];
            if (k == m) {
                ++b0_count_;
            } else {
                const unsigned bit = 63u - static_cast<unsigned>(std::countl_zero(k ^ m));
                const unsigned nc = bit >> 2;
                const unsigned nd = static_cast<unsigned>((k >> (nc << 2)) & 15u);
                const uint16_t dbit = static_cast<uint16_t>(1u << nd);
                Bucket& dst = buckets_[nc][nd];
                if ((digit_mask_[nc] & dbit) == 0) {
                    dst.min_key = k;
                    digit_mask_[nc] |= dbit;
                    cm |= static_cast<uint16_t>(1u << nc);
                } else {
                    const uint64_t cur = dst.min_key;
                    dst.min_key = k < cur ? k : cur;
                    dst.extra.push_back(k < cur ? cur : k);
                }
            }
        }
        chunk_mask_ = cm;
        from.extra.clear();
        return m;
    }

private:
    struct Bucket {
        uint64_t min_key = 0;
        std::vector<uint64_t> extra;
    };

    void low_push(uint64_t k) {
        std::size_t i = low_.size();
        low_.push_back(k);
        while (i > 0) {
            const std::size_t up = (i - 1) / 4;
            if (low_[up] <= k) break;
            low_[i] = low_[up];
            i = up;
        }
        low_[i] = k;
    }

    uint64_t low_pop() {
        const uint64_t top = low_.front();
        const uint64_t last = low_.back();
        low_.pop_back();
        const std::size_t n = low_.size();
        if (n == 0) return top;
        const uint64_t* v = low_.data();
        std::size_t i = 0;
        for (;;) {
            const std::size_t c = 4 * i + 1;
            if (c >= n) break;
            std::size_t m = c;
            uint64_t mv = v[c];
            const std::size_t end = std::min(n, c + 4);
            for (std::size_t j = c + 1; j < end; ++j) {
                if (v[j] < mv) {
                    m = j;
                    mv = v[j];
                }
            }
            if (last <= mv) break;
            low_[i] = mv;
            i = m;
        }
        low_[i] = last;
        return top;
    }

    void insert_gt(uint64_t k) {
        const unsigned bit = 63u - static_cast<unsigned>(std::countl_zero(k ^ last_));
        const unsigned c = bit >> 2;
        const unsigned d = static_cast<unsigned>((k >> (c << 2)) & 15u);
        const uint16_t dbit = static_cast<uint16_t>(1u << d);
        Bucket& b = buckets_[c][d];
        if ((digit_mask_[c] & dbit) == 0) {
            b.min_key = k;
            digit_mask_[c] |= dbit;
            chunk_mask_ |= static_cast<uint16_t>(1u << c);
        } else {
            const uint64_t cur = b.min_key;
            b.min_key = k < cur ? k : cur;
            b.extra.push_back(k < cur ? cur : k);
        }
    }

    uint64_t last_ = 0;
    std::size_t size_ = 0;
    std::size_t b0_count_ = 0;
    uint16_t chunk_mask_ = 0;
    uint16_t digit_mask_[16] = {};
    std::vector<uint64_t> low_;
    Bucket buckets_[16][16];
};

// Reusable per-context state for single-CCD Q = 8 sharded-ownership deterministic Epoch-KBFS.
// Lazily allocated on Ctx only when a solo search crosses the parallel expansion threshold.
struct ShardedSearchState {
    static constexpr int kShards = 8;
    static constexpr int kPopPerShard = 32;
    static constexpr float kDeltaF = 1.5f;
    static constexpr long long kDefaultThreshold = 100'000LL;

    static int shard_of_2d(int x, int y) noexcept {
        const uint32_t bx = static_cast<uint32_t>(x >> 3);
        const uint32_t by = static_cast<uint32_t>(y);
        return static_cast<int>((((by * 0x9E3779B1u) + (bx * 0x85EBCA77u)) >> 29) & static_cast<uint32_t>(kShards - 1));
    }

    struct CandMove {
        int32_t nb;
        int32_t parent;
        float ng;
        float fn;
        uint8_t dir;
        uint8_t since_via;
        uint16_t pad;
    };
    static_assert(sizeof(CandMove) == 20, "compact CandMove");

    struct ColdNode {
        int l, x, y;
    };
    struct SiteWrite {
        int x, y, occ;
    };

    struct alignas(wave_line) Shard {
        ShardedRadixHeap heap;
        std::array<std::vector<CandMove>, kShards> inbox;
        std::array<int, kPopPerShard> popped{};
        int n_popped = 0;
        std::vector<ColdNode> cold_nodes;
        std::vector<SiteWrite> site_writes;
        std::vector<int> rekey_buf;
        QueryScratch qs;
        uint64_t min_key = UINT64_MAX;
        uint64_t best_goal = UINT64_MAX;
        long long exp_added = 0;
        long long exact_checks = 0;
        long long edge_lookups = 0;
        long long edge_misses = 0;
        long long via_checks = 0;
        bool met_edge = false;
        bool via_cache_invalid = false;
    };

    std::array<Shard, kShards> shards;

    void reset() {
        for (auto& s : shards) {
            s.heap.clear();
            for (auto& v : s.inbox) v.clear();
            s.n_popped = 0;
            s.cold_nodes.clear();
            s.site_writes.clear();
            s.rekey_buf.clear();
            s.min_key = UINT64_MAX;
            s.best_goal = UINT64_MAX;
            s.exp_added = 0;
            s.exact_checks = 0;
            s.edge_lookups = 0;
            s.edge_misses = 0;
            s.via_checks = 0;
            s.met_edge = false;
            s.via_cache_invalid = false;
        }
    }
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

}  // namespace kr::detail
