// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace kr {

// Read-only overlay on an expandable screen plane. Coordinates are pixels, Y down.
// Supply instance-qualified IDs and single-line UTF-8 text. The renderer measures
// the unrotated text at font_px before applying the readability floor.
struct SchematicOverviewLod {
    enum class Tier { Overview, SheetMid, Detail, CloseUp };
    enum class Kind {
        Power, GlobalLabel, HierarchicalSheetPin, CriticalClock, DiffNet,
        LocalNetLabel, RefDes, Value, MPN, Footprint, PinName, PinNumber
    };

    struct Label {
        std::string object_id, text;
        Kind kind;
        int x_px, y_px;  // Fixed centre anchor, including any mirror transform.
        int width_px, font_px;
        std::string net_id = {}, component_id = {};
        bool vertical = false;
    };

    struct Options {
        double px_per_mm = 1, scale_factor = 1;
        std::optional<std::size_t> symbol_count;  // Known small sheets show all kinds.
        int pad_px = 2, min_font_px = 10;
        std::set<std::string> focused_nets, focused_components;
    };

    // Half-open padded rectangle. Touching edges are legal.
    struct Box {
        std::int64_t left, top, right, bottom;
        bool overlaps(const Box& other) const;
    };

    struct Placement {
        Label label;
        Box box;  // At the anchor for rejected labels.
        int font_px;
        bool focused, dimmed;
        bool extended_leader = false;  // All five local slots were occupied.
    };

    struct Culled {
        Placement placement;
        // Empty for tier suppression, otherwise the first blocker at the anchor.
        std::optional<std::string> occluded_by_id;
    };

    struct Metrics {
        std::size_t overlap_count = 0;
        double selected_net_preserved_pct = 100;
        double label_density = 0;  // Padded area / enclosing area of visible boxes.
    };

    struct Layout {
        Tier tier;
        int pad_px;
        std::vector<Placement> visible_labels;
        std::vector<Culled> culled_labels;
        Metrics readability_metrics;
        std::string json() const;
        std::string svg() const;  // Before and after at the same scale.
    };

    // Invalid scales, padding, IDs or text dimensions throw std::invalid_argument.
    static Tier classify(const Options& options);
    static Layout layout(std::span<const Label> labels, const Options& options);
};

}  // namespace kr
