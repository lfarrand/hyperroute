// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <future>
#include <limits>
#include <numbers>
#include <string>

#include "kr/board_audit.hpp"
#include "kr/insulation_3d_z.hpp"
#include "kr/stackup_dispersion.hpp"
#include "router_surface.hpp"

namespace {
using namespace kr;
using Catch::Approx;

const std::string stack = R"((setup (stackup
    (layer "F.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 1" (type "core") (thickness 0.2))
    (layer "In1.Cu" (type "copper") (thickness 0.018))
    (layer "dielectric 2" (type "prepreg") (thickness 0.035) addsublayer (thickness 0.065))
    (layer "In2.Cu" (type "copper") (thickness 0.018))
    (layer "dielectric 3" (type "core") (thickness 0.3))
    (layer "B.Cu" (type "copper") (thickness 0.035)))))";

KiCadPcb board(const std::string& copper, const std::string& setup = stack) {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206) (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
        (net 1 "HV") (net 2 "LV")
        (gr_rect (start 0 0) (end 30 30) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
    )" + setup + copper + ")");
}

InsulationSpec rules(double minimum = 0.2, double maximum = 4) {
    return parse_insulation_json(R"({"schema_version":1,"domains":{"HV":["HV"],"LV":["LV"]},
        "pairs":[{"between":["HV","LV"],"working_voltage_v":400,"peak_voltage_v":500,
        "insulation_type":"basic","pollution_degree":2,"material_group":"I","standard":"Example",
        "edition":"1","supplied_by":"Test","min_clearance_mm":0.01,"min_creepage_mm":0.01,
        "min_interlayer_clearance_mm":)" + std::to_string(minimum) +
        R"(,"max_dielectric_field_kv_per_mm":)" + std::to_string(maximum) + "}]}");
}

std::string pour(int net, const std::string& layer, const std::string& pts) {
    return "(zone (net " + std::to_string(net) + ") (layer \"" + layer + "\") (polygon (pts " + pts +
           ")) (filled_polygon (layer \"" + layer + "\") (pts " + pts + ")))";
}

const std::string top = pour(1, "In1.Cu", "(xy 9 9)(xy 13 9)(xy 13 11)(xy 9 11)");
const std::string plane = pour(2, "In2.Cu", "(xy 10 8)(xy 14 8)(xy 14 12)(xy 10 12)");
const std::string track = R"((segment (start 10 10)(end 12 10)(width 0.2)(layer "In1.Cu")(net 1)))";
const std::string arc = R"((arc (start 10 11.5)(mid 11 10.5)(end 12 11.5)(width 0.2)(layer "In2.Cu")(net 2)))";

InsulationCheck last(const KiCadPcb& pcb, const InsulationSpec& spec = rules()) {
    const auto report = audit_insulation(pcb, spec);
    REQUIRE(report.pairs.size() == 1);
    REQUIRE(report.pairs.front().checks.size() > 2);
    return report.pairs.front().checks.back();
}

TEST_CASE("Z clearance and field use the facing surfaces of both pours", "[insulation_3d_z]") {
    auto pcb = board(top + plane);
    BoardAuditOptions options;
    options.insulation = rules();
    const auto audit = audit_board(pcb, nullptr, options);
    const auto& row = audit.insulation.pairs.at(0);
    REQUIRE(row.result == InsulationResult::Fail);
    REQUIRE(row.checks.size() == 4);
    CHECK(row.checks[2].finding == InsulationFindingKind::InterlayerClearanceLow);
    CHECK(row.checks[3].finding == InsulationFindingKind::DielectricFieldHigh);
    const auto& m = row.checks[2].interlayer.value();
    CHECK(m.layer_a == "In1.Cu");
    CHECK(m.layer_b == "In2.Cu");
    CHECK(m.dz_um == 100);
    CHECK(m.dist_3d_um == 100);
    CHECK(m.overlap_area_mm2 == 6);
    CHECK(m.field_kv_per_mm == 5);
    CHECK(m.witness_xyz[0].x == 10000);
    CHECK(m.witness_xyz[0].y == 9000);
    CHECK(m.witness_xyz[1].x == m.witness_xyz[0].x);
    CHECK(m.witness_xyz[1].y == m.witness_xyz[0].y);
    CHECK(m.witness_xyz[0].z == 253);
    CHECK(m.witness_xyz[1].z == 353);
    const auto json = format_insulation_json(audit.insulation);
    for (auto key : {"insulation.interlayer-clearance-low", "insulation.dielectric-field-high",
                     "min_interlayer_clearance_mm", "max_dielectric_field_kv_per_mm",
                     "dist_3d_um=100", "overlap_area_mm2=6", "witness_xyz="})
        CHECK(json.find(key) != std::string::npos);
    CHECK(last(pcb, rules(0.1, 5)).result == InsulationResult::Pass);
    pcb.stackup.dielectrics.at(2).thickness_um = 365.001;
    const auto thick = last(pcb);
    CHECK(thick.result == InsulationResult::Pass);
    CHECK(thick.interlayer->dz_um == 400.001);
    CHECK(thick.interlayer->field_kv_per_mm == Approx(500 / 400.001));
}

TEST_CASE("Z clearance uses the nearest track edges and circular arc", "[insulation_3d_z]") {
    std::string lower = arc;
    SECTION("Parallel tracks") {
        lower = R"((segment (start 10 10.5)(end 12 10.5)(width 0.2)(layer "In2.Cu")(net 2)))";
    }
    SECTION("The middle of the arc is nearest") {}
    SECTION("The other arc direction gives the same answer") {
        lower = R"((arc (start 12 11.5)(mid 11 10.5)(end 10 11.5)(width 0.2)(layer "In2.Cu")(net 2)))";
    }
    SECTION("A straight arc uses its chord") {
        lower = R"((arc (start 10 10.5)(mid 11 10.5)(end 12 10.5)(width 0.2)(layer "In2.Cu")(net 2)))";
    }
    auto pcb = board(track + lower);
    auto check = last(pcb, rules(0.317, 5));
    CHECK(check.finding == InsulationFindingKind::InterlayerClearanceLow);
    const auto& m = check.interlayer.value();
    CHECK(m.dist_3d_um == Approx(std::sqrt(300. * 300 + 100. * 100)));
    CHECK(m.overlap_area_mm2 == 0);
    CHECK(m.witness_xyz[0].y == Approx(10100));
    CHECK(m.witness_xyz[1].y == Approx(10400));
    CHECK(last(pcb, rules(0.316, 5)).result == InsulationResult::Pass);
}

TEST_CASE("The field check uses each surviving via tip", "[insulation_3d_z]") {
    const auto via = [](const std::string& kind, const std::string& layers, const std::string& drill = "") {
        return "(via " + kind + " (at 11 10)(size 0.6)(drill 0.2)(layers " + layers + ")(net 1)" + drill + ")";
    };
    for (const auto& kind : {"blind", "micro"}) {
        const auto check = last(board(via(kind, "F.Cu In1.Cu") + plane));
        REQUIRE(check.finding == InsulationFindingKind::DielectricFieldHigh);
        const auto& m = check.interlayer.value();
        CHECK(m.layer_a == "In1.Cu");
        CHECK(m.dist_3d_um == 100);
        CHECK(m.overlap_area_mm2 == Approx(std::numbers::pi * 0.08));
        const auto& p = m.witness_xyz[0];
        CHECK(norm(Vec2{p.x - 11000, p.y - 10000}) >= 100);
    }
    const auto bottom = pour(2, "B.Cu", "(xy 10 8)(xy 14 8)(xy 14 12)(xy 10 12)");
    const auto buried = last(board(via("buried", "In1.Cu In2.Cu") + bottom), rules(0.4));
    CHECK(buried.interlayer->layer_a == "In2.Cu");
    CHECK(buried.interlayer->dz_um == 300);
    CHECK(buried.result == InsulationResult::Fail);
    const auto shortened = last(board(via("", "F.Cu B.Cu", "(backdrill (size 0.4)(layers B.Cu In2.Cu))") +
                                      bottom), rules(0.4));
    CHECK(shortened.result == InsulationResult::Pass);
    CHECK(shortened.interlayer->layer_a == "In1.Cu");
    CHECK(shortened.interlayer->dz_um == 418);
    const auto front = pour(2, "F.Cu", "(xy 10 8)(xy 14 8)(xy 14 12)(xy 10 12)");
    const auto reverse = last(board(via("", "F.Cu B.Cu", "(backdrill (layers F.Cu In1.Cu))") + front));
    CHECK(reverse.interlayer->layer_a == "In2.Cu");
    CHECK(reverse.interlayer->dz_um == 318);
    CHECK(reverse.interlayer->witness_xyz[1].z == 35);
}

TEST_CASE("No default board thickness can give a Z pass", "[insulation_3d_z]") {
    auto pcb = board(top + plane);
    auto& s = pcb.stackup;
    SECTION("No stack") { pcb = board(top + plane, ""); }
    SECTION("The file omits the second thickness") {
        auto text = stack;
        text.erase(text.find("(thickness 0.065)"), std::string("(thickness 0.065)").size());
        pcb = board(top + plane, text);
    }
    SECTION("Missing core outside the measured gap") { s.dielectrics.pop_back(); }
    SECTION("Missing foil") { s.copper_layers.pop_back(); }
    SECTION("Missing thickness") { s.copper_layers[0].thickness_um.reset(); }
    SECTION("Zero ply") { s.dielectrics[0].thickness_um = 0; }
    SECTION("Invalid ply") { s.dielectrics[1].thickness_um = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Wrong order") { std::swap(s.copper_layers[1], s.copper_layers[2]); }
    SECTION("No room for a ply") { s.copper_layers[1].stackup_index = 1; }
    SECTION("Extra ply") { s.dielectrics.push_back(s.dielectrics.front()); }
    SECTION("Missing copper fill") { pcb.zones[0].filled_polygons.clear(); }
    const auto check = last(pcb, rules(0.01, 100));
    CHECK(check.result == InsulationResult::Unknown);
    CHECK_FALSE(check.interlayer);
    CHECK(check.finding == InsulationFindingKind::NotMeasured);
}

TEST_CASE("A sampled stack gives the same Z coordinates as the native stack", "[insulation_3d_z]") {
    auto pcb = board(top + plane);
    StackupModel model;
    model.library.materials["cloth"] = {2116, 55, 4, 0.015, 1e9};
    auto& region = model.regions["rigid"];
    for (const auto& cu : pcb.stackup.copper_layers) {
        auto& foil = region.foils.emplace_back();
        foil.layer = cu.canonical_name;
        foil.thickness_um = cu.thickness_um.value();
        for (const auto& d : pcb.stackup.dielectrics)
            if (d.upper_copper_layer == foil.layer)
                foil.below.push_back({"cloth", d.type == "prepreg" ? PlyKind::Prepreg : PlyKind::Core,
                                      d.thickness_um.value()});
    }
    const auto before = last(pcb);
    pcb.stackup = model.sample_stackup(pcb, "rigid", 1e9);
    CHECK(last(pcb).reasons == before.reasons);
}

TEST_CASE("Z overlap includes curved edges, pad copper and polygon cutouts", "[insulation_3d_z]") {
    const auto cover = pour(1, "In1.Cu", "(xy 8 8)(xy 14 8)(xy 14 14)(xy 8 14)");
    const auto curved = last(board(cover + arc));
    CHECK(curved.interlayer->overlap_area_mm2 == Approx(0.21 * std::numbers::pi));
    const auto pad = R"((footprint "P" (layer "F.Cu") (at 11 10) (property "Reference" "J1")
        (pad "1" smd roundrect (at 0 0) (size 2 1) (roundrect_rratio 0.25) (layers "In2.Cu") (net 2 "LV"))))";
    const auto round = last(board(cover + pad));
    CHECK(round.interlayer->overlap_area_mm2 == Approx(2 - (4 - std::numbers::pi) / 16));
    const auto half = pour(1, "In1.Cu", "(xy 11 8)(xy 14 8)(xy 14 14)(xy 11 14)");
    CHECK(last(board(half + arc)).interlayer->overlap_area_mm2 == Approx(0.105 * std::numbers::pi));
    const auto notch = pour(1, "In1.Cu", "(xy 9 9)(xy 13 9)(xy 13 11)(xy 12 11)(xy 12 10)(xy 9 10)");
    CHECK(last(board(notch + plane)).interlayer->overlap_area_mm2 == 4);
    const auto crossing = R"((segment (start 11 9)(end 11 13)(width 0.2)(layer "In1.Cu")(net 1)))";
    const auto m = last(board(crossing + arc)).interlayer.value();
    CHECK(m.dist_3d_um == 100);
    CHECK(m.overlap_area_mm2 > 0.04);
    CHECK(m.overlap_area_mm2 < 0.041);
}

TEST_CASE("Live copper uses the Z rule before the router accepts it", "[insulation_3d_z]") {
    const auto pcb = board(track + R"((segment (start 12 15)(end 14 15)(width 0.2)(layer "In1.Cu")(net 2)))");
    CHECK(last(pcb).result == InsulationResult::Pass);
    detail::RoutedDomains extra(2);
    detail::SurfaceCopper candidate;
    candidate.shape = Shape::capsule({10500, 9500}, {10500, 10500}, 100);
    candidate.box = candidate.shape.bbox();
    candidate.inner_layers = {"In2.Cu"};
    extra[1].push_back(candidate);
    const auto report = detail::audit_routed_insulation(pcb, rules(), extra);
    CHECK(report.pairs.at(0).result == InsulationResult::Fail);
    CHECK(report.pairs.at(0).checks.back().interlayer->overlap_area_mm2 == Approx(0.04));
}

TEST_CASE("The Z rule needs consistent pair records and measured copper", "[insulation_3d_z]") {
    auto pcb = board(top + plane);
    auto spec = rules();
    SECTION("Different limits") {
        spec.pairs.push_back(rules(0.25, 10).pairs[0]);
        CHECK(last(pcb, spec).finding == InsulationFindingKind::RecordConflict);
    }
    SECTION("Missing peak") {
        spec.pairs.front().record.peak_voltage_v.reset();
        CHECK(last(pcb, spec).finding == InsulationFindingKind::InputMissing);
    }
    SECTION("One incomplete fill") {
        pcb.zones.push_back(pcb.zones.front());
        pcb.zones.back().filled_polygons.clear();
        CHECK(last(pcb, rules(0.01, 10)).result == InsulationResult::Unknown);
    }
    SECTION("The field can fail alone") {
        spec.pairs.front().record.min_interlayer_clearance_mm.reset();
        CHECK(last(pcb, spec).finding == InsulationFindingKind::DielectricFieldHigh);
    }
    SECTION("The clearance can fail alone") {
        spec.pairs.front().record.max_dielectric_field_kv_per_mm.reset();
        CHECK(last(pcb, spec).finding == InsulationFindingKind::InterlayerClearanceLow);
    }
    SECTION("No Z rule") {
        auto& r = spec.pairs.front().record;
        r.min_interlayer_clearance_mm.reset();
        r.max_dielectric_field_kv_per_mm.reset();
        CHECK(audit_insulation(pcb, spec).pairs.at(0).checks.size() == 2);
    }
}

TEST_CASE("Invalid via depths cannot give a Z pass", "[insulation_3d_z]") {
    const auto via = [](const std::string& cut) {
        return board("(via (at 11 10)(size 0.6)(drill 0.2)(layers B.Cu F.Cu)(net 1)" + cut + ")" + plane);
    };
    for (const auto& cut : {"(backdrill (layers In1.Cu In2.Cu))", "(backdrill (layers B.Cu missing))"})
        CHECK(last(via(cut)).result == InsulationResult::Unknown);
    for (const auto& cut : {"(backdrill (size 0.4))", "(backdrill (layers B.Cu In2.Cu))(backdrill (layers F.Cu In1.Cu))",
                            "(backdrill (size 0.4)(layers B.Cu In2.Cu))(tertiary_drill (size 0.4)(layers F.Cu In1.Cu))"})
        CHECK_THROWS_AS(via(cut), std::invalid_argument);
    auto pcb = via("(backdrill (layers In2.Cu B.Cu))");
    REQUIRE(last(pcb).result == InsulationResult::Fail);
    pcb.vias[0].tertiary_drill_start_layer = "F.Cu";
    pcb.vias[0].tertiary_drill_end_layer = "In1.Cu";
    CHECK(last(pcb).result == InsulationResult::Unknown);
    pcb.vias[0].tertiary_drill_start_layer.clear();
    pcb.vias[0].tertiary_drill_end_layer.clear();
    pcb.vias[0].span_layers.pop_back();
    CHECK(last(pcb).result == InsulationResult::Unknown);
}

TEST_CASE("The Z check can veto a complete 2D pass", "[insulation_3d_z]") {
    const std::string pads = R"((footprint "P" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
        (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "HV"))
        (pad "2" smd circle (at 5 0) (size 1 1) (layers "F.Cu") (net 2 "LV"))))";
    const auto report = audit_insulation(board(pads, ""), rules());
    const auto& pair = report.pairs.at(0);
    CHECK(pair.checks.at(0).result == InsulationResult::Pass);
    CHECK(pair.checks.at(1).result == InsulationResult::Pass);
    CHECK(pair.checks.at(2).result == InsulationResult::Unknown);
    CHECK(pair.result == InsulationResult::Unknown);
    CHECK(audit_insulation(board(pads), rules()).pairs.at(0).result == InsulationResult::Pass);
    auto invalid = rules();
    invalid.pairs.front().record.min_interlayer_clearance_mm = std::numeric_limits<double>::quiet_NaN();
    CHECK(last(board(pads), invalid).result == InsulationResult::Unknown);
}

TEST_CASE("One worker and four workers give the same Z report", "[insulation_3d_z]") {
    const auto pcb = board(top + plane + track + arc);
    const auto spec = rules();
    const auto run = [&] { return format_insulation_json(audit_insulation(pcb, spec)); };
    const auto serial = run();
    std::vector<std::future<std::string>> workers;
    for (int i = 0; i < 4; ++i) workers.push_back(std::async(std::launch::async, run));
    for (auto& result : workers) CHECK(result.get() == serial);
}
}  // namespace
