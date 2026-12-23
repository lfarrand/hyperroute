// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "kr/thermal_contacts.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/thermal_placement.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

bool has_diag(const ThermalContactsReport& rep, ThermalContactDiagCode code) {
    for (const auto& d : rep.diagnostics) {
        if (d.code == code) return true;
    }
    return false;
}

// Build a clean 2-layer board with one or two TO-220 power packages on F.Cu.
// Package tab footprint: 10 mm x 10 mm = 100 mm^2; R_jc = 1.4 K/W, R_jb = 20.0 K/W.
ThermalDcBoard make_to220_board(double q1_w, double q2_w, double film_w_m2k) {
    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, 60000.0, 40000.0};
    b.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    b.materials.film_coeff_w_m2k = film_w_m2k;
    b.materials.ambient_c = 25.0;

    auto add_to220 = [&](const char* ref, double x0, double power_w) {
        const Box fp{x0, 15000.0, x0 + 10000.0, 25000.0};
        CopperPad pad;
        pad.net = "GND";
        pad.ref = ref;
        pad.pin = "TAB";
        pad.layer = 0;
        pad.exposed = true;
        pad.center_um = {x0 + 5000.0, 20000.0};
        pad.shape_um = Shape::rect(x0 + 2000.0, 17000.0, x0 + 8000.0, 23000.0);
        b.pads.push_back(pad);

        PartHeatSource hs;
        hs.ref = ref;
        hs.layer = 0;
        hs.footprint_um = fp;
        hs.power_w = power_w;
        hs.package.theta_jb_c_per_w = 20.0;
        hs.package.theta_jc_c_per_w = 1.4;
        hs.package.t_j_max_c = 175.0;
        b.heat_sources.push_back(hs);
    };

    add_to220("Q1", 10000.0, q1_w);
    if (q2_w >= 0.0) {
        add_to220("Q2", 40000.0, q2_w);
    }
    return b;
}

ThermalDcBoard make_uniform_plate(double power_w, double film_w_m2k) {
    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, 40000.0, 40000.0};
    b.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    b.materials.film_coeff_w_m2k = film_w_m2k;
    b.materials.ambient_c = 25.0;
    b.heat_sources.push_back({"U1", 0, b.domain_um, power_w});
    return b;
}

}  // namespace

TEST_CASE("ThermalContacts: series resistance chain matches exact analytical heat balance",
          "[thermal_contacts][item169]") {
    // Adiabatic board (film = 0) so 100% of Q1 power must traverse R_jc -> R_if -> R_sa.
    ThermalDcBoard board = make_to220_board(4.0, -1.0, 0.0);

    ThermalContactsConfig cfg;
    ThermalSinkSpec sink;
    sink.id = "HS_SERIES";
    sink.r_sa_k_per_w = 4.0;
    sink.enclosure_c = 40.0;
    cfg.sinks.push_back(sink);

    ThermalContactSpec c;
    c.id = "C_Q1";
    c.sink_id = "HS_SERIES";
    c.target = ThermalContactTarget::CaseTop;
    c.part_ref = "Q1";
    c.overlap_area_mm2 = 100.0;
    // Sil-Pad 900S: t = 0.229 mm, k = 1.6 W/(m*K), A = 100 mm^2 -> R_tim = 1.43125 K/W.
    c.tim_thickness_mm = 0.229;
    c.tim_k_w_per_mk = 1.6;
    c.tim_area_mm2 = 100.0;
    c.interface_r_k_per_w = 0.25;  // Additional dry mounting contact resistance in series.
    c.confirmed = true;
    cfg.contacts.push_back(c);

    ThermalDcOptions opt;
    opt.cell_size_um = 5000.0;
    opt.thermal_contacts = cfg;

    const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
    REQUIRE(rep.ok);
    REQUIRE(rep.contacts_report.has_value());
    const auto& cr = *rep.contacts_report;
    REQUIRE(cr.ok);
    REQUIRE(cr.sinks.size() == 1);
    REQUIRE(cr.contacts.size() == 1);
    CHECK(cr.diagnostics.empty());

    const double q = 4.0;
    const double r_tim = (1000.0 * 0.229) / (1.6 * 100.0);
    const double r_if = 0.25 + r_tim;
    const double r_sa = 4.0;
    const double r_jc = 1.4;
    const double t_ref = 40.0;
    const double t_sink_exact = t_ref + q * r_sa;
    const double t_case_exact = t_sink_exact + q * r_if;
    const double t_j_exact = t_case_exact + q * r_jc;

    CHECK(cr.sinks[0].ref_temp_c == Approx(40.0).epsilon(1e-12));
    CHECK(cr.sinks[0].ref_temp_source == "enclosure");
    CHECK(cr.sinks[0].node_temp_c == Approx(t_sink_exact).epsilon(1e-6));
    CHECK(cr.sinks[0].node_temp_k == Approx(t_sink_exact + 273.15).epsilon(1e-6));
    CHECK(cr.sinks[0].total_heat_in_w == Approx(q).epsilon(1e-6));
    CHECK(cr.sinks[0].total_heat_out_w == Approx(q).epsilon(1e-6));
    CHECK(std::abs(cr.sinks[0].energy_residual_w) < 1e-8);

    CHECK(cr.contacts[0].active);
    CHECK(cr.contacts[0].interface_r_k_per_w == Approx(r_if).epsilon(1e-12));
    CHECK(cr.contacts[0].heat_flow_w == Approx(q).epsilon(1e-6));
    CHECK(cr.contacts[0].contact_temp_c == Approx(t_case_exact).epsilon(1e-6));
    CHECK(cr.contacts[0].sink_temp_c == Approx(t_sink_exact).epsilon(1e-6));

    REQUIRE(rep.parts.size() == 1);
    REQUIRE(rep.parts[0].package.case_rise_c.has_value());
    REQUIRE(rep.parts[0].package.junction_rise_c.has_value());
    CHECK(25.0 + *rep.parts[0].package.case_rise_c == Approx(t_case_exact).epsilon(1e-6));
    CHECK(25.0 + *rep.parts[0].package.junction_rise_c == Approx(t_j_exact).epsilon(1e-6));
    CHECK(rep.parts[0].package.to_air_w == Approx(0.0).margin(1e-12));
    CHECK(rep.energy_balance_rel_err < 1e-8);
    CHECK(std::abs(cr.energy_balance_residual_w) < 1e-8);
    // Baseline without sink is unavailable on an adiabatic board.
    CHECK_FALSE(cr.baseline_without_sink_available);
    CHECK_FALSE(cr.baseline_without_sink_note.empty());
}

TEST_CASE("ThermalContacts: a loose curve tolerance preserves the heat balance",
          "[thermal_contacts][item169]") {
    const auto board = make_to220_board(3.0, 5.0, 10.0);
    ThermalDcOptions opt;
    opt.cell_size_um = 5000.0;
    opt.pcg_rtol = 1e-12;
    opt.thermal_contacts = make_documented_dual_to220_sink_config(true);
    auto& cfg = *opt.thermal_contacts;
    cfg.compare_without_sink = false;
    cfg.curve_rel_tol = 1e-2;
    // The film removes some heat. The first resistance change is less than 1%.
    cfg.sinks[0].r_sa_curve = {{1.0, 4.03}, {8.0, 4.0}};

    const auto res = solve_thermal_steady(board, opt);
    REQUIRE(res.ok);
    REQUIRE(res.contacts_report);
    const auto& cr = *res.contacts_report;
    CHECK_FALSE(cr.baseline_without_sink_available);
    CHECK(cr.baseline_without_sink_note.empty());
    REQUIRE(cr.sink_curve_rounds == 1);
    REQUIRE(cr.sinks.size() == 1);
    const auto& sres = cr.sinks[0];
    CHECK(sres.total_heat_in_w < 8.0);
    CHECK(sres.effective_r_sa_k_per_w == 4.0);
    CHECK(std::abs(sres.energy_residual_w) < 1e-9);
    CHECK(res.energy_balance_rel_err < 1e-9);
}

TEST_CASE("ThermalContacts: the steady solve compares temperatures with and without the sink",
          "[thermal_contacts][item169]") {
    auto board = make_to220_board(3.0, 5.0, 10.0);
    // The sensor footprint is outside the grid. Use the temperature at the board edge.
    board.heat_sources.push_back({"S1", 0, {60000.0, 20000.0, 65000.0, 25000.0}, 0.0});
    ThermalDcOptions opt;
    opt.cell_size_um = 5000.0;
    // Add the same heat to each cell in both solves.
    const std::vector<double> extra(12 * 8 * 2, 0.01);
    const auto base = solve_thermal_steady(board, opt, &extra);
    REQUIRE(base.ok);

    opt.thermal_contacts = make_documented_dual_to220_sink_config(true);
    opt.thermal_contacts->compare_without_sink = true;
    const auto res = solve_thermal_steady(board, opt, &extra);
    REQUIRE(res.ok);
    REQUIRE(res.contacts_report);
    const auto& cr = *res.contacts_report;
    REQUIRE(cr.baseline_without_sink_available);
    CHECK(cr.baseline_without_sink_note.empty());
    CHECK(cr.board_max_rise_without_sink_c > 0.0);
    CHECK(cr.board_max_rise_without_sink_c == base.max_rise_c);
    CHECK(cr.board_max_rise_delta_c == res.max_rise_c - base.max_rise_c);
    CHECK(cr.board_max_rise_delta_c < 0.0);
    REQUIRE(cr.part_comparisons.size() == board.heat_sources.size());
    const auto& sensor = cr.part_comparisons.back();
    CHECK(sensor.board_rise_with_sink_c == res.temp_at(0, 11, 4) - board.materials.ambient_c);
    CHECK(sensor.board_rise_without_sink_c == base.temp_at(0, 11, 4) - board.materials.ambient_c);
    for (std::size_t i = 0; i < cr.part_comparisons.size(); ++i) {
        const auto& pc = cr.part_comparisons[i];
        CHECK(pc.ref == board.heat_sources[i].ref);
        CHECK(pc.board_rise_delta_c < 0.0);
        CHECK(pc.junction_rise_with_sink_c == res.packages[i].junction_rise_c);
        CHECK(pc.junction_rise_without_sink_c == base.packages[i].junction_rise_c);
        CHECK(pc.case_rise_with_sink_c == res.packages[i].case_rise_c);
        CHECK(pc.case_rise_without_sink_c == base.packages[i].case_rise_c);
    }
}

TEST_CASE("ThermalContacts: the steady solve explains why an adiabatic board has no baseline",
          "[thermal_contacts][item169]") {
    const auto board = make_to220_board(3.0, 5.0, 0.0);
    ThermalDcOptions opt;
    opt.cell_size_um = 5000.0;
    opt.thermal_contacts = make_documented_dual_to220_sink_config(true);
    opt.thermal_contacts->compare_without_sink = true;
    const auto res = solve_thermal_steady(board, opt);
    REQUIRE(res.ok);
    REQUIRE(res.contacts_report);
    CHECK_FALSE(res.contacts_report->baseline_without_sink_available);
    CHECK_THAT(res.contacts_report->baseline_without_sink_note, ContainsSubstring("zero outer film"));
    CHECK(res.contacts_report->part_comparisons.empty());
}

TEST_CASE("ThermalContacts: two sources sharing one nonlinear curve-rated sink match closed-form heat balance",
          "[thermal_contacts][item169]") {
    // 1. Exact analytical closed-form verification on an adiabatic board split into
    //    two thermally isolated halves by a center cutout so zero heat crosses FR-4
    //    between Q1 (3 W) and Q2 (5 W), isolating the shared nonlinear sink network.
    ThermalDcBoard adiabatic = make_to220_board(3.0, 5.0, 0.0);
    adiabatic.thermal_outline_um = {
        {0.0, 0.0}, {60000.0, 0.0}, {60000.0, 40000.0}, {0.0, 40000.0}};
    adiabatic.thermal_cutouts_um.push_back(
        {{26000.0, -1000.0}, {34000.0, -1000.0}, {34000.0, 41000.0}, {26000.0, 41000.0}});
    ThermalDcOptions opt;
    opt.cell_size_um = 5000.0;
    opt.thermal_contacts = make_documented_dual_to220_sink_config(true);

    const ThermalSolveResult res_ad = solve_thermal_steady(adiabatic, opt);
    REQUIRE(res_ad.ok);
    REQUIRE(res_ad.contacts_report.has_value());
    const auto& cr_ad = *res_ad.contacts_report;
    REQUIRE(cr_ad.sinks.size() == 1);
    REQUIRE(cr_ad.contacts.size() == 2);

    // At Q_total = 8.0 W on [(1, 5.2), (5, 4.4), (10, 3.8), (20, 3.2)]:
    // R_sa(8.0) = 4.4 + (3.0 / 5.0) * (3.8 - 4.4) = 4.04 K/W.
    const double q1 = 3.0;
    const double q2 = 5.0;
    const double q_tot = q1 + q2;
    const double r_sa_exact = 4.04;
    const double r_if_exact = (1000.0 * 0.229) / (1.6 * 100.0);
    const double t_sink_exact = 25.0 + q_tot * r_sa_exact;
    const double t_j1_exact = t_sink_exact + q1 * (r_if_exact + 1.4);
    const double t_j2_exact = t_sink_exact + q2 * (r_if_exact + 1.4);

    CHECK(cr_ad.sinks[0].effective_r_sa_k_per_w == Approx(r_sa_exact).epsilon(1e-8));
    CHECK(cr_ad.sinks[0].node_temp_c == Approx(t_sink_exact).epsilon(1e-6));
    CHECK(cr_ad.contacts[0].heat_flow_w == Approx(q1).epsilon(1e-6));
    CHECK(cr_ad.contacts[1].heat_flow_w == Approx(q2).epsilon(1e-6));
    CHECK(cr_ad.contacts[0].heat_flow_w + cr_ad.contacts[1].heat_flow_w ==
          Approx(cr_ad.sinks[0].total_heat_out_w).epsilon(1e-8));
    CHECK(25.0 + *res_ad.packages[0].junction_rise_c == Approx(t_j1_exact).epsilon(1e-6));
    CHECK(25.0 + *res_ad.packages[1].junction_rise_c == Approx(t_j2_exact).epsilon(1e-6));
    CHECK_FALSE(cr_ad.sinks[0].extrapolated_low);
    CHECK_FALSE(cr_ad.sinks[0].extrapolated_high);
    CHECK_FALSE(has_diag(cr_ad, ThermalContactDiagCode::CurveExtrapolated));

    // Also verify continuous adiabatic substrate where lateral FR-4 conduction shifts
    // a small fraction of Q2 heat through Q1 while total heat into the sink stays 8.0 W.
    ThermalDcBoard coupled_ad = make_to220_board(3.0, 5.0, 0.0);
    const ThermalSolveResult res_coupled_ad = solve_thermal_steady(coupled_ad, opt);
    REQUIRE(res_coupled_ad.ok);
    const auto& cr_cad = *res_coupled_ad.contacts_report;
    CHECK(cr_cad.contacts[0].heat_flow_w + cr_cad.contacts[1].heat_flow_w == Approx(8.0).epsilon(1e-7));
    CHECK(cr_cad.sinks[0].total_heat_out_w == Approx(8.0).epsilon(1e-7));
    CHECK(res_coupled_ad.packages[0].to_board_w + res_coupled_ad.packages[1].to_board_w ==
          Approx(0.0).margin(1e-7));

    // 2. Documented assembly fixture on a convecting board with Item 153 surface loss
    //    comparing simulated temperature rises with and without the heatsink.
    ThermalDcBoard live = make_to220_board(3.0, 5.0, 10.0);
    ThermalDcOptions opt_live = opt;
    opt_live.surface_loss = NaturalSurfaceLoss{BoardOrientation::Vertical, 0.9, 0.0};

    const ThermalDcReport rep = solve_coupled_thermal_dc(live, opt_live);
    REQUIRE(rep.ok);
    REQUIRE(rep.contacts_report.has_value());
    const auto& cr = *rep.contacts_report;
    REQUIRE(cr.baseline_without_sink_available);
    REQUIRE(cr.part_comparisons.size() == 2);

    // Total contact heat matches sink heat out and global heat balance closes.
    CHECK(cr.contacts[0].heat_flow_w > 0.0);
    CHECK(cr.contacts[1].heat_flow_w > 0.0);
    CHECK(cr.contacts[0].heat_flow_w + cr.contacts[1].heat_flow_w ==
          Approx(cr.sinks[0].total_heat_out_w).epsilon(1e-7));
    CHECK(rep.energy_balance_rel_err < 1e-7);

    // Heatsink substantially lowers board, case, and junction simulated rises.
    CHECK(cr.board_max_rise_with_sink_c < cr.board_max_rise_without_sink_c);
    CHECK(cr.board_max_rise_delta_c < -10.0);
    for (const auto& pc : cr.part_comparisons) {
        REQUIRE(pc.junction_rise_with_sink_c.has_value());
        REQUIRE(pc.junction_rise_without_sink_c.has_value());
        CHECK(*pc.junction_rise_with_sink_c < *pc.junction_rise_without_sink_c);
        REQUIRE(pc.case_rise_with_sink_c.has_value());
        REQUIRE(pc.case_rise_without_sink_c.has_value());
        CHECK(*pc.case_rise_with_sink_c < *pc.case_rise_without_sink_c);
    }

    // Verify deterministic JSON contains all mandatory fields and Decision 39 disclaimer.
    const std::string json = rep.to_json();
    CHECK_THAT(json, ContainsSubstring("\"thermal_contacts\""));
    CHECK_THAT(json, ContainsSubstring("\"q_sink_w\""));
    CHECK_THAT(json, ContainsSubstring(kThermalDcDisclaimer));
    CHECK_THAT(json, ContainsSubstring("\"baseline_without_sink_available\": true"));
    CHECK_THAT(json, ContainsSubstring("Sil-Pad 900S"));
    CHECK_THAT(json, ContainsSubstring("529802B02500G"));
}

TEST_CASE("ThermalContacts: partial coverage masks convection and radiation once on cases and board faces",
          "[thermal_contacts][item169]") {
    // Part A: CaseTop partial (50%) vs full (100%) coverage masking under Item 153 surface loss.
    {
        ThermalDcBoard b = make_to220_board(3.0, -1.0, 10.0);
        ThermalContactsConfig cfg;
        ThermalSinkSpec s;
        s.id = "HS_PARTIAL";
        s.r_sa_k_per_w = 5.0;
        cfg.sinks.push_back(s);

        ThermalContactSpec c;
        c.id = "C_HALF";
        c.sink_id = "HS_PARTIAL";
        c.target = ThermalContactTarget::CaseTop;
        c.part_ref = "Q1";
        c.overlap_area_mm2 = 50.0;  // Half of 100 mm^2 case area.
        c.interface_r_k_per_w = 2.0;
        c.confirmed = true;
        cfg.contacts.push_back(c);

        ThermalDcOptions opt;
        opt.cell_size_um = 5000.0;
        opt.surface_loss = NaturalSurfaceLoss{BoardOrientation::TopUp, 0.9, 0.0};
        opt.thermal_contacts = cfg;

        const ThermalSolveResult half_res = solve_thermal_steady(b, opt);
        REQUIRE(half_res.ok);
        REQUIRE(half_res.contacts_report.has_value());
        CHECK(has_diag(*half_res.contacts_report, ThermalContactDiagCode::PartialOverlap));
        CHECK(half_res.contacts_report->contacts[0].covered_fraction == Approx(0.5).epsilon(1e-9));
        const double h_top = half_res.assumptions.surface_loss->top.total_w_m2k();
        const double expected_air_w = 0.5 * h_top * 100e-6 * (*half_res.packages[0].case_rise_c);
        CHECK(half_res.packages[0].to_air_w == Approx(expected_air_w).epsilon(1e-7));
        CHECK(half_res.energy_balance_rel_err < 1e-8);

        // Full 100% coverage zeroes case free convection + radiation completely.
        opt.thermal_contacts->contacts[0].overlap_area_mm2 = 100.0;
        const ThermalSolveResult full_res = solve_thermal_steady(b, opt);
        REQUIRE(full_res.ok);
        CHECK(full_res.packages[0].to_air_w == Approx(0.0).margin(1e-12));
        CHECK_FALSE(has_diag(*full_res.contacts_report, ThermalContactDiagCode::PartialOverlap));
    }

    // Part B: BoardRegion partial coverage (50% of top face covered by a chassis contact)
    // masks convection + radiation only on the covered half and counts loss once.
    {
        ThermalDcBoard plate = make_uniform_plate(2.0, 10.0);
        // Cover left half (x in [0, 20000] um -> 800 mm^2 out of 1600 mm^2 total top area).
        const Box left_half{0.0, 0.0, 20000.0, 40000.0};

        ThermalContactsConfig cfg = make_documented_chassis_contact_config(left_half, 0, true);
        // Use a high interface resistance so board temperature stays well above ambient for clean check.
        cfg.sinks[0].enclosure_c = 25.0;
        cfg.sinks[0].r_sa_k_per_w = 5.0;
        cfg.contacts[0].tim_thickness_mm.reset();
        cfg.contacts[0].tim_k_w_per_mk.reset();
        cfg.contacts[0].tim_area_mm2.reset();
        cfg.contacts[0].interface_r_k_per_w = 5.0;
        cfg.contacts[0].overlap_area_mm2 = 800.0;

        ThermalDcOptions opt;
        opt.cell_size_um = 10000.0;
        opt.surface_loss = NaturalSurfaceLoss{BoardOrientation::TopUp, 0.9, 0.0};
        opt.thermal_contacts = cfg;

        const ThermalDcReport rep = solve_coupled_thermal_dc(plate, opt);
        REQUIRE(rep.ok);
        REQUIRE(rep.contacts_report.has_value());
        CHECK(has_diag(*rep.contacts_report, ThermalContactDiagCode::LumpedChassisLimit));
        CHECK(rep.energy_balance_rel_err < 1e-8);

        // Compute exact top-face exposed loss manually over the uncovered right half (ix = 2, 3).
        const double h_top = rep.assumptions.surface_loss->top.total_w_m2k();
        const double a_cell = 0.01 * 0.01;  // 10 mm x 10 mm
        double manual_exposed_top_w = 0.0;
        for (int iy = 0; iy < 4; ++iy) {
            for (int ix = 2; ix < 4; ++ix) {
                manual_exposed_top_w += h_top * a_cell * (rep.thermal_result.temp_at(0, ix, iy) - 25.0);
            }
        }
        const double reported_top_w =
            rep.thermal_result.q_conv_top_w + rep.thermal_result.q_rad_top_w;
        CHECK(reported_top_w == Approx(manual_exposed_top_w).epsilon(1e-7));
        CHECK(rep.thermal_result.q_sink_w ==
              Approx(rep.contacts_report->contacts[0].heat_flow_w).epsilon(1e-7));

        // Bottom-face documented chassis contact fixture at 40 C enclosure temperature.
        ThermalContactsConfig bot_cfg = make_documented_chassis_contact_config(left_half, 1, true);
        ThermalDcOptions bot_opt;
        bot_opt.cell_size_um = 10000.0;
        bot_opt.thermal_contacts = bot_cfg;
        const ThermalDcReport bot_rep = solve_coupled_thermal_dc(plate, bot_opt);
        REQUIRE(bot_rep.ok);
        REQUIRE(bot_rep.contacts_report.has_value());
        CHECK(bot_rep.contacts_report->sinks[0].ref_temp_c == Approx(40.0));
        CHECK(bot_rep.energy_balance_rel_err < 1e-8);
    }
}

TEST_CASE("ThermalContacts: unconfirmed, gapped, blocked, and zero-overlap contacts earn zero cooling credit",
          "[thermal_contacts][item169]") {
    ThermalDcBoard board = make_to220_board(3.0, 2.0, 10.0);
    ThermalDcOptions base_opt;
    base_opt.cell_size_um = 5000.0;
    const ThermalDcReport baseline = solve_coupled_thermal_dc(board, base_opt);
    REQUIRE(baseline.ok);

    // 1. confirmed = false earns zero cooling credit.
    {
        ThermalDcOptions opt = base_opt;
        opt.thermal_contacts = make_documented_dual_to220_sink_config(false);
        const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
        REQUIRE(rep.ok);
        REQUIRE(rep.contacts_report.has_value());
        const auto& cr = *rep.contacts_report;
        CHECK(has_diag(cr, ThermalContactDiagCode::Unconfirmed));
        CHECK(cr.total_contact_heat_w == Approx(0.0).margin(1e-12));
        CHECK(cr.total_sink_heat_out_w == Approx(0.0).margin(1e-12));
        CHECK(cr.board_max_rise_delta_c == Approx(0.0).margin(1e-10));
        CHECK(rep.max_rise_c == Approx(baseline.max_rise_c).margin(1e-10));
        CHECK(*rep.parts[0].package.junction_rise_c ==
              Approx(*baseline.parts[0].package.junction_rise_c).margin(1e-10));
    }

    // 2. Unfilled air gap (gap_mm > 0 without gap_filled_by_tim) earns zero cooling credit.
    {
        ThermalDcOptions opt = base_opt;
        auto cfg = make_documented_dual_to220_sink_config(true);
        cfg.contacts[0].gap_mm = 0.5;
        cfg.contacts[0].gap_filled_by_tim = false;
        cfg.contacts[1].blocked = true;
        opt.thermal_contacts = cfg;
        const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
        REQUIRE(rep.ok);
        REQUIRE(rep.contacts_report.has_value());
        CHECK(has_diag(*rep.contacts_report, ThermalContactDiagCode::GapBlocked));
        CHECK(rep.contacts_report->total_contact_heat_w == Approx(0.0).margin(1e-12));
        CHECK(rep.max_rise_c == Approx(baseline.max_rise_c).margin(1e-10));
    }

    // 3. Undersized TIM (tim_thickness_mm < gap_mm even with gap_filled_by_tim = true) is still blocked.
    {
        ThermalDcOptions opt = base_opt;
        auto cfg = make_documented_dual_to220_sink_config(true);
        cfg.contacts.resize(1);
        cfg.contacts[0].gap_mm = 0.5;
        cfg.contacts[0].gap_filled_by_tim = true;
        cfg.contacts[0].tim_thickness_mm = 0.229;  // Too thin to bridge 0.5 mm gap.
        opt.thermal_contacts = cfg;
        const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
        REQUIRE(rep.ok);
        CHECK(has_diag(*rep.contacts_report, ThermalContactDiagCode::GapBlocked));
        CHECK(rep.contacts_report->total_contact_heat_w == Approx(0.0).margin(1e-12));

        // Thick TIM (1.0 mm >= 0.5 mm gap) bridges the gap and cools Q1.
        opt.thermal_contacts->contacts[0].tim_thickness_mm = 1.0;
        const ThermalDcReport filled = solve_coupled_thermal_dc(board, opt);
        REQUIRE(filled.ok);
        CHECK_FALSE(has_diag(*filled.contacts_report, ThermalContactDiagCode::GapBlocked));
        CHECK(filled.contacts_report->contacts[0].active);
        CHECK(filled.contacts_report->contacts[0].heat_flow_w > 0.5);
    }

    // 4. Zero declared overlap earns zero cooling credit.
    {
        ThermalDcOptions opt = base_opt;
        auto cfg = make_documented_dual_to220_sink_config(true);
        cfg.contacts.resize(1);
        cfg.contacts[0].overlap_area_mm2 = 0.0;
        opt.thermal_contacts = cfg;
        const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
        REQUIRE(rep.ok);
        CHECK(has_diag(*rep.contacts_report, ThermalContactDiagCode::ZeroOverlap));
        CHECK(rep.contacts_report->total_contact_heat_w == Approx(0.0).margin(1e-12));
        CHECK(rep.max_rise_c == Approx(baseline.max_rise_c).margin(1e-10));
    }

    // 5. Uncertain geometry flags (oversized overlap, explicit flag, out-of-board region).
    {
        ThermalDcOptions opt = base_opt;
        auto cfg = make_documented_dual_to220_sink_config(true);
        cfg.contacts.resize(1);
        cfg.contacts[0].overlap_area_mm2 = 150.0;  // Exceeds 100 mm^2 case area.
        cfg.contacts[0].uncertain_geometry = true;
        // Also add a BoardRegion contact outside the board domain.
        ThermalContactSpec out_of_board;
        out_of_board.id = "OFF_BOARD";
        out_of_board.sink_id = "HS1";
        out_of_board.target = ThermalContactTarget::BoardRegion;
        out_of_board.layer = 0;
        out_of_board.region_um = {90000.0, 90000.0, 100000.0, 100000.0};
        out_of_board.interface_r_k_per_w = 2.0;
        out_of_board.confirmed = true;
        cfg.contacts.push_back(out_of_board);
        opt.thermal_contacts = cfg;

        const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
        REQUIRE(rep.ok);
        CHECK(has_diag(*rep.contacts_report, ThermalContactDiagCode::UncertainGeometry));
        CHECK(has_diag(*rep.contacts_report, ThermalContactDiagCode::ZeroOverlap));
        CHECK_FALSE(rep.contacts_report->contacts[1].active);
        CHECK(rep.contacts_report->contacts[1].heat_flow_w == 0.0);
    }
}

TEST_CASE("ThermalContacts: wrong units, invalid parameters, missing targets, and airflow are rejected cleanly",
          "[thermal_contacts][item169]") {
    ThermalDcBoard board = make_to220_board(2.0, -1.0, 10.0);
    ThermalDcOptions base_opt;
    base_opt.cell_size_um = 10000.0;

    auto make_valid = [] {
        ThermalContactsConfig cfg;
        ThermalSinkSpec s;
        s.id = "S1";
        s.r_sa_k_per_w = 4.0;
        cfg.sinks.push_back(s);
        ThermalContactSpec c;
        c.id = "C1";
        c.sink_id = "S1";
        c.target = ThermalContactTarget::CaseTop;
        c.part_ref = "Q1";
        c.interface_r_k_per_w = 1.5;
        c.confirmed = true;
        cfg.contacts.push_back(c);
        return cfg;
    };

    auto expect_refusal = [&](const ThermalContactsConfig& cfg, ThermalContactDiagCode code) {
        ThermalDcOptions opt = base_opt;
        opt.thermal_contacts = cfg;
        const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
        CHECK_FALSE(rep.ok);
        CHECK_FALSE(rep.error.empty());
        REQUIRE(rep.contacts_report.has_value());
        CHECK_FALSE(rep.contacts_report->ok);
        CHECK(has_diag(*rep.contacts_report, code));
    };

    // Wrong units.
    {
        auto cfg = make_valid();
        cfg.sinks[0].resistance_unit = "W/K";
        expect_refusal(cfg, ThermalContactDiagCode::InvalidUnits);
    }
    {
        auto cfg = make_valid();
        cfg.sinks[0].power_unit = "mW";
        expect_refusal(cfg, ThermalContactDiagCode::InvalidUnits);
    }
    {
        auto cfg = make_valid();
        cfg.sinks[0].temp_unit = "F";
        expect_refusal(cfg, ThermalContactDiagCode::InvalidUnits);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].thickness_unit = "inch";
        expect_refusal(cfg, ThermalContactDiagCode::InvalidUnits);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].area_unit = "cm2";
        expect_refusal(cfg, ThermalContactDiagCode::InvalidUnits);
    }

    // Invalid resistance / conductivity / thickness / area / NaN / zero / negative.
    {
        auto cfg = make_valid();
        cfg.sinks[0].r_sa_k_per_w = 0.0;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.sinks[0].r_sa_k_per_w = -2.0;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.sinks[0].r_sa_k_per_w = std::numeric_limits<double>::quiet_NaN();
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].interface_r_k_per_w = 0.0;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].interface_r_k_per_w.reset();
        cfg.contacts[0].tim_thickness_mm = -0.1;
        cfg.contacts[0].tim_k_w_per_mk = 1.6;
        cfg.contacts[0].tim_area_mm2 = 100.0;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].interface_r_k_per_w.reset();
        cfg.contacts[0].tim_thickness_mm = 0.2;
        cfg.contacts[0].tim_k_w_per_mk = 0.0;
        cfg.contacts[0].tim_area_mm2 = 100.0;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].interface_r_k_per_w.reset();
        cfg.contacts[0].tim_thickness_mm = 0.2;
        cfg.contacts[0].tim_k_w_per_mk = 1.6;
        cfg.contacts[0].tim_area_mm2 = 0.0;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].overlap_area_mm2 = -5.0;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        auto cfg = make_valid();
        cfg.contacts[0].gap_mm = -0.1;
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        // Non-monotonic curve rejected.
        auto cfg = make_valid();
        cfg.sinks[0].r_sa_k_per_w.reset();
        cfg.sinks[0].r_sa_curve = {{5.0, 4.4}, {5.0, 4.0}};
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        // Neither constant nor curve rejected.
        auto cfg = make_valid();
        cfg.sinks[0].r_sa_k_per_w.reset();
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        // Both constant and curve rejected.
        auto cfg = make_valid();
        cfg.sinks[0].r_sa_curve = {{1.0, 5.0}, {10.0, 3.8}};
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        // Duplicate sink ID rejected.
        auto cfg = make_valid();
        cfg.sinks.push_back(cfg.sinks[0]);
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        // Duplicate contact ID rejected.
        auto cfg = make_valid();
        cfg.contacts.push_back(cfg.contacts[0]);
        expect_refusal(cfg, ThermalContactDiagCode::InvalidParameter);
    }
    {
        // Forced airflow deferred to Item 154.
        auto cfg = make_valid();
        cfg.sinks[0].airflow_m_per_s = 2.0;
        expect_refusal(cfg, ThermalContactDiagCode::AirflowDeferred);
    }
    {
        // Unknown sink ID rejected.
        auto cfg = make_valid();
        cfg.contacts[0].sink_id = "NO_SUCH_SINK";
        expect_refusal(cfg, ThermalContactDiagCode::MissingTarget);
    }
    {
        // Missing case node (part has no theta_jc) rejected.
        auto cfg = make_valid();
        cfg.contacts[0].part_ref = "MISSING_PART";
        expect_refusal(cfg, ThermalContactDiagCode::MissingTarget);
    }
    {
        // Inner-layer BoardRegion rejected on a 4-layer board.
        ThermalDcBoard b4 = board;
        b4.stackup = ThermalDcStackup::make_uniform(4, 35.0, 400.0);
        auto cfg = make_valid();
        cfg.contacts[0].target = ThermalContactTarget::BoardRegion;
        cfg.contacts[0].layer = 1;
        cfg.contacts[0].region_um = {0.0, 0.0, 10000.0, 10000.0};
        ThermalDcOptions opt = base_opt;
        opt.thermal_contacts = cfg;
        const ThermalSolveResult res = solve_thermal_steady(b4, opt);
        CHECK_FALSE(res.ok);
        REQUIRE(res.contacts_report.has_value());
        CHECK(has_diag(*res.contacts_report, ThermalContactDiagCode::InvalidParameter));
    }
}

TEST_CASE("ThermalContacts: rated curve endpoints do not extrapolate and out-of-range loads flag extrapolation",
          "[thermal_contacts][item169]") {
    ThermalContactsConfig cfg = make_documented_dual_to220_sink_config(true);
    cfg.contacts.resize(1);  // Only Q1 connected to HS1 (curve [1.0 W .. 20.0 W]).

    ThermalDcOptions opt;
    opt.cell_size_um = 5000.0;
    opt.thermal_contacts = cfg;

    // Exact low endpoint Q = 1.0 W -> no extrapolation.
    {
        ThermalDcBoard b = make_to220_board(1.0, -1.0, 0.0);
        const ThermalSolveResult res = solve_thermal_steady(b, opt);
        REQUIRE(res.ok);
        const auto& s = res.contacts_report->sinks[0];
        CHECK(s.effective_r_sa_k_per_w == Approx(5.2).epsilon(1e-9));
        CHECK_FALSE(s.extrapolated_low);
        CHECK_FALSE(s.extrapolated_high);
        CHECK_FALSE(has_diag(*res.contacts_report, ThermalContactDiagCode::CurveExtrapolated));
    }

    // Exact high endpoint Q = 20.0 W -> no extrapolation.
    {
        ThermalDcBoard b = make_to220_board(20.0, -1.0, 0.0);
        const ThermalSolveResult res = solve_thermal_steady(b, opt);
        REQUIRE(res.ok);
        const auto& s = res.contacts_report->sinks[0];
        CHECK(s.effective_r_sa_k_per_w == Approx(3.2).epsilon(1e-9));
        CHECK_FALSE(s.extrapolated_low);
        CHECK_FALSE(s.extrapolated_high);
        CHECK_FALSE(has_diag(*res.contacts_report, ThermalContactDiagCode::CurveExtrapolated));
    }

    // Below Q_min (0.25 W < 1.0 W) -> clamped to 5.2 K/W and flagged.
    {
        ThermalDcBoard b = make_to220_board(0.25, -1.0, 0.0);
        const ThermalSolveResult res = solve_thermal_steady(b, opt);
        REQUIRE(res.ok);
        const auto& s = res.contacts_report->sinks[0];
        CHECK(s.effective_r_sa_k_per_w == Approx(5.2).epsilon(1e-9));
        CHECK(s.extrapolated_low);
        CHECK_FALSE(s.extrapolated_high);
        CHECK(has_diag(*res.contacts_report, ThermalContactDiagCode::CurveExtrapolated));
    }

    // Above Q_max (30.0 W > 20.0 W) -> clamped to 3.2 K/W and flagged.
    {
        ThermalDcBoard b = make_to220_board(30.0, -1.0, 0.0);
        const ThermalSolveResult res = solve_thermal_steady(b, opt);
        REQUIRE(res.ok);
        const auto& s = res.contacts_report->sinks[0];
        CHECK(s.effective_r_sa_k_per_w == Approx(3.2).epsilon(1e-9));
        CHECK_FALSE(s.extrapolated_low);
        CHECK(s.extrapolated_high);
        CHECK(has_diag(*res.contacts_report, ThermalContactDiagCode::CurveExtrapolated));
    }
}

TEST_CASE("ThermalContacts: removing sinks or passing empty contacts matches Item 152+153 baseline bit-for-bit",
          "[thermal_contacts][item169]") {
    ThermalDcBoard board = make_to220_board(3.0, 2.0, 10.0);

    for (bool use_surface_loss : {false, true}) {
        ThermalDcOptions baseline_opt;
        baseline_opt.cell_size_um = 5000.0;
        if (use_surface_loss) {
            baseline_opt.surface_loss = NaturalSurfaceLoss{BoardOrientation::Vertical, 0.9, 0.0};
        }

        ThermalDcOptions empty_opt = baseline_opt;
        empty_opt.thermal_contacts = ThermalContactsConfig{};

        const ThermalDcReport r_base = solve_coupled_thermal_dc(board, baseline_opt);
        const ThermalDcReport r_empty = solve_coupled_thermal_dc(board, empty_opt);
        REQUIRE(r_base.ok);
        REQUIRE(r_empty.ok);
        CHECK_FALSE(r_base.contacts_report.has_value());
        CHECK_FALSE(r_empty.contacts_report.has_value());
        CHECK(r_empty.thermal_result.cell_temp_c == r_base.thermal_result.cell_temp_c);
        CHECK(r_empty.thermal_result.pcg_iters == r_base.thermal_result.pcg_iters);
        CHECK(r_empty.q_out_w == r_base.q_out_w);
        CHECK(r_empty.to_json() == r_base.to_json());
    }
}

TEST_CASE("ThermalContacts: thermal_placement hook applies heatsinks and preserves no-contact identity",
          "[thermal_contacts][thermal_placement][item169]") {
    PlacerBoard pb;
    pb.outline_um = {{0, 0}, {50000, 0}, {50000, 40000}, {0, 40000}};
    PlacerPart p1;
    p1.ref = "Q1";
    p1.pos_um = {15000.0, 20000.0};
    p1.locked = true;
    p1.local_courtyard_um = {-5000.0, -5000.0, 5000.0, 5000.0};
    p1.pins.push_back({"TAB", "GND", {0.0, 0.0}, 2000.0, false});
    pb.parts.push_back(p1);

    PlacerPart p2;
    p2.ref = "Q2";
    p2.pos_um = {35000.0, 20000.0};
    p2.locked = true;
    p2.local_courtyard_um = {-5000.0, -5000.0, 5000.0, 5000.0};
    p2.pins.push_back({"TAB", "GND", {0.0, 0.0}, 2000.0, false});
    pb.parts.push_back(p2);

    ThermalPartSpec s1;
    s1.ref = "Q1";
    s1.power_w = 3.0;
    s1.package.theta_jb_c_per_w = 20.0;
    s1.package.theta_jc_c_per_w = 1.4;
    s1.package.t_j_max_c = 175.0;

    ThermalPartSpec s2 = s1;
    s2.ref = "Q2";
    s2.power_w = 4.0;

    ThermalPlacementCopperModel copper;
    ThermalPlacementOptions base_opt;
    base_opt.thermal_cell_size_um = 5000.0;
    base_opt.thermal_weight = 0.0;  // Evaluate full-solver temperatures without moving locked parts.

    const ThermalPlacementResult r_no_sink =
        place_board_with_thermals(pb, {s1, s2}, {}, {}, copper, base_opt);
    REQUIRE(r_no_sink.ok);
    CHECK_FALSE(r_no_sink.report.contacts_report.has_value());

    ThermalPlacementOptions empty_opt = base_opt;
    empty_opt.thermal_contacts = ThermalContactsConfig{};
    const ThermalPlacementResult r_empty =
        place_board_with_thermals(pb, {s1, s2}, {}, {}, copper, empty_opt);
    REQUIRE(r_empty.ok);
    CHECK(r_empty.report.deterministic_hash == r_no_sink.report.deterministic_hash);
    CHECK(r_empty.report.to_json() == r_no_sink.report.to_json());

    ThermalPlacementOptions sink_opt = base_opt;
    sink_opt.thermal_contacts = make_documented_dual_to220_sink_config(true);
    const ThermalPlacementResult r_sink =
        place_board_with_thermals(pb, {s1, s2}, {}, {}, copper, sink_opt);
    REQUIRE(r_sink.ok);
    REQUIRE(r_sink.report.contacts_report.has_value());
    CHECK(r_sink.report.contacts_report->baseline_without_sink_available);
    CHECK(r_sink.report.contacts_report->part_comparisons.size() == 2);
    CHECK(r_sink.report.contacts_report->board_max_rise_delta_c < -5.0);
    CHECK(r_sink.report.final_peak_rise_c < r_no_sink.report.final_peak_rise_c);
    CHECK_THAT(r_sink.report.to_json(), ContainsSubstring("\"thermal_contacts\""));
}

TEST_CASE("ThermalContacts: labels, code names, and JSON serialization edge cases",
          "[thermal_contacts][item169]") {
    CHECK(std::string(thermal_contact_target_label(ThermalContactTarget::CaseTop)) == "case_top");
    CHECK(std::string(thermal_contact_target_label(ThermalContactTarget::BoardRegion)) == "board_region");
    CHECK(std::string(thermal_sink_type_label(ThermalSinkKind::RatedHeatsink)) == "rated_heatsink");
    CHECK(std::string(thermal_sink_type_label(ThermalSinkKind::LumpedChassis)) == "lumped_chassis");
    CHECK(std::string(thermal_contact_severity_label(ThermalContactSeverity::Warning)) == "warning");
    CHECK(std::string(thermal_contact_severity_label(ThermalContactSeverity::Error)) == "error");

    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::Unconfirmed)) ==
          "thermal_contact.unconfirmed");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::GapBlocked)) ==
          "thermal_contact.gap_blocked");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::ZeroOverlap)) ==
          "thermal_contact.zero_overlap");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::PartialOverlap)) ==
          "thermal_contact.partial_overlap");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::UncertainGeometry)) ==
          "thermal_contact.uncertain_geometry");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::CurveExtrapolated)) ==
          "thermal_contact.curve_extrapolated");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::LumpedChassisLimit)) ==
          "thermal_contact.lumped_chassis_limit");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::InvalidUnits)) ==
          "thermal_contact.invalid_units");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::InvalidParameter)) ==
          "thermal_contact.invalid_parameter");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::AirflowDeferred)) ==
          "thermal_contact.airflow_deferred");
    CHECK(std::string(thermal_contact_code_name(ThermalContactDiagCode::MissingTarget)) ==
          "thermal_contact.missing_target");

    // Verify JSON handles control characters, error strings, diagnostics, notes, and NaN/null optional fields cleanly.
    ThermalContactsReport rep;
    rep.ok = false;
    rep.error = "bad \"input\"\b\f\n\r\t\\x\x01";
    rep.baseline_without_sink_note = "no baseline on adiabatic board";
    rep.sink_curve_residual_c = std::numeric_limits<double>::quiet_NaN();
    rep.diagnostics.push_back(
        {ThermalContactDiagCode::Unconfirmed, ThermalContactSeverity::Warning, "C1", "not confirmed"});
    rep.diagnostics.push_back(
        {ThermalContactDiagCode::InvalidParameter, ThermalContactSeverity::Error, "S1", "bad value"});
    rep.part_comparisons.push_back({"U1", 10.0, 20.0, -10.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt});
    const std::string js = rep.to_json();
    CHECK_THAT(js, ContainsSubstring("\"ok\": false"));
    CHECK_THAT(js, ContainsSubstring("\\\"input\\\"\\b\\f\\n\\r\\t\\\\x\\u0001"));
    CHECK_THAT(js, ContainsSubstring("\"note\": \"no baseline on adiabatic board\""));
    CHECK_THAT(js, ContainsSubstring("\"code\": \"thermal_contact.unconfirmed\""));
    CHECK_THAT(js, ContainsSubstring("\"severity\": \"error\""));
    CHECK_THAT(js, ContainsSubstring("\"sink_curve_residual_c\": null"));
    CHECK_THAT(js, ContainsSubstring("\"junction_rise_with_sink_c\": null"));

    // Direct helper validation coverage for edge-case refusal paths.
    std::vector<ThermalContactDiagnostic> diags;
    std::string err;
    ThermalContactsConfig valid_cfg = make_documented_dual_to220_sink_config(true);
    CHECK_FALSE(validate_thermal_contacts(valid_cfg, -300.0, 2, diags, err));
    CHECK_FALSE(validate_thermal_contacts(valid_cfg, 25.0, 0, diags, err));
    {
        auto cfg = valid_cfg;
        cfg.max_curve_rounds = 0;
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.sinks[0].id.clear();
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.sinks[0].airflow_m_per_s = -1.0;
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.sinks[0].ambient_c = -280.0;
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.sinks[0].enclosure_c = -280.0;
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.sinks[0].r_sa_curve[0].r_sa_k_per_w = 0.0;
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.contacts[0].id.clear();
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.contacts[0].tim_thickness_mm.reset();
        cfg.contacts[0].tim_k_w_per_mk.reset();
        cfg.contacts[0].tim_area_mm2.reset();
        cfg.contacts[0].interface_r_k_per_w.reset();
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.contacts[0].part_ref.clear();
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }
    {
        auto cfg = valid_cfg;
        cfg.contacts[0].target = ThermalContactTarget::BoardRegion;
        cfg.contacts[0].layer = 0;
        cfg.contacts[0].region_um = Box{};
        CHECK_FALSE(validate_thermal_contacts(cfg, 25.0, 2, diags, err));
    }

    // Direct compute_contact_interface_r_k_per_w edge cases.
    {
        ThermalContactSpec c;
        c.id = "EDGE";
        c.interface_r_k_per_w = -1.0;
        CHECK_FALSE(compute_contact_interface_r_k_per_w(c, 100.0, diags, err).has_value());
    }
    {
        ThermalContactSpec c;
        c.id = "EDGE_TIM";
        c.tim_thickness_mm = 0.0;
        c.tim_k_w_per_mk = 1.5;
        CHECK_FALSE(compute_contact_interface_r_k_per_w(c, 100.0, diags, err).has_value());
    }
    {
        ThermalContactSpec c;
        c.id = "EDGE_AREA";
        c.tim_thickness_mm = 0.5;
        c.tim_k_w_per_mk = 1.5;
        c.overlap_area_mm2 = 50.0;
        const auto r = compute_contact_interface_r_k_per_w(c, 0.0, diags, err);
        REQUIRE(r.has_value());
        CHECK(*r == Approx((1000.0 * 0.5) / (1.5 * 50.0)).epsilon(1e-12));
        c.overlap_area_mm2 = 0.0;
        CHECK_FALSE(compute_contact_interface_r_k_per_w(c, 0.0, diags, err).has_value());
    }
    {
        ThermalContactSpec c;
        c.id = "EDGE_NONE";
        CHECK_FALSE(compute_contact_interface_r_k_per_w(c, 100.0, diags, err).has_value());
    }
}
