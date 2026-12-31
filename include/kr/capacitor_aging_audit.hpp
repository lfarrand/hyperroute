// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/capacitor_eol_aging.hpp"

#include <string>

namespace kr {
struct KiCadPcb;
struct PdnImpedanceReport;

// Add the corner results to the PDN rail notes. Return the same text for the CLI.
// Reject incomplete inputs. A board does not specify the control loop by default.
std::string audit_capacitor_aging(const KiCadPcb&, PdnImpedanceReport&, unsigned years);

// Keep all candidates in input order for each pulse duration.
struct PulseScreen {
    double duration_s;
    std::vector<HoldUp> results;
    std::optional<StorageKind> least_drop;  // Only include parts that can supply the pulse.
};
std::vector<PulseScreen> screen_pulse_holdup(std::span<const PulseStorage> parts, double initial_v,
                                             double current_a, double rise_s,
                                             std::span<const double> durations_s);
}  // namespace kr
