// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pick_and_place_audit.hpp"

#include <map>

namespace kr::detail {

// Keep the displacement even when the position check accepts the printed
// precision. A nozzle near an edge can use up that fraction of a micrometre.
struct PositionSample {
    const AssemblyPart* part = nullptr;
    std::size_t row = 0;
    Vec2 displacement_um;
    bool negate_x = false;
};
using PositionSamples = std::map<std::string, PositionSample>;

PickAndPlaceReport check_positions(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                   const PickAndPlaceOptions& options, PositionSamples* samples);

}  // namespace kr::detail
