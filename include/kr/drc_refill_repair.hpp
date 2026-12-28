// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <compare>
#include <functional>
#include <string>
#include <vector>

namespace kr::refill {

// All dimensions are in KiCad nanometres. A via joins two layer anchors.
struct Point {
    int x = 0, y = 0;
    auto operator<=>(const Point&) const = default;
};

struct Copper {
    std::string id, net, layer, end_layer;
    Point a, b;
    int width = 0, drill = 0;
    bool movable = false, generated = false;
    // Bit 0 identifies the start. Bit 1 identifies the end.
    int anchors = 0, pads = 0;
    std::string source{};  // A new stub uses the fields of this source object.
    bool operator==(const Copper&) const = default;
};

struct Hit {
    std::string id, net, layer;
    Point position;
};
using Finding = std::vector<Hit>;
using Tracks = std::vector<Copper>;

struct Limits {
    int rounds = 8, radius = 2000000, nets = 4, expansions = 128;
};

struct Check {
    std::string rejection;
    // Only a new KiCad finding on a trial can identify an extra blocker.
    std::vector<Finding> blockers;
};

struct Report {
    bool accepted = false;
    int expansions = 0;
    std::vector<std::string> reasons;
};

// The caller checks a private copy. An empty rejection means that all checks passed.
// Change the target only after the caller accepts the complete trial.
Report repair(Tracks& target, const std::vector<Finding>& findings, Limits limits,
              const std::function<Check(const Tracks&, int window)>& check);

}  // namespace kr::refill
