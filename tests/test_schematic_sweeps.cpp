// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/board_input.hpp"
#include "kr/schematic_sweeps.hpp"
#include "kr/schematic_writer.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using Catch::Approx;

kr::SweepSource filter() {
    kr::SchematicProjectSpec spec;
    auto& sheet = spec.root_sheet;
    auto add = [&](std::string ref, std::string value, double x, std::string top, std::string bottom) {
        kr::SchematicSymbol symbol;
        symbol.lib_id = "Device:R";
        symbol.reference = ref;
        symbol.value = value;
        symbol.x_mm = x;
        symbol.y_mm = 50;
        sheet.symbols.push_back(symbol);
        kr::SchematicGlobalLabel label;
        label.x_mm = x;
        label.y_mm = 46.19;
        label.text = top;
        sheet.global_labels.push_back(label);
        label.y_mm = 53.81;
        label.text = bottom;
        sheet.global_labels.push_back(label);
    };
    add("R1", "1k", 10, "IN", "OUT");
    add("C1", "100n", 20, "OUT", "GND");
    const auto file = kr::generate_schematic_project(spec).at(0);
    return {file.relative_path, {{file.relative_path, file.content}},
            "Vin IN 0 dc 0 ac 1 pulse(0 1 10u 1u 1u 80u 200u)"};
}

kr::SchematicSweep sweep(const kr::SweepSource& source) {
    kr::SweepTab ac{"Gain, \"A\" & <B>", ".ac dec 80 1 1meg", {{"R1", "2", 0.5}}, 1, 1000};
    ac.plot_points = 12;
    kr::SweepTab time{"Pulse", ".tran 1u 1m", {{"OUT", "", 2}, {"IN", "", 0.5}}, 0, 20e-6};
    time.plot_points = 10;
    time.fundamental_hz = 5000;
    time.harmonics = 3;
    return kr::bind_schematic_sweep(source, "R1", {500, 1000, 2000.125}, {ac, time});
}
}  // namespace

TEST_CASE("Schematic sweeps preserve the source and reproduce each RC cutoff", "[schematic_sweeps]") {
    const auto source = filter();
    const auto before = source;
    const auto spec = sweep(source);
    const auto json = kr::schematic_sweep_json(spec);
    const auto saved = kr::parse_schematic_sweep(json);
    CHECK(saved == spec);
    CHECK(kr::schematic_sweep_json(saved) == json);
    CHECK(saved.model_sha256 == kr::input_sha256(source.model));
    const auto result = kr::run_schematic_sweep(source, spec);
    CHECK_FALSE(result.stale(source));
    REQUIRE(result.trials.size() == 3);
    for (const auto& trial : result.trials) {
        INFO(trial.error);
        REQUIRE(trial.error.empty());
        REQUIRE(trial.tabs.size() == 2);
        const auto& ac = trial.tabs.at(0).at(0);
        CHECK(ac.net == "OUT");
        const double fc = 1 / (2 * std::numbers::pi * trial.value * 100e-9);
        REQUIRE(ac.cutoff_hz);
        CHECK(*ac.cutoff_hz == Approx(fc).epsilon(0.005));
        REQUIRE(ac.crossing);
        CHECK(*ac.crossing == Approx(std::sqrt(3.) * fc).epsilon(0.005));
        CHECK(ac.dx == 999);
        CHECK(ac.dy == Approx(1 / std::hypot(1., 1000 / fc) - 1 / std::hypot(1., 1 / fc)));
        CHECK(ac.slope == Approx(ac.dy / 999));
        CHECK(ac.plot_x.size() <= 12);
        CHECK(ac.x.size() > ac.plot_x.size());
        const auto& pulse = trial.tabs.at(1).at(0);
        CHECK_FALSE(pulse.crossing);
        CHECK(pulse.threshold_status() == "not_reached");
        CHECK(pulse.spectrum.size() == 3);
        CHECK(pulse.dx == 20e-6);
        CHECK(pulse.dy > 0);
        CHECK(pulse.plot_v.size() <= 10);
        CHECK(*std::max_element(pulse.plot_v.begin(), pulse.plot_v.end()) ==
              *std::max_element(pulse.volts.begin(), pulse.volts.end()));
        const auto& input = trial.tabs.at(1).at(1);
        REQUIRE(input.crossing);
        CHECK(*input.crossing == Approx(10.5e-6));
        CHECK(input.threshold_status() == "reached");
    }
    const auto reload = kr::run_schematic_sweep(source, saved);
    CHECK(reload == result);
    CHECK(source.sheets == before.sheets);
    CHECK(source.model == before.model);
    const auto circuit = kr::extract_schematic_netlist_memory(source.root, source.sheets);
    CHECK(std::any_of(circuit.components.begin(), circuit.components.end(),
                      [](const auto& c) { return c.reference == "R1" && c.value == "1k"; }));

    const auto csv = kr::schematic_sweep_csv(source, result);
    CHECK(csv == kr::schematic_sweep_csv(source, reload));
    CHECK(csv.starts_with("tab,component,value_SI,net,x_unit,x,voltage_V"));
    CHECK(csv.find("\"Gain, \"\"A\"\" & <B>\",\"R1\",500,OUT,Hz,1,") != std::string::npos);
    CHECK(csv.find("OUT,s,0,0,2,not_reached,,") != std::string::npos);
    const auto svg = kr::schematic_sweep_svg(source, result, 0);
    CHECK(svg == kr::schematic_sweep_svg(source, reload, 0));
    CHECK(svg.find("&amp; &lt;B&gt;") != std::string::npos);
    CHECK(svg.find("Hz (log)") != std::string::npos);
    CHECK(svg.find("R1 = 2000.125 SI, OUT") != std::string::npos);
    CHECK(svg.find("<polyline") != svg.rfind("<polyline"));
    CHECK(svg.ends_with("</svg>"));
    CHECK(kr::schematic_sweep_svg(source, result, 1).find("not_reached") != std::string::npos);
}

TEST_CASE("A failed trial discards all traces and leaves the next trial independent", "[schematic_sweeps]") {
    const auto source = filter();
    const auto bytes = source.sheets;
    auto spec = sweep(source);
    spec.values = {500, -1, 2000};
    auto result = kr::run_schematic_sweep(source, spec);
    REQUIRE(result.trials.size() == 3);
    REQUIRE(result.trials[0].error.empty());
    CHECK_FALSE(result.trials[1].error.empty());
    CHECK(result.trials[1].tabs.empty());
    REQUIRE(result.trials[2].error.empty());
    CHECK(result.trials[0].tabs != result.trials[2].tabs);
    CHECK(kr::schematic_sweep_csv(source, result).find("\"R1\",-1,") == std::string::npos);
    CHECK(kr::schematic_sweep_svg(source, result, 1).find("R1 = -1 ") == std::string::npos);
    spec.tabs[1].probes[0].name = "MISSING";
    result = kr::run_schematic_sweep(source, spec);
    for (const auto& trial : result.trials) {
        CHECK_FALSE(trial.error.empty());
        CHECK(trial.tabs.empty());
    }
    CHECK_THROWS(kr::schematic_sweep_svg(source, result, 0));
    CHECK(source.sheets == bytes);
}

TEST_CASE("A change to the model or any sheet invalidates the sweep", "[schematic_sweeps]") {
    auto source = filter();
    const auto spec = sweep(source);
    const auto result = kr::run_schematic_sweep(source, spec);
    SECTION("root sheet") { source.sheets.at(source.root) += "\n"; }
    SECTION("child sheet") { source.sheets["child.kicad_sch"] = "new"; }
    SECTION("model") { source.model += "\n* changed"; }
    CHECK(result.stale(source));
    CHECK_THROWS(kr::schematic_sweep_csv(source, result));
    CHECK_THROWS(kr::schematic_sweep_svg(source, result, 0));
    const auto stale = kr::run_schematic_sweep(source, spec);
    CHECK(stale.stale(source));
    CHECK(stale.trials.empty());
}

TEST_CASE("The Fourier components give the frequency, peak voltage and phase", "[schematic_sweeps]") {
    std::vector<double> t, v;
    for (int i = 0; i < 128; ++i) {
        const double a = 2 * std::numbers::pi * i / 32;
        t.push_back(i / 32000.);
        v.push_back(4 + 2.5 * std::sin(a) + 0.75 * std::cos(2 * a + 0.25));
    }
    const auto spectrum = kr::sweep_fourier(t, v, 1000, 3);
    REQUIRE(spectrum.size() == 3);
    CHECK(spectrum[0].hz == 1000);
    CHECK(spectrum[0].magnitude_v == Approx(2.5).margin(1e-12));
    CHECK(spectrum[0].phase_rad == Approx(-std::numbers::pi / 2).margin(1e-12));
    CHECK(spectrum[1].hz == 2000);
    CHECK(spectrum[1].magnitude_v == Approx(0.75).margin(1e-12));
    CHECK(spectrum[1].phase_rad == Approx(0.25).margin(1e-12));
    CHECK(spectrum[2].magnitude_v < 1e-12);
    const auto bins = kr::sweep_fourier(t, v, 250, 12);
    const auto peak = std::max_element(bins.begin(), bins.end(), [](const auto& a, const auto& b) {
        return a.magnitude_v < b.magnitude_v;
    });
    CHECK(peak->hz == 1000);
    CHECK_THROWS(kr::sweep_fourier(t, v, 1000, 16));
    CHECK_THROWS(kr::sweep_fourier(t, v, 1111, 3));
    t.push_back(0.004);
    v.push_back(v.front());
    CHECK(kr::sweep_fourier(t, v, 1000, 3) == spectrum);
    t[2] += 1e-6;
    CHECK_THROWS(kr::sweep_fourier(t, v, 1000, 3));
}

TEST_CASE("The sidecar rejects invalid settings before the first trial", "[schematic_sweeps]") {
    auto spec = sweep(filter());
    SECTION("too many trials") { spec.values.resize(65); }
    SECTION("empty list") { spec.values.clear(); }
    SECTION("invalid value") { spec.values[0] = std::numeric_limits<double>::infinity(); }
    SECTION("equal cursors") { spec.tabs[0].x1 = spec.tabs[0].x2; }
    SECTION("control character") { spec.tabs[0].label = "\n"; }
    SECTION("invalid digest") { spec.model_sha256[1] = 'x'; }
    SECTION("no probes") { spec.tabs[1].probes.clear(); }
    SECTION("no room for peaks") { spec.tabs[1].plot_points = 2; }
    SECTION("invalid JSON") {
        CHECK_THROWS(kr::parse_schematic_sweep("{"));
        CHECK_THROWS(kr::parse_schematic_sweep("{}"));
        CHECK_THROWS(kr::parse_schematic_sweep(R"({"version":2})"));
        CHECK_THROWS(kr::parse_schematic_sweep(R"({"version":1,"version":1})"));
        return;
    }
    CHECK_THROWS_AS(kr::schematic_sweep_json(spec), std::invalid_argument);
}

TEST_CASE("A pin and its net share the samples and keep separate thresholds", "[schematic_sweeps]") {
    const auto source = filter();
    auto spec = sweep(source);
    spec.reference = "C1";
    spec.values = {1e-7};
    spec.tabs.resize(1);
    auto& tab = spec.tabs.front();
    tab.analysis = ".ac lin 101 1 10001";
    tab.plot_points = 101;
    tab.probes.push_back({"OUT", "", 2});
    const auto result = kr::run_schematic_sweep(source, spec);
    REQUIRE(result.trials.at(0).error.empty());
    const auto& traces = result.trials.at(0).tabs.at(0);
    REQUIRE(traces.size() == 2);
    CHECK(traces[0].volts == traces[1].volts);
    CHECK(traces[0].plot_x == traces[0].x);
    CHECK(traces[0].crossing);
    CHECK_FALSE(traces[1].crossing);
    tab.x2 = 20000;
    const auto failed = kr::run_schematic_sweep(source, spec);
    CHECK_FALSE(failed.trials.at(0).error.empty());
    CHECK(failed.trials.at(0).tabs.empty());
}

TEST_CASE("One preparation per tab supplies every full trace and reduced plot", "[schematic_sweeps][item639]") {
    const auto source = filter();
    auto spec = sweep(source);
    spec.values = {500, -1, 2000, 500};
    const auto serial = kr::run_schematic_sweep(source, spec);
    REQUIRE(serial.preparations.size() == 2);
    for (const auto& counts : serial.preparations) {
        CHECK(counts.preparations == 1);
        CHECK(counts.plans == 1);
        CHECK(counts.solves == 3);
        CHECK(counts.arena_bytes > 0);
        CHECK(counts.stamp_bytes > 0);
    }
    REQUIRE(serial.trials.size() == 4);
    CHECK(serial.trials.front() == serial.trials.back());
    CHECK(serial.trials[1].error == "Invalid SPICE element: r1");
    for (std::size_t threads : {4u, 8u}) {
        const auto parallel = kr::run_schematic_sweep(source, spec, threads);
        REQUIRE(parallel == serial);
        CHECK(kr::schematic_sweep_csv(source, parallel) == kr::schematic_sweep_csv(source, serial));
        for (std::size_t i = 0; i < spec.tabs.size(); ++i)
            CHECK(kr::schematic_sweep_svg(source, parallel, i) == kr::schematic_sweep_svg(source, serial, i));
    }
    auto netlist = kr::extract_schematic_netlist_memory(source.root, source.sheets);
    for (auto& part : netlist.components)
        if (part.reference == "R1") part.value = "500";
    kr::SpiceOptions opts;
    opts.schematic = &netlist;
    for (std::size_t i = 0; i < spec.tabs.size(); ++i) {
        const auto& tab = spec.tabs[i];
        const auto deck = source.model+"\n"+tab.analysis+"\n.probe OUT"+(i ? " IN" : "");
        opts.max_points = tab.plot_points;
        const auto fresh = kr::simulate_spice(deck, opts);
        const auto& traces = serial.trials.front().tabs.at(i);
        for (std::size_t j = 0; j < traces.size(); ++j) {
            REQUIRE(traces[j].plot_x == fresh.axis);
            for (std::size_t k = 0; k < fresh.axis.size(); ++k) {
                const auto v = fresh.probes[j].samples[k];
                REQUIRE(traces[j].plot_v[k] == (i ? v.real() : std::abs(v)));
            }
        }
    }
}
