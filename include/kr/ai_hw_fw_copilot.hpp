// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::bringup {

struct Contact {
    std::string ref, pin;
    auto operator<=>(const Contact&) const = default;
};

struct Probe {
    double x_mm, y_mm;
    std::string layer; // Exposed surface, F.Cu or B.Cu.
    double pogo_diameter_mm = 0; // Zero for hand probes only.
};

struct Anchor {
    Contact contact;
    std::string net;
    Probe probe;
};

enum class Pull { none, up, down };
enum class Kind { other, power, ground, reset, clock, uart, i2c, spi, swd, jtag };

struct Pin {
    std::string net;
    std::optional<Probe> accessible = {};
    std::string port = {};   // MCU pad name, e.g. PA9
    std::string signal = {}; // Indexed logical function, e.g. USART1_TX
    std::string supply = {};
    bool drives_high = false, drives_low_at_boot = false, isolated_when_off = false;
    bool active_low = false;
    Pull bias = Pull::none; // Required firmware bias, distinct from fitted resistors.
};

struct Resistor {
    Contact terminal; // Signal end of the fitted pull.
    Contact other;
    double ohms;
};

struct Net {
    Kind kind = Kind::other;
    double min_pull_ohms = 0, max_pull_ohms = 0; // Bus-specific sink and rise-time bounds.
};

struct Rail {
    std::string net;
    Contact sense;
    std::optional<Contact> input; // Supply connector. Absent for derived rails.
    double min_v, nominal_v, max_v, ovp_v;
    double initial_a, limit_a, min_ground_ohms, max_ripple_v;
    bool switchable = false;
};

struct Board {
    std::map<std::string, std::string> fitted; // BOM ref -> exact part
    std::string mcu;
    Contact ground;
    std::map<std::string, Net> nets;
    std::map<Contact, Pin> pins;
    std::vector<Resistor> pulls;
    std::vector<Rail> rails; // Approved power-up order, including derived rails.
};

struct Function {
    unsigned af;
    std::set<std::string> dma = {}; // Fully qualified exclusive resources.
    // Exact Zephyr peripheral label from the indexed STM32 binding.
    // Without this evidence no pinctrl group may be emitted.
    std::string stm32_peripheral = {};
};

struct Pad {
    std::map<std::string, Function> functions;
    double max_v = 0; // Zero means unknown.
    std::optional<double> clamp_above_supply_v = {}; // Absent for a fixed absolute rating.
    std::optional<bool> strap_high = {};
};
using Database = std::map<std::string, std::map<std::string, Pad>>; // part -> port -> ratings

// One target MCU per invocation. Supply extracted, active configuration lines.
// Preserve blank lines for citations. Unsupported non-comment lines are unassessed.
// Accepted records: signal-gpios or pinctrl-0 (signal_port labels), PxN.Signal,
// #define SIGNAL_PIN, PINMUX(signal, port, ...), CONFIG_SIGNAL_PIN. Optional
// AF0..15, DMA resource, GPIO_ACTIVE_* and GPIO_PULL_* tokens follow the pin.
struct Firmware {
    std::string file, text;
};

struct Source {
    std::string file;
    unsigned line = 0;
};

enum class Severity { error, warning, unassessed };
struct Finding {
    std::string code;
    Severity severity;
    Contact contact;
    std::string net;
    Source source;
    std::string detail;
};

struct Assignment {
    Contact contact;
    std::string signal, port;
    unsigned af;
    Source source;
};

struct Patch {
    std::string file, snippet, diff;
};

struct PowerCheck {
    Rail bounds;
    Anchor sense, ground;
    std::optional<Anchor> input;
};

struct Report {
    std::vector<Finding> findings;
    std::vector<Assignment> verified;
    std::vector<Patch> patches;
    std::vector<PowerCheck> checklist;
};

std::optional<Anchor> resolve(const Board&, const Contact&, const std::string& net);
Report analyse(const Board&, const Database&, const std::vector<Firmware>&);

} // namespace kr::bringup
