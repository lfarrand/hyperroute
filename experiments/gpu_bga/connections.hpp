// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <stdexcept>
#include <string>
#include <vector>

#include "kr/gpu_bga_escape.hpp"

namespace gpu2 {

// A straight track must leave both arrays on the same signal layer.
inline void join_exits(const kr::Board& b, const kr::BgaEscapeResult& escape, kr::RouteResult& route) {
    using Side = kr::BgaExitSide;
    std::vector<const kr::BgaEscapeCandidate*> first(b.nets.size());
    std::vector<const kr::BgaEscapeCandidate*> second(b.nets.size());
    for (const auto& c : escape.chosen) {
        auto& slot = first.at(c.net_index) ? second.at(c.net_index) : first.at(c.net_index);
        if (slot) throw std::runtime_error("Extra exit on net " + std::to_string(c.net_index));
        slot = &c;
    }
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        const auto* a = first[i];
        const auto* z = second[i];
        if (!z) throw std::runtime_error("Missing exit on net " + std::to_string(i));
        if (a->pad_index == z->pad_index || a->escape_layer != z->escape_layer ||
            a->track_width_um != z->track_width_um || b.layers.at(a->escape_layer).power)
            throw std::runtime_error("Incompatible exits on net " + std::to_string(i));

        if (a->exit_side == Side::West || a->exit_side == Side::South) std::swap(a, z);
        const auto p = a->exit_point;
        const auto q = z->exit_point;
        const bool horizontal = a->exit_side == Side::East && z->exit_side == Side::West &&
                                p.x < q.x && p.y == q.y;
        const bool vertical = a->exit_side == Side::North && z->exit_side == Side::South &&
                              p.y < q.y && p.x == q.x;
        if (!horizontal && !vertical)
            throw std::runtime_error("The exits do not align on net " + std::to_string(i));
        route.nets.at(i).wires.push_back({a->escape_layer, a->track_width_um, {p, q}});
    }
}

}  // namespace gpu2
