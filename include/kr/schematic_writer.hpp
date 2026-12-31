// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic KiCad 10 schematic writer, lossless editor, netlist extractor,
// and forward/backward PCB synchronizer (plan item 400).
//
// Conventions:
//  * Schematic sheet coordinates are in millimetres (mm), with +X right and +Y down.
//  * Library symbol local coordinates are in millimetres (mm), with +X right and +Y up.
//  * Output uses KiCad 10.0.9 schema version 20260306 and deterministic RFC-4122 UUIDv5 values.
//  * Repeatable edits apply byte-span patches to the raw .kicad_sch text so that untouched
//    UUIDs, coordinates, comments, and formatting stay identical byte for byte.

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

// KiCad 10.0.9 .kicad_sch schema version supported by tools/kicad_noswig.py.
inline constexpr int kKiCad10SchematicVersion = 20260306;

// ---------------------------------------------------------------------------
// Library symbol model
// ---------------------------------------------------------------------------

struct SchematicLibPin {
    std::string number;
    std::string name;
    std::string electrical_type = "passive";  // passive, input, output, bidirectional, power_in, power_out, no_connect, tri_state, free, unspecified
    std::string graphic_style = "line";
    double at_x_mm = 0.0;
    double at_y_mm = 0.0;
    double angle_deg = 0.0;
    double length_mm = 2.54;
    bool hide = false;
    int unit = 1;
};

struct SchematicLibRect {
    double start_x_mm = 0.0;
    double start_y_mm = 0.0;
    double end_x_mm = 0.0;
    double end_y_mm = 0.0;
    double stroke_width_mm = 0.254;
    std::string fill_type = "none";  // none, outline, background
};

struct SchematicLibPolyline {
    std::vector<std::pair<double, double>> pts_mm;
    double stroke_width_mm = 0.254;
    std::string fill_type = "none";
};

struct SchematicLibSymbol {
    std::string lib_id;               // e.g. "Device:R" or "power:GND"
    std::string ref_prefix = "U";     // e.g. "R", "C", "#PWR", "#FLG"
    std::string default_value;        // defaults to symbol name
    std::string default_footprint;
    std::string description;
    bool is_power = false;
    std::string power_scope = "global";  // "global" or "local"
    bool in_bom = true;
    bool on_board = true;
    bool exclude_from_sim = false;
    bool hide_pin_numbers = false;
    bool hide_pin_names = false;
    double pin_names_offset_mm = 0.508;
    std::vector<SchematicLibRect> rectangles;
    std::vector<SchematicLibPolyline> polylines;
    std::vector<SchematicLibPin> pins;
    std::map<std::string, std::string> library_metadata = {};
    // Preserve graphics, alternate bodies and fields imported from a symbol library.
    std::string source_symbol = {};
};

// Validate the complete pin,signal,type,pad CSV against a .kicad_mod and
// the datasheet count before returning a standalone KiCad symbol library.
std::string import_pin_table(std::string_view name, std::string_view csv,
                             std::string_view footprint, std::size_t datasheet_count);

// Return a built-in KiCad 10 library symbol definition, or std::nullopt when unknown.
// Built-ins include passives, transistors, analog parts, connectors, switches,
// power:PWR_FLAG, and power:<RAIL> (GND, +3V3, +5V, +12V, VCC, VDD, or any named rail).
std::optional<SchematicLibSymbol> builtin_schematic_lib_symbol(std::string_view lib_id);

// The editor and the offline library use the same parts.
const std::map<std::string, SchematicLibSymbol>& builtin_schematic_symbols();
const std::string& companion_symbol_library();
std::string use_companion_symbols(std::string_view sheet);

SchematicLibSymbol read_schematic_library_symbol(const KiCadSExpr& node, std::string_view source);

namespace detail {
struct JsonValue;
SchematicLibSymbol schematic_library_entry(const JsonValue& value);
}  // namespace detail

// ---------------------------------------------------------------------------
// Schematic sheet elements
// ---------------------------------------------------------------------------

struct SchematicProperty {
    std::string key;
    std::string value;
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle_deg = 0.0;
    bool hide = false;
    double font_size_mm = 1.27;
    std::string justify;  // optional, e.g. "left", "right", "left bottom"
};

struct SchematicSymbol {
    std::string lib_id;
    std::string reference;
    std::string value;
    std::string footprint;
    std::string datasheet;
    std::string description;
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle_deg = 0.0;
    std::string mirror;  // "", "x", or "y"
    int unit = 1;
    bool in_bom = true;
    bool on_board = true;
    bool exclude_from_sim = false;
    bool dnp = false;
    std::string uuid;  // optional; deterministic UUIDv5 is derived when empty
    std::vector<SchematicProperty> extra_properties;
    std::map<std::string, std::string> instance_references = {};
};

struct SchematicWire {
    double x1_mm = 0.0;
    double y1_mm = 0.0;
    double x2_mm = 0.0;
    double y2_mm = 0.0;
    double stroke_width_mm = 0.0;
    std::string stroke_type = "default";
    std::string uuid;
};

struct SchematicBus {
    double x1_mm = 0.0;
    double y1_mm = 0.0;
    double x2_mm = 0.0;
    double y2_mm = 0.0;
    double stroke_width_mm = 0.0;
    std::string stroke_type = "default";
    std::string uuid;
};

struct SchematicBusEntry {
    double x_mm = 0.0;
    double y_mm = 0.0;
    double size_x_mm = 2.54;
    double size_y_mm = 2.54;
    double stroke_width_mm = 0.0;
    std::string stroke_type = "default";
    std::string uuid;
};

struct SchematicJunction {
    double x_mm = 0.0;
    double y_mm = 0.0;
    double diameter_mm = 0.0;
    std::string uuid;
};

struct SchematicNoConnect {
    double x_mm = 0.0;
    double y_mm = 0.0;
    std::string uuid;
};

struct SchematicLabel {
    std::string text;
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle_deg = 0.0;
    double font_size_mm = 1.27;
    std::string justify = "left bottom";
    std::string uuid;
};

struct SchematicGlobalLabel {
    std::string text;
    std::string shape = "bidirectional";  // input, output, bidirectional, tri_state, passive
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle_deg = 0.0;
    double font_size_mm = 1.27;
    std::string justify = "left";
    std::string uuid;
};

struct SchematicHierarchicalLabel {
    std::string text;
    std::string shape = "bidirectional";  // input, output, bidirectional, tri_state, passive
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle_deg = 0.0;
    double font_size_mm = 1.27;
    std::string justify = "left";
    std::string uuid;
};

struct SchematicSheetPin {
    std::string name;
    std::string shape = "bidirectional";  // input, output, bidirectional, tri_state, passive
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle_deg = 180.0;
    double font_size_mm = 1.27;
    std::string justify = "left";
    std::string uuid;
};

struct SchematicSubSheet {
    std::string sheetname;
    std::string sheetfile;
    double x_mm = 0.0;
    double y_mm = 0.0;
    double width_mm = 30.48;
    double height_mm = 20.32;
    std::string page = "2";
    std::string uuid;
    std::vector<SchematicSheetPin> pins;
};

struct SchematicTitleBlock {
    std::string title;
    std::string date;
    std::string rev;
    std::string company;
};

struct SchematicSheetSpec {
    std::string file_name = "schematic.kicad_sch";
    std::string paper = "A4";
    std::string uuid;
    SchematicTitleBlock title_block;
    std::vector<SchematicLibSymbol> lib_symbols;
    std::vector<SchematicSymbol> symbols;
    std::vector<SchematicWire> wires;
    std::vector<SchematicBus> buses;
    std::vector<SchematicBusEntry> bus_entries;
    std::vector<SchematicJunction> junctions;
    std::vector<SchematicNoConnect> no_connects;
    std::vector<SchematicLabel> labels;
    std::vector<SchematicGlobalLabel> global_labels;
    std::vector<SchematicHierarchicalLabel> hierarchical_labels;
    std::vector<SchematicSubSheet> sub_sheets;
};

struct SchematicProjectSpec {
    std::string project_name = "project";
    SchematicSheetSpec root_sheet;
    std::vector<SchematicSheetSpec> child_sheets;
    std::vector<SchematicLibSymbol> shared_lib_symbols;
    bool register_symbol_library = false;
};

struct GeneratedSchematicFile {
    std::string relative_path;
    std::string content;
    std::string sha256;
};

// Deterministic RFC-4122 UUIDv5 derived from scope and key.
std::string deterministic_schematic_uuid(std::string_view scope, std::string_view key);

// Generate deterministic KiCad 10 .kicad_sch files for a root sheet and all child sheets.
std::vector<GeneratedSchematicFile> generate_schematic_project(const SchematicProjectSpec& spec);

// Parse a version 1 JSON schematic specification using the strict JSON parser.
SchematicProjectSpec parse_schematic_spec_json(std::string_view json_text);

// Write generated schematic files into output_dir (creates parent directories as needed).
void write_schematic_project_files(const std::string& output_dir,
                                   const std::vector<GeneratedSchematicFile>& files,
                                   bool register_symbol_library = false);

// Serialize a project creation summary as deterministic JSON.
std::string schematic_create_report_json(const std::string& project_name,
                                         const std::vector<GeneratedSchematicFile>& files);

// ---------------------------------------------------------------------------
// Lossless repeatable .kicad_sch editor
// ---------------------------------------------------------------------------

struct SchematicSymbolUpdate {
    std::string target_reference;  // match by Reference property (or use target_uuid)
    std::string target_uuid;
    std::optional<std::string> reference;
    std::optional<std::string> value;
    std::optional<std::string> footprint;
    std::optional<std::string> datasheet;
    std::optional<std::string> description;
    std::optional<bool> dnp;
    std::optional<bool> in_bom;
    std::optional<bool> on_board;
    std::optional<double> x_mm;
    std::optional<double> y_mm;
    std::optional<double> angle_deg;
    std::vector<std::pair<std::string, std::string>> set_properties;
    std::optional<std::string> mirror = {};
    std::string reference_path = {};
};

struct SchematicLabelUpdate {
    std::string kind = "label";  // "label", "global_label", "hierarchical_label"
    std::string target_uuid;
    std::string target_text;
    std::optional<std::string> text;
    std::optional<std::string> shape;
    std::optional<double> x_mm;
    std::optional<double> y_mm;
    std::optional<double> angle_deg;
};

struct SchematicSheetPinRename {
    std::string old_name;
    std::string new_name;
};

struct SchematicSheetUpdate {
    std::string target_uuid;
    std::string target_sheetname;
    std::string target_sheetfile;
    std::optional<std::string> sheetname;
    std::optional<std::string> sheetfile;
    std::vector<SchematicSheetPin> add_pins;
    std::vector<SchematicSheetPinRename> rename_pins;
    std::vector<std::string> remove_pins;
};

struct SchematicNetRename {
    std::string old_name;
    std::string new_name;
};

struct SchematicRemoveTarget {
    std::string uuid;
    std::string reference;  // for symbols
    std::string text;       // for labels / sheets
    std::optional<double> x_mm;
    std::optional<double> y_mm;
    std::optional<double> x2_mm;
    std::optional<double> y2_mm;
};

struct SchematicEditSpec {
    std::string target_sheet;  // optional relative file name for multi-sheet edit specs
    std::vector<SchematicLibSymbol> add_lib_symbols;
    std::vector<SchematicSymbol> add_symbols;
    std::vector<SchematicSymbolUpdate> update_symbols;
    std::vector<SchematicRemoveTarget> remove_symbols;
    std::vector<SchematicWire> add_wires;
    std::vector<SchematicRemoveTarget> remove_wires;
    std::vector<SchematicBus> add_buses;
    std::vector<SchematicRemoveTarget> remove_buses;
    std::vector<SchematicBusEntry> add_bus_entries;
    std::vector<SchematicRemoveTarget> remove_bus_entries;
    std::vector<SchematicJunction> add_junctions;
    std::vector<SchematicRemoveTarget> remove_junctions;
    std::vector<SchematicNoConnect> add_no_connects;
    std::vector<SchematicRemoveTarget> remove_no_connects;
    std::vector<SchematicLabel> add_labels;
    std::vector<SchematicGlobalLabel> add_global_labels;
    std::vector<SchematicHierarchicalLabel> add_hierarchical_labels;
    std::vector<SchematicLabelUpdate> update_labels;
    std::vector<SchematicRemoveTarget> remove_labels;  // matches label, global_label, hierarchical_label
    std::vector<SchematicSubSheet> add_sheets;
    std::vector<SchematicSheetUpdate> update_sheets;
    std::vector<SchematicRemoveTarget> remove_sheets;
    std::vector<SchematicNetRename> rename_nets;

    bool empty() const;
};

struct SchematicEditBatch {
    std::vector<SchematicEditSpec> sheet_edits;
    bool register_symbol_library = false;
};

struct SchematicEditResult {
    std::string sheet_file;
    std::string updated_text;
    std::string input_sha256;
    std::string output_sha256;
    bool modified = false;
    int added_count = 0;
    int updated_count = 0;
    int removed_count = 0;
    std::vector<std::string> changes;
};

// Apply byte-span edits to one .kicad_sch document while preserving untouched UUIDs,
// coordinates, and formatting byte for byte.
SchematicEditResult apply_schematic_edits(std::string_view raw_sch,
                                          const SchematicEditSpec& edits,
                                          std::string_view project_name = "",
                                          std::string_view hierarchy_path = "");

// Parse a version 1 JSON schematic edit batch using the strict JSON parser.
SchematicEditBatch parse_schematic_edit_json(std::string_view json_text);

// Apply an edit batch across a root schematic and its referenced child sheets on disk.
std::vector<SchematicEditResult> apply_schematic_project_edits(
    const std::string& root_sch_path,
    const SchematicEditBatch& batch,
    const std::string& output_path = "");

// Serialize an edit summary as deterministic JSON.
std::string schematic_edit_report_json(const std::vector<SchematicEditResult>& results);

// ---------------------------------------------------------------------------
// Schematic netlist extraction and forward/backward PCB synchronization
// ---------------------------------------------------------------------------

struct SchematicComponentPin {
    std::string number;
    std::string name;
    std::string electrical_type;
    std::string net_name;
};

struct SchematicComponent {
    std::string reference;
    std::string value;
    std::string footprint;
    std::string datasheet;
    std::string description;
    std::string uuid;
    std::string path;       // KiCad PCB (path "/<sym_uuid>" or "/<sheet_uuid>/<sym_uuid>")
    std::string sheetname;  // "/" or "/<sheetname>/"
    std::string sheetfile;  // relative .kicad_sch filename
    bool dnp = false;
    bool exclude_from_bom = false;
    std::vector<SchematicComponentPin> pins;
};

struct SchematicNetEntry {
    std::string name;
    std::vector<std::pair<std::string, std::string>> nodes;  // sorted (reference, pin_number)
};

struct ExtractedSchematicNetlist {
    std::string root_file;
    std::string root_uuid;
    std::string root_sha256;
    std::vector<std::string> loaded_sheets;
    std::vector<SchematicComponent> components;
    std::vector<SchematicNetEntry> nets;
};

// Extract the complete hierarchical netlist from a root .kicad_sch file and its child sheets.
ExtractedSchematicNetlist extract_schematic_netlist_file(const std::string& root_sch_path);

// Extract the netlist from in-memory schematic files (map from relative file name to text).
ExtractedSchematicNetlist extract_schematic_netlist_memory(
    const std::string& root_file_name,
    const std::map<std::string, std::string>& sheet_texts);

struct SyncPadNetChange {
    std::string pad;
    std::string old_net;
    std::string new_net;
};

struct SyncFootprintAdd {
    std::string reference;
    std::string value;
    std::string footprint;
    std::string path;
    double x_mm = 0.0;
    double y_mm = 0.0;
};

struct SyncFootprintRemove {
    std::string reference;
    std::string value;
    std::string footprint;
    std::string path;
};

struct SyncFootprintModify {
    std::string old_reference;
    std::string reference;
    std::string old_value;
    std::string value;
    std::string old_footprint;
    std::string footprint;
    std::string path;
    std::vector<SyncPadNetChange> pad_changes;
};

struct SyncNetRename {
    std::string old_name;
    std::string new_name;
};

struct SyncNetModify {
    std::string name;
    std::vector<std::string> added_pads;    // "REF.PAD"
    std::vector<std::string> removed_pads;  // "REF.PAD"
};

struct BoardSyncOptions {
    bool remove_extra_footprints = true;
    bool update_copper_on_net_rename = true;
    // Optional explicit placement override for newly added footprints: ref -> (x_mm, y_mm, angle_deg).
    std::map<std::string, std::tuple<double, double, double>> new_footprint_poses;
};

struct BoardSyncReport {
    std::string direction;  // "forward" or "backward"
    std::string schematic_sha256;
    std::string input_pcb_sha256;
    std::string output_pcb_sha256;
    std::string updated_pcb_text;
    std::vector<SchematicEditResult> updated_sheets;
    std::vector<std::string> added_nets;
    std::vector<std::string> removed_nets;
    std::vector<SyncNetRename> renamed_nets;
    std::vector<SyncNetModify> modified_nets;
    std::vector<SyncFootprintAdd> added_footprints;
    std::vector<SyncFootprintRemove> removed_footprints;
    std::vector<SyncFootprintModify> modified_footprints;
    int copper_nets_updated = 0;
    int preserved_footprints = 0;
    int preserved_copper_items = 0;
};

// Synchronize schematic changes forward into a .kicad_pcb while preserving existing placement and copper.
BoardSyncReport sync_schematic_to_pcb(const ExtractedSchematicNetlist& netlist,
                                      const KiCadPcb& pcb,
                                      const BoardSyncOptions& options = {});

// Synchronize PCB footprint references, values, footprints, and net renames backward into schematics.
BoardSyncReport sync_pcb_to_schematic(const KiCadPcb& pcb,
                                      const std::string& root_sch_path,
                                      const std::string& output_dir = "");

// Serialize a forward or backward board sync report as deterministic JSON.
std::string board_sync_report_json(const BoardSyncReport& report);

}  // namespace kr
