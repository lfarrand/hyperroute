// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/router.hpp"

namespace kr::grid_router {

struct GridEstimate {
    long long cells = 0;
    int layers = 0;
    long long connections = 0;
    long long peak_mib = 0;
};

GridEstimate estimate_grid(const Board& board, const RouterOptions& opt);

}  // namespace kr::grid_router
