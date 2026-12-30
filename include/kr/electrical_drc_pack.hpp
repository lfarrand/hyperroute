// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <compare>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace kr::edrc {

// Coordinates and lengths in um, delays in ps, frequency in MHz.
// Supply the actual adjacent planes, routed paths and net roles from design intent.
struct Ic {
    std::string id, reference_layer;
    Shape body;
};
struct Split {
    std::string layer;
    Shape void_shape;
};
struct Bridge {
    std::string id, from_net, to_net;
    Vec2 position;
    bool high_speed = true;  // Signal via only. Capacitors bridge the named nets.
};
struct Net {
    std::string id;
    Vec2 origin;
    double length_um, velocity_um_per_ps, rise_ps;
    bool controlled = false, terminated = false;
};
struct ClockRun {
    std::string id, layer;
    Shape trace;
    double unshielded_um;
    bool adjacent_ground_guard;
};
struct FenceVia {
    std::string id;
    Vec2 position;
    double offset_um;  // Projected ground via arc length from the perimeter datum.
};
struct Perimeter {
    double length_um, harmonic_mhz, effective_er;
    std::vector<FenceVia> ground;
};
enum class Device { CommonModeChoke, Esd, Filter };
struct ProtectionPath {
    std::string connector_pin, device;
    Device kind;
    std::vector<Vec2> route;  // Ordered centreline from pin to device, in one board frame.
    Shape body;
    std::vector<Shape> noisy_underlying_copper;
};

// Declarative SDK. A rule can only select two sets of extrusions and test their
// minimum Euclidean separation. There are no callbacks or external resources.
enum class Material { Copper, Plane, Dielectric };
struct Layer {
    double bottom_um, top_um;
};
struct Solid {
    std::string id, layer;
    Material material;
    Shape footprint;
};
struct Context3D {
    std::map<std::string, Layer> stackup;
    std::vector<Solid> solids;
};
struct Clearance3D {
    Material first, second;
    int minimum_um;
    std::string first_layer, second_layer;  // Empty selects all layers.
};
struct BoardView {
    std::vector<Ic> ics;
    std::vector<Split> splits;
    std::vector<Bridge> vias, capacitors;
    std::vector<Net> nets;
    std::vector<ClockRun> clocks;
    std::vector<Perimeter> edges;
    std::vector<ProtectionPath> paths;
    Context3D scene;
};

struct Scope {
    std::string area;
    bool outside = false;  // Inside includes boundary contact. Outside requires disjoint geometry.
};
struct Waiver {
    std::string rule, subject, related, reason;
    auto operator<=>(const Waiver&) const = default;
};
struct Deck {
    int max_stitch_radius_um = 2000, flight_divisor = 6;
    int max_exposed_um = 1000, max_standoff_um = 3000;
    std::map<std::string, std::vector<std::pair<int, int>>> areas;
    // Built-ins are split, stitch, flight, clock, pitch and protection.
    std::map<std::string, Scope> scopes;
    std::map<std::string, Clearance3D> custom;
    std::set<Waiver> waivers;
};
struct Finding {
    std::string rule, subject, related, reason;
    double measured, limit;
    bool waived;
    auto operator<=>(const Finding&) const = default;
};
std::vector<Finding> audit(const BoardView&, const Deck&, unsigned threads = 1);

// Keep the expected digest on a trusted channel. SHA-256 alone does not authenticate authors.
struct ShareList {
    std::string json, sha256;
};
ShareList export_sharelist(const Deck&);
Deck import_sharelist(const ShareList&);

}  // namespace kr::edrc
