// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_macromodel.hpp"

#include <span>

namespace kr {

struct GateSetting {
    double rg_on_ohm, rg_off_ohm;
    double snubber_ohm = 0, snubber_f = 0;  // Series RC across the low switch, or both zero.
};

struct StressBounds {
    double low = 0, high = 0;  // Equal endpoints select one value.
};

struct SwitchingSweep {
    // Local SPICE text. Supply one N-channel VDMOS .model and one linear
    // .subckt with pins command, output, source. The command is 0 or 1 V.
    std::string mosfet, driver;
    double v_ds_max = 0, f_sw_hz = 0, load_a = 0;
    double coss_f = 0;  // Additional series-RC branch on each FET.
    StressBounds damping_ohm, package_h, bus_v;
    double dead_time_s = 40e-9, on_time_s = 120e-9, step_s = 50e-12;
    std::vector<GateSetting> settings;
};

struct StressCorner {
    double damping_ohm = 0, package_h = 0, bus_v = 0;
    double v_ds_peak = 0, margin_v = 0, dead_time_margin_s = 0, switching_loss_w = 0;
    std::optional<double> ringing_hz;
    bool clamped = false;
};

// Grade a complete setting from its signed voltage and time margins.
std::string switching_stress_verdict(std::span<const StressCorner> corners);

struct StressPoint {
    GateSetting gate;
    std::vector<StressCorner> corners;
    StressBounds peak_v, loss_w;
    std::string verdict;
    bool pareto = false;  // Non-dominated worst-case peak and loss, excluding clamps.
};

struct SwitchingReport {
    std::vector<StressPoint> points;
    std::string json, html;
};

// Field ports in order: supply loop, high gate and (optionally) low gate.
// Orient each from supply or driver to device. Use separate terminal pairs.
// Throws on bad input, solver failure or incomplete switching. No partial verdict.
SwitchingReport sweep_switching_stress(std::string_view pcb, const Em3dCutout& cutout,
                                       const Em3dModelRequest& field, const SwitchingSweep& sweep);

}  // namespace kr
