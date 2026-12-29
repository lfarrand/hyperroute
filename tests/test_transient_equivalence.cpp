// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_sim.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <future>
#include <limits>

namespace {
using namespace kr;
using Catch::Approx;

TransientRecord trace(std::vector<double> x, std::vector<double> y) {
    TransientRecord run;
    run.circuit = "buffer";
    run.models = "linear";
    run.port_map = "out";
    run.stimulus = "step";
    run.start_procedure = "dc_operating_point";
    run.initial_state = "equilibrium";
    run.engine = "reference";
    run.version = "1";
    run.solver = "direct";
    run.step_s = x[1]-x[0];
    run.start_s = x.front();
    run.stop_s = x.back();
    run.accepted_points = x.size();
    run.requested.insert("out");
    run.time_s = std::move(x);
    run.volts["out"] = std::move(y);
    return run;
}

TransientLimits limits() {
    return {{TransientDifference::step}, 0, 0, {{"out", 0, 4, 0, 0, 0, 4}}};
}

kr::detail::JsonValue parse(const TransientComparison& comparison) {
    kr::detail::JsonValue report;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(comparison.json).parse(report, error));
    CHECK(report.obj_val.at("verdict").str_val == comparison.verdict);
    CHECK(report.obj_val.at("first_mismatch").str_val == comparison.first_mismatch);
    return report;
}

TEST_CASE("Transient ramps agree across grids and constant offsets meet inclusive limits",
          "[spice_sim][item635]") {
    const auto a = trace({0, 2, 4}, {-2, 0, 2});
    auto b = trace({0, .5, 1, 3, 4}, {-2, -1.5, -1, 1, 2});
    auto check = limits();
    const auto exact = transient_equivalence_check(a, b, check);
    REQUIRE(exact.verdict == "pass");
    CHECK(exact.errors.at("out").peak_v == 0);
    CHECK(exact.errors.at("out").rms_v == 0);
    const auto window = parse(exact).obj_val.at("windows").arr_val.at(0);
    CHECK(window.obj_val.at("reference").obj_val.at("events").int_val == 1);
    CHECK(window.obj_val.at("candidate").obj_val.at("events").int_val == 1);

    for (auto& v : b.volts.at("out")) v += .25;
    check.rms_v = check.peak_v = check.windows[0].time_tolerance_s = .25;
    const auto offset = transient_equivalence_check(a, b, check);
    REQUIRE(offset.verdict == "pass");
    CHECK(offset.errors.at("out").rms_v == .25);
    CHECK(offset.errors.at("out").peak_v == .25);
    check.windows[0].time_tolerance_s = std::nextafter(.25, 0.);
    CHECK(transient_equivalence_check(a, b, check).first_mismatch.starts_with("event 1 time"));
    check.windows.clear();
    check.rms_v = std::nextafter(.25, 0.);
    CHECK(transient_equivalence_check(a, b, check).first_mismatch.starts_with("RMS"));
    check.rms_v = .25;
    check.peak_v = std::nextafter(.25, 0.);
    CHECK(transient_equivalence_check(a, b, check).first_mismatch.starts_with("peak"));
}

TEST_CASE("Transient comparison integrates interior pulses and refuses undersampled events",
          "[spice_sim][item635]") {
    const auto flat = trace({0, 4}, {-1, -1});
    const auto pulse = trace({0, 1, 1.5, 2, 4}, {-1, -1, 1, -1, -1});
    auto check = limits();
    check.peak_v = check.rms_v = 2;
    const auto comparison = transient_equivalence_check(flat, pulse, check);
    REQUIRE(comparison.verdict == "fail");
    CHECK(comparison.first_mismatch.starts_with("event count"));
    const auto& error = comparison.errors.at("out");
    CHECK(error.peak_v == 2);
    CHECK(error.peak_time_s == 1.5);
    CHECK(error.rms_v == Approx(std::sqrt(1./3)));
    auto& w = check.windows.front();
    w.dwell_s = .5;
    CHECK(transient_equivalence_check(flat, pulse, check).verdict == "fail");
    w.dwell_s = std::nextafter(.5, 1.);
    CHECK(transient_equivalence_check(flat, pulse, check).verdict == "pass");
    w.begin_s = 1;
    w.end_s = 2;
    w.max_gap_s = .5;
    const auto unresolved = transient_equivalence_check(flat, pulse, check);
    REQUIRE(unresolved.verdict == "inconclusive");
    const auto report = parse(unresolved).obj_val.at("windows").arr_val.at(0);
    CHECK(report.obj_val.at("reference").obj_val.at("gap_s").num_val == 4);
    CHECK(report.obj_val.at("candidate").obj_val.at("gap_s").num_val == .5);
    CHECK_FALSE(report.obj_val.at("candidate").obj_val.contains("events"));
    CHECK(transient_equivalence_check(pulse, pulse, check).verdict == "pass");
    CHECK(transient_equivalence_check(flat, flat, check).verdict == "inconclusive");
}

TEST_CASE("Transient threshold state and switching order take priority over voltage tolerance",
          "[spice_sim][item635]") {
    auto check = limits();
    check.peak_v = check.rms_v = .01;
    const auto a = trace({0, 2, 4}, {-.001, 0, .001});
    const auto b = trace({0, 2, 4}, {.001, 0, -.001});
    CHECK(transient_equivalence_check(a, b, check).first_mismatch.starts_with("event 1 direction"));
    const auto plateau = trace({0, 1, 3, 4}, {-.001, 0, 0, -.001});
    const auto low = trace({0, 4}, {-.001, -.001});
    check.windows[0].dwell_s = 2;
    CHECK(transient_equivalence_check(plateau, low, check).verdict == "fail");
    check.windows[0].dwell_s = 3;
    CHECK(transient_equivalence_check(plateau, low, check).verdict == "pass");
    CHECK(transient_equivalence_check(a, low, check).first_mismatch.starts_with("final threshold"));
    auto left = trace({0, 4}, {-.001, .003});
    auto right = trace({0, 4}, {-.003, .001});
    left.requested.insert("clk");
    right.requested.insert("clk");
    left.volts["clk"] = right.volts.at("out");
    right.volts["clk"] = left.volts.at("out");
    check.windows = {{"out", 0, 4, 0, 0, 3, 4}, {"clk", 0, 4, 0, 0, 3, 4}};
    const auto reversed = transient_equivalence_check(left, right, check);
    CHECK(reversed.first_mismatch.starts_with("event 1 order"));
    std::swap(check.windows[0], check.windows[1]);
    CHECK(transient_equivalence_check(left, right, check).json == reversed.json);
    left.volts["clk"] = left.volts.at("out");
    CHECK(transient_equivalence_check(left, right, check).first_mismatch.starts_with("event 2 order"));
}

TEST_CASE("Transient events use interpolated window boundaries and the first mismatched edge",
          "[spice_sim][item635]") {
    auto check = limits();
    check.rms_v = check.peak_v = 2;
    check.windows = {{"out", .5, 3.5, 0, 0, 0, 1}};
    const auto a = trace({0, 1, 2, 3, 4}, {-1, 1, -1, 1, -1});
    const auto b = trace({0, 1, 2, 3, 4}, {-1, 1, -1, .5, -1});
    const auto result = transient_equivalence_check(a, b, check);
    CHECK(result.first_mismatch.starts_with("event 2 time"));
    const auto w = parse(result).obj_val.at("windows").arr_val.at(0);
    CHECK(w.obj_val.at("reference").obj_val.at("events").int_val == 2);
    CHECK(w.obj_val.at("candidate").obj_val.at("events").int_val == 3);
    const auto high = trace({0, 1, 2, 3, 4}, {1, 1, 1, 1, 1});
    check.windows.front().dwell_s = 3;
    check.windows.front().begin_s = .25;
    CHECK(transient_equivalence_check(a, high, check).first_mismatch.starts_with("initial threshold"));
}

TEST_CASE("Transient comparison rejects different experiments and unapproved solver settings",
          "[spice_sim][item635]") {
    const auto a = trace({0, 4}, {-1, 1});
    auto check = limits();
    for (auto field : {&TransientRecord::circuit, &TransientRecord::models, &TransientRecord::port_map,
                       &TransientRecord::stimulus, &TransientRecord::initial_state, &TransientRecord::units,
                       &TransientRecord::engine, &TransientRecord::version, &TransientRecord::solver}) {
        auto b = a;
        b.*field += "-changed";
        CHECK(transient_equivalence_check(a, b, check).verdict == "different_experiment");
    }
    auto b = a;
    b.step_s = 1;
    check.permitted.clear();
    CHECK(transient_equivalence_check(a, b, check).first_mismatch == "step differs");
    b.engine = "alternate";
    b.solver = "iterative";
    b.version = "2";
    check.permitted = {TransientDifference::engine, TransientDifference::version,
                       TransientDifference::solver, TransientDifference::step};
    CHECK(transient_equivalence_check(a, b, check).verdict == "pass");
    b.start_procedure = "UIC";
    const auto start = transient_equivalence_check(a, b, check);
    CHECK(start.verdict == "different_experiment");
    CHECK(start.first_mismatch == "start procedure differs");
    parse(start);
    b = a;
    b.stop_s = b.time_s.back() = 3;
    CHECK(transient_equivalence_check(a, b, check).first_mismatch == "analysis interval differs");
    b = a;
    b.requested.insert("other");
    b.volts["other"] = {0, 0};
    CHECK(transient_equivalence_check(a, b, check).first_mismatch == "probe set differs");
}

TEST_CASE("Transient comparison refuses missing data nonfinite samples and invalid windows",
          "[spice_sim][item635]") {
    const auto a = trace({0, 1, 2, 4}, {0, 1, 2, 4});
    auto check = limits();
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto bad = [&](auto edit) {
        auto b = a;
        edit(b);
        const auto report = transient_equivalence_check(a, b, check);
        CHECK(report.verdict == "invalid");
        parse(report);
    };
    bad([](auto& b) { b.volts.clear(); });
    bad([](auto& b) { b.volts.at("out").pop_back(); });
    bad([](auto& b) { b.time_s.back() = 3; });
    bad([](auto& b) { b.time_s.front() = .1; });
    bad([](auto& b) { b.time_s[1] = 2; });
    bad([](auto& b) { b.time_s[1] = 3; });
    bad([&](auto& b) { b.time_s[2] = nan; });
    bad([&](auto& b) { b.volts.at("out")[0] = nan; });
    bad([](auto& b) { b.volts.at("out")[2] = std::numeric_limits<double>::infinity(); });
    bad([](auto& b) { b.models.clear(); });
    bad([](auto& b) { b.step_s = 0; });
    for (auto field : {&TransientWindow::begin_s, &TransientWindow::end_s, &TransientWindow::threshold_v,
                       &TransientWindow::time_tolerance_s, &TransientWindow::max_gap_s, &TransientWindow::dwell_s}) {
        auto invalid = check;
        invalid.windows.front().*field = nan;
        CHECK(transient_equivalence_check(a, a, invalid).verdict == "invalid");
    }
    check.rms_v = -1;
    CHECK(transient_equivalence_check(a, a, check).verdict == "invalid");
}

TEST_CASE("Full transient records exclude plot reduction and compare by probe identity",
          "[spice_sim][item635]") {
    const std::string input = "V1 out 0 pulse(-2 2 0 4 1 1 8)\nV2 ref 0 1\n";
    const auto deck = input + ".tran .25 4\n.probe out ref";
    SpiceOptions options;
    options.max_points = 6;
    const auto plot = simulate_spice(deck, options);
    const auto a = simulate_transient_record(deck, options);
    const auto b = simulate_transient_record(input + ".tran 1 4\n.probe ref out");
    REQUIRE(a.time_s.size() == 17);
    REQUIRE(b.time_s.size() == 5);
    REQUIRE(plot.axis.size() <= options.max_points);
    CHECK(plot.axis.front() == a.start_s);
    CHECK(plot.axis.back() == a.stop_s);
    auto reduced = a;
    reduced.time_s = plot.axis;
    for (const auto& probe : plot.probes) {
        auto& y = reduced.volts.at(probe.node);
        y.clear();
        for (auto sample : probe.samples) y.push_back(sample.real());
    }
    const auto check = limits();
    CHECK(transient_equivalence_check(reduced, reduced, check).verdict == "invalid");
    const auto exact = transient_equivalence_check(a, b, check);
    REQUIRE(exact.verdict == "pass");
    CHECK(exact.errors.size() == 2);
    const auto reordered = simulate_transient_record(input + ".tran .25 4\n.probe ref out");
    CHECK(transient_equivalence_check(reordered, b, check).json == exact.json);
    std::vector<std::future<std::string>> reports;
    for (int i = 0; i < 4; ++i)
        reports.push_back(std::async(std::launch::async, [&] {
            return transient_equivalence_check(a, b, check).json;
        }));
    for (auto& report : reports) CHECK(report.get() == exact.json);
    const auto changed = simulate_transient_record(input + "R1 out 0 1k\n.tran .25 4\n.probe out ref");
    CHECK(transient_equivalence_check(a, changed, check).first_mismatch == "circuit differs");
    const auto drive = simulate_transient_record("V1 out 0 0\nV2 ref 0 1\n.tran .25 4\n.probe out ref");
    CHECK(transient_equivalence_check(a, drive, check).first_mismatch == "stimulus differs");
    CHECK_THROWS(simulate_transient_record(input + ".op\n.probe out"));
    options.tune = "R1,E12,1,2,ripple,out,1";
    CHECK_THROWS(simulate_transient_record(deck, options));
}

TEST_CASE("Transient records pin the schematic ports and extracted circuit even at zero drive",
          "[spice_sim][item635]") {
    ExtractedSchematicNetlist schematic;
    schematic.root_sha256 = std::string(64, 'a');
    auto& load = schematic.components.emplace_back();
    load.reference = "R1";
    load.value = "1k";
    load.pins = {{"1", "", "", "out"}, {"2", "", "", "0"}};
    auto& connector = schematic.components.emplace_back();
    connector.reference = "J1";
    connector.pins = {{"1", "", "", "out"}};
    SpiceOptions options;
    options.schematic = &schematic;
    options.sheet_hashes = {std::string(64, 'b')};
    options.pex = ".subckt line j1.1 r1.1\nR1 j1.1 r1.1 2\n.ends";
    const auto deck = "V1 j1.1 0 0\n.tran 1 4\n.probe r1.1";
    const auto a = simulate_transient_record(deck, options);
    const auto compare = [&] {
        const auto b = simulate_transient_record(deck, options);
        REQUIRE(a.volts == b.volts);
        return transient_equivalence_check(a, b, {}).first_mismatch;
    };
    CHECK(compare().empty());
    schematic.components.front().pins.back().net_name = "gnd";
    CHECK(compare() == "port map differs");
    schematic.components.front().pins.back().net_name = "0";
    options.pex = ".subckt line j1.1 r1.1\nR1 j1.1 r1.1 3\n.ends";
    CHECK(compare() == "circuit differs");
}

TEST_CASE("Transient comparison checks the local reference engine when enabled", "[spice_sim][item635]") {
#ifdef _WIN32
    std::size_t size = 0;
    if (getenv_s(&size, nullptr, 0, "KR_TEST_NGSPICE") != 0 || size <= 1) return;
#else
    if (!std::getenv("KR_TEST_NGSPICE")) return;
#endif
    const auto deck = "V1 out 0 pulse(0 2 1 2 1 1 8)\nR1 out 0 1k\n.tran .25 4\n.probe out";
    const auto a = simulate_transient_record(deck);
    SpiceOptions options;
    options.engine = "ngspice";
    const auto b = simulate_transient_record(deck, options);
    auto check = limits();
    check.windows[0].threshold_v = 1;
    check.windows[0].time_tolerance_s = 1e-10;
    check.peak_v = check.rms_v = 1e-10;
    CHECK(transient_equivalence_check(a, b, check).verdict == "different_experiment");
    check.permitted = {TransientDifference::engine, TransientDifference::version, TransientDifference::solver};
    const auto result = transient_equivalence_check(a, b, check);
    INFO(result.json);
    CHECK(result.verdict == "pass");
}
}  // namespace
