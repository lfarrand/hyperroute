// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Insulation requirements for each pair of voltage domains (plan item 246).
//
// The user supplies the domains and every value. The program supplies none.
// A missing input, a conflict or copper without a measured shape gives unknown, never pass.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct KiCadPcb;

// The user gives these values for one pair. An empty field is a missing input.
struct InsulationRecord {
    std::optional<double> working_voltage_v;
    std::optional<double> peak_voltage_v;
    std::optional<std::string> insulation_type;
    std::optional<int> pollution_degree;
    std::optional<std::string> material_group;
    std::optional<std::string> standard;
    std::optional<std::string> edition;
    std::optional<std::string> supplied_by;
    std::optional<double> min_clearance_mm;
    std::optional<double> min_creepage_mm;
    std::optional<double> min_slot_width_mm;  // Optional. This check gives no credit for a slot.
};

// One field of a record for the checks and the reports, in a fixed order.
struct InsulationField {
    const char* name;
    std::optional<std::string> value;
    bool is_text;
    bool required;
};
std::vector<InsulationField> insulation_fields(const InsulationRecord& record);

struct InsulationDomain {
    std::string name;
    std::vector<std::string> nets;  // Exact net names or patterns with * and ?.
};

struct InsulationPair {
    std::string a, b;  // Domain names with a < b.
    InsulationRecord record;
};

struct InsulationSpec {
    std::vector<InsulationDomain> domains;  // In name order.
    std::vector<InsulationPair> pairs;      // In file order. One pair can have more than one record.

    bool empty() const { return domains.empty(); }
};

// Throw std::invalid_argument for invalid JSON, an unknown key or an impossible value.
InsulationSpec parse_insulation_json(std::string_view text);

enum class InsulationResult { Pass, Unknown, Fail };
const char* insulation_result_name(InsulationResult result);

enum class InsulationFindingKind { ClearanceLow, InputMissing, RecordConflict, NotMeasured };
const char* insulation_finding_kind_name(InsulationFindingKind kind);

struct InsulationCheck {
    std::string requirement;            // clearance or creepage
    std::optional<double> required_mm;  // Empty if a record lacks the value or if records disagree.
    InsulationResult result = InsulationResult::Unknown;
    std::optional<InsulationFindingKind> finding;
    std::vector<std::string> reasons;
};

struct InsulationPairResult {
    std::string a, b;
    std::vector<InsulationRecord> records;  // Every record for the pair, in file order.
    std::vector<std::string> missing;       // Required fields that a record lacks.
    std::vector<std::string> conflicts;     // Fields with different values.
    std::optional<double> air_distance_mm;  // Straight distance on one outer face.
    std::vector<std::string> air_between;   // The two objects at that distance.
    std::optional<double> lower_bound_mm;   // No path between the domains is shorter than this.
    std::vector<std::string> bound_through; // Copper with no domain on the path of the lower bound.
    std::vector<InsulationCheck> checks;
    InsulationResult result = InsulationResult::Unknown;  // The worst result of the checks.
};

struct InsulationDomainNets {
    std::string name;
    std::vector<std::string> nets;
};

struct InsulationReport {
    std::vector<InsulationDomainNets> domains;
    std::vector<InsulationPairResult> pairs;

    bool empty() const { return pairs.empty(); }
    int count(InsulationResult result) const;
};

// Check every pair of declared domains. A pair without a record is unknown.
InsulationReport audit_insulation(const KiCadPcb& pcb, const InsulationSpec& spec);
std::string format_insulation_json(const InsulationReport& report);

}  // namespace kr
