// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/geometry.hpp"
#include <optional>
#include <vector>

namespace kr {
// Local surface, in um. Unions of rectangular lands/openings and routed
// cutouts. Only the intersection of copper and mask opening touches film.
// Tie repeated contacts to the same circuit node. Drive guards as fixed nodes.
struct SurfaceLand {
    std::size_t node;
    Box copper;
    std::optional<Box> opening;
};
struct SurfaceLayout {
    Box roi;
    double pitch_um;
    std::vector<SurfaceLand> lands;
    std::vector<Box> slots;
};
struct SurfaceResistor {
    std::size_t a, b;
    double ohm;
};
struct SurfaceCircuit {
    std::vector<std::optional<double>> fixed_v; // null for an unknown node
    std::vector<SurfaceResistor> branches;
};
struct FilmCorner {
    double rh_percent;
    std::optional<double> sheet_ohm; // measured or explicitly assumed for this contaminant
};
struct SurfaceNode {
    double thevenin_ohm, dry_v, wet_v, error_v, leakage_into_node_a;
    bool high_impedance;
};
struct SurfaceReport {
    bool unassessed = true;
    // Signed nodal Laplacian in parallel squares. Divide by sheet_ohm for S.
    std::vector<std::vector<double>> squares;
    double refinement_fraction = 0;
    std::vector<SurfaceNode> nodes;
};
SurfaceReport solve_surface_flux(const SurfaceLayout &, const SurfaceCircuit &, FilmCorner);
} // namespace kr
