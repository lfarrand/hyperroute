// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "gui_runner.hpp"
#include "gui_xray_canvas.hpp"
#include "imgui.h"
#include "kr/gui_layer_grid.hpp"
#include "kr/gui_gpu_2d_renderer.hpp"
#include "kr/gui_quick_view.hpp"
#include "kr/gui_theme.hpp"

namespace kr {

struct GuiFonts;

enum class GuiQuickSplitMode {
    Split2D3D = 0,
    Only2D = 1,
    Only3D = 2,
    Xray = 3,
    Layers = 4,
};

struct GuiQuickViewState {
    GuiQuickBoardScene scene;
    gpu2d::Renderer renderer;
    GuiLayerFilter filter;
    unsigned active_layer = 0;
    std::vector<Vec2> drc_markers_um;
    GuiQuickBoardSync sync;
    GuiCamera2D cam2d;
    GuiCamera3D cam3d;
    XrayCanvas xray;
    GuiLayerGridState layer_grid;
    GuiQuickSplitMode split_mode = GuiQuickSplitMode::Split2D3D;
    bool needs_fit = true;
    bool fit_2d = true;
    bool expanded = false;
    std::string preview_error;
};

struct GuiQuickCallbacks {
    std::function<void()> on_pick_board;
    std::function<void(const std::string&)> on_open_board_path;
    std::function<void()> on_switch_all_options;
    std::function<void()> on_route_board;
    std::function<void()> on_stop_run;
    std::function<void()> on_open_webgl_3d;
    std::function<void()> on_export_layers_png;
    std::function<void(ImDrawList*, ImVec2, float)> draw_brand_icon;
};

void gui_render_quick_start_body(
    GuiQuickViewState& qstate, CanvasVisualModes& modes,
    const GuiThemeTokens& tokens,
    const GuiFonts& fonts,
    float ui_scale,
    float width,
    float height,
    const std::vector<std::string>& recent_inputs,
    const GuiRunSnapshot& run_snap,
    const GuiQuickCallbacks& cb);

}  // namespace kr
