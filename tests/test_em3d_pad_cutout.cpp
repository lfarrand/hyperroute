// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>

#include "kr/audit_report.hpp"
#include "kr/em3d_pad_cutout.hpp"
#include "strict_json.hpp"

namespace {

using namespace kr;
using Json = detail::JsonValue;

constexpr Box kPair{1600, 1500, 2400, 2500};

std::vector<Vec2> rectangle(Box b) {
    return Shape::rect(b.x0, b.y0, b.x1, b.y1).pts;
}

// Four strips give the exact copper around the rectangular opening. Each
// specimen has the same signal and return pads, port locations and clip.
std::string specimen(std::optional<Box> opening = {}, bool thick = false, bool stale = false,
                     double fill_gap_um = 0) {
    std::string text = R"((kicad_pcb (version 20260206)
      (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (2 "B.Cu" signal))
      (setup (stackup
        (layer "F.Cu" (type "copper") (thickness 0.035))
        (layer "dielectric 1" (type "prepreg") (thickness 0.10) (epsilon_r 4.1) (loss_tangent 0.02))
        (layer "In1.Cu" (type "copper") (thickness 0.0175))
        (layer "dielectric 2" (type "core") (thickness 1.2) (epsilon_r 4.1) (loss_tangent 0.02))
        (layer "In2.Cu" (type "copper") (thickness 0.0175))
        (layer "dielectric 3" (type "prepreg") (thickness 0.12) (epsilon_r 4.1) (loss_tangent 0.02))
        (layer "B.Cu" (type "copper") (thickness 0.035))))
      (net "USB_P") (net "USB_N") (net "GND")
      (footprint "Connector_USB:USB-C" (layer "F.Cu") (at 2 2)
        (property "Reference" "J1")
        (pad "1" smd rect (at -0.25 0) (size 0.30 1) (layers "F.Cu") (net "USB_P"))
        (pad "2" smd rect (at 0.25 0) (size 0.30 1) (layers "F.Cu") (net "USB_N"))
        (pad "3" smd rect (at 1 0) (size 0.30 1) (layers "F.Cu") (net "GND")))
      (segment (start 1.75 2) (end 1.75 4) (width 0.15) (layer "F.Cu") (net "USB_P"))
      (segment (start 2.25 4) (end 2.25 2) (width 0.15) (layer "F.Cu") (net "USB_N"))
    )";
    if (thick) {
        text.replace(text.find("0.10"), 4, "0.21");
        for (int i = 0; i < 2; ++i) text.replace(text.find("0.15"), 4, "0.30");
    }
    KiCadZone plane;
    plane.net_name = "GND";
    plane.layers = {"In1.Cu"};
    const Box outline{0, 0, 5000, 5000};
    plane.outline_um = rectangle(outline);
    auto fill = [&](Box b) {
        KiCadFilledPolygon polygon;
        polygon.pts_um = rectangle(b);
        plane.filled_polygons.push_back(polygon);
    };
    if (opening) plane.cutouts_um.push_back(rectangle(*opening));
    if (opening && !stale) {
        const auto b = opening->inflated(fill_gap_um);
        fill({0, 0, 5000, b.y0});
        fill({0, b.y1, 5000, 5000});
        fill({0, b.y0, b.x0, b.y1});
        fill({b.x1, b.y0, 5000, b.y1});
    } else fill(outline);
    return text + format_kicad_zone(plane, 0, true) + ")";
}

Json parse(std::string_view text) {
    Json root;
    std::string error;
    const bool ok = detail::StrictJsonParser(text).parse(root, error);
    INFO(error);
    REQUIRE(ok);
    return root;
}

Em3dCutout request() {
    Em3dCutout cut;
    cut.pads = {{"J1", "1"}, {"J1", "2"}};
    cut.margin_um = 1200;
    cut.boundary_padding_um = 500;
    const Em3dTerminal ground{{"J1", "3"}, "F.Cu", "GND"};
    cut.ports = {{"P", {cut.pads[0], "F.Cu", "USB_P"}, ground},
                 {"N", {cut.pads[1], "F.Cu", "USB_N"}, ground}};
    return cut;
}

TEST_CASE("USB-C pad advisories and physical plane sweeps on four layers", "[em3d_pad_cutout]") {
    struct Fixture {
        std::optional<Box> opening;
        bool thick;
        std::string code;
        double margin, dx;
    };
    const Fixture cases[] = {
        {{}, false, "pad.ground_cut_missing", 0, 0},
        {kPair, false, "", 0, 0},
        {kPair.inflated(250), false, "pad.ground_cut_oversized", 250, 0},
        {Box{1650, 1500, 2450, 2500}, false, "pad.ground_cut_asymmetric", 0, 50},
        {{}, true, "", 0, 0}
    };
    for (const auto& f : cases) {
        CAPTURE(f.code, f.thick);
        const auto text = specimen(f.opening, f.thick);
        const auto pcb = read_kicad_pcb(text);
        UnifiedAuditResult result;
        result.board_audit.si = audit_board_signal_integrity(pcb);
        const auto& rows = result.board_audit.si.pad_cutouts;
        REQUIRE(rows.size() == (f.thick ? 0 : 2));
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            CHECK(r.pad.reference == "J1");
            CHECK(r.pad.number == std::to_string(i + 1));
            CHECK(r.net == (i == 0 ? "USB_P" : "USB_N"));
            CHECK(r.layer == "F.Cu");
            CHECK(r.reference_layer == "In1.Cu");
            CHECK(r.reference_net == "GND");
            CHECK(r.height_um == 100);
            CHECK(r.pad_width_um == 300);
            CHECK(r.trace_width_um == 150);
            CHECK(r.unassessed_reason.empty());
            REQUIRE(r.findings.size() == (f.code.empty() ? 0 : 1));
            if (!f.code.empty()) CHECK(r.findings.front().code == f.code);
            CHECK(r.overhang_um.has_value() == f.opening.has_value());
            REQUIRE(r.offset_um.has_value() == f.opening.has_value());
            if (f.opening) {
                CHECK(r.overhang_um == f.margin);
                CHECK(r.offset_um->x == f.dx);
                CHECK(r.offset_um->y == 0);
            }
        }
        const auto json = format_board_audit_json(result.board_audit);
        result.board_audit.si = audit_board_signal_integrity(pcb);
        CHECK(json == format_board_audit_json(result.board_audit));
        for (const auto& report : {json, format_unified_audit_json(result)}) {
            const auto si = parse(report).obj_val.at("signal_integrity").obj_val;
            REQUIRE(si.contains("pad_cutouts") == !f.thick);
            if (f.thick) continue;
            const auto& audit = si.at("pad_cutouts").obj_val;
            CHECK(audit.at("model").str_val.find("ESD diodes and connector shells are unmodeled") != std::string::npos);
            const auto& row = audit.at("checks").arr_val.at(0).obj_val;
            CHECK(row.at("status").str_val == (f.code.empty() ? "clear" : "advisory"));
            CHECK(row.at("height_um").num_val == 100);
            if (!f.code.empty()) CHECK(row.at("findings").arr_val.at(0).obj_val.at("code").str_val == f.code);
        }

        const auto make = [&](Box b) { return specimen(b, f.thick); };
        const auto sweep = export_pad_cutout_sweep(pcb, request(), "GND", {0, 100, 250}, make);
        REQUIRE(sweep.size() == 3);
        for (const auto& sample : sweep) {
            const auto variant = make(kPair.inflated(sample.margin_um));
            CHECK(sample.package_json == export_em3d_cutout(variant, request()));
            const auto package = parse(sample.package_json).obj_val;
            CHECK(package.at("schema").str_val == "kr.em3d.cutout");
            CHECK(package.at("clip_nm").arr_val.front().int_val == 400000);
            const auto& zone = package.at("geometry").arr_val.back().obj_val;
            CHECK(zone.at("fills").arr_val.size() == 4);
            CHECK(zone.at("cutouts").arr_val.size() == 1);
        }
        CHECK(sweep[0].package_json != sweep[1].package_json);
        CHECK(sweep[1].package_json != sweep[2].package_json);
        CHECK(pcb.raw_text == text);
    }
}

TEST_CASE("Pad screening needs stackup evidence and a local routed entry", "[em3d_pad_cutout]") {
    auto pcb = read_kicad_pcb(specimen());
    auto audit = [&] { return audit_board_signal_integrity(pcb).pad_cutouts; };
    pcb.stackup.dielectrics.front().thickness_um.reset();
    auto rows = audit();
    REQUIRE(rows.size() == 2);
    CHECK_FALSE(rows[0].height_um);
    CHECK(rows[0].unassessed_reason == "missing stackup height");
    CHECK(rows[0].findings.empty());
    pcb.stackup = {};
    BoardAuditReport report;
    report.si = audit_board_signal_integrity(pcb);
    report.si.pad_cutouts.at(0).offset_um = Vec2{-0.0, -0.0};
    const auto json = format_board_audit_json(report);
    CHECK(json.find("\"status\":\"unassessed\"") != std::string::npos);
    CHECK(json.find("\"height_um\":null") != std::string::npos);
    CHECK(json.find("\"offset_um\":[0,0]") != std::string::npos);

    pcb = read_kicad_pcb(specimen(kPair, false, true));
    CHECK(audit().at(0).unassessed_reason == "reference fill conflicts with cutout");
    pcb.zones.front().cutouts_um.push_back(rectangle(kPair.inflated(1)));
    CHECK(audit().at(0).unassessed_reason == "multiple cutouts");
    pcb.zones.front().layers = {"In2.Cu"};
    CHECK(audit().at(0).unassessed_reason == "no reference fill or explicit cutout");
    pcb = read_kicad_pcb(specimen({}, true));
    auto remote = pcb.segments.front();
    remote.start_um = remote.end_um;
    remote.end_um.y += 200;
    remote.width_um = 20;
    pcb.segments.push_back(remote);
    CHECK(audit().empty());
    pcb.segments.front().width_um = 310;
    CHECK(audit().empty());
    pcb.segments.clear();
    CHECK(audit().empty());
    SiAuditOptions disabled;
    disabled.auto_discover_diff_pairs = false;
    CHECK(audit_board_signal_integrity(pcb, nullptr, disabled).pad_cutouts.empty());
}

TEST_CASE("Chokes and series capacitors use the adjacent bottom plane", "[em3d_pad_cutout]") {
    auto pcb = read_kicad_pcb(specimen(kPair.inflated(200)));
    auto& fp = pcb.footprints.front();
    fp.library_id = "Filter";
    fp.reference = "FL1";
    for (auto& p : fp.pads) {
        p.footprint_ref = fp.reference;
        p.copper_layers = {"B.Cu"};
    }
    for (auto& s : pcb.segments) s.layer = "B.Cu";
    auto& zone = pcb.zones.front();
    zone.layers = {"In2.Cu"};
    for (auto& fill : zone.filled_polygons) fill.layer = "In2.Cu";
    auto rows = audit_board_signal_integrity(pcb).pad_cutouts;
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].height_um == 120);
    CHECK(rows[0].reference_layer == "In2.Cu");
    CHECK(rows[0].findings.at(0).code == "pad.ground_cut_oversized");

    fp.reference = "C1";
    fp.pads.resize(2);
    for (auto& pad : fp.pads) pad.footprint_ref = "C1";
    CHECK(audit_board_signal_integrity(pcb).pad_cutouts.empty());
    fp.pads[1].net_name = "USB_OUT_P";
    rows = audit_board_signal_integrity(pcb).pad_cutouts;
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().pad.reference == "C1");
    fp.pads[1].net_name = "GND";
    CHECK(audit_board_signal_integrity(pcb).pad_cutouts.empty());
    fp.reference = "D1";
    CHECK(audit_board_signal_integrity(pcb).pad_cutouts.empty());
}

TEST_CASE("Pad sweeps reject stale fills and invalid bounds before export", "[em3d_pad_cutout]") {
    auto pcb = read_kicad_pcb(specimen());
    auto cut = request();
    int calls = 0;
    auto run = [&](const std::vector<double>& margins) {
        return export_pad_cutout_sweep(pcb, cut, "GND", margins, [&](Box b) {
            ++calls;
            return specimen(b, false, true);
        });
    };
    CHECK_THROWS_AS(run({0, 100}), std::invalid_argument);
    CHECK(calls == 1);
    CHECK_THROWS_AS(export_pad_cutout_sweep(pcb, cut, "GND", {0, 50}, [](Box b) {
        return specimen(b, false, false, 100);
    }), std::invalid_argument);
    CHECK_THROWS_AS(export_pad_cutout_sweep(pcb, cut, "GND", {0, 50}, [](Box b) {
        auto text = specimen(b);
        text.replace(text.find("-0.25"), 5, "-0.29");
        return text;
    }), std::invalid_argument);
    CHECK_THROWS_AS(run({0}), std::invalid_argument);
    CHECK_THROWS_AS(run({0, 1, 2, 3, 4, 5, 6, 7, 8, 9}), std::invalid_argument);
    CHECK_THROWS_AS(run({0, 0}), std::invalid_argument);
    CHECK_THROWS_AS(run({0, 0.0001}), std::invalid_argument);
    CHECK_THROWS_AS(run({0, std::numeric_limits<double>::quiet_NaN()}), std::invalid_argument);
    CHECK_THROWS_AS(run({0, 501}), std::invalid_argument);
    cut.pads[1] = cut.pads[0];
    CHECK_THROWS_AS(run({0, 50}), std::invalid_argument);
    cut = request();
    pcb.footprints.front().pads[1].copper_layers = {"B.Cu"};
    CHECK_THROWS_AS(run({0, 50}), std::invalid_argument);
    CHECK(calls == 1);
}

}  // namespace
