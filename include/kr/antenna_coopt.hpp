// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class UwbPulse { monocycle, fifth_derivative };
struct UwbPair {
    std::string transmitter, receiver;
    UwbPulse pulse = UwbPulse::monocycle;
    double reference_ps = 0; // Free propagation between the two reference planes.
    double max_ripple_ps = 100, min_fidelity = 0.9;
    double null_floor = 1e-10; // Absolute transfer magnitude.
};

struct CooptBand {
    std::string name;
    double low_hz, high_hz;
    double max_s11_db = -10, min_efficiency = 0.5;
    double angle_deg = 0; // Cut angle from broadside.
    std::optional<double> min_realized_gain_dbi;
    std::optional<UwbPair> pair;
};

struct RadiatorGeometry {
    double branch_mm, stub_mm, gap_mm, bevel_mm, flare_mm, tap_mm;
    bool operator==(const RadiatorGeometry&) const = default;
};

enum class CooptSeries { e24, e96 };
enum class CooptKind { inductor, capacitor };
struct CooptPart {
    CooptKind kind;
    CooptSeries series;
    double value; // Nominal H or F. Must be a preferred value.
    double q_at_1ghz, srf_hz, tolerance; // Fractional tolerance.
};

struct CooptPopulation {
    // Source -> series (empty = link) -> radiator with shunt (empty = open).
    std::optional<CooptPart> series, shunt;
};

struct CooptRequest {
    std::vector<CooptBand> bands;
    std::vector<CooptPopulation> populations{{}}; // Only these combinations are permitted.
    RadiatorGeometry lower{12, 5, 0.2, 0, 0, 0};
    RadiatorGeometry start{19, 8, 0.6, 1, 2, 1};
    RadiatorGeometry upper{28, 12, 2, 4, 6, 4};
    double length_mm = 32, width_mm = 12, trace_mm = 0.6, er = 4.2;
    double etch_mm = 0.015, er_delta = 0.1; // Absolute half ranges.
    double max_step_hz = 1e6, cell_mm = 0.1;
    std::string state = "nominal", holdout = "holdout";
    std::size_t solve_budget = 384, latin_samples = 8, refinement_passes = 4;
};

struct CooptCorner {
    double etch_mm = 0, er_delta = 0, series_fraction = 0, shunt_fraction = 0;
    bool operator==(const CooptCorner&) const = default;
};

enum class CooptStage { search, refined, holdout };
struct CooptTrial {
    RadiatorGeometry geometry;
    std::size_t population;
    CooptCorner corner;
    CooptStage stage;
    std::string state;
    double cell_mm;
    bool operator==(const CooptTrial&) const = default;
};

struct CooptBin {
    double hz;
    std::complex<double> s11;
    double realized_efficiency; // Radiated / incident power at the 50 ohm source.
    std::optional<double> realized_gain_dbi;
    std::optional<std::complex<double>> transfer; // Pair S21, exp(+jwt).
    bool converged = true;
};

using CooptGrid = std::vector<std::vector<double>>; // One inclusive uniform grid per mask.
enum class CooptSource { fdtd, touchstone };
struct CooptSweep {
    CooptSource source;
    std::string calibration_id;
    CooptTrial trial;
    std::vector<std::vector<CooptBin>> bands;
};

// Supply the complete populated trial, including corner and direction, on the
// exact requested grid. A one-port file alone cannot supply radiation or S21.
// Return nullopt on solver failure. No interpolation or surrogate fallback.
using CooptSolve = std::function<std::optional<CooptSweep>(
    const CooptRequest&, const CooptTrial&, const CooptGrid&)>;

struct CooptPulseResult {
    double mean_excess_ps, ripple_ps, fidelity;
    double ripple_margin_ps, fidelity_margin;
};

struct CooptBandResult {
    std::size_t samples = 0;
    std::vector<double> unsupported_hz, phase_null_hz, mask_failures_hz;
    std::optional<double> worst_s11_db, worst_s11_hz, min_efficiency, min_gain_dbi;
    std::optional<double> s11_margin_db, efficiency_margin, gain_margin_db;
    std::optional<CooptPulseResult> pulse;
    bool passed = false;
};

struct CooptRecord {
    CooptTrial trial;
    std::string verification_tier, calibration_id;
    std::optional<CooptSource> source;
    std::vector<CooptBandResult> bands;
    bool complete = false, passed = false;
};

struct CooptObjectives {
    double worst_s11_db = -std::numeric_limits<double>::infinity();
    double min_efficiency = 1, max_ripple_ps = 0, min_fidelity = 1;
    std::size_t part_count = 0;
};

struct CooptBandLimit {
    // Least normalized slack and the solve responsible, including nominal.
    double margin = std::numeric_limits<double>::infinity();
    std::size_t solve = 0;
};

struct CooptCandidate {
    std::size_t first_solve, solve_count; // Nominal then all active tolerance corners.
    CooptObjectives worst;
    double min_margin; // Worst normalized constraint slack. Negative means infeasible.
    bool complete, passed;
    std::vector<CooptBandLimit> limiting_corners;
};

struct CooptReport {
    std::vector<CooptRecord> solves;
    std::vector<CooptCandidate> candidates;
    std::vector<std::size_t> pareto; // Indices of complete search candidates.
    std::size_t selected = 0; // Frozen before finer replay and independent holdout.
    std::size_t first_replay = 0;
    bool budget_limited = false, passed = false; // Sampled masks only, never signoff.
};

class MultiBandUwbCoOptimizer {
public:
    // Empty solve selects an analytical coupled-mode screen. Each simultaneous
    // sweep consumes one solve, including failures, replay and holdout.
    static CooptReport optimize(const CooptRequest&, const CooptSolve& solve = {});
};

} // namespace kr
