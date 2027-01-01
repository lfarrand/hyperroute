// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_schematic_view.hpp"

#include "gui_dialogs.hpp"
#include "kr/gui_schematic_themes.hpp"
#include "gui_runner.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <fstream>
#include <sstream>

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

ImU32 text_ink(const Text& t, const GuiThemeTokens& theme) {
    // Local net names carry the wire ink in the schematic model.
    return t.ink == Ink::Wire ? color(theme.accent_primary) : ink(t.ink, theme);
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

void board_canvas(GuiCrossProbe& probe, const GuiThemeTokens& theme, CanvasVisualModes& modes,
                  std::span<const Vec2> markers_um) {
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
    ImGui::InvisibleButton("##ProbeBoard", size, ImGuiButtonFlags_MouseButtonLeft |
                           ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
    const auto& io = ImGui::GetIO();
    const Vec2 pixel{io.MousePos.x - tl.x, io.MousePos.y - tl.y};
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) canvas_shortcuts(modes, true);
    if (hovered && io.MouseWheel) probe.zoom_board(pixel, io.MouseWheel);
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
        ImGui::IsMouseDragging(ImGuiMouseButton_Right) ||
        (ImGui::IsKeyDown(ImGuiKey_Space) && ImGui::IsMouseDragging(ImGuiMouseButton_Left))))
        probe.pan_board({io.MouseDelta.x, io.MouseDelta.y});
    if (ImGui::IsItemClicked() && !ImGui::IsKeyDown(ImGuiKey_Space))
        probe.pick_board(pixel, io.KeyCtrl, modes.layers == LayerMode::Hide);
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
        const bool active = pcb.visible(pcb.active()) && std::ranges::find(obj.layers, pcb.active()) != obj.layers.end();
        if (!active && modes.layers == LayerMode::Hide && obj.kind != GuiPcbKind::Edge) continue;
        const auto rgb = probe.highlight(obj);
        const auto c = theme.accent_secondary_fg;
        const auto base = copper_color({c.r, c.g, c.b, c.a}, active, modes.layers,
            probe.dim && probe.focus().has_value(), false, {});
        auto col = modes.layers == LayerMode::Normal || rgb ? tint(rgb, color(c), probe)
            : color({base[0], base[1], base[2], base[3]});
        if (modes.transparent && obj.kind != GuiPcbKind::Edge) {
            const auto opacity = static_cast<ImU32>((col >> IM_COL32_A_SHIFT) * modes.alpha());
            col = (col & ~IM_COL32_A_MASK) | (opacity << IM_COL32_A_SHIFT);
        }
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
    if (hovered && modes.crosshair) draw_crosshair(list, tl, br, io.MousePos);
    if (focus) list.AddCircle(*focus, 8, color(theme.focus_ring), 0, 2);
    for (auto p : markers_um) draw_drc_marker(list, point(p));
    list.PopClipRect();
}

void canvas(GuiCrossProbe& probe, const GuiThemeTokens& theme, CanvasVisualModes& modes) {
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
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) canvas_shortcuts(modes, false);
    auto& camera = sheet.camera;
    if (!camera.scale) sheet.fit({size.x, size.y});
    if (hovered && io.MouseWheel != 0)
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
        const auto col = tint(rgb, color(selected ? theme.focus_ring : theme.accent_subtle_fg), probe);
        list.AddCircle(p, selected ? 6.0f : std::clamp(static_cast<float>(0.25 * camera.scale), 1.0f, 4.0f), col);
        if (selected || rgb) list.AddLine(p, pixel(pin.body), col, 3);
    }
    for (auto& t : sheet.texts) draw_text(list, pixel(t.at), t, camera.scale, tint(0, text_ink(t, theme), probe));
    if (hovered && modes.crosshair) draw_crosshair(list, tl, br, io.MousePos);
    if (sheet.strokes.empty() && sheet.texts.empty())
        list.AddText({tl.x + 12, tl.y + 12}, color(theme.text_secondary),
                     sheet.issues.empty() ? "This sheet is empty." : "No graphics to show. Check the sheet list.");
    list.PopClipRect();
}

}  // namespace

void draw_cross_probe(GuiCrossProbe& probe, const GuiThemeTokens& theme, CanvasVisualModes& modes,
                      std::span<const Vec2> markers_um) {
    auto& viewer = probe.viewer();
    ImGui::BeginDisabled(viewer.current().path == viewer.sheets().front().path);
    if (ImGui::Button("Return to parent")) viewer.back();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Fit")) {
        viewer.current().camera.scale = 0;
        probe.fit_board();
    }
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
    canvas(probe, theme, modes);
    ImGui::EndChild();
    if (linked) {
        ImGui::SameLine();
        ImGui::BeginChild("##PCB", {}, ImGuiChildFlags_Borders);
        board_canvas(probe, theme, modes, markers_um);
        ImGui::EndChild();
    }
}

namespace {
using Editor = GuiSchematicEditor;
using Tool = Editor::Tool;
using Kind = Editor::Kind;

struct ToolButton {
    Tool tool;
    ImGuiKey key;
    const char* badge;
    const char* name;
};

constexpr ToolButton tools[] = {
    {Tool::Select, ImGuiKey_Escape, "Esc", "Select"}, {Tool::Component, ImGuiKey_A, "A", "Component"},
    {Tool::Power, ImGuiKey_P, "P", "Power"}, {Tool::Wire, ImGuiKey_W, "W", "Wire"},
    {Tool::Bus, ImGuiKey_B, "B", "Bus"}, {Tool::Label, ImGuiKey_L, "L", "Label"},
    {Tool::Global, ImGuiKey_G, "G", "Global label"}, {Tool::Hierarchical, ImGuiKey_H, "H", "Hier. label"},
    {Tool::Junction, ImGuiKey_J, "J", "Junction"}, {Tool::NoConnect, ImGuiKey_Q, "Q", "No-connect"}
};

bool pressed(ImGuiKey key) { return ImGui::IsKeyPressed(key, false); }

std::filesystem::path from_utf8(const std::string& path) {
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

bool is_label(Tool tool) {
    return tool == Tool::Label || tool == Tool::Global || tool == Tool::Hierarchical;
}
}  // namespace

void GuiSchematicView::activate(Tool tool) {
    drag_.reset();
    editor_.activate(tool);
    if (tool == Tool::Component || tool == Tool::Power) {
        drawer_open_ = true;
        tab_ = 0;
        search_.clear();
    }
    if (is_label(tool)) inspect_ = true;
}

void GuiSchematicView::replace_document() {
    const auto request = std::exchange(request_, Request::None);
    attempt([&] {
        if (request == Request::Open) {
            std::string path;
            if (!gui_pick_path_dialog(GuiDialogMode::OpenFile, "Open schematic", "Schematic (*.kicad_sch)",
                                      gui_path_text(editor_.path()), path)) return;
            try {
                editor_.open(from_utf8(path));
            } catch (const std::exception& ex) {
                throw std::runtime_error("Cannot open " + path + ". Check the file or choose another. " + ex.what());
            }
        } else if (request == Request::Reload) editor_.open(editor_.path());
        else if (request == Request::New || editor_.dirty()) editor_.new_schematic();
        split_ = false;
        drag_.reset();
        subsheet_nav_ = {};
        subsheet_dialog_ = {};
        coach_ = {};
        sync_.clear();
        search_.clear();
        draft_.id.clear();
        if (request == Request::Discard) ImGui::CloseCurrentPopup();
    });
}

void GuiSchematicView::save_document(bool save_as) {
    attempt([&] {
        if (save_as || editor_.path().empty()) {
            std::string path;
            if (!gui_pick_path_dialog(GuiDialogMode::SaveFile, "Save schematic", "Schematic (*.kicad_sch)",
                                      gui_path_text(editor_.path()), path)) return;
            auto file = from_utf8(path);
            if (!file.has_extension()) file += ".kicad_sch";
            try {
                editor_.save_as(file);
            } catch (const std::exception& ex) {
                throw std::runtime_error("Cannot save " + gui_path_text(file) + ". Try Save As. " + ex.what());
            }
        } else editor_.save();
        split_ = false;
        sync_.clear();
    });
}

void GuiSchematicView::dialogs() {
    if (request_ != Request::None) {
        if (editor_.dirty()) ImGui::OpenPopup("Unsaved schematic");
        else replace_document();
    }
    if (ImGui::BeginPopupModal("Unsaved schematic", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(22 * ImGui::GetFontSize(),
                               ImGui::GetMainViewport()->WorkSize.x * 0.75f));
        ImGui::TextUnformatted("Save your changes before leaving this schematic?");
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Keep editing")) {
            request_ = Request::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Save")) save_document(false);
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard changes");
        const bool proceed = discard || !editor_.dirty();
        if (proceed) ImGui::CloseCurrentPopup();
        if (!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
        ImGui::EndPopup();
        if (proceed) replace_document();
    }
    if (editor_.pending()) ImGui::OpenPopup("Shared sheet");
    if (ImGui::BeginPopupModal("Shared sheet", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("This change affects all these sheet instances.");
        for (const auto& instance : editor_.pending()->instances)
            ImGui::BulletText("%s", instance.name_path.c_str());
        const bool accept = ImGui::Button("Apply to all");
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || accept) {
            attempt([&] { editor_.confirm(accept); });
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

static float schematic_side_width(float width) {
    const auto& style = ImGui::GetStyle();
    const float em = ImGui::GetFontSize();
    const float inset = 2 * style.WindowPadding.x + style.ScrollbarSize + 4;
    const float tabs = ImGui::CalcTextSize("ComponentsSheetsERCAI Coach").x + 8 * style.FramePadding.x +
                       4 * style.ItemInnerSpacing.x + inset;
    return std::max(tabs, std::clamp(width * 0.22f, 13 * em, 19 * em));
}

static bool inspector_fits(float width, bool library) {
    return width > (library ? 2 : 1) * schematic_side_width(width) + 19 * ImGui::GetFontSize();
}

void GuiSchematicView::toolbar(CanvasVisualModes& modes) {
    auto& e = editor_;
    const auto& io = ImGui::GetIO();
    const bool keys = !io.WantTextInput && !e.pending() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float toolbar_width = ImGui::GetContentRegionAvail().x;
    const float right = ImGui::GetCursorScreenPos().x + toolbar_width;
    const float grid_width = 8 * ImGui::GetFontSize();
    const auto button_width = [](const char* label) {
        return ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
    };
    const auto place = [&](float width, bool new_group = false) {
        const float space = new_group ? 2 * gap : gap;
        if (ImGui::GetItemRectMax().x + space + width <= right) ImGui::SameLine(0, space);
    };
    if (ImGui::Button("New")) request_ = Request::New;
    place(button_width("Open"));
    if (ImGui::Button("Open") || (keys && io.KeyCtrl && pressed(ImGuiKey_O))) request_ = Request::Open;
    place(button_width("Reload"));
    ImGui::BeginDisabled(e.path().empty());
    if (ImGui::Button("Reload")) request_ = Request::Reload;
    ImGui::EndDisabled();
    place(button_width("Save"), true);
    const bool save = ImGui::Button("Save") || (keys && io.KeyCtrl && pressed(ImGuiKey_S));
    place(button_width("Save As"));
    const bool save_as = ImGui::Button("Save As");
    if (save || save_as) save_document(save_as);
    place(button_width("Project symbols") + ImGui::GetFrameHeight());
    ImGui::Checkbox("Project symbols", &e.register_symbol_library);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Save built-in symbols in HyperRoute.kicad_sym. Register the library in this project.");
    place(button_width("Undo"), true);
    ImGui::BeginDisabled(split_ || !e.document().preview_undo());
    if (ImGui::Button("Undo") || (keys && !split_ && io.KeyCtrl && !io.KeyShift && pressed(ImGuiKey_Z)))
        attempt([&] { e.undo(); });
    ImGui::EndDisabled();
    place(button_width("Redo"));
    ImGui::BeginDisabled(split_ || !e.document().preview_redo());
    if (ImGui::Button("Redo") || (keys && !split_ && io.KeyCtrl &&
        (pressed(ImGuiKey_Y) || (io.KeyShift && pressed(ImGuiKey_Z))))) attempt([&] { e.redo(); });
    ImGui::EndDisabled();
    ImGui::BeginDisabled(split_);
    place(grid_width + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("Grid").x, true);
    constexpr double grids[]{2.54, 1.27, 0.635, 0.254};
    const char* names[]{"2.54 mm", "1.27 mm", "0.635 mm", "0.254 mm"};
    int grid = static_cast<int>(std::find(std::begin(grids), std::end(grids), e.grid()) - std::begin(grids));
    ImGui::SetNextItemWidth(grid_width);
    if (ImGui::Combo("Grid", &grid, names, 4)) e.set_grid(grids[grid]);
    ImGui::EndDisabled();
    place(button_width("Run ERC"), true);
    if (ImGui::Button("Run ERC")) attempt([&] {
        split_ = false;
        drawer_open_ = true;
        tab_ = 2;
        e.run_erc();
    });
    if (!split_) {
        place(button_width("Fit"));
        if (ImGui::Button("Fit")) e.sheet().camera.scale = 0;
    }
    const auto& themes = schematic_themes();
    const float theme_width = button_width("High-Contrast Obsidian") + ImGui::GetFrameHeight();
    place(theme_width, true);
    ImGui::SetNextItemWidth(theme_width);
    if (ImGui::BeginCombo("##SheetTheme", themes.at(modes.schematic_theme).name)) {
        for (unsigned i = 0; i < themes.size(); ++i)
            if (ImGui::Selectable(themes[i].name, modes.schematic_theme == i)) modes.schematic_theme = i;
        ImGui::EndCombo();
    }
    place(button_width("Crosshair (F8)") + ImGui::GetFrameHeight());
    ImGui::Checkbox("Crosshair (F8)", &modes.crosshair);
    if (split_) {
        place(button_width("PCB view"));
        if (ImGui::Button("PCB view")) ImGui::OpenPopup("##ProbeView");
        if (ImGui::BeginPopup("##ProbeView")) {
            pcb_visual_controls(modes);
            ImGui::EndPopup();
        }
    }
    place(button_width("Close"), true);
    if (ImGui::Button("Close")) {
        if (e.dirty()) request_ = Request::Discard;
        else ImGui::CloseCurrentPopup();
    }
    if (!split_ && keys && !io.KeyCtrl && !io.KeyAlt) {
        for (const auto& t : tools) if (pressed(t.key)) attempt([&] { activate(t.tool); });
        if (pressed(ImGuiKey_R)) attempt([&] { e.rotate(); });
        if (pressed(ImGuiKey_X)) attempt([&] { e.mirror('x'); });
        if (pressed(ImGuiKey_Y)) attempt([&] { e.mirror('y'); });
        if (pressed(ImGuiKey_Space)) attempt([&] { e.flip_corner(); });
        if (pressed(ImGuiKey_Delete) || pressed(ImGuiKey_Backspace)) attempt([&] { e.erase(); });
    }
    ImGui::BeginDisabled(split_);
    if (ImGui::Button(drawer_open_ ? "Hide library" : "Library")) drawer_open_ = !drawer_open_;
    const bool fits = inspector_fits(toolbar_width, drawer_open_);
    const char* inspector = !fits ? "Inspector (narrow)" : inspect_ ? "Hide inspector" : "Show inspector";
    place(button_width(inspector));
    ImGui::BeginDisabled(!fits);
    if (ImGui::Button(inspector)) inspect_ = !inspect_;
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    place(button_width(split_ ? "Edit schematic" : "Split PCB Cross-Probe"), true);
    const bool unsaved = e.path().empty() || e.dirty();
    ImGui::BeginDisabled(!split_ && !board_ && unsaved);
    if (ImGui::Button(split_ ? "Edit schematic" : "Split PCB Cross-Probe")) attempt([&] {
        if (!split_) {
            if (unsaved && board_) probe_.open(e.viewer(), *board_);
            else probe_.open(e.path(), board_);
            probe_.viewer().visit(static_cast<std::size_t>(&e.sheet() - e.viewer().sheets().data()));
            probe_.viewer().current().camera = e.sheet().camera;
        }
        split_ = !split_;
    });
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !board_ && unsaved)
        ImGui::SetTooltip("Open a board or save the schematic to probe its matching board.");
    place(button_width("Untitled *"), true);
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s%s", e.path().empty() ? "Untitled" : gui_path_text(e.path().filename()).c_str(),
                        e.dirty() ? " *" : "");
    ImGui::PopTextWrapPos();
}

void GuiSchematicCoach::update(const GuiSchematicEditor& editor, bool ask) {
    const auto& nets = editor.netlist();
    const auto current = editor.document().revision();
    if (sheet != nets.root_sha256 || intent.root != nets.root_file || revision != current) {
        if (intent.root != nets.root_file || (revision == current && sheet != nets.root_sha256)) intent = {};
        sheet = nets.root_sha256;
        revision = current;
        intent.root = nets.root_file;
        intent.contacts = [project = gui_path_text(gui_path(intent.root).stem())](std::string_view text) {
            SchematicIntent::Contacts points;
            const auto resolved = schematic::resolve_sheet(parse_kicad_sexpr(text), project);
            for (const auto& pin : resolved.pins)
                points[{pin.reference, pin.number}] = {pin.contact.x, pin.contact.y};
            return points;
        };
    } else if (!ask) return;
    preview.reset();
    advice = {};
    answer.clear();
    error.clear();
    try {
        advice = audit_schematic(editor.document(), intent, ask ? question : "", [](auto prompt, const auto& rows) {
            std::istringstream words{std::string(prompt)};
            std::set<std::string> terms;
            for (std::string word; words >> word;) {
                if (word.ends_with('?') || word.ends_with(',')) word.pop_back();
                terms.insert(word);
            }
            std::vector<CopilotCitation> hits;
            for (const auto& row : rows)
                if (terms.contains(row.ref) || terms.contains(row.net) || terms.contains(row.ref + "." + row.pin))
                    hits.push_back(row);
            return hits;
        });
        if (ask) answer = advice.citations.empty() ? "No verified connection. Use a reference, pin or net." : advice.answer;
    } catch (const std::exception& ex) { error = ex.what(); }
}

void GuiSchematicCoach::draw(GuiSchematicEditor& editor) {
    update(editor);
    ImGui::SeparatorText("Support circuits");
    ImGui::TextWrapped("Root sheet  /  revision %llu", static_cast<unsigned long long>(revision));
    ImGui::SetNextItemWidth(-1);
    const bool submit = ImGui::InputTextWithHint("##CoachQuestion", "Ask about U1, U1.2 or a net", &question,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::Button("Ask") || submit) update(editor, true);
    if (!answer.empty()) ImGui::TextWrapped("%s", answer.c_str());
    if (!error.empty()) { ImGui::TextWrapped("%s", error.c_str()); return; }
    if (ImGui::TreeNode("Circuit limits")) {
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * .48f);
        ImGui::InputText("Bus net", &bus);
        ImGui::InputText("Pull-up rail", &rail);
        ImGui::InputDouble("Supply V", &pull.voltage_v);
        ImGui::InputDouble("Load pF", &pull.capacitance_pf);
        int speed = static_cast<int>(pull.speed);
        constexpr const char* speeds[]{"100 kHz", "400 kHz", "1 MHz"};
        if (ImGui::Combo("I2C", &speed, speeds, 3)) pull.speed = static_cast<I2cSpeed>(speed);
        ImGui::InputText("Reference", &ref);
        ImGui::InputText("Pin", &pin);
        ImGui::InputDouble("Driver V", &limits.driver_v);
        ImGui::InputDouble("Input max V", &limits.max_input_v);
        ImGui::InputText("TVS value", &limits.tvs_value);
        ImGui::InputText("Buck output", &output);
        ImGui::InputDouble("Feedback V", &reference_v);
        ImGui::PopItemWidth();
        if (ImGui::Button("Check limits")) {
            if (!bus.empty()) {
                pull.rail = rail;
                intent.buses[bus] = pull;
            }
            if (!ref.empty() && !pin.empty()) {
                limits.external = !limits.tvs_value.empty();
                intent.pins[{ref, pin}] = limits;
                if (!output.empty()) intent.feedback[{ref, pin}] = {output, reference_v};
                else intent.feedback.erase({ref, pin});
            }
            update(editor, true);
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear limits")) {
            intent.buses.clear();
            intent.pins.clear();
            intent.feedback.clear();
            update(editor, true);
        }
        ImGui::TreePop();
    }
    if (advice.findings.empty()) ImGui::TextWrapped("No findings for the supplied circuit limits.");
    int index = 0;
    for (const auto& finding : advice.findings) {
        ImGui::PushID(++index);
        ImGui::Separator();
        const auto& at = finding.where;
        ImGui::TextWrapped("%s  /  %s.%s  /  %s", finding.code.c_str(), at.ref.c_str(), at.pin.c_str(), at.net.c_str());
        ImGui::TextWrapped("%s", finding.reason.c_str());
        if (finding.patch) {
            if (ImGui::Button("Preview")) preview = finding.patch;
            ImGui::SameLine();
            ImGui::TextUnformatted("Verified · one undo");
            if (preview == finding.patch) {
                for (const auto& op : preview->operations) {
                    using PatchKind = SchematicPatchProposal::Operation::Kind;
                    if (op.kind == PatchKind::add_wire)
                        ImGui::TextWrapped("Wire (%.2f, %.2f) to (%.2f, %.2f)", op.x_mm, op.y_mm, op.end_x_mm, op.end_y_mm);
                    else ImGui::TextWrapped("%s %s  %s", op.kind == PatchKind::add_symbol ? "Add" :
                        op.kind == PatchKind::add_net_label ? "Label" : "Set", op.ref.c_str(), op.value.c_str());
                }
                if (ImGui::Button("Apply")) {
                    ImGui::PopID();
                    if (!editor.apply_coach(intent, *preview)) error = "Preview expired. Review the current sheet.";
                    preview.reset();
                    return;
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) preview.reset();
            }
        }
        ImGui::PopID();
    }
}

void GuiSchematicView::drawer() {
    auto& e = editor_;
    if (!ImGui::BeginTabBar("##Browse")) return;
    auto tab = [&](const char* title, int i) {
        return ImGui::BeginTabItem(title, nullptr, tab_ == i ? ImGuiTabItemFlags_SetSelected : 0);
    };
    if (tab("Components", 0)) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##Find", "Search parts", &search_);
        if (ImGui::Button("Load .kicad_sym", {-1, 0})) attempt([&] {
            std::string file;
            if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Load symbol library", "Symbols (*.kicad_sym)",
                                     "", file)) e.load_library(from_utf8(file));
        });
        auto show = [&](const std::string& id) {
            const auto& p = e.library().at(id);
            if (e.tool() == Tool::Power && !p.is_power) return;
            if (ImGui::Selectable(id.c_str(), e.part() == id && (e.tool() == Tool::Power || e.tool() == Tool::Component)))
                attempt([&] { e.choose(id); });
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", id.c_str(), p.description.c_str());
        };
        if (search_.empty() && !e.recent().empty()) {
            ImGui::SeparatorText("Recent");
            ImGui::PushID("recent");
            for (const auto& id : e.recent()) if (e.library().contains(id)) show(id);
            ImGui::PopID();
        }
        std::string category;
        bool expanded = true;
        for (const auto& [id, part] : e.library()) {
            if (e.tool() == Tool::Power && !part.is_power) continue;
            const auto matches = [&](const std::string& s) {
                return std::search(s.begin(), s.end(), search_.begin(), search_.end(),
                    [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) != s.end();
            };
            if (!search_.empty() && !matches(id) && !matches(part.description)) continue;
            const auto group = id.substr(0, id.find(':'));
            if (category != group) {
                category = group;
                expanded = !search_.empty() || ImGui::CollapsingHeader(group.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            }
            if (expanded) show(id);
        }
        ImGui::EndTabItem();
    }
    if (tab("Sheets", 1)) {
        auto& sheets = e.viewer().sheets();
        for (std::size_t i = 0; i < sheets.size(); ++i) {
            const auto& s = sheets[i];
            ImGui::PushID(s.path.c_str());
            const auto level = std::count(s.path.begin(), s.path.end(), '/') - 1;
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<float>(level) * ImGui::GetFontSize());
            if (ImGui::Selectable(s.name.c_str(), &s == &e.sheet())) attempt([&] { e.visit(i); });
            ImGui::PopID();
        }
        for (const auto& issue : e.sheet().issues) ImGui::TextWrapped("%s", issue.c_str());
        ImGui::EndTabItem();
    }
    if (tab("ERC", 2)) {
        const auto& markers = e.document().markers();
        if (!e.checked()) ImGui::TextWrapped("Run ERC to check this revision.");
        else if (markers.empty()) ImGui::TextUnformatted("No violations");
        else for (std::size_t i = 0; i < markers.size(); ++i) {
            const auto& m = markers[i];
            ImGui::PushID(static_cast<int>(i));
            const auto target = m.sheet.name_path == "/" || m.sheet.name_path.empty()
                ? std::string("Root") : m.sheet.name_path;
            const auto label = m.severity + "  " + target + "  " + m.type;
            if (ImGui::Selectable(label.c_str(), e.document().selection() == i))
                attempt([&] { e.jump(i); });
            ImGui::TextWrapped("%s", m.description.c_str());
            ImGui::TextDisabled("X %.2f  Y %.2f mm", m.x_mm, m.y_mm);
            ImGui::Separator();
            ImGui::PopID();
        }
        ImGui::EndTabItem();
    }
    if (tab("AI Coach", 3)) {
        attempt([&] { coach_.draw(e); });
        ImGui::EndTabItem();
    }
    tab_ = -1;
    ImGui::EndTabBar();
}

void GuiSchematicView::inspector() {
    auto& e = editor_;
    ImGui::SeparatorText("Properties");
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 5.4f);
    if (const auto* selected = e.selected()) {
        if (draft_.id != selected->id || revision_ != e.document().revision()) draft_ = *selected;
        auto& o = draft_;
        bool changed = false;
        const auto text = [&](const char* name, std::string& value) {
            ImGui::InputText(name, &value);
            changed |= ImGui::IsItemDeactivatedAfterEdit();
        };
        const auto number = [&](const char* name, double& value) {
            ImGui::InputDouble(name, &value, 0, 0, "%.3f");
            changed |= ImGui::IsItemDeactivatedAfterEdit();
        };
        ImGui::PushID(o.id.c_str());
        if (o.kind == Kind::Symbol) {
            ImGui::TextWrapped("%s", o.library.c_str());
            text("Reference", o.reference);
            text("Value", o.value);
            text("Footprint", o.footprint);
            text("Datasheet", o.datasheet);
            int mirror = o.mirror == "x" ? 1 : o.mirror == "y" ? 2 : 0;
            if (ImGui::Combo("Mirror", &mirror, "None\0X\0Y\0")) {
                o.mirror = mirror == 1 ? "x" : mirror == 2 ? "y" : "";
                changed = true;
            }
        } else if (o.kind == Kind::Label) {
            text("Net name", o.value);
            int kind = static_cast<int>(o.label) - static_cast<int>(Tool::Label);
            if (ImGui::Combo("Scope", &kind, "Local\0Global\0Hierarchical\0")) {
                o.label = static_cast<Tool>(static_cast<int>(Tool::Label) + kind);
                changed = true;
            }
        } else ImGui::TextUnformatted(o.kind == Kind::Wire ? "Wire" : o.kind == Kind::Bus ? "Bus" :
                                      o.kind == Kind::Junction ? "Junction" : "No-connect");
        if (o.kind == Kind::Label || o.kind == Kind::Symbol) {
            int angle = (static_cast<int>(o.angle) / 90 % 4 + 4) % 4;
            if (ImGui::Combo("Rotation", &angle, "0\0" "90\0" "180\0" "270\0")) {
                o.angle = angle * 90;
                changed = true;
            }
        }
        number("X (mm)", o.a.x);
        number("Y (mm)", o.a.y);
        if (o.segment()) {
            number("End X", o.b.x);
            number("End Y", o.b.y);
            number("Width", o.width);
        }
        if (changed || ImGui::Button("Apply", {-1, 0})) attempt([&] { e.edit(o); });
        ImGui::PopID();
    } else {
        draft_.id.clear();
        if (is_label(e.tool())) {
            ImGui::InputText("Net name", &e.label);
            ImGui::Checkbox("Increment suffix", &e.increment);
        } else if (e.tool() == Tool::Wire || e.tool() == Tool::Bus) {
            ImGui::Checkbox("45 degree bends", &e.diagonal);
            if (ImGui::Button("Flip bend  [Space]")) e.flip_corner();
        } else if (e.tool() == Tool::Component || e.tool() == Tool::Power) {
            ImGui::TextWrapped("%s", e.part().c_str());
            ImGui::TextWrapped("%s", e.library().at(e.part()).description.c_str());
            if (ImGui::Button("Rotate")) attempt([&] { e.rotate(); });
            ImGui::SameLine();
            if (ImGui::Button("X")) attempt([&] { e.mirror('x'); });
            ImGui::SameLine();
            if (ImGui::Button("Y")) attempt([&] { e.mirror('y'); });
        } else if (e.selection().empty()) ImGui::TextWrapped("Select a part or draw a box around a group.");
        else ImGui::Text("%zu selected", e.selection().size());
    }
    ImGui::PopItemWidth();
    if (revision_ != e.document().revision()) sync_.clear();
    revision_ = e.document().revision();
    ImGui::SeparatorText("Connectivity");
    if (ImGui::Button("Preview PCB sync", {-1, 0})) attempt([&] {
        sync_.clear();
        const auto report = e.preview_sync();
        if (!report) sync_ = "No matching board.";
        else {
            sync_ = "Board preview only\n";
            for (const auto& f : report->added_footprints) sync_ += "+ " + f.reference + "\n";
            for (const auto& f : report->removed_footprints) sync_ += "- " + f.reference + "\n";
            for (const auto& f : report->modified_footprints) {
                sync_ += "Update " + f.reference + "\n";
                for (const auto& pad : f.pad_changes) sync_ += pad.pad + "  " + pad.old_net + " -> " + pad.new_net + "\n";
            }
            sync_ += std::to_string(report->added_nets.size()) + " nets added, " +
                     std::to_string(report->removed_nets.size()) + " removed";
        }
    });
    if (!sync_.empty()) ImGui::TextWrapped("%s", sync_.c_str());
    try {
        const auto& nl = e.netlist();
        ImGui::TextDisabled("%zu parts  /  %zu nets", nl.components.size(), nl.nets.size());
        for (const auto& net : nl.nets) {
            const bool expanded = ImGui::TreeNode(net.name.c_str(), "%s  (%zu)", net.name.c_str(), net.nodes.size());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", net.name.c_str());
            if (expanded) {
                for (const auto& [ref, number] : net.nodes) ImGui::BulletText("%s.%s", ref.c_str(), number.c_str());
                ImGui::TreePop();
            }
        }
    } catch (const std::exception& ex) {
        ImGui::TextWrapped("%s", ex.what());
    }
}

void GuiSchematicView::edit_canvas(const GuiThemeTokens& theme, CanvasVisualModes& modes) {
    auto& e = editor_;
    const auto tl = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    if (size.x < 1 || size.y < 1) return;
    ImGui::InvisibleButton("##Edit", size, ImGuiButtonFlags_MouseButtonLeft |
                           ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const auto& io = ImGui::GetIO();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) canvas_shortcuts(modes, false);
    const Point center{tl.x + size.x * 0.5, tl.y + size.y * 0.5};
    const Point cursor = Point{io.MousePos.x, io.MousePos.y} - center;
    const auto ensure_camera = [&] {
        auto& sheet = e.sheet();
        if (sheet.camera.scale > 0 && std::isfinite(sheet.camera.scale)) return;
        if (!sheet.strokes.empty() || !sheet.texts.empty()) sheet.fit({size.x, size.y});
        if (!(sheet.camera.scale > 0) || !std::isfinite(sheet.camera.scale))
            sheet.camera = {{101.6, 76.2}, 9};
    };
    ensure_camera();
    auto& camera = e.sheet().camera;
    if (hovered && io.MouseWheel) camera.zoom(cursor, std::pow(1.2, io.MouseWheel));
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(1) || ImGui::IsMouseDragging(2)))
        camera.center = camera.center - Point{io.MouseDelta.x, io.MouseDelta.y} * (1 / camera.scale);
    const auto p = camera.center + cursor * (1 / camera.scale);
    const auto tolerance = std::clamp(7 / camera.scale, 0.08, 1.25);
    if (hovered || drag_) snap_ = e.snap_target(p, tolerance);
    if (hovered && e.tool() == Tool::Select && ImGui::IsMouseDoubleClicked(0) &&
        subsheet_nav_.on_canvas_double_click(e, p, tolerance)) {
        drag_.reset();
    } else if (ImGui::IsItemClicked()) {
        if (e.tool() == Tool::Select) {
            drag_ = p;
            box_ = !e.hit(p, tolerance);
        }
        attempt([&] { e.click(p, tolerance); });
    }
    const auto delta = drag_ ? p - *drag_ : Point{};
    if (drag_ && !ImGui::IsMouseDown(0)) {
        if (hovered && std::hypot(delta.x, delta.y) * camera.scale >= io.MouseDragThreshold) attempt([&] {
            if (box_) e.select_box(*drag_, p);
            else e.move(delta);
        });
        drag_.reset();
    }
    // Navigation can replace the sheet with one whose camera has never been fitted.
    ensure_camera();
    const auto& sheet = e.sheet();
    const auto& cam = sheet.camera;
    const auto pixel = [&](Point q) {
        const auto v = center + cam.project(q);
        return ImVec2(static_cast<float>(v.x), static_cast<float>(v.y));
    };
    auto& list = *ImGui::GetWindowDrawList();
    const ImVec2 br{tl.x + size.x, tl.y + size.y};
    list.PushClipRect(tl, br, true);
    list.AddRectFilled(tl, br, color(theme.canvas_bg));
    double pitch = e.grid() * cam.scale;
    if (!(pitch > 0) || !std::isfinite(pitch)) pitch = 10;
    while (pitch < 10) pitch *= 2;
    const auto origin = pixel({});
    const auto first = [&](float a, float b) { return a + std::ceil((b - a) / pitch) * pitch; };
    const auto dot = color(theme.border_default);
    for (double x = first(origin.x, tl.x); x < br.x; x += pitch)
        for (double y = first(origin.y, tl.y); y < br.y; y += pitch)
            list.AddCircleFilled({static_cast<float>(x), static_cast<float>(y)}, 1, dot, 4);
    const Point move = drag_ && !box_ ? Point{std::round(delta.x / e.grid()) * e.grid(),
                                             std::round(delta.y / e.grid()) * e.grid()} : Point{};
    auto draw = [&](const Sheet& scene, Point offset) {
        const auto preview = [&](const std::string& id) {
            if (&scene != &sheet || !drag_ || box_) return offset;
            const auto first = id.find('/'), last = id.rfind('/');
            return e.selection().contains(id.substr(0, first)) ||
                   (last != std::string::npos && e.selection().contains(id.substr(last + 1))) ? move : offset;
        };
        std::vector<ImVec2> points;
        for (const auto& stroke : scene.strokes) {
            points.clear();
            const auto shift = preview(stroke.id);
            for (auto v : stroke.points) points.push_back(pixel(v + shift));
            draw_stroke(list, stroke, points, theme, cam.scale);
        }
        for (const auto& pin : scene.pins)
            list.AddCircle(pixel(pin.contact + preview(pin.symbol_id)), 2.5f, color(theme.accent_subtle_fg));
        for (const auto& t : scene.texts)
            draw_text(list, pixel(t.at + preview(t.style.id)), t, cam.scale, text_ink(t, theme));
    };
    draw(sheet, {});
    const auto accent = color(theme.focus_ring);
    const auto* over = hovered && e.tool() == Tool::Select ? e.hit(p, tolerance) : nullptr;
    const auto handle = [&](ImVec2 v) {
        list.AddRectFilled({v.x - 3, v.y - 3}, {v.x + 3, v.y + 3}, accent);
    };
    for (const auto& o : e.objects()) {
        const bool selected = e.selection().contains(o.id);
        if (!selected && over != &o) continue;
        const auto offset = selected ? move : Point{};
        const auto a = pixel(o.a + offset), b = pixel(o.b + offset);
        if (o.segment()) list.AddLine(a, b, accent, 2);
        else list.AddCircle(a, static_cast<float>(std::max(7.0, cam.scale * 1.6)), accent, 0, 1.5f);
        if (selected) {
            handle(a);
            if (o.segment()) handle(b);
        }
    }
    if (drag_ && box_) {
        const auto a = pixel(*drag_);
        const ImVec2 lo{std::min(a.x, io.MousePos.x), std::min(a.y, io.MousePos.y)};
        const ImVec2 hi{std::max(a.x, io.MousePos.x), std::max(a.y, io.MousePos.y)};
        list.AddRectFilled(lo, hi, color(theme.accent_subtle_bg) & IM_COL32(255, 255, 255, 63));
        list.AddRect(lo, hi, accent);
    }
    if (hovered && e.tool() != Tool::Select) {
        const auto end = pixel(snap_.at);
        const auto route = e.route(snap_.at);
        for (std::size_t i = 1; i < route.size(); ++i)
            list.AddLine(pixel(route[i - 1]), pixel(route[i]), accent, e.tool() == Tool::Bus ? 4.0f : 2.0f);
        if (e.tool() == Tool::Component || e.tool() == Tool::Power) {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.62f);
            draw(e.ghost(), snap_.at);
            ImGui::PopStyleVar();
        } else if (is_label(e.tool())) {
            draw_text(list, end, {Ink::Label, {}, e.label, 1.27, std::fmod(e.angle(), 180) != 0,
                                  e.angle() >= 180 ? 1.0 : 0.0, 1}, cam.scale, accent);
        } else if (e.tool() == Tool::Junction) list.AddCircleFilled(end, 4, accent);
        else if (e.tool() == Tool::NoConnect) {
            list.AddLine({end.x - 5, end.y - 5}, {end.x + 5, end.y + 5}, accent, 2);
            list.AddLine({end.x - 5, end.y + 5}, {end.x + 5, end.y - 5}, accent, 2);
        }
        list.AddCircle(end, snap_.contact == Editor::Contact::Grid ? 4.0f : 8.0f, accent, 0, 2);
    }
    if (hovered && modes.crosshair)
        draw_crosshair(list, tl, br, e.tool() == Tool::Select ? io.MousePos : pixel(snap_.at));
    if (const auto index = e.document().selection()) {
        const auto& m = e.document().markers().at(*index);
        if (sheet.path == m.sheet.uuid_path)
            list.AddCircle(pixel({m.x_mm, m.y_mm}), 14, color(theme.status_error_fg), 0, 3);
    }
    if (hovered && e.tool() == Tool::Select)
        schematic::draw_subsheet_hover(e, subsheet_nav_, center, p, tolerance);
    if (e.objects().empty() && sheet.strokes.empty() && e.tool() == Tool::Select)
        list.AddText({tl.x + 16, tl.y + 16}, color(theme.text_secondary), "Press A to add your first component");
    list.PopClipRect();
}

void GuiSchematicView::render(const GuiThemeTokens& theme, CanvasVisualModes& modes,
                              std::span<const Vec2> markers_um) {
    constexpr auto title = "Schematic Editor";
    if (ImGui::Button("Schematic Editor") || closing_) ImGui::OpenPopup(title);
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({viewport->WorkSize.x * 0.98f, viewport->WorkSize.y * 0.96f});
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {2 * gap, 2 * gap});
    bool keep_open = true;
    const bool open = ImGui::BeginPopupModal(title, &keep_open, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                                           ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (!keep_open) closing_ = editor_.dirty();
    if (!open) return;
    if (std::exchange(closing_, false)) request_ = Request::Discard;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {1.5f * gap, 1.5f * gap});
    toolbar(modes);
    if (!split_) {
        if (const auto cmd = schematic::draw_subsheet_breadcrumbs(editor_, subsheet_nav_, subsheet_dialog_)) {
            attempt([&] {
                if (editor_.path().empty())
                    throw std::runtime_error("Save schematic first to apply sub-sheet file changes.");
                const auto updated = cmd->apply(editor_.document().files());
                const auto root_dir = editor_.path().parent_path();
                for (const auto& [rel, content] : updated) {
                    const auto dst = root_dir / std::filesystem::path(std::u8string(rel.begin(), rel.end()));
                    if (dst.has_parent_path()) std::filesystem::create_directories(dst.parent_path());
                    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
                    out.write(content.data(), static_cast<std::streamsize>(content.size()));
                    if (!out) throw std::runtime_error("Failed to write " + rel);
                }
                editor_.open(editor_.path());
                subsheet_nav_ = {};
            });
        }
    }
    if (!error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, color(theme.status_error_fg));
        ImGui::TextWrapped("%s", error_.c_str());
        ImGui::PopStyleColor();
        if (ImGui::SmallButton("Dismiss")) error_.clear();
    }
    ImGui::Separator();
    const auto palette = schematic_themes().at(modes.schematic_theme).canvas();
    if (split_) draw_cross_probe(probe_, palette, modes, markers_um);
    else {
        const float em = ImGui::GetFontSize();
        const auto region = ImGui::GetContentRegionAvail();
        const float height = std::max(8 * em, region.y - ImGui::GetFrameHeightWithSpacing());
        const auto& style = ImGui::GetStyle();
        const float inset = 2 * style.WindowPadding.x + style.ScrollbarSize + 4;
        const float side = std::min(schematic_side_width(region.x), region.x * 0.38f);
        const bool compact = region.x < em * 72;
        const bool right = inspect_ && inspector_fits(region.x, drawer_open_);
        const float rail = ImGui::CalcTextSize("Esc").x + 2 * style.FramePadding.x + inset;
        ImGui::BeginChild("##Tools", {compact ? std::max(rail, 4.5f * em) : std::max(rail, 11 * em), height},
                          ImGuiChildFlags_Borders, ImGuiWindowFlags_AlwaysVerticalScrollbar);
        const float slots = static_cast<float>(std::size(tools));
        const float row = std::floor((ImGui::GetContentRegionAvail().y - (slots - 1) * style.ItemSpacing.y) / slots);
        for (const auto& t : tools) {
            const auto label = compact ? std::string(t.badge) : std::string(t.badge) + "    " + t.name;
            const bool active = editor_.tool() == t.tool;
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, color(theme.accent_primary));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color(theme.accent_primary_hover));
                ImGui::PushStyleColor(ImGuiCol_Text, color(theme.text_on_accent));
            }
            if (ImGui::Button(label.c_str(), {-1, std::max(ImGui::GetFrameHeight(), std::min(row, 2.25f * em))})) attempt([&] { activate(t.tool); });
            if (active) ImGui::PopStyleColor(3);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  [%s]", t.name, t.badge);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (drawer_open_) {
            ImGui::BeginChild("##Drawer", {side, height}, ImGuiChildFlags_Borders);
            drawer();
            ImGui::EndChild();
            ImGui::SameLine();
        }
        const float width = ImGui::GetContentRegionAvail().x - (right ? side + ImGui::GetStyle().ItemSpacing.x : 0);
        ImGui::BeginChild("##EditSheet", {std::max(width, em * 9), height}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
        edit_canvas(palette, modes);
        ImGui::EndChild();
        if (right) {
            ImGui::SameLine();
            ImGui::BeginChild("##Inspector", {side, height}, ImGuiChildFlags_Borders);
            inspector();
            ImGui::EndChild();
        }
        const auto tool = editor_.tool();
        const char* hint = tool == Tool::Select ? "Drag to move or box select" :
                           tool == Tool::Bus || tool == Tool::Wire ? "Space: flip bend" :
                           tool == Tool::Junction || tool == Tool::NoConnect ? "Click to place" :
                           is_label(tool) ? "R: rotate" : "R: rotate  X/Y: mirror";
        ImGui::TextDisabled("%s    X %.3f   Y %.3f mm    %s    Grid %.3f mm    %s   |   Esc: select",
                            tools[static_cast<int>(tool)].name, snap_.at.x, snap_.at.y, snap_.contact == Editor::Contact::Grid ? "" : snap_.name.c_str(),
                            editor_.grid(), hint);
    }
    dialogs();
    ImGui::PopStyleVar(2);
    ImGui::EndPopup();
}

}  // namespace kr
