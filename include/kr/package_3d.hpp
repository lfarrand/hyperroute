// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/footprint_gen.hpp"

namespace kr {

struct Package3D {
    std::string step;
    std::string glb;
};

// Use the normalized dimensions and the pad order from generate_footprint().
// The origin is the center of the package at the top surface of the board.
Package3D generate_package_3d(const GeneratedFootprint& footprint);

}  // namespace kr
