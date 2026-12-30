// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct PlmBomLine {
    std::string line_id;  // Persistent across IPN renames, unique in the assembly.
    std::string ipn, revision, value, manufacturer, mpn;
    std::vector<std::string> aml;  // Approved alternate identifiers.
    std::vector<std::string> refdes;
    int quantity = 0;  // Nominal placements, including DNP.
    std::string variant;
    bool dnp = false;
    std::int64_t unit_cost_micros = 0;
    int lead_time_days = 0;
    std::string lifecycle;

    bool operator==(const PlmBomLine&) const = default;
};

// Normalized snapshots are immutable. Parsed snapshots retain the digest of the
// original bytes. In-memory snapshots use the canonical JSON digest.
class PlmBomSnapshot {
public:
    PlmBomSnapshot(std::string revision, std::vector<PlmBomLine> lines);
    static PlmBomSnapshot from_json(std::string_view bytes);
    static PlmBomSnapshot from_csv(std::string_view bytes);
    std::string json() const;
    std::string csv() const;
    const std::string& revision() const { return revision_; }
    const std::string& sha256() const { return sha256_; }
    const auto& lines() const { return lines_; }

private:
    std::string revision_, sha256_;
    std::map<std::string, PlmBomLine> lines_;
};

struct PlmConflictAcknowledgement {
    std::string line_id;
    std::string conflict_sha256;
    std::string resolution;  // KEEP_PLM, USE_ENGINEERING or REVOKE.
    std::string reviewer_id;
    int sequence = 0;  // Positive and increasing per conflict, including revocations.

    bool operator==(const PlmConflictAcknowledgement&) const = default;
};

struct PlmBomHandoff {
    bool ready_for_plm_import = false;
    std::string manifest_json;
    std::string redlines_csv;  // Header only for an empty delta.
};

// Offline only. Invalid snapshots, revision skew and stale or contradictory
// decisions throw std::invalid_argument. Pending decisions keep the order on hold.
class PlmBomReconciler {
public:
    PlmBomReconciler(PlmBomSnapshot approved_baseline, PlmBomSnapshot plm_released_export,
                     PlmBomSnapshot engineering_candidate);
    void acknowledge(const PlmConflictAcknowledgement& decision);
    // Apply a partial conflict_acknowledgements array atomically.
    void import_acknowledgements(std::string_view json);
    PlmBomHandoff handoff() const;

private:
    void validate(const PlmConflictAcknowledgement& decision) const;
    PlmBomSnapshot baseline_, released_, candidate_;
    std::map<std::string, std::string> conflicts_;
    std::map<std::string, PlmConflictAcknowledgement> decisions_;
};

}  // namespace kr
