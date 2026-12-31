// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "kr/unrouted_explain_pool.hpp"

// Item 211. Frozen, already quantized pad-pair windows. Build all three units
// with KR_ENABLE_HIP_EXPLAIN_UNROUTED when linking hip_explain_unrouted.hip.
namespace kr::hip_explain {

enum class Object { Empty, Copper, Pad, Keepout, Hole, BoardEdge, ViaRule, LayerLimit };

struct Cell {
    Object object = Object::Empty;
    int net_id = -1;  // -1 for unowned obstacles
    int obstacle_id = -1;
};

// One canonical occupancy per cell, x fastest, then y, then layer.
// Copper is movable. Own copper and own pads are transparent. Other
// obstacles are static. The grid models axial steps including adjacent
// layers. A window result makes no claim about paths outside the window.
struct Grid {
    ExplainWindow size{};
    std::int64_t x_nm = 0, y_nm = 0, pitch_nm = 1;
    std::vector<Cell> cells;
    std::vector<std::string> net_names;  // optional, indexed by net_id
};

struct Window {
    ExplainWindow size{};
    int x = 0, y = 0, layer = 0;
    int source = 0, target = 0;  // flat indices local to this window
    int net_id = 0;
};

struct Search {
    std::size_t net_order_index = 0;
    std::string pad;
    Window window;
};

enum class Status { Reachable, BlockedByOtherNets, Static };

struct Blocker {
    int net_id, obstacle_id, cell_idx;  // lowest board cell for this object
    Object object;
    std::size_t cells;  // distinct exposed cells
    bool operator==(const Blocker&) const = default;
};

struct Explanation {
    std::size_t net_order_index;
    int net_id;
    std::string pad;
    Status status;
    // First blocker in (net_id, obstacle_id, cell_idx) order, or source when reachable.
    std::int64_t x_nm, y_nm;
    int layer;
    std::vector<Blocker> blockers;
    bool operator==(const Explanation&) const = default;
};

enum class Backend { Sequential, Pool, Hip };

struct Options {
    Backend backend = Backend::Hip;
    std::size_t workers = 4;
    std::size_t max_gpu_cells = 65536;  // per search, including layers
};

struct Report {
    std::vector<Explanation> explanations;
    std::string json, text;
    // Counts include every distinct shape. Only requested HIP work can fall back.
    std::size_t window_buckets = 0, gpu_searches = 0, cpu_fallback_searches = 0;
};

// Within each net_order_index, preserve input pad order. Invalid dimensions,
// indices, occupancy or unrepresentable coordinates throw std::invalid_argument.
Report explain(const Grid& grid, const std::vector<Search>& searches, Options options = {});

namespace detail {

// Boundary of the source component on the frozen grid (movable blockers)
// or the bare grid (static blockers). Never publish partial device output.
struct Frontier {
    Status status = Status::Reachable;
    std::vector<int> cells;
    int bottleneck = -1;
};

#ifdef KR_ENABLE_HIP_EXPLAIN_UNROUTED
// One lazily uploaded snapshot for the duration of a single explain() call.
class DeviceGrid {
   public:
    DeviceGrid() = default;
    DeviceGrid(const DeviceGrid&) = delete;
    DeviceGrid& operator=(const DeviceGrid&) = delete;
    ~DeviceGrid();
    bool run(const Grid& grid, const std::vector<Search>& searches, const ExplainBatch& batch,
             std::vector<Frontier>& results);

   private:
    Cell* board_ = nullptr;
};
#endif

}  // namespace detail
}  // namespace kr::hip_explain
