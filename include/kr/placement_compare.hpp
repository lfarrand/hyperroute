// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/placement_lower_bound.hpp"
#include "kr/place_route_loop.hpp"

namespace kr {

struct PlacementScores {
    PlacementBound fixed, any;
};

struct PlacementAB {
    PlacementComparison roles;
    PlacementScores reference, candidate;
    static constexpr PlacementNm weight_scale = 1000000;
};

// Score two native revisions with the reference weights. Only the command
// runs KiCad. This function checks the placement model and the certificates.
PlacementAB compare_placements(const KiCadPcb& reference, const KiCadPcb& candidate,
                               const KiCadDesignRules& rules, bool inferred = true,
                               std::optional<NetWeightTrial> trial = {}, int threads = 1);

}  // namespace kr
