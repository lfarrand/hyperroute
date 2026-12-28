// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

enum class FloorplanDecision { Pending, Approved, Rejected, Locked };

struct RoutingProposal {
    std::string id;
    std::string kind;
    std::string layer;
    std::vector<std::string> members;  // The anchor is first in each component group.
    std::vector<std::string> nets;
    std::vector<Vec2> path_um;        // KiCad coordinates. Positive Y points down.
    std::vector<Box> regions_um;      // The union of these rectangles is the partition.
    FloorplanDecision state = FloorplanDecision::Pending;
};

struct RoutingFloorplan {
    std::string board_sha256;
    std::string obstacle_fingerprint;
    std::string dsn_sha256;
    std::vector<RoutingProposal> items;
};

// The optional DSN binds the export to the review. Only the PCB supplies geometry.
RoutingFloorplan seed_routing_plan(const KiCadPcb& pcb, std::string_view dsn = {});
std::string format_routing_floorplan(const RoutingFloorplan& plan);

// Rebuild the required items from the inputs. Only decisions can change.
// Throw std::invalid_argument for invalid or stale data, or for a failed gate.
RoutingFloorplan read_routing_floorplan(const KiCadPcb& pcb, std::string_view json,
                                       std::string_view dsn = {});
void require_approved_plan(const KiCadPcb& pcb, std::string_view json, std::string_view dsn = {});

}  // namespace kr
