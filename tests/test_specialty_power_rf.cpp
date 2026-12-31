// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/specialty_power_rf.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <string>

namespace {
using namespace kr;
using Catch::Approx;

BatteryMission pack() {
    CellModel cell{"Li-ion", 1, 0, 0, 0, 10, 3, 4.25, 0, {{0, 3.5}, {.5, 3.875}, {1, 4.25}}};
    BatteryMission m{{cell, cell, cell}, {{4000, -.9, 20, {0, 0, 0}}}};
    m.cells[1].capacity_ah = .9;
    return m;
}

SimoSchedule controller() { return {{{.02, 10, 0, 21}, {.01, 10, .1, 10}}, {{0, 5, .31}, {1, 10, .16}}}; }

TecStack cooler() { return {290, 300, {{.05, 2, .5, 2, 2}}}; }

TagLink tag() {
    return {
        915, 8, 4, 6, 0, 2, .95, 20, 40, 1e-10, std::complex<double>{.6, 0}, std::complex<double>{-.6, 0}};
}

// The circuit file tests/fixtures/specialty_power_rf.cir gives the ngspice references.
TEST_CASE("809 stops all cells at the first limit and accounts for balance losses", "[specialty]") {
    auto m = pack();
    auto r = run_mission(m);
    REQUIRE(r.status == "cutoff");
    CHECK(r.cutoff_cell == 1);
    CHECK(r.reason == "overcharge");
    CHECK(r.seconds == Approx(3600));
    CHECK(r.voltage_v[1] == Approx(4.25));
    CHECK(r.pack_v == Approx(12.60));
    CHECK(r.charge_ah == Approx(-.9));
    CHECK(r.energy_wh == Approx(-.9 * (10.5 + 12.60) / 2));
    CHECK(run_mission(m).energy_wh == r.energy_wh);

    auto& e = m.events[0];
    e.seconds = 3600;
    e.balance_a[1] = .09;
    r = run_mission(m);
    REQUIRE(r.status == "pass");
    CHECK(r.soc[1] == Approx(r.soc[0]));
    CHECK(r.balance_wh == Approx(.09 * (3.5 + 4.175) / 2));
    e.balance_a[2] = -.05;
    r = run_mission(m);
    REQUIRE(r.status == "pass");
    CHECK(r.soc[2] == Approx(.95));
    CHECK(r.balance_wh == Approx(.09 * 3.8375 - .05 * 3.85625));
    e.balance_a[2] = -.1;
    CHECK(run_mission(m).status == "unassessed");
    e.balance_a = {0, 0, 0};
    e.temperature_c = -1;
    CHECK(run_mission(m).reason == "cold_charge");
    CHECK(run_mission(m).seconds == 0);
}

TEST_CASE("809 detects a transient cell trip between safe event endpoints", "[specialty]") {
    CellModel cell{"Test cell", 100. / 3600, .9, .25, .5, 1, 2.9, 3.68, 0, {{0, 3}, {1, 4}}};
    BatteryMission m{{cell}, {{10, 1, 20, {0}}, {100, .1, 20, {0}}}};
    auto r = run_mission(m);
    REQUIRE(r.status == "cutoff");
    CHECK(r.seconds == Approx(12.35632).margin(.00001));
    CHECK(r.pack_v == Approx(3.68));
    m.cells[0].max_v = 4;
    r = run_mission(m);
    REQUIRE(r.status == "pass");
    CHECK(r.pack_v == Approx(3.625));
    m.events[1].seconds = 1000;
    CHECK(run_mission(m).reason == "discharge_cutoff");
    m.events = {{.999, 10e-6, 20, {0}}, {.001, .00531, 20, {0}}};
    r = run_mission(m);
    REQUIRE(r.status == "pass");
    CHECK(r.average_a * 1e6 == Approx(15.3));
    CHECK((.9 - r.soc[0]) * 100 == Approx(15.3e-6));
    m.events = {{1, .1, 20, {0}}, {1, 0, 20, {0}}};
    CHECK(run_mission(m).sag_v.at(0) == Approx(.05 * (1 - std::exp(-1.)) * std::exp(-1.)));
}

TEST_CASE("809 integrates cyclic SIMO charge and rejects starvation", "[specialty]") {
    auto s = controller();
    auto r = schedule_simo(s);
    REQUIRE(r.status == "pass");
    CHECK(r.unattended_us[0] == Approx(10));
    CHECK(r.droop_mv[0] == Approx(20));
    CHECK(1 - r.droop_mv[0] / 1000 == Approx(.98));
    CHECK(r.droop_mv[1] == Approx(6));
    CHECK(schedule_simo(s).droop_mv == r.droop_mv);
    s.rails[0].load_a = .1;
    r = schedule_simo(s);
    REQUIRE(r.status == "fail");
    CHECK(r.utilization > 1);
    CHECK(r.starved.at(0) == 0);
    s.cycle[1].rail = 0;
    CHECK(schedule_simo(s).starved.back() == 1);

    // The short packet cannot replace all the charge from the previous gap.
    s = controller();
    s.cycle = {{0, 1, .02}, {1, 10, .2}, {0, 1, .44}, {1, 10, .2}};
    r = schedule_simo(s);
    CHECK(r.utilization < 1);
    CHECK(r.status == "fail");
    CHECK(r.droop_mv.at(0) == Approx(40));
    s = {{{.125, 10, 0, 1}}, {{0, 8, 1}}};
    CHECK(schedule_simo(s).status == "pass");
    CHECK(schedule_simo(s).utilization == 1);
}

TEST_CASE("809 conserves heat for DC, PWM, a matched TEG and a stack", "[specialty]") {
    auto m = cooler();
    const auto dc = solve_tec(m).stages.at(0);
    CHECK(dc.qc_w == Approx(20));
    CHECK(dc.qh_w - dc.qc_w == Approx(dc.voltage_v * 2));
    m.cold_to_hot[0].rms_a = 4 * std::sqrt(.5);
    const auto pwm = solve_tec(m).stages.at(0);
    CHECK(pwm.joule_w == Approx(2 * dc.joule_w));
    CHECK(pwm.qc_w == Approx(dc.qc_w - 4));
    CHECK(pwm.qh_w - pwm.qc_w == Approx(pwm.electrical_w));
    CHECK(pwm.electrical_w == Approx(17));
    const auto gen = matched_teg(290, 300, .05, 2, .5).stages.at(0);
    CHECK(gen.voltage_v == Approx(.25));
    CHECK(gen.electrical_w == Approx(-.03125));
    CHECK(gen.qh_w - gen.qc_w == Approx(gen.electrical_w));
    m.cold_to_hot.push_back({.05, 2, .5, 2, 2});
    m.cold_to_hot.push_back({.055, 2, .6, 2, 2});
    const auto stack = solve_tec(m);
    REQUIRE(stack.stages.size() == 3);
    const auto& stages = stack.stages;
    CHECK(stages[0].qh_w == Approx(stages[1].qc_w));
    CHECK(stages[1].qh_w == Approx(stages[2].qc_w));
    CHECK(stages.back().qh_w - stages.front().qc_w ==
          Approx(stages[0].electrical_w + stages[1].electrical_w + stages[2].electrical_w));
    CHECK(solve_tec(m).stages.back().qh_w == stages.back().qh_w);
    m.cold_to_hot[0].alpha_v_k = 1;
    CHECK(solve_tec(m).status == "unassessed");
}

TEST_CASE("809 applies installed losses on each RFID traversal", "[specialty]") {
    auto m = tag();
    auto a = audit_tag(m);
    REQUIRE(a.status == "assessed");
    CHECK(a.forward_uw == Approx(21.5).margin(.1));
    CHECK(a.awake);
    CHECK_FALSE(a.writable);
    CHECK(a.readable);
    CHECK(a.write_m < a.wake_m);
    CHECK(a.read_m == a.wake_m);
    const double hop = a.forward_uw * 1e-6 / m.eirp_w;
    CHECK(a.echo_w == Approx(m.eirp_w * hop * hop * std::pow(10., .6) * .36));
    CHECK(audit_tag(m).echo_w == a.echo_w);
    m.distance_m *= 2;
    auto b = audit_tag(m);
    CHECK(10 * std::log10(b.forward_uw / a.forward_uw) == Approx(-6.02).margin(.01));
    CHECK(10 * std::log10(b.echo_w / a.echo_w) == Approx(-12.04).margin(.01));
    CHECK(a.return_m == Approx(b.return_m));
    m = tag();
    m.polarization_db = m.detuning_db = 0;
    b = audit_tag(m);
    CHECK(10 * std::log10(b.echo_w / a.echo_w) == Approx(5.9));
    m.reader_floor_w = 2 * b.echo_w;
    CHECK(audit_tag(m).read_m == Approx(audit_tag(m).return_m));
    m.state_b = m.state_a;
    const auto quiet = audit_tag(m);
    CHECK(quiet.awake);
    CHECK_FALSE(quiet.readable);
    CHECK(quiet.echo_w == 0);
    CHECK(quiet.read_m == 0);
}

TEST_CASE("809 round trips each JSON input without a change in precision", "[specialty]") {
    auto m = pack();
    m.cells[0].chemistry = R"(Cell "A"\1)";
    m.cells[0].capacity_ah = std::nextafter(1., 2.);
    auto link = tag();
    link.state_b = std::complex<double>{-.6, .2};
    link.state_a = std::complex<double>{.6, -0.};
    link.tag_gain_dbi = -0.;
    const SpecialtyInput inputs[] = {m, controller(), cooler(), link, MatchedTeg{290, 300, .05, 2, .5}};
    for (const auto& input : inputs) {
        auto json = specialty_json(input);
        REQUIRE(json);
        auto copy = parse_specialty(*json);
        REQUIRE(copy);
        CHECK(copy->index() == input.index());
        CHECK(specialty_json(*copy) == json);
        CHECK_FALSE(parse_specialty(json->substr(0, json->size() - 1) + R"(,"extra":0})"));
        // Replace each field with a key that the schema does not contain.
        for (auto pos = json->find("\":"); pos != std::string::npos; pos = json->find("\":", pos + 2)) {
            auto missing = *json;
            missing.insert(pos, "_missing");
            CHECK_FALSE(parse_specialty(missing));
        }
    }
    auto generator = parse_specialty(R"({"kind":"matched_teg","cold_k":290,"hot_k":300,
        "alpha_v_k":0.05,"resistance_ohm":2,"conductance_w_k":0.5})");
    REQUIRE(generator);
    CHECK(matched_teg(std::get<MatchedTeg>(*generator)).stages.at(0).electrical_w == Approx(-.03125));
    const auto parsed = parse_specialty(specialty_json(m).value());
    REQUIRE(parsed);
    CHECK(std::get<BatteryMission>(*parsed).cells[0].capacity_ah == m.cells[0].capacity_ah);
    CHECK(run_mission(std::get<BatteryMission>(*parsed)).energy_wh == run_mission(m).energy_wh);
}

TEST_CASE("809 refuses malformed data and unknown JSON fields", "[specialty]") {
    for (auto bad :
         {"{", "{}", R"({"kind":"other"})", R"({"kind":"tec","kind":"tec"})",
          R"({"kind":"simo","rails":true,"cycle":[]})", R"({"kind":"battery","cells":[],"events":[]})",
          R"({"kind":"tec","cold_k":"290","hot_k":300,"cold_to_hot":[]})",
          R"({"kind":"battery","cells":[{"chemistry":1}]})"})
        CHECK_FALSE(parse_specialty(bad));
    auto change = [](const SpecialtyInput& input, std::string from, std::string to) {
        auto json = specialty_json(input).value();
        json.replace(json.find(from), from.size(), to);
        CHECK_FALSE(parse_specialty(json));
    };
    change(controller(), R"("rail":0)", R"("rail":-1)");
    change(controller(), R"("rail":0)", R"("rail":0.5)");
    change(controller(), R"("rail":0)", R"("rail":2)");
    change(controller(), R"("rail":0)", R"("rail":0,"unknown":1)");
    change(cooler(), R"("resistance_ohm":2)", R"("resistance_ohm":0)");
    change(tag(), R"("state_a":[)", R"("state_a":[0,)");
    change(pack(), R"("chemistry":"Li-ion")", R"("chemistry":"  ")");
}

TEST_CASE("809 refuses missing data and invalid physical parameters", "[specialty]") {
    const double inf = std::numeric_limits<double>::infinity();
    auto m = pack();
    auto& c = m.cells[0];
    c.chemistry.clear();
    CHECK_FALSE(specialty_json(m));
    c.chemistry = "A\nB";
    CHECK_FALSE(specialty_json(m));
    c.chemistry = "Li-ion";
    c.ocv[1].first = 0;
    CHECK(run_mission(m).status == "unassessed");
    c.ocv.clear();
    CHECK_FALSE(specialty_json(m));
    m = pack();
    m.events[0].balance_a[0] = -1e-14;
    CHECK(run_mission(m).status == "unassessed");
    m.events[0].balance_a[0] = inf;
    CHECK_FALSE(specialty_json(m));
    m.events[0].balance_a.clear();
    CHECK_FALSE(specialty_json(m));
    m = pack();
    m.cells[0].min_charge_c = kSpecialtyMissing;
    CHECK_FALSE(specialty_json(m));
    auto s = controller();
    s.rails[0].esr_ohm = -1;
    CHECK(schedule_simo(s).status == "unassessed");
    s = controller();
    s.cycle.front().charge_uc = 0;
    CHECK_FALSE(specialty_json(s));
    s.cycle.clear();
    CHECK(schedule_simo(s).status == "unassessed");
    auto t = cooler();
    for (auto field : {&Thermoelectric::alpha_v_k, &Thermoelectric::resistance_ohm,
                       &Thermoelectric::conductance_w_k, &Thermoelectric::rms_a}) {
        t = cooler();
        t.cold_to_hot[0].*field = 0;
        CHECK(solve_tec(t).status == "unassessed");
        CHECK_FALSE(specialty_json(t));
    }
    CHECK(matched_teg(300, 290, .05, 2, .5).status == "unassessed");
    CHECK_FALSE(specialty_json(MatchedTeg{}));
    // The first stage loses the junction temperature difference to rounding.
    t = {290, 300, {{.05, 2, 1e20, 0, 0}, {.05, 2, 1, 0, 0}}};
    CHECK(solve_tec(t).status == "unassessed");
    auto link = tag();
    link.state_a.reset();
    CHECK(audit_tag(link).status == "unassessed");
    link = tag();
    link.state_b = std::complex<double>{1, .1};
    CHECK_FALSE(specialty_json(link));
    link = tag();
    link.receive_gain_dbi = -inf;
    CHECK_FALSE(specialty_json(link));
    link = tag();
    link.distance_m = 1e100;
    CHECK(audit_tag(link).status == "unassessed");
    link = tag();
    link.mhz = 10;
    CHECK_FALSE(specialty_json(link));
}
} // namespace
