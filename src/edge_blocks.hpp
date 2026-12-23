// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Board edge test for the pair router, the pair tuner and the length matcher.
#pragma once

#include "kr/geometry.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace kr::detail {

constexpr std::size_t kEdgeBlock = 16;

// One box for each block of consecutive edges, grown by the half stroke. The chords of an arc are
// consecutive, so one box test skips many chords.
template <class Edge>
std::vector<Box> edge_blocks(const std::vector<Edge>& edges) {
    std::vector<Box> blocks((edges.size() + kEdgeBlock - 1) / kEdgeBlock);
    for (std::size_t i = 0; i < edges.size(); ++i)
        blocks[i / kEdgeBlock].add(edges[i].bbox.inflated(edges[i].half_stroke_um));
    return blocks;
}

// True if the segment keeps `req_base` plus the half stroke from each edge.
template <class Edge>
bool segment_clears_edges(Vec2 a, Vec2 b, double req_base, double eps_um, const std::vector<Edge>& edges,
                          const std::vector<Box>& blocks) {
    Box sbb;
    sbb.add(a);
    sbb.add(b);
    auto apart = [&](const Box& box, double req) {
        return sbb.x1 + req < box.x0 || sbb.x0 - req > box.x1 || sbb.y1 + req < box.y0 || sbb.y0 - req > box.y1;
    };
    for (std::size_t k = 0; k < blocks.size(); ++k) {
        if (apart(blocks[k], req_base)) continue;
        const std::size_t end = std::min(edges.size(), (k + 1) * kEdgeBlock);
        for (std::size_t i = k * kEdgeBlock; i < end; ++i) {
            const Edge& e = edges[i];
            const double req = req_base + e.half_stroke_um;
            if (apart(e.bbox, req)) continue;
            if (dist_segment_segment(a, b, e.a, e.b) + eps_um < req) return false;
        }
    }
    return true;
}

}  // namespace kr::detail
