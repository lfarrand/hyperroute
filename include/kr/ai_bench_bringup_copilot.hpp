// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::ai_bench {

enum class Fault { ShortedCap, OpenFeedback, ReversedDiode, CurrentLimited, ColdJoint };
enum class Quantity { DcVolts, TemperatureC, ContinuityOhms, ScopePeakVolts };
enum class Access { None, Top, Bottom, Both };
enum class Part { Supply, Resistor, Capacitor, Diode, Ldo, Subcircuit };

// SI units. A supported regulator uses feedback, transconductance,
// pass resistance and a hard output current limit. No fallback IC model.
struct LdoModel {
    std::string feedback;
    double reference_v, gain_a_per_v, pass_ohm, limit_a;
};
struct Component {
    std::string ref, a, b; // schematic nets, "0" is ground
    Part part;
    double value; // supply V, R, C or diode saturation current
    std::optional<LdoModel> model = {};
    double theta_ca = 0;  // case temperature rise per watt for R and LDO
    double ac_peak_v = 0; // small signal drive on a supply
};
struct Injection {
    Fault fault;
    std::string ref;
    double value = 0; // short/joint resistance or reduced current limit
};
struct Pad {
    std::string pad_ref, net;
    std::int64_t x_nm, y_nm;
    std::string layer;
    Access accessible_on_top_or_bottom;
    bool operator==(const Pad&) const = default;
};
struct Reading {
    Quantity quantity;
    std::string target; // net or pad, component ref for temperature
    double observed, sigma;
    double frequency_hz = 0; // scope peak at the driven frequency
};
struct Rating {
    Quantity quantity;
    std::string target; // BOM limit mapped to net/pad or component
    double absolute_max;
};
struct Circuit {
    std::vector<Component> components;
    std::vector<Pad> pads;
    std::vector<Rating> ratings;
    std::vector<Injection> candidates;
    double ambient_c = 25;
    double probe_resolution_v = 0.001;
};
struct Residual {
    Reading measurement;
    double simulated, error;
};
struct Hypothesis {
    Injection injection;
    double normalized_rms;
    std::vector<Residual> evidence;
    std::map<std::string, double> dc_volts;
    std::vector<std::string> exceeded_ratings;
};
struct NextProbe : Pad {
    std::vector<double> expected_if_fault_v; // in hypotheses order
    double information_bits;
};
enum class Status { Ranked, Abstained };
struct Diagnosis {
    Status status = Status::Abstained;
    std::string diagnostic;
    std::vector<Hypothesis> hypotheses;
    std::optional<NextProbe> next_probe;
    std::vector<std::string> observed_overstress;
};

// Continuity is an unpowered small test-current measurement to ground.
// Scope amplitude is small-signal peak, not a transient peak-to-peak value.
Diagnosis diagnose(const Circuit&, const std::vector<Reading>&);
} // namespace kr::ai_bench
