// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/item300_stickhub_placer_fix.hpp"

#include <algorithm>

namespace kr {

PlacerRelocationBudget::PlacerRelocationBudget(int limit) : remaining_(std::max(0, limit)) {}

bool PlacerRelocationBudget::take() {
    if (exhausted()) return false;
    --remaining_;
    return true;
}

bool PlacerRelocationBudget::exhausted() const {
    return remaining_ == 0;
}

bool placer_edge_may_touch(const Box& courtyard, Vec2 a, Vec2 b, double margin_um) {
    // The inner rectangle used for the crossing check lies wholly inside
    // the courtyard. Inflate outwards even at zero margin to retain the
    // intersection predicate's endpoint tolerance.
    const Box expanded = courtyard.inflated(std::max(0.0, margin_um) + kZeroGap);
    return !(std::max(a.x, b.x) < expanded.x0 || std::min(a.x, b.x) > expanded.x1 ||
             std::max(a.y, b.y) < expanded.y0 || std::min(a.y, b.y) > expanded.y1);
}

bool placer_boundary_nearer(Vec2 point, const std::vector<Vec2>& polygon, double distance_um) {
    if (distance_um <= 0.0 || polygon.empty()) return false;
    const Box bounds{point.x, point.y, point.x, point.y};
    Vec2 a = polygon.back();
    for (const Vec2 b : polygon) {
        if (placer_edge_may_touch(bounds, a, b, distance_um) &&
            dist_point_segment(point, a, b) < distance_um) return true;
        a = b;
    }
    return false;
}

bool placer_use_two_sided_pack(bool permitted, const std::vector<Box>& fixed_front,
                               const std::vector<Box>& fixed_back) {
    if (!permitted) return false;
    const auto overlaps = [](const std::vector<Box>& boxes) {
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const Box& a = boxes[i];
            for (std::size_t j = 0; j < i; ++j) {
                const Box& b = boxes[j];
                if (std::min(a.x1, b.x1) - std::max(a.x0, b.x0) > kZeroGap &&
                    std::min(a.y1, b.y1) - std::max(a.y0, b.y0) > kZeroGap) return true;
            }
        }
        return false;
    };
    return overlaps(fixed_front) || overlaps(fixed_back);
}

}  // namespace kr
