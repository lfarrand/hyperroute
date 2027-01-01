// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/srj_io.hpp"

namespace kr::detail {
// Keep these objects local to one call. No Python objects cross this interface.
struct RouteInput {
    std::string path;
    SrjProblem problem;  // DSN uses only the board.
    std::optional<std::string> native_text;
};

struct RouteOutput {
    Board board;
    RouteResult copper;
    bool clear = false;
};

// Run a default CLI job. Return the copper before file publication.
RouteOutput execute_route_job(const RouteInput& input, int threads);
}  // namespace kr::detail
