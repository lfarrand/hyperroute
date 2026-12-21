// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gpu_bga_escape.hpp"

namespace gpu2 {

struct Dispatches {
    std::size_t rows = 0;
    std::size_t chunks = 0;
};

void select_device(kr::BgaMacroReport& report);
void score(const kr::BgaCandidateBatch& batch, kr::BgaScoringWeights weights,
           std::vector<std::int64_t>& output, Dispatches& stats);
void score(const kr::LayerAssignBatch& batch, kr::LayerAssignWeights weights,
           std::vector<std::int64_t>& output, Dispatches& stats);

}  // namespace gpu2
