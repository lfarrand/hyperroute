// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Native physical board DRC checker for seeded defect-injection parity (Plan Item 849).
// Runs HyperRoute's own C++ zone refiller, exact clearance checker, route verifier,
// physical copper-connectivity graph, and hygiene checks on a KiCad board without any
// defect hints or KiCad CLI oracle input.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct PhysicalDrcItem {
    std::string uuid;
    std::string description;
    double x_mm = 0.0;
    double y_mm = 0.0;
};

struct PhysicalDrcRow {
    std::string drc_type;  // "clearance", "shorting_items", "tracks_crossing",
                           // "unconnected_items", "track_dangling", "via_dangling",
                           // "solder_mask_bridge"
    std::string severity;  // "error" or "warning"
    std::string layer;
    std::vector<PhysicalDrcItem> items;
    std::string source;    // "local_clearance", "refilled_zone", "connectivity", "hygiene_audit"
    std::string detail;
};

struct PhysicalDrcReport {
    bool ok = true;
    bool zones_refilled = false;
    bool verify_routes_ran = false;
    std::size_t verify_routes_violations = 0;
    std::size_t verify_routes_foreign_violations = 0;
    std::vector<std::string> problems;
    std::vector<PhysicalDrcRow> violations;
    std::vector<PhysicalDrcRow> unconnected_items;
};

PhysicalDrcReport check_board_physical_drc(
    std::string_view pcb_text,
    std::optional<std::string_view> project_text = std::nullopt,
    std::optional<std::string_view> dru_text = std::nullopt);

PhysicalDrcReport check_board_physical_drc_file(const std::string& pcb_path);

std::string physical_drc_report_to_json(const PhysicalDrcReport& report);

}  // namespace kr
