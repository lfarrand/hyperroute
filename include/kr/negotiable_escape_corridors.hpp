// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <span>
#include <vector>
#include "kr/exact_geometry.hpp"
#include "kr/router.hpp"

namespace kr::escape {

// A lane generator supplies alternatives in grid order. Each leg runs
// on the current layer, then optionally changes layer at its endpoint.
struct Leg {
    exact::Point end_nm;
    int via = -1; // Board::vias index
};
struct Corridor {
    int start_layer;
    std::vector<Leg> legs;
    std::vector<int> cells; // global grid node indices including the layer
    int cost;
};
struct RowExit {
    int pad, priority; // higher priority wins a contested resource
    bool connector;
    std::vector<Corridor> alternatives;
};
struct Negotiation {
    int pitch_nm = 0;
    int min_ring_nm = 0;
    int congestion = 20;
    int history = 40;
    int rounds = 4;
};
struct Guide {
    int pad, alternative;
    std::vector<RoutedWire> wires;
    std::vector<RoutedVia> vias;
};
struct StagePlan {
    std::vector<Guide> guides;
    int yields = 0;
    bool discarded = false;
};

// Include all routable pads in the stage, even those with no alternatives.
// No guide stamps copper. The caller can run this again after a rip-up.
StagePlan negotiate(const Board&, const RouteResult&, const RouterOptions&, std::span<const RowExit>, Negotiation);
} // namespace kr::escape
