// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 118: checked in-place width repair of kept and routed copper
// without rerouting or moving segment endpoints (--widen-kept NET=UM).

#include <functional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct Board;
struct RouteResult;
struct RouterOptions;

struct WidenKeptTarget {
    std::string net;
    double target_width_um = 0.0;
};

struct WidenKeptOptions {
    std::vector<WidenKeptTarget> targets;
    // Step size in micrometres for intermediate legal widths below the target.
    // Widths are also quantized down to exact Specctra session ticks.
    double step_um = 1.0;
    std::function<bool()> should_stop;
};

struct WidenKeptThinRun {
    std::string net;
    int layer = 0;
    std::string layer_name;
    Vec2 start_um;
    Vec2 end_um;
    double length_um = 0.0;
    double actual_width_um = 0.0;
    double target_width_um = 0.0;
    double shortfall_um = 0.0;
    bool kept_copper = false;
    std::string blocker;
};

struct WidenKeptNetReport {
    std::string net;
    double target_width_um = 0.0;
    bool found = false;
    int segments_examined = 0;
    int segments_below_target_before = 0;
    int segments_widened = 0;
    int segments_reached_target = 0;
    int segments_partial_widened = 0;
    int segments_rolled_back = 0;
    int remaining_thin_runs = 0;
    double min_width_before_um = 0.0;
    double min_width_after_um = 0.0;
    double weighted_width_before_um = 0.0;
    double weighted_width_after_um = 0.0;
};

struct WidenKeptReport {
    bool enabled = false;
    bool gate_accepted = false;
    bool gate_rolled_back = false;
    std::string gate_reason;
    int segments_examined = 0;
    int segments_widened = 0;
    int segments_reached_target = 0;
    int segments_partial_widened = 0;
    int segments_rolled_back = 0;
    int remaining_thin_run_count = 0;
    std::vector<WidenKeptNetReport> nets;
    std::vector<WidenKeptThinRun> thin_runs;
    std::vector<std::string> notes;
};

// Parse one NET=UM specification. Splits at the last '=' so net names may contain '='.
bool parse_widen_kept_spec(const std::string& spec, WidenKeptTarget& out, std::string& error);

// Widen kept and routed segments on each target net up to its target width without moving
// segment endpoints or vias. Checks exact clearance against foreign copper, pads, holes,
// keepouts, board edges, and DRU rules, and gates the pass behind ImprovementGate.
// The optional post_edit_hook runs inside ImprovementGate after edits and before grading
// so tests can inject a regression and verify rollback.
WidenKeptReport widen_kept_copper(const Board& board,
                                  RouteResult& result,
                                  const RouterOptions& opt,
                                  const WidenKeptOptions& widen_opt,
                                  const std::function<void(RouteResult&)>& post_edit_hook = nullptr);

// Convenience overload that reads target nets from opt.widen_kept.
WidenKeptReport widen_kept_copper(const Board& board,
                                  RouteResult& result,
                                  const RouterOptions& opt);

// Format deterministic JSON for --report (locale-independent, no wall-clock fields).
std::string format_widen_kept_json(const WidenKeptReport& report);

}  // namespace kr
