// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/mlcc_ripple_loss.hpp"
#include "kr/passive_ratings.hpp"
#include "kr/thermal_dc.hpp"

#include <limits>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;
using Z = std::complex<double>;
using Verdict = MlccRippleVerdict;

MlccRipplePart capacitor(const std::string& ref, const std::string& rows = "100 .01 0\n200 .04 0\n") {
    MlccMeasurement m;
    m.condition = {"A", 3.3, 25, 0.01};
    m.plane = MlccPlane::PartTerminals;
    m.fixture = MlccFixture::Direct;
    m.source = "Analytic circuit";
    m.max_frequency_ratio = 2;
    m.uncertainty_ohm = 0;
    std::istringstream input(rows);
    MlccRipplePart p;
    p.branch.reference = ref;
    p.table = MlccTable::read(input, m);
    p.bias_v = 3.3;
    p.age_h = 100;
    p.theta_k_per_w = 50;
    p.cooling = "Still air on board A";
    p.limits = MlccRippleLimits{"A", p.cooling, -40, 125, 10, 1000, 85, 0.1, {{100, 0.1}, {200, 0.1}}};
    return p;
}

MlccRippleRequest reference() {
    return {100, 2, {{2.0}, {1.0}}, 25, 0, {capacitor("C1")}};
}

void unknown(const MlccRippleRequest& q, const std::string& reason) {
    auto r = calculate_mlcc_ripple(q);
    INFO(r.reason);
    CHECK(r.verdict == Verdict::Unknown);
    CHECK(r.reason.find(reason) != std::string::npos);
    CHECK(r.parts.empty());
    CHECK(r.limiting_part.empty());
    ThermalDcBoard board;
    CHECK_THROWS_AS(apply_mlcc_heat(board, r), std::invalid_argument);
}

TEST_CASE("Add the two harmonic losses and calculate the body temperature", "[item556]") {
    auto q = reference();
    MlccRipplePart dnp;
    dnp.branch.reference = "C2";
    dnp.fitted = false;
    q.parts.push_back(dnp);
    const auto r = calculate_mlcc_ripple(q);
    REQUIRE(r.verdict == Verdict::Pass);
    REQUIRE(r.parts.size() == 1);
    const auto& p = r.parts.at("C1");
    CHECK(p.harmonics.at(100).loss_w == Approx(0.04));
    CHECK(p.harmonics.at(200).loss_w == Approx(0.04));
    CHECK(p.loss_w == Approx(0.08).epsilon(0.01));
    CHECK(p.rise_k == Approx(4).epsilon(0.01));
    CHECK(p.body_c == Approx(29));
    CHECK(p.margin_k == Approx(56));
    CHECK(p.cooling == q.parts[0].cooling);
    CHECK(p.theta_k_per_w == 50);
    CHECK(r.ambient_c == 25);
    CHECK(r.input_w == Approx(p.loss_w));
    CHECK(r.board_w == 0);
    CHECK(r.limiting_hz == 100);
    CHECK(r.limiting_part == "C1");
    ThermalDcBoard board;
    board.heat_sources.resize(2);
    board.heat_sources[0].ref = "C1";
    board.heat_sources[1].ref = "C2";
    apply_mlcc_heat(board, r);
    CHECK(board.heat_sources[0].power_w == Approx(0.08));
    CHECK(board.heat_sources[1].power_w == 0);
    CHECK_THROWS_AS(apply_mlcc_heat(board, r), std::invalid_argument);
}

TEST_CASE("Divide the load by complex admittance and count copper loss once", "[item556]") {
    auto q = reference();
    q.sources_a = {{Z{0, 3}}, {0.0}};
    q.common_r_ohm = 0.005;
    q.parts[0].branch.path_r_ohm = 0.01;
    q.parts[0].branch.path_l_h = 0.01 / (200 * std::numbers::pi);
    q.parts.push_back(capacitor("C2", "100 .03 .02\n200 .04 .01\n"));
    q.parts[1].branch.mount_r_ohm = 0.01;
    q.parts[1].limits->max_body_c = 27;
    const auto r = calculate_mlcc_ripple(q);
    REQUIRE(r.verdict == Verdict::Pass);
    const auto& a = r.parts.at("C1");
    const auto& b = r.parts.at("C2");
    CHECK(std::abs(a.harmonics.at(100).current_a - Z(0, 2)) < 1e-12);
    CHECK(std::abs(b.harmonics.at(100).current_a - Z(0, 1)) < 1e-12);
    CHECK(a.loss_w == Approx(0.04));
    CHECK(b.loss_w == Approx(0.03));
    CHECK(r.limiting_part == "C2");
    CHECK(r.board_w == Approx(0.095));
    CHECK(r.input_w == Approx(0.165));
    CHECK(a.loss_w + b.loss_w + r.board_w == Approx(r.input_w).epsilon(0.01));

    ThermalDcBoard board;
    board.heat_sources.resize(2);
    board.heat_sources[0].ref = "C1";
    CHECK_THROWS_AS(apply_mlcc_heat(board, r), std::invalid_argument);
    board.heat_sources[1].ref = "C1";
    CHECK_THROWS_AS(apply_mlcc_heat(board, r), std::invalid_argument);
    CHECK(board.heat_sources[0].power_w == 0);
    board.heat_sources[1].ref = "C2";
    apply_mlcc_heat(board, r);
    CHECK(board.heat_sources[0].power_w == Approx(0.04));
    CHECK(board.heat_sources[1].power_w == Approx(0.03));
}

TEST_CASE("Use a different division of current at each frequency", "[item556]") {
    auto q = reference();
    q.parts.push_back(capacitor("C2", "100 .01 .01\n200 .01 0\n"));
    const auto r = calculate_mlcc_ripple(q);
    REQUIRE(r.verdict == Verdict::Pass);
    const auto& a = r.parts.at("C1").harmonics;
    const auto& b = r.parts.at("C2").harmonics;
    CHECK(std::abs(a.at(100).current_a - Z(1.2, 0.4)) < 1e-12);
    CHECK(std::abs(b.at(100).current_a - Z(0.8, -0.4)) < 1e-12);
    CHECK(a.at(200).current_a.real() == Approx(0.2));
    CHECK(b.at(200).current_a.real() == Approx(0.8));
}

TEST_CASE("Add coherent sources before the RMS calculation", "[item556]") {
    auto q = reference();
    q.sources_a = {{Z{20, -40}, Z{-20, 40}}, {0.0}};
    auto r = calculate_mlcc_ripple(q);
    REQUIRE(r.verdict == Verdict::Pass);
    CHECK(r.input_w == 0);
    CHECK(r.parts.at("C1").rise_k == 0);
    q.sources_a[1] = {1.0, Z{0, 1}};
    r = calculate_mlcc_ripple(q);
    REQUIRE(r.verdict == Verdict::Pass);
    CHECK(r.parts.at("C1").loss_w == Approx(0.08));
    CHECK(r.limiting_hz == 200);
}

TEST_CASE("A capacitor can meet its DC margin and exceed its temperature limit", "[item556]") {
    auto q = reference();
    const double rated_v = 10;
    REQUIRE(*q.parts[0].bias_v * kDefaultPassiveMarginFactor < rated_v);
    q.parts[0].limits->max_body_c = 28;
    const auto r = calculate_mlcc_ripple(q);
    REQUIRE(r.verdict == Verdict::Fail);
    CHECK(r.parts.at("C1").margin_k == Approx(-1));
    CHECK(r.reason.find("C1") != std::string::npos);
    CHECK(r.reason.find("temperature") != std::string::npos);
}

TEST_CASE("Reject incomplete spectra and invalid passive circuits", "[item556]") {
    auto q = reference();
    SECTION("No spectrum") { q.sources_a.clear(); unknown(q, "spectrum"); }
    SECTION("No second harmonic") { q.sources_a[1].clear(); unknown(q, "harmonic 2"); }
    SECTION("Short spectrum") { q.sources_a.pop_back(); unknown(q, "count"); }
    SECTION("DC") { q.fundamental_hz = 0; unknown(q, "spectrum"); }
    SECTION("No ambient") { q.ambient_c.reset(); unknown(q, "ambient"); }
    SECTION("No fitted part") { q.parts[0].fitted = false; unknown(q, "fitted"); }
    SECTION("Duplicate") { q.parts.push_back(capacitor("C1")); unknown(q, "duplicate"); }
    SECTION("Negative resistance") { q.common_r_ohm = -1; unknown(q, "resistance"); }
    SECTION("No table") { q.parts[0].table.reset(); unknown(q, "terminal"); }
    SECTION("Outside the band") { q.fundamental_hz = 200; unknown(q, "400"); }
    SECTION("Invalid load") { q.sources_a[0] = {std::numeric_limits<double>::infinity()}; unknown(q, "load"); }
    SECTION("Short circuit") {
        q.parts[0] = capacitor("C1", "100 0 0\n200 .04 0\n");
        unknown(q, "branch impedance");
    }
    SECTION("Parallel resonance") {
        q.parts = {capacitor("C1", "100 0 1\n200 1 1\n"), capacitor("C2", "100 0 -1\n200 1 1\n")};
        unknown(q, "admittance");
    }
}

TEST_CASE("Require data for this part and these operating conditions", "[item556]") {
    auto q = reference();
    auto& p = q.parts.front();
    SECTION("No limits") { p.limits.reset(); unknown(q, "limits"); }
    SECTION("Part number") { p.limits->part = "B"; unknown(q, "different part"); }
    SECTION("Bias") { p.bias_v = 5; unknown(q, "bias"); }
    SECTION("Missing age") { p.age_h.reset(); unknown(q, "age"); }
    SECTION("Age") { p.age_h = 1001; unknown(q, "age"); }
    SECTION("Mount") { p.branch.mount_l_h = -1; unknown(q, "board path"); }
    SECTION("Cooling") { p.cooling = "Forced air"; unknown(q, "thermal path"); }
    SECTION("No thermal path") { p.theta_k_per_w.reset(); unknown(q, "thermal path"); }
    SECTION("No body limit") { p.limits->max_body_c = MlccRippleLimits::missing; unknown(q, "limits"); }
    SECTION("Hot body") { p.limits->max_data_c = 28; unknown(q, "calculated body"); }
    SECTION("No second limit") { p.limits->max_rms_v_by_hz.erase(200); unknown(q, "small signal"); }
    SECTION("Large second signal") { p.limits->max_rms_v_by_hz[200] = 0.03; unknown(q, "small signal"); }
    SECTION("Total signal") { p.limits->max_total_rms_v = 0.041; unknown(q, "total AC"); }
    SECTION("Incomplete parallel branch") {
        q.parts.push_back(capacitor("C2"));
        q.parts.back().limits->max_data_c = 25;
        unknown(q, "C2");
    }
}
}  // namespace
