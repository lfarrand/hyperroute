// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace kr {

struct NailboardPoint { double x = 0, y = 0; };
struct NailboardPoint3 { double x = 0, y = 0, z = 0; };

enum class NailboardKind { connector, breakout, splice, grommet, clamp };

struct NailboardNode {
    std::string id;
    NailboardKind kind = NailboardKind::connector;
    double orientation_deg = 0;  // Clockwise from sheet +X, viewed from the front.
    double holder_radius_mm = 4;
};

struct NailboardEnd {
    std::string node, pin, terminal;
    double strip_mm = 0, crimp_mm = 0;
};

// One physical cut per ID. Terminate separate cuts at a splice.
struct NailboardWire {
    std::string id;
    NailboardEnd from, to;
    int awg = 0;
    std::string color, insulation;
    double od_mm = 0, service_loop_mm = 0;
    std::string splice_id;
};

struct NailboardBundle {
    std::string id, from, to;
    std::vector<NailboardPoint3> path_mm;  // Ordered from -> to. Each leg must be positive.
    std::vector<std::string> wire_ids;
    double min_radius_mm = 0;
    std::string covering;
    double wall_mm = 0;
    std::optional<double> length_mm;  // Optional cross-check against the polyline.
    bool cut_at_to = false;           // Duplicate this station on the board to open a cycle.
};

struct NailboardJob {
    std::vector<NailboardNode> nodes;
    std::vector<NailboardBundle> bundles;
    std::vector<NailboardWire> wires;
    double width_mm = 1200, height_mm = 800;
    bool allow_folds = true;
    double tile_width_mm = 0, tile_height_mm = 0;  // Both zero disables tiling.
    std::string title = "Harness formboard", units = "mm";
    double scale = 1;
};

struct NailboardPeg {
    std::string id, kind;
    NailboardPoint at;
    double orientation_deg = 0, holder_radius_mm = 0;
};

struct NailboardRun {
    std::string id, from, to;
    double length_mm = 0, od_mm = 0;
    // Straight: two points. Fold: start, tangent, opposite tangent, end.
    // The middle pair bounds a true semicircle. Coordinates are mm, Y down.
    std::vector<NailboardPoint> points;
    double fold_radius_mm = 0;
    bool clockwise = false;
};

struct NailboardCut {
    NailboardWire wire;
    double routed_bundle_length_mm = 0, connector_strip_allowance_mm = 0;
    double crimp_allowance_mm = 0, total_cut_length_mm = 0;
};

struct NailboardCavity {
    std::string connector, pin, wire_id, terminal;
};

struct NailboardTile {
    NailboardPoint origin_mm;  // Position of the top-left registration cross on the master.
    std::string svg;
};

struct NailboardDrawing {
    std::vector<NailboardRun> runs;
    std::vector<NailboardPeg> pegs;
    std::vector<NailboardCut> cuts;
    std::vector<NailboardCavity> cavities;
    std::string svg, dxf, json;
    std::vector<NailboardTile> tiles;
};

class HarnessNailboardGenerator {
public:
    // Throws std::invalid_argument on ambiguous geometry, invalid wiring or no safe fit.
    static NailboardDrawing generate(const NailboardJob& job);
};

}  // namespace kr
