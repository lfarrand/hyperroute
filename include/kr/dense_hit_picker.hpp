// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/canvas_focus_notes.hpp"

#include <set>

namespace kr {

// Use the same nonempty document key for all shapes of one object. Supply the
// actual courtyard for a part and the actual cutouts in Shape::holes.
struct DensePrimitive {
    std::string key;
    GuiPcbObject object;
    bool locked = false;
};

struct DensePickView {
    GuiCamera camera;
    CanvasFocus focus;
    SelectionFilter filter;
    std::set<std::string, std::less<>> hidden;
};

class DenseHitPicker {
public:
    using Hits = std::vector<std::string>;
    enum class Direction { Forward, Backward };

    // Replace the immutable geometry on each board revision. Layer indices
    // refer to the supplied front-to-back stack, as in GuiPcb::layers().
    void load(std::uint64_t revision, std::vector<std::string> layers,
              std::vector<DensePrimitive> primitives);
    // The caller can reduce the index budget on a memory-constrained view.
    void build_after_frame(std::size_t entry_budget = max_entries);
    void invalidate();
    bool ready() const { return !cells_.empty(); }

    // Coordinates and cycle tolerance are in pixels. The tolerance never
    // expands a shape or closes a hole.
    Hits scan(const DensePickView& view, Vec2 pixel) const;
    Hits hits(const DensePickView& view, Vec2 pixel) const;
    std::optional<std::string> cycle(const DensePickView& view, Vec2 pixel,
                                     Direction direction = Direction::Forward,
                                     double tolerance_px = 2.0);

private:
    static constexpr std::size_t side = 64;
    static constexpr std::size_t spill = side * side;
    static constexpr std::size_t max_entries = 262144;  // Includes the spill list.
    std::vector<std::vector<std::size_t>> cells_;
    Box bounds_;
    std::uint64_t revision_ = 0;
    std::vector<std::string> layers_;
    std::vector<DensePrimitive> primitives_;

    struct Cycle {
        std::uint64_t revision;
        GuiCamera camera;
        CanvasView view;
        Vec2 anchor;
        Hits keys;
        std::size_t position;
    };
    std::optional<Cycle> cycle_;

    std::size_t cell(Vec2 p) const;
    Hits query(const DensePickView& view, Vec2 pixel, bool indexed) const;
};

}  // namespace kr
