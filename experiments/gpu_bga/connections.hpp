// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "kr/gpu_bga_escape.hpp"

namespace gpu2 {

// Keep the generator's pads and net list. Each half row or column has a
// separate signal layer. The two ends of a net must use the same layer.
inline std::vector<kr::BgaArraySpec> carrier_lanes(const kr::SyntheticCarrierBoard& carrier) {
    using Side = kr::BgaExitSide;
    std::vector<kr::BgaArraySpec> lanes;
    for (const auto& array : carrier.bgas) {
        if (array.rows != 10 || array.cols != 10 || array.routing_layers.size() != 10)
            throw std::runtime_error("The carrier needs 10 by 10 arrays and 10 signal layers.");
        std::map<std::pair<Side, int>, std::vector<kr::BgaBallSpec>> groups;
        for (const auto& ball : array.balls) {
            const auto d = ball.target_centroid - ball.pos;
            const bool east = ball.col >= 5;
            const bool north = ball.row >= 5;
            if (d.y == 0 && d.x != 0) {
                // The outer column can use the pad layer.
                groups[{east ? Side::East : Side::West, east ? 9 - ball.col : ball.col}].push_back(ball);
            } else if (d.x == 0 && d.y != 0) {
                // The last pairs connect the bottom and top edges. Their
                // rows have the same order. Adjacent rows use mirror order.
                const bool outside = (d.y > 0) != north;
                const int slot = outside ? ball.row % 5 : (north ? 9 - ball.row : ball.row);
                groups[{north ? Side::North : Side::South, 5 + slot}].push_back(ball);
            } else {
                throw std::runtime_error("The carrier needs horizontal or vertical pairs.");
            }
        }
        for (auto& [key, balls] : groups) {
            auto& lane = lanes.emplace_back(array);
            lane.balls = std::move(balls);
            lane.exit_sides.fill(false);
            lane.exit_sides.at(static_cast<std::size_t>(key.first)) = true;
            lane.routing_layers = {array.routing_layers.at(key.second)};
        }
    }
    return lanes;
}

inline kr::BgaEscapeOptions lane_options() {
    kr::BgaEscapeOptions options;
    // Each lane has one ball per exit slot. An empty adjacent slot must
    // not displace a track from the column or row of its other end.
    options.weights.congestion_penalty = 0;
    return options;
}

// Check both ends before adding each track.
inline void join_exits(const kr::Board& b, const kr::BgaEscapeResult& escape, kr::RouteResult& route) {
    using Side = kr::BgaExitSide;
    using Exit = const kr::BgaEscapeCandidate*;
    std::vector<std::pair<Exit, Exit>> ends(b.nets.size());
    for (const auto& c : escape.chosen) {
        auto& [first, second] = ends.at(c.net_index);
        auto& slot = first ? second : first;
        if (slot) throw std::runtime_error("Extra exit on net " + std::to_string(c.net_index));
        slot = &c;
    }
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        auto [a, z] = ends[i];
        if (!z) throw std::runtime_error("Missing exit on net " + std::to_string(i));
        const auto& pads = b.nets[i].pads;
        if (pads.size() != 2 || !((a->pad_index == pads[0] && z->pad_index == pads[1]) ||
                                  (a->pad_index == pads[1] && z->pad_index == pads[0])) ||
            a->escape_layer != z->escape_layer ||
            a->track_width_um != z->track_width_um || b.layers.at(a->escape_layer).power)
            throw std::runtime_error("Incompatible exits on net " + std::to_string(i));

        if (a->exit_side == Side::West || a->exit_side == Side::South) std::swap(a, z);
        const auto p = a->exit_point;
        const auto q = z->exit_point;
        const bool horizontal = a->exit_side == Side::East && z->exit_side == Side::West &&
                                p.x < q.x && p.y == q.y;
        const bool vertical = a->exit_side == Side::North && z->exit_side == Side::South &&
                              p.y < q.y && p.x == q.x;
        if (horizontal || vertical) {
            route.nets.at(i).wires.push_back({a->escape_layer, a->track_width_um, {p, q}});
        } else if (a->exit_side == Side::North && z->exit_side == Side::South &&
                   p.y > q.y && p.x == q.x) {
            // Nest the five tracks on each side. The column nearest the
            // edge has the shortest path. The rectangular board starts at (0, 0).
            const auto corner = b.boundaries.at(0).at(2);
            const bool left = p.x < corner.x / 2;
            // Reflect the column distance about the line of exit points.
            const double inset = 2 * q.y - (left ? p.x : corner.x - p.x);
            if (inset < 600 || inset >= q.y || inset >= corner.y - p.y)
                throw std::runtime_error("Insufficient space at the edge on net " + std::to_string(i));
            const double x = left ? inset : corner.x - inset;
            const double y = corner.y - inset;
            route.nets.at(i).wires.push_back({a->escape_layer, a->track_width_um,
                                              {p, {p.x, y}, {x, y}, {x, inset}, {q.x, inset}, q}});
        } else {
            throw std::runtime_error("The exits do not align on net " + std::to_string(i));
        }
    }
}

}  // namespace gpu2
