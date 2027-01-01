// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/hdi_via_structures.hpp"
#include "kr/pns_shove.hpp"

namespace kr {

// Use a signed step from the front to the back of the board. The second
// return is the reflection of the first return about the pair midpoint.
struct HdiViaTemplate {
    ViaStructureKind kind{};
    int diameter_nm{}, drill_nm{}, antipad_nm{};
    ViaOffset step{}, mate{}, first_return{};
};

struct HdiViaTemplates {
    HdiBuild build = HdiBuild::OnePlusN;
    int presses{}, max_stack{}, min_stagger_nm{}, width_nm{};
    bool ipc4761_vii = false;
    std::string reference;
    std::map<std::string, HdiViaTemplate> templates;

    std::string to_json() const;
    static HdiViaTemplates from_json(std::string_view text);
    static HdiViaTemplates from_board(const KiCadPcb& pcb);

    // Expand only adjacent laser steps. A mechanical core needs a separate process.
    std::vector<ViaStructure> resolve(int layers, const LayerSwitch& request) const;
    // Check the file coordinates on a copy. Throw if no complete structure fits.
    ViaStamp preview(const KiCadPcb& pcb, const PnsLayout& layout, const KiCadBoardRules& rules,
                     RouterOptions options, const LayerSwitch& request) const;
};
}  // namespace kr
