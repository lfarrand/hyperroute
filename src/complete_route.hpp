// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/audit_report.hpp"
#include "kr/router.hpp"

namespace kr::detail {

// Keep the input membership independent of route counters, stage selection
// and the copper that the router decides to keep.
struct CompleteRoute {
    Board session;
    ConnectivityPartition native;
    KiCadDesignRules rules;
    UnifiedAuditOptions audit;
    std::vector<std::string> notes;
    bool unknown = false;

    CompleteRoute(const Board& board, const RouterOptions& opt, const KiCadPcb* pcb);
    int check(const RouteResult& result, const RouterOptions& opt, const std::string& ses,
              const KiCadPcb* input, const std::string& candidate);
};

}  // namespace kr::detail
