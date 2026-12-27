// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/exact_geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// Item 500. A single native bend. Name both track segments, in traversal order.
// Supply the maximum applicable clearance (also for edges and holes) and all
// protected nets from the project. The operation reads board intent itself.
struct TopologyMove {
    std::string first_uuid, second_uuid;
    Vec2 target_um;
    double clearance_um = 0;
    std::set<std::string> protected_nets;
};

struct SpanTopology {
    std::string net;
    std::array<exact::Point, 2> anchors_nm;
    std::array<std::string, 2> layers;
    std::array<std::set<std::string>, 2> contacts;  // pad, branch and via IDs at each end
    std::map<std::string, std::vector<std::string>> via_spans;
    std::vector<std::pair<std::string, int>> passages;  // obstacle and side, in path order
    bool operator==(const SpanTopology&) const = default;
};

struct TopologyResult {
    std::string board;  // original bytes on every refusal
    std::string refusal;
    SpanTopology before, after;
    double before_um = 0, after_um = 0;
};

// Recompute from the imported copper. Throws std::invalid_argument on ambiguity.
SpanTopology span_topology(const KiCadPcb& pcb, const std::string& first, const std::string& second);
TopologyResult move_with_topology_lock(std::string_view input, const TopologyMove& request);

}  // namespace kr
