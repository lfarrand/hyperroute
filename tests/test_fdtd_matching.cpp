// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_matching.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;
constexpr double capacitance = 1e-9, inductance = 1e-6;
const double resonance = 1 / (turn * std::sqrt(inductance * capacitance));

// A 10 ohm series feed to a parallel RC load. Optionally add a shunt
// inductor. Perturb one branch admittance directly for centred differences.
struct Circuit {
    double r = 40, c = capacitance, l = 0;
    FdtdMatchingSweep sweep(double extra_y = 0) const {
        FdtdMatchingSweep data{"fixed", {}};
        auto& p = data.port;
        p.z0 = 50;
        p.converged = true;
        for (double hz : {0.8 * resonance, resonance, 1.2 * resonance}) {
            const double w = turn * hz;
            const Complex y{1 / r + extra_y, w * c - (l ? 1 / (w * l) : 0)};
            const Complex z = 10.0 + 1.0 / y;
            FdtdBin bin{};
            bin.hz = hz;
            bin.state = FdtdBinState::valid;
            bin.current = Complex{2, -3} / (p.z0 + z);
            bin.voltage = z * bin.current;
            bin.s11 = (z - p.z0) / (z + p.z0);
            p.bins.push_back(bin);
        }
        return data;
    }

    FdtdMatchingSweep operator()(const std::string& part, double value) const {
        auto changed = *this;
        if (part == "R") changed.r = value;
        else if (part == "C") changed.c = value;
        else if (part == "L") changed.l = value;
        else throw std::invalid_argument("Unknown branch");
        return changed.sweep();
    }

    std::vector<FdtdMatchingPart> parts() const {
        std::vector<Complex> edge;
        const auto data = sweep();
        for (const auto& bin : data.port.bins) edge.push_back(bin.voltage - 10.0 * bin.current);
        std::vector<FdtdMatchingPart> result{
            {"R", FdtdPartKind::resistor, r, 0.001, "R data sheet", edge},
            {"C", FdtdPartKind::capacitor, c, 0.01, "C data sheet", edge}};
        if (l) result.push_back({"L", FdtdPartKind::inductor, l, 0.03, "L data sheet", edge});
        return result;
    }
};

void derivatives(const Circuit& circuit) {
    constexpr double h = 1e-7;
    const auto plus = circuit.sweep(h), minus = circuit.sweep(-h);
    const auto parts = circuit.parts();
    const auto report = fdtd_matching(circuit.sweep(), parts, parts.size(), circuit, 1e-10, 1e-12);
    REQUIRE(report.size() == parts.size());
    for (const auto& part : report) {
        CAPTURE(part.name);
        REQUIRE_FALSE(part.nonlinear);
        REQUIRE(part.linear);
        REQUIRE(part.tolerance_source == part.name + " data sheet");
        REQUIRE(part.linear->size() == 3);
        for (std::size_t i = 0; i < 3; ++i) {
            const auto& a = plus.port.bins[i];
            const auto& b = minus.port.bins[i];
            const auto dz = (a.voltage / a.current - b.voltage / b.current) / (2 * h);
            const auto ds = (*a.s11 - *b.s11) / (2 * h);
            const auto& e = part.linear->at(i);
            CHECK(std::abs(e.per_siemens.z_ohm - dz) < 1e-8 * std::abs(dz));
            CHECK(std::abs(e.per_siemens.s11 - ds) < 1e-8 * std::abs(ds));
            CHECK(part.points.at(i).hz == a.hz);
            for (std::size_t j = 0; j < 2; ++j) {
                const double sign = j ? 1 : -1;
                const auto& m = part.points[i].measured[j];
                CHECK(std::abs(m.z_ohm - sign * e.upper.z_ohm) < 0.06 * std::abs(m.z_ohm));
                CHECK(std::abs(m.s11 - sign * e.upper.s11) < 0.06 * std::abs(m.s11));
            }
        }
    }
}

TEST_CASE("Complex RC derivatives preserve the phase of the edge transfer", "[fdtd_matching]") {
    derivatives({});
}

TEST_CASE("Resonant match repeats only the largest effects at both limits", "[fdtd_matching]") {
    const Circuit circuit{40, capacitance, inductance};
    derivatives(circuit);
    std::vector<std::string> calls;
    const auto report = fdtd_matching(circuit.sweep(), circuit.parts(), 2,
        [&](const std::string& name, double value) {
            calls.push_back(name);
            return circuit(name, value);
        }, 1e-10, 1e-12);
    REQUIRE(calls == std::vector<std::string>{"L", "L", "C", "C"});
    REQUIRE(report.size() == 2);
    CHECK(report[0].name == "L");
    CHECK(report[1].name == "C");
    CHECK(report[0].peak_delta_s11 > report[1].peak_delta_s11);
    const auto lower = circuit("L", 0.97 * inductance);
    const auto upper = circuit("L", 1.03 * inductance);
    CHECK(std::abs(report[0].points[1].measured[0].s11 - *lower.port.bins[1].s11) < 1e-14);
    CHECK(std::abs(report[0].points[1].measured[1].s11 - *upper.port.bins[1].s11) < 1e-14);
}

TEST_CASE("A large perturbation suppresses only the nonlinear contributor", "[fdtd_matching]") {
    const Circuit circuit;
    auto parts = circuit.parts();
    parts[1].tolerance = 0.6;
    const auto report = fdtd_matching(circuit.sweep(), parts, 2, circuit, 1e-10, 1e-12);
    REQUIRE(report[0].name == "C");
    CHECK(report[0].nonlinear);
    CHECK_FALSE(report[0].linear);
    CHECK(report[0].peak_delta_s11 > 0.1);
    CHECK(report[1].linear);
}

TEST_CASE("S11 alone can cross the ten percent limit with exactly linear impedance",
          "[fdtd_matching]") {
    auto solve = [](const std::string&, double r) {
        FdtdMatchingSweep data{"fixed", {}};
        data.port.z0 = 50;
        data.port.converged = true;
        FdtdBin bin{};
        bin.hz = 1e6;
        bin.state = FdtdBinState::valid;
        bin.voltage = r;
        bin.current = 1;
        bin.s11 = (r - 50) / (r + 50);
        data.port.bins.push_back(bin);
        return data;
    };
    // With Z = R and R nominally matched, the relative error in delta S11
    // is tolerance / 2 when the repeat solve is the denominator.
    for (double tolerance : {0.199, 0.201}) {
        FdtdMatchingPart r{"R", FdtdPartKind::resistor, 50, tolerance, "R spec", {50}};
        const auto report = fdtd_matching(solve("R", 50), {r}, 1, solve, 1e-10, 1e-12);
        CHECK(report[0].nonlinear == (tolerance > 0.2));
        CHECK(report[0].linear.has_value() == (tolerance < 0.2));
    }
}

TEST_CASE("A resolved reversed component suppresses the estimate even below 10 percent error",
          "[fdtd_matching]") {
    const Circuit circuit{40, capacitance, inductance};
    auto parts = circuit.parts();
    parts.resize(1);
    // Rotate the central edge very slightly so the predicted imaginary
    // change has the wrong sign at just one endpoint.
    parts[0].edge_voltage[1] *= Complex{1, 0.001};
    auto repeat = [&](const std::string& name, double value) {
        auto data = circuit(name, value);
        if (value > circuit.r) {
            auto& bin = data.port.bins[1];
            bin.voltage -= Complex{0, 0.00008} * bin.current;
            const auto z = bin.voltage / bin.current;
            bin.s11 = (z - 50.0) / (z + 50.0);
        }
        return data;
    };
    const auto nominal = circuit.sweep();
    const auto resolved = fdtd_matching(nominal, parts, 1, repeat, 1e-10, 1e-12);
    CHECK(resolved[0].nonlinear);
    CHECK_FALSE(resolved[0].linear);
    const auto quiet = fdtd_matching(nominal, parts, 1, repeat, 1e-4, 1e-6);
    REQUIRE(quiet[0].linear);
    const auto predicted = quiet[0].linear->at(1).upper.z_ohm;
    const auto actual = quiet[0].points[1].measured[1].z_ohm;
    CHECK(predicted.imag() * actual.imag() < 0);
    CHECK(std::abs(predicted - actual) < 0.01 * std::abs(actual));
}

TEST_CASE("The measured order replaces the screen order", "[fdtd_matching]") {
    const Circuit circuit;
    auto parts = circuit.parts();
    parts[0].tolerance = 0.03;
    parts[0].edge_voltage.assign(3, 0);
    const auto report = fdtd_matching(circuit.sweep(), parts, 2, circuit, 0, 0);
    CHECK(report[0].name == "R");
    CHECK(report[0].nonlinear);
    CHECK(report[0].peak_delta_s11 > report[1].peak_delta_s11);
}

TEST_CASE("Matching requires a traceable tolerance and comparable valid solves", "[fdtd_matching]") {
    const Circuit circuit;
    auto data = circuit.sweep();
    auto parts = circuit.parts();
    auto repeat = data;
    auto run = [&] {
        return fdtd_matching(data, parts, 1, [&](const auto&, double) { return repeat; }, 0, 0);
    };
    SECTION("grid") { repeat.grid_id = "refined"; }
    SECTION("frequency") { repeat.port.bins[2].hz += 1; }
    SECTION("missing bin") { repeat.port.bins.pop_back(); }
    SECTION("invalid nominal") { data.port.bins[0].state = FdtdBinState::weak; }
    SECTION("zero current") { data.port.bins[0].current = 0; }
    SECTION("unconverged") { repeat.port.converged = false; }
    SECTION("duplicate name") { parts[1].name = "R"; }
    SECTION("missing source") { parts[0].tolerance_source = " "; }
    SECTION("nonpassive limit") { parts[0].tolerance = 1; }
    SECTION("edge") { parts[0].edge_voltage.pop_back(); }
    SECTION("invalid part") { parts[0].kind = static_cast<FdtdPartKind>(99); }
    REQUIRE_THROWS_AS(run(), std::invalid_argument);
}

TEST_CASE("Bode-Fano separates sampled evidence from the requested match", "[fdtd_matching]") {
    const FdtdFanoModel model{FdtdLoadModel::parallel_rc, FdtdMatchNetwork::passive_lossless,
                              50, 1e-9};
    const std::vector<FdtdReflectionSample> samples{{1e6, 1}, {2e6, Complex{0, 0.5}}, {4e6, -0.25}};
    const auto pass = fdtd_bode_fano(model, samples, {1e6, 4e6}, 0.1);
    CHECK_FALSE(pass.sampled_exceeds);
    CHECK_FALSE(pass.requested_exceeds);
    CHECK(pass.assumptions.ohms == 50);
    CHECK(pass.unmeasured[0].low_hz == 0);
    CHECK(pass.unmeasured[0].high_hz == 1e6);
    CHECK(pass.unmeasured[1].low_hz == 4e6);
    CHECK(std::isinf(pass.unmeasured[1].high_hz));
    CHECK(std::abs(pass.bound - turn * 1e7) < 1e-6);
    CHECK(std::abs(pass.sampled_integral - turn * 3.5e6 * std::log(2.0)) < 1e-6);
    CHECK(std::abs(pass.requested_minimum - turn * 3e6 * std::log(10.0)) < 1e-6);
    const auto fail = fdtd_bode_fano(model, samples, {1e6, 6e6}, 0.1);
    CHECK(fail.requested_exceeds);
    CHECK_FALSE(fail.sampled_exceeds);
    CHECK(fdtd_bode_fano(model, {{0, 0.1}, {6e6, 0.1}}, {0, 1e6}, 1).sampled_exceeds);
}

TEST_CASE("Bode-Fano rejects unsupported models and undefined log samples", "[fdtd_matching]") {
    FdtdFanoModel model{FdtdLoadModel::parallel_rc, FdtdMatchNetwork::passive_lossless, 50, 1e-9};
    std::vector<FdtdReflectionSample> samples{{1, 1}, {2, 0.5}};
    SECTION("active load") { model.load = FdtdLoadModel::active; }
    SECTION("other load") { model.load = FdtdLoadModel::other; }
    SECTION("active match") { model.network = FdtdMatchNetwork::active; }
    SECTION("lossy match") { model.network = FdtdMatchNetwork::lossy; }
    SECTION("no capacitor") { model.farad = 0; }
    SECTION("unordered") { samples.back().hz = 1; }
    SECTION("log zero") { samples.front().gamma = 0; }
    SECTION("gain") { samples.front().gamma = 1.01; }
    REQUIRE_THROWS_AS(fdtd_bode_fano(model, samples, {1, 2}, 0.1), std::invalid_argument);
}
}  // namespace
