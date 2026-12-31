// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/shunt_spreading_audit.hpp"

#include <cmath>

namespace kr {
namespace {
ShuntSpreadingAudit unassessed(ShuntIssue issue) {
    ShuntSpreadingAudit result;
    result.issue = issue;
    return result;
}
}  // namespace

ShuntSpreadingAudit audit_shunt_spreading(const ShuntFixture& f, const SenseChain& chain,
                                         const LowSidePwm& pwm) {
    for (const auto* side : {&f.positive, &f.negative}) {
        if (!side->copper_oz || !std::isfinite(*side->copper_oz) || *side->copper_oz <= 0)
            return unassessed(ShuntIssue::missing_copper_weight);
        if (side->pours.empty()) return unassessed(ShuntIssue::missing_pour);
    }

    ShuntSpreadingAudit result;
    result.window = low_side_window(pwm);
    if (result.window.unassessed) return unassessed(ShuntIssue::incomplete_window);

    const auto field = solve_shunt_spreading(f);
    if (field.unassessed) return unassessed(ShuntIssue::invalid_geometry_or_mesh);
    for (std::size_t i = 0; i < field.ambient.size(); ++i) {
        const auto& ambient = field.ambient[i];
        const auto& hot = field.hot[i];
        // A span calibration removes the initial copper drop. The change
        // in that drop remains. The field already includes the copper TCR.
        const double pickup = ambient.effective_ohm - f.nominal_ohm;
        const double drift = hot.effective_ohm - ambient.effective_ohm;
        const auto cold = sense_budget(chain, f.nominal_ohm, f.current_a, 0, pickup, 0);
        const auto warm = sense_budget(chain, f.nominal_ohm, f.current_a, f.hot_c - f.ambient_c, pickup, drift);
        if (cold.unassessed || warm.unassessed) return unassessed(ShuntIssue::incomplete_chain);

        const bool sample = !result.window.clipped;
        result.taps.push_back({f.positive.taps[i], f.negative.taps[i], ambient, hot, pickup, drift,
                               cold, warm, ambient.non_equipotential || hot.non_equipotential,
                               sample && cold.raw_trip_ok && warm.raw_trip_ok,
                               sample && cold.zeroed_trip_ok && warm.zeroed_trip_ok,
                               sample && cold.calibrated_trip_ok && warm.calibrated_trip_ok});
    }
    result.issue = ShuntIssue::none;
    return result;
}
}  // namespace kr
