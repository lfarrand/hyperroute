// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/ai_design_intent_contract.hpp"
#include "kr/ai_ghost_diff_preview.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::power_tree {

struct Ends {
    int low, high; // Independent endpoint choices. Equal values specify a fixed part.
    bool operator==(const Ends&) const = default;
};

struct Gate {
    std::size_t rail;
    int delay_us = 0; // Time after PGOOD.
    bool operator==(const Gate&) const = default;
};

struct Rail {
    std::string net;
    int nominal_mv;
    Ends rise_mv, fall_mv; // Voltage change per clock period.
    int uv_off_mv, uv_on_mv, ov_return_mv, ov_trip_mv;
    std::vector<Gate> enable{};
    int load_nf = 1000, bleed_ohm = 0;
    bool operator==(const Rail&) const = default;
};

struct Clamp {
    std::size_t io, core;
    int limit_mv, series_ohm;
    bool isolate_below_uv = false;
    bool operator==(const Clamp&) const = default;
};

struct Reset {
    std::vector<std::size_t> sense, required;
    Ends hold_ticks;
    std::optional<std::size_t> parent{}; // Index of an upstream reset.
    // After a loss of PGOOD, wait for discharge on the first sense input.
    std::optional<int> rearm_mv{};
    bool operator==(const Reset&) const = default;
};

enum class Event { Dip, Surge, Short, Loss };
struct Fault {
    Event kind;
    std::size_t rail;
    int start, end, target_mv = 0; // Clock edges. The end is exclusive.
    bool operator==(const Fault&) const = default;
};

struct Tree {
    int tick_us, on_ticks, off_ticks;
    std::vector<Rail> rails;
    std::vector<Clamp> clamps;
    std::vector<Reset> resets;
    // The checker adds a normal cycle before these fault cycles.
    std::vector<std::vector<Fault>> scenarios{};
    bool operator==(const Tree&) const = default;
};

struct Limits {
    std::uint64_t nodes = 100000;
    int steps = 512;
    std::size_t threads = 1, candidates = 4;
};

enum class Verdict { Unknown, Counterexample, VerifiedSafe };
enum class Confirmation { Inapplicable, Unconfirmed, Confirmed };
enum class Hazard { BackPower, Order, EarlyReset, Deadlock, Shutdown };

struct Violation {
    Hazard hazard;
    std::size_t index; // Deadlock indices list the resets first, then the rails.
    int tick;          // Right edge of the interval. See the witness for the peak time.
    bool operator==(const Violation&) const = default;
};

struct Sample {
    std::vector<int> mv, good_since, timer;
    std::vector<bool> latched, released;
    bool operator==(const Sample&) const = default;
};

struct Witness {
    std::size_t scenario = 0;
    std::vector<Fault> events;
    std::vector<int> rise_mv, fall_mv, hold_ticks;
    std::vector<Sample> samples;
    std::vector<Violation> violations;
    std::string deck;
    double peak_delta_mv = 0, peak_us = 0, peak_ma = 0;
    // Native clock samples. Each row gives the rails, then the POR timers.
    std::vector<std::vector<double>> waveform;
    bool operator==(const Witness&) const = default;
};

struct Report {
    Verdict verdict = Verdict::Unknown;
    Confirmation spice = Confirmation::Inapplicable;
    std::uint64_t nodes = 0, traces = 0, confirmed = 0;
    std::string diagnostic;
    std::optional<Witness> witness;
    bool operator==(const Report&) const = default;
};

// Check every min_sequence_us pin. The object format is BEFORE:AFTER.
Report check(const Tree&, const ai_design::IntentContract&, Limits = {});

struct Proposal {
    Tree candidate;
    Report proof;
    std::string revision_sha256, intent_sha256;
    std::vector<int> delay_nf; // Minimum capacitance per reset at 1 mA and 1 V.
    static constexpr bool requires_approval = true;
};

// The host owns the copy, DRC and approval.
std::optional<Proposal> synthesize(const Tree&, const ai_design::IntentContract&, const ai_design::Revision&,
                                   Limits = {});

// Extract the tree from the private schematic copy before Ghost Fix review.
using ExtractTree = std::function<Tree(std::string_view)>;
std::optional<GhostEdit> for_review(const Proposal&, const ai_design::Revision&, const GhostDesign&,
                                    const ai_design::IntentContract&, std::string replacement, const ExtractTree&,
                                    Limits = {});

} // namespace kr::power_tree
