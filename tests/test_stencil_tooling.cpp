// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/stencil_tooling.hpp"
#include "kr/gerber_reader.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;
using G = StencilToolingGenerator;
using P = StencilPattern;
constexpr auto top = StencilFace::Top;
constexpr auto bottom = StencilFace::Bottom;
constexpr auto pi = std::numbers::pi;

KiCadPcb board(const std::string& pads, const std::string& extra = "") {
    return read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator test)
        (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (35 "F.Paste" user) (34 "B.Paste" user))
        (footprint "Fixture" (layer "F.Cu") (at 0 0) (property "Reference" "U1") )" +
        pads + ")" + extra + ")");
}

StencilProcess process(double foil = 100) {
    StencilProcess p;
    p.evidence = "Reviewed \"fixture\" revision A";
    p.foil_um = foil;
    return p;
}

StencilTooling run(const KiCadPcb& pcb, const StencilProcess& p) {
    auto out = G::generate(pcb, p);
    INFO(out.json);
    detail::JsonValue report;
    std::string error;
    REQUIRE(detail::StrictJsonParser(out.json).parse(report, error));
    REQUIRE(report.obj_val.at("violations").arr_val.size() == out.violations.size());
    if (!out.ready()) {
        CHECK(out.top_gerber.empty());
        CHECK(out.bottom_gerber.empty());
    }
    return out;
}

void fails(const KiCadPcb& pcb, const StencilProcess& p, const std::string& reason) {
    const auto out = run(pcb, p);
    INFO(out.json);
    CHECK(out.json.find(reason) != std::string::npos);
    REQUIRE_FALSE(out.ready());
}

TEST_CASE("Straight-wall release uses the exact perimeter and minimum caliper", "[stencil]") {
    const auto circle = G::rounded_rect({300,300}, 150, 127);
    CHECK(circle.area_ratio == Approx(300.0 / (4 * 127)));
    CHECK(circle.aspect_ratio == Approx(300.0 / 127));
    const auto rect = G::rounded_rect({250,900}, 0, 100);
    CHECK(rect.area_ratio == Approx(250.0 * 900 / (2 * 100 * (250 + 900))));
    CHECK(rect.aspect_ratio == Approx(2.5));
    const auto oval = G::rounded_rect({800,400}, 200, 150);
    CHECK(oval.area_um2 == Approx(400 * 400 + pi * 200 * 200));
    CHECK(oval.perimeter_um == Approx(800 + pi * 400));
    const auto rounded = G::rounded_rect({500,600}, 70, 100);
    CHECK(rounded.area_ratio == Approx((300000 - (4 - pi) * 4900) / (100 * (2200 - (8 - 2 * pi) * 70))));
    const auto tri = G::polygon({{0,0},{300,0},{0,400}}, 100);
    CHECK(tri.area_ratio == Approx(0.5));
    CHECK(tri.width_um == Approx(240));
    CHECK_THROWS_AS(G::polygon({{0,0},{10,10},{0,10},{10,0}}, 100), std::invalid_argument);
    CHECK_THROWS_AS(G::polygon({{0,0},{0,1}}, 100), std::invalid_argument);
    CHECK_THROWS_AS(G::rounded_rect({100,200}, 51, 100), std::invalid_argument);
    CHECK_THROWS_AS(G::rounded_rect({100,200}, 50, 0), std::invalid_argument);
}

TEST_CASE("A 0.4 mm ball grid needs the local thinner foil", "[stencil]") {
    const auto pcb = board(R"(
        (pad A1 smd circle (at 0 0) (size 0.3 0.3) (layers F.Cu F.Paste))
        (pad A2 smd circle (at 0.4 0) (size 0.3 0.3) (layers F.Cu F.Paste))
        (pad 3 smd rect (at 10 0) (size 1 1) (layers F.Cu F.Paste)))");
    auto p = process(127);
    p.library[{"Fixture","A1"}] = {P::Ball,"BGA"};
    p.library[{"Fixture","A2"}] = {P::Ball,"BGA"};
    p.library.at({"Fixture","A1"}).reduction = 0.15;
    fails(pcb, p, "area ratio");
    p.pockets = {{top,{-4000,-4000,4000,4000},100}, {top,{6000,-4000,14000,4000},150}};
    const auto out = run(pcb,p);
    INFO(out.json);
    REQUIRE(out.ready());
    REQUIRE(out.openings.size() == 3);
    CHECK(out.openings[0].plotted.area_ratio == Approx(0.675));
    CHECK(out.openings[2].foil_um == 150);
    CHECK(out.json.find("\"BGA\":0.675") != std::string::npos);
    CHECK(out.json.find("\"recommended_max_foil_um\":102") != std::string::npos);
    CHECK(out.json.find("\"bounds_um\":[-4000") != std::string::npos);
    p.pockets.front().bounds_um.x1 = 3549;
    fails(pcb, p, "Step-edge");
    p.pockets.front().bounds_um.x1 = 3550;
    CHECK(run(pcb,p).ready());
    p.pockets[1].bounds_um.x0 = 3500;
    fails(pcb,p,"Overlapping");
    p.pockets.resize(1);
    p.pockets[0].bounds_um.x1 = 6600;
    fails(pcb,p,"Step-edge");
    p.step_clearance_um = 2999;
    fails(pcb,p,"Invalid stencil process");
}

TEST_CASE("Coating, powder and aspect limits are independent", "[stencil]") {
    const auto pcb = board("(pad 1 smd circle (at 0 0) (size 0.25 0.25) (layers F.Cu F.Paste))");
    auto p = process();
    fails(pcb,p,"area ratio");
    p.nano_coated = true;
    CHECK(run(pcb,p).ready());
    p.min_aspect = 2.51;
    fails(pcb,p,"aspect ratio");
    const auto tiny = board("(pad 1 smd rect (at 0 0) (size 0.18 0.36) (layers F.Paste))");
    p = process(60);
    p.exceptions[{0,0,top}].package = "0201";
    fails(tiny,p,"powder size");
    p.powder = StencilPowder::Type3;
    fails(tiny,p,"powder size");
    p.powder = StencilPowder::Type5;
    CHECK(run(tiny,p).ready());
    p.powder = static_cast<StencilPowder>(7);
    fails(tiny,p,"Unknown powder");
}

TEST_CASE("0402 inner edges face each other after reflection and rotation", "[stencil]") {
    auto pcb = board(R"(
        (pad 1 smd rect (at -0.5 1) (size 0.5 0.6) (layers F.Cu F.Paste))
        (pad 2 smd rect (at 0.5 1) (size 0.5 0.6) (layers F.Cu F.Paste)))");
    for (auto pattern : {P::HomePlate, P::InvertedHomePlate, P::UNotch}) {
        auto p = process();
        p.library[{"Fixture","1"}] = {pattern,"0402"};
        p.exceptions[{0,1,top}] = {pattern,"0402"};
        auto out = run(pcb,p);
        INFO(out.json);
        REQUIRE(out.ready());
        REQUIRE(out.openings.size() == 2);
        const auto& left = out.openings[0];
        const auto& right = out.openings[1];
        CHECK(left.image.bbox().x0 == Approx(-750));
        CHECK(left.image.bbox().x1 < -250);
        CHECK(left.image.bbox().x1 == Approx(-right.image.bbox().x0));
        CHECK(left.plotted.area_um2 == Approx(right.plotted.area_um2));
        CHECK(left.plotted.area_um2 < 500 * 600);
        CHECK(left.image.pts.size() == (pattern == P::UNotch ? 8 : 5));
        auto mirrored = pcb;
        auto& pads = mirrored.footprints[0].pads;
        pads[0].position_um = {0,500};
        pads[1].position_um = {0,-500};
        out = run(mirrored,p);
        REQUIRE(out.ready());
        CHECK(out.openings[0].image.bbox().y0 > 200);
        CHECK(out.openings[1].image.bbox().y1 < -200);
    }
}

TEST_CASE("Thermal panes redistribute around a blocked via and retain their webs", "[stencil]") {
    auto pcb = board("(pad EP smd rect (at 0 0) (size 6 6) (layers F.Cu F.Paste))");
    auto p = process();
    auto& r = p.library[{"Fixture","EP"}];
    r = {P::WindowPane,"QFN"};
    r.columns = r.rows = 3;
    r.target_coverage = 0.60;
    r.pane_web_um = 250;
    pcb.vias.emplace_back().drill_um = 300;
    const auto out = run(pcb,p);
    INFO(out.json);
    REQUIRE(out.ready());
    REQUIRE(out.openings.size() == 8);
    double area = 0;
    for (const auto& a : out.openings) {
        CHECK(dist_point_shape({}, a.image) >= 200);
        area += a.plotted.area_um2;
        for (const auto& b : out.openings)
            if (&a != &b) CHECK(dist_shape_shape(a.image,b.image) >= 250);
    }
    CHECK(area / 36e6 == Approx(0.60).margin(1e-6));
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(out.json).parse(json, error));
    CHECK(json.obj_val.at("paste_volume_delta_pct").num_val == Approx(-40).margin(0.0001));
    r.target_coverage = 0.70;
    CHECK(run(pcb,p).ready());
    r.target_coverage = 0.55;
    CHECK(run(pcb,p).ready());
    r.target_coverage = 0.70;
    r.pane_web_um = 350;
    fails(pcb,p,"Infeasible window coverage");
    r.pane_web_um = 249;
    fails(pcb,p,"Invalid window-pane");
    r.pane_web_um = 300;
    p.min_web_um = 3000;
    fails(pcb,p,"Infeasible window web");
    p.min_web_um = 100;
    r.target_coverage = 0.60;
    pcb.vias[0].drill_um = 10000;
    fails(pcb,p,"All panes blocked");
    pcb.vias.clear();
    r.max_coverage = 0.59;
    fails(pcb,p,"coverage");
    r.max_coverage = 0.70;
    r.rows = 2;
    CHECK(run(pcb,p).openings.size() == 6);
}

TEST_CASE("A face-specific exception changes only the bottom plot", "[stencil]") {
    const auto pcb = board(R"(
        (pad 1 smd rect (at 2 3 90) (size 0.4 1) (layers *.Cu *.Paste))
        (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask))
        (pad "" smd oval (at 4 2 30) (size 0.4 1) (layers B.Paste))
        (pad "" smd roundrect (at 7 2 45) (size 1 0.8) (roundrect_rratio 0.2) (layers F.Paste))
        (pad 3 smd circle (at -2 1) (size 0.5 0.5) (layers B.Cu B.Paste) (solder_paste_margin -0.02)))");
    auto p = process();
    p.exceptions[{0,0,bottom}] = {P::FineLead,"QFP"};
    const auto out = run(pcb,p);
    INFO(out.json);
    REQUIRE(out.ready());
    REQUIRE(out.openings.size() == 5);
    CHECK(out.openings[0].design.area_um2 == Approx(400000));
    CHECK(out.openings[1].design.area_um2 == Approx(360000 - (4 - pi) * 2500));
    CHECK(out.openings[1].image.bbox().y0 == Approx(2820));
    CHECK(out.openings[2].design.area_um2 == Approx(600 * 400 + pi * 40000));
    CHECK(out.openings[3].design.area_um2 == Approx(800000 - (4 - pi) * 160 * 160));
    CHECK(out.openings[4].image.r == Approx(230));
    CHECK(out.top_gerber.find("%TF.FileFunction,Paste,Top*%") != std::string::npos);
    CHECK(out.bottom_gerber.find("%TF.FileFunction,Paste,Bot*%") != std::string::npos);
    CHECK(out.bottom_gerber.find("%TF.FilePolarity,Positive*%") != std::string::npos);
    CHECK(out.bottom_gerber.find("X-2000000Y-1000000D03*") != std::string::npos);
    CHECK(out.bottom_gerber.ends_with("M02*\n"));
    InputBudget budget;
    const auto layer = parse_gerber_layer(out.bottom_gerber, "test.gbp", budget);
    REQUIRE(layer.ops.size() == 3);
    CHECK(layer.ops[0].is_region);
    CHECK(layer.ops[2].is_flash);
    const auto again = run(pcb,p);
    CHECK(out.top_gerber == again.top_gerber);
    CHECK(out.bottom_gerber == again.bottom_gerber);
    CHECK(out.json == again.json);
}

TEST_CASE("Impossible webs and unreviewed jobs never publish either layer", "[stencil]") {
    auto pcb = board(R"(
        (pad 1 smd circle (at 0 0) (size 0.3 0.3) (layers F.Paste))
        (pad 2 smd rect (at 0.399 0) (size 0.3 0.4) (layers F.Paste))
        (pad 1 smd circle (at 0 0) (size 0.3 0.3) (layers B.Paste)))");
    auto p = process();
    fails(pcb,p,"web to F.Paste 0/1");
    pcb.footprints[0].pads[1].position_um.x = 400;
    CHECK(run(pcb,p).ready());
    p.exceptions[{0,2,bottom}].max_coverage = 0.9;
    fails(pcb,p,"coverage");
    p.exceptions.clear();
    p.exceptions[{0,0,top}] = {static_cast<P>(99),"bad"};
    fails(pcb,p,"Unknown compensation");
    p = process();
    p.exceptions[{0,9,top}] = {};
    fails(pcb,p,"Unmatched");
    p.evidence = " ";
    fails(pcb,p,"Missing process evidence");
    p = process(std::numeric_limits<double>::quiet_NaN());
    fails(pcb,p,"Invalid stencil process");
    fails(board("(pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu))"),process(),"No paste");
    fails(board("", "(gr_rect (start 0 0) (end 1 1) (layer F.Paste))"),process(),"Non-pad");
    fails(board("(pad 1 smd custom (at 0 0) (size 1 1) (layers F.Paste))"),process(),"custom");
}

TEST_CASE("Polygon paste uses its filled outline instead of the small pad anchor", "[stencil]") {
    const auto pcb = board(R"((pad 1 smd custom (at 1 -2 90) (size 0.1 0.1) (layers F.Paste)
        (primitives (gr_poly (pts (xy -0.5 -0.5) (xy 0.5 -0.5) (xy 0.5 0.25)
        (xy 0 0.5) (xy -0.5 0.25) (xy -0.5 -0.5)) (width 0) (fill yes)))))");
    const auto out = run(pcb,process());
    INFO(out.json);
    REQUIRE(out.ready());
    REQUIRE(out.openings.size() == 1);
    CHECK(out.openings[0].image.pts.size() == 5);
    CHECK(out.openings[0].plotted.area_um2 == Approx(875000));
    CHECK(out.openings[0].plotted.area_ratio == Approx(875000 / (100 * (2500 + 2 * std::hypot(500,250)))));
}

TEST_CASE("Pin-in-paste uses annular barrel volume and guards unprinted neighbours", "[stencil]") {
    auto pcb = board(R"(
        (pad 1 thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers *.Cu *.Mask))
        (pad 2 smd rect (at 3 0) (size 0.5 0.5) (layers F.Cu)))");
    auto p = process();
    auto& rule = p.exceptions[{0,0,top}];
    rule = {P::PinInPaste, "Connector"};
    rule.max_coverage = 6;
    fails(pcb,p,"pin-in-paste");
    rule.pin_diameter_um = 600;
    const auto out = run(pcb,p);
    INFO(out.json);
    REQUIRE(out.ready());
    REQUIRE(out.openings.size() == 1);
    const double free_volume = pi * (400 * 400 - 300 * 300) * 1600;
    CHECK(out.openings[0].plotted.area_um2 * 100 * 0.50 == Approx(free_volume * 0.75).epsilon(1e-6));
    pcb.footprints.front().pads[1].position_um.x = 1550;
    fails(pcb,p,"overprint near");
    pcb.stackup.board_thickness_um.reset();
    fails(pcb,p,"pin-in-paste");
}

TEST_CASE("Anchor overprint must satisfy both clearance and local coverage", "[stencil]") {
    auto pcb = board(R"(
        (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Paste))
        (pad 2 smd rect (at 1 0) (size 0.5 0.5) (layers F.Cu)))");
    auto p = process();
    auto& r = p.exceptions[{0,0,top}];
    r = {P::Anchor,"RF"};
    fails(pcb,p,"coverage");
    r.max_coverage = 1.45;
    auto out = run(pcb,p);
    REQUIRE(out.ready());
    CHECK(out.openings.at(0).design.area_um2 == Approx(1440000 - (4 - pi) * 10000));
    pcb.footprints[0].pads[1].position_um.x = 949;
    fails(pcb,p,"overprint near");
    pcb.vias.emplace_back().drill_um = 200;
    fails(pcb,p,"via clearance");
    pcb.vias[0].drill_um = 0;
    fails(pcb,p,"Unknown via drill");
    pcb.vias.clear();
    pcb.footprints[0].pads[1].pad_shape = "custom";
    fails(pcb,p,"Unsupported neighbouring copper");
}

TEST_CASE("The stricter of two local webs applies in either plot order", "[stencil]") {
    const auto pcb = board(R"(
        (pad 1 smd rect (at 0 0) (size 0.5 0.5) (layers F.Cu F.Paste))
        (pad 2 smd rect (at 0.7 0) (size 0.5 0.5) (layers F.Cu F.Paste)))");
    for (std::size_t i : {0, 1}) {
        auto p = process();
        auto& rule = p.exceptions[{0,i,top}];
        rule.min_web_um = 200;
        CHECK(run(pcb,p).ready());
        rule.min_web_um = 201;
        fails(pcb,p,"web to");
        rule.min_web_um = -1;
        fails(pcb,p,"Invalid local web");
    }
}

TEST_CASE("Unprinted neighbours and overprinted edges also clear foil transitions", "[stencil]") {
    const auto pcb = board(R"(
        (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Paste))
        (pad 2 smd rect (at 7 0) (size 1 1) (layers F.Cu)))");
    auto p = process();
    p.pockets = {{top,{-5000,-5000,3501,5000},127}};
    fails(pcb,p,"Step-edge");
    p.pockets[0].bounds_um.x1 = 3500;
    CHECK(run(pcb,p).ready());
    auto& r = p.exceptions[{0,0,top}];
    r = {P::Anchor,"Anchor"};
    r.max_coverage = 2;
    fails(pcb,p,"Step-edge");
}
} // namespace
