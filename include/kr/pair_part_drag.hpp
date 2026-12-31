// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <memory>
#include <set>
#include "kr/xsignal.hpp"
#include <string>
#include <variant>
#include <vector>

#include "kr/trace_drag.hpp"

namespace kr {

// Identify the coupled spans on the original board. Delay includes all
// tracks on each net plus the supplied fixed delay (vias, package, etc.).
struct DragPair {
    DragSegment p, n;
    double min_gap_um;
    double max_skew_ps;
    double max_delay_ps;
    std::vector<double> ps_per_mm;  // Indexed by board layer.
    // The live path replaces these fixed delays and the layer rates when it is available.
    double fixed_p_ps = 0, fixed_n_ps = 0;
};

// The caller owns a live pin table and path definitions. Copper always
// comes from the candidate Board in board coordinates, never a saved preview.
struct DragTiming {
    KiCadPcb pin_table;
    XSignalConfig paths;
    XSignalAuditOptions options;
};

// Supply locks absent from the DSN board, and limits for each affected pair.
struct PairPartRules {
    std::set<std::string> locked_parts;
    std::set<std::size_t> locked_pads;
    std::vector<DragPair> pairs;
    ProtectedIntent intent;
    std::shared_ptr<const DragTiming> timing = {};
};

class PairPartDrag {
public:
    using Selection = std::variant<std::string, DragSegment>;  // Reference or either leg.
    PairPartDrag(Board& board, Selection selection, PairPartRules rules,
                 const RouterOptions& options = {});
    PairPartDrag(const PairPartDrag&) = delete;
    PairPartDrag& operator=(const PairPartDrag&) = delete;

    // Absolute displacement from mouse-down, in um. For a pair move the
    // middle third of each selected span. Both ends remain fixed.
    bool preview(Vec2 delta);
    const Board& shown() const { return shown_; }
    XSignalAuditReport timing() const;
    bool preview_current() const;
    Vec2 last_legal() const { return delta_; }
    // Accept the displayed position, even after a blocked cursor sample.
    bool finish();
    void cancel();
    bool undo();

private:
    enum class State { Dragging, Applied, Closed };
    Board& board_;
    Selection selection_;
    PairPartRules rules_;
    RouterOptions options_;
    Board original_, shown_;
    XSignalAuditReport timing_;
    Vec2 delta_{};
    State state_ = State::Dragging;
};

}  // namespace kr
