// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mixed_signal_cosim.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using S = kr::MixedSignalCoSimulator;
using enum S::Logic;
using enum S::Kind;
using Time = S::Time;
constexpr Time ns = 1000000, us = 1000 * ns;

S::Circuit circuit() {
    S::Circuit c;
    c.supply = 3;
    return c;
}

S::Circuit oscillator() {
    auto c = circuit();
    c.initial_volts = {0, 0};
    c.capacitors = {{1, 0, 1e-9}};
    c.outputs = {{"out", 1, 0, 3, 1000, 1000}};
    c.inputs = {{1, "in", 1, 2}};
    c.gates = {{INV, "out", {"in"}}};
    return c;
}

std::vector<Time> edges(const S::Result& r, std::string_view net, S::Logic v) {
    std::vector<Time> result;
    for (const auto& e : r.digital)
        if (e.net == net && e.value == v) result.push_back(e.time);
    return result;
}

S::Logic value(const S::Result& r, std::string_view name, Time t) {
    for (auto it = r.digital.rbegin(); it != r.digital.rend(); ++it)
        if (it->time <= t && it->net == name) return it->value;
    throw std::runtime_error("Missing digital trace");
}

bool fault(const S::Result& r, std::string_view kind) {
    return std::any_of(r.violations.begin(), r.violations.end(),
                       [&](const auto& f) { return f.kind == kind; });
}

double voltage(const S::Result& r, Time t, std::size_t node = 1) {
    for (const auto& s : r.analog)
        if (s.time == t) return s.volts.at(node);
    throw std::runtime_error("Missing analog breakpoint");
}

TEST_CASE("RC feedback closes at both Schmitt thresholds", "[cosim]") {
    auto c = oscillator();
    constexpr Time step = 20 * ns;
    auto r = S::run(c, {8 * us, step});
    REQUIRE(r.violations.empty());
    auto rising = edges(r, "in", one);
    REQUIRE(rising.size() == 5);
    REQUIRE(std::abs(rising.front() - std::log(3.) * us) < step);
    double period = 2 * std::log(2.) * us;
    for (std::size_t i = 1; i < rising.size(); ++i)
        CHECK(std::abs((rising[i] - rising[i - 1]) / period - 1) < 0.02);
    for (auto t : rising) {
        CHECK(std::abs(voltage(r, t) - 2) < 1e-7);
        CHECK(value(r, "out", t) == zero);
    }
    for (auto t : edges(r, "in", zero))
        if (t) CHECK(std::abs(voltage(r, t) - 1) < 1e-7);
    REQUIRE(r.ngspice_deck.find("adc_bridge(") != std::string::npos);
    REQUIRE(r.ngspice_deck.find("PWL(") != std::string::npos);
    CHECK(r.ngspice_deck.ends_with(".end\n"));
    auto again = S::run(c, {8 * us, step});
    CHECK(r.json == again.json);
    CHECK(r.ngspice_deck == again.ngspice_deck);
}

TEST_CASE("Delayed inversion switches a loaded analog node during the transient", "[cosim]") {
    auto c = oscillator();
    c.initial_volts.push_back(0);
    c.gates[0].t_pd_lh = 13 * ns;
    c.gates[0].t_pd_hl = 27 * ns;
    c.outputs.push_back({"out", 2, 0, 3, 100, 10});
    c.resistors = {{2, 0, 200}};
    auto r = S::run(c, {3 * us, 20 * ns});
    CHECK_FALSE(fault(r, "inertial_glitch"));
    auto rise = edges(r, "in", one);
    REQUIRE_FALSE(rise.empty());
    CHECK(voltage(r, rise.front(), 2) == 2.);
    auto fall = edges(r, "out", zero);
    REQUIRE_FALSE(fall.empty());
    CHECK(fall.front() == rise.front() + 27 * ns);
    CHECK(voltage(r, fall.front(), 2) == 0);
    CHECK(voltage(r, fall.front()) > 2);

    // The switched shunt draws charging current only while the inverter is high.
    c.mosfets = {{1, 2, 0, 1, 0.0005}};
    auto loaded = S::run(c, {3 * us, 20 * ns});
    auto delayed = edges(loaded, "in", one);
    REQUIRE_FALSE(delayed.empty());
    CHECK(delayed.front() > rise.front() + 100 * ns);
    CHECK(voltage(loaded, delayed.front() + 27 * ns, 2) == 0);
}

TEST_CASE("Released I2C bus follows pull-up RC and detects a missing path", "[cosim]") {
    auto c = oscillator();
    c.gates = {{OPEN_DRAIN, "out", {"enable"}}};
    c.stimuli = {{0, "enable", zero}, {100 * ns, "enable", one}};
    c.biases = {{1, 3, 1000}};
    c.outputs = {{"out", 1, 0, 3, 10, 1}};
    auto r = S::run(c, {3 * us, 20 * ns});
    REQUIRE(r.violations.empty());
    CHECK(value(r, "out", 100 * ns) == Z);
    auto rise = edges(r, "in", one);
    REQUIRE(rise.size() == 1);
    auto release = voltage(r, 100 * ns);
    CHECK(std::abs(release - 3. / 1001) < 1e-6);
    CHECK(std::abs(rise[0] - 100 * ns - us * std::log(3 - release)) < ns);
    c.biases.clear();
    auto floating = S::run(c, {3 * us, 20 * ns});
    CHECK(fault(floating, "missing_pull_up"));
    CHECK(edges(floating, "in", one).empty());
    c.initial_volts.push_back(0);
    c.biases = {{2, 3, 500}};
    c.resistors = {{1, 2, 500}};
    CHECK_FALSE(fault(S::run(c, {3 * us, 20 * ns}), "missing_pull_up"));
}

TEST_CASE("Analog setup, hold and slow-edge limits are breakpoints", "[cosim]") {
    auto c = oscillator();
    c.outputs.clear();
    c.biases = {{1, 3, 1000}};
    c.stimuli = {{0, "clk", zero}, {1110 * ns, "clk", one}};
    c.gates = {{D_FF, "q", {"in", "clk"}, 0, 0, S::Delay::inertial, 20 * ns, 20 * ns}};
    auto setup = S::run(c, {2 * us, 10 * ns});
    CHECK(fault(setup, "setup"));
    CHECK_FALSE(fault(setup, "hold"));
    CHECK(value(setup, "q", 2 * us) == X);
    c.stimuli[1].time = 1090 * ns;
    auto hold = S::run(c, {2 * us, 10 * ns});
    CHECK(fault(hold, "hold"));
    CHECK(value(hold, "q", 1090 * ns) == zero);
    CHECK(value(hold, "q", 2 * us) == X);
    c.inputs[0].max_transition_time = 50 * ns;
    c.inputs.push_back({1, "window", 1, 2, 0, false});
    auto slow = S::run(c, {2 * us, 10 * ns});
    REQUIRE(fault(slow, "slow_edge"));
    auto entered = edges(slow, "window", X);
    auto expired = edges(slow, "in", X);
    REQUIRE(entered.size() == 1);
    REQUIRE(expired.size() == 1);
    CHECK(expired[0] == entered[0] + 50 * ns + 1);
    CHECK(value(slow, "in", 2 * us) == one);
    CHECK(slow.json.find("\"kind\":\"slow_edge\"") != std::string::npos);
}

TEST_CASE("Push-pull slew can reverse mid-ramp, X drives midpoint and Z releases", "[cosim]") {
    auto c = circuit();
    c.initial_volts = {0, 0};
    c.outputs = {{"pin", 1, 0, {}, 100, 100, 1e12, 10 * ns, 4 * ns}};
    c.stimuli = {{0, "pin", one}, {5 * ns, "pin", zero}, {10 * ns, "pin", X}, {22 * ns, "pin", Z}};
    c.resistors = {{1, 0, 100}};
    auto r = S::run(c, {23 * ns, ns});
    CHECK(std::abs(voltage(r, 5 * ns) - 0.75) < 1e-10);
    CHECK(std::abs(voltage(r, 7 * ns) - 0.375) < 1e-10);
    CHECK(voltage(r, 9 * ns) == 0);
    CHECK(std::abs(voltage(r, 20 * ns) - 0.75) < 1e-10);
    CHECK(voltage(r, 23 * ns) == 0);
}

TEST_CASE("Simultaneous bus drivers resolve once and serialize in net order", "[cosim]") {
    auto c = circuit();
    c.stimuli = {{0, "bus", one}, {0, "bus", zero, 1}, {5, "bus", Z, 1}, {7, "bus", Z}};
    c.gates = {{BUF, "buf", {"bus"}}};
    auto r = S::run(c, {10, 1});
    REQUIRE(r.violations.size() == 1);
    CHECK(fault(r, "bus_contention"));
    CHECK(value(r, "bus", 0) == X);
    CHECK(value(r, "bus", 5) == one);
    CHECK(value(r, "bus", 7) == Z);
    CHECK(value(r, "buf", 8) == X);
    std::reverse(c.stimuli.begin(), c.stimuli.end());
    auto reversed = S::run(c, {10, 1});
    CHECK(r.digital == reversed.digital);
    CHECK(r.json == reversed.json);
    CHECK(r.vcd == reversed.vcd);
    CHECK(r.vcd == "$timescale 1 fs $end\n$scope module logic $end\n"
                   "$var wire 1 n0 buf $end\n$var wire 1 n1 bus $end\n"
                   "$upscope $end\n$enddefinitions $end\n#0\n$dumpvars\nzn0\nxn1\n$end\nxn0\n"
                   "#5\n1n1\n1n0\n#7\nzn1\nxn0\n#10\n");
    CHECK(r.ngspice_deck.empty());
}

TEST_CASE("Controlling values dominate unknowns, enable and select preserve four states", "[cosim]") {
    auto c = circuit();
    c.stimuli = {{0, "a", zero}, {0, "b", Z},    {1, "a", one},  {2, "b", zero}, {3, "b", one},
                 {4, "s", one},  {5, "s", zero}, {6, "b", zero}, {7, "a", X}};
    c.gates = {{AND, "and1", {"b", "a"}},     {OR, "or1", {"b", "a"}},     {NAND, "nand1", {"a", "b"}},
               {NOR, "nor1", {"a", "b"}},     {XOR, "xor1", {"a", "b"}},   {XNOR, "xnor1", {"a", "b"}},
               {MUX, "mux", {"a", "b", "s"}}, {TRIBUF, "tri", {"b", "s"}}, {SCHMITT_TRIG, "sch", {"a"}}};
    auto r = S::run(c, {8, 1});
    CHECK(value(r, "and1", 0) == zero);
    CHECK(value(r, "nand1", 0) == one);
    CHECK(value(r, "and1", 1) == X);
    CHECK(value(r, "or1", 1) == one);
    CHECK(value(r, "nor1", 1) == zero);
    CHECK(value(r, "xor1", 1) == X);
    CHECK(value(r, "xor1", 2) == one);
    CHECK(value(r, "xnor1", 3) == one);
    CHECK(value(r, "mux", 2) == X);
    CHECK(value(r, "mux", 3) == one);
    CHECK(value(r, "mux", 6) == one);
    CHECK(value(r, "tri", 0) == X);
    CHECK(value(r, "tri", 4) == one);
    CHECK(value(r, "tri", 5) == Z);
    CHECK(value(r, "sch", 7) == one);
}

TEST_CASE("PWM clocks a counter, asynchronous controls dominate clocked data", "[cosim]") {
    auto c = circuit();
    c.stimuli = {{0, "set", zero}, {0, "rst", one}, {0, "d", one},    {2, "rst", zero}, {4, "set", one},
                 {5, "set", zero}, {6, "d", zero},  {11, "set", one}, {12, "rst", one}, {13, "set", zero}};
    c.gates = {{PWM_GEN, "clk", {}},
               {COUNTER, "count", {"clk", "rst"}},
               {D_FF, "q", {"d", "clk", "set", "rst"}},
               {SR_LATCH, "lat", {"set", "rst"}}};
    c.gates[0].period = 10;
    c.gates[0].high = 3;
    auto r = S::run(c, {25, 1});
    CHECK(edges(r, "clk", one) == std::vector<Time>{0, 10, 20});
    CHECK(edges(r, "clk", zero) == std::vector<Time>{3, 13, 23});
    CHECK(value(r, "count", 10) == one);
    CHECK(value(r, "count", 12) == zero);
    CHECK(value(r, "q", 0) == zero);
    CHECK(value(r, "q", 4) == one);
    CHECK(value(r, "q", 10) == zero);
    CHECK(value(r, "lat", 10) == one);
    CHECK(value(r, "lat", 12) == X);
    CHECK(value(r, "q", 12) == X);
    CHECK(value(r, "q", 13) == zero);
}

TEST_CASE("A selected counter bit wraps and an ambiguous clock poisons it", "[cosim]") {
    auto c = circuit();
    c.gates = {{COUNTER, "bit1", {"clk"}}};
    c.gates[0].counter_bit = 1;
    c.gates[0].initial = one;
    c.stimuli = {{0, "clk", zero}, {1, "clk", one},  {2, "clk", zero},
                 {3, "clk", one},  {4, "clk", zero}, {5, "clk", X}};
    auto r = S::run(c, {6, 1});
    CHECK(value(r, "bit1", 1) == one);
    CHECK(value(r, "bit1", 3) == zero);
    CHECK(value(r, "bit1", 5) == X);
}

TEST_CASE("Inertial cancellation does not erase transport pulses", "[cosim]") {
    auto c = circuit();
    c.stimuli = {{0, "d", zero}, {10, "d", one}, {12, "d", zero}, {30, "d", one}};
    c.gates = {{BUF, "filter", {"d"}, 5, 6}, {BUF, "wire", {"d"}, 5, 6, S::Delay::transport}};
    auto r = S::run(c, {40, 1});
    REQUIRE(fault(r, "inertial_glitch"));
    CHECK(edges(r, "filter", one) == std::vector<Time>{35});
    CHECK(edges(r, "wire", one) == std::vector<Time>{15, 35});
    CHECK(edges(r, "wire", zero) == std::vector<Time>{6, 18});
}

TEST_CASE("RLC step agrees with the underdamped solution and conserves initial current", "[cosim]") {
    auto c = circuit();
    c.initial_volts = {0, 0, 0};
    c.biases = {{1, 3, 10}};
    c.inductors = {{1, 2, 1e-6}};
    c.capacitors = {{2, 0, 0.5e-9}, {2, 0, 0.5e-9}};
    constexpr double alpha = 5e6;
    double omega = std::sqrt(1e15 - alpha * alpha);
    constexpr Time stop = 100 * ns;
    double t = stop * 1e-15;
    double expected =
        3 * (1 - std::exp(-alpha * t) * (std::cos(omega * t) + alpha / omega * std::sin(omega * t)));
    auto r = S::run(c, {stop, ns / 4});
    CHECK(std::abs(voltage(r, stop, 2) - expected) < 0.001);
    CHECK(r.ngspice_deck.find("L1 1 2 ") != std::string::npos);
    c.inductors.front().initial_current = 0.1;
    CHECK(std::abs(voltage(S::run(c, {ns, ns}), 0) - 2) < 1e-9);
}

TEST_CASE("Junction and channel currents balance load currents", "[cosim]") {
    auto c = circuit();
    c.initial_volts = {0, 0, 0, 0};
    c.biases = {{1, 3, 1000}, {2, 3, 1000}, {3, 3, 100}};
    c.diodes = {{1, 0}};
    c.mosfets = {{0, 3, 2, 1, 0.001}};
    auto r = S::run(c, {ns, ns});
    auto vd = voltage(r, ns);
    CHECK(std::abs(1e-14 * std::expm1(vd / 0.0258649) - (3 - vd) / 1000) < 1e-10);
    double ds = voltage(r, ns, 2);
    CHECK(std::abs(3 - ds - (2 * ds - 0.5 * ds * ds)) < 1e-9);
    CHECK(r.ngspice_deck.find(" NMOS(") != std::string::npos);
    CHECK(r.ngspice_deck.find(" D(IS=") != std::string::npos);
    c.mosfets = {{2, 0, 3, 1, 0.001, true}};
    c.biases[1].volts = 0;
    auto p = S::run(c, {ns, ns});
    CHECK(voltage(p, ns, 2) > 1.);
    CHECK(p.ngspice_deck.find(" PMOS(") != std::string::npos);
}

TEST_CASE("Ambiguous updates and delta oscillation fail closed", "[cosim]") {
    auto c = circuit();
    c.stimuli = {{0, "d", zero}, {0, "d", one}};
    CHECK_THROWS_WITH(S::run(c, {10, 1}), "Ambiguous simultaneous updates to one driver");
    c.stimuli.clear();
    c.gates = {{INV, "loop", {"loop"}}};
    c.gates[0].initial = zero;
    CHECK_THROWS_WITH(S::run(c, {10, 1, 8}), "Mixed-signal delta-cycle oscillation");
    CHECK_THROWS_WITH(S::run(c, {10, 1, 8, 2}), "Mixed-signal event budget");
    c = oscillator();
    c.capacitors.clear();
    CHECK_THROWS_WITH(S::run(c, {10, 1, 8}), "Mixed-signal delta-cycle oscillation");
    c = oscillator();
    CHECK_THROWS_WITH(S::run(c, {10, 1, 8, 100, 2}), "Mixed-signal sample budget");
}

TEST_CASE("Invalid supplies, times, nodes, thresholds and logic are rejected", "[cosim]") {
    auto c = oscillator();
    auto invalid = [](const auto& model) { CHECK_THROWS_AS(S::run(model, {100, 5}), std::invalid_argument); };
    SECTION("unspecified supply") {
        c.supply = 0;
    }
    SECTION("nonfinite supply") {
        c.supply = std::numeric_limits<double>::infinity();
    }
    SECTION("negative time") {
        c.stimuli = {{-1, "pin", one}};
    }
    SECTION("impedance") {
        c.outputs[0].r_low = 0;
    }
    SECTION("invalid voltage") {
        c.outputs[0].v_oh = 4;
    }
    SECTION("thresholds") {
        c.inputs[0].v_ih = 1;
    }
    SECTION("unknown node") {
        c.capacitors[0].a = 3;
    }
    SECTION("arity") {
        c.gates[0].inputs.clear();
    }
    SECTION("name") {
        c.gates[0].output = "bad\nname";
    }
    SECTION("counter shift") {
        c.gates[0].kind = COUNTER;
        c.gates[0].counter_bit = 64;
    }
    SECTION("step") {
        CHECK_THROWS_AS(S::run(c, {10, 0}), std::invalid_argument);
        return;
    }
    invalid(c);
}

}  // namespace

TEST_CASE("A bench capture preserves counter wraps and corrects trigger latency", "[item808][mixed_signal]") {
    using Word = S::CaptureWord::Kind;
    using Status = S::CaptureCheck::Status;
    auto c = circuit();
    c.stimuli = {{0, "bus", zero}, {20 * ns, "bus", one}};
    const auto trace = S::run(c, {30 * ns, ns});
    S::BenchCapture capture{"bus", ns, 24, 4, 6, 2, 5 * ns,
                            {{Word::wrap, zero, 0}, {Word::run, zero, 3}, {Word::run, one, 5}}};
    auto check = [&] { return S::compare_capture(capture, trace); };
    REQUIRE(check().passed());
    CHECK(check().first_fs == ns);
    capture.latency_samples = 1;
    CHECK(check().status == Status::mismatch);
    capture.latency_samples.reset();
    CHECK_FALSE(check().passed());
    capture.latency_samples = 2;
    capture.trigger_fs = 3 * ns;
    CHECK_FALSE(check().passed());
    capture.trigger_fs = 12 * ns;
    CHECK_FALSE(check().passed());
    capture.trigger_fs = 5 * ns;
    capture.words[1].kind = Word::unknown;
    const auto gap = check();
    REQUIRE(gap.status == Status::unknown);
    REQUIRE(gap.unknown.size() == 1);
    CHECK(gap.unknown.front().begin == 16);
    CHECK(gap.unknown.front().end == 19);
    CHECK_FALSE(gap.first_fs);
    capture.words[1].kind = Word::run;
    capture.words[0].count = 1;
    CHECK_FALSE(check().passed());
    capture.words[0] = {Word::run, zero, 0};
    CHECK_FALSE(check().passed());
    capture.words[0].count = 16;
    CHECK_FALSE(check().passed());
    capture.words[0].count = 15;
    CHECK_FALSE(check().passed());
    capture.words[0] = {Word::wrap, zero, 0};
    capture.counter_bits = 33;
    CHECK_FALSE(check().passed());
    capture.counter_bits = 4;
    REQUIRE(check().passed());
    capture.words[1].value = Z;
    CHECK(check().status == Status::unknown);
    capture.words[1].value = zero;
    capture.period_fs = std::numeric_limits<Time>::max();
    CHECK_FALSE(check().passed());
    capture.period_fs = ns;
    auto ambiguous = trace;
    ambiguous.digital.insert(ambiguous.digital.begin() + 1, {ns + 1, 0, "bus", X});
    ambiguous.digital.insert(ambiguous.digital.begin() + 2, {ns + 2, 0, "bus", zero});
    CHECK_FALSE(S::compare_capture(capture, ambiguous).passed());
    capture.net = "absent";
    CHECK_FALSE(check().passed());
}

TEST_CASE("A full FIFO can pass only without loss", "[item808][mixed_signal]") {
    using Word = S::CaptureWord::Kind;
    using Status = S::CaptureCheck::Status;
    auto c = circuit();
    c.stimuli = {{0, "wire", one}};
    const auto trace = S::run(c, {8192 * ns, 8192 * ns});
    S::BenchCapture capture{"wire", ns, 8192, 8, 0, 0, 0, {}};
    capture.words.assign(8192, {Word::run, one, 1});
    REQUIRE(S::compare_capture(capture, trace).passed());
    capture.words.back() = {Word::overflow};
    const auto lost = S::compare_capture(capture, trace);
    CHECK(lost.status == Status::overflow);
    CHECK_FALSE(lost.first_fs);
    CHECK_FALSE(lost.passed());
    capture.words.back() = {Word::run, one, 1};
    capture.words.push_back(capture.words.back());
    CHECK(S::compare_capture(capture, trace).status == Status::overflow);
}
