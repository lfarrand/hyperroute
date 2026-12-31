// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/kicad_pcb.hpp"
#include "kr/shunt_spreading_audit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

namespace {
using namespace kr;
using Catch::Approx;

ShuntSide strip(double x, double oz) {
    ShuntSide side;
    side.copper_oz = oz;
    side.pours = {{x + 200, 0, x + 1000, 1000}};
    side.alloy = {x, 0, x, 1000};
    side.feed = {x + 1000, 0, x + 1000, 1000};
    return side;
}

ShuntFixture strips() {
    ShuntFixture f{strip(0, 1), strip(2000, 2), .001, 10, 20, 80, 100, 2};
    f.positive.pads = {{0, 0, 200, 1000}};
    f.negative.pads = {{2000, 0, 2200, 1000}};
    f.positive.taps = {{{0, 500}}, {{321, 500}}};
    f.negative.taps = {{{2000, 500}}, {{2777, 500}}};
    return f;
}

const SenseChain chain{100e-6, 0., 0., {.03, .04, 0., 0.}, 0., 0., 10e-6, .002, 22., 22., .75};
const LowSidePwm pwm{30000, .91, 48, .5e-6, .75e-6, .5e-6};

TEST_CASE("Each sense pair uses its own copper drop and drift after calibration", "[793][shunt_audit]") {
    const auto result = audit_shunt_spreading(strips(), chain, pwm);
    REQUIRE_FALSE(result.unassessed());
    REQUIRE(result.taps.size() == 2);
    const auto& kelvin = result.taps[0];
    CHECK_FALSE(kelvin.non_equipotential);
    CHECK(kelvin.ambient_budget.gain_fraction.rss == Approx(.05));
    CHECK(kelvin.ambient_budget.gain_fraction.worst == Approx(.07));
    CHECK(kelvin.ambient_budget.raw_a.rss < *chain.trip_error_limit_a);
    CHECK(kelvin.ambient_budget.raw_a.worst == Approx(.8));
    CHECK_FALSE(kelvin.raw_trip_ok);
    CHECK(kelvin.zeroed_trip_ok);
    CHECK(kelvin.calibrated_trip_ok);

    // The exact sheet resistance is rho times the length over the cross section.
    const auto& tap = result.taps[1];
    const double pickup = 1.724e-8 * (.321 / 35e-6 + .777 / 70e-6);
    const double drift = pickup * .00393 * 60;
    CHECK(tap.non_equipotential);
    CHECK(tap.pickup_ohm == Approx(pickup));
    CHECK(tap.drift_ohm == Approx(drift));
    CHECK(tap.hot.indicated_a == Approx(10 + 10000 * (pickup + drift)));
    CHECK(tap.hot_budget.raw_a.worst == Approx(.8 + 10000 * (pickup + drift)));
    CHECK(tap.hot_budget.zeroed_a.worst == Approx(.71 + 10000 * (pickup + drift)));
    CHECK(tap.ambient_budget.calibrated_a.worst == Approx(.03));
    CHECK(tap.hot_budget.calibrated_a.worst == Approx(.03 + 10000 * drift));
    CHECK_FALSE(tap.calibrated_trip_ok);
}

TEST_CASE("A clipped window or excess ADC impedance blocks all trip modes", "[793][shunt_audit]") {
    auto input = chain;
    input.trip_error_limit_a = 20;
    auto drive = pwm;
    auto run = [&] { return audit_shunt_spreading(strips(), input, drive); };
    auto result = run();
    REQUIRE_FALSE(result.unassessed());
    CHECK(result.window.voltage_cap_v == Approx(43.68));
    CHECK(result.taps[0].raw_trip_ok);
    SECTION("Blanking time consumes the remaining interval") {
        drive.blank_s = .51e-6;
        result = run();
        CHECK(result.window.clipped);
        CHECK(result.window.required_s > result.window.available_s);
    }
    SECTION("The ADC cannot settle") {
        input.source_ohm = 22.01;
        result = run();
        CHECK_FALSE(result.window.clipped);
        REQUIRE_FALSE(result.unassessed());
        CHECK_FALSE(result.taps[0].hot_budget.adc_settled);
    }
    REQUIRE_FALSE(result.unassessed());
    for (const auto& tap : result.taps) {
        CHECK_FALSE(tap.raw_trip_ok);
        CHECK_FALSE(tap.zeroed_trip_ok);
        CHECK_FALSE(tap.calibrated_trip_ok);
    }
}

TEST_CASE("No incomplete shunt audit can return a trip decision", "[793][shunt_audit]") {
    auto f = strips();
    auto input = chain;
    auto drive = pwm;
    auto check = [&](ShuntIssue issue) {
        const auto result = audit_shunt_spreading(f, input, drive);
        CHECK(result.unassessed());
        CHECK(result.issue == issue);
        CHECK(result.taps.empty());
    };
    f.negative.copper_oz.reset();
    check(ShuntIssue::missing_copper_weight);
    f.negative.copper_oz = std::numeric_limits<double>::infinity();
    check(ShuntIssue::missing_copper_weight);
    f.negative.copper_oz = 2;
    f.positive.pours.clear();
    check(ShuntIssue::missing_pour);
    f = strips();
    f.nominal_ohm = .0101;
    check(ShuntIssue::invalid_geometry_or_mesh);
    f.nominal_ohm = .010;
    CHECK_FALSE(audit_shunt_spreading(f, input, drive).unassessed());
    input.gain_residual_fraction.reset();
    check(ShuntIssue::incomplete_chain);
    drive.acquisition_s.reset();
    check(ShuntIssue::incomplete_window);
}

KiCadPcb coupon() {
    KiCadPcb pcb;
    KiCadFootprint fp;
    fp.reference = "R1";
    for (int i = 0; i < 2; ++i) {
        KiCadPad pad;
        pad.footprint_ref = fp.reference;
        pad.pad_number = i ? "2" : "1";
        pad.pad_type = "smd";
        pad.pad_shape = "rect";
        pad.net_name = i ? "OUT" : "IN";
        pad.copper_layers = {"F.Cu"};
        pad.position_um = {100. + 2000 * i, 500};
        pad.size_um = {1000, 200};
        pad.rotation_deg = 90;
        fp.pads.push_back(pad);
        KiCadSegment trace;
        trace.layer = "F.Cu";
        trace.net_name = pad.net_name;
        trace.width_um = 50;
        trace.start_um = i ? Vec2{2200, 500} : Vec2{-100, 500};
        trace.end_um = i ? Vec2{2000, 1500} : pad.position_um;
        pcb.segments.push_back(trace);
    }
    pcb.footprints.push_back(fp);
    return pcb;
}

TEST_CASE("KiCad uses the first edge on the trace instead of the pad centre", "[793][shunt_audit]") {
    auto pcb = coupon();
    ShuntFixture f{strip(0, 1), strip(2000, 2), .001, 10, 20, 80, 100, 2};
    auto run = [&] { return audit_shunt_spreading_kicad(pcb, f, {"R1:1", 0}, {"R1:2", 1}, chain, pwm); };
    const auto result = run();
    REQUIRE_FALSE(result.unassessed());
    REQUIRE(result.taps.size() == 1);
    const auto& tap = result.taps.front();
    CHECK(tap.positive.xy.x == 0);
    CHECK(tap.positive.xy.y == 500);
    CHECK(tap.negative.xy.x == 2100);
    CHECK(tap.negative.xy.y == 1000);
    CHECK(tap.pickup_ohm == Approx(1.724e-8 * .1 / 70e-6));

    SECTION("A trace enters the pour before the pad") {
        pcb.segments[0].start_um = {1200, 500};
        const auto outer = run();
        REQUIRE_FALSE(outer.unassessed());
        CHECK(outer.taps.front().positive.xy.x == 1000);
        CHECK(outer.taps.front().pickup_ohm > tap.pickup_ohm);
    }
    SECTION("A vertical trace can miss the pad and enter the power trace") {
        pcb.segments[0].start_um = {400, -300};
        pcb.segments[0].end_um = {400, 500};
        const auto outer = run();
        REQUIRE_FALSE(outer.unassessed());
        CHECK(outer.taps.front().positive.xy.x == 400);
        CHECK(outer.taps.front().positive.xy.y == 0);
    }
    SECTION("A trace crosses two separate copper regions") {
        f.positive.pours.push_back({-80, 0, -50, 1000});
        CHECK(run().issue == ShuntIssue::invalid_entry);
    }
    SECTION("The contact does not have a unique supported entry") {
        auto& pad = pcb.footprints.front().pads.front();
        pad.size_um.x = 0;
        CHECK(run().issue == ShuntIssue::invalid_entry);
        pad.size_um.x = 1000;
        pad.pad_shape = "roundrect";
        CHECK(run().issue == ShuntIssue::invalid_entry);
        pad.pad_shape = "rect";
        pcb.segments[0].start_um = {10, 200};
        CHECK(run().issue == ShuntIssue::invalid_entry);
        pcb.segments[0].start_um = {-100, 500};
        pcb.segments[0].layer = "B.Cu";
        CHECK(run().issue == ShuntIssue::invalid_entry);
        pcb.segments[0].layer = "F.Cu";
        pcb.segments[1].net_name = "IN";
        CHECK(run().issue == ShuntIssue::invalid_entry);
        pcb.footprints.front().pads[1].net_name = "IN";
        CHECK(run().issue == ShuntIssue::invalid_entry);
        pcb.footprints.front().dnp = true;
        CHECK(run().issue == ShuntIssue::invalid_entry);
        pcb.segments.clear();
        CHECK(run().issue == ShuntIssue::invalid_entry);
    }
}
}  // namespace
