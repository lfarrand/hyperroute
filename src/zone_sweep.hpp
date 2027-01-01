// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/incremental_copper_healer.hpp"

#include <array>
#include <map>

namespace kr::zone::sweep {
enum Group { Edge, Outline, Block, Gap, Bridge, Core, Probe, Offset, Count };

struct Bounds {
    Point lo, hi;

    bool meets(const Bounds& other, Nm margin = 0) const {
        return lo.x <= other.hi.x + margin && lo.y <= other.hi.y + margin &&
               hi.x + margin >= other.lo.x && hi.y + margin >= other.lo.y;
    }
};

Bounds bounds(const Ring& ring);

struct Mask {
    Group group;
    Ring ring;
    Bounds box = bounds(ring);
    bool operator==(const Mask& other) const { return group == other.group && ring == other.ring; }
};
using Masks = std::vector<Mask>;
using Inside = bool (*)(const std::array<int, Count>&);

// Retain the source edge until the last join. Do not round at a tile boundary.
struct Side {
    std::size_t mask, vertex;
    auto operator<=>(const Side&) const = default;
};
struct Span {
    Nm x, end;
    Side top, bottom;
};
struct Strip {
    Masks masks;
    std::vector<Span> spans;
};
using Cache = std::map<Nm, std::shared_ptr<const Strip>>;

struct ZoneCache {
    Cache erosion, bulk, bridges, union_fill;
    unsigned workers = 1;
    TileCounts counts;
    std::vector<Ring> slice(Cache& cache, const Masks& masks, Inside inside, Nm scale = 1);
};

std::vector<Span> spans(const Masks& masks, Inside inside, Nm left, Nm right);
std::vector<Ring> finish(const Masks& masks, const std::vector<Span>& spans);
void validate_board(const Board& board);
Fill heal(const Board& board, const Zone& zone, ZoneCache& cache);
}  // namespace kr::zone::sweep
