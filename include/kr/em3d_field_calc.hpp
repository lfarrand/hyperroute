// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/em3d_radiation.hpp"
#include <string_view>

namespace kr {
using EmDimensions = std::array<int, 4>; // kg, m, s, A
struct EmQuantity {
    EmDimensions si{};
    bool vector = false;
    std::array<EmPhasor, 3> value{}; // scalar in slot zero
};
struct EmFields {
    std::array<EmPhasor, 3> e{}, h{}, j{}; // peak phasors in SI
};
struct EmFieldCell {
    // Decoded VTK_TETRA vertices or the opposite low/high corners of a
    // Cartesian box. Supply one cell record, four tetra nodes or eight
    // collocated Cartesian nodes (X bit first, then Y, then Z).
    std::vector<EmPoint> geometry_m;
    std::vector<EmFields> fields;
    bool calibrated = false, absorbing = false;
    double epsilon = 0, mu = 0, sigma = 0, surface_ohm = 0, loss_tangent = 0;
};
struct EmDomainPiece {
    std::size_t cell;
    // Local coordinates in [0,1]^3 (sum <= 1 on tetrahedra). Two points
    // for a directed segment, three for an oriented triangle, none for a
    // whole volume cell. Split at cell boundaries before submitting.
    std::vector<EmPoint> vertices;
};
struct EmFieldRecord {
    double hz = 0;
    std::vector<EmFieldCell> cells;
    std::vector<std::vector<EmDomainPiece>> domains;
    bool has_j = true;  // A dump without J must refuse any expression that uses J.
};
struct EmRecipe {
    // Arithmetic, E H J eps mu sigma Rs tanD omega, conj re im mag phase
    // (radians), dot cross, IntegrateLine/Surface/Volume(domainIndex,expr).
    // Line and surface integrals project vectors on the tangent and normal.
    // Use normal only in a surface integral. Poynting is in W/m^2.
    // SurfaceLoss is in W/m^2. DielectricLoss is in W/m^3.
    // We and Wm are time-average energy densities in J/m^3.
    std::string expression;
    EmDimensions expected{};
};
std::string em_recipe_json(const EmRecipe&);
EmRecipe read_em_recipe(std::string_view canonical_json);
// Supply a local point for non-integrated fields. Invalid inputs throw
// invalid_argument. Quadrature is fixed, refine the domain to assess error.
EmQuantity evaluate_em(const EmFieldRecord&, const EmRecipe&, std::size_t cell = 0, EmPoint local = {});
} // namespace kr
