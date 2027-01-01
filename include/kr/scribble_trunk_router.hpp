// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kr/router.hpp"

namespace kr {

// Board frame (Y up, um). Each selected connection has a fixed identity.
// For pad rows use the two pad centres. Escape fronts can instead end on
// existing copper. Layers are indices into Board::layers.
struct TrunkPin {
    int net;
    Vec2 source, sink;
    int source_layer = 0, sink_layer = 0;
};

struct TrunkRules {
    std::int64_t width_nm = 200000, spacing_nm = 200000, edge_nm = 500000;
    // Negative disables automatic layer changes. The net's via padstack
    // must span both layers. Explicit layer waypoints also use that stack.
    int bridge_layer = -1;
    bool fillets = false;
    unsigned threads = 1;
};

struct ScribbleStroke {
    std::vector<TrunkPin> pins;
    // Draw between the two rows or their escape fronts. An endpoint
    // on a row reserves space for gathering inside that terminal leg.
    std::vector<Vec2> guide;
    double simplify_um = 50;
    std::int64_t corridor_nm = 0;  // zero gives the bundle room to detour
    int layer = 0;
    TrunkRules rules;
};

// Set a common width and clearance for a single-layer stroke.
// Use the largest floor of the selected nets and the board margins.
void set_trunk_rules(ScribbleStroke& stroke, const Board& board, const RouterOptions& options);

struct TrunkCut {
    std::size_t trunk, segment, lanes;
    std::int64_t available_nm, required_nm, deficit_nm;
    // Maximum lane count at the tightest partition. The width deficit
    // above measures only the specified corridor.
    std::int64_t capacity = 0;
};

struct TrunkPreview {
    std::string error;
    std::vector<TrunkCut> cuts;
    std::vector<std::vector<int>> lane_order;  // negative to positive normal, by trunk
    std::size_t inversions = 0;
    std::vector<std::int64_t> length_nm;              // by board net, in-plane copper
    std::optional<std::int64_t> min_gap_nm;           // floor of the smallest physical edge gap
    std::optional<std::int64_t> min_lane_gap_nm;      // different routed nets
    std::optional<std::int64_t> min_obstacle_gap_nm;  // static copper, keepouts and edges
    RouteResult routes;                               // whole proposed revision, empty on rejection
    bool legal() const { return error.empty() && !routes.nets.empty(); }
};

struct SketchPlan;

// Owns its immutable input board and successive routed revisions. Rejected
// cursor samples and history operations invalidate any previous draft.
class ScribbleTrunkRouter {
public:
    explicit ScribbleTrunkRouter(Board board);
    TrunkPreview preview(const ScribbleStroke& stroke);
    TrunkPreview preview(const SketchPlan& plan);
    const Board& board() const { return board_; }
    const RouteResult& committed() const { return current_; }
    void cancel() { draft_.reset(); }
    bool commit();
    bool undo();
    bool redo();

private:
    Board board_;
    RouteResult current_;
    std::optional<RouteResult> draft_;
    std::vector<RouteResult> undo_, redo_;
};

}  // namespace kr
