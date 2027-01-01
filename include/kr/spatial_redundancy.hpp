// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/hrproof.hpp"
#include "kr/router.hpp"

#include <array>
#include <vector>

namespace kr::spatial {

using hrproof::Nm;
struct Layer {
    Nm top, bottom; // Include the foil thickness. Z increases from front to back.
};

enum class Volume { Sphere, Cylinder, Cone };

struct Event {
    Volume volume;
    Nm radius;
    // Use zero for a sphere. For a cylinder, use {0, 0, height}.
    // For a cone, give the vector from the apex to the center of the base.
    // The half-angle is atan(radius / vector length). The apex can move freely.
    std::array<Nm, 3> axis{};
};

struct Group {
    std::vector<std::vector<int>> channels; // Board net indices, one list per channel.
    unsigned max_hits;
    Event event;
};

// Include all fixed copper and the supplied route. An empty route checks fixed copper alone.
// Return a binary .hrproof file. Throw std::invalid_argument if a check fails.
std::string certify(const Board& board, const RouteResult& route, const std::vector<Layer>& stack,
                    const Group& group, unsigned threads = 1);

struct Result {
    RouteResult route;
    std::vector<std::string> proofs; // One file per group, in input order.
};

// Route the complete board. Throw std::invalid_argument if the search or a check fails.
// With no groups, call the standard router with the specified thread count.
Result route(const Board& board, const std::vector<Layer>& stack, const std::vector<Group>& groups,
             unsigned threads = 1);

} // namespace kr::spatial
