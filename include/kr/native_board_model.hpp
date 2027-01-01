// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/board_input.hpp"
#include "kr/dru_rules.hpp"
#include "kr/router.hpp"

namespace kr {

// A teardrop is local pad or via copper. It does not assign a plane to the net.
bool native_zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& zone);

// Keep this model alive while the router uses the rule engine in options().
struct NativeBoardModel {
    Board board;
    KiCadPcb pcb;
    KiCadDesignRules rules;
    std::optional<DruRuleEngine> engine;

    RouterOptions options() const &;
    RouterOptions options() const && = delete;
};

NativeBoardModel make_native_board_for_routing(BoardInput input, KiCadDesignRules rules = {},
                                               std::string dru_text = {});
// Read the project mask rules from the same revision as the board.
NativeBoardModel native_board_snapshot(std::string_view pcb, const std::string& project, const std::string& dru);
NativeBoardModel load_native_board_for_routing(const std::string& pcb_path);

}  // namespace kr
