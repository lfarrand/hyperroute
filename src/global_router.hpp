// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Congestion-aware global router over a coarse capacity graph (plan item 11).
//
// Parameterized by boundary capacities, per-cell via capacities and cell size so the same stage
// can be applied to its own output (plan item 31): it does not assume that the level below is
// the fine routing grid, and hands down widened corridors as sets of lower-level cells.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "astar_heap.hpp"
#include "kr/bus_guidance.hpp"

namespace kr::detail {

// A 3D coarse routing graph (layers x nx x ny) with horizontal/vertical boundary capacities and
// per-cell via capacities, all in default-track / via units.
//
// Boundary encoding:
//   cap_x[(l * ny + y) * nx + x] : boundary between (l, x, y) and (l, x + 1, y) for x + 1 < nx
//   cap_y[(l * ny + y) * nx + x] : boundary between (l, x, y) and (l, x, y + 1) for y + 1 < ny
//   cap_v[y * nx + x]            : via capacity inside coarse cell (x, y)
//
// A negative boundary capacity (< 0) marks a solid wall (outline/keepout with no non-blocked fine
// cell on the boundary); 0 marks a tight boundary (e.g. crowded pads) passable only to enter/exit
// a terminal or on fallback at high congestion penalty; > 0 is the nominal track capacity.
struct GlobalGraph {
    int nl = 0;
    int nx = 0;
    int ny = 0;
    // Lower-level cells per cell of this graph, and lower-level grid dimensions.
    int cell_step_x = 1;
    int cell_step_y = 1;
    int child_nx = 0;
    int child_ny = 0;
    double cell_um = 0.0;
    float via_cost = 4.0f;
    // Plan item 70 (PR 2): physical coordinate mapping & corridor flags (defaults keep existing behavior identical).
    double origin_x = 0.0;
    double origin_y = 0.0;
    double fine_g = 0.0;
    bool force_guided_corridor = false;  // when true, expand_corridor returns 1 if >0 so guided detours are honored
    bool tight_guide_corridor = false;   // when true, keep trunk cells tightly within the coarse path (Hard guide mode)

    std::vector<float> cap_x;
    std::vector<float> cap_y;
    std::vector<float> cap_v;
    std::vector<float> layer_h_cost;  // per layer, >= 1.0f
    std::vector<float> layer_v_cost;  // per layer, >= 1.0f

    bool empty() const { return nl <= 0 || nx <= 0 || ny <= 0; }
    std::size_t plane_cells() const { return static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny); }
    std::size_t node_count() const { return static_cast<std::size_t>(nl) * plane_cells(); }
    std::size_t nidx(int l, int x, int y) const {
        return (static_cast<std::size_t>(l) * static_cast<std::size_t>(ny) + static_cast<std::size_t>(y)) *
                   static_cast<std::size_t>(nx) +
               static_cast<std::size_t>(x);
    }
    std::size_t cidx(int x, int y) const { return static_cast<std::size_t>(y) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x); }
    Vec2 cell_center_um(int cx, int cy) const {
        if (fine_g > 0.0 && child_nx > 0 && child_ny > 0) {
            const int fx0 = cx * cell_step_x;
            const int fx1 = (cx + 1) * cell_step_x - 1 < child_nx ? (cx + 1) * cell_step_x - 1 : child_nx - 1;
            const int fy0 = cy * cell_step_y;
            const int fy1 = (cy + 1) * cell_step_y - 1 < child_ny ? (cy + 1) * cell_step_y - 1 : child_ny - 1;
            return {origin_x + 0.5 * static_cast<double>(fx0 + fx1) * fine_g,
                    origin_y + 0.5 * static_cast<double>(fy0 + fy1) * fine_g};
        }
        return {(static_cast<double>(cx) + 0.5) * cell_um, (static_cast<double>(cy) + 0.5) * cell_um};
    }

    // Coarsen this graph by merging (fx x fy) cells into one parent cell (plan item 31): sums
    // outer boundary capacities and internal via capacities, without referencing any fine grid.
    static GlobalGraph coarsen(const GlobalGraph& lower, int fx, int fy);
};

// Ordered intermediate waypoint chain for one connection (plan item 81 / Step MC9 RND portals).
struct GlobalWaypointConn {
    int pad_a = -1;                 // local pad index in [0, pad_cells.size())
    int pad_b = -1;                 // local pad index in [0, pad_cells.size())
    std::vector<int> portal_cells;  // ordered coarse node indices from pad_a to pad_b
};

// One net presented to the global router.
struct GlobalNetInput {
    int net_id = -1;
    float track_demand = 1.0f;
    float via_demand = 1.0f;
    bool allow_via = true;
    // Per pad k: coarse node indices (nidx(l, x, y)) that touch pad k's terminals.
    std::vector<std::vector<int>> pad_cells;
    // Per pad k: representative (x, y) in physical units for deterministic Prim chaining order.
    std::vector<std::pair<double, double>> pad_pos;
    // Optional existing-copper group rep per pad (empty if none; pads with the same rep >= 0 are
    // already connected and join the coarse tree together).
    std::vector<int> pad_rep;
    // Optional ordered portal waypoints for cross-region MST connections (empty unless RND/bus/guide is active).
    std::vector<GlobalWaypointConn> waypoint_conns;
    // Plan item 70 (PR 2): optional per-net bus corridor / User.* guide polyline guidance (all empty/off by default).
    int preferred_layer = -1;
    const GuidePolyline* guide = nullptr;
    GuideCorridorOptions guide_opt;
    const BusCluster* bus_cluster = nullptr;
    int bus_member_index = -1;
    BusAttractionParams bus_attraction;
};

// Output global route for one net.
struct GlobalNetRoute {
    // Per pad k: coarse path nodes connecting pad k to the net's coarse tree (empty if trivial/unrouted).
    std::vector<std::vector<int>> pad_paths;
    // Union of all coarse nodes used by the net's global tree (deduplicated, sorted).
    std::vector<int> all_cells;
    // 2D coarse bounding box of all_cells (bx1 < bx0 if empty).
    int bx0 = 0, by0 = 0, bx1 = -1, by1 = -1;
};

// Deterministic PathFinder-style negotiated global router over a GlobalGraph.
class GlobalRouter {
public:
    void init(GlobalGraph g);
    const GlobalGraph& graph() const { return g_; }
    bool ready() const { return !g_.empty(); }

    // Initial full global routing pass over `nets` in `order` (indices into `nets`), up to
    // `max_passes` congestion-negotiation iterations. Polls `stop` (when provided) between nets
    // and periodically inside coarse searches. Returns coarse A* expansions spent.
    long long route_all(const std::vector<GlobalNetInput>& nets, const std::vector<int>& order, int max_passes = 10,
                        const std::function<bool()>& stop = {});

    // Re-plan only `replan_indices` (indices into `nets`) using `base_x`, `base_y`, `base_v`
    // (real occupancy demand of all clean/fixed nets) as fixed base load. Polls `stop` (when
    // provided) between nets and periodically inside coarse searches. Returns coarse A*
    // expansions spent.
    long long replan(const std::vector<GlobalNetInput>& nets, const std::vector<int>& replan_indices,
                     const std::vector<float>& base_x, const std::vector<float>& base_y,
                     const std::vector<float>& base_v, int max_passes = 4, const std::function<bool()>& stop = {});

    // Lookup route by net index into `nets` (same indexing as `nets` passed to route_all).
    const GlobalNetRoute* route_of(std::size_t idx) const {
        return idx < routes_.size() ? &routes_[idx] : nullptr;
    }

    // Total overflow summed over all boundaries and via cells (for diagnostics and tests).
    double total_overflow() const;

    // Per 2D coarse cell (y * nx + x): 1 if any boundary or via capacity touching the cell is
    // strictly overflowed (load > cap) or carries high negotiation history (hist > 1.5), else 0.
    // Used for adaptive corridor widening (narrow trunks in open space, wider guides through hotspots).
    std::vector<uint8_t> congested_cells() const;

    // Expand a coarse node path into a widened corridor mask (`mark` of size g.nx * g.ny) and
    // per-cell preferred layer bitmask (`layer_pref` of size g.nx * g.ny), updating deterministic
    // hashes and returning the lower-level bounding box [x0, y0, x1, y1] (in g.child_nx x g.child_ny)
    // plus the number of marked coarse 2D cells. When `congested` is non-null (size g.nx * g.ny),
    // uncongested interior trunk cells stay at radius 0 (with inner 90-degree corner cells added)
    // while endpoints, vias and congested cells widen by `widen_r`.
    static int expand_corridor(const GlobalGraph& g, const std::vector<int>& coarse_path, int widen_r,
                               std::vector<uint32_t>& mark, uint32_t gen, uint64_t& corr_hash,
                               std::vector<uint64_t>& layer_pref, uint64_t& layer_hash, int out_child_win[4],
                               const std::vector<uint8_t>* congested = nullptr);

    // Return the explicit sorted list of lower-level 2D cells (y * child_nx + x) covered by
    // widening `coarse_path` by `widen_r` coarse cells (plan item 31 multi-level handoff helper).
    static std::vector<int> lower_cells(const GlobalGraph& g, const std::vector<int>& coarse_path, int widen_r);

private:
    GlobalGraph g_;
    std::vector<float> usage_x_, usage_y_, usage_v_;
    std::vector<float> base_x_, base_y_, base_v_;
    std::vector<float> hist_x_, hist_y_, hist_v_;
    std::vector<GlobalNetRoute> routes_;

    // Reusable A* scratch.
    RadixHeap heap_;
    std::vector<float> gcost_;
    std::vector<int> parent_;
    std::vector<uint32_t> seen_;
    std::vector<uint32_t> closed_;
    uint32_t seen_gen_ = 0;
    std::vector<uint32_t> goal_;
    uint32_t goal_gen_ = 0;
    std::vector<uint32_t> src_mark_;
    uint32_t src_gen_ = 0;

    void add_route_usage(const GlobalNetRoute& r, float track_demand, float via_demand, float sign);
    void rebuild_usage(const std::vector<GlobalNetInput>& nets, const std::vector<int>& active_indices);
    bool route_has_overflow(const GlobalNetRoute& r) const;
    void update_history(float hist_inc);
    long long route_one_net(const GlobalNetInput& in, GlobalNetRoute& out, float pres, const std::function<bool()>& stop,
                            const std::vector<std::vector<Vec2>>* bus_neighbors = nullptr);
    bool search_coarse_win(const std::vector<int>& sources, const std::vector<int>& goals, float track_demand,
                           float via_demand, bool allow_via, float pres, int wx0, int wy0, int wx1, int wy1,
                           std::vector<int>& path, long long& expansions, const std::function<bool()>& stop,
                           const GlobalNetInput* guidance = nullptr,
                           const std::vector<std::vector<Vec2>>* bus_neighbors = nullptr,
                           bool guide_reverse = false);
    bool search_coarse(const std::vector<int>& sources, const std::vector<int>& goals, float track_demand,
                       float via_demand, bool allow_via, float pres, std::vector<int>& path, long long& expansions,
                       const std::function<bool()>& stop, const GlobalNetInput* guidance = nullptr,
                       const std::vector<std::vector<Vec2>>* bus_neighbors = nullptr,
                       bool guide_reverse = false);
    std::vector<Vec2> route_to_polyline_um(const GlobalNetRoute& r) const;
};

}  // namespace kr::detail
