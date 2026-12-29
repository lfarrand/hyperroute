// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"

namespace kr::routability {

// Item 627. Read-only advice. Only the router and independent checks can establish a clean route.
// Each layer has 8 by 8 tiles. Index = (layer * side + y) * side + x. Y increases upwards.
inline constexpr int side = 8;
enum class Arm { Pins, Demand, Gbdt, Cnn, Gnn, NoEdges, NoRaster };
enum class Status { UnknownModel, OutsideRange, Sparse, Uncertain, Estimated };

struct Forecast {
    std::string feature_sha256;  // Freeze before routing and attach to the outcome.
    Status status = Status::UnknownModel;
    double risk = 0;  // Fixed demand control on abstention. Never a certificate.
    std::optional<double> clean_probability;
    std::vector<double> congestion;
    bool learned_map = false;
    bool operator==(const Forecast&) const = default;
};

// The caller supplies the approved digest separately. The model contains data only.
Forecast predict(const Board& board, long long budget, std::string_view weights = {},
                 std::string_view approved_sha256 = {});
std::string floorplan_svg(const Board& board, const Forecast& forecast, int layer);

// The exporter joins each outcome to its pre-route input and fixed route settings.
// Leave an incomplete, capped or unchecked target absent. An empty map masks all tiles.
struct Outcome {
    std::string input_sha256, feature_sha256;
    long long budget = 0;
    std::optional<int> open_connections, overflow, new_drc;
    std::vector<std::optional<bool>> hotspots;
};

struct Example {
    std::string family, input_sha256;
    Board board;
    Outcome outcome;
    bool allow_training = false, allow_evaluation = false;
};

struct Observation {
    std::optional<double> risk;
    std::optional<bool> failed;
};

struct Metrics {
    std::size_t scored = 0, masked = 0;
    double abstention_rate = 0;
    std::optional<double> brier, ece, spearman, precision, recall;
};

Metrics calibration(std::span<const Observation> rows);

struct Trial {
    std::string weights;  // Portable reference artifact. Approval is external.
    Metrics overall;
    std::map<std::string, Metrics> by_family, by_size;
    std::vector<std::string> losses;  // Every board worse than the strongest control.
    // Equal weight per family. Score the fixed demand fallback on each abstention.
    std::optional<double> primary_brier;
};

struct Comparison {
    std::map<Arm, Trial> trials;
    Arm control = Arm::Demand;
    std::vector<Arm> improvements;  // A comparison only. Never installs weights.
};

// Fit all candidates on the same permitted local examples. Reject ambiguous joins,
// reused inputs, mixed budgets and families present in both splits.
Comparison compare(std::span<const Example> training, std::span<const Example> held_out, long long budget);

}  // namespace kr::routability
