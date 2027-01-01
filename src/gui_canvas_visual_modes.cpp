// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_canvas_visual_modes.hpp"
#include "imgui.h"

#include <cmath>

namespace kr {

// Match vertex_body() in the retained renderer. Visibility is resolved before shading.
CanvasColor copper_color(CanvasColor base, bool active, LayerMode mode, bool has_selection,
                         bool selected, CanvasColor highlight) {
    if (selected) return highlight;
    if (active) {
        for (int k = 0; k < 3; ++k) base[k] = std::min(1.f, base[k] * 1.15f);
    } else if (mode == LayerMode::Dim) {
        const float grey = (base[0] + base[1] + base[2]) * .15f;
        base[0] = base[1] = base[2] = grey;
    }
    if (has_selection && (!active || mode == LayerMode::Normal)) base[3] *= .25f;
    return base;
}

void pcb_visual_controls(CanvasVisualModes& modes) {
    const char* labels[] = {"Normal", "Grey inactive", "Hide inactive"};
    int index = static_cast<int>(modes.layers);
    ImGui::SetNextItemWidth(12 * ImGui::GetFontSize());
    if (ImGui::Combo("Layers (Shift+S)", &index, labels, 3)) modes.layers = static_cast<LayerMode>(index);
    ImGui::Checkbox("Crosshair (F8)", &modes.crosshair);
    ImGui::Checkbox("Transparent 2D", &modes.transparent);
    ImGui::BeginDisabled(!modes.transparent);
    ImGui::SetNextItemWidth(12 * ImGui::GetFontSize());
    ImGui::SliderInt("Copper opacity", &modes.copper_percent, 15, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    ImGui::EndDisabled();
}

// Only the hovered canvas consumes the event, including in the split editor.
void canvas_shortcuts(CanvasVisualModes& modes, bool pcb) {
    const auto& io = ImGui::GetIO();
    if (io.WantTextInput || io.KeyCtrl || io.KeySuper || io.KeyAlt) return;
    if (!io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F8, false)) modes.crosshair = !modes.crosshair;
    if (pcb && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S, false)) modes.cycle();
    if (pcb && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) modes.layers = LayerMode::Normal;
}

void draw_crosshair(ImDrawList& list, ImVec2 lo, ImVec2 hi, ImVec2 cursor) {
    // Filled rectangles cover exactly one physical pixel, even on Retina displays.
    const auto scale = ImGui::GetIO().DisplayFramebufferScale;
    const float x = std::floor(cursor.x * scale.x) / scale.x;
    const float y = std::floor(cursor.y * scale.y) / scale.y;
    constexpr auto green = IM_COL32(0, 255, 0, 255);
    list.PushClipRect(lo, hi, true);
    list.AddRectFilled({lo.x, y}, {hi.x, y + 1 / scale.y}, green);
    list.AddRectFilled({x, lo.y}, {x + 1 / scale.x, hi.y}, green);
    list.PopClipRect();
}

void draw_drc_marker(ImDrawList& list, ImVec2 center) {
    // Last, outside the copper texture, so even a hidden layer cannot mask a violation.
    list.AddCircle(center, 10, IM_COL32(0, 0, 0, 255), 0, 5);
    list.AddCircle(center, 10, IM_COL32(255, 82, 82, 255), 0, 3);
}

}  // namespace kr
