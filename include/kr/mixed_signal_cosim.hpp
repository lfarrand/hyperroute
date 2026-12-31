// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// One run starts from the declared initial state. All times are integer
// femtoseconds. Electrical quantities use SI units. Analog node 0 is ground.
class MixedSignalCoSimulator {
public:
    using Time = std::int64_t;
    enum class Logic { zero, one, X, Z };
    enum class Kind {
        AND,
        OR,
        NAND,
        NOR,
        XOR,
        XNOR,
        INV,
        BUF,
        TRIBUF,
        D_FF,
        SR_LATCH,
        MUX,
        COUNTER,
        PWM_GEN,
        SCHMITT_TRIG,
        OPEN_DRAIN
    };
    enum class Delay { inertial, transport };
    struct Gate {
        Kind kind;
        std::string output;
        // Active high. TRIBUF(data,enable), D_FF(data,clock[,set,reset]),
        // SR_LATCH(set,reset), MUX(a,b,select), COUNTER(clock[,reset]).
        // SCHMITT_TRIG retains the last binary input through X/Z.
        std::vector<std::string> inputs;
        Time t_pd_lh{}, t_pd_hl{};
        Delay delay = Delay::inertial;
        Time setup{}, hold{};
        Logic initial = Logic::Z;
        unsigned counter_bit{};  // bit of the unsigned rising-edge count
        Time period{}, high{};   // PWM_GEN starts high at t=0
    };
    struct Stimulus {
        Time time;
        std::string net;
        Logic value;
        unsigned driver{};  // distinct drivers on a net resolve together
    };
    struct D2A {
        std::string net;
        std::size_t node;
        double v_ol{};
        std::optional<double> v_oh{};  // defaults to the specified supply
        double r_high = 20, r_low = 10, r_hi_z = 1e12;
        Time t_rise{}, t_fall{};
    };
    struct A2D {
        std::size_t node;
        std::string net;
        double v_il, v_ih;
        Time max_transition_time{};  // 0 disables the dwell check
        bool hysteresis = true;      // false drives X throughout the open interval
    };
    struct Branch {
        std::size_t a, b;
        double value;              // ohms, farads or henries
        double initial_current{};  // inductors only, positive from a to b
    };
    struct Bias {
        std::size_t node;
        double volts, ohms;
    };
    struct Diode {
        std::size_t anode, cathode;
        double saturation = 1e-14, emission = 1;
    };
    struct Mosfet {
        std::size_t drain, gate, source;
        double threshold, beta;  // positive magnitudes, V and A/V^2
        bool p_channel{};
    };
    struct Circuit {
        double supply{};
        std::vector<double> initial_volts{0};  // includes ground, defines node count
        std::vector<Branch> resistors, capacitors, inductors;
        std::vector<Bias> biases;
        std::vector<Diode> diodes;
        std::vector<Mosfet> mosfets;
        std::vector<Gate> gates;
        std::vector<Stimulus> stimuli;
        std::vector<D2A> outputs;
        std::vector<A2D> inputs;
    };
    struct Options {
        Time stop, max_step;
        std::size_t max_delta_cycles = 128, max_events = 1000000, max_samples = 200000;
    };
    struct Change {
        Time time;
        std::size_t delta;
        std::string net;
        Logic value;
        bool operator==(const Change&) const = default;
    };
    struct Sample {
        Time time;
        std::vector<double> volts;
    };
    struct Violation {
        Time time;
        std::string net, kind;
    };
    struct Result {
        std::vector<Change> digital;
        std::vector<Sample> analog;
        std::vector<Violation> violations;
        std::string vcd, json, ngspice_deck;
    };

    // One local FIFO snapshot for one wire. Counts are in samples.
    // A wrap word has count zero. It emits one full counter period.
    // A loss marker invalidates the rest of the snapshot.
    struct CaptureWord {
        enum class Kind { run, wrap, unknown, overflow };
        Kind kind = Kind::run;
        Logic value = Logic::X;
        std::uint32_t count{};
    };
    struct BenchCapture {
        std::string net;
        Time period_fs{}, samples{};
        unsigned counter_bits{};
        // The hardware records the marker after the trigger latency.
        std::optional<Time> marker_sample, latency_samples, trigger_fs;
        std::vector<CaptureWord> words;
    };
    struct CaptureCheck {
        enum class Status { invalid, overflow, unknown, mismatch, match };
        Status status = Status::invalid;
        struct Interval {
            Time begin, end;  // Sample indices. Exclude the end.
        };
        std::vector<Interval> unknown;
        std::optional<Time> first_fs;
        bool passed() const { return status == Status::match; }
    };
    static CaptureCheck compare_capture(const BenchCapture& capture, const Result& reference);

    // Invalid models, ambiguous driver updates, failed solves and exhausted
    // budgets throw. Electrical and timing faults are retained in the trace.
    static Result run(const Circuit& circuit, Options options);
};

}  // namespace kr
