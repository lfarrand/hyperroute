// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once
#include "assisted_fixture.hpp"
#include "kr/ai_board_optimizer.hpp"

namespace kr::optimizer_fixture {
inline GhostDesign board(bool bypass = false) {
    auto d = assisted_fixture::design();
    d.pcb.erase(d.pcb.find("(zone"));
    d.pcb += R"(
(footprint "Power"(layer "F.Cu")(at 5 35)(property "Reference" "J1")
 (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "VDD"))
 (pad "2" thru_hole circle(at 0 5)(size 1 1)(drill 0.5)(layers "*.Cu" "*.Mask")(net "GND")))
(footprint "Power"(layer "F.Cu")(at 35 35)(property "Reference" "J2")
 (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "VDD"))
 (pad "2" thru_hole circle(at 0 5)(size 1 1)(drill 0.5)(layers "*.Cu" "*.Mask")(net "GND")))
(segment(start 5 35)(end 35 35)(width 0.2)(layer "F.Cu")(net "VDD"))
(segment(start 5 40)(end 35 40)(width 0.2)(layer "F.Cu")(net "GND"))
(segment(start 5 40)(end 35 40)(width 0.2)(layer "B.Cu")(net "GND"))
(footprint "Load"(layer "F.Cu")(at 20 20)(property "Reference" "U1")
 (fp_rect(start -1 -1)(end 1 1)(layer "F.CrtYd")(width 0.05))
 (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "DATA")))
(footprint "Load"(layer "F.Cu")(at 17 20)(property "Reference" "U2")
 (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "BIAS")))
(footprint "Output"(layer "F.Cu")(at 40 20)(property "Reference" "J3")
 (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "DATA")))
)";
    if (bypass) d.pcb += R"(
(footprint "IC"(layer "F.Cu")(at 10 50)(property "Reference" "U3")
 (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "VDD"))
 (pad "2" smd rect(at 0 2)(size 1 1)(layers "F.Cu")(net "GND")))
(footprint "Cap"(layer "F.Cu")(at 31 50)(property "Reference" "C1")
 (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "VDD"))
 (pad "2" smd rect(at 0 2)(size 1 1)(layers "F.Cu")(net "GND")))
)";
    d.pcb += ")";
    return d;
}

inline GhostProject project() {
    auto p = assisted_fixture::project();
    p.paths.clear();
    p.thermal_cell_um = 1000;
    p.models = [](const GhostDesign& d) {
        return GhostModels{d.sha256(), "V1 out 0 3\nR1 out 0 10k\n.op\n.probe out\n",
                           {{"U1", .4}, {"U2", .3}}};
    };
    return p;
}

inline pareto::Optimization options(pareto::Goal goal) {
    pareto::Optimization o;
    o.supply = "VDD";
    o.via_usd = .2;
    o.copper_usd_per_mm2 = .01;
    o.limits.goal = goal;
    return o;
}
} // namespace kr::optimizer_fixture
