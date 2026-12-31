// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/capacitor_eol_aging.hpp"
#include "kr/portable_from_chars.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <numbers>

namespace kr {
namespace {
bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool finite_positive(std::initializer_list<double> xs) {
    return std::all_of(xs.begin(), xs.end(), positive);
}
bool valid(AgingCap c) {
    return finite_positive({c.farads, c.esr_ohm, c.esl_h});
}

// Trapezoidal companion for each series ESL/ESR/C. Inject h plus V/Z
// into the common node, then commit the new capacitor charge and current.
struct Branch {
    double r, x, y, z, i = 0, v = 0;
    Branch(AgingCap c, double dt) : r(c.esr_ohm), x(2 * c.esl_h / dt), y(dt / (2 * c.farads)), z(x + y + r) {}
    double history(double old) const { return (old - 2 * v + (x - r - y) * i) / z; }
    void advance(double next) {
        v += y * (i + next);
        i = next;
    }
};

bool simulate(const AgingBuck& b, AgingCorner& c) {
    constexpr int steps = 800;
    const double period = 1 / b.hz, dt = period / steps;
    Branch mlcc(c.ceramic, dt), bulk(c.can, dt);
    const double r = b.series_ohm, l = b.inductor_h, vin = b.input_v;
    const double duty = (b.output_v + r * b.load_a) / vin;
    if (!(duty < 1) || b.rise_s < dt || b.rise_s > 10 * period) return false;
    // All states are perturbations around the pre-step operating point.
    double i = -vin * duty * (1 - duty) * period / (2 * l), v = 0, integral = 0, lowpass = 0;
    const double peak = -i + b.slope_a_per_s * period * duty;
    double lo = vin, hi = -vin, avg = 0, dip = 0;
    const double a = 2 * l / dt;
    for (int n = -100; n < 25; n++) {
        bool on = true;
        for (int j = 0; j < steps; j++) {
            const double now = (j + 1) * dt;
            const double threshold = peak - b.gain_per_ohm_s * (integral + (b.zero_s - b.pole_s) * lowpass);
            double fraction = on ? 1 : 0;
            const double ramp = (vin * (1 - duty) - v - r * i) / l + b.slope_a_per_s;
            const double remaining = threshold - i - b.slope_a_per_s * (now - dt);
            if (on && remaining <= ramp * dt) {
                fraction = remaining <= 0 ? 0 : remaining / (ramp * dt);
                on = false;
            }
            const double ih = ((a - r) * i + 2 * vin * (fraction - duty) - v) / (a + r);
            const double mh = mlcc.history(v), eh = bulk.history(v);
            const double step = b.step_a * std::clamp(((n - b.step_phase) * period + now) / b.rise_s, 0., 1.);
            const double u =
                (ih - step - mh - eh) / (1 / (a + r) + 1 / mlcc.z + 1 / bulk.z + b.load_a / b.output_v);
            if (!std::isfinite(u) || std::abs(u) >= vin) return false;
            mlcc.advance(mh + u / mlcc.z);
            bulk.advance(eh + u / bulk.z);
            i = ih - u / (a + r);
            integral += (v + u) * dt / 2;
            lowpass += (v + u - 2 * lowpass) * dt / (2 * b.pole_s + dt);
            v = u;
            if (n == -1) {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
                avg += v / steps;
            }
            if (n >= 0) dip = std::max(dip, avg - v);
        }
    }
    c.ripple_v = hi - lo;
    c.droop_v = dip;
    return positive(c.ripple_v) && positive(dip);
}
} // namespace

std::optional<SealLife> seal_life(const SealModel& m) {
    if (!finite_positive({m.esr_ohm, m.thermal_k_per_w}) || !(m.ripple_rms_a >= 0))
        return std::nullopt;
    const double rise = m.ripple_rms_a * m.ripple_rms_a * m.esr_ohm * m.thermal_k_per_w;
    return seal_life_at_rise(m.rated_hours, m.rated_c, m.ambient_c, rise, m.heating,
                             m.seal_years, m.manufacturer_qualification);
}

std::optional<SealLife> seal_life_at_rise(double rated_hours, double rated_c, double ambient_c,
                                         double rise_c, RippleHeating heating, double seal_years,
                                         std::string_view manufacturer_qualification) {
    if (!finite_positive({rated_hours, rated_c, seal_years}) ||
        !std::isfinite(ambient_c) || ambient_c < -273.15 || !std::isfinite(rise_c) || rise_c < 0 ||
        (heating != RippleHeating::HalvePer5C && heating != RippleHeating::HalvePer10C) ||
        (seal_years > 15 &&
         manufacturer_qualification.find_first_not_of(" \t\r\n\f\v") == std::string_view::npos))
        return std::nullopt;
    const double years = rated_hours / 8760 *
                         std::exp2((rated_c - std::max(40., ambient_c)) / 10 -
                                   rise_c / (heating == RippleHeating::HalvePer5C ? 5 : 10));
    if (!positive(years)) return std::nullopt;
    return SealLife{std::min(years, seal_years), rise_c, years > seal_years, ambient_c < 40,
                    ambient_c < 60 || ambient_c > 95};
}

std::optional<double> aged_mlcc_f(double label, const CeramicCurve& c, double hours) {
    if (!finite_positive({label, c.bias_fraction, c.temperature_fraction, c.test_v_rms, hours}) ||
        hours < 48 || !(c.percent_per_decade >= 0 && c.percent_per_decade <= 100))
        return std::nullopt;
    const double f = label * c.bias_fraction * c.temperature_fraction *
                     (1 - c.percent_per_decade / 100 * std::log10(hours / 48));
    if (!positive(f)) return std::nullopt;
    return f;
}

std::optional<HoldUp> pulse_holdup(const PulseStorage& s, double voltage, double amps, double rise,
                                   double duration) {
    if (!valid(s.cap) || !finite_positive({s.rated_a, voltage, amps, rise, duration, s.max_v}) ||
        !(s.min_v >= 0 && s.min_v < voltage && voltage <= s.max_v) || rise > duration)
        return std::nullopt;
    // Worst of end of ramp (ESL) and end of flat top (charge depletion).
    const double drop = amps * (s.cap.esr_ohm + std::max(s.cap.esl_h / rise + rise / (2 * s.cap.farads),
                                                         (duration - rise / 2) / s.cap.farads));
    if (!positive(drop)) return std::nullopt;
    return HoldUp{s.kind, drop, amps <= s.rated_a && voltage - drop >= s.min_v};
}

std::optional<RailAging> rail_aging(const AgingBuck& b, double years) {
    const auto day = aged_mlcc_f(b.ceramic.farads, b.curve, 48);
    const auto aged = aged_mlcc_f(b.ceramic.farads, b.curve, years * 8760);
    if (!day || !aged || !valid(b.can) || !valid(b.ceramic) || b.check_hz.empty() ||
        !finite_positive({b.input_v, b.output_v, b.hz, b.inductor_h, b.series_ohm, b.load_a, b.step_a,
                          b.rise_s, b.gain_per_ohm_s, b.zero_s, b.pole_s, b.ripple_limit_v, b.droop_limit_v,
                          b.impedance_limit_ohm}) ||
        !(b.step_phase >= 0 && b.step_phase < 1) || !std::isfinite(b.slope_a_per_s) || b.slope_a_per_s < 0)
        return std::nullopt;
    RailAging result{};
    result.small_signal_warning = b.curve.test_v_rms >= 1;
    for (std::size_t n = 0; n < 3; ++n) {
        auto& c = result.corners[n];
        c.can = b.can;
        c.ceramic = b.ceramic;
        if (n) c.ceramic.farads = n == 1 ? *day : *aged;
        // Endurance limits are a stress corner, not a linear wear trajectory.
        if (n == 2) {
            c.can.farads *= 0.8;
            c.can.esr_ohm *= 2;
        }
        for (double hz : b.check_hz) {
            if (!positive(hz)) return std::nullopt;
            const double w = 2 * std::numbers::pi * hz;
            auto admittance = [&](AgingCap cap) {
                return 1. / std::complex<double>(cap.esr_ohm, w * cap.esl_h - 1 / (w * cap.farads));
            };
            const double z = 1 / std::abs(admittance(c.can) + admittance(c.ceramic));
            if (!positive(z)) return std::nullopt;
            c.impedance_ohm.push_back(z);
            if (z > b.impedance_limit_ohm) c.impedance_breach = true;
        }
        if (!simulate(b, c)) return std::nullopt;
        c.ripple_breach = c.ripple_v > b.ripple_limit_v;
        c.droop_breach = c.droop_v > b.droop_limit_v;
    }
    return result;
}
std::optional<RailAging> rail_aging(const AgingBuck& b, std::span<const std::string_view> args) {
    if (args.size() != 2 || args[0] != "--aging-years" || args[1].empty()) return std::nullopt;
    const auto s = args[1];
    double years;
    const auto [ptr, ec] = kr::from_chars_double(s.data(), s.data() + s.size(), years);
    if (ec != std::errc{} || ptr != s.data() + s.size()) return std::nullopt;
    return rail_aging(b, years);
}
} // namespace kr
