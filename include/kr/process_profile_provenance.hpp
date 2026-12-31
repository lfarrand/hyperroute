// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <vector>

namespace kr {

struct FabCapabilityProfile;

enum class ProcessHdiClass { Unspecified, Standard, Microvias };

struct ProcessConditions {
    int min_layers = 0, max_layers = 0;
    double min_copper_oz = 0, max_copper_oz = 0;  // nominal outer foil
    std::string surface_finish;
    double board_thickness_mm_min = 0, board_thickness_mm_max = 0;
    ProcessHdiClass hdi_class = ProcessHdiClass::Unspecified;
    bool allow_one_oz_inner = false;  // multilayer services otherwise require 0.5 oz
};

struct ProvenancedLimit {
    std::string key;
    double value_um = 0;
    std::string supplier_page_url, date_read_iso;
    ProcessConditions conditions;
    bool confirmed = true;  // a dated but disputed reference cannot verify a board
};

struct VersionedProcessProfile {
    std::string profile_id, version, supplier;
    std::vector<ProvenancedLimit> limits;
};

// These are narrowly scoped checks. A pass covers only the named limits in
// the report. The ENIG, 1.6 mm selection is our audit scope, not a claim
// that the supplier excludes other finishes or thicknesses.
const std::vector<VersionedProcessProfile>& shipped_process_profiles();
bool validate_profile_provenance(const VersionedProcessProfile& profile);
// Check every populated built-in value, including ratios, prices and via
// protection. Confirmation and completeness are separate questions.
bool validate_builtin_fab_provenance(const FabCapabilityProfile& profile);

struct ProcessProfileBoard {
    int layer_count = 0;
    double outer_copper_oz = 0, inner_copper_oz = 0;  // zero inner for two layers
    std::string surface_finish;
    double board_thickness_mm = 0;
    // Negative means unmeasured. Zero is a real measurement. Supply the
    // component PTH ring, the wall-to-copper gap named by the profile
    // (outer PTH or inner via), and the minimum mechanical via drill.
    double min_trace_um = -1, min_space_um = -1, min_annular_ring_um = -1;
    double min_drill_to_copper_um = -1, min_drill_um = -1;
    bool has_microvias = false, copper_graphics_present = false;
};

enum class ProfileAuditVerdict { Pass = 0, Incomplete = 2, Failed = 3 };
enum class ProfileFindingKind { ConditionMismatch, FabUnverifiedLimit, BelowLimit };

struct ProfileAuditFinding {
    ProfileFindingKind kind;
    std::string profile_version, limit_key, board_value, expected_condition;
    double required_um;
    std::string supplier_page_url, date_read_iso;
};

struct ProcessProfileAudit {
    VersionedProcessProfile profile;
    ProfileAuditVerdict verdict = ProfileAuditVerdict::Incomplete;
    std::vector<ProfileAuditFinding> findings;
    int exit_code() const { return static_cast<int>(verdict); }
};

ProcessProfileAudit audit_process_profile(const VersionedProcessProfile& profile, const ProcessProfileBoard& board);
std::string format_process_profile_json(const ProcessProfileAudit& audit);
std::string format_process_profile_text(const ProcessProfileAudit& audit);

}  // namespace kr
