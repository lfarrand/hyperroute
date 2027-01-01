// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mains_mov_fault_coord.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace kr::protection {
namespace {

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}
bool temperature(double x) {
    return std::isfinite(x) && x > -273.15;
}
bool cited(const std::string& s) {
    return s.find_first_not_of(" \t\r\n\v\f") != std::string::npos;
}

template <class T> T refuse() {
    T r;
    r.findings.emplace_back("protection.unassessed");
    return r;
}

bool valid(const Curve& c, bool pulse = false) {
    if (c.size() < 2) return false;
    for (size_t i = 0; i < c.size(); ++i) {
        const auto [x, y] = c[i];
        if (!std::isfinite(x) || (i && x <= c[i - 1].first) || !(pulse ? nonnegative(y) : positive(y)))
            return false;
    }
    return true;
}

std::optional<double> lookup(const Curve& c, double x) {
    if (!valid(c) || !(c.front().first <= x && x <= c.back().first)) return {};
    for (size_t i = 1; i < c.size(); ++i) {
        const auto [a, y] = c[i - 1];
        const auto [b, z] = c[i];
        if (x == b) return z;
        if (x < b && positive(b - a)) return std::lerp(y, z, (x - a) / (b - a));
        if (x < b) break;
    }
    return {};
}

bool valid(const Port& p) {
    return positive(p.v) && temperature(p.ambient_c) && nonnegative(p.normal_a) && positive(p.fault_a) &&
           positive(p.exposure_s);
}

// Use the operating RMS current, never accumulate a melting integral
// indefinitely below hold. The gap between hold and trip is unknown.
Clearing clear(const Trip& t, double amps, double volts, double seconds,
               std::optional<double> derated_hold = {}) {
    if (!cited(t.source) || !valid(t.seconds_by_amp) || !positive(t.hold_a) ||
        t.hold_a >= t.seconds_by_amp.front().first || !positive(t.breaking_a) ||
        !positive(t.max_voltage_v) || !positive(t.path_limit_a2s))
        return refuse<Clearing>();
    for (size_t i = 1; i < t.seconds_by_amp.size(); ++i)
        if (t.seconds_by_amp[i].second > t.seconds_by_amp[i - 1].second) return refuse<Clearing>();
    Clearing r;
    if (amps > t.breaking_a || volts > t.max_voltage_v) {
        r.findings.emplace_back("fault.interrupt_rating_exceeded");
    } else if (amps > std::min(t.hold_a, derated_hold.value_or(t.hold_a))) {
        const auto time = lookup(t.seconds_by_amp, amps);
        if (!time) return refuse<Clearing>();
        if (*time <= seconds) r.trip_s = time;
    }
    if (!r.trip_s) r.findings.emplace_back("fault.no_clearing");
    r.i2t_a2s = amps * amps * r.trip_s.value_or(seconds);
    if (!nonnegative(r.i2t_a2s)) return refuse<Clearing>();
    if (r.i2t_a2s > t.path_limit_a2s) r.findings.emplace_back("fault.path_i2t");
    r.assessed = true;
    return r;
}

std::optional<double> crossing(double start, double rise, double tau, double threshold) {
    if (threshold <= start) return 0;
    if (threshold - start >= rise) return {};
    return -tau * std::log1p(-(threshold - start) / rise);
}

bool electrical(const Mov& m) {
    return cited(m.source) && positive(m.rating_rms_v) && positive(m.nominal_1ma_v) &&
           positive(m.low_1ma_v) && m.low_1ma_v <= m.nominal_1ma_v && positive(m.alpha) && m.alpha > 1;
}

bool heat(const Mov& m, const Tov& t, double knee, Heating& h) {
    // NIST power law, fixed V-I curve. Integrate a sinusoid over one
    // quadrant, then solve the single thermal pole exactly between events.
    constexpr int samples = 512;
    const double peak = std::numbers::sqrt2 * t.fault_rms_v;
    double i2 = 0;
    for (int i = 0; i < samples; ++i) {
        const double v = peak * std::sin((i + .5) * std::numbers::pi / (2 * samples));
        const double a = .001 * std::pow(v / knee, m.alpha);
        i2 += a * a;
        h.watts += v * a;
    }
    h.rms_a = std::sqrt(i2 / samples);
    h.watts /= samples;
    const double rise = h.watts * m.theta_c_w, tau = m.theta_c_w * m.capacity_j_c;
    h.asymptote_c = t.ambient_c + rise;
    if (!positive(h.rms_a) || !positive(tau) || !positive(rise) || !temperature(h.asymptote_c))
        return false;
    h.to_180_s = crossing(t.ambient_c, rise, tau, 180);
    h.to_300_s = crossing(t.ambient_c, rise, tau, 300);
    double residual_w = 0;
    if (t.disconnect != Disconnect::none) {
        auto at = crossing(t.ambient_c, rise, tau, t.disconnect_c);
        if (at && *at <= t.exposure_s) {
            h.action_s = at;
            residual_w = t.ptc_residual_w.value_or(0);
        }
    }
    if (t.upstream) {
        const auto fuse = clear(*t.upstream, h.rms_a, t.fault_rms_v, h.action_s.value_or(t.exposure_s));
        if (!fuse.assessed) return false;
        for (const auto& f : fuse.findings)
            if (!h.action_s || f != "fault.no_clearing") h.findings.push_back(f);
        if (fuse.trip_s) {
            h.action_s = fuse.trip_s;
            h.cleared_by_upstream = true;
            residual_w = 0;
        }
    }
    const double active = h.action_s.value_or(t.exposure_s), rest = t.exposure_s - active;
    h.i2t_a2s = h.rms_a * h.rms_a * active;
    const double hot = h.action_s && !h.cleared_by_upstream ? t.disconnect_c
                                                           : t.ambient_c - rise * std::expm1(-active / tau);
    h.residual_j = residual_w * rest;
    const double after = t.ambient_c + residual_w * m.theta_c_w;
    h.final_c = hot - (after - hot) * std::expm1(-rest / tau);
    h.peak_c = std::max(hot, h.final_c);
    if (h.peak_c >= 300) h.findings.emplace_back("mov.runaway");
    else if (h.peak_c >= 180) h.findings.emplace_back("mov.overtemperature");
    if (h.residual_j > 0) h.findings.emplace_back("mov.residual_heat");
    h.assessed = temperature(h.final_c) && nonnegative(h.i2t_a2s) && nonnegative(h.residual_j) &&
                 (!h.to_180_s || nonnegative(*h.to_180_s)) && (!h.to_300_s || nonnegative(*h.to_300_s));
    return h.assessed;
}

} // namespace

std::string Screen::summary() const {
    std::string text = scope;
    if (!assessed) text += " Unassessed.";
    else if (findings.empty()) text += " No findings.";
    for (const auto& finding : findings) text += " " + finding;
    return text;
}

PortResult chip_fuse(const ChipFuse& f, const Port& p, double inrush) {
    auto fraction = lookup(f.rating_fraction_by_c, p.ambient_c);
    if (!valid(p) || !fraction || !positive(f.rated_a) || !positive(f.rated_inrush_a2s) ||
        !positive(f.open_min_ohm) || !nonnegative(inrush))
        return refuse<PortResult>();
    PortResult r;
    const double derated = *fraction * f.rated_a;
    if (!positive(derated)) return refuse<PortResult>();
    static_cast<Clearing&>(r) = clear(f.trip, p.fault_a, p.v, p.exposure_s, derated);
    if (!r.assessed) return r;
    r.allowed_a = std::min(f.trip.hold_a, derated);
    if (p.normal_a > r.allowed_a) r.findings.emplace_back("fuse.derating");
    if (inrush > f.rated_inrush_a2s) r.findings.emplace_back("fuse.inrush_i2t");
    if (r.trip_s) {
        r.residual_a = p.v / f.open_min_ohm;
        r.residual_w = p.v * r.residual_a;
        r.residual_j = r.residual_w * (p.exposure_s - *r.trip_s);
    }
    if (r.residual_a >= p.fault_a || !nonnegative(r.residual_j)) return refuse<PortResult>();
    return r;
}

PortResult pptc(const Pptc& f, const Port& p, double series, double budget) {
    auto hold = lookup(f.hold_a_by_c, p.ambient_c);
    if (!valid(p) || !hold || !positive(f.r1_max_ohm) || !temperature(f.hot_c) || f.hot_c <= p.ambient_c ||
        !positive(f.theta_c_w) || !nonnegative(series) || !nonnegative(budget) || series * p.fault_a >= p.v)
        return refuse<PortResult>();
    PortResult r;
    static_cast<Clearing&>(r) = clear(f.trip, p.fault_a, p.v, p.exposure_s, hold);
    if (!r.assessed) return r;
    // The hold region must end before the first guaranteed trip point.
    if (*hold >= f.trip.seconds_by_amp.front().first) return refuse<PortResult>();
    r.allowed_a = *hold;
    r.drop_v = p.normal_a * f.r1_max_ohm;
    if (!nonnegative(r.drop_v)) return refuse<PortResult>();
    if (p.normal_a > *hold) r.findings.emplace_back("pptc.hold_derating");
    if (r.drop_v > budget) r.findings.emplace_back("pptc.r1_drop");
    if (r.trip_s) {
        // Hot, high-resistance branch of I(V-IRseries) = (Thot-Ta)/theta.
        r.residual_c = f.hot_c;
        r.residual_w = (f.hot_c - p.ambient_c) / f.theta_c_w;
        const double d = p.v * p.v - 4 * series * r.residual_w;
        if (!nonnegative(d)) return refuse<PortResult>();
        r.residual_a = 2 * r.residual_w / (p.v + std::sqrt(d));
        r.residual_j = r.residual_w * (p.exposure_s - *r.trip_s);
        if (!positive(r.residual_a) || r.residual_a >= p.fault_a || !nonnegative(r.residual_j))
            return refuse<PortResult>();
        r.findings.emplace_back("pptc.residual_heat");
    }
    return r;
}

EFuseResult efuse(const EFuse& f, const Port& p, unsigned vias, double short_v) {
    for (const auto& point : f.theta_c_w_by_vias)
        if (!nonnegative(point.first) || std::trunc(point.first) != point.first) return refuse<EFuseResult>();
    const auto theta = lookup(f.theta_c_w_by_vias, vias);
    if (!valid(p) || !theta || !cited(f.source) || !positive(f.limit_a) || p.fault_a < f.limit_a ||
        !temperature(f.shutdown_c) || f.shutdown_c <= p.ambient_c || !positive(f.thermal_j_c) ||
        !positive(f.divider_fraction) || f.divider_fraction > 1 || !positive(f.pg_fall_v) ||
        !positive(f.pg_rise_v) || f.pg_rise_v <= f.pg_fall_v || !nonnegative(short_v) || short_v >= p.v ||
        (f.tap != Tap::input && f.tap != Tap::output))
        return refuse<EFuseResult>();
    EFuseResult r;
    r.theta_c_w = *theta;
    const double current = f.limit_a;
    if (p.normal_a > current) r.findings.emplace_back("efuse.load_above_limit");
    r.limited_w = (p.v - short_v) * current;
    r.steady_c = p.ambient_c + r.limited_w * *theta;
    const double tau = *theta * f.thermal_j_c;
    if (!temperature(r.steady_c) || !positive(tau)) return refuse<EFuseResult>();
    r.shutdown_s = crossing(p.ambient_c, r.limited_w * *theta, tau, f.shutdown_c);
    if (!r.shutdown_s || *r.shutdown_s > p.exposure_s) {
        r.shutdown_s.reset();
        r.findings.emplace_back("efuse.no_thermal_shutdown");
    }
    const double active = r.shutdown_s.value_or(p.exposure_s);
    r.i2t_a2s = current * current * active;
    r.heat_j = r.limited_w * active;
    if (!nonnegative(r.heat_j) || !nonnegative(r.i2t_a2s)) return refuse<EFuseResult>();
    r.pg_fault_v = (f.tap == Tap::input ? p.v : short_v) * f.divider_fraction;
    if (p.v * f.divider_fraction < f.pg_rise_v) r.findings.emplace_back("efuse.pg_never_high");
    if (f.tap == Tap::input || r.pg_fault_v >= f.pg_fall_v) r.findings.emplace_back("efuse.pgth_blind");
    r.assessed = true;
    return r;
}

MovResult broken_neutral(const Mov& m, const Tov& t) {
    if (!electrical(m) || !positive(m.theta_c_w) || !positive(m.capacity_j_c) || !positive(t.line_rms_v) ||
        !positive(t.fault_rms_v) || !temperature(t.ambient_c) || !positive(t.exposure_s) ||
        (t.disconnect != Disconnect::none && t.disconnect != Disconnect::thermal_link &&
         t.disconnect != Disconnect::coupled_ptc) ||
        (t.disconnect != Disconnect::none &&
         !(temperature(t.disconnect_c) && t.disconnect_c > t.ambient_c)) ||
        (t.disconnect == Disconnect::coupled_ptc) != t.ptc_residual_w.has_value() ||
        (t.ptc_residual_w && !nonnegative(*t.ptc_residual_w)))
        return refuse<MovResult>();
    MovResult r;
    r.voltage_ratio = m.rating_rms_v / t.line_rms_v;
    if (r.voltage_ratio < 1.25) r.findings.emplace_back("mov.voltage_ratio");
    if (r.voltage_ratio >= 1.25 && r.voltage_ratio <= 2 && t.disconnect == Disconnect::none)
        r.findings.emplace_back("mov.missing_disconnect");
    if (!positive(r.voltage_ratio) || !heat(m, t, m.nominal_1ma_v, r.nominal) ||
        !heat(m, t, m.low_1ma_v, r.low))
        return refuse<MovResult>();
    // Keep each finding once in the summary. Keep its origin in each corner.
    for (const auto* corner : {&r.nominal, &r.low})
        for (const auto& finding : corner->findings)
            if (std::ranges::find(r.findings, finding) == r.findings.end()) r.findings.push_back(finding);
    r.assessed = true;
    return r;
}

SurgeResult surge(const Mov& m, const Surge& s) {
    const auto& wave = s.short_a_by_s;
    if (!electrical(m) || !valid(wave, true) || wave.front().first != 0 || wave.front().second != 0 ||
        wave.back().second != 0 || !positive(s.source_ohm) || !positive(s.bridge_ohm) ||
        !positive(s.bulk_f) || !nonnegative(s.initial_v) || !positive(s.rating_v) || !s.mov_series_ohm ||
        !nonnegative(*s.mov_series_ohm) || !positive(s.mov_limit_j))
        return refuse<SurgeResult>();
    SurgeResult r;
    r.bare_bulk_v = r.protected_bulk_v = s.initial_v;
    // Backward Euler. Eliminate the capacitor into the bridge resistance,
    // then bisect MOV current against the source and ideal bridge KCL.
    constexpr int steps = 512;
    for (size_t i = 1; i < wave.size(); ++i) {
        const auto [t0, a0] = wave[i - 1];
        const auto [t1, a1] = wave[i];
        const double dt = (t1 - t0) / steps, z = dt / s.bulk_f, rb = s.bridge_ohm + z;
        if (!positive(z) || !positive(rb)) return refuse<SurgeResult>();
        r.open_peak_v = std::max(r.open_peak_v, a1 * s.source_ohm);
        for (int j = 1; j <= steps; ++j) {
            const double e = s.initial_v + s.source_ohm * std::lerp(a0, a1, double(j) / steps);
            r.bare_bulk_v += z * std::max(0., (e - r.bare_bulk_v) / (s.source_ohm + rb));
            auto voltage = [&](double a) {
                return m.nominal_1ma_v * std::pow(1000 * a, 1 / m.alpha) + a * *s.mov_series_ohm;
            };
            double lo = 0, hi = e / s.source_ohm;
            for (int k = 0; k < 60; ++k) {
                const double a = std::midpoint(lo, hi), v = voltage(a);
                if (a + std::max(0., (v - r.protected_bulk_v) / rb) < (e - v) / s.source_ohm)
                    lo = a;
                else
                    hi = a;
            }
            const double a = std::midpoint(lo, hi);
            const double v = voltage(a);
            r.protected_bulk_v +=
                z * std::max(0., (e - a * s.source_ohm - r.protected_bulk_v) / (s.source_ohm + rb));
            r.mov_j += dt * v * a;
        }
    }
    if (!positive(r.open_peak_v) || !positive(r.bare_bulk_v) || !positive(r.protected_bulk_v) ||
        !positive(r.mov_j))
        return refuse<SurgeResult>();
    if (r.bare_bulk_v > s.rating_v) r.findings.emplace_back("surge.bare_overvoltage");
    if (r.protected_bulk_v > s.rating_v) r.findings.emplace_back("surge.bulk_overvoltage");
    if (r.mov_j > s.mov_limit_j) r.findings.emplace_back("surge.mov_energy");
    r.assessed = true;
    return r;
}

} // namespace kr::protection
