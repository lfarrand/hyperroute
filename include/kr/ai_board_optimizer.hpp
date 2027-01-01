// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/ai_ghost_diff_preview.hpp"
#include "kr/ai_pareto_explorer.hpp"
#include "kr/native_build_replay.hpp"

namespace kr::pareto {

struct Optimization {
    Limits limits{20, 1000, Goal::OptimizePowerAndEmc};
    std::string supply, ground = "GND";
    double via_usd = 0, copper_usd_per_mm2 = 0;
    std::string weights, approved_sha256;
    unsigned threads = 1;
};

struct Trajectory {
    unsigned path = 0;
    std::vector<std::string> steps;
    GhostEdit edit{};
    Score baseline, result, delta;
    VerificationDelta evidence;
    std::shared_ptr<const replay::NativeTimeline> replay;
};

struct Comparison {
    std::string before_sha256, after_sha256;
    unsigned steps = 0, expansions = 0, verified = 0, pruned_drc = 0, exhausted = 0;
    bool learned_map = false;
    std::vector<std::string> refusals;
    std::vector<Trajectory> front;
};

// The host must supply a deterministic model for each private revision.
// For parallel trials the model provider must also permit concurrent calls.
Comparison optimize(const GhostDesign&, const GhostProject&, const Optimization&);
ai_provenance::ReviewTurn optimization_turn(const GhostDesign&, const Optimization&);

} // namespace kr::pareto
