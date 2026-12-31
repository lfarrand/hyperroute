// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::msri {

// One row per orderable part. Same currency throughout. Dates are ISO calendar
// days. CSV header below or JSON array of objects with the same keys (integer
// costs and capacity). Use "" for unscheduled dates and | between lead samples.
// date,part,pinout_sha256,supplier,fab,commodity,cost_micros,available,lead_days,nrnd,eol
enum class Format { csv, json };
struct Line {
    std::string primary;
    int per_board{};
    std::vector<std::string> in_use{}, approved{}; // additional qualified and prospective sources
};
struct Horizon {
    int days{};
    double nrnd_pct{}, eol_pct{}; // fraction of sources, mutually exclusive
};
struct Risk {
    double index{}, lead_sigma_days{};
    std::vector<Horizon> curve;
};
struct Outage {
    std::string kind, name;
    int halted_boards{};
    double build_pct{}, lines_pct{};
    std::vector<std::string> short_lines;
    double exposed_placements_pct{}; // equal-share allocation before loss of this source
};
struct Scenario {
    std::string primary, alternate;
    long long delta_micros{};
    double new_bom_index{}, reduction_per_currency{};
};
struct Report {
    int age_days{};
    std::map<std::string, Risk> parts; // by BOM primary, including in-use alternatives
    Risk bom;
    Outage baseline; // distinguish pre-existing shortages from the outage totals
    std::vector<Outage> outages;
    std::vector<Scenario> ranking;
    std::map<std::pair<std::string, std::string>, std::string> refused;
};

// A complete build needs every line. Inventory pools cannot be shared across
// lines. The index (0..100) weights equal-share concentration across supplier,
// fab and commodity 50%, lead variability 20%, lifecycle 20%, shortage 10%.
// BOM averages use placements. Candidates are evaluated independently.
// Nonpositive deltas with a risk benefit rank first (+infinity), breaking
// ties by residual risk, cost delta, primary and alternate respectively.
Report simulate(std::string_view snapshot, Format, std::string_view as_of, int max_snapshot_age_days,
                int boards, const std::vector<Line> &, const std::vector<int> &horizons = {0, 90, 365, 730});

} // namespace kr::msri
