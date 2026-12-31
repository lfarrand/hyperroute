// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bootstrap_zvs_audit.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace kr::gate_drive {
namespace {

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool supplied(std::optional<double> x) {
    return x && std::isfinite(*x) && *x >= 0;
}
bool blank(const std::string& s) {
    return s.find_first_not_of(" \t\r\n\v\f") == std::string::npos;
}

template <class R> R refuse(const char* code) {
    R r;
    r.findings.emplace_back(code);
    return r;
}

std::optional<GateCharge> charge(const Bootstrap& b) {
    const auto& curve = b.gate_charge;
    if (curve.size() < 2 || !positive(b.gate_test_v) || b.gate_test_v < curve.front().gate_v ||
        b.gate_test_v > curve.back().gate_v)
        return {};
    std::optional<GateCharge> q;
    for (size_t i = 0; i < curve.size(); ++i) {
        const auto p = curve[i];
        if (!supplied(p.gate_v) || !supplied(p.typical_c) || !supplied(p.maximum_c) ||
            p.maximum_c < p.typical_c || (p.gate_v > 0 && p.typical_c == 0))
            return {};
        if (i == 0) continue;
        const auto a = curve[i - 1];
        if (p.gate_v <= a.gate_v || p.typical_c < a.typical_c || p.maximum_c < a.maximum_c) return {};
        if (!q && b.gate_test_v <= p.gate_v) {
            const double t = (b.gate_test_v - a.gate_v) / (p.gate_v - a.gate_v);
            q = GateCharge{b.gate_test_v, std::lerp(a.typical_c, p.typical_c, t),
                           std::lerp(a.maximum_c, p.maximum_c, t)};
        }
    }
    return q;
}

struct Integrals {
    double q = 0, e = 0;
};

// Exact antiderivatives of C(v) and v*C(v) on each clipped linear segment.
Integrals integrate(const std::vector<Coss>& c, double v) {
    Integrals sum;
    for (size_t i = 1; i < c.size() && c[i - 1].v < v; ++i) {
        const auto a = c[i - 1], b = c[i];
        const double h = std::min(b.v, v) - a.v;
        const double end = std::lerp(a.farads, b.farads, h / (b.v - a.v));
        const double dq = h * std::midpoint(a.farads, end);
        sum.q += dq;
        sum.e += a.v * dq + h * h * (a.farads / 6 + end / 3);
    }
    return sum;
}

template <class F> double invert(double limit, double target, F f) {
    double lo = 0, hi = limit;
    for (int i = 0; i < 64; ++i) {
        const double mid = std::midpoint(lo, hi);
        if (f(mid) < target)
            lo = mid;
        else
            hi = mid;
    }
    return std::midpoint(lo, hi);
}

} // namespace

BootstrapResult bootstrap(const Bootstrap& b, const MlccCharge* cap) {
    const auto q = charge(b);
    auto unknown = [] { return refuse<BootstrapResult>("bootstrap.unassessed"); };
    if (!cap || !q || blank(b.source) || !positive(b.drive_v) || !positive(b.uvlo_v) ||
        !positive(b.path_ohm) || !supplied(b.diode_v) || *b.diode_v >= b.drive_v ||
        !supplied(b.recovery_c) || !supplied(b.quiescent_a) || !supplied(b.leakage_a) ||
        !positive(b.on_max_s) || !supplied(b.off_min_s) || !supplied(b.startup_low_s) ||
        (b.pump_a && !positive(*b.pump_a)))
        return unknown();
    BootstrapResult r;
    try {
        r.biased_f = cap->at(b.drive_v).ac_f;
    } catch (const std::out_of_range&) {
        return unknown();
    }
    const double tau = r.biased_f * b.path_ohm, ceiling = b.drive_v - *b.diode_v;
    const double draw = *b.quiescent_a + *b.leakage_a - b.pump_a.value_or(0);
    if (!positive(tau) || !std::isfinite(draw * b.on_max_s)) return unknown();
    r.refill_fraction = -std::expm1(-b.off_min_s / tau);
    r.startup_v = -ceiling * std::expm1(-b.startup_low_s / tau);
    if (b.off_min_s > 0 && r.refill_fraction == 0) return unknown();
    r.starvation = b.off_min_s == 0 && (!b.pump_a || draw > 0);
    auto balance = [&](double gate) {
        Balance x;
        x.gate_dip_v = gate / r.biased_f;
        const double edge = gate + *b.recovery_c;
        // Even a strong pump cannot supply the instantaneous gate edge.
        // No further edges while continuously on at 100% duty.
        const double net = gate + draw * b.on_max_s;
        x.charge_c = edge + std::max(0., draw) * b.on_max_s;
        if (b.off_min_s > 0) x.charge_c += b.skipped_refreshes * std::max(0., net);
        x.startup_min_v = r.startup_v - x.charge_c / r.biased_f;
        if (b.off_min_s == 0) {
            x.cyclic_min_v = r.starvation ? 0 : x.startup_min_v;
        } else {
            // Fixed point of recharge toward ceiling following each burst.
            const double loss = std::max(0., *b.recovery_c + (1. + b.skipped_refreshes) * net);
            const double prior = loss * (1 - r.refill_fraction) / r.refill_fraction;
            x.cyclic_min_v = ceiling - (prior + x.charge_c) / r.biased_f;
        }
        x.margin_v = std::min(x.startup_min_v, x.cyclic_min_v) - b.uvlo_v;
        return x;
    };
    r.typical = balance(q->typical_c);
    r.maximum = balance(q->maximum_c);
    if (!std::isfinite(r.maximum.margin_v) || !std::isfinite(r.typical.margin_v)) return unknown();
    r.uvlo = r.maximum.margin_v <= 0;
    if (r.starvation) r.findings.emplace_back("bootstrap.starvation");
    if (r.uvlo) r.findings.emplace_back("bootstrap.uvlo");
    r.assessed = true;
    return r;
}

ZvsResult zvs(const Commutation& s) {
    auto unknown = [] { return refuse<ZvsResult>("zvs.unassessed"); };
    const auto& c = s.curve;
    const double v = s.bus_v;
    if (blank(s.source) || c.size() < 2 || !positive(v) || c.front().v != 0 || c.back().v < v ||
        !positive(s.dead_s) || !s.current_a || !std::isfinite(*s.current_a) || !positive(s.diode_v) ||
        !supplied(s.overlap_s) || !supplied(s.recovery_c) || (s.inductance_h && !positive(*s.inductance_h)))
        return unknown();
    bool varies = false;
    for (size_t i = 0; i < c.size(); ++i) {
        if (!positive(c[i].farads) || !supplied(c[i].v) || (i && c[i].v <= c[i - 1].v)) return unknown();
        if (i && c[i - 1].v < v && c[i].farads != c[i - 1].farads) varies = true;
    }
    if (!varies) return unknown();
    const auto full = integrate(c, v);
    ZvsResult r;
    r.qoss_c = full.q;
    r.eoss_j = full.e;
    r.swing_j = v * full.q;
    r.minimum_a = 2 * full.q / s.dead_s;
    if (!positive(r.minimum_a) || !positive(r.swing_j) || !positive(full.e)) return unknown();
    // The upper capacitance sees Vbus-x. Include its complementary
    // charge and energy when evaluating the remaining channel loss.
    auto remaining = [&](double x) {
        const auto low = integrate(c, x), high = integrate(c, v - x);
        return Integrals{low.q + (full.q - high.q),
                         std::max(0., low.e + v * (full.q - high.q) - (full.e - high.e))};
    };
    const double a = *s.current_a;
    r.residual_v = v;
    if (a > 0) {
        r.minimum_dead_s = 2 * full.q / a;
        if (!positive(*r.minimum_dead_s)) return unknown();
        if (a >= r.minimum_a) {
            r.residual_v = 0;
            r.dwell_s = std::max(0., s.dead_s - *r.minimum_dead_s);
        } else {
            r.residual_v = invert(v, 2 * full.q - a * s.dead_s, [&](double x) { return remaining(x).q; });
        }
    } else if (a < 0) {
        r.dwell_s = s.dead_s;
    }
    if (s.inductance_h) {
        r.energy_minimum_a = std::sqrt(2 * r.swing_j / *s.inductance_h);
        if (!positive(*r.energy_minimum_a)) return unknown();
        const double stored = .5 * *s.inductance_h * a * a;
        r.energy_residual_v = a <= 0 ? v
                              : a >= *r.energy_minimum_a
                                  ? 0
                                  : v - invert(v, stored, [&](double x) { return remaining(x).e; });
        if (*r.energy_residual_v > 0) {
            r.findings.emplace_back("zvs.insufficient_energy");
            // A constant-current time estimate cannot claim a completed
            // swing if the choke will first run out of stored energy.
            r.residual_v = std::max(r.residual_v, *r.energy_residual_v);
            if (a > 0) r.dwell_s = 0;
        }
    }
    r.zero_voltage = r.residual_v == 0;
    if (!r.zero_voltage) r.findings.emplace_back("zvs.residual_voltage");
    r.diode_j = r.dwell_s * std::abs(a) * s.diode_v;
    r.capacitive_j = remaining(r.residual_v).e;
    r.turn_on_j = r.capacitive_j + r.diode_j +
                  r.residual_v * (.5 * std::abs(a) * *s.overlap_s + (a < 0 ? *s.recovery_c : 0));
    if (!supplied(r.turn_on_j)) return unknown();
    r.assessed = true;
    return r;
}

} // namespace kr::gate_drive
