// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Curved and recessed board edge geometry, mating-corridor checks, and read-only audit of blocked
// connector mating faces (plan item 305).

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// Total extra opening width beyond the connector body required for plug clearance (1.0 mm per side).
inline constexpr double kDefaultConnectorPlugClearanceUm = 2000.0;

// One curved edge (arc or full circle) of the outer board outline.
struct OutlineArcEdge {
    Vec2 a{};
    Vec2 mid{};
    Vec2 b{};
    bool is_full_circle = false;
    Vec2 center{};
    double radius_um = 0.0;
};

// Nearest point and exact outward unit normal on the board outline.
struct OutlineEdgeContact {
    bool valid = false;
    Vec2 point_um{};
    Vec2 outward_normal{};
    double distance_um = 0.0;
    double outward_angle_deg = 0.0;
    bool on_arc = false;
    std::optional<double> radius_um;
};

// Result of checking the straight corridor from a connector mating face to the board exterior.
struct MatingCorridorResult {
    bool free_path = true;
    bool in_recess = false;
    double corridor_width_um = 0.0;
    double available_opening_um = 0.0;
    std::optional<Vec2> blocker_um;
    std::string reason;
};

// Compute the nearest point and exact outward unit normal on `outline_um`.
// Uses exact arc geometry from `arcs_um` when present and smooth polygon normals on curved
// tessellations otherwise. Works in both Y-up (placer) and Y-down (KiCad) frames.
OutlineEdgeContact nearest_outline_point_and_normal(
    Vec2 query_um,
    const std::vector<Vec2>& outline_um,
    const std::vector<OutlineArcEdge>& arcs_um = {});

// True if the outer board outline has any curved edge (explicit arc/circle or curved polygon span).
bool outline_has_curved_edges(const std::vector<Vec2>& outline_um,
                              const std::vector<OutlineArcEdge>& arcs_um = {});

// Extract outer-outline curved edges from a native KiCad PCB (KiCad Y-down frame when `flip_y` is
// false, or placer Y-up frame when `flip_y` is true). Interior cutout arcs are excluded.
std::vector<OutlineArcEdge> extract_outer_outline_arcs(const KiCadPcb& pcb,
                                                       const std::vector<Vec2>& outer_outline_um,
                                                       bool flip_y = false);

// Check whether a connector has an unobstructed straight corridor of width
// (body transverse width + `plug_clearance_um`) from its mating face out to the board exterior.
// `body_corners_um` and `copper_corners_um` are the 4 oriented world corners of the body and copper.
// `mating_dir` must be a non-zero vector pointing outward from the mating face.
// Works in both Y-up (placer) and Y-down (KiCad) coordinate frames.
MatingCorridorResult check_connector_mating_corridor(
    const std::vector<Vec2>& outline_um,
    const std::vector<std::vector<Vec2>>& cutouts_um,
    const std::vector<Vec2>& body_corners_um,
    const std::vector<Vec2>& copper_corners_um,
    Vec2 mating_dir,
    double plug_clearance_um = kDefaultConnectorPlugClearanceUm);

// ---------------------------------------------------------------------------
// Read-only board audit for blocked connector mating faces
// ---------------------------------------------------------------------------

enum class ConnectorMatingIssue {
    MatingFaceBlocked,
};

const char* connector_mating_code_name(ConnectorMatingIssue issue);

struct ConnectorMatingAuditOptions {
    double plug_clearance_um = kDefaultConnectorPlugClearanceUm;
    // Maximum distance from the mating face to the board edge crossing for edge-connector checks.
    double max_edge_distance_um = 1500.0;
};

struct ConnectorMatingFinding {
    ConnectorMatingIssue issue = ConnectorMatingIssue::MatingFaceBlocked;
    std::string reference;
    std::string footprint;
    std::string layer;
    Vec2 position_um{};
    Vec2 mating_dir{};
    double body_width_um = 0.0;
    double required_opening_um = 0.0;
    double available_opening_um = 0.0;
    std::optional<Vec2> blocker_um;
    std::string reason;
};

struct ConnectorMatingReport {
    int connectors_checked = 0;
    std::vector<ConnectorMatingFinding> findings;

    bool passed() const { return findings.empty(); }
};

// Check each edge-mounted connector with a unique mating face on `pcb` for a free path to the
// outside of the board. Vertical headers, switches, unfitted parts, symmetric bodies, and internal
// connectors away from the board edge are skipped.
ConnectorMatingReport audit_connector_mating_access(
    const KiCadPcb& pcb,
    const ConnectorMatingAuditOptions& options = {});

std::string format_connector_mating_json(const ConnectorMatingReport& report);

}  // namespace kr
