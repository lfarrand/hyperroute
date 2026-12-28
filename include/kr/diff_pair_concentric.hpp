// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <string>

#include "kr/diff_pair_router.hpp"

namespace kr {

struct ConcentricBendResult {
    std::size_t bends = 0;
    double signed_skew_um = 0;  // P minus N, including package lengths, on success.
    std::string refusal;
};

// Optional final step on the new edits from route_diff_pairs(), before native
// output. Use the original board and the same rules and options as the search.
// The radius is for the centerline, in um. On refusal, edits stay byte-identical.
// On success write pcb.write_with_edits(edits). The search metrics describe the
// original miters, so use inspect_diff_pair on the new board for final metrics.
ConcentricBendResult round_diff_pair_bends(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                          const KiCadDesignRules& rules, KiCadEditSet& edits,
                                          double center_radius_um, const DiffPairRouteOptions& options = {});

}  // namespace kr
