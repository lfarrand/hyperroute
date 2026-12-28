// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/schematic_guided_place.hpp"

#include <variant>

namespace kr {

// Make one instance for each placement or move. Use the same board revision until the drop.
class PadAlignSnap {
public:
    using Pose = SchematicGuidedPlace::Pose;
    enum class Action { Place, Move };
    enum class Axis { X, Y };  // X gives a vertical line. Y gives a horizontal line.
    struct Guide {
        std::string active_id, peer_id;
        Vec2 active_um, peer_um;
        Axis axis;
        double coordinate_um;
    };
    // A straight edge is a capsule with zero radius. Keep round edges and arcs exact.
    using Edge = std::variant<Shape, KiCadArc>;
    struct Gap {
        std::string active_id, peer_id, layer;
        Edge active_edge, peer_edge;
        double actual_um, limit_um;
        bool pass;
    };
    struct Preview {
        std::optional<Pose> original;
        PlacementPart part;
        std::optional<Guide> guide;
        std::vector<SchematicGuidedPlace::Line> lines;
        std::optional<Gap> copper, courtyard;
        bool placement_ok = true;
        bool copper_ok = true;
        // Only a valid drop has board text. Use these bytes for the same revision.
        std::optional<std::string> accepted_board;
    };

    PadAlignSnap(const GuiDesign& design, std::size_t footprint, Action action, double tolerance_um);
    // Give the raw cursor position on each call. A locked part or an invalid pose has no preview.
    std::optional<Preview> preview(Pose cursor) const;

private:
    PlacementBoard board_;
    std::size_t index_;
    Action action_;
    double tolerance_;
    std::string source_, header_, footprint_, rules_text_;
    KiCadDesignRules rules_;
};

}  // namespace kr
