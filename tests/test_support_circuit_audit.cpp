// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/support_circuit_audit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

TEST_CASE("I2C checks both limits on the pull-up", "[item808]") {
    TwoWireBus b{3.3, 0.4, 0.003, 50, 4700, 400};
    const auto fast = audit_two_wire_bus(b);
    CHECK(fast.passed);
    CHECK(fast.min_ohm == Approx(966.67).margin(0.01));
    CHECK(fast.max_ohm == Approx(7080).margin(2));
    CHECK(fast.rise_ns == Approx(199.1155));
    b.i2c_khz = 1000;
    CHECK(audit_two_wire_bus(b).max_ohm == Approx(2830).margin(3));
    CHECK_FALSE(audit_two_wire_bus(b).passed);
    b.pullup_ohm = 900;
    CHECK_FALSE(audit_two_wire_bus(b).passed);
    b.i2c_khz = 100;
    b.pullup_ohm = 10000;
    CHECK(audit_two_wire_bus(b).passed);
    b.sink_a = 0;
    CHECK_THROWS_AS(audit_two_wire_bus(b), std::invalid_argument);
    b.i2c_khz = 0;
    CHECK_THROWS_AS(audit_two_wire_bus(b), std::invalid_argument);
}

TEST_CASE("I3C detects a drive conflict and a visible legacy clock", "[item808]") {
    using enum BusDrive;
    TwoWireBus b{3.3, 0.4, 0.003, 50, 2200, 400, {}, true, 50, 40};
    CHECK_THROWS_AS(audit_two_wire_bus(b), std::invalid_argument);
    b.i3c_phases = {{open_drain_low, open_drain_low}, {push_high, release}};
    CHECK(audit_two_wire_bus(b).passed);
    b.i3c_phases.back().target = open_drain_low;
    CHECK(audit_two_wire_bus(b).contention);
    CHECK_FALSE(audit_two_wire_bus(b).passed);
    b.i3c_phases.back() = {push_low, push_high};
    CHECK(audit_two_wire_bus(b).contention);
    b.i3c_phases.back() = {release, push_high};
    b.longest_i3c_clock_high_ns = 50;
    CHECK(audit_two_wire_bus(b).filter_incompatible);
    CHECK_FALSE(audit_two_wire_bus(b).passed);
    b.longest_i3c_clock_high_ns = 40;
    b.legacy_filter_ns = 49;
    CHECK_FALSE(audit_two_wire_bus(b).passed);
    b.legacy_filter_ns = 0;
    CHECK_THROWS_AS(audit_two_wire_bus(b), std::invalid_argument);
    b.legacy_target.reset();
    CHECK_THROWS_AS(audit_two_wire_bus(b), std::invalid_argument);
    b.legacy_target = false;
    CHECK(audit_two_wire_bus(b).passed);
    b.i3c_phases.front().controller = unknown;
    CHECK_THROWS_AS(audit_two_wire_bus(b), std::invalid_argument);
}

TEST_CASE("An aged optocoupler must saturate and release in time", "[item808]") {
    Optocoupler p{0.005, 0.50, 0.50, 5, 0.2, 1000, 50, 1100};
    const auto low = audit_optocoupler(p);
    CHECK(low.available_a == Approx(0.00125));
    CHECK(low.required_a == Approx(0.0048));
    CHECK_FALSE(low.saturated);
    CHECK_FALSE(low.passed);
    p.pullup_ohm = 10000;
    const auto high = audit_optocoupler(p);
    CHECK(high.passed);
    CHECK(high.rise_ns == Approx(1098.61229));
    CHECK(high.margin_a == audit_optocoupler(p).margin_a);
    p.led_a = 4 * high.required_a;
    CHECK_FALSE(audit_optocoupler(p).saturated);
    p.led_a = 0.005;
    p.max_rise_ns = 1000;
    CHECK_FALSE(audit_optocoupler(p).passed);
    p.aging_loss = 0.30;
    CHECK(audit_optocoupler(p).aged_ctr == Approx(0.35));
    p.output_pf = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(audit_optocoupler(p), std::invalid_argument);
    CHECK_THROWS_AS(audit_optocoupler({}), std::invalid_argument);
}
}  // namespace
