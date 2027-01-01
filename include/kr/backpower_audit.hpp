// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pin_voltage_limits.hpp"
#include "kr/power_domain_backpower.hpp"
#include "kr/protection_audit.hpp"

namespace kr::backpower {

// Use the board nets and limits from check_pin_voltages in the shutdown state.
// The DC solver calculates the voltages. It does not use the static voltage bounds.
struct ShutdownPin {
    PinVoltageCheckResult check;
    // Supply the forward curve for each supply clamp at the selected temperature.
    double saturation_a = 0, ideality_times_thermal_v = 0;
};

struct Bus {
    std::string net;  // Net on the device side of the switch.
    std::vector<ShutdownPin> pins;
    Pull pull = Pull::unknown;
    double pull_ohm = 0, vil_v = 0;
    std::optional<mcu_cosim::Pin> controller;
    bool gated = false;  // Require proof of isolation from the controller to each pin.
};

struct Domain {
    std::string rail;
    double always_on_v = 0, por_assert_v = 0, off_load_ohm = 0;
    std::optional<double> discharge_ohm;
    std::vector<Bus> buses;
};

struct ControllerDrive {
    mcu_cosim::Sample sample;
    // A logic level cannot show if the MCU retained a pull-up.
    std::optional<double> retained_pull_ohm, drive_low_ohm;
};

struct ShutdownMode {
    std::string mode;
    // Supply one snapshot of all the controllers on this domain.
    std::vector<ControllerDrive> drives;
    std::optional<ProtectionStateReport> isolation;
};

// Call once for each independent switched rail. Results follow the input order.
// An incomplete mode gives backpower.unassessed. Other modes can still run.
std::vector<Result> audit_shutdown(const Domain& domain, std::span<const ShutdownMode> modes);

}  // namespace kr::backpower
