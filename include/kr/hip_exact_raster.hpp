// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace kr::hip_raster {

using exact::Point;
using Path = std::vector<Point>;
enum class Test { Clearance, Ring, Closed };

// All coordinates and lengths are integer nanometres. One point is a round
// pad/via, two a capsule, three or more a polygon (including arc chords).
// Clearance excludes tangencies and is empty at zero clearance. Closed
// includes tangencies. Ring uses even-odd crossings and subtracts each hole.
struct Stamp {
    Path path;
    Test test = Test::Closed;
    std::int64_t radius = 0;  // circle/capsule only
    std::int64_t clearance = 0;
    std::vector<Path> holes{};  // Ring only
};

struct Layer {
    std::vector<Stamp> copper, zones;
};

enum class Source { Copper, Zones, Union };
enum class Connectivity { Four, Eight };

struct Board {
    int nx, ny;
    Point first;  // centre of cell (0,0)
    std::int64_t pitch;
    std::vector<Layer> layers;
    Connectivity connectivity = Connectivity::Four;
    Source source = Source::Union;  // sites for both labels and EDT
};

// Layer-major, then row-major. Components and distances never cross layers.
struct Result {
    std::vector<std::uint8_t> copper, zones;
    std::vector<int> labels;  // background 0, islands 1..N by first cell per layer
    std::vector<std::uint64_t> squared;  // cell units, UINT64_MAX for no sites
    std::vector<int> router_ids() const;  // flood_fill_zone_raster uses -1, 0..N-1
};

struct Differences {
    std::size_t copper, zones, labels, squared;
    bool equal() const { return !(copper || zones || labels || squared); }
};

// As in the packed reference, coordinates relative to first, grid extents
// and effective radii must have magnitude < 2^30. Invalid inputs throw.
// Define KR_ENABLE_HIP_EXACT_RASTER and link the .hip file for live builds.
// A GPU request always throws on failure, including a CPU-only build.
Result cpu(const Board&);
Result gpu(const Board&);
Differences compare(const Result& reference, const Result& candidate);
Result verified_gpu(const Board&);

namespace detail {
struct Ring { int start, count; };
struct Shape {
    Ring outer, holes;
    Point lo, hi;
    std::int64_t radius;
    Test test;
    bool zone;
};
struct Grid {
    int nx, ny, plane, total;
    std::int64_t pitch;
    Connectivity connectivity;
    Source source;
};
struct Packed {
    Grid grid;
    Path points;
    std::vector<Ring> holes;
    std::vector<Shape> shapes;
    std::vector<int> offsets;
};
Packed pack(const Board&);
}  // namespace detail
}  // namespace kr::hip_raster
