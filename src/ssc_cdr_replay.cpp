// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ssc_cdr_replay.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <limits>

namespace kr {
namespace {
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}
bool nonnegative(double x) {
    return x >= 0 && std::isfinite(x);
}
constexpr double pi = std::numbers::pi;
} // namespace

std::optional<ClockRecord> spread_clock(const SpreadClock& c) {
    const bool pfm = c.load_a < c.pfm_threshold_a;
    if (!positive(c.hz) || !positive(c.dwell_s) || !nonnegative(c.load_a) ||
        !nonnegative(c.pfm_threshold_a) || !nonnegative(c.triangle_peak_hz) ||
        !nonnegative(c.random_peak_hz) || (pfm && (!positive(c.pfm_hz) || c.pfm_hz >= c.hz)) ||
        (!pfm && (!c.seed || !positive(c.triangle_hz) || c.triangle_peak_hz + c.random_peak_hz >= c.hz)) ||
        (c.hz + c.triangle_peak_hz + c.random_peak_hz) * c.dwell_s > 10000000)
        return std::nullopt;
    ClockRecord out{pfm, {}};
    std::uint32_t bits = c.seed;
    for (double t = 0; t < c.dwell_s;) {
        out.times_s.push_back(t);
        double f = c.pfm_hz;
        if (!pfm) {
            bits ^= bits << 13;
            bits ^= bits >> 17;
            bits ^= bits << 5;
            const double phase = t * c.triangle_hz;
            const double tri = 4 * std::abs(phase - std::floor(phase + 0.5)) - 1;
            f = c.hz + c.triangle_peak_hz * tri + c.random_peak_hz * (bits / 2147483648. - 1);
        }
        if (!positive(f)) return std::nullopt;
        t += 1 / f;
    }
    return out;
}

std::optional<ReplayReading> replay_if(const IfCalibration& c, ReplayInput mode,
                                       std::span<const IfSample> samples) {
    if (samples.empty() || !positive(c.center_hz) || !positive(c.rbw_hz) || !positive(c.dwell_s) ||
        !positive(c.charge_s) || !positive(c.discharge_s) || !positive(c.gain) ||
        (mode != ReplayInput::RfImpulses && mode != ReplayInput::BasebandIQ))
        return std::nullopt;
    const double pole = pi * c.rbw_hz / std::sqrt(std::sqrt(2.) - 1);
    if (!positive(pole) || pole * c.dwell_s > 1e7) return std::nullopt;
    using Complex = std::complex<double>;
    std::array<Complex, 4> state{};
    Complex drive{};
    double last = 0, qp = 0;
    ReplayReading result;
    // Exact zero-order-hold propagation of a repeated real pole. Subdivide
    // long gaps for the nonlinear detector even when there are no impulses.
    auto advance = [&](double end) {
        const double gap = end - last;
        const int n = std::max(1, static_cast<int>(std::ceil(gap * pole * 4)));
        const double dt = gap / n, x = dt * pole, decay = std::exp(-x);
        for (int step = 0; step < n; ++step) {
            for (int j = 3; j >= 0; --j) {
                Complex sum = state[j] - drive;
                double factor = 1;
                for (int k = 1; k <= j; ++k)
                    sum += (state[j - k] - drive) * (factor *= x / k);
                state[j] = drive + decay * sum;
            }
            const double envelope = std::abs(state.back()) * c.gain;
            qp += (envelope - qp) * (-std::expm1(-dt / (envelope > qp ? c.charge_s : c.discharge_s)));
            result.quasi_peak_v = std::max(result.quasi_peak_v, qp);
            result.average_v += envelope * dt / c.dwell_s;
            result.peak_v = std::max(result.peak_v, envelope);
        }
        last = end;
    };
    bool first = true;
    for (const auto& sample : samples) {
        if (!nonnegative(sample.time_s) || sample.time_s >= c.dwell_s || (!first && sample.time_s <= last) ||
            !std::isfinite(std::abs(sample.value)))
            return std::nullopt;
        first = false;
        advance(sample.time_s);
        if (mode == ReplayInput::BasebandIQ)
            drive = sample.value;
        else {
            const double phase = -2 * pi * c.center_hz * sample.time_s;
            if (!std::isfinite(phase)) return std::nullopt;
            state.front() += pole * sample.value * std::polar(1., phase);
        }
    }
    advance(c.dwell_s);
    if (!std::isfinite(result.average_v + result.peak_v + result.quasi_peak_v)) return std::nullopt;
    return result;
}

std::optional<EyeReplay> replay_eye(const RecoveryConfig& c, std::span<const DataTransition> edges) {
    if (edges.size() < 3 || !positive(c.bit_rate_hz) || !positive(c.bandwidth_hz) ||
        c.bandwidth_hz >= c.bit_rate_hz / 2 || !positive(c.capture_fraction) || c.capture_fraction >= 1 ||
        !nonnegative(c.acquisition_s) || !c.max_gap_ui || !std::isfinite(edges.front().time_s) ||
        (c.loop != RecoveryLoop::FirstOrderV1 && c.loop != RecoveryLoop::GoldenPllV1))
        return std::nullopt;
    const auto origin = edges.front();
    if (edges.back().bit <= origin.bit || !positive(edges.back().time_s - origin.time_s)) return std::nullopt;
    const double mean_ui = (edges.back().time_s - origin.time_s) / (edges.back().bit - origin.bit);
    const double ui = 1 / c.bit_rate_hz;
    if (!positive(mean_ui) || !positive(ui)) return std::nullopt;
    EyeReplay out{};
    out.config = c;
    double offset = 0, rate = 0, previous_cycle = 0, low = 0, high = 0;
    for (std::size_t j = 1; j < edges.size(); ++j) {
        const auto edge = edges[j], prev = edges[j - 1];
        const double elapsed = edge.time_s - origin.time_s;
        if (edge.bit <= prev.bit || !positive(edge.time_s - prev.time_s)) return std::nullopt;
        const auto gap = edge.bit - prev.bit;
        const double dt = gap * ui, nominal = (edge.bit - origin.bit) * ui;
        const double fixed = elapsed - (edge.bit - origin.bit) * mean_ui;
        offset += rate * dt;
        const double error = elapsed - nominal - offset;
        const double x = 2 * pi * c.bandwidth_hz * dt;
        if (!std::isfinite(error) || !positive(x) || !std::isfinite(fixed)) return std::nullopt;
        if (c.loop == RecoveryLoop::FirstOrderV1)
            offset += (-std::expm1(-x)) * error;
        else {
            // Alpha-beta pole placement at exp((-1 +/- j) omega dt / sqrt(2)).
            const double a = x / std::sqrt(2.), rho = std::exp(-a);
            offset += (1 - rho * rho) * error;
            rate += (1 + rho * rho - 2 * rho * std::cos(a)) * error / dt;
        }
        if (elapsed < c.acquisition_s) {
            ++out.excluded;
            continue;
        }
        if (out.phase_error_s.empty()) low = high = fixed;
        low = std::min(low, fixed);
        high = std::max(high, fixed);
        out.phase_error_s.push_back(error);
        out.longest_gap_ui = std::max(out.longest_gap_ui, gap);
        const double cycle = std::round(error / ui);
        const double slips = std::abs(cycle - previous_cycle);
        if (!(slips < static_cast<double>(std::numeric_limits<std::size_t>::max() - out.cycle_slips)))
            return std::nullopt;
        out.cycle_slips += static_cast<std::size_t>(slips);
        previous_cycle = cycle;
        if (gap > c.max_gap_ui || cycle != 0 ||
            std::abs(dt / (edge.time_s - prev.time_s) - 1) > c.capture_fraction)
            out.locked = false;
    }
    if (out.phase_error_s.size() < 2) return std::nullopt;
    const auto [min, max] = std::minmax_element(out.phase_error_s.begin(), out.phase_error_s.end());
    out.fixed_pp_ui = (high - low) / ui;
    out.tracking_pp_s = *max - *min;
    if (!std::isfinite(out.fixed_pp_ui + out.tracking_pp_s)) return std::nullopt;
    out.fixed_eye_ui = std::max(0., 1 - out.fixed_pp_ui);
    out.tracking_eye_ui = out.locked ? std::max(0., 1 - out.tracking_pp_s / ui) : 0;
    return out;
}
} // namespace kr
