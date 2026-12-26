// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal surface-distance solver for insulation creepage checks (plan item 247).

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/insulation.hpp"

namespace kr {
struct KiCadPcb;
}

namespace kr::detail {

struct SurfaceCopper {
    Shape shape;
    Box box;
    double grow = 0.0;
    bool front = false;
    bool back = false;
    std::vector<std::string> inner_layers;
    std::string label;
    bool hardware = false;

    bool on_layer(std::string_view layer) const {
        if (layer == "F.Cu") return front;
        if (layer == "B.Cu") return back;
        return std::find(inner_layers.begin(), inner_layers.end(), layer) != inner_layers.end();
    }
};

// One potential per domain, other net or object without a net.
struct CopperGroup {
    std::string name;
    std::vector<SurfaceCopper> items;
    Box box;
    std::vector<std::string> unmeasured;
};

struct SurfaceGap {
    double um = 0.0;  // +inf when none
    const SurfaceCopper* a = nullptr;
    const SurfaceCopper* b = nullptr;
    Vec2 point_a{};
    Vec2 point_b{};
    std::string layer;  // "F.Cu" or "B.Cu"
};

// Exact closest pair of points between two copper shapes (accounting for grow).
// Returns distance in um (clamped to >= 0).
double closest_points_shape_shape(const Shape& a, double grow_a,
                                  const Shape& b, double grow_b,
                                  Vec2& out_a, Vec2& out_b);

// Shortest straight-line air distance on one outer face (F.Cu or B.Cu), with witness endpoints.
SurfaceGap shortest_outer_air_gap(const std::vector<SurfaceCopper>& group_a,
                                  const std::vector<SurfaceCopper>& group_b);

struct BoardSurfaceModel {
    bool valid = false;
    std::vector<std::string> uncovered;
    std::optional<double> board_thickness_um;
    bool has_openings = false;

    struct ArcPiece {
        Vec2 center{};
        double radius = 0.0;
        double start_angle = 0.0;  // radians
        double sweep = 0.0;        // signed radians (positive = CCW in standard coords)
        bool full_circle = false;
        bool concave = false;      // curves into board material (impassable barrier arc)
    };

    struct Opening {
        enum class Kind { Circle, Capsule, Polygon };
        Kind kind = Kind::Polygon;
        Vec2 a{}, b{};
        double r = 0.0;
        std::vector<Vec2> poly;  // Closed simple polygon (no duplicate closing point)
        std::vector<ArcPiece> arcs;
        double min_width_um = 0.0;
        double max_width_um = 0.0;
        Box bbox;
        std::string label;
    };

    std::vector<Vec2> outer_poly;
    std::vector<ArcPiece> outer_arcs;
    Box outer_bbox;
    bool outer_is_convex = false;
    std::vector<Opening> openings;
};

BoardSurfaceModel build_board_surface_model(const KiCadPcb& pcb);
inline constexpr double kArcSampleSagittaUm = 0.05;
Shape opening_to_shape(const BoardSurfaceModel::Opening& op);

struct SurfacePathResult {
    bool covered = false;
    // Exact distance when covered; when needs_slot_width is true, distance_um holds
    // the upper bound (all openings credited) and bridged_distance_um holds the lower bound
    // (no opening credit on same-face), so callers can still prove a pass or a fail.
    std::optional<double> distance_um;
    std::optional<double> bridged_distance_um;
    std::vector<std::string> between;
    std::vector<InsulationPathPoint> path;
    std::vector<std::string> uncovered;
    bool needs_slot_width = false;
};

// Shortest surface path between outer-face copper of group_a and group_b.
SurfacePathResult shortest_surface_path(const BoardSurfaceModel& model,
                                        const std::vector<SurfaceCopper>& group_a,
                                        const std::vector<SurfaceCopper>& group_b,
                                        std::optional<double> min_slot_width_um);

void propose_isolation_slots(InsulationPairResult& row, const IsolationSlotLimits& limits,
                             const KiCadPcb& pcb, const BoardSurfaceModel& model,
                             const std::vector<CopperGroup>& groups, std::size_t a, std::size_t b,
                             std::optional<double> min_slot_um, double indirect_um, double inner_um);

}  // namespace kr::detail
