// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <vector>

namespace kr {

using CmaPoint = std::array<double, 3>;
using CmaTriangle = std::array<std::size_t, 3>;
struct PecSurface {
    std::vector<CmaPoint> vertices_m;
    std::vector<CmaTriangle> triangles;  // Consistent winding. Free edges carry no normal current.
    bool finite_dielectric_stack = false;
};

struct CmaMode {
    double lambda, significance, angle_deg;
    double correlation = 1;
    bool ambiguous = false;       // Refine the frequency step or inspect the degenerate subspace.
    std::vector<double> current;  // Unit regularized radiation norm, lexicographic interior edges.
    std::vector<CmaPoint> centroid_current_a_m;
    // Unit delta-gap voltage across each edge. Rank feeds by magnitude.
    std::vector<std::complex<double>> feed_mwc;
};
struct CmaSample {
    double frequency_hz, min_resistance_eigenvalue, diagonal_loading;
    std::vector<std::array<std::size_t, 2>> edges;
    std::vector<CmaMode> modes;
};

// Row-major real symmetric Galerkin matrices. Refuse negative radiation beyond
// roundoff. A zero relative floor refuses numerically singular pencils.
CmaSample characteristic_modes(const std::vector<double>& resistance,
                               const std::vector<double>& reactance, std::size_t count,
                               double relative_floor = 1e-9);

std::vector<CmaSample> sweep_cma(const PecSurface&, const std::vector<double>& frequencies_hz,
                                 std::size_t count, double relative_floor = 1e-9);

// Total scattering cross section for a unit plane wave. Direction and transverse
// electric field are real unit vectors. Lossless PEC extinction equals scattering.
double pec_scattering_m2(const PecSurface&, double frequency_hz, CmaPoint direction = {0, 0, 1},
                         CmaPoint polarization = {1, 0, 0});

}  // namespace kr
