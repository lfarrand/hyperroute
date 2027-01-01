// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Opt-in deterministic parallel portfolio search (plan item 78, Step MC6b).
//
// Runs N (2..16) independent deterministic routing configurations concurrently across available
// CPU cores and picks the single winning legal solution under a strict deterministic total order
// (portfolio_better). Attempt 0 is always the unmodified user baseline configuration, so a
// portfolio run can never regress below single-run quality on any board.
//
// Determinism invariant: because each attempt routes independently against the same immutable
// Board using HyperRoute's thread-count-independent engine and winner selection compares all N
// completed attempts in canonical index order (0..N-1), the winning RouteResult and emitted .ses
// are 100% bit-identical across any --threads count or concurrency cap.
#include "kr/live_view.hpp"
#include "kr/portfolio_pareto.hpp"
#include "kr/router.hpp"
#include "kr/checkpoint.hpp"
#include "page_alloc.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace kr {

namespace detail {
RouteResult route_board_single(const Board& board, const RouterOptions& opt);
RouteResult route_board_portfolio(const Board& board, const RouterOptions& opt);
}  // namespace detail

bool portfolio_better(const PortfolioAttemptReport& a, const PortfolioAttemptReport& b) {
    // 1. Cleanliness / feasibility: 0 violations strictly beats >0; fewer violations beats more.
    if (a.violations != b.violations) return a.violations < b.violations;
    // 2. Most connections routed.
    if (a.routed != b.routed) return a.routed > b.routed;
    // 3. Fewest vias.
    if (a.vias != b.vias) return a.vias < b.vias;
    // 4. Shortest total wirelength (quantized to 1 um so sub-nm FP noise never flips ties).
    auto quant_um = [](double mm) -> long long {
        if (!std::isfinite(mm)) return std::numeric_limits<long long>::max();
        return std::llround(mm * 1000.0);
    };
    const long long a_um = quant_um(a.track_mm);
    const long long b_um = quant_um(b.track_mm);
    if (a_um != b_um) return a_um < b_um;
    // 5. Canonical tie-breaker: lower attempt index wins (strict total order).
    return a.index < b.index;
}

namespace {

constexpr int kMaxPortfolioSize = 16;

struct PortfolioSpec {
    std::string label;
    RouterOptions opt;
};

// Build the deterministic configuration for portfolio attempt `idx` (0 <= idx < 16) from `base`.
// Attempt 0 is ALWAYS the exact unmodified user baseline (apart from thread/scratch/logging
// orchestration that never changes routes).
PortfolioSpec make_portfolio_spec(const RouterOptions& base, int idx) {
    PortfolioSpec spec;
    spec.opt = base;
    spec.opt.portfolio = 1;  // never recurse
    // Worker attempts run silently; the orchestrator owns logging, watchdog, and serialized
    // deterministic checkpoint delivery.
    spec.opt.verbose = false;
    spec.opt.log = nullptr;
    spec.opt.progress = nullptr;
    spec.opt.checkpoint = false;
    spec.opt.on_checkpoint = nullptr;
    spec.opt.watchdog_log = nullptr;
    spec.opt.watchdog_s = 0.0;
    spec.opt.live = false;
    if (base.live_view || base.live_stop_source) {
        // Share the pass-boundary stop signal across all attempts so every attempt uses the
        // same boundary latch and best-pass restoration, while only attempt 0 publishes snapshots.
        spec.opt.live_stop_source = base.live_stop_source ? base.live_stop_source : base.live_view;
        if (idx > 0) spec.opt.live_view = nullptr;
    }

    auto enable_wide = [&]() {
        const bool was_wide = base.wide_batch;
        spec.opt.wide_batch = true;
        if (!was_wide && spec.opt.max_iterations == 40) spec.opt.max_iterations = 20;
    };

    switch (idx) {
        case 0:
            spec.label = base.crowded_source ? "crowded-source" : "baseline";
            break;
        case 1:
            if (base.crowded_source) {
                spec.label = "standard-source";
                spec.opt.crowded_source = false;
                break;
            }
            spec.label = base.escape_planner ? "no-escape-planner" : "escape-planner";
            spec.opt.escape_planner = !base.escape_planner;
            break;
        case 2:
            spec.label = base.convergence.soft_margin ? "exact-margin" : "soft-margin";
            spec.opt.convergence.soft_margin = !base.convergence.soft_margin;
            break;
        case 3:
            if (base.wide_batch) {
                spec.label = "sequential";
                spec.opt.wide_batch = false;
            } else {
                spec.label = "wide-batch";
                enable_wide();
            }
            break;
        case 4:
            spec.label = "escape-soft-margin";
            spec.opt.escape_planner = true;
            spec.opt.convergence.soft_margin = true;
            break;
        case 5:
            spec.label = "two-phase";
            spec.opt.convergence.two_phase = true;
            spec.opt.pres_growth = 1.85;
            spec.opt.hist_increment = 0.55;
            break;
        case 6:
            spec.label = "slow-ramp-hist";
            spec.opt.pres_growth = 1.5;
            spec.opt.hist_increment = 0.7;
            spec.opt.repair_bar_locked = true;
            break;
        case 7:
            spec.label = "big-partial-order";
            spec.opt.convergence.big_partial = 16;
            spec.opt.convergence.conflict_order = true;
            break;
        case 8:
            spec.label = "hv-dir-soft-margin";
            spec.opt.layer_direction_cost = 0.35;
            spec.opt.convergence.soft_margin = true;
            break;
        case 9:
            spec.label = "fast-ramp-order";
            spec.opt.pres_growth = 2.0;
            spec.opt.hist_increment = 0.35;
            spec.opt.convergence.conflict_order = true;
            break;
        case 10:
            spec.label = "wide-escape";
            enable_wide();
            spec.opt.escape_planner = true;
            break;
        case 11:
            spec.label = "spread-repair";
            spec.opt.convergence.history_spread = true;
            spec.opt.repair_bar_locked = true;
            spec.opt.repair_rounds = std::max(spec.opt.repair_rounds, 5);
            break;
        case 12:
            spec.label = "low-via-soft-margin";
            spec.opt.via_cost = 6.0;
            spec.opt.convergence.soft_margin = true;
            spec.opt.pres_growth = 1.55;
            spec.opt.hist_increment = 0.65;
            break;
        case 13:
            spec.label = "hv-dir-escape";
            spec.opt.layer_direction_cost = 0.5;
            spec.opt.escape_planner = true;
            spec.opt.pres_growth = 1.6;
            spec.opt.hist_increment = 0.6;
            break;
        case 14:
            spec.label = "tail-partial-order";
            spec.opt.convergence.tail_partial = 12;
            spec.opt.convergence.conflict_order = true;
            spec.opt.pres_growth = 1.5;
            spec.opt.hist_increment = 0.7;
            break;
        case 15:
        default:
            spec.label = "wide-soft-margin";
            enable_wide();
            spec.opt.convergence.soft_margin = true;
            break;
    }
    return spec;
}

// Compute how many portfolio attempts may run concurrently without exhausting host RAM on
// constrained CI runners (<= 8 GiB) while keeping full concurrency on high-RAM workstations.
// Changing concurrency never alters the routed copper or winner selection.
int choose_concurrency(const Board& board, int portfolio_size, int total_threads) {
    int limit = std::min(portfolio_size, std::max(1, total_threads));
    if (limit <= 1) return 1;
    const detail::SystemMemorySnapshot mem = detail::sample_system_memory();
    if (mem.valid && mem.avail_phys_bytes > 0) {
        // Conservative per-attempt footprint estimate: small/synthetic boards take <256 MiB,
        // medium boards ~768 MiB, large multi-layer boards (coldfire/video/ulx3s) up to ~2 GiB.
        const std::size_t pads = board.pads.size();
        const std::uint64_t per_attempt_bytes =
            pads > 400 ? (std::uint64_t{2048} << 20)
                       : (pads > 120 ? (std::uint64_t{768} << 20) : (std::uint64_t{256} << 20));
        // Reserve 25% of available RAM as headroom.
        const std::uint64_t usable_bytes = (mem.avail_phys_bytes / 4) * 3;
        const std::uint64_t ram_limit = std::max<std::uint64_t>(1, usable_bytes / per_attempt_bytes);
        limit = static_cast<int>(std::min<std::uint64_t>(static_cast<std::uint64_t>(limit), ram_limit));
    }
    return std::max(1, limit);
}

}  // namespace

RouteResult detail::route_board_portfolio(const Board& board, const RouterOptions& opt) {
    const auto t0 = detail::router_clock_now(opt);
    const int n = std::clamp(opt.portfolio, 1, kMaxPortfolioSize);
    if (n <= 1) return detail::route_board_single(board, opt);

    const int hw = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
    const int total_threads = opt.threads > 0 ? opt.threads : hw;
    const int max_concurrent = choose_concurrency(board, n, total_threads);
    const int attempt_threads = std::max(1, total_threads / max_concurrent);
    const double attempt_scratch_mb = std::max(64.0, opt.max_scratch_mb / static_cast<double>(max_concurrent));

    std::vector<PortfolioSpec> specs;
    specs.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        PortfolioSpec s = make_portfolio_spec(opt, i);
        s.opt.threads = attempt_threads;
        s.opt.max_scratch_mb = attempt_scratch_mb;
        if (max_concurrent > 1 && s.opt.speculate == 0) s.opt.speculate = 1;
        specs.push_back(std::move(s));
    }

    std::vector<RouteResult> results(static_cast<std::size_t>(n));
    std::vector<PortfolioAttemptReport> reports(static_cast<std::size_t>(n));
    std::vector<std::uint8_t> completed(static_cast<std::size_t>(n), 0);
    const LiveViewServer* stop_src = opt.live_stop_source ? opt.live_stop_source : opt.live_view;
    std::atomic<bool> cancel_latched{false};
    auto portfolio_cancelled = [&]() -> bool {
        if (cancel_latched.load(std::memory_order_relaxed)) return true;
        if (detail::router_time_expired(opt)) {
            cancel_latched.store(true, std::memory_order_relaxed);
            return true;
        }
        if (stop_src && stop_src->stop_requested()) {
            cancel_latched.store(true, std::memory_order_relaxed);
            return true;
        }
        if (opt.cancel && opt.cancel()) {
            cancel_latched.store(true, std::memory_order_relaxed);
            return true;
        }
        return false;
    };
    if (opt.cancel) {
        for (auto& s : specs) {
            s.opt.cancel = [&opt, &cancel_latched]() {
                if (cancel_latched.load(std::memory_order_relaxed)) return true;
                if (opt.cancel && opt.cancel()) {
                    cancel_latched.store(true, std::memory_order_relaxed);
                    return true;
                }
                return false;
            };
        }
    }
    std::atomic<int> next_idx{0};
    std::mutex err_mu;
    std::mutex emit_mu;
    int next_emit = 0;
    int running_best = -1;
    int completed_count = 0;
    std::exception_ptr first_exc;

    // Persist intermediate improving checkpoints from the canonical baseline attempt (attempt 0)
    // through `emit_mu`. Because `completed[0]` stays 0 until attempt 0 finishes, `next_emit`
    // cannot advance past 0 while attempt 0 is running, guaranteeing both zero concurrent
    // callback calls and a 100% deterministic `1t == Nt` callback sequence.
    if (opt.checkpoint && opt.on_checkpoint && !specs.empty()) {
        specs[0].opt.checkpoint = true;
        const std::string base_prefix = "portfolio:" + specs[0].label + "/";
        specs[0].opt.on_checkpoint = [&emit_mu, &opt, base_prefix](const RouteResult& snap, const std::string& stage,
                                                                   int pass) {
            if (stage == "verify") return;  // final attempt-0 delivery happens cleanly as "portfolio:baseline"
            std::lock_guard<std::mutex> lk(emit_mu);
            if (stage == "invalidate") {
                opt.on_checkpoint(snap, stage, pass);
                return;
            }
            opt.on_checkpoint(snap, base_prefix + stage, pass);
        };
    }

    std::unique_ptr<ProgressWatchdog> watchdog;
    if (opt.watchdog_s > 0.0 && opt.watchdog_log) {
        watchdog = std::make_unique<ProgressWatchdog>(opt.watchdog_s, opt.watchdog_log, /*start_thread=*/true,
                                                      ProgressWatchdog::Clock::now(), "portfolio", 0);
        watchdog->record_commit("", 0, n);
    }

    auto run_attempt = [&](int i) {
        const auto& spec = specs[static_cast<std::size_t>(i)];
        RouteResult r = detail::route_board_single(board, spec.opt);
        // Independent exact verification against the user's exact clearance rules.
        const std::vector<Violation> viols = verify_routes(board, r, opt);
        PortfolioAttemptReport rep;
        rep.index = i;
        rep.label = spec.label;
        rep.routed = r.connections_routed;
        rep.connections = r.connections;
        rep.violations = static_cast<int>(viols.size());
        rep.vias = r.audit.vias;
        rep.track_mm = r.audit.track_mm;
        rep.expansions = r.expansions;
        rep.seconds = r.seconds;
        rep.stopped_early = r.stopped_early;
        results[static_cast<std::size_t>(i)] = std::move(r);
        reports[static_cast<std::size_t>(i)] = std::move(rep);
        // Serialize checkpoint delivery in canonical attempt order (0..n-1) so ties always
        // resolve deterministically by lower attempt index regardless of completion order.
        std::lock_guard<std::mutex> lk(emit_mu);
        completed[static_cast<std::size_t>(i)] = 1;
        ++completed_count;
        if (watchdog) watchdog->record_commit(spec.label, completed_count, n);
        if (opt.on_checkpoint) {
            while (next_emit < n && completed[static_cast<std::size_t>(next_emit)]) {
                const int idx = next_emit++;
                if (running_best < 0 ||
                    portfolio_better(reports[static_cast<std::size_t>(idx)],
                                     reports[static_cast<std::size_t>(running_best)])) {
                    running_best = idx;
                    opt.on_checkpoint(results[static_cast<std::size_t>(idx)],
                                      "portfolio:" + reports[static_cast<std::size_t>(idx)].label, idx + 1);
                }
            }
        }
    };

    auto worker = [&]() {
        while (true) {
            const int i = next_idx.fetch_add(1, std::memory_order_relaxed);
            if (i >= n) break;
            // Always execute attempt 0 so at least one real result is produced; skip unstarted
            // queued attempts once Stop or cooperative cancel has been requested.
            if (i > 0 && portfolio_cancelled()) continue;
            try {
                run_attempt(i);
            } catch (...) {
                std::lock_guard<std::mutex> lk(err_mu);
                if (!first_exc) first_exc = std::current_exception();
                return;
            }
        }
    };

    if (max_concurrent <= 1) {
        worker();
    } else {
        struct ThreadJoiner {
            std::vector<std::thread> threads;
            ~ThreadJoiner() {
                for (auto& th : threads)
                    if (th.joinable()) th.join();
            }
        } joiner;
        joiner.threads.reserve(static_cast<std::size_t>(max_concurrent - 1));
        for (int t = 1; t < max_concurrent; ++t) joiner.threads.emplace_back(worker);
        worker();
    }
    if (watchdog) watchdog->stop();
    if (first_exc) std::rethrow_exception(first_exc);

    int best_idx = 0;
    int best_kept_pos = 0;
    bool any_stopped_early = false;
    bool have_best = false;
    std::vector<PortfolioAttemptReport> kept_reports;
    kept_reports.reserve(static_cast<std::size_t>(n));
    std::string first_tl_phase;
    for (int i = 0; i < n; ++i) {
        if (!completed[static_cast<std::size_t>(i)]) continue;
        const auto& rep = reports[static_cast<std::size_t>(i)];
        any_stopped_early = any_stopped_early || rep.stopped_early;
        if (first_tl_phase.empty() && !results[static_cast<std::size_t>(i)].time_limit_phase.empty())
            first_tl_phase = results[static_cast<std::size_t>(i)].time_limit_phase;
        const int kept_pos = static_cast<int>(kept_reports.size());
        if (!have_best || portfolio_better(rep, reports[static_cast<std::size_t>(best_idx)])) {
            best_idx = i;
            best_kept_pos = kept_pos;
            have_best = true;
        }
        kept_reports.push_back(rep);
    }

    if (opt.on_portfolio_choice) {
        // Each completed attempt has already passed through verify_routes above.
        // Check connectivity before filtering so a broken route cannot dominate a sound one.
        std::vector<PortfolioCandidate> candidates;
        for (const auto& rep : kept_reports) {
            const auto& result = results[static_cast<std::size_t>(rep.index)];
            candidates.push_back({rep, !rep.stopped_early && rep.violations == 0 &&
                                       portfolio_copper_connected(board, result)});
        }
        const PortfolioPareto menu(candidates);
        for (auto choice : menu.frontier()) {
            choice.is_default_selection = choice.attempt_index == best_idx;
            opt.on_portfolio_choice(choice, results[static_cast<std::size_t>(choice.attempt_index)]);
        }
    }

    RouteResult winner = std::move(results[static_cast<std::size_t>(best_idx)]);
    winner.seconds = std::chrono::duration<double>(detail::router_clock_now(opt) - t0).count();
    winner.stopped_early =
        any_stopped_early || cancel_latched.load(std::memory_order_relaxed) || (stop_src && stop_src->stop_requested());
    if (winner.time_limit_phase.empty()) {
        if (!first_tl_phase.empty()) winner.time_limit_phase = first_tl_phase;
        else if (detail::router_time_expired(opt)) winner.time_limit_phase = "portfolio";
    }
    winner.workers = std::min(total_threads, max_concurrent * std::max(1, winner.workers));
    winner.portfolio.size = n;
    winner.portfolio.winner_index = best_kept_pos;
    winner.portfolio.winner_label = reports[static_cast<std::size_t>(best_idx)].label;
    winner.portfolio.attempts = std::move(kept_reports);

    const auto& win_rep = reports[static_cast<std::size_t>(best_idx)];
    const auto& base_rep = reports[0];
    std::ostringstream note;
    note << std::fixed << std::setprecision(2)
         << "portfolio: picked #" << win_rep.index << " (" << win_rep.label << ") of " << n
         << ": " << win_rep.routed << "/" << win_rep.connections << " routed, "
         << win_rep.violations << " violations, " << win_rep.vias << " vias, "
         << win_rep.track_mm << " mm (baseline #0: "
         << base_rep.routed << "/" << base_rep.connections << " routed, "
         << base_rep.vias << " vias, " << base_rep.track_mm << " mm)";
    winner.notes.push_back(note.str());

    if (opt.log) {
        opt.log(note.str());
        if (opt.verbose) {
            for (const auto& a : winner.portfolio.attempts) {
                std::ostringstream line;
                line << std::fixed << std::setprecision(2)
                     << "  attempt #" << a.index << " (" << a.label << "): "
                     << a.routed << "/" << a.connections << " routed, "
                     << a.violations << " violations, " << a.vias << " vias, "
                     << a.track_mm << " mm, " << a.expansions << " exp (" << a.seconds << " s)"
                     << (a.index == best_idx ? " [WINNER]" : "");
                opt.log(line.str());
            }
        }
    }

    return winner;
}

}  // namespace kr
