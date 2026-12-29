// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_contract.hpp"
#include "kr/zone_refill_preview.hpp"

namespace kr {

// Use KiCad coordinates in um. Supply the project and custom rules with the board.
// A preview returns a checked copy or throws. It never writes the source board.
struct RfViaSpec {
    std::string net, first_layer, last_layer;
    double diameter_um = 0, drill_um = 0, pitch_um = 0;
    double clearance_um = 200, edge_um = 500, hole_gap_um = 250;
};

struct StitchGrid {
    Shape region;
    double inset_um = 0;  // From the pad rim. Start at the inset of the bounding box.
    bool staggered = false;
};

enum class FenceSide { Left, Right, Both };
struct RfFence {
    std::vector<std::string> track_uuids;  // In path order.
    Vec2 origin_um;                       // First endpoint, independent of track direction.
    double offset_um = 0;                 // Centre to centre.
    FenceSide side = FenceSide::Both;
};

struct FenceGap {
    FenceSide side;
    double from_um, to_um;  // Distance along the offset path.
};

struct RfViaPreview {
    std::string board;
    std::vector<KiCadVia> vias;
    std::vector<FenceGap> uncovered;
};

RfViaPreview stitch_grid(const ZoneRefillInput&, const RfViaSpec&, const StitchGrid&,
                         const ZoneRefillRunner& = kicad_zone_runner());
RfViaPreview fence_tracks(const ZoneRefillInput&, const RfViaSpec&, const RfFence&,
                          const ZoneRefillRunner& = kicad_zone_runner());

enum class RfKind { Junction, OpenStub, Miter, Linear, Klopfenstein, EdgeCoupled, BranchLine, Wilkinson };

struct RfPrimitive {
    RfKind kind = RfKind::Junction;
    std::string reference, net, layer, ground, reference_layer;
    Vec2 origin_um, axis;  // Input port and unit vector into the part.
    double width_um = 0, length_um = 0;  // Trunk or input lead.
    double second_width_um = 0, branch_um = 0;  // Output, branch or arm width and branch length.
    std::string coupled_net;
    double gap_um = 0, frequency_hz = 0;
    double taper_a = 0;  // Klopfenstein parameter acosh(Gamma0 / Gamma_max).
    double impedance_ohm = 0;  // Wilkinson port impedance.
    double clearance_um = 200, edge_um = 500;
};

struct RfPort {
    Vec2 centre_um, outward;
    double width_um;
    Em3dPort em;
};

struct RfPreview {
    std::string board;
    std::vector<RfPort> ports;
    double area_um2 = 0;
    double isolation_resistor_ohm = 0;  // Fit across the two Wilkinson outputs.
};

// Read the editable parameters from the footprint. Regenerate with the same reference.
RfPrimitive read_rf_primitive(const KiCadPcb&, const std::string& reference);
RfPreview preview_rf(const ZoneRefillInput&, const RfPrimitive&,
                     const ZoneRefillRunner& = kicad_zone_runner());

}  // namespace kr
