// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Native KiCad .kicad_pcb / .kicad_pro / .kicad_dru I/O for differential-pair and
// stackup intent (plan item 56, decision K1).
//
// Conventions:
//  * All lengths and board coordinates are in micrometres (um) in KiCad's native
//    board frame (+X right, +Y down, i.e. KiCad millimetres * 1000.0).
//  * Delays are in picoseconds (ps); impedances are in ohms.
//  * Reading a .kicad_pcb retains its exact raw bytes and byte spans of parsed
//    S-expressions so an unmodified write is byte-for-byte identical, and copper
//    or metadata edits preserve every unrelated byte verbatim.
//  * Missing stackup fields, dielectric inputs, and user budgets are represented
//    explicitly with std::optional and structured diagnostics — never guessed.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/sexpr.hpp"
#include "kr/via_protection.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// Lossless KiCad S-expression AST (supports # comments, \" escapes, byte spans)
// ---------------------------------------------------------------------------

struct KiCadSExpr {
    bool is_list = false;
    bool quoted = false;
    int line = 0;
    std::size_t byte_start = 0;  // inclusive byte offset in original raw text
    std::size_t byte_end = 0;    // exclusive byte offset in original raw text
    std::string atom;            // unescaped value when !is_list
    std::vector<KiCadSExpr> items;

    const std::string& head() const;
    const KiCadSExpr* find(std::string_view key) const;
    std::vector<const KiCadSExpr*> find_all(std::string_view key) const;
    const std::string& atom_at(std::size_t i) const;
    double number_at(std::size_t i) const;
    std::size_t size() const { return items.size(); }
};

// The largest number of records (lists and atoms) that the reader accepts in a file of this size.
// One record uses approximately 100 to 200 bytes of memory, so the absolute limit stops hostile input.
std::size_t kicad_record_limit(std::size_t bytes);

// Parse one top-level KiCad S-expression list (e.g. a .kicad_pcb file).
KiCadSExpr parse_kicad_sexpr(std::string_view text);

// Use the KiCad 10 token rules for the private 3D export only.
KiCadSExpr parse_kicad_for_export(std::string_view text);

// Parse zero or more top-level KiCad S-expression lists (e.g. a .kicad_dru file).
std::vector<KiCadSExpr> parse_kicad_sexpr_list(std::string_view text);

// Quote a string using KiCad S-expression escaping.
std::string quote_kicad_string(std::string_view s);

// ---------------------------------------------------------------------------
// Board layers and physical stackup
// ---------------------------------------------------------------------------

enum class KiCadLayerKind { Signal, Power, Mixed, Jumper, User };

struct KiCadLayer {
    int id = -1;                  // KiCad canonical layer ID (0=F.Cu, 2=B.Cu, 4=In1.Cu, ...)
    std::string canonical_name;   // e.g. "F.Cu", "In1.Cu", "B.Cu"
    std::string user_name;        // optional user alias
    std::string raw_type;         // "signal", "power", "mixed", "jumper", "user"
    KiCadLayerKind kind = KiCadLayerKind::User;
    bool is_copper = false;
    int copper_order = -1;        // 0 = top copper (F.Cu), ..., N-1 = bottom copper (B.Cu); -1 if non-copper
};

struct StackupCopperLayer {
    int layer_id = -1;
    int copper_order = -1;
    int stackup_index = -1;
    std::string canonical_name;
    std::string type;                     // typically "copper"
    std::optional<double> thickness_um;
};

struct StackupDielectricLayer {
    int stackup_index = -1;
    int sublayer_index = 0;               // >0 for addsublayer plies inside one KiCad dielectric entry
    std::string name;                     // e.g. "dielectric 1"
    std::string type;                     // e.g. "core", "prepreg"
    std::string material;
    std::optional<double> thickness_um;
    std::optional<double> epsilon_r;
    std::optional<double> loss_tangent;
    std::string upper_copper_layer;       // nearest copper layer above in stackup order
    std::string lower_copper_layer;       // nearest copper layer below in stackup order
};

struct StackupMaskLayer {
    int stackup_index = -1;
    std::string name;                     // "F.Mask" or "B.Mask"
    std::string type;                     // "Top Solder Mask" / "Bottom Solder Mask"
    std::string material;
    std::optional<double> thickness_um;
    std::optional<double> epsilon_r;
    std::optional<double> loss_tangent;
};

// The board audit and the pair inspector use the same conformal mask model.
double apply_solder_mask_er_shift(double er_eff, double er_sub, double h, double mask_t, double mask_er);

struct KiCadStackup {
    bool has_stackup = false;
    std::optional<double> board_thickness_um;
    std::string copper_finish;
    std::optional<bool> dielectric_constraints;
    std::vector<StackupCopperLayer> copper_layers;
    std::vector<StackupDielectricLayer> dielectrics;
    std::vector<StackupMaskLayer> solder_masks;
    std::vector<std::string> missing_fields;

    const StackupCopperLayer* find_copper(std::string_view canonical_name) const;
    // All dielectric plies physically between two copper layers (order-independent).
    std::vector<const StackupDielectricLayer*> dielectrics_between(
        std::string_view layer_a, std::string_view layer_b) const;
    // Nearest adjacent copper layers in stackup order: {above, below} (empty string if none).
    std::pair<std::string, std::string> adjacent_copper_layers(std::string_view layer_name) const;
};

// ---------------------------------------------------------------------------
// Native KiCad PCB entities
// ---------------------------------------------------------------------------

struct KiCadNet {
    int id = -1;          // numeric ID when present, or deterministic 1-based synthetic ID
    std::string name;
};

struct KiCadFootprint;

struct KiCadPad {
    std::string footprint_ref;
    std::string pad_number;
    std::string uuid;
    std::string net_name;
    int net_id = -1;
    std::string pad_type;                 // "smd", "thru_hole", "np_thru_hole", "connect"
    std::string pad_shape;                // "circle", "rect", "oval", "roundrect", ...
    Vec2 position_um;                     // board world position (um, KiCad Y-down)
    Vec2 local_position_um;               // footprint-local position (um)
    double rotation_deg = 0.0;            // board-frame pad rotation in degrees
    Vec2 size_um;
    double drill_um = 0.0;
    Vec2 drill_size_um;                   // {dx, dy} in um; dx == dy for round drills
    bool drill_is_oval = false;
    Vec2 drill_offset_um;                 // pad-local copper offset from (drill ... (offset ox oy))
    std::optional<double> roundrect_rratio;
    std::optional<double> clearance_um;          // positive local pad (clearance <mm>) override in um
    std::optional<double> solder_mask_margin_um; // local pad (solder_mask_margin <mm>) override in um
    std::string pad_property;                    // e.g. "pad_prop_fiducial_glob", "pad_prop_fiducial_loc"
    std::vector<std::string> copper_layers;
    std::vector<std::string> mask_layers;        // "F.Mask", "B.Mask" expanded from (layers ...)
    bool has_layer_list = false;          // the file names the layers, so an empty copper_layers means no copper
    std::optional<double> package_length_um;  // from (die_length <mm>)
    std::optional<double> package_delay_ps;   // from (die_delay <ps>)
    std::string pin_function;
    std::string pin_type;
    bool locked = false;
    std::optional<int> zone_connect;
    std::optional<double> thermal_gap_um;
    std::optional<double> thermal_bridge_width_um;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;
    std::size_t zone_connect_start = 0;
    std::size_t zone_connect_end = 0;
    std::size_t thermal_gap_start = 0;
    std::size_t thermal_gap_end = 0;
    std::size_t thermal_bridge_start = 0;
    std::size_t thermal_bridge_end = 0;

    bool on_layer(std::string_view layer) const;
    bool has_mask_layer(std::string_view layer) const;
    bool is_global_fiducial() const { return pad_property == "pad_prop_fiducial_glob"; }
    bool is_local_fiducial() const { return pad_property == "pad_prop_fiducial_loc"; }
    Shape copper_shape_world() const;
    std::optional<Shape> hole_shape_world() const;
    std::optional<double> effective_clearance_um(const KiCadFootprint& fp) const;
    std::optional<double> effective_solder_mask_margin_um(const KiCadFootprint& fp) const;
};

struct KiCadFootprint {
    std::string library_id;
    std::string reference;
    std::string value;
    std::string mpn;
    std::string layer;
    std::string uuid;
    Vec2 position_um;
    double rotation_deg = 0.0;
    bool locked = false;
    bool dnp = false;
    bool exclude_from_bom = false;
    bool allow_soldermask_bridges = false;
    std::optional<double> clearance_um;          // positive local footprint (clearance <mm>) override in um
    std::optional<double> solder_mask_margin_um; // local footprint (solder_mask_margin <mm>) override in um
    std::vector<KiCadPad> pads;
    std::size_t top_level_index = 0;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;
};

struct KiCadSegment {
    Vec2 start_um;
    Vec2 end_um;
    double width_um = 0.0;
    std::string layer;
    std::string net_name;
    int net_id = -1;
    std::string uuid;
    bool locked = false;
    std::size_t top_level_index = 0;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;

    double length_um() const { return norm(end_um - start_um); }
};

// A top-level routed arc. The original three points and byte range are authoritative.
// Chords are transient views, never candidates for replacement by the straight-span tuner.
struct KiCadArc : KiCadSegment {
    Vec2 mid_um;

    double length_um() const;
    double distance_um(Vec2 point) const;  // Distance to the arc centerline.
    double arc_distance_um(const KiCadArc& other) const;  // Distance between the two centerlines.
    double distance_to_shape_um(const Shape& shape) const;  // Exact distance from arc centerline to shape.
    Vec2 point_at(double fraction) const;
    // Append the fractions at polygon edge crossings. Return the minimum gap to the edge.
    // If requested, also return the closest point on the centerline.
    double edge_intersections(Vec2 a, Vec2 b, std::vector<double>& fractions, Vec2* closest = nullptr) const;
    // Follow the arc in each available direction from the closest point, stopping at the ends.
    std::vector<Vec2> probe_points_um(Vec2 point, double reach_um) const;
    // Equal-angle chords with at most kArcChordErrorUm of error. For clearance tests set
    // enclose_copper: the width then grows by the actual error on each side.
    std::vector<KiCadSegment> chords(bool enclose_copper = false) const;
};

// Append solid shapes whose union is exactly a rounded rectangle, without corner chords.
void append_rounded_rect_shapes(Vec2 center, Vec2 size_um, double radius_um, double rotation_deg,
                                std::vector<Shape>& out);

struct KiCadVia {
    Vec2 position_um;
    double size_um = 0.0;
    double drill_um = 0.0;
    std::string via_type = "through";     // "through", "blind", "buried" (emitted as blind), "micro"
    std::string start_layer;
    std::string end_layer;
    std::vector<std::string> span_layers; // Surviving copper in board order.
    std::string net_name;
    int net_id = -1;
    std::string uuid;
    bool locked = false;
    bool free = false;                    // KiCad (free yes) — via not bound to a net
    bool remove_unused_layers = false;    // KiCad (remove_unused_layers yes)
    bool keep_end_layers = false;         // KiCad (keep_end_layers yes)
    ViaProtection protection;             // values that the via states; FromBoard = not stated
    // Verbatim (tenting ...), (covering ...), (plugging ...), (capping ...) and (filling ...)
    // nodes of the file. When this is not empty, the writer emits it in place of `protection`.
    std::string protection_raw;
    std::string backdrill_start_layer;    // KiCad 10 (backdrill (layers "<start>" "<end>"))
    std::string backdrill_end_layer;
    double backdrill_size_um = 0.0;       // optional KiCad 10 (backdrill (size <mm>)) in um (0 = omitted)
    // KiCad 10.0.9 can put either face in either slot. The job supplies the depth tolerances.
    std::string tertiary_drill_start_layer;
    std::string tertiary_drill_end_layer;
    double tertiary_drill_size_um = 0.0;
    std::string padstack_raw;             // optional verbatim KiCad (padstack ...) S-expression
    std::size_t top_level_index = 0;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;

    bool has_tertiary_drill() const {
        return !tertiary_drill_start_layer.empty() || !tertiary_drill_end_layer.empty() || tertiary_drill_size_um != 0;
    }
    void read_drill(const KiCadSExpr& operation);
    std::pair<ViaCuts, LayerSpan> drill_geometry(const std::vector<std::string>& copper) const;
    void apply_drill_span(const std::vector<std::string>& copper);
    bool spans_layer(std::string_view layer) const;
};

struct KiCadFilledPolygon {
    std::string layer;
    std::string net_name;
    std::string zone_uuid;
    std::vector<Vec2> pts_um;
    bool is_island = false;
    Box bbox_um;
};

struct KiCadZone {
    std::string name;
    std::string net_name;
    int net_id = -1;
    std::string uuid;
    std::vector<std::string> layers;
    bool is_keepout = false;
    int priority = 0;
    double clearance_um = 200.0;
    double min_thickness_um = 200.0;
    double thermal_gap_um = 250.0;
    double thermal_bridge_width_um = 300.0;
    std::string connect_pads_mode = "thermal";  // "thermal", "yes", "no", "thru_hole_only"
    double hatch_pitch_um = 500.0;
    int island_removal_mode = 0;                // 0 = always remove, 1 = never, 2 = below min area
    std::vector<Vec2> outline_um;
    std::vector<std::vector<Vec2>> cutouts_um;  // see read_zone_rings()
    std::vector<KiCadFilledPolygon> filled_polygons;
    std::size_t top_level_index = 0;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;

    bool on_layer(std::string_view layer) const;
    // The outline minus its cutouts.
    Shape area() const { return Shape::polygon(outline_um, cutouts_um); }
    bool contains(Vec2 p) const { return point_in_polygon(p, outline_um, cutouts_um); }
};

// The rings of a `(zone ...)` node, with the rules of KiCad 10.0.9. The first polygon that has points is
// the outline. Each later polygon is a cutout, also where it touches or leaves the outline, or is in
// another cutout. KiCad has no file format for a second outline: it drops it when it saves the board.
// A ring with fewer than three points has no area, so that such a cutout is not in the result.
struct KiCadZoneRings {
    std::vector<Vec2> outline_um;
    std::vector<std::vector<Vec2>> cutouts_um;
};
KiCadZoneRings read_zone_rings(const KiCadSExpr& zone_node);

// Deterministic RFC-4122 UUIDv5 derived from (net_name, layer_spec, index).
std::string deterministic_zone_uuid(std::string_view net_name, std::string_view layer_spec,
                                    std::size_t index = 0);

// Format a KiCadZone as a valid KiCad 10 S-expression `(zone ...)` block.
std::string format_kicad_zone(const KiCadZone& zone, std::size_t emit_index = 0,
                              bool uses_named_nets = false, int net_id = -1,
                              std::string_view indent = "\t", std::string_view newline = "\n");

struct KiCadPcb;

// Build a native KiCadVia record from a Board's ViaPadstack and position (converting DSN Y-up to
// KiCad Y-down when `flip_y` is true). Maps Blind/Buried -> via_type="blind", Micro -> "micro",
// Through -> "through" with exact inclusive copper layer endpoints. When `target_pcb` is provided,
// DSN layer aliases (e.g. "Top_layer") are mapped to canonical KiCad layer names ("F.Cu", etc.).
// Preserves plugged/capped via-in-pad treatment (`protection`), backdrill layer spans, and
// resolves unknown (`drill == 0`) drills using the CLI fallback (`std::min(0.75*d, max(150, 0.5*d))`).
// Throws std::invalid_argument if `padstack_index` is out of range, or the padstack has
// non-positive diameter or an invalid backdrill span.
KiCadVia make_kicad_via(const Board& board, int net, int padstack_index, Vec2 pos_um,
                        bool flip_y = true, const KiCadPcb* target_pcb = nullptr);

struct KiCadBoardProperty {
    std::string key;
    std::string value;
    std::size_t top_level_index = 0;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;
};

// Per-pad lossless `(zone_connect <mode>)` override (0=none / disconnected from zones,
// 1=thermal relief, 2=solid connect). When `position_um` (KiCad world coords, Y down) is
// provided, disambiguates duplicate same-numbered pads on the footprint (e.g. `MP`, `MP@1`).
struct KiCadPadZoneConnectEdit {
    std::string footprint_ref;
    std::string pad_number;
    int zone_connect = 2;
    std::optional<Vec2> position_um;
};

// Per-pad lossless `(thermal_gap <mm>)` / `(thermal_bridge_width <mm>)` override for
// bounded outer-layer starved-thermal local clearance relaxation before solid-connect fallback.
struct KiCadPadThermalEdit {
    std::string footprint_ref;
    std::string pad_number;
    std::optional<double> thermal_gap_um;
    std::optional<double> thermal_bridge_width_um;
    std::optional<Vec2> position_um;
};

// Lossless edit specification applied onto an existing KiCadPcb's raw_text.
struct KiCadEditSet {
    std::vector<std::size_t> remove_top_level_indices;
    std::vector<std::pair<std::size_t, std::string>> replace_top_level_raw;
    std::vector<KiCadSegment> add_segments;
    std::vector<KiCadArc> add_arcs;
    std::vector<KiCadVia> add_vias;
    std::vector<KiCadZone> add_zones;
    std::vector<KiCadBoardProperty> upsert_properties;
    std::vector<KiCadPadZoneConnectEdit> set_pad_zone_connect;
    std::vector<KiCadPadThermalEdit> set_pad_thermal_relief;
    std::vector<std::string> append_raw_elements;
    // When positive, write_with_edits() refuses with `output.clearance_broken` if 1 nm
    // coordinate rounding of added segments or arcs breaks this clearance on a legal pair.
    std::optional<double> enforce_min_clearance_um;

    bool empty() const {
        return remove_top_level_indices.empty() && replace_top_level_raw.empty() &&
               add_segments.empty() && add_arcs.empty() && add_vias.empty() && add_zones.empty() &&
               upsert_properties.empty() && set_pad_zone_connect.empty() &&
               set_pad_thermal_relief.empty() && append_raw_elements.empty();
    }
};

struct KiCad11Audit;

struct KiCadPcb {
    std::string raw_text;
    KiCadSExpr root;
    int format_version = 0;
    std::string generator;
    std::string generator_version;
    std::string newline = "\n";
    std::string indent = "\t";
    bool uses_named_nets = false;
    // The protection of a via that states nothing. KiCad 10.0.9 tents both faces by default
    // across all .kicad_pcb versions (4..20260206).
    ViaProtection via_defaults{ViaFeature::Yes, ViaFeature::Yes, ViaFeature::No, ViaFeature::No,
                               ViaFeature::No,  ViaFeature::No,  ViaFeature::No, ViaFeature::No};
    double pad_to_mask_clearance_um = 0.0;
    double solder_mask_min_width_um = 0.0;
    double solder_mask_to_copper_clearance_um = 0.0;

    std::vector<KiCadLayer> layers;
    KiCadStackup stackup;
    std::vector<KiCadNet> nets;
    std::vector<KiCadFootprint> footprints;
    std::vector<KiCadSegment> segments;
    std::vector<KiCadArc> arcs;
    std::vector<KiCadVia> vias;
    std::vector<KiCadZone> zones;
    std::vector<KiCadBoardProperty> properties;
    std::vector<std::string> warnings;

    // Set for explicit preview reads and for recognised preview fields in older files.
    std::shared_ptr<const KiCad11Audit> preview;

    const KiCadLayer* find_layer(std::string_view canonical_name) const;
    // Pass the DSN copper index, or -1 for a native board record.
    std::string canonical_copper_layer(int index, const std::string& name) const;
    const KiCadLayer* find_layer_by_id(int id) const;
    std::vector<std::string> copper_layer_names() const;
    bool is_outer_copper_layer(std::string_view canonical_name) const;
    bool is_inner_copper_layer(std::string_view canonical_name) const;

    const KiCadNet* find_net(std::string_view name) const;
    const KiCadNet* find_net_by_id(int id) const;

    const KiCadFootprint* find_footprint(std::string_view ref) const;
    const KiCadPad* find_pad(std::string_view footprint_ref, std::string_view pad_number) const;
    const KiCadPad* find_pad_by_uuid(std::string_view uuid) const;
    std::vector<const KiCadPad*> pads_on_net(std::string_view net_name) const;
    std::vector<const KiCadSegment*> segments_on_net(std::string_view net_name) const;
    std::vector<const KiCadArc*> arcs_on_net(std::string_view net_name) const;
    std::vector<const KiCadVia*> vias_on_net(std::string_view net_name) const;
    std::vector<const KiCadFilledPolygon*> filled_polygons_on_layer(
        std::string_view layer, std::string_view net_filter = {}) const;

    ViaProtection effective_protection(const KiCadVia& via) const {
        return resolve_via_protection(via.protection, via_defaults);
    }

    // Emit the unmodified board byte-for-byte identically.
    std::string serialize() const { return raw_text; }

    // Emit the board with edits applied while keeping all unrelated bytes verbatim. An added via
    // that states no protection takes that of a removed via on the same net, place and layers.
    std::string write_with_edits(const KiCadEditSet& edits) const;
};

// A via whose protection an output does not carry.
struct ViaProtectionFinding {
    std::string code;
    std::string net_name;
    Vec2 position_um;
    std::string type;  // via_protection_label() of the input via
    std::string message;
};

// Name each via of `before` whose protection differs from the board default and is not on a via
// at the same net, place and layers of `after_text` (code via_protection_dropped).
std::vector<ViaProtectionFinding> lost_via_protection(const KiCadPcb& before, std::string_view after_text);
// Name each via whose protection differs from the board default, for an output format that has
// no field for it (code via_protection_not_carried).
std::vector<ViaProtectionFinding> uncarried_via_protection(const KiCadPcb& pcb, std::string_view format);

// Highest .kicad_pcb format version written by KiCad 10.0.9 and supported by the native reader.
inline constexpr int kMaxSupportedKiCadPcbVersion = 20260206;
// KiCad 10.99 nightly board version written by external nightly generators.
// Convert these files with `kicad-cli pcb downgrade` before HyperRoute reads them.
inline constexpr int kKiCad1099NightlyBoardVersion = 20261031;

// Parse a .kicad_pcb document losslessly from memory or file.
// Preserve keeps opaque placement records. Preview admits only known preview records
// and versions. Neither mode changes the default KiCad 10 version gate.
enum class UnknownBoardToken { Reject, Preserve, Preview };
KiCadPcb read_kicad_pcb(std::string_view text, UnknownBoardToken policy = UnknownBoardToken::Reject);
KiCadPcb read_kicad_pcb_file(const std::string& path);

enum class EditError { None, InvalidCount, InvalidStackup, LayerOccupied, ViaSpan, ReferencePlane, Impedance };

struct LayerConstraints {
    std::set<std::string> reference_planes;
    std::string impedance_profile; // Opaque identity of the approved impedance targets.
};

// Each entry is an explicit approval. stackup is a KiCad (stackup ...) containing
// just the physical core, from F.Cu to B.Cu inclusive, alternating with dielectrics.
// Existing surface finishes, masks, stack settings and board thickness stay in force.
struct ApprovedStack {
    int copper_layers = 0;
    std::string stackup;
    std::optional<int> cost; // Local order price in cents. Zero is a valid quote.
    std::string impedance_profile;
    std::set<std::pair<std::string, std::string>> allowed_blind_spans;
    std::string additional_rules; // KiCad rule expressions, without another version header
};

struct LayerEdit {
    EditError error = EditError::None;
    std::string reason;
    std::string bytes; // empty on refusal
};

LayerEdit edit_copper_layers(const KiCadPcb &pcb, const ApprovedStack &approved,
                             const LayerConstraints &constraints = {});

// Return stable lines for Git textconv. Use a board from the native reader.
std::string board_facts(const KiCadPcb& pcb);
void write_kicad_pcb_file(const std::string& path, const KiCadPcb& pcb,
                          const KiCadEditSet& edits = {});

struct KiCadClearanceCheckResult {
    bool ok = true;
    double worst_source_gap_um = 0.0;
    double worst_output_gap_um = 0.0;
    double required_clearance_um = 0.0;
    std::string reason;
};

// Check whether 1 nm (.kicad_pcb) coordinate rounding of added segments or arcs breaks
// `min_clearance_um` for any foreign-net copper pair that is legal before serialization.
KiCadClearanceCheckResult check_kicad_edit_clearance_preservation(const KiCadPcb& pcb, const KiCadEditSet& edits,
                                                                  double min_clearance_um);

// ---------------------------------------------------------------------------
// Project (.kicad_pro) and custom (.kicad_dru) design rules
// ---------------------------------------------------------------------------

struct KiCadBoardRules {
    std::optional<double> min_track_width_um;
    std::optional<double> min_clearance_um;
    std::optional<double> min_via_diameter_um;
    std::optional<double> min_via_drill_um;
    std::optional<double> min_via_annular_width_um;
    std::optional<double> min_microvia_diameter_um;
    std::optional<double> min_microvia_drill_um;
    std::optional<double> min_hole_clearance_um;
    std::optional<double> min_hole_to_hole_um;
    std::optional<double> min_copper_edge_clearance_um;
    std::optional<bool> allow_blind_buried_vias;
    std::optional<bool> allow_microvias;
    std::optional<bool> use_height_for_length_calcs;
};

struct KiCadNetClass {
    bool operator==(const KiCadNetClass&) const = default;
    std::string name;
    int priority = 2147483647;
    std::optional<double> clearance_um;
    std::optional<double> track_width_um;
    std::optional<double> via_diameter_um;
    std::optional<double> via_drill_um;
    std::optional<double> microvia_diameter_um;
    std::optional<double> microvia_drill_um;
    std::optional<double> diff_pair_width_um;
    std::optional<double> diff_pair_gap_um;
    std::optional<double> diff_pair_via_gap_um;
    std::string tuning_profile;
};

struct KiCadNetClassPattern {
    std::string pattern;
    std::string netclass;
};

struct KiCadDiffPairDimension {
    double width_um = 0.0;
    double gap_um = 0.0;
    double via_gap_um = 0.0;
};

struct KiCadLayerConstraint {
    bool operator==(const KiCadLayerConstraint&) const = default;
    std::string name;                     // human-readable rule label
    std::string layer_pattern;            // "outer", "inner", canonical layer name, or glob
    std::string net_class_pattern;        // optional net-class glob (empty = all)
    std::string net_pattern;              // optional net glob (empty = all)
    std::optional<double> min_width_um;
    std::optional<double> opt_width_um;
    std::optional<double> max_width_um;
    std::optional<double> min_gap_um;
    std::optional<double> opt_gap_um;
    std::optional<double> max_gap_um;
    std::optional<double> min_clearance_um;
    std::optional<double> max_uncoupled_length_um;
    std::optional<double> max_skew_ps;
};

struct KiCadDruConstraint {
    bool operator==(const KiCadDruConstraint&) const = default;
    std::string kind;                     // "track_width", "diff_pair_gap", "clearance", "skew", ...
    std::optional<double> min_um;
    std::optional<double> opt_um;
    std::optional<double> max_um;
    std::optional<double> min_ps;
    std::optional<double> opt_ps;
    std::optional<double> max_ps;
};

struct KiCadDruRule {
    bool operator==(const KiCadDruRule&) const = default;
    std::string name;
    std::string layer_filter;             // "", "outer", "inner", or canonical layer name
    std::string condition;
    std::string severity = "error";
    std::vector<KiCadDruConstraint> constraints;
    int source_line = 0;
};

// A custom rule with courtyard_clearance or physical_clearance (plan item 332).
struct KiCadPlacementRule {
    std::string name;
    std::string layer;
    std::string condition;
    std::string severity = "error";
    bool courtyard = false;              // The rule has this constraint, with or without a minimum.
    bool physical = false;
    std::optional<double> courtyard_um;  // A negative value permits an overlap.
    std::optional<double> physical_um;
    std::string problem;                 // The reason why the rule has no result.
};

struct KiCadDesignRules {
    KiCadBoardRules board_rules;
    std::vector<KiCadNetClass> net_classes;
    std::vector<KiCadNetClassPattern> netclass_patterns;
    std::vector<std::pair<std::string, std::vector<std::string>>> netclass_assignments;
    std::vector<KiCadDiffPairDimension> diff_pair_dimensions;
    std::vector<KiCadLayerConstraint> layer_constraints;
    std::vector<KiCadDruRule> custom_rules;
    std::vector<KiCadPlacementRule> placement_rules;
    // Component classes that the project adds. The board file does not contain them.
    std::vector<std::string> project_component_classes;
    bool sheet_component_classes = false;
    std::vector<std::string> warnings;

    // Local companions for explanations and review. Never store absolute paths in reports.
    std::string source_stem;
    std::vector<std::pair<std::string, int>> project_lines;
    std::optional<std::string> rule_waivers_json;
    std::string project_revision;
    std::string rule_revision;
    std::vector<int> constraint_set_lines;  // source lines of the appended bindings

    std::vector<std::string> net_classes_for_net(std::string_view net_name) const;
    const KiCadNetClass* find_net_class(std::string_view name) const;
};

// Parse rules from a .kicad_pro JSON string.
KiCadDesignRules parse_kicad_project_rules(std::string_view json_text);

// Parse custom rules from a .kicad_dru S-expression string.
std::vector<KiCadDruRule> parse_kicad_dru_rules(std::string_view dru_text,
                                                std::vector<std::string>* warnings = nullptr);

// Return no value only if the companion project file is absent.
std::optional<std::string> load_companion_project(const std::string& pcb_path);

// Load companion <stem>.kicad_pro and <stem>.kicad_dru next to `pcb_path` if present.
// Throws std::exception if either file exists and cannot be read.
KiCadDesignRules load_kicad_design_rules(const std::string& pcb_path);

// ---------------------------------------------------------------------------
// Differential pair intent and metadata
// ---------------------------------------------------------------------------

enum class PairIdentitySource {
    Explicit,
    NamingConvention,
};

enum class ReferenceLayerSource {
    Explicit,
    StackupAdjacent,
    FilledZoneCopper,
    None,
};

struct DiffPairEndpoint {
    std::string footprint_ref;
    std::string pad_number;
    std::string pad_uuid;
    Vec2 position_um;
    std::vector<std::string> layers;
    std::optional<double> package_delay_ps;
    std::optional<double> package_length_um;
};

struct PermittedViaTransition {
    std::string from_layer;
    std::string to_layer;
    std::string via_type = "through";     // "through", "blind", "buried", "micro"
    std::optional<double> diameter_um;
    std::optional<double> drill_um;
};

struct DiffPairBudgets {
    std::optional<double> diff_impedance_ohm;
    std::optional<double> diff_impedance_tolerance_ohm;
    std::optional<double> skew_limit_ps;
    std::optional<double> skew_limit_um;
    std::optional<double> uncoupled_length_limit_um;
    std::optional<double> edge_rate_ps;
};

struct DiffPairTrunkLimits {
    // Target coupled trunk width and edge-to-edge gap (um).
    std::optional<double> trunk_width_um;
    std::optional<double> trunk_gap_um;
    // Narrow breakout/leg track width (um) used near pads or vias when trunk width does not fit.
    std::optional<double> breakout_width_um;
    // Maximum along-leg distance (um) of a narrow breakout from its nearest pad or via.
    std::optional<double> max_breakout_um;
    // Maximum length (um) of any single contiguous narrow leg run.
    std::optional<double> max_leg_length_um;
    // Copper layers that permit narrow legs (width < trunk_width_um).
    // When narrow_leg_layers_specified is true and the vector is empty, no layer permits narrow legs.
    bool narrow_leg_layers_specified = false;
    std::vector<std::string> narrow_leg_layers;
    // Maximum share [0, 1] of narrow-leg length in each leg's routed copper length.
    std::optional<double> max_narrow_share;

    bool active() const {
        return trunk_width_um.has_value() || trunk_gap_um.has_value() || breakout_width_um.has_value() ||
               max_breakout_um.has_value() || max_leg_length_um.has_value() || narrow_leg_layers_specified ||
               max_narrow_share.has_value();
    }

    bool operator==(const DiffPairTrunkLimits&) const = default;
};

struct PairWidthLayerLength {
    std::string layer;
    double width_um = 0.0;
    double leg_p_length_um = 0.0;
    double leg_n_length_um = 0.0;
    double total_length_um = 0.0;
    bool narrow = false;

    bool operator==(const PairWidthLayerLength&) const = default;
};

struct DiffPairIntent {
    std::string name;
    std::string net_p;
    std::string net_n;
    PairIdentitySource identity_source = PairIdentitySource::Explicit;
    std::string naming_convention;

    std::optional<DiffPairEndpoint> source_p;
    std::optional<DiffPairEndpoint> load_p;
    std::optional<DiffPairEndpoint> source_n;
    std::optional<DiffPairEndpoint> load_n;
    // P and N pads between the source and the load, in route order. The board property does not hold them.
    std::vector<std::pair<DiffPairEndpoint, DiffPairEndpoint>> between;

    std::optional<double> preferred_width_um;
    std::optional<double> preferred_gap_um;
    std::optional<double> preferred_via_gap_um;
    std::optional<double> max_width_um;
    std::optional<double> max_gap_um;
    bool strict_preference = false;

    std::vector<std::string> allowed_layers;
    std::vector<PermittedViaTransition> permitted_transitions;

    std::vector<std::string> reference_layers;
    ReferenceLayerSource reference_source = ReferenceLayerSource::None;
    std::vector<std::string> reference_nets;

    DiffPairBudgets budgets;
    DiffPairTrunkLimits trunk_limits;
};

// Discover differential pairs deterministically from KiCad P/N naming conventions.
std::vector<DiffPairIntent> discover_diff_pairs_by_name(const KiCadPcb& pcb);

// Resolve footprint_ref/pad_number (or unambiguous 2-pad nets) to board endpoints.
bool resolve_pair_endpoints(const KiCadPcb& pcb, DiffPairIntent& intent,
                            std::vector<std::string>* errors = nullptr);

// Lossless board-property encoding/decoding for explicit differential-pair intent.
KiCadBoardProperty encode_pair_intent_property(const DiffPairIntent& intent);
std::optional<DiffPairIntent> decode_pair_intent_property(const KiCadBoardProperty& prop,
                                                          std::string* error = nullptr);
std::vector<DiffPairIntent> read_pair_intents_from_pcb(const KiCadPcb& pcb,
                                                       std::vector<std::string>* warnings = nullptr);

// ---------------------------------------------------------------------------
// Rule & floor resolution (before search)
// ---------------------------------------------------------------------------

struct ResolvedRuleValue {
    double effective_um = 0.0;
    std::optional<double> requested_um;
    double floor_um = 0.0;
    std::string floor_source;
    std::optional<double> ceiling_um;
    std::string source;
    std::string ceiling_source;
    bool raised_by_floor = false;
};

struct ResolvedLegRules {
    std::string net_name;
    std::vector<std::string> net_classes;
    ResolvedRuleValue width;
    ResolvedRuleValue gap;
    ResolvedRuleValue clearance;
};

struct ResolvedPairRules {
    bool ok = true;
    std::string layer;                    // target layer ("" = board-wide / all allowed layers)
    double effective_width_um = 0.0;
    double effective_gap_um = 0.0;
    double effective_clearance_um = 0.0;
    std::string width_source;
    std::string gap_source;
    std::string clearance_source;
    bool width_raised_by_floor = false;
    bool gap_raised_by_floor = false;

    ResolvedLegRules leg_p;
    ResolvedLegRules leg_n;

    std::vector<std::string> hard_limit_conflicts;
    std::vector<std::string> notes;
};

// Resolve preferred width and gap for both legs of `intent` against board, net-class,
// per-layer, and .kicad_dru custom-rule floors (and hard maximums).
ResolvedPairRules resolve_diff_pair_rules(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                          const KiCadDesignRules& rules,
                                          std::string_view layer = {});

// ---------------------------------------------------------------------------
// Read-only view of a routed differential pair (input for item 58)
// ---------------------------------------------------------------------------

enum class ElectricalIssueKind {
    MissingStackup,
    MissingCopperThickness,
    MissingDielectricLayer,
    MissingDielectricThickness,
    MissingDielectricEpsilonR,
    InvalidDielectricValue,
    MissingReferenceLayer,
    MissingReferenceCopper,
    ReferencePlaneGap,
    SplitOrAmbiguousReference,
    UnsupportedStackupGeometry,
    MissingTrackWidth,
};

struct ElectricalModelIssue {
    ElectricalIssueKind kind = ElectricalIssueKind::MissingStackup;
    std::string leg;                      // "P", "N", or "pair"
    int span_index = -1;                  // index into leg.spans, -1 for leg/pair-level
    std::string signal_layer;
    std::string reference_layer;
    std::string missing_or_ambiguous_input;
    std::string reason;
};

struct ReferenceCopperSpan {
    std::string reference_layer;
    std::string reference_net;
    std::string zone_uuid;
    Vec2 start_um;
    Vec2 end_um;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    double length_um = 0.0;
};

struct ReferencePlaneGap {
    std::string leg;                      // "P" or "N"
    int span_index = -1;
    std::string signal_layer;
    std::string reference_layer;
    Vec2 start_um;
    Vec2 end_um;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    double gap_length_um = 0.0;
    std::string reason;
};

struct RoutedSpan {
    std::string leg;                      // "P" or "N"
    int span_index = 0;
    Vec2 start_um;
    Vec2 end_um;
    double width_um = 0.0;
    double length_um = 0.0;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    std::string layer;
    std::string segment_uuid;
    bool arc_chord = false;
    std::vector<std::string> reference_layers;
    std::vector<ReferenceCopperSpan> reference_coverage;
    std::vector<ReferencePlaneGap> reference_gaps;
    std::string topology = "unknown";     // "microstrip", "stripline", "unknown"
    bool electrical_model_ready = false;
    std::vector<ElectricalModelIssue> electrical_issues;
};

struct RoutedViaTransition {
    std::string leg;                      // "P" or "N"
    Vec2 position_um;
    double size_um = 0.0;
    double drill_um = 0.0;
    std::string via_type = "through";
    std::string from_layer;
    std::string to_layer;
    std::vector<std::string> span_layers;
    double dist_along_leg_um = 0.0;
    std::optional<double> barrel_length_um;
    std::string via_uuid;
    bool transition_permitted = true;
    std::string transition_note;
};

struct RoutedPairLeg {
    std::string leg;                      // "P" or "N"
    std::string net_name;
    std::optional<DiffPairEndpoint> source_pad;
    std::optional<DiffPairEndpoint> load_pad;
    bool complete = false;
    bool has_branches = false;
    int unused_segment_count = 0;
    int unused_via_count = 0;
    double copper_length_um = 0.0;
    std::vector<RoutedSpan> spans;
    std::vector<RoutedViaTransition> vias;
    std::vector<ReferencePlaneGap> reference_gaps;
    std::vector<std::string> errors;
};

struct RoutedPairView {
    DiffPairIntent intent;
    KiCadStackup stackup;
    std::optional<ResolvedPairRules> resolved_rules;
    RoutedPairLeg leg_p;
    RoutedPairLeg leg_n;
    bool geometry_complete = false;
    bool electrical_model_ready = false;
    std::vector<ElectricalModelIssue> electrical_issues;
    std::vector<std::string> refusal_reasons;
    std::vector<std::string> rule_violations;
};

// Inspect an already-routed differential pair without modifying `pcb`.
RoutedPairView inspect_routed_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                        const KiCadDesignRules* rules = nullptr);

// Read-only file wrapper: opens `pcb_path` without modifying it on disk.
RoutedPairView inspect_routed_diff_pair_file(const std::string& pcb_path,
                                             const DiffPairIntent& intent,
                                             bool load_companion_rules = true);

// Return true if `pcb` has a top-level or footprint-nested zone with the exact name `zone_name`.
bool kicad_pcb_has_zone_named(const KiCadPcb& pcb, std::string_view zone_name);

// Protect each named zone or rule area in `areas` (resolved from `pcb` and/or DSN `board.keepouts`)
// on its layer(s) so only its permitted net may enter it. Throws std::invalid_argument on an empty,
// unknown, layerless, or conflicting zone/net specification.
void apply_protected_areas(Board& board, const std::vector<ProtectedArea>& areas, const KiCadPcb& pcb);

// Verify that every routed span of both legs meets the resolved width floor.
std::vector<std::string> verify_routed_legs_meet_floor(const RoutedPairView& view,
                                                       const ResolvedPairRules& resolved);

}  // namespace kr
