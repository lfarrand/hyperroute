// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/net_stackup_preview.hpp"

namespace kr::net_fixture {
inline constexpr auto board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 0.67))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))
 (setup (stackup
  (layer "F.Cu" (type "copper") (thickness 0.035))
  (layer "dielectric 1" (type "core") (thickness 0.6) (material "FR4") (epsilon_r 4.2) (loss_tangent 0.02))
  (layer "B.Cu" (type "copper") (thickness 0.035))))
 (gr_rect (start 0 0) (end 24 16) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
 (footprint "Source" (layer "F.Cu") (at 4 8) (property "Reference" "U1" (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "VDD")))
 (footprint "Load" (layer "B.Cu") (at 20 8) (property "Reference" "U2" (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "B.Cu" "B.Mask") (net "VDD")))
 (footprint "Probe" (layer "F.Cu") (at 10 8.8) (property "Reference" "U3" (hide yes))
  (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu" "F.Mask") (net "SENSE")))
 (segment (start 4 8) (end 8 8) (width 0.3) (layer "F.Cu") (net "VDD"))
 (segment (start 8 8) (end 12 8) (width 0.18) (layer "F.Cu") (net "VDD")
  (uuid "1f000000-0000-4000-8000-000000000001"))
 (via (at 12 8) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "VDD")
  (uuid "1f000000-0000-4000-8000-000000000002"))
 (segment (start 12 8) (end 20 8) (width 0.3) (layer "B.Cu") (net "VDD"))
))";
inline constexpr auto project = R"({"board":{"design_settings":{"rules":{"min_clearance":0.1,"min_track_width":0.09}}},
 "net_settings":{"classes":[{"name":"Default","clearance":0.1}]}})";

inline GuiSnapshot source(std::string bytes = board) {
    return {42, std::make_shared<GuiDesign>(GuiDesign{std::move(bytes), project, {}, {}})};
}

inline NetSweep sweep() { return {1, 620, 4.1, 200, 180, .1, 20, "jlcpcb_2l_standard"}; }
} // namespace kr::net_fixture
