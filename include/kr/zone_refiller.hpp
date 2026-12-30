// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::zone {

// Native board frame, y down. Rings close implicitly. Use one zone per layer.
// Supply resolved rule floors and world-space dimensions (swap axes at 90 degrees).
using Nm = std::int64_t;

struct Point {
    Nm x = 0, y = 0;
    auto operator<=>(const Point&) const = default;
};

using Ring = std::vector<Point>;

enum class Shape { Rect, Circle, Oval, RoundRect };
enum class Connection { Thermal, Solid, Isolated };
enum class IslandPolicy { RemoveAll, RemoveBelowArea, KeepAll };

struct Pad {
    std::string id, net, layer;
    Point at;
    Nm width_nm = 0, height_nm = 0;
    Shape shape = Shape::Rect;
    Nm radius_nm = 0, clearance_nm = 0;
    Connection connection = Connection::Thermal;
    int spokes = 4;
    bool diagonal = false;
    Nm thermal_gap_nm = 0, spoke_width_nm = 0; // zero inherits the zone setting
};

// Track, via or drill. Coincident ends make a disk. Supply drills separately
// from lands. Empty net is non-plated, "*" spans every layer.
struct Stroke {
    std::string net, layer;
    Point a, b;
    Nm diameter_nm = 0, clearance_nm = 0;
    bool drill = false;
};

struct Cutout {
    std::string layer;
    Ring outline;
};

struct Zone {
    std::string id, net, layer;
    Ring outline;
    std::vector<Ring> cutouts;
    int priority = 0;
    Nm clearance_nm = 200000, min_thickness_nm = 200000;
    Nm thermal_gap_nm = 250000, spoke_width_nm = 300000;
    int min_spokes = 2;
    IslandPolicy islands = IslandPolicy::RemoveAll;
    std::uint64_t min_area_nm2 = 0;
};

struct Board {
    Ring edge;
    Nm edge_clearance_nm = 0;
    std::vector<Cutout> keepouts;
    std::vector<Stroke> strokes;
    std::vector<Pad> pads;
    std::vector<Zone> zones;
};

struct Island {
    // Disjoint interiors. Trapezoids meet at common x cuts. Holes have no tiles.
    std::vector<Ring> tiles;
    std::uint64_t twice_area_nm2 = 0;
    bool anchored = false;
    bool operator==(const Island&) const = default;
};

struct Contact {
    std::string pad;
    bool connected = false, starved_thermal = false;
    int resolved_spokes = 0;
    std::vector<Ring> lanes;
    bool operator==(const Contact&) const = default;
};

struct Fill {
    std::string zone;
    std::vector<Island> islands;
    std::vector<Contact> contacts;
    bool operator==(const Fill&) const = default;
};

struct Reservation {
    std::string zone, pad;
    bool needs_solid = false;
    std::vector<Ring> lanes;
};

// Throws invalid_argument on invalid dimensions, ids or unsupported spoke counts.
// Result order follows board.zones regardless of the number of worker threads.
std::vector<Fill> refill_zones(const Board& board, unsigned threads = 1);
std::vector<Reservation> compute_thermal_spoke_corridors(const Board& board, int min_resolved_spokes = 2);

} // namespace kr::zone
