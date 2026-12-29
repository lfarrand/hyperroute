// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/spice_sim.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct SweepSource {
    std::string root;
    std::map<std::string, std::string> sheets;  // Relative names and exact sheet bytes.
    std::string model;                         // SPICE sources and models, without analysis cards.
};

struct SweepProbe {
    std::string name;  // Net name, or component reference if pin is set.
    std::string pin;
    double threshold_v = 0;
    bool operator==(const SweepProbe&) const = default;
};

struct SweepTab {
    std::string label;
    std::string analysis;  // One .ac lin, .ac dec or .tran card.
    std::vector<SweepProbe> probes;
    double x1 = 0, x2 = 0;  // Hz or seconds.
    double fundamental_hz = 0;
    std::size_t harmonics = 0;  // Includes the fundamental. Zero disables the DFT.
    std::size_t plot_points = 1000;
    bool operator==(const SweepTab&) const = default;
};

struct SchematicSweep {
    std::string circuit_sha256, model_sha256;
    std::string reference;
    std::vector<double> values;  // SI units, in trial order.
    std::vector<SweepTab> tabs;
    bool operator==(const SchematicSweep&) const = default;
};

struct SweepHarmonic {
    double hz, magnitude_v, phase_rad;  // Peak amplitude and cosine phase at the first sample.
    bool operator==(const SweepHarmonic&) const = default;
};

// Use a uniform time step and a whole number of cycles. Omit a repeated end point.
std::vector<SweepHarmonic> sweep_fourier(std::span<const double> seconds,
                                         std::span<const double> volts,
                                         double fundamental_hz, std::size_t harmonics);

struct SweepTrace {
    std::string net;
    std::vector<double> x, volts;  // Full samples. AC voltages are magnitudes.
    std::vector<double> plot_x, plot_v;
    double dx, dy, slope;
    std::optional<double> crossing, cutoff_hz;
    std::string_view threshold_status() const { return crossing ? "reached" : "not_reached"; }
    std::vector<SweepHarmonic> spectrum;
    bool operator==(const SweepTrace&) const = default;
};

struct SweepTrial {
    double value;
    std::string error;  // On failure, discard all tabs for this trial.
    std::vector<std::vector<SweepTrace>> tabs;
    bool operator==(const SweepTrial&) const = default;
};

struct SweepResult {
    SchematicSweep spec;
    std::vector<SweepTrial> trials;
    std::vector<SpicePreparation> preparations;  // In tab order.
    bool stale(const SweepSource& source) const;
    bool operator==(const SweepResult&) const = default;
};

SchematicSweep bind_schematic_sweep(const SweepSource& source, std::string reference,
                                    std::vector<double> values, std::vector<SweepTab> tabs);
std::string schematic_sweep_json(const SchematicSweep& spec);
SchematicSweep parse_schematic_sweep(std::string_view json);
// If the saved inputs changed, return no trials. Bind a new specification to run again.
SweepResult run_schematic_sweep(const SweepSource& source, const SchematicSweep& spec, std::size_t threads = 1);
std::string schematic_sweep_csv(const SweepSource& source, const SweepResult& result);
std::string schematic_sweep_svg(const SweepSource& source, const SweepResult& result,
                                std::size_t tab);

}  // namespace kr
