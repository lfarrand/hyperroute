// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_dc.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace {

kr::ThermalSolveResult solve(const kr::ThermalDcBoard& board, int pitch_um,
                             const std::vector<double>& power) {
    kr::ThermalDcOptions options;
    options.cell_size_um = pitch_um;
    options.geometric_multigrid = true;
    auto result = kr::solve_thermal_steady(board, options, &power);
    CAPTURE(pitch_um, result.error, result.pcg_rel_residual);
    REQUIRE(result.ok);
    REQUIRE(result.assumptions.cell_size_um == pitch_um);
    REQUIRE(result.pcg_rel_residual <= options.pcg_rtol);
    REQUIRE(std::abs(result.q_in_w - 1.0) < 1e-12);
    REQUIRE(result.energy_balance_rel_err < 1e-8);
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
    const auto begin = r.cell_temp_c.begin();
    const auto middle = begin + n * n;
    const auto end = r.cell_temp_c.end();
    const double ambient = board.materials.ambient_c;
    return {std::accumulate(begin, middle, 0.0) / (n * n) - ambient,
            std::accumulate(middle, end, 0.0) / (n * n) - ambient,
            *std::max_element(begin, middle) - ambient, *std::max_element(middle, end) - ambient};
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
