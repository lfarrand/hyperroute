// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/component_derating.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace kr;
using Catch::Approx;
using Status = StressStatus;
using Kind = StressClass;

ComponentMission fixture(Kind kind = Kind::Resistor) {
    ComponentMission part;
    part.kind = kind;
    part.reference = "R1";
    part.waveform = {{0, 1, 1}, {1, 0, 0}};
    part.thermal.theta_ja = 1;
    auto& r = part.ratings;
    r.voltage_v = 10;
    r.power_w = 10;
    r.current_a = 4;
    r.max_temperature_c = 150;
    r.min_temperature_c = -40;
    r.soa = {{.001, 10}, {1, 1}};
    r.surge_a = 2;
    r.life_hours = 2000;
    r.life_min_c = 0;
    r.ripple_rms_a = 2;
    r.saturation_a = 3;
    r.rms_a = 2;
    r.clamp_a = .01;
    return part;
}

ComponentStress run(const ComponentMission& part,
                    const DeratingPolicy& policy = derating_policy(DeratingProfile::CommercialIndustrial)) {
    return ComponentStressDeratingAnalyzer::analyze({&part, 1}, policy).parts.at(0);
}

const StressCheck& metric(const ComponentStress& part, std::string_view name) {
    const auto it = std::find_if(part.checks.begin(), part.checks.end(),
                                 [&](const auto& check) { return check.metric == name; });
    REQUIRE(it != part.checks.end());
    return *it;
}

detail::JsonValue parse(const ComponentStressReport& report) {
    const auto json = format_component_stress_json(report);
    std::string error;
    detail::JsonValue root;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    return root;
}

TEST_CASE("Ambient knee, policy and absolute resistor limits are independent", "[derating]") {
    auto part = fixture();
    part.waveform = {{0, 4, 1}, {1, 0, 0}};
    part.ambient_c = 70;
    REQUIRE(run(part).status == Status::Pass);
    part.ambient_c = 110;
    const auto result = run(part);
    REQUIRE(result.status == Status::DeratingWarn);
    REQUIRE(metric(result, "power_w").rated == 10);
    REQUIRE(metric(result, "power_w").derated == Approx(3.5));
    REQUIRE(*result.worst_rated_percent == Approx(76));
    REQUIRE(*result.worst_derated_percent == Approx(400 / 3.5));
    part.ratings.resistor_knee_c = 95;
    REQUIRE(run(part).status == Status::Pass);
    auto policy = derating_policy(DeratingProfile::HighReliability);
    REQUIRE(run(part, policy).status == Status::DeratingWarn);
    policy.limits.at(Kind::Resistor).power = .6;
    REQUIRE(run(part, policy).status == Status::Pass);
    part.waveform = {{0, 1, 1}, {.1, 11, 1}, {.2, 13, 1}, {.4, 0, 0}};
    const auto over = run(part);
    REQUIRE(over.status == Status::AbsMaxViolation);
    const auto& voltage = metric(over, "voltage_v");
    REQUIRE(voltage.first_offending->start_s == .1);
    REQUIRE(voltage.first_offending->end_s == .2);
    REQUIRE(voltage.limiting.start_s == .2);
    REQUIRE(over.peak_power_w == 13);
    REQUIRE(*over.worst_rated_percent == Approx(130));
}

TEST_CASE("Held terminal samples preserve signed energy and time-weighted RMS", "[derating]") {
    auto part = fixture(Kind::MLCC);
    part.waveform = {{1, 3, -2, .1}, {2, 5, -1, .2}, {5, 8, 0, 0}};
    const auto result = run(part);
    REQUIRE(result.energy_j == -21);
    REQUIRE(result.pulses.at(0).energy_j == -21);
    REQUIRE(result.peak_current_a == 2);
    REQUIRE(result.peak_voltage_v == 8);
    REQUIRE(result.peak_power_w == 6);
    REQUIRE(result.rms_a == Approx(std::sqrt(7. / 4)));
    REQUIRE(result.ripple_rms_a == Approx(std::sqrt(3.) / 4));
    REQUIRE(result.peak_temperature->temperature_c == Approx(25.2));
    REQUIRE(result.status == Status::DeratingWarn);
    part.current_leaves_positive_terminal = true;
    part.ratings.ripple_rms_a = .3;
    const auto reversed = run(part);
    REQUIRE(reversed.energy_j == 21);
    REQUIRE(reversed.pulses.front().energy_j == 21);
    REQUIRE(reversed.rms_a == result.rms_a);
    REQUIRE(reversed.status == Status::AbsMaxViolation);
    part.waveform = {{0, -12, 0}, {1, 0, 0}};
    REQUIRE(run(part).status == Status::AbsMaxViolation);
}

TEST_CASE("Rolling energy includes shifted edges and rejects incomplete windows", "[derating]") {
    auto part = fixture();
    part.waveform = {{0, 0, 0}, {1, 4, -1}, {2, 2, 1}, {5, 0, 0}, {8, 0, 0}};
    part.ratings.energy_limits = {{3, 7}, {8, 20}};
    const auto result = run(part);
    const auto& window = metric(result, "window_energy_j");
    REQUIRE(window.measured == 8);
    REQUIRE(window.limiting.start_s == 1);
    REQUIRE(window.limiting.end_s == 4);
    REQUIRE(window.first_offending->end_s == 3);
    REQUIRE(window.first_absolute->end_s == 4);
    REQUIRE(result.status == Status::AbsMaxViolation);
    REQUIRE(result.checks.at(2).measured == 10);
    part.ratings.energy_limits = {{9, 7}};
    REQUIRE(run(part).status == Status::Unassessed);
}

TEST_CASE("Foster states match multistage steps, cooling and repeated pulses", "[derating]") {
    auto part = fixture();
    part.thermal = {};
    part.thermal.foster = {{5, .5}, {10, 2}};
    part.waveform = {{0, 2, 1}, {.125, 2, 1}, {1, 0, 0}, {3, 2, 1}, {3.25, 0, 0}};
    const auto result = run(part);
    const auto z = [](double t) { return 5 * (1 - std::exp(-2 * t)) + 10 * (1 - std::exp(-t / 2)); };
    REQUIRE(result.trajectory.size() == 5);
    REQUIRE(result.trajectory.at(0).temperature_c == 25);
    REQUIRE(result.trajectory.at(1).temperature_c == Approx(25 + 2 * z(.125)));
    REQUIRE(result.peak_temperature->temperature_c == Approx(25 + 2 * z(1)));
    REQUIRE(result.peak_temperature->t_s == 1);
    REQUIRE(result.trajectory.at(3).temperature_c == Approx(25 + 2 * (z(3) - z(2))));
    REQUIRE(result.trajectory.at(4).temperature_c == Approx(25 + 2 * (z(3.25) - z(2.25) + z(.25))));
    part.ratings.max_temperature_c = 37;
    part.ratings.resistor_knee_c = 30;
    REQUIRE(run(part).status == Status::AbsMaxViolation);
    part.thermal.foster[0].tau_s = 0;
    REQUIRE(run(part).status == Status::Unassessed);
}

TEST_CASE("Cauer ladder agrees with the two-node heat balance", "[derating]") {
    auto part = fixture();
    part.thermal = {};
    part.thermal.cauer = {{1, 1}, {1, 1}};
    part.waveform = {{0, 1, 1}, {1, 1, 1}, {100, 0, 0}};
    const auto result = run(part);
    // For unit components the junction rise satisfies y'' + 3y' + y = 2, y'(0) = 1.
    const double root = std::sqrt(5.);
    const double y = 2 - (1 + 2 / root) * std::exp((-3 + root) / 2)
                       - (1 - 2 / root) * std::exp((-3 - root) / 2);
    REQUIRE(result.trajectory.at(1).temperature_c == Approx(25 + y).epsilon(1e-12));
    REQUIRE(result.trajectory.at(2).temperature_c == Approx(27));
    part.thermal.cauer.push_back({2, .5});
    REQUIRE(run(part).trajectory.at(2).temperature_c == Approx(29));
    part.thermal.cauer[1].capacitance_j_per_k = -1;
    REQUIRE(run(part).status == Status::Unassessed);
    part.thermal.cauer.resize(33);
    REQUIRE(run(part).status == Status::Unassessed);
}

TEST_CASE("Case temperature and polarized capacitor life stay inside published bounds", "[derating]") {
    for (const auto kind : {Kind::Electrolytic, Kind::Tantalum}) {
        auto part = fixture(kind);
        part.thermal = {};
        part.thermal.theta_jc = 5;
        REQUIRE(run(part).status == Status::Unassessed);
        part.thermal.case_c = 80;
        part.ratings.max_temperature_c = 105;
        const auto cold = run(part);
        REQUIRE(*cold.life_hours == Approx(8000));
        part.thermal.case_c = 90;
        REQUIRE(*run(part).life_hours == Approx(*cold.life_hours / 2));
        part.ratings.surge_a = .9;
        REQUIRE(run(part).status == Status::AbsMaxViolation);
        part.ratings.life_min_c = 96;
        REQUIRE_FALSE(run(part).life_hours);
        REQUIRE(run(part).status == Status::Unassessed);
        part.ratings.life_hours.reset();
        REQUIRE(run(part).status == Status::Unassessed);
    }
}

TEST_CASE("Electrolytic life uses the thermal rise once and obeys the seal limit", "[derating][799]") {
    auto part = fixture(Kind::Electrolytic);
    auto& r = part.ratings;
    r.max_temperature_c = 105;
    part.waveform.front().loss_w = 0;
    part.ambient_c = 65;
    REQUIRE(*run(part).life_hours == Approx(32000));
    REQUIRE_FALSE(run(part).seal->outside_validity);
    part.ambient_c = 40;
    REQUIRE(*run(part).life_hours == 15 * 8760);
    part.ambient_c = 25;
    r.seal_years = 13;
    const auto cold = run(part);
    REQUIRE(*cold.life_hours == 13 * 8760);
    REQUIRE(cold.seal->limited);
    REQUIRE(cold.seal->ambient_clamped);
    REQUIRE(cold.seal->outside_validity);
    const auto report = parse(ComponentStressDeratingAnalyzer::analyze({&part, 1}));
    const auto& row = report.obj_val.at("parts").arr_val.front().obj_val;
    CHECK(row.at("seal_limited").bool_val);
    CHECK(row.at("ambient_clamped").bool_val);
    CHECK(row.at("outside_life_validity").bool_val);

    r.seal_years = 20;
    r.manufacturer_qualification = " \t\n";
    CHECK_FALSE(run(part).life_hours);
    CHECK(run(part).status == Status::Unassessed);
    r.manufacturer_qualification = "Manufacturer record FC-20";
    CHECK(*run(part).life_hours == 20 * 8760);
    r.seal_years = 15;
    r.manufacturer_qualification.clear();
    part.ambient_c = 45;
    REQUIRE(*run(part).life_hours == Approx(128000));
    part.waveform.front().loss_w = 5;
    r.ripple_heating = RippleHeating::HalvePer5C;
    CHECK(*run(part).life_hours == Approx(64000));
    r.ripple_heating = RippleHeating::HalvePer10C;
    CHECK(*run(part).life_hours / 8760 == Approx(10.33).margin(.005));
    r.ripple_heating = RippleHeating::Unknown;
    CHECK_FALSE(run(part).life_hours);
}

TEST_CASE("Short low-duty pulses can violate SOA despite low average power", "[derating]") {
    for (const auto kind : {Kind::MOSFET, Kind::Diode, Kind::BJT}) {
        auto part = fixture(kind);
        part.ratings.soa = {{1e-6, 16}, {1e-4, 4}, {.01, 1}};
        part.ratings.power_w = 20;
        part.waveform = {{0, 5, 2}, {1e-5, 0, 0}, {1, 0, 0}};
        const auto over = run(part);
        REQUIRE(over.energy_j == Approx(.0001));
        REQUIRE(over.status == Status::AbsMaxViolation);
        REQUIRE(*over.soa_margin_w == Approx(-2));
        REQUIRE(*over.soa_width_margin_s < 0);
        REQUIRE(metric(over, "soa_w").limiting.end_s == 1e-5);
        part.waveform[1].t_s = 1e-6;
        const auto shorter = run(part);
        REQUIRE(shorter.status == Status::Pass);
        REQUIRE(shorter.pulses.front().energy_j == Approx(.00001));
        REQUIRE(*shorter.soa_width_margin_s > 0);
        part.waveform[1].t_s = 1e-4;
        part.waveform[0].voltage_v = 2;
        REQUIRE(*run(part).soa_width_margin_s == 0);
        REQUIRE(run(part).status == Status::DeratingWarn);
        part.waveform[1].t_s = 1e-7;
        REQUIRE(run(part).status == Status::Unassessed);
        part.waveform[1].t_s = .1;
        REQUIRE_FALSE(run(part).soa_margin_w);
        part.ratings.soa = {{1, 10}, {2, 20}};
        REQUIRE(run(part).status == Status::Unassessed);
        part.ratings.soa.clear();
        REQUIRE(run(part).status == Status::Unassessed);
    }
}

TEST_CASE("SOA localizes a late power step after a separate pulse", "[derating]") {
    auto part = fixture(Kind::MOSFET);
    part.ratings.soa = {{.25, 10}, {.5, 5}, {1, 2.5}};
    part.waveform = {{0, 2, 1}, {.25, 0, 0}, {1, 1, 1}, {1.125, 1, 1},
                     {1.25, 2, 2}, {1.5, 3, 2}, {1.75, 0, 0}};
    const auto result = run(part);
    REQUIRE(result.status == Status::AbsMaxViolation);
    REQUIRE(result.pulses.size() == 2);
    REQUIRE_FALSE(result.pulses.front().soa_width_margin_s);
    REQUIRE(*result.pulses.back().soa_limit_w == Approx(10. / 3));
    REQUIRE(*result.soa_width_margin_s == Approx(2.5 / 6 - .75));
    const auto& check = metric(result, "soa_w");
    REQUIRE(check.first_offending->start_s == 1.25);
    REQUIRE(check.first_absolute->start_s == 1.5);
    REQUIRE(check.limiting.start_s == 1);
    REQUIRE(check.limiting.end_s == 1.75);
}

TEST_CASE("A capacitor surge excursion is bounded in voltage and duration", "[derating]") {
    auto part = fixture(Kind::Tantalum);
    part.ratings.surge_voltage_v = 15;
    part.waveform = {{0, 4, .1}, {1, 11, .1}, {1.25, 12, .1}, {1.5, 0, 0}};
    REQUIRE(run(part).status == Status::Unassessed);
    part.ratings.surge_duration_s = .5;
    const auto at_limit = run(part);
    REQUIRE(at_limit.status == Status::DeratingWarn);
    REQUIRE(metric(at_limit, "surge_duration_s").measured == .5);
    part.waveform.back().t_s = 1.6;
    REQUIRE(run(part).status == Status::AbsMaxViolation);
    part.waveform.back().t_s = 1.5;
    part.waveform[1].voltage_v = 16;
    REQUIRE(run(part).status == Status::AbsMaxViolation);
    part.waveform.pop_back();
    REQUIRE(run(part).status == Status::Unassessed);
}

TEST_CASE("A polarized capacitor needs a distinct reverse bias rating", "[derating]") {
    auto part = fixture(Kind::Electrolytic);
    part.waveform.front().voltage_v = -.5;
    REQUIRE(run(part).status == Status::Unassessed);
    part.ratings.reverse_voltage_v = .25;
    REQUIRE(run(part).status == Status::AbsMaxViolation);
    part.ratings.reverse_voltage_v = 1;
    REQUIRE(run(part).status == Status::Pass);
    part.ratings.min_temperature_c = 40;
    REQUIRE_FALSE(run(part).life_hours);
}

TEST_CASE("A late overload remains visible even when the model is incomplete", "[derating]") {
    auto part = fixture(Kind::MOSFET);
    part.waveform = {{0, 0, 0}, {.1, 9, 0}, {.2, 12, 2}};
    const auto report = ComponentStressDeratingAnalyzer::analyze({&part, 1});
    const auto& result = report.parts.front();
    REQUIRE(result.status == Status::Unassessed);
    REQUIRE(result.missing.front() == "incomplete_pulse");
    REQUIRE(metric(result, "voltage_v").first_offending->start_s == .1);
    REQUIRE(metric(result, "voltage_v").first_absolute->start_s == .2);
    REQUIRE(report.violations.front().status == Status::AbsMaxViolation);
    REQUIRE(report.violations.front().interval->start_s == .2);
    part.thermal = {};
    part.thermal.foster = {{50, .1}};
    part.ambient_c = -50;
    part.waveform = {{0, 3, 2}, {1, 0, 0}};
    const auto cold = run(part);
    REQUIRE(cold.status == Status::Unassessed);
    REQUIRE(metric(cold, "temperature_c").status == Status::AbsMaxViolation);
}

TEST_CASE("Clamp and magnetic limits use the appropriate independent probes", "[derating]") {
    for (auto kind : {Kind::IC, Kind::Regulator}) {
        auto part = fixture(kind);
        REQUIRE(run(part).status == Status::Unassessed);
        part.waveform = {{0, 6, 5, 1, -.009}, {.5, 6, 5, 1, 0}};
        REQUIRE(run(part).status == Status::DeratingWarn);
        part.waveform[1].clamp_a = .011;
        REQUIRE(run(part).status == Status::AbsMaxViolation);
    }
    auto part = fixture(Kind::Inductor);
    part.waveform = {{0, 1, -3.1}, {.01, 0, 0}, {1, 0, 0}};
    REQUIRE(run(part).status == Status::AbsMaxViolation);
    part.waveform[0].current_a = 2.2;
    REQUIRE(run(part).status == Status::Pass);
    part.waveform[1].t_s = .99;
    REQUIRE(run(part).status == Status::AbsMaxViolation);
    part.ratings.rms_a.reset();
    REQUIRE(run(part).status == Status::Unassessed);
}

TEST_CASE("Unknown ratings and unsupported curves never pass", "[derating]") {
    auto part = fixture();
    part.thermal = {};
    REQUIRE_FALSE(run(part).peak_temperature);
    REQUIRE(run(part).status == Status::Unassessed);
    part.thermal.theta_ja = -2;
    REQUIRE(run(part).status == Status::Unassessed);
    part.thermal.theta_ja = 1;
    part.thermal.foster = {{1, 1}};
    REQUIRE(run(part).status == Status::Unassessed);
    part.thermal.foster.clear();
    part.ambient_c = -55;
    REQUIRE(run(part).status == Status::Unassessed);
    part.ambient_c = 155;
    REQUIRE(run(part).status == Status::Unassessed);
    part.ambient_c = 25;
    part.ratings.voltage_v.reset();
    REQUIRE(run(part).status == Status::Unassessed);
    part.ratings = {};
    REQUIRE(run(part).status == Status::Unassessed);
    auto policy = derating_policy(DeratingProfile::Automotive);
    policy.limits.at(Kind::Resistor).current = 1.001;
    REQUIRE(run(fixture(), policy).status == Status::Unassessed);
    REQUIRE(run(fixture(Kind::Unknown)).status == Status::Unassessed);
    part.waveform.clear();
    const auto absent = parse(ComponentStressDeratingAnalyzer::analyze({&part, 1}));
    REQUIRE(absent.obj_val.at("parts").arr_val.front().obj_val.at("peak_voltage_v").kind ==
            detail::JsonValue::Kind::Null);
    REQUIRE(run(part).status == Status::Unassessed);
    part.waveform = {{0, 1, 1}, {0, 2, 3}, {1, 1, 0}};
    REQUIRE(run(part).status == Status::Unassessed);
    part.waveform = {{0, 1, std::numeric_limits<double>::quiet_NaN()}, {1, 1, 0}};
    REQUIRE(run(part).status == Status::Unassessed);
    part.waveform = {{0, 1e308, 1}, {3, 1, 0}};
    const auto overflow = ComponentStressDeratingAnalyzer::analyze({&part, 1});
    REQUIRE(overflow.parts.front().status == Status::Unassessed);
    REQUIRE(parse(overflow).obj_val.at("parts").arr_val.front().obj_val.at("energy_j").kind ==
            detail::JsonValue::Kind::Null);
}

TEST_CASE("Stress summaries are canonical, escaped and ordered by severity", "[derating]") {
    auto a = fixture(Kind::Electrolytic);
    a.reference = "C\"1\\\n";
    auto b = fixture(Kind::MOSFET);
    b.reference = "Q1";
    b.waveform = {{0, 2, 1}, {1, 0, 0}};
    auto c = fixture();
    c.ratings.voltage_v.reset();
    c.thermal = {};
    auto d = fixture();
    d.fitted = false;
    auto e = fixture(Kind::MLCC);
    e.reference = "C2";
    e.waveform.front().voltage_v = 8;
    std::array parts{a, b, c, d, e};
    const auto report = ComponentStressDeratingAnalyzer::analyze(parts);
    std::reverse(parts.begin(), parts.end());
    REQUIRE(format_component_stress_json(report) ==
            format_component_stress_json(ComponentStressDeratingAnalyzer::analyze(parts)));
    REQUIRE(report.parts.size() == 4);
    REQUIRE(report.violations.size() == 4);
    REQUIRE(report.violations.front().status == Status::AbsMaxViolation);
    REQUIRE(report.violations.back().status == Status::DeratingWarn);
    const auto root = parse(report);
    const auto& rows = root.obj_val.at("parts").arr_val;
    REQUIRE(rows.front().obj_val.at("reference").str_val == a.reference);
    REQUIRE(rows.front().obj_val.at("life_hours").num_val > 0);
    REQUIRE(rows.at(2).obj_val.at("soa_margin_w").num_val == -1);
    REQUIRE(rows.at(3).obj_val.at("status").str_val == "UNASSESSED");
    REQUIRE(root.obj_val.at("violations").arr_val.at(0).obj_val.at("metric").str_val == "soa_w");
    for (auto profile : {DeratingProfile::Automotive, DeratingProfile::HighReliability})
        REQUIRE(parse(ComponentStressDeratingAnalyzer::analyze(parts, derating_policy(profile)))
                    .obj_val.at("screening_only").bool_val);
    parts.front().reference = "R1";
    REQUIRE_THROWS_AS(ComponentStressDeratingAnalyzer::analyze(parts), std::invalid_argument);
    parts.front().reference.clear();
    REQUIRE_THROWS_AS(ComponentStressDeratingAnalyzer::analyze(parts), std::invalid_argument);
}

}  // namespace
