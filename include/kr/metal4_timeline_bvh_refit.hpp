// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Build the Apple implementation with ARC, Metal and Foundation. Define
// KR_CQ_PORTABLE for the scalar implementation on an Apple test host.
namespace kr::cq {

// Closed, ordered bounds of a copper segment including its clearance envelope.
// Indices stay stable across snapshots. A touch counts as a potential conflict.
struct Box {
    std::int32_t left, bottom, right, top, layer;
};
using Scene = std::vector<Box>;
struct Candidate {
    std::uint32_t a, b, active;
};
using Edge = std::array<std::uint32_t, 2>;
using Edges = std::vector<Edge>;

struct Device {
    std::string name;
    unsigned apple_family = 0; // highest family tested, through Apple10
    bool metal4 = false, residency = false, raytracing = false;
    // cooperative_tensor selects the automatic Apple10+ path. Earlier
    // devices with Metal 4 may also execute it when explicitly requested.
    bool simdgroup_matrix = false, cooperative_tensor = false;
};
Device probe();

// Class A preserves candidate order and multiplicity. Class B enumerates
// unordered pairs once, sorted by index. Invalid indices are rejected.
Edges reference_edges(std::span<const Box>, std::span<const Candidate>);
Edges compact_edges(std::span<const Box>, std::span<const Candidate>);
Edges exhaustive_pairs(std::span<const Box>);
struct Comparison {
    std::size_t missed_pairs = 0, extra_pairs = 0;
};
Comparison compare_pairs(const Edges& expected, const Edges& actual); // both sorted

struct Snapshot {
    Edges refitted, rebuilt;
};
// First snapshot builds the persistent tree. Later snapshots refit it in place.
// GPU inputs are limited to 65535 boxes, coordinates and layers in +/-2^21.
// Scratch output uses one bit per ordered pair. Empty scenes have no pairs.
std::vector<Snapshot> refit_series(std::span<const Scene>);

using Tile = std::array<float, 16 * 16>;
enum class Projection { automatic, simdgroup, cooperative };
// Row-major feature and weight tiles. Metal rounds inputs to half.
Tile project(const Tile&, const Tile&, Projection = Projection::automatic);

namespace detail {
void validate_candidates(std::span<const Box>, std::span<const Candidate>);
void validate_series(std::span<const Scene>);
}
} // namespace kr::cq
