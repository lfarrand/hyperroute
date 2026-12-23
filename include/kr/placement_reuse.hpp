// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/placer.hpp"

namespace kr {

enum class ReuseVariant { Keep, Pull, Ignore };

struct LayoutMatch {
    std::string reference, target;
    int tier;
    std::string old_footprint, new_footprint;
};

struct LayoutReuseResult {
    ReuseVariant variant = ReuseVariant::Keep;
    std::vector<LayoutMatch> matches;
    std::vector<std::string> added, removed, ambiguous, changed_footprints, changed_nets;
    std::vector<std::string> anchors, kept, unplaced;
    bool fitted = false;
    int rotation_deg = 0;
    Vec2 translation_um;  // KiCad coordinates, positive Y down.
    std::string error;
    std::string pcb_text;  // Only a legal result contains a board.
    FloorplanRuleReport floorplan_rules;  // The rules of the user on pcb_text. Not part of ok().

    bool ok() const { return error.empty(); }
    std::string to_json() const;
};

// Only the revision command uses the reference. The target supplies all constraints.
LayoutReuseResult reuse_layout(const KiCadPcb& reference, const KiCadPcb& target,
                               ReuseVariant variant, const FloorplanSpec& floorplan = {},
                               const KiCadDesignRules* rules = nullptr);

}  // namespace kr
