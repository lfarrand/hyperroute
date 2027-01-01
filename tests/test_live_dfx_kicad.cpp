// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/live_dfx_engine.hpp"
#include "kr/zone_refill_preview.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <sstream>

namespace {
using namespace kr;

std::string artwork(bool faults, int ink_y_mm) {
    std::ostringstream pcb;
    pcb << R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user "F.Silkscreen")
         (1 "F.Mask" user) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 22 12) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
 (gr_line (start 14 )" << ink_y_mm << ") (end 15.5 " << ink_y_mm << R"() (stroke (width 0.15) (type solid))
  (layer "F.SilkS"))
 (footprint "Probe" (layer "F.Cu") (at 0 0)
  (property "Reference" "J1" (at 10 2) (layer "F.SilkS") (hide yes))
  (pad "1" smd rect (at 5 5) (size 1 1) (layers "F.Cu") (net "GND"))
  (pad "2" smd rect (at 9 9) (size 1 1) (layers "F.Cu") (net "GND") (zone_connect 2))
  (pad "3" smd circle (at 15 5) (size 1.5 1.5) (layers "F.Cu" "F.Mask") (net "TP"))
  (pad "4" smd circle (at )" << (faults ? "16.6" : "17") << R"( 5) (size 1.5 1.5) (layers "F.Cu") (net "SIG")))
 (zone (net "GND") (layer "F.Cu") (hatch edge 0.5) (connect_pads (clearance 0.25)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3) (island_removal_mode 1))
  (polygon (pts (xy 1 1) (xy 12 1) (xy 12 11) (xy 1 11))))";
    if (faults) pcb << R"(
  (polygon (pts (xy 4.2 4) (xy 5.8 4) (xy 5.8 4.4) (xy 4.2 4.4)))
  (polygon (pts (xy 4.2 5.6) (xy 5.8 5.6) (xy 5.8 6) (xy 4.2 6)))
  (polygon (pts (xy 4 4.5) (xy 4.4 4.5) (xy 4.4 5.5) (xy 4 5.5))))";
    return pcb.str() + "))";
}

TEST_CASE("KiCad 10.0.9 checks the same silk, clearance and thermal edits", "[.][live_dfx_kicad]") {
    dfx::Rules rules;
    // Match the probe envelope to the test pad and KiCad's 0.2 mm copper rule.
    rules.probe_margin_um = 200;
    dfx::LiveEngine engine(rules);
    for (bool faults : {false, true}) {
        const int y = faults ? 5 : 3;
        const auto text = artwork(faults, y);
        const auto pcb = read_kicad_pcb(text);
        const auto& z = pcb.zones.at(0);
        const double ink = 1000. * y;
        dfx::Transaction edit{{
            {"ink", "F.Cu", "", dfx::Kind::Silk, Shape::capsule({14000, ink}, {15500, ink}, 75)},
            {"plane", "F.Cu", z.net_name, dfx::Kind::Zone, z.area(), 0, {},
             {z.clearance_um, z.thermal_gap_um, z.thermal_bridge_width_um, z.min_thickness_um}}}};
        for (const auto& p : pcb.footprints.at(0).pads) {
            if (faults && p.pad_number != "4") continue;
            edit.put.push_back({p.pad_number, "F.Cu", p.net_name, dfx::Kind::Pad, p.copper_shape_world()});
            edit.put.back().relief.solid_pad = p.zone_connect == 2;
            if (p.net_name == "TP")
                edit.put.push_back({"probe", "F.Cu", "", dfx::Kind::Probe, p.copper_shape_world(), 0, {}, {},
                                    p.pad_number});
        }
        std::multiset<std::string> predicted, actual;
        for (const auto& hit : engine.refresh(edit, 4)) {
            if (hit.defect == dfx::Defect::ProbeClearance) {
                CHECK(hit.measured == 100);
                predicted.insert("clearance");
            } else if (hit.defect == dfx::Defect::StarvedThermal) {
                CHECK(hit.measured == 1);
                predicted.insert("starved_thermal");
            } else {
                REQUIRE(hit.defect == dfx::Defect::SilkOverlap);
                predicted.insert("silk_over_copper");
            }
        }
        const auto checked = kicad_zone_runner()({text, {}, {}}, ZoneCheck::Refill, {});
        detail::JsonValue report;
        std::string error;
        REQUIRE(detail::StrictJsonParser(checked.drc_json).parse(report, error));
        const auto& fields = report.obj_val;
        REQUIRE(fields.at("kicad_version").str_val.starts_with("10.0.9"));
        CHECK(fields.at("unconnected_items").arr_val.empty());
        for (const auto& v : fields.at("violations").arr_val) actual.insert(v.obj_val.at("type").str_val);
        CHECK(actual.size() == (faults ? 3 : 0));
        CHECK(actual == predicted);
    }
}
} // namespace
