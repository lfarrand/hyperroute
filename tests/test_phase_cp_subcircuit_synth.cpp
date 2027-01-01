// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_subcircuit_synth.hpp"
#include "kr/ai_datasheet_rag_bboxes.hpp"
#include "gui_pdf_fixture.hpp"

#include <fstream>
#include <future>
#include <iomanip>
#include <random>
#include <sstream>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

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
        d.slew_v_per_s = cited(1e6);
        d.ceramic.test_v_rms = cited(0.1);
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
    d.output.test_v_rms = cited(0.1);
    if (topology == Topology::Ldo) {
        pins({"VIN", "GND", "FB", "OUT"});
        d.output.kind = cited(Dielectric::Aluminium);
        d.output.family.footprint = cited(std::string("Capacitor_SMD:CP_Elec_6.3x5.8"));
        d.output.end_loss = cited(0.2);
        d.output.esr_ohm = cited(0.04);
        d.output.esr_multiplier = cited(2.5);
        d.output.life_years = cited(12.);
        d.output.rated_hours = cited(10000.);
        d.output.rated_c = cited(105.);
        d.output.thermal_k_per_w = cited(2.);
        d.output.heating_interval_c = cited(10.);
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
        t.ambient_c = 60;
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
    refusal(fixed, "Test measurements");
    REQUIRE(fixed.history.size() == 4);
    CHECK(fixed.history.back().esr_ohm == 0.05);
    CHECK(fixed.design.junction_c == 94.);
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
    CHECK(sch.find("(global_label \"HR_") != sch.npos);
    CHECK(sch.find("_VOUT\"") != sch.npos);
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

TEST_CASE("Replay retains provenance, stable net assignments and deterministic sheet IDs", "[.ngspice][subcircuit]") {
    auto d = sheet(Topology::Buck);
    auto t = target(Topology::Buck);
    d.part.value = "Test \"A\" (1)\\B";
    d.isat_a.source.page_number = 7;
    d.isat_a.source.sha256 = std::string(64, 'a');
    d.inductor.footprint.source.pdf_path = "choke.pdf";
    Options o;
    o.execute = good;
    auto a = synthesize(d, t);
    inspect(a);
    auto b = synthesize(d, t);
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
                CHECK(std::abs(aged.effective_f / day.effective_f - (1 - 0.04 * std::log10(87600.0 / 48))) < 1e-9);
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

namespace fs = std::filesystem;
using std::string;

// Use actual PDF text and page geometry. The test does not supply parsed values.
string page(const string& rows) {
    string content = "BT /F1 10 Tf 36 765 Td 16 TL\n";
    std::istringstream input(rows);
    for (string line; std::getline(input, line);)
        if (!line.empty()) content += "(" + line + ") '\n";
    return content + "ET";
}

struct Drop {
    fs::path root =
        fs::canonical(fs::temp_directory_path()) / ("hr-823-" + std::to_string(std::random_device{}()));
    PdfJob job;
    string ic, parts;
    explicit Drop(Topology k) {
        REQUIRE(fs::create_directory(root));
        job.ic = root / "IC #1.pdf";
        job.target = target(k);
        job.destination = root / "bundle";
        ic = "MPN: U-823\nFootprint: Package_TO_SOT_SMD:SOT-23-5\n"
             "Absolute Maximum Ratings\nVIN -0.3 36 V\nVOUT 12 V\n"
             "IOUT " +
             string(k == lowpass ? "20 mA" : "6 A") +
             "\nRecommended Operating Conditions\nVIN 2.5 12 30 V\nIOUT 0 - " +
             string(k == lowpass ? "10 mA" : "4 A") + "\n";
        parts = R"(R.footprint Resistor_SMD:R_0603_1608Metric
R.voltage 50 V
R.minimum 1 ohm
R.maximum 10 Mohm
R.power 100 mW
ceramic.footprint Capacitor_SMD:C_1206_3216Metric
ceramic.voltage 50 V
ceramic.minimum 0.1 pF
ceramic.maximum 1 mF
ceramic.temperature_loss 0.5 %
ceramic.ESR 10 mohm
ceramic.ripple_rms 2 A
)";
        if (k == lowpass) {
            ic += "Topology SallenKeyLowPass\nGBW 1 MHz\nSlew 1 V/us\n"
                  "Pin 1 VIN\nPin 2 GND\nPin 3 IN+\nPin 4 IN-\nPin 5 OUT\n";
            parts += "ceramic.kind ClassII\nceramic.bias_loss 3 %\nceramic.aging 0.5 %/dec\nceramic.test_rms "
                     "0.1 V\n";
            return;
        }
        ic += "VFB - 1000 - mV\nThermal Characteristics\ntheta_JA 40 C/W\nT_j_max 125 C\n"
              "Error_gm 1 mS\nPower_gm 3 S\nCurrent_pole 200 kHz\n";
        parts += "ceramic.kind Stable\nCout.voltage 50 V\nCout.minimum 0.1 pF\nCout.maximum 1 mF\n"
                 "Cout.temperature_loss 10 %\nCout.ripple_rms 2 A\n";
        if (k == ldo) {
            ic += "Topology LDO\nDropout 200 mV\nESR_min 5 mohm\nESR_max 0.2 ohm\nCompensation internal\n"
                  "Rc 2.2 kohm\nCc 47 nF\nChf 1 nF\nPin 1 VIN\nPin 2 GND\nPin 3 FB\nPin 4 OUT\n";
            parts += R"(Cout.footprint Capacitor_SMD:CP_Elec_6.3x5.8
Cout.kind Aluminium
Cout.ESR 0.04 ohm
Cout.end_loss 20 %
Cout.esr_multiplier 2.5 x
Cout.seal_life 12 yr
Cout.rated_hours 10000 h
Cout.rated_temperature 105 C
Cout.thermal 2 K/W
Cout.heating_interval 10 C
)";
        } else {
            ic += "Topology SynchronousBuck\nElectrical Characteristics\nFSW 400 500 600 kHz\n"
                  "Buck_loss 0.8 W\nCompensation external\nPin Configuration\n"
                  "1 VIN Power Input\n2 GND Ground Return\n3 FB Input Feedback\n4 SW Output Switch\n5 COMP "
                  "Output Control\n";
            parts += R"(L.footprint Inductor_SMD:L_1210_3225Metric
L.voltage 50 V
L.minimum 0.1 uH
L.maximum 1 mH
L.Isat 6 A
L.Irms 5 A
Cout.footprint Capacitor_SMD:C_1206_3216Metric
Cout.kind ClassII
Cout.ESR 10 mohm
Cout.bias_loss 25 %
Cout.aging 4 %/dec
Cout.test_rms 100 mV
)";
        }
    }
    void save(bool split = false) {
        Pages pages{page(ic)};
        if (split) {
            job.passives = root / "parts.pdf";
            REQUIRE(std::ofstream(job.passives, std::ios::binary) << file_bytes(tree({page(parts)})));
        } else
            pages.push_back(page(parts));
        REQUIRE(std::ofstream(job.ic, std::ios::binary) << file_bytes(tree(pages)));
    }
    ~Drop() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    Result reject(const string& why) {
        save();
        auto result = synthesize_pdf(job);
        refusal(result, why);
        CHECK(result.bom_html.empty());
        CHECK(result.placement_csv.empty());
        CHECK_FALSE(fs::exists(job.destination));
        return result;
    }
};

TEST_CASE("A PDF needs a single cited value with the correct dimension", "[subcircuit][pdf823]") {
    Drop f(sync_buck);
    SECTION("missing file") {
        REQUIRE(kr::datasheet_rag::scan_selected({f.job.ic}).diagnostics.at(0).code ==
                "missing_or_unreadable_pdf");
    }
    SECTION("absolute pin voltage cannot supply V_FB") {
        f.ic.insert(f.ic.find("VIN -0.3"), "VFB 6 V\n");
        f.ic.erase(f.ic.find("VFB -"), string("VFB - 1000 - mV").size());
        f.reject("missing V_FB");
    }
    SECTION("reversed columns") {
        f.ic.insert(f.ic.find("VIN 2.5"), "Parameter Max Typ Min Unit\n");
        f.reject("column order");
    }
    SECTION("two VIN rows") {
        f.ic.insert(f.ic.find("VIN 2.5"), "VIN 3 5 6 V\n");
        f.reject("Ambiguous V_IN_min");
    }
    SECTION("bad footprint") {
        f.ic.insert(f.ic.find("SOT-23"), "other ");
        f.reject("Expected one identifier");
    }
    SECTION("missing V_FB") {
        f.ic.erase(f.ic.find("VFB"), string("VFB - 1000 - mV").size());
        f.reject("missing V_FB");
    }
    SECTION("missing f_SW") {
        f.ic.erase(f.ic.find("FSW"), string("FSW 400 500 600 kHz").size());
        f.reject("missing f_SW");
    }
    SECTION("duplicate") {
        f.ic += "V_FB 3 V\n";
        f.reject("Duplicate V_FB");
    }
    SECTION("wrong unit") {
        f.ic.replace(f.ic.find("kHz"), 3, "mA");
        f.reject("Expected Hz");
    }
    SECTION("invalid number") {
        f.ic.replace(f.ic.find("1000"), 4, "-");
        f.reject("Invalid number");
    }
    SECTION("unknown topology") {
        f.ic.replace(f.ic.find("SynchronousBuck"), 15, "Boost");
        f.reject("Unsupported");
    }
    SECTION("ambiguous columns") {
        f.ic.replace(f.ic.find("400 500"), 7, "500");
        f.reject("columns");
    }
    SECTION("missing evidence") {
        f.parts = "Qualification";
        f.reject("missing Isat");
    }
    SECTION("voltage") {
        f.job.target.vin = 40;
        f.reject("V_IN_abs_max");
    }
    SECTION("current") {
        f.job.target.iout = 5;
        f.reject("I_OUT_max");
    }
    SECTION("path") {
        f.job.ic = "//invalid/file.pdf";
        refusal(synthesize_pdf(f.job), "local");
    }
    SECTION("damaged PDF") {
        REQUIRE(std::ofstream(f.job.ic) << "%PDF-1.7\n");
        refusal(synthesize_pdf(f.job), "truncated_pdf");
    }
    SECTION("no simulator") {
        f.job.options.binary = "/missing/hr-823";
#ifndef _WIN32
        f.reject("launch");
#else
        f.reject("unavailable");
#endif
    }
}

#ifndef _WIN32
TEST_CASE("Live PDF synthesis passes both corners and KiCad ERC", "[.ngspice][pdf823][subcircuit]") {
    for (auto k : {sync_buck, ldo, lowpass}) {
        CAPTURE(static_cast<int>(k));
        Drop f(k);
        f.save(k == ldo);
        const auto r = synthesize_pdf(f.job);
        inspect(r);
        REQUIRE(r.history.size() >= 2);
        const auto& day = r.history[r.history.size() - 2];
        const auto& aged = r.history.back();
        CHECK(day.effective_f > aged.effective_f);
        for (auto run : {&day, &aged}) {
            REQUIRE(run->simulation.measured);
            const auto& m = *run->simulation.measured;
            CHECK(m.phase_margin_deg >= 55);
            CHECK(m.gain_margin_db >= 6);
            CHECK(m.ripple_mv < 30);
            if (k != lowpass) CHECK(m.bank_rms_a > 0);
            CHECK(m.droop_mv <= f.job.target.droop_mv);
            if (k == lowpass) {
                CHECK(m.cutoff_hz > 950);
                CHECK(m.cutoff_hz < 1050);
                CHECK(m.slew_v_per_s > 0);
            }
        }
        if (k == ldo) CHECK(aged.esr_ohm == 2.5 * day.esr_ohm);
        if (k == sync_buck) {
            CHECK(day.attempt == 2);
            CHECK(r.design.rc > 0);
            CHECK(r.design.cc > 0);
            CHECK(r.design.inductance_h > 0);
            CHECK(r.design.r_top == 4.02e4);
        }
        std::vector<fs::path> files{f.job.ic};
        if (!f.job.passives.empty()) files.push_back(f.job.passives);
        auto data = kr::datasheet_rag::scan_selected(files);
        std::set<string> cited_rows;
        for (const auto& part : r.bom) {
            CHECK(part.derated_margin == std::min(part.corner_margin[0], part.corner_margin[1]));
            for (const auto& c : part.pdf_citations) {
                const auto [x, y, u, v] = c.bbox_pt;
                const kr::datasheet_rag::CitationAnchor a{
                    c.pdf_path, c.sha256, static_cast<size_t>(c.page_number), x, y, u, v, c.excerpt};
                REQUIRE(std::ranges::any_of(data.chunks, [&](const auto& row) { return row.citation == a; }));
                CHECK(r.bom_html.find(c.excerpt) != string::npos);
                cited_rows.insert(c.excerpt);
            }
        }
        for (const auto& row : data.chunks) {
            const auto& line = row.citation.excerpt;
            if (line != "Absolute Maximum Ratings" && line != "Recommended Operating Conditions" &&
                line != "Thermal Characteristics" && line != "Electrical Characteristics" &&
                line != "Pin Configuration")
                CHECK(cited_rows.contains(line));
        }
        CHECK(r.bom_html.find("IC%20%231.pdf#page=1&amp;viewrect=") != string::npos);
        CHECK(r.bom_html.find("Year 10 (%)") != string::npos);
        CHECK(r.bom_html.find("Measured response") != string::npos);
        CHECK(r.bom_html.find("</details>") != string::npos);
        const auto output = f.job.destination;
        for (auto name : {"subcircuit.kicad_sch", "bom.html", "placement_cluster.csv"})
            REQUIRE(fs::file_size(output / name) > 0);
        const auto sch = output / "subcircuit.kicad_sch";
        const auto report = output / "erc.rpt";
        const auto child = fork();
        if (child == 0) {
            execlp("kicad-cli", "kicad-cli", "sch", "erc", "--severity-error", "--exit-code-violations", "-o",
                   report.c_str(), sch.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        REQUIRE(child > 0);
        int status = 0;
        REQUIRE(waitpid(child, &status, 0) == child);
        std::ifstream erc(report);
        const string text{std::istreambuf_iterator<char>(erc), {}};
        INFO(text);
        REQUIRE_FALSE(text.empty());
        REQUIRE(status == 0);
        refusal(synthesize_pdf(f.job), "new local output");
        f.job.destination.clear();
        for (int width : {1, 1, 4}) {
            std::vector<std::future<Result>> workers;
            for (int i = 0; i < width; ++i)
                workers.push_back(std::async(std::launch::async, synthesize_pdf, f.job));
            for (auto& worker : workers) {
                const auto replay = worker.get();
                CHECK(replay.schematic == r.schematic);
                CHECK(replay.bom_html == r.bom_html);
                CHECK(replay.placement_csv == r.placement_csv);
            }
        }
    }
}

TEST_CASE("The aged bank can fail after Day 1 passes", "[.ngspice][pdf823][subcircuit]") {
    Drop f(sync_buck);
    f.job.target.phase_margin_deg = 73;
    f.job.target.attempts = 2;
    auto r = f.reject("Year-N: phase margin");
    REQUIRE(r.history.size() == 4);
    CHECK(r.history[2].violations.empty());
    CHECK(r.history[2].simulation.measured->phase_margin_deg >= 73);
    CHECK(r.history[3].simulation.measured->phase_margin_deg < 73);
    Drop unstable(ldo);
    unstable.job.target.phase_margin_deg = 1;
    unstable.job.target.attempts = 1;
    unstable.ic.replace(unstable.ic.find("47 nF"), 5, "0.3 nF");
    auto bad = unstable.reject("phase margin");
    REQUIRE(bad.history.at(0).simulation.measured->phase_margin_deg < 55);
    Drop hot(ldo);
    hot.job.target.ambient_c = 80;
    hot.job.target.attempts = 1;
    hot.reject("seal life");
    Drop weak(ldo);
    weak.job.target.attempts = 1;
    weak.parts.replace(weak.parts.find("Cout.ripple_rms 2 A"), string("Cout.ripple_rms 2 A").size(),
                       "Cout.ripple_rms 1 mA");
    weak.reject("Cout RMS current");
    Drop slow(lowpass);
    slow.ic.replace(slow.ic.find("1 V/us"), 6, "1 V/s");
    slow.reject("slew V/s");
}

TEST_CASE("The approved circuit probe returns two live corners and writes no file",
          "[.ngspice][pdf823][subcircuit]") {
    Drop f(lowpass);
    f.save();
    kr::Board board;
    kr::ai::EngineeringHost host{board};
    host.ngspice = bind_pdf_probe(7, f.job);
    CHECK_FALSE(host.ngspice(board, {8, 24}));
    CHECK_FALSE(host.ngspice(board, {7, 23}));
    auto reply = kr::ai::EngineeringToolOrchestrator::run({"measure", {{kr::ai::NgspiceProbe{7, 24}}}}, host,
                                                          [](std::string_view, std::string_view grammar) {
                                                              std::istringstream in{string(grammar)};
                                                              string root, op, call;
                                                              in >> root >> op >> std::quoted(call);
                                                              return call;
                                                          });
    REQUIRE_FALSE(reply.abstained);
    const auto& facts = reply.evidence.at(0).facts.numbers;
    CHECK(facts.at("day1_phase_margin").value >= 55);
    CHECK(facts.at("aged_cutoff").value > 950);
    f.ic.clear();
    f.save();
    CHECK_FALSE(host.ngspice(board, {7, 24}));
    CHECK_FALSE(fs::exists(f.job.destination));
}
#endif
} // namespace
