// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/multiphysics_spec_oplog.hpp"

namespace kr::study {

enum class Preset { heat_plate, via_stress, cavity_resonance, coil_proximity };
struct Readout {
    std::string quantity, unit;
    double value = 0, energy_j = 0;
    double equilibrium = 0; // absolute normalized balance residual
    double cell_size_m = 0, plot_value = 0;
    bool operator==(const Readout&) const = default;
};

// Host-driven controller. The spec exposes slider names, SI units and limits.
// Readouts are analytical previews under the preset's stated assumptions.
class PhysicsPlay {
public:
    explicit PhysicsPlay(Preset preset);
    const OpLog& log() const { return log_; }
    std::string hover(const std::string& boundary) const;
    const Readout& readout() const { return readout_; }
    const std::array<std::size_t, 4>& evaluations() const { return evaluations_; }
    void slide(const std::string& parameter, double value);
    void undo();

private:
    void refresh(Invalidation dirty);
    Preset preset_;
    OpLog log_;
    double length_m_ = 0;
    Readout readout_;
    std::array<std::size_t, 4> evaluations_{};
};

} // namespace kr::study
