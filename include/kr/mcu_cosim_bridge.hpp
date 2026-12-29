// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace kr::mcu_cosim {

using Count = std::uint64_t;
enum class Status { Pass, Fail, Unassessed, Unavailable };

struct Identity {
    std::string build_id, board_revision, device_mpn, variant_id;
    bool operator==(const Identity&) const = default;
};

// The address window selects the bank independently of its budget, so a link
// past the device limit can still be attributed to the right bank.
struct Region {
    std::string name;
    Count origin = 0, window_bytes = 0;
    std::optional<Count> limit_bytes, used_bytes;
};

struct Manifest {
    Identity identity;
    std::string firmware_sha256;
    std::vector<Region> regions;
};

struct Budget {
    std::string name;
    Status status = Status::Unassessed;
    std::optional<Count> used_bytes, limit_bytes, headroom_bytes, overflow_bytes;
};

struct MemoryResult {
    Identity identity;
    std::string firmware_sha256;
    Status status = Status::Unassessed;
    std::string reason;
    std::vector<Budget> regions;
};

std::optional<Manifest> parse_manifest(std::string_view json, std::string& error);
MemoryResult verify_memory(const Manifest& manifest);
// Supplying an image always requires a valid ELF file and matching digest.
MemoryResult verify_elf(const Manifest& manifest, std::string_view image);

enum class Direction { Input, PushPull, OpenDrain, Analog };
struct Pin {
    std::string device_ref, resolved_pin;
    auto operator<=>(const Pin&) const = default;
};
struct PinFact {
    Pin pin;
    std::string net_name;
    bool fitted = true, input_only = false, rail = false, floating = false;
    std::string function;
};
struct Assignment {
    Pin pin;
    Direction direction = Direction::Input;
    std::string function;
    bool required = true;
};
struct Firmware {
    Identity identity;
    std::vector<Assignment> assignments;
};
struct Sample {
    Count timestamp_us = 0;
    std::string mode;
    Pin pin;
    Direction direction = Direction::Input;
    bool high = false;
};
struct Trace {
    Identity identity;
    std::vector<Sample> samples;
};
struct Expectation {
    std::string mode;
    Pin pin;
    Direction direction = Direction::Input;
    bool high = false;
};
struct Bootstrap {
    Pin reset, strap;
    bool reset_active_high = false, strap_high = true;
    Count setup_us = 0, release_by_us = 0;
};
struct Latch {
    Pin signal, reset;
    bool reset_active_high = false;
};
struct Board {
    Identity identity;
    std::vector<PinFact> pins;
    std::vector<std::string> required_modes;
    std::vector<Expectation> expectations;
    std::optional<Bootstrap> bootstrap;
    std::optional<Latch> active_high_latch;
};
struct Finding {
    std::string variant_id;
    Pin pin;
    std::string net_name;
    std::optional<Count> timestamp_us;
    std::string mode, expected, observed;
};
struct PinResult {
    Identity identity;
    Status mux = Status::Unassessed, trace = Status::Unassessed;
    std::string reason;
    std::vector<Finding> conflicts;
    std::optional<Finding> first_divergence;
    std::vector<std::string> observed, missing, failed, unverified;
};

inline constexpr std::size_t max_samples = 1'000'000;
PinResult verify_pins(const Board& board, const Firmware& firmware, const Trace& trace);

// Step zero is the fault onset. The plant sees the previous MCU output.
// The emulator must echo the step and virtual time, including on step zero.
struct Registers {
    std::uint32_t gpio = 0, adc = 0, pwm = 0, dac = 0;
};
struct Step {
    Count step_index = 0, virtual_time_us = 0;
    Registers registers;
};
struct Reply {
    Step output;
    bool latched = false;
    std::string unmodeled_peripheral;
};
using Plant = std::function<Registers(Count, const Registers&)>;
using Emulator = std::function<std::optional<Reply>(const Step&)>;

struct Scenario {
    Identity identity;
    Count period_us = 0, steps = 0, max_trip_time_us = 0;
    std::vector<std::string> unmodeled_peripherals;
};
struct Simulation {
    Identity identity;
    Status status = Status::Unassessed;
    std::string reason;
    Count max_trip_time_us = 0, steps_run = 0;
    std::optional<Count> trip_time_us;
};
Simulation simulate(const Scenario& scenario, const Plant& plant, const Emulator& emulator);
// Trusted local adapter only, never a path from imported data. Windows starts
// a capability-free AppContainer. POSIX runs an absolute executable in its own
// process group with a minimal environment and the caller's privileges. Each
// POSIX exchange and shutdown has a two-second I/O deadline. After stdin EOF
// the adapter must exit successfully without writing additional output.
// One line per step, decimal: index time_us gpio adc pwm dac. Reply appends
// latch (0/1) and peripheral ("-" if fully modeled). Flush after every line.
// The reply, including its newline, must fit in 256 bytes.
// Cancellation interrupts blocked pipe I/O and yields Unavailable. A new
// adapter is needed for each scenario. No real-time deadline scores a trip.
Emulator isolated_emulator(const std::filesystem::path& adapter, std::stop_token cancel = {});

struct Scorecard {
    MemoryResult memory;
    PinResult pins;
    Simulation simulation;
    Status overall() const;
};
std::string to_json(const Scorecard& report);
std::string to_html(const Scorecard& report);

}  // namespace kr::mcu_cosim
