// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <vector>

#include "kr/route_tidy.hpp"

namespace kr {

enum class DragMode { Walkaround, AllowShove };

// Use the wire index and the index of its first point before the move.
struct DragSegment {
    std::size_t wire;
    std::size_t point;
    bool operator==(const DragSegment&) const = default;
};

struct SegmentMove {
    DragSegment source;
    int net;
    int layer;
    double width_um;
    Vec2 start, end;
    std::vector<Vec2> path;  // Includes both fixed ends.
};

struct DragPreview {
    // The first entry is the selected segment. All other entries are shoves.
    std::vector<SegmentMove> moves;
    std::vector<Violation> obstacles;
    bool legal() const { return !moves.empty() && obstacles.empty(); }
};

// Keep the board and rule engine alive for one gesture. Supply the tuning
// and pair data that the board does not store in ProtectedIntent.
class TraceDrag {
public:
    TraceDrag(Board& board, DragSegment selected, const ProtectedIntent& intent = {},
              const RouterOptions& options = {}, const KiCadPcb* pcb = nullptr);
    TraceDrag(const TraceDrag&) = delete;
    TraceDrag& operator=(const TraceDrag&) = delete;

    // The path must go through the cursor. Allow at most four other wires,
    // one segment per wire. Each shove can move a segment up to 2000 um.
    DragPreview preview(Vec2 cursor, DragMode mode = DragMode::Walkaround,
                        const std::vector<DragSegment>& permitted = {}) const;
    DragPreview finish(Vec2 cursor, DragMode mode = DragMode::Walkaround,
                       const std::vector<DragSegment>& permitted = {});
    void cancel();
    bool undo();

private:
    enum class State { Dragging, Applied, Closed };
    bool unchanged() const;
    bool movable(DragSegment segment) const;

    Board& board_;
    DragSegment selected_;
    RouterOptions options_;
    ProtectedIntent intent_;
    std::vector<FixedWire> expected_, original_;
    std::vector<FixedVia> vias_;
    std::vector<std::string> names_;
    State state_ = State::Dragging;
};

}  // namespace kr
