// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/fab_profile_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/regional_stack_si.hpp"

namespace kr {

// Explicit project minima only. Net-class routing defaults are not board minima.
struct DualLimitProject {
    KiCadBoardRules rules;
    std::map<std::string, std::string> rule_severities;
    int min_resolved_spokes = 2;
    std::optional<SiRules> si{};
};

DualLimitProject parse_dual_limit_project(std::string_view project_json);

struct DrcLimitComparison {
    std::string constraint;
    std::string scope;  // Separate via and component hole/ring fabrication floors.
    std::optional<std::int64_t> project_limit_nm;
    std::optional<std::int64_t> fabrication_limit_nm;
    std::string project_severity;
    std::size_t project_violation = 0;
    std::size_t at_project_limit = 0;
    std::size_t at_fabrication_limit = 0;  // Actual production findings, independent of tolerance.
    std::size_t fabrication_only = 0;
};

struct DualLimitFinding {
    std::string constraint, scope, attribution;
    std::string layer, subject, other;
    std::int64_t x_nm, y_nm, measured_nm;
    bool fabrication_violation;
    bool operator==(const DualLimitFinding&) const = default;
};

struct DualLimitDrcReport {
    FabProfileAuditReport production;  // The sole authority for the production verdict.
    std::vector<DrcLimitComparison> limit_comparison;
    std::vector<DualLimitFinding> findings;
    std::optional<SiReport> si{};
};

// Project errors below the tolerance band are project_violation. Inside the
// inclusive band they are at_project_limit. Remaining production hits are
// fabrication_only, including those with no active project error rule.
DualLimitDrcReport reconcile_dual_limit_drc(const KiCadPcb& pcb, const DualLimitProject& project,
                                            const FabCapabilityProfile& fabrication,
                                            std::int64_t tolerance_nm = 500);

struct ThermalSpokeAudit {
    std::string reference, pad_number, pad_uuid, layer, net;
    std::int64_t x_nm, y_nm;
    int fill_spokes = 0;
    int track_exits = 0;
    int resolved_spokes = 0;
    int min_resolved_spokes = 0;
    // thermal, starved_thermal, solid, disconnected, unfilled or unsupported.
    // Only the first two have assessed spoke counts.
    std::string status;
    bool operator==(const ThermalSpokeAudit&) const = default;
};

std::vector<ThermalSpokeAudit> audit_thermal_spoke_starvation(const KiCadPcb& pcb,
                                                             int min_resolved_spokes = 2);
std::string format_dual_limit_drc_json(const DualLimitDrcReport& report,
                                       const std::vector<ThermalSpokeAudit>& pads);

}  // namespace kr
