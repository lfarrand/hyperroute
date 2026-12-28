// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "kr/auto_part_move.hpp"
#include "kr/place_route_loop.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;
const std::string first = "00000000-0000-4000-8000-000000000001";
const std::string second = "00000000-0000-4000-8000-000000000002";

std::string connector() {
    return R"((kicad_pcb (version 20241229) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user)
  (5 "F.SilkS" user) (25 "Edge.Cuts" user) (31 "F.CrtYd" user))
 (net 0 "") (net 1 "SIG")
 (gr_rect (start -2 0) (end 22 16) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
 (footprint "T:Connector" (layer "F.Cu") (at 2 10)
  (property "Reference" "J1" (at 0 0) (layer "F.SilkS") (hide yes))
  (fp_rect (start -0.6 -0.6) (end 0.6 0.6) (stroke (width 0.05) (type solid)) (fill none) (layer "F.CrtYd"))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG") (uuid "00000000-0000-4000-8000-000000000011")))
 (footprint "T:Load" (layer "F.Cu") (at 18 10)
  (property "Reference" "U1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG") (uuid "00000000-0000-4000-8000-000000000012")))
 (segment (start 2 10) (end 10 8) (width 0.2) (layer "F.Cu") (net 1) (uuid "00000000-0000-4000-8000-000000000001"))
 (segment (start 18 10) (end 10 8) (width 0.2) (layer "F.Cu") (net 1) (uuid "00000000-0000-4000-8000-000000000002"))
 (zone (net 0) (net_name "") (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000013")
  (name "Connector stop") (hatch edge 0.5)
  (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints not_allowed))
  (polygon (pts (xy 0 9) (xy 1.89999 9) (xy 1.89999 11) (xy 0 11))))
))";
}

AutoPartMoveOptions request() {
    AutoPartMoveOptions opt;
    opt.parts.push_back({"J1", 800, {2000, 10000, 3000, 10000}});
    return opt;
}

void check_route(const KiCadPcb& pcb) {
    const auto placement = extract_placement_board(pcb);
    CHECK(check_placement_legality(placement).legal);
    const auto board = build_verifier_board_from_kicad_pcb(pcb, placement, nullptr);
    RouteResult result;
    result.nets.resize(board.nets.size());
    REQUIRE(pcb.segments.size() == 2);
    for (const auto& s : pcb.segments) {
        REQUIRE(s.net_name == "SIG");
        REQUIRE(s.layer == "F.Cu");
        CHECK(s.width_um == 200);
        CHECK(s.end_um.x == 10000);
        CHECK(s.end_um.y == 8000);
        CHECK(s.start_um.y == 10000);
        REQUIRE((s.uuid == first || s.uuid == second));
        CHECK(s.start_um.x == (s.uuid == first ? 2500 : 18000));
        result.nets.at(board.net_index(s.net_name)).wires.push_back(
            {board.layer_index(s.layer), s.width_um, {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
    }
    REQUIRE(pcb.find_footprint("J1"));
    REQUIRE(pcb.find_footprint("U1"));
    CHECK(pcb.find_footprint("J1")->position_um.x == 2500);
    CHECK(pcb.find_footprint("U1")->position_um.x == 18000);
    CHECK(verify_routes(board, result, {}).empty());
    CHECK(krtest::copper_connected(board, result, board.net_index("SIG")));
}

void blocked(const std::string& input, const AutoPartMoveOptions& opt, const std::string& reason) {
    const auto result = auto_part_move(input, opt);
    CHECK(result.board == input);
    REQUIRE(result.reports.size() == 1);
    const auto& r = result.reports.front();
    CHECK(r.refusal == reason);
    CHECK(r.old_um.x == r.new_um.x);
    CHECK(r.old_um.y == r.new_um.y);
    CHECK(r.displacement_um == 0);
    CHECK(r.corrected.empty());
}
}  // namespace

TEST_CASE("Move the connector to the first clear position", "[auto-part-move]") {
    const auto input = connector();
    REQUIRE_FALSE(check_placement_legality(extract_placement_board_from_text(input)).legal);
    const auto result = auto_part_move(input, request());
    REQUIRE(result.reports.size() == 1);
    const auto& r = result.reports.front();
    INFO(r.refusal);
    REQUIRE(r.refusal.empty());
    CHECK(r.reference == "J1");
    CHECK(r.old_um.x == 2000);
    CHECK(r.new_um.x == 2500);
    CHECK(r.new_um.y == r.old_um.y);
    CHECK(r.displacement_um == 500);
    REQUIRE(r.corrected.size() == 1);
    CHECK(r.corrected.front().find("footprint_keepout_collision J1 Connector stop") != std::string::npos);
    CHECK(auto_part_move(input, request()).board == result.board);
    check_route(read_kicad_pcb(result.board));
    blocked(result.board, request(), "No violation");
    if (const char* path = std::getenv("KR_AUTO_MOVE_EXPORT")) {
        std::ofstream out(std::filesystem::path(path) / "accepted.kicad_pcb", std::ios::binary);
        out << result.board;
        out.close();
        REQUIRE(out.good());
    }
    if (const char* path = std::getenv("KR_AUTO_MOVE_IMPORT")) check_route(read_kicad_pcb_file(path));
}

TEST_CASE("Refuse a blocked connector move without a partial edit", "[auto-part-move]") {
    auto input = connector();
    auto opt = request();
    SECTION("The attached track has a KiCad lock") {
        input.insert(input.find("(end 10 8)"), "(locked yes) ");
        blocked(input, opt, "Locked track " + first);
    }
    SECTION("The caller locks the attached track") {
        opt.rigid_track_uuids.insert(first);
        blocked(input, opt, "Locked track " + first);
    }
    SECTION("The caller fixes the part") {
        opt.parts.front().fixed = true;
        blocked(input, opt, "Fixed part J1");
    }
    SECTION("The part has a KiCad lock") {
        input.insert(input.find("(at 2 10)"), "(locked yes) ");
        blocked(input, opt, "Fixed part J1");
    }
    SECTION("The displacement limit is one micrometre too small") {
        opt.parts.front().max_displacement_um = 499;
        blocked(input, opt, "No correction within the displacement limit and region");
    }
    SECTION("The region excludes every clear position") {
        opt.parts.front().region_um.x1 = 2499;
        blocked(input, opt, "No correction within the displacement limit and region");
    }
    SECTION("No displacement is permitted") {
        opt.parts.front().max_displacement_um = 0;
        blocked(input, opt, "No grid position in the region within the displacement limit");
    }
    SECTION("The caller protects this net") {
        opt.protected_nets.insert("SIG");
        blocked(input, opt, "Protected net SIG");
    }
    SECTION("The connector belongs to a differential pair") {
        for (auto pos = input.find("SIG"); pos != std::string::npos; pos = input.find("SIG", pos + 5))
            input.replace(pos, 3, "USB_P");
        input.insert(input.find("(gr_rect"), "(net 2 \"USB_N\") ");
        blocked(input, opt, "Protected differential pair USB_P");
    }
    SECTION("An invalid pitch cannot start a search") {
        opt.pitch_um = 0;
        blocked(input, opt, "Invalid grid, region or displacement limit");
    }
    SECTION("A new collision cannot replace the old one") {
        input.insert(input.rfind(')'), R"((footprint "T:Stop" (layer "F.Cu") (at 3.5 10)
            (property "Reference" "J2" (at 0 0) (layer "F.SilkS") (hide yes))
            (fp_rect (start -0.6 -0.6) (end 0.6 0.6) (stroke (width 0.05) (type solid)) (fill none) (layer "F.CrtYd"))))");
        blocked(input, opt, "New violation: courtyard_overlap J1 J2");
    }
    SECTION("A break in the path is an open connection") {
        input.replace(input.find("(end 10 8)"), 10, "(end 9 8)");
        blocked(input, opt, "Open connection on SIG");
    }
    SECTION("A part outside the list stays fixed") {
        opt.parts.clear();
        CHECK(auto_part_move(input, opt).board == input);
    }
}

TEST_CASE("Move the end of one track and keep the far pad fixed", "[auto-part-move]") {
    auto input = connector();
    input.erase(input.find("(segment"), input.rfind("(segment") - input.find("(segment"));
    input.replace(input.find("(end 10 8)"), 10, "(end 2 10)");
    auto opt = request();
    opt.parts.push_back({"U1", 100, {17900, 10000, 18100, 10000}, true});
    const auto result = auto_part_move(input, opt);
    REQUIRE(result.reports.size() == 2);
    REQUIRE(result.reports[0].refusal.empty());
    CHECK(result.reports[1].refusal == "Fixed part U1");
    const auto pcb = read_kicad_pcb(result.board);
    REQUIRE(pcb.segments.size() == 1);
    CHECK(pcb.segments.front().start_um.x == 18000);
    CHECK(pcb.segments.front().end_um.x == 2500);
}

TEST_CASE("Use both axes and prefer the move that corrects more violations", "[auto-part-move]") {
    auto input = connector();
    auto opt = request();
    opt.pitch_um = 100;
    opt.parts.front().region_um = {2000, 9800, 2800, 10200};
    // A second rule area requires another 100 um. The first correction alone is insufficient.
    input.insert(input.rfind(')'), R"((zone (net 0) (net_name "") (layer "F.Cu")
        (uuid "00000000-0000-4000-8000-000000000014") (name "Second stop") (hatch edge 0.5)
        (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints not_allowed))
        (polygon (pts (xy 0 9) (xy 1.99999 9) (xy 1.99999 11) (xy 0 11)))))");
    const auto result = auto_part_move(input, opt);
    const auto& report = result.reports.at(0);
    INFO(report.refusal);
    REQUIRE(report.corrected.size() == 2);
    CHECK(report.displacement_um == 600);
    CHECK(report.new_um.x == 2600);
    CHECK(report.new_um.y == 10000);
    opt.parts.front().region_um.y0 = 10100;
    const auto diagonal = auto_part_move(input, opt);
    REQUIRE(diagonal.reports.at(0).corrected.size() == 2);
    CHECK(diagonal.reports.at(0).new_um.y == 10100);
    CHECK(diagonal.reports.at(0).new_um.x == 2600);
}

TEST_CASE("Keep a locked via fixed on a single leg", "[auto-part-move]") {
    auto input = connector();
    input.erase(input.rfind("(segment"), input.find("(zone") - input.rfind("(segment"));
    input.insert(input.find("(zone"), R"((via (at 10 8) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu")
        (locked yes) (net 1) (uuid "00000000-0000-4000-8000-000000000015"))
        (segment (start 10 8) (end 18 10) (width 0.2) (layer "B.Cu") (net 1)
        (uuid "00000000-0000-4000-8000-000000000002")))");
    input.replace(input.rfind("(layers \"F.Cu\")"), 15, "(layers \"B.Cu\")");
    const auto result = auto_part_move(input, request());
    INFO(result.reports.at(0).refusal);
    REQUIRE(result.reports.at(0).displacement_um == 500);
    const auto pcb = read_kicad_pcb(result.board);
    REQUIRE(pcb.vias.size() == 1);
    CHECK(pcb.vias.front().locked);
    CHECK(pcb.vias.front().position_um.x == 10000);
    CHECK(pcb.vias.front().position_um.y == 8000);
}

TEST_CASE("Use the same axis order for equal distances", "[auto-part-move]") {
    auto input = connector();
    const auto start = input.find("(xy 0 9)");
    input.replace(start, input.find("))))", start) - start,
                  "(xy 1.91 9.91) (xy 2.09 9.91) (xy 2.09 10.09) (xy 1.91 10.09");
    auto opt = request();
    opt.pitch_um = 100;
    opt.parts.front().region_um = {1200, 9200, 2800, 10800};
    const auto result = auto_part_move(input, opt);
    INFO(result.reports.at(0).refusal);
    REQUIRE(result.reports.at(0).displacement_um == 700);
    CHECK(result.reports.at(0).new_um.x == 2700);
    CHECK(result.reports.at(0).new_um.y == 10000);
}

TEST_CASE("Check pad keepouts and the drill in a plated connector pad", "[auto-part-move]") {
    auto input = connector();
    input.replace(input.find("smd circle"), 10, "thru_hole circle");
    input.replace(input.find("(layers \"F.Cu\")"), 15, "(drill 0.4) (layers \"*.Cu\")");
    input.replace(input.find("(pads allowed)"), 14, "(pads not_allowed)");
    const auto result = auto_part_move(input, request());
    INFO(result.reports.at(0).refusal);
    REQUIRE(result.reports.at(0).corrected.size() == 2);
    CHECK(result.reports.at(0).displacement_um == 500);
    check_route(read_kicad_pcb(result.board));
}
