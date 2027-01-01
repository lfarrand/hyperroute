// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/hw_fw_fpga_cosynth.hpp"
#include "kr/test_program_gen.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr::scan {

struct Cell {
    std::string type, port, pin, function, safe, result;
    int control = -1, disable = -1;
};

struct Register {
    std::string entity;
    int length = 0, ir_length = 0;
    std::map<int, Cell> cells;
    std::map<std::string, std::string> modes; // Package pin to port mode.
    std::map<std::string, std::string> opcodes;
};

// Read one local entity. Preserve unknown cells for the mask check.
Register parse_bsdl(std::string_view text);

struct Device {
    std::string ref, bsdl;
};

struct Board {
    std::vector<Device> chain; // Start at TDO.
    cosynth::PadStates pads;
    std::set<std::string> powered;
    std::set<SwapPad> permit;              // Give the scan controller exclusive access.
    std::set<SwapPad> isolated;            // Independent physical disconnect at this pad.
    std::map<std::string, bool> clamps;    // Actuator net and required inactive level.
    std::vector<TestNetPair> differential; // Positive and negative AC paths.
    std::vector<TestContact> contacts;     // Fixed, high impedance ICT inputs.
};

// Bit zero is first on the wire. Include both instruction scans in the proof.
struct Scan {
    bool instruction;
    std::string tdi;
};

struct Failure {
    std::size_t scan, step;
    std::string net;
    SwapPad pin;
    std::string reason;
};

struct Probe {
    std::string net, site;
    std::size_t pin;
    bool high;
};

struct Witness {
    std::size_t capture, update; // Each intervening step is one SHIFT.
    std::string expected, mask;
    std::map<std::string, SwapPad> drivers;
    std::map<std::string, bool> levels; // Values held through CAPTURE and SHIFT.
    std::vector<Probe> probes;
    bool pulse = false;
};

struct Proof {
    std::optional<Failure> failure;
    std::vector<Witness> trace;
    std::size_t steps = 0;
    std::vector<std::string> accessible, excluded;
    std::size_t stuck_at = 0, bridges = 0; // Detected faults.
};

struct Program {
    std::vector<Scan> scans;
    Proof proof;
    std::string svf, stapl, json;
};

// Invalid board descriptions throw std::invalid_argument. A failed proof
// identifies the first unsafe transition. Only a complete proof permits export.
Proof check(const Board&, const std::vector<Scan>&);
Program generate(const Board&);

} // namespace kr::scan
