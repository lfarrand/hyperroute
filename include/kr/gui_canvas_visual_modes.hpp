// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <algorithm>
#include <array>

struct ImDrawList;
struct ImVec2;

namespace kr {

// Values are also used by the shared vertex shader and saved preferences.
enum class LayerMode : unsigned { Normal, Dim, Hide };

struct CanvasVisualModes {
    LayerMode layers = LayerMode::Normal;
    bool crosshair = false;
    bool transparent = false;
    int copper_percent = 55;
    unsigned schematic_theme = 0;

    float alpha() const { return transparent ? std::clamp(copper_percent, 15, 100) / 100.f : 1.f; }
    void cycle() {
        layers = layers == LayerMode::Normal ? LayerMode::Dim :
                 layers == LayerMode::Dim ? LayerMode::Hide : LayerMode::Normal;
    }
    bool operator==(const CanvasVisualModes&) const = default;
};

using CanvasColor = std::array<float, 4>;
CanvasColor copper_color(CanvasColor base, bool active, LayerMode mode, bool has_selection,
                         bool selected, CanvasColor highlight);
void pcb_visual_controls(CanvasVisualModes& modes);
void canvas_shortcuts(CanvasVisualModes& modes, bool pcb);
void draw_crosshair(ImDrawList& list, ImVec2 lo, ImVec2 hi, ImVec2 cursor);
void draw_drc_marker(ImDrawList& list, ImVec2 center);

}  // namespace kr
