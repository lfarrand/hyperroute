// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// In-memory board model built from a Specctra DSN file. All lengths in micrometres,
// coordinates in the DSN frame (y up). Layer index 0 is the top copper layer.

#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct Layer {
    std::string name;
    bool power = false;  // Specctra "power" layer type
};

// Copper on one layer. `layer == -1` means every copper layer.
struct LayerShape {
    int layer = -1;
    Shape shape;
};

struct Pad {
    std::string ref;      // component reference, e.g. "R1"
    std::string pin;      // pin id as written in the image, e.g. "1" or "MP@1"
    int net = -1;         // index into Board::nets, -1 if not connected
    Vec2 pos;             // pin origin in board coordinates
    std::vector<LayerShape> copper;
    bool on_layer(int layer) const;
};

struct Keepout {
    enum class Kind { All, Via, Wire };
    Kind kind = Kind::All;
    int layer = -1;       // -1 = all layers
    Shape shape;
};

struct ViaPadstack {
    std::string name;
    double diameter = 0;  // copper diameter
    double drill = 0;     // drill diameter if known (parsed from KiCad's name), else 0
    int top = 0, bot = 0; // layer span (inclusive)
};

// Copper already present in the DSN `wiring` section.
struct FixedWire {
    int net = -1;
    int layer = 0;
    double width = 0;
    std::vector<Vec2> pts;
};
struct FixedVia {
    int net = -1;
    int padstack = -1;    // index into Board::vias
    Vec2 pos;
};

struct Net {
    std::string name;
    std::vector<int> pads;   // indices into Board::pads
    double width = 0;
    double clearance = 0;
    int via = -1;            // index into Board::vias (through via used by this net), -1 = none
    std::string class_name;
};

// A copper pour as exported in (structure (plane NET (polygon LAYER ...) (window ...))).
// Only its outline matters to the router: vias placed inside it connect to the pour once
// KiCad refills it.
struct Plane {
    int net = -1;
    int layer = -1;
    std::vector<Vec2> outline;
    std::vector<std::vector<Vec2>> windows;  // holes in the pour
};

struct Board {
    std::string name;               // as written after (pcb ...)
    std::string resolution_unit = "um";
    double resolution_value = 10;   // DSN (resolution <unit> <value>)
    std::vector<Layer> layers;
    std::vector<std::vector<Vec2>> boundaries;  // board outline polygon(s), even-odd
    std::vector<Keepout> keepouts;
    std::vector<ViaPadstack> vias;
    std::vector<Pad> pads;
    std::vector<Net> nets;
    std::vector<FixedWire> fixed_wires;
    std::vector<FixedVia> fixed_vias;
    std::vector<Plane> planes;
    double default_width = 250;
    double default_clearance = 200;
    std::vector<std::string> warnings;

    int layer_index(const std::string& name) const;  // -1 if unknown
    int net_index(const std::string& name) const;    // -1 if unknown
    Box outline_bbox() const;
    bool inside_outline(Vec2 p) const;
    double dist_to_outline(Vec2 p) const;
    // Resolution helpers for writing Specctra files.
    double units_per_um() const;
};

// Unit name -> micrometres per unit (um, mm, cm, mil, inch). Returns 0 if unknown.
double unit_to_um(const std::string& unit);

}  // namespace kr
