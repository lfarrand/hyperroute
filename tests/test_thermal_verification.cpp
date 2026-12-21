// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_dc.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <vector>

namespace {

kr::ThermalSolveResult solve(const kr::ThermalDcBoard& board, double pitch_um,
                             const std::vector<double>& power, double watts = 1.0) {
    kr::ThermalDcOptions options;
    options.cell_size_um = pitch_um;
    options.geometric_multigrid = true;
    auto result = kr::solve_thermal_steady(board, options, &power);
    CAPTURE(pitch_um, result.error, result.pcg_rel_residual);
    REQUIRE(result.ok);
    REQUIRE(result.assumptions.cell_size_um == pitch_um);
    REQUIRE(result.pcg_rel_residual <= options.pcg_rtol);
    REQUIRE(std::abs(result.q_in_w - watts) < 1e-12);
    REQUIRE(result.energy_balance_rel_err <= options.pcg_rtol);
    return result;
}

struct Plate {
    double top_mean, bottom_mean, top_peak, bottom_peak;
};

Plate plate(int pitch_um, double through_k) {
    kr::ThermalDcBoard board;
    board.domain_um = {0, 0, 60000, 60000};
    board.stackup = kr::ThermalDcStackup::make_uniform(2, 35, 1500);
    board.materials.fr4_k_through_w_mk = through_k;
    board.materials.fr4_k_inplane_w_mk = 0.81;
    board.materials.copper_k_w_mk = 400;
    board.materials.film_coeff_w_m2k = 10;
    for (int layer : {0, 1}) {
        board.pours.push_back({"plane", layer, {{0, 0}, {60000, 0}, {60000, 60000}, {0, 60000}},
                               {}, "foil"});
    }

    // Integrate the overlap. At 1 mm the edges of the patch bisect cells.
    const int n = 60000 / pitch_um;
    std::vector<double> power(2 * n * n);
    auto overlap = [pitch_um](int i) {
        return std::max(0, std::min((i + 1) * pitch_um, 32500) - std::max(i * pitch_um, 27500));
    };
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            power[y * n + x] = overlap(x) * overlap(y) / 25e6;

    const auto r = solve(board, pitch_um, power);
    REQUIRE(r.cell_temp_c.size() == power.size());
    const auto begin = r.cell_temp_c.begin();
    const auto middle = begin + n * n;
    const auto end = r.cell_temp_c.end();
    const double ambient = board.materials.ambient_c;
    return {std::accumulate(begin, middle, 0.0) / (n * n) - ambient,
            std::accumulate(middle, end, 0.0) / (n * n) - ambient,
            *std::max_element(begin, middle) - ambient, *std::max_element(middle, end) - ambient};
}

// Use the same radial basis for the source flux and for the average over the source.
// The insulated rim requires J1(lambda R) = 0. The constant mode carries all net heat.
double disc_series(int modes) {
    constexpr double radius = 0.020, source = 0.001, depth = 0.0016;
    constexpr double k = 1, h = 10, pi = std::numbers::pi;
    // libc++ does not provide the C++17 special functions on all supported systems.
#ifdef _WIN32
    const auto bessel0 = [](double x) { return _j0(x); };
    const auto bessel1 = [](double x) { return _j1(x); };
#else
    const auto bessel0 = [](double x) { return ::j0(x); };
    const auto bessel1 = [](double x) { return ::j1(x); };
#endif
    double sum = depth / k + 1 / h;
    for (int n = 1; n <= modes; ++n) {
        double lo = n * pi, hi = (n + 0.5) * pi;
        const bool positive = bessel1(lo) > 0;
        for (int i = 0; i < 42; ++i) {
            const double mid = (lo + hi) / 2;
            if ((bessel1(mid) > 0) == positive)
                lo = mid;
            else
                hi = mid;
        }
        const double root = (lo + hi) / 2;
        const double lambda = root / radius;
        const double x = lambda * source;
        const double weight = 2 * bessel1(x) / (x * bessel0(root));
        const double t = std::tanh(lambda * depth);
        sum += weight * weight * (1 + h * t / (k * lambda)) / (h + k * lambda * t);
    }
    return sum / (pi * radius * radius);
}

double disc(int pitch_um) {
    kr::ThermalDcBoard board;
    board.domain_um = {-20000, -20000, 20000, 20000};
    // No copper. The two surface nodes need positive thickness. Use 1 nm each.
    board.stackup = kr::ThermalDcStackup::make_uniform(2, 0.001, 1600);
    board.materials.fr4_k_inplane_w_mk = 1;
    board.materials.fr4_k_through_w_mk = 1;
    board.materials.copper_k_w_mk = 1;
    board.materials.film_coeff_top_w_m2k = 0;
    board.materials.film_coeff_bot_w_m2k = 10;
    for (int i = 0; i < 256; ++i) {
        const double angle = 2 * std::numbers::pi * i / 256;
        board.thermal_outline_um.push_back({20000 * std::cos(angle), 20000 * std::sin(angle)});
    }

    // Use the same area weights to distribute the watt and to sample the source.
    const int n = 40000 / pitch_um;
    REQUIRE(1000 % pitch_um == 0);
    const int cells = 1000 / pitch_um;
    std::vector<double> power(2 * n * n);
    for (int y = -cells; y < cells; ++y) {
        for (int x = -cells; x < cells; ++x) {
            for (int j = 0; j < 32; ++j) {
                for (int i = 0; i < 32; ++i) {
                    const double dx = (x + (i + 0.5) / 32) * pitch_um;
                    const double dy = (y + (j + 0.5) / 32) * pitch_um;
                    if (dx * dx + dy * dy <= 1e6)
                        power[(y + n / 2) * n + x + n / 2] += 1;
                }
            }
        }
    }
    const double total = std::accumulate(power.begin(), power.end(), 0.0);
    for (auto& q : power) q /= total;
    const auto r = solve(board, pitch_um, power);
    REQUIRE(r.cell_temp_c.size() == power.size());
    REQUIRE(r.q_conv_top_w == 0);
    REQUIRE(std::abs(r.q_conv_bot_w - 1) < 1e-8);
    return std::inner_product(power.begin(), power.end(), r.cell_temp_c.begin(), 0.0)
           - board.materials.ambient_c;
}

}  // namespace

TEST_CASE("Both faces of the two-layer plate balance the applied watt", "[thermal_dc][item150]") {
    // H(Tt + Tb) = 1 and G(Tt - Tb) = H Tb. Include both half foils in series.
    constexpr double h = 10 * 0.06 * 0.06;
    constexpr double g = 0.06 * 0.06 / (0.0015 / 0.29 + 35e-6 / 400);
    constexpr double bottom = g / (h * (h + 2 * g));
    constexpr double top = 1 / h - bottom;
    for (int pitch : {1000, 500, 250}) {
        const auto r = plate(pitch, 0.29);
        CAPTURE(pitch, r.top_mean, r.bottom_mean, r.top_peak, r.bottom_peak);
        CHECK(std::abs(r.top_mean - top) < 1e-6);
        CHECK(std::abs(r.bottom_mean - bottom) < 1e-6);
        CHECK(std::abs(r.top_peak - 34.14) < 0.05 * 34.14);
        CHECK(std::abs(r.bottom_peak - 18.20) < 0.05 * 18.20);
    }
    // A tenfold error can conserve the watt but must fail the bottom peak check.
    CHECK(std::abs(plate(1000, 0.029).bottom_peak - 18.20) > 0.05 * 18.20);
}

TEST_CASE("A small source on a thick disc tests spreading through the laminate", "[thermal_dc][item150]") {
    const double exact = disc_series(4096);
    CAPTURE(exact);
    REQUIRE(std::abs(exact - 427.2) < 0.05);
    REQUIRE(std::abs(exact - disc_series(2048)) < 0.005);
    for (int pitch : {250, 125, 100}) {
        const double rise = disc(pitch);
        const double error = (rise - exact) / exact;
        CAPTURE(pitch, rise, error);
        CHECK(std::abs(error) < 0.15);
    }
}

TEST_CASE("Uniform trace heating agrees with the FieldCraft probes", "[thermal_dc][item150]") {
    // FieldCraft v0.9.1. Reproduce the finest mesh with the item 150 fieldcraft.py script.
    constexpr double reference[] = {63.49678568, 63.69169371, 63.83919275, 63.93742217, 63.98650241,
                                    63.98650241, 63.93742217, 63.83919275, 63.69169371, 63.49678568};
    constexpr double watts = 2 * 2 * 1.724e-8 * 0.010 / (0.001 * 35e-6);
    kr::ThermalDcBoard board;
    board.domain_um = {0, 0, 20000, 1000};
    board.stackup = kr::ThermalDcStackup::make_uniform(1, 35, 200);
    board.stackup.single_layer_substrate_um = 200;
    board.materials.fr4_k_through_w_mk = 0.29;
    board.materials.fr4_k_inplane_w_mk = 0.81;
    board.materials.copper_k_w_mk = 400;
    board.materials.film_coeff_w_m2k = 10;
    board.materials.ambient_c = 25;
    board.pours.push_back({"strip", 0, {{5000, 0}, {15000, 0}, {15000, 1000}, {5000, 1000}},
                           {}, "strip"});

    for (int scale : {1, 2, 4}) {
        const int nx = 80 * scale, ny = 4 * scale;
        std::vector<double> power(nx * ny);
        for (int y = 0; y < ny; ++y)
            for (int x = nx / 4; x < 3 * nx / 4; ++x)
                power[y * nx + x] = watts / (nx / 2 * ny);
        const auto r = solve(board, 250.0 / scale, power, watts);
        REQUIRE(r.assumptions.nx == nx);
        REQUIRE(r.assumptions.ny == ny);
        CAPTURE(scale, r.q_in_w, r.q_out_w);
        // Each probe is at the corner of four cells. Interpolate to the centre line.
        for (int i = 0; i < 10; ++i) {
            const int x = (22 + 4 * i) * scale, y = ny / 2;
            const double rise = (r.temp_at(0, x - 1, y - 1) + r.temp_at(0, x, y - 1)
                               + r.temp_at(0, x - 1, y) + r.temp_at(0, x, y)) / 4 - board.materials.ambient_c;
            const double delta = rise - reference[i];
            CAPTURE(i, rise, delta);
            CHECK(std::abs(delta) <= 0.05 * reference[i]);
        }
    }
}
