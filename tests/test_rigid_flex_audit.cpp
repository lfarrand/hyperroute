// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rigid_flex_audit.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>

namespace {

using namespace kr;

const std::string spec = R"({
  "schema_version":1, "tolerance_deg":5,
  "stackup_zones":[
    {"kind":"rigid","polygon_nm":[[0,0],[3000000,0],[3000000,4000000],[0,4000000]],
     "copper_layers":["F.Cu","In1.Cu","In2.Cu","B.Cu"]},
    {"kind":"flex","polygon_nm":[[3000000,0],[9000000,0],[9000000,4000000],[3000000,4000000]],
     "copper_layers":["F.Cu","B.Cu"],"dielectric_nm":50000},
    {"kind":"rigid","polygon_nm":[[9000000,0],[12000000,0],[12000000,4000000],[9000000,4000000]],
     "copper_layers":["F.Cu","In1.Cu","In2.Cu","B.Cu"]}],
  "bend_zones":[{"polygon_nm":[[5000000,0],[7000000,0],[7000000,4000000],[5000000,4000000]],
                 "axis_nm":[[6000000,0],[6000000,4000000]],"min_radius_nm":1000000,"angle_deg":90}],
  "stiffeners":[{"polygon_nm":[[500000,500000],[2000000,500000],[2000000,3500000],[500000,3500000]],
                 "side":"back","keepout_nm":100000}],
  "coverlay_openings":[{"polygon_nm":[[800000,1800000],[1200000,1800000],[1200000,2200000],[800000,2200000]],
                        "side":"front"}]
})";

std::string change(const std::string& from, const std::string& to) {
    auto s = spec;
    return s.replace(s.find(from), from.size(), to);
}

KiCadSegment trace(Vec2 a, Vec2 b, double width = 100, std::string layer = "F.Cu") {
    KiCadSegment t;
    t.start_um = a;
    t.end_um = b;
    t.width_um = width;
    t.net_name = "CLK";
    t.layer = layer;
    return t;
}

KiCadPcb control() {
    KiCadPcb pcb;
    for (auto name : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
        auto& l = pcb.layers.emplace_back();
        l.canonical_name = name;
        l.is_copper = true;
        l.copper_order = static_cast<int>(pcb.layers.size()) - 1;
    }
    auto& fp = pcb.footprints.emplace_back();
    fp.reference = "J1";
    auto& p = fp.pads.emplace_back();
    p.pad_number = "1";
    p.pad_shape = "rect";
    p.pad_type = "smd";
    p.position_um = {1000, 2000};
    p.size_um = {300, 300};
    p.net_name = "CLK";
    p.copper_layers = {"F.Cu"};
    pcb.segments = {trace({1000, 2000}, {2000, 2000}), trace({2000, 2000}, {4000, 2000}, 160),
                    trace({4000, 2000}, {8000, 2000}), trace({8000, 2000}, {10000, 2000}, 160),
                    trace({10000, 2000}, {11000, 2000})};
    return pcb;
}

RigidFlexFinding finding(const RigidFlexReport& r, const std::string& code) {
    REQUIRE(r.status == RigidFlexStatus::Fail);
    auto it = std::find_if(r.findings.begin(), r.findings.end(), [&](const auto& f) { return f.code == code; });
    REQUIRE(it != r.findings.end());
    return *it;
}

TEST_CASE("Rigid-flex sidecar keeps two rigid islands and their flex tail separate", "[rigid-flex]") {
    auto s = parse_rigid_flex(spec);
    REQUIRE(s.stackup_zones.size() == 3);
    CHECK_FALSE(s.stackup_zones.front().dielectric_nm.has_value());
    CHECK(s.stackup_zones[1].dielectric_nm == 50000);
    CHECK(s.bend_zones[0].min_radius_nm == 1000000);
    CHECK(s.bend_zones[0].angle_deg == 90);
    CHECK(s.stiffeners[0].side == "back");
    auto pcb = control();
    auto r = audit_rigid_flex(pcb, spec);
    CHECK(r.status == RigidFlexStatus::Pass);
    CHECK(r.unknown.empty());
    CHECK(r.findings.empty());
    CHECK(r.compatibility.find("20260206") != std::string::npos);
    CHECK(pcb.segments[1].width_um == 160);
}

TEST_CASE("Rigid-flex reader rejects incomplete and ambiguous intent", "[rigid-flex]") {
    for (const auto& bad : {std::string{}, std::string("{}"), change("schema_version", "version"),
             change("version\":1", "version\":2"), change("version\":1", "version\":1,\"schema_version\":1"),
             change(",\"dielectric_nm\":50000", ""), change("50000}", "0}"), change("100000}", "-1}"),
             change("\"angle_deg\":90", "\"angle_deg\":181"), change("6000000,4000000", "6000000,0"),
             change("back", "left"), change("500000,500000", "500000.5,500000"),
             change("[3000000,0],[3000000,4000000]", "[3000000,4000000],[3000000,0]"),
             change("F.Cu\",\"In1.Cu", "F.Cu\",\"F.Cu"), change("tolerance_deg\":5", "tolerance_deg\":90"),
             change("\"coverlay_openings\"", "\"missing\"")}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(parse_rigid_flex(bad), std::invalid_argument);
        auto r = audit_rigid_flex(control(), bad);
        CHECK(r.status == RigidFlexStatus::Incomplete);
        CHECK_FALSE(r.unknown.empty());
    }
    CHECK(audit_rigid_flex_file(control(), "nonexistent-item-514.kicad_pcb").status == RigidFlexStatus::Incomplete);
}

TEST_CASE("Bend and stiffener exclusions use the full physical feature", "[rigid-flex]") {
    auto pcb = control();
    auto& pad = pcb.footprints[0].pads[0];
    SECTION("via centre outside, copper inside") {
        auto& v = pcb.vias.emplace_back();
        v.position_um = {4900, 2000};
        v.size_um = 300;
        v.drill_um = 150;
        v.start_layer = "F.Cu";
        v.span_layers = {"F.Cu", "B.Cu"};
        auto f = finding(audit_rigid_flex(pcb, spec), "bend.keepout");
        CHECK(f.element == "via[0]");
        CHECK(f.position_nm.x == 4900000);
        v.position_um.x = 6000;
        CHECK(finding(audit_rigid_flex(pcb, spec), "bend.keepout").position_nm.x == 6000000);
    }
    SECTION("opposite-face stiffener clearance includes the pad radius") {
        pad.pad_shape = "circle";
        pad.position_um.x = 1750;
        CHECK(finding(audit_rigid_flex(pcb, spec), "stiffener.edge").element == "J1.1");
        auto r = audit_rigid_flex(pcb, change("100000}", "99000}"));
        CHECK(finding(r, "coverlay.alignment").feature == "coverlay[0]");
        CHECK(r.findings.size() == 1);
    }
    SECTION("plated hole and pad") {
        pad.position_um = {6000, 2500};
        pad.pad_type = "thru_hole";
        pad.drill_um = 100;
        pad.drill_size_um = {100, 100};
        auto r = audit_rigid_flex(pcb, spec);
        CHECK(finding(r, "bend.keepout").element == "J1.1");
        CHECK(std::any_of(r.findings.begin(), r.findings.end(), [](const auto& f) {
            return f.code == "bend.keepout" && f.element == "J1.1.drill";
        }));
    }
}

TEST_CASE("Bend angle, corners and adjacent flex copper have distinct witnesses", "[rigid-flex]") {
    auto pcb = control();
    SECTION("tolerance and perpendicularity") {
        pcb.segments.push_back(trace({4500, 500}, {7500, 700}));
        CHECK(audit_rigid_flex(pcb, spec).status == RigidFlexStatus::Pass);
        pcb.segments.back().end_um.y = 1500;
        auto f = finding(audit_rigid_flex(pcb, spec), "bend.direction");
        CHECK(f.net_name == "CLK");
        CHECK(f.position_nm.x >= 5000000);
        CHECK(f.position_nm.x <= 7000000);
    }
    SECTION("joint at right angles") {
        pcb.segments.push_back(trace({6000, 500}, {4500, 500}));
        pcb.segments.push_back(trace({6000, 500}, {6000, 1000}));
        auto f = finding(audit_rigid_flex(pcb, spec), "bend.corner");
        CHECK(f.position_nm == exact::Point{6000000, 500000});
        CHECK(f.related_element == "segment[5]");
    }
    SECTION("adjacent in flex even with inner layers in rigid") {
        pcb.segments.push_back(trace({4500, 2090}, {7500, 2090}, 100, "B.Cu"));
        auto f = finding(audit_rigid_flex(pcb, spec), "bend.stacked");
        CHECK(f.layer == "B.Cu");
        CHECK(f.position_nm.y >= 2040000);
        pcb.segments.back() = trace({4500, 2110}, {7500, 2110}, 100, "B.Cu");
        CHECK(audit_rigid_flex(pcb, spec).status == RigidFlexStatus::Pass);
    }
    SECTION("overlap only outside bend") {
        pcb.segments.push_back(trace({3500, 2000}, {8000, 2350}, 100, "B.Cu"));
        CHECK(audit_rigid_flex(pcb, spec).status == RigidFlexStatus::Pass);
    }
    SECTION("crossing entirely inside the bend") {
        pcb.segments.push_back(trace({6000, 1500}, {6000, 2500}, 100, "B.Cu"));
        auto f = finding(audit_rigid_flex(pcb, spec), "bend.stacked");
        CHECK(f.position_nm == exact::Point{6000000, 2000000});
    }
}

TEST_CASE("Rigid-flex transitions require local reinforcement on the routed layer", "[rigid-flex]") {
    auto pcb = control();
    SECTION("forbidden layer on the edge of flex") {
        pcb.segments.push_back(trace({1000, 1000}, {2980, 1000}, 100, "In1.Cu"));
        auto f = finding(audit_rigid_flex(pcb, spec), "stackup.layer");
        CHECK(f.layer == "In1.Cu");
        CHECK(f.feature == "stackup[1]");
    }
    SECTION("plain crossing and saved copper flare") {
        pcb.segments[1].width_um = 100;
        auto f = finding(audit_rigid_flex(pcb, spec), "transition.anchor");
        CHECK(f.position_nm == exact::Point{3000000, 2000000});
        auto& z = pcb.zones.emplace_back();
        z.net_name = "CLK";
        auto& fill = z.filled_polygons.emplace_back();
        fill.layer = "F.Cu";
        fill.pts_um = {{2800, 1820}, {2800, 2180}, {3200, 2000}};
        CHECK(audit_rigid_flex(pcb, spec).status == RigidFlexStatus::Pass);
        z.net_name = "OTHER";
        CHECK(finding(audit_rigid_flex(pcb, spec), "transition.anchor").element == "segment[1]");
    }
    SECTION("a junction exactly on the boundary cannot bypass the anchor check") {
        pcb.segments[1] = trace({2000, 2000}, {3000, 2000});
        pcb.segments.push_back(trace({4000, 2000}, {3000, 2000}));
        auto f = finding(audit_rigid_flex(pcb, spec), "transition.anchor");
        CHECK(f.position_nm.x == 3000000);
        pcb.segments.back().width_um = 150;
        CHECK(audit_rigid_flex(pcb, spec).status == RigidFlexStatus::Pass);
    }
}

TEST_CASE("Coverlay alignment and bend exposure are side-specific", "[rigid-flex]") {
    auto pcb = control();
    auto r = audit_rigid_flex(pcb, change("front", "back"));
    CHECK(finding(r, "coverlay.alignment").layer == "B.Cu");
    auto wide = change("1200000,1800000],[1200000,2200000", "6500000,1800000],[6500000,2200000");
    auto f = finding(audit_rigid_flex(pcb, wide), "coverlay.exposed");
    CHECK(f.related_element == "bend[0]");
    CHECK(f.position_nm.x >= 5000000);
    CHECK(f.position_nm.x <= 6500000);
    CHECK(finding(audit_rigid_flex(pcb, change("800000,1800000", "1000000,1800000")),
                  "coverlay.alignment").layer == "F.Cu");
    auto second = pcb.footprints[0].pads.front();
    second.pad_number = "2";
    second.pad_shape = "circle";
    second.size_um = {100, 100};
    second.position_um.x = 1230;
    pcb.footprints[0].pads.push_back(second);
    auto clipped = finding(audit_rigid_flex(pcb, spec), "coverlay.alignment");
    CHECK(clipped.element == "J1.2");
    CHECK(clipped.position_nm.x == 1200000);
}

TEST_CASE("Unmodelled rigid-flex features never give a clean result", "[rigid-flex]") {
    auto pcb = control();
    auto json = spec;
    SECTION("arc") { pcb.arcs.emplace_back(); }
    SECTION("copper graphics") {
        pcb.root = parse_kicad_sexpr(R"((kicad_pcb (gr_line (layer "F.Cu"))
            (footprint "J" (fp_poly (layer "B.Cu")) (fp_line (layer "F.SilkS")))))");
        CHECK(audit_rigid_flex(pcb, spec).unknown.size() == 2);
    }
    SECTION("via without a layer span") {
        auto& via = pcb.vias.emplace_back();
        via.position_um = {1300, 1100};
        via.size_um = 200;
    }
    SECTION("missing drill") { pcb.footprints[0].pads[0].pad_type = "thru_hole"; }
    SECTION("degenerate trace") { pcb.segments.push_back(trace({1, 1}, {1, 1})); }
    SECTION("native reader warning") { pcb.warnings.push_back("unsupported copper"); }
    SECTION("unknown stackup layer") { json = change("In2.Cu", "In7.Cu"); }
    SECTION("out of region axis") {
        json = change("6000000,0],[6000000,4000000", "2000000,0],[2000000,4000000");
    }
    SECTION("unsupported custom shape") { pcb.footprints[0].pads[0].pad_shape = "custom"; }
    SECTION("unsaved pour") { pcb.zones.emplace_back(); }
    SECTION("missing region") { pcb.segments.push_back(trace({14000, 50}, {15000, 50})); }
    auto r = audit_rigid_flex(pcb, json);
    CHECK(r.status == RigidFlexStatus::Incomplete);
    CHECK_FALSE(r.unknown.empty());
}

}  // namespace
