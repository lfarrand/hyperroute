// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/local_clearance.hpp"

namespace kr {

// Change all foils and the first dielectric. Keep the width differences on the net.
// The gap is a minimum clearance and the edge gap for an equal-width pair model.
struct NetSweep {
    double copper_oz = 0, dielectric_um = 0, epsilon_r = 0;
    double neck_um = 0, gap_um = 0, current_a = 0, plating_um = 0;
    std::string fab;
};

enum class NetPreviewStatus { Estimate, Settled, Violation, StaleRevision, MissingMaterial, Unassessed };

struct NetReading {
    std::string neck, current_limit, drop_limit;
    double z0_ohm = 0, zdiff_ohm = 0, ampacity_a = 0, drop_mv = 0, largest_drop_mv = 0;
    ClearanceFinding clearance;
    double margin_um() const { return clearance.actual_um - clearance.limit_um; }
};

struct NetResult {
    NetPreviewStatus status = NetPreviewStatus::Unassessed;
    std::optional<NetReading> reading;
    std::string reason;
};

// Only the editor thread can change a session. Give Ghost Diff a frozen copy.
class NetStackupPreview {
public:
    NetStackupPreview(const GuiSnapshot&, std::string net);
    const std::string& net() const { return net_; }
    const NetSweep& settings() const { return settings_; }
    NetResult update(const GuiSnapshot&, const NetSweep&, bool dragging);
    NetResult result(const GuiSnapshot&) const;
    std::optional<std::string> candidate(const GuiSnapshot&) const;
    // Rebuild and check the exact replacement on each Ghost Diff replay.
    bool verifies(const std::string& before, const std::string& after,
                  const std::string& project, const std::string& rules) const;

private:
    GuiSnapshot source_;
    std::string net_, sha_, candidate_;
    NetSweep settings_;
    NetResult result_;
    bool current(const GuiSnapshot&) const;
};

} // namespace kr
