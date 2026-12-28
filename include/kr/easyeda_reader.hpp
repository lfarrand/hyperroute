// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room offline reader for EasyEDA Standard PCB JSON documents (Plan item 493).
//
// Coordinates in EasyEDA Standard are stored in units of 10 mil (0.254 mm = 254.0 um)
// with Y pointing down. The reader identifies the document type before conversion,
// rejects EasyEDA Pro projects and schematic documents, resolves only local embedded
// package geometry without any network access, reports unknown shapes, unresolved
// remote library references and missing design rules explicitly, and permits
// inspection only until the common Item 164 input contract confirms routing eligibility.

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/board_input.hpp"
#include "kr/geometry.hpp"
#include "kr/input_facts.hpp"

namespace kr {

// Exact EasyEDA Standard coordinate scale: 1 unit = 10 mil = 0.254 mm = 254.0 um.
inline constexpr double kEasyEdaUnitUm = 254.0;
// Three-decimal EasyEDA Standard precision: 0.001 unit = 0.01 mil = 0.254 um.
inline constexpr double kEasyEdaPrecisionUm = 0.254;

enum class EasyEdaDocumentKind {
    StandardPcb,
    ProProject,
    Schematic,
    FootprintLibrary,
    Unknown,
    MalformedJson,
};

const char* easyeda_document_name(EasyEdaDocumentKind kind);

struct EasyEdaDocumentCheck {
    EasyEdaDocumentKind kind = EasyEdaDocumentKind::Unknown;
    std::string doc_type;
    std::string editor_version;
    std::string reason;
};

// Identify an EasyEDA document before any geometry conversion.
// Accepts only EasyEDA Standard PCB JSON (docType "3"). Rejects EasyEDA Pro archives
// and JSON, schematic documents, symbol/footprint libraries, and malformed JSON.
EasyEdaDocumentCheck identify_easyeda_document(std::string_view bytes);

struct EasyEdaLayer {
    int id = 0;
    std::string source_name;
    std::string canonical_name;
    bool visible = false;
    bool configured = false;
    bool is_copper = false;
    bool is_plane = false;
    int copper_index = -1;  // 0 = F.Cu, 1..N-2 = In*.Cu, N-1 = B.Cu, -1 = non-copper
};

struct EasyEdaComponent {
    std::string designator;
    std::string value;
    std::string package;
    std::string g_id;
    std::string package_uuid;
    std::string remote_reference;
    std::string layer;  // "F.Cu" or "B.Cu"
    Vec2 pos_src_um{};  // Y-down EasyEDA source frame after origin subtraction
    Vec2 pos_um{};      // Y-up canonical board frame
    double rotation_deg = 0.0;
    bool mirrored = false;
    bool locked = false;
    bool resolved = true;
    std::map<std::string, std::string> attributes;
};

enum class EasyEdaPadShape {
    Ellipse,
    Rect,
    Oval,
    Polygon,
};

struct EasyEdaPad {
    std::string component;
    std::string number;
    std::string net;
    std::string g_id;
    int layer_id = 0;
    std::vector<std::string> copper_layers;
    EasyEdaPadShape shape = EasyEdaPadShape::Rect;
    Vec2 pos_src_um{};  // Y-down source frame
    Vec2 pos_um{};      // Y-up board frame
    double width_um = 0.0;
    double height_um = 0.0;
    double rotation_deg = 0.0;
    double hole_radius_um = 0.0;
    double hole_length_um = 0.0;
    bool is_slot = false;
    Vec2 slot_start_um{};  // Y-up board frame centerline start (when is_slot)
    Vec2 slot_end_um{};    // Y-up board frame centerline end (when is_slot)
    bool plated = true;
    bool mirrored = false;
    bool locked = false;
    std::vector<Vec2> polygon_um;  // Y-up board frame vertices (when Polygon)
};

struct EasyEdaHole {
    std::string component;
    std::string g_id;
    Vec2 pos_src_um{};
    Vec2 pos_um{};
    double radius_um = 0.0;
    bool locked = false;
};

struct EasyEdaTrack {
    std::string net;
    std::string g_id;
    int layer_id = 0;
    std::string layer;
    double width_um = 0.0;
    std::vector<Vec2> pts_um;  // Y-up board frame
    bool locked = false;
};

struct EasyEdaArc {
    std::string net;
    std::string g_id;
    int layer_id = 0;
    std::string layer;
    double width_um = 0.0;
    Vec2 start_um{};
    Vec2 end_um{};
    Vec2 center_um{};
    double radius_um = 0.0;
    std::vector<Vec2> chord_pts_um;  // Y-up board frame chords (<= kArcChordErrorUm)
    bool locked = false;
};

struct EasyEdaVia {
    std::string net;
    std::string g_id;
    Vec2 pos_src_um{};
    Vec2 pos_um{};
    double diameter_um = 0.0;
    double drill_um = 0.0;
    bool locked = false;
};

struct EasyEdaPour {
    std::string net;
    std::string g_id;
    int layer_id = 0;
    std::string layer;
    double clearance_um = 0.0;
    std::string fill_style;
    bool has_actual_fill = false;
    bool locked = false;
    std::vector<Vec2> outline_um;                  // Y-up board frame
    std::vector<std::vector<Vec2>> cutouts_um;     // attached plane cutout windows
    std::vector<std::vector<Vec2>> filled_polys_um;
};

enum class EasyEdaRegionKind {
    CopperSolid,
    PlaneCutout,
    BoardCutout,
    Keepout,
};

struct EasyEdaRegion {
    EasyEdaRegionKind kind = EasyEdaRegionKind::CopperSolid;
    std::string net;
    std::string g_id;
    int layer_id = 0;
    std::string layer;
    bool locked = false;
    std::vector<Vec2> outline_um;  // Y-up board frame
};

struct EasyEdaUnknownShape {
    std::string command;
    std::string g_id;
    std::string owner_id;
    std::string raw_preview;
};

struct EasyEdaUnresolvedPart {
    std::string designator;
    std::string g_id;
    std::string package;
    std::string remote_reference;
    std::string reason;
};

struct EasyEdaRuleSet {
    bool present = false;
    std::optional<double> track_width_um;
    std::optional<double> clearance_um;
    std::optional<double> via_diameter_um;
    std::optional<double> via_drill_um;
    std::vector<std::string> missing_rules;
    std::vector<std::string> unsupported_rules;
};

struct EasyEdaBoard {
    EasyEdaDocumentCheck doc_check;
    std::string title;
    std::string display_unit;
    Vec2 origin_raw{};  // raw canvas origin in EasyEDA 10-mil units
    std::vector<EasyEdaLayer> layers;
    std::vector<std::string> copper_layers;
    std::vector<std::vector<Vec2>> outlines_um;
    std::vector<std::vector<Vec2>> board_cutouts_um;
    std::vector<EasyEdaComponent> components;
    std::vector<EasyEdaPad> pads;
    std::vector<EasyEdaHole> holes;
    std::vector<EasyEdaTrack> tracks;
    std::vector<EasyEdaArc> arcs;
    std::vector<EasyEdaVia> vias;
    std::vector<EasyEdaPour> pours;
    std::vector<EasyEdaRegion> regions;
    EasyEdaRuleSet rules;
    std::vector<EasyEdaUnknownShape> unknown_shapes;
    std::vector<EasyEdaUnresolvedPart> unresolved_parts;
    std::size_t non_copper_primitives = 0;
    std::vector<std::string> diagnostics;
};

struct EasyEdaInput {
    Board board;
    EasyEdaBoard records;
    std::vector<InputPad> reference_pads() const;
};

// Read an EasyEDA Standard PCB JSON document completely offline (zero network access).
// Populates Item 164 InputFacts and keeps full native records alongside kr::Board.
EasyEdaInput read_easyeda_input(std::string_view bytes, std::string source, InputBudget budget = {});

// Read an EasyEDA Standard PCB JSON document from a local file path (zero network access).
EasyEdaInput read_easyeda_file(const std::filesystem::path& path, InputBudget budget = {});

// Deterministic JSON inspection summary listing extracted geometry, unknown shapes,
// unresolved remote library references, missing rules, and Item 164 operation eligibility.
std::string format_easyeda_inspection_json(const EasyEdaInput& input);

}  // namespace kr
