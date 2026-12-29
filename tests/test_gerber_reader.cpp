// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "kr/cli.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

using F = InputFact;
using Op = InputOperation;
using S = InputState;

std::string fixture_dir(const std::string& rel) {
    return std::string(KR_SOURCE_DIR) + "/tests/fixtures/" + rel;
}

GerberPackage make_minimal_2layer_pkg() {
    GerberPackage pkg;
    pkg.job_path = "manifest.json";
    pkg.job_text = R"({
      "manifest_version": 1,
      "unit": "mm",
      "copper_layers": ["F.Cu", "B.Cu"],
      "files": [
        {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
        {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
        {"path": "prof.gm1", "role": "profile"},
        {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 1]}
      ]
    })";
    pkg.files["f.gtl"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%ADD10C,2.000000*%\n"
        "%LPD*%\nD10*\nX5000000Y5000000D03*\nM02*\n";
    pkg.files["b.gbl"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L2,Bot*%\n%ADD10C,2.000000*%\n"
        "%LPD*%\nD10*\nX5000000Y5000000D03*\nM02*\n";
    pkg.files["prof.gm1"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.100000*%\n"
        "D10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\nX20000000Y10000000D01*\nX0Y10000000D01*\nX0Y0D01*\nM02*\n";
    pkg.files["pth.drl"] =
        "M48\n;#@! TF.FileFunction,Plated,1,2,PTH\nMETRIC,TZ\nT01C0.8000\n%\nG90\nG05\nT01\nX5.00Y5.00\nM30\n";
    return pkg;
}

bool has_reason(const InputEligibility& el, F fact) {
    return std::any_of(el.reasons.begin(), el.reasons.end(), [fact](const InputIssue& r) { return r.fact == fact; });
}

}  // namespace

TEST_CASE("gerber: metric and inch sets produce identical surviving copper and connected groups", "[gerber]") {
    const auto metric = read_gerber_directory(fixture_dir("gerber_metric"));
    const auto inch = read_gerber_directory(fixture_dir("gerber_inch"));

    // Artwork-only: inspection is allowed; connectivity and routing are refused.
    REQUIRE(metric.check(Op::Inspect).allowed());
    REQUIRE(inch.check(Op::Inspect).allowed());
    CHECK_FALSE(metric.check(Op::Connectivity).allowed());
    CHECK_FALSE(inch.check(Op::Connectivity).allowed());
    CHECK_FALSE(metric.check(Op::Route).allowed());
    CHECK_FALSE(inch.check(Op::Route).allowed());
    CHECK(has_reason(metric.check(Op::Connectivity), F::Nets));
    CHECK(has_reason(metric.check(Op::Route), F::Nets));
    CHECK(has_reason(metric.check(Op::Route), F::Rules));
    CHECK(metric.board.input->unit == "mm");
    CHECK(inch.board.input->unit == "in");
    CHECK_FALSE(metric.board.input->y_down);
    CHECK(metric.board.input->states.at(F::Outline) == S::Supplied);
    CHECK(metric.board.input->states.at(F::Spans) == S::Supplied);
    CHECK(metric.board.input->states.at(F::Fills) == S::Supplied);
    CHECK(metric.board.input->states.at(F::Locks) == S::Supplied);
    CHECK(metric.board.input->states.at(F::Nets) == S::Absent);

    // Exact profile and interior cutout parity.
    REQUIRE(metric.profile_outlines_um.size() == 1);
    REQUIRE(inch.profile_outlines_um.size() == 1);
    REQUIRE(metric.profile_cutouts_um.size() == 1);
    REQUIRE(inch.profile_cutouts_um.size() == 1);
    REQUIRE(metric.board.boundaries.size() == 1);
    REQUIRE(inch.board.boundaries.size() == 1);
    REQUIRE(metric.board.boundaries[0].size() == inch.board.boundaries[0].size());
    for (std::size_t k = 0; k < metric.board.boundaries[0].size(); ++k) {
        CHECK(metric.board.boundaries[0][k].x == Approx(inch.board.boundaries[0][k].x).margin(1e-3));
        CHECK(metric.board.boundaries[0][k].y == Approx(inch.board.boundaries[0][k].y).margin(1e-3));
    }
    CHECK(metric.board.cutouts.size() == 1);
    CHECK(inch.board.cutouts.size() == 1);

    // Exact surviving copper island count and geometry parity.
    REQUIRE(metric.islands.size() == 13);
    REQUIRE(inch.islands.size() == metric.islands.size());
    for (std::size_t i = 0; i < metric.islands.size(); ++i) {
        CAPTURE(i);
        const auto& m = metric.islands[i];
        const auto& n = inch.islands[i];
        CHECK(m.layer_index == n.layer_index);
        CHECK(m.layer_name == n.layer_name);
        CHECK(m.holes_um.size() == n.holes_um.size());
        CHECK(m.area_um2 == Approx(n.area_um2).margin(1e-2));
        CHECK(m.bbox_um.x0 == Approx(n.bbox_um.x0).margin(1e-3));
        CHECK(m.bbox_um.y0 == Approx(n.bbox_um.y0).margin(1e-3));
        CHECK(m.bbox_um.x1 == Approx(n.bbox_um.x1).margin(1e-3));
        CHECK(m.bbox_um.y1 == Approx(n.bbox_um.y1).margin(1e-3));
        CHECK(m.observed_nets == n.observed_nets);
    }

    // Check exact surviving area of the dark-minus-clear nested region (POUR_NET):
    // 10.16 mm x 7.62 mm minus 5.08 mm x 2.54 mm = 64.516 mm^2 = 64,516,000 um^2.
    auto find_by_net = [](const GerberReadResult& r, const std::string& net) -> const GerberCopperIsland* {
        for (const auto& isl : r.islands)
            if (isl.observed_nets.size() == 1 && isl.observed_nets[0] == net) return &isl;
        return nullptr;
    };
    const auto* pour_m = find_by_net(metric, "POUR_NET");
    REQUIRE(pour_m != nullptr);
    CHECK(pour_m->holes_um.size() == 1);
    CHECK(pour_m->area_um2 == Approx(64516000.0).margin(1.0));

    // Check aperture macro holed pad (MACRO_NET): 2540x2540 um square minus 1016 um circle hole.
    const auto* macro_m = find_by_net(metric, "MACRO_NET");
    REQUIRE(macro_m != nullptr);
    CHECK(macro_m->holes_um.size() == 1);
    const double expected_macro_area = 2540.0 * 2540.0 - 3.14159265358979323846 * 508.0 * 508.0;
    CHECK(macro_m->area_um2 == Approx(expected_macro_area).epsilon(0.005));

    // Check circular arc joins the two pads into one island (ARC_NET).
    const auto* arc_m = find_by_net(metric, "ARC_NET");
    REQUIRE(arc_m != nullptr);
    CHECK(arc_m->layer_index == 0);
    CHECK(arc_m->observed_components == std::vector<std::string>{"U1"});

    // Check exact holes (slot, NPTH, blind 1..2, buried 2..3).
    REQUIRE(metric.holes.size() == 4);
    REQUIRE(inch.holes.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(metric.holes[i].is_slot == inch.holes[i].is_slot);
        CHECK(metric.holes[i].plating == inch.holes[i].plating);
        CHECK(metric.holes[i].span_from == inch.holes[i].span_from);
        CHECK(metric.holes[i].span_to == inch.holes[i].span_to);
        CHECK(metric.holes[i].diameter_um == Approx(inch.holes[i].diameter_um).margin(1e-3));
        CHECK(metric.holes[i].start_um.x == Approx(inch.holes[i].start_um.x).margin(1e-3));
        CHECK(metric.holes[i].end_um.x == Approx(inch.holes[i].end_um.x).margin(1e-3));
    }

    // Check exact connected copper groups across metric and inch!
    // 13 islands - 3 cross-layer plated joins (slot L0<->L3, blind L0<->L1, buried L1<->L2) = 10 groups.
    REQUIRE(metric.groups.size() == 10);
    REQUIRE(inch.groups.size() == 10);
    for (std::size_t i = 0; i < metric.groups.size(); ++i) {
        CHECK(metric.groups[i].island_ids == inch.groups[i].island_ids);
        CHECK(metric.groups[i].layer_indices == inch.groups[i].layer_indices);
        CHECK(metric.groups[i].hole_indices == inch.groups[i].hole_indices);
        CHECK(metric.groups[i].total_area_um2 == Approx(inch.groups[i].total_area_um2).margin(1e-2));
        CHECK(metric.groups[i].observed_nets == inch.groups[i].observed_nets);
    }

    auto find_group = [](const GerberReadResult& r, const std::string& net) -> const GerberConnectedGroup* {
        for (const auto& g : r.groups)
            if (g.observed_nets.size() == 1 && g.observed_nets[0] == net) return &g;
        return nullptr;
    };
    // Plated G85 slot joins F.Cu (0) and B.Cu (3) only; In1.Cu antipad stays isolated.
    const auto* g_slot = find_group(metric, "SLOT_NET");
    REQUIRE(g_slot != nullptr);
    CHECK(g_slot->layer_indices == std::vector<int>{0, 3});
    CHECK(g_slot->hole_indices.size() == 1);
    const auto* g_in1 = find_group(metric, "IN1_PATCH");
    REQUIRE(g_in1 != nullptr);
    CHECK(g_in1->layer_indices == std::vector<int>{1});

    // Blind 1..2 drill joins F.Cu (0) and In1.Cu (1) only; B.Cu (3) pad stays isolated!
    const auto* g_blind = find_group(metric, "BLIND_NET");
    REQUIRE(g_blind != nullptr);
    CHECK(g_blind->layer_indices == std::vector<int>{0, 1});
    const auto* g_bot_iso = find_group(metric, "BOT_ISOLATED");
    REQUIRE(g_bot_iso != nullptr);
    CHECK(g_bot_iso->layer_indices == std::vector<int>{3});

    // Buried 2..3 drill joins In1.Cu (1) and In2.Cu (2) only!
    const auto* g_buried = find_group(metric, "BURIED_NET");
    REQUIRE(g_buried != nullptr);
    CHECK(g_buried->layer_indices == std::vector<int>{1, 2});

    // Unplated hole (NPTH) never joins F.Cu (0) and B.Cu (3)!
    const auto* g_npth_top = find_group(metric, "NPTH_TOP");
    const auto* g_npth_bot = find_group(metric, "NPTH_BOT");
    REQUIRE(g_npth_top != nullptr);
    REQUIRE(g_npth_bot != nullptr);
    CHECK(g_npth_top->id != g_npth_bot->id);
    CHECK(g_npth_top->layer_indices == std::vector<int>{0});
    CHECK(g_npth_bot->layer_indices == std::vector<int>{3});

    // Artwork-only board cannot run router or write any .ses output.
    RouterOptions opt;
    CHECK_THROWS_WITH(route_board(metric.board, opt), ContainsSubstring("input.nets"));
    RouteResult fake;
    fake.nets.resize(1);
    std::ostringstream os;
    CHECK_THROWS_WITH(write_ses(os, metric.board, fake, "art.ses", "art.dsn"), ContainsSubstring("input.nets"));
    CHECK(os.str().empty());
}

TEST_CASE("gerber: missing or ambiguous profile is never inferred from copper bounding box", "[gerber]") {
    SECTION("missing profile file") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files.erase("prof.gm1");
        const auto res = read_gerber_package(pkg);
        CHECK(res.check(Op::Inspect).allowed());
        CHECK(res.board.boundaries.empty());
        CHECK(res.profile_outlines_um.empty());
        CHECK(res.board.input->states.at(F::Outline) == S::Absent);
        CHECK(has_reason(res.check(Op::Route), F::Outline));
        CHECK_THROWS_WITH(require_routing_input(res.board), ContainsSubstring("preflight.outline"));
    }
    SECTION("unclosed profile contour") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.100000*%\n"
            "D10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\nX20000000Y10000000D01*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        CHECK(res.check(Op::Inspect).allowed());
        CHECK(res.board.boundaries.empty());
        CHECK(res.board.input->states.at(F::Outline) == S::Unknown);
        CHECK(has_reason(res.check(Op::Route), F::Outline));
    }
    SECTION("branching T-junction profile") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.100000*%\n"
            "D10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\nX20000000Y10000000D01*\nX0Y10000000D01*\nX0Y0D01*\n"
            "X10000000Y0D02*\nX10000000Y10000000D01*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        CHECK(res.board.boundaries.empty());
        CHECK(res.board.input->states.at(F::Outline) == S::Unknown);
    }
    SECTION("multiple disjoint outer outlines") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.100000*%\n"
            "D10*\nG01*\nX0Y0D02*\nX10000000Y0D01*\nX10000000Y10000000D01*\nX0Y10000000D01*\nX0Y0D01*\n"
            "X12000000Y0D02*\nX20000000Y0D01*\nX20000000Y10000000D01*\nX12000000Y10000000D01*\nX12000000Y0D01*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        CHECK(res.board.boundaries.empty());
        CHECK(res.board.input->states.at(F::Outline) == S::Unknown);
    }
    SECTION("self-intersecting figure-eight profile") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.100000*%\n"
            "D10*\nG01*\nX0Y0D02*\nX20000000Y10000000D01*\nX20000000Y0D01*\nX0Y10000000D01*\nX0Y0D01*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        CHECK(res.board.boundaries.empty());
        CHECK(res.board.input->states.at(F::Outline) == S::Unknown);
    }
}

TEST_CASE("gerber: rejects duplicate layer roles, missing required drills, and shifted drill origins", "[gerber]") {
    SECTION("duplicate copper layer role") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "mm",
          "copper_layers": ["F.Cu", "B.Cu"],
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "f2.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
            {"path": "prof.gm1", "role": "profile"},
            {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 1]}
          ]
        })";
        pkg.files["f2.gtl"] = pkg.files["f.gtl"];
        const auto res = read_gerber_package(pkg);
        CHECK(res.check(Op::Inspect).allowed());
        CHECK(res.board.input->states.at(F::Layers) == S::Unknown);
        CHECK(has_reason(res.check(Op::Connectivity), F::Layers));
        CHECK(has_reason(res.check(Op::Route), F::Layers));
    }
    SECTION("duplicate profile role") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "mm",
          "copper_layers": ["F.Cu", "B.Cu"],
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
            {"path": "prof.gm1", "role": "profile"},
            {"path": "prof2.gm1", "role": "profile"},
            {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 1]}
          ]
        })";
        pkg.files["prof2.gm1"] = pkg.files["prof.gm1"];
        const auto res = read_gerber_package(pkg);
        CHECK(res.board.input->states.at(F::Outline) == S::Unknown);
        CHECK(has_reason(res.check(Op::Route), F::Outline));
    }
    SECTION("missing required drill file") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files.erase("pth.drl");
        const auto res = read_gerber_package(pkg);
        CHECK(res.check(Op::Inspect).allowed());
        CHECK(res.board.input->states.at(F::Spans) == S::Absent);
        CHECK(has_reason(res.check(Op::Connectivity), F::Spans));
        CHECK(has_reason(res.check(Op::Route), F::Spans));
    }
    SECTION("multilayer board with no drill file declared") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "mm",
          "copper_layers": ["F.Cu", "B.Cu"],
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
            {"path": "prof.gm1", "role": "profile"}
          ]
        })";
        const auto res = read_gerber_package(pkg);
        CHECK(res.board.input->states.at(F::Spans) == S::Absent);
        CHECK(has_reason(res.check(Op::Route), F::Spans));
    }
    SECTION("shifted drill origin outside profile refuses layer join") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["pth.drl"] =
            "M48\n;#@! TF.FileFunction,Plated,1,2,PTH\nMETRIC,TZ\nT01C0.8000\n%\nG90\nG05\nT01\nX55.00Y55.00\nM30\n";
        const auto res = read_gerber_package(pkg);
        CHECK(res.check(Op::Inspect).allowed());
        CHECK(res.board.input->states.at(F::Spans) == S::Unknown);
        CHECK(has_reason(res.check(Op::Connectivity), F::Spans));
        // Copper on F.Cu and B.Cu must NOT be joined across layers.
        CHECK(res.groups.size() == 2);
    }
    SECTION("shifted drill origin inside board but off pads refuses layer join") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["pth.drl"] =
            "M48\n;#@! TF.FileFunction,Plated,1,2,PTH\nMETRIC,TZ\nT01C0.8000\n%\nG90\nG05\nT01\nX12.00Y5.00\nM30\n";
        const auto res = read_gerber_package(pkg);
        CHECK(res.board.input->states.at(F::Spans) == S::Unknown);
        CHECK(has_reason(res.check(Op::Connectivity), F::Spans));
        CHECK(res.groups.size() == 2);
    }
    SECTION("declared origin mismatch in manifest refuses layer join") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "mm",
          "copper_layers": ["F.Cu", "B.Cu"],
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0, "origin": [0, 0]},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1, "origin": [0, 0]},
            {"path": "prof.gm1", "role": "profile", "origin": [0, 0]},
            {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 1], "origin": [1.5, 0]}
          ]
        })";
        const auto res = read_gerber_package(pkg);
        CHECK(has_reason(res.check(Op::Connectivity), F::Spans));
        CHECK(res.groups.size() == 2);
    }
    SECTION("SameCoordinates attribute mismatch refuses layer join") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["f.gtl"] = "%TF.SameCoordinates,ORIGIN_A*%\n" + pkg.files["f.gtl"];
        pkg.files["pth.drl"] = "M48\n;#@! TF.FileFunction,Plated,1,2,PTH\n;#@! TF.SameCoordinates,ORIGIN_B\n"
                               "METRIC,TZ\nT01C0.8000\n%\nG90\nG05\nT01\nX5.00Y5.00\nM30\n";
        const auto res = read_gerber_package(pkg);
        CHECK(has_reason(res.check(Op::Connectivity), F::Spans));
        CHECK(res.groups.size() == 2);
    }
}

TEST_CASE("gerber: contradictory X2/X3 net labels report conflicts and never use majority vote", "[gerber]") {
    SECTION("same-layer conflict (5x SIG_A vs 1x SIG_B)") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["f.gtl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%ADD10C,2.000000*%\n%LPD*%\n"
            "%TO.N,SIG_A*%\nD10*\nX5000000Y5000000D03*\nX5500000Y5000000D03*\nX6000000Y5000000D03*\n"
            "X6500000Y5000000D03*\nX7000000Y5000000D03*\n"
            "%TO.N,SIG_B*%\nX7500000Y5000000D03*\n%TD*%\nM02*\n";
        const auto res = read_gerber_package(pkg);
        CHECK(res.check(Op::Inspect).allowed());
        REQUIRE(res.islands.size() == 2);
        REQUIRE(res.attribute_conflicts.size() == 1);
        CHECK(res.attribute_conflicts[0].kind == "net");
        CHECK(res.attribute_conflicts[0].values == std::vector<std::string>{"SIG_A", "SIG_B"});
        CHECK(res.islands[0].has_net_conflict);
        CHECK(has_reason(res.check(Op::Connectivity), F::Nets));
    }
    SECTION("cross-layer conflict joined by plated drill") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["f.gtl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%ADD10C,2.000000*%\n%LPD*%\n"
            "%TO.N,TOP_NET*%\nD10*\nX5000000Y5000000D03*\nM02*\n";
        pkg.files["b.gbl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L2,Bot*%\n%ADD10C,2.000000*%\n%LPD*%\n"
            "%TO.N,BOT_NET*%\nD10*\nX5000000Y5000000D03*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        REQUIRE(res.groups.size() == 1);
        CHECK(res.groups[0].has_net_conflict);
        CHECK(res.groups[0].observed_nets == std::vector<std::string>{"BOT_NET", "TOP_NET"});
        REQUIRE(res.attribute_conflicts.size() == 1);
        CHECK(has_reason(res.check(Op::Connectivity), F::Nets));
    }
}

TEST_CASE("gerber: wild step-and-repeat counts fail before expansion while valid %SR works", "[gerber]") {
    const std::string wild =
        "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,1.000000*%\n%LPD*%\n"
        "%SRX50000Y50000I2.0J2.0*%\nD10*\nX1000000Y1000000D03*\n%SR*%\nM02*\n";
    InputBudget budget;
    CHECK_THROWS_WITH(parse_gerber_layer(wild, "wild.gtl", budget), ContainsSubstring("input.limit"));

    const std::string valid =
        "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,1.000000*%\n%LPD*%\n"
        "%SRX2Y3I4.0J3.0*%\nD10*\nX1000000Y1000000D03*\n%SR*%\nM02*\n";
    InputBudget b2;
    const auto ld = parse_gerber_layer(valid, "valid_sr.gtl", b2);
    REQUIRE(ld.ops.size() == 6);
    CHECK(ld.bbox_um.x0 == Approx(500.0));
    CHECK(ld.bbox_um.x1 == Approx(5500.0));
    CHECK(ld.bbox_um.y0 == Approx(500.0));
    CHECK(ld.bbox_um.y1 == Approx(7500.0));
}

TEST_CASE("gerber: complete supplemented fixture routes deterministically with fixed copper untouched", "[gerber]") {
    const auto res =
        read_gerber_directory(fixture_dir("gerber_routable"), "board.gbrjob", "supplement.json");

    REQUIRE(res.check(Op::Inspect).allowed());
    REQUIRE(res.check(Op::Connectivity).allowed());
    REQUIRE(res.check(Op::Route).allowed());
    CHECK_NOTHROW(require_routing_input(res.board));
    REQUIRE(res.board.input->supplements.size() == 1);
    CHECK(res.board.input->supplements[0].name == "supplement.json");
    CHECK(res.reference_pads().size() == 4);

    // Confirm the plotted obstacle island at [13000..17000] x [4000..8000] is preserved as fixed obstacle.
    bool found_obstacle = false;
    for (const auto& ko : res.board.keepouts) {
        if (ko.name.rfind("gerber_fixed_copper_", 0) == 0 && ko.allowed_net == -1 && ko.layer == 0) {
            const Box bb = ko.shape.bbox();
            if (std::fabs(bb.x0 - 13000.0) < 1.0 && std::fabs(bb.x1 - 17000.0) < 1.0) found_obstacle = true;
        }
    }
    REQUIRE(found_obstacle);

    auto run = [&](int threads) {
        RouterOptions opt;
        opt.threads = threads;
        auto route = route_board(res.board, opt);
        REQUIRE(route.nets.size() == 2);
        for (int ni = 0; ni < 2; ++ni) {
            REQUIRE(route.nets[static_cast<std::size_t>(ni)].complete());
            CHECK(krtest::copper_connected(res.board, route, ni));
        }
        CHECK(verify_routes(res.board, route, opt).empty());

        // Verify routed wires and vias clear the fixed plotted copper obstacle and NPTH hole.
        const Shape fixed_obstacle = Shape::rect(13000.0, 4000.0, 17000.0, 8000.0);
        const Shape npth_hole = Shape::circle({26000.0, 12000.0}, 600.0);
        for (const auto& nr : route.nets) {
            for (const auto& w : nr.wires) {
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    const Shape seg = Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5);
                    if (w.layer == 0) CHECK(dist_shape_shape(seg, fixed_obstacle) >= 199.0);
                    CHECK(dist_shape_shape(seg, npth_hole) >= 199.0);
                }
            }
        }

        std::ostringstream os;
        write_ses(os, res.board, route, "gerber_routable.ses", "gerber_routable.dsn");
        return os.str();
    };

    const std::string ses_1t = run(1);
    const std::string ses_4t = run(4);
    CHECK_FALSE(ses_1t.empty());
    CHECK(ses_1t == ses_4t);
}

TEST_CASE("gerber: supplemented plotted copper shorting two design nets is refused", "[gerber]") {
    auto pkg = make_minimal_2layer_pkg();
    // Single dark copper bridge covering both (5,5) mm and (10,5) mm on F.Cu.
    pkg.files["f.gtl"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%ADD10C,2.000000*%\n%LPD*%\n"
        "D10*\nG01*\nX5000000Y5000000D02*\nX10000000Y5000000D01*\nM02*\n";
    pkg.supplement = parse_gerber_supplement(R"({
      "version": 1,
      "terminals": [
        {"component": "U1", "pin": "1", "net": "NET_A", "x_um": 5000, "y_um": 5000, "layers": ["F.Cu"], "size_um": [1000, 1000]},
        {"component": "U2", "pin": "1", "net": "NET_B", "x_um": 10000, "y_um": 5000, "layers": ["F.Cu"], "size_um": [1000, 1000]}
      ],
      "nets": [
        {"name": "NET_A", "terminals": ["U1-1"], "width_um": 200, "clearance_um": 200},
        {"name": "NET_B", "terminals": ["U2-1"], "width_um": 200, "clearance_um": 200}
      ],
      "keepouts": [],
      "keepouts_supplied": true,
      "rules": {"default_width_um": 200, "default_clearance_um": 200}
    })");
    const auto res = read_gerber_package(pkg);
    CHECK(res.check(Op::Inspect).allowed());
    CHECK_FALSE(res.check(Op::Route).allowed());
    CHECK(has_reason(res.check(Op::Route), F::Nets));
}

TEST_CASE("gerber: dialect features - macros, transforms, G74/G02 arcs, FSTA, dark-clear-dark, Excellon LZ & M15",
          "[gerber]") {
    SECTION("dark -> clear -> dark nested islands and aperture transforms/macros") {
        GerberPackage pkg;
        pkg.job_path = "manifest.json";
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "mm",
          "copper_layers": ["F.Cu"],
          "drills_not_required": true,
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "prof.gm1", "role": "profile"}
          ]
        })";
        // FSTA (trailing zeros omitted, X24Y24): 01 = 10.0 mm, 002 = 2.0 mm, etc.
        // Also tests macros: local var $4=$1/2, vector line 20, lower-left 22, outline 4, polygon 5, thermal 7.
        // Also tests %LMX, %LMY, %LMXY, %LR, %LS, standard R/O/P with holes, G74 single-quadrant G02 CW arc, full 360 arc.
        pkg.files["f.gtl"] =
            "G04 Dark-Clear-Dark + macro + transform + arc test*\n"
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n"
            "%AMCOMPLEX*$4=$1/2*0 Comment*20,1,0.4,-$4,0,$4,0,0*22,1,0.5,0.5,0.1,0.1,0*"
            "4,1,3,-0.5,-0.5,0.5,-0.5,0,0.5,-0.5,-0.5,0*5,1,6,0,0,1.2,0*%\n"
            "%AMTHERM*7,0,0,2.4,1.2,0.4,0*%\n"
            "%ADD10C,0.400000*%\n"
            "%ADD11R,2.000000X1.000000X0.400000*%\n"
            "%ADD12O,1.000000X2.000000X0.300000*%\n"
            "%ADD13P,2.000000X6X30.0X0.400000*%\n"
            "%ADD14COMPLEX,2.0*%\n"
            "%ADD15THERM*%\n"
            "%LPD*%\n"
            // Outer dark square [1, 11] x [1, 11] (100 mm^2)
            "G36*\nX1000000Y1000000D02*\nX11000000Y1000000D01*\nX11000000Y11000000D01*\n"
            "X1000000Y11000000D01*\nX1000000Y1000000D01*\nG37*\n"
            // Clear square [3, 9] x [3, 9] (-36 mm^2)
            "%LPC*%\nG36*\nX3000000Y3000000D02*\nX9000000Y3000000D01*\nX9000000Y9000000D01*\n"
            "X3000000Y9000000D01*\nX3000000Y3000000D01*\nG37*\n"
            // Inner dark island [5, 7] x [5, 7] (+4 mm^2)
            "%LPD*%\nG36*\nX5000000Y5000000D02*\nX7000000Y5000000D01*\nX7000000Y7000000D01*\n"
            "X5000000Y7000000D01*\nX5000000Y5000000D01*\nG37*\n"
            // Aperture transforms: mirror X, Y, XY, rotate 45, scale 1.2
            "%LMX*%\n%LR45*%\n%LS1.2*%\nD11*\nX15000000Y4000000D03*\n"
            "%LMY*%\nD12*\nX19000000Y4000000D03*\n"
            "%LMXY*%\nD13*\nX23000000Y4000000D03*\n"
            "%LMN*%\n%LR0*%\n%LS1.0*%\nD14*\nX15000000Y9000000D03*\n"
            "D15*\nX20000000Y9000000D03*\n"
            // G74 single-quadrant CW arc (G02) and G75 full 360 circle arc
            "D10*\nG74*\nG02*\nX25000000Y4000000D02*\nX27000000Y6000000I2000000J0D01*\n"
            "G75*\nG03*\nX28000000Y9000000D02*\nX28000000Y9000000I1000000J0D01*\nG01*\n"
            // Rectangular aperture linear draw (convex hull)
            "D11*\nX25000000Y12000000D02*\nX28000000Y12000000D01*\n"
            "M02*\n";
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n"
            "G36*\nX0Y0D02*\nX32000000Y0D01*\nX32000000Y15000000D01*\nX0Y15000000D01*\nX0Y0D01*\nG37*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        REQUIRE(res.check(Op::Inspect).allowed());
        CHECK(res.board.input->states.at(F::Outline) == S::Supplied);
        // Check Dark-Clear-Dark produced outer ring (64 mm^2, 1 hole) + separate inner island (4 mm^2, 0 holes)!
        bool found_ring = false, found_inner = false;
        for (const auto& isl : res.islands) {
            if (std::fabs(isl.area_um2 - 64000000.0) < 10.0 && isl.holes_um.size() == 1) found_ring = true;
            if (std::fabs(isl.area_um2 - 4000000.0) < 10.0 && isl.holes_um.empty()) found_inner = true;
        }
        CHECK(found_ring);
        CHECK(found_inner);
        // Thermal macro splits into 4 curved quadrants.
        int therm_quads = 0;
        for (const auto& isl : res.islands) {
            if (isl.bbox_um.x0 >= 18000.0 && isl.bbox_um.x1 <= 22000.0 && isl.bbox_um.y0 >= 7000.0 &&
                isl.bbox_um.y1 <= 11000.0)
                ++therm_quads;
        }
        CHECK(therm_quads == 4);
    }

    SECTION("FSTA trailing-zero suppression and negative file polarity") {
        InputBudget b;
        // X24Y24 with FSTA: "05" -> "050000" -> 5.0 mm = 5000 um; "015" -> "015000" -> 1.5 mm = 1500 um.
        const auto ld = parse_gerber_layer(
            "%FSTAX24Y24*%\n%MOMM*%\n%ADD10C,1.0*%\n%LPD*%\nD10*\nX05Y015D03*\nM02*\n", "fsta.gtl", b);
        REQUIRE(ld.ops.size() == 1);
        CHECK(ld.ops[0].anchor_um.x == Approx(5000.0));
        CHECK(ld.ops[0].anchor_um.y == Approx(1500.0));

        // Negative polarity layer with profile yields inverted surviving copper (profile minus dark clearance).
        GerberPackage pkg;
        pkg.job_path = "manifest.json";
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "mm",
          "copper_layers": ["F.Cu"],
          "drills_not_required": true,
          "files": [
            {"path": "neg.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "prof.gm1", "role": "profile"}
          ]
        })";
        pkg.files["neg.gtl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%TF.FilePolarity,Negative*%\n"
            "%ADD10R,2.0X2.0*%\n%LPD*%\nD10*\nX5000000Y5000000D03*\nM02*\n";
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.1*%\n"
            "D10*\nG01*\nX0Y0D02*\nX10000000Y0D01*\nX10000000Y10000000D01*\nX0Y10000000D01*\nX0Y0D01*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        REQUIRE(res.islands.size() == 1);
        CHECK(res.islands[0].holes_um.size() == 1);
        CHECK(res.islands[0].area_um2 == Approx(96000000.0).margin(10.0));

        pkg.files.erase("prof.gm1");
        const auto unbounded = read_gerber_package(pkg);
        CHECK(unbounded.islands.empty());
        REQUIRE(unbounded.board.input);
        CHECK(unbounded.board.input->states.at(F::Geometry) == S::Unsupported);
        CHECK(std::any_of(unbounded.board.input->issues.begin(), unbounded.board.input->issues.end(),
                          [](const auto& issue) {
                              return issue.object == "neg.gtl" && issue.state == S::Unsupported &&
                                     issue.message.find("Negative polarity") != std::string::npos;
                          }));
    }

    SECTION("Excellon LZ zero suppression, FILE_FORMAT, G91 incremental, and M15/G01/M16 slot") {
        InputBudget b;
        // METRIC,LZ with FILE_FORMAT=3:3: "005" -> "005000" -> 5.000 mm; "0125" -> "012500" -> 12.500 mm.
        const std::string drl =
            "M48\n"
            ";FILE_FORMAT=3:3\n"
            ";TYPE=PLATED\n"
            ";DRILL_SPAN=1-2\n"
            "METRIC,LZ\n"
            "T01C1.000\n"
            "%\n"
            "G90\n"
            "T01\n"
            "X005Y0125\n"
            "G91\n"
            "X002Y001\n"
            "G90\n"
            "G00X010Y005\n"
            "M15\n"
            "G01X014Y005\n"
            "M16\n"
            "M30\n";
        const auto dd = parse_excellon_drill(drl, "lz.drl", b, 2);
        CHECK(dd.plating == GerberDrillPlating::Plated);
        CHECK(dd.span_from == 0);
        CHECK(dd.span_to == 1);
        REQUIRE(dd.holes.size() == 3);
        CHECK(dd.holes[0].start_um.x == Approx(5000.0));
        CHECK(dd.holes[0].start_um.y == Approx(12500.0));
        CHECK(dd.holes[1].start_um.x == Approx(7000.0));
        CHECK(dd.holes[1].start_um.y == Approx(13500.0));
        CHECK(dd.holes[2].is_slot);
        CHECK(dd.holes[2].start_um.x == Approx(10000.0));
        CHECK(dd.holes[2].end_um.x == Approx(14000.0));
    }

    SECTION("invalid inputs and directory path traversal fail closed") {
        InputBudget b;
        CHECK_THROWS_AS(parse_gerber_job("{bad json", "bad"), std::invalid_argument);
        CHECK_THROWS_AS(parse_gerber_job(R"({"manifest_version": 99})", "v99"), std::invalid_argument);
        CHECK_THROWS_AS(parse_gerber_layer("%FSLAX46Y46*", "unterm", b), std::invalid_argument);
        CHECK_THROWS_AS(parse_gerber_layer("%MOMM*%\n%ADD10C,1.0*%\nD10*\nX100Y100D03*\nM02*\n", "nofs", b),
                        std::invalid_argument);
        CHECK_THROWS_AS(parse_excellon_drill("M48\nMETRIC,TZ\n%\nT01\nX1.0Y1.0\nM30\n", "notool", b, 2),
                        std::invalid_argument);
        CHECK_THROWS_AS(read_gerber_directory(fixture_dir("gerber_metric"), "../rejected-seed.dsn"),
                        std::invalid_argument);
    }
}

TEST_CASE("gerber: macro expressions, region arcs, XNC attributes, manifest stackup, and supplement shapes",
          "[gerber]") {
    SECTION("macro arithmetic (+, -, x, parens), region G02 arc, G74 G03 arc, collinear overlap, and pinch vertex") {
        GerberPackage pkg;
        pkg.job_path = "job.gbrjob";
        pkg.job_text = R"({
          "FilesAttributes": [
            {"Path": "top.gtl", "FileFunction": "Copper,L1,Top", "OriginMm": [0, 0]},
            {"Path": "bot.gbl", "FileFunction": "Copper,L2,Bot", "Required": true, "OriginMm": [0, 0]},
            {"Path": "mask.gts", "FileFunction": "SolderMask,Top", "Required": false},
            {"Path": "silk.gto", "FileFunction": "Legend,Top", "Required": false},
            {"Path": "paste.gtp", "FileFunction": "Paste,Top", "Required": false},
            {"Path": "prof.gm1", "FileFunction": "Profile,NP", "OriginMm": [0, 0]},
            {"Path": "drill.drl", "FileFunction": "Plated,1,2,PTH", "OriginMm": [0, 0]}
          ]
        })";
        pkg.files["top.gtl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n"
            "%AMEXPR*$3=(+$1+$2)x0.5-0.1*21,1,$3,$3,0,0,0*%\n"
            "%ADD10C,0.400000*%\n"
            "%ADD11EXPR,1.2X1.2*%\n"
            "%LPD*%\n"
            // Macro expression flash at (3, 3) mm
            "D11*\nX3000000Y3000000D03*\n"
            // G36..G37 region with G02 CW arc edge
            "G75*\nG36*\nX6000000Y2000000D02*\nX8000000Y2000000D01*\n"
            "G02*\nX8000000Y4000000I0J1000000D01*\n"
            "G01*\nX6000000Y4000000D01*\nX6000000Y2000000D01*\nG37*\n"
            // Two collinear-overlapping dark rectangles sharing y=6..8 at x=12
            "G36*\nX10000000Y6000000D02*\nX12000000Y6000000D01*\nX12000000Y8000000D01*\n"
            "X10000000Y8000000D01*\nX10000000Y6000000D01*\nG37*\n"
            "G36*\nX12000000Y5000000D02*\nX14000000Y5000000D01*\nX14000000Y9000000D01*\n"
            "X12000000Y9000000D01*\nX12000000Y5000000D01*\nG37*\n"
            // Two dark squares meeting at a single pinch vertex (16, 4)
            "G36*\nX15000000Y3000000D02*\nX16000000Y3000000D01*\nX16000000Y4000000D01*\n"
            "X15000000Y4000000D01*\nX15000000Y3000000D01*\nG37*\n"
            "G36*\nX16000000Y4000000D02*\nX17000000Y4000000D01*\nX17000000Y5000000D01*\n"
            "X16000000Y5000000D01*\nX16000000Y4000000D01*\nG37*\n"
            // G74 single-quadrant G03 CCW arc and G75 G02 CW arc
            "D10*\nG74*\nG03*\nX18000000Y2000000D02*\nX17000000Y3000000I1000000J0D01*\n"
            "G75*\nG02*\nX18000000Y7000000D02*\nX19000000Y6000000I0J-1000000D01*\nG01*\n"
            // %SR repeating a draw and region
            "%SRX2Y1I1.5J0*%\nD10*\nX2000000Y7000000D02*\nX2500000Y7000000D01*\n"
            "G36*\nX2000000Y8000000D02*\nX2400000Y8000000D01*\nX2400000Y8400000D01*\n"
            "X2000000Y8400000D01*\nX2000000Y8000000D01*\nG37*\n%SR*%\n"
            "M02*\n";
        pkg.files["bot.gbl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L2,Bot*%\n%ADD10C,2.0*%\n%LPD*%\n"
            "D10*\nX3000000Y3000000D03*\nM02*\n";
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.1*%\n"
            "D10*\nG01*\nX0Y0D02*\nX22000000Y0D01*\nX22000000Y11000000D01*\nX0Y11000000D01*\nX0Y0D01*\nM02*\n";
        pkg.files["drill.drl"] =
            "M48\n;#@! TO.N,MACRO_VIA\n;#@! TO.C,V1\n;#@! TO.P,V1,1\nMETRIC,TZ\nT01C0.500\n%\n"
            "G90\nT01\nX3.00Y3.00\n;#@! TD\nM30\n";
        const auto res = read_gerber_package(pkg);
        REQUIRE(res.check(Op::Inspect).allowed());
        CHECK(res.board.layers.size() == 2);
        CHECK(res.board.layers[0].name == "F.Cu");
        CHECK(res.board.layers[1].name == "B.Cu");
        // Verify merged collinear rectangles produced one 12 mm^2 island (4 + 8 mm^2).
        bool found_merged_rect = false;
        for (const auto& isl : res.islands)
            if (isl.layer_index == 0 && std::fabs(isl.area_um2 - 12000000.0) < 10.0) found_merged_rect = true;
        CHECK(found_merged_rect);
        // Verify XNC object attributes attached to the plated drill group.
        bool found_xnc_group = false;
        for (const auto& g : res.groups) {
            if (g.layer_indices == std::vector<int>{0, 1} && g.observed_nets == std::vector<std::string>{"MACRO_VIA"})
                found_xnc_group = true;
        }
        CHECK(found_xnc_group);
    }

    SECTION("manifest stackup/roles and supplement circle/polygon/explicit copper + invalid supplement errors") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "um",
          "registration_tolerance_um": 30.0,
          "copper_layers": ["F.Cu", "B.Cu"],
          "stackup": [
            {"type": "Copper", "name": "F.Cu", "thickness_um": 35, "material": "Cu", "epsilon_r": 1.0},
            {"type": "Dielectric", "name": "Core", "thickness_um": 1500, "material": "FR4", "epsilon_r": 4.4}
          ],
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu"},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu"},
            {"path": "mask.gts", "role": "soldermask", "required": false},
            {"path": "silk.gto", "role": "silkscreen", "required": false},
            {"path": "paste.gtp", "role": "paste", "required": false},
            {"path": "doc.gbr", "role": "other", "required": false},
            {"path": "prof.gm1", "role": "profile"},
            {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 1]}
          ]
        })";
        pkg.supplement = parse_gerber_supplement(R"({
          "version": 1,
          "terminals": [
            {
              "component": "U1", "pin": "1", "net": "S1", "source_id": "id1",
              "x_um": 5000, "y_um": 5000, "layers": ["F.Cu", "B.Cu"],
              "drill_um": 800, "plated": true,
              "copper": [{"layer_index": 0, "shape": {"kind": "circle", "x_um": 5000, "y_um": 5000, "r_um": 800}}]
            },
            {
              "component": "U2", "pin": "1", "net": "S1", "source_id": "id2",
              "x_um": 14000, "y_um": 5000, "layers": ["F.Cu"],
              "copper": [{"layer_index": 0, "shape": {"kind": "polygon", "pts_um": [[13500,4500],[14500,4500],[14500,5500],[13500,5500]]}}]
            }
          ],
          "nets": [{"name": "S1", "terminals": ["id1", "id2"], "width_um": 200, "clearance_um": 200}],
          "keepouts": [
            {"kind": "via", "layer": "*", "name": "no_via", "clearance_um": 200,
             "shape": {"kind": "circle", "x_um": 10000, "y_um": 2000, "r_um": 500}}
          ],
          "keepouts_supplied": true,
          "rules": {
            "default_width_um": 200, "default_clearance_um": 200,
            "vias": [{"name": "V1", "diameter_um": 600, "drill_um": 300, "layer_from": 0, "layer_to": 1}]
          }
        })");
        const auto res = read_gerber_package(pkg);
        REQUIRE(res.check(Op::Route).allowed());
        CHECK(res.job.stackup.size() == 2);
        CHECK(res.board.input->states.at(F::Materials) == S::Unknown);

        // Invalid supplement: drill > via diameter and unknown keepout layer fail closed.
        auto bad_pkg = pkg;
        bad_pkg.supplement->rules.vias[0].drill_um = 700.0;
        bad_pkg.supplement->keepouts[0].layer = "Missing.Cu";
        bad_pkg.supplement->nets[0].terminals.push_back("MISSING-9");
        const auto bad_res = read_gerber_package(bad_pkg);
        CHECK_FALSE(bad_res.check(Op::Route).allowed());
        CHECK(has_reason(bad_res.check(Op::Route), F::Spans));
        CHECK(has_reason(bad_res.check(Op::Route), F::Layers));
        CHECK(has_reason(bad_res.check(Op::Route), F::Nets));
    }
}

TEST_CASE("gerber: physical connectivity and --inspect-gerber JSON export (item 147)", "[gerber]") {
    SECTION("deterministic JSON export on metric fixture and CLI directory/file modes") {
        const auto metric = read_gerber_directory(fixture_dir("gerber_metric"));
        const std::string json1 = gerber_inspect_json(metric);
        const std::string json2 = gerber_inspect_json(metric);
        CHECK(json1 == json2);
        CHECK_THAT(json1, ContainsSubstring("\"schema_version\":1"));
        CHECK_THAT(json1, ContainsSubstring("\"coord_frame\":\"gerber_um_y_up\""));
        CHECK_THAT(json1, ContainsSubstring("\"file_registration_ok\":true"));
        CHECK_THAT(json1, ContainsSubstring("\"drill_registration_ok\":true"));
        CHECK_THAT(json1, ContainsSubstring("\"touched_island_ids\":"));
        CHECK_THAT(json1, ContainsSubstring("\"strict_groups\":"));

        // CLI stdout with directory input.
        std::ostringstream out, err;
        const int rc_dir = run_cli({"--inspect-gerber", fixture_dir("gerber_metric")}, out, err);
        CHECK(rc_dir == 0);
        CHECK(err.str().empty());
        CHECK(out.str() == json1 + "\n");

        // CLI --report with explicit manifest file path.
        // Parallel runs of the test program must not use the same folder.
        std::random_device random;
        std::filesystem::path tmp_dir;
        do {
            tmp_dir = std::filesystem::temp_directory_path() / ("kr_test_inspect_gerber_147_" + std::to_string(random()));
        } while (!std::filesystem::create_directory(tmp_dir));
        const auto rep_path = tmp_dir / "islands.json";
        std::ostringstream out2, err2;
        const std::string job_file = fixture_dir("gerber_metric") + "/board.gbrjob";
        const int rc_file = run_cli({"--inspect-gerber", job_file, "--report", rep_path.string()}, out2, err2);
        CHECK(rc_file == 0);
        CHECK(err2.str().empty());
        CHECK_THAT(out2.str(), ContainsSubstring("inspected gerber"));
        {
            std::ifstream in(rep_path);
            REQUIRE(in.good());
            std::ostringstream buf;
            buf << in.rdbuf();
            CHECK(buf.str() == json1);
        }
        std::filesystem::remove_all(tmp_dir);
    }

    SECTION("local severed annulus keeps other healthy plated drills connected in physical_groups") {
        GerberPackage pkg;
        pkg.job_path = "manifest.json";
        pkg.job_text = R"({
          "manifest_version": 1,
          "unit": "mm",
          "copper_layers": ["F.Cu", "B.Cu"],
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
            {"path": "prof.gm1", "role": "profile"},
            {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 1]}
          ]
        })";
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.100000*%\n"
            "D10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\nX20000000Y10000000D01*\nX0Y10000000D01*\nX0Y0D01*\nM02*\n";
        // Net A at (5,5) has a clear ring severing its top pad annulus around the 0.8mm drill;
        // Net B at (15,5) has an intact top and bottom pad.
        pkg.files["f.gtl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%ADD10C,1.800000*%\n%ADD11C,1.200000*%\n"
            "%LPD*%\n%TO.N,NET_A*%\nD10*\nX5000000Y5000000D03*\n"
            "%LPC*%\nD11*\nX5000000Y5000000D03*\n"
            "%LPD*%\n%TO.N,NET_B*%\nD10*\nX15000000Y5000000D03*\nM02*\n";
        pkg.files["b.gbl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L2,Bot*%\n%ADD10C,1.800000*%\n"
            "%LPD*%\n%TO.N,NET_A*%\nD10*\nX5000000Y5000000D03*\n"
            "%TO.N,NET_B*%\nD10*\nX15000000Y5000000D03*\nM02*\n";
        pkg.files["pth.drl"] =
            "M48\n;#@! TF.FileFunction,Plated,1,2,PTH\nMETRIC,TZ\nT01C0.8000\n%\nG90\nG05\nT01\n"
            "X5.00Y5.00\nX15.00Y5.00\nM30\n";

        const auto res = read_gerber_package(pkg);
        const auto phys = build_gerber_physical_connectivity(res);
        CHECK(phys.file_registration_ok);
        CHECK_FALSE(phys.drill_registration_ok);
        REQUIRE(phys.hole_touched_islands.size() == 2);
        // Hole 0 (NET_A) touches only B.Cu (severed F.Cu annulus); Hole 1 (NET_B) touches both layers.
        CHECK(phys.hole_touched_islands[0].size() == 1);
        CHECK(phys.hole_touched_islands[1].size() == 2);
        // Physical groups: 2 separate groups for NET_A (top ring, bottom pad) + 1 joined group for NET_B = 3.
        CHECK(phys.physical_groups.size() == 3);
        const std::string json = gerber_inspect_json(res);
        CHECK_THAT(json, ContainsSubstring("\"drill_registration_ok\":false"));
    }

    SECTION("file-level SameCoordinates mismatch disables cross-layer joins and CLI rejects bad usage") {
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["f.gtl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GUID-A*%\n%TF.FileFunction,Copper,L1,Top*%\n"
            "%ADD10C,1.600000*%\n%LPD*%\nD10*\nX5000000Y5000000D03*\nM02*\n";
        pkg.files["b.gbl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GUID-B*%\n%TF.FileFunction,Copper,L2,Bot*%\n"
            "%ADD10C,1.600000*%\n%LPD*%\nD10*\nX5000000Y5000000D03*\nM02*\n";
        const auto res = read_gerber_package(pkg);
        const auto phys = build_gerber_physical_connectivity(res);
        CHECK_FALSE(phys.file_registration_ok);
        CHECK(phys.physical_groups.size() == 2);

        std::ostringstream out, err;
        CHECK(run_cli({"--inspect-gerber"}, out, err) == 64);
        out.str(""); err.str("");
        CHECK(run_cli({"--inspect-gerber", fixture_dir("gerber_metric"), "--output", "x.ses"}, out, err) == 64);
        out.str(""); err.str("");
        CHECK(run_cli({"--inspect-gerber", fixture_dir("gerber_metric"), "--input", "a.dsn"}, out, err) == 64);
        out.str(""); err.str("");
        CHECK(run_cli({"--inspect-gerber", fixture_dir("gerber_metric"), "--dc-cases", "cases.json"}, out, err) == 64);
        out.str(""); err.str("");
        CHECK(run_cli({"--inspect-gerber", fixture_dir("gerber_metric"), "--cross-format-report", "cf.json"}, out, err) == 64);
        out.str(""); err.str("");
        CHECK(run_cli({"--inspect-gerber", fixture_dir("gerber_metric") + "/does_not_exist"}, out, err) == 1);
        const std::string job_file = fixture_dir("gerber_metric") + "/board.gbrjob";
        out.str(""); err.str("");
        CHECK(run_cli({"--inspect-gerber", job_file, "--report", job_file}, out, err) == 64);
        out.str(""); err.str("");
        CHECK(run_cli({"--inspect-gerber", job_file, "--report",
                       (std::filesystem::temp_directory_path() / "kr_no_such_dir_147" / "rep.json").string()},
                      out, err) == 1);
    }

    SECTION("45-degree track grazing a 225 um circular pad by 0.368 um merges into one copper island") {
        // Reproduces the orangecrab_ext_pll U7-D4 geometry: r=112.5 um pad at (18.44, 17.33) mm
        // and w=200 um 45-degree track from (18.74, 17.33) to (18.54, 17.13) mm.
        // Centerline distance is 300/sqrt(2) = 212.132 um < 212.5 um (0.368 um copper overlap).
        auto pkg = make_minimal_2layer_pkg();
        pkg.files["prof.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Profile,NP*%\n%ADD10C,0.100000*%\n"
            "D10*\nG01*\nX0Y0D02*\nX30000000Y0D01*\nX30000000Y30000000D01*\nX0Y30000000D01*\nX0Y0D01*\nM02*\n";
        pkg.files["f.gtl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n"
            "%ADD10C,0.225000*%\n%ADD11C,0.200000*%\n%LPD*%\n"
            "D10*\nX18439999Y17329999D03*\n"
            "D11*\nG01*\nX18740000Y17330000D02*\nX18540000Y17130000D01*\nM02*\n";
        pkg.files["b.gbl"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L2,Bot*%\nM02*\n";
        pkg.files["pth.drl"] =
            "M48\n;#@! TF.FileFunction,Plated,1,2,PTH\nMETRIC,TZ\nT01C0.3000\n%\nG90\nG05\nM30\n";
        const auto res = read_gerber_package(pkg);
        const auto phys = build_gerber_physical_connectivity(res);
        REQUIRE(res.islands.size() == 1);
        CHECK(phys.physical_groups.size() == 1);
    }
}

TEST_CASE("gerber: inspection must account for every macro primitive", "[gerber][item446]") {
    auto inspect = [](const std::string& block) {
        InputBudget budget;
        return parse_gerber_layer("%FSLAX46Y46*%%MOMM*%%AMCenter*21,1,2,1,0,0,0*" + block +
                                  "*%%ADD10Center*%D10*X0Y0D03*M02*", "test.gtp", budget, false, true);
    };
    for (const auto* block : {"21,0,0.8,0.8,0,0", "21,2,0.8,0.8,0,0,0", "99,0,1", "bad,1", "$2=1"}) {
        CAPTURE(block);
        CHECK_THROWS_AS(inspect(block), std::invalid_argument);
    }
    const auto layer = inspect("21,0,0.8,0.8,0,0,0");
    REQUIRE(layer.ops.size() == 1);
    CHECK(layer.ops.front().shape.holes.size() == 1);
}

TEST_CASE("gerber reader: fuzz regressions and refusal codes (item 314)", "[gerber][fuzz]") {
    SECTION("malformed supplement JSON returns input.geometry refusal code instead of raw map::at") {
        CHECK_THROWS_WITH(parse_gerber_supplement(R"({"version":1,"terminals":[{}]})"),
                          ContainsSubstring("input.geometry"));
        CHECK_THROWS_WITH(parse_gerber_supplement(R"({"version":1,"terminals":[{"component":123,"pin":"1","x_um":0,"y_um":0}]})"),
                          ContainsSubstring("input.geometry"));
        CHECK_THROWS_WITH(parse_gerber_supplement(R"({"version":1,"nets":[{}]})"),
                          ContainsSubstring("input.geometry"));
        CHECK_THROWS_WITH(parse_gerber_supplement(R"({"version":1,"keepouts":[{"shape":{"kind":"polygon","pts_um":[[1]]}}]})"),
                          ContainsSubstring("input.geometry"));
        CHECK_THROWS_WITH(parse_gerber_supplement(R"({"version":1e30})"),
                          ContainsSubstring("input.geometry"));
    }

    SECTION("huge LayerNumber or copper_index refuses with preflight.stack without OOM") {
        CHECK_THROWS_WITH(
            parse_gerber_job(R"({"GeneralSpecs":{"LayerNumber":2000000000},"FilesAttributes":[]})"),
            ContainsSubstring("preflight.stack"));
        CHECK_THROWS_WITH(
            parse_gerber_job(R"({"manifest_version":1,"files":[{"path":"a.gtl","role":"copper","copper_index":2000000000}]})"),
            ContainsSubstring("preflight.stack"));
    }

    SECTION("out-of-range Excellon FILE_FORMAT refuses with input.units without hang or OOM") {
        InputBudget budget;
        CHECK_THROWS_WITH(
            parse_excellon_drill("M48\n;FILE_FORMAT=1:1000000000\nMETRIC,TZ\nT01C0.5\n%\nX10Y10\nM30\n",
                                 "bad_fmt.drl", budget, 2),
            ContainsSubstring("input.units"));
        CHECK_THROWS_WITH(
            parse_excellon_drill("M48\n;FILE_FORMAT=-5:-5\nMETRIC,LZ\nT01C0.5\n%\nX10Y10\nM30\n",
                                 "neg_fmt.drl", budget, 2),
            ContainsSubstring("input.units"));
    }

    SECTION("deeply nested macro expression and huge polygon aperture vertex count fail safely") {
        InputBudget budget;
        std::string deep = "%FSLAX46Y46*%\n%MOMM*%\n%AMDEEP*1,1,";
        deep.append(2000, '(');
        deep += "1.0";
        deep.append(2000, ')');
        deep += ",0,0*%\n%ADD10DEEP*%\nD10*\nX0Y0D03*\nM02*\n";
        REQUIRE_NOTHROW(parse_gerber_layer(deep, "deep_macro.gtl", budget));

        CHECK_THROWS_WITH(
            parse_gerber_layer("%FSLAX46Y46*%\n%MOMM*%\n%ADD10P,1.0X1000000000*%\nD10*\nX0Y0D03*\nM02*\n",
                               "huge_poly.gtl", budget),
            ContainsSubstring("input.geometry"));
        CHECK_THROWS_WITH(
            parse_gerber_layer("%FSLAX46Y46*%\n%MOMM*%\n%LS1e200*%\nM02*\n", "huge_ls.gtl", budget),
            ContainsSubstring("input.geometry"));
    }

    SECTION("saved sliver bottleneck fuzz regression finishes cleanly under gerber_inspect_json") {
        const std::filesystem::path repro =
            std::filesystem::path(KR_SOURCE_DIR) / "fuzz" / "regressions" / "gerber-sliver-bottleneck-timeout.gtl";
        std::ifstream ifs(repro, std::ios::binary);
        REQUIRE(ifs.good());
        const std::string gtl((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        GerberPackage pkg;
        pkg.job_path = "manifest.json";
        pkg.job_text =
            R"({"manifest_version":1,"unit":"mm","drills_not_required":true,"copper_layers":["F.Cu"],"files":[{"path":"fuzz.gtl","role":"copper","layer":"F.Cu","copper_index":0},{"path":"profile.gm1","role":"profile"}]})";
        pkg.files["fuzz.gtl"] = gtl;
        pkg.files["profile.gm1"] =
            "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,0.1*%\nD10*\n"
            "X0Y0D02*\nX50000000Y0D01*\nX50000000Y50000000D01*\nX0Y50000000D01*\nX0Y0D01*\nM02*\n";
        const GerberReadResult res = read_gerber_package(pkg);
        const std::string json = gerber_inspect_json(res);
        CHECK_THAT(json, ContainsSubstring("\"schema_version\":1"));
    }
}

TEST_CASE("gerber: drill reader preserves cut boundaries and never substitutes round holes", "[gerber][item399]") {
    SECTION("single straight G85 and routed cuts, modal G01, M17, and rapid positioning") {
        InputBudget b;
        const std::string drl =
            "M48\n"
            ";#@! TF.FileFunction,Plated,1,2,PTH\n"
            "METRIC\n"
            "T1C0.500\n"
            "%\n"
            "G90\n"
            "G05\n"
            "T1\n"
            "X2.000Y2.000\n"
            "X5.000Y5.000G85X5.500Y5.000\n"
            "G00X8.000Y5.000\n"
            "M15\n"
            "G01X8.500Y5.000\n"
            "M16\n"
            "X11.000Y5.000\n"
            "M15\n"
            "G01\n"
            "X11.500Y5.000\n"
            "M17\n"
            "G05\n"
            "X14.000Y2.000\n"
            "M30\n";
        const auto dd = parse_excellon_drill(drl, "slots.drl", b, 2);
        REQUIRE(dd.cuts.size() == 3);
        // 2 round drill hits + 3 straight slots = 5 holes; rapid move X11.000Y5.000 must NOT create a round hole.
        REQUIRE(dd.holes.size() == 5);
        CHECK_FALSE(dd.holes[0].is_slot);
        CHECK(dd.holes[0].cut_id == -1);
        CHECK(dd.holes[1].is_slot);
        CHECK(dd.holes[1].cut_id == 0);
        CHECK(dd.holes[2].is_slot);
        CHECK(dd.holes[2].cut_id == 1);
        CHECK(dd.holes[3].is_slot);
        CHECK(dd.holes[3].cut_id == 2);
        CHECK_FALSE(dd.holes[4].is_slot);
        CHECK(dd.holes[4].cut_id == -1);

        CHECK(dd.cuts[0].kind == GerberDrillCutKind::StraightG85);
        CHECK(dd.cuts[0].move_count == 1);
        CHECK_FALSE(dd.cuts[0].has_arc);
        CHECK(dd.cuts[1].kind == GerberDrillCutKind::StraightRouted);
        CHECK(dd.cuts[1].move_count == 1);
        CHECK(dd.cuts[2].kind == GerberDrillCutKind::StraightRouted);
        CHECK(dd.cuts[2].move_count == 1);
        CHECK(dd.cuts[2].start_um.x == Approx(11000.0));
        CHECK(dd.cuts[2].end_um.x == Approx(11500.0));
    }

    SECTION("multi-move linear cut, arc cut, and zero-move plunge preserve cut boundaries without round holes") {
        InputBudget b;
        const std::string drl =
            "M48\n"
            ";#@! TF.FileFunction,Plated,1,2,PTH\n"
            "METRIC\n"
            "T1C0.500\n"
            "%\n"
            "G90\n"
            "T1\n"
            "G00X5.000Y5.000\n"
            "M15\n"
            "G01X5.300Y5.000\n"
            "G01X5.600Y5.000\n"
            "M16\n"
            "G00X9.000Y5.000\n"
            "M15\n"
            "G02X10.000Y5.000A0.500\n"
            "M16\n"
            "G00X13.000Y5.000\n"
            "M15\n"
            "M16\n"
            "M30\n";
        const auto dd = parse_excellon_drill(drl, "compound.drl", b, 2);
        REQUIRE(dd.cuts.size() == 3);
        // Multi-move linear cut has 2 moves sharing cut_id=0; arc and zero-move emit 0 round holes.
        REQUIRE(dd.holes.size() == 2);
        CHECK(dd.holes[0].cut_id == 0);
        CHECK(dd.holes[1].cut_id == 0);
        CHECK(dd.holes[0].is_slot);
        CHECK(dd.holes[1].is_slot);

        CHECK(dd.cuts[0].kind == GerberDrillCutKind::Compound);
        CHECK(dd.cuts[0].move_count == 2);
        CHECK_FALSE(dd.cuts[0].has_arc);
        CHECK(dd.cuts[0].start_um.x == Approx(5000.0));
        CHECK(dd.cuts[0].end_um.x == Approx(5600.0));

        CHECK(dd.cuts[1].kind == GerberDrillCutKind::Compound);
        CHECK(dd.cuts[1].move_count == 1);
        CHECK(dd.cuts[1].has_arc);
        CHECK(dd.cuts[1].start_um.x == Approx(9000.0));
        CHECK(dd.cuts[1].end_um.x == Approx(10000.0));

        CHECK(dd.cuts[2].kind == GerberDrillCutKind::Compound);
        CHECK(dd.cuts[2].move_count == 0);
        CHECK_FALSE(dd.cuts[2].has_arc);
    }

    SECTION("MixedPlating and conflicting manifest plating remain Unknown on cuts") {
        InputBudget b;
        const std::string mixed =
            "M48\n;#@! TF.FileFunction,MixedPlating,1,2,PTH\nMETRIC\nT1C0.500\n%\nG90\nG05\nT1\n"
            "X5.000Y5.000G85X5.500Y5.000\nM30\n";
        const auto dd = parse_excellon_drill(mixed, "mixed.drl", b, 2);
        CHECK(dd.plating == GerberDrillPlating::Unknown);
        CHECK(dd.span_from == 0);
        CHECK(dd.span_to == 1);
        REQUIRE(dd.cuts.size() == 1);
        CHECK(dd.cuts[0].plating == GerberDrillPlating::Unknown);

        auto pkg = make_minimal_2layer_pkg();
        pkg.files["pth.drl"] =
            "M48\n;#@! TF.FileFunction,NonPlated,1,2,NPTH\nMETRIC\nT1C0.500\n%\nG90\nG05\nT1\n"
            "X5.000Y5.000G85X5.500Y5.000\nM30\n";
        const auto res = read_gerber_package(pkg);
        REQUIRE(res.drill_cuts.size() == 1);
        CHECK(res.drill_cuts[0].plating == GerberDrillPlating::Unknown);
    }
}

TEST_CASE("531 Gerber pruning matches exhaustive ordered scans on a sparse panel", "[gerber]") {
    std::vector<Box> boxes;
    for (int i = 0; i < 4096; ++i) {
        const int id = (i * 193) % 4096;
        const int row = id / 64;
        const double x = 1000 * (id % 64), y = 1000 * row;
        boxes.push_back({x, y, x + 900, y + 900});
    }
    boxes.push_back({0, 0, 64000, 64000});
    boxes.push_back({});
    const detail::GerberBoxIndex tree(boxes.size(), [&](auto i) { return boxes[i]; });
    std::size_t tested = 0;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const double margin = i % 2 ? 100 : 99.999;
        const auto q = boxes[i].inflated(margin);
        std::vector<std::size_t> expected;
        for (auto j = i + 1; j < boxes.size(); ++j) {
            const auto& b = boxes[j];
            if (q.x0 <= b.x1 && b.x0 <= q.x1 && q.y0 <= b.y1 && b.y0 <= q.y1) expected.push_back(j);
        }
        REQUIRE(tree.query(boxes[i], margin, i + 1, &tested) == expected);
    }
    // Count leaf entries. A scan would visit more than eight million pairs.
    CHECK(tested < 128 * boxes.size());
}

TEST_CASE("531 Gerber retains explicit budgets and diagnoses a zero-diameter drill hit", "[gerber]") {
    auto pkg = make_minimal_2layer_pkg();
    pkg.budget.primitives = 1;
    CHECK_THROWS_AS(read_gerber_package(pkg), std::length_error);
    InputBudget budget;
    CHECK_THROWS_WITH(parse_excellon_drill("M48\nMETRIC\nT1C0.000\n%\nT1\nX1Y2\nM30\n",
                                           "rounded.drl", budget, 2),
                      ContainsSubstring("rounded.drl (T1C0.000)"));
}

TEST_CASE("531 Gerber reuses temporary edge storage but bounds all surviving copper", "[gerber]") {
    auto pkg = make_minimal_2layer_pkg();
    for (const auto* layer : {"f.gtl", "b.gbl"}) {
        auto& text = pkg.files.at(layer);
        text.insert(text.find("M02*"), "X5000000Y5000000D03*\nX5000000Y5000000D03*\n");
    }
    // Each layer has three coincident 160-edge disks but keeps just one.
    pkg.budget.primitives = 800;
    const auto result = read_gerber_package(pkg);
    REQUIRE(result.islands.size() == 2);
    CHECK(result.islands.front().outer_um.size() == 160);
    CHECK(result.islands.back().outer_um.size() == 160);
    pkg.budget.primitives = 550;
    CHECK_THROWS_AS(read_gerber_package(pkg), std::length_error);
    auto single = make_minimal_2layer_pkg();
    single.budget.primitives = 250;
    CHECK_THROWS_AS(read_gerber_package(single), std::length_error);
}

TEST_CASE("531 A dense back layer can use workspace before the front layer occupies it", "[gerber]") {
    auto pkg = make_minimal_2layer_pkg();
    auto& back = pkg.files.at("b.gbl");
    back.insert(back.find("M02*"), "X5000000Y5000000D03*\nX5000000Y5000000D03*\n");
    const auto reference = read_gerber_package(pkg);
    // Three coincident disks need 480 edges but leave only 160 vertices.
    // A retained front disk would leave fewer than 480 of the 550 available.
    pkg.budget.primitives = 550;
    const auto bounded = read_gerber_package(pkg);
    REQUIRE(bounded.islands.size() == 2);
    CHECK(bounded.islands.front().layer_index == 0);
    CHECK(bounded.islands.back().layer_index == 1);
    CHECK(gerber_inspect_json(bounded) == gerber_inspect_json(reference));
    pkg.budget.primitives = 479;
    CHECK_THROWS_AS(read_gerber_package(pkg), std::length_error);
}

TEST_CASE("531 More flashes can still require less workspace than the front layer", "[gerber]") {
    auto pkg = make_minimal_2layer_pkg();
    auto& front = pkg.files.at("f.gtl");
    front.insert(front.find("M02*"), "X5000000Y5000000D03*\nX5000000Y5000000D03*\n");
    auto& back = pkg.files.at("b.gbl");
    back.replace(back.find("2.000000"), 8, "0.200000");
    back.insert(back.find("M02*"), "X6000000Y5000000D03*\nX7000000Y5000000D03*\nX8000000Y5000000D03*\n");
    const auto expected = gerber_inspect_json(read_gerber_package(pkg));
    // Processing the four small disks first leaves too little for the three
    // coincident disks. The original front-to-back order still fits.
    pkg.budget.primitives = 550;
    const auto result = read_gerber_package(pkg);
    REQUIRE(result.islands.size() == 5);
    CHECK(gerber_inspect_json(result) == expected);
}

TEST_CASE("531 Gerber keeps contact order and discards strict joins after a registration error", "[gerber]") {
    auto pkg = make_minimal_2layer_pkg();
    auto& drill = pkg.files.at("pth.drl");
    drill.insert(drill.find("M30"), "X5.25Y5.00\n");
    const auto registered = read_gerber_package(pkg);
    REQUIRE(registered.groups.size() == 1);
    const std::vector<int> expected{0, 1};
    CHECK(registered.groups.front().hole_indices == expected);
    const auto physical = build_gerber_physical_connectivity(registered);
    REQUIRE(physical.physical_groups.size() == 1);
    CHECK(physical.physical_groups.front().hole_indices == expected);
    const auto eroded = evaluate_gerber_eroded_connectivity(registered, 90);
    REQUIRE(eroded.eroded_groups.size() == 1);
    CHECK(eroded.eroded_groups.front().hole_indices == expected);

    drill.insert(drill.find("M30"), "X15.00Y5.00\n");
    const auto missed = read_gerber_package(pkg);
    REQUIRE(missed.groups.size() == 2);
    for (const auto& group : missed.groups) CHECK(group.hole_indices.empty());
    const auto contacts = build_gerber_physical_connectivity(missed);
    CHECK_FALSE(contacts.drill_registration_ok);
    REQUIRE(contacts.physical_groups.size() == 1);
    CHECK(contacts.physical_groups.front().hole_indices == expected);
}

TEST_CASE("595 Check job and drill declarations before joining copper", "[gerber][item595]") {
    auto pkg = make_minimal_2layer_pkg();
    auto& file = pkg.files.at("pth.drl");
    const std::string data = "T01C0.8\n%\nT01\nX5.0Y5.0\nM30\n";
    SECTION("A contradictory tool or span blocks all joins") {
        for (std::string header : {";#@! TA.AperFunction,NonPlated,NPTH,ComponentDrill", ";DRILL_SPAN=2-3",
                                   ";TYPE=PLATED\n;TYPE=NPTH", ";#@! TF.FileFunction,Plated,2,1,PTH"}) {
            file = "M48\nMETRIC\n" + header + "\n" + data;
            const auto res = read_gerber_package(pkg);
            REQUIRE(res.holes.size() == 1);
            CHECK(res.holes.front().plating == GerberDrillPlating::Unknown);
            CHECK(res.board.input->states.at(F::Spans) == S::Unknown);
            CHECK_FALSE(build_gerber_physical_connectivity(res).file_registration_ok);
            CHECK(res.groups.size() == 2);
        }
    }
    SECTION("Each mixed tool keeps its plating on hits and slots") {
        pkg.job_text.replace(pkg.job_text.find("\"plated\""), 8, "\"mixed\"");
        file = "M48\n;#@! TF.FileFunction,MixedPlating,1,2\nMETRIC\n"
               ";#@! TA.AperFunction,Plated,PTH,ViaDrill\nT01C0.8\n;#@! TD\n"
               ";#@! TA.AperFunction,NonPlated,NPTH,ComponentDrill\nT02C0.5\n%\n"
               "T02\nX8.0Y5.0G85X9.0Y5.0\nT01\nX5.0Y5.0\nM30\n";
        const auto res = read_gerber_package(pkg);
        REQUIRE(res.holes.size() == 2);
        REQUIRE(res.drill_cuts.size() == 1);
        CHECK(res.holes[0].plating == GerberDrillPlating::NonPlated);
        CHECK(res.drill_cuts.front().plating == GerberDrillPlating::NonPlated);
        CHECK(res.holes[1].plating == GerberDrillPlating::Plated);
        CHECK(res.board.input->states.at(F::Spans) == S::Supplied);
        CHECK(res.groups.size() == 1);
    }
    SECTION("A job span must agree with the Excellon span") {
        pkg.job_text = R"({"GeneralSpecs":{"LayerNumber":2},"FilesAttributes":[
            {"Path":"f.gtl","FileFunction":"Copper,L1,Top"},
            {"Path":"b.gbl","FileFunction":"Copper,L2,Bot"},
            {"Path":"prof.gm1","FileFunction":"Profile,NP"},
            {"Path":"pth.drl","FileFunction":"Plated,1,2,PTH"}]})";
        file = "M48\nMETRIC\n;DRILL_SPAN=1-3\n" + data;
        CHECK(read_gerber_package(pkg).board.input->states.at(F::Spans) == S::Unknown);
        file = "M48\nMETRIC\n;DRILL_SPAN=1-2\n" + data;
        CHECK(read_gerber_package(pkg).board.input->states.at(F::Spans) == S::Supplied);
    }
    SECTION("A cut must have an end before its wall can join copper") {
        for (std::string op : {"X5.0Y5.0G85", "G00X5.0Y5.0\nM15\nG01X5.4Y5.0"}) {
            file = "M48\nMETRIC\nT1C0.8\n%\nT1\n" + op + "\nM30\n";
            auto res = read_gerber_package(pkg);
            CHECK(res.board.input->states.at(F::Spans) == S::Unknown);
            CHECK_FALSE(build_gerber_physical_connectivity(res).file_registration_ok);
        }
    }
    SECTION("A copper plot on the wrong layer invalidates the drill registration") {
        auto& top = pkg.files.at("f.gtl");
        top.replace(top.find("L1,Top"), 6, "L2,Bot");
        auto res = read_gerber_package(pkg);
        CHECK(res.board.input->states.at(F::Layers) == S::Unknown);
        CHECK_FALSE(build_gerber_physical_connectivity(res).file_registration_ok);
        CHECK(res.groups.size() == 2);
    }
    SECTION("An invalid manifest cannot default to through plating") {
        for (std::string bad : {"\"plating\":\"invalid\"", "\"span\":[0]", "\"span\":[1,0]"}) {
            auto text = pkg.job_text;
            const auto start = text.find("\"plating\"");
            text.replace(start, text.find('}', start) - start, bad);
            CHECK_THROWS_AS(parse_gerber_job(text), std::invalid_argument);
        }
    }
}
