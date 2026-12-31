// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 66: blind, buried, and micro-via spans, drill-pair rules, via-in-pad policy,
// backdrill/stub-span metadata, and deterministic span parsing/validation.
//
// Layer indices follow Board::layers: 0 is the top copper layer (F.Cu) and
// num_layers - 1 is the bottom copper layer (B.Cu). A default LayerSpan {-1, -1}
// represents a full-stackup through-via (0 .. num_layers - 1) so boards that do not
// declare partial-span vias stay 100% compatible with zero overhead.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct Board;
struct KiCadPcb;
struct Pad;
struct ViaPadstack;
struct FixedVia;
struct RouteResult;

enum class ViaKind : std::uint8_t {
    Through = 0,
    Blind = 1,
    Buried = 2,
    Micro = 3,
};

// Canonical lowercase name: "through", "blind", "buried", "micro".
const char* via_kind_name(ViaKind kind);

// Case-insensitive parser for via kind ("through", "blind", "buried", "micro", "microvia", "uvia").
bool parse_via_kind(std::string_view text, ViaKind& out);

// Inclusive physical copper layer interval [from, to]. {-1, -1} means default full-stackup.
struct LayerSpan {
    int from = -1;
    int to = -1;

    constexpr bool is_default() const { return from < 0 && to < 0; }
    constexpr bool well_formed() const { return from >= 0 && to >= from; }
    constexpr bool valid(int num_layers) const {
        return num_layers > 0 && from >= 0 && to >= from && to < num_layers;
    }
    constexpr int layer_step() const { return to - from; }
    constexpr bool is_full_through(int num_layers) const {
        return num_layers > 0 && from == 0 && to == num_layers - 1;
    }
    constexpr bool touches_outer(int num_layers) const {
        return num_layers > 0 && (from == 0 || to == num_layers - 1);
    }
    constexpr bool contains(int layer) const { return well_formed() && layer >= from && layer <= to; }
    constexpr bool operator==(const LayerSpan&) const = default;
};

// Native outer-face operations remove the named stop foil inclusively.
// A missing face has stop -1 and diameter zero. Stops are board layer indices.
struct ViaCuts {
    int top_cut_end_layer = -1, bottom_cut_end_layer = -1;
    double top_drill_mm = 0, bottom_drill_mm = 0;
    bool any() const { return top_cut_end_layer != -1 || bottom_cut_end_layer != -1; }
    bool operator==(const ViaCuts&) const = default;
};

// Throws if the plated barrel or either operation is not representable.
LayerSpan surviving_via_span(LayerSpan barrel, int layer_count, const ViaCuts& cuts);
ViaCuts read_via_cuts(const KiCadPcb& pcb, std::size_t via_index);

// Normalize two layer endpoints into ascending [min, max]. Both negative -> default {-1, -1}.
// Exactly one negative endpoint is preserved as-is so validators can reject half-specified spans.
constexpr LayerSpan normalize_span(int a, int b) {
    if (a < 0 && b < 0) return {-1, -1};
    if (a < 0 || b < 0) return {a, b};
    return a <= b ? LayerSpan{a, b} : LayerSpan{b, a};
}

// True when two layer spans share at least one physical copper layer.
// Default {-1, -1} represents full-stackup through copper and overlaps any well-formed/default span.
constexpr bool spans_overlap(LayerSpan a, LayerSpan b) {
    if (a.is_default()) return b.is_default() || (b.from >= 0 && b.to >= 0);
    if (b.is_default()) return a.from >= 0 && a.to >= 0;
    if (a.from < 0 || a.to < 0 || b.from < 0 || b.to < 0) return false;
    const int a0 = a.from <= a.to ? a.from : a.to;
    const int a1 = a.from <= a.to ? a.to : a.from;
    const int b0 = b.from <= b.to ? b.from : b.to;
    const int b1 = b.from <= b.to ? b.to : b.from;
    return (a0 >= b0 ? a0 : b0) <= (a1 <= b1 ? a1 : b1);
}

// True when two non-degenerate spans share exactly one endpoint layer with no interior overlap
// (e.g. L0-L1 and L1-L2 for stacked or staggered sequential micro-vias).
constexpr bool spans_adjacent(LayerSpan a, LayerSpan b) {
    if (a.from < 0 || a.to < 0 || b.from < 0 || b.to < 0) return false;
    const int a0 = a.from <= a.to ? a.from : a.to;
    const int a1 = a.from <= a.to ? a.to : a.from;
    const int b0 = b.from <= b.to ? b.from : b.to;
    const int b1 = b.from <= b.to ? b.to : b.from;
    if (a0 == a1 || b0 == b1) return false;
    return a1 == b0 || b1 == a0;
}

// True when a via with `span` has copper/barrel on `layer` (`layer == -1` means all layers).
constexpr bool via_touches_layer(LayerSpan span, int layer) {
    if (layer < 0) return true;
    if (span.is_default()) return true;
    if (span.from < 0 || span.to < 0) return false;
    const int lo = span.from <= span.to ? span.from : span.to;
    const int hi = span.from <= span.to ? span.to : span.from;
    return layer >= lo && layer <= hi;
}

// Allowed drill pair and manufacturing constraints for one (kind, layer_from, layer_to) span.
struct DrillPairRule {
    ViaKind kind = ViaKind::Through;
    int layer_from = -1;               // inclusive physical layer index (-1, -1 = full stackup for Through)
    int layer_to = -1;                 // inclusive physical layer index
    double min_diameter_um = 0.0;      // minimum annular copper diameter (0 = no floor)
    double min_drill_um = 0.0;         // minimum finished drill diameter (0 = no floor)
    // Micro-via rules (active when kind == ViaKind::Micro):
    int max_microvia_span = 1;         // max dielectric steps per micro-via (IPC default <= 1)
    bool allow_stacked = true;         // whether consecutive adjacent micro-vias may share XY
    int max_stacked_microvias = 2;     // max consecutive stacked micro-vias (<= 1 forbids stacking)
    double min_stagger_um = 0.0;       // min centre-to-centre spacing for staggered adjacent micro-vias
    // Optional backdrill and stub-span metadata:
    bool backdrill_allowed = false;    // whether controlled-depth backdrilling is allowed on this drill pair
    int max_stub_layers = -1;          // max unused barrel layers beyond connected layers (-1 = unchecked)
    double max_stub_um = -1.0;         // optional physical stub limit in um (-1 = unchecked)
    // Optional net-class filter (empty = applies to all nets; matched via class_matches()).
    std::string net_class;

    constexpr LayerSpan resolved_span(int num_layers) const {
        if (layer_from < 0 && layer_to < 0 && kind == ViaKind::Through)
            return {0, num_layers > 0 ? num_layers - 1 : 0};
        return normalize_span(layer_from, layer_to);
    }
};

// Pad-finish requirement when via-in-pad is permitted.
enum class ViaInPadCapMode : std::uint8_t {
    Any = 0,                      // bare or plugged/capped via allowed
    RequirePluggedOrCapped = 1,   // requires filled/plugged & capped via (IPC-4761 Type VII)
};

// Via-in-pad permission hierarchy. Default is inactive on legacy boards; once active
// (`enforce = true` or any rule populated), via-in-pad is forbidden unless explicitly allowed
// at pad, footprint, net-class, or global scope (most specific wins; explicit forbid beats
// broader allow) and compatible with `cap_mode`.
struct ViaInPadPolicy {
    bool enforce = false;
    bool allow_global = false;
    ViaInPadCapMode cap_mode = ViaInPadCapMode::RequirePluggedOrCapped;
    std::vector<std::string> allowed_footprints;    // glob patterns matched against Pad::ref
    std::vector<std::string> forbidden_footprints;  // glob patterns matched against Pad::ref
    std::vector<std::string> allowed_pads;          // glob patterns matched against "REF-PIN"
    std::vector<std::string> forbidden_pads;        // glob patterns matched against "REF-PIN"
    std::vector<std::string> allowed_net_classes;   // patterns matched via class_matches()
    std::vector<std::string> forbidden_net_classes; // patterns matched via class_matches()
    bool allow_through_hole_pad = false;            // drilling into multi-layer/TH pads stays forbidden by default

    bool active() const {
        return enforce || allow_global || !allowed_footprints.empty() || !forbidden_footprints.empty() ||
               !allowed_pads.empty() || !forbidden_pads.empty() || !allowed_net_classes.empty() ||
               !forbidden_net_classes.empty();
    }
};

// Board-level partial-span via, micro-via, backdrill, and via-in-pad rules.
struct ViaSpanRules {
    std::vector<DrillPairRule> drill_pairs;
    bool enforce_drill_pairs = false;  // when true, every via must match a DrillPairRule
    // Board-wide micro-via stacking / staggering defaults:
    bool allow_stacked_microvias = true;
    int max_stacked_microvias = 2;     // <= 1 forbids stacking
    double min_stagger_um = 0.0;       // min centre-to-centre distance for staggered adjacent micro-vias
    double stack_alignment_tol_um = 1.0;  // max centre offset (um) treated as concentrically stacked
    // Board-wide backdrill / stub-span defaults (-1 = unchecked):
    bool backdrill_allowed = false;
    int max_stub_layers = -1;
    double max_stub_um = -1.0;
    double dielectric_thickness_um = 0.0;  // average dielectric step thickness for max_stub_um checks
    // Via-in-pad policy:
    ViaInPadPolicy via_in_pad;

    bool enabled() const {
        return enforce_drill_pairs || !drill_pairs.empty() || !allow_stacked_microvias ||
               max_stacked_microvias != 2 || min_stagger_um > 0.0 || max_stub_layers >= 0 ||
               max_stub_um >= 0.0 || backdrill_allowed || via_in_pad.active();
    }
};

struct ViaSpanParseResult {
    bool ok = false;
    DrillPairRule rule;
    std::string error;
};

struct ViaSpanIssue {
    std::string code;     // machine-readable category (e.g. "invalid_span", "forbidden_drill_pair", "microvia_stack_depth", "via_in_pad", "stub_span")
    std::string message;  // human-readable explanation
    int net = -1;
    Vec2 where{};
};

struct ViaInPadDecision {
    bool allowed = false;
    std::string reason;
};

// Resolve the inclusive layer span of a ViaPadstack or FixedVia on `board` (or given `num_layers`).
LayerSpan resolve_via_span(const ViaPadstack& via, int num_layers);
LayerSpan resolve_via_span(const Board& board, const ViaPadstack& via);
LayerSpan resolve_via_span(const Board& board, const FixedVia& via);
ViaKind resolve_via_kind(const Board& board, const FixedVia& via);

// Effective copper/barrel span of a ViaPadstack after subtracting a valid backdrill (if any).
// Returns the raw resolved span if no valid backdrill is declared.
LayerSpan effective_via_span(const ViaPadstack& via, int num_layers);
LayerSpan effective_via_span(const Board& board, const ViaPadstack& via);
LayerSpan effective_via_span(const Board& board, const FixedVia& via);

bool via_touches_layer(const Board& board, const ViaPadstack& via, int layer);
bool via_touches_layer(const Board& board, const FixedVia& via, int layer);

// True when the board uses only default full-stackup through vias and has no active ViaSpanRules.
bool is_through_only_board(const Board& board);

// Parse a deterministic via-span specification string against `board.layers`:
//   "<from_layer>:<to_layer>:<kind>"
//   "<from_layer>:<to_layer>:<kind>:<min_diameter_um>:<min_drill_um>"
// Examples: "F.Cu:In1.Cu:micro", "In1.Cu:In2.Cu:buried", "F.Cu:B.Cu:through", "F.Cu:In1.Cu:blind:350:150".
ViaSpanParseResult parse_via_span_spec(const Board& board, std::string_view spec);

// Evaluate `ViaInPadPolicy` for placing a via of `net` inside `pad` (`multilayer` = through-hole pad).
ViaInPadDecision evaluate_via_in_pad(const Board& board, const Pad& pad, int net, bool multilayer,
                                     bool via_plugged_or_capped, const ViaInPadPolicy& policy);

// Find a matching DrillPairRule for (kind, span, net_class), or nullptr if none matches.
const DrillPairRule* match_drill_pair(const ViaSpanRules& rules, ViaKind kind, LayerSpan span,
                                      const std::string& net_class, int num_layers);

// Validate drill-pair rules, padstack spans, backdrill metadata, fixed vias, micro-via stacking,
// and via-in-pad rules on `board`.
std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board, const ViaSpanRules& rules);
std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board);

// Supply the original board. Apply the removal masks and kept wire parts once.
// Validate board rules plus all routed vias in `result` (drill pairs, micro-via stack/stagger,
// via-in-pad, and backdrill/max stub-span against connected wires and pads).
std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board, const RouteResult& result,
                                                  const ViaSpanRules& rules);
std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board, const RouteResult& result);

namespace detail {
// The verifier already has the final fixed copper and checks routed vias against pads separately.
std::vector<ViaSpanIssue> validate_written_via_spans(const Board& board, const RouteResult& result,
                                                     double same_net_hole_gap);
}

}  // namespace kr
