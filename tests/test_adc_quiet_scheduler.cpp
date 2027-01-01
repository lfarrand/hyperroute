// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/adc_quiet_scheduler.hpp"
#include "kr/parallel_runs.hpp"
#include "kr/pdn_cavity.hpp"
#include "kr/shared_return_pdn_pcie7.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using namespace kr::adc_quiet;

struct Fixture {
    std::vector<Activity> sources{
        {{"BUCK", "SYNC", 5000, 100, 0, 400, 400, 0, 0}, Kind::Buck, 80, 0},
        {{"LED", "TIM1", 10000, 100, 0, 9800, 600, 100, 4000}, Kind::Pwm, 200, 3300},
        {{"DMA", "TIM2", 10000, 100, 0, 9800, 400, 100, 4000}, Kind::Dma, 100, 1800}};
    Input adc{{"AIN0", "TIM3", 10000, 100, 3900, 4700, 600, 100, 4000},
              16, 3276800, 1, 0.25, 15.75, 12,
              {{80, 0.5, 0, 0, 600}, {0, 0.1, 0.4, 0.00002, 500}, {0, 0.2, 0.3, 0.00001, 400}}};

    Report run(Limits limits = {}) const { return schedule(sources, {adc}, limits); }
};

void rejected(const Report& r, Verdict verdict) {
    INFO(r.diagnostic);
    REQUIRE(r.verdict == verdict);
    CHECK_FALSE(r.diagnostic.empty());
    CHECK(r.phase_ns.empty());
    CHECK(r.c_header.empty());
    CHECK(r.rust.empty());
}

void compare(const Measurement& m) {
    for (const auto& p : m.phase) {
        CHECK(std::abs(p.predicted_uv - p.spice_uv) <= 0.1 * p.spice_uv);
    }
}
} // namespace

TEST_CASE("Move PWM and DMA away from a 16-bit acquisition", "[adc_quiet][item961]") {
    const Fixture f;
    const auto r = f.run();
    INFO(r.diagnostic);
    REQUIRE(r.verdict == Verdict::Verified);
    CHECK(r.grid_ns == 100);
    CHECK(r.phase_ns == std::vector<unsigned>{0, 100, 100, 4000});
    REQUIRE(r.pins.size() == 1);
    const auto& pin = r.pins.front();
    CHECK(pin.signal == "AIN0");
    CHECK(pin.budget_uv == Catch::Approx(50 * std::sqrt((std::sqrt(2.) - 1) / 12)));
    REQUIRE(pin.before.phase.size() == 100);
    REQUIRE(pin.after.phase.size() == 100);
    compare(pin.before);
    compare(pin.after);
    CHECK(pin.before.peak.spice_uv > 234);
    CHECK(pin.before.margin_uv < 0);
    CHECK(pin.before.enob < f.adc.min_enob);
    CHECK(pin.after.enob >= f.adc.min_enob);
    CHECK(pin.after.error_lsb < f.adc.max_lsb);
    CHECK(pin.after.margin_uv > 0);
    CHECK(pin.after.peak.spice_uv < f.adc.max_uv);
    CHECK(20 * std::log10(pin.before.peak.spice_uv / pin.after.peak.spice_uv) >= 12);
    CHECK(20 * std::log10(pin.before.peak.predicted_uv / pin.after.peak.predicted_uv) >= 12);
    CHECK(r.c_header.find("{\"AIN0\", \"TIM3\", 100, 100, 40, 600, 100}") != std::string::npos);
    CHECK(r.rust.find("(\"LED\", \"TIM1\", 100, 100, 1, 600, 100)") != std::string::npos);
    CHECK(r.c_header.find("_Static_assert") != std::string::npos);
    CHECK(r.rust.find("const _: () = assert!") != std::string::npos);
    for (unsigned workers : {1, 1, 4}) CHECK(f.run({10000000, workers}) == r);
}

TEST_CASE("Quantization and interrupt error restrict both ends", "[adc_quiet][item961]") {
    Fixture f;
    SECTION("One nanosecond before the last jitter bound") {
        --f.adc.sample.deadline_ns;
        rejected(f.run(), Verdict::Infeasible);
    }
    SECTION("The interval fits between two timer ticks") {
        f.sources[2].timer.release_ns = 1;
        f.sources[2].timer.deadline_ns = 699;
        rejected(f.run(), Verdict::Infeasible);
    }
    SECTION("No phase is quiet before the deadline") {
        f.sources[1].timer.release_ns = 3900;
        f.sources[1].timer.deadline_ns = 4700;
        f.sources[2].timer.deadline_ns = 600;
        const auto r = f.run();
        rejected(r, Verdict::Infeasible);
        REQUIRE(r.pins.size() == 1);
        CHECK(r.pins[0].after.phase.empty());
    }
}

TEST_CASE("Check each pin across the complete common period", "[adc_quiet][item961]") {
    Fixture f;
    f.sources[1].kind = Kind::Spi;
    f.sources[2].kind = Kind::Radio;
    f.sources.push_back({{"CS", "TIM4", 10000, 100, 0, 100, 100, 0, 0}, Kind::Gpio, 5, 1800});
    f.adc.paths.push_back({0, 0, 0, 0, 500});
    auto other = f.adc;
    other.sample = {"AIN1", "TIM5", 5000, 200, 0, 4800, 200, 100, 0};
    other.max_lsb = 0.1;
    other.paths.back().coupling = 0.0001;
    const auto r = schedule(f.sources, {f.adc, other});
    INFO(r.diagnostic);
    REQUIRE(r.verdict == Verdict::Verified);
    REQUIRE(r.pins.size() == 2);
    REQUIRE(r.phase_ns.size() == 6);
    CHECK(r.pins[1].budget_uv == Catch::Approx(5));
    CHECK(r.pins[1].before.peak.predicted_uv == Catch::Approx(301).margin(0.1));
    CHECK(r.pins[1].after.margin_uv >= 0);
    CHECK(r.phase_ns.back() >= 3000);
    CHECK(r.phase_ns.back() % 200 == 0);
    compare(r.pins[1].after);
    // Only the second acquisition overlaps the fixed SPI burst.
    f.sources[1].timer = {"SPI", "TIM1", 10000, 100, 8800, 9600, 600, 100, 8900};
    f.sources[2].timer.deadline_ns = 600;
    other.sample = {"AIN1", "TIM5", 5000, 100, 3900, 4700, 600, 100, 4000};
    rejected(schedule(f.sources, {f.adc, other}), Verdict::Infeasible);
}

TEST_CASE("Search later source ticks and include jitter at the aperture end", "[adc_quiet][item961]") {
    Fixture f;
    f.sources.resize(1);
    f.adc.paths.resize(1);
    auto& t = f.sources[0].timer;
    t = {"TX", "SYNC", 10000, 100, 3700, 5500, 400, 100, 4000};
    f.sources[0].kind = Kind::Radio;
    const auto r = f.run();
    INFO(r.diagnostic);
    REQUIRE(r.verdict == Verdict::Verified);
    // The earliest TX edge must be after 4700 ns. Equality is unsafe.
    CHECK(r.phase_ns == std::vector<unsigned>{4900, 4000});
    t.deadline_ns = 5300;
    rejected(f.run(), Verdict::Infeasible);
    t.jitter_ns = 0;
    CHECK(f.run().verdict == Verdict::Verified);
}

TEST_CASE("Include residual charge and the aperture across phase zero", "[adc_quiet][item961]") {
    Fixture f;
    f.sources.resize(1);
    f.adc.paths.resize(1);
    f.adc.sample.initial_ns = 9700;
    f.adc.paths[0].tau_ns = 5000;
    auto r = f.run();
    rejected(r, Verdict::Infeasible);
    REQUIRE(r.pins.size() == 1);
    const double previous = 120 * std::exp(-4600. / 5000) / (1 - std::exp(-1.));
    CHECK(r.pins[0].before.peak.predicted_uv == Catch::Approx(121 + previous));
    compare(r.pins[0].before);
    f.sources[0].timer.duration_ns = f.sources[0].timer.deadline_ns = 5000;
    r = f.run();
    rejected(r, Verdict::Infeasible);
    REQUIRE(r.pins.size() == 1);
    CHECK(r.pins[0].before.peak.predicted_uv == Catch::Approx(121 + 120 / (1 - std::exp(-1.))));
}

TEST_CASE("Withhold tables on conflicting evidence or incomplete search", "[adc_quiet][item961]") {
    Fixture f;
    SECTION("The native trace exceeds the model at the candidate phase") {
        auto ref = f.run();
        REQUIRE(ref.verdict == Verdict::Verified);
        const auto peak = ref.pins[0].after.peak;
        REQUIRE(peak.spice_uv > peak.predicted_uv);
        f.adc.max_uv = (peak.spice_uv + peak.predicted_uv) / 2;
        const auto r = f.run();
        rejected(r, Verdict::Unknown);
        CHECK(r.diagnostic.find("disagree") != std::string::npos);
    }
    SECTION("The search stops after an unsafe assignment") {
        f.adc.floor_uv = 20;
        for (auto& p : f.adc.paths) p = {0, 0, 0, 0, 500};
        rejected(f.run({1000, 1}), Verdict::Unknown);
    }
    SECTION("Limits and invalid data") {
        rejected(f.run({10, 0}), Verdict::Unknown);
        rejected(f.run({0, 1}), Verdict::Unknown);
        f.adc.paths.front().tau_ns = 0.001;
        rejected(f.run(), Verdict::Unknown);
        f.adc.paths.front().tau_ns = std::numeric_limits<double>::quiet_NaN();
        rejected(f.run(), Verdict::Unknown);
        f.adc.paths.pop_back();
        rejected(f.run(), Verdict::Unknown);
        f = Fixture{};
        f.adc.bits = 0;
        rejected(f.run(), Verdict::Unknown);
        f = Fixture{};
        f.sources.front().step_ma = -1;
        rejected(f.run(), Verdict::Unknown);
        f = Fixture{};
        f.adc.sample.channel = "SYNC";
        rejected(f.run(), Verdict::Unknown);
        f.adc.sample.channel = "X\"";
        rejected(f.run(), Verdict::Unknown);
        f = Fixture{};
        f.adc.sample.tick_ns = 300;
        rejected(f.run(), Verdict::Unknown);
        f.adc.sample.tick_ns = 1;
        f.adc.sample.period_ns = 10001;
        rejected(f.run(), Verdict::Unknown);
    }
}

TEST_CASE("Use the measured supply, return and field contributions together", "[adc_quiet][item961]") {
    const Fixture f;
    kr::PdnCavityReport supply{};
    supply.request.net = "VLED";
    kr::pdn::Bounce ground{"VDDA", 1.2, {{"VLED", 0.08}, {"CPU", 1.12}}};
    kr::BackwardCouplingEstimate field;
    const auto read = [&] { return board_path(f.sources[1], supply, ground, field, 10, 500); };
    CHECK_FALSE(read());
    auto& step = supply.step.emplace();
    step.dv_min = -19e-6;
    step.dv_max = 5e-6;
    step.refinement_error_v = 1e-6;
    CHECK_FALSE(read());
    field.available = true;
    field.kb = 0.00002;
    const auto path = read();
    REQUIRE(path);
    CHECK(path->pdn_mohm == Catch::Approx(0.1));
    CHECK(path->return_mohm == Catch::Approx(0.4));
    CHECK(path->coupling == field.kb);
    field.kb = -1;
    CHECK_FALSE(read());
    step.dv_min = 1;
    CHECK_FALSE(read());
}
