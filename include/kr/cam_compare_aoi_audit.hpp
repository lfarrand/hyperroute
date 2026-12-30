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
};
using Artwork = std::map<std::string, Feature>;
struct Process {
    double max_etch_um = 0, max_drill_resize_um = 0; // Absolute diameter changes.
    double residual_um = 0, min_ring_um = 0;
};
enum class DeltaKind {
    Etch, Plating, UnexpectedWidth, UnexpectedDrill, ImpedanceWidth,
    Ring, Open, Short, Added, Removed, Geometry, Reassigned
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
    bool pass() const;
};
Comparison compare_cam(const Artwork& design, const Artwork& returned, const Process& process);

// One board face per call. Z increases outwards. Rays start on the supplied
// fillet surface samples and run towards the station at infinity.
enum class Modality { Optical, Xray };
enum class Mount { Surface, ThroughHole };
struct Fillet {
    std::string ref, pin;
    Mount mount = Mount::Surface;
    Vec2 position;
    double z_um = 0;
};
struct Body {
    std::string ref;
    Box bounds;
    double base_um = 0, top_um = 0;
    bool xray_opaque = true;
};
struct Station {
    std::string id;
    Modality modality = Modality::Optical;
    double azimuth_deg = 0, elevation_deg = 90; // CCW from X, elevation from board.
    double half_angle_deg = 0;
    unsigned rim_rays = 0; // In addition to the central ray.
};
struct Shadow {
    std::string station, blocker;
    unsigned ray = 0;
    double elevation_deg = 0, horizon_deg = 0, distance_um = 0;
};
struct Access {
    Fillet joint;
    std::vector<Shadow> blocked;
    double visibility = 0; // Fraction of declared rays with clear line of sight.
};
std::vector<Access> inspect(const std::vector<Fillet>& joints, const std::vector<Body>& bodies,
                            const std::vector<Station>& stations);

} // namespace kr::factory
