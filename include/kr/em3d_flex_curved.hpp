// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/em3d_layered_mesher.hpp"
#include "kr/rigid_flex_fold.hpp"

namespace kr::curved {
using layered::Box3;
using layered::Nm;
struct Bend {
    Vec2 bend_line;                                  // world origin in nm
    Vec2 direction;                                  // axis cross +Z points toward the exit
    double radius_nm, angle_deg, neutral_axis_ratio; // from bottom
};
Bend from_fold(const FoldBend &, Nm thickness);
struct Ply {
    Box3 box;                // local (distance across bends, along hinge, height from bottom)
    int material, net;       // positive net for copper
    std::vector<Box3> voids; // explicit openings, e.g. hatch windows
};
struct Cutout {
    Nm length, width, thickness;
    Vec2 origin_nm, axis;
    std::vector<Bend> bends; // parallel axes, increasing distance from origin
    std::vector<Ply> plies;
    Nm remove_voids_up_to_nm = 0; // opt-in, maximum extent along any axis
    Nm air_below_nm = 0; // Positive depth fills the remaining volume with material 1.
};
struct Hex {
    std::array<int, 27> nodes; // quadratic tensor product, across varies fastest
    int material, net;
};
struct Mesh {
    std::vector<MechPoint> nodes_nm;
    std::vector<Hex> elements;
    std::vector<MechPoint> reference_nm; // Local coordinates for the air-inclusive volume.
    std::vector<std::string> diagnostics;
    std::vector<double> neutral_arcs_nm;
    MechPoint exit_origin_nm, exit_tangent, exit_normal;
    std::string json() const;
};
Mesh mesh(const Cutout &);
struct Estimate {
    double flat_ohm, bent_ohm, arm_capacitance_f, coupling_fraction;
};
// Wide parallel plates separated by the full stack thickness. Curvature
// uses cylindrical capacitance. Arm coupling uses facing overlap in air.
Estimate estimate(const Cutout &, Nm trace_width, double eps_r);
} // namespace kr::curved
