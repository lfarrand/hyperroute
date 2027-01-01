// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal4_timeline_bvh_refit.hpp"

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace kr::cq {
namespace {
bool overlaps(Box a, Box b) {
    return a.layer == b.layer && a.left <= b.right && b.left <= a.right &&
           a.bottom <= b.top && b.bottom <= a.top;
}
} // namespace

void detail::validate_candidates(std::span<const Box> boxes, std::span<const Candidate> candidates) {
    if (candidates.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("indirect grid too large");
    for (auto c : candidates)
        if (c.a >= boxes.size() || c.b >= boxes.size())
            throw std::out_of_range("copper index");
}

void detail::validate_series(std::span<const Scene> scenes) {
    constexpr int limit = 1 << 21;
    for (const auto& boxes : scenes) {
        if (boxes.size() != scenes.front().size() || boxes.size() > 65535)
            throw std::invalid_argument("invalid BVH primitive count");
        for (auto b : boxes)
            if (b.left > b.right || b.bottom > b.top || b.left < -limit || b.right > limit ||
                b.bottom < -limit || b.top > limit || b.layer < -limit || b.layer > limit)
                throw std::invalid_argument("invalid BVH bounds");
    }
}

Edges reference_edges(std::span<const Box> boxes, std::span<const Candidate> candidates) {
    detail::validate_candidates(boxes, candidates);
    Edges result;
    for (auto c : candidates)
        if (c.active && c.a != c.b && overlaps(boxes[c.a], boxes[c.b]))
            result.push_back({c.a, c.b});
    return result;
}

Edges exhaustive_pairs(std::span<const Box> boxes) {
    Edges result;
    for (std::size_t i = 0; i < boxes.size(); ++i)
        for (std::size_t j = i + 1; j < boxes.size(); ++j)
            if (overlaps(boxes[i], boxes[j]))
                result.push_back({static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j)});
    return result;
}

Comparison compare_pairs(const Edges& expected, const Edges& actual) {
    Comparison delta;
    auto a = expected.begin(), b = actual.begin();
    while (a != expected.end() && b != actual.end()) {
        if (*a < *b) {
            ++delta.missed_pairs;
            ++a;
        } else if (*b < *a) {
            ++delta.extra_pairs;
            ++b;
        } else {
            ++a;
            ++b;
        }
    }
    delta.missed_pairs += expected.end() - a;
    delta.extra_pairs += actual.end() - b;
    return delta;
}

Device capabilities(unsigned family, bool metal4, bool residency, bool raytracing) {
    Device device;
    device.apple_family = family;
    device.metal4 = metal4;
    device.residency = residency;
    device.raytracing = raytracing;
    device.simdgroup_matrix = family >= 7;
    device.cooperative_tensor = metal4 && family >= 10;
    device.hardware_refit = raytracing && family >= 9;
    return device;
}

Timeline select_timeline(const Device& device, Timeline ceiling) {
    if (ceiling == Timeline::cpu || device.apple_family < 7)
        return Timeline::cpu;
    if (ceiling == Timeline::metal4 && device.metal4 && device.residency)
        return Timeline::metal4;
    return Timeline::fenced;
}

namespace {
// Heap layout with fixed leaf identities. Refit only changes bounds, even
// when a move crosses a split or changes layer. Fresh builds sort anew.
class SoftwareTree {
    std::vector<std::uint32_t> order;
    std::vector<Box> bounds;

    void visit(std::size_t node, const Box& query, std::uint32_t i, Edges& out) const {
        const auto& b = bounds[node];
        if (b.left > query.right || query.left > b.right ||
            b.bottom > query.top || query.bottom > b.top)
            return;
        if (node >= order.size()) {
            const auto j = order[node - order.size()];
            if (i < j && query.layer == b.layer)
                out.push_back({i, j});
            return;
        }
        visit(2 * node, query, i, out);
        visit(2 * node + 1, query, i, out);
    }

public:
    explicit SoftwareTree(const Scene& boxes) : order(boxes.size()), bounds(2 * boxes.size()) {
        std::iota(order.begin(), order.end(), 0u);
        std::stable_sort(order.begin(), order.end(), [&](auto i, auto j) {
            return boxes[i].left < boxes[j].left;
        });
    }

    Edges update(const Scene& boxes) {
        const auto n = order.size();
        for (std::size_t k = 0; k < n; ++k)
            bounds[n + k] = boxes[order[k]];
        for (std::size_t k = n; k > 1; --k) {
            const auto& a = bounds[2 * k - 2];
            const auto& b = bounds[2 * k - 1];
            bounds[k - 1] = {std::min(a.left, b.left), std::min(a.bottom, b.bottom),
                             std::max(a.right, b.right), std::max(a.top, b.top), 0};
        }
        Edges out;
        for (std::uint32_t i = 0; i < n; ++i)
            visit(1, boxes[i], i, out);
        std::sort(out.begin(), out.end());
        return out;
    }
};
} // namespace

std::vector<Snapshot> detail::software_series(std::span<const Scene> scenes, Rebuild audit) {
    if (scenes.empty())
        return {};
    SoftwareTree tree(scenes.front());
    std::vector<Snapshot> out;
    for (const auto& scene : scenes) {
        auto& row = out.emplace_back();
        row.refitted = tree.update(scene);
        if (audit == Rebuild::verify)
            row.rebuilt = SoftwareTree(scene).update(scene);
    }
    return out;
}

Tile detail::scalar_project(const Tile& a, const Tile& b) {
    Tile out{};
    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 16; ++j)
            for (int k = 0; k < 16; ++k)
                out[16 * i + j] += a[16 * i + k] * b[16 * k + j];
    return out;
}

BatchResult detail::scalar_waves(std::span<const Wave> waves, const Tile& weights) {
    BatchResult batch;
    for (const auto& wave : waves) {
        auto& out = batch.waves.emplace_back();
        out.edges = reference_edges(wave.boxes, wave.candidates);
        out.cells.resize(wave.boxes.size());
        for (const auto& edge : out.edges)
            ++out.cells[edge[0]];
        Tile features{};
        for (std::size_t i = 0; i < std::min(features.size(), out.cells.size()); ++i)
            features[i] = out.cells[i] ? 1.0f : 0.0f;
        out.scores = scalar_project(features, weights);
    }
    return batch;
}

#if !defined(__APPLE__) || defined(KR_CQ_PORTABLE)
Device probe() { return {}; }

Edges compact_edges(std::span<const Box> boxes, std::span<const Candidate> candidates) {
    return reference_edges(boxes, candidates);
}

std::vector<Snapshot> refit_series(std::span<const Scene> scenes, Traversal* used, Refit, Rebuild audit) {
    detail::validate_series(scenes);
    if (used)
        *used = Traversal::software;
    return detail::software_series(scenes, audit);
}

Tile project(const Tile& a, const Tile& b, Projection, Projection* used) {
    if (used)
        *used = Projection::cpu;
    return detail::scalar_project(a, b);
}

BatchResult score_waves(std::span<const Wave> waves, const Tile& weights, Timeline) {
    return detail::scalar_waves(waves, weights);
}
#endif
} // namespace kr::cq
