// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/inductor_stray_nearfield.hpp"

#include <cmath>
#include <iterator>

namespace kr {
namespace {
bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
}  // namespace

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

std::optional<SpiralAudit> audit_spiral(std::optional<bool> plane, double free_h, double installed_h) {
    if (!plane || !positive(free_h) || !positive(installed_h) || !positive(installed_h / free_h))
        return std::nullopt;
    constexpr auto kSpiralCode = "rf_power.spiral_plane_inductance_collapse";
    return SpiralAudit{*plane ? kSpiralCode : "", 1 - installed_h / free_h};
}

}  // namespace kr
