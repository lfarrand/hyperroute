// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bootstrap_zvs_audit.hpp"
#include "kr/mains_mov_fault_coord.hpp"
#include "kr/power_domain_backpower.hpp"
#include "kr/region_infer.hpp"
#include "kr/switching_stress.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <string_view>

namespace {
using Catch::Approx;
namespace bp = kr::backpower;
namespace pr = kr::protection;
namespace gd = kr::gate_drive;
constexpr double huge = std::numeric_limits<double>::max();
constexpr double nan_value = std::numeric_limits<double>::quiet_NaN();

bool has(const auto& result, const std::string& code) {
    return std::ranges::find(result.findings, code) != result.findings.end();
}

void unassessed(const auto& result, const std::string& code = "protection.unassessed") {
    CHECK_FALSE(result.assessed);
    CHECK(has(result, code));
}

auto reference(double x) {
    return Approx(x).epsilon(.02);
}

// Note 33 fixture. Explicit simulated pin curve at 27 C and equivalent
// off-rail load. These test values are not device qualification data.
bp::OffState sensor() {
    bp::OffState s{"sleep", "sensor", 3, .3, 20e6, 150, {}};
    for (const char* net : {"SDA", "SCL"}) {
        bp::Line l;
        l.net = net;
        l.pins = {{"U1." + l.net, "fixture A, abs-max and forward fit", bp::Rating::supply_relative, .3,
                   1e-14, .025865}};
        l.pull = bp::Pull::always_on;
        l.vil_v = .9;
        l.pull_ohm = 4700;
        s.lines.push_back(l);
    }
    return s;
}

bp::Result check_state(const bp::OffState& s) {
    return bp::audit({&s, 1}).at(0);
}
bool found(const bp::Result& r, const std::string& code) {
    return std::ranges::any_of(r.findings, [&](const auto& f) { return f.code == "backpower." + code; });
}

TEST_CASE("792 shared discharge, floating rail, sleep pulls and topology fixes", "[backpower]") {
    auto original = sensor(), floating = original, driven = original, switched = original,
         isolated = original;
    floating.discharge_ohm.reset();
    for (auto& l : driven.lines) {
        l.mcu =
            kr::mcu_cosim::Sample{0, "sleep", {"MCU", l.net}, kr::mcu_cosim::Direction::OpenDrain, false};
        l.drive_low_ohm = 50;
    }
    for (auto& l : isolated.lines)
        l.isolated = true;
    for (auto& l : switched.lines)
        l.pull = bp::Pull::switched;
    auto retained = switched;
    for (auto& l : retained.lines) {
        l.mcu = kr::mcu_cosim::Sample{0, "sleep", {"MCU", l.net}, kr::mcu_cosim::Direction::Input, true};
        l.retained_pull_ohm = 13000;
    }
    const std::array states{original, floating, driven, retained, switched, isolated};
    const auto result = bp::audit(states);
    REQUIRE(result.size() == states.size());
    CHECK(result == bp::audit(states));
    for (const auto& r : result)
        REQUIRE(r.assessed);
    const auto& r = result[0];
    CHECK(r.battery_a == reference(.94e-3));
    CHECK(r.discharge_a == reference(.944e-3));
    CHECK(r.rail_v == reference(.143));
    CHECK(r.lines[0].bus_v == reference(.78));
    CHECK(r.lines[1].clamp_a == Approx(.5 * r.battery_a));
    CHECK(r.por_margin_v > 0);
    CHECK(found(r, "bus_held_low"));
    CHECK(found(r, "discharge_leak"));
    CHECK(found(r, "abs_max_exceeded"));
    CHECK(r.findings[0].ranked_fixes.size() == 3);
    CHECK(result[1].rail_v == reference(2.59));
    CHECK(result[1].por_margin_v < 0);
    CHECK(found(result[1], "reset_hold_prevented"));
    CHECK_FALSE(found(result[1], "discharge_leak"));
    CHECK(result[2].battery_a == reference(1.26e-3));
    CHECK(found(result[2], "drive_low_short"));
    CHECK(result[3].battery_a == reference(.36e-3));
    CHECK(result[4].battery_a == 0);
    CHECK(result[5].battery_a == 0);
    CHECK(result[5].lines[0].bus_v == Approx(3));
    for (auto& l : retained.lines)
        l.pull = bp::Pull::absent;
    CHECK(check_state(retained).battery_a == reference(.36e-3));
}

TEST_CASE("792 fixed ratings, multiple clamps and missing metadata", "[backpower]") {
    CHECK(found(bp::audit({}).at(0), "unassessed"));
    auto s = sensor();
    for (auto& l : s.lines)
        l.pins[0] = {l.net, "fixture B", bp::Rating::fixed_voltage, 6};
    const auto safe = check_state(s);
    CHECK(safe.assessed);
    CHECK(safe.findings.empty());
    s.lines.front().pins.front().maximum_v = 2;
    CHECK(found(check_state(s), "abs_max_exceeded"));
    for (auto& l : s.lines)
        l.pull = bp::Pull::absent;
    CHECK(check_state(s).battery_a == 0);
    s = sensor();
    auto other = s.lines[0].pins[0];
    other.name = "U2.SDA";
    s.lines[0].pins.push_back(other);
    CHECK(check_state(s).lines[0].bus_v < check_state(sensor()).lines[0].bus_v);
    auto reject = [](auto edit) {
        auto state = sensor();
        edit(state, state.lines[0], state.lines[0].pins[0]);
        auto r = check_state(state);
        CHECK_FALSE(r.assessed);
        CHECK(found(r, "unassessed"));
    };
    reject([](auto&, auto& l, auto& p) {
        l.isolated = true;
        p.datasheet = " ";
    });
    reject([](auto&, auto&, auto& p) { p.maximum_v = 0; });
    reject([](auto&, auto&, auto& p) { p.saturation_a = 0; });
    reject([](auto&, auto&, auto& p) { p.ideality_times_thermal_v = nan_value; });
    reject([](auto&, auto&, auto& p) { p.rating = bp::Rating::unknown; });
    reject([](auto&, auto& l, auto&) { l.pins.clear(); });
    reject([](auto&, auto& l, auto&) { l.pull = bp::Pull::unknown; });
    reject([](auto&, auto& l, auto&) { l.retained_pull_ohm = 13000; });
    reject([](auto&, auto& l, auto&) { l.mcu = kr::mcu_cosim::Sample{}; });
    reject([](auto&, auto& l, auto&) {
        l.mcu = kr::mcu_cosim::Sample{0, "sleep", {"M", "2"}, kr::mcu_cosim::Direction::Analog, false};
    });
    reject([](auto& state, auto&, auto&) { state.discharge_ohm = 0; });
    reject([](auto& state, auto&, auto&) { state.off_load_ohm = 0; });
    reject([](auto& state, auto&, auto&) { state.always_on_v = huge; });
}

// Note 35. The heating curve is uninterrupted unless a clearing device acts.
pr::Mov small_mov() {
    return {"disc A", 130, 205, 184.5, 28, 24.4, 36 / 24.4};
}
pr::Mov large_mov() {
    return {"disc B", 150, 240, 216, 28.6, 24.4, 36 / 24.4};
}
pr::Tov fault() {
    return {120, 180, 25, 240, pr::Disconnect::none, -300, {}, {}};
}

TEST_CASE("794 broken neutral, both tolerance corners and thermal cutout", "[mov]") {
    auto t = fault();
    auto a = pr::broken_neutral(small_mov(), t);
    REQUIRE(a.assessed);
    CHECK(a == pr::broken_neutral(small_mov(), t));
    CHECK(has(a, "mov.voltage_ratio"));
    CHECK(has(a, "mov.runaway"));
    CHECK(std::ranges::count(a.findings, "mov.runaway") == 1);
    CHECK(has(a.nominal, "mov.runaway"));
    CHECK(has(a.low, "mov.runaway"));
    REQUIRE(a.nominal.to_180_s);
    REQUIRE(a.nominal.to_300_s);
    CHECK(*a.nominal.to_180_s == reference(18));
    CHECK(*a.nominal.to_300_s == reference(43));
    CHECK(a.nominal.watts == reference(16.2));
    CHECK(a.nominal.rms_a == reference(.14));
    CHECK(a.low.rms_a > 2.5);
    auto b = pr::broken_neutral(large_mov(), t);
    REQUIRE(b.assessed);
    CHECK(b.voltage_ratio == 1.25);
    CHECK_FALSE(has(b, "mov.voltage_ratio"));
    CHECK(has(b, "mov.missing_disconnect"));
    CHECK(b.nominal.final_c == reference(30));
    CHECK(b.low.final_c == reference(124));
    CHECK_FALSE(b.low.to_180_s);
    auto high = large_mov();
    high.rating_rms_v = 240;
    CHECK(has(pr::broken_neutral(high, t), "mov.missing_disconnect"));
    high.rating_rms_v = 241;
    CHECK_FALSE(has(pr::broken_neutral(high, t), "mov.missing_disconnect"));
    t.disconnect = pr::Disconnect::thermal_link;
    t.disconnect_c = 180;
    auto cut = pr::broken_neutral(small_mov(), t);
    REQUIRE(cut.assessed);
    CHECK(cut.nominal.peak_c == Approx(180));
    CHECK(cut.nominal.final_c < 26);
    CHECK_FALSE(has(cut, "mov.runaway"));
    t.disconnect = pr::Disconnect::coupled_ptc;
    unassessed(pr::broken_neutral(small_mov(), t));
    t.ptc_residual_w = .2;
    auto limited = pr::broken_neutral(small_mov(), t);
    CHECK(limited.nominal.final_c == reference(30));
    CHECK(limited.nominal.residual_j == reference(44));
    CHECK(has(limited, "mov.residual_heat"));
}

TEST_CASE("794 coordinated upstream clearing and missing TOV data", "[mov]") {
    auto t = fault();
    t.upstream = pr::Trip{"line fuse", {{1, .5}, {4, .01}}, .5, 50, 250, 20};
    auto r = pr::broken_neutral(small_mov(), t);
    REQUIRE(r.assessed);
    CHECK_FALSE(r.nominal.action_s);
    CHECK(has(r, "fault.no_clearing"));
    REQUIRE(r.low.action_s);
    CHECK(r.low.cleared_by_upstream);
    CHECK(has(r.nominal, "fault.no_clearing"));
    CHECK_FALSE(has(r.low, "fault.no_clearing"));
    auto linked = t;
    linked.disconnect = pr::Disconnect::thermal_link;
    linked.disconnect_c = 180;
    const auto coordinated = pr::broken_neutral(small_mov(), linked);
    REQUIRE(coordinated.assessed);
    CHECK_FALSE(coordinated.nominal.cleared_by_upstream);
    CHECK(coordinated.low.cleared_by_upstream);
    CHECK_FALSE(has(coordinated, "fault.no_clearing"));
    CHECK(*r.low.action_s < *r.low.to_180_s);
    CHECK(r.low.i2t_a2s == Approx(r.low.rms_a * r.low.rms_a * *r.low.action_s));
    t.upstream->seconds_by_amp.clear();
    unassessed(pr::broken_neutral(small_mov(), t));
    t = fault();
    auto m = small_mov();
    m.source.clear();
    unassessed(pr::broken_neutral(m, t));
    m = small_mov();
    m.alpha = 0;
    unassessed(pr::broken_neutral(m, t));
    m = small_mov();
    m.low_1ma_v = 0;
    unassessed(pr::broken_neutral(m, t));
    t.fault_rms_v = huge;
    unassessed(pr::broken_neutral(small_mov(), t));
    t = fault();
    t.ambient_c = 200;
    CHECK(pr::broken_neutral(small_mov(), t).nominal.to_180_s == 0);
    t.disconnect = pr::Disconnect::thermal_link;
    unassessed(pr::broken_neutral(small_mov(), t));
}

pr::Surge pulse() {
    // Reduced 8/20 loaded pulse, 2 ohm generator. Explicit fixture assumptions
    // for the plateau, tail, bridge path and high-current MOV slope.
    return {
        {{0, 0}, {8e-6, 1000}, {14e-6, 1000}, {20e-6, 500}, {40e-6, 0}}, 2, .7, 47e-6, 170, 400, .046, 80};
}
TEST_CASE("794 combination wave into a rectified bulk capacitor", "[mov]") {
    auto s = pulse();
    const auto r = pr::surge(large_mov(), s);
    REQUIRE(r.assessed);
    CHECK(r == pr::surge(large_mov(), s));
    CHECK(r.open_peak_v == Approx(2000));
    CHECK(r.bare_bulk_v == reference(429));
    CHECK(r.protected_bulk_v == reference(303));
    CHECK(has(r, "surge.bare_overvoltage"));
    CHECK_FALSE(has(r, "surge.bulk_overvoltage"));
    s.rating_v = 250;
    s.mov_limit_j = 1;
    const auto weak = pr::surge(large_mov(), s);
    CHECK(has(weak, "surge.bulk_overvoltage"));
    CHECK(has(weak, "surge.mov_energy"));
    s.mov_series_ohm.reset();
    unassessed(pr::surge(large_mov(), s));
    s = pulse();
    s.short_a_by_s[1].first = 0;
    unassessed(pr::surge(large_mov(), s));
    s = pulse();
    s.bulk_f = std::numeric_limits<double>::denorm_min();
    unassessed(pr::surge(large_mov(), s));
    s = pulse();
    for (auto& point : s.short_a_by_s)
        point.second = 0;
    unassessed(pr::surge(large_mov(), s));
}

pr::Trip trip() {
    return {"test time-current envelope", {{1, 1}, {4.72, .00082}, {10, .0002}}, .5, 50, 32, .03};
}
pr::Port port() {
    return {5, 23, .5, 4.72, 300};
}
TEST_CASE("794 chip fuse breaking, melt envelope, derating and path stress", "[fault]") {
    pr::ChipFuse f{trip(), {{0, 1}, {23, 1}, {80, .7}}, .5, .01, 10000};
    auto p = port();
    auto r = pr::chip_fuse(f, p, .005);
    REQUIRE(r.assessed);
    CHECK(r.findings.empty());
    CHECK(r == pr::chip_fuse(f, p, .005));
    REQUIRE(r.trip_s);
    CHECK(*r.trip_s == Approx(.00082));
    CHECK(r.i2t_a2s == Approx(.00082 * 4.72 * 4.72));
    CHECK(r.residual_a == Approx(.0005));
    CHECK(r.residual_j == Approx(.0025 * (300 - .00082)));
    p.ambient_c = 70;
    f.trip.path_limit_a2s = .01;
    r = pr::chip_fuse(f, p, .02);
    CHECK(has(r, "fuse.derating"));
    CHECK(has(r, "fuse.inrush_i2t"));
    CHECK(has(r, "fault.path_i2t"));
    p.fault_a = 51;
    r = pr::chip_fuse(f, p, 0);
    CHECK(has(r, "fault.interrupt_rating_exceeded"));
    CHECK_FALSE(r.trip_s);
    p.fault_a = .75;
    unassessed(pr::chip_fuse(f, p, 0));
    p.fault_a = 20;
    unassessed(pr::chip_fuse(f, p, 0));
    p = port();
    f.trip.seconds_by_amp[1].second = 2;
    unassessed(pr::chip_fuse(f, p, 0));
    f.trip = trip();
    f.trip.source.clear();
    unassessed(pr::chip_fuse(f, p, 0));
    f.trip = trip();
    f.rating_fraction_by_c = {{-huge, 1}, {huge, .5}};
    unassessed(pr::chip_fuse(f, p, 0));
    f.rating_fraction_by_c.clear();
    unassessed(pr::chip_fuse(f, p, 0));
}

TEST_CASE("794 tripped PPTC remains a heater across ambient corners", "[fault]") {
    pr::Pptc f{trip(), {{0, .6}, {23, .5}, {60, .3}}, 1, 123, 127};
    f.trip.seconds_by_amp = {{1, 20}, {5.58, .078}, {10, .02}};
    auto p = port();
    p.fault_a = 5.58;
    auto hot = pr::pptc(f, p, .54, .25);
    REQUIRE(hot.assessed);
    CHECK(hot == pr::pptc(f, p, .54, .25));
    CHECK(hot.trip_s == .078);
    CHECK(hot.residual_c == 123);
    CHECK(hot.residual_w == reference(.79));
    CHECK(hot.residual_a == reference(.160));
    CHECK(hot.residual_j == Approx(hot.residual_w * (300 - .078)));
    CHECK(has(hot, "pptc.residual_heat"));
    CHECK(has(hot, "pptc.r1_drop"));
    p.ambient_c = 0;
    const auto cold = pr::pptc(f, p, .54, .5);
    REQUIRE(cold.assessed);
    CHECK(cold.residual_a == reference(.197));
    CHECK(cold.residual_w == Approx(123. / 127));
    CHECK(cold.residual_w == Approx(cold.residual_a * (p.v - .54 * cold.residual_a)));
    CHECK(cold.residual_c == 123);
    CHECK(cold.residual_j == Approx(cold.residual_w * (300 - .078)));
    p.ambient_c = 50;
    CHECK(has(pr::pptc(f, p, .54, .5), "pptc.hold_derating"));
    p.fault_a = .4;
    unassessed(pr::pptc(f, p, .54, .5)); // Above the hot hold curve but below guaranteed trip.
    p.fault_a = .3;
    const auto below_hold = pr::pptc(f, p, .54, .5);
    REQUIRE(below_hold.assessed);
    CHECK_FALSE(below_hold.trip_s);
    CHECK_FALSE(below_hold.residual_c);
    p.fault_a = .6;
    unassessed(pr::pptc(f, p, .54, .5));
    p = port();
    f.theta_c_w = 1;
    unassessed(pr::pptc(f, p, .54, .5));
    unassessed(pr::pptc(f, p, 0, .5));
    f.hold_a_by_c.clear();
    unassessed(pr::pptc(f, p, .54, .5));
}

TEST_CASE("794 thermal vias can prevent eFuse shutdown and PGTH can miss the short", "[fault]") {
    pr::EFuse f{"board thermal table", {{0, 74.5}, {8, 41.7}}, .5, 154, .02, 16.9 / 63.9, 1.2, 1.09,
                pr::Tap::input};
    const auto p = port();
    const auto cool = pr::efuse(f, p, 8, .27);
    REQUIRE(cool.assessed);
    CHECK(cool == pr::efuse(f, p, 8, .27));
    CHECK(cool.theta_c_w == 41.7);
    CHECK(cool.steady_c == reference(122));
    CHECK_FALSE(cool.shutdown_s);
    CHECK(has(cool, "efuse.no_thermal_shutdown"));
    CHECK(has(cool, "efuse.pgth_blind"));
    CHECK(cool.heat_j == Approx(2.365 * 300));
    f.tap = pr::Tap::output;
    const auto hot = pr::efuse(f, p, 0, .27);
    CHECK(hot.theta_c_w == 74.5);
    CHECK(hot.steady_c == reference(199));
    REQUIRE(hot.shutdown_s);
    CHECK(hot.i2t_a2s == Approx(.25 * *hot.shutdown_s));
    CHECK_FALSE(has(hot, "efuse.pgth_blind"));
    f.divider_fraction = .1;
    CHECK(has(pr::efuse(f, p, 0, .27), "efuse.pg_never_high"));
    unassessed(pr::efuse(f, p, 9, .27));
    f.tap = pr::Tap::unknown;
    unassessed(pr::efuse(f, p, 0, .27));
    f.tap = pr::Tap::input;
    f.theta_c_w_by_vias.clear();
    unassessed(pr::efuse(f, p, 0, .27));
}

TEST_CASE("794 missing fault data and nonrepresentable fault energy fail closed", "[fault]") {
    auto p = port();
    pr::ChipFuse f{trip(), {{0, 1}, {80, .7}}, .5, .01, 10000};
    p.fault_a = huge;
    unassessed(pr::chip_fuse(f, p, 0));
    p = port();
    f.open_min_ohm = std::numeric_limits<double>::min();
    unassessed(pr::chip_fuse(f, p, 0));
    pr::Pptc poly{trip(), {{0, .6}, {23, .5}}, 1, 123, 127};
    p.normal_a = huge;
    poly.r1_max_ohm = 2;
    unassessed(pr::pptc(poly, p, .54, .5));
    p = port();
    poly.trip.seconds_by_amp.clear();
    unassessed(pr::pptc(poly, p, .54, .5));
    pr::EFuse electronic{"board", {{0, 74.5}, {8, 41.7}}, .5, 154, .02, 16.9 / 63.9, 1.2,
                         1.09,    pr::Tap::output};
    p.exposure_s = huge;
    unassessed(pr::efuse(electronic, p, 8, .27));
    electronic.thermal_j_c = huge;
    unassessed(pr::efuse(electronic, port(), 0, .27));
    auto t = fault();
    t.disconnect = pr::Disconnect::unknown;
    unassessed(pr::broken_neutral(small_mov(), t));
    auto s = pulse();
    s.short_a_by_s.clear();
    unassessed(pr::surge(large_mov(), s));
}

TEST_CASE("794 each screen gives its limits even if the device data are missing", "[mov][fault]") {
    constexpr std::string_view scope = "Offline pre-screen only. No safety or mains regulatory certification.";
    const auto check_missing = [&](const auto& result) {
        unassessed(result);
        CHECK(result.summary() == std::string(scope) + " Unassessed. protection.unassessed");
    };
    check_missing(pr::broken_neutral({}, fault()));
    check_missing(pr::surge({}, pulse()));
    check_missing(pr::chip_fuse({}, port(), 0));
    check_missing(pr::pptc({}, port(), .54, .5));
    check_missing(pr::efuse({}, port(), 0, .27));

    auto t = fault();
    t.disconnect = pr::Disconnect::thermal_link;
    t.disconnect_c = 150;
    const auto quiet = pr::broken_neutral(large_mov(), t);
    REQUIRE(quiet.assessed);
    CHECK(quiet.summary() == std::string(scope) + " No findings.");
    CHECK(pr::surge(large_mov(), pulse()).summary() == std::string(scope) + " surge.bare_overvoltage");
    CHECK(pr::broken_neutral(small_mov(), fault()).summary() ==
          std::string(scope) + " mov.voltage_ratio mov.runaway");
}

TEST_CASE("794 the MOV can overheat at the low knee alone", "[mov]") {
    auto t = fault();
    t.fault_rms_v = 185;
    t.disconnect = pr::Disconnect::thermal_link;
    t.disconnect_c = 230;
    const auto r = pr::broken_neutral(large_mov(), t);
    REQUIRE(r.assessed);
    CHECK(r.nominal.findings.empty());
    CHECK(r.low.peak_c > 180);
    CHECK(r.low.peak_c < 300);
    CHECK(has(r.low, "mov.overtemperature"));
    CHECK(has(r, "mov.overtemperature"));
    CHECK_FALSE(has(r, "mov.runaway"));
}

TEST_CASE("794 the chip fuse must hold the load and reduce the fault current", "[fault]") {
    pr::ChipFuse f{trip(), {{0, 1}, {23, 1}}, 1, .01, 10000};
    auto p = port();
    p.normal_a = .6;
    const auto limited = pr::chip_fuse(f, p, 0);
    REQUIRE(limited.assessed);
    CHECK(limited.allowed_a == f.trip.hold_a);
    CHECK(has(limited, "fuse.derating"));
    p.v = 33;
    const auto over = pr::chip_fuse(f, p, 0);
    CHECK(has(over, "fault.interrupt_rating_exceeded"));
    CHECK_FALSE(over.trip_s);
    p = port();
    p.exposure_s = .0001;
    CHECK(has(pr::chip_fuse(f, p, 0), "fault.no_clearing"));
    f.open_min_ohm = 1;
    unassessed(pr::chip_fuse(f, port(), 0));
    f.open_min_ohm = 10000;
    f.trip.seconds_by_amp.clear();
    unassessed(pr::chip_fuse(f, port(), 0));
}

TEST_CASE("794 inconsistent hold and via curves cannot justify fault clearing", "[fault]") {
    pr::Pptc poly{trip(), {{0, 1.1}, {23, 1}}, 1, 123, 127};
    unassessed(pr::pptc(poly, port(), .54, .5));
    pr::EFuse f{"board", {{0, 74.5}, {8, 41.7}}, .5, 154, .02, 16.9 / 63.9, 1.2, 1.09,
                pr::Tap::output};
    auto p = port();
    p.normal_a = .6;
    CHECK(has(pr::efuse(f, p, 4, .27), "efuse.load_above_limit"));
    p = port();
    const auto mid = pr::efuse(f, p, 4, .27);
    REQUIRE(mid.assessed);
    CHECK(mid.theta_c_w == Approx(58.1));
    REQUIRE(mid.shutdown_s);
    p.exposure_s = *mid.shutdown_s / 2;
    CHECK(has(pr::efuse(f, p, 4, .27), "efuse.no_thermal_shutdown"));
    CHECK(has(pr::efuse(f, p, 4, 4.5), "efuse.pgth_blind"));
    f.theta_c_w_by_vias[0].first = -1;
    unassessed(pr::efuse(f, p, 4, .27));
    f.theta_c_w_by_vias[0].first = 1.5;
    unassessed(pr::efuse(f, p, 4, .27));
    f.theta_c_w_by_vias[0].first = 0;
    f.source = " ";
    unassessed(pr::efuse(f, p, 4, .27));
}

kr::MlccCharge capacitor() {
    kr::PartThermalElectricalRecord p;
    p.role = kr::PartRole::Capacitor;
    p.key.mpn = "test-biased";
    p.dc_bias_capacitance = {{{0, 330e-9}, {11, 220e-9}, {12, 210e-9}},
                             kr::PartValueQualification::MinGuaranteed,
                             "25 C",
                             "test differential curve",
                             "F"};
    return {p, {kr::MlccEvidence::Method::ReversibleDifferential, 0, 12, "fixture sweep"}};
}
gd::Bootstrap driver() {
    return {"gate sweep",
            {{0, 0, 0}, {10, 236e-9, 354e-9}},
            11,
            10,
            8,
            5,
            .4,
            0,
            0,
            0,
            36.4e-6,
            3.6e-6,
            40e-6,
            0,
            {}};
}

TEST_CASE("797 startup and repeated floating gate charge at the biased capacitance", "[bootstrap]") {
    const auto cap = capacitor();
    auto b = driver();
    const auto r = gd::bootstrap(b, &cap);
    REQUIRE(r.assessed);
    CHECK(r == gd::bootstrap(b, &cap));
    CHECK(r.biased_f == Approx(220e-9));
    CHECK(r.typical.gate_dip_v == reference(1.07));
    CHECK(r.maximum.gate_dip_v == reference(1.61));
    CHECK(r.typical.charge_c == Approx(236e-9));
    CHECK(r.maximum.charge_c == Approx(354e-9));
    CHECK(r.typical.cyclic_min_v == Approx(9.485012).margin(1e-5));
    CHECK(r.maximum.margin_v > 0);
    CHECK_FALSE(r.uvlo);
    b.recovery_c = 10e-9;
    b.quiescent_a = .5e-3;
    b.leakage_a = .1e-3;
    b.skipped_refreshes = 1;
    const auto skipped = gd::bootstrap(b, &cap);
    CHECK(skipped.maximum.charge_c == Approx(2 * (354e-9 + .6e-3 * 36.4e-6) + 10e-9));
    CHECK(skipped.uvlo);
    b = driver();
    b.off_min_s = .1e-6;
    CHECK(gd::bootstrap(b, &cap).uvlo);
    b = driver();
    b.startup_low_s = .1e-6;
    CHECK(gd::bootstrap(b, &cap).uvlo);
    b = driver();
    b.off_min_s = 0;
    b.leakage_a = .001;
    auto dc = gd::bootstrap(b, &cap);
    CHECK(dc.starvation);
    CHECK(dc.uvlo);
    b.pump_a = .0005;
    CHECK(gd::bootstrap(b, &cap).starvation);
    b.pump_a = .001;
    CHECK_FALSE(gd::bootstrap(b, &cap).starvation);
    CHECK_FALSE(gd::bootstrap(b, &cap).uvlo);
}

TEST_CASE("797 missing biased capacitance, gate curves and leakage bounds", "[bootstrap]") {
    const auto cap = capacitor();
    unassessed(gd::bootstrap(driver(), nullptr), "bootstrap.unassessed");
    auto reject = [&](auto edit) {
        auto b = driver();
        edit(b);
        unassessed(gd::bootstrap(b, &cap), "bootstrap.unassessed");
    };
    reject([](auto& b) { b.drive_v = 13; });
    reject([](auto& b) { b.source.clear(); });
    reject([](auto& b) { b.gate_charge.clear(); });
    reject([](auto& b) { b.gate_test_v = 11; });
    reject([](auto& b) { b.gate_charge[1].maximum_c = 0; });
    reject([](auto& b) { b.gate_charge.push_back({10, 1, 1}); });
    reject([](auto& b) { b.leakage_a.reset(); });
    reject([](auto& b) { b.diode_v.reset(); });
    reject([](auto& b) { b.recovery_c.reset(); });
    reject([](auto& b) { b.quiescent_a.reset(); });
    reject([](auto& b) { b.pump_a = nan_value; });
    reject([](auto& b) { b.path_ohm = std::numeric_limits<double>::denorm_min(); });
    reject([](auto& b) {
        b.off_min_s = std::numeric_limits<double>::denorm_min();
        b.path_ohm = huge;
    });
    reject([](auto& b) {
        b.leakage_a = huge;
        b.on_max_s = 2;
    });
    reject([](auto& b) { b.gate_charge[1].maximum_c = huge; });
}

// Note 10. Nonlinear fit samples (F), 5 ns effective overlap, 5 nC
// recovery. Effective dead-time voltages differ with current direction.
gd::Commutation bridge() {
    return {"fixture Coss(V)",
            {{0, 1050e-12},
             {1, 783e-12},
             {2, 670e-12},
             {4, 540e-12},
             {8, 440e-12},
             {12, 380e-12},
             {16, 350e-12},
             {24, 300e-12},
             {32, 270e-12},
             {40, 248e-12},
             {48, 227e-12}},
            48,
            50e-9,
            10,
            .96,
            5e-9,
            5e-9,
            1e-6};
}
TEST_CASE("797 nonlinear charge, stored energy, timing and dwell losses", "[zvs]") {
    auto s = bridge();
    const auto soft = gd::zvs(s);
    REQUIRE(soft.assessed);
    CHECK(soft == gd::zvs(s));
    CHECK(soft.qoss_c == reference(16.7e-9));
    CHECK(soft.eoss_j == reference(.325e-6));
    CHECK(soft.swing_j == reference(.80e-6));
    CHECK(soft.minimum_a == reference(.67));
    REQUIRE(soft.energy_minimum_a);
    CHECK(*soft.energy_minimum_a == reference(1.27));
    CHECK(soft.zero_voltage);
    CHECK(soft.dwell_s == Approx(46.647e-9));
    CHECK(soft.turn_on_j == reference(.45e-6));
    CHECK(soft.turn_on_j == soft.diode_j);
    s.current_a = -10;
    s.diode_v = .72;
    const auto hard = gd::zvs(s);
    CHECK(hard.turn_on_j == reference(2.6e-6));
    CHECK(hard.residual_v == 48);
    CHECK(hard.capacitive_j == Approx(soft.swing_j));
    s.current_a = 1.14;
    const auto shortfall = gd::zvs(s);
    REQUIRE(shortfall.energy_residual_v);
    CHECK(*shortfall.energy_residual_v > 3);
    CHECK_FALSE(shortfall.zero_voltage);
    CHECK(shortfall.residual_v == *shortfall.energy_residual_v);
    CHECK(shortfall.dwell_s == 0);
    CHECK(has(shortfall, "zvs.insufficient_energy"));
    s.inductance_h.reset();
    s.current_a = soft.minimum_a * .5;
    const auto half = gd::zvs(s);
    CHECK(half.residual_v == Approx(24));
    CHECK(half.capacitive_j < soft.swing_j / 2);
    CHECK(has(half, "zvs.residual_voltage"));
    s.current_a = soft.minimum_a;
    CHECK(gd::zvs(s).zero_voltage);
    s.current_a = 0;
    CHECK(gd::zvs(s).residual_v == 48);
    s.bus_v = 6;
    s.curve = {{0, 10e-9}, {12, 4e-9}};
    const auto partial = gd::zvs(s);
    CHECK(partial.qoss_c == Approx(51e-9));
    CHECK(partial.eoss_j == Approx(144e-9));
}

TEST_CASE("797 no implicit constant Coss or extrapolation", "[zvs]") {
    auto reject = [](auto edit) {
        auto s = bridge();
        edit(s);
        unassessed(gd::zvs(s), "zvs.unassessed");
    };
    reject([](auto& s) { s.source.clear(); });
    reject([](auto& s) { s.curve.clear(); });
    reject([](auto& s) { s.curve = {{0, 1e-9}, {48, 1e-9}}; });
    reject([](auto& s) { s.curve[1].v = 0; });
    reject([](auto& s) { s.curve[1].farads = nan_value; });
    reject([](auto& s) { s.bus_v = 49; });
    reject([](auto& s) { s.current_a.reset(); });
    reject([](auto& s) { s.recovery_c.reset(); });
    reject([](auto& s) { s.overlap_s.reset(); });
    reject([](auto& s) { s.curve[1].farads = huge; });
    reject([](auto& s) {
        s.current_a = std::numeric_limits<double>::denorm_min();
        s.curve[1].farads = 1;
    });
    reject([](auto& s) {
        s.inductance_h = std::numeric_limits<double>::denorm_min();
        s.curve[1].farads = 1;
    });
    reject([](auto& s) {
        s.current_a = -huge;
        s.overlap_s = 10;
    });
}

TEST_CASE("797 checks the driver and the switch node before it uses the capacitor", "[bootstrap][gate_loop]") {
    const auto cap = capacitor();
    kr::GateLoopSpec loop;
    loop.name = "U1 to Q1";
    loop.drive_net = "HO";
    loop.return_net = "SW";
    loop.driver_pad = {"U1", "1"};
    loop.driver_return_pad = {"U1", "2"};
    std::vector<kr::BootstrapRelation> links{{"C2", "U2", "BST", "SW"}, {"C1", "U1", "BST", "SW"}};
    auto b = driver();
    auto audit = [&] { return kr::audit_bootstrap_gate_loop(loop, links, "C1", b, &cap); };
    SECTION("The driver and capacitor match") {
        const auto good = audit();
        REQUIRE(good.balance.assessed);
        CHECK_FALSE(good.hazard);
        CHECK(good.balance == gd::bootstrap(b, &cap));
        CHECK(good.balance.typical.gate_dip_v == reference(236. / 220));
        CHECK(good.balance.maximum.gate_dip_v == reference(354. / 220));

        b.skipped_refreshes = 1;
        auto bad = audit();
        REQUIRE(bad.hazard);
        CHECK(bad.hazard->finding_code == "GateLoopHazard");
        CHECK(bad.hazard->loop_name == loop.name);
        CHECK(bad.hazard->reason == "bootstrap.uvlo");
        b = driver();
        b.off_min_s = 0;
        b.leakage_a = .001;
        bad = audit();
        REQUIRE(bad.hazard);
        CHECK(bad.hazard->reasons == std::vector<std::string>{"bootstrap.starvation", "bootstrap.uvlo"});
        b.pump_a = .001;
        CHECK_FALSE(audit().hazard);
    }
    SECTION("The evidence is incomplete") {
        SECTION("The gate charge curve is absent") { b.gate_charge.clear(); }
        SECTION("The bias voltage exceeds the curve") { b.drive_v = 13; }
        SECTION("The capacitor has a different reference") { links.back().cap_ref = "C2"; }
        SECTION("The return belongs to another phase") { links.back().switch_net = "SW2"; }
        SECTION("The return belongs to another driver") { loop.driver_return_pad.ref = "U2"; }
        SECTION("The supply is ambiguous") { links.push_back({"C1", "U1", "BST2", "SW"}); }
        SECTION("The supply is ground") { links.back().supply_net = "GND"; }
        SECTION("The return is ground") { links.back().switch_net = loop.return_net = "GND"; }
        const auto missing = audit();
        REQUIRE(missing.hazard);
        unassessed(missing.balance, "bootstrap.unassessed");
    }
}

TEST_CASE("797 gives the startup and refill times at the UVLO threshold", "[bootstrap][gate_loop]") {
    kr::InferBoard board;
    kr::InferPart ic, resistor, ceramic;
    ic.refdes = "U1";
    ic.pins = {{"1", "BST", "BST", ""}, {"2", "MOTOR_PHASE", "PHASE", ""}};
    resistor.refdes = "R1";
    resistor.value = "5R";
    resistor.pins = {{"1", "BST", "", ""}, {"2", "BS_CAP", "", ""}};
    ceramic.refdes = "C1";
    ceramic.pins = {{"1", "BS_CAP", "", ""}, {"2", "MOTOR_PHASE", "", ""}};
    board.parts = {ic, resistor, ceramic};
    board.nets.emplace_back().name = "MOTOR_PHASE";
    const auto links = kr::discover_functional_regions(board).bootstrap;
    REQUIRE(links.size() == 1);

    kr::GateLoopSpec loop;
    loop.drive_net = "HO";
    loop.return_net = "MOTOR_PHASE";
    loop.driver_pad = {"U1", "3"};
    loop.driver_return_pad = {"U1", "2"};
    const auto cap = capacitor();
    auto b = driver();
    auto audit = [&] { return kr::audit_bootstrap_gate_loop(loop, links, "C1", b, &cap); };
    const auto base = audit();
    REQUIRE(base.startup_limit_s);
    REQUIRE(base.refresh_limit_s);
    CHECK(*base.startup_limit_s == reference(2.607e-6));
    CHECK(*base.refresh_limit_s == reference(1.061e-6));
    b.startup_low_s = .999 * *base.startup_limit_s;
    CHECK(audit().balance.uvlo);
    b.startup_low_s = 1.001 * *base.startup_limit_s;
    CHECK_FALSE(audit().balance.uvlo);

    b = driver();
    b.quiescent_a = .5e-3;
    b.leakage_a = .1e-3;
    b.recovery_c = 10e-9;
    b.skipped_refreshes = 1;
    CHECK_FALSE(audit().refresh_limit_s);
    b.uvlo_v = 6;
    for (double pump : {0., .004, .02}) {
        if (pump > 0) b.pump_a = pump;
        const auto limit = audit().refresh_limit_s;
        REQUIRE(limit);
        if (pump == .02) {
            CHECK(*limit == 0);
        } else {
            b.off_min_s = .999 * *limit;
            CHECK(audit().balance.uvlo);
            b.off_min_s = 1.001 * *limit;
            CHECK_FALSE(audit().balance.uvlo);
        }
    }
    b.off_min_s = 0;
    CHECK_FALSE(audit().refresh_limit_s);
}

TEST_CASE("797 requires charge balance and ZVS at every operating point", "[zvs][switching_stress]") {
    const auto cap = capacitor();
    auto b = driver();
    std::array points{bridge(), bridge()};
    auto sweep = [&] { return kr::audit_switching_boundaries(gd::bootstrap(b, &cap), points); };
    points[1].inductance_h.reset();
    points[1].current_a = 1.;
    const auto good = sweep();
    REQUIRE(good.verdict == "pass");
    CHECK(good == sweep());
    REQUIRE(good.corners.size() == 2);
    const auto& soft = good.corners[0];
    CHECK(soft.zvs.qoss_c == reference(16.7e-9));
    CHECK(soft.zvs.eoss_j == reference(.325e-6));
    CHECK(soft.zvs.turn_on_j == reference(.45e-6));
    CHECK(soft.minimum_a == reference(1.27));
    CHECK(soft.current_margin_a == reference(8.73));
    CHECK(soft.dead_time_margin_s == reference(46.647e-9));
    CHECK(good.corners[1].minimum_a == reference(.67));
    CHECK(good.corners[1].dead_time_margin_s == reference(16.47e-9));

    points[1].current_a = -10;
    points[1].diode_v = .72;
    const auto hard = sweep();
    REQUIRE(hard.verdict == "fail");
    CHECK(hard.corners[1].zvs.turn_on_j == reference(2.6e-6));
    CHECK(hard.corners[1].zvs.residual_v == 48);
    CHECK_FALSE(hard.corners[1].dead_time_margin_s);
    points[1].current_a = .3353;
    const auto partial = sweep();
    CHECK(partial.verdict == "fail");
    CHECK(partial.corners[1].zvs.residual_v == reference(24));
    CHECK(partial.corners[1].dead_time_margin_s == reference(-50e-9));
    points[1] = bridge();
    points[1].current_a = 1.14;
    const auto limited = sweep();
    CHECK(limited.verdict == "fail");
    REQUIRE(limited.corners[1].current_margin_a);
    CHECK(*limited.corners[1].current_margin_a < 0);
    CHECK(limited.corners[1].zvs.diode_j == 0);

    points[1] = bridge();
    b.skipped_refreshes = 1;
    CHECK(sweep().verdict == "fail");
    b.gate_charge.clear();
    CHECK(sweep().verdict == "unresolved");
    b = driver();
    CHECK(kr::audit_switching_boundaries(gd::bootstrap(b, &cap), {}).verdict == "unresolved");
    points[1].curve.clear();
    const auto missing = sweep();
    CHECK(missing.verdict == "unresolved");
    unassessed(missing.corners[1].zvs, "zvs.unassessed");
    CHECK_FALSE(missing.corners[1].minimum_a);
    CHECK_FALSE(missing.corners[1].current_margin_a);
    CHECK_FALSE(missing.corners[1].dead_time_margin_s);
}

} // namespace

#if defined(KR_CN_LIVE_NGSPICE) && !defined(_WIN32)
namespace {
// Opt-in standalone correlation. Only fixed test decks enter the shell.
// A failed simulator or a missing measurement must fail the test.
std::map<std::string, double> spice(const char* deck) {
    std::string command = "ngspice -n -b <<'END_DECK'\n";
    command += deck;
    command += "END_DECK\n";
    auto* pipe = popen(command.c_str(), "r");
    REQUIRE(pipe != nullptr);
    std::map<std::string, double> out;
    char row[512];
    while (std::fgets(row, sizeof(row), pipe)) {
        std::istringstream in(row);
        in.imbue(std::locale::classic());
        std::string key, equals;
        double value;
        if (in >> key >> equals >> value && equals == "=") out[key] = value;
    }
    REQUIRE(pclose(pipe) == 0);
    return out;
}

TEST_CASE("792 live off-rail diode network", "[ngspice][cn]") {
    const auto sim = spice(R"sp(Two-line reference
Vdd in 0 3
.model clamp D(Is=1e-14 N=1)
R1 in sda 4700
R2 in scl 4700
D1 sda rail clamp
D2 scl rail clamp
R3 rail 0 150
R4 rail 0 20meg
R5 in openbus 2350
D3 openbus openrail clamp area=2
R6 openrail 0 20meg
.control
op
print v(sda) v(rail) v(openrail)
quit
.endc
.end
)sp");
    auto s = sensor();
    auto r = check_state(s);
    CHECK(sim.at("v(sda)") == Approx(r.lines[0].bus_v).epsilon(.001));
    CHECK(sim.at("v(rail)") == Approx(r.rail_v).epsilon(.001));
    s.discharge_ohm.reset();
    CHECK(sim.at("v(openrail)") == Approx(check_state(s).rail_v).epsilon(.001));
}

TEST_CASE("794 live sinusoidal dissipation and thermal RC", "[ngspice][cn]") {
    const auto sim = spice(R"sp(TOV thermal analog
Vs in 0 SIN(0 254.5584412 60)
Bpower 0 disc I=v(w)
Bw w 0 V=abs(v(in))*.001*(abs(v(in))/205)^28
.meas tran watts avg v(w)
Cth disc 0 1.475409836
Rth disc 0 24.4
.options method=trap reltol=1e-6
.tran 100u 45 0 100u
.meas tran linktime when v(disc)=155
.meas tran runaway when v(disc)=275
.end
)sp");
    const auto r = pr::broken_neutral(small_mov(), fault()).nominal;
    REQUIRE(r.to_180_s);
    REQUIRE(r.to_300_s);
    CHECK(sim.at("watts") == Approx(r.watts).epsilon(.001));
    CHECK(sim.at("linktime") == Approx(*r.to_180_s).epsilon(.001));
    CHECK(sim.at("runaway") == Approx(*r.to_300_s).epsilon(.001));
}

TEST_CASE("794 live rectifier and MOV transient", "[ngspice][cn]") {
    const auto sim = spice(R"sp(Two kV surge, clamped and bare
Vs in 0 PWL(0 170 8u 2170 14u 2170 20u 1170 40u 170)
Ra in da 2
Rb in db 2
Rseries db mov 0.046
Bmov mov 0 I=.001*(max(v(mov),0)/240)^28.6
Ba da ca I=max(v(da,ca),0)/.7
Bb db cb I=max(v(db,cb),0)/.7
Ca ca 0 47u ic=170
Cb cb 0 47u ic=170
.tran 5n 40u uic
.meas tran bare max v(ca)
.meas tran clamped max v(cb)
.end
)sp");
    const auto r = pr::surge(large_mov(), pulse());
    CHECK(sim.at("bare") == Approx(r.bare_bulk_v).epsilon(.001));
    CHECK(sim.at("clamped") == Approx(r.protected_bulk_v).epsilon(.001));
}

TEST_CASE("794 live PPTC residual load lines", "[ngspice][cn]") {
    const auto sim = spice(R"sp(Post-trip hot branch at 23 C and zero C
Vp src 0 5
Ra src a .54
Rb src b .54
Ba a 0 I=(123-23)/127/max(1,v(a))
Bb b 0 I=123/127/max(1,v(b))
Bia ia 0 V=(5-v(a))/.54
Bib ib 0 V=(5-v(b))/.54
.control
op
print v(ia) v(ib)
quit
.endc
.end
)sp");
    const pr::Pptc f{trip(), {{0, .6}, {23, .5}}, 1, 123, 127};
    auto p = port();
    CHECK(sim.at("v(ia)") == Approx(pr::pptc(f, p, .54, .5).residual_a).epsilon(.001));
    p.ambient_c = 0;
    CHECK(sim.at("v(ib)") == Approx(pr::pptc(f, p, .54, .5).residual_a).epsilon(.001));
}

TEST_CASE("797 live pulsed gate current and cyclic refill", "[ngspice][cn]") {
    const auto sim = spice(R"sp(high side charge at 25 kHz
Vv in 0 10.6
Vclk ck 0 pulse(0 5 36.4u 1p 1p 3.599998u 40u)
S1 in res ck 0 charge
.model charge sw(ron=1u roff=1e13 vt=2)
R1 res bs 5
C1 bs 0 220n ic=10.6
Ig bs 0 pulse(0 2.36 0 1p 1p 99.999n 40u)
.tran 5n 400u uic
.meas tran cyclic find v(bs) at=396.3u
.end
)sp");
    const auto cap = capacitor();
    CHECK(sim.at("cyclic") == Approx(gd::bootstrap(driver(), &cap).typical.cyclic_min_v).epsilon(.001));
}

TEST_CASE("797 live complementary nonlinear Coss at one ampere", "[ngspice][cn]") {
    const auto sim = spice(R"sp(nonlinear commutation
Vdd bus 0 48
I1 0 sw 1
C1 sw 0 C='pwl(v(sw),0,1050p,1,783p,2,670p,4,540p,8,440p,12,380p,16,350p,24,300p,32,270p,40,248p,48,227p)'
C2 sw 0 C='pwl(v(bus,sw),0,1050p,1,783p,2,670p,4,540p,8,440p,12,380p,16,350p,24,300p,32,270p,40,248p,48,227p)'
.ic v(sw)=0
.tran 2p 34n uic
.meas tran swing when v(sw)=48
.end
)sp");
    auto s = bridge();
    s.current_a = 1;
    const auto r = gd::zvs(s);
    REQUIRE(r.minimum_dead_s);
    CHECK(sim.at("swing") == Approx(*r.minimum_dead_s).epsilon(.001));
}
} // namespace
#endif
