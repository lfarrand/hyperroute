// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "gui_quick_canvas.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/si_pi_canvas_overlay.hpp"
#include <algorithm>
#include <cmath>

namespace kr {
struct GuiSiPi {
    si_canvas::Overlay map;
    std::optional<si_canvas::Probe> focus;
    int field = 0, palette = 0;
    bool enabled = false;
    char net[128] = "GND";
    float amps = 1, swing = 1000, gap = 150;
    GuiCamera3D camera;
    GuiQuickBoardScene local;
    std::optional<double> local_echo;

    void clear() {
        focus.reset();
        map = {};
        local_echo.reset();
    }

    static ImU32 color(si_canvas::Rgba c) { return IM_COL32(c[0], c[1], c[2], c[3]); }

    void recolor() {
        map.recolor(static_cast<si_canvas::Field>(field), static_cast<si_canvas::Palette>(palette));
    }

    bool controls() {
        if (ImGui::Checkbox("SI/PI", &enabled)) focus.reset();
        if (!enabled) return false;
        ImGui::SetNextItemWidth(140);
        ImGui::SameLine();
        bool changed = ImGui::Combo("##SI field", &field,
            "Z0 deviation\0Zdiff deviation\0NEXT (mV)\0FEXT (mV)\0NEXT (dB)\0FEXT (dB)\0IR drop\0Return path\0");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(105);
        changed |= ImGui::Combo("##SI palette", &palette, "Viridis\0Cividis\0Okabe-Ito\0");
        ImGui::SameLine();
        if (ImGui::Button("Model")) ImGui::OpenPopup("SI inputs");
        bool apply = false;
        if (ImGui::BeginPopup("SI inputs")) {
            ImGui::InputText("Return net", net, sizeof(net));
            ImGui::InputFloat("Trace current (A)", &amps);
            ImGui::InputFloat("Swing (mV)", &swing);
            ImGui::InputFloat("Single trace pair gap (um)", &gap);
            apply = ImGui::Button("Apply");
            if (apply) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (map.revision()) {
            if (changed) recolor();
            const auto& legend = map.legend();
            ImGui::Text("Estimate (%s)", legend.unit.data());
            for (const auto& tick : legend.ticks) {
                ImGui::SameLine();
                const auto c = tick.color;
                const auto a = ImGui::GetCursorScreenPos();
                const auto side = ImGui::GetTextLineHeight();
                const ImVec2 b{a.x + side, a.y + side};
                ImGui::GetWindowDrawList()->AddRectFilled(a, b, IM_COL32(c[0], c[1], c[2], 255));
                ImGui::GetWindowDrawList()->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Text));
                ImGui::Dummy({side, side});
                ImGui::SameLine(0, 2);
                ImGui::Text("%.3g", tick.value);
            }
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(color(legend.gap_marker)), "X Gap");
        }
        return apply;
    }

    // Paint independent quads. A shared vertex would blend across the cut.
    bool canvas(const GuiPcb& pcb, ImVec2 origin, bool clicked, Vec2 pixel) {
        if (!enabled || !map.revision()) return false;
        auto* draw = ImGui::GetWindowDrawList();
        const auto& cam = pcb.camera();
        auto screen = [&](Vec2 v) {
            const auto p = cam.screen(v);
            return ImVec2(origin.x + static_cast<float>(p.x), origin.y + static_cast<float>(p.y));
        };
        const Vec2 mouse = cam.world(pixel);
        std::optional<std::size_t> hit;
        double best = 0;
        std::vector<std::size_t> markers;
        for (std::size_t i = 0; i < map.strokes().size(); ++i) {
            const auto& s = map.strokes()[i];
            const auto& t = map.traces()[s.trace];
            const auto layer = std::find(pcb.layers().begin(), pcb.layers().end(), t.from.layer);
            if (layer == pcb.layers().end() || !pcb.visible(layer - pcb.layers().begin())) continue;
            const double r = std::max(2., t.width_um * cam.scale / 2);
            const auto a = cam.screen(s.begin.um), b = cam.screen(s.end.um);
            if (std::max(a.x,b.x) < -r || std::max(a.y,b.y) < -r ||
                std::min(a.x,b.x) > cam.size.x + r || std::min(a.y,b.y) > cam.size.y + r) continue;
            const auto d = s.end.um - s.begin.um;
            const Vec2 n = Vec2{-d.y, d.x} * (r / (cam.scale * norm(d)));
            const auto uv = ImGui::GetFontTexUvWhitePixel();
            draw->PrimReserve(6, 4);
            const auto start = draw->_VtxCurrentIdx;
            for (unsigned j : {0u, 1u, 2u, 0u, 2u, 3u})
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(start + j));
            draw->PrimWriteVtx(screen(s.begin.um + n), uv, color(s.begin.rgba));
            draw->PrimWriteVtx(screen(s.end.um + n), uv, color(s.end.rgba));
            draw->PrimWriteVtx(screen(s.end.um - n), uv, color(s.end.rgba));
            draw->PrimWriteVtx(screen(s.begin.um - n), uv, color(s.begin.rgba));
            if (s.gap()) markers.push_back(i);
            if (!clicked) continue;
            const auto offset = mouse - s.begin.um;
            const double f = std::clamp(dot(offset, d) / dot(d, d), 0., 1.);
            double dist = norm(offset - d * f) * cam.scale;
            if (dist > r + 4) continue;
            if (s.gap() && dist <= 4) dist -= 5; // Let a subpixel marker win over adjacent copper.
            if (!hit || dist < best) {
                hit = i;
                best = dist;
            }
        }
        if (hit) focus = map.pick(*hit, mouse);
        if (focus) {
            const auto& s = map.strokes()[focus->stroke];
            const auto p = screen({focus->point.x_mm * 1000, focus->point.y_mm * 1000});
            draw->AddLine(screen(s.begin.um), screen(s.end.um), IM_COL32_WHITE, 2);
            draw->AddCircle(p, 9, IM_COL32_BLACK, 0, 4);
            draw->AddCircle(p, 9, IM_COL32_WHITE, 0, 2);
        }
        for (auto i : markers) {
            const auto& s = map.strokes()[i];
            const auto p = screen((s.begin.um + s.end.um) * .5);
            for (float y : {-4.f, 4.f}) {
                const ImVec2 a{p.x - 4, p.y - y}, b{p.x + 4, p.y + y};
                draw->AddLine(a, b, IM_COL32_BLACK, 4);
                draw->AddLine(a, b, color(map.legend().gap_marker), 2);
            }
        }
        return hit.has_value();
    }

    // Use the same copper mesh and layer elevations as Quick Start. Limit the
    // scene to primitives that intersect the EM box before projection.
    void collect(const GuiQuickBoardScene& scene, const Box& box) {
        local = {};
        local.loaded = true;
        local.copper_layers = scene.copper_layers;
        local.copper_layer_z_mm = scene.copper_layer_z_mm;
        local.board_thickness_mm = scene.board_thickness_mm;
        for (auto t : scene.tracks) {
            const auto b = box.inflated(t.width_mm * 500);
            if (std::min(t.x1, t.x2) * 1000 <= b.x1 && std::max(t.x1, t.x2) * 1000 >= b.x0 &&
                std::min(t.y1, t.y2) * 1000 <= b.y1 && std::max(t.y1, t.y2) * 1000 >= b.y0)
                local.tracks.push_back(t);
        }
        for (auto t : scene.pours)
            if (std::min({t.a.x,t.b.x,t.c.x}) * 1000 <= box.x1 && std::max({t.a.x,t.b.x,t.c.x}) * 1000 >= box.x0 &&
                std::min({t.a.y,t.b.y,t.c.y}) * 1000 <= box.y1 && std::max({t.a.y,t.b.y,t.c.y}) * 1000 >= box.y0)
                local.pours.push_back(t);
        for (const auto& v : scene.vias)
            if (box.inflated(v.size_mm * 500).contains(Vec2{v.x * 1000, v.y * 1000})) local.vias.push_back(v);
        for (const auto& v : scene.pads)
            if (box.inflated(std::hypot(v.sx, v.sy) * 500).contains(Vec2{v.x * 1000, v.y * 1000}))
                local.pads.push_back(v);
    }

    void cutout(const GuiQuickBoardScene& scene) {
        const auto& p = focus->point;
        const auto& box = *focus->region.box_um;
        const auto& s = map.strokes()[focus->stroke];
        const double f = (focus->echo_ps - s.begin.echo_ps) / (s.end.echo_ps - s.begin.echo_ps);
        const auto& legend = map.legend();
        const auto value = std::lerp(s.begin.values.get(legend.field), s.end.values.get(legend.field), f);
        ImGui::Text("3D EM  %s  %.6f, %.6f mm  %.5g %s  %s", p.layer.c_str(), p.x_mm, p.y_mm,
                    value, legend.unit.data(), p.object_uuid.c_str());
        auto origin = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
        if (!scene.loaded || size.x < 2 || size.y < 2) return;
        ImGui::InvisibleButton("##EMcutout", size);
        if (ImGui::IsItemActive()) {
            const auto delta = ImGui::GetIO().MouseDelta;
            camera.orbit_pixels(delta.x, delta.y);
        }
        if (local_echo != focus->echo_ps) {
            collect(scene, box);
            local_echo = focus->echo_ps;
        }
        const auto layer = std::find(scene.copper_layers.begin(), scene.copper_layers.end(), p.layer);
        if (layer == scene.copper_layers.end()) return;
        camera.target_x_mm = static_cast<float>(p.x_mm);
        camera.target_y_mm = static_cast<float>(p.y_mm);
        camera.target_z_mm = static_cast<float>(scene.copper_layer_z_mm.at(layer - scene.copper_layers.begin()));
        camera.distance_mm = 5;
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(origin, {origin.x + size.x, origin.y + size.y}, true);
        gui_draw_3d_items(draw, gui_build_3d_scene_items(local, {}, camera, origin.x, origin.y, size.x, size.y));
        draw->AddCircle({origin.x + size.x / 2, origin.y + size.y / 2}, 6, IM_COL32_WHITE, 0, 2);
        draw->PopClipRect();
    }
};
} // namespace kr
