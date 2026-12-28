// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <vector>

namespace kr {

// Plan item 211, part 2. Dimensions are cell counts, independent of the window origin.
struct ExplainWindow {
    int columns;
    int rows;
    int layers;
    bool operator==(const ExplainWindow&) const = default;
};

struct ExplainBatch {
    ExplainWindow window;
    std::vector<std::size_t> indices;
    bool operator==(const ExplainBatch&) const = default;
};

// Input order is net, then pad, then search. Each index refers back to that order.
// Batch order is lexicographic by dimensions. Within a batch, input order is stable.
std::vector<ExplainBatch> group_explain_windows(const std::vector<ExplainWindow>& windows);

}  // namespace kr
