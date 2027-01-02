// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room placement board I/O, part classification (on_board / off_board / locked),
// basic placement legality validation, and lossless .kicad_pcb pose/side write-back
// (plan item 42, decision 35, item 36 semantics).
//
// Conventions:
//  * All lengths and board coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down, i.e. KiCad millimetres * 1000.0).
//  * Angles are in degrees (KiCad board-frame convention: CCW on screen, +X -> -Y).
//  * Lossless write-back edits only the exact byte spans of affected footprint
//    pose, layer, pad, graphic, and text sub-expressions; all other bytes
//    (comments, UUIDs, groups, properties, sheet paths, formatting) stay verbatim.

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/channel_arrays.hpp"
#include "kr/geometry.hpp"
#include "kr/operating_power.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// Placement mode, side, and classification enums
// ---------------------------------------------------------------------------

enum class PlacementMode {
    Off,
    Missing,
    All,
};

const char* placement_mode_to_string(PlacementMode mode);
std::optional<PlacementMode> parse_placement_mode(std::string_view text);

enum class PlacementSide {
    Front,
    Back,
};

const char* placement_side_to_string(PlacementSide side);
std::optional<PlacementSide> parse_placement_side(std::string_view text);

enum class PlacementClass {
    OnBoard,
    OffBoard,
    LockedOnBoard,
    LockedOffBoard,
};

const char* placement_class_to_string(PlacementClass cls);

// ---------------------------------------------------------------------------
// Rich placement board model
// ---------------------------------------------------------------------------

struct PlacementPad {
    std::string pad_number;
    std::string uuid;
    std::string net_name;
    int net_id = -1;
    std::string pad_type;                   // "smd", "thru_hole", "np_thru_hole", "connect"
    std::string pad_shape;                  // "circle", "rect", "oval", "roundrect", "trapezoid", "custom"
    Vec2 position_um;                       // board world position (um, KiCad Y-down)
    Vec2 local_position_um;                 // footprint-local position (um)
    double rotation_deg = 0.0;              // board-frame pad rotation in degrees
    Vec2 size_um;
    double drill_um = 0.0;
    std::optional<int> zone_connect;
    std::optional<double> clearance_um;
    std::optional<double> solder_mask_margin_um;
    std::string pad_property;               // e.g. "pad_prop_fiducial_glob", "pad_prop_fiducial_loc"
    std::vector<std::string> copper_layers;
    std::vector<std::string> mask_layers;
    bool has_layer_list = false;            // the file names the layers, so an empty copper_layers means no copper
    std::string pin_type;
    std::vector<Shape> copper_shapes_world; // world-space copper shape(s)
    bool copper_bounds_complete = true;

    bool exposed = false;

    bool has_copper() const { return !copper_layers.empty() && pad_type != "np_thru_hole"; }
};

struct PlacementCourtyard {
    std::string layer;                              // "F.CrtYd" or "B.CrtYd"
    std::vector<Shape> shapes_world;                // closed polygons, circles, or fallback shapes
    std::vector<std::vector<Vec2>> polygons_world;  // extracted closed polygon rings
    Box bbox_um;                                    // union bounding box of courtyard primitives
    double line_width_um = 0.0;                     // widest line of the drawing
    // A closed mark can coexist with an open outline. Keep the unmatched strokes
    // separate so the panel audit can use their bounds without changing other checks.
    std::vector<std::vector<Vec2>> open_polylines_world;

    bool empty() const { return shapes_world.empty() && polygons_world.empty() && bbox_um.empty(); }
};

struct PlacementPart {
    std::string reference;
    std::string value;
    std::string footprint;                  // library id, e.g. "Resistor_SMD:R_0603_1608Metric"
    std::string uuid;
    double x_um = 0.0;
    double y_um = 0.0;
    double angle_deg = 0.0;
    PlacementSide side = PlacementSide::Front;
    bool locked = false;

    std::vector<PlacementPad> pads;
    PlacementCourtyard front_courtyard;     // F.CrtYd
    PlacementCourtyard back_courtyard;      // B.CrtYd

    // Standard text fields and hierarchy metadata
    std::string datasheet;
    std::string mpn;
    std::string sheetname;
    std::string sheetfile;
    std::string sheet_path;                 // schematic sheet path from (path "...")
    std::map<std::string, std::string> fields;
    FootprintPower operating_power;

    // KiCad (group ...) memberships containing this footprint's UUID
    std::vector<std::string> group_ids;
    std::vector<std::string> group_names;
    std::vector<std::string> component_classes;  // classes in the board file

    std::size_t top_level_index = 0;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;

    Box local_body_um;              // Fabrication outline in footprint coordinates (KiCad Y-down).
    PlacementCourtyard body_world;  // World-space fabrication outline (F.Fab / B.Fab).

    const PlacementCourtyard& active_courtyard() const {
        return side == PlacementSide::Front ? front_courtyard : back_courtyard;
    }

    const PlacementCourtyard& assembly_envelope() const {
        const auto& cy = active_courtyard();
        return !cy.empty() ? cy : body_world;
    }
};

// Identify mechanical mounting-hole pads in the extracted placement model.
bool is_mounting_hole_placement_pad(const PlacementPart& part,
                                    const PlacementPad& pad,
                                    double min_drill_um = 2000.0);

// Identify board-level global fiducials (excluding IC-local pad_prop_fiducial_loc marks).
bool is_global_fiducial_placement_part(const PlacementPart& part);

struct PlacementGroup {
    std::string name;
    std::string uuid;
    std::vector<std::string> member_uuids;
    std::vector<std::string> member_refs;
    bool locked = false;
};

// ---------------------------------------------------------------------------
// Placement rule area source types (KiCad 10)
// ---------------------------------------------------------------------------

enum class PlacementRuleAreaSource {
    None,
    Sheet,
    ComponentClass,
    Group,
};

const char* placement_rule_area_source_name(PlacementRuleAreaSource source);

// True if `part_sheet` is `area_sheet` or one of its child sheets.
bool sheet_matches_or_child(std::string_view area_sheet, std::string_view part_sheet);

struct PlacementKeepout {
    std::string name;
    std::string uuid;
    std::vector<std::string> layers;
    bool forbid_footprints = false;
    bool forbid_tracks = false;
    bool forbid_vias = false;
    bool forbid_pads = false;
    bool forbid_copperpour = false;
    bool is_placement_rule_area = false;
    PlacementRuleAreaSource placement_source_type = PlacementRuleAreaSource::None;
    int owner_index = -1;  // Index in PlacementBoard::parts. A board zone has no owner.
    std::string placement_source;
    std::string placement_sheetname;
    std::string placement_component_class;
    std::string placement_group;
    std::vector<Vec2> outline_um;
    std::vector<std::vector<Vec2>> cutouts_um;
    Box bbox_um;

    bool applies_to_side(PlacementSide side) const;
    bool matches_placement_part(const PlacementPart& part) const;
};

struct PlacementCopperLayerThickness {
    std::string layer_name;
    int copper_order = -1;
    std::optional<double> thickness_um;     // from KiCadStackup; nullopt if absent
};

struct PlacementBoard {
    int format_version = 0;
    std::vector<std::vector<Vec2>> outlines;  // outer board outline polygon(s) (um, KiCad Y-down)
    std::vector<Shape> cutouts;               // interior cut-outs subtracted from outlines
    double edge_line_width_um = 0.0;          // widest line on Edge.Cuts
    std::vector<PlacementPart> parts;
    std::vector<PlacementGroup> groups;
    std::vector<PlacementKeepout> keepouts;
    std::vector<PlacementCopperLayerThickness> copper_thicknesses;
    std::vector<std::string> warnings;

    bool has_outline() const { return !outlines.empty(); }
    Box outline_bbox() const;
    bool inside_outline(Vec2 p) const;
    std::set<std::string> locked_group_members() const;
    const PlacementPart* find_part(std::string_view ref) const;
    const PlacementPart* find_part_by_uuid(std::string_view uuid) const;
    std::optional<double> copper_thickness_um(std::string_view layer_name) const;
};

// Extract the rich placement model from a parsed KiCadPcb or raw .kicad_pcb text.
PlacementBoard extract_placement_board(const KiCadPcb& pcb);

// Copper primitives followed by the pad anchor, in board coordinates.
std::vector<Shape> extract_pad_copper_shapes(const KiCadPad& pad, const KiCadSExpr* node, bool& bounds_complete);
// True for interior overlap of solid shapes. Edge contact alone does not count.
bool shapes_strictly_overlap(const Shape& s, const Shape& t);
PlacementBoard extract_placement_board_from_text(std::string_view pcb_text);

// ---------------------------------------------------------------------------
// Part classification (Decision 35 + Item 36 semantics)
// ---------------------------------------------------------------------------

struct PlacementPartClassification {
    std::string reference;
    std::string uuid;
    PlacementClass classification = PlacementClass::OnBoard;
    bool movable = false;
    bool has_pads = false;
    std::size_t total_pad_count = 0;
    std::size_t off_board_pad_count = 0;
    std::vector<std::string> off_board_pad_numbers;
    std::string reason;
};

struct PlacementClassificationReport {
    PlacementMode mode = PlacementMode::Off;
    bool ok = true;
    std::string error_code;     // e.g. "no_board_outline"
    std::string error_message;

    std::size_t total_parts = 0;
    std::size_t on_board_count = 0;
    std::size_t off_board_count = 0;
    std::size_t locked_on_board_count = 0;
    std::size_t locked_off_board_count = 0;
    std::size_t movable_count = 0;

    std::vector<std::string> off_board_refs;
    std::vector<std::string> locked_off_board_refs;
    std::vector<std::string> movable_refs;
    std::vector<PlacementPartClassification> parts;

    std::string to_json() const;
};

PlacementClassificationReport classify_placement_parts(const PlacementBoard& board,
                                                       PlacementMode mode);

// ---------------------------------------------------------------------------
// Basic placement legality validation
// ---------------------------------------------------------------------------

enum class PlacementViolationKind {
    NoBoardOutline,
    OutsideBoardOutline,
    FootprintKeepoutCollision,
    CourtyardOverlap,
    CourtyardGap,      // smaller than a custom rule
    EdgeGap,           // smaller than a custom rule
    RuleNotEvaluated,  // The rule has a condition or a value without a result. This is not a pass.
};

const char* placement_violation_kind_to_string(PlacementViolationKind kind);

struct PlacementLegalityViolation {
    PlacementViolationKind kind = PlacementViolationKind::OutsideBoardOutline;
    std::string part_ref;
    std::string part_uuid;
    std::string other_ref;
    std::string other_uuid;
    std::string side;
    std::string detail;
    std::string rule{};  // name of the custom rule
    std::string severity = "error";
};

struct PlacementLegalityReport {
    bool legal = true;
    std::vector<PlacementLegalityViolation> violations;

    // A violation of a rule with `severity warning` is not an error.
    const PlacementLegalityViolation* first_error() const;  // null if there is none
    int error_count() const;
    std::string to_json() const;
};

// Give the rules to also check courtyard_clearance and physical_clearance (plan item 332).
// Set allow_offboard_global_fiducials=true under --fiducials stay for frame-mounted marks.
PlacementLegalityReport check_placement_legality(const PlacementBoard& board,
                                                 const KiCadDesignRules* rules = nullptr,
                                                 bool allow_offboard_global_fiducials = false);

// ---------------------------------------------------------------------------
// Lossless .kicad_pcb pose / rotation / side write-back
// ---------------------------------------------------------------------------

struct PlacementMove {
    std::string ref;        // optional if uuid or footprint_index is set; if both set, both must match
    std::string uuid;       // optional if ref or footprint_index is uniquely matched
    double new_x_um = 0.0;
    double new_y_um = 0.0;
    double new_angle_deg = 0.0;
    PlacementSide new_side = PlacementSide::Front;
    std::optional<std::size_t> footprint_index{};  // optional 0-based index in pcb.footprints for missing/duplicate UUIDs
};

struct PlacementWriteResult {
    bool ok = false;
    std::string pcb_text;          // populated iff ok == true; empty on failure
    std::size_t applied_moves = 0; // footprints whose text was edited
    std::size_t noop_moves = 0;    // moves that matched the current pose exactly
    std::vector<std::string> errors;
};

PlacementWriteResult apply_placement_moves_to_pcb_text(std::string_view pcb_text,
                                                       const std::vector<PlacementMove>& moves);

// Opt-in repeated-channel discovery and floorplan JSON bridge for native KiCad boards (item 195).
std::vector<FloorplanChannelArray> extract_channel_arrays(
    const PlacementBoard& board, const ChannelArrayDiscoverOptions& options = {});
std::string serialize_channel_array_floorplan_json(
    const std::vector<FloorplanChannelArray>& arrays);

}  // namespace kr
