// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <set>

#include "kr/routing_plan.hpp"
#include "kr/teardrops.hpp"

namespace kr {

struct NativePlanInputs {
    const KiCadPcb& pcb;
    KiCadDesignRules rules;
    TeardropOptions teardrops;
    std::string project;
};

// Resolve saved limits against board intent before the pair search.
std::vector<DiffPairIntent> native_pair_requests(const DiffPairsStageParams& params, const Board& board,
                                                const KiCadPcb& pcb, const std::set<std::string>& keep);
bool needs_native_board(const RoutingPlan& plan);
void validate_native_plan(const Board& board, const RoutingPlan& plan, const NativePlanInputs& inputs,
                          std::vector<PlanValidationError>& errors);
void apply_native_stage(const PlanStage& stage, PlanStageContext& ctx, const NativePlanInputs& inputs,
                        std::set<std::string>& keep, std::string& text, PlanStageOutcome& out);

}  // namespace kr
