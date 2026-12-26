// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/isolation_slots.hpp"
#include "kr/kicad_pcb.hpp"

namespace {
using namespace kr;

// Synthetic board and requirements. The two pads have an 8 mm gap.
const std::string spec = R"({"schema_version":1,"domains":{"A":["HV"],"B":["LV"]},
 "pairs":[{"between":["A","B"],"working_voltage_v":400,"peak_voltage_v":600,
 "insulation_type":"basic","pollution_degree":2,"material_group":"IIIa",
 "standard":"Example","edition":"1","supplied_by":"Designer",
 "min_clearance_mm":6,"min_creepage_mm":10,"min_slot_width_mm":1}]})";

std::string board(const std::string& extra = "", int height = 40) {
    return R"((kicad_pcb (version 20260206) (generator "pcbnew") (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net 0 "") (net 1 "HV") (net 2 "LV") (net 3 "X")
      (gr_rect (start 0 0) (end 40 )" + std::to_string(height) + R"() (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Test:Pad" (layer "F.Cu") (at 10 20) (property "Reference" "J1")
        (pad "1" smd circle (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV")))
      (footprint "Test:Pad" (layer "F.Cu") (at 20 20) (property "Reference" "J2")
        (pad "1" smd circle (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
    )" + extra + ")";
}

InsulationPairResult inspect(const std::string& text, const InsulationSpec& input = parse_insulation_json(spec)) {
    return audit_insulation(read_kicad_pcb(text), input).pairs.at(0);
}

void rejected(const InsulationPairResult& pair, const std::string& reason) {
    REQUIRE(pair.isolation_slots);
    CHECK(pair.isolation_slots->proposals.empty());
    const auto& reasons = pair.isolation_slots->rejections;
    CHECK(std::any_of(reasons.begin(), reasons.end(), [&](const auto& s) { return s.find(reason) != std::string::npos; }));
}

TEST_CASE("Isolation slots correct creepage and preserve the original failure", "[isolation_slots]") {
    const auto pair = inspect(board());
    REQUIRE(pair.result == InsulationResult::Fail);
    REQUIRE(pair.checks.at(0).result == InsulationResult::Pass);
    REQUIRE(pair.checks.at(1).finding == InsulationFindingKind::CreepageLow);
    REQUIRE(pair.isolation_slots);
    const auto& proposals = pair.isolation_slots->proposals;
    REQUIRE(proposals.size() == 6);
    for (const auto& slot : proposals) {
        CHECK(slot.width_um == 1000);
        CHECK(slot.creepage_before_mm == 8);
        CHECK(slot.creepage_after_mm >= 10);
        CHECK(slot.gain_mm == slot.creepage_after_mm - 8);
        CHECK(slot.creepage_margin_mm >= 0);
        CHECK(slot.air_mm == 8);
        CHECK(slot.air_margin_mm == 2);
        CHECK(slot.copper_gap_um >= pair.isolation_slots->limits.copper_gap_um);
        CHECK(slot.edge_gap_um >= pair.isolation_slots->limits.web_um);
        CHECK_FALSE(slot.hole_gap_um);
        for (const char* name : {"mechanical board strength", "flex fatigue", "thermal conductivity reduction"})
            CHECK(std::find(slot.not_checked.begin(), slot.not_checked.end(), name) != slot.not_checked.end());
    }
    const auto& first = proposals.front();
    CHECK(first.start_um.x == 15000);
    CHECK(first.start_um.y == 15000);
    CHECK(first.end_um.x == 15000);
    CHECK(first.end_um.y == 25000);
    CHECK(first.copper_gap_um == 3500);
    CHECK(first.edge_gap_um == 14500);
    // Compare with a separate board that has the same 1 x 11 mm slot.
    const auto actual = inspect(board(R"(
      (footprint "Test:Slot" (layer "F.Cu") (at 15 20) (property "Reference" "H1")
        (pad "" np_thru_hole oval (at 0 0) (size 1 11) (drill oval 1 11) (layers "*.Cu" "*.Mask"))))"));
    REQUIRE(actual.result == InsulationResult::Pass);
    REQUIRE(actual.surface_distance_mm);
    CHECK(std::abs(*actual.surface_distance_mm - first.creepage_after_mm) < 1e-8);
    CHECK_FALSE(actual.isolation_slots);
}

TEST_CASE("Isolation slots need a known width, sufficient space and a pass for air", "[isolation_slots]") {
    auto input = parse_insulation_json(spec);
    auto& record = input.pairs.front().record;
    record.min_slot_width_mm.reset();
    rejected(inspect(board(), input), "min_slot_width_mm");
    record.min_slot_width_mm = 8;
    rejected(inspect(board(), input), "too narrow");
    record.min_slot_width_mm = 1;
    record.min_clearance_mm = 9;
    const auto pair = inspect(board(), input);
    CHECK(pair.checks.at(0).finding == InsulationFindingKind::ClearanceLow);
    CHECK_FALSE(pair.isolation_slots);
    rejected(inspect(board("", 24)), "board edge");

    BoardAuditOptions options;
    options.insulation = parse_insulation_json(spec);
    options.min_inside_radius_um = 4100;
    const auto pcb = read_kicad_pcb(board());
    rejected(audit_board(pcb, nullptr, options).insulation.pairs.at(0), "too narrow");
    options.min_inside_radius_um = 800;
    KiCadDesignRules rules;
    rules.board_rules.min_copper_edge_clearance_um = 3500;
    rejected(audit_board(pcb, &rules, options).insulation.pairs.at(0), "too narrow");
    rules.board_rules.min_copper_edge_clearance_um = 1000;
    const auto report = audit_board(pcb, &rules, options);
    REQUIRE(report.insulation.pairs.at(0).isolation_slots);
    CHECK(report.insulation.pairs.at(0).isolation_slots->proposals.at(0).width_um == 1600);
    auto limits = isolation_slot_limits(800, report.fab_profile.profile, &rules, false);
    rejected(audit_insulation(pcb, options.insulation, limits).pairs.at(0), "Refill");
    limits.fills_current = true;
    limits.cutter_width_um = 0;
    rejected(audit_insulation(pcb, options.insulation, limits).pairs.at(0), "cutter diameter");
}

TEST_CASE("Isolation slots keep clear of copper and holes on all layers", "[isolation_slots]") {
    for (const auto* extra : {
             R"((segment (start 12 16) (end 18 16) (width 0.2) (layer "In1.Cu") (net 3)))",
             R"((footprint "Test:X" (layer "B.Cu") (at 15 16) (property "Reference" "X1")
                 (pad "1" smd rect (at 0 0) (size 5 1) (layers "B.Cu") (net 3 "X"))))",
             R"((zone (net 3) (net_name "X") (layer "In2.Cu") (fill yes)
                 (polygon (pts (xy 12 15) (xy 18 15) (xy 18 16) (xy 12 16)))
                 (filled_polygon (layer "In2.Cu") (pts (xy 12 15) (xy 18 15) (xy 18 16) (xy 12 16)))))"}) {
        CAPTURE(extra);
        rejected(inspect(board(extra)), "copper");
    }
    const auto via = inspect(board(R"((via (at 15 16) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 3)))"));
    REQUIRE(via.isolation_slots);
    CHECK(via.isolation_slots->rejections.size() == 2);
    REQUIRE(via.isolation_slots->proposals.size() == 4);
    CHECK(via.isolation_slots->proposals.front().hole_gap_um);
    const auto hole = inspect(board(R"(
      (footprint "Test:Hole" (layer "F.Cu") (at 15 16) (property "Reference" "H1")
        (pad "" np_thru_hole circle (at 0 0) (size 0.4 0.4) (drill 0.4) (layers "*.Cu" "*.Mask"))))"));
    REQUIRE(hole.isolation_slots);
    CHECK(hole.isolation_slots->rejections.at(0).find("hole") != std::string::npos);
    REQUIRE_FALSE(hole.isolation_slots->proposals.empty());
    CHECK(hole.isolation_slots->proposals.front().hole_gap_um);
}

TEST_CASE("A second short surface path prevents a false slot proposal", "[isolation_slots]") {
    rejected(inspect(board(R"(
      (segment (start 9 35) (end 10 35) (width 2) (layer "F.Cu") (net 1))
      (segment (start 20 35) (end 21 35) (width 2) (layer "F.Cu") (net 2)))")), "creepage");
    // A path through this pad can be less than 10 mm, even if the slot clears the pad.
    rejected(inspect(board(R"(
      (footprint "Test:X" (layer "B.Cu") (at 11 19) (property "Reference" "X1")
        (pad "1" smd circle (at 0 0) (size 0.4 0.4) (layers "B.Cu") (net 3 "X"))))")), "shorter path");
}

TEST_CASE("Isolation slot reports agree for one and four threads and preserve board bytes", "[isolation_slots]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_item253_slots";
    fs::create_directories(dir);
    auto path = [&](const std::string& name) { return (dir / name).string(); };
    auto read = [&](const std::string& name) {
        std::ifstream file(path(name), std::ios::binary);
        REQUIRE(file);
        std::ostringstream bytes;
        bytes << file.rdbuf();
        file.close();
        return bytes.str();
    };
    std::ofstream(path("board.kicad_pcb"), std::ios::binary) << board();
    std::ofstream(path("spec.json"), std::ios::binary) << spec;
    for (const std::string threads : {"1", "4"}) {
        std::ostringstream out, err;
        const int status = run_cli({"--pcb-in", path("board.kicad_pcb"), "--insulation-domains", path("spec.json"),
                                    "--threads", threads, "--audit-json", path(threads + ".json"),
                                    "--report-html", path(threads + ".html")}, out, err);
        INFO(err.str());
        REQUIRE(status == kExitDrcFailed);
        CHECK(read("board.kicad_pcb") == board());
    }
    const auto json = read("1.json");
    CHECK(json == read("4.json"));
    CHECK(read("1.html") == read("4.html"));
    CHECK(read("1.html").find("mechanical board strength") != std::string::npos);
    for (const auto* field : {"\"isolation_slots\"", "\"start_mm\":[15,15]", "\"gain_mm\"", "\"air_margin_mm\":2",
                              "\"not_checked\"", "mechanical board strength"})
        CHECK(json.find(field) != std::string::npos);
    fs::remove_all(dir);
}

}  // namespace
