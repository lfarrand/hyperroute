// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/mlcc_charge.hpp"
#include "kr/pdn_cavity.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

PartThermalElectricalRecord part() {
    PartThermalElectricalRecord p;
    p.key.mpn = "TEST-554";
    p.role = PartRole::Capacitor;
    p.dc_bias_capacitance = {{{0, 2e-6}, {10, 1e-6}}, PartValueQualification::TypicalOnly,
                             "25 C, 1 kHz, 10 mV RMS", "Analytical test curve"};
    return p;
}

MlccEvidence evidence(double top = 10) {
    return {MlccEvidence::Method::ReversibleDifferential, 0, top, "Analytical charge and discharge law"};
}

PdnCavityStep pulse(double step, const std::string& branch = "Cx1 rail 0 2e-6\n") {
    std::ostringstream deck;
    deck.imbue(std::locale::classic());
    deck << std::setprecision(17) << "* HyperRoute PDN step\nVsrc src 0 5\nRsrc src rail 1\n"
         << branch << "Istep rail 0 PULSE(0 0.5 0 1e-6 1e-6 2e-6 12e-6)\n.tran "
         << step << " 6e-6\n.probe rail\n.end\n";
    PdnCavityStep result{};
    result.deck = deck.str();
    return result;
}

// Independent RK4 solution in microseconds and microfarads.
double reference_minimum() {
    const auto rate = [](double t, double v) {
        const double load = 0.5 * std::clamp(std::min(t, 4 - t), 0.0, 1.0);
        return (5 - v - load) / (2 - 0.1 * v);
    };
    constexpr double h = 1.0 / 65536;
    double v = 5, low = v;
    for (int i = 0; i < 6 * 65536; ++i) {
        const double t = i * h;
        const double a = rate(t, v);
        const double b = rate(t + h / 2, v + h * a / 2);
        const double c = rate(t + h / 2, v + h * b / 2);
        const double d = rate(t + h, v + h * c);
        v += h * (a + 2 * b + 2 * c + d) / 6;
        low = std::min(low, v);
    }
    return low;
}

TEST_CASE("MLCC: integrate differential capacitance and use the local AC slope", "[mlcc]") {
    const MlccCharge model(part(), evidence());
    for (double v : {0.0, 1.0, 4.0, 9.0, 10.0}) {
        const auto p = model.at(v);
        CHECK(p.charge_c == Approx((2 * v - 0.05 * v * v) * 1e-6));
        CHECK(p.energy_j == Approx((v * v - v * v * v / 30) * 1e-6));
        CHECK(p.ac_f == Approx((2 - 0.1 * v) * 1e-6));
        if (v > 0 && v < 10)
            CHECK((model.at(v + 1e-4).charge_c - model.at(v - 1e-4).charge_c) / 2e-4 ==
                  Approx(p.ac_f).epsilon(1e-8));
    }
    const auto top = model.at(10);
    const auto low = model.at(0);
    const auto up = model.advance(low, top.charge_c, 1, 1);
    const auto down = model.advance(up, -top.charge_c, 1, 2);
    CHECK(up == top);
    CHECK(down.charge_c - low.charge_c == 0);
    CHECK(down.energy_j == low.energy_j);
    CHECK(top.charge_c / 10 == Approx(1.5e-6));
    CHECK(top.ac_f == Approx(1e-6));
    CHECK_THROWS_AS(model.at(-0.1), std::out_of_range);
    CHECK_THROWS_AS(model.at(10.1), std::out_of_range);
    CHECK_THROWS_AS(model.at(NAN), std::out_of_range);
}

TEST_CASE("MLCC: remove one microcoulomb and cross a curve point in both directions", "[mlcc]") {
    auto p = part();
    p.dc_bias_capacitance.points = {{0, 2e-6}, {1.5, 1.25e-6}, {2, 1e-6}};
    const MlccCharge model(p, evidence(2));
    const auto start = model.at(2);
    const auto end = model.advance(start, -1, 1e-6, 1e-6);
    CHECK(end.dielectric_v == Approx(4 - std::sqrt(8.0)).epsilon(1e-12));
    CHECK(end.charge_c == Approx(2e-6).epsilon(1e-12));
    CHECK(model.advance(end, 1, 1e-6, 2e-6).dielectric_v == Approx(2));
    CHECK_THROWS(model.advance(start, 1, 1e-6, 1e-6));
    CHECK_THROWS(model.advance(start, 1, 0, 1));
    CHECK_THROWS(model.advance({}, 1, 1, 1));
    CHECK_THROWS(model.advance(start, 1, 1, INFINITY));
    CHECK(start == model.at(2));
}

TEST_CASE("MLCC: a closed voltage cycle conserves charge and energy", "[mlcc]") {
    auto p = part();
    p.dc_bias_capacitance.points = {{0, 2e-6}, {4, 1.8e-6}, {10, 1e-6}};
    const MlccCharge model(p, evidence());
    auto prev = model.at(0);
    double charge = 0, energy = 0;
    for (double v : {2., 7., 10., 7., 2., 0.}) {
        const auto next = model.at(v);
        charge += next.charge_c - prev.charge_c;
        energy += next.energy_j - prev.energy_j;
        prev = next;
    }
    CHECK(std::abs(charge) < 1e-20);
    CHECK(std::abs(energy) < 1e-19);
    CHECK(model.at(10).charge_c == Approx(16e-6));
}

TEST_CASE("MLCC: constant capacitance gives the native rail voltage with separate ESR and ESL", "[mlcc]") {
    auto p = part();
    p.dc_bias_capacitance.points.back().capacitance_f = 2e-6;
    const MlccCharge model(p, evidence());
    const auto step = pulse(5e-8, "Rx1 rail r1 0.2\nLx1 r1 l1 1e-8\nCx1 l1 0 2e-6\nCx2 rail 0 1e-6\n");
    const auto native = simulate_spice(step.deck);
    const auto result = model.load_step(step, "Cx1");
    REQUIRE(result.failure.empty());
    REQUIRE(result.accepted.size() == native.axis.size());
    for (std::size_t i = 1; i < result.accepted.size(); ++i) {
        const auto& now = result.accepted[i];
        const auto& prev = result.accepted[i - 1];
        CHECK(now.rail_v == Approx(native.probes.front().samples[i].real()).margin(1e-10));
        CHECK(now.point.charge_c == Approx(2e-6 * now.point.dielectric_v));
        CHECK(now.rail_v - now.point.dielectric_v ==
              Approx(0.2 * now.current_a + 1e-8 * (now.current_a - prev.current_a) / 5e-8).margin(1e-10));
    }
}

TEST_CASE("MLCC: solve the extracted rail from item 407 on a common grid", "[mlcc]") {
    std::ifstream file(KR_SOURCE_DIR "/tests/fixtures/pdn_cavity/near.cir");
    REQUIRE(file.good());
    std::ostringstream deck;
    for (std::string line; std::getline(file, line);)
        deck << (line.starts_with(".tran ") ? ".tran 1e-9 3.7e-7" : line) << '\n';
    PdnCavityStep step{};
    step.deck = deck.str();
    const auto native = simulate_spice(step.deck);
    auto p = part();
    p.dc_bias_capacitance.points.front().capacitance_f = 1e-6;
    const auto linear = MlccCharge(p, evidence()).load_step(step, "Cx1");
    REQUIRE(linear.failure.empty());
    REQUIRE(linear.accepted.size() == native.axis.size());
    for (std::size_t i = 0; i < native.axis.size(); ++i)
        CHECK(linear.accepted[i].rail_v == Approx(native.probes.front().samples[i].real()).margin(1e-8));
    const auto nonlinear = MlccCharge(part(), evidence()).load_step(step, "Cx1");
    REQUIRE(nonlinear.failure.empty());
    CHECK(std::abs(nonlinear.minimum_v - linear.minimum_v) > 1e-4);
}

TEST_CASE("MLCC: a floating part uses the voltage between its two terminals", "[mlcc]") {
    const MlccCharge model(part(), evidence());
    const auto step = pulse(1e-7, "Ra src a 1\nRb a 0 1\nCx1 rail a 2e-6\n");
    const auto result = model.load_step(step, "Cx1");
    REQUIRE(result.failure.empty());
    REQUIRE(result.accepted.size() > 1);
    CHECK(result.accepted.front().point.dielectric_v == Approx(2.5));
    const auto& s = result.accepted[1];
    CHECK(s.point.dielectric_v == Approx(s.rail_v - 2.5 - 0.5 * s.current_a));
}

TEST_CASE("MLCC: halve the pulse step twice and repeat all samples", "[mlcc]") {
    const MlccCharge model(part(), evidence());
    const double ref = reference_minimum();
    double last = 0.01;
    for (double dt : {25e-9, 12.5e-9, 6.25e-9}) {
        const auto step = pulse(dt);
        const auto result = model.load_step(step, "Cx1");
        REQUIRE(result.failure.empty());
        const auto repeat = model.load_step(step, "Cx1");
        CHECK(repeat.failure.empty());
        CHECK(result.accepted == repeat.accepted);
        CHECK(result.minimum_v == repeat.minimum_v);
        const double error = std::abs(result.minimum_v - ref) / (5 - ref);
        CAPTURE(dt, ref, result.minimum_v, error);
        CHECK(error < last);
        last = error;
        double total = 0;
        for (std::size_t i = 1; i < result.accepted.size(); ++i) {
            const auto& s = result.accepted[i];
            total += s.current_a * (s.time_s - result.accepted[i - 1].time_s);
        }
        const auto q = [](double v) { return (2 * v - 0.05 * v * v) * 1e-6; };
        CHECK(total == Approx(q(result.accepted.back().rail_v) - q(5)).epsilon(1e-8));
    }
}

TEST_CASE("MLCC: report a failed sample and keep the last charge", "[mlcc]") {
    const MlccCharge model(part(), evidence());
    const auto step = pulse(1e-7);
    const auto fail = model.load_step(step, "Cx1", "native", 1);
    REQUIRE(fail.accepted.size() == 1);
    CHECK(fail.accepted.back().point == model.at(5));
    CHECK(fail.failure.find("Cx1 TEST-554 at ") == 0);
    CHECK(fail.failure.find("Newton") != std::string::npos);
    CHECK(fail.failure.find("residual") != std::string::npos);

    auto p = part();
    p.dc_bias_capacitance.points.front() = {4.9, 1.51e-6};
    auto data = evidence();
    data.min_v = 4.9;
    const auto limited = MlccCharge(p, data).load_step(step, "Cx1");
    const auto full = model.load_step(step, "Cx1");
    REQUIRE(limited.accepted.size() > 1);
    REQUIRE(limited.accepted.size() < full.accepted.size());
    const auto& last = limited.accepted.back();
    CHECK(last.point == MlccCharge(p, data).at(last.point.dielectric_v));
    CHECK(last.rail_v == Approx(full.accepted[limited.accepted.size() - 1].rail_v));
    data.min_v = p.dc_bias_capacitance.points.front().dc_voltage_v = 5.1;
    const auto initial = MlccCharge(p, data).load_step(step, "Cx1");
    CHECK(initial.accepted.empty());
    CHECK(initial.failure.find("Cx1 TEST-554 at 0 s") == 0);
    CHECK(limited.failure.find("range") != std::string::npos);
    CHECK(std::stod(limited.failure.substr(limited.failure.find(" at ") + 4)) ==
          full.accepted[limited.accepted.size()].time_s);
}

TEST_CASE("MLCC: reject unsupported engines, analyses and missing branches", "[mlcc]") {
    const MlccCharge model(part(), evidence());
    auto step = pulse(1e-7);
    CHECK_THROWS_AS(model.load_step(step, "Cx1", "ngspice"), std::invalid_argument);
    CHECK_THROWS_AS(model.load_step(step, "Cx2"), std::invalid_argument);
    const auto pos = step.deck.find(".tran");
    step.deck.replace(pos, 5, ".noise");
    CHECK_THROWS_AS(model.load_step(step, "Cx1"), std::invalid_argument);
    CHECK_THROWS(model.load_step(pulse(0), "Cx1"));
    CHECK_THROWS(model.load_step(pulse(1e-7, "Cx1 rail rail 1e-6\n"), "Cx1"));
    step = pulse(1e-7);
    step.deck.replace(step.deck.find(".probe"), 6, ".probe a");
    CHECK_THROWS(model.load_step(step, "Cx1"));
}

TEST_CASE("MLCC: do not infer a charge law from a bias curve or a nominal value", "[mlcc]") {
    auto p = part();
    auto data = evidence();
    auto& curve = p.dc_bias_capacitance;
    SECTION("single AC level") { data.method = MlccEvidence::Method::SingleAcLevel; }
    SECTION("no citation") { data.citation.clear(); }
    SECTION("short range") { data.max_v = 9; }
    SECTION("missing part") { p.key.mpn.clear(); }
    SECTION("wrong part") { p.role = PartRole::Unknown; }
    SECTION("no source") { curve.source = "  "; }
    SECTION("no conditions") { curve.conditions.clear(); }
    SECTION("wrong units") { curve.unit = "uF"; }
    SECTION("unknown") { curve.qualification = PartValueQualification::Unknown; }
    SECTION("estimate") { curve.qualification = PartValueQualification::InferredFallback; }
    SECTION("no curve") { curve.points.clear(); }
    SECTION("zero") { curve.points[0].capacitance_f = 0; }
    SECTION("negative") { curve.points[1].capacitance_f = -1; }
    SECTION("nonfinite") { curve.points[0].capacitance_f = NAN; }
    SECTION("overflow") { curve.points[0].capacitance_f = 1e308; }
    SECTION("duplicate") { curve.points.insert(curve.points.begin(), {0, 1e-6}); }
    CHECK_THROWS_AS(MlccCharge(p, data), std::invalid_argument);
}
}  // namespace
