// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/em3d_contract.hpp"

namespace kr {

enum class Em3dMesh { coarse, fine };

struct Em3dCheck {
    std::string metric;  // Identify the quantity, units and point of measurement.
    double relative_tolerance = 0;
    double scattering_tolerance = 0;  // Absolute, for passivity, reciprocity and imaginary DC terms.
    // For time-domain runs, require a post-drive energy envelope on each mesh.
    std::optional<double> max_end_energy_fraction;
    // For each adjacent mesh pair, limit the absolute complex change at every port and frequency.
    std::optional<double> delta_s_max = std::nullopt;
};

struct Em3dSample {
    double hz = 0;
    // Power waves with the same real reference on both meshes. Cutout port order [receive][drive].
    std::vector<std::vector<std::complex<double>>> s;
};

// Check one square power-wave matrix with the same audit as verify_em3d.
// Return the upper bound on the largest singular value. Reject an uncertain result.
double verify_em3d_sample(const Em3dSample&, std::size_t ports, double scattering_tolerance);

struct Em3dPortReference {
    std::string name;
    double ohm = 0;
};

struct Em3dRun {
    std::string solver_version;  // Include the solver name.
    int threads = 0;
    double runtime_s = -1;
    std::uint64_t elements = 0;  // Cells for a structured grid.
    std::optional<std::uint64_t> invalid_elements;  // Degenerate or inverted elements.
    std::optional<double> metric;
    std::optional<double> min_dc_resistance_ohm;  // Minimum driving-point resistance at DC or low frequency.
    std::vector<Em3dPortReference> ports;  // Actual row and column order from the solver.
    std::vector<Em3dSample> samples;
    std::vector<double> energy;  // Total energy after the source stops, in time order.
};

struct Em3dVerification {
    std::string verdict;
    std::optional<double> relative_delta;
    std::vector<std::string> diagnostics;
    std::string json, html;
    std::optional<double> max_delta_s = std::nullopt;
};

// The adapter must change only the mesh. Both calls receive the same validated cutout bytes.
using Em3dSolver = std::function<Em3dRun(std::string_view cutout_json, Em3dMesh, const Em3dCheck&)>;

// Audit one mesh before an Optimetrics objective reads its samples.
// Return an empty list if the run passes all single-mesh checks.
std::vector<std::string> audit_em3d_run(const Em3dRun&, const Em3dCheck&, const std::vector<std::string>& ports);

Em3dVerification verify_em3d(std::string_view kicad_pcb, const Em3dCutout& cutout,
                             Em3dCheck check, const Em3dSolver& solve);

}  // namespace kr
