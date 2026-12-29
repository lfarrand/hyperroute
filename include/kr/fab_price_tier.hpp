// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

namespace kr {

// Each limit is one boundary of a published service class, not a DRC rule.
// The date is the date the source was read. A value at the limit is allowed.
struct FabTierLimit {
    std::string name;
    double value;
    std::string unit;
    bool minimum;
    std::string source;
    std::string date;
};

struct FabTierSubject {
    std::string type, id, net, layer;
    std::optional<Vec2> position_um;
};

struct FabTierFeature {
    FabTierSubject subject;
    double measured;
    std::optional<FabTierSubject> other;  // second trace of a gap
};

struct FabTierCrossing {
    FabTierLimit limit;
    std::vector<FabTierFeature> features;
    std::size_t count = 0;
    // A trace gap is one feature. This counts gaps to clear, not a minimum
    // set of edits to the traces. A board-wide setting is one feature.
    std::size_t features_to_change_count = 0;
};

struct FabPriceTierReport {
    std::string profile;
    std::vector<FabTierCrossing> crossings;
    std::vector<std::string> unchecked;
    std::string version, conditions;
    std::vector<FabTierLimit> limits;  // published boundaries, even on boards with no crossings
};

// precision_standard (standard to advanced) or eurocircuits_pool (pooled to
// non-pooled). Throws invalid_argument for a missing or unknown profile.
// Uses nominal KiCad drills and stackup thicknesses. A crossing says nothing
// about whether the higher class can manufacture the board.
FabPriceTierReport audit_fab_price_tier(const KiCadPcb& board, std::string_view profile);
std::string fab_price_tier_json(const FabPriceTierReport& report);
std::string fab_price_tier_text(const FabPriceTierReport& report);

}  // namespace kr
