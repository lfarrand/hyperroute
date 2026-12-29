// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Items 257 and 258. Both searches route each assignment on the same unrouted board.

#include <cstddef>
#include <string_view>
#include <tuple>
#include <vector>

#include "kr/dru_rules.hpp"
#include "kr/router.hpp"
#include "kr/swap_contract.hpp"

namespace kr::pin_permutation {

struct Trial {
    std::vector<std::size_t> destinations;  // Source index -> destination index in contract order.
    int connections;
    int opens;
    int vias;
    long long track_um;
    long long expansions;
    bool stopped_early;
    int closed = 0;  // Sum of increases in routed connections per net since the default trial.
    int lost = 0;    // Sum of decreases. A gain on one net can hide a loss on another.

    // Use the same order as the bus lane study. Keep the first trial on an exact tie.
    auto score() const { return std::tuple{opens, vias, track_um}; }
};

using Order = std::vector<std::size_t>;

std::vector<SwapMove> moves(const SwapContractGroup& group, const Order& order);

struct RoutedTrial {
    Trial trial;
    Board board;
    RouteResult route;
};

// Shared by the exhaustive study and the bounded search. A positive limit is per route.
RoutedTrial route_trial(const KiCadPcb& pcb, const SwapContract& contract, const SwapContractGroup& group,
                        const KiCadDesignRules& rules, const DruEngineConfig& config, long long limit,
                        const Order& order, const RouteResult* baseline);

struct SearchOptions {
    long long max_expansions = 1'000'000;
    // Charge the whole board for each additional route, including unsuccessful attempts.
    int max_connections = 65'536;
    int threads = 1;  // Independent trials. Each expansion-limited route uses one thread.
};

struct Selection {
    Trial original;
    Order matching;
    Trial best;
    SwapRecord selected;
    int trials = 0;  // Excludes the declared assignment.
    int connections_tried = 0;
};

Selection select(const KiCadPcb& pcb, const SwapContract& contract, std::string_view group_name,
                 const KiCadDesignRules& rules = {}, const DruEngineConfig& config = {},
                 const SearchOptions& options = {});

}  // namespace kr::pin_permutation
