// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/support_circuit_audit.hpp"

#include <cmath>
#include <stdexcept>

namespace kr {
namespace {

double positive(double value) {
    if (!std::isfinite(value) || value <= 0)
        throw std::invalid_argument("Supply a finite positive circuit value.");
    return value;
}

bool drives_low(BusDrive drive) {
    switch (drive) {
    case BusDrive::release:
    case BusDrive::push_high: return false;
    case BusDrive::open_drain_low:
    case BusDrive::push_low: return true;
    default: throw std::invalid_argument("Specify both drive states.");
    }
}

}  // namespace

BusAudit audit_two_wire_bus(const TwoWireBus& b) {
    double limit_ns;
    switch (b.i2c_khz) {
    case 100: limit_ns = 1000; break;
    case 400: limit_ns = 300; break;
    case 1000: limit_ns = 120; break;
    default: throw std::invalid_argument("Select 100, 400 or 1000 kHz.");
    }
    const double ns_per_ohm = positive(0.8473e-3 * positive(b.capacitance_pf));
    BusAudit r;
    r.min_ohm = positive((b.supply_v - positive(b.low_max_v)) / positive(b.sink_a));
    r.max_ohm = positive(limit_ns / ns_per_ohm);
    r.rise_ns = positive(positive(b.pullup_ohm) * ns_per_ohm);
    for (const auto& phase : b.i3c_phases) {
        const bool controller_low = drives_low(phase.controller);
        const bool target_low = drives_low(phase.target);
        if ((controller_low && phase.target == BusDrive::push_high) ||
            (target_low && phase.controller == BusDrive::push_high))
            r.contention = true;
    }
    if (!b.i3c_phases.empty() && !b.legacy_target.has_value())
        throw std::invalid_argument("Specify whether the bus has a legacy target.");
    if (b.legacy_target.value_or(false)) {
        if (b.i3c_phases.empty()) throw std::invalid_argument("Supply the I3C drive states.");
        const double filter = positive(b.legacy_filter_ns);
        const double high = positive(b.longest_i3c_clock_high_ns);
        r.filter_incompatible = filter < 50 || high >= 50;
    }
    r.passed = b.pullup_ohm >= r.min_ohm && b.pullup_ohm <= r.max_ohm &&
               !r.contention && !r.filter_incompatible;
    return r;
}

OptocouplerAudit audit_optocoupler(const Optocoupler& p) {
    if (!(p.aging_loss >= 0.30 && p.aging_loss <= 0.50))
        throw std::invalid_argument("Specify an LED loss from 30% to 50%.");
    OptocouplerAudit r;
    r.aged_ctr = positive(p.min_ctr * (1 - p.aging_loss));
    r.available_a = positive(p.led_a * r.aged_ctr);
    r.required_a = positive((p.supply_v - positive(p.saturation_v)) / positive(p.pullup_ohm));
    r.margin_a = r.available_a - r.required_a;
    // The output rises from 10% to 90% in ln(9) time constants.
    r.rise_ns = positive(2.1972245773362196e-3 * p.pullup_ohm * positive(p.output_pf));
    r.saturated = r.margin_a > 0;
    r.rise_ok = r.rise_ns <= positive(p.max_rise_ns);
    r.passed = r.saturated && r.rise_ok;
    return r;
}

}  // namespace kr
