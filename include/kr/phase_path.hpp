// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

enum class CheckStatus {
    Pass,
    Fail,
    Unavailable,
    Deferred,
};

// Use the mean copper distance of the two legs as the station coordinate.
// Each interval has constant velocity. Apply a point delay only at its station.
struct PhaseLeg {
    Vec2 position_um;
    std::string layer;
    double copper_um = 0;
    double copper_ps = 0;
    double step_um = 0;
    double step_ps = 0;
    // A passive can have different entry and exit positions.
    std::optional<Vec2> entry_um = {};
};

struct PhaseStation {
    PhaseLeg p, n;
    double distance_um() const { return (p.copper_um + n.copper_um) * 0.5; }
};

struct PhaseLimits {
    double window_um = 0;
    std::optional<double> tolerance_ps, tolerance_um;
};

struct PhaseWindow {
    double start_um = 0, end_um = 0;
    double delta_ps = 0, delta_um = 0;
    Vec2 start_p, start_n, end_p, end_n;
    std::string start_layer_p, start_layer_n, end_layer_p, end_layer_n;
    // -1 and +1 identify the left and right limits at a delay step.
    int side = 0;
};

struct DynamicPhase {
    CheckStatus status = CheckStatus::Unavailable;
    PhaseWindow worst_time, worst_length;
    double delay_p_ps = 0, delay_n_ps = 0;
    double static_um = 0;
    std::string reason;
};

DynamicPhase check_dynamic_phase(std::span<const PhaseStation> path, const PhaseLimits& limits);

}  // namespace kr
