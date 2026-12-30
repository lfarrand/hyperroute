// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/board_reliability_mech.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace {

using Catch::Approx;
using namespace kr;
using Screen = BoardMechReliabilityScreener;
using Status = MechVerdict;

MechPart bga() {
    MechPart p;
    p.reference = "U1";
    p.package = MechPackage::BGA;
    p.x_mm = 80;
    p.y_mm = 50;
    p.length_mm = 40;
    p.width_mm = 30;
    p.mass_g = 10;
    p.cte_ppm_k = 2;
    p.solder_height_mm = 0.45;
    p.dnp_mm = 20;
    p.alloy = MechAlloy::SAC305;
    return p;
}

MechBoard fixture() {
    MechBoard b;
    b.a_mm = 160;
    b.b_mm = 100;
    b.bare_mass_g = 40;
    b.mount = MechMount::simply_supported_4_edges;
    b.layers = {{1.6, {20, 0.3, 12, {}, {}, {}}}};
    b.reflow_c = 245;
    b.parts = {bga()};
    return b;
}

MechMission mission() {
    MechMission m;
    m.asd_g2_hz = 0.1;
    m.cold_c = -40;
    m.hot_c = 85;
    m.dwell_min = 10;
    m.target_cycles = 1000;
    return m;
}

TEST_CASE("Free expansion and mirror symmetry cancel odd laminate moments", "[mech671]") {
    auto b = fixture();
    const auto w = Screen::screen(b, mission()).warpage;
    REQUIRE(w.verdict == Status::PASS);
    CHECK(w.midplane_strain[0] == Approx(12e-6 * 220));
    CHECK(w.midplane_strain[1] == Approx(w.midplane_strain[0]));
    CHECK(w.midplane_strain[2] == 0);
    CHECK(w.a_n_m[0][0] == Approx(20e9 * 0.0016 / 0.91));
    CHECK(w.a_n_m[0][1] == Approx(0.3 * w.a_n_m[0][0]));
    CHECK(w.a_n_m[2][2] == Approx(20e9 * 0.0016 / 2.6));
    CHECK(w.d_nm[0][0] == Approx(7.5018315018315));
    CHECK(w.relaxed_d_nm == w.d_nm);
    CHECK(w.top_cte_ppm_k[0] == Approx(12));

    const MechLayer foil{0.035, b.layers.front().matrix, 0.7};
    b.layers = {foil, b.layers.front(), foil};
    const auto mirror = Screen::screen(b, mission()).warpage;
    REQUIRE(mirror.verdict == Status::PASS);
    CHECK(mirror.b_n == MechMatrix{});
    CHECK(mirror.curvature_per_m == MechVector{});
    CHECK(mirror.bow_percent == 0);
    CHECK(mirror.twist_percent == 0);
    CHECK(mirror.a_n_m[0][0] == Approx(w.a_n_m[0][0] +
          0.00007 * (0.7 * 110e9 / (1 - 0.34 * 0.34) + 0.3 * 20e9 / 0.91)));
    b.layers.front().copper_fill = 0.1;
    CHECK(Screen::screen(b, mission()).warpage.bow_percent > 0);
}

TEST_CASE("Bonded equal-stiffness plies and unbalanced foil screen against IPC geometry", "[mech671]") {
    auto b = fixture();
    b.layers[0].thickness_mm = 0.8;
    b.layers.push_back(b.layers.front());
    b.layers.back().matrix.cte_ppm_k = 18;
    // Equal halves give k = 3 delta_alpha delta_T / (2 h).
    const auto strip = Screen::screen(b, mission()).warpage;
    CHECK(strip.curvature_per_m[0] == Approx(1.5 * 6e-6 * 220 / 0.0016));
    CHECK(strip.curvature_per_m[1] == Approx(strip.curvature_per_m[0]));
    CHECK(strip.top_cte_ppm_k[0] == Approx(19.5));
    CHECK(strip.bottom_cte_ppm_k[0] == Approx(10.5));

    b = fixture();
    b.layers.push_back({0.07, {}, 1});
    const auto w = Screen::screen(b, mission()).warpage;
    REQUIRE(w.verdict == Status::FAIL);
    CHECK(w.b_n[0][0] > 0);
    CHECK(w.relaxed_d_nm[0][0] < w.d_nm[0][0]);
    CHECK(w.bow_percent == Approx(0.9884319585));
    CHECK(w.limit_percent == 0.75);
    std::reverse(b.layers.begin(), b.layers.end());
    b.smt = false;
    const auto reversed = Screen::screen(b, mission()).warpage;
    CHECK(reversed.verdict == Status::PASS);
    CHECK(reversed.limit_percent == 1.5);
    CHECK(reversed.curvature_per_m[0] == Approx(-w.curvature_per_m[0]));
    CHECK(reversed.b_n[0][0] == Approx(-w.b_n[0][0]));
    CHECK(reversed.bow_percent == Approx(w.bow_percent));
}

TEST_CASE("Interface orientation, rotated orthotropy and enclosure uncertainty", "[mech671]") {
    auto b = fixture();
    b.reflow_c.reset();
    b.interface_c = {25, 65};
    b.clearance_mm = 1.4;
    b.uncertainty_mm = 0.1;
    const auto w = Screen::screen(b, mission()).warpage;
    REQUIRE(w.verdict == Status::FAIL);
    CHECK(w.curvature_per_m[0] == Approx(0.3));
    CHECK(w.bow_percent == Approx(0.6));
    CHECK(w.displacement_bound_mm == Approx(1.435));
    REQUIRE(w.clearance_margin_mm);
    CHECK(*w.clearance_margin_mm == Approx(-0.035));
    b.uncertainty_mm = 0;
    std::reverse(b.interface_c.begin(), b.interface_c.end());
    const auto reverse = Screen::screen(b, mission()).warpage;
    CHECK(reverse.verdict == Status::PASS);
    CHECK(reverse.curvature_per_m[1] == Approx(-0.3));

    b.clearance_mm.reset();
    b.layers[0].matrix = {30, 0.2, -15, 15, 6, 15};
    b.layers[0].angle_deg = 45;
    const auto twist = Screen::screen(b, mission()).warpage;
    REQUIRE(twist.verdict == Status::FAIL);
    CHECK(twist.bow_percent < 1e-12);
    CHECK(twist.curvature_per_m[2] == Approx(0.75));
    CHECK(twist.twist_percent == Approx(100 * 0.75 * 0.16 * 0.1 / (4 * std::hypot(0.16, 0.1))));
    b.layers[0].angle_deg = -45;
    CHECK(Screen::screen(b, mission()).warpage.curvature_per_m[2] == Approx(-0.75));
}

TEST_CASE("Navier plate, beam modes, Miles response and inch-based deflection limit", "[mech671]") {
    auto b = fixture();
    auto m = mission();
    const auto r = Screen::screen(b, m);
    CHECK(r.screening_model_only);
    CHECK(r.warpage.screening_model_only);
    CHECK(r.modes.screening_model_only);
    REQUIRE(r.parts.size() == 1);
    CHECK(r.parts[0].screening_model_only);
    CHECK(r.modes.total_mass_g == 50);
    CHECK(r.modes.fundamental_hz == Approx(338.4453499281));
    CHECK(r.modes.second_hz == Approx(338.4453499281 * (4 * 100 + 256) / (100 + 256)));
    CHECK(r.modes.q == Approx(std::sqrt(338.4453499281)));
    CHECK(r.modes.z_3sigma_mm == Approx(0.20346112557));
    CHECK(r.parts[0].position_factor == Approx(1));
    REQUIRE(r.parts[0].z_max_mm);
    CHECK(*r.parts[0].z_max_mm == Approx(0.15903225927));
    CHECK(r.parts[0].vibration == Status::FAIL);
    CHECK(r.parts[0].peak_pad_strain[0] == Approx(0.8 * 0.20346112557 * std::pow(std::numbers::pi / 160, 2)));
    CHECK(r.verdict == Status::FAIL);
    m.asd_g2_hz.reset();
    m.g_rms = 10;
    m.band_high_hz = 1000;
    CHECK(Screen::screen(b, m).modes.z_3sigma_mm == Approx(r.modes.z_3sigma_mm));
    m.q = r.modes.q / 4;
    CHECK(Screen::screen(b, m).modes.z_3sigma_mm == Approx(r.modes.z_3sigma_mm / 2));
    b.parts[0].mass_g = 160;
    CHECK(Screen::screen(b, m).modes.fundamental_hz == Approx(r.modes.fundamental_hz / 2));
    b.mount = MechMount::simply_supported_strip;
    const auto beam = Screen::screen(b, m);
    const double ei = 20e9 * 0.1 * std::pow(0.0016, 3) / 12;
    const double f = std::numbers::pi / (2 * 0.16 * 0.16) * std::sqrt(ei / (0.2 / 0.16));
    CHECK(beam.modes.fundamental_hz == Approx(f));
    CHECK(beam.modes.second_hz == Approx(4 * f));
    CHECK(beam.parts[0].position_factor == Approx(1));
}

TEST_CASE("Grid posts lower local vibration response and shorten plate spans", "[mech671]") {
    auto b = fixture();
    b.mount = MechMount::clamped_corners;
    auto m = mission();
    m.asd_g2_hz = 2;
    const auto corner = Screen::screen(b, m);
    REQUIRE(corner.modes.fundamental_hz > 0);
    CHECK(corner.modes.second_hz > corner.modes.fundamental_hz);
    CHECK(corner.parts[0].vibration == Status::FAIL);
    b.mount = MechMount::standoff_grid;
    b.bays_x = b.bays_y = 2;
    b.parts[0].x_mm = 40;
    b.parts[0].y_mm = 25;
    const auto centre = Screen::screen(b, m);
    CHECK(centre.modes.fundamental_hz == Approx(4 * corner.modes.fundamental_hz));
    CHECK(centre.parts[0].vibration == Status::FAIL);
    CHECK(centre.parts[0].position_factor == Approx(1));
    b.parts[0].x_mm = 78;
    b.parts[0].y_mm = 48;
    const auto near = Screen::screen(b, m);
    CHECK(near.parts[0].position_factor < 0.02);
    CHECK(near.parts[0].vibration == Status::PASS);
    CHECK(near.parts[0].z_max_mm > centre.parts[0].z_max_mm);
    b.parts[0] = bga();
    const auto post = Screen::screen(b, m);
    CHECK(post.parts[0].position_factor == 0);
    CHECK_FALSE(post.parts[0].z_max_mm);
    CHECK(post.parts[0].vibration == Status::PASS);
    CHECK(post.parts[0].peak_pad_strain[0] != 0);
    b.bays_x = 4;
    CHECK(Screen::screen(b, m).modes.fundamental_hz > centre.modes.fundamental_hz);
}

TEST_CASE("Coffin-Manson median and Weibull lower tail vary with joint geometry", "[mech671]") {
    auto b = fixture();
    auto m = mission();
    const auto large = Screen::screen(b, m).parts.at(0);
    REQUIRE(large.fatigue == Status::FAIL);
    CHECK(large.delta_cte_ppm_k == Approx(10));
    CHECK(large.delta_gamma == Approx(0.05555555556));
    REQUIRE(large.n63);
    REQUIRE(large.n1_percent);
    CHECK(*large.n63 == Approx(137.09363659));
    CHECK(*large.n1_percent == Approx(29.58540293));
    m.target_cycles = 100;
    CHECK(Screen::screen(b, m).parts[0].fatigue == Status::FAIL);
    auto& p = b.parts[0];
    p.dnp_mm = 1;
    m.target_cycles = 1000;
    const auto small = Screen::screen(b, m).parts.at(0);
    CHECK(small.delta_gamma == Approx(large.delta_gamma / 20));
    CHECK(small.fatigue == Status::PASS);
    CHECK(small.n1_percent > large.n63);
    m.dwell_min = 60;
    CHECK(Screen::screen(b, m).parts[0].n1_percent < small.n1_percent);
    p.alloy = MechAlloy::SnPb;
    m.dwell_min = 10;
    CHECK(Screen::screen(b, m).parts[0].n63 > small.n63);
    p.solder_height_mm *= 2;
    CHECK(Screen::screen(b, m).parts[0].delta_gamma == Approx(small.delta_gamma / 2));
    p.cte_ppm_k = 12;
    const auto matched = Screen::screen(b, m).parts.at(0);
    CHECK(matched.delta_gamma == 0);
    CHECK_FALSE(matched.n63);
    CHECK_FALSE(matched.n1_percent);
    CHECK(matched.fatigue == Status::PASS);
    b.layers.push_back({0.07, {}, 1});
    const auto top = Screen::screen(b, m);
    p.bottom = true;
    const auto bottom = Screen::screen(b, m);
    CHECK(top.parts[0].delta_gamma > bottom.parts[0].delta_gamma);
}

TEST_CASE("Small packages use footprint diagonal and package-specific limits", "[mech671]") {
    auto b = fixture();
    auto& p = b.parts[0];
    p.length_mm = 2;
    p.width_mm = 1.5;
    p.dnp_mm.reset();
    p.cte_ppm_k = 10;
    for (const auto package : {MechPackage::QFN, MechPackage::LQFP, MechPackage::MLCC_0805,
                               MechPackage::MLCC_1206, MechPackage::DIP}) {
        p.package = package;
        const auto report = Screen::screen(b, mission());
        CHECK(report.verdict == Status::PASS);
        CHECK(report.parts[0].dnp_mm == Approx(1.25));
        CHECK(report.parts[0].reference == "U1");
        CHECK(report.parts[0].n1_percent > mission().target_cycles);
    }
}

TEST_CASE("Shell refinement retains heavy part, supports and pad peak ranking", "[mech671]") {
    auto b = fixture();
    b.parts[0].x_mm = 77;
    b.parts.push_back(bga());
    b.parts[1].reference = "U2";
    b.parts[1].x_mm = 22;
    b.parts[1].y_mm = 18;
    b.parts[1].mass_g = 1;
    const auto r = Screen::screen(b, mission());
    double previous_error = 1;
    for (unsigned n : {4U, 8U, 16U, 32U}) {
        const auto mesh = Screen::mesh(b, n);
        REQUIRE(mesh);
        CHECK(mesh->board.parts[0].mass_g == 10);
        CHECK(std::count(mesh->x_mm.begin(), mesh->x_mm.end(), 77) == 1);
        CHECK(mesh->supported.size() == mesh->x_mm.size() * mesh->y_mm.size());
        CHECK(mesh->supported.front());
        // Independently recover x curvature from neighbouring nodal deflections
        // on this nonuniform grid, then check peak ranking and convergence.
        const auto strain = [&](const MechPart& part) {
            const auto& xs = mesh->x_mm;
            const auto it = std::find(xs.begin(), xs.end(), *part.x_mm);
            REQUIRE(it != xs.begin());
            REQUIRE(it < xs.end() - 1);
            const auto z = [&](double x) {
                return r.modes.z_3sigma_mm * std::sin(std::numbers::pi * x / b.a_mm) *
                       std::sin(std::numbers::pi * *part.y_mm / b.b_mm);
            };
            const double lo = (z(*it) - z(it[-1])) / (*it - it[-1]);
            const double hi = (z(it[1]) - z(*it)) / (it[1] - *it);
            return r.warpage.thickness_mm * (lo - hi) / (it[1] - it[-1]);
        };
        const double peak = strain(b.parts[0]);
        CHECK(peak > strain(b.parts[1]));
        const double error = std::abs(peak / r.parts[0].peak_pad_strain[0] - 1);
        CHECK(error < previous_error);
        previous_error = error;
    }
    CHECK(previous_error < 0.005);
    b.mount = MechMount::standoff_grid;
    b.bays_x = b.bays_y = 2;
    const auto grid = Screen::mesh(b, 4);
    REQUIRE(grid);
    CHECK(std::count(grid->supported.begin(), grid->supported.end(), true) == 9);
    b.mount = MechMount::simply_supported_strip;
    const auto beam = Screen::mesh(b, 4);
    REQUIRE(beam);
    CHECK(std::count(beam->supported.begin(), beam->supported.end(), true) ==
          static_cast<int>(2 * beam->y_mm.size()));
    CHECK_FALSE(Screen::mesh(b, 0));
    CHECK_FALSE(Screen::mesh(b, 2049));
    CHECK_FALSE(Screen::mesh(b, 2048));
    b.parts[0].mass_g.reset();
    CHECK_FALSE(Screen::mesh(b, 4));
}

TEST_CASE("Incomplete support, temperature and material evidence fails closed", "[mech671]") {
    auto b = fixture();
    auto& l = b.layers[0];
    SECTION("absent stack") { b.layers.clear(); }
    SECTION("missing modulus") { l.matrix.e_gpa = 0; }
    SECTION("missing Poisson ratio") { l.matrix.nu.reset(); }
    SECTION("missing expansion") { l.matrix.cte_ppm_k.reset(); }
    SECTION("partial axes") { l.matrix.ey_gpa = 5; }
    SECTION("bad shear") { l.matrix = {10, 0.3, 12, 10, -1, 10}; }
    SECTION("unstable material") { l.matrix.nu = 0.6; }
    SECTION("bad fraction") { l.copper_fill = 1.01; }
    SECTION("missing copper data") { l.copper_fill = 0.5; b.copper.cte_ppm_k.reset(); }
    SECTION("zero thickness") { l.thickness_mm = 0; }
    SECTION("overflow") { l.thickness_mm = 1e300; }
    SECTION("zero length") { b.a_mm = 0; }
    SECTION("missing supports") { b.mount = MechMount::unknown; }
    SECTION("missing spacing") { b.mount = MechMount::standoff_grid; }
    SECTION("missing profile") { b.reflow_c.reset(); }
    SECTION("two profiles") { b.interface_c = {0, 100}; }
    SECTION("invalid gradient") { b.reflow_c.reset(); b.interface_c = {0, std::nan("")}; }
    SECTION("invalid margin") { b.clearance_mm = -1; }
    const auto r = Screen::screen(b, mission());
    CHECK(r.verdict == Status::UNASSESSED);
    CHECK(r.warpage.verdict == Status::UNASSESSED);
    CHECK(r.modes.verdict == Status::UNASSESSED);
    REQUIRE(r.parts.size() == 1);
    CHECK(r.parts[0].vibration == Status::UNASSESSED);
    CHECK(r.parts[0].fatigue == Status::UNASSESSED);
    CHECK_FALSE(Screen::mesh(b, 8));
}

TEST_CASE("Partial evidence never clears the assembly", "[mech671]") {
    auto b = fixture();
    auto& p = b.parts[0];
    auto m = mission();
    SECTION("unknown body") { p.package = MechPackage::unknown; }
    SECTION("missing length") { p.length_mm = 0; }
    SECTION("missing width") { p.width_mm = std::numeric_limits<double>::infinity(); }
    SECTION("missing board mass") { b.bare_mass_g = 0; }
    SECTION("missing part mass") { p.mass_g.reset(); }
    SECTION("missing position") { p.x_mm.reset(); }
    SECTION("out of bounds") { p.y_mm = 101; }
    SECTION("missing package expansion") { p.cte_ppm_k.reset(); }
    SECTION("missing alloy") { p.alloy = MechAlloy::unknown; }
    SECTION("outside package") { p.dnp_mm = 26; }
    SECTION("missing height") { p.solder_height_mm = 0; }
    SECTION("inconsistent dwell") { m.dwell_min = 1e-15; }
    SECTION("invalid Weibull shape") { m.weibull_shape = 0; }
    SECTION("non-finite quantile") { m.weibull_shape = 1e-12; }
    SECTION("missing spectrum") { m.asd_g2_hz.reset(); }
    SECTION("invalid spectral density") { m.asd_g2_hz = -1; }
    SECTION("ambiguous vibration") { m.g_rms = 1; }
    SECTION("out of band") { m.asd_g2_hz.reset(); m.g_rms = 2; m.band_high_hz = 200; }
    SECTION("bad Q") { m.q = 0; }
    const auto r = Screen::screen(b, m);
    CHECK(r.verdict == Status::UNASSESSED);
    CHECK(r.parts[0].verdict == Status::UNASSESSED);
    if (!m.asd_g2_hz) {
        CHECK(r.modes.fundamental_hz > 0);
        CHECK(r.parts[0].vibration == Status::UNASSESSED);
        CHECK(r.parts[0].fatigue == Status::FAIL);
    }
    if (!p.length_mm || !std::isfinite(p.width_mm)) {
        CHECK(r.parts[0].vibration == Status::UNASSESSED);
        CHECK(r.parts[0].fatigue == Status::UNASSESSED);
    }
}

} // namespace
