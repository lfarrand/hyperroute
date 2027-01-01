// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room reader for native Altium Designer binary .PcbDoc files and
// optional .PrjPcb project variant files (Plan item 165).
//
// Coordinates and lengths are converted once into micrometres (um) in the
// board frame (Y up, board origin subtracted once). Native records stay
// intact beside the kr::Board routing projection.

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/input_facts.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// Microsoft Compound File Binary (CFB / OLE2) container
// ---------------------------------------------------------------------------

struct AltiumCfbEntry {
    std::string path;
    std::uint64_t size = 0;
    bool is_storage = false;
};

struct AltiumCfbArchive {
    std::uint16_t major_version = 0;
    std::uint16_t minor_version = 0;
    std::size_t sector_size = 0;
    std::size_t mini_sector_size = 0;
    std::vector<AltiumCfbEntry> entries;
    std::map<std::string, std::string> streams;

    const std::string* find_stream(std::string_view path) const;
};

// Decode a Compound File Binary archive after checking header, FAT, DIFAT,
// MiniFAT, directory cycles, bounds and budget before stream expansion.
AltiumCfbArchive read_altium_cfb(std::string_view bytes, InputBudget budget = {});

// ---------------------------------------------------------------------------
// Native Altium .PcbDoc data model
// ---------------------------------------------------------------------------

enum class AltiumStackPlyKind {
    Copper,
    InternalPlane,
    Core,
    Prepreg,
    Dielectric,
    SolderMask,
};

struct AltiumStackPly {
    std::string name;
    AltiumStackPlyKind kind = AltiumStackPlyKind::Copper;
    int copper_order = -1;
    std::optional<double> thickness_um;
    std::string material;
    std::optional<double> epsilon_r;
    std::optional<double> loss_tangent;
    std::optional<double> thermal_conductivity_w_mk;
};

struct AltiumNet {
    int index = -1;
    std::string name;
    std::string unique_id;
    std::vector<std::string> classes;
};

struct AltiumClass {
    std::string kind;
    std::string name;
    std::vector<std::string> members;
};

enum class AltiumVariantState {
    Default,
    Fitted,
    NotFitted,
    Alternate,
};

struct AltiumComponent {
    int index = -1;
    std::string designator;
    std::string pattern;
    std::string comment;
    std::string unique_id;
    std::string layer;
    Vec2 pos_um;
    double rotation_deg = 0.0;
    bool locked = false;
    bool fitted = true;
    AltiumVariantState variant_state = AltiumVariantState::Default;
    std::string alternate_part;
    std::map<std::string, std::string> properties;
};

enum class AltiumPadMode {
    Simple,
    TopMiddleBottom,
    FullStack,
};

enum class AltiumPadShapeKind {
    Round,
    Rectangular,
    Octagonal,
    RoundedRectangle,
    Custom,
};

enum class AltiumHoleKind {
    Round,
    Square,
    Slot,
};

struct AltiumPadLayerGeom {
    std::string layer;
    AltiumPadShapeKind shape = AltiumPadShapeKind::Round;
    double x_size_um = 0.0;
    double y_size_um = 0.0;
    Vec2 offset_um;
    double corner_radius_pct = 0.0;
    // Board-frame custom copper vertices after single origin/mirror/rotation transform.
    std::vector<Vec2> custom_outline_um;
    std::vector<std::vector<Vec2>> custom_holes_um;
};

struct AltiumPad {
    int index = -1;
    std::string designator;
    std::string component;
    int component_index = -1;
    std::string net;
    int net_index = -1;
    std::string layer;
    std::string unique_id;
    Vec2 pos_um;
    double rotation_deg = 0.0;
    bool mirrored = false;
    bool plated = true;
    bool locked = false;
    AltiumPadMode mode = AltiumPadMode::Simple;
    AltiumHoleKind hole_kind = AltiumHoleKind::Round;
    double hole_size_um = 0.0;
    double slot_length_um = 0.0;
    double slot_rotation_deg = 0.0;
    std::vector<AltiumPadLayerGeom> layer_shapes;
};

struct AltiumTrack {
    int index = -1;
    std::string layer;
    std::string net;
    int net_index = -1;
    std::string unique_id;
    Vec2 start_um;
    Vec2 end_um;
    double width_um = 0.0;
    bool locked = false;
    bool keepout = false;
};

struct AltiumArc {
    int index = -1;
    std::string layer;
    std::string net;
    int net_index = -1;
    std::string unique_id;
    Vec2 center_um;
    double radius_um = 0.0;
    double start_angle_deg = 0.0;
    double end_angle_deg = 0.0;
    double width_um = 0.0;
    bool locked = false;
    bool keepout = false;
};

struct AltiumVia {
    int index = -1;
    std::string net;
    int net_index = -1;
    std::string unique_id;
    Vec2 pos_um;
    double diameter_um = 0.0;
    double hole_size_um = 0.0;
    std::string from_layer;
    std::string to_layer;
    bool locked = false;
};

enum class AltiumRegionKind {
    Copper,
    Cutout,
    Cavity,
    BoardCutout,
    Keepout,
};

struct AltiumRegion {
    int index = -1;
    AltiumRegionKind kind = AltiumRegionKind::Copper;
    std::string layer;
    std::string net;
    int net_index = -1;
    int polygon_index = -1;
    std::string unique_id;
    bool is_split_plane = false;
    bool is_teardrop = false;
    bool locked = false;
    std::string keepout_restrictions;
    std::vector<Vec2> outline_um;
    std::vector<std::vector<Vec2>> voids_um;
};

struct AltiumPolygon {
    int index = -1;
    std::string name;
    std::string layer;
    std::string net;
    int net_index = -1;
    std::string unique_id;
    int pour_order = 0;
    bool locked = false;
    bool metadata_poured = false;
    // True only when Regions6 contains actual poured copper linked to this polygon.
    bool has_actual_fill = false;
    std::vector<Vec2> boundary_um;
};

struct AltiumRule {
    int index = -1;
    std::string name;
    std::string kind;
    std::string unique_id;
    int priority = 1;
    bool enabled = true;
    std::string scope1;
    std::string scope2;
    bool supported = true;
    std::string unsupported_reason;
    std::optional<double> gap_um;
    std::optional<double> min_width_um;
    std::optional<double> pref_width_um;
    std::optional<double> max_width_um;
    std::optional<double> via_diameter_um;
    std::optional<double> via_hole_um;
    std::map<std::string, std::string> raw_params;
};

struct AltiumBoard {
    std::string file_header;
    std::string file_version;
    Vec2 origin_um;
    std::vector<AltiumStackPly> stack_plies;
    std::vector<std::string> copper_layers;
    std::vector<std::vector<Vec2>> outlines_um;
    std::vector<std::vector<Vec2>> cutouts_um;
    std::vector<AltiumNet> nets;
    std::vector<AltiumClass> classes;
    std::vector<AltiumComponent> components;
    std::vector<AltiumPad> pads;
    std::vector<AltiumTrack> tracks;
    std::vector<AltiumArc> arcs;
    std::vector<AltiumVia> vias;
    std::vector<AltiumPolygon> polygons;
    std::vector<AltiumRegion> regions;
    std::vector<AltiumRule> rules;
    std::string project_name;
    std::string selected_board_path;
    std::string selected_variant;
    std::vector<std::string> available_variants;
    std::vector<std::string> diagnostics;
};

// ---------------------------------------------------------------------------
// .PrjPcb project and assembly variant model
// ---------------------------------------------------------------------------

struct AltiumVariation {
    std::string designator;
    std::string unique_id;
    int kind = 0;  // 0 = fitted, 1 = not fitted (DNP), 2 = alternate part
    std::string alternate_part;
    std::map<std::string, std::string> param_overrides;
};

struct AltiumProjectVariant {
    std::string name;
    std::string unique_id;
    std::vector<AltiumVariation> variations;
};

struct AltiumProject {
    std::string name;
    std::vector<std::string> pcb_documents;
    std::vector<AltiumProjectVariant> variants;
};

struct AltiumProjectOptions {
    std::string board_path;  // Required when .PrjPcb lists more than one .PcbDoc.
    std::string variant;     // Optional explicit variant name or unique ID.
    InputBudget budget{};
};

// Normalize and validate a project-relative path. Reject absolute paths,
// drive prefixes, NUL bytes, and parent-directory escapes ("..").
std::string validate_altium_relative_path(std::string_view rel_path);

// Resolve a project-relative path inside project_root and reject any symlink
// or lexical escape outside project_root.
std::filesystem::path resolve_altium_confined_path(const std::filesystem::path& project_root,
                                                   std::string_view rel_path);

// Parse an Altium .PrjPcb INI file.
AltiumProject parse_altium_project(std::string_view prjpcb_text, std::string name = {});

// Select one .PcbDoc relative path from a parsed .PrjPcb. Refuses ambiguous
// multi-board projects unless explicit_board_path names a listed board.
std::string resolve_altium_project_board(const AltiumProject& project,
                                         std::string_view explicit_board_path);

// Decode a binary .PcbDoc container directly into native Altium records.
AltiumBoard read_altium_pcbdoc(std::string_view bytes, InputBudget budget = {});

}  // namespace kr
