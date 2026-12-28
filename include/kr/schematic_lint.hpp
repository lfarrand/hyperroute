// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct SchematicFinding {
    std::string code, object, related;
    double x_mm, y_mm;
};

struct SchematicLintReport {
    std::vector<SchematicFinding> findings;
    bool passed() const { return findings.empty(); }
    std::string json() const;
};

// Check one sheet. Do not start KiCad or read library files.
SchematicLintReport lint_schematic(std::string_view sheet);

// An empty output path selects a check only. Open the target only after all checks pass.
SchematicLintReport preflight_schematic_plan(std::string_view plan,
                                            const std::filesystem::path& output = {});

}  // namespace kr
