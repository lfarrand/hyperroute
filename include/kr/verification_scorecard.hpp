// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr {

struct VerificationIdentity {
    std::string board_id;
    std::string variant_id;
    std::string board_sha256;  // Canonical lower-case SHA-256 of the displayed board.
    bool operator==(const VerificationIdentity&) const = default;
};

struct VerificationSnapshot {
    VerificationIdentity active;
    std::string job_id;
    std::set<std::string> required = {"BOM_STOCK", "EM_SI", "SPICE", "ERC_DRC_PARITY",
                                      "DFM_DFA_CPL_AUDIT", "THERMAL_DC", "MECHANICAL_3D"};

    // Replace the domain's slot on every delivery, even a late or invalid result.
    // The host verifies local report provenance before supplying this v1 JSON:
    // domain, board_id, artifact_variant_id, artifact_board_sha256, job_id,
    // status (SIGNED/FAIL/SKIPPED/UNASSESSED), metric, unit, age, source_report,
    // evidence_link are strings. schema_version and check_count are integers,
    // verified is boolean. Age and metric are preformatted, never clock-derived here.
    std::map<std::string, std::string> evidence_json;

    // Open holds apply in checklist order. Approval is explicit and revision-bound.
    std::vector<std::string> manual_holds;
    std::optional<VerificationIdentity> release_approval;
};

struct VerificationGate {
    std::string domain;
    bool required = false;
    std::string status = "UNASSESSED";
    std::string icon = "?";
    std::string reason;
    std::string warning;
    VerificationIdentity artifact;
    std::string job_id, metric, unit, age, source_report, evidence_link;
};

struct VerificationSummary {
    VerificationIdentity active;
    std::string job_id;
    std::vector<VerificationGate> gates;
    int current_signed_required_gates = 0;
    int total_required_gates = 0;
    std::string auto_status, release_status, banner;
    std::vector<std::string> blocking_reasons;
    std::string count() const;
};

// One comparison, including the complete per-path CPU measurements. Failed
// checks have stable identities independent of the aggregate counts.
struct VerificationDelta {
    bool complete = false; // Ignore numeric fields when a required solve failed.
    std::string before_sha256, after_sha256, rules_sha256, models_before_sha256, models_after_sha256;
    int drc_before = 0, drc_after = 0, erc_before = 0, erc_after = 0;
    int hs_checks_before = 0, hs_checks_after = 0; // Failed electrical checks.
    double spice_margin_delta = 0, thermal_delta_c = 0;
    std::map<std::string, double> before, after;
    std::vector<std::string> faults_before, faults_after;
    std::string refusal;
    std::string json() const;
};

struct VerificationScorecard {
    static constexpr int schema_version = 1;
    VerificationSummary live_snapshot;
    std::optional<VerificationSummary> baseline_snapshot;
    std::map<std::string, std::string> deltas;  // Baseline to live, keyed by domain.

    std::optional<VerificationDelta> edit{};
    std::string json() const;
    std::string text() const;
    std::string html(bool expanded = false) const;
};

class VerificationScorecardAggregator {
public:
    // Recompute on every edit, undo, job change or report delivery. Unknown domain
    // names are configuration errors (std::invalid_argument), never silently omitted.
    static VerificationScorecard aggregate(const VerificationSnapshot& live_snapshot,
                                           const VerificationSnapshot* baseline_snapshot = nullptr);
};

}  // namespace kr
