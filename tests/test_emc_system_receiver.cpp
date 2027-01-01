// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/emc_system_receiver.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace {

using Catch::Approx;
using Model = kr::EmcSystemReceiverModel;
using Profile = kr::EmcReceiverProfile;
using Rbw = kr::EmcRbw;
using Complex = std::complex<double>;
constexpr double pi = std::numbers::pi;
constexpr double light = 299792458;
constexpr double fundamental = std::numbers::sqrt2 / pi;

kr::EmcReceiverFixture fixture(double hz, Profile p = Profile::Cispr32B) {
    kr::EmcReceiverFixture f;
    f.profile = p;
    f.source = {hz, 1, 1};
    f.source_calibration = kr::EmcCalibration{150e3, 1e9, 0};
    f.detector_calibration = f.source_calibration;
    f.cable.reference_conductor = true;
    f.cable.length_m = 0.01;
    f.cable.spacing_m = 0.002;
    f.cable.h_m = 0.8;
    return f;
}

kr::EmcReceiverFixture radiated(double hz, Profile p = Profile::Cispr32B, double distance = 3) {
    auto f = fixture(hz, p);
    f.observation = kr::EmcObservation::Radiated;
    f.distance_m = distance;
    return f;
}

kr::EmcReceiverReading reading(const kr::EmcReceiverFixture& f, unsigned n = 1) {
    const auto result = Model::measure(f, n);
    INFO(result.withheld_reason);
    REQUIRE(result.reading);
    CHECK(result.withheld_reason.empty());
    CHECK(result.frequency_hz == n * f.source.switching_hz);
    CHECK(result.prescreen_model_only);
    CHECK(result.notice == "Accredited EMC chamber verification required.");
    return *result.reading;
}

TEST_CASE("LISN magnitude, phase and band edges agree with the parallel admittance", "[emc667]") {
    for (auto p : {Profile::Cispr32B, Profile::Cispr25Class5}) {
        const bool car = p == Profile::Cispr25Class5;
        const double end = car ? 108e6 : 30e6;
        CHECK_FALSE(Model::lisn_impedance(p, 149999));
        CHECK_FALSE(Model::lisn_impedance(p, end + 1));
        for (double hz : {150e3, 500e3, 1e6, 10e6, 30e6, end}) {
            const auto z = Model::lisn_impedance(p, hz);
            REQUIRE(z);
            const double x = 2 * pi * hz * (car ? 5e-6 : 50e-6);
            CHECK(std::abs(*z) == Approx(1 / std::hypot(0.02, 1 / x)));
            CHECK(std::arg(*z) == Approx(std::atan(50 / x)));
        }
        CHECK(std::abs(*Model::lisn_impedance(p, 150e3)) == Approx(car ? 4.69 : 34.29).margin(0.02));
        CHECK(std::abs(*Model::lisn_impedance(p, end)) == Approx(50).margin(0.01));
    }
}

TEST_CASE("Independent matched generator and reflected line give each 50 ohm terminal", "[emc667]") {
    // Independent per-wire travelling waves. Zs = Z0 eliminates re-reflections.
    for (auto p : {Profile::Cispr32A, Profile::Cispr25Class3}) {
        const bool car = p == Profile::Cispr25Class3;
        for (double hz : {150e3, 1e6, 5e6, 30e6, car ? 108e6 : 15e6}) {
            auto f = fixture(hz, p);
            f.source.return_step_v = -0.4;
            f.cable.length_m = 0.73;
            f.cable.velocity_factor = 0.72;
            f.cable.common.characteristic_ohm = 25;
            const auto r = reading(f);
            const Complex y{0.02, -1 / (2 * pi * hz * (car ? 5e-6 : 50e-6))};
            const auto gamma = (1.0 - 50.0 * y) / (1.0 + 50.0 * y);
            const auto v = std::polar(fundamental / 2, -pi / 2 - 2 * pi * hz * 0.73 / (0.72 * light))
                           * (1.0 + gamma);
            CHECK(std::abs(r.common.load_v + r.differential.load_v / 2.0 - v) < 1e-12);
            CHECK(std::abs(r.common.load_v - r.differential.load_v / 2.0 + 0.4 * v) < 1e-12);
            CHECK(r.units == "dBuV");
            CHECK(r.peak.level_db == Approx(20 * std::log10(1e6 * std::abs(v))).margin(1e-8));
            CHECK(r.quasi_peak.level_db == r.peak.level_db);
            CHECK(r.average.level_db == r.peak.level_db);
        }
    }
}

TEST_CASE("Modal pi, LC and common-mode choke include reactive parasitics", "[emc667]") {
    auto f = fixture(2e6);
    f.source.return_step_v = -1;
    const auto bare = reading(f);
    CHECK(std::abs(bare.common.load_v) == 0);
    auto& filter = f.cable.differential.filter;
    filter.series = {10e-6, 0.2, 10e-12};
    filter.output = {100e-9, 0.02, 2e-9};
    const auto lc = reading(f);
    CHECK(lc.differential.insertion_loss_db > 35);
    CHECK(*lc.average.margin_db - *bare.average.margin_db == Approx(lc.differential.insertion_loss_db));
    filter.input = {47e-9, 0.03, 1e-9};
    const auto pi_filter = reading(f);
    CHECK(pi_filter.peak.level_db < lc.peak.level_db);
    filter.series.epc_f = 0;
    CHECK(std::abs(reading(f).peak.level_db - pi_filter.peak.level_db) > 0.05);
    filter.output.esl_h = 0;
    CHECK(std::abs(reading(f).peak.level_db - pi_filter.peak.level_db) > 0.1);
    f.source.return_step_v = 1;
    const auto before = reading(f);
    f.cable.common.filter.series = {100e-6, 0.5, 8e-12};
    const auto after = reading(f);
    CHECK(*after.quasi_peak.margin_db > *before.quasi_peak.margin_db + 20);
    CHECK(after.common.insertion_loss_db == Approx(before.peak.level_db - after.peak.level_db));
    CHECK(std::abs(after.differential.load_v) == 0);
}

TEST_CASE("Short matched dipole agrees with the independent far field and image changes it", "[emc667]") {
    for (double hz : {30e6, 100e6, 300e6, 1e9}) {
        for (double distance : {3, 10}) {
            auto f = radiated(hz, Profile::Cispr32B, distance);
            f.reflection = 0;
            f.cable.common.termination_ohm = f.cable.common.characteristic_ohm;
            const auto r = reading(f);
            const double current = fundamental / (25 + 150);
            const double field = 60 * pi * current * f.cable.length_m * hz / (light * distance);
            CHECK(r.units == "dBuV/m");
            CHECK(r.peak.level_db == Approx(20 * std::log10(field * 1e6)).margin(1.1));
            f.reflection = -1;
            CHECK(std::abs(reading(f).peak.level_db - r.peak.level_db) > 0.01);
        }
    }
    auto pair = radiated(100e6);
    pair.source.return_step_v = -1;
    pair.reflection = 0;
    const auto narrow = reading(pair);
    pair.cable.spacing_m *= 2;
    CHECK(reading(pair).peak.level_db - narrow.peak.level_db == Approx(6.0206).margin(0.001));
}

TEST_CASE("Cable termination interchanges quarter and half wave resonances, ferrite damps CM", "[emc667]") {
    auto f = radiated(100e6);
    f.reflection = 0;
    f.cable.length_m = light / 400e6;
    f.cable.common.source_ohm = 5;
    const auto quarter = reading(f);
    CHECK(std::abs(quarter.common.cable_input_ohm) == Approx(150 * 150 / 1e6));
    f.source.switching_hz = 200e6;
    const auto half = reading(f);
    CHECK(std::abs(half.common.cable_input_ohm) == Approx(1e6));
    CHECK(quarter.peak.level_db > half.peak.level_db + 20);
    f.cable.common.termination_ohm = 1;
    CHECK(std::abs(reading(f).common.cable_input_ohm) == Approx(1));
    f.source.switching_hz = 100e6;
    CHECK(reading(f).peak.level_db < quarter.peak.level_db - 20);
    f.cable.common.termination_ohm = 1e6;
    f.cable.ferrite = {1e-6, 0.1, 2e-12};
    f.cable.core_loss_ohm = 300;
    const auto clamped = reading(f);
    CHECK(clamped.ferrite_ohm.real() > 250);
    CHECK(clamped.peak.level_db < quarter.peak.level_db - 30);
    CHECK(*clamped.quasi_peak.margin_db > *quarter.quasi_peak.margin_db + 30);
}

TEST_CASE("Receiver pulse weighting follows Band A, B, C and D reference points", "[emc667]") {
    for (double hz : {9e3, 100e3, 150e3, 10e6, 30e6, 300e6, 800e6, 1e9}) {
        const bool a = hz < 150e3;
        const bool b = !a && hz < 30e6;
        const auto ref = Model::detector(hz, a ? 25 : 100).value();
        const auto slow = Model::detector(hz, 1).value();
        const auto fast = Model::detector(hz, a ? 100 : 1000).value();
        CHECK(ref.rbw_hz == (a ? 200 : b ? 9e3 : 120e3));
        CHECK(slow.peak == fast.peak);
        CHECK(slow.average < slow.quasi_peak);
        CHECK(fast.quasi_peak <= fast.peak);
        CHECK(20 * std::log10(ref.quasi_peak / slow.quasi_peak) == Approx(a ? 17 : b ? 22.5 : 28.5));
        CHECK(20 * std::log10(fast.quasi_peak / ref.quasi_peak) == Approx(a ? 4 : b ? 4.5 : 8));
        CHECK(Model::detector(hz, 2e6)->quasi_peak == 1);
    }
    CHECK(Model::detector(1e6, 0, Rbw::Hz200)->rbw_hz == 200);
    CHECK(Model::detector(1e6, 0, Rbw::Mhz1)->rbw_hz == 1e6);
    CHECK_FALSE(Model::detector(8e3, 1));
    CHECK_FALSE(Model::detector(1e6, -1));
    CHECK_FALSE(Model::detector(1e6, 0, static_cast<Rbw>(99)));
    auto f = fixture(1e6);
    f.pulse_rate_hz = 100;
    const auto r = reading(f);
    CHECK(r.peak.level_db - r.quasi_peak.level_db == Approx(6.1));
    CHECK(r.average.level_db - r.peak.level_db == Approx(20 * std::log10(100.0 / 9000)));
    f.pulse_rate_hz = 10;
    CHECK(reading(f).quasi_peak.level_db == Approx(r.quasi_peak.level_db - 10));
}

TEST_CASE("Resolved trapezoid harmonics, dither power and calibrations are reproducible", "[emc667]") {
    auto f = fixture(1e6);
    const std::array<unsigned, 5> orders{3, 2, 1, 3, 31};
    const auto rows = Model::spectrum(f, orders);
    REQUIRE(rows.size() == orders.size());
    CHECK(rows[0].harmonic == 3);
    CHECK(rows[0].reading.value().peak.level_db == rows[3].reading.value().peak.level_db);
    CHECK_FALSE(rows[1].reading);  // exact null, no invented noise floor
    CHECK_FALSE(rows[4].reading);
    const double square = reading(f).peak.level_db;
    f.source.duty = 0.25;
    CHECK(reading(f).peak.level_db == Approx(square - 10 * std::log10(2)));
    CHECK(Model::measure(f, 2).reading);
    f.source.duty = 0.5;
    f.source.rise_s = f.source.fall_s = 250e-9;
    const double ramp = reading(f).peak.level_db;
    CHECK(ramp == Approx(square + 20 * std::log10(std::sin(pi / 4) / (pi / 4))));
    f.source.fall_s = 10e-9;
    CHECK(Model::measure(f, 2).reading);
    f.source.fall_s = f.source.rise_s;
    f.source.spread_fraction = 0.018;
    CHECK(reading(f).peak.level_db == Approx(ramp - 20 * std::log10(2)));
    f.source_calibration->correction_db = 3;
    f.detector_calibration->correction_db = -1;
    f.rbw = Rbw::Khz120;
    const auto wide = reading(f);
    CHECK(wide.peak.level_db == Approx(ramp + 2));
    CHECK_FALSE(wide.quasi_peak.limit_db);
    CHECK_FALSE(wide.average.margin_db);
    f.rbw = Rbw::Mhz1;
    f.source.spread_fraction = 0;
    CHECK(reading(f).rbw_hz == 1e6);
}

TEST_CASE("Mains and field limit lines retain the lower transition and the site distance", "[emc667]") {
    for (auto p : {Profile::Cispr32B, Profile::Fcc15B}) {
        CHECK(reading(fixture(150e3, p)).quasi_peak.limit_db == 66);
        CHECK(*reading(fixture(std::sqrt(150e3 * 500e3), p)).average.limit_db == Approx(51));
        CHECK(reading(fixture(500e3, p)).average.limit_db == 46);
        CHECK(reading(fixture(5e6, p)).quasi_peak.limit_db == 56);
        CHECK(reading(fixture(30e6, p)).average.limit_db == 50);
        CHECK(reading(fixture(30e6, p)).rbw_hz == 9e3);
        CHECK_FALSE(reading(fixture(1e6, p)).peak.limit_db);
    }
    for (auto p : {Profile::Cispr32A, Profile::Fcc15A}) {
        CHECK(reading(fixture(499999, p)).quasi_peak.limit_db == 79);
        CHECK(reading(fixture(500e3, p)).average.limit_db == 60);
        CHECK(reading(fixture(1e6, p)).quasi_peak.limit_db == 73);
    }
    CHECK(reading(radiated(230e6)).quasi_peak.limit_db == 40);
    CHECK(reading(radiated(231e6)).quasi_peak.limit_db == 47);
    CHECK(reading(radiated(1e9, Profile::Cispr32A, 10)).quasi_peak.limit_db == 47);
    CHECK(reading(radiated(30e6, Profile::Cispr32B, 10)).quasi_peak.limit_db == 30);
    for (auto p : {Profile::Fcc15A, Profile::Fcc15B}) {
        const bool a = p == Profile::Fcc15A;
        for (double hz : {88e6, 216e6, 960e6, 1e9}) {
            const auto r = reading(radiated(hz, p, a ? 10 : 3));
            const double uv = hz == 88e6 ? (a ? 90 : 100) : hz == 216e6 ? 150 :
                              hz == 960e6 ? (a ? 210 : 200) : (a ? 300 : 500);
            CHECK(*r.quasi_peak.limit_db == Approx(20 * std::log10(uv)));
            CHECK_FALSE(r.average.limit_db);
        }
    }
    CHECK(*reading(radiated(80e6, Profile::Fcc15B, 10)).quasi_peak.limit_db ==
          Approx(20 * std::log10(30)));
}

TEST_CASE("Automotive service overlaps are detector-specific and gaps stay unassessed", "[emc667]") {
    const auto p = Profile::Cispr25Class5;
    const auto q = Profile::Cispr25Class3;
    CHECK(reading(fixture(150e3, p)).peak.limit_db == 70);
    CHECK(reading(fixture(0.3e6, q)).average.limit_db == 70);
    CHECK(reading(fixture(1e6, q)).quasi_peak.limit_db == 57);
    CHECK(reading(fixture(6e6, p)).average.limit_db == 33);
    CHECK_FALSE(reading(fixture(10e6, p)).peak.margin_db);
    CHECK(reading(fixture(27e6, q)).average.limit_db == 36);
    CHECK(reading(fixture(80e6, p)).peak.limit_db == 34);
    CHECK(reading(fixture(80e6, p)).average.limit_db == 18);
    CHECK(reading(fixture(108e6, q)).quasi_peak.limit_db == 37);
    CHECK(reading(radiated(80e6, p, 1)).peak.limit_db == 28);
    CHECK(reading(radiated(80e6, q, 1)).quasi_peak.limit_db == 34);
    CHECK(reading(radiated(80e6, p, 1)).average.limit_db == 15);
    CHECK_FALSE(reading(radiated(200e6, p, 1)).quasi_peak.limit_db);
    CHECK(reading(radiated(200e6, q, 1)).average.limit_db == 28);
    CHECK(reading(radiated(940e6, p, 1)).average.limit_db == 24);
}

TEST_CASE("Uncalibrated, unsupported and singular fixtures withhold all levels", "[emc667]") {
    const auto withheld = [](const kr::EmcReceiverFixture& f, unsigned order = 1) {
        const auto result = Model::measure(f, order);
        CHECK_FALSE(result.reading);
        CHECK_FALSE(result.withheld_reason.empty());
        CHECK(std::isfinite(result.frequency_hz));
    };
    auto f = fixture(1e6);
    withheld(f, 0);
    f.source_calibration.reset();
    withheld(f);
    f = fixture(1e6);
    f.detector_calibration.reset();
    withheld(f);
    f = fixture(1e6);
    f.source.spread_fraction = 0.02;
    f.source_calibration->high_hz = 1.01e6;
    withheld(f);
    f = fixture(1e6);
    f.cable.reference_conductor = false;
    withheld(f);
    f = radiated(100e6);
    f.cable.reference_conductor = false;
    withheld(f);
    withheld(radiated(29e6));
    withheld(radiated(1.1e9));
    withheld(radiated(100e6, Profile::Cispr25Class5, 3));
    withheld(radiated(100e6, Profile::Fcc15B, 1));
    withheld(fixture(108e6 + 1, Profile::Cispr25Class5));
    withheld(fixture(1e6, static_cast<Profile>(99)));
    f = radiated(1e9);
    f.cable.length_m = 2;
    withheld(f);
    f = fixture(std::numeric_limits<double>::infinity());
    withheld(f);
    f = fixture(1e6);
    f.cable.differential.filter.input.esr_ohm = -1;
    withheld(f);
    f = fixture(1e6);
    f.cable.common.filter.series.inductance_h = std::numeric_limits<double>::max();
    withheld(f);
    f = fixture(1e6);
    f.pulse_rate_hz = -1;
    withheld(f);
    f = fixture(1e6);
    f.source.duty = 0.1;
    f.source.rise_s = 300e-9;
    withheld(f);
    f = fixture(150e3);
    f.rbw = Rbw::Mhz1;
    withheld(f);
    f = fixture(1000);
    withheld(f, 1000);
}

}  // namespace

namespace {

// Note 6. Use short pulses with equal area. Step PRBS15 by 12 bits per cycle.
std::vector<kr::IfSample> switching(double dwell, bool triangle, bool prbs) {
    std::vector<kr::IfSample> record;
    unsigned state = 1;
    for (double t = 0; t < dwell;) {
        record.push_back({t, 1e-9});
        const double ramp = 4 * std::abs(std::remainder(t / 74e-6, 1.)) - 1;
        double jump = 0;
        for (int bit = 0; bit < 12; ++bit) {
            state = ((state << 1) | (((state >> 14) ^ (state >> 13)) & 1)) & 32767;
            jump = jump * 2 + (state & 1);
        }
        const double hz = 400e3 + (triangle ? 11400 * ramp : 0) +
                          (prbs ? 5500 * (2 * jump / 4095 - 1) : 0);
        t += 1 / hz;
    }
    return record;
}

std::optional<kr::EmcReplayResult> replay(const kr::EmcReplaySettings& s,
                                          std::span<const kr::IfSample> samples) {
    return Model::replay(s, kr::ReplayInput::RfImpulses, samples);
}

constexpr kr::EmcCalibration port{150e3, 32e6, 0};

}  // namespace

TEST_CASE("The IF filter preserves tone calibration and bandwidth", "[emc667][replay807]") {
    constexpr double dt = 1. / 4e6;
    std::vector<kr::IfSample> samples;
    for (int i = 0; i < 80000; ++i) {
        const double t = (i + 0.5) * dt;
        samples.push_back({t, dt * std::numbers::sqrt2 * std::cos(2 * pi * 400e3 * t)});
    }
    kr::EmcReplaySettings s{400e3, .02, port};
    s.detector.correction_db = 6;
    const auto tone = replay(s, samples).value();
    CHECK(tone.evidence == kr::EmcEvidence::FiniteRecord);
    CHECK(Model::measure(fixture(400e3), 1).evidence == kr::EmcEvidence::Analytical);
    CHECK(Model::detector(400e3, 0)->evidence == kr::EmcEvidence::Analytical);
    CHECK(tone.filter.rbw_hz == 9e3);
    CHECK(tone.filter.dwell_s == s.dwell_s);
    for (double v : {tone.reading.peak_v, tone.reading.quasi_peak_v, tone.reading.average_v})
        CHECK(20 * std::log10(v) == Approx(6).margin(0.5));
    s.tuned_hz += 4500;
    CHECK(20 * std::log10(replay(s, samples)->reading.average_v) == Approx(0).margin(0.5));

    s.tuned_hz = 400e3;
    const kr::IfSample iq[] = {{0, Complex{0, 1}}};
    const auto held = Model::replay(s, kr::ReplayInput::BasebandIQ, iq).value();
    CHECK(held.reading.average_v == Approx(tone.reading.average_v).epsilon(.001));
    s.max_pwm_period_s = 3e-6;
    CHECK_FALSE(Model::replay(s, kr::ReplayInput::BasebandIQ, iq));
}

TEST_CASE("A 100 Hz pulse train gives the Band B reference response", "[emc667][replay807]") {
    std::vector<kr::IfSample> pulses;
    for (int i = 0; i < 100; ++i) pulses.push_back({i * .01, 1e-9});
    const auto r = replay({4e6, 1, port}, pulses).value();
    // The impulse response peaks at three time constants. Its integral is one.
    const double pole = pi * 9000 / std::sqrt(std::numbers::sqrt2 - 1);
    const double peak = std::numbers::sqrt2 * 1e-9 * pole * 4.5 * std::exp(-3.);
    CHECK(20 * std::log10(r.reading.peak_v / peak) == Approx(0).margin(.5));
    CHECK(20 * std::log10(r.reading.quasi_peak_v / peak) == Approx(-6.1).margin(.5));
    CHECK(20 * std::log10(r.reading.average_v / (std::numbers::sqrt2 * 1e-7)) == Approx(0).margin(.5));
}

TEST_CASE("A hybrid clock spreads overlapping harmonics in one record", "[emc667][replay807]") {
    constexpr double dwell = .03;
    const auto fixed = switching(dwell, false, false);
    const auto hybrid = switching(dwell, true, true);
    for (auto [hz, target] : {std::pair{400e3, -1.}, {4e6, -10.}, {30e6, -12.}}) {
        kr::EmcReplaySettings s{hz, dwell, port, Rbw::Khz9};
        const double reference = replay(s, fixed).value().reading.quasi_peak_v;
        double highest = 0;
        // Scan to half the switching frequency on each side in half-RBW steps.
        for (int bin = -44; bin <= 44; ++bin) {
            s.tuned_hz = hz + bin * 4500;
            highest = std::max(highest, replay(s, hybrid).value().reading.quasi_peak_v);
        }
        CAPTURE(hz);
        CHECK(20 * std::log10(highest / reference) == Approx(target).margin(.5));
    }
}

TEST_CASE("A slow PFM interval interrupts the PWM record", "[emc667][replay807]") {
    kr::EmcReplaySettings s{400e3, .01, port, Rbw::Automatic, 3e-6};
    for (bool triangle : {true, false}) {
        auto pulses = switching(s.dwell_s, triangle, !triangle);
        const auto active = replay(s, pulses).value();
        CHECK_FALSE(active.pwm_dropout);
        CHECK(active.reading.quasi_peak_v == replay(s, pulses)->reading.quasi_peak_v);
        pulses.resize(2000);
        for (double t = pulses.back().time_s + 20e-6; t < s.dwell_s; t += 20e-6)
            pulses.push_back({t, 1e-9});
        const auto slow = replay(s, pulses).value();
        CHECK(slow.pwm_dropout);
        CHECK(slow.longest_gap_s == Approx(20e-6));
        CHECK(slow.reading.average_v < active.reading.average_v);
        s.dwell_s += .01;
        CHECK(replay(s, pulses)->longest_gap_s >= .01);
        s.dwell_s = .01;
    }
}

TEST_CASE("The dropout check accepts the longest permitted period", "[emc667][replay807]") {
    const kr::EmcReplaySettings s{400e3, 10e-6, port, Rbw::Khz9, 2.5e-6};
    kr::IfSample pulses[] = {{0, 1e-9}, {2.5e-6, 1e-9}, {5e-6, 1e-9}, {7.5e-6, 1e-9}};
    CHECK_FALSE(replay(s, pulses).value().pwm_dropout);
    pulses[2].value = 0;
    CHECK(replay(s, pulses).value().pwm_dropout);
}

TEST_CASE("The receiver rejects invalid calibration and records", "[emc667][replay807]") {
    kr::EmcReplaySettings s{400e3, .01, port};
    const kr::IfSample valid[] = {{0, 1e-9}};
    CHECK_FALSE(replay({150e3, .01, port}, valid));
    CHECK_FALSE(replay({400e3, 1e8, port}, valid));
    CHECK_FALSE(replay({400e3, 0, port}, valid));
    CHECK_FALSE(replay({400e3, .01, port, Rbw::Khz9, -1}, valid));
    CHECK_FALSE(replay({400e3, .01, {1, 1e6, 1e6}}, valid));
    const double bad = std::numeric_limits<double>::quiet_NaN();
    for (kr::IfSample p : {kr::IfSample{.009, bad}, {.001, 1}, {.1, 1}, {bad, 1},
                            {.008, std::numeric_limits<double>::max()}}) {
        const kr::IfSample pulses[] = {{.005, 0}, p};
        CHECK_FALSE(replay(s, pulses));
    }
}
