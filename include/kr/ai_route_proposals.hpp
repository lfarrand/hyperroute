// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/router.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// Net IDs are indices in one frozen board revision. The columns follow Board::layers.
struct RoutePreference {
    int net = -1;
    double priority = 0;
    std::vector<double> via_multipliers;
    bool operator==(const RoutePreference&) const = default;
};

struct RouteProposalModel {
    int version = 1;
    std::string revision_sha256;  // Project, board, rules, options and ordered groups.
    std::vector<RoutePreference> rows;
    bool operator==(const RouteProposalModel&) const = default;
};

// Pin this digest outside the model. An empty result means the model is invalid.
std::string route_model_digest(const Board& board, const RouteProposalModel& model);

enum class RouteTrialSource { Control, Heuristic, Imitation };
enum class RouteTrialChange { None, Order, Prices, Both };
enum class RouteTrialDecision {
    Control, Incompatible, InvalidModel, Unverified, LostConnection, NoGain, Improved
};

struct RouteTrialRecord {
    RouteTrialSource source = RouteTrialSource::Control;
    RouteTrialChange change = RouteTrialChange::None;
    RouteTrialDecision decision = RouteTrialDecision::Unverified;
    std::vector<int> order;  // Empty keeps the original order.
    // SHA-256 of write_ses with session "trial.ses" and base design "input.dsn".
    std::string session_sha256;
    long long expansions = 0;
    int routed = 0, vias = 0;
    bool operator==(const RouteTrialRecord&) const = default;
};

// The independent item 625 checker must compare the scratch board after
// refill and reload with the input under the same rules. Missing evidence fails.
struct RouteTrialChecks {
    std::string revision_sha256, session_sha256, kicad_version;
    bool refilled_and_reloaded = false, no_new_violations = false, connections_preserved = false;
    bool locks_and_intent_preserved = false, applicable_checks_passed = false;
    bool evaluation_allowed = false, use_allowed = false, training_allowed = false;
};

struct RouteProposalRequest {
    bool enabled = false;
    std::string revision_sha256;
    std::optional<RouteProposalModel> model;
    std::string approved_model_sha256;
    // Supply the declared bus lanes and differential pairs in their required order.
    std::vector<std::vector<int>> ordered_groups;
    std::function<RouteTrialChecks(const Board&, const RouteResult&, const RouteTrialRecord&)> check;
};

struct RouteProposalRun {
    RouteResult selected;
    std::size_t winner = 0;
    std::vector<RouteTrialRecord> trials;
    // Only a certified, strictly better pair with training permission can teach.
    std::optional<RouteProposalModel> learned;
};

// The control gets the original options and full budget. Each source adds
// three independent CPU runs. No proposal enters route_board by default.
RouteProposalRun run_route_proposals(const Board& board, RouterOptions options,
                                     RouteProposalRequest request = {});

}  // namespace kr
