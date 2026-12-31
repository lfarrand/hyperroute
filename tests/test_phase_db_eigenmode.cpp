// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "kr/em3d_eigenmode.hpp"

using namespace kr::eigenmode;

TEST_CASE("Rectangular copper cavities agree with independent Palace FEM samples", "[em3d]") {
    // 30 x 19 x 40 mm, second order, 4 mm max tetrahedron size, sigma 58 MS/m.
    // Rows from eig.csv, ordered TE101, TE102, TM110. TE011 is skipped.
    struct Reference {
        std::array<int, 3> n;
        Family type;
        double air_ghz, air_q, loaded_ghz, loaded_q;
    };
    const Reference reference[] = {
        {{1, 0, 1}, Family::TE, 6.245473965438, 10552.14767484, 3.122675690887, 7461.495615343},
        {{1, 0, 2}, Family::TE, 9.007846921218, 13310.95041269, 4.503853381421, 9412.231861066},
        {{1, 1, 0}, Family::TM, 9.338971096715, 12247.76250363, 4.669406585082, 8660.419576678},
    };
    for (const auto& ref : reference) {
        for (double dk : {1., 4.}) {
            const auto m = rectangular({.030, .019, .040}, ref.n, ref.type, dk);
            const double f = dk == 1 ? ref.air_ghz : ref.loaded_ghz;
            const double q = dk == 1 ? ref.air_q : ref.loaded_q;
            CHECK(std::abs(f * 1e9 / m.frequency_hz - 1) <= .002);
            CHECK(std::abs(q / m.unloaded_q() - 1) <= .02);
            const auto lossy = rectangular({.030, .019, .040}, ref.n, ref.type, dk, 5.8e7, .01);
            CHECK(std::abs(1 / lossy.unloaded_q() - 1 / m.unloaded_q() - .01) < 1e-14);
        }
    }
}

TEST_CASE("Convergence, loss and band records reject missing evidence", "[em3d]") {
    Sample point{};
    point.e[1] = {0, 3};
    point.h[2] = {-2, 0};
    Mode mode{2, {6e9, 3e5}, {.2, .3}, {.5}, {point}};
    const Mode dc{1, {0, 0}, {}, {}, {}};
    std::vector<Mode> fine{dc, mode};
    std::vector<Mode> coarse{mode};
    std::vector<Band> bands{{"radio", 2.9e9, 3e9, 2}, {"rf", 6e9, 7e9, 1}};
    auto report = evaluate(coarse, fine, bands);
    REQUIRE(report.resolved);
    CHECK(report.rejected_dc == 1);
    REQUIRE(report.modes.size() == 1);
    const auto& m = report.modes.front();
    CHECK(m.mode.pole.unloaded_q() == 10000);
    REQUIRE(m.alerts.size() == 2);
    CHECK(m.alerts[0].harmonic == 2);
    CHECK(m.mode.slice[0].e[1].real() == 1);
    CHECK(m.mode.slice[0].h[2].imag() == 1);
    CHECK_FALSE(evaluate({}, fine).resolved);
    CHECK_FALSE(evaluate(coarse, {}).resolved);
    coarse[0].pole.gamma_hz *= 2;
    CHECK_FALSE(evaluate(coarse, fine).resolved);
    coarse[0].pole = {7e9, 3.5e5};
    CHECK_FALSE(evaluate(coarse, fine).resolved);
    fine[1].slice.clear();
    CHECK_FALSE(evaluate(coarse, fine).resolved);
    fine[1].dielectric_fraction = {.6};
    CHECK_THROWS_AS(evaluate(coarse, fine), std::invalid_argument);
    fine = {mode, mode};
    CHECK_THROWS_AS(evaluate(coarse, fine), std::invalid_argument);
    fine = {mode};
    fine[0].slice.front().e = {};
    CHECK_THROWS_AS(evaluate(coarse, fine), std::invalid_argument);
    fine[0].pole.gamma_hz = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(evaluate(coarse, fine), std::invalid_argument);
    CHECK_THROWS_AS(rectangular({1, 1, 1}, {0, 0, 1}, Family::TE), std::invalid_argument);
    CHECK_THROWS_AS(rectangular({1, 1, 1}, {1, 0, 1}, Family::TM), std::invalid_argument);
}
