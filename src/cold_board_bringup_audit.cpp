// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cold_board_bringup_audit.hpp"

#include <algorithm>
#include <cmath>

namespace kr::bringup {
namespace {

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}

bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}

Withheld validate(const Assumptions& a) {
    if (!a.isolated_low_voltage_prototype) return Withheld::outside_scope;
    const auto& rail = a.rail;
    const auto& meter = a.meter;
    if (!rail.initial_v || !nonnegative(*rail.initial_v)) return Withheld::initial_charge;
    if (a.rebound) {
        const auto& b = *a.rebound;
        if (!b.main_initial_v || !b.secondary_initial_v ||
            !nonnegative(*b.main_initial_v) || !nonnegative(*b.secondary_initial_v))
            return Withheld::initial_charge;
        if (!positive(b.main_f) || !positive(b.secondary_f) || !positive(b.series_ohm))
            return Withheld::meter_or_load;
    }
    if (!positive(rail.bulk_f) || !rail.shunt_ohm || !nonnegative(*rail.shunt_ohm) ||
        (*rail.shunt_ohm == 0 && *rail.initial_v != 0) ||
        (rail.diode_v && (!positive(*rail.diode_v) || *rail.initial_v > *rail.diode_v)) ||
        !positive(meter.compliance_v) || !positive(meter.source_ohm) || !nonnegative(meter.error_v) ||
        !meter.burden_ohm || !nonnegative(*meter.burden_ohm) || !positive(a.reset_v) || a.startup.empty())
        return Withheld::meter_or_load;
    for (const auto& stage : a.startup)
        if (stage.name.find_first_not_of(" \t\r\n") == std::string::npos ||
            !nonnegative(stage.current_a) || !positive(stage.duration_s))
            return Withheld::meter_or_load;

    const auto& s = a.supply;
    if (!s.overshoot || !positive(s.overshoot->peak_multiple) || s.overshoot->peak_multiple < 1 ||
        !nonnegative(s.overshoot->duration_s) || s.overshoot->duration_s > s.pulse_s ||
        (s.overshoot->peak_multiple > 1 && s.overshoot->duration_s == 0))
        return Withheld::overshoot;
    if (!positive(s.voltage_v) || !nonnegative(s.lead_ohm) || !positive(s.max_setting_a) ||
        !positive(s.pulse_s) || !s.pulses || (s.response != Response::hiccup && s.pulses != 1))
        return Withheld::supply;
    switch (s.response) {
    case Response::constant_current:
    case Response::hiccup:
        if (s.foldback_fraction != 0) return Withheld::supply;
        break;
    case Response::foldback:
        if (!positive(s.foldback_fraction) || s.foldback_fraction > 1) return Withheld::supply;
        break;
    default: return Withheld::supply;
    }

    bool component = false, copper = false;
    for (const auto& r : a.series_path) {
        if (r.part.find_first_not_of(" \t\r\n") == std::string::npos || !nonnegative(r.resistance_ohm) ||
            !positive(r.peak_a) || !positive(r.i2t_a2s) || !positive(r.max_drop_v))
            return Withheld::ratings;
        if (r.element == Element::component) component = true;
        else if (r.element == Element::copper) copper = true;
        else return Withheld::ratings;
    }
    return component && copper ? Withheld::none : Withheld::ratings;
}

bool predict(const Assumptions& a, std::vector<Sample>& samples) {
    const auto& rail = a.rail;
    const auto& meter = a.meter;
    const double shunt = *rail.shunt_ohm;
    const double sum = meter.source_ohm + shunt;
    const double ratio = shunt / sum;
    const double final_v = meter.compliance_v * ratio;
    const double tau = meter.source_ohm * ratio * rail.bulk_f;
    if (shunt > 0 && (!positive(final_v) || !positive(tau))) return false;

    double share = 0, exchange_s = 0;
    if (a.rebound) {
        const auto& b = *a.rebound;
        share = b.secondary_f / (b.main_f + b.secondary_f);
        exchange_s = b.series_ohm * b.main_f * share;
        if (!positive(exchange_s) || share >= 1) return false;
    }
    for (double t : {0.1, 1.0, 5.0, 10.0}) {
        const double settled = shunt == 0 ? 1 : -std::expm1(-t / tau);
        auto reading = [&](bool forward) {
            const double initial = forward ? *rail.initial_v : -*rail.initial_v;
            double v = std::lerp(initial, final_v, settled);
            if (forward && rail.diode_v) v = std::min(v, *rail.diode_v);
            return Reading{v - meter.error_v, v + meter.error_v};
        };
        Sample sample{t, reading(true), reading(false), std::nullopt};
        if (!std::isfinite(sample.forward.low_v) || !std::isfinite(sample.forward.high_v) ||
            !std::isfinite(sample.reverse.low_v) || !std::isfinite(sample.reverse.high_v))
            return false;
        if (a.rebound) {
            const auto& b = *a.rebound;
            const double main = *b.main_initial_v, secondary = *b.secondary_initial_v;
            const double exchanged = -std::expm1(-t / exchange_s);
            sample.rebound = BankVoltages{std::lerp(main, secondary, share * exchanged),
                                          std::lerp(secondary, main, (1 - share) * exchanged)};
        }
        samples.push_back(sample);
    }
    return true;
}

bool intersect(const Assumptions& a, Limits& out) {
    const auto& s = a.supply;
    const auto& peak = *s.overshoot;
    const double hold = s.response == Response::foldback ? s.foldback_fraction : 1;
    // Count each retry. Give no credit for cooling between pulses.
    const double spike_s = peak.peak_multiple * peak.peak_multiple * peak.duration_s;
    out.fault_equivalent_s = s.pulses * (spike_s + hold * hold * (s.pulse_s - peak.duration_s));
    if (!positive(out.fault_equivalent_s)) return false;
    for (const auto& stage : a.startup) {
        if (stage.current_a > out.min_boot_a) {
            out.min_boot_a = stage.current_a;
            out.peak_stage = stage.name;
        }
        out.startup_a2s += stage.current_a * stage.current_a * stage.duration_s;
    }
    if (!positive(out.startup_a2s)) return false;

    out.max_safe_a = s.max_setting_a;
    out.limiting_parts.push_back({"Supply", Constraint::setting, s.max_setting_a});
    double resistance = s.lead_ohm;
    for (const auto& r : a.series_path) {
        resistance += r.resistance_ohm;
        auto limit = [&](Constraint c, double bound) {
            if (bound < out.max_safe_a) out.limiting_parts.clear();
            if (bound <= out.max_safe_a) {
                out.max_safe_a = bound;
                out.limiting_parts.push_back({r.part, c, bound});
            }
        };
        limit(Constraint::peak, r.peak_a / peak.peak_multiple);
        // A fault can follow the full startup sequence.
        const double remaining = std::max(0.0, r.i2t_a2s - out.startup_a2s);
        limit(Constraint::i2t, std::sqrt(remaining / out.fault_equivalent_s));
        if (r.resistance_ohm > 0)
            limit(Constraint::drop, r.max_drop_v / peak.peak_multiple / r.resistance_ohm);
    }

    auto path = [&](double ohm) {
        const double v = *a.rail.shunt_ohm == 0 ? 0 : s.voltage_v - out.min_boot_a * ohm;
        const bool reset = v < a.reset_v;
        return Path{v, reset, reset || out.min_boot_a > out.max_safe_a};
    };
    out.direct = path(resistance);
    out.with_ammeter = path(resistance + *a.meter.burden_ohm);
    return std::isfinite(out.direct.minimum_rail_v) && std::isfinite(out.with_ammeter.minimum_rail_v);
}

} // namespace

BenchSheet audit(const Assumptions& a) {
    BenchSheet sheet;
    sheet.assumptions = a;
    sheet.withheld = validate(a);
    if (sheet.withheld != Withheld::none) return sheet;
    Limits limits;
    if (!predict(a, sheet.readings) || !intersect(a, limits)) {
        sheet.readings.clear();
        sheet.withheld = Withheld::numeric_range;
        return sheet;
    }
    sheet.limits = limits;
    return sheet;
}

} // namespace kr::bringup
