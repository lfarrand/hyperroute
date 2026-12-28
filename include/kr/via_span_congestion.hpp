// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/via_spans.hpp"

#include <optional>
#include <span>

namespace kr {

enum class ViaPricingMode { DestinationOnly, MeanSpanHistory, SumSpanOccupancy };

// One sample per board layer at a single site, in Board::layers order. The
// caller supplies the result of the same clearance and exclusion checks for
// each mode. Occupancy excludes the net itself and includes the via disk.
struct ViaLayerCongestion {
    float history = 0;
    int occupancy = 0;
    bool excluded = false;
};

// Item 549 experiment. Use the physical barrel, not the pair of search nodes.
// {} denotes a through via. empty_cost includes any drill-pair multiplier.
// Nonnegative history and pressure keep empty_cost a lower bound. A rejected
// site has no cost. In hard mode even one occupied layer rejects the via.
[[nodiscard]] std::optional<float> via_span_cost(
    std::span<const ViaLayerCongestion> layers, LayerSpan barrel, int destination,
    float empty_cost, float pressure, ViaPricingMode mode = ViaPricingMode::DestinationOnly,
    int landing_occupancy = 0, bool hard = false);

}  // namespace kr
