// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/spice_wca_optimizer.hpp"

#include <complex>
#include <iosfwd>

namespace kr::wca {

// Supply element cards and one {model} line. Omit the title, analysis and .end.
// Use a unit AC input for gain. For DC power, specify a grounded voltage
// source and its positive node. Positive power goes into the circuit.
enum class Analysis { operating_point, ac, transient };
struct ModelBench {
    std::string cards, output;
    Analysis analysis = Analysis::operating_point;
    double start{}, stop{}; // Hz for AC. Transients start at zero and stop in seconds.
    std::size_t points{};
    std::string source{}, positive_node{};
    double settling_target{}, settling_tolerance{};
};
struct ModelTrace {
    std::vector<double> axis;
    std::vector<std::complex<double>> samples;
    bool operator==(const ModelTrace&) const = default;
};
struct ModelSweep {
    ModelComparison table;
    std::map<std::string, ModelTrace> traces;
    std::vector<std::string> ranking; // Break ties by model ID.
};
// Run each model in isolated ngspice. Reject incomplete measurements.
// Rank by dc_v, power_w, gain, cutoff_hz, overshoot_v or settling_s.
ModelSweep step_models(const ModelBench&, const std::map<std::string, std::string>& models,
                       const std::string& baseline, const std::string& rank_by, bool descending = false);

struct VerifiedOptimization {
    Optimization native, ngspice;
    bool passed() const { return native.snapped.in_spec && ngspice.snapped.in_spec; }
    bool operator==(const VerifiedOptimization&) const = default;
};
// Replace {reference} in a fixed deck. Fit the native model. Measure both
// final tuples again with ngspice. Supply one probe for each target, in order.
VerifiedOptimization optimize_spice(std::span<const Variable>, std::span<const Target>,
                                   const std::string& deck, const std::vector<MonteCarloYieldEngine::Probe>&,
                                   int rounds = 40);

namespace detail {
// Parse an ngspice binary or ASCII raw plot into metrics and a trace.
Metrics read_ngspice_plot(std::istream& raw, const ModelBench& bench, ModelTrace& trace);
} // namespace detail
} // namespace kr::wca
