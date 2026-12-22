// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/place_route_loop.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/thermal_placement.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

double disc_exact_rise(int modes) {
    constexpr double radius = 0.020;
    constexpr double source = 0.001;
    constexpr double depth = 0.0016;
    constexpr double k = 1.0;
    constexpr double h = 10.0;
    constexpr double pi = std::numbers::pi;
#ifdef _WIN32
    const auto bessel0 = [](double x) { return _j0(x); };
    const auto bessel1 = [](double x) { return _j1(x); };
#else
    const auto bessel0 = [](double x) { return ::j0(x); };
    const auto bessel1 = [](double x) { return ::j1(x); };
#endif
    double sum = depth / k + 1.0 / h;
    for (int n = 1; n <= modes; ++n) {
        double lo = n * pi;
        double hi = (n + 0.5) * pi;
        const bool positive = bessel1(lo) > 0.0;
        for (int i = 0; i < 42; ++i) {
            const double mid = 0.5 * (lo + hi);
            if ((bessel1(mid) > 0.0) == positive) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        const double root = 0.5 * (lo + hi);
        const double lambda = root / radius;
        const double x = lambda * source;
        const double weight = 2.0 * bessel1(x) / (x * bessel0(root));
        const double t = std::tanh(lambda * depth);
        sum += weight * weight * (1.0 + h * t / (k * lambda)) / (h + k * lambda * t);
    }
    return sum / (pi * radius * radius);
}

kr::ThermalSolveResult solve_disc_case(int pitch_um, const kr::ThermalDcOptions& base_opt,
                                       double& out_source_mean_rise) {
    kr::ThermalDcBoard board;
    board.domain_um = {-20000.0, -20000.0, 20000.0, 20000.0};
    board.stackup = kr::ThermalDcStackup::make_uniform(2, 1e-3, 1600.0);
    board.materials.fr4_k_through_w_mk = 1.0;
    board.materials.fr4_k_inplane_w_mk = 1.0;
    board.materials.copper_k_w_mk = 1.0;
    board.materials.film_coeff_top_w_m2k = 0.0;
    board.materials.film_coeff_bot_w_m2k = 10.0;
    constexpr int sides = 256;
    for (int i = 0; i < sides; ++i) {
        const double angle = 2.0 * std::numbers::pi * static_cast<double>(i) / sides;
        board.thermal_outline_um.push_back({20000.0 * std::cos(angle), 20000.0 * std::sin(angle)});
    }
    const int n = 40000 / pitch_um;
    std::vector<double> power(static_cast<std::size_t>(2 * n * n), 0.0);
    const int span = 1000 / pitch_um + 1;
    for (int y = -span; y < span; ++y) {
        for (int x = -span; x < span; ++x) {
            for (int j = 0; j < 32; ++j) {
                for (int i = 0; i < 32; ++i) {
                    const double dx = (x + (i + 0.5) / 32.0) * pitch_um;
                    const double dy = (y + (j + 0.5) / 32.0) * pitch_um;
                    if (dx * dx + dy * dy <= 1e6) {
                        power[static_cast<std::size_t>((y + n / 2) * n + x + n / 2)] += 1.0;
                    }
                }
            }
        }
    }
    const double total = std::accumulate(power.begin(), power.end(), 0.0);
    for (auto& q : power) q /= total;

    kr::ThermalDcOptions opt = base_opt;
    opt.cell_size_um = pitch_um;
    opt.geometric_multigrid = true;
    auto r = kr::solve_thermal_steady(board, opt, &power);
    REQUIRE(r.ok);
    REQUIRE(r.cell_temp_c.size() == power.size());
    REQUIRE(r.pcg_rel_residual <= opt.pcg_rtol);
    REQUIRE(r.energy_balance_rel_err <= opt.pcg_rtol);
    REQUIRE(r.q_conv_top_w == 0.0);
    REQUIRE(std::abs(r.q_conv_bot_w - 1.0) < 1e-8);
    out_source_mean_rise =
        std::inner_product(power.begin(), power.end(), r.cell_temp_c.begin(), 0.0) -
        board.materials.ambient_c;
    return r;
}

struct PlateResult {
    double top_mean = 0.0;
    double bot_mean = 0.0;
    double top_peak = 0.0;
    double bot_peak = 0.0;
    kr::ThermalSolveResult raw;
};

PlateResult solve_plate_case(int pitch_um, int max_sublayers) {
    kr::ThermalDcBoard board;
    board.domain_um = {0.0, 0.0, 60000.0, 60000.0};
    board.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1500.0);
    board.materials.fr4_k_through_w_mk = 0.29;
    board.materials.fr4_k_inplane_w_mk = 0.81;
    board.materials.copper_k_w_mk = 400.0;
    board.materials.film_coeff_w_m2k = 10.0;
    for (int layer : {0, 1}) {
        board.pours.push_back(
            {"plane", layer, {{0.0, 0.0}, {60000.0, 0.0}, {60000.0, 60000.0}, {0.0, 60000.0}}, {}, "foil"});
    }
    const int n = 60000 / pitch_um;
    std::vector<double> power(static_cast<std::size_t>(2 * n * n), 0.0);
    auto overlap = [pitch_um](int i) {
        return std::max(0, std::min((i + 1) * pitch_um, 32500) - std::max(i * pitch_um, 27500));
    };
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            power[static_cast<std::size_t>(y * n + x)] =
                static_cast<double>(overlap(x)) * static_cast<double>(overlap(y)) / 25e6;
        }
    }
    kr::ThermalDcOptions opt;
    opt.cell_size_um = pitch_um;
    opt.geometric_multigrid = true;
    opt.max_dielectric_sublayers = max_sublayers;
    opt.dielectric_sublayer_threshold_um = 400.0;
    auto r = kr::solve_thermal_steady(board, opt, &power);
    REQUIRE(r.ok);
    REQUIRE(r.energy_balance_rel_err <= opt.pcg_rtol);
    const auto begin = r.cell_temp_c.begin();
    const auto middle = begin + n * n;
    const auto end = r.cell_temp_c.end();
    const double amb = board.materials.ambient_c;
    return {
        std::accumulate(begin, middle, 0.0) / static_cast<double>(n * n) - amb,
        std::accumulate(middle, end, 0.0) / static_cast<double>(n * n) - amb,
        *std::max_element(begin, middle) - amb,
        *std::max_element(middle, end) - amb,
        std::move(r),
    };
}

std::string make_two_layer_loop_pcb() {
    std::ostringstream o;
    o << "(kicad_pcb (version 20240108) (generator \"item151_test\")\n"
      << "  (general (thickness 1.6))\n"
      << "  (layers\n"
      << "    (0 \"F.Cu\" signal)\n"
      << "    (31 \"B.Cu\" signal)\n"
      << "    (44 \"Edge.Cuts\" user)\n"
      << "    (39 \"F.CrtYd\" user)\n"
      << "  )\n"
      << "  (setup\n"
      << "    (stackup\n"
      << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "      (layer \"dielectric 1\" (type \"core\") (thickness 1.53))\n"
      << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "    )\n"
      << "  )\n"
      << "  (net 0 \"\")\n"
      << "  (net 1 \"SW\")\n"
      << "  (net 2 \"GND\")\n"
      << "  (gr_rect (start 0 0) (end 50 28) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n"
      << "  (footprint \"Inductor:L\" (layer \"F.Cu\") (at 10 14) (locked yes) (uuid \"00000000-0000-0000-0000-000000000010\")\n"
      << "    (property \"Reference\" \"L1\") (property \"Value\" \"4.7uH\")\n"
      << "    (fp_rect (start -2.8 -1.8) (end 2.8 1.8) (layer \"F.CrtYd\"))\n"
      << "    (pad \"1\" smd rect (at -1.6 0) (size 1.4 1.6) (layers \"F.Cu\") (net 1 \"SW\"))\n"
      << "    (pad \"2\" smd rect (at 1.6 0) (size 1.4 1.6) (layers \"F.Cu\") (net 2 \"GND\"))\n"
      << "  )\n"
      << "  (footprint \"Cap:C\" (layer \"F.Cu\") (at 60 14) (uuid \"00000000-0000-0000-0000-000000000020\")\n"
      << "    (property \"Reference\" \"C1\") (property \"Value\" \"10uF\")\n"
      << "    (fp_rect (start -2.2 -1.4) (end 2.2 1.4) (layer \"F.CrtYd\"))\n"
      << "    (pad \"1\" smd rect (at -1.2 0) (size 1.0 1.2) (layers \"F.Cu\") (net 1 \"SW\"))\n"
      << "    (pad \"2\" smd rect (at 1.2 0) (size 1.0 1.2) (layers \"F.Cu\") (net 2 \"GND\"))\n"
      << "  )\n"
      << ")\n";
    return o.str();
}

}  // namespace

TEST_CASE("Dielectric sub-layers converge monotonically on the thick-laminate disc",
          "[thermal_dc][item151]") {
    const double exact = disc_exact_rise(4096);
    REQUIRE(std::abs(exact - 427.17760) < 1e-4);

    double rises[4]{};
    double errs[4]{};
    kr::ThermalSolveResult res_m3;
    for (int m = 0; m <= 3; ++m) {
        kr::ThermalDcOptions opt;
        opt.max_dielectric_sublayers = m;
        opt.dielectric_sublayer_threshold_um = 400.0;
        const auto r = solve_disc_case(250, opt, rises[m]);
        errs[m] = (rises[m] - exact) / exact;
        REQUIRE(r.assumptions.max_dielectric_sublayers == m);
        REQUIRE(r.assumptions.dielectric_sublayer_threshold_um == Approx(400.0));
        REQUIRE(r.assumptions.dielectric_sublayers == std::vector<int>{m});
        REQUIRE(r.assumptions.total_thermal_sheets == 2 + m);
        if (m == 3) res_m3 = r;
    }

    // Legacy one-step error reproduces Item 150 (-14.576% at 0.25 mm).
    CHECK(rises[0] == Approx(364.91111).margin(1e-3));
    CHECK(errs[0] < -0.14);

    // Every added sub-layer moves strictly toward the exact analytical value, never away.
    for (int m = 1; m <= 3; ++m) {
        CHECK(rises[m] > rises[m - 1]);
        CHECK(rises[m] < exact);
        CHECK(std::abs(errs[m]) < std::abs(errs[m - 1]));
    }
    // 3 sub-layers cut the error from -14.6% to under 3%.
    CHECK(std::abs(errs[3]) < 0.03);

    // Default options (3 sub-layers at 400 um threshold) match explicit m=3 bit-for-bit.
    double default_rise = 0.0;
    const auto res_default = solve_disc_case(250, kr::ThermalDcOptions{}, default_rise);
    CHECK(res_default.cell_temp_c == res_m3.cell_temp_c);
    CHECK(default_rise == rises[3]);
}

TEST_CASE("Dielectric sub-layers preserve exact face means and improve top peak on the plate",
          "[thermal_dc][item151]") {
    constexpr double h = 10.0 * 0.06 * 0.06;
    constexpr double g = 0.06 * 0.06 / (0.0015 / 0.29 + 35e-6 / 400.0);
    constexpr double bot_exact = g / (h * (h + 2.0 * g));
    constexpr double top_exact = 1.0 / h - bot_exact;

    double top_peaks[4]{};
    for (int m = 0; m <= 3; ++m) {
        const auto p = solve_plate_case(1000, m);
        CHECK(std::abs(p.top_mean - top_exact) < 1e-6);
        CHECK(std::abs(p.bot_mean - bot_exact) < 1e-6);
        CHECK(std::abs(p.top_peak - 34.14) < 0.03 * 34.14);
        CHECK(std::abs(p.bot_peak - 18.20) < 0.03 * 18.20);
        top_peaks[m] = p.top_peak;
    }
    for (int m = 1; m <= 3; ++m) {
        CHECK(top_peaks[m] > top_peaks[m - 1]);
        CHECK(top_peaks[m] < 34.14);
    }
}

TEST_CASE("Sub-layers split only thick plies, preserve bit-identical disabled mode, and support vias and boundaries",
          "[thermal_dc][item151]") {
    // 1. 4-layer board with thin outer prepregs (200 um) and thick core (1200 um):
    //    only the core splits (0, 2, 0 -> 6 thermal sheets).
    {
        kr::ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, 20000.0, 20000.0};
        b.stackup.layer_names = {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};
        b.stackup.layer_thickness_um = {35.0, 17.5, 17.5, 35.0};
        b.stackup.dielectric_um = {200.0, 1200.0, 200.0};
        b.heat_sources.push_back({"U1", 0, {8000.0, 8000.0, 12000.0, 12000.0}, 1.0});
        b.vias.push_back({"GND", {10000.0, 10000.0}, 300.0, 600.0, 0, 3, 25.0, "v1"});
        b.pads.push_back({"GND", "J1", "1", 0, 0, 3, kr::Shape::rect(1000.0, 1000.0, 2000.0, 2000.0),
                          {1500.0, 1500.0}, 400.0, 25.0, "p1"});

        kr::ThermalDcOptions opt;
        opt.cell_size_um = 2000.0;
        opt.max_dielectric_sublayers = 3;
        opt.dielectric_sublayer_threshold_um = 400.0;
        const auto r = kr::solve_thermal_steady(b, opt);
        REQUIRE(r.ok);
        CHECK(r.assumptions.dielectric_sublayers == std::vector<int>{0, 2, 0});
        CHECK(r.assumptions.total_thermal_sheets == 6);
        CHECK(r.energy_balance_rel_err < 1e-9);
        const auto crep = kr::solve_coupled_thermal_dc(b, opt);
        REQUIRE(crep.ok);
        CHECK_THAT(crep.to_json(), ContainsSubstring("\"dielectric_sublayers\": [0, 2, 0]"));
    }

    // 2. Two-layer board at the 400 um threshold: enabled (3) is bit-identical to disabled (0).
    {
        kr::ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, 16000.0, 16000.0};
        b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 400.0);
        b.heat_sources.push_back({"U1", 0, {6000.0, 6000.0, 10000.0, 10000.0}, 1.0});

        kr::ThermalDcOptions opt0;
        opt0.cell_size_um = 2000.0;
        opt0.max_dielectric_sublayers = 0;

        kr::ThermalDcOptions opt3 = opt0;
        opt3.max_dielectric_sublayers = 3;
        opt3.dielectric_sublayer_threshold_um = 400.0;

        const auto r0 = kr::solve_thermal_steady(b, opt0);
        const auto r3 = kr::solve_thermal_steady(b, opt3);
        REQUIRE(r0.ok);
        REQUIRE(r3.ok);
        CHECK(r3.assumptions.dielectric_sublayers == std::vector<int>{0});
        CHECK(r3.assumptions.total_thermal_sheets == 2);
        CHECK(r3.cell_temp_c == r0.cell_temp_c);
        CHECK(r3.q_conv_top_w == r0.q_conv_top_w);
        CHECK(r3.q_conv_bot_w == r0.q_conv_bot_w);
    }

    // 3. Thick 2-layer board with threshold above ply thickness matches disabled mode bit-for-bit.
    {
        kr::ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, 16000.0, 16000.0};
        b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
        b.heat_sources.push_back({"U1", 0, {6000.0, 6000.0, 10000.0, 10000.0}, 1.0});
        kr::ThermalDcOptions opt0;
        opt0.cell_size_um = 2000.0;
        opt0.max_dielectric_sublayers = 0;
        kr::ThermalDcOptions opt_hi = opt0;
        opt_hi.max_dielectric_sublayers = 3;
        opt_hi.dielectric_sublayer_threshold_um = 2000.0;
        const auto r0 = kr::solve_thermal_steady(b, opt0);
        const auto r_hi = kr::solve_thermal_steady(b, opt_hi);
        REQUIRE(r0.ok);
        REQUIRE(r_hi.ok);
        CHECK(r_hi.cell_temp_c == r0.cell_temp_c);
    }

    // 4. Fixed-temperature boundaries (all-sheet layer=-1 and single-layer layer=0),
    //    zero fr4_k_inplane, and huge dielectric thickness clamp safely.
    {
        kr::ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, 20000.0, 20000.0};
        b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
        b.heat_sources.push_back({"U1", 0, {8000.0, 8000.0, 12000.0, 12000.0}, 1.0});
        b.fixed_temps.push_back({-1, {0.0, 0.0, 2000.0, 20000.0}, 30.0});
        b.fixed_temps.push_back({0, {18000.0, 0.0, 20000.0, 20000.0}, 35.0});

        kr::ThermalDcOptions opt;
        opt.cell_size_um = 2000.0;
        opt.max_dielectric_sublayers = 3;
        const auto r = kr::solve_thermal_steady(b, opt);
        REQUIRE(r.ok);
        CHECK(r.energy_balance_rel_err < 1e-9);
        CHECK(r.temp_at(0, 0, 5) == Approx(30.0).margin(1e-9));
        CHECK(r.temp_at(1, 0, 5) == Approx(30.0).margin(1e-9));
        CHECK(r.temp_at(0, 9, 5) == Approx(35.0).margin(1e-9));

        // Zero in-plane laminate conductivity stays well-posed.
        b.materials.fr4_k_inplane_w_mk = 0.0;
        const auto r_zero_k = kr::solve_thermal_steady(b, opt);
        REQUIRE(r_zero_k.ok);
        CHECK(r_zero_k.energy_balance_rel_err < 1e-9);

        // Huge thickness clamps cleanly to max_dielectric_sublayers without overflow.
        b.stackup.dielectric_um = {1e9};
        opt.dielectric_sublayer_threshold_um = 1.0;
        const auto r_huge = kr::solve_thermal_steady(b, opt);
        REQUIRE(r_huge.ok);
        CHECK(r_huge.assumptions.dielectric_sublayers == std::vector<int>{3});
    }

    // 5. Single-layer board has zero dielectric sub-layers regardless of option.
    {
        kr::ThermalDcBoard b;
        b.domain_um = {0.0, 0.0, 10000.0, 10000.0};
        b.stackup = kr::ThermalDcStackup::make_uniform(1, 35.0, 1600.0);
        b.stackup.single_layer_substrate_um = 1600.0;
        b.heat_sources.push_back({"U1", 0, {4000.0, 4000.0, 6000.0, 6000.0}, 0.5});

        kr::ThermalDcOptions opt0;
        opt0.cell_size_um = 1000.0;
        opt0.max_dielectric_sublayers = 0;
        kr::ThermalDcOptions opt3 = opt0;
        opt3.max_dielectric_sublayers = 3;
        const auto r0 = kr::solve_thermal_steady(b, opt0);
        const auto r3 = kr::solve_thermal_steady(b, opt3);
        REQUIRE(r0.ok);
        REQUIRE(r3.ok);
        CHECK(r3.assumptions.dielectric_sublayers.empty());
        CHECK(r3.assumptions.total_thermal_sheets == 1);
        CHECK(r3.cell_temp_c == r0.cell_temp_c);
    }
}

TEST_CASE("Assumptions JSON records sub-layer configuration, reference errors, and option validation",
          "[thermal_dc][item151]") {
    kr::ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, 20000.0, 10000.0};
    b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    b.tracks.push_back({"PWR", 0, {2000.0, 5000.0}, {18000.0, 5000.0}, 1000.0, "t1"});
    b.pads.push_back({"PWR", "J1", "1", 0, -1, -1, kr::Shape::rect(1000.0, 4000.0, 3000.0, 6000.0),
                      {2000.0, 5000.0}, 0.0, -1.0, "p1"});
    b.pads.push_back({"PWR", "J2", "1", 0, -1, -1, kr::Shape::rect(17000.0, 4000.0, 19000.0, 6000.0),
                      {18000.0, 5000.0}, 0.0, -1.0, "p2"});
    b.pad_currents.push_back({"PWR", "J1", "1", +1.5, 0.0});
    b.pad_currents.push_back({"PWR", "J2", "1", -1.5, std::nullopt});

    kr::ThermalDcOptions opt;
    opt.cell_size_um = 1000.0;
    opt.compute_bottlenecks = false;
    const auto rep = kr::solve_coupled_thermal_dc(b, opt);
    REQUIRE(rep.ok);
    REQUIRE(rep.converged);
    CHECK(rep.assumptions.max_dielectric_sublayers == 3);
    CHECK(rep.assumptions.dielectric_sublayer_threshold_um == Approx(400.0));
    CHECK(rep.assumptions.dielectric_sublayers == std::vector<int>{3});
    CHECK(rep.assumptions.total_thermal_sheets == 5);
    REQUIRE(rep.assumptions.dielectric_sublayer_reference.size() == 4);
    CHECK(rep.assumptions.dielectric_sublayer_reference[0].sublayers == 0);
    CHECK(rep.assumptions.dielectric_sublayer_reference[0].disc_error_pct == Approx(-14.601));
    CHECK(rep.assumptions.dielectric_sublayer_reference[3].sublayers == 3);
    CHECK(rep.assumptions.dielectric_sublayer_reference[3].disc_error_pct == Approx(-2.338));

    const std::string json = rep.to_json();
    CHECK_THAT(json, ContainsSubstring("\"max_dielectric_sublayers\": 3"));
    CHECK_THAT(json, ContainsSubstring("\"dielectric_sublayer_threshold_um\": 400"));
    CHECK_THAT(json, ContainsSubstring("\"dielectric_sublayers\": [3]"));
    CHECK_THAT(json, ContainsSubstring("\"total_thermal_sheets\": 5"));
    CHECK_THAT(json, ContainsSubstring("\"dielectric_sublayer_reference\": ["));
    CHECK_THAT(json, ContainsSubstring("\"disc_error_pct\": -14.601"));
    CHECK_THAT(json, ContainsSubstring("\"disc_error_pct\": -2.338"));
    CHECK(kr::solve_coupled_thermal_dc(b, opt).to_json() == json);

    // Validation guards reject invalid sub-layer parameters.
    {
        kr::ThermalDcOptions bad = opt;
        bad.max_dielectric_sublayers = -1;
        CHECK_FALSE(kr::solve_thermal_steady(b, bad).ok);
        bad.max_dielectric_sublayers = 17;
        CHECK_FALSE(kr::solve_thermal_steady(b, bad).ok);
        bad.max_dielectric_sublayers = 3;
        bad.dielectric_sublayer_threshold_um = 0.0;
        CHECK_FALSE(kr::solve_thermal_steady(b, bad).ok);
        bad.dielectric_sublayer_threshold_um = -50.0;
        CHECK_FALSE(kr::solve_thermal_steady(b, bad).ok);
        bad.dielectric_sublayer_threshold_um = std::numeric_limits<double>::quiet_NaN();
        CHECK_FALSE(kr::solve_thermal_steady(b, bad).ok);
        bad.dielectric_sublayer_threshold_um = std::numeric_limits<double>::infinity();
        CHECK_FALSE(kr::solve_thermal_steady(b, bad).ok);
    }
}

TEST_CASE("Dielectric sub-layers are 1t == 4t deterministic in the Item 49 place-route loop",
          "[thermal_dc][place_route_loop][item151]") {
    const std::string pcb_text = make_two_layer_loop_pcb();
    kr::PlaceRouteLoopOptions opt1;
    opt1.placement_mode = kr::PlacementMode::Missing;
    opt1.max_rounds = 2;
    opt1.threads = 1;
    opt1.write_back_pcb = false;
    opt1.thermal_placement_options.thermal_weight = 1.0;
    opt1.thermal_dc_options.cell_size_um = 1000.0;
    opt1.thermal_dc_options.geometric_multigrid = true;
    opt1.thermal_dc_options.max_dielectric_sublayers = 3;
    opt1.part_thermal_specs = {
        {"L1", 2.0, 25.0, std::nullopt, 5.0, std::nullopt, std::nullopt},
        {"C1", 0.0, 25.0, 120.0, 5.0, std::nullopt, std::nullopt},
    };

    kr::PlaceRouteLoopOptions opt4 = opt1;
    opt4.threads = 4;

    const auto r1 = kr::run_place_route_verify_loop_from_text(pcb_text, opt1);
    const auto r4 = kr::run_place_route_verify_loop_from_text(pcb_text, opt4);
    REQUIRE(r1.verdict == kr::LoopVerdict::Converged);
    REQUIRE(r4.verdict == kr::LoopVerdict::Converged);
    CHECK(kr::format_place_route_loop_json(r1) == kr::format_place_route_loop_json(r4));

    // Compare against disabled sub-layers: 3 sub-layers predict a higher (more conservative)
    // hotspot temperature on the thick 1.6 mm FR-4 board while keeping routes clean.
    kr::PlaceRouteLoopOptions opt0 = opt1;
    opt0.thermal_dc_options.max_dielectric_sublayers = 0;
    const auto r0 = kr::run_place_route_verify_loop_from_text(pcb_text, opt0);
    REQUIRE(r0.verdict == kr::LoopVerdict::Converged);
    REQUIRE(!r0.rounds.empty());
    REQUIRE(!r1.rounds.empty());
    CHECK(r1.rounds.back().max_copper_temp_c > r0.rounds.back().max_copper_temp_c + 20.0);
    CHECK(r1.rounds.back().connections_routed == r0.rounds.back().connections_routed);
    CHECK(r1.rounds.back().verifier_violations == 0);
}

TEST_CASE("Packages and surface films use the outer copper sheets",
          "[item151][thermal_sublayers][thermal_dc]") {
    kr::ThermalDcBoard board;
    board.domain_um = {0, 0, 20000, 20000};
    board.stackup = kr::ThermalDcStackup::make_uniform(2, 35, 1530);
    const kr::Box footprint{5000, 5000, 10000, 10000};
    for (int layer : {0, 1}) {
        const std::string ref = layer == 0 ? "U1" : "U2";
        board.pads.push_back({"GND", ref, "1", layer, -1, -1,
                              kr::Shape::rect(6000, 6000, 9000, 9000), {7500, 7500}, 0, -1, ref});
        kr::PartHeatSource part{ref, layer, footprint, layer == 0 ? 0.1 : 0.4};
        part.package.theta_jb_c_per_w = 12;
        part.package.theta_jc_c_per_w = 4;
        board.heat_sources.push_back(part);
    }

    kr::ThermalDcOptions opt;
    opt.cell_size_um = 5000;
    opt.pcg_rtol = 1e-12;
    opt.geometric_multigrid = true;
    opt.thermal_edits = {{"half load", kr::ThermalPartLoad{"U2", 0.2}}};
    for (double speed : {0.0, 2.0}) {
        CAPTURE(speed);
        opt.surface_loss = kr::NaturalSurfaceLoss{kr::BoardOrientation::TopUp, 0.9, 10, speed};
        const auto rep = kr::solve_coupled_thermal_dc(board, opt);
        INFO(rep.error);
        REQUIRE(rep.ok);
        const auto& r = rep.thermal_result;
        REQUIRE(r.assumptions.total_thermal_sheets == 5);
        REQUIRE(r.cell_temp_c.size() == 32);
        REQUIRE(r.packages.size() == 2);
        REQUIRE(r.assumptions.surface_loss);
        const auto& loss = *r.assumptions.surface_loss;
        CHECK(r.energy_balance_rel_err < 1e-9);
        CHECK(r.temp_at(1, 1, 1) > r.temp_at(0, 1, 1));
        for (int layer : {0, 1}) {
            const auto& pkg = r.packages[layer];
            REQUIRE(pkg.junction_rise_c);
            REQUIRE(pkg.case_rise_c);
            const double pad = r.temp_at(layer, 1, 1) - board.materials.ambient_c;
            CHECK(*pkg.junction_rise_c - pad == Approx(12 * pkg.to_board_w).margin(1e-9));
            CHECK(*pkg.junction_rise_c - *pkg.case_rise_c == Approx(4 * pkg.to_air_w).margin(1e-9));
            CHECK(pkg.to_board_w + pkg.to_air_w == Approx(board.heat_sources[layer].power_w).margin(1e-9));
            const auto& film = layer == 0 ? loss.top : loss.bottom;
            CHECK(pkg.to_air_w == Approx(25e-6 * film.total_w_m2k() * *pkg.case_rise_c).margin(1e-9));
            const auto first = r.cell_temp_c.begin() + layer * 16;
            const double mean = std::accumulate(first, first + 16, 0.0) / 16;
            CHECK(film.temperature_c == Approx(mean).margin(1e-6));
            const double rad = layer == 0 ? r.q_rad_top_w : r.q_rad_bot_w;
            CHECK(rad == Approx(400e-6 * film.radiation_w_m2k * (mean - board.materials.ambient_c)).margin(1e-9));
        }
        if (speed > 0) {
            REQUIRE(r.assumptions.forced_air);
            CHECK(r.assumptions.forced_air->q_air_top_w == Approx(r.q_conv_top_w).margin(1e-9));
            CHECK(r.assumptions.forced_air->q_air_bot_w == Approx(r.q_conv_bot_w).margin(1e-9));
        }
        REQUIRE(rep.analysis);
        INFO(rep.analysis->error);
        REQUIRE(rep.analysis->error.empty());
        REQUIRE(rep.analysis->paths.size() == 2);
        for (const auto& path : rep.analysis->paths) {
            CHECK(path.laminate_w > 0);
            CHECK(path.face_w > 0);
            CHECK(path.lateral_w + path.laminate_w + path.barrel_w + path.face_w + path.fixed_w ==
                  Approx(path.power_w).margin(1e-9));
        }
        REQUIRE(rep.analysis->scenarios.size() == 1);
        const auto& changes = rep.analysis->scenarios.front().parts;
        REQUIRE(changes.size() == 2);
        auto edited = board;
        edited.heat_sources.back().power_w = 0.2;
        const auto trial = kr::solve_thermal_steady(edited, opt);
        REQUIRE(trial.ok);
        CHECK(changes.back().max_delta_c < 0);
        CHECK(changes.back().max_delta_c == Approx(trial.temp_at(1, 1, 1) - r.temp_at(1, 1, 1)).margin(1e-8));
    }
}

TEST_CASE("A bottom contact retains the full resistance of the laminate",
          "[item151][thermal_sublayers][thermal_contacts]") {
    kr::ThermalDcBoard board;
    board.domain_um = {0, 0, 10000, 10000};
    board.stackup = kr::ThermalDcStackup::make_uniform(2, 35, 1530);
    board.materials.film_coeff_top_w_m2k = 0;
    board.materials.film_coeff_bot_w_m2k = 10;
    board.heat_sources.push_back({"U1", 0, board.domain_um, 1.0});
    kr::ThermalDcOptions opt;
    opt.cell_size_um = 10000;
    opt.pcg_rtol = 1e-12;
    auto& cfg = opt.thermal_contacts.emplace(kr::make_documented_chassis_contact_config(board.domain_um, 1, true));
    cfg.compare_without_sink = false;
    const double resistance = (1530e-6 / board.materials.fr4_k_through_w_mk +
                               35e-6 / board.materials.copper_k_w_mk) / 1e-4;
    for (auto kind : {kr::ThermalSinkKind::LumpedChassis, kr::ThermalSinkKind::RatedHeatsink}) {
        cfg.sinks.front().kind = kind;
        for (int count : {0, 1, 2, 3}) {
            CAPTURE(count);
            opt.max_dielectric_sublayers = count;
            const auto r = kr::solve_thermal_steady(board, opt);
            INFO(r.error);
            REQUIRE(r.ok);
            REQUIRE(r.contacts_report);
            CHECK(r.assumptions.total_thermal_sheets == count + 2);
            CHECK(r.energy_balance_rel_err < 1e-9);
            CHECK(std::abs(r.q_conv_bot_w) < 1e-14);
            CHECK(r.q_sink_w == Approx(1).margin(1e-9));
            CHECK(r.temp_at(1, 0, 0) == Approx(40 + 2.5 + 0.001 / (1.5 * 1e-4)).margin(1e-9));
            CHECK(r.temp_at(0, 0, 0) - r.temp_at(1, 0, 0) == Approx(resistance).margin(1e-9));
        }
    }
}
