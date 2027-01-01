// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "fixtures.hpp"
#include "teardrop_review.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct CliRun {
    int code = -1;
    std::string out;
    std::string err;
};

CliRun run_cli_capture(std::vector<std::string> args) {
    std::ostringstream o, e;
    const int c = run_cli(args, o, e);
    return {c, o.str(), e.str()};
}

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        path = fs::temp_directory_path() /
               ("kr_audit_" + tag + "_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream f(p, std::ios::binary);
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

std::string read_text(const std::string& p) {
    std::ifstream f(fs::path(p), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
}

// Synthetic 4-layer KiCad 8/9/10 board with complete stackup, IC decoupling rails,
// a mounting hole, routed tracks/vias, and optional orphan stub + dangling via.
// When `connect_power_rails` is true, +3V3 and GND are also routed so every multi-pad net is connected.
std::string make_synthetic_audit_pcb(bool include_stub_and_dangling_via = true,
                                     bool include_roundrect_pad = false,
                                     double npth_drill_mm = 3.2,
                                     bool include_far_cap = true,
                                     bool connect_power_rails = true) {
    std::ostringstream o;
    o << "(kicad_pcb\n"
      << "\t(version 20240108)\n"
      << "\t(generator \"pcbnew\")\n"
      << "\t(generator_version \"8.0\")\n"
      << "\t(general (thickness 1.6))\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(1 \"In1.Cu\" power)\n"
      << "\t\t(2 \"In2.Cu\" power)\n"
      << "\t\t(31 \"B.Cu\" signal)\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t)\n"
      << "\t(setup\n"
      << "\t\t(stackup\n"
      << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.4))\n"
      << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.0) (material \"FR4\") (epsilon_r 4.4))\n"
      << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.4))\n"
      << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"GND\")\n"
      << "\t(net 2 \"+3V3\")\n"
      << "\t(net 3 \"+1V8\")\n"
      << "\t(net 4 \"SIG_A\")\n"
      << "\t(gr_rect (start 0 0) (end 50 40) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
      // Active IC U1 (4 pads: +3V3 at (10,10), +1V8 at (10,13), GND at (13,10), SIG_A at (13,13))
      << "\t(footprint \"Test:IC4\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 10 10)\n"
      << "\t\t(property \"Reference\" \"U1\")\n"
      << "\t\t(property \"Value\" \"MCU\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 2 \"+3V3\") (uuid \"11111111-1111-4111-8111-111111111101\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 0 3) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 3 \"+1V8\") (uuid \"11111111-1111-4111-8111-111111111102\"))\n"
      << "\t\t(pad \"3\" thru_hole circle (at 3 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\") (uuid \"11111111-1111-4111-8111-111111111103\"))\n"
      << "\t\t(pad \"4\" " << (include_roundrect_pad ? "smd roundrect" : "thru_hole circle")
      << " (at 3 3) (size 1.6 1.6) " << (include_roundrect_pad ? "(layers \"F.Cu\")" : "(drill 0.8) (layers \"*.Cu\")")
      << " (net 4 \"SIG_A\") (uuid \"11111111-1111-4111-8111-111111111104\"))\n"
      << "\t)\n"
      // Resistor R1 on SIG_A (25,13) and GND (25,17)
      << "\t(footprint \"Test:R2\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 25 13)\n"
      << "\t\t(property \"Reference\" \"R1\")\n"
      << "\t\t(property \"Value\" \"10k\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 4 \"SIG_A\") (uuid \"22222222-2222-4222-8222-222222222201\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 0 4) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\") (uuid \"22222222-2222-4222-8222-222222222202\"))\n"
      << "\t)\n";

    if (include_far_cap) {
        // Distant decoupling cap C1 for +3V3 (>10mm away from U1 pin 1 at (10,10))
        o << "\t(footprint \"Test:C2\"\n"
          << "\t\t(layer \"F.Cu\")\n"
          << "\t\t(at 32 10)\n"
          << "\t\t(property \"Reference\" \"C1\")\n"
          << "\t\t(property \"Value\" \"100nF\")\n"
          << "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.7) (layers \"*.Cu\") (net 2 \"+3V3\") (uuid \"33333333-3333-4333-8333-333333333301\"))\n"
          << "\t\t(pad \"2\" thru_hole circle (at 0 3) (size 1.4 1.4) (drill 0.7) (layers \"*.Cu\") (net 1 \"GND\") (uuid \"33333333-3333-4333-8333-333333333302\"))\n"
          << "\t)\n";
    }

    // Mounting hole H1 with configurable drill diameter
    o << "\t(footprint \"Test:MH\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 45 35)\n"
      << "\t\t(property \"Reference\" \"H1\")\n"
      << "\t\t(property \"Value\" \"M3\")\n"
      << "\t\t(pad \"\" np_thru_hole circle (at 0 0) (size " << npth_drill_mm << " " << npth_drill_mm
      << ") (drill " << npth_drill_mm << ") (layers \"*.Cu\" \"*.Mask\") (uuid \"44444444-4444-4444-8444-444444444401\"))\n"
      << "\t)\n"
      // Connected route on SIG_A from U1:4 (13, 13) -> via (19, 13) -> R1:1 (25, 13)
      << "\t(segment (start 13 13) (end 19 13) (width 0.25) (layer \"F.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555501\"))\n"
      << "\t(via (at 19 13) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555502\"))\n"
      << "\t(segment (start 19 13) (end 25 13) (width 0.25) (layer \"B.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555503\"))\n";

    if (connect_power_rails) {
        // Connect GND pads across the split on In1.Cu via a clean B.Cu route avoiding U1:4 (13,13)
        // and SIG_A's via (19,13), and connect +3V3 on F.Cu.
        o << "\t(segment (start 13 10) (end 16 10) (width 0.3) (layer \"B.Cu\") (net 1) (uuid \"55555555-5555-4555-8555-555555555510\"))\n"
          << "\t(segment (start 16 10) (end 16 17) (width 0.3) (layer \"B.Cu\") (net 1) (uuid \"55555555-5555-4555-8555-555555555515\"))\n"
          << "\t(segment (start 16 17) (end 25 17) (width 0.3) (layer \"B.Cu\") (net 1) (uuid \"55555555-5555-4555-8555-555555555517\"))\n";
        if (include_far_cap) {
            o << "\t(segment (start 25 17) (end 32 17) (width 0.3) (layer \"B.Cu\") (net 1) (uuid \"55555555-5555-4555-8555-555555555511\"))\n"
              << "\t(segment (start 32 17) (end 32 13) (width 0.3) (layer \"B.Cu\") (net 1) (uuid \"55555555-5555-4555-8555-555555555516\"))\n"
              << "\t(segment (start 10 10) (end 10 6) (width 0.3) (layer \"F.Cu\") (net 2) (uuid \"55555555-5555-4555-8555-555555555512\"))\n"
              << "\t(segment (start 10 6) (end 32 6) (width 0.3) (layer \"F.Cu\") (net 2) (uuid \"55555555-5555-4555-8555-555555555513\"))\n"
              << "\t(segment (start 32 6) (end 32 10) (width 0.3) (layer \"F.Cu\") (net 2) (uuid \"55555555-5555-4555-8555-555555555514\"))\n";
        }
    }

    if (include_stub_and_dangling_via) {
        // Orphan stub branching off SIG_A at (16, 13) -> (16, 18) and a dangling via on SIG_A at (40, 20)
        o << "\t(segment (start 16 13) (end 16 18) (width 0.25) (layer \"F.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555504\"))\n"
          << "\t(via (at 40 20) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555505\"))\n";
    }

    // Filled GND plane on In1.Cu with a split void under SIG_A (x in [15..17])
    o << "\t(zone (net 1) (net_name \"GND\") (layer \"In1.Cu\") (uuid \"66666666-6666-4666-8666-666666666601\")\n"
      << "\t\t(polygon (pts (xy 1 1) (xy 15 1) (xy 15 39) (xy 1 39)))\n"
      << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 1 1) (xy 15 1) (xy 15 39) (xy 1 39)))\n"
      << "\t)\n"
      << "\t(zone (net 1) (net_name \"GND\") (layer \"In1.Cu\") (uuid \"66666666-6666-4666-8666-666666666602\")\n"
      << "\t\t(polygon (pts (xy 17 1) (xy 49 1) (xy 49 39) (xy 17 39)))\n"
      << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 17 1) (xy 49 1) (xy 49 39) (xy 17 39)))\n"
      << "\t)\n"
      << ")\n";
    return o.str();
}

std::string make_matching_dsn_and_pcb(std::string& out_pcb,
                                      const std::string& extra_structure = {},
                                      const std::string& wiring = {}) {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}};
    s.extra_structure = extra_structure;
    s.wiring = wiring;
    std::ostringstream o;
    o << "(kicad_pcb\n"
      << "\t(version 20240108)\n"
      << "\t(generator \"pcbnew\")\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(31 \"B.Cu\" signal)\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"A\")\n"
      << "\t(gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
      << "\t(footprint \"Test:THT2\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 5 -5)\n"
      << "\t\t(property \"Reference\" \"R1\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at -2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 0 \"\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"A\"))\n"
      << "\t)\n"
      << "\t(footprint \"Test:THT2\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 15 -5)\n"
      << "\t\t(property \"Reference\" \"R2\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at -2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"A\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 0 \"\"))\n"
      << "\t)\n"
      << ")\n";
    out_pcb = o.str();
    return krtest::make_dsn(s);
}

}  // namespace

TEST_CASE("Inside corners use the material side and original radii", "[fab158][board_audit]") {
    const auto check = [](std::string shapes) {
        return audit_inside_corners(read_kicad_pcb(
            "(kicad_pcb (version 20260206) (generator pcbnew) "
            "(gr_rect (start 0 0) (end 20 20) (layer Edge.Cuts)) " + shapes + ")"), 250);
    };
    const auto square = check("(gr_rect (start 2 2) (end 6 6) (layer Edge.Cuts))");
    REQUIRE(square.findings.size() == 4);
    CHECK(square.findings.front().radius_um == 0);
    CHECK(square.min_radius_um == 250);
    CHECK(square.contours == 2);
    CHECK(square.skipped == 0);

    const auto slot = check(R"(
        (gr_line (start 2 4) (end 8 4) (layer Edge.Cuts))
        (gr_arc (start 2 4) (mid 1.5 4.5) (end 2 5) (layer Edge.Cuts))
        (gr_line (start 2 5) (end 8 5) (layer Edge.Cuts))
        (gr_arc (start 8 5) (mid 8.5 4.5) (end 8 4) (layer Edge.Cuts))
        (gr_circle (center 12 12) (end 12.25 12) (layer Edge.Cuts)))");
    CHECK(slot.checked == 4);
    CHECK(slot.smallest_um == 250);
    CHECK(slot.findings.empty());
    CHECK(slot.skipped == 0);

    const auto notch = check(R"(
        (gr_poly (pts (xy 40 0) (xy 30 0) (xy 30 5) (xy 35 5) (xy 35 10) (xy 40 10))
          (layer Edge.Cuts))
        (gr_line (start 50 0) (end 50 1) (layer Edge.Cuts)))");
    REQUIRE(notch.findings.size() == 1);
    CHECK(notch.findings[0].position_um.x == 35000);
    CHECK(notch.findings[0].position_um.y == 5000);
    CHECK(std::string(notch.status()) == "partial");

    const auto fp = check(R"(
        (footprint "Slot" (layer "F.Cu") (at 10 10 90)
          (fp_rect (start 1 1) (end 2 2) (layer "Edge.Cuts"))
          (pad "" np_thru_hole oval (at 0 0 90) (size 1 0.4) (drill oval 1 0.4) (layers "*.Cu"))))");
    REQUIRE(fp.findings.size() == 6);
    CHECK(fp.findings[0].radius_um == 200);
    CHECK(fp.findings[0].position_um.y == 10500);
}

TEST_CASE("A rounded rectangle and a polygon arc keep their radius in the corner check", "[fab158][board_audit]") {
    const auto check = [](const std::string& shapes, const std::string& outer = "") {
        return audit_inside_corners(read_kicad_pcb(
            "(kicad_pcb (version 20260206) (generator pcbnew) (gr_rect (start 0 0) (end 20 20) " + outer +
            " (layer Edge.Cuts)) " + shapes + ")"), 250);
    };
    // A radius of 2 mm is not four sharp corners.
    const auto cutout = check("(gr_rect (start 5 5) (end 11 10) (radius 2) (layer Edge.Cuts))", "(radius 3)");
    CHECK(cutout.contours == 2);
    CHECK(cutout.checked == 4);
    REQUIRE(cutout.smallest_um);
    CHECK(std::abs(*cutout.smallest_um - 2000) < 1e-6);
    CHECK(cutout.findings.empty());
    CHECK(std::string(cutout.status()) == "complete");

    const auto turned = check(R"((footprint "Slot" (layer "F.Cu") (at 10 10 37)
        (fp_rect (start 3 2) (end -3 -2) (radius 0.1) (layer "Edge.Cuts"))))");
    REQUIRE(turned.findings.size() == 4);
    for (const auto& f : turned.findings) {
        CHECK(std::abs(f.radius_um - 100) < 1e-6);
        CHECK(f.source_kind == "outline_arc");
    }

    // The largest radius is half of the short side, and no line without a length stays in the contour.
    for (const char* end : {"(end 9 9)", "(end 14 9)", "(end 9 14)"}) {
        CAPTURE(end);
        const auto full = check("(gr_rect (start 5 5) " + std::string(end) + " (radius 30) (layer Edge.Cuts))");
        CHECK(full.contours == 2);
        CHECK(full.checked == 4);
        CHECK(full.skipped == 0);
        REQUIRE(full.smallest_um);
        CHECK(std::abs(*full.smallest_um - 2000) < 1e-6);
    }

    // A cutout with two sharp corners and a half circle with a radius of 1 mm.
    const auto poly = check("(gr_poly (pts (xy 5 5) (xy 9 5) (arc (start 9 5) (mid 10 6) (end 9 7)) (xy 5 7)) (layer Edge.Cuts))");
    CHECK(poly.contours == 2);
    CHECK(poly.checked == 3);
    CHECK(poly.findings.size() == 2);
    CHECK(poly.skipped == 0);

    // Text is not a contour. A curve is one, and the audit does not support it.
    const std::string text = "(gr_text \"A\" (at 10 10) (layer Edge.Cuts))";
    CHECK(std::string(check(text).status()) == "complete");
    const auto curve = check("(gr_curve (pts (xy 5 5) (xy 6 6) (xy 7 6) (xy 8 5)) (layer Edge.Cuts))" + text);
    CHECK(curve.skipped == 1);
    CHECK(std::string(curve.status()) == "partial");
}

TEST_CASE("Fabrication advice reports measurements and missing depth", "[fab158][audit_report]") {
    auto pcb = read_kicad_pcb(R"(
        (kicad_pcb (version 20260206) (generator pcbnew) (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
          (setup (stackup (layer "F.Cu" (type "copper")) (layer "B.Cu" (type "copper"))))
          (gr_rect (start 0 0) (end 10 10) (layer Edge.Cuts))
          (gr_circle (center 2 2) (end 2.125 2) (layer Edge.Cuts))
          (via (at 5 5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu")
            (tenting (front none) (back none)))
          (via (at 7 7) (size 0.6) (drill 0.4) (layers "F.Cu" "B.Cu")
            (tenting (front yes) (back yes)))))");
    UnifiedAuditOptions opt;
    opt.fab_drills.max_aspect_ratio = 7;
    opt.board_audit.min_inside_radius_um = 300;
    const auto res = run_unified_board_audit(pcb, nullptr, opt);
    const auto json = format_unified_audit_json(res);
    const auto html = render_unified_audit_html(res);
    CHECK_THAT(json, ContainsSubstring("\"limit\":7.000000,\"worst_ratio\":8.000000"));
    CHECK_THAT(json, ContainsSubstring("\"depth_mm\":1.600000,\"diameter_mm\":0.200000,\"ratio\":8.000000"));
    CHECK_THAT(json, ContainsSubstring("\"limit_mm\":0.3"));
    CHECK_THAT(json, ContainsSubstring("\"radius_mm\":0.125"));
    CHECK_THAT(html, ContainsSubstring("mm = 8.000000</td><td>7.000000"));
    CHECK_THAT(html, ContainsSubstring("0.125000 mm</td><td>0.300000 mm"));
    CHECK(res.read_only);
    TempDir dir("fab158");
    const auto path = dir.write("input.kicad_pcb", pcb.raw_text);
    const auto output = dir.at("advice.json");
    const auto cli = run_cli_capture({"--pcb-in", path, "--audit-json", output,
                                      "--max-drill-aspect", "6", "--min-inside-radius-mm", "0.2"});
    REQUIRE(cli.code == kExitOk);
    CHECK_THAT(read_text(output), ContainsSubstring("\"limit\":6.000000"));
    CHECK_THAT(read_text(output), ContainsSubstring("\"limit_mm\":0.2"));
    CHECK(read_text(path) == pcb.raw_text);
    CHECK(run_cli_capture({"--max-drill-aspect", "0"}).code == kExitUsage);
    CHECK(run_cli_capture({"--min-inside-radius-mm", "nan"}).code == kExitUsage);
    pcb.stackup.has_stackup = false;
    const auto skipped = run_unified_board_audit(pcb, nullptr, opt);
    CHECK_THAT(format_unified_audit_json(skipped), ContainsSubstring("\"status\":\"not_run\",\"checked\":0"));
    CHECK_THAT(render_unified_audit_html(skipped), ContainsSubstring("Drill aspect ratio (not_run)"));
}

TEST_CASE("audit_report: via limits are read-only and use the companion project", "[audit_report][item340]") {
    TempDir dir("stub340");
    const auto source = read_text(KR_SOURCE_DIR "/tests/fixtures/native-stackup-vias-zones.kicad_pcb");
    const auto path = dir.write("input.kicad_pcb", source);
    dir.write("input.kicad_pro", R"({"net_settings":{"netclass_assignments":{"GND":["Fast"]}}})");
    const auto output = dir.at("report.json");
    const auto cli = run_cli_capture({"--pcb-in", path, "--audit-json", output, "--via-stub-class-um", "Fast=175",
                                      "--via-stub-net-um", "SIG=1300", "--backdrill-tolerance-um", "20"});
    INFO(cli.err);
    CHECK_THAT(cli.out, ContainsSubstring("via_stubs=3 (ok, 1 over limit)"));
    CHECK_THAT(read_text(output), ContainsSubstring("\"limit_um\":175,\"comparison\":\"exceeded\""));
    CHECK_THAT(read_text(output), ContainsSubstring("\"limit_um\":1300,\"comparison\":\"within\""));
    CHECK(read_text(path) == source);
}

TEST_CASE("audit_report: moving or removing parts makes a clean board worse",
          "[audit_report][degradation]") {
    // The capacitor can move along both rails without a change to the copper.
    // The test points are on opposite sides. An exchange of positions opens
    // both signals without a short circuit.
    const auto board_text = [](std::optional<int> cap_x, bool exchange = false) {
        std::ostringstream pcb;
        pcb << R"pcb((kicad_pcb (version 20240108) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
          (net 1 "+3V3") (net 2 "GND") (net 3 "A") (net 4 "B")
          (footprint "Test:IC" (layer "F.Cu") (at 5 10) (property "Reference" "U1")
            (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu") (net 1 "+3V3"))
            (pad "2" thru_hole circle (at 0 2) (size 1 1) (drill 0.5) (layers "*.Cu") (net 2 "GND"))
            (pad "3" thru_hole circle (at 0 4) (size 1 1) (drill 0.5) (layers "*.Cu") (net 3 "A"))
            (pad "4" thru_hole circle (at 0 6) (size 1 1) (drill 0.5) (layers "*.Cu") (net 4 "B")))
          (footprint "Test:Power" (layer "F.Cu") (at 30 10) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+3V3"))
            (pad "2" smd rect (at 0 2) (size 1 1) (layers "F.Cu") (net 2 "GND")))
          (footprint "Test:Point" (layer "F.Cu") (at 30 )pcb" << (exchange ? 16 : 14) << R"pcb()
            (property "Reference" "TP1")
            (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 3 "A")))
          (footprint "Test:Point" (layer "B.Cu") (at 30 )pcb" << (exchange ? 14 : 16) << R"pcb()
            (property "Reference" "TP2")
            (pad "1" smd circle (at 0 0) (size 1 1) (layers "B.Cu") (net 4 "B")))
          (segment (start 5 10) (end 30 10) (width 0.4) (layer "F.Cu") (net 1))
          (segment (start 5 12) (end 30 12) (width 0.4) (layer "F.Cu") (net 2))
          (segment (start 5 14) (end 30 14) (width 0.3) (layer "F.Cu") (net 3))
          (segment (start 5 16) (end 30 16) (width 0.3) (layer "B.Cu") (net 4))
        )pcb";
        if (cap_x) {
            pcb << R"pcb((footprint "Test:Cap" (layer "F.Cu") (at )pcb" << *cap_x << R"pcb( 10)
              (property "Reference" "C1") (property "Value" "100nF")
              (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+3V3"))
              (pad "2" smd rect (at 0 2) (size 1 1) (layers "F.Cu") (net 2 "GND")))
            )pcb";
        }
        return pcb.str() + ")";
    };

    // Use distinct output paths so a missing write cannot reuse a previous report.
    int pass = 0;
    const auto cli_reports = [&](const std::string& text, int exit_code) {
        TempDir dir("degradation_" + std::to_string(++pass));
        const auto path = dir.write("board.kicad_pcb", text);
        const auto run = [&](const std::string& threads) {
            const auto json = dir.at(threads + ".json");
            const auto html = dir.at(threads + ".html");
            const auto call = run_cli_capture({"--pcb-in", path, "--audit-board", "--threads", threads,
                                               "--audit-json", json, "--report-html", html});
            INFO(call.err);
            REQUIRE(call.code == exit_code);
            REQUIRE(fs::file_size(json) > 0);
            REQUIRE(fs::file_size(html) > 0);
            return std::pair{read_text(json), read_text(html)};
        };
        const auto serial = run("1");
        CHECK(run("4") == serial);
        CHECK(read_text(path) == text);
        return serial;
    };

    UnifiedAuditOptions options;
    options.strict_decoupling = true;
    const auto intact = read_kicad_pcb(board_text(9));
    const auto original = cli_reports(board_text(9), kExitOk);
    const auto baseline = run_unified_board_audit(intact, nullptr, options);
    REQUIRE(baseline.verdict.verdict == BoardVerdict::CompleteClean);
    REQUIRE(baseline.decoupling.passed());
    REQUIRE(baseline.decoupling.decoupling_caps_found == 1);
    REQUIRE(baseline.decoupling.coupled_ic_supply_pins == 1);

    SECTION("exchange the positions of the test points") {
        const auto before = grade_kicad_pcb(intact, nullptr, options);
        REQUIRE(before.total_connections == 6);
        REQUIRE(before.unrouted_connections == 0);
        const auto shuffled = read_kicad_pcb(board_text(9, true));
        const auto reports = cli_reports(board_text(9, true), kExitPartial);
        CHECK_THAT(reports.first, ContainsSubstring("\"verdict\": \"incomplete\""));
        CHECK_THAT(reports.second, ContainsSubstring(">incomplete</span>"));
        const auto after = grade_kicad_pcb(shuffled, nullptr, options);
        CHECK(after.total_connections == before.total_connections);
        CHECK(after.unrouted_connections == 2);
        CHECK(after.drc_violations == 0);
        const auto partition = extract_connectivity_partition(shuffled);
        for (const auto* signal : {"A", "B"}) {
            const auto& ids = partition.at(signal).component_ids;
            REQUIRE(ids.size() == 2);
            CHECK(ids[0] != ids[1]);
        }
        const auto result = run_unified_board_audit(shuffled, nullptr, options);
        CHECK(result.verdict.verdict == BoardVerdict::Incomplete);
        CHECK(result.decoupling.passed());
    }

    SECTION("move C1 by 15 mm, then remove it") {
        // Without strict checks, both boards must still have complete routes.
        const auto audit = [&](std::optional<int> x) {
            const auto text = board_text(x);
            const auto reports = cli_reports(text, kExitOk);
            const auto strict = run_unified_board_audit(read_kicad_pcb(text), nullptr, options);
            const std::string rule = x ? "decoupling-review.decoupling-too-far" : "decoupling-review.net-uncoupled";
            CHECK_THAT(reports.first, ContainsSubstring(rule));
            CHECK_THAT(reports.second, ContainsSubstring(rule));
            CHECK_THAT(reports.first, ContainsSubstring("\"verdict\": \"complete-clean\""));
            CHECK_THAT(format_unified_audit_json(strict), ContainsSubstring("\"verdict\": \"drc-failed\""));
            CHECK_THAT(render_unified_audit_html(strict), ContainsSubstring(">drc-failed</span>"));
            return strict;
        };
        const auto moved = audit(9 + 15);
        REQUIRE(moved.decoupling.findings.size() == 1);
        const auto& far = moved.decoupling.findings.front();
        CHECK(moved.decoupling.coupled_ic_supply_pins == 0);
        CHECK(far.kind == DecouplingIssueKind::DecouplingTooFar);
        CHECK(far.severity == "major");
        CHECK(far.ic_ref == "U1");
        CHECK(far.pin_number == "1");
        CHECK(far.net_name == "+3V3");
        CHECK(far.nearest_cap_ref == "C1");
        CHECK(far.distance_basis == "euclidean");
        CHECK(far.euclidean_distance_um == 19000.0);
        CHECK(far.threshold_um == 10000.0);
        REQUIRE(moved.verdict.verdict == BoardVerdict::DrcFailed);
        REQUIRE(moved.verdict.exit_code == 3);

        const auto removed = audit(std::nullopt);
        CHECK(removed.decoupling.decoupling_caps_found == 0);
        REQUIRE(removed.decoupling.total_ic_supply_pins_checked == 1);
        REQUIRE(removed.decoupling.findings.size() == 1);
        const auto& missing = removed.decoupling.findings.front();
        CHECK(missing.kind == DecouplingIssueKind::NetUncoupled);
        CHECK(missing.ic_ref == far.ic_ref);
        CHECK(missing.pin_number == far.pin_number);
        CHECK(missing.net_name == far.net_name);
        CHECK(missing.severity == far.severity);
        CHECK(missing.nearest_cap_ref.empty());
        CHECK_FALSE(missing.euclidean_distance_um.has_value());
        CHECK(removed.verdict.verdict == moved.verdict.verdict);
        CHECK(removed.verdict.exit_code == moved.verdict.exit_code);
    }

    CHECK(cli_reports(board_text(9), kExitOk) == original);
    const auto repaired = run_unified_board_audit(read_kicad_pcb(board_text(9)), nullptr, options);
    CHECK(format_unified_audit_json(repaired) == format_unified_audit_json(baseline));
    CHECK(render_unified_audit_html(repaired) == render_unified_audit_html(baseline));
}

TEST_CASE("audit_report: read-only unified audit, strict escalations, and real connectivity verdicts",
          "[audit_report]") {
    SECTION("fully-connected board reports complete-clean with real connection counts") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, false, 4.0, true, true));

        UnifiedAuditOptions opt;
        opt.board_name = "synth_4layer";
        opt.board_audit.impedance_request.target_z0_ohm = 50.0;
        opt.board_audit.impedance_request.target_zdiff_ohm = 100.0;
        SiNetTarget tgt;
        tgt.pattern = "SIG_A";
        tgt.target_ohm = 50.0;
        tgt.tolerance_ohm = 2.0;
        opt.board_audit.si.targets.push_back(tgt);
        opt.fab_drills.max_drill_um = 3000.0;  // triggers on 4.0 mm H1

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(res.schema_version == 1);
        CHECK(res.board_name == "synth_4layer");
        CHECK(res.read_only);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.updated_pcb_text.empty());
        CHECK_FALSE(res.teardrops.has_value());
        CHECK_FALSE(res.hygiene_repair.has_value());
        CHECK(res.gate_history.empty());

        CHECK(res.board_audit.stackup_impedances.size() == 4);
        CHECK(res.board_audit.hygiene.counts.orphan_stubs >= 1);
        CHECK(res.board_audit.hygiene.counts.dangling_vias >= 1);
        CHECK_FALSE(res.fab_drills.passed());
        CHECK(res.fab_drills.violations.size() == 1);
        CHECK_FALSE(res.decoupling.passed());
        CHECK(res.decoupling.uncoupled_rail_findings >= 1);
        CHECK(res.decoupling.distant_decoupling_findings >= 1);
        CHECK(res.board_audit.si.audited_net_count >= 1);

        CHECK(res.verdict.verdict == BoardVerdict::CompleteClean);
        CHECK(res.verdict.exit_code == 0);
        CHECK_THAT(res.verdict.summary, !ContainsSubstring("0/0 connections"));
        std::string reasons_joined;
        for (const auto& r : res.verdict.reasons) reasons_joined += r + ";";
        CHECK_THAT(reasons_joined, ContainsSubstring("fab_drill_violations=1"));
        CHECK_THAT(reasons_joined, ContainsSubstring("decoupling_findings="));
        CHECK_THAT(reasons_joined, ContainsSubstring("hygiene_findings="));

        const auto json = format_unified_audit_json(res);
        const auto html = render_unified_audit_html(res);
        for (const std::string rule : {"fab-rules.max-drill", "decoupling-review.net-uncoupled",
                                       "decoupling-review.decoupling-too-far"}) {
            CHECK_THAT(json, ContainsSubstring("\"rule_id\":\"" + rule + "\""));
            CHECK_THAT(html, ContainsSubstring("<td><code>" + rule + "</code></td>"));
        }

        // Strict fab drills and strict decoupling escalate to DrcFailed (exit 3)
        opt.strict_fab_drills = true;
        opt.strict_decoupling = true;
        const UnifiedAuditResult strict_res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(strict_res.verdict.verdict == BoardVerdict::DrcFailed);
        CHECK(strict_res.verdict.exit_code == kExitDrcFailed);
    }

    // Regression for PR #247 finding #2: standalone disconnected PCB must report Incomplete (exit 2)
    SECTION("disconnected standalone PCB reports incomplete (exit 2) instead of 0/0 complete-clean") {
        const std::string disconnected_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"OPEN_NET\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"OPEN_NET\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 15 5) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"OPEN_NET\")))\n"
            ")\n";
        const KiCadPcb pcb = read_kicad_pcb(disconnected_pcb);
        UnifiedAuditOptions opt;
        opt.board_name = "disconnected";
        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(res.verdict.verdict == BoardVerdict::Incomplete);
        CHECK(res.verdict.exit_code == kExitPartial);
        CHECK_THAT(res.verdict.summary, ContainsSubstring("1 unrouted"));
    }
}

TEST_CASE("audit_report: exact zero-gap contact tolerance, routed arcs, and monotonic 16->17 pad pairs",
          "[audit_report]") {
    // Regression for PR #247 finding #5: 1 um air gap between two 200 um tracks must NOT unite them
    SECTION("1 um air gap between 200 um tracks is graded disconnected; 0 um touch is connected") {
        auto make_gap_pcb = [](double y2_mm) {
            std::ostringstream o;
            o << "(kicad_pcb\n"
              << "\t(version 20240108)\n"
              << "\t(layers (0 \"F.Cu\" signal))\n"
              << "\t(net 0 \"\") (net 1 \"N1\")\n"
              << "\t(footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"R1\")\n"
              << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"N1\")))\n"
              << "\t(footprint \"T:P\" (layer \"F.Cu\") (at 15 " << y2_mm << ") (property \"Reference\" \"R2\")\n"
              << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"N1\")))\n"
              << "\t(segment (start 5 5) (end 12 5) (width 0.2) (layer \"F.Cu\") (net 1))\n"
              << "\t(segment (start 8 " << y2_mm << ") (end 15 " << y2_mm << ") (width 0.2) (layer \"F.Cu\") (net 1))\n"
              << ")\n";
            return o.str();
        };
        // Centerlines 201 um apart -> 1 um air gap between two 200 um tracks -> MUST be disconnected!
        const BoardGrade gap_grade = grade_kicad_pcb(read_kicad_pcb(make_gap_pcb(5.201)));
        CHECK(gap_grade.total_connections == 1);
        CHECK(gap_grade.routed_connections == 0);
        CHECK(gap_grade.unrouted_connections == 1);
        CHECK(gap_grade.connected_pair_ids.empty());

        // Centerlines exactly 200 um apart -> zero gap physical contact -> connected
        const BoardGrade touch_grade = grade_kicad_pcb(read_kicad_pcb(make_gap_pcb(5.200)));
        CHECK(touch_grade.routed_connections == 1);
        CHECK(touch_grade.unrouted_connections == 0);
        CHECK(touch_grade.connected_pair_ids.size() == 1);
    }

    // Regression for PR #247 finding #8: routed copper (arc ...) counts in connectivity and wirelength
    SECTION("routed copper arc connects pads and contributes to total_wirelength_um") {
        // Semicircle arc of radius 5 mm from (10, 10) through (15, 5) to (20, 10) -> length = pi * 5 mm ~= 15707.96 um
        const std::string arc_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"ARC_NET\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"ARC_NET\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"ARC_NET\")))\n"
            "\t(arc (start 10 10) (mid 15 5) (end 20 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"arc-1\"))\n"
            ")\n";
        const KiCadPcb pcb = read_kicad_pcb(arc_pcb);
        const BoardGrade g = grade_kicad_pcb(pcb);
        CHECK(g.total_connections == 1);
        CHECK(g.routed_connections == 1);
        CHECK(g.unrouted_connections == 0);
        CHECK(std::abs(g.total_wirelength_um - 5000 * std::acos(-1.0)) < 1e-6);

        const UnifiedAuditResult res = run_unified_board_audit(pcb);
        CHECK(res.verdict.verdict == BoardVerdict::CompleteClean);
        CHECK(res.verdict.exit_code == 0);
    }

    // Regression for PR #247 finding #6: strictly monotonic connected_pair_ids across 16 -> 17 pad growth
    SECTION("growing a 16-pad component to 17 pads preserves all 120 baseline pairs and is accepted; splitting is rejected") {
        auto make_n_pad_pcb = [](int n_connected_prefix, bool also_join_last_two) {
            std::ostringstream o;
            o << "(kicad_pcb\n"
              << "\t(version 20240108)\n"
              << "\t(layers (0 \"F.Cu\" signal))\n"
              << "\t(net 0 \"\") (net 1 \"BUS\")\n"
              << "\t(footprint \"T:H18\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"J1\")\n";
            for (int i = 0; i < 18; ++i) {
                o << "\t\t(pad \"" << (i + 1) << "\" smd circle (at " << (i * 2)
                  << " 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"BUS\"))\n";
            }
            o << "\t)\n";
            for (int i = 0; i + 1 < n_connected_prefix; ++i) {
                o << "\t(segment (start " << (i * 2) << " 0) (end " << ((i + 1) * 2)
                  << " 0) (width 0.25) (layer \"F.Cu\") (net 1))\n";
            }
            if (also_join_last_two) {
                o << "\t(segment (start 32 0) (end 34 0) (width 0.25) (layer \"F.Cu\") (net 1))\n";
            }
            o << ")\n";
            return o.str();
        };

        KiCadPcb state = read_kicad_pcb(make_n_pad_pcb(16, false));
        auto grade_fn = [](const KiCadPcb& p) { return grade_kicad_pcb(p); };
        const BoardGrade g16 = grade_fn(state);
        CHECK(g16.connected_pair_ids.size() == 120);  // C(16, 2)
        CHECK(g16.unrouted_connections == 2);

        // Grow 16-pad component -> 17-pad component: MUST BE ACCEPTED!
        ImprovementGate gate(GatePolicy{});
        const GateDecisionRecord rec_grow = gate.run_step(
            "grow_16_to_17",
            state,
            [&](KiCadPcb& p) { p = read_kicad_pcb(make_n_pad_pcb(17, false)); },
            grade_fn);
        CHECK(rec_grow.accepted);
        CHECK_FALSE(rec_grow.rolled_back);
        CHECK(rec_grow.after.connected_pair_ids.size() == 136);  // C(17, 2)
        CHECK(rec_grow.after.unrouted_connections == 1);

        // Now break pad 17 off while joining 17<->18? Instead break 16<->17 while joining 17<->18:
        // aggregate unrouted_connections stays 1, but previously connected pairs (1..16 <-> 17) break -> REJECTED!
        const GateDecisionRecord rec_split = gate.run_step(
            "split_17_component",
            state,
            [&](KiCadPcb& p) { p = read_kicad_pcb(make_n_pad_pcb(16, true)); },
            grade_fn);
        CHECK_FALSE(rec_split.accepted);
        CHECK(rec_split.rolled_back);
        CHECK_THAT(rec_split.reason, ContainsSubstring("broke previously connected pair"));
    }
}

TEST_CASE("audit_report: gated hygiene repair acceptance, no-op, refusal, and rollback", "[audit_report]") {
    SECTION("accepts safe orphan-stub and dangling-via cleanup and re-audits winning copper") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, false, 3.0, true, true));
        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_accept";
        opt.apply_hygiene_repairs = true;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        REQUIRE(res.hygiene_repair.has_value());
        CHECK_FALSE(res.hygiene_repair->refused);
        CHECK(res.hygiene_repair->removed_stub_segments == 1);
        CHECK(res.hygiene_repair->removed_dangling_vias == 1);
        CHECK(res.pcb_modified);
        CHECK_FALSE(res.read_only);
        CHECK_FALSE(res.updated_pcb_text.empty());
        REQUIRE(res.gate_history.size() == 1);
        CHECK(res.gate_history[0].step_name == "hygiene_repair");
        CHECK(res.gate_history[0].accepted);
        CHECK_FALSE(res.gate_history[0].rolled_back);
        CHECK(res.gate_history[0].after.objective_score < res.gate_history[0].before.objective_score);
        CHECK(res.board_audit.hygiene.counts.orphan_stubs == 0);
        CHECK(res.board_audit.hygiene.counts.dangling_vias == 0);
    }

    SECTION("no-op when board has no orphan stubs or dangling vias") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(false, false, 3.0, true, true));
        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_noop";
        opt.apply_hygiene_repairs = true;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.updated_pcb_text.empty());
        REQUIRE(res.gate_history.size() == 1);
        CHECK_FALSE(res.gate_history[0].accepted);
        CHECK_FALSE(res.gate_history[0].rolled_back);
        CHECK_THAT(res.gate_history[0].reason, ContainsSubstring("no-op"));
        const std::string noop_json = format_unified_audit_json(res);
        const std::string noop_html = render_unified_audit_html(res);
        CHECK_THAT(noop_json, ContainsSubstring("\"rolled_back\":false"));
        CHECK_THAT(noop_html, ContainsSubstring("REJECTED"));
        CHECK_THAT(noop_html, !ContainsSubstring("ROLLED BACK"));
    }

    SECTION("refusal on unsupported pad shape keeps PCB unmodified and reports REJECTED (not ROLLED BACK)") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, true, 3.0, true, true));
        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_refuse";
        opt.apply_hygiene_repairs = true;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        REQUIRE(res.hygiene_repair.has_value());
        CHECK(res.hygiene_repair->refused);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.updated_pcb_text.empty());
        REQUIRE(res.gate_history.size() == 1);
        CHECK_FALSE(res.gate_history[0].accepted);
        CHECK_FALSE(res.gate_history[0].rolled_back);
        CHECK_THAT(res.gate_history[0].reason, ContainsSubstring("refused:"));
        const std::string ref_json = format_unified_audit_json(res);
        const std::string ref_html = render_unified_audit_html(res);
        CHECK_THAT(ref_json, ContainsSubstring("\"rolled_back\":false"));
        CHECK_THAT(ref_html, ContainsSubstring("REJECTED"));
        CHECK_THAT(ref_html, !ContainsSubstring("ROLLED BACK"));
    }

    SECTION("ImprovementGate rolls back a regressing mutation that breaks connectivity") {
        const std::string raw = make_synthetic_audit_pcb(false, false, 3.0, false, true);
        KiCadPcb state = read_kicad_pcb(raw);
        UnifiedAuditOptions opt;
        opt.strict_fab_drills = true;
        opt.strict_decoupling = true;
        auto grade_fn = [&](const KiCadPcb& p) { return grade_kicad_pcb(p, nullptr, opt); };

        const BoardGrade baseline = grade_fn(state);
        CHECK(baseline.routed_connections >= 1);
        CHECK_FALSE(baseline.connected_pair_ids.empty());
        const std::size_t orig_seg_count = state.segments.size();

        ImprovementGate gate(GatePolicy{});
        const GateDecisionRecord rec = gate.run_step(
            "bad_break_route",
            state,
            [](KiCadPcb& p) { p.segments.clear(); },
            grade_fn);

        CHECK_FALSE(rec.accepted);
        CHECK(rec.rolled_back);
        CHECK(state.segments.size() == orig_seg_count);
    }
}

TEST_CASE("audit_report: gated teardrops, DRU disallow rollback, and clean rollback reporting",
          "[audit_report]") {
    SECTION("combined hygiene + teardrops accepted and idempotent") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, false, 3.0, true, true));

        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_plus_teardrops";
        opt.apply_hygiene_repairs = true;
        opt.apply_teardrops = true;
        opt.board_audit.impedance_request.target_z0_ohm = 50.0;
        opt.board_audit.impedance_request.target_zdiff_ohm = 100.0;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        REQUIRE(res.hygiene_repair.has_value());
        REQUIRE(res.teardrops.has_value());
        CHECK(res.teardrops->teardrops_generated > 0);
        CHECK(res.pcb_modified);
        CHECK_FALSE(res.read_only);
        CHECK_THAT(res.updated_pcb_text, ContainsSubstring("$teardrop_padvia$"));
        CHECK_THAT(res.updated_pcb_text, ContainsSubstring("(type padvia)"));
        REQUIRE(res.gate_history.size() == 2);
        CHECK(res.gate_history[0].step_name == "hygiene_repair");
        CHECK(res.gate_history[0].accepted);
        CHECK(res.gate_history[1].step_name == "add_teardrops");
        CHECK(res.gate_history[1].accepted);

        // Re-running teardrops on the already-teardropped PCB is idempotent (no-op)
        const KiCadPcb second_pcb = read_kicad_pcb(res.updated_pcb_text);
        UnifiedAuditOptions opt2;
        opt2.board_name = "teardrops_idempotent";
        opt2.apply_teardrops = true;
        const UnifiedAuditResult res2 = run_unified_board_audit(second_pcb, nullptr, opt2);
        REQUIRE(res2.teardrops.has_value());
        CHECK(res2.teardrops->teardrops_generated == 0);
        CHECK_FALSE(res2.pcb_modified);
        REQUIRE(res2.gate_history.size() == 1);
        CHECK_THAT(res2.gate_history[0].reason, ContainsSubstring("no-op"));
    }

    // Regression for PR #247 findings #1 & #9: .kicad_dru disallowing zones causes ImprovementGate
    // to reject & roll back add_teardrops AND omit discarded teardrop counts/UUIDs from res/JSON/HTML!
    SECTION("DRU rule disallowing zones rolls back teardrops and does not publish discarded counts/UUIDs") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(false, false, 3.0, false, true));

        UnifiedAuditOptions opt;
        opt.board_name = "dru_disallow_zones";
        opt.apply_teardrops = true;
        opt.raw_dru_text =
            "(version 1)\n"
            "(rule \"no_fcu_zones\"\n"
            "  (layer F.Cu)\n"
            "  (constraint disallow zone)\n"
            ")\n";

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.read_only);
        CHECK(res.updated_pcb_text.empty());
        // Gate rejected and rolled back!
        REQUIRE(res.gate_history.size() == 1);
        CHECK(res.gate_history[0].step_name == "add_teardrops");
        CHECK_FALSE(res.gate_history[0].accepted);
        CHECK(res.gate_history[0].rolled_back);
        CHECK(res.gate_history[0].after.drc_violations > res.gate_history[0].before.drc_violations);
        CHECK_THAT(res.gate_history[0].reason, ContainsSubstring("introduced new DRC violation"));
        // Discarded teardrop counts/UUIDs MUST NOT be published into res, JSON, or HTML!
        CHECK_FALSE(res.teardrops.has_value());
        const std::string json = format_unified_audit_json(res);
        const std::string html = render_unified_audit_html(res);
        CHECK_THAT(json, ContainsSubstring("\"teardrops\": null"));
        CHECK_THAT(json, !ContainsSubstring("\"teardrops_generated\""));
        CHECK_THAT(html, ContainsSubstring("ROLLED BACK"));
        CHECK_THAT(html, ContainsSubstring("No teardrop edits applied."));
    }
}

TEST_CASE("audit_report: JSON escaping, NaN/Inf safety, total-order sorting, and HTML XSS/self-containment",
          "[audit_report]") {
    UnifiedAuditResult res;
    res.board_name = "Board <script>alert('x')</script> & \"quote\"\t\n\r\b\f\x01";
    res.read_only = false;
    res.pcb_modified = true;

    StackupLayerImpedanceSummary s1;
    s1.layer = "F.Cu";
    s1.topology = ImpedanceTopology::Microstrip;
    s1.stackup_ready = true;
    ImpedanceInverseResult inv_se;
    inv_se.ok = true;
    inv_se.equation_id = "Hammerstad-Jensen-1980";
    inv_se.target_ohm = 50.0;
    inv_se.solved_width_um = 300.0;
    inv_se.achieved_ohm = 50.01;
    inv_se.delay_ps_per_mm = 6.12;
    inv_se.epsilon_eff = 3.38;
    s1.single_ended = inv_se;
    ImpedanceInverseResult inv_diff;
    inv_diff.ok = false;
    inv_diff.refusal_reason = "target <out> of range";
    inv_diff.target_ohm = std::numeric_limits<double>::quiet_NaN();
    inv_diff.achieved_ohm = std::numeric_limits<double>::infinity();
    inv_diff.error_ohm = -0.0;
    s1.differential = inv_diff;
    res.board_audit.stackup_impedances.push_back(s1);

    StackupLayerImpedanceSummary s2;
    s2.layer = "B.Cu";
    s2.topology = ImpedanceTopology::Unknown;
    s2.stackup_ready = false;
    s2.refusal_reason = "missing dielectric <er>";
    s2.missing_fields = {"epsilon_r", "dielectric_thickness"};
    res.board_audit.stackup_impedances.push_back(s2);

    res.board_audit.si.check_impedance = CheckStatus::Fail;
    res.board_audit.si.check_reference_planes = CheckStatus::Fail;
    res.board_audit.si.check_return_vias = CheckStatus::Fail;
    res.board_audit.si.impedance_unavailable_reasons = {"reason B", "reason A"};

    ImpedanceDeviationFinding d1;
    d1.net_name = "NET_B<1>";
    d1.layer = "F.Cu";
    d1.width_um = 200.0;
    d1.measured_ohm = 62.5;
    d1.target_ohm = 50.0;
    d1.deviation_ohm = 12.5;
    d1.equation_id = "HJ";
    d1.reason = "too high & narrow";
    ImpedanceDeviationFinding d2 = d1;
    d2.net_name = "NET_A";
    d2.is_differential = true;
    d2.gap_um = 150.0;
    res.board_audit.si.impedance_deviations = {d1, d2};

    ReferencePlaneSplitFinding sp;
    sp.net_name = "CLK<0>";
    sp.signal_layer = "F.Cu";
    sp.reference_layer = "In1.Cu";
    sp.kind = ReferenceSplitKind::PlaneVoid;
    sp.start_um = {1000.0, 2000.0};
    sp.end_um = {3000.0, 2000.0};
    sp.gap_length_um = 2000.0;
    sp.reason = "void";
    res.board_audit.si.reference_splits.push_back(sp);

    ReturnViaFinding rv;
    rv.net_name = "CLK<0>";
    rv.from_layer = "F.Cu";
    rv.to_layer = "B.Cu";
    rv.from_ref_layer = "In1.Cu";
    rv.to_ref_layer = "In2.Cu";
    rv.via_pos_um = {5000.0, 5000.0};
    rv.nearest_return_via_um = 4100.0;
    rv.max_allowed_um = 2500.0;
    rv.reason = "return via too far";
    res.board_audit.si.return_via_findings.push_back(rv);

    HygieneFinding hf;
    hf.kind = HygieneKind::AcuteAcidTrap;
    hf.severity = "warning";
    hf.net_name = "SIG<X>";
    hf.layer = "F.Cu";
    hf.pos_um = {1000.0, 1000.0};
    hf.measured_value = 45.0;
    hf.threshold_value = 89.5;
    hf.reference = "U1:1";
    hf.reason = "acute <90 deg>";
    res.board_audit.hygiene.counts.acute_acid_traps = 1;
    res.board_audit.hygiene.findings.push_back(hf);

    HygieneRepairResult hr;
    hr.refused = true;
    hr.refusal_reason = "arc present";
    res.hygiene_repair = hr;

    FabDrillViolation fv;
    fv.rule_id = "fab-rules.max-drill";
    fv.entity_kind = DrillEntityKind::NpthPad;
    fv.footprint_ref = "H1<bad>";
    fv.pad_number = "1";
    fv.drill_um = 7000.0;
    fv.limit_um = 6300.0;
    fv.message = "drill > max";
    res.fab_drills.total_drills_checked = 1;
    res.fab_drills.violations.push_back(fv);

    DecouplingFinding df;
    df.rule_id = "decoupling-review.net-uncoupled";
    df.ic_ref = "U1";
    df.pin_number = "1";
    df.net_name = "+3V3";
    df.threshold_um = 10000.0;
    df.distance_basis = "none";
    df.message = "uncoupled";
    res.decoupling.findings.push_back(df);

    // Regression for PR #247 finding #7: two skipped junctions identical except clearance & detail
    TeardropPlanResult td;
    td.junctions_evaluated = 3;
    td.teardrops_generated = 1;
    td.pad_teardrops_generated = 1;
    td.skipped_for_clearance = 2;
    GeneratedTeardrop gtd;
    gtd.anchor_kind = TeardropAnchorKind::Pad;
    gtd.footprint_ref = "U1";
    gtd.pad_number = "1";
    gtd.net_name = "+3V3";
    gtd.layer = "F.Cu";
    gtd.zone_uuid = "uuid-1";
    gtd.length_um = 500.0;
    gtd.base_width_um = 800.0;
    td.generated.push_back(gtd);
    SkippedTeardropJunction sk_a;
    sk_a.anchor_kind = TeardropAnchorKind::Pad;
    sk_a.footprint_ref = "U1";
    sk_a.pad_number = "2";
    sk_a.net_name = "SIG";
    sk_a.layer = "B.Cu";
    sk_a.anchor_pos_um = {1000.0, 1000.0};
    sk_a.reason = TeardropSkipReason::ClearanceForeignPad;
    sk_a.required_clearance_um = 210.0;
    sk_a.observed_clearance_um = 120.0;
    sk_a.detail = "detail A <pad>";
    SkippedTeardropJunction sk_b = sk_a;
    sk_b.observed_clearance_um = 150.0;
    sk_b.detail = "detail B <pad>";
    td.skipped = {sk_b, sk_a};
    res.teardrops = td;

    GateDecisionRecord g_acc;
    g_acc.step_name = "hygiene_repair";
    g_acc.accepted = true;
    g_acc.reason = "accepted";
    GateDecisionRecord g_rb;
    g_rb.step_name = "bad_step";
    g_rb.accepted = false;
    g_rb.rolled_back = true;
    g_rb.reason = "rolled back <test>";
    res.gate_history = {g_acc, g_rb};

    BoardVerdictInput incomplete;
    incomplete.total_connections = 4;
    incomplete.routed_connections = 3;
    incomplete.unrouted_connections = 1;
    auto failed = incomplete;
    failed.drc_violations = 1;
    res.verdict = classify_board_verdict(failed);

    const std::string json_ba = format_unified_audit_json(res);
    const std::string html_ba = render_unified_audit_html(res);
    for (const char* marker : {"prefers-color-scheme:dark", "prefers-color-scheme: light",
                               "prefers-contrast: more", "forced-colors: active", ":focus-visible",
                               "prefers-reduced-motion: reduce", "role=\"status\" aria-live=\"polite\""}) {
        CHECK_THAT(html_ba, ContainsSubstring(marker));
    }

    // Reverse skipped input order -> MUST produce byte-identical JSON and HTML!
    res.teardrops->skipped = {sk_a, sk_b};
    CHECK(format_unified_audit_json(res) == json_ba);
    CHECK(render_unified_audit_html(res) == html_ba);
    CHECK(json_ba.find("detail A <pad>") < json_ba.find("detail B <pad>"));

    CHECK_THAT(json_ba, ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(json_ba, ContainsSubstring("\\u0001"));
    CHECK_THAT(json_ba, ContainsSubstring("\\t\\n\\r\\b\\f"));
    CHECK_THAT(json_ba, ContainsSubstring("\"target_ohm\":null"));
    CHECK_THAT(json_ba, ContainsSubstring("\"achieved_ohm\":null"));
    CHECK_THAT(json_ba, !ContainsSubstring("nan"));
    CHECK_THAT(json_ba, !ContainsSubstring("inf"));
    CHECK(json_ba.find("\"NET_A\"") < json_ba.find("\"NET_B<1>\""));

    CHECK_THAT(html_ba, ContainsSubstring("<!DOCTYPE html>"));
    CHECK_THAT(html_ba, ContainsSubstring("badge-failed"));
    CHECK_THAT(html_ba, ContainsSubstring("&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt;"));
    CHECK_THAT(html_ba, ContainsSubstring("&amp; &quot;quote&quot;"));
    CHECK_THAT(html_ba, !ContainsSubstring("<script>"));
    CHECK_THAT(html_ba, !ContainsSubstring("http://"));
    CHECK_THAT(html_ba, !ContainsSubstring("https://"));
    CHECK_THAT(html_ba, ContainsSubstring("ROLLED BACK"));
    CHECK_THAT(html_ba, ContainsSubstring("ACCEPTED"));
    CHECK_THAT(html_ba, ContainsSubstring("Hammerstad-Jensen-1980"));

    BoardVerdictInput clean;
    clean.total_connections = clean.routed_connections = 4;
    res.verdict = classify_board_verdict(clean);
    CHECK_THAT(render_unified_audit_html(res), ContainsSubstring("badge-clean"));
    auto relaxed = clean;
    relaxed.used_fab_floor_escalation = true;
    relaxed.escalated_nets = {"N1"};
    relaxed.rule_checks.requested = FabTier::Advanced;
    relaxed.rule_checks.original_kicad_violations = 0;
    res.verdict = classify_board_verdict(relaxed);
    CHECK(res.verdict.verdict == BoardVerdict::CompleteEscalated);
    CHECK_THAT(render_unified_audit_html(res), ContainsSubstring("badge-escalated"));
    res.verdict = classify_board_verdict(incomplete);
    CHECK_THAT(render_unified_audit_html(res), ContainsSubstring("badge-incomplete"));
}

TEST_CASE("audit_report: CLI validation, companion-file protection, standalone & post-route modes",
          "[audit_report][cli]") {
    TempDir d("cli");
    const std::string pcb_path = d.write("board.kicad_pcb", make_synthetic_audit_pcb(true, false, 4.0, true, true));
    const std::string pro_path = d.write("board.kicad_pro", "{\"board\": {}}");
    const std::string dru_path = d.write("board.kicad_dru", "(version 1)\n");
    const std::string cur_path = d.write("currents.json", "{\"nets\": {}}");

    SECTION("strict CLI argument validation including companion .kicad_pro/.kicad_dru/--currents-file protection") {
        CHECK(run_cli_capture({"--audit-board"}).code == kExitUsage);
        CHECK(run_cli_capture({"--audit-json"}).code == kExitUsage);
        CHECK(run_cli_capture({"--report-html"}).code == kExitUsage);
        CHECK(run_cli_capture({"--add-teardrops", "--pcb-in", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--repair-hygiene", "--pcb-in", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "0"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "-2.5"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "nan"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "inf"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", d.at("wrong.dsn"), "--audit-board"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--pcb-out", d.at("out.ses"), "--add-teardrops"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--pcb-out", pcb_path, "--add-teardrops"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-json", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--report-html", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-json", d.at("same.out"), "--report-html", d.at("same.out")}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-board", "--output", d.at("x.ses")}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", d.at("missing.kicad_pcb"), "--audit-board"}).code == kExitError);

        // Regression for PR #247 finding #3: protect companion .kicad_pro, .kicad_dru, and --currents-file
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-json", pro_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--report-html", dru_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--currents-file", cur_path, "--audit-json", cur_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--currents-file", cur_path, "--report-html", cur_path}).code == kExitUsage);
        CHECK(read_text(pro_path) == "{\"board\": {}}");
        CHECK(read_text(dru_path) == "(version 1)\n");
        CHECK(read_text(cur_path) == "{\"nets\": {}}");
    }

    // Regression for PR #247 finding #10: whole-board SI ref-plane audit checks ordinary single-ended nets in CLI
    SECTION("standalone read-only audit reports single-ended ref-plane split and is byte-identical") {
        const std::string j1 = d.at("a1.json");
        const std::string h1 = d.at("a1.html");
        const std::string j2 = d.at("a2.json");
        const std::string h2 = d.at("a2.html");

        const CliRun r1 = run_cli_capture({"--pcb-in", pcb_path, "--audit-board", "--max-drill-mm", "3.0",
                                           "--audit-json", j1, "--report-html", h1});
        INFO(r1.err);
        CHECK(r1.code == kExitOk);
        CHECK_THAT(r1.out, ContainsSubstring("audit board: verdict=complete-clean"));
        CHECK_THAT(r1.out, ContainsSubstring("fab_drills=1"));
        const std::string j1_text = read_text(j1);
        CHECK_THAT(j1_text, ContainsSubstring("\"net\":\"SIG_A\""));
        CHECK_THAT(j1_text, ContainsSubstring("\"reference_layer\":\"In1.Cu\""));

        const CliRun r2 = run_cli_capture({"--pcb-in", pcb_path, "--audit-board", "--max-drill-mm", "3.0",
                                           "--audit-json", j2, "--report-html", h2});
        CHECK(r2.code == kExitOk);
        CHECK(j1_text == read_text(j2));
        CHECK(read_text(h1) == read_text(h2));
    }

    SECTION("standalone gated hygiene repair + teardrops") {
        const std::string out_pcb = d.at("out.kicad_pcb");
        const std::string out_json = d.at("out.json");
        const std::string out_html = d.at("out.html");
        const CliRun r = run_cli_capture({"--pcb-in", pcb_path, "--pcb-out", out_pcb,
                                          "--repair-hygiene", "--add-teardrops",
                                          "--audit-json", out_json, "--report-html", out_html});
        INFO(r.err);
        CHECK(r.code == kExitOk);
        CHECK_THAT(r.out, ContainsSubstring("hygiene_removed=2"));
        CHECK_THAT(r.out, ContainsSubstring("teardrops="));
        CHECK_THAT(read_text(out_pcb), ContainsSubstring("$teardrop_padvia$"));
        CHECK_THAT(read_text(out_pcb), ContainsSubstring("(type padvia)"));
        CHECK_THAT(read_text(out_json), ContainsSubstring("\"pcb_modified\": true"));
        CHECK_THAT(read_text(out_html), ContainsSubstring("ACCEPTED"));
    }

    SECTION("post-route mode keeps default .ses byte-identical and writes audited PCB") {
        std::string match_pcb_text;
        const std::string dsn_path = d.write("pair.dsn", make_matching_dsn_and_pcb(match_pcb_text));
        const std::string match_pcb_path = d.write("pair.kicad_pcb", match_pcb_text);

        const std::string ses_base = d.at("base.ses");
        const CliRun r_base = run_cli_capture({"--input", dsn_path, "--output", ses_base});
        REQUIRE(r_base.code == kExitOk);

        const std::string ses_post = d.at("post.ses");
        const std::string pcb_post = d.at("post.kicad_pcb");
        const std::string json_post = d.at("post.json");
        const std::string html_post = d.at("post.html");
        const CliRun r_post = run_cli_capture({
            "--input", dsn_path, "--output", ses_post,
            "--pcb-in", match_pcb_path, "--pcb-out", pcb_post,
            "--audit-board", "--add-teardrops", "--repair-hygiene",
            "--audit-json", json_post, "--report-html", html_post,
        });
        INFO(r_post.err);
        CHECK(r_post.code == kExitOk);
        CHECK_THAT(r_post.out, ContainsSubstring("audit pair: verdict=complete-clean"));
        CHECK_THAT(read_text(pcb_post), ContainsSubstring("$teardrop_padvia$"));
        CHECK_THAT(read_text(pcb_post), ContainsSubstring("(type padvia)"));
        CHECK_THAT(read_text(json_post), ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(read_text(html_post), ContainsSubstring("<!DOCTYPE html>"));

        auto strip_ses_name = [](std::string s) {
            const auto p = s.find('\n');
            return p == std::string::npos ? s : s.substr(p + 1);
        };
        CHECK(strip_ses_name(read_text(ses_base)) == strip_ses_name(read_text(ses_post)));

        // Post-route read-only mode without --pcb-out
        const std::string ses_ro = d.at("ro.ses");
        const std::string json_ro = d.at("ro.json");
        const CliRun r_ro = run_cli_capture({
            "--input", dsn_path, "--output", ses_ro,
            "--pcb-in", match_pcb_path, "--audit-board", "--audit-json", json_ro,
        });
        INFO(r_ro.err);
        CHECK(r_ro.code == kExitOk);
        CHECK_THAT(read_text(json_ro), ContainsSubstring("\"read_only\": true"));
    }

    // Regression for PR #247 findings #11 & #14: incomplete post-route run returns non-overlapping
    // kExitPartial (2) in BOTH audit and legacy modes, matching JSON/HTML verdict.exit_code!
    SECTION("incomplete post-route run returns unified verdict exit 2 (kExitPartial) matching JSON") {
        std::string blocked_pcb_text;
        const std::string wall =
            "    (keepout (rect F.Cu 9500 0 10500 10000))\n"
            "    (keepout (rect B.Cu 9500 0 10500 10000))\n";
        const std::string dsn_path = d.write("blocked.dsn", make_matching_dsn_and_pcb(blocked_pcb_text, wall));
        const std::string blocked_pcb_path = d.write("blocked.kicad_pcb", blocked_pcb_text);

        const CliRun r_legacy = run_cli_capture({"--input", dsn_path, "--output", d.at("blocked_legacy.ses")});
        CHECK(r_legacy.code == kExitPartial);  // exit 2

        const std::string json_inc = d.at("blocked_audit.json");
        const CliRun r_audit = run_cli_capture({
            "--input", dsn_path, "--output", d.at("blocked_audit.ses"),
            "--pcb-in", blocked_pcb_path, "--audit-board", "--audit-json", json_inc,
        });
        INFO(r_audit.err);
        CHECK(r_audit.code == kExitPartial);  // exit 2 (never collides with kExitError = 1)
        CHECK_THAT(read_text(json_inc), ContainsSubstring("\"verdict\": \"incomplete\""));
        CHECK_THAT(read_text(json_inc), ContainsSubstring("\"exit_code\": 2"));
    }

    // Regression for PR #247 findings #4 & #14: existing clearance violations escalate verdict to drc-failed (exit 3)
    SECTION("post-route existing_violations escalate verdict to drc-failed (exit 3)") {
        krtest::BoardSpec s;
        s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
        s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "R2-2"}}};
        // Pre-existing wire on net B crossing directly through net A's wire on F.Cu (existing clearance violation!)
        s.wiring =
            "    (wire (path F.Cu 250 7540 5000 12460 5000) (net \"A\"))\n"
            "    (wire (path F.Cu 250 10000 3000 10000 7000) (net \"B\"))\n";
        const std::string dsn_path = d.write("exist_viol.dsn", krtest::make_dsn(s));

        std::string dummy_pcb;
        make_matching_dsn_and_pcb(dummy_pcb);
        const std::string pcb_viol = d.write("exist_viol.kicad_pcb", dummy_pcb);
        const std::string json_viol = d.at("exist_viol.json");

        const CliRun r = run_cli_capture({
            "--input", dsn_path, "--output", d.at("exist_viol.ses"),
            "--pcb-in", pcb_viol, "--audit-board", "--audit-json", json_viol,
        });
        INFO(r.err);
        CHECK(r.code == kExitDrcFailed);
        CHECK_THAT(read_text(json_viol), ContainsSubstring("\"verdict\": \"drc-failed\""));
        CHECK_THAT(read_text(json_viol), ContainsSubstring("\"exit_code\": 3"));
    }
}

TEST_CASE("audit_report: Round-2 DRU, geometry, partition, native DRC, and CLI regressions",
          "[audit_report][cli]") {
    // Round-2 Finding #1: malformed .kicad_dru MUST refuse mutating steps cleanly (no silent bypass)
    SECTION("malformed .kicad_dru refuses add_teardrops and hygiene_repair with rolled_back=false") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, false, 3.0, false, true));
        UnifiedAuditOptions opt;
        opt.board_name = "bad_dru_refuse";
        opt.apply_hygiene_repairs = true;
        opt.apply_teardrops = true;
        opt.raw_dru_text =
            "(version 1)\n"
            "(rule \"broken_rule\"\n"
            "  (condition \"A.UnsupportedFunc(1, 2) == true\")\n"
            "  (constraint disallow zone)\n"
            ")\n";

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.read_only);
        CHECK(res.updated_pcb_text.empty());
        REQUIRE(res.hygiene_repair.has_value());
        CHECK(res.hygiene_repair->refused);
        CHECK(res.hygiene_repair->removed_stub_segments == 0);
        CHECK(res.hygiene_repair->removed_dangling_vias == 0);
        CHECK_FALSE(res.teardrops.has_value());
        REQUIRE(res.gate_history.size() == 2);
        for (const auto& rec : res.gate_history) {
            CHECK_FALSE(rec.accepted);
            CHECK_FALSE(rec.rolled_back);
            CHECK_THAT(rec.reason, ContainsSubstring("refused:"));
            CHECK_THAT(rec.reason, ContainsSubstring(".kicad_dru compilation failed"));
        }
        CHECK(res.verdict.verdict == BoardVerdict::Incomplete);
        CHECK(res.verdict.exit_code == kExitPartial);
        CHECK(res.drc_violations == 0);
        REQUIRE(res.unread_custom_rules.size() == 1);
        CHECK(res.unread_custom_rules.front().rule_name == "broken_rule");
    }

    // Round-2 Finding #2: small named rule area wholly inside a teardrop polygon away from its centroid
    SECTION("rule area wholly contained inside teardrop away from centroid triggers disallow rollback") {
        // Pad center at (10, 10) mm, size 1.6x1.6 mm, track east to (20, 10) mm, width 0.25 mm.
        // Teardrop extends from pad center (10, 10) toward (10.8, 10) with base ~1.6 mm.
        // Put a tiny 0.08x0.08 mm named rule area at (10.30..10.38, 10.22..10.30) — wholly inside
        // the teardrop flank, away from the teardrop centroid (which sits on y = 10.0)!
        // Use the same net so the fit check can admit this geometry. A foreign
        // outline blocks the fit before the rule engine can test containment.
        const std::string pcb_text =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"SIG\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1.6 1.6) (layers \"F.Cu\") (net 1 \"SIG\") (uuid \"p1\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1.6 1.6) (layers \"F.Cu\") (net 1 \"SIG\") (uuid \"p2\")))\n"
            "\t(segment (start 10 10) (end 20 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"s1\"))\n"
            "\t(zone (net 1) (net_name \"SIG\") (layer \"F.Cu\") (uuid \"ra-1\") (name \"NO_ZONE_TINY\")\n"
            "\t\t(polygon (pts (xy 10.30 10.22) (xy 10.38 10.22) (xy 10.38 10.30) (xy 10.30 10.30)))\n"
            "\t)\n"
            ")\n";
        const KiCadPcb pcb = read_kicad_pcb(pcb_text);
        UnifiedAuditOptions opt;
        opt.board_name = "contained_rule_area";
        opt.apply_teardrops = true;
        opt.raw_dru_text =
            "(version 1)\n"
            "(rule \"no_zone_in_tiny_area\"\n"
            "  (condition \"A.intersectsArea('NO_ZONE_TINY')\")\n"
            "  (constraint disallow zone)\n"
            ")\n";

        CHECK_THROWS_AS(checked_teardrop_preview(pcb_text, opt.teardrops, {}, opt.raw_dru_text),
                        std::invalid_argument);
        auto excluded = opt.teardrops;
        excluded.net_denylist.insert("SIG");
        CHECK(checked_teardrop_preview(pcb_text, excluded, {}, opt.raw_dru_text).after == pcb_text);
        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK_FALSE(res.pcb_modified);
        REQUIRE(res.gate_history.size() == 1);
        CHECK_FALSE(res.gate_history[0].accepted);
        CHECK(res.gate_history[0].rolled_back);
        CHECK_THAT(res.gate_history[0].reason, ContainsSubstring("introduced new DRC violation"));

        // Also verify direct grade_kicad_pcb() catches a keepout-style named rule area wholly inside
        // an existing teardrop polygon away from its centroid!
        const std::string direct_pcb_text =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"SIG\")\n"
            "\t(zone (net 1) (net_name \"SIG\") (layer \"F.Cu\") (uuid \"td-direct\") (name \"$teardrop_padvia$\")\n"
            "\t\t(attr (teardrop (type padvia)))\n"
            "\t\t(polygon (pts (xy 10 9) (xy 12 9) (xy 12 11) (xy 10 11)))\n"
            "\t\t(filled_polygon (layer \"F.Cu\") (pts (xy 10 9) (xy 12 9) (xy 12 11) (xy 10 11)))\n"
            "\t)\n"
            "\t(zone (net 0) (net_name \"\") (layer \"F.Cu\") (uuid \"ra-ko\") (name \"NO_ZONE_TINY\")\n"
            "\t\t(keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
            "\t\t(polygon (pts (xy 10.2 10.4) (xy 10.4 10.4) (xy 10.4 10.6) (xy 10.2 10.6)))\n"
            "\t)\n"
            ")\n";
        const BoardGrade dg = grade_kicad_pcb(read_kicad_pcb(direct_pcb_text), nullptr, opt);
        CHECK(dg.drc_violations >= 1);
    }

    // Round-2 Finding #3: two foreign-net teardrops in same pass violating Zone-to-Zone clearance rule
    SECTION("same-pass foreign teardrops violating Zone-to-Zone DRU clearance are rolled back") {
        // Two parallel nets A (y=10) and B (y=12.4) mm -> tracks 2.4 mm apart (clear of 0.2 mm track-track),
        // pads 1.4 mm dia -> 1.0 mm apart, teardrop flanks extend ~0.7 mm toward each other -> ~1.0 mm gap.
        // Add a DRU rule requiring 1.5 mm Zone-to-Zone clearance! Tracks/pads are clear (1.0 mm > 0.2 mm),
        // but the two newly generated teardrops on A and B are ~1.0 mm apart < 1.5 mm -> MUST roll back!
        const std::string pcb_text =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"A\") (net 2 \"B\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1.4 1.4) (layers \"F.Cu\") (net 1 \"A\") (uuid \"pa1\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1.4 1.4) (layers \"F.Cu\") (net 1 \"A\") (uuid \"pa2\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 12.4) (property \"Reference\" \"R3\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1.4 1.4) (layers \"F.Cu\") (net 2 \"B\") (uuid \"pb1\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 12.4) (property \"Reference\" \"R4\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1.4 1.4) (layers \"F.Cu\") (net 2 \"B\") (uuid \"pb2\")))\n"
            "\t(segment (start 10 10) (end 20 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"sa\"))\n"
            "\t(segment (start 10 12.4) (end 20 12.4) (width 0.25) (layer \"F.Cu\") (net 2) (uuid \"sb\"))\n"
            ")\n";
        const KiCadPcb pcb = read_kicad_pcb(pcb_text);
        UnifiedAuditOptions opt;
        opt.board_name = "td_vs_td_zone_clearance";
        opt.apply_teardrops = true;
        opt.raw_dru_text =
            "(version 1)\n"
            "(rule \"wide_zone_to_zone\"\n"
            "  (condition \"A.Type == 'Zone' && B.Type == 'Zone'\")\n"
            "  (constraint clearance (min 1.5mm))\n"
            ")\n";

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK_FALSE(res.pcb_modified);
        REQUIRE(res.gate_history.size() == 1);
        CHECK_FALSE(res.gate_history[0].accepted);
        CHECK(res.gate_history[0].rolled_back);
        CHECK(res.gate_history[0].after.drc_violations > res.gate_history[0].before.drc_violations);
    }

    // Round-2 Finding #4: candidate teardrop crowding foreign via (span-aware) and foreign filled zone
    SECTION("candidate teardrop crowding foreign via (span-aware) and foreign filled zone caught by grade_kicad_pcb") {
        // Teardrop zone on F.Cu for net A at (10..11, 9.5..10.5).
        // Foreign blind via on net B spanning (In1.Cu..B.Cu) at (11.1, 10) -> does NOT span F.Cu -> no violation!
        // Foreign through via on net B spanning (F.Cu..B.Cu) at (11.1, 10) -> spans F.Cu -> violation!
        // Foreign filled zone on net B on F.Cu at (11.1..13.0, 9.5..10.5) -> violation!
        auto make_td_pcb = [](const std::string& via_layers, bool add_foreign_zone) {
            std::ostringstream o;
            o << "(kicad_pcb\n"
              << "\t(version 20240108)\n"
              << "\t(layers (0 \"F.Cu\" signal) (1 \"In1.Cu\" signal) (31 \"B.Cu\" signal))\n"
              << "\t(net 0 \"\") (net 1 \"A\") (net 2 \"B\")\n"
              << "\t(zone (net 1) (net_name \"A\") (layer \"F.Cu\") (uuid \"td-1\") (name \"$teardrop_padvia$\")\n"
              << "\t\t(attr (teardrop (type padvia)))\n"
              << "\t\t(polygon (pts (xy 10 9.5) (xy 11 9.5) (xy 11 10.5) (xy 10 10.5)))\n"
              << "\t\t(filled_polygon (layer \"F.Cu\") (pts (xy 10 9.5) (xy 11 9.5) (xy 11 10.5) (xy 10 10.5)))\n"
              << "\t)\n";
            if (!via_layers.empty()) {
                o << "\t(via (at 11.15 10) (size 0.5) (drill 0.25) (layers " << via_layers
                  << ") (net 2) (uuid \"v-foreign\"))\n";
            }
            if (add_foreign_zone) {
                o << "\t(zone (net 2) (net_name \"B\") (layer \"F.Cu\") (uuid \"fz-1\")\n"
                  << "\t\t(polygon (pts (xy 11.1 9.5) (xy 13 9.5) (xy 13 10.5) (xy 11.1 10.5)))\n"
                  << "\t\t(filled_polygon (layer \"F.Cu\") (pts (xy 11.1 9.5) (xy 13 9.5) (xy 13 10.5) (xy 11.1 10.5)))\n"
                  << "\t)\n";
            }
            o << ")\n";
            return o.str();
        };
        KiCadDesignRules rules;
        rules.board_rules.min_clearance_um = 250.0;
        UnifiedAuditOptions opt;

        // Blind via on In1.Cu..B.Cu does NOT share F.Cu with the teardrop -> 0 violations
        const BoardGrade g_blind = grade_kicad_pcb(read_kicad_pcb(make_td_pcb("\"In1.Cu\" \"B.Cu\"", false)), &rules, opt);
        CHECK(g_blind.drc_violations == 0);

        // Through via on F.Cu..B.Cu crowds teardrop (distance = 150 - 250 = -100 um < 250 um) -> caught!
        const BoardGrade g_thru = grade_kicad_pcb(read_kicad_pcb(make_td_pcb("\"F.Cu\" \"B.Cu\"", false)), &rules, opt);
        CHECK(g_thru.drc_violations >= 1);
        bool saw_via_viol = false;
        for (const auto& vid : g_thru.violation_ids) {
            if (vid.find("dru:clearance:teardrop_via:") != std::string::npos) saw_via_viol = true;
        }
        CHECK(saw_via_viol);

        // Foreign filled zone on F.Cu at 100 um < 250 um -> caught!
        const BoardGrade g_zone = grade_kicad_pcb(read_kicad_pcb(make_td_pcb("", true)), &rules, opt);
        CHECK(g_zone.drc_violations >= 1);
        bool saw_zone_viol = false;
        for (const auto& vid : g_zone.violation_ids) {
            if (vid.find("dru:clearance:teardrop_zone:") != std::string::npos) saw_zone_viol = true;
        }
        CHECK(saw_zone_viol);
    }

    // Round-2 Finding #5: exact roundrect, trapezoid, and custom pad geometry + unverified flag
    SECTION("roundrect corner non-contact vs contact, trapezoid, custom primitives, and unverified flag") {
        // roundrect 2x2 mm with roundrect_rratio 0.5 is a circle of radius 1 mm!
        // Corner (10+0.9, 10+0.9) is at distance sqrt(0.9^2 + 0.9^2) = 1.2728 mm > 1.0 mm -> NOT touching!
        // A bounding rect would falsely claim (10.9, 10.9) is inside [9..11, 9..11]!
        auto make_rr_pcb = [](double seg_x, double seg_y) {
            std::ostringstream o;
            o << "(kicad_pcb\n"
              << "\t(version 20240108)\n"
              << "\t(layers (0 \"F.Cu\" signal))\n"
              << "\t(net 0 \"\") (net 1 \"RR\")\n"
              << "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"U1\")\n"
              << "\t\t(pad \"1\" smd roundrect (at 0 0) (size 2 2) (layers \"F.Cu\") (roundrect_rratio 0.5) (net 1 \"RR\")))\n"
              << "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"U2\")\n"
              << "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"RR\")))\n"
              << "\t(segment (start " << seg_x << " " << seg_y
              << ") (end 20 10) (width 0.1) (layer \"F.Cu\") (net 1))\n"
              << ")\n";
            return o.str();
        };
        // Corner (10.9, 10.9) with track radius 0.05 mm -> gap ~0.22 mm outside rounded corner -> disconnected!
        const BoardGrade g_miss = grade_kicad_pcb(read_kicad_pcb(make_rr_pcb(10.9, 10.9)));
        CHECK(g_miss.routed_connections == 0);
        CHECK(g_miss.unrouted_connections == 1);
        // Point (10.65, 10.65) -> distance 0.919 mm <= 1.0 mm -> connected!
        const BoardGrade g_hit = grade_kicad_pcb(read_kicad_pcb(make_rr_pcb(10.65, 10.65)));
        CHECK(g_hit.routed_connections == 1);
        CHECK(g_hit.unrouted_connections == 0);

        // Trapezoid pad with KiCad (rect_delta 1 0): right edge shrinks from [-1, +1] to [-0.5, +0.5]
        const std::string trap_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"TR\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"U1\")\n"
            "\t\t(pad \"1\" smd trapezoid (at 0 0) (size 2 2) (rect_delta 1 0) (layers \"F.Cu\") (net 1 \"TR\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"U2\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"TR\")))\n"
            "\t(segment (start 10.95 10.85) (end 20 10) (width 0.1) (layer \"F.Cu\") (net 1))\n"
            ")\n";
        // At x=10.95 (near right edge where half-height is ~0.51 mm), y=10.85 is outside the trapezoid!
        const BoardGrade g_trap = grade_kicad_pcb(read_kicad_pcb(trap_pcb));
        CHECK(g_trap.unrouted_connections == 1);

        // Custom pad with gr_poly primitive extending to (12, 10) connects cleanly;
        // custom pad with unsupported gr_arc primitive sets unverified_pad_shapes = true!
        const std::string custom_ok_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"CP\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"U1\")\n"
            "\t\t(pad \"1\" smd custom (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"CP\")\n"
            "\t\t\t(primitives (gr_poly (pts (xy 0 -0.25) (xy 2.0 -0.25) (xy 2.0 0.25) (xy 0 0.25))))))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"U2\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"CP\")))\n"
            "\t(segment (start 11.9 10) (end 20 10) (width 0.2) (layer \"F.Cu\") (net 1))\n"
            ")\n";
        const UnifiedAuditResult res_cok = run_unified_board_audit(read_kicad_pcb(custom_ok_pcb));
        CHECK_FALSE(res_cok.unverified_pad_shapes);
        CHECK(res_cok.verdict.verdict == BoardVerdict::CompleteClean);

        const std::string custom_unver_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"CU\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"U1\")\n"
            "\t\t(pad \"1\" smd custom (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"CU\")\n"
            "\t\t\t(primitives (gr_arc (start 0 0) (mid 0.5 0.5) (end 1 0)))))\n"
            ")\n";
        const UnifiedAuditResult res_cunv = run_unified_board_audit(read_kicad_pcb(custom_unver_pcb));
        CHECK(res_cunv.unverified_pad_shapes);
        CHECK_THAT(format_unified_audit_json(res_cunv), ContainsSubstring("\"unverified_pad_shapes\": true"));

        // Custom pad with gr_rect, gr_line, and gr_circle primitives + direct same-net pad overlap
        const std::string custom_all_prims_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"CP2\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"U1\")\n"
            "\t\t(pad \"1\" smd custom (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 1 \"CP2\")\n"
            "\t\t\t(primitives\n"
            "\t\t\t\t(gr_rect (start 0 -0.2) (end 1.0 0.2) (stroke (width 0.05)) (fill yes))\n"
            "\t\t\t\t(gr_line (start 1.0 0) (end 2.0 0) (stroke (width 0.2)))\n"
            "\t\t\t\t(gr_circle (center 2.0 0) (end 2.4 0) (stroke (width 0.05)) (fill yes))\n"
            "\t\t\t))\n"
            "\t\t(pad \"2\" smd circle (at 2.3 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"CP2\")))\n"
            ")\n";
        const UnifiedAuditResult res_call = run_unified_board_audit(read_kicad_pcb(custom_all_prims_pcb));
        CHECK_FALSE(res_call.unverified_pad_shapes);
        CHECK(res_call.verdict.verdict == BoardVerdict::CompleteClean);
    }

    // Round-2 Finding #6: 257-pad net splitting {1, 4} while joining {2, 3} is ALWAYS caught!
    SECTION("257-pad net split of pads {1, 4} while joining {2, 3} is rejected deterministically") {
        auto make_257_pcb = [](bool split_1_4_and_join_2_3) {
            std::ostringstream o;
            o << "(kicad_pcb\n"
              << "\t(version 20240108)\n"
              << "\t(layers (0 \"F.Cu\" signal))\n"
              << "\t(net 0 \"\") (net 1 \"BIG_GND\")\n"
              << "\t(footprint \"T:H257\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"J1\")\n";
            for (int i = 0; i < 257; ++i) {
                o << "\t\t(pad \"" << (i + 1) << "\" smd circle (at " << (i * 2)
                  << " 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"BIG_GND\"))\n";
            }
            o << "\t)\n";
            // Before: pad 1 (x=0) connected to pad 4 (x=6); pads 2 (x=2) and 3 (x=4) isolated.
            // After: pad 1 and pad 4 disconnected; pad 2 and pad 3 connected!
            // Same aggregate unrouted_connections (255), but previously connected pair {1, 4} broke!
            if (!split_1_4_and_join_2_3) {
                o << "\t(segment (start 0 0) (end 0 3) (width 0.2) (layer \"F.Cu\") (net 1))\n"
                  << "\t(segment (start 0 3) (end 6 3) (width 0.2) (layer \"F.Cu\") (net 1))\n"
                  << "\t(segment (start 6 3) (end 6 0) (width 0.2) (layer \"F.Cu\") (net 1))\n";
            } else {
                o << "\t(segment (start 2 0) (end 4 0) (width 0.2) (layer \"F.Cu\") (net 1))\n";
            }
            o << ")\n";
            return o.str();
        };
        KiCadPcb before_pcb = read_kicad_pcb(make_257_pcb(false));
        const KiCadPcb after_pcb = read_kicad_pcb(make_257_pcb(true));

        // 1. Direct ImprovementGate check (stateless grade_kicad_pcb emits exact K_N pairs up to 512 pads)
        ImprovementGate gate(GatePolicy{});
        const GateDecisionRecord rec = gate.run_step(
            "split_257_pad_net",
            before_pcb,
            [&](KiCadPcb& p) { p = after_pcb; },
            [](const KiCadPcb& p) { return grade_kicad_pcb(p); });
        CHECK_FALSE(rec.accepted);
        CHECK(rec.rolled_back);
        CHECK_THAT(rec.reason, ContainsSubstring("broke previously connected pair"));

        // 2. O(N) exact partition-refinement check catches the exact broken pair for ANY net size
        const ConnectivityPartition p_before = extract_connectivity_partition(before_pcb);
        const ConnectivityPartition p_after = extract_connectivity_partition(after_pcb);
        const auto broken = find_broken_connectivity_pair(p_before, p_after);
        REQUIRE(broken.has_value());
        CHECK_THAT(*broken, ContainsSubstring("BIG_GND:"));
    }

    // Round-2 Finding #7: standalone native copper short/clearance check catches crossing foreign tracks
    SECTION("standalone audit detects crossing foreign straight tracks as drc-failed (exit 3)") {
        const std::string short_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"NET_A\") (net 2 \"NET_B\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 5 10) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"NET_A\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 15 10) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"NET_A\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 5) (property \"Reference\" \"R3\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"NET_B\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 15) (property \"Reference\" \"R4\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"NET_B\")))\n"
            "\t(segment (start 5 10) (end 15 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"s-a\"))\n"
            "\t(segment (start 10 5) (end 10 15) (width 0.25) (layer \"F.Cu\") (net 2) (uuid \"s-b\"))\n"
            ")\n";
        const UnifiedAuditResult res = run_unified_board_audit(read_kicad_pcb(short_pcb));
        CHECK(res.verdict.verdict == BoardVerdict::DrcFailed);
        CHECK(res.verdict.exit_code == kExitDrcFailed);
        CHECK_THAT(res.verdict.summary, ContainsSubstring("DRC failed"));
    }

    // Round-2 Finding #8: caller-supplied complete router counts cannot mask extra disconnected net on PCB
    SECTION("reconciles caller router counts with native PCB final_grade so extra disconnected net is Incomplete") {
        const std::string pcb_with_extra_open_net =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"ROUTED\") (net 2 \"EXTRA_OPEN\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"ROUTED\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 15 5) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"ROUTED\")))\n"
            "\t(segment (start 5 5) (end 15 5) (width 0.25) (layer \"F.Cu\") (net 1))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 5 15) (property \"Reference\" \"R3\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"EXTRA_OPEN\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 15 15) (property \"Reference\" \"R4\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"EXTRA_OPEN\")))\n"
            ")\n";
        UnifiedAuditOptions opt;
        opt.board_name = "reconcile_extra_open";
        BoardVerdictInput vi;
        vi.total_connections = 1;
        vi.routed_connections = 1;
        vi.unrouted_connections = 0;
        vi.drc_violations = 0;
        opt.board_audit.verdict_input = vi;

        const UnifiedAuditResult res = run_unified_board_audit(read_kicad_pcb(pcb_with_extra_open_net), nullptr, opt);
        CHECK(res.verdict.verdict == BoardVerdict::Incomplete);
        CHECK(res.verdict.exit_code == kExitPartial);
        CHECK_THAT(res.verdict.summary, ContainsSubstring("1 unrouted"));
    }

    // Round-2 Findings #9 & #10: --report and @FILE list inputs cannot be overwritten by outputs
    SECTION("rejects --report aliasing .kicad_pcb/.kicad_pro/.kicad_dru and outputs aliasing @FILE list inputs") {
        TempDir d("r2_alias");
        std::string match_pcb_text;
        const std::string dsn_path = d.write("b.dsn", make_matching_dsn_and_pcb(match_pcb_text));
        const std::string pcb_path = d.write("b.kicad_pcb", match_pcb_text);
        const std::string pro_path = d.write("b.kicad_pro", "{\"board\": {}}");
        const std::string dru_path = d.write("b.kicad_dru", "(version 1)\n");
        const std::string nets_f = d.write("nets.txt", "N1\n");
        const std::string parts_f = d.write("parts.txt", "R1\n");
        const std::string reroute_f = d.write("reroute.txt", "N1\n");

        // Finding #9: --report aliasing .kicad_pcb / .kicad_pro / .kicad_dru
        CHECK(run_cli_capture({"--input", dsn_path, "--output", d.at("o1.ses"), "--pcb-in", pcb_path,
                               "--report", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--input", dsn_path, "--output", d.at("o2.ses"), "--pcb-in", pcb_path,
                               "--report", pro_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--input", dsn_path, "--output", d.at("o3.ses"), "--pcb-in", pcb_path,
                               "--report", dru_path}).code == kExitUsage);

        // Finding #10: @FILE list inputs for --only-nets, --only-parts, --reroute-nets
        CHECK(run_cli_capture({"--input", dsn_path, "--output", d.at("o4.ses"), "--pcb-in", pcb_path,
                               "--only-nets", "@" + nets_f, "--audit-json", nets_f}).code == kExitUsage);
        CHECK(run_cli_capture({"--input", dsn_path, "--output", d.at("o5.ses"), "--pcb-in", pcb_path,
                               "--only-parts", "@" + parts_f, "--report-html", parts_f}).code == kExitUsage);
        CHECK(run_cli_capture({"--input", dsn_path, "--output", d.at("o6.ses"), "--pcb-in", pcb_path,
                               "--reroute-nets", "@" + reroute_f, "--report", reroute_f}).code == kExitUsage);

        CHECK(read_text(pro_path) == "{\"board\": {}}");
        CHECK(read_text(dru_path) == "(version 1)\n");
        CHECK(read_text(nets_f) == "N1\n");
        CHECK(read_text(parts_f) == "R1\n");
        CHECK(read_text(reroute_f) == "N1\n");
    }

    // Round-2 Finding #11: CLI --edge-clearance-um propagates to post-route teardrops & grading
    SECTION("post-route CLI --edge-clearance-um floor propagates into teardrops") {
        TempDir d("r2_floors");
        std::string match_pcb_text;
        const std::string dsn_path = d.write("f.dsn", make_matching_dsn_and_pcb(match_pcb_text));
        // Add an Edge.Cuts outline ~1.5 mm away from pads (KiCad Y is negated: pads at y = -4.8857 mm).
        // With --edge-clearance-um 2500 (2.5 mm), teardrops MUST be skipped due to edge clearance!
        const auto close_pos = match_pcb_text.rfind(')');
        REQUIRE(close_pos != std::string::npos);
        const std::string edged_pcb =
            match_pcb_text.substr(0, close_pos) +
            "\t(gr_rect (start 2.0 -6.5) (end 18.0 -3.2) (layer \"Edge.Cuts\") (stroke (width 0.1)))\n)\n";
        const std::string pcb_in = d.write("f.kicad_pcb", edged_pcb);
        const std::string pcb_out = d.at("f_out.kicad_pcb");
        const std::string json_out = d.at("f_out.json");

        const CliRun r = run_cli_capture({
            "--input", dsn_path, "--output", d.at("f.ses"),
            "--pcb-in", pcb_in, "--pcb-out", pcb_out,
            "--edge-clearance-um", "2500",
            "--min-clearance-um", "200",
            "--hole-clearance-um", "250",
            "--hole-to-hole-um", "250",
            "--clearance-margin-um", "10",
            "--class-clearance-um", "Default=200",
            "--net-clearance-um", "A=200",
            "--add-teardrops", "--audit-json", json_out,
        });
        INFO(r.err);
        CHECK(r.code == kExitOk);
        const std::string j = read_text(json_out);
        CHECK_THAT(j, ContainsSubstring("\"teardrops_generated\": 0"));
        CHECK_THAT(j, ContainsSubstring("clearance_board_edge"));
    }

    // Round-2 Finding #12: missing singleton pin in DSN preserves Incomplete (exit 2) & pins_not_found reason
    SECTION("post-route missing singleton pin produces Incomplete verdict (exit 2) with pins_not_found reason") {
        TempDir d("r2_pin_not_found");
        krtest::BoardSpec s;
        s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
        s.nets = {{"A", {"R1-2", "R2-1"}}, {"SOLO_MISSING", {"NOPE-1"}}};
        const std::string dsn_path = d.write("pnf.dsn", krtest::make_dsn(s));

        std::string match_pcb_text;
        make_matching_dsn_and_pcb(match_pcb_text);
        const std::string pcb_in = d.write("pnf.kicad_pcb", match_pcb_text);
        const std::string json_out = d.at("pnf.json");

        const CliRun r = run_cli_capture({
            "--input", dsn_path, "--output", d.at("pnf.ses"),
            "--pcb-in", pcb_in, "--audit-board", "--audit-json", json_out,
        });
        INFO(r.err);
        CHECK(r.code == kExitPartial);  // exit 2
        const std::string j = read_text(json_out);
        CHECK_THAT(j, ContainsSubstring("\"verdict\": \"incomplete\""));
        CHECK_THAT(j, ContainsSubstring("\"exit_code\": 2"));
        CHECK_THAT(j, ContainsSubstring("pins_not_found=1"));
    }

    // Round-2 Finding #16: shared extract_routed_copper_arc_segments preserves arc UUID
    SECTION("shared extract_routed_copper_arc_segments preserves UUID and collinearity handling") {
        const std::string arc_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"ARC\")\n"
            "\t(arc (start 0 0) (mid 5 5) (end 10 0) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"arc-uuid-42\"))\n"
            "\t(arc (start 0 10) (mid 5 10) (end 10 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"arc-collinear\"))\n"
            ")\n";
        const KiCadPcb pcb = read_kicad_pcb(arc_pcb);
        const auto segs = extract_routed_copper_arc_segments(pcb);
        REQUIRE(segs.size() >= 2);
        bool saw_curved = false;
        bool saw_collinear = false;
        for (const auto& s : segs) {
            if (s.uuid == "arc-uuid-42") saw_curved = true;
            if (s.uuid == "arc-collinear") saw_collinear = true;
        }
        CHECK(saw_curved);
        CHECK(saw_collinear);
    }
}

TEST_CASE("Unified reports retain each placement measurement and net limit", "[audit_report][item142]") {
    const auto pcb = read_kicad_pcb(make_synthetic_audit_pcb(false));
    UnifiedAuditOptions options;
    auto& intent = options.board_audit.placement_intent;
    intent.hot_loops.push_back({"input", {{"U1", "+3V3"}, {"C1", "+3V3"},
                                         {"C1", "GND"}, {"R1", "GND"}}, 1});
    intent.chains.push_back({"path", {"U1", "C1", "R1"}, 1});
    intent.crystal_min_edge_mm = {{"R1", 20}};
    intent.radio_max_edge_mm = {{"C1", 1}};
    intent.blocks.push_back({"stage", {"U1", "C1", "H1"}, {"R1"}});
    options.board_audit.net_bounds["+3V3"] = NetBounds{1, 2, 0.5};
    const auto result = run_unified_board_audit(pcb, nullptr, options);
    const auto& rows = result.board_audit.placement_intent;
    REQUIRE(rows.size() == 6);
    const auto json = format_unified_audit_json(result);
    const auto html = render_unified_audit_html(result);
    for (const auto& row : rows) {
        CAPTURE(row.check);
        REQUIRE(row.measured.has_value());
        CHECK(row.status == "fail");
        CHECK_THAT(json, ContainsSubstring("\"check\":\"" + row.check + "\""));
        CHECK_THAT(html, ContainsSubstring("<tr><td>" + row.check + "</td><td>" + row.subject + "</td>"));
    }
    REQUIRE(result.board_audit.net_bounds.size() == 1);
    const auto& bounds = result.board_audit.net_bounds.front();
    REQUIRE(bounds.checks.size() == 3);
    for (const auto& check : bounds.checks) {
        REQUIRE(check.measured.has_value());
        CHECK_FALSE(check.passed);
        CHECK_THAT(json, ContainsSubstring("\"" + check.bound + "\""));
        CHECK_THAT(html, ContainsSubstring("<tr><td>" + check.bound + "</td>"));
    }
    options.board_audit.net_bounds["+3V3"] = NetBounds{100, 40, 0.2};
    const auto clean = run_unified_board_audit(pcb, nullptr, options);
    CHECK(clean.board_audit.net_bounds.at(0).passed);
    CHECK_THAT(render_unified_audit_html(clean), ContainsSubstring("<code>+3V3</code> &mdash; PASS"));
}

TEST_CASE("Unified reports separate process costs from drill and ring faults", "[audit_report][item142]") {
    auto pcb = read_kicad_pcb(make_synthetic_audit_pcb(false));
    UnifiedAuditOptions options;
    // The synthetic plane has no clearance holes. Remove it for the drill-only control.
    const auto plane = run_unified_board_audit(pcb, nullptr, options);
    const auto plane_json = format_unified_audit_json(plane);
    const auto plane_html = render_unified_audit_html(plane);
    for (const std::string code : {"npth_to_copper", "pth_to_copper_inner", "via_to_copper"}) {
        CHECK_THAT(plane_json, ContainsSubstring("\"code\":\"" + code + "\""));
        CHECK_THAT(plane_html, ContainsSubstring("<td><code>" + code + "</code></td>"));
    }
    pcb.zones.clear();
    const auto clean = run_unified_board_audit(pcb, nullptr, options);
    CHECK(clean.fab_drills.passed());
    CHECK(clean.board_audit.fab_profile.hard_limits_passed());
    CHECK_FALSE(clean.board_audit.fab_profile.has_surcharges());
    auto& profile = options.board_audit.fab_profile.emplace(standard_multilayer_fab_profile_2026());
    profile.pth_to_copper_outer_um = 2200;
    profile.pth_to_hole_um = 2300;
    profile.min_pth_annular_ring_um = 450;
    profile.min_via_pad_um = 850;
    profile.min_via_drill_um = 450;
    profile.small_via_drill_surcharge_um = 450;
    options.fab_drills.min_drill_um = 450;
    const auto result = run_unified_board_audit(pcb, nullptr, options);
    const auto json = format_unified_audit_json(result);
    const auto html = render_unified_audit_html(result);
    const auto& fab = result.board_audit.fab_profile;
    CHECK_FALSE(fab.hard_limits_passed());
    REQUIRE(fab.surcharge_findings.size() == 1);
    CHECK(fab.surcharge_findings.front().code == "small_via_surcharge");
    for (const std::string code : {"pth_to_copper_outer", "pth_to_hole", "below_min_pth_annular_ring", "below_min_via_pad",
                                   "below_min_via_drill", "small_via_surcharge"}) {
        CHECK_THAT(json, ContainsSubstring("\"code\":\"" + code + "\""));
        CHECK_THAT(html, ContainsSubstring("<td><code>" + code + "</code></td>"));
    }
    CHECK_THAT(json, ContainsSubstring(R"("rule_id":"fab-rules.min-drill")"));
    CHECK_THAT(html, ContainsSubstring("<td><code>fab-rules.min-drill</code></td>"));
}

TEST_CASE("Loaded rail faults disappear at a safe current in both reports", "[audit_report][item142]") {
    const auto pcb = read_kicad_pcb(make_synthetic_audit_pcb(false));
    UnifiedAuditOptions options;
    auto& spec = options.board_audit.vmin_signoff_cases.emplace_back();
    spec.name = "supply";
    spec.net = "+3V3";
    spec.reference = {"U1", "1"};
    spec.v_source_min_v = 3.3;
    spec.v_source_nom_v = 3.3;
    spec.grid_pitch_um = 200;
    spec.coupled_thermal = false;
    spec.terminals.push_back({"C1", "1", -5, 3.25, false, std::nullopt, std::nullopt, std::nullopt});
    for (double load : {5.0, 0.1}) {
        spec.terminals.front().current_a = -load;
        const auto result = run_unified_board_audit(pcb, nullptr, options);
        REQUIRE(result.board_audit.vmin_signoff.size() == 1);
        const auto& rail = result.board_audit.vmin_signoff.front();
        INFO(rail.error);
        REQUIRE(rail.ok);
        REQUIRE(rail.pins.size() == 1);
        const bool overloaded = load == 5;
        CHECK(rail.passed == !overloaded);
        CHECK(rail.pins.front().vmin_passed == !overloaded);
        const auto json = format_unified_audit_json(result);
        const auto html = render_unified_audit_html(result);
        for (const std::string code : {"vmin.pin_undervoltage", "vmin.power_track_ampacity"}) {
            CHECK((json.find("\"code\":\"" + code + "\"") != std::string::npos) == overloaded);
            CHECK((html.find("<li><code>" + code + "</code>") != std::string::npos) == overloaded);
        }
    }
}

TEST_CASE("Electrical contracts retain the status of each rule in both reports", "[audit_report][item142]") {
    const auto pcb = read_kicad_pcb(make_synthetic_audit_pcb(false));
    for (const bool tight : {false, true}) {
        UnifiedAuditOptions options;
        auto& intent = options.board_audit.witness_options.electrical_intent;
        intent.power_bridges = {{"bridge", "+3V3", tight ? 0.4 : 0.2, "F.Cu", true}};
        intent.gate_returns = {{"gate", "SIG_A", "GND", tight ? 10.0 : 15.0, 2}};
        // The SIG_A trace starts at (13, 13), diagonally opposite the center of the supply pad.
        intent.kelvin_senses = {{"tap", "SIG_A", "+3V3", "U1", "1", tight ? 4.0 : 5.0}};
        intent.commutation_loops = {{"loop", "+3V3", "GND", tight ? 4.0 : 6.0, 5}};
        intent.thermal_dc = ThermalDcSignoffInput{true, true, 30, 20, 50, tight ? 51.0 : 49.0};
        const auto result = run_unified_board_audit(pcb, nullptr, options);
        REQUIRE(result.finding_witnesses.obligations.size() == 5);
        const auto json = format_unified_audit_json(result);
        const auto html = render_unified_audit_html(result);
        const std::string status = tight ? "violated" : "verified";
        for (const std::string rule : {"electrical-intent.power-stage-bridge", "electrical-intent.gate-return-loop",
                                       "electrical-intent.kelvin-sense-tap", "electrical-intent.commutation-loop",
                                       "electrical-intent.thermal-dc-signoff"}) {
            CAPTURE(rule, status);
            CHECK_THAT(json, ContainsSubstring("\"rule_id\":\"" + rule + "\",\"status\":\"" + status + "\""));
            CHECK_THAT(html, ContainsSubstring("data-rule-id=\"" + rule + "\" data-obligation-status=\"" + status + "\""));
        }
    }
}

// Detector cases use different boards. Exercise the serializer with all result
// kinds together so a dropped row cannot hide behind a nonempty findings list.
TEST_CASE("The board JSON preserves all eight power stage codes", "[audit_report][item142]") {
    BoardAuditReport board;
    auto& pours = board.power_stage_pours;
    pours.enabled = true;
    pours.passed = false;
    for (const auto code : {PowerStageAuditCode::MissingZone, PowerStageAuditCode::UnfilledZone,
                            PowerStageAuditCode::TerminalUnconnected, PowerStageAuditCode::TerminalDisconnected,
                            PowerStageAuditCode::NeckTooNarrow, PowerStageAuditCode::PriorityOrder,
                            PowerStageAuditCode::LoadViaExceeded, PowerStageAuditCode::TransferViaShortfall}) {
        pours.findings.emplace_back().code = code;
    }
    const auto json = format_board_audit_json(board);
    for (const std::string suffix : {"missing_zone", "unfilled_zone", "terminal_unconnected",
                                     "terminal_disconnected", "neck_too_narrow", "priority_order",
                                     "load_via_exceeded", "transfer_via_shortfall"}) {
        const auto field = "\"code\":\"power_stage." + suffix + "\"";
        CHECK_THAT(json, ContainsSubstring(field));
        CHECK(json.find(field) == json.rfind(field));
    }
}

TEST_CASE("Rail and process findings retain their identities in unified reports", "[audit_report][item142]") {
    UnifiedAuditResult result;
    auto& rail = result.board_audit.vmin_signoff.emplace_back();
    rail.ok = true;
    rail.passed = false;
    rail.name = "supply";
    rail.findings = {{"vmin.series_pour_neck", "error", "bridge", "narrow"},
                     {"vmin.via_cluster_ampacity", "error", "transfer", "overload"},
                     {"vmin.kelvin_sense_resistance", "error", "feedback", "resistance"}};
    auto& surcharge = result.board_audit.fab_profile.surcharge_findings.emplace_back();
    surcharge.code = "filled_capped_via_required";
    const auto json = format_unified_audit_json(result);
    const auto html = render_unified_audit_html(result);
    for (const auto& f : rail.findings) {
        CHECK_THAT(json, ContainsSubstring("\"code\":\"" + f.code + "\""));
        CHECK_THAT(html, ContainsSubstring("<li><code>" + f.code + "</code>"));
    }
    CHECK_THAT(json, ContainsSubstring(R"("code":"filled_capped_via_required")"));
    CHECK_THAT(html, ContainsSubstring("<td><code>filled_capped_via_required</code></td>"));
}

TEST_CASE("audit_report: a refused custom rule is not a board violation", "[audit_report][unread_rules]") {
    const std::string header = R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (net 1 "A") (net 2 "B"))";
    const std::string crossing = R"(
        (segment (start 5 10) (end 15 10) (width 0.25) (layer "F.Cu") (net 1) (uuid "s-a"))
        (segment (start 10 5) (end 10 15) (width 0.25) (layer "F.Cu") (net 2) (uuid "s-b")))";
    int pass = 0;
    for (const std::string type : {"courtyard_clearance", "hole_size", "silk_clearance"}) {
        for (const std::string condition : {"A.getField('X') == 'Y'", "A.memberOfSheet('Power')",
                                            "A.Orientation == 90 deg", ""}) {
            const std::string clause = condition.empty() ? "" : "(condition \"" + condition + "\")";
            const std::string value = condition.empty() ? "-1mm" : "0.2mm";
            const std::string dru = "(version 1)\n\n(rule \"Check gap\"\n  " + clause + "\n  (constraint " +
                                    type + " (min " + value + ")))\n";
            for (const bool shorted : {false, true}) {
                CAPTURE(type, condition, shorted);
                TempDir dir("unread_" + std::to_string(++pass));
                dir.write("board.kicad_dru", dru);
                const std::string board = header + (shorted ? crossing : "") + ")";
                const auto path = dir.write("board.kicad_pcb", board);
                UnifiedAuditOptions opt;
                opt.raw_dru_text = dru;
                const auto grade = grade_kicad_pcb(read_kicad_pcb(board), nullptr, opt);
                CHECK(grade.drc_violations == (shorted ? 1 : 0));
                CHECK(grade.violation_ids.size() == (shorted ? 1u : 0u));
                const auto cli = run_cli_capture({"--pcb-in", path, "--audit-board", "--audit-json",
                                                  dir.at("out.json"), "--report-html", dir.at("out.html")});
                INFO(cli.err);
                REQUIRE(cli.code == (shorted ? kExitDrcFailed : kExitPartial));
                CHECK_THAT(cli.out, ContainsSubstring(shorted ? "verdict=drc-failed" : "verdict=incomplete"));
                const std::string count = shorted ? "1" : "0";
                CHECK_THAT(cli.out, ContainsSubstring("drc_violations=" + count + ", unread_custom_rules=1"));
                CHECK_THAT(cli.out, ContainsSubstring("rule 'Check gap' (line 3, " + type + ")"));
                const std::string reason = condition.empty() ? "unrecognized value" : "condition cannot be read";
                CHECK_THAT(cli.out, ContainsSubstring(reason));
                const auto json = read_text(dir.at("out.json"));
                CHECK_THAT(json, ContainsSubstring("\"rule\":\"Check gap\""));
                CHECK_THAT(json, ContainsSubstring("\"line\":3,"));
                CHECK_THAT(json, ContainsSubstring("\"constraint_type\":\"" + type + "\""));
                CHECK_THAT(json, ContainsSubstring(reason));
                CHECK_THAT(json, ContainsSubstring("unread_custom_rules=1"));
                CHECK_THAT(json, ContainsSubstring("\"drc_violations\": " + count + ","));
                if (shorted) CHECK_THAT(json, ContainsSubstring("\"drc_violations=1\""));
                else CHECK_THAT(json, !ContainsSubstring("drc_violations="));
                const auto html = read_text(dir.at("out.html"));
                CHECK_THAT(html, ContainsSubstring("Board violations: " + count));
                CHECK_THAT(html, ContainsSubstring("Check gap</code></td><td>3</td><td><code>" + type));
                CHECK_THAT(html, ContainsSubstring(reason));
            }
        }
    }
}

TEST_CASE("audit_report: group refusals by declaration and escape the rule and reason", "[audit_report][unread_rules]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal))))");
    UnifiedAuditOptions opt;
    opt.raw_dru_text = R"dru((version 1)
(rule "<script>&\"" (condition "A.getField('X') == 'Y'") (constraint hole_size (min <bad>&))
  (constraint hole_size (max 1mm)) (constraint silk_clearance (min 1mm)))
(rule "<script>&\"" (constraint new_type (min -2mm)))
(rule "off" (severity ignore) (condition "A.Unknown()") (constraint clearance (min 1mm)))
(rule "read" (constraint clearance (min 0.1mm))))dru";
    const auto res = run_unified_board_audit(pcb, nullptr, opt);
    REQUIRE(res.unread_custom_rules.size() == 2);
    const auto& first = res.unread_custom_rules.front();
    CHECK(first.rule_name == "<script>&\"");
    CHECK(first.line == 2);
    CHECK(first.constraint_type == "hole_size, silk_clearance");
    CHECK_THAT(first.reason, ContainsSubstring("unsupported function"));
    CHECK_THAT(first.reason, ContainsSubstring("<bad>&"));
    CHECK_THAT(first.reason, ContainsSubstring("does not apply silk_clearance"));
    CHECK(res.unread_custom_rules.back().line == 4);
    CHECK_THAT(res.unread_custom_rules.back().reason, ContainsSubstring("unknown constraint type"));
    const auto html = render_unified_audit_html(res);
    CHECK_THAT(html, ContainsSubstring("&lt;script&gt;&amp;&quot;"));
    CHECK_THAT(html, ContainsSubstring("&lt;bad&gt;&amp;"));
    CHECK_THAT(html, !ContainsSubstring("<script>&"));
    CHECK_THAT(html, !ContainsSubstring("<bad>"));
    CHECK_THAT(format_unified_audit_json(res), ContainsSubstring(R"("rule":"<script>&\"")"));
}

TEST_CASE("audit_report: a readable rule adds no refusal fields", "[audit_report][unread_rules]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal))))");
    UnifiedAuditOptions opt;
    const auto baseline = run_unified_board_audit(pcb, nullptr, opt);
    opt.raw_dru_text = R"((version 1) (rule "clear" (constraint clearance (min 0.2mm))))";
    const auto audit = run_unified_board_audit(pcb, nullptr, opt);
    REQUIRE(audit.unread_custom_rules.empty());
    CHECK(audit.verdict.verdict == BoardVerdict::CompleteClean);
    const auto json = format_unified_audit_json(audit);
    CHECK_THAT(json, !ContainsSubstring("\"unread_custom_rules\""));
    CHECK_THAT(json, !ContainsSubstring("\"drc_violations\""));
    CHECK(render_unified_audit_html(audit) == render_unified_audit_html(baseline));
}

TEST_CASE("audit_report: plated clearance distinguishes pads without UUIDs", "[audit_report][dru_rules]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (net 1 "SIG") (net 2 "OTHER")
        (footprint "Test:Row" (layer "F.Cu") (at 5 5) (property "Reference" "U1")
            (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 2 "OTHER"))
            (pad "2" thru_hole circle (at 0 5) (size 1 1) (drill 0.4) (layers "*.Cu") (net 2 "OTHER")))
        (segment (start 5.85 3) (end 5.85 12) (width 0.2) (layer "F.Cu") (net 1))))");
    UnifiedAuditOptions opt;
    opt.raw_dru_text = R"dru((version 2)
        (rule "Plated" (constraint clearance (min 0.5mm)) (condition "A.isPlated() && B.Type == 'track'")))dru";
    CHECK(run_unified_board_audit(pcb, nullptr, opt).drc_violations == 1);
}

TEST_CASE("audit_report: an unread rule gives violations only where the part that was read is true",
          "[audit_report][unread_rules]") {
    // The tracks are 1.75 mm apart, so the rule fails if its condition is true.
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (net 1 "A") (net 2 "B")
        (segment (start 5 10) (end 15 10) (width 0.25) (layer "F.Cu") (net 1) (uuid "s-a"))
        (segment (start 5 12) (end 15 12) (width 0.25) (layer "F.Cu") (net 2) (uuid "s-b"))))");
    for (const auto& [condition, count] : std::vector<std::pair<std::string, int>>{
             {"A.memberOfSheet('/x/')", 0},
             {"!A.memberOfSheet('/x/')", 0},
             {"A.NetName == 'A' && A.memberOfSheet('/x/')", 0},
             {"A.NetName == 'Z' || A.memberOfSheet('/x/')", 0},
             {"A.NetName == 'A' || A.memberOfSheet('/x/')", 1}}) {
        CAPTURE(condition);
        UnifiedAuditOptions opt;
        opt.raw_dru_text = "(version 1)\n(rule \"wide\" (condition \"" + condition + "\") (constraint clearance (min 5mm)))";
        const auto res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(res.drc_violations == count);
        CHECK(res.verdict.verdict == (count ? BoardVerdict::DrcFailed : BoardVerdict::Incomplete));
        REQUIRE(res.unread_custom_rules.size() == 1);
        CHECK(res.unread_custom_rules.front().rule_name == "wide");
    }
}

TEST_CASE("audit_report: an engine error that is not from a rule still fails the board", "[audit_report][unread_rules]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (group "sense:U9.1" (uuid "g") (members "x"))))");
    for (const bool refused : {false, true}) {
        CAPTURE(refused);
        UnifiedAuditOptions opt;
        if (refused) opt.raw_dru_text = R"dru((version 1) (rule "r" (condition "A.foo()") (constraint clearance (min 1mm))))dru";
        const auto res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(res.verdict.verdict == BoardVerdict::DrcFailed);
        CHECK(res.verdict.exit_code == kExitDrcFailed);
        CHECK(res.drc_violations == 1);
        CHECK(res.unread_custom_rules.size() == (refused ? 1u : 0u));
    }
}

TEST_CASE("A positive vertical rect_delta widens the bottom of the pad", "[item384][audit_report]") {
    for (const auto* y : {"9.6", "10.4"}) for (const auto* x : {"8.8", "11.2"}) {
        CAPTURE(x, y);
        const auto end = std::string(x) == "8.8" ? "0" : "20";
        const std::string text = std::string(R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal))
            (net 1 "N")
            (footprint "X" (layer "F.Cu") (at 10 10) (property "Reference" "U1")
                (pad "1" smd trapezoid (at 0 0) (size 2 1) (rect_delta 0 0.8) (layers "F.Cu") (net 1 "N")))
            (footprint "X" (layer "F.Cu") (at )") + end + R"( 10) (property "Reference" "U2")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "N")))
            (segment (start )" + x + " " + y + ") (end " + end + R"( 10) (width 0.1) (layer "F.Cu") (net 1))))";
        CHECK(grade_kicad_pcb(read_kicad_pcb(text)).unrouted_connections == (std::string(y) == "9.6" ? 1 : 0));
    }
}

TEST_CASE("Local constraint bindings and standalone rule queries are read-only", "[explain_rule][constraint_sets]") {
    TempDir tmp("explain");
    const auto board = make_synthetic_audit_pcb();
    const auto path = tmp.write("demo.kicad_pcb", board);
    tmp.write("demo.kicad_dru", "(version 1)\n(rule \"base\" (constraint clearance (min 125um)))");
    tmp.write("demo.kicad_pro", R"({"board":{"design_settings":{"rules":{
        "min_clearance":0.1}}},"net_settings":{"classes":[
        {"name":"Default","clearance":0.17}]}})");
    tmp.write("demo.kr_cset.json", R"({
        "schema_version":1,
        "sets":{"base":{"clearance_um":310},"fine":{"extends":["base"],"track_width_um":220}},
        "apply":[
            {"set":"fine","condition":"A.NetName == 'SIG_A'","layer":"F.Cu"}
        ]})");
    auto run = [&](std::vector<std::string> args, int expected = kExitOk) {
        std::ostringstream out, err;
        const int code = explain_rule_cli(args, out, err);
        INFO(err.str());
        CHECK(code == expected);
        if (expected != kExitOk) CHECK(out.str().empty());
        return expected == kExitOk ? out.str() : err.str();
    };
    const std::string flag = "--explain-rule";
    const std::string track = "track:55555555-5555-4555-8555-555555555501";
    const std::string via = "via:55555555-5555-4555-8555-555555555502";
    const std::string pad = "pad:11111111-1111-4111-8111-111111111104";
    for (const auto& a : {track, via, pad, std::string("net:SIG_A")}) {
        const auto result = run({flag, path, "clearance", "F.Cu", a, "net:GND"});
        CHECK_THAT(result, ContainsSubstring("\"effective_um\":310"));
        CHECK_THAT(result, ContainsSubstring("\"source_file\":\"demo.kicad_pro\",\"line\":2"));
        CHECK_THAT(result, ContainsSubstring("\"source_file\":\"demo.kicad_pro\",\"line\":3"));
        CHECK_THAT(result, ContainsSubstring("\"source_file\":\"demo.kr_cset.json\",\"line\":5"));
        CHECK_THAT(result, ContainsSubstring("\"source_file\":\"demo.kicad_dru\",\"line\":2"));
    }
    CHECK_THAT(run({flag, path, "track_width", "F.Cu", track}), ContainsSubstring("\"effective_um\":220"));
    CHECK_THAT(run({flag, path, "clearance", "B.Cu", "net:SIG_A"}), ContainsSubstring("\"effective_um\":125"));
    CHECK_THAT(run({flag, path, "clearance", "In1.Cu", "region:66666666-6666-4666-8666-666666666601"}),
               ContainsSubstring("\"effective_um\":125"));
    run({flag}, kExitUsage);
    run({flag, path, "clearance", "F.Cu", "missing"}, kExitError);
    run({flag, path, "clearance", "F.Cu", "net:missing"}, kExitError);
    run({flag, path, "clearance", "B.Cu", track}, kExitError);
    run({flag, path, "clearance", "unknown", track}, kExitError);
    CHECK(read_text(path) == board);
    tmp.write("demo.kr_cset.json", R"({"schema_version":1,"sets":{"a":{"extends":["a"]}},"apply":[]})");
    CHECK_THROWS_WITH(load_kicad_design_rules(path), ContainsSubstring("cycle"));
    CHECK_THAT(run({flag, path, "clearance", "F.Cu", track}, kExitError), ContainsSubstring("cycle"));
}

TEST_CASE("Rule waivers follow the reviewed copper and rule revision", "[rule_waivers]") {
    auto pcb = read_kicad_pcb(make_synthetic_audit_pcb());
    KiCadDesignRules rules;
    FabCapabilityProfile profile;
    profile.id = "test";
    KiCadNetClass signal;
    signal.name = "Signal";
    signal.clearance_um = 120;
    rules.net_classes = {signal};
    rules.netclass_assignments = {{"SIG_A", {"Signal"}}};
    std::string dru = "(rule \"gap\" (constraint clearance (min 100um)))";
    FindingRecord f;
    f.net = "SIG_A";
    f.code = "width";
    f.check = "fab_profile";
    f.layer = "F.Cu";
    f.position_um = pcb.segments.front().start_um;
    f.measured = 250;
    f.limit = 300;
    FindingOrder order;
    order.rows.push_back({1, {f}});
    auto review = [&] { return review_rule_waivers(pcb, rules, order, profile, "demo.kicad_pcb", dru); };
    auto candidate = review();
    REQUIRE(candidate.candidates.size() == 1);
    auto approved = candidate.candidates.front();
    REQUIRE(approved.object_ids.size() >= 5);
    approved.reviewer = "Ada";
    approved.rationale = "Probe <access> only";
    auto file = [](const std::string& rows) { return "{\"schema_version\":1,\"waivers\":[" + rows + "]}"; };
    rules.rule_waivers_json = file(approved.to_json());
    REQUIRE(review().active_waived.size() == 1);
    SECTION("unrelated copper") {
        auto other = std::find_if(pcb.segments.begin(), pcb.segments.end(),
                                  [](const auto& t) { return t.net_name == "GND"; });
        REQUIRE(other != pcb.segments.end());
        other->start_um.x += 10;
        CHECK(review().active_waived.size() == 1);
        CHECK(review().stale_waiver.empty());
        return;
    }
    SECTION("pad anchor and other net on a pair") {
        auto& finding = order.rows.front().findings.front();
        finding.reference = "U1";
        finding.pad = "4";
        finding.other = "GND";
        const auto report = review();
        REQUIRE(report.candidates.size() == 1);
        auto pair = report.candidates.front();
        pair.reviewer = "Ada";
        pair.rationale = "Review both sides";
        CHECK_THAT(pair.to_json(), ContainsSubstring("\"ref\":\"U1\",\"uuid\":"));
        rules.rule_waivers_json = file(pair.to_json());
        CHECK(review().active_waived.size() == 1);
        pcb.zones.front().outline_um.front().x += 10;
        CHECK(review().stale_waiver.size() == 1);
        return;
    }
    SECTION("ten micrometres") { pcb.segments.front().start_um.x += 10; }
    SECTION("replacement with identical geometry") { pcb.segments.front().uuid = "changed"; }
    SECTION("no identity") { pcb.segments.front().uuid.clear(); }
    SECTION("duplicate identity") { pcb.segments.back().uuid = pcb.segments.front().uuid; }
    SECTION("rule text only") { dru += " # revised"; }
    SECTION("net class only") { rules.netclass_assignments = {{"SIG_A", {"Power"}}}; }
    SECTION("same class with a new limit") { rules.net_classes[0].clearance_um = 121; }
    SECTION("profile limit under same name") { profile.min_track_width_um += 0.001; }
    SECTION("other violation") { order.rows.front().findings.front().code = "new"; }
    SECTION("no current finding") { order.rows.clear(); }
    SECTION("ambiguous finding") { order.rows.front().findings.push_back(f); }
    SECTION("external DRC") { order.rows.front().findings.front().check = "drc"; }
    SECTION("invalid files fail closed") {
        rules.rule_waivers_json = file(approved.to_json() + "," + approved.to_json());
        CHECK_THROWS(review());
        for (int i = 0; i < 5; ++i) {
            auto bad = approved;
            if (i == 0) bad.reviewer = " ";
            if (i == 1) bad.rationale.clear();
            if (i == 2) bad.fab_digest = "x";
            if (i == 3) bad.kind = "any";
            if (i == 4) bad.object_ids.clear();
            rules.rule_waivers_json = file(bad.to_json());
            CHECK_THROWS(review());
        }
        return;
    }
    const auto report = review();
    CHECK(report.active_waived.empty());
    REQUIRE(report.stale_waiver.size() == 1);
    CHECK(report.stale_waiver.front().to_json() == approved.to_json());
}

TEST_CASE("The audit reports active and stale waivers without changing its verdict", "[rule_waivers]") {
    TempDir tmp("waivers");
    const auto path = tmp.write("demo.kicad_pcb", make_synthetic_audit_pcb());
    const auto pcb = read_kicad_pcb_file(path);
    const auto baseline = run_unified_board_audit(pcb);
    REQUIRE_FALSE(baseline.rule_waivers);
    auto audit = [&](const std::string& rows) {
        tmp.write("demo.kr_waivers.json", "{\"schema_version\":1,\"waivers\":[" + rows + "]}");
        const auto rules = load_kicad_design_rules(path);
        return run_unified_board_audit(pcb, &rules);
    };
    auto initial = audit("");
    REQUIRE(initial.rule_waivers);
    REQUIRE_FALSE(initial.rule_waivers->candidates.empty());
    auto active = initial.rule_waivers->candidates.front();
    active.reviewer = "<Ada>";
    active.rationale = "Keep & check";
    auto stale = active;
    stale.rule_digest = std::string(64, '0');
    auto checked = audit(active.to_json() + "," + stale.to_json());
    REQUIRE(checked.rule_waivers->active_waived.size() == 1);
    REQUIRE(checked.rule_waivers->stale_waiver.size() == 1);
    CHECK(checked.drc_violations == baseline.drc_violations);
    CHECK(cli_exit_code_for_verdict(checked.verdict) == cli_exit_code_for_verdict(baseline.verdict));
    CHECK(format_finding_order_json(checked.finding_order) == format_finding_order_json(baseline.finding_order));
    CHECK_THAT(format_unified_audit_json(checked), ContainsSubstring("\"active_waived\":[{"));
    CHECK_THAT(format_unified_audit_json(checked), ContainsSubstring("\"stale_waiver\":[{"));
    CHECK_THAT(render_unified_audit_html(checked), ContainsSubstring("&lt;Ada&gt;"));
    tmp.write("demo.kicad_dru", "(version 1)\n# rule revision");
    CHECK(audit(active.to_json()).rule_waivers->active_waived.empty());
}
