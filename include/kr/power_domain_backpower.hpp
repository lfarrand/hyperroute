// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/mcu_cosim_bridge.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr::backpower {

enum class Rating { unknown, supply_relative, fixed_voltage };
struct Pin {
    std::string name, datasheet;
    Rating rating = Rating::unknown;
    double maximum_v = 0; // Offset above local VDD for supply_relative.
    // Forward Shockley fit at the declared corner, independent of abs-max.
    double saturation_a = 0, ideality_times_thermal_v = 0;
};

enum class Pull { unknown, always_on, switched, absent };
struct Line {
    std::string net;
    std::vector<Pin> pins; // Behind the optional, open isolation FET.
    Pull pull = Pull::unknown;
    double pull_ohm = 0, vil_v = 0;
    bool isolated = false;
    // State of the live MCU, if fitted. A sampled high does not prove a pull-up.
    // Supply the retained configuration separately from the sampled level.
    std::optional<mcu_cosim::Sample> mcu;
    std::optional<double> retained_pull_ohm, drive_low_ohm;
};

// One switched-off rail per network. Supply each independent network for
// each power/firmware mode. All of its lines share the solved rail voltage.
struct OffState {
    std::string mode, rail;
    double always_on_v = 0, por_assert_v = 0, off_load_ohm = 0;
    std::optional<double> discharge_ohm; // Absent means no quick discharge.
    std::vector<Line> lines;
};

struct LineResult {
    std::string net;
    double bus_v, clamp_a, source_a;
    bool operator==(const LineResult&) const = default;
};
struct Finding {
    std::string code, subject;
    std::vector<std::string> ranked_fixes;
    bool operator==(const Finding&) const = default;
};
struct Result {
    std::string mode, rail;
    bool assessed = false;
    double rail_v = 0, por_margin_v = 0, battery_a = 0, discharge_a = 0;
    std::vector<LineResult> lines;
    std::vector<Finding> findings;
    bool operator==(const Result&) const = default;
};

// An empty state list yields one unassessed result.
std::vector<Result> audit(std::span<const OffState> states);

} // namespace kr::backpower
