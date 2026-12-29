// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/monte_carlo_yield.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>

namespace {
using MC = kr::MonteCarloYieldEngine;
using D = MC::Distribution;
using S = MC::Sampling;
using Catch::Approx;

MC::Evaluation identity(std::span<const double> v) { return {{v.front()}}; }

void contains_reference(const MC::Result& r, double probability) {
    REQUIRE(r.censored_runs == 0);
    REQUIRE(r.yield_ci_low);
    REQUIRE(r.yield_ci_high);
    REQUIRE(r.yield_ci99_low);
    REQUIRE(r.yield_ci99_high);
    CHECK(*r.yield_ci99_low < *r.yield_ci_low);
    CHECK(*r.yield_ci_low < probability);
    CHECK(*r.yield_ci_high > probability);
    CHECK(*r.yield_ci_high < *r.yield_ci99_high);
}

const std::string divider = "V1 in 0 1\nR1 in out {R1}\nR2 out 0 1000\n.op\n.probe out\n";
}  // namespace

TEST_CASE("Normal divider probability and exact ledger replay", "[monte_carlo_yield]") {
    // Vout = 1000/(1000+R1). The limits invert to nominal +/- one sigma.
    MC::Experiment e{664, 4096, {{"R1", 1000, 50}}, {{"output", 1000. / 2050, 1000. / 1950}}};
    const double reference = std::erf(1 / std::sqrt(2.)) / std::erf(6 / std::sqrt(2.));
    const auto evaluate = MC::spice(e, divider, {{"out"}});
    const auto result = MC::run(e, evaluate);
    contains_reference(result, reference);
    const auto replay = MC::replay(e, result.ledger, evaluate);
    CHECK(result.ledger == MC::sample(e));
    CHECK(result.evaluations == replay.evaluations);
    CHECK(result.json == replay.json);
    CHECK(result.html == replay.html);
    CHECK(result.metrics[0].tornado[0].spearman == Approx(-1));
    CHECK(result.metrics[0].cpk.value() == Approx(.32).margin(.04));
    CHECK(result.metrics[0].ppk.value() == Approx(.32).margin(.04));
    e.seed++;
    CHECK(result.ledger != MC::sample(e));
}

TEST_CASE("Native AC cutoff follows reciprocal resistance", "[monte_carlo_yield]") {
    const double f = 1 / (2 * std::numbers::pi * 1e-4);
    MC::Experiment e{664, 512, {{"R1", 1000, 100}}, {{"cutoff", f / 1.1, f / .9}}};
    const auto rc = MC::spice(e, "V1 in 0 ac 1\nR1 in out {R1}\nC1 out 0 100n\n.ac dec 80 1 100k\n.probe out",
                              {{"out", MC::Reading::Bandwidth}});
    const auto result = MC::run(e, rc);
    contains_reference(result, std::erf(1 / std::sqrt(2.)) / std::erf(6 / std::sqrt(2.)));
    for (std::size_t i = 0; i < e.runs; ++i)
        REQUIRE(result.evaluations[i].metrics[0] ==
                Approx(f * 1000 / result.ledger[i].values[0]).epsilon(.0004));
}

TEST_CASE("Lot matching fixes the divider ratio without fixing its impedance", "[monte_carlo_yield]") {
    MC::Experiment e{11,
                     512,
                     {{"R1", 1000, 0, 150, "reel"}, {"R2", 1000, 0, 150, "reel"}},
                     {{"ratio", .499999, .500001}, {"impedance", 1800, 2200}}};
    const auto measure = [](std::span<const double> v) {
        return MC::Evaluation{{v[1] / (v[0] + v[1]), v[0] + v[1]}};
    };
    const auto matched = MC::run(e, measure);
    CHECK(matched.metrics[0].passed == e.runs);
    CHECK_FALSE(matched.metrics[0].cpk);
    CHECK(matched.metrics[1].failed > 150);
    CHECK(matched.metrics[1].passed > 150);
    e.parameters[0].dev_sigma = e.parameters[1].dev_sigma = 5;
    CHECK(MC::run(e, measure).metrics[0].failed > 500);
    e.parameters[1].lot = "another";
    e.limits[0] = {"ratio", .48, .52};
    CHECK(MC::run(e, measure).metrics[0].failed > 300);
}

TEST_CASE("Cholesky applies signed tracking and rejects invalid or singular groups", "[monte_carlo_yield]") {
    MC::Experiment e{33,
                     4096,
                     {{"a", 0, 1}, {"b", 0, 1}, {"c", 0, 1}},
                     {{"b", -2, 2}},
                     S::Independent,
                     {{{"a", "b", "c"}, {{1, -.9, 0}, {-.9, 1, .2}, {0, .2, 1}}}}};
    const auto result = MC::run(e, [](auto x) { return MC::Evaluation{{x[1]}}; });
    for (const auto& s : result.metrics[0].tornado) {
        if (s.reference == "a") CHECK(s.spearman == Approx(-.891).margin(.02));
        if (s.reference == "c") CHECK(s.spearman == Approx(.191).margin(.04));
    }
    auto& g = e.groups[0];
    g.matrix[0][1] = g.matrix[1][0] = -1;
    CHECK_THROWS_WITH(MC::sample(e), Catch::Matchers::ContainsSubstring("positive definite"));
    g.matrix[0][1] = .1;
    CHECK_THROWS_WITH(MC::sample(e), Catch::Matchers::ContainsSubstring("symmetric"));
    g.matrix[0].clear();
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
    g.references[0] = "unknown";
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
}

TEST_CASE("Censor failures and timeouts without dropping trials from exact intervals", "[monte_carlo_yield]") {
    MC::Experiment e{42, 10, {{"x", 1}}, {{"out", 0, 1}}};
    const auto r = MC::run(e, [i = 0](auto) mutable -> MC::Evaluation {
        switch (i++) {
        case 0:
            throw std::runtime_error("singular");
        case 1:
            return {{1}, MC::Status::TimedOut, "timeout"};
        case 2:
            return {{std::numeric_limits<double>::quiet_NaN()}};
        case 3:
            return {{}};
        case 4:
            return {{1.1}};
        default:
            return {{1}};
        }
    });
    CHECK(r.converged_runs == 6);
    CHECK(r.censored_runs == 4);
    CHECK(r.timed_out_runs == 1);
    CHECK(r.evaluations[0].diagnostic == "singular");
    CHECK(r.evaluations[2].status == MC::Status::InvalidOutput);
    CHECK(r.point_yield.value() == Approx(5. / 6));
    CHECK(r.conservative_yield == .5);
    CHECK(r.yield_ci_low.value() == Approx(.1870860284473985).margin(1e-14));
    CHECK(r.yield_ci_high.value() == Approx(.8129139715526015).margin(1e-14));
    CHECK(r.yield_ci99_low.value() == Approx(.1283105539350833).margin(1e-13));
    CHECK(r.metrics.front().failed == 1);
    const auto none = MC::run(e, [](auto) { return MC::Evaluation{{}, MC::Status::NonConvergent}; });
    CHECK_FALSE(none.point_yield);
    CHECK(none.conservative_yield == 0);
    CHECK(none.yield_ci_low.value() == 0);
    CHECK(none.yield_ci_high.value() == Approx(1 - std::pow(.025, .1)));
    CHECK(none.metrics.front().histogram.empty());
    const auto all = MC::run(e, identity);
    CHECK(all.yield_ci_low.value() == Approx(std::pow(.025, .1)));
    CHECK(all.yield_ci_high.value() == 1);
}

TEST_CASE("Spearman ranking detects symmetric yield loss and reports escaped labels", "[monte_carlo_yield]") {
    MC::Experiment e{999,
                     2048,
                     {{"trim", 0, 1}, {"R<&>", 0, 1}, {"constant", 1}},
                     {{"V\"out\n", -.8, .8}, {"other", -3, 3}}};
    const auto r = MC::run(e, [](auto x) { return MC::Evaluation{{x[1] + .01 * x[0], x[0]}}; });
    const auto& m = r.metrics.front();
    REQUIRE(m.tornado.size() == 3);
    CHECK(m.tornado.front().reference == "R<&>");
    CHECK(m.tornado.front().deviation_rho > .8);
    CHECK(m.tornado.front().spearman > .99);
    CHECK(m.tornado.back().spearman == 0);
    CHECK(r.metrics.back().tornado.front().reference == "trim");
    std::size_t good = 0, bad = 0;
    for (const auto& bin : m.histogram) {
        good += bin.passed;
        bad += bin.failed;
    }
    CHECK(good == m.passed);
    CHECK(bad == m.failed);
    CHECK(good + bad == e.runs);
    CHECK(r.html.find("R&lt;&amp;&gt;") != std::string::npos);
    kr::detail::JsonValue json;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(r.json).parse(json, error));
    CHECK(json.obj_val.at("metrics").arr_val[0].obj_val.at("name").str_val == e.limits[0].name);
}

TEST_CASE("Fixed seed freezes binary64 samples including log-normal draws", "[monte_carlo_yield]") {
    MC::Experiment e{42, 4, {{"R", 1, 1}, {"L", 2, .1, 0, "", D::LogNormal}}, {{"v", 0, 1}}};
    const std::vector<MC::Draw> expected{{{0x1.a5eef393ad7d4p+0, 0x1.acc55ec58d204p+0}},
                                         {{0x1.53117547c8a8p-8, 0x1.1e4898d0c333dp+1}},
                                         {{0x1.a6e8e85f2867p-2, 0x1.d9b226bd3d73bp+0}},
                                         {{0x1.32a93d70dc0ap-1, 0x1.168a82f3809d2p+1}}};
    CHECK(MC::sample(e) == expected);
}

TEST_CASE("Marginals respect explicit support and stratum probabilities", "[monte_carlo_yield]") {
    MC::Experiment e{22,
                     1024,
                     {{"u", 0, 1, 0, "", D::Uniform},
                      {"t", 0, 1, 0, "", D::Triangular},
                      {"g", 0, 1, 0, "", D::Gaussian, .5},
                      {"d", 10, 2, 0, "", D::DiscreteBin, 6, {{-1, .25}, {1, .75}}}},
                     {{"out", -1, 1}},
                     S::LatinHypercube};
    for (auto mode : {S::LatinHypercube, S::Sobol}) {
        e.sampling = mode;
        const auto r = MC::run(e, identity);
        CHECK(r.ledger == MC::sample(e));
        CHECK_FALSE(r.yield_ci_low);
        std::set<int> cells;
        std::size_t lower = 0;
        double second = 0;
        for (const auto& d : r.ledger) {
            cells.insert(static_cast<int>(512 * (1 + d.values[0] / std::sqrt(3.))));
            REQUIRE(std::abs(d.values[1]) < std::sqrt(6.));
            second += d.values[1] * d.values[1];
            REQUIRE(std::abs(d.values[2]) <= .5);
            REQUIRE((d.values[3] == 8 || d.values[3] == 12));
            lower += d.values[3] == 8;
        }
        CHECK(second / e.runs == Approx(1).margin(.01));
        CHECK(cells.size() == e.runs);
        CHECK(lower == 256);
    }
    for (int i = 0; i < 7; ++i) e.parameters.push_back({std::to_string(i), 0, 1});
    CHECK_THROWS_WITH(MC::sample(e), Catch::Matchers::ContainsSubstring("ten independent"));
}

TEST_CASE("Importance weighting restores nominal probability and stress has no CI", "[monte_carlo_yield]") {
    MC::Experiment e{17,
                     8192,
                     {{"u", 0, 1, 0, "", D::Uniform}},
                     {{"out", -.8 * std::sqrt(3.), .8 * std::sqrt(3.)}},
                     S::Importance};
    const auto r = MC::run(e, identity);
    CHECK(r.conservative_yield == Approx(.8).margin(.02));
    CHECK(r.passed_runs < e.runs / 2);
    CHECK_FALSE(r.yield_ci_low);
    CHECK_FALSE(r.metrics[0].cpk);
    e.sampling = S::CornerStress;
    e.parameters.push_back({"v", 0, 1});
    e.runs = 4;
    const auto corners = MC::run(e, identity);
    CHECK(corners.passed_runs == 0);
    CHECK_FALSE(corners.yield_ci_high);
    std::set<std::vector<double>> points;
    for (const auto& d : corners.ledger) points.insert(d.values);
    CHECK(points.size() == 4);
    CHECK(corners.ledger[0].values[1] < 0);
    CHECK(corners.ledger[1].values[1] > 0);
}

TEST_CASE("Invalid distributions and mismatched replay ledgers fail closed", "[monte_carlo_yield]") {
    MC::Experiment e{1, 1, {{"x", 1, 1}}, {{"out", 0, 1}}};
    CHECK_THROWS_AS(MC::replay(e, {}, identity), std::invalid_argument);
    CHECK_THROWS_AS(MC::replay(e, {{{1}, .5}}, identity), std::invalid_argument);
    CHECK_THROWS_AS(MC::replay(e, {{{1, 2}}}, identity), std::invalid_argument);
    auto& p = e.parameters[0];
    p.lot_sigma = 1;
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
    p.lot = "lot";
    p.truncate_sigma = 0;
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
    p.distribution = D::DiscreteBin;
    p.bins = {{0, .7}};
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
    p.distribution = D::LogNormal;
    p.nominal = -1;
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
    p.nominal = 1;
    p.dev_sigma = std::numeric_limits<double>::max();
    e.sampling = S::CornerStress;
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
    p.dev_sigma = -1;
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
    p.dev_sigma = 1;
    e.limits[0].upper = 0;
    CHECK_THROWS_AS(MC::sample(e), std::invalid_argument);
}

TEST_CASE("Replay linear amplifier, feedback regulator, RLC and invalid decks", "[monte_carlo_yield]") {
    MC::Experiment e{7, 5, {{"R1", 1000, 1}}, {{"output", -.101, -.099}}};
    const std::string amp = "V1 in 0 .1\nR1 in fb {R1}\nRf out fb 1k\nE1 out 0 0 fb 100k\n.op\n.probe out";
    CHECK(MC::run(e, MC::spice(e, amp, {{"out"}})).passed_runs == e.runs);
    e.limits[0] = {"regulator", 2.39, 2.41};
    const std::string regulator = "V1 ref 0 1.2\nE1 out 0 ref fb 100k\nR1 out fb {R1}\nR2 fb 0 1k\n"
                                  "I1 out 0 1m\n.dc I1 1m 10m 1m\n.probe out";
    CHECK(MC::run(e, MC::spice(e, regulator, {{"out", MC::Reading::Real, 9}})).passed_runs == e.runs);
    e.limits[0] = {"gain", .99, 1.01};
    const std::string rlc =
        "Vin in 0 ac 1\nR1 in a {R1}\nL1 a out 1m\nC1 out 0 100n\n.ac lin 2 1 10\n.probe out";
    CHECK(MC::run(e, MC::spice(e, rlc, {{"out", MC::Reading::Magnitude}})).passed_runs == e.runs);
    CHECK(MC::run(e, MC::spice(e, rlc, {{"out", MC::Reading::Bandwidth}})).censored_runs == e.runs);
    CHECK(MC::run(e, MC::spice(e, rlc, {{"missing"}})).censored_runs == e.runs);
    CHECK(MC::run(e, MC::spice(e, "I1 out 0 {R1}\n.op\n.probe out", {{"out"}})).censored_runs == e.runs);
    CHECK_THROWS_AS(MC::spice(e, "", {{"out"}}), std::invalid_argument);
    CHECK_THROWS_AS(MC::spice(e, divider + "\n .ASSERT dc_voltage out 0 .1", {{"out"}}, true),
                    std::invalid_argument);
}

TEST_CASE("Optional batch reference agrees with the native divider", "[monte_carlo_yield]") {
    if (!std::getenv("KR_TEST_NGSPICE")) SKIP("Set KR_TEST_NGSPICE=1 to run the external solver");
    MC::Experiment e{123, 3, {{"R1", 1000, 15}}, {{"V", .48, .52}}};
    const auto native = MC::run(e, MC::spice(e, divider, {{"out"}}));
    const auto batch = MC::replay(e, native.ledger, MC::spice(e, divider, {{"out"}}, true));
    INFO(batch.evaluations[0].diagnostic);
    REQUIRE(batch.converged_runs == e.runs);
    for (std::size_t i = 0; i < e.runs; ++i)
        CHECK(batch.evaluations[i].metrics[0] == Approx(native.evaluations[i].metrics[0]).margin(1e-10));
}
