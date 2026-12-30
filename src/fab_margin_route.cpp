// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_weight_mask_rules.hpp"

#include <iterator>
#include <stdexcept>

#include "existing.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/layout_checks.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

// Keep the assigned padstack or route without it. Changing its diameter
// would also change existing vias and could violate a net class rule.
bool restrict_vias(Board& board, double ring_um) {
    bool changed = false;
    for (auto& net : board.nets) {
        if (net.via < 0) continue;
        const auto& via = board.vias.at(static_cast<std::size_t>(net.via));
        if (via.drill > 0 && via.diameter - via.drill >= 2 * ring_um) continue;
        net.via = -1;
        changed = true;
    }
    return changed;
}

}  // namespace

RouteResult route_with_fab_margins(const Board& board, const KiCadPcb& pcb, const RouterOptions& options,
                                   const FabCapabilityProfile& profile) {
    const auto selection = select_fab_profile_for_layers(static_cast<int>(board.layers.size()), profile.id);
    if (!selection.ok) throw std::invalid_argument(selection.reason);
    if (board.layers.size() != pcb.copper_layer_names().size())
        throw std::invalid_argument("The copper layer counts of the routing input and the board differ");
    const auto margins = fab_hole_margins(profile);
    if (!margins.pth_outer.minimum_um || !margins.via_ring.minimum_um)
        throw std::invalid_argument("The profile has no confirmed routing recommendations");

    RouterOptions retry = options;
    if (retry.time_limit_s > 0 && !retry.time_limit_start) retry.time_limit_start = detail::router_clock_now(options);
    Board preferred = board;
    detail::add_fab_pth_clearances(preferred, pcb, margins.pth_outer.preferred_um(), options);
    const bool vias_limited = restrict_vias(preferred, margins.via_ring.preferred_um());
    auto first = route_board(preferred, retry);
    first.notes.push_back("Tried the recommended hole margins for " + profile.id);
    if (first.stopped_early || first.connections_routed == first.connections ||
        (!vias_limited && preferred.pad_clearances.size() == board.pad_clearances.size())) return first;

    if (options.max_expansions > 0) {
        retry.max_expansions -= first.expansions;
        if (retry.max_expansions <= 0) return first;
    }
    retry.only_parts.clear();
    retry.only_nets.clear();
    retry.reroute_nets.clear();
    retry.reroute_box.reset();
    retry.drop_dangling = false;
    retry.incremental = 1;
    // Only the new connections are eligible. A partially connected net
    // starts with every tree it made at the larger clearance.
    Board minimum = board;
    detail::add_fab_pth_clearances(minimum, pcb, *margins.pth_outer.minimum_um, options);
    restrict_vias(minimum, *margins.via_ring.minimum_um);
    Board work = detail::board_as_written(minimum, first);
    for (std::size_t i = 0; i < first.nets.size(); ++i) {
        const auto& net = first.nets[i];
        if (!net.complete()) retry.only_nets.push_back(board.nets[i].name);
        for (const auto& w : net.wires)
            work.fixed_wires.push_back({static_cast<int>(i), w.layer, w.width, w.pts, true});
        for (const auto& v : net.vias) {
            auto& fixed = work.fixed_vias.emplace_back();
            fixed.net = static_cast<int>(i);
            fixed.padstack = v.padstack;
            fixed.pos = v.pos;
            fixed.locked = true;
        }
    }
    auto extra = route_board(work, retry);
    first.expansions += extra.expansions;
    first.searches += extra.searches;
    first.seconds += extra.seconds;
    first.stopped_early = extra.stopped_early;
    first.time_limit_phase = extra.time_limit_phase;
    for (auto& phase : extra.phases) {
        phase.name = "minimum hole margins: " + phase.name;
        first.phases.push_back(std::move(phase));
    }

    auto merged = first;
    for (std::size_t i = 0; i < merged.nets.size(); ++i) {
        auto& net = merged.nets[i];
        auto& addition = extra.nets[i];
        if (net.complete() || addition.connections != net.connections ||
            addition.connections_routed <= net.connections_routed) continue;
        merged.set_net_counts(static_cast<int>(i), net.connections, addition.connections_routed, net.connections_existing);
        net.wires.insert(net.wires.end(), std::make_move_iterator(addition.wires.begin()),
                         std::make_move_iterator(addition.wires.end()));
        net.vias.insert(net.vias.end(), addition.vias.begin(), addition.vias.end());
        net.issues = std::move(addition.issues);
        net.explain = std::move(addition.explain);
    }
    if (merged.connections_routed == first.connections_routed || !verify_routes(minimum, merged, options).empty())
        return first;
    const auto gain = merged.connections_routed - first.connections_routed;
    merged.notes.push_back("The minimum hole margins added " + std::to_string(gain) +
                           (gain == 1 ? " connection" : " connections"));
    merged.audit = detail::audit_copper(board, merged, options);
    return merged;
}

}  // namespace kr
