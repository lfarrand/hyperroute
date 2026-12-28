// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

// Use the board coordinates of KiCad in micrometres. The region limits the footprint origin.
struct MovablePart {
    std::string reference;
    double max_displacement_um = 0;
    Box region_um;
    bool fixed = false;
};

struct AutoPartMoveOptions {
    std::vector<MovablePart> parts;
    double pitch_um = 10;
    std::set<std::string> rigid_track_uuids;
    std::set<std::string> protected_nets;
    const KiCadDesignRules* rules = nullptr;
};

struct PartMoveReport {
    std::string reference;
    Vec2 old_um{}, new_um{};
    double displacement_um = 0;
    std::vector<std::string> corrected;
    std::string refusal;
};

struct AutoPartMoveResult {
    std::string board;
    std::vector<PartMoveReport> reports;
};

// Try each listed part once, in list order. Commit the part and its track ends together.
// Keep the input bytes for each refusal. A smaller pitch gives more candidate positions.
AutoPartMoveResult auto_part_move(std::string_view input, const AutoPartMoveOptions& options);

}  // namespace kr
