// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_wca_opt.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numbers>

namespace {
using namespace kr::wca;
using MC = kr::MonteCarloYieldEngine;
using Eval = MC::Evaluation;
using Catch::Approx;

bool live() {
#ifdef _WIN32
    std::size_t n = 0;
    return getenv_s(&n, nullptr, 0, "KR_TEST_NGSPICE") == 0 && n > 1;
#else
    return std::getenv("KR_TEST_NGSPICE") != nullptr;
#endif
}

TEST_CASE("Check the signed response against calculus and SPICE", "[spice_wca_opt]") {
    const std::array parts{Parameter{"R", 1000, .05}};
    const MC::Experiment e{0, 1, {{"R", 1000}}, {{"out", -10, 10000}}};
    const auto test = [&](const std::string& deck, MC::Probe probe, auto exact, double derivative) {
        CAPTURE(deck);
        const double nominal = exact(1000.);
        const double lower = exact(derivative > 0 ? 950. : 1050.);
        const double upper = exact(derivative > 0 ? 1050. : 950.);
        const double variance = derivative * derivative * 2500;
        for (bool external : {false, true}) {
            if (external && !live()) continue;
            CAPTURE(external);
            const auto run = MC::spice(e, deck, {probe}, external);
            const auto results = analyze(parts, run, .001, 3);
            const auto& m = results.front();
            const auto& s = m.partials.front();
            REQUIRE(m.monotonic);
            CHECK(s.sign_agrees);
            CHECK(s.minimum_sign == (derivative > 0 ? -1 : 1));
            CHECK(s.maximum_sign == -s.minimum_sign);
            CHECK(s.derivative == Approx(derivative).epsilon(.0003));
            CHECK(*s.normalized == Approx(1000 * derivative / nominal).epsilon(.0003));
            CHECK(s.variance == Approx(variance).epsilon(.0006));
            CHECK(m.nominal == Approx(nominal).epsilon(2e-6));
            CHECK(m.ev_min == Approx(lower).epsilon(2e-6));
            CHECK(m.ev_max == Approx(upper).epsilon(2e-6));
            CHECK(m.rss_min == Approx(nominal - 3 * std::sqrt(variance)).epsilon(.0001));
            CHECK(m.rss_max == Approx(nominal + 3 * std::sqrt(variance)).epsilon(.0001));
            if (!external) {
                const auto again = analyze(parts, run, .001, 3);
                CHECK(again == results);
                CHECK(std::bit_cast<std::uint64_t>(again[0].partials[0].derivative) ==
                      std::bit_cast<std::uint64_t>(s.derivative));
            }
        }
    };
    constexpr double pi = std::numbers::pi;
    test("V1 in 0 1\nR1 in out {R}\nR2 out 0 1k\n.op\n.probe out", {"out"},
         [](double r) { return 1000 / (r + 1000); }, -.00025);
    test("V1 in 0 ac 1\nR1 in out {R}\nC1 out 0 100n\n.ac dec 1200 1 10k\n.probe out",
         {"out", MC::Reading::Bandwidth}, [](double r) { return 1 / (2 * pi * r * 1e-7); },
         -1 / (2 * pi * .1));
    // Measure the series RLC response close to resonance.
    const auto gain = [](double r) {
        constexpr double w = 2 * pi * 5000;
        return 1 / std::hypot(1 - w * w * .01 * 1e-7, w * r * 1e-7);
    };
    test("V1 in 0 ac 1\nR1 in n {R}\nL1 n out 10m\nC1 out 0 100n\n.ac lin 11 5k 6k\n.probe out",
         {"out", MC::Reading::Magnitude}, gain,
         -1000 * std::pow(2 * pi * 5000 * 1e-7, 2) * std::pow(gain(1000), 3));
    // Use the finite open-loop gain in both feedback equations.
    constexpr double a = 1e5;
    const auto inv = [](double r) { return -a * r / ((a + 1) * 1000 + r); };
    const auto noninv = [](double r) { return a * (1000 + r) / ((a + 1) * 1000 + r); };
    test("V1 in 0 1\nRi in fb 1k\nRf out fb {R}\nE1 out 0 0 fb 100k\n.op\n.probe out",
         {"out"}, inv, -a * (a + 1) / (1000 * (a + 2) * (a + 2)));
    test("V1 in 0 1\nRi fb 0 1k\nRf out fb {R}\nE1 out 0 in fb 100k\n.op\n.probe out",
         {"out"}, noninv, a * a / (1000 * (a + 2) * (a + 2)));
}

TEST_CASE("Reject sign reversals at the centre, edges and corners", "[spice_wca_opt]") {
    const std::array parts{Parameter{"x", 1, .5}, Parameter{"y", 1, .5}};
    const auto run = [](auto x) {
        const double t = x[0] - 1, u = x[1] - 1;
        return Eval{{t * t, t - 1.5 * t * t, t + 3 * t * u + 2 * u, t - 10 * t * t * t, t - 2 * u}};
    };
    auto r = analyze(parts, run);
    for (int i = 0; i < 4; ++i) {
        CAPTURE(i);
        CHECK_FALSE(r[i].monotonic);
        CHECK_FALSE(r[i].partials[0].sign_agrees);
    }
    CHECK(r[3].ev_min > r[3].ev_max);
    CHECK(r[3].partials[0].maximum_sign == 1);
    CHECK(r[4].monotonic);
    CHECK_FALSE(r[4].partials[0].normalized);
    CHECK(r[4].minimum_inputs == std::vector<double>{.5, 1.5});
    CHECK(r[4].maximum_inputs == std::vector<double>{1.5, .5});
    CHECK(r[4].rss_max == Approx(std::sqrt(1.25)));
    CHECK(r[4].partials[1].variance == Approx(1));
    const auto fixed = analyze(std::array{Parameter{"x", -2, 0}}, [](auto x) { return Eval{{x[0]}}; });
    CHECK(fixed[0].partials[0].maximum_sign == 0);
    CHECK(fixed[0].rss_min == -2);
    for (double step : {0., -1., 1., 1e-30, std::numeric_limits<double>::quiet_NaN()})
        CHECK_THROWS(analyze(parts, run, step));
    CHECK_THROWS(analyze(parts, run, .001, 0));
    CHECK_THROWS(analyze(parts, run, .001, std::numeric_limits<double>::infinity()));
    CHECK_THROWS(analyze(std::array{Parameter{"x", 0, .1}}, run));
    CHECK_THROWS(analyze(std::array{Parameter{"x", 1, 1e-30}}, run));
}

TEST_CASE("A joint E12 move escapes a single-coordinate minimum", "[spice_wca_opt]") {
    const std::array vars{Variable{"a", 820, 1080, 1200, Series::E12},
                          Variable{"b", 820, 1080, 1200, Series::E12}};
    const std::array goals{Target{"ratio", .999, 1, 1.001, 1}, Target{"sum", 2100, 2160, 2450, 2160}};
    const auto read = [](auto x) { return Eval{{x[0] / x[1], x[0] + x[1]}}; };
    const auto result = optimize(vars, goals, read);
    CHECK(result.snapped.in_spec);
    CHECK(result.snapped.inputs == std::vector<double>{1200, 1200});
    CHECK(result == optimize(vars, goals, read));
    std::vector<Variable> many;
    for (int i = 0; i < 11; ++i) many.push_back({"v" + std::to_string(i), 820, 1000, 1200, Series::E12});
    CHECK_THROWS(optimize(many, goals, read, 1));
}

TEST_CASE("Verify both optimized divider outputs with ngspice", "[spice_wca_opt]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the external solver");
    const std::string deck = "V1 in 0 1\nRa in a {A}\nRb a 0 1k\nRc in b {B}\nRd b 0 1k\n.op\n.probe a b";
    const std::vector<MC::Probe> probes{{"a"}, {"b"}};
    for (auto series : {Series::E12, Series::E24, Series::E96}) {
        const double r = series == Series::E12 ? 1200 : series == Series::E24 ? 1100 : 1130;
        const std::array vars{Variable{"A", 800, 830, 1500, series}, Variable{"B", 80, 135, 150, series}};
        const double a = 1000 / (1000 + r), b = 1000 / (1000 + r / 10);
        const std::array targets{Target{"a", a - 1e-6, a, a + 1e-6, 1},
                                 Target{"b", b - 1e-6, b, b + 1e-6, 1}};
        const auto fit = optimize_spice(vars, targets, deck, probes, 64);
        REQUIRE(fit.passed());
        for (const auto* solution : {&fit.native, &fit.ngspice}) {
            CHECK(solution->continuous.in_spec);
            CHECK(solution->snapped.inputs == std::vector<double>{r, r / 10});
            CHECK(solution->snapped.violations.empty());
            CHECK(solution->snapped.metrics[0] == Approx(a));
            CHECK(solution->snapped.metrics[1] == Approx(b));
        }
        CHECK(optimize_spice(vars, targets, deck, probes, 64) == fit);
        if (series == Series::E96) {
            auto coarse = vars;
            for (auto& v : coarse) v.series = Series::E12;
            const auto failed = optimize_spice(coarse, targets, deck, probes, 64);
            REQUIRE_FALSE(failed.passed());
            CHECK(failed == optimize_spice(coarse, targets, deck, probes, 64));
            for (const auto* solution : {&failed.native, &failed.ngspice}) {
                CHECK(solution->continuous.in_spec);
                REQUIRE_FALSE(solution->snapped.in_spec);
                const auto& failures = solution->snapped.violations;
                REQUIRE(failures.size() == 2);
                for (std::size_t j = 0; j < failures.size(); ++j) {
                    CHECK(failures[j].metric == targets[j].metric);
                    CHECK(failures[j].measured == solution->snapped.metrics[j]);
                    CHECK(failures[j].measured < failures[j].lower);
                }
            }
        }
    }
}
} // namespace

namespace {
const ModelBench diode{"V1 in 0 1\nR1 in out 1k\nD1 out 0 dut\n{model}", "out",
                       Analysis::operating_point, 0, 0, 0, "V1", "in"};
using Models = std::map<std::string, std::string>;
const Models diodes{{"base", ".model DUT D(IS=1p N=1)"}, {"fast", ".model DUT D(IS=1n N=1)"}};

TEST_CASE("A model sweep requires a complete common bench and valid definitions", "[spice_wca_opt]") {
    auto reject = [&](const ModelBench& bench) { CHECK_THROWS(step_models(bench, diodes, "base", "dc_v")); };
    reject({"V1 in 0 1\n{model}", "out"});
    reject({diode.cards + "\n.tran 1u 1m", "out"});
    reject({diode.cards, "out", Analysis::ac, 1, 1e5, 1});
    reject({diode.cards, "out", Analysis::ac, 0, 1e5, 10});
    reject({diode.cards, "out", Analysis::transient, 1, 2, 10});
    auto missing = diode;
    missing.source.clear();
    reject(missing);
    CHECK_THROWS(step_models(diode, diodes, "absent", "power_w"));
    bool called = false;
    CHECK_THROWS(compare_models("{model}", {{"bad", ".model DUT"}}, "bad", [&](std::string_view) {
        called = true;
        return Metrics{{"out", 1}};
    }));
    CHECK_FALSE(called);
    for (const auto* invalid : {"", ".model DUT", ".model other D", ".model dut D\n.model DUT D",
                                ".model dut D\nV2 in 0 2", ".subckt DUT a b\n.ends", ".control\nquit\n.endc"})
        CHECK_THROWS(step_models(diode, {{"base", invalid}}, "base", "dc_v"));
}

TEST_CASE("Compare diode and MOSFET bias, power and exact baseline deltas", "[spice_wca_opt]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the external solver");
    auto candidates = diodes;
    candidates["same"] = diodes.at("base");
    const auto result = step_models(diode, candidates, "base", "dc_v");
    const auto repeat = step_models(diode, candidates, "base", "dc_v");
    CHECK(result.ranking == std::vector<std::string>{"fast", "base", "same"});
    CHECK(result.table.csv == repeat.table.csv);
    CHECK(result.traces == repeat.traces);
    const auto& a = result.table.rows.at("base");
    const auto& b = result.table.rows.at("fast");
    REQUIRE(a.at("dc_v") > b.at("dc_v"));
    CHECK(a.at("power_w") == Approx((1 - a.at("dc_v")) / 1000));
    CHECK(result.table.deltas.at("fast").at("dc_v") == b.at("dc_v") - a.at("dc_v"));
    CHECK(result.table.deltas.at("base").at("power_w") == 0);
    CHECK(result.traces.at("fast").samples[0].real() == b.at("dc_v"));

    const ModelBench mos{"V1 in 0 5\nVg gate 0 2\nR1 in out 1k\nM1 out gate 0 0 dut W=10u L=1u\n{model}",
                         "out", Analysis::operating_point, 0, 0, 0, "V1", "in"};
    const Models models{{"weak", ".model DUT NMOS(LEVEL=1 VTO=1 KP=10u)"},
                        {"strong", ".model DUT NMOS(LEVEL=1 VTO=1 KP=100u)"}};
    const auto sweep = step_models(mos, models, "weak", "power_w", true);
    CHECK(sweep.ranking.front() == "strong");
    CHECK(sweep.table.rows.at("strong").at("dc_v") == Approx(4.5).margin(1e-6));
    CHECK(sweep.table.deltas.at("strong").at("power_w") == Approx(.00225).margin(1e-8));
    CHECK_THROWS(step_models(mos, models, "weak", "unknown"));
    CHECK_THROWS(step_models(diode, {{"base", ".model DUT D(BOGUS=2)"}}, "base", "dc_v"));
    auto bad = diode;
    bad.output = "missing";
    CHECK_THROWS(step_models(bad, diodes, "base", "dc_v"));
}

TEST_CASE("Compare op-amp subcircuits on common AC and transient grids", "[spice_wca_opt]") {
    if (!live()) SKIP("Set KR_TEST_NGSPICE=1 to run the external solver");
    const Models models{{"slow", ".subckt amp p n o\nE1 a 0 p n 10\nR1 a o 1k\nC1 o 0 1u\n.ends"},
                        {"fast", ".subckt amp p n o\nE1 a 0 p n 10\nR1 a o 500\nC1 o 0 1u\n.ends"}};
    const std::string amp = "\nX1 in 0 out amp\n{model}";
    ModelBench ac{"V1 in 0 DC 0 AC 1" + amp, "out", Analysis::ac, 1, 1001, 1001};
    const auto result = step_models(ac, models, "slow", "cutoff_hz", true);
    CHECK(result.ranking.front() == "fast");
    const auto& fast = result.traces.at("fast");
    REQUIRE(fast.axis == result.traces.at("slow").axis);
    CHECK(fast.samples.size() == ac.points);
    CHECK(fast.samples.back().imag() < 0);
    CHECK(result.table.rows.at("fast").at("gain") == Approx(10).epsilon(.0001));
    CHECK(result.table.rows.at("fast").at("cutoff_hz") == Approx(1000 / std::numbers::pi).epsilon(.0001));
    ac.stop = 11;
    CHECK_THROWS(step_models(ac, models, "slow", "gain"));

    ModelBench pulse{"V1 in 0 PULSE(0 1 1u 1u 1u 1 2)" + amp, "out", Analysis::transient,
                     0, .01, 1001, {}, {}, 10, .1};
    const auto time = step_models(pulse, models, "slow", "settling_s");
    CHECK(time.ranking.front() == "fast");
    CHECK(time.traces.at("fast").axis == time.traces.at("slow").axis);
    CHECK(time.traces.at("slow").axis.size() == pulse.points);
    CHECK(time.table.rows.at("slow").at("settling_s") == Approx(.00461).margin(.00002));
    CHECK(time.table.rows.at("slow").at("overshoot_v") == 0);
    pulse.settling_target = 15;
    CHECK_THROWS(step_models(pulse, models, "slow", "settling_s"));
}
} // namespace
