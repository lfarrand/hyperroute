// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Keys include the canonical unit, e.g. pickup_mV. Missing measurements stay absent.
struct PhysicsRevisionSample {
    bool ok = true;
    std::map<std::string, std::string> settings;
    std::map<std::string, double> measurements;
    std::string severity;
};

struct PhysicsRevisionRow {
    std::string kind;  // pair, load_case or finding
    std::map<std::string, std::string> identity;
    std::optional<PhysicsRevisionSample> baseline, candidate;
    std::string status;
    std::vector<std::string> differing_parameters;
    std::map<std::string, double> delta;  // candidate minus baseline, canonical units
    std::optional<double> improvement_ratio;  // baseline pickup / candidate pickup
    std::string ratio_reason;
};

struct PhysicsRevisionDiff {
    std::string baseline_sha256, candidate_sha256, displayed_board_sha256;
    bool baseline_ok = false, candidate_ok = false;
    bool displayed_board_needs_extraction = false;
    bool has_individual_regression = false;
    double resolution_floor_mV = 0;
    std::vector<PhysicsRevisionRow> rows;  // regressions first, then by kind and identity

    std::string json() const;
    std::string html() const;
    std::string text() const;
};

class PhysicsRevisionDiffEngine {
public:
    // Read two schema_version 1 JSON reports (see docs/ARCHITECTURE.md, item 729).
    // The caller supplies the SHA-256 of the board bytes currently on screen.
    // Throws std::invalid_argument on ambiguous inputs or malformed reports.
    static PhysicsRevisionDiff compare(std::string_view baseline_json,
                                       std::string_view candidate_json,
                                       std::string_view displayed_board_sha256,
                                       double resolution_floor_mV = 0);
};

}  // namespace kr
