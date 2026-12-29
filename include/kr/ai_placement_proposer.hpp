// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/place_route_loop.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class PlacementAdviceMode { Off, Positions, Cost, Both };

// The caller supplies an approved local fit and example for this family.
// Positions use part selectors and the placer frame (um, Y up). They cannot
// change the side, angle, identity, geometry or rules of a part.
struct PlacementAdviceModel {
    std::string family;
    bool abstain = false;
    std::map<std::string, Vec2> positions_um;
    double cost_per_mm = 0;
    double cost_per_shared_cell = 0;
    double error_bound = 0;  // Half width of the predicted cost interval.
};

// Compare this digest with the model named in the project grant. Never
// obtain the grant from the board or the model itself.
std::string placement_model_sha256(const PlacementAdviceModel& model);

struct PlacementAdviceOptions {
    PlacementAdviceMode mode = PlacementAdviceMode::Off;
    std::string family;
    std::string approved_model_sha256;
    std::string revision_sha256;  // Digest of the exact board bytes approved for this trial.
    PlacerOptions placer;
    FloorplanSpec floorplan;
    KiCadDesignRules rules;
    double grid_um = 200;
    int trial_passes = 2;
    long long trial_budget = 100000;
    long long full_budget = 5000000;
    int threads = 1;  // Independent short trials. Each route uses one thread.
};

struct PlacementRouteMetrics {
    int connections = 0;
    int clean_connections = 0;
    int vias = 0;
    double wire_mm = 0;
    long long expansions = 0;
    bool verified = false;
    bool complete = false;
    bool operator==(const PlacementRouteMetrics&) const = default;
};

struct PlacementAlternative {
    std::string id;
    double hpwl_mm = 0;
    long long shared_cells = 0;
    double cost = 0;
    PlacementTrial trial;
    std::optional<PlacementRouteMetrics> full;
    bool operator==(const PlacementAlternative&) const = default;
};

// Item 625 supplies the checks outside the placer. Check the exact scratch
// board and route against the input. Missing evidence must return false.
using PlacementCertification = std::function<bool(
    const KiCadPcb& input, const KiCadPcb& placed, const KiCadDesignRules& rules,
    const Board& board, const RouteResult& route)>;

struct PlacementAdvice {
    std::vector<PlacementAlternative> ranked;  // Legal poses only. No trial copper.
    std::vector<std::string> rejected;
    std::string reason;
    std::string winner;
    std::optional<std::string> proposed_pcb;  // Absent means use the ordinary CPU placer.
};

// The caller can reject the entire proposal by discarding it. No board is edited.
PlacementAdvice propose_ai_placement(const KiCadPcb& input, const PlacementAdviceOptions& options,
                                     const PlacementAdviceModel* model = nullptr,
                                     const PlacementCertification& certify = {});

}  // namespace kr
