// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "kr/router.hpp"

namespace kr {

// One electrical component. A pad outside the fill can still reach it by a track.
// Pads use Board indices. Fills use the DSN frame (um, y up), never zone outlines.
struct PourIsland {
    std::vector<int> pads;
    std::vector<LayerShape> fills;
    std::string cause;  // One cause per open connection to the first pad component.
};

struct PourBridge {
    int net;
    int from_pad, to_pad;  // Representative pads of the two components before this step.
    int from_layer, to_layer;  // Contact layers. A change to the wire layer needs a via row.
    RoutedWire wire;
    std::vector<RoutedVia> vias;  // From row first. Two rows have the same barrel count.
};

using PourIslands = std::map<int, std::vector<PourIsland>>;
struct PourBridgePlan {
    PourIslands before, after;
    std::vector<PourBridge> bridges;  // Only additions that passed clearance and refill.
};

// The callback must refill a fresh copy with the full trial route, and throw on
// failure. Its KiCad zones use native coordinates. The input route stays intact.
// Pass Board net indices explicitly. Padless fill is reported but needs no bridge.
// Search direct tracks and through-via transfers at deterministic contact sites.
PourBridgePlan plan_pour_island_bridges(const Board& board, const RouterOptions& options,
                                       const RouteResult& route, const std::set<int>& nets,
                                       const std::function<KiCadPcb(const RouteResult&)>& refill);

}  // namespace kr
