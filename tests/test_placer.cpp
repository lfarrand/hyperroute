// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "apple_vector.hpp"
#include "../src/strict_json.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/layout_checks.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placer.hpp"
#include "kr/router.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::vector<Vec2> rect_outline(double x0, double y0, double x1, double y1) {
    return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

PlacerPart make_two_pin_part(const std::string& ref, double w, double h,
                             const std::string& net1, const std::string& net2,
                             Vec2 pos = {0.0, 0.0}, bool locked = false) {
    PlacerPart p;
    p.ref = ref;
    p.local_courtyard_um = {-0.5 * w, -0.5 * h, 0.5 * w, 0.5 * h};
    p.pos_um = pos;
    p.locked = locked;
    const double px = std::max(0.0, 0.5 * w - 300.0);
    p.pins.push_back({"1", net1, {-px, 0.0}, 150.0, false});
    p.pins.push_back({"2", net2, {px, 0.0}, 150.0, false});
    return p;
}

PlacerBoard make_mixed_signal_board() {
    PlacerBoard b;
    b.name = "mixed_signal_synth";
    b.outline_um = rect_outline(0.0, 0.0, 60000.0, 40000.0);
    // Small interior mounting cutout in upper middle.
    b.cutouts_um.push_back(rect_outline(28000.0, 32000.0, 32000.0, 36000.0));
    // Board-level footprint-forbid keepout near bottom center.
    b.keepouts.push_back(PlacerKeepout::from_box(
        "mech_keepout", {27000.0, 2000.0, 33000.0, 6000.0},
        PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Front));

    // Locked input connector on left edge with slight body overhang and pads inside.
    PlacerPart j1;
    j1.ref = "J1";
    j1.locked = true;
    j1.allow_body_overhang = true;
    j1.pos_um = {1500.0, 20000.0};
    j1.local_courtyard_um = {-2000.0, -3000.0, 1500.0, 3000.0};
    j1.pins.push_back({"1", "VIN", {500.0, 1500.0}, 200.0, true});
    j1.pins.push_back({"2", "GND", {500.0, -1500.0}, 200.0, true});
    b.parts.push_back(j1);

    // Locked RF module on upper-right with a footprint-owned antenna keepout.
    PlacerPart u_rf;
    u_rf.ref = "U_RF";
    u_rf.locked = true;
    u_rf.pos_um = {52000.0, 32000.0};
    u_rf.local_courtyard_um = {-3000.0, -2500.0, 3000.0, 2500.0};
    u_rf.local_keepouts_um.push_back({-3000.0, 2500.0, 3000.0, 6000.0});
    u_rf.pins.push_back({"1", "RF_SIG", {-2000.0, -1000.0}, 150.0, false});
    u_rf.pins.push_back({"2", "GND", {2000.0, -1000.0}, 150.0, false});
    b.parts.push_back(u_rf);

    // Power block (refs + ref_globs): L1, C_PWR1, C_PWR2, U_BUCK.
    auto u_buck = make_two_pin_part("U_BUCK", 4000.0, 4000.0, "VIN", "SW", {12000.0, 20000.0});
    auto l1 = make_two_pin_part("L1", 3500.0, 3500.0, "SW", "V3V3", {18000.0, 20000.0});
    auto cp1 = make_two_pin_part("C_PWR1", 2000.0, 1500.0, "VIN", "GND", {10000.0, 14000.0});
    auto cp2 = make_two_pin_part("C_PWR2", 2000.0, 1500.0, "V3V3", "GND", {18000.0, 14000.0});
    b.parts.push_back(u_buck);
    b.parts.push_back(l1);
    b.parts.push_back(cp1);
    b.parts.push_back(cp2);

    // Digital block (sheet_name = "digital_ctrl"): U_MCU, R_DIG1, R_DIG2, C_DIG1.
    auto u_mcu = make_two_pin_part("U_MCU", 5000.0, 5000.0, "V3V3", "SPI_MOSI", {30000.0, 20000.0});
    u_mcu.sheet_name = "digital_ctrl";
    auto rd1 = make_two_pin_part("R_DIG1", 1800.0, 1200.0, "SPI_MOSI", "RF_SIG", {37000.0, 22000.0});
    rd1.sheet_name = "digital_ctrl";
    auto rd2 = make_two_pin_part("R_DIG2", 1800.0, 1200.0, "SPI_MOSI", "ADC_IN", {37000.0, 16000.0});
    rd2.sheet_name = "digital_ctrl";
    auto cd1 = make_two_pin_part("C_DIG1", 1600.0, 1200.0, "V3V3", "GND", {27000.0, 14000.0});
    cd1.sheet_name = "digital_ctrl";
    b.parts.push_back(u_mcu);
    b.parts.push_back(rd1);
    b.parts.push_back(rd2);
    b.parts.push_back(cd1);

    // Analog block (group_names = {"analog_afe"}): U_AFE, R_AFE1, C_AFE1 inside shield-can fence.
    auto u_afe = make_two_pin_part("U_AFE", 3600.0, 3000.0, "ADC_IN", "AIN", {49000.0, 12000.0});
    u_afe.group_names.push_back("analog_afe");
    auto ra1 = make_two_pin_part("R_AFE1", 1600.0, 1200.0, "AIN", "GND", {53000.0, 10000.0});
    ra1.group_names.push_back("analog_afe");
    auto ca1 = make_two_pin_part("C_AFE1", 1600.0, 1200.0, "AIN", "GND", {46000.0, 10000.0});
    ca1.group_names.push_back("analog_afe");
    b.parts.push_back(u_afe);
    b.parts.push_back(ra1);
    b.parts.push_back(ca1);

    b.nets.push_back({"SW", 4.0, 0.0});
    b.nets.push_back({"VIN", 2.5, 0.0});
    b.nets.push_back({"V3V3", 2.0, 0.0});
    b.nets.push_back({"SPI_MOSI", 2.0, 0.0});
    b.nets.push_back({"ADC_IN", 2.5, 0.0});
    b.nets.push_back({"AIN", 3.0, 0.0});
    b.nets.push_back({"RF_SIG", 2.0, 0.0});
    b.nets.push_back({"GND", 0.5, 0.0});
    return b;
}

std::string make_mixed_signal_floorplan_json() {
    return R"({
        "schema_version": 1,
        "blocks": [
            {
                "name": "power_stage",
                "domain": "power",
                "refs": ["U_BUCK", "L1"],
                "ref_globs": ["C_PWR*"],
                "target_box_um": {"x0": 4000, "y0": 8000, "x1": 22000, "y1": 30000},
                "cohesion_weight": 2.0,
                "region_weight": 2.0,
                "preferred_side": "front"
            },
            {
                "name": "digital_core",
                "domain": "digital",
                "sheet_names": ["digital_*"],
                "target_box_um": {"x0": 24000, "y0": 10000, "x1": 40000, "y1": 29000},
                "cohesion_weight": 1.5,
                "region_weight": 1.5,
                "preferred_side": "any"
            },
            {
                "name": "analog_shield",
                "domain": "analog",
                "group_names": ["analog_afe"],
                "hard_fence": {"x0": 42000, "y0": 4000, "x1": 58000, "y1": 22000},
                "hard_fence_exclusive": true,
                "cohesion_weight": 2.0,
                "preferred_side": "front"
            }
        ],
        "keep_away": [
            {
                "block_a": "power_stage",
                "block_b": "analog_shield",
                "min_distance_um": 14000,
                "weight": 4.0,
                "hard": true
            }
        ],
        "adjacency": [
            {
                "block_a": "digital_core",
                "block_b": "analog_shield",
                "weight": 1.2,
                "max_distance_um": 18000
            }
        ]
    })";
}

}  // namespace

TEST_CASE("The quadratic star gradient preserves pin order and scale", "[apple_wave][placer]") {
    for (std::size_t n : {2, 255, 256, 257, 4099}) {
        std::vector<double> pins(n);
        double sum = 0;
        for (std::size_t i = 0; i < n; ++i) {
            pins[i] = (static_cast<int>(i % 113) - 56) * 1.37;
            sum += pins[i];
        }
        const double mean = sum / static_cast<double>(n);
        auto expected = pins;
        for (auto& x : expected) x = 0.27 * (x - mean) * 0.00031;
        detail::star_gradient(pins, mean, 0.27, 0.00031);
        CHECK(pins == expected);
    }
}

TEST_CASE("Placer enum names, geometry transforms, and input validation", "[placer]") {
    CHECK(std::string(placer_side_name(PlacerSide::Front)) == "front");
    CHECK(std::string(placer_side_name(PlacerSide::Back)) == "back");
    CHECK(std::string(placer_side_preference_name(PlacerSidePreference::Any)) == "any");
    CHECK(std::string(placer_side_preference_name(PlacerSidePreference::Front)) == "front");
    CHECK(std::string(placer_side_preference_name(PlacerSidePreference::Back)) == "back");
    CHECK(std::string(placer_mode_name(PlacerMode::Off)) == "off");
    CHECK(std::string(placer_mode_name(PlacerMode::Missing)) == "missing");
    CHECK(std::string(placer_mode_name(PlacerMode::All)) == "all");
    CHECK(std::string(placer_keepout_kind_name(PlacerKeepoutKind::FootprintForbid)) == "footprint_forbid");
    CHECK(std::string(placer_keepout_kind_name(PlacerKeepoutKind::Cutout)) == "cutout");
    CHECK(std::string(placer_keepout_kind_name(PlacerKeepoutKind::Antenna)) == "antenna");
    CHECK(std::string(placer_violation_kind_name(PlacerViolationKind::OutOfBounds)) == "out_of_bounds");
    CHECK(std::string(placer_violation_kind_name(PlacerViolationKind::CutoutCollision)) == "cutout_collision");
    CHECK(std::string(placer_violation_kind_name(PlacerViolationKind::KeepoutCollision)) == "keepout_collision");
    CHECK(std::string(placer_violation_kind_name(PlacerViolationKind::HardFenceViolation)) == "hard_fence_violation");
    CHECK(std::string(placer_violation_kind_name(PlacerViolationKind::CourtyardOverlap)) == "courtyard_overlap");
    CHECK(std::string(placer_violation_kind_name(PlacerViolationKind::LockedPartMoved)) == "locked_part_moved");
    CHECK(std::string(placer_violation_kind_name(PlacerViolationKind::ClearanceViolation)) == "clearance_violation");

    // Transform checks: Front 90/180/270/45 deg and Back mirror_x + rot.
    PlacerPart p;
    p.ref = "U1";
    p.pos_um = {1000.0, 2000.0};
    p.local_courtyard_um = {-400.0, -200.0, 400.0, 200.0};
    p.local_keepouts_um.push_back({400.0, -200.0, 900.0, 200.0});
    PlacerPin pin{"1", "N1", {300.0, 100.0}, 100.0, false};

    p.angle_deg = 90.0;
    Vec2 w90 = placer_part_pin_world(p, pin);
    CHECK(w90.x == Approx(900.0));
    CHECK(w90.y == Approx(2300.0));
    Box c90 = placer_part_courtyard_world(p);
    CHECK(c90.x0 == Approx(800.0));
    CHECK(c90.x1 == Approx(1200.0));
    CHECK(c90.y0 == Approx(1600.0));
    CHECK(c90.y1 == Approx(2400.0));

    p.angle_deg = 180.0;
    Vec2 w180 = placer_part_pin_world(p, pin);
    CHECK(w180.x == Approx(700.0));
    CHECK(w180.y == Approx(1900.0));

    p.angle_deg = 270.0;
    Vec2 w270 = placer_part_pin_world(p, pin);
    CHECK(w270.x == Approx(1100.0));
    CHECK(w270.y == Approx(1700.0));

    p.side = PlacerSide::Back;
    p.angle_deg = 45.0;
    Vec2 w45b = placer_part_pin_world(p, pin);
    CHECK(std::isfinite(w45b.x));
    CHECK(std::isfinite(w45b.y));
    CHECK(placer_part_keepouts_world(p).size() == 1);

    // Input validation checks.
    PlacerBoard b;
    PlacerOptions opts;
    std::string err;
    CHECK_FALSE(validate_placer_board(b, opts, &err));
    CHECK_THAT(err, ContainsSubstring("outline"));

    b.outline_um = rect_outline(0.0, 0.0, 20000.0, 20000.0);
    CHECK(validate_placer_board(b, opts, &err));

    PlacerOptions bad_opts = opts;
    bad_opts.courtyard_margin_um = -1.0;
    CHECK_FALSE(validate_placer_board(b, bad_opts, &err));
    bad_opts = opts;
    bad_opts.placement_grid_um = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(validate_placer_board(b, bad_opts, &err));
    bad_opts = opts;
    bad_opts.outline_margin_um = -5.0;
    CHECK_FALSE(validate_placer_board(b, bad_opts, &err));
    bad_opts = opts;
    bad_opts.lse_gamma_um = 0.0;
    CHECK_FALSE(validate_placer_board(b, bad_opts, &err));
    bad_opts = opts;
    bad_opts.num_seeds = 0;
    CHECK_FALSE(validate_placer_board(b, bad_opts, &err));

    PlacerBoard bad_b = b;
    bad_b.cutouts_um.push_back({{0.0, 0.0}, {100.0, 0.0}});
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    bad_b.cutouts_um.push_back({{0.0, 0.0}, {std::numeric_limits<double>::infinity(), 0.0}, {0.0, 100.0}});
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    PlacerKeepout bad_ko;
    bad_ko.name = "bad";
    bad_ko.box_um = {100.0, 0.0, 50.0, 100.0};
    bad_b.keepouts.push_back(bad_ko);
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    bad_b.nets.push_back({"N1", std::numeric_limits<double>::quiet_NaN(), 0.0});
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    bad_b.nets.push_back({"N1", 1.0, -10.0});
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    // Item 352: empty and duplicate refdes are permitted (identified by UUID or fallback key).
    bad_b = b;
    bad_b.parts.push_back(make_two_pin_part("", 1000.0, 1000.0, "A", "B"));
    CHECK(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    bad_b.parts.push_back(make_two_pin_part("R1", 1000.0, 1000.0, "A", "B"));
    bad_b.parts.push_back(make_two_pin_part("R1", 1000.0, 1000.0, "A", "B"));
    CHECK(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    auto p_nan = make_two_pin_part("R1", 1000.0, 1000.0, "A", "B");
    p_nan.pos_um.x = std::numeric_limits<double>::quiet_NaN();
    bad_b.parts.push_back(p_nan);
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    auto p_inv = make_two_pin_part("R1", 1000.0, 1000.0, "A", "B");
    p_inv.local_courtyard_um = {500.0, -500.0, -500.0, 500.0};
    bad_b.parts.push_back(p_inv);
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    auto p_bad_lko = make_two_pin_part("R1", 1000.0, 1000.0, "A", "B");
    p_bad_lko.local_keepouts_um.push_back({100.0, 0.0, 0.0, 100.0});
    bad_b.parts.push_back(p_bad_lko);
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));

    bad_b = b;
    auto p_bad_pin = make_two_pin_part("R1", 1000.0, 1000.0, "A", "B");
    p_bad_pin.pins[0].pad_radius_um = -1.0;
    bad_b.parts.push_back(p_bad_pin);
    CHECK_FALSE(validate_placer_board(bad_b, opts, &err));
}

TEST_CASE("Floorplan hints are local to the object and omit ties", "[placer][name_hint]") {
    FloorplanSpec spec;
    std::string err;
    CHECK_FALSE(parse_floorplan_json(R"({"schema_version":1,"bloks":[]})", spec, &err));
    CHECK(err == "unknown key 'bloks' in floorplan root. Did you mean 'blocks'? See --help.");
    CHECK_FALSE(parse_floorplan_json(R"({"schema_version":1,"na\nme":"x"})", spec, &err));
    CHECK(err == "unknown key 'na\\nme' in floorplan root. See --help.");
    CHECK_FALSE(parse_floorplan_json(R"({"schema_version":1,"adjacency":[{"block_c":"x"}]})", spec, &err));
    CHECK(err == "unknown key 'block_c' in adjacency[0]. See --help.");  // block_a or block_b
    CHECK_FALSE(parse_floorplan_json(R"({"schema_version":1,"part_rules":[{"attach_to_pni":"1"}]})", spec, &err));
    CHECK_THAT(err, ContainsSubstring("Did you mean 'attach_to_pin'?"));
    CHECK_FALSE(parse_floorplan_json(R"({"schema_version":1,"keep_away":[{"min_distanc_um":1}]})", spec, &err));
    CHECK_THAT(err, ContainsSubstring("Did you mean 'min_distance_um'?"));
    CHECK_FALSE(parse_floorplan_json(
        R"({"schema_version":1,"blocks":[{"name":"a","target_box_um":{"x2":0}}]})", spec, &err));
    CHECK_THAT(err, ContainsSubstring("unknown key 'x2'"));
    CHECK(err.find("Did you mean") == std::string::npos);  // x0 or x1
}

TEST_CASE("Strict RFC 8259 floorplan JSON parser rejects unknown, duplicate, and malformed inputs",
          "[placer]") {
    FloorplanSpec spec;
    std::string err;

    // Valid floorplan including escapes, unicode, scientific notation, and all block selectors.
    const std::string rich_json = R"({
        "schema_version": 1,
        "blocks": [
            {
                "name": "blk\u0041_\u00e9_\u2603_\uD83D\uDE00",
                "domain": "rf",
                "refs": ["U1"],
                "ref_globs": ["C*"],
                "sheet_names": ["rf_sheet"],
                "group_names": ["grp\\1\t\"q\"\/\b\f\n\r"],
                "target_box_um": {"x0": 1e3, "y0": 1.5e3, "x1": 1e4, "y1": 8e3},
                "hard_fence_um": {"x0": 0, "y0": 0, "x1": 12000, "y1": 10000},
                "hard_fence_exclusive": false,
                "cohesion_weight": 1.25,
                "region_weight": 0.5,
                "preferred_side": "back"
            },
            {
                "name": "blkB",
                "refs": ["R1"],
                "preferred_side": "any"
            }
        ],
        "keep_away": [
            {"block_a": "blk\u0041_\u00e9_\u2603_\uD83D\uDE00", "block_b": "blkB",
             "min_distance_um": 5000, "weight": 2.5, "hard": false}
        ],
        "adjacency": [
            {"block_a": "blk\u0041_\u00e9_\u2603_\uD83D\uDE00", "block_b": "blkB",
             "weight": 1.0, "max_distance_um": 12000}
        ]
    })";
    REQUIRE(parse_floorplan_json(rich_json, spec, &err));
    REQUIRE(spec.blocks.size() == 2);
    CHECK(spec.blocks[0].preferred_side == PlacerSidePreference::Back);
    CHECK_FALSE(spec.blocks[0].hard_fence_exclusive);
    CHECK(spec.blocks[0].target_box_um->width_um() == Approx(9000.0));
    CHECK(spec.blocks[0].target_box_um->area_um2() == Approx(9000.0 * 6500.0));

    // Reject unknown keys at every level.
    CHECK_FALSE(parse_floorplan_json(R"({"schema_version": 1, "mystery": true})", spec, &err));
    CHECK_THAT(err, ContainsSubstring("unknown key 'mystery'"));

    CHECK_FALSE(parse_floorplan_json(
        R"({"schema_version": 1, "blocks": [{"name": "a", "bogus": 1}]})", spec, &err));
    CHECK_THAT(err, ContainsSubstring("unknown key 'bogus'"));

    CHECK_FALSE(parse_floorplan_json(
        R"({"schema_version": 1, "blocks": [{"name": "a", "target_box_um": {"x0":0,"y0":0,"x1":10,"y1":10,"z":1}}]})",
        spec, &err));
    CHECK_THAT(err, ContainsSubstring("unknown key 'z'"));

    CHECK_FALSE(parse_floorplan_json(
        R"({"schema_version": 1, "blocks": [{"name":"a"},{"name":"b"}], "keep_away": [{"block_a":"a","block_b":"b","min_distance_um":100,"extra":1}]})",
        spec, &err));
    CHECK_THAT(err, ContainsSubstring("unknown key 'extra'"));

    CHECK_FALSE(parse_floorplan_json(
        R"({"schema_version": 1, "blocks": [{"name":"a"},{"name":"b"}], "adjacency": [{"block_a":"a","block_b":"b","extra":1}]})",
        spec, &err));
    CHECK_THAT(err, ContainsSubstring("unknown key 'extra'"));

    // Reject duplicate keys.
    CHECK_FALSE(parse_floorplan_json(R"({"schema_version": 1, "schema_version": 1})", spec, &err));
    CHECK_THAT(err, ContainsSubstring("duplicate JSON key"));

    // Reject both hard_fence and hard_fence_um.
    CHECK_FALSE(parse_floorplan_json(
        R"({"schema_version": 1, "blocks": [{"name":"a","hard_fence":{"x0":0,"y0":0,"x1":10,"y1":10},"hard_fence_um":{"x0":0,"y0":0,"x1":10,"y1":10}}]})",
        spec, &err));

    // Reject wrong schema_version, bad types, bad ranges, bad syntax.
    const std::vector<std::string> bad_inputs = {
        R"([])",
        R"({"schema_version": 2})",
        R"({"schema_version": 1.5})",
        R"({"schema_version": 1} trailing)",
        R"({"schema_version": 01})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "cohesion_weight": 1.}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "cohesion_weight": 1e}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "cohesion_weight": -1}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "region_weight": -0.5}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "preferred_side": "middle"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "hard_fence_exclusive": "yes"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "target_box_um": {"x0":10,"y0":0,"x1":5,"y1":10}}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "refs": [123]}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a"}, {"name": "a"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a"}], "keep_away": [{"block_a":"a","block_b":"a","min_distance_um":100}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a"}], "keep_away": [{"block_a":"a","block_b":"missing","min_distance_um":100}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a"},{"name":"b"}], "keep_away": [{"block_a":"a","block_b":"b","min_distance_um":0}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a"}], "adjacency": [{"block_a":"a","block_b":"missing"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a"},{"name":"b"}], "adjacency": [{"block_a":"a","block_b":"b","weight":0}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "domain": "\uD800"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "domain": "\uDC00"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "domain": "\uD800\u0041"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "domain": "\uZZZZ"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "domain": "\x"}]})",
        std::string("{\"schema_version\": 1, \"blocks\": [{\"name\": \"a\x01\"}]}"),
        R"({"schema_version": 1, "blocks": [)",
        R"({"schema_version": 1, "blocks": null})",
    };
    for (const auto& s : bad_inputs) {
        CHECK_FALSE(parse_floorplan_json(s, spec, &err));
    }
}

TEST_CASE("Pre-placement floorplan feasibility rejects unresolved refs, overfull fences, fixed conflicts, and contradictions",
          "[placer]") {
    PlacerBoard b;
    b.outline_um = rect_outline(0.0, 0.0, 40000.0, 30000.0);
    b.parts.push_back(make_two_pin_part("U1", 4000.0, 4000.0, "N1", "N2", {5000.0, 5000.0}, true));
    b.parts.push_back(make_two_pin_part("U2", 4000.0, 4000.0, "N1", "N2", {15000.0, 15000.0}, false));
    b.parts.push_back(make_two_pin_part("U3", 4000.0, 4000.0, "N1", "N2", {25000.0, 15000.0}, false));

    PlacerOptions opts;
    opts.mode = PlacerMode::All;

    // 1. Unresolved ref, glob, sheet, group.
    {
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "missing_selectors";
        blk.refs = {"NO_SUCH_PART"};
        blk.ref_globs = {"Z*"};
        blk.sheet_names = {"no_sheet"};
        blk.group_names = {"no_group"};
        fp.blocks.push_back(blk);
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        CHECK(feas.diagnostics.size() == 4);
    }

    // 2. Overfull exclusive hard fence (two 4x4 mm = 32 mm^2 parts inside a 5x5 mm = 25 mm^2 fence).
    {
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "tiny_fence";
        blk.refs = {"U2", "U3"};
        blk.hard_fence_um = FloorplanBox{10000.0, 10000.0, 15000.0, 15000.0};
        fp.blocks.push_back(blk);
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        bool saw_overfull = false;
        for (const auto& d : feas.diagnostics) {
            if (d.code == "overfull_hard_fence") saw_overfull = true;
        }
        CHECK(saw_overfull);

        // place_board must refuse infeasible floorplan up front.
        const auto res = place_board(b, fp, opts);
        CHECK_FALSE(res.ok);
        CHECK_FALSE(res.report.feasibility.ok);
        CHECK_THAT(res.report.to_json(), ContainsSubstring("overfull_hard_fence"));
    }

    // 3. Single member larger than fence.
    {
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "too_narrow";
        blk.refs = {"U2"};
        blk.hard_fence_um = FloorplanBox{10000.0, 10000.0, 13000.0, 20000.0};
        fp.blocks.push_back(blk);
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        CHECK(feas.diagnostics[0].code == "member_too_large_for_fence");
    }

    // 4. Locked non-member U1 (at 5000,5000) inside exclusive hard fence of U2.
    {
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "conflict_nonmember";
        blk.refs = {"U2"};
        blk.hard_fence_um = FloorplanBox{1000.0, 1000.0, 12000.0, 12000.0};
        blk.hard_fence_exclusive = true;
        fp.blocks.push_back(blk);
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        bool saw_conflict = false;
        for (const auto& d : feas.diagnostics) {
            if (d.code == "fixed_part_fence_conflict") saw_conflict = true;
        }
        CHECK(saw_conflict);
    }

    // 5. Locked member U1 sitting outside its own hard fence.
    {
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "conflict_member";
        blk.refs = {"U1"};
        blk.hard_fence_um = FloorplanBox{20000.0, 10000.0, 35000.0, 25000.0};
        fp.blocks.push_back(blk);
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        CHECK(feas.diagnostics[0].code == "fixed_part_fence_conflict");
    }

    // 6. Mutually contradictory hard fences (shared member in disjoint fences + overlapping exclusive).
    {
        FloorplanSpec fp;
        FloorplanBlock a, c;
        a.name = "fenceA";
        a.refs = {"U2"};
        a.hard_fence_um = FloorplanBox{10000.0, 10000.0, 18000.0, 18000.0};
        c.name = "fenceB";
        c.refs = {"U2"};
        c.hard_fence_um = FloorplanBox{22000.0, 10000.0, 30000.0, 18000.0};
        fp.blocks = {a, c};
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        CHECK(feas.diagnostics[0].code == "contradictory_hard_fences");
    }
    {
        FloorplanSpec fp;
        FloorplanBlock a, c;
        a.name = "exA";
        a.refs = {"U2"};
        a.hard_fence_um = FloorplanBox{10000.0, 10000.0, 22000.0, 20000.0};
        c.name = "exB";
        c.refs = {"U3"};
        c.hard_fence_um = FloorplanBox{16000.0, 10000.0, 28000.0, 20000.0};
        fp.blocks = {a, c};
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        CHECK(feas.diagnostics[0].code == "contradictory_hard_fences");
    }

    // 7. Hard fence outside board outline & impossible hard keep_away between hard fences.
    {
        FloorplanSpec fp;
        FloorplanBlock a;
        a.name = "oob_fence";
        a.refs = {"U2"};
        a.hard_fence_um = FloorplanBox{50000.0, 50000.0, 60000.0, 60000.0};
        fp.blocks = {a};
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        CHECK(feas.diagnostics[0].code == "fence_outside_outline");
    }
    {
        FloorplanSpec fp;
        FloorplanBlock a, c;
        a.name = "fa";
        a.refs = {"U2"};
        a.hard_fence_um = FloorplanBox{10000.0, 10000.0, 16000.0, 16000.0};
        c.name = "fb";
        c.refs = {"U3"};
        c.hard_fence_um = FloorplanBox{18000.0, 10000.0, 24000.0, 16000.0};
        fp.blocks = {a, c};
        fp.keep_away.push_back({"fa", "fb", 50000.0, 1.0, true, {}});
        const auto feas = check_floorplan_feasibility(b, fp, opts);
        CHECK_FALSE(feas.ok);
        CHECK(feas.diagnostics[0].code == "contradictory_hard_fences");
    }
}

TEST_CASE("An edge connector to place needs copper pads", "[placer][item142]") {
    PlacerBoard b;
    b.outline_um = rect_outline(0.0, 0.0, 40000.0, 30000.0);
    b.parts.push_back(make_two_pin_part("J1", 4000.0, 4000.0, "N1", "N2", {10000.0, 10000.0}));
    FloorplanSpec fp;
    fp.connectors.push_back({"J1", "right", std::nullopt, {}});
    PlacerOptions opts;
    opts.mode = PlacerMode::All;
    const auto good = check_floorplan_feasibility(b, fp, opts);
    CHECK(good.ok);
    CHECK(good.diagnostics.empty());

    b.parts[0].pins.clear();
    const auto bad = check_floorplan_feasibility(b, fp, opts);
    CHECK_FALSE(bad.ok);
    REQUIRE(bad.diagnostics.size() == 1);
    CHECK(bad.diagnostics[0].code == "missing_copper");
    CHECK(bad.diagnostics[0].fatal);
    const auto placed = place_board(b, fp, opts);
    CHECK_FALSE(placed.ok);
    CHECK_THAT(placed.report.to_json(), ContainsSubstring("missing_copper"));

    // The check applies only to a connector that the placer moves to an edge.
    opts.mode = PlacerMode::Missing;
    CHECK(check_floorplan_feasibility(b, fp, opts).ok);
    b.parts[0].pos_um = {-10000.0, 10000.0};
    CHECK_FALSE(check_floorplan_feasibility(b, fp, opts).ok);
    b.parts[0].locked = true;
    CHECK(check_floorplan_feasibility(b, fp, opts).ok);
    b.parts[0].locked = false;
    fp.connectors[0].edge = "none";
    CHECK(check_floorplan_feasibility(b, fp, opts).ok);
}

TEST_CASE("Locked BUS1 fingers fit the interf_u tab without a connector name", "[placer][item300]") {
    PlacerBoard board;
    board.outline_um = {{79375, 34290}, {194945, 34290}, {194945, 133350}, {172085, 133350},
                        {172085, 142494}, {90805, 142494}, {90805, 133350}, {79375, 133350}};
    auto& bus = board.parts.emplace_back();
    bus.ref = "BUS1";
    bus.footprint = "interf_u:BUS_PC";
    bus.value = "BUSPC";
    bus.locked = true;
    bus.pos_um = {131445, 138430};
    bus.local_courtyard_um = {-40000, -5000, 40000, 4000};
    // Two faces, 31 fingers per face. The end disks cross the side of the tab.
    for (int i = 0; i < 62; ++i) {
        const double x = 38100.0 - 2540.0 * (i % 31);
        bus.pins.push_back({std::to_string(i + 1), "", {x, 0}, 3810, false});
        bus.pins.back().pad_side = i < 31 ? PlacerSide::Back : PlacerSide::Front;
        bus.local_copper_um.add(Vec2{x - 889, -3810});
        bus.local_copper_um.add(Vec2{x + 889, 3810});
    }
    CHECK(is_part_on_board(board, bus));
    CHECK(verify_placement_legality(board, {}, {}).ok);

    SECTION("one micrometre of pad overhang still fails even if the body may overhang") {
        bus.allow_body_overhang = true;
        bus.pos_um.y += 255;
        CHECK_FALSE(is_part_on_board(board, bus));
        const auto result = verify_placement_legality(board, {}, {});
        REQUIRE(result.out_of_bounds_count == 1);
        CHECK_THAT(result.violations.front().detail, ContainsSubstring("pad '1' of 'BUS1'"));
    }
    SECTION("the body still needs to fit") {
        bus.pos_um.y += 100;
        CHECK(is_part_on_board(board, bus));
        CHECK(verify_placement_legality(board, {}, {}).out_of_bounds_count == 1);
    }
    SECTION("incomplete bounds cannot excuse a disk violation") {
        bus.copper_bounds_complete = false;
        CHECK(verify_placement_legality(board, {}, {}).out_of_bounds_count == 1);
    }
    SECTION("a cutout under the first finger still fails") {
        board.cutouts_um.push_back(rect_outline(169400, 138300, 169600, 138500));
        CHECK(verify_placement_legality(board, {}, {}).cutout_collision_count == 1);
    }
}

TEST_CASE("Hard-constraint legality verifier detects every violation kind accurately", "[placer]") {
    PlacerBoard base;
    base.outline_um = rect_outline(0.0, 0.0, 30000.0, 20000.0);
    base.cutouts_um.push_back(rect_outline(13000.0, 8000.0, 17000.0, 12000.0));
    base.keepouts.push_back(PlacerKeepout::from_box(
        "front_ko", {22000.0, 14000.0, 26000.0, 18000.0},
        PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Front));

    // Overhanging connector: body extends to x=-1000, pads strictly inside at x=+800.
    PlacerPart conn;
    conn.ref = "J1";
    conn.locked = true;
    conn.allow_body_overhang = true;
    conn.pos_um = {1000.0, 10000.0};
    conn.local_courtyard_um = {-2000.0, -2000.0, 1000.0, 2000.0};
    conn.pins.push_back({"1", "N1", {-200.0, 500.0}, 150.0, false});
    conn.pins.push_back({"2", "N2", {-200.0, -500.0}, 150.0, false});
    base.parts.push_back(conn);
    CHECK(is_part_on_board(base, conn));

    // RF part with footprint-owned antenna keepout extending right.
    PlacerPart rf = make_two_pin_part("U_RF", 2000.0, 2000.0, "N1", "N2", {6000.0, 15000.0}, true);
    rf.local_keepouts_um.push_back({1000.0, -1000.0, 4000.0, 1000.0});
    base.parts.push_back(rf);

    PlacerOptions opts;
    opts.courtyard_margin_um = 250.0;
    CHECK(verify_placement_legality(base, {}, opts, &base).ok);

    // 1. OutOfBounds: pad off board on overhanging connector.
    {
        PlacerBoard b = base;
        b.parts[0].pos_um.x = 100.0;  // pad at -100 -> outside!
        CHECK_FALSE(is_part_on_board(b, b.parts[0]));
        const auto leg = verify_placement_legality(b, {}, opts);
        CHECK_FALSE(leg.ok);
        CHECK(leg.out_of_bounds_count >= 1);
    }

    // 2. CutoutCollision.
    {
        PlacerBoard b = base;
        b.parts.push_back(make_two_pin_part("R1", 2000.0, 1200.0, "N1", "N2", {15000.0, 10000.0}));
        const auto leg = verify_placement_legality(b, {}, opts);
        CHECK_FALSE(leg.ok);
        CHECK(leg.cutout_collision_count >= 1);
    }

    // 3. Board KeepoutCollision on Front vs legal on Back; footprint antenna keepout collision.
    {
        PlacerBoard b = base;
        auto r1 = make_two_pin_part("R1", 2000.0, 1200.0, "N1", "N2", {24000.0, 16000.0});
        b.parts.push_back(r1);
        const auto leg_front = verify_placement_legality(b, {}, opts);
        CHECK_FALSE(leg_front.ok);
        CHECK(leg_front.keepout_collision_count >= 1);

        b.parts.back().side = PlacerSide::Back;
        CHECK(verify_placement_legality(b, {}, opts).ok);

        // Intrude into U_RF's local antenna keepout [7000..10000, 14000..16000].
        b.parts.back().side = PlacerSide::Front;
        b.parts.back().pos_um = {8500.0, 15000.0};
        const auto leg_ant = verify_placement_legality(b, {}, opts);
        CHECK_FALSE(leg_ant.ok);
        CHECK(leg_ant.keepout_collision_count >= 1);
    }

    // 4. CourtyardOverlap: same side fails, opposite SMD passes, through-hole on Back fails.
    {
        PlacerBoard b = base;
        b.parts.push_back(make_two_pin_part("R1", 2000.0, 1200.0, "N1", "N2", {10000.0, 4000.0}));
        b.parts.push_back(make_two_pin_part("R2", 2000.0, 1200.0, "N1", "N2", {11000.0, 4000.0}));
        const auto leg_same = verify_placement_legality(b, {}, opts);
        CHECK_FALSE(leg_same.ok);
        CHECK(leg_same.courtyard_overlap_count == 1);

        b.parts.back().side = PlacerSide::Back;
        CHECK(verify_placement_legality(b, {}, opts).ok);

        b.parts.back().pins[0].through_hole = true;
        const auto leg_th = verify_placement_legality(b, {}, opts);
        CHECK_FALSE(leg_th.ok);
        CHECK(leg_th.courtyard_overlap_count == 1);
    }

    // 5. HardFenceViolation (member outside, non-member inside exclusive fence, hard keep_away).
    {
        PlacerBoard b = base;
        b.parts.push_back(make_two_pin_part("R1", 2000.0, 1200.0, "N1", "N2", {10000.0, 4000.0}));
        b.parts.push_back(make_two_pin_part("R2", 2000.0, 1200.0, "N1", "N2", {22000.0, 5000.0}));
        FloorplanSpec fp;
        FloorplanBlock blk1, blk2;
        blk1.name = "B1";
        blk1.refs = {"R1"};
        blk1.hard_fence_um = FloorplanBox{19000.0, 2000.0, 27000.0, 8000.0};
        blk2.name = "B2";
        blk2.refs = {"R2"};
        fp.blocks = {blk1, blk2};
        fp.keep_away.push_back({"B1", "B2", 20000.0, 1.0, true, {}});
        const auto leg = verify_placement_legality(b, fp, opts);
        CHECK_FALSE(leg.ok);
        CHECK(leg.hard_fence_violation_count >= 3);
    }

    // 6. LockedPartMoved against reference board.
    {
        PlacerBoard moved = base;
        moved.parts[0].pos_um.y += 500.0;
        const auto leg = verify_placement_legality(moved, {}, opts, &base);
        CHECK_FALSE(leg.ok);
        CHECK(leg.locked_part_moved_count == 1);
    }

    // 7. Inter-net HV ClearanceViolation.
    {
        PlacerBoard b = base;
        b.nets.push_back({"HV", 1.0, 3000.0});
        b.parts.push_back(make_two_pin_part("R1", 1200.0, 1200.0, "HV", "HV", {10000.0, 4000.0}));
        b.parts.push_back(make_two_pin_part("R2", 1200.0, 1200.0, "GND", "GND", {12000.0, 4000.0}));
        const auto leg = verify_placement_legality(b, {}, opts);
        CHECK_FALSE(leg.ok);
        CHECK(leg.clearance_violation_count == 1);
    }
}

TEST_CASE("Part bounds apply during global placement and after legalization", "[placer][floorplan][item302]") {
    PlacerBoard board;
    board.outline_um = rect_outline(1000, -30000, 41000, 0);
    board.parts = {make_two_pin_part("R1", 2000, 1000, "", "", {60000, 0}),
                   make_two_pin_part("U1", 4000, 2000, "VIN", "VIN", {7000, -7000}, true)};
    board.parts.front().uuid = "r1-id";
    FloorplanSpec spec;
    const auto check = [&](const std::string& rules) {
        INFO(rules);
        REQUIRE(parse_floorplan_json(R"({"schema_version":1,"part_rules":[)" + rules + "]}", spec));
        auto global = board;
        REQUIRE(run_global_placement(global, spec, {}));
        const auto measurements = evaluate_part_floorplan_rules(global, spec).measurements;
        REQUIRE_FALSE(measurements.empty());
        for (const auto& m : measurements) CHECK(m.measured_mm <= m.limit_mm + 1e-9);
        const auto placed = place_board(board, spec);
        INFO(placed.report.to_json());
        REQUIRE(placed.ok);
        CHECK(verify_placement_legality(placed.board, spec, {}, &board).ok);
        CHECK(std::cmp_equal(placed.report.floorplan_rules.count(FloorplanRuleState::Met), measurements.size()));
        CHECK(placed.report.floorplan_rules.ok());
        return placed.board;
    };

    SECTION("The origin goes to a fixed point between grid lines") {
        const auto result = check(R"({"ref":"r1-id","fixed_point_mm":[31.123,-9.376]})");
        CHECK(result.parts.front().pos_um.x == Approx(31123));
        CHECK(result.parts.front().pos_um.y == Approx(-9376));
    }
    SECTION("The courtyard goes to the specified edge or to the nearest edge") {
        for (const std::string edge : {"west", "east", "north", "south", "any"}) {
            check(R"({"ref":"R1","board_edge":")" + edge + R"(","edge_margin_mm":0.08})");
        }
    }
    SECTION("The distance to the origin of a fixed part has a limit") {
        check(R"({"ref":"R1","attach_to_part":"U1","max_distance_mm":4})");
    }
    SECTION("The nearest pad on the net gives the distance") {
        const auto result = check(R"({"ref":"R1","attach_to_pin":"U1.vin","max_distance_mm":2.5})");
        const auto& anchor = result.parts.back();
        const auto& subject = result.parts.front();
        for (const auto& pin : subject.pins)
            CHECK(norm(placer_part_pin_world(subject, pin) - placer_part_pin_world(anchor, anchor.pins[0])) > 2500);
    }
    SECTION("The anchor moves when the subject is fixed") {
        check(R"({"ref":"U1","attach_to_pin":"r1-id:2","max_distance_mm":3})");
    }
    SECTION("A fixed point and a distance apply to two movable parts") {
        board.parts.back().locked = false;
        check(R"({"ref":"U1","fixed_point":[7,-7]},{"ref":"R1","attach_to_pin":"U1.2","max_distance_mm":3})");
    }
}

TEST_CASE("The placer reports each missed limit and each missing pad", "[placer][floorplan][item302]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 40000, 30000);
    board.parts = {make_two_pin_part("R1", 2000, 1000, "", "", {5000, 5000}, true),
                   make_two_pin_part("U1", 2000, 1000, "", "", {15000, 5000}, true)};
    FloorplanSpec spec;
    REQUIRE(parse_floorplan_json(R"({"schema_version":1,"part_rules":[
        {"ref":"R1","fixed_point_mm":[8,9],"board_edge":"west","edge_margin_mm":1},
        {"ref":"R1","attach_to_pin":"U1.1","max_distance_mm":2},
        {"ref":"R1","attach_to_pin":"U1.99","max_distance_mm":2}
    ]})", spec));
    const auto result = place_board(board, spec);
    CHECK(result.report.legality.ok);
    const auto& report = result.report.floorplan_rules;
    REQUIRE(report.rules.size() == 4);
    CHECK(report.count(FloorplanRuleState::NotMet) == 3);
    CHECK(report.count(FloorplanRuleState::NotChecked) == 1);
    CHECK(report.rules[0].measured == 5.0);
    CHECK(report.rules[1].measured == 4.0);
    CHECK(report.rules[2].measured.value() == Approx(8.6));
    CHECK_FALSE(report.rules[3].measured);
}

TEST_CASE("A part rule cannot move a locked part or cross a fence", "[placer][floorplan][item302]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 40000, 30000);
    board.parts = {make_two_pin_part("R1", 2000, 1000, "A", "", {60000, 0}),
                   make_two_pin_part("U1", 2000, 1000, "A", "", {30000, 15000}, true)};
    FloorplanSpec spec;
    REQUIRE(parse_floorplan_json(R"({"schema_version":1,
        "blocks":[{"name":"west","refs":["R1"],"preferred_side":"back",
                   "hard_fence_um":{"x0":1000,"y0":1000,"x1":10000,"y1":20000}}],
        "part_rules":[{"ref":"R1","attach_to_part":"U1","max_distance_mm":2}]
    })", spec));
    PlacerOptions options;
    options.allow_side_flip = true;
    const auto result = place_board(board, spec, options);
    REQUIRE(result.report.legality.ok);
    CHECK(result.board.parts.front().side == PlacerSide::Back);
    CHECK(placer_part_courtyard_world(result.board.parts.front()).x1 <= 10000);
    CHECK(result.board.parts.back().pos_um.x == 30000);
    const auto& rules = result.report.floorplan_rules.rules;
    REQUIRE(rules.size() == 1);
    CHECK(rules.front().state == FloorplanRuleState::NotMet);
    CHECK(rules.front().measured.value() >= 20);
    CHECK(rules.front().limit == 2);
}

TEST_CASE("Reference-free coordinate withholding and input-permutation determinism", "[placer]") {
    FloorplanSpec fp;
    std::string err;
    REQUIRE(parse_floorplan_json(make_mixed_signal_floorplan_json(), fp, &err));

    PlacerBoard b1 = make_mixed_signal_board();
    PlacerBoard b2 = make_mixed_signal_board();

    // Perturb EVERY movable part's original (x, y, angle) wildly on b2.
    for (std::size_t i = 0; i < b2.parts.size(); ++i) {
        if (b2.parts[i].locked) continue;
        b2.parts[i].pos_um = {5000.0 + 3700.0 * static_cast<double>(i),
                              35000.0 - 2100.0 * static_cast<double>(i)};
        b2.parts[i].angle_deg = static_cast<double>((i % 4) * 90);
    }

    // Also create b3 with reversed parts and nets ordering.
    PlacerBoard b3 = b2;
    std::reverse(b3.parts.begin(), b3.parts.end());
    std::reverse(b3.nets.begin(), b3.nets.end());

    withhold_movable_coordinates(b1, PlacerMode::All);
    withhold_movable_coordinates(b2, PlacerMode::All);
    withhold_movable_coordinates(b3, PlacerMode::All);

    // Every part's withheld pose must be bit-identical across b1, b2, and b3!
    auto pose_map = [](const PlacerBoard& b) {
        std::map<std::string, PlacerPart> m;
        for (const auto& p : b.parts) m[p.ref] = p;
        return m;
    };
    const auto m1 = pose_map(b1);
    const auto m2 = pose_map(b2);
    const auto m3 = pose_map(b3);
    for (const auto& kv : m1) {
        const auto& p1 = kv.second;
        const auto& p2 = m2.at(kv.first);
        const auto& p3 = m3.at(kv.first);
        CHECK(p1.pos_um.x == p2.pos_um.x);
        CHECK(p1.pos_um.y == p2.pos_um.y);
        CHECK(p1.angle_deg == p2.angle_deg);
        CHECK(p1.side == p2.side);
        CHECK(p1.pos_um.x == p3.pos_um.x);
        CHECK(p1.pos_um.y == p3.pos_um.y);
        CHECK(p1.angle_deg == p3.angle_deg);
        if (!p1.locked) {
            CHECK_FALSE(is_part_on_board(b1, p1));
        }
    }

    PlacerOptions opts;
    opts.mode = PlacerMode::All;
    opts.seed = 42;
    opts.max_global_iters = 100;
    opts.max_swap_passes = 6;

    const auto r1 = place_board(b1, fp, opts);
    const auto r2 = place_board(b2, fp, opts);
    const auto r3 = place_board(b3, fp, opts);
    opts.fast_legalize = true;
    const auto fast = place_board(b3, fp, opts);
    REQUIRE(fast.ok);
    CHECK(fast.report.to_json() == r1.report.to_json());
    const auto bits = [](double v) { return std::bit_cast<std::uint64_t>(v); };
    CHECK(bits(fast.report.final_objective) == bits(r1.report.final_objective));
    CHECK(bits(fast.report.final_weighted_hpwl_um) == bits(r1.report.final_weighted_hpwl_um));
    for (std::size_t i = 0; i < b3.parts.size(); ++i) {
        const auto& a = r3.board.parts[i];
        const auto& b = fast.board.parts[i];
        CHECK(bits(a.pos_um.x) == bits(b.pos_um.x));
        CHECK(bits(a.pos_um.y) == bits(b.pos_um.y));
        CHECK(bits(a.angle_deg) == bits(b.angle_deg));
        CHECK(a.side == b.side);
    }

    REQUIRE(r1.ok);
    REQUIRE(r2.ok);
    REQUIRE(r3.ok);
    CHECK(r1.report.legality.ok);
    CHECK(r1.report.legality.courtyard_overlap_count == 0);
    CHECK(r1.report.legality.out_of_bounds_count == 0);
    CHECK(r1.report.legality.cutout_collision_count == 0);
    CHECK(r1.report.legality.keepout_collision_count == 0);
    CHECK(r1.report.legality.hard_fence_violation_count == 0);
    CHECK(r1.report.legality.locked_part_moved_count == 0);

    // Substantial weighted HPWL reduction vs off-board staging.
    CHECK(r1.report.final_weighted_hpwl_um < r1.report.initial_weighted_hpwl_um);
    CHECK(r1.report.hpwl_reduction_pct > 50.0);

    // Floorplan keep_away & hard fence satisfaction.
    REQUIRE(r1.report.keep_away.size() == 1);
    CHECK(r1.report.keep_away[0].satisfied);
    CHECK(r1.report.keep_away[0].actual_min_distance_um >= 14000.0 - 1e-6);
    for (const auto& br : r1.report.blocks) {
        CHECK(br.hard_fence_satisfied);
    }

    // Bit-identical poses and byte-identical JSON across withheld, perturbed, and permuted inputs!
    const auto f1 = pose_map(r1.board);
    const auto f2 = pose_map(r2.board);
    const auto f3 = pose_map(r3.board);
    for (const auto& kv : f1) {
        CHECK(kv.second.pos_um.x == f2.at(kv.first).pos_um.x);
        CHECK(kv.second.pos_um.y == f2.at(kv.first).pos_um.y);
        CHECK(kv.second.angle_deg == f2.at(kv.first).angle_deg);
        CHECK(kv.second.side == f2.at(kv.first).side);
        CHECK(kv.second.pos_um.x == f3.at(kv.first).pos_um.x);
        CHECK(kv.second.pos_um.y == f3.at(kv.first).pos_um.y);
        CHECK(kv.second.angle_deg == f3.at(kv.first).angle_deg);
    }
    CHECK(r1.report.to_json() == r2.report.to_json());
    CHECK(r1.report.to_json() == r3.report.to_json());
    CHECK_THAT(r1.report.to_json(), ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(r1.report.to_json(), ContainsSubstring("\"analog_shield\""));
}

TEST_CASE("PlacerMode::Off and PlacerMode::Missing preserve fixed and on-board parts", "[placer]") {
    PlacerBoard b = make_mixed_signal_board();
    // Move two unlocked parts off-board; leave all others inside outline.
    b.parts[2].pos_um = {70000.0, 10000.0};  // U_BUCK
    b.parts[3].pos_um = {70000.0, 20000.0};  // L1

    const auto mov_off = classify_movable_parts(b, PlacerMode::Off);
    CHECK(mov_off.empty());
    const auto mov_miss = classify_movable_parts(b, PlacerMode::Missing);
    REQUIRE(mov_miss.size() == 2);
    CHECK(mov_miss[0] == "L1");
    CHECK(mov_miss[1] == "U_BUCK");

    // Off mode leaves everything bit-identical.
    PlacerOptions off_opts;
    off_opts.mode = PlacerMode::Off;
    const auto r_off = place_board(b, {}, off_opts);
    CHECK(r_off.ok);
    CHECK(r_off.report.movable_parts == 0);
    CHECK(r_off.board.parts[2].pos_um.x == 70000.0);

    // Missing mode places ONLY L1 and U_BUCK while keeping every on-board part bit-identical.
    PlacerOptions miss_opts;
    miss_opts.mode = PlacerMode::Missing;
    const auto r_miss = place_board(b, {}, miss_opts);
    REQUIRE(r_miss.ok);
    CHECK(r_miss.report.movable_parts == 2);
    CHECK(r_miss.report.placed_parts == 2);
    CHECK(r_miss.report.legality.ok);
    CHECK(is_part_on_board(r_miss.board, r_miss.board.parts[2]));
    CHECK(is_part_on_board(r_miss.board, r_miss.board.parts[3]));
    for (std::size_t i = 0; i < b.parts.size(); ++i) {
        if (i == 2 || i == 3) continue;
        CHECK(r_miss.board.parts[i].pos_um.x == b.parts[i].pos_um.x);
        CHECK(r_miss.board.parts[i].pos_um.y == b.parts[i].pos_um.y);
    }
}

namespace {

PlacerBoard reversed_headers() {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 40000, 25000);
    PlacerPart mcu;
    mcu.ref = "U1";
    mcu.locked = true;
    mcu.pos_um = {4000, 10000};
    mcu.local_courtyard_um = {-1000, -5500, 1000, 5500};
    for (int i = 0; i < 6; ++i) {
        const auto index = std::to_string(i + 1);
        const auto net = "PWM" + index;
        mcu.pins.push_back({index, net, {0, i * 2000.0 - 5000}, 120, false});
        PlacerPart header;
        header.ref = "J" + index;
        header.footprint = "Connector_PinHeader:1x02_Vertical";
        header.value = "Servo";
        header.pos_um = {34000, 15000 - i * 2000.0};
        header.allowed_rotations_deg = {0};
        header.pins.push_back({"1", net, {-250, 0}, 120, true});
        header.pins.push_back({"2", "GND", {250, 0}, 120, true});
        board.parts.push_back(header);
    }
    board.parts.push_back(mcu);
    return board;
}

PlacerOptions header_swaps() {
    PlacerOptions options;
    options.bus_swap_pairs = {{"J6", "J1"}, {"J2", "J5"}, {"J4", "J3"}};
    return options;
}

}  // namespace

TEST_CASE("Six reversed bus headers need three explicit position swaps", "[placer][item125]") {
    auto board = reversed_headers();
    const auto original = board;
    auto options = header_swaps();
    REQUIRE(verify_placement_legality(board, {}, options).ok);
    auto stats = refine_placement(board, {}, options);
    REQUIRE(stats.bus_airline_crossings.size() == 1);
    const auto& row = stats.bus_airline_crossings.front();
    CHECK(row.nets.size() == 6);
    CHECK(row.before == 15);
    CHECK(row.after == 0);
    REQUIRE(stats.bus_swap_eco.size() == 3);
    CHECK(stats.swaps_improved == 3);
    int expected[] = {15, 6, 1, 0};
    for (int i = 0; i < 3; ++i) {
        const auto& entry = stats.bus_swap_eco[i];
        CHECK(entry.ref_a == original.parts[i].ref);
        CHECK(entry.ref_b == original.parts[5 - i].ref);
        CHECK(entry.from_a_um.y == original.parts[i].pos_um.y);
        CHECK(entry.from_b_um.y == original.parts[5 - i].pos_um.y);
        CHECK(entry.crossings_before == expected[i]);
        CHECK(entry.crossings_after == expected[i + 1]);
    }
    for (int i = 0; i < 6; ++i) {
        CHECK(board.parts[i].pos_um.y == 5000 + i * 2000);
        CHECK(board.parts[i].pins.front().net_name == original.parts[i].pins.front().net_name);
    }
    CHECK(verify_placement_legality(board, {}, options, &original).ok);
    CHECK(refine_placement(board, {}, options).bus_swap_eco.empty());

    auto staged = original;
    auto fast = options;
    fast.fast_legalize = true;
    REQUIRE(refine_placement(staged, {}, fast).swaps_improved == stats.swaps_improved);
    for (std::size_t i = 0; i < staged.parts.size(); ++i) {
        CHECK(staged.parts[i].pos_um.x == board.parts[i].pos_um.x);
        CHECK(staged.parts[i].pos_um.y == board.parts[i].pos_um.y);
    }
    CHECK(refine_placement(staged, {}, fast).bus_swap_eco.empty());

    auto permuted = original;
    std::reverse(permuted.parts.begin(), permuted.parts.end());
    std::reverse(options.bus_swap_pairs->begin(), options.bus_swap_pairs->end());
    options.bus_swap_pairs->push_back({"J1", "J6"});
    const auto again = refine_placement(permuted, {}, options);
    REQUIRE(again.bus_swap_eco.size() == 3);
    for (int i = 0; i < 3; ++i) {
        CHECK(again.bus_swap_eco[i].ref_a == stats.bus_swap_eco[i].ref_a);
        CHECK(again.bus_swap_eco[i].ref_b == stats.bus_swap_eco[i].ref_b);
        CHECK(again.bus_swap_eco[i].crossings_after == expected[i + 1]);
    }
}

TEST_CASE("Bus ECO replays overlapping swaps from each current position", "[placer][item125]") {
    auto board = reversed_headers();
    // These legal positions need more decimal places than the summary metrics.
    board.parts[0].pos_um = {34000.03125, 15000.0625};
    board.parts[2].pos_um = {34000.0625, 11000.03125};
    board.parts[1].locked = true;
    board.parts[3].value = "Power";
    const auto original = board;
    PlacerOptions options;
    options.bus_swap_pairs = {{"J3", "J1"}, {"J6", "J3"}, {"J1", "J3"},
                              {"J2", "J5"}, {"J4", "J5"}};
    auto refine_json = [&](PlacerBoard& input) {
        const auto stats = refine_placement(input, {}, options);
        PlacerReport report;
        report.bus_swap_eco = stats.bus_swap_eco;
        return report.to_json();
    };
    const auto json = refine_json(board);
    kr::detail::JsonValue report;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(report, error));
    const auto& swaps = report.obj_val.at("bus_swap_eco").arr_val;
    REQUIRE(swaps.size() == 3);
    std::map<std::string, Vec2> replay;
    for (const auto& part : original.parts) replay.emplace(part.ref, part.pos_um);
    for (std::size_t i = 0; i < swaps.size(); ++i) {
        const auto& row = swaps[i].obj_val;
        const auto& a = row.at("ref_a").str_val;
        const auto& b = row.at("ref_b").str_val;
        REQUIRE(a == (i == 1 ? "J3" : "J1"));
        REQUIRE(b == (i == 1 ? "J6" : "J3"));
        auto point = [&](const char* field) {
            const auto& xy = row.at(field).arr_val;
            return Vec2{xy.at(0).num_val, xy.at(1).num_val};
        };
        auto check_point = [](Vec2 actual, Vec2 expected) {
            CHECK(actual.x == expected.x);
            CHECK(actual.y == expected.y);
        };
        check_point(point("from_a_um"), replay.at(a));
        check_point(point("from_b_um"), replay.at(b));
        check_point(point("to_a_um"), replay.at(b));
        check_point(point("to_b_um"), replay.at(a));
        replay.at(a) = point("to_a_um");
        replay.at(b) = point("to_b_um");
    }
    auto reversed = original;
    std::reverse(reversed.parts.begin(), reversed.parts.end());
    std::reverse(options.bus_swap_pairs->begin(), options.bus_swap_pairs->end());
    CHECK(refine_json(reversed) == json);
    for (const auto* result : {&board, &reversed}) {
        for (const auto& part : result->parts) {
            CHECK(part.pos_um.x == replay.at(part.ref).x);
            CHECK(part.pos_um.y == replay.at(part.ref).y);
        }
    }
}

TEST_CASE("An ambiguous part reference stops all bus swaps", "[placer][item125]") {
    auto board = reversed_headers();
    board.parts[4].ref = "J3";
    const auto original = board;
    const auto stats = refine_placement(board, {}, header_swaps());
    CHECK(stats.bus_swap_eco.empty());
    CHECK(stats.swaps_improved == 0);
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        CHECK(board.parts[i].pos_um.x == original.parts[i].pos_um.x);
        CHECK(board.parts[i].pos_um.y == original.parts[i].pos_um.y);
    }
}

TEST_CASE("A swap cannot remove a bus by changing cluster membership", "[placer][item125]") {
    auto board = reversed_headers();
    board.outline_um = rect_outline(0, 0, 40000, 50000);
    for (auto part : reversed_headers().parts) {
        part.ref += "B";
        part.pos_um.y += 25000;
        for (auto& pin : part.pins) {
            if (pin.net_name != "GND") pin.net_name = "DATA" + pin.net_name.substr(3);
        }
        board.parts.push_back(part);
    }
    auto options = header_swaps();
    options.bus_swap_pairs->push_back({"J1", "J6B"});
    const auto stats = refine_placement(board, {}, options);
    REQUIRE(stats.bus_airline_crossings.size() == 2);
    REQUIRE(stats.bus_swap_eco.size() == 3);
    CHECK(stats.bus_swap_eco.front().crossings_before == 30);
    CHECK(stats.bus_swap_eco.back().crossings_after == 15);
    for (const auto& row : stats.bus_airline_crossings) {
        CHECK(row.before == 15);
        CHECK(row.after == (row.nets.front() == "DATA1" ? 15 : 0));
    }
    CHECK(board.parts[12].pos_um.y == 30000);
}

TEST_CASE("Bus swaps never infer permission from equal footprints", "[placer][item125]") {
    auto board = reversed_headers();
    PlacerOptions options;
    CHECK(refine_placement(board, {}, options).bus_swap_eco.empty());
    auto partial = reversed_headers();
    options.bus_swap_pairs = {{"J1", "J6"}, {"unknown", "J1"}, {"J2", "J2"}};
    const auto stats = refine_placement(partial, {}, options);
    REQUIRE(stats.bus_swap_eco.size() == 1);
    CHECK(stats.bus_airline_crossings.at(0).after == 6);
    CHECK(partial.parts[1].pos_um.y == 13000);
    CHECK(partial.parts[4].pos_um.y == 7000);
    CHECK(refine_placement(partial, {}, options).bus_swap_eco.empty());
    CHECK(partial.parts[0].pos_um.y == 5000);
}

TEST_CASE("The KiCad bridge keeps the part identity and local geometry", "[placer][item125]") {
    const auto pcb = read_kicad_pcb(R"pcb((kicad_pcb
        (version 20260101) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (49 "F.Fab" user))
        (gr_rect (start 0 0) (end 40 25) (layer "Edge.Cuts"))
        (footprint "Connector_PinHeader:1x02_Vertical" (layer "F.Cu") (at 10 10)
            (property "Reference" "J1") (property "Value" "Servo")
            (fp_rect (start -1 -2) (end 1 2) (layer "F.Fab"))
            (fp_line (start -1 0) (end 1.5 0) (layer "F.Fab"))
            (pad "1" smd rect (at 0 0) (size 1 2) (layers "F.Cu") (net "PWM1")))
    ))pcb");
    const auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
    REQUIRE(board.parts.size() == 1);
    const auto& part = board.parts.front();
    CHECK(part.footprint == "Connector_PinHeader:1x02_Vertical");
    CHECK(part.value == "Servo");
    CHECK(part.local_body_um.x1 == Approx(1500));
    CHECK(part.local_body_um.y0 == Approx(-2000));
    CHECK(part.local_copper_um.x1 == Approx(500));
    CHECK(part.local_copper_um.y0 == Approx(-1000));
}

TEST_CASE("Bus swaps respect the pair list, fixed parts and hard fences", "[placer][item125]") {
    auto board = reversed_headers();
    PlacerOptions options;
    options.bus_swap_pairs = {{"J1", "J6"}, {"unknown", "J1"}, {"J2", "J2"}};
    FloorplanSpec spec;
    SECTION("empty list") { options.bus_swap_pairs.emplace(); }
    SECTION("no passes") { options.max_swap_passes = 0; }
    SECTION("mode off") { options.mode = PlacerMode::Off; }
    SECTION("keep on-board parts") { options.mode = PlacerMode::Missing; }
    SECTION("locked header") { board.parts[5].locked = true; }
    SECTION("group member") { board.parts[5].group_names.push_back("fixed"); }
    SECTION("no library identity") { board.parts[5].footprint = board.parts[0].footprint = ""; }
    SECTION("different library") { board.parts[5].footprint = "Other:1x02"; }
    SECTION("different value") { board.parts[5].value = "Power"; }
    SECTION("different side") { board.parts[5].side = PlacerSide::Back; }
    SECTION("different angle") { board.parts[5].angle_deg = 90; }
    SECTION("edited pad") { board.parts[5].pins[1].local_pos_um.x += 10; }
    SECTION("different body") { board.parts[5].local_body_um = {-300, -300, 300, 300}; }
    SECTION("different copper") { board.parts[5].local_copper_um = {-300, -300, 300, 300}; }
    SECTION("different keepout") { board.parts[5].local_keepouts_um.push_back({0, 0, 100, 100}); }
    SECTION("hard fence") {
        FloorplanBlock block;
        block.name = "top";
        block.refs = {"J1"};
        block.hard_fence_um = FloorplanBox{32500, 14000, 35500, 16000};
        spec.blocks.push_back(block);
        REQUIRE(verify_placement_legality(board, spec, options).ok);
    }
    const auto stats = refine_placement(board, spec, options);
    CHECK(stats.bus_swap_eco.empty());
    CHECK(stats.swaps_improved == 0);
    REQUIRE(stats.bus_airline_crossings.size() == 1);
    CHECK(stats.bus_airline_crossings.front().after == 15);
    for (int i = 0; i < 6; ++i) CHECK(board.parts[i].pos_um.y == 15000 - i * 2000);
}

TEST_CASE("Placement reports list bus nets and the accepted ECO in order", "[placer][item125]") {
    auto board = reversed_headers();
    PlacerOptions off;
    off.mode = PlacerMode::Off;
    auto measured = place_board(board, {}, off);
    REQUIRE(measured.ok);
    REQUIRE(measured.report.bus_airline_crossings.size() == 1);
    CHECK(measured.report.bus_airline_crossings.front().before == 15);
    CHECK_THAT(measured.report.to_json(), ContainsSubstring("\"bus_swap_eco\": []"));

    // Hold the four middle headers fixed so the initial placement keeps one cluster.
    for (int i = 1; i <= 4; ++i) board.parts[i].locked = true;
    FloorplanSpec spec;
    for (const auto& part : board.parts) {
        if (part.locked) continue;
        FloorplanBlock block;
        block.name = part.ref;
        block.refs = {part.ref};
        const Vec2 p = part.pos_um;
        block.target_box_um = FloorplanBox{p.x - 500, p.y - 500, p.x + 500, p.y + 500};
        spec.blocks.push_back(block);
    }
    auto options = header_swaps();
    options.max_global_iters = 0;
    options.seed = 48;
    const auto placed = place_board(board, spec, options);
    REQUIRE(placed.ok);
    const auto json = placed.report.to_json();
    REQUIRE(placed.report.bus_swap_eco.size() == 1);
    CHECK(placed.report.bus_swap_eco[0].crossings_before == 15);
    CHECK(placed.report.bus_swap_eco[0].crossings_after == 6);
    CHECK_THAT(json, ContainsSubstring("\"bus_airline_crossings\": [{"));
    CHECK_THAT(json, ContainsSubstring("\"bus_swap_eco\": [{\"ref_a\": \"J1\", \"ref_b\": \"J6\""));
    CHECK_THAT(json, ContainsSubstring("\"to_b_um\": ["));
    CHECK_THAT(json, ContainsSubstring("\"crossings_after\": "));
    CHECK(json == place_board(board, spec, options).report.to_json());
}

namespace {

std::string reversed_headers_kicad_pcb() {
    auto uuid = [](int n) {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "20000000-0000-4000-8000-%012d", n);
        return std::string(buf);
    };
    std::string s =
        "(kicad_pcb\n"
        "\t(version 20241229)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(general (thickness 1.6) (legacy_teardrops no))\n"
        "\t(paper \"A4\")\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal)\n"
        "\t\t(31 \"B.Cu\" signal)\n"
        "\t\t(34 \"B.Paste\" user)\n"
        "\t\t(35 \"F.Paste\" user)\n"
        "\t\t(38 \"B.Mask\" user)\n"
        "\t\t(39 \"F.Mask\" user)\n"
        "\t\t(44 \"Edge.Cuts\" user)\n"
        "\t\t(46 \"B.CrtYd\" user)\n"
        "\t\t(47 \"F.CrtYd\" user)\n"
        "\t\t(48 \"B.Fab\" user)\n"
        "\t\t(49 \"F.Fab\" user)\n"
        "\t)\n"
        "\t(setup\n"
        "\t\t(stackup\n"
        "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.53) (material \"FR4\") (epsilon_r 4.5))\n"
        "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t\t(copper_finish \"None\")\n"
        "\t\t\t(dielectric_constraints no)\n"
        "\t\t)\n"
        "\t\t(pad_to_mask_clearance 0)\n"
        "\t\t(allow_soldermask_bridges_in_footprints no)\n"
        "\t)\n"
        "\t(net 0 \"\")\n";
    for (int i = 1; i <= 6; ++i) {
        s += "\t(net " + std::to_string(i) + " \"PWM" + std::to_string(i) + "\")\n";
    }
    s += "\t(net 7 \"GND\")\n";
    s += "\t(gr_rect (start 0 0) (end 40 25) (stroke (width 0.1) (type solid)) (fill none) "
         "(layer \"Edge.Cuts\") (uuid \"" + uuid(9001) + "\"))\n";

    // Fixed MCU on the left with PWM1..PWM6 pads from top to bottom.
    s += "\t(footprint \"Package_SO:MCU_6Pin\"\n"
         "\t\t(locked yes)\n"
         "\t\t(layer \"F.Cu\")\n"
         "\t\t(uuid \"" + uuid(100) + "\")\n"
         "\t\t(at 4 12.5 0)\n"
         "\t\t(property \"Reference\" \"U1\" (at 0 -7.5 0) (layer \"F.Fab\") (uuid \"" + uuid(101) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
         "\t\t(property \"Value\" \"MCU\" (at 0 7.5 0) (layer \"F.Fab\") (uuid \"" + uuid(102) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
         "\t\t(fp_rect (start -2 -6.5) (end 2 6.5) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"" + uuid(103) + "\"))\n"
         "\t\t(fp_rect (start -1.5 -6) (end 1.5 6) (stroke (width 0.1) (type solid)) (fill none) (layer \"F.Fab\") (uuid \"" + uuid(104) + "\"))\n";
    for (int i = 0; i < 6; ++i) {
        const int py = -5 + 2 * i;
        s += "\t\t(pad \"" + std::to_string(i + 1) + "\" smd rect (at 1 " + std::to_string(py) +
             " 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net " +
             std::to_string(i + 1) + " \"PWM" + std::to_string(i + 1) + "\") (uuid \"" +
             uuid(110 + i) + "\"))\n";
    }
    s += "\t)\n";

    // Six identical headers on the right in reversed vertical order (15 crossings).
    for (int i = 0; i < 6; ++i) {
        const int idx = i + 1;
        const std::string y_mm = std::to_string(17 - 2 * i) + ".5";
        const int base = 200 + idx * 10;
        s += "\t(footprint \"Connector_PinHeader:1x02_Vertical\"\n"
             "\t\t(layer \"F.Cu\")\n"
             "\t\t(uuid \"" + uuid(base) + "\")\n"
             "\t\t(at 34 " + y_mm + " 0)\n"
             "\t\t(property \"Reference\" \"J" + std::to_string(idx) + "\" (at 0 -1.2 0) (layer \"F.Fab\") (uuid \"" + uuid(base + 1) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
             "\t\t(property \"Value\" \"Servo\" (at 0 1.2 0) (layer \"F.Fab\") (uuid \"" + uuid(base + 2) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
             "\t\t(fp_rect (start -1.8 -0.8) (end 1.8 0.8) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"" + uuid(base + 3) + "\"))\n"
             "\t\t(fp_rect (start -1.6 -0.7) (end 1.6 0.7) (stroke (width 0.1) (type solid)) (fill none) (layer \"F.Fab\") (uuid \"" + uuid(base + 4) + "\"))\n"
             "\t\t(pad \"1\" thru_hole circle (at -0.9 0 0) (size 1 1) (drill 0.6) (layers \"*.Cu\" \"*.Mask\") (net " +
             std::to_string(idx) + " \"PWM" + std::to_string(idx) + "\") (uuid \"" + uuid(base + 5) + "\"))\n"
             "\t\t(pad \"2\" thru_hole circle (at 0.9 0 0) (size 1 1) (drill 0.6) (layers \"*.Cu\" \"*.Mask\") (net 7 \"GND\") (uuid \"" + uuid(base + 6) + "\"))\n"
             "\t)\n";
    }
    s += ")\n";
    return s;
}

int count_routed_vias(const RouteResult& r) {
    int total = 0;
    for (const auto& nr : r.nets) total += static_cast<int>(nr.vias.size());
    return total;
}

bool routes_identical(const RouteResult& a, const RouteResult& b) {
    if (a.connections != b.connections || a.connections_routed != b.connections_routed ||
        a.nets_complete != b.nets_complete || a.expansions != b.expansions ||
        a.nets.size() != b.nets.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.nets.size(); ++i) {
        const auto& na = a.nets[i];
        const auto& nb = b.nets[i];
        if (na.wires.size() != nb.wires.size() || na.vias.size() != nb.vias.size()) return false;
        for (std::size_t w = 0; w < na.wires.size(); ++w) {
            if (na.wires[w].layer != nb.wires[w].layer || na.wires[w].width != nb.wires[w].width ||
                na.wires[w].pts.size() != nb.wires[w].pts.size()) {
                return false;
            }
            for (std::size_t p = 0; p < na.wires[w].pts.size(); ++p) {
                if (na.wires[w].pts[p].x != nb.wires[w].pts[p].x ||
                    na.wires[w].pts[p].y != nb.wires[w].pts[p].y) {
                    return false;
                }
            }
        }
        for (std::size_t v = 0; v < na.vias.size(); ++v) {
            if (na.vias[v].padstack != nb.vias[v].padstack ||
                na.vias[v].pos.x != nb.vias[v].pos.x ||
                na.vias[v].pos.y != nb.vias[v].pos.y) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

TEST_CASE("Swapped bus headers route with fewer vias and deterministic copper", "[placer][item125]") {
    const std::string reversed_pcb_text = reversed_headers_kicad_pcb();
    const KiCadPcb reversed_pcb = read_kicad_pcb(reversed_pcb_text);
    const PlacementBoard reversed_placement = extract_placement_board(reversed_pcb);
    REQUIRE(check_placement_legality(reversed_placement).legal);

    const PlacerBoard base_placer = build_placer_board_from_placement(reversed_placement, reversed_pcb);

    // Without an allow-list, no header swaps and all 15 crossings remain.
    {
        PlacerBoard no_list = base_placer;
        PlacerOptions opt;
        opt.bus_swap_pairs.emplace();
        const PlacerRefineStats stats = refine_placement(no_list, {}, opt);
        REQUIRE(stats.bus_airline_crossings.size() == 1);
        CHECK(stats.bus_airline_crossings.front().before == 15);
        CHECK(stats.bus_airline_crossings.front().after == 15);
        CHECK(stats.bus_swap_eco.empty());
        CHECK(stats.swaps_improved == 0);
        for (std::size_t i = 0; i < base_placer.parts.size(); ++i) {
            CHECK(no_list.parts[i].pos_um.x == base_placer.parts[i].pos_um.x);
            CHECK(no_list.parts[i].pos_um.y == base_placer.parts[i].pos_um.y);
        }
    }

    // With the explicit allow-list, three exchanges remove all 15 crossings.
    PlacerBoard swapped_placer = base_placer;
    const PlacerRefineStats swap_stats = refine_placement(swapped_placer, {}, header_swaps());
    REQUIRE(swap_stats.bus_airline_crossings.size() == 1);
    CHECK(swap_stats.bus_airline_crossings.front().before == 15);
    CHECK(swap_stats.bus_airline_crossings.front().after == 0);
    REQUIRE(swap_stats.bus_swap_eco.size() == 3);
    CHECK(swap_stats.swaps_improved == 3);

    const std::vector<PlacementMove> moves =
        extract_placement_moves(reversed_placement, swapped_placer);
    REQUIRE(moves.size() == 6);
    const PlacementWriteResult moved_pcb =
        apply_placement_moves_to_pcb_text(reversed_pcb_text, moves);
    REQUIRE(moved_pcb.ok);
    REQUIRE(moved_pcb.applied_moves == 6);

    const KiCadPcb swapped_pcb = read_kicad_pcb(moved_pcb.pcb_text);
    const PlacementBoard swapped_placement = extract_placement_board(swapped_pcb);
    REQUIRE(check_placement_legality(swapped_placement).legal);

    auto route_and_check = [](const KiCadPcb& pcb, const PlacementBoard& placement,
                              const std::vector<PlacementMove>& applied_moves) {
        const Board board = build_router_board_from_kicad_pcb(
            pcb, placement, nullptr, 200.0, 200.0, 600.0, 300.0);
        RouterOptions opt1;
        opt1.threads = 1;
        opt1.edge_clearance_um = 500.0;
        opt1.min_clearance_um = 200.0;
        opt1.hole_clearance_um = 200.0;
        opt1.hole_to_hole_um = 250.0;
        RouterOptions opt4 = opt1;
        opt4.threads = 4;

        const RouteResult r1 = route_board(board, opt1);
        const RouteResult r4 = route_board(board, opt4);
        CHECK(routes_identical(r1, r4));
        CHECK(r1.connections > 0);
        CHECK(r1.connections_routed == r1.connections);
        CHECK(r1.connections_off_board == 0);
        CHECK(r1.nets_complete == r1.nets_to_route);
        CHECK(r1.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(board, r1, opt1).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
            if (board.nets[ni].pads.size() >= 2) {
                CHECK(krtest::copper_connected(board, r1, ni));
            }
        }
        std::vector<std::string> write_errors;
        const std::string routed_pcb_text = write_placed_routed_kicad_pcb(
            pcb, applied_moves, board, r1, true, &write_errors);
        CHECK(write_errors.empty());
        CHECK(!routed_pcb_text.empty());
        CHECK(extract_placement_board(read_kicad_pcb(routed_pcb_text)).parts.size() == 7);
        return count_routed_vias(r1);
    };

    const int vias_before = route_and_check(reversed_pcb, reversed_placement, {});
    const int vias_after = route_and_check(swapped_pcb, swapped_placement, {});
    CHECK(vias_before > 0);
    CHECK(vias_after < vias_before);
}

TEST_CASE("Post-legalization refiner improves quarter-turn rotations and pairwise swaps", "[placer]") {
    // 1. Quarter-turn rotation improvement: asymmetric pins pointing away from locked anchors.
    {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 20000.0, 20000.0);
        b.parts.push_back(make_two_pin_part("J_L", 1500.0, 1500.0, "NET_L", "", {2000.0, 10000.0}, true));
        b.parts.push_back(make_two_pin_part("J_R", 1500.0, 1500.0, "NET_R", "", {18000.0, 10000.0}, true));

        // U1 at center with pin 1 (NET_L) on +X and pin 2 (NET_R) on -X (angle 180 reverses it).
        PlacerPart u1;
        u1.ref = "U1";
        u1.pos_um = {10000.0, 10000.0};
        u1.angle_deg = 180.0;  // reversed! pin 1 (-2500) becomes +2500 (near J_R instead of J_L)
        u1.local_courtyard_um = {-3000.0, -3000.0, 3000.0, 3000.0};
        u1.pins.push_back({"1", "NET_L", {-2500.0, 0.0}, 150.0, false});
        u1.pins.push_back({"2", "NET_R", {2500.0, 0.0}, 150.0, false});
        b.parts.push_back(u1);

        const double hpwl_before = compute_weighted_hpwl(b);
        PlacerOptions opts;
        opts.mode = PlacerMode::All;
        opts.max_swap_passes = 4;
        const auto stats = refine_placement(b, {}, opts);
        const double hpwl_after = compute_weighted_hpwl(b);
        CHECK(stats.rotations_improved >= 1);
        CHECK(hpwl_after < hpwl_before - 4000.0);
        CHECK(b.parts[2].angle_deg == Approx(0.0));
        CHECK(verify_placement_legality(b, {}, opts).ok);
    }

    // 2. Pairwise swap improvement: two movable parts placed on wrong sides of two locked connectors.
    {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 24000.0, 12000.0);
        b.parts.push_back(make_two_pin_part("J_L", 1600.0, 1600.0, "NET_A", "", {2000.0, 6000.0}, true));
        b.parts.push_back(make_two_pin_part("J_R", 1600.0, 1600.0, "NET_B", "", {22000.0, 6000.0}, true));

        // Lock walls around two tight pockets so nudging alone cannot cross, forcing a swap!
        b.parts.push_back(make_two_pin_part("WALL", 2000.0, 10000.0, "", "", {12000.0, 6000.0}, true));
        b.parts.push_back(make_two_pin_part("R_A", 2400.0, 2400.0, "NET_A", "NET_A", {17000.0, 6000.0}, false));
        b.parts.push_back(make_two_pin_part("R_B", 2400.0, 2400.0, "NET_B", "NET_B", {7000.0, 6000.0}, false));

        const double hpwl_before = compute_weighted_hpwl(b);
        PlacerOptions opts;
        opts.mode = PlacerMode::All;
        opts.max_swap_passes = 4;
        auto staged = b;
        auto fast = opts;
        fast.fast_legalize = true;
        const auto fast_stats = refine_placement(staged, {}, fast);
        const auto stats = refine_placement(b, {}, opts);
        const double hpwl_after = compute_weighted_hpwl(b);
        CHECK(fast_stats.swaps_improved == stats.swaps_improved);
        CHECK(compute_weighted_hpwl(staged) == hpwl_after);
        for (std::size_t k = 0; k < b.parts.size(); ++k) {
            CHECK(staged.parts[k].pos_um.x == b.parts[k].pos_um.x);
            CHECK(staged.parts[k].pos_um.y == b.parts[k].pos_um.y);
            CHECK(staged.parts[k].angle_deg == b.parts[k].angle_deg);
            CHECK(staged.parts[k].side == b.parts[k].side);
        }
        CHECK(stats.swaps_improved >= 1);
        CHECK(hpwl_after < hpwl_before - 10000.0);
        CHECK(b.parts[3].pos_um.x < 12000.0);
        CHECK(b.parts[4].pos_um.x > 12000.0);
        CHECK(verify_placement_legality(b, {}, opts).ok);
    }
}

TEST_CASE("Side flip, blocker relocation, and overfull board refusal", "[placer]") {
    // 1. Side flip allows placing two large parts on a small board (Front + Back).
    {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 8000.0, 8000.0);
        b.parts.push_back(make_two_pin_part("U1", 6000.0, 6000.0, "N1", "N2", {4000.0, 4000.0}, true));
        b.parts.push_back(make_two_pin_part("U2", 6000.0, 6000.0, "N1", "N2", {20000.0, 4000.0}, false));

        PlacerOptions no_flip;
        no_flip.mode = PlacerMode::All;
        no_flip.allow_side_flip = false;
        const auto r_fail = place_board(b, {}, no_flip);
        CHECK_FALSE(r_fail.ok);
        REQUIRE(r_fail.report.unplaced_parts.size() == 1);
        CHECK(r_fail.report.unplaced_parts[0] == "U2");
        // Unplaceable part retains its staged input pose!
        CHECK(r_fail.board.parts[1].pos_um.x == Approx(20000.0));

        PlacerOptions flip_opts = no_flip;
        flip_opts.allow_side_flip = true;
        const auto r_ok = place_board(b, {}, flip_opts);
        REQUIRE(r_ok.ok);
        CHECK(r_ok.board.parts[1].side == PlacerSide::Back);
        CHECK(r_ok.report.legality.ok);
    }

    // 2. Movable blocker relocation when an early movable part occupies the only slot for a second part.
    {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 10000.0, 6000.0);
        // Two parts of identical 4000x4000 size; U1 placed in middle blocking U2, must relocate!
        auto u1 = make_two_pin_part("U1", 4000.0, 4000.0, "N1", "N2", {5000.0, 3000.0}, false);
        auto u2 = make_two_pin_part("U2", 4000.0, 4000.0, "N1", "N2", {5000.0, 3000.0}, false);
        b.parts = {u1, u2};

        PlacerOptions opts;
        opts.mode = PlacerMode::All;
        opts.courtyard_margin_um = 500.0;
        opts.placement_grid_um = 500.0;
        opts.try_blocker_relocation = true;
        std::vector<std::string> unplaced;
        int relocs = 0;
        const bool ok = legalize_placement(b, {}, opts, b, &unplaced, &relocs);
        REQUIRE(ok);
        CHECK(unplaced.empty());
        CHECK(relocs >= 1);
        CHECK(verify_placement_legality(b, {}, opts).ok);
    }
}

TEST_CASE("Multi-seed routing-score hook selects best routed candidate and detects proxy disagreement",
          "[placer]") {
    // Score comparison ranking tests.
    PlacerRouteScore s_illegal{false, 0, 100, 100, 0, 1000.0, 1000.0};
    PlacerRouteScore s_drc{true, 1, 100, 100, 0, 1000.0, 1000.0};
    PlacerRouteScore s_clean_less{true, 0, 9, 10, 2, 5000.0, 5000.0};
    PlacerRouteScore s_clean_more{true, 0, 10, 10, 5, 8000.0, 8000.0};
    PlacerRouteScore s_clean_fewer_vias{true, 0, 10, 10, 2, 9000.0, 9000.0};
    PlacerRouteScore s_clean_shorter{true, 0, 10, 10, 2, 7000.0, 9000.0};
    PlacerRouteScore s_clean_smooth{true, 0, 10, 10, 2, 7000.0, 6000.0};

    CHECK(placer_route_score_better(s_drc, s_illegal));
    CHECK(placer_route_score_better(s_clean_less, s_drc));
    CHECK(placer_route_score_better(s_clean_more, s_clean_less));
    CHECK(placer_route_score_better(s_clean_fewer_vias, s_clean_more));
    CHECK(placer_route_score_better(s_clean_shorter, s_clean_fewer_vias));
    CHECK(placer_route_score_better(s_clean_smooth, s_clean_shorter));

    PlacerBoard b = make_mixed_signal_board();
    withhold_movable_coordinates(b, PlacerMode::All);

    FloorplanSpec fp;
    std::string err;
    REQUIRE(parse_floorplan_json(make_mixed_signal_floorplan_json(), fp, &err));

    PlacerOptions opts;
    opts.mode = PlacerMode::All;
    opts.seed = 10;
    opts.num_seeds = 4;
    opts.max_global_iters = 60;
    opts.max_swap_passes = 3;

    // First run with default null scorer to find which seed has the best smooth proxy.
    const auto r_default = place_board_with_scorer(b, fp, opts, nullptr);
    REQUIRE(r_default.ok);
    REQUIRE(r_default.report.candidates.size() == 4);
    const std::uint64_t proxy_best_seed = r_default.report.seed;
    const std::uint64_t routed_winner_seed = (proxy_best_seed == 13) ? 11 : 13;

    // Custom scorer (simulating Item 61 full-board routing evaluation) prefers routed_winner_seed.
    auto scorer = [&](const PlacerBoard& cand, std::uint64_t seed) -> PlacerRouteScore {
        PlacerRouteScore sc;
        sc.legal = verify_placement_legality(cand, fp, opts).ok;
        sc.total_connections = 12;
        if (seed == routed_winner_seed) {
            sc.new_drc_violations = 0;
            sc.routed_connections = 12;
            sc.vias = 3;
            sc.wirelength_um = compute_weighted_hpwl(cand) * 1.1;
        } else {
            sc.new_drc_violations = 0;
            sc.routed_connections = 11;
            sc.vias = 6;
            sc.wirelength_um = compute_weighted_hpwl(cand) * 1.2;
        }
        return sc;
    };

    const auto r_routed = place_board_with_scorer(b, fp, opts, scorer);
    REQUIRE(r_routed.ok);
    CHECK(r_routed.report.seed == routed_winner_seed);
    CHECK(r_routed.report.proxy_disagreed_with_routed);
    REQUIRE(r_routed.report.candidates.size() == 4);
    CHECK_THAT(r_routed.report.to_json(), ContainsSubstring("\"proxy_disagreed_with_routed\": true"));
    CHECK_THAT(r_routed.report.to_json(), ContainsSubstring("\"candidates\": ["));

    // Single-seed null-scorer fast path and invalid-board early abort in place_board_with_scorer.
    PlacerOptions single_opts = opts;
    single_opts.num_seeds = 1;
    const auto r_single = place_board_with_scorer(b, fp, single_opts, nullptr);
    CHECK(r_single.ok);

    PlacerBoard invalid_b;
    const auto r_inv = place_board_with_scorer(invalid_b, {}, opts, scorer);
    CHECK_FALSE(r_inv.ok);
    CHECK_FALSE(r_inv.report.error.empty());
}

TEST_CASE("Non-rectangular L-outline, keep_away repulsion, HV clearance, and restricted rotations",
          "[placer]") {
    // Concave L-shaped board outline with central cutout, box-only keepout, outline_margin_um,
    // HV net clearance floor, restricted rotations, and soft keep_away without target boxes.
    PlacerBoard b;
    b.name = "l_shape_hv";
    b.outline_um = {
        {0.0, 0.0},       {40000.0, 0.0},   {40000.0, 18000.0},
        {22000.0, 18000.0}, {22000.0, 32000.0}, {0.0, 32000.0},
    };
    b.cutouts_um.push_back(rect_outline(9000.0, 7000.0, 13000.0, 11000.0));

    // Box-only keepout (empty polygon_um) on Back side, plus Front keepout near center.
    PlacerKeepout back_ko;
    back_ko.name = "back_mech";
    back_ko.kind = PlacerKeepoutKind::FootprintForbid;
    back_ko.side = PlacerSidePreference::Back;
    back_ko.box_um = {2000.0, 2000.0, 6000.0, 6000.0};
    b.keepouts.push_back(back_ko);

    b.keepouts.push_back(PlacerKeepout::from_box(
        "center_forbid", {16000.0, 6000.0, 22000.0, 12000.0},
        PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Front));

    // Power and Analog blocks connected by a net (so wirelength pulls them together),
    // while keep_away separates them without any target_box_um!
    auto p1 = make_two_pin_part("P1", 3000.0, 2400.0, "HV_NET", "LINK", {5000.0, 5000.0});
    p1.allowed_rotations_deg = {0, 180};
    p1.local_keepouts_um.push_back({1500.0, -500.0, 2200.0, 500.0});
    auto p2 = make_two_pin_part("P2", 2400.0, 2000.0, "HV_NET", "GND", {5000.0, 5000.0});
    auto a1 = make_two_pin_part("A1", 2600.0, 2200.0, "LINK", "SENS", {5000.0, 5000.0});
    auto a2 = make_two_pin_part("A2", 2200.0, 1800.0, "SENS", "GND", {5000.0, 5000.0});
    a2.side = PlacerSide::Back;  // stays on back when allow_side_flip == false
    // Padless mechanical fiducial part.
    PlacerPart fid;
    fid.ref = "H1";
    fid.local_courtyard_um = {-800.0, -800.0, 800.0, 800.0};
    fid.pos_um = {5000.0, 5000.0};

    b.parts = {p1, p2, a1, a2, fid};
    b.nets.push_back({"HV_NET", 2.0, 2500.0});
    b.nets.push_back({"LINK", 1.5, 0.0});
    b.nets.push_back({"SENS", 2.0, 0.0});
    b.nets.push_back({"GND", 0.5, 0.0});

    FloorplanSpec fp;
    FloorplanBlock bp, ba;
    bp.name = "pwr";
    bp.domain = "power";
    bp.refs = {"P1", "P2"};
    bp.cohesion_weight = 1.5;
    bp.preferred_side = PlacerSidePreference::Front;
    ba.name = "ana";
    ba.domain = "analog";
    ba.refs = {"A1", "A2"};
    ba.cohesion_weight = 1.5;
    ba.preferred_side = PlacerSidePreference::Back;
    fp.blocks = {bp, ba};
    fp.keep_away.push_back({"pwr", "ana", 6000.0, 4.0, true, {}});
    fp.adjacency.push_back({"pwr", "ana", 0.1, 2000.0, {}});

    withhold_movable_coordinates(b, PlacerMode::All);

    PlacerOptions opts;
    opts.mode = PlacerMode::All;
    opts.outline_margin_um = 500.0;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 0.0;  // exercises 1 um snap fallback
    opts.allow_side_flip = false;
    opts.max_global_iters = 80;
    opts.max_swap_passes = 4;

    const auto res = place_board(b, fp, opts);
    REQUIRE(res.ok);
    CHECK(res.report.legality.ok);
    CHECK(res.report.legality.out_of_bounds_count == 0);
    CHECK(res.report.legality.cutout_collision_count == 0);
    CHECK(res.report.legality.keepout_collision_count == 0);
    CHECK(res.report.legality.clearance_violation_count == 0);
    REQUIRE(res.report.keep_away.size() == 1);
    CHECK(res.report.keep_away[0].satisfied);

    // P1 must honor allowed_rotations_deg = {0, 180}.
    CHECK((res.board.parts[0].angle_deg == Approx(0.0) ||
           res.board.parts[0].angle_deg == Approx(180.0)));
    // Padless part H1 placed cleanly inside L-shaped outline.
    CHECK(is_part_on_board(res.board, res.board.parts[4]));
    // No part sits inside the concave cutout region (x > 22000 && y > 18000).
    for (const auto& part : res.board.parts) {
        CHECK_FALSE((part.pos_um.x > 22000.0 && part.pos_um.y > 18000.0));
    }
}

TEST_CASE("Programmatic FloorplanSpec validation, JSON syntax errors, and failure JSON report",
          "[placer]") {
    std::string err;

    // Programmatic validate_floorplan edge cases.
    {
        FloorplanSpec fp;
        fp.schema_version = 99;
        CHECK_FALSE(validate_floorplan(fp, &err));
    }
    {
        FloorplanSpec fp;
        FloorplanBlock b;
        b.name = "";
        fp.blocks = {b};
        CHECK_FALSE(validate_floorplan(fp, &err));
    }
    {
        FloorplanSpec fp;
        FloorplanBlock b;
        b.name = "blk";
        b.cohesion_weight = -1.0;
        fp.blocks = {b};
        CHECK_FALSE(validate_floorplan(fp, &err));
        b.cohesion_weight = 1.0;
        b.region_weight = std::numeric_limits<double>::quiet_NaN();
        fp.blocks = {b};
        CHECK_FALSE(validate_floorplan(fp, &err));
        b.region_weight = 1.0;
        b.target_box_um = FloorplanBox{10.0, 0.0, 5.0, 10.0};
        fp.blocks = {b};
        CHECK_FALSE(validate_floorplan(fp, &err));
        b.target_box_um.reset();
        b.hard_fence_um = FloorplanBox{0.0, 10.0, 10.0, 5.0};
        fp.blocks = {b};
        CHECK_FALSE(validate_floorplan(fp, &err));
    }
    {
        FloorplanSpec fp;
        FloorplanBlock a, b;
        a.name = "A";
        b.name = "B";
        fp.blocks = {a, b};
        fp.keep_away = {{"NOPE", "B", 100.0, 1.0, false, {}}};
        CHECK_FALSE(validate_floorplan(fp, &err));
        fp.keep_away = {{"A", "B", 0.0, 1.0, false, {}}};
        CHECK_FALSE(validate_floorplan(fp, &err));
        fp.keep_away = {{"A", "B", 100.0, -1.0, false, {}}};
        CHECK_FALSE(validate_floorplan(fp, &err));
        fp.keep_away.clear();
        fp.adjacency = {{"A", "A", 1.0, 0.0, {}}};
        CHECK_FALSE(validate_floorplan(fp, &err));
        fp.adjacency = {{"NOPE", "B", 1.0, 0.0, {}}};
        CHECK_FALSE(validate_floorplan(fp, &err));
        fp.adjacency = {{"A", "B", 1.0, -5.0, {}}};
        CHECK_FALSE(validate_floorplan(fp, &err));
    }

    // Additional strict RFC 8259 parser syntax edge cases.
    FloorplanSpec parsed;
    const std::vector<std::string> syntax_errors = {
        R"({"schema_version": 1, "blocks": [{"name": "a\u12"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "unterminated)",
        R"({"schema_version": 1, "blocks": [{"name": "esc\)",
        R"({123: 1})",
        R"({"schema_version" 1})",
        R"({"schema_version": 1 "blocks": []})",
        R"({"schema_version": 1, "blocks": [1 2]})",
        R"({"schema_version": -})",
        R"({"schema_version": 1e500})",
        R"({"schema_version": tru})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "refs": "not_array"}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "target_box_um": 123}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "target_box_um": {"x0": "no", "y0": 0, "x1": 1, "y1": 1}}]})",
        R"({"schema_version": 1, "blocks": [{"name": ""}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "domain": ""}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "ref_globs": [""]}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "sheet_names": [""]}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "group_names": [""]}]})",
        R"({"schema_version": 1, "blocks": [{"name": "a", "preferred_side": 1}]})",
        R"({"schema_version": 1, "keep_away": [{}]})",
        R"({"schema_version": 1, "blocks":[{"name":"a"},{"name":"b"}], "keep_away": [{"block_a":"a","block_b":"b","min_distance_um":10,"weight":-1}]})",
        R"({"schema_version": 1, "blocks":[{"name":"a"},{"name":"b"}], "keep_away": [{"block_a":"a","block_b":"b","min_distance_um":10,"hard":"no"}]})",
        R"({"schema_version": 1, "adjacency": [{}]})",
        R"({"schema_version": 1, "blocks":[{"name":"a"},{"name":"b"}], "adjacency": [{"block_a":"a","block_b":"b","max_distance_um":-1}]})",
        R"({"schema_version": 1, "blocks": [})",
        R"({"schema_version": 1)",
    };
    for (const auto& bad : syntax_errors) {
        CHECK_FALSE(parse_floorplan_json(bad, parsed, &err));
    }

    // Excessive nesting depth (> 64).
    std::string deep(70, '[');
    deep += std::string(70, ']');
    CHECK_FALSE(parse_floorplan_json(deep, parsed, &err));
    CHECK_THAT(err, ContainsSubstring("depth"));

    // Report to_json with unplaced parts, violations, non-finite double guard, and escaped chars.
    PlacerReport rep;
    rep.ok = false;
    rep.error = "msg \"q\" \\ \b\f\n\r\t\x07";
    rep.unplaced_parts = {"U1", "U2"};
    rep.initial_weighted_hpwl_um = std::numeric_limits<double>::quiet_NaN();
    rep.legality.ok = false;
    rep.legality.out_of_bounds_count = 2;
    rep.legality.violations.push_back({PlacerViolationKind::OutOfBounds, "U1", "", "oob1"});
    rep.legality.violations.push_back({PlacerViolationKind::OutOfBounds, "U2", "", "oob2"});
    const std::string j = rep.to_json();
    CHECK_THAT(j, ContainsSubstring("\\\"q\\\""));
    CHECK_THAT(j, ContainsSubstring("\\u0007"));
    CHECK_THAT(j, ContainsSubstring("\"unplaced_parts\": [\"U1\", \"U2\"]"));
    CHECK_THAT(j, ContainsSubstring("\"out_of_bounds\""));

    // Multi-part blocker relocation + unplaceable rollback on tight board.
    PlacerBoard tight;
    tight.outline_um = rect_outline(0.0, 0.0, 9000.0, 5000.0);
    tight.parts.push_back(make_two_pin_part("A", 3500.0, 3500.0, "N1", "N2", {4500.0, 2500.0}));
    tight.parts.push_back(make_two_pin_part("B", 3500.0, 3500.0, "N1", "N2", {4500.0, 2500.0}));
    tight.parts.push_back(make_two_pin_part("C", 3500.0, 3500.0, "N1", "N2", {25000.0, 2500.0}));
    PlacerOptions tight_opts;
    tight_opts.mode = PlacerMode::All;
    tight_opts.courtyard_margin_um = 500.0;
    tight_opts.placement_grid_um = 500.0;
    const auto r_tight = place_board(tight, {}, tight_opts);
    CHECK_FALSE(r_tight.ok);
    REQUIRE(r_tight.report.unplaced_parts.size() == 1);
    CHECK_THAT(r_tight.report.to_json(), ContainsSubstring("unable to legally place"));
}

TEST_CASE("PlacerMode::Missing legalize_placement separates overlapping post-global parts", "[placer]") {
    PlacerBoard staged_ref;
    staged_ref.name = "missing_overlap_regression";
    staged_ref.outline_um = rect_outline(0.0, 0.0, 30000.0, 20000.0);

    // Fixed on-board anchor (not explicitly locked, but initially on-board).
    staged_ref.parts.push_back(make_two_pin_part("U1", 4000.0, 3000.0, "N1", "GND", {6000.0, 10000.0}, false));
    // Two initially off-board parts to be placed under PlacerMode::Missing.
    staged_ref.parts.push_back(make_two_pin_part("R1", 3000.0, 2000.0, "N1", "N2", {40000.0, 10000.0}, false));
    staged_ref.parts.push_back(make_two_pin_part("R2", 3000.0, 2000.0, "N2", "GND", {45000.0, 10000.0}, false));

    // Simulate post-global-placement state where both off-board parts landed inside the outline
    // at identical overlapping coordinates.
    PlacerBoard post_global = staged_ref;
    post_global.parts[1].pos_um = {18000.0, 10000.0};
    post_global.parts[2].pos_um = {18000.0, 10000.0};

    PlacerOptions opts;
    opts.mode = PlacerMode::Missing;
    opts.courtyard_margin_um = 500.0;
    opts.placement_grid_um = 500.0;

    std::vector<std::string> unplaced;
    int relocs = 0;
    std::string err;
    REQUIRE(legalize_placement(post_global, {}, opts, staged_ref, &unplaced, &relocs, &err));
    CHECK(unplaced.empty());
    CHECK(err.empty());

    // U1 stayed at its reference pose; R1 and R2 were legally separated without overlap.
    CHECK(post_global.parts[0].pos_um.x == Approx(6000.0));
    CHECK(post_global.parts[0].pos_um.y == Approx(10000.0));
    const PlacerLegalityReport leg = verify_placement_legality(post_global, {}, opts, &staged_ref);
    CHECK(leg.ok);
    CHECK(leg.courtyard_overlap_count == 0);
    CHECK(leg.locked_part_moved_count == 0);

    // Full place_board() in Missing mode also succeeds cleanly and keeps U1 untouched.
    const PlacerResult full = place_board(staged_ref, {}, opts);
    CHECK(full.ok);
    CHECK(full.report.movable_parts == 2);
    CHECK(full.report.placed_parts == 2);
    CHECK(full.report.unplaced_parts.empty());
    CHECK(full.report.legality.ok);
    CHECK(full.board.parts[0].pos_um.x == Approx(6000.0));
    CHECK(full.board.parts[0].pos_um.y == Approx(10000.0));
}


TEST_CASE("The grid preserves placement order on large synthetic boards", "[placer][item96]") {
    for (int n : {500, 1000, 2000}) {
        PlacerBoard input;
        const int rows = n / 50;
        input.outline_um = rect_outline(-25000, -15000, 175000, -15000 + 4000.0 * rows);
        for (int i = 0; i < n; ++i) {
            PlacerPart p;
            p.ref = "R" + std::to_string(i);
            p.allowed_rotations_deg = {0};
            const int row = i / 50;
            p.pos_um = {-23000 + 4000.0 * (i % 50), -13000 + 4000.0 * row};
            p.locked = i % 2 == 0;
            p.pins.push_back({"1", "N" + std::to_string(i / 2), {}, 100, false});
            input.parts.push_back(p);
        }
        PlacerOptions opt;
        opt.max_global_iters = 4;
        PlacementPairCounts first;
        auto place = [&](PlacerBoard b, PlacementPairCounts& counts) {
            REQUIRE(run_global_placement(b, {}, opt, nullptr, nullptr, &counts));
            REQUIRE(legalize_placement(b, {}, opt, input, nullptr, nullptr, nullptr, &counts));
            REQUIRE(verify_placement_legality(b, {}, opt, &input).ok);
            std::map<std::string, std::pair<double, double>> poses;
            for (const auto& part : b.parts) poses[part.ref] = {part.pos_um.x, part.pos_um.y};
            return poses;
        };
        const auto a = place(input, first);
        CAPTURE(n, first.density, first.legalizer);
        CHECK(first.density > 0);
        CHECK(first.density < static_cast<std::uint64_t>(n) * (n - 1) * opt.max_global_iters / 20);
        CHECK(first.legalizer > 0);
        CHECK(first.legalizer < static_cast<std::uint64_t>(n) * 500);
        std::reverse(input.parts.begin(), input.parts.end());
        PlacementPairCounts second;
        const auto b = place(input, second);
        CHECK(a == b);
        CHECK(first.density == second.density);
        CHECK(first.legalizer == second.legalizer);
    }
}

TEST_CASE("The grid includes remote pads and footprint keepouts", "[placer][item96]") {
    PlacerBoard b;
    b.outline_um = rect_outline(0, 0, 100000, 100000);
    for (int i = 0; i < 100; ++i) {
        PlacerPart p;
        p.ref = "U" + std::to_string(i);
        const int row = i / 10;
        p.pos_um = {2000 + 10000.0 * (i % 10), 2000 + 10000.0 * row};
        p.locked = true;
        b.parts.push_back(p);
    }
    b.parts[55].locked = false;
    b.parts[55].allowed_rotations_deg = {0};
    SECTION("The fixed pad projects beyond the courtyard") {
        b.parts[0].pins.push_back({"1", "HV", {46800, 50000}, 200, true});
        b.parts[55].pins.push_back({"1", "LV", {}, 200, false});
        b.nets.push_back({"HV", 1, 3000});
    }
    SECTION("The local keepout projects beyond the courtyard") {
        b.parts[0].local_keepouts_um.push_back({49500, 49500, 50500, 50500});
    }
    const auto ref = b;
    REQUIRE_FALSE(verify_placement_legality(b).ok);
    REQUIRE(legalize_placement(b, {}, {}, ref));
    CHECK(verify_placement_legality(b).ok);
}

TEST_CASE("Connector intent overrides a block target and never moves a locked socket",
          "[placer][connector]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 30000, 20000);
    auto socket = make_two_pin_part("J1", 2000, 2000, "", "", {35000, 12000});
    socket.local_courtyard_um.y0 = -4000;  // the mating face points down
    auto fixed = socket;
    fixed.ref = "J2";
    fixed.locked = true;
    fixed.pos_um = {8123.456789, 9765.432109};
    fixed.angle_deg = -17.125;
    fixed.side = PlacerSide::Back;
    board.parts = {socket, fixed};

    FloorplanSpec fp;
    std::string error;
    REQUIRE(parse_floorplan_json(R"({
        "schema_version":1,
        "blocks":[{"name":"io","refs":["J1"],
                   "target_box_um":{"x0":0,"y0":5000,"x1":4000,"y1":15000}}],
        "connectors":[{"ref":"J1","edge":"right"},{"ref":"J2","edge":"top"}]
    })", fp, &error));
    const auto placed = place_board(board, fp);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    const auto& moved = placed.board.parts[0];
    CHECK(moved.angle_deg == 90.0);
    CHECK(placer_part_courtyard_world(moved).x1 > 30000);
    const auto& kept = placed.board.parts[1];
    const auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
    CHECK(bits(kept.pos_um.x) == bits(fixed.pos_um.x));
    CHECK(bits(kept.pos_um.y) == bits(fixed.pos_um.y));
    CHECK(bits(kept.angle_deg) == bits(fixed.angle_deg));
    CHECK(kept.side == fixed.side);
}

TEST_CASE("Block regions select all four edges and preserve the copper gap", "[placer][connector]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 30000, 20000);
    auto part = make_two_pin_part("J3", 2000, 2000, "", "", {35000, 12000});
    part.local_body_um = {-1000, -1000, 4000, 1000};
    part.angle_deg = 270;
    PlacerOptions opt;
    opt.copper_to_edge_um = 423;
    opt.allow_side_flip = true;
    opt.mode = PlacerMode::Missing;
    struct Case {
        FloorplanBox region;
        std::string edge;
        int angle;
    };
    for (const Case& c : std::vector<Case>{
             {{26000, 4000, 30000, 16000}, "right", 0},
             {{4000, 16000, 26000, 20000}, "top", 90},
             {{0, 4000, 4000, 16000}, "left", 180},
             {{4000, 0, 26000, 4000}, "bottom", 270}}) {
        FloorplanBlock block;
        block.ref_globs = {"J*"};
        block.name = "ports";
        block.target_box_um = c.region;
        FloorplanSpec fp;
        fp.blocks.push_back(block);
        for (auto side : {PlacerSide::Front, PlacerSide::Back}) {
            CAPTURE(c.edge, side);
            part.side = side;
            board.parts = {part};
            const auto result = place_board(board, fp, opt);
            INFO(result.report.to_json());
            REQUIRE(result.ok);
            REQUIRE(result.report.connectors.size() == 1);
            const auto& decision = result.report.connectors.front();
            CHECK(decision.edge == c.edge);
            CHECK(decision.reason == "target_box:ports");
            CHECK(decision.rotation_reason == "outward");
            const auto& p = result.board.parts.front();
            CHECK(p.side == side);
            CHECK(p.angle_deg == (c.angle + (side == PlacerSide::Back ? 180 : 0)) % 360);
            const Vec2 pad = placer_part_pin_world(p, p.pins.back());
            const double gap = std::min({pad.x, 30000 - pad.x, pad.y, 20000 - pad.y}) - 150;
            CHECK(gap == Approx(673));
            auto wrong = result.board;
            wrong.parts.front().angle_deg += 90;
            CHECK_FALSE(verify_placement_legality(wrong, fp, opt, &board).ok);
        }
    }
}

TEST_CASE("Connector rotations use the allowed quarter turns on the selected side",
          "[placer][connector]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 30000, 20000);
    board.parts = {make_two_pin_part("J1", 2000, 2000, "", "", {35000, 12000})};
    auto& part = board.parts.front();
    part.local_body_um = {-1000, -1000, 4000, 1000};
    FloorplanSpec fp;
    fp.connectors.push_back({"J1", "right", std::nullopt, {}});
    part.allowed_rotations_deg = {360};
    const auto placed = place_board(board, fp);
    REQUIRE(placed.ok);
    auto equivalent = placed.board;
    equivalent.parts.front().angle_deg = -360;
    CHECK(verify_placement_legality(equivalent, fp, {}, &board).ok);

    part.allowed_rotations_deg = {45};
    CHECK_FALSE(place_board(board, fp).ok);
    part.allowed_rotations_deg = {-180};
    CHECK_FALSE(place_board(board, fp).ok);
    PlacerOptions options;
    options.allow_side_flip = true;
    const auto flipped = place_board(board, fp, options);
    REQUIRE(flipped.ok);
    CHECK(flipped.board.parts.front().side == PlacerSide::Back);
    CHECK(flipped.board.parts.front().angle_deg == 180);
    CHECK(flipped.board.parts.front().pos_um.x == Approx(28400));
    part.allow_side_flip = false;
    CHECK_FALSE(place_board(board, fp, options).ok);
    part.allow_side_flip = true;
    part.local_body_um = {-1000, -1000, 1000, 4000};
    // An X mirror cannot reverse a vertical face.
    part.allowed_rotations_deg = {90};
    CHECK_FALSE(place_board(board, fp, options).ok);
}

TEST_CASE("Connector slots honor mechanical edges and attached pins",
          "[placer][connector][layout_checks]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 30000, 20000);
    board.parts = {make_two_pin_part("J1", 2000, 2000, "", "", {35000, 10000}),
                   make_two_pin_part("U1", 2000, 2000, "", "", {5000, 4000}, true)};
    board.parts.front().local_courtyard_um.x1 = 4000;
    FloorplanSpec fp;
    REQUIRE(parse_floorplan_json(R"({
        "schema_version":1,
        "part_rules":[{"ref":"J1","board_edge":"west","edge_margin_mm":0},
                      {"ref":"J1","attach_to_pin":"U1.1","max_distance_mm":2.1}]
    })", fp));
    const auto result = place_board(board, fp);
    INFO(result.report.to_json());
    REQUIRE(result.ok);
    REQUIRE(result.report.connectors.size() == 1);
    CHECK(result.report.connectors.front().reason == "part_rule:west");
    CHECK(result.board.parts.front().angle_deg == 180);
    CHECK(evaluate_part_floorplan_rules(result.board, fp).ok);
    auto wrong = result.board;
    wrong.parts.front().pos_um.y = 12000;
    CHECK_FALSE(verify_placement_legality(wrong, fp, {}, &board).ok);
    fp.connectors.push_back({"J1", "right", std::nullopt, {}});
    CHECK_FALSE(place_board(board, fp).ok);
    fp.connectors.front().edge = "left";
    fp.part_rules.back().max_distance_mm = 1;
    CHECK_FALSE(place_board(board, fp).ok);

    // The connector takes its slot first. Enforce the distance when U1 gets a pose.
    board.parts.back().locked = false;
    fp.part_rules.back().max_distance_mm = 2.1;
    const auto movable_anchor = place_board(board, fp);
    REQUIRE(movable_anchor.ok);
    CHECK(evaluate_part_floorplan_rules(movable_anchor.board, fp).ok);

    // The second part can also select a pin on the connector as its anchor.
    fp.part_rules.back().ref = "U1";
    fp.part_rules.back().attach_to_part = "J1";
    fp.part_rules.back().attach_to_pin = "1";
    const auto attached = place_board(board, fp);
    REQUIRE(attached.ok);
    CHECK(evaluate_part_floorplan_rules(attached.board, fp).ok);
}

TEST_CASE("Mechanical edge names and fixed points select the connector pose off grid",
          "[placer][connector][layout_checks]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 30000, 20000);
    board.parts = {make_two_pin_part("J1", 2000, 2000, "", "", {35000, 10000})};
    board.parts.front().local_body_um = {-1000, -1000, 4000, 1000};
    struct Case {
        std::string edge;
        Vec2 position;
        int angle;
    };
    for (const auto& c : std::vector<Case>{{"east", {28400, 6123}, 0},
                                           {"north", {6123, 18400}, 90},
                                           {"west", {1600, 6123}, 180},
                                           {"south", {6123, 1600}, 270}}) {
        CAPTURE(c.edge);
        FloorplanSpec fp;
        auto& rule = fp.part_rules.emplace_back();
        rule.ref = "J1";
        rule.board_edge = c.edge;
        rule.fixed_point_um = c.position;
        const auto result = place_board(board, fp);
        REQUIRE(result.ok);
        CHECK(result.board.parts.front().angle_deg == c.angle);
        CHECK(result.board.parts.front().pos_um.x == Approx(c.position.x));
        CHECK(result.board.parts.front().pos_um.y == Approx(c.position.y));
    }
}

TEST_CASE("Connector exceptions and conflicting constraints", "[placer][connector]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 30000, 20000);
    board.parts = {make_two_pin_part("J1", 2000, 2000, "", "", {12000, 10000})};
    auto& p = board.parts.front();
    p.angle_deg = 270;
    p.local_courtyard_um.x1 = 3500;
    FloorplanSpec fp;
    PlacerOptions opt;
    SECTION("Missing and Off preserve the original pose even with a stated edge") {
        fp.connectors.push_back({"J1", "left", 0, {}});
        for (auto mode : {PlacerMode::Missing, PlacerMode::Off}) {
            opt.mode = mode;
            const auto r = place_board(board, fp, opt);
            REQUIRE(r.ok);
            CHECK(r.board.parts[0].pos_um.x == p.pos_um.x);
            CHECK(r.board.parts[0].pos_um.y == p.pos_um.y);
            CHECK(r.board.parts[0].angle_deg == p.angle_deg);
            CHECK(r.report.connectors.empty());
        }
    }
    SECTION("Vertical headers keep the angle and skip edge placement") {
        p.footprint = "Connector_PinHeader_2.54mm:PinHeader_1x02_Vertical";
        const auto r = place_board(board);
        REQUIRE(r.ok);
        CHECK(r.board.parts[0].angle_deg == p.angle_deg);
        REQUIRE(r.report.connectors.size() == 1);
        CHECK(r.report.connectors.front().edge.empty());
        CHECK_THAT(r.report.to_json(), ContainsSubstring("vertical_header"));
    }
    SECTION("A button with a connector reference has no edge constraint") {
        p.footprint = "Button_Switch_THT:SW_PUSH";
        const auto r = place_board(board);
        REQUIRE(r.ok);
        CHECK(r.report.connectors.empty());
        CHECK(r.board.parts[0].pos_um.x > 5000);
    }
    SECTION("Explicit angle wins over a detected mating face") {
        fp.connectors.push_back({"J1", "bottom", 0, {}});
        const auto r = place_board(board, fp);
        REQUIRE(r.ok);
        CHECK(r.board.parts[0].angle_deg == 0);
        CHECK(r.board.parts[0].pos_um.y == Approx(900));
    }
    SECTION("An offset body inside the copper field has no outward extension") {
        p.local_body_um = {-500, -100, 350, 100};
        const auto r = place_board(board);
        REQUIRE(r.ok);
        REQUIRE(r.report.connectors.size() == 1);
        CHECK(r.report.connectors.front().rotation_reason == "no_unique_face");
        CHECK(r.board.parts.front().angle_deg == 270);
    }
    SECTION("A part without copper cannot silently accept a stated edge") {
        p.pins.clear();
        fp.connectors.push_back({"J1", "right", std::nullopt, {}});
        const auto r = place_board(board, fp);
        REQUIRE_FALSE(r.ok);
        CHECK_THAT(r.report.error, ContainsSubstring("no copper pads"));
    }
    SECTION("A forbidden rotation cannot pass the verifier") {
        p.allowed_rotations_deg = {0};
        fp.connectors.push_back({"J1", "left", std::nullopt, {}});
        CHECK_FALSE(place_board(board, fp).ok);
    }
    SECTION("Invalid connector dimensions fail before placement") {
        p.local_body_um.x1 = std::numeric_limits<double>::infinity();
        CHECK_FALSE(validate_placer_board(board, opt));
        p.local_body_um = {};
        opt.copper_to_edge_um = -1;
        CHECK_FALSE(validate_placer_board(board, opt));
    }
    SECTION("A full edge keepout does not permit a silent fallback") {
        fp.connectors.push_back({"J1", "right", std::nullopt, {}});
        board.keepouts.push_back(PlacerKeepout::from_box("wall", {27000, 0, 30000, 20000}));
        const auto r = place_board(board, fp);
        CHECK_FALSE(r.ok);
        CHECK(r.report.unplaced_parts == std::vector<std::string>{"J1"});
    }
    SECTION("An opt-out permits a central hard fence") {
        FloorplanBlock b;
        b.name = "center";
        b.refs = {"J1"};
        b.hard_fence_um = FloorplanBox{5000, 5000, 25000, 15000};
        fp.blocks.push_back(b);
        CHECK_FALSE(place_board(board, fp).ok);
        fp.connectors.push_back({"J1", "none", std::nullopt, {}});
        const auto r = place_board(board, fp);
        CHECK(r.ok);
        CHECK(r.report.connectors.empty());
    }
    SECTION("The board center gives a deterministic edge when there is no region") {
        const auto r = place_board(board);
        REQUIRE(r.ok);
        REQUIRE(r.report.connectors.size() == 1);
        CHECK(r.report.connectors[0].reason == "board_center");
        CHECK(r.report.connectors[0].edge == "top");
    }
}

TEST_CASE("Floorplan connector rules reject invalid input", "[placer][connector]") {
    FloorplanSpec fp;
    for (const auto* invalid : {R"({})", R"([1])", R"([{"ref":"J1"}])",
             R"([{"ref":"","edge":"top"}])", R"([{"ref":"J1","edge":"north"}])",
             R"([{"ref":"J1","edge":"left","typo":1}])",
             R"([{"ref":"J1","edge":"left","angle_deg":45}])",
             R"([{"ref":"J1","edge":"left","angle_deg":360}])",
             R"([{"ref":"J1","edge":"none","angle_deg":0}])",
             R"([{"ref":"J1","edge":"left"},{"ref":"J1","edge":"top"}])"}) {
        CAPTURE(invalid);
        CHECK_FALSE(parse_floorplan_json(std::string(R"({"schema_version":1,"connectors":)") +
                                         invalid + "}", fp));
    }
    PlacerBoard empty;
    empty.outline_um = rect_outline(0, 0, 30000, 20000);
    fp.connectors = {{"J9", "left", std::nullopt, {}}};
    CHECK_FALSE(check_floorplan_feasibility(empty, fp).ok);
}

TEST_CASE("Connector clearance includes the cutout rim and the full outline", "[placer][connector]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 30000, 20000);
    board.parts = {make_two_pin_part("J1", 2000, 2000, "", "", {35000, 10000})};
    FloorplanSpec fp;
    fp.connectors.push_back({"J1", "right", 0, {}});
    const auto placed = place_board(board, fp);
    REQUIRE(placed.ok);
    CHECK(placed.board.parts[0].pos_um.x == Approx(28400));

    SECTION("Only the selected edge can cross the fabrication outline") {
        auto wrong = placed.board;
        auto& p = wrong.parts.front();
        p.local_body_um = {-1000, -2000, 5000, 2000};
        p.pos_um.y = 1500;
        CHECK_FALSE(verify_placement_legality(wrong, fp).ok);
        p.pos_um.y = 3500;
        CHECK(verify_placement_legality(wrong, fp).ok);
        wrong.cutouts_um.push_back(rect_outline(29700, 5100, 29900, 5300));
        CHECK_FALSE(verify_placement_legality(wrong, fp).ok);
    }
    SECTION("A cutout can be too close without touching the courtyard") {
        // The pad bounds start at 27550. The first rim leaves exactly 750 um.
        board.cutouts_um.push_back(rect_outline(26000, 100, 26800, 19900));
        CHECK(place_board(board, fp).ok);
        board.cutouts_um.front() = rect_outline(26000, 100, 27200, 19900);
        auto wrong = placed.board;
        wrong.cutouts_um = board.cutouts_um;
        CHECK_FALSE(verify_placement_legality(wrong, fp, {}, &board).ok);
        CHECK_FALSE(place_board(board, fp).ok);
    }
    SECTION("A recess blocks the middle of the selected side") {
        board.outline_um = {{0, 0}, {30000, 0}, {30000, 5000}, {25000, 5000},
                            {25000, 15000}, {30000, 15000}, {30000, 20000}, {0, 20000}};
        const auto result = place_board(board, fp);
        REQUIRE(result.ok);
        auto wrong = result.board;
        const double y = wrong.parts[0].pos_um.y;
        CHECK((y <= 4000 || y >= 16000));
        wrong.parts[0].pos_um.y = 10000;
        CHECK_FALSE(verify_placement_legality(wrong, fp, {}, &board).ok);
    }
    SECTION("A single point at the right extreme sets the gap from the slanted sides") {
        board.outline_um = {{0, 0}, {25000, 0}, {30000, 10000}, {25000, 20000}, {0, 20000}};
        const auto result = place_board(board, fp);
        INFO(result.report.to_json());
        REQUIRE(result.ok);
        CHECK(result.report.legalizer_pass == "exact");
        // The straight rule puts the part at 28400. There the copper is too close.
        auto wrong = result.board;
        CHECK(wrong.parts[0].pos_um.x < 28400);
        wrong.parts[0].pos_um.x = 28400;
        CHECK_FALSE(verify_placement_legality(wrong, fp, {}, &board).ok);
        wrong.parts[0].pos_um.x = result.board.parts[0].pos_um.x - 10;
        CHECK_FALSE(verify_placement_legality(wrong, fp, {}, &board).ok);
    }
    SECTION("A connector cannot go behind a narrow strip of board") {
        // A slot from the top leaves a strip of 1000 um at the right edge.
        board.outline_um = {{0, 0}, {30000, 0}, {30000, 20000}, {29000, 20000},
                            {29000, 100}, {26000, 100}, {26000, 20000}, {0, 20000}};
        const auto result = place_board(board, fp);
        CHECK_FALSE(result.ok);
        REQUIRE(result.report.no_legal_position.size() == 1);
        CHECK(result.report.no_legal_position[0].ref == "J1");
        CHECK(result.report.no_legal_position[0].reason ==
              "no legal position on the right edge with only the fixed parts");
    }
    SECTION("Equal extensions on two axes do not determine an angle") {
        auto& p = board.parts.front();
        p.local_body_um = {-850, -150, 2850, 2150};
        p.angle_deg = 90;
        fp.connectors.front().angle_deg.reset();
        const auto result = place_board(board, fp);
        REQUIRE(result.ok);
        REQUIRE(result.report.connectors.size() == 1);
        CHECK(result.report.connectors.front().rotation_reason == "no_unique_face");
        CHECK(result.board.parts.front().angle_deg == 90);
    }
}

TEST_CASE("Local swap passes preserve connector mating faces and edge clearance",
          "[placer][connector]") {
    const auto make_socket = [](const std::string& ref, const std::string& bus_net, Vec2 pos,
                                double angle_deg, double half_x = 850.0, double half_y = 850.0) {
        PlacerPart p;
        p.ref = ref;
        p.footprint = "Connector_USB:USB_C_Receptacle";
        p.local_courtyard_um = {-1000.0, -1000.0, 4000.0, 1000.0};
        p.local_body_um = {-1000.0, -1000.0, 4000.0, 1000.0};
        p.local_copper_um = {-half_x, -half_y, half_x, half_y};
        p.pos_um = pos;
        p.angle_deg = angle_deg;
        // Put the bus net on the outer pin so an inward turn would shorten the bus.
        p.pins.push_back({"1", "", {-half_x + 150.0, 0.0}, 150.0, false});
        p.pins.push_back({"2", bus_net, {half_x - 150.0, 0.0}, 150.0, false});
        return p;
    };

    PlacerOptions opt;
    opt.mode = PlacerMode::All;
    opt.max_swap_passes = 8;
    opt.copper_to_edge_um = 500.0;
    opt.allow_side_flip = true;

    SECTION("Same-edge bus swaps exchange sockets and keep outward faces and gap") {
        PlacerBoard board;
        board.outline_um = rect_outline(0, 0, 30000, 20000);
        // Right edge normal position = 30000 - (500 + 250) - 850 = 28400.
        board.parts = {
            make_socket("J1", "BUS_A", {28400.0, 15000.0}, 0.0),
            make_socket("J2", "BUS_B", {28400.0, 5000.0}, 0.0),
            make_two_pin_part("U1", 2000.0, 2000.0, "BUS_A", "", {5000.0, 5000.0}, true),
            make_two_pin_part("U2", 2000.0, 2000.0, "BUS_B", "", {5000.0, 15000.0}, true),
        };
        board.nets = {{"BUS_A", 10.0, 0.0}, {"BUS_B", 10.0, 0.0}};
        FloorplanSpec fp;
        fp.connectors.push_back({"J1", "right", std::nullopt, {}});
        fp.connectors.push_back({"J2", "right", std::nullopt, {}});

        REQUIRE(verify_placement_legality(board, fp, opt).ok);
        const auto stats = refine_placement(board, fp, opt);
        CHECK(stats.swaps_improved >= 1);
        CHECK(board.parts[0].pos_um.y < board.parts[1].pos_um.y);
        for (std::size_t idx : {std::size_t{0}, std::size_t{1}}) {
            const auto& p = board.parts[idx];
            CHECK(p.side == PlacerSide::Front);
            CHECK(p.angle_deg == 0.0);
            CHECK(p.pos_um.x == Approx(28400.0));
            const Vec2 outer_pad = placer_part_pin_world(p, p.pins.back());
            CHECK(30000.0 - outer_pad.x - 150.0 == Approx(750.0));
        }
        CHECK(verify_placement_legality(board, fp, opt).ok);
    }

    SECTION("Cross-edge bus pull cannot swap connectors between opposite or adjacent edges") {
        PlacerBoard opp;
        opp.outline_um = rect_outline(0, 0, 30000, 20000);
        // Left edge normal = 750 + 850 = 1600 (angle 180). Right edge normal = 28400 (angle 0).
        opp.parts = {
            make_socket("J1", "BUS_R", {1600.0, 10000.0}, 180.0),
            make_socket("J2", "BUS_L", {28400.0, 10000.0}, 0.0),
            make_two_pin_part("U1", 2000.0, 2000.0, "BUS_R", "", {24000.0, 10000.0}, true),
            make_two_pin_part("U2", 2000.0, 2000.0, "BUS_L", "", {6000.0, 10000.0}, true),
        };
        opp.nets = {{"BUS_R", 10.0, 0.0}, {"BUS_L", 10.0, 0.0}};
        FloorplanSpec fp_opp;
        fp_opp.connectors.push_back({"J1", "left", std::nullopt, {}});
        fp_opp.connectors.push_back({"J2", "right", std::nullopt, {}});

        REQUIRE(verify_placement_legality(opp, fp_opp, opt).ok);
        const auto opp_stats = refine_placement(opp, fp_opp, opt);
        CHECK(opp_stats.swaps_improved == 0);
        CHECK(opp.parts[0].pos_um.x == Approx(1600.0));
        CHECK(opp.parts[0].angle_deg == 180.0);
        CHECK(opp.parts[1].pos_um.x == Approx(28400.0));
        CHECK(opp.parts[1].angle_deg == 0.0);
        CHECK(verify_placement_legality(opp, fp_opp, opt).ok);

        PlacerBoard adj;
        adj.outline_um = rect_outline(0, 0, 30000, 20000);
        // Top edge normal = 20000 - 750 - 850 = 18400 (angle 90).
        adj.parts = {
            make_socket("J1", "BUS_T", {1600.0, 10000.0}, 180.0),
            make_socket("J2", "BUS_L", {15000.0, 18400.0}, 90.0),
            make_two_pin_part("U1", 2000.0, 2000.0, "BUS_T", "", {15000.0, 15000.0}, true),
            make_two_pin_part("U2", 2000.0, 2000.0, "BUS_L", "", {5000.0, 10000.0}, true),
        };
        adj.nets = {{"BUS_T", 10.0, 0.0}, {"BUS_L", 10.0, 0.0}};
        FloorplanSpec fp_adj;
        fp_adj.connectors.push_back({"J1", "left", std::nullopt, {}});
        fp_adj.connectors.push_back({"J2", "top", std::nullopt, {}});

        REQUIRE(verify_placement_legality(adj, fp_adj, opt).ok);
        const auto adj_stats = refine_placement(adj, fp_adj, opt);
        CHECK(adj_stats.swaps_improved == 0);
        CHECK(adj.parts[0].pos_um.x == Approx(1600.0));
        CHECK(adj.parts[0].angle_deg == 180.0);
        CHECK(adj.parts[1].pos_um.y == Approx(18400.0));
        CHECK(adj.parts[1].angle_deg == 90.0);
        CHECK(verify_placement_legality(adj, fp_adj, opt).ok);
    }

    SECTION("Same-edge swaps cannot violate edge or cutout clearance for deeper or wider copper") {
        PlacerBoard depth_board;
        depth_board.outline_um = rect_outline(0, 0, 30000, 20000);
        // J1 needs x = 27750 (half_x = 1500); J2 needs x = 28650 (half_x = 600).
        auto j1 = make_socket("J1", "BUS_A", {27750.0, 15000.0}, 0.0, 1500.0, 800.0);
        j1.local_courtyard_um = {-1600.0, -1000.0, 4500.0, 1000.0};
        j1.local_body_um = j1.local_courtyard_um;
        auto j2 = make_socket("J2", "BUS_B", {28650.0, 5000.0}, 0.0, 600.0, 800.0);
        depth_board.parts = {
            j1,
            j2,
            make_two_pin_part("U1", 2000.0, 2000.0, "BUS_A", "", {5000.0, 5000.0}, true),
            make_two_pin_part("U2", 2000.0, 2000.0, "BUS_B", "", {5000.0, 15000.0}, true),
        };
        depth_board.nets = {{"BUS_A", 10.0, 0.0}, {"BUS_B", 10.0, 0.0}};
        FloorplanSpec fp;
        fp.connectors.push_back({"J1", "right", std::nullopt, {}});
        fp.connectors.push_back({"J2", "right", std::nullopt, {}});

        REQUIRE(verify_placement_legality(depth_board, fp, opt).ok);
        const auto depth_stats = refine_placement(depth_board, fp, opt);
        CHECK(depth_stats.swaps_improved == 0);
        CHECK(depth_board.parts[0].pos_um.x == Approx(27750.0));
        CHECK(depth_board.parts[0].angle_deg == 0.0);
        CHECK(depth_board.parts[1].pos_um.x == Approx(28650.0));
        CHECK(depth_board.parts[1].angle_deg == 0.0);
        CHECK(verify_placement_legality(depth_board, fp, opt).ok);

        PlacerBoard cut_board;
        cut_board.outline_um = rect_outline(0, 0, 30000, 20000);
        // Two cutouts bracket J2 at y = 5000 with exactly 750 um to J2 copper (half_y = 400).
        // Taller J1 copper (half_y = 1000) needs 3500 um between cutouts and cannot fit.
        cut_board.cutouts_um.push_back(rect_outline(26000.0, 2000.0, 29900.0, 3850.0));
        cut_board.cutouts_um.push_back(rect_outline(26000.0, 6150.0, 29900.0, 7500.0));
        auto wide = make_socket("J1", "BUS_A", {28400.0, 15000.0}, 0.0, 850.0, 1000.0);
        wide.local_courtyard_um = {-1000.0, -1100.0, 4000.0, 1100.0};
        wide.local_body_um = wide.local_courtyard_um;
        auto narrow = make_socket("J2", "BUS_B", {28400.0, 5000.0}, 0.0, 850.0, 400.0);
        narrow.local_courtyard_um = {-1000.0, -500.0, 4000.0, 500.0};
        narrow.local_body_um = narrow.local_courtyard_um;
        cut_board.parts = {
            wide,
            narrow,
            make_two_pin_part("U1", 2000.0, 2000.0, "BUS_A", "", {5000.0, 5000.0}, true),
            make_two_pin_part("U2", 2000.0, 2000.0, "BUS_B", "", {5000.0, 15000.0}, true),
        };
        cut_board.nets = {{"BUS_A", 10.0, 0.0}, {"BUS_B", 10.0, 0.0}};

        REQUIRE(verify_placement_legality(cut_board, fp, opt).ok);
        const auto cut_stats = refine_placement(cut_board, fp, opt);
        CHECK(cut_stats.swaps_improved == 0);
        CHECK(cut_board.parts[0].pos_um.y > cut_board.parts[1].pos_um.y);
        CHECK(cut_board.parts[0].angle_deg == 0.0);
        CHECK(cut_board.parts[1].angle_deg == 0.0);
        CHECK(verify_placement_legality(cut_board, fp, opt).ok);
    }

    SECTION("Full placement with swap passes keeps derived connectors outward and clear") {
        PlacerBoard board;
        board.outline_um = rect_outline(0, 0, 30000, 20000);
        board.parts = {
            make_socket("J1", "BUS_R", {35000.0, 15000.0}, 90.0),
            make_socket("J2", "BUS_L", {35000.0, 5000.0}, 270.0),
            make_two_pin_part("U1", 2000.0, 2000.0, "BUS_R", "", {24000.0, 15000.0}, true),
            make_two_pin_part("U2", 2000.0, 2000.0, "BUS_L", "", {6000.0, 5000.0}, true),
        };
        board.nets = {{"BUS_R", 10.0, 0.0}, {"BUS_L", 10.0, 0.0}};
        FloorplanSpec fp;
        FloorplanBlock left_blk;
        left_blk.name = "west";
        left_blk.refs = {"J1"};
        left_blk.target_box_um = FloorplanBox{0.0, 4000.0, 4000.0, 16000.0};
        FloorplanBlock right_blk;
        right_blk.name = "east";
        right_blk.refs = {"J2"};
        right_blk.target_box_um = FloorplanBox{26000.0, 4000.0, 30000.0, 16000.0};
        fp.blocks = {left_blk, right_blk};

        const auto placed = place_board(board, fp, opt);
        INFO(placed.report.to_json());
        REQUIRE(placed.ok);
        CHECK(placed.board.parts[0].pos_um.x == Approx(1600.0));
        CHECK(placed.board.parts[0].angle_deg == 180.0);
        CHECK(placed.board.parts[1].pos_um.x == Approx(28400.0));
        CHECK(placed.board.parts[1].angle_deg == 0.0);
        CHECK(verify_placement_legality(placed.board, fp, opt, &board).ok);
    }
}

namespace {

// Plan item 299: a curved outline as a polygon with `n` sides.
std::vector<Vec2> round_outline(double r, int n = 72) {
    std::vector<Vec2> out;
    for (int i = 0; i < n; ++i) {
        const double a = 2.0 * 3.14159265358979323846 * i / n;
        out.push_back({r + r * std::cos(a), r + r * std::sin(a)});
    }
    return out;
}

// Check the result without the verifier of the placer.
void check_fit(const PlacerBoard& board, double margin) {
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& p = board.parts[i];
        const Box a = placer_part_courtyard_world(p);
        CAPTURE(p.ref, a.x0, a.y0, a.x1, a.y1);
        if (p.ref.front() != 'J') {
            for (const Vec2 c : {Vec2{a.x0, a.y0}, Vec2{a.x1, a.y0}, Vec2{a.x1, a.y1}, Vec2{a.x0, a.y1}}) {
                for (std::size_t k = 0; k < board.outline_um.size(); ++k) {
                    // The outlines in these tests are convex and counterclockwise.
                    const Vec2 u = board.outline_um[k];
                    const Vec2 v = board.outline_um[(k + 1) % board.outline_um.size()];
                    CHECK((v.x - u.x) * (c.y - u.y) - (v.y - u.y) * (c.x - u.x) >= -1.0);
                }
            }
        }
        for (std::size_t j = i + 1; j < board.parts.size(); ++j) {
            const auto& q = board.parts[j];
            if (q.side != p.side) continue;
            const Box b = placer_part_courtyard_world(q);
            const double dx = std::max({b.x0 - a.x1, a.x0 - b.x1, 0.0});
            const double dy = std::max({b.y0 - a.y1, a.y0 - b.y1, 0.0});
            CAPTURE(q.ref);
            CHECK((std::max(b.x0 - a.x1, a.x0 - b.x1) >= -1e-3 || std::max(b.y0 - a.y1, a.y0 - b.y1) >= -1e-3));
            CHECK(std::hypot(dx, dy) >= margin - 1e-3);
        }
    }
}

double copper_gap_to_outline(const PlacerBoard& board, const PlacerPart& part) {
    double gap = std::numeric_limits<double>::infinity();
    Box pads{1e18, 1e18, -1e18, -1e18};
    for (const auto& pin : part.pins) {
        const Vec2 w = placer_part_pin_world(part, pin);
        pads.x0 = std::min(pads.x0, w.x - pin.pad_radius_um);
        pads.y0 = std::min(pads.y0, w.y - pin.pad_radius_um);
        pads.x1 = std::max(pads.x1, w.x + pin.pad_radius_um);
        pads.y1 = std::max(pads.y1, w.y + pin.pad_radius_um);
    }
    // Sample the outline: a second method that does not use the solver.
    for (std::size_t k = 0; k < board.outline_um.size(); ++k) {
        const Vec2 u = board.outline_um[k];
        const Vec2 v = board.outline_um[(k + 1) % board.outline_um.size()];
        for (int s = 0; s <= 2000; ++s) {
            const Vec2 p = u + (v - u) * (s / 2000.0);
            const double dx = std::max({pads.x0 - p.x, p.x - pads.x1, 0.0});
            const double dy = std::max({pads.y0 - p.y, p.y - pads.y1, 0.0});
            gap = std::min(gap, std::hypot(dx, dy));
        }
    }
    return gap;
}

std::map<std::string, std::vector<double>> poses_by_ref(const PlacerBoard& board) {
    std::map<std::string, std::vector<double>> out;
    for (const auto& p : board.parts) {
        out[p.ref] = {p.pos_um.x, p.pos_um.y, p.angle_deg, p.side == PlacerSide::Back ? 1.0 : 0.0};
    }
    return out;
}

}  // namespace

TEST_CASE("A round board takes its parts and its edge connectors", "[placer][item299]") {
    PlacerBoard board;
    board.outline_um = round_outline(10000);
    for (int i = 0; i < 4; ++i) {
        auto j = make_two_pin_part("J" + std::to_string(i + 1), 4000, 3000, "N" + std::to_string(i), "GND",
                                   {30000, 1000.0 * i});
        j.local_body_um = {-2000, -1500, 3500, 1500};
        board.parts.push_back(j);
    }
    for (int i = 0; i < 9; ++i) {
        board.parts.push_back(make_two_pin_part("U" + std::to_string(i + 1), 2600, 2000,
                                                "N" + std::to_string(i % 4), "GND", {30000, 5000}));
    }
    const auto placed = place_board(board);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    CHECK(placed.report.legalizer_pass != "nearest");
    CHECK(placed.report.no_legal_position.empty());
    CHECK(placed.report.legality.courtyard_overlap_area_um2 == 0.0);
    CHECK(placed.report.legality.out_of_bounds_count == 0);
    check_fit(placed.board, 250);
    REQUIRE(placed.report.connectors.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        // The gap is 500 um plus 250 um. A whole micrometre can add one to it.
        const double gap = copper_gap_to_outline(placed.board, placed.board.parts[i]);
        CHECK(gap >= 750 - 1e-3);
        CHECK(gap <= 752);
    }

    // The order of the parts in the file does not change a pose.
    auto reversed = board;
    std::reverse(reversed.parts.begin(), reversed.parts.end());
    CHECK(poses_by_ref(place_board(reversed).board) == poses_by_ref(placed.board));
    CHECK(poses_by_ref(place_board(board).board) == poses_by_ref(placed.board));
}

TEST_CASE("Parts that use 85 percent of the board get legal positions", "[placer][item299]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 20000, 20000);
    double area = 0;
    auto add = [&](int count, double w, double h) {
        for (int i = 0; i < count; ++i) {
            const std::size_t n = board.parts.size();
            board.parts.push_back(make_two_pin_part("U" + std::to_string(n + 1), w, h,
                                                    "N" + std::to_string(n % 5), "GND", {30000, 0}));
            area += w * h;
        }
    };
    add(17, 4000, 4000);
    add(8, 4000, 2000);
    add(1, 2000, 2000);
    REQUIRE(area == Approx(0.85 * 20000 * 20000));
    PlacerOptions opt;
    opt.courtyard_margin_um = 0;
    const auto placed = place_board(board, {}, opt);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    CHECK(placed.report.legalizer_pass == "repack");
    CHECK(placed.report.legality.courtyard_overlap_area_um2 == 0.0);
    check_fit(placed.board, 0);

    // Four more large parts need more area than the board has. The report names each
    // part that does not fit and gives the reason.
    add(4, 4000, 4000);
    const auto full = place_board(board, {}, opt);
    CHECK_FALSE(full.ok);
    REQUIRE_FALSE(full.report.unplaced_parts.empty());
    REQUIRE(full.report.no_legal_position.size() == full.report.unplaced_parts.size());
    for (std::size_t i = 0; i < full.report.unplaced_parts.size(); ++i) {
        CHECK_THAT(full.report.error, ContainsSubstring(full.report.unplaced_parts[i]));
        CHECK(full.report.no_legal_position[i].reason ==
              "fits on the board alone, but not with the other movable parts");
    }
}

TEST_CASE("An automatic connector can use another edge but a stated one cannot", "[placer][item299]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 12000, 9000);
    for (int i = 1; i <= 4; ++i) {
        auto j = make_two_pin_part("J" + std::to_string(i), 3000, 5000, "", "", {20000, 0});
        j.local_body_um = {-1500, -2500, 2500, 2500};
        board.parts.push_back(j);
    }
    const auto placed = place_board(board);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    check_fit(placed.board, 250);
    REQUIRE(placed.report.connectors.size() == 4);
    std::map<std::string, int> edges;
    int alternate = 0;
    for (const auto& c : placed.report.connectors) {
        ++edges[c.edge];
        if (c.reason == "alternate_edge") ++alternate;
    }
    CHECK(edges.size() > 1);
    CHECK(alternate > 0);
    CHECK_THAT(placed.report.to_json(), ContainsSubstring("alternate_edge"));

    FloorplanSpec fp;
    for (const auto& p : board.parts) fp.connectors.push_back({p.ref, "right", std::nullopt, {}});
    const auto stated = place_board(board, fp);
    CHECK_FALSE(stated.ok);
    REQUIRE(stated.report.no_legal_position.size() == 3);
    for (const auto& p : stated.report.no_legal_position) {
        CHECK(p.reason == "fits on the right edge alone, but not with the other movable parts");
    }
    for (const auto& c : stated.report.connectors) {
        CHECK(c.edge == "right");
        CHECK(c.reason == "explicit");
    }
}

TEST_CASE("The exact pass finds a gap that is not on the grid", "[placer][item299]") {
    // Only one position is free: x = 11337, y = 7411, in a window of 2000 x 2000 um.
    const Box hole{10337, 6411, 12337, 8411};
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 20000, 15000);
    PlacerOptions opt;
    opt.courtyard_margin_um = 0;
    FloorplanSpec fp;
    auto part = make_two_pin_part("U1", 2000, 2000, "A", "B", {30000, 0});
    const std::vector<Box> walls{{0, 0, hole.x0, 15000}, {hole.x1, 0, 20000, 15000},
                                 {hole.x0, 0, hole.x1, hole.y0}, {hole.x0, hole.y1, hole.x1, 15000}};
    auto add_fixed = [&](PlacerSide side) {
        for (std::size_t i = 0; i < walls.size(); ++i) {
            PlacerPart f;
            f.ref = "F" + std::to_string(i);
            f.locked = true;
            f.side = side;
            f.local_courtyard_um = walls[i];
            board.parts.push_back(f);
        }
    };
    SECTION("Between fixed parts") { add_fixed(PlacerSide::Front); }
    SECTION("A vertical header between fixed parts") {
        add_fixed(PlacerSide::Front);
        part.ref = "J1";
        part.footprint = "Connector_PinHeader_2.54mm:PinHeader_1x02_Vertical";
    }
    SECTION("Between fixed parts on the back side") {
        add_fixed(PlacerSide::Back);
        for (auto& f : board.parts) f.local_courtyard_um = {-f.local_courtyard_um.x1, f.local_courtyard_um.y0,
                                                            -f.local_courtyard_um.x0, f.local_courtyard_um.y1};
        part.side = PlacerSide::Back;
    }
    SECTION("Between board keepouts") {
        for (std::size_t i = 0; i < walls.size(); ++i) {
            board.keepouts.push_back(PlacerKeepout::from_box("k" + std::to_string(i), walls[i]));
        }
    }
    SECTION("Between keepouts that a fixed part owns") {
        PlacerPart f;
        f.ref = "F1";
        f.locked = true;
        f.local_courtyard_um = {0, 0, 1000, 1000};
        f.local_keepouts_um = walls;
        board.parts.push_back(f);
    }
    SECTION("Between exclusive fences") {
        for (std::size_t i = 0; i < walls.size(); ++i) {
            FloorplanBlock b;
            b.name = "b" + std::to_string(i);
            b.refs = {"F" + std::to_string(i)};
            b.hard_fence_um = FloorplanBox{walls[i].x0, walls[i].y0, walls[i].x1, walls[i].y1};
            b.hard_fence_exclusive = true;
            fp.blocks.push_back(b);
            PlacerPart f;
            f.ref = b.refs.front();
            f.locked = true;
            f.pos_um = {(walls[i].x0 + walls[i].x1) / 2, (walls[i].y0 + walls[i].y1) / 2};
            f.local_courtyard_um = {-100, -100, 100, 100};
            board.parts.push_back(f);
        }
    }
    SECTION("In a hard fence of the same size") {
        FloorplanBlock b;
        b.name = "home";
        b.refs = {"U1"};
        b.hard_fence_um = FloorplanBox{hole.x0, hole.y0, hole.x1, hole.y1};
        fp.blocks.push_back(b);
    }
    board.parts.push_back(part);
    const auto placed = place_board(board, fp, opt);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    CHECK(placed.board.parts.back().pos_um.x == Approx(11337));
    CHECK(placed.board.parts.back().pos_um.y == Approx(7411));

    // A part that is 2 um too large has no position. The report says so.
    board.parts.back().local_courtyard_um = {-1001, -1001, 1001, 1001};
    const auto none = place_board(board, fp, opt);
    CHECK_FALSE(none.ok);
    if (none.report.feasibility.ok) {
        REQUIRE(none.report.no_legal_position.size() == 1);
        CHECK(none.report.no_legal_position[0].ref == part.ref);
        CHECK(none.report.no_legal_position[0].reason == "no legal position on the board with only the fixed parts");
    }
}

TEST_CASE("The exact pass goes past a pad that hits a cutout in a legal courtyard row", "[placer][item299]") {
    // The board is 5000 um wide. The pads reach past the courtyard, so that the first
    // columns of each row are legal for the courtyard and not for the copper.
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 5000, 2004);
    auto part = make_two_pin_part("U1", 2000, 2000, "A", "B", {-9000, 0});
    part.pins[0].local_pos_um = {-1400, 0};
    part.pins[0].pad_radius_um = 600;
    board.parts = {part};
    const auto placed = place_board(board);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    const Vec2 pad = placer_part_pin_world(placed.board.parts[0], placed.board.parts[0].pins[0]);
    CHECK(pad.x >= 600);
    CHECK(pad.x <= 4400);
}

TEST_CASE("The placer report gives the overlap area and the unplaced parts", "[placer][item299]") {
    PlacerBoard board;
    board.outline_um = rect_outline(0, 0, 20000, 20000);
    // The overlap is 500 x 1000 um. The third part is only closer than the margin.
    board.parts = {make_two_pin_part("U1", 2000, 2000, "", "", {5000, 5000}),
                   make_two_pin_part("U2", 2000, 2000, "", "", {6500, 6000}),
                   make_two_pin_part("U3", 2000, 2000, "", "", {8600, 6000})};
    const auto rep = verify_placement_legality(board);
    CHECK(rep.courtyard_overlap_count == 1);
    CHECK(rep.courtyard_gap_count == 1);
    CHECK(rep.courtyard_overlap_area_um2 == Approx(500.0 * 1000.0));

    board.parts = {make_two_pin_part("U1", 30000, 30000, "", "", {5000, 5000})};
    const auto placed = place_board(board);
    CHECK_FALSE(placed.ok);
    CHECK(placed.report.error == "unable to legally place 1 part(s): U1");
    const std::string text = placed.report.to_json();
    INFO(text);
    detail::JsonValue json;
    std::string why;
    REQUIRE(detail::StrictJsonParser(text).parse(json, why));
    CHECK_THAT(text, ContainsSubstring("\"legalizer_pass\": \"nearest\""));
    CHECK_THAT(text, ContainsSubstring("\"courtyard_overlap_area_um2\": 0"));
    CHECK_THAT(text, ContainsSubstring("\"no_legal_position\": [{\"ref\": \"U1\", \"reason\": "
                                       "\"no legal position on the board with only the fixed parts\"}]"));
}

TEST_CASE("Item 352: shared refs, empty ref, graphics without pads, locked duplicate, and UUID rules",
          "[placer][item352]") {
    auto make_board_with_dups = []() {
        PlacerBoard b;
        b.from_kicad_pcb = true;
        b.outline_um = rect_outline(0.0, 0.0, 40000.0, 30000.0);

        // Two anchor parts on opposite sides.
        auto u1 = make_two_pin_part("U1", 3000.0, 3000.0, "NET_A", "GND", {6000.0, 15000.0});
        u1.uuid = "u-u1";
        u1.locked = true;
        auto u2 = make_two_pin_part("U2", 3000.0, 3000.0, "NET_B", "GND", {34000.0, 15000.0});
        u2.uuid = "u-u2";
        u2.locked = true;

        // Two parts sharing reference "TP4" on different nets.
        auto tp4_a = make_two_pin_part("TP4", 2000.0, 2000.0, "NET_A", "GND", {50000.0, 5000.0});
        tp4_a.uuid = "u-tp4-a";
        auto tp4_b = make_two_pin_part("TP4", 2000.0, 2000.0, "NET_B", "GND", {50000.0, 10000.0});
        tp4_b.uuid = "u-tp4-b";

        // Two parts sharing reference "TP5": one locked on-board, one unlocked off-board.
        auto tp5_lock = make_two_pin_part("TP5", 2000.0, 2000.0, "NET_A", "GND", {20000.0, 24000.0});
        tp5_lock.uuid = "u-tp5-locked";
        tp5_lock.locked = true;
        auto tp5_free = make_two_pin_part("TP5", 2000.0, 2000.0, "NET_B", "GND", {50000.0, 15000.0});
        tp5_free.uuid = "u-tp5-free";

        // Empty reference part with connected pads (movable).
        auto empty_conn = make_two_pin_part("", 2000.0, 2000.0, "NET_A", "NET_B", {50000.0, 20000.0});
        empty_conn.uuid = "u-empty-conn";

        // Two padless graphics sharing "G***" inside board (must NOT move; kept as obstacles).
        PlacerPart g1;
        g1.ref = "G***";
        g1.uuid = "u-logo-1";
        g1.local_courtyard_um = {-1500.0, -1500.0, 1500.0, 1500.0};
        g1.pos_um = {20000.0, 15000.0};
        PlacerPart g2;
        g2.ref = "G***";
        g2.uuid = "u-logo-2";
        g2.local_courtyard_um = {-1500.0, -1500.0, 1500.0, 1500.0};
        g2.pos_um = {20000.0, 8000.0};

        // Empty-reference padless graphic (must NOT move).
        PlacerPart g_empty;
        g_empty.ref = "";
        g_empty.uuid = "u-empty-graphic";
        g_empty.local_courtyard_um = {-1000.0, -1000.0, 1000.0, 1000.0};
        g_empty.pos_um = {12000.0, 6000.0};

        b.parts = {u1, u2, tp4_a, tp4_b, tp5_lock, tp5_free, empty_conn, g1, g2, g_empty};
        return b;
    };

    PlacerOptions opts;
    opts.mode = PlacerMode::All;
    opts.seed = 7;

    SECTION("Places shared/empty connected parts, keeps locked duplicate and padless graphics fixed") {
        const PlacerBoard b = make_board_with_dups();
        const PlacerResult res = place_board(b, {}, opts);
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        CHECK(res.report.legality.ok);
        CHECK(res.report.movable_parts == 4);  // tp4_a, tp4_b, tp5_free, empty_conn
        CHECK(res.report.placed_parts == 4);
        CHECK(res.report.identity_notes.empty());

        auto find_by_uuid = [&](const std::string& u) -> const PlacerPart& {
            for (const auto& p : res.board.parts) {
                if (p.uuid == u) return p;
            }
            FAIL("missing uuid " << u);
            return res.board.parts[0];
        };

        // Locked duplicate and padless graphics did not move.
        CHECK(find_by_uuid("u-tp5-locked").pos_um.x == Approx(20000.0));
        CHECK(find_by_uuid("u-tp5-locked").pos_um.y == Approx(24000.0));
        CHECK(find_by_uuid("u-logo-1").pos_um.x == Approx(20000.0));
        CHECK(find_by_uuid("u-logo-1").pos_um.y == Approx(15000.0));
        CHECK(find_by_uuid("u-logo-2").pos_um.x == Approx(20000.0));
        CHECK(find_by_uuid("u-logo-2").pos_um.y == Approx(8000.0));
        CHECK(find_by_uuid("u-empty-graphic").pos_um.x == Approx(12000.0));
        CHECK(find_by_uuid("u-empty-graphic").pos_um.y == Approx(6000.0));

        // Movable parts placed on board and clear of graphics obstacles.
        CHECK(is_part_on_board(res.board, find_by_uuid("u-tp4-a")));
        CHECK(is_part_on_board(res.board, find_by_uuid("u-tp4-b")));
        CHECK(is_part_on_board(res.board, find_by_uuid("u-tp5-free")));
        CHECK(is_part_on_board(res.board, find_by_uuid("u-empty-conn")));
        CHECK(find_by_uuid("u-tp4-a").pos_um.x < find_by_uuid("u-tp4-b").pos_um.x);

        // Input order permutation gives identical positions per UUID and identical JSON.
        PlacerBoard rev = b;
        std::reverse(rev.parts.begin(), rev.parts.end());
        const PlacerResult res_rev = place_board(rev, {}, opts);
        REQUIRE(res_rev.ok);
        CHECK(res.report.to_json() == res_rev.report.to_json());
        for (const auto& p : res.board.parts) {
            bool found = false;
            for (const auto& q : res_rev.board.parts) {
                if (q.uuid == p.uuid) {
                    found = true;
                    CHECK(p.pos_um.x == q.pos_um.x);
                    CHECK(p.pos_um.y == q.pos_um.y);
                    CHECK(p.angle_deg == q.angle_deg);
                    CHECK(p.side == q.side);
                }
            }
            CHECK(found);
        }
    }

    SECTION("Floorplan rule naming shared reference is ambiguous and ignored with conflicting UUIDs") {
        const PlacerBoard b = make_board_with_dups();
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "bad_shared";
        blk.refs = {"TP4"};
        blk.hard_fence_um = FloorplanBox{2000.0, 2000.0, 14000.0, 12000.0};
        fp.blocks.push_back(blk);

        const PlacerResult res = place_board(b, fp, opts);
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        REQUIRE_FALSE(res.report.ambiguous_rules.empty());
        CHECK_THAT(res.report.ambiguous_rules.front(), ContainsSubstring("TP4"));
        CHECK_THAT(res.report.ambiguous_rules.front(), ContainsSubstring("u-tp4-a"));
        CHECK_THAT(res.report.ambiguous_rules.front(), ContainsSubstring("u-tp4-b"));
        CHECK_THAT(res.report.to_json(), ContainsSubstring("\"ambiguous_rules\""));
        // Applied to no part: block resolved 0 members.
        REQUIRE(res.report.blocks.size() == 1);
        CHECK(res.report.blocks[0].member_count == 0);
    }

    SECTION("Floorplan rule naming explicit UUID targets only that duplicate") {
        const PlacerBoard b = make_board_with_dups();
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "tp4_b_fence";
        blk.refs = {"u-tp4-b"};
        blk.hard_fence_um = FloorplanBox{26000.0, 2000.0, 38000.0, 11000.0};
        fp.blocks.push_back(blk);

        const PlacerResult res = place_board(b, fp, opts);
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        CHECK(res.report.ambiguous_rules.empty());
        REQUIRE(res.report.blocks.size() == 1);
        CHECK(res.report.blocks[0].member_count == 1);
        CHECK(res.report.blocks[0].hard_fence_satisfied);

        for (const auto& p : res.board.parts) {
            if (p.uuid == "u-tp4-b") {
                CHECK(p.pos_um.x >= 26000.0);
                CHECK(p.pos_um.x <= 38000.0);
                CHECK(p.pos_um.y >= 2000.0);
                CHECK(p.pos_um.y <= 11000.0);
            }
        }
    }

    SECTION("Missing UUID and two equal UUIDs fall back to reference and file order and state this") {
        PlacerBoard b;
        b.from_kicad_pcb = true;
        b.outline_um = rect_outline(0.0, 0.0, 30000.0, 20000.0);

        auto r1 = make_two_pin_part("R1", 2000.0, 2000.0, "N1", "GND", {40000.0, 5000.0});
        r1.uuid = "";  // missing UUID
        r1.source_order = 0;
        auto r2a = make_two_pin_part("R2", 2000.0, 2000.0, "N1", "GND", {40000.0, 10000.0});
        r2a.uuid = "dup-uuid-99";
        r2a.source_order = 1;
        auto r2b = make_two_pin_part("R2", 2000.0, 2000.0, "N2", "GND", {40000.0, 15000.0});
        r2b.uuid = "dup-uuid-99";  // equal UUID
        r2b.source_order = 2;

        b.parts = {r1, r2a, r2b};
        const PlacerResult res = place_board(b, {}, opts);
        const std::string j = res.report.to_json();
        INFO(j);
        REQUIRE(res.ok);
        CHECK(res.report.placed_parts == 3);
        REQUIRE(res.report.identity_notes.size() == 3);
        CHECK_THAT(j, ContainsSubstring("\"identity_notes\""));
        CHECK_THAT(j, ContainsSubstring("has no UUID"));
        CHECK_THAT(j, ContainsSubstring("shares duplicate UUID 'dup-uuid-99'"));
    }
}

// ---------------------------------------------------------------------------
// Wave 94 Plan Item 1107: Global fiducial corner seeding, unpulled-part
// outline containment, and fiducial clearance enforcement.
// ---------------------------------------------------------------------------

namespace {

PlacerPart make_fiducial_part(const std::string& ref, Vec2 pos,
                              const std::string& pad_prop,
                              bool locked = false,
                              double pad_radius_um = 500.0,
                              double cy_half_um = 1500.0,
                              PlacerSide side = PlacerSide::Front) {
    PlacerPart p;
    p.ref = ref;
    p.footprint = (pad_prop == "pad_prop_fiducial_loc")
                      ? "Fiducial:Fiducial_0.5mm_Local"
                      : "Fiducial:Fiducial_1mm_Mask2mm";
    p.value = "Fiducial";
    p.local_courtyard_um = {-cy_half_um, -cy_half_um, cy_half_um, cy_half_um};
    p.pos_um = pos;
    p.locked = locked;
    p.side = side;
    PlacerPin pin;
    pin.name = "";
    pin.net_name = "";
    pin.local_pos_um = {0.0, 0.0};
    pin.pad_radius_um = pad_radius_um;
    pin.pad_side = side;
    pin.pad_property = pad_prop;
    p.pins.push_back(std::move(pin));
    return p;
}

std::string make_fiducial_kicad_pcb(bool custom_cu_clr, double cu_clr_mm,
                                    bool custom_mask_margin, double mask_margin_mm,
                                    bool unplaced_heap = false,
                                    int global_fid_count = 2,
                                    bool include_local_and_locked = false) {
    std::ostringstream os;
    os << "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
          "  (layers\n"
          "    (0 \"F.Cu\" signal)\n"
          "    (2 \"B.Cu\" signal)\n"
          "    (31 \"F.CrtYd\" user)\n"
          "    (32 \"B.CrtYd\" user)\n"
          "    (37 \"F.SilkS\" user)\n"
          "    (38 \"F.Mask\" user)\n"
          "    (39 \"B.Mask\" user)\n"
          "    (44 \"Edge.Cuts\" user)\n"
          "  )\n"
          "  (setup\n"
          "    (pad_to_mask_clearance 0)\n"
          "  )\n"
          "  (net 0 \"\")\n"
          "  (net 1 \"SIG_A\")\n"
          "  (net 2 \"GND\")\n"
          "  (gr_rect (start 0 0) (end 60 40) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n";

    // Two locked endpoints for SIG_A / GND on opposite sides of the board.
    os << "  (footprint \"Resistor_SMD:R_0603\" (locked yes) (layer \"F.Cu\") (at 10 20)\n"
          "    (uuid \"11070000-0000-4000-8000-000000000001\")\n"
          "    (property \"Reference\" \"R1\" (at 0 -1.5) (layer \"F.SilkS\"))\n"
          "    (property \"Value\" \"10k\" (at 0 1.5) (layer \"F.Fab\"))\n"
          "    (fp_rect (start -1.5 -0.8) (end 1.5 0.8) (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n"
          "    (pad \"1\" smd rect (at -0.8 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Mask\") (net 1 \"SIG_A\") (uuid \"11070000-0000-4000-8000-000000000101\"))\n"
          "    (pad \"2\" smd rect (at 0.8 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Mask\") (net 2 \"GND\") (uuid \"11070000-0000-4000-8000-000000000102\"))\n"
          "  )\n";
    os << "  (footprint \"Resistor_SMD:R_0603\" (locked yes) (layer \"F.Cu\") (at 50 20)\n"
          "    (uuid \"11070000-0000-4000-8000-000000000002\")\n"
          "    (property \"Reference\" \"R2\" (at 0 -1.5) (layer \"F.SilkS\"))\n"
          "    (property \"Value\" \"10k\" (at 0 1.5) (layer \"F.Fab\"))\n"
          "    (fp_rect (start -1.5 -0.8) (end 1.5 0.8) (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n"
          "    (pad \"1\" smd rect (at -0.8 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Mask\") (net 1 \"SIG_A\") (uuid \"11070000-0000-4000-8000-000000000201\"))\n"
          "    (pad \"2\" smd rect (at 0.8 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Mask\") (net 2 \"GND\") (uuid \"11070000-0000-4000-8000-000000000202\"))\n"
          "  )\n";

    auto emit_fid = [&](const std::string& ref, const std::string& uuid_suffix, double x, double y,
                        const std::string& prop, bool locked) {
        os << "  (footprint \"Fiducial:Fiducial_1mm_Mask2mm\" " << (locked ? "(locked yes) " : "")
           << "(layer \"F.Cu\") (at " << x << " " << y << ")\n"
           << "    (uuid \"11070000-0000-4000-8000-00000000" << uuid_suffix << "\")\n"
           << "    (property \"Reference\" \"" << ref << "\" (at 0 -2) (layer \"F.SilkS\"))\n"
           << "    (property \"Value\" \"Fiducial\" (at 0 2) (layer \"F.Fab\"))\n"
           << "    (fp_rect (start -1.5 -1.5) (end 1.5 1.5) (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n"
           << "    (pad \"\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\" \"F.Mask\")"
           << " (property " << prop << ")";
        if (custom_cu_clr) os << " (clearance " << cu_clr_mm << ")";
        if (custom_mask_margin) os << " (solder_mask_margin " << mask_margin_mm << ")";
        os << " (uuid \"11070000-0000-4000-8000-00000001" << uuid_suffix << "\"))\n"
           << "  )\n";
    };

    if (unplaced_heap) {
        for (int i = 0; i < global_fid_count; ++i) {
            emit_fid("FID" + std::to_string(i + 1), "100" + std::to_string(i),
                     80.0 + 5.0 * i, 10.0, "pad_prop_fiducial_glob", false);
        }
        // Zero-net movable mechanical pad and logo in off-board heap.
        os << "  (footprint \"TestPoint:TestPoint_Pad_1.0mm\" (layer \"F.Cu\") (at 85 20)\n"
              "    (uuid \"11070000-0000-4000-8000-000000002001\")\n"
              "    (property \"Reference\" \"TP1\" (at 0 -1.5) (layer \"F.SilkS\"))\n"
              "    (property \"Value\" \"TP\" (at 0 1.5) (layer \"F.Fab\"))\n"
              "    (fp_rect (start -1.0 -1.0) (end 1.0 1.0) (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n"
              "    (pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\" \"F.Mask\") (uuid \"11070000-0000-4000-8000-000000012001\"))\n"
              "  )\n";
        os << "  (footprint \"Symbol:Logo_Small\" (layer \"F.Cu\") (at 92 20)\n"
              "    (uuid \"11070000-0000-4000-8000-000000002002\")\n"
              "    (property \"Reference\" \"LOGO1\" (at 0 -2) (layer \"F.SilkS\"))\n"
              "    (property \"Value\" \"Logo\" (at 0 2) (layer \"F.Fab\"))\n"
              "    (fp_rect (start -1.5 -1.5) (end 1.5 1.5) (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n"
              "  )\n";
    } else {
        // Place FID1 directly on the straight path between R1(10,20) and R2(50,20) at (30,20).
        emit_fid("FID1", "1000", 30.0, 20.0, "pad_prop_fiducial_glob", true);
    }

    if (include_local_and_locked) {
        emit_fid("FID_LOCKED", "3001", 18.0, 12.0, "pad_prop_fiducial_glob", true);
        emit_fid("FID_LOC", "3002", 24.0, 26.0, "pad_prop_fiducial_loc", false);
    }

    os << ")\n";
    return os.str();
}

}  // namespace

TEST_CASE("item1107: 2-fiducial opposite-diagonal and 3-fiducial non-collinear corner seeding",
          "[placer][fiducials][item1107]") {
    SECTION("2 unlocked global fiducials from off-board heap land on opposite diagonals at 4 mm inset") {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 60000.0, 40000.0);
        b.parts.push_back(make_two_pin_part("R1", 3000.0, 1600.0, "N1", "GND", {80000.0, 5000.0}));
        b.parts.push_back(make_two_pin_part("R2", 3000.0, 1600.0, "N1", "GND", {85000.0, 5000.0}));
        b.parts.push_back(make_fiducial_part("FID1", {80000.0, 20000.0}, "pad_prop_fiducial_glob"));
        b.parts.push_back(make_fiducial_part("FID2", {86000.0, 20000.0}, "pad_prop_fiducial_glob"));

        PlacerOptions opts;
        opts.mode = PlacerMode::All;
        opts.seed = 7;
        const PlacerResult res = place_board(b, {}, opts);
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        REQUIRE(res.report.legality.ok);

        const PlacerPart* f1 = nullptr;
        const PlacerPart* f2 = nullptr;
        for (const auto& p : res.board.parts) {
            if (p.ref == "FID1") f1 = &p;
            if (p.ref == "FID2") f2 = &p;
        }
        REQUIRE(f1 != nullptr);
        REQUIRE(f2 != nullptr);

        // Opposite corners (4 mm, 4 mm) and (56 mm, 36 mm) within grid step.
        CHECK(f1->pos_um.x == Approx(4000.0).margin(500.0));
        CHECK(f1->pos_um.y == Approx(4000.0).margin(500.0));
        CHECK(f2->pos_um.x == Approx(56000.0).margin(500.0));
        CHECK(f2->pos_um.y == Approx(36000.0).margin(500.0));
        CHECK(norm(f2->pos_um - f1->pos_um) > 55000.0);

        REQUIRE(res.report.fiducials.size() == 2);
        CHECK(res.report.fiducials[0].action == "placed_corner");
        CHECK(res.report.fiducials[1].action == "placed_corner");
        CHECK(res.report.fiducials[0].corner == "bottom_left");
        CHECK(res.report.fiducials[1].corner == "top_right");
        CHECK_THAT(res.report.to_json(), ContainsSubstring("\"fiducials\""));
    }

    SECTION("3 unlocked global fiducials land at 3 asymmetric non-collinear corners with configurable inset") {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 80000.0, 50000.0);
        // Place a locked mounting hole near (6 mm, 6 mm) to verify obstacle avoidance at corners.
        PlacerPart mh;
        mh.ref = "MH1";
        mh.locked = true;
        mh.pos_um = {6000.0, 6000.0};
        mh.local_courtyard_um = {-3000.0, -3000.0, 3000.0, 3000.0};
        b.parts.push_back(mh);
        b.parts.push_back(make_two_pin_part("R1", 3000.0, 1600.0, "N1", "GND", {95000.0, 5000.0}));
        b.parts.push_back(make_two_pin_part("R2", 3000.0, 1600.0, "N1", "GND", {100000.0, 5000.0}));
        b.parts.push_back(make_fiducial_part("FID1", {95000.0, 15000.0}, "pad_prop_fiducial_glob"));
        b.parts.push_back(make_fiducial_part("FID2", {100000.0, 15000.0}, "pad_prop_fiducial_glob"));
        b.parts.push_back(make_fiducial_part("FID3", {105000.0, 15000.0}, "pad_prop_fiducial_glob"));

        PlacerOptions opts;
        opts.mode = PlacerMode::All;
        opts.fiducial_rail_inset_um = 6000.0;
        const PlacerResult res = place_board(b, {}, opts);
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        REQUIRE(res.report.legality.ok);

        std::vector<Vec2> fpos;
        for (const auto& p : res.board.parts) {
            if (p.ref == "FID1" || p.ref == "FID2" || p.ref == "FID3") fpos.push_back(p.pos_um);
        }
        REQUIRE(fpos.size() == 3);
        const double tri_area_um2 = 0.5 * std::abs(cross(fpos[1] - fpos[0], fpos[2] - fpos[0]));
        // Non-collinear triangle spanning the board corners (~0.5 * 68mm * 38mm = 1292 mm^2).
        CHECK(tri_area_um2 > 800e6);
        // Must pick the 3 unobstructed corners (top_right, top_left, bottom_right) avoiding MH1 at bottom_left!
        std::set<std::string> corners;
        for (const auto& d : res.report.fiducials) {
            CHECK(d.action == "placed_corner");
            corners.insert(d.corner);
        }
        CHECK(corners == std::set<std::string>{"top_right", "top_left", "bottom_right"});
    }
}

TEST_CASE("item1107: locked fiducials, pad_prop_fiducial_loc marks, and --fiducials stay are never moved",
          "[placer][fiducials][item1107]") {
    SECTION("Locked fiducials and unlocked IC-local pad_prop_fiducial_loc marks stay untouched") {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 60000.0, 40000.0);
        b.parts.push_back(make_two_pin_part("R1", 3000.0, 1600.0, "N1", "GND", {80000.0, 5000.0}));
        b.parts.push_back(make_two_pin_part("R2", 3000.0, 1600.0, "N1", "GND", {86000.0, 5000.0}));
        b.parts.push_back(make_fiducial_part("FID_LOCKED", {14000.0, 12000.0}, "pad_prop_fiducial_glob", true));
        b.parts.push_back(make_fiducial_part("FID_LOCAL", {28000.0, 22000.0}, "pad_prop_fiducial_loc", false));
        b.parts.push_back(make_fiducial_part("FID1", {82000.0, 20000.0}, "pad_prop_fiducial_glob", false));
        b.parts.push_back(make_fiducial_part("FID2", {88000.0, 20000.0}, "pad_prop_fiducial_glob", false));

        CHECK(is_local_fiducial_part(b.parts[3]));
        CHECK_FALSE(is_global_fiducial_part(b.parts[3]));
        CHECK(is_global_fiducial_part(b.parts[2]));
        CHECK(is_global_fiducial_part(b.parts[4]));

        PlacerOptions opts;
        opts.mode = PlacerMode::All;
        const PlacerResult res = place_board(b, {}, opts);
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        REQUIRE(res.report.legality.ok);

        for (const auto& p : res.board.parts) {
            if (p.ref == "FID_LOCKED") {
                CHECK(p.pos_um.x == 14000.0);
                CHECK(p.pos_um.y == 12000.0);
            } else if (p.ref == "FID_LOCAL") {
                CHECK(p.pos_um.x == 28000.0);
                CHECK(p.pos_um.y == 22000.0);
            }
        }
        bool saw_locked = false, saw_local = false;
        for (const auto& d : res.report.fiducials) {
            if (d.ref == "FID_LOCKED") {
                CHECK(d.action == "skipped_locked");
                saw_locked = true;
            } else if (d.ref == "FID_LOCAL") {
                CHECK(d.action == "excluded_local");
                saw_local = true;
            }
        }
        CHECK(saw_locked);
        CHECK(saw_local);
    }

    SECTION("FiducialPlacementMode::Stay preserves off-board frame-mounted global fiducials") {
        PlacerBoard b;
        b.outline_um = rect_outline(0.0, 0.0, 60000.0, 40000.0);
        b.parts.push_back(make_two_pin_part("R1", 3000.0, 1600.0, "N1", "GND", {80000.0, 5000.0}));
        b.parts.push_back(make_two_pin_part("R2", 3000.0, 1600.0, "N1", "GND", {86000.0, 5000.0}));
        // Frame-mounted fiducials outside Edge.Cuts on panel rails.
        b.parts.push_back(make_fiducial_part("FID1", {-5000.0, 5000.0}, "pad_prop_fiducial_glob", false));
        b.parts.push_back(make_fiducial_part("FID2", {65000.0, 35000.0}, "pad_prop_fiducial_glob", false));

        PlacerOptions opts;
        opts.mode = PlacerMode::All;
        opts.fiducials_mode = FiducialPlacementMode::Stay;
        const PlacerResult res = place_board(b, {}, opts);
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        REQUIRE(res.report.legality.ok);

        for (const auto& p : res.board.parts) {
            if (p.ref == "FID1") {
                CHECK(p.pos_um.x == -5000.0);
                CHECK(p.pos_um.y == 5000.0);
            } else if (p.ref == "FID2") {
                CHECK(p.pos_um.x == 65000.0);
                CHECK(p.pos_um.y == 35000.0);
            } else {
                CHECK(is_part_on_board(res.board, p));
            }
        }
        REQUIRE(res.report.fiducials.size() == 2);
        CHECK(res.report.fiducials[0].action == "stay");
        CHECK(res.report.fiducials[1].action == "stay");
    }

    SECTION("CLI --fiducials stay preserves global fiducials and rejects invalid values") {
        std::ostringstream out, err;
        CHECK(run_cli({"--fiducials", "invalid"}, out, err) == 64);
        CHECK_THAT(err.str(), ContainsSubstring("--fiducials must be auto or stay"));

        out.str("");
        err.str("");
        CHECK(run_cli({"--fiducials", "stay", "--pcb-in", "dummy.kicad_pcb"}, out, err) == 64);
        CHECK_THAT(err.str(), ContainsSubstring("--fiducials"));
    }
}

TEST_CASE("item1107: zero-net movable parts stay legally contained inside Edge.Cuts from an off-board heap",
          "[placer][fiducials][item1107]") {
    // Concave L-shaped outline with a cutout: bbox centroid falls near notch/cutout.
    PlacerBoard b;
    b.outline_um = {
        {0.0, 0.0},
        {60000.0, 0.0},
        {60000.0, 20000.0},
        {30000.0, 20000.0},
        {30000.0, 50000.0},
        {0.0, 50000.0},
    };
    b.cutouts_um.push_back(rect_outline(10000.0, 10000.0, 15000.0, 15000.0));

    // Connected components in off-board heap.
    b.parts.push_back(make_two_pin_part("R1", 3000.0, 1600.0, "NET1", "GND", {80000.0, 5000.0}));
    b.parts.push_back(make_two_pin_part("R2", 3000.0, 1600.0, "NET1", "GND", {86000.0, 5000.0}));

    // Zero-net movable parts in off-board heap: test point, mechanical pad, logo, unlocked MH, shared-ref mech.
    {
        PlacerPart tp;
        tp.ref = "TP1";
        tp.local_courtyard_um = {-1000.0, -1000.0, 1000.0, 1000.0};
        tp.pos_um = {82000.0, 15000.0};
        tp.pins.push_back({"1", "", {0.0, 0.0}, 500.0, false});
        b.parts.push_back(std::move(tp));
    }
    {
        PlacerPart logo;
        logo.ref = "LOGO1";
        logo.local_courtyard_um = {-2000.0, -1500.0, 2000.0, 1500.0};
        logo.pos_um = {88000.0, 15000.0};
        b.parts.push_back(std::move(logo));
    }
    {
        PlacerPart mh;
        mh.ref = "MH1";
        mh.local_courtyard_um = {-2000.0, -2000.0, 2000.0, 2000.0};
        mh.pos_um = {95000.0, 15000.0};
        mh.pins.push_back({"1", "", {0.0, 0.0}, 1500.0, true});
        b.parts.push_back(std::move(mh));
    }
    for (int k = 0; k < 2; ++k) {
        PlacerPart dup;
        dup.ref = "H?";
        dup.uuid = "1107-dup-mech-" + std::to_string(k);
        dup.local_courtyard_um = {-1200.0, -1200.0, 1200.0, 1200.0};
        dup.pos_um = {82000.0 + 5000.0 * k, 25000.0};
        b.parts.push_back(std::move(dup));
    }

    PlacerOptions opts;
    opts.mode = PlacerMode::All;
    opts.outline_margin_um = 500.0;

    // Verify Stage 1 analytical global placement keeps every zero-net part inside Edge.Cuts.
    PlacerBoard gp = b;
    std::string err;
    REQUIRE(run_global_placement(gp, {}, opts, nullptr, &err));
    for (const auto& p : gp.parts) {
        INFO("Stage 1 part " << p.ref << " at (" << p.pos_um.x << ", " << p.pos_um.y << ")");
        CHECK(point_in_polygon(p.pos_um, gp.outline_um));
    }

    // Verify full placement legally places every zero-net part inside L-shaped Edge.Cuts with margin.
    const PlacerResult res = place_board(b, {}, opts);
    INFO(res.report.to_json());
    REQUIRE(res.ok);
    REQUIRE(res.report.legality.ok);
    CHECK(res.report.unplaced_parts.empty());
    for (const auto& p : res.board.parts) {
        INFO("Final part " << p.ref << " at (" << p.pos_um.x << ", " << p.pos_um.y << ")");
        CHECK(is_part_on_board(res.board, p));
    }
}

TEST_CASE("item1107: custom unnetted fiducial copper & solder-mask clearances survive native, DRU, and DSN routing",
          "[placer][fiducials][item1107]") {
    SECTION("Native routing and DRU NetlessPadObstacle enforce custom fiducial copper clearance (1.5 mm)") {
        const std::string pcb_txt = make_fiducial_kicad_pcb(true, 1.5, false, 0.0, false);
        const KiCadPcb pcb = read_kicad_pcb(pcb_txt);
        const PlacementBoard pb = extract_placement_board(pcb);

        // Verify KiCadPad parsed pad_prop_fiducial_glob and clearance_um.
        const KiCadFootprint* fid_fp = pcb.find_footprint("FID1");
        REQUIRE(fid_fp != nullptr);
        REQUIRE(fid_fp->pads.size() == 1);
        CHECK(fid_fp->pads[0].is_global_fiducial());
        REQUIRE(fid_fp->pads[0].clearance_um.has_value());
        CHECK(*fid_fp->pads[0].clearance_um == Approx(1500.0));

        // Verify DRU NetlessPadObstacle propagates fiducial copper clearance.
        KiCadDesignRules rules;
        const DruRuleEngine eng = DruRuleEngine::compile(pcb, rules);
        REQUIRE(eng.ok());
        bool found_fid_obs = false;
        for (const auto& obs : eng.netless_pad_obstacles()) {
            if (obs.footprint_ref == "FID1") {
                found_fid_obs = true;
                CHECK(obs.is_fiducial);
                CHECK(obs.pad_property == "pad_prop_fiducial_glob");
                CHECK(obs.copper_clearance_um == Approx(1500.0));
            }
        }
        REQUIRE(found_fid_obs);
        // Track at y=20 mm passing 1.0 mm from copper rim (center dist 1.6 mm -> edge gap 1.0 mm < 1.5 mm) must fail.
        const auto bad = eng.check_netless_pad_and_hole_clearance({28000.0, 21600.0}, {32000.0, 21600.0},
                                                                  100.0, eng.layer_index("F.Cu"), eng.net_index("SIG_A"));
        CHECK_FALSE(bad.clear);
        const auto good = eng.check_netless_pad_and_hole_clearance({28000.0, 22200.0}, {32000.0, 22200.0},
                                                                   100.0, eng.layer_index("F.Cu"), eng.net_index("SIG_A"));
        CHECK(good.clear);

        // Verify native routing (build_router_board_from_kicad_pcb + route_board) honors 1.5 mm copper clearance.
        Board board = build_router_board_from_kicad_pcb(pcb, pb, nullptr, 250.0, 200.0, 600.0, 300.0);
        REQUIRE_FALSE(board.pad_clearances.empty());
        RouterOptions ropt;
        ropt.grid_um = 250.0;
        ropt.verify = true;
        const RouteResult rr = route_board(board, ropt);
        REQUIRE(rr.connections_routed == rr.connections);
        CHECK(verify_routes(board, rr, ropt).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
            CHECK(copper_connected(board, rr, ni));
        }
        // Check exact distance from every F.Cu routed wire to FID1 center (30000, -20000) in Y-up board coords.
        const Vec2 fid_center{30000.0, -20000.0};
        for (const auto& nr : rr.nets) {
            for (const auto& w : nr.wires) {
                if (w.layer != 0) continue;
                for (std::size_t i = 0; i + 1 < w.pts.size(); ++i) {
                    const double edge_gap = dist_point_segment(fid_center, w.pts[i], w.pts[i + 1]) - 500.0 - 0.5 * w.width;
                    CHECK(edge_gap >= 1500.0 - 1.0);
                }
            }
        }
    }

    SECTION("Native routing and DRU NetlessPadObstacle enforce custom fiducial solder-mask margin (1.2 mm)") {
        const std::string pcb_txt = make_fiducial_kicad_pcb(false, 0.0, true, 1.2, false);
        const KiCadPcb pcb = read_kicad_pcb(pcb_txt);
        const PlacementBoard pb = extract_placement_board(pcb);

        const KiCadFootprint* fid_fp = pcb.find_footprint("FID1");
        REQUIRE(fid_fp != nullptr);
        REQUIRE(fid_fp->pads[0].solder_mask_margin_um.has_value());
        CHECK(*fid_fp->pads[0].solder_mask_margin_um == Approx(1200.0));

        KiCadDesignRules rules;
        const DruRuleEngine eng = DruRuleEngine::compile(pcb, rules);
        REQUIRE(eng.ok());
        const auto bad = eng.check_netless_pad_and_hole_clearance({28000.0, 21300.0}, {32000.0, 21300.0},
                                                                  100.0, eng.layer_index("F.Cu"), eng.net_index("SIG_A"));
        CHECK_FALSE(bad.clear);
        const auto good = eng.check_netless_pad_and_hole_clearance({28000.0, 22000.0}, {32000.0, 22000.0},
                                                                   100.0, eng.layer_index("F.Cu"), eng.net_index("SIG_A"));
        CHECK(good.clear);

        Board board = build_router_board_from_kicad_pcb(pcb, pb, nullptr, 250.0, 200.0, 600.0, 300.0);
        RouterOptions ropt;
        ropt.grid_um = 250.0;
        ropt.verify = true;
        const RouteResult rr = route_board(board, ropt);
        REQUIRE(rr.connections_routed == rr.connections);
        CHECK(verify_routes(board, rr, ropt).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
            CHECK(copper_connected(board, rr, ni));
        }
        const Vec2 fid_center{30000.0, -20000.0};
        for (const auto& nr : rr.nets) {
            for (const auto& w : nr.wires) {
                if (w.layer != 0) continue;
                for (std::size_t i = 0; i + 1 < w.pts.size(); ++i) {
                    const double edge_gap = dist_point_segment(fid_center, w.pts[i], w.pts[i + 1]) - 500.0 - 0.5 * w.width;
                    CHECK(edge_gap >= 1200.0 - 1.0);
                }
            }
        }
    }

    SECTION("Specctra DSN routing enforces unnetted fiducial HR_PAD_V1 clearance and mask keepout") {
        const std::string dsn = R"DSN((pcb fid_test.dsn
  (parser
    (string_quote ")
    (space_in_quoted_tokens on)
    (host_cad "HyperRoute")
    (host_version "noswig")
    (constant HR_PAD_V1_fid1-uuid "(1500 - (circle 0 1000 30000 -20000))")
  )
  (resolution um 10)
  (unit um)
  (structure
    (keepout "kr_graphic|mask|FID1|F.Mask" (polygon F.Cu 0 29500 -20500 30500 -20500 30500 -19500 29500 -19500) (rule (clearance 1800) (clearance 1800 (type via_via))))
    (layer F.Cu (type signal) (property (index 0)))
    (layer B.Cu (type signal) (property (index 1)))
    (boundary (path pcb 0 0 0 60000 0 60000 -40000 0 -40000 0 0))
    (via Via_600_300)
    (rule (width 250) (clearance 200))
  )
  (placement
    (component Img_R (place R1 10000 -20000 front 0) (place R2 50000 -20000 front 0))
    (component Img_FID (place FID1 30000 -20000 front 0))
  )
  (library
    (image Img_R (pin Pad_SMD 1 0 0))
    (image Img_FID (pin Pad_FID __nonum_0 0 0))
    (padstack Pad_SMD (shape (rect F.Cu -400 -400 400 400)) (attach off))
    (padstack Pad_FID (shape (circle F.Cu 1000)) (attach off))
    (padstack Via_600_300 (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))
  )
  (network
    (net SIG_A (pins R1-1 R2-1))
    (class kicad_default SIG_A (circuit (use_via Via_600_300)) (rule (width 250) (clearance 200)))
  )
))DSN";
        const Board board = read_dsn(dsn);
        REQUIRE(board.pad_clearances.size() == 1);
        CHECK(board.pad_clearances[0].net == -1);
        CHECK(board.pad_clearances[0].floor == Approx(1500.0));
        REQUIRE(board.keepouts.size() == 1);
        CHECK(board.keepouts[0].kind == Keepout::Kind::Mask);
        CHECK(board.keepouts[0].clearance == Approx(1800.0));

        RouterOptions ropt;
        ropt.grid_um = 250.0;
        ropt.verify = true;
        const RouteResult rr = route_board(board, ropt);
        REQUIRE(rr.connections_routed == rr.connections);
        CHECK(verify_routes(board, rr, ropt).empty());
        CHECK(copper_connected(board, rr, 0));

        const Vec2 fid_center{30000.0, -20000.0};
        for (const auto& nr : rr.nets) {
            for (const auto& w : nr.wires) {
                if (w.layer != 0) continue;
                for (std::size_t i = 0; i + 1 < w.pts.size(); ++i) {
                    const double edge_gap = dist_point_segment(fid_center, w.pts[i], w.pts[i + 1]) - 500.0 - 0.5 * w.width;
                    CHECK(edge_gap >= 1800.0 - 1.0);
                }
            }
        }
    }
}

TEST_CASE("item1107: full place+route from unplaced heap is 1t == 4t bit-identical with zero audit hazards",
          "[placer][fiducials][item1107]") {
    const std::string pcb_txt = make_fiducial_kicad_pcb(true, 1.0, true, 0.5, true, 3, true);
    const KiCadPcb pcb = read_kicad_pcb(pcb_txt);

    PlaceRouteLoopOptions opt1;
    opt1.placement_mode = PlacementMode::All;
    opt1.max_rounds = 1;
    opt1.threads = 1;
    opt1.router_options.grid_um = 250.0;

    PlaceRouteLoopOptions opt4 = opt1;
    opt4.threads = 4;

    const PlaceRouteLoopResult r1 = run_place_route_verify_loop(pcb, opt1);
    const PlaceRouteLoopResult r4 = run_place_route_verify_loop(pcb, opt4);

    REQUIRE(r1.error.empty());
    REQUIRE(r4.error.empty());
    REQUIRE_FALSE(r1.final_pcb_text.empty());
    CHECK(r1.final_pcb_text == r4.final_pcb_text);
    CHECK(format_place_route_loop_json(r1) == format_place_route_loop_json(r4));

    const KiCadPcb placed = read_kicad_pcb(r1.final_pcb_text);
    // Locked and local fiducials never moved.
    const auto* f_locked = placed.find_footprint("FID_LOCKED");
    const auto* f_local = placed.find_footprint("FID_LOC");
    REQUIRE(f_locked != nullptr);
    REQUIRE(f_local != nullptr);
    CHECK(f_locked->position_um.x == Approx(18000.0).margin(1.0));
    CHECK(f_locked->position_um.y == Approx(12000.0).margin(1.0));
    CHECK(f_local->position_um.x == Approx(24000.0).margin(1.0));
    CHECK(f_local->position_um.y == Approx(26000.0).margin(1.0));

    // All 3 global fiducials and zero-net parts (TP1, LOGO1) placed legally on-board.
    const PlacementBoard placed_pb = extract_placement_board(placed);
    CHECK(check_placement_legality(placed_pb).legal);

    // Zero fiducial clearance hazards in board_audit.
    const HygieneAuditReport hyg = audit_board_hygiene(placed);
    CHECK(hyg.counts.fiducial_clearance_hazards == 0);
}
