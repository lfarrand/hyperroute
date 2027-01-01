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
    bool simdgroup_matrix = false, cooperative_tensor = false;
    // Ray queries can be emulated on Apple7/8. Only Apple9+ has hardware RT.
    bool hardware_refit = false;
};
Device probe();
Device capabilities(unsigned apple_family, bool metal4, bool residency, bool raytracing);
enum class Timeline { cpu, fenced, metal4 };
Timeline select_timeline(const Device& device, Timeline ceiling = Timeline::metal4);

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
enum class Traversal { software, metal_query, hardware };
// Allow emulated Metal queries for parity checks only. On Apple7/8 the
// normal path uses the CPU tree even if supportsRaytracing is true.
enum class Refit { automatic, allow_emulation };
// Use refit_only for incremental edits after qualification. In this mode
// rebuilt stays empty and no second tree or scratch allocation is needed.
enum class Rebuild { verify, refit_only };
std::vector<Snapshot> refit_series(std::span<const Scene>, Traversal* used = nullptr,
                                   Refit = Refit::automatic, Rebuild = Rebuild::verify);

using Tile = std::array<float, 16 * 16>;
enum class Projection { automatic, simdgroup, cooperative, cpu };
// Row-major feature and weight tiles. Metal rounds inputs to half.
Tile project(const Tile&, const Tile&, Projection = Projection::automatic, Projection* used = nullptr);

// Each directed edge adds one occupant to its source cell. The first 256
// nonzero tests form a zero-padded 16 x 16 feature tile for the dense layer.
// Scores are advisory. Only the integer cells and ordered edges are Class A.
struct Wave {
    std::span<const Box> boxes;
    std::span<const Candidate> candidates;
};
struct WaveResult {
    Edges edges;
    std::vector<std::uint32_t> cells;
    Tile scores{};
};
struct BatchResult {
    Timeline used = Timeline::cpu;
    bool tensor = false;
    std::vector<WaveResult> waves;
};
// One completion at the batch boundary. A failed backend retries the entire
// batch on the next tier. The ceiling permits reproducible fallback tests.
BatchResult score_waves(std::span<const Wave>, const Tile& weights, Timeline ceiling = Timeline::metal4);

namespace detail {
Tile scalar_project(const Tile&, const Tile&);
BatchResult scalar_waves(std::span<const Wave>, const Tile&);
std::vector<Snapshot> software_series(std::span<const Scene>, Rebuild);
void validate_candidates(std::span<const Box>, std::span<const Candidate>);
void validate_series(std::span<const Scene>);
}
} // namespace kr::cq
