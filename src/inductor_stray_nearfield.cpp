// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/inductor_stray_nearfield.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace kr {
namespace {
bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}
} // namespace
std::optional<double> reference_mutual_h(InductorConstruction c) {
    constexpr double nh[] = {4.0329, 2.0645, 0.9518, 0.5509, 0.4595, 0.4478, 0.3634, 0.2381, 0.0507, 0.0194};
    const auto i = static_cast<std::size_t>(c);
    if (i >= std::size(nh)) return std::nullopt;
    return nh[i] * 1e-9;
}
std::optional<double> magnetic_pickup_v(double m, double slew) {
    const double voltage = -m * slew;
    if (!std::isfinite(voltage)) return std::nullopt;
    return voltage;
}
BeadAudit audit_bead(std::span<const BeadPoint> curve, double dc, double rated, double cap, double esr) {
    BeadAudit r;
    if (!nonnegative(dc) || !positive(rated)) return r;
    r.needs_bias_curve = dc > 0.2 * rated;
    if (!positive(cap) || !nonnegative(esr)) return r;
    BeadAudit measured;
    std::size_t matched = 0, loaded = 0;
    for (const auto& p : curve) {
        if (!positive(p.hz) || !nonnegative(p.dc_a) || !nonnegative(p.impedance_ohm.real()) ||
            !positive(std::abs(p.impedance_ohm)))
            return r;
        if (p.dc_a == dc) ++loaded;
        if (p.dc_a != 0) continue;
        const BeadPoint* biased = nullptr;
        int baseline = 0;
        for (const auto& q : curve)
            if (q.hz == p.hz) {
                if (q.dc_a == 0) ++baseline;
                if (q.dc_a == dc) biased = &q;
            }
        if (!biased || baseline != 1) return r;
        ++matched;
        const std::complex<double> zc(esr, -1 / (2 * std::numbers::pi * p.hz * cap));
        const double gain = std::abs(zc / (biased->impedance_ohm + zc));
        if (!positive(gain)) return r;
        const double db = 20 * std::log10(gain);
        if (matched == 1 || db > measured.peak_db) {
            measured.peak_db = db;
            measured.peak_hz = p.hz;
        }
        measured.worst_loss_fraction =
            std::max(measured.worst_loss_fraction, 1 - std::abs(biased->impedance_ohm) / std::abs(p.impedance_ohm));
    }
    if (!matched || matched != loaded) return r;
    measured.assessed = true;
    measured.peaking = measured.peak_db > 3;
    return measured;
}
std::optional<SpiralAudit> audit_spiral(std::optional<bool> plane, double free_h, double installed_h) {
    if (!plane || !positive(free_h) || !positive(installed_h) || !positive(installed_h / free_h))
        return std::nullopt;
    constexpr auto kSpiralCode = "rf_power.spiral_plane_inductance_collapse";
    return SpiralAudit{*plane ? kSpiralCode : "", 1 - installed_h / free_h};
}

}  // namespace kr
