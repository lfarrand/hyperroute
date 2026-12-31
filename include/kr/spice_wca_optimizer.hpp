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
    int minimum_sign, maximum_sign;   // Signs of the offsets from nominal.
    double variance{};                // (derivative * SI half-range)^2.
    bool sign_agrees = true;
    bool operator==(const Sensitivity&) const = default;
};

struct Corners {
    double nominal{}, ev_min{}, ev_max{}, rss_min{}, rss_max{};
    std::vector<Sensitivity> partials;
    std::vector<double> minimum_inputs, maximum_inputs;
    bool monotonic = true;
    bool operator==(const Corners&) const = default;
};

// Use the derivative signs to select the two vertices. If monotonic is false,
// ev_min and ev_max are diagnostic readings only. Do not use them as bounds.
// Checks at sampled points cannot exclude all interior stationary points.
// Treat each independent half-range as one sigma. Scale only the RSS interval.
std::vector<Corners> analyze(std::span<const Parameter>, const Evaluator&, double step = 1e-4,
                             double sigma_factor = 1);

using Metrics = std::map<std::string, double>;
struct ModelComparison {
    std::map<std::string, Metrics> rows, deltas;
    std::string csv;
};
// Replace one {model} line in a fixed experiment. The evaluator owns deck
// isolation and measurement. Rows sort by model ID.
ModelComparison compare_models(std::string_view experiment, const std::map<std::string, std::string>& models,
                               const std::string& baseline,
                               const std::function<Metrics(std::string_view)>& evaluate);

// Use the model ID to retain the corresponding trace.
ModelComparison compare_models(std::string_view experiment, const std::map<std::string, std::string>& models,
                               const std::string& baseline,
                               const std::function<Metrics(const std::string&, std::string_view)>& evaluate);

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
struct Violation {
    std::string metric;
    double measured, lower, upper;
    bool operator==(const Violation&) const = default;
};
struct Trial {
    std::vector<double> inputs, metrics, errors;
    double score{};
    bool in_spec = true;
    std::vector<Violation> violations;
    bool operator==(const Trial&) const = default;
};
struct Optimization {
    Trial continuous, snapped;
    bool operator==(const Optimization&) const = default;
};
// Search the bounded coordinates. Test the Cartesian product of the nearest
// values and their neighbours (at most 59049 tuples). Then refine each coordinate.
// Inputs and outputs follow the variable and target orders respectively.
Optimization optimize(std::span<const Variable>, std::span<const Target>, const Evaluator&, int rounds = 40);
} // namespace kr::wca
