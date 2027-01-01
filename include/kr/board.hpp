// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// In-memory board model built from a Specctra DSN file. All lengths in micrometres,
// coordinates in the DSN frame (y up). Layer index 0 is the top copper layer.

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/input_facts.hpp"
#include "kr/via_spans.hpp"

namespace kr {

// KiCad stores physical lengths as signed 32-bit nanometres.
inline constexpr double kMaxLengthUm = std::numeric_limits<std::int32_t>::max() / 1000.0;
inline bool valid_length_um(double v) { return v >= 0 && v <= kMaxLengthUm; }

struct Layer {
    std::string name;
    bool power = false;  // Specctra "power" layer type
};

// Copper on one layer. `layer == -1` means every copper layer.
struct LayerShape {
    int layer = -1;
    Shape shape;
};

// True only in the missing part of a concave polygon, never on its copper.
bool in_pad_notch(Vec2 p, const Shape& copper);

struct Pad {
    std::string ref;      // component reference, e.g. "R1"
    std::string pin;      // pin id as written in the image, e.g. "1" or "MP@1"
    int net = -1;         // index into Board::nets, -1 if not connected
    Vec2 pos;             // pin origin in board coordinates
    std::vector<LayerShape> copper;
    bool on_layer(int layer) const;
};

// Extra clearance of a physical KiCad pad. Geometry is already placed, so duplicate pin
// numbers, offsets and unnumbered NPTH slots do not depend on terminal matching.
struct PadClearance {
    std::string uuid;
    int net = -1;
    double floor = 0;
    std::vector<LayerShape> copper;
    std::vector<Shape> holes;
    bool npth_slot = false;  // Native KiCad slot. A plated slot can also have no net.
};

struct Keepout {
    enum class Kind { All, Via, Wire, Mask };
    Kind kind = Kind::All;
    int layer = -1;            // -1 = all layers
    Shape shape;
    // For Kind::Mask: solder-mask clearance in um (>= 0, e.g. pad_to_mask_clearance).
    // Negative for ordinary keepouts, which enforce the routing net's copper clearance.
    double clearance = -1.0;
    // Explicit net of a copper graphic or the sole net exposed by a mask aperture.
    // -1 keeps the obstacle closed to every net.
    int allowed_net = -1;
    // Optional obstacle label (e.g. "footprint U2 F.Cu copper graphic") for diagnostics when
    // a pad has no legal grid terminal.
    std::string name{};
    double via_clearance = -1.0;  // additional mask opening of an untented via
    // Kind::Mask only: the aperture exposed no net before routing. KiCad lets one net claim it
    // and reports a solder-mask bridge for every other net that reaches it, so routing may
    // cross it and the verifier keeps one net per aperture.
    bool claimable = false;
    // Only an exact match to a native rule area changes the distance of a DSN polygon.
    enum class Source { Other, DsnPolygon, RuleArea };
    Source source = Source::Other;
    // True for an unnamed all-layer circular image keepout exported by KiCad for an NPTH hole.
    bool is_hole = false;
};

struct ViaDrillCut {
    LayerSpan span;
    double diameter;  // um
};

struct ViaPadstack {
    std::string name;
    double diameter = 0;  // copper diameter
    double drill = 0;     // drill diameter if known (parsed from KiCad's name), else 0
    int top = 0, bot = 0; // Legacy 0/0 means through. Use layer_from/to for a single layer.
    // Plan item 66: optional via classification, explicit inclusive layer span [layer_from, layer_to],
    // via-in-pad fill/cap flag and optional drill operations.
    // Default (-1, -1) with ViaKind::Through means full-stackup through-via (0 .. num_layers - 1).
    ViaKind kind = ViaKind::Through;
    int layer_from = -1;
    int layer_to = -1;
    bool plugged_or_capped = false;
    // Keep KiCad operation order and layer direction. Either tool can enter from either face.
    // The stop foil is removed. Each pair of endpoints gives the depth in copper layers.
    int backdrill_from = -1;
    int backdrill_to = -1;
    double backdrill_diameter = 0;  // um
    int tertiary_from = -1;
    int tertiary_to = -1;
    double tertiary_diameter = 0;  // um

    bool has_tertiary() const { return tertiary_from != -1 || tertiary_to != -1 || tertiary_diameter != 0; }
    bool has_backdrill() const { return backdrill_from >= 0 || backdrill_to >= 0 || has_tertiary(); }
    std::array<ViaDrillCut, 2> cuts() const {
        return {{{normalize_span(backdrill_from, backdrill_to), backdrill_diameter},
                 {normalize_span(tertiary_from, tertiary_to), tertiary_diameter}}};
    }
    double drill_on(LayerSpan span) const;
    double hole_pitch(LayerSpan raw, const ViaPadstack& other, LayerSpan other_raw) const;
    LayerSpan two_face_span(LayerSpan raw, int num_layers) const;
};

// Copper already present in the DSN `wiring` section.
struct FixedWire {
    int net = -1;
    int layer = 0;
    double width = 0;
    std::vector<Vec2> pts;
    bool locked = false;  // Protect this wire from a local rip-up.
};
struct FixedVia {
    int net = -1;
    int padstack = -1;    // index into Board::vias
    Vec2 pos;
    // Plan item 66: optional per-instance via kind and inclusive span override (-1, -1 = inherit padstack).
    ViaKind kind = ViaKind::Through;
    int layer_from = -1;
    int layer_to = -1;
    bool locked = false;  // Protect this via from a local rip-up.
};

struct Net {
    std::string name;
    std::vector<int> pads;   // indices into Board::pads
    double width = 0;
    double clearance = 0;
    int via = -1;            // index into Board::vias (through via used by this net), -1 = none
    std::string class_name;
    // Narrowest track the design rules allow this net (a rule floor, see RuleFloor), 0 = none.
    // Neck-down never routes it narrower.
    double min_width = 0;
};

// A design rule the DSN can't carry (KiCad's custom rules, for example a high-voltage
// clearance), applied as a floor: every net it matches gets at least this width and
// clearance. `pattern` names a net class or a net; * and ? are wildcards, and case is
// ignored, as in KiCad's rule conditions.
struct RuleFloor {
    enum class Target { Class, Net };
    Target target = Target::Class;
    std::string pattern;
    double width = 0;       // um; 0 = no floor
    double clearance = 0;   // um; 0 = no floor
};

// Shell-style match: * any run, ? any one character; everything else literal, compared
// case-insensitively unless case_sensitive (KiCad's rule expressions ignore case).
bool glob_match(const std::string& pattern, const std::string& text, bool case_sensitive = false);
// A class pattern against a DSN class name, which KiCad writes as "A,B" for a net in several
// classes: matches the whole name or any one of its parts (ignoring case, as KiCad's DRC does).
bool class_matches(const std::string& pattern, const std::string& class_name);

// A copper pour as exported in (structure (plane NET (polygon LAYER ...) (window ...))).
// Only its outline matters to the router: vias placed inside it connect to the pour once
// KiCad refills it.
struct Plane {
    int net = -1;
    int layer = -1;
    std::vector<Vec2> outline;
    std::vector<std::vector<Vec2>> windows;  // holes in the pour
    bool generated = false;  // A proposed pour cannot give permission to route tracks.
};

// Where a pad's copper lies against the board outline (plan item 36). Only OnBoard pads are
// routed and counted: a pad that is not wholly inside the outline could not be manufactured.
enum class PadPlace {
    OnBoard,     // every shape wholly inside the outline and clear of every cut-out
    Outside,     // no shape reaches the board
    AcrossEdge,  // touches or crosses the outline
    InCutout,    // touches, crosses or lies in a cut-out
};
// "outside the board outline", "across the board outline", "in a cut-out of the board"; "" on the board.
const char* pad_place_text(PadPlace place);

// A pin a net lists that no placed component has: the reader could not give the net that pad.
struct PinNotFound {
    int net = -1;      // index into Board::nets
    std::string pin;   // the reference as the DSN gives it, quotes dropped ("TA-101-1")
};

struct Board {
    std::string name;               // as written after (pcb ...)
    std::string resolution_unit = "um";
    double resolution_value = 10;   // DSN (resolution <unit> <value>)
    std::vector<Layer> layers;
    std::vector<std::vector<Vec2>> boundaries;  // board outline polygon(s), even-odd
    // Holes cut through the board inside its outline. KiCad writes each as a structure-level
    // (keepout "" (polygon signal ...)), which the reader also keeps as a keepout on every layer.
    std::vector<Shape> cutouts;
    std::vector<Keepout> keepouts;
    std::vector<ViaPadstack> vias;
    std::vector<Pad> pads;
    std::vector<PadClearance> pad_clearances;
    std::vector<Net> nets;
    std::vector<FixedWire> fixed_wires;
    std::vector<FixedVia> fixed_vias;
    std::vector<Plane> planes;
    double default_width = 250;
    double default_clearance = 200;
    // Plan item 66: optional drill-pair, micro-via stack/stagger, backdrill, and via-in-pad rules.
    // Default-constructed rules are inactive, keeping legacy through-via boards zero-overhead.
    ViaSpanRules via_span_rules;
    // Refuse a new via that touches any pad, also on its own net (plan item 267). Without this
    // flag only a pad on more than one copper layer refuses it. Existing vias stay.
    bool forbid_via_in_pad = false;
    std::vector<std::string> warnings;
    // Pins the network section names that were not found, and the connections the design has
    // that the router therefore never sees: one for each such pin of a net (one fewer for a net
    // with no pin found at all). The router's own counts leave them out, so a caller must report
    // them beside those counts; a board with any is not routed in full.
    std::vector<PinNotFound> pins_not_found;
    int connections_not_attempted = 0;
    // Synthetic boards have no reader. Imported boards keep their diagnostics on copies.
    std::optional<InputFacts> input;

    int layer_index(const std::string& name) const;  // -1 if unknown
    int net_index(const std::string& name) const;    // -1 if unknown
    Box outline_bbox() const;
    bool inside_outline(Vec2 p) const;
    double dist_to_outline(Vec2 p) const;
    // Plan item 36: whether the pad's copper is wholly on the board. A pad that only touches
    // the outline or a cut-out (to within kZeroGap) is not. With no outline every pad is on
    // the board. A pad with no copper is judged by its position.
    PadPlace pad_place(const Pad& pad) const;
    // Resolution helpers for writing Specctra files.
    double units_per_um() const;
};

// Disconnect these parts on a what-if board. Keep the pads as obstacles.
// Return the number of nets that dropped from at least two on-board pads to fewer than two.
int exclude_part_terminals(Board& board, const std::set<std::string>& refs);

// Protect a named zone or rule area on its layer(s) from every net other than `net` (plan item 359).
struct ProtectedArea {
    std::string zone;
    std::string net;
    bool operator==(const ProtectedArea&) const = default;
};

// Raise the matched nets' width and clearance to each floor (never lowers them). Returns a
// warning per floor that matches no net. An invalid length throws std::invalid_argument.
std::vector<std::string> apply_rule_floors(Board& board, const std::vector<RuleFloor>& floors);

// Protect each named DSN keepout in `areas` so only its permitted net may enter it on its layer(s).
// Throws std::invalid_argument if a zone name or net name is empty, unknown, or conflicting.
void apply_protected_areas(Board& board, const std::vector<ProtectedArea>& areas);

// Unit name -> micrometres per unit (um, mm, cm, mil, inch). Returns 0 if unknown.
double unit_to_um(const std::string& unit);

}  // namespace kr
