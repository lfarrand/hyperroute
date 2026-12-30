// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/geometry.hpp"
#include <array>
#include <optional>
#include <vector>

namespace kr {
// Local coordinates in um. Each side runs from its alloy contact to the
// power feed. A pour may be a narrow trace. Pad and pour boxes form a union.
// z=0 is the top of the PCB foil, negative z runs into the board.
struct ShuntPoint {
    Vec2 xy;
    double z = 0;
};
struct ShuntSolid {
    Box area;
    double bottom, top;
    double rho20_ohm_m, tcr_per_c;
};
struct ShuntSide {
    std::optional<double> copper_oz; // 35 um/oz nominal foil
    std::vector<Box> pads, pours;
    // Solids must have disjoint interiors and may meet at shared faces.
    std::vector<ShuntSolid> solids; // solder, terminal, via barrel walls, additional layers
    Box feed;                       // on z=0
    Box alloy;
    double alloy_z = 0;
    std::vector<ShuntPoint> taps;
};
struct ShuntFixture {
    ShuntSide positive, negative;
    double nominal_ohm, current_a, ambient_c, hot_c, pitch_um;
    int terminals; // four-terminal sense contacts must be wired to the alloy
};
struct ShuntReading {
    double effective_ohm, indicated_a, refinement_fraction;
    bool non_equipotential; // >1% pickup, or four-wire contact outside the alloy
};
struct ShuntReport {
    bool unassessed = true;
    std::vector<ShuntReading> ambient, hot;
};
ShuntReport solve_shunt_spreading(const ShuntFixture &fixture);

// All tolerances are unsigned limits. Missing data remain unassessed.
// Gain limits in order: amp, reference, shunt, ADC. ADC errors referred
// to the shunt input, in volts. Calibration residuals are explicit limits.
struct SenseChain {
    std::optional<double> offset_v, offset_drift_v_per_c, shunt_tcr_per_c;
    std::array<std::optional<double>, 4> gain_fraction;
    std::optional<double> adc_offset_v, adc_inl_v, zero_residual_v, gain_residual_fraction;
    std::optional<double> source_ohm, max_source_ohm, trip_error_limit_a;
};
struct ErrorBudget {
    double rss = 0, worst = 0;
};
struct SenseBudget {
    bool unassessed = true, adc_settled = false;
    ErrorBudget gain_fraction, raw_a, zeroed_a, calibrated_a;
    bool raw_trip_ok = false, zeroed_trip_ok = false, calibrated_trip_ok = false;
};
SenseBudget sense_budget(const SenseChain &, double shunt_ohm, double current_a, double delta_c,
                         double spreading_ohm, double spreading_drift_ohm);
struct LowSidePwm {
    double frequency_hz, duty, bus_v;
    std::optional<double> blank_s, settle_s, acquisition_s;
};
struct PwmWindow {
    bool unassessed = true, clipped = false;
    double required_s = 0, available_s = 0, duty_cap = 0, voltage_cap_v = 0;
};
PwmWindow low_side_window(const LowSidePwm &);

// Internal structured finite-volume operator shared by the copper and
// residue solvers. Each node stores its three positive-direction edges.
namespace conduction_detail {
using Axis = std::vector<double>;
Axis mesh(Axis cuts, double pitch, int refinement);
bool valid(Box area);
bool contains(Box area, Vec2 p);
struct Grid {
    std::array<std::size_t, 3> stride;
    std::vector<std::array<double, 3>> edges;
    Grid(std::size_t nx, std::size_t ny, std::size_t nz);
    // NaN denotes a free node. Returns false on breakdown or iteration limit.
    bool solve(std::vector<double> &potential) const;
    double flux(std::size_t node, const std::vector<double> &potential) const;
};
} // namespace conduction_detail
} // namespace kr
