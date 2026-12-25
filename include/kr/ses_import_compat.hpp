// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Specctra session (.ses) import compatibility checker for Altium Designer
// and Cadence Allegro / OrCAD PCB Editor (Plan Item 313).
// Checks every session feature against the documented accepted list for the
// selected target tool and reports each feature that the import drops, alters,
// or rejects.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class SesImportTarget {
    Altium,
    Allegro,
};

enum class SesImportIssueCode {
    ParseError,
    DroppedSection,
    UnsupportedWire,
    UnsupportedVia,
    UnsupportedResolution,
    InvalidIdentifier,
};

enum class SesImportDisposition {
    Dropped,
    Altered,
    Rejected,
};

struct SesImportIssue {
    SesImportIssueCode code = SesImportIssueCode::ParseError;
    SesImportDisposition disposition = SesImportDisposition::Rejected;
    std::string feature;
    int line = 0;
    std::string location;
    std::string object;
    std::string message;
};

struct SesImportCompatSummary {
    std::string session_name;
    std::string base_design;
    std::string resolution_unit;
    double resolution_value = 0.0;
    int padstacks_checked = 0;
    int nets_checked = 0;
    int wires_checked = 0;
    int vias_checked = 0;
};

struct SesImportCompatReport {
    unsigned schema_version = 1;
    SesImportTarget target = SesImportTarget::Altium;
    bool compatible = false;
    bool live_vendor_verified = false;
    std::string import_path;
    SesImportCompatSummary summary;
    std::vector<std::string> accepted_features;
    std::vector<SesImportIssue> issues;
};

// Parse "altium" or "allegro" (ASCII case-insensitive). Returns std::nullopt on unknown names.
std::optional<SesImportTarget> parse_ses_import_target(std::string_view name);

// Canonical lower-case name ("altium" or "allegro").
const char* ses_import_target_name(SesImportTarget target);

// Finding and refusal code string for a compatibility issue (registered in src/finding_groups.cpp).
const char* ses_import_code_name(SesImportIssueCode code);

// Disposition string ("dropped", "altered", or "rejected").
const char* ses_import_disposition_label(SesImportDisposition disposition);

// Check Specctra .ses text against the documented accepted feature list of `target`.
SesImportCompatReport check_ses_import_compat(std::string_view ses_text, SesImportTarget target);

// Read a Specctra .ses file from disk and check it against `target`.
// Throws std::runtime_error if the file cannot be read.
SesImportCompatReport check_ses_import_compat_file(const std::string& path, SesImportTarget target);

// Serialize a deterministic, locale-independent JSON compatibility report.
std::string format_ses_import_compat_json(const SesImportCompatReport& report);

}  // namespace kr
