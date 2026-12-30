// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/parametric_enclosure.hpp"

#include <cstddef>
#include <stdexcept>
#include <string_view>

namespace kr {

struct EnclosureCodeOptions {
    double wall_mm = 2, clearance_mm = 1, standoff_mm = 4, headroom_mm = 14;
    double min_wall_mm = .8, density_g_cm3 = 1.04, component_clearance_mm = .2;
    std::size_t max_script_bytes = 65536, max_instructions = 100000, max_iterations = 4096;
    std::size_t max_operations = 256, max_triangles = 100000, max_work = 30000000;
};

struct EnclosureCodeError : std::runtime_error {
    std::size_t line;
    EnclosureCodeError(std::size_t line, const std::string& message);
};

struct EnclosureHoleBinding {
    double x, y, drill;
    std::string ref;
};

struct EnclosureConnectorBinding {
    std::string ref;
    double x, y, width, height;
    int side; // nearest bounding edge in order -X, +X, -Y, +Y
    bool back;
};

struct EnclosureBoardBindings {
    Box bounds;
    double width = 0, depth = 0, thickness = 0;
    std::vector<Vec2> outline;
    std::vector<EnclosureHoleBinding> mounting_holes;
    std::vector<EnclosureConnectorBinding> connectors;
};

// Each boundary patch owns a contiguous triangle range. Planar faces have an
// outward unit normal. Circular profiles retain their analytic Z axis and radius.
struct EnclosureFace {
    std::size_t first, count;
    EnclosurePoint origin, normal;
    double radius_mm; // zero for a plane
};

enum class EnclosureFormat { Step, ThreeMF, Stl, Obj };

class EnclosureSolid {
  public:
    const EnclosureHalf& body() const { return body_; }
    const auto& faces() const { return faces_; }
    const auto& collisions() const { return collisions_; }
    double min_wall_mm() const { return wall_; }
    bool exportable() const;
    std::string export_bytes(EnclosureFormat) const;

  private:
    EnclosureHalf body_;
    std::vector<EnclosureFace> faces_;
    std::vector<EnclosureCollision> collisions_;
    double wall_ = 0, required_ = 0;
    friend EnclosureSolid compile_enclosure_script(const KiCadPcb&, std::string_view, const EnclosureCodeOptions&);
};

EnclosureBoardBindings enclosure_board_bindings(const KiCadPcb&);

// One statement per line, # comments. let name = expression, for v in
// board.mounting_holes / board.connectors / board.outline ... end.
// A top-level let pcb_bottom sets the collision datum (default wall + post).
// A reference comparison such as h.ref == "H1" evaluates to 1 or 0.
// Prefix a primitive with join (default), cut or intersect. Boxes and slots
// start at (x,y,z) followed by width,depth,height. rounded_box adds radius.
// cylinder and hole take centre x,y,base z,radius,height. vent_array adds
// count and Y pitch to slot. Holes, vents and slots default to cut.
// fillet_edges(r) or chamfer_edges(d) modifies the last box's vertical edges.
// shell(w[,roof]) hollows a joined box, leaving an optional roof.
// The single connected result is measured on the exported chordal boundary.
EnclosureSolid compile_enclosure_script(const KiCadPcb&, std::string_view, const EnclosureCodeOptions& = {});
std::string generate_starter_enclosure_script(const KiCadPcb&, const EnclosureCodeOptions& = {});

} // namespace kr
