// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal4_timeline_bvh_refit.hpp"

#include <limits>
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

#if !defined(__APPLE__) || defined(KR_CQ_PORTABLE)
Device probe() { return {}; }

Edges compact_edges(std::span<const Box> boxes, std::span<const Candidate> candidates) {
    return reference_edges(boxes, candidates);
}

std::vector<Snapshot> refit_series(std::span<const Scene> scenes) {
    detail::validate_series(scenes);
    std::vector<Snapshot> out;
    for (const auto& scene : scenes) {
        auto pairs = exhaustive_pairs(scene);
        out.push_back({pairs, pairs});
    }
    return out;
}

Tile project(const Tile& a, const Tile& b, Projection) {
    Tile out{};
    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 16; ++j)
            for (int k = 0; k < 16; ++k)
                out[16 * i + j] += a[16 * i + k] * b[16 * k + j];
    return out;
}
#endif
} // namespace kr::cq
