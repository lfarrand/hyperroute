// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pns_shove.hpp"
#include "kr/stackup_dispersion.hpp"

namespace kr {

struct LoopAttributes {
    bool keep_loop = false, is_power_or_gnd_ring = false, is_rf_shield_ring = false;
    bool protected_ring() const { return keep_loop || is_power_or_gnd_ring || is_rf_shield_ring; }
};

struct LoopPolicy {
    std::map<int, LoopAttributes> nets;
    std::map<std::string, LoopAttributes> classes;
};

// The connected new stroke is already staged separately and is never edited.
// Only rewrites old, on-grid copper. Returns the number of old pieces removed.
// An optional host revision table is remapped along with surviving pieces.
// Unstamped items predate recorded revisions. Ties use stable item IDs.
using CopperRevisions = std::map<PnsId, std::uint64_t>;
std::size_t remove_redundant_loops(PnsLayout& old, int net, const NetRoute& stroke,
                                   const LoopPolicy& policy = {}, CopperRevisions* revisions = nullptr);

struct ImpedanceBinding {
    std::string region;
    double frequency_hz = 1e9, z0 = 50, zdiff = 100;
    double min_width_um = 60, max_width_um = 600;
    // Edge gap follows the single-ended width with a fabrication floor.
    double gap_ratio = 1, min_gap_um = 100;
};

struct BoundDimensions {
    double width_um, pair_width_um, gap_um;
};

struct InteractiveRun {
    int layer;
    std::vector<Vec2> points;
    // For an arc specify two endpoints and the point on the sweep.
    std::optional<Vec2> mid = {};
};

struct InteractiveStroke {
    int net = -1;
    std::vector<InteractiveRun> runs;
    int mate = -1; // For pairs supply straight centre-line runs.
    int via = -1;  // Otherwise use the net's via.
    bool gloss = true;
    std::optional<PnsId> shove;
    Vec2 delta_um{};
    PnsMode mode = PnsMode::PushAndShove;
};

class InteractiveLoopRouter {
public:
    InteractiveLoopRouter(PnsLayout initial, const StackupModel& model, ImpedanceBinding binding,
                          LoopPolicy policy = {}, RouterOptions options = {});
    BoundDimensions dimensions(int layer) const;
    // A failed sample invalidates any previous draft. Invalid stackup or
    // malformed geometry throws, a blocked gesture returns false.
    bool preview(const InteractiveStroke& stroke);
    const PnsLayout& shown() const { return draft_ ? draft_->layout : committed(); }
    const PnsLayout& committed() const { return history_[cursor_].layout; }
    bool commit();
    void cancel() { draft_.reset(); }
    bool undo();
    bool redo();

private:
    struct Snapshot {
        PnsLayout layout;
        CopperRevisions revisions;
    };
    std::vector<Snapshot> history_;
    std::uint64_t revision_ = 0;
    std::size_t cursor_ = 0;
    std::optional<Snapshot> draft_;
    ImpedanceSynthesizer solver_;
    ImpedanceBinding binding_;
    LoopPolicy policy_;
    RouterOptions options_;
};

} // namespace kr
