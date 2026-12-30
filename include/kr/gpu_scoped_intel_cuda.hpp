// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::scoped_gpu {

enum class Backend { cpu, intel_vulkan, cuda };

struct Options {
    Backend backend = Backend::cpu;
    int threads = 1;
    std::uint64_t memory_limit = 256ULL << 20;
    std::string device_name; // Empty accepts any matching hardware device.
};

struct Report {
    Backend used = Backend::cpu;
    std::string refusal;
    std::string device_name;
    unsigned driver_version = 0;
    unsigned default_width = 0;
    unsigned width = 0;
    std::size_t checked = 0;
    std::size_t mismatches = 0;
};

// Internal device ABI. Keep the CUDA translation unit independent of router headers.
namespace detail {
using Word = std::int64_t;
enum Phase : unsigned { mis, escape, layer, mark, retire };
struct Range {
    unsigned begin, count;
};
struct Params {
    Phase phase;
    unsigned n;
    Range range;
};
static_assert(sizeof(Params) == 16);

// One allocation in 64-bit words. Eight weights and the measured subgroup width,
// eight fields per row, scores, then (MIS only) states, picks and absolute CSR offsets.
// State 0 is active, 1 is selected and -1 is excluded.
struct Job {
    Phase phase;
    unsigned n;
    std::vector<Range> ranges;
    std::vector<Word> data;
    unsigned scores() const { return 9 + 8 * n; }
    unsigned states() const { return scores() + n; }
    std::size_t bytes() const { return data.size() * sizeof(Word); }
};

// Each phase must see all preceding chunks. Only the device makes picks.
// Completion reads back the state after retirement, never between mark chunks.
template <class Submit> std::string rounds(Job& job, Submit submit) {
    submit(job.phase);
    if (job.phase == mis) {
        auto first = job.data.begin() + job.states();
        auto remaining = job.n;
        while (remaining) {
            submit(mark);
            submit(retire);
            auto active = static_cast<unsigned>(std::count(first, first + job.n, 0));
            if (active >= remaining) return "no_progress";
            remaining = active;
        }
    }
    return {};
}
std::string run_cuda(Job&, const Options&, Report&);
std::string run_intel(Job&, const Options&, Report&);
bool dispatch(Job&, const Options&, Report&);
} // namespace detail
} // namespace kr::scoped_gpu

#ifndef __CUDACC__
#include "kr/gpu_bga_escape.hpp"
#include "kr/gpu_mis.hpp"

namespace kr::scoped_gpu {
// Class C advice. A refusal always returns the complete CPU result. The caller
// still owns geometric certification and commit through the existing solvers.
struct Scores {
    std::vector<std::int64_t> values;
    Report report;
};
struct Selection {
    MisResult result;
    Report report;
};

Selection select(const MisConflictGraph&, const std::vector<CandidateMetrics>&, const FixedPointWeights&,
                 const Options&);
Scores score(const BgaCandidateBatch&, const BgaScoringWeights&, const Options&);
Scores score(const LayerAssignBatch&, const LayerAssignWeights&, const Options&);

namespace detail {
bool certify(Report&, const std::vector<std::int64_t>& reference, const std::vector<std::int64_t>& advice);
bool certify_selection(Report&, const MisConflictGraph&, const std::vector<int>& reference,
                       const std::vector<int>& advice);
} // namespace detail
} // namespace kr::scoped_gpu
#endif
