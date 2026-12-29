// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the exact pad copper of the board verifier (audit_report.cpp), the reader of the board
// outline (outline_shapes.cpp) and the fabrication limit checks that use both.

#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/fab_profile_audit.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::detail {

// Solid copper for standard pads and supported custom primitives. An empty
// result means that the caller cannot establish a contact from this pad.
std::vector<Shape> checked_pad_copper(const KiCadPad& pad, const KiCadSExpr* node);

struct ExactPadGeom {
    const KiCadPad* pad = nullptr;
    std::vector<Shape> shapes;
    Box bbox;
    bool unverified = false;
};
std::map<const KiCadPad*, ExactPadGeom> exact_pad_geometry(const KiCadPcb& pcb);
bool on_copper_layer(const KiCadSExpr& node);
// Return false for a drawing that has no exact representation.
bool copper_graphic_shapes(const KiCadSExpr& item, const KiCadFootprint* fp, std::vector<Shape>& shapes);

// The copper of a trapezoid pad in the board frame. As in KiCad, the first number of rect_delta makes the left side
// longer (-X) and the second number makes the bottom side longer (+Y). `pad_node` can be null.
Shape trapezoid_pad_shape(const KiCadPad& pad, const KiCadSExpr* pad_node);

// A line, or an arc through `mid`.
struct BoardEdge {
    Vec2 a, b;
    std::optional<Vec2> mid;
    bool curve = false;  // a chord of a Bezier curve
    // The directions at the two ends. An arc gives its tangents, so a smooth join has no corner.
    Vec2 incoming() const { return mid ? tangent(a) : b - a; }
    Vec2 outgoing() const { return mid ? tangent(b) : b - a; }

private:
    Vec2 tangent(Vec2 point) const;
};

// KiCad coordinates have nanometer resolution.
inline std::pair<double, double> outline_key(Vec2 v) { return {std::round(v.x * 1000), std::round(v.y * 1000)}; }

// One drawing, with exact lines and arcs in the caller's coordinate frame.
struct OutlineShape {
    enum class Kind {
        NotEdge,      // another layer, or an item that KiCad does not use as a board edge
        Unsupported,  // a shape that the reader cannot use: the caller must report it
        Open,         // one line or one arc
        Closed,       // a rectangle or a polygon
        Circle,       // two half circles, with center and radius_um
        Curve         // a Bezier curve: `control` is set and `edges` is empty
    };
    Kind kind = Kind::NotEdge;
    std::vector<BoardEdge> edges;
    std::array<Vec2, 4> control;
    Vec2 center;
    double radius_um = 0.0;
    Box box;  // of the control points or the polygon points, empty if they are not known
};
// The board outline uses Edge.Cuts. The row check selects the fabrication layer.
OutlineShape read_outline_shape(const KiCadSExpr& node, const std::function<Vec2(Vec2)>& world,
                                std::string_view drawing_layer = "Edge.Cuts");

// An arc of an old file, with a center and an angle. The placer and the row check can read it.
bool is_old_arc(const KiCadSExpr& node);

// Points on a Bezier curve. The largest distance from a chord to the curve is error_um, which is at
// most max_error_um unless the curve needs more than kMaxArcChords chords.
std::vector<Vec2> curve_points(const std::array<Vec2, 4>& control, double max_error_um, double& error_um);

// The edges of the board and of its footprints. `skipped` gets the box of each shape that the reader
// does not support. Set curve_error_um to get the chords of the curves; with 0 they are in `skipped`.
std::vector<BoardEdge> board_edges(const KiCadPcb& pcb, std::vector<Box>& skipped, double curve_error_um = 0.0);

// Closed Edge.Cuts contours for the density audit. Empty if any part is missing.
std::vector<std::vector<Vec2>> density_contours(const KiCadPcb& pcb);

// The board edge for the pair router, the pair tuner and the length matcher.
struct EdgeSegment {
    Vec2 a, b;
    double half_stroke_um = 0.0;  // half of the line width plus the error of the chord
    Box bbox;
};
struct EdgeCuts {
    std::vector<EdgeSegment> segments;
    std::vector<Vec2> outline;  // the largest closed polygon, empty if there is none
    std::vector<std::string> notes;
};
EdgeCuts read_edge_cuts(const KiCadPcb& pcb);
// The segments of one shape. Together with half_stroke_um they enclose its arcs and curves.
std::vector<EdgeSegment> outline_segments(const OutlineShape& shape, double half_stroke_um);

// One message if there are shapes that the reader does not support.
std::vector<std::string> outline_notes(const std::vector<Box>& skipped);
// The same message for a complete board, for the terminal.
std::vector<std::string> outline_warnings(const KiCadPcb& pcb, bool reads_old_arcs = false);

// Points midway across the closest gap, using chords for the location only.
std::vector<Vec2> trace_gap_probes(const KiCadSegment& a, const KiCadArc* arc_a,
                                   const KiCadSegment& b, const KiCadArc* arc_b);

// The smallest distance from the copper of an arc to a solid shape, 0 if they touch.
double arc_shape_gap(const KiCadArc& arc, const Shape& shape);

inline constexpr const char* kNoRingLimit = "The source of the profile gives no ring limit for a board with 1 copper layer";
// Compare track width, copper spacing, via ring and edge distance with the profile (plan item 329).
void check_board_copper_limits(const KiCadPcb& pcb, const FabCapabilityProfile& profile, FabProfileAuditReport& report);

}  // namespace kr::detail
