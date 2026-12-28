// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "kr/insulation.hpp"
#include "kr/scene_worker.hpp"

namespace kr::measure {

enum class Unit { Mm, Mil, Um };
enum class Side { Front, Back };

// Keep the selection in board coordinates. All input lengths are in micrometres.
// Use the board centre plane for Z. The front face has positive Z.
struct Point {
    Vec2 position;
    Side side = Side::Front;
};

struct Edge {
    Shape shape;  // Pad, track or outline. Use a capsule of radius zero for a line.
    Side side = Side::Front;
};

struct BoardFace {
    Shape region;
    Side side = Side::Front;
};

struct Triangle {
    Vec3 a, b, c;
};

struct ModelFace {
    std::optional<Triangle> triangle;  // Empty if the model is missing.
};

struct Pick {
    std::variant<Point, Edge, BoardFace, ModelFace> feature;
    Vec3 target_um{};  // The original board location. Do not update it when the camera moves.
};

// Supply the applicable limits for this pair after the insulation check selects the rule.
struct Limits {
    std::optional<double> clearance_mm;
    std::optional<double> creepage_mm;
    std::optional<double> min_slot_width_mm;
};

struct Reading {
    std::optional<double> value;
    std::optional<double> limit;
    InsulationResult result = InsulationResult::Unknown;
};

struct Geometry {
    Vec3 from_um, to_um;
    double dx, dy, dz;
    double point_distance;
    double minimum_gap;  // Use the full shapes for edges and the selected points for faces.
};

struct Result {
    std::string_view unit;
    std::optional<Geometry> geometry;
    Reading clearance;
    Reading creepage;
    // Both views draw these original Item 247 coordinates. Keep the layer at each turn.
    std::vector<InsulationPathPoint> surface_path;
    std::vector<std::string> unknown_reasons;
};

// Only the display values and limits use the selected unit. Compare the limits in mm.
Result between(const KiCadPcb& board, const Pick& from, const Pick& to,
               const Limits& limits = {}, Unit unit = Unit::Mm);

}  // namespace kr::measure
