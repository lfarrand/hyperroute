// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// Millimetres. Board XY is retained, base exterior Z = 0, +Z towards F.Cu.
using EnclosurePoint = std::array<double, 3>;
using EnclosureTriangle = std::array<EnclosurePoint, 3>;
using EnclosureMesh = std::vector<EnclosureTriangle>;
using EnclosureBounds = std::array<EnclosurePoint, 2>;

struct EnclosureVerification {
    EnclosureBounds bounds{};
    int boundary_edges = 0, non_manifold_edges = 0, non_manifold_vertices = 0;
    int degenerate_triangles = 0, components = 0, euler = 0;
    double volume_mm3 = 0;
    bool bounds_match = false;
    bool valid() const;
};

enum class EnclosureMaterial { ABS, PC, PETG, PA12, Al6061 };
enum class EnclosurePort { USB_C, RJ45, SMA, RP_SMA, HDMI, TerminalBlock, LightPipe, Vent };

// A rectangular clearance envelope measured along the nearest straight edge.
// Supply the mating plug's insertion depth from the PCB edge into the board.
// The larger shoulder seats in an exterior pocket for a short overhang.
struct PortEnvelope {
    EnclosurePort kind = EnclosurePort::USB_C;
    double width_mm = 0, height_mm = 0, centre_above_face_mm = 0;
    double plug_depth_mm = 0, overhang_mm = 0;
    double shoulder_mm = 0.5; // extra on each side
    int slots = 1;
    double pitch_mm = 0;
};

// Footprint-local rectangular prism centred at the footprint origin plus offset.
struct EnclosureBody {
    double width_mm = 0, depth_mm = 0, height_mm = 0;
    Vec2 offset_mm{};
};

struct EnclosureOptions {
    double pcb_clearance_mm = 0.6, wall_thickness_mm = 2.4;
    double standoff_mm = 4, bottom_clearance_mm = 0.5; // minimum when auto-sized
    bool auto_standoff = true;
    double headroom_mm = 16; // above F.Cu
    double split_z_mm = 14, lip_height_mm = 1, lip_gap_mm = 0.15;
    bool fillet = false;
    double fit_mm = 0.3, min_wall_mm = 1, min_ligament_mm = 0.8, min_rib_mm = 1;
    double boss_od_mm = 0, pilot_mm = 0; // zero selects insert dimensions by drill
    EnclosureMaterial material = EnclosureMaterial::ABS;
    std::map<std::string, EnclosureBody> bodies;
    std::map<std::string, PortEnvelope> ports;
};

struct EnclosureBoss {
    std::string reference, pad, screw;
    Vec2 centre_mm;
    double drill_mm, od_mm, pilot_mm, height_mm;
};

struct EnclosureCutout {
    std::string reference;
    EnclosurePort kind;
    Vec2 centre_mm, outward; // projected centre on Edge.Cuts
    double z_mm, width_mm, height_mm, recess_mm, shoulder_mm, plug_depth_mm;
};

struct EnclosureCollision {
    std::string reference, surface;
    double interference_mm;
};

struct EnclosureHalf {
    EnclosureMesh mesh;
    EnclosureVerification verification;
    double mass_g = 0;
    std::string binary_stl() const;
    std::string ascii_stl() const;
    std::string obj() const;
};

struct ParametricEnclosure {
    EnclosureHalf base, lid;
    std::vector<EnclosureBoss> bosses;
    std::vector<EnclosureCutout> cutouts;
    std::vector<EnclosureCollision> collisions;
    EnclosureMaterial material;
    double pcb_bottom_mm, pcb_top_mm;
    std::string json() const; // feature manifest with both triangle meshes
};

class ParametricEnclosureAuthor {
  public:
    // Regenerate from the current board. Invalid geometry, missing fitted body
    // dimensions or a blocked plug throw invalid_argument. Body clashes are
    // returned for review. See ARCHITECTURE.md for footprint annotations.
    static ParametricEnclosure build(const KiCadPcb&, const EnclosureOptions& = {});
    static EnclosureVerification verify(const EnclosureMesh&, std::optional<EnclosureBounds> expected = {});
};

} // namespace kr
