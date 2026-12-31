// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kr/unrouted_explain_pool.hpp"

namespace kr::metal_explain {

// Frozen, pre-rasterised occupancy. Legal steps are face neighbours (including
// adjacent layers). A caller must encode restrictions in the grid. This is a
// bounded connectivity diagnostic, not a weighted routing or legality proof.
inline constexpr int32_t empty = -2, fixed = -1;
struct Cell {
    int32_t net_id = empty;  // fixed obstacle, empty, or owner (zero is valid)
    uint32_t obstacle_id = 0;
    int32_t gap_nm = 0;     // exact signed clearance supplied at this obstacle cell
};

struct Grid {
    ExplainWindow size;
    int64_t x_nm = 0, y_nm = 0;  // centre of cell (0,0)
    int32_t pitch_nm = 1;
    std::vector<Cell> cells;  // x fastest, then y, then layer
};

struct Search {
    uint32_t net_order_index;
    int32_t net_id;
    std::string net, pad, stage;
    int x, y, layer;
    ExplainWindow size;
    // Dense indices within the unpadded window, same layout as Grid.
    std::vector<uint32_t> sources, targets;
};

enum class Backend { Sequential, Pool, Metal };
struct Options {
    Backend backend = Backend::Sequential;
    std::size_t workers = 1;
    std::size_t max_window_cells = 4096;  // after rounding each planar dimension up to 8
    std::size_t max_bucket_bytes = 128u << 20;
};

struct Witness {
    int32_t net_id;
    uint32_t obstacle_id, cell_idx;  // global board index
    int32_t gap_nm;
    int64_t x_nm, y_nm;
    int layer;
    bool operator==(const Witness&) const = default;
};

enum class Kind { Reachable, OtherNets, Static, NoTerminal };
struct Explanation {
    uint32_t net_order_index;
    Kind kind;
    // Distinct occupied cells adjacent to the reached component, including
    // occupied sources. Reachable and missing-terminal searches have none.
    uint32_t frontier_cells;
    std::optional<Witness> blocker;     // min (net_id, obstacle_id, cell_idx)
    std::optional<Witness> bottleneck;  // min (gap_nm, cell_idx) over the same frontier
    bool operator==(const Explanation&) const = default;
};

struct Report {
    std::vector<Explanation> results;
    std::string text, json;
    std::size_t gpu_searches = 0, cpu_fallback_searches = 0, window_buckets = 0;
};

// Stable within each net. Invalid geometry or terminal indices throw
// std::invalid_argument before dispatch. Telemetry is separate from report bytes.
Report explain(const Grid&, const std::vector<Search>&, Options = {});

namespace detail {
inline constexpr uint32_t none = UINT32_MAX;
struct Result {
    uint32_t reached = 0, ignoring_copper = 0, count = 0, blocker = none, gap = none;
};

inline uint32_t index(const Grid& grid, const Search& s, int x, int y, int z) {
    return ((uint32_t(s.layer + z) * grid.size.rows + s.y + y) * grid.size.columns + s.x + x);
}

// Writes only the batch's original input slots. A failed dispatch is replayed in full.
bool dispatch(const Grid&, const std::vector<Search>&, const ExplainBatch&, std::size_t byte_limit,
              std::vector<Result>&);
}  // namespace detail
}  // namespace kr::metal_explain
