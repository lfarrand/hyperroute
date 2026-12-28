// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <string_view>

namespace kr {

struct IntervalReport {
    bool passed;
    std::string json;
};

// Check all records in the input array. See the input format in README.md.
// Throw std::invalid_argument for incorrect data and std::overflow_error for arithmetic overflow.
IntervalReport verify_intervals(std::string_view input);

}  // namespace kr
