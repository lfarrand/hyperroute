// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_scoped_metal.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr::gpu::scoped_metal {
namespace {

template<class... Columns>
void check_columns(std::size_t n, const Columns&... columns) {
    if (((columns.size() != n) || ...))
        throw std::invalid_argument("inconsistent scoped GPU batch dimensions");
}

Answers reference(const MisBatch& batch, int threads) {
    const auto& [graph, metrics, weights] = batch;
    check_columns(graph.keys.size(), metrics);
    if (metrics.size() > std::numeric_limits<int>::max())
        throw std::invalid_argument("MIS exceeds the CPU index range");
    MisOptions opt;
    opt.threads = threads;
    opt.require_cpu_priority = true;
    auto result = select_conflict_mis(graph, score_candidates_fixed_point(metrics, weights), {}, opt);
    if (!result.report.independent_verified || !result.report.maximal_verified)
        throw std::logic_error("CPU MIS certification failed");
    return {std::move(result.effective_scores), std::move(result.selected_indices)};
}

Answers reference(const EscapeBatch& batch, int threads) {
    const auto& b = batch.rows;
    check_columns(b.size(), b.length_nm, b.via_count, b.via_span_layers, b.channel_demand,
                  b.crossing_inversions, b.target_misalign_nm, b.ring_layer_mismatch, b.non_primary_dogbone);
    auto copy = b;
    score_bga_escape_batch_cpu(copy, batch.weights, threads);
    return {std::move(copy.scores), {}};
}

Answers reference(const LayerBatch& batch, int threads) {
    const auto& b = batch.rows;
    check_columns(b.size(), b.tile_overflow_delta, b.via_span_cost, b.non_pref_dir_penalty,
                  b.ref_plane_dist_penalty, b.bus_mismatch_penalty, b.legal);
    auto copy = b;
    score_layer_assign_batch_cpu(copy, batch.weights, threads);
    return {std::move(copy.scores), {}};
}

}  // namespace

Result evaluate(const Batch& batch, const Options& options) {
    Result result;
    result.answers = std::visit([&](const auto& b) { return reference(b, options.threads); }, batch);
    const auto& expected = result.answers;
    const auto n = expected.scores.size();
    const auto floor = std::holds_alternative<MisBatch>(batch) ? kGpuMisMinBatchGate : kGpu2MinDispatchCandidates;
    if (options.disable_gpu) {
        result.fallback_reason = "GPU disabled";
    } else if (n < floor) {
        result.fallback_reason = "below dispatch threshold";
    } else if (n > options.memory_limit / sizeof(std::int64_t)) {
        result.fallback_reason = "device memory limit exceeded";
    } else if (!options.submit) {
        result.fallback_reason = "Metal backend unavailable";
    } else {
        Answers proposal;
        result.fallback_reason = options.submit(batch, options.memory_limit, proposal, result.device);
        if (!result.fallback_reason.empty()) return result;

        const auto common = std::min(n, proposal.scores.size());
        result.score_mismatches = std::max(n, proposal.scores.size()) - common;
        for (std::size_t i = 0; i < common; ++i)
            result.score_mismatches += proposal.scores[i] != expected.scores[i];
        result.scores_checked = common;
        // Equality with the certified sequence checks maximality, conflicts, ties and order.
        result.selection_mismatch = proposal.selected_indices != expected.selected_indices;
        if (result.score_mismatches || result.selection_mismatch) {
            result.fallback_reason = "CPU rejected Metal advice";
        } else {
            result.answers = std::move(proposal);
            result.used_metal = true;
        }
    }
    return result;
}

}  // namespace kr::gpu::scoped_metal
