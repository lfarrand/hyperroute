// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/library_mech_audit.hpp"

#include <optional>
#include <vector>

namespace kr {

struct TransitAxis {
    MechPoint origin, direction;
};
struct MountAxes {
    TransitAxis hole, boss; // Board and enclosure coordinates, respectively.
    double tolerance_mm = 0;
};

// Board coordinates, in mm. A center specifies the minor circular arc from the
// previous point to end. Split turns of 180 degrees or more into smaller arcs.
struct CableSpan {
    MechPoint end;
    std::optional<MechPoint> center;
};
struct PlugCableTransit {
    bool case_datum_known = false; // Explicit confirmation of MechAssembly::enclosure.
    std::vector<MountAxes> mounts;
    std::optional<std::size_t> plug_body;
    // Board-local origins replace the plug pose translation. Rotation is fixed.
    std::vector<MechPoint> insertion;
    std::optional<MechPoint> cable_start;
    std::vector<CableSpan> cable;
    double cable_radius_mm = 0; // Circular section with round ends.
    std::optional<double> min_bend_mm;
};

struct MountResult {
    MechStatus status = MechStatus::Unknown;
    double radial_mm = 0; // At the boss origin. Nonparallel axes also fail.
    bool parallel = false;
};
struct TransitPosition {
    std::size_t span;
    double t, distance_mm; // Fraction of the entire path length and distance from start.
    MechPoint point;       // Plug origin or cable centerline in assembly coordinates.
};
struct TransitContact {
    TransitPosition at;
    MechFace obstacle;
    std::optional<MechFace> plug; // Empty for the cable.
    MechPoint witness;
};
struct CableBend {
    TransitPosition at; // Start of the constant-radius arc or the sharp joint.
    double radius_mm;
    MechStatus status;
};

struct TransitSection {
    TransitPosition at;
    MechPoint horizontal, vertical; // Unit axes through at.point.
    using XY = std::array<double, 2>;
    XY marker; // Contact point or center of curvature in the section.
    std::vector<XY> obstacle, plug; // Ordered outlines in the section plane.
    double cable_radius_mm = 0;
    std::optional<XY> bend_end; // Arc from (0,0) about marker to this point.
};
struct TransitReport {
    MechStatus status = MechStatus::Unknown;
    MechStatus alignment = MechStatus::Unknown, insertion = MechStatus::Unknown;
    MechStatus clearance = MechStatus::Unknown, bends = MechStatus::Unknown;
    std::vector<MountResult> mounts; // In input order.
    std::vector<std::size_t> unknown_bodies;
    std::vector<TransitContact> plug_hits, cable_hits; // First contact per body and span, in travel order.
    std::vector<CableBend> radii;
    std::optional<CableBend> tightest; // Empty on a straight run.
    std::optional<TransitSection> section; // First plug hit, else first cable hit, else tightest bend.
};

// Every enclosure body, including hidden lips and fasteners, is an obstacle.
// Contact counts as obstruction. Unknown checks preclude an overall pass.
TransitReport audit_plug_cable(const MechAssembly& assembly, const PlugCableTransit& transit);

}  // namespace kr
