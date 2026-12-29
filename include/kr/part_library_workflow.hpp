// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct PartRequest {
    std::string request_id, requester, manufacturer, mpn, datasheet_sha256;
    std::string package_code, target_library, needed_by_project;
    std::map<std::string, std::string> parametric_fields;
    int expected_pin_count = 0;  // Optional at intake. The datasheet count is mandatory at review.
};

// Evidence supplied by the asset reader. Each physical pad is either mapped once
// or identified as a non-signal anchor ("thermal" or "mechanical").
struct PartAssets {
    std::string symbol_sha256, footprint_sha256, model3d_sha256, pin_map_sha256;
    std::vector<std::string> symbol_pins, footprint_pads;
    std::map<std::string, std::string> pin_to_pad, pad_anchors;
    int datasheet_pin_count = 0;
    bool ipc7351_courtyard = false, silkscreen = false, pin1_indicator = false;
    int body_height_um = 0, orientation_degrees = -1;
    std::string lifecycle, rohs, reach, exemption_reason;

    bool operator==(const PartAssets&) const = default;
};

enum class PartState {
    DRAFT, DUPLICATE_CHECKED, ASSETS_ATTACHED, CHECKLIST_PASSED, IN_REVIEW,
    APPROVED_RELEASED, REJECTED_REWORK, DEPRECATED_SUPERSEDED
};

enum class PartDisposition { Approve, Reject, Deprecate };

struct LibraryPartMatch {
    std::string request_id;
    bool same_order_code = false, similar_mpn = false, equivalent_parameters = false;
};

struct PartSubmission {
    std::string canonical_id;
    std::vector<LibraryPartMatch> matches;
    std::string conflict;  // Nonempty means the request was recorded but cannot be used.
};

struct PartRecord {
    PartRequest request;
    PartAssets assets;
    PartState state = PartState::DRAFT;
    std::size_t revision = 0;
    std::string author_id, review_sha256, reviewer_id, reason, replacement_id;
};

struct PartPromotion {
    std::string request_id, target_library, manufacturer, mpn, package_code;
    std::size_t revision;
    std::string review_sha256, reviewer_id;
};

// One workflow owns the pending requests and released catalog. Invalid commands
// throw std::invalid_argument. Only canonical IDs can change the shared record.
class PartLibraryWorkflow {
public:
    explicit PartLibraryWorkflow(bool require_independent_reviewer = true);

    PartSubmission submit(const PartRequest& request);
    void attach(const std::string& id, const std::string& author_id, PartAssets assets,
                std::string revised_package = {});
    // Empty findings advance to CHECKLIST_PASSED (ready for review).
    std::vector<std::string> check(const std::string& id);
    std::string begin_review(const std::string& id);
    void decide(const std::string& id, const std::string& review_sha256,
                std::string reviewer_id, PartDisposition disposition,
                std::string reason = {}, std::string replacement_id = {});

    // Unknown IDs throw std::out_of_range. A lookup never creates a draft.
    const PartRecord& record(const std::string& id) const;
    const std::map<std::string, PartPromotion>& catalog() const { return catalog_; }

    // Canonical schema 1. Replay validates every event, including decisions and
    // the derived catalog. The caller chooses the policy independently of the log.
    std::string to_json() const;
    std::string audit_sha256() const { return audit_sha256_; }
    static PartLibraryWorkflow from_json(std::string_view json, bool require_independent_reviewer = true);

private:
    bool independent_;
    std::set<std::string> submitted_;
    std::map<std::string, PartRecord> records_;
    std::map<std::string, PartPromotion> catalog_;
    std::vector<std::string> events_;
    std::string audit_sha256_;

    PartRecord& lookup(const std::string& id);
    void log(const PartRecord& part, const std::string& action, const std::string& details);
};

}  // namespace kr
