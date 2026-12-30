// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>

#include "kicad_drc.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/non_pad_aperture_verify.hpp"

namespace {
using namespace kr;
using Kind = ApertureDifference::Kind;
namespace fs = std::filesystem;

const std::string header = R"((kicad_pcb (version 20260206) (generator "pcbnew")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (13 "F.Paste" user "F.Paste") (15 "B.Paste" user "B.Paste")
        (1 "F.Mask" user "F.Mask") (3 "B.Mask" user "B.Mask"))
(setup (pad_to_mask_clearance 0.05) (pad_to_paste_clearance -0.01) (pad_to_paste_clearance_ratio -0.1))
)";

AperturePlots empty_plots() {
    AperturePlots plots;
    for (const std::string name : {"F.Mask", "B.Mask", "F.Paste", "B.Paste"}) {
        const bool mask = name.ends_with("Mask");
        plots[name] = std::string("%TF.FileFunction,") + (mask ? "Soldermask," : "Paste,") +
                      (name.front() == 'F' ? "Top" : "Bot") + "*%\n%TF.FilePolarity," +
                      (mask ? "Negative" : "Positive") +
                      "*%\n%TF.SameCoordinates,Original*%\n%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\nM02*\n";
    }
    return plots;
}

void add(std::string& plot, const std::string& ops) {
    plot.insert(plot.find("M02*"), ops + "\n");
}

void matches(const ApertureReports& reports, const std::string& except = {}) {
    REQUIRE(reports.size() == 4);
    for (const auto& [layer, report] : reports) {
        if (layer == except) continue;
        CAPTURE(layer, report.unknown, report.expected_um2, report.plotted_um2, report.differences.size());
        CHECK(report.status == ApertureStatus::Match);
    }
}

void box_is(const Box& b, double x0, double y0, double x1, double y1) {
    CHECK(std::abs(b.x0 - x0) < 0.03);
    CHECK(std::abs(b.y0 - y0) < 0.03);
    CHECK(std::abs(b.x1 - x1) < 0.03);
    CHECK(std::abs(b.y1 - y1) < 0.03);
}

TEST_CASE("Mask and paste regions count shared area once and honour ordered clears", "[non_pad_aperture]") {
    const auto text = header + R"(
(footprint "window" (layer "F.Cu") (at 10 10)
 (property "Reference" "J1") (solder_paste_margin -0.25)
 (pad "" smd rect (at 0 0) (size 2 1) (layers "F.Paste") (solder_paste_margin 0.4)))
(gr_rect (start 10 9.5) (end 12 10.5) (fill yes) (layer "F.Paste"))
))";
    const auto pcb = read_kicad_pcb(text);
    auto plots = empty_plots();
    auto& plot = plots.at("F.Paste");
    add(plot, "%ADD10R,3X1*%\nD10*\nX10500000Y-10000000D03*");
    auto reports = verify_non_pad_apertures(pcb, plots);
    matches(reports);
    CHECK(reports.at("F.Paste").expected_um2 == 3000000);
    CHECK(reports.at("F.Paste").plotted_um2 == 3000000);

    add(plot, "%ADD11R,0.2X0.2*%\n%LPC*%\nD11*\nX10500000Y-10000000D03*");
    reports = verify_non_pad_apertures(pcb, plots);
    const auto& diff = reports.at("F.Paste").differences;
    REQUIRE(diff.size() == 1);
    CHECK(diff[0].kind == Kind::Missing);
    CHECK(diff[0].area_um2 == 40000);
    box_is(diff[0].box_um, 10400, 9900, 10600, 10100);
    REQUIRE(diff[0].sources.size() == 2);
    CHECK(diff[0].sources[0].starts_with("board/gr_rect"));
    CHECK(diff[0].sources[1].find("technical") != std::string::npos);
    add(plot, "%LPD*%\nX10500000Y-10000000D03*");
    matches(verify_non_pad_apertures(pcb, plots));
    CHECK(pcb.serialize() == text);
    CHECK(pcb.footprints.at(0).pads.at(0).copper_layers.empty());
    CHECK(pcb.segments.empty());
    CHECK(pcb.nets.empty());
}

TEST_CASE("Unsupported objects and ambiguous transforms name only their own layers", "[non_pad_aperture]") {
    const auto pcb = read_kicad_pcb(header + R"(
(gr_text "do not certify" (at 1 2) (layer "F.Mask") (uuid "label"))
(gr_curve (pts (xy 1 1) (xy 2 2) (xy 3 3) (xy 4 4)) (layer "F.Mask"))
(footprint "broken" (layer "B.Cu") (property "Reference" "Q2")
 (fp_line (start 0 0) (end 1 0) (width 0.2) (layer "B.Paste")))
(gr_rect (start 1 1) (end 2 2) (fill yes) (layer "B.Mask"))
(gr_rect (start 1 1) (end 2 2) (fill yes) (layer "F.Cu"))
))");
    const auto reports = verify_non_pad_apertures(pcb, empty_plots());
    const auto& mask = reports.at("F.Mask");
    REQUIRE(mask.status == ApertureStatus::Unknown);
    REQUIRE(mask.unknown.size() == 2);
    CHECK(mask.unknown[0].find("gr_text") != std::string::npos);
    CHECK(mask.unknown[0].find("label") != std::string::npos);
    CHECK(mask.unknown[1].find("gr_curve") != std::string::npos);
    const auto& paste = reports.at("B.Paste");
    REQUIRE(paste.status == ApertureStatus::Unknown);
    CHECK(paste.unknown.at(0).find("Q2/fp_line") != std::string::npos);
    CHECK(paste.unknown.at(0).find("transform") != std::string::npos);
    CHECK(reports.at("F.Paste").status == ApertureStatus::Match);
    CHECK(reports.at("B.Mask").status == ApertureStatus::Different);
}

TEST_CASE("Incomplete plots and unsupported strokes cannot certify an empty image", "[non_pad_aperture]") {
    auto plots = empty_plots();
    plots.erase("F.Paste");
    plots["B.Mask"] = plots.at("F.Mask");
    const auto reports = verify_non_pad_apertures(read_kicad_pcb(header + R"(
(gr_line (start 0 0) (end 1 2) (stroke (width 0.1) (type dash)) (layer "F.Mask"))
(gr_arc (start 0 0) (mid 1 1) (end 2 2) (width 0.1) (layer "B.Paste"))
))"), plots);
    for (const auto& [name, report] : reports) {
        CAPTURE(name);
        REQUIRE(report.status == ApertureStatus::Unknown);
        CHECK_FALSE(report.unknown.empty());
    }
}

TEST_CASE("Separate process limits use merged windows and native board coordinates", "[non_pad_aperture]") {
    const auto pcb = read_kicad_pcb(header + R"(
(gr_rect (start 1 1) (end 2 2) (fill solid) (layer "B.Mask"))
(gr_rect (start 2.05 1) (end 3 2) (fill solid) (layer "B.Mask"))
(gr_rect (start 1 1) (end 1.8 2) (fill solid) (layer "F.Paste"))
(gr_rect (start 1.5 1) (end 2 2) (fill solid) (layer "F.Paste"))
))");
    auto plots = empty_plots();
    add(plots["F.Paste"], "%ADD10R,1X1*%\nD10*\nX1500000Y-1500000D03*");
    add(plots["B.Mask"], "%ADD10R,1X1*%\n%ADD11R,0.95X1*%\nD10*\nX1500000Y-1500000D03*\nD11*\nX2525000Y-1500000D03*");
    ApertureLimits limits;
    limits.min_web_um = 60;
    limits.min_clearance_um = 30;
    limits.protected_copper["B.Mask"].push_back(Shape::rect(800, 1300, 980, 1500));
    limits.stencil_um = 200;
    limits.min_area_ratio = 1.5;
    const auto reports = verify_non_pad_apertures(pcb, plots, limits);
    matches(reports);
    const auto& mask = reports.at("B.Mask").violations;
    REQUIRE(mask.size() == 2);
    CHECK(mask[0].rule == "mask_clearance");
    CHECK(std::abs(mask[0].measured - 20) < 1e-6);
    CHECK(mask[1].rule == "mask_web");
    CHECK(mask[1].measured == 50);
    const auto& paste = reports.at("F.Paste").violations;
    REQUIRE(paste.size() == 1);
    CHECK(paste[0].rule == "paste_area_ratio");
    CHECK(paste[0].measured == 1.25);
}

TEST_CASE("A thin detached deletion remains visible below the boundary tolerance", "[non_pad_aperture]") {
    const auto pcb = read_kicad_pcb(header + R"(
(gr_rect (start 1 1) (end 1.000004 2) (fill yes) (layer "F.Paste"))
))");
    const auto reports = verify_non_pad_apertures(pcb, empty_plots());
    const auto& paste = reports.at("F.Paste");
    REQUIRE(paste.status == ApertureStatus::Different);
    REQUIRE(paste.differences.size() == 1);
    CHECK(std::abs(paste.differences[0].area_um2 - 4) < 1e-5);
}

TEST_CASE("The caller can tighten the precision without permitting larger errors", "[non_pad_aperture]") {
    const auto pcb = read_kicad_pcb(header + R"(
(gr_rect (start 1 1) (end 2 2) (fill yes) (layer "F.Mask"))
))");
    auto plots = empty_plots();
    add(plots["F.Mask"], "%ADD10R,1X1*%\nD10*\nX1500001Y-1500000D03*");
    matches(verify_non_pad_apertures(pcb, plots));
    ApertureLimits limits;
    limits.max_tolerance_um = 0;
    const auto reports = verify_non_pad_apertures(pcb, plots, limits);
    const auto& mask = reports.at("F.Mask");
    CHECK(mask.tolerance_um == 0);
    REQUIRE(mask.status == ApertureStatus::Different);
    REQUIRE(mask.differences.size() == 2);
    CHECK(std::abs(mask.differences[0].area_um2 - 1) < 1e-5);
    limits.max_tolerance_um = 100;
    CHECK(verify_non_pad_apertures(pcb, plots, limits).at("F.Mask").tolerance_um == 0.005);
}

TEST_CASE("Conflicting fields and incomplete polygons stay unknown", "[non_pad_aperture]") {
    const auto pcb = read_kicad_pcb(header + R"(
(gr_poly (pts (xy 1) (xy 0 1) (xy 1 0)) (fill yes) (layer "B.Mask"))
(gr_line (start 0 1) (end 0 2) (end 1 2) (width 0.1) (layer "B.Mask"))
(gr_rect (start 0 0) (end 1 1) (stroke (width 0.2)) (width 0.1) (layer "B.Mask"))
(footprint "bad" (layer "B.Cu") (at 2 3 0) (mirror yes)
 (fp_rect (start 1 1) (end 2 2) (fill yes) (layer "B.Mask")))
))");
    const auto reports = verify_non_pad_apertures(pcb, empty_plots());
    matches(reports, "B.Mask");
    REQUIRE(reports.at("B.Mask").status == ApertureStatus::Unknown);
    CHECK(reports.at("B.Mask").unknown.size() == 4);
}

struct PlotFolder {
    fs::path dir = fs::temp_directory_path() / ("kr-apertures-" + std::to_string(std::random_device{}()));
    PlotFolder() { REQUIRE(fs::create_directory(dir)); }
    ~PlotFolder() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    AperturePlots plot(const std::string& text, int decimals) const {
        const auto board = dir / "unit.kicad_pcb";
        std::ofstream(board) << text;
        const auto cmd = "kicad-cli pcb export gerbers --no-protel-ext --precision " + std::to_string(decimals) +
                         " -l F.Mask,B.Mask,F.Paste,B.Paste -o \"" + dir.string() + "\" \"" + board.string() + "\"";
        REQUIRE(krtest::run_cmd_quiet(cmd) == 0);
        AperturePlots plots;
        for (const std::string layer : {"F.Mask", "B.Mask", "F.Paste", "B.Paste"}) {
            auto name = layer;
            name[1] = '_';
            plots[layer] = read_file((dir / ("unit-" + name + ".gbr")).string());
            if (plots[layer].find("KiCad,Pcbnew,10.0.9*") == std::string::npos &&
                plots[layer].find("KiCad,Pcbnew,10.0.9-") == std::string::npos) {
                if (krtest::require_live_kicad()) FAIL("Expected KiCad 10.0.9 plot");
                SKIP("Live aperture test needs KiCad 10.0.9");
            }
        }
        return plots;
    }
};

TEST_CASE("KiCad plots rotated artwork and detects changes on a partly covered back stencil",
          "[non_pad_aperture][live_kicad]") {
    PlotFolder folder;
    if (krtest::run_cmd_quiet("kicad-cli version") != 0) {
        if (krtest::require_live_kicad()) FAIL("KiCad required for live plot test");
        SKIP("KiCad unavailable");
    }
    const std::string base = header + R"(
(footprint "back" (layer "B.Cu") (at 30 40 30)
 (property "Reference" "U1" (at 0 0) (layer "B.SilkS"))
 (solder_mask_margin 0.1) (solder_paste_margin -0.2)
 (fp_poly (pts (xy 1 2) (xy 4 2) (xy 1 4)) (stroke (width 0.2) (type solid)) (fill yes) (layer "B.Mask"))
 (fp_rect (start 5 2) (end 7 3) (stroke (width 0.2) (type solid)) (fill no) (layer "B.Paste"))
 (fp_arc (start 8 2) (mid 9 1) (end 10 2) (stroke (width 0.2) (type solid)) (layer "B.Paste"))
 (fp_circle (center 12 2) (end 13 2) (stroke (width 0.2) (type solid)) (fill no) (layer "B.Paste"))
 (pad "" smd rect (at 0 0 30) (size 2 1) (layers "B.Mask" "B.Paste")))
(footprint "front" (layer "F.Cu") (at 20 30 -35)
 (property "Reference" "P1" (at 0 0) (layer "F.SilkS"))
 (fp_poly (pts (xy 0 2) (xy 4 2) (xy 1 4)) (stroke (width 0) (type solid)) (fill yes) (layer "F.Paste"))
 (fp_line (start 0 5) (end 2 7) (stroke (width 0.2) (type solid)) (layer "F.Mask"))
 (pad "1" smd rect (at 0 0 -35) (size 2 1) (layers "F.Cu" "F.Mask" "F.Paste"))
 (pad "2" smd circle (at 6 0) (size 1 1) (layers "F.Cu" "F.Mask"))
 (pad "3" smd oval (at 9 0 -35) (size 2 1) (layers "F.Cu" "F.Paste"))
 (pad "4" smd roundrect (at 12 0 -35) (size 2 1) (roundrect_rratio 0.25) (layers "F.Cu" "F.Mask")))
(via (at 15 15) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu") (tenting (front no) (back yes)))
(gr_rect (start 1 1) (end 2 3) (stroke (width 0.2) (type solid)) (fill yes) (layer "F.Mask"))
(gr_circle (center 5 5) (end 6 5) (stroke (width 0.2) (type solid)) (fill yes) (layer "F.Mask"))
(gr_circle (center 8 5) (end 9 5) (stroke (width 0.2) (type solid)) (fill no) (layer "F.Mask"))
(gr_arc (start 7 1) (mid 8 2) (end 9 1) (stroke (width 0.2) (type solid)) (layer "F.Paste"))
(gr_line (start 3 1) (end 3 4) (stroke (width 0.2) (type solid)) (layer "F.Paste"))
(gr_poly (pts (xy 3 4) (xy 4 5) (xy 3 6)) (stroke (width 0) (type solid)) (fill yes) (layer "B.Mask"))
(footprint "overlap" (layer "B.Cu") (at 50 50 90)
 (property "Reference" "J2" (at 0 0) (layer "B.SilkS"))
 (pad "" smd rect (at 0 0 90) (size 2 2) (layers "B.Paste"))
)";
    auto variant = [&](const std::string& points) {
        const auto polygon = "(fp_poly (pts " + points + ") (stroke (width 0) (type solid)) (fill yes) (layer \"B.Paste\"))";
        return base + (points.empty() ? "" : polygon) + "))";
    };
    const auto original = variant("(xy -1 0) (xy -1 2) (xy 1 2) (xy 1 0)");
    const auto pcb = read_kicad_pcb(original);
    for (const int digits : {5, 6}) {
        CAPTURE(digits);
        auto check = [&](const std::string& text) {
            auto reports = verify_non_pad_apertures(pcb, folder.plot(text, digits));
            matches(reports, "B.Paste");
            auto& paste = reports.at("B.Paste");
            CHECK(paste.precision_um == (digits == 5 ? 0.01 : 0.001));
            CHECK(paste.status == (text == original ? ApertureStatus::Match : ApertureStatus::Different));
            return paste.differences;
        };
        CHECK(check(original).empty());
        const auto removed = check(variant(""));
        REQUIRE(removed.size() == 1);
        CHECK(removed[0].kind == Kind::Missing);
        CHECK(removed[0].area_um2 == 2000000);
        box_is(removed[0].box_um, 51000, 49000, 52000, 51000);
        REQUIRE(removed[0].sources.size() == 1);
        CHECK(removed[0].sources.at(0).starts_with("J2/fp_poly"));
        const auto moved = check(variant("(xy -0.75 0) (xy -0.75 2) (xy 1.25 2) (xy 1.25 0)"));
        REQUIRE(moved.size() == 2);
        CHECK(moved[0].kind == Kind::Missing);
        box_is(moved[0].box_um, 51000, 50750, 52000, 51000);
        CHECK(moved[1].kind == Kind::Extra);
        box_is(moved[1].box_um, 50000, 48750, 52000, 49000);
        const auto shrunk = check(variant("(xy -1 0) (xy -1 1.7) (xy 1 1.7) (xy 1 0)"));
        REQUIRE(shrunk.size() == 1);
        CHECK(shrunk[0].kind == Kind::Missing);
        box_is(shrunk[0].box_um, 51700, 49000, 52000, 51000);
    }
}
}  // namespace
