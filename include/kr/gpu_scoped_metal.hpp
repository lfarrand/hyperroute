// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gpu_bga_escape.hpp"
#include "kr/gpu_capability.hpp"
#include "kr/gpu_mis.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <variant>
#include <vector>

namespace kr::gpu::scoped_metal {

// Item 202. Class C proposals only. The existing CPU solvers own all copper decisions.
inline constexpr ResultClass result_class = ResultClass::Advice;

struct MisBatch {
    const MisConflictGraph& graph;
    const std::vector<CandidateMetrics>& metrics;
    FixedPointWeights weights{};
};
struct EscapeBatch {
    const BgaCandidateBatch& rows;
    BgaScoringWeights weights{};
};
struct LayerBatch {
    const LayerAssignBatch& rows;
    LayerAssignWeights weights{};
};
// Non-owning views. Keep the input alive and immutable throughout evaluate().
using Batch = std::variant<MisBatch, EscapeBatch, LayerBatch>;

struct Answers {
    std::vector<std::int64_t> scores;
    std::vector<int> selected_indices;  // MIS only, original indices in canonical key order
    bool operator==(const Answers&) const = default;
};

struct DeviceInfo {
    std::string name;
    bool unified = false;
    std::size_t max_threads = 0, simd_width = 0, shared_bytes = 0, dispatches = 0;
};

// A synchronous, untrusted module. A nonempty error discards even partial results.
// The module receives validated dimensions from evaluate(). Pass submit_metal
// as Options::submit in the opt-in target and call only evaluate().
using Submit = std::string (*)(const Batch&, std::size_t byte_limit, Answers&, DeviceInfo&);
std::string submit_metal(const Batch&, std::size_t byte_limit, Answers&, DeviceInfo&);

struct Options {
    Submit submit = nullptr;
    int threads = 1;
    bool disable_gpu = false;
    std::size_t memory_limit = std::numeric_limits<std::size_t>::max();
};

struct Result {
    Answers answers;
    DeviceInfo device;
    std::string fallback_reason;
    std::size_t scores_checked = 0, score_mismatches = 0;
    bool selection_mismatch = false, used_metal = false;
};

// Malformed batches throw std::invalid_argument before either scorer reads a row.
// On refusal or failed verification the whole answer comes from the CPU.
Result evaluate(const Batch&, const Options& = {});

}  // namespace kr::gpu::scoped_metal
