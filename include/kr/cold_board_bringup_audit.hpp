// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace kr::bringup {

struct ColdRail {
    double bulk_f = 0;
    std::optional<double> shunt_ohm; // Zero means a hard short.
    std::optional<double> initial_v;
    std::optional<double> diode_v; // No value means no forward clamp.
    bool operator==(const ColdRail&) const = default;
};

struct Meter {
    double compliance_v = 0, source_ohm = 0, error_v = -1;
    std::optional<double> burden_ohm;
    bool operator==(const Meter&) const = default;
};

// The bleed load and the meter are disconnected at time zero.
// Only the series resistor connects the two capacitor banks.
struct Rebound {
    double main_f = 0, secondary_f = 0, series_ohm = 0;
    std::optional<double> main_initial_v, secondary_initial_v;
    bool operator==(const Rebound&) const = default;
};

enum class Response { unknown, constant_current, foldback, hiccup };
struct Overshoot {
    double peak_multiple = 0, duration_s = 0; // Per pulse. Include the set current.
    bool operator==(const Overshoot&) const = default;
};

struct Supply {
    double voltage_v = 0, lead_ohm = -1, max_setting_a = 0;
    Response response = Response::unknown;
    std::optional<Overshoot> overshoot;
    // Bound the total fault exposure up to external cutoff. Include the first pulse.
    double pulse_s = 0;
    unsigned pulses = 0;
    double foldback_fraction = 0; // Applies after overshoot in foldback mode only.
    bool operator==(const Supply&) const = default;
};

struct Stage {
    std::string name;
    double current_a = 0, duration_s = 0; // Total demand. Include capacitor inrush.
    bool operator==(const Stage&) const = default;
};

enum class Element { unknown, component, copper };
struct Rating {
    std::string part;
    Element element = Element::unknown;
    double resistance_ohm = -1, peak_a = 0, i2t_a2s = 0, max_drop_v = 0;
    bool operator==(const Rating&) const = default;
};

struct Assumptions {
    bool isolated_low_voltage_prototype = false;
    ColdRail rail;
    Meter meter;
    std::optional<Rebound> rebound;
    Supply supply;
    double reset_v = 0;
    std::vector<Stage> startup;
    std::vector<Rating> series_path;
    bool operator==(const Assumptions&) const = default;
};

struct Reading {
    double low_v, high_v; // Voltage at the red probe relative to the black probe.
    bool operator==(const Reading&) const = default;
};
struct BankVoltages {
    double main_v, secondary_v;
    bool operator==(const BankVoltages&) const = default;
};
struct Sample {
    double time_s;
    Reading forward, reverse; // Start each test from the same initial charge.
    std::optional<BankVoltages> rebound;
    bool operator==(const Sample&) const = default;
};

enum class Constraint { setting, peak, i2t, drop };
struct Bound {
    std::string part;
    Constraint constraint;
    double max_setting_a;
    bool operator==(const Bound&) const = default;
};
struct Path {
    double minimum_rail_v;
    bool brownout;
    bool empty_intersection;
    bool operator==(const Path&) const = default;
};
struct Limits {
    std::string peak_stage;
    double min_boot_a = 0, max_safe_a = 0, startup_a2s = 0;
    double fault_equivalent_s = 0; // Multiply by the squared setting to get fault I²t.
    std::vector<Bound> limiting_parts;
    Path direct{}, with_ammeter{};
    bool operator==(const Limits&) const = default;
};

enum class Withheld { none, outside_scope, initial_charge, meter_or_load, overshoot,
                      supply, ratings, numeric_range };
struct BenchSheet {
    static constexpr const char* scope = "Isolated low-voltage prototypes only. No power-on authorization.";
    static constexpr bool power_on_authorized = false;
    Assumptions assumptions;
    std::vector<Sample> readings;
    Withheld withheld = Withheld::none;
    std::optional<Limits> limits; // Absent if the data cannot bound the interval.
    bool operator==(const BenchSheet&) const = default;
};

[[nodiscard]] BenchSheet audit(const Assumptions&);

} // namespace kr::bringup
