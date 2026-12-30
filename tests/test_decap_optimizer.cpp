// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/decap_optimizer.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

DecapProblem fixture(int sites = 1) {
    DecapProblem p;
    p.rail = "VDD";
    p.qualified = true;
    p.target = {{5e6, 0.38}, {6e6, 0.38}};
    p.biases_v = {1};
    p.vrm_r_ohm = 0.05;
    p.vrm_l_h = 30e-9;
    p.plane_f = 1e-9;
    p.spreading_h_per_mm = 0.4e-9;
    p.spreading_ohm_per_mm = 0.001;
    p.ports = {{"U1.1", {}}};
    p.library = {{"A", 100e-9, 0.1, DecapDielectric::X7R, {{0, 1}, {2, 0.6}},
                  0.02, 0.8e-9, 0.01, 5e6, 3, 10, 10}};
    auto b = p.library.front();
    b.mpn = "B";
    b.unit_micro = 20;
    b.stock = 100;
    p.library.push_back(b);
    for (int i = 1; i <= sites; ++i)
        p.sites.push_back({"C" + std::to_string(i), {}, 0.2, 0.6, 0.25, 0.1, 0.25, "B", {"A", "B"}, true});
    p.ripple = {{5e6, {0.1}}};
    p.step_a = 0.1;
    p.rise_s = 5e-9;
    p.stop_s = 12e-9;
    p.droop_limit_v = 5;
    p.build_qty = 10;
    p.enforce_stock = true;
    return p;
}

const DecapPopulation one{{"C1", "A"}};
const DecapPopulation empty{{"C1", ""}};
const DecapPopulationOptimizer optimizer;

void valid_json(const std::string& text) {
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(value, error));
}
}  // namespace

TEST_CASE("Four three-way sites match exhaustive cost and the stock frontier", "[decap_optimizer]") {
    auto p = fixture(4);
    p.rail = "VDD\"\n\\";
    auto report = optimizer.optimize(p);
    REQUIRE(report.status == "optimal");
    REQUIRE(report.complete);
    REQUIRE(report.frontier.size() == 2);
    const auto& best = report.frontier.front();
    REQUIRE(best.feasible());
    REQUIRE(best.cost_micro == 30);
    REQUIRE(best.skus == 2);
    REQUIRE(report.frontier.back().cost_micro == 40);
    REQUIRE(report.frontier.back().skus == 1);
    REQUIRE(report.lower_bound_micro == 30);
    REQUIRE(best.corners == 5);
    std::int64_t minimum = 1000;
    const std::string ids[] = {"", "A", "B"};
    for (int n = 0; n < 81; ++n) {
        DecapPopulation pop;
        int k = n;
        for (const auto& site : p.sites) {
            pop[site.ref] = ids[k % 3];
            k /= 3;
        }
        auto result = optimizer.evaluate(p, pop);
        REQUIRE(result.resolved);
        if (result.feasible()) minimum = std::min(minimum, result.cost_micro);
    }
    REQUIRE(minimum == best.cost_micro);
    auto json = report.json();
    valid_json(json);
    REQUIRE(json.find("\"savings_micro\":50") != std::string::npos);
    REQUIRE(json.find("DNP") != std::string::npos);
    REQUIRE(json.find("change value") != std::string::npos);
    std::reverse(p.sites.begin(), p.sites.end());
    std::reverse(p.library.begin(), p.library.end());
    REQUIRE(json == optimizer.optimize(p).json());

    p.library.back().stock = 9;
    auto removed = optimizer.optimize(p);
    REQUIRE(removed.frontier.size() == 1);
    REQUIRE(removed.frontier.front().cost_micro == 40);
    p.enforce_stock = false;
    REQUIRE(optimizer.optimize(p).frontier.front().cost_micro == 20);
}

TEST_CASE("Mixed low-loss parts create an intersample anti-resonance despite more C", "[decap_optimizer]") {
    auto p = fixture(2);
    p.target = {{10e6, 1}, {13e6, 1}};
    p.points_per_decade = 1; // Only the two endpoints before refinement.
    p.vrm_l_h = 1e-6;
    p.enforce_stock = false;
    for (auto& part : p.library) {
        part.retention = {{1, 1}};
        part.dielectric = DecapDielectric::C0G;
        part.tolerance = part.loss_ohm = 0;
        part.esr_ohm = 1e-5;
        part.rated_rms_a = 1e6;
        part.body_h = 1e-9 - p.sites[0].mounting_h();
    }
    p.ripple = {{10e6, {0.01}}};
    p.library[0].nominal_f = 10e-6;
    p.sites[0].approved = {"B"};
    p.sites[0].allow_dnp = p.sites[1].allow_dnp = false;
    p.sites[1].fitted.clear();
    auto trap = optimizer.evaluate(p, {{"C1", "B"}, {"C2", "A"}});
    REQUIRE(trap.resolved);
    REQUIRE_FALSE(trap.feasible());
    REQUIRE(trap.worst.hz > 11e6);
    REQUIRE(trap.worst.hz < 12e6);
    REQUIRE(trap.worst.ohm > 100);
    // Check both endpoints and the reported peak with the closed-form
    // parallel admittance. The mask bits follow fitted reference order.
    auto impedance = [&](double hz) {
        std::complex<double> s(0, 2 * std::numbers::pi * hz);
        auto y = s * p.plane_f + 1.0 / (p.vrm_r_ohm + s * p.vrm_l_h);
        auto mask = std::stoi(trap.worst.corner.substr(3));
        for (int index : {1, 0}) {
            double c = p.library[index].nominal_f * ((mask & 1) ? 1.003 : 0.997);
            y += 1.0 / (1e-5 + s * 1e-9 + 1.0 / (s * c));
            mask >>= 1;
        }
        return 1 / std::abs(y);
    };
    REQUIRE(impedance(10e6) < 1);
    REQUIRE(impedance(13e6) < 1);
    REQUIRE(impedance(trap.worst.hz) == Approx(trap.worst.ohm).epsilon(1e-7));
    REQUIRE(trap.ripple_ratio < 1);
    REQUIRE(trap.droop_bound_v < p.droop_limit_v);
    auto report = optimizer.optimize(p);
    REQUIRE(report.before.feasible());
    REQUIRE_FALSE(report.rejected_peaks.empty());
    REQUIRE(report.frontier.size() == 1);
    REQUIRE(report.frontier.front().population.at("C2") == "B");
    REQUIRE(report.json().find("populate MPN") != std::string::npos);
    valid_json(report.json());

    p.max_bisections = 0;
    auto unresolved = optimizer.optimize(p);
    REQUIRE_FALSE(unresolved.complete);
    REQUIRE(unresolved.frontier.empty());
    REQUIRE(unresolved.unresolved > 0);
    REQUIRE(unresolved.status == "inconclusive");
    REQUIRE(unresolved.unresolved_reasons.contains("unresolved interval"));
    valid_json(unresolved.json());
}

TEST_CASE("Bias coverage, temperature, tolerance and mounting are explicit", "[decap_optimizer]") {
    auto p = fixture();
    auto& part = p.library.front();
    REQUIRE(part.capacitance(1, 0) == Approx(80e-9));
    REQUIRE(part.capacitance(1, -1) == Approx(80e-9 * 0.9 * 0.85));
    REQUIRE(part.capacitance(2, 1) == Approx(60e-9 * 1.1 * 1.15));
    auto mounted = p.sites.front().mounting_h();
    p.sites.front().depth_mm *= 2;
    REQUIRE(p.sites.front().mounting_h() > mounted);
    p.target = {{5e6, 0.7}, {5.5e6, 0.65}, {6e6, 0.9}};
    p.biases_v = {0};
    REQUIRE(optimizer.evaluate(p, one).feasible());
    p.biases_v.push_back(2);
    auto bad = optimizer.evaluate(p, one);
    REQUIRE_FALSE(bad.feasible());
    REQUIRE(bad.corners == 6);
    REQUIRE(bad.worst.corner == "2V/0");
    part.dielectric = DecapDielectric::X5R;
    p.max_c = 100;
    REQUIRE_THROWS_AS(optimizer.optimize(p), std::invalid_argument);
    p.max_c = 85;
    p.biases_v = {2.1};
    REQUIRE_THROWS_AS(optimizer.optimize(p), std::invalid_argument);
    part.retention.clear();
    REQUIRE_THROWS_AS(optimizer.optimize(p), std::invalid_argument);
    p = fixture();
    p.qualified = false;
    REQUIRE_THROWS_AS(optimizer.optimize(p), std::invalid_argument);
}

TEST_CASE("Coupled ports drive mounted branch RMS and independent harmonic power", "[decap_optimizer]") {
    auto p = fixture();
    p.target = {{5e6, 10}, {6e6, 10}};
    p.ports.push_back({"U2.1", {12, 0}});
    p.ripple = {{5e6, {0., 0.1}}};
    auto remote = optimizer.evaluate(p, one);
    REQUIRE(remote.feasible());
    REQUIRE(remote.rms_a.at("C1") > 0.05);
    p.sites.front().position = {12, 0};
    auto local = optimizer.evaluate(p, one);
    REQUIRE(local.feasible());
    REQUIRE(local.rms_a.at("C1") != Approx(remote.rms_a.at("C1")));
    REQUIRE(local.worst.ohm != Approx(remote.worst.ohm));
    p.ripple.push_back({6e6, {0.1, 0.}});
    auto both = optimizer.evaluate(p, one);
    REQUIRE(both.rms_a.at("C1") > local.rms_a.at("C1"));
    p.library.front().rated_rms_a = local.rms_a.at("C1");
    auto hot = optimizer.evaluate(p, one);
    REQUIRE(hot.ripple_ratio > 1);
    REQUIRE_FALSE(hot.feasible());
    p.ports[1].position = {};
    p.ripple = {{5e6, {0.1, -0.1}}};
    REQUIRE(optimizer.evaluate(p, one).rms_a.at("C1") == Approx(0));
}

TEST_CASE("Ramp droop rejects a cheap open site even with AC headroom", "[decap_optimizer]") {
    auto p = fixture();
    p.target = {{1e3, 1000}, {1e9, 1000}};
    auto open = optimizer.evaluate(p, empty);
    auto cap = optimizer.evaluate(p, one);
    REQUIRE(open.feasible());
    REQUIRE(cap.feasible());
    REQUIRE(open.droop_v > cap.droop_bound_v);
    // Independent response of the unloaded parallel C and series RL.
    double alpha = p.vrm_r_ohm / (2 * p.vrm_l_h);
    double omega = std::sqrt(1 / (p.vrm_l_h * p.plane_f) - alpha * alpha);
    std::complex<double> pole(-alpha, omega);
    auto ramp = [&](double t) {
        auto integral = (std::exp(pole * t) - 1.0 - pole * t) / (pole * pole);
        return std::real(std::complex<double>(1, -alpha / omega) * integral) *
               p.step_a / (p.rise_s * p.plane_f);
    };
    double reference = 0;
    for (int i = 0; i <= 10000; ++i) {
        double t = p.stop_s * i / 10000;
        reference = std::max(reference, std::abs(ramp(t) - ramp(std::max(0.0, t - p.rise_s))));
    }
    REQUIRE(reference >= open.droop_v - 1e-8);
    REQUIRE(reference <= open.droop_bound_v);
    REQUIRE(open.droop_v == Approx(reference).epsilon(0.01));
    p.droop_limit_v = (reference + open.droop_bound_v) / 2;
    auto refined = optimizer.evaluate(p, empty);
    REQUIRE(refined.feasible());
    REQUIRE(refined.droop_bound_v < open.droop_bound_v);
    p.droop_limit_v = (open.droop_v + cap.droop_bound_v) / 2;
    REQUIRE_FALSE(optimizer.evaluate(p, empty).feasible());
    REQUIRE(optimizer.optimize(p).frontier.front().cost_micro == 10);
    p.droop_limit_v = 1e-6;
    auto fail = optimizer.optimize(p);
    REQUIRE(fail.status == "infeasible");
    REQUIRE(fail.frontier.empty());
    valid_json(fail.json());
}

TEST_CASE("Incomplete searches retain relaxed bounds and reject invalid assignments", "[decap_optimizer]") {
    auto p = fixture(2);
    p.max_populations = 1;
    auto report = optimizer.optimize(p);
    REQUIRE_FALSE(report.complete);
    REQUIRE(report.lower_bound_micro == 0);
    REQUIRE(report.evaluated == 1);
    REQUIRE_THROWS_AS(optimizer.evaluate(p, one), std::invalid_argument);
    p.max_populations = 2;
    p.target = {{5e6, 5}, {6e6, 5}};
    auto partial = optimizer.optimize(p);
    REQUIRE(partial.status == "feasible");
    REQUIRE(partial.frontier.front().feasible());
    REQUIRE_FALSE(partial.complete);
    p = fixture(2);
    p.max_populations = 100;
    p.max_corners = 2;
    REQUIRE_FALSE(optimizer.optimize(p).complete);
    p = fixture();
    p.sites[0].allow_dnp = false;
    REQUIRE_THROWS_AS(optimizer.evaluate(p, empty), std::invalid_argument);
    p.stop_s = 1;
    REQUIRE_FALSE(optimizer.evaluate(p, one).resolved);
    p = fixture();
    p.ripple.push_back(p.ripple.front());
    REQUIRE_THROWS_AS(optimizer.optimize(p), std::invalid_argument);
}
