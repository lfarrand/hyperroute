// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/backpower_audit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>

namespace {
using namespace kr;
namespace bp = kr::backpower;

bp::Domain sensor_domain() {
    bp::Domain domain{"VSW", 3, .3, 20e6, 150, {}};
    for (const auto* net : {"SDA", "SCL"}) {
        PinVoltageCheckResult check;
        check.input_net = net;
        check.supply_net = domain.rail;
        check.spec.input = {"U1", net};
        check.spec.supply = PadRef{"U1", "VDD"};
        check.spec.state = PowerState::Shutdown;
        check.spec.maximum = {std::nullopt, "Fixture A, table 1", true};
        check.spec.above_supply = {300000, "Fixture A, table 2"};
        // Note 33 uses this forward curve at 27 degrees C.
        domain.buses.push_back({net, {{check, 1e-14, .025865}}, bp::Pull::always_on, 4700, .9,
                                mcu_cosim::Pin{"MCU", net}, false});
    }
    return domain;
}

bp::ShutdownMode sleep_mode() {
    bp::ShutdownMode mode;
    mode.mode = "sleep";
    for (const auto* net : {"SCL", "SDA"}) {
        mcu_cosim::Sample sample{10, mode.mode, {"MCU", net}, mcu_cosim::Direction::Input, true};
        mode.drives.push_back({sample, {}, {}});
    }
    return mode;
}

bp::Result run_mode(const bp::Domain& domain, const bp::ShutdownMode& mode) {
    return bp::audit_shutdown(domain, {&mode, 1}).at(0);
}

bool reports(const bp::Result& result, const std::string& code, const std::string& subject) {
    return std::ranges::any_of(result.findings, [&](const auto& finding) {
        return finding.code == "backpower." + code && finding.subject == subject &&
               !finding.ranked_fixes.empty();
    });
}

void unassessed(const bp::Result& result) {
    CHECK_FALSE(result.assessed);
    REQUIRE_FALSE(result.findings.empty());
    CHECK(result.findings.front().code == "backpower.unassessed");
}

TEST_CASE("Shutdown modes share the rail and keep separate MCU snapshots", "[backpower]") {
    auto domain = sensor_domain();
    const auto sleep = sleep_mode();
    auto low = sleep;
    low.mode = "drive";
    for (auto& drive : low.drives) {
        drive.sample.mode = low.mode;
        drive.sample.direction = mcu_cosim::Direction::OpenDrain;
        drive.sample.high = false;
        drive.drive_low_ohm = 50;
    }
    auto partial = sleep;
    partial.drives.pop_back();
    const std::array modes{sleep, partial, low};
    const auto results = bp::audit_shutdown(domain, modes);
    REQUIRE(results.size() == 3);
    CHECK(results == bp::audit_shutdown(domain, modes));
    REQUIRE(results[0].assessed);
    CHECK(results[0].discharge_a == Catch::Approx(.94e-3).epsilon(.02));
    CHECK(results[0].lines.at(0).bus_v == Catch::Approx(.78).epsilon(.02));
    CHECK(reports(results[0], "bus_held_low", "SDA"));
    CHECK(reports(results[0], "discharge_leak", "VSW"));
    unassessed(results[1]);
    CHECK(reports(results[1], "unassessed", "SDA"));
    REQUIRE(results[2].assessed);
    CHECK(results[2].battery_a == Catch::Approx(1.26e-3).epsilon(.02));
    CHECK(reports(results[2], "drive_low_short", "SCL"));

    domain.discharge_ohm.reset();
    const auto floating = run_mode(domain, sleep);
    CHECK(floating.rail_v == Catch::Approx(2.59).epsilon(.02));
    CHECK(reports(floating, "reset_hold_prevented", "VSW"));
    domain.discharge_ohm = 150;
    for (auto& bus : domain.buses) bus.pull = bp::Pull::switched;
    const auto switched = run_mode(domain, sleep);
    REQUIRE(switched.assessed);
    CHECK(switched.battery_a == 0);
    auto retained = sleep;
    for (auto& drive : retained.drives) drive.retained_pull_ohm = 13000;
    const auto leak = run_mode(domain, retained);
    REQUIRE(leak.assessed);
    CHECK(leak.battery_a == Catch::Approx(.36e-3).epsilon(.02));
}

TEST_CASE("Shutdown rejects missing limits and inconsistent MCU snapshots", "[backpower]") {
    unassessed(bp::audit_shutdown(sensor_domain(), {}).at(0));
    auto reject = [](auto change) {
        auto domain = sensor_domain();
        auto mode = sleep_mode();
        change(domain.buses.front().pins.front(), mode.drives);
        unassessed(run_mode(domain, mode));
    };
    reject([](auto& pin, auto&) { pin.check.spec.above_supply = {}; });
    reject([](auto& pin, auto&) { pin.check.spec.maximum.source = " \t"; });
    reject([](auto& pin, auto&) { pin.check.spec.maximum.uv = 5000000; });
    reject([](auto& pin, auto&) { pin.check.spec.above_supply.uv.reset(); });
    reject([](auto& pin, auto&) { pin.check.spec.state = PowerState::Normal; });
    reject([](auto& pin, auto&) { pin.check.input_net = "other"; });
    reject([](auto& pin, auto&) { pin.check.supply_net = "other"; });
    reject([](auto& pin, auto&) { pin.check.gaps.push_back(PinVoltageGap::PartNotFitted); });
    reject([](auto& pin, auto&) { pin.check.gaps.push_back(PinVoltageGap::LimitMissing); });
    reject([](auto& pin, auto&) { pin.check.spec.supply.reset(); });
    reject([](auto& pin, auto&) { pin.saturation_a = 0; });
    reject([](auto&, auto& drives) { drives[1].sample.mode = "run"; });
    reject([](auto&, auto& drives) { drives[1].sample.timestamp_us++; });
    reject([](auto&, auto& drives) { drives[1] = drives[0]; });
    reject([](auto&, auto& drives) { drives[1].sample.pin.device_ref = "U3"; });
}

TEST_CASE("Shutdown keeps the lower of two limits on one pin", "[backpower]") {
    auto domain = sensor_domain();
    auto& spec = domain.buses.front().pins.front().check.spec;
    spec.above_supply = {900000, "Table 1"};
    spec.maximum = {700000, "Table 2"};
    const auto both = run_mode(domain, sleep_mode());
    REQUIRE(both.assessed);
    CHECK(reports(both, "abs_max_exceeded", "U1.SDA"));
    spec.above_supply.uv = 300000;
    const auto exceeded = run_mode(domain, sleep_mode());
    CHECK(std::ranges::count_if(exceeded.findings, [](const auto& finding) {
        return finding.code == "backpower.abs_max_exceeded" && finding.subject == "U1.SDA";
    }) == 1);
    spec.above_supply.uv = 900000;
    spec.maximum.uv = 3300000;
    CHECK_FALSE(reports(run_mode(domain, sleep_mode()), "abs_max_exceeded", "U1.SDA"));
    spec.above_supply.uv.reset();
    unassessed(run_mode(domain, sleep_mode()));
    spec.above_supply.not_applicable = true;
    const auto fixed = run_mode(domain, sleep_mode());
    REQUIRE(fixed.assessed);
    CHECK(fixed.lines.at(0).clamp_a == 0);
    CHECK(fixed.lines.at(0).bus_v == 3);
    CHECK(fixed.lines.at(1).clamp_a > 0);
}

TEST_CASE("Shutdown verifies the open FET on the actual pin pair", "[backpower]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6)) (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
      (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
      (footprint "T" (layer "F.Cu") (at 2 2) (property "Reference" "MCU")
        (pad "SDA" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "LIVE")))
      (footprint "T" (layer "F.Cu") (at 8 2) (property "Reference" "Q1")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "LIVE"))
        (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net "SDA")))
      (footprint "T" (layer "F.Cu") (at 16 2) (property "Reference" "U1")
        (pad "SDA" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "SDA"))
        (pad "VDD" smd rect (at 0 3) (size 1 1) (layers "F.Cu") (net "VSW")))
      (segment (start 2 2) (end 8 2) (width 0.2) (layer "F.Cu") (net "LIVE"))
      (segment (start 10 2) (end 16 2) (width 0.2) (layer "F.Cu") (net "SDA"))))");
    auto domain = sensor_domain();
    domain.buses.pop_back();
    auto& bus = domain.buses.front();
    auto& pin = bus.pins.front();
    pin.check = check_pin_voltages(ThermalDcBoard::from_kicad_pcb(pcb), {pin.check.spec}).at(0);
    bus.gated = true;
    auto mode = sleep_mode();
    mode.drives.erase(mode.drives.begin());
    unassessed(run_mode(domain, mode));
    ProtectionStateSpec gate{"sleep", {"MCU.SDA"}, {"U1.SDA"}, {{"MCU.SDA", "U1.SDA"}},
                             {{"Q1", {{"1", "2"}}, "Gate table"}}};
    ProtectionCheckSpec check{"I2C", "Sheet 1", {}, {gate}};
    mode.isolation = audit_protection_checks(pcb, {check}).at(0).states.at(0);
    REQUIRE(mode.isolation->status == ProtectionStatus::Pass);
    const auto result = run_mode(domain, mode);
    REQUIRE(result.assessed);
    CHECK(result.battery_a == 0);
    CHECK(result.lines.at(0).bus_v == 3);
    pin.check.spec.above_supply.source.clear();
    unassessed(run_mode(domain, mode));
    pin.check.spec.above_supply.source = "Table 2";
    // A second line can still raise the rail behind the open FET.
    auto coupled = domain;
    coupled.buses[0].pull = bp::Pull::switched;
    coupled.buses[0].pins[0].check.spec.maximum = {1500000, "Table 3"};
    coupled.discharge_ohm.reset();
    coupled.buses.push_back(sensor_domain().buses.at(1));
    coupled.buses[1].controller.reset();
    const auto raised = run_mode(coupled, mode);
    REQUIRE(raised.assessed);
    CHECK(raised.rail_v > 1.5);
    CHECK(raised.lines.at(0).source_a == 0);
    CHECK(reports(raised, "abs_max_exceeded", "U1.SDA"));

    mode.isolation->state = "run";
    unassessed(run_mode(domain, mode));
    mode.isolation->state = "sleep";
    mode.isolation->isolation.at(0).to = "U2.SDA";
    unassessed(run_mode(domain, mode));
    mode.isolation->status = ProtectionStatus::Fail;
    unassessed(run_mode(domain, mode));
}
}  // namespace
