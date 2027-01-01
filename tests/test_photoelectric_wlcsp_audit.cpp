// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/photoelectric_wlcsp_audit.hpp"
#include "strict_json.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>

namespace {
using namespace kr::photoelectric;
using enum PlaneKind;

constexpr Box wide{{-200000, 200000}, {-5000, 5000}};
const std::vector<Bin> clear{{{380, 1100}, {1000000, 1000000}}};
const std::vector<Bin> half{{{380, 1100}, {500000, 500000}}};

// Keep the calibration fixed when the assembly or the light path changes.
Calibration calibration(const Experiment& e, Observable fault) {
    return {e.target, e.pulse, clear, fault, 4000, {{-1, 150}, {-1, 1}}};
}

Experiment window_unit(State state, int nm = 850) {
    const std::vector<Bin> dark_window{{{380, 699}, {0, 0}}, {{700, 900}, {500000, 600000}},
                                       {{901, 1100}, {250000, 300000}}};
    Path path{"front", 1000, false, false, true, {{-100, 100}, {-100, 100}}, {{-1, 1}, {-1, 1}},
              {{"slot", Seam, 100, {wide}, 100, clear}, {"dark", Window, 400, {wide}, 0, dark_window},
               {"guide", LightPipe, 900, {wide}, 50, clear}}, {{1600, 2000}}};
    return {{"U1", "bias", "P2", "S4", Package::Wlcsp, state, wide},
            {"flash", 25, 10, {{nm, nm}}}, {path}, true};
}

Experiment board_unit(State state) {
    const Box first{{19000, 21000}, {-1000, 1000}}, second{{79000, 81000}, {-1000, 1000}};
    Path path{"back", 1000, false, true, true, {{0, 0}, {0, 0}}, {{100, 100}, {0, 0}},
              {{"mask1", Mask, 100, {wide}, 0, half}, {"F.Cu", Copper, 200, {first}, 0, {}},
               {"core", Fr4, 500, {wide}, 0, half}, {"B.Cu", Copper, 800, {second}, 0, {}},
               {"mask2", Mask, 900, {wide}, 0, half}}, {{3200, 4000}}};
    return {{"U2", "radio", "COB1", "R7", Package::BareDie, state, wide},
            {"strobe", 5, 10, {{530, 550}}}, {path}, true};
}

Trial comparison(const Experiment& e, Observable fault) {
    const Reading baseline{100, 0, e.target.state == State::Advertising ? 50 : 0, 0, 25000};
    Trial trial{e, baseline, baseline, baseline, true, true, 100, 5};
    auto& on = trial.light_on;
    on.temperature_mc = 25100;
    if (fault == Observable::LeakageCurrent) on.current_na += 20;
    if (fault == Observable::Reset) on.resets = 1;
    if (fault == Observable::LostAdvertising) on.packets = 0;
    if (fault == Observable::ClockGlitch) on.clock_glitches = 1;
    return trial;
}

void check_json(const Report& r) {
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(r.json()).parse(parsed, error));
    CHECK(r.json() == r.json());
}

TEST_CASE("Held-out assemblies reproduce each state fault and clear after a shadow", "[1034]") {
    // Freeze the two synthetic trial records before the audit. Keep the trip point
    // and response independent of the readings and the location of the openings.
    struct Sample {
        State state;
        Observable fault;
        Reading window_on, board_on, off, blocked;
    };
    const Sample samples[]{
        {State::Advertising, Observable::LostAdvertising,
         {120, 0, 0, 0, 25020}, {123, 0, 0, 0, 25015}, {118, 0, 52, 0, 25000}, {119, 0, 51, 0, 25010}},
        {State::DeepSleep, Observable::LeakageCurrent,
         {125, 0, 0, 0, 25100}, {113, 0, 0, 0, 25060}, {100, 0, 0, 0, 25000}, {102, 0, 0, 0, 25080}},
        {State::DirectTestMode, Observable::Reset,
         {400, 2, 0, 0, 25070}, {410, 1, 0, 0, 25090}, {400, 0, 0, 0, 25050}, {400, 0, 0, 0, 25005}},
        {State::DirectTestMode, Observable::ClockGlitch,
         {401, 0, 0, 1, 25020}, {400, 0, 0, 3, 25025}, {400, 0, 0, 0, 25015}, {400, 0, 0, 0, 25020}},
    };
    for (const auto& [state, fault, window_on, board_on, off, blocked_reading] : samples) {
        for (auto e : {window_unit(state), board_unit(state)}) {
            const auto c = calibration(e, fault);
            const auto& on = e.target.package == Package::Wlcsp ? window_on : board_on;
            const Trial trial{e, on, off, blocked_reading, true, true, 100, 5};
            const auto r = audit(e, c, trial);
            REQUIRE(r.verdict == Verdict::Predicted);
            CHECK(r.fault == fault);
            REQUIRE(r.geometry == e);
            CHECK(r.paths.front().dose_fj_cm2 == r.total.dose_fj_cm2);
            CHECK(r.charge_ac == r.total.dose_fj_cm2);
            CHECK(r.photocurrent_pa == r.total.irradiance_nw_cm2);
            check_json(r);
            CHECK(audit(e, c, trial).json() == r.json());
            CHECK(r.json().find("measured_slope_nm_per_um") != std::string::npos);
            auto control = trial;
            control.light_on = off;
            CHECK(audit(e, c, control).verdict == Verdict::GeometryOnly);
            control = trial;
            control.opaque_baffle = on;
            CHECK(audit(e, c, control).verdict == Verdict::GeometryOnly);
            auto& path = e.paths.front();
            if (path.through_board) {
                CHECK(r.json().find("Copper shadow pour") != std::string::npos);
                CHECK(r.charge_ac == Range{4000, 5000});
                path.planes[1].openings_nm.clear();
            } else {
                CHECK(r.json().find("Opaque baffle") != std::string::npos);
                CHECK(r.charge_ac == Range{8000, 12000});
                path.planes.push_back({"baffle", Aperture, 950, {}, 0, {}});
            }
            const auto blocked = audit(e, c);
            REQUIRE(blocked.verdict == Verdict::BelowThreshold);
            CHECK(blocked.charge_ac == Range{0, 0});
            CHECK_FALSE(blocked.fault);
            check_json(blocked);
        }
    }
}

TEST_CASE("A dark window passes both NIR bands and rejects visible light", "[1034]") {
    for (int nm : {550, 700, 850, 940, 1100}) {
        auto e = window_unit(State::DirectTestMode, nm);
        const auto c = calibration(e, Observable::Reset);
        const auto r = audit(e, c);
        if (nm == 550) {
            CHECK(r.verdict == Verdict::BelowThreshold);
            CHECK(r.total.irradiance_nw_cm2 == Range{0, 0});
        } else {
            CHECK(r.verdict == Verdict::Predicted);
            CHECK(r.json().find("NIR-blocking window") != std::string::npos);
            e.paths[0].planes[1].transfer = {{{380, 1100}, {0, 0}}};
            CHECK(audit(e, c).verdict == Verdict::BelowThreshold);
        }
    }
}

TEST_CASE("Move a copper opening and reverse the stack", "[1034]") {
    auto e = board_unit(State::DeepSleep);
    auto& path = e.paths[0];
    const auto c = calibration(e, Observable::LeakageCurrent);
    path.reverse = true;
    CHECK(audit(e, c).verdict == Verdict::BelowThreshold);
    std::swap(path.planes[1].openings_nm, path.planes[3].openings_nm);
    CHECK(audit(e, c).verdict == Verdict::Predicted);
    auto& stop = path.planes[3];
    stop.openings_nm[0].x = {21001, 25000};
    CHECK(audit(e, c).verdict == Verdict::BelowThreshold);
    stop.alignment_nm = 1001;
    const auto edge = audit(e, c);
    CHECK(edge.verdict == Verdict::Possible);
    CHECK(edge.charge_ac == Range{0, 5000});
    CHECK(edge.json() == audit(e, c).json());
    stop.alignment_nm = 0;
    stop.openings_nm.push_back({{19999, 20001}, {-5, 5}});
    CHECK(audit(e, c).verdict == Verdict::Predicted);
    // Each opening intersects the bundle. No single ray meets both.
    stop.openings_nm.resize(1);
    path.slope_nm_per_um.x = {80, 150};
    CHECK(audit(e, c).verdict == Verdict::BelowThreshold);
}

TEST_CASE("Sum spectral contributions and bounded reflected paths before the trip check", "[1034]") {
    auto e = window_unit(State::DirectTestMode);
    e.pulse.bands_nm = {{400, 500}, {850, 940}};
    e.paths[0].incident_nw_cm2 = {{3000, 4000}, {101, 201}};
    e.paths[0].id = "front\"\\port";
    auto c = calibration(e, Observable::Reset);
    c.response = {{{380, 699}, {0, 0}}, {{700, 1100}, {500000, 500000}}};
    c.trip_ac = 700;
    const auto direct = audit(e, c);
    CHECK(direct.total.irradiance_nw_cm2 == Range{25, 121});
    CHECK(direct.charge_ac == Range{120, 610});
    CHECK(direct.verdict == Verdict::BelowThreshold);
    for (auto kind : {Specular, Diffuse}) {
        Path bounce = e.paths[0];
        bounce.id = "bounce";
        bounce.planes.push_back({"reflector", kind, 950, {wide}, 0, half});
        e.paths.push_back(bounce);
        const auto r = audit(e, c);
        CHECK(r.verdict == Verdict::Possible);
        CHECK(r.charge_ac == Range{180, 920});
        check_json(r);
        e.paths.back().planes.back().transfer.clear();
        CHECK(audit(e, c).verdict == Verdict::Incomplete);
        e.paths.pop_back();
    }
}

TEST_CASE("Reject missing, invalid or mismatched evidence without a partial prediction", "[1034]") {
    auto e = window_unit(State::Advertising);
    auto c = calibration(e, Observable::LostAdvertising);
    auto& p = e.paths[0];
    SECTION("No spectrum") { e.pulse.bands_nm.clear(); c.pulse = e.pulse; }
    SECTION("Missing state") { e.target.state = c.target.state = State::Unknown; }
    SECTION("Missing package") { e.target.package = c.target.package = Package::Unknown; }
    SECTION("Missing package revision") { e.target.package_revision = c.target.package_revision = "unknown"; }
    SECTION("Unknown mixed case revision") { e.target.silicon_revision = c.target.silicon_revision = "UnKnown"; }
    SECTION("Invalid reference") { e.target.reference = c.target.reference = "U1\n"; }
    SECTION("Absent region geometry") { e.target.die_nm = c.target.die_nm = {}; }
    SECTION("End time overflow") { e.pulse.start_us = std::numeric_limits<std::int64_t>::max(); c.pulse = e.pulse; }
    SECTION("Missing silicon revision") { e.target.silicon_revision.clear(); c.target = e.target; }
    SECTION("Different revision") { c.target.silicon_revision = "S5"; }
    SECTION("Different state") { c.target.state = State::DirectTestMode; }
    SECTION("Different region") { c.target.region = "RF"; }
    SECTION("Different time") { ++c.pulse.start_us; }
    SECTION("Different width") { ++c.pulse.duration_us; }
    SECTION("No threshold") { c.trip_ac = 0; }
    SECTION("No calibration") { c.response.clear(); }
    SECTION("Unknown stray light") { e.all_paths_bounded = false; }
    SECTION("Unknown angle") { p.slope_nm_per_um.x = {2, 1}; }
    SECTION("No angle calibration") { c.measured_slope_nm_per_um = Calibration{}.measured_slope_nm_per_um; }
    SECTION("Part of the beam exceeds the measured angle") { p.slope_nm_per_um.x.lo = -2; }
    SECTION("Only the reflected path exceeds the measured angle") {
        Path bounce = p;
        bounce.id = "side";
        bounce.planes.push_back({"mirror", Specular, 960, {wide}, 0, half});
        bounce.slope_nm_per_um.y.hi = 2;
        e.paths.push_back(bounce);
    }
    SECTION("Unbounded path") { p.bounded = false; }
    SECTION("Unknown alignment") { p.planes[1].alignment_nm = -1; }
    SECTION("Unknown spectrum outside visible") { p.planes[1].transfer.resize(1); }
    SECTION("Gap") { p.planes[1].transfer.erase(p.planes[1].transfer.begin() + 1); }
    SECTION("Unphysical gain") { p.planes[1].transfer[1].ppm.hi = 1000001; }
    SECTION("Missing board layer") {
        e = board_unit(State::DeepSleep);
        c = calibration(e, Observable::Reset);
        e.paths[0].planes.erase(e.paths[0].planes.begin() + 2);
    }
    SECTION("Missing back mask") {
        e = board_unit(State::DeepSleep);
        c = calibration(e, Observable::Reset);
        e.paths[0].planes.pop_back();
    }
    SECTION("Unbounded secondary reflection") {
        Path bounce = p;
        bounce.id = "side";
        bounce.planes.push_back({"mirror", Specular, 960, {wide}, 0, half});
        bounce.bounded = false;
        e.paths.push_back(bounce);
    }
    SECTION("Duplicate path") { e.paths.push_back(p); }
    SECTION("Missing incident measurement") { p.incident_nw_cm2.clear(); }
    SECTION("Overflow") { p.incident_nw_cm2[0].hi = std::numeric_limits<std::int64_t>::max(); }
    const auto r = audit(e, c);
    CHECK(r.verdict == Verdict::Incomplete);
    CHECK_FALSE(r.reason.empty());
    CHECK_FALSE(r.fault);
    CHECK_FALSE(r.charge_ac);
    CHECK(r.paths.empty());
    check_json(r);
}

TEST_CASE("Trial disagreement or heat leaves only the exposure geometry", "[1034]") {
    auto e = window_unit(State::Advertising);
    auto c = calibration(e, Observable::LostAdvertising);
    auto t = comparison(e, c.observable);
    SECTION("Heat") { t.light_on.temperature_mc = 25101; }
    SECTION("No thermal control") { t.thermal_control = false; }
    SECTION("Missing temperature") { t.opaque_baffle.temperature_mc.reset(); }
    SECTION("Open trial") { t.blinded = false; }
    SECTION("Baffle fails") { t.opaque_baffle.packets = 0; }
    SECTION("Control fails") { t.light_off.packets = 0; }
    SECTION("Current absent") { t.light_on.current_na = -1; }
    SECTION("Reset persists behind a baffle") {
        c.observable = Observable::Reset;
        t = comparison(e, c.observable);
        t.opaque_baffle.resets = 1;
    }
    SECTION("Light has no effect") { t.light_on.packets = 50; }
    SECTION("The current change equals the noise limit") {
        e = board_unit(State::DeepSleep);
        c = calibration(e, Observable::LeakageCurrent);
        t = comparison(e, c.observable);
        t.light_on.current_na = t.light_off.current_na + t.current_noise_na;
    }
    SECTION("Wrong geometry") { t.experiment.paths[0].origin_nm.x.lo = -99; }
    SECTION("Below threshold") { c.trip_ac = 12001; }
    SECTION("Baffle does not restore sleep current") {
        e = board_unit(State::DeepSleep);
        c = calibration(e, Observable::LeakageCurrent);
        t = comparison(e, c.observable);
        t.opaque_baffle.current_na += 6;
    }
    const auto r = audit(e, c, t);
    CHECK(r.verdict == Verdict::GeometryOnly);
    CHECK(r.geometry == e);
    CHECK(r.total.dose_fj_cm2.hi > 0);
    CHECK_FALSE(r.fault);
    CHECK_FALSE(r.photocurrent_pa);
    CHECK_FALSE(r.charge_ac);
    CHECK(r.interventions.empty());
    CHECK(r.json().find("photocurrent") == std::string::npos);
    check_json(r);
}

} // namespace
