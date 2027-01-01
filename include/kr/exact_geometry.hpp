// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Exact tests for free-angle paths (plan item 239). The coordinates are integers in one unit, for
// example nanometres. Each test is correct for every std::int64_t coordinate: it has no tolerance,
// no rounding and no overflow. kr/geometry.hpp works in floating point and has tolerances instead.

#include <compare>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::exact {

struct Point {
    std::int64_t x = 0, y = 0;
    friend auto operator<=>(const Point&, const Point&) = default;
};

// The side of the line from a to b that holds p: 1 is left, -1 is right and 0 is on the line.
// The y axis points up. If a equals b, the result is 0.
int orientation(Point a, Point b, Point p);

// For a counterclockwise triangle, return positive inside and zero on the circle.
int incircle(Point a, Point b, Point c, Point p);

enum class Crossing : std::uint8_t {
    Apart,    // no common point
    Touch,    // one common point, which is an end of at least one segment
    Cross,    // one common point, inside both segments
    Overlap,  // a common part with a length
};

// Compare the closed segments ab and cd. A segment can be a point. The result is the same for all
// eight orders of the segments and their ends.
Crossing crossing(Point a, Point b, Point c, Point d);

enum class Contact : std::uint8_t {
    Apart,    // the distance is more than the radius
    Tangent,  // the distance is equal to the radius
    Inside,   // the distance is less than the radius
};

// Compare the distance from the closed segment ab to `centre` with `radius`. For a clearance check,
// the radius is the half-width of the track plus the clearance plus the radius of the other copper.
// Throws std::invalid_argument for a negative radius.
Contact contact(Point a, Point b, Point centre, std::int64_t radius);

struct Candidate {
    std::string net;
    std::vector<Point> path;
    friend bool operator==(const Candidate&, const Candidate&) = default;
};

// Sort by path length, then by the bytes of the net name, then by the points of the path.
// The length is an integer: the length of each segment is rounded down before the sum. Only equal
// candidates compare equal, thus the initial order cannot change the result.
void order_candidates(std::vector<Candidate>& candidates);

}  // namespace kr::exact
