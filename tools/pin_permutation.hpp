// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 257. Measure each pin group separately on the same unrouted board.
// The native router counts connections. This study does not certify KiCad DRC.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "kr/dru_rules.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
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

struct Comparison {
    Trial original;
    Trial best;
};

inline std::vector<SwapMove> moves(const SwapContractGroup& group, const std::vector<std::size_t>& order) {
    std::vector<SwapMove> out;
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (i != order[i])
            out.push_back({{group.ref, group.units[i].name}, {group.ref, group.units[order[i]].name}});
    }
    return out;
}

// Each trial starts with the original file. Never carry copper or a swap into the next trial.
template <class Observe>
Comparison measure(const KiCadPcb& pcb, const SwapContract& contract, const SwapContractGroup& group,
                   const KiCadDesignRules& rules, const DruEngineConfig& config, long long limit,
                   Observe observe) {
    if (group.type != SwapUnitType::Pins || group.units.size() < 2 || group.units.size() > 8)
        throw std::invalid_argument(group.name + ": specify a group of two to eight single pins.");
    if (limit <= 0) throw std::invalid_argument("Specify a positive expansion limit.");
    if (!pcb.segments.empty() || !pcb.arcs.empty() || !pcb.vias.empty())
        throw std::invalid_argument("Use an unrouted board without tracks or vias.");

    RouterOptions options;
    options.threads = 1;
    options.max_expansions = limit;
    options.verify = true;
    const auto& floors = rules.board_rules;
    options.edge_clearance_um = floors.min_copper_edge_clearance_um.value_or(options.edge_clearance_um);
    options.hole_clearance_um = floors.min_hole_clearance_um.value_or(options.hole_clearance_um);
    options.hole_to_hole_um = floors.min_hole_to_hole_um.value_or(options.hole_to_hole_um);
    options.min_clearance_um = floors.min_clearance_um.value_or(options.min_clearance_um);

    Comparison result{};
    std::vector<std::size_t> order(group.units.size());
    std::iota(order.begin(), order.end(), 0);
    // The native board builder sorts nets by name. A swap preserves that order.
    std::vector<std::pair<int, int>> baseline;
    bool first = true;
    do {
        const auto applied = apply_verified_swap_to_pcb(pcb, contract, moves(group, order));
        if (!applied.record.accepted) {
            const auto& error = applied.record.refusals.at(0);
            throw std::invalid_argument(std::string(swap_refusal_code_name(error.code)) + " " +
                                        error.object + ": " + error.message);
        }
        if (!applied.referee_report.passed) throw std::runtime_error(applied.referee_report.to_json());
        const auto candidate = read_kicad_pcb(applied.swapped_pcb_text);
        const auto board = build_router_board_from_kicad_pcb(candidate, extract_placement_board(candidate), &rules);
        const auto engine = DruRuleEngine::compile(candidate, rules, config);
        if (!engine.ok()) throw std::invalid_argument(engine.errors().at(0));
        options.dru_engine = &engine;
        const auto route = route_board(board, options);
        const auto violations = verify_routes(board, route, options);
        if (!violations.empty()) throw std::runtime_error(violations.front().what);
        Trial trial{order, route.connections, route.connections - route.connections_routed,
                    route.audit.vias, std::llround(route.audit.track_mm * 1000.0),
                    route.expansions, route.stopped_early};
        if (route.nets.size() != board.nets.size() || (!first && route.nets.size() != baseline.size()))
            throw std::runtime_error(group.name + ": the route has an incorrect net count.");
        for (std::size_t i = 0; i < route.nets.size(); ++i) {
            const auto& net = route.nets[i];
            if (first) baseline.emplace_back(net.connections, net.connections_routed);
            if (net.connections != baseline[i].first)
                throw std::runtime_error(board.nets[i].name + ": the number of connections changed.");
            const int delta = net.connections_routed - baseline[i].second;
            trial.closed += std::max(0, delta);
            trial.lost += std::max(0, -delta);
        }
        if (first) {
            result = {trial, trial};
            first = false;
        } else if (trial.score() < result.best.score()) {
            result.best = trial;
        }
        observe(trial, board, route);
    } while (std::next_permutation(order.begin(), order.end()));
    return result;
}

}  // namespace kr::pin_permutation
