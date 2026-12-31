// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/mlcc_charge.hpp"

#include <optional>
#include <string>
#include <vector>

namespace kr::gate_drive {

struct GateCharge {
    double gate_v, typical_c, maximum_c;
};

struct Bootstrap {
    std::string source;
    std::vector<GateCharge> gate_charge;
    double drive_v = 0, gate_test_v = 0, uvlo_v = 0, path_ohm = 0;
    // Explicit zero allowed. An absent value is unassessed.
    std::optional<double> diode_v, recovery_c, quiescent_a, leakage_a;
    double on_max_s = 0, off_min_s = -1, startup_low_s = -1;
    unsigned skipped_refreshes = 0; // Additional gate cycles per successful refill.
    // Guaranteed trickle at V_BS during high time, absent means no pump.
    std::optional<double> pump_a;
};
struct Balance {
    double gate_dip_v = 0, charge_c = 0, startup_min_v = 0, cyclic_min_v = 0, margin_v = 0;
    bool operator==(const Balance&) const = default;
};
struct BootstrapResult {
    bool assessed = false, starvation = false, uvlo = false;
    double biased_f = 0, refill_fraction = 0, startup_v = 0;
    Balance typical, maximum;
    std::vector<std::string> findings;
    bool operator==(const BootstrapResult&) const = default;
};

// Use the qualified differential capacitance frozen at V_DRV for the RC
// bound. The gate test voltage selects a characterized charge corner.
BootstrapResult bootstrap(const Bootstrap&, const MlccCharge* capacitor);

struct Coss {
    double v, farads;
};
struct Commutation {
    std::string source;
    std::vector<Coss> curve; // Two matched devices, piecewise linear from zero.
    double bus_v = 0, dead_s = 0;
    // Positive current removes charge from the switching node.
    std::optional<double> current_a;
    double diode_v = 0;
    std::optional<double> overlap_s, recovery_c;
    // Optional independent energy screen for a choke tied to the bus.
    std::optional<double> inductance_h;
};
struct ZvsResult {
    bool assessed = false, zero_voltage = false;
    double qoss_c = 0, eoss_j = 0, swing_j = 0, minimum_a = 0;
    std::optional<double> minimum_dead_s, energy_minimum_a, energy_residual_v;
    double residual_v = 0, dwell_s = 0, diode_j = 0, capacitive_j = 0, turn_on_j = 0;
    std::vector<std::string> findings;
    bool operator==(const ZvsResult&) const = default;
};

// The current bound assumes a constant commutating current. With a choke,
// take the larger of the timing and energy residuals. These are necessary
// conditions for ZVS and exclude resonant reversal after the first swing.
ZvsResult zvs(const Commutation&);

} // namespace kr::gate_drive
