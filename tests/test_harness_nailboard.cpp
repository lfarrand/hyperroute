// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/harness_nailboard.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Kind = NailboardKind;
using Generator = HarnessNailboardGenerator;

NailboardBundle bundle(std::string id, std::string from, std::string to,
                        std::vector<NailboardPoint3> path, std::vector<std::string> wires) {
    return {id, from, to, path, wires, 12, "loom", 0.5, std::nullopt, false};
}

NailboardJob branch() {
    NailboardJob j;
    j.width_mm = 600;
    j.height_mm = 400;
    j.nodes = {{"A"}, {"B"}, {"C"}, {"J", Kind::breakout}, {"S", Kind::splice},
               {"G", Kind::grommet}, {"K", Kind::clamp}};
    j.wires = {
        {"W1", {"A", "1", "T1", 3, 0.5}, {"B", "9", "T2", 4, 1}, 16, "red", "PVC", 3, 12, ""},
        {"W2", {"A", "2", "T3"}, {"S", "", ""}, 14, "blue", "ETFE", 4, 0, "S"},
        {"W3", {"S", "", ""}, {"C", "3", "T4"}, 16, "blue", "PVC", 3, 0, "S"}
    };
    j.bundles = {
        bundle("1", "A", "J", {{0,0,0}, {30,40,0}, {30,40,60}}, {"W2","W1"}),
        bundle("2", "J", "G", {{30,40,60}, {30,40,90}}, {"W1"}),
        bundle("3", "J", "S", {{30,40,60}, {0,0,60}}, {"W2"}),
        bundle("4", "G", "K", {{30,40,90}, {30,0,90}}, {"W1"}),
        bundle("5", "K", "B", {{30,0,90}, {90,0,90}}, {"W1"}),
        bundle("6", "S", "C", {{0,0,60}, {11,21,110}}, {"W3"})
    };
    return j;
}

NailboardJob trunk() {
    auto j = branch();
    j.nodes.resize(2);
    j.wires.resize(1);
    j.bundles = {bundle("main", "A", "B", {{0,0,0}, {0,0,401}}, {"W1"})};
    j.width_mm = 260;
    j.height_mm = 180;
    return j;
}

double length(NailboardPoint a, NailboardPoint b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

detail::JsonValue parse(const NailboardDrawing& drawing) {
    detail::JsonValue result;
    std::string error;
    REQUIRE(detail::StrictJsonParser(drawing.json).parse(result, error));
    return result;
}

TEST_CASE("A spatial Y preserves every centreline and separates independent branches", "[nailboard]") {
    const auto j = branch();
    const auto d = Generator::generate(j);
    REQUIRE(d.runs.size() == j.bundles.size());
    REQUIRE(d.pegs.size() == j.nodes.size());
    for (const auto& run : d.runs) {
        const auto& path = j.bundles.at(std::stoul(run.id) - 1).path_mm;
        double expected = 0;
        for (std::size_t i = 1; i < path.size(); ++i) {
            const auto a = path[i - 1], b = path[i];
            expected += std::sqrt(std::pow(a.x - b.x, 2) + std::pow(a.y - b.y, 2) + std::pow(a.z - b.z, 2));
        }
        REQUIRE(run.points.size() == 2);
        CHECK(std::abs(length(run.points[0], run.points[1]) - expected) <= 0.01);
        // Independent sweep of the entire branch pair, away from their common fixture.
        for (const auto& other : d.runs) {
            if (other.id <= run.id) continue;
            const auto at = [](const NailboardRun& r, double t) {
                const auto a = r.points.front(), b = r.points.back();
                return NailboardPoint{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
            };
            double gap = 1e9;
            for (int a = 0; a <= 100; ++a) {
                const auto p = at(run, a / 100.);
                for (int b = 0; b <= 100; ++b) {
                    const auto q = at(other, b / 100.);
                    if ((run.to == other.from && length(p, run.points.back()) < 10) ||
                        (run.from == other.from && length(p, run.points.front()) < 10)) continue;
                    gap = std::min(gap, length(p, q));
                }
            }
            CHECK(gap > (run.od_mm + other.od_mm) / 2);
        }
    }
    CHECK(std::abs(d.runs.front().od_mm - 6.75) < 1e-9);
    CHECK(std::abs(d.runs[1].od_mm - 4.45) < 1e-9);
    REQUIRE(d.cuts.size() == 3);
    const auto& c = d.cuts.front();
    CHECK(c.routed_bundle_length_mm == 240);
    CHECK(c.connector_strip_allowance_mm == 7);
    CHECK(c.crimp_allowance_mm == 1.5);
    CHECK(c.total_cut_length_mm == 260.5);
    CHECK(d.cuts[1].total_cut_length_mm == 160);
    CHECK(d.cuts[1].wire.splice_id == "S");
    REQUIRE(d.cavities.size() == 4);
    CHECK(d.cavities[2].connector == "B");
    CHECK(d.cavities[2].pin == "9");
    CHECK(d.cavities[2].terminal == "T2");
}

TEST_CASE("Long trunk fits with a circular return at the specified radius", "[nailboard]") {
    auto j = trunk();
    j.bundles.front().min_radius_mm = 18;
    const auto d = Generator::generate(j);
    const auto& run = d.runs.at(0);
    REQUIRE(run.points.size() == 4);
    const auto& p = run.points;
    const double radius = length(p[1], p[2]) / 2;
    CHECK(radius >= 18);
    CHECK(radius == run.fold_radius_mm);
    CHECK(std::abs(length(p[0], p[1]) + std::numbers::pi * radius + length(p[2], p[3]) - 401) <= 0.01);
    CHECK(d.cuts.front().routed_bundle_length_mm == 401);
    REQUIRE(d.pegs.size() == 5);
    for (const auto& peg : d.pegs) {
        CHECK(peg.at.x > 0);
        CHECK(peg.at.x < j.width_mm);
        CHECK(peg.at.y > 0);
        CHECK(peg.at.y < j.height_mm);
    }
    CHECK(d.svg.find(" A 18 18 0 0 1 ") != std::string::npos);
    CHECK(d.svg.find("401.00 mm") != std::string::npos);
    CHECK(d.svg.find("TRUE LENGTH  R18") != std::string::npos);
    CHECK(d.dxf.find("0\nARC\n8\nLINES\n") != std::string::npos);
    CHECK(d.dxf.find("40\n18\n50\n270\n51\n90\n") != std::string::npos);
    j.allow_folds = false;
    CHECK_THROWS_AS(Generator::generate(j), std::invalid_argument);
    j.allow_folds = true;
    j.bundles.front().min_radius_mm = 90;
    CHECK_THROWS_AS(Generator::generate(j), std::invalid_argument);
}

TEST_CASE("Plot, drilling centres, rotated holder and tiles use one millimetre frame", "[nailboard]") {
    auto j = branch();
    j.title = "Board & <\"A\">";
    j.tile_width_mm = 220;
    j.tile_height_mm = 224;
    const auto d = Generator::generate(j);
    CHECK(d.svg.starts_with("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"600mm\" height=\"400mm\" viewBox=\"0 0 600 400\">"));
    for (const auto* s : {"Board &amp; &lt;\"A\"&gt;", "WIRE CUT LIST", "CONNECTOR PINOUT",
                          "100.00 mm", "260.50", "B / 9 / W1 / T2", "OD 6.75"})
        CHECK(d.svg.find(s) != std::string::npos);
    CHECK(d.dxf.find("$INSUNITS\n70\n4\n") != std::string::npos);
    CHECK(d.dxf.find("0\nLINE\n8\nLINES\n") != std::string::npos);
    CHECK(d.dxf.find("0\nTEXT\n8\nTEXT\n") != std::string::npos);
    CHECK(d.dxf.ends_with("0\nENDSEC\n0\nEOF\n"));
    REQUIRE(d.tiles.size() == 6);
    CHECK(d.tiles[1].origin_mm.x == 200);
    CHECK(d.tiles[1].svg.find("viewBox=\"190 -10 220 224\"") != std::string::npos);
    CHECK(d.tiles[1].svg.find("M 197 0 h 6") != std::string::npos);
    CHECK(d.tiles[0].svg.find("M 197 0 h 6") != std::string::npos);
    CHECK(d.tiles[0].svg.find("100.00 mm | 1:1") != std::string::npos);
    const auto json = parse(d);
    CHECK(json.obj_val.at("title").str_val == j.title);
    const auto& pegs = json.obj_val.at("pegs").arr_val;
    REQUIRE(pegs.size() == d.pegs.size());
    for (std::size_t i = 0; i < pegs.size(); ++i) {
        const auto& p = d.pegs[i].at;
        CHECK(std::abs(pegs[i].obj_val.at("x_mm").num_val - p.x) < 1e-6);
        CHECK(std::abs(pegs[i].obj_val.at("y_mm").num_val - p.y) < 1e-6);
        bool visible = false;
        for (const auto& tile : d.tiles) {
            if (p.x < tile.origin_mm.x || p.x > tile.origin_mm.x + 200 ||
                p.y < tile.origin_mm.y || p.y > tile.origin_mm.y + 200) continue;
            const auto start = d.svg.find("<circle", d.svg.find("<g fill=\"none\" stroke=\"#142a40\""));
            REQUIRE(start != std::string::npos);
            const auto station = d.svg.find(">" + d.pegs[i].id + "</text>", start);
            REQUIRE(station != std::string::npos);
            const auto marker = d.svg.rfind("<circle", station);
            REQUIRE(marker != std::string::npos);
            CHECK(tile.svg.find(d.svg.substr(marker, d.svg.find("/>", marker) + 2 - marker)) != std::string::npos);
            visible = true;
        }
        CHECK(visible);
    }
    const auto drill = d.dxf.find("0\nCIRCLE\n8\nCIRCLES\n10\n");
    REQUIRE(drill != std::string::npos);
    CHECK(std::abs(std::stod(d.dxf.substr(d.dxf.find("\n10\n", drill) + 4)) - d.pegs[0].at.x) < 1e-6);
    CHECK(std::abs(std::stod(d.dxf.substr(d.dxf.find("\n20\n", drill) + 4)) + d.pegs[0].at.y - 400) < 1e-6);
    j.nodes[0].orientation_deg = 90;
    const auto rotated = Generator::generate(j);
    CHECK(rotated.pegs.front().orientation_deg == 90);
    CHECK(rotated.svg != d.svg);
    CHECK(rotated.dxf != d.dxf);
    CHECK(length(rotated.pegs.front().at, d.pegs.front().at) == 0);
}

TEST_CASE("Adjacent short bundle callouts leave room for their text", "[nailboard]") {
    auto j = branch();
    const auto d = Generator::generate(j);
    struct Label { double x, y, width; };
    std::vector<Label> labels;
    for (const auto& run : d.runs) {
        const auto start = d.svg.find(">" + run.id + " ");
        REQUIRE(start != std::string::npos);
        const auto end = d.svg.find("</text>", start);
        const auto at = d.svg.rfind("<text x=\"", start);
        REQUIRE(at != std::string::npos);
        const double x = std::stod(d.svg.substr(at + 9));
        const double y = std::stod(d.svg.substr(d.svg.find("y=\"", at) + 3));
        const double width = 1.5 * static_cast<double>(end - start - 1);
        for (const auto& other : labels) {
            const bool separated = std::abs(y - other.y) > 3 || x >= other.x + other.width ||
                                   other.x >= x + width;
            CHECK(separated);
        }
        labels.push_back({x, y, width});
    }
    j.bundles.front().covering = std::string(500, 'x');
    CHECK_THROWS_AS(Generator::generate(j), std::invalid_argument);
}

TEST_CASE("Nailboard output is canonical across permutations", "[nailboard]") {
    auto j = branch();
    const auto before = Generator::generate(j);
    std::reverse(j.nodes.begin(), j.nodes.end());
    std::reverse(j.bundles.begin(), j.bundles.end());
    std::reverse(j.wires.begin(), j.wires.end());
    std::reverse(j.bundles.back().wire_ids.begin(), j.bundles.back().wire_ids.end());
    const auto after = Generator::generate(j);
    CHECK(before.svg == after.svg);
    CHECK(before.dxf == after.dxf);
    CHECK(before.json == after.json);
}

TEST_CASE("Only an explicit break opens a closed harness", "[nailboard]") {
    auto j = trunk();
    j.width_mm = 1000;
    j.height_mm = 800;
    j.wires.push_back({"W2", {"B","1","X"}, {"A","2","Y"}, 16, "red", "PVC", 3, 0, ""});
    j.bundles.push_back(bundle("return", "B", "A", {{0,0,401}, {0,0,0}}, {"W2"}));
    CHECK_THROWS_AS(Generator::generate(j), std::invalid_argument);
    j.bundles.back().cut_at_to = true;
    const auto d = Generator::generate(j);
    CHECK(d.runs.size() == 2);
    CHECK(d.pegs.size() == 3);
    CHECK(d.cuts[1].total_cut_length_mm == 401);
    CHECK(d.json.find("\"cut_at\":\"A\"") != std::string::npos);
}

TEST_CASE("Withhold drawings for invalid lengths, circuits, scale or fit", "[nailboard]") {
    auto j = branch();
    SECTION("missing path") { j.bundles[0].path_mm.clear(); }
    SECTION("negative length") { j.bundles[0].length_mm = -1; }
    SECTION("wrong length") { j.bundles[0].length_mm = 50; }
    SECTION("missing leg") { j.bundles[0].path_mm[1] = {0,0,0}; }
    SECTION("bad 3D station") { j.bundles[1].path_mm[0].z = 61; }
    SECTION("ambiguous units") { j.units.clear(); }
    SECTION("scale to fit") { j.scale = 0.5; }
    SECTION("bad tile") { j.tile_height_mm = 220; }
    SECTION("unknown wire") { j.bundles[0].wire_ids.push_back("Q"); }
    SECTION("wire forks") { j.bundles[2].wire_ids.push_back("W1"); }
    SECTION("wire disconnected") { j.bundles[3].wire_ids = {"W3"}; }
    SECTION("invalid splice") { j.wires[0].splice_id = "S"; }
    SECTION("duplicate station") { j.nodes.push_back(j.nodes[0]); }
    SECTION("bad OD") { j.wires[0].od_mm = std::numeric_limits<double>::infinity(); }
    SECTION("bad allowance") { j.wires[0].from.crimp_mm = -1; }
    SECTION("label injection") { j.title = "bad\n0"; }
    SECTION("overlapping holders") { j.nodes[5].holder_radius_mm = 32; }
    SECTION("narrow board") { j.width_mm = 150; j.height_mm = 120; j.allow_folds = false; }
    CHECK_THROWS_AS(Generator::generate(j), std::invalid_argument);
}

}  // namespace
