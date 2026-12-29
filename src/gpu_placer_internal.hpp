// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/gpu_placer.hpp"

#include <algorithm>

namespace kr::grid_placement {

// Use board-local coordinates in um. Each record has the layout of a shader vec4.
// Keep all indices below 2^24 so that a float can store each index exactly.
struct Record {
    float x, y, z, w;
};

struct Step {
    unsigned count, input, output;
    float gamma, density_weight, step, width, height;
};
static_assert(sizeof(Record) == 16 && sizeof(Step) == 32);

using Data = std::vector<Record>;

template<class Dispatch>
void iterate(Step& step, int iterations, Dispatch dispatch) {
    for (int i = 0; i < iterations; ++i) {
        step.step = std::min(step.width, step.height) / (16.f + 4.f * i);
        dispatch(step);
        std::swap(step.input, step.output);
    }
}

#ifdef KR_METAL_PLACER
void metal(Data& data, Step& step, const GpuPlacerOptions& options, GpuPlacerResult& result);
#endif

}  // namespace kr::grid_placement
