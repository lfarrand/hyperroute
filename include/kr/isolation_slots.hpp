// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct FabCapabilityProfile;
struct KiCadDesignRules;

struct IsolationSlotLimits {
    double cutter_width_um;
    double copper_gap_um;
    double web_um;  // Minimum material between the slot and an edge or a hole.
    bool fills_current;
};

IsolationSlotLimits isolation_slot_limits(double radius_um, const FabCapabilityProfile& fab,
                                          const KiCadDesignRules* rules, bool fills_current);

// One alternative. The two points are the centers of the round ends in KiCad coordinates.
struct IsolationSlot {
    Vec2 start_um, end_um;
    double width_um;
    double creepage_before_mm, creepage_after_mm, gain_mm, creepage_margin_mm;
    double air_mm, air_margin_mm;
    double copper_gap_um, edge_gap_um;
    std::optional<double> hole_gap_um;
    std::vector<std::string> not_checked;
};

struct IsolationSlotReport {
    IsolationSlotLimits limits;
    std::vector<IsolationSlot> proposals;
    std::vector<std::string> rejections;
};

}  // namespace kr
