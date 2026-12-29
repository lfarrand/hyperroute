// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct Em3dPadRef {
    std::string reference;
    std::string number;  // An empty number selects all pads of a component for the region only.
};

struct Em3dTerminal {
    Em3dPadRef pad;
    std::string layer;
    std::string net;
    // An explicit point must touch the selected pad or, without a pad, a filled plane.
    std::optional<Vec2> position_um = {};
};

struct Em3dPort {
    std::string name;
    Em3dTerminal signal;
    Em3dTerminal return_conductor;
};

struct Em3dCutout {
    // Supply one box or the pads of a loop, connector or group.
    // Use KiCad coordinates and dimensions on the nanometer grid.
    std::optional<Box> box_um;
    std::vector<Em3dPadRef> pads;
    double margin_um = 0;  // Extend the region on each side before the cut.
    double boundary_padding_um = 0;  // Add air on all six faces after the cut.
    std::optional<double> plating_um;  // The barrel wall thickness for vias and plated holes.
    std::vector<Em3dPort> ports;
};

// Return the complete version 1 JSON package. The geometry uses integer nanometers.
// A contract error throws std::invalid_argument with an em.* code.
std::string export_em3d_cutout(std::string_view kicad_pcb, const Em3dCutout& request);

}  // namespace kr
