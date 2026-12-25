// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 42 (PR 1 of 2): placement board I/O, part classification, legality validation,
// and lossless .kicad_pcb pose/rotation/side write-back.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/placement_io.hpp"

using Catch::Approx;
using namespace kr;

namespace {

std::string make_basic_board_pcb(const std::string& extra_body, bool with_outline = true,
                                 bool with_stackup = true) {
    std::string s =
        "# Leading comment preserved verbatim\n"
        "(kicad_pcb\n"
        "\t(version 20260101)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(general\n"
        "\t\t(thickness 1.6)\n"
        "\t)\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal)\n"
        "\t\t(2 \"B.Cu\" signal)\n"
        "\t\t(36 \"B.SilkS\" user)\n"
        "\t\t(37 \"F.SilkS\" user)\n"
        "\t\t(44 \"Edge.Cuts\" user)\n"
        "\t\t(46 \"B.CrtYd\" user)\n"
        "\t\t(47 \"F.CrtYd\" user)\n"
        "\t\t(48 \"B.Fab\" user)\n"
        "\t\t(49 \"F.Fab\" user)\n"
        "\t)\n";
    if (with_stackup) {
        s +=
            "\t(setup\n"
            "\t\t(stackup\n"
            "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
            "\t\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.51) (material \"FR4\") (epsilon_r 4.5))\n"
            "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.07))\n"
            "\t\t)\n"
            "\t)\n";
    }
    if (with_outline) {
        // 50mm x 30mm board: x in [0, 50], y in [0, 30] drawn out of order and reversed
        s +=
            "\t(gr_line (start 50 0) (end 50 30) (layer \"Edge.Cuts\") (uuid \"e-right\"))\n"
            "\t(gr_line (start 0 0) (end 50 0) (layer \"Edge.Cuts\") (uuid \"e-top\"))\n"
            "\t(gr_line (start 0 30) (end 0 0) (layer \"Edge.Cuts\") (uuid \"e-left\"))\n"
            "\t(gr_line (start 0 30) (end 50 30) (layer \"Edge.Cuts\") (uuid \"e-bottom\"))\n";
    }
    s += extra_body;
    s += ")\n";
    return s;
}

std::string make_smd_resistor(const std::string& ref, const std::string& uuid, double x_mm, double y_mm,
                              double angle_deg = 0.0, const std::string& layer = "F.Cu",
                              const std::string& lock_syntax = "",
                              const std::string& extra_children = "") {
    const bool back = (layer == "B.Cu");
    const std::string cy = back ? "B.CrtYd" : "F.CrtYd";
    const std::string silk = back ? "B.SilkS" : "F.SilkS";
    const std::string fab = back ? "B.Fab" : "F.Fab";
    const std::string mask = back ? "B.Mask" : "F.Mask";
    const std::string paste = back ? "B.Paste" : "F.Paste";
    const std::string mirror_just = back ? "\n\t\t\t\t(justify mirror)" : "";

    std::string s = "\t(footprint \"Resistor_SMD:R_0603_1608Metric\"\n";
    if (lock_syntax == "bare") s += "\t\tlocked\n";
    else if (!lock_syntax.empty()) s += "\t\t" + lock_syntax + "\n";
    s += "\t\t(layer \"" + layer + "\")\n";
    s += "\t\t(uuid \"" + uuid + "\")\n";
    if (angle_deg == 0.0) {
        s += "\t\t(at " + std::to_string(x_mm) + " " + std::to_string(y_mm) + ")\n";
    } else {
        s += "\t\t(at " + std::to_string(x_mm) + " " + std::to_string(y_mm) + " " + std::to_string(angle_deg) + ")\n";
    }
    s += "\t\t(property \"Reference\" \"" + ref + "\"\n"
         "\t\t\t(at 0 -1.5 " + std::to_string(angle_deg) + ")\n"
         "\t\t\t(layer \"" + silk + "\")\n"
         "\t\t\t(effects (font (size 1 1) (thickness 0.15))" + mirror_just + ")\n"
         "\t\t)\n";
    s += "\t\t(property \"Value\" \"10k\"\n"
         "\t\t\t(at 0 1.5 " + std::to_string(angle_deg) + ")\n"
         "\t\t\t(layer \"" + fab + "\")\n"
         "\t\t\t(effects (font (size 1 1) (thickness 0.15))" + mirror_just + ")\n"
         "\t\t)\n";
    s += "\t\t(property \"Datasheet\" \"https://example.com/r0603.pdf\"\n"
         "\t\t\t(at 0 0 " + std::to_string(angle_deg) + ")\n"
         "\t\t\t(layer \"" + fab + "\")\n"
         "\t\t\t(hide yes)\n"
         "\t\t\t(effects (font (size 1 1) (thickness 0.15))" + mirror_just + ")\n"
         "\t\t)\n";
    s += "\t\t(property \"MPN\" \"RC0603FR-0710KL\"\n"
         "\t\t\t(at 0 0 " + std::to_string(angle_deg) + ")\n"
         "\t\t\t(layer \"" + fab + "\")\n"
         "\t\t\t(hide yes)\n"
         "\t\t\t(effects (font (size 1 1) (thickness 0.15))" + mirror_just + ")\n"
         "\t\t)\n";
    s += extra_children;
    s += "\t\t(fp_rect (start -1.5 -0.8) (end 1.5 0.8) (layer \"" + cy + "\"))\n";
    s += "\t\t(pad \"1\" smd roundrect (at -0.8 0 " + std::to_string(angle_deg) +
         ") (size 0.8 0.9) (layers \"" + layer + "\" \"" + paste + "\" \"" + mask + "\") (net \"SIG_A\"))\n";
    s += "\t\t(pad \"2\" smd roundrect (at 0.8 0 " + std::to_string(angle_deg) +
         ") (size 0.8 0.9) (layers \"" + layer + "\" \"" + paste + "\" \"" + mask + "\") (net \"GND\"))\n";
    s += "\t)\n";
    return s;
}

}  // namespace

TEST_CASE("placement_io: enum string parsing and formatting", "[placement_io]") {
    CHECK(std::string(placement_mode_to_string(PlacementMode::Off)) == "off");
    CHECK(std::string(placement_mode_to_string(PlacementMode::Missing)) == "missing");
    CHECK(std::string(placement_mode_to_string(PlacementMode::All)) == "all");

    CHECK(parse_placement_mode("off") == PlacementMode::Off);
    CHECK(parse_placement_mode("missing") == PlacementMode::Missing);
    CHECK(parse_placement_mode("all") == PlacementMode::All);
    CHECK_FALSE(parse_placement_mode("OFF").has_value());
    CHECK_FALSE(parse_placement_mode("none").has_value());
    CHECK_FALSE(parse_placement_mode("").has_value());

    CHECK(std::string(placement_side_to_string(PlacementSide::Front)) == "front");
    CHECK(std::string(placement_side_to_string(PlacementSide::Back)) == "back");
    CHECK(parse_placement_side("front") == PlacementSide::Front);
    CHECK(parse_placement_side("back") == PlacementSide::Back);
    CHECK_FALSE(parse_placement_side("top").has_value());

    CHECK(std::string(placement_class_to_string(PlacementClass::OnBoard)) == "on_board");
    CHECK(std::string(placement_class_to_string(PlacementClass::OffBoard)) == "off_board");
    CHECK(std::string(placement_class_to_string(PlacementClass::LockedOnBoard)) == "locked_on_board");
    CHECK(std::string(placement_class_to_string(PlacementClass::LockedOffBoard)) == "locked_off_board");

    CHECK(std::string(placement_violation_kind_to_string(PlacementViolationKind::NoBoardOutline)) == "no_board_outline");
    CHECK(std::string(placement_violation_kind_to_string(PlacementViolationKind::OutsideBoardOutline)) == "outside_board_outline");
    CHECK(std::string(placement_violation_kind_to_string(PlacementViolationKind::FootprintKeepoutCollision)) == "footprint_keepout_collision");
    CHECK(std::string(placement_violation_kind_to_string(PlacementViolationKind::CourtyardOverlap)) == "courtyard_overlap");
}

TEST_CASE("placement_io: rich board extraction (outlines, cutouts, courtyards, fields, groups, keepouts, stackup)",
          "[placement_io]") {
    const std::string body =
        // Interior circular cutout at (25, 15) radius 3mm
        "\t(gr_circle (center 25 15) (end 28 15) (layer \"Edge.Cuts\") (uuid \"cut-circle\"))\n"
        // Interior rectangular cutout [35..40] x [20..25]
        "\t(gr_rect (start 35 20) (end 40 25) (layer \"Edge.Cuts\") (uuid \"cut-rect\"))\n"
        // Footprint R1 on Front with hierarchy + custom property
        + make_smd_resistor(
            "R1", "fp-uuid-r1", 10.0, 10.0, 90.0, "F.Cu", "",
            "\t\t(path \"/sheet-root/sheet-power/r1\")\n"
            "\t\t(sheetname \"/Power/\")\n"
            "\t\t(sheetfile \"power.kicad_sch\")\n"
            "\t\t(property \"ThermalPowerW\" \"0.25\" (at 0 0 90) (layer \"F.Fab\") (hide yes))\n")
        // KiCad 6/7 style footprint with fp_text, bare locked, fp_line courtyard, numeric net, Part Number alias
        + "\t(net 1 \"VCC\")\n"
          "\t(footprint \"Custom:LegacyPart\"\n"
          "\t\tlocked\n"
          "\t\t(layer \"B.Cu\")\n"
          "\t\t(tstamp \"fp-uuid-u2\")\n"
          "\t\t(at 15 20 180)\n"
          "\t\t(fp_text reference \"U2\" (at 0 -2) (layer \"B.SilkS\"))\n"
          "\t\t(fp_text value \"LM358\" (at 0 2) (layer \"B.Fab\"))\n"
          "\t\t(fp_text user \"U2_NOTE\" (at 0 0) (layer \"B.Fab\"))\n"
          "\t\t(property \"Part Number\" \"LM358DR\" (at 0 0) (layer \"B.Fab\"))\n"
          "\t\t(fp_line (start -2 -1) (end 2 -1) (layer \"B.CrtYd\"))\n"
          "\t\t(fp_line (start 2 -1) (end 2 1) (layer \"B.CrtYd\"))\n"
          "\t\t(fp_line (start 2 1) (end -2 1) (layer \"B.CrtYd\"))\n"
          "\t\t(fp_line (start -2 1) (end -2 -1) (layer \"B.CrtYd\"))\n"
          "\t\t(pad \"1\" smd custom (at -1 0 180) (size 0.5 0.5) (layers \"B.Cu\" \"B.Mask\") (net 1 \"VCC\")\n"
          "\t\t\t(primitives\n"
          "\t\t\t\t(gr_poly (pts (xy -0.3 -0.3) (xy 0.3 -0.3) (xy 0.3 0.3) (xy -0.3 0.3)))\n"
          "\t\t\t\t(gr_rect (start -0.2 -0.2) (end 0.2 0.2))\n"
          "\t\t\t\t(gr_circle (center 0 0) (end 0.2 0))\n"
          "\t\t\t\t(gr_line (start -0.2 0) (end 0.2 0) (width 0.1))\n"
          "\t\t\t)\n"
          "\t\t)\n"
          "\t)\n"
          // Group referencing R1 and U2
          "\t(group \"PowerStage\"\n"
          "\t\t(uuid \"grp-uuid-1\")\n"
          "\t\t(locked yes)\n"
          "\t\t(members \"fp-uuid-r1\" \"fp-uuid-u2\")\n"
          "\t)\n"
          // Footprint-forbid rule area on F.Cu
          "\t(zone\n"
          "\t\t(net 0)\n"
          "\t\t(net_name \"\")\n"
          "\t\t(layer \"F.Cu\")\n"
          "\t\t(uuid \"ko-fp-only\")\n"
          "\t\t(name \"AntennaKeepout\")\n"
          "\t\t(keepout\n"
          "\t\t\t(tracks allowed)\n"
          "\t\t\t(vias allowed)\n"
          "\t\t\t(pads allowed)\n"
          "\t\t\t(copperpour allowed)\n"
          "\t\t\t(footprints not_allowed)\n"
          "\t\t)\n"
          "\t\t(polygon (pts (xy 40 2) (xy 48 2) (xy 48 10) (xy 40 10)))\n"
          "\t)\n"
          // Routing-only keepout on *.Cu (footprints allowed!)
          "\t(zone\n"
          "\t\t(net 0)\n"
          "\t\t(net_name \"\")\n"
          "\t\t(layers \"*.Cu\")\n"
          "\t\t(uuid \"ko-route-only\")\n"
          "\t\t(name \"NoTracksZone\")\n"
          "\t\t(keepout\n"
          "\t\t\t(tracks not_allowed)\n"
          "\t\t\t(vias not_allowed)\n"
          "\t\t\t(pads not_allowed)\n"
          "\t\t\t(copperpour not_allowed)\n"
          "\t\t\t(footprints allowed)\n"
          "\t\t)\n"
          "\t\t(placement (enabled yes) (sheetname \"/Power/\"))\n"
          "\t\t(polygon (pts (xy 2 2) (xy 14 2) (xy 14 14) (xy 2 14)))\n"
          "\t)\n"
          // Plain copper pour zone (must NOT appear in PlacementBoard::keepouts)
          "\t(zone\n"
          "\t\t(net 1)\n"
          "\t\t(net_name \"VCC\")\n"
          "\t\t(layer \"B.Cu\")\n"
          "\t\t(uuid \"pour-vcc\")\n"
          "\t\t(polygon (pts (xy 1 1) (xy 49 1) (xy 49 29) (xy 1 29)))\n"
          "\t)\n";

    const PlacementBoard board = extract_placement_board_from_text(make_basic_board_pcb(body));
    REQUIRE(board.has_outline());
    CHECK(board.outlines.size() == 1);
    CHECK(board.cutouts.size() == 2);

    const Box ob = board.outline_bbox();
    CHECK(ob.x0 == Approx(0.0));
    CHECK(ob.y0 == Approx(0.0));
    CHECK(ob.x1 == Approx(50000.0));
    CHECK(ob.y1 == Approx(30000.0));

    CHECK(board.inside_outline({10000.0, 10000.0}));
    CHECK_FALSE(board.inside_outline({60000.0, 10000.0}));
    CHECK_FALSE(board.inside_outline({25000.0, 15000.0}));  // inside circular cutout
    CHECK_FALSE(board.inside_outline({37500.0, 22500.0}));  // inside rectangular cutout

    // Copper thicknesses from KiCadStackup
    REQUIRE(board.copper_thicknesses.size() == 2);
    REQUIRE(board.copper_thickness_um("F.Cu").has_value());
    CHECK(*board.copper_thickness_um("F.Cu") == Approx(35.0));
    REQUIRE(board.copper_thickness_um("B.Cu").has_value());
    CHECK(*board.copper_thickness_um("B.Cu") == Approx(70.0));
    CHECK_FALSE(board.copper_thickness_um("In1.Cu").has_value());

    // Parts
    REQUIRE(board.parts.size() == 2);
    const PlacementPart* r1 = board.find_part("R1");
    REQUIRE(r1 != nullptr);
    CHECK(board.find_part_by_uuid("fp-uuid-r1") == r1);
    CHECK(board.find_part("NONEXISTENT") == nullptr);
    CHECK(board.find_part_by_uuid("") == nullptr);
    CHECK(r1->side == PlacementSide::Front);
    CHECK_FALSE(r1->locked);
    CHECK(r1->angle_deg == Approx(90.0));
    CHECK(r1->datasheet == "https://example.com/r0603.pdf");
    CHECK(r1->mpn == "RC0603FR-0710KL");
    CHECK(r1->sheet_path == "/sheet-root/sheet-power/r1");
    CHECK(r1->sheetname == "/Power/");
    CHECK(r1->sheetfile == "power.kicad_sch");
    CHECK(r1->fields.at("ThermalPowerW") == "0.25");
    CHECK(r1->group_ids == std::vector<std::string>{"grp-uuid-1"});
    CHECK(r1->group_names == std::vector<std::string>{"PowerStage"});
    REQUIRE_FALSE(r1->front_courtyard.empty());
    CHECK(r1->back_courtyard.empty());
    // R1 rotated 90 deg: local [-1.5..1.5] x [-0.8..0.8] becomes world [10-0.8..10+0.8] x [10-1.5..10+1.5]
    CHECK(r1->front_courtyard.bbox_um.x0 == Approx(9200.0));
    CHECK(r1->front_courtyard.bbox_um.x1 == Approx(10800.0));
    CHECK(r1->front_courtyard.bbox_um.y0 == Approx(8500.0));
    CHECK(r1->front_courtyard.bbox_um.y1 == Approx(11500.0));

    const PlacementPart* u2 = board.find_part("U2");
    REQUIRE(u2 != nullptr);
    CHECK(u2->side == PlacementSide::Back);
    CHECK(u2->locked);
    CHECK(u2->value == "LM358");
    CHECK(u2->mpn == "LM358DR");
    CHECK(u2->fields.at("user") == "U2_NOTE");
    REQUIRE_FALSE(u2->back_courtyard.empty());
    CHECK(u2->front_courtyard.empty());
    REQUIRE(u2->pads.size() == 1);
    CHECK(u2->pads[0].net_name == "VCC");
    CHECK(u2->pads[0].copper_shapes_world.size() >= 4);  // custom primitives + anchor

    // Groups
    REQUIRE(board.groups.size() == 1);
    CHECK(board.groups[0].name == "PowerStage");
    CHECK(board.groups[0].locked);
    CHECK(board.groups[0].member_refs == std::vector<std::string>{"R1", "U2"});

    // Keepouts (distinct from routing-only keepouts and plain copper pours)
    REQUIRE(board.keepouts.size() == 2);
    CHECK(board.keepouts[0].name == "AntennaKeepout");
    CHECK(board.keepouts[0].forbid_footprints);
    CHECK_FALSE(board.keepouts[0].forbid_tracks);
    CHECK(board.keepouts[0].applies_to_side(PlacementSide::Front));
    CHECK_FALSE(board.keepouts[0].applies_to_side(PlacementSide::Back));

    CHECK(board.keepouts[1].name == "NoTracksZone");
    CHECK_FALSE(board.keepouts[1].forbid_footprints);
    CHECK(board.keepouts[1].forbid_tracks);
    CHECK(board.keepouts[1].forbid_vias);
    CHECK(board.keepouts[1].forbid_pads);
    CHECK(board.keepouts[1].forbid_copperpour);
    CHECK(board.keepouts[1].is_placement_rule_area);
    CHECK(board.keepouts[1].placement_sheetname == "/Power/");
    CHECK(board.keepouts[1].applies_to_side(PlacementSide::Front));
    CHECK(board.keepouts[1].applies_to_side(PlacementSide::Back));
}

TEST_CASE("placement_io: Edge.Cuts arcs, polygons, circles, and unclosed segment warning", "[placement_io]") {
    // Rounded-corner board using gr_line + gr_arc (3-point) + gr_poly + legacy arc + unclosed stray line
    const std::string rounded =
        "(kicad_pcb\n"
        "\t(version 20260101)\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
        "\t(gr_line (start 2 0) (end 18 0) (layer \"Edge.Cuts\"))\n"
        "\t(gr_arc (start 18 0) (mid 19.414214 0.585786) (end 20 2) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 20 2) (end 20 10) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 20 10) (end 0 10) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 0 10) (end 0 2) (layer \"Edge.Cuts\"))\n"
        "\t(gr_arc (start 0 2) (mid 0.585786 0.585786) (end 2 0) (layer \"Edge.Cuts\"))\n"
        // Stray unclosed edge segment triggers warning
        "\t(gr_line (start 100 100) (end 110 100) (layer \"Edge.Cuts\"))\n"
        ")\n";
    const PlacementBoard b1 = extract_placement_board_from_text(rounded);
    REQUIRE(b1.has_outline());
    CHECK(b1.outlines.size() == 1);
    CHECK(b1.inside_outline({10000.0, 5000.0}));
    CHECK_FALSE(b1.inside_outline({19900.0, 100.0}));  // outside rounded corner!
    CHECK_FALSE(b1.warnings.empty());

    // Circular board outline with gr_poly cutout and legacy gr_arc footprint courtyard
    const std::string circular =
        "(kicad_pcb\n"
        "\t(version 20260101)\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user) (47 \"F.CrtYd\" user))\n"
        "\t(gr_circle (center 20 20) (end 40 20) (layer \"Edge.Cuts\"))\n"
        "\t(gr_poly (pts (xy 18 18) (xy 22 18) (xy 22 22) (xy 18 22)) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"Test:CornerBrackets\"\n"
        "\t\t(layer \"F.Cu\") (uuid \"cb-1\") (at 10 20)\n"
        "\t\t(property \"Reference\" \"H1\")\n"
        "\t\t(fp_line (start -1 -1) (end 0 -1) (layer \"F.CrtYd\"))\n"
        "\t\t(fp_line (start 1 1) (end 0 1) (layer \"F.CrtYd\"))\n"
        "\t\t(fp_arc (start 0 0) (end 0.5 0) (angle 90) (layer \"F.CrtYd\"))\n"
        "\t)\n"
        ")\n";
    const PlacementBoard b2 = extract_placement_board_from_text(circular);
    REQUIRE(b2.has_outline());
    CHECK(b2.outlines.size() == 1);
    CHECK(b2.cutouts.size() == 1);
    CHECK(b2.inside_outline({10000.0, 20000.0}));
    CHECK_FALSE(b2.inside_outline({20000.0, 20000.0}));  // in center cutout
    CHECK_FALSE(b2.inside_outline({2000.0, 2000.0}));    // outside circle
    REQUIRE(b2.parts.size() == 1);
    CHECK_FALSE(b2.parts[0].front_courtyard.empty());  // fallback bbox shape synthesized
}

TEST_CASE("placement_io: part classification (Decision 35 + Item 36 semantics)", "[placement_io]") {
    const std::string body =
        // Interior cutout at [20..26] x [12..18]
        "\t(gr_rect (start 20 12) (end 26 18) (layer \"Edge.Cuts\"))\n"
        // 1. OnBoard: every pad inside
        + make_smd_resistor("R_IN", "u-r-in", 10.0, 10.0)
        // 2. OffBoard: wholly outside
        + make_smd_resistor("R_OUT", "u-r-out", 60.0, 10.0)
        // 3. OffBoard: pad crossing right edge (x=50, pad 2 at x=50.4..51.2)
        + make_smd_resistor("R_EDGE", "u-r-edge", 49.4, 10.0)
        // 4. OffBoard: pad inside cutout [20..26]x[12..18]
        + make_smd_resistor("R_CUT", "u-r-cut", 23.0, 15.0)
        // 5. OnBoard (Decision 35 overhanging connector): body/courtyard extends to x=56,
        //    but ALL copper pads sit inside x <= 48.5!
        + "\t(footprint \"Conn:USB_Overhang\"\n"
          "\t\t(layer \"F.Cu\") (uuid \"u-conn\") (at 48 25)\n"
          "\t\t(property \"Reference\" \"J_OVER\")\n"
          "\t\t(fp_rect (start -2 -3) (end 8 3) (layer \"F.CrtYd\"))\n"
          "\t\t(pad \"1\" smd rect (at -1 -1) (size 1 0.6) (layers \"F.Cu\" \"F.Mask\") (net \"D+\"))\n"
          "\t\t(pad \"2\" smd rect (at -1 1) (size 1 0.6) (layers \"F.Cu\" \"F.Mask\") (net \"D-\"))\n"
          "\t)\n"
        // 6. Zero-pad footprint WITH courtyard: inside vs overhanging
        + "\t(footprint \"Fiducial:LogoIn\"\n"
          "\t\t(layer \"F.Cu\") (uuid \"u-logo-in\") (at 10 25)\n"
          "\t\t(property \"Reference\" \"LOGO_IN\")\n"
          "\t\t(fp_circle (center 0 0) (end 1 0) (layer \"F.CrtYd\"))\n"
          "\t)\n"
        + "\t(footprint \"Fiducial:LogoOut\"\n"
          "\t\t(layer \"F.Cu\") (uuid \"u-logo-out\") (at 49.5 5)\n"
          "\t\t(property \"Reference\" \"LOGO_OUT\")\n"
          "\t\t(fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))\n"
          "\t)\n"
        // 7. Zero-pad footprint WITHOUT courtyard: classified by anchor
        + "\t(footprint \"MountingHole:AnchorIn\"\n"
          "\t\t(layer \"F.Cu\") (uuid \"u-anc-in\") (at 5 5)\n"
          "\t\t(property \"Reference\" \"H_IN\")\n"
          "\t)\n"
        + "\t(footprint \"MountingHole:AnchorOut\"\n"
          "\t\t(layer \"F.Cu\") (uuid \"u-anc-out\") (at -2 5)\n"
          "\t\t(property \"Reference\" \"H_OUT\")\n"
          "\t)\n"
        // 8. NPTH-only footprint inside vs outside
        + "\t(footprint \"MountingHole:NPTH_Out\"\n"
          "\t\t(layer \"F.Cu\") (uuid \"u-npth-out\") (at 55 25)\n"
          "\t\t(property \"Reference\" \"H_NPTH_OUT\")\n"
          "\t\t(pad \"\" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers \"*.Cu\" \"*.Mask\"))\n"
          "\t)\n"
        // 9. Locked part on-board ((locked yes)) and locked part off-board ((locked))
        + make_smd_resistor("R_LOCK_IN", "u-lock-in", 15.0, 5.0, 0.0, "F.Cu", "(locked yes)")
        + make_smd_resistor("R_LOCK_OUT", "u-lock-out", 70.0, 5.0, 0.0, "F.Cu", "(locked)");

    const PlacementBoard board = extract_placement_board_from_text(make_basic_board_pcb(body));

    auto find_cls = [](const PlacementClassificationReport& rep, const std::string& ref)
        -> const PlacementPartClassification* {
        for (const auto& p : rep.parts) {
            if (p.reference == ref) return &p;
        }
        return nullptr;
    };

    SECTION("PlacementMode::Missing") {
        const auto rep = classify_placement_parts(board, PlacementMode::Missing);
        REQUIRE(rep.ok);
        CHECK(rep.error_code.empty());
        CHECK(rep.total_parts == 12);
        CHECK(rep.on_board_count == 4);          // R_IN, J_OVER, LOGO_IN, H_IN
        CHECK(rep.off_board_count == 6);         // R_OUT, R_EDGE, R_CUT, LOGO_OUT, H_OUT, H_NPTH_OUT
        CHECK(rep.locked_on_board_count == 1);   // R_LOCK_IN
        CHECK(rep.locked_off_board_count == 1);  // R_LOCK_OUT
        CHECK(rep.movable_count == 6);
        CHECK(rep.locked_off_board_refs == std::vector<std::string>{"R_LOCK_OUT"});

        REQUIRE(find_cls(rep, "R_IN")->classification == PlacementClass::OnBoard);
        CHECK_FALSE(find_cls(rep, "R_IN")->movable);

        // Overhanging connector MUST be OnBoard!
        REQUIRE(find_cls(rep, "J_OVER")->classification == PlacementClass::OnBoard);
        CHECK_FALSE(find_cls(rep, "J_OVER")->movable);

        REQUIRE(find_cls(rep, "R_OUT")->classification == PlacementClass::OffBoard);
        CHECK(find_cls(rep, "R_OUT")->movable);
        CHECK(find_cls(rep, "R_OUT")->off_board_pad_count == 2);

        REQUIRE(find_cls(rep, "R_EDGE")->classification == PlacementClass::OffBoard);
        CHECK(find_cls(rep, "R_EDGE")->reason.find("across the board outline") != std::string::npos);

        REQUIRE(find_cls(rep, "R_CUT")->classification == PlacementClass::OffBoard);
        CHECK(find_cls(rep, "R_CUT")->reason.find("cut-out") != std::string::npos);

        REQUIRE(find_cls(rep, "LOGO_IN")->classification == PlacementClass::OnBoard);
        REQUIRE(find_cls(rep, "LOGO_OUT")->classification == PlacementClass::OffBoard);
        REQUIRE(find_cls(rep, "H_IN")->classification == PlacementClass::OnBoard);
        REQUIRE(find_cls(rep, "H_OUT")->classification == PlacementClass::OffBoard);
        REQUIRE(find_cls(rep, "H_NPTH_OUT")->classification == PlacementClass::OffBoard);

        REQUIRE(find_cls(rep, "R_LOCK_IN")->classification == PlacementClass::LockedOnBoard);
        CHECK_FALSE(find_cls(rep, "R_LOCK_IN")->movable);
        REQUIRE(find_cls(rep, "R_LOCK_OUT")->classification == PlacementClass::LockedOffBoard);
        CHECK_FALSE(find_cls(rep, "R_LOCK_OUT")->movable);

        // Deterministic JSON serialization
        const std::string json1 = rep.to_json();
        const std::string json2 = rep.to_json();
        CHECK(json1 == json2);
        CHECK(json1.find("\"mode\":\"missing\"") != std::string::npos);
        CHECK(json1.find("\"locked_off_board_refs\":[\"R_LOCK_OUT\"]") != std::string::npos);
        CHECK(json1.find("\"off_board\":6") != std::string::npos);
    }

    SECTION("PlacementMode::All") {
        const auto rep = classify_placement_parts(board, PlacementMode::All);
        REQUIRE(rep.ok);
        CHECK(rep.movable_count == 10);  // all 10 unlocked parts, NEVER the 2 locked ones
        CHECK(find_cls(rep, "R_IN")->movable);
        CHECK(find_cls(rep, "J_OVER")->movable);
        CHECK(find_cls(rep, "R_OUT")->movable);
        CHECK_FALSE(find_cls(rep, "R_LOCK_IN")->movable);
        CHECK_FALSE(find_cls(rep, "R_LOCK_OUT")->movable);
    }

    SECTION("PlacementMode::Off") {
        const auto rep = classify_placement_parts(board, PlacementMode::Off);
        REQUIRE(rep.ok);
        CHECK(rep.movable_count == 0);
        for (const auto& p : rep.parts) {
            CHECK_FALSE(p.movable);
        }
    }
}

TEST_CASE("placement_io: no-outline refusal under Missing and All, allowed under Off", "[placement_io]") {
    const std::string no_outline_pcb = make_basic_board_pcb(
        make_smd_resistor("R1", "u-r1", 10.0, 10.0) +
            make_smd_resistor("R2", "u-r2", 80.0, 10.0, 0.0, "F.Cu", "(locked yes)"),
        /*with_outline=*/false);
    const PlacementBoard board = extract_placement_board_from_text(no_outline_pcb);
    REQUIRE_FALSE(board.has_outline());

    const auto rep_missing = classify_placement_parts(board, PlacementMode::Missing);
    CHECK_FALSE(rep_missing.ok);
    CHECK(rep_missing.error_code == "no_board_outline");
    CHECK_FALSE(rep_missing.error_message.empty());
    CHECK(rep_missing.to_json().find("\"error_code\":\"no_board_outline\"") != std::string::npos);

    const auto rep_all = classify_placement_parts(board, PlacementMode::All);
    CHECK_FALSE(rep_all.ok);
    CHECK(rep_all.error_code == "no_board_outline");

    const auto rep_off = classify_placement_parts(board, PlacementMode::Off);
    CHECK(rep_off.ok);
    CHECK(rep_off.error_code.empty());
    CHECK(rep_off.on_board_count == 1);
    CHECK(rep_off.locked_on_board_count == 1);
    CHECK(rep_off.movable_count == 0);

    const auto leg = check_placement_legality(board);
    CHECK_FALSE(leg.legal);
    REQUIRE(leg.violations.size() == 1);
    CHECK(leg.violations[0].kind == PlacementViolationKind::NoBoardOutline);
    CHECK(leg.to_json().find("\"no_board_outline\"") != std::string::npos);
}

TEST_CASE("placement_io: placement legality (outline, footprint keepouts, same-side courtyard overlaps)",
          "[placement_io]") {
    // Clean legal board: adjacent touching courtyards + front/back overlap + routing-only keepout
    const std::string legal_body =
        // R1 at (10,10) courtyard [8.5..11.5] x [9.2..10.8]
        make_smd_resistor("R1", "u-r1", 10.0, 10.0, 0.0, "F.Cu") +
        // R2 at (13,10) courtyard [11.5..14.5] x [9.2..10.8] -> exact boundary touch at x=11.5 (LEGAL)
        make_smd_resistor("R2", "u-r2", 13.0, 10.0, 0.0, "F.Cu") +
        // R3 on Back at (10,10) -> same XY as R1, opposite side (LEGAL)
        make_smd_resistor("R3", "u-r3", 10.0, 10.0, 0.0, "B.Cu") +
        // Routing-only keepout covering (10,10) with footprints allowed (LEGAL)
        "\t(zone (net 0) (layers \"F.Cu\" \"B.Cu\") (uuid \"ko-route\") (name \"RouteOnly\")\n"
        "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))\n"
        "\t\t(polygon (pts (xy 5 5) (xy 18 5) (xy 18 15) (xy 5 15)))\n"
        "\t)\n"
        // Footprint-forbid keepout on B.Cu only at (30,10), while R4 is on F.Cu at (30,10) (LEGAL)
        + make_smd_resistor("R4", "u-r4", 30.0, 10.0, 0.0, "F.Cu") +
        "\t(zone (net 0) (layer \"B.Cu\") (uuid \"ko-back-only\") (name \"BackKeepout\")\n"
        "\t\t(keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints not_allowed))\n"
        "\t\t(polygon (pts (xy 27 7) (xy 33 7) (xy 33 13) (xy 27 13)))\n"
        "\t)\n";

    const PlacementBoard legal_board = extract_placement_board_from_text(make_basic_board_pcb(legal_body));
    const auto legal_rep = check_placement_legality(legal_board);
    CHECK(legal_rep.legal);
    CHECK(legal_rep.violations.empty());

    // Illegal board: off-board part, footprint keepout collision (courtyard, pad-only, anchor-only),
    // and same-side courtyard overlaps (front rect-rect + back circle-rect + crossed "+").
    const std::string illegal_body =
        make_smd_resistor("R_OFF", "u-off", 60.0, 10.0) +
        // Overlapping front courtyards: R_A at (10,10) and R_B at (11,10)
        make_smd_resistor("R_A", "u-ra", 10.0, 10.0) +
        make_smd_resistor("R_B", "u-rb", 11.0, 10.0) +
        // Crossed "+" front courtyards (0 deg and 90 deg at same center (20, 20))
        make_smd_resistor("R_X1", "u-rx1", 20.0, 20.0, 0.0) +
        make_smd_resistor("R_X2", "u-rx2", 20.0, 20.0, 90.0) +
        // Back-side circle vs rect courtyard overlap
        "\t(footprint \"T:CircBack\" (layer \"B.Cu\") (uuid \"u-cb\") (at 30 20)\n"
        "\t\t(property \"Reference\" \"C_BACK\")\n"
        "\t\t(fp_circle (center 0 0) (end 1.5 0) (layer \"B.CrtYd\"))\n"
        "\t\t(pad \"1\" smd circle (at 0 0) (size 0.5 0.5) (layers \"B.Cu\"))\n"
        "\t)\n"
        + make_smd_resistor("R_BACK", "u-rback", 31.0, 20.0, 0.0, "B.Cu") +
        // Footprint-forbid keepout hitting R_KO (courtyard), P_KO (pad-only), and H_KO (anchor-only)
        "\t(zone (net 0) (layer \"F.Cu\") (uuid \"ko-fp\") (name \"NoParts\")\n"
        "\t\t(keepout (footprints not_allowed))\n"
        "\t\t(polygon (pts (xy 35 2) (xy 48 2) (xy 48 15) (xy 35 15)))\n"
        "\t)\n"
        + make_smd_resistor("R_KO", "u-rko", 38.0, 6.0) +
        "\t(footprint \"T:PadOnly\" (layer \"F.Cu\") (uuid \"u-pko\") (at 42 6)\n"
        "\t\t(property \"Reference\" \"P_KO\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\"))\n"
        "\t)\n"
        "\t(footprint \"T:AnchorOnly\" (layer \"F.Cu\") (uuid \"u-hko\") (at 45 10)\n"
        "\t\t(property \"Reference\" \"H_KO\")\n"
        "\t)\n";

    const PlacementBoard illegal_board = extract_placement_board_from_text(make_basic_board_pcb(illegal_body));
    const auto illegal_rep = check_placement_legality(illegal_board);
    CHECK_FALSE(illegal_rep.legal);

    auto count_kind = [&](PlacementViolationKind k) {
        std::size_t n = 0;
        for (const auto& v : illegal_rep.violations) {
            if (v.kind == k) ++n;
        }
        return n;
    };
    CHECK(count_kind(PlacementViolationKind::OutsideBoardOutline) == 1);
    CHECK(count_kind(PlacementViolationKind::FootprintKeepoutCollision) == 3);
    CHECK(count_kind(PlacementViolationKind::CourtyardOverlap) == 3);

    const std::string leg_json = illegal_rep.to_json();
    CHECK(leg_json.find("\"legal\":false") != std::string::npos);
    CHECK(leg_json.find("\"courtyard_overlap\"") != std::string::npos);
    CHECK(leg_json.find("\"footprint_keepout_collision\"") != std::string::npos);
}

TEST_CASE("placement_io: lossless write-back no-op, atomic preflight, pose/rotation, and side flip",
          "[placement_io]") {
    const std::string body =
        // Unknown future KiCad element and comments MUST survive byte-for-byte
        "\t# Mid-file user comment\n"
        "\t(future_kicad_feature \"preserve_me\" (param 42) (nested \"a\\nb\"))\n"
        "\t(footprint \"Test:AsymIC\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"uuid-ic1\")\n"
        "\t\t(at 10 12 90 unlocked)\n"
        "\t\t(path \"/root/sub/ic1\")\n"
        "\t\t(sheetname \"/Analog/\")\n"
        "\t\t(sheetfile \"analog.kicad_sch\")\n"
        "\t\t(property \"Reference\" \"U1\"\n"
        "\t\t\t(at 1 -2 90)\n"
        "\t\t\t(layer \"F.SilkS\")\n"
        "\t\t\t(effects (font (size 1 1) (thickness 0.15)) (justify left))\n"
        "\t\t)\n"
        "\t\t(property \"Value\" \"OPAMP\"\n"
        "\t\t\t(at 0 2.5 90)\n"
        "\t\t\t(layer \"F.Fab\")\n"
        "\t\t\t(effects (font (size 1 1) (thickness 0.15)))\n"
        "\t\t)\n"
        "\t\t(fp_line (start -2 1.5) (end 2 1.5) (layer \"F.SilkS\"))\n"
        "\t\t(fp_rect (start -2.5 -2) (end 2.5 2) (layer \"F.CrtYd\"))\n"
        "\t\t(fp_poly (pts (xy -1 -1) (xy 1 -1) (xy 0 2)) (layer \"F.Fab\"))\n"
        "\t\t(fp_circle (center 0 1) (end 0.5 1) (layer \"F.Fab\"))\n"
        "\t\t(fp_arc (start -1 2) (mid 0 2.5) (end 1 2) (layer \"F.SilkS\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 -1.5 90) (size 1.2 0.6) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net \"IN_P\"))\n"
        "\t\t(pad \"2\" smd rect (at 2 -1 180) (size 1.2 0.6) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net \"IN_N\"))\n"
        "\t\t(pad \"3\" thru_hole oval (at 0 2 90) (size 1.6 1.6) (drill 0.8 (offset 0 0.1)) (layers \"*.Cu\" \"*.Mask\") (net \"GND\"))\n"
        "\t)\n"
        + make_smd_resistor("R_OFF", "uuid-roff", 65.0, 10.0)
        + make_smd_resistor("R_LOCK", "uuid-rlock", 25.0, 15.0, 0.0, "F.Cu", "(locked yes)")
        // Duplicate reference footprints to test ambiguity detection + uuid disambiguation
        + make_smd_resistor("DUP", "uuid-dup-1", 30.0, 20.0)
        + make_smd_resistor("DUP", "uuid-dup-2", 38.0, 20.0)
        + "\t(group \"AnalogBlock\" (uuid \"grp-analog\") (members \"uuid-ic1\" \"uuid-rlock\"))\n";

    const std::string pcb_text = make_basic_board_pcb(body);

    SECTION("empty moves -> 100% byte-identical") {
        const auto res = apply_placement_moves_to_pcb_text(pcb_text, {});
        REQUIRE(res.ok);
        CHECK(res.applied_moves == 0);
        CHECK(res.noop_moves == 0);
        CHECK(res.pcb_text == pcb_text);
    }

    SECTION("no-op move matching current pose -> 100% byte-identical") {
        PlacementMove noop{"U1", "uuid-ic1", 10000.0, 12000.0, 90.0, PlacementSide::Front};
        const auto res = apply_placement_moves_to_pcb_text(pcb_text, {noop});
        REQUIRE(res.ok);
        CHECK(res.applied_moves == 0);
        CHECK(res.noop_moves == 1);
        CHECK(res.pcb_text == pcb_text);
    }

    SECTION("atomic preflight refuses invalid moves with zero partial output") {
        // Locked footprint
        auto r1 = apply_placement_moves_to_pcb_text(
            pcb_text, {{"R_LOCK", "", 26000.0, 15000.0, 0.0, PlacementSide::Front}});
        CHECK_FALSE(r1.ok);
        CHECK(r1.pcb_text.empty());
        REQUIRE_FALSE(r1.errors.empty());

        // Unknown ref & unknown uuid & mismatch & empty
        auto r2 = apply_placement_moves_to_pcb_text(
            pcb_text, {
                          {"NO_SUCH_REF", "", 10000.0, 10000.0, 0.0, PlacementSide::Front},
                          {"", "no-such-uuid", 10000.0, 10000.0, 0.0, PlacementSide::Front},
                          {"WRONG_REF", "uuid-ic1", 10000.0, 10000.0, 0.0, PlacementSide::Front},
                          {"", "", 10000.0, 10000.0, 0.0, PlacementSide::Front},
                      });
        CHECK_FALSE(r2.ok);
        CHECK(r2.pcb_text.empty());
        CHECK(r2.errors.size() == 4);

        // Duplicate target (one by ref, one by uuid) alongside a valid move -> atomic abort
        auto r3 = apply_placement_moves_to_pcb_text(
            pcb_text, {
                          {"R_OFF", "", 20000.0, 10000.0, 0.0, PlacementSide::Front},
                          {"U1", "", 15000.0, 12000.0, 90.0, PlacementSide::Front},
                          {"", "uuid-ic1", 16000.0, 12000.0, 90.0, PlacementSide::Front},
                      });
        CHECK_FALSE(r3.ok);
        CHECK(r3.pcb_text.empty());

        // Ambiguous duplicate ref without uuid
        auto r4 = apply_placement_moves_to_pcb_text(
            pcb_text, {{"DUP", "", 31000.0, 20000.0, 0.0, PlacementSide::Front}});
        CHECK_FALSE(r4.ok);
        CHECK(r4.pcb_text.empty());

        // Non-finite coordinates / angles
        auto r5 = apply_placement_moves_to_pcb_text(
            pcb_text, {
                          {"R_OFF", "", std::numeric_limits<double>::quiet_NaN(), 10000.0, 0.0, PlacementSide::Front},
                          {"U1", "", 10000.0, std::numeric_limits<double>::infinity(), 0.0, PlacementSide::Front},
                      });
        CHECK_FALSE(r5.ok);
        CHECK(r5.pcb_text.empty());
        CHECK(r5.errors.size() == 2);

        // Malformed .kicad_pcb input
        auto r6 = apply_placement_moves_to_pcb_text("(not_closed", {});
        CHECK_FALSE(r6.ok);
        CHECK(r6.pcb_text.empty());
    }

    SECTION("move off-board part on-board + rotate U1 preserves unrelated bytes verbatim") {
        const auto res = apply_placement_moves_to_pcb_text(
            pcb_text, {
                          {"R_OFF", "", 20000.0, 10000.0, 180.0, PlacementSide::Front},
                          {"U1", "uuid-ic1", 15000.0, 14000.0, 180.0, PlacementSide::Front},
                          {"DUP", "uuid-dup-2", 40000.0, 22000.0, 0.0, PlacementSide::Front},
                      });
        REQUIRE(res.ok);
        CHECK(res.applied_moves == 3);
        CHECK(res.noop_moves == 0);

        // Comments, unknown future tokens, groups, and unlocked token on (at ...) all preserved
        CHECK(res.pcb_text.find("# Leading comment preserved verbatim") != std::string::npos);
        CHECK(res.pcb_text.find("# Mid-file user comment") != std::string::npos);
        CHECK(res.pcb_text.find("(future_kicad_feature \"preserve_me\" (param 42) (nested \"a\\nb\"))") != std::string::npos);
        CHECK(res.pcb_text.find("(at 15 14 180 unlocked)") != std::string::npos);
        CHECK(res.pcb_text.find("(group \"AnalogBlock\" (uuid \"grp-analog\") (members \"uuid-ic1\" \"uuid-rlock\"))") != std::string::npos);

        // Re-extract and verify geometry & classification
        const PlacementBoard after = extract_placement_board_from_text(res.pcb_text);
        const auto cls = classify_placement_parts(after, PlacementMode::Missing);
        REQUIRE(cls.ok);
        CHECK(cls.off_board_count == 0);

        const PlacementPart* u1 = after.find_part("U1");
        REQUIRE(u1 != nullptr);
        CHECK(u1->x_um == Approx(15000.0));
        CHECK(u1->y_um == Approx(14000.0));
        CHECK(u1->angle_deg == Approx(180.0));
        CHECK(u1->side == PlacementSide::Front);
        CHECK(u1->sheet_path == "/root/sub/ic1");
        CHECK(u1->sheetname == "/Analog/");
        CHECK(u1->group_names == std::vector<std::string>{"AnalogBlock"});
        REQUIRE(u1->pads.size() == 3);
        // Pad 1 had old angle 90, delta = +90 -> 180; Pad 2 had old angle 180, delta = +90 -> 270
        CHECK(u1->pads[0].rotation_deg == Approx(180.0));
        CHECK(u1->pads[1].rotation_deg == Approx(270.0));
    }

    SECTION("side flip Front -> Back -> Front mirrors local Y, flips layers, and round-trips cleanly") {
        // Flip U1 from Front (90 deg) to Back (90 deg)
        const auto flipped = apply_placement_moves_to_pcb_text(
            pcb_text, {{"U1", "uuid-ic1", 10000.0, 12000.0, 90.0, PlacementSide::Back}});
        REQUIRE(flipped.ok);
        CHECK(flipped.applied_moves == 1);

        const PlacementBoard b_flip = extract_placement_board_from_text(flipped.pcb_text);
        const PlacementPart* u1_back = b_flip.find_part("U1");
        REQUIRE(u1_back != nullptr);
        CHECK(u1_back->side == PlacementSide::Back);
        CHECK(u1_back->front_courtyard.empty());
        CHECK_FALSE(u1_back->back_courtyard.empty());
        REQUIRE(u1_back->pads.size() == 3);
        // Pad 1: local (0, -1.5) -> (0, +1.5), layer B.Cu, angle 90 - (90 - 90) = 90
        CHECK(u1_back->pads[0].local_position_um.y == Approx(1500.0));
        CHECK(u1_back->pads[0].rotation_deg == Approx(90.0));
        CHECK(u1_back->pads[0].copper_layers == std::vector<std::string>{"B.Cu"});
        // Pad 2: local (2, -1) -> (2, +1), old angle 180 -> new angle 90 - (180 - 90) = 0!
        CHECK(u1_back->pads[1].local_position_um.y == Approx(1000.0));
        CHECK(u1_back->pads[1].rotation_deg == Approx(0.0));
        // Pad 3 (THT): local (0, 2) -> (0, -2), layers "*.Cu" "*.Mask" stay unchanged!
        CHECK(u1_back->pads[2].local_position_um.y == Approx(-2000.0));
        CHECK(u1_back->pads[2].copper_layers.size() == 2);
        // Justify mirror added to both properties
        CHECK(flipped.pcb_text.find("(justify left mirror)") != std::string::npos);
        CHECK(flipped.pcb_text.find("(justify mirror)") != std::string::npos);

        // Flip U1 back from Back (90 deg) to Front (90 deg)
        const auto unflipped = apply_placement_moves_to_pcb_text(
            flipped.pcb_text, {{"U1", "uuid-ic1", 10000.0, 12000.0, 90.0, PlacementSide::Front}});
        REQUIRE(unflipped.ok);
        const PlacementBoard b_orig = extract_placement_board_from_text(pcb_text);
        const PlacementBoard b_back = extract_placement_board_from_text(unflipped.pcb_text);
        const PlacementPart* u1_o = b_orig.find_part("U1");
        const PlacementPart* u1_r = b_back.find_part("U1");
        REQUIRE(u1_o != nullptr);
        REQUIRE(u1_r != nullptr);
        CHECK(u1_r->side == PlacementSide::Front);
        CHECK_FALSE(u1_r->front_courtyard.empty());
        CHECK(u1_r->back_courtyard.empty());
        REQUIRE(u1_r->pads.size() == u1_o->pads.size());
        for (std::size_t i = 0; i < u1_o->pads.size(); ++i) {
            CHECK(u1_r->pads[i].position_um.x == Approx(u1_o->pads[i].position_um.x).margin(1e-3));
            CHECK(u1_r->pads[i].position_um.y == Approx(u1_o->pads[i].position_um.y).margin(1e-3));
            CHECK(u1_r->pads[i].rotation_deg == Approx(u1_o->pads[i].rotation_deg).margin(1e-3));
            CHECK(u1_r->pads[i].copper_layers == u1_o->pads[i].copper_layers);
        }
        CHECK(unflipped.pcb_text.find("mirror") == std::string::npos);
    }
}

TEST_CASE("placement_io: write-back keeps the word unlocked of a KiCad 7 text", "[placement_io][unlocked_text]") {
    const std::string pcb_text = make_basic_board_pcb(
        make_smd_resistor("R1", "uuid-r1", 10.0, 12.0, 0.0, "F.Cu", "",
                          "\t\t(fp_text user \"A\" (at 1 2 unlocked) (layer \"F.SilkS\"))\n"
                          "\t\t(property \"Note\" \"B\" (at 1 -2 90 unlocked) (layer \"F.SilkS\"))\n") +
        "\t(gr_text \"C\" (at 30 20 unlocked) (layer \"F.SilkS\"))\n"
        "\t(gr_text \"D\" (at 32 20 90 unlocked) (layer \"F.SilkS\"))\n");

    CHECK(apply_placement_moves_to_pcb_text(pcb_text, {}).pcb_text == pcb_text);
    const auto same = apply_placement_moves_to_pcb_text(
        pcb_text, {{"R1", "", 10000.0, 12000.0, 0.0, PlacementSide::Front}});
    REQUIRE(same.ok);
    CHECK(same.noop_moves == 1);
    CHECK(same.pcb_text == pcb_text);

    // A turn changes the two angles of the part and keeps the word. The board texts do not change.
    const auto turned = apply_placement_moves_to_pcb_text(
        pcb_text, {{"R1", "", 10000.0, 12000.0, 90.0, PlacementSide::Front}});
    REQUIRE(turned.ok);
    for (const char* at : {"\"A\" (at 1 2 90 unlocked)", "\"B\" (at 1 -2 180 unlocked)",
                           "\"C\" (at 30 20 unlocked)", "\"D\" (at 32 20 90 unlocked)"}) {
        CAPTURE(at);
        CHECK(turned.pcb_text.find(at) != std::string::npos);
    }
}

TEST_CASE("placement_io: extra edge cases (escaping, degenerate geometries, F&B.Cu, standalone justify, real corpus)",
          "[placement_io]") {
    // 1. JSON escaping with quotes, backslashes, tabs, newlines, and control characters
    PlacementClassificationReport esc_rep;
    esc_rep.mode = PlacementMode::Missing;
    esc_rep.ok = false;
    esc_rep.error_code = "err\"\\\b\f\n\r\t\x01";
    esc_rep.error_message = "bad \"msg\"";
    const std::string esc_json = esc_rep.to_json();
    CHECK(esc_json.find("\\\"\\\\\\b\\f\\n\\r\\t\\u0001") != std::string::npos);

    // 2. Circle-circle overlap, capsule courtyard, gr_poly with embedded arc, footprint Edge.Cuts,
    //    F&B.Cu keepout, empty-layer keepout, footprint without (at ...), and (justify mirror) standalone removal
    const std::string edge_pcb =
        "(kicad_pcb\n"
        "\t(version 20260101)\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user) (47 \"F.CrtYd\" user) (46 \"B.CrtYd\" user))\n"
        "\t(gr_poly (pts (xy 0 0) (xy 38 0) (arc (start 38 0) (mid 39.414214 0.585786) (end 40 2)) (xy 40 30) (xy 0 30)) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"T:CutoutOwner\" (layer \"F.Cu\") (uuid \"u-cut\") (at 20 15)\n"
        "\t\t(property \"Reference\" \"MECH1\")\n"
        "\t\t(fp_circle (center 0 0) (end 1 0) (layer \"Edge.Cuts\"))\n"
        "\t\t(fp_line (start -1 0) (end 1 0) (layer \"F.CrtYd\"))\n"
        "\t)\n"
        "\t(footprint \"T:C1\" (layer \"F.Cu\") (uuid \"u-c1\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"C1\")\n"
        "\t\t(fp_circle (center 0 0) (end 2 0) (layer \"F.CrtYd\"))\n"
        "\t)\n"
        "\t(footprint \"T:C2\" (layer \"F.Cu\") (uuid \"u-c2\") (at 12 10)\n"
        "\t\t(property \"Reference\" \"C2\")\n"
        "\t\t(fp_circle (center 0 0) (end 2 0) (layer \"F.CrtYd\"))\n"
        "\t)\n"
        "\t(footprint \"T:BackFlip\" (layer \"B.Cu\") (uuid \"u-bf\")\n"
        "\t\t(property \"Reference\" \"BF1\"\n"
        "\t\t\t(at 0 -1 0)\n"
        "\t\t\t(layer \"B.SilkS\")\n"
        "\t\t\t(effects\n"
        "\t\t\t\t(font (size 1 1))\n"
        "\t\t\t\t(justify mirror)\n"
        "\t\t\t)\n"
        "\t\t)\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (rect_delta 0 0.2) (layers \"B.Cu\" \"B.Mask\"))\n"
        "\t)\n"
        "\t(zone (net 0) (layers \"F&B.Cu\") (uuid \"ko-fb\") (name \"FBKeep\")\n"
        "\t\t(keepout (footprints not_allowed))\n"
        "\t\t(polygon (pts (xy 25 2) (xy 30 2) (xy 30 8) (xy 25 8)))\n"
        "\t)\n"
        "\t(zone (net 0) (uuid \"ko-any\") (name \"AnyKeep\")\n"
        "\t\t(keepout (footprints not_allowed))\n"
        "\t\t(polygon (pts (xy 31 2) (xy 35 2) (xy 35 8) (xy 31 8)))\n"
        "\t)\n"
        ")\n";
    const PlacementBoard eb = extract_placement_board_from_text(edge_pcb);
    REQUIRE(eb.has_outline());
    CHECK(eb.cutouts.size() == 1);  // footprint-owned Edge.Cuts circle cutout!
    REQUIRE(eb.keepouts.size() == 2);
    CHECK(eb.keepouts[0].applies_to_side(PlacementSide::Front));
    CHECK(eb.keepouts[0].applies_to_side(PlacementSide::Back));
    CHECK(eb.keepouts[1].applies_to_side(PlacementSide::Front));
    CHECK(eb.keepouts[1].applies_to_side(PlacementSide::Back));

    const auto leg = check_placement_legality(eb);
    CHECK_FALSE(leg.legal);
    bool saw_circle_overlap = false;
    for (const auto& v : leg.violations) {
        if (v.kind == PlacementViolationKind::CourtyardOverlap &&
            ((v.part_ref == "C1" && v.other_ref == "C2") || (v.part_ref == "C2" && v.other_ref == "C1"))) {
            saw_circle_overlap = true;
        }
    }
    CHECK(saw_circle_overlap);

    // Flip BF1 (no initial (at ...) node, standalone (justify mirror) on own line, pad rect_delta) to Front
    const auto bf_res = apply_placement_moves_to_pcb_text(
        edge_pcb, {{"BF1", "u-bf", 5000.0, 5000.0, 45.0, PlacementSide::Front}});
    REQUIRE(bf_res.ok);
    CHECK(bf_res.pcb_text.find("(justify mirror)") == std::string::npos);
    CHECK(bf_res.pcb_text.find("(rect_delta 0 -0.2)") != std::string::npos);
    const PlacementBoard bf_after = extract_placement_board_from_text(bf_res.pcb_text);
    const PlacementPart* bf1 = bf_after.find_part("BF1");
    REQUIRE(bf1 != nullptr);
    CHECK(bf1->side == PlacementSide::Front);
    CHECK(bf1->x_um == Approx(5000.0));
    CHECK(bf1->angle_deg == Approx(45.0));

    // 3. Real board in repository: bench/corpus/krt/flat_hierarchy.kicad_pcb
    const std::string flat_path = std::string(KR_SOURCE_DIR) + "/bench/corpus/krt/flat_hierarchy.kicad_pcb";
    if (std::filesystem::exists(flat_path)) {
        std::ifstream ifs(flat_path, std::ios::binary);
        REQUIRE(ifs.good());
        std::ostringstream ss;
        ss << ifs.rdbuf();
        const std::string raw = ss.str();

        const PlacementBoard fb = extract_placement_board_from_text(raw);
        REQUIRE(fb.has_outline());
        REQUIRE_FALSE(fb.parts.empty());
        const auto cls = classify_placement_parts(fb, PlacementMode::Missing);
        REQUIRE(cls.ok);
        CHECK(cls.off_board_count == 0);

        // No-op write-back must be 100% byte-identical
        const auto noop_res = apply_placement_moves_to_pcb_text(raw, {});
        REQUIRE(noop_res.ok);
        CHECK(noop_res.pcb_text == raw);

        // Moving first unlocked part by +1mm and flipping round-trips cleanly
        for (const auto& p : fb.parts) {
            if (p.locked) continue;
            const auto moved = apply_placement_moves_to_pcb_text(
                raw, {{p.reference, p.uuid, p.x_um + 1000.0, p.y_um + 1000.0,
                       p.angle_deg + 90.0,
                       p.side == PlacementSide::Front ? PlacementSide::Back : PlacementSide::Front}});
            REQUIRE(moved.ok);
            CHECK(moved.applied_moves == 1);
            const PlacementBoard fb_after = extract_placement_board_from_text(moved.pcb_text);
            const PlacementPart* mp = fb_after.find_part_by_uuid(p.uuid);
            REQUIRE(mp != nullptr);
            CHECK(mp->x_um == Approx(p.x_um + 1000.0).margin(1e-2));
            CHECK(mp->y_um == Approx(p.y_um + 1000.0).margin(1e-2));
            break;
        }
    }
}


TEST_CASE("Operating power validates all fields before placement", "[operating_power]") {
    auto board = [](const std::string& fields) {
        return make_basic_board_pcb(make_smd_resistor("R1", "power-ref", 10, 10, 0, "F.Cu", "", fields));
    };
    const auto text = board(R"(
        (property "PowerDissipation" " 0.500 W ")
        (property "PowerDissipation" "500 mW")
        (property "FYTA_POWER" "500000 )" "\xC2\xB5" R"(W")
        (property "FYTA_POWER" "500000uW")
        (property "FYTA_POWER" ".5")
        (property "DNP" "no"))");
    const auto placed = extract_placement_board_from_text(text);
    const auto& power = placed.parts.at(0).operating_power;
    CHECK_FALSE(power.dnp);
    REQUIRE(power.fields.size() == 5);
    CHECK(power.fields.front().text == " 0.500 W ");
    CHECK(power.fields.back().unit.empty());
    for (const auto& field : power.fields) CHECK(field.watts == 0.5);
    const auto moved = apply_placement_moves_to_pcb_text(
        text, {{"R1", "power-ref", 14000.0, 10000.0, 0.0, PlacementSide::Front}});
    REQUIRE(moved.ok);
    REQUIRE(moved.applied_moves == 1);
    const auto again = extract_placement_board_from_text(moved.pcb_text);
    CHECK(again.parts.at(0).operating_power.fields.size() == 5);
    for (const auto& field : power.fields)
        CHECK(moved.pcb_text.find("\"" + field.name + "\" \"" + field.text + "\"") != std::string::npos);

    const auto ignored = extract_placement_board_from_text(board(
        R"((property "Power" "2 W")(property "powerdissipation" "3 W")(property "Rating" "4 W"))"));
    CHECK(ignored.parts.at(0).operating_power.fields.empty());
    for (const std::string value : {"", "0.5", "1,25 W", "-1 mW", "NaN W", "Infinity W", "1..2 W",
                                    "2 MW", "0x10 W", "1 W extra", "W", "1e999 W"}) {
        CAPTURE(value);
        CHECK_THROWS_AS(extract_placement_board_from_text(board(
            "(property \"PowerDissipation\" \"" + value + "\")(property \"PowerDissipation\" \"1 W\")")),
            std::invalid_argument);
    }
    CHECK_THROWS_AS(extract_placement_board_from_text(board(
        "(property \"FYTA_POWER\" \"" + std::string(400, '9') + " W\")")), std::invalid_argument);
    for (const auto* bad : {R"((property "FYTA_POWER"))", R"((property "FYTA_POWER" (at 0 0)))",
                            R"((property "FYTA_POWER" "0")(property "PowerDissipation" "1 W"))",
                            R"((property "PowerDissipation" "1 W")(property "FYTA_POWER" "1.00000000000000001"))",
                            R"((property "PowerDissipation" "1 W")(property "PowerDissipation" "2 W"))"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(extract_placement_board_from_text(board(bad)), std::invalid_argument);
    }
}

TEST_CASE("Operating power selects one source per fitted reference", "[operating_power]") {
    PowerInputs in;
    CHECK_FALSE(resolve_operating_power("R1", in).watts);
    in.rating_w = 1.0;
    CHECK(resolve_operating_power("R1", in).source == "legacy_rating");
    in.inferred_max_w = 1.25;
    CHECK(resolve_operating_power("R1", in).watts == 1.25);
    in.footprint.fields.push_back({"PowerDissipation", "500 mW", "mW", 0.5});
    in.caller_w = 0.0;
    CHECK(resolve_operating_power("R1", in).watts == 0.0);
    in.caller_w = 0.75;
    auto one_case = in;
    one_case.case_w = 0.0;
    const auto chosen = resolve_operating_power("R1", one_case);
    CHECK(chosen.source == "case");
    CHECK(chosen.watts == 0.0);
    CHECK(chosen.inputs.rating_w == 1.0);
    CHECK(resolve_operating_power("R1", in).watts == 0.75);
    in.caller_w.reset();
    CHECK(resolve_operating_power("R1", in).watts == 0.5);
    in.footprint.dnp = true;
    in.case_w = 2.0;
    CHECK(resolve_operating_power("R1", in).source == "dnp");
    CHECK(resolve_operating_power("R1", in).watts == 0.0);
    in.case_w = -1.0;
    CHECK_THROWS_AS(resolve_operating_power("R1", in), std::invalid_argument);
}

TEST_CASE("placement_io: write-back handles missing and duplicate UUIDs via footprint_index",
          "[placement_io][item352]") {
    const std::string pcb_txt =
        "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (39 \"F.CrtYd\" user) (44 \"Edge.Cuts\" user))\n"
        "\t(net 0 \"\") (net 1 \"A\")\n"
        "\t(gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (uuid \"dup-id\") (at 5 5)\n"
        "\t\t(property \"Reference\" \"R1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"A\"))\n"
        "\t)\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (uuid \"dup-id\") (at 10 5)\n"
        "\t\t(property \"Reference\" \"R1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"A\"))\n"
        "\t)\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 15 5)\n"
        "\t\t(property \"Reference\" \"\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"A\"))\n"
        "\t)\n"
        ")\n";

    // Without footprint_index, ambiguous duplicate UUID is rejected.
    PlacementMove bad;
    bad.ref = "R1";
    bad.uuid = "dup-id";
    bad.new_x_um = 20000.0;
    bad.new_y_um = 10000.0;
    const auto fail_res = apply_placement_moves_to_pcb_text(pcb_txt, {bad});
    CHECK_FALSE(fail_res.ok);
    REQUIRE_FALSE(fail_res.errors.empty());
    CHECK(fail_res.errors[0].find("ambiguous footprint uuid") != std::string::npos);

    // With footprint_index, each duplicate UUID and empty-ref/no-UUID footprint moves independently.
    PlacementMove m0{"R1", "dup-id", 20000.0, 10000.0, 90.0, PlacementSide::Front, std::size_t{0}};
    PlacementMove m1{"R1", "dup-id", 25000.0, 12000.0, 180.0, PlacementSide::Front, std::size_t{1}};
    PlacementMove m2{"", "", 30000.0, 14000.0, 0.0, PlacementSide::Front, std::size_t{2}};
    const auto ok_res = apply_placement_moves_to_pcb_text(pcb_txt, {m0, m1, m2});
    REQUIRE(ok_res.ok);
    CHECK(ok_res.applied_moves == 3);
    const PlacementBoard after = extract_placement_board_from_text(ok_res.pcb_text);
    REQUIRE(after.parts.size() == 3);
    CHECK(after.parts[0].x_um == Approx(20000.0));
    CHECK(after.parts[0].y_um == Approx(10000.0));
    CHECK(after.parts[1].x_um == Approx(25000.0));
    CHECK(after.parts[1].y_um == Approx(12000.0));
    CHECK(after.parts[2].x_um == Approx(30000.0));
    CHECK(after.parts[2].y_um == Approx(14000.0));
}
