// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cold_board_bringup_audit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <string_view>

namespace {
using namespace kr::bringup;
using Catch::Approx;

Assumptions fixture() {
    Assumptions a;
    a.isolated_low_voltage_prototype = true;
    a.rail = {0.002, 9000, 0, 0.6};
    a.meter = {2, 1000, 0.005, 0.1};
    a.rebound = Rebound{0.004, 0.001, 2500, 0.1, 4.6};
    a.supply = {5, 0.1, 5, Response::constant_current, Overshoot{1.5, 0.01}, 0.1, 1, 0};
    a.reset_v = 4.5;
    a.startup = {{"Inrush", 1, 0.05}, {"Load", 0.5, 0.2}};
    a.series_path = {{"U1", Element::component, 0.05, 3, 2, 0.5},
                     {"Trace", Element::copper, 0.05, 6, 1, 0.5}};
    return a;
}

TEST_CASE("991 The meter separates a short from a charging rail in both directions", "[cold_board]") {
    auto a = fixture();
    const auto charging = audit(a);
    a.rail.shunt_ohm = 0;
    const auto shorted = audit(a);
    REQUIRE(shorted.limits);
    CHECK(shorted.limits->direct.empty_intersection);
    REQUIRE(charging.readings.size() == 4);
    REQUIRE(shorted.readings.size() == 4);
    constexpr std::array times{0.1, 1.0, 5.0, 10.0};
    for (std::size_t i = 0; i < times.size(); ++i) {
        const auto& c = charging.readings[i];
        const auto& s = shorted.readings[i];
        CHECK(c.time_s == times[i]);
        CHECK(s.time_s == times[i]);
        CHECK(s.forward == Reading{-0.005, 0.005});
        CHECK(s.reverse == s.forward);
        CHECK(c.forward.low_v > s.forward.high_v);
        CHECK(c.reverse.low_v > s.reverse.high_v);
        const double expected = 1.8 * (1 - std::exp(-times[i] / 1.8));
        CHECK(c.reverse.low_v == Approx(expected - 0.005));
        CHECK(c.reverse.high_v == Approx(expected + 0.005));
        if (i == 0) CHECK(c.forward == c.reverse);
        else CHECK(c.forward.high_v == Approx(0.605));
    }
    a.rail.shunt_ohm = 9000;
    a.rail.initial_v = 0.5;
    a.meter.compliance_v = 0.3;
    const auto biased = audit(a);
    REQUIRE(biased.readings.size() == 4);
    CHECK(biased.readings.front().reverse.high_v < 0);
    CHECK(biased.readings.front().forward.low_v > 0.3);
    CHECK(biased.readings.back().forward.high_v < 0.3);
    a.rail.initial_v = 0;
    a.rail.diode_v.reset();
    for (const auto& sample : audit(a).readings) CHECK(sample.forward == sample.reverse);
}

TEST_CASE("991 A slow charge can first look like a short", "[cold_board]") {
    auto a = fixture();
    a.rail.bulk_f = 0.1;
    const auto slow = audit(a);
    REQUIRE(slow.readings.size() == 4);
    const auto& first = slow.readings.front();
    const auto& last = slow.readings.back();
    CHECK(first.forward.low_v < 0);
    CHECK(first.reverse.low_v < 0);
    CHECK(last.forward.low_v > a.meter.error_v);
    CHECK(last.reverse.low_v > a.meter.error_v);
}

TEST_CASE("991 The ammeter alone can cause a reset", "[cold_board]") {
    auto a = fixture();
    a.meter.burden_ohm = 0.4;
    const auto sheet = audit(a);
    REQUIRE(sheet.limits);
    const auto& limits = *sheet.limits;
    CHECK(limits.direct.minimum_rail_v == Approx(4.8));
    CHECK_FALSE(limits.direct.brownout);
    CHECK_FALSE(limits.direct.empty_intersection);
    CHECK(limits.with_ammeter.minimum_rail_v == Approx(4.4));
    CHECK(limits.with_ammeter.brownout);
    CHECK(limits.with_ammeter.empty_intersection);
    a.meter.burden_ohm = 0.3;
    CHECK_FALSE(audit(a).limits.value().with_ammeter.brownout);
    a.meter.burden_ohm = 0;
    CHECK(audit(a).limits.value().with_ammeter == limits.direct);
}

TEST_CASE("991 Both banks conserve charge after bleed removal", "[cold_board]") {
    auto a = fixture();
    const auto sheet = audit(a);
    REQUIRE(sheet.readings.size() == 4);
    // The initial charge is 0.005 C. The final common voltage is 1 V.
    for (const auto& sample : sheet.readings) {
        REQUIRE(sample.rebound);
        const auto& v = *sample.rebound;
        const double decay = std::exp(-sample.time_s / 2);
        CHECK(v.main_v == Approx(1 - 0.9 * decay).epsilon(1e-12));
        CHECK(v.secondary_v == Approx(1 + 3.6 * decay).epsilon(1e-12));
        CHECK(0.004 * v.main_v + 0.001 * v.secondary_v == Approx(0.005).epsilon(1e-12));
    }
    a.rebound.reset();
    const auto single = audit(a);
    REQUIRE(single.limits);
    CHECK_FALSE(single.readings.at(0).rebound);
}

TEST_CASE("991 Peak current, drop and remaining I squared t limit the setting", "[cold_board]") {
    auto a = fixture();
    const auto sheet = audit(a);
    REQUIRE(sheet.limits);
    const auto& limits = *sheet.limits;
    CHECK(limits.peak_stage == "Inrush");
    CHECK(limits.min_boot_a == 1);
    CHECK(limits.max_safe_a == 2);
    CHECK(limits.startup_a2s == Approx(0.1));
    CHECK(limits.fault_equivalent_s == Approx(0.1125));
    CHECK_FALSE(limits.with_ammeter.empty_intersection);
    REQUIRE(limits.limiting_parts.size() == 1);
    CHECK(limits.limiting_parts.front() == Bound{"U1", Constraint::peak, 2});

    auto& trace = a.series_path.back();
    trace.max_drop_v = 0.09375;
    auto result = audit(a).limits.value();
    CHECK(result.max_safe_a == Approx(1.25));
    CHECK(result.limiting_parts.at(0).constraint == Constraint::drop);
    trace.i2t_a2s = 0.19;
    result = audit(a).limits.value();
    CHECK(result.max_safe_a == Approx(std::sqrt(0.09 / 0.1125)));
    CHECK(result.limiting_parts.at(0).part == "Trace");
    CHECK(result.limiting_parts.at(0).constraint == Constraint::i2t);
    CHECK(result.direct.empty_intersection);
    CHECK_FALSE(result.direct.brownout);
    trace.i2t_a2s = 0.09;
    CHECK(audit(a).limits.value().max_safe_a == 0);

    a = fixture();
    a.startup.back().current_a = 2.1;
    result = audit(a).limits.value();
    CHECK(result.peak_stage == "Load");
    CHECK(result.min_boot_a > result.max_safe_a);
    CHECK(result.direct.empty_intersection);
    CHECK(result.with_ammeter.empty_intersection);
    CHECK_FALSE(result.direct.brownout);
}

TEST_CASE("991 The supply response includes overshoot on each retry", "[cold_board]") {
    auto a = fixture();
    a.series_path.back().i2t_a2s = 0.3;
    auto& s = a.supply;
    s.response = Response::hiccup;
    s.pulses = 3;
    auto limits = audit(a).limits.value();
    CHECK(limits.max_safe_a == Approx(std::sqrt(0.2 / (3 * 0.1125))));
    CHECK(limits.direct.empty_intersection);
    s.response = Response::foldback;
    s.pulses = 1;
    s.foldback_fraction = 0.5;
    limits = audit(a).limits.value();
    CHECK(limits.fault_equivalent_s == Approx(0.045));
    CHECK(limits.max_safe_a == 2);
    CHECK_FALSE(limits.direct.empty_intersection);
    s.max_setting_a = 1;
    s.overshoot = Overshoot{1, 0};
    a.series_path.back().peak_a = 1;
    limits = audit(a).limits.value();
    CHECK(limits.min_boot_a == limits.max_safe_a);
    CHECK_FALSE(limits.direct.empty_intersection);
    REQUIRE(limits.limiting_parts.size() == 2);
    CHECK(limits.limiting_parts[0].constraint == Constraint::setting);
    CHECK(limits.limiting_parts[1].part == "Trace");
}

TEST_CASE("991 The sheet records assumptions and never authorizes power", "[cold_board]") {
    static_assert(!BenchSheet::power_on_authorized);
    CHECK(std::string_view(BenchSheet::scope).starts_with("Isolated low-voltage prototypes only."));
    auto a = fixture();
    const auto sheet = audit(a);
    CHECK(sheet.assumptions == a);
    CHECK(sheet.withheld == Withheld::none);
    CHECK(sheet == audit(a));
    a.startup.clear();
    CHECK(sheet.assumptions.startup.size() == 2);
    CHECK_FALSE(sheet.power_on_authorized);
}

TEST_CASE("991 Missing bounds and invalid inputs suppress the interval", "[cold_board]") {
    constexpr double inf = std::numeric_limits<double>::infinity();
    constexpr double huge = std::numeric_limits<double>::max();
    const auto reject = [](Withheld why, auto change) {
        auto a = fixture();
        change(a);
        const auto sheet = audit(a);
        CHECK(sheet.withheld == why);
        CHECK_FALSE(sheet.limits);
        CHECK_FALSE(sheet.power_on_authorized);
        CHECK(sheet.readings.empty());
    };
    reject(Withheld::outside_scope, [](auto& a) { a.isolated_low_voltage_prototype = false; });
    reject(Withheld::initial_charge, [](auto& a) { a.rail.initial_v.reset(); });
    reject(Withheld::initial_charge, [](auto& a) { a.rebound->secondary_initial_v.reset(); });
    reject(Withheld::initial_charge, [](auto& a) { a.rebound->main_initial_v.reset(); });
    reject(Withheld::meter_or_load, [](auto& a) { a.rebound->series_ohm = 0; });
    reject(Withheld::meter_or_load, [](auto& a) { a.meter.burden_ohm.reset(); });
    reject(Withheld::meter_or_load, [](auto& a) { a.meter.source_ohm = 0; });
    reject(Withheld::meter_or_load, [](auto& a) { a.rail.initial_v = 1; });
    reject(Withheld::meter_or_load, [](auto& a) { a.startup[0].current_a = -1; });
    reject(Withheld::overshoot, [](auto& a) { a.supply.overshoot.reset(); });
    reject(Withheld::overshoot, [](auto& a) { a.supply.overshoot->peak_multiple = inf; });
    reject(Withheld::overshoot, [](auto& a) { a.supply.overshoot->duration_s = 0; });
    reject(Withheld::supply, [](auto& a) { a.supply.pulses = 2; });
    reject(Withheld::supply, [](auto& a) { a.supply.response = Response::unknown; });
    reject(Withheld::supply, [](auto& a) { a.supply.foldback_fraction = 0.2; });
    reject(Withheld::supply, [](auto& a) { a.supply.response = Response::foldback; });
    reject(Withheld::ratings, [](auto& a) { a.series_path.pop_back(); });
    reject(Withheld::ratings, [](auto& a) { a.series_path[1].part = " "; });
    reject(Withheld::ratings, [](auto& a) { a.series_path[0].resistance_ohm = -1; });
    reject(Withheld::ratings, [](auto& a) { a.series_path[1].max_drop_v = 0; });
    reject(Withheld::ratings, [](auto& a) { a.series_path[0].peak_a = 0; });
    reject(Withheld::ratings, [](auto& a) { a.series_path[0].element = Element::unknown; });
    reject(Withheld::ratings, [](auto& a) { a.series_path[1].i2t_a2s = inf; });
    reject(Withheld::numeric_range, [](auto& a) { a.rail.bulk_f = huge; });
    reject(Withheld::numeric_range, [](auto& a) { a.rebound->series_ohm = a.rebound->main_f = 1e-200; });
    reject(Withheld::numeric_range, [](auto& a) { a.startup[0].current_a = huge; });
    reject(Withheld::numeric_range, [](auto& a) { a.supply.overshoot->peak_multiple = huge; });
    reject(Withheld::numeric_range, [](auto& a) { a.meter.compliance_v = a.meter.error_v = huge; });
}
} // namespace
