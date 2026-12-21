// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room native Cadence Allegro binary .brd reader and optional Extracta
// tabular supplement reader (plan item 166). Produces a kr::Board populated
// with Item 164 InputFacts and keeps full native Allegro records beside it.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/board_input.hpp"
#include "kr/geometry.hpp"
#include "kr/input_facts.hpp"
#include "kr/via_spans.hpp"

namespace kr {

// Explicit copper layer limit of the native Allegro decoder and router projection.
// Boards above this limit are refused with a named diagnostic, never truncated.
inline constexpr std::size_t kMaxAllegroCopperLayers = 32;

// Clean-room binary container signature ("ALGR") and record type tags.
inline constexpr std::uint32_t kAllegroContainerSignature = 0x414C4752u;
inline constexpr std::uint16_t kAllegroFormatMinor = 1u;
inline constexpr std::size_t kAllegroHeaderBytes = 112u;

enum class AllegroRecordType : std::uint16_t {
    ArcSeg = 0x01,
    Cline = 0x03,
    ClineSeg = 0x04,
    CompInst = 0x07,
    CompDef = 0x09,
    LayerPly = 0x14,
    Net = 0x1B,
    Padstack = 0x1C,
    PadstackLayer = 0x1D,
    Shape = 0x22,
    ShapeVoid = 0x23,
    PinInst = 0x28,
    ViaInst = 0x2A,
    ConstraintSet = 0x30,
    Property = 0x32,
};

enum AllegroRecordFlags : std::uint16_t {
    kAllegroFlagNone = 0,
    kAllegroFlagFixed = 1u << 0,
    kAllegroFlagMirrored = 1u << 1,
    kAllegroFlagUnfitted = 1u << 2,
    kAllegroFlagUnfilled = 1u << 3,
    kAllegroFlagInvertedPlane = 1u << 4,
    kAllegroFlagClockwise = 1u << 5,
    kAllegroFlagUnsupportedRule = 1u << 6,
};

enum AllegroDesignFlags : std::uint32_t {
    kAllegroDesignNone = 0,
    kAllegroDesignYDown = 1u << 0,
    kAllegroDesignHasExternalConstraints = 1u << 1,
};

struct AllegroRevisionInfo {
    std::uint32_t magic = 0;
    const char* release = "";
};

// Explicit list of supported native Allegro binary database revisions.
const std::vector<AllegroRevisionInfo>& supported_allegro_revisions();
const char* allegro_revision_name(std::uint32_t magic);

enum class BrdDialect : std::uint8_t {
    AllegroBinary = 0,
    EagleXml = 1,
    EagleBinary = 2,
    ExtractaText = 3,
    Unknown = 4,
};

const char* brd_dialect_name(BrdDialect dialect);

// Detect .brd dialect strictly from file bytes (never from filename extension).
BrdDialect detect_brd_dialect(std::string_view bytes, std::uint32_t* revision_out = nullptr,
                              bool* big_endian_out = nullptr);

enum class AllegroUnit : std::uint8_t {
    Unknown = 0,
    Mil = 1,
    Mm = 2,
    Micron = 3,
    Cm = 4,
    Inch = 5,
};

const char* allegro_unit_name(AllegroUnit unit);

enum class AllegroPlyKind : std::uint8_t {
    Conductor = 0,
    Plane = 1,
    Dielectric = 2,
    Soldermask = 3,
    Unknown = 255,
};

struct AllegroPly {
    std::uint32_t object_id = 0;
    std::string name;
    AllegroPlyKind kind = AllegroPlyKind::Unknown;
    int copper_index = -1;  // 0..N-1 for Conductor/Plane plies, -1 otherwise
    double thickness_um = 0.0;
    double er = 0.0;
    double conductivity_s_m = 0.0;
    std::string material;
    bool inverted_plane = false;
};

enum class AllegroPadFigure : std::uint8_t {
    None = 0,
    Circle = 1,
    Rect = 2,
    Oblong = 3,
    Octagon = 4,
    Polygon = 5,
};

enum class AllegroDrillPlating : std::uint8_t {
    None = 0,
    Plated = 1,
    Unplated = 2,
};

enum class AllegroHoleShape : std::uint8_t {
    None = 0,
    Circle = 1,
    OvalSlot = 2,
    RectSlot = 3,
};

struct AllegroPadGeom {
    AllegroPadFigure figure = AllegroPadFigure::None;
    double width_um = 0.0;
    double height_um = 0.0;
    Vec2 offset_um{};
    double spoke_width_um = 0.0;
    int spoke_count = 0;
    std::vector<Vec2> polygon_um;
};

struct AllegroPadLayer {
    std::uint32_t object_id = 0;
    int copper_layer = -1;
    std::string layer_name;
    AllegroPadGeom regular;
    AllegroPadGeom thermal;
    AllegroPadGeom antipad;
};

struct AllegroPadstack {
    std::uint32_t object_id = 0;
    std::string name;
    AllegroDrillPlating plating = AllegroDrillPlating::None;
    AllegroHoleShape hole_shape = AllegroHoleShape::None;
    double drill_width_um = 0.0;
    double drill_height_um = 0.0;
    double slot_rotation_deg = 0.0;
    int start_layer = -1;
    int end_layer = -1;
    bool is_via = false;
    ViaKind via_kind = ViaKind::Through;
    std::vector<AllegroPadLayer> layers;
};

struct AllegroProperty {
    std::uint32_t object_id = 0;
    std::string key;
    std::string value;
};

struct AllegroComponentDef {
    std::uint32_t object_id = 0;
    std::string package;
    std::string device_type;
    std::string value;
    std::vector<AllegroProperty> properties;
};

struct AllegroComponent {
    std::uint32_t object_id = 0;
    std::uint32_t def_id = 0;
    std::string refdes;
    std::string package;
    std::string device_type;
    std::string value;
    Vec2 pos_um{};
    double rotation_deg = 0.0;
    bool mirrored = false;
    bool fitted = true;
    bool fixed = false;
    std::vector<AllegroProperty> properties;
};

struct AllegroPin {
    std::uint32_t object_id = 0;
    std::uint32_t comp_id = 0;
    std::uint32_t padstack_id = 0;
    std::uint32_t net_id = 0;
    std::string refdes;
    std::string pin_number;
    std::string padstack_name;
    std::string net_name;
    Vec2 pos_um{};
    double rotation_deg = 0.0;
    bool fixed = false;
};

enum class AllegroConstraintKind : std::uint8_t {
    Physical = 0,
    Spacing = 1,
    SameNet = 2,
    ExternalDcfx = 3,
    Unsupported = 4,
};

struct AllegroConstraintSet {
    std::uint32_t object_id = 0;
    AllegroConstraintKind kind = AllegroConstraintKind::Physical;
    std::string name;
    std::string target_class;
    double min_width_um = 0.0;
    double opt_width_um = 0.0;
    double min_clearance_um = 0.0;
    double plane_clearance_um = 0.0;
    std::string external_ref;
    bool supported = true;
};

struct AllegroNet {
    std::uint32_t object_id = 0;
    std::string name;
    std::string net_class;
    std::uint32_t physical_cset_id = 0;
    std::uint32_t spacing_cset_id = 0;
    std::string physical_cset;
    std::string spacing_cset;
    double width_um = 0.0;
    double clearance_um = 0.0;
    double plane_clearance_um = 0.0;
    bool fixed = false;
    std::vector<AllegroProperty> properties;
};

struct AllegroClineSeg {
    std::uint32_t object_id = 0;
    std::uint32_t cline_id = 0;
    std::uint32_t net_id = 0;
    std::string net_name;
    int copper_layer = -1;
    double width_um = 0.0;
    Vec2 start_um{};
    Vec2 end_um{};
    bool is_arc = false;
    Vec2 center_um{};
    bool clockwise = false;
    bool fixed = false;
};

struct AllegroVia {
    std::uint32_t object_id = 0;
    std::uint32_t net_id = 0;
    std::uint32_t padstack_id = 0;
    std::string net_name;
    std::string padstack_name;
    Vec2 pos_um{};
    int start_layer = -1;
    int end_layer = -1;
    ViaKind kind = ViaKind::Through;
    bool fixed = false;
};

enum class AllegroShapeRole : std::uint8_t {
    BoardOutline = 0,
    BoardCutout = 1,
    CopperDynamic = 2,
    CopperStatic = 3,
    Plane = 4,
    KeepoutAll = 5,
    KeepoutVia = 6,
    KeepoutWire = 7,
};

struct AllegroShapeVoid {
    std::uint32_t object_id = 0;
    std::vector<Vec2> outline_um;
};

struct AllegroShape {
    std::uint32_t object_id = 0;
    AllegroShapeRole role = AllegroShapeRole::CopperDynamic;
    int copper_layer = -1;
    std::uint32_t net_id = 0;
    std::string net_name;
    double clearance_um = 0.0;
    bool filled = true;
    bool fixed = false;
    std::vector<Vec2> outline_um;
    std::vector<AllegroShapeVoid> voids;
};

struct AllegroExternalConstraintRef {
    std::uint32_t object_id = 0;
    std::string reference;
    std::string scope;
};

struct AllegroBoard {
    BrdDialect dialect = BrdDialect::Unknown;
    std::uint32_t revision_magic = 0;
    std::string revision_name;
    bool big_endian = false;
    std::string design_name;
    std::string banner;
    AllegroUnit unit = AllegroUnit::Unknown;
    std::string unit_name;
    std::uint8_t accuracy = 0;
    double dbu_to_um = 0.0;
    Vec2 origin_um{};
    bool y_down = false;
    std::vector<AllegroPly> stackup;
    std::vector<std::string> copper_layers;
    std::vector<AllegroPadstack> padstacks;
    std::vector<AllegroComponentDef> comp_defs;
    std::vector<AllegroComponent> components;
    std::vector<AllegroPin> pins;
    std::vector<AllegroConstraintSet> constraints;
    std::vector<AllegroNet> nets;
    std::vector<AllegroClineSeg> segments;
    std::vector<AllegroVia> vias;
    std::vector<AllegroShape> shapes;
    std::vector<AllegroProperty> properties;
    std::vector<AllegroExternalConstraintRef> external_constraints;
    std::vector<std::string> warnings;
};

// Native Allegro board projection and preserved source records.
struct AllegroInput {
    Board board;
    AllegroBoard records;
    std::vector<InputPad> reference_pads() const;
};

// Decode a native Cadence Allegro binary .brd directly from bytes or file.
// Refusals and unresolved facts are reported through board.input (Item 164)
// with zero partial copper emitted on unreadable or invalid databases.
AllegroInput read_allegro_input(std::string_view bytes, std::string source, InputBudget budget = {});
AllegroInput read_allegro_file(const std::string& path, InputBudget budget = {});

// Optional separate Allegro Extracta ASCII/tabular report supplement.
struct AllegroExtractaView {
    std::string view_name;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
};

struct AllegroExtractaReport {
    std::string source_name;
    std::string sha256;
    std::string unit;
    std::uint8_t accuracy = 0;
    std::vector<std::string> job_headers;
    std::vector<AllegroExtractaView> views;
    std::vector<std::string> warnings;
};

struct AllegroSupplementReport {
    std::string source_name;
    std::string sha256;
    std::string scope;
    std::size_t matched_layers = 0;
    std::size_t matched_padstacks = 0;
    std::size_t matched_components = 0;
    std::size_t matched_pins = 0;
    std::size_t matched_nets = 0;
    std::size_t matched_constraints = 0;
    std::size_t supplied_fields = 0;
    std::vector<InputIssue> conflicts;
    bool clean() const { return conflicts.empty(); }
};

// Parse an Extracta tabular report (J!/A!/S! records separated by "!").
AllegroExtractaReport parse_allegro_extracta(std::string_view text, std::string source);

// Reconcile and apply an Extracta supplement to a decoded native AllegroInput.
// Never replaces native .brd decoding; records the supplement in
// board.input->supplements after application and flags every conflict.
AllegroSupplementReport apply_allegro_extracta_supplement(AllegroInput& input,
                                                          const AllegroExtractaReport& report,
                                                          std::string scope = "extracta-supplement");

}  // namespace kr
