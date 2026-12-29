// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "kr/conflict_replay.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/drc_refill_repair.hpp"

namespace kr::ai_repair {

// Use one board, rule set and grid per replay. A region is a cell on that
// grid. Its coordinates never supply copper geometry.
struct Region {
    int layer, x, y, net;
    auto operator<=>(const Region&) const = default;
};

struct Pass {
    int number;
    bool complete;
    std::vector<grid_router::ConflictCell> cells;
};
std::vector<Pass> history(const grid_router::ConflictReplay& replay, int decision_pass);

// Item 625 supplies both reports on private copies. The identity includes
// the rule, objects and physical location, even for a change to a pour.
struct Fault {
    std::string rule, objects, layer;
    int x_nm, y_nm;
    auto operator<=>(const Fault&) const = default;
};
struct Evidence {
    std::string rules_revision;
    bool refilled_and_reloaded = false;
    bool applicable_checks_passed = false;
    bool locks_preserved = false;
    std::multiset<Fault> faults;
};
using Checker = std::function<Evidence(const Board&, const RouteResult&)>;

// One frozen choice per net from the local conflict solver. Charge the
// recorded search cost before replay. The replay starts no A* search.
struct Reroute {
    ConflictZone zone;
    int expansions = 0;
};

// All generated segments of the target net, with their original IDs.
// The board holds the fixed copper. Item 548 supplies the trial geometry.
struct Refill {
    refill::Tracks tracks;
    std::vector<refill::Finding> findings;
    refill::Limits limits;
};
struct Action {
    Region region;
    Fault target;
    std::string move;  // Stable action name from the repair tool.
    std::variant<Reroute, Refill> proposal;
};

struct Features {
    std::string move;
    bool refill = false;
    int passes = 0, competitors = 0, via_passes = 0;
    auto operator<=>(const Features&) const = default;
};

// A replay ends after one action. A verified rejection has zero reward.
// Omitted or unfinished trials cannot supply a terminal transition.
struct Transition {
    Features state_action;
    bool verified = false, terminal = false;
    int faults_cleared = 0, expansions = 0;
};

enum class Policy { Fixed, Imitation, OfflineRL };
struct Options {
    bool enabled = false;
    Policy policy = Policy::Fixed;
    int decision_pass = 1;
    int max_trials = 8, max_expansions = 128;
    std::string rules_revision;
    std::vector<Transition> training;
};

struct Ranked {
    std::size_t index;
    Features features;
    std::optional<long long> score;
};
struct Report {
    std::vector<Ranked> queue;
    std::vector<std::string> rejections;
    int first_success_rank = 0, passes = 0, trials = 0, expansions = 0;
    int clean_connections = 0, cleared = 0;
    std::optional<RouteResult> accepted;
};

// The caller owns the original. Return the first independently checked
// improvement. No callback receives a reference to the original.
Report replay(const Board& board, const RouteResult& route, const RouterOptions& router,
              std::vector<Action> actions, const std::vector<Pass>& past,
              const Options& options, const Checker& check);

}  // namespace kr::ai_repair
