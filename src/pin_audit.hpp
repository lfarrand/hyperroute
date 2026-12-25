// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/routing_plan.hpp"

namespace kr::detail {

struct BoundPins {
    std::size_t net;
    std::size_t constraint;
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
};

std::vector<BoundPins> bind_pins(const Board& board, const RoutingPlan& plan, RouterOptions& options,
                                 std::vector<PlanValidationError>& errors);

void audit_pins(const Board& written, const RoutingPlan& plan, const std::vector<BoundPins>& bound,
                const std::vector<PinTree>& trees, const KiCadStackup* stack, PlanExecutionReport& report);

}  // namespace kr::detail
