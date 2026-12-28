// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct KiCadPcb;
struct ThermalDcBoard;
struct ProtectionCheckSpec;

struct UnsupportedSupplyMemory : std::invalid_argument {
    using std::invalid_argument::invalid_argument;
};

struct UnknownDcField : std::invalid_argument {
    using std::invalid_argument::invalid_argument;
};

struct DcCaseReports {
    std::string json;
    std::string html;
    std::vector<std::string> warnings;
    bool strict_current_failed = false;
};

// Check the initial state and each state that the permitted events can reach.
DcCaseReports check_supply_order(const KiCadPcb& pcb, std::string_view input, bool html,
                                 const std::vector<ProtectionCheckSpec>& protection,
                                 const std::string& project_path = {});

// Run each case on a copy. Throw on invalid input, stale zone fills, or a failed solve before writing a report.
// Optional `part_vmin_by_ref` provides fallback per-reference minimum supply voltages (V)
// resolved from cached part data (Plan Item 188).
// Optional `source_pcb` supplies native KiCad zones, arcs, exact pad shapes, and net ties
// for exact integer zone-fill checking (Plan Item 325).
DcCaseReports simulate_dc_cases(
    const ThermalDcBoard& board,
    std::string_view input,
    bool html,
    const std::map<std::string, double>* part_vmin_by_ref = nullptr,
    const KiCadPcb* source_pcb = nullptr);
}  // namespace kr
