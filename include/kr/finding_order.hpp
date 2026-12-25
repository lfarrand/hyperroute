// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// The order of the findings in the audit report, and one page for each finding (plan item 382).
#pragma once

#include "kr/geometry.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr {

struct KiCadPcb;
struct UnifiedAuditResult;

// What a finding can do to the circuit. A group does not change a severity, the verdict or the exit code.
enum class FindingGroup { CannotWork, Unreliable, QualityOrCost };
inline constexpr FindingGroup kFindingGroups[] = {FindingGroup::CannotWork, FindingGroup::Unreliable,
                                                  FindingGroup::QualityOrCost};
const char* finding_group_id(FindingGroup group);     // "circuit_cannot_work"
const char* finding_group_title(FindingGroup group);  // "The circuit cannot work"

struct FindingGroupRow {
    std::string_view code;
    FindingGroup group;
    std::string_view symptom;  // File name without .md in docs/troubleshooting.
};
// Every finding code, in the order of the report.
std::span<const FindingGroupRow> finding_group_table();
// These functions throw std::logic_error for a code that has no group.
std::size_t finding_code_rank(std::string_view code);
FindingGroup finding_group(std::string_view code);
std::string_view finding_symptom(std::string_view code);

// The facts of one finding. An empty text or value means that the finding does not give it.
struct FindingRecord {
    std::string code;
    std::string check;      // the section of the audit JSON, such as "open_pins"
    std::string severity;
    std::string object;     // "U506 pin 3", "net GND on F.Cu"
    std::string reference, pad, net, layer;
    std::string other;      // the second object, as the check names it
    std::optional<Vec2> position_um, end_um;
    std::optional<double> measured, limit;
    std::string limit_kind;  // "minimum", "maximum" or "target" if there is a limit
    std::string units;
    std::string message;
};

// Findings with one code on one object. The first finding is the worst one.
struct JoinedFinding {
    int number = 0;  // 1 is the first finding of the report
    std::vector<FindingRecord> findings;
};

struct FindingOrder {
    std::vector<JoinedFinding> rows;
    // Failed checks that have no finding code: the section of the audit JSON and the count.
    std::vector<std::pair<std::string, int>> without_code;

    int rows_in(FindingGroup group) const;
    int findings_in(FindingGroup group) const;
};

// Join and number the findings. The result does not depend on the order of the input.
std::vector<JoinedFinding> order_findings(std::vector<FindingRecord> records);

// Collect the findings of a completed audit. The two counts are those of the verdict.
FindingOrder build_finding_order(const UnifiedAuditResult& audit, const KiCadPcb& pcb, int open_connections,
                                 int drc_violations);

std::string format_finding_order_json(const FindingOrder& order);
std::string render_finding_order_html(const FindingOrder& order);

// "12" is finding 12, and "12.3" is the third of the findings that it joins.
struct FindingNumber {
    int number = 0;
    int member = 1;
};
std::optional<FindingNumber> parse_finding_number(std::string_view text);
// A null pointer if the report has no finding with this number.
const FindingRecord* find_finding(const FindingOrder& order, FindingNumber number);

// One page about one finding, as SVG. Throw std::invalid_argument if find_finding gives no finding.
std::string render_finding_page_svg(const KiCadPcb& pcb, const FindingOrder& order, FindingNumber number,
                                    std::string_view board_name);

// A text from a board for HTML and SVG. It has no markup, no control characters and no invalid UTF-8.
std::string finding_text(std::string_view text);
// "80.5 um" or "9.182 mm"; an empty text for a value that is not finite.
std::string finding_value(double value, std::string_view units);

}  // namespace kr
