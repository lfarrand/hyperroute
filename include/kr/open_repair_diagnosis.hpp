// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace kr {

// A bounded, clearance-expanded routing window. Each site is an exclusive
// copper resource. Links are undirected legal steps. The caller must split
// crossing/conflicting steps at shared resources, including via keepouts.
// The fixed control proves enclosure only in this supplied graph.
struct RepairSite {
    int x, y;
    bool fixed = false;
    bool operator==(const RepairSite&) const = default;
};

struct RepairConnection {
    int id, source, target;
    bool locked = false;
    std::vector<int> path; // empty = open. End pads always remain reserved.
    bool operator==(const RepairConnection&) const = default;
};

struct RepairBoard {
    std::vector<RepairSite> sites;
    std::vector<std::pair<int, int>> links;
    std::vector<RepairConnection> nets; // one two-terminal connection per id
    bool operator==(const RepairBoard&) const = default;
};

enum class RepairProbe {
    BudgetOnlyProbe, LockedIncumbentProbe, NearEndpointPassThroughProbe,
    AllNearCopperProbe, DistantCopperProbe, BareFixedControlProbe
};

struct ProbeResult {
    RepairProbe probe;
    std::vector<int> removed;
    std::uint64_t expansions = 0;
    bool closed = false, exhausted = false;
};

struct RepairWitness {
    int open_id;
    std::size_t first_successful_depth;
    bool witnessed_upper_bound = true;
    std::vector<int> restored;
    std::vector<RepairConnection> replacements; // complete paths including the new connection
    bool operator==(const RepairWitness&) const = default;
};

enum class DiagnosisVerdict {
    Witnessed, FixedEnclosure, NoWitnessWithinDepth, InconclusiveBudgetExhausted
};

struct OpenDiagnosis {
    int open_id = -1;
    DiagnosisVerdict verdict = DiagnosisVerdict::NoWitnessWithinDepth;
    std::vector<ProbeResult> probes;
    std::uint64_t work = 0, expansions = 0, joint_trials = 0, chain_trials = 0, cycles_prevented = 0;
    std::optional<RepairWitness> witness;
};

struct RepairDiagnosisOptions {
    int radius = 1; // Chebyshev distance to pads or their bounding box
    std::size_t max_depth = 3;
    std::uint64_t work_budget = 1'000'000; // per open, expanded allowance independent of router defaults
};

// Invalid source copper or graph input throws std::invalid_argument.
std::vector<OpenDiagnosis> diagnose_opens(const RepairBoard&, RepairDiagnosisOptions = {});
bool replay_repair_witness(const RepairBoard&, const RepairWitness&);

}  // namespace kr
