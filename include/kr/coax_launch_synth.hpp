// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_contract.hpp"

namespace kr {

enum class CoaxConnector { SMA_Edge, RP_SMA_Edge, SMA_Vertical, SMP, UFL, MHF4, MMCX };

// Use the mating drawing in the footprint frame. The pin is at (0,0), the
// board line runs along +X and an edge connector mates towards -X.
struct CoaxLand {
    Vec2 centre_um, size_um;
    double drill_um = 0;  // Zero for a rectangular surface contact, otherwise round.
};

struct CoaxDrawing {
    CoaxConnector connector = CoaxConnector::SMA_Edge;
    std::string drawing_id;
    CoaxLand pin;
    std::vector<CoaxLand> shell;
    double min_board_um = 0, max_board_um = 0;
    double setback_um = 0;  // Pin to board edge, required for edge mounting.
    Box access_um;          // Include the mating plug and wrench sweep.
    double mated_height_um = 0, bend_radius_um = 0, max_bulkhead_um = 0;
};

struct CoaxLaunchSpec {
    CoaxDrawing drawing;
    // Depths below the underside of F.Cu, in order, ending at the top
    // of B.Cu. All listed layers must carry continuous ground locally.
    std::vector<double> plane_depths_um;
    double er = 0, copper_um = 0, f_max_hz = 0;
    double clearance_um = 200, registration_um = 25, mask_margin_um = 40;
    double min_mask_web_um = 75, edge_clearance_um = 300;
    double via_diameter_um = 550, via_drill_um = 300, hole_gap_um = 250;
    double min_annulus_um = 100, plating_um = 20;
    double taper_length_um = 2000, line_length_um = 2000;
    double backdrill_um = 0;  // Planned stub removal, not emitted by the footprint.
    Box board_um;
    std::vector<Box> keepouts_um;
    double max_protrusion_um = 0, headroom_um = 0, bend_space_um = 0, bulkhead_um = 0;
    std::string reference = "J1", signal = "RF", ground = "GND";
};

struct CoaxSection {
    double x_um, width_um, gap_um;
};

struct CoaxAntipad {
    std::string layer;
    double depth_um;
    Box cutout_um;
};

struct CoaxLaunch {
    double width_um = 0, gap_um = 0, z0_ohm = 0, effective_er = 0;
    double pad_before_pf = 0, pad_after_pf = 0;  // Parallel-plate component only.
    double pitch_limit_um = 0, max_pitch_um = 0, return_web_um = 0;
    double protrusion_um = 0, stub_resonance_hz = 0;
    std::vector<CoaxSection> taper;
    std::vector<CoaxAntipad> antipads;
    std::vector<Vec2> fence_um;  // Ordered along the perimeter, open at the feed and board edge.
    Em3dCutout cutout;           // Local coordinates. Translate points with the placed footprint.
    std::string kicad_mod, json;
};

struct KiCadPcb;

class CoaxLaunchSynthesizer {
public:
    // Refuse incompatible drawings, stackups or missing returns with
    // std::invalid_argument. A candidate still needs refill, DRC and 3D EM.
    [[nodiscard]] static CoaxLaunch synthesize(const CoaxLaunchSpec&);

    // After placement and refill, require the shell, fence and line to share
    // uninterrupted local returns. The board must use the drawing orientation.
    [[nodiscard]] static Em3dCutout audit_returns(const CoaxLaunchSpec&, const KiCadPcb&);
};

}  // namespace kr
