// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/router.hpp"

#include <array>
#include <map>
#include <string>

namespace kr::detail {

struct QualityCounts {
    int connections = 0, segments = 0, bends = 0, right = 0, acute = 0, jogs = 0;
    double length = 0, wrong = 0;
    // Exact counts on two-pad nets. On trees, bin the net mean with one vote per connection.
    std::map<int, int> two_pad_vias;
    std::array<int, 4> via_bins{};  // 0, (0,1], (1,2], >2
    double bus_ordered = 0, bus_length = 0;
    double pair_uncoupled = 0, pair_length = 0;
};

struct RouteQuality {
    QualityCounts board;
    std::map<std::string, QualityCounts> classes;
};

// Read only the copper in the session. All lengths in this structure are in micrometres.
RouteQuality route_quality(const Board& board, const RouteResult& result);
std::string quality_json(const RouteQuality& quality);

}  // namespace kr::detail
