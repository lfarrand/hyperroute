// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "kr/dual_limit_drc.hpp"
#include "strict_json.hpp"

namespace {

kr::KiCadPcb board(std::string body) {
    return kr::read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "audit")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
        (net 0 "") (net 1 "GND") (net 2 "S"))" + body + ")");
}

kr::KiCadPcb thermal_pad() {
    return board(R"(
        (footprint "Test:Thermal" (layer "F.Cu") (at 0 0)
          (property "Reference" "J1")
          (pad "A2" thru_hole circle (at 0 0) (size 2 2) (drill 0.5) (layers "*.Cu") (net 1 "GND")))
        (zone (net 1) (net_name "GND") (layer "F.Cu")
          (polygon (pts (xy -4 -4) (xy 4 -4) (xy 4 4) (xy -4 4)))
          (filled_polygon (layer "F.Cu") (pts (xy -4 -4) (xy 4 -4) (xy 4 -3) (xy -4 -3))))
    )");
}

void spoke(kr::KiCadZone& zone, double angle, std::string layer = "F.Cu", double half_width = 60) {
    kr::KiCadFilledPolygon f;
    f.layer = layer;
    f.net_name = zone.net_name;
    f.pts_um = {{500, -half_width}, {2500, -half_width}, {2500, half_width}, {500, half_width}};
    for (auto& p : f.pts_um) p = kr::rotate(p, angle);
    zone.filled_polygons.push_back(f);
}

kr::ThermalSpokeAudit single(const kr::KiCadPcb& pcb, int minimum = 2) {
    const auto rows = kr::audit_thermal_spoke_starvation(pcb, minimum);
    REQUIRE(rows.size() == 1);
    return rows.front();
}

}  // namespace

TEST_CASE("Dual limits keep production hits across the inclusive nm band", "[dual_limit_drc]") {
    auto pcb = board("");
    for (const double width : {99.499, 99.500, 100.0, 100.500, 100.501, 119.999, 120.0}) {
        kr::KiCadSegment track;
        track.width_um = width;
        track.net_name = "GND";
        track.layer = "F.Cu";
        track.start_um = {0, width * 1000};
        track.end_um = {1000, width * 1000};
        pcb.segments.push_back(track);
    }
    kr::FabCapabilityProfile fab;
    fab.min_track_width_um = 120;
    const auto project = kr::parse_dual_limit_project(R"({
        "board":{"design_settings":{"rules":{"min_track_width":0.1, "min_resolved_spokes":3}}},
        "net_settings":{"classes":[{"name":"Default","track_width":0.75}]}})");
    CHECK(project.min_resolved_spokes == 3);
    const auto report = kr::reconcile_dual_limit_drc(pcb, project, fab);
    REQUIRE(report.findings.size() == 6);
    const auto& row = report.limit_comparison.front();
    CHECK(row.project_limit_nm == 100000);
    CHECK(row.fabrication_limit_nm == 120000);
    CHECK(row.project_violation == 1);
    CHECK(row.at_project_limit == 3);
    CHECK(row.fabrication_only == 2);
    CHECK(row.at_fabrication_limit == 6);
    CHECK(report.findings[0].attribution == "project_violation");
    CHECK(report.findings[1].attribution == "at_project_limit");
    CHECK(report.findings[4].attribution == "fabrication_only");
    CHECK(report.findings[4].measured_nm == 100501);
    CHECK(kr::reconcile_dual_limit_drc(pcb, project, fab, 0).limit_comparison.front().at_project_limit == 1);
    const auto saved = kr::format_fab_profile_audit_json(kr::audit_board_fab_profile(pcb, fab));
    CHECK(kr::format_fab_profile_audit_json(report.production) == saved);
    std::reverse(pcb.segments.begin(), pcb.segments.end());
    CHECK(kr::reconcile_dual_limit_drc(pcb, project, fab).findings == report.findings);
    CHECK_THROWS_AS(kr::reconcile_dual_limit_drc(pcb, project, fab, -1), std::invalid_argument);
    CHECK_THROWS_AS(kr::reconcile_dual_limit_drc(pcb, project, fab, std::numeric_limits<std::int64_t>::max()),
                    std::invalid_argument);
}

TEST_CASE("Project errors survive looser fabrication rules and severity cannot suppress production", "[dual_limit_drc]") {
    const auto pcb = board(R"(
        (segment (start 1 1) (end 2 1) (width 0.1) (layer "F.Cu") (net 1))
        (segment (start 1 1) (end 2 1) (width 0.1) (layer "F.Cu") (net 1)))");
    kr::FabCapabilityProfile fab;
    fab.min_track_width_um = 90;
    auto project = kr::parse_dual_limit_project(R"({"board":{"design_settings":{
        "rules":{"min_track_width":0.15}, "rule_severities":{"track_width":"error"}}}})");
    auto report = kr::reconcile_dual_limit_drc(pcb, project, fab);
    REQUIRE(report.findings.size() == 2);
    CHECK_FALSE(report.findings.front().fabrication_violation);
    CHECK(report.limit_comparison.front().project_violation == 2);
    fab.min_track_width_um = 150;
    report = kr::reconcile_dual_limit_drc(pcb, project, fab);
    CHECK(report.findings.size() == 2);
    CHECK(report.limit_comparison.front().at_fabrication_limit == 2);
    const auto saved = kr::format_fab_profile_audit_json(report.production);
    for (const auto* severity : {"ignore", "warning"}) {
        project.rule_severities["track_width"] = severity;
        const auto filtered = kr::reconcile_dual_limit_drc(pcb, project, fab);
        CHECK(filtered.limit_comparison.front().project_violation == 0);
        CHECK(filtered.limit_comparison.front().fabrication_only == 2);
        CHECK_FALSE(filtered.production.hard_limits_passed());
        CHECK(kr::format_fab_profile_audit_json(filtered.production) == saved);
    }
    CHECK(kr::reconcile_dual_limit_drc(pcb, {}, fab).limit_comparison.front().fabrication_only == 2);
    CHECK_THROWS_AS(kr::parse_dual_limit_project("{"), std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_dual_limit_project(R"({"board":{"design_settings":{"rules":{"min_resolved_spokes":-1}}}})"),
                    std::invalid_argument);
}

TEST_CASE("Project minima use the correct copper, edge, hole and ring measurements", "[dual_limit_drc]") {
    const auto pcb = board(R"(
        (gr_rect (start 0 0) (end 20 20) (layer "Edge.Cuts") (width 0.05))
        (segment (start 2 0.05) (end 5 0.05) (width 0.1) (layer "F.Cu") (net 1))
        (segment (start 2 0.25) (end 5 0.25) (width 0.1) (layer "F.Cu") (net 2))
        (via (at 7 7) (size 0.3) (drill 0.2) (layers "F.Cu" "B.Cu") (net 1))
        (via (at 7.35 7) (size 0.3) (drill 0.2) (layers "F.Cu" "B.Cu") (net 1))
        (footprint "Test:Mount" (layer "F.Cu") (at 10 10)
          (property "Reference" "H1")
          (pad "" np_thru_hole circle (at 0 0) (size 1 1) (drill 1) (layers "*.Cu"))
          (pad "1" thru_hole circle (at 3 0) (size 1.1 1.1) (drill 1) (layers "*.Cu") (net 1 "GND")))
        (segment (start 9 10.65) (end 14 10.65) (width 0.1) (layer "F.Cu") (net 2)))");
    const auto project = kr::parse_dual_limit_project(R"({"board":{"design_settings":{"rules":{
        "min_clearance":0.12, "min_through_hole_diameter":0.25, "min_via_annular_width":0.075,
        "min_copper_edge_clearance":0.1, "min_hole_to_hole":0.16, "min_hole_clearance":0.09}}}})");
    kr::FabCapabilityProfile fab;
    fab.min_copper_spacing_um = 150;
    fab.min_via_drill_um = 220;
    fab.min_via_annular_ring_um = 60;
    fab.min_pth_annular_ring_um = 60;
    fab.min_copper_to_routed_edge_um = 100;
    fab.via_to_via_um = 200;
    fab.npth_to_copper_um = 130;
    const auto report = kr::reconcile_dual_limit_drc(pcb, project, fab);
    for (const auto* rule : {"clearance", "via_drill", "annular_ring", "edge_clearance", "hole_to_hole", "npth_clearance"}) {
        CAPTURE(rule);
        const auto it = std::find_if(report.findings.begin(), report.findings.end(),
                                     [&](const auto& f) { return f.constraint == rule; });
        REQUIRE(it != report.findings.end());
        CHECK(it->fabrication_violation);
        if (it->constraint == "npth_clearance") {
            CHECK(it->attribution == "fabrication_only");
            CHECK(it->measured_nm == 100000);
            CHECK(it->subject == "H1-");
            CHECK(it->x_nm == 10000000);
            CHECK(it->y_nm == 10000000);
        } else CHECK(it->attribution == "project_violation");
    }
    CHECK(std::count_if(report.findings.begin(), report.findings.end(),
                        [](const auto& f) { return f.constraint == "npth_clearance"; }) == 1);
    CHECK(std::count_if(report.findings.begin(), report.findings.end(),
                        [](const auto& f) { return f.constraint == "annular_ring"; }) == 3);
    auto contact = project;
    contact.rules.min_copper_edge_clearance_um = 0;
    const auto zero = kr::reconcile_dual_limit_drc(pcb, contact, fab);
    CHECK(std::count_if(zero.findings.begin(), zero.findings.end(), [](const auto& f) {
        return f.constraint == "edge_clearance" && f.attribution == "at_project_limit" && f.fabrication_violation;
    }) == 1);
}

TEST_CASE("Cached thermal contacts cover zero to four distinct spokes", "[dual_limit_drc]") {
    auto pcb = thermal_pad();
    for (int count = 0; count <= 4; ++count) {
        CAPTURE(count);
        const auto row = single(pcb);
        CHECK(row.reference == "J1");
        CHECK(row.pad_number == "A2");
        CHECK(row.layer == "F.Cu");
        CHECK(row.net == "GND");
        CHECK(row.min_resolved_spokes == 2);
        CHECK(row.fill_spokes == count);
        CHECK(row.resolved_spokes == count);
        CHECK(row.status == (count < 2 ? "starved_thermal" : "thermal"));
        CHECK(single(pcb, count).status == "thermal");
        CHECK(single(pcb, count + 1).status == "starved_thermal");
        spoke(pcb.zones.front(), count * 90);
    }
    CHECK_THROWS_AS(kr::audit_thermal_spoke_starvation(pcb, -1), std::invalid_argument);
}

TEST_CASE("Only thermal connections with cached copper receive a spoke verdict", "[dual_limit_drc]") {
    auto pcb = thermal_pad();
    auto& zone = pcb.zones.front();
    auto& pad = pcb.footprints.front().pads.front();
    zone.filled_polygons.clear();
    CHECK(single(pcb).status == "unfilled");
    spoke(zone, 0);
    zone.connect_pads_mode = "yes";
    CHECK(single(pcb).status == "solid");
    pad.zone_connect = 1;
    CHECK(single(pcb).status == "starved_thermal");
    pad.zone_connect = 0;
    CHECK(single(pcb).status == "disconnected");
    pad.zone_connect = 2;
    zone.connect_pads_mode = "thermal";
    CHECK(single(pcb).status == "solid");
    pad.zone_connect.reset();
    zone.connect_pads_mode = "no";
    CHECK(single(pcb).status == "disconnected");
    zone.connect_pads_mode = "thru_hole_only";
    CHECK(single(pcb).status == "starved_thermal");
    pad.pad_type = "smd";
    CHECK(single(pcb).status == "solid");
    zone.connect_pads_mode = "thermal";
    zone.filled_polygons.front().pts_um = zone.outline_um;
    CHECK(single(pcb).status == "solid");
    pad.pad_shape = "custom";
    CHECK(single(pcb).status == "unsupported");
    zone.cutouts_um.push_back(zone.outline_um);
    CHECK(kr::audit_thermal_spoke_starvation(pcb).empty());
    zone.cutouts_um.clear();
    zone.is_keepout = true;
    CHECK(kr::audit_thermal_spoke_starvation(pcb).empty());
    zone.is_keepout = false;
    zone.net_name = "S";
    CHECK(kr::audit_thermal_spoke_starvation(pcb).empty());
}

TEST_CASE("Rotated straight and rounded perimeters resolve narrow contacts and reject corner misses", "[dual_limit_drc]") {
    auto pcb = thermal_pad();
    auto& pad = pcb.footprints.front().pads.front();
    auto& zone = pcb.zones.front();
    pad.size_um = {4000, 2000};
    pad.rotation_deg = 33;
    pad.drill_offset_um = {200, 50};
    const auto world = [&](kr::Vec2 p) { return kr::rotate(p + pad.drill_offset_um, -33); };
    kr::KiCadFilledPolygon f;
    f.layer = "F.Cu";
    f.pts_um = {world({1990, -0.01}), world({2100, -0.01}), world({2100, 0.01}), world({1990, 0.01})};
    zone.filled_polygons.push_back(f);
    f.pts_um = {world({1950, 900}), world({2100, 900}), world({2100, 950}), world({1950, 950})};
    zone.filled_polygons.push_back(f);
    pad.pad_shape = "rect";
    CHECK(single(pcb).resolved_spokes == 2);
    pad.pad_shape = "oval";
    CHECK(single(pcb).resolved_spokes == 1);
    pad.pad_shape = "roundrect";
    pad.roundrect_rratio = 0.25;
    CHECK(single(pcb).resolved_spokes == 1);
    pad.size_um = {2000, 4000};
    pad.pad_shape = "oval";
    CHECK(single(pcb).resolved_spokes == 0);
}

TEST_CASE("Shared vertices, tangencies, slit holes and overlapping islands do not create spokes", "[dual_limit_drc]") {
    auto pcb = thermal_pad();
    auto& zone = pcb.zones.front();
    kr::KiCadFilledPolygon f;
    f.layer = "F.Cu";
    // The two shared crossing vertices delimit one contact. A tangent only touches the pad.
    f.pts_um = {{500, 0}, {800, -600}, {1600, 0}, {800, 600}};
    zone.filled_polygons.push_back(f);
    zone.filled_polygons.push_back(f);
    f.pts_um = {{-1000, 0}, {-1400, 300}, {-1400, -300}};
    zone.filled_polygons.push_back(f);
    CHECK(single(pcb).resolved_spokes == 1);
    // A hole cut through the centre of the pad leaves two separate contacts.
    f.pts_um = {{-3000, -3000}, {3000, -3000}, {3000, 3000}, {-3000, 3000}, {-3000, -3000},
                {-300, -2000}, {-300, 2000}, {300, 2000}, {300, -2000}, {-300, -2000}, {-3000, -3000}};
    zone.filled_polygons = {f};
    CHECK(single(pcb).resolved_spokes == 2);
    std::reverse(zone.filled_polygons.front().pts_um.begin(), zone.filled_polygons.front().pts_um.end());
    CHECK(single(pcb).resolved_spokes == 2);
}

TEST_CASE("Track exits count once on the right net and layer, separate from cached contacts", "[dual_limit_drc]") {
    auto pcb = thermal_pad();
    spoke(pcb.zones.front(), 0);
    kr::KiCadSegment s;
    s.net_name = "GND";
    s.layer = "F.Cu";
    s.width_um = 120;
    s.end_um = {2000, 0};
    pcb.segments.push_back(s);  // Already filled.
    s.end_um = {0, 500};
    pcb.segments.push_back(s);  // Entirely inside.
    s.end_um = {-2000, 0};
    s.net_name = "S";
    pcb.segments.push_back(s);
    s.net_name = "GND";
    s.layer = "B.Cu";
    pcb.segments.push_back(s);
    CHECK(single(pcb).status == "starved_thermal");
    s.layer = "F.Cu";
    pcb.segments.push_back(s);
    CHECK(single(pcb).track_exits == 0);  // Dangling.
    auto& fills = pcb.zones.front().filled_polygons;
    kr::KiCadFilledPolygon island;
    island.layer = "F.Cu";
    island.pts_um = {{-2400, -500}, {-1600, -500}, {-1600, 500}, {-2400, 500}};
    fills.push_back(island);
    CHECK(single(pcb).track_exits == 0);  // The far endpoint lands on a separate island.
    fills.pop_back();
    fills.back().pts_um = {{500, -150}, {2500, -150}, {2500, 2500}, {-2500, 2500}, {-2500, -500},
                           {-1500, -500}, {-1500, 1500}, {1500, 1500}, {1500, 150}, {500, 150}};
    std::swap(s.start_um, s.end_um);
    pcb.segments.push_back(s);
    const auto row = single(pcb);
    CHECK(row.fill_spokes == 1);
    CHECK(row.track_exits == 1);
    CHECK(row.resolved_spokes == 2);
    CHECK(row.status == "thermal");
    kr::KiCadArc arc;
    arc.layer = "F.Cu";
    arc.net_name = "GND";
    arc.width_um = 120;
    arc.mid_um = {1000, 1000};
    arc.end_um = {0, 2000};
    pcb.arcs.push_back(arc);
    CHECK(single(pcb).track_exits == 2);
}

TEST_CASE("Split zones combine per layer and reports repeat without modifying the input", "[dual_limit_drc]") {
    auto pcb = thermal_pad();
    auto& zone = pcb.zones.front();
    zone.layers.push_back("B.Cu");
    spoke(zone, 0);
    spoke(zone, 0, "B.Cu");
    auto split = zone;
    split.filled_polygons.clear();
    spoke(split, 90);
    pcb.zones.push_back(split);
    const auto before = pcb.serialize();
    const auto rows = kr::audit_thermal_spoke_starvation(pcb);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].layer == "B.Cu");
    CHECK(rows[0].status == "starved_thermal");
    CHECK(rows[1].layer == "F.Cu");
    CHECK(rows[1].resolved_spokes == 2);
    CHECK(rows[1].status == "thermal");
    auto report = kr::reconcile_dual_limit_drc(pcb, {}, {});
    const auto text = kr::format_dual_limit_drc_json(report, rows);
    kr::detail::JsonValue json;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(json, error));
    CHECK(json.obj_val.at("thermal_spokes").arr_val.size() == 2);
    CHECK(text.find("starved_thermal") != std::string::npos);
    CHECK(pcb.serialize() == before);
    std::reverse(pcb.zones.begin(), pcb.zones.end());
    CHECK(kr::audit_thermal_spoke_starvation(pcb) == rows);
    CHECK(kr::format_dual_limit_drc_json(report, kr::audit_thermal_spoke_starvation(pcb)) == text);
}
