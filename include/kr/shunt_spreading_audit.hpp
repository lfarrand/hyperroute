// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/shunt_spreading_sense.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace kr {
struct KiCadPcb;

enum class ShuntIssue {
    none,
    missing_copper_weight,
    missing_pour,
    invalid_entry,
    invalid_geometry_or_mesh,
    incomplete_chain,
    incomplete_window
};

struct ShuntTapBudget {
    ShuntPoint positive, negative;
    ShuntReading ambient, hot;
    double pickup_ohm, drift_ohm;
    SenseBudget ambient_budget, hot_budget;
    bool non_equipotential;
    // These limits include both temperatures, ADC settling and the PWM window.
    bool raw_trip_ok, zeroed_trip_ok, calibrated_trip_ok;
};

struct ShuntSpreadingAudit {
    ShuntIssue issue = ShuntIssue::invalid_geometry_or_mesh;
    PwmWindow window;
    std::vector<ShuntTapBudget> taps;

    bool unassessed() const { return issue != ShuntIssue::none; }
};

// Pair the positive and negative taps by index. Calibrate at ambient temperature.
// The budget uses the declared current as the overcurrent trip point.
ShuntSpreadingAudit audit_shunt_spreading(const ShuntFixture& fixture, const SenseChain& chain,
                                         const LowSidePwm& pwm);

struct ShuntBoardTap {
    std::string pad;  // REF:PIN
    // Index of the last straight sense trace in KiCadPcb::segments.
    std::size_t segment = static_cast<std::size_t>(-1);
};

// Use KiCad board coordinates in um. Supply the foil weight, power copper
// (pours or traces), feed, solids and alloy. Leave pads and taps empty.
// Each trace must cross into the power copper on the pad layer at one end.
// Use explicit ShuntPoint values for vias and contacts above the foil.
ShuntSpreadingAudit audit_shunt_spreading_kicad(const KiCadPcb& pcb, ShuntFixture fixture,
                                               const ShuntBoardTap& positive, const ShuntBoardTap& negative,
                                               const SenseChain& chain, const LowSidePwm& pwm);
}  // namespace kr
