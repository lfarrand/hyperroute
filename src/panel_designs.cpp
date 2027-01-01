// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/shop_preview.hpp"

#include <algorithm>
#include <numeric>
#include <tuple>

namespace kr::cost_cliff {
namespace {
using exact::Point;
using EdgeEnd = std::tuple<Material, std::string, std::string, Point, Point>;
using Boundary = std::map<EdgeEnd, std::int64_t>;
constexpr std::int64_t limit = 1000000000; // One metre in nm.

Point rotate(Point p, int turns) {
    while (turns-- > 0) p = {-p.y, p.x};
    return p;
}

// A simple ring has a convex corner at its least vertex. Orient each
// boundary so the material is on the left, including around holes.
bool prepare(Region& region) {
    auto& ring = region.ring_nm;
    if (region.layer.empty() || (region.material != Material::Silk && !region.legend.empty())) return false;
    for (auto p : ring)
        if (p.x < -limit || p.y < -limit || p.x > limit || p.y > limit) return false;
    ring.erase(std::unique(ring.begin(), ring.end()), ring.end());
    if (!ring.empty() && ring.front() == ring.back()) ring.pop_back();
    const auto n = ring.size();
    if (n < 3) return false;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            const bool adjacent = j == i + 1 || (i == 0 && j + 1 == n);
            const auto hit = exact::crossing(ring[i], ring[(i + 1) % n], ring[j], ring[(j + 1) % n]);
            if (hit != (adjacent ? exact::Crossing::Touch : exact::Crossing::Apart)) return false;
        }
    }
    std::rotate(ring.begin(), std::min_element(ring.begin(), ring.end()), ring.end());
    if ((exact::orientation(ring.back(), ring.front(), ring[1]) < 0) != region.hole)
        std::reverse(ring.begin(), ring.end());
    return true;
}

Boundary normalize(const PanelUnit& unit, int turns) {
    Point origin{limit, limit};
    for (const auto& region : unit)
        for (auto p : region.ring_nm) {
            p = rotate(p, turns);
            origin.x = std::min(origin.x, p.x);
            origin.y = std::min(origin.y, p.y);
        }

    Boundary result;
    for (const auto& region : unit) {
        auto local = [&](Point p) {
            p = rotate(p, turns);
            return Point{p.x - origin.x, p.y - origin.y};
        };
        Point a = local(region.ring_nm.back());
        for (auto p : region.ring_nm) {
            const Point b = local(p);
            const auto dx = b.x - a.x, dy = b.y - a.y;
            const auto length = std::gcd(dx, dy);
            // Store the signed change at each end on this undirected line.
            // Interior seams and extra vertices on straight edges cancel.
            const auto divisor = b < a ? -length : length;
            const Point direction{dx / divisor, dy / divisor};
            ++result[{region.material, region.layer, region.legend, direction, a}];
            --result[{region.material, region.layer, region.legend, direction, b}];
            a = b;
        }
    }
    std::erase_if(result, [](const auto& pair) { return pair.second == 0; });
    return result;
}
} // namespace

std::optional<DesignCount> panel_designs(const std::vector<PanelUnit>& units) {
    std::map<Boundary, std::size_t> designs;
    std::vector<std::size_t> indices;
    for (auto unit : units) {
        for (auto& region : unit)
            if (!prepare(region)) return {};
        auto shape = normalize(unit, 0);
        if (shape.empty()) return {};
        for (int turn = 1; turn < 4; ++turn) {
            auto other = normalize(unit, turn);
            if (other < shape) shape = std::move(other);
        }
        auto entry = designs.try_emplace(std::move(shape), designs.size());
        indices.push_back(entry.first->second);
    }
    return DesignCount{designs.size(), std::move(indices)};
}
} // namespace kr::cost_cliff
