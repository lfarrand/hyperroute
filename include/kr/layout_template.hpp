// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Layout templates from IC datasheets (plan item 388), and the plan that they give for one board.
//
// tools/part_data_fetch.py --layout-cache writes the templates. A template never holds a value that
// the datasheet does not give: an unknown dimension is null in the file and empty here.
// Template coordinates are in mm, y up, as the front of the board shows the IC. Figure coordinates
// have no unit. They give a direction only.

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

inline constexpr int kLayoutTemplateSchemaVersion = 1;
inline constexpr std::string_view kLayoutTemplateKind = "hyperroute_layout_templates";
inline constexpr std::string_view kLayoutExposedPad = "EP";  // the pin number of a thermal pad

struct LayoutCitation {
    int page = 0;
    std::string section;
    std::string figure;
    std::string text;
};

struct LayoutTemplatePin {
    std::string number;
    std::string name;
    std::string function;
    std::optional<Vec2> position_mm;
    std::optional<Vec2> figure_xy;
    LayoutCitation citation;
};

struct LayoutTerminal {
    std::string node;  // a pin name of the IC, or a net that only the parts have
    std::string pad;   // empty if each pad is permitted
};

struct LayoutTemplatePart {
    std::string id;
    std::string kind;
    std::string role;
    std::string topology_basis;
    std::vector<LayoutTerminal> terminals;
    std::vector<std::string> near_pins;
    std::optional<Vec2> position_mm;  // center of the pads
    std::optional<double> angle_deg;  // from the pad of the first terminal to the pad of the second one
    std::optional<double> max_distance_mm;
    std::optional<Vec2> figure_xy;
    bool opposite_side = false;
    std::vector<LayoutCitation> citations;
};

struct LayoutCopperRule {
    std::string type;       // "path", "thermal_vias", "pour", "keepout" or "separation"
    std::string node;       // empty for a keepout, and for a pour if the source names no net
    std::string from_node;  // separation
    std::string style;      // path: "short_wide", "short" or "kelvin"
    std::string where;      // thermal_vias: "under_pad", "around", "at_parts" or "positions"
    std::string layer;      // pour: "same", "opposite" or "inner". Empty if unknown
    std::optional<double> width_mm, drill_mm, pitch_mm, min_mm;
    std::optional<int> count;
    std::vector<Vec2> polygon_mm;
    std::vector<Vec2> positions_mm;
    std::vector<std::string> blocks;  // keepout: "parts", "tracks", "vias"
    std::vector<LayoutCitation> citations;
};

struct LayoutTemplate {
    std::string mpn;
    std::string package;
    std::string device_kind;
    std::string provider;
    bool reviewed = false;
    std::string file, title, revision, sha256, source_url;
    std::optional<LayoutCitation> figure;
    std::vector<LayoutTemplatePin> pins;
    std::vector<LayoutTemplatePart> parts;
    std::vector<LayoutCopperRule> copper;
    std::vector<std::string> unknown;
};

// Read the file strictly. `out` changes only if the complete file is valid.
bool parse_layout_templates_json(std::string_view text, std::vector<LayoutTemplate>& out,
                                 std::string* error = nullptr);

// The transform from the template to the footprint of the IC: turn, scale, move. All in um.
struct LayoutFrame {
    int turn_deg = 0;    // a quarter turn
    double scale = 1.0;  // for a figure, only the direction has a meaning
    Vec2 from{};         // center of the pins in the template
    Vec2 to{};           // center of the same pins in the footprint
    double error_um = 0.0;  // the largest distance between a pin and its pad

    Vec2 apply(Vec2 p) const;
};

// Find the quarter turn that puts the pins on the pads. Empty if fewer than `least` pins are given,
// or if no turn is clearly the best. With `fixed_scale`, the points have a unit and must agree.
std::optional<LayoutFrame> fit_layout_frame(const std::vector<std::pair<Vec2, Vec2>>& pins, bool fixed_scale);

// --- The plan for one board ---

enum class LayoutMatchState { Matched, Partial, Ambiguous, PinMismatch };
const char* layout_match_state_name(LayoutMatchState state);

struct LayoutPartMatch {
    std::string id;
    std::string role;
    std::string ref;       // empty if no part of the board matches
    std::string reason;    // why there is no part
    int alternatives = 0;  // other parts that join the same nets
};

struct LayoutIcMatch {
    std::string ic_ref;
    LayoutMatchState state = LayoutMatchState::Matched;
    std::string reason;
    std::optional<LayoutTemplate> source;      // empty if more than one template matches
    std::map<std::string, std::string> nets;   // node -> net of the board
    std::vector<LayoutPartMatch> parts;        // in the order of the template
    std::vector<std::string> notes;
    std::optional<LayoutFrame> frame;          // from pin positions with a unit
    std::optional<LayoutFrame> figure_frame;   // from the labels of the figure
};

// One pad of a part that must be near one of the pads of an anchor part.
struct LayoutPull {
    std::string net;
    int pad = 0;  // index in PlacerPart::pins
    std::string anchor_ref;
    std::vector<int> anchor_pads;
};

// The position of one supporting part. All coordinates are in the frame of the IC footprint, so the
// same target serves a rotated IC and an IC on the back.
struct LayoutTarget {
    std::string part_ref;
    std::string ic_ref;
    std::string part_id;
    int rank = 0;                    // the order in the group
    bool exact = false;              // The source gives a position. Otherwise only the pulls apply.
    Vec2 offset_um{};                // center of the pads of the part
    std::optional<double> angle_deg; // direction from first_pad to second_pad. Empty if the source gives none
    int first_pad = 0;
    int second_pad = 1;
    bool opposite_side = false;
    std::vector<LayoutPull> pulls;
    std::optional<Vec2> direction;   // from the center of the IC, from a figure
    std::optional<double> limit_um;  // distance between the pads of each pull
};

struct LayoutPlan {
    bool enabled = false;
    std::vector<LayoutIcMatch> matches;   // in the order of the IC references
    std::vector<LayoutTarget> targets;  // by IC, then by rank
};

// --- The measured result ---

struct LayoutPullResult {
    std::string net;
    std::string anchor_ref;
    double distance_um = 0.0;  // between the centers of the pads
};

struct LayoutPartResult {
    LayoutTarget target;
    bool fixed = false;
    bool placed = true;
    bool side_met = true;
    double deviation_um = 0.0;         // exact targets
    std::optional<double> turn_error_deg;
    std::vector<LayoutPullResult> pulls;
    std::optional<double> direction_error_deg;
    bool measurable = true;            // false if the source gives no limit and no position
    bool met = true;                   // has a meaning only if `measurable`
    std::vector<std::string> constraints;  // what prevents the suggested position
};

struct LayoutPlacementReport {
    bool released = false;  // the control placed more parts or routed more connections
    std::string stopped;    // why the placer stopped before it placed a part
    std::vector<LayoutIcMatch> matches;
    std::vector<LayoutPartResult> parts;
    std::string release_reason{};  // when the complete layout trial lost connections

    std::string to_json() const;
};

// One line for each IC, and one for each part that is not as the source asks.
std::string layout_placement_messages(const LayoutPlacementReport& report);

}  // namespace kr
