// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "kr/place_route_loop.hpp"
#include "kr/thermal_airflow.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/thermal_placement.hpp"

using Catch::Approx;
using namespace kr;

namespace {

ThermalDcBoard make_uniform_plate_board(double length_mm, double width_mm, int layers,
                                        double copper_um = 35.0, double diel_um = 1600.0) {
    ThermalDcBoard b;
    b.domain_um = Box{0.0, 0.0, length_mm * 1000.0, width_mm * 1000.0};
    b.stackup = ThermalDcStackup::make_uniform(layers, copper_um, diel_um);
    if (layers == 1) {
        b.stackup.single_layer_substrate_um = 0.0;
    }
    b.materials.ambient_c = 25.0;
    for (int l = 0; l < layers; ++l) {
        CopperPour pour;
        pour.net = "PLANE";
        pour.layer = l;
        pour.outline_um = {
            {0.0, 0.0},
            {length_mm * 1000.0, 0.0},
            {length_mm * 1000.0, width_mm * 1000.0},
            {0.0, width_mm * 1000.0},
        };
        b.pours.push_back(std::move(pour));
    }
    return b;
}

double sample_box_mean_temp(const ThermalSolveResult& res, int layer, const Box& box_um) {
    const double x0 = box_um.x0;
    const double x1 = box_um.x1;
    const double y0 = box_um.y0;
    const double y1 = box_um.y1;
    double sum = 0.0;
    int count = 0;
    for (int iy = 0; iy < 3; ++iy) {
        const double ty = (static_cast<double>(iy) + 0.5) / 3.0;
        const double y = y0 + ty * (y1 - y0);
        for (int ix = 0; ix < 3; ++ix) {
            const double tx = (static_cast<double>(ix) + 0.5) / 3.0;
            const double x = x0 + tx * (x1 - x0);
            sum += res.sample_temp_c(layer, Vec2{x, y});
            ++count;
        }
    }
    return count > 0 ? sum / static_cast<double>(count) : 0.0;
}

PlacerPart make_placer_part(const std::string& ref, double x_mm, double y_mm,
                            double w_mm, double h_mm, bool locked = false,
                            PlacerSide side = PlacerSide::Front) {
    PlacerPart p;
    p.ref = ref;
    p.pos_um = {x_mm * 1000.0, y_mm * 1000.0};
    p.side = side;
    p.locked = locked;
    const double hx = 0.5 * w_mm * 1000.0;
    const double hy = 0.5 * h_mm * 1000.0;
    p.local_courtyard_um = Box{-hx, -hy, hx, hy};
    p.pins.push_back({"1", "CTRL_BUS", {-0.3 * hx, 0.0}});
    p.pins.push_back({"2", "", {0.3 * hx, 0.0}});
    return p;
}

std::string make_loop_kicad_pcb() {
    return
        "(kicad_pcb (version 20240108) (generator hyperroute_test)\n"
        "  (general (thickness 1.6))\n"
        "  (layers\n"
        "    (0 \"F.Cu\" signal)\n"
        "    (31 \"B.Cu\" signal)\n"
        "    (44 \"Edge.Cuts\" user)\n"
        "  )\n"
        "  (setup (stackup\n"
        "    (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "    (layer \"dielectric 1\" (type \"core\") (thickness 1.53))\n"
        "    (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "  ))\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"+5V_PWR\")\n"
        "  (net 2 \"SIG_OUT\")\n"
        "  (net 3 \"GND\")\n"
        "  (gr_rect (start 0 0) (end 46 28) (layer \"Edge.Cuts\") (stroke (width 0.1) (type solid)) (fill none))\n"
        "  (footprint \"Test:J1\" (layer \"F.Cu\") (at 10 14) (locked yes)\n"
        "    (property \"Reference\" \"J1\" (at 0 0) (layer \"F.SilkS\"))\n"
        "    (property \"Value\" \"PWR_IN\" (at 0 0) (layer \"F.Fab\"))\n"
        "    (fp_rect (start -3.5 -2.0) (end 3.5 2.0) (layer \"F.CrtYd\") (stroke (width 0.05) (type solid)) (fill none))\n"
        "    (pad \"1\" smd rect (at -2.0 0) (size 2.0 2.2) (layers \"F.Cu\") (net 1 \"+5V_PWR\"))\n"
        "    (pad \"2\" smd rect (at 2.0 0) (size 2.0 2.2) (layers \"F.Cu\") (net 3 \"GND\"))\n"
        "  )\n"
        "  (footprint \"Test:R1\" (layer \"F.Cu\") (at 36 14) (locked yes)\n"
        "    (property \"Reference\" \"R1\" (at 0 0) (layer \"F.SilkS\"))\n"
        "    (property \"Value\" \"10k\" (at 0 0) (layer \"F.Fab\"))\n"
        "    (fp_rect (start -3.5 -2.0) (end 3.5 2.0) (layer \"F.CrtYd\") (stroke (width 0.05) (type solid)) (fill none))\n"
        "    (pad \"1\" smd rect (at -2.0 0) (size 2.0 2.2) (layers \"F.Cu\") (net 1 \"+5V_PWR\"))\n"
        "    (pad \"2\" smd rect (at 2.0 0) (size 2.0 2.2) (layers \"F.Cu\") (net 2 \"SIG_OUT\"))\n"
        "  )\n"
        "  (footprint \"Test:C1\" (layer \"B.Cu\") (at 60 14)\n"
        "    (property \"Reference\" \"C1\" (at 0 0) (layer \"B.SilkS\"))\n"
        "    (property \"Value\" \"100nF\" (at 0 0) (layer \"B.Fab\"))\n"
        "    (fp_rect (start -2.8 -1.6) (end 2.8 1.6) (layer \"B.CrtYd\") (stroke (width 0.05) (type solid)) (fill none))\n"
        "    (pad \"1\" smd rect (at -1.6 0) (size 1.2 1.6) (layers \"B.Cu\") (net 2 \"SIG_OUT\"))\n"
        "    (pad \"2\" smd rect (at 1.6 0) (size 1.2 1.6) (layers \"B.Cu\") (net 3 \"GND\"))\n"
        "  )\n"
        ")\n";
}

}  // namespace

TEST_CASE("Forced air: plate-averaged convection matches laminar flat-plate closed form",
          "[thermal_airflow][item154]") {
    const double length_m = 0.100;  // 100 mm
    const double width_m = 0.060;   // 60 mm
    const ThermalDcBoard board = make_uniform_plate_board(100.0, 60.0, 2);

    for (double speed : {1.0, 2.0, 4.0}) {
        const double expected_re = speed * length_m / kForcedAirKinematicViscosityM2PerS;
        const double expected_nu = 0.664 * std::sqrt(expected_re) * std::cbrt(kForcedAirPrandtl);
        const double expected_h = kForcedAirThermalConductivityWPerMK * expected_nu / length_m;

        CHECK(forced_air_reynolds(speed, length_m) == Approx(expected_re).epsilon(1e-12));
        CHECK(forced_air_plate_nusselt_avg(speed, length_m) == Approx(expected_nu).epsilon(1e-12));
        CHECK(forced_air_plate_film_avg(speed, length_m) == Approx(expected_h).epsilon(1e-12));

        ThermalDcBoard loaded = board;
        loaded.heat_sources.push_back({"PLATE", 0, loaded.domain_um, 2.0});

        ThermalDcOptions opt;
        opt.cell_size_um = 2000.0;
        NaturalSurfaceLoss sl;
        sl.orientation = BoardOrientation::TopUp;
        sl.emissivity = 0.0;
        sl.air_speed_m_s = speed;
        sl.air_angle_deg = 0.0;
        sl.convection_mode = ForcedAirConvectionMode::PureForced;
        opt.surface_loss = sl;

        const ThermalSolveResult res = solve_thermal_steady(loaded, opt);
        REQUIRE(res.ok);
        REQUIRE(res.assumptions.forced_air);
        const auto& fa = *res.assumptions.forced_air;
        CHECK(fa.flow_length_m == Approx(length_m).epsilon(1e-12));
        CHECK(fa.reynolds_l == Approx(expected_re).epsilon(1e-12));
        CHECK(fa.nusselt_avg_closed_form == Approx(expected_nu).epsilon(1e-12));
        // Exact analytical integration of x^(-1/2) telescopes across the plate to machine precision.
        CHECK(fa.mean_forced_conv_w_m2k == Approx(expected_h).epsilon(1e-10));
        CHECK(fa.top_mean_conv_w_m2k == Approx(expected_h).epsilon(1e-10));
        CHECK(fa.bot_mean_conv_w_m2k == Approx(expected_h).epsilon(1e-10));
        CHECK(fa.air_energy_balance_rel_err < 1e-5);
        CHECK(res.energy_balance_rel_err < 1e-5);
    }

    // Check 90 deg flow along the 60 mm Y span as well as mixed natural+forced mode.
    ThermalDcBoard loaded = board;
    loaded.heat_sources.push_back({"PLATE", 0, loaded.domain_um, 2.0});
    ThermalDcOptions opt;
    opt.cell_size_um = 2000.0;
    NaturalSurfaceLoss sl;
    sl.orientation = BoardOrientation::Vertical;
    sl.emissivity = 0.9;
    sl.air_speed_m_s = 2.0;
    sl.air_angle_deg = 90.0;
    sl.convection_mode = ForcedAirConvectionMode::MixedWithNatural;
    opt.surface_loss = sl;

    const ThermalSolveResult res = solve_thermal_steady(loaded, opt);
    REQUIRE(res.ok);
    REQUIRE(res.assumptions.forced_air);
    const double expected_h_y = forced_air_plate_film_avg(2.0, width_m);
    CHECK(res.assumptions.forced_air->flow_length_m == Approx(width_m).epsilon(1e-12));
    CHECK(res.assumptions.forced_air->mean_forced_conv_w_m2k == Approx(expected_h_y).epsilon(1e-10));
    CHECK(res.assumptions.forced_air->top_mean_conv_w_m2k > expected_h_y);
    CHECK(res.assumptions.forced_air->top_mean_rad_w_m2k > 0.0);
}

TEST_CASE("Forced air: leaving air carries convected heat to solver tolerance",
          "[thermal_airflow][item154]") {
    // 1-layer, 2-layer with radiation, oblique angle, and board with cutout + Dirichlet clamp.
    for (int layers : {1, 2}) {
        ThermalDcBoard board = make_uniform_plate_board(80.0, 40.0, layers);
        board.heat_sources.push_back({"U1", 0, Box{10000.0, 12000.0, 22000.0, 28000.0}, 3.5});
        board.heat_sources.push_back({"U2", layers - 1, Box{50000.0, 12000.0, 62000.0, 28000.0}, 2.0});

        ThermalDcOptions opt;
        opt.cell_size_um = 2000.0;
        NaturalSurfaceLoss sl;
        sl.orientation = BoardOrientation::TopUp;
        sl.emissivity = 0.9;
        sl.air_speed_m_s = 1.5;
        sl.air_angle_deg = 30.0;
        sl.air_channel_height_m = 0.008;
        sl.convection_mode = ForcedAirConvectionMode::MixedWithNatural;
        opt.surface_loss = sl;

        const ThermalSolveResult res = solve_thermal_steady(board, opt);
        REQUIRE(res.ok);
        REQUIRE(res.assumptions.forced_air);
        const auto& fa = *res.assumptions.forced_air;

        const double q_conv_total = res.q_conv_top_w + res.q_conv_bot_w;
        REQUIRE(q_conv_total > 1.0);
        CHECK(fa.q_air_total_w == Approx(q_conv_total).epsilon(1e-5));
        CHECK(fa.q_air_top_w == Approx(res.q_conv_top_w).epsilon(1e-5));
        CHECK(fa.q_air_bot_w == Approx(res.q_conv_bot_w).epsilon(1e-5));
        CHECK(fa.air_energy_balance_rel_err < 1e-5);
        CHECK(res.energy_balance_rel_err < 1e-5);
        CHECK(fa.max_air_temp_c > board.materials.ambient_c);
        CHECK(fa.max_air_temp_c < res.max_temp_c);
    }

    // Cutout and Dirichlet clamp: exterior and clamped cells do not leak into the air balance.
    ThermalDcBoard cut = make_uniform_plate_board(80.0, 40.0, 2);
    cut.thermal_outline_um = {{0.0, 0.0}, {80000.0, 0.0}, {80000.0, 40000.0}, {0.0, 40000.0}};
    cut.thermal_cutouts_um.push_back(
        {{34000.0, 14000.0}, {46000.0, 14000.0}, {46000.0, 26000.0}, {34000.0, 26000.0}});
    cut.fixed_temps.push_back({-1, Box{0.0, 0.0, 4000.0, 40000.0}, 25.0});
    cut.heat_sources.push_back({"U1", 0, Box{14000.0, 14000.0, 24000.0, 26000.0}, 2.5});

    ThermalDcOptions opt;
    opt.cell_size_um = 2000.0;
    NaturalSurfaceLoss sl;
    sl.orientation = BoardOrientation::Vertical;
    sl.emissivity = 0.85;
    sl.air_speed_m_s = 2.0;
    sl.air_angle_deg = 0.0;
    opt.surface_loss = sl;

    const ThermalSolveResult res = solve_thermal_steady(cut, opt);
    REQUIRE(res.ok);
    REQUIRE(res.assumptions.forced_air);
    CHECK(res.energy_balance_rel_err < 1e-5);
    CHECK(res.assumptions.forced_air->air_energy_balance_rel_err < 1e-5);
    CHECK(res.q_dirichlet_w > 0.0);
}

TEST_CASE("Forced air: downstream equal part is hotter and 180 deg reversal swaps temperatures",
          "[thermal_airflow][item154]") {
    ThermalDcBoard board = make_uniform_plate_board(100.0, 40.0, 2, 18.0, 1600.0);
    const Box left_box{14000.0, 14000.0, 26000.0, 26000.0};
    const Box right_box{74000.0, 14000.0, 86000.0, 26000.0};
    board.heat_sources.push_back({"U_LEFT", 0, left_box, 3.0});
    board.heat_sources.push_back({"U_RIGHT", 0, right_box, 3.0});

    ThermalDcOptions opt;
    opt.cell_size_um = 2000.0;
    NaturalSurfaceLoss sl;
    sl.orientation = BoardOrientation::TopUp;
    sl.emissivity = 0.9;
    sl.air_speed_m_s = 1.5;
    sl.air_angle_deg = 0.0;
    sl.air_channel_height_m = 0.006;
    opt.surface_loss = sl;

    const ThermalSolveResult res_pos_x = solve_thermal_steady(board, opt);
    REQUIRE(res_pos_x.ok);
    const double t_left_0 = sample_box_mean_temp(res_pos_x, 0, left_box);
    const double t_right_0 = sample_box_mean_temp(res_pos_x, 0, right_box);
    CHECK(t_right_0 > t_left_0 + 2.0);

    // Reverse the airflow by 180 deg (-X): the temperatures must swap symmetrically.
    opt.surface_loss->air_angle_deg = 180.0;
    const ThermalSolveResult res_neg_x = solve_thermal_steady(board, opt);
    REQUIRE(res_neg_x.ok);
    const double t_left_180 = sample_box_mean_temp(res_neg_x, 0, left_box);
    const double t_right_180 = sample_box_mean_temp(res_neg_x, 0, right_box);
    CHECK(t_left_180 > t_right_180 + 2.0);
    CHECK(t_left_180 == Approx(t_right_0).margin(1e-5));
    CHECK(t_right_180 == Approx(t_left_0).margin(1e-5));

    // Also verify 90 deg (+Y) vs 270 deg (-Y) symmetry on a vertically oriented pair.
    ThermalDcBoard board_y = make_uniform_plate_board(40.0, 100.0, 2, 18.0, 1600.0);
    const Box bot_box{14000.0, 14000.0, 26000.0, 26000.0};
    const Box top_box{14000.0, 74000.0, 26000.0, 86000.0};
    board_y.heat_sources.push_back({"U_BOT", 0, bot_box, 3.0});
    board_y.heat_sources.push_back({"U_TOP", 0, top_box, 3.0});

    opt.surface_loss->air_angle_deg = 90.0;
    const ThermalSolveResult res_pos_y = solve_thermal_steady(board_y, opt);
    REQUIRE(res_pos_y.ok);
    const double t_bot_90 = sample_box_mean_temp(res_pos_y, 0, bot_box);
    const double t_top_90 = sample_box_mean_temp(res_pos_y, 0, top_box);
    CHECK(t_top_90 > t_bot_90 + 2.0);

    opt.surface_loss->air_angle_deg = 270.0;
    const ThermalSolveResult res_neg_y = solve_thermal_steady(board_y, opt);
    REQUIRE(res_neg_y.ok);
    const double t_bot_270 = sample_box_mean_temp(res_neg_y, 0, bot_box);
    const double t_top_270 = sample_box_mean_temp(res_neg_y, 0, top_box);
    CHECK(t_bot_270 == Approx(t_top_90).margin(1e-5));
    CHECK(t_top_270 == Approx(t_bot_90).margin(1e-5));
}

TEST_CASE("Forced air: zero speed reproduces item 153 bit for bit",
          "[thermal_airflow][item154]") {
    ThermalDcBoard board = make_uniform_plate_board(60.0, 60.0, 2);
    board.heat_sources.push_back({"U1", 0, Box{24000.0, 24000.0, 36000.0, 36000.0}, 2.0});

    ThermalDcOptions opt_153;
    opt_153.cell_size_um = 2000.0;
    opt_153.surface_loss = NaturalSurfaceLoss{BoardOrientation::Vertical, 0.9, 0.0};

    ThermalDcOptions opt_zero = opt_153;
    opt_zero.surface_loss->air_speed_m_s = 0.0;
    opt_zero.surface_loss->air_angle_deg = 42.0;
    opt_zero.surface_loss->air_channel_height_m = 0.015;
    opt_zero.surface_loss->convection_mode = ForcedAirConvectionMode::PureForced;

    const ThermalSolveResult r1 = solve_thermal_steady(board, opt_153);
    const ThermalSolveResult r2 = solve_thermal_steady(board, opt_zero);
    REQUIRE(r1.ok);
    REQUIRE(r2.ok);
    CHECK_FALSE(r1.assumptions.forced_air.has_value());
    CHECK_FALSE(r2.assumptions.forced_air.has_value());
    REQUIRE(r1.cell_temp_c.size() == r2.cell_temp_c.size());
    CHECK(std::memcmp(r1.cell_temp_c.data(), r2.cell_temp_c.data(),
                      r1.cell_temp_c.size() * sizeof(double)) == 0);

    const ThermalDcReport rep1 = solve_coupled_thermal_dc(board, opt_153);
    const ThermalDcReport rep2 = solve_coupled_thermal_dc(board, opt_zero);
    REQUIRE(rep1.ok);
    REQUIRE(rep2.ok);
    CHECK(rep1.to_json() == rep2.to_json());
}

TEST_CASE("Forced air: report carries scope limits, disclaimer, and rejects invalid inputs",
          "[thermal_airflow][item154]") {
    ThermalDcBoard board = make_uniform_plate_board(80.0, 50.0, 2);
    board.heat_sources.push_back({"Q1", 0, Box{10000.0, 20000.0, 20000.0, 30000.0}, 2.5});

    ThermalDcOptions opt;
    opt.cell_size_um = 2000.0;
    NaturalSurfaceLoss sl;
    sl.orientation = BoardOrientation::TopUp;
    sl.emissivity = 0.9;
    sl.air_speed_m_s = 2.0;
    sl.air_angle_deg = 0.0;
    opt.surface_loss = sl;

    const ThermalDcReport rep = solve_coupled_thermal_dc(board, opt);
    REQUIRE(rep.ok);
    REQUIRE(rep.assumptions.forced_air);
    const std::string json = rep.to_json();
    CHECK(json.find("\"forced_air\":") != std::string::npos);
    CHECK(json.find(kForcedAirLimitLaminarFlatBoard) != std::string::npos);
    CHECK(json.find(kForcedAirLimitNoWake) != std::string::npos);
    CHECK(json.find(kThermalDcDisclaimer) != std::string::npos);
    CHECK(json.find("\"q_air_total_w\":") != std::string::npos);
    CHECK(json.find("\"air_energy_balance_rel_err\":") != std::string::npos);

    // Invalid forced-air parameters must be rejected cleanly.
    const double kNaN = std::numeric_limits<double>::quiet_NaN();
    const double kInf = std::numeric_limits<double>::infinity();
    for (double bad_speed : {-0.5, kNaN, kInf}) {
        ThermalDcOptions bad = opt;
        bad.surface_loss->air_speed_m_s = bad_speed;
        const ThermalSolveResult res = solve_thermal_steady(board, bad);
        CHECK_FALSE(res.ok);
        CHECK_FALSE(res.error.empty());
    }
    {
        ThermalDcOptions bad = opt;
        bad.surface_loss->air_angle_deg = kNaN;
        CHECK_FALSE(solve_thermal_steady(board, bad).ok);
    }
    {
        ThermalDcOptions bad = opt;
        bad.surface_loss->air_channel_height_m = 0.0;
        CHECK_FALSE(solve_thermal_steady(board, bad).ok);
    }
    {
        ThermalDcOptions bad = opt;
        bad.surface_loss->convection_mode = static_cast<ForcedAirConvectionMode>(99);
        CHECK_FALSE(solve_thermal_steady(board, bad).ok);
    }
    {
        ThermalDcOptions canceled = opt;
        canceled.cancelled = []() { return true; };
        const ThermalSolveResult res = solve_thermal_steady(board, canceled);
        CHECK_FALSE(res.ok);
        REQUIRE(res.assumptions.forced_air);
        CHECK(res.assumptions.forced_air->rounds == 0);
        const std::string fa_json = res.assumptions.forced_air->to_json();
        CHECK(fa_json.find("\"q_air_total_w\":null") != std::string::npos);
    }

    // Direct helper edge cases.
    Vec2 u{};
    Vec2 v{};
    forced_air_unit_vectors(kNaN, u, v);
    CHECK(u.x == 1.0);
    forced_air_unit_vectors(-90.0, u, v);
    CHECK(u.x == 0.0);
    CHECK(u.y == -1.0);
    forced_air_unit_vectors(360.0, u, v);
    CHECK(u.x == 1.0);
    CHECK(u.y == 0.0);
    CHECK(forced_air_reynolds(0.0, 0.1) == 0.0);
    CHECK(forced_air_plate_nusselt_avg(0.0, 0.1) == 0.0);
    CHECK(forced_air_plate_film_avg(0.0, 0.1) == 0.0);
    CHECK(forced_air_interval_film_avg(0.0, 0.0, 0.1) == 0.0);
    CHECK(forced_air_placement_film_w_m2k(Box{}, 2.0, 0.0, 5.0) == 5.0);
    CHECK(forced_air_placement_self_factor(Box{}, Box{}, 2.0, 0.0) == 1.0);
    CHECK(forced_air_placement_advection_c_per_w(
              Vec2{0, 0}, Box{0, 0, 1000, 1000}, true,
              Vec2{10000, 0}, Box{9000, 0, 11000, 1000}, 0.0, 0.0, 0.01) == 0.0);
    // Upstream observer receives zero advection warming.
    CHECK(forced_air_placement_advection_c_per_w(
              Vec2{20000, 0}, Box{18000, -2000, 22000, 2000}, true,
              Vec2{5000, 0}, Box{3000, -2000, 7000, 2000}, 2.0, 0.0, 0.01) == 0.0);
    // Downstream same-side receives strictly more advection warming than opposite-side.
    const double adv_same = forced_air_placement_advection_c_per_w(
        Vec2{10000, 10000}, Box{8000, 8000, 12000, 12000}, true,
        Vec2{30000, 10000}, Box{28000, 8000, 32000, 12000}, 2.0, 0.0, 0.01);
    const double adv_opp = forced_air_placement_advection_c_per_w(
        Vec2{10000, 10000}, Box{8000, 8000, 12000, 12000}, false,
        Vec2{30000, 10000}, Box{28000, 8000, 32000, 12000}, 2.0, 0.0, 0.01);
    CHECK(adv_same > adv_opp);
    CHECK(adv_opp > 0.0);

    // Degenerate grid / march guard paths.
    const ForcedAirGridLayout empty_layout =
        build_forced_air_grid_layout(0, 0, 0.001, 0.001, {}, 2.0, 0.0, 0.01);
    CHECK(empty_layout.strips.empty());
    const ForcedAirFaceMarchResult empty_march =
        march_forced_air_face(empty_layout, {}, 0, {}, {});
    CHECK(empty_march.q_air_exit_w == 0.0);
    const std::vector<std::uint8_t> all_zero(4, 0u);
    const ForcedAirGridLayout zero_mask_layout =
        build_forced_air_grid_layout(2, 2, 0.005, 0.005, all_zero, 2.0, 0.0, 0.01);
    CHECK(zero_mask_layout.flow_length_m == 0.0);
    ForcedAirReport esc_rep = init_forced_air_report(2.0, 0.0, 0.01, ForcedAirConvectionMode::PureForced);
    esc_rep.disclaimer = "a\"b\\c\nd\re\t\x01";
    const std::string esc_json = esc_rep.to_json();
    CHECK(esc_json.find("\"pure_forced\"") != std::string::npos);
    CHECK(esc_json.find("\\n") != std::string::npos);
}

TEST_CASE("Forced air: placement of a fan-cooled 4-layer board with and without forced air",
          "[thermal_airflow][thermal_placement][item154]") {
    // Clean-room 4-layer fan-cooled power/controller board (90 mm x 26 mm channel,
    // fan intake at x = 0 blowing along +X at 2.0 m/s toward exhaust at x = 90 mm).
    // Two high-power switching stages (Q1, Q2) and a heat-sensitive controller (U_CTRL)
    // plus an auxiliary logic IC (U_AUX) are placed in a narrow airflow duct.
    // Starting layout places Q1 (hot) upwind of U_CTRL (sensitive, 70 C limit).
    PlacerBoard board;
    board.outline_um = {{0.0, 0.0}, {90000.0, 0.0}, {90000.0, 26000.0}, {0.0, 26000.0}};
    board.parts.push_back(make_placer_part("J_IN", 6.0, 13.0, 6.0, 12.0, true));
    board.parts.push_back(make_placer_part("J_OUT", 84.0, 13.0, 6.0, 12.0, true));
    // Initial bad order along +X flow: hot Q1 upwind (x=22), sensitive U_CTRL downwind (x=52),
    // hot Q2 at x=68, cool U_AUX at x=37.
    board.parts.push_back(make_placer_part("Q1", 22.0, 13.0, 8.0, 8.0, false));
    board.parts.push_back(make_placer_part("U_AUX", 37.0, 13.0, 7.0, 7.0, false));
    board.parts.push_back(make_placer_part("U_CTRL", 52.0, 13.0, 8.0, 8.0, false));
    board.parts.push_back(make_placer_part("Q2", 68.0, 13.0, 8.0, 8.0, false));

    // Symmetric star net so wirelength has no directional bias along X.
    PlacerNet bus;
    bus.name = "CTRL_BUS";
    bus.weight = 0.2;
    board.nets.push_back(bus);

    std::vector<ThermalPartSpec> specs;
    specs.push_back({"Q1", 2.0, std::nullopt, 115.0, 5.0, std::nullopt, std::nullopt, true});
    specs.push_back({"Q2", 1.5, std::nullopt, 115.0, 5.0, std::nullopt, std::nullopt, true});
    specs.push_back({"U_CTRL", 0.25, std::nullopt, 60.0, 5.0, std::nullopt, std::nullopt, true});
    specs.push_back({"U_AUX", 0.10, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt, true});

    ThermalPlacementCopperModel copper;
    copper.stackup = ThermalDcStackup::make_uniform(4, 35.0, 500.0);
    copper.layer_copper_fill_fraction = {0.35, 0.50, 0.50, 0.35};

    FloorplanSpec floorplan;
    PlacerOptions popt;
    popt.outline_margin_um = 1500.0;
    popt.courtyard_margin_um = 1000.0;

    // 1. Placement WITHOUT forced air (still air, air_speed_m_s = 0.0).
    ThermalPlacementOptions still_opt;
    still_opt.ambient_temp_c = 25.0;
    still_opt.wirelength_weight = 0.05;
    still_opt.thermal_weight = 2.0;
    still_opt.spreading_weight = 0.8;
    still_opt.limit_violation_weight = 4.0;
    still_opt.thermal_cell_size_um = 2500.0;
    still_opt.max_thermal_passes = 8;
    still_opt.full_solve_every_k_steps = 4;
    still_opt.air_speed_m_s = 0.0;

    const ThermalPlacementResult placed_still =
        place_board_with_thermals(board, specs, floorplan, popt, copper, still_opt);
    REQUIRE(placed_still.ok);

    // Zero air speed with non-zero angle reproduces still-air placement bit for bit.
    ThermalPlacementOptions still_angle_opt = still_opt;
    still_angle_opt.air_angle_deg = 135.0;
    const ThermalPlacementResult placed_still_2 =
        place_board_with_thermals(board, specs, floorplan, popt, copper, still_angle_opt);
    REQUIRE(placed_still_2.ok);
    CHECK(placed_still.report.deterministic_hash == placed_still_2.report.deterministic_hash);

    // 2. Placement WITH forced air (2.0 m/s along +X, 6 mm channel per face).
    ThermalPlacementOptions fan_opt = still_opt;
    fan_opt.air_speed_m_s = 2.0;
    fan_opt.air_angle_deg = 0.0;
    fan_opt.air_channel_height_m = 0.006;

    const ThermalPlacementResult placed_fan =
        place_board_with_thermals(board, specs, floorplan, popt, copper, fan_opt);
    REQUIRE(placed_fan.ok);
    CHECK(placed_fan.report.legality.ok);

    // Deterministic across thread counts (1t == 4t).
    ThermalPlacementOptions fan_opt_4t = fan_opt;
    fan_opt_4t.threads = 4;
    const ThermalPlacementResult placed_fan_4t =
        place_board_with_thermals(board, specs, floorplan, popt, copper, fan_opt_4t);
    REQUIRE(placed_fan_4t.ok);
    CHECK(placed_fan.report.deterministic_hash == placed_fan_4t.report.deterministic_hash);

    // Verify asymmetric forced-air scoring directly: swapping Q1 upstream vs downstream of U_CTRL.
    auto find_part = [](const PlacerBoard& b, const std::string& ref) -> const PlacerPart& {
        for (const auto& p : b.parts) {
            if (p.ref == ref) return p;
        }
        FAIL("missing part " << ref);
        return b.parts[0];
    };
    const ThermalPlacementKernel fan_kern = build_thermal_placement_kernel(board, copper, fan_opt);
    REQUIRE(fan_kern.ok);

    PlacerBoard hot_upwind = board;
    PlacerBoard ctrl_upwind = board;
    for (auto& p : ctrl_upwind.parts) {
        if (p.ref == "Q1") p.pos_um = {52000.0, 13000.0};
        if (p.ref == "U_CTRL") p.pos_um = {22000.0, 13000.0};
    }
    const ThermalSuperpositionResult ev_hot_up =
        evaluate_thermal_superposition(hot_upwind, specs, fan_kern, fan_opt, nullptr);
    const ThermalSuperpositionResult ev_ctrl_up =
        evaluate_thermal_superposition(ctrl_upwind, specs, fan_kern, fan_opt, nullptr);
    REQUIRE(ev_hot_up.ok);
    REQUIRE(ev_ctrl_up.ok);

    auto find_temp = [](const ThermalSuperpositionResult& r, const std::string& ref) {
        for (const auto& p : r.parts) {
            if (p.ref == ref) return p.predicted_temp_c;
        }
        return 0.0;
    };
    CHECK(find_temp(ev_hot_up, "U_CTRL") > find_temp(ev_ctrl_up, "U_CTRL") + 1.0);

    // Evaluate ALL THREE placements (initial, still-air placed, forced-air placed) under the real
    // 3D forced-air solver at 2.0 m/s (+X).
    const ThermalSolveResult full_initial =
        solve_placement_thermal_full(board, specs, copper, fan_opt);
    const ThermalSolveResult full_still =
        solve_placement_thermal_full(placed_still.board, specs, copper, fan_opt);
    const ThermalSolveResult full_fan =
        solve_placement_thermal_full(placed_fan.board, specs, copper, fan_opt);
    REQUIRE(full_initial.ok);
    REQUIRE(full_still.ok);
    REQUIRE(full_fan.ok);
    REQUIRE(full_fan.assumptions.forced_air);

    const auto& ctrl_init = find_part(board, "U_CTRL");
    const auto& ctrl_still = find_part(placed_still.board, "U_CTRL");
    const auto& ctrl_fan = find_part(placed_fan.board, "U_CTRL");
    const auto& q1_still = find_part(placed_still.board, "Q1");
    const auto& q1_fan = find_part(placed_fan.board, "Q1");
    const double t_ctrl_init = full_initial.sample_temp_c(0, ctrl_init.pos_um);
    const double t_ctrl_still = full_still.sample_temp_c(0, ctrl_still.pos_um);
    const double t_ctrl_fan = full_fan.sample_temp_c(0, ctrl_fan.pos_um);
    const double t_q1_fan = full_fan.sample_temp_c(0, q1_fan.pos_um);
    INFO("initial:   U_CTRL=(" << ctrl_init.pos_um.x / 1000.0 << "," << ctrl_init.pos_um.y / 1000.0
         << ") T=" << t_ctrl_init << " max=" << full_initial.max_temp_c);
    INFO("still_air: U_CTRL=(" << ctrl_still.pos_um.x / 1000.0 << "," << ctrl_still.pos_um.y / 1000.0
         << ") Q1=(" << q1_still.pos_um.x / 1000.0 << "," << q1_still.pos_um.y / 1000.0
         << ") T_ctrl=" << t_ctrl_still << " max=" << full_still.max_temp_c);
    INFO("forced_air: U_CTRL=(" << ctrl_fan.pos_um.x / 1000.0 << "," << ctrl_fan.pos_um.y / 1000.0
         << ") Q1=(" << q1_fan.pos_um.x / 1000.0 << "," << q1_fan.pos_um.y / 1000.0
         << ") T_ctrl=" << t_ctrl_fan << " T_q1=" << t_q1_fan << " max=" << full_fan.max_temp_c);

    // Forced-air placement cools the sensitive controller compared to the bad upwind layout,
    // keeps both Q1 and U_CTRL within their thermal limits, and moves U_CTRL out of Q1's wake.
    CHECK(t_ctrl_fan < t_ctrl_init - 10.0);
    CHECK(t_ctrl_fan < 55.0);
    CHECK(t_q1_fan < 115.0);
    CHECK(full_fan.max_temp_c < 115.0);
    // Forced-air placement places Q1 in an independent leading-edge lane instead of shoving it
    // to the hot trailing edge, reducing board peak temperature by > 5 K vs still-air placement.
    CHECK(full_fan.max_temp_c < full_still.max_temp_c - 5.0);
    const bool moved_upwind_or_aside =
        (ctrl_fan.pos_um.x < q1_fan.pos_um.x) ||
        (std::abs(ctrl_fan.pos_um.y - q1_fan.pos_um.y) > 4000.0);
    CHECK(moved_upwind_or_aside);

    // Reject negative air speed in placement options cleanly.
    ThermalPlacementOptions bad_opt = fan_opt;
    bad_opt.air_speed_m_s = -1.0;
    CHECK_FALSE(place_board_with_thermals(board, specs, floorplan, popt, copper, bad_opt).ok);
}

TEST_CASE("Forced air: place-route-verify loop reports airflow model and scope limits",
          "[thermal_airflow][place_route_loop][item154]") {
    const std::string pcb_text = make_loop_kicad_pcb();
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Missing;
    opt.max_rounds = 4;
    opt.net_currents.push_back({"+5V_PWR", 1.8, 10.0, 25.0, "", ""});
    opt.part_thermal_specs = {{"J1", 0.5, 25.0, 100.0, 5.0, std::nullopt, std::nullopt, true}};
    opt.thermal_dc_options.cell_size_um = 1000.0;
    NaturalSurfaceLoss sl;
    sl.orientation = BoardOrientation::TopUp;
    sl.emissivity = 0.9;
    sl.air_speed_m_s = 2.0;
    sl.air_angle_deg = 0.0;
    opt.thermal_dc_options.surface_loss = sl;

    const PlaceRouteLoopResult res = run_place_route_verify_loop_from_text(pcb_text, opt);
    REQUIRE(res.verdict == LoopVerdict::Converged);
    CHECK(res.assumptions.airflow == "forced_air_laminar_flat_plate");
    REQUIRE(res.final_thermal_dc.assumptions.forced_air);
    CHECK(res.final_thermal_dc.assumptions.forced_air->rounds > 0);
    CHECK(res.final_thermal_dc.assumptions.forced_air->air_energy_balance_rel_err < 1e-5);

    const std::string json = format_place_route_loop_json(res);
    CHECK(json.find("\"airflow\":\"forced_air_laminar_flat_plate\"") != std::string::npos);
    CHECK(json.find("\"forced_air\":") != std::string::npos);
    CHECK(json.find(kForcedAirLimitLaminarFlatBoard) != std::string::npos);
    CHECK(json.find(kForcedAirLimitNoWake) != std::string::npos);

    // Early invalid-input rejection keeps forced_air with rounds = 0 and null metrics.
    PlaceRouteLoopOptions bad = opt;
    bad.max_rounds = 0;
    const PlaceRouteLoopResult rejected = run_place_route_verify_loop_from_text(pcb_text, bad);
    REQUIRE(rejected.verdict == LoopVerdict::InvalidInput);
    REQUIRE(rejected.final_thermal_dc.assumptions.forced_air);
    CHECK(rejected.final_thermal_dc.assumptions.forced_air->rounds == 0);
    const std::string bad_json = format_place_route_loop_json(rejected);
    CHECK(bad_json.find("\"forced_air\":") != std::string::npos);
    CHECK(bad_json.find("\"q_air_total_w\":null") != std::string::npos);
}
