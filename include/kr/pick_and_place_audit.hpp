// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

namespace kr {

struct PickAndPlaceOptions {
    std::string csv;
    // units,side,origin,bottom-x,smd,through-hole,dnp. No implicit defaults.
    std::string profile;
    // Local schema 1 table. Absence selects the native position format.
    std::optional<std::string> orientations_json = {};
};

enum class PositionIssue { Unassessed, Missing, Extra, Duplicate, Excluded, Package, Side, X, Y, Rotation };

struct PositionFinding {
    PositionIssue issue;
    std::string object_id, reference, message;
    std::size_t row = 0;  // Header is row 1. Zero means no source row.
    std::optional<double> error, limit;
    std::string units;
};

struct PickAndPlaceReport {
    std::string profile, csv_sha256;
    std::string orientations_sha256, assembler;
    std::string status = "verified";
    std::size_t expected = 0, matched = 0;
    std::vector<PositionFinding> findings;
};

const char* position_issue_code_name(PositionIssue issue);
PickAndPlaceReport audit_pick_and_place(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                        const PickAndPlaceOptions& options);
std::string format_pick_and_place_json(const PickAndPlaceReport& report);

}  // namespace kr
