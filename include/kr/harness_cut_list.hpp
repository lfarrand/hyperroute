// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <string_view>

namespace kr {

struct HarnessCutList {
    std::string json, csv;
};

// Use the report from cable_check.py and a separate dimensioned bundle.
// Throw std::invalid_argument before returning any rows if either input is
// incomplete or inconsistent, or std::overflow_error if a total cannot fit.
HarnessCutList harness_cut_list(std::string_view cable_report, std::string_view bundle);

}  // namespace kr
