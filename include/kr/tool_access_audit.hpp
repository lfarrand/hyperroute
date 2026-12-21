// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class ToolAccessIssue { Before, Fixed, Cycle, Unassessed };

struct ToolAccessFinding {
    ToolAccessIssue issue;
    std::string target, blocker;
    std::optional<double> gap_um;
    int required_um = 0;
};

struct ToolAccessReport {
    std::string side, status;
    std::vector<ToolAccessFinding> findings;
    std::vector<std::string> cycle, order;
};

// Use board coordinates and outward heights on the selected face. The order
// contains only installation steps that passed a second, sequential check.
ToolAccessReport audit_tool_access(const AssemblyVariantReport& assembly, std::string_view config_json);
const char* tool_access_code_name(ToolAccessIssue issue);
std::string format_tool_access_json(const ToolAccessReport& report);

}  // namespace kr
