// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::factory {

// Resolved, positive Gerber strokes, flashes and regions in the same board
// frame (um), keyed by persistent feature ID. Repeat a plated pad per layer
// with a shared barrel ID. Drill offsets are relative to the circular land.
struct Feature {
    std::string net, layer;
    Shape copper;
    double drill_um = 0;
    Vec2 drill_offset{};
    std::string barrel;
    std::optional<double> max_width_shift_um; // Controlled impedance artwork.
    bool rectangular_flash = false; // Use an axis-aligned rectangle without a drill.
};
using Artwork = std::map<std::string, Feature>;
struct Process {
    double max_etch_um = -1, max_drill_resize_um = -1; // Absolute diameter changes.
    double residual_um = -1, min_ring_um = -1, min_clearance_um = -1;
    std::map<std::string, double> max_width_shift_um = {}; // By controlled net.
};
enum class DeltaKind {
    Etch, Plating, UnexpectedWidth, UnexpectedDrill, ImpedanceWidth,
    Ring, Open, Short, Added, Removed, Geometry, Reassigned, Sliver
};
struct Delta {
    DeltaKind kind;
    std::string id, related;
    double value_um = 0, limit_um = 0;
    bool benign() const { return kind == DeltaKind::Etch || kind == DeltaKind::Plating; }
};
struct Comparison {
    double etch_um = 0, flash_um = 0, drill_resize_um = 0; // Median shifts of matching features.
    std::vector<Delta> deltas;
    Artwork original, returned; // Keep the objects that the deltas identify.
    bool pass() const;
};
Comparison compare_cam(const Artwork& design, const Artwork& returned, const Process& process);

// Supply the file contents. Use positive X2 copper and plated XNC hits.
// Invalid inputs and missing process limits throw std::invalid_argument.
struct CamFiles {
    std::vector<std::string> copper, drills;
};
Comparison compare_cam_files(const CamFiles& design, const CamFiles& returned, const Process& process);
std::string cam_json(const Comparison& report);

// Z increases outwards on each face. Rays start on the supplied
// fillet surface samples and run towards the station at infinity.
enum class Modality { Optical, Xray };
enum class Mount { Surface, ThroughHole };
struct Fillet {
    std::string ref, pin;
    Mount mount = Mount::Surface;
    Vec2 position;
    double z_um = 0;
    bool bottom = false;
};
struct Body {
    std::string ref;
    Box bounds;
    double base_um = 0, top_um = 0;
    bool xray_opaque = true;
    bool bottom = false;
    double rotation_deg = 0; // Rotate the box about its centre.
    bool cylinder = false; // Use a square box around a vertical cylinder.
};
struct Station {
    std::string id;
    Modality modality = Modality::Optical;
    double azimuth_deg = 0, elevation_deg = 90; // CCW from X, elevation from board.
    double half_angle_deg = 0;
    unsigned rim_rays = 0; // In addition to the central ray.
    bool bottom = false;
};
struct Shadow {
    std::string station, blocker;
    unsigned ray = 0;
    double elevation_deg = 0, horizon_deg = 0, distance_um = 0;
    double height_um = 0;
    Vec2 entry_um{};
    double entry_z_um = 0;
    bool opaque = true;
};
struct Ray {
    std::string station;
    Modality modality;
    unsigned index;
    double azimuth_deg, elevation_deg;
    bool blocked = false, overlap = false, attenuation_risk = false;
};
struct Access {
    Fillet joint;
    std::vector<Shadow> blocked;
    double visibility = 0; // Fraction of declared rays with clear line of sight.
    std::vector<Ray> rays;
    std::vector<Shadow> intersections; // Include all bodies, even those that transmit X-rays.
};
std::vector<Access> inspect(const std::vector<Fillet>& joints, const std::vector<Body>& bodies,
                            const std::vector<Station>& stations);

std::string inspection_json(const std::vector<Access>& rows);

} // namespace kr::factory
