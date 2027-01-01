// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// All lengths are micrometres, in footprint coordinates (+Y down). Polygons
// close implicitly. Pad-local polygons and the drill share the origin.
using FabPolygon = std::vector<Vec2>;
// Four equal 45 degree cuts. The bevel is the length removed from each adjacent edge.
FabPolygon chamfer_polygon(double width, double height, double bevel);
enum class FabFace { Front, Back };
enum class FabPadShape { Circle, Oval, Rect, RoundRect, CustomPoly };

struct FabThermal {
    int count = 4;
    double width = 200;
    int angle_deg = 45;
};

struct FabLand {
    FabPadShape shape = FabPadShape::Circle;
    Vec2 size{1500, 1500};  // For custom copper this is the circular anchor.
    double corner_radius = 0;
    FabPolygon polygon;
    double antipad_clearance = 200;
    std::optional<FabThermal> thermal;
    bool remove_if_unconnected = false;  // Internal planes only.
};

struct FabHole {
    double drill = 0;
    double finished = 0;
    double tolerance = 0;  // Symmetric finished diameter tolerance.
    double min_barrel = 0; // Radial copper thickness, zero for NPTH.
};

enum class FabCut { Countersink, Counterbore, Backspotface };
struct FabRecess {
    FabCut kind = FabCut::Countersink;
    FabFace face = FabFace::Front;
    double diameter = 0;
    double depth = 0;  // Axial. Must agree with the included cone angle for CSK.
    int angle_deg = 0; // Zero for a flat bottom.
    double tolerance = 0;  // Axial depth tolerance.
    double copper_keepout = 250;  // Radial clearance beyond major diameter.
};

struct FabBackdrill {
    FabFace face = FabFace::Back;
    int stop_layer = 1;  // Index of first retained copper.
    double diameter = 0;
    double residual_stub = 0;
};

enum class FabPasteStyle { WindowPane, HomePlate };
struct FabPaste {
    FabPasteStyle style = FabPasteStyle::WindowPane;
    int columns = 1, rows = 1;
    double coverage = 0.65;
    double min_web = 100;
    bool toe_left = false; // Home plate points toward the toe.
};

struct FabPadstack {
    Vec2 at;
    // Indices follow copper_z from front to back. One outer land for SMD,
    // every layer for plated holes, no lands for mechanical holes.
    std::map<int, FabLand> lands;
    std::optional<FabHole> hole;
    std::vector<FabRecess> recesses;
    std::optional<FabBackdrill> backdrill;
    bool press_fit = false;
    std::optional<double> castellation_mask_pullback;
    std::optional<FabPaste> paste;
    // Explicit openings replace the default mask or generated paste on that face.
    std::map<FabFace, std::vector<FabPolygon>> mask_openings, paste_openings;
};

struct FabSegment {
    Vec2 start, end;
};

// Distance intervals along the span, measured from its start. Both faces
// must cover the whole plated edge without a break.
struct FabWrapStrip {
    double from = 0, to = 0, width = 0;
};
struct FabEdgePlating {
    FabSegment span;
    std::vector<FabWrapStrip> front, back;
};

struct FabPadstackRules {
    double min_wall = 200, min_recess_clearance = 200;
    double max_press_fit_tolerance = 50, min_press_fit_barrel = 25, min_hole_web = 250;
    double min_collar = 150, min_pitch = 1270, min_mask_pullback = 75;
    double min_edge_pullback = 250, min_wrap_width = 200;
};

struct FabPadstackLibrary {
    std::string name;
    std::vector<double> copper_z{0, 1600};  // First depth 0, last is board thickness.
    std::map<std::string, FabPadstack> pads;
    FabPolygon outline;
    std::vector<FabSegment> tabs_and_cutouts;
    std::vector<FabEdgePlating> edge_plating;
    FabPadstackRules rules;
    bool mirrored = false; // Reflect X and swap faces and layer order on output.
};

struct FabPadstackIssue {
    std::string subject, code;
    bool operator==(const FabPadstackIssue&) const = default;
};

class FabPadstackAuditor {
public:
    static std::vector<FabPadstackIssue> audit(const FabPadstackLibrary& library);
};

struct FabPadstackExport {
    std::string footprint, manifest_json, secondary_drills_csv;
    std::string edge_clearance_rule; // Optional board rule for the plated copper group only.
    std::string ipc2581_attributes, gerber_x2_attributes;
    std::vector<std::string> callouts, cam_losses;
    bool operator==(const FabPadstackExport&) const = default;
};

class FabPadstackEmitter {
public:
    // Throws std::invalid_argument on any audit error. Always deliver the
    // manifest and drill schedule with the footprint and CAM attributes.
    static FabPadstackExport emit(const FabPadstackLibrary& library);
};

}  // namespace kr
