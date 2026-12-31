// Copyright (C) 2026 Lee Farrand
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::package { struct Wire; }

namespace kr::layered {
using Nm = std::int64_t;
using XY = std::array<Nm, 2>;
using XYZ = std::array<Nm, 3>;
using Polygon = std::vector<XY>;
struct Box3 {
    XYZ low, high;
};
// Simple polygons in cutout coordinates, Y down. Positive material
// attributes. Net zero denotes an insulator. Larger priority wins. An
// antipad is insulating fill below the priority of the plated barrel.
struct Solid {
    Polygon outline;
    Nm bottom, top;
    int material, net, priority;
    bool antipad = false;
    bool drill = false; // Only a drill or its plated wall can cross an antipad.
    std::vector<Polygon> cutouts = {}; // Remove these regions from this solid only.
};
Polygon rectangle(Nm x0, Nm y0, Nm x1, Nm y1);
Polygon octagon(XY center, Nm radius);
Polygon track(XY start, XY end, Nm radius);
Polygon clip(Polygon outline, XY low, XY high);
std::vector<Solid> barrel(XY center, Nm bore_radius, Nm plating, Nm bottom, Nm top, int metal, int air,
                          int net, int priority);
// Slab-sampled primitives with flat contacts. Orthogonal-plan loop with arbitrary Z slopes.
std::vector<Solid> ball(XYZ center, Nm radius, int slices, int metal, int net, int priority);
std::vector<Solid> bondwire(const std::vector<XYZ> &loop, Nm radius, int metal, int net, int priority);

// Convert the item 669 profile from mm (+Z up) to cutout nm (+Z down).
std::vector<Solid> package_wire(const package::Wire &wire, XYZ origin, Nm radius, int metal, int net,
                                int priority);

struct Instance {
    Box3 envelope; // local bounds
    XYZ translation;
    std::vector<Solid> solids;
    int net_offset = 0; // applies to positive net numbers
    int quarter_turns = 0; // Rotate about local Z before translation. Use 0 to 3.
    std::vector<Instance> children = {};
};
struct Patch {
    Box3 box;      // exactly one collapsed dimension, on the cutout exterior
    int attribute; // 1 is reserved for the remaining exterior
};
struct Assembly {
    Box3 bounds;
    int background;
    std::vector<Solid> solids;
    std::vector<Instance> instances;
    std::vector<Patch> patches = {};
    std::vector<Box3> sheets = {}; // Interior port constraints. Keep both adjacent cells.
};
struct Tet {
    std::array<int, 4> nodes; // zero-based
    int material, net;
};
struct Mesh {
    std::vector<XYZ> nodes;
    std::vector<Tet> elements;
    std::vector<std::array<int, 3>> exterior;
    std::vector<int> boundary_attributes;
    std::vector<std::string> instance_keys;
    std::size_t hits = 0, antipads = 0, interfaces = 0;
    std::string msh() const; // millimetres, outer boundary attribute 1
    std::string json() const;
};
// Throws on invalid topology, shorts (including point contact), disconnected
// nets, lost antipads or off-lattice intersections. Never rounds ECAD cuts.
Mesh assemble(const Assembly &, unsigned workers = 1);
} // namespace kr::layered
