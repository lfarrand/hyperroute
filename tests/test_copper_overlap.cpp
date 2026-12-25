// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/copper_overlap.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/routing_plan.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::string default_4l_stackup(const std::string& d1_fields = "(thickness 0.2) (epsilon_r 4.5)",
                               const std::string& d2_fields = "(thickness 1.0) (epsilon_r 4.5)",
                               const std::string& d3_fields = "(thickness 0.2) (epsilon_r 4.5)") {
    return "(setup (stackup\n"
           "  (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
           "  (layer \"dielectric 1\" (type \"prepreg\") " + d1_fields + ")\n"
           "  (layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
           "  (layer \"dielectric 2\" (type \"core\") " + d2_fields + ")\n"
           "  (layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
           "  (layer \"dielectric 3\" (type \"prepreg\") " + d3_fields + ")\n"
           "  (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
           "))";
}

std::string rect_zone(int net_id, const std::string& net_name, const std::string& layer,
                      double x0, double y0, double x1, double y1, bool filled = true) {
    std::ostringstream o;
    o << "(zone (net " << net_id << ") (net_name \"" << net_name << "\") (layer \"" << layer << "\")\n"
      << "  (polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0 << ") "
      << "(xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n";
    if (filled) {
        o << "  (filled_polygon (layer \"" << layer << "\") (pts (xy " << x0 << " " << y0 << ") (xy "
          << x1 << " " << y0 << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n";
    }
    o << ")\n";
    return o.str();
}

std::string make_4l_board(const std::string& extra, const std::string& stackup = default_4l_stackup(),
                          bool power_inner_layers = true) {
    const std::string inner_kind = power_inner_layers ? "power" : "signal";
    return "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           "  (layers\n"
           "    (0 \"F.Cu\" signal)\n"
           "    (4 \"In1.Cu\" " + inner_kind + ")\n"
           "    (6 \"In2.Cu\" " + inner_kind + ")\n"
           "    (2 \"B.Cu\" signal)\n"
           "    (25 \"Edge.Cuts\" user)\n"
           "  )\n"
           "  " + stackup + "\n"
           "  (net 0 \"\") (net 1 \"HS_GATE\") (net 2 \"GND\") (net 3 \"SW\") (net 4 \"AGND\")\n"
           "  (gr_rect (start 0 0) (end 50 50) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
           "  " + extra + "\n"
           ")\n";
}

}  // namespace

TEST_CASE("Copper overlap: JSON parser validates roles, pair limits, and rejects bad inputs", "[copper_overlap]") {
    const auto parsed = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {
            "HS_GATE": "switching",
            "AGND": "quiet",
            "SW": "driven_shield"
        },
        "pairs": [
            {"between": ["HS_GATE", "GND"], "max_capacitance_pf": 5.0},
            {"between": ["HS_GATE", "AGND"], "max_capacitance_pf": 1.25}
        ]
    })");
    REQUIRE(parsed.nets.size() == 3);
    CHECK(parsed.nets.at("HS_GATE") == CopperOverlapRole::Switching);
    CHECK(parsed.nets.at("AGND") == CopperOverlapRole::Quiet);
    CHECK(parsed.nets.at("SW") == CopperOverlapRole::DrivenShield);
    REQUIRE(parsed.pairs.size() == 2);
    // Canonical order: GND < HS_GATE, AGND < HS_GATE.
    CHECK(parsed.pairs[0].net_a == "GND");
    CHECK(parsed.pairs[0].net_b == "HS_GATE");
    CHECK(parsed.pairs[0].max_capacitance_pf == Approx(5.0));
    CHECK(parsed.pairs[1].net_a == "AGND");
    CHECK(parsed.pairs[1].net_b == "HS_GATE");
    CHECK(parsed.pairs[1].max_capacitance_pf == Approx(1.25));

    // Only nets (no pairs) is valid, and only pairs (no nets) is valid.
    CHECK_FALSE(parse_copper_overlap_json(R"({"schema_version":1,"nets":{"SW":"switching"}})").empty());
    CHECK_FALSE(parse_copper_overlap_json(
                    R"({"schema_version":1,"pairs":[{"between":["A","B"],"max_capacitance_pf":2}]})")
                    .empty());

    CHECK(std::string(copper_overlap_role_name(CopperOverlapRole::Switching)) == "switching");
    CHECK(std::string(copper_overlap_role_name(CopperOverlapRole::Quiet)) == "quiet");
    CHECK(std::string(copper_overlap_role_name(CopperOverlapRole::DrivenShield)) == "driven_shield");
    CHECK_FALSE(parse_copper_overlap_role("ground").has_value());

    const std::vector<std::string> bad = {
        "", "[]", "{}",
        R"({"schema_version":2,"nets":{"SW":"switching"}})",
        R"({"schema_version":1})",
        R"({"schema_version":1,"nets":{},"pairs":[]})",
        R"({"schema_version":1,"nets":{"SW":"switching"},"extra":true})",
        R"({"schema_version":1,"nets":["SW"]})",
        R"({"schema_version":1,"nets":{"SW":"unknown_role"}})",
        R"({"schema_version":1,"nets":{"SW":1}})",
        R"({"schema_version":1,"nets":{"":"switching"}})",
        R"({"schema_version":1,"pairs":{}})",
        R"({"schema_version":1,"pairs":[1]})",
        R"({"schema_version":1,"pairs":[{"between":["A"],"max_capacitance_pf":1}]})",
        R"({"schema_version":1,"pairs":[{"between":["A","A"],"max_capacitance_pf":1}]})",
        R"({"schema_version":1,"pairs":[{"between":["A","B"],"max_capacitance_pf":0}]})",
        R"({"schema_version":1,"pairs":[{"between":["A","B"],"max_capacitance_pf":-1}]})",
        R"({"schema_version":1,"pairs":[{"between":["A","B"],"max_capacitance_pf":"1"}]})",
        R"({"schema_version":1,"pairs":[{"between":["A","B"]}]})",
        R"({"schema_version":1,"pairs":[{"between":["A","B"],"max_capacitance_pf":1,"extra":2}]})",
        R"({"schema_version":1,"pairs":[{"between":["A","B"],"max_capacitance_pf":1},{"between":["B","A"],"max_capacitance_pf":2}]})",
    };
    for (const auto& text : bad) {
        CAPTURE(text);
        CHECK_THROWS_AS(parse_copper_overlap_json(text), std::invalid_argument);
    }
}

TEST_CASE("Copper overlap: exact analytical parallel-plate capacitance on tracks, pads, and zones", "[copper_overlap]") {
    // 1. Exact rectangle pad (10 mm x 2 mm = 20 mm^2) on F.Cu over GND zone on In1.Cu.
    //    d = 0.2 mm, epsilon_r = 4.5 -> C = eps_0 * 4.5 * 20 / 0.2 = 3.98438451576 pF.
    const std::string pad_board = make_4l_board(
        R"((footprint "Test:Pad" (layer "F.Cu") (at 20 20) (property "Reference" "U1")
             (pad "1" smd rect (at 0 0) (size 10 2) (layers "F.Cu") (net 1 "HS_GATE"))) )" +
        rect_zone(2, "GND", "In1.Cu", 5, 5, 35, 35));
    const auto spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {"HS_GATE": "switching", "GND": "quiet"},
        "pairs": [{"between": ["HS_GATE", "GND"], "max_capacitance_pf": 10.0}]
    })");
    const auto rep = audit_copper_overlap(read_kicad_pcb(pad_board), spec);
    REQUIRE(rep.pairs.size() == 1);
    const auto& row = rep.pairs[0];
    CHECK(row.result == CopperOverlapStatus::Pass);
    CHECK_FALSE(row.finding.has_value());
    CHECK(row.overlap_area_mm2 == Approx(20.0).margin(1e-5));
    const double expected_pf = kVacuumPermittivityPfPerMm * 4.5 * 20.0 / 0.2;
    REQUIRE(row.estimated_capacitance_pf.has_value());
    CHECK(*row.estimated_capacitance_pf == Approx(expected_pf).margin(1e-6));
    REQUIRE(row.layer_pairs.size() == 1);
    CHECK(row.layer_pairs[0].dielectric_thickness_mm == Approx(0.2).margin(1e-6));
    CHECK(row.layer_pairs[0].effective_epsilon_r == Approx(4.5).margin(1e-6));

    // 2. Track (capsule): length 10 mm, width 1 mm -> area = 10*1 + pi*(0.5^2) = 10 + 0.7853981634 mm^2.
    const std::string track_board = make_4l_board(
        R"((segment (start 10 20) (end 20 20) (width 1.0) (layer "F.Cu") (net 1)) )" +
        rect_zone(2, "GND", "In1.Cu", 5, 5, 35, 35));
    const auto trep = audit_copper_overlap(read_kicad_pcb(track_board), spec);
    REQUIRE(trep.pairs.size() == 1);
    const double expected_track_area = 10.0 * 1.0 + 3.14159265358979323846 * 0.25;
    CHECK(trep.pairs[0].overlap_area_mm2 == Approx(expected_track_area).margin(1e-4));
    const double expected_track_pf = kVacuumPermittivityPfPerMm * 4.5 * expected_track_area / 0.2;
    REQUIRE(trep.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*trep.pairs[0].estimated_capacitance_pf == Approx(expected_track_pf).margin(1e-5));

    // 3. Multi-ply series dielectric across non-adjacent layers (F.Cu to In2.Cu, empty In1.Cu):
    //    d1 = 0.1 mm (er1 = 4.0), d2 = 0.3 mm (er2 = 4.8) -> sum(d/er) = 0.025 + 0.0625 = 0.0875 mm.
    //    effective_er = 0.4 / 0.0875 = 4.571428571...
    //    A = 10 mm x 10 mm = 100 mm^2 -> C = eps_0 * 100 / 0.0875 = 10.119071786 pF.
    const std::string multi_stack = default_4l_stackup(
        "(thickness 0.1) (epsilon_r 4.0)",
        "(thickness 0.3) (epsilon_r 4.8)",
        "(thickness 0.1) (epsilon_r 4.0)");
    const std::string multi_board = make_4l_board(
        rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 20, 20) +
        rect_zone(2, "GND", "In2.Cu", 10, 10, 20, 20),
        multi_stack);
    const auto mrep = audit_copper_overlap(read_kicad_pcb(multi_board), spec);
    REQUIRE(mrep.pairs.size() == 1);
    CHECK(mrep.pairs[0].result == CopperOverlapStatus::Fail);
    CHECK(mrep.pairs[0].finding == CopperOverlapFindingKind::CapacitanceExceeded);
    CHECK(mrep.pairs[0].overlap_area_mm2 == Approx(100.0).margin(1e-4));
    const double expected_multi_pf = kVacuumPermittivityPfPerMm * 100.0 / (0.1 / 4.0 + 0.3 / 4.8);
    REQUIRE(mrep.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*mrep.pairs[0].estimated_capacitance_pf == Approx(expected_multi_pf).margin(1e-5));
    REQUIRE(mrep.pairs[0].layer_pairs.size() == 1);
    CHECK(mrep.pairs[0].layer_pairs[0].dielectric_thickness_mm == Approx(0.4).margin(1e-6));
    CHECK(mrep.pairs[0].layer_pairs[0].effective_epsilon_r == Approx(0.4 / 0.0875).margin(1e-6));

    // 4. Through-hole pad drill exclusion: 4 mm circle pad (area = 4*pi) with 2 mm drill (area = pi) -> 3*pi mm^2.
    const std::string th_board = make_4l_board(
        R"((footprint "Test:TH" (layer "F.Cu") (at 20 20) (property "Reference" "J1")
             (pad "1" thru_hole circle (at 0 0) (size 4 4) (drill 2) (layers "F.Cu") (net 1 "HS_GATE"))) )" +
        rect_zone(2, "GND", "In1.Cu", 5, 5, 35, 35));
    const auto th_rep = audit_copper_overlap(read_kicad_pcb(th_board), spec);
    REQUIRE(th_rep.pairs.size() == 1);
    const double expected_ring_area = 3.14159265358979323846 * (2.0 * 2.0 - 1.0 * 1.0);
    CHECK(th_rep.pairs[0].overlap_area_mm2 == Approx(expected_ring_area).margin(1e-3));

    // 5. Keyhole cutout in a KiCad filled_polygon: 10x10 outer square (100 mm^2) with 4x4 inner cutout (16 mm^2)
    //    -> net ground area = 84 mm^2. A 6x6 HS_GATE pad centered over the cutout overlaps 36 - 16 = 20 mm^2.
    const std::string keyhole_zone =
        "(zone (net 2) (net_name \"GND\") (layer \"In1.Cu\")\n"
        "  (polygon (pts (xy 10 10) (xy 20 10) (xy 20 20) (xy 10 20)))\n"
        "  (filled_polygon (layer \"In1.Cu\") (pts\n"
        "    (xy 10 10) (xy 20 10) (xy 20 20) (xy 10 20) (xy 10 15)\n"
        "    (xy 13 15) (xy 13 17) (xy 17 17) (xy 17 13) (xy 13 13) (xy 13 15)\n"
        "    (xy 10 15)))\n"
        ")\n";
    const std::string keyhole_board = make_4l_board(
        R"((footprint "Test:Pad" (layer "F.Cu") (at 15 15) (property "Reference" "U1")
             (pad "1" smd rect (at 0 0) (size 6 6) (layers "F.Cu") (net 1 "HS_GATE"))) )" +
        keyhole_zone);
    const auto kh_rep = audit_copper_overlap(read_kicad_pcb(keyhole_board), spec);
    REQUIRE(kh_rep.pairs.size() == 1);
    CHECK(kh_rep.pairs[0].overlap_area_mm2 == Approx(20.0).margin(1e-4));

    // 6. Copper-ring np_thru_hole pad drill subtraction:
    //    circle pad (size 4x4, drill 2 -> 3*pi mm^2) and rect pad (size 4x4, drill 2 -> 16 - pi mm^2).
    const std::string npth_circle_board = make_4l_board(
        R"((footprint "Test:NPTH" (layer "F.Cu") (at 20 20) (property "Reference" "H1")
             (pad "1" np_thru_hole circle (at 0 0) (size 4 4) (drill 2) (layers "F.Cu") (net 1 "HS_GATE"))) )" +
        rect_zone(2, "GND", "In1.Cu", 5, 5, 35, 35));
    const auto npth_circle_rep = audit_copper_overlap(read_kicad_pcb(npth_circle_board), spec);
    REQUIRE(npth_circle_rep.pairs.size() == 1);
    CHECK(npth_circle_rep.pairs[0].overlap_area_mm2 == Approx(expected_ring_area).margin(1e-3));

    const std::string npth_rect_board = make_4l_board(
        R"((footprint "Test:NPTH" (layer "F.Cu") (at 20 20) (property "Reference" "H2")
             (pad "1" np_thru_hole rect (at 0 0) (size 4 4) (drill 2) (layers "F.Cu") (net 1 "HS_GATE"))) )" +
        rect_zone(2, "GND", "In1.Cu", 5, 5, 35, 35));
    const auto npth_rect_rep = audit_copper_overlap(read_kicad_pcb(npth_rect_board), spec);
    REQUIRE(npth_rect_rep.pairs.size() == 1);
    const double expected_rect_minus_hole = 16.0 - 3.14159265358979323846 * 1.0;
    CHECK(npth_rect_rep.pairs[0].overlap_area_mm2 == Approx(expected_rect_minus_hole).margin(1e-3));
}

TEST_CASE("Copper overlap: adding ground copper below a switching gate net exceeds the limit and never improves score",
          "[copper_overlap]") {
    // High-side gate net HS_GATE on F.Cu (10 mm x 5 mm copper area = 50 mm^2 via pad + wide trace).
    // Stackup: d = 0.2 mm, er = 4.5 -> 50 mm^2 full overlap = 9.96 pF (close to the 10 pF GaN instability threshold).
    const std::string gate_copper =
        R"((footprint "Test:Gate" (layer "F.Cu") (at 20 20) (property "Reference" "Q1")
             (pad "1" smd rect (at 0 0) (size 10 5) (layers "F.Cu") (net 1 "HS_GATE")))
           (segment (start 15 20) (end 25 20) (width 0.5) (layer "F.Cu") (net 1)) )";

    const auto spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {"HS_GATE": "switching", "GND": "quiet"},
        "pairs": [{"between": ["HS_GATE", "GND"], "max_capacitance_pf": 5.0}]
    })");

    UnifiedAuditOptions uopt;
    uopt.board_audit.si.audit_all_signal_nets_for_ref_and_return = true;
    uopt.board_audit.copper_overlap = spec;

    // A: No ground copper below HS_GATE on In1.Cu (even though In1.Cu is a power layer!).
    const auto pcb_none = read_kicad_pcb(make_4l_board(gate_copper, default_4l_stackup(), true));
    const auto res_none = run_unified_board_audit(pcb_none, nullptr, uopt);
    const auto grade_none = grade_kicad_pcb(pcb_none, nullptr, uopt);
    REQUIRE(res_none.board_audit.copper_overlap.pairs.size() == 1);
    CHECK(res_none.board_audit.copper_overlap.pairs[0].result == CopperOverlapStatus::Pass);
    CHECK(res_none.board_audit.copper_overlap.pairs[0].overlap_area_mm2 == Approx(0.0).margin(1e-6));
    REQUIRE(res_none.board_audit.copper_overlap.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*res_none.board_audit.copper_overlap.pairs[0].estimated_capacitance_pf == Approx(0.0).margin(1e-6));
    CHECK(res_none.board_audit.si.reference_splits.empty());
    CHECK(res_none.verdict.exit_code == kExitOk);

    // B: Add small ground copper below HS_GATE (10 mm^2 overlap -> ~1.99 pF <= 5.0 pF).
    //    Estimate increases, still passes, and objective score MUST NOT improve!
    const auto pcb_small = read_kicad_pcb(
        make_4l_board(gate_copper + rect_zone(2, "GND", "In1.Cu", 15, 17.5, 17, 22.5), default_4l_stackup(), true));
    const auto res_small = run_unified_board_audit(pcb_small, nullptr, uopt);
    const auto grade_small = grade_kicad_pcb(pcb_small, nullptr, uopt);
    REQUIRE(res_small.board_audit.copper_overlap.pairs.size() == 1);
    CHECK(res_small.board_audit.copper_overlap.pairs[0].result == CopperOverlapStatus::Pass);
    REQUIRE(res_small.board_audit.copper_overlap.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*res_small.board_audit.copper_overlap.pairs[0].estimated_capacitance_pf >
          *res_none.board_audit.copper_overlap.pairs[0].estimated_capacitance_pf);
    CHECK(grade_small.objective_score >= grade_none.objective_score);

    // C: Add full ground copper below HS_GATE (50 mm^2 overlap -> ~9.96 pF > 5.0 pF).
    //    Estimate increases further, exceeds limit, fails verdict, and score strictly worsens!
    const auto pcb_full = read_kicad_pcb(
        make_4l_board(gate_copper + rect_zone(2, "GND", "In1.Cu", 10, 10, 30, 30), default_4l_stackup(), true));
    const auto res_full = run_unified_board_audit(pcb_full, nullptr, uopt);
    const auto grade_full = grade_kicad_pcb(pcb_full, nullptr, uopt);
    REQUIRE(res_full.board_audit.copper_overlap.pairs.size() == 1);
    const auto& pf = res_full.board_audit.copper_overlap.pairs[0];
    CHECK(pf.result == CopperOverlapStatus::Fail);
    CHECK(pf.finding == CopperOverlapFindingKind::CapacitanceExceeded);
    REQUIRE(pf.estimated_capacitance_pf.has_value());
    CHECK(*pf.estimated_capacitance_pf > 5.0);
    CHECK(*pf.estimated_capacitance_pf > *res_small.board_audit.copper_overlap.pairs[0].estimated_capacitance_pf);
    CHECK(res_full.verdict.exit_code == kExitDrcFailed);
    CHECK(grade_full.objective_score > grade_small.objective_score);
    CHECK(grade_full.objective_score > grade_none.objective_score);
}

TEST_CASE("Copper overlap: missing stackup thickness or epsilon_r reports unknown", "[copper_overlap]") {
    const std::string copper =
        rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 20, 20) +
        rect_zone(2, "GND", "In1.Cu", 10, 10, 20, 20);
    const auto spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {"HS_GATE": "switching", "GND": "quiet"},
        "pairs": [{"between": ["HS_GATE", "GND"], "max_capacitance_pf": 50.0}]
    })");

    // 1. No stackup section at all.
    {
        const auto rep = audit_copper_overlap(read_kicad_pcb(make_4l_board(copper, "")), spec);
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].result == CopperOverlapStatus::Unknown);
        CHECK(rep.pairs[0].finding == CopperOverlapFindingKind::StackupMissing);
        CHECK_FALSE(rep.pairs[0].estimated_capacitance_pf.has_value());
        CHECK(rep.pairs[0].overlap_area_mm2 == Approx(100.0).margin(1e-4));
        REQUIRE_FALSE(rep.pairs[0].reasons.empty());
        CHECK_THAT(rep.pairs[0].reasons[0], ContainsSubstring("stackup is missing"));
    }

    // 2. Dielectric missing thickness.
    {
        const auto rep = audit_copper_overlap(
            read_kicad_pcb(make_4l_board(copper, default_4l_stackup("(epsilon_r 4.5)"))), spec);
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].result == CopperOverlapStatus::Unknown);
        CHECK(rep.pairs[0].finding == CopperOverlapFindingKind::StackupMissing);
        CHECK_FALSE(rep.pairs[0].estimated_capacitance_pf.has_value());
        CHECK_THAT(rep.pairs[0].reasons.at(0), ContainsSubstring("thickness"));
    }

    // 3. Dielectric missing epsilon_r.
    {
        const auto rep = audit_copper_overlap(
            read_kicad_pcb(make_4l_board(copper, default_4l_stackup("(thickness 0.2)"))), spec);
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].result == CopperOverlapStatus::Unknown);
        CHECK(rep.pairs[0].finding == CopperOverlapFindingKind::StackupMissing);
        CHECK_FALSE(rep.pairs[0].estimated_capacitance_pf.has_value());
        CHECK_THAT(rep.pairs[0].reasons.at(0), ContainsSubstring("epsilon_r"));
    }

    // 4. Clean control: complete stackup passes (100 mm^2 at 0.2 mm, er=4.5 -> 19.92 pF <= 50 pF).
    {
        const auto rep = audit_copper_overlap(read_kicad_pcb(make_4l_board(copper, default_4l_stackup())), spec);
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].result == CopperOverlapStatus::Pass);
        CHECK_FALSE(rep.pairs[0].finding.has_value());
        REQUIRE(rep.pairs[0].estimated_capacitance_pf.has_value());
        CHECK(*rep.pairs[0].estimated_capacitance_pf == Approx(19.9219225788).margin(1e-4));
    }
}

TEST_CASE("Copper overlap: unfilled zone or absent net reports unknown unless measured copper exceeds limit",
          "[copper_overlap]") {
    const auto spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {"HS_GATE": "switching", "GND": "quiet"},
        "pairs": [{"between": ["HS_GATE", "GND"], "max_capacitance_pf": 5.0}]
    })");

    // 1. Unfilled copper zone on GND prevents a pass -> NotMeasured.
    const std::string unfilled_board = make_4l_board(
        rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 12, 12, true) +
        rect_zone(2, "GND", "In1.Cu", 10, 10, 30, 30, false));
    const auto unfilled_rep = audit_copper_overlap(read_kicad_pcb(unfilled_board), spec);
    REQUIRE(unfilled_rep.pairs.size() == 1);
    CHECK(unfilled_rep.pairs[0].result == CopperOverlapStatus::Unknown);
    CHECK(unfilled_rep.pairs[0].finding == CopperOverlapFindingKind::NotMeasured);
    CHECK_FALSE(unfilled_rep.pairs[0].estimated_capacitance_pf.has_value());
    CHECK_THAT(unfilled_rep.pairs[0].reasons.at(0), ContainsSubstring("no fill"));

    // 2. Absent net on the board -> NotMeasured.
    const auto missing_net_spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "pairs": [{"between": ["HS_GATE", "NO_SUCH_NET"], "max_capacitance_pf": 5.0}]
    })");
    const auto missing_rep = audit_copper_overlap(read_kicad_pcb(make_4l_board("")), missing_net_spec);
    REQUIRE(missing_rep.pairs.size() == 1);
    CHECK(missing_rep.pairs[0].result == CopperOverlapStatus::Unknown);
    CHECK(missing_rep.pairs[0].finding == CopperOverlapFindingKind::NotMeasured);
    CHECK_THAT(missing_rep.pairs[0].reasons.at(0), ContainsSubstring("not present"));

    // 3. Even if an unfilled zone exists on B.Cu, already-measured copper exceeding limit still reports Fail.
    const std::string mixed_board = make_4l_board(
        rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 20, 20, true) +
        rect_zone(2, "GND", "In1.Cu", 10, 10, 20, 20, true) +
        rect_zone(2, "GND", "B.Cu", 10, 10, 20, 20, false));
    const auto mixed_rep = audit_copper_overlap(read_kicad_pcb(mixed_board), spec);
    REQUIRE(mixed_rep.pairs.size() == 1);
    CHECK(mixed_rep.pairs[0].result == CopperOverlapStatus::Fail);
    CHECK(mixed_rep.pairs[0].finding == CopperOverlapFindingKind::CapacitanceExceeded);
    REQUIRE(mixed_rep.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*mixed_rep.pairs[0].estimated_capacitance_pf > 5.0);
}

TEST_CASE("Copper overlap: driven shield intercepts vertical coupling between switching and quiet layers",
          "[copper_overlap]") {
    // Switching net HS_GATE on F.Cu (10x10 = 100 mm^2), quiet net AGND on In2.Cu (10x10 = 100 mm^2).
    // Stackup F.Cu -> In1.Cu (0.2 mm, er=4.5) -> In2.Cu (0.2 mm, er=4.5): total d = 0.4 mm.
    // Unshielded C = eps_0 * 4.5 * 100 / 0.4 = 9.961 pF > 5.0 pF.
    const std::string stack = default_4l_stackup(
        "(thickness 0.2) (epsilon_r 4.5)",
        "(thickness 0.2) (epsilon_r 4.5)",
        "(thickness 0.2) (epsilon_r 4.5)");
    const std::string base_copper =
        rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 20, 20) +
        rect_zone(4, "AGND", "In2.Cu", 10, 10, 20, 20);
    const auto spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {"HS_GATE": "switching", "AGND": "quiet", "SW": "driven_shield"},
        "pairs": [{"between": ["HS_GATE", "AGND"], "max_capacitance_pf": 5.0}]
    })");

    // Unshielded: fails.
    const auto unshielded = audit_copper_overlap(read_kicad_pcb(make_4l_board(base_copper, stack)), spec);
    REQUIRE(unshielded.pairs.size() == 1);
    CHECK(unshielded.pairs[0].result == CopperOverlapStatus::Fail);
    CHECK(unshielded.pairs[0].role_a == CopperOverlapRole::Quiet);
    CHECK(unshielded.pairs[0].role_b == CopperOverlapRole::Switching);
    CHECK(unshielded.pairs[0].overlap_area_mm2 == Approx(100.0).margin(1e-4));
    CHECK(unshielded.pairs[0].shielded_area_mm2 == Approx(0.0).margin(1e-4));

    // Partial driven shield on In1.Cu covering 60% of the overlap (x=[10..16], area 60 mm^2):
    // remaining unshielded overlap = 40 mm^2 -> C = 3.984 pF <= 5.0 pF -> Pass!
    const auto half_shield = audit_copper_overlap(
        read_kicad_pcb(make_4l_board(base_copper + rect_zone(3, "SW", "In1.Cu", 10, 10, 16, 20), stack)), spec);
    REQUIRE(half_shield.pairs.size() == 1);
    CHECK(half_shield.pairs[0].result == CopperOverlapStatus::Pass);
    CHECK(half_shield.pairs[0].overlap_area_mm2 == Approx(40.0).margin(1e-3));
    CHECK(half_shield.pairs[0].shielded_area_mm2 == Approx(60.0).margin(1e-3));
    REQUIRE(half_shield.pairs[0].layer_pairs.size() == 1);
    CHECK(half_shield.pairs[0].layer_pairs[0].shield_nets == std::vector<std::string>{"SW"});

    // Full driven shield on In1.Cu covering 100% of the overlap -> 0 pF unshielded.
    const auto full_shield = audit_copper_overlap(
        read_kicad_pcb(make_4l_board(base_copper + rect_zone(3, "SW", "In1.Cu", 8, 8, 22, 22), stack)), spec);
    REQUIRE(full_shield.pairs.size() == 1);
    CHECK(full_shield.pairs[0].result == CopperOverlapStatus::Pass);
    CHECK(full_shield.pairs[0].overlap_area_mm2 == Approx(0.0).margin(1e-4));
    CHECK(full_shield.pairs[0].shielded_area_mm2 == Approx(100.0).margin(1e-3));
    REQUIRE(full_shield.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*full_shield.pairs[0].estimated_capacitance_pf == Approx(0.0).margin(1e-6));
}

TEST_CASE("Copper overlap: floating no-net intermediate copper provides zero shielding", "[copper_overlap]") {
    // 4-layer board (0.2 mm / er=4.5 per ply): HS_GATE 10x10 mm on F.Cu, AGND 10x10 mm on In2.Cu.
    // Unshielded capacitance = eps_0 * 4.5 * 100 / 0.4 = 9.96096 pF > 5.0 pF.
    const std::string stack = default_4l_stackup(
        "(thickness 0.2) (epsilon_r 4.5)",
        "(thickness 0.2) (epsilon_r 4.5)",
        "(thickness 0.2) (epsilon_r 4.5)");
    const std::string base_copper =
        rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 20, 20) +
        rect_zone(4, "AGND", "In2.Cu", 10, 10, 20, 20);
    const auto spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {"HS_GATE": "switching", "AGND": "quiet"},
        "pairs": [{"between": ["HS_GATE", "AGND"], "max_capacitance_pf": 5.0}]
    })");
    const double expected_pf = kVacuumPermittivityPfPerMm * 4.5 * 100.0 / 0.4;

    // 1. Floating (net 0 "") 12x12 mm copper zone on In1.Cu must give 0 shielding and still fail.
    const std::string float_zone_board =
        make_4l_board(base_copper + rect_zone(0, "", "In1.Cu", 9, 9, 21, 21), stack);
    const auto fz_rep = audit_copper_overlap(read_kicad_pcb(float_zone_board), spec);
    REQUIRE(fz_rep.pairs.size() == 1);
    CHECK(fz_rep.pairs[0].result == CopperOverlapStatus::Fail);
    CHECK(fz_rep.pairs[0].finding == CopperOverlapFindingKind::CapacitanceExceeded);
    CHECK(fz_rep.pairs[0].overlap_area_mm2 == Approx(100.0).margin(1e-4));
    CHECK(fz_rep.pairs[0].shielded_area_mm2 == Approx(0.0).margin(1e-6));
    REQUIRE(fz_rep.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*fz_rep.pairs[0].estimated_capacitance_pf == Approx(expected_pf).margin(1e-5));
    REQUIRE(fz_rep.pairs[0].layer_pairs.size() == 1);
    CHECK(fz_rep.pairs[0].layer_pairs[0].shield_nets.empty());

    // 2. Floating (net 0 "") 12x12 mm SMD pad on In1.Cu must also give 0 shielding and still fail.
    const std::string float_pad =
        R"((footprint "Test:Float" (layer "In1.Cu") (at 15 15) (property "Reference" "F1")
             (pad "1" smd rect (at 0 0) (size 12 12) (layers "In1.Cu") (net 0 ""))) )";
    const auto fp_rep = audit_copper_overlap(read_kicad_pcb(make_4l_board(base_copper + float_pad, stack)), spec);
    REQUIRE(fp_rep.pairs.size() == 1);
    CHECK(fp_rep.pairs[0].result == CopperOverlapStatus::Fail);
    CHECK(fp_rep.pairs[0].finding == CopperOverlapFindingKind::CapacitanceExceeded);
    CHECK(fp_rep.pairs[0].overlap_area_mm2 == Approx(100.0).margin(1e-4));
    CHECK(fp_rep.pairs[0].shielded_area_mm2 == Approx(0.0).margin(1e-6));
    REQUIRE(fp_rep.pairs[0].estimated_capacitance_pf.has_value());
    CHECK(*fp_rep.pairs[0].estimated_capacitance_pf == Approx(expected_pf).margin(1e-5));

    // 3. Floating intermediate copper must not bypass StackupMissing when stackup data is absent.
    const auto no_stack_rep = audit_copper_overlap(
        read_kicad_pcb(make_4l_board(base_copper + rect_zone(0, "", "In1.Cu", 9, 9, 21, 21), "")), spec);
    REQUIRE(no_stack_rep.pairs.size() == 1);
    CHECK(no_stack_rep.pairs[0].result == CopperOverlapStatus::Unknown);
    CHECK(no_stack_rep.pairs[0].finding == CopperOverlapFindingKind::StackupMissing);
    CHECK(no_stack_rep.pairs[0].overlap_area_mm2 == Approx(100.0).margin(1e-4));
    CHECK(no_stack_rep.pairs[0].shielded_area_mm2 == Approx(0.0).margin(1e-6));
    CHECK_FALSE(no_stack_rep.pairs[0].estimated_capacitance_pf.has_value());
}

TEST_CASE("Copper overlap: non-overlapping layers and same-layer copper produce zero overlap", "[copper_overlap]") {
    const auto spec = parse_copper_overlap_json(R"({
        "schema_version": 1,
        "nets": {"HS_GATE": "switching", "GND": "quiet"},
        "pairs": [{"between": ["HS_GATE", "GND"], "max_capacitance_pf": 0.1}]
    })");

    // Same layer only (F.Cu).
    const std::string same_layer = make_4l_board(
        R"((segment (start 10 10) (end 20 10) (width 1.0) (layer "F.Cu") (net 1))
           (segment (start 10 15) (end 20 15) (width 1.0) (layer "F.Cu") (net 2)) )");
    const auto srep = audit_copper_overlap(read_kicad_pcb(same_layer), spec);
    REQUIRE(srep.pairs.size() == 1);
    CHECK(srep.pairs[0].result == CopperOverlapStatus::Pass);
    CHECK(srep.pairs[0].overlap_area_mm2 == Approx(0.0).margin(1e-6));
    CHECK(*srep.pairs[0].estimated_capacitance_pf == Approx(0.0).margin(1e-6));

    // Different layers (F.Cu and In1.Cu), disjoint in X/Y.
    const std::string disjoint_layers = make_4l_board(
        rect_zone(1, "HS_GATE", "F.Cu", 5, 5, 15, 15) +
        rect_zone(2, "GND", "In1.Cu", 25, 25, 35, 35));
    const auto drep = audit_copper_overlap(read_kicad_pcb(disjoint_layers), spec);
    REQUIRE(drep.pairs.size() == 1);
    CHECK(drep.pairs[0].result == CopperOverlapStatus::Pass);
    CHECK(drep.pairs[0].overlap_area_mm2 == Approx(0.0).margin(1e-6));
    CHECK(*drep.pairs[0].estimated_capacitance_pf == Approx(0.0).margin(1e-6));
}

TEST_CASE("Copper overlap: routing plan round-trip and unified JSON/HTML/CLI reports call figure an estimate",
          "[copper_overlap][cli]") {
    // 1. RoutingPlan JSON round-trip.
    const std::string plan_json = R"({
        "schema_version": 1,
        "name": "gan_stage_plan",
        "copper_overlap": {
            "nets": {
                "GND": "quiet",
                "HS_GATE": "switching",
                "SW": "driven_shield"
            },
            "pairs": [
                {"between": ["HS_GATE", "GND"], "max_capacitance_pf": 5.0}
            ]
        },
        "stages": [
            {"id": "verify", "stage": "verify"}
        ]
    })";
    const auto parsed = parse_routing_plan_json(plan_json);
    INFO((parsed.errors.empty() ? std::string{} : parsed.errors[0].format()));
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan.copper_overlap.nets.size() == 3);
    REQUIRE(parsed.plan.copper_overlap.pairs.size() == 1);
    const std::string serialized = serialize_routing_plan_json(parsed.plan);
    CHECK_THAT(serialized, ContainsSubstring("\"copper_overlap\""));
    const auto reparsed = parse_routing_plan_json(serialized);
    REQUIRE(reparsed.ok);
    CHECK(reparsed.plan == parsed.plan);
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(parsed.plan), std::invalid_argument);

    // 2. Default audit without copper_overlap omits section completely.
    const std::string overlap_copper =
        rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 20, 20) +
        rect_zone(2, "GND", "In1.Cu", 10, 10, 20, 20);
    const auto pcb_fail = read_kicad_pcb(make_4l_board(overlap_copper, default_4l_stackup()));
    const auto plain = run_unified_board_audit(pcb_fail, nullptr, UnifiedAuditOptions{});
    CHECK_THAT(format_unified_audit_json(plain), !ContainsSubstring("\"copper_overlap\""));
    CHECK_THAT(render_unified_audit_html(plain), !ContainsSubstring("Copper Overlap Capacitance Estimate"));

    // 3. All three finding codes appear in JSON, HTML, and finding_order; pass omits all codes.
    const auto check_report = [&](const KiCadPcb& pcb, const CopperOverlapSpec& spec) {
        UnifiedAuditOptions uopt;
        uopt.board_audit.copper_overlap = spec;
        return run_unified_board_audit(pcb, nullptr, uopt);
    };
    const auto pass_res = check_report(
        pcb_fail,
        parse_copper_overlap_json(R"({"schema_version":1,"pairs":[{"between":["HS_GATE","GND"],"max_capacitance_pf":50}]})"));
    CHECK(pass_res.verdict.exit_code == kExitOk);
    const std::string pass_json = format_unified_audit_json(pass_res);
    const std::string pass_html = render_unified_audit_html(pass_res);
    CHECK_THAT(pass_json, ContainsSubstring("\"model\":\"parallel_plate_estimate\""));
    CHECK_THAT(pass_json, ContainsSubstring("\"is_estimate\":true"));
    CHECK_THAT(pass_json, ContainsSubstring("estimate"));
    CHECK_THAT(pass_html, ContainsSubstring("Copper Overlap Capacitance Estimate"));
    CHECK_THAT(pass_html, ContainsSubstring("(estimate)"));
    CHECK_THAT(pass_json, !ContainsSubstring("copper-overlap.capacitance-exceeded"));
    CHECK_THAT(pass_json, !ContainsSubstring("copper-overlap.stackup-missing"));
    CHECK_THAT(pass_json, !ContainsSubstring("copper-overlap.not-measured"));

    // Exceeded finding in JSON, HTML, and board_audit JSON.
    const auto fail_res = check_report(pcb_fail, parsed.plan.copper_overlap);
    CHECK(fail_res.verdict.exit_code == kExitDrcFailed);
    const std::string fail_json = format_unified_audit_json(fail_res);
    const std::string fail_html = render_unified_audit_html(fail_res);
    CHECK_THAT(fail_json, ContainsSubstring("copper-overlap.capacitance-exceeded"));
    CHECK_THAT(fail_json, ContainsSubstring("Parallel-plate capacitance estimate"));
    CHECK_THAT(fail_html, ContainsSubstring("<td>copper-overlap.capacitance-exceeded</td>"));
    CHECK_THAT(format_board_audit_json(fail_res.board_audit), ContainsSubstring("copper-overlap.capacitance-exceeded"));

    // Stackup-missing finding in JSON and HTML.
    const auto no_stack_res =
        check_report(read_kicad_pcb(make_4l_board(overlap_copper, "")), parsed.plan.copper_overlap);
    CHECK(no_stack_res.verdict.exit_code == kExitPartial);
    CHECK_THAT(format_unified_audit_json(no_stack_res), ContainsSubstring("copper-overlap.stackup-missing"));
    CHECK_THAT(render_unified_audit_html(no_stack_res), ContainsSubstring("<td>copper-overlap.stackup-missing</td>"));

    // Not-measured finding in JSON and HTML.
    const auto not_meas_res = check_report(
        read_kicad_pcb(make_4l_board(rect_zone(1, "HS_GATE", "F.Cu", 10, 10, 12, 12) +
                                     rect_zone(2, "GND", "In1.Cu", 10, 10, 20, 20, false))),
        parsed.plan.copper_overlap);
    CHECK(not_meas_res.verdict.exit_code == kExitPartial);
    CHECK_THAT(format_unified_audit_json(not_meas_res), ContainsSubstring("copper-overlap.not-measured"));
    CHECK_THAT(render_unified_audit_html(not_meas_res), ContainsSubstring("<td>copper-overlap.not-measured</td>"));

    // 4. CLI --copper-overlap and --plan determinism (1 thread == 4 threads) and error handling.
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_copper_overlap_item252";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    const auto write_file = [&](const char* name, const std::string& text) {
        std::ofstream f(at(name), std::ios::binary);
        f << text;
    };
    const auto read_all = [&](const char* name) {
        std::ifstream f(at(name), std::ios::binary);
        std::ostringstream s;
        s << f.rdbuf();
        return s.str();
    };
    std::ostringstream out, err;
    const auto run = [&](const std::vector<std::string>& args) {
        out.str("");
        err.str("");
        return run_cli(args, out, err);
    };

    write_file("board.kicad_pcb", make_4l_board(overlap_copper, default_4l_stackup()));
    write_file("pass.json", R"({"schema_version":1,"nets":{"HS_GATE":"switching"},"pairs":[{"between":["HS_GATE","GND"],"max_capacitance_pf":50}]})");
    write_file("fail.json", R"({"schema_version":1,"nets":{"HS_GATE":"switching"},"pairs":[{"between":["HS_GATE","GND"],"max_capacitance_pf":5}]})");
    write_file("plan.json", plan_json);
    write_file("bad.json", "{}");
    const std::string pcb_path = at("board.kicad_pcb");

    CHECK(run({"--pcb-in", pcb_path, "--copper-overlap", at("pass.json"), "--threads", "1",
               "--audit-json", at("1.json"), "--report-html", at("1.html")}) == kExitOk);
    INFO(err.str());
    CHECK_THAT(out.str(), ContainsSubstring("copper_overlap_passed=1, copper_overlap_failed=0, copper_overlap_unknown=0"));
    CHECK(run({"--pcb-in", pcb_path, "--copper-overlap", at("pass.json"), "--threads", "4",
               "--audit-json", at("4.json"), "--report-html", at("4.html")}) == kExitOk);
    CHECK(read_all("1.json") == read_all("4.json"));
    CHECK(read_all("1.html") == read_all("4.html"));
    CHECK_THAT(read_all("1.json"), ContainsSubstring("\"copper_overlap\""));

    // Fail via --copper-overlap and via --plan.
    CHECK(run({"--pcb-in", pcb_path, "--copper-overlap", at("fail.json")}) == kExitDrcFailed);
    CHECK_THAT(out.str(), ContainsSubstring("copper_overlap_failed=1"));
    CHECK(run({"--pcb-in", pcb_path, "--plan", at("plan.json"), "--audit-board"}) == kExitDrcFailed);
    CHECK_THAT(out.str(), ContainsSubstring("copper_overlap_failed=1"));

    // Error paths.
    CHECK(run({"--pcb-in", pcb_path, "--copper-overlap"}) == kExitUsage);
    CHECK(run({"--copper-overlap", at("pass.json")}) == kExitUsage);
    CHECK(run({"--pcb-in", pcb_path, "--copper-overlap", at("bad.json")}) == kExitUsage);
    CHECK(run({"--pcb-in", pcb_path, "--copper-overlap", at("missing.json")}) == kExitError);
    CHECK(run({"--pcb-in", pcb_path, "--copper-overlap", at("pass.json"), "--audit-json", at("pass.json")}) ==
          kExitUsage);

    fs::remove_all(dir);
}
