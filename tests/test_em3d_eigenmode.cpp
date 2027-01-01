// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>

#include "kr/em3d_eigenmode.hpp"
#include "kr/rf_frontend_audit.hpp"

using namespace kr::eigenmode;

namespace {
Mode resonance(unsigned index, double hz) {
    Sample a{}, b{};
    a.e[1] = {0, -3};
    b.e[1] = {0, -6};
    a.h[2] = 2;
    b.h[2] = -1;
    return {index, {hz, hz / 2000}, {.3}, {.7}, {a, b}};
}
}  // namespace

TEST_CASE("Select the lowest physical poles above the lower limit", "[em3d][928]") {
    std::vector<Mode> levels{resonance(1, 9e9), resonance(0, -.25), resonance(4, 6e9),
                             resonance(5, 5e9), resonance(3, 6e9), resonance(2, 7e9)};
    kr::ShieldCan shield;
    shield.bands = {{"radio", 2.9e9, 3e9}, {"clock", 1e9, 1.1e9}};
    shield.harmonics = 2;
    const auto report = evaluate(levels, levels, shield_bands(shield), 0, 0, 1, 5e9, 3);
    REQUIRE(report.resolved);
    CHECK(report.rejected_dc == 1);
    REQUIRE(report.modes.size() == 3);
    const auto& first = report.modes.front();
    CHECK(first.mode.index == 3);
    CHECK(report.modes[1].mode.index == 4);
    CHECK(report.modes[2].mode.index == 2);
    CHECK(first.mode.pole.frequency() == std::complex<double>(6e9, 3e6));
    CHECK(first.mode.slice[0].e[1].real() == .5);
    CHECK(first.mode.slice[1].h[2].imag() == -.5);
    REQUIRE(first.alerts.size() == 1);
    CHECK(first.alerts.front().band == "radio");
    CHECK(first.alerts.front().harmonic == 2);
    CHECK(report.modes.back().alerts.empty());
    CHECK_FALSE(evaluate(levels, levels, {}, 0, 0, 1, 5e9, 5).resolved);
    // A higher pole outside the request does not need a loss estimate.
    levels.front().pole.gamma_hz = 0;
    CHECK(evaluate(levels, levels, {}, 0, 0, 1, 5e9, 3).resolved);
}

TEST_CASE("Reject incomplete or inaccurate refinement data", "[em3d][928]") {
    const std::vector<Mode> fine{resonance(1, 6e9)};
    auto old = fine;
    old[0].residual = 1.1e-6;
    CHECK_FALSE(evaluate(old, fine).resolved);
    CHECK_FALSE(evaluate(fine, old).modes.front().converged);
    old[0].residual = 1e-6;
    CHECK(evaluate(old, fine).resolved);
    old[0].index = 2;
    CHECK_FALSE(evaluate(old, fine).resolved);
    old[0].residual = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(evaluate(old, fine), std::invalid_argument);
    CHECK_THROWS_AS(evaluate(fine, fine, {}, 0, 0, 1, -1), std::invalid_argument);
    old[0] = resonance(1, -2);
    CHECK_THROWS_AS(evaluate(old, fine), std::invalid_argument);
}
