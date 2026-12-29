// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct DfmKey {
    std::string supplier_id, eq_id;
    auto operator<=>(const DfmKey&) const = default;
};

// Panel coordinates point right and down. The origin is the panel position of
// board (0,0). Undo rotation before undoing a bottom-view X reflection.
struct DfmFrame {
    std::int64_t origin_x_nm = 0, origin_y_nm = 0;
    int clockwise_degrees = -1;  // Unknown until declared, including zero.
    bool mirror_bottom_x = false;
};
using DfmFrames = std::map<std::string, DfmFrame>;  // keyed by instance_id

struct DfmAnchor {
    std::string category, rule_id, process, instance_id, feature_id, layer, refdes, net;
    std::int64_t x_nm = 0, y_nm = 0;
    auto operator<=>(const DfmAnchor&) const = default;
};

enum class DfmState {
    Open, Investigating, FixedInCandidate, WaivedWithRationale, FabricatorAutoAdjustApproved,
    RejectedFalsePositive, VerifiedClosed, Reopened, StaleResubmissionRequired
};

struct DfmDecision {
    DfmState disposition = DfmState::Open;
    std::string resolution_note;
    std::string reviewer_id, acknowledged_modification, signed_waiver_id;
};

enum class DfmCheck { Unknown, LocalRuleCheck, SupplierReaudit };

// The caller supplies an actual check result, including the inspected feature
// and package. A missing row in an inspection is never evidence of clearance.
struct DfmEvidence {
    DfmKey key;
    DfmAnchor anchor;
    std::string submission_package_sha256, candidate_sha256, report_id;
    DfmCheck check = DfmCheck::Unknown;
    bool cleared = false;
    std::size_t inspection_round = 0;  // One-based, even when a waiver retains the same package.
};

struct DfmFinding {
    DfmAnchor anchor;
    std::string severity, submission_package_sha256, proposed_modification;
    std::size_t reported_round = 0;
    std::string previous_eq_id;  // A recurrence can be renumbered by the supplier.
    DfmState state = DfmState::Open;
    std::string disposition_sha256;
    std::optional<DfmDecision> decision;
    std::optional<DfmEvidence> evidence;
};

struct DfmRound {
    std::string baseline_sha256, candidate_sha256;
    std::map<DfmKey, DfmFinding> findings;
};

class SupplierDfmLoop {
public:
    explicit SupplierDfmLoop(std::string submission_package_sha256);

    // JSON array or headered CSV. Coordinates are x_mm,y_mm in board space.
    // For panel reports supply instance_id and its known frame. Alternatively
    // use x,y with explicit units (mm, mil, in). Supply process, rule_id and
    // feature_id when needed to distinguish co-located rules and objects.
    // The category is the rule when rule_id is omitted. Invalid batches throw
    // std::invalid_argument without changing the round.
    void ingest_json(std::string_view report, const DfmFrames& frames = {});
    void ingest_csv(std::string_view report, const DfmFrames& frames = {});
    void set_candidate(std::string sha256);
    void investigate(const DfmKey& key);
    void dispose(const DfmKey& key, const DfmDecision& decision);
    void verify(const DfmEvidence& evidence);
    void reopen(const DfmKey& key);

    bool resubmission_ready() const;
    void resubmit();
    const DfmRound& current() const { return current_; }
    const std::vector<DfmRound>& history() const { return history_; }
    std::string response_json() const;
    std::string response_csv() const;

private:
    void ingest(const std::vector<std::map<std::string, std::string>>& rows, const DfmFrames& frames);
    DfmRound current_;
    std::vector<DfmRound> history_;
};

}  // namespace kr
