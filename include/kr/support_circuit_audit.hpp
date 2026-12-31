// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <vector>

namespace kr {

// Use the worst simultaneous drive states on one wire for each I3C phase.
enum class BusDrive { unknown, release, open_drain_low, push_low, push_high };
struct I3cPhase {
    BusDrive controller{}, target{};
};

struct TwoWireBus {
    double supply_v{}, low_max_v{}, sink_a{}, capacitance_pf{}, pullup_ohm{};
    unsigned i2c_khz{};
    // Leave this list empty for I2C alone.
    std::vector<I3cPhase> i3c_phases{};
    std::optional<bool> legacy_target{};  // Specify this for I3C.
    double legacy_filter_ns{}, longest_i3c_clock_high_ns{};
};

struct BusAudit {
    double min_ohm{}, max_ohm{}, rise_ns{};
    bool contention{}, filter_incompatible{}, passed{};
};

struct Optocoupler {
    double led_a{}, min_ctr{}, aging_loss{};  // Use ratios at the worst operating temperature.
    double supply_v{}, saturation_v{}, pullup_ohm{}, output_pf{}, max_rise_ns{};
};

struct OptocouplerAudit {
    double aged_ctr{}, available_a{}, required_a{}, margin_a{}, rise_ns{};
    bool saturated{}, rise_ok{}, passed{};
};

// Both checks throw std::invalid_argument for missing or invalid data.
BusAudit audit_two_wire_bus(const TwoWireBus& bus);
OptocouplerAudit audit_optocoupler(const Optocoupler& part);

}  // namespace kr
