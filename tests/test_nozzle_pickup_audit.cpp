// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/nozzle_pickup_audit.hpp"
#include "kr/tool_access_audit.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

const std::string header = "Ref,Val,Package,PosX,PosY,Rot,Side\n";
const std::string convention = "mm,all,board,normal,all,include,include";
const std::string centered = "U1,X,Flat,10,-5,0,top\n";
const std::string unit = R"((kicad_pcb (version 20260101)
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (footprint "Lib:Flat" (layer "F.Cu") (at 10 5) (uuid "u")
    (property "Reference" "U1")
    (pad "1" smd rect (at -1 0) (size 1 1) (layers "F.Cu"))
    (pad "2" smd rect (at 1 0) (size 1 1) (layers "F.Cu")))
  (segment (start 9 5) (end 11 5) (width 0.25) (layer "F.Cu"))))";
const std::string flat = R"({"Lib:Flat":{
  "flat_um":{"rect":[-1000,-500,1000,500]},"excluded_um":[],
  "radius_um":250,"tolerance_um":50,"machine_offset_um":[0,0]}})";

std::string change(std::string s, const std::string& from, const std::string& to) {
    return s.replace(s.find(from), from.size(), to);
}

kr::AssemblyVariantReport fitted(const kr::KiCadPcb& pcb, const std::string& variant = {}) {
    kr::AssemblyVariantOptions opt;
    opt.project_json = "{}";
    opt.variant = variant;
    return kr::audit_assembly_variant(pcb, opt);
}

kr::NozzlePickupFinding single(const std::string& row, const std::string& profiles = flat,
                                const std::string& board = unit, const std::string& spec = convention) {
    const auto pcb = kr::read_kicad_pcb(board);
    const auto report = kr::audit_nozzle_pickup(pcb, fitted(pcb), {header + row, spec}, profiles);
    REQUIRE(report.findings.size() == 1);
    const auto& f = report.findings.front();
    CHECK(report.status == f.status);
    if (f.margin_um) CHECK(f.status == (*f.margin_um < 0 ? "violated" : "verified"));
    else CHECK(f.status == "unassessed");
    return f;
}

}  // namespace

TEST_CASE("Nozzle contact includes the full diameter and the placement tolerance", "[nozzle-pickup]") {
    const auto f = single("\n" + centered);
    CHECK(f.row == 3);
    CHECK(f.reference == "U1");
    CHECK(f.package == "Lib:Flat");
    CHECK(f.object_id.find("U1") != std::string::npos);
    REQUIRE(f.pad_center_um);
    CHECK(f.pad_center_um->x == 0);
    CHECK(f.pad_center_um->y == 0);
    CHECK(f.margin_um == 200);  // 500 - (250 + 50)
    CHECK(single(centered, change(flat, "250", "450")).margin_um == 0);
    CHECK(single(centered, change(flat, "250", "451")).margin_um == -1);
    CHECK(single("U1,X,Flat,10.700,-5,0,top").margin_um == 0);
    CHECK(single("U1,X,Flat,10.701,-5,0,top").margin_um == -1);
    // The center is outside both edges. The corner is 500 um away.
    CHECK(single("U1,X,Flat,11.3,-5.9,0,top").margin_um == -800);
    // Item 200 accepts a 0.5 um difference at this precision. Contact must use it.
    const auto shifted = change(unit, "(at 10 5)", "(at 9.9995 5)");
    CHECK(single("U1,X,Flat,10.700,-5,0,top", flat, shifted).margin_um == -0.5);
}

TEST_CASE("An asymmetric connector needs the approved machine offset exactly once", "[nozzle-pickup]") {
    const std::string board = R"((kicad_pcb (version 20260101)
      (footprint "Lib:Plug" (layer "F.Cu") (at 10 5) (uuid "j")
        (property "Reference" "J1")
        (pad "1" smd rect (at 1 0) (size 1 1) (layers "F.Cu"))
        (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu")))))";
    const std::string profile = R"({"Lib:Plug":{
      "flat_um":{"rect":[1000,-600,2000,600]},"excluded_um":[],
      "radius_um":300,"tolerance_um":100,"machine_offset_um":[1500,0]}})";
    const std::string anchor = "J1,X,Plug,10,-5,0,top";
    const auto uncorrected = single(anchor, change(profile, "1500", "0"), board);
    REQUIRE(uncorrected.pad_center_um);
    CHECK(uncorrected.pad_center_um->x == 1500);
    CHECK(uncorrected.margin_um == -1400);  // Anchor is 1000 um outside.
    const auto approved = single(anchor, profile, board);
    REQUIRE(approved.pickup_um);
    CHECK(approved.pickup_um->x == 1500);
    CHECK(approved.margin_um == 100);  // 500 - 400
    const auto twice = single("J1,X,Plug,11.5,-5,0,top", profile, board);
    REQUIRE(twice.pickup_um);
    CHECK(twice.pickup_um->x == 3000);
    CHECK(twice.margin_um == -1400);
    CHECK(single(anchor, "{}", board).status == "unassessed");
}

TEST_CASE("A cap needs clearance from the hole and from the outer rim", "[nozzle-pickup]") {
    const auto board = change(unit, "Lib:Flat", "Lib:Cap");
    const std::string cap = R"({"Lib:Cap":{
      "flat_um":{"circle":[0,0,1500]},"excluded_um":[{"circle":[0,0,400]}],
      "radius_um":250,"tolerance_um":50,"machine_offset_um":[0,0]}})";
    const auto hole = single("U1,X,Cap,10,-5,0,top", cap, board);
    CHECK(hole.reason == "Excluded region 1");
    CHECK(hole.margin_um == -700);  // 0 - 400 - 300
    CHECK(single("U1,X,Cap,10.65,-5,0,top", cap, board).margin_um == -50);
    CHECK(single("U1,X,Cap,10.7,-5,0,top", cap, board).margin_um == 0);
    CHECK(single("U1,X,Cap,10.9,-5,0,top", cap, board).margin_um == 200);
    CHECK(single("U1,X,Cap,11.25,-5,0,top", cap, board).margin_um == -50);
}

TEST_CASE("Voids, tall features and non-flat regions exclude the complete nozzle disk", "[nozzle-pickup]") {
    const auto profile = change(flat, "[]", R"([{"circle":[-800,0,50]},
        {"rect":[180,240,400,350]},{"rect":[-200,-450,200,-350]}])");
    // A corner at (180,240) just touches the 300 um disk.
    CHECK(single(centered, profile).margin_um == 0);
    const auto tall = single("U1,X,Flat,10.03,-5.04,0,top", profile);
    CHECK(tall.reason == "Excluded region 2");
    CHECK(tall.margin_um == -50);  // sqrt(150^2 + 200^2) - 300
    const auto slope = single("U1,X,Flat,10,-4.9,0,top", profile);
    CHECK(slope.reason == "Excluded region 3");
    CHECK(slope.margin_um == -50);
    CHECK(single("U1,X,Flat,9.45,-5,0,top", profile).margin_um == -100);
    CHECK(single("U1,X,Flat,10.3,-5.3,0,top", profile).margin_um == -350);
}

TEST_CASE("Bottom pickup reverses the declared X convention and the local flip at 90 degrees", "[nozzle-pickup]") {
    const std::string board = R"((kicad_pcb (version 20260101)
      (setup (aux_axis_origin 3 4))
      (footprint "Lib:Back" (layer "B.Cu") (at 28.4 16.7 90) (uuid "b")
        (property "Reference" "J2")
        (pad "1" smd rect (at 0.4 -0.8) (size 1 1) (layers "B.Cu")))))";
    const std::string profile = R"({"Lib:Back":{
      "flat_um":{"rect":[0,400,800,1200]},"excluded_um":[],
      "radius_um":250,"tolerance_um":50,"machine_offset_um":[800,400]}})";
    const std::string spec = "in,back,drill,negate,all,include,include";
    const std::string row = "J2,X,Back,-1,-0.5,-270,bottom";
    // Board delta (-800,-400) becomes (400,-800) before the local Y flip.
    const auto back = single(row, profile, board, spec);
    REQUIRE(back.pickup_um);
    CHECK(back.pickup_um->x == 400);
    CHECK(back.pickup_um->y == 800);
    REQUIRE(back.pad_center_um);
    CHECK(back.pad_center_um->y == 800);
    CHECK(back.margin_um == 100);
    const auto opposite = change(profile, "800,400]", "-800,400]");
    const auto unsafe = single(row, opposite, board, spec);
    REQUIRE(unsafe.pickup_um);
    CHECK(unsafe.pickup_um->y == -800);
    CHECK(unsafe.margin_um == -1500);  // 1200 outside plus 300
    CHECK(single("J2,X,Back,1,-0.5,90,bottom", opposite, board, change(spec, "negate", "normal")).margin_um == 100);
    const auto no_offset = change(profile, "800,400]", "0,0]");
    CHECK(single("J2,X,Back,-0.98,-0.49,90,bottom", no_offset, board, spec).margin_um == -192);  // 508 - 400 - 300
    CHECK(single("J2,X,Back,-1.02,-0.49,90,bottom", no_offset, board, spec).margin_um == -1208);
}

TEST_CASE("The pickup frame follows an oblique footprint rotation", "[nozzle-pickup]") {
    const auto board = change(unit, "(at 10 5)", "(at 10 5 30)");
    const auto f = single("U1,X,Flat,10.6,-5,390,top", flat, board);
    REQUIRE(f.pickup_um);
    CHECK(std::abs(f.pickup_um->x - 300 * std::sqrt(3.0)) < 1e-9);
    CHECK(std::abs(f.pickup_um->y - 300) < 1e-9);
    REQUIRE(f.margin_um);
    CHECK(std::abs(*f.margin_um + 100) < 1e-9);
}

TEST_CASE("A pad center cannot replace missing or invalid pickup data", "[nozzle-pickup]") {
    for (const auto& profile : {
            std::string{}, std::string("{}"), std::string("[]"), change(flat, "Lib:Flat", "Other:Flat"),
            change(flat, "flat_um", "unknown"), change(flat, "rect", "polygon"),
            change(flat, "-1000", "1000"), change(flat, "1000", "1000.5"),
            change(flat, R"("excluded_um":[],)", ""), change(flat, "[]", "null"),
            change(flat, "[]", "[{}]"), change(flat, "[]", R"([{"circle":[0,0,0]}])"),
            change(flat, "[]", R"([{"circle":[0,0,100]},{"rect":[0,0,1]}])"),
            change(flat, R"("radius_um":250,)", ""), change(flat, "250", "0"),
            change(flat, "250", "100000001"), change(flat, R"("tolerance_um":50,)", ""),
            change(flat, ":50,", ":-1,"), change(flat, "[0,0]", "[0]"),
            change(flat, "[0,0]", "[0,false]"), change(flat, "machine_offset_um", "offset_um"),
            change(flat, "250", R"(250,"radius_um":300)")}) {
        CAPTURE(profile);
        const auto f = single(centered, profile);
        CHECK(f.row == 2);
        REQUIRE(f.pad_center_um);
        CHECK(f.pad_center_um->x == 0);
        CHECK_FALSE(f.margin_um);
        CHECK_FALSE(f.reason.empty());
    }
}

TEST_CASE("Pickup needs one valid position for the fitted package and board", "[nozzle-pickup]") {
    const auto omitted = single("");
    CHECK(omitted.row == 0);
    CHECK_FALSE(omitted.margin_um);
    CHECK(omitted.reason == "Missing position reference");
    const auto repeated = single(centered + centered);
    CHECK(repeated.row == 3);
    CHECK_FALSE(repeated.margin_um);
    for (const auto& row : {"U1,X,Other,10,-5,0,top", "U1,X,Flat,10,-5,0,bottom",
                            "U1,X,Flat,10,-5,90,top", "U1,X,Flat,nan,-5,0,top", "U1,X"}) {
        const auto f = single(row);
        CHECK(f.row == 2);
        CHECK_FALSE(f.margin_um);
    }
    auto pcb = kr::read_kicad_pcb(unit);
    auto assembly = fitted(pcb);
    const kr::PickAndPlaceOptions pos{header + centered, convention};
    const auto unknown = kr::audit_nozzle_pickup(pcb, assembly, {pos.csv, ""}, flat);
    CHECK(unknown.status == "unassessed");
    CHECK_FALSE(unknown.reason.empty());
    CHECK(kr::audit_nozzle_pickup(pcb, assembly, {header + "\"bad", convention}, flat).status == "unassessed");
    CHECK(kr::audit_nozzle_pickup(pcb, assembly, {header, change(convention, "all", "back")}, flat)
              .findings.empty());
    assembly.board_sha256.clear();
    CHECK(kr::audit_nozzle_pickup(pcb, assembly, pos, flat).status == "unassessed");
    assembly = fitted(pcb);
    const double invalid = std::numeric_limits<double>::quiet_NaN();
    pcb.footprints.front().pads.front().local_position_um.x = invalid;
    const auto no_center = kr::audit_nozzle_pickup(pcb, assembly, pos, flat);
    REQUIRE(no_center.findings.size() == 1);
    CHECK_FALSE(no_center.findings[0].pad_center_um);
    CHECK(no_center.findings[0].margin_um == 200);
    pcb.footprints.front().rotation_deg = invalid;
    CHECK(kr::audit_nozzle_pickup(pcb, assembly, pos, flat).status == "unassessed");
    pcb.footprints.clear();
    CHECK(kr::audit_nozzle_pickup(pcb, assembly, pos, flat).status == "unassessed");
}

TEST_CASE("The selected variant supplies the package and omits unfitted positions", "[nozzle-pickup]") {
    const auto pcb = kr::read_kicad_pcb(R"((kicad_pcb (version 20260101)
      (variants (variant (name "build")))
      (footprint "Lib:Base" (layer "F.Cu") (at 10 5) (uuid "z")
        (property "Reference" "U1")
        (variant (name "build") (field (name "Footprint") (value "Lib:Flat"))))
      (footprint "Lib:Skip" (layer "F.Cu") (at 12 5) (uuid "b")
        (property "Reference" "U2") (variant (name "build") (dnp yes)))
      (footprint "Lib:Other" (layer "F.Cu") (at 14 5) (uuid "a")
        (property "Reference" "U3"))
      (footprint "Lib:Manual" (layer "F.Cu") (at 16 5) (uuid "c")
        (property "Reference" "U4") (attr exclude_from_pos_files))))");
    auto assembly = fitted(pcb, "build");
    const kr::PickAndPlaceOptions pos{header + "U3,X,Other,14,-5,0,top\n" + centered, convention};
    const auto report = kr::audit_nozzle_pickup(pcb, assembly, pos, flat);
    REQUIRE(report.findings.size() == 2);
    CHECK(report.variant == "build");
    CHECK(report.status == "unassessed");
    CHECK(report.findings[0].reference == "U1");
    CHECK(report.findings[0].row == 3);
    CHECK_FALSE(report.findings[0].pad_center_um);
    CHECK(report.findings[0].margin_um == 200);
    CHECK(report.findings[1].reference == "U3");
    CHECK(report.findings[1].row == 2);
    CHECK(report.findings[1].reason == "Missing pickup profile");
    CHECK_FALSE(report.findings[1].margin_um);
    const auto json = kr::format_nozzle_pickup_json(report);
    kr::detail::JsonValue result;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(result, error));
    const auto& rows = result.obj_val.at("findings").arr_val;
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].obj_val.at("margin_um").int_val == 200);
    CHECK(rows[1].obj_val.at("margin_um").kind == kr::detail::JsonValue::Kind::Null);
    std::reverse(assembly.parts.begin(), assembly.parts.end());
    CHECK(kr::format_nozzle_pickup_json(kr::audit_nozzle_pickup(pcb, assembly, pos, flat)) == json);
    const auto failed = kr::audit_nozzle_pickup(pcb, assembly, pos, change(flat, "250", "500"));
    CHECK(failed.status == "violated");
    CHECK(failed.findings[0].margin_um == -50);
}

TEST_CASE("Nozzle contact leaves the board, positions and vertical access intact", "[nozzle-pickup]") {
    const auto pcb = kr::read_kicad_pcb(unit);
    const auto assembly = fitted(pcb);
    const kr::PickAndPlaceOptions pos{header + centered, convention};
    const std::string access = R"({"side":"front","parts":{"U1":{
      "outline_um":[9000,4500,11000,5500],"height_um":1000,"pickup_um":[10000,5000],
      "radius_um":250,"gap_um":50,"tip_um":1000}}})";
    const auto position = kr::audit_pick_and_place(pcb, assembly, pos);
    const auto tool = kr::audit_tool_access(assembly, access);
    REQUIRE(position.status == "verified");
    REQUIRE(tool.status == "clear");
    const auto hole = change(flat, "[]", R"([{"circle":[0,0,100]}])");
    const auto result = kr::audit_nozzle_pickup(pcb, assembly, pos, hole);
    CHECK(result.csv_sha256 == position.csv_sha256);
    CHECK(result.status == "violated");
    REQUIRE(result.findings.size() == 1);
    CHECK(result.findings.front().margin_um == -400);
    CHECK(kr::format_nozzle_pickup_json(result) ==
          kr::format_nozzle_pickup_json(kr::audit_nozzle_pickup(pcb, assembly, pos, hole)));
    CHECK(kr::format_pick_and_place_json(kr::audit_pick_and_place(pcb, assembly, pos)) ==
          kr::format_pick_and_place_json(position));
    CHECK(kr::format_tool_access_json(kr::audit_tool_access(assembly, access)) == kr::format_tool_access_json(tool));
    CHECK(pcb.serialize() == unit);
}
