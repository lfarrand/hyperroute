// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

#include "fixtures.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/net_bounds.hpp"

using namespace kr;

namespace {

// Synthetic TPS5430 power stage. The SW pads have a gap of 4 mm.
std::string power_stage(const std::string& sw) {
    return R"((kicad_pcb (version 20240108) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (net 0 "") (net 1 "SW") (net 2 "VIN")
      (gr_rect (start 0 0) (end 24 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Synthetic:TPS5430" (layer "F.Cu") (at 8 8) (property "Reference" "U1")
        (pad "8" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "SW"))
        (pad "7" smd rect (at 0 4) (size 2 2) (layers "F.Cu") (net 2 "VIN")))
      (footprint "Synthetic:L" (layer "F.Cu") (at 14 8) (property "Reference" "L1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "SW")))
      (footprint "Synthetic:C" (layer "F.Cu") (at 4 12) (property "Reference" "C1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "VIN")))
      (segment (start 4 12) (end 8 12) (width 1) (layer "F.Cu") (net 2))
    )" + sw + ")";
}

const std::string direct = R"((segment (start 8 8) (end 14 8) (width 0.5) (layer "F.Cu") (net 1)))";
const std::string detour = R"(
    (segment (start 8 8) (end 8 4) (width 0.25) (layer "F.Cu") (net 1))
    (segment (start 8 4) (end 14 4) (width 1) (layer "F.Cu") (net 1))
    (segment (start 14 4) (end 14 8) (width 1) (layer "F.Cu") (net 1)))";

const std::string limits = R"({"schema_version":1,"nets":{
    "SW":{"max_area_mm2":2,"max_length_mm":6,"min_width_mm":0.5},
    "VIN":{"min_width_mm":1}}})";

NetBoundsResult measure_sw(const KiCadPcb& pcb) {
    const auto report = audit_net_bounds(pcb, parse_net_bounds_json(limits));
    REQUIRE(report.size() == 2);
    REQUIRE(report[0].net == "SW");
    REQUIRE(report[0].checks.size() == 3);
    REQUIRE(report[1].passed);
    return report[0];
}

}  // namespace

TEST_CASE("Net bounds: both synthetic power stages pass the original audit", "[net_bounds]") {
    for (const auto& route : {direct, detour}) {
        const auto pcb = read_kicad_pcb(power_stage(route));
        REQUIRE(pcb.pads_on_net("SW").size() == 2);
        CHECK(run_unified_board_audit(pcb).verdict.exit_code == 0);
    }
}

TEST_CASE("Net bounds: the schema accepts only named nets and positive limits", "[net_bounds]") {
    const auto parsed = parse_net_bounds_json(limits);
    REQUIRE(parsed.size() == 2);
    CHECK(parsed.at("SW").max_area_mm2 == 2);
    CHECK(parsed.at("SW").max_length_mm == 6);
    CHECK(parsed.at("SW").min_width_mm == 0.5);
    CHECK_FALSE(parsed.at("VIN").max_area_mm2);
    CHECK(parse_net_bounds_json(R"({"nets":{"\u03bc":{"min_width_mm":1e-2}},"schema_version":1})")
              .at("\xce\xbc").min_width_mm == 0.01);
    for (auto bad : {"", "null", "[]", "{}", R"({"nets":{}})", R"({"schema_version":1,"nets":{}})",
                     R"({"schema_version":0,"nets":{"X":{"min_width_mm":1}}})",
                     R"({"schema_version":1,"nets":{"X":{"min_width_mm":1}},"extra":false})",
                     R"({"schema_version":1,"schema_version":1,"nets":{}})"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(parse_net_bounds_json(bad), std::invalid_argument);
    }
    for (auto entry : {R"("X":null)", R"("X":{})", R"("X":[])", R"("X":{"other":1})",
                       R"("X":{"min_width_mm":1},"\u0058":{"max_length_mm":1})",
                       R"("X":{"min_width_mm":1,"min_width_mm":2})",
                       R"("":{"max_length_mm":1})", R"(" ":{"max_length_mm":1})",
                       R"("\n":{"max_length_mm":1})", R"("\ud800":{"max_length_mm":1})",
                       "\"\xc0\":{\"max_length_mm\":1}", "\"\xed\xa0\x80\":{\"max_length_mm\":1}",
                       "\"\xe0\":{\"max_length_mm\":1}", "\"\xc2x\":{\"max_length_mm\":1}"}) {
        CAPTURE(entry);
        CHECK_THROWS_AS(parse_net_bounds_json(std::string(R"({"schema_version":1,"nets":{)") + entry + "}}"),
                        std::invalid_argument);
    }
    for (auto number : {"true", "null", "\"1\"", "0", "-1", "[]", "1e309", "NaN", "1.", "01", "1,"}) {
        CAPTURE(number);
        CHECK_THROWS_AS(parse_net_bounds_json(std::string(R"({"schema_version":1,"nets":{"A":{"max_area_mm2":)") +
                                              number + "}}}"), std::invalid_argument);
    }
    CHECK_THROWS_AS(parse_net_bounds_json(limits + "x"), std::invalid_argument);
    for (auto bad : {R"({"schema_version":1)", "{\"\\", R"({"\u0)", R"({"\r":0})"})
        CHECK_THROWS_AS(parse_net_bounds_json(bad), std::invalid_argument);
}

TEST_CASE("Net bounds: preserve exact limits after translation", "[net_bounds][net_limits]") {
    SECTION("the exact value and the next stricter limit give different results") {
        const auto shifted = read_kicad_pcb(power_stage(
            R"((segment (start 8.001 8) (end 14.001 8) (width 0.5) (layer "F.Cu") (net 1)))"));
        const auto narrow = read_kicad_pcb(power_stage(
            R"((segment (start 8.017 8) (end 14.017 8) (width 0.1203) (layer "F.Cu") (net 1)))"));
        for (const auto* pcb : {&shifted, &narrow}) {
            const double width = pcb == &shifted ? 0.5 : 0.1203;
            const double area = pcb == &shifted ? 2.0 : 0.4812;
            const auto check = [&](double a, double length, double w) {
                return audit_net_bounds(*pcb, {{"SW", {a, length, w}}}).at(0);
            };
            CAPTURE(width, area);
            const auto equal = check(area, 6, width);
            REQUIRE(equal.checks.size() == 3);
            CHECK(equal.passed);
            CHECK(equal.checks[0].measured == area);
            CHECK(equal.checks[1].measured == 6);
            CHECK(equal.checks[2].measured == width);
            CHECK_FALSE(check(std::nextafter(area, 0.0), 6, width).checks[0].passed);
            CHECK_FALSE(check(area, std::nextafter(6.0, 0.0), width).checks[1].passed);
            CHECK_FALSE(check(area, 6, std::nextafter(width, 1.0)).checks[2].passed);
            CHECK_FALSE(check(area, 5.999999, width).passed);
            CHECK(check(area, 6.000001, width).passed);
        }
    }
    SECTION("a negative offset cannot hide an excessive length") {
        auto pcb = read_kicad_pcb(power_stage(
            R"((segment (start -8.001 8) (end -2.001 8) (width 0.1203) (layer "F.Cu") (net 1)))"));
        pcb.footprints[0].pads[0].position_um = pcb.segments.back().start_um;
        pcb.footprints[1].pads[0].position_um = pcb.segments.back().end_um;
        const auto bounds = parse_net_bounds_json(
            R"({"schema_version":1,"nets":{"SW":{"max_length_mm":5.999999999999999}}})");
        const auto result = audit_net_bounds(pcb, bounds).at(0);
        CHECK(result.reason.empty());
        CHECK(result.checks[0].permitted == std::nextafter(6.0, 0.0));
        CHECK(result.checks[0].measured == 6);
        CHECK_FALSE(result.passed);
    }
    SECTION("a translated diagonal retains its exact length") {
        auto pcb = read_kicad_pcb(power_stage(
            R"((segment (start 8.001 8.017) (end 11.001 12.017) (width 0.5) (layer "F.Cu") (net 1)))"));
        pcb.footprints[1].pads[0].position_um = pcb.segments.back().end_um;
        const auto length = [&](double limit) {
            return audit_net_bounds(pcb, {{"SW", {{}, limit, {}}}}).at(0);
        };
        CHECK(length(5).passed);
        CHECK(length(5).checks[0].measured == 5);
        CHECK_FALSE(length(std::nextafter(5.0, 0.0)).passed);
    }
    SECTION("opposite signed endpoints have a span greater than INT32_MAX nanometers") {
        auto pcb = read_kicad_pcb(power_stage(
            R"((segment (start -2000 8) (end 2000 8) (width 0.5) (layer "F.Cu") (net 1)))"));
        pcb.footprints[0].pads[0].position_um = pcb.segments.back().start_um;
        pcb.footprints[1].pads[0].position_um = pcb.segments.back().end_um;
        const auto result = audit_net_bounds(pcb, {{"SW", {{}, 4000, {}}}}).at(0);
        CHECK(result.passed);
        CHECK(result.checks[0].measured == 4000);
    }
    SECTION("dimensions between nanometers cannot round into compliance") {
        const auto pcb = read_kicad_pcb(power_stage(
            R"((segment (start 8 8) (end 14.0000001 8) (width 0.1202999) (layer "F.Cu") (net 1)))"));
        const auto result = audit_net_bounds(pcb, {{"SW", {{}, 6, 0.1203}}}).at(0);
        REQUIRE(result.checks.size() == 2);
        CHECK_FALSE(result.checks[0].passed);
        CHECK_FALSE(result.checks[1].passed);
        REQUIRE(result.checks[0].measured);
        REQUIRE(result.checks[1].measured);
        CHECK(*result.checks[0].measured > 6);
        CHECK(*result.checks[1].measured < 0.1203);
    }
    SECTION("the source distinguishes adjacent widths that map to the same micrometres") {
        const auto pcb = read_kicad_pcb(power_stage(
            R"((segment (start 8 8) (end 14 8) (width 0.12029999999999999) (layer "F.Cu") (net 1)))"));
        const auto result = audit_net_bounds(pcb, {{"SW", {{}, {}, 0.1203}}}).at(0);
        CHECK_FALSE(result.passed);
        CHECK(result.checks[0].measured == std::nextafter(0.1203, 0.0));
    }
}

TEST_CASE("Net bounds: the area counts common copper once", "[net_bounds]") {
    const double pi = std::acos(-1.0);
    auto a = Shape::capsule({0, 0}, {10, 0}, 1);
    const auto b = Shape::capsule({10, 0}, {20, 0}, 1);
    CHECK(solid_union_area({a, a, b}) == Catch::Approx(40 + pi));
    CHECK(solid_union_area({a, Shape::capsule({5, 0}, {15, 0}, 1)}) == Catch::Approx(30 + pi));
    CHECK(solid_union_area({a, Shape::capsule({5, -5}, {5, 5}, 1)}) == Catch::Approx(36 + 2 * pi));
    CHECK(solid_union_area({a, Shape::circle({10, 0}, 1)}) == Catch::Approx(20 + pi));
    CHECK(solid_union_area({Shape::circle({0, 0}, 1), Shape::circle({1, 0}, 1)}) ==
          Catch::Approx(4 * pi / 3 + std::sqrt(3.0) / 2));
    auto rect = Shape::rect(0, 0, 3, 5);
    std::reverse(rect.pts.begin(), rect.pts.end());
    CHECK(solid_union_area({rect, Shape::rect(3, 2, 4, 3)}) == Catch::Approx(16));
    CHECK(solid_union_area({}) == 0);
}

TEST_CASE("Net bounds: rotation does not change the area at a common track end", "[net_bounds]") {
    const Vec2 origin{100000.123, 200000.987};
    for (int angle = 0; angle < 360; ++angle) {
        CAPTURE(angle);
        const auto delta = rotate({3000, 0}, angle);
        const auto a = Shape::capsule(origin, origin + delta, 250);
        const auto b = Shape::capsule(origin + delta, origin + delta * 2, 250);
        const auto pad = Shape::rect(-1000, -1000, 1000, 1000);
        const auto left = Transform{origin, double(angle)}.apply(pad);
        const auto right = Transform{origin + delta * 2, double(angle)}.apply(pad);
        const auto area = solid_union_area({left, right, a, b}) - solid_union_area({left, right});
        CHECK(std::abs(area - 2000000) < 0.0005);
    }
}

TEST_CASE("Net bounds: measure the synthetic power stage after the last edit", "[net_bounds]") {
    UnifiedAuditOptions opt;
    opt.board_audit.net_bounds = parse_net_bounds_json(limits);
    for (const auto& route : {direct, detour}) {
        const bool good = route == direct;
        const auto pcb = read_kicad_pcb(power_stage(route));
        const auto result = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(result.read_only);
        CHECK_FALSE(result.pcb_modified);
        CHECK(result.verdict.exit_code == 0);
        const auto& rows = result.board_audit.net_bounds;
        REQUIRE(rows.size() == 2);
        CHECK(rows[1].passed);
        const auto& sw = rows[0];
        REQUIRE(sw.checks.size() == 3);
        CHECK(sw.passed == good);
        CHECK(sw.pad_gap_tree_mm == 4);
        CHECK(sw.reason.empty());
        for (const auto& check : sw.checks) CHECK(check.passed == good);
        if (good) CHECK(sw.checks[0].measured == 2);
        else CHECK(sw.checks[0].measured > 9);
        CHECK(sw.checks[1].measured == (good ? 6 : 14));
        CHECK(sw.checks[2].measured == (good ? 0.5 : 0.25));
        const auto json = format_unified_audit_json(result);
        const auto html = render_unified_audit_html(result);
        CHECK(json.find(format_net_bounds_json(rows)) != std::string::npos);
        CHECK(format_board_audit_json(result.board_audit).find(format_net_bounds_json(rows)) != std::string::npos);
        for (const auto& c : sw.checks) {
            CHECK(json.find("\"bound\":\"" + c.bound + "\",\"measured\":" + net_bound_number(c.measured) +
                            ",\"passed\":" + (good ? "true" : "false") + ",\"permitted\":" +
                            net_bound_number(c.permitted)) != std::string::npos);
            CHECK(html.find(c.bound + "</td><td>" + net_bound_number(c.measured) + "</td><td>" +
                            net_bound_number(c.permitted) + "</td><td>" + (good ? "PASS" : "FAIL")) != std::string::npos);
        }
        CHECK(format_unified_audit_json(run_unified_board_audit(pcb, nullptr, opt)) == json);
        CHECK(pcb.serialize() == power_stage(route));
    }
}

TEST_CASE("Net bounds: count the exact pad overlap on each copper layer", "[net_bounds]") {
    auto pcb = read_kicad_pcb(power_stage(direct));
    auto& pad = pcb.footprints[0].pads[0];
    SECTION("a duplicate track adds length but no area") {
        pcb.segments.push_back(pcb.segments.back());
        const auto sw = measure_sw(pcb);
        CHECK(sw.checks[0].measured == 2);
        CHECK(sw.checks[1].measured == 12);
    }
    SECTION("a track under a rotated pad is not extra copper") {
        pad.size_um = {2000, 4000};
        pad.rotation_deg = 90;
        CHECK(measure_sw(pcb).checks[0].measured == 1.5);
    }
    SECTION("a circle excludes only its intersection with the track") {
        pad.pad_shape = "circle";
        const auto sw = measure_sw(pcb);
        REQUIRE(sw.checks[0].measured);
        CHECK(*sw.checks[0].measured == Catch::Approx(2.5 - std::asin(0.25) - 0.25 * std::sqrt(0.9375)));
        pad.pad_shape = "oval";
        pad.size_um.x = 4000;
        CHECK(*measure_sw(pcb).checks[0].measured == Catch::Approx(*sw.checks[0].measured - 0.5));
    }
    SECTION("the corner radius changes the exposed area") {
        std::string text = power_stage(direct);
        text.replace(text.find("smd rect"), 8, "smd roundrect (roundrect_rratio 0.5)");
        pad.pad_shape = "circle";
        CHECK(measure_sw(read_kicad_pcb(text)).checks[0].measured == measure_sw(pcb).checks[0].measured);
        text.replace(text.find("rratio 0.5"), 10, "rratio 0.25");
        CHECK(measure_sw(read_kicad_pcb(text)).checks[0].measured == 2);
    }
    SECTION("copper on another layer has full area and does not join the pads") {
        pcb.segments.back().layer = "B.Cu";
        const auto sw = measure_sw(pcb);
        CHECK_FALSE(sw.passed);
        CHECK(*sw.checks[0].measured == Catch::Approx(3 + std::acos(-1.0) / 16));
        CHECK(sw.checks[2].measured == 0);
    }
}

TEST_CASE("Net bounds: every pad needs a path at the specified width", "[net_bounds]") {
    auto pcb = read_kicad_pcb(power_stage(detour + direct));
    CHECK(measure_sw(pcb).checks[2].measured == 0.5);
    SECTION("a branch can join the middle of a segment") {
        auto pad = pcb.footprints[0].pads[0];
        pad.position_um = {11000, 12000};
        pcb.footprints[0].pads.push_back(pad);
        auto branch = pcb.segments.back();
        branch.start_um = {11000, 8000};
        branch.end_um = pad.position_um;
        branch.width_um = 350;
        pcb.segments.push_back(branch);
        const auto sw = measure_sw(pcb);
        CHECK(sw.checks[2].measured == 0.35);
        CHECK(*sw.pad_gap_tree_mm == Catch::Approx(2 * std::sqrt(5.0)));
        pcb.segments.back().layer = "B.Cu";
        CHECK(measure_sw(pcb).checks[2].measured == 0);
    }
    SECTION("a via connects the two layers and its hole removes copper on each layer") {
        auto via_pcb = read_kicad_pcb(power_stage(R"(
          (segment (start 8 8) (end 11 8) (width 0.5) (layer "F.Cu") (net 1))
          (via (at 11 8) (size 1) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
          (segment (start 11 8) (end 14 8) (width 0.75) (layer "B.Cu") (net 1)))"));
        via_pcb.footprints[1].pads[0].copper_layers = {"B.Cu"};
        const auto sw = measure_sw(via_pcb);
        CHECK(sw.checks[2].measured == 0.5);
        via_pcb.vias[0].drill_um = 500;
        CHECK(*sw.checks[0].measured - *measure_sw(via_pcb).checks[0].measured ==
              Catch::Approx(2 * std::acos(-1.0) * (0.25 * 0.25 - 0.15 * 0.15)));
        via_pcb.vias[0].drill_um = 1100;
        CHECK_FALSE(measure_sw(via_pcb).checks[0].measured);
        via_pcb.vias.clear();
        CHECK(measure_sw(via_pcb).checks[2].measured == 0);
    }
    SECTION("a plated pad connects two layers") {
        auto& pad = pcb.footprints[0].pads[0];
        pad.pad_type = "thru_hole";
        pad.copper_layers.push_back("B.Cu");
        pad.drill_um = 600;
        pcb.footprints[1].pads[0].copper_layers = {"B.Cu"};
        pcb.segments.back().layer = "B.Cu";
        CHECK(measure_sw(pcb).checks[2].measured == 0.5);
        pad.drill_um = 0;
        CHECK_FALSE(measure_sw(pcb).checks[2].measured);
    }
    SECTION("a disconnected net cannot pass with only an upper limit") {
        const auto empty = read_kicad_pcb(power_stage(""));
        const auto row = audit_net_bounds(empty, {{"SW", {2, {}, {}}}}).front();
        CHECK_FALSE(row.passed);
        CHECK_FALSE(row.reason.empty());
        CHECK(row.checks[0].measured == 0);
    }
    SECTION("a direct connection between pads has no track width") {
        pcb.footprints[1].pads[0].position_um = {9000, 8000};
        CHECK_FALSE(measure_sw(pcb).checks[2].measured);
    }
}

TEST_CASE("Net bounds: refuse invalid geometry on the specified net", "[net_bounds]") {
    auto pcb = read_kicad_pcb(power_stage(direct));
    auto& pad = pcb.footprints[0].pads[0];
    auto& track = pcb.segments.back();
    SECTION("zero width") { track.width_um = 0; }
    SECTION("zero length") { track.end_um = track.start_um; }
    SECTION("nonfinite position") { track.start_um.y = std::numeric_limits<double>::infinity(); }
    SECTION("invalid layer") { track.layer = "Edge.Cuts"; }
    SECTION("no start point") {
        pcb = read_kicad_pcb(power_stage(R"((segment (end 14 8) (width 1) (layer "F.Cu") (net 1)))"));
    }
    SECTION("unknown pad shape") { pad.pad_shape = "custom"; }
    SECTION("invalid corner radius") {
        std::string text = power_stage(direct);
        text.replace(text.find("smd rect"), 8, "smd roundrect (roundrect_rratio bad)");
        pcb = read_kicad_pcb(text);
    }
    SECTION("invalid pad size") { pad.size_um.x = -1; }
    SECTION("invalid pad layer") { pad.copper_layers = {"Bad.Cu"}; }
    SECTION("one pad") { pcb.footprints[1].pads.clear(); }
    SECTION("unsupported arc") {
        pcb = read_kicad_pcb(power_stage(direct + R"(
          (arc (start 8 8) (mid 11 5) (end 14 8) (width 1) (layer "F.Cu") (net 1)))"));
    }
    SECTION("arc with a net name") {
        pcb = read_kicad_pcb(power_stage(direct + R"(
          (arc (start 8 8) (mid 11 5) (end 14 8) (width 1) (layer "F.Cu") (net "SW")))"));
        REQUIRE(pcb.arcs.size() == 1);
        const auto arc = pcb.arcs.front();
        pcb.arcs.clear();
        CHECK(measure_sw(pcb).passed);
        pcb.arcs.push_back(arc);
    }
    SECTION("a new arc is present only in the native model") {
        KiCadArc arc;
        static_cast<KiCadSegment&>(arc) = track;
        arc.mid_um = {11000, 5000};
        pcb.arcs.push_back(arc);
    }
    const auto sw = measure_sw(pcb);
    CHECK_FALSE(sw.passed);
    CHECK_FALSE(sw.reason.empty());
    for (const auto& c : sw.checks) {
        CHECK_FALSE(c.measured);
        CHECK_FALSE(c.passed);
    }
}

TEST_CASE("Net bounds: escape names and report limits even for an unknown net", "[net_bounds]") {
    UnifiedAuditOptions opt;
    opt.board_audit.net_bounds = parse_net_bounds_json(R"({"schema_version":1,"nets":{"<x>\"&":{"min_width_mm":1e-12}}})");
    const auto result = run_unified_board_audit(read_kicad_pcb(power_stage(direct)), nullptr, opt);
    const auto json = format_unified_audit_json(result);
    const auto html = render_unified_audit_html(result);
    CHECK(json.find(R"("net":"<x>\"&")") != std::string::npos);
    CHECK(json.find(R"("measured":null,"passed":false,"permitted":1e-12)") != std::string::npos);
    CHECK(html.find("<x>") == std::string::npos);
    CHECK(html.find("&lt;x&gt;") != std::string::npos);
    CHECK(html.find("Unavailable</td><td>1e-12</td><td>FAIL") != std::string::npos);
    CHECK(html.find("Unknown net.") != std::string::npos);
}

namespace {

struct Files {
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
                                ("kr_bounds_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    Files() { REQUIRE(std::filesystem::create_directory(dir)); }
    ~Files() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string path(const std::string& name) const { return (dir / name).string(); }
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream file(path(name), std::ios::binary);
        REQUIRE((file << text).good());
        return path(name);
    }
};

}  // namespace

TEST_CASE("Net bounds: the CLI protects its input and checks the final copper", "[net_bounds][cli]") {
    Files files;
    const auto pcb = files.write("stage.kicad_pcb", power_stage(detour));
    const auto bounds = files.write("bounds.json", limits);
    const auto json = files.path("audit.json");
    const auto html = files.path("report.html");
    const auto copy = files.path("out.kicad_pcb");
    std::ostringstream out, err;
    SECTION("the standalone audit cannot modify its input") {
        REQUIRE(run_cli({"--pcb-in", pcb, "--net-bounds", bounds, "--pcb-out", copy,
                         "--audit-json", json, "--report-html", html}, out, err) == 0);
        CHECK(read_file(copy) == power_stage(detour));
        CHECK(read_file(json).find(R"("measured":14,"passed":false,"permitted":6)") != std::string::npos);
        CHECK(read_file(html).find("Net bounds") != std::string::npos);
        CHECK(out.str().find("net_bounds_passed=1/2") != std::string::npos);
    }
    SECTION("reject invalid arguments before any write") {
        CHECK(run_cli({"--net-bounds"}, out, err) == 64);
        CHECK(run_cli({"--net-bounds", bounds}, out, err) == 64);
        CHECK(run_cli({"--net-bounds", bounds, "--net-bounds", bounds, "--pcb-in", pcb}, out, err) == 64);
        CHECK(run_cli({"--pcb-in", pcb, "--net-bounds", files.path("absent")}, out, err) == 1);
        CHECK(run_cli({"--pcb-in", pcb, "--net-bounds", files.write("bad.json", "{}"),
                       "--audit-json", json}, out, err) == 64);
        for (auto flag : {"--audit-json", "--report-html", "--pcb-out", "--output", "--report",
                          "--plan-report", "--save-plan"}) {
            CAPTURE(flag);
            CHECK(run_cli({"--pcb-in", pcb, "--net-bounds", bounds, flag, bounds}, out, err) == 64);
        }
        CHECK_FALSE(std::filesystem::exists(json));
    }
    SECTION("a failed limit leaves both the session and the native board byte-identical") {
        krtest::BoardSpec spec;
        spec.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "L1", 15000, 5000}};
        spec.nets = {{"SW", {"U1-1", "L1-1"}}};
        const auto dsn = files.write("sw.dsn", krtest::make_dsn(spec));
        const auto blank = files.write("sw.kicad_pcb", R"((kicad_pcb (version 20240108)
          (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
          (net 0 "") (net 1 "SW")
          (gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Synthetic:SMD1" (layer "F.Cu") (at 5 -5) (property "Reference" "U1")
            (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 1 "SW")))
          (footprint "Synthetic:SMD1" (layer "F.Cu") (at 15 -5) (property "Reference" "L1")
            (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 1 "SW")))))");
        // The session header contains the file name. Use separate, empty directories.
        REQUIRE(std::filesystem::create_directory(files.path("without")));
        REQUIRE(std::filesystem::create_directory(files.path("with")));
        const auto baseline = files.path("without/sw.ses"), session = files.path("with/sw.ses");
        const auto base = files.path("without/sw.kicad_pcb"), checked = files.path("with/sw.kicad_pcb");
        const auto narrow = files.write("sw.json", R"({"schema_version":1,"nets":{"SW":{"min_width_mm":1}}})");
        REQUIRE(run_cli({"--input", dsn, "--output", baseline, "--pcb-in", blank, "--pcb-out", base,
                         "--audit-json", json, "--report-html", html}, out, err) == 0);
        CHECK(read_file(json).find("net_bounds") == std::string::npos);
        CHECK(read_file(html).find("Net bounds") == std::string::npos);
        REQUIRE(run_cli({"--input", dsn, "--output", session, "--pcb-in", blank, "--pcb-out", checked,
                         "--net-bounds", narrow, "--audit-json", json, "--report-html", html}, out, err) == 0);
        for (const auto& file : {baseline, session, base, checked}) {
            REQUIRE(std::filesystem::is_regular_file(file));
            REQUIRE(std::filesystem::file_size(file) > 0);
        }
        REQUIRE_FALSE(read_kicad_pcb_file(checked).segments.empty());
        CHECK(read_file(baseline) == read_file(session));
        CHECK(read_file(base) == read_file(checked));
        CHECK(read_file(json).find(R"("measured":0.25,"passed":false,"permitted":1)") != std::string::npos);
        CHECK(read_file(html).find("min_width_mm</td><td>0.25</td><td>1</td><td>FAIL") != std::string::npos);
    }
    CHECK(read_file(bounds) == limits);
    CHECK(read_file(pcb) == power_stage(detour));
}
