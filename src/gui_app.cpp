// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "gui_dialogs.hpp"
#include "kr/version.hpp"
#include "misc/cpp/imgui_stdlib.h"

namespace fs = std::filesystem;

namespace kr {

namespace {

ImVec4 to_imvec4(const GuiColor& c, float alpha_scale = 1.0f) {
    return ImVec4(c.r, c.g, c.b, c.a * alpha_scale);
}

ImU32 to_imu32(const GuiColor& c, float alpha_scale = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(to_imvec4(c, alpha_scale));
}

void draw_pill_badge(ImDrawList* dl,
                     ImVec2 pos,
                     const char* text,
                     ImU32 bg,
                     ImU32 fg,
                     ImU32 border,
                     ImFont* font,
                     float font_size,
                     float pad_x = 8.0f,
                     float pad_y = 3.0f) {
    const ImVec2 ts = font ? font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text) : ImGui::CalcTextSize(text);
    const ImVec2 pmax(pos.x + ts.x + pad_x * 2.0f, pos.y + ts.y + pad_y * 2.0f);
    const float rad = (pmax.y - pos.y) * 0.5f;
    dl->AddRectFilled(pos, pmax, bg, rad);
    if ((border >> 24) != 0) dl->AddRect(pos, pmax, border, rad, 0, 1.0f);
    if (font) dl->AddText(font, font_size, ImVec2(pos.x + pad_x, pos.y + pad_y), fg, text);
    else dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), fg, text);
}

bool read_text_file(const std::string& path, std::string& out, std::string& error) {
    std::ifstream in(fs::path(path), std::ios::binary);
    if (!in) {
        error = "Cannot open file '" + path + "'";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool write_text_file(const std::string& path, const std::string& content, std::string& error) {
    std::ofstream out(fs::path(path), std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "Cannot write file '" + path + "'";
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!out.good()) {
        error = "Write failed for '" + path + "'";
        return false;
    }
    return true;
}

}  // namespace

GuiApp::GuiApp() {
    system_theme_ = gui_detect_system_theme();
    active_theme_id_ = gui_resolve_theme(theme_mode_, system_theme_);
    tokens_ = gui_theme_tokens(active_theme_id_);
}

void GuiApp::initialize(const GuiFonts& fonts,
                        const std::string& prefs_path_override,
                        bool persist_prefs) {
    fonts_ = fonts;
    persist_prefs_ = persist_prefs;
    prefs_path_ = prefs_path_override.empty() ? gui_default_prefs_path() : prefs_path_override;
    system_theme_ = gui_detect_system_theme();

    if (persist_prefs_) {
        std::string err;
        if (load_gui_user_prefs(prefs_path_, prefs_, err)) {
            theme_mode_ = prefs_.theme_mode;
            show_advanced_ = prefs_.show_advanced;
        }
    }
    router_binary_ = gui_find_hyperroute_binary(prefs_.router_binary);
    active_theme_id_ = gui_resolve_theme(theme_mode_, system_theme_);
    tokens_ = gui_theme_tokens(active_theme_id_);
    theme_dirty_ = true;
}

void GuiApp::set_theme_mode(GuiThemeMode mode) {
    theme_mode_ = mode;
    prefs_.theme_mode = mode;
    active_theme_id_ = gui_resolve_theme(theme_mode_, system_theme_);
    tokens_ = gui_theme_tokens(active_theme_id_);
    theme_dirty_ = true;
    save_prefs_if_enabled();
}

void GuiApp::save_prefs_if_enabled() {
    if (!persist_prefs_ || prefs_path_.empty()) return;
    prefs_.theme_mode = theme_mode_;
    prefs_.show_advanced = show_advanced_;
    prefs_.router_binary = router_binary_;
    std::string ignored;
    save_gui_user_prefs(prefs_path_, prefs_, ignored);
}

void GuiApp::sync_theme(const std::function<void(GuiThemeId)>& on_theme_applied) {
    if (!theme_dirty_) return;
    theme_dirty_ = false;
    active_theme_id_ = gui_resolve_theme(theme_mode_, system_theme_);
    tokens_ = gui_theme_tokens(active_theme_id_);

    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 0.0f;
    st.ChildRounding = tokens_.radius_card;
    st.FrameRounding = tokens_.radius_control;
    st.PopupRounding = tokens_.radius_card;
    st.ScrollbarRounding = 6.0f;
    st.GrabRounding = tokens_.radius_control;
    st.TabRounding = tokens_.radius_control;

    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = tokens_.border_width;
    st.PopupBorderSize = tokens_.border_width;
    st.FrameBorderSize = tokens_.border_width;

    st.WindowPadding = ImVec2(0.0f, 0.0f);
    st.FramePadding = ImVec2(10.0f, 6.0f);
    st.ItemSpacing = ImVec2(8.0f, 8.0f);
    st.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    st.ScrollbarSize = 11.0f;

    ImVec4* col = st.Colors;
    col[ImGuiCol_Text] = to_imvec4(tokens_.text_primary);
    col[ImGuiCol_TextDisabled] = to_imvec4(tokens_.text_muted);
    col[ImGuiCol_WindowBg] = to_imvec4(tokens_.canvas_bg);
    col[ImGuiCol_ChildBg] = to_imvec4(tokens_.card_bg);
    col[ImGuiCol_PopupBg] = to_imvec4(tokens_.card_bg);
    col[ImGuiCol_Border] = to_imvec4(tokens_.border_default);
    col[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    col[ImGuiCol_FrameBg] = to_imvec4(tokens_.input_bg);
    col[ImGuiCol_FrameBgHovered] = to_imvec4(tokens_.input_hover_bg);
    col[ImGuiCol_FrameBgActive] = to_imvec4(tokens_.accent_subtle_bg);
    col[ImGuiCol_TitleBg] = to_imvec4(tokens_.header_bg);
    col[ImGuiCol_TitleBgActive] = to_imvec4(tokens_.header_bg);
    col[ImGuiCol_TitleBgCollapsed] = to_imvec4(tokens_.header_bg);
    col[ImGuiCol_MenuBarBg] = to_imvec4(tokens_.header_bg);
    col[ImGuiCol_ScrollbarBg] = to_imvec4(tokens_.scrollbar_bg);
    col[ImGuiCol_ScrollbarGrab] = to_imvec4(tokens_.scrollbar_grab);
    col[ImGuiCol_ScrollbarGrabHovered] = to_imvec4(tokens_.scrollbar_grab_hover);
    col[ImGuiCol_ScrollbarGrabActive] = to_imvec4(tokens_.accent_primary);
    col[ImGuiCol_CheckMark] = to_imvec4(tokens_.accent_primary);
    col[ImGuiCol_SliderGrab] = to_imvec4(tokens_.accent_primary);
    col[ImGuiCol_SliderGrabActive] = to_imvec4(tokens_.accent_primary_hover);
    col[ImGuiCol_Button] = to_imvec4(tokens_.button_bg);
    col[ImGuiCol_ButtonHovered] = to_imvec4(tokens_.button_hover_bg);
    col[ImGuiCol_ButtonActive] = to_imvec4(tokens_.button_active_bg);
    col[ImGuiCol_Header] = to_imvec4(tokens_.accent_subtle_bg);
    col[ImGuiCol_HeaderHovered] = to_imvec4(tokens_.button_hover_bg);
    col[ImGuiCol_HeaderActive] = to_imvec4(tokens_.accent_subtle_bg);
    col[ImGuiCol_Separator] = to_imvec4(tokens_.border_subtle);
    col[ImGuiCol_SeparatorHovered] = to_imvec4(tokens_.focus_ring);
    col[ImGuiCol_SeparatorActive] = to_imvec4(tokens_.accent_primary);
    col[ImGuiCol_ResizeGrip] = to_imvec4(tokens_.border_strong);
    col[ImGuiCol_ResizeGripHovered] = to_imvec4(tokens_.focus_ring);
    col[ImGuiCol_ResizeGripActive] = to_imvec4(tokens_.accent_primary);
    col[ImGuiCol_TextSelectedBg] = to_imvec4(tokens_.accent_primary, 0.28f);
    col[ImGuiCol_NavHighlight] = to_imvec4(tokens_.focus_ring);
    col[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, active_theme_id_ == GuiThemeId::Dark ? 0.62f : 0.35f);

    if (on_theme_applied) on_theme_applied(active_theme_id_);
}

bool GuiApp::trigger_run() {
    if (runner_.is_running()) return false;
    const auto issues = gui_validate_state(state_);
    if (gui_has_validation_errors(issues)) {
        toast_message_ = "Fix validation errors before running HyperRoute.";
        toast_until_time_ = ImGui::GetTime() + 4.0;
        return false;
    }
    const auto args = gui_build_cli_args(state_);
    const std::string bin = router_binary_.empty() ? gui_find_hyperroute_binary() : router_binary_;
    if (runner_.start(bin, args)) {
        const std::string& inp = state_.value("input").str_val;
        const std::string& pcb = state_.value("pcb_in").str_val;
        if (!inp.empty()) gui_prefs_record_recent(prefs_.recent_inputs, inp);
        else if (!pcb.empty()) gui_prefs_record_recent(prefs_.recent_inputs, pcb);
        save_prefs_if_enabled();
        return true;
    }
    return false;
}

void GuiApp::draw_brand_icon(ImDrawList* dl, ImVec2 pos, float size) const {
    const float r = size * 0.22f;
    const ImVec2 pmax(pos.x + size, pos.y + size);
    dl->AddRectFilled(pos, pmax, to_imu32(tokens_.accent_secondary_bg), r);
    dl->AddRect(pos, pmax, to_imu32(tokens_.accent_secondary, 0.75f), r, 0, 1.25f);

    const ImU32 copper = to_imu32(tokens_.accent_secondary);
    const ImU32 pad_hole = to_imu32(tokens_.accent_secondary_bg);
    const ImVec2 a(pos.x + size * 0.26f, pos.y + size * 0.72f);
    const ImVec2 b(pos.x + size * 0.46f, pos.y + size * 0.72f);
    const ImVec2 c(pos.x + size * 0.56f, pos.y + size * 0.28f);
    const ImVec2 d(pos.x + size * 0.75f, pos.y + size * 0.28f);
    dl->AddLine(a, b, copper, 2.2f);
    dl->AddLine(b, c, copper, 2.2f);
    dl->AddLine(c, d, copper, 2.2f);
    dl->AddCircleFilled(a, size * 0.13f, copper);
    dl->AddCircleFilled(a, size * 0.055f, pad_hole);
    dl->AddCircleFilled(d, size * 0.13f, copper);
    dl->AddCircleFilled(d, size * 0.055f, pad_hole);
}

void GuiApp::draw_category_icon(ImDrawList* dl, GuiCategory cat, ImVec2 c, float r, ImU32 col) const {
    const float lw = 1.6f;
    switch (cat) {
        case GuiCategory::QuickStart: {
            ImVec2 p1(c.x - r * 0.55f, c.y - r * 0.75f);
            ImVec2 p2(c.x + r * 0.78f, c.y);
            ImVec2 p3(c.x - r * 0.55f, c.y + r * 0.75f);
            dl->AddTriangle(p1, p2, p3, col, lw);
            break;
        }
        case GuiCategory::RoutingSearch: {
            dl->AddCircleFilled(ImVec2(c.x - r * 0.7f, c.y + r * 0.55f), 2.2f, col);
            dl->AddCircleFilled(ImVec2(c.x + r * 0.7f, c.y - r * 0.55f), 2.2f, col);
            dl->AddLine(ImVec2(c.x - r * 0.6f, c.y + r * 0.55f), ImVec2(c.x - r * 0.1f, c.y + r * 0.55f), col, lw);
            dl->AddLine(ImVec2(c.x - r * 0.1f, c.y + r * 0.55f), ImVec2(c.x + r * 0.2f, c.y - r * 0.55f), col, lw);
            dl->AddLine(ImVec2(c.x + r * 0.2f, c.y - r * 0.55f), ImVec2(c.x + r * 0.6f, c.y - r * 0.55f), col, lw);
            break;
        }
        case GuiCategory::DiffPairsLength: {
            dl->AddLine(ImVec2(c.x - r * 0.8f, c.y - r * 0.35f), ImVec2(c.x + r * 0.8f, c.y - r * 0.35f), col, lw);
            dl->AddLine(ImVec2(c.x - r * 0.8f, c.y + r * 0.35f), ImVec2(c.x - r * 0.2f, c.y + r * 0.35f), col, lw);
            dl->AddLine(ImVec2(c.x - r * 0.2f, c.y + r * 0.35f), ImVec2(c.x, c.y + r * 0.75f), col, lw);
            dl->AddLine(ImVec2(c.x, c.y + r * 0.75f), ImVec2(c.x + r * 0.25f, c.y + r * 0.35f), col, lw);
            dl->AddLine(ImVec2(c.x + r * 0.25f, c.y + r * 0.35f), ImVec2(c.x + r * 0.8f, c.y + r * 0.35f), col, lw);
            break;
        }
        case GuiCategory::PowerPlanes: {
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r * 0.7f), ImVec2(c.x + r * 0.8f, c.y - r * 0.1f), col, 2.0f, 0, lw);
            dl->AddRectFilled(ImVec2(c.x - r * 0.8f, c.y + r * 0.15f), ImVec2(c.x + r * 0.8f, c.y + r * 0.7f), col, 2.0f);
            break;
        }
        case GuiCategory::PlacementFloorplan: {
            const float g = r * 0.15f;
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r * 0.8f), ImVec2(c.x - g, c.y - g), col, 1.5f, 0, lw);
            dl->AddRect(ImVec2(c.x + g, c.y - r * 0.8f), ImVec2(c.x + r * 0.8f, c.y + r * 0.15f), col, 1.5f, 0, lw);
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y + g), ImVec2(c.x - g, c.y + r * 0.8f), col, 1.5f, 0, lw);
            dl->AddRect(ImVec2(c.x + g, c.y + r * 0.42f), ImVec2(c.x + r * 0.8f, c.y + r * 0.8f), col, 1.5f, 0, lw);
            break;
        }
        case GuiCategory::AuditsSignoff: {
            ImVec2 pts[5] = {
                ImVec2(c.x, c.y - r * 0.85f),
                ImVec2(c.x + r * 0.72f, c.y - r * 0.45f),
                ImVec2(c.x + r * 0.58f, c.y + r * 0.38f),
                ImVec2(c.x, c.y + r * 0.85f),
                ImVec2(c.x - r * 0.58f, c.y + r * 0.38f),
            };
            dl->AddLine(pts[0], pts[1], col, lw);
            dl->AddLine(pts[1], pts[2], col, lw);
            dl->AddLine(pts[2], pts[3], col, lw);
            dl->AddLine(pts[3], pts[4], col, lw);
            dl->AddLine(pts[4], ImVec2(c.x - r * 0.72f, c.y - r * 0.45f), col, lw);
            dl->AddLine(ImVec2(c.x - r * 0.72f, c.y - r * 0.45f), pts[0], col, lw);
            dl->AddLine(ImVec2(c.x - r * 0.25f, c.y + r * 0.05f), ImVec2(c.x - r * 0.03f, c.y + r * 0.28f), col, lw);
            dl->AddLine(ImVec2(c.x - r * 0.03f, c.y + r * 0.28f), ImVec2(c.x + r * 0.34f, c.y - r * 0.22f), col, lw);
            break;
        }
        case GuiCategory::ThermalDc: {
            dl->AddLine(ImVec2(c.x + r * 0.1f, c.y - r * 0.85f), ImVec2(c.x - r * 0.45f, c.y + r * 0.05f), col, lw);
            dl->AddLine(ImVec2(c.x - r * 0.45f, c.y + r * 0.05f), ImVec2(c.x + r * 0.08f, c.y + r * 0.05f), col, lw);
            dl->AddLine(ImVec2(c.x + r * 0.08f, c.y + r * 0.05f), ImVec2(c.x - r * 0.18f, c.y + r * 0.85f), col, lw);
            break;
        }
        case GuiCategory::FabAssembly: {
            dl->AddCircle(c, r * 0.72f, col, 16, lw);
            dl->AddCircleFilled(c, r * 0.24f, col);
            break;
        }
        case GuiCategory::LiveReports: {
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r * 0.65f), ImVec2(c.x + r * 0.8f, c.y + r * 0.55f), col, 2.0f, 0, lw);
            dl->AddLine(ImVec2(c.x - r * 0.35f, c.y + r * 0.85f), ImVec2(c.x + r * 0.35f, c.y + r * 0.85f), col, lw);
            dl->AddLine(ImVec2(c.x, c.y + r * 0.55f), ImVec2(c.x, c.y + r * 0.85f), col, lw);
            break;
        }
        case GuiCategory::AdvancedPerf: {
            for (int row = -1; row <= 1; ++row) {
                const float y = c.y + static_cast<float>(row) * r * 0.55f;
                dl->AddLine(ImVec2(c.x - r * 0.8f, y), ImVec2(c.x + r * 0.8f, y), col, lw);
                const float kx = c.x + (row == 0 ? r * 0.32f : -r * 0.32f);
                dl->AddCircleFilled(ImVec2(kx, y), 2.4f, col);
            }
            break;
        }
    }
}

bool GuiApp::draw_toggle_switch(const char* id, bool* value) const {
    const float height = 22.0f;
    const float width = 42.0f;
    const float radius = height * 0.5f;

    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    bool changed = false;
    if (ImGui::IsItemClicked()) {
        *value = !(*value);
        changed = true;
    }
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const ImU32 bg = *value
        ? to_imu32(hovered ? tokens_.accent_primary_hover : tokens_.accent_primary)
        : to_imu32(hovered ? tokens_.button_hover_bg : tokens_.button_bg);
    const ImU32 border = *value ? to_imu32(tokens_.accent_primary) : to_imu32(tokens_.border_strong);
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), bg, radius);
    dl->AddRect(p, ImVec2(p.x + width, p.y + height), border, radius, 0, 1.0f);

    const float knob_x = *value ? (p.x + width - radius) : (p.x + radius);
    const ImU32 knob_col = *value ? to_imu32(tokens_.text_on_accent) : to_imu32(tokens_.text_secondary);
    dl->AddCircleFilled(ImVec2(knob_x, p.y + radius), radius - 3.2f, knob_col);
    return changed;
}

void GuiApp::render_frame() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K, false)) {
        focus_search_next_frame_ = true;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    const ImGuiWindowFlags root_flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::Begin("##HyperRouteRoot", nullptr, root_flags);
    ImGui::PopStyleVar(2);

    const float total_w = vp->WorkSize.x;
    const float total_h = vp->WorkSize.y;
    const float header_h = tokens_.header_height;
    const float sidebar_w = std::min(tokens_.sidebar_width, std::max(210.0f, total_w * 0.22f));
    const float body_h = std::max(200.0f, total_h - header_h);
    dock_height_ = std::clamp(dock_height_, 165.0f, std::max(190.0f, body_h - 180.0f));

    render_header_bar(total_w);

    // Horizontal hairline under header
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddLine(p, ImVec2(p.x + total_w, p.y), to_imu32(tokens_.border_default), 1.0f);
    }

    // Main split: Sidebar (left) | Workspace + Bottom Dock (right)
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    render_sidebar(sidebar_w, body_h);
    ImGui::SameLine();

    const float right_w = std::max(320.0f, total_w - sidebar_w);
    ImGui::BeginGroup();
    const float splitter_h = 5.0f;
    const float work_h = std::max(140.0f, body_h - dock_height_ - splitter_h);
    if (board_view_) render_pcb(right_w, work_h);
    else render_workspace(right_w, work_h);

    // Draggable horizontal splitter between option workspace and execution dock
    {
        const ImVec2 sp = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##DockSplitter", ImVec2(right_w, splitter_h));
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (active) {
            dock_height_ -= ImGui::GetIO().MouseDelta.y;
            dock_height_ = std::clamp(dock_height_, 165.0f, std::max(190.0f, body_h - 180.0f));
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(sp, ImVec2(sp.x + right_w, sp.y + splitter_h),
                          to_imu32((hovered || active) ? tokens_.accent_subtle_bg : tokens_.canvas_bg));
        dl->AddLine(ImVec2(sp.x, sp.y + splitter_h * 0.5f),
                    ImVec2(sp.x + right_w, sp.y + splitter_h * 0.5f),
                    to_imu32((hovered || active) ? tokens_.accent_primary : tokens_.border_default), 1.0f);
    }

    render_execution_dock(right_w, dock_height_);
    ImGui::EndGroup();
    ImGui::PopStyleVar();

    render_import_cli_modal();

    // Subtle floating toast notification
    if (!toast_message_.empty() && ImGui::GetTime() < toast_until_time_) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const ImVec2 ts = ImGui::CalcTextSize(toast_message_.c_str());
        const ImVec2 pad(16.0f, 9.0f);
        const ImVec2 box_sz(ts.x + pad.x * 2.0f, ts.y + pad.y * 2.0f);
        const ImVec2 p0(vp->WorkPos.x + total_w - box_sz.x - 20.0f, vp->WorkPos.y + header_h + 14.0f);
        const ImVec2 p1(p0.x + box_sz.x, p0.y + box_sz.y);
        fg->AddRectFilled(p0, p1, to_imu32(tokens_.status_info_bg), 8.0f);
        fg->AddRect(p0, p1, to_imu32(tokens_.status_info_border), 8.0f, 0, 1.0f);
        fg->AddText(ImVec2(p0.x + pad.x, p0.y + pad.y), to_imu32(tokens_.status_info_fg), toast_message_.c_str());
    }

    ImGui::End();
}

void GuiApp::render_header_bar(float width) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.header_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 10.0f));
    ImGui::BeginChild("##HeaderBar", ImVec2(width, tokens_.header_height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const float cy = (tokens_.header_height - 20.0f) * 0.5f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();

    // Brand mark + Title + Version pill
    draw_brand_icon(dl, ImVec2(origin.x + 16.0f, origin.y + 11.0f), 32.0f);
    ImGui::SetCursorPos(ImVec2(58.0f, 14.0f));
    if (fonts_.title) ImGui::PushFont(fonts_.title);
    ImGui::TextUnformatted("HyperRoute");
    if (fonts_.title) ImGui::PopFont();

    ImGui::SameLine(0.0f, 8.0f);
    {
        const ImVec2 bp = ImGui::GetCursorScreenPos();
        const std::string ver = std::string("v") + KR_VERSION;
        draw_pill_badge(dl, ImVec2(bp.x, origin.y + 16.0f), ver.c_str(),
                        to_imu32(tokens_.accent_secondary_bg),
                        to_imu32(tokens_.accent_secondary_fg),
                        to_imu32(tokens_.accent_secondary, 0.35f),
                        fonts_.mono, 12.0f, 7.0f, 3.0f);
    }

    // Center Search Input + Mode Chips
    const float search_x = std::max(264.0f, tokens_.sidebar_width + 16.0f);
    const float right_tools_w = 278.0f;
    const float chips_w = 270.0f;
    const float search_w = std::clamp(width - search_x - chips_w - right_tools_w - 36.0f, 180.0f, 430.0f);

    ImGui::SetCursorPos(ImVec2(search_x, 11.0f));
    if (focus_search_next_frame_) {
        ImGui::SetKeyboardFocusHere();
        focus_search_next_frame_ = false;
    }
    ImGui::SetNextItemWidth(search_w);
    if (ImGui::InputTextWithHint("##GlobalSearch", "Search all 205 options, flags, or units... (Ctrl+K)", &search_query_))
        board_view_ = false;

    if (!search_query_.empty()) {
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::Button("Clear##Search", ImVec2(48.0f, 0.0f))) search_query_.clear();
    }

    // Basic | Advanced segmented toggle
    ImGui::SameLine(0.0f, 12.0f);
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        auto seg_btn = [&](const char* label, bool active) -> bool {
            ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_bg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(active ? tokens_.accent_subtle_fg : tokens_.text_secondary));
            ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(active ? tokens_.accent_primary : tokens_.border_default));
            const bool clicked = ImGui::Button(label, ImVec2(76.0f, 0.0f));
            ImGui::PopStyleColor(4);
            return clicked;
        };
        if (seg_btn("Basic", !show_advanced_)) {
            show_advanced_ = false;
            save_prefs_if_enabled();
        }
        ImGui::SameLine();
        if (seg_btn("Advanced", show_advanced_)) {
            show_advanced_ = true;
            save_prefs_if_enabled();
        }
        ImGui::PopStyleVar();
    }

    // Modified-only filter chip
    ImGui::SameLine(0.0f, 8.0f);
    {
        const std::size_t mod_n = state_.modified_count();
        char chip_lbl[64];
        std::snprintf(chip_lbl, sizeof(chip_lbl), "Modified (%zu)##ModChip", mod_n);
        const bool active = modified_only_;
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(active ? tokens_.accent_secondary_bg : tokens_.button_bg));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(active ? tokens_.accent_secondary_bg : tokens_.button_hover_bg));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(active ? tokens_.accent_secondary_fg : tokens_.text_secondary));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(active ? tokens_.accent_secondary : tokens_.border_default));
        if (ImGui::Button(chip_lbl)) modified_only_ = !modified_only_;
        ImGui::PopStyleColor(4);
    }

    // Right toolbar: Import CLI, Load Preset, Save Preset, Reset
    ImGui::SetCursorPos(ImVec2(std::max(ImGui::GetCursorPosX() + 10.0f, width - right_tools_w), 11.0f));
    if (ImGui::Button("Import CLI")) {
        import_cli_buf_ = gui_format_cli_command("hyperroute", gui_build_cli_args(state_), shell_style_);
        import_cli_errors_.clear();
        open_import_modal_ = true;
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Button("Load")) {
        std::string picked;
        if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Load HyperRoute GUI Preset",
                                 "Preset JSON (*.json)", {}, picked)) {
            std::string raw, err;
            GuiOptionState loaded;
            if (read_text_file(picked, raw, err) && gui_parse_preset_json(raw, loaded, err)) {
                state_ = std::move(loaded);
                gui_prefs_record_recent(prefs_.recent_presets, picked);
                save_prefs_if_enabled();
                toast_message_ = "Loaded preset from " + fs::path(picked).filename().string();
            } else {
                toast_message_ = "Preset error: " + err;
            }
            toast_until_time_ = ImGui::GetTime() + 4.0;
        }
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Button("Save")) {
        std::string picked;
        if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Save HyperRoute GUI Preset",
                                 "Preset JSON (*.json)", "hyperroute_preset.json", picked)) {
            std::string err;
            if (write_text_file(picked, gui_serialize_preset_json(state_), err)) {
                gui_prefs_record_recent(prefs_.recent_presets, picked);
                save_prefs_if_enabled();
                toast_message_ = "Saved preset to " + fs::path(picked).filename().string();
            } else {
                toast_message_ = "Save error: " + err;
            }
            toast_until_time_ = ImGui::GetTime() + 4.0;
        }
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Button("Reset")) {
        state_.reset_all();
        toast_message_ = "All 205 options reset to defaults.";
        toast_until_time_ = ImGui::GetTime() + 3.0;
    }

    (void)cy;
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GuiApp::render_sidebar(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.sidebar_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 12.0f));
    ImGui::BeginChild("##Sidebar", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 win_pos = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(win_pos.x + width - 1.0f, win_pos.y),
                ImVec2(win_pos.x + width - 1.0f, win_pos.y + height),
                to_imu32(tokens_.border_default), 1.0f);

    const float inner_w = width - 24.0f;
    const float footer_h = 98.0f;
    const float nav_h = std::max(120.0f, height - footer_h - 24.0f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##SidebarScroll", ImVec2(inner_w, nav_h), false);

    // Section 1: Workspace Categories
    if (fonts_.bold) ImGui::PushFont(fonts_.bold);
    ImGui::TextColored(to_imvec4(tokens_.text_muted), "WORKSPACE");
    if (fonts_.bold) ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 4.0f));

    if (ImGui::Selectable("Local board", board_view_, 0, ImVec2(inner_w - 2, 28))) {
        board_view_ = true;
        search_query_.clear();
    }
    if (board_view_) render_document();

    for (std::size_t idx = 0; idx < kGuiCategoryCount; ++idx) {
        const auto cat = static_cast<GuiCategory>(idx);
        const bool selected = !board_view_ && search_query_.empty() && active_category_ == cat;
        const std::size_t mod_cnt = state_.modified_count_in_category(cat);

        const ImVec2 row_pos = ImGui::GetCursorScreenPos();
        const float row_w = inner_w - 2.0f;
        const float row_h = 32.0f;
        char btn_id[48];
        std::snprintf(btn_id, sizeof(btn_id), "##CatRow_%zu", idx);
        if (ImGui::InvisibleButton(btn_id, ImVec2(row_w, row_h))) {
            active_category_ = cat;
            board_view_ = false;
            search_query_.clear();
        }
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        if (selected) {
            rdl->AddRectFilled(row_pos, ImVec2(row_pos.x + row_w, row_pos.y + row_h),
                               to_imu32(tokens_.accent_subtle_bg), 6.0f);
            rdl->AddRectFilled(ImVec2(row_pos.x, row_pos.y + 5.0f),
                               ImVec2(row_pos.x + 3.0f, row_pos.y + row_h - 5.0f),
                               to_imu32(tokens_.accent_primary), 2.0f);
        } else if (hovered) {
            rdl->AddRectFilled(row_pos, ImVec2(row_pos.x + row_w, row_pos.y + row_h),
                               to_imu32(tokens_.button_hover_bg, 0.65f), 6.0f);
        }

        const ImU32 icon_col = to_imu32(selected ? tokens_.accent_subtle_fg : tokens_.text_secondary);
        draw_category_icon(rdl, cat, ImVec2(row_pos.x + 17.0f, row_pos.y + row_h * 0.5f), 6.2f, icon_col);

        const char* label = gui_category_label(cat);
        ImFont* label_font = selected && fonts_.bold ? fonts_.bold : fonts_.regular;
        const ImU32 text_col = to_imu32(selected ? tokens_.accent_subtle_fg : tokens_.text_primary);
        const ImVec2 ts = label_font ? label_font->CalcTextSizeA(label_font->FontSize, FLT_MAX, 0.0f, label)
                                     : ImGui::CalcTextSize(label);
        if (label_font) {
            rdl->AddText(label_font, label_font->FontSize,
                         ImVec2(row_pos.x + 32.0f, row_pos.y + (row_h - ts.y) * 0.5f), text_col, label);
        } else {
            rdl->AddText(ImVec2(row_pos.x + 32.0f, row_pos.y + (row_h - ts.y) * 0.5f), text_col, label);
        }

        if (mod_cnt > 0) {
            char badge[32];
            std::snprintf(badge, sizeof(badge), "%zu", mod_cnt);
            const float bw = 20.0f + (mod_cnt >= 10 ? 6.0f : 0.0f);
            draw_pill_badge(rdl, ImVec2(row_pos.x + row_w - bw - 6.0f, row_pos.y + 6.0f), badge,
                            to_imu32(tokens_.accent_secondary_bg),
                            to_imu32(tokens_.accent_secondary_fg),
                            to_imu32(tokens_.accent_secondary, 0.45f),
                            fonts_.mono, 11.5f, 6.0f, 2.0f);
        }
    }

    ImGui::Dummy(ImVec2(0, 12.0f));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 10.0f));

    // Section 2: Quick Presets
    if (fonts_.bold) ImGui::PushFont(fonts_.bold);
    ImGui::TextColored(to_imvec4(tokens_.text_muted), "QUICK PRESETS");
    if (fonts_.bold) ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 4.0f));

    for (const auto& preset : gui_presets()) {
        const bool is_active = (state_.active_preset() == preset.id);
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(is_active ? tokens_.card_elevated_bg : tokens_.card_bg));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(tokens_.button_hover_bg));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(is_active ? tokens_.accent_secondary : tokens_.border_subtle));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(is_active ? tokens_.text_primary : tokens_.text_secondary));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        const std::string btn = preset.title + "##Preset_" + preset.id;
        if (ImGui::Button(btn.c_str(), ImVec2(inner_w - 2.0f, 28.0f))) {
            state_.apply_preset(preset.id);
            active_category_ = preset.landing_category;
            board_view_ = false;
            search_query_.clear();
            toast_message_ = "Applied preset: " + preset.title;
            toast_until_time_ = ImGui::GetTime() + 3.0;
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s", preset.subtitle.c_str());
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Footer: Theme Switcher + Router Binary
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 8.0f));

    // Theme mode segmented switch: Dark | Light | System
    {
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        ImGui::TextColored(to_imvec4(tokens_.text_muted), "APPEARANCE");
        if (fonts_.bold) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 3.0f));

        const float bw = inner_w / 3.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        auto theme_btn = [&](const char* lbl, GuiThemeMode m) {
            const bool active = (theme_mode_ == m);
            ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_bg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(active ? tokens_.accent_subtle_fg : tokens_.text_secondary));
            ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(active ? tokens_.accent_primary : tokens_.border_default));
            if (ImGui::Button(lbl, ImVec2(bw, 26.0f))) set_theme_mode(m);
            ImGui::PopStyleColor(4);
        };
        theme_btn("Dark", GuiThemeMode::Dark);
        ImGui::SameLine();
        theme_btn("Light", GuiThemeMode::Light);
        ImGui::SameLine();
        theme_btn("Auto", GuiThemeMode::System);
        ImGui::PopStyleVar();
    }

    ImGui::Dummy(ImVec2(0, 6.0f));
    {
        std::error_code ec;
        const bool bin_ok = !router_binary_.empty() && fs::is_regular_file(router_binary_, ec);
        const std::string bin_name = router_binary_.empty() ? "hyperroute" : fs::path(router_binary_).filename().string();
        ImGui::TextColored(to_imvec4(bin_ok ? tokens_.status_ok_fg : tokens_.status_warn_fg),
                           bin_ok ? "CLI: %s" : "CLI: %s (PATH)", bin_name.c_str());
        ImGui::SameLine(width - 78.0f);
        if (ImGui::SmallButton("Locate")) {
            std::string picked;
            if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Select hyperroute executable",
                                     "Executable (*.exe);;All Files (*.*)", router_binary_, picked)) {
                router_binary_ = picked;
                save_prefs_if_enabled();
            }
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GuiApp::document_action(const std::function<void()>& action, bool reset) {
    const auto revision = document_.revision();
    try {
        action();
        if (document_.revision() != revision) {
            pcb_.load(document_.snapshot(), reset);
            const auto* obj = pcb_.selected();
            part_value_ = obj ? pcb_.board().footprints.at(obj->index).value : "";
            property_name_.clear();
            property_value_.clear();
        }
        document_error_.clear();
    } catch (const std::exception& error) {
        if (document_.revision() != revision) pcb_ = {};
        document_error_ = error.what();
    }
}

void GuiApp::render_document() {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5, 5));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, 4));
    const bool loaded = !document_.path().empty();
    const bool staged = document_.preview() != nullptr;
    const auto input_path = [this] {
        return fs::path(std::u8string(board_path_input_.begin(), board_path_input_.end()));
    };
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##BoardFile", "Board path (.kicad_pcb)", &board_path_input_);
    if (ImGui::Button("Browse")) {
        std::string picked;
        if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Select a board", "Board (*.kicad_pcb)",
                                 board_path_input_, picked)) board_path_input_ = picked;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(staged || document_.dirty() || board_path_input_.empty());
    if (ImGui::Button("Open")) document_action([&] { document_.open(input_path()); }, true);
    ImGui::EndDisabled();
    if (!document_.path().empty()) {
        const auto path = document_.path().u8string();
        const auto file = document_.path().filename().u8string();
        ImGui::TextWrapped("%s", reinterpret_cast<const char*>(file.c_str()));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", reinterpret_cast<const char*>(path.c_str()));
        ImGui::Text("Rev %llu  |  %s", static_cast<unsigned long long>(document_.revision()),
                    document_.dirty() ? "Unsaved" : "Saved");
        ImGui::BeginDisabled(staged || !document_.can_undo());
        if (ImGui::Button("Undo")) document_action([&] { document_.undo(); });
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(staged || !document_.can_redo());
        if (ImGui::Button("Redo")) document_action([&] { document_.redo(); });
        ImGui::EndDisabled();
        ImGui::BeginDisabled(staged);
        if (ImGui::Button("Save board")) document_action([&] { document_.save(); });
        ImGui::SameLine();
        ImGui::BeginDisabled(!loaded || board_path_input_.empty());
        if (ImGui::Button("Save As")) document_action([&] { document_.save_as(input_path()); });
        ImGui::EndDisabled();
        if (ImGui::Button(document_.dirty() ? "Discard edits and reload" : "Reload")) {
            document_action([&] { document_.open(document_.path()); }, true);
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        if (pcb_.value_pending()) {
            ImGui::TextWrapped("Check the part value in the inspector.");
        } else if (staged) {
            ImGui::TextWrapped("Set board property %s to \"%s\".", property_name_.c_str(), property_value_.c_str());
            if (ImGui::Button("Accept")) document_action([&] { document_.accept(); });
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) document_action([&] { document_.cancel(); });
        } else {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##PropertyName", "Board property", &property_name_);
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##PropertyValue", "Value", &property_value_);
            ImGui::BeginDisabled(property_name_.empty());
            if (ImGui::Button("Preview")) document_action([&] {
                GuiCommand command;
                command.base_revision = document_.revision();
                command.edits.upsert_properties.push_back({property_name_, property_value_});
                document_.stage(command);
            });
            ImGui::EndDisabled();
        }
    }
    if (!document_error_.empty()) ImGui::TextWrapped("%s", document_error_.c_str());
    ImGui::Separator();
    ImGui::PopStyleVar(2);
}

void GuiApp::render_pcb(float width, float height) {
    constexpr auto fixed = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    const float panel = std::clamp(width * 0.26f, 200.0f, 286.0f);
    const float center = width - panel;
    const float upper = std::max(32.0f, std::floor(height * 0.24f));
    const float layers = std::floor(height * 0.46f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.card_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 8));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, 3));
    ImGui::BeginGroup();
    ImGui::BeginChild("##Board3D", ImVec2(center, upper), ImGuiChildFlags_Borders, fixed);
    ImGui::TextColored(to_imvec4(tokens_.text_muted), "3D  /  Reserved for the board view");
    ImGui::EndChild();
    render_canvas(center, height - upper);
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::BeginGroup();
    render_layers(panel, layers);
    render_inspector(panel, height - layers);
    ImGui::EndGroup();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void GuiApp::render_layers(float width, float height) {
    ImGui::BeginChild("##Layers", ImVec2(width, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 3));
    const auto& layers = pcb_.layers();
    const auto& io = ImGui::GetIO();
    const auto previous = pcb_.active();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !ImGui::IsAnyItemActive() && io.MouseWheel)
        pcb_.layer_wheel(io.MouseWheel);
    ImGui::TextColored(to_imvec4(tokens_.accent_subtle_fg), "ACTIVE LAYER");
    if (layers.empty()) ImGui::TextDisabled("No layers");
    else ImGui::Text("%s%s", layers[pcb_.active()].c_str(), pcb_.visible(pcb_.active()) ? "" : " (hidden)");
    ImGui::Separator();
    ImGui::BeginChild("##LayerRows", ImVec2(0, 0), 0, ImGuiWindowFlags_NoScrollWithMouse);
    for (std::size_t i = 0; i < layers.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        bool shown = pcb_.visible(i);
        if (ImGui::Checkbox("##Visible", &shown)) {
            pcb_.show(i, shown);
            if (pcb_.value_pending() && !pcb_.can_edit_value()) {
                pcb_.cancel_value(document_);
                document_error_ = "The part is hidden. The inspector canceled the preview.";
            }
        }
        ImGui::SameLine();
        if (ImGui::Selectable(layers[i].c_str(), i == pcb_.active(), 0, ImVec2(0, ImGui::GetFrameHeight())))
            pcb_.activate(i);
        if (previous != pcb_.active() && i == pcb_.active()) ImGui::SetScrollHereY();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void GuiApp::render_canvas(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.canvas_bg));
    ImGui::BeginChild("##Board2D", ImVec2(width, height), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("2D");
    ImGui::SameLine(0, 10);
    if (ImGui::Button("Fit")) pcb_.fit();
    ImGui::SameLine(0, 10);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Wheel to zoom  /  Middle drag to pan");
    ImGui::Dummy(ImVec2(0, 6));
    const auto origin = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    if (document_.path().empty()) ImGui::TextWrapped("Open a local board to inspect it.");
    else if (pcb_.draw_order().empty()) ImGui::TextWrapped("No visible board objects.");
    else if (size.x > 0 && size.y > 0) {
        pcb_.resize({size.x, size.y});
        const auto& io = ImGui::GetIO();
        const Vec2 pixel{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
        ImGui::InvisibleButton("##Canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
        if (ImGui::IsItemHovered() && io.MouseWheel && !ImGui::IsAnyItemActive())
            pcb_.zoom(pixel, io.MouseWheel);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
            pcb_.pan({io.MouseDelta.x, io.MouseDelta.y});
        if (ImGui::IsItemClicked() && !pcb_.value_pending()) {
            pcb_.pick(pixel);
            const auto* obj = pcb_.selected();
            if (obj && (obj->kind == GuiPcbKind::Part || obj->kind == GuiPcbKind::Pad))
                part_value_ = pcb_.board().footprints[obj->index].value;
        }

        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
        const auto point = [&](Vec2 p) {
            const auto xy = pcb_.camera().screen(p);
            return ImVec2(origin.x + static_cast<float>(xy.x), origin.y + static_cast<float>(xy.y));
        };
        const auto ring = [&](const std::vector<Vec2>& pts, ImU32 color, float thickness) {
            for (std::size_t i = 0; i < pts.size(); ++i)
                draw->AddLine(point(pts[i]), point(pts[(i + 1) % pts.size()]), color, thickness);
        };
        const auto capsule = [&](const Shape& s, ImU32 color) {
            const float radius = std::max(0.65f, static_cast<float>(s.r * pcb_.camera().scale));
            draw->AddCircleFilled(point(s.a), radius, color);
            if (s.kind == Shape::Kind::Capsule && norm(s.b - s.a) > 0) {
                draw->AddLine(point(s.a), point(s.b), color, radius * 2);
                draw->AddCircleFilled(point(s.b), radius, color);
            }
        };
        const auto* selected = pcb_.selected();
        for (auto id : pcb_.draw_order()) {
            const auto& obj = pcb_.object(id);
            const auto& s = obj.shape;
            const bool active = pcb_.visible(pcb_.active()) &&
                std::find(obj.layers.begin(), obj.layers.end(), pcb_.active()) != obj.layers.end();
            const bool chosen = selected && obj.kind == selected->kind && obj.index == selected->index &&
                                obj.pad == selected->pad;
            const auto color = to_imu32(chosen ? tokens_.accent_secondary_fg :
                                        active ? tokens_.accent_primary : tokens_.text_muted);
            if (obj.kind == GuiPcbKind::Zone) {
                ring(s.pts, color, chosen ? 3.0f : 1.5f);
                for (const auto& hole : s.holes) ring(hole.pts, color, chosen ? 3.0f : 1.5f);
            } else if (obj.kind == GuiPcbKind::Part) {
                const auto p = point(s.a);
                draw->AddCircle(p, 3, color, 0, 1.5f);
                if (chosen) draw->AddCircle(p, 6, color, 0, 2);
            } else if (s.kind == Shape::Kind::Polygon) {
                std::vector<ImVec2> points;
                for (auto p : s.pts) points.push_back(point(p));
                if (points.size() >= 3) draw->AddConcavePolyFilled(points.data(), static_cast<int>(points.size()), color);
            } else {
                capsule(s, color);
            }
            // Keep the center of a hole selectable, even when the drill is large.
            if (obj.kind == GuiPcbKind::Via) {
                const auto& via = pcb_.board().vias[obj.index];
                if (via.drill_um * pcb_.camera().scale >= 2)
                    capsule(Shape::circle(via.position_um, via.drill_um * 0.5), to_imu32(tokens_.canvas_bg));
            } else if (obj.kind == GuiPcbKind::Pad) {
                const auto& pad = pcb_.board().footprints[obj.index].pads[obj.pad];
                if (const auto hole = pad.hole_shape_world(); hole && hole->r * pcb_.camera().scale >= 1)
                    capsule(*hole, to_imu32(tokens_.canvas_bg));
            }
        }
        draw->PopClipRect();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void GuiApp::render_inspector(float width, float height) {
    ImGui::BeginChild("##Inspector", ImVec2(width, height), ImGuiChildFlags_Borders);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 5));
    ImGui::TextColored(to_imvec4(tokens_.text_muted), "INSPECTOR");
    ImGui::Separator();
    const auto& board = pcb_.board();
    const auto* obj = pcb_.selected();
    const auto net = [](const std::string& name) {
        ImGui::TextWrapped("Net  %s", name.empty() ? "(none)" : name.c_str());
    };
    if (!obj) {
        ImGui::TextWrapped("Select a part, track, via or zone in the 2D view.");
    } else if (obj->kind == GuiPcbKind::Part || obj->kind == GuiPcbKind::Pad) {
        const auto& fp = board.footprints[obj->index];
        ImGui::TextWrapped("%s  /  %s%s", fp.reference.c_str(), fp.layer.c_str(), fp.locked ? "  (locked)" : "");
        ImGui::TextWrapped("%s", fp.library_id.c_str());
        if (obj->kind == GuiPcbKind::Pad) {
            const auto& pad = fp.pads[obj->pad];
            ImGui::TextWrapped("Pad  %s", pad.pad_number.c_str());
            net(pad.net_name);
        }
        ImGui::TextWrapped("Value  %s", fp.value.c_str());
        if (!fp.mpn.empty()) ImGui::TextWrapped("MPN  %s", fp.mpn.c_str());
        if (fp.dnp) ImGui::TextUnformatted("Do not populate");
        if (pcb_.value_pending()) {
            ImGui::TextWrapped("New value  %s", part_value_.c_str());
            if (ImGui::Button("Accept")) document_action([&] { pcb_.accept_value(document_); });
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) document_action([&] { pcb_.cancel_value(document_); });
        } else if (!document_.preview() && pcb_.can_edit_value()) {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##NewPartValue", &part_value_);
            ImGui::BeginDisabled(part_value_ == fp.value);
            if (ImGui::Button("Preview value")) document_action([&] { pcb_.stage_value(document_, part_value_); });
            ImGui::EndDisabled();
        }
    } else if (obj->kind == GuiPcbKind::Zone) {
        const auto& zone = board.zones[obj->index];
        ImGui::TextWrapped("%s  %s", zone.is_keepout ? "Keepout" : "Zone", zone.name.c_str());
        net(zone.net_name);
        const auto& node = board.root.items[zone.top_level_index];
        if (const auto* keepout = node.find("keepout")) {
            for (const auto& rule : keepout->items) {
                if (rule.is_list && rule.size() >= 2)
                    ImGui::TextWrapped("%s  %s", rule.head().c_str(), rule.items[1].atom.c_str());
            }
        } else {
            ImGui::Text("Priority  %d", zone.priority);
            ImGui::Text("Clearance  %.3f mm", zone.clearance_um / 1000);
            ImGui::Text("Min. width  %.3f mm", zone.min_thickness_um / 1000);
        }
    } else if (obj->kind == GuiPcbKind::Via) {
        const auto& via = board.vias[obj->index];
        ImGui::TextWrapped("Via  %s - %s", via.start_layer.c_str(), via.end_layer.c_str());
        net(via.net_name);
        ImGui::Text("Diameter  %.3f mm", via.size_um / 1000);
        ImGui::Text("Drill  %.3f mm", via.drill_um / 1000);
    } else {
        const bool arc = obj->kind == GuiPcbKind::Arc;
        const KiCadSegment& track = arc ? static_cast<const KiCadSegment&>(board.arcs[obj->index])
                                        : board.segments[obj->index];
        ImGui::TextWrapped("%s  %s", arc ? "Arc" : "Track", track.layer.c_str());
        net(track.net_name);
        ImGui::Text("Width  %.3f mm", track.width_um / 1000);
        const double length = arc ? board.arcs[obj->index].length_um() : track.length_um();
        ImGui::Text("Length  %.3f mm", length / 1000);
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void GuiApp::render_workspace(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.canvas_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 14.0f));
    ImGui::BeginChild("##Workspace", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding);
    const float card_w = ImGui::GetContentRegionAvail().x - 6.0f;
    schematic_.render(tokens_);
    const auto& catalog = gui_option_catalog();
    const bool searching = !search_query_.empty();
    const auto matches = gui_filter_options(state_, search_query_, !searching, active_category_,
                                            show_advanced_, modified_only_);
    const auto issues = gui_validate_state(state_);

    // Build quick map of validation errors per option ID for inline highlighting.
    std::map<std::string, std::string> option_errors;
    for (const auto& iss : issues) {
        if (iss.severity == GuiIssueSeverity::Error && !iss.option_id.empty()) {
            option_errors.emplace(iss.option_id, iss.message);
        }
    }

    // Category / Search Header
    if (fonts_.title) ImGui::PushFont(fonts_.title);
    if (searching) {
        ImGui::Text("Search Results (%zu matches)", matches.size());
    } else if (modified_only_) {
        ImGui::Text("%s - Modified Options (%zu)", gui_category_label(active_category_), matches.size());
    } else {
        ImGui::TextUnformatted(gui_category_label(active_category_));
    }
    if (fonts_.title) ImGui::PopFont();

    ImGui::TextColored(to_imvec4(tokens_.text_secondary), "%s",
                       searching ? "Instant fuzzy search across all 205 CLI options, flags, groups, and units."
                                 : gui_category_description(active_category_));
    ImGui::Dummy(ImVec2(0, 6.0f));

    // Inline Validation Banner
    if (!issues.empty()) {
        std::size_t err_cnt = 0;
        std::size_t warn_cnt = 0;
        for (const auto& iss : issues) {
            if (iss.severity == GuiIssueSeverity::Error) ++err_cnt;
            else ++warn_cnt;
        }
        const bool has_err = (err_cnt > 0);
        const GuiColor& bg = has_err ? tokens_.status_error_bg : tokens_.status_warn_bg;
        const GuiColor& fg = has_err ? tokens_.status_error_fg : tokens_.status_warn_fg;
        const GuiColor& br = has_err ? tokens_.status_error_border : tokens_.status_warn_border;

        ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(bg));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(br));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 10.0f));
        const float banner_h = 34.0f + static_cast<float>(std::min<std::size_t>(issues.size(), 4)) * 22.0f;
        ImGui::BeginChild("##ValidationBanner", ImVec2(card_w, banner_h), true, ImGuiWindowFlags_NoScrollbar);
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        ImGui::TextColored(to_imvec4(fg), has_err ? "Validation Checks: %zu error(s), %zu hint(s)"
                                                  : "Setup Checklist: %zu hint(s)",
                           has_err ? err_cnt : warn_cnt, warn_cnt);
        if (fonts_.bold) ImGui::PopFont();
        const std::size_t show_n = std::min<std::size_t>(issues.size(), 4);
        for (std::size_t k = 0; k < show_n; ++k) {
            const auto& iss = issues[k];
            const GuiColor& line_col = (iss.severity == GuiIssueSeverity::Error) ? tokens_.status_error_fg : tokens_.status_warn_fg;
            ImGui::TextColored(to_imvec4(line_col), "  - %s", iss.message.c_str());
            if (!iss.option_id.empty()) {
                ImGui::SameLine(0.0f, 10.0f);
                char jmp[48];
                std::snprintf(jmp, sizeof(jmp), "Jump##ValJump_%zu", k);
                if (ImGui::SmallButton(jmp)) {
                    if (const auto* target = gui_find_option(iss.option_id)) {
                        active_category_ = target->category;
                        if (target->advanced) show_advanced_ = true;
                        search_query_.clear();
                        highlight_option_id_ = target->id;
                    }
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::Dummy(ImVec2(0, 8.0f));
    }

    if (matches.empty()) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.card_bg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 20.0f));
        ImGui::BeginChild("##EmptyCard", ImVec2(card_w, 92.0f), true, ImGuiWindowFlags_NoScrollbar);
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        ImGui::TextUnformatted("No matching options in this view.");
        if (fonts_.bold) ImGui::PopFont();
        ImGui::TextColored(to_imvec4(tokens_.text_secondary),
                           modified_only_ ? "No options are modified from defaults yet. Clear the Modified filter to browse."
                                          : "Try clearing the search query or switching to Advanced mode.");
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    } else if (searching) {
        // Search mode: render one ranked card ordered by match relevance
        ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.card_bg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 12.0f));
        ImGui::BeginChild("##SearchResultsCard", ImVec2(card_w, 0.0f),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        for (std::size_t mi = 0; mi < matches.size(); ++mi) {
            const auto& spec = catalog[matches[mi].option_index];
            const auto eit = option_errors.find(spec.id);
            render_option_row(spec, eit != option_errors.end(), eit != option_errors.end() ? eit->second : "");
            if (mi + 1 < matches.size()) {
                ImGui::Dummy(ImVec2(0, 2.0f));
                ImGui::Separator();
                ImGui::Dummy(ImVec2(0, 4.0f));
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    } else {
        // Grouped card layout matching BoardRepo's crisp elevated surface hierarchy
        std::vector<std::string> group_order;
        std::map<std::string, std::vector<std::size_t>> grouped;
        for (const auto& m : matches) {
            const std::string& g = catalog[m.option_index].group;
            if (grouped.find(g) == grouped.end()) group_order.push_back(g);
            grouped[g].push_back(m.option_index);
        }

        for (const auto& gname : group_order) {
            const auto& idxs = grouped[gname];
            ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.card_bg));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
            const std::string cid = "##Card_" + gname;
            ImGui::BeginChild(cid.c_str(), ImVec2(card_w, 0.0f),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);

            if (fonts_.bold) ImGui::PushFont(fonts_.bold);
            ImGui::TextColored(to_imvec4(tokens_.text_primary), "%s", gname.c_str());
            if (fonts_.bold) ImGui::PopFont();
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextColored(to_imvec4(tokens_.text_muted), "(%zu)", idxs.size());
            ImGui::Dummy(ImVec2(0, 3.0f));
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0, 6.0f));

            for (std::size_t k = 0; k < idxs.size(); ++k) {
                const auto& spec = catalog[idxs[k]];
                const auto eit = option_errors.find(spec.id);
                render_option_row(spec, eit != option_errors.end(), eit != option_errors.end() ? eit->second : "");
                if (k + 1 < idxs.size()) {
                    ImGui::Dummy(ImVec2(0, 2.0f));
                    ImGui::Separator();
                    ImGui::Dummy(ImVec2(0, 4.0f));
                }
            }

            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::Dummy(ImVec2(0, 12.0f));
        }
    }

    ImGui::Dummy(ImVec2(0, 10.0f));
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GuiApp::render_option_row(const GuiOptionSpec& spec, bool has_error, const std::string& error_text) {
    ImGui::PushID(spec.id.c_str());
    const bool modified = state_.is_modified(spec.id);
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float left_w = std::max(240.0f, avail_w * 0.56f);
    const float right_x = left_w + 16.0f;
    const float right_w = std::max(180.0f, avail_w - right_x);

    const float row_start_y = ImGui::GetCursorPosY();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Left column: Label, CLI flag pill, unit pill, modified indicator, summary text
    ImGui::BeginGroup();
    if (modified) {
        const ImVec2 dot = ImGui::GetCursorScreenPos();
        dl->AddCircleFilled(ImVec2(dot.x + 4.0f, dot.y + 9.0f), 3.8f, to_imu32(tokens_.accent_secondary));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 13.0f);
    }
    if (fonts_.bold) ImGui::PushFont(fonts_.bold);
    ImGui::TextColored(to_imvec4(has_error ? tokens_.status_error_fg : tokens_.text_primary), "%s", spec.label.c_str());
    if (fonts_.bold) ImGui::PopFont();

    ImGui::SameLine(0.0f, 8.0f);
    {
        const ImVec2 fp = ImGui::GetCursorScreenPos();
        const std::string flag_txt = spec.alias_flag.empty() ? spec.flag : (spec.flag + " / " + spec.alias_flag);
        draw_pill_badge(dl, ImVec2(fp.x, fp.y - 1.0f), flag_txt.c_str(),
                        to_imu32(tokens_.code_bg),
                        to_imu32(tokens_.text_code),
                        to_imu32(tokens_.border_subtle),
                        fonts_.mono, 12.0f, 6.0f, 2.0f);
        const ImVec2 ts = fonts_.mono ? fonts_.mono->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, flag_txt.c_str())
                                      : ImGui::CalcTextSize(flag_txt.c_str());
        ImGui::Dummy(ImVec2(ts.x + 12.0f, ts.y + 4.0f));
    }

    if (!spec.unit.empty()) {
        ImGui::SameLine(0.0f, 6.0f);
        const ImVec2 up = ImGui::GetCursorScreenPos();
        draw_pill_badge(dl, ImVec2(up.x, up.y - 1.0f), spec.unit.c_str(),
                        to_imu32(tokens_.button_bg),
                        to_imu32(tokens_.text_secondary),
                        0, fonts_.mono, 11.5f, 5.0f, 2.0f);
        const ImVec2 ts = fonts_.mono ? fonts_.mono->CalcTextSizeA(11.5f, FLT_MAX, 0.0f, spec.unit.c_str())
                                      : ImGui::CalcTextSize(spec.unit.c_str());
        ImGui::Dummy(ImVec2(ts.x + 10.0f, ts.y + 4.0f));
    }

    if (spec.advanced) {
        ImGui::SameLine(0.0f, 6.0f);
        const ImVec2 ap = ImGui::GetCursorScreenPos();
        draw_pill_badge(dl, ImVec2(ap.x, ap.y - 1.0f), "ADV",
                        to_imu32(tokens_.status_info_bg),
                        to_imu32(tokens_.status_info_fg),
                        0, fonts_.mono, 10.5f, 5.0f, 2.0f);
        ImGui::Dummy(ImVec2(32.0f, 16.0f));
    }

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + left_w - 8.0f);
    ImGui::TextColored(to_imvec4(tokens_.text_secondary), "%s", spec.summary.c_str());
    if (has_error && !error_text.empty()) {
        ImGui::TextColored(to_imvec4(tokens_.status_error_fg), "%s", error_text.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !spec.help.empty()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(440.0f);
        ImGui::TextUnformatted(spec.help.c_str());
        if (spec.has_min || spec.has_max) {
            ImGui::TextColored(to_imvec4(tokens_.text_muted), "Allowed range: %s%.6g .. %.6g %s",
                               spec.min_exclusive ? "> " : "", spec.min_val, spec.max_val, spec.unit.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    const float left_end_y = ImGui::GetCursorPosY();

    // Right column: Interactive typed control + Reset ghost button
    ImGui::SetCursorPos(ImVec2(right_x, row_start_y + 2.0f));
    ImGui::BeginGroup();

    const float reset_w = modified ? 58.0f : 0.0f;
    const float ctrl_w = std::max(110.0f, right_w - reset_w - (modified ? 6.0f : 0.0f));
    auto& val = state_.mutable_value(spec.id);

    switch (spec.type) {
        case GuiOptionType::BoolFlag: {
            bool b = val.bool_val;
            if (draw_toggle_switch("##Toggle", &b)) {
                state_.set_bool(spec.id, b);
            }
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(to_imvec4(b ? tokens_.text_primary : tokens_.text_muted),
                               b ? "Enabled" : "Off");
            break;
        }
        case GuiOptionType::TriStateFlag: {
            const float bw = std::min(68.0f, ctrl_w / 3.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
            auto tri_btn = [&](const char* lbl, GuiTriState target) {
                const bool act = (val.tri_val == target);
                ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(act ? tokens_.accent_subtle_bg : tokens_.button_bg));
                ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(act ? tokens_.accent_subtle_fg : tokens_.text_secondary));
                ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(act ? tokens_.accent_primary : tokens_.border_default));
                if (ImGui::Button(lbl, ImVec2(bw, 0.0f))) state_.set_tri(spec.id, target);
                ImGui::PopStyleColor(3);
            };
            tri_btn("Auto", GuiTriState::Auto);
            ImGui::SameLine();
            tri_btn("On", GuiTriState::On);
            ImGui::SameLine();
            tri_btn("Off", GuiTriState::Off);
            ImGui::PopStyleVar();
            break;
        }
        case GuiOptionType::EnumChoice: {
            ImGui::SetNextItemWidth(ctrl_w);
            const char* preview = val.str_val.empty() ? "(default / off)" : val.str_val.c_str();
            if (ImGui::BeginCombo("##Enum", preview)) {
                for (const auto& ch : spec.choices) {
                    const bool sel = (val.str_val == ch);
                    const char* lbl = ch.empty() ? "(default / off)" : ch.c_str();
                    if (ImGui::Selectable(lbl, sel)) state_.set_string(spec.id, ch);
                    if (sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            break;
        }
        case GuiOptionType::Int: {
            ImGui::SetNextItemWidth(ctrl_w);
            std::int64_t iv = val.int_val;
            const std::int64_t step = 1;
            const std::int64_t fast_step = 10;
            if (ImGui::InputScalar("##Int", ImGuiDataType_S64, &iv, &step, &fast_step)) {
                state_.set_int(spec.id, iv);
            }
            break;
        }
        case GuiOptionType::Double: {
            ImGui::SetNextItemWidth(ctrl_w);
            double dv = val.double_val;
            const double step = (spec.unit == "mm") ? 0.5 : (spec.unit == "um" ? 10.0 : 1.0);
            const double fast_step = step * 10.0;
            if (ImGui::InputDouble("##Dbl", &dv, step, fast_step, "%.6g")) {
                state_.set_double(spec.id, dv);
            }
            break;
        }
        case GuiOptionType::FilePath:
        case GuiOptionType::DirPath: {
            const float browse_w = 74.0f;
            ImGui::SetNextItemWidth(std::max(80.0f, ctrl_w - browse_w - 6.0f));
            std::string s = val.str_val;
            if (ImGui::InputTextWithHint("##Path", spec.placeholder.c_str(), &s)) {
                state_.set_string(spec.id, s);
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("Browse", ImVec2(browse_w, 0.0f))) {
                std::string picked;
                const GuiDialogMode dmode =
                    (spec.type == GuiOptionType::DirPath) ? GuiDialogMode::PickFolder
                    : (spec.is_output_path ? GuiDialogMode::SaveFile : GuiDialogMode::OpenFile);
                if (gui_pick_path_dialog(dmode, spec.label, spec.file_filter, val.str_val, picked)) {
                    state_.set_string(spec.id, picked);
                }
            }
            break;
        }
        case GuiOptionType::String: {
            ImGui::SetNextItemWidth(ctrl_w);
            std::string s = val.str_val;
            if (ImGui::InputTextWithHint("##Str", spec.placeholder.c_str(), &s)) {
                state_.set_string(spec.id, s);
            }
            break;
        }
        case GuiOptionType::RepeatableList: {
            std::string& draft = list_draft_inputs_[spec.id];
            const float add_w = 54.0f;
            ImGui::SetNextItemWidth(std::max(80.0f, ctrl_w - add_w - 6.0f));
            const bool enter = ImGui::InputTextWithHint("##AddItem", spec.placeholder.c_str(), &draft,
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine(0.0f, 6.0f);
            if ((ImGui::Button("Add", ImVec2(add_w, 0.0f)) || enter) && !draft.empty()) {
                state_.add_list_item(spec.id, draft);
                draft.clear();
            }
            for (std::size_t li = 0; li < val.list_val.size(); ++li) {
                ImGui::PushID(static_cast<int>(li));
                if (fonts_.mono) ImGui::PushFont(fonts_.mono);
                ImGui::TextColored(to_imvec4(tokens_.text_code), "%s", val.list_val[li].c_str());
                if (fonts_.mono) ImGui::PopFont();
                ImGui::SameLine(0.0f, 8.0f);
                if (ImGui::SmallButton("x")) {
                    state_.remove_list_item(spec.id, li);
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            break;
        }
    }

    if (modified) {
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(tokens_.border_subtle));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_muted));
        if (ImGui::Button("Reset", ImVec2(54.0f, 0.0f))) {
            state_.reset_option(spec.id);
        }
        ImGui::PopStyleColor(3);
    }
    ImGui::EndGroup();

    const float right_end_y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(std::max(left_end_y, right_end_y));
    ImGui::PopID();
}

void GuiApp::render_execution_dock(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.dock_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 10.0f));
    ImGui::BeginChild("##ExecDock", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float dock_inner_w = ImGui::GetContentRegionAvail().x;

    const GuiRunSnapshot snap = runner_.snapshot();
    const auto cli_args = gui_build_cli_args(state_);
    const std::string bin_display = router_binary_.empty() ? "hyperroute" : fs::path(router_binary_).filename().string();
    const std::string cmd_str = gui_format_cli_command(bin_display, cli_args, shell_style_);
    const auto issues = gui_validate_state(state_);
    const bool has_errors = gui_has_validation_errors(issues);

    // Top Action Bar inside Execution Dock
    ImDrawList* dl = ImGui::GetWindowDrawList();
    {
        const char* status_text = "READY";
        GuiColor bg = tokens_.status_info_bg;
        GuiColor fg = tokens_.status_info_fg;
        GuiColor br = tokens_.status_info_border;
        char buf[64];
        if (snap.status == GuiRunStatus::Running) {
            std::snprintf(buf, sizeof(buf), "RUNNING  %.1fs", snap.elapsed_s);
            status_text = buf;
            bg = tokens_.accent_secondary_bg;
            fg = tokens_.accent_secondary_fg;
            br = tokens_.accent_secondary;
        } else if (snap.status == GuiRunStatus::Finished) {
            if (snap.exit_code == 0) {
                std::snprintf(buf, sizeof(buf), "CLEAN (EXIT 0)  %.2fs", snap.elapsed_s);
                bg = tokens_.status_ok_bg;
                fg = tokens_.status_ok_fg;
                br = tokens_.status_ok_border;
            } else if (snap.exit_code == 2) {
                std::snprintf(buf, sizeof(buf), "PARTIAL (EXIT 2)  %.2fs", snap.elapsed_s);
                bg = tokens_.status_warn_bg;
                fg = tokens_.status_warn_fg;
                br = tokens_.status_warn_border;
            } else {
                std::snprintf(buf, sizeof(buf), "FAILED (EXIT %d)  %.2fs", snap.exit_code, snap.elapsed_s);
                bg = tokens_.status_error_bg;
                fg = tokens_.status_error_fg;
                br = tokens_.status_error_border;
            }
            status_text = buf;
        } else if (snap.status == GuiRunStatus::Cancelled) {
            std::snprintf(buf, sizeof(buf), "STOPPED  %.1fs", snap.elapsed_s);
            status_text = buf;
            bg = tokens_.status_warn_bg;
            fg = tokens_.status_warn_fg;
            br = tokens_.status_warn_border;
        } else if (snap.status == GuiRunStatus::SpawnFailed) {
            status_text = "LAUNCH ERROR";
            bg = tokens_.status_error_bg;
            fg = tokens_.status_error_fg;
            br = tokens_.status_error_border;
        }

        const ImVec2 sp = ImGui::GetCursorScreenPos();
        draw_pill_badge(dl, ImVec2(sp.x, sp.y + 3.0f), status_text,
                        to_imu32(bg), to_imu32(fg), to_imu32(br),
                        fonts_.mono, 12.0f, 9.0f, 4.0f);
        const ImVec2 ts = fonts_.mono ? fonts_.mono->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, status_text)
                                      : ImGui::CalcTextSize(status_text);
        ImGui::Dummy(ImVec2(ts.x + 22.0f, 26.0f));
    }

    ImGui::SameLine(0.0f, 10.0f);
    ImGui::SetNextItemWidth(104.0f);
    const char* shell_names[] = {"POSIX", "PowerShell", "cmd"};
    int shell_idx = static_cast<int>(shell_style_);
    if (ImGui::Combo("##ShellStyle", &shell_idx, shell_names, 3)) {
        shell_style_ = static_cast<GuiShellStyle>(shell_idx);
    }

    ImGui::SameLine(0.0f, 8.0f);
    if (ImGui::Button("Copy CLI")) {
        ImGui::SetClipboardText(cmd_str.c_str());
        toast_message_ = "Command copied to clipboard.";
        toast_until_time_ = ImGui::GetTime() + 2.5;
    }

    // Quick open HTML report button (when report_html exists)
    std::error_code ec;
    const std::string& html_out = state_.value("report_html").str_val;
    const bool html_ready = !html_out.empty() && fs::is_regular_file(html_out, ec);
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::BeginDisabled(!html_ready);
    if (ImGui::Button("Open HTML")) {
        gui_open_external_target(html_out);
    }
    ImGui::EndDisabled();

    // Quick Live 3D Viewer button (opens detected loopback URL or launches --live-board on --pcb-in)
    const std::string& pcb_in = state_.value("pcb_in").str_val;
    const bool can_open_live = !snap.live_viewer_url.empty() || (!pcb_in.empty() && !runner_.is_running());
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::BeginDisabled(!can_open_live);
    if (ImGui::Button(snap.live_viewer_url.empty() ? "Live 3D" : "Open Live UI")) {
        if (!snap.live_viewer_url.empty()) {
            gui_open_external_target(snap.live_viewer_url);
        } else if (!pcb_in.empty()) {
            const std::string bin = router_binary_.empty() ? gui_find_hyperroute_binary() : router_binary_;
            runner_.start(bin, {"--live-board", pcb_in});
        }
    }
    ImGui::EndDisabled();

    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Button("Clear Log")) runner_.clear_log();

    // Right-aligned primary Run / Stop CTA button
    const float cta_w = 154.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 12.0f, dock_inner_w - cta_w + 18.0f));
    if (snap.status == GuiRunStatus::Running) {
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(tokens_.status_error_fg));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(tokens_.status_error_border));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_on_accent));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(tokens_.status_error_border));
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        if (ImGui::Button("Stop HyperRoute", ImVec2(cta_w, 28.0f))) runner_.stop();
        if (fonts_.bold) ImGui::PopFont();
        ImGui::PopStyleColor(4);
    } else {
        ImGui::BeginDisabled(has_errors);
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(tokens_.accent_primary));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(tokens_.accent_primary_hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, to_imvec4(tokens_.accent_primary_active));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_on_accent));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(tokens_.accent_primary));
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        if (ImGui::Button("Run HyperRoute", ImVec2(cta_w, 28.0f))) trigger_run();
        if (fonts_.bold) ImGui::PopFont();
        ImGui::PopStyleColor(5);
        ImGui::EndDisabled();
        if (has_errors && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Resolve validation errors in the banner above before running.");
        }
    }

    ImGui::Dummy(ImVec2(0, 4.0f));

    // Monospace live command preview strip
    ImGui::PushStyleColor(ImGuiCol_FrameBg, to_imvec4(tokens_.code_bg));
    ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_code));
    if (fonts_.mono) ImGui::PushFont(fonts_.mono);
    std::string readonly_cmd = cmd_str;
    ImGui::SetNextItemWidth(dock_inner_w);
    ImGui::InputText("##LiveCmdPreview", &readonly_cmd, ImGuiInputTextFlags_ReadOnly);
    if (fonts_.mono) ImGui::PopFont();
    ImGui::PopStyleColor(2);

    ImGui::Dummy(ImVec2(0, 4.0f));

    // Live streaming console log box
    const float log_h = std::max(54.0f, ImGui::GetContentRegionAvail().y);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.code_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGui::BeginChild("##ConsoleLog", ImVec2(dock_inner_w, log_h),
                      ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding);
    if (fonts_.mono) ImGui::PushFont(fonts_.mono);
    ImGui::PushTextWrapPos(0.0f);
    if (snap.lines.empty()) {
        ImGui::TextColored(to_imvec4(tokens_.text_muted),
                           "Ready. Configure options above or pick a Quick Preset, then click Run HyperRoute.");
    } else {
        for (const auto& line : snap.lines) {
            ImVec4 line_col = to_imvec4(tokens_.text_primary);
            if (line.find("error:") != std::string::npos || line.find("FAIL") != std::string::npos) {
                line_col = to_imvec4(tokens_.status_error_fg);
            } else if (line.find("warning:") != std::string::npos) {
                line_col = to_imvec4(tokens_.status_warn_fg);
            } else if (line.find("clean") != std::string::npos || line.find("ok ") == 0 ||
                       line.find("0 violations") != std::string::npos) {
                line_col = to_imvec4(tokens_.status_ok_fg);
            }
            ImGui::TextColored(line_col, "%s", line.c_str());
        }
        if (auto_scroll_log_ && snap.lines.size() != last_log_count_) {
            ImGui::SetScrollHereY(1.0f);
            last_log_count_ = snap.lines.size();
        }
    }
    ImGui::PopTextWrapPos();
    if (fonts_.mono) ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GuiApp::render_import_cli_modal() {
    if (open_import_modal_) {
        ImGui::OpenPopup("Import CLI Command");
        open_import_modal_ = false;
    }
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(660.0f, 290.0f), ImGuiCond_Appearing);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 16.0f));
    if (ImGui::BeginPopupModal("Import CLI Command", nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextColored(to_imvec4(tokens_.text_secondary),
                           "Paste any hyperroute command line to populate all matching GUI controls:");
        ImGui::Dummy(ImVec2(0, 6.0f));
        if (fonts_.mono) ImGui::PushFont(fonts_.mono);
        ImGui::InputTextMultiline("##ImportCliText", &import_cli_buf_, ImVec2(-1.0f, 130.0f));
        if (fonts_.mono) ImGui::PopFont();

        for (const auto& e : import_cli_errors_) {
            ImGui::TextColored(to_imvec4(tokens_.status_error_fg), "  - %s", e.c_str());
        }

        ImGui::Dummy(ImVec2(0, 8.0f));
        if (ImGui::Button("Apply to GUI", ImVec2(130.0f, 0.0f))) {
            std::vector<std::string> tokens;
            std::string split_err;
            import_cli_errors_.clear();
            if (!gui_split_command_line(import_cli_buf_, tokens, split_err)) {
                import_cli_errors_.push_back(split_err);
            } else {
                GuiOptionState parsed;
                if (gui_parse_cli_args(tokens, parsed, import_cli_errors_)) {
                    state_ = std::move(parsed);
                    toast_message_ = "Imported CLI command into GUI controls.";
                    toast_until_time_ = ImGui::GetTime() + 3.0;
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

}  // namespace kr
