// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/power_domain_backpower.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace kr::backpower {
namespace {

bool positive(double x) {
    return x > 0 && std::isfinite(x) && std::isfinite(1 / x);
}
bool blank(const std::string& s) {
    return s.find_first_not_of(" \t\r\n\v\f") == std::string::npos;
}

bool valid(const OffState& s, const Line& l) {
    if (blank(l.net) || l.pins.empty() || !positive(l.vil_v) || l.vil_v >= s.always_on_v ||
        (l.pull != Pull::absent && (l.pull != Pull::always_on && l.pull != Pull::switched)) ||
        (l.pull != Pull::absent && !positive(l.pull_ohm)) ||
        (l.retained_pull_ohm && !positive(*l.retained_pull_ohm)) ||
        (l.drive_low_ohm && !positive(*l.drive_low_ohm)))
        return false;
    if (!l.mcu) return !l.retained_pull_ohm && !l.drive_low_ohm;
    using D = mcu_cosim::Direction;
    const auto& m = *l.mcu;
    if (m.mode != s.mode || blank(m.pin.device_ref) || blank(m.pin.resolved_pin)) return false;
    if (m.direction == D::Input || (m.direction == D::OpenDrain && m.high)) return !l.drive_low_ohm;
    if (m.direction == D::OpenDrain || m.direction == D::PushPull)
        return !m.high && l.drive_low_ohm.has_value();
    return false;
}

bool rated(const Pin& p) {
    return !blank(p.name) && !blank(p.datasheet) && positive(p.maximum_v) &&
           (p.rating == Rating::fixed_voltage ||
            (p.rating == Rating::supply_relative && positive(p.saturation_a) &&
             positive(p.ideality_times_thermal_v)));
}

struct Node {
    double bus, clamp, supply, into_rail;
};

// Each line KCL is monotone at fixed rail voltage. An open FET separates
// the MCU and live pull from the switched pins and any local pull.
Node solve_line(const Line& l, double live, double rail) {
    const double up = (l.pull == Pull::always_on ? 1 / l.pull_ohm : 0) +
                      (l.retained_pull_ohm ? 1 / *l.retained_pull_ohm : 0);
    const double down = l.drive_low_ohm ? 1 / *l.drive_low_ohm : 0;
    const double local = !l.isolated && l.pull == Pull::switched ? 1 / l.pull_ohm : 0;
    const double total = up + down + local;
    if (total == 0) return {};
    const double open = (down == 0 && local == 0) ? live : (up * live + local * rail) / total;
    auto current = [&](double bus) {
        double sum = 0;
        for (const auto& p : l.pins)
            if (p.rating == Rating::supply_relative)
                sum += p.saturation_a * std::expm1((bus - rail) / p.ideality_times_thermal_v);
        return sum;
    };
    double bus = open, clamp = 0;
    if (!l.isolated && open > rail && current(open) > 0) {
        double lo = rail, hi = open;
        for (int i = 0; i < 64; ++i) {
            const double mid = std::midpoint(lo, hi);
            if (current(mid) > (open - mid) * total)
                hi = mid;
            else
                lo = mid;
        }
        bus = std::midpoint(lo, hi);
        clamp = current(bus);
    }
    return {bus, clamp, up * (live - bus), clamp + local * (bus - rail)};
}

Result solve(const OffState& s) {
    Result out;
    out.mode = s.mode;
    out.rail = s.rail;
    auto refuse = [&](const std::string& subject) {
        out.findings.push_back({"backpower.unassessed", subject, {"Supply rated pin and network data"}});
    };
    if (blank(s.mode) || blank(s.rail) || s.lines.empty() || !positive(s.always_on_v) ||
        !positive(s.off_load_ohm) || !positive(s.por_assert_v) ||
        (s.discharge_ohm && !positive(*s.discharge_ohm)))
        refuse(s.rail);
    std::set<std::string> nets, pins;
    for (const auto& l : s.lines) {
        if (!valid(s, l) || !nets.insert(l.net).second) refuse(l.net);
        for (const auto& p : l.pins)
            if (!rated(p) || !pins.insert(p.name).second) refuse(p.name);
    }
    if (!out.findings.empty()) return out;

    const double discharge = s.discharge_ohm ? 1 / *s.discharge_ohm : 0;
    auto residual = [&](double rail) {
        double sum = -rail * (discharge + 1 / s.off_load_ohm);
        for (const auto& l : s.lines)
            sum += solve_line(l, s.always_on_v, rail).into_rail;
        return sum;
    };
    // The passive branches inject less current as the common rail rises.
    double lo = 0, hi = s.always_on_v;
    if (residual(0) == 0) hi = 0;
    for (int i = 0; i < 64; ++i) {
        const double mid = std::midpoint(lo, hi);
        if (residual(mid) > 0)
            lo = mid;
        else
            hi = mid;
    }
    out.rail_v = std::midpoint(lo, hi);
    out.por_margin_v = s.por_assert_v - out.rail_v;
    out.discharge_a = out.rail_v * discharge;
    const std::vector<std::string> fixes = {"Move pulls to the switched rail and disable retained pulls",
                                            "Gate the bus with the rail enable",
                                            "Use power-off tolerant pins"};
    for (const auto& l : s.lines) {
        const auto n = solve_line(l, s.always_on_v, out.rail_v);
        out.lines.push_back({l.net, n.bus, n.clamp, n.supply});
        out.battery_a += n.supply;
        if (l.drive_low_ohm && n.supply > 0)
            out.findings.push_back(
                {"backpower.drive_low_short", l.net, {"Release the MCU output", fixes.front()}});
        else if (n.supply > 0 && n.bus <= l.vil_v)
            out.findings.push_back({"backpower.bus_held_low", l.net, fixes});
        for (const auto& p : l.pins) {
            const double max_v = p.maximum_v + (p.rating == Rating::supply_relative ? out.rail_v : 0);
            if (!l.isolated && n.bus > max_v)
                out.findings.push_back({"backpower.abs_max_exceeded", p.name, fixes});
        }
    }
    if (!(out.battery_a >= 0) || !std::isfinite(out.battery_a) || !std::isfinite(out.discharge_a) ||
        !(std::abs(residual(out.rail_v)) <= 1e-9 * std::max(out.battery_a, 1e-12))) {
        refuse(s.rail);
        return out;
    }
    if (out.discharge_a > 0) out.findings.push_back({"backpower.discharge_leak", s.rail, fixes});
    if (out.por_margin_v <= 0) out.findings.push_back({"backpower.reset_hold_prevented", s.rail, fixes});
    out.assessed = true;
    return out;
}

} // namespace

std::vector<Result> audit(std::span<const OffState> states) {
    std::vector<Result> results;
    if (states.empty()) return {solve({})};
    for (const auto& state : states)
        results.push_back(solve(state));
    return results;
}

} // namespace kr::backpower
