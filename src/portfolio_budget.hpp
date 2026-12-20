// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: Lock-free dynamic thread redistribution for --portfolio N (plan item 95).
//
// Tracks the active subset of portfolio attempts in a single 32-bit atomic mask and divides
// `total_threads` deterministically across the currently active attempts by canonical attempt
// index order. Because WorkerPool and SingleCcdPool query `share_for(attempt_idx)` only at wave
// boundaries, freed cores immediately accelerate remaining straggler attempts while every
// attempt's route, expansion count, and winner selection stay 100% deterministic (1t == 8t == 16t).

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>

namespace kr::detail {

class PortfolioThreadGovernor {
public:
    static constexpr int kMaxAttempts = 16;

    explicit PortfolioThreadGovernor(int total_threads) noexcept
        : total_threads_(std::max(1, total_threads)) {}

    int total_threads() const noexcept { return total_threads_; }

    void enter(int attempt_idx) noexcept {
        if (attempt_idx < 0 || attempt_idx >= kMaxAttempts) return;
        active_mask_.fetch_or(uint32_t{1} << static_cast<unsigned>(attempt_idx), std::memory_order_acq_rel);
    }

    void leave(int attempt_idx) noexcept {
        if (attempt_idx < 0 || attempt_idx >= kMaxAttempts) return;
        active_mask_.fetch_and(~(uint32_t{1} << static_cast<unsigned>(attempt_idx)), std::memory_order_acq_rel);
    }

    uint32_t active_mask() const noexcept { return active_mask_.load(std::memory_order_acquire); }

    int active_count() const noexcept { return std::popcount(active_mask()); }

    // Pure deterministic thread share for `attempt_idx` given an explicit active mask.
    static int share_for_mask(int total_threads, uint32_t mask, int attempt_idx) noexcept {
        const int tot = std::max(1, total_threads);
        if (attempt_idx < 0 || attempt_idx >= kMaxAttempts) return 1;
        const uint32_t bit = uint32_t{1} << static_cast<unsigned>(attempt_idx);
        const uint32_t effective = mask | bit;
        const int active = std::popcount(effective);
        const int base = tot / active;
        const int rem = tot % active;
        const int rank = std::popcount(effective & (bit - 1u));
        return std::max(1, base + (rank < rem ? 1 : 0));
    }

    int share_for(int attempt_idx) const noexcept {
        return share_for_mask(total_threads_, active_mask(), attempt_idx);
    }

    class Scope {
    public:
        Scope(PortfolioThreadGovernor& gov, int attempt_idx) noexcept
            : gov_(gov), idx_(attempt_idx) {
            gov_.enter(idx_);
        }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
        ~Scope() { gov_.leave(idx_); }

    private:
        PortfolioThreadGovernor& gov_;
        int idx_;
    };

private:
    int total_threads_ = 1;
    std::atomic<uint32_t> active_mask_{0};
};

}  // namespace kr::detail
