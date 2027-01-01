// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/power_tree_smt.hpp"
#include "kr/swap_schematic_apply.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::cosynth {

// Supply one complete revision. Each string contains file bytes.
struct Files {
    std::string pcb, contract, schematic_map, svd, xdc, lpf, pcf, dtsi, rust, change;
    std::string sha256() const;
    bool operator==(const Files&) const = default;
};

struct Power {
    power_tree::Tree tree;
    ai_design::IntentContract intent;
};

enum class Phase { Por, Bootloader, Runtime, Sleep };
enum class Drive { Released, Low, High, DrainLow };
enum class Verdict { Unknown, Fail, Pass };
enum class Fault { None, Rail, Voltage, Contention, Strap, Resource, PowerSequence, Infeasible, Model };

struct Limits {
    std::uint64_t nodes = 100000;
    unsigned threads = 1;
};

using Outputs = std::map<SwapPad, Drive>;
using Voltages = std::map<std::string, double>;

struct Frame {
    Phase phase;
    Outputs outputs;
    bool operator==(const Frame&) const = default;
};

struct Proof {
    Verdict verdict = Verdict::Unknown;
    Fault fault = Fault::None;
    std::string net;
    std::vector<SwapPad> pins;
    // The last frame gives the failing state. A mixed frame shows handoff skew.
    std::vector<Frame> trace;
    std::uint64_t nodes = 0;
    bool operator==(const Proof&) const = default;
};

// These entry points reject invalid input with std::invalid_argument.
Proof prove(const Files&, const Power&, Limits = {});

// Pin states at entry to a fixture test. An absent bias means no pull.
struct PadState {
    std::string net, rail;
    unsigned mv;
    Drive owner;
    std::optional<bool> pull_up;
};
using PadStates = std::map<SwapPad, PadState>;
PadStates pad_states(const Files&, const Power&, Phase);

struct Solution;
class Transaction {
  public:
    const Files& before() const { return original; }
    const Files& after() const { return proposed; }
    // The host must own the revision. A stale revision cannot change.
    bool apply(Files& live) const;
    bool revert(Files& live) const;
    // Publish a new directory. The caller must reserve both names.
    void publish(const std::filesystem::path& destination) const;
    // Use Item 501 to publish the KiCad sheets and all pin files in one rename.
    // Supply its inverse approval to restore the original revision.
    SwapSchematicApproval publish_project(const std::filesystem::path& source_board,
                                          const std::filesystem::path& destination, const SwapSchematicApproval&,
                                          const SwapSchematicVerifier&) const;

  private:
    Files original, proposed;
    Transaction(Files a, Files b);
    friend Solution synthesize(const Files&, const Power&, Limits);
};

struct Solution {
    Proof proof;
    std::optional<Transaction> transaction;
    std::uint64_t escape_cost = 0;
};

Solution synthesize(const Files&, const Power&, Limits = {});

struct Sample {
    std::uint64_t time_ns;
    Frame digital;
    Voltages volts;
    std::map<std::string, double> shoot_through_ma;
    bool operator==(const Sample&) const = default;
};

// A local MCU or Verilator adapter reads the last voltages at the left edge.
// Return one drive per pad. After POR, the model can release an enabled output.
using Step = std::function<Outputs(std::uint64_t, const Frame&, const Voltages&)>;
struct Timing {
    unsigned quantum_ns = 100;
    std::array<unsigned, 4> ticks{16, 4, 4, 4};
    unsigned capacitance_pf = 20, driver_ohm = 25, pull_ohm = 10000;
};

struct Run {
    Proof proof;
    std::vector<Sample> samples;
    double peak_ma = 0;
    bool operator==(const Run&) const = default;
};

Run simulate(const Files&, const Power&, Timing = {}, Limits = {}, const Step& = {});

} // namespace kr::cosynth
