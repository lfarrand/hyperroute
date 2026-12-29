// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pin_assignment.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <future>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "kr/cross_format.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"

namespace kr::pin_permutation {

std::vector<SwapMove> moves(const SwapContractGroup& group, const Order& order) {
    if (order.size() != group.units.size()) throw std::invalid_argument("Incorrect pin count.");
    std::vector<SwapMove> out;
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (i != order[i])
            out.push_back({{group.ref, group.units[i].name}, {group.ref, group.units.at(order[i]).name}});
    }
    return out;
}

RoutedTrial route_trial(const KiCadPcb& pcb, const SwapContract& contract, const SwapContractGroup& group,
                        const KiCadDesignRules& rules, const DruEngineConfig& config, long long limit,
                        const Order& order, const RouteResult* baseline) {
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

    const auto applied = apply_verified_swap_to_pcb(pcb, contract, moves(group, order));
    if (!applied.record.accepted) {
        const auto& error = applied.record.refusals.at(0);
        throw std::invalid_argument(std::string(swap_refusal_code_name(error.code)) + " " +
                                    error.object + ": " + error.message);
    }
    if (!applied.referee_report.passed) throw std::runtime_error(applied.referee_report.to_json());
    const auto candidate = read_kicad_pcb(applied.swapped_pcb_text);
    auto board = build_router_board_from_kicad_pcb(candidate, extract_placement_board(candidate), &rules);
    const auto engine = DruRuleEngine::compile(candidate, rules, config);
    if (!engine.ok()) throw std::invalid_argument(engine.errors().at(0));
    options.dru_engine = &engine;
    auto route = route_board(board, options);
    const auto violations = verify_routes(board, route, options);
    if (!violations.empty()) throw std::runtime_error(violations.front().what);
    Trial trial{order, route.connections, route.connections - route.connections_routed,
                route.audit.vias, std::llround(route.audit.track_mm * 1000.0),
                route.expansions, route.stopped_early};
    if (route.nets.size() != board.nets.size() || (baseline && route.nets.size() != baseline->nets.size()))
        throw std::runtime_error(group.name + ": the route has an incorrect net count.");
    // Native board construction sorts nets by name, independently of pad assignments.
    if (baseline) {
        for (std::size_t i = 0; i < route.nets.size(); ++i) {
            const auto& net = route.nets[i];
            const auto& before = baseline->nets[i];
            if (net.connections != before.connections)
                throw std::runtime_error(board.nets[i].name + ": the number of connections changed.");
            const int delta = net.connections_routed - before.connections_routed;
            trial.closed += std::max(0, delta);
            trial.lost += std::max(0, -delta);
        }
    }
    return {std::move(trial), std::move(board), std::move(route)};
}

namespace {

// Board pad indices depend only on placement, not on which nets the pads carry.
Order group_pads(const Board& board, const SwapContractGroup& group) {
    Order pins;
    for (const auto& unit : group.units) {
        const auto matches = [&](const Pad& pad) { return pad.ref == group.ref && pad.pin == unit.name; };
        const auto it = std::find_if(board.pads.begin(), board.pads.end(), matches);
        if (it == board.pads.end() || std::any_of(it + 1, board.pads.end(), matches))
            throw std::invalid_argument(group.name + ": each pin must identify one copper pad.");
        pins.push_back(static_cast<std::size_t>(it - board.pads.begin()));
    }
    return pins;
}

// Row i carries its declared net to column j. Distance to the nearest fixed
// terminal is a lower bound on a rectilinear connection to that terminal.
// With no fixed terminal there is no preference. The solver visits rows in
// contract order and takes the lowest column on equal slack.
Order match(const Board& board, const Order& pins) {
    const std::set<std::size_t> movable(pins.begin(), pins.end());
    std::vector cost(pins.size(), std::vector<std::int64_t>(pins.size()));
    for (std::size_t i = 0; i < pins.size(); ++i) {
        const int net = board.pads[pins[i]].net;
        if (net < 0) continue;
        bool first = true;
        for (int fixed : board.nets[net].pads) {
            if (movable.contains(static_cast<std::size_t>(fixed))) continue;
            const auto target = board.pads[fixed].pos;
            for (std::size_t j = 0; j < pins.size(); ++j) {
                const auto pos = board.pads[pins[j]].pos;
                const auto distance = quantize_cost_um(std::abs(pos.x - target.x) + std::abs(pos.y - target.y));
                if (first || distance < cost[i][j]) cost[i][j] = distance;
            }
            first = false;
        }
    }
    const auto optimal = solve_hungarian(cost);
    return Order(optimal.assignment.begin(), optimal.assignment.end());
}

// Labels are local to each net. Index by physical pad so that a moved logical
// terminal can be looked up at its destination, including on incomplete nets.
std::vector<int> copper(const RoutedTrial& row) {
    std::vector<int> labels(row.board.pads.size(), -1);
    std::vector<int> roots;
    for (std::size_t i = 0; i < row.route.nets.size(); ++i) {
        const auto& net = row.route.nets[i];
        const bool connected = check_copper_connected(row.board, row.route, static_cast<int>(i), false, &roots);
        const auto& pads = row.board.nets[i].pads;
        const auto joined = pads.size() - std::set<int>(roots.begin(), roots.end()).size();
        if ((net.complete() && !connected) || joined < static_cast<std::size_t>(net.connections_routed))
            throw std::runtime_error(row.board.nets[i].name + ": copper does not confirm the routed connections.");
        for (std::size_t k = 0; k < pads.size(); ++k) labels[pads[k]] = roots[k];
    }
    return labels;
}

bool preserves(const Board& board, const Order& pins, const std::vector<int>& before, const RoutedTrial& row) {
    const auto after = copper(row);
    Order destination(board.pads.size());
    std::iota(destination.begin(), destination.end(), 0);
    for (std::size_t i = 0; i < pins.size(); ++i)
        destination[pins[i]] = pins[row.trial.destinations[i]];
    for (const auto& net : board.nets) {
        std::map<int, int> component;
        for (int pad : net.pads) {
            const int label = after.at(destination[pad]);
            const auto [it, inserted] = component.emplace(before[pad], label);
            if (!inserted && it->second != label) return false;
        }
    }
    return true;
}

}  // namespace

Selection select(const KiCadPcb& pcb, const SwapContract& contract, std::string_view group_name,
                 const KiCadDesignRules& rules, const DruEngineConfig& config, const SearchOptions& options) {
    const auto group = std::find_if(contract.groups.begin(), contract.groups.end(),
                                    [&](const SwapContractGroup& g) { return g.name == group_name; });
    if (group == contract.groups.end() || group->type != SwapUnitType::Pins ||
        group->units.size() < 2 || group->units.size() > 512)
        throw std::invalid_argument("Specify a contract group of 2 to 512 single pins.");
    if (options.max_connections < 0 || options.threads < 1)
        throw std::invalid_argument("Specify a nonnegative connection budget and a positive thread count.");
    Order identity(group->units.size());
    std::iota(identity.begin(), identity.end(), 0);
    const auto initial = route_trial(pcb, contract, *group, rules, config, options.max_expansions, identity, nullptr);
    const auto pins = group_pads(initial.board, *group);
    const auto before = copper(initial);
    Selection result{initial.trial, match(initial.board, pins), initial.trial, {}};
    const int charge = std::max(1, initial.trial.connections);
    const int limit = std::min(64, options.max_connections / charge);
    std::set<Order> seen{identity};

    const auto evaluate = [&](const Order& order) -> std::optional<Trial> {
        auto row = route_trial(pcb, contract, *group, rules, config, options.max_expansions, order, &initial.route);
        if (row.trial.opens >= initial.trial.opens || row.trial.lost || !preserves(initial.board, pins, before, row))
            return std::nullopt;
        return std::move(row.trial);
    };
    // Finish the whole neighbourhood (or the budgeted prefix) before moving.
    // Reduce in contract order, never completion order. Ties keep the first trial.
    const auto run = [&](const std::vector<Order>& orders) {
        const auto workers = static_cast<std::size_t>(std::min(options.threads, 8));
        for (std::size_t i = 0; i < orders.size();) {
            std::vector<std::future<std::optional<Trial>>> batch;
            while (i < orders.size() && batch.size() < workers) {
                const auto policy = workers == 1 ? std::launch::deferred : std::launch::async;
                batch.push_back(std::async(policy, evaluate, std::cref(orders[i++])));
            }
            for (auto& future : batch) {
                auto trial = future.get();
                ++result.trials;
                result.connections_tried += charge;
                if (trial && trial->score() < result.best.score()) result.best = std::move(*trial);
            }
        }
    };
    Order centre = result.matching;
    if (limit && result.original.opens && seen.insert(centre).second) run({centre});
    // For the small study groups, keep refining vias and length after closure
    // so the comparison uses all three fields of the exhaustive score.
    while (result.trials < limit && result.original.opens && (result.best.opens || pins.size() <= 8)) {
        std::vector<Order> neighbours;
        const auto available = static_cast<std::size_t>(limit - result.trials);
        for (std::size_t i = 0; i < pins.size() && neighbours.size() < available; ++i) {
            for (std::size_t j = i + 1; j < pins.size() && neighbours.size() < available; ++j) {
                auto next = centre;
                std::swap(next[i], next[j]);
                if (seen.insert(next).second) neighbours.push_back(std::move(next));
            }
        }
        const auto previous = result.best.score();
        run(neighbours);
        if (result.best.score() == previous) break;
        centre = result.best.destinations;
    }
    result.selected = verify_swap_permutation(pcb, contract, moves(*group, result.best.destinations));
    return result;
}

}  // namespace kr::pin_permutation
