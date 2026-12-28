// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kr/two_sided_groups.hpp"

namespace kr {

struct MirrorAxes {
    std::optional<double> x_um, y_um;  // Lines x = x_um and y = y_um.
    double tolerance_um = 0;
};

enum class MirrorApproval { Proposed, Approved, Declared };

struct MirroredGroup {
    MirrorAxes axes;
    // Give the first part, then its images in X, Y and both axes. Skip absent axes.
    std::vector<std::string> members;
    MirrorApproval approval = MirrorApproval::Proposed;
};

struct MirrorProposals {
    std::vector<MirroredGroup> groups;
    std::vector<std::string> ambiguous;  // References with more than one match.
};

struct MirrorMove {
    Vec2 delta_um{0, 0};  // Move the first part. Reflect the move for each other part.
    int quarter_turns = 0;
};

struct MirrorPinLimit {
    std::string id, ref, pin, target, target_pin;
    double max_distance_um;
};

struct MirrorRules {
    TwoSidedRules sides;
    std::vector<MirrorPinLimit> distances;
    PlacerOptions options;
};

enum class MirrorBlock {
    None, Invalid, Unapproved, Footprint, Side, PadRole, Orientation, Tolerance,
    Locked, Keepout, Height, PinDistance, Obstacle
};

struct MirrorReport {
    double max_error_um = 0;
    MirrorBlock block = MirrorBlock::None;
    std::string member, object;
    bool ok() const { return block == MirrorBlock::None; }
};

// Use the pad names as roles. Pad array order has no effect.
// Invalid axes or duplicate references give std::invalid_argument during detection.
MirrorProposals propose_mirrored_groups(const PlacerBoard& board, const MirrorAxes& axes);

// Check the geometry even before approval. This also checks a board after reload.
MirrorReport check_mirrored_group(const PlacerBoard& board, const MirroredGroup& group);

// Try the moves in order from the original poses. Apply the first legal move.
// If all moves fail, return the first blocker and the largest error. Change no pose.
MirrorReport legalize_mirrored_group(PlacerBoard& board, const MirroredGroup& group,
                                     const std::vector<MirrorMove>& moves,
                                     const MirrorRules& rules = {});

}  // namespace kr
