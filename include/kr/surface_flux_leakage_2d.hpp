// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/geometry.hpp"
#include <optional>
#include <string>
#include <vector>

namespace kr {
struct KiCadPcb;

// Use board coordinates in um. List the nets in circuit node order.
// Include each exposed pad net. Set a fixed voltage for each driven guard.
struct SurfaceRegion {
    Box roi;
    double pitch_um;
    std::string layer;
    std::vector<std::string> nets;
};

// Local surface, in um. Unions of rectangular lands/openings and routed
// cutouts. Only the intersection of copper and mask opening touches film.
// Tie repeated contacts to the same circuit node. Drive guards as fixed nodes.
struct SurfaceLand {
    std::size_t node;
    Box copper;
    std::optional<Box> opening;
    // If present, these shapes limit the contact to their union.
    std::vector<Shape> contact = {};
};
struct SurfaceLayout {
    Box roi;
    double pitch_um;
    std::vector<SurfaceLand> lands;
    std::vector<Box> slots;
    std::optional<Shape> substrate = {};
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
    bool watch_crystal = false;
};
struct SurfaceReport {
    bool unassessed = true;
    // Signed nodal Laplacian in parallel squares. Divide by sheet_ohm for S.
    std::vector<std::vector<double>> squares;
    double refinement_fraction = 0;
    std::vector<SurfaceNode> nodes;
};
SurfaceReport solve_surface_flux(const SurfaceLayout &, const SurfaceCircuit &, FilmCorner);
// Use the pad mask apertures on one board face. Supply the DC bias circuit.
// The watch crystal flag identifies a sensitive net. It does not predict startup.
SurfaceReport solve_surface_flux(const KiCadPcb &, const SurfaceRegion &, const SurfaceCircuit &, FilmCorner);
} // namespace kr
