// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/router.hpp"

#include <map>
#include <set>
#include <span>

namespace kr {

enum class AutomaticStage { Negotiation, Endgame, Repair, Escape, WideBatch };

struct PowerLayerPermissions {
    // Trusted net roles only. A wide track or a suggestive net name is insufficient.
    std::set<std::string> power_and_ground;
    using Grants = std::map<std::string, std::set<std::string>>;  // exact net -> power layer names
    Grants per_net;
    Grants plan;
    bool protect_outer_power_layers = false;
};

struct PowerLayerFinding {
    enum class Kind { Wire, Arc, Antipad, MissingFill };
    AutomaticStage stage;
    Kind kind;
    std::size_t net;  // std::string::npos for an unknown net in an exported board
    std::size_t item;
    int layer;
};

// Build once from the native stack (read_kicad_pcb) and immutable routing board.
// Bits use Board::layers order, never file row order or KiCad numeric IDs.
class PowerLayerRouteGuard {
public:
    PowerLayerRouteGuard(const Board& board, const KiCadPcb& pcb, const PowerLayerPermissions& permissions = {});

    // An empty vector means that the stack has no protected power layers.
    static std::vector<std::uint64_t> automatic_masks(const Board& board, const RouterOptions& options);
    static void check_output(const Board& board, const RouterOptions& options, const RouteResult& result);

    // Identical policy at every stage. Intersect after resolving rules and before
    // snapshotting worker state. A zero mask means the net cannot be routed.
    std::uint64_t allowed(std::size_t net) const { return masks_.at(net); }
    void restrict_layers(std::span<std::uint64_t> masks) const;
    // Adapter for existing route_board callers, whose restriction API uses globs.
    RouterOptions filtered(RouterOptions options) const;

    // Reject the entire candidate on any finding. Never prune individual pieces
    // of copper from a connected route. Supply fresh fills after zone refill.
    std::vector<PowerLayerFinding> audit(AutomaticStage stage, const RouteResult& result,
                                         const KiCadPcb& refilled) const;

    // Independently check all segments and arcs, including retained copper,
    // in the re-parsed export. Item numbers index the corresponding PCB list.
    std::vector<PowerLayerFinding> audit_export(AutomaticStage stage, const KiCadPcb& output) const;

private:
    std::map<std::string, std::size_t> indices_;
    const Board& board_;
    std::vector<std::string> layers_;
    std::uint64_t power_ = 0;
    std::uint64_t protected_power_ = 0;
    std::vector<std::uint64_t> masks_;
};

}  // namespace kr
