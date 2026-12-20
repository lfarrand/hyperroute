// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: Shared RepairOverlay setup, RAII scope guard, and statistics-replay helpers
// deduplicated across parallel endgame, parallel second chance, and parallel rip-up repair
// (plan item 95).

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace kr::detail {

struct RepairOverlayConfig {
    std::size_t net_count = 0;
    std::size_t blk_count = 0;
    bool hard = true;
    float pres = 0.0f;
    bool penalised = false;
    double via_cost = -1.0;
    long long base_total_routed = 0;
    long long budget_rem = 0;
    std::size_t my_k = 0;
    const std::atomic<std::size_t>* cancel_at = nullptr;
    bool clear_marks_on_exit = true;
    bool reset_mono_heur = true;
};

template <class SpecSeen, class SearchRec, class SearchRepeats, class LegalityCounts, class TargetFailureCounts,
          std::size_t NCounts>
struct OverlayRunStats {
    bool completed = false;
    long long stamps = 0;
    long long conflict_calls = 0;
    uint32_t forbid_seq = 0;
    std::array<long long, NCounts> counts{};
    SearchRepeats rep{};
    LegalityCounts legality{};
    TargetFailureCounts target_failures{};
    std::vector<SpecSeen> seen;
    std::vector<SearchRec> top;
};

template <class RepairOverlay, class RepairBox>
inline void init_repair_overlay(RepairOverlay& ov, const RepairOverlayConfig& cfg) {
    ov.init(cfg.net_count, cfg.blk_count);
    ov.hard = cfg.hard;
    ov.pres = cfg.pres;
    ov.penalised = cfg.penalised;
    ov.via_cost = cfg.via_cost;
    ov.epoch = 1;
    ov.base_total_routed = cfg.base_total_routed;
    ov.budget_rem = cfg.budget_rem;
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
    ov.my_k = cfg.my_k;
    ov.cancel_at = cfg.cancel_at;
}

template <class Ctx, class RepairOverlay, class RepairBox, class SpecCountMember, std::size_t NCounts,
          class ClearMarksFn, class ClearOvFn, class RecycleFn>
class RepairOverlayScope {
public:
    RepairOverlayScope(Ctx& cx, const RepairOverlayConfig& cfg, const SpecCountMember* spec_counts,
                       ClearMarksFn clear_marks_fn, ClearOvFn clear_ov_fn, RecycleFn recycle_fn)
        : cx_(cx),
          spec_counts_(spec_counts),
          clear_marks_fn_(std::move(clear_marks_fn)),
          clear_ov_fn_(std::move(clear_ov_fn)),
          recycle_fn_(std::move(recycle_fn)),
          clear_marks_on_exit_(cfg.clear_marks_on_exit) {
        if (!cx_.repair_ov) cx_.repair_ov = std::make_unique<RepairOverlay>();
        ov_ = cx_.repair_ov.get();
        init_repair_overlay<RepairOverlay, RepairBox>(*ov_, cfg);

        for (std::size_t i = 0; i < NCounts; ++i) {
            before_[i] = cx_.*(spec_counts_[i]);
            cx_.*(spec_counts_[i]) = 0;
        }
        rep0_ = cx_.rep;
        leg0_ = cx_.legality;
        tf0_ = cx_.target_failures;
        prev_spec_record_ = cx_.spec_record;
        prev_concurrent_ = cx_.concurrent;
        prev_clipped_ = cx_.clipped;
        prev_clip_failed_ = cx_.clip_failed;

        cx_.rep = {};
        cx_.legality = {};
        cx_.target_failures = {};
        cx_.spec_seen.clear();
        cx_.spec_top.clear();
        cx_.spec_record = true;
        cx_.concurrent = false;
        cx_.clipped = false;
        cx_.clip_failed = false;
        cx_.hcache_valid = false;
        if (cfg.reset_mono_heur) {
            cx_.heur_mono_valid = false;
            cx_.fheur_mono_valid = false;
            cx_.route_pad = -1;
        }
        cx_.occ_epoch = -1;
        cx_.ov = ov_;
    }

    RepairOverlayScope(const RepairOverlayScope&) = delete;
    RepairOverlayScope& operator=(const RepairOverlayScope&) = delete;

    RepairOverlay& overlay() noexcept { return *ov_; }
    const RepairOverlay& overlay() const noexcept { return *ov_; }

    template <class Stats>
    void capture_stats(Stats& out) {
        out.completed = true;
        out.stamps = ov_->stamps;
        out.conflict_calls = ov_->conflict_calls;
        out.forbid_seq = ov_->forbid_seq;
        for (std::size_t i = 0; i < NCounts; ++i) out.counts[i] = cx_.*(spec_counts_[i]);
        out.rep = cx_.rep;
        out.legality = cx_.legality;
        out.target_failures = cx_.target_failures;
        out.seen.swap(cx_.spec_seen);
        out.top.swap(cx_.spec_top);
    }

    ~RepairOverlayScope() {
        if (clear_marks_on_exit_) clear_marks_fn_(cx_);
        for (std::size_t i = 0; i < NCounts; ++i) cx_.*(spec_counts_[i]) = before_[i];
        cx_.rep = rep0_;
        cx_.legality = leg0_;
        cx_.target_failures = tf0_;
        cx_.spec_seen.clear();
        cx_.spec_top.clear();
        cx_.spec_record = prev_spec_record_;
        cx_.concurrent = prev_concurrent_;
        cx_.clipped = prev_clipped_;
        cx_.clip_failed = prev_clip_failed_;
        clear_ov_fn_(cx_, *ov_);
        cx_.ov = nullptr;
        recycle_fn_(cx_);
    }

private:
    Ctx& cx_;
    RepairOverlay* ov_ = nullptr;
    const SpecCountMember* spec_counts_ = nullptr;
    ClearMarksFn clear_marks_fn_;
    ClearOvFn clear_ov_fn_;
    RecycleFn recycle_fn_;
    bool clear_marks_on_exit_ = true;
    std::array<long long, NCounts> before_{};
    decltype(Ctx::rep) rep0_{};
    decltype(Ctx::legality) leg0_{};
    decltype(Ctx::target_failures) tf0_{};
    bool prev_spec_record_ = false;
    bool prev_concurrent_ = false;
    bool prev_clipped_ = false;
    bool prev_clip_failed_ = false;
};

template <class RepairOverlay, class RepairBox, class Ctx, class SpecCountMember, std::size_t NCounts,
          class ClearMarksFn, class ClearOvFn, class RecycleFn>
inline auto make_repair_overlay_scope(Ctx& cx, const RepairOverlayConfig& cfg,
                                      const SpecCountMember (&spec_counts)[NCounts], ClearMarksFn&& clear_marks_fn,
                                      ClearOvFn&& clear_ov_fn, RecycleFn&& recycle_fn) {
    return RepairOverlayScope<Ctx, RepairOverlay, RepairBox, SpecCountMember, NCounts, std::decay_t<ClearMarksFn>,
                              std::decay_t<ClearOvFn>, std::decay_t<RecycleFn>>(
        cx, cfg, spec_counts, std::forward<ClearMarksFn>(clear_marks_fn), std::forward<ClearOvFn>(clear_ov_fn),
        std::forward<RecycleFn>(recycle_fn));
}

template <class RepairOverlay, class RepairBox, class Ctx, class SpecCountMember, std::size_t NCounts,
          class ClearMarksFn, class ClearOvFn, class RecycleFn>
inline auto make_repair_overlay_scope(Ctx& cx, const RepairOverlayConfig& cfg,
                                      const std::array<SpecCountMember, NCounts>& spec_counts,
                                      ClearMarksFn&& clear_marks_fn, ClearOvFn&& clear_ov_fn,
                                      RecycleFn&& recycle_fn) {
    return RepairOverlayScope<Ctx, RepairOverlay, RepairBox, SpecCountMember, NCounts, std::decay_t<ClearMarksFn>,
                              std::decay_t<ClearOvFn>, std::decay_t<RecycleFn>>(
        cx, cfg, spec_counts.data(), std::forward<ClearMarksFn>(clear_marks_fn), std::forward<ClearOvFn>(clear_ov_fn),
        std::forward<RecycleFn>(recycle_fn));
}

template <std::size_t NCounts, class Ctx, class Stats, class SpecCountMember, class ReplaySeenFn, class KeepTopFn>
inline long long replay_overlay_stats_impl(Ctx& dst_cx, const Stats& s, const SpecCountMember* spec_counts,
                                           uint32_t& repair_forbid_base, int profile_searches,
                                           long long& conflict_calls_out, long long* stamps_out,
                                           ReplaySeenFn&& replay_seen_fn, KeepTopFn&& keep_top_fn) {
    for (std::size_t i = 0; i < NCounts; ++i) dst_cx.*(spec_counts[i]) += s.counts[i];
    dst_cx.rep += s.rep;
    dst_cx.legality += s.legality;
    dst_cx.target_failures += s.target_failures;
    for (const auto& e : s.seen) replay_seen_fn(e, repair_forbid_base);
    repair_forbid_base += s.forbid_seq;
    if (profile_searches > 0) {
        for (const auto& rec : s.top) keep_top_fn(dst_cx.top, rec, static_cast<std::size_t>(profile_searches));
    }
    if (stamps_out) *stamps_out += s.stamps;
    conflict_calls_out += s.conflict_calls;
    return s.counts[0] + s.counts[4];
}

template <class Ctx, class Stats, class SpecCountMember, std::size_t NCounts, class ReplaySeenFn, class KeepTopFn>
inline long long replay_overlay_stats(Ctx& dst_cx, const Stats& s, const SpecCountMember (&spec_counts)[NCounts],
                                      uint32_t& repair_forbid_base, int profile_searches,
                                      long long& conflict_calls_out, long long* stamps_out,
                                      ReplaySeenFn&& replay_seen_fn, KeepTopFn&& keep_top_fn) {
    return replay_overlay_stats_impl<NCounts>(dst_cx, s, spec_counts, repair_forbid_base, profile_searches,
                                              conflict_calls_out, stamps_out,
                                              std::forward<ReplaySeenFn>(replay_seen_fn),
                                              std::forward<KeepTopFn>(keep_top_fn));
}

template <class Ctx, class Stats, class SpecCountMember, std::size_t NCounts, class ReplaySeenFn, class KeepTopFn>
inline long long replay_overlay_stats(Ctx& dst_cx, const Stats& s,
                                      const std::array<SpecCountMember, NCounts>& spec_counts,
                                      uint32_t& repair_forbid_base, int profile_searches,
                                      long long& conflict_calls_out, long long* stamps_out,
                                      ReplaySeenFn&& replay_seen_fn, KeepTopFn&& keep_top_fn) {
    return replay_overlay_stats_impl<NCounts>(dst_cx, s, spec_counts.data(), repair_forbid_base, profile_searches,
                                              conflict_calls_out, stamps_out,
                                              std::forward<ReplaySeenFn>(replay_seen_fn),
                                              std::forward<KeepTopFn>(keep_top_fn));
}

}  // namespace kr::detail
