// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstddef>
#include <vector>

#include "kr/unrouted_explain_pool.hpp"

namespace kr::explain {

// A sparse window of directed, legal grid steps (including vias), in CSR form.
// The search owns clearance, width and via policy. Movable copper is a cost,
// not a wall. Count only conflicts on the weighted search's canonical witness.
struct Hit {
    unsigned vertex;
    int net;
    auto operator<=>(const Hit&) const = default;
};

struct Pad {
    static constexpr unsigned source = 1, target = 2;
    int id = 0;
    ExplainWindow window{};
    std::vector<unsigned> offsets{0}, neighbours, flags;
    std::vector<unsigned> occupied; // one 0/1 per witness vertex
    std::vector<Hit> hits;          // exact pass, or margin pass if exact was empty
};

struct Blocker {
    int net, pad;
    unsigned cells;
    auto operator<=>(const Blocker&) const = default;
};

struct Verdict {
    bool reachable;
    unsigned conflicts;
    unsigned first; // occupied.size() if none
    bool operator==(const Verdict&) const = default;
};

enum class Fallback { none, disabled, below_threshold, unavailable, dispatch_failed };

struct Result {
    Fallback fallback;
    std::vector<Verdict> pads;     // input order
    std::vector<Blocker> blockers; // ascending (net, pad)
};

namespace detail {
// Offsets in 32-bit words. One contiguous input per pad, in the order
// offsets, neighbours, flags, occupancy, blocker slots. Output starts with
// reachability, conflict count and first conflict, then one count per net.
struct Job {
    unsigned input, scratch, output, vertices, edges, path, hits, nets;
};
using Dispatch = Fallback (*)(const std::vector<Job>&, const std::vector<unsigned>&, unsigned, std::vector<unsigned>&,
                              bool);
} // namespace detail

// Link the optional HIP translation unit and pass hip_batch to opt in.
// A null backend needs no GPU headers or runtime. Poison is for reuse tests.
Fallback hip_batch(const std::vector<detail::Job>& jobs, const std::vector<unsigned>& input, unsigned scratch,
                   std::vector<unsigned>& output, bool poison);

Result batch(const std::vector<Pad>& pads, detail::Dispatch backend = nullptr, std::size_t threshold = 64,
             bool poison = false);

} // namespace kr::explain

#ifdef KR_EXPLAIN_PROBE
// Test-only bridge for a pinned, instrumented build. Capture the actual
// relaxations and exact predicates before the pool's serial reverse checks.
#include "kr/router.hpp"
#include <utility>

namespace kr::explain::probe {
struct Capture {
    std::size_t index;
    Pad pad;
    std::vector<int> sources, targets;
    std::vector<std::pair<int, int>> steps;
};
extern bool active;
extern thread_local Capture* current;
extern thread_local std::vector<Capture>* worker;
void reduce(const Board&, std::vector<std::vector<Capture>>&, const std::vector<std::vector<UnroutedExplain>*>&);
} // namespace kr::explain::probe
#endif
