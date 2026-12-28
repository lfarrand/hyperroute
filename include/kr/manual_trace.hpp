// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kr/router.hpp"

namespace kr {

struct TraceTransition {
    int padstack;
    int to_layer;
};

struct TracePreview {
    int net = -1;
    int layer = -1;  // Layer of the segment before the optional via.
    double width_um = 0;
    double clearance_um = 0;  // Includes the margin for fixed copper.
    std::string width_rule;
    std::string clearance_rule;
    std::vector<Violation> obstacles;

    bool legal() const { return net >= 0 && obstacles.empty(); }
};

// One command owns one gesture. Keep the board and its rule engine alive.
// Use pad indices from Board::pads. All coordinates and sizes are in um.
class ManualTrace {
public:
    ManualTrace(Board& board, int start_pad, int layer, const RouterOptions& options = {});
    ManualTrace(const ManualTrace&) = delete;
    ManualTrace& operator=(const ManualTrace&) = delete;

    bool active() const { return state_ == State::Drawing; }
    int net() const { return net_; }
    int layer() const { return layer_; }

    // Move the cursor. A blocked preview does not change the path.
    TracePreview preview(Vec2 cursor, std::optional<TraceTransition> via = {}) const;
    // Add a corner and an optional via at that corner. A refusal ends the gesture.
    TracePreview append(Vec2 cursor, std::optional<TraceTransition> via = {});
    // Add the last segment to the pad and apply all copper in one operation.
    TracePreview finish(int destination_pad);
    void cancel();
    // Undo only if the board still has the copper that this command left on it.
    bool undo();

private:
    enum class State { Drawing, Applied, Closed };
    TracePreview evaluate(Vec2 cursor, std::optional<TraceTransition> via, RouteResult& path) const;
    bool copper_unchanged() const;

    Board& board_;
    RouterOptions options_;
    int start_, start_layer_, layer_;
    int net_ = -1;
    std::string name_;
    Vec2 origin_{}, cursor_{};
    State state_ = State::Closed;
    NetRoute draft_;
    std::vector<FixedWire> wires_;
    std::vector<FixedVia> vias_;
};

}  // namespace kr
