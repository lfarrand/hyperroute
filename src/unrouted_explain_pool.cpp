// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/unrouted_explain_pool.hpp"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

#include "router_internal.hpp"

namespace kr {

std::vector<ExplainBatch> group_explain_windows(const std::vector<ExplainWindow>& windows) {
    std::map<std::tuple<int, int, int>, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < windows.size(); ++i) {
        const auto& w = windows[i];
        groups[{w.columns, w.rows, w.layers}].push_back(i);
    }
    std::vector<ExplainBatch> batches;
    for (auto& [size, indices] : groups) {
        const auto [columns, rows, layers] = size;
        batches.push_back({{columns, rows, layers}, std::move(indices)});
    }
    return batches;
}

namespace grid_router {

void GridRouter::finish_explain_witness(const ExplainJob& job, const ExplainWitness& witness, UnroutedExplain& e) {
    const int net = job.net;
    const auto& [path, narrow, vias] = witness.path;
    if (path.empty()) {
        const WindowBoxUm board_window{center(0, 0).x, center(0, 0).y, center(nx_ - 1, ny_ - 1).x,
                                       center(nx_ - 1, ny_ - 1).y, nx_ > 0 && ny_ > 0};
        auto obs = explain_bare_board_obstacles(net, witness.pad, plans_[net].terms[witness.pad], job.tree);
        e.scoped_core = make_bare_board_no_path_explanation(board_window, std::move(obs));
        return;
    }
    if (partial_vias_active_) ctx_[0].last_path_vias = vias;
    explain_reverse(net, path, narrow, e);
    explain_scoped_window_core(net, witness.pad, job.tree, path, narrow, e, witness.cells);
    if (opt_.self_check) {
        ++self_.runs;
        if (e.conflict_cells == 0 && e.reverse_cells > 0) ++self_.forward_reverse;
    }
}

void GridRouter::explain_unrouted_nets(RouteResult& res,
                                       const std::vector<std::vector<std::vector<Vec2>>>* pre_smooth,
                                       const std::vector<std::size_t>* smoothed_wire_counts) {
    std::vector<ExplainJob> todo;
    for (std::size_t ni = 0; ni < b_.nets.size(); ++ni) {
        const NetPlan& p = plans_[ni];
        if (!p.routable || res.nets[ni].connections_routed >= res.nets[ni].connections) continue;
        const int net = static_cast<int>(ni);
        auto joined = joined_pads(net);
        auto reasons = pad_reasons(net, joined);
        if (!reasons.empty()) todo.push_back({net, std::move(reasons), std::move(joined), {}, {}, {}});
    }
    if (todo.empty()) return;
    if (pre_smooth && !out_of_time()) {
        sync_smoothed_copper(res, *pre_smooth, smoothed_wire_counts);
        check_maps();
    }

    const bool saved_hard = hard_, saved_clipped = ctx_[0].clipped;
    const float saved_pres = pres_;
    hard_ = false;
    pres_ = kPenalisedPres;
    penalised_ = want_clean_ = true;
    ctx_[0].clipped = false;

    // Preserve serial stop points for bounded runs. The surface acceptance callback
    // also keeps mutable state. A one-worker pool still exercises the same batch code.
    const bool pooled = opt_.batch_size > 1 && !has_deadline_ && !opt_.max_expansions && !opt_.surface_routing;
    const std::size_t limit = pooled ? static_cast<std::size_t>(opt_.batch_size) : 1;
    for (std::size_t first = 0; first < todo.size(); first += limit) {
        const std::size_t count = std::min(limit, todo.size() - first);
        if (pooled) {
            ++phase_open_.batches;
            phase_open_.batched_nets += static_cast<int>(count);
            const auto before = work_now().expansions;
            pool_->run(
                count,
                [&](std::size_t worker, std::size_t index) {
                    auto& job = todo[first + index];
                    Ctx& cx = worker_ctx(worker);
                    cx.concurrent = true;  // defer updates to the shared search tables
                    cx.clipped = false;
                    cx.heur_mono_valid = cx.fheur_mono_valid = false;
                    mark_own_stamp(cx, job.net, states_[job.net]);
                    explain_net(cx, job);
                    clear_own_stamp(cx);
                    cx.concurrent = false;
                },
                [] { return false; }, WorkerPool::Deal::Spread, opt_.pool_shuffle);
            // Even after cancellation each pad needs its reason. explain_net checks
            // the stop flag before each search and produces the time-limit entry.
            commit_search_tables();
            if (count > 1) phase_open_.parallel_expansions += work_now().expansions - before;
        }

        // Reverse checks and scoped detours temporarily replace copper. No worker
        // reads the maps here. Commit in board order, including pads of the same net.
        for (std::size_t i = first; i < first + count; ++i) {
            auto& job = todo[i];
            stamp_net(job.net, -1);
            if (!pooled) explain_net(ctx_[0], job);
            for (const auto& w : job.witnesses) {
                // A scoped search uses worker zero, which can have marks from a
                // different job or from the previous pad's blocker detour.
                if (!w.path.nodes.empty()) mark_net_terms(ctx_[0], job.net);
                finish_explain_witness(job, w, job.explanations[w.index]);
            }
            stamp_net(job.net, +1);
            auto& nr = res.nets[static_cast<std::size_t>(job.net)];
            nr.explain = std::move(job.explanations);
            for (std::size_t k = 0; k < job.reasons.size(); ++k) {
                if (nr.explain[k].stage != job.reasons[k].second) {
                    sync_unrouted_issues_from_explain(nr);
                    break;
                }
            }
            job = {};  // release trees and paths before the next batch
        }
    }
    hard_ = saved_hard;
    pres_ = saved_pres;
    penalised_ = want_clean_ = false;
    ctx_[0].clipped = saved_clipped;
}

}  // namespace grid_router
}  // namespace kr
