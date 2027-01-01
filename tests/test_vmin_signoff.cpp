// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "dc_cases.hpp"
#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/rf_feed_poc_audit.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/vmin_signoff.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

constexpr double kTestPi = 3.14159265358979323846;

CopperPad make_rect_pad(const std::string& net,
                        const std::string& ref,
                        const std::string& pin,
                        int layer,
                        Vec2 center,
                        double w_um,
                        double h_um) {
    CopperPad p;
    p.net = net;
    p.ref = ref;
    p.pin = pin;
    p.layer = layer;
    p.center_um = center;
    p.shape_um = Shape::rect(
        center.x - 0.5 * w_um, center.y - 0.5 * h_um,
        center.x + 0.5 * w_um, center.y + 0.5 * h_um);
    p.id = ref + "-" + pin;
    return p;
}

CopperPour make_rect_pour(const std::string& net,
                          int layer,
                          double x0,
                          double y0,
                          double x1,
                          double y1,
                          const std::string& id) {
    CopperPour z;
    z.net = net;
    z.layer = layer;
    z.id = id;
    z.outline_um = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    return z;
}

struct ScopedTempDir {
    std::filesystem::path dir;
    explicit ScopedTempDir(const std::string& tag) {
        dir = std::filesystem::temp_directory_path() / ("kr_vmin_test_" + tag);
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string write_file(const std::string& name, const std::string& content) const {
        const auto p = dir / name;
        std::ofstream f(p, std::ios::binary);
        f << content;
        return p.string();
    }
    std::string path(const std::string& name) const { return (dir / name).string(); }
    static std::string read_file(const std::string& p) {
        std::ifstream f(p, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }
};

// Minimal synthetic 2-layer KiCad PCB with 1V2 supply (J1-1 -> narrow neck -> U1-1),
// GND return (U1-2 -> J1-2), and a sense tap (J1-1 -> R3-1).
std::string make_synthetic_kicad_pcb() {
    return R"((kicad_pcb (version 20241229) (generator "hyperroute_test")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "core") (thickness 1.53) (epsilon_r 4.5))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
  )
  (net 0 "")
  (net 1 "1V2")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
  (footprint "Test:Conn" (layer "F.Cu") (at 2 3)
    (property "Reference" "J1")
    (property "Value" "HDR")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "1V2"))
    (pad "2" smd rect (at 0 4) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "Test:Hub" (layer "F.Cu") (at 16 3)
    (property "Reference" "U1")
    (property "Value" "USB5744")
    (property "MPN" "USB5744-I/2G")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "1V2"))
    (pad "2" smd rect (at 0 4) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "Test:Res" (layer "F.Cu") (at 2 1)
    (property "Reference" "R3")
    (property "Value" "10k")
    (pad "1" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "1V2"))
  )
  (segment (start 2 3) (end 16 3) (width 0.11) (layer "F.Cu") (net 1))
  (segment (start 2 3) (end 2 1) (width 0.20) (layer "F.Cu") (net 1))
  (segment (start 2 7) (end 16 7) (width 1.0) (layer "F.Cu") (net 2))
)
)";
}

}  // namespace

TEST_CASE("vmin_signoff: (a) analytic strip-plus-via resistor network matches hand calculation within 2%",
          "[vmin_signoff][item188]") {
    ThermalDcBoard board;
    board.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    board.materials.ambient_c = 20.0;
    board.materials.via_plating_um = 20.0;
    board.domain_um = {0.0, 0.0, 20500.0, 8000.0};

    // Supply 1V2: 500 um wide strip on F.Cu (x=0..10500), via at (10250, 2250),
    // 500 um wide strip on B.Cu (x=10000..20500). Grid 500 um => exact 1-cell-wide 1D strip.
    board.pads.push_back(make_rect_pad("1V2", "J1", "1", 0, {250.0, 2250.0}, 500.0, 500.0));
    board.pads.push_back(make_rect_pad("1V2", "U1", "1", 1, {20250.0, 2250.0}, 500.0, 500.0));
    board.tracks.push_back({"1V2", 0, {250.0, 2250.0}, {10250.0, 2250.0}, 500.0, "tr_top"});
    board.tracks.push_back({"1V2", 1, {10250.0, 2250.0}, {20250.0, 2250.0}, 500.0, "tr_bot"});
    board.vias.push_back({"1V2", {10250.0, 2250.0}, 300.0, 500.0, 0, 1, -1.0, "v_mid"});

    // Ground return GND: 500 um wide strip on B.Cu from U1-2 (20250, 5750) to J1-2 (250, 5750).
    board.pads.push_back(make_rect_pad("GND", "J1", "2", 1, {250.0, 5750.0}, 500.0, 500.0));
    board.pads.push_back(make_rect_pad("GND", "U1", "2", 1, {20250.0, 5750.0}, 500.0, 500.0));
    board.tracks.push_back({"GND", 1, {250.0, 5750.0}, {20250.0, 5750.0}, 500.0, "tr_gnd"});

    VminCaseSpec spec;
    spec.name = "analytic_strip_via";
    spec.net = "1V2";
    spec.reference = {"J1", "1"};
    spec.v_source_nom_v = 1.20;
    spec.v_source_min_v = 1.20;
    spec.case_v_min_v = 1.08;
    spec.include_return_drop = true;
    spec.return_net = "GND";
    spec.via_wall_um = 20.0;
    spec.ambient_c = 20.0;
    spec.grid_pitch_um = 500.0;
    spec.coupled_thermal = false;
    spec.terminals.push_back({"U1", "1", -1.0, 1.08, false, std::nullopt, std::nullopt, "2"});

    const auto res20 = evaluate_vmin_signoff_case(board, spec);
    CAPTURE(res20.error);
    REQUIRE(res20.ok);
    REQUIRE(res20.pins.size() == 1);

    const double sigma = board.materials.copper_sigma_20c_s_m;
    const double r_strip_10mm = 10e-3 / (sigma * 500e-6 * 35e-6);
    const double area_via_20 = kTestPi * (300.0 - 20.0) * 20.0 * 1e-12;
    const double r_via_20 = 1635e-6 / (sigma * area_via_20);
    const double dv_sup_expected_20 = 1.0 * (2.0 * r_strip_10mm + r_via_20);
    const double dv_ret_expected = 1.0 * (2.0 * r_strip_10mm);
    const double v_pin_expected_20 = 1.20 - dv_sup_expected_20 - dv_ret_expected;

    const auto& p20 = res20.pins.front();
    CHECK(p20.dv_supply_v == Approx(dv_sup_expected_20).epsilon(0.02));
    CHECK(p20.dv_return_v == Approx(dv_ret_expected).epsilon(0.02));
    CHECK(p20.v_pin_v == Approx(v_pin_expected_20).epsilon(0.005));
    CHECK(p20.return_pin_used == "2");
    CHECK(p20.vmin_checked);
    CHECK(p20.vmin_passed);
    CHECK(res20.assumptions.via_wall_um == Approx(20.0));
    CHECK(res20.disclaimer == kThermalDcDisclaimer);

    // Changing plated via barrel wall thickness from 20 um to 25 um reduces supply drop by exact via delta.
    spec.via_wall_um = 25.0;
    const auto res25 = evaluate_vmin_signoff_case(board, spec);
    REQUIRE(res25.ok);
    const double area_via_25 = kTestPi * (300.0 - 25.0) * 25.0 * 1e-12;
    const double r_via_25 = 1635e-6 / (sigma * area_via_25);
    const double expected_delta = r_via_20 - r_via_25;
    CHECK((res20.pins[0].dv_supply_v - res25.pins[0].dv_supply_v) == Approx(expected_delta).epsilon(0.02));
    CHECK(res25.assumptions.via_wall_um == Approx(25.0));
}

TEST_CASE("vmin_signoff: (b) 1.20 V dual-load 0.11 mm x 13 mm neck fails v_min and flags split-pour bridge",
          "[vmin_signoff][item188]") {
    SECTION("dual 0.515 A loads over 0.11 mm x 13 mm inner neck drop below 1.08 V") {
        ThermalDcBoard board;
        board.stackup.layer_names = {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};
        board.stackup.layer_thickness_um = {35.0, 15.2, 15.2, 35.0};
        board.stackup.layer_thickness_source = {
            ThicknessSource::Stackup, ThicknessSource::Stackup,
            ThicknessSource::Stackup, ThicknessSource::Stackup};
        board.stackup.dielectric_um = {200.0, 1100.0, 200.0};
        board.materials.ambient_c = 25.0;
        board.materials.via_plating_um = 20.0;
        board.domain_um = {0.0, 0.0, 22000.0, 6000.0};

        // Reference source pad at x=1000, U1 at x=14000 (13 mm neck), U2 at x=20000 (+6 mm neck).
        board.pads.push_back(make_rect_pad("1V2", "L1", "2", 1, {1000.0, 3000.0}, 600.0, 600.0));
        board.pads.push_back(make_rect_pad("1V2", "U1", "1", 1, {14000.0, 3000.0}, 500.0, 500.0));
        board.pads.push_back(make_rect_pad("1V2", "U2", "1", 1, {20000.0, 3000.0}, 500.0, 500.0));
        board.tracks.push_back({"1V2", 1, {1000.0, 3000.0}, {14000.0, 3000.0}, 110.0, "neck_13mm"});
        board.tracks.push_back({"1V2", 1, {14000.0, 3000.0}, {20000.0, 3000.0}, 110.0, "neck_u2"});

        VminCaseSpec spec;
        spec.name = "pd_hub_1v2";
        spec.net = "1V2";
        spec.reference = {"L1", "2"};
        spec.v_source_nom_v = 1.20;
        spec.v_source_min_v = 1.20;
        spec.grid_pitch_um = 110.0;
        spec.via_wall_um = 20.0;
        spec.coupled_thermal = true;
        // Leave U1 v_min unset so part-cache lookup supplies 1.08 V; give U2 explicit device_v_min.
        spec.device_v_min_v["U2"] = 1.08;
        spec.terminals.push_back({"U1", "1", -0.515, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});
        spec.terminals.push_back({"U2", "1", -0.515, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});

        std::map<std::string, double> part_cache_vmin{{"U1", 1.08}};
        const auto res = evaluate_vmin_signoff_case(board, spec, &part_cache_vmin);
        CAPTURE(res.error);
        REQUIRE(res.ok);
        CHECK_FALSE(res.passed);
        REQUIRE(res.pins.size() == 2);
        CHECK(res.pins[0].v_min_source == VminSource::PartCache);
        CHECK(res.pins[1].v_min_source == VminSource::Device);
        CHECK(res.pins[0].v_pin_v < 1.08);
        CHECK(res.pins[1].v_pin_v < 1.08);
        CHECK_FALSE(res.pins[0].vmin_passed);
        CHECK_FALSE(res.pins[1].vmin_passed);
        CHECK(res.vmin_failures == 2);
        CHECK(res.power_track_failures >= 1);
        CHECK(res.series_neck_count >= 1);
        CHECK(res.worst_pin_id == "U2-1");

        const auto json = format_vmin_signoff_json(res);
        CHECK_THAT(json, ContainsSubstring("\"vmin.pin_undervoltage\""));
        CHECK_THAT(json, ContainsSubstring("\"vmin.power_track_ampacity\""));
        CHECK_THAT(json, ContainsSubstring("\"part_cache\""));
        CHECK_THAT(json, ContainsSubstring(kThermalDcDisclaimer));
    }

    SECTION("thin series track bridging split 3.3 V pours is explicitly flagged") {
        ThermalDcBoard board;
        board.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
        board.domain_um = {0.0, 0.0, 26000.0, 10000.0};

        board.pours.push_back(make_rect_pour("3V3", 0, 1000.0, 1000.0, 11000.0, 9000.0, "pour_left"));
        board.pours.push_back(make_rect_pour("3V3", 0, 15000.0, 1000.0, 25000.0, 9000.0, "pour_right"));
        board.tracks.push_back({"3V3", 0, {10800.0, 5000.0}, {15200.0, 5000.0}, 150.0, "bridge_neck"});
        board.pads.push_back(make_rect_pad("3V3", "U_REG", "1", 0, {3000.0, 5000.0}, 1000.0, 1000.0));
        board.pads.push_back(make_rect_pad("3V3", "U_LOAD", "1", 0, {22000.0, 5000.0}, 1000.0, 1000.0));

        VminCaseSpec spec;
        spec.name = "split_pour_3v3";
        spec.net = "3V3";
        spec.reference = {"U_REG", "1"};
        spec.v_source_nom_v = 3.30;
        spec.v_source_min_v = 3.25;
        spec.case_v_min_v = 3.00;
        spec.grid_pitch_um = 200.0;
        spec.terminals.push_back({"U_LOAD", "1", -1.5, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});

        const auto res = evaluate_vmin_signoff_case(board, spec);
        CAPTURE(res.error);
        REQUIRE(res.ok);
        CHECK_FALSE(res.passed);
        REQUIRE(res.series_necks.size() >= 1);
        CHECK(res.series_necks.front().kind == NeckKind::SplitPourBridge);
        CHECK(res.series_necks.front().element_id == "bridge_neck");
        CHECK(res.series_necks.front().pour_a_id == "pour_left");
        CHECK(res.series_necks.front().pour_b_id == "pour_right");

        const auto json = format_vmin_signoff_json(res);
        CHECK_THAT(json, ContainsSubstring("\"split_pour_bridge\""));
        CHECK_THAT(json, ContainsSubstring("\"vmin.series_pour_neck\""));
        const auto html = render_vmin_signoff_html(res);
        CHECK_THAT(html, ContainsSubstring("split_pour_bridge"));
        CHECK_THAT(html, ContainsSubstring("FAIL"));
    }

    SECTION("single pinched pour constriction is flagged") {
        ThermalDcBoard board;
        board.stackup = ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
        board.domain_um = {0.0, 0.0, 20000.0, 10000.0};

        // Single concave polygon: two 8x8 mm lobes joined by a 0.25 mm pinched pour neck.
        CopperPour pinched;
        pinched.net = "3V3";
        pinched.layer = 0;
        pinched.id = "pinched_pour";
        pinched.outline_um = {
            {1000.0, 1000.0}, {9000.0, 1000.0}, {9000.0, 4875.0},
            {11000.0, 4875.0}, {11000.0, 1000.0}, {19000.0, 1000.0},
            {19000.0, 9000.0}, {11000.0, 9000.0}, {11000.0, 5125.0},
            {9000.0, 5125.0}, {9000.0, 9000.0}, {1000.0, 9000.0}};
        board.pours.push_back(std::move(pinched));
        board.pads.push_back(make_rect_pad("3V3", "J1", "1", 0, {3000.0, 5000.0}, 1000.0, 1000.0));
        board.pads.push_back(make_rect_pad("3V3", "U1", "1", 0, {17000.0, 5000.0}, 1000.0, 1000.0));

        VminCaseSpec spec;
        spec.name = "pinched_pour_3v3";
        spec.net = "3V3";
        spec.reference = {"J1", "1"};
        spec.v_source_min_v = 3.30;
        spec.case_v_min_v = 3.00;
        spec.grid_pitch_um = 250.0;
        spec.coupled_thermal = false;
        spec.terminals.push_back({"U1", "1", -2.5, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});

        const auto res = evaluate_vmin_signoff_case(board, spec);
        CAPTURE(res.error);
        REQUIRE(res.ok);
        CHECK_FALSE(res.passed);
        bool saw_constriction = false;
        for (const auto& n : res.series_necks) {
            if (n.kind == NeckKind::PourConstriction) saw_constriction = true;
        }
        CHECK(saw_constriction);
    }
}

TEST_CASE("vmin_signoff: (c) 5 A buck with 0.20 mm sense tap and 10-via cluster gives 0 false failures and trips injected 50 mOhm Kelvin leg",
          "[vmin_signoff][item188]") {
    auto make_buck_board = [](bool inject_50mohm_kelvin, int via_count) {
        ThermalDcBoard board;
        board.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
        board.materials.ambient_c = 25.0;
        board.materials.via_plating_um = 25.0;
        board.domain_um = {0.0, 0.0, 24000.0, 18000.0};

        // Top pour (F.Cu) receives 5 A at L1-2; bottom pour (B.Cu) delivers 5 A to J2-1.
        board.pours.push_back(make_rect_pour("VOUT", 0, 2000.0, 4000.0, 14000.0, 12000.0, "pour_top"));
        board.pours.push_back(make_rect_pour("VOUT", 1, 8000.0, 4000.0, 22000.0, 12000.0, "pour_bot"));
        board.pads.push_back(make_rect_pad("VOUT", "L1", "2", 0, {4000.0, 8000.0}, 2000.0, 2000.0));
        board.pads.push_back(make_rect_pad("VOUT", "J2", "1", 1, {20000.0, 8000.0}, 2000.0, 2000.0));

        // 10-via (2x5) parallel stitching cluster at 1.0 mm pitch connecting F.Cu pour to B.Cu pour.
        for (int i = 0; i < via_count; ++i) {
            const double vx = 10000.0 + static_cast<double>(i % 2) * 1000.0;
            const double vy = 6000.0 + static_cast<double>(i / 2) * 1000.0;
            board.vias.push_back(
                {"VOUT", {vx, vy}, 300.0, 600.0, 0, 1, -1.0, "stitch_" + std::to_string(i)});
        }

        // High-impedance feedback sense tap (0.20 mm) to R3-1.
        if (!inject_50mohm_kelvin) {
            board.pads.push_back(make_rect_pad("VOUT", "R3", "1", 0, {6000.0, 2000.0}, 500.0, 500.0));
            board.tracks.push_back({"VOUT", 0, {6000.0, 4000.0}, {6000.0, 2000.0}, 200.0, "fb_sense_tap"});
        } else {
            // Inject >50 mOhm into the Kelvin leg using a 0.10 mm x 12 mm resistive leg (~60 mOhm).
            board.pads.push_back(make_rect_pad("VOUT", "R3", "1", 0, {18000.0, 2000.0}, 500.0, 500.0));
            board.tracks.push_back({"VOUT", 0, {6000.0, 4000.0}, {6000.0, 2000.0}, 200.0, "fb_sense_tap"});
            board.tracks.push_back({"VOUT", 0, {6000.0, 2000.0}, {18000.0, 2000.0}, 100.0, "kelvin_50mohm_leg"});
        }

        // Second microamp bias tap (0.20 mm, -50 uA) to U1-5, auto-classified as Sense.
        board.pads.push_back(make_rect_pad("VOUT", "U1", "5", 0, {4000.0, 14500.0}, 500.0, 500.0));
        board.tracks.push_back({"VOUT", 0, {4000.0, 12000.0}, {4000.0, 14500.0}, 200.0, "bias_tap"});
        return board;
    };

    VminCaseSpec spec;
    spec.name = "buck_5a_vout";
    spec.net = "VOUT";
    spec.reference = {"L1", "2"};
    spec.v_source_nom_v = 5.00;
    spec.v_source_min_v = 4.95;
    spec.case_v_min_v = 4.75;
    spec.via_wall_um = 25.0;
    spec.grid_pitch_um = 200.0;
    spec.coupled_thermal = false;
    spec.terminals.push_back({"J2", "1", -5.0, 4.75, false, std::nullopt, std::nullopt, std::nullopt});
    spec.terminals.push_back({"R3", "1", 0.0, std::nullopt, true, 40.0, std::nullopt, std::nullopt});
    spec.terminals.push_back({"U1", "5", -50e-6, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});

    SECTION("baseline 10-via stitching cluster and 0.20 mm sense/bias taps produce 0 false failures") {
        const auto res = evaluate_vmin_signoff_case(make_buck_board(false, 10), spec);
        CAPTURE(res.error);
        REQUIRE(res.ok);
        CHECK(res.passed);
        CHECK(res.power_track_failures == 0);
        CHECK(res.via_cluster_failures == 0);
        CHECK(res.vmin_failures == 0);
        CHECK(res.kelvin_sense_failures == 0);
        CHECK(res.sense_tracks_exempt == 2);
        REQUIRE(res.via_clusters.size() == 1);
        CHECK(res.via_clusters[0].via_count == 10);
        CHECK(res.via_clusters[0].branch_kind == BranchKind::Power);
        CHECK(res.via_clusters[0].total_current_a == Approx(5.0).epsilon(0.05));
        CHECK(res.via_clusters[0].ampacity_passed);
        REQUIRE(res.pins.size() == 3);
        CHECK(res.pins[0].branch_kind == BranchKind::Power);
        CHECK(res.pins[0].vmin_passed);
        CHECK(res.pins[1].branch_kind == BranchKind::Sense);
        REQUIRE(res.pins[1].sense_leg_mohm.has_value());
        CHECK(*res.pins[1].sense_leg_mohm < 40.0);
        CHECK(res.pins[1].sense_resistance_checked);
        CHECK(res.pins[1].sense_resistance_passed);
        CHECK(res.pins[2].branch_kind == BranchKind::Sense);
    }

    SECTION("injecting 50 mOhm into the Kelvin leg trips max_sense_mohm with 0 false ampacity failures") {
        const auto res = evaluate_vmin_signoff_case(make_buck_board(true, 10), spec);
        CAPTURE(res.error);
        REQUIRE(res.ok);
        CHECK_FALSE(res.passed);
        CHECK(res.power_track_failures == 0);
        CHECK(res.via_cluster_failures == 0);
        CHECK(res.vmin_failures == 0);
        CHECK(res.kelvin_sense_failures == 1);
        REQUIRE(res.pins[1].sense_leg_mohm.has_value());
        CHECK(*res.pins[1].sense_leg_mohm > 50.0);
        CHECK_FALSE(res.pins[1].sense_resistance_passed);
        const auto json = format_vmin_signoff_json(res);
        CHECK_THAT(json, ContainsSubstring("\"vmin.kelvin_sense_resistance\""));
    }

    SECTION("single via carrying 5 A fails via cluster ampacity") {
        const auto res = evaluate_vmin_signoff_case(make_buck_board(false, 1), spec);
        CAPTURE(res.error);
        REQUIRE(res.ok);
        CHECK_FALSE(res.passed);
        CHECK(res.via_cluster_failures == 1);
        REQUIRE(res.via_clusters.size() == 1);
        CHECK(res.via_clusters[0].via_count == 1);
        CHECK_FALSE(res.via_clusters[0].ampacity_passed);
        const auto json = format_vmin_signoff_json(res);
        CHECK_THAT(json, ContainsSubstring("\"vmin.via_cluster_ampacity\""));
    }
}

TEST_CASE("vmin_signoff: (d) CLI --dc-cases + --part-data 1t==4t determinism, Decision 39 labels, and audit integration",
          "[vmin_signoff][dc-cases][cli][item188]") {
    ScopedTempDir tmp("cli_det");
    const std::string pcb_path = tmp.write_file("board.kicad_pcb", make_synthetic_kicad_pcb());
    const auto pcb = read_kicad_pcb_file(pcb_path);

    // Populate a deterministic PartDataCache with v_in_min_v = 1.08 V for USB5744.
    PartDataCache cache;
    const auto queries = extract_board_part_queries(pcb);
    bool added_hub = false;
    for (const auto& q : queries) {
        if (q.mpn == "USB5744-I/2G") {
            PartThermalElectricalRecord rec;
            rec.key = q;
            rec.role = PartRole::IcOther;
            rec.provenance.provider = "test_cache";
            rec.provenance.read_method = "structured_field";
            rec.v_in_min_v = {1.08, PartValueQualification::MinGuaranteed, "core rail", "V"};
            std::string put_err;
            REQUIRE(cache.put(rec, false, &put_err));
            added_hub = true;
        }
    }
    REQUIRE(added_hub);
    const std::string cache_path = tmp.path("parts.json");
    REQUIRE(cache.save_to_file(cache_path));

    const auto resolved_map = resolve_part_vmin_map(pcb, cache);
    REQUIRE(resolved_map.contains("U1"));
    CHECK(resolved_map.at("U1") == Approx(1.08));

    const std::string cases_path = tmp.write_file("cases.json", R"({
  "schema_version": 1,
  "grid_pitch_um": 200,
  "via_wall_um": 20,
  "ambient_c": 25,
  "cases": [
    {
      "name": "Rail_1V2",
      "net": "1V2",
      "reference": {"ref": "J1", "pin": "1"},
      "v_source_nom": 1.20,
      "v_source_min": 1.20,
      "return_net": "GND",
      "include_return_drop": true,
      "return_reference": {"ref": "J1", "pin": "2"},
      "terminals": [
        {"ref": "U1", "pin": "1", "current_a": -1.5, "return_pin": "2"}
      ],
      "sense_pins": [
        {"ref": "R3", "pin": "1", "max_sense_mohm": 30.0}
      ],
      "power_w": {"U1": 0.1}
    }
  ]
})");

    auto run_with_threads = [&](const std::string& threads, const std::string& json_out,
                                const std::string& html_out) {
        std::ostringstream out, err;
        const int code = run_cli(
            {"--pcb-in", pcb_path, "--dc-cases", cases_path, "--part-data", cache_path,
             "--threads", threads, "--report", json_out, "--report-html", html_out},
            out, err);
        CAPTURE(err.str());
        REQUIRE(code == kExitOk);
    };

    const std::string j1 = tmp.path("r1.json");
    const std::string h1 = tmp.path("r1.html");
    const std::string j4 = tmp.path("r4.json");
    const std::string h4 = tmp.path("r4.html");
    run_with_threads("1", j1, h1);
    run_with_threads("4", j4, h4);

    const std::string json1 = ScopedTempDir::read_file(j1);
    const std::string json4 = ScopedTempDir::read_file(j4);
    const std::string html1 = ScopedTempDir::read_file(h1);
    const std::string html4 = ScopedTempDir::read_file(h4);
    CHECK(json1 == json4);
    CHECK(html1 == html4);

    // Decision 39 disclaimer and physical assumptions serialized in both JSON and HTML.
    CHECK_THAT(json1, ContainsSubstring(kThermalDcDisclaimer));
    CHECK_THAT(json1, ContainsSubstring("\"vmin_signoff\":"));
    CHECK_THAT(json1, ContainsSubstring("\"via_wall_um\":20"));
    CHECK_THAT(json1, ContainsSubstring("\"ambient_c\":25"));
    CHECK_THAT(json1, ContainsSubstring("\"copper_um\":35"));
    CHECK_THAT(json1, ContainsSubstring("\"dx_um\":"));
    CHECK_THAT(json1, ContainsSubstring("\"v_min_source\":\"part_cache\""));
    CHECK_THAT(json1, ContainsSubstring("\"include_return_drop\":true"));
    CHECK_THAT(html1, ContainsSubstring(kThermalDcDisclaimer));
    CHECK_THAT(html1, ContainsSubstring("V_min sign-off"));
    CHECK_THAT(html1, ContainsSubstring("Via wall 20.000"));
    CHECK_THAT(html1, ContainsSubstring("part_cache"));

    // BoardAudit & UnifiedAuditReport integration (omitted when empty, present when configured).
    const auto empty_audit = run_unified_board_audit(pcb);
    CHECK(format_unified_audit_json(empty_audit).find("\"vmin_signoff\"") == std::string::npos);

    UnifiedAuditOptions uopt;
    uopt.board_name = "synthetic_1v2";
    VminCaseSpec vc;
    vc.name = "Audit_1V2";
    vc.net = "1V2";
    vc.reference = {"J1", "1"};
    vc.v_source_min_v = 1.20;
    vc.via_wall_um = 20.0;
    vc.grid_pitch_um = 200.0;
    vc.terminals.push_back({"U1", "1", -1.5, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});
    uopt.board_audit.vmin_signoff_cases.push_back(vc);
    uopt.board_audit.vmin_part_cache = &cache;

    const auto ures = run_unified_board_audit(pcb, nullptr, uopt);
    REQUIRE(ures.board_audit.vmin_signoff.size() == 1);
    CHECK(ures.board_audit.vmin_signoff.front().ok);
    const std::string ba_json = format_board_audit_json(ures.board_audit);
    const std::string ua_json = format_unified_audit_json(ures);
    const std::string ua_html = render_unified_audit_html(ures);
    CHECK_THAT(ba_json, ContainsSubstring("\"vmin_signoff\":"));
    CHECK_THAT(ua_json, ContainsSubstring("\"vmin_signoff\":"));
    CHECK_THAT(ua_html, ContainsSubstring("Power-Rail V_min Sign-Off"));
    CHECK_THAT(ua_html, ContainsSubstring(kThermalDcDisclaimer));

    // Invalid --part-data file returns kExitSimulationFailed cleanly.
    {
        std::ostringstream out, err;
        const int code = run_cli(
            {"--pcb-in", pcb_path, "--dc-cases", cases_path,
             "--part-data", tmp.path("missing.json")},
            out, err);
        CHECK(code == kExitSimulationFailed);
        CHECK_THAT(err.str(), ContainsSubstring("--part-data"));
    }
}

TEST_CASE("vmin_signoff: validation rejects malformed specs cleanly", "[vmin_signoff][item188]") {
    const auto pcb = read_kicad_pcb(make_synthetic_kicad_pcb());
    const auto board = ThermalDcBoard::from_kicad_pcb(pcb);

    VminCaseSpec base;
    base.name = "bad";
    base.net = "1V2";
    base.reference = {"J1", "1"};
    base.terminals.push_back({"U1", "1", -0.5, 1.08, false, std::nullopt, std::nullopt, std::nullopt});

    {
        auto s = base;
        s.net.clear();
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals.clear();
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.grid_pitch_um = 0.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.via_wall_um = -5.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.ambient_c = 500.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.include_return_drop = true;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.v_source_min_v = -1.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals.push_back({"R3", "1", 0.0, std::nullopt, true, 10.0, PadRef{"R3", "1"}, std::nullopt});
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    // Strict JSON parser rejects invalid dc-cases schema options.
    CHECK_THROWS_AS(
        simulate_dc_cases(board, R"({"schema_version":1,"via_wall_um":-1,"cases":[
            {"name":"c","net":"1V2","reference":{"ref":"J1","pin":"1"},
             "terminals":[{"ref":"U1","pin":"1","current_a":-0.1}]}]})", false),
        std::invalid_argument);
    CHECK_THROWS_AS(
        simulate_dc_cases(board, R"({"schema_version":1,"ambient_c":999,"cases":[
            {"name":"c","net":"1V2","reference":{"ref":"J1","pin":"1"},
             "terminals":[{"ref":"U1","pin":"1","current_a":-0.1}]}]})", false),
        std::invalid_argument);
    CHECK_THROWS_AS(
        simulate_dc_cases(board, R"({"schema_version":1,"cases":[
            {"name":"c","net":"1V2","reference":{"ref":"J1","pin":"1"},
             "include_return_drop":true,
             "terminals":[{"ref":"U1","pin":"1","current_a":-0.1}]}]})", false),
        std::runtime_error);
    CHECK_THROWS_AS(
        simulate_dc_cases(board, R"({"schema_version":1,"cases":[
            {"name":"c","net":"1V2","reference":{"ref":"J1","pin":"1"},
             "parallel_via_sharing_factor":1.5,
             "terminals":[{"ref":"U1","pin":"1","current_a":-0.1}]}]})", false),
        std::runtime_error);
    CHECK_THROWS_AS(
        simulate_dc_cases(board, R"({"schema_version":1,"cases":[
            {"name":"c","net":"1V2","reference":{"ref":"J1","pin":"1"},
             "v_min":"bad",
             "terminals":[{"ref":"U1","pin":"1","current_a":-0.1}]}]})", false),
        std::runtime_error);

    // Additional direct spec validation checks.
    {
        auto s = base;
        s.sense_current_threshold_a = -1.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.parallel_via_sharing_factor = 1.5;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.v_source_nom_v = -2.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.reference = {"NOPE", "1"};
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals[0].current_a = std::numeric_limits<double>::infinity();
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals[0].v_min_v = -1.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals[0].max_sense_mohm = -1.0;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals.push_back(s.terminals[0]);
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals[0].ref = "MISSING";
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.power_w["U1"] = -0.1;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.include_return_drop = true;
        s.return_net = "GND";
        s.return_reference = PadRef{"NOPE", "2"};
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.include_return_drop = true;
        s.return_net = "NO_NET";
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.include_return_drop = true;
        s.return_net = "GND";
        s.terminals[0].return_pin = "99";
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        auto s = base;
        s.terminals.push_back({"R3", "1", 0.0, std::nullopt, true, 10.0, PadRef{"NOPE", "1"}, std::nullopt});
        CHECK_FALSE(evaluate_vmin_signoff_case(board, s).ok);
    }
    {
        ThermalDcReport bad_rep;
        CHECK_FALSE(evaluate_vmin_signoff_case(board, base, nullptr, &bad_rep).ok);
    }
}

TEST_CASE("vmin_signoff: extended schema fields, sense via clusters, touching pours, and auto-return lookup",
          "[vmin_signoff][dc-cases][item188]") {
    ThermalDcBoard board;
    board.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    board.materials.ambient_c = 25.0;
    board.domain_um = {0.0, 0.0, 22000.0, 14000.0};

    // Two overlapping pours on F.Cu forming one island, plus an inside-pour track and a TH pad.
    board.pours.push_back(make_rect_pour("3V3", 0, 1000.0, 2000.0, 10000.0, 7000.0, "p1"));
    board.pours.push_back(make_rect_pour("3V3", 0, 9500.0, 2000.0, 19000.0, 7000.0, "p2"));
    board.tracks.push_back({"3V3", 0, {3000.0, 4500.0}, {16000.0, 4500.0}, 500.0, "inside_tr"});

    CopperPad ref_pad = make_rect_pad("3V3", "J1", "1", 0, {2500.0, 4500.0}, 1000.0, 1000.0);
    ref_pad.top_layer = 0;
    ref_pad.bot_layer = 1;
    ref_pad.drill_um = 400.0;
    board.pads.push_back(ref_pad);
    board.pads.push_back(make_rect_pad("3V3", "U1", "1", 0, {17500.0, 4500.0}, 1000.0, 1000.0));

    // Sense branch going through a via to B.Cu to reach R5-1 (sense via cluster exempt!).
    board.tracks.push_back({"3V3", 0, {5000.0, 2000.0}, {5000.0, 1000.0}, 200.0, "sense_top"});
    board.vias.push_back({"3V3", {5000.0, 1000.0}, 250.0, 500.0, 0, 1, -1.0, "sense_via"});
    board.tracks.push_back({"3V3", 1, {5000.0, 1000.0}, {7000.0, 1000.0}, 200.0, "sense_bot"});
    board.pads.push_back(make_rect_pad("3V3", "R5", "1", 1, {7000.0, 1000.0}, 500.0, 500.0));

    // Return net GND with auto-inferred return pad (no explicit return_pin).
    board.pours.push_back(make_rect_pour("GND", 1, 1000.0, 9000.0, 19000.0, 13000.0, "gnd_pour"));
    board.pads.push_back(make_rect_pad("GND", "J1", "2", 1, {2500.0, 11000.0}, 1000.0, 1000.0));
    board.pads.push_back(make_rect_pad("GND", "U1", "2", 1, {17500.0, 11000.0}, 1000.0, 1000.0));

    // Test standalone evaluate_vmin_signoff_case with power_w, auto-inferred return, and sense via cluster.
    VminCaseSpec spec;
    spec.name = "extended_case";
    spec.net = "3V3";
    spec.reference = {"J1", "1"};
    spec.v_source_nom_v = 3.30;
    spec.v_source_min_v = 3.25;
    spec.device_v_min_v["U1-1"] = 3.00;
    spec.default_max_sense_mohm = 80.0;
    spec.include_return_drop = true;
    spec.return_net = "GND";
    spec.grid_pitch_um = 250.0;
    spec.power_w["U1"] = 0.05;
    spec.terminals.push_back({"U1", "1", -1.0, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});
    spec.terminals.push_back({"R5", "1", 0.0, std::nullopt, true, std::nullopt, PadRef{"J1", "1"}, std::nullopt});

    const auto res = evaluate_vmin_signoff_case(board, spec);
    CAPTURE(res.error);
    REQUIRE(res.ok);
    CHECK(res.passed);
    CHECK(res.sense_via_clusters_exempt == 1);
    CHECK(res.via_cluster_failures == 0);
    CHECK(res.pins[0].v_min_source == VminSource::Terminal);
    CHECK(res.pins[0].return_pin_used == "2");
    CHECK(res.pins[0].dv_return_v > 0.0);
    bool saw_inside = false;
    for (const auto& ta : res.track_audits) {
        if (ta.track_id == "inside_tr" && ta.inside_pour) saw_inside = true;
    }
    CHECK(saw_inside);
    const auto html = render_vmin_signoff_html(res);
    CHECK_THAT(html, ContainsSubstring("Via clusters:"));

    // Exercise all extended JSON fields in simulate_dc_cases.
    const std::string json_cases = R"({
      "schema_version": 1,
      "grid_pitch_um": 250,
      "cases": [
        {
          "name": "JsonAllFields",
          "net": "3V3",
          "reference": {"ref": "J1", "pin": "1"},
          "via_wall_um": 22,
          "ambient_c": 30,
          "v_source_nom": 3.30,
          "v_source_min": 3.25,
          "v_min": {"U1": 3.00},
          "device_v_min": {"U1-1": 3.05},
          "max_sense_mohm": 80,
          "sense_current_threshold_a": 0.002,
          "via_cluster_pitch_um": 2000,
          "delta_t_c": 15,
          "parallel_via_sharing_factor": 0.9,
          "return_net": "GND",
          "include_return_drop": true,
          "return_reference": {"ref": "J1", "pin": "2"},
          "return_terminals": [{"ref": "U1", "pin": "2", "current_a": 1.0}],
          "terminals": [
            {"ref": "U1", "pin": "1", "current_a": -1.0, "v_min": 3.05},
            {"ref": "R5", "pin": "1", "current_a": 0.0, "sense": true, "max_sense_mohm": 80,
             "kelvin_reference": {"ref": "J1", "pin": "1"}}
          ]
        },
        {
          "name": "JsonScalarVmin",
          "net": "3V3",
          "reference": {"ref": "J1", "pin": "1"},
          "v_source_min": 3.25,
          "v_min": 3.00,
          "terminals": [{"ref": "U1", "pin": "1", "current_a": -1.0}],
          "sense_pins": [{"ref": "R5", "pin": "1", "max_sense_mohm": 80,
                          "kelvin_reference": {"ref": "J1", "pin": "1"}}]
        }
      ]
    })";
    const auto rep = simulate_dc_cases(board, json_cases, true);
    CHECK_THAT(rep.json, ContainsSubstring("\"JsonAllFields\""));
    CHECK_THAT(rep.json, ContainsSubstring("\"JsonScalarVmin\""));
    CHECK_THAT(rep.json, ContainsSubstring("\"via_wall_um\":22"));
    CHECK_THAT(rep.html, ContainsSubstring("JsonAllFields"));
    CHECK_THAT(rep.html, ContainsSubstring(kThermalDcDisclaimer));
    CHECK(rep.json.find("pad_count") == std::string::npos);
    CHECK(rep.json.find("multi_pad_terminal_assumption") == std::string::npos);
}

TEST_CASE("vmin_signoff: multi-pad reference, v_min load, sense pin, and return terminals",
          "[vmin_signoff][item324]") {
    ThermalDcBoard board;
    board.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    board.materials.ambient_c = 20.0;
    board.domain_um = {0.0, 0.0, 12500.0, 8000.0};

    // Multi-pad supply reference J1-1 (2 pads on 3V3), multi-pad load U1-1 (2 pads on 3V3),
    // multi-pad sense pin R5-1 (2 pads on 3V3).
    board.pads.push_back(make_rect_pad("3V3", "J1", "1", 0, {250, 1250}, 500, 500));
    board.pads.push_back(make_rect_pad("3V3", "J1", "1", 0, {250, 3250}, 500, 500));
    board.pads.push_back(make_rect_pad("3V3", "U1", "1", 0, {12250, 1250}, 500, 500));
    board.pads.push_back(make_rect_pad("3V3", "U1", "1", 0, {12250, 3250}, 500, 500));
    board.pads.push_back(make_rect_pad("3V3", "R5", "1", 0, {2250, 1250}, 500, 500));
    board.pads.push_back(make_rect_pad("3V3", "R5", "1", 0, {2250, 3250}, 500, 500));
    board.tracks.push_back({"3V3", 0, {250, 1250}, {12250, 1250}, 500.0, "sup_a"});
    board.tracks.push_back({"3V3", 0, {250, 3250}, {12250, 3250}, 500.0, "sup_b"});

    // Multi-pad return reference J1-MP (2 pads on GND) and multi-pad return terminal U1-41 (2 pads on GND).
    board.pads.push_back(make_rect_pad("GND", "J1", "MP", 1, {250, 5250}, 500, 500));
    board.pads.push_back(make_rect_pad("GND", "J1", "MP", 1, {250, 7250}, 500, 500));
    board.pads.push_back(make_rect_pad("GND", "U1", "41", 1, {12250, 5250}, 500, 500));
    board.pads.push_back(make_rect_pad("GND", "U1", "41", 1, {12250, 7250}, 500, 500));
    board.tracks.push_back({"GND", 1, {250, 5250}, {12250, 5250}, 500.0, "ret_a"});
    board.tracks.push_back({"GND", 1, {250, 7250}, {12250, 7250}, 500.0, "ret_b"});

    const std::string cases = R"({
      "schema_version": 1,
      "grid_pitch_um": 500,
      "cases": [
        {
          "name": "MultiPadAllRoles",
          "net": "3V3",
          "reference": {"ref": "J1", "pin": "1"},
          "v_source_nom": 3.30,
          "v_source_min": 3.25,
          "v_min": 2.90,
          "return_net": "GND",
          "include_return_drop": true,
          "terminals": [
            {"ref": "U1", "pin": "1", "current_a": -2.0, "v_min": 2.95}
          ],
          "sense_pins": [
            {"ref": "R5", "pin": "1", "max_sense_mohm": 500,
             "kelvin_reference": {"ref": "J1", "pin": "1"}}
          ]
        }
      ]
    })";
    const auto rep = simulate_dc_cases(board, cases, true);
    CHECK_THAT(rep.json, ContainsSubstring(kMultiPadIdealLinkAssumption));
    CHECK_THAT(rep.json, ContainsSubstring("\"pad_count\":2"));
    CHECK_THAT(rep.json, ContainsSubstring("\"reference_terminal\""));
    CHECK_THAT(rep.json, ContainsSubstring("\"return_terminals\""));
    CHECK_THAT(rep.html, ContainsSubstring(kMultiPadIdealLinkAssumption));
    CHECK_THAT(rep.html, ContainsSubstring("U1-41"));
    CHECK_THAT(rep.html, ContainsSubstring("J1-MP"));

    // Verify direct evaluate_vmin_signoff_case fields and pad-order invariance.
    VminCaseSpec spec;
    spec.name = "DirectMultiPad";
    spec.net = "3V3";
    spec.reference = {"J1", "1"};
    spec.v_source_min_v = 3.25;
    spec.include_return_drop = true;
    spec.return_net = "GND";
    spec.grid_pitch_um = 500.0;
    spec.coupled_thermal = false;
    spec.terminals.push_back({"U1", "1", -2.0, 2.95, false, std::nullopt, std::nullopt, std::nullopt});
    spec.terminals.push_back({"R5", "1", 0.0, std::nullopt, true, 500.0, PadRef{"J1", "1"}, std::nullopt});

    const auto res_fwd = evaluate_vmin_signoff_case(board, spec);
    CAPTURE(res_fwd.error);
    REQUIRE(res_fwd.ok);
    REQUIRE(res_fwd.reference_terminal.has_value());
    CHECK(res_fwd.reference_terminal->pad_count == 2);
    REQUIRE(res_fwd.pins.size() == 2);
    CHECK(res_fwd.pins[0].pad_count == 2);
    CHECK(res_fwd.pins[0].pad_shares.size() == 2);
    CHECK(res_fwd.pins[0].pad_shares[0].current_a == Approx(-1.0).margin(1e-5));
    CHECK(res_fwd.pins[0].pad_shares[1].current_a == Approx(-1.0).margin(1e-5));
    CHECK(res_fwd.pins[0].return_pin_used == "41");
    CHECK(res_fwd.pins[1].pad_count == 2);
    CHECK(res_fwd.pins[1].sense_resistance_checked);
    CHECK(res_fwd.pins[1].sense_resistance_passed);
    REQUIRE(res_fwd.return_terminals.size() == 2);
    for (const auto& rt : res_fwd.return_terminals) {
        CHECK(rt.pad_count == 2);
        REQUIRE(rt.pad_shares.size() == 2);
        CHECK(rt.pad_shares[0].current_a + rt.pad_shares[1].current_a == Approx(rt.current_a).margin(1e-5));
    }
    CHECK(res_fwd.assumptions.multi_pad_terminal_assumption == kMultiPadIdealLinkAssumption);

    ThermalDcBoard rev = board;
    std::reverse(rev.pads.begin(), rev.pads.end());
    const auto res_rev = evaluate_vmin_signoff_case(rev, spec);
    REQUIRE(res_rev.ok);
    CHECK(format_vmin_signoff_json(res_rev) == format_vmin_signoff_json(res_fwd));
    CHECK(render_vmin_signoff_html(res_rev) == render_vmin_signoff_html(res_fwd));
}

TEST_CASE("A zero-ohm jumper has a voltage drop, heat loss and current limit", "[vmin_signoff][item808]") {
    ThermalDcBoard board;
    board.stackup = ThermalDcStackup::make_uniform(2, 35, 1600);
    board.domain_um = {0, 0, 6000, 4000};
    board.pads = {make_rect_pad("VCC", "R1", "1", 0, {1250, 1250}, 500, 500),
                  make_rect_pad("VCC", "R1", "2", 0, {4250, 1250}, 500, 500)};
    board.jumpers = {{"R1", "1", "2", 50, 2}};
    board.pad_currents = {{"VCC", "R1", "1", 2, 0}, {"VCC", "R1", "2", -2, std::nullopt}};
    ThermalDcOptions opt;
    opt.cell_size_um = 500;
    opt.named_dc_case = true;
    const auto dc = solve_dc_net(board, "VCC", opt);
    INFO(dc.error);
    REQUIRE(dc.ok);
    REQUIRE(dc.jumpers.size() == 1);
    CHECK(dc.delta_v_v == Approx(0.1));
    CHECK(dc.effective_resistance_ohm == Approx(0.05));
    CHECK(dc.total_joule_w == Approx(0.2));
    CHECK(dc.jumpers.front().loss_w == Approx(0.2));
    CHECK_FALSE(dc.jumpers.front().over_current);
    CHECK(std::count_if(dc.cell_joule_w.begin(), dc.cell_joule_w.end(),
                        [](double w) { return std::abs(w - 0.1) < 1e-10; }) == 2);

    VminCaseSpec spec;
    spec.net = "VCC";
    spec.reference = {"R1", "1"};
    spec.v_source_min_v = 3.3;
    spec.grid_pitch_um = 500;
    spec.coupled_thermal = false;
    spec.terminals.push_back({"R1", "2", -2, 3.21, false, {}, {}, {}});
    auto audit = [&] { return evaluate_vmin_signoff_case(board, spec); };
    const auto low = audit();
    INFO(low.error);
    REQUIRE(low.ok);
    CHECK_FALSE(low.passed);
    CHECK(low.vmin_failures == 1);
    CHECK(low.worst_pin_v == Approx(3.2));
    CHECK(format_vmin_signoff_json(low) == format_vmin_signoff_json(audit()));
    spec.terminals.front().v_min_v = 3;
    CHECK(audit().passed);
    spec.terminals.front().current_a = -2.5;
    const auto hot = audit();
    REQUIRE(hot.ok);
    REQUIRE(hot.jumpers.size() == 1);
    CHECK(hot.jumpers.front().drop_v == Approx(0.125));
    CHECK(hot.jumpers.front().over_current);
    CHECK(hot.vmin_failures == 0);
    CHECK_FALSE(hot.passed);
    CHECK_THAT(format_vmin_signoff_json(hot), ContainsSubstring("\"over_current\":true"));
    CHECK(format_vmin_signoff_json(hot).find("<p>") == std::string::npos);
    CHECK_THAT(render_vmin_signoff_html(hot), ContainsSubstring("W. FAIL"));

    SECTION("The coupled solve includes the package loss") {
        board.fixed_temps.push_back({1, board.domain_um, 25});
        const auto report = solve_coupled_thermal_dc(board, opt);
        INFO(report.error);
        REQUIRE(report.ok);
        CHECK_THAT(report.to_json(), ContainsSubstring("\"loss_w\":0.2"));
        const auto updated = evaluate_vmin_signoff_case(board, spec, nullptr, &report);
        REQUIRE(updated.ok);
        CHECK_FALSE(updated.passed);
        board.jumpers.clear();
        const auto missing = evaluate_vmin_signoff_case(board, spec, nullptr, &report);
        CHECK_FALSE(missing.ok);
        CHECK_THAT(missing.error, ContainsSubstring("jumper data"));
    }
    SECTION("A return jumper adds a separate drop") {
        board.pads.push_back(make_rect_pad("GND", "R2", "1", 1, {1250, 2250}, 500, 500));
        board.pads.push_back(make_rect_pad("GND", "R2", "2", 1, {4250, 2250}, 500, 500));
        board.pads.push_back(make_rect_pad("GND", "R1", "3", 1, {4750, 2250}, 500, 500));
        board.jumpers.push_back({"R2", "1", "2", 20, 0.5});
        spec.include_return_drop = true;
        spec.return_reference = PadRef{"R2", "1"};
        spec.return_net = "GND";
        spec.terminals.front().return_pin = "3";
        spec.terminals.front().current_a = -1;
        const auto ret = audit();
        INFO(ret.error);
        REQUIRE(ret.ok);
        REQUIRE(ret.jumpers.size() == 2);
        CHECK(ret.jumpers.back().drop_v == Approx(0.02));
        CHECK(ret.return_drop_mv >= 20);
        CHECK(ret.worst_pin_v == Approx(3.23).margin(0.001));
        CHECK_THAT(format_vmin_signoff_json(ret), ContainsSubstring("\"ref\":\"R2\""));
        CHECK_FALSE(ret.passed);
    }
    SECTION("Missing data and copper bypasses prevent sign-off") {
        board.jumpers.front().resistance_mohm = 0;
        CHECK_FALSE(audit().ok);
        board.jumpers.front().resistance_mohm = 50;
        board.jumpers.front().rated_a = std::numeric_limits<double>::infinity();
        CHECK_FALSE(audit().ok);
        board.jumpers.front().rated_a = 2;
        board.pads.back().fitted = false;
        CHECK_FALSE(audit().ok);
        board.pads.back().fitted = true;
        board.pads.push_back(board.pads.back());
        CHECK_FALSE(audit().ok);
        board.pads.pop_back();
        board.pads.back().center_um.x = 7000;
        CHECK_FALSE(audit().ok);
        board.pads.back().center_um.x = 4250;
        board.tracks.push_back({"VCC", 0, {1250, 1250}, {4250, 1250}, 500, "short"});
        CHECK_FALSE(audit().ok);
    }
}
