// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic automatic power-plane planning (whole-board planes, inner multi-net
// split planes, and local power pours) and native KiCad zone emission.
//
// Coordinates inside PlannedPlaneZone::outline_dsn use the Board/DSN frame (um, y up).
// planned_zone_to_kicad() converts them into KiCad's native frame (um, y down).

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct RouterOptions;

enum class PowerRailKind {
    None = 0,
    Ground = 1,
    Power = 2,
};

enum class PlaneTopology {
    Whole = 0,
    Split = 1,
    Local = 2,
};

const char* plane_topology_name(PlaneTopology topo);

struct PlaneSpec {
    std::string net_name;
    std::string layer_name;
};

// Parse one "NET:LAYER" spec (split at the last ':'). Returns false and fills `error` if malformed.
bool parse_plane_spec(std::string_view spec, PlaneSpec& out, std::string& error);

// Parse a comma-separated list of "NET:LAYER" specs. Returns false and fills `error` if malformed.
bool parse_plane_specs_list(std::string_view list, std::vector<PlaneSpec>& out, std::string& error);

// Deterministic classification of a net as Ground, Power, or None based on canonical net name,
// netclass, width, and on-board pad count.
PowerRailKind classify_power_rail(const Board& board, int net_idx, int on_board_pads = -1);

struct PlannedPlaneZone {
    int net = -1;
    std::string net_name;
    int layer = -1;
    std::string layer_name;
    PlaneTopology topology = PlaneTopology::Whole;
    int priority = 0;
    double clearance_um = 200.0;
    double min_thickness_um = 200.0;
    double thermal_gap_um = 250.0;
    double thermal_bridge_width_um = 300.0;
    std::string connect_pads_mode = "thermal";        // "thermal" or "yes"
    double copper_thickness_um = 35.0;
    std::string copper_thickness_source = "default";  // "stackup" or "default"
    // Simple non-self-intersecting zone outline polygon in DSN coordinates (um, y up).
    std::vector<Vec2> outline_dsn;
    double area_mm2 = 0.0;
    // Pad and via accounting (updated after routing & verification).
    int total_pads = 0;
    int direct_pads = 0;
    int served_pads = 0;
    int via_tap_count = 0;
    int shared_via_count = 0;
    int outside_pads = 0;
    // Current-aware sizing fields (Step W3).
    double declared_current_a = 0.0;
    int required_vias = 0;
    int parallel_vias_added = 0;
};

struct PowerPlanePlanReport {
    bool enabled = false;
    int stitching_vias_placed = 0;
    int return_vias_placed = 0;
    std::vector<PlannedPlaneZone> zones;
    std::vector<std::string> notes;
};

// Build an effective KiCadStackup combining opt.stackup (when supplied) and
// opt.layer_copper_thickness_um overrides/aliases so kr::resolve_layer_copper_thickness_um()
// always resolves per-layer copper weight uniformly.
KiCadStackup build_effective_stackup(const Board& board, const RouterOptions& opt);

// Plan power planes deterministically for `board` under `opt`.
// When !opt.auto_planes && opt.plane_specs.empty(), returns an empty disabled plan with zero overhead.
PowerPlanePlanReport plan_power_planes(const Board& board, const RouterOptions& opt);

// Convert a planned plane zone (DSN y-up frame) to a KiCadZone (KiCad y-down frame) with
// deterministic UUIDv5 derived from (net_name, layer_name, index).
KiCadZone planned_zone_to_kicad(const PlannedPlaneZone& pz, std::size_t index = 0);

// Extract per-layer copper thicknesses (um) from a parsed KiCadStackup for RouterOptions.
std::vector<std::pair<std::string, double>> extract_stackup_copper_thickness_um(const KiCadStackup& stackup);

}  // namespace kr
