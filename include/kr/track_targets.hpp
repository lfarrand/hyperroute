// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <stdexcept>

#include "kr/router.hpp"

namespace kr {

// One route stage. All dimensions are in micrometers, before safety margins.
struct TrackTarget {
    std::string name, kind;  // width, pair, part or edge
    double minimum_um = 0, nominal_um = 0;
    std::string net_class, other_class, part, layer, area;

    bool operator==(const TrackTarget&) const = default;
};

struct TrackShortfall {
    std::string rule, kind, net, other, layer;
    Vec2 start, end;
    double minimum_um, nominal_um, actual_um;
};

namespace detail {
struct TrackTargetError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string track_shortfalls_json(const std::vector<TrackShortfall>& shortfalls);
RouteResult route_with_targets(const Board& board, const RouterOptions& options,
                               const std::vector<TrackTarget>& targets, std::vector<TrackShortfall>& shortfalls);
}  // namespace detail
}  // namespace kr
