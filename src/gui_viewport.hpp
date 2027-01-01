// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdio>
#include "imgui.h"
#include "kr/gui_pcb.hpp"

namespace kr {
inline double angle_control(double current) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(7 * ImGui::GetFontSize());
    double degrees = current;
    ImGui::InputDouble("deg", &degrees, 0, 0, "%.3f");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 over canvas resets angle. Shift + drag measures.");
    return std::isfinite(degrees) ? degrees : current;
}

inline bool reset_view_angle() {
    const auto& io = ImGui::GetIO();
    return ImGui::IsItemHovered() && !io.WantTextInput && !io.KeyMods && ImGui::IsKeyPressed(ImGuiKey_0, false);
}

inline void draw_grid(ImDrawList& draw, ImVec2 origin, const GuiCamera& camera, double pitch, ImU32 color) {
    for (const auto& [a, b] : camera.grid(pitch))
        draw.AddLine({origin.x + float(a.x), origin.y + float(a.y)},
                     {origin.x + float(b.x), origin.y + float(b.y)}, color);
}

inline void draw_ruler(ImDrawList& draw, ImVec2 origin, const GuiCamera& camera, double units_per_mm) {
    const auto& io = ImGui::GetIO();
    if (!ImGui::IsItemActive() || !io.KeyShift || !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) return;
    const auto a = io.MouseClickedPos[0], b = io.MousePos;
    const Vec2 start{a.x - origin.x, a.y - origin.y}, end{b.x - origin.x, b.y - origin.y};
    constexpr auto ink = IM_COL32(255, 166, 38, 255);
    draw.AddLine(a, b, ink, 2);
    // Resolve the two board-axis components in the same view as the copper.
    const auto corner = camera.screen({camera.world(end).x, camera.world(start).y});
    const ImVec2 elbow{origin.x + float(corner.x), origin.y + float(corner.y)};
    draw.AddLine(a, elbow, ink);
    draw.AddLine(elbow, b, ink);
    char label[48];
    std::snprintf(label, sizeof(label), "%.4f mm", camera.measure(start, end) / units_per_mm);
    draw.AddText({(a.x + b.x) / 2, (a.y + b.y) / 2 - ImGui::GetFontSize()}, ink, label);
}
}  // namespace kr
