// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gerber_x3.hpp"

#include "kr/gerber_reader.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>

namespace {

using namespace kr;
using Catch::Approx;

// The board already contains the translated and rotated panel instances.
// Both faces have asymmetric land patterns, so reflecting X twice is visible.
const auto board_text = R"((kicad_pcb (version 20260101) (generator "test")
    (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" signal) (2 "B.Cu" signal))
    (setup (aux_axis_origin 10 20))
    (variants (variant (name "Build")))
    (footprint "Lib:BGA" (layer "F.Cu") (at 12 17 90) (uuid "a") (path "/a")
      (property "Reference" "A_U1") (property "Value" "IC") (property "MPN" "BASE")
      (property "Manufacturer" "M,fg*%")
      (variant (name "Build") (field (name "MPN") (value "ALT")))
      (fp_rect (start -2 -1) (end 2 1) (layer "F.Fab") (width 0.1))
      (pad "A1" smd rect (at -1 -0.5) (size 0.5 0.5) (layers "F.Cu") (pinfunction "A,B"))
      (pad "B3" smd rect (at 1 0) (size 0.5 0.5) (layers "F.Cu")))
    (footprint "Lib:HDR" (layer "B.Cu") (at 9 22 -90) (uuid "b") (path "/b")
      (property "Reference" "B_J2") (property "Value" "Header") (property "MPN" "H")
      (fp_rect (start -2 -1) (end 3 1) (layer "B.Fab") (width 0.1))
      (pad "1" thru_hole rect (at 2 0.5) (size 1 1) (drill 0.7) (layers "*.Cu"))
      (pad "2" thru_hole circle (at 0 0) (size 1 1) (drill 0.7) (layers "*.Cu")))
    (footprint "Lib:R" (layer "F.Cu") (at 6 8) (uuid "c") (path "/c")
      (property "Reference" "R3") (property "Value" "1k") (property "MPN" "R")
      (variant (name "Build") (dnp yes))
      (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu")))
    (footprint "Lib:Mark" (layer "F.Cu") (at 0 0) (uuid "d")
      (property "Reference" "X4") (attr exclude_from_pos_files))
))";

const std::string cpl = "variant,ref,value,mpn,footprint,x,y,angle,side\n"
                        "Build,A_U1,IC,ALT,Lib:BGA,12,17,90,front\n"
                        "Build,B_J2,Header,H,Lib:HDR,9,22,270,back\n";

std::string change(std::string s, const std::string& from, const std::string& to) {
    const auto pos = s.find(from);
    REQUIRE(pos != s.npos);
    return s.replace(pos, from.size(), to);
}

GerberX3Options variant() {
    GerberX3Options opt;
    opt.assembly.variant = "Build";
    opt.bom["A_U1"] = {"", "", "Dist", "ABC", 1.25};
    return opt;
}

TEST_CASE("X3 fitted layers agree with both placement frames and the artwork reader", "[gerber_x3]") {
    const auto pcb = read_kicad_pcb(board_text);
    const auto opt = variant();
    const auto files = GerberX3Exporter::write(pcb, opt);
    const auto again = GerberX3Exporter::write(pcb, opt);
    CHECK(files.top == again.top);
    CHECK(files.bottom == again.bottom);
    CHECK(files.sha256 == input_sha256(files.top) + "  top.gbr\n" +
                          input_sha256(files.bottom) + "  bottom.gbr\n");
    CHECK(files.top.find("R3") == std::string::npos);
    CHECK(files.top.find("%TO.C,X4*%") == std::string::npos);
    CHECK(files.top.find("%TO.CMfr,M\\u002Cfg\\u002A\\u0025*%") != std::string::npos);
    CHECK(files.bottom.find("%TF.FileFunction,Component,L4,Bot*%") != std::string::npos);
    const auto top = GerberX3Parser::parse(files.top);
    const auto bot = GerberX3Parser::parse(files.bottom);
    REQUIRE(top.components.size() == 1);
    REQUIRE(bot.components.size() == 1);
    const auto& a = top.components.front();
    const auto& b = bot.components.front();
    CHECK(a.reference == "A_U1");
    CHECK(a.bom.mpn == "ALT");
    CHECK(a.bom.manufacturer == "M,fg*%");
    CHECK(a.bom.height_mm == 1.25);
    CHECK(a.bom.supplier_part == "ABC");
    CHECK(a.mount == "SMD");
    CHECK(a.rotation_deg == 90);
    REQUIRE(a.pins.size() == 2);
    CHECK(a.pins[0].name == "A,B");
    REQUIRE(a.pin1_um);
    CHECK(a.pin1_um->x == Approx(1500));
    CHECK(a.pin1_um->y == Approx(2000));
    CHECK(a.outline_kind == "Body");
    CHECK(a.outline_um.x0 == Approx(1000));
    CHECK(a.outline_um.y1 == Approx(5000));
    CHECK(b.reference == "B_J2");
    CHECK(b.mount == "TH");
    CHECK(b.rotation_deg == 90);
    REQUIRE(b.pin1_um);
    CHECK(b.pin1_um->x == Approx(-1500));
    CHECK(b.pin1_um->y == Approx(-4000));
    CHECK(GerberX3Verifier::verify(pcb, top, bot, cpl, opt).empty());
    const std::string pos = "Ref,Val,Package,PosX,PosY,Rot,Side\r\n"
                            "B_J2,Header,HDR,-1,-2,-90,bottom\r\nA_U1,IC,BGA,2,3,450,top\r\n";
    CHECK(GerberX3Verifier::verify(pcb, top, bot, pos, opt).empty());

    for (bool back : {false, true}) {
        InputBudget budget;
        const auto art = parse_gerber_layer(back ? files.bottom : files.top, "placement.gbr", budget);
        CHECK(art.file_attributes.at(".FileFunction") == (back ? "Component,L4,Bot" : "Component,L1,Top"));
        int mains = 0, pins = 0;
        for (const auto& op : art.ops) {
            if (!op.is_flash) continue;
            CHECK(op.component_attr == (back ? "B_J2" : "A_U1"));
            if (op.aper_function == "ComponentMain") {
                ++mains;
                CHECK(op.anchor_um.x == Approx(back ? -1000 : 2000));
                CHECK(op.anchor_um.y == Approx(back ? -2000 : 3000));
            } else if (op.aper_function == "ComponentPin") {
                if (++pins == 1) {
                    CHECK(op.pin_attr.starts_with(back ? "B_J2,1" : "A_U1,A1"));
                    CHECK(op.anchor_um.x == Approx(back ? -1500 : 1500));
                    CHECK(op.anchor_um.y == Approx(back ? -4000 : 2000));
                }
            }
        }
        CHECK(mains == 1);
        CHECK(pins == 2);
    }
}

TEST_CASE("X3 identifies independent placement, metadata, pin and fit faults", "[gerber_x3]") {
    const auto pcb = read_kicad_pcb(board_text);
    const auto opt = variant();
    auto files = GerberX3Exporter::write(pcb, opt);
    const auto top = GerberX3Parser::parse(files.top);
    const auto bot = GerberX3Parser::parse(files.bottom);
    auto has = [](const auto& issues, const std::string& ref, const std::string& key) {
        return std::any_of(issues.begin(), issues.end(), [&](const auto& issue) {
            return issue.reference == ref && issue.field == key;
        });
    };
    files.bottom = change(files.bottom, "CRot,90", "CRot,-90");
    files.bottom = change(files.bottom, "X-1500000Y-4000000D03", "X-1510000Y-4000000D03");
    files.top = change(files.top, "X2000000Y3000000D03", "X2001001Y3000000D03");
    files.top = change(files.top, "%TO.CMPN,ALT*%", "");
    files.top = change(files.top, "CVal,IC", "CVal,wrong");
    const auto issues = GerberX3Verifier::verify(pcb, GerberX3Parser::parse(files.top),
                                                 GerberX3Parser::parse(files.bottom), cpl, opt);
    CHECK(has(issues, "A_U1", "centroid.x_um"));
    CHECK(has(issues, "A_U1", "mpn"));
    CHECK(has(issues, "A_U1", "value"));
    CHECK(has(issues, "B_J2", "rotation_deg"));
    CHECK(has(issues, "B_J2", "pin.1.x_um"));
    for (const auto& issue : issues) {
        if (issue.field == "pin.1.x_um") CHECK(issue.delta.value() == Approx(-10));
        if (issue.field == "centroid.x_um") CHECK(issue.delta.value() == Approx(1.001));
    }
    auto extra = GerberX3Parser::parse(GerberX3Exporter::write(pcb).top);
    CHECK(has(GerberX3Verifier::verify(pcb, extra, bot, cpl, opt), "R3", "dnp"));
    extra.components.front().reference = "Z99";
    auto wrong = GerberX3Verifier::verify(pcb, extra, bot, cpl, opt);
    CHECK(has(wrong, "Z99", "component"));
    CHECK(has(wrong, "A_U1", "component"));
    extra = top;
    extra.components.front().side = "Bot";
    CHECK(has(GerberX3Verifier::verify(pcb, extra, bot, cpl, opt), "A_U1", "side"));
    const auto drift = change(cpl, "9,22,270,back", "10,22,269,front");
    wrong = GerberX3Verifier::verify(pcb, top, bot, drift, opt);
    CHECK(has(wrong, "B_J2", "cpl.centroid.x_um"));
    CHECK(has(wrong, "B_J2", "cpl.rotation_deg"));
    CHECK(has(wrong, "B_J2", "cpl.side"));
    CHECK_THROWS_AS(GerberX3Verifier::verify(pcb, top, bot, change(cpl, "270", ""), opt), std::invalid_argument);
    CHECK_THROWS_AS(GerberX3Verifier::verify(pcb, top, bot, "", opt), std::invalid_argument);
}

TEST_CASE("X3 reader rejects truncated commands and ambiguous component scopes", "[gerber_x3]") {
    const auto text = GerberX3Exporter::write(read_kicad_pcb(board_text), variant()).top;
    const std::pair<std::string, std::string> changes[] = {
        {"%TD*%\nM02", "M02"}, {"M02*", ""}, {"M02*", "M02*D10*"}, {"%TO.C,A_U1*%", ""},
        {"%TO.CRot,90*%", ""}, {"CRot,90", "CRot,nan"}, {"CRot,90", "CRot,90deg"},
        {"TO.P,A_U1,A1", "TO.P,WRONG,A1"}, {"TO.P,A_U1,A1", "TO.P,A_U1,"},
        {"X2000000", "X12345678901"}, {"FSLAX46Y46", "FSLAX46Y45"}, {"MOMM*%", "MOMM*"},
        {"CMnt,SMD", "CMnt,None"}, {"\\u002C", "\\uD800"}, {"L1,Top", "L1,Bot"},
        {"D10*", "D99*"}, {"%TO.C,A_U1*%", "%TO.C,A_U1*%%TO.C,A_U1*%"},
        {"ComponentMain", "Bad"}, {"D02*", "D01*"}, {"D03*", "D02*"},
        {"Positive", "Negative"}, {"CVal,IC", "CVal," + std::string(17000, 'x')}
    };
    for (const auto& [old, replacement] : changes) {
        CAPTURE(old);
        CHECK_THROWS_AS(GerberX3Parser::parse(change(text, old, replacement)), std::invalid_argument);
    }
}

TEST_CASE("X3 accepts independent modal plot data and empty faces", "[gerber_x3]") {
    const auto layer = GerberX3Parser::parse(
        "%TF.FileFunction,Component,L2,Bot*%\r\n%FSLAX35Y35*%%MOMM*%G04 positions*G01*"
        "%TA.AperFunction,ComponentMain*%%ADD85C,0.2*%%TD*%"
        "%TA.AperFunction,ComponentPin*%%ADD21R,0.2X0.2*%%TD*%"
        "D85*%TO.C,R1*%%TO.CRot,-135*%X12345Y-200000D03*D21*%TO.P,R1,1*%X20000D03*%TD*%M02*");
    REQUIRE(layer.components.size() == 1);
    const auto& c = layer.components.front();
    CHECK(c.centroid_um.x == Approx(123.45));
    REQUIRE(c.pin1_um);
    CHECK(c.pin1_um->y == Approx(-2000));
    const auto mechanical = GerberX3Parser::parse(
        "%TF.FileFunction,Component,L1,Top*%%FSLAX46Y46*%%MOMM*%"
        "%TA.AperFunction,ComponentMain*%%ADD10C,0.3*%%TD*%"
        "%TA.AperFunction,ComponentPin*%%ADD11C,0.1*%%TD*%"
        "D10*%TO.C,H1*%%TO.CMnt,TH*%%TO.CRot,0*%X0Y0D03*D11*%TO.P,H1,*%X0Y0D03*"
        "X1000Y3000D03*%TD.P*%%TD*%M02*");
    REQUIRE(mechanical.components.at(0).pins.size() == 2);
    CHECK(mechanical.components.at(0).pins.front().number.empty());
    CHECK(mechanical.components.at(0).pins.back().position_um.y == Approx(3));
    const auto missing = read_kicad_pcb(change(board_text, "(at 12 17 90)", ""));
    CHECK_THROWS_AS(GerberX3Exporter::write(missing), std::invalid_argument);
    auto pcb = read_kicad_pcb(change(board_text, "(layer \"B.Cu\")", "(layer \"F.Cu\")"));
    const auto files = GerberX3Exporter::write(pcb);
    const auto top = GerberX3Parser::parse(files.top);
    const auto bot = GerberX3Parser::parse(files.bottom);
    CHECK(bot.components.empty());
    CHECK(top.components.size() == 3);
    CHECK(GerberX3Verifier::verify(pcb, top, bot).empty());
    pcb.footprints.at(2).dnp = true;
    CHECK(GerberX3Parser::parse(GerberX3Exporter::write(pcb).top).components.size() == 2);
    pcb.footprints.front().position_um.x = 1e9;
    CHECK_THROWS_AS(GerberX3Exporter::write(pcb), std::invalid_argument);
}

}  // namespace
