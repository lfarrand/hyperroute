// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/sleep_leakage.hpp"

#include "kr/finding_order.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>

namespace {
using namespace kr::sleep_leakage;
using Catch::Approx;

Pin divider() {
    return {Drive::high, Drive::released, 100000, 50000, false, {"MCU-A", "A fig 6"},
            3.3, {{0, 0}, {2.2, 60}, {3.3, 0}}};
}

Rail live() {
    return {"fitted", "deep", "VCC", 3.3, 45, {{"U1.P2", "MCU-A", divider()}}};
}

Rail hot() {
    Schottky d{{"S1", "S1 fig 4"}, "S1 board A", 3.2, 80, 3125, 125, {25, 80, 81, 125},
               {{3.2, {5, 49, 50, 2250}}}};
    return {"battery", "deep", "VBAT", 3.3, 45, {{"D1", "S1", d}}};
}

Result run(const Rail& rail) {
    return audit_sleep_leakage({&rail, 1}).at(0);
}

void incomplete(const Rail& rail) {
    const auto r = run(rail);
    CHECK_FALSE(r.passed());
    CHECK_FALSE(r.total_ua);
    CHECK(r.dominant.empty());
    CHECK(r.budget == Verdict::unassessed);
    REQUIRE_FALSE(r.findings.empty());
    CHECK(r.findings.front().code == "sleep.unassessed");
    CHECK_FALSE(r.findings.front().action.empty());
}

TEST_CASE("Sleep pulls use the driven level or the unloaded divider", "[sleep_leakage]") {
    auto rail = live();
    auto& pin = std::get<Pin>(rail.branches[0].model);
    auto r = run(rail);
    REQUIRE(r.passed());
    CHECK(r.total_ua.value() == Approx(22));
    CHECK(r.branches[0].pin_v.value() == Approx(1.1));
    CHECK(r.branches[0].delta_icc_ua == 0);
    pin.sleep = Drive::low;
    pin.down_ohm = 0;
    r = run(rail);
    CHECK(r.branches[0].pin_v == 0);
    CHECK(r.total_ua.value() == Approx(33));
    pin.sleep = Drive::high;
    pin.down_ohm = 50000;
    CHECK(run(rail).total_ua.value() == Approx(66));
    pin.sleep = Drive::released;
    pin.down_ohm = 0;
    CHECK(run(rail).branches[0].pin_v == 3.3);
    pin.up_ohm = 0;
    pin.down_ohm = 50000;
    CHECK(run(rail).branches[0].pin_v == 0);
    pin.down_ohm = 0;
    CHECK(run(rail).total_ua == 0);
    pin.buffer_enabled = true;
    incomplete(rail);
}

TEST_CASE("Enabled divider input uses the fitted buffer and the actual supply", "[sleep_leakage]") {
    auto rail = live();
    auto& pin = std::get<Pin>(rail.branches[0].model);
    pin.buffer_enabled = true;
    auto r = run(rail);
    CHECK(r.budget == Verdict::fail);
    CHECK(r.branches[0].pull_ua.value() == Approx(22));
    CHECK(r.branches[0].delta_icc_ua.value() == Approx(30));
    CHECK(r.total_ua.value() == Approx(52));
    CHECK(r.dominant == "U1.P2");
    CHECK(r.action == "Disable the input buffer during sleep.");
    CHECK(r.branches[0].source == "A fig 6");
    rail.variant = "low-power";
    rail.branches[0].part = "MCU-B";
    incomplete(rail);
    pin.buffer = {"MCU-B", "B fig 8"};
    pin.curve[1].delta_icc_ua = 4;
    r = run(rail);
    CHECK(r.passed());
    CHECK(r.total_ua.value() == Approx(24));
    CHECK(r.branches[0].source == "B fig 8");
    pin.supply_v = 3;
    incomplete(rail);
    pin.supply_v = 3.3;
    pin.curve.front().input_v = 1.2;
    incomplete(rail);
    pin.curve.clear();
    incomplete(rail);
    pin.buffer_enabled = false;
    CHECK(run(rail).passed());
}

TEST_CASE("LDO sweep keeps pass and ground currents separate across dropout", "[sleep_leakage]") {
    auto rail = live();
    rail.branches = {{"U2", "REG", Ldo{{"REG", "REG at load A"}, 3, {{2, 4, 30}, {3, 12, 6}, {4, 12, 2}}}}};
    for (const auto& [v, pass, ground] : std::array<std::array<double, 3>, 5>{
             {{2, 4, 30}, {2.5, 8, 18}, {3, 12, 6}, {3.5, 12, 4}, {4, 12, 2}}}) {
        rail.voltage_v = v;
        const auto r = run(rail);
        REQUIRE(r.passed());
        CHECK(r.branches[0].dropout.value() == (v < 3));
        CHECK(r.branches[0].pass_ua == pass);
        CHECK(r.branches[0].ground_ua == ground);
        CHECK(r.branches[0].source == "REG at load A");
        CHECK(r.total_ua == pass + ground);
    }
    rail.voltage_v = 4.01;
    incomplete(rail);
    auto& ldo = std::get<Ldo>(rail.branches[0].model);
    ldo.points[1].ground_ua = -1;
    incomplete(rail);
    ldo.points.clear();
    incomplete(rail);
}

TEST_CASE("Hot Schottky separates current budget from fixed-bias thermal stability", "[sleep_leakage]") {
    auto rail = hot();
    auto& diode = std::get<Schottky>(rail.branches[0].model);
    diode.ambient_c = 25;
    const auto cold = run(rail);
    REQUIRE(cold.passed());
    const double slope = 44.0 / 55;
    CHECK(cold.total_ua.value() == Approx(5 / (1 - .01 * slope)));
    CHECK(cold.branches[0].junction_c.value() == Approx(25 + .01 * *cold.total_ua));
    diode.ambient_c = 80;
    const auto warm = run(rail);
    REQUIRE(warm.stability == Verdict::pass);
    CHECK(warm.budget == Verdict::fail);
    CHECK_FALSE(warm.passed());
    CHECK(warm.total_ua.value() == Approx(49 / .99));
    CHECK(warm.branches[0].junction_c.value() == Approx(80 + .01 * *warm.total_ua));
    CHECK(warm.branches[0].loop_gain.value() == Approx(.01));
    CHECK(warm.branches[0].source == "S1 fig 4");
    CHECK(warm.branches[0].thermal_source == "S1 board A");
    CHECK(warm.branches[0].reverse_v == 3.2);
    CHECK(warm.branches[0].ambient_c == 80);
    CHECK(warm.branches[0].theta_ja_c_per_w == 3125);
    CHECK(warm.voltage_v == 3.3);
    CHECK(warm.budget_ua == 45);
    CHECK(warm.findings.at(0).code == "sleep.budget_exceeded");
    CHECK(warm.findings[0].subject == "D1");
    CHECK(warm.action == warm.findings[0].action);

    // At 81 C the right slope is 50 uA/K. The left slope is only 1 uA/K.
    diode.theta_ja_c_per_w = 6250;
    rail.budget_ua = 50;
    const auto marginal = run(rail);
    CHECK(marginal.total_ua == 50);
    CHECK(marginal.branches[0].junction_c == 81);
    CHECK(marginal.branches[0].loop_gain == 1);
    CHECK(marginal.budget == Verdict::pass);
    CHECK(marginal.stability == Verdict::fail);
    CHECK_FALSE(marginal.passed());
    CHECK(marginal.findings.at(0).code == "sleep.thermal_runaway");
    diode.curves[0].current_ua.back() = 4450;
    rail.budget_ua = 45;
    const auto unstable = run(rail);
    CHECK(unstable.branches[0].loop_gain == 2);
    CHECK(unstable.stability == Verdict::fail);
    CHECK(unstable.budget == Verdict::fail);
    CHECK(unstable.findings.size() == 2);

    diode.theta_ja_c_per_w = 12500;
    const auto runaway = run(rail);
    CHECK(runaway.stability == Verdict::fail);
    CHECK(runaway.budget == Verdict::unassessed);
    CHECK_FALSE(runaway.total_ua);
    CHECK(runaway.findings.at(0).code == "sleep.thermal_runaway");
    CHECK_FALSE(runaway.findings[0].action.empty());
    diode.maximum_junction_c = 150;
    incomplete(rail);  // The surface ends at 125 C.
}

TEST_CASE("Diode interpolates bias before solving across temperature segments", "[sleep_leakage]") {
    auto rail = hot();
    auto& diode = std::get<Schottky>(rail.branches[0].model);
    diode.junction_c = {25, 80, 80.25, 125};
    diode.curves = {{2, {0, 20, 20, 20}}, {4, {20, 60, 60, 60}}};
    diode.reverse_v = 3;
    const auto r = run(rail);
    REQUIRE(r.passed());
    CHECK(r.total_ua == 40);
    CHECK(r.branches[0].junction_c == 80.375);
    CHECK(r.branches[0].loop_gain == 0);
    diode.reverse_v = 4.1;
    incomplete(rail);
    diode.reverse_v = 3;
    diode.junction_c[1] = 25;
    incomplete(rail);
}

TEST_CASE("Incomplete snapshots cannot certify a rail from the other branches", "[sleep_leakage]") {
    CHECK_FALSE(audit_sleep_leakage({}).at(0).passed());
    auto rail = live();
    rail.branches.push_back({"U2", "MCU-B", DcLoad{"standby", 1}});
    auto& pin = std::get<Pin>(rail.branches[0].model);
    pin.active = Drive::unknown;
    incomplete(rail);
    pin = divider();
    pin.sleep = Drive::unknown;
    incomplete(rail);
    pin = divider();
    pin.buffer_enabled.reset();
    incomplete(rail);
    pin = divider();
    pin.up_ohm.reset();
    incomplete(rail);
    pin = divider();
    pin.down_ohm = -1;
    incomplete(rail);
    pin = divider();
    pin.buffer_enabled = true;
    pin.curve[0].delta_icc_ua = std::numeric_limits<double>::quiet_NaN();
    incomplete(rail);
    pin = divider();
    pin.up_ohm = pin.down_ohm = std::numeric_limits<double>::max();
    incomplete(rail);
    pin = divider();
    rail.budget_ua.reset();
    const auto no_budget = run(rail);
    CHECK_FALSE(no_budget.passed());
    CHECK(no_budget.total_ua.value() == Approx(23));
    rail.branches[1].name = "U1.P2";
    incomplete(rail);
    rail.branches.clear();
    incomplete(rail);
}

TEST_CASE("Missing diode evidence withholds the rail and its stability verdict", "[sleep_leakage]") {
    auto rail = hot();
    auto& d = std::get<Schottky>(rail.branches.front().model);
    const auto full = d;
    d.theta_ja_c_per_w.reset();
    incomplete(rail);
    CHECK(run(rail).stability == Verdict::unassessed);
    d = full;
    d.thermal_source = " ";
    incomplete(rail);
    d = full;
    d.ambient_c.reset();
    incomplete(rail);
    d = full;
    d.reverse_v.reset();
    incomplete(rail);
    d = full;
    d.maximum_junction_c.reset();
    incomplete(rail);
    d = full;
    d.curves.clear();
    incomplete(rail);
    d = full;
    d.curve.source.clear();
    incomplete(rail);
    d = full;
    d.curves[0].current_ua.pop_back();
    incomplete(rail);
    d = full;
    d.curves[0].current_ua[1] = -1;
    incomplete(rail);
    d = full;
    d.ambient_c = std::numeric_limits<double>::quiet_NaN();
    incomplete(rail);
    d = full;
    d.theta_ja_c_per_w = 6250;
    d.junction_c.pop_back();
    d.curves[0].current_ua.pop_back();
    incomplete(rail);  // The equilibrium lies at the last sample below the rated maximum.
}

TEST_CASE("Missing curve samples and nonrepresentable currents cannot certify sleep", "[sleep_leakage]") {
    auto rail = live();
    auto& pin = std::get<Pin>(rail.branches[0].model);
    pin.buffer_enabled = true;
    pin.curve[1] = BufferPoint{2.2};
    incomplete(rail);
    rail.branches = {{"U2", "REG", Ldo{{"REG", "dropout"}, 3, {{2, 4, 30}, {4, 12}}}}};
    incomplete(rail);
    const double max = std::numeric_limits<double>::max();
    auto& ldo = std::get<Ldo>(rail.branches[0].model);
    ldo.points = {{2, max, max}, {4, max, max}};
    incomplete(rail);
    rail.branches = {{"U2", "sensor", DcLoad{"standby", max}}, {"U3", "sensor", DcLoad{"standby", max}}};
    incomplete(rail);
}

TEST_CASE("Sleep capacitors contribute only insulation leakage after settling", "[sleep_leakage]") {
    auto rail = live();
    rail.branches.push_back({"C1", "MLCC", Capacitor{1e-9, {"DC test", 0.25}}});
    auto& c = std::get<Capacitor>(rail.branches[1].model);
    const auto small = run(rail);
    CHECK(small.passed());
    CHECK(small.total_ua.value() == Approx(22.25));
    c.capacitance_f = 1;
    CHECK(run(rail) == small);
    c.insulation.steady_ua.reset();
    incomplete(rail);
    c.capacitance_f = 0;
    incomplete(rail);
}

TEST_CASE("Sleep rail reports are identical across variants, states and workers", "[sleep_leakage]") {
    auto rail = live();
    rail.branches.push_back({"U2", "sensor", DcLoad{"sensor sleep", 30}});
    rail.branches.push_back({"U3", "sensor", DcLoad{"sensor sleep", 30}});
    auto other = rail;
    other.variant = "lite";
    other.branches.resize(1);
    auto standby = other;
    standby.state = "standby";
    std::get<Pin>(standby.branches[0].model).sleep = Drive::low;
    auto unknown = hot();
    std::get<Schottky>(unknown.branches[0].model).curve.part = "other";
    const std::array rails{rail, other, standby, hot(), unknown};
    const auto reference = audit_sleep_leakage(rails);
    REQUIRE(reference.size() == rails.size());
    CHECK(reference[0].dominant == "U2");
    CHECK(reference[0].total_ua.value() == Approx(82));
    CHECK(reference[0].action == "Disconnect this load during sleep.");
    CHECK(reference[1].variant == "lite");
    CHECK(reference[1].total_ua.value() == Approx(22));
    CHECK(reference[2].state == "standby");
    CHECK(reference[2].total_ua.value() == Approx(33));
    CHECK(reference[3].rail == "VBAT");
    CHECK(reference[3].budget == Verdict::fail);
    CHECK_FALSE(reference[4].total_ua);
    for (int repeat = 0; repeat < 12; ++repeat) {
        CHECK(audit_sleep_leakage(rails, 1) == reference);
        CHECK(audit_sleep_leakage(rails, 4) == reference);
    }
    for (const auto* code : {"sleep.budget_exceeded", "sleep.unassessed", "sleep.thermal_runaway"})
        CHECK(kr::finding_group(code) == kr::FindingGroup::Unreliable);
}

}  // namespace
