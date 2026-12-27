// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pdn_impedance.hpp"

namespace kr::detail {
struct PlaneContact {
    Vec2 position_um;
    double r_ohm, l_h;
};

// Use the same via and track paths as the lumped model.
std::vector<PlaneContact> pdn_plane_contacts(const KiCadPcb& pcb, const PdnRailImpedanceReport& rail,
                                             const std::vector<const KiCadPad*>& pads);
}  // namespace kr::detail
