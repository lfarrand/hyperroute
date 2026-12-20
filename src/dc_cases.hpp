// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <string_view>

namespace kr {
struct ThermalDcBoard;

struct DcCaseReports {
    std::string json;
    std::string html;
};

// Run each case on a copy. Throw on invalid input or a failed solve before writing a report.
DcCaseReports simulate_dc_cases(const ThermalDcBoard& board, std::string_view input, bool html);
}  // namespace kr
