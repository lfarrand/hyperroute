// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/swap_change_record.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct WideBusOptions {
    std::size_t node_limit = 100000;
    unsigned threads = 1;
    bool euclidean = false;
};

struct WideBusScore {
    std::int64_t crossings = 0;
    std::int64_t length_um = 0;
    std::int64_t twice_error_um = 0;  // Keep half units in the mean strobe length.
    bool within_limits = true;

    std::int64_t cost() const { return 2000 * crossings + 2 * length_um + twice_error_um; }
    bool operator==(const WideBusScore&) const = default;
};

struct WideBusResult {
    WideBusScore before, after;
    std::size_t nodes = 0;
    bool limit_reached = false;
    SwapChangeRecord change;
    std::string board_text;
    // Use only with this exact change and its inverse in apply_swap_to_schematic().
    std::string schematic_contract_json;
};

// Read the version 1 contract and bind all terminals to the original board.
// Throw std::invalid_argument for an invalid contract or an unsafe assignment.
// A search without a feasible assignment throws. It emits no partial record.
WideBusResult optimize_wide_bus_swizzle(std::string_view board_text, std::string_view contract_json,
                                        WideBusOptions options = {});

// Check a proposed permutation, including all pins that stay in place.
WideBusResult verify_wide_bus_swizzle(std::string_view board_text, std::string_view contract_json,
                                      const std::vector<SwapMove>& moves, bool euclidean = false);

}  // namespace kr
