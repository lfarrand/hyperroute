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
    return ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, c.a));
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

ImU32 tint(GuiCrossProbe::Color rgb, ImU32 base, const GuiCrossProbe& probe) {
    if (rgb) return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
    if (probe.focus() && probe.dim) return (base & ~IM_COL32_A_MASK) | (60u << IM_COL32_A_SHIFT);
    return base;
}

void board_canvas(GuiCrossProbe& probe, const GuiThemeTokens& theme) {
    const auto& pcb = probe.pcb();
    if (ImGui::BeginCombo("Layers", pcb.layers().empty() ? "None" : pcb.layers()[pcb.active()].c_str())) {
        for (std::size_t i = 0; i < pcb.layers().size(); ++i) {
            bool show = pcb.visible(i);
            if (ImGui::Checkbox(pcb.layers()[i].c_str(), &show)) probe.layer(i, show);
        }
        ImGui::EndCombo();
    }
    const auto tl = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    if (size.x < 1 || size.y < 1) return;
    probe.resize({size.x, size.y});
    ImGui::InvisibleButton("##ProbeBoard", size);
    const auto& io = ImGui::GetIO();
    if (ImGui::IsItemClicked()) probe.pick_board({io.MousePos.x - tl.x, io.MousePos.y - tl.y}, io.KeyCtrl);
    auto& list = *ImGui::GetWindowDrawList();
    const ImVec2 br{tl.x + size.x, tl.y + size.y};
    list.PushClipRect(tl, br, true);
    list.AddRectFilled(tl, br, color(theme.canvas_bg));
    const auto point = [&](Vec2 p) {
        const auto pixel = pcb.camera().screen(p);
        return ImVec2(tl.x + static_cast<float>(pixel.x), tl.y + static_cast<float>(pixel.y));
    };
    std::optional<ImVec2> focus;
    for (auto id : pcb.draw_order()) {
        const auto& obj = pcb.object(id);
        const auto& s = obj.shape;
        const auto col = tint(probe.highlight(obj), color(theme.accent_secondary_fg), probe);
        if (obj.kind == GuiPcbKind::Part) {
            list.AddCircle(point(s.a), 4, col, 0, 2);
        } else if (s.kind == Shape::Kind::Polygon) {
            std::vector<ImVec2> points;
            for (auto p : s.pts) points.push_back(point(p));
            if (obj.kind == GuiPcbKind::Zone) {
                list.AddPolyline(points.data(), static_cast<int>(points.size()), col, ImDrawFlags_Closed, 1);
            } else if (points.size() >= 3) {
                list.AddConcavePolyFilled(points.data(), static_cast<int>(points.size()), col);
            }
        } else {
            const auto radius = std::max(0.8f, static_cast<float>(s.r * pcb.camera().scale));
            list.AddCircleFilled(point(s.a), radius, col);
            if (s.kind == Shape::Kind::Capsule) {
                list.AddLine(point(s.a), point(s.b), col, radius * 2);
                list.AddCircleFilled(point(s.b), radius, col);
            }
        }
        if (obj.kind == GuiPcbKind::Pad && probe.focus() &&
            probe.focus()->pad == GuiCrossProbe::Pad{obj.index, obj.pad}) {
            const auto box = s.bbox();
            focus = point({(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2});
        }
    }
    if (focus) list.AddCircle(*focus, 8, color(theme.focus_ring), 0, 2);
    list.PopClipRect();
}

void canvas(GuiCrossProbe& probe, const GuiThemeTokens& theme) {
    auto& viewer = probe.viewer();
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
    if (ImGui::IsItemClicked()) {
        if (probe.pcb().layers().empty()) viewer.pick(cursor, 0.4 * ImGui::GetFontSize());
        else probe.pick_sheet(cursor, 0.4 * ImGui::GetFontSize(), io.KeyCtrl);
    }

    const auto pixel = [&](Point p) {
        const auto q = center + camera.project(p);
        return ImVec2(static_cast<float>(q.x), static_cast<float>(q.y));
    };
    const ImVec2 br{tl.x + size.x, tl.y + size.y};
    auto& list = *ImGui::GetWindowDrawList();
    list.PushClipRect(tl, br, true);
    list.AddRectFilled(tl, br, color(theme.canvas_bg));
    std::vector<ImVec2> points;
    if (probe.dim && probe.focus()) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.3f);
    for (auto& stroke : sheet.strokes) {
        points.clear();
        for (auto p : stroke.points) points.push_back(pixel(p));
        draw_stroke(list, stroke, points, theme, camera.scale);
    }
    if (probe.dim && probe.focus()) ImGui::PopStyleVar();
    for (std::size_t i = 0; i < sheet.pins.size(); ++i) {
        const auto& pin = sheet.pins[i];
        const GuiCrossProbe::Pin key{probe.sheet(), i};
        const auto p = pixel(pin.contact);
        const bool selected = &pin == viewer.selected() || (probe.focus() && probe.focus()->pin == key);
        const auto rgb = probe.highlight(key);
        const auto col = tint(rgb, color(selected ? theme.focus_ring : theme.accent_secondary_fg), probe);
        list.AddCircle(p, selected ? 6.0f : std::clamp(static_cast<float>(0.25 * camera.scale), 1.0f, 4.0f), col);
        if (selected || rgb) list.AddLine(p, pixel(pin.body), col, 3);
    }
    for (auto& t : sheet.texts) draw_text(list, pixel(t.at), t, camera.scale, tint(0, ink(t.ink, theme), probe));
    if (sheet.strokes.empty() && sheet.texts.empty())
        list.AddText({tl.x + 12, tl.y + 12}, color(theme.text_secondary),
                     sheet.issues.empty() ? "This sheet is empty." : "No graphics to show. Check the sheet list.");
    list.PopClipRect();
}

}  // namespace

void draw_cross_probe(GuiCrossProbe& probe, const GuiThemeTokens& theme) {
    auto& viewer = probe.viewer();
    ImGui::BeginDisabled(viewer.current().path == viewer.sheets().front().path);
    if (ImGui::Button("Return to parent")) viewer.back();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Fit")) viewer.current().camera.scale = 0;
    ImGui::SameLine();
    ImGui::TextDisabled("Wheel to zoom   |   Right drag to pan   |   Click a pin to select");
    const bool linked = !probe.pcb().layers().empty();
    if (linked) {
        ImGui::Checkbox("Dim other copper", &probe.dim);
        ImGui::SameLine();
        if (ImGui::Button("Clear")) probe.clear();
        ImGui::SameLine();
        ImGui::BeginDisabled(!probe.focus());
        if (ImGui::Button("Next pad")) probe.step();
        ImGui::SameLine();
        if (ImGui::Button("Part") && probe.focus()) probe.from_pin(probe.focus()->pin, false, true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (probe.status() == GuiCrossProbe::Status::Absent) ImGui::TextUnformatted("Target absent");
        else if (probe.status() == GuiCrossProbe::Status::Ambiguous) ImGui::TextUnformatted("Target ambiguous");
        else ImGui::TextDisabled("Ctrl + click to add a net");
        if (!probe.nets().empty()) {
            ImGui::BeginChild("##Nets", {0, ImGui::GetFrameHeight() + ImGui::GetStyle().ScrollbarSize},
                              ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
            for (const auto& [name, rgb] : probe.nets()) {
                ImGui::PushStyleColor(ImGuiCol_Text, tint(rgb, 0, probe));
                ImGui::TextUnformatted(name.c_str());
                if (ImGui::IsItemClicked()) probe.step(name);
                ImGui::PopStyleColor();
                ImGui::SameLine();
            }
            ImGui::EndChild();
        }
    } else ImGui::TextDisabled("PCB absent");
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
    const float width = linked ? ImGui::GetContentRegionAvail().x * 0.5f : 0;
    ImGui::BeginChild("##Sheet", {width, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse);
    const auto& s = viewer.current();
    ImGui::TextWrapped("%s   %s", s.name.c_str(), s.path.c_str());
    const auto* pin = viewer.selected();
    if (probe.focus() && probe.focus()->pin.first == probe.sheet())
        pin = &s.pins[probe.focus()->pin.second];
    if (pin) {
        if (pin->unit)
            ImGui::TextWrapped("%s   |   Unit %d   |   Pin %s   %s", pin->reference.c_str(), pin->unit,
                               pin->number.c_str(), pin->name.c_str());
        else ImGui::TextWrapped("%s   |   Sheet pin %s", pin->reference.c_str(), pin->name.c_str());
    } else ImGui::TextDisabled("No pin selected");
    canvas(probe, theme);
    ImGui::EndChild();
    if (linked) {
        ImGui::SameLine();
        ImGui::BeginChild("##PCB", {}, ImGuiChildFlags_Borders);
        board_canvas(probe, theme);
        ImGui::EndChild();
    }
}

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
            probe_.open(std::filesystem::path(std::u8string(path_.begin(), path_.end())));
            loaded_ = path_;
            error_.clear();
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }
    ImGui::EndDisabled();
    if (!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
    if (probe_.viewer().sheets().empty()) ImGui::TextDisabled("Open a root schematic to see its sheets.");
    else {
        if (loaded_ != path_ || !error_.empty()) ImGui::TextWrapped("Current view: %s", loaded_.c_str());
        draw_cross_probe(probe_, theme);
    }
    ImGui::PopStyleVar();
    ImGui::EndPopup();
}

}  // namespace kr
