// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/exact_geometry.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace kr {
struct Board;
struct RouteResult;
struct RouterOptions;
}

namespace kr::cuts {
using exact::Point;
using Nm = std::int64_t;
using Mask = std::uint64_t;
using Index = std::size_t;

enum class Kind { Pad, Via, Hole, UnsupportedShape };
struct Feature {
    Point p;
    Nm radius;
    int net; // positive copper net, zero for unconnected obstacles
    Mask layers;
    Kind kind = Kind::Pad;
    bool fixed = true;
    // Optional cyclic convex cell of pad indices. Empty requests inference
    // from a single convex pad ring. The probe holds other copper fixed.
    std::vector<Index> cell{};
    bool operator==(const Feature&) const = default;
};
struct Wire {
    std::vector<Point> path;
    Nm width;
    int net;
    Mask layer; // one bit
    bool fixed = false;
    bool operator==(const Wire&) const = default;
};
struct Layout {
    std::vector<Feature> features;
    std::vector<Wire> wires;
    std::vector<Point> outline; // simple ring, implicit close. Empty for a local cut audit.
    Mask layers = 1;
    Nm clearance = 0, edge_clearance = 0, min_width = 1;
    std::map<std::pair<int, int>, Nm> overrides; // ordered net pair, tightening only
    std::vector<Nm> net_clearance{};
    Nm gap(int a, int b) const;
    // Supply the ordered (net, width) runs between the two obstacle surfaces.
    Nm packed_width(int left, int right, const std::vector<std::pair<int, Nm>>& runs,
                    Nm left_floor = 0, Nm right_floor = 0) const;
    bool operator==(const Layout&) const = default;
};
struct Partition {
    Point a, b; // infinite supporting line
    std::string name;
};
struct Options {
    Nm max_gap_nm = 2'000'000;
    Index probe_boxes = 4096;
    std::vector<Partition> partitions{};
    bool sample_board = true;
};
enum class Status { Ok, UnsupportedShape, InvalidInput };
struct Pinch {
    Index a, b;
    Mask layer;
    std::vector<int> nets;
    Nm shortfall_nm; // ceiling of the exact deficit
    bool immutable = false; // Both ends and every crossing are fixed.
};
enum class Room { Feasible, NoRoomVia, Unknown };
struct Probe {
    Index via;
    Room room;
    Point witness;
};
enum class Bound { ExactIntervals, Advisory };
struct Bottleneck {
    Partition cut;
    Bound bound;
    std::vector<int> obligated;
    std::map<Mask, Nm> capacity;
    Nm slack;
    // Free intervals along the cut. Diagonal coordinates use units of 1/sqrt(2) nm.
    std::map<Mask, std::vector<std::pair<Nm, Nm>>> intervals{};
};
struct Audit {
    Status status = Status::Ok;
    std::vector<Pinch> overfull;
    std::vector<Probe> probes;
    std::optional<Bottleneck> tightest;
};

// Coordinates in [-1 m, 1 m]. Round features and capsule chains only.
// A negative slack is a certificate only for ExactIntervals. The packing
// model ignores movable copper and permits each layer its minimum pitch.
Audit audit_cuts(const Layout&, const Options& = {});
Probe via_room(const Layout&, Index via, Index budget = 4096);

// Audit the copper that remains after routing. An empty result selects the input copper.
std::string audit_json(const Board&, const RouteResult&, const RouterOptions&, const Options& = {});

namespace detail {
// Only complete planar checks supply a count. The board sample cannot veto a trial.
struct BoardCheck {
    Index overfull;
    std::set<int> fixed_candidates; // Zero-based board nets. Confirm each conflict with the verifier.
};
std::optional<BoardCheck> board_precheck(const Board&, const RouteResult&, const RouterOptions&,
                                         const Options&, const std::vector<bool>& fixed, Index budget,
                                         const std::function<bool()>& stopped);
Status validate(const Layout&);
bool inside(const std::vector<Point>& ring, Point p);
// Strictly less than twice the required distance, including odd track widths.
bool too_close(Point a, Point b, Point c, Point d, Nm twice_distance);
// Label every connected copper component, features before wires.
std::vector<Index> components(const Layout&);
} // namespace detail
} // namespace kr::cuts
