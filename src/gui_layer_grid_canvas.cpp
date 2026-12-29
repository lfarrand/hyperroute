// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_layer_grid_canvas.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "gui_app.hpp"

namespace kr {

namespace {

ImVec4 lg_imvec4(const GuiColor& c, float alpha_scale = 1.0f) {
    return ImVec4(c.r, c.g, c.b, c.a * alpha_scale);
}

ImU32 lg_imu32(const GuiColor& c, float alpha_scale = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(lg_imvec4(c, alpha_scale));
}

ImU32 lg_layer_u32(GuiLayerColor c, float alpha_scale = 1.0f) {
    const int a = std::clamp(static_cast<int>(std::lround(static_cast<float>(c.a) * alpha_scale)), 0, 255);
    return IM_COL32(c.r, c.g, c.b, a);
}

float lg_btn_w(const char* label, float min_w = 0.0f) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    return std::max(min_w, std::ceil(ts.x + st.FramePadding.x * 2.0f + 4.0f));
}

bool lg_zoom_mod_held(const ImGuiIO& io) {
#ifdef __APPLE__
    return io.KeyCtrl || io.KeySuper;
#else
    return io.KeyCtrl;
#endif
}

// Submit pre-triangulated concave copper zone mesh with zero internal AA fringe seams.
// Chunks into batches <= 4096 triangles (12288 vertices) so 16-bit ImDrawIdx never overflows.
void draw_triangulated_copper_mesh(ImDrawList* dl,
                                   const GuiTriangulatedPoly& mesh,
                                   const GuiLayerGridCamera& cam,
                                   float ox, float oy, float vw, float vh,
                                   ImU32 col) {
    if (mesh.tris.empty() || mesh.vertices.empty()) return;

    // Frustum / bounding-box cull against tile clip rect.
    const GuiVec2 bmin = cam.world_to_screen(mesh.min_x, mesh.min_y, ox, oy, vw, vh);
    const GuiVec2 bmax = cam.world_to_screen(mesh.max_x, mesh.max_y, ox, oy, vw, vh);
    if (bmax.x < ox - 2.0f || bmin.x > ox + vw + 2.0f ||
        bmax.y < oy - 2.0f || bmin.y > oy + vh + 2.0f) {
        return;
    }

    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    const float half_w = ox + vw * 0.5f;
    const float half_h = oy + vh * 0.5f;
    const float cx = cam.center_x_mm;
    const float cy = cam.center_y_mm;
    const float scale = cam.px_per_mm;

    constexpr std::size_t kBatchTris = 4096;
    const std::size_t total_tris = mesh.tris.size();
    for (std::size_t base = 0; base < total_tris; base += kBatchTris) {
        const std::size_t count = std::min(kBatchTris, total_tris - base);
        const int vtx_n = static_cast<int>(count * 3u);
        dl->PrimReserve(vtx_n, vtx_n);
        for (std::size_t k = 0; k < count; ++k) {
            const GuiTriIndex& t = mesh.tris[base + k];
            const GuiVec2& p0 = mesh.vertices[t.i0];
            const GuiVec2& p1 = mesh.vertices[t.i1];
            const GuiVec2& p2 = mesh.vertices[t.i2];
            const ImVec2 s0(half_w + (p0.x - cx) * scale, half_h + (p0.y - cy) * scale);
            const ImVec2 s1(half_w + (p1.x - cx) * scale, half_h + (p1.y - cy) * scale);
            const ImVec2 s2(half_w + (p2.x - cx) * scale, half_h + (p2.y - cy) * scale);
            dl->PrimVtx(s0, uv, col);
            dl->PrimVtx(s1, uv, col);
            dl->PrimVtx(s2, uv, col);
        }
    }
}

void draw_copper_layer_contents(ImDrawList* dl,
                                const GuiLayerGridScene& scene,
                                const GuiCopperLayerData& layer,
                                const GuiLayerGridCamera& cam,
                                float ox, float oy, float vw, float vh,
                                bool dark_theme) {
    const ImVec2 cmin(ox, oy);
    const ImVec2 cmax(ox + vw, oy + vh);
    const ImU32 tile_bg = dark_theme ? IM_COL32(5, 6, 8, 255) : IM_COL32(28, 35, 45, 255);
    const ImU32 hole_dark = dark_theme ? IM_COL32(6, 7, 10, 255) : IM_COL32(20, 25, 33, 255);
    const ImU32 drill_white = IM_COL32(248, 250, 253, 255);
    const ImU32 copper_col = lg_layer_u32(layer.color);

    dl->PushClipRect(cmin, cmax, true);
    dl->AddRectFilled(cmin, cmax, tile_bg);

    // 1. Filled copper zones / planes (concave ear-clipped triangles, zero internal seams)
    for (const auto& zone_mesh : layer.filled_zones) {
        draw_triangulated_copper_mesh(dl, zone_mesh, cam, ox, oy, vw, vh, copper_col);
    }

    // 2. Tracks & chorded arcs at true physical widths
    for (const auto& tr : layer.tracks) {
        const GuiVec2 a = cam.world_to_screen(tr.x1, tr.y1, ox, oy, vw, vh);
        const GuiVec2 b = cam.world_to_screen(tr.x2, tr.y2, ox, oy, vw, vh);
        if (std::max(a.x, b.x) < ox - 12.0f || std::min(a.x, b.x) > ox + vw + 12.0f ||
            std::max(a.y, b.y) < oy - 12.0f || std::min(a.y, b.y) > oy + vh + 12.0f) {
            continue;
        }
        const float thick = std::clamp(tr.width_mm * cam.px_per_mm, 1.0f, 36.0f);
        dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), copper_col, thick);
        if (thick >= 2.2f) {
            const float cap_r = thick * 0.5f;
            dl->AddCircleFilled(ImVec2(a.x, a.y), cap_r, copper_col, 10);
            dl->AddCircleFilled(ImVec2(b.x, b.y), cap_r, copper_col, 10);
        }
    }

    // 3. Copper pads on this layer (SMD, connect, and thru_hole annular pads with true shapes + rotations)
    std::vector<ImVec2> pad_pts;
    for (const auto& lp : layer.pads) {
        const GuiVec2 ctr = cam.world_to_screen(lp.pad.x, lp.pad.y, ox, oy, vw, vh);
        const float max_r = 0.55f * std::max(lp.pad.sx, lp.pad.sy) * cam.px_per_mm + 4.0f;
        if (ctr.x + max_r < ox || ctr.x - max_r > ox + vw ||
            ctr.y + max_r < oy || ctr.y - max_r > oy + vh) {
            continue;
        }
        const std::vector<GuiVec2> outline = gui_pad_outline_world_mm(lp.pad);
        if (outline.size() >= 3) {
            pad_pts.clear();
            pad_pts.reserve(outline.size());
            for (const auto& pt : outline) {
                const GuiVec2 sp = cam.world_to_screen(pt.x, pt.y, ox, oy, vw, vh);
                pad_pts.push_back(ImVec2(sp.x, sp.y));
            }
            dl->AddConvexPolyFilled(pad_pts.data(), static_cast<int>(pad_pts.size()), copper_col);
        }
    }

    // 4. Vias spanning this layer (annular ring at true scale + crisp high-contrast dark pinhole)
    for (const auto& via : layer.vias) {
        const GuiVec2 ctr = cam.world_to_screen(via.x, via.y, ox, oy, vw, vh);
        const float r_out = 0.5f * via.size_mm * cam.px_per_mm;
        const float r_in = std::max(0.85f, 0.5f * via.drill_mm * cam.px_per_mm);
        const float cull_r = std::max(r_out, r_in) + 2.0f;
        if (ctr.x + cull_r < ox || ctr.x - cull_r > ox + vw ||
            ctr.y + cull_r < oy || ctr.y - cull_r > oy + vh) {
            continue;
        }
        if (!layer.is_plane_layer && r_out > r_in + 0.35f) {
            dl->AddCircleFilled(ImVec2(ctr.x, ctr.y), r_out, copper_col, 12);
        }
        dl->AddCircleFilled(ImVec2(ctr.x, ctr.y), r_in, hole_dark, 10);
        if (layer.is_plane_layer && r_in >= 1.1f) {
            dl->AddCircle(ImVec2(ctr.x, ctr.y), r_in, IM_COL32(25, 30, 38, 175), 10, 0.75f);
        }
    }

    // 5. Through-hole & NPTH drill holes (crisp bright white holes with subtle dark rim)
    for (const auto& dh : layer.drill_holes) {
        const GuiVec2 ctr = cam.world_to_screen(dh.pad.x, dh.pad.y, ox, oy, vw, vh);
        const float r_x = std::max(1.25f, 0.5f * dh.drill_sx_mm * cam.px_per_mm);
        const float r_y = std::max(1.25f, 0.5f * dh.drill_sy_mm * cam.px_per_mm);
        const float max_r = std::max(r_x, r_y) + 2.0f;
        if (ctr.x + max_r < ox || ctr.x - max_r > ox + vw ||
            ctr.y + max_r < oy || ctr.y - max_r > oy + vh) {
            continue;
        }
        if (dh.drill_is_oval && std::fabs(dh.drill_sx_mm - dh.drill_sy_mm) > 0.05f) {
            GuiQuickPad drill_pad = dh.pad;
            drill_pad.sx = std::max(0.15f, dh.drill_sx_mm);
            drill_pad.sy = std::max(0.15f, dh.drill_sy_mm);
            drill_pad.shape = GuiPadShape::Oval;
            const std::vector<GuiVec2> outline = gui_pad_outline_world_mm(drill_pad);
            if (outline.size() >= 3) {
                pad_pts.clear();
                pad_pts.reserve(outline.size());
                for (const auto& pt : outline) {
                    const GuiVec2 sp = cam.world_to_screen(pt.x, pt.y, ox, oy, vw, vh);
                    pad_pts.push_back(ImVec2(sp.x, sp.y));
                }
                dl->AddConvexPolyFilled(pad_pts.data(), static_cast<int>(pad_pts.size()), drill_white);
                dl->AddPolyline(pad_pts.data(), static_cast<int>(pad_pts.size()), hole_dark,
                                ImDrawFlags_Closed, 1.0f);
            }
        } else {
            const float r = std::max(r_x, r_y);
            dl->AddCircleFilled(ImVec2(ctr.x, ctr.y), r + 0.7f, hole_dark, 16);
            dl->AddCircleFilled(ImVec2(ctr.x, ctr.y), r, drill_white, 16);
        }
    }

    // 6. Edge.Cuts board outline framing each copper layer cleanly
    const ImU32 edge_col = dark_theme ? IM_COL32(132, 146, 168, 72) : IM_COL32(158, 174, 198, 118);
    for (const auto& e : scene.outline_edges_mm) {
        const GuiVec2 a = cam.world_to_screen(e.x1, e.y1, ox, oy, vw, vh);
        const GuiVec2 b = cam.world_to_screen(e.x2, e.y2, ox, oy, vw, vh);
        dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), edge_col, 1.0f);
    }

    dl->PopClipRect();
}

}  // namespace

void gui_render_layer_grid_pane(GuiLayerGridState& state,
                                const GuiThemeTokens& tokens,
                                const GuiFonts& fonts,
                                float s,
                                float pane_w,
                                float pane_h,
                                const GuiLayerGridCallbacks& cb) {
    const bool dark = (tokens.id == GuiThemeId::Dark);
    const float pad_x = std::round(tokens.spacing_md * s);
    const float pad_y = std::round(12.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    const float gap_md = std::round(tokens.spacing_md * s);

    const ImU32 grid_outer_bg = dark ? IM_COL32(5, 6, 8, 255) : lg_imu32(tokens.canvas_bg);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(grid_outer_bg));
    ImGui::PushStyleColor(ImGuiCol_Border, lg_imvec4(tokens.border_default));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##LayerGridContainer", ImVec2(pane_w, pane_h), ImGuiChildFlags_Border,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (!state.scene.loaded || state.scene.layers.empty()) {
        ImGui::SetCursorPos(ImVec2(pad_x, pad_y * 2.0f));
        ImGui::PushTextWrapPos(pane_w - pad_x);
        ImGui::TextColored(lg_imvec4(tokens.text_secondary),
                           "No copper layers loaded. Open a .hr, .kicad_pcb or .dsn board to inspect its layer stackup.");
        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        return;
    }

    // Clamp solo index in case board switched to fewer layers.
    if (state.solo_layer_idx >= static_cast<int>(state.scene.layers.size())) {
        state.solo_layer_idx = -1;
    }
    const bool solo_mode = (state.solo_layer_idx >= 0);

    // 1. Compact Toolbar (wraps cleanly at 800x600 and 250% zoom with zero clipping)
    ImGui::PushStyleColor(ImGuiCol_ChildBg, lg_imvec4(tokens.card_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
    ImGui::BeginChild("##LayerGridToolbar", ImVec2(pane_w, 0.0f),
                      ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const float bar_right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - pad_x;
    bool first_tb_item = true;
    auto flow_tb = [&](float w, float gap) {
        if (!first_tb_item) {
            if (ImGui::GetItemRectMax().x + gap + w <= bar_right) {
                ImGui::SameLine(0.0f, gap);
            }
        }
        first_tb_item = false;
    };

    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(10.0f * s), std::round(5.0f * s)));

    if (solo_mode) {
        const float w_back = lg_btn_w("Back to Grid");
        flow_tb(w_back, gap_sm);
        ImGui::PushStyleColor(ImGuiCol_Button, lg_imvec4(tokens.accent_subtle_bg));
        ImGui::PushStyleColor(ImGuiCol_Text, lg_imvec4(tokens.accent_subtle_fg));
        ImGui::PushStyleColor(ImGuiCol_Border, lg_imvec4(tokens.accent_primary));
        if (ImGui::Button("Back to Grid", ImVec2(w_back, 0.0f))) {
            state.solo_layer_idx = -1;
            state.needs_fit = true;
        }
        ImGui::PopStyleColor(3);

        const int n_layers = static_cast<int>(state.scene.layers.size());
        const float w_prev = lg_btn_w("<##PrevLayer");
        const float w_next = lg_btn_w(">##NextLayer");
        flow_tb(w_prev + w_next + gap_sm, gap_sm);
        if (ImGui::Button("<##PrevLayer", ImVec2(w_prev, 0.0f))) {
            state.solo_layer_idx = (state.solo_layer_idx + n_layers - 1) % n_layers;
        }
        ImGui::SameLine(0.0f, gap_sm);
        if (ImGui::Button(">##NextLayer", ImVec2(w_next, 0.0f))) {
            state.solo_layer_idx = (state.solo_layer_idx + 1) % n_layers;
        }
    } else {
        const float w_c1 = lg_btn_w("1 Col");
        const float w_c2 = lg_btn_w("2 Col");
        const float w_c4 = lg_btn_w("4 Col");
        const float seg_w = w_c1 + w_c2 + w_c4 + 2 * gap_sm;
        flow_tb(seg_w, gap_sm);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, gap_sm));
        auto col_btn = [&](const char* lbl, GuiLayerGridColumns cols, float bw) {
            const bool act = (state.columns == cols);
            ImGui::PushStyleColor(ImGuiCol_Button, lg_imvec4(act ? tokens.accent_subtle_bg : tokens.button_bg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lg_imvec4(act ? tokens.accent_subtle_bg : tokens.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Text, lg_imvec4(act ? tokens.accent_subtle_fg : tokens.text_secondary));
            ImGui::PushStyleColor(ImGuiCol_Border, lg_imvec4(act ? tokens.accent_primary : tokens.border_default));
            if (ImGui::Button(lbl, ImVec2(bw, 0.0f))) {
                if (state.columns != cols) {
                    state.columns = cols;
                    state.needs_fit = true;
                }
            }
            ImGui::PopStyleColor(4);
        };
        col_btn("1 Col", GuiLayerGridColumns::One, w_c1);
        ImGui::SameLine();
        col_btn("2 Col", GuiLayerGridColumns::Two, w_c2);
        ImGui::SameLine();
        col_btn("4 Col", GuiLayerGridColumns::Four, w_c4);
        ImGui::PopStyleVar();
    }

    const float w_fit = lg_btn_w("Fit##LayersFit");
    flow_tb(w_fit, gap_md);
    if (ImGui::Button("Fit##LayersFit", ImVec2(w_fit, 0.0f))) {
        state.needs_fit = true;
    }

    if (cb.on_export_png) {
        const float w_exp = lg_btn_w("Export PNG...");
        flow_tb(w_exp, gap_md);
        if (ImGui::Button("Export PNG...", ImVec2(w_exp, 0.0f))) {
            cb.on_export_png();
        }
    }

    // Muted hint when space permits on the same row.
    const char* hint = solo_mode
        ? "Drag: pan  |  Scroll: zoom  |  Double-click: fit"
        : "Drag: pan all  |  Scroll: zoom all  |  Shift+Scroll: scroll grid  |  Click layer title: solo";
    const float hint_w = ImGui::CalcTextSize(hint).x;
    if (ImGui::GetItemRectMax().x + gap_md + hint_w <= bar_right) {
        ImGui::SameLine(0.0f, gap_md);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(lg_imvec4(tokens.text_muted), "%s", hint);
    }

    ImGui::PopStyleVar();  // FramePadding
    const float toolbar_h = ImGui::GetWindowHeight();
    ImGui::EndChild();
    ImGui::PopStyleVar();  // WindowPadding
    ImGui::PopStyleColor();

    // Subtle divider below toolbar
    {
        const ImVec2 wp = ImGui::GetWindowPos();
        ImGui::GetWindowDrawList()->AddLine(
            ImVec2(wp.x, wp.y + toolbar_h),
            ImVec2(wp.x + pane_w, wp.y + toolbar_h),
            lg_imu32(tokens.border_subtle), 1.0f);
    }

    const float scroll_h = std::max(80.0f, pane_h - toolbar_h - 1.0f);
    ImGui::SetCursorPos(ImVec2(0.0f, toolbar_h + 1.0f));

    if (solo_mode) {
        // Solo / Expanded Full-Pane Single Layer View
        const auto& layer = state.scene.layers[static_cast<std::size_t>(state.solo_layer_idx)];
        const float outer_pad = std::round(16.0f * s);
        const float hdr_h = ImGui::GetTextLineHeight() + std::round(8.0f * s);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(grid_outer_bg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(outer_pad, std::round(12.0f * s)));
        ImGui::BeginChild("##LayerSoloPane", ImVec2(pane_w, scroll_h), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        const float inner_w = std::max(60.0f, ImGui::GetContentRegionAvail().x);
        const float inner_h = std::max(60.0f, ImGui::GetContentRegionAvail().y - hdr_h);

        // Layer header line (matches reference screenshot typography)
        const ImVec4 title_col = dark ? ImVec4(0.96f, 0.97f, 0.99f, 1.0f) : lg_imvec4(tokens.text_primary);
        const ImVec4 sub_col = dark ? ImVec4(0.68f, 0.72f, 0.78f, 1.0f) : lg_imvec4(tokens.text_secondary);
        if (fonts.bold) ImGui::PushFont(fonts.bold);
        ImGui::TextColored(title_col, "%s", layer.name.c_str());
        if (fonts.bold) ImGui::PopFont();
        ImGui::SameLine(0.0f, std::round(12.0f * s));
        ImGui::TextColored(sub_col, "%s", layer.role_subtitle.c_str());

        if (state.needs_fit ||
            std::fabs(inner_w - state.last_tile_w) > 4.0f ||
            std::fabs(inner_h - state.last_tile_h) > 4.0f) {
            state.camera.fit(state.scene, inner_w, inner_h, 0.04f);
            state.last_tile_w = inner_w;
            state.last_tile_h = inner_h;
            state.needs_fit = false;
        }

        const ImVec2 sp = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##SoloLayerCanvas", ImVec2(inner_w, inner_h),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        const ImGuiIO& io = ImGui::GetIO();

        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            state.camera.fit(state.scene, inner_w, inner_h, 0.04f);
        }
        if (active && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) ||
                       ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))) {
            state.camera.pan_pixels(io.MouseDelta.x, io.MouseDelta.y);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (hovered && io.MouseWheel != 0.0f && !lg_zoom_mod_held(io)) {
            const float factor = std::pow(1.18f, io.MouseWheel);
            state.camera.zoom_at_screen(factor, io.MousePos.x, io.MousePos.y, sp.x, sp.y, inner_w, inner_h);
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        draw_copper_layer_contents(dl, state.scene, layer, state.camera, sp.x, sp.y, inner_w, inner_h, dark);
        dl->AddRect(sp, ImVec2(sp.x + inner_w, sp.y + inner_h),
                    dark ? IM_COL32(34, 40, 50, 180) : lg_imu32(tokens.border_default), 0.0f, 0, 1.0f);

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    } else {
        // Scrollable Multi-Layer Grid View
        const float outer_pad_x = std::round(22.0f * s);
        const float outer_pad_y = std::round(16.0f * s);
        const float col_gap = std::round(24.0f * s);
        const float row_gap = std::round(20.0f * s);
        const float hdr_gap = std::round(6.0f * s);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(grid_outer_bg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(outer_pad_x, outer_pad_y));
        ImGui::BeginChild("##LayerGridScroll", ImVec2(pane_w, scroll_h), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollWithMouse);

        const float content_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
        const float min_tile_w = std::round(220.0f * std::min(s, 1.35f));
        const int cols = gui_effective_grid_columns(state.columns, state.scene.layers.size(),
                                                    content_w, min_tile_w);
        const float tile_w = std::floor((content_w - col_gap * static_cast<float>(cols - 1)) /
                                        static_cast<float>(cols));
        const float min_tile_h = std::round(150.0f * std::min(s, 1.35f));
        const float max_tile_h = std::max(min_tile_h + 60.0f, scroll_h * (cols == 1 ? 0.78f : 0.56f));
        const float tile_h = gui_compute_tile_height(state.scene, tile_w, min_tile_h, max_tile_h);

        if (state.needs_fit ||
            std::fabs(tile_w - state.last_tile_w) > 4.0f ||
            std::fabs(tile_h - state.last_tile_h) > 4.0f) {
            state.camera.fit(state.scene, tile_w, tile_h, 0.035f);
            state.last_tile_w = tile_w;
            state.last_tile_h = tile_h;
            state.needs_fit = false;
        }

        const ImGuiIO& io = ImGui::GetIO();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float line_h = ImGui::GetTextLineHeight();
        const float hdr_h = line_h + hdr_gap;
        const ImVec4 title_col = dark ? ImVec4(0.96f, 0.97f, 0.99f, 1.0f) : lg_imvec4(tokens.text_primary);
        const ImVec4 sub_col = dark ? ImVec4(0.68f, 0.72f, 0.78f, 1.0f) : lg_imvec4(tokens.text_secondary);

        bool any_tile_hovered = false;
        int clicked_solo = -1;
        const std::size_t n_layers = state.scene.layers.size();
        const ImVec2 base_cursor = ImGui::GetCursorPos();

        for (std::size_t idx = 0; idx < n_layers; ++idx) {
            const auto& layer = state.scene.layers[idx];
            const int r = static_cast<int>(idx) / cols;
            const int c = static_cast<int>(idx) % cols;
            const float tx = base_cursor.x + static_cast<float>(c) * (tile_w + col_gap);
            const float ty = base_cursor.y + static_cast<float>(r) * (hdr_h + tile_h + row_gap);

            ImGui::PushID(static_cast<int>(idx));

            // Clickable header line above the tile: bold layer name + muted role subtitle
            ImGui::SetCursorPos(ImVec2(tx, ty));
            const ImVec2 hdr_sp = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##LayerHdrBtn", ImVec2(tile_w, hdr_h));
            const bool hdr_hovered = ImGui::IsItemHovered();
            if (hdr_hovered) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s — %s\nClick to expand full pane",
                                  layer.name.c_str(), layer.role_subtitle.c_str());
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                clicked_solo = static_cast<int>(idx);
            }

            // Render header text cleanly clipped to tile width so narrow/zoomed tiles never overflow
            const ImVec2 hdr_clip_min(hdr_sp.x, hdr_sp.y - 2.0f);
            const ImVec2 hdr_clip_max(hdr_sp.x + tile_w, hdr_sp.y + hdr_h);
            dl->PushClipRect(hdr_clip_min, hdr_clip_max, true);
            ImFont* bold_f = fonts.bold ? fonts.bold : ImGui::GetFont();
            ImFont* reg_f = fonts.regular ? fonts.regular : ImGui::GetFont();
            const float fsize = ImGui::GetFontSize();
            const ImU32 name_u32 = ImGui::ColorConvertFloat4ToU32(hdr_hovered ? lg_imvec4(tokens.accent_subtle_fg) : title_col);
            const ImU32 sub_u32 = ImGui::ColorConvertFloat4ToU32(sub_col);
            const ImVec2 name_sz = bold_f->CalcTextSizeA(fsize, FLT_MAX, 0.0f, layer.name.c_str());
            dl->AddText(bold_f, fsize, hdr_sp, name_u32, layer.name.c_str());

            const float sub_x = hdr_sp.x + name_sz.x + std::round(12.0f * s);
            const char* expand_lbl = "Expand";
            const ImVec2 exp_sz = reg_f->CalcTextSizeA(fsize * 0.88f, FLT_MAX, 0.0f, expand_lbl);
            const bool show_expand_hint = hdr_hovered && (tile_w > name_sz.x + exp_sz.x + std::round(36.0f * s));
            const float sub_max_x = show_expand_hint ? (hdr_sp.x + tile_w - exp_sz.x - std::round(8.0f * s))
                                                     : (hdr_sp.x + tile_w);
            if (sub_x + 12.0f < sub_max_x) {
                dl->PushClipRect(ImVec2(sub_x, hdr_sp.y - 2.0f), ImVec2(sub_max_x, hdr_sp.y + hdr_h), true);
                dl->AddText(reg_f, fsize, ImVec2(sub_x, hdr_sp.y), sub_u32, layer.role_subtitle.c_str());
                dl->PopClipRect();
            }
            if (show_expand_hint) {
                dl->AddText(reg_f, fsize * 0.88f,
                            ImVec2(hdr_sp.x + tile_w - exp_sz.x, hdr_sp.y + std::round(1.0f * s)),
                            lg_imu32(tokens.accent_subtle_fg), expand_lbl);
            }
            dl->PopClipRect();

            // Copper tile canvas (synchronized pan & zoom across all tiles)
            ImGui::SetCursorPos(ImVec2(tx, ty + hdr_h));
            const ImVec2 cv_sp = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##LayerTileCanvas", ImVec2(tile_w, tile_h),
                                   ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();
            if (hovered) any_tile_hovered = true;

            if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                state.camera.fit(state.scene, tile_w, tile_h, 0.035f);
            }
            if (active && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) ||
                           ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))) {
                state.camera.pan_pixels(io.MouseDelta.x, io.MouseDelta.y);
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
            if (hovered && io.MouseWheel != 0.0f && !lg_zoom_mod_held(io) && !io.KeyShift) {
                const float factor = std::pow(1.18f, io.MouseWheel);
                state.camera.zoom_at_screen(factor, io.MousePos.x, io.MousePos.y,
                                            cv_sp.x, cv_sp.y, tile_w, tile_h);
            }

            draw_copper_layer_contents(dl, state.scene, layer, state.camera,
                                       cv_sp.x, cv_sp.y, tile_w, tile_h, dark);
            if (hovered || !dark) {
                const ImU32 frame_col = hovered
                    ? lg_imu32(tokens.border_strong)
                    : (dark ? IM_COL32(28, 34, 44, 150) : lg_imu32(tokens.border_default));
                dl->AddRect(cv_sp, ImVec2(cv_sp.x + tile_w, cv_sp.y + tile_h), frame_col, 0.0f, 0, 1.0f);
            }

            ImGui::PopID();
        }

        // Reserve total scrolled height cleanly so the vertical scrollbar matches the grid.
        const int total_rows = static_cast<int>((n_layers + static_cast<std::size_t>(cols) - 1u) /
                                                static_cast<std::size_t>(cols));
        const float total_grid_h = static_cast<float>(total_rows) * (hdr_h + tile_h) +
                                   static_cast<float>(std::max(0, total_rows - 1)) * row_gap;
        ImGui::SetCursorPos(ImVec2(base_cursor.x, base_cursor.y + total_grid_h));
        ImGui::Dummy(ImVec2(1.0f, outer_pad_y));

        // Vertical scroll via Shift+Wheel anywhere in the grid, or plain wheel over headers/gutters.
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
            io.MouseWheel != 0.0f && !lg_zoom_mod_held(io) &&
            (io.KeyShift || !any_tile_hovered)) {
            const float next_y = std::clamp(ImGui::GetScrollY() - io.MouseWheel * std::round(64.0f * s),
                                            0.0f, ImGui::GetScrollMaxY());
            ImGui::SetScrollY(next_y);
        }

        if (clicked_solo >= 0) {
            state.solo_layer_idx = clicked_solo;
            state.needs_fit = true;
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

}  // namespace kr
