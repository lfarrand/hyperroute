// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::dfa {

// One board face per call. Use board coordinates in um, with Y up.
// Give each land and each actual paste window a unique ID on this face.
enum class Face { Front, Back };
enum class Wall { Straight, Other };

template<class T>
struct Sourced {
    T value{};
    std::string source;
    std::string date;  // YYYY-MM-DD
};

using Limit = std::optional<Sourced<double>>;

struct Stencil {
    Limit thickness_um;
    std::optional<Sourced<Wall>> wall;
};

struct Process {
    Limit mask_reg_tol_um;  // Independent edge tolerance for webs, relative to copper for exposure.
    Limit min_web_um;
    Limit min_area_ratio;
    Limit min_aspect_ratio;
    Limit max_paste_fraction;  // Total open area / land area.
    std::map<std::string, Stencil> stencil;  // By window ID. No fallback thickness.
    Limit max_perimeter_delta_um;
    std::optional<Sourced<Face>> wave_side;
    Limit wave_direction_deg;  // Downstream, counterclockwise from +X.
    Limit shadow_angle_deg;    // Elevation above the board, in (0, 90).
};

struct Land {
    std::string component;
    Shape copper;  // Simple polygon. Supply the actual outline, including chamfers.
    std::optional<Shape> mask;  // Opening polygon. Absence means unknown.
    std::map<std::string, Shape> windows;  // Disjoint solids, one per aperture.
};

struct Terminal {
    std::string land;
    // Same-net copper on this face, excluding the land itself. Use actual filled shapes.
    std::vector<Shape> traces, planes, spokes;
    std::vector<Vec2> via_centres;
};

struct Passive {
    std::string package;  // Imperial 0201, 0402 or 0603.
    std::array<Terminal, 2> terminals;
};

struct Body {
    Shape outline;
    double height_um = 0;
};

struct Artwork {
    Face face = Face::Front;
    std::map<std::string, Land> lands;
    std::map<std::string, Shape> other_copper;  // Copper that must stay under mask.
    std::map<std::string, Passive> passives;    // By component, fitted parts only.
    std::map<std::string, Body> bodies;         // On this face, by component.
    std::vector<std::array<Vec2, 2>> steps;     // Actual stencil step edges.
};

struct Row {
    std::string check, subject, related;
    std::map<std::string, double> measurements;
    std::vector<std::string> warnings;
    std::string unassessed;  // Reason, empty if complete. Known warnings still apply.
};

struct Report {
    Face face = Face::Front;
    Process process;
    std::vector<Row> rows;
};

// Read-only risk screen. Invalid geometry and undated or invalid process data
// throw std::invalid_argument. Omit unknown process values to get partial results.
Report audit_solder(const Artwork& artwork, const Process& process);
std::string solder_json(const Report& report);
std::string solder_html(const Report& report);

}  // namespace kr::dfa
