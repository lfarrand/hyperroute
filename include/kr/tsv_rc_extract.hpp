// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/package_codesign.hpp"

namespace kr::package {

// Explicit opt-in. The first conductor fills the centre, each subsequent shell
// touches its predecessor. All run the full length between equipotential ends.
struct TsvConductor {
    double outer_um = 0, sigma_s_m = 0;
};

enum class TsvEnds { unspecified, neglect_fringing };

struct TsvGeometry {
    double length_um = 0;
    std::vector<TsvConductor> conductors;
    double liner_inner_um = 0, liner_outer_um = 0, liner_er = 0;
    std::optional<double> substrate_sigma_s_m;
    bool grounded_substrate = false;
    TsvEnds ends = TsvEnds::unspecified;
    double radial_step_um = 0;  // Maximum coarse cell width. Must span liner with >= 4 cells.
};

struct TsvRc {
    std::string status = "unassessed", diagnostic;
    std::string depletion = "unassessed";  // No semiconductor space-charge model.
    double r_ohm = 0, c_f = 0;
    double r_refinement = 0, c_refinement = 0;  // Relative changes on halving step.
    int liner_cells = 0;  // Fine mesh.
};

TsvRc extract_tsv_rc(const TsvGeometry& geometry);
// Atomic on failure. Rejects existing R or C and preserves independent L and delay.
TsvRc attach_tsv_rc(Section& section, const TsvGeometry& geometry);

}  // namespace kr::package
