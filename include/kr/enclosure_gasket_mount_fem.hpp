// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/package_micromech_fem.hpp"

// Frictionless fixture screens. No ingress certification, sealing verdict
// or failure prediction at contact edges. Lengths mm, stresses MPa, loads N.
namespace kr::fem {
struct Contact {
    std::optional<double> clearance_mm, tolerance_mm;
    bool frictionless = false;
};
struct Rubber {
    double c10 = 0, c01 = 0, bulk_mpa = 0; // c01=0 for Neo-Hookean
    // Measured uniaxial compression (positive shortening, nominal pressure).
    std::vector<std::array<double, 2>> curve;
    double fit_tolerance = 0; // allowed relative deviation from the measured curve
};
struct Gasket {
    Rubber rubber;
    Contact wall;
    double thickness = 0, width = 0, depth = 0; // planar depth in the reference state
    std::optional<double> inner_radius;         // annular groove if present
    int divisions = 12;                         // even
    std::vector<double> travel;                 // from just touching, negative opens the lid
};
struct Squeeze {
    double lid_gap, wall_gap, force_n, penetration, nominal_pressure;
};
struct GasketReport {
    std::string unassessed;
    std::vector<Squeeze> path;
};
// Reduced continuum under flat platens. Piecewise linear radial displacement,
// uniform axial stretch, free transverse stretch for the planar strip.
GasketReport squeeze(const Gasket&);
struct Mount {
    Contact pin;
    double hole_radius = 0, reinforced_radius = 0, outer_radius = 0, thickness = 0;
    // Measured linear tensile curves (strain, MPa), first point at origin.
    std::vector<std::array<double, 2>> laminate, reinforcement;
    double poisson = 0;
    double offset = 0; // finite distance from bore on +x (pin) or +y (tension)
    // Exactly one. Preload is an in-plane pin resultant, not screw torque.
    std::optional<double> bearing_mm, preload_n, remote_mpa;
    int radial = 16, angular = 48;
};
struct Bearing {
    std::string unassessed;
    double force_n = 0, travel_mm = 0, stress_mpa = 0, strain = 0, concentration = 0;
};
Bearing bearing(const Mount&);
} // namespace kr::fem
