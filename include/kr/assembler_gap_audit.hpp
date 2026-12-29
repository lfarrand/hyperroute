// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/fab_profile_audit.hpp"

namespace kr {

struct DecouplingPlan;
struct PlacementBoard;
struct PlacementPart;

struct AssemblerGapRule {
    std::string first_type;
    std::string second_type;
    std::int64_t side_gap_nm = 0;
    std::int64_t end_gap_nm = 0;
};

struct AssemblerProfile {
    std::string assembler;
    FabLimitSource source;  // Page, read_on, conditions and confirmation for the table.
    std::string measurement_basis = "body_to_body";  // Oriented local F.Fab / B.Fab bounds.
    std::vector<AssemblerGapRule> pairs;  // Unordered. Only listed pairs are checked.
    std::string version{};
    std::string effective_date{};
};

// The supplier gives one value per pair. A caller may set separate side and end limits.
std::optional<AssemblerProfile> lookup_assembler_profile(std::string_view name);

struct AssemblerPairCounts {
    AssemblerGapRule rule;
    std::size_t assessed = 0;
    std::size_t violations = 0;
    std::size_t near = 0;  // At most 2 mm apart, inclusive.
};

struct AssemblerGapFinding {
    std::string first_ref;
    std::string second_ref;
    std::string first_type;
    std::string second_type;
    std::int64_t measured_nm = 0;  // Euclidean gap rounded once to the nearest nm.
    std::int64_t limit_nm = 0;
    std::string contact;  // "side" or "end"
    std::string assembler;
    FabLimitSource source;
    bool decoupling_conflict = false;  // Item 328 keeps priority. No placement changes.
    std::string capacitor{};
    std::string supply_pin{};
    std::int64_t proximity_limit_nm = 0;
    std::string proximity_source{};
};

struct UnassessedPackage {
    std::string reference;
    std::string footprint;
    std::string reason;
};

struct AssemblerGapReport {
    std::vector<AssemblerPairCounts> counts;  // Profile order, including zero counts.
    std::vector<UnassessedPackage> not_assessed;
    std::vector<AssemblerGapFinding> findings;  // Below limit only.
    std::vector<AssemblerGapFinding> near_pairs;  // Includes passing pairs up to 2 mm.
    std::size_t unlisted_packages = 0;  // Known types absent from the profile.
};

// A library name alone cannot establish a package. Returns "not_assessed" on doubt.
std::string assembler_package_type(const PlacementPart& part);

// Supply the PCB that produced placement for its DNP flags. A null profile disables
// this audit. An incomplete, ambiguous or unsupported profile throws invalid_argument.
// End means the nearest gap runs along the chip pad axis, side across it. For
// non-chips use the long body axis (local X for a square). At a corner tie or
// mixed side/end contact use the stricter applicable limit.
AssemblerGapReport audit_assembler_gaps(const KiCadPcb& pcb, const PlacementBoard& placement,
                                        const AssemblerProfile* profile = nullptr,
                                        const DecouplingPlan* decoupling = nullptr);

}  // namespace kr
