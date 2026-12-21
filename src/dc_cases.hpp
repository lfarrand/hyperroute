// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace kr {
struct ThermalDcBoard;

struct UnknownDcField : std::invalid_argument {
    using std::invalid_argument::invalid_argument;
};

struct DcCaseReports {
    std::string json;
    std::string html;
};

// Run each case on a copy. Throw on invalid input or a failed solve before writing a report.
// Optional `part_vmin_by_ref` provides fallback per-reference minimum supply voltages (V)
// resolved from cached part data (Plan Item 188).
DcCaseReports simulate_dc_cases(
    const ThermalDcBoard& board,
    std::string_view input,
    bool html,
    const std::map<std::string, double>* part_vmin_by_ref = nullptr);
}  // namespace kr
