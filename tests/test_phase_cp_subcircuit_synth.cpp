// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_subcircuit_synth.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <string_view>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr::ai_subcircuit_synth;

template<class T> Cited<T> cited(T value) {
    return {value, {"fixture.pdf", 3, {12, 20, 220, 70}, "Synthetic qualification table", {}}};
}

Family family(std::string package, double voltage, double low, double high) {
    return {cited(package), cited(voltage), cited(low), cited(high)};
}

Datasheet sheet(Topology topology) {
    Datasheet d;
    d.topology = cited(topology);
    d.part = cited(std::string("U-823"));
    d.footprint = cited(std::string("Package_TO_SOT_SMD:SOT-23-5"));
    auto pins = [&](std::initializer_list<std::string> names) {
        for (const auto& name : names)
            d.pinout.push_back(cited(Pin{std::to_string(d.pinout.size() + 1), name}));
    };
    d.vin_min = cited(2.5);
    d.vin_max = cited(30.);
    d.vin_abs_max = cited(36.);
    d.vout_abs_max = cited(12.);
    d.resistor = family("Resistor_SMD:R_0603_1608Metric", 50, 1, 1e7);
    d.resistor_w = cited(0.1);
    d.ceramic.family = family("Capacitor_SMD:C_1206_3216Metric", 50, 1e-13, 1e-3);
    d.ceramic.kind = cited(Dielectric::Stable);
    d.ceramic.temperature_loss = cited(0.005);
    d.ceramic.ripple_rms_a = cited(2.);
    d.ceramic.esr_ohm = cited(0.01);
    if (topology == Topology::SallenKeyLowPass) {
        d.ceramic.kind = cited(Dielectric::ClassII);
        d.ceramic.bias_loss = cited(0.03);
        d.ceramic.loss_per_decade = cited(0.005);
        pins({"VIN", "GND", "IN+", "IN-", "OUT"});
        d.gbw_hz = cited(1e6);
        d.iout_max = cited(0.01);
        d.iout_abs_max = cited(0.02);
        return d;
    }
    d.iout_max = cited(4.);
    d.iout_abs_max = cited(6.);
    d.v_fb = cited(1.);
    d.theta_ja = cited(40.);
    d.tj_max = cited(125.);
    d.power_gm_s = cited(3.);
    d.error_gm_s = cited(0.001);
    d.current_pole_hz = cited(200000.);
    d.output = d.ceramic;
    d.output.kind = cited(Dielectric::ClassII);
    d.output.bias_loss = cited(0.25);
    d.output.temperature_loss = cited(0.1);
    d.output.loss_per_decade = cited(0.04);
    if (topology == Topology::Ldo) {
        pins({"VIN", "GND", "FB", "OUT"});
        d.output.kind = cited(Dielectric::Aluminium);
        d.output.family.footprint = cited(std::string("Capacitor_SMD:CP_Elec_6.3x5.8"));
        d.output.end_loss = cited(0.2);
        d.output.esr_ohm = cited(0.04);
        d.output.esr_multiplier = cited(2.5);
        d.output.life_years = cited(12.);
        d.esr_min = cited(0.005);
        d.esr_max = cited(0.2);
        d.dropout_v = cited(0.2);
        d.internal_compensation = cited(true);
        d.rc_ohm = cited(2200.);
        d.cc_f = cited(47e-9);
        d.chf_f = cited(1e-9);
    } else {
        pins({"VIN", "GND", "FB", "SW", "COMP"});
        d.internal_compensation = cited(false);
        d.buck_loss_w = cited(0.8);
        d.f_sw = cited(500000.);
        d.inductor = family("Inductor_SMD:L_1210_3225Metric", 50, 1e-7, 1e-3);
        d.isat_a = cited(6.);
        d.irms_a = cited(5.);
        if (topology == Topology::Buck) {
            d.diode_part = cited(std::string("D-823"));
            d.diode_forward_a = cited(5.);
            d.diode_drop_v = cited(0.4);
            d.diode_reverse_v = cited(40.);
            d.diode_footprint = cited(std::string("Diode_SMD:D_SMA"));
        }
    }
    return d;
}

Target target(Topology topology) {
    Target t;
    t.topology = topology;
    t.vin = 24;
    t.vout = 5;
    t.iout = 3;
    t.step_a = 1;
    t.ripple_mv = 25;
    t.droop_mv = 150;
    t.overshoot_mv = 150;
    t.steady_error_mv = 45;
    if (topology == Topology::Ldo) {
        t.vin = 5;
        t.vout = 3.3;
        t.iout = 0.5;
        t.step_a = 0.2;
    }
    if (topology == Topology::SallenKeyLowPass) {
        t.vin = 5;
        t.cutoff_hz = 1000;
        t.gain = 1;
        t.q = std::sqrt(0.5);
        t.step_v = 1;
    }
    return t;
}

constexpr auto sync_buck = Topology::SynchronousBuck;
constexpr auto ldo = Topology::Ldo;
constexpr auto lowpass = Topology::SallenKeyLowPass;

Simulation good(const Run&) {
    Metrics m;
    m.crossover_hz = 20000;
    m.phase_margin_deg = 60;
    m.gain_margin_db = 12;
    m.peak_a = 0.001;
    m.rms_a = 0.0005;
    m.cutoff_hz = 1000;
    m.gain = 1;
    m.q = std::sqrt(0.5);
    return {m, {}};
}

void refusal(const Result& result, std::string_view expected) {
    REQUIRE(result.status == Status::Refused);
    CHECK(result.schematic.empty());
    CHECK(result.cluster.empty());
    CHECK(result.bom.empty());
    REQUIRE_FALSE(result.reasons.empty());
    INFO(result.reasons.front());
    CHECK(std::ranges::any_of(result.reasons,
                              [&](const auto& s) { return s.find(expected) != std::string::npos; }));
}

void preflight(Datasheet d, Target t, std::string_view expected) {
    Options o;
    o.execute = good;
    auto result = synthesize(d, t, o);
    refusal(result, expected);
    CHECK(result.history.empty());
}

TEST_CASE("Missing and malformed evidence cannot reach SPICE", "[subcircuit]") {
    auto t = target(sync_buck);
    auto d = sheet(sync_buck);
    d.v_fb = {};
    preflight(d, t, "missing V_FB");
    d = sheet(sync_buck);
    d.f_sw = {};
    preflight(d, t, "missing f_SW");
    d = sheet(sync_buck);
    d.pinout.front().source = {};
    preflight(d, t, "pin VIN citation: pdf_path");
    d.pinout.erase(d.pinout.begin());
    preflight(d, t, "missing pin VIN");
    d = sheet(sync_buck);
    d.pinout.back().value->number = "1";
    preflight(d, t, "duplicate pin");
    d = sheet(sync_buck);
    d.vin_abs_max.source.page_number = 0;
    preflight(d, t, "page_number");
    d.vin_abs_max.source.page_number = 1;
    d.vin_abs_max.source.bbox_pt[2] = 10;
    preflight(d, t, "bbox_pt");
    d.vin_abs_max.source.bbox_pt[2] = 210;
    d.vin_abs_max.source.excerpt = " ";
    preflight(d, t, "excerpt");
    d.vin_abs_max.source.excerpt = "36 V";
    d.vin_abs_max.source.sha256 = "00";
    preflight(d, t, "sha256");
    d = sheet(sync_buck);
    d.output.loss_per_decade.source.page_number = 0;
    preflight(d, t, "Cout.loss_per_decade");
    d = sheet(sync_buck);
    d.dropout_v = cited(1.);
    d.dropout_v.source = {};
    preflight(d, t, "dropout citation");
}

TEST_CASE("Electrical contradictions and thermal limits refuse without any artifacts", "[subcircuit]") {
    auto t = target(sync_buck);
    auto d = sheet(sync_buck);
    preflight(d, target(ldo), "topology");
    t.vin = 37;
    preflight(d, t, "V_IN_abs_max");
    t.vin = 31;
    preflight(d, t, "V_IN_max");
    t.vin = 2;
    preflight(d, t, "V_IN_min");
    t.vin = 5;
    preflight(d, t, "V_OUT");
    t = target(sync_buck);
    t.iout = 4.1;
    preflight(d, t, "I_OUT_max");
    t = target(sync_buck);
    t.ripple_mv = std::numeric_limits<double>::quiet_NaN();
    preflight(d, t, "invalid target");
    t = target(sync_buck);
    d.isat_a = cited(3.);
    preflight(d, t, "Isat");
    d = sheet(sync_buck);
    d.ceramic.ripple_rms_a = cited(0.1);
    preflight(d, t, "Cin RMS");
    d = sheet(sync_buck);
    d.irms_a = cited(3.);
    preflight(d, t, "Irms");
    d = sheet(sync_buck);
    d.ceramic.family.voltage_v = cited(16.);
    preflight(d, t, "ceramic voltage");
    d = sheet(sync_buck);
    d.output.family.maximum = cited(1e-6);
    preflight(d, t, "outside cited family");
    d = sheet(Topology::Buck);
    d.diode_reverse_v = cited(12.);
    preflight(d, target(Topology::Buck), "diode reverse");
    t = target(ldo);
    d = sheet(ldo);
    t.vin = 3.4;
    preflight(d, t, "dropout");
    t.vin = 12;
    preflight(d, t, "T_j_max");
    t = target(ldo);
    t.years = 15;
    preflight(d, t, "life_years");
    d = sheet(lowpass);
    d.gbw_hz = cited(19999.);
    preflight(d, target(lowpass), "GBW");
}

TEST_CASE("Only complete, consistent telemetry for both corners can unlock output", "[subcircuit]") {
    auto t = target(sync_buck);
    t.attempts = 2;
    auto d = sheet(sync_buck);
    Options o;
    o.execute = [](const Run& r) {
        auto sim = good(r);
        if (r.corner == Corner::YearN) sim.measured->phase_margin_deg = 22;
        return sim;
    };
    auto result = synthesize(d, t, o);
    refusal(result, "Year-N: phase margin deg 22");
    REQUIRE(result.history.size() == 4);
    CHECK(result.history[0].violations.empty());
    CHECK(result.history[1].effective_f < result.history[0].effective_f);
    CHECK(result.history[2].effective_f == 2 * result.history[0].effective_f);
    CHECK(result.history.back().simulation.measured->phase_margin_deg == 22);
    o.execute = [](const Run& r) {
        auto sim = good(r);
        sim.measured->ripple_mv = std::numeric_limits<double>::quiet_NaN();
        return sim;
    };
    refusal(synthesize(d, t, o), "ripple");
    o.execute = [](const Run&) { return Simulation{}; };
    refusal(synthesize(d, t, o), "no measurements");
    o.execute = [](const Run&) -> Simulation { throw std::runtime_error("solver timeout"); };
    refusal(synthesize(d, t, o), "solver timeout");
    o.execute = [](const Run& r) {
        auto s = good(r);
        s.failure = "no convergence";
        return s;
    };
    refusal(synthesize(d, t, o), "no convergence");
    o.execute = [](const Run& r) {
        auto s = good(r);
        s.measured->gain_margin_db = 0;
        s.measured->overshoot_mv = 200;
        s.measured->crossover_hz = 0;
        s.measured->peak_a = 7;
        return s;
    };
    auto bad = synthesize(d, t, o);
    refusal(bad, "gain margin");
    refusal(bad, "overshoot");
    refusal(bad, "invalid crossover");
    refusal(bad, "Isat");
    o.execute = [](const Run& r) {
        auto s = good(r);
        s.measured->cutoff_hz = 500;
        s.measured->peaking_db = 1.5;
        s.measured->q = 2;
        return s;
    };
    bad = synthesize(sheet(lowpass), target(lowpass), o);
    refusal(bad, "cutoff");
    refusal(bad, "peaking");
    refusal(bad, "Q relative");
    t = target(ldo);
    d = sheet(ldo);
    d.esr_max = cited(0.06);
    t.attempts = 1;
    o.execute = good;
    refusal(synthesize(d, t, o), "Year-N: ESR");
    t.attempts = 2;
    auto fixed = synthesize(d, t, o);
    REQUIRE(fixed.status == Status::Verified);
    REQUIRE(fixed.history.size() == 4);
    CHECK(fixed.history.back().esr_ohm == 0.05);
    CHECK(fixed.design.junction_c == 59.);
    d.esr_min = cited(0.05);
    refusal(synthesize(d, t, o), "Day-1: ESR");
}

void inspect(const Result& result) {
    if (!result.reasons.empty()) FAIL(result.reasons.front());
    REQUIRE(result.status == Status::Verified);
    REQUIRE_FALSE(result.bom.empty());
    REQUIRE(result.cluster.size() == result.bom.size());
    const auto& sch = result.schematic;
    REQUIRE(sch.starts_with("(kicad_sch (version 20250901)"));
    CHECK(sch.find("(hierarchical_label \"VOUT\"") != sch.npos);
    CHECK(sch.find("(lib_symbols") != sch.npos);
    int depth = 0;
    bool quoted = false, escape = false;
    for (char c : sch) {
        if (escape)
            escape = false;
        else if (quoted && c == '\\')
            escape = true;
        else if (c == '"')
            quoted = !quoted;
        else if (!quoted && c == '(')
            ++depth;
        else if (!quoted && c == ')' && --depth < 0)
            FAIL("unmatched close");
    }
    CHECK(depth == 0);
    CHECK_FALSE(quoted);
    std::set<std::string> refs;
    for (size_t i = 0; i < result.bom.size(); ++i) {
        const auto& part = result.bom[i];
        CHECK(refs.insert(part.refdes).second);
        CHECK(part.refdes == result.cluster[i].refdes);
        CHECK(part.voltage_rating > 0);
        CHECK(part.derated_margin >= 0);
        CHECK_FALSE(part.package.empty());
        REQUIRE_FALSE(part.pdf_citations.empty());
        CHECK(part.pdf_citations.front().page_number >= 1);
        CHECK(sch.find("(property \"Reference\" \"" + part.refdes + "\"") != sch.npos);
        CHECK(sch.find(part.package) != sch.npos);
        CHECK(part.connections.size() >= 2);
    }
}

TEST_CASE("Replay retains provenance, stable net assignments and deterministic sheet IDs", "[subcircuit]") {
    auto d = sheet(Topology::Buck);
    auto t = target(Topology::Buck);
    d.part.value = "Test \"A\" (1)\\B";
    d.isat_a.source.page_number = 7;
    d.isat_a.source.sha256 = std::string(64, 'a');
    d.inductor.footprint.source.pdf_path = "choke.pdf";
    Options o;
    o.execute = good;
    auto a = synthesize(d, t, o);
    inspect(a);
    auto b = synthesize(d, t, o);
    CHECK(a.schematic == b.schematic);
    CHECK(a.history.front().netlist == b.history.front().netlist);
    CHECK(a.schematic.find("p.7 [ 12 20 220 70 ]") != a.schematic.npos);
    CHECK(a.schematic.find("sha256=") != a.schematic.npos);
    CHECK(a.schematic.find("Test \\\"A\\\" (1)\\\\B") != a.schematic.npos);
    auto inductor = std::ranges::find(a.bom, "L1", &Component::refdes);
    REQUIRE(inductor != a.bom.end());
    CHECK(inductor->pdf_citations.front().pdf_path == "choke.pdf");
    CHECK(std::ranges::none_of(a.bom.front().pdf_citations,
                               [](const Citation& c) { return c.pdf_path == "choke.pdf"; }));
    auto diode = std::ranges::find(a.bom, "D1", &Component::refdes);
    REQUIRE(diode != a.bom.end());
    CHECK(diode->connections.front().role == "SW");
    CHECK(diode->connections.back().role == "GND");
    d.output.ripple_rms_a = cited(0.1);
    t.attempts = 1;
    refusal(synthesize(d, t, o), "Cout RMS");
    d.output.ripple_rms_a = cited(2.);
    d.resistor_w = cited(0.00041);
    o.execute = [](const Run& r) {
        auto s = good(r);
        s.measured->overshoot_mv = 145;
        return s;
    };
    refusal(synthesize(d, t, o), "overloaded R1");
}

// Explicit integration tag keeps the default suite independent of ngspice.
TEST_CASE("Live batch AC and transient gates across both lifetime corners", "[.ngspice][subcircuit]") {
    for (auto k : {sync_buck, Topology::Buck, ldo, lowpass}) {
        CAPTURE(static_cast<int>(k));
        auto t = target(k);
        auto r = synthesize(sheet(k), t);
        inspect(r);
        REQUIRE(r.history.size() >= 2);
        const auto& day = r.history[r.history.size() - 2];
        const auto& aged = r.history.back();
        REQUIRE(day.corner == Corner::Day1);
        REQUIRE(aged.corner == Corner::YearN);
        for (auto run : {&day, &aged}) {
            CHECK(run->netlist.find("ac dec") != std::string::npos);
            CHECK(run->netlist.find("tran ") != std::string::npos);
            REQUIRE(run->simulation.measured);
            auto m = *run->simulation.measured;
            CHECK(m.phase_margin_deg >= t.phase_margin_deg);
            CHECK(m.gain_margin_db >= t.gain_margin_db);
            CHECK(m.ripple_mv <= t.ripple_mv);
            CHECK(m.steady_error_mv <= t.steady_error_mv);
            CHECK(m.droop_mv <= t.droop_mv);
            CHECK(m.overshoot_mv <= t.overshoot_mv);
            if (k == lowpass) {
                CHECK(aged.effective_f < day.effective_f);
                REQUIRE(day.simulation.measured);
                REQUIRE(aged.simulation.measured);
                CHECK(aged.simulation.measured->cutoff_hz > day.simulation.measured->cutoff_hz);
                CHECK(std::abs(m.cutoff_hz - 1000) < 20);
                CHECK(std::abs(m.q - t.q) < 0.01);
                CHECK(m.peaking_db <= t.max_peaking_db);
                CHECK(m.overshoot_mv > 40);
            } else if (k == ldo) {
                CHECK(std::abs(r.design.dissipation_w - 0.85) < 1e-12);
                CHECK(r.design.junction_c < 125);
                CHECK(aged.esr_ohm == 2.5 * day.esr_ohm);
                CHECK(std::abs(aged.effective_f / day.effective_f - 0.8) < 1e-9);
            } else {
                REQUIRE(day.attempt > 1);
                REQUIRE(r.history.front().simulation.measured);
                CHECK(r.history.front().simulation.measured->overshoot_mv > t.overshoot_mv);
                CHECK(m.ripple_mv > 1);
                CHECK(m.peak_a > 3);
                CHECK(m.crossover_hz > 10000);
                CHECK(std::abs(day.effective_f - r.design.cout * r.design.parallel * 0.675) < 1e-12);
                CHECK(std::abs(aged.effective_f / day.effective_f - (1 - 0.04 * std::log10(3652.5))) < 1e-9);
            }
        }
    }
    auto t = target(lowpass);
    t.gain = 2;
    auto r = synthesize(sheet(lowpass), t);
    inspect(r);
    CHECK(std::abs(r.history.back().simulation.measured->gain - 2) < 0.01);
}

TEST_CASE("Live unstable compensation and exhausted ripple budget emit nothing", "[.ngspice][subcircuit]") {
    auto t = target(ldo);
    auto d = sheet(ldo);
    t.attempts = 1;
    d.cc_f = cited(3e-10);
    auto r = synthesize(d, t);
    refusal(r, "Day-1: phase margin");
    REQUIRE(r.history.size() == 2);
    REQUIRE(r.history[0].simulation.measured);
    CHECK(r.history[0].simulation.measured->phase_margin_deg < 0);
    REQUIRE(r.history[1].simulation.measured);
    CHECK(r.history[1].simulation.measured->phase_margin_deg < t.phase_margin_deg);
    t = target(sync_buck);
    t.attempts = 1;
    t.ripple_mv = 5;
    refusal(synthesize(sheet(sync_buck), t), "ripple mV");
    Options o;
    o.timeout_ms = 0;
    refusal(synthesize(sheet(sync_buck), t, o), "timeout");
    o.binary = "/nonexistent/kr-no-spice";
    o.timeout_ms = 10000;
    refusal(synthesize(sheet(sync_buck), t, o), "launch");
}
} // namespace
