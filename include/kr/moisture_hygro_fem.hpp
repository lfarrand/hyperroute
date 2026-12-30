// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/package_micromech_fem.hpp"
#include <map>

// Diffusion only. Does not set floor life, bake limits or reflow permission.
namespace kr::fem {
struct Sorption {
    std::map<double, double> diffusivity; // measured C -> mm²/s, linear interpolation, no extrapolation
    std::optional<double> saturation;     // mass/mm³
    std::optional<double> beta;           // strain per mass/mm³
};
enum class Exposure { sealed, saturation, transfer };
struct Surface {
    std::vector<size_t> nodes; // boundary edge or triangle
    Exposure type = Exposure::sealed;
    double ambient = 0; // RH as a fraction
    double transfer_mm_s = 0;
};
struct Climate {
    double temperature_c, seconds;
    int steps;
    std::vector<Surface> surfaces;
};
struct Moisture {
    Mesh mesh; // linear simplices
    std::vector<Sorption> materials;
    std::vector<Climate> schedule;
    std::vector<double> initial; // nodal wetness, empty for dry
    bool bdf2 = false;
    double reference_w = 0;
};
struct Uptake {
    double seconds = 0, mass = 0, exchange = 0; // cumulative net inward boundary flux integral
    std::vector<double> wetness;
    std::vector<double> concentration, swelling; // cell-major then local node
};
struct MoistureReport {
    std::string unassessed;
    std::vector<Uptake> history;
};
MoistureReport diffuse(const Moisture&);
// Use the moisture mesh, with corresponding elastic materials and supports.
// The last climate supplies the uniform end temperature.
Report hygrothermal(const Moisture&, std::vector<Material>, Stage);
} // namespace kr::fem
