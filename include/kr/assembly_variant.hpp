// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <optional>
#include <string>
#include <vector>

namespace kr {

// An empty name selects the base assembly. The caller owns the export profile.
struct AssemblyVariantOptions {
    std::string project_json;
    std::string variant;
    std::optional<std::string> bom_csv;
    std::optional<std::string> bom_variant;
    std::optional<std::string> bom_revision;
    bool exclude_dnp = false;
};

struct AssemblyPart {
    std::string uuid, path, object_id;
    std::string reference, package, value, mpn;
    std::string reference_source, package_source, value_source, mpn_source;
    bool dnp = false;
    bool exclude_from_bom = false;
    bool exclude_from_pos_files = false;
    std::string dnp_source, bom_source, position_source;
    bool in_bom = false;
    bool in_position_file = false;
    std::string bom_reason, position_reason;
    std::string status;
    Vec2 position_um;
    std::string layer;
    std::size_t top_level_index = 0;  // Source footprint, also after sorting the list.
    std::string manufacturer;
};

enum class AssemblyIssue { Unassessed, Duplicate, Quantity, Missing, Extra, Alternate, Fit };

struct AssemblyFinding {
    AssemblyIssue issue;
    std::string object_id, reference, message;
    std::size_t row = 0;
};

struct AssemblyVariantReport {
    std::string variant, revision;
    std::string board_sha256, project_sha256, bom_sha256;
    bool exclude_dnp = false;
    std::vector<AssemblyPart> parts;
    std::vector<AssemblyFinding> findings;
};

const char* assembly_issue_code_name(AssemblyIssue issue);
AssemblyVariantReport audit_assembly_variant(const KiCadPcb& pcb, const AssemblyVariantOptions& options);
std::string format_assembly_variant_json(const AssemblyVariantReport& report);

}  // namespace kr
