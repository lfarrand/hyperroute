// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals
// (plan item 81 / Step MC9, PR 1 of 2).
//
// Builds a deterministic, thread-count-independent binary spatial partition tree
// over a board's on-board pads, classifies routable nets and 2-terminal MST
// connections into leaf-local vs seam-crossing, allocates exact-clearance-verified
// monotonic portal terminals along cut seams using StaticChecker plus exact
// pairwise portal clearance, splits nets into leaf-region sub-problems, and
// deterministically stitches routed fragments back into unified NetRoute copper.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/router.hpp"

namespace kr {

// Orientation of an internal RND tree cut line.
// Vertical: constant-X line `x = cut_coord` splitting left/right (prefers horizontal crossing layers).
// Horizontal: constant-Y line `y = cut_coord` splitting bottom/top (prefers vertical crossing layers).
enum class RndCutAxis {
    None = 0,
    Vertical = 1,
    Horizontal = 2,
};

const char* rnd_cut_axis_name(RndCutAxis axis);

// Cut coordinate selection strategy for recursive spatial partitioning.
enum class RndCutStrategy {
    Median = 0,    // balanced pad-count median split (falls back to midpoint if degenerate)
    Midpoint = 1,  // geometric midpoint split
};

// Classification of a 2-terminal connection in the RND tree.
enum class RndConnKind {
    LeafLocal = 0,          // both pads lie inside one leaf region
    PortalSplit = 1,        // crosses one or more cut seams via exact-clearance-verified portals
    DirectCrossRegion = 2,  // crosses a seam with zero legal portal slots; routed directly at LCA
};

// Configuration for fixed-tree RND partitioning and portal allocation.
// Defaults are calibrated against Step S14's 1x-16x tiled-video census:
// video-1x (371 routable nets) stays untouched; 4x (1484), 8x (2968), 16x (5936)
// decompose cleanly across 4, 8, and 16 leaf regions.
struct RndOptions {
    // Target binary-tree depth in [1, 4] (2..16 leaf regions).
    // 0 = automatic from routable net count: <2000 -> 2 (4 leaves), <4500 -> 3 (8 leaves), >=4500 -> 4 (16 leaves).
    int max_depth = 0;
    // Adaptive size gates: RND activates only when routable_nets >= min_nets_for_rnd
    // and cross-region connections >= min_spanning_conns (unless force_enable is true).
    int min_nets_for_rnd = 500;
    int min_spanning_conns = 16;
    RndCutStrategy cut_strategy = RndCutStrategy::Median;
    // Candidate grid spacing along cut seams in um (0 = automatic from track/clearance rules).
    double seam_step_um = 0.0;
    // Half-length of the perpendicular seam-crossing capsule checked against StaticChecker
    // at each portal candidate (0 = automatic 0.5 * track_width).
    double portal_stub_um = 0.0;
    // Minimum region extent along a cut axis to allow subdividing further.
    double min_region_extent_um = 1000.0;
    // Minimum pad count inside a node required to subdivide under Median strategy.
    int min_pads_to_split = 4;
    // Bypass min_nets_for_rnd / min_spanning_conns gates (for tests and diagnostics).
    bool force_enable = false;
};

struct RndTreeNode {
    int id = -1;
    int parent = -1;
    int left = -1;     // low side: x < cut_coord (Vertical) or y < cut_coord (Horizontal)
    int right = -1;    // high side: x >= cut_coord (Vertical) or y >= cut_coord (Horizontal)
    int depth = 0;     // 0 = root
    int leaf_id = -1;  // [0 .. leaf_count - 1] iff leaf, else -1
    Box bbox;          // spatial bounding box of this node
    RndCutAxis cut_axis = RndCutAxis::None;
    double cut_coord = 0.0;

    // Exact cut-defined domain bounds (unbounded outer faces use +-1e300 and face_node == -1).
    double dom_x0 = -1e300;
    double dom_x1 = 1e300;
    double dom_y0 = -1e300;
    double dom_y1 = 1e300;
    int face_node_x0 = -1;
    int face_node_x1 = -1;
    int face_node_y0 = -1;
    int face_node_y1 = -1;

    bool is_leaf() const { return left < 0 && right < 0; }
};

struct RndRegionTree {
    Box root_bbox;
    int max_depth_reached = 0;
    int leaf_count = 0;
    std::vector<RndTreeNode> nodes;
    std::vector<int> leaf_node_ids;  // leaf_node_ids[leaf_id] == node.id
    // Node IDs grouped bottom-up: bottom_up_levels[0] = leaves, bottom_up_levels.back() = {0} (root).
    std::vector<std::vector<int>> bottom_up_levels;

    bool empty() const { return nodes.empty(); }
    // Deterministic binary descent returning a valid leaf_id in [0, leaf_count - 1] (or -1 if empty).
    int locate_leaf(Vec2 p) const;
    // Lowest common ancestor internal (or leaf) node ID for two leaf IDs.
    int lca_node(int leaf_a, int leaf_b) const;
};

// Exact-clearance-verified portal site sitting on an internal tree cut seam.
struct RndPortal {
    int id = -1;
    int net = -1;
    std::string net_name;
    int conn_id = -1;
    int seam_node = -1;
    RndCutAxis cut_axis = RndCutAxis::None;
    int left_leaf = -1;
    int right_leaf = -1;
    int layer = 0;
    Vec2 pos;
    double width = 0.0;
    double clearance = 0.0;    // effective clearance enforced (includes safety margin)
    double stub_um = 0.0;      // exact perpendicular crossing-capsule half-length checked at allocation
    double ideal_coord = 0.0;  // natural crossing coordinate along the seam
};

struct RndTerminal {
    enum class Kind {
        Pad = 0,
        Portal = 1,
    };
    Kind kind = Kind::Pad;
    int pad_index = -1;  // valid when kind == Pad
    int portal_id = -1;  // valid when kind == Portal
    int layer = -1;      // -1 for Pad (any pad copper layer); >= 0 for Portal
    Vec2 pos;
};

struct RndFragment {
    int id = -1;
    int net = -1;
    std::string net_name;
    int conn_id = -1;
    int leaf_id = -1;
    bool is_local_net = false;
    RndTerminal start;
    RndTerminal end;
};

struct RndConnection {
    int id = -1;
    int net = -1;
    std::string net_name;
    int pad_a = -1;
    int pad_b = -1;
    int leaf_a = -1;
    int leaf_b = -1;
    int lca_node = -1;
    RndConnKind kind = RndConnKind::LeafLocal;
    std::vector<int> portal_ids;    // ordered pad_a -> pad_b; non-empty iff PortalSplit
    std::vector<int> fragment_ids;  // ordered pad_a -> pad_b
};

struct RndNetClass {
    int net = -1;
    std::string net_name;
    bool leaf_local = false;
    int home_leaf = -1;  // >= 0 iff leaf_local
    int lca_node = -1;
    std::vector<int> conn_ids;
};

struct RndSubProblem {
    int leaf_id = -1;
    int tree_node_id = -1;
    Box region_box;
    std::vector<int> local_nets;    // indices into Board::nets wholly inside this leaf
    std::vector<int> fragment_ids;  // indices into RndDecomposition::fragments
};

struct RndDecompositionStats {
    bool activated = false;
    std::string deactivation_reason;
    int leaf_count = 0;
    int tree_depth = 0;
    int routable_nets = 0;
    int local_nets = 0;
    int spanning_nets = 0;
    int total_connections = 0;
    int local_connections = 0;
    int split_connections = 0;
    int fallback_direct_connections = 0;
    int portals_allocated = 0;
    int fragments_total = 0;
    int seam_inversions = 0;
    int min_leaf_fragments = 0;
    int max_leaf_fragments = 0;
    double balance_ratio = 1.0;
    std::vector<int> fragments_per_leaf;

    std::string to_json() const;
};

struct RndDecomposition {
    bool activated = false;
    RndRegionTree tree;
    std::vector<RndNetClass> nets;
    std::vector<RndConnection> connections;
    std::vector<RndPortal> portals;
    std::vector<RndFragment> fragments;
    std::vector<RndSubProblem> subproblems;
    // Direct cross-region connection IDs grouped by internal tree node ID (size == tree.nodes.size()).
    std::vector<std::vector<int>> node_direct_conns;
    // Per-net exclusion mask copied from RouterOptions::skip_nets (size == Board::nets.size()).
    std::vector<uint8_t> skipped_nets;
    RndDecompositionStats stats;
};

// Routed copper returned by a leaf worker for one RndFragment.
struct RndFragmentRoute {
    int fragment_id = -1;
    int net = -1;
    bool routed = false;
    std::vector<RoutedWire> wires;
    std::vector<RoutedVia> vias;
};

// Routed copper returned for a fallback DirectCrossRegion connection.
struct RndDirectRoute {
    int conn_id = -1;
    int net = -1;
    bool routed = false;
    std::vector<RoutedWire> wires;
    std::vector<RoutedVia> vias;
};

struct RndStitchResult {
    RouteResult route_result;
    int fragments_merged = 0;
    int portals_stitched = 0;
    int duplicate_vias_removed = 0;
    int dangling_stubs_removed = 0;
    int incomplete_portal_chains_dropped = 0;
    std::vector<std::string> warnings;
};

// Build the deterministic, thread-count-independent fixed spatial region tree over the board's
// on-board pads. Output is invariant to net/pad input ordering and thread count.
// Polls `stop` (when provided) during tree construction and returns an empty tree if cancelled.
RndRegionTree build_rnd_tree(const Board& board, const RndOptions& opt = {},
                             const std::function<bool()>& stop = {});

// Decompose `board` into leaf-region sub-problems and exact-clearance-verified seam portals.
// Returns `activated == false` with zero portals and zero split overhead when the board falls
// below the adaptive thresholds (`min_nets_for_rnd`, `min_spanning_conns`) or `stop` fires.
RndDecomposition decompose_board_rnd(const Board& board, const RouterOptions& router_opt,
                                     const RndOptions& rnd_opt = {}, const std::function<bool()>& stop = {});

// Independently verify every allocated portal in `decomp` against `StaticChecker` (pads,
// keepouts, cutouts, fixed copper, board edge) AND exact pairwise portal-to-portal clearance
// `w_a/2 + w_b/2 + max(clr_a, clr_b)` on every shared layer.
bool verify_rnd_portals(const Board& board, const RndDecomposition& decomp, const RouterOptions& router_opt,
                        std::vector<std::string>* errors = nullptr);

// Deterministically merge routed leaf fragments (and any fallback direct routes) back into unified
// NetRoute objects with zero duplicate vias, zero dangling stubs at incomplete portal chains,
// merged continuous polylines, and exact copper-connectivity counts.
RndStitchResult stitch_rnd_fragments(const Board& board, const RndDecomposition& decomp,
                                     const std::vector<RndFragmentRoute>& fragment_routes,
                                     const std::vector<RndDirectRoute>& direct_routes = {});

}  // namespace kr
