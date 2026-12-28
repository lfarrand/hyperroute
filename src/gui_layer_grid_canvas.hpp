// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>

#include "imgui.h"
#include "kr/gui_layer_grid.hpp"
#include "kr/gui_theme.hpp"

namespace kr {

struct GuiFonts;

struct GuiLayerGridCallbacks {
    std::function<void()> on_export_png;
};

// Render the Multi-Layer Copper Preview Grid (scrollable grid + solo expanded view)
// inside the Quick Start body when the "Layers" view tab is active.
void gui_render_layer_grid_pane(GuiLayerGridState& state,
                                const GuiThemeTokens& tokens,
                                const GuiFonts& fonts,
                                float ui_scale,
                                float pane_w,
                                float pane_h,
                                const GuiLayerGridCallbacks& cb = {});

}  // namespace kr
