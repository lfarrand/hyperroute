// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_schematic_view.hpp"

#include "gui_dialogs.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace kr {
namespace {
using namespace schematic;

ImU32 color(const GuiColor& c) {
    return ImGui::ColorConvertFloat4ToU32({c.r, c.g, c.b, c.a});
}

ImU32 ink(Ink i, const GuiThemeTokens& theme) {
    switch (i) {
    case Ink::Wire:
    case Ink::Junction: return color(theme.status_ok_fg);
    case Ink::Bus: return color(theme.accent_primary);
    case Ink::Sheet: return color(theme.accent_subtle_fg);
    case Ink::Symbol: return color(theme.accent_secondary_fg);
    case Ink::Label: return color(theme.text_primary);
    default: return color(theme.text_secondary);
    }
}

void draw_text(ImDrawList& list, ImVec2 p, const Text& t, double scale, ImU32 col) {
    auto* font = ImGui::GetFont();
    const float size = static_cast<float>(t.height * scale * 1.3);
    if (size <= 0) return;
    const char* s = t.value.c_str();
    const auto extent = font->CalcTextSizeA(size, FLT_MAX, 0, s);
    const float x = static_cast<float>(t.align_x * extent.x);
    const float y = static_cast<float>(t.align_y * extent.y);
    if (!t.vertical) {
        list.AddText(font, size, {p.x - x, p.y - y}, col, s);
        return;
    }
    // Rotate the clip rectangle into the text frame, then the glyphs back into the viewport.
    const auto lo = list.GetClipRectMin(), hi = list.GetClipRectMax();
    const int begin = list.VtxBuffer.Size;
    font->RenderText(&list, size, {-x, -y}, col, {p.y - hi.y, lo.x - p.x, p.y - lo.y, hi.x - p.x},
                     s, s + t.value.size());
    for (int i = begin; i < list.VtxBuffer.Size; ++i) {
        auto& v = list.VtxBuffer[i].pos;
        v = {p.x + v.y, p.y - v.x};
    }
}

void draw_stroke(ImDrawList& list, const Stroke& s, const std::vector<ImVec2>& points,
                 const GuiThemeTokens& theme, double scale) {
    const auto col = ink(s.ink, theme);
    const auto fill = s.fill == Fill::Background ? color(theme.card_elevated_bg) : col;
    const float width = std::max(1.0f, static_cast<float>(s.width * scale));
    if (s.radius > 0) {
        const float radius = static_cast<float>(s.radius * scale);
        if (s.start != s.end) {
            list.PathArcTo(points.front(), radius, static_cast<float>(s.start), static_cast<float>(s.end),
                           std::clamp(static_cast<int>(std::sqrt(std::min(radius, 1e6f)) * 4), 8, 512));
            list.PathStroke(col, 0, width);
        } else if (s.fill == Fill::Solid) {
            list.AddCircleFilled(points.front(), std::max(radius, 1.25f), fill);
        } else {
            if (s.fill == Fill::Background) list.AddCircleFilled(points.front(), radius, fill);
            list.AddCircle(points.front(), radius, col, 0, width);
        }
    } else if (points.size() >= 2) {
        const int count = static_cast<int>(points.size());
        const bool closed = points.front().x == points.back().x && points.front().y == points.back().y;
        if (s.fill != Fill::None && count - closed >= 3)
            list.AddConcavePolyFilled(points.data(), count - closed, fill);
        // Split long polylines so each draw fits in a 16-bit index buffer.
        for (int i = 0; i < count - 1; i += 4095)
            list.AddPolyline(points.data() + i, std::min(count - i, 4096), col, 0, width);
    }
}

void canvas(Viewer& viewer, const GuiThemeTokens& theme) {
    auto& sheet = viewer.current();
    const auto tl = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    if (size.x < 1 || size.y < 1) return;
    ImGui::InvisibleButton("##SchematicCanvas", size, ImGuiButtonFlags_MouseButtonLeft |
                           ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const Point center{tl.x + size.x * 0.5, tl.y + size.y * 0.5};
    const auto& io = ImGui::GetIO();
    const Point cursor = Point{io.MousePos.x, io.MousePos.y} - center;
    auto& camera = sheet.camera;
    if (!camera.scale) sheet.fit({size.x, size.y});
    if (ImGui::IsItemHovered() && io.MouseWheel != 0)
        camera.zoom(cursor, std::pow(1.25, io.MouseWheel));
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(1) || ImGui::IsMouseDragging(2)))
        camera.center = camera.center - Point{io.MouseDelta.x, io.MouseDelta.y} * (1 / camera.scale);
    if (ImGui::IsItemClicked()) viewer.pick(cursor, 0.4 * ImGui::GetFontSize());

    const auto pixel = [&](Point p) {
        const auto q = center + camera.project(p);
        return ImVec2(static_cast<float>(q.x), static_cast<float>(q.y));
    };
    const ImVec2 br{tl.x + size.x, tl.y + size.y};
    auto& list = *ImGui::GetWindowDrawList();
    list.PushClipRect(tl, br, true);
    list.AddRectFilled(tl, br, color(theme.canvas_bg));
    std::vector<ImVec2> points;
    for (auto& stroke : sheet.strokes) {
        points.clear();
        for (auto p : stroke.points) points.push_back(pixel(p));
        draw_stroke(list, stroke, points, theme, camera.scale);
    }
    for (const auto& pin : sheet.pins) {
        const auto p = pixel(pin.contact);
        const bool selected = &pin == viewer.selected();
        const auto col = color(selected ? theme.focus_ring : theme.accent_secondary_fg);
        list.AddCircle(p, selected ? 6.0f : std::clamp(static_cast<float>(0.25 * camera.scale), 1.0f, 4.0f), col);
        if (selected) list.AddLine(p, pixel(pin.body), col, 3);
    }
    for (auto& t : sheet.texts) draw_text(list, pixel(t.at), t, camera.scale, ink(t.ink, theme));
    if (sheet.strokes.empty() && sheet.texts.empty())
        list.AddText({tl.x + 12, tl.y + 12}, color(theme.text_secondary),
                     sheet.issues.empty() ? "This sheet is empty." : "No graphics to show. Check the sheet list.");
    list.PopClipRect();
}

void browse(Viewer& viewer, const GuiThemeTokens& theme) {
    ImGui::BeginDisabled(viewer.current().path == viewer.sheets().front().path);
    if (ImGui::Button("Return to parent")) viewer.back();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Fit")) viewer.current().camera.scale = 0;
    ImGui::SameLine();
    ImGui::TextDisabled("Wheel to zoom   |   Right drag to pan   |   Click a pin to select");
    const auto& sheets = viewer.sheets();
    ImGui::BeginChild("##Sheets", {std::min(260.0f, ImGui::GetContentRegionAvail().x * 0.26f), 0},
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextDisabled("Sheet instances");
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        const auto& s = sheets[i];
        const auto depth = std::count(s.path.begin(), s.path.end(), '/') - 1;
        ImGui::PushID(s.path.c_str());
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<float>(depth) * ImGui::GetFontSize());
        const auto label = (s.issues.empty() ? "" : "! ") + s.name;
        if (ImGui::Selectable(label.c_str(), &s == &viewer.current())) viewer.visit(i);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", s.path.c_str());
        ImGui::PopID();
    }
    if (!viewer.current().issues.empty()) {
        ImGui::Separator();
        ImGui::TextUnformatted("Incomplete sheet");
        for (const auto& issue : viewer.current().issues) ImGui::TextWrapped("%s", issue.c_str());
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##Sheet", {}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse);
    const auto& s = viewer.current();
    ImGui::TextWrapped("%s   %s", s.name.c_str(), s.path.c_str());
    if (auto* pin = viewer.selected()) {
        if (pin->unit)
            ImGui::TextWrapped("%s   |   Unit %d   |   Pin %s   %s", pin->reference.c_str(), pin->unit,
                               pin->number.c_str(), pin->name.c_str());
        else ImGui::TextWrapped("%s   |   Sheet pin %s", pin->reference.c_str(), pin->name.c_str());
    } else ImGui::TextDisabled("No pin selected");
    canvas(viewer, theme);
    ImGui::EndChild();
}
}  // namespace

void GuiSchematicView::render(const GuiThemeTokens& theme) {
    constexpr auto title = "Schematic  |  Read only";
    if (ImGui::Button("View schematic")) ImGui::OpenPopup(title);
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({viewport->WorkSize.x * 0.96f, viewport->WorkSize.y * 0.94f});
    bool open = true;
    if (!ImGui::BeginPopupModal(title, &open, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) return;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 6));
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 14);
    const bool enter = ImGui::InputTextWithHint("##Root", "Root schematic (.kicad_sch)", &path_,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Browse")) {
        std::string path;
        if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Select a schematic", "Schematic (*.kicad_sch)",
                                 path_, path)) path_ = path;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(path_.empty());
    if ((ImGui::Button(!loaded_.empty() && loaded_ == path_ ? "Reload" : "Open") || enter) && !path_.empty()) {
        try {
            viewer_.open(std::filesystem::path(std::u8string(path_.begin(), path_.end())));
            loaded_ = path_;
            error_.clear();
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }
    ImGui::EndDisabled();
    if (!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
    if (viewer_.sheets().empty()) ImGui::TextDisabled("Open a root schematic to see its sheets.");
    else {
        if (loaded_ != path_ || !error_.empty()) ImGui::TextWrapped("Current view: %s", loaded_.c_str());
        browse(viewer_, theme);
    }
    ImGui::PopStyleVar();
    ImGui::EndPopup();
}

}  // namespace kr
