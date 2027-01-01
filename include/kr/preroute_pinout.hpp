// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/cut_capacity.hpp"
#include "kr/router.hpp"

namespace kr::preroute {
using cuts::Index;
using cuts::Point;

struct PinDemand {
    int net;
    std::vector<std::string> left, right; // Relative to the directed cut.
};
struct Xray {
    cuts::Audit audit;
    std::vector<std::pair<std::string, std::string>> pinch_pins; // In audit.overfull order.
    std::vector<PinDemand> demand;                               // One entry per obligated net on the tightest cut.
    // Layer bit, then interval endpoint in the units of the cut.
    std::map<cuts::Mask, std::map<cuts::Nm, std::vector<std::string>>> edge_pins;
    cuts::Nm missing_tracks = 0;
};
// Supply one unique name per feature. The audit retains the intervals and the bound type.
Xray xray(const cuts::Layout&, const std::vector<std::string>& names, const cuts::Options& = {});

struct Pose {
    int degrees = 0;
    bool flip = false; // Reflect x about the centroid before the counterclockwise turn.
    auto operator<=>(const Pose&) const = default;
};
struct Part {
    Point centroid;
    std::vector<Index> pins;
    std::vector<Pose> allowed;
};
struct Ranking {
    Index crossings;
    std::vector<Pose> poses; // In part order.
    auto operator<=>(const Ranking&) const = default;
};
// Pin positions and centroids are in nm. Count strict crossings of different nets.
std::vector<Ranking> rank_poses(const cuts::Layout&, const std::vector<std::pair<Index, Index>>& ratsnest,
                                std::vector<Part> parts);

enum class Scope { EmptyStrip, Board };
struct Strip {
    std::vector<Index> decreasing;
    std::vector<std::vector<Index>> chains;
    Index strip_layers() const { return chains.size(); }
};
// Read both rows in the same direction. Entry i gives the opposite pin for pin i.
// Both witnesses list indices in the first row. No swaps, vias, obstacles or end exits.
std::optional<Strip> certify(Scope, const std::vector<Index>& opposite);

using Pinout = std::vector<int>; // Net per board pad. Preserve the count for each net.
struct LockGroup {
    std::vector<Index> wires, vias; // Indices in the source board.
};
struct Budget {
    Index trials = 256;               // One pinout and one subset per trial.
    long long expansions = 1'000'000; // Per trial.
    int workers = 1;
};
struct Witness {
    Board board;
    RouteResult route;
};
// Give all expected retained indices in source order, including permanent locks.
// Check the fixed records and session edits against the same board stackup.
bool locks_intact(const Board& source, const LockGroup& expected, const Witness&);

enum class State { Unknown, Verified, Conflict };
struct Survival {
    State state = State::Unknown;
    Index trials = 0;
    std::vector<Index> accepted;    // Group indices in priority order.
    std::vector<Witness> witnesses; // One per approved pinout, only for Verified.
};

// Keep permanent locks. Route all other unlocked copper again on each private copy.
// A proven conflict excludes a subset. Stop on an inconclusive search.
Survival replay(const Board&, const std::vector<Pinout>&, const std::vector<LockGroup>&, Budget = {});
} // namespace kr::preroute
