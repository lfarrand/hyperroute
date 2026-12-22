// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Semantic pin-1 orientation and connector-polarity silkscreen audit
// (Plan Item 197).
//
// Conventions:
//  * All board coordinates and distances are in micrometres (um) in KiCad's
//    native board frame (+X right, +Y down).
//  * Read-only: never modifies the input KiCadPcb.
//  * Strictly deterministic ordering and tie-breaking across platforms.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

enum class SemanticSilkscreenKind {
    HiddenPin1Marker,
    MissingPin1Marker,
    MisplacedPin1Marker,
    PolarityLabelMismatch,
};

const char* semantic_silkscreen_kind_name(SemanticSilkscreenKind kind);

struct SemanticSilkscreenFinding {
    SemanticSilkscreenKind kind = SemanticSilkscreenKind::MissingPin1Marker;
    std::string severity = "error";
    std::string component_ref;
    std::string component_uuid;
    std::string pin_number;
    std::string pin_function;
    std::string pin_uuid;
    std::string net_name;
    std::string glyph_kind;
    std::string glyph_text;
    std::string glyph_uuid;
    std::string layer;
    Vec2 position_um;
    std::optional<Vec2> pin_position_um;
    std::optional<double> distance_to_target_um;
    std::optional<double> distance_to_nearest_other_um;
    std::string reason;
};

struct SemanticSilkscreenCounts {
    int hidden_pin1_markers = 0;
    int missing_pin1_markers = 0;
    int misplaced_pin1_markers = 0;
    int polarity_label_mismatches = 0;

    int total() const {
        return hidden_pin1_markers + missing_pin1_markers +
               misplaced_pin1_markers + polarity_label_mismatches;
    }
};

struct SemanticSilkscreenOptions {
    // Maximum distance outside a component envelope to associate a board-level
    // silkscreen marker (gr_circle, gr_line, gr_arc, gr_poly, gr_rect, gr_text).
    double pin1_search_margin_um = 2500.0;
    // Maximum distance from a connector pad to associate a board-level polarity label.
    double connector_label_max_dist_um = 6000.0;
    // Tie margin |d2 - d1| below which a connector polarity label is ambiguous (0.5 mm).
    double polarity_tie_margin_um = 500.0;
    // Minimum clearance from exposed solder pad copper for a pin-1 marker to be visible.
    double pad_overlap_clearance_um = 0.0;
    // Minimum strict advantage for a pin-1 marker to be closer to its target pin.
    double pin1_strict_margin_um = 10.0;
    // Minimum clearance outside the opaque component body for a pin-1 marker to be visible.
    double body_visibility_margin_um = 0.0;
};

// One record per polarized terminal or connector label, including successful checks.
// KiCad stores the footprint pad name in pad_number and the schematic function in pinfunction.
struct PolarityDecision {
    std::string component_ref;
    std::string component_uuid;
    std::string pad_name;
    std::string pin_uuid;
    std::string pin_function;
    std::string net_name;
    std::string glyph_text;
    std::string glyph_uuid;
    std::string polarity;
    std::string reason;
};

struct SemanticSilkscreenReport {
    int polarized_components_checked = 0;
    int connectors_checked = 0;
    int polarity_labels_checked = 0;
    SemanticSilkscreenCounts counts;
    std::vector<SemanticSilkscreenFinding> findings;

    std::vector<PolarityDecision> polarity_decisions;

    bool passed() const {
        for (const auto& decision : polarity_decisions) {
            if (decision.polarity == "unassessed") return false;
        }
        return counts.total() == 0;
    }
};

class SemanticSilkscreenAudit {
public:
    explicit SemanticSilkscreenAudit(SemanticSilkscreenOptions options = {})
        : options_(options) {}

    SemanticSilkscreenReport run(const KiCadPcb& pcb) const;
    const SemanticSilkscreenOptions& options() const { return options_; }

private:
    SemanticSilkscreenOptions options_;
};

SemanticSilkscreenReport audit_semantic_silkscreen(
    const KiCadPcb& pcb,
    const SemanticSilkscreenOptions& options = {});

}  // namespace kr
