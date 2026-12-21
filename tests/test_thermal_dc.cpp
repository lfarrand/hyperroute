// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

// Include every public header in include/kr/*.hpp to verify zero ODR / symbol collisions (Test 7).
#include "kr/board.hpp"
#include "kr/cli.hpp"
#include "kr/current_sizing.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/placement_io.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "kr/thermal_dc.hpp"
#include "dc_cases.hpp"
#include "strict_json.hpp"
#include "kr/via_spans.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr double kTestPi = 3.14159265358979323846;

std::vector<Vec2> make_rect_poly(double x0, double y0, double x1, double y1) {
    return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

// Helper: build a uniform 1-layer copper strip occupying [0, length_um] x [0, width_um]
// with full-width end pads at the leftmost and rightmost cell columns so pad centers are
// separated by L_eff = length_um - dx_um (exact cell-center span).
ThermalDcBoard make_uniform_strip_board(
    double length_um,
    double width_um,
    double thickness_um,
    double pad_strip_um,
    double current_a,
    double film_h_w_m2k = 10.0,
    double ambient_c = 25.0) {
    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, length_um, width_um};
    b.stackup = ThermalDcStackup::make_uniform(1, thickness_um, 1600.0);
    b.materials.film_coeff_w_m2k = film_h_w_m2k;
    b.materials.ambient_c = ambient_c;

    b.pours.push_back({"PWR", 0, make_rect_poly(0.0, 0.0, length_um, width_um), {}, "strip"});

    CopperPad p_src;
    p_src.net = "PWR";
    p_src.ref = "J1";
    p_src.pin = "1";
    p_src.layer = 0;
    p_src.shape_um = Shape::rect(0.0, 0.0, pad_strip_um, width_um);
    p_src.center_um = {0.5 * pad_strip_um, 0.5 * width_um};
    p_src.id = "J1-1";
    b.pads.push_back(p_src);

    CopperPad p_snk;
    p_snk.net = "PWR";
    p_snk.ref = "J2";
    p_snk.pin = "1";
    p_snk.layer = 0;
    p_snk.shape_um = Shape::rect(length_um - pad_strip_um, 0.0, length_um, width_um);
    p_snk.center_um = {length_um - 0.5 * pad_strip_um, 0.5 * width_um};
    p_snk.id = "J2-1";
    b.pads.push_back(p_snk);

    if (current_a != 0.0) {
        b.pad_currents.push_back({"PWR", "J1", "1", +current_a, std::nullopt});
        b.pad_currents.push_back({"PWR", "J2", "1", -current_a, std::nullopt});
    }
    return b;
}

}  // namespace

// ---------------------------------------------------------------------------
// Test 1 — Uniform copper strip with current & surface loss
// ---------------------------------------------------------------------------

TEST_CASE("thermal_dc: Test 1 uniform strip DC resistance, Joule power & 1D fin profile",
          "[thermal_dc]") {
    // 1a. Uniform strip DC resistance, voltage drop, current density & Joule power.
    // Use 41 cells along x with dx = 500 um so center-to-center length between column 0
    // and column 40 is L_cc = 40 * 500 um = 20.0 mm exactly.
    const double dx_um = 500.0;
    const double length_um = 41.0 * dx_um;  // 20.5 mm total strip, 20.0 mm pad-center span
    const double width_um = 2000.0;         // 2.0 mm
    const double thick_um = 35.0;           // 1 oz
    const double current_a = 4.0;
    const double ambient_c = 20.0;          // 20 C so sigma = sigma_20 exactly

    ThermalDcBoard b = make_uniform_strip_board(
        length_um, width_um, thick_um, dx_um, current_a, 10.0, ambient_c);
    ThermalDcOptions opt;
    opt.cell_size_um = dx_um;

    const DcNetSolveResult dc = solve_dc_net(b, "PWR", opt);
    REQUIRE(dc.ok);
    REQUIRE(dc.disclaimer == kThermalDcDisclaimer);
    REQUIRE(dc.assumptions.ambient_c == Approx(ambient_c));
    REQUIRE(dc.assumptions.film_coeff_w_m2k == Approx(10.0));
    REQUIRE(dc.assumptions.layer_thickness_um.size() == 1);
    REQUIRE(dc.assumptions.layer_thickness_um[0] == Approx(thick_um));

    const double l_eff_m = 20.0e-3;
    const double w_m = width_um * 1e-6;
    const double t_m = thick_um * 1e-6;
    const double rho_20 = 1.0 / b.materials.copper_sigma_20c_s_m;
    const double r_exact = rho_20 * l_eff_m / (w_m * t_m);
    const double dv_exact = current_a * r_exact;
    const double p_exact = current_a * current_a * r_exact;
    const double j_exact_a_mm2 = current_a / ((width_um * thick_um) * 1e-6);

    CHECK(dc.effective_resistance_ohm == Approx(r_exact).epsilon(1e-4));
    CHECK(dc.delta_v_v == Approx(dv_exact).epsilon(1e-4));
    CHECK(dc.total_joule_w == Approx(p_exact).epsilon(1e-4));
    CHECK(dc.max_current_density_a_mm2 == Approx(j_exact_a_mm2).epsilon(1e-4));
    CHECK_FALSE(dc.max_j_in_via);

    // 1b. Uniform heating on adiabatic-end strip: exact T - T_amb = q'' / (2h).
    {
        ThermalDcBoard tb;
        const double l_um = 20000.0;
        const double w_um = 4000.0;
        const double h = 12.0;
        const double q_w = 0.24;
        tb.domain_um = {0.0, 0.0, l_um, w_um};
        tb.stackup = ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
        tb.materials.film_coeff_w_m2k = h;
        tb.materials.ambient_c = 25.0;
        tb.pours.push_back({"CU", 0, make_rect_poly(0.0, 0.0, l_um, w_um), {}, "sheet"});
        tb.heat_sources.push_back({"U_UNIF", 0, {0.0, 0.0, l_um, w_um}, q_w});

        ThermalDcOptions topt;
        topt.cell_size_um = 500.0;
        const ThermalSolveResult tr = solve_thermal_steady(tb, topt);
        REQUIRE(tr.ok);
        const double area_m2 = (l_um * 1e-6) * (w_um * 1e-6);
        const double expected_rise = (q_w / area_m2) / (2.0 * h);
        CHECK(tr.min_temp_c - 25.0 == Approx(expected_rise).epsilon(1e-6));
        CHECK(tr.max_temp_c - 25.0 == Approx(expected_rise).epsilon(1e-6));
        CHECK(tr.energy_balance_rel_err < 1e-8);
    }

    // 1c. Exact 1D fin profile: strip heated at x = 0 (Neumann flux Q0), adiabatic at x = L,
    // convective loss 2*h on top & bottom faces:
    //   theta(x) = (Q0 / (k * t * W * m)) * cosh(m * (L - x)) / sinh(m * L),
    //   m = sqrt(2*h / (k * t)).
    {
        const double l_um = 40000.0;   // 40 mm
        const double w_um = 2000.0;    // 2 mm
        const double t_um = 35.0;
        const double h = 10.0;
        const double q0_w = 0.05;
        const double cell_um = 250.0;  // 160 cells along length

        ThermalDcBoard fb;
        fb.domain_um = {0.0, 0.0, l_um, w_um};
        fb.stackup = ThermalDcStackup::make_uniform(1, t_um, 1600.0);
        fb.materials.film_coeff_w_m2k = h;
        fb.materials.ambient_c = 25.0;
        fb.pours.push_back({"FIN", 0, make_rect_poly(0.0, 0.0, l_um, w_um), {}, "fin"});
        // Inject Q0 into the first column [0, cell_um] at x = 0.
        fb.heat_sources.push_back({"Q_END", 0, {0.0, 0.0, cell_um, w_um}, q0_w});

        ThermalDcOptions fopt;
        fopt.cell_size_um = cell_um;
        const ThermalSolveResult fr = solve_thermal_steady(fb, fopt);
        REQUIRE(fr.ok);
        CHECK(fr.energy_balance_rel_err < 1e-8);

        const double k_cu = fb.materials.copper_k_w_mk;
        const double t_m_fin = t_um * 1e-6;
        const double w_m_fin = w_um * 1e-6;
        const double l_m_fin = l_um * 1e-6;
        const double m = std::sqrt((2.0 * h) / (k_cu * t_m_fin));

        double max_rel_err = 0.0;
        const int iy_mid = fr.assumptions.ny / 2;
        for (int ix = 2; ix < fr.assumptions.nx; ++ix) {
            const double x_m = (static_cast<double>(ix) + 0.5) * cell_um * 1e-6;
            const double theta_exact =
                (q0_w / (k_cu * t_m_fin * w_m_fin * m)) *
                (std::cosh(m * (l_m_fin - x_m)) / std::sinh(m * l_m_fin));
            const double theta_num = fr.temp_at(0, ix, iy_mid) - 25.0;
            const double rel = std::abs(theta_num - theta_exact) / theta_exact;
            if (rel > max_rel_err) max_rel_err = rel;
        }
        CHECK(max_rel_err < 0.01);  // < 1% across entire 1D fin profile
    }

    // 1d. Uniformly heated strip with Dirichlet fixed-temperature clamps at both ends:
    //   theta(x) = (q'' / (2*h)) * (1 - cosh(m * (x - L/2)) / cosh(m * L / 2)).
    {
        const double l_um = 40000.0;
        const double w_um = 2000.0;
        const double t_um = 35.0;
        const double h = 10.0;
        const double q_w = 0.5;
        const double cell_um = 250.0;

        ThermalDcBoard db;
        db.domain_um = {0.0, 0.0, l_um, w_um};
        db.stackup = ThermalDcStackup::make_uniform(1, t_um, 1600.0);
        db.materials.film_coeff_w_m2k = h;
        db.materials.ambient_c = 25.0;
        db.pours.push_back({"FIN", 0, make_rect_poly(0.0, 0.0, l_um, w_um), {}, "fin"});
        db.heat_sources.push_back({"UNIF", 0, {0.0, 0.0, l_um, w_um}, q_w});
        db.fixed_temps.push_back({0, {0.0, 0.0, cell_um, w_um}, 25.0});
        db.fixed_temps.push_back({0, {l_um - cell_um, 0.0, l_um, w_um}, 25.0});

        ThermalDcOptions dopt;
        dopt.cell_size_um = cell_um;
        const ThermalSolveResult dr = solve_thermal_steady(db, dopt);
        REQUIRE(dr.ok);
        CHECK(dr.energy_balance_rel_err < 1e-8);
        CHECK(dr.q_dirichlet_w > 0.0);

        // Effective span between the two clamped cell centers is L_eff = l_um - cell_um.
        const double l_eff = (l_um - cell_um) * 1e-6;
        const double k_cu = db.materials.copper_k_w_mk;
        const double m = std::sqrt((2.0 * h) / (k_cu * t_um * 1e-6));
        const double q_double_prime = q_w / ((l_um * 1e-6) * (w_um * 1e-6));
        const double theta_mid_exact =
            (q_double_prime / (2.0 * h)) * (1.0 - 1.0 / std::cosh(0.5 * m * l_eff));
        const double theta_mid_num = dr.sample_temp_c(0, {0.5 * l_um, 0.5 * w_um}) - 25.0;
        CHECK(std::abs(theta_mid_num - theta_mid_exact) / theta_mid_exact < 0.01);
    }
}

// ---------------------------------------------------------------------------
// Test 2 — Coupled temperature-dependent resistivity (alpha = 0.00393 /C)
// ---------------------------------------------------------------------------

TEST_CASE("thermal_dc: Test 2 coupled electro-thermal resistivity fixed point",
          "[thermal_dc]") {
    // Long narrow strip so 1.5 A produces ~71 C steady-state rise and ~28% R(T) shift
    // while staying well below the thermal runaway limit (alpha * P_20 < G_th).
    const double dx_um = 500.0;
    const int nx_cells = 101;                  // 100 intervals = 50 mm pad-center span
    const double length_um = nx_cells * dx_um; // 50.5 mm total strip
    const double width_um = 1000.0;            // 1.0 mm
    const double thick_um = 35.0;              // 1 oz
    const double current_a = 1.5;
    const double h = 10.0;
    const double t_amb = 25.0;

    ThermalDcBoard b = make_uniform_strip_board(
        length_um, width_um, thick_um, dx_um, current_a, h, t_amb);

    ThermalDcOptions opt;
    opt.cell_size_um = dx_um;
    opt.coupling_tol_c = 1e-6;
    opt.max_coupling_iters = 32;

    const DcNetSolveResult dc_cold = solve_dc_net(b, "PWR", opt);
    REQUIRE(dc_cold.ok);

    const ThermalDcReport rep = solve_coupled_thermal_dc(b, opt);
    REQUIRE(rep.ok);
    REQUIRE(rep.converged);
    REQUIRE(rep.coupling_iters >= 2);
    REQUIRE(rep.nets.size() == 1);
    CHECK(rep.energy_balance_rel_err < 1e-6);

    // Coupled resistivity must strictly increase resistance and voltage drop vs ambient DC.
    CHECK(rep.nets[0].effective_resistance_ohm > dc_cold.effective_resistance_ohm * 1.20);
    CHECK(rep.nets[0].voltage_drop_v > dc_cold.delta_v_v * 1.20);

    // Exact self-consistent fixed point:
    //   G_th * (T* - T_amb) = P_20 * (1 + alpha * (T* - 20))
    //   => T* - T_amb = P_amb / (G_th - alpha * P_20)
    // where P_20 = I^2 * R_20 using the exact cell-center span L_cc = 50 mm, and
    // G_th = 2 * h * (length_um * width_um) is the total convective surface conductance.
    const double l_cc_m = (nx_cells - 1) * dx_um * 1e-6;
    const double area_m2 = (length_um * 1e-6) * (width_um * 1e-6);
    const double r_20 = (1.0 / b.materials.copper_sigma_20c_s_m) * l_cc_m /
                        ((width_um * 1e-6) * (thick_um * 1e-6));
    const double alpha = b.materials.copper_alpha_per_c;
    const double p_20 = current_a * current_a * r_20;
    const double p_amb = p_20 * (1.0 + alpha * (t_amb - 20.0));
    const double g_th = 2.0 * h * area_m2;
    const double rise_exact = p_amb / (g_th - alpha * p_20);
    const double t_star = t_amb + rise_exact;
    const double r_star = r_20 * (1.0 + alpha * (t_star - 20.0));
    const double dv_star = current_a * r_star;

    CHECK(rep.max_temp_c == Approx(t_star).epsilon(0.01));
    CHECK(rep.nets[0].effective_resistance_ohm == Approx(r_star).epsilon(0.01));
    CHECK(rep.nets[0].voltage_drop_v == Approx(dv_star).epsilon(0.01));

    // Above the physical thermal runaway limit (alpha * P_20 > G_th at 4.5 A),
    // the coupled solver must detect and report thermal runaway cleanly.
    ThermalDcBoard b_runaway = make_uniform_strip_board(
        length_um, width_um, thick_um, dx_um, 4.5, h, t_amb);
    const ThermalDcReport runaway_rep = solve_coupled_thermal_dc(b_runaway, opt);
    CHECK_FALSE(runaway_rep.ok);
    CHECK_THAT(runaway_rep.error, ContainsSubstring("runaway"));
}

// ---------------------------------------------------------------------------
// Test 3 — Point/small heat source on a large sheet with surface loss, symmetry & zero rise
// ---------------------------------------------------------------------------

TEST_CASE("thermal_dc: Test 3 small heat source radial decay, symmetry, zero-load & energy conservation",
          "[thermal_dc]") {
    const double size_um = 40000.0;  // 40 mm x 40 mm
    const double cell_um = 1000.0;   // 40 x 40 grid
    const double src_half = 1000.0;  // 2 mm x 2 mm centered source

    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, size_um, size_um};
    b.stackup = ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
    b.materials.film_coeff_w_m2k = 10.0;
    b.materials.ambient_c = 25.0;
    b.pours.push_back({"GND", 0, make_rect_poly(0.0, 0.0, size_um, size_um), {}, "plane"});

    ThermalDcOptions opt;
    opt.cell_size_um = cell_um;

    // 3a. Zero power and zero current -> exact zero temperature rise.
    const ThermalDcReport zero_rep = solve_coupled_thermal_dc(b, opt);
    REQUIRE(zero_rep.ok);
    CHECK(zero_rep.max_rise_c == Approx(0.0).margin(1e-12));
    CHECK(zero_rep.min_temp_c == Approx(25.0).margin(1e-12));
    CHECK(zero_rep.max_temp_c == Approx(25.0).margin(1e-12));

    // 3b. Add centered 1.0 W heat source.
    const double mid = 0.5 * size_um;
    b.heat_sources.push_back({"U1", 0, {mid - src_half, mid - src_half, mid + src_half, mid + src_half}, 1.0});
    const ThermalSolveResult tr = solve_thermal_steady(b, opt);
    REQUIRE(tr.ok);

    // Energy conservation |Q_in - Q_out| / Q_in < 1e-5.
    CHECK(tr.q_in_w == Approx(1.0).epsilon(1e-12));
    CHECK(tr.energy_balance_rel_err < 1e-5);

    // Hottest point sits at the center of the source.
    CHECK(std::abs(tr.hottest_pos_um.x - mid) <= cell_um);
    CHECK(std::abs(tr.hottest_pos_um.y - mid) <= cell_um);

    // Radial monotonic decay from center outward along +x axis.
    double prev_t = tr.temp_at(0, 20, 20);
    for (int r = 1; r <= 18; ++r) {
        const double cur_t = tr.temp_at(0, 20 + r, 20);
        CHECK(cur_t < prev_t);
        prev_t = cur_t;
    }

    // Exact 4-fold symmetry across all quadrants.
    for (int d = 1; d <= 15; ++d) {
        const double t_pp = tr.temp_at(0, 20 + d, 20 + d);
        const double t_mp = tr.temp_at(0, 19 - d, 20 + d);
        const double t_pm = tr.temp_at(0, 20 + d, 19 - d);
        const double t_mm = tr.temp_at(0, 19 - d, 19 - d);
        CHECK(t_pp == Approx(t_mp).margin(1e-7));
        CHECK(t_pp == Approx(t_pm).margin(1e-7));
        CHECK(t_pp == Approx(t_mm).margin(1e-7));
    }

    // 3c. Mirror symmetry of an asymmetric board: mirrored source gives mirrored temperature field.
    ThermalDcBoard asym_l = b;
    asym_l.heat_sources.clear();
    asym_l.heat_sources.push_back({"U_L", 0, {4000.0, 10000.0, 6000.0, 12000.0}, 0.75});

    ThermalDcBoard asym_r = b;
    asym_r.heat_sources.clear();
    asym_r.heat_sources.push_back({"U_R", 0, {size_um - 6000.0, 10000.0, size_um - 4000.0, 12000.0}, 0.75});

    const ThermalSolveResult tr_l = solve_thermal_steady(asym_l, opt);
    const ThermalSolveResult tr_r = solve_thermal_steady(asym_r, opt);
    REQUIRE(tr_l.ok);
    REQUIRE(tr_r.ok);
    CHECK(tr_l.max_temp_c == Approx(tr_r.max_temp_c).margin(1e-7));
    CHECK(tr_l.hottest_pos_um.x + tr_r.hottest_pos_um.x == Approx(size_um).margin(1e-6));
    CHECK(tr_l.hottest_pos_um.y == Approx(tr_r.hottest_pos_um.y).margin(1e-6));
}

// ---------------------------------------------------------------------------
// Test 4 — Two layers joined by FR-4 dielectric (thin vs thick limits + via stitching)
// ---------------------------------------------------------------------------

TEST_CASE("thermal_dc: Test 4 two-layer dielectric thin/thick limits and thermal via stitching",
          "[thermal_dc]") {
    const double size_um = 20000.0;
    const double h = 10.0;
    const double q_w = 0.8;
    const double area_m2 = (size_um * 1e-6) * (size_um * 1e-6);
    const double q_flux = q_w / area_m2;

    auto run_two_layer_uniform = [&](double dielectric_um) {
        ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, size_um, size_um};
        b.stackup = ThermalDcStackup::make_uniform(2, 35.0, dielectric_um);
        b.materials.film_coeff_w_m2k = h;
        b.materials.ambient_c = 25.0;
        b.pours.push_back({"TOP", 0, make_rect_poly(0.0, 0.0, size_um, size_um), {}, "top"});
        b.pours.push_back({"BOT", 1, make_rect_poly(0.0, 0.0, size_um, size_um), {}, "bot"});
        b.heat_sources.push_back({"TOP_LOAD", 0, {0.0, 0.0, size_um, size_um}, q_w});
        ThermalDcOptions opt;
        opt.cell_size_um = 2000.0;
        return solve_thermal_steady(b, opt);
    };

    // 4a. Very thin dielectric (10 um): top and bottom converge to equal T_amb + q'' / (2h).
    {
        const ThermalSolveResult r_thin = run_two_layer_uniform(10.0);
        REQUIRE(r_thin.ok);
        CHECK(r_thin.energy_balance_rel_err < 1e-8);
        const double rise_top = r_thin.temp_at(0, 5, 5) - 25.0;
        const double rise_bot = r_thin.temp_at(1, 5, 5) - 25.0;
        const double rise_shared = q_flux / (2.0 * h);
        CHECK(rise_top == Approx(rise_shared).epsilon(0.005));
        CHECK(rise_bot == Approx(rise_shared).epsilon(0.005));
        CHECK(std::abs(rise_top - rise_bot) / rise_shared < 0.005);
    }

    // 4b. Very thick dielectric (500 mm): bottom approaches T_amb while top carries nearly all heat.
    {
        const double diel_um = 500000.0;
        const ThermalSolveResult r_thick = run_two_layer_uniform(diel_um);
        REQUIRE(r_thick.ok);
        CHECK(r_thick.energy_balance_rel_err < 1e-8);
        const double rise_top = r_thick.temp_at(0, 5, 5) - 25.0;
        const double rise_bot = r_thick.temp_at(1, 5, 5) - 25.0;
        const double rise_single_face = q_flux / h;

        // Exact 2-node analytic formula:
        const double g_z = 1.0 / ((diel_um * 1e-6) / 0.29 + (35.0e-6) / 398.0);
        const double rise_top_exact = (q_flux / h) * (h + g_z) / (h + 2.0 * g_z);
        const double rise_bot_exact = rise_top_exact * g_z / (g_z + h);

        CHECK(rise_top == Approx(rise_top_exact).epsilon(1e-5));
        CHECK(rise_bot == Approx(rise_bot_exact).epsilon(1e-5));
        CHECK(rise_bot < 0.06 * rise_top);
        CHECK(rise_top == Approx(rise_single_face).epsilon(0.06));
    }

    // 4c. Plated thermal via stitching lowers vertical thermal resistance and top hotspot temp.
    {
        ThermalDcBoard b_no_vias;
        b_no_vias.domain_um = {0.0, 0.0, size_um, size_um};
        b_no_vias.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
        b_no_vias.materials.film_coeff_w_m2k = 10.0;
        b_no_vias.materials.ambient_c = 25.0;
        b_no_vias.pours.push_back({"TOP", 0, make_rect_poly(0.0, 0.0, size_um, size_um), {}, "top"});
        b_no_vias.pours.push_back({"BOT", 1, make_rect_poly(0.0, 0.0, size_um, size_um), {}, "bot"});
        b_no_vias.heat_sources.push_back({"HOT_IC", 0, {8000.0, 8000.0, 12000.0, 12000.0}, 1.5});

        ThermalDcBoard b_vias = b_no_vias;
        // 4x4 thermal via array under the hot IC pad.
        for (int iy = 0; iy < 4; ++iy) {
            for (int ix = 0; ix < 4; ++ix) {
                b_vias.vias.push_back({
                    "GND",
                    {8500.0 + ix * 1000.0, 8500.0 + iy * 1000.0},
                    300.0, 600.0, 0, 1, 25.0,
                    "tvia_" + std::to_string(iy * 4 + ix),
                });
            }
        }

        ThermalDcOptions opt;
        opt.cell_size_um = 1000.0;
        const ThermalSolveResult r_plain = solve_thermal_steady(b_no_vias, opt);
        const ThermalSolveResult r_stitch = solve_thermal_steady(b_vias, opt);
        REQUIRE(r_plain.ok);
        REQUIRE(r_stitch.ok);
        CHECK(r_stitch.energy_balance_rel_err < 1e-6);

        const double dt_vert_plain = r_plain.sample_temp_c(0, {10000.0, 10000.0}) -
                                     r_plain.sample_temp_c(1, {10000.0, 10000.0});
        const double dt_vert_stitch = r_stitch.sample_temp_c(0, {10000.0, 10000.0}) -
                                      r_stitch.sample_temp_c(1, {10000.0, 10000.0});
        // Thermal vias significantly reduce both top peak temperature and layer-to-layer drop.
        CHECK(r_stitch.max_temp_c < r_plain.max_temp_c - 1.0);
        CHECK(dt_vert_stitch < dt_vert_plain * 0.5);
    }
}

// ---------------------------------------------------------------------------
// Test 5 — Mesh refinement convergence study (h -> h/2 -> h/4)
// ---------------------------------------------------------------------------

TEST_CASE("thermal_dc: Test 5 mesh refinement convergence study h -> h/2 -> h/4",
          "[thermal_dc]") {
    // 5a. 1D fin analytical convergence study: error at fixed physical coordinate x = 10 mm
    // strictly decreases across h = 2000 -> 1000 -> 500 um (order ~2 under bilinear sampling).
    {
        const double l_um = 40000.0;
        const double w_um = 2000.0;
        const double t_um = 35.0;
        const double h = 25.0;   // stronger cooling -> sharper exponential decay
        const double q0_w = 0.2;

        ThermalDcBoard fb;
        fb.domain_um = {0.0, 0.0, l_um, w_um};
        fb.stackup = ThermalDcStackup::make_uniform(1, t_um, 1600.0);
        fb.materials.film_coeff_w_m2k = h;
        fb.materials.ambient_c = 25.0;
        fb.pours.push_back({"FIN", 0, make_rect_poly(0.0, 0.0, l_um, w_um), {}, "fin"});
        // Fixed physical heat pad [0, 2000 um] so the PDE boundary load stays identical at all h.
        fb.heat_sources.push_back({"HEATER", 0, {0.0, 0.0, 2000.0, w_um}, q0_w});

        auto sample_mid = [&](double cell_um) {
            ThermalDcOptions opt;
            opt.cell_size_um = cell_um;
            const ThermalSolveResult r = solve_thermal_steady(fb, opt);
            REQUIRE(r.ok);
            return r.sample_temp_c(0, {10000.0, 1000.0}) - 25.0;
        };

        const double t_ref = sample_mid(125.0);
        const double e_h1 = std::abs(sample_mid(2000.0) - t_ref);
        const double e_h2 = std::abs(sample_mid(1000.0) - t_ref);
        const double e_h4 = std::abs(sample_mid(500.0) - t_ref);

        CHECK(e_h2 < e_h1);
        CHECK(e_h4 < e_h2);
        CHECK(e_h4 / t_ref < 0.005);
        // Empirical convergence order p = log2(e_h1 / e_h2) should be ~2nd order.
        const double order_12 = std::log2(e_h1 / std::max(e_h2, 1e-15));
        CHECK(order_12 > 1.5);
    }

    // 5b. 2D wide-pour -> narrow-neck -> wide-pour DC resistance mesh convergence h -> h/2 -> h/4.
    // All polygon boundaries sit cleanly on multiples of 1000 um so every refinement resolves the
    // exact same physical geometry without sub-cell quantization noise.
    {
        ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, 12000.0, 6000.0};
        b.stackup = ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
        b.materials.ambient_c = 20.0;

        b.pours.push_back({"NET1", 0, make_rect_poly(0.0, 0.0, 4000.0, 6000.0), {}, "left_pour"});
        b.pours.push_back({"NET1", 0, make_rect_poly(4000.0, 2000.0, 8000.0, 4000.0), {}, "neck"});
        b.pours.push_back({"NET1", 0, make_rect_poly(8000.0, 0.0, 12000.0, 6000.0), {}, "right_pour"});

        b.pads.push_back({"NET1", "J1", "1", 0, -1, -1, Shape::rect(0.0, 1000.0, 1000.0, 5000.0),
                          {500.0, 3000.0}, 0.0, -1.0, "J1-1"});
        b.pads.push_back({"NET1", "J2", "1", 0, -1, -1, Shape::rect(11000.0, 1000.0, 12000.0, 5000.0),
                          {11500.0, 3000.0}, 0.0, -1.0, "J2-1"});
        b.pad_currents.push_back({"NET1", "J1", "1", +2.0, std::nullopt});
        b.pad_currents.push_back({"NET1", "J2", "1", -2.0, std::nullopt});

        auto solve_r = [&](double cell_um) {
            ThermalDcOptions opt;
            opt.cell_size_um = cell_um;
            const DcNetSolveResult dc = solve_dc_net(b, "NET1", opt);
            REQUIRE(dc.ok);
            return dc.effective_resistance_ohm;
        };

        const double r_ref = solve_r(125.0);
        const double err_1 = std::abs(solve_r(1000.0) - r_ref);
        const double err_2 = std::abs(solve_r(500.0) - r_ref);
        const double err_4 = std::abs(solve_r(250.0) - r_ref);

        CHECK(err_2 < err_1);
        CHECK(err_4 < err_2);
        CHECK(err_4 / r_ref < 0.01);
    }
}

// ---------------------------------------------------------------------------
// Test 6 — Min-cut bottleneck cross-section analyzer (HeyPCB Quack Core pattern)
// ---------------------------------------------------------------------------

TEST_CASE("thermal_dc: Test 6 min-cut bottleneck neck, parallel paths, and stitching vias",
          "[thermal_dc]") {
    const double thick_um = 35.0;

    // 6a. Narrow neck (500 um wide) between two wide pours (4000 um wide).
    {
        ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, 12000.0, 4000.0};
        b.stackup = ThermalDcStackup::make_uniform(1, thick_um, 1600.0);

        b.pours.push_back({"VBUS", 0, make_rect_poly(0.0, 0.0, 4000.0, 4000.0), {}, "left_pour"});
        b.pours.push_back({"VBUS", 0, make_rect_poly(4000.0, 1750.0, 8000.0, 2250.0), {}, "narrow_neck"});
        b.pours.push_back({"VBUS", 0, make_rect_poly(8000.0, 0.0, 12000.0, 4000.0), {}, "right_pour"});

        b.pads.push_back({"VBUS", "U1", "1", 0, -1, -1, Shape::rect(500.0, 1000.0, 2000.0, 3000.0),
                          {1250.0, 2000.0}, 0.0, -1.0, "U1-1"});
        b.pads.push_back({"VBUS", "U2", "1", 0, -1, -1, Shape::rect(10000.0, 1000.0, 11500.0, 3000.0),
                          {10750.0, 2000.0}, 0.0, -1.0, "U2-1"});

        ThermalDcOptions opt;
        opt.cell_size_um = 250.0;
        const BottleneckResult bn = find_current_bottleneck(
            b, "VBUS", {{"U1", "1"}}, {{"U2", "1"}}, 3.0, opt);
        REQUIRE(bn.ok);
        REQUIRE(bn.connected);
        CHECK(bn.disclaimer == kThermalDcDisclaimer);

        const double expected_area_mm2 = (500.0 * thick_um) * 1e-6;  // 0.0175 mm^2
        CHECK(bn.min_cross_section_mm2 == Approx(expected_area_mm2).epsilon(1e-4));
        CHECK(bn.equivalent_width_um == Approx(500.0).epsilon(1e-4));
        CHECK(bn.bottleneck_layer == 0);
        // Reported coordinates must land directly on the narrow neck [4000..8000] x [1750..2250].
        CHECK(bn.bottleneck_pos_um.x >= 4000.0 - 1.0);
        CHECK(bn.bottleneck_pos_um.x <= 8000.0 + 1.0);
        CHECK(bn.bottleneck_pos_um.y >= 1750.0 - 1.0);
        CHECK(bn.bottleneck_pos_um.y <= 2250.0 + 1.0);
        CHECK(bn.primary_kind == BottleneckPrimitiveKind::PourNeck);
        CHECK(bn.contributors.size() == 1);
        CHECK(bn.estimated_ampacity_a > 0.0);
        CHECK(bn.required_width_um > 0.0);
        CHECK(bn.current_density_a_mm2 == Approx(3.0 / expected_area_mm2).epsilon(1e-4));

        // 6b. Add a second identical parallel neck at y in [250, 750] -> exact 2x cross-section!
        b.pours.push_back({"VBUS", 0, make_rect_poly(4000.0, 250.0, 8000.0, 750.0), {}, "neck_2"});
        const BottleneckResult bn2 = find_current_bottleneck(
            b, "VBUS", {{"U1", "1"}}, {{"U2", "1"}}, 3.0, opt);
        REQUIRE(bn2.ok);
        REQUIRE(bn2.connected);
        CHECK(bn2.min_cross_section_mm2 == Approx(2.0 * expected_area_mm2).epsilon(1e-4));
        CHECK(bn2.equivalent_width_um == Approx(1000.0).epsilon(1e-4));
        CHECK(bn2.contributors.size() == 2);
    }

    // 6c. Single vs dual stitching vias between F.Cu and B.Cu:
    // exact barrel cross-section N * pi * (d_drill - t_plate) * t_plate.
    {
        const double drill_um = 300.0;
        const double plate_um = 25.0;
        const double single_barrel_mm2 = kTestPi * (drill_um - plate_um) * plate_um * 1e-6;
        CHECK(ThermalDcMaterials::via_barrel_area_mm2(drill_um, plate_um) ==
              Approx(single_barrel_mm2).epsilon(1e-12));

        ThermalDcBoard bv;
        bv.domain_um = {0.0, 0.0, 10000.0, 6000.0};
        bv.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
        bv.materials.via_plating_um = plate_um;

        // Wide pours on top (layer 0) and bottom (layer 1) so the via barrel(s) are strictly
        // the bottleneck between U1-1 (layer 0) and U2-1 (layer 1).
        bv.pours.push_back({"PGND", 0, make_rect_poly(0.0, 0.0, 10000.0, 6000.0), {}, "top_pour"});
        bv.pours.push_back({"PGND", 1, make_rect_poly(0.0, 0.0, 10000.0, 6000.0), {}, "bot_pour"});
        bv.pads.push_back({"PGND", "U1", "1", 0, -1, -1, Shape::rect(500.0, 2000.0, 2000.0, 4000.0),
                           {1250.0, 3000.0}, 0.0, -1.0, "U1-1"});
        bv.pads.push_back({"PGND", "U2", "1", 1, -1, -1, Shape::rect(8000.0, 2000.0, 9500.0, 4000.0),
                           {8750.0, 3000.0}, 0.0, -1.0, "U2-1"});
        bv.vias.push_back({"PGND", {5000.0, 2000.0}, drill_um, 600.0, 0, 1, -1.0, "V1"});

        ThermalDcOptions opt;
        opt.cell_size_um = 250.0;

        const BottleneckResult bn1 = find_current_bottleneck(
            bv, "PGND", {{"U1", "1"}}, {{"U2", "1"}}, 1.5, opt);
        REQUIRE(bn1.ok);
        REQUIRE(bn1.connected);
        CHECK(bn1.primary_kind == BottleneckPrimitiveKind::ViaBarrel);
        CHECK(bn1.min_cross_section_mm2 == Approx(single_barrel_mm2).epsilon(1e-5));
        CHECK(bn1.contributors.size() == 1);
        CHECK(bn1.contributors[0].id == "V1");
        CHECK(bn1.contributors[0].pos_um.x == Approx(5000.0));
        CHECK(bn1.contributors[0].pos_um.y == Approx(2000.0));

        // Add second parallel stitching via -> exact 2x barrel cross-section!
        bv.vias.push_back({"PGND", {5000.0, 4000.0}, drill_um, 600.0, 0, 1, -1.0, "V2"});
        const BottleneckResult bn2 = find_current_bottleneck(
            bv, "PGND", {{"U1", "1"}}, {{"U2", "1"}}, 1.5, opt);
        REQUIRE(bn2.ok);
        REQUIRE(bn2.connected);
        CHECK(bn2.primary_kind == BottleneckPrimitiveKind::ViaBarrel);
        CHECK(bn2.min_cross_section_mm2 == Approx(2.0 * single_barrel_mm2).epsilon(1e-5));
        CHECK(bn2.contributors.size() == 2);
    }

    // 6d. Track-only bottleneck & disconnected net check.
    {
        ThermalDcBoard bt;
        bt.domain_um = {0.0, 0.0, 10000.0, 4000.0};
        bt.stackup = ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
        bt.pads.push_back({"SIG", "R1", "1", 0, -1, -1, Shape::rect(500.0, 1500.0, 1500.0, 2500.0),
                           {1000.0, 2000.0}, 0.0, -1.0, "R1-1"});
        bt.pads.push_back({"SIG", "R2", "1", 0, -1, -1, Shape::rect(8500.0, 1500.0, 9500.0, 2500.0),
                           {9000.0, 2000.0}, 0.0, -1.0, "R2-1"});
        ThermalDcOptions opt;
        opt.cell_size_um = 250.0;

        // Disconnected before track is added.
        const BottleneckResult b_open = find_current_bottleneck(
            bt, "SIG", {{"R1", "1"}}, {{"R2", "1"}}, 0.5, opt);
        REQUIRE(b_open.ok);
        CHECK_FALSE(b_open.connected);
        CHECK(b_open.min_cross_section_mm2 == Approx(0.0));

        // Add narrow 250 um track joining the pads.
        bt.tracks.push_back({"SIG", 0, {1000.0, 2000.0}, {9000.0, 2000.0}, 250.0, "T1"});
        const BottleneckResult b_tr = find_current_bottleneck(
            bt, "SIG", {{"R1", "1"}}, {{"R2", "1"}}, 0.5, opt);
        REQUIRE(b_tr.ok);
        REQUIRE(b_tr.connected);
        CHECK(b_tr.min_cross_section_mm2 == Approx(250.0 * 35.0 * 1e-6).epsilon(0.02));
    }
}

// ---------------------------------------------------------------------------
// Test 7 — Determinism, locale-independent JSON, KiCadPcb integration & edge cases
// ---------------------------------------------------------------------------

TEST_CASE("thermal_dc: Test 7 determinism, JSON report, KiCadPcb builder & validation guards",
          "[thermal_dc]") {
    // 7a. Cited material table & enum names.
    const auto mats = cited_material_table();
    REQUIRE(mats.size() >= 8);
    CHECK(mats[0].name == "copper_electrical_conductivity_20c");
    CHECK(mats[0].value == Approx(5.80e7));
    CHECK_THAT(mats[0].source, ContainsSubstring("IEC 60028"));

    CHECK(std::string(bottleneck_primitive_kind_name(BottleneckPrimitiveKind::Track)) == "track");
    CHECK(std::string(bottleneck_primitive_kind_name(BottleneckPrimitiveKind::PourNeck)) == "pour_neck");
    CHECK(std::string(bottleneck_primitive_kind_name(BottleneckPrimitiveKind::ThermalSpoke)) == "thermal_spoke");
    CHECK(std::string(bottleneck_primitive_kind_name(BottleneckPrimitiveKind::ViaBarrel)) == "via_barrel");
    CHECK(std::string(bottleneck_primitive_kind_name(BottleneckPrimitiveKind::PadExit)) == "pad_exit");
    CHECK(std::string(bottleneck_primitive_kind_name(BottleneckPrimitiveKind::Unknown)) == "unknown");

    // Solid-filled via barrel clamp when 2 * plating >= drill.
    CHECK(ThermalDcMaterials::via_barrel_area_mm2(100.0, 60.0) ==
          Approx(0.25 * kTestPi * 100.0 * 100.0 * 1e-6).epsilon(1e-12));
    CHECK(ThermalDcMaterials::via_barrel_area_mm2(0.0, 25.0) == 0.0);

    // 7b. Byte-identical deterministic coupled report & JSON across repeated runs.
    ThermalDcBoard b = make_uniform_strip_board(10500.0, 2000.0, 35.0, 500.0, 2.5, 10.0, 25.0);
    b.heat_sources.push_back({"U_REG", 0, {4000.0, 500.0, 6000.0, 1500.0}, 0.4});
    ThermalDcOptions opt;
    opt.cell_size_um = 500.0;

    const ThermalDcReport r1 = solve_coupled_thermal_dc(b, opt);
    const ThermalDcReport r2 = solve_coupled_thermal_dc(b, opt);
    REQUIRE(r1.ok);
    REQUIRE(r2.ok);
    REQUIRE(r1.converged);
    const std::string j1 = r1.to_json();
    const std::string j2 = r2.to_json();
    CHECK(j1 == j2);
    CHECK(r1.max_temp_c == r2.max_temp_c);
    CHECK(r1.nets[0].voltage_drop_v == r2.nets[0].voltage_drop_v);

    // Mandatory disclaimer & assumptions fields present in JSON.
    CHECK_THAT(j1, ContainsSubstring("simulation, not validated against a measurement"));
    CHECK_THAT(j1, ContainsSubstring("\"film_coeff_w_m2k\": 10"));
    CHECK_THAT(j1, ContainsSubstring("\"ambient_c\": 25"));
    CHECK_THAT(j1, ContainsSubstring("\"via_plating_um\": 25"));
    CHECK_THAT(j1, ContainsSubstring("\"layer_thickness_um\": [35]"));
    CHECK_THAT(j1, ContainsSubstring("\"ref\": \"U_REG\""));
    CHECK_THAT(j1, ContainsSubstring("\"net\": \"PWR\""));
    CHECK_THAT(j1, ContainsSubstring("\"min_cross_section_mm2\""));

    // 7c. KiCadPcb + KiCadStackup integration (reads layers, stackup, tracks, filled zones, pads, vias).
    {
        const std::string pcb_text = R"kicad(
(kicad_pcb
  (version 20260206)
  (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.070))
      (layer "dielectric 1" (type "core") (thickness 1.46) (epsilon_r 4.4))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
  )
  (net 0 "")
  (net 1 "VDD")
  (footprint "R_0805"
    (layer "F.Cu")
    (at 2 2)
    (property "Reference" "R1")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "VDD"))
  )
  (footprint "R_0805"
    (layer "B.Cu")
    (at 8 2)
    (property "Reference" "R2")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net 1 "VDD"))
  )
  (segment (start 2 2) (end 5 2) (width 0.5) (layer "F.Cu") (net 1))
  (via (at 5 2) (size 0.8) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (segment (start 5 2) (end 8 2) (width 0.5) (layer "B.Cu") (net 1))
  (zone (net 1) (net_name "VDD") (layer "B.Cu") (uuid "11111111-1111-1111-1111-111111111111")
    (polygon (pts (xy 4 1) (xy 9 1) (xy 9 3) (xy 4 3)))
    (filled_polygon (layer "B.Cu") (pts (xy 4 1) (xy 9 1) (xy 9 3) (xy 4 3)))
  )
)
)kicad";
        const KiCadPcb pcb = read_kicad_pcb(pcb_text);
        ThermalDcBoard kb = ThermalDcBoard::from_kicad_pcb(pcb);
        REQUIRE(kb.stackup.num_layers() == 2);
        CHECK(kb.stackup.layer_thickness_um[0] == Approx(70.0));
        CHECK(kb.stackup.layer_thickness_um[1] == Approx(35.0));
        CHECK(kb.stackup.dielectric_um[0] == Approx(1460.0));
        CHECK(kb.tracks.size() == 2);
        CHECK(kb.vias.size() == 1);
        CHECK(kb.pours.size() == 1);
        CHECK(kb.pads.size() == 2);

        kb.pad_currents.push_back({"VDD", "R1", "1", +1.0, std::nullopt});
        kb.pad_currents.push_back({"VDD", "R2", "1", -1.0, std::nullopt});
        ThermalDcOptions kopt;
        kopt.cell_size_um = 250.0;
        const ThermalDcReport krep = solve_coupled_thermal_dc(kb, kopt);
        REQUIRE(krep.ok);
        REQUIRE(krep.converged);
        REQUIRE(krep.nets.size() == 1);
        CHECK(krep.nets[0].voltage_drop_v > 0.0);
        CHECK(krep.nets[0].min_cross_section_mm2 > 0.0);
        CHECK(krep.energy_balance_rel_err < 1e-5);
    }

    // 7d. Validation error guards & corner cases (imbalance, disconnected DC, bad stackup, auto_coarsen, pour holes).
    {
        // Empty stackup rejected.
        ThermalDcBoard bad;
        CHECK_FALSE(solve_dc_net(bad, "X").ok);
        CHECK_FALSE(solve_thermal_steady(bad).ok);
        CHECK_FALSE(solve_coupled_thermal_dc(bad).ok);
        CHECK_FALSE(find_current_bottleneck(bad, "X", {{"A", "1"}}, {{"B", "1"}}).ok);

        // Kirchhoff current imbalance rejected.
        ThermalDcBoard imb = make_uniform_strip_board(5000.0, 1000.0, 35.0, 500.0, 0.0);
        imb.pad_currents.push_back({"PWR", "J1", "1", +2.0, std::nullopt});
        imb.pad_currents.push_back({"PWR", "J2", "1", -1.0, std::nullopt});
        const DcNetSolveResult r_imb = solve_dc_net(imb, "PWR");
        CHECK_FALSE(r_imb.ok);
        CHECK_THAT(r_imb.error, ContainsSubstring("imbalance"));

        // Disconnected copper with balanced global current rejected.
        ThermalDcBoard disc;
        disc.domain_um = {0.0, 0.0, 10000.0, 2000.0};
        disc.stackup = ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
        disc.pads.push_back({"N", "A", "1", 0, -1, -1, Shape::rect(500.0, 500.0, 1500.0, 1500.0),
                             {1000.0, 1000.0}, 0.0, -1.0, "A-1"});
        disc.pads.push_back({"N", "B", "1", 0, -1, -1, Shape::rect(8500.0, 500.0, 9500.0, 1500.0),
                             {9000.0, 1000.0}, 0.0, -1.0, "B-1"});
        disc.pad_currents.push_back({"N", "A", "1", +1.0, std::nullopt});
        disc.pad_currents.push_back({"N", "B", "1", -1.0, std::nullopt});
        const DcNetSolveResult r_disc = solve_dc_net(disc, "N");
        CHECK_FALSE(r_disc.ok);
        CHECK_THAT(r_disc.error, ContainsSubstring("disconnected"));

        // Thermal solve with zero film coeff and no fixed_temps rejected.
        ThermalDcBoard no_sink = make_uniform_strip_board(4000.0, 2000.0, 35.0, 500.0, 0.0, 0.0, 25.0);
        CHECK_FALSE(solve_thermal_steady(no_sink).ok);

        // max_cells_per_layer guard vs auto_coarsen.
        ThermalDcBoard big = make_uniform_strip_board(10000.0, 10000.0, 35.0, 500.0, 0.0);
        big.heat_sources.push_back({"H", 0, {4000.0, 4000.0, 6000.0, 6000.0}, 0.1});
        ThermalDcOptions cap_opt;
        cap_opt.cell_size_um = 100.0;
        cap_opt.max_cells_per_layer = 100;
        cap_opt.auto_coarsen = false;
        CHECK_FALSE(solve_thermal_steady(big, cap_opt).ok);
        cap_opt.auto_coarsen = true;
        const ThermalSolveResult coarse_res = solve_thermal_steady(big, cap_opt);
        REQUIRE(coarse_res.ok);
        CHECK(coarse_res.assumptions.nx * coarse_res.assumptions.ny <= 100);

        // Pour with cutout hole + thin sub-grid track + Dirichlet DC voltage reference.
        ThermalDcBoard hole_b;
        hole_b.domain_um = {0.0, 0.0, 8000.0, 4000.0};
        hole_b.stackup = ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
        CopperPour ph;
        ph.net = "HNET";
        ph.layer = 0;
        ph.outline_um = make_rect_poly(0.0, 0.0, 8000.0, 4000.0);
        ph.holes_um.push_back(make_rect_poly(3000.0, 1000.0, 5000.0, 3000.0));
        ph.id = "pour_with_hole";
        hole_b.pours.push_back(ph);
        // Sub-grid thin track (40 um on 500 um cell).
        hole_b.tracks.push_back({"HNET", 0, {500.0, 2000.0}, {7500.0, 2000.0}, 40.0, "thin_tr"});
        hole_b.pads.push_back({"HNET", "P1", "1", 0, -1, -1, Shape::rect(200.0, 1500.0, 800.0, 2500.0),
                               {500.0, 2000.0}, 0.0, -1.0, "P1-1"});
        hole_b.pads.push_back({"HNET", "P2", "1", 0, -1, -1, Shape::rect(7200.0, 1500.0, 7800.0, 2500.0),
                               {7500.0, 2000.0}, 0.0, -1.0, "P2-1"});
        hole_b.pad_currents.push_back({"HNET", "P1", "1", +1.0, std::nullopt});
        hole_b.pad_currents.push_back({"HNET", "P2", "1", 0.0, 0.0});  // Dirichlet ground
        ThermalDcOptions hopt;
        hopt.cell_size_um = 500.0;
        const DcNetSolveResult hdr = solve_dc_net(hole_b, "HNET", hopt);
        REQUIRE(hdr.ok);
        CHECK(hdr.delta_v_v > 0.0);
        CHECK(hdr.total_joule_w > 0.0);
    }
}

TEST_CASE("DC map uses lateral strip density and checks even zero-current terminals", "[dc-cases]") {
    auto board = make_uniform_strip_board(6000, 2000, 35, 250, 0);
    board.pad_currents = {{"PWR", "J1", "1", -2, 0.0}, {"PWR", "J2", "1", 2, {}}};
    ThermalDcOptions opt;
    opt.named_dc_case = true;
    const auto dc = solve_dc_net(board, "PWR", opt);
    INFO(dc.error);
    REQUIRE(dc.ok);
    REQUIRE(dc.cell_linear_a_mm.size() == dc.cell_active.size());
    REQUIRE(dc.cell_copper_mm2.size() == dc.cell_active.size());
    for (std::size_t i = 0; i < dc.cell_active.size(); ++i) {
        CHECK(dc.cell_linear_a_mm[i] == Approx(2.0 / 2.0).epsilon(0.02));
        CHECK(dc.cell_copper_mm2[i] == Approx(0.25 * 0.25));
    }
    board.pours.clear();
    board.pad_currents[1].current_a = 0;
    const auto bad = solve_dc_net(board, "PWR", opt);
    REQUIRE_FALSE(bad.ok);
    CHECK_THAT(bad.error, ContainsSubstring("J2-1"));
    CHECK_THAT(bad.error, ContainsSubstring("J1-1"));
}

namespace {
detail::JsonValue case_results(const ThermalDcBoard& board, const std::string& cases) {
    const auto result = simulate_dc_cases(board, cases, false);
    REQUIRE(result.html.empty());
    detail::JsonValue parsed;
    std::string error;
    const bool valid = detail::StrictJsonParser(result.json).parse(parsed, error);
    INFO(error);
    REQUIRE(valid);
    return parsed.obj_val.at("cases");
}
}  // namespace

TEST_CASE("DC cases measure the area of a narrow section within one row", "[dc-cases]") {
    auto board = make_uniform_strip_board(12000, 6000, 35, 250, 0);
    board.pours = {{"PWR", 0, make_rect_poly(0, 0, 4000, 6000), {}, "left"},
                   {"PWR", 0, make_rect_poly(4000, 2000, 8000, 4000), {}, "neck"},
                   {"PWR", 0, make_rect_poly(8000, 0, 12000, 6000), {}, "right"}};
    const auto cases = case_results(board, R"({
        "schema_version":1,"grid_pitch_um":250,"thresholds_a_mm":[0.85,0.9],
        "cases":[{"name":"neck","net":"PWR","reference":{"ref":"J1","pin":"1"},
                  "terminals":[{"ref":"J2","pin":"1","current_a":-2}]}]})");
    const auto& c = cases.arr_val.at(0).obj_val;
    const auto& bands = c.at("thresholds").arr_val;
    // The neck carries 1 A/mm. At 90% of that value, allow one row for the shoulders.
    const auto area = [&](std::size_t i) { return bands.at(i).obj_val.at("area_above_mm2").num_val; };
    CHECK(area(1) == Approx(4 * 2).margin(2 * 0.25));
    // At 85%, three more cells at each of the four corners carry current above the limit
    // than in the uniform strip model. Include these cells in the reported area.
    CHECK(area(0) == Approx(8 + 12 * 0.25 * 0.25));
    CHECK(c.at("drop_mv").num_val > 0);
    CHECK(c.at("loss_w").num_val == Approx(c.at("drop_mv").num_val * 0.002).epsilon(0.001));
    CHECK(c.at("peak_current").obj_val.at("dx_um").num_val == 250);
    CHECK(c.at("peak_temperature").obj_val.at("dy_um").num_val == 250);
    for (const auto* key : {"peak_current", "peak_temperature"}) {
        const auto& peak = c.at(key).obj_val;
        CHECK(peak.at("disclaimer").str_val == kThermalDcDisclaimer);
        CHECK(peak.at("copper_um").num_val == 35);
        CHECK(peak.at("copper_source").str_val == "explicit_override");
    }
    CHECK(c.at("layers").arr_val.at(0).obj_val.at("copper_source").str_val == "explicit_override");
}

TEST_CASE("DC cases restore board heat after a zero override and keep the source", "[dc-cases]") {
    auto board = make_uniform_strip_board(6000, 2000, 35, 250, 1);
    board.heat_sources.push_back({"J2", 0, {5750, 0, 6000, 2000}, 0.001});
    const auto cases = case_results(board, R"({"schema_version":1,"cases":[
        {"name":"off","net":"PWR","reference":{"ref":"J1","pin":"1"},"power_w":{"J2":0},
         "terminals":[{"ref":"J2","pin":"1","current_a":0}]},
        {"name":"on","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "terminals":[{"ref":"J2","pin":"1","current_a":0}]}]})");
    const auto& off = cases.arr_val.at(0).obj_val;
    const auto& on = cases.arr_val.at(1).obj_val;
    CHECK(off.at("parts_w").num_val == 0);
    CHECK(on.at("parts_w").num_val == 0.001);
    CHECK(off.at("loads").arr_val.at(0).obj_val.at("source").str_val == "case");
    CHECK(on.at("loads").arr_val.at(0).obj_val.at("source").str_val == "board");
    const auto& off_load = off.at("loads").arr_val.at(0).obj_val;
    const auto& on_load = on.at("loads").arr_val.at(0).obj_val;
    CHECK(off_load.at("case_w").kind == detail::JsonValue::Kind::Number);
    CHECK(off_load.at("case_w").num_val == 0);
    CHECK(off_load.at("board_w").num_val == 0.001);
    CHECK(on_load.at("case_w").kind == detail::JsonValue::Kind::Null);
    CHECK(on_load.at("board_w").num_val == 0.001);
    CHECK(off.at("peak_current").obj_val.at("a_mm").num_val == 0);
    CHECK(on.at("peak_temperature").obj_val.at("temp_c").num_val > board.materials.ambient_c);
    CHECK(board.heat_sources.front().power_w == 0.001);
    CHECK(board.pad_currents.front().current_a == 1);
}

TEST_CASE("A named load cannot heat an unfitted part or remove its copper", "[dc-cases]") {
    const auto pcb = read_kicad_pcb(R"(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 1 "PWR")
  (footprint "Pad" (layer "F.Cu") (at 1 1) (property "Reference" "J1")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "PWR")))
  (footprint "Pad" (layer "F.Cu") (at 6 1) (property "Reference" "J2") (attr dnp)
    (property "PowerDissipation" "2 mW")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "PWR")))
  (segment (start 1 1) (end 6 1) (width 1) (layer "F.Cu") (net 1 "PWR")))
)");
    const auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    const auto cases = case_results(board, R"({"schema_version":1,"cases":[
        {"name":"override","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "power_w":{"J2":0.001},"terminals":[{"ref":"J2","pin":"1","current_a":0.5}]},
        {"name":"original","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "terminals":[{"ref":"J2","pin":"1","current_a":0.5}]}]})");
    const auto& first = cases.arr_val.at(0).obj_val;
    const auto& next = cases.arr_val.at(1).obj_val;
    CHECK(first.at("parts_w").num_val == 0);
    CHECK(next.at("parts_w").num_val == 0);
    CHECK(first.at("loss_w").num_val > 0);
    CHECK(first.at("loss_w").num_val == next.at("loss_w").num_val);
    const auto& load = first.at("loads").arr_val.at(0).obj_val;
    CHECK(load.at("source").str_val == "dnp");
    CHECK(load.at("power_w").num_val == 0);
    CHECK(load.at("case_w").num_val == 0.001);
    CHECK(load.at("operating_power").obj_val.at("fields").arr_val.at(0).obj_val.at("watts").num_val == 0.002);
    const auto& inherited = next.at("loads").arr_val.at(0).obj_val;
    CHECK(inherited.at("source").str_val == "dnp");
    CHECK(inherited.at("case_w").kind == detail::JsonValue::Kind::Null);
    CHECK(board.heat_sources.empty());
}

TEST_CASE("A named zero differs from a missing load and does not carry over", "[dc-cases]") {
    const auto board = make_uniform_strip_board(6000, 2000, 35, 250, 1);
    const auto cases = case_results(board, R"({"schema_version":1,"cases":[
        {"name":"warm","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "power_w":{"J2":0.001},"terminals":[{"ref":"J2","pin":"1","current_a":0}]},
        {"name":"zero","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "power_w":{"J2":0},"terminals":[{"ref":"J2","pin":"1","current_a":0}]},
        {"name":"absent","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "terminals":[{"ref":"J2","pin":"1","current_a":0}]}]})");
    const auto& warm = cases.arr_val.at(0).obj_val;
    const auto& zero = cases.arr_val.at(1).obj_val;
    const auto& absent = cases.arr_val.at(2).obj_val;
    CHECK(warm.at("parts_w").num_val == 0.001);
    CHECK(zero.at("parts_w").num_val == 0);
    CHECK(absent.at("parts_w").num_val == 0);
    const auto& load = zero.at("loads").arr_val.at(0).obj_val;
    CHECK(load.at("source").str_val == "case");
    CHECK(load.at("case_w").kind == detail::JsonValue::Kind::Number);
    CHECK(load.at("case_w").num_val == 0);
    CHECK(load.at("board_w").kind == detail::JsonValue::Kind::Null);
    CHECK(absent.at("loads").arr_val.empty());
    CHECK(board.heat_sources.empty());
}

TEST_CASE("Named cases retain the footprint field and distinguish a caller load", "[dc-cases]") {
    const auto pcb = read_kicad_pcb(R"(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 1 "PWR")
  (footprint "Pad" (layer "F.Cu") (at 1 1) (property "Reference" "J1")
    (property "PowerDissipation" "2 mW")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "PWR")))
  (footprint "Pad" (layer "F.Cu") (at 6 1) (property "Reference" "J2")
    (property "PowerDissipation" "0 W")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "PWR")))
  (segment (start 1 1) (end 6 1) (width 1) (layer "F.Cu") (net 1 "PWR")))
)");
    auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    const auto input = R"({"schema_version":1,"cases":[
        {"name":"off","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "power_w":{"J1":0},"terminals":[{"ref":"J2","pin":"1","current_a":0}]},
        {"name":"original","net":"PWR","reference":{"ref":"J1","pin":"1"},
         "terminals":[{"ref":"J2","pin":"1","current_a":0}]}]})";
    const auto cases = case_results(board, input);
    const auto& off = cases.arr_val.at(0).obj_val;
    const auto& on = cases.arr_val.at(1).obj_val;
    CHECK(off.at("parts_w").num_val == 0);
    CHECK(on.at("parts_w").num_val == 0.002);
    const auto& zero = off.at("loads").arr_val.at(0).obj_val;
    const auto& field = on.at("loads").arr_val.at(0).obj_val;
    const auto& other = on.at("loads").arr_val.at(1).obj_val;
    CHECK(zero.at("source").str_val == "case");
    CHECK(zero.at("board_w").num_val == 0.002);
    CHECK(field.at("case_w").kind == detail::JsonValue::Kind::Null);
    CHECK(field.at("source").str_val == "footprint");
    CHECK(other.at("source").str_val == "footprint");
    CHECK(other.at("board_w").kind == detail::JsonValue::Kind::Number);
    CHECK(other.at("board_w").num_val == 0);
    CHECK(board.heat_sources.at(0).power_w == 0.002);
    board.load_inputs.at("J1").caller_w = 0.003;
    const auto custom = case_results(board, input);
    CHECK(custom.arr_val.at(0).obj_val.at("parts_w").num_val == 0);
    CHECK(custom.arr_val.at(1).obj_val.at("parts_w").num_val == 0.003);
    const auto& requested = custom.arr_val.at(0).obj_val.at("loads").arr_val.at(0).obj_val;
    CHECK(requested.at("operating_power").obj_val.at("caller_w").num_val == 0.003);
    CHECK(custom.arr_val.at(1).obj_val.at("loads").arr_val.at(0).obj_val.at("source").str_val == "caller");
    CHECK_FALSE(board.load_inputs.at("J1").case_w.has_value());
    CHECK(zero.at("operating_power").obj_val.at("fields").arr_val.at(0).obj_val.at("text").str_val == "2 mW");
}

TEST_CASE("DC cases reject invalid or ambiguous input", "[dc-cases]") {
    auto board = make_uniform_strip_board(6000, 2000, 35, 250, 0);
    const std::string c = R"({"name":"load","net":"PWR","reference":{"ref":"J1","pin":"1"},
        "terminals":[{"ref":"J2","pin":"1","current_a":1}]})";
    const std::string prefix = R"({"schema_version":1,"cases":[)";
    for (const std::string field : {"\"schema_version\":1", "\"unknown\":0", "\"thresholds_a_mm\":[1,1]",
                                    "\"thresholds_a_mm\":[1]", "\"grid_pitch_um\":0"}) {
        CHECK_THROWS(simulate_dc_cases(board, prefix + c + "]," + field + "}", false));
    }
    CHECK_THROWS(simulate_dc_cases(board, prefix + c + "," + c + "]}", false));
    CHECK_THROWS(simulate_dc_cases(board, prefix + "]}", false));
    CHECK_THROWS(simulate_dc_cases(board, R"({"schema_version":2,"cases":[)" + c + "]}", false));
    for (const std::string field : {"\"power_w\":{\"J1\":-1}", "\"power_w\":{\"X\":0}",
                                    "\"unknown\":0", "\"name\":\"other\""}) {
        CHECK_THROWS(simulate_dc_cases(board, prefix + c.substr(0, c.size()-1) + "," + field + "}]}", false));
    }
    board.pads.push_back(board.pads.front());
    CHECK_THROWS_WITH(simulate_dc_cases(board, prefix + c + "]}", false), ContainsSubstring("ambiguous"));
}

TEST_CASE("A balanced pair on an island does not share the DC reference", "[dc-cases]") {
    auto board = make_uniform_strip_board(6000, 2000, 35, 250, 0);
    board.pours.front().outline_um = make_rect_poly(3000, 0, 6000, 2000);
    auto pad = board.pads.back();
    pad.ref = "J3";
    pad.shape_um = Shape::rect(3000, 0, 3250, 2000);
    pad.center_um = {3125, 1000};
    board.pads.push_back(pad);
    const auto input = R"({"schema_version":1,"cases":[{"name":"island","net":"PWR",
        "reference":{"ref":"J1","pin":"1"},"terminals":[{"ref":"J2","pin":"1","current_a":1},
        {"ref":"J3","pin":"1","current_a":-1}]}]})";
    CHECK_THROWS_WITH(simulate_dc_cases(board, input, false),
                      ContainsSubstring("J2-1 has no copper path to reference J1-1"));
}

TEST_CASE("A 45-degree track has the correct normal section and resistance", "[thermal_dc][item96]") {
    for (const int sign : {-1, 1}) {
        auto b = make_uniform_strip_board(14000, 14000, 35, 100, 1, 10, 20);
        b.pours.clear();
        for (auto& pad : b.pads) {
            const double x = pad.ref == "J1" ? 1500.0 : 12500.0;
            const double y = sign == 1 ? x : 14000 - x;
            pad.center_um = {x, y};
            pad.shape_um = Shape::rect(x - 900, y - 900, x + 900, y + 900);
        }
        b.tracks.push_back({"PWR", 0, b.pads[0].center_um, b.pads[1].center_um, 1000, "strip"});
        ThermalDcOptions opt;
        opt.cell_size_um = 50;
        const auto cut = [&] {
            return find_current_bottleneck(b, "PWR", {{"J1", "1"}}, {{"J2", "1"}}, 1, opt);
        };
        const auto raw = cut();
        opt.project_diagonal_tracks = true;
        const auto normal = cut();
        REQUIRE(raw.connected);
        REQUIRE(normal.connected);
        CHECK(normal.primary_kind == BottleneckPrimitiveKind::Track);
        CHECK(normal.equivalent_width_um == Approx(1000).epsilon(0.06));
        CHECK(raw.equivalent_width_um == Approx(normal.equivalent_width_um * std::sqrt(2.0)));
        const auto dc = solve_dc_net(b, "PWR", opt);
        opt.geometric_multigrid = true;
        const auto mg = solve_dc_net(b, "PWR", opt);
        INFO(mg.error);
        REQUIRE(dc.ok);
        REQUIRE(mg.ok);
        // The pad contact lies between the center and the nearest corner.
        const double r_per_m = 1.0 / (b.materials.copper_sigma_20c_s_m * 35e-6 * 1e-3);
        CAPTURE(sign, raw.equivalent_width_um, normal.equivalent_width_um, mg.effective_resistance_ohm,
                dc.pcg_iters, mg.pcg_iters, mg.pcg_rel_residual);
        CHECK(mg.effective_resistance_ohm > r_per_m * 0.0092 * std::sqrt(2.0));
        CHECK(mg.effective_resistance_ohm < r_per_m * 0.011 * std::sqrt(2.0));
        CHECK(mg.effective_resistance_ohm == Approx(dc.effective_resistance_ohm).epsilon(1e-8));
        CHECK(mg.total_joule_w == Approx(mg.effective_resistance_ohm).epsilon(1e-8));
        CHECK(mg.pcg_rel_residual < 1.01e-10);
        CHECK(mg.multigrid_levels > 1);
    }
}

TEST_CASE("Multigrid retains a 501 by 503 thermal grid and conserves heat", "[thermal_dc][item96]") {
    constexpr int nx = 501, ny = 503;
    ThermalDcBoard b;
    b.domain_um = {0, 0, nx * 250.0, ny * 250.0};
    b.stackup = ThermalDcStackup::make_uniform(1, 35, 1600);
    b.stackup.single_layer_substrate_um = 1600;
    b.materials.ambient_c = 0;
    constexpr double watts = 0.1;
    b.heat_sources.push_back({"U1", 0, {62510, 62760, 62740, 62990}, watts});
    ThermalDcOptions opt;
    REQUIRE_FALSE(solve_thermal_steady(b, opt).ok);
    opt.max_cells_per_layer = nx * ny;
    opt.geometric_multigrid = true;
    opt.max_pcg_iters = 250;
    const auto t = solve_thermal_steady(b, opt);
    CAPTURE(t.error, t.pcg_iters, t.pcg_rel_residual, t.multigrid_levels, t.energy_balance_rel_err,
            t.max_temp_c, t.q_out_w);
    REQUIRE(t.ok);
    REQUIRE(t.cell_temp_c.size() == nx * ny);
    CHECK(t.multigrid_levels > 1);
    CHECK(t.q_in_w == watts);
    CHECK(t.energy_balance_rel_err < 1e-8);
    CHECK(t.max_temp_c == t.temp_at(0, nx / 2, ny / 2));
    CHECK(t.temp_at(0, 250, 231) == Approx(t.temp_at(0, 250, 271)).epsilon(1e-8));

    // The load vector has only one nonzero element.
    const double sheet = b.materials.fr4_k_inplane_w_mk * (35 + b.stackup.single_layer_substrate_um) * 1e-6;
    double sum = 0;
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            const double v = t.temp_at(0, x, y);
            double r = v * 20 * 250e-6 * 250e-6;
            if (x > 0) r += sheet * (v - t.temp_at(0, x - 1, y));
            if (y > 0) r += sheet * (v - t.temp_at(0, x, y - 1));
            if (x + 1 < nx) r += sheet * (v - t.temp_at(0, x + 1, y));
            if (y + 1 < ny) r += sheet * (v - t.temp_at(0, x, y + 1));
            if (x == nx / 2 && y == ny / 2) r -= watts;
            sum += r * r;
        }
    }
    const double relative = std::sqrt(sum) / watts;
    CAPTURE(relative, t.temp_at(0, 250, 231));
    CHECK(relative == Approx(t.pcg_rel_residual).margin(1e-13));
    CHECK(relative < 1.01e-10);
    const auto repeat = solve_thermal_steady(b, opt);
    const bool identical = repeat.cell_temp_c == t.cell_temp_c;
    CHECK(identical);
}

TEST_CASE("The solver rejects invalid data, cancellation and incomplete solves", "[thermal_dc][item96]") {
    auto b = make_uniform_strip_board(11000, 2000, 35, 250, 2);
    ThermalDcOptions opt;
    opt.max_coupling_iters = 1;
    const auto rep = solve_coupled_thermal_dc(b, opt);
    CHECK_FALSE(rep.ok);
    CHECK_FALSE(rep.converged);
    CHECK(rep.coupling_iters == 1);
    CHECK(rep.final_coupling_delta_c > opt.coupling_tol_c);
    b.heat_sources.push_back({"U1", 0, {500, 500, 750, 750}, 1});
    opt.max_pcg_iters = 1;
    const auto t = solve_thermal_steady(b, opt);
    CHECK_FALSE(t.ok);
    CHECK(t.pcg_iters == 1);
    CHECK(t.pcg_rel_residual > opt.pcg_rtol);
    CHECK_FALSE(solve_dc_net(b, "PWR", opt).ok);
    opt = {};
    int calls = 0;
    opt.cancelled = [&] { return ++calls == 3; };
    const auto stopped = solve_thermal_steady(b, opt);
    CHECK_FALSE(stopped.ok);
    CHECK(stopped.pcg_iters == 1);
    CHECK(stopped.error == "solver canceled");
    opt.cancelled = [] { return true; };
    CHECK_FALSE(solve_coupled_thermal_dc(b, opt).ok);
    opt = {};
    const double inf = std::numeric_limits<double>::infinity();
    std::vector<double> field(44 * 8, inf);
    CHECK_FALSE(solve_thermal_steady(b, opt, &field).ok);
    CHECK_FALSE(solve_dc_net(b, "PWR", opt, &field).ok);
    b.pad_currents[0].fixed_voltage_v = inf;
    CHECK_FALSE(solve_dc_net(b, "PWR", opt).ok);
    opt.coupling_tol_c = inf;
    CHECK_FALSE(solve_coupled_thermal_dc(b, opt).ok);
    opt.pcg_rtol = inf;
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
    opt = {};
    opt.max_cells_per_layer = std::numeric_limits<int>::max();
    b.domain_um = {0, 0, 40000, 40000};
    b.stackup = ThermalDcStackup::make_uniform(2);
    opt.cell_size_um = 1;
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
    opt.cell_size_um = 1e-12;
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
}

TEST_CASE("Multigrid conserves current on a large copper sheet", "[thermal_dc][item96]") {
    constexpr int nx = 501, ny = 501;
    const auto b = make_uniform_strip_board(nx * 250, ny * 250, 35, 250, 1, 10, 20);
    ThermalDcOptions opt;
    opt.max_cells_per_layer = nx * ny;
    opt.geometric_multigrid = true;
    opt.max_pcg_iters = 500;
    const auto dc = solve_dc_net(b, "PWR", opt);
    const double exact = (nx - 1.0) / (ny * 35e-6 * b.materials.copper_sigma_20c_s_m);
    CAPTURE(dc.error, dc.pcg_iters, dc.pcg_rel_residual, dc.multigrid_levels, dc.total_joule_w,
            dc.effective_resistance_ohm, exact);
    REQUIRE(dc.ok);
    CHECK(dc.active_cells == nx * ny);
    CHECK(dc.pcg_rel_residual < 1.01e-10);
    CHECK(dc.effective_resistance_ohm == Approx(exact).epsilon(1e-8));
    CHECK(dc.total_joule_w == Approx(exact).epsilon(1e-8));
    double current = 0;
    for (int y = 0; y < ny; ++y) {
        const auto center = static_cast<std::size_t>(y * nx + nx / 2);
        current += (dc.cell_voltage_v[center] - dc.cell_voltage_v[center + 1]) *
                   (35e-6 * b.materials.copper_sigma_20c_s_m);
    }
    CAPTURE(current);
    CHECK(current == Approx(1).epsilon(1e-8));
}

TEST_CASE("The coupled report retains limits and rejects a canceled cut", "[thermal_dc][item96]") {
    const auto b = make_uniform_strip_board(11000, 2000, 35, 250, 2);
    ThermalDcOptions opt;
    opt.geometric_multigrid = true;
    opt.project_diagonal_tracks = true;
    const auto r = solve_coupled_thermal_dc(b, opt);
    REQUIRE(r.ok);
    REQUIRE(r.dc_results.size() == 1);
    CHECK(r.thermal_result.multigrid_levels > 1);
    CHECK(r.dc_results.front().multigrid_levels > 1);
    const auto json = r.to_json();
    CHECK_THAT(json, ContainsSubstring("\"geometric_multigrid\": true"));
    CHECK_THAT(json, ContainsSubstring("\"project_diagonal_tracks\": true"));
    CHECK_THAT(json, ContainsSubstring("\"max_pcg_iters\": 20000"));
    CHECK_THAT(json, ContainsSubstring("\"pcg_rel_residual\":"));
    CHECK(solve_coupled_thermal_dc(b, opt).to_json() == json);
    int calls = 0;
    opt.cancelled = [&] { return ++calls == 2; };
    const auto cut = find_current_bottleneck(b, "PWR", {{"J1", "1"}}, {{"J2", "1"}}, 2, opt);
    CHECK_FALSE(cut.ok);
    CHECK(cut.error == "solver canceled");
    calls = 0;
    CHECK_FALSE(solve_dc_net(b, "PWR", opt).ok);

    opt.cancelled = {};
    opt.max_pcg_iters = 1;
    const auto failure = solve_coupled_thermal_dc(b, opt);
    CHECK_FALSE(failure.ok);
    REQUIRE(failure.dc_results.size() == 1);
    CHECK(failure.dc_results.front().pcg_iters == 1);
    CHECK(failure.dc_results.front().pcg_rel_residual > opt.pcg_rtol);
}

TEST_CASE("Invalid boundaries and tolerances cannot disable the thermal and DC checks", "[thermal_dc][item96]") {
    const auto base = make_uniform_strip_board(20500, 2000, 35, 500, 4, 10, 20);
    for (double value : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        auto b = base;
        b.fixed_temps.push_back({0, b.domain_um, value});
        CHECK_FALSE(solve_thermal_steady(b).ok);
        CHECK_FALSE(solve_coupled_thermal_dc(b).ok);
    }
    auto sink = base;
    sink.pad_currents.erase(sink.pad_currents.begin());
    for (double value : {-1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        ThermalDcOptions opt;
        opt.current_imbalance_tol_a = value;
        CHECK_FALSE(solve_dc_net(sink, "PWR", opt).ok);
        CHECK_FALSE(solve_coupled_thermal_dc(sink, opt).ok);
    }
}

TEST_CASE("The final coupled field must satisfy both temperature limits", "[thermal_dc][item96]") {
    ThermalDcOptions opt;
    opt.cell_size_um = 500;
    opt.compute_bottlenecks = false;
    opt.max_coupling_iters = 1;
    auto strip = [](double amps) {
        return make_uniform_strip_board(20500, 2000, 35, 500, amps, 10, 20);
    };
    opt.coupling_tol_c = 1400;
    const auto hot = solve_coupled_thermal_dc(strip(10), opt);
    CHECK_FALSE(hot.ok);
    CHECK_FALSE(hot.converged);
    CHECK(hot.final_coupling_delta_c > 1400);
    CHECK(hot.max_temp_c > 1500);
    CHECK(hot.max_temp_c == hot.thermal_result.max_temp_c);
    CHECK_THAT(hot.error, ContainsSubstring("thermal runaway"));

    opt.coupling_tol_c = 400;
    const auto unstable = solve_coupled_thermal_dc(strip(8), opt);
    CHECK_FALSE(unstable.ok);
    CHECK_FALSE(unstable.converged);
    CHECK(unstable.final_coupling_delta_c > 400);
    CHECK(unstable.thermal_result.max_temp_c < 1500);
    CHECK_THAT(unstable.error, ContainsSubstring("coupling tolerance"));

    const auto stable = solve_coupled_thermal_dc(strip(4), opt);
    REQUIRE(stable.ok);
    const auto dc = solve_dc_net(strip(4), "PWR", opt);
    REQUIRE(dc.ok);
    const auto initial = solve_thermal_steady(strip(4), opt, &dc.cell_joule_w);
    REQUIRE(initial.ok);
    double delta = 0;
    for (std::size_t i = 0; i < initial.cell_temp_c.size(); ++i) {
        delta = std::max(delta, std::abs(stable.thermal_result.cell_temp_c[i] - initial.cell_temp_c[i]));
    }
    CHECK(stable.final_coupling_delta_c == Approx(delta));
    auto passive = strip(0);
    passive.heat_sources.push_back({"U1", 0, passive.domain_um, 0.125});
    const auto heat = solve_coupled_thermal_dc(passive, opt);
    REQUIRE(heat.ok);
    CHECK(heat.final_coupling_delta_c == 0);
}

TEST_CASE("A fine grid near a heater resolves the peak and the local probe", "[thermal_dc][item96][accuracy]") {
    // Insulated ends. The first 2 mm of a 40 mm strip dissipate 20 mW.
    // Match temperature and heat flux at x = 2 mm. All lengths in the formula are in metres.
    ThermalDcBoard b;
    b.domain_um = {0, 0, 40000, 2000};
    b.stackup = ThermalDcStackup::make_uniform(1, 35);
    b.stackup.single_layer_substrate_um = 1600;
    b.materials.ambient_c = 0;
    b.heat_sources.push_back({"U1", 0, {0, 0, 2000, 2000}, 0.02});
    const double m = std::sqrt(20.0 / (0.8 * 0.001635));
    const double scale = 0.02 / (20.0 * 0.002 * 0.002);
    const auto exact = [&](double x) {
        return scale * (1 - std::sinh(m * 0.038) * std::cosh(m * x) / std::sinh(m * 0.040));
    };

    ThermalDcOptions opt;
    opt.geometric_multigrid = true;
    opt.cell_size_um = 1000;
    const auto coarse = solve_thermal_steady(b, opt);
    REQUIRE(coarse.ok);
    opt.cell_size_um = 250;
    const auto fine = solve_thermal_steady(b, opt);
    REQUIRE(fine.ok);

    // Use the coarse field to set the last column of the local grid.
    b.domain_um.x1 = 12000;
    const double edge = coarse.sample_temp_c(0, {11875, 1000});
    b.fixed_temps.push_back({0, {11750, 0, 12000, 2000}, edge});
    const auto local = solve_thermal_steady(b, opt);
    REQUIRE(local.ok);
    CHECK(local.cell_temp_c.size() + coarse.cell_temp_c.size() < fine.cell_temp_c.size());
    for (const auto* t : {&coarse, &fine, &local}) {
        const double peak = t->max_rise_c;
        const double probe = t->sample_temp_c(0, {1500, 1000});
        CAPTURE(t->assumptions.nx, peak, probe, t->pcg_iters, t->pcg_rel_residual, t->energy_balance_rel_err);
        CHECK(t->multigrid_levels > 1);
        CHECK(t->pcg_rel_residual <= opt.pcg_rtol);
        CHECK(t->q_in_w == Approx(0.02));
        CHECK(t->energy_balance_rel_err < 1e-6);
        if (t == &coarse) continue;
        CHECK(peak == Approx(exact(0)).margin(0.002));
        CHECK(probe == Approx(exact(0.0015)).margin(0.002));
        CHECK(std::abs(peak - exact(0)) < std::abs(coarse.max_rise_c - exact(0)));
        CHECK(std::abs(probe - exact(0.0015)) <
              std::abs(coarse.sample_temp_c(0, {1500, 1000}) - exact(0.0015)));
    }
}

TEST_CASE("A heater supplies power in proportion to its area on each cell", "[thermal_dc][item96][accuracy]") {
    ThermalDcBoard b;
    b.domain_um = {0, 0, 2000, 2000};
    b.stackup = ThermalDcStackup::make_uniform(1, 35);
    b.materials.ambient_c = 0;
    b.heat_sources.push_back({"U1", 0, {250, 500, 1250, 2000}, 0.06});
    ThermalDcOptions opt;
    opt.cell_size_um = 1000;
    // The overlap areas have the ratio 3:1:6:2. Recover the load from each heat balance.
    const auto t = solve_thermal_steady(b, opt);
    REQUIRE(t.ok);
    CHECK(t.q_in_w == Approx(0.06));
    const double expected[] = {0.015, 0.005, 0.030, 0.010};
    for (int i = 0; i < 4; ++i) {
        const double v = t.cell_temp_c[i];
        const double q = 20e-6 * v + 0.8 * 35e-6 * (2 * v - t.cell_temp_c[i ^ 1] - t.cell_temp_c[i ^ 2]);
        CAPTURE(i, q);
        CHECK(q == Approx(expected[i]).margin(1e-12));
    }

    // Exclude the last cell. The three remaining cells must receive all the power.
    b.thermal_outline_um = make_rect_poly(0, 0, 2000, 2000);
    b.thermal_cutouts_um.push_back(make_rect_poly(1000, 1000, 2000, 2000));
    const auto masked = solve_thermal_steady(b, opt);
    REQUIRE(masked.ok);
    CHECK(masked.q_out_w == Approx(0.06));
    const double v = masked.temp_at(0, 1, 0);
    CHECK(20e-6 * v + 0.8 * 35e-6 * (v - masked.temp_at(0, 0, 0)) == Approx(0.006).margin(1e-12));

    b.thermal_outline_um.clear();
    b.thermal_cutouts_um.clear();
    b.heat_sources.front().footprint_um = {2000, 0, 2500, 500};
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
    b.heat_sources.front().footprint_um = {0, 0, std::numeric_limits<double>::infinity(), 500};
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
}

TEST_CASE("A heat source that only touches the board edge has no overlap", "[thermal_dc][item96][accuracy]") {
    // Six columns at 1537 / 6 um. Adding the last pitch can round past the board edge.
    ThermalDcBoard b;
    b.domain_um = {0, 0, 1537, 1537};
    b.stackup = ThermalDcStackup::make_uniform(1, 35);
    ThermalDcOptions opt;
    opt.cell_size_um = 250;
    b.heat_sources.push_back({"U1", 0, {1537, 0, 1700, 250}, 0.001});
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
    b.heat_sources.front().footprint_um = {0, 1537, 250, 1700};
    CHECK_FALSE(solve_coupled_thermal_dc(b, opt).ok);

    b.heat_sources.front().footprint_um = {1536, 1536, 1700, 1700};
    const auto r = solve_coupled_thermal_dc(b, opt);
    REQUIRE(r.ok);
    CHECK(r.q_in_w == Approx(0.001));
    CHECK(r.q_out_w == Approx(0.001));
    REQUIRE(r.parts.size() == 1);
    CHECK(r.parts.front().max_temp_c == r.thermal_result.temp_at(0, 5, 5));
}

// Hash the IEEE 754 bits in grid order. Byte order does not affect the result.
static std::uint64_t field_hash(const std::vector<double>& field) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const double value : field) {
        hash ^= std::bit_cast<std::uint64_t>(value);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

TEST_CASE("Both multigrid methods resolve a copper to laminate transition", "[thermal_dc][item96][accuracy]") {
    ThermalDcBoard b;
    b.domain_um = {0, 0, 12250, 8250};
    b.stackup = ThermalDcStackup::make_uniform(1, 35);
    b.materials.fr4_k_inplane_w_mk = b.materials.copper_k_w_mk / 1000;
    b.materials.ambient_c = 0;
    b.thermal_outline_um = make_rect_poly(0, 0, 12250, 8250);
    b.thermal_cutouts_um.push_back(make_rect_poly(4500, 2250, 5500, 5500));
    b.pours.push_back({"A", 0, make_rect_poly(0, 0, 6000, 8250), {}, "left"});
    b.pours.push_back({"B", 0, make_rect_poly(6500, 0, 12250, 8250), {}, "right"});
    b.heat_sources.push_back({"U1", 0, {3100, 3200, 4300, 5100}, 0.02});
    ThermalDcOptions opt;
    opt.max_pcg_iters = 1000;
    const auto reference = solve_thermal_steady(b, opt);
    REQUIRE(reference.ok);
    CHECK(reference.multigrid_levels == 0);
    for (bool aggregate : {false, true}) {
        opt.geometric_multigrid = !aggregate;
        opt.aggregation_multigrid = aggregate;
        const auto t = solve_thermal_steady(b, opt);
        const double probe = t.sample_temp_c(0, {7500, 4000});
        CAPTURE(aggregate, t.error, t.pcg_iters, t.pcg_rel_residual, t.multigrid_levels,
                t.max_rise_c, probe, t.energy_balance_rel_err);
        REQUIRE(t.ok);
        CHECK(t.multigrid_levels > 1);
        CHECK(t.pcg_rel_residual <= opt.pcg_rtol);
        CHECK(t.energy_balance_rel_err < 1e-8);
        CHECK(t.q_out_w == Approx(0.02));
        CHECK(probe > 0);
        CHECK(probe < t.max_rise_c / 2);
        REQUIRE(t.cell_temp_c.size() == reference.cell_temp_c.size());
        double max_error = 0;
        for (std::size_t i = 0; i < t.cell_temp_c.size(); ++i)
            max_error = std::max(max_error, std::abs(t.cell_temp_c[i] - reference.cell_temp_c[i]));
        CAPTURE(max_error);
        CHECK(max_error < 1e-6);
        const bool identical = t.cell_temp_c == solve_thermal_steady(b, opt).cell_temp_c;
        CHECK(identical);
        const auto hash = field_hash(t.cell_temp_c);
        CAPTURE(hash);
        CHECK(hash == (aggregate ? 0x3524adcc6ed042c2ULL : 0xe7a6ea062e30d8b9ULL));
    }
    opt.geometric_multigrid = true;
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
}

TEST_CASE("Aggregation preserves sheet resistance and the coupled report", "[thermal_dc][item96][accuracy]") {
    const auto b = make_uniform_strip_board(11250, 2250, 35, 250, 1, 10, 20);
    ThermalDcOptions opt;
    opt.aggregation_multigrid = true;
    const auto dc = solve_dc_net(b, "PWR", opt);
    CAPTURE(dc.error, dc.pcg_iters, dc.pcg_rel_residual, dc.multigrid_levels, dc.effective_resistance_ohm);
    REQUIRE(dc.ok);
    CHECK(dc.multigrid_levels > 1);
    CHECK(dc.pcg_rel_residual <= opt.pcg_rtol);
    const double exact = 44.0 / (9 * 35e-6 * b.materials.copper_sigma_20c_s_m);
    CHECK(dc.effective_resistance_ohm == Approx(exact).epsilon(1e-8));
    CHECK(dc.total_joule_w == Approx(exact).epsilon(1e-8));
    const auto voltage_hash = field_hash(dc.cell_voltage_v);
    CAPTURE(voltage_hash);
    CHECK(voltage_hash == 0x1f450c988c267699ULL);
    const auto r = solve_coupled_thermal_dc(b, opt);
    REQUIRE(r.ok);
    CHECK(r.thermal_result.multigrid_levels > 1);
    CHECK_THAT(r.to_json(), ContainsSubstring("\"aggregation_multigrid\": true"));
    CHECK(solve_coupled_thermal_dc(b, opt).to_json() == r.to_json());
    opt.max_pcg_iters = 1;
    CHECK_FALSE(solve_dc_net(b, "PWR", opt).ok);
    int calls = 0;
    opt.cancelled = [&] { return ++calls == 3; };
    CHECK(solve_dc_net(b, "PWR", opt).error == "solver canceled");
}

TEST_CASE("Both multigrid methods match Jacobi on the two-layer plate", "[thermal_dc][item96][accuracy]") {
    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, 60000.0, 60000.0};
    b.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1500.0);
    b.materials.fr4_k_inplane_w_mk = 0.81;
    b.materials.fr4_k_through_w_mk = 0.29;
    b.materials.film_coeff_w_m2k = 10.0;
    b.materials.ambient_c = 0.0;
    b.pours.push_back({"TOP", 0, make_rect_poly(0.0, 0.0, 60000.0, 60000.0), {}, "top"});
    b.pours.push_back({"BOT", 1, make_rect_poly(0.0, 0.0, 60000.0, 60000.0), {}, "bot"});
    b.heat_sources.push_back({"U1", 0, {27500.0, 27500.0, 32500.0, 32500.0}, 1.0});

    const double area_m2 = 0.06 * 0.06;
    const double ha = b.materials.film_coeff_w_m2k * area_m2;
    const double r_spec = 1500e-6 / b.materials.fr4_k_through_w_mk + 35e-6 / b.materials.copper_k_w_mk;
    const double g_z = area_m2 / r_spec;
    const double expected_top_mean = (ha + g_z) / (ha * (ha + 2.0 * g_z));
    const double expected_bot_mean = g_z / (ha * (ha + 2.0 * g_z));

    for (double cell_um : {1000.0, 500.0}) {
        ThermalDcOptions opt;
        opt.cell_size_um = cell_um;
        opt.auto_coarsen = false;
        opt.max_pcg_iters = 5000;

        const auto jac = solve_thermal_steady(b, opt);
        REQUIRE(jac.ok);
        CHECK(jac.multigrid_levels == 0);
        CHECK(jac.pcg_rel_residual <= opt.pcg_rtol);
        CHECK(jac.energy_balance_rel_err < 1e-8);
        CHECK(jac.q_in_w == Approx(1.0));
        CHECK(jac.q_out_w == Approx(1.0));

        const std::size_t plane = static_cast<std::size_t>(jac.assumptions.nx) * jac.assumptions.ny;
        auto summarize = [&](const ThermalSolveResult& r) {
            double top_sum = 0.0, bot_sum = 0.0, top_peak = 0.0, bot_peak = 0.0;
            for (std::size_t p = 0; p < plane; ++p) {
                const double t0 = r.cell_temp_c[p];
                const double t1 = r.cell_temp_c[plane + p];
                top_sum += t0;
                bot_sum += t1;
                top_peak = std::max(top_peak, t0);
                bot_peak = std::max(bot_peak, t1);
            }
            return std::array<double, 4>{
                top_peak, top_sum / static_cast<double>(plane),
                bot_peak, bot_sum / static_cast<double>(plane)};
        };

        const auto jac_stats = summarize(jac);
        CHECK(jac_stats[1] == Approx(expected_top_mean).epsilon(1e-7));
        CHECK(jac_stats[3] == Approx(expected_bot_mean).epsilon(1e-7));
        CHECK(jac_stats[0] > 33.0);
        CHECK(jac_stats[2] > 17.5);

        for (bool aggregate : {false, true}) {
            ThermalDcOptions mg_opt = opt;
            mg_opt.geometric_multigrid = !aggregate;
            mg_opt.aggregation_multigrid = aggregate;
            const auto mg = solve_thermal_steady(b, mg_opt);
            CAPTURE(cell_um, aggregate, mg.error, mg.pcg_iters, mg.pcg_rel_residual,
                    mg.multigrid_levels, mg.energy_balance_rel_err);
            REQUIRE(mg.ok);
            CHECK(mg.multigrid_levels > 1);
            CHECK(mg.pcg_iters < jac.pcg_iters);
            CHECK(mg.pcg_rel_residual <= mg_opt.pcg_rtol);
            CHECK(mg.energy_balance_rel_err < 1e-8);
            CHECK(mg.q_out_w == Approx(1.0));
            REQUIRE(mg.cell_temp_c.size() == jac.cell_temp_c.size());
            double max_diff = 0.0;
            for (std::size_t i = 0; i < mg.cell_temp_c.size(); ++i) {
                max_diff = std::max(max_diff, std::abs(mg.cell_temp_c[i] - jac.cell_temp_c[i]));
            }
            CAPTURE(max_diff);
            CHECK(max_diff < 1e-6);
            const auto mg_stats = summarize(mg);
            CHECK(mg_stats[0] == Approx(jac_stats[0]).margin(1e-6));
            CHECK(mg_stats[1] == Approx(expected_top_mean).epsilon(1e-7));
            CHECK(mg_stats[2] == Approx(jac_stats[2]).margin(1e-6));
            CHECK(mg_stats[3] == Approx(expected_bot_mean).epsilon(1e-7));
            CHECK(mg.cell_temp_c == solve_thermal_steady(b, mg_opt).cell_temp_c);
        }
    }
}

TEST_CASE("Both multigrid methods match Jacobi on the isotropic thick disc", "[thermal_dc][item96][accuracy]") {
    constexpr int kDiscVerts = 256;
    std::vector<Vec2> outline;
    outline.reserve(kDiscVerts);
    for (int i = 0; i < kDiscVerts; ++i) {
        const double angle = 2.0 * kTestPi * i / kDiscVerts;
        outline.push_back({20000.0 * std::cos(angle), 20000.0 * std::sin(angle)});
    }
    const double half_eq_um = 0.5 * std::sqrt(kTestPi) * 1000.0;

    ThermalDcBoard b;
    b.domain_um = {-20000.0, -20000.0, 20000.0, 20000.0};
    b.stackup = ThermalDcStackup::make_uniform(2, 0.001, 1599.999);
    b.materials.copper_k_w_mk = 1.0;
    b.materials.fr4_k_inplane_w_mk = 1.0;
    b.materials.fr4_k_through_w_mk = 1.0;
    b.materials.film_coeff_top_w_m2k = 0.0;
    b.materials.film_coeff_bot_w_m2k = 10.0;
    b.materials.ambient_c = 0.0;
    b.thermal_outline_um = outline;
    b.heat_sources.push_back({"U1", 0, {-half_eq_um, -half_eq_um, half_eq_um, half_eq_um}, 1.0});

    const double r_spec = 1599.999e-6 / 1.0 + 0.001e-6 / 1.0;

    for (double cell_um : {1000.0, 500.0}) {
        ThermalDcOptions opt;
        opt.cell_size_um = cell_um;
        opt.auto_coarsen = false;
        opt.max_pcg_iters = 5000;

        const auto jac = solve_thermal_steady(b, opt);
        REQUIRE(jac.ok);
        CHECK(jac.multigrid_levels == 0);
        CHECK(jac.pcg_rel_residual <= opt.pcg_rtol);
        CHECK(jac.energy_balance_rel_err < 1e-8);
        CHECK(jac.q_in_w == Approx(1.0));
        CHECK(jac.q_out_w == Approx(1.0));
        CHECK(jac.q_conv_top_w == Approx(0.0).margin(1e-12));
        CHECK(jac.q_conv_bot_w == Approx(1.0));

        const std::size_t plane = static_cast<std::size_t>(jac.assumptions.nx) * jac.assumptions.ny;
        REQUIRE(jac.in_board.size() == plane);
        auto summarize = [&](const ThermalSolveResult& r) {
            double top_sum = 0.0, bot_sum = 0.0, top_peak = 0.0, bot_peak = 0.0;
            std::size_t active = 0;
            for (std::size_t p = 0; p < plane; ++p) {
                if (!r.in_board[p]) continue;
                const double t0 = r.cell_temp_c[p];
                const double t1 = r.cell_temp_c[plane + p];
                top_sum += t0;
                bot_sum += t1;
                top_peak = std::max(top_peak, t0);
                bot_peak = std::max(bot_peak, t1);
                ++active;
            }
            return std::array<double, 5>{
                top_peak, top_sum / static_cast<double>(active),
                bot_peak, bot_sum / static_cast<double>(active),
                static_cast<double>(active)};
        };

        const auto jac_stats = summarize(jac);
        const double active_area_m2 =
            jac_stats[4] * (jac.assumptions.dx_um * 1e-6) * (jac.assumptions.dy_um * 1e-6);
        const double expected_bot_mean = 1.0 / (10.0 * active_area_m2);
        const double expected_top_mean = expected_bot_mean + r_spec / active_area_m2;
        CHECK(jac_stats[1] == Approx(expected_top_mean).epsilon(1e-7));
        CHECK(jac_stats[3] == Approx(expected_bot_mean).epsilon(1e-7));
        CHECK(jac_stats[0] > 350.0);

        for (bool aggregate : {false, true}) {
            ThermalDcOptions mg_opt = opt;
            mg_opt.geometric_multigrid = !aggregate;
            mg_opt.aggregation_multigrid = aggregate;
            const auto mg = solve_thermal_steady(b, mg_opt);
            CAPTURE(cell_um, aggregate, mg.error, mg.pcg_iters, mg.pcg_rel_residual,
                    mg.multigrid_levels, mg.energy_balance_rel_err);
            REQUIRE(mg.ok);
            CHECK(mg.multigrid_levels > 1);
            CHECK(mg.pcg_iters < jac.pcg_iters);
            CHECK(mg.pcg_rel_residual <= mg_opt.pcg_rtol);
            CHECK(mg.energy_balance_rel_err < 1e-8);
            CHECK(mg.q_out_w == Approx(1.0));
            REQUIRE(mg.cell_temp_c.size() == jac.cell_temp_c.size());
            double max_diff = 0.0;
            for (std::size_t i = 0; i < mg.cell_temp_c.size(); ++i) {
                if (!mg.in_board[i % plane]) continue;
                max_diff = std::max(max_diff, std::abs(mg.cell_temp_c[i] - jac.cell_temp_c[i]));
            }
            CAPTURE(max_diff);
            CHECK(max_diff < 1e-6);
            const auto mg_stats = summarize(mg);
            CHECK(mg_stats[0] == Approx(jac_stats[0]).margin(1e-6));
            CHECK(mg_stats[1] == Approx(expected_top_mean).epsilon(1e-7));
            CHECK(mg_stats[2] == Approx(jac_stats[2]).margin(1e-6));
            CHECK(mg_stats[3] == Approx(expected_bot_mean).epsilon(1e-7));
            CHECK(mg.cell_temp_c == solve_thermal_steady(b, mg_opt).cell_temp_c);
        }
    }
}

TEST_CASE("Local heat sources on complex boards agree across preconditioners",
          "[thermal_dc][accuracy][item96]") {
    ThermalDcBoard board;
    Box patch;
    // Rows: coarse, full fine, local fine. Columns: Jacobi, geometric, aggregation.
    using Hashes = std::array<std::uint64_t, 3>;
    std::array<Hashes, 3> hashes{};
    SECTION("Three copper layers, two slots and three sources") {
        board.domain_um = {0, 0, 36000, 20000};
        board.stackup = ThermalDcStackup::make_uniform(3, 35, 750);
        board.thermal_outline_um = make_rect_poly(0, 0, 36000, 20000);
        board.thermal_cutouts_um = {make_rect_poly(15000, 3000, 17000, 11000),
                                    make_rect_poly(21000, 9000, 23000, 17000)};
        board.pours.push_back({"VIN", 0, make_rect_poly(9000, 2000, 20000, 18000), {}, "supply"});
        board.pours.push_back({"GND", 1, board.thermal_outline_um, {}, "plane"});
        board.pours.push_back({"OUT", 2, make_rect_poly(18000, 1000, 28000, 19000), {}, "load"});
        board.vias.push_back({"GND", {18000, 10000}, 300, 600, 0, 2, 25, "V1"});
        board.heat_sources = {{"Q1", 0, {11500, 4300, 13200, 5700}, 0.18},
                              {"U1", 0, {17700, 13400, 19300, 14900}, 0.09},
                              {"Q2", 2, {24200, 9400, 25800, 10600}, 0.15}};
        patch = {6000, 0, 30000, 20000};
        hashes = {{
            {0x84f3caad3d80842eULL, 0x8bb8da027e0c70d5ULL, 0xe661a3de550fefcbULL},
            {0x73524ef27e823a6bULL, 0x26adb9a21edb591eULL, 0x73b36d9d59ad8f3bULL},
            {0xd75a123df78c7f10ULL, 0xcfef5db15e5920d4ULL, 0x0e1d308a1c25a8f5ULL},
        }};
    }
    SECTION("H-bridge and three-phase driver") {
        const auto file = std::filesystem::path(KR_SOURCE_DIR) / "bench/region_labels/motor_hbridge.kicad_pcb";
        const auto pcb = read_kicad_pcb_file(file.string());
        const auto layout = extract_placement_board(pcb);
        board = ThermalDcBoard::from_kicad_pcb(pcb);
        REQUIRE(board.stackup.num_layers() == 2);
        REQUIRE_FALSE(board.pads.empty());
        REQUIRE(layout.outlines.size() == 1);
        board.domain_um = layout.outline_bbox();
        board.thermal_outline_um = layout.outlines.front();
        REQUIRE(layout.cutouts.size() == 1);
        const auto& hole = layout.cutouts.front();
        REQUIRE(hole.kind == Shape::Kind::Circle);
        auto& rim = board.thermal_cutouts_um.emplace_back();
        for (int i = 0; i < 64; ++i) {
            const double angle = 2 * kTestPi * i / 64;
            rim.push_back({hole.a.x + hole.r * std::cos(angle), hole.a.y + hole.r * std::sin(angle)});
        }
        // The fixture specifies no losses. Apply known loads at the two driver positions.
        for (auto ref : {"U2", "U3"}) {
            const auto* part = layout.find_part(ref);
            REQUIRE(part);
            const Box die{part->x_um - 800, part->y_um - 800, part->x_um + 800, part->y_um + 800};
            board.heat_sources.push_back({ref, 0, die, 0.04});
        }
        patch = {24000, 0, 50000, 45000};
        hashes = {{
            {0x721fbcfb23fe8089ULL, 0x0f9d654d12526c10ULL, 0x7922dbf4210c4eb1ULL},
            {0x7a9bad362d09e590ULL, 0x6267dd52f40104b3ULL, 0x04616d9630282bbfULL},
            {0xb27febcffb50a9c5ULL, 0x7008ef5ad3642f19ULL, 0x7e971068405f2505ULL},
        }};
    }

    double watts = 0;
    for (const auto& source : board.heat_sources) watts += source.power_w;
    auto compare = [&](double pitch, const Hashes& expected) {
        ThermalDcOptions opt;
        opt.cell_size_um = pitch;
        opt.pcg_rtol = 1e-11;
        ThermalSolveResult reference;
        for (int method = 0; method < 3; ++method) {
            opt.geometric_multigrid = method == 1;
            opt.aggregation_multigrid = method == 2;
            auto field = solve_thermal_steady(board, opt);
            CAPTURE(pitch, method, field.error, field.pcg_iters, field.pcg_rel_residual,
                    field.energy_balance_rel_err, field.q_dirichlet_w);
            REQUIRE(field.ok);
            CHECK(field.pcg_rel_residual <= opt.pcg_rtol);
            CHECK(field.q_in_w == Approx(watts));
            CHECK(field.q_out_w == Approx(watts).epsilon(1e-8));
            CHECK(field.energy_balance_rel_err < 1e-8);
            CHECK(field.assumptions.dx_um == pitch);
            CHECK(field.assumptions.dy_um == pitch);
            const auto hash = field_hash(field.cell_temp_c);
            CAPTURE(hash);
            CHECK(hash == expected[method]);

            // Sum both surface losses independently. The fixed columns
            // exchange heat through the boundary instead of the film.
            double loss = field.q_dirichlet_w;
            const auto& grid = field.assumptions;
            const int margin = board.fixed_temps.empty() ? 0 : 1;
            for (int y = 0; y < grid.ny; ++y) {
                for (int x = margin; x < grid.nx - margin; ++x) {
                    const double rise = field.temp_at(0, x, y) + field.temp_at(grid.num_layers - 1, x, y)
                                      - 2 * board.materials.ambient_c;
                    loss += rise * board.materials.film_coeff_w_m2k * pitch * pitch * 1e-12;
                }
            }
            CHECK(loss == Approx(watts).epsilon(1e-8));
            if (method == 0) {
                REQUIRE(field.multigrid_levels == 0);
                reference = std::move(field);
                continue;
            }
            CHECK(field.multigrid_levels > 1);
            CHECK(field.pcg_iters < reference.pcg_iters);
            REQUIRE(field.cell_temp_c.size() == reference.cell_temp_c.size());
            double error = 0;
            for (std::size_t i = 0; i < field.cell_temp_c.size(); ++i) {
                error = std::max(error, std::abs(field.cell_temp_c[i] - reference.cell_temp_c[i]));
            }
            CAPTURE(error);
            CHECK(error < 1e-6);
        }
        return reference;
    };

    constexpr double fine_pitch = 500;
    const auto coarse = compare(1000, hashes[0]);
    const auto fine = compare(fine_pitch, hashes[1]);
    REQUIRE(std::count(fine.in_board.begin(), fine.in_board.end(), 0) > 0);
    // Retain the insulated top and bottom edges. Interpolate the coarse
    // temperature at each new side boundary cell on each layer.
    board.domain_um = patch;
    for (int layer = 0; layer < board.stackup.num_layers(); ++layer) {
        for (double x : {patch.x0 + fine_pitch / 2, patch.x1 - fine_pitch / 2}) {
            for (double y = patch.y0 + fine_pitch / 2; y < patch.y1; y += fine_pitch) {
                const double t = coarse.sample_temp_c(layer, {x, y});
                board.fixed_temps.push_back({layer, {x, y, x, y}, t});
            }
        }
    }
    const auto local = compare(fine_pitch, hashes[2]);
    CHECK(local.cell_temp_c.size() + coarse.cell_temp_c.size() < fine.cell_temp_c.size());
    CHECK(std::abs(local.q_dirichlet_w) > 0);
    double coarse_error = std::abs(coarse.max_temp_c - fine.max_temp_c);
    double local_error = std::abs(local.max_temp_c - fine.max_temp_c);
    for (const auto& source : board.heat_sources) {
        const auto& box = source.footprint_um;
        const Vec2 center{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
        const double probe = fine.sample_temp_c(source.layer, center);
        coarse_error = std::max(coarse_error, std::abs(coarse.sample_temp_c(source.layer, center) - probe));
        local_error = std::max(local_error, std::abs(local.sample_temp_c(source.layer, center) - probe));
    }
    CAPTURE(coarse_error, local_error);
    CHECK(local_error < coarse_error);
    CHECK(local_error < 0.01);
}
