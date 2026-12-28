// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "kr/router.hpp"

namespace kr {

struct KiCadStackup;

enum class SerpentineUnit { Millimeters, Picoseconds };

struct SerpentinePair {
    int mate = -1;
    // Copper edge to copper edge. The maximum applies at corners too.
    double min_gap_um = 0;
    double max_gap_um = 0;
    double max_skew_um = 0;
    std::optional<double> max_skew_ps;
};

struct TrapezoidSerpentine {
    // Board coordinates, in perimeter order. The first edge selects the axis.
    std::array<Vec2, 4> corners_um{};
    int net = -1;
    std::optional<SerpentinePair> pair;
    double turn_gap_um = 0;  // edge to edge, on each leg
    SerpentineUnit unit = SerpentineUnit::Millimeters;
    double target = 0;
    double tolerance = 0;

    bool within_tolerance(double actual) const { return std::abs(target - actual) <= tolerance; }
};

struct SerpentineLeg {
    int net;
    // Measured after rounding to nanometers, in the report's unit.
    double actual;
    double shortfall;
    RoutedWire candidate;
};

struct SerpentineReport {
    SerpentineUnit unit;
    double target;
    double tolerance;
    bool matched = false;
    // Both legs must meet tolerance. On failure these hold the longest legal
    // trial (ranked by the shorter leg), or are empty if none was legal.
    std::vector<SerpentineLeg> legs;
};

// Opt in for a straight, single-layer connection per net, parallel to the
// selected axis. A pair uses equal widths on the same layer. A time target
// or a skew limit in picoseconds requires the physical stackup.
// Invalid requests throw std::invalid_argument. Only a match changes routes.
SerpentineReport fit_trapezoid_serpentine(const Board& board, RouteResult& routes,
                                          const TrapezoidSerpentine& request,
                                          const KiCadStackup* stackup = nullptr,
                                          const RouterOptions& options = {});
std::string format_serpentine_report_json(const SerpentineReport& report);

}  // namespace kr
