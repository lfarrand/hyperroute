// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/placement_lower_bound.hpp"

#include <array>
#include <functional>
#include <string_view>

namespace kr {

struct DecapPins {
    PlacementPinId supply, ground;  // both pins must belong to the same device
    auto operator<=>(const DecapPins&) const = default;
};
struct DecapHinge {
    DecapPins capacitor;
    std::optional<DecapPins> binding;  // explicit assignment, never retargeted
    // Convert --decap-hold-mm (soft maximum) and --decap-standoff-mm
    // (hard minimum) to nm. Require 0 <= standoff <= hold.
    PlacementNm hold_nm = 0, standoff_nm = 0;
};
struct DecapEvaluation {
    DecapPins parent;
    PlacementNm distance_nm = 0;  // longer of the two Manhattan pin-to-pin spans
    PlacementNm energy = 0;       // distance outside [standoff,hold]
    bool standoff_met = false;
};
// Re-evaluate on every pose. Missing/incompatible explicit bindings are errors.
DecapEvaluation evaluate_decap_hinge(const PlacementSnapshot& board, const DecapHinge& rule);

enum class ClosureArm { Shift, Rotate, Swap, Flip, Room, Far, Window, Replace };
struct ClosureHistory {
    std::uint64_t trials = 0, successes = 0;
    bool operator==(const ClosureHistory&) const = default;
};
using ClosurePrior = std::array<ClosureHistory, 8>;
// --closure-prior JSON object, e.g. {"Room":[12,3]} (trials, successes).
// Missing arms start unseen. Each input count must fit in uint32_t.
ClosurePrior parse_closure_prior(std::string_view json);

struct DecapLimits {
    PlacementNm hold_nm = 0, standoff_nm = 0;
};

struct PlacerBoard;
struct DecouplingFacts;
struct DecouplingPlan;

PlacementSnapshot closure_snapshot(const PlacerBoard& board);
void apply_closure_pose(PlacerBoard& board, const PlacementSnapshot& snapshot);
std::vector<DecapHinge> dynamic_hinges(PlacementSnapshot& board, const DecouplingFacts& facts,
                                      const DecouplingPlan& plan, DecapLimits limits);
void refine_decaps(PlacerBoard& board, PlacementSnapshot& snapshot, const std::vector<DecapHinge>& hinges,
                   PlacementNm pitch, const std::function<bool()>& legal);

std::string_view closure_arm_name(ClosureArm arm);

struct ClosureOptions {
    std::uint32_t max_trials = 64, stall_after = 8;
    PlacementNm step_nm = 500000, room_radius_nm = 3000000;
    PlacementPoint escape;  // failed pad in board coordinates
    std::uint64_t window_leaves = 256;
    std::vector<PlacementPoint> replacement_sites;
    ClosurePrior prior{};
    std::vector<DecapHinge> decaps;
};

// The trial supplies an opaque route session. Only the independent verifier
// can report its connectivity, new DRC violations and secondary costs.
struct ClosureScore {
    std::uint64_t connections = 0, opens = 0, new_drc = 0, vias = 0, length_nm = 0;
    // KiCad reports the number of missing connections on each net.
    std::map<std::string, int> opens_by_net{};
    std::optional<PlacementPoint> escape{};
    bool operator==(const ClosureScore&) const = default;
};
using ClosureRoute = std::function<std::optional<std::string>(const PlacementSnapshot&)>;
using ClosureVerify = std::function<std::optional<ClosureScore>(const PlacementSnapshot&, std::string_view)>;
struct ClosureStep {
    ClosureArm arm;
    unsigned scale;
    bool routed = false, accepted = false;
    std::optional<PlacementCertificate> window{};
    bool operator==(const ClosureStep&) const = default;
};
struct ClosureResult {
    PlacementSnapshot board;
    std::string session;
    ClosureScore score;
    ClosurePrior history;
    std::vector<ClosureStep> trace;
};

// --place-closure accepts fewer verified opens at fixed connection count.
// On equal opens, vias and length must Pareto improve. No new DRC is allowed.
// A move must not add opens on any verified net or increase a hinge penalty.
// The optional keep callback saves the full native result on acceptance.
// Route and verification must be deterministic. The initial route
// is verified separately, before charging any proposal to max_trials.
// Invalid incumbents throw. A rejected trial never changes board or session.
ClosureResult run_placement_closure(const PlacementSnapshot& board, const ClosureOptions& options,
                                    const ClosureRoute& route, const ClosureVerify& verify,
                                    const std::function<void()>& keep = {});

}  // namespace kr
