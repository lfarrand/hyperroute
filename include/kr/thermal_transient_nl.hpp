// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <optional>
#include <string>
#include <vector>

namespace kr::thermal_nl {
// SI units, absolute kelvin. Small submodels (up to 512 nodes), binary64 P1
// simplices with lumped heat capacity and nodal boundary quadrature.
using Values = std::vector<double>;
enum class Geometry { Plane, Axisymmetric, Solid };
enum class Step { Bdf2, CrankNicolson };
enum class State { Invalid, Unresolved, Balanced };

struct Node {
    std::array<double, 3> xyz_m{}; // r,z in the first two slots for a body of revolution
    std::optional<double> fixed_k;
};
struct Element {
    std::array<unsigned, 4> nodes{}; // first three for triangles
    double k_w_mk = 0, slope_w_mk2 = 0, reference_k = 0;
    std::optional<double> capacity_j_m3k; // rho * cp
};
struct Film {
    unsigned node = 0;
    double area_m2 = 0, ambient_k = 0, emissivity = 0;
    std::optional<double> h_w_m2k; // specify zero explicitly for pure radiation
};
struct Mesh {
    Geometry geometry = Geometry::Plane;
    double thickness_m = 0; // plane only
    std::vector<Node> nodes;
    std::vector<Element> elements;
    std::vector<Film> films;
    unsigned newton_limit = 32;
};
struct Solution {
    State state = State::Invalid;
    Values kelvin;
    double relative_imbalance = 0; // absolute power mismatch / larger of inflow and outflow
};
Solution steady(const Mesh&, const Values& initial_k, const Values& nodal_w);

struct Pulse {
    double dt_s = 0, peak_w = 0;
    unsigned on_steps = 0, period_steps = 0, steps = 0;
    Step method = Step::Bdf2;
};
struct History {
    State state = State::Invalid;
    std::vector<Solution> samples; // end of each interval
    Values z_k_w;                  // sensor rise from initial temperature / peak power
};
// All footprint weights are nonnegative and sum to one. The load on each
// interval is constant, including at a switching edge.
History pulse(const Mesh&, const Values& initial_k, const Values& source, const Values& sensor, const Pulse&);

struct Footprint {
    std::string name;
    Values weights;
};
struct Transfer {
    State state = State::Invalid;
    std::vector<std::string> ports;
    std::vector<std::vector<std::complex<double>>> k_w; // [sensor][source], exp(+jwt)
    double worst_imbalance = 0;
};
// Tangent at the supplied steady bias. Reject any single-port peak excursion
// above max_swing_k, nonpositive k or a >5% change in k or radiative slope.
Transfer transfer(const Mesh&, const Values& initial_k, const Values& bias_w, const std::vector<Footprint>&,
                  double hz, double peak_w, double max_swing_k);

// At most 128 bump sites.
struct Package {
    unsigned nx = 0, ny = 0, dies = 0;
    std::vector<unsigned> die; // row major, one isothermal die index per site
    double pitch_m = 0, bump_area_m2 = 0, gap_m = 0, interposer_m = 0;
    double bump_k = 0, underfill_k = 0, interposer_k = 0; // W/(m K)
    std::optional<double> backside_h;
};
struct Extraction {
    State state = State::Invalid;
    std::vector<Values> resistance_k_w; // [observed die][powered die]
    Values hotspot_k;                   // rise per die for supplied powers
    std::vector<Values> open_delta_k;   // additional rise [opened site][die]
};
// Square cells, lateral interposer spreading. Opening a bump removes its
// conductive cross-section, leaving only the surrounding underfill.
Extraction extract(const Package&, const Values& watts);
} // namespace kr::thermal_nl
