// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <complex>
#include <optional>
#include <vector>

namespace kr::mqs {
using Phasor = std::complex<double>;
enum class Status { Invalid, CoarseSkin, OutsideLinearRange, Singular, Solved };
struct Material {
    std::optional<double> mu_r;
    double sigma_s_m = 0;
    std::optional<double> linear_limit_t; // required when mu_r differs from unity
    bool shield = false, magnet = false;
    std::optional<double> axial_remanence_t;
};
struct Cell {
    unsigned material = 0;
    int winding = -1;
    Phasor impressed_a_m2{};
};
// One direction per winding region. Signed turns, total conducting cross
// section (including all turns). Solid means common longitudinal voltage
// gradient per turn. Stranded means uniform imposed current density.
struct Winding {
    int turns = 1;
    bool solid = false;
    Phasor current_a{};
};
// Up to 50,000 nodes, 32 windings and 4 million band entries
// (node count times radial or horizontal node count plus two).
struct Mesh {
    bool axisymmetric = false;
    double depth_m = 0;           // planar extrusion length
    std::vector<double> x_m, y_m; // r,z for axisymmetry
    std::vector<Material> materials;
    std::vector<Cell> cells; // x varies fastest
    std::vector<Winding> windings;
    // A_z or r*A_phi. null means natural flux. The axis is fixed to zero.
    std::vector<std::optional<Phasor>> prescribed;
    std::vector<std::vector<unsigned>> sensors; // nonempty cell footprints
};
struct Field {
    Phasor x_t{}, y_t{};
}; // radial, axial in revolved geometry
struct Reading {
    Field residual;
    std::optional<double> attenuation_db; // unshielded / residual
};
struct Report {
    Status status = Status::Invalid;
    std::vector<Phasor> potential;
    std::vector<Field> field; // cell averages
    std::vector<Reading> sensors;
    // Diagonal driving-point values, all other terminal currents zero.
    // For series or differential combinations use the full impedance matrix.
    std::vector<double> r_dc_ohm, r_ac_ohm, proximity_ratio;
    std::vector<std::vector<Phasor>> impedance_ohm;
    std::vector<std::vector<double>> inductance_h; // includes signed mutual terms
};
// Linear, sinusoidal exp(+jwt). No hysteresis or saturation extrapolation.
Report solve(const Mesh&, double hz);

struct Disc {
    double radius_m = 0, thickness_m = 0;
    std::optional<double> remanence_t; // signed along +z
    std::optional<double> mu_r;        // bound-current reference requires unity
};
struct Retention {
    double virtual_work_n = 0, stress_n = 0; // force on upper disc, positive apart
    std::vector<double> sensor_bz_t;
};
// Cylinder through mesh lines indexed by side (r), bottom and top (z).
// Only air may adjoin its surface. The enclosed material translates as
// complete axial rows. Returns no force when the two estimates differ by
// more than 3%. Sensors report axial field over the mesh footprints.
std::optional<Retention> fem_retention(const Mesh&, unsigned side, unsigned bottom, unsigned top);
// Coaxial discs, lower top face z=0, upper bottom face z=gap. Integrate
// stress around the upper disc at the given radius and axial overhang.
// This independent air solution also serves as a reference for the FEM.
std::optional<Retention> retention(const Disc& lower, const Disc& upper, double gap_m,
                                   double surface_radius_m, double overhang_m,
                                   const std::vector<double>& sensor_z_m);
} // namespace kr::mqs
