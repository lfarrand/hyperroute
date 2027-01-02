// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <set>
#include <string>
#include <utility>

#include "kr/pour_island_bridge.hpp"
#include "kr/routing_plan.hpp"
#include "kr/teardrops.hpp"

namespace kr {

struct NativePlanInputs {
    const KiCadPcb& pcb;
    KiCadDesignRules rules;
    TeardropOptions teardrops;
    std::string project;
    std::string dru_text = {};
};

// Resolve saved limits against board intent before the pair search.
std::vector<DiffPairIntent> native_pair_requests(const DiffPairsStageParams& params, const Board& board,
                                                const KiCadPcb& pcb, const std::set<std::string>& keep,
                                                const std::vector<std::string>& skipped = {});
bool needs_native_board(const RoutingPlan& plan);
// Identify the DSN copies of native rule areas before routing or verification.
void match_rule_areas(Board& board, const KiCadPcb& pcb);
bool needs_zone_refill(const RoutingPlan& plan);
// KiCad writes a track arc as one straight line in the DSN. Put the chords of the arc in its place.
// The result has a note for each arc that the board cannot hold.
std::vector<std::string> restore_track_arcs(Board& board, const KiCadPcb& pcb);
void validate_native_plan(const Board& board, const RoutingPlan& plan, const NativePlanInputs& inputs,
                          double clearance_margin_um, std::vector<PlanValidationError>& errors);
// The pours (net and layer) that a rule area without copper fill covers in part. The estimate of the
// fill does not know these areas.
std::set<std::pair<std::string, std::string>> pours_with_rule_areas(const KiCadPcb& pcb);
void apply_native_stage(const RoutingPlan& plan, const PlanStage& stage, PlanStageContext& ctx,
                        const NativePlanInputs& inputs, std::set<std::string>& keep, std::string& text,
                        PlanStageOutcome& out);
inline void apply_native_stage(const PlanStage& stage, PlanStageContext& ctx, const NativePlanInputs& inputs,
                               std::set<std::string>& keep, std::string& text, PlanStageOutcome& out) {
    const RoutingPlan empty_plan;
    apply_native_stage(empty_plan, stage, ctx, inputs, keep, text, out);
}
// Check a copy without repair or changes to the output board.
detail::PourCheck check_pour_connections(const Board& board, const NativePlanInputs& inputs,
                                         const std::string& command, const std::string& text,
                                         const std::function<bool()>& cancel);

struct PourBridgeDrcCounts {
    int errors = 0;
    int warnings = 0;
    int unconnected = 0;
    int new_errors = 0;
    int new_warnings = 0;
    std::vector<std::string> new_finding_summaries;
};

struct PourBridgeRunSummary {
    bool enabled = false;
    std::string kicad_version;
    bool drc_complete = false;
    int refill_calls = 0;
    int drc_rejected_trials = 0;
    PourBridgeDrcCounts drc_before;
    PourBridgeDrcCounts drc_after;
    PourBridgePlan plan;
    std::string refilled_pcb_text;
};

// Fail-closed KiCad 10.0.9 DRC completeness validator (errors + warnings, reporting caps, version).
void validate_pour_bridge_drc_json(const std::string& json_text, const std::string& side = "");

// Run plan_pour_island_bridges backed by live KiCad 10.0.9 refill + fail-closed DRC checks on a fresh copy.
PourBridgeRunSummary run_pour_island_bridges_checked(
    const Board& board, const RouterOptions& options, const RouteResult& route, const std::set<int>& nets,
    const NativePlanInputs& inputs, const std::function<std::string(const RouteResult&)>& render_pcb,
    const std::string& kicad_cli_command = "kicad-cli");

void verify_native_refill(const VerifyStageParams& params, PlanStageContext& ctx, const NativePlanInputs& inputs,
                          const std::string& kicad_cli_command, const std::set<std::string>& keep,
                          std::string& text, PlanStageOutcome& out, bool allow_repair = true);

}  // namespace kr
