// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "kr/audit_report.hpp"

using namespace kr;

namespace {

// Synthetic TPS5430 power stage. The SW pads have a gap of 4 mm.
std::string power_stage(const std::string& sw) {
    return R"((kicad_pcb (version 20240108) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (net 0 "") (net 1 "SW") (net 2 "VIN")
      (gr_rect (start 0 0) (end 24 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Synthetic:TPS5430" (layer "F.Cu") (at 8 8) (property "Reference" "U1")
        (pad "8" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "SW"))
        (pad "7" smd rect (at 0 4) (size 2 2) (layers "F.Cu") (net 2 "VIN")))
      (footprint "Synthetic:L" (layer "F.Cu") (at 14 8) (property "Reference" "L1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "SW")))
      (footprint "Synthetic:C" (layer "F.Cu") (at 4 12) (property "Reference" "C1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "VIN")))
      (segment (start 4 12) (end 8 12) (width 1) (layer "F.Cu") (net 2))
    )" + sw + ")";
}

const std::string direct = R"((segment (start 8 8) (end 14 8) (width 0.5) (layer "F.Cu") (net 1)))";
const std::string detour = R"(
    (segment (start 8 8) (end 8 4) (width 0.25) (layer "F.Cu") (net 1))
    (segment (start 8 4) (end 14 4) (width 1) (layer "F.Cu") (net 1))
    (segment (start 14 4) (end 14 8) (width 1) (layer "F.Cu") (net 1)))";

}  // namespace

TEST_CASE("Net bounds: both synthetic power stages pass the original audit", "[net_bounds]") {
    for (const auto& route : {direct, detour}) {
        const auto pcb = read_kicad_pcb(power_stage(route));
        REQUIRE(pcb.pads_on_net("SW").size() == 2);
        CHECK(run_unified_board_audit(pcb).verdict.exit_code == 0);
    }
}
