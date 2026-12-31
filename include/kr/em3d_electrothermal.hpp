// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

namespace kr {

struct RfThermalCell {
    std::array<double, 3> position_m{};
    double sigma_s_m = 0, dk = 1, df = 0;
    // Fractional coefficients per kelvin, referenced to ambient. Resistivity
    // and loss tangent use linear laws. Supply explicit zeros when known.
    double resistivity_per_k = 0, df_per_k = 0;
    std::optional<double> tcdk_per_k, cte_per_k;
};
struct RfHotCell {
    std::array<double, 3> position_m;
    double temperature_c, sigma_s_m, dk, df;
};
struct RfLoss {
    std::size_t cell;
    double measure, density;  // m² and W/m² for surfaces, m³ and W/m³ for volumes.
};
struct RfSolution {
    double dissipated_w, resonance_hz, s21_magnitude;
    std::vector<RfLoss> conductor, dielectric;
};
struct RfHeatProblem {
    std::vector<RfThermalCell> cells;
    std::array<double, 3> anchor_m{};
    double ambient_c = 25, limit_c = 100;
    double temperature_tolerance_k = .001, frequency_tolerance_hz = 1;
    unsigned max_iterations = 64;
    bool two_way = true;
    // CW or time-averaged power. Re-evaluate fields on the supplied hot geometry.
    std::function<RfSolution(const std::vector<RfHotCell>&, double)> em;
    // Integrated watts in cell order -> steady absolute cell temperatures (°C).
    std::function<std::vector<double>(const std::vector<double>&)> thermal;
    // Optional CW search bracket [0, upper]. Requires monotone steady peak vs power.
    std::optional<double> ceiling_search_upper_w;
};
enum class RfHeatStatus { Converged, OneWay, Unresolved, Unassessed };
struct RfHeatResult {
    RfHeatStatus status = RfHeatStatus::Unresolved;
    unsigned iterations = 0;
    std::vector<RfHotCell> hot;
    double max_temperature_c = 0, worst_power_error = 0;
    std::optional<double> delta_f_hz, delta_s21_magnitude, safe_cw_w;
};

// A missing detuning coefficient leaves geometry/Dk at reference for the
// corresponding term. Report temperature as provisional and withhold RF deltas.
RfHeatResult solve_rf_heat(const RfHeatProblem&, double incident_w);

}  // namespace kr
