// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "sparse_pages.hpp"
#include <array>
namespace sparse_pages {
struct Offer {
    U node, parent, generation, distance, pathmax, occupancy;
    float gn, step, bend, pressure, history, heuristic, popped;
};
struct Relaxed { U eligible, invalidate, priority, cost; };
using Offers = std::array<Offer, 8>;
using Replies = std::array<Relaxed, 8>;
Replies relax(const std::vector<Buffer>& slabs, const Buffer& directory, const Offers& offers, U mask);
}
