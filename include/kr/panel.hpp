// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <variant>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct Board;
struct KiCadPcb;
struct PlacerBoard;

// Use KiCad board coordinates (micrometres, Y down). Get the limits from
// the panel supplier. A V-score is a horizontal or vertical line segment.
struct PanelVScore {
    std::vector<Box> lines_um;
    double copper_gap_um = 0;
    double part_gap_um = 0;
};

struct PanelTabs {
    std::vector<Box> tabs_um;
    double copper_gap_um = 0;
    double part_gap_um = 0;
};

struct PanelCuttingDisc {
    std::vector<Box> lines_um;
    double copper_gap_um = 0;
    double part_gap_um = 0;
};

struct PanelFiducial {
    Vec2 centre_um;
    double half_width_um = 0;  // Square that includes the mark and its clear area.
};

struct PanelProfile {
    std::variant<PanelVScore, PanelTabs, PanelCuttingDisc> separation;
    std::vector<Box> rails_um;
    std::vector<Box> neighbours_um;
    std::vector<PanelFiducial> fiducials;
};

struct PanelKeepout {
    std::string feature;  // For example, "rail[0]" or "tab[1]".
    Box copper_um;
    Box parts_um;
};

// These functions reject an invalid profile with std::invalid_argument.
// Add the keepouts once, before placement or routing. Both engines use Y up.
std::vector<PanelKeepout> panel_keepouts(const PanelProfile& profile);
void add_panel_keepouts(PlacerBoard& board, const PanelProfile& profile);
void add_panel_keepouts(Board& board, const PanelProfile& profile);

struct PanelConflict {
    std::string feature;
    std::string object;
    std::string kind;
};

struct PanelAuditReport {
    std::vector<PanelConflict> conflicts;
    std::vector<std::string> unchecked;
};

PanelAuditReport audit_panel(const KiCadPcb& pcb, const PanelProfile& profile);
std::string format_panel_audit_json(const PanelAuditReport& report);

}  // namespace kr
