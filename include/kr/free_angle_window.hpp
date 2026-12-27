// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Bounded-window path-existence measurement comparing on-grid 45-degree, off-grid 45-degree,
// and free-angle paths with exact clearance checks (plan item 240).
//
// This module is read-only analysis infrastructure: it does not modify router search code or
// default routing output. All work is reported in deterministic counted operations, never
// wall-clock seconds, and every accepted path is certified by verify_routes() with zero
// violations and checked with kr::exact integer predicates (plan item 239).

#include <cstdint>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"

namespace kr {

enum class WindowPathClass : std::uint8_t {
    GridPath,       // Legal path exists on the board's routing grid (45-deg + pad stubs).
    OffGrid45Only,  // No legal grid path; legal off-grid 45-deg path exists (plan item 227).
    FreeAngleOnly,  // No legal grid or off-grid 45-deg path; legal non-45-deg path exists.
    NoPath,         // No legal path found in the bounded window.
};

const char* window_path_label(WindowPathClass cls);

struct WindowTerminalPoint {
    int layer = 0;  // Copper layer index, or -1 for all usable layers.
    Vec2 pos;       // Position in DSN micrometres (y up).
};

struct WindowConnectionSpec {
    std::string id;
    int net = -1;                              // Index into Board::nets.
    std::vector<int> group_a_pads;             // Indices into Board::pads for side A.
    std::vector<int> group_b_pads;             // Indices into Board::pads for side B.
    std::vector<WindowTerminalPoint> group_a_copper;  // Extra same-net copper points on side A.
    std::vector<WindowTerminalPoint> group_b_copper;  // Extra same-net copper points on side B.
    Vec2 anchor_a;                             // Preferred side-A anchor (DSN um, y up).
    Vec2 anchor_b;                             // Preferred side-B anchor (DSN um, y up).
    bool has_anchors = false;
};

struct WindowSearchOptions {
    double grid_um = 100.0;
    Vec2 grid_phase{0.0, 0.0};
    double window_margin_min_um = 4000.0;
    double window_margin_max_um = 12000.0;
    double window_margin_frac = 0.25;
    double fine_step_um = 20.0;
    double local_radius_um = 2500.0;
    int max_grid_expansions = 120000;
    int max_offgrid45_expansions = 80000;
    int max_free_angle_expansions = 80000;
    int max_visibility_waypoints = 900;
    bool include_routed_copper = false;
    bool grid_only = false;  // Item 319: use the strict window and report terminal access.
};

struct WindowSearchOps {
    std::uint64_t grid_expansions = 0;
    std::uint64_t offgrid45_expansions = 0;
    std::uint64_t free_angle_expansions = 0;
    std::uint64_t clearance_checks = 0;
    std::uint64_t via_checks = 0;
    std::uint64_t exact_predicates = 0;
    std::uint64_t verify_calls = 0;
    std::uint64_t waypoints_built = 0;

    std::uint64_t total_operations() const {
        return grid_expansions + offgrid45_expansions + free_angle_expansions +
               clearance_checks + via_checks + exact_predicates + verify_calls;
    }
};

struct WindowSearchResult {
    std::string id;
    std::string net_name;
    WindowPathClass path_class = WindowPathClass::NoPath;
    bool verified = false;
    bool has_grid_path = false;
    bool has_offgrid45_path = false;
    bool has_free_angle_path = false;
    bool has_non_45_segment = false;
    int vias = 0;
    int segments = 0;
    double length_um = 0.0;
    Box window;
    WindowSearchOps ops;
    NetRoute route;
    std::string note;
    int terminals_a = 0;
    int terminals_b = 0;
};

// Analyze a batch of open connections on `board` under `router_opt` and `search_opt`.
// When `routed_session` is non-null and `search_opt.include_routed_copper` is true, all foreign
// nets' wires and vias from `*routed_session` act as obstacles under exact routed_clearance rules.
std::vector<WindowSearchResult> analyze_free_angle_windows(
    const Board& board,
    const RouterOptions& router_opt,
    const WindowSearchOptions& search_opt,
    const std::vector<WindowConnectionSpec>& connections,
    const SesData* routed_session = nullptr);

// Convenience overload for a single connection.
WindowSearchResult analyze_free_angle_window(
    const Board& board,
    const RouterOptions& router_opt,
    const WindowSearchOptions& search_opt,
    const WindowConnectionSpec& connection,
    const SesData* routed_session = nullptr);

// Serialize a WindowSearchResult to a single-line deterministic JSON object.
std::string window_search_result_to_json(const WindowSearchResult& result, bool grid_only = false);

}  // namespace kr
