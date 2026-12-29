// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/circuit_advisor_bridge.hpp"

#include <variant>

namespace kr::activity {

// Only the host builds this table, from the fields approved for this question.
// Rows are hypotheses. Even an in-range index needs an independent check.
struct PartValue {
    std::string ref, value;
    bool operator==(const PartValue&) const = default;
};

struct Connection {
    enum class Kind { pad, pin };
    Kind kind;
    std::string ref, number, net;
    bool operator==(const Connection&) const = default;
};

struct NetValue {
    enum class Kind { clearance, width, copper_loss };
    Kind kind;
    std::string net, unit;
    int value = 0;
    // For the loss estimate only. Use class width, 25 C ambient and 10 C rise.
    int current_ma = 0, thickness_um = 0;
    bool operator==(const NetValue&) const = default;
};

struct SheetClaim {
    std::string id, ref, pin, net, document_sha256, page_sha256;
    int page = 0;
    enum class Kind { fault, check_power_pin, check_signal_pin };
    Kind kind = Kind::fault;
    bool operator==(const SheetClaim&) const = default;
};

struct CheckOpens {
    std::string net, selection_sha256;
    bool operator==(const CheckOpens&) const = default;
};

struct AnswerRow {
    std::variant<PartValue, Connection, NetValue, SheetClaim, CheckOpens> item;
    bool prerequisite = false;
    bool operator==(const AnswerRow&) const = default;
};

struct AnswerTurn {
    Selection selected{};
    // The host issues a new ID for each question. Refresh all digests, the
    // approved table and the grant on each read. Return nullopt on revocation.
    std::string id, project, revision_sha256, rules_sha256, grant_sha256;
    std::vector<AnswerRow> rows;
    bool operator==(const AnswerTurn&) const = default;
};

struct AnswerHost {
    using Current = std::function<std::optional<AnswerTurn>()>;
    Current current;

    // Mask the local decoder vocabulary before each sample. A token can span
    // several JSON fields. Empty means failure. Do not retain the predicate.
    using Mask = std::function<bool(std::string_view)>;
    std::function<std::string(std::string_view turn_id, std::span<const AnswerRow>,
                              std::string_view prefix, const Mask&)> next;

    // Trusted local readers only. Run these Python arguments without a shell
    // from the program folder. Return stdout for exits 0 and 2, else empty.
    std::function<std::string(const std::vector<std::string>&)> query;
    // Fresh item 434, 481 or 472 evidence from tools/ai_answer_evidence.py.
    std::function<std::string(const AnswerRow&)> evidence;
    // The current .kicad_pro bytes for a class dimension or loss estimate.
    // Match their digest against the turn and the item 409 file manifest.
    std::string project_rules;
    std::function<bool()> solver_expired;
};

// The display is the review surface. It has no editor or service operation.
// Re-read the current turn on every display, including after a delayed reply.
class AnswerReview {
public:
    std::string display(const Inspector& inspector, const AnswerHost::Current& current) const;
    void reject();

private:
    friend class CircuitAdvisorBridge;
    std::optional<AnswerTurn> turn_;
    std::string report_;
};

}  // namespace kr::activity
