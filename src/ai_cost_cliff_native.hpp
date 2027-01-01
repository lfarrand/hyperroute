// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_cost_cliff_optimizer.hpp"
#include "kr/ai_ghost_diff_preview.hpp"

#include <chrono>

namespace kr::cost_cliff::detail {
std::optional<std::chrono::sys_seconds> timestamp(const std::string&);
bool qualified(const CatalogPart&, const CatalogPart&);

// Only the CPU review can release these private copies.
using NativeAudit = std::function<std::optional<FabProfileAuditReport>(const pareto::Board&)>;
Report assess_projection(const pareto::Board&, const Config&, const NativeAudit&);
void reprice(Report&, const pareto::Board&, const Config&);
void rank(Report&);
Report candidates(const GhostDesign&, const GhostProject&);
void verify_cost(const GhostDesign&, const GhostDesign&, const GhostProject&,
                 VerificationDelta&, GhostGeometry&);
} // namespace kr::cost_cliff::detail
