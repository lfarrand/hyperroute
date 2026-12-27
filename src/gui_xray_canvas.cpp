// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_xray_canvas.hpp"

#include "gui_dialogs.hpp"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <utility>

namespace kr {
namespace {

ImU32 tint(const std::string& layer, float alpha, bool dark) {
    static constexpr ImU32 inner[]{
        IM_COL32(213, 138, 18, 255), IM_COL32(208, 164, 26, 255),
        IM_COL32(58, 151, 101, 255), IM_COL32(143, 87, 198, 255), IM_COL32(7, 165, 187, 255)};
    ImU32 rgb = IM_COL32(209, 47, 49, 255);
    if (layer == "B.Cu") rgb = IM_COL32(32, 80, 193, 255);
    if (layer.starts_with("In")) {
        unsigned index = 0;
        for (char c : std::string_view(layer).substr(2)) {
            if (c < '0' || c > '9') break;
            index = 10 * index + static_cast<unsigned>(c - '0');
        }
        rgb = inner[(index + 4) % 5];
    }
    ImVec4 color = ImGui::ColorConvertU32ToFloat4(rgb);
    if (dark) {
        color.x = color.x * 0.76f + 0.24f;
        color.y = color.y * 0.76f + 0.24f;
        color.z = color.z * 0.76f + 0.24f;
    }
    color.w = alpha;
    return ImGui::ColorConvertFloat4ToU32(color);
}

void render_board(const XrayView& view, const XrayBoard& board, ImVec2 pos, ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& cam = view.camera;
    const float px = cam.px_per_mm / 1000;
    auto project = [&](Vec2 v) {
        const auto p = cam.world_to_screen(static_cast<float>(v.x / 1000), static_cast<float>(v.y / 1000),
                                           pos.x, pos.y, size.x, size.y);
        return ImVec2(p.x, p.y);
    };
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    dl->PushClipRect(pos, end, true);
    const ImU32 film = view.dark ? IM_COL32(15, 21, 32, 255) : IM_COL32_WHITE;
    dl->AddRectFilled(pos, end, film);
    std::vector<ImVec2> points;
    for (auto draw : view.composite(board)) {
        const auto& item = *draw.item;
        const Shape& shape = item.shape;
        const Box box = shape.bbox();
        const auto lo = project({box.x0, box.y0}), hi = project({box.x1, box.y1});
        if (lo.x > end.x + 5 || lo.y > end.y + 5 || hi.x < pos.x - 5 || hi.y < pos.y - 5) continue;
        const ImVec2 a = project(shape.a);
        const float radius = static_cast<float>(shape.r) * px;
        const int alpha = static_cast<int>(255 * draw.alpha);
        if (item.kind == XrayKind::Via) {
            const float r = std::max(draw.focused ? 4.6f : 1.4f, radius);
            const ImU32 ring = draw.focused ? IM_COL32_BLACK :
                (view.dark ? IM_COL32(200, 208, 223, alpha) : IM_COL32(58, 64, 75, alpha));
            dl->AddCircleFilled(a, r, ring);
            dl->AddCircleFilled(a, r * 0.62f, draw.focused ? IM_COL32_WHITE : film);
            continue;
        }
        ImU32 col = tint(*draw.layer, draw.alpha, view.dark);
        if (!view.net.empty() && !draw.focused && item.kind == XrayKind::Pad)
            col = IM_COL32(139, 146, 157, alpha);
        if (item.kind == XrayKind::Pour) {
            // Antialiasing individual internal edges would leave seams in translucent fills.
            const auto flags = dl->Flags;
            dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
            for (const auto& t : item.triangles)
                dl->AddTriangleFilled(project(t[0]), project(t[1]), project(t[2]), col);
            dl->Flags = flags;
        } else if (shape.kind == Shape::Kind::Polygon) {
            points.clear();
            for (auto pt : shape.pts) points.push_back(project(pt));
            dl->AddConvexPolyFilled(points.data(), static_cast<int>(points.size()), col);
        } else if (shape.kind == Shape::Kind::Circle) {
            dl->AddCircleFilled(a, std::max(0.7f, radius), col);
        } else {
            const auto b = project(shape.b);
            const float w = std::max(draw.focused ? 2.8f : 1.0f, radius * 2);
            if (w > 2 && (item.kind == XrayKind::Pad || !draw.focused)) {
                // A single capsule contour avoids dark patches from overlapping end caps.
                const float angle = std::atan2(b.y - a.y, b.x - a.x);
                constexpr float half_pi = 1.57079633f;
                dl->PathArcTo(a, w / 2, angle + half_pi, angle + 3 * half_pi);
                dl->PathArcTo(b, w / 2, angle - half_pi, angle + half_pi);
                dl->PathFillConvex(col);
            } else {
                dl->AddLine(a, b, col, w);
                if (draw.focused) {
                    dl->AddCircleFilled(a, w / 2, col);
                    dl->AddCircleFilled(b, w / 2, col);
                }
            }
        }
        if (!shape.holes.empty()) {
            const Shape& hole = shape.holes.front();
            const auto start = project(hole.a), finish = project(hole.b);
            const float r = static_cast<float>(hole.r) * px;
            dl->AddCircleFilled(start, r, film);
            if (start.x != finish.x || start.y != finish.y) {
                dl->AddLine(start, finish, film, r * 2);
                dl->AddCircleFilled(finish, r, film);
            }
        }
    }
    dl->PopClipRect();
}

void net_menu(XrayCanvas& canvas) {
    auto& view = canvas.view;
    const auto preview = view.net.empty() ? "Trace a net..." :
        view.net + (view.sibling.empty() ? "" : " + " + view.sibling);
    if (!ImGui::BeginCombo("##Net", preview.c_str(), ImGuiComboFlags_HeightLarge)) return;
    if (ImGui::IsWindowAppearing()) {
        canvas.search.clear();
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##Filter", "Find net or pair", &canvas.search);
    const auto nets = view.nets();
    ImGuiTextFilter filter(canvas.search.c_str());
    for (const auto& net : nets) {
        if (!filter.PassFilter(net.c_str())) continue;
        ImGui::PushID(net.c_str());
        if (ImGui::Selectable(net.c_str(), net == view.net && view.sibling.empty())) view.spotlight(net);
        const auto other = xray_sibling(net);
        if (nets.contains(other) && ImGui::Selectable(("Pair: " + net + " / " + other).c_str()))
            view.spotlight(net, true);
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

}  // namespace

void XrayCanvas::sync(const GuiQuickBoardScene& scene, const std::string& pcb_out) {
    *this = {};
    input = scene.file_path;
    output = pcb_out;
    if (scene.loaded) view.before.load_file(scene.file_path, error);
}

void XrayCanvas::controls(float scale) {
    const float start = ImGui::GetCursorScreenPos().x;
    const float width = ImGui::GetContentRegionAvail().x;
    const float gap = 6 * scale;
    bool wrap = false;
    auto flow = [&](float w) {
        if (!wrap && ImGui::GetItemRectMax().x + gap + w <= start + width) ImGui::SameLine(0, gap);
        wrap = false;
    };
    auto button = [&](const char* label, bool selected = false) {
        flow(ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2 + 2);
        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool click = ImGui::Button(label);
        if (selected) ImGui::PopStyleColor();
        return click;
    };

    const float field = std::min(width, 222 * scale);
    ImGui::SetNextItemWidth(field);
    net_menu(*this);
    if (button("Show All", view.net.empty())) view.spotlight({});
    if (button("Light Table", !view.dark)) view.dark = false;
    if (button("Dark X-Ray", view.dark)) view.dark = true;
    flow(field);
    ImGui::SetNextItemWidth(field);
    int pct = view.opacity();
    if (ImGui::SliderInt("##Opacity", &pct, 10, 85, "Context Opacity  %d%%")) view.set_opacity(pct);

    if (button("Single", !view.compare)) {
        view.compare = false;
        view.needs_fit = true;
        if (!view.spotlight(view.net, !view.sibling.empty())) view.spotlight({});
    }
    const bool compare = button("Compare", view.compare);
    const bool browse = button("Choose Board...");
    if (browse || compare) {
        std::string path = picked.empty() ? output : picked;
        std::error_code ec;
        if (browse || !std::filesystem::is_regular_file(path, ec)) {
            std::string selection;
            if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Compare KiCad board",
                                     "KiCad Board (*.kicad_pcb)", path, selection)) picked = selection;
            path = std::move(selection);
        }
        if (!path.empty()) {
            view.load_comparison(path, error);
            if (!view.spotlight(view.net, !view.sibling.empty())) view.spotlight({});
        }
    }
    if (button("Export PNG...")) {
        std::string path;
        if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Export X-Ray", "PNG image (*.png)", "xray.png", path)) {
            export_path = std::move(path);
            export_frame = ImGui::GetFrameCount();
            if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) ImGui::CloseCurrentPopup();
        }
    }
    // Start a fresh row when the full stack would not fit beside Export.
    float chip_width = 0;
    for (const auto& layer : view.before.layers)
        chip_width += ImGui::CalcTextSize(("   " + layer.name).c_str()).x + 2 * ImGui::GetStyle().FramePadding.x + gap;
    wrap = ImGui::GetItemRectMax().x + chip_width > start + width;
    auto chips = [&](const XrayBoard& board) {
        for (const auto& layer : board.layers) {
            const auto& name = layer.name;
            if (&board == &view.after && std::any_of(view.before.layers.begin(), view.before.layers.end(),
                    [&](const auto& l) { return l.name == name; })) continue;
            const bool visible = !view.hidden.contains(name);
            if (button(("   " + name).c_str(), visible)) {
                if (visible) view.hidden.insert(name);
                else view.hidden.erase(name);
            }
            const auto p = ImGui::GetItemRectMin();
            ImGui::GetWindowDrawList()->AddCircleFilled(
                {p.x + 11 * scale, p.y + ImGui::GetItemRectSize().y / 2}, 4 * scale,
                tint(name, visible ? 1.0f : 0.25f, false));
        }
    };
    chips(view.before);
    if (view.compare) chips(view.after);
    if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
}

void XrayCanvas::draw(float width, float height) {
    const float caption = view.compare ? ImGui::GetTextLineHeightWithSpacing() : 0;
    const ImVec2 size(view.compare ? (width - 4) / 2 : width, std::max(1.0f, height - caption));
    if (view.needs_fit || last_size.x != size.x || last_size.y != size.y) view.fit(size.x, size.y);
    last_size = size;
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 left(origin.x, origin.y + caption), right(origin.x + size.x + 4, left.y);
    if (view.compare) {
        ImGui::GetWindowDrawList()->AddText(origin, ImGui::GetColorU32(ImGuiCol_Text), "Before");
        ImGui::GetWindowDrawList()->AddText({right.x, origin.y}, ImGui::GetColorU32(ImGuiCol_Text), "After");
    }
    ImGui::SetCursorScreenPos(left);
    ImGui::InvisibleButton("##Xray", {width, size.y});
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const auto& io = ImGui::GetIO();
    const auto mouse = io.MousePos;
    const bool second = view.compare && mouse.x >= right.x;
    const auto pos = second ? right : left;
    if (ImGui::IsItemHovered()) {
        if (ImGui::IsMouseDoubleClicked(0)) view.fit(size.x, size.y);
        if (!io.KeyCtrl && !io.KeySuper && io.MouseWheel != 0)
            view.camera.zoom_at_screen(std::pow(1.2f, io.MouseWheel), mouse.x, mouse.y, pos.x, pos.y, size.x, size.y);
        if (ImGui::IsItemDeactivated() && io.MouseDragMaxDistanceSqr[0] < io.MouseDragThreshold * io.MouseDragThreshold) {
            const auto p = view.camera.screen_to_world(mouse.x, mouse.y, pos.x, pos.y, size.x, size.y);
            const auto hit = view.pick(second ? view.after : view.before,
                                       {p.x * 1000.0, p.y * 1000.0}, 3000 / view.camera.px_per_mm);
            if (!hit.empty()) view.spotlight(hit);
        }
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0))
        view.camera.pan_pixels(io.MouseDelta.x, io.MouseDelta.y);
    render_board(view, view.before, left, size);
    if (view.compare) render_board(view, view.after, right, size);
}

}  // namespace kr
