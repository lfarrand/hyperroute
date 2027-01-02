// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_quick_canvas.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "gui_app.hpp"
#include "gui_viewport.hpp"
#include "gui_visual_lasso.hpp"
#include "gui_layer_grid_canvas.hpp"

namespace fs = std::filesystem;

namespace kr {

namespace {

ImVec4 q_imvec4(const GuiColor& c, float alpha_scale = 1.0f) {
    return ImVec4(c.r, c.g, c.b, c.a * alpha_scale);
}

ImU32 q_imu32(const GuiColor& c, float alpha_scale = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(q_imvec4(c, alpha_scale));
}

ImU32 q_layer_u32(GuiLayerColor c, float alpha_scale = 1.0f) {
    const int a = std::clamp(static_cast<int>(std::lround(static_cast<float>(c.a) * alpha_scale)), 0, 255);
    return IM_COL32(c.r, c.g, c.b, a);
}

float q_btn_w(const char* label, float min_w = 0.0f) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    return std::max(min_w, std::ceil(ts.x + st.FramePadding.x * 2.0f + 4.0f));
}

bool q_is_native_pcb(const std::string& path) {
    std::string ext = gui_path_text(gui_path(path).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) {
        return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : static_cast<char>(ch);
    });
    return ext == ".dsn" || ext == ".hr" || ext == ".kicad_pcb";
}

bool q_zoom_mod_held(const ImGuiIO& io) {
#ifdef __APPLE__
    return io.KeyCtrl || io.KeySuper;
#else
    return io.KeyCtrl;
#endif
}

void render_quick_2d_pane(GuiQuickViewState& qstate, const GuiQuickCallbacks& cb,
                          const GuiThemeTokens& tokens,
                          const GuiFonts& fonts,
                          float s,
                          float pane_w,
                          float pane_h) {
    const float hdr_h = std::max(std::round(32.0f * s), ImGui::GetFrameHeight() + std::round(12.0f * s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, q_imvec4(tokens.card_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##Quick2DPane", ImVec2(pane_w, pane_h), ImGuiChildFlags_Border,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    // Pane header (hides muted hint text when narrow so nothing clips)
    const float pad_x = std::round(tokens.spacing_md * s);
    ImGui::SetCursorPos(ImVec2(pad_x, std::round((hdr_h - ImGui::GetTextLineHeight()) * 0.5f)));
    if (fonts.bold) ImGui::PushFont(fonts.bold);
    ImGui::TextColored(q_imvec4(tokens.text_primary), "2D Layout");
    if (fonts.bold) ImGui::PopFont();
    qstate.cam2d.theta_deg = angle_control(qstate.cam2d.theta_deg);
    const char* hint_2d = "Drag: pan  |  Scroll: zoom  |  Double-click: fit";
    const float hint_w = ImGui::CalcTextSize(hint_2d).x;
    const float title_end = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
    if (title_end + std::round(10.0f * s) + hint_w + pad_x <= pane_w) {
        ImGui::SameLine(0.0f, std::round(10.0f * s));
        ImGui::TextColored(q_imvec4(tokens.text_muted), "%s", hint_2d);
    } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", hint_2d);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 win_pos = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(win_pos.x, win_pos.y + hdr_h),
                ImVec2(win_pos.x + pane_w, win_pos.y + hdr_h),
                q_imu32(tokens.border_subtle), 1.0f);

    const float cv_x = win_pos.x + 1.0f;
    const float cv_y = win_pos.y + hdr_h + 1.0f;
    const float cv_w = std::max(40.0f, pane_w - 2.0f);
    const float cv_h = std::max(40.0f, pane_h - hdr_h - 2.0f);

    if (qstate.needs_fit) qstate.fit_2d = true;
    if (qstate.fit_2d) {
        qstate.cam2d.fit(qstate.scene, cv_w, cv_h);
    }

    ImGui::SetCursorScreenPos(ImVec2(cv_x, cv_y));
    ImGui::InvisibleButton("##Quick2DCanvas", ImVec2(cv_w, cv_h),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    if (reset_view_angle()) {
        qstate.cam2d.theta_deg = 0;
        if (qstate.fit_2d) qstate.cam2d.fit(qstate.scene, cv_w, cv_h);
    }
    const bool inspecting = cb.lasso && cb.pcb && cb.lasso->owns(ai_vlm::ViewKind::Copper2D);
    const bool active = !inspecting && ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();

    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        qstate.fit_2d = true;
        qstate.cam2d.fit(qstate.scene, cv_w, cv_h);
    }
    if (active && !io.KeyShift && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) ||
                   ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))) {
        qstate.fit_2d = false;
        qstate.cam2d.pan_pixels(io.MouseDelta.x, io.MouseDelta.y);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (hovered && io.MouseWheel != 0.0f && !q_zoom_mod_held(io)) {
        const float factor = std::pow(1.18f, io.MouseWheel);
        qstate.fit_2d = false;
        qstate.cam2d.zoom_at_screen(factor, io.MousePos.x, io.MousePos.y, cv_x, cv_y, cv_w, cv_h);
    }

    const ImVec2 cmin(cv_x, cv_y);
    const ImVec2 cmax(cv_x + cv_w, cv_y + cv_h);
    const bool dark = (tokens.id == GuiThemeId::Dark);
    dl->PushClipRect(cmin, cmax, true);
    dl->AddRectFilled(cmin, cmax, dark ? IM_COL32(11, 15, 20, 255) : IM_COL32(236, 240, 245, 255));

    // Adaptive millimeter grid
    if (qstate.show_grid) {
        float grid_mm = 10.0f;
        if (qstate.cam2d.px_per_mm >= 18.0f) grid_mm = 1.0f;
        else if (qstate.cam2d.px_per_mm >= 6.0f) grid_mm = 5.0f;
        else if (qstate.cam2d.px_per_mm < 1.5f) grid_mm = 25.0f;

        draw_grid(*dl, cmin, qstate.cam2d.camera(cv_w, cv_h), grid_mm,
                  dark ? IM_COL32(28, 36, 48, 170) : IM_COL32(210, 218, 228, 190));
    }

    const auto& scene = qstate.scene;
    const auto& filter = qstate.filter;

    // 1. Substrate fill
    for (const auto& poly : scene.outline_polygons_mm) {
        if (poly.size() < 3) continue;
        std::vector<ImVec2> pts;
        pts.reserve(poly.size());
        for (const auto& v : poly) {
            const GuiVec2 sp = qstate.cam2d.world_to_screen(v.x, v.y, cv_x, cv_y, cv_w, cv_h);
            pts.push_back(ImVec2(sp.x, sp.y));
        }
        dl->AddConcavePolyFilled(pts.data(), static_cast<int>(pts.size()),
                                 dark ? IM_COL32(20, 48, 34, 235) : IM_COL32(29, 78, 52, 225));
    }

    // 2. Copper tracks bottom-to-top so F.Cu draws on top
    const int num_layers = static_cast<int>(scene.copper_layers.size());
    for (int lyr = num_layers - 1; lyr >= 0; --lyr) {
        if (!filter.is_copper_visible(lyr)) continue;
        const ImU32 col = q_layer_u32(gui_copper_layer_color(scene.copper_layers[static_cast<std::size_t>(lyr)], lyr));
        if (filter.show_pours) {
            const auto project = [&](GuiVec2 point) {
                const auto p = qstate.cam2d.world_to_screen(point.x, point.y, cv_x, cv_y, cv_w, cv_h);
                return ImVec2(p.x, p.y);
            };
            // The triangles share edges. Antialiasing each edge separately leaves seams.
            const auto flags = dl->Flags;
            dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
            for (const auto& tri : scene.pours)
                if (tri.layer == lyr)
                    dl->AddTriangleFilled(project(tri.a), project(tri.b), project(tri.c),
                                          (col & ~IM_COL32_A_MASK) | (90u << IM_COL32_A_SHIFT));
            dl->Flags = flags;
        }
        for (const auto& tr : scene.tracks) {
            if (tr.layer_idx != lyr) continue;
            const GuiVec2 a = qstate.cam2d.world_to_screen(tr.x1, tr.y1, cv_x, cv_y, cv_w, cv_h);
            const GuiVec2 b = qstate.cam2d.world_to_screen(tr.x2, tr.y2, cv_x, cv_y, cv_w, cv_h);
            const float thick = std::clamp(tr.width_mm * qstate.cam2d.px_per_mm, 1.2f, 28.0f);
            dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), col, thick);
        }
    }

    // 3. Component outlines (courtyard / fab bounds)
    if (filter.show_parts) {
        for (const auto& part : scene.parts) {
            const GuiVec2 p0 = qstate.cam2d.world_to_screen(part.min_x, part.min_y, cv_x, cv_y, cv_w, cv_h);
            const GuiVec2 p1 = qstate.cam2d.world_to_screen(part.max_x, part.max_y, cv_x, cv_y, cv_w, cv_h);
            const ImU32 fill = part.on_back ? IM_COL32(74, 128, 214, 28) : IM_COL32(226, 232, 240, 26);
            const ImU32 stroke = tokens.id == GuiThemeId::Light ? IM_COL32(48, 65, 87, 205) :
                                 part.on_back ? IM_COL32(110, 165, 242, 165) : IM_COL32(215, 224, 235, 175);
            const auto b = qstate.cam2d.world_to_screen(part.max_x, part.min_y, cv_x, cv_y, cv_w, cv_h);
            const auto d = qstate.cam2d.world_to_screen(part.min_x, part.max_y, cv_x, cv_y, cv_w, cv_h);
            dl->AddQuadFilled({p0.x, p0.y}, {b.x, b.y}, {p1.x, p1.y}, {d.x, d.y}, fill);
            dl->AddQuad({p0.x, p0.y}, {b.x, b.y}, {p1.x, p1.y}, {d.x, d.y}, stroke);
        }
    }

    // 4. Draw the pad outline in board coordinates.
    if (filter.show_pads) {
        const auto mouse = qstate.cam2d.screen_to_world(io.MousePos.x, io.MousePos.y, cv_x, cv_y, cv_w, cv_h);
        std::vector<ImVec2> pad_pts;
        for (const auto& pad : scene.pads) {
            if (!pad.thru_hole && !filter.is_copper_visible(pad.layer_idx)) continue;
            const GuiVec2 ctr = qstate.cam2d.world_to_screen(pad.x, pad.y, cv_x, cv_y, cv_w, cv_h);
            ImU32 pad_col = IM_COL32(218, 178, 86, 240);
            if (!pad.thru_hole && pad.layer_idx >= 0 &&
                static_cast<std::size_t>(pad.layer_idx) < scene.copper_layers.size()) {
                pad_col = q_layer_u32(
                    gui_copper_layer_color(scene.copper_layers[static_cast<std::size_t>(pad.layer_idx)], pad.layer_idx));
            }
            const std::vector<GuiVec2> outline = gui_pad_outline_world_mm(pad);
            if (outline.size() >= 3) {
                pad_pts.clear();
                pad_pts.reserve(outline.size());
                for (const auto& pt : outline) {
                    const GuiVec2 sp = qstate.cam2d.world_to_screen(pt.x, pt.y, cv_x, cv_y, cv_w, cv_h);
                    pad_pts.push_back(ImVec2(sp.x, sp.y));
                }
                if (pad.shape == GuiPadShape::Polygon)
                    dl->AddConcavePolyFilled(pad_pts.data(), static_cast<int>(pad_pts.size()), pad_col);
                else
                    dl->AddConvexPolyFilled(pad_pts.data(), static_cast<int>(pad_pts.size()), pad_col);
                if (hovered && !active && std::abs(mouse.x - pad.x) <= (pad.sx + pad.sy) * 0.5f &&
                    std::abs(mouse.y - pad.y) <= (pad.sx + pad.sy) * 0.5f && gui_pad_hit_world_mm(pad, mouse))
                    ImGui::SetTooltip("%s", pad.ref.c_str());
            }
            if (pad.drill_mm > 0.05f) {
                const float hr = std::max(1.0f, 0.5f * pad.drill_mm * qstate.cam2d.px_per_mm);
                dl->AddCircleFilled(ImVec2(ctr.x, ctr.y), hr, IM_COL32(16, 20, 26, 255));
            }
        }
    }

    // 5. Vias
    if (filter.show_vias) {
        for (const auto& via : scene.vias) {
            const GuiVec2 ctr = qstate.cam2d.world_to_screen(via.x, via.y, cv_x, cv_y, cv_w, cv_h);
            const float r_out = std::max(1.8f, 0.5f * via.size_mm * qstate.cam2d.px_per_mm);
            const float r_in = std::max(0.9f, 0.5f * via.drill_mm * qstate.cam2d.px_per_mm);
            dl->AddCircleFilled(ImVec2(ctr.x, ctr.y), r_out, IM_COL32(216, 186, 108, 245));
            dl->AddCircleFilled(ImVec2(ctr.x, ctr.y), std::min(r_in, r_out * 0.7f), IM_COL32(16, 20, 26, 255));
        }
    }

    // 6. Edge.Cuts crisp gold outline
    for (const auto& e : scene.outline_edges_mm) {
        const GuiVec2 a = qstate.cam2d.world_to_screen(e.x1, e.y1, cv_x, cv_y, cv_w, cv_h);
        const GuiVec2 b = qstate.cam2d.world_to_screen(e.x2, e.y2, cv_x, cv_y, cv_w, cv_h);
        dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), IM_COL32(238, 192, 54, 255), std::max(1.5f, 1.5f * s));
    }

    // 7. Reference designators when zoomed in enough
    if (filter.show_parts && filter.show_refs && qstate.cam2d.px_per_mm >= 3.2f) {
        const float font_px = std::clamp(11.0f * s, 10.0f, 18.0f);
        ImFont* rf = fonts.mono ? fonts.mono : ImGui::GetFont();
        for (const auto& part : scene.parts) {
            if (part.ref.empty()) continue;
            const GuiVec2 p0 = qstate.cam2d.world_to_screen(part.min_x, part.min_y, cv_x, cv_y, cv_w, cv_h);
            const GuiVec2 p1 = qstate.cam2d.world_to_screen(part.max_x, part.max_y, cv_x, cv_y, cv_w, cv_h);
            const float bw = (part.max_x - part.min_x) * qstate.cam2d.px_per_mm;
            const float bh = (part.max_y - part.min_y) * qstate.cam2d.px_per_mm;
            if (bw < 18.0f || bh < 10.0f) continue;
            const ImVec2 ts = rf->CalcTextSizeA(font_px, FLT_MAX, 0.0f, part.ref.c_str());
            if (ts.x > bw + 14.0f) continue;
            const ImVec2 tp(0.5f * (p0.x + p1.x - ts.x), 0.5f * (p0.y + p1.y - ts.y));
            dl->AddText(rf, font_px, ImVec2(tp.x + 1.0f, tp.y + 1.0f), IM_COL32(0, 0, 0, 180), part.ref.c_str());
            dl->AddText(rf, font_px, tp, IM_COL32(240, 245, 252, 235), part.ref.c_str());
        }
    }

    draw_ruler(*dl, cmin, qstate.cam2d.camera(cv_w, cv_h), 1);
    if (inspecting) {
        const auto& cam = qstate.cam2d;
        cb.lasso->pcb(*cb.pcb, {cv_x, cv_y}, {cv_w, cv_h}, {cam.center_x_mm, cam.center_y_mm},
                      cam.px_per_mm, ai_vlm::ViewKind::Copper2D, &qstate.filter);
    }
    dl->PopClipRect();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

}  // namespace

void gui_render_3d_pane(GuiQuickViewState& qstate, const GuiQuickCallbacks& cb,
                          const GuiThemeTokens& tokens,
                          const GuiFonts& fonts,
                          float s,
                          float pane_w,
                          float pane_h) {
    const float pad_x = std::round(tokens.spacing_md * s);
    const float pad_y = std::round(8.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, q_imvec4(tokens.card_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##Quick3DPane", ImVec2(pane_w, pane_h), ImGuiChildFlags_Border,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const float camera_pad = pane_w < 250 * s ? 6.0f : 10.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(camera_pad * s), std::round(5.0f * s)));
    const float btn_h = ImGui::GetFrameHeight();
    const float w_iso = q_btn_w("Iso");
    const float w_top = q_btn_w("Top");
    const float w_bot = q_btn_w("Bottom");
    const float w_fit = q_btn_w("Fit##3D");
    const float btns_w = w_iso + w_top + w_bot + w_fit + gap_sm * 3.0f;

    if (fonts.bold) ImGui::PushFont(fonts.bold);
    const float title_w = ImGui::CalcTextSize("3D Preview").x;
    if (fonts.bold) ImGui::PopFont();
    const char* hint_3d = "Drag: orbit  |  Right-drag: pan  |  Scroll: zoom";
    const float hint_w = ImGui::CalcTextSize(hint_3d).x;

    const bool one_row = (pad_x + title_w + std::round(10.0f * s) + btns_w + pad_x <= pane_w);
    const bool show_hint = one_row && (pad_x + title_w + std::round(10.0f * s) + hint_w + std::round(10.0f * s) + btns_w + pad_x <= pane_w);
    const float single_row_h = std::max(std::round(32.0f * s), btn_h + pad_y * 2.0f);

    ImGui::SetCursorPos(ImVec2(pad_x, one_row ? std::round((single_row_h - ImGui::GetTextLineHeight()) * 0.5f) : pad_y));
    if (fonts.bold) ImGui::PushFont(fonts.bold);
    ImGui::TextColored(q_imvec4(tokens.text_primary), "3D Preview");
    if (fonts.bold) ImGui::PopFont();
    if (!show_hint && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", hint_3d);
    }
    if (show_hint) {
        ImGui::SameLine(0.0f, std::round(10.0f * s));
        ImGui::TextColored(q_imvec4(tokens.text_muted), "%s", hint_3d);
    }

    // Reserve canvas geometry after buttons are laid out so narrow panes wrap cleanly across rows.
    const ImVec2 win_pos = ImGui::GetWindowPos();
    const float max_btn_right = pane_w - pad_x;
    bool pending_iso = false, pending_top = false, pending_bot = false, pending_fit = false;

    if (one_row) {
        ImGui::SetCursorPos(ImVec2(max_btn_right - btns_w, std::round((single_row_h - btn_h) * 0.5f)));
        if (ImGui::Button("Iso", ImVec2(w_iso, 0.0f))) pending_iso = true;
        ImGui::SameLine(0.0f, gap_sm);
        if (ImGui::Button("Top", ImVec2(w_top, 0.0f))) pending_top = true;
        ImGui::SameLine(0.0f, gap_sm);
        if (ImGui::Button("Bottom", ImVec2(w_bot, 0.0f))) pending_bot = true;
        ImGui::SameLine(0.0f, gap_sm);
        if (ImGui::Button("Fit##3D", ImVec2(w_fit, 0.0f))) pending_fit = true;
    } else {
        ImGui::SetCursorPos(ImVec2(pad_x, pad_y + ImGui::GetTextLineHeight() + gap_sm));
        auto flow_3d_btn = [&](const char* lbl, float bw, bool first) -> bool {
            if (!first) {
                const float cur_right = ImGui::GetItemRectMax().x - win_pos.x;
                if (cur_right + gap_sm + bw <= max_btn_right) {
                    ImGui::SameLine(0.0f, gap_sm);
                } else {
                    ImGui::SetCursorPosX(pad_x);
                }
            }
            return ImGui::Button(lbl, ImVec2(bw, 0.0f));
        };
        if (flow_3d_btn("Iso", w_iso, true)) pending_iso = true;
        if (flow_3d_btn("Top", w_top, false)) pending_top = true;
        if (flow_3d_btn("Bottom", w_bot, false)) pending_bot = true;
        if (flow_3d_btn("Fit##3D", w_fit, false)) pending_fit = true;
    }
    const float hdr_top_h = one_row ? single_row_h : (ImGui::GetCursorPosY() + pad_y);

    // Compact exploded copper-layer stackup & turntable toolbar row (Item 1109)
    const float exp_row_y = hdr_top_h + std::round(2.0f * s);
    ImGui::SetCursorPos(ImVec2(pad_x, exp_row_y));
    auto& exp = qstate.exploded_3d;
    float explode_pct = static_cast<float>(exp.current_explode_t() * 100.0);
    const float slider_w = std::clamp(pane_w * 0.22f, std::round(64.0f * s), std::round(130.0f * s));
    ImGui::SetNextItemWidth(slider_w);
    if (ImGui::SliderFloat("Explode##3D", &explode_pct, 0.0f, 100.0f, "%.0f%%")) {
        exp.set_explode_factor(static_cast<double>(explode_pct) * 0.01);
    }
    auto flow_ctrl = [&](float ctrl_w) {
        const float cur_right = ImGui::GetItemRectMax().x - win_pos.x;
        if (cur_right + gap_sm + ctrl_w <= max_btn_right) {
            ImGui::SameLine(0.0f, gap_sm);
        } else {
            ImGui::SetCursorPosX(pad_x);
        }
    };
    const char* play_lbl = exp.config.turntable_playing ? "Pause##3DTurn" : "Turntable##3DTurn";
    const float w_play = q_btn_w(play_lbl);
    flow_ctrl(w_play);
    ImGui::BeginDisabled(exp.config.reduced_motion);
    if (ImGui::Button(play_lbl, ImVec2(w_play, 0.0f))) {
        exp.set_turntable_playing(!exp.config.turntable_playing, &qstate.cam3d);
    }
    ImGui::EndDisabled();

    const char* cyc_lbl = exp.config.explode_cycle ? "Cycle: On##3DCyc" : "Cycle##3DCyc";
    const float w_cyc = q_btn_w(cyc_lbl);
    flow_ctrl(w_cyc);
    if (ImGui::Button(cyc_lbl, ImVec2(w_cyc, 0.0f))) {
        exp.set_explode_cycle(!exp.config.explode_cycle);
    }

    const float rpm_w = std::round(76.0f * s);
    flow_ctrl(rpm_w);
    float rpm_val = static_cast<float>(exp.config.rpm);
    ImGui::SetNextItemWidth(rpm_w);
    if (ImGui::SliderFloat("##3DRpm", &rpm_val, 1.0f, 30.0f, "%.0f RPM")) {
        exp.config.rpm = std::clamp(static_cast<double>(rpm_val), 0.5, 60.0);
    }

    const float w_lbl = q_btn_w("Labels") + std::round(22.0f * s);
    flow_ctrl(w_lbl);
    ImGui::Checkbox("Labels##3DLbl", &exp.config.show_layer_labels);

    const float w_rm = q_btn_w("Reduced Motion") + std::round(22.0f * s);
    flow_ctrl(w_rm);
    bool reduced_motion = exp.config.reduced_motion;
    if (ImGui::Checkbox("Reduced Motion##3DRM", &reduced_motion)) {
        exp.set_reduced_motion(reduced_motion, &qstate.cam3d);
    }

    const float hdr_h = ImGui::GetCursorPosY() + pad_y;
    ImGui::PopStyleVar();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(win_pos.x, win_pos.y + hdr_h),
                ImVec2(win_pos.x + pane_w, win_pos.y + hdr_h),
                q_imu32(tokens.border_subtle), 1.0f);

    const float cv_x = win_pos.x + 1.0f;
    const float cv_y = win_pos.y + hdr_h + 1.0f;
    const float cv_w = std::max(40.0f, pane_w - 2.0f);
    const float cv_h = std::max(40.0f, pane_h - hdr_h - 2.0f);

    if (pending_iso || pending_fit || qstate.needs_fit) {
        qstate.cam3d.fit(qstate.scene, GuiCamera3DPreset::Iso, cv_w, cv_h);
    } else if (pending_top) {
        qstate.cam3d.fit(qstate.scene, GuiCamera3DPreset::Top, cv_w, cv_h);
    } else if (pending_bot) {
        qstate.cam3d.fit(qstate.scene, GuiCamera3DPreset::Bottom, cv_w, cv_h);
    }

    ImGui::SetCursorScreenPos(ImVec2(cv_x, cv_y));
    ImGui::InvisibleButton("##Quick3DCanvas", ImVec2(cv_w, cv_h),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                           ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool inspecting = cb.lasso && cb.pcb && cb.lasso->owns(ai_vlm::ViewKind::Assembly3D);
    const bool active = !inspecting && ImGui::IsItemActive();
    const ImGuiIO& io = ImGui::GetIO();

    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        qstate.cam3d.fit(qstate.scene, GuiCamera3DPreset::Iso, cv_w, cv_h);
    }
    bool user_orbited = false;
    if (active) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f) ||
            ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f) ||
            (io.KeyShift && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))) {
            qstate.cam3d.pan_pixels(io.MouseDelta.x, io.MouseDelta.y, cv_h);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            qstate.cam3d.orbit_pixels(io.MouseDelta.x, io.MouseDelta.y);
            user_orbited = true;
        }
    }
    if (user_orbited) {
        qstate.exploded_3d.notify_orbit_override(qstate.cam3d);
    } else if (!inspecting) {
        qstate.exploded_3d.step(static_cast<double>(io.DeltaTime), qstate.cam3d);
    }
    if (hovered && io.MouseWheel != 0.0f && !q_zoom_mod_held(io)) {
        qstate.cam3d.zoom_factor(std::pow(1.16f, io.MouseWheel));
    }

    const ImVec2 cmin(cv_x, cv_y);
    const ImVec2 cmax(cv_x + cv_w, cv_y + cv_h);
    const bool dark = (tokens.id == GuiThemeId::Dark);
    dl->PushClipRect(cmin, cmax, true);
    dl->AddRectFilledMultiColor(
        cmin, cmax,
        dark ? IM_COL32(15, 20, 28, 255) : IM_COL32(226, 232, 240, 255),
        dark ? IM_COL32(15, 20, 28, 255) : IM_COL32(226, 232, 240, 255),
        dark ? IM_COL32(9, 12, 17, 255) : IM_COL32(240, 244, 249, 255),
        dark ? IM_COL32(9, 12, 17, 255) : IM_COL32(240, 244, 249, 255));

    auto camera = qstate.cam3d;
    camera.inspect_plane = inspecting;
    const double cur_explode_t = inspecting ? 0.0 : qstate.exploded_3d.current_explode_t();
    if (cur_explode_t > 1e-4) {
        const auto frame = build_exploded_stackup_frame(
            qstate.scene, qstate.filter, camera, cur_explode_t,
            qstate.exploded_3d.config.show_layer_labels,
            cv_x, cv_y, cv_w, cv_h, qstate.exploded_3d.config.max_layer_gap_mm);
        gui_draw_3d_items(dl, frame.draw_items);
        if (qstate.exploded_3d.config.show_layer_labels) {
            const ImU32 pill_bg = dark ? IM_COL32(16, 21, 30, 224) : IM_COL32(248, 250, 252, 236);
            const ImU32 pill_fg = dark ? IM_COL32(236, 242, 250, 255) : IM_COL32(22, 28, 38, 255);
            for (const auto& lbl : frame.labels) {
                if (!lbl.visible) continue;
                const std::string text = lbl.display_label + " (" + lbl.canonical_name + ")";
                const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
                const float pad_h = std::round(6.0f * s);
                const float pad_v = std::round(3.0f * s);
                const float swatch_w = std::round(4.0f * s);
                const float box_w = ts.x + pad_h * 2.0f + swatch_w + std::round(4.0f * s);
                const float box_h = ts.y + pad_v * 2.0f;
                const float bx = std::clamp(lbl.label_screen.x, cv_x + 4.0f, std::max(cv_x + 4.0f, cv_x + cv_w - box_w - 4.0f));
                const float by = std::clamp(lbl.label_screen.y - box_h * 0.5f, cv_y + 4.0f, std::max(cv_y + 4.0f, cv_y + cv_h - box_h - 4.0f));
                const ImU32 col_u32 = q_layer_u32(lbl.color);
                dl->AddLine(ImVec2(lbl.anchor_screen.x, lbl.anchor_screen.y),
                            ImVec2(bx, by + box_h * 0.5f), q_layer_u32(lbl.color, 0.85f), 1.3f);
                dl->AddCircleFilled(ImVec2(lbl.anchor_screen.x, lbl.anchor_screen.y), 2.8f * s, col_u32);
                dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + box_w, by + box_h), pill_bg, 4.0f * s);
                dl->AddRect(ImVec2(bx, by), ImVec2(bx + box_w, by + box_h), col_u32, 4.0f * s, 0, 1.0f);
                dl->AddRectFilled(ImVec2(bx + 3.0f * s, by + 3.0f * s),
                                  ImVec2(bx + 3.0f * s + swatch_w, by + box_h - 3.0f * s), col_u32, 2.0f);
                dl->AddText(ImVec2(bx + pad_h + swatch_w + 2.0f * s, by + pad_v), pill_fg, text.c_str());
            }
        }
    } else {
        const auto draw_items = gui_build_3d_scene_items(qstate.scene, qstate.filter, camera,
                                                         cv_x, cv_y, cv_w, cv_h);
        gui_draw_3d_items(dl, draw_items);
    }
    if (inspecting) {
        const auto scale = camera.project(camera.target_x_mm, camera.target_y_mm, 0, cv_x, cv_y, cv_w, cv_h);
        cb.lasso->pcb(*cb.pcb, {cv_x, cv_y}, {cv_w, cv_h}, {camera.target_x_mm, camera.target_y_mm},
                      scale.scale_px_per_mm, ai_vlm::ViewKind::Assembly3D, &qstate.filter, camera.pitch_deg < 0);
    }
    dl->PopClipRect();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void gui_draw_3d_items(ImDrawList* dl, const std::vector<GuiQuick3DDrawItem>& draw_items) {
    std::vector<ImVec2> scratch;
    for (const auto& item : draw_items) {
        if (item.kind == GuiQuick3DDrawItem::Kind::Poly) {
            if (item.poly.size() < 3) continue;
            scratch.clear();
            scratch.reserve(item.poly.size());
            for (const auto& p : item.poly) scratch.push_back(ImVec2(p.x, p.y));
            if (item.fill.a > 0) {
                dl->AddConcavePolyFilled(scratch.data(), static_cast<int>(scratch.size()), q_layer_u32(item.fill));
            }
            if (item.stroke.a > 0) {
                dl->AddPolyline(scratch.data(), static_cast<int>(scratch.size()),
                                q_layer_u32(item.stroke), ImDrawFlags_Closed, item.stroke_w);
            }
        } else if (item.kind == GuiQuick3DDrawItem::Kind::Line) {
            dl->AddLine(ImVec2(item.a.x, item.a.y), ImVec2(item.b.x, item.b.y),
                        q_layer_u32(item.stroke), item.stroke_w);
        } else if (item.kind == GuiQuick3DDrawItem::Kind::Circle) {
            if (item.fill.a > 0) {
                dl->AddCircleFilled(ImVec2(item.a.x, item.a.y), item.radius_px, q_layer_u32(item.fill));
            }
            if (item.stroke.a > 0) {
                dl->AddCircle(ImVec2(item.a.x, item.a.y), item.radius_px, q_layer_u32(item.stroke), 0, item.stroke_w);
            }
        }
    }
}

void gui_render_quick_start_body(
    GuiQuickViewState& qstate,
    const GuiThemeTokens& tokens,
    const GuiFonts& fonts,
    float s,
    float width,
    float height,
    const std::vector<std::string>& recent_inputs,
    const GuiRunSnapshot& run_snap,
    const GuiQuickCallbacks& cb) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, q_imvec4(tokens.canvas_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(20.0f * s), std::round(16.0f * s)));
    ImGui::BeginChild("##QuickStartBody", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding);

    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float avail_h = ImGui::GetContentRegionAvail().y;

    if (!qstate.scene.loaded && qstate.split_mode == GuiQuickSplitMode::Layers && !qstate.sync.load_failed) {
        gui_render_layer_grid_pane(qstate.layer_grid, tokens, fonts, s, avail_w, avail_h, {});
    } else if (!qstate.scene.loaded) {
        // Centered, calm empty welcome card
        const float card_w = std::min(avail_w, std::round(580.0f * s));
        const float est_h = std::round(320.0f * s);
        const float start_x = std::max(0.0f, (avail_w - card_w) * 0.5f);
        const float start_y = std::max(0.0f, (avail_h - est_h) * 0.36f);
        ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + start_x, ImGui::GetCursorPosY() + start_y));

        ImGui::PushStyleColor(ImGuiCol_ChildBg, q_imvec4(tokens.card_bg));
        ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.border_default));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(30.0f * s), std::round(26.0f * s)));
        ImGui::BeginChild("##QuickWelcomeCard", ImVec2(card_w, 0.0f),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                          ImGuiWindowFlags_NoScrollbar);

        const float icon_sz = std::round(42.0f * s);
        const ImVec2 ipos = ImGui::GetCursorScreenPos();
        if (cb.draw_brand_icon) cb.draw_brand_icon(ImGui::GetWindowDrawList(), ipos, icon_sz);
        ImGui::Dummy(ImVec2(icon_sz, icon_sz));
        ImGui::SameLine(0.0f, std::round(14.0f * s));
        ImGui::BeginGroup();
        if (fonts.title) ImGui::PushFont(fonts.title);
        ImGui::TextColored(q_imvec4(tokens.text_primary), "Open a Board");
        if (fonts.title) ImGui::PopFont();
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(q_imvec4(tokens.text_secondary),
                           "Select a .hr, .kicad_pcb or .dsn file to inspect it in 2D, 3D, and per-layer copper views and start routing.");
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();

        ImGui::Dummy(ImVec2(0, std::round(16.0f * s)));

        if (!qstate.sync.load_error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, q_imvec4(tokens.status_error_bg));
            ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.status_error_border));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(12.0f * s), std::round(9.0f * s)));
            ImGui::BeginChild("##QuickErrBanner", ImVec2(-1.0f, 0.0f),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                              ImGuiWindowFlags_NoScrollbar);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(q_imvec4(tokens.status_error_fg), "%s", qstate.sync.load_error.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            ImGui::Dummy(ImVec2(0, std::round(10.0f * s)));
        }

        // Primary CTA button
        {
            const char* cta = "Open Board (.hr, .kicad_pcb, .dsn)...";
            ImGui::PushStyleColor(ImGuiCol_Button, q_imvec4(tokens.accent_primary));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, q_imvec4(tokens.accent_primary_hover));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, q_imvec4(tokens.accent_primary_active));
            ImGui::PushStyleColor(ImGuiCol_Text, q_imvec4(tokens.text_on_accent));
            ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.accent_primary));
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            const float btn_h = std::max(std::round(38.0f * s), ImGui::GetFrameHeight() + std::round(8.0f * s));
            if (ImGui::Button(cta, ImVec2(-1.0f, btn_h)) && cb.on_pick_board) {
                cb.on_pick_board();
            }
            if (fonts.bold) ImGui::PopFont();
            ImGui::PopStyleColor(5);
        }

        // Recent boards list (when non-empty)
        std::vector<std::string> recent_pcbs;
        for (const auto& p : recent_inputs) {
            if (q_is_native_pcb(p) && recent_pcbs.size() < 5) recent_pcbs.push_back(p);
        }
        if (!recent_pcbs.empty()) {
            ImGui::Dummy(ImVec2(0, std::round(14.0f * s)));
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0, std::round(10.0f * s)));
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            ImGui::TextColored(q_imvec4(tokens.text_muted), "RECENT BOARDS");
            if (fonts.bold) ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, std::round(4.0f * s)));

            for (std::size_t i = 0; i < recent_pcbs.size(); ++i) {
                const auto rp = gui_path(recent_pcbs[i]);
                const std::string lbl = gui_path_text(rp.filename()) + "##RecentBoard_" + std::to_string(i);
                ImGui::PushStyleColor(ImGuiCol_Button, q_imvec4(tokens.card_elevated_bg));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, q_imvec4(tokens.button_hover_bg));
                ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.border_subtle));
                ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
                if (ImGui::Button(lbl.c_str(), ImVec2(-1.0f, 0.0f)) && cb.on_open_board_path) {
                    cb.on_open_board_path(recent_pcbs[i]);
                }
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                    ImGui::SetTooltip("%s", recent_pcbs[i].c_str());
                }
            }
        }

        ImGui::Dummy(ImVec2(0, std::round(14.0f * s)));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, std::round(10.0f * s)));

        // Subtle secondary switch to All Options
        {
            const char* link_lbl = "Need full CLI options? Switch to All Options";
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, q_imvec4(tokens.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, q_imvec4(tokens.accent_subtle_fg));
            const float lw = std::min(ImGui::GetContentRegionAvail().x, q_btn_w(link_lbl));
            if (ImGui::Button(link_lbl, ImVec2(lw, 0.0f)) && cb.on_switch_all_options) {
                cb.on_switch_all_options();
            }
            ImGui::PopStyleColor(4);
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    } else {
        // Loaded board workspace: compact board bar + layer bar + 2D/3D split canvases + optional run status strip
        const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
        const float gap_md = std::round(tokens.spacing_md * s);
        const auto& scene = qstate.scene;

        // 1. Compact Board Toolbar Card
        ImGui::PushStyleColor(ImGuiCol_ChildBg, q_imvec4(tokens.card_bg));
        ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.border_default));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(18.0f * s), std::round(14.0f * s)));
        const bool compact = avail_w < 780 * s || avail_h < 365 * s;
        ImGui::BeginChild("##QuickBoardBar", ImVec2(avail_w, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);

        float bar_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        auto flow_item = [&](float w, float gap) {
            if (ImGui::GetItemRectMax().x + gap + w <= bar_right) {
                ImGui::SameLine(0.0f, gap);
            }
        };

        // Row 1: Board filename + Open Another + Layout Switcher + Fit + Primary Actions
        ImGui::AlignTextToFramePadding();
        if (fonts.bold) ImGui::PushFont(fonts.bold);
        ImGui::TextColored(q_imvec4(tokens.text_primary), "%s", scene.file_name.c_str());
        if (fonts.bold) ImGui::PopFont();
        const bool running = (run_snap.status == GuiRunStatus::Running);
        const char* route_lbl = running ? "Stop Routing" : "Route Board";
        if (fonts.bold) ImGui::PushFont(fonts.bold);
        const float w_route = q_btn_w(route_lbl) + std::round(8.0f * s);
        if (fonts.bold) ImGui::PopFont();
        flow_item(w_route, gap_md);
        if (running) {
            ImGui::PushStyleColor(ImGuiCol_Button, q_imvec4(tokens.status_error_fg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, q_imvec4(tokens.status_error_border));
            ImGui::PushStyleColor(ImGuiCol_Text, q_imvec4(tokens.text_on_accent));
            ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.status_error_border));
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            if (ImGui::Button(route_lbl, ImVec2(w_route, 0.0f)) && cb.on_stop_run) cb.on_stop_run();
            if (fonts.bold) ImGui::PopFont();
            ImGui::PopStyleColor(4);
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, q_imvec4(tokens.accent_primary));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, q_imvec4(tokens.accent_primary_hover));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, q_imvec4(tokens.accent_primary_active));
            ImGui::PushStyleColor(ImGuiCol_Text, q_imvec4(tokens.text_on_accent));
            ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.accent_primary));
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            if (ImGui::Button(route_lbl, ImVec2(w_route, 0.0f)) && cb.on_route_board) cb.on_route_board();
            if (fonts.bold) ImGui::PopFont();
            ImGui::PopStyleColor(5);
        }
        const float w_open = q_btn_w("Open Another...");
        flow_item(w_open, gap_md);
        if (ImGui::Button("Open Another...", ImVec2(w_open, 0.0f)) && cb.on_pick_board) {
            cb.on_pick_board();
        }

        if (compact) {
            flow_item(q_btn_w("Details"), gap_sm);
            if (ImGui::Button("Details")) ImGui::OpenPopup("##BoardDetails");
        }

        if (cb.lasso && cb.pcb && qstate.split_mode != GuiQuickSplitMode::Xray && qstate.split_mode != GuiQuickSplitMode::Layers) {
            flow_item(q_btn_w("Lasso"), gap_sm);
            if (ImGui::Button("Lasso")) cb.lasso->arm();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Inspect the board plane in 2D or 3D. Esc exits.");
        }

        // View layout segmented switcher: 2D + 3D | 2D Only | 3D Only | X-Ray | Layers
        const float w_2d3d = q_btn_w("2D + 3D");
        const float w_2d = q_btn_w("2D Only");
        const float w_3d = q_btn_w("3D Only");
        const float w_xray = q_btn_w("X-Ray");
        const float w_layers = q_btn_w("Layers");
        const float seg_total_w = w_2d3d + w_2d + w_3d + w_xray + w_layers + 4 * gap_sm;
        const float bar_inner_w = ImGui::GetContentRegionAvail().x;
        const bool seg_fits_row = (seg_total_w <= bar_inner_w);
        flow_item(seg_fits_row ? seg_total_w : w_2d3d, gap_md);
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, gap_sm));
            auto view_btn = [&](const char* lbl, GuiQuickSplitMode mode, float w, bool first_seg) {
                if (!first_seg) {
                    if (seg_fits_row) {
                        ImGui::SameLine();
                    } else {
                        flow_item(w, gap_sm);
                    }
                }
                const bool act = (qstate.split_mode == mode);
                ImGui::PushStyleColor(ImGuiCol_Button, q_imvec4(act ? tokens.accent_subtle_bg : tokens.button_bg));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, q_imvec4(act ? tokens.accent_subtle_bg : tokens.button_hover_bg));
                ImGui::PushStyleColor(ImGuiCol_Text, q_imvec4(act ? tokens.accent_subtle_fg : tokens.text_secondary));
                ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(act ? tokens.accent_primary : tokens.border_default));
                if (ImGui::Button(lbl, ImVec2(w, 0.0f))) {
                    qstate.split_mode = mode;
                    qstate.needs_fit = true;
                    if (mode == GuiQuickSplitMode::Layers) {
                        qstate.layer_grid.needs_fit = true;
                    }
                }
                ImGui::PopStyleColor(4);
            };
            view_btn("2D + 3D", GuiQuickSplitMode::Split2D3D, w_2d3d, true);
            view_btn("2D Only", GuiQuickSplitMode::Only2D, w_2d, false);
            view_btn("3D Only", GuiQuickSplitMode::Only3D, w_3d, false);
            view_btn("X-Ray", GuiQuickSplitMode::Xray, w_xray, false);
            view_btn("Layers", GuiQuickSplitMode::Layers, w_layers, false);
            ImGui::PopStyleVar();
        }

        if (qstate.split_mode != GuiQuickSplitMode::Layers) {
            const float w_fit = q_btn_w("Fit##All");
            flow_item(w_fit, gap_md);
            if (ImGui::Button("Fit##All", ImVec2(w_fit, 0.0f))) {
                qstate.needs_fit = true;
            }
        }

        ImGui::BeginDisabled(gui_is_dsn(scene.file_path));
        const char* webgl_lbl = run_snap.live_viewer_url.empty() ? "Open WebGL 3D" : "Open Live URL";
        const float w_webgl = q_btn_w(webgl_lbl);
        flow_item(w_webgl, gap_md);
        if (ImGui::Button(webgl_lbl, ImVec2(w_webgl, 0.0f)) && cb.on_open_webgl_3d) {
            cb.on_open_webgl_3d();
        }

        ImGui::EndDisabled();
        const float w_cust = q_btn_w("Customize Options...");
        flow_item(w_cust, gap_sm);
        if (ImGui::Button("Customize Options...", ImVec2(w_cust, 0.0f)) && cb.on_switch_all_options) {
            cb.on_switch_all_options();
        }

        const bool xray = qstate.split_mode == GuiQuickSplitMode::Xray;
        // Details holds the summary and filters when the full toolbar would crowd out the camera.
        if (compact && !xray) ImGui::SetNextWindowSizeConstraints({avail_w, 0}, {avail_w, avail_h});
        if (xray) {
            qstate.xray.controls(s);
        } else if (!compact || ImGui::BeginPopup("##BoardDetails")) {
            bar_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            // Row 2: Tabular board summary (wraps cleanly on narrow windows)
            {
                char summary[256];
                std::snprintf(summary, sizeof(summary),
                              "%.1f x %.1f mm  |  %zu layers  |  %zu parts  |  %zu pads  |  %zu tracks  |  %zu vias  |  %zu nets",
                              scene.width_mm(), scene.height_mm(),
                              scene.layer_count, scene.component_count, scene.pad_count,
                              scene.track_count, scene.via_count, scene.net_count);
                if (fonts.mono) ImGui::PushFont(fonts.mono);
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(q_imvec4(tokens.text_secondary), "%s", summary);
                ImGui::PopTextWrapPos();
                if (fonts.mono) ImGui::PopFont();
            }
            // Layer visibility toggle chips (only for combined 2D/3D stacked views)
            if (qstate.split_mode != GuiQuickSplitMode::Layers) {
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(10.0f * s), std::round(5.0f * s)));
                bool first_chip = true;
                for (std::size_t i = 0; i < scene.copper_layers.size(); ++i) {
                    const std::string& lname = scene.copper_layers[i];
                    const bool vis = qstate.filter.is_copper_visible(static_cast<int>(i));
                    const std::string lbl = "  " + lname + "##LyrChip_" + std::to_string(i);
                    const float cw = q_btn_w(lbl.c_str()) + std::round(6.0f * s);
                    if (!first_chip) flow_item(cw, gap_sm);
                    first_chip = false;
                    ImGui::PushStyleColor(ImGuiCol_Button, q_imvec4(vis ? tokens.card_elevated_bg : tokens.canvas_bg));
                    ImGui::PushStyleColor(ImGuiCol_Text, q_imvec4(vis ? tokens.text_primary : tokens.text_muted));
                    ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(vis ? tokens.border_strong : tokens.border_subtle));
                    const ImVec2 bpos = ImGui::GetCursorScreenPos();
                    if (ImGui::Button(lbl.c_str(), ImVec2(cw, 0.0f))) {
                        if (i < qstate.filter.copper_visible.size()) {
                            qstate.filter.copper_visible[i] = !qstate.filter.copper_visible[i];
                        }
                    }
                    const GuiLayerColor lc = gui_copper_layer_color(lname, static_cast<int>(i));
                    const float dot_r = std::max(3.0f, 3.8f * s);
                    ImGui::GetWindowDrawList()->AddCircleFilled(
                        ImVec2(bpos.x + std::round(9.0f * s), bpos.y + ImGui::GetItemRectSize().y * 0.5f),
                        dot_r, q_layer_u32(lc, vis ? 1.0f : 0.35f));
                    ImGui::PopStyleColor(3);
                }
                auto toggle_chip = [&](const char* lbl, bool& flag) {
                    const float cw = q_btn_w(lbl);
                    flow_item(cw, gap_sm);
                    ImGui::PushStyleColor(ImGuiCol_Button, q_imvec4(flag ? tokens.accent_subtle_bg : tokens.canvas_bg));
                    ImGui::PushStyleColor(ImGuiCol_Text, q_imvec4(flag ? tokens.accent_subtle_fg : tokens.text_muted));
                    ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(flag ? tokens.accent_primary : tokens.border_subtle));
                    if (ImGui::Button(lbl, ImVec2(cw, 0.0f))) flag = !flag;
                    ImGui::PopStyleColor(3);
                };
                toggle_chip("Pads##QuickChip", qstate.filter.show_pads);
                toggle_chip("Vias##QuickChip", qstate.filter.show_vias);
                if (!scene.pours.empty()) toggle_chip("Pours##QuickChip", qstate.filter.show_pours);
                toggle_chip("Parts##QuickChip", qstate.filter.show_parts);
                const bool hidden_refs = qstate.filter.show_refs &&
                    (!qstate.filter.show_parts || qstate.cam2d.px_per_mm < 3.2f);
                toggle_chip(hidden_refs ? "Refs (hidden)##QuickChip" : "Refs##QuickChip", qstate.filter.show_refs);
                if (hidden_refs && ImGui::IsItemHovered()) ImGui::SetTooltip("Enable Parts and zoom in to see references.");
                ImGui::PopStyleVar();
            }
            if (compact) ImGui::EndPopup();
        }

        if (!qstate.sync.load_error.empty()) {
            ImGui::Dummy(ImVec2(0, std::round(4.0f * s)));
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(q_imvec4(tokens.status_error_fg), "%s", qstate.sync.load_error.c_str());
            ImGui::PopTextWrapPos();
        }

        // AutoResizeY uses the previous frame's content. Keep the initial
        // fit pending until the wrapped toolbar has its measured height.
        const float content_bottom = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y;
        const float expected_h = content_bottom + ImGui::GetStyle().WindowPadding.y;
        const bool resizing = std::abs(expected_h - ImGui::GetWindowHeight()) > 1;
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);

        const bool show_run_strip = run_snap.status != GuiRunStatus::Idle && run_snap.route_input == scene.file_path;
        const bool routed = show_run_strip && !run_snap.published_output.empty();
        const float strip_h = show_run_strip ? ImGui::GetFrameHeight() + 20 * s +
            (routed ? ImGui::GetFrameHeightWithSpacing() : 0) : 0;
        const float strip_gap = show_run_strip ? ImGui::GetStyle().ItemSpacing.y : 0.0f;
        const float min_canvas_h = compact ? std::round(98 * s) : std::round(180.0f * std::min(s, 1.5f));
        const float canvas_h = std::max(min_canvas_h,
                                        ImGui::GetContentRegionAvail().y - strip_h - strip_gap);

        // 2. Populated 2D & 3D Canvases (stack vertically when viewport is too narrow for side-by-side)
        if (xray) {
            if (qstate.needs_fit) qstate.xray.view.needs_fit = true;
            qstate.xray.draw(avail_w, canvas_h);
        } else if (qstate.split_mode == GuiQuickSplitMode::Split2D3D) {
            const float split_gap = gap_md;
            const bool stack_vertical = avail_w < 360 * s;
            if (stack_vertical) {
                const float pane_h = std::max(min_canvas_h, std::floor((canvas_h - split_gap) * 0.5f));
                render_quick_2d_pane(qstate, cb, tokens, fonts, s, avail_w, pane_h);
                ImGui::Dummy(ImVec2(0, split_gap));
                gui_render_3d_pane(qstate, cb, tokens, fonts, s, avail_w, pane_h);
            } else {
                const float half_w = std::floor((avail_w - split_gap) * 0.5f);
                render_quick_2d_pane(qstate, cb, tokens, fonts, s, half_w, canvas_h);
                ImGui::SameLine(0.0f, split_gap);
                gui_render_3d_pane(qstate, cb, tokens, fonts, s, avail_w - half_w - split_gap, canvas_h);
            }
        } else if (qstate.split_mode == GuiQuickSplitMode::Only2D) {
            render_quick_2d_pane(qstate, cb, tokens, fonts, s, avail_w, canvas_h);
        } else if (qstate.split_mode == GuiQuickSplitMode::Only3D) {
            gui_render_3d_pane(qstate, cb, tokens, fonts, s, avail_w, canvas_h);
        } else {
            GuiLayerGridCallbacks lg_cb;
            lg_cb.on_export_png = cb.on_export_layers_png;
            gui_render_layer_grid_pane(qstate.layer_grid, tokens, fonts, s, avail_w, canvas_h, lg_cb);
        }
        qstate.needs_fit = qstate.needs_fit && resizing;

        // 3. Compact Live Run Status Strip (only visible once a route/viewer run starts)
        if (show_run_strip) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, q_imvec4(tokens.dock_bg));
            ImGui::PushStyleColor(ImGuiCol_Border, q_imvec4(tokens.border_default));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(14.0f * s), std::round(8.0f * s)));
            ImGui::BeginChild("##QuickRunStrip", ImVec2(avail_w, strip_h), ImGuiChildFlags_Border,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            char st_txt[64];
            GuiColor st_col = tokens.status_info_fg;
            if (run_snap.status == GuiRunStatus::Running) {
                std::snprintf(st_txt, sizeof(st_txt), "Routing... %.1fs", run_snap.elapsed_s);
                st_col = tokens.accent_secondary_fg;
            } else if (run_snap.status == GuiRunStatus::Finished && run_snap.exit_code == 0) {
                std::snprintf(st_txt, sizeof(st_txt), "Process finished (%.2fs)", run_snap.elapsed_s);
                st_col = tokens.status_ok_fg;
            } else if (run_snap.status == GuiRunStatus::Cancelled) {
                std::snprintf(st_txt, sizeof(st_txt), "Stopped (%.1fs)", run_snap.elapsed_s);
                st_col = tokens.status_warn_fg;
            } else if (run_snap.status == GuiRunStatus::SpawnFailed) {
                std::snprintf(st_txt, sizeof(st_txt), "Launch error");
                st_col = tokens.status_error_fg;
            } else {
                std::snprintf(st_txt, sizeof(st_txt), "Exited with code %d (%.2fs)", run_snap.exit_code, run_snap.elapsed_s);
                st_col = tokens.status_error_fg;
            }
            ImGui::AlignTextToFramePadding();
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            ImGui::TextColored(q_imvec4(st_col), "%s", st_txt);
            if (fonts.bold) ImGui::PopFont();
            const float w_log = q_btn_w("View Full Log");
            const float log_x = ImGui::GetWindowPos().x + avail_w - w_log - std::round(14.0f * s);
            if (!run_snap.lines.empty() && ImGui::GetItemRectMax().x + 2 * gap_md < log_x) {
                ImGui::SameLine(0.0f, gap_md);
                if (fonts.mono) ImGui::PushFont(fonts.mono);
                const ImVec2 start = ImGui::GetCursorScreenPos();
                ImGui::PushClipRect(start, {log_x - gap_md, start.y + strip_h}, true);
                ImGui::TextColored(q_imvec4(tokens.text_secondary), "%s", run_snap.lines.back().c_str());
                ImGui::PopClipRect();
                if (fonts.mono) ImGui::PopFont();
            }
            ImGui::SameLine(log_x - ImGui::GetWindowPos().x);
            if (ImGui::Button("View Full Log", ImVec2(w_log, 0.0f)) && cb.on_switch_all_options) {
                cb.on_switch_all_options();
            }
            if (routed) {
                const auto& output = run_snap.published_output;
                if (ImGui::Button("View Routed Board")) {
                    qstate.preview_error.clear();
                    if (gui_is_dsn(scene.file_path)) {
                        if (gui_preview_session(qstate.scene, output, qstate.preview_error)) {
                            qstate.split_mode = GuiQuickSplitMode::Split2D3D;
                            qstate.needs_fit = true;
                        }
                    } else if (cb.on_open_board_path) cb.on_open_board_path(output);
                }
                ImGui::SameLine();
                const auto& message = qstate.preview_error.empty() ? output : qstate.preview_error;
                ImGui::TextUnformatted(message.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", message.c_str());
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

}  // namespace kr
