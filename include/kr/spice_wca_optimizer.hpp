// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/monte_carlo_yield.hpp"

#include <map>
#include <string_view>

namespace kr::wca {
using Evaluator = MonteCarloYieldEngine::Evaluator;

struct Parameter {
    std::string reference;
    double nominal, tolerance; // Fractional half-range. Negative references are allowed.
};

struct Sensitivity {
    std::string reference;
    double derivative;
    std::optional<double> normalized; // P/M dM/dP, undefined at M=0.
    int minimum_sign, maximum_sign;   // Actual corner offsets relative to |P|.
};

struct Corners {
    double nominal{}, ev_min{}, ev_max{}, rss_min{}, rss_max{};
    std::vector<Sensitivity> partials;
    std::vector<double> minimum_inputs, maximum_inputs;
};

// Exact vertex extrema for up to 16 parameters. Does not bound interior stationary
// points. RSS assumes independent tolerances and local linearity.
std::vector<Corners> analyze(std::span<const Parameter>, const Evaluator&, double step = 1e-4);

using Metrics = std::map<std::string, double>;
struct ModelComparison {
    std::map<std::string, Metrics> rows, deltas;
    std::string csv;
};
// Replace one {model} line in a fixed experiment. The evaluator owns deck
// validation, simulator isolation and measurement. Rows sort by model id.
ModelComparison compare_models(std::string_view experiment, const std::map<std::string, std::string>& models,
                               const std::string& baseline,
                               const std::function<Metrics(std::string_view)>& evaluate);

enum class Series { E12, E24, E96 };
struct Variable {
    std::string reference;
    double lower, initial, upper;
    Series series;
};
struct Target {
    std::string metric;
    double lower, desired, upper, scale; // Normalize residual by this positive SI magnitude.
};
struct Trial {
    std::vector<double> inputs, metrics, errors;
    double score{};
    bool in_spec = true;
};
struct Optimization {
    Trial continuous, snapped;
};
// Fixed-order bounded coordinate search, then discrete neighbour refinement.
// Inputs and outputs follow the variable and target orders respectively.
Optimization optimize(std::span<const Variable>, std::span<const Target>, const Evaluator&, int rounds = 40);
} // namespace kr::wca
