// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/fab_padstack.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;

FabPadstackLibrary board() {
    FabPadstackLibrary lib;
    lib.name = "Module";
    lib.copper_z = {0, 200, 1200, 1600};
    lib.outline = {{0, 0}, {20000, 0}, {20000, 10000}, {0, 10000}};
    return lib;
}

FabPadstack pin(Vec2 at = {2000, 2000}) {
    FabPadstack pad;
    pad.at = at;
    pad.hole = FabHole{850, 800, 50, 25};
    for (int i = 0; i < 4; ++i) pad.lands[i] = FabLand{};
    return pad;
}

FabPadstack mounting() {
    FabPadstack pad;
    pad.at = {5000, 4000};
    pad.hole = FabHole{1000, 1000, 0, 0};
    pad.recesses = {{FabCut::Countersink, FabFace::Front, 2000, 500, 90, 10, 250},
                    {FabCut::Counterbore, FabFace::Back, 1800, 400, 0, 20, 250}};
    return pad;
}

void refused(const FabPadstackLibrary& lib, const std::string& code) {
    CAPTURE(code);
    const auto issues = FabPadstackAuditor::audit(lib);
    CHECK(std::any_of(issues.begin(), issues.end(), [&](const auto& i) { return i.code == code; }));
    CHECK_THROWS_AS(FabPadstackEmitter::emit(lib), std::invalid_argument);
}

bool lost(const FabPadstackExport& out, const std::string& code) {
    return std::find(out.cam_losses.begin(), out.cam_losses.end(), code) != out.cam_losses.end();
}

const KiCadSExpr& child(const KiCadSExpr& node, std::string_view key) {
    const auto* item = node.find(key);
    REQUIRE(item);
    return *item;
}

FabPadstackExport checked(const FabPadstackLibrary& lib) {
    REQUIRE(FabPadstackAuditor::audit(lib).empty());
    auto out = FabPadstackEmitter::emit(lib);
    CHECK(out == FabPadstackEmitter::emit(lib));
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(out.manifest_json).parse(json, error));
    CHECK(json.obj_val.at("pads").arr_val.size() == lib.pads.size());
    CHECK(json.obj_val.at("cam_losses").arr_val.size() == out.cam_losses.size());
    const auto root = parse_kicad_sexpr(out.footprint);
    CHECK(root.head() == "footprint");
    CHECK(root.find_all("pad").size() == lib.pads.size());
    CHECK(lost(out, "ipc2581.attributes_require_manifest"));
    CHECK(lost(out, "gerber_x2.attributes_require_manifest"));
    return out;
}

TEST_CASE("Fabrication padstack schedule retains both faces, depth limits and keepouts", "[fab_padstack]") {
    auto lib = board();
    auto& m = lib.pads["M"] = mounting();
    const auto out = checked(lib);
    CHECK(out.secondary_drills_csv ==
          "pad,x_mm,y_mm,operation,face,diameter_mm,depth_mm,angle_deg,depth_tolerance_mm,stub_mm,stop_layer\n"
          "M,5,4,CSK,front,2,0.5,90,0.01,0,\nM,5,4,CBORE,back,1.8,0.4,0,0.02,0,\n");
    const auto root = parse_kicad_sexpr(out.footprint);
    const auto& pad = child(root, "pad");
    CHECK(child(child(pad, "front_post_machining"), "angle").number_at(1) == 90);
    CHECK(child(child(pad, "back_post_machining"), "depth").number_at(1) == 0.4);
    REQUIRE(root.find_all("zone").size() == 2);
    const auto& boundary = child(child(child(root, "zone"), "polygon"), "pts");
    CHECK(child(boundary, "xy").number_at(1) > 6.25);
    CHECK(out.ipc2581_attributes.find("M CSK front DIA 2 DEPTH 0.5 +/- 0.01 mm ANGLE 90 DEG") != std::string::npos);
    CHECK(out.gerber_x2_attributes.find("%TFKRManifest,Module.json REQUIRED*%") == 0);
    CHECK(lost(out, "footprint.recess_tolerance_and_pad_clearance"));
    lib.mirrored = true;
    m.recesses[1].kind = FabCut::Backspotface;
    auto bottom = checked(lib);
    CHECK(bottom.secondary_drills_csv.find("M,-5,4,BACKSPOTFACE,front") != std::string::npos);
    CHECK(bottom.footprint.find("(back_post_machining countersink") != std::string::npos);
    CHECK(lost(bottom, "footprint.backspotface_as_counterbore"));
    m.recesses[1].face = FabFace::Front;
    refused(lib, "recess.spec");
    m.recesses.erase(m.recesses.begin());
    refused(lib, "recess.flat");
}

TEST_CASE("Native board roundtrip preserves mirrored fabrication intent", "[fab_padstack]") {
    auto lib = board();
    lib.mirrored = true;
    lib.pads["P"] = pin();
    lib.pads["P"].press_fit = true;
    lib.pads["M"] = mounting();
    const auto out = checked(lib);
    const auto text = R"((kicad_pcb (version 20260206)
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
        )" + out.footprint + ")";
    const auto pcb = read_kicad_pcb(text);
    CHECK(pcb.serialize() == text);
    REQUIRE(pcb.footprints.size() == 1);
    const auto& part = pcb.footprints.front();
    CHECK(part.layer == "B.Cu");
    REQUIRE(part.pads.size() == 2);
    CHECK(part.pads[0].pad_type == "np_thru_hole");
    CHECK(part.pads[0].local_position_um.x == -5000);
    CHECK(part.pads[1].drill_um == 800);
    const auto roundtrip = parse_kicad_sexpr(pcb.write_with_edits({}));
    const auto pads = child(roundtrip, "footprint").find_all("pad");
    REQUIRE(pads.size() == 2);
    CHECK(child(*pads[0], "back_post_machining").atom_at(1) == "countersink");
    CHECK(child(*pads[1], "property").atom_at(1) == "pad_prop_pressfit");
}

TEST_CASE("Recess cone geometry and worst-case opposing wall", "[fab_padstack]") {
    auto lib = board();
    auto& pad = lib.pads["M"] = mounting();
    auto& cone = pad.recesses.front();
    auto& bore = pad.recesses.back();
    cone.angle_deg = 82;
    cone.depth = 575;
    checked(lib);
    cone.angle_deg = 100;
    cone.depth = 420;
    checked(lib);
    cone.angle_deg = 91;
    refused(lib, "recess.cone");
    cone.angle_deg = 90;
    refused(lib, "recess.cone");
    cone.depth = 500;
    bore.depth = 870;
    checked(lib);
    bore.depth += 0.001;
    refused(lib, "recess.wall");
    bore.depth = 1700;
    refused(lib, "recess.wall");
    bore.depth = 400;
    cone.diameter = 4400;
    cone.depth = 1700;
    refused(lib, "recess.wall");
    cone.diameter = 2000;
    cone.depth = 500;
    cone.copper_keepout = 199;
    refused(lib, "recess.keepout");
    cone.copper_keepout = 250;
    auto& neighbour = lib.pads["P"] = pin({7000, 4000});
    checked(lib);
    neighbour.at.x -= 1;
    CHECK(FabPadstackAuditor::audit(lib) == std::vector<FabPadstackIssue>{{"M", "recess.copper"}});
    refused(lib, "recess.copper");
    auto& land = neighbour.lands[0];
    land.shape = FabPadShape::CustomPoly;
    land.polygon = {{-800, -800}, {800, -800}, {800, 800}, {-800, 800}};
    refused(lib, "recess.copper");
}

TEST_CASE("Press-fit separates tool, finished diameter, barrel and adjacent drill web", "[fab_padstack]") {
    auto lib = board();
    auto& p = lib.pads["P1"] = pin();
    p.press_fit = true;
    lib.pads["P2"] = pin({3100, 2000});
    auto out = checked(lib);
    CHECK(out.footprint.find("(drill 0.8) (property pad_prop_pressfit)") != std::string::npos);
    CHECK(out.manifest_json.find("\"drill\":0.85,\"finished\":0.8,\"tolerance\":0.05,\"min_barrel\":0.025") !=
          std::string::npos);
    CHECK(out.callouts.front() == "P1 PRESS-FIT DRILL 0.85 FINISHED 0.8 +/- 0.05 MIN BARREL 0.025 mm");
    CHECK(lost(out, "footprint.finished_tolerance_and_plating"));
    p.at.x += 1;
    refused(lib, "press_fit.web");
    p.at.x -= 1;
    p.hole->drill = 849;
    refused(lib, "hole.spec");
    p.hole->drill = 850;
    p.hole->min_barrel = 24;
    refused(lib, "press_fit.contract");
    p.hole->min_barrel = 25;
    for (double tolerance : {0., 51., std::numeric_limits<double>::infinity()}) {
        p.hole->tolerance = tolerance;
        refused(lib, "press_fit.contract");
    }
    p.hole.reset();
    refused(lib, "press_fit.contract");
}

TEST_CASE("Layer geometry, NFP selection and mirrored backdrill use physical copper order", "[fab_padstack]") {
    auto lib = board();
    auto& p = lib.pads["B"] = pin();
    p.lands[0].thermal = FabThermal{2, 150, 0};
    auto& a = p.lands[1];
    a.shape = FabPadShape::Oval;
    a.size = {1200, 1800};
    a.thermal = FabThermal{3, 240, 45};
    a.antipad_clearance = 350;
    a.remove_if_unconnected = true;
    auto& b = p.lands[2];
    b.shape = FabPadShape::RoundRect;
    b.corner_radius = 300;
    b.thermal = FabThermal{4, 200, 90};
    auto& c = p.lands[3];
    c.shape = FabPadShape::CustomPoly;
    c.polygon = {{-900, -900}, {1000, -900}, {1000, 900}, {-900, 900}};
    p.backdrill = FabBackdrill{FabFace::Back, 1, 1000, 100};
    auto out = checked(lib);
    CHECK(lost(out, "footprint.selective_nfp"));
    CHECK(lost(out, "footprint.thermal_count_and_angle_roundtrip"));
    CHECK(lost(out, "footprint.backdrill_stub_and_depth"));
    CHECK(out.secondary_drills_csv.ends_with("B,2,2,BACKDRILL,back,1,1.3,0,0,0.1,In1.Cu\n"));
    CHECK(out.manifest_json.find("\"count\":3,\"width\":0.24,\"angle_deg\":45") != std::string::npos);
    const auto root = parse_kicad_sexpr(out.footprint);
    const auto layers = child(child(root, "pad"), "padstack").find_all("layer");
    REQUIRE(layers.size() == 3);
    CHECK(child(*layers[0], "shape").atom_at(1) == "oval");
    CHECK(child(*layers[0], "clearance").number_at(1) == 0.35);
    CHECK(child(*layers[1], "roundrect_rratio").number_at(1) == 0.2);
    CHECK(child(*layers[2], "primitives").find("gr_poly"));
    lib.mirrored = true;
    b.remove_if_unconnected = true;
    out = checked(lib);
    CHECK_FALSE(lost(out, "footprint.selective_nfp"));
    CHECK(out.footprint.find("(remove_unused_layers yes) (keep_end_layers yes)") != std::string::npos);
    CHECK(out.footprint.find("(thermal_bridge_angle 135)") != std::string::npos);
    CHECK(out.secondary_drills_csv.ends_with("B,-2,2,BACKDRILL,front,1,1.3,0,0,0.1,In2.Cu\n"));
    p.backdrill->face = FabFace::Front;
    CHECK(checked(lib).secondary_drills_csv.ends_with("B,-2,2,BACKDRILL,back,1,0.1,0,0,0.1,In2.Cu\n"));
    p.backdrill->residual_stub = 200;
    refused(lib, "backdrill.spec");
    p.backdrill->stop_layer = -1;
    refused(lib, "backdrill.spec");
    p.backdrill.reset();
    a.thermal->angle_deg = 30;
    refused(lib, "pad.thermal");
    a.thermal->angle_deg = 45;
    a.thermal->count = 0;
    refused(lib, "pad.thermal");
    a.thermal.reset();
    b.corner_radius = 751;
    refused(lib, "pad.shape");
    b.corner_radius = 300;
    c.remove_if_unconnected = true;
    refused(lib, "pad.layer");
    c.remove_if_unconnected = false;
    std::swap(c.polygon[1], c.polygon[2]);
    refused(lib, "pad.shape");
}

TEST_CASE("Castellations require centered half-holes, intact collars, pitch and tab clearance", "[fab_padstack]") {
    auto lib = board();
    auto& a = lib.pads["A"] = pin({2000, 0});
    a.castellation_mask_pullback = 75;
    auto& b = lib.pads["B"] = a;
    b.at.x += 1270;
    auto out = checked(lib);
    CHECK(out.footprint.find("(property pad_prop_castellated) (solder_mask_margin 0.075)") != std::string::npos);
    CHECK(lost(out, "footprint.board_outline_and_tab_context"));
    b.at.x -= 10;
    refused(lib, "castellation.pitch");
    lib.rules.min_pitch = 1250;
    checked(lib);
    b.at.y = 1;
    refused(lib, "castellation.edge");
    b.at.y = 0;
    b.at.x = 20000;
    refused(lib, "castellation.edge");
    b.at.x = 3260;
    a.lands[0].size = {1100, 1100};
    refused(lib, "castellation.collar");
    a.lands[0].size = {1150, 1150};
    a.castellation_mask_pullback = 74;
    refused(lib, "castellation.mask");
    a.castellation_mask_pullback = 75;
    lib.tabs_and_cutouts = {{{1500, 0}, {2100, 0}}};
    CHECK(FabPadstackAuditor::audit(lib) == std::vector<FabPadstackIssue>{{"A", "castellation.tab"}});
    refused(lib, "castellation.tab");
    lib.outline.clear();
    refused(lib, "castellation.edge");
}

TEST_CASE("Wrap-around copper continuity and cutout clearance are geometric", "[fab_padstack]") {
    auto lib = board();
    lib.tabs_and_cutouts = {{{8000, 550}, {9000, 550}}};
    lib.edge_plating = {{{{2000, 0}, {10000, 0}}, {{4000, 8000, 300}, {0, 4000, 300}}, {{0, 8000, 300}}}};
    auto& edge = lib.edge_plating.front();
    auto out = checked(lib);
    const auto root = parse_kicad_sexpr(out.footprint);
    CHECK(root.find_all("fp_poly").size() == 3);
    CHECK(child(child(root, "group"), "members").size() == 4);
    CHECK(child(child(root, "zone"), "keepout").find("tracks"));
    CHECK(out.edge_clearance_rule.find("memberOfGroup('KR_EdgePlating')") != std::string::npos);
    CHECK(out.edge_clearance_rule.find("Edge.Cuts") != std::string::npos);
    CHECK(lost(out, "footprint.edge_metallization"));
    lib.mirrored = true;
    std::swap(edge.span.start, edge.span.end);
    CHECK(checked(lib).manifest_json.find("[-10,0.3]") != std::string::npos);
    lib.tabs_and_cutouts.front().end.y = 549;
    refused(lib, "edge.pullback");
    lib.tabs_and_cutouts.clear();
    edge.front.front().from += 1;
    refused(lib, "edge.continuity");
    edge.front.front().from -= 1;
    edge.back[0].to = 7999;
    refused(lib, "edge.continuity");
    edge.back[0].to = 8000;
    edge.back[0].width = 199;
    refused(lib, "edge.strip");
    edge.back[0].width = 11000;
    refused(lib, "edge.outside");
    edge.back[0].width = 250;
    edge.back[0].from = std::numeric_limits<double>::quiet_NaN();
    refused(lib, "edge.strip");
    edge.back[0].from = 0;
    auto& m = lib.pads["M"] = mounting();
    m.at.y = 1000;
    refused(lib, "recess.copper");
    edge.span.start.y = 1;
    refused(lib, "edge.span");
}

double area(const KiCadSExpr& graphic) {
    const auto pts = child(graphic, "pts").find_all("xy");
    double twice = 0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const auto& a = *pts[i];
        const auto& b = *pts[(i + 1) % pts.size()];
        twice += a.number_at(1) * b.number_at(2) - b.number_at(1) * a.number_at(2);
    }
    return std::abs(twice) / 2;
}

TEST_CASE("Window-pane thermal pad preserves total area, web and separate mask openings", "[fab_padstack]") {
    auto lib = board();
    auto& p = lib.pads["Q"];
    p.at = {5000, 5000};
    p.lands[0].shape = FabPadShape::Rect;
    p.lands[0].size = {3000, 4000};
    p.paste = FabPaste{FabPasteStyle::WindowPane, 3, 4, 0.64, 150};
    p.mask_openings[FabFace::Front] = {{{-1000, -1000}, {1000, -1000}, {1000, 1000}, {-1000, 1000}}};
    const auto out = checked(lib);
    CHECK(out.edge_clearance_rule.empty());
    const auto root = parse_kicad_sexpr(out.footprint);
    CHECK(child(child(root, "pad"), "layers").size() == 2);
    const auto graphics = root.find_all("fp_poly");
    REQUIRE(graphics.size() == 13);
    CHECK(child(*graphics[0], "layer").atom_at(1) == "F.Mask");
    double total = 0;
    for (std::size_t i = 1; i < graphics.size(); ++i) {
        CHECK(child(*graphics[i], "layer").atom_at(1) == "F.Paste");
        total += area(*graphics[i]);
    }
    CHECK(std::abs(total - 0.64 * 12) < 1e-8);
    p.paste->min_web = 200;
    checked(lib);
    p.paste->min_web = 200.001;
    refused(lib, "paste.geometry");
    p.paste->min_web = 100;
    for (double coverage : {0.5, 0.75}) {
        p.paste->coverage = coverage;
        checked(lib);
    }
    for (double coverage : {0.49, 0.751, std::numeric_limits<double>::quiet_NaN()}) {
        p.paste->coverage = coverage;
        refused(lib, "paste.geometry");
    }
    p.paste->coverage = 0.6;
    p.paste->rows = 0;
    refused(lib, "paste.geometry");
    p.paste.reset();
    p.paste_openings = p.mask_openings;
    auto custom = checked(lib);
    CHECK(parse_kicad_sexpr(custom.footprint).find_all("fp_poly").size() == 2);
    p.mask_openings[FabFace::Front][0].pop_back();
    p.mask_openings[FabFace::Front][0].pop_back();
    refused(lib, "pad.opening");
}

TEST_CASE("Home plates mirror their toes and paste layer for 0402 and 0603", "[fab_padstack]") {
    for (Vec2 size : {Vec2{500, 600}, Vec2{800, 900}}) {
        auto lib = board();
        auto& pad = lib.pads["1"];
        pad.lands[0].shape = FabPadShape::Rect;
        pad.lands[0].size = size;
        pad.paste = FabPaste{FabPasteStyle::HomePlate, 1, 1, 0.6, 100, true};
        for (bool mirrored : {false, true}) {
            lib.mirrored = mirrored;
            const auto root = parse_kicad_sexpr(checked(lib).footprint);
            const auto& graphic = child(root, "fp_poly");
            CHECK(child(graphic, "layer").atom_at(1) == (mirrored ? "B.Paste" : "F.Paste"));
            CHECK(std::abs(area(graphic) - size.x * size.y * 0.6e-6) < 1e-8);
            const auto pts = child(graphic, "pts").find_all("xy");
            REQUIRE(pts.size() == 5);
            CHECK(pts[2]->number_at(1) == (mirrored ? 1 : -1) * size.x / 2000);
        }
    }
}

TEST_CASE("Invalid fabrication inputs never produce partial CAM artefacts", "[fab_padstack]") {
    auto lib = board();
    refused(lib, "library.identity");
    lib.pads["unsafe*%"] = pin();
    refused(lib, "pad.identity");
    lib.pads.clear();
    auto& pad = lib.pads["X"] = pin();
    pad.lands[0].antipad_clearance = -1;
    refused(lib, "pad.shape");
    pad.lands[0].antipad_clearance = 200;
    pad.lands[0].size = {800, 800};
    refused(lib, "hole.annulus");
    pad.lands[0].size = {1200, 1400};
    refused(lib, "pad.shape");
    pad.lands[0].size = {1200, 1200};
    pad.lands[0].corner_radius = 150;
    refused(lib, "pad.shape");
    pad.lands[0].corner_radius = 0;
    pad.lands[0].polygon = {{0, 0}};
    refused(lib, "pad.shape");
    pad.lands.erase(0);
    refused(lib, "pad.layers");
    lib.outline[2] = lib.outline[1];
    refused(lib, "outline.geometry");
    lib.copper_z[1] = 0;
    refused(lib, "stack.depths");
    lib.copper_z.clear();
    refused(lib, "stack.depths");
    lib.rules.min_wall = -1;
    refused(lib, "rules.invalid");
}
}  // namespace
