// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/enclosure_dfm.hpp"
#include "kr/gui_enclosure_studio.hpp"
#include "../src/strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <string>

namespace {

using namespace kr;
using Catch::Approx;

std::size_t count_check(const EnclosureDfmReport& r, std::string_view check_id) {
    return static_cast<std::size_t>(std::count_if(
        r.findings.begin(), r.findings.end(), [&](const EnclosureDfmFinding& f) { return f.check_id == check_id; }));
}

const EnclosureDfmFinding& require_check(const EnclosureDfmReport& r, std::string_view check_id) {
    const auto it = std::find_if(r.findings.begin(), r.findings.end(),
                                 [&](const EnclosureDfmFinding& f) { return f.check_id == check_id; });
    REQUIRE(it != r.findings.end());
    return *it;
}

void require_valid_json(const std::string& json) {
    detail::JsonValue parsed;
    std::string error;
    INFO(json);
    REQUIRE(detail::StrictJsonParser(json).parse(parsed, error));
}

EnclosureDfmSpec healthy_spec() {
    EnclosureDfmSpec s;
    s.min_wall_mm = 2.0;
    s.max_overhang_deg = 30.0;
    s.draft_deg = 2.0;
    s.bend_radius_mm = 2.5;
    s.bend_relief_mm = 2.5;
    s.bosses = {{"B1", 8.0, 3.0, {10.0, 10.0, 2.0}}};
    s.fasteners = {{"F1", 3.8, 3.0, 5.5, 6.5, {10.0, 10.0, 2.0}}};
    s.cnc_cutter_radius_mm = 1.5;
    s.upright_pocket_corners = {{{4.0, 4.0, 2.0}, 1.5, "c1"}, {{16.0, 16.0, 2.0}, 2.0, "c2"}};
    s.cnc_plate = CncPlateSpec{
        {0.0, 0.0},
        {30.0, 30.0},
        {},
        {{"center", {15.0, 15.0}, {10.0, 10.0, 10.0, 10.0}}},
    };
    return s;
}

EnclosureBounds make_box(double x0, double y0, double z0, double x1, double y1, double z1) {
    return {EnclosurePoint{x0, y0, z0}, EnclosurePoint{x1, y1, z1}};
}

std::string build_step_fixture(bool with_void = false, bool with_cylindrical = false) {
    std::ostringstream out;
    out << R"(ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('Bought enclosure STEP fixture'),'2;1');
FILE_NAME('bought_case.step','2026-01-01T00:00:00',(''),(''),'','','');
FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));
ENDSEC;
DATA;
#1=(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.));
#2=CARTESIAN_POINT('ignored; #3',(999.,999.,999.));
/* #3=CARTESIAN_POINT('CAVITY',(1.,1.,1.)); */
)";
    out << std::showpoint;
    int id = 100;
    auto emit_box = [&](const std::string& name, EnclosureBounds b) {
        if (!name.empty()) {
            out << '#' << id << "=FACETED_BREP('" << name << "',#" << id + 1 << ");\n";
        }
        out << '#' << id + 1 << "=CLOSED_SHELL('',(";
        for (int i = 0; i < 6; ++i) out << (i ? ",#" : "#") << id + 2 + i;
        out << "));\n";
        static constexpr int loops[][4] = {
            {0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
        static constexpr const char* normals[] = {
            "0.,0.,-1.", "0.,0.,1.", "0.,-1.,0.", "1.,0.,0.", "-1.,0.,0.", "0.,1.,0."};
        for (int i = 0; i < 6; ++i) {
            out << '#' << id + 2 + i << "=FACE_SURFACE('',(#" << id + 8 + i << "),#" << id + 30 + i << ",.T.);\n";
            out << '#' << id + 30 + i << "=PLANE('',#" << id + 40 + i << ");\n";
            out << '#' << id + 40 + i << "=AXIS2_PLACEMENT_3D('',#" << id + 20 + loops[i][0] << ",#" << id + 50 + i
                << ",$);\n";
            out << '#' << id + 50 + i << "=DIRECTION('',(" << normals[i] << "));\n";
            out << '#' << id + 8 + i << "=FACE_OUTER_BOUND('',#" << id + 14 + i << ",.T.);\n";
            out << '#' << id + 14 + i << "=POLY_LOOP('',(";
            for (int k = 0; k < 4; ++k) out << (k ? ",#" : "#") << id + 20 + loops[i][k];
            out << "));\n";
        }
        for (int i = 0; i < 8; ++i) {
            out << '#' << id + 20 + i << "=CARTESIAN_POINT('',(" << b[i & 1][0] << "," << b[(i >> 1) & 1][1] << ","
                << b[(i >> 2) & 1][2] << "));\n";
        }
        id += 100;
    };

    if (with_void) {
        out << "#3=BREP_WITH_VOIDS('BoughtShell',#101,(#4));\n"
            << "#4=ORIENTED_CLOSED_SHELL('',*,#201,.F.);\n";
        emit_box("", make_box(5.0, 15.0, 0.0, 95.0, 75.0, 22.0));
        emit_box("", make_box(8.0, 18.0, 2.0, 92.0, 72.0, 20.0));
    } else {
        emit_box("BoughtCavity", make_box(8.0, 18.0, 2.0, 92.0, 72.0, 20.0));
    }
    emit_box("PORT:J1", make_box(45.0, 17.0, 7.0, 55.0, 23.0, 12.2));
    emit_box("BOSS:H1", make_box(13.0, 23.0, 2.0, 19.0, 29.0, 6.0));
    emit_box("BOSS:H2", make_box(81.0, 61.0, 2.0, 87.0, 67.0, 6.0));
    emit_box("BLOCK:rib", make_box(60.0, 36.0, 15.0, 64.0, 40.0, 20.0));
    if (with_cylindrical) {
        out << "#900=MANIFOLD_SOLID_BREP('OBSTACLE:post',#901);\n"
            << "#901=CLOSED_SHELL('',(#902));\n"
            << "#902=ADVANCED_FACE('',(#903),#904,.T.);\n"
            << "#903=FACE_BOUND('',#905,.T.);\n"
            << "#904=CYLINDRICAL_SURFACE('',#920,2.5);\n"
            << "#905=EDGE_LOOP('',(#906));\n"
            << "#906=ORIENTED_EDGE('',*,*,#907,.T.);\n"
            << "#907=EDGE_CURVE('',#908,#909,#910,.T.);\n"
            << "#908=VERTEX_POINT('',#911);\n"
            << "#909=VERTEX_POINT('',#912);\n"
            << "#910=CIRCLE('',#920,2.5);\n"
            << "#911=CARTESIAN_POINT('',(30.,30.,14.));\n"
            << "#912=CARTESIAN_POINT('',(35.,35.,20.));\n"
            << "#920=AXIS2_PLACEMENT_3D('',#921,#922,$);\n"
            << "#921=CARTESIAN_POINT('',(32.5,32.5,14.));\n"
            << "#922=DIRECTION('',(0.,0.,1.));\n";
    }
    out << "ENDSEC;\nEND-ISO-10303-21;\n";
    return out.str();
}

KiCadPcb make_test_pcb(double j1_x_mm = 50.0,
                       double h1_x_mm = 16.0,
                       double u1_height_mm = 6.0,
                       double pcb_max_x_mm = 90.0,
                       bool add_back_part = false) {
    std::ostringstream s;
    s << "(kicad_pcb (version 20240108) (general (thickness 1.6))\n"
      << "  (gr_rect (start 10 20) (end " << pcb_max_x_mm << " 70) (layer Edge.Cuts))\n"
      << "  (footprint \"MountingHole\" (layer \"F.Cu\") (at " << h1_x_mm << " 26) (property \"Reference\" \"H1\")\n"
      << "    (pad \"1\" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers \"*.Cu\")))\n"
      << "  (footprint \"MountingHole\" (layer \"F.Cu\") (at 84 64) (property \"Reference\" \"H2\")\n"
      << "    (pad \"1\" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers \"*.Cu\")))\n"
      << "  (footprint \"Connector\" (layer \"F.Cu\") (at " << j1_x_mm << " 20) (property \"Reference\" \"J1\")\n"
      << "    (property \"EnclosureBody\" \"9 5 4\") (property \"EnclosurePort\" \"edge 10 5 2 1 0\"))\n"
      << "  (footprint \"IC\" (layer \"F.Cu\") (at 62 38) (property \"Reference\" \"U1\")\n"
      << "    (property \"Height\" \"" << u1_height_mm << " mm\")\n"
      << "    (fp_rect (start -1.5 -1.5) (end 1.5 1.5) (layer \"F.CrtYd\") (width 0.1)))\n"
      << "  (footprint \"SkipDnp\" (layer \"F.Cu\") (at 62 38) (attr dnp) (property \"Reference\" \"DNP1\")\n"
      << "    (property \"Height\" \"50 mm\"))\n";
    if (add_back_part) {
        s << "  (footprint \"BackCap\" (layer \"B.Cu\") (at 40 45) (property \"Reference\" \"C_BOT\")\n"
          << "    (property \"Height\" \"5 mm\")\n"
          << "    (pad \"1\" smd rect (at 0 0) (size 2 2) (layers \"B.Cu\")))\n";
    }
    s << ")";
    return read_kicad_pcb(s.str());
}

} // namespace

TEST_CASE("Item 911 declarative 7-process DFM rule matrix covers all processes", "[enclosure-dfm]") {
    const auto& all = enclosure_process_rules();
    REQUIRE(all.size() == 7);
    CHECK(enclosure_process_name(EnclosureProcess::FDM) == "FDM");
    CHECK(enclosure_process_name(EnclosureProcess::SLA) == "SLA");
    CHECK(enclosure_process_name(EnclosureProcess::SLS) == "SLS");
    CHECK(enclosure_process_name(EnclosureProcess::CNC) == "CNC");
    CHECK(enclosure_process_name(EnclosureProcess::SheetMetal) == "SheetMetal");
    CHECK(enclosure_process_name(EnclosureProcess::Silicone) == "Silicone");
    CHECK(enclosure_process_name(EnclosureProcess::InjectionMolding) == "InjectionMolding");
    CHECK_THROWS_AS(enclosure_process_rule(static_cast<EnclosureProcess>(99)), std::invalid_argument);

    for (const auto& rule : all) {
        const auto good = healthy_spec();
        const auto pass_report = audit_enclosure_dfm(rule.process, good);
        INFO(pass_report.to_text());
        CHECK(pass_report.ok());
        CHECK(pass_report.error_count() == 0);
        CHECK(pass_report.warning_count() == 0);
        require_valid_json(pass_report.to_json());
        CHECK(pass_report.to_json() == audit_enclosure_dfm(rule.process, good).to_json());

        EnclosureDfmSpec bad = good;
        bad.min_wall_mm = rule.min_wall_mm - 0.05;
        bad.max_overhang_deg = 85.0;
        bad.draft_deg = 0.0;
        bad.bend_radius_mm = 0.0;
        bad.bend_relief_mm = 0.0;
        bad.bosses = {{"B\"\\\b\f\n\r\t\x01", 4.0, 3.95, {1.0, 2.0, 3.0}}};
        bad.fasteners = {{"M3", 3.0, 3.0, 5.5, 5.5, {4.0, 5.0, 0.0}}};

        const auto fail_report = audit_enclosure_dfm(rule.process, bad);
        CHECK_FALSE(fail_report.ok());
        CHECK(count_check(fail_report, "wall_thickness") == 1);
        CHECK(count_check(fail_report, "boss_wall_od_ratio") == 1);
        CHECK(count_check(fail_report, "boss_wall_id_ratio") == 1);
        CHECK(count_check(fail_report, "hole_clearance") == 1);
        CHECK(count_check(fail_report, "head_recess_clearance") == 1);

        const bool expects_overhang = (rule.process == EnclosureProcess::FDM || rule.process == EnclosureProcess::SLA);
        const bool expects_draft =
            (rule.process == EnclosureProcess::Silicone || rule.process == EnclosureProcess::InjectionMolding);
        const bool expects_sheet = (rule.process == EnclosureProcess::SheetMetal);

        CHECK(count_check(fail_report, "overhang_angle") == std::size_t(expects_overhang));
        CHECK(fail_report.warning_count() == std::size_t(expects_overhang));
        CHECK(count_check(fail_report, "draft_angle") == std::size_t(expects_draft));
        CHECK(count_check(fail_report, "bend_radius") == std::size_t(expects_sheet));
        CHECK(count_check(fail_report, "bend_relief") == std::size_t(expects_sheet));

        const std::string json = fail_report.to_json();
        require_valid_json(json);
        CHECK(json == audit_enclosure_dfm(rule.process, bad).to_json());
        CHECK(fail_report.to_text().find("FAIL") != std::string::npos);
    }

    auto invalid = healthy_spec();
    invalid.min_wall_mm = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(audit_enclosure_dfm(EnclosureProcess::FDM, invalid), std::invalid_argument);
    invalid = healthy_spec();
    invalid.bosses = {{"bad", 0.0, 2.0, {}}};
    CHECK_THROWS_AS(audit_enclosure_dfm(EnclosureProcess::FDM, invalid), std::invalid_argument);
}

TEST_CASE("Item 911 CNC internal-corner audit rejects 0-radius sharp corners and checks 4-ray clearance",
          "[enclosure-dfm]") {
    auto spec = healthy_spec();
    spec.cnc_cutter_radius_mm = 1.5;
    spec.upright_pocket_corners = {
        {{2.5, 3.5, 2.0}, 0.0, "planted_sharp"},
        {{8.0, 9.0, 2.0}, 1.25, "undersized"},
        {{12.0, 14.0, 2.0}, 1.5, "exact_ok"},
        {{18.0, 20.0, 2.0}, 2.2, "generous_ok"},
    };
    const auto r = audit_enclosure_dfm(EnclosureProcess::CNC, spec);
    CHECK_FALSE(r.ok());
    REQUIRE(count_check(r, "cnc_sharp_internal_corner") == 1);
    REQUIRE(count_check(r, "cnc_undersized_internal_fillet") == 1);
    const auto& sharp = require_check(r, "cnc_sharp_internal_corner");
    CHECK(sharp.severity == EnclosureDfmSeverity::Error);
    CHECK(sharp.feature == "planted_sharp");
    CHECK(sharp.actual == 0.0);
    CHECK(sharp.required == Approx(1.5));
    CHECK(sharp.xyz_mm == EnclosurePoint{2.5, 3.5, 2.0});

    const auto& tight = require_check(r, "cnc_undersized_internal_fillet");
    CHECK(tight.feature == "undersized");
    CHECK(tight.actual == Approx(1.25));
    CHECK(tight.required == Approx(1.5));

    // Even with zero declared cutter radius, planted 0-radius sharp corner MUST NOT pass silently.
    spec.cnc_cutter_radius_mm = 0.0;
    spec.cnc_plate.reset();
    const auto r_zero = audit_enclosure_dfm(EnclosureProcess::CNC, spec);
    CHECK_FALSE(r_zero.ok());
    CHECK(count_check(r_zero, "cnc_invalid_cutter") == 1);
    CHECK(count_check(r_zero, "cnc_sharp_internal_corner") == 1);
    CHECK(count_check(r_zero, "cnc_missing_plate") == 1);

    // 4-ray full-plate swept circular cutter clearance check.
    auto plate_spec = healthy_spec();
    plate_spec.cnc_cutter_radius_mm = 1.0;
    plate_spec.cnc_plate = CncPlateSpec{
        {0.0, 0.0},
        {20.0, 20.0},
        {
            {"east", {17.0, 10.6}, {18.0, 12.0}},   // perp offset 0.6 => chord 0.8 => free = 17 - 10 - 0.8 = 6.2
            {"west", {1.0, 9.0}, {2.0, 11.0}},      // centered => free = 10 - 2 - 1.0 = 7.0
            {"north", {9.0, 15.0}, {11.0, 16.0}},   // free = 15 - 10 - 1.0 = 4.0
            {"south", {9.0, 3.0}, {11.0, 5.0}},     // free = 10 - 5 - 1.0 = 4.0
            {"far_side", {12.0, 13.0}, {14.0, 14.0}}, // offset >= R on X rays, ignored
        },
        {{"", {10.0, 10.0}, {8.0, 8.0, 8.0, 8.0}}},
    };
    const auto ray_fail = audit_enclosure_dfm(EnclosureProcess::CNC, plate_spec);
    CHECK_FALSE(ray_fail.ok());
    REQUIRE(count_check(ray_fail, "cnc_plate_ray_clearance") == 4);
    CHECK(ray_fail.findings[0].feature == "east+X");
    CHECK(ray_fail.findings[0].actual == Approx(6.2));
    CHECK(ray_fail.findings[1].feature == "west-X");
    CHECK(ray_fail.findings[1].actual == Approx(7.0));
    CHECK(ray_fail.findings[2].feature == "north+Y");
    CHECK(ray_fail.findings[2].actual == Approx(4.0));
    CHECK(ray_fail.findings[3].feature == "south-Y");
    CHECK(ray_fail.findings[3].actual == Approx(4.0));

    plate_spec.cnc_plate->probes[0].required_travel_mm = {6.0, 7.0, 4.0, 4.0};
    CHECK(audit_enclosure_dfm(EnclosureProcess::CNC, plate_spec).ok());

    // Probe too close to plate boundary fails even without obstacles.
    plate_spec.cnc_plate->obstacles.clear();
    plate_spec.cnc_plate->probes[0].origin_mm = {19.5, 10.0};
    plate_spec.cnc_plate->probes[0].required_travel_mm = {0.0, 0.0, 0.0, 0.0};
    const auto edge_fail = audit_enclosure_dfm(EnclosureProcess::CNC, plate_spec);
    CHECK_FALSE(edge_fail.ok());
    CHECK(require_check(edge_fail, "cnc_plate_ray_clearance").feature == "plate+X");

    // Out-of-bounds probe throws.
    plate_spec.cnc_plate->probes[0].origin_mm = {25.0, 10.0};
    CHECK_THROWS_AS(audit_enclosure_dfm(EnclosureProcess::CNC, plate_spec), std::invalid_argument);
}

TEST_CASE("Item 911 extracts sharp 0-radius CNC corners, fillets, and overhangs from Code-Mode solids",
          "[enclosure-dfm]") {
    const auto board = make_test_pcb();

    // 1) Unfilleted box + shell(2): 4 unmachinable 0-radius internal pocket corners!
    const auto sharp_solid = compile_enclosure_script(board, "box(0,0,0,30,20,10)\nshell(2)");
    const auto sharp_spec = extract_enclosure_dfm_spec(sharp_solid, board, {}, 1.5);
    const auto sharp_cnc = audit_enclosure_dfm(EnclosureProcess::CNC, sharp_spec);
    CHECK_FALSE(sharp_cnc.ok());
    CHECK(count_check(sharp_cnc, "cnc_sharp_internal_corner") == 4);
    CHECK(sharp_spec.max_overhang_deg == Approx(0.0));

    // 2) Rounded box (r=5) + shell(2): interior pocket fillet is r=3 mm -> passes 2.0 mm cutter, fails 3.5 mm!
    const auto rounded_solid = compile_enclosure_script(board, "rounded_box(0,0,0,30,20,10,5)\nshell(2)");
    const auto ok_spec = extract_enclosure_dfm_spec(rounded_solid, board, {}, 2.0);
    const auto ok_cnc = audit_enclosure_dfm(EnclosureProcess::CNC, ok_spec);
    INFO(ok_cnc.to_text());
    CHECK(count_check(ok_cnc, "cnc_sharp_internal_corner") == 0);
    CHECK(count_check(ok_cnc, "cnc_undersized_internal_fillet") == 0);
    CHECK(ok_cnc.ok());

    const auto big_cutter_spec = extract_enclosure_dfm_spec(rounded_solid, board, {}, 3.5);
    const auto big_cutter_cnc = audit_enclosure_dfm(EnclosureProcess::CNC, big_cutter_spec);
    CHECK_FALSE(big_cutter_cnc.ok());
    CHECK(count_check(big_cutter_cnc, "cnc_undersized_internal_fillet") == 4);

    // 3) Closed roof shell(2,2) with side port cutout introduces a 90 deg horizontal ceiling overhang warning in FDM.
    const auto roof_solid =
        compile_enclosure_script(board, "rounded_box(0,0,0,30,20,10,5)\nshell(2,2)\ncut box(12,-1,4,6,4,3)");
    const auto roof_spec = extract_enclosure_dfm_spec(roof_solid, board, {}, 1.5);
    CHECK(roof_spec.max_overhang_deg == Approx(90.0));
    const auto roof_fdm = audit_enclosure_dfm(EnclosureProcess::FDM, roof_spec);
    CHECK(roof_fdm.ok()); // Overhang is a warning (supports needed), not a hard failure.
    CHECK(count_check(roof_fdm, "overhang_angle") == 1);

    // 4) Stacked Z-layer sharp internal pocket corners merge cleanly at each XY corner.
    const auto stacked_solid =
        compile_enclosure_script(board, "box(0,0,0,30,20,12)\ncut box(5,5,2,20,10,11)\njoin box(12,8,2,6,4,4)");
    const auto stacked_cnc =
        audit_enclosure_dfm(EnclosureProcess::CNC, extract_enclosure_dfm_spec(stacked_solid, board, {}, 1.5));
    CHECK_FALSE(stacked_cnc.ok());
    CHECK(count_check(stacked_cnc, "cnc_sharp_internal_corner") == 4);
}

TEST_CASE("Item 911 STEP parser and bought-enclosure PCB-drift audit detect connector, boss, and clash drift",
          "[enclosure-dfm]") {
    const std::string step_text = build_step_fixture(false, true);
    const auto housing = parse_step_housing(step_text, {{"BoughtCavity", "CAVITY"}});
    CHECK(housing.cavity == make_box(8.0, 18.0, 2.0, 92.0, 72.0, 20.0));
    CHECK(housing.ports.size() == 1);
    CHECK(housing.bosses.size() == 2);
    CHECK(housing.obstacles.size() == 2); // rib + cylindrical post

    const auto void_housing = parse_step_housing(build_step_fixture(true, false));
    CHECK(void_housing.cavity == housing.cavity);
    REQUIRE(void_housing.outer_bounds.has_value());
    CHECK(*void_housing.outer_bounds == make_box(5.0, 15.0, 0.0, 95.0, 75.0, 22.0));

    // Baseline PCB matches the frozen bought STEP housing cleanly.
    const auto baseline_pcb = make_test_pcb(50.0, 16.0, 6.0, 90.0, false);
    const auto baseline_report = audit_step_pcb_drift(housing, baseline_pcb, 6.0);
    INFO(baseline_report.to_text());
    CHECK(baseline_report.ok());
    CHECK(baseline_report.findings.empty());
    require_valid_json(baseline_report.to_json());

    // Rev-B PCB drifts: connector J1 shifts +1.75 mm in X, hole H1 shifts +0.5 mm, U1 grows tall
    // enough to hit both the internal rib AND the cavity ceiling, PCB outline grows past X=92,
    // and a B.Cu component extends below cavity floor Z=2.
    const auto rev_b_pcb = make_test_pcb(51.75, 16.5, 13.0, 92.4, true);
    const auto drift_report = audit_step_pcb_drift(housing, rev_b_pcb, 6.0);
    INFO(drift_report.to_text());
    CHECK_FALSE(drift_report.ok());

    const auto& port_drift = require_check(drift_report, "port_misalignment");
    CHECK(port_drift.feature == "J1");
    CHECK(port_drift.actual == Approx(1.75));

    const auto& port_fit = require_check(drift_report, "port_aperture_clash");
    CHECK(port_fit.feature == "J1");
    CHECK(port_fit.actual == Approx(1.25)); // J1 right edge 51.75 + 4.5 = 56.25 vs port max 55.0 => 1.25 mm

    const auto& boss_drift = require_check(drift_report, "boss_misalignment");
    CHECK(boss_drift.feature == "H1");
    CHECK(boss_drift.actual == Approx(0.5));

    const auto& pcb_x = require_check(drift_report, "pcb_outline_clash_x");
    CHECK(pcb_x.feature == "PCB");
    CHECK(pcb_x.actual == Approx(0.4));

    CHECK(count_check(drift_report, "component_cavity_clash_z") >= 2); // U1 top clash + C_BOT bottom clash
    const auto& interference = require_check(drift_report, "solid_interference");
    CHECK(interference.feature == "U1/rib");
    CHECK(interference.actual > 0.0);

    require_valid_json(drift_report.to_json());
    CHECK(drift_report.to_json() == audit_step_pcb_drift(housing, rev_b_pcb, 6.0).to_json());

    // Alignment tolerance suppresses sub-tolerance boss offset while keeping port drift.
    StepDriftOptions tol;
    tol.boss_alignment_tolerance_mm = 0.6;
    tol.port_alignment_tolerance_mm = 0.25;
    const auto tol_report = audit_step_pcb_drift(housing, rev_b_pcb, 6.0, tol);
    CHECK(count_check(tol_report, "boss_misalignment") == 0);
    CHECK(count_check(tol_report, "port_misalignment") == 1);

    // Missing/orphaned connectors and mounting holes are flagged explicitly.
    auto snap = extract_pcb_mechanical_snapshot(baseline_pcb, 6.0);
    snap.connectors["J99"] = snap.connectors.at("J1");
    snap.connectors.erase("J1");
    snap.mounting_holes["H99"] = {20.0, 20.0};
    snap.mounting_holes.erase("H1");
    const auto missing_report = audit_step_pcb_drift(housing, snap);
    CHECK(count_check(missing_report, "missing_port_cutout") == 1);
    CHECK(count_check(missing_report, "orphaned_port_cutout") == 1);
    CHECK(count_check(missing_report, "missing_mounting_boss") == 1);
    CHECK(count_check(missing_report, "orphaned_mounting_boss") == 1);

    // Named CARTESIAN_POINT datum pairs with escaped apostrophes and error rejection tests.
    const auto datum_housing = parse_step_housing(R"(ISO-10303-21;
HEADER; FILE_SCHEMA(('CONFIG_CONTROL_DESIGN')); ENDSEC;
DATA;
#1=CARTESIAN_POINT('CAVITY',(0.,0.,0.));
#2=CARTESIAN_POINT('CAVITY',(50.,40.,15.));
#3=CARTESIAN_POINT('PORT:J''1',(10.,0.,4.));
#4=CARTESIAN_POINT('PORT:J''1',(20.,2.,9.));
ENDSEC;
END-ISO-10303-21;)");
    CHECK(datum_housing.cavity == make_box(0.0, 0.0, 0.0, 50.0, 40.0, 15.0));
    CHECK(datum_housing.ports.at("J'1") == make_box(10.0, 0.0, 4.0, 20.0, 2.0, 9.0));

    // 360-degree cylindrical boss and side-wall circular port using single seam vertex (v1 == v2).
    const auto cyl_housing = parse_step_housing(R"(ISO-10303-21;
HEADER; FILE_SCHEMA(('AUTOMOTIVE_DESIGN')); ENDSEC;
DATA;
#1=(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.));
#2=CARTESIAN_POINT('CAVITY',(0.,0.,0.));
#3=CARTESIAN_POINT('CAVITY',(60.,40.,15.));
#10=MANIFOLD_SOLID_BREP('BOSS:H1',#11);
#11=CLOSED_SHELL('',(#12,#13));
#12=ADVANCED_FACE('',(#14),#20,.T.);
#13=ADVANCED_FACE('',(#15),#20,.T.);
#14=FACE_BOUND('',#16,.T.);
#15=FACE_BOUND('',#17,.T.);
#16=EDGE_LOOP('',(#18));
#17=EDGE_LOOP('',(#19));
#18=ORIENTED_EDGE('',*,*,#21,.T.);
#19=ORIENTED_EDGE('',*,*,#22,.T.);
#20=CYLINDRICAL_SURFACE('',#25,2.5);
#21=EDGE_CURVE('',#23,#23,#27,.T.);
#22=EDGE_CURVE('',#24,#24,#28,.T.);
#23=VERTEX_POINT('',#29);
#24=VERTEX_POINT('',#30);
#25=AXIS2_PLACEMENT_3D('',#31,#33,$);
#26=AXIS2_PLACEMENT_3D('',#32,#33,$);
#27=CIRCLE('',#25,2.5);
#28=CIRCLE('',#26,2.5);
#29=CARTESIAN_POINT('',(12.5,10.,0.));
#30=CARTESIAN_POINT('',(12.5,10.,4.));
#31=CARTESIAN_POINT('',(10.,10.,0.));
#32=CARTESIAN_POINT('',(10.,10.,4.));
#33=DIRECTION('',(0.,0.,1.));
#40=MANIFOLD_SOLID_BREP('PORT:J_SMA',#41);
#41=CLOSED_SHELL('',(#42,#43));
#42=ADVANCED_FACE('',(#44),#50,.T.);
#43=ADVANCED_FACE('',(#45),#50,.T.);
#44=FACE_BOUND('',#46,.T.);
#45=FACE_BOUND('',#47,.T.);
#46=EDGE_LOOP('',(#48));
#47=EDGE_LOOP('',(#49));
#48=ORIENTED_EDGE('',*,*,#51,.T.);
#49=ORIENTED_EDGE('',*,*,#52,.T.);
#50=CYLINDRICAL_SURFACE('',#55,3.5);
#51=EDGE_CURVE('',#53,#53,#57,.T.);
#52=EDGE_CURVE('',#54,#54,#58,.T.);
#53=VERTEX_POINT('',#59);
#54=VERTEX_POINT('',#60);
#55=AXIS2_PLACEMENT_3D('',#61,#63,$);
#56=AXIS2_PLACEMENT_3D('',#62,#63,$);
#57=CIRCLE('',#55,3.5);
#58=CIRCLE('',#56,3.5);
#59=CARTESIAN_POINT('',(0.,20.,11.5));
#60=CARTESIAN_POINT('',(2.,20.,11.5));
#61=CARTESIAN_POINT('',(0.,20.,8.));
#62=CARTESIAN_POINT('',(2.,20.,8.));
#63=DIRECTION('',(1.,0.,0.));
ENDSEC;
END-ISO-10303-21;)");
    CHECK(cyl_housing.bosses.at("H1") == make_box(7.5, 7.5, 0.0, 12.5, 12.5, 4.0));
    CHECK(cyl_housing.ports.at("J_SMA") == make_box(0.0, 16.5, 4.5, 2.0, 23.5, 11.5));

    CHECK_THROWS_AS(parse_step_housing("not a step file"), std::invalid_argument);
    CHECK_THROWS_AS(parse_step_housing("/* unterminated"), std::invalid_argument);
    CHECK_THROWS_AS(parse_step_housing(step_text), std::invalid_argument); // BoughtCavity unmapped
    auto bad_topo = step_text;
    bad_topo.replace(bad_topo.find("POLY_LOOP"), 9, "UNKNOWN_LOOP");
    CHECK_THROWS_AS(parse_step_housing(bad_topo, {{"BoughtCavity", "CAVITY"}}), std::invalid_argument);
    auto bad_units = step_text;
    bad_units.replace(bad_units.find(".MILLI."), 7, "$");
    CHECK_THROWS_AS(parse_step_housing(bad_units, {{"BoughtCavity", "CAVITY"}}), std::invalid_argument);
    auto with_xform = step_text;
    with_xform.replace(with_xform.find("ENDSEC;\nEND-ISO"), 0, "#999=ITEM_DEFINED_TRANSFORMATION('','',#1,#2);\n");
    CHECK_THROWS_AS(parse_step_housing(with_xform, {{"BoughtCavity", "CAVITY"}}), std::invalid_argument);
}

TEST_CASE("Item 911 GuiEnclosureStudio integrates process DFM, CNC corners, and STEP drift", "[enclosure-dfm]") {
    const auto board = make_test_pcb(50.0, 16.0, 6.0, 90.0, false);
    GuiEnclosureStudio studio;
    studio.edit("box(0,0,0,30,20,10)\nshell(2)", board);
    REQUIRE(studio.solid().has_value());
    CHECK(studio.process() == EnclosureProcess::FDM);
    CHECK(studio.dfm_report().ok());
    CHECK(studio.badge().find("FDM DFM OK") != std::string::npos);

    // Switching to CNC immediately flags the 4 unmachinable 0-radius internal corners.
    studio.set_process(EnclosureProcess::CNC, board);
    CHECK(studio.process() == EnclosureProcess::CNC);
    CHECK_FALSE(studio.dfm_report().ok());
    CHECK(count_check(studio.dfm_report(), "cnc_sharp_internal_corner") == 4);
    CHECK(studio.badge().find("CNC DFM 4 errors") != std::string::npos);

    // Switching to rounded pocket with sufficient fillet passes CNC.
    studio.edit("rounded_box(0,0,0,30,20,10,5)\nshell(2)", board);
    studio.set_cnc_cutter_radius_mm(2.0, board);
    CHECK(studio.cnc_cutter_radius_mm() == Approx(2.0));
    CHECK(studio.dfm_report().ok());

    // Increasing cutter radius past fillet radius triggers undersized fillet errors.
    studio.set_cnc_cutter_radius_mm(3.5, board);
    CHECK_FALSE(studio.dfm_report().ok());
    CHECK(count_check(studio.dfm_report(), "cnc_undersized_internal_fillet") == 4);

    // Injection molding checks draft angle via set_process_params.
    studio.set_process(EnclosureProcess::InjectionMolding, board);
    CHECK_FALSE(studio.dfm_report().ok());
    CHECK(count_check(studio.dfm_report(), "draft_angle") == 1);
    studio.set_process_params(2.0, 0.0, 0.0, board);
    CHECK(studio.dfm_report().ok());

    // Load frozen external STEP enclosure and detect live PCB connector drift.
    const std::string step_text = build_step_fixture(false, false);
    studio.load_reference_step(step_text, board, {{"BoughtCavity", "CAVITY"}}, 6.0);
    REQUIRE(studio.has_reference_step());
    REQUIRE(studio.step_drift_report().has_value());
    CHECK(studio.step_drift_report()->ok());
    CHECK(studio.badge().find("STEP drift OK") != std::string::npos);
    require_valid_json(studio.dfm_report_json());

    // Board revision moves J1 by +2.0 mm -> studio rebuild flags STEP drift immediately.
    const auto drifted_board = make_test_pcb(52.0, 16.0, 6.0, 90.0, false);
    studio.rebuild(drifted_board);
    REQUIRE(studio.step_drift_report().has_value());
    CHECK_FALSE(studio.step_drift_report()->ok());
    CHECK(require_check(*studio.step_drift_report(), "port_misalignment").actual == Approx(2.0));
    CHECK(studio.badge().find("STEP drift") != std::string::npos);
    require_valid_json(studio.dfm_report_json());

    studio.clear_reference_step();
    CHECK_FALSE(studio.has_reference_step());
    CHECK_FALSE(studio.step_drift_report().has_value());

    studio.set_process(EnclosureProcess::SLA);
    CHECK(studio.process() == EnclosureProcess::SLA);
    studio.set_cnc_cutter_radius_mm(1.25);
    CHECK(studio.cnc_cutter_radius_mm() == Approx(1.25));
    CHECK_THROWS_AS(studio.set_cnc_cutter_radius_mm(-1.0), std::invalid_argument);
    CHECK_THROWS_AS(studio.set_cnc_cutter_radius_mm(-1.0, board), std::invalid_argument);
    CHECK_THROWS_AS(studio.set_process_params(-1.0, 0.0, 0.0, board), std::invalid_argument);
}

#ifdef KR_HAS_IMGUI
#include "imgui.h"

TEST_CASE("Item 911 GuiEnclosureStudio ImGui panel renders CNC DFM and STEP drift diagnostics", "[enclosure-dfm]") {
    auto* context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1024, 900};
    io.IniFilename = nullptr;
    io.Fonts->Build();

    GuiEnclosureStudio studio;
    const auto board = make_test_pcb(52.0, 16.0, 6.0, 90.0, false);
    studio.edit("box(0,0,0,30,20,10)\nshell(2)", board);
    studio.set_process(EnclosureProcess::CNC, board);
    studio.load_reference_step(build_step_fixture(false, false), board, {{"BoughtCavity", "CAVITY"}}, 6.0);

    ImGui::NewFrame();
    ImGui::SetNextWindowSize({900, 840});
    ImGui::Begin("Enclosure DFM");
    studio.draw(board, {}, {}, 1);
    ImGui::End();
    ImGui::Render();

    CHECK(ImGui::GetDrawData()->TotalVtxCount > 100);
    CHECK_FALSE(studio.dfm_report().ok());
    REQUIRE(studio.step_drift_report().has_value());
    CHECK_FALSE(studio.step_drift_report()->ok());
    ImGui::DestroyContext(context);
}
#endif
