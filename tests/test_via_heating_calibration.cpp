// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Plan Item 254: Via and neck-down heating calibration against published coupons.
//
// Primary sources (copyrighted articles; factual experimental points cited with attribution):
//  1. D. G. Brooks, "Empirical Confirmation of Via Temperatures", Printed Circuit Design & Fab
//     (PCD&F), 29 January 2016 (https://www.pcdandf.com/pcdesign/index.php/magazine/10604-thermal-modeling-1602).
//  2. J. Adam and D. Brooks, "TRM Case Study No. 2: Electric Current and VIA Temperature -
//     Experiment vs. Simulation", ADAM Research / UltraCAD Design, February 2016
//     (https://www.adam-research.de/pdfs/TRM_CaseStudy2.pdf).
//  3. D. Brooks and J. Adam, "Vias Are Cooler Than We Think", Signal Integrity Journal,
//     26 November 2019 (https://www.signalintegrityjournal.com/articles/1459-vias-are-cooler-than-we-think).
//
// Published geometry used without fitting:
//  * Board section: 165 mm x 53 mm, ~60 mil (1524 um) FR-4, horizontal still air, 25 C ambient.
//  * C-Therm measured FR-4 thermal conductivity: k_inplane = 0.679 W/(m*K), k_through = 0.512 W/(m*K).
//  * Microsectioned outer copper thicknesses: F.Cu = 2.1 mil (53.34 um), B.Cu = 2.9 mil (73.66 um).
//  * Traces: 6.0 in (152.4 mm) total length, 3.0 in (76.2 mm) on F.Cu + 3.0 in (76.2 mm) on B.Cu,
//    widths 27 mil (685.8 um) and 200 mil (5080.0 um), single 10 mil (254 um) plated through via.
//  * Trace thermocouple at 2/3 of the distance from the end pad to the via on F.Cu.
//
// Undisclosed published geometry (triggers Item 254 kill criterion; via heating stays unvalidated):
//  * Microsectioned via barrel wall plating thickness (only nominal 1.0 oz / 0.03 mm is stated).
//  * Via pad (annular ring) diameter, end-pad geometry, trace Y coordinates, and surface emissivity.
//  * No published measured neck-down coupon dataset with full geometry was found.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "kr/thermal_dc.hpp"
#include "kr/via_current.hpp"

using Catch::Approx;
using namespace kr;

namespace {

constexpr double kUmPerMil = 25.4;
constexpr double kBoardLenUm = 165000.0;
constexpr double kBoardWidUm = 53000.0;
constexpr double kTopCuUm = 2.1 * kUmPerMil;     // 53.34 um (microsectioned F.Cu)
constexpr double kBotCuUm = 2.9 * kUmPerMil;     // 73.66 um (microsectioned B.Cu)
constexpr double kDielUm = 60.0 * kUmPerMil;     // 1524.0 um (~60 mil FR-4)
constexpr double kFr4InplaneWmk = 0.679;         // C-Therm measurement
constexpr double kFr4ThroughWmk = 0.512;         // C-Therm measurement
constexpr double kViaDrillUm = 10.0 * kUmPerMil; // 254.0 um (10 mil drill)
constexpr double kViaPadUm = 600.0;              // Undisclosed in source; assumed standard pad
constexpr double kHalfTraceUm = 76200.0;         // 3.0 in per side (6.0 in total)
constexpr double kXViaUm = 82500.0;
constexpr double kXStartUm = kXViaUm - kHalfTraceUm;  // 6300 um
constexpr double kXEndUm = kXViaUm + kHalfTraceUm;    // 158700 um
constexpr double kYTraceUm = 26500.0;
constexpr double kXTcUm = kXStartUm + (2.0 / 3.0) * kHalfTraceUm;  // 57100 um (2/3 from pad to via)
constexpr double kAmbientC = 25.0;
// Trace-width-aligned pitch for the 27 mil (685.8 um) trace: ny = 77 (odd), so the trace and via
// sit centered on a single cell row without 4x4 sub-cell width quantization error.
constexpr double kAlignedCellUm = 27.0 * kUmPerMil;  // 685.8 um

struct PublishedViaCoupon {
    const char* id;
    double trace_width_mil;
    double current_a;
    double measured_trace_c;
    double measured_via_c;
    bool via_hotter_than_trace;
};

constexpr std::array<PublishedViaCoupon, 4> kBrooksAdamCoupons = {{
    {"brooks_adam_27mil_4p75a", 27.0, 4.75, 66.0, 64.5, false},
    {"brooks_adam_27mil_6p65a", 27.0, 6.65, 114.0, 109.0, false},
    {"brooks_adam_200mil_4p75a", 200.0, 4.75, 30.5, 31.5, true},
    {"brooks_adam_200mil_8p55a", 200.0, 8.55, 40.5, 44.5, true},
}};

ThermalDcBoard build_brooks_adam_coupon(
    double trace_width_mil,
    double current_a,
    double via_plating_um) {
    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, kBoardLenUm, kBoardWidUm};
    b.stackup.layer_names = {"F.Cu", "B.Cu"};
    b.stackup.layer_thickness_um = {kTopCuUm, kBotCuUm};
    b.stackup.dielectric_um = {kDielUm};
    b.stackup.layer_thickness_source = {ThicknessSource::Stackup, ThicknessSource::Stackup};

    b.materials.ambient_c = kAmbientC;
    b.materials.fr4_k_inplane_w_mk = kFr4InplaneWmk;
    b.materials.fr4_k_through_w_mk = kFr4ThroughWmk;
    b.materials.via_plating_um = via_plating_um;

    const double w_um = trace_width_mil * kUmPerMil;
    b.tracks.push_back({"COUPON", 0, {kXStartUm, kYTraceUm}, {kXViaUm, kYTraceUm}, w_um, "top_trace"});
    b.tracks.push_back({"COUPON", 1, {kXViaUm, kYTraceUm}, {kXEndUm, kYTraceUm}, w_um, "bot_trace"});

    CopperVia via;
    via.net = "COUPON";
    via.pos_um = {kXViaUm, kYTraceUm};
    via.drill_um = kViaDrillUm;
    via.diameter_um = kViaPadUm;
    via.top_layer = 0;
    via.bot_layer = 1;
    via.plating_um = via_plating_um;
    via.id = "V1";
    b.vias.push_back(via);

    const double pad_w = std::max(w_um, 2000.0);
    const double pad_l = 2000.0;
    CopperPad p_src;
    p_src.net = "COUPON";
    p_src.ref = "J1";
    p_src.pin = "1";
    p_src.layer = 0;
    p_src.center_um = {kXStartUm, kYTraceUm};
    p_src.shape_um = Shape::rect(kXStartUm - 0.5 * pad_l, kYTraceUm - 0.5 * pad_w,
                                 kXStartUm + 0.5 * pad_l, kYTraceUm + 0.5 * pad_w);
    p_src.id = "J1-1";
    b.pads.push_back(p_src);

    CopperPad p_snk;
    p_snk.net = "COUPON";
    p_snk.ref = "J2";
    p_snk.pin = "1";
    p_snk.layer = 1;
    p_snk.center_um = {kXEndUm, kYTraceUm};
    p_snk.shape_um = Shape::rect(kXEndUm - 0.5 * pad_l, kYTraceUm - 0.5 * pad_w,
                                 kXEndUm + 0.5 * pad_l, kYTraceUm + 0.5 * pad_w);
    p_snk.id = "J2-1";
    b.pads.push_back(p_snk);

    b.pad_currents.push_back({"COUPON", "J1", "1", current_a, std::nullopt});
    b.pad_currents.push_back({"COUPON", "J2", "1", -current_a, 0.0});
    return b;
}

ThermalDcOptions coupon_solver_options(double emissivity = 0.90) {
    ThermalDcOptions opt;
    opt.cell_size_um = kAlignedCellUm;
    opt.geometric_multigrid = true;
    opt.compute_bottlenecks = false;
    opt.pcg_rtol = 1e-8;
    opt.coupling_tol_c = 1e-3;
    opt.surface_loss = NaturalSurfaceLoss{BoardOrientation::TopUp, emissivity, 10.0};
    return opt;
}

ThermalDcBoard build_synthetic_neckdown_board(double neck_len_mm, double current_a) {
    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, kBoardLenUm, kBoardWidUm};
    b.stackup.layer_names = {"F.Cu", "B.Cu"};
    b.stackup.layer_thickness_um = {kTopCuUm, kBotCuUm};
    b.stackup.dielectric_um = {kDielUm};
    b.stackup.layer_thickness_source = {ThicknessSource::Stackup, ThicknessSource::Stackup};

    b.materials.ambient_c = kAmbientC;
    b.materials.fr4_k_inplane_w_mk = kFr4InplaneWmk;
    b.materials.fr4_k_through_w_mk = kFr4ThroughWmk;

    const double w_wide = 200.0 * kUmPerMil;
    const double w_narrow = 27.0 * kUmPerMil;
    const double half_neck_um = 0.5 * neck_len_mm * 1000.0;
    if (neck_len_mm >= 152.0) {
        b.tracks.push_back({"NECK", 0, {kXStartUm, kYTraceUm}, {kXEndUm, kYTraceUm}, w_narrow, "neck"});
    } else {
        b.tracks.push_back({"NECK", 0, {kXStartUm, kYTraceUm}, {kXViaUm - half_neck_um, kYTraceUm}, w_wide, "left"});
        b.tracks.push_back({"NECK", 0, {kXViaUm - half_neck_um, kYTraceUm}, {kXViaUm + half_neck_um, kYTraceUm},
                            w_narrow, "neck"});
        b.tracks.push_back({"NECK", 0, {kXViaUm + half_neck_um, kYTraceUm}, {kXEndUm, kYTraceUm}, w_wide, "right"});
    }

    CopperPad p_src;
    p_src.net = "NECK";
    p_src.ref = "J1";
    p_src.pin = "1";
    p_src.layer = 0;
    p_src.center_um = {kXStartUm, kYTraceUm};
    p_src.shape_um = Shape::rect(kXStartUm - 1000.0, kYTraceUm - 0.5 * w_wide,
                                 kXStartUm + 1000.0, kYTraceUm + 0.5 * w_wide);
    p_src.id = "J1-1";
    b.pads.push_back(p_src);

    CopperPad p_snk;
    p_snk.net = "NECK";
    p_snk.ref = "J2";
    p_snk.pin = "1";
    p_snk.layer = 0;
    p_snk.center_um = {kXEndUm, kYTraceUm};
    p_snk.shape_um = Shape::rect(kXEndUm - 1000.0, kYTraceUm - 0.5 * w_wide,
                                 kXEndUm + 1000.0, kYTraceUm + 0.5 * w_wide);
    p_snk.id = "J2-1";
    b.pads.push_back(p_snk);

    b.pad_currents.push_back({"NECK", "J1", "1", current_a, std::nullopt});
    b.pad_currents.push_back({"NECK", "J2", "1", -current_a, 0.0});
    return b;
}

}  // namespace

TEST_CASE("Brooks & Adam (2016/2019) via coupons: hot-spot order, rise comparison, and Item 306 screen",
          "[via_heating_calibration][item254]") {
    // Baseline calibration uses SIJ nominal 30 um (0.03 mm) via plating wall thickness and
    // HyperRoute's default TopUp NaturalSurfaceLoss (emissivity 0.90) with zero parameter fitting.
    const ThermalDcOptions opt = coupon_solver_options(0.90);

    struct CouponMetrics {
        double trace_c = 0.0;
        double via_top_c = 0.0;
        double via_bot_c = 0.0;
        double via_avg_c = 0.0;
        double trace_rise_err_pct = 0.0;
        double via_avg_rise_err_pct = 0.0;
        double item306_limit_10c_a = 0.0;
        double item306_limit_meas_dt_a = 0.0;
    };

    std::vector<CouponMetrics> results;
    results.reserve(kBrooksAdamCoupons.size());

    for (const auto& c : kBrooksAdamCoupons) {
        const ThermalDcBoard board = build_brooks_adam_coupon(c.trace_width_mil, c.current_a, 30.0);
        const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
        INFO("coupon=" << c.id << " error=" << rep.error);
        REQUIRE(rep.ok);
        REQUIRE(rep.converged);
        REQUIRE(rep.dc_results.size() == 1);
        REQUIRE(rep.dc_results.front().vias.size() == 1);
        CHECK(rep.energy_balance_rel_err < 1e-5);

        const double t_trace = rep.thermal_result.sample_temp_c(0, {kXTcUm, kYTraceUm});
        const double t_via_top = rep.thermal_result.sample_temp_c(0, {kXViaUm, kYTraceUm});
        const double t_via_bot = rep.thermal_result.sample_temp_c(1, {kXViaUm, kYTraceUm});
        const double t_via_avg = 0.5 * (t_via_top + t_via_bot);

        const double meas_tr_dt = c.measured_trace_c - kAmbientC;
        const double meas_via_dt = c.measured_via_c - kAmbientC;
        const double tr_err_pct = 100.0 * ((t_trace - kAmbientC) - meas_tr_dt) / meas_tr_dt;
        const double via_err_pct = 100.0 * ((t_via_avg - kAmbientC) - meas_via_dt) / meas_via_dt;

        // 1. Hot-spot order using barrel mean temperature matches all four published coupons:
        //    narrow 27 mil coupons run cooler at the via; wide 200 mil coupons run hotter at the via.
        CHECK((t_via_avg > t_trace) == c.via_hotter_than_trace);
        if (c.via_hotter_than_trace) {
            CHECK(t_via_top > t_trace);
            CHECK(t_via_bot > t_trace);
        }

        // 2. Item 306 standalone IPC-2152 via current check flags every coupon as AboveLimit
        //    and gives the same fixed limit regardless of connected trace width.
        const ViaCurrentReport vc10 = check_via_currents(board.stackup, rep.dc_results.front(), 10.0);
        const ViaCurrentReport vc_meas =
            check_via_currents(board.stackup, rep.dc_results.front(), meas_via_dt);
        REQUIRE(vc10.vias.size() == 1);
        REQUIRE(vc10.vias.front().limit_a.has_value());
        REQUIRE(vc_meas.vias.size() == 1);
        REQUIRE(vc_meas.vias.front().limit_a.has_value());
        CHECK(vc10.vias.front().status == ViaCurrentStatus::AboveLimit);
        CHECK(vc_meas.vias.front().status == ViaCurrentStatus::AboveLimit);
        CHECK(*vc10.vias.front().limit_a == Approx(1.07).margin(0.03));
        CHECK(rep.dc_results.front().vias.front().current_a == Approx(c.current_a).epsilon(1e-4));

        results.push_back({
            t_trace,
            t_via_top,
            t_via_bot,
            t_via_avg,
            tr_err_pct,
            via_err_pct,
            *vc10.vias.front().limit_a,
            *vc_meas.vias.front().limit_a,
        });
    }

    // Key physical demonstration of Brooks & Adam: 8.55 A on 200 mil runs much cooler at the
    // identical via than 6.65 A on 27 mil, even though the via carries more current.
    CHECK(results[3].via_avg_c < results[1].via_avg_c - 75.0);
    CHECK(results[3].item306_limit_10c_a == Approx(results[1].item306_limit_10c_a).epsilon(1e-12));

    // Quantitative rise checks against the 15% target:
    // (d) 200 mil / 8.55 A meets the 15% target at both trace and via.
    CHECK(std::abs(results[3].trace_rise_err_pct) < 15.0);
    CHECK(std::abs(results[3].via_avg_rise_err_pct) < 15.0);
    CHECK(results[3].via_avg_c == Approx(44.53).margin(0.5));
    // (c) 200 mil / 4.75 A via rise meets the 15% target; trace rise is -16.2% (-0.9 K on 5.5 K).
    CHECK(std::abs(results[2].via_avg_rise_err_pct) < 15.0);
    CHECK(results[2].trace_c == Approx(29.61).margin(0.5));
    // (a) and (b) 27 mil coupons overpredict on the conservative (hot) side by ~18-25% because
    // plate-averaged radiation underestimates local T^3 radiation on hot narrow strips.
    CHECK(results[0].trace_rise_err_pct > 15.0);
    CHECK(results[0].trace_rise_err_pct < 25.0);
    CHECK(results[1].trace_rise_err_pct > 15.0);
    CHECK(results[1].trace_rise_err_pct < 30.0);

    // Determinism: repeated coupled solve produces bit-identical temperatures and JSON.
    const ThermalDcBoard board_d = build_brooks_adam_coupon(200.0, 8.55, 30.0);
    const ThermalDcReport rep_d1 = solve_coupled_thermal_dc(board_d, opt);
    const ThermalDcReport rep_d2 = solve_coupled_thermal_dc(board_d, opt);
    REQUIRE(rep_d1.ok);
    REQUIRE(rep_d2.ok);
    CHECK(rep_d1.thermal_result.sample_temp_c(0, {kXViaUm, kYTraceUm}) ==
          rep_d2.thermal_result.sample_temp_c(0, {kXViaUm, kYTraceUm}));
    CHECK(rep_d1.to_json() == rep_d2.to_json());
}

TEST_CASE("Brooks & Adam sensitivity: undisclosed via wall plating thickness flips 27 mil hot-spot order",
          "[via_heating_calibration][item254]") {
    // The published articles omit the microsectioned via barrel wall thickness. Across the
    // plausible 25 um (HyperRoute default) to 35 um (nominal 1.0 oz) range, the 27 mil / 4.75 A
    // hot-spot order flips, proving why the Kill criterion keeps via heating unvalidated.
    const ThermalDcOptions opt = coupon_solver_options(0.90);

    const ThermalDcReport rep_25 = solve_coupled_thermal_dc(build_brooks_adam_coupon(27.0, 4.75, 25.0), opt);
    const ThermalDcReport rep_35 = solve_coupled_thermal_dc(build_brooks_adam_coupon(27.0, 4.75, 35.0), opt);
    REQUIRE(rep_25.ok);
    REQUIRE(rep_35.ok);

    const double tc_25 = rep_25.thermal_result.sample_temp_c(0, {kXTcUm, kYTraceUm});
    const double via_avg_25 = 0.5 * (rep_25.thermal_result.sample_temp_c(0, {kXViaUm, kYTraceUm}) +
                                     rep_25.thermal_result.sample_temp_c(1, {kXViaUm, kYTraceUm}));
    const double tc_35 = rep_35.thermal_result.sample_temp_c(0, {kXTcUm, kYTraceUm});
    const double via_top_35 = rep_35.thermal_result.sample_temp_c(0, {kXViaUm, kYTraceUm});
    const double via_avg_35 = 0.5 * (via_top_35 + rep_35.thermal_result.sample_temp_c(1, {kXViaUm, kYTraceUm}));

    // At 25 um plating, barrel resistance rises enough to make ViaAvg hotter than the trace (wrong order).
    CHECK(via_avg_25 > tc_25);
    // At 35 um (1.0 oz) plating, both ViaTop and ViaAvg are cooler than the trace (measured order).
    CHECK(via_top_35 < tc_35);
    CHECK(via_avg_35 < tc_35);
}

TEST_CASE("Synthetic neck-down control: short constriction stays cooler than a long narrow trace",
          "[via_heating_calibration][item254]") {
    // No published measured neck-down coupon with full geometry was found in the literature.
    // This synthetic control checks the coupled solver's lateral heat-sinking trend on a 200 mil
    // trace necked down to 27 mil at 6.65 A across three lengths (2 mm, 20 mm, 152.4 mm).
    const ThermalDcOptions opt = coupon_solver_options(0.90);
    const std::array<double, 3> lengths_mm = {2.0, 20.0, 152.4};
    std::array<double, 3> neck_temp_c{};

    for (std::size_t i = 0; i < lengths_mm.size(); ++i) {
        const ThermalDcBoard b = build_synthetic_neckdown_board(lengths_mm[i], 6.65);
        const ThermalDcReport rep = solve_coupled_thermal_dc(b, opt);
        INFO("neck_mm=" << lengths_mm[i] << " error=" << rep.error);
        REQUIRE(rep.ok);
        REQUIRE(rep.converged);
        neck_temp_c[i] = rep.thermal_result.sample_temp_c(0, {kXViaUm, kYTraceUm});
    }

    // Temperature rises monotonically with neck length; a 2 mm neck rises < 15 K while a full
    // 152.4 mm narrow trace exceeds 100 K rise at the same 6.65 A current.
    CHECK(neck_temp_c[0] < neck_temp_c[1]);
    CHECK(neck_temp_c[1] < neck_temp_c[2]);
    CHECK(neck_temp_c[0] - kAmbientC < 15.0);
    CHECK(neck_temp_c[2] - kAmbientC > 100.0);
}
