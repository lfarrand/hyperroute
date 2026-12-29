// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Exact value in the unit of the row. The denominator is positive.
struct RuleFormulaValue {
    std::int64_t numerator = 0;
    std::int64_t denominator = 1;

    // Print a terminating decimal or a reduced fraction. Do not round a limit.
    std::string text() const;
    bool operator==(const RuleFormulaValue&) const = default;
};

struct RuleFormulaStep {
    std::string name;
    std::string expression;
    std::string unit;
    RuleFormulaValue calculated;
    std::optional<RuleFormulaValue> native_floor;
    RuleFormulaValue effective;

    bool operator==(const RuleFormulaStep&) const = default;
};

struct RuleFormulaResult {
    // Dependencies precede their users. An error leaves no usable partial trace.
    std::vector<RuleFormulaStep> trace;
    std::string error;

    bool ok() const { return error.empty(); }
};

// One row per line, for example:
//   class.bus.delay ps = 100 ps
//   region.edge.delay ps = class.bus.delay + 10 ps
//   path.DQ0.delay ps = region.edge.delay + 10 ps
// Supply the native minimum for each protected name separately (e.g. "0.2 mm").
// References use the effective value. Call again after any edit. No state is shared.
RuleFormulaResult evaluate_rule_formulas(
    std::string_view table, const std::map<std::string, std::string>& native_floors = {});

}  // namespace kr
