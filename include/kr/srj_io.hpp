// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/board.hpp"
#include "kr/router.hpp"
#include <set>
#include <stdexcept>
#include <string_view>

namespace kr {
// Supported Simple Route JSON subset, in mm, y up. No origin translation.
// An optional id or problemId identifies the problem. The optional outline
// must follow the four corners of the bounds in order.
// Rectangular bounds (minX/minY/maxX/maxY), 1..32 layers (top, inner1,
// ..., bottom), minTraceWidth, minViaDiameter (or minViaPadDiameter),
// minViaHoleDiameter and defaultObstacleMargin (or clearance) are required.
// The explicit margin governs copper, edge and holes unless overridden by
// minBoardEdgeClearance. Only a uniform trace-to-pad margin is supported.
// Connections have unique names, optional id, nominalTraceWidth and clearance,
// and >=2 distinct point terminals (x,y,layer, optional pointId). A terminal
// is a zero-radius contact. No pad or through-hole is inferred.
// Axis-aligned rect obstacles list exact layers and connectedTo ([] or one
// connection name/id). Existing pcb_trace routes are locked copper, each a
// constant-width wire run or through via, optionally interleaved at coincident
// endpoints. Export adds separate wire and via records, in the original frame,
// with round-trip double precision (<1 um). No unsupported object is skipped.
struct SrjError : std::invalid_argument {
    explicit SrjError(std::string reason, std::size_t count = 1);
    std::size_t unsupported_exclusions;
    std::string reason;
};

struct SrjProblem {
    Board board;
    RouterOptions options;
    std::string source;
    std::string problem_id;
    std::vector<std::string> connection_ids;
    std::size_t traces_begin = std::string::npos;
    bool has_traces = false;
    std::set<std::string> trace_ids;
};

// --srj-in and --srj-out adapters. Keep the parsed problem with its route.
SrjProblem parse_srj(std::string_view json);
// Check imported copper against other fixed items as well as new routes.
bool srj_clear(const SrjProblem& problem, const RouteResult& result);
// A terminal must touch a wire centre line or a via centre within 1 um.
bool srj_connected(const Board& board, const RouteResult& result);
std::string export_srj_traces(const SrjProblem& problem, const RouteResult& result);
}  // namespace kr
