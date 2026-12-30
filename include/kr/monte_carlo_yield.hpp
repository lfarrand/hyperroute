// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {

class MonteCarloYieldEngine {
public:
    enum class Distribution { Gaussian, Uniform, Triangular, LogNormal, DiscreteBin };
    enum class Sampling { Independent, LatinHypercube, Sobol, Importance, CornerStress };

    struct Bin {
        double offset, probability;
    };
    struct Parameter {
        std::string reference;
        double nominal{};
        // Absolute SI scales, except natural-log scales for LogNormal (nominal is the median).
        double dev_sigma{}, lot_sigma{};
        std::string lot{};
        Distribution distribution = Distribution::Gaussian;
        double truncate_sigma = 6;
        std::vector<Bin> bins{};  // Discrete offsets in multiples of the respective scale.
    };
    struct Correlation {
        std::vector<std::string> references;
        std::vector<std::vector<double>> matrix;  // Device normal scores, before marginal transforms.
    };
    struct Limit {
        std::string name;
        double lower, upper;
    };
    struct Experiment {
        std::uint64_t seed{};
        std::size_t runs{};
        std::vector<Parameter> parameters;
        std::vector<Limit> limits;
        Sampling sampling = Sampling::Independent;
        std::vector<Correlation> groups{};
    };

    struct Draw {
        std::vector<double> values;  // Experiment parameter order.
        double weight = 1;
        bool operator==(const Draw&) const = default;
    };
    enum class Status { Converged, NonConvergent, TimedOut, InvalidOutput };
    struct Evaluation {
        std::vector<double> metrics;  // Experiment limit order.
        Status status = Status::Converged;
        std::string diagnostic{};
        bool operator==(const Evaluation&) const = default;
    };
    using Evaluator = std::function<Evaluation(std::span<const double>)>;

    struct Sensitivity {
        std::string reference;
        double spearman;       // Input vs output, average ranks for ties.
        double failure_rho;    // Input vs out-of-spec indicator.
        double deviation_rho;  // Absolute deviation from nominal vs out-of-spec indicator.
    };
    struct HistogramBin {
        double lower{}, upper{};
        std::size_t passed{}, failed{};
    };
    struct Metric {
        Limit limit;
        std::size_t passed{}, failed{};
        std::optional<double> cpk, ppk;
        std::vector<HistogramBin> histogram;
        std::vector<Sensitivity> tornado;
    };
    struct Result {
        std::vector<Draw> ledger;
        std::vector<Evaluation> evaluations;
        std::size_t converged_runs{}, censored_runs{}, passed_runs{}, timed_out_runs{};
        std::optional<double> point_yield;  // Conditional on convergence.
        double conservative_yield{};        // All draws. Stress fraction only in CornerStress.
        // Two-sided exact intervals on the conservative fraction for independent trials only.
        std::optional<double> yield_ci_low, yield_ci_high, yield_ci99_low, yield_ci99_high;
        std::vector<Metric> metrics;
        std::string json, html;
    };

    static std::vector<Draw> sample(const Experiment& experiment);
    static Result replay(const Experiment& experiment, std::vector<Draw> ledger, const Evaluator& evaluate);
    static Result run(const Experiment& experiment, const Evaluator& evaluate);

    // Substitute {reference} in a fixed deck. Read .probe nodes in the supplied order.
    enum class Reading { Real, Magnitude, Bandwidth };
    struct Probe {
        std::string node;
        Reading reading = Reading::Real;
        std::size_t sample_index{};
    };
    static Evaluator spice(const Experiment& experiment, std::string deck, std::vector<Probe> probes,
                           bool external_ngspice = false);
};

}  // namespace kr
