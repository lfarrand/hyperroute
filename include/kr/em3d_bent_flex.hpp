// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/em3d_contract.hpp"
#include "kr/em3d_flex_curved.hpp"

namespace kr {

struct Em3dFlexMaterial {
    int attribute; // 1 is air. Copper uses its net instead.
    double dk, df;
};

struct Em3dBentFlex {
    layered::Nm length_nm, width_nm, thickness_nm, air_below_nm;
    Vec2 origin_nm, axis;
    std::vector<FoldBend> folds; // From RigidFlexFoldEngine::bends(), in strip order.
    std::vector<curved::Ply> plies; // Local boxes. Net 1 is signal. Net 2 is return.
    std::vector<Em3dFlexMaterial> dielectrics;
    layered::Nm remove_voids_up_to_nm = 0;
};

}  // namespace kr
