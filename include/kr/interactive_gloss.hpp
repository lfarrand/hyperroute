// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/route_tidy.hpp"

namespace kr {

// A track is one complete polyline. Indices address the current NetRoute,
// or Board::fixed_wires / fixed_vias when fixed is true. Rebuild a selection
// after a commit, undo or redo. Joined pieces can change wire indices.
struct GlossItem {
    int net = -1;
    std::size_t index = 0;
    bool fixed = false;
    auto operator<=>(const GlossItem&) const = default;
};

struct GlossSelection {
    std::set<int> nets;
    std::set<GlossItem> tracks;
    std::set<GlossItem> vias;
};

struct GlossSegment {
    int layer;
    Vec2 a, b;
    double width_um;
};

// Both lists are in travel order. A join puts the replacement on one
// original track and leaves the other consumed tracks' after lists empty.
struct GlossTrackChange {
    GlossItem track;
    std::vector<GlossSegment> before, after;
};

struct GlossViaChange {
    GlossItem via;
    RoutedVia before, after;
};

struct GlossPreview {
    bool accepted = false;
    std::vector<GlossTrackChange> tracks;
    std::vector<GlossViaChange> vias;
    double length_delta_um = 0;
    int bend_delta = 0;
    int via_delta = 0;
    std::vector<Violation> blockers;
    std::vector<std::string> notes;
    // Count changed source polylines (including consumed joins) and vias.
    std::size_t adjustments() const;
};

// Own a board revision. The native document is read only at construction.
// Supply resolve_diff_pair_rules() results for pairs to be retraced. A
// RouterOptions::dru_engine, if supplied, must outlive this engine.
// Apply recomputes and verifies the request against the current revision.
class InteractiveGlossEngine {
public:
    InteractiveGlossEngine(Board board, RouteResult routes, RouterOptions options = {},
                           ProtectedIntent intent = {}, const KiCadPcb* pcb = nullptr,
                           std::vector<ResolvedPairRules> pairs = {});

    const Board& board() const { return board_; }
    const RouteResult& routes() const { return routes_; }
    GlossPreview preview_gloss(const GlossSelection& selection) const;
    GlossPreview preview_retrace(const GlossSelection& selection) const;
    GlossPreview apply_gloss(const GlossSelection& selection);
    GlossPreview apply_retrace(const GlossSelection& selection);
    bool undo();
    bool redo();

private:
    GlossPreview stage(const GlossSelection& selection, bool retrace, RouteResult& trial) const;
    GlossPreview apply(const GlossSelection& selection, bool retrace);

    Board board_;
    RouteResult routes_;
    RouterOptions options_;
    ProtectedIntent intent_;
    std::vector<ResolvedPairRules> pairs_;
    std::vector<RouteResult> undo_, redo_;
};

}  // namespace kr
