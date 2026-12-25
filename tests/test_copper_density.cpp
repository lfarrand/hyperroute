// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <sstream>
#include <stdexcept>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/copper_density.hpp"
#include "strict_json.hpp"

using namespace kr;

namespace {

KiCadPcb board(const std::string& extra) {
    return read_kicad_pcb(R"((kicad_pcb (version 20241229)
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start -2 1) (end 5 6) (layer "Edge.Cuts"))
      )" + extra + ")");
}

std::string zone(std::string layer) {
    // The zone outline covers the board. Only the left half of the first cell has fill.
    return "(zone (layer \"" + layer + R"(") (fill yes)
      (polygon (pts (xy -2 1) (xy 5 1) (xy 5 6) (xy -2 6)))
      (filled_polygon (pts (xy -2 1) (xy 0.5 1) (xy 0.5 6) (xy -2 6)))))";
}

const auto limits = R"({"schema_version":1,"min_fraction":0.1,"max_fraction":0.5,
                         "max_pair_delta":0.2,"max_dielectric_delta_um":50})";

}  // namespace

TEST_CASE("Density counts the union and weights partial cells by board area", "[density]") {
    const auto pcb = board(zone("F.Cu") + zone("B.Cu") + zone("F.Cu") + R"(
      (segment (start -1 2) (end -1 4) (width 1) (layer "F.Cu"))
      (footprint "P" (layer "F.Cu") (at -1 2)
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu"))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(limits));
    REQUIRE(d.issue.empty());
    REQUIRE(d.layers.size() == 2);
    CHECK(d.board_mm2 == std::vector<double>{25, 10});
    for (const auto& layer : d.layers) {
        CHECK(layer.fraction == Catch::Approx(12.5 / 35));
        REQUIRE(layer.cells.size() == 2);
        CHECK(layer.cells[0].fraction == 0.5);
        CHECK_FALSE(layer.cells[0].outside);
        CHECK(layer.cells[1].fraction == 0);
        CHECK(layer.cells[1].outside);
    }
    REQUIRE(d.pairs.size() == 1);
    CHECK(d.pairs[0].delta == 0);
    CHECK_FALSE(d.pairs[0].outside);
    CHECK_FALSE(d.stackup_issue.empty());
}

TEST_CASE("Density excludes cutouts and clips fill at the board edge", "[density]") {
    const auto d = audit_copper_density(board(R"(
      (gr_rect (start -1 2) (end 1 4) (layer "Edge.Cuts"))
      (zone (layer "F.Cu") (filled_polygon (pts (xy -5 -1) (xy 8 -1) (xy 8 8) (xy -5 8)))))"),
      parse_density_profile(limits));
    REQUIRE(d.board_mm2 == std::vector<double>{21, 10});
    REQUIRE(d.layers.size() == 2);
    CHECK(d.layers[0].fraction == 1);
    CHECK(d.layers[1].fraction == 0);
    CHECK(d.layers[0].cells.at(0).outside);
    REQUIRE(d.pairs.size() == 1);
    CHECK(d.pairs[0].delta == 1);
    CHECK(d.pairs[0].outside);
    CHECK(d.layers[1].cells.at(1).pair_outside);
}

TEST_CASE("Density needs saved fill on each copper layer and closed edges", "[density]") {
    auto pcb = board(zone("F.Cu"));
    pcb.zones[0].layers.push_back("B.Cu");
    CHECK_FALSE(audit_copper_density(pcb).issue.empty());
    pcb.zones[0].is_keepout = true;
    CHECK(audit_copper_density(pcb).layers.at(0).fraction == 0);
    pcb.zones[0].is_keepout = false;
    pcb.zones[0].layers.pop_back();
    CHECK_FALSE(audit_copper_density(pcb, {}, true).issue.empty());
    pcb.zones[0].filled_polygons.clear();
    const auto res = run_unified_board_audit(pcb);
    CHECK(res.board_audit.copper_density.layers.empty());
    CHECK(render_unified_audit_html(res).find("Refill") != std::string::npos);
    CHECK_FALSE(audit_copper_density(board(R"((gr_line (start 0 0) (end 0 2) (layer "Edge.Cuts")))")).issue.empty());
}

TEST_CASE("Density compares opposite layers and sums dielectric plies", "[density]") {
    auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229)
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
      (setup (stackup
        (layer "F.Cu" (type "copper"))
        (layer "dielectric 1" (type "prepreg") (thickness 0.1) addsublayer (type "prepreg") (thickness 0.1))
        (layer "In1.Cu" (type "copper"))
        (layer "dielectric 2" (type "core") (thickness 1))
        (layer "In2.Cu" (type "copper"))
        (layer "dielectric 3" (type "prepreg") (thickness 0.3))
        (layer "B.Cu" (type "copper"))))
      (gr_rect (start 0 0) (end 5 5) (layer "Edge.Cuts"))
      (via (at 2.5 2.5) (size 2) (drill 1) (layers "F.Cu" "B.Cu"))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(limits));
    CHECK(d.stackup_issue.empty());
    REQUIRE(d.dielectrics.size() == 1);
    CHECK(d.dielectrics[0].delta == Catch::Approx(100));
    CHECK(d.dielectrics[0].outside);
    REQUIRE(d.pairs.size() == 2);
    CHECK(d.pairs[1].first == "In1.Cu");
    CHECK(d.pairs[1].second == "In2.Cu");
    for (const auto& l : d.layers)
        CHECK(l.fraction == Catch::Approx(std::numbers::pi * 0.75 / 25).margin(0.0001));
    pcb.stackup.dielectrics.back().thickness_um = 200;
    CHECK(audit_copper_density(pcb).dielectrics.at(0).delta == 0);
    pcb.stackup.dielectrics.back().thickness_um.reset();
    CHECK_FALSE(audit_copper_density(pcb).stackup_issue.empty());
}

TEST_CASE("Density flags unequal cells even if opposite layer totals match", "[density]") {
    const auto pcb = board(R"(
      (footprint "X" (layer "F.Cu") (at 0 0)
        (pad "1" smd rect (at -1 3.5) (size 2 5) (layers "F.Cu"))
        (pad "2" smd rect (at 4 3.5) (size 2 5) (layers "B.Cu"))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(limits));
    REQUIRE(d.pairs.size() == 1);
    CHECK(d.pairs[0].delta == 0);
    CHECK_FALSE(d.pairs[0].outside);
    CHECK(d.layers[0].cells[0].fraction == 0.4);
    CHECK(d.layers[1].cells[1].fraction == 1);
    for (const auto& layer : d.layers)
        for (const auto& cell : layer.cells) CHECK(cell.pair_outside);
}

TEST_CASE("Density keeps blank cells separate from bare board and honours drill cutouts", "[density]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (gr_poly (pts (xy 0 0) (xy 10 0) (xy 10 5) (xy 5 5) (xy 5 10) (xy 0 10)) (layer "Edge.Cuts"))
      (footprint "A" (layer "F.Cu") (at 2 2)
        (pad "1" thru_hole circle (at 0 0) (size 3 3) (layers "*.Cu") (drill oval 1 2)))
      (zone (layer "F.Cu") (filled_polygon (pts (xy 0 0) (xy 5 0) (xy 5 5) (xy 0 5))))))");
    BoardAuditOptions opt;
    opt.density_profile = parse_density_profile(limits);
    const auto a = audit_board(pcb, nullptr, opt);
    const auto& d = a.copper_density;
    REQUIRE(d.board_mm2 == std::vector<double>{25, 25, 25, 0});
    const auto& cells = d.layers.at(0).cells;
    CHECK(cells[0].fraction == Catch::Approx(1 - (1 + std::numbers::pi / 4) / 25).margin(0.0001));
    CHECK(cells[2].outside);
    CHECK_FALSE(cells[3].outside);
    CHECK(format_board_audit_json(a).find(",null]}") != std::string::npos);
}

TEST_CASE("Density reads holes in the saved fill and ignores the zone outline", "[density]") {
    // The two coincident bridge edges join a 1 mm square hole to the outside.
    const auto pcb = board(R"(
      (zone (layer "F.Cu")
        (filled_polygon (pts (xy -2 1) (xy 3 1) (xy 3 6) (xy -2 6)
          (xy -2 2) (xy 0 2) (xy 0 3) (xy 1 3) (xy 1 2) (xy 0 2) (xy -2 2)))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(
        R"({"schema_version":1,"max_pair_delta":0.96})"));
    CHECK(d.layers.at(0).cells.at(0).fraction == Catch::Approx(24.0 / 25));
    CHECK_FALSE(d.layers.at(0).cells.at(0).pair_outside);
    CHECK(d.layers.at(0).fraction == Catch::Approx(24.0 / 35));
}

TEST_CASE("Density measures a track arc with two round ends", "[density]") {
    const auto d = audit_copper_density(board(R"(
      (arc (start -1 3) (mid 0 2) (end 1 3) (width 0.5) (layer "F.Cu")))"));
    const double area = std::numbers::pi * (0.5 + 0.25 * 0.25);
    CHECK(d.layers.at(0).cells.at(0).fraction == Catch::Approx(area / 25).margin(0.0001));
}

TEST_CASE("Density refuses an unsupported or stale copper model", "[density]") {
    const auto graphic = board(R"((gr_text "A" (at 0 2) (layer "F.Cu")))");
    CHECK_FALSE(audit_copper_density(graphic).issue.empty());
    auto raw = zone("F.Cu");
    raw.replace(raw.find("fill yes"), 8, "fill no");
    CHECK_FALSE(audit_copper_density(board(raw)).issue.empty());
    auto pcb = board(R"((via (at 1 2) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu")))");
    pcb.vias.at(0).remove_unused_layers = true;
    CHECK_FALSE(audit_copper_density(pcb).issue.empty());
}

TEST_CASE("Density is advisory and has no implicit profile", "[density]") {
    const auto pcb = board(zone("F.Cu"));
    const auto plain = run_unified_board_audit(pcb);
    CHECK_FALSE(plain.board_audit.copper_density.pairs.at(0).outside);
    UnifiedAuditOptions opt;
    opt.board_audit.density_profile = parse_density_profile(limits);
    const auto res = run_unified_board_audit(pcb, nullptr, opt);
    CHECK(res.verdict.exit_code == plain.verdict.exit_code);
    CHECK(res.board_audit.copper_density.pairs.at(0).outside);
    const auto html = render_unified_audit_html(res);
    CHECK(html.find("review aid") != std::string::npos);
    CHECK(html.find("Density map: F.Cu") != std::string::npos);
    CHECK(html.find("Density map: B.Cu") != std::string::npos);
    for (const auto& json : {format_unified_audit_json(res), format_board_audit_json(res.board_audit)}) {
        detail::JsonValue root;
        std::string error;
        REQUIRE(detail::StrictJsonParser(json).parse(root, error));
        CHECK(root.obj_val.at("copper_density").obj_val.at("layers").arr_val.size() == 2);
    }
    for (const char* bad : {"{}", "garbage", R"({"schema_version":1,"max_pair_delta":1.1})",
                            R"({"schema_version":1,"min_fraction":0.6,"max_fraction":0.4})",
                            R"({"schema_version":1,"max_pair_delta":-1})",
                            R"({"schema_version":1,"unknown":1})"})
        CHECK_THROWS_AS(parse_density_profile(bad), std::invalid_argument);
}

TEST_CASE("Density CLI reads the profile and protects both inputs", "[density][cli]") {
    namespace fs = std::filesystem;
    std::ostringstream out, err;
    const auto dir = fs::temp_directory_path() /
                     ("kr_density_" + std::to_string(reinterpret_cast<std::uintptr_t>(&out)));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};
    const auto pcb = (dir / "board.kicad_pcb").string();
    const auto profile = (dir / "limits.json").string();
    const auto report = (dir / "audit.json").string();
    const auto raw = board(zone("F.Cu")).raw_text;
    REQUIRE((std::ofstream(pcb) << raw).good());
    REQUIRE((std::ofstream(profile) << limits).good());
    CHECK(run_cli({"--density-profile"}, out, err) == 64);
    CHECK(run_cli({"--density-profile", profile}, out, err) == 64);
    CHECK(run_cli({"--pcb-in", pcb, "--density-profile", profile, "--audit-json", profile}, out, err) == 64);
    CHECK(run_cli({"--pcb-in", pcb, "--density-profile", pcb}, out, err) == 64);
    CHECK(run_cli({"--pcb-in", pcb, "--density-profile", report}, out, err) == 1);
    const int plain = run_cli({"--pcb-in", pcb, "--audit-board"}, out, err);
    const int checked = run_cli({"--pcb-in", pcb, "--density-profile", profile, "--audit-json", report}, out, err);
    INFO(err.str());
    REQUIRE(checked == plain);
    CHECK(out.str().find("copper density review aid") != std::string::npos);
    std::ostringstream json;
    json << std::ifstream(report).rdbuf();
    CHECK(json.str().find(R"("max_pair_delta":0.2)") != std::string::npos);
    CHECK(json.str().find(R"("pair_outside":true)") != std::string::npos);
    std::ostringstream saved;
    saved << std::ifstream(pcb).rdbuf();
    CHECK(saved.str() == raw);
}
