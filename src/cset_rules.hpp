// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/constraint_workbook.hpp"

namespace kr::detail {
struct BoundSets {
    CSetLibrary library;
    PassiveDiscovery discovery;
    std::map<std::string, CSetView> nets;
    std::vector<DruRule> rules;
};
BoundSets bind_sets(const CSetDocument& doc, const KiCadPcb& board, const KiCadDesignRules& rules,
                    const DruRuleEngine& engine, const std::map<WorkbookCell, double>& protected_cells,
                    std::map<CSetField, double> floors, DruEngineConfig& config);
} // namespace kr::detail
