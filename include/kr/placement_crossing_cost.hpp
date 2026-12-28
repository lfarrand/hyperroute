// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "kr/exact_geometry.hpp"
#include "kr/placer.hpp"

namespace kr {

struct BusPlan;

struct PlacerBusSegment {
    exact::Point a_nm, b_nm;
};

// Count proper interior intersections within one bus, once per pair of nets.
std::int64_t count_placement_crossings(std::span<const PlacerBusSegment> bus);

struct PlacerCrossingScore {
    std::int64_t crossings = 0;
    double pin_side_penalty = 0.0;  // Sum of unsigned angles in degrees.

    double cost(double wirelength, const PlacerOptions& options) const;
};

// Bind the original bus endpoints once. Only poses can change between evaluations.
// The plan uses the identity keys and world pad positions of the initial board.
class PlacerCrossingCost {
public:
    PlacerCrossingCost(const PlacerBoard& board, const PlacerIdentityTable& ids, const BusPlan& plan);

    PlacerCrossingScore evaluate(const PlacerBoard& board, const PlacerOptions& options,
                                 std::vector<PlacerBusCrossings>* report = nullptr) const;

private:
    struct Pad {
        std::size_t part, pin;
    };
    struct Link {
        Pad a, b;
    };
    struct Face {
        std::size_t part, other;
        Vec2 centre, other_centre, normal;
    };
    std::vector<std::vector<Link>> buses_;
    std::vector<Face> faces_;
};

}  // namespace kr
