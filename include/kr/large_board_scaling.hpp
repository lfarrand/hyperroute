// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace kr {
struct PortfolioAttemptReport;

namespace detail {
class CoarseHeuristic;
class CoarseHeuristicView;

struct CoarseMemory {
    std::size_t shared_bytes, per_worker_bytes, total_16_worker_bytes;
};

// Full-window B=4 corner lattice. One cost pair per square in layer, row, column
// order. Zero bars the corresponding move. Vias are priced on the arrival
// layer of the forward search. Terminals are fine-grid node indices.
struct CoarseGrid {
    struct Cost {
        std::uint16_t step = 1, via = 0;
    };
    int layers, nx, ny;
    std::span<const Cost> costs;
    std::span<const int> goals, sources;
    std::uint32_t no_track_layers = 0;
};

class SharedCoarseHeuristicTable {
public:
    // Freeze once, before publishing. The caller supplies the dimensions used
    // for init. Reuse requires the same search (including window and cap).
    SharedCoarseHeuristicTable(CoarseHeuristic& dense, int layers, int nx, int ny);
    SharedCoarseHeuristicTable(const SharedCoarseHeuristicTable&) = delete;
    SharedCoarseHeuristicTable& operator=(const SharedCoarseHeuristicTable&) = delete;
    std::span<const float> distances() const noexcept { return values_; }
    // Resident table and views including capacity. Excludes allocator metadata,
    // input, build scratch, and the caller's thread stacks.
    CoarseMemory memory() const noexcept;

private:
    friend class CoarseHeuristicView;
    friend SharedCoarseHeuristicTable build_coarse_heuristic_sharded(const CoarseGrid&, int);
    SharedCoarseHeuristicTable(int layers, int nx, int ny, std::vector<float> values);
    int layers_, nx_, ny_, sx_, sy_;
    std::vector<float> values_;
};

// One per worker. The table must outlive the view. Four direct-mapped pages
// avoid sharing writable cache lines or allocating on the lookup path.
class CoarseHeuristicView {
public:
    explicit CoarseHeuristicView(const SharedCoarseHeuristicTable& table) : table_(table) {}
    CoarseHeuristicView(const SharedCoarseHeuristicTable&&) = delete;
    float lookup(int layer, int x, int y);

private:
    struct Page {
        std::size_t tag = static_cast<std::size_t>(-1);
        std::array<float, 256> cells;
    };
    const SharedCoarseHeuristicTable& table_;
    std::array<Page, 4> pages_{};
};

// Exhaustive, isotropic search with the router's default diagonal factor.
// Use the dense snapshot constructor for capped or directional searches.
SharedCoarseHeuristicTable build_coarse_heuristic_sharded(const CoarseGrid& grid, int num_shards);

// Each frontier contains independent units writing disjoint, indexed slots.
// Only commit may advance a seed, visit order, or expansion budget. It runs on
// the caller in attempt order after all units of that frontier have returned,
// and supplies the next width (zero ends the attempt). Worker IDs never enter
// routing decisions. Reports are final when the last frontier commits.
class PortfolioThreadPoolRebalancer {
public:
    struct Result {
        std::size_t reassigned_work_units = 0;
        int winner = -1;
    };
    using Work = std::function<void(std::size_t attempt, std::size_t unit)>;
    using Commit = std::function<std::size_t(std::size_t attempt, PortfolioAttemptReport&)>;
    static Result run(int workers, std::span<const std::size_t> widths,
                      std::span<PortfolioAttemptReport> reports, const Work& work, const Commit& commit);
};

struct RepairOverlayConfig {
    std::size_t nets, blocks;
    bool penalised = false;
    float pressure = 0;
    // Endgame waves account for expansions at replay. Supply a positive
    // budget to bound local reverse-clearance retries as well.
    long long budget = 0, base_routed = 0;
    std::size_t rank = 0;
    const std::atomic<std::size_t>* cancel_at = nullptr;
};

struct OverlayRetries {
    int searches, retries;
    bool exhausted;
};

// search returns whether the candidate gained connections. bar marks only
// new reverse-clearance hits. reset restores the seed but keeps the marks.
// As in second_chance_parallel, the first search counts towards kForbidRounds.
OverlayRetries run_overlay_retries(bool enabled, const std::function<bool()>& search,
                                   const std::function<int()>& bar, const std::function<void()>& reset);

// Ctx and its counter list are private to GridRouter. Deduce both at the
// call site. The cleanup callback owns the router's private flag, site,
// ov_clear and scratch recycling operations. It must not throw.
template<class Ctx, std::size_t N, class Cleanup>
class RepairOverlaySession {
    static_assert(N >= 5);
    using Overlay = std::remove_pointer_t<decltype(Ctx::ov)>;
    using Counter = long long Ctx::*;
    Ctx& cx_;
    const Counter (&counters_)[N];
    Cleanup cleanup_;
    std::array<long long, N> saved_{};
    decltype(Ctx::rep) rep_;
    decltype(Ctx::legality) legality_;
    decltype(Ctx::target_failures) failures_;
    decltype(Ctx::spec_attempts) attempts_;
    decltype(Ctx::spec_seen) seen_;
    decltype(Ctx::spec_top) top_;
    bool record_, concurrent_, clipped_, failed_;
    int pad_;
    bool captured_ = false;

    void begin_overlay(const RepairOverlayConfig& cfg) {
        if (cx_.ov || cx_.forbid_on) throw std::logic_error("nested repair overlay");
        if (!cx_.repair_ov) cx_.repair_ov = std::make_unique<Overlay>();
        auto& ov = *cx_.repair_ov;
        ov.init(cfg.nets, cfg.blocks);
        ov.hard = !cfg.penalised;
        ov.penalised = cfg.penalised;
        ov.pres = cfg.penalised ? cfg.pressure : 0.0f;
        ov.via_cost = -1.0;
        ov.epoch = 1;
        ov.starved = ov.aborted = false;
        ov.inner_denials = 0;
        ov.attempts = ov.reroutes = ov.locked_rejects = ov.many_rejects = ov.barred_searches = 0;
        ov.stamps = ov.conflict_calls = 0;
        ov.forbid_seq = 0;
        ov.result_box = {};
        cx_.ov = &ov;
    }

    void apply_guard_and_budget(const RepairOverlayConfig& cfg) {
        auto& ov = *cx_.ov;
        ov.base_total_routed = cfg.base_routed;
        ov.budget_rem = cfg.budget;
        ov.my_k = cfg.rank;
        ov.cancel_at = cfg.cancel_at;
        for (std::size_t i = 0; i < N; ++i) saved_[i] = std::exchange(cx_.*counters_[i], 0);
        cx_.rep = {};
        cx_.legality = {};
        cx_.target_failures = {};
        std::swap(attempts_, cx_.spec_attempts);
        seen_.swap(cx_.spec_seen);
        top_.swap(cx_.spec_top);
        cx_.spec_record = true;
        cx_.concurrent = cx_.clipped = cx_.clip_failed = false;
        cx_.hcache_valid = cx_.heur_mono_valid = cx_.fheur_mono_valid = false;
        cx_.route_pad = -1;
        cx_.occ_epoch = -1;
    }

public:
    struct Delta {
        std::array<long long, N> counts{};
        decltype(Ctx::rep) rep{};
        decltype(Ctx::legality) legality{};
        decltype(Ctx::target_failures) target_failures{};
        decltype(Ctx::spec_attempts) connections;
        decltype(Ctx::spec_seen) seen;
        decltype(Ctx::spec_top) top;
        long long stamps = 0, conflict_calls = 0;
        std::uint32_t forbid_seq = 0;
        bool completed = false;
    };

    RepairOverlaySession(Ctx& cx, const Counter (&counts)[N], const RepairOverlayConfig& cfg, Cleanup cleanup)
        : cx_(cx), counters_(counts), cleanup_(std::move(cleanup)), rep_(cx.rep), legality_(cx.legality),
          failures_(cx.target_failures), record_(cx.spec_record), concurrent_(cx.concurrent),
          clipped_(cx.clipped), failed_(cx.clip_failed), pad_(cx.route_pad) {
        begin_overlay(cfg);
        apply_guard_and_budget(cfg);
    }
    RepairOverlaySession(const RepairOverlaySession&) = delete;
    RepairOverlaySession& operator=(const RepairOverlaySession&) = delete;
    ~RepairOverlaySession() {
        for (std::size_t i = 0; i < N; ++i) cx_.*counters_[i] = saved_[i];
        cx_.rep = rep_;
        cx_.legality = legality_;
        cx_.target_failures = failures_;
        std::swap(attempts_, cx_.spec_attempts);
        seen_.swap(cx_.spec_seen);
        top_.swap(cx_.spec_top);
        cx_.spec_record = record_;
        cx_.concurrent = concurrent_;
        cx_.clipped = clipped_;
        cx_.clip_failed = failed_;
        cx_.route_pad = pad_;
        cx_.forbid_on = cx_.forbid_any = false;
        cx_.forbid_bars = 0;
        cx_.marks_net = -1;
        cx_.goal_hash = 0;
        auto& ov = *cx_.ov;
        ov.cancel_at = nullptr;
        cx_.ov = nullptr;
        cleanup_(cx_, ov);
    }

    OverlayRetries retry_reverse_clearance(bool enabled, const std::function<bool()>& search,
                                           const std::function<int()>& bar, const std::function<void()>& reset) {
        int calls = 0;
        auto result = run_overlay_retries(enabled, [&] {
            auto& ov = *cx_.ov;
            if (ov.cancelled()) ov.aborted = true;
            if (ov.aborted || ov.starved) return false;
            const auto spent = cx_.expansions + cx_.heur_expansions - cx_.known_fail_expansions;
            if (ov.budget_rem > 0 && spent >= ov.budget_rem) {
                ov.starved = true;
                ++ov.inner_denials;
                return false;
            }
            ++calls;
            return search();
        }, bar, reset);
        // A cancelled or denied invocation did not start a search.
        result.searches = calls;
        result.retries = calls > 0 ? calls - 1 : 0;
        return result;
    }

    Delta record_stats_delta() {
        if (std::exchange(captured_, true)) throw std::logic_error("overlay already recorded");
        const auto& ov = *cx_.ov;
        Delta d;
        d.completed = !ov.aborted && !ov.cancelled();
        for (std::size_t i = 0; i < N; ++i) d.counts[i] = cx_.*counters_[i];
        d.rep = cx_.rep;
        d.legality = cx_.legality;
        d.target_failures = cx_.target_failures;
        d.connections = std::move(cx_.spec_attempts);
        d.seen.swap(cx_.spec_seen);
        d.top.swap(cx_.spec_top);
        d.stamps = ov.stamps;
        d.conflict_calls = ov.conflict_calls;
        d.forbid_seq = ov.forbid_seq;
        return d;
    }

    // Only the coordinator replays deltas. Replay a consumed search even
    // when its candidate is rejected. Discard stale speculative work entirely.
    template<class Seen, class Top>
    static long long replay_or_rollback(Ctx& dst, const Counter (&counts)[N], Delta& d, bool consume,
                                        std::uint32_t& base, long long& stamps, long long& conflicts,
                                        Seen note_seen, Top keep_top) {
        if (!std::exchange(d.completed, false) || !consume) return 0;
        for (std::size_t i = 0; i < N; ++i) dst.*counts[i] += d.counts[i];
        dst.attempts.merge(d.connections);
        dst.rep += d.rep;
        dst.legality += d.legality;
        dst.target_failures += d.target_failures;
        for (const auto& e : d.seen) note_seen(e, e.forbid_on ? base + e.forbid_seq : 0u);
        base += d.forbid_seq;
        for (const auto& rec : d.top) keep_top(rec);
        stamps += d.stamps;
        conflicts += d.conflict_calls;
        return d.counts[0] + d.counts[4];
    }
};

}  // namespace detail
}  // namespace kr
