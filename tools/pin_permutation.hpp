// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 257. Measure each pin group separately on the same unrouted board.
// The native router counts connections. This study does not certify KiCad DRC.

#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <utility>

#include "kr/pin_assignment.hpp"

namespace kr::pin_permutation {

struct Comparison {
    Trial original;
    Trial best;
};

// Each trial starts with the original file. Never carry copper or a swap into the next trial.
template <class Observe>
Comparison measure(const KiCadPcb& pcb, const SwapContract& contract, const SwapContractGroup& group,
                   const KiCadDesignRules& rules, const DruEngineConfig& config, long long limit,
                   Observe observe) {
    if (group.type != SwapUnitType::Pins || group.units.size() < 2 || group.units.size() > 8)
        throw std::invalid_argument(group.name + ": specify a group of two to eight single pins.");
    Order order(group.units.size());
    std::iota(order.begin(), order.end(), 0);
    auto first = route_trial(pcb, contract, group, rules, config, limit, order, nullptr);
    Comparison result{first.trial, first.trial};
    observe(first.trial, first.board, first.route);
    while (std::next_permutation(order.begin(), order.end())) {
        const auto row = route_trial(pcb, contract, group, rules, config, limit, order, &first.route);
        if (row.trial.score() < result.best.score()) result.best = row.trial;
        observe(row.trial, row.board, row.route);
    }
    return result;
}

}  // namespace kr::pin_permutation
