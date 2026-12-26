// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/copper_density.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::detail {

struct LayerRings {
    std::vector<Shape> drills, kept;
    std::vector<std::pair<std::size_t, Shape>> removed;
    std::string issue;
};

LayerRings density_rings(const KiCadPcb& pcb, const std::vector<std::string>& layers,
                         const std::string& layer, const std::string& contact_issue,
                         std::vector<DensityRing>& report);

}  // namespace kr::detail
