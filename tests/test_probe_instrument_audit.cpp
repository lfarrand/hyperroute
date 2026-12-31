// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/probe_instrument_audit.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {

using namespace kr::probe;

constexpr Fixture fixture{true, true, true};
constexpr ProbeModel scope{10, 1e6, 10e-12, 100e-9};
constexpr Pulse pulse{4, 0, 3.3, 1.5, 2};
constexpr Timing timing{10, 50, 15};

TEST_CASE("Keep protective bonds intact on explicitly isolated low-voltage fixtures", "[item992]") {
    for (auto f : {Fixture{}, Fixture{false, true, true}, Fixture{true, false, true},
                   Fixture{true, true, false}}) {
        CHECK_THROWS_AS(enumerate_shorts(f, {}, {}, {{"A", "B"}}), std::invalid_argument);
        CHECK_THROWS_AS(compare_waveforms(f, scope, 1e-10, {0, 1}, 0.5), std::invalid_argument);
        CHECK_THROWS_AS(audit_capture(f, pulse, timing), std::invalid_argument);
        CHECK_THROWS_AS(preview_landing(f, {}, {}, {1, 1, 0, 0, 0}), std::invalid_argument);
    }
}

TEST_CASE("Two harmless clips can short the fixture through earth or USB", "[item992]") {
    const Lead a{"left", {{"A", "scope"}}}, b{"right", {{"B", "pc"}}};
    const std::vector<Nodes> forbidden{{"B", "A"}, {"A", "B"}};
    for (const auto& common : {"earth", "USB ground", "USB shield"}) {
        const std::vector<Nodes> bonds{{"scope", common}, {common, "pc"}};
        CHECK(enumerate_shorts(fixture, bonds, {a}, forbidden).empty());
        CHECK(enumerate_shorts(fixture, bonds, {b}, forbidden).empty());
        const auto both = enumerate_shorts(fixture, bonds, {b, a}, forbidden);
        REQUIRE(both.size() == 1);
        CHECK(both.front().leads == std::vector<std::string>{"left", "right"});
        CHECK(both.front().forbidden.a == "A");
    }
    const Lead usb{"usb", {{"scope", "shield"}, {"ground", "pc"}}};
    const std::vector<Nodes> fixed{{"shield", "ground"}};
    const auto triple = enumerate_shorts(fixture, fixed, {a, b, usb}, forbidden);
    REQUIRE(triple.size() == 1);
    CHECK(triple[0].leads == std::vector<std::string>{"left", "right", "usb"});
    CHECK(enumerate_shorts(fixture, {}, {a, b, usb}, forbidden).empty());
}

TEST_CASE("Report each minimal set in stable order and omit redundant leads", "[item992]") {
    std::vector<Lead> leads{{"z", {{"A", "B"}}}, {"b", {{"B", "X"}}}, {"a", {{"A", "X"}}},
                            {"c", {{"X", "B"}}}, {"d", {{"X", "Y"}, {"Y", "B"}}}};
    for (int i = 0; i < 2; ++i) {
        const auto result = enumerate_shorts(fixture, {{"P", "Q"}}, leads, {{"A", "B"}, {"P", "Q"}});
        REQUIRE(result.size() == 5);
        CHECK(result[0].leads.empty());
        CHECK(result[0].forbidden.a == "P");
        CHECK(result[1].leads == std::vector<std::string>{"z"});
        CHECK(result[2].leads == std::vector<std::string>{"a", "b"});
        CHECK(result[3].leads == std::vector<std::string>{"a", "c"});
        CHECK(result[4].leads == std::vector<std::string>{"a", "d"});
        std::reverse(leads.begin(), leads.end());
    }
    CHECK_THROWS_AS(enumerate_shorts(fixture, {}, {leads[0], leads[0]}, {{"A", "B"}}), std::invalid_argument);
    CHECK_THROWS_AS(enumerate_shorts(fixture, {}, {}, {}), std::invalid_argument);
}

TEST_CASE("Ground lead inductance causes ringing on the indicated step", "[item992]") {
    std::vector<double> source(151, 3.3);
    source.front() = 0;
    const auto wave = compare_waveforms(fixture, scope, 1e-10, source, 1.5);
    REQUIRE(wave.trace.size() == source.size());
    CHECK(wave.ringing_edges == std::vector<std::size_t>{1});
    CHECK(wave.lost_crossings.empty());
    // ngspice 45.2 gives these voltages 3 ns after a 0.1 ps edge.
    CHECK(wave.trace[31].unloaded_v == 3.3);
    CHECK(std::abs(wave.trace[31].loaded_tip_v - 3.258758) < 1e-6);
    CHECK(std::abs(wave.trace[31].indicated_v - 6.089297) < 1e-6);
    CHECK(std::abs(wave.trace[32].indicated_v - 6.119241) < 0.005);
    const auto csv = waveform_csv(wave);
    CHECK(csv.starts_with("time_s,unloaded_v,loaded_tip_v,indicated_v\n0,0,0,0\n"));
    CHECK(std::count(csv.begin(), csv.end(), '\n') == 152);
    CHECK(wave.trace == compare_waveforms(fixture, scope, 1e-10, source, 1.5).trace);
    auto spring = scope;
    spring.ground_h = 0;
    const auto clean = compare_waveforms(fixture, spring, 1e-10, source, 1.5);
    CHECK(clean.ringing_edges.empty());
    CHECK(clean.lost_crossings.empty());
    CHECK(clean.trace[31].indicated_v < 3.3);
    CHECK_THROWS_AS(compare_waveforms(fixture, scope, 1e-8, source, 1.5), std::invalid_argument);
}

TEST_CASE("Input capacitance and resistance suppress threshold crossings", "[item992]") {
    const std::vector<double> source{0, 3, 3, 3, 0, 0, 0, 0};
    for (const auto p : {ProbeModel{1000, 1e6, 100e-12, 0}, ProbeModel{1000, 500, 1e-12, 0},
                         ProbeModel{1000, 500, 1e-12, 1e-9}}) {
        const auto wave = compare_waveforms(fixture, p, 1e-9, source, 1.5);
        CHECK(wave.lost_crossings == std::vector<std::size_t>{1, 4});
        CHECK(wave.ringing_edges.empty());
        CHECK(wave.trace[3].indicated_v < 1.5);
    }
    // A one-step pulse and a ramp both cross before the next opposite edge.
    for (const auto& values : {std::vector<double>{0, 3, 0, 0}, std::vector<double>{0, 2, 3, 0, 0}}) {
        const auto fast = compare_waveforms(fixture, {10, 1e6, 1e-12, 0}, 1e-9, values, 1.5);
        CHECK(fast.lost_crossings.empty());
    }
    // The repeated pole has a decay rate of two.
    auto critical = compare_waveforms(fixture, {3, 1, 1, 1}, 1, {0, 4, 4}, 0.2);
    CHECK(std::abs(critical.trace.back().indicated_v - (1 - 3 * std::exp(-2))) < 1e-12);
    CHECK_THROWS_AS(compare_waveforms(fixture, scope, 0, source, 1.5), std::invalid_argument);
}

TEST_CASE("Pulse windows include the falling edge at a sample and the wrap gap", "[item992]") {
    const auto narrow = audit_capture(fixture, pulse, timing);
    CHECK(narrow.status == CaptureStatus::MissedPhases);
    CHECK(narrow.missed == std::vector<PhaseWindow>{{0, 6}, {10, 16}, {20, 26}, {30, 46}});
    const auto clipped = audit_capture(fixture, pulse, Timing{10, 50, 15, PhaseWindow{5, 11}});
    CHECK(clipped.missed == std::vector<PhaseWindow>{{5, 6}, {10, 11}});
    CHECK(audit_capture(fixture, pulse, Timing{10, 50, 15, PhaseWindow{6, 10}}).status ==
          CaptureStatus::Guaranteed);
    auto wide = pulse;
    wide.width_ps = 10;
    CHECK(audit_capture(fixture, wide, timing).missed == std::vector<PhaseWindow>{{30, 40}});
    wide.width_ps = 20;
    const auto proof = audit_capture(fixture, wide, timing);
    CHECK(proof.status == CaptureStatus::Guaranteed);
    CHECK(proof.missed.empty());
    CHECK(audit_capture(fixture, wide, Timing{10, 50, 50}).missed == std::vector<PhaseWindow>{{0, 50}});
    CHECK(audit_capture(fixture, wide, std::nullopt).status == CaptureStatus::UnknownTiming);
    CHECK(audit_capture(fixture, wide, Timing{10, 50}).status == CaptureStatus::UnknownTiming);
    CHECK_THROWS_AS(audit_capture(fixture, Pulse{50, -1, 1}, timing), std::invalid_argument);
    CHECK_THROWS_AS(audit_capture(fixture, wide, Timing{0, 50, 0}), std::invalid_argument);
    for (auto p : {Pulse{50, 0, 3, 4, 2}, Pulse{50, 0, 3, 2, 4}, Pulse{50, 2, 3, 2, 3}}) {
        const auto miss = audit_capture(fixture, p, timing);
        CHECK(miss.status == CaptureStatus::ThresholdMismatch);
        CHECK(miss.missed == std::vector<PhaseWindow>{{0, 50}});
    }
    CHECK(audit_capture(fixture, Pulse{50, 0, 3, 3, 3}, timing).status == CaptureStatus::Guaranteed);
}

TEST_CASE("Compare phase windows with each sample on small frames", "[item992]") {
    for (int frame = 1; frame <= 12; ++frame)
        for (int dead = 0; dead <= frame; ++dead)
            for (int period = 1; period <= 13; ++period)
                for (int width = 1; width <= frame + 1; ++width) {
                    const auto result = audit_capture(fixture, {width, 0, 1, 0.5, 0.5}, Timing{period, frame, dead});
                    for (int start = 1; start <= frame; ++start) {
                        bool seen = false;
                        for (int t = start; t < start + width; ++t)
                            if (t % frame < frame - dead && (t % frame) % period == 0) seen = true;
                        const bool missed = std::any_of(result.missed.begin(), result.missed.end(),
                            [&](auto w) { return start > w.after_ps && start <= w.through_ps; });
                        REQUIRE(missed != seen);
                    }
                }
}

const LandPair spring{{1'000'000, 0}, {1'000'000, 600'000}, 100'000, 0.25};
const Limits limits{100'000, 600'000, 0, 0.2, 0.5};

Extraction board() {
    return {{0, 0}, {3'000'000, 0},
            {{{0, 0}, {2'000'000, 0}, 50'000}, {{3'000'000, 0}, {2'000'000, 0}, 50'000}},
            {{{0, 600'000}, {3'000'000, 600'000}, 50'000}}, {}};
}

TEST_CASE("An in-line land needs exact clearance and an adjacent spring return", "[item992]") {
    auto copper = board();
    copper.other.push_back({{0, -250'000}, {3'000'000, -250'000}, 50'000});
    const auto good = preview_landing(fixture, copper, spring, limits);
    CHECK(good.zero_stub);
    CHECK(good.accepted());
    CHECK(good.added_pf == 0.25);
    copper.other.front().radius_nm++;
    const auto close = preview_landing(fixture, copper, spring, limits);
    CHECK_FALSE(close.clearance_ok);
    CHECK_FALSE(close.accepted());
    copper = board();
    auto rules = limits;
    --rules.max_return_pitch_nm;
    CHECK_FALSE(preview_landing(fixture, copper, spring, rules).accepted());
    auto near = spring;
    near.radius_nm = 260'000;
    CHECK_FALSE(preview_landing(fixture, copper, near, limits).clearance_ok);
    copper.ground.clear();
    CHECK_FALSE(preview_landing(fixture, copper, spring, limits).return_ok);
    rules.max_added_pf = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(preview_landing(fixture, copper, spring, rules), std::invalid_argument);
}

TEST_CASE("The unpopulated header adds copper and capacitance", "[item992]") {
    const auto copper = board();
    LandPair header{{2'000'000, 0}, {2'000'000, 600'000}, 100'000, 0.25};
    const auto good = preview_landing(fixture, copper, spring, limits, header);
    CHECK(good.accepted());
    CHECK(good.added_pf == 0.5);
    CHECK(good.zero_stub);
    header.added_pf = 0.26;
    CHECK_FALSE(preview_landing(fixture, copper, spring, limits, header).accepted());
    CHECK_FALSE(preview_landing(fixture, copper, spring, limits, spring).clearance_ok);
    header.signal.y = 1;
    CHECK_FALSE(preview_landing(fixture, copper, spring, limits, header).path_ok);
}

TEST_CASE("A round land must not bridge two turns of a signal track", "[item992]") {
    auto copper = board();
    copper.signal.push_back({copper.sink, {3'000'000, -150'000}, 50'000});
    copper.sink = {0, -150'000};
    copper.signal.push_back({{3'000'000, -150'000}, copper.sink, 50'000});
    const auto bridge = preview_landing(fixture, copper, spring, limits);
    CHECK_FALSE(bridge.path_ok);
    CHECK_FALSE(bridge.zero_stub);
    CHECK_FALSE(bridge.accepted());
    auto small = spring;
    --small.radius_nm;
    CHECK(preview_landing(fixture, copper, small, limits).accepted());
}

TEST_CASE("Extract the whole path before a zero-stub claim", "[item992]") {
    auto copper = board();
    copper.signal.push_back({{2'000'000, 0}, {2'000'000, -500'000}, 50'000});
    auto result = preview_landing(fixture, copper, spring, limits);
    CHECK_FALSE(result.zero_stub);
    CHECK_FALSE(result.accepted());
    CHECK(result.stub_mm == 0.5);
    CHECK(result.added_pf == 0.35);
    auto rules = limits;
    rules.max_stub_mm = 0.5;
    CHECK(preview_landing(fixture, copper, spring, rules).accepted());
    rules.max_stub_mm = 0.49;
    CHECK_FALSE(preview_landing(fixture, copper, spring, rules).signal_ok);
    rules.max_stub_mm = 1;
    rules.max_added_pf = 0.34;
    CHECK_FALSE(preview_landing(fixture, copper, spring, rules).signal_ok);
    auto off = spring;
    off.signal = copper.signal.back().b;
    CHECK_FALSE(preview_landing(fixture, copper, off, rules).path_ok);

    for (const auto& track : std::vector<Track>{{{500'000, 0}, {500'000, -100'000}, 1},
                                                {{1, 2}, {3, 4}, 1}, {{0, 0}, {1, 0}, 1},
                                                {{1, -1}, {1, 1}, 1}, {{0, 0}, {0, 0}, 1}}) {
        copper.signal.back() = track;
        const auto invalid = preview_landing(fixture, copper, spring, limits);
        CHECK_FALSE(invalid.zero_stub);
        CHECK_FALSE(invalid.accepted());
    }
    copper.signal.clear();
    CHECK_FALSE(preview_landing(fixture, copper, spring, limits).accepted());
}

}  // namespace
