// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <algorithm>
#include <array>
#include <span>

#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)
#include <Accelerate/Accelerate.h>
#endif

namespace kr::detail {

// Apply the star matrix (I - 11^T/n) to one pin coordinate vector.
// The placer sums the coordinates in pin order. Keep both scale steps separate.
inline void star_gradient(std::span<double> pins, double mean, double blend, double inv_span) {
#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)
    if (pins.size() >= 256) {
        const double shift = -mean;
        auto* p = pins.data();
        vDSP_vsaddD(p, 1, &shift, p, 1, pins.size());
        vDSP_vsmulD(p, 1, &blend, p, 1, pins.size());
        vDSP_vsmulD(p, 1, &inv_span, p, 1, pins.size());
        return;
    }
#endif
    for (double& pin : pins) pin = blend * (pin - mean) * inv_span;
}

// Prolongate the coarse correction. Use one-based indices for vDSP.
// Each fine row must have one parent. The caller handles fixed rows separately.
inline void prolongate(std::span<double> fine, std::span<const unsigned long> indices,
                       std::span<const double> error) {
#if defined(KR_APPLE_CPU_TRIAL) && defined(__APPLE__) && defined(__aarch64__)
    std::array<double, 256> tile;
    for (std::size_t i = 0; i < fine.size(); i += tile.size()) {
        const auto count = std::min(tile.size(), fine.size() - i);
        vDSP_vgathrD(error.data(), indices.data() + i, 1, tile.data(), 1, count);
        vDSP_vaddD(fine.data() + i, 1, tile.data(), 1, fine.data() + i, 1, count);
    }
#else
    for (std::size_t i = 0; i < fine.size(); ++i) fine[i] += error[indices[i] - 1];
#endif
}
}  // namespace kr::detail
