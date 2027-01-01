// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <iosfwd>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::msri {

// Supply the file bytes, including the complete database image for SQLite.
// Use one currency. The price unit is one millionth of this currency.
enum class Format { csv, json, sqlite };
struct Line {
    std::string primary;
    int per_board{};
    std::vector<std::string> in_use{}, approved{};
    // Supply the design pin map digest for all lines that have other sources.
    std::string verified_pinout_sha256{};
};
struct Horizon {
    int days{};
    double nrnd_pct{}, eol_pct{}, active_pct{}, ltb_pct{};
};
struct Risk {
    double index{}, lead_sigma_days{};
    std::vector<Horizon> curve;
    double lead_mean_days{}, lead_variance_days2{};
    int lead_p95_days{};
    int active_sources{}; // Sources with stock before EOL.
    double shortage_pct{};
};
struct Outage {
    std::string kind, name;
    int halted_boards{};
    double build_pct{}, lines_pct{};
    std::vector<std::string> short_lines;
    double exposed_placements_pct{}; // Equal shares before the loss.
};
struct Assessment {
    Risk bom;
    Outage baseline; // Shortages before the loss of a source.
    std::vector<Outage> outages;
    long long board_micros{}; // Use the primary quote for each placement.
};
struct Scenario {
    std::string primary, alternate;
    long long delta_micros{};
    double new_bom_index{}, reduction_per_currency{};
    int unit_before_micros{}, unit_after_micros{};
    Assessment after;
};
struct Report : Assessment {
    int age_days{};
    long long age_seconds{};
    std::string snapshot_timestamp;
    std::map<std::string, Risk> parts;
    std::vector<Scenario> ranking;
    std::map<std::pair<std::string, std::string>, std::string> refused;
};

// A complete board needs each line. Do not share inventory between lines.
// Reject stale, future, mixed or undated data. Use UTC, with midnight for dates.
// The default curve includes today, day 90 and years 1, 2, 3 and 5.
Report simulate(std::string_view snapshot, Format, std::string_view as_of, int max_snapshot_age_days,
                int boards, const std::vector<Line> &);
Report simulate(std::string_view snapshot, Format, std::string_view as_of, int max_snapshot_age_days,
                int boards, const std::vector<Line> &, const std::vector<int> &horizons);

// Read the design BOM from CSV. Select a ranked change by number. Use 0 to reset.
void explore(std::string_view snapshot, Format, std::string_view as_of, int max_snapshot_age_days, int boards,
             std::string_view bom_csv, std::istream &choices, std::ostream &out);

} // namespace kr::msri
