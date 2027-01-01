// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/scribble_trunk_router.hpp"

namespace kr {

// Root first, parents before children. A pin assigned to a trunk uses
// its entire ancestry. The span between successive trunks is a junction
// for gathering, splitting and (when their layers differ) changing layer.
// Supply usable planar width per guide segment, or one width for all.
// Insert vertices at choke points. Width includes half a gap at each edge.
struct SketchTrunk {
    int parent = -1, layer = 0;
    std::vector<Vec2> guide;
    std::vector<std::int64_t> widths_nm;
};

struct SketchPin {
    TrunkPin pin;
    std::size_t destination;
};

struct SketchPlan {
    std::vector<SketchTrunk> trunks;
    std::vector<SketchPin> pins;
    TrunkRules rules;
};

// Also accepts a single freehand stroke through the same transaction API.
using TopologicalSketchRouter = ScribbleTrunkRouter;

// Remove small cursor errors before the router offsets the lanes.
std::vector<Vec2> simplify_trunk(const std::vector<Vec2>& points, double tolerance_um);

namespace detail {
// Internal handoff after all topology and planar cut checks succeed.
void route_sketch(const Board&, const RouteResult&, const SketchPlan&, TrunkPreview&);
}  // namespace detail
}  // namespace kr
