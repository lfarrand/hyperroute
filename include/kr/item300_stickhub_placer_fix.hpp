// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

namespace kr {

// Count push targets, including those that fail to produce a blocker pose.
// Keep the existing count of successful relocations for the placement report.
class PlacerRelocationBudget {
public:
    explicit PlacerRelocationBudget(int limit);
    bool take();
    bool exhausted() const;

private:
    int remaining_;
};

// Necessary condition only. The existing exact segment predicates decide
// every case inside the expanded box, including all boundary contacts.
bool placer_edge_may_touch(const Box& courtyard, Vec2 a, Vec2 b, double margin_um);

// Strict comparison for callers that need only a threshold, not the distance.
bool placer_boundary_nearer(Vec2 point, const std::vector<Vec2>& polygon, double distance_um);

// A caller may opt in to two-sided packing for a board with overlapping
// fixed obstacles. Never infer permission to change sides from geometry.
bool placer_use_two_sided_pack(bool permitted, const std::vector<Box>& fixed_front,
                               const std::vector<Box>& fixed_back);

}  // namespace kr
