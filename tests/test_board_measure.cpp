// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include "kr/board_measure.hpp"
#include "kr/kicad_pcb.hpp"

namespace {
using namespace kr;
using namespace kr::measure;

KiCadPcb board(bool slot = false) {
    std::string text = R"((kicad_pcb (version 20260206) (generator "pcbnew") (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net 0 "") (net 1 "HV") (net 2 "LV")
      (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV")))
      (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
    )";
    if (slot)
        text += R"((gr_rect (start 14 6) (end 16 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))";
    return read_kicad_pcb(text + ")");
}

const Pick left{Edge{Shape::rect(9000, 9000, 11000, 11000)}, {11200, 9000, 0}};
const Pick right{Edge{Shape::rect(19000, 9000, 21000, 11000)}, {18900, 11000, 0}};
const Limits rules{8, 10, 1};

void same(double a, double b) {
    CHECK(std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b));
}

void same_path(const std::vector<InsulationPathPoint>& a, const std::vector<InsulationPathPoint>& b) {
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].layer == b[i].layer);
        same(a[i].pos_um.x, b[i].pos_um.x);
        same(a[i].pos_um.y, b[i].pos_um.y);
    }
}

void unknown(const Result& r) {
    CHECK(r.clearance.result == InsulationResult::Unknown);
    CHECK(r.creepage.result == InsulationResult::Unknown);
    CHECK_FALSE(r.creepage.value);
    CHECK(r.surface_path.empty());
    CHECK_FALSE(r.unknown_reasons.empty());
}

TEST_CASE("Measure the selected points and the minimum pad gap separately", "[board_measure]") {
    const auto pcb = board();
    const auto r = between(pcb, left, right, rules);
    REQUIRE(r.geometry);
    CHECK(r.geometry->from_um == Vec3{11000, 9000, 800});
    CHECK(r.geometry->to_um == Vec3{19000, 11000, 800});
    CHECK(r.geometry->dx == 8);
    CHECK(r.geometry->dy == 2);
    CHECK(r.geometry->dz == 0);
    CHECK(std::abs(r.geometry->point_distance - std::sqrt(68.0)) < 1e-12);
    CHECK(r.geometry->minimum_gap == 8);
    CHECK(r.unit == "mm");
    CHECK(r.clearance.value == 8);
    CHECK(r.clearance.limit == 8);
    CHECK(r.clearance.result == InsulationResult::Pass);
    CHECK(r.creepage.value == 8);
    CHECK(r.creepage.limit == 10);
    CHECK(r.creepage.result == InsulationResult::Fail);
    const auto reverse = between(pcb, right, left, {8.001, 8, {}});
    REQUIRE(reverse.geometry);
    CHECK(reverse.geometry->dx == -8);
    CHECK(reverse.geometry->dy == -2);
    CHECK(reverse.clearance.result == InsulationResult::Fail);
    CHECK(reverse.creepage.result == InsulationResult::Pass);
}

TEST_CASE("The path around a slot agrees with the insulation report", "[board_measure]") {
    const auto pcb = board(true);
    const auto spec = parse_insulation_json(R"({
      "schema_version":1,"domains":{"HV":["HV"],"LV":["LV"]},
      "pairs":[{"between":["HV","LV"],"working_voltage_v":400,"peak_voltage_v":565.5,
        "insulation_type":"reinforced","pollution_degree":2,"material_group":"IIIa",
        "standard":"EXAMPLE","edition":"2025","supplied_by":"A. Designer",
        "min_clearance_mm":8,"min_creepage_mm":10,"min_slot_width_mm":1}]})");
    const auto row = audit_insulation(pcb, spec).pairs.at(0);
    const auto r = between(pcb, left, right, rules);
    CHECK(r.clearance.value == 8);
    CHECK(r.clearance.value == row.air_distance_mm);
    REQUIRE(r.creepage.value);
    CHECK(*r.creepage.value > 10);
    CHECK(r.creepage.value == row.surface_distance_mm);
    CHECK(r.creepage.result == row.checks.at(1).result);
    REQUIRE(r.surface_path.size() >= 4);
    same_path(r.surface_path, row.surface_path);
    unknown(between(pcb, left, right, {1, 1, {}}));
    CHECK(between(pcb, left, right, {8, 10, 3}).creepage.value == 8);
}

TEST_CASE("The surface path goes around the board edge or through a slot", "[board_measure]") {
    const Pick front{Point{{13000, 10000}}};
    const Pick back{Point{{13000, 10000}, Side::Back}};
    const auto wrap = between(board(), front, back, rules);
    REQUIRE(wrap.geometry);
    CHECK(wrap.geometry->dz == -1.6);
    CHECK(wrap.geometry->point_distance == 1.6);
    CHECK(wrap.geometry->minimum_gap == 1.6);
    CHECK_FALSE(wrap.clearance.value);
    CHECK(wrap.clearance.result == InsulationResult::Unknown);
    CHECK(wrap.creepage.value == 21.6);
    CHECK(wrap.creepage.result == InsulationResult::Pass);
    const auto slot = between(board(true), back, front, rules);
    REQUIRE(slot.geometry);
    CHECK(slot.geometry->dz == 1.6);
    CHECK(slot.creepage.value == 3.6);
    CHECK(slot.creepage.result == InsulationResult::Fail);
    REQUIRE(slot.surface_path.size() >= 4);
    CHECK(slot.surface_path.front().layer == "B.Cu");
    CHECK(slot.surface_path.back().layer == "F.Cu");
    auto pcb = board();
    pcb.stackup.board_thickness_um.reset();
    unknown(between(pcb, front, back, rules));
    CHECK(between(pcb, left, right, rules).clearance.value == 8);
}

TEST_CASE("Snap to track, pad, outline and board face geometry", "[board_measure]") {
    const auto pcb = board();
    const Pick track{Edge{Shape::capsule({5000, 5000}, {10000, 5000}, 500)}, {7500, 5000, 0}};
    const Pick pad{Edge{Shape::circle({7500, 10000}, 1000)}, {7500, 10000, 0}};
    const auto gap = between(pcb, track, pad);
    REQUIRE(gap.geometry);
    CHECK(gap.geometry->from_um == Vec3{7500, 5500, 800});
    CHECK(gap.geometry->to_um == Vec3{8500, 10000, 800});
    CHECK(gap.geometry->minimum_gap == 3.5);
    CHECK(gap.clearance.value == 3.5);
    CHECK(gap.clearance.result == InsulationResult::Unknown);
    CHECK(gap.creepage.result == InsulationResult::Unknown);
    const Pick outline{Edge{Shape::capsule({0, 0}, {40000, 0}, 0)}, {9000, 250, 450}};
    const Pick face{BoardFace{Shape::rect(0, 0, 40000, 40000)}, {10000, 8000, 4200}};
    const auto flat = between(pcb, outline, face);
    REQUIRE(flat.geometry);
    CHECK(flat.geometry->from_um == Vec3{9000, 0, 800});
    CHECK(flat.geometry->to_um == Vec3{10000, 8000, 800});
    const Pick disc{BoardFace{Shape::circle({5000, 5000}, 500)}, {5000, 5050, 0}};
    const auto inside = between(pcb, disc, left);
    REQUIRE(inside.geometry);
    CHECK(inside.geometry->from_um == Vec3{5000, 5050, 800});
}

TEST_CASE("Snap to a vertical model face and keep unsupported checks unknown", "[board_measure]") {
    const auto pcb = board();
    const ModelFace face{Triangle{{10000, 0, 800}, {10000, 10000, 800}, {10000, 0, 10800}}};
    const auto r = between(pcb, left, {face, {12000, 3000, 3800}}, rules);
    REQUIRE(r.geometry);
    CHECK(r.geometry->to_um == Vec3{10000, 3000, 3800});
    CHECK(r.geometry->dz == 3);
    unknown(r);
    const auto rim = between(pcb, {face, {9000, 8000, 8800}}, right, rules);
    REQUIRE(rim.geometry);
    CHECK(rim.geometry->from_um == Vec3{10000, 5000, 5800});
    unknown(rim);
    const auto missing = between(pcb, {ModelFace{}}, left, rules);
    CHECK_FALSE(missing.geometry);
    unknown(missing);
    unknown(between(pcb, {ModelFace{Triangle{}}}, left, rules));
}

TEST_CASE("Unsupported surfaces and invalid input cannot give a pass", "[board_measure]") {
    unknown(between(KiCadPcb{}, left, right, rules));
    const auto pcb = board(true);
    unknown(between(pcb, {Point{{15000, 9000}}}, right, rules));
    unknown(between(pcb, left, right, {-1, 1, 1}));
    unknown(between(pcb, left, right, {1, 0, 1}));
    unknown(between(pcb, left, right, {1, 1, 0}));
    unknown(between(pcb, {Edge{Shape::rect(0, 0, 0, 2)}}, right, rules));
    unknown(between(pcb, {Point{{1e200, 1}}}, right, rules));
    unknown(between(pcb, {left.feature, {0, NAN, 0}}, right, rules));
    unknown(between(pcb, left, right, {1, 1, std::numeric_limits<double>::infinity()}));
    unknown(between(pcb, {Point{{NAN, 0}}}, right, rules));
    unknown(between(pcb, {Edge{Shape::polygon({})}}, right, rules));
    unknown(between(pcb, {Edge{Shape::circle({}, -10)}}, right, rules));
    unknown(between(pcb, {BoardFace{Shape::polygon({{0, 0}, {0, 2}, {2, 2}}, {{{0, 1}, {1, 1}, {1, 2}}})}},
                    right, rules));
}

TEST_CASE("Display units do not change the rule or the path", "[board_measure]") {
    const auto pcb = board();
    const Pick a{Point{{5000, 5000}}}, b{Point{{7540, 5000}}};
    const Limits limit{2.54, 2.541, {}};
    const auto mil = between(pcb, a, b, limit, Unit::Mil);
    const auto um = between(pcb, a, b, limit, Unit::Um);
    REQUIRE(mil.geometry);
    REQUIRE(um.geometry);
    CHECK(mil.unit == "mil");
    CHECK(um.unit == "um");
    CHECK(mil.geometry->dx == 100);
    CHECK(mil.clearance.value == 100);
    CHECK(mil.clearance.limit == 100);
    CHECK(um.geometry->minimum_gap == 2540);
    CHECK(um.creepage.value == 2540);
    CHECK(um.creepage.limit == 2541);
    CHECK(mil.clearance.result == InsulationResult::Pass);
    CHECK(mil.creepage.result == InsulationResult::Fail);
    CHECK(um.creepage.result == mil.creepage.result);
    same_path(um.surface_path, mil.surface_path);
}

TEST_CASE("Camera rotation, pan and zoom keep the 2D and 3D results identical", "[board_measure]") {
    const auto pcb = board(true);
    for (const Pick& start : {left, Pick{Point{{10000, 10000}}}}) {
        const auto flat = between(pcb, start, right, rules);
        REQUIRE(flat.geometry);
        REQUIRE(flat.creepage.value);
        auto spatial = start;
        spatial.target_um.z = 800;
        auto end = right;
        end.target_um.z = 800;
        std::optional<Vec2> previous;
        for (int i = 0; i < 12; ++i) {
            const Scene3DCamera camera{{14000.0 + i * 73, 9000.0 - i * 52, 0}, i * 31.25,
                                       10.0 + i * 6, 25000.0 + i * 2500};
            const auto pixel = project_world_to_pixel(camera, flat.geometry->from_um);
            REQUIRE(pixel);
            if (previous) CHECK(norm(*pixel - *previous) > 0);
            previous = pixel;
            const auto view = between(pcb, spatial, end, rules);
            REQUIRE(view.geometry);
            CHECK(view.geometry->from_um == flat.geometry->from_um);
            CHECK(view.geometry->to_um == flat.geometry->to_um);
            same(view.geometry->dx, flat.geometry->dx);
            same(view.geometry->dy, flat.geometry->dy);
            same(view.geometry->dz, flat.geometry->dz);
            same(view.geometry->point_distance, flat.geometry->point_distance);
            same(view.geometry->minimum_gap, flat.geometry->minimum_gap);
            same(view.clearance.value.value(), flat.clearance.value.value());
            same(view.creepage.value.value(), *flat.creepage.value);
            CHECK(view.clearance.result == flat.clearance.result);
            CHECK(view.creepage.result == flat.creepage.result);
            same_path(view.surface_path, flat.surface_path);
        }
    }
}

}  // namespace
