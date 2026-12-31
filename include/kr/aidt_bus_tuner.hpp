// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/dynamic_phase_hud.hpp"
#include <memory>

namespace kr {

enum class TuningStyle { Serpentine, Sawtooth, PhaseBump };

// Replace a straight, unlocked horizontal or vertical span. Stations are nm
// from its start, lateral offsets are along increasing board y (vertical
// spans use increasing x). The caller supplies an obstacle-free corridor
// including edge margin. max_offset_nm bounds the centreline from the trunk.
struct TuningLane {
    std::size_t segment;
    std::int64_t begin_nm, end_nm, max_offset_nm;
    int side;
    TuningStyle style;
};
struct PairEscape {
    std::int64_t neck_width_nm, neck_gap_nm, trunk_gap_nm;
    std::int64_t pin_run_nm;
    double max_neck_mm; // Per escape, includes the diagonal up to full width.
};
struct TuningGroup {
    TuningLane p;
    std::optional<TuningLane> n;
    TimingLimits limits;
    std::optional<PairEscape> escape = {};
    // Remaining route, including package, via and passive events. Mirror p
    // into n for a single-ended lane.
    std::vector<PhaseStep> prefix = {}, suffix = {};
};
struct BusTuneRequest {
    std::vector<TuningGroup> groups;
    double reference_ps;
    std::int64_t clearance_nm, min_width_nm;
};

// Preview and undo operate on complete immutable board snapshots. A failed
// group never leaks edits and a stale preview cannot overwrite a later edit.
class AiDTStudio {
    using Snapshot = std::shared_ptr<const KiCadPcb>;

  public:
    class Preview {
        friend class AiDTStudio;
        Snapshot base_, next_;
        KiCadEditSet edits_;
        std::vector<TimingHud> reports_;
        std::string error_;

      public:
        bool ok() const { return bool(next_); }
        const std::string& error() const { return error_; }
        const KiCadEditSet& edits() const { return edits_; }
        const std::vector<TimingHud>& reports() const { return reports_; }
    };
    explicit AiDTStudio(KiCadPcb board, std::optional<PairDelayCalibration> calibration = {});
    Preview preview(const BusTuneRequest&) const;
    bool commit(const Preview&);
    bool undo();
    bool redo();
    const KiCadPcb& board() const { return *live_; }

  private:
    Snapshot live_;
    StackupDelayModel stack_;
    std::vector<Snapshot> past_, future_;
};

} // namespace kr
