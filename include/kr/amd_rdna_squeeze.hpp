// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Item 832. Standalone C++20 experiments. Define KR_RDNA_HIP when linking
// the HIP object and KR_RDNA_VULKAN for the Vulkan 1.3 / glslang backend.
// Without either switch these APIs have no driver or shader dependencies.
namespace kr::rdna {

using Index = std::uint32_t;
using Pair = std::pair<Index, Index>;
enum class Backend { cpu, automatic };
struct Execution {
    bool live = false;
    std::string device;
    std::string fallback;
};

// Row-major signed clearance margins. Negative entries are directed
// conflicts. The five-point Laplacian uses a zero halo outside the grid.
struct Reduction : Execution {
    std::vector<Index> edges; // Stable flattened indices.
    std::vector<std::int64_t> stencil;
    std::vector<std::int32_t> minima;
};
Reduction reduce(std::span<const std::int32_t> margins, Index columns, Backend = Backend::automatic);

struct Disc {
    std::int32_t x, y;
    Index radius;
};
using Board = std::vector<Disc>;
bool violates(Disc a, Disc b, Index gap); // Inclusive, in integer board units.
std::vector<Pair> exhaustive(std::span<const Disc> board, Index gap);

struct Round {
    std::vector<Pair> pairs;
    std::uint64_t candidates = 0;
    bool updated = false;
};
// The first board is the initial build. Later boards retain primitive IDs.
// Only exact-filtered pairs are returned. Disable refit for a rebuild control.
struct Sweep : Execution {
    std::vector<Round> rounds;
};
Sweep query(std::span<const Board> boards, Index gap, bool refit = true, Backend = Backend::automatic);

struct MatrixMode {
    Index m, n, k;
    std::string a, b, c, result;
    bool saturating;
    Index scope;
};
struct Projection : Execution {
    std::vector<MatrixMode> modes;
    std::vector<double> values;
};
// Row-major MxK and KxN. CPU uses FP64. GPU uses FP16 with an FP32 accumulator.
Projection project(std::span<const float> a, std::span<const float> b, Index m, Index n, Index k,
                   Backend = Backend::automatic);

struct Chunk {
    Index first, count;
    std::uint64_t budget_ns;
    bool operator==(const Chunk&) const = default;
};
// cost_ns is a conservative per-element upper estimate including overhead.
// This bounds planned work, not scheduling delays or device faults.
std::vector<Chunk> plan(Index count, std::uint64_t cost_ns, std::uint64_t chunk_budget_ns);

struct Stream : Execution {
    std::vector<Index> values;
    std::uint64_t visible_local_bytes = 0;
    std::uint64_t completed = 0;
    bool dedicated_transfer = false;
    bool timestamp_overlap = false;
    double max_submit_ns = 0;
};
// Add deltas modulo 2^32. Two ring slots allow compute i+1 during readback i.
Stream stream(std::span<const Index> base, std::span<const Index> deltas, std::uint64_t cost_ns,
              std::uint64_t chunk_budget_ns, Backend = Backend::automatic);
} // namespace kr::rdna
