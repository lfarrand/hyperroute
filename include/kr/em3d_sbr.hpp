// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/em3d_radiation.hpp"
namespace kr {
using EmComplex3 = std::array<EmPhasor, 3>;
// Planar rectangular equivalent-current tile, full side vectors u and v.
// Peak exp(+jwt) J (A/m), M (V/m). The launch direction selects the
// outgoing plane wave component. Use a tiled aperture for divergent beams.
struct EmRayTile {
    EmPoint centre_m{}, u_m{}, v_m{}, direction{};
    EmComplex3 j{}, m{};
    bool component_source = false;
};
struct EmRadomeLayer {
    double dk, loss_tangent, thickness_m;
};
struct EmSbrSurface {
    // Empty stack denotes metal (zero conductivity selects PEC). Layers
    // ordered from the side of the winding normal, terminated by air.
    double conductivity_s_m = 0;
    std::vector<EmRadomeLayer> stack;
};
struct EmSbrTriangle {
    EmPoint a, b, c;
    std::size_t surface = 0;
};
struct EmSbrScene {
    double hz = 0, incident_w = 0;
    std::vector<EmRayTile> source;
    std::vector<EmSbrSurface> surfaces;
    std::vector<EmSbrTriangle> mesh;
    std::vector<EmPoint> look;                      // unit directions, boresight first
    unsigned density = 8, bounces = 4, threads = 1; // density squared tubes per tile, then twice that count
    // Optional matched far-zone receiver on the first look direction.
    // Keep at least one wavelength between the source and each scatterer.
    double separation_m = 0, receive_gain = 1;
};
struct EmSbrResult {
    FdtdGain status = FdtdGain::unresolved;
    std::vector<EmComplex3> field; // r E in volts
    std::vector<double> gain_dbi;
    double shift_db = 0, boresight_loss_db = 0, squint_deg = 0, shadow_ripple_db = 0;
    std::optional<double> abs_s21;
    std::size_t hits = 0, edge_terms = 0;
    std::string_view disclosure{}; // JSON for a mounted component. Empty for other runs.
};
// Local flat-stack GO, exit-aperture PO and leading PEC half-plane
// fringe waves. No resonant near-field or multiple edge diffraction.
EmSbrResult solve_em3d_sbr(const EmSbrScene&);

// Item 711 supplies the frequency, incident power and phase center.
// Leave the tile list empty. Use zero or the bin value for hz and incident_w.
// The sphere has density rows and twice as many azimuth cells per row.
// Only a valid source power budget can release a valid installed gain.
EmSbrResult solve_em3d_sbr(EmSbrScene, const RadiationBin&);
} // namespace kr
