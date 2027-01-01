// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"
#include "kr/kicad_pcb.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Version 1 uses [x,y] pairs of integer nanometres in board coordinates.
// Polygons are simple rings without a repeated closing vertex. All four
// arrays are required. An empty array explicitly declares no such features.
using FlexRing = std::vector<exact::Point>;
struct StackupZone {
    FlexRing polygon_nm;
    std::vector<std::string> copper_layers;  // canonical names, top to bottom
    std::optional<std::int64_t> dielectric_nm;  // present only for flex
};
struct BendZone {
    FlexRing polygon_nm;
    exact::Point axis_start_nm, axis_end_nm;
    std::int64_t min_radius_nm;
    double angle_deg;
};
struct Stiffener {
    FlexRing polygon_nm;
    std::string side;  // front or back
    std::int64_t keepout_nm;
};
struct CoverlayOpening {
    FlexRing polygon_nm;
    std::string side;
};
// Version 2 adds an ordered tree of cylindrical bends. Region and bend
// indices refer to the two zone arrays. The order can differ from tree order.
struct FoldStep {
    std::size_t bend, parent, child;
    std::int64_t radius_nm, neutral_z_nm;
};
struct FoldSequence {
    std::size_t root_region;
    std::vector<FoldStep> steps;
    // Every solid has a unique name. A null region denotes a fixed enclosure.
    std::map<std::string, std::optional<std::size_t>> bodies;
};
struct RigidFlexSpec {
    std::vector<StackupZone> stackup_zones;
    std::vector<BendZone> bend_zones;
    std::vector<Stiffener> stiffeners;
    std::vector<CoverlayOpening> coverlay_openings;
    double tolerance_deg = 5;
    std::optional<FoldSequence> fold_sequence;
};

enum class RigidFlexStatus { Incomplete, Fail, Pass };
struct RigidFlexFinding {
    std::string code, feature, element, net_name, layer;
    exact::Point position_nm;
    std::string related_element;
};
struct RigidFlexReport {
    RigidFlexStatus status = RigidFlexStatus::Incomplete;
    std::vector<RigidFlexFinding> findings;
    std::vector<std::string> unknown;
    // Informational even on a clean control. The audit never edits the PCB.
    std::string compatibility = "KiCad 10.0.9 (20260206) cannot store regional stackups, "
        "bend constraints, stiffeners or coverlay intent natively. Keep the rigid-flex sidecar.";
};

// Throws std::invalid_argument on malformed, missing or unsupported fields.
RigidFlexSpec parse_rigid_flex(std::string_view json);
RigidFlexReport audit_rigid_flex(const KiCadPcb& pcb, std::string_view json);
// board.kicad_pcb -> board.rigid_flex.json. Missing or invalid input is incomplete.
RigidFlexReport audit_rigid_flex_file(const KiCadPcb& pcb, std::filesystem::path board);

class RegionalStackMap;
struct RegionalCheck;
// Re-evaluate saved copper independently of search decisions.
RegionalCheck audit_regional_stack(const KiCadPcb&, const RegionalStackMap&, double frequency_hz);

struct RouteResult;
struct RouterOptions;
// Check the copper that the session retains. Use the DSN frame for the board.
RegionalCheck audit_regional_stack(const Board&, const RouteResult&, const RegionalStackMap&,
                                   std::optional<double> frequency_hz = {});

namespace detail {
bool regional_track_allowed(const RegionalStackMap&, const std::string& layer, Vec2 a, Vec2 b, double width);
void finish_regional_route(const Board&, RouteResult&, const RouterOptions&);
}  // namespace detail

}  // namespace kr
