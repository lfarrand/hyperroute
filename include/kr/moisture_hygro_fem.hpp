// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/package_micromech_fem.hpp"
#include <map>

namespace kr {
struct ReflowProfile;
}

// This screen cannot change floor life, bake limits or reflow permission.
namespace kr::fem {
struct Sorption {
    std::map<double, double> diffusivity; // Degrees C to mm^2/s. Use linear interpolation.
    std::optional<double> saturation;     // Micrograms/mm^3
    std::optional<double> beta;           // mm^3/microgram
    // A selected Item 940 record replaces all three direct inputs.
    std::shared_ptr<const MaterialSelection> record{};
};
enum class Exposure { sealed, saturation, transfer };
struct Surface {
    std::vector<size_t> nodes; // Boundary edge or triangle
    Exposure type = Exposure::sealed;
    double ambient = 0; // Relative humidity as a fraction
    double transfer_mm_s = 0;
};
struct Climate {
    double temperature_c = Stage::unset_c, seconds = 0;
    int steps = 0;
    std::vector<Surface> surfaces;
};
struct Moisture {
    Mesh mesh; // Linear triangles or tetrahedra
    std::vector<Sorption> materials;
    std::vector<Climate> schedule;
    std::vector<double> initial; // Nodal wetness at the first temperature. Empty means dry.
    bool bdf2 = false;
    double reference_w = 0;
};
struct SorptionData {
    double diffusivity_mm2_s, saturation, beta;
    std::string source;
};
struct Uptake {
    double seconds = 0, mass = 0, exchange = 0; // Mass and cumulative inward transfer in micrograms
    std::vector<double> wetness;
    std::vector<double> concentration, swelling; // Cell order, then local node order
    std::optional<double> peak_interface_w;
};
struct MoistureReport {
    std::string unassessed;
    std::vector<Uptake> history;
    std::vector<std::vector<SorptionData>> properties; // Stage order, then material order
    std::vector<size_t> interface_nodes; // Indices into each wetness field
    double initial_mass = 0;
};
MoistureReport diffuse(const Moisture&, unsigned workers = 1);
// Use the moisture mesh, with the same material indices and specified supports.
// The last climate supplies the uniform end temperature and swelling field.
Report hygrothermal(const Moisture&, std::vector<Material>, Stage, unsigned workers = 1);

// Use the same span and the same positive y direction for both joint faces.
// Supply the left, centre and right node indices on each face.
struct JointStrip {
    Moisture moisture;
    std::vector<Material> materials;
    Stage stage;
    std::array<size_t, 3> face{};
};
struct JointScreen {
    std::string unassessed;
    double package_bow_mm = 0, board_bow_mm = 0;
    double opening_mm = 0; // Positive when the gap at the centre increases.
    double margin_mm = 0;  // Negative when the opening exceeds the process limit.
};
JointScreen joint_opening(const JointStrip& package, const JointStrip& board, double limit_mm,
                          unsigned workers = 1);

struct VaporScreen {
    std::string unassessed;
    double saturation_mpa = 0, partial_mpa = 0, pressure_ratio = 0;
};
// Use the final interface wetness and the package peak from Item 676.
// Supply a positive limit for water vapor partial pressure at that temperature.
VaporScreen reflow_vapor(const MoistureReport&, const ReflowProfile&, double limit_mpa);
} // namespace kr::fem
