// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/manual_trace.hpp"

namespace kr {

struct TraceViaPreview {
    int padstack, from_layer, to_layer;
    double from_width_um, to_width_um;
    double diameter_um, drill_um;
    LayerSpan span;
    ViaKind kind;

    bool operator==(const TraceViaPreview&) const = default;
};

struct TraceLeg {
    Vec2 from, to;
    TracePreview track;
    std::optional<TraceViaPreview> via;
};

// Keep the board and the rule engine alive until Undo. Use board pad indices.
class TraceViaInsert {
public:
    TraceViaInsert(Board& board, int start_pad, int layer, const RouterOptions& options = {});

    bool active() const { return command_.active(); }
    int net() const { return command_.net(); }
    int layer() const { return command_.layer(); }
    const std::vector<TraceLeg>& draft() const { return draft_; }
    const std::optional<TraceLeg>& pending() const { return pending_; }

    // A new cursor position replaces the previous selection. A blocked position
    // has no pending leg. Move the cursor again or cancel the command.
    TracePreview preview(Vec2 cursor);
    TracePreview press_v(Vec2 cursor, TraceTransition via);
    TracePreview preview_pad(int pad);
    TracePreview click();   // Add the selected corner or via to the draft.
    TracePreview accept();  // Apply the draft and the last leg to the selected pad.
    void cancel();
    bool undo() { return command_.undo(); }

private:
    TracePreview select(Vec2 cursor, std::optional<TraceTransition> via, int pad);
    TracePreview apply(bool finish);
    std::optional<TracePreview> replay_error(ManualTrace& trial) const;
    TracePreview refuse(Vec2 at, const char* reason) const;

    Board& board_;
    RouterOptions options_;
    int start_, start_layer_;
    ManualTrace command_;
    Vec2 cursor_{};
    std::vector<TraceLeg> draft_;
    std::optional<TraceLeg> pending_;
    int destination_ = -1;
};

}  // namespace kr
