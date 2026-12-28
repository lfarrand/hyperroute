// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/dru_rules.hpp"

namespace kr::detail {

struct PolicyContext;

// Use board coordinates for vias. The rule engine stores pad shapes in KiCad coordinates.
struct HoleLand {
    Vec2 center;
    double radius;
};

struct HoleSpacingScope {
    HoleLand a, b;
    int first = -1;  // A negative first layer means the full board.
    int last = -1;

    double minimum(const PolicyContext& policy, bool same_net, double floor, double margin,
                   const DruRuleEngine::AreaPadHole* pad = nullptr) const;
};

bool pad_land_overlaps(const DruRuleEngine::AreaPadHole& pad, const Shape& area);
DruRuleEngine::AreaPadHole make_pad_hole(const KiCadPad& pad, const KiCadSExpr* node, std::string label,
                                        int net, bool use_area, std::vector<std::string>& warnings);

}  // namespace kr::detail
