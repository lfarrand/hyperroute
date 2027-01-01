// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/router.hpp"

namespace kr {

struct CdtStats {
    std::size_t triangles = 0, constraints = 0, rounds = 0;
    std::size_t full_cuts = 0, rejected_groups = 0, shared_cuts = 0, realizations = 0;
    std::size_t accepted = 0, arcs = 0;
};

// Supply eligible net indices and the original options without added margins.
// Commit a complete group only after both native and session checks pass.
CdtStats route_topological_cdt(const Board&, RouteResult&, const RouterOptions&, const std::vector<int>& nets);

}  // namespace kr
