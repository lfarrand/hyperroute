// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {

// Split the copper at each pad and junction. Use a unique node name at each split.
struct VariantTrace {
    std::string from, to;
    std::int64_t length_um;
    bool operator==(const VariantTrace&) const = default;
};

struct VariantLink {
    std::string reference, from, to;
};

enum class VariantFunction { pull_up, regulator_feedback, opamp_feedback, termination, jumpers, pass_fet };

// Give the worst case gate and source voltages for an N-channel device.
struct PassFetBias {
    int gate_min_mv, source_max_mv, threshold_max_mv;
    // Leave the path empty for a fixed gate supply.
    std::vector<std::string> gate_path = {};
};

struct VariantCircuit {
    std::string name;
    VariantFunction function;
    std::vector<std::string> members;
    // Give the nodes in path order. Include the sense node for a divider.
    std::vector<std::string> path = {};
    std::optional<PassFetBias> bias = {};
};

struct VariantStub {
    std::string reference, pad, junction;
    std::int64_t length_um;
    bool operator==(const VariantStub&) const = default;
};

struct VariantFitDecision {
    std::string reference, object_id, source;
    bool dnp, baseline_dnp;
    std::vector<VariantStub> stubs;
};

enum class CircuitCondition { intact, open, shorted, jumper_conflict, insufficient_bias, unknown_bias };

struct VariantCell {
    std::string name;
    VariantFunction function;
    CircuitCondition condition;
    bool changed;
    std::vector<VariantFitDecision> decisions;
};

struct VariantCircuitRow {
    std::string variant;
    std::vector<VariantTrace> retained_copper;
    // Add these edges to the copper graph to get the fitted electrical graph.
    std::vector<VariantLink> fitted_links;
    std::vector<VariantStub> open_stubs;
    std::vector<VariantCell> cells;
};

// The first assembly is the baseline. Reject ambiguous or incomplete input.
std::vector<VariantCircuitRow> compare_variant_circuits(std::span<const AssemblyVariantReport> assemblies,
    std::span<const VariantTrace> copper, std::span<const VariantLink> links,
    std::span<const VariantCircuit> circuits);

struct I2cTarget {
    std::string reference;
    int reset_address, final_address;
    std::vector<int> writable = {};
    std::string enable = {}, reset = {}; // Empty names indicate fixed inputs.
    int channel = 0; // Zero identifies the main bus.
    bool volatile_address = true;
};

using I2cAddresses = std::map<std::string, int>;

struct I2cReset {
    std::vector<std::string> enabled = {}, asserted = {};
    std::optional<int> mux_channel = {}; // Zero disconnects all channels.
    I2cAddresses prior_addresses = {};
    std::vector<std::string> brownout = {};
};

struct I2cStartup {
    std::vector<I2cTarget> targets;
    std::vector<I2cReset> resets;
    std::optional<int> mux_address = {};
    // Each map gives one allowed set of reset address overrides.
    std::vector<I2cAddresses> straps = {{}};
};

enum class I2cOperation { enable, reset, select, write, brownout };

struct I2cStep {
    I2cOperation operation;
    std::string subject; // GPIO name or target reference. Leave this empty for a mux command.
    int value;
    int address = 0; // Bus address before a write or mux command.
    bool operator==(const I2cStep&) const = default;
};

enum class I2cOutcome { feasible, infeasible, inconclusive };
enum class I2cStop { verified, no_sequence, budget_exhausted, invalid_input, unknown_mux, rejected };

struct I2cResult {
    I2cOutcome outcome = I2cOutcome::inconclusive;
    I2cStop stop = I2cStop::invalid_input;
    std::size_t expansions = 0;
    I2cAddresses strap;
    std::vector<I2cStep> sequence;
    // One address map per reset state after a legal replay.
    std::vector<I2cAddresses> addresses;
    bool operator==(const I2cResult&) const = default;
};

I2cResult replay_i2c_startup(const I2cStartup& bus, const I2cAddresses& strap, std::span<const I2cStep> sequence);
I2cResult solve_i2c_startup(const I2cStartup& bus, std::size_t expansion_budget);

} // namespace kr
