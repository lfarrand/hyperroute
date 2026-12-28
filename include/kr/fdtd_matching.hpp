// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_port.hpp"

#include <array>
#include <functional>

namespace kr {

// One passive branch in a reciprocal network. Use exp(+jwt) peak voltages
// from the nominal solve, at the same frequencies and drive as the port.
enum class FdtdPartKind { resistor, inductor, capacitor };
struct FdtdMatchingPart {
    std::string name;
    FdtdPartKind kind;
    double value;  // Ohms, henries or farads.
    double tolerance;  // Fraction of value, e.g. 0.05 for 5%.
    std::string tolerance_source;
    std::vector<std::complex<double>> edge_voltage;
};

struct FdtdMatchingSweep {
    std::string grid_id;  // Caller-supplied identity of the spatial and time grid.
    FdtdReflection port;
};

struct FdtdMatchChange {
    std::complex<double> z_ohm, s11;
};

struct FdtdMatchEstimate {
    FdtdMatchChange per_siemens;
    FdtdMatchChange upper;  // First order in component value. Negate for the lower limit.
};

struct FdtdMatchPoint {
    double hz;
    std::array<FdtdMatchChange, 2> measured;  // Lower, upper. Both relative to nominal.
};

struct FdtdContributor {
    std::string name, tolerance_source;
    double value, tolerance;
    double peak_delta_s11;
    std::vector<FdtdMatchPoint> points;
    bool nonlinear;
    // Absent for the entire part if either limit fails at any frequency.
    std::optional<std::vector<FdtdMatchEstimate>> linear;
};

// Solve with only the named part changed to the supplied absolute value.
using FdtdMatchSolve = std::function<FdtdMatchingSweep(const std::string&, double)>;

// Screen by peak |delta S11|, repeat the largest effects and return only
// these contributors, ranked by measured peak |delta S11|. Resolution is
// the absolute noise floor for each observable, in ohms and unitless S11.
std::vector<FdtdContributor> fdtd_matching(const FdtdMatchingSweep& nominal,
    const std::vector<FdtdMatchingPart>& parts, std::size_t count,
    const FdtdMatchSolve& solve, double resolution_ohm, double resolution_s11);

enum class FdtdLoadModel { unspecified, parallel_rc, active, other };
enum class FdtdMatchNetwork { unspecified, passive_lossless, lossy, active };
struct FdtdFanoModel {
    FdtdLoadModel load;
    FdtdMatchNetwork network;
    double ohms, farad;
};

struct FdtdMatchBand {
    double low_hz, high_hz;
};
struct FdtdReflectionSample {
    double hz;
    std::complex<double> gamma;
};
struct FdtdFanoReport {
    FdtdFanoModel assumptions;
    std::array<FdtdMatchBand, 2> unmeasured;
    double bound, sampled_integral, requested_minimum;  // All in rad/s.
    bool sampled_exceeds, requested_exceeds;
};

// Integrate by trapezoids in log magnitude over one sampled band. The
// request is a uniform upper limit on |Gamma| over the specified band.
// Neither integral includes an extrapolation. Passing cannot prove feasibility.
FdtdFanoReport fdtd_bode_fano(FdtdFanoModel model,
    const std::vector<FdtdReflectionSample>& samples, FdtdMatchBand requested,
    double max_gamma);

}  // namespace kr
