// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/part_data.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct PdnCavityStep;

// The bias curve alone does not establish a reversible charge law.
struct MlccEvidence {
    enum class Method { SingleAcLevel, ReversibleDifferential };
    Method method = Method::SingleAcLevel;
    double min_v = 0, max_v = 0;
    std::string citation;
};

struct MlccPoint {
    double dielectric_v, charge_c, ac_f, energy_j;
    bool operator==(const MlccPoint&) const = default;
};

struct MlccSample {
    double time_s, rail_v, current_a;
    MlccPoint point;
    bool operator==(const MlccSample&) const = default;
};

struct MlccPulse {
    std::vector<MlccSample> accepted;
    double minimum_v = 0;
    std::string failure;  // If a step fails, use only the accepted prefix.
};

class MlccCharge {
public:
    MlccCharge(const PartThermalElectricalRecord& part, const MlccEvidence& evidence);

    // Use the difference between the dielectric terminal voltages.
    // Charge and energy have their reference at the first curve point.
    MlccPoint at(double dielectric_v) const;

    // Positive current enters the positive terminal. A failed solve throws
    // an exception and leaves the previous state intact.
    MlccPoint advance(const MlccPoint& previous, double current_a, double dt_s,
                      double end_time_s, unsigned max_iterations = 48) const;

    // Select one capacitor by its exact name in the item 407 deck (for example, Cx1).
    // Keep the other branches linear. The step size is an upper limit.
    MlccPulse load_step(const PdnCavityStep& step, std::string_view capacitor,
                        std::string_view engine = "native", unsigned max_iterations = 48) const;

private:
    std::string part_;
    std::vector<MlccPoint> knots_;
    MlccPoint solve(const MlccPoint& previous, double drive_v, double voltage_scale,
                    double charge_scale, double target_c, double time_s, unsigned limit) const;
};
}  // namespace kr
