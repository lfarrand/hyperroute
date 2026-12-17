// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <stdexcept>
#include <string>

#include "kr/audit_report.hpp"
#include "kr/net_bounds.hpp"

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

const std::string limits = R"({"schema_version":1,"nets":{
    "SW":{"max_area_mm2":2,"max_length_mm":6,"min_width_mm":0.5},
    "VIN":{"min_width_mm":1}}})";

}  // namespace

TEST_CASE("Net bounds: both synthetic power stages pass the original audit", "[net_bounds]") {
    for (const auto& route : {direct, detour}) {
        const auto pcb = read_kicad_pcb(power_stage(route));
        REQUIRE(pcb.pads_on_net("SW").size() == 2);
        CHECK(run_unified_board_audit(pcb).verdict.exit_code == 0);
    }
}

TEST_CASE("Net bounds: the schema accepts only named nets and positive limits", "[net_bounds]") {
    const auto parsed = parse_net_bounds_json(limits);
    REQUIRE(parsed.size() == 2);
    CHECK(parsed.at("SW").max_area_mm2 == 2);
    CHECK(parsed.at("SW").max_length_mm == 6);
    CHECK(parsed.at("SW").min_width_mm == 0.5);
    CHECK_FALSE(parsed.at("VIN").max_area_mm2);
    CHECK(parse_net_bounds_json(R"({"nets":{"\u03bc":{"min_width_mm":1e-2}},"schema_version":1})")
              .at("\xce\xbc").min_width_mm == 0.01);
    for (auto bad : {"", "null", "[]", "{}", R"({"nets":{}})", R"({"schema_version":1,"nets":{}})",
                     R"({"schema_version":0,"nets":{"X":{"min_width_mm":1}}})",
                     R"({"schema_version":1,"nets":{"X":{"min_width_mm":1}},"extra":false})",
                     R"({"schema_version":1,"schema_version":1,"nets":{}})"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(parse_net_bounds_json(bad), std::invalid_argument);
    }
    for (auto entry : {R"("X":null)", R"("X":{})", R"("X":[])", R"("X":{"other":1})",
                       R"("X":{"min_width_mm":1},"\u0058":{"max_length_mm":1})",
                       R"("X":{"min_width_mm":1,"min_width_mm":2})",
                       R"("":{"max_length_mm":1})", R"(" ":{"max_length_mm":1})",
                       R"("\n":{"max_length_mm":1})", R"("\ud800":{"max_length_mm":1})",
                       "\"\xc0\":{\"max_length_mm\":1}", "\"\xed\xa0\x80\":{\"max_length_mm\":1}",
                       "\"\xe0\":{\"max_length_mm\":1}", "\"\xc2x\":{\"max_length_mm\":1}"}) {
        CAPTURE(entry);
        CHECK_THROWS_AS(parse_net_bounds_json(std::string(R"({"schema_version":1,"nets":{)") + entry + "}}"),
                        std::invalid_argument);
    }
    for (auto number : {"true", "null", "\"1\"", "0", "-1", "[]", "1e309", "NaN", "1.", "01", "1,"}) {
        CAPTURE(number);
        CHECK_THROWS_AS(parse_net_bounds_json(std::string(R"({"schema_version":1,"nets":{"A":{"max_area_mm2":)") +
                                              number + "}}}"), std::invalid_argument);
    }
    CHECK_THROWS_AS(parse_net_bounds_json(limits + "x"), std::invalid_argument);
}

TEST_CASE("Net bounds: the area counts common copper once", "[net_bounds]") {
    const double pi = std::acos(-1.0);
    auto a = Shape::capsule({0, 0}, {10, 0}, 1);
    const auto b = Shape::capsule({10, 0}, {20, 0}, 1);
    CHECK(solid_union_area({a, a, b}) == Catch::Approx(40 + pi));
    CHECK(solid_union_area({a, Shape::capsule({5, 0}, {15, 0}, 1)}) == Catch::Approx(30 + pi));
    CHECK(solid_union_area({a, Shape::capsule({5, -5}, {5, 5}, 1)}) == Catch::Approx(36 + 2 * pi));
    CHECK(solid_union_area({a, Shape::circle({10, 0}, 1)}) == Catch::Approx(20 + pi));
    CHECK(solid_union_area({Shape::circle({0, 0}, 1), Shape::circle({1, 0}, 1)}) ==
          Catch::Approx(4 * pi / 3 + std::sqrt(3.0) / 2));
    auto rect = Shape::rect(0, 0, 3, 5);
    std::reverse(rect.pts.begin(), rect.pts.end());
    CHECK(solid_union_area({rect, Shape::rect(3, 2, 4, 3)}) == Catch::Approx(16));
    CHECK(solid_union_area({}) == 0);
}
