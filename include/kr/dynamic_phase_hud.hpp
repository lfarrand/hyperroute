// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"
#include "kr/xsignal.hpp"
#include <span>

namespace kr {

struct PhaseTravel {
    double um = 0, ps = 0;
};
// Each step joins corresponding stations on the two legs. Split at every
// bend, velocity change or component. Default progress is mean arc length.
// For a projected tuning corridor supply its longitudinal advance instead.
// Two zero-length legs are a lumped delay at the current station.
struct PhaseStep {
    PhaseTravel p, n;
    std::optional<double> advance_um = {};
};
PhaseTravel phase_trace(const StackupDelayModel&, std::string_view layer, double width_um,
                        exact::Point start_nm, exact::Point end_nm,
                        std::optional<exact::Point> arc_mid_nm = {});
PhaseTravel phase_via(const StackupDelayModel&, std::string_view from, std::string_view to);
PhaseTravel phase_lump(double package_ps, double passive_ps);

struct PhasePeak {
    double signed_value = 0, start_um = 0;
};
struct PhaseReport {
    PhaseTravel p, n, skew;
    PhasePeak length, delay;
    double span_um = 0, window_um = 0;
};
// Maximum absolute signed difference of cumulative skew over all windows,
// including the limiting values on either side of a discrete delay. A short
// route uses its entire extent. Windows are (start,end] plus the source at 0.
PhaseReport rolling_phase(std::span<const PhaseStep>, double window_um);

enum class TimingColor { Green, Yellow, Red, Unavailable };
enum class TimingUnit { Picoseconds, Micrometres };
struct TimingMeter {
    double used = 0, limit = 0;
    TimingColor color = TimingColor::Green;
    TimingUnit unit = TimingUnit::Picoseconds;
};
struct TimingLimits {
    double target_ps, tolerance_ps, relative_ps;
    PhaseTravel static_limit, dynamic_limit;
    double window_um;
};
struct TimingHud {
    PhaseReport phase;
    TimingMeter delay, relative, static_phase, dynamic_phase;
    std::uint64_t hash() const;
    bool passes() const;
};
// Supply the live route through the cursor and the bus reference arrival.
// Delay and relative meters show the worse leg. Phase meters show the more
// heavily used of the length and time budgets, in the corresponding units.
TimingHud timing_hud(std::span<const PhaseStep>, const TimingLimits&, double reference_ps);

// Use the declared series order and the package limits of the two xSignals.
DynamicPhase inspect_xsignal_phase(const KiCadPcb& pcb, const XSignalSpec& p, const XSignalSpec& n,
                                  const PhaseLimits& limits);

struct RouteTimingLimits {
    std::optional<double> max_ps, target_ps, relative_ps, static_ps, static_um;
    PhaseLimits dynamic{5000, {}, {}};
};

struct RouteTimingHud {
    DynamicPhase phase;
    std::optional<TimingMeter> delay, relative, static_phase, dynamic_phase;
};

RouteTimingHud route_timing_hud(const DynamicPhase& phase, const RouteTimingLimits& limits);

} // namespace kr
