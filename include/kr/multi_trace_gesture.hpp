// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/router.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {

// Board coordinates in um. Pair the two selected pads or trace ends by net,
// never by screen position. The first and last legs give their layers.
struct TraceEnds {
    int net;
    Vec2 start, finish;
};

struct GestureLeg {
    Vec2 end;
    int layer;
    // At a layer change on a straight run, separate alternate rows by
    // this distance along the run, centred on end. Each net uses its via.
    double stagger_um = 0;
};

struct TraceGroup {
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
};

// Own the working board so neither the rules nor the obstacles can change
// between preview and acceptance. A new attempt invalidates the old preview.
class MultiTraceGesture {
public:
    explicit MultiTraceGesture(Board board, RouterOptions options = {});
    const Board& board() const { return board_; }
    const TraceGroup* preview() const { return pending_ ? &*pending_ : nullptr; }
    const std::string& reason() const { return reason_; }

    // The spine can run through any lane. The transverse offsets of the
    // selected ends must agree. The via floors supplement board drill pairs.
    bool prepare(std::span<const TraceEnds> ends, Vec2 origin, std::span<const GestureLeg> legs,
                 double min_drill_um = 0, double min_ring_um = 0);
    bool commit();
    bool undo();

private:
    Board board_;
    RouterOptions options_;
    std::optional<TraceGroup> pending_, previous_;
    std::string reason_;
};

}  // namespace kr
