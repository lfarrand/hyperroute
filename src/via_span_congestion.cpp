// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/via_span_congestion.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace kr {

std::optional<float> via_span_cost(std::span<const ViaLayerCongestion> layers, LayerSpan barrel,
                                   int destination, float empty_cost, float pressure, ViaPricingMode mode,
                                   int landing_occupancy, bool hard) {
    if (layers.size() > std::numeric_limits<int>::max()) return std::nullopt;
    const int count = static_cast<int>(layers.size());
    if (barrel == LayerSpan{}) barrel = {0, count - 1};
    if (!barrel.valid(count) || barrel.from == barrel.to || !barrel.contains(destination) ||
        !std::isfinite(empty_cost) || empty_cost <= 0 || !std::isfinite(pressure) || pressure < 0 ||
        landing_occupancy < 0)
        return std::nullopt;

    int peak = landing_occupancy;
    std::int64_t sum = 0;
    double history = 0;
    for (int l = barrel.from; l <= barrel.to; ++l) {
        const auto& sample = layers[l];
        if (sample.excluded || sample.occupancy < 0 || !std::isfinite(sample.history) || sample.history < 0)
            return std::nullopt;
        peak = std::max(peak, sample.occupancy);
        sum += sample.occupancy;
        history += sample.history;
    }
    if (hard && peak > 0) return std::nullopt;

    // Keep the float operation order of GridRouter::node_cost. The sum is
    // an independent term and does not multiply the destination history.
    const float h = mode == ViaPricingMode::MeanSpanHistory
                        ? static_cast<float>(history / (barrel.layer_step() + 1))
                        : layers[destination].history;
    const float baseline = (1.0f + h) * (1.0f + pressure * static_cast<float>(peak));
    const float extra = mode == ViaPricingMode::SumSpanOccupancy ? pressure * static_cast<float>(sum) : 0.0f;
    const float cost = empty_cost * (baseline + extra);
    if (!std::isfinite(cost)) return std::nullopt;
    return cost;
}

}  // namespace kr
