// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "imgui.h"
#include "kr/gui_pcb.hpp"
#include "kr/gui_theme.hpp"
#include "kr/gui_thermal_figure.hpp"

#include <map>
#include <string>

namespace kr {

// Interactive ImGui dockable view for Plan Item 1125:
// synchronized (a) Top view + (b) PCB view zoomed hotspot inset, draggable/resizable
// ROI zoom box, leader-line callout badges, calibrated colorbar, cool-to-hot table
// with optional user-entered Measured column, and 1-click SVG/PNG/PDF export.
class GuiThermalFigurePanel {
public:
    ThermalFigureComposer& composer() { return composer_; }
    const ThermalFigureComposer& composer() const { return composer_; }

    bool load_bracket(const KiCadPcb& pcb,
                      const std::string& board_hash,
                      ThermalBracketReport bracket,
                      std::string title = {});
    bool solve_from_pcb(const KiCadPcb& pcb,
                        const std::string& board_hash,
                        const std::string& title = {});
    void clear();

    const std::string& status_message() const { return status_; }
    const std::string& error_message() const { return error_; }

    void render(const GuiPcb& pcb,
                const std::string& title_hint,
                const GuiThemeTokens& tokens,
                float ui_scale);

private:
    enum class RoiDragMode { None, Move, ResizeTL, ResizeTR, ResizeBL, ResizeBR };

    void draw_board_pane(ImDrawList* dl,
                         ImVec2 origin,
                         ImVec2 size,
                         const ThermalFigurePaneMap& map,
                         bool draw_roi,
                         const Box* roi_px,
                         bool draw_callouts,
                         const std::vector<PlacedCalloutBadge>* badges) const;

    ThermalFigureComposer composer_;
    std::string board_hash_;
    std::string status_;
    std::string error_;

    double ambient_c_ = 25.0;
    double h_top_w_m2k_ = 10.0;
    double load_current_a_ = 0.0;
    bool lock_scale_ = false;
    float scale_low_c_ = 50.0f;
    float scale_high_c_ = 100.0f;
    bool edit_measured_ = false;
    std::map<std::string, std::string> measured_inputs_;

    RoiDragMode roi_drag_ = RoiDragMode::None;
    Box roi_drag_start_um_{};
    Vec2 roi_drag_start_world_{};

    std::string dragging_badge_id_;
};

}  // namespace kr
