// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/power_domain_backpower.hpp"

#include <compare>
#include <filesystem>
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
    std::optional<std::size_t> pad_index = {}; // Index in the current PCB snapshot.
};

struct Anchor {
    Contact contact;
    std::string net;
    Probe probe;
    std::string citation() const;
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
    bool open_drain = false;
};

struct Rail {
    std::string net;
    Contact sense;
    std::optional<Contact> input; // Supply connector. Absent for derived rails.
    double min_v, nominal_v, max_v, ovp_v;
    double initial_a, limit_a, min_ground_ohms, max_ripple_v;
    bool switchable = false;
    std::string requires_rail = {}; // This rail must be stable first.
};

struct Board {
    std::map<std::string, std::string> fitted; // BOM ref -> exact part
    std::string mcu;
    Contact ground;
    std::map<std::string, Net> nets;
    std::map<Contact, Pin> pins;
    std::vector<Resistor> pulls;
    std::vector<Rail> rails; // Approved power-up order, including derived rails.
    std::vector<backpower::OffState> off_states = {}; // Rated networks for Item 792.
};

struct Function {
    unsigned af;
    std::set<std::string> dma = {}; // Fully qualified exclusive resources.
    // Exact Zephyr peripheral label from the indexed STM32 binding.
    // Without this evidence no pinctrl group may be emitted.
    std::string stm32_peripheral = {};
    std::string zephyr_label = {}; // Exact pinctrl label for an existing group.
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

// Return the unique signal on this port in an active configuration file.
std::optional<std::string> configured_signal(const Firmware&, const std::string& port);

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

enum class PowerAction { resistance, supply, measure };
struct PowerStep {
    PowerAction action;
    std::size_t rail; // Index in Report::checklist.
    Anchor at;
    std::string instruction;
};

enum class Status { verified, error, unassessed };
struct Report {
    std::vector<Finding> findings;
    std::vector<Assignment> verified;
    std::vector<Patch> patches;
    std::vector<PowerCheck> checklist;
    std::vector<PowerStep> steps;
    std::vector<Patch> updates; // In-place previews. Each snippet is the complete new file.
    std::vector<backpower::Result> off_states;
    Status status() const;
};

std::optional<Anchor> resolve(const Board&, const Contact&, const std::string& net);
Report analyse(const Board&, const Database&, const std::vector<Firmware>&);

// Supply project-relative names. Only the listed local files are read.
struct Project {
    std::filesystem::path directory;
    std::string root_sheet, pcb_dsn;
    std::vector<std::string> child_sheets, firmware;
};
Report analyse_project(const Project&, Board intent, const Database&);

} // namespace kr::bringup
