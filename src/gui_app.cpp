// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_view_only.hpp"
#include "gui_viewport.hpp"
#include "gui_app.hpp"
#include "gui_visual_lasso.hpp"
#include "gui_ai_worker.hpp"
#ifdef KR_HAS_CONCURRENT_LAN
#include "kr/gui_constraint_matrix.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

#include "gui_dialogs.hpp"
#include "kr/easyeda_project_converter.hpp"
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

ImVec2 measure_pill_badge(const char* text, ImFont* font, float font_size, float pad_x, float pad_y) {
    const ImVec2 ts = font ? font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text) : ImGui::CalcTextSize(text);
    return ImVec2(std::ceil(ts.x + pad_x * 2.0f), std::ceil(ts.y + pad_y * 2.0f));
}

ImVec2 draw_pill_badge(ImDrawList* dl,
                       ImVec2 pos,
                       const char* text,
                       ImU32 bg,
                       ImU32 fg,
                       ImU32 border,
                       ImFont* font,
                       float font_size,
                       float pad_x = 8.0f,
                       float pad_y = 3.0f) {
    const ImVec2 sz = measure_pill_badge(text, font, font_size, pad_x, pad_y);
    const ImVec2 pmax(pos.x + sz.x, pos.y + sz.y);
    const float rad = sz.y * 0.5f;
    dl->AddRectFilled(pos, pmax, bg, rad);
    if ((border >> 24) != 0) dl->AddRect(pos, pmax, border, rad, 0, 1.0f);
    if (font) dl->AddText(font, font_size, ImVec2(pos.x + pad_x, pos.y + pad_y), fg, text);
    else dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), fg, text);
    return sz;
}

float calc_button_width(const char* label, float min_w = 0.0f) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    return std::max(min_w, std::ceil(ts.x + st.FramePadding.x * 2.0f + 4.0f));
}

float calc_combo_width(const char* const* items, int count, float min_w = 0.0f) {
    const ImGuiStyle& st = ImGui::GetStyle();
    float max_text_w = 0.0f;
    for (int i = 0; i < count; ++i) {
        max_text_w = std::max(max_text_w, ImGui::CalcTextSize(items[i]).x);
    }
    const float arrow_w = ImGui::GetFrameHeight();
    return std::max(min_w, std::ceil(max_text_w + st.FramePadding.x * 2.0f + arrow_w + 6.0f));
}

bool read_text_file(const std::string& path, std::string& out, std::string& error) {
    std::ifstream in(gui_path(path), std::ios::binary);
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
    std::ofstream out(gui_path(path), std::ios::binary | std::ios::trunc);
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

GuiApp::GuiApp() : local_ai_([] {
    GuiLocalAiHost host;
    // Only a click on a signed catalog entry can start a transfer.
    host.network_enabled = true;
    return host;
}()) {
    local_ai_.bind_review(ghost_);
    schematic_.review_sheet = [this](std::string bytes) { ghost_.request(GhostDomain::Schematic, std::move(bytes)); };
    schematic_.review = &ghost_;
    schematic_.set_matrix(&matrix_);
    runner_.reserve = gui_ai::reserve_foreground;
    system_theme_ = gui_detect_system_theme();
    active_theme_id_ = gui_resolve_theme(theme_mode_, system_theme_);
    tokens_ = gui_theme_tokens(active_theme_id_);
    schematic_.lasso = &local_ai_.lasso();
}

void GuiApp::initialize(const GuiFonts& fonts,
                        const std::string& prefs_path_override,
                        bool persist_prefs) {
    fonts_ = fonts;
    persist_prefs_ = persist_prefs;
    prefs_path_ = prefs_path_override.empty() ? gui_default_prefs_path() : prefs_path_override;
#ifdef KR_AI_WORKER_PATH
    local_ai_.initialize_async(gui_path(prefs_path_), gui_path(KR_AI_WORKER_PATH));
#else
    local_ai_.initialize_async(gui_path(prefs_path_));
#endif
    system_theme_ = gui_detect_system_theme();

    if (!persist_prefs_) suppress_setup();
    if (persist_prefs_) {
        std::string err;
        if (load_gui_user_prefs(prefs_path_, prefs_, err)) {
            if (!prefs_.onboarding.empty() && !onboarding_wizard_.load_state_json(prefs_.onboarding, err)) {
                toast_message_ = err;
                onboarding_wizard_.reopen_from_help();
            }
            theme_mode_ = prefs_.theme_mode;
            show_advanced_ = prefs_.show_advanced;
            ui_zoom_ = gui_clamp_zoom(prefs_.ui_zoom);
        }
    }
    router_binary_ = gui_find_hyperroute_binary(prefs_.router_binary);
    active_theme_id_ = gui_resolve_theme(theme_mode_, system_theme_);
    tokens_ = gui_theme_tokens(active_theme_id_);
    theme_dirty_ = true;
}

void GuiApp::set_fonts(const GuiFonts& fonts) {
    fonts_ = fonts;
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

void GuiApp::set_dpi_scale(float scale) {
    const float clamped = std::clamp(scale, 0.5f, 3.0f);
    if (std::fabs(clamped - dpi_scale_) > 0.001f) {
        dpi_scale_ = clamped;
        theme_dirty_ = true;
    }
}

void GuiApp::set_ui_zoom(float zoom, bool show_toast, bool persist) {
    const float next = gui_clamp_zoom(zoom);
    const bool changed = std::fabs(next - ui_zoom_) > 0.001f;
    ui_zoom_ = next;
    if (changed) theme_dirty_ = true;
    if (persist) {
        prefs_.ui_zoom = ui_zoom_;
        save_prefs_if_enabled();
    }
    if (show_toast) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "Zoom: %d%%", gui_zoom_percent(ui_zoom_));
        toast_message_ = buf;
        toast_until_time_ = ImGui::GetTime() + 2.0;
    }
}

void GuiApp::step_ui_zoom(int steps, bool show_toast) {
    set_ui_zoom(gui_step_zoom(ui_zoom_, steps), show_toast, true);
}

void GuiApp::reset_ui_zoom(bool show_toast) {
    set_ui_zoom(kGuiZoomDefault, show_toast, true);
}

void GuiApp::save_prefs_if_enabled() {
    if (!persist_prefs_ || prefs_path_.empty()) return;
    prefs_.theme_mode = theme_mode_;
    prefs_.show_advanced = show_advanced_;
    prefs_.ui_zoom = ui_zoom_;
    prefs_.router_binary = router_binary_;
    std::string error;
    if (!save_gui_user_prefs(prefs_path_, prefs_, error)) {
        toast_message_ = error;
        toast_until_time_ = ImGui::GetTime() + 5;
    }
}

void GuiApp::sync_theme(const std::function<void(GuiThemeId)>& on_theme_applied) {
    if (!theme_dirty_) return;
    theme_dirty_ = false;
    active_theme_id_ = gui_resolve_theme(theme_mode_, system_theme_);
    tokens_ = gui_theme_tokens(active_theme_id_);

    const float s = ui_scale();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 0.0f;
    st.ChildRounding = std::round(tokens_.radius_card * s);
    st.FrameRounding = std::round(tokens_.radius_control * s);
    st.PopupRounding = std::round(tokens_.radius_card * s);
    st.ScrollbarRounding = std::round(6.0f * s);
    st.GrabRounding = std::round(tokens_.radius_control * s);
    st.TabRounding = std::round(tokens_.radius_control * s);

    st.WindowBorderSize = 0.0f;
    const float border_px = std::max(1.0f, std::floor(tokens_.border_width * s));
    st.ChildBorderSize = border_px;
    st.PopupBorderSize = border_px;
    st.FrameBorderSize = border_px;

    st.WindowPadding = ImVec2(std::round(12.0f * s), std::round(10.0f * s));
    st.FramePadding = ImVec2(std::round(12.0f * s), std::round(7.0f * s));
    st.ItemSpacing = ImVec2(std::round(10.0f * s), std::round(10.0f * s));
    st.ItemInnerSpacing = ImVec2(std::round(tokens_.spacing_sm * s), std::round(6.0f * s));
    st.ScrollbarSize = std::round(11.0f * s);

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
    col[ImGuiCol_TableHeaderBg] = to_imvec4(tokens_.accent_subtle_bg);
    col[ImGuiCol_TableBorderStrong] = to_imvec4(tokens_.border_default);
    col[ImGuiCol_TableBorderLight] = to_imvec4(tokens_.border_subtle);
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
    col[ImGuiCol_Tab] = col[ImGuiCol_TabDimmed] = col[ImGuiCol_Button];
    col[ImGuiCol_TabHovered] = col[ImGuiCol_ButtonHovered];
    col[ImGuiCol_TabSelected] = col[ImGuiCol_TabDimmedSelected] = to_imvec4(tokens_.accent_subtle_bg);
    col[ImGuiCol_TabSelectedOverline] = col[ImGuiCol_TabDimmedSelectedOverline] = to_imvec4(tokens_.accent_primary);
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

    xray().view.dark = active_theme_id_ == GuiThemeId::Dark;
    if (on_theme_applied) on_theme_applied(active_theme_id_);
}

bool GuiApp::show_xray(const std::string& net) {
    quick_view_.split_mode = GuiQuickSplitMode::Xray;
    if (xray().view.before.layers.empty()) return false;
    if (xray().view.spotlight(net)) {
        xray().error.clear();
        return true;
    }
    xray().error = "Net '" + net + "' was not found in the loaded board.";
    return false;
}

bool GuiApp::sync_quick_document(const std::string& path) {
    if (!path.empty() && !gui_is_dsn(path)) {
        board_path_input_ = path;
        opening_quick_board_ = true;
        document_action([&] { document_.open(gui_path(path)); }, true);
        opening_quick_board_ = false;
        if (document_error_.empty()) return true;
        quick_view_.preview_error = quick_view_.sync.load_error = document_error_;
        quick_view_.sync.load_failed = true;
        quick_view_.scene = {};
    } else {
        document_error_.clear();
    }
    if (!document_.path().empty()) document_.close();
    local_ai_.invalidate_board();
    rule_preview_.reset();
    trace_load_.reset();
    load_item_ = nullptr;
    pcb_ = {};
    tdr_ = {};
    board_hit_.reset();
    board_path_input_.clear();
    schematic_.set_board(nullptr);
    return document_error_.empty();
}

bool GuiApp::open_quick_board(const std::string& path) {
    if (document_.dirty() || document_.preview()) {
        quick_view_.preview_error = "Save or discard the edits in Local Board before opening another board.";
        return false;
    }
    quick_view_.preview_error.clear();
    const bool ok = gui_quick_open_board(path, state_, quick_view_.scene, quick_view_.filter, quick_view_.sync);
    xray().sync(quick_view_.scene, state_.value("pcb_out").str_val);
    xray().view.dark = active_theme_id_ == GuiThemeId::Dark;
    if (!sync_quick_document(ok ? path : std::string{}) || !ok) {
        quick_view_.layer_grid.scene = {};
        quick_view_.layer_grid.reset_view();
        return false;
    }
    layer_error_.clear();
    if (!gui_layer_grid_sync_from_quick_scene(quick_view_.scene, quick_view_.layer_grid.scene, layer_error_)) {
        quick_view_.layer_grid.scene = GuiLayerGridScene{};
    }
    quick_view_.layer_grid.reset_view();
    quick_view_.needs_fit = true;
    gui_prefs_record_recent(prefs_.recent_inputs, path);
    save_prefs_if_enabled();
    return true;
}

std::string GuiApp::take_pending_export_png() {
    std::string out = std::move(pending_export_png_path_);
    pending_export_png_path_.clear();
    return out;
}

void GuiApp::notify_export_png_result(bool ok, const std::string& path, const std::string& error) {
    if (ok) {
        toast_message_ = "Exported PNG: " + gui_path_text(gui_path(path).filename());
        toast_until_time_ = ImGui::GetTime() + 3.5;
    } else {
        toast_message_ = "Export failed: " + error;
        toast_until_time_ = ImGui::GetTime() + 4.5;
    }
}

bool GuiApp::trigger_run() {
    if (runner_.is_running()) return false;
    const auto issues = gui_validate_state(state_);
    if (!measurements_.valid() || gui_build_cli_args(state_).empty() || gui_has_validation_errors(issues)) {
        toast_message_ = "Fix validation errors before running HyperRoute.";
        toast_until_time_ = ImGui::GetTime() + 4.0;
        return false;
    }
    JobRequest request;
    request.args = gui_build_cli_args(state_);
    const bool locked = document_.view_only() || state_.value("view_only").bool_val ||
                        inspect::locked_arguments(request.args);
    if (locked && !inspect::inspection_command(request.args)) {
        toast_message_ = inspect::refusal;
        toast_until_time_ = ImGui::GetTime() + 4.0;
        return false;
    }
    const std::string bin = router_binary_.empty() ? gui_find_hyperroute_binary() : router_binary_;
    // A GUI job normally adds a result file. Inspection must use stdout only.
    const bool started = !locked && state_.value("job_file").str_val.empty()
        ? runner_.start_job(bin, request) : runner_.start(bin, request.args);
    // A spawned process has not yet parsed the input. Only successfully opened
    // boards belong in Recent Boards.
    return started;
}

void GuiApp::draw_brand_icon(ImDrawList* dl, ImVec2 pos, float size) const {
    const ImU32 face = IM_COL32(15, 29, 45, 255);
    dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), face, size * 0.22f);
    for (bool lower : {false, true}) {
        const auto point = [&](float x, float y) {
            const float scale = size / 100.0f;
            return ImVec2(pos.x + (lower ? 100 - x : x) * scale, pos.y + (lower ? 100 - y : y) * scale);
        };
        const ImU32 ink = lower ? IM_COL32(255, 171, 72, 255) : IM_COL32(67, 230, 220, 255);
        const ImVec2 trace[] = {point(20, 22), point(25, 17), point(32, 17), point(32, 45),
                                point(33.515f, 45), point(57.515f, 21), point(74, 21), point(74, 33),
                                point(62.485f, 33), point(38.485f, 57), point(20, 57)};
        dl->AddConcavePolyFilled(trace, IM_ARRAYSIZE(trace), ink);
        dl->AddCircleFilled(point(74, 27), size * 0.12f, ink);
        dl->AddCircleFilled(point(74, 27), size * 0.05f, face);
    }
}

void GuiApp::draw_category_icon(ImDrawList* dl, GuiCategory cat, ImVec2 c, float r, ImU32 col) const {
    const float lw = std::max(1.2f, r * 0.25f);
    const float dot_r = std::max(1.8f, r * 0.35f);
    switch (cat) {
        case GuiCategory::QuickStart: {
            ImVec2 p1(c.x - r * 0.55f, c.y - r * 0.75f);
            ImVec2 p2(c.x + r * 0.78f, c.y);
            ImVec2 p3(c.x - r * 0.55f, c.y + r * 0.75f);
            dl->AddTriangle(p1, p2, p3, col, lw);
            break;
        }
        case GuiCategory::RoutingSearch: {
            dl->AddCircleFilled(ImVec2(c.x - r * 0.7f, c.y + r * 0.55f), dot_r, col);
            dl->AddCircleFilled(ImVec2(c.x + r * 0.7f, c.y - r * 0.55f), dot_r, col);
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
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r * 0.7f), ImVec2(c.x + r * 0.8f, c.y - r * 0.1f), col, r * 0.3f, 0, lw);
            dl->AddRectFilled(ImVec2(c.x - r * 0.8f, c.y + r * 0.15f), ImVec2(c.x + r * 0.8f, c.y + r * 0.7f), col, r * 0.3f);
            break;
        }
        case GuiCategory::PlacementFloorplan: {
            const float g = r * 0.15f;
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r * 0.8f), ImVec2(c.x - g, c.y - g), col, r * 0.22f, 0, lw);
            dl->AddRect(ImVec2(c.x + g, c.y - r * 0.8f), ImVec2(c.x + r * 0.8f, c.y + r * 0.15f), col, r * 0.22f, 0, lw);
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y + g), ImVec2(c.x - g, c.y + r * 0.8f), col, r * 0.22f, 0, lw);
            dl->AddRect(ImVec2(c.x + g, c.y + r * 0.42f), ImVec2(c.x + r * 0.8f, c.y + r * 0.8f), col, r * 0.22f, 0, lw);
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
            dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r * 0.65f), ImVec2(c.x + r * 0.8f, c.y + r * 0.55f), col, r * 0.3f, 0, lw);
            dl->AddLine(ImVec2(c.x - r * 0.35f, c.y + r * 0.85f), ImVec2(c.x + r * 0.35f, c.y + r * 0.85f), col, lw);
            dl->AddLine(ImVec2(c.x, c.y + r * 0.55f), ImVec2(c.x, c.y + r * 0.85f), col, lw);
            break;
        }
        case GuiCategory::AdvancedPerf: {
            for (int row = -1; row <= 1; ++row) {
                const float y = c.y + static_cast<float>(row) * r * 0.55f;
                dl->AddLine(ImVec2(c.x - r * 0.8f, y), ImVec2(c.x + r * 0.8f, y), col, lw);
                const float kx = c.x + (row == 0 ? r * 0.32f : -r * 0.32f);
                dl->AddCircleFilled(ImVec2(kx, y), dot_r, col);
            }
            break;
        }
    }
}

bool GuiApp::draw_toggle_switch(const char* id, bool* value) const {
    const float s = ui_scale();
    const float height = std::round(22.0f * s);
    const float width = std::round(42.0f * s);
    const float radius = height * 0.5f;
    const float knob_inset = std::max(2.0f, 3.2f * s);

    ImVec2 p = ImGui::GetCursorScreenPos();
    const bool changed = ImGui::InvisibleButton(id, ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    if (changed) *value = !*value;
    if (ImGui::IsItemFocused())
        ImGui::GetWindowDrawList()->AddRect({p.x - 3*s, p.y - 3*s}, {p.x + width + 3*s, p.y + height + 3*s},
                                            to_imu32(tokens_.focus_ring), radius + 3*s, 0, 2*s);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const ImU32 bg = *value
        ? to_imu32(hovered ? tokens_.accent_primary_hover : tokens_.accent_primary)
        : to_imu32(hovered ? tokens_.button_hover_bg : tokens_.button_bg);
    const ImU32 border = *value ? to_imu32(tokens_.accent_primary) : to_imu32(tokens_.border_strong);
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), bg, radius);
    dl->AddRect(p, ImVec2(p.x + width, p.y + height), border, radius, 0, std::max(1.0f, std::floor(s)));

    const float knob_x = *value ? (p.x + width - radius) : (p.x + radius);
    const ImU32 knob_col = *value ? to_imu32(tokens_.text_on_accent) : to_imu32(tokens_.text_secondary);
    dl->AddCircleFilled(ImVec2(knob_x, p.y + radius), std::max(2.0f, radius - knob_inset), knob_col);
    return changed;
}

void GuiApp::render_frame() {
    ImGuiIO& io = ImGui::GetIO();
#ifdef __APPLE__
    const bool zoom_mod = io.KeyCtrl || io.KeySuper;
#else
    const bool zoom_mod = io.KeyCtrl;
#endif
    const bool blocked = keymap_blocked();
    if (zoom_mod) {
        // Route zoom through the focused modal and text fields as well as the main window.
        const auto zoom_key = [&](ImGuiKey key) {
            return ImGui::Shortcut(io.KeyMods | key, ImGuiInputFlags_RouteAlways | ImGuiInputFlags_Repeat);
        };
        if (zoom_key(ImGuiKey_Equal) || zoom_key(ImGuiKey_KeypadAdd)) {
            step_ui_zoom(+1, true);
        } else if (zoom_key(ImGuiKey_Minus) || zoom_key(ImGuiKey_KeypadSubtract)) {
            step_ui_zoom(-1, true);
        } else if ((blocked && zoom_key(ImGuiKey_0)) || zoom_key(ImGuiKey_Keypad0)) {
            reset_ui_zoom(true);
        }
        if (io.MouseWheel != 0.0f) {
            step_ui_zoom(io.MouseWheel > 0.0f ? +1 : -1, true);
            io.MouseWheel = 0.0f;
        }
    }

    const float s = ui_scale();
    if (desktop_.enabled) desktop_menu();
    const bool desktop = desktop_.enabled && app_mode_ == GuiAppMode::AllOptions && board_view_;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    const ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##HyperRouteRoot", nullptr, root_flags);
    ImGui::PopStyleVar();

    const float total_w = vp->WorkSize.x;
    const float total_h = vp->WorkSize.y;
    const float desired_sidebar_w = std::round(tokens_.sidebar_width * s);
    const float sidebar_w = std::min(total_w * 0.45f, std::clamp(desired_sidebar_w,
                                       std::min(std::round(210.0f * s), total_w * 0.35f),
                                       std::max(std::round(210.0f * s), total_w * 0.32f)));
    bool header_two_row = false;
    int quick_header_rows = 1;
    const float header_h = (app_mode_ == GuiAppMode::QuickStart)
        ? compute_quick_header_height(total_w, quick_header_rows)
        : compute_header_height(total_w, sidebar_w, header_two_row);
    const float body_h = std::max(1.0f, total_h - header_h - ImGui::GetStyle().ItemSpacing.y);

    if (desktop) {
        desktop_windows();
    } else if (app_mode_ == GuiAppMode::QuickStart) {
        bool synced_changed = false;
        if (!document_.dirty() && !document_.preview()) {
            const bool ok = gui_quick_sync_from_options(state_, quick_view_.scene, quick_view_.filter,
                                                         quick_view_.sync, &synced_changed);
            if (synced_changed) sync_quick_document(ok ? quick_view_.scene.file_path : std::string{});
        }
        const auto& output = state_.value("pcb_out").str_val;
        if (synced_changed || xray().input != quick_view_.scene.file_path || xray().output != output) {
            quick_view_.needs_fit = true;
            xray().sync(quick_view_.scene, output);
            xray().view.dark = active_theme_id_ == GuiThemeId::Dark;
        }
        if (synced_changed ||
            quick_view_.scene.loaded != quick_view_.layer_grid.scene.loaded ||
            quick_view_.scene.file_path != quick_view_.layer_grid.scene.file_path) {
            layer_error_.clear();
            if (!gui_layer_grid_sync_from_quick_scene(quick_view_.scene, quick_view_.layer_grid.scene, layer_error_)) {
                quick_view_.layer_grid.scene = GuiLayerGridScene{};
            }
            quick_view_.layer_grid.reset_view();
            quick_view_.needs_fit = true;
        }
        render_quick_header_bar(total_w, header_h, quick_header_rows);
    } else {
        render_header_bar(total_w, header_h, sidebar_w, header_two_row);
    }

    // Keep the dock tree when Quick Start or All Options covers the workspace.
    if (!desktop) {
        if (desktop_.enabled) ImGui::DockSpace(ImGui::GetID("HyperRoute workspace"), {}, ImGuiDockNodeFlags_KeepAliveOnly);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddLine(p, ImVec2(p.x + total_w, p.y), to_imu32(tokens_.border_default), 1.0f);
    }

    if (!desktop && app_mode_ == GuiAppMode::QuickStart) {
        GuiQuickCallbacks cb;
        if (!pcb_.layers().empty() && pcb_.board_hash() == quick_view_.scene.board_sha256) {
            cb.lasso = &local_ai_.lasso();
            cb.pcb = &pcb_;
        }
        cb.on_pick_board = [this]() {
            std::string picked;
            if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Open Board",
                                     "Board (*.kicad_pcb;*.hr;*.dsn)", state_.value("pcb_in").str_val, picked)) {
                open_quick_board(picked);
            }
        };
        cb.on_open_board_path = [this](const std::string& path) { open_quick_board(path); };
        cb.on_switch_all_options = [this]() { app_mode_ = GuiAppMode::AllOptions; };
        cb.on_route_board = [this]() {
            if (document_.view_only() || state_.value("view_only").bool_val) {
                quick_view_.preview_error = inspect::refusal;
                return;
            }
            if (runner_.is_running()) return;
            std::vector<std::string> route_args;
            std::string route_err;
            if (document_.dirty() || document_.preview()) {
                quick_view_.preview_error = "Save your edits in Local Board before routing.";
                return;
            }
            if (!gui_quick_build_route_args(state_, quick_view_.scene, quick_view_.sync, route_args, route_err)) {
                toast_message_ = route_err;
                toast_until_time_ = ImGui::GetTime() + 4.0;
                return;
            }
            const std::string bin = router_binary_.empty() ? gui_find_hyperroute_binary() : router_binary_;
            JobRequest request;
            request.args = std::move(route_args);
            toast_message_.clear();
            if (!runner_.start_job(bin, request, true)) {
                toast_message_ = runner_.snapshot().status_detail;
                toast_until_time_ = ImGui::GetTime() + 4.0;
            }
        };
        cb.on_stop_run = [this]() { runner_.stop(); };
        cb.on_open_webgl_3d = [this]() {
            const GuiRunSnapshot snap = runner_.snapshot();
            if (!snap.live_viewer_url.empty()) {
                gui_open_external_target(snap.live_viewer_url);
                return;
            }
            if (runner_.is_running()) return;
            std::vector<std::string> live_args;
            std::string live_err;
            if (!gui_quick_build_webgl_args(state_, quick_view_.scene, quick_view_.sync, live_args, live_err)) {
                toast_message_ = live_err;
                toast_until_time_ = ImGui::GetTime() + 4.0;
                return;
            }
            const std::string bin = router_binary_.empty() ? gui_find_hyperroute_binary() : router_binary_;
            toast_message_ = runner_.start(bin, live_args) ? "Starting WebGL 3D viewer..."
                                                           : runner_.snapshot().status_detail;
            toast_until_time_ = ImGui::GetTime() + 3.0;
        };
        cb.on_export_layers_png = [this]() {
            if (document_.view_only() || state_.value("view_only").bool_val) {
                quick_view_.preview_error = inspect::refusal;
                return;
            }
            std::string initial;
            if (!quick_view_.scene.file_path.empty()) {
                const auto p = gui_path(quick_view_.scene.file_path);
                initial = gui_path_text(p.parent_path() / gui_path(gui_path_text(p.stem()) + "_layers.png"));
            }
            std::string out_path;
            if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Export Multi-Layer Copper Preview PNG",
                                     "PNG Image (*.png)", initial, out_path) && !out_path.empty()) {
                pending_export_png_path_ = out_path;
            }
        };
        cb.draw_brand_icon = [this](ImDrawList* dl, ImVec2 pos, float sz) { draw_brand_icon(dl, pos, sz); };

        gui_render_quick_start_body(quick_view_, tokens_, fonts_, s, total_w, body_h,
                                    prefs_.recent_inputs, runner_.snapshot(), cb);
    } else if (!desktop) {
        const bool compact = body_h < 580 * s;
        const float min_dock_h = std::min(std::round(165.0f * s), body_h * 0.24f);
        const float max_dock_h = compact ? body_h * 0.30f : std::max(min_dock_h, body_h - 160 * s);
        float dock_h = std::clamp(std::round(dock_height_ * s), min_dock_h, max_dock_h);

        // Main split: Sidebar (left) | Workspace + Bottom Dock (right)
        render_sidebar(sidebar_w, body_h);
        ImGui::SameLine(sidebar_w);

        const float right_w = total_w - sidebar_w;
        ImGui::BeginGroup();
        const float splitter_h = std::max(5.0f, std::round(5.0f * s));
        const float work_h = std::max(1.0f, body_h - dock_h - splitter_h);
        if (board_view_) render_pcb(right_w, work_h);
        else render_workspace(right_w, work_h);

        ImGui::SetCursorPosY(ImGui::GetItemRectMax().y - ImGui::GetWindowPos().y);
        // Draggable horizontal splitter between option workspace and execution dock
        {
            const ImVec2 sp = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##DockSplitter", ImVec2(right_w, splitter_h));
            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();
            if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (active && s > 0.01f) {
                dock_height_ -= ImGui::GetIO().MouseDelta.y / s;
                dock_h = std::clamp(std::round(dock_height_ * s), min_dock_h, max_dock_h);
                dock_height_ = dock_h / s;
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(sp, ImVec2(sp.x + right_w, sp.y + splitter_h),
                              to_imu32((hovered || active) ? tokens_.accent_subtle_bg : tokens_.canvas_bg));
            dl->AddLine(ImVec2(sp.x, sp.y + splitter_h * 0.5f),
                        ImVec2(sp.x + right_w, sp.y + splitter_h * 0.5f),
                        to_imu32((hovered || active) ? tokens_.accent_primary : tokens_.border_default), 1.0f);
        }

        ImGui::SetCursorPosY(ImGui::GetItemRectMax().y - ImGui::GetWindowPos().y);
        if (board_view_ && hazards_.open && !document_.path().empty()) hazards_.draw(document_, right_w, dock_h);
        else render_execution_dock(right_w, dock_h);
        ImGui::EndGroup();

        render_import_cli_modal();
    }

    const bool visible = app_mode_ == GuiAppMode::AllOptions && board_view_;
    const auto before_matrix = document_.revision();
    matrix_.render(document_, fonts_.bold);
    if (document_.revision() != before_matrix) sync_document_view(false);
    if (!visible || document_.path().empty() || document_.view_only()) commands_.close(ghost_);
    const auto revision = document_.revision();
    local_ai_.set_schematic(schematic_.editor());
    local_ai_.render(document_, pcb_, board_hit_, active_theme_id_, header_h, visible);
    if (!schematic_.review_visible) ghost_.draw(active_theme_id_);
    schematic_.review_visible = false;
    if (document_.revision() != revision) {
        sync_document_view(false);
    }
    if (local_ai_.wants_board()) show_local_board();
    if (history_.draw(document_, schematic_.editor(), document_.revision() != revision)) {
        document_action([&] { document_.open(document_.path()); }, true);
        if (auto& sheet = schematic_.editor();
            sheet.path() == std::filesystem::path(document_.path()).replace_extension(".kicad_sch")) {
            if (!history_.history()->view().snapshot->bytes.schematic) sheet.new_schematic();
            else schematic_.reload_after_checkout();
        }
    }
    render_order_check_window();
    render_systems_window();
    render_onboarding_wizard();
    if (show_studio_) {
        if (studio_window_.begin("Studio Render", show_studio_, {1100 * s, 720 * s}, {.94f, .9f}))
            studio_.draw(document_);
        ImGui::End();
        if (!show_studio_) studio_.close();
    }
    render_enclosure_window();
    render_fast_placement_window();
    padstack_panel_.draw();

    render_keymap(blocked);

    if (visible) history_panel_.toast(document_, pcb_);

    // Subtle floating toast notification
    if (!toast_message_.empty() && ImGui::GetTime() < toast_until_time_) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const ImVec2 ts = ImGui::CalcTextSize(toast_message_.c_str());
        const ImVec2 pad(std::round(16.0f * s), std::round(9.0f * s));
        const ImVec2 box_sz(ts.x + pad.x * 2.0f, ts.y + pad.y * 2.0f);
        const ImVec2 p0(vp->WorkPos.x + total_w - box_sz.x - std::round(20.0f * s),
                        vp->WorkPos.y + header_h + body_h * 0.55f);
        const ImVec2 p1(p0.x + box_sz.x, p0.y + box_sz.y);
        const float toast_r = std::round(8.0f * s);
        fg->AddRectFilled(p0, p1, to_imu32(tokens_.status_info_bg), toast_r);
        fg->AddRect(p0, p1, to_imu32(tokens_.status_info_border), toast_r, 0, 1.0f);
        fg->AddText(ImVec2(p0.x + pad.x, p0.y + pad.y), to_imu32(tokens_.status_info_fg), toast_message_.c_str());
    }

    ImGui::End();
}

float GuiApp::compute_quick_header_height(float width, int& rows) const {
    const float s = ui_scale();
    const float pad_x = std::round(16.0f * s);
    const float pad_y = std::round(10.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    const float gap_md = std::round(tokens_.spacing_md * s);
    const float row_gap = gap_sm;
    const float icon_sz = std::round(32.0f * s);
    const float frame_h = ImGui::GetFrameHeight();
    const float single_h = std::max(std::round(tokens_.header_height * s), frame_h + std::round(18.0f * s));

    ImVec2 title_sz = ImGui::CalcTextSize("HyperRoute");
    if (fonts_.title) title_sz = fonts_.title->CalcTextSizeA(fonts_.title->FontSize, FLT_MAX, 0.0f, "HyperRoute");
    const std::string ver = std::string("v") + KR_VERSION;
    const ImVec2 ver_sz = measure_pill_badge(ver.c_str(), fonts_.mono, 12.0f * s,
                                             std::round(7.0f * s), std::round(3.0f * s));
    const float brand_w = icon_sz + std::round(10.0f * s) + title_sz.x + std::round(8.0f * s) + ver_sz.x;

    const float mode_w = calc_button_width("Quick Start") + calc_button_width("All Options") +
                         calc_button_width("Schematic Editor") + 2 * gap_sm;
    char zoom_lbl[32];
    std::snprintf(zoom_lbl, sizeof(zoom_lbl), "%d%%##QuickZoom", gui_zoom_percent(ui_zoom_));
    const float right_w = calc_button_width("Dark") + calc_button_width("Light") +
                          calc_button_width("Auto") + 2 * gap_sm + gap_md + calc_button_width(zoom_lbl);
    const float inner_w = width - pad_x * 2.0f;

    if (width < 780 * s) {
        rows = 0;
        return frame_h + pad_y * 2;
    }
    if (brand_w + gap_md + mode_w + gap_md + right_w + local_ai_.header_width() + gap_md <= inner_w) {
        rows = 1;
        return single_h;
    }
    const float row1_h = std::max(icon_sz, frame_h);
    if (mode_w + gap_md + right_w <= inner_w) {
        rows = 2;
        return pad_y * 2.0f + row1_h + row_gap + frame_h;
    }
    rows = 3;
    return pad_y * 2.0f + row1_h + row_gap + frame_h + row_gap + frame_h;
}

void GuiApp::render_quick_header_bar(float width, float header_h, int rows) {
    const float s = ui_scale();
    const float pad_x = std::round(16.0f * s);
    const float pad_y = std::round(10.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    const float gap_md = std::round(tokens_.spacing_md * s);
    const float row_gap = gap_sm;
    const float frame_h = ImGui::GetFrameHeight();
    const float icon_sz = std::round(32.0f * s);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.header_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
    ImGui::BeginChild("##QuickHeaderBar", ImVec2(width, header_h), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    if (rows == 0) {
        char label[32];
        std::snprintf(label, sizeof(label), "%d%%##QuickZoom", gui_zoom_percent(ui_zoom_));
        ImGui::SetCursorPos({pad_x, pad_y});
        draw_brand_icon(dl, ImGui::GetCursorScreenPos(), frame_h);
        ImGui::Dummy({frame_h, frame_h});
        ImGui::SameLine();
        if (width >= 630 * s) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("HyperRoute");
            ImGui::SameLine();
        }
        // Keep the popup in this same child and ID scope across zoom changes.
        schematic_.render(tokens_);
        ImGui::SameLine();
        if (ImGui::Button("All Options")) app_mode_ = GuiAppMode::AllOptions;
        ImGui::SameLine();
        if (ImGui::Button("Theme")) ImGui::OpenPopup("Theme menu");
        if (ImGui::BeginPopup("Theme menu")) {
            if (ImGui::MenuItem("Dark")) set_theme_mode(GuiThemeMode::Dark);
            if (ImGui::MenuItem("Light")) set_theme_mode(GuiThemeMode::Light);
            if (ImGui::MenuItem("Auto")) set_theme_mode(GuiThemeMode::System);
            ImGui::EndPopup();
        }
        if (ImGui::GetItemRectMax().x + calc_button_width(label) + gap_sm <= origin.x + width - pad_x) {
            ImGui::SameLine();
            if (ImGui::Button(label)) reset_ui_zoom(true);
        }
        local_ai_.header(ImGui::GetItemRectMax().x - origin.x + gap_md, pad_y, active_theme_id_, true);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return;
    }
    const float row1_h = (rows == 1) ? header_h : (std::max(icon_sz, frame_h) + pad_y * 2.0f);

    // Brand mark + Title + Version pill
    const float icon_y = (rows == 1) ? std::round((row1_h - icon_sz) * 0.5f) : pad_y;
    draw_brand_icon(dl, ImVec2(origin.x + pad_x, origin.y + icon_y), icon_sz);

    if (fonts_.title) ImGui::PushFont(fonts_.title);
    const ImVec2 title_sz = ImGui::CalcTextSize("HyperRoute");
    const float title_x = pad_x + icon_sz + std::round(10.0f * s);
    const float title_y = icon_y + std::round((icon_sz - title_sz.y) * 0.5f);
    ImGui::SetCursorPos(ImVec2(title_x, title_y));
    ImGui::TextUnformatted("HyperRoute");
    if (fonts_.title) ImGui::PopFont();

    const std::string ver = std::string("v") + KR_VERSION;
    const float badge_font_px = 12.0f * s;
    const float badge_pad_x = std::round(7.0f * s);
    const float badge_pad_y = std::round(3.0f * s);
    const ImVec2 ver_sz = measure_pill_badge(ver.c_str(), fonts_.mono, badge_font_px, badge_pad_x, badge_pad_y);
    const float ver_x = title_x + title_sz.x + std::round(8.0f * s);
    draw_pill_badge(dl, ImVec2(origin.x + ver_x, origin.y + icon_y + std::round((icon_sz - ver_sz.y) * 0.5f)), ver.c_str(),
                    to_imu32(tokens_.accent_secondary_bg),
                    to_imu32(tokens_.accent_secondary_fg),
                    to_imu32(tokens_.accent_secondary, 0.35f),
                    fonts_.mono, badge_font_px, badge_pad_x, badge_pad_y);
    const float brand_end_x = ver_x + ver_sz.x + gap_md;

    const float w_qs = calc_button_width("Quick Start");
    const float w_ao = calc_button_width("All Options");
    const float mode_w = w_qs + w_ao + calc_button_width("Schematic Editor") + 2 * gap_sm;

    char zoom_lbl[32];
    std::snprintf(zoom_lbl, sizeof(zoom_lbl), "%d%%##QuickZoom", gui_zoom_percent(ui_zoom_));
    const float w_dark = calc_button_width("Dark");
    const float w_light = calc_button_width("Light");
    const float w_auto = calc_button_width("Auto");
    const float w_zoom = calc_button_width(zoom_lbl);
    const float right_w = w_dark + w_light + w_auto + 2 * gap_sm + gap_md + w_zoom;

    auto draw_mode_switch = [&](float x, float y) {
        ImGui::SetCursorPos(ImVec2(x, y));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, ImGui::GetStyle().ItemSpacing.y));
        auto mode_btn = [&](const char* lbl, GuiAppMode m, float bw) {
            const bool act = (app_mode_ == m);
            ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(act ? tokens_.accent_subtle_bg : tokens_.button_bg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(act ? tokens_.accent_subtle_bg : tokens_.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(act ? tokens_.accent_subtle_fg : tokens_.text_secondary));
            ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(act ? tokens_.accent_primary : tokens_.border_default));
            if (act && fonts_.bold) ImGui::PushFont(fonts_.bold);
            if (ImGui::Button(lbl, ImVec2(bw, 0.0f))) app_mode_ = m;
            if (act && fonts_.bold) ImGui::PopFont();
            ImGui::PopStyleColor(4);
        };
        mode_btn("Quick Start", GuiAppMode::QuickStart, w_qs);
        ImGui::SameLine();
        mode_btn("All Options", GuiAppMode::AllOptions, w_ao);
        ImGui::SameLine();
        schematic_.render(tokens_);
        ImGui::PopStyleVar();
    };

    auto draw_theme_and_zoom = [&](float x, float y) {
        ImGui::SetCursorPos(ImVec2(x, y));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, ImGui::GetStyle().ItemSpacing.y));
        auto th_btn = [&](const char* lbl, GuiThemeMode m, float bw) {
            const bool act = (theme_mode_ == m);
            ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(act ? tokens_.accent_subtle_bg : tokens_.button_bg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(act ? tokens_.accent_subtle_bg : tokens_.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(act ? tokens_.accent_subtle_fg : tokens_.text_secondary));
            ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(act ? tokens_.accent_primary : tokens_.border_default));
            if (ImGui::Button(lbl, ImVec2(bw, 0.0f))) set_theme_mode(m);
            ImGui::PopStyleColor(4);
        };
        th_btn("Dark", GuiThemeMode::Dark, w_dark);
        ImGui::SameLine();
        th_btn("Light", GuiThemeMode::Light, w_light);
        ImGui::SameLine();
        th_btn("Auto", GuiThemeMode::System, w_auto);
        ImGui::PopStyleVar();

        ImGui::SameLine(0.0f, gap_md);
        const bool zoomed = (gui_zoom_percent(ui_zoom_) != 100);
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(zoomed ? tokens_.accent_subtle_bg : tokens_.button_bg));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(zoomed ? tokens_.accent_subtle_fg : tokens_.text_secondary));
        if (ImGui::Button(zoom_lbl, ImVec2(w_zoom, 0.0f))) reset_ui_zoom(true);
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("Zoom: Ctrl+Scroll, Ctrl+/-. Click the percentage to reset.");
        }
    };

    if (rows == 1) {
        const float ctrl_y = std::round((header_h - frame_h) * 0.5f);
        const float right_x = width - pad_x - right_w - local_ai_.header_width() - gap_md;
        const float mode_x = std::clamp(std::round((width - mode_w) * 0.5f),
                                        brand_end_x,
                                        std::max(brand_end_x, right_x - mode_w - gap_md));
        draw_mode_switch(mode_x, ctrl_y);
        local_ai_.header(right_x, ctrl_y, active_theme_id_);
        draw_theme_and_zoom(width - pad_x - right_w, ctrl_y);
    } else if (rows == 2) {
        local_ai_.header(brand_end_x, pad_y, active_theme_id_);
        const float row2_y = pad_y + std::max(icon_sz, frame_h) + row_gap;
        draw_mode_switch(pad_x, row2_y);
        draw_theme_and_zoom(std::max(pad_x + mode_w + gap_md, width - pad_x - right_w), row2_y);
    } else {
        const float row2_y = pad_y + std::max(icon_sz, frame_h) + row_gap;
        const float row3_y = row2_y + frame_h + row_gap;
        local_ai_.header(brand_end_x, pad_y, active_theme_id_);
        draw_mode_switch(pad_x, row2_y);
        draw_theme_and_zoom(pad_x, row3_y);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

float GuiApp::compute_header_height(float width, float sidebar_w, bool& two_row) const {
    const float s = ui_scale();
    const float pad_x = std::round(16.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    const float gap_md = std::round(tokens_.spacing_md * s);
    const float icon_sz = std::round(32.0f * s);
    const float frame_h = ImGui::GetFrameHeight();
    const float row_h = std::max(std::round(tokens_.header_height * s), frame_h + std::round(18.0f * s));

    ImVec2 title_sz = ImGui::CalcTextSize("HyperRoute");
    if (fonts_.title) title_sz = fonts_.title->CalcTextSizeA(fonts_.title->FontSize, FLT_MAX, 0.0f, "HyperRoute");
    const std::string ver = std::string("v") + KR_VERSION;
    const ImVec2 ver_sz = measure_pill_badge(ver.c_str(), fonts_.mono, 12.0f * s,
                                             std::round(7.0f * s), std::round(3.0f * s));
    const float w_mode_back = calc_button_width("Quick Start");
    const float brand_end_x = pad_x + icon_sz + std::round(10.0f * s) + title_sz.x + std::round(8.0f * s) +
                              ver_sz.x + gap_md + w_mode_back + gap_md;

    const float w_seg = std::max(calc_button_width("Basic"), calc_button_width("Advanced"));
    char chip_lbl[64];
    std::snprintf(chip_lbl, sizeof(chip_lbl), "Modified (%zu)##ModChip", state_.modified_count());
    const float w_mod = calc_button_width(chip_lbl);
    const float w_clear = calc_button_width("Clear##Search") + gap_sm;
    const float chips_w = w_clear + gap_md + w_seg * 2.0f + 2 * gap_sm + w_mod;

    const float right_tools_w = calc_button_width("Import CLI") + calc_button_width("Load") +
                                calc_button_width("Save") + calc_button_width("Reset") + gap_sm * 3.0f;
    const float min_search_w = std::round(140.0f * s);
    const float needed_w = brand_end_x + local_ai_.header_width() + gap_md + min_search_w + chips_w + gap_md + right_tools_w + pad_x;
    (void)sidebar_w;
    two_row = (needed_w > width);
    if (!two_row) return row_h;
    const float left = width < 780 * s ? pad_x + w_mode_back + gap_md * 2 + calc_button_width("View")
                                       : brand_end_x + local_ai_.header_width() + gap_md;
    if (width < left + right_tools_w + pad_x)
        return frame_h * 3 + std::round(36.0f * s);
    return std::round(10.0f * s) + frame_h + std::round(8.0f * s) + frame_h + std::round(10.0f * s);
}

void GuiApp::render_header_bar(float width, float header_h, float sidebar_w, bool two_row) {
    const float s = ui_scale();
    const float pad_x = std::round(16.0f * s);
    const float pad_y = std::round(10.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    const float gap_md = std::round(tokens_.spacing_md * s);
    const float frame_h = ImGui::GetFrameHeight();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.header_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
    const bool compact = width < 780 * s;
    ImGui::BeginChild("##HeaderBar", ImVec2(width, header_h), false, ImGuiWindowFlags_HorizontalScrollbar);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    const float row1_h = two_row ? (frame_h + pad_y * 2.0f) : header_h;
    const float row1_ctrl_y = std::round((row1_h - frame_h) * 0.5f);

    float qs_btn_x = pad_x;
    if (!compact) {
        // Brand mark + Title + Version pill
        const float icon_sz = std::round(32.0f * s);
        draw_brand_icon(dl, ImVec2(origin.x + pad_x, origin.y + std::round((row1_h - icon_sz) * 0.5f)), icon_sz);

        if (fonts_.title) ImGui::PushFont(fonts_.title);
        const ImVec2 title_sz = ImGui::CalcTextSize("HyperRoute");
        const float title_x = pad_x + icon_sz + std::round(10.0f * s);
        ImGui::SetCursorPos(ImVec2(title_x, std::round((row1_h - title_sz.y) * 0.5f)));
        ImGui::TextUnformatted("HyperRoute");
        if (fonts_.title) ImGui::PopFont();

        const std::string ver = std::string("v") + KR_VERSION;
        const float badge_font_px = 12.0f * s;
        const float badge_pad_x = std::round(7.0f * s);
        const float badge_pad_y = std::round(3.0f * s);
        const ImVec2 ver_sz = measure_pill_badge(ver.c_str(), fonts_.mono, badge_font_px, badge_pad_x, badge_pad_y);
        const float ver_x = title_x + title_sz.x + std::round(8.0f * s);
        draw_pill_badge(dl, ImVec2(origin.x + ver_x, origin.y + std::round((row1_h - ver_sz.y) * 0.5f)), ver.c_str(),
                        to_imu32(tokens_.accent_secondary_bg),
                        to_imu32(tokens_.accent_secondary_fg),
                        to_imu32(tokens_.accent_secondary, 0.35f),
                        fonts_.mono, badge_font_px, badge_pad_x, badge_pad_y);
        qs_btn_x = ver_x + ver_sz.x + gap_md;
    }
    const float qs_btn_w = calc_button_width("Quick Start");
    ImGui::SetCursorPos(ImVec2(qs_btn_x, row1_ctrl_y));
    ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(tokens_.button_bg));
    ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_secondary));
    if (ImGui::Button("Quick Start", ImVec2(qs_btn_w, 0.0f))) app_mode_ = GuiAppMode::QuickStart;
    ImGui::PopStyleColor(2);
    const float ai_x = qs_btn_x + qs_btn_w + gap_md;
    local_ai_.header(ai_x, row1_ctrl_y, active_theme_id_, compact);
    const float brand_end_x = ai_x + (compact ? calc_button_width("View") + gap_md : local_ai_.header_width() + gap_md);

    // Pre-measure right toolbar buttons dynamically so Reset never clips off the right edge.
    const float w_import = calc_button_width("Import CLI");
    const float w_load = calc_button_width("Load");
    const float w_save = calc_button_width("Save");
    const float w_reset = calc_button_width("Reset");
    const float right_tools_w = w_import + w_load + w_save + w_reset + gap_sm * 3.0f;
    const float right_start_x = width - pad_x - right_tools_w;

    // Pre-measure center chips dynamically so "Advanced" and "Modified (N)" never truncate.
    const float w_seg = std::max(calc_button_width("Basic"), calc_button_width("Advanced"));
    const std::size_t mod_n = state_.modified_count();
    char chip_lbl[64];
    std::snprintf(chip_lbl, sizeof(chip_lbl), "Modified (%zu)##ModChip", mod_n);
    const float w_mod = calc_button_width(chip_lbl);
    const float w_clear = calc_button_width("Clear##Search") + gap_sm;
    const float chips_total_w = w_clear + gap_md + w_seg * 2.0f + 2 * gap_sm + w_mod;

    auto draw_right_toolbar = [&](float start_x, float y) {
        ImGui::SetCursorPos(ImVec2(start_x, y));
        if (ImGui::Button("Import CLI", ImVec2(w_import, 0.0f))) {
            import_cli_buf_ = gui_format_cli_command("hyperroute", gui_build_cli_args(state_), shell_style_);
            import_cli_errors_.clear();
            open_import_modal_ = true;
        }
        ImGui::SameLine(0.0f, gap_sm);
        if (ImGui::Button("Load", ImVec2(w_load, 0.0f))) {
            std::string picked;
            if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Load HyperRoute GUI Preset",
                                     "Preset JSON (*.json)", {}, picked)) {
                std::string raw, err;
                GuiOptionState loaded;
                if (read_text_file(picked, raw, err) && gui_parse_preset_json(raw, loaded, err)) {
                    state_ = std::move(loaded);
                    measurements_ = {};
                    gui_prefs_record_recent(prefs_.recent_presets, picked);
                    save_prefs_if_enabled();
                    toast_message_ = "Loaded preset from " + gui_path_text(gui_path(picked).filename());
                } else {
                    toast_message_ = "Preset error: " + err;
                }
                toast_until_time_ = ImGui::GetTime() + 4.0;
            }
        }
        ImGui::SameLine(0.0f, gap_sm);
        if (ImGui::Button("Save", ImVec2(w_save, 0.0f))) {
            std::string picked;
            if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Save HyperRoute GUI Preset",
                                     "Preset JSON (*.json)", "hyperroute_preset.json", picked)) {
                std::string err;
                if (document_.view_only() || inspect::locked(gui_path(picked))) {
                    toast_message_ = inspect::refusal;
                } else if (write_text_file(picked, gui_serialize_preset_json(state_), err)) {
                    gui_prefs_record_recent(prefs_.recent_presets, picked);
                    save_prefs_if_enabled();
                    toast_message_ = "Saved preset to " + gui_path_text(gui_path(picked).filename());
                } else {
                    toast_message_ = "Save error: " + err;
                }
                toast_until_time_ = ImGui::GetTime() + 4.0;
            }
        }
        ImGui::SameLine(0.0f, gap_sm);
        if (ImGui::Button("Reset", ImVec2(w_reset, 0.0f))) {
            state_.reset_all();
            measurements_ = {};
            toast_message_ = "All options reset to defaults.";
            toast_until_time_ = ImGui::GetTime() + 3.0;
        }
    };

    auto draw_search_and_chips = [&](float start_x, float y, float max_right_x) {
        const float avail_search = max_right_x - start_x - chips_total_w;
        const float search_w = std::clamp(avail_search, ImGui::GetFrameHeight(), std::round(430.0f * s));

        ImGui::SetCursorPos(ImVec2(start_x, y));
        if (focus_search_next_frame_) {
            ImGui::SetKeyboardFocusHere();
            focus_search_next_frame_ = false;
        }
        ImGui::SetNextItemWidth(search_w);
        if (ImGui::InputTextWithHint("##GlobalSearch", search_w > 180 * s ? "Search options (Ctrl+F)" : "Search", &search_query_)) {
            board_view_ = false;
        }

        if (w_clear > 0) {
            ImGui::SameLine(0.0f, gap_sm);
            if (ImGui::Button("Clear##Search", ImVec2(calc_button_width("Clear##Search"), 0.0f))) {
                search_query_.clear();
            }
        }

        ImGui::SameLine(0.0f, gap_md);
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, ImGui::GetStyle().ItemSpacing.y));
            auto seg_btn = [&](const char* label, bool active) -> bool {
                ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_bg));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_hover_bg));
                ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(active ? tokens_.accent_subtle_fg : tokens_.text_secondary));
                ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(active ? tokens_.accent_primary : tokens_.border_default));
                const bool clicked = ImGui::Button(label, ImVec2(w_seg, 0.0f));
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

        ImGui::SameLine(0.0f, gap_sm);
        {
            const bool active = modified_only_;
            ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(active ? tokens_.accent_secondary_bg : tokens_.button_bg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(active ? tokens_.accent_secondary_bg : tokens_.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(active ? tokens_.accent_secondary_fg : tokens_.text_secondary));
            ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(active ? tokens_.accent_secondary : tokens_.border_default));
            if (ImGui::Button(chip_lbl, ImVec2(w_mod, 0.0f))) modified_only_ = !modified_only_;
            ImGui::PopStyleColor(4);
        }
    };

    if (!two_row) {
        float search_x = std::max(brand_end_x, sidebar_w + pad_x);
        if (right_start_x - gap_md - search_x - chips_total_w < std::round(180.0f * s)) {
            search_x = brand_end_x;
        }
        draw_search_and_chips(search_x, row1_ctrl_y, right_start_x - gap_md);
        draw_right_toolbar(std::max(brand_end_x, right_start_x), row1_ctrl_y);
    } else {
        const bool wrap = right_start_x < brand_end_x;
        const float row2_y = pad_y + frame_h + std::round(8.0f * s);
        draw_right_toolbar(wrap ? pad_x : std::max(brand_end_x, right_start_x), wrap ? row2_y : row1_ctrl_y);
        draw_search_and_chips(pad_x, wrap ? row2_y + frame_h + std::round(8.0f * s) : row2_y, width - pad_x);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GuiApp::render_sidebar(float width, float height) {
    const float s = ui_scale();
    const float pad = std::round(14.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.sidebar_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::BeginChild("##Sidebar", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 win_pos = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(win_pos.x + width - 1.0f, win_pos.y),
                ImVec2(win_pos.x + width - 1.0f, win_pos.y + height),
                to_imu32(tokens_.border_default), 1.0f);

    const float inner_w = ImGui::GetContentRegionAvail().x;
    const float line_h = ImGui::GetTextLineHeight();
    const float frame_h = ImGui::GetFrameHeight();
    const float btn_h = std::max(std::round(26.0f * s), frame_h);
    const float item_sp_y = ImGui::GetStyle().ItemSpacing.y;
    // Seven studio buttons, appearance, zoom and the CLI locator.
    const float footer_h = line_h + 9 * btn_h + std::max(line_h, frame_h) +
                           2.0f + item_sp_y * 13.0f;
    const float nav_h = std::max(std::round(58.0f * s), height - footer_h - pad * 2.0f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##SidebarScroll", ImVec2(inner_w, nav_h), false);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemInnerSpacing);

    // Section 1: Workspace Categories
    if (fonts_.bold) ImGui::PushFont(fonts_.bold);
    ImGui::TextColored(to_imvec4(tokens_.text_muted), "WORKSPACE");
    if (fonts_.bold) ImGui::PopFont();

    const float row_h = std::max(std::round(32.0f * s), line_h + std::round(12.0f * s));
    const float row_rad = std::round(6.0f * s);
    const float cat_badge_font_px = 11.5f * s;
    const float cat_badge_px = std::round(6.0f * s);
    const float cat_badge_py = std::round(2.0f * s);

    for (std::size_t idx = 0; idx <= kGuiCategoryCount; ++idx) {
        const bool local = idx == 0;
        const auto cat = local ? GuiCategory::QuickStart : static_cast<GuiCategory>(idx - 1);
        const bool selected = local ? board_view_ :
            !board_view_ && search_query_.empty() && active_category_ == cat;
        const std::size_t mod_cnt = local ? 0 : state_.modified_count_in_category(cat);

        const ImVec2 row_pos = ImGui::GetCursorScreenPos();
        const float row_w = std::max(40.0f, ImGui::GetContentRegionAvail().x - 2.0f);
        char btn_id[48];
        std::snprintf(btn_id, sizeof(btn_id), "##CatRow_%zu", idx);
        if (ImGui::InvisibleButton(btn_id, ImVec2(row_w, row_h))) {
            if (!local) active_category_ = cat;
            board_view_ = local;
            search_query_.clear();
        }
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        if (selected) {
            rdl->AddRectFilled(row_pos, ImVec2(row_pos.x + row_w, row_pos.y + row_h),
                               to_imu32(tokens_.accent_subtle_bg), row_rad);
            rdl->AddRectFilled(ImVec2(row_pos.x, row_pos.y + std::round(5.0f * s)),
                               ImVec2(row_pos.x + std::max(3.0f, std::round(3.0f * s)),
                                      row_pos.y + row_h - std::round(5.0f * s)),
                               to_imu32(tokens_.accent_primary), std::round(2.0f * s));
        } else if (hovered) {
            rdl->AddRectFilled(row_pos, ImVec2(row_pos.x + row_w, row_pos.y + row_h),
                               to_imu32(tokens_.button_hover_bg, 0.65f), row_rad);
        }

        const ImU32 icon_col = to_imu32(selected ? tokens_.accent_subtle_fg : tokens_.text_secondary);
        const ImVec2 center(row_pos.x + std::round(17*s), row_pos.y + row_h * 0.5f);
        if (local) {
            rdl->AddRect({center.x - 7*s, center.y - 6*s}, {center.x + 7*s, center.y + 6*s}, icon_col, 2*s, 0, s);
            for (float dx : {-4.f, 0.f, 4.f})
                rdl->AddCircleFilled({center.x + dx*s, center.y - 2*s}, 1.2f*s, icon_col);
        } else draw_category_icon(rdl, cat, center, 6.2f * s, icon_col);

        float right_limit = row_pos.x + row_w - std::round(6.0f * s);
        if (mod_cnt > 0) {
            char badge[32];
            std::snprintf(badge, sizeof(badge), "%zu", mod_cnt);
            const ImVec2 bsz = measure_pill_badge(badge, fonts_.mono, cat_badge_font_px, cat_badge_px, cat_badge_py);
            const float bx = row_pos.x + row_w - bsz.x - std::round(6.0f * s);
            const float by = row_pos.y + std::round((row_h - bsz.y) * 0.5f);
            draw_pill_badge(rdl, ImVec2(bx, by), badge,
                            to_imu32(tokens_.accent_secondary_bg),
                            to_imu32(tokens_.accent_secondary_fg),
                            to_imu32(tokens_.accent_secondary, 0.45f),
                            fonts_.mono, cat_badge_font_px, cat_badge_px, cat_badge_py);
            right_limit = bx - std::round(4.0f * s);
        }

        const char* label = local ? "Local Board" : gui_category_label(cat);
        ImFont* label_font = selected && fonts_.bold ? fonts_.bold : fonts_.regular;
        const ImU32 text_col = to_imu32(selected ? tokens_.accent_subtle_fg : tokens_.text_primary);
        const ImVec2 ts = label_font ? label_font->CalcTextSizeA(label_font->FontSize, FLT_MAX, 0.0f, label)
                                     : ImGui::CalcTextSize(label);
        const float text_x = row_pos.x + std::round(32.0f * s);
        if (hovered && text_x + ts.x > right_limit) ImGui::SetTooltip("%s", label);
        rdl->PushClipRect(ImVec2(text_x, row_pos.y), ImVec2(std::max(text_x + 4.0f, right_limit), row_pos.y + row_h), true);
        if (label_font) {
            rdl->AddText(label_font, label_font->FontSize,
                         ImVec2(text_x, row_pos.y + (row_h - ts.y) * 0.5f), text_col, label);
        } else {
            rdl->AddText(ImVec2(text_x, row_pos.y + (row_h - ts.y) * 0.5f), text_col, label);
        }
        rdl->PopClipRect();
        if (local && board_view_) render_document();
        if (local && document_.path().extension() == ".kicad_pcb" && ImGui::Button("Design history"))
            history_.open = true;
        if (local && project_files_.draw(document_, schematic_.dirty())) {
            if (!document_.path().empty()) open_quick_board(gui_path_text(document_.path()));
            schematic_.reload_after_checkout();
        }
    }
    schematic_.render(tokens_);
    render_keymap_settings();

    ImGui::Separator();

    // Section 2: Quick Presets
    if (fonts_.bold) ImGui::PushFont(fonts_.bold);
    ImGui::TextColored(to_imvec4(tokens_.text_muted), "QUICK PRESETS");
    if (fonts_.bold) ImGui::PopFont();

    const float preset_btn_h = std::max(std::round(28.0f * s), frame_h);
    const float preset_btn_w = std::max(40.0f, ImGui::GetContentRegionAvail().x - 2.0f);
    for (const auto& preset : gui_presets()) {
        const bool is_active = (state_.active_preset() == preset.id);
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(is_active ? tokens_.card_elevated_bg : tokens_.card_bg));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(tokens_.button_hover_bg));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(is_active ? tokens_.accent_secondary : tokens_.border_subtle));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(is_active ? tokens_.text_primary : tokens_.text_secondary));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        const std::string btn = preset.title + "##Preset_" + preset.id;
        if (ImGui::Button(btn.c_str(), ImVec2(preset_btn_w, preset_btn_h))) {
            state_.apply_preset(preset.id);
            measurements_ = {};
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

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Footer: Order Check + Multi-Board Systems + Theme Switcher + UI Zoom + Router Binary
    ImGui::Separator();
    if (ImGui::Button("Order File Check...", ImVec2(inner_w, btn_h))) {
        open_order_check();
    }
    if (ImGui::Button("Multi-Board Systems...", ImVec2(inner_w, btn_h))) {
        open_systems_page();
    }
    if (ImGui::Button("Setup Wizard...", ImVec2(inner_w, btn_h))) {
        open_setup_wizard();
    }
    if (ImGui::Button("Studio Render...", ImVec2(inner_w, btn_h))) open_studio();
    if (ImGui::Button("Enclosure CAD...", ImVec2(inner_w, btn_h))) {
        open_enclosure_studio();
    }
    if (ImGui::Button("Fast Placement...", ImVec2(inner_w, btn_h))) {
        open_fast_placement();
    }

    if (ImGui::Button("Padstack Editor...", ImVec2(inner_w, btn_h))) padstack_panel_.open = true;
    // Theme mode segmented switch: Dark | Light | Auto
    {
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        ImGui::TextColored(to_imvec4(tokens_.text_muted), "APPEARANCE");
        if (fonts_.bold) ImGui::PopFont();

        const float bw = std::floor((inner_w - 2 * gap_sm) / 3.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, ImGui::GetStyle().ItemSpacing.y));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(4.0f * s), std::round(4.0f * s)));
        auto theme_btn = [&](const char* lbl, GuiThemeMode m, float w) {
            const bool active = (theme_mode_ == m);
            ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_bg));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(active ? tokens_.accent_subtle_bg : tokens_.button_hover_bg));
            ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(active ? tokens_.accent_subtle_fg : tokens_.text_secondary));
            ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(active ? tokens_.accent_primary : tokens_.border_default));
            if (ImGui::Button(lbl, ImVec2(w, btn_h))) set_theme_mode(m);
            ImGui::PopStyleColor(4);
        };
        theme_btn("Dark", GuiThemeMode::Dark, bw);
        ImGui::SameLine();
        theme_btn("Light", GuiThemeMode::Light, bw);
        ImGui::SameLine();
        theme_btn("Auto", GuiThemeMode::System, inner_w - bw * 2.0f - 2 * gap_sm);
        ImGui::PopStyleVar(2);
    }

    // Compact UI Zoom readout and reset control: ZOOM  [-] [100%] [+]
    {
        ImGui::AlignTextToFramePadding();
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        ImGui::TextColored(to_imvec4(tokens_.text_muted), "ZOOM");
        if (fonts_.bold) ImGui::PopFont();

        char pct_lbl[32];
        std::snprintf(pct_lbl, sizeof(pct_lbl), "%d%%##ZoomReset", gui_zoom_percent(ui_zoom_));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(7.0f * s), std::round(4.0f * s)));
        const float w_minus = calc_button_width("-##ZoomOut", std::round(24.0f * s));
        const float w_pct = calc_button_width(pct_lbl, std::round(50.0f * s));
        const float w_plus = calc_button_width("+##ZoomIn", std::round(24.0f * s));
        const float zoom_ctrl_w = w_minus + w_pct + w_plus + 2 * gap_sm;
        ImGui::SameLine(pad + inner_w - zoom_ctrl_w);

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, ImGui::GetStyle().ItemSpacing.y));
        const char* zoom_tip =
#ifdef __APPLE__
            "Zoom: Cmd/Ctrl+Scroll, Cmd/Ctrl+/-. Click the percentage to reset.";
#else
            "Zoom: Ctrl+Scroll, Ctrl+/-. Click the percentage to reset.";
#endif
        ImGui::BeginDisabled(ui_zoom_ <= kGuiZoomMin + 0.001f);
        if (ImGui::Button("-##ZoomOut", ImVec2(w_minus, btn_h))) step_ui_zoom(-1, true);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s", zoom_tip);
        }
        ImGui::SameLine();
        const bool zoomed = (gui_zoom_percent(ui_zoom_) != 100);
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(zoomed ? tokens_.accent_subtle_bg : tokens_.button_bg));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(zoomed ? tokens_.accent_subtle_fg : tokens_.text_secondary));
        if (ImGui::Button(pct_lbl, ImVec2(w_pct, btn_h))) reset_ui_zoom(true);
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s", zoom_tip);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(ui_zoom_ >= kGuiZoomMax - 0.001f);
        if (ImGui::Button("+##ZoomIn", ImVec2(w_plus, btn_h))) step_ui_zoom(+1, true);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s", zoom_tip);
        }
        ImGui::PopStyleVar(2);
    }

    {
        std::error_code ec;
        const bool bin_ok = !router_binary_.empty() && fs::is_regular_file(gui_path(router_binary_), ec);
        const std::string bin_name = router_binary_.empty() ? "hyperroute" : gui_path_text(gui_path(router_binary_).filename());
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(7.0f * s), std::round(3.0f * s)));
        const float locate_w = calc_button_width("Locate");
        const float text_max_w = std::max(40.0f, inner_w - locate_w - std::round(6.0f * s));
        const ImVec2 cli_pos = ImGui::GetCursorScreenPos();
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        const std::string cli_lbl = std::string("CLI: ") + bin_name + (bin_ok ? "" : gui_path(router_binary_).has_parent_path() ? " (missing)" : " (PATH)");
        cdl->PushClipRect(cli_pos, ImVec2(cli_pos.x + text_max_w, cli_pos.y + frame_h), true);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(to_imvec4(bin_ok ? tokens_.status_ok_fg : tokens_.status_warn_fg), "%s", cli_lbl.c_str());
        cdl->PopClipRect();
        ImGui::SameLine(pad + inner_w - locate_w);
        if (ImGui::Button("Locate", ImVec2(locate_w, 0.0f))) {
            std::string picked;
            if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Select hyperroute executable",
                                     "Executable (*.exe);;All Files (*.*)", router_binary_, picked)) {
                router_binary_ = picked;
                save_prefs_if_enabled();
            }
        }
        ImGui::PopStyleVar();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GuiApp::sync_tool_layer() {
    if (document_.tool() != GuiPcbTool::Select) {
        const auto& layer = document_.settings().layer;
        const auto it = std::ranges::find(pcb_.layers(), layer);
        pcb_.activate(it == pcb_.layers().end() ? 0 : static_cast<std::size_t>(it - pcb_.layers().begin()));
    }
}

void GuiApp::sync_document_view(bool reset) {
    commands_.close(ghost_);
    route_.reset();
    route_request_.corners.clear();
    route_status_.clear();
    trunk_ = {};
    hdi_preview_.reset();
    if (reset) {
        routing_ = trunk_mode_ = false;
        hdi_mode_ = 0;
#ifdef KR_HAS_CONCURRENT_LAN
        lan_peer_.reset();
        lan_host_.reset();
        lan_token_.clear();
#endif
    }
    board_hit_.reset();
    const auto snapshot = document_.snapshot();
    rule_preview_.reset();
    trace_load_.reset();
    load_item_ = nullptr;
    pcb_.load(snapshot, reset);
    if (reset) tdr_ = {};
    sync_tool_layer();
    board_search_.load(snapshot);
    const auto* obj = pcb_.selected();
    if (obj && document_.selection().empty()) inspector_.select(GuiInspector::record(pcb_, *obj), false);
    part_value_ = obj ? pcb_.board().footprints.at(obj->index).value : "";
    property_name_.clear();
    property_value_.clear();
    schematic_.set_board(&document_);
    matrix_.sync(document_);
    const auto path = gui_path_text(document_.path());
    if (opening_quick_board_) {
        // The file opener already built the matching Quick Start scene.
        return;
    }
    const auto file = gui_path_text(document_.path().filename());
    auto& scene = quick_view_.scene;
    if (!gui_load_quick_board_text(snapshot.design->board, "board.kicad_pcb", scene, quick_view_.preview_error)) return;
    scene.file_path = path;
    scene.file_name = file;
    quick_view_.filter.reset_for_scene(scene);
    if (state_.value("pcb_in").str_val != path) {
        state_.set_string("input", "");
        state_.set_string("output", "");
        state_.set_string("pcb_in", path);
        state_.set_string("pcb_out", gui_default_routed_pcb_path(path));
    }
    quick_view_.sync.synced_pcb_in = path;
    quick_view_.sync.auto_pcb_out = gui_default_routed_pcb_path(path);
    quick_view_.sync.load_failed = false;
    quick_view_.sync.load_error.clear();
    quick_view_.needs_fit = true;
    xray().sync(scene, state_.value("pcb_out").str_val);
    if (!gui_layer_grid_sync_from_quick_scene(scene, quick_view_.layer_grid.scene, layer_error_))
        quick_view_.layer_grid.scene = {};
    quick_view_.layer_grid.reset_view();
}

void GuiApp::document_action(const std::function<void()>& action, bool reset) {
    const auto revision = document_.revision();
    try {
        action();
        if (document_.revision() != revision) {
            sync_document_view(reset);
        }
        document_error_.clear();
    } catch (const std::exception& error) {
        if (reset || document_.revision() != revision) local_ai_.invalidate_board();
        if (document_.revision() != revision) pcb_ = {};
        document_error_ = error.what();
    }
}

void GuiApp::render_document() {
    const float s = ui_scale();
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(8 * s), std::round(5 * s)));
    const bool loaded = !document_.path().empty();
    const bool staged = document_.preview() != nullptr;
    const auto input_path = [this] {
        return fs::path(std::u8string(board_path_input_.begin(), board_path_input_.end()));
    };
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##BoardFile", "Board path (.hr or .kicad_pcb)", &board_path_input_);
    if (ImGui::Button("Browse")) {
        std::string picked;
        if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Select a board", "Board (*.kicad_pcb;*.hr)",
                                 board_path_input_, picked)) board_path_input_ = picked;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(staged || document_.dirty() || board_path_input_.empty());
    if (ImGui::Button("Open")) {
        if (desktop_.enabled) open_desktop_file(input_path());
        else document_action([&] { document_.open(input_path()); }, true);
    }
    ImGui::EndDisabled();
    if (!document_.path().empty()) {
        const auto path = document_.path().u8string();
        const auto file = document_.path().filename().u8string();
        ImGui::TextWrapped("%s", reinterpret_cast<const char*>(file.c_str()));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", reinterpret_cast<const char*>(path.c_str()));
        ImGui::Text("Rev %llu  |  %s", static_cast<unsigned long long>(document_.revision()),
                    document_.dirty() ? "Unsaved" : "Saved");
        if (ImGui::Button("Constraint Matrix")) matrix_.open(MatrixView::PCB);
        ImGui::Checkbox("Hazard Explorer", &hazards_.open);
        bool locked = document_.view_only();
        ImGui::BeginDisabled(runner_.is_running());
        if (ImGui::Checkbox("View Only", &locked))
            document_action([&] { document_.set_view_only(locked); });
        ImGui::EndDisabled();
        if (locked) ImGui::TextWrapped("%s", inspect::refusal);
#ifdef KR_HAS_CONCURRENT_LAN
        ImGui::BeginDisabled(bool(lan_peer_));
#endif
        history_panel_.controls(document_, schematic_.dirty(), [&](const auto& run) {
            const auto rev = document_.revision();
            document_action(run);
            auto& editor = schematic_.editor();
            if (rev != document_.revision() && (document_.can_restore() || document_.redo_repair()) &&
                !editor.dirty() && !editor.path().empty() && editor.path().parent_path() == document_.path().parent_path())
                document_action([&] { editor.open(editor.path()); });
        });
#ifdef KR_HAS_CONCURRENT_LAN
        ImGui::EndDisabled();
#endif
        ImGui::BeginDisabled(staged);
        const auto before_drops = document_.revision();
        ghost_.teardrop_dialog();
        if (document_.revision() != before_drops) sync_document_view(false);
        if (ImGui::Button("Save board")) document_action([&] { document_.save(); });
        if (ImGui::GetItemRectSize().x + gap + calc_button_width("Save As") <= ImGui::GetContentRegionAvail().x)
            ImGui::SameLine();
        ImGui::BeginDisabled(!loaded || board_path_input_.empty());
        if (ImGui::Button("Save As")) document_action([&] { document_.save_as(input_path()); });
        ImGui::EndDisabled();
        if (ImGui::Button(document_.dirty() ? "Discard edits and reload" : "Reload")) {
            document_action([&] { document_.open(document_.path()); }, true);
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        if (daily_.rotating()) ImGui::TextUnformatted("Rotation preview");
        else if (pcb_.value_pending()) {
            ImGui::TextWrapped("Check the part value in the inspector.");
        } else if (staged && rule_preview_) {
            ImGui::TextWrapped("Check the highlighted copper in the inspector.");
            if (ImGui::Button("Accept rules")) document_action([&] { document_.accept(); });
            ImGui::SameLine();
            if (ImGui::Button("Cancel rules")) {
                document_.cancel();
                rule_preview_.reset();
            }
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
    if (loaded) {
        const auto revision = document_.revision();
        daily_.board(document_, pcb_);
        if (document_.revision() != revision) document_action([&] { sync_document_view(false); });
    }
    if (!document_error_.empty()) ImGui::TextWrapped("%s", document_error_.c_str());
    ImGui::Separator();
    ImGui::PopStyleVar(2);
}

void GuiApp::render_board_search() {
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##BoardSearch",
            "Search board  |  cat:pin layer:F.Cu net:GND x:0mm..25mm y:0mil..500mil", &board_query_)) {
        BoardSearchQuery query;
        board_hit_.reset();
        pcb_.clear_selection();
        inspector_.select({}, false);
        query.text = board_query_;
        board_search_.search(std::move(query));
    }
    const auto revision = document_.revision();
    const auto page = board_search_.page(revision);
    if (!page) {
        ImGui::TextDisabled("Searching...");
    } else if (!page->error.empty()) {
        ImGui::TextWrapped("%s", page->error.c_str());
    } else if (board_query_.find_first_not_of(" \t\r\n") == std::string::npos) {
        ImGui::TextDisabled("Find parts, pins, nets, rules and coordinates. Combine filters as shown above.");
    } else if (page->result.hits.empty()) {
        ImGui::TextDisabled("No matches");
    } else {
        if (board_results_generation_ != page->result.query_generation) {
            board_results_generation_ = page->result.query_generation;
            ImGui::SetNextWindowScroll({0, 0});
        }
        ImGui::BeginChild("##BoardMatches");
        ImGui::PushID(static_cast<int>(board_results_generation_));
        const auto& hits = page->result.hits;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(hits.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto row = static_cast<std::size_t>(i);
                const auto& hit = hits[row];
                ImGui::PushID(i);
                ImGui::BeginDisabled(document_.preview() != nullptr);
                const auto label = std::string(board_object_kind_name(hit.kind)) + "  " + hit.label + "  " + hit.detail;
                if (ImGui::Selectable(label.c_str(), board_hit_ && board_hit_->object_key == hit.object_key)) {
                    board_hit_ = board_search_.select(*page, row, document_.revision());
                    if (board_hit_) focus_board_hit(*page->index);
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", hit.object_key.c_str());
                ImGui::PopID();
            }
        }
        ImGui::PopID();
        ImGui::EndChild();
    }
}

void GuiApp::focus_board_hit(const BoardSearchIndex& index) {
    const auto& hit = *board_hit_;
    const auto& target = hit.target;
    pcb_.clear_selection();
    std::optional<std::size_t> id;
    if (target.kind == BoardObjectKind::Part || target.kind == BoardObjectKind::Pin)
        id = pcb_.board().footprints.at(target.primary_index).top_level_index;
    if (target.kind == BoardObjectKind::Rule && target.has_position && target.primary_index < pcb_.board().zones.size())
        id = pcb_.board().zones[target.primary_index].top_level_index;
    inspector_.select(id, ImGui::GetIO().KeyShift);
    if (!target.has_position) return;
    const auto& item = index.items().at(hit.item_id);
    for (std::size_t i = 0; i < pcb_.layers().size(); ++i) {
        if (std::find(item.layers.begin(), item.layers.end(), pcb_.layers()[i]) != item.layers.end()) {
            if (!pcb_.visible(i)) pcb_.show(i, true);
            pcb_.activate(i);
            break;
        }
    }
    const auto& camera = pcb_.camera();
    pcb_.pan(camera.size * 0.5 - camera.screen(target.position_um));
}

// The nearest shape at a hit's coordinates can belong to a different object.
// Use native indices for parts, pins and keepouts, and the net on each shape.
bool GuiApp::matches_board_hit(const GuiPcbObject& obj) const {
    const auto& target = board_hit_->target;
    const auto& board = pcb_.board();
    switch (target.kind) {
    case BoardObjectKind::Part:
        return target.primary_index == obj.index && obj.kind == GuiPcbKind::Part;
    case BoardObjectKind::Pin:
        return obj.kind == GuiPcbKind::Pad && target.primary_index == obj.index &&
               target.secondary_index == obj.pad;
    case BoardObjectKind::Rule:
        return target.has_position && obj.kind == GuiPcbKind::Zone && target.primary_index == obj.index;
    case BoardObjectKind::Net: {
        const auto& name = board.nets[target.primary_index].name;
        switch (obj.kind) {
        case GuiPcbKind::Zone: return board.zones[obj.index].net_name == name;
        case GuiPcbKind::Segment: return board.segments[obj.index].net_name == name;
        case GuiPcbKind::Arc: return board.arcs[obj.index].net_name == name;
        case GuiPcbKind::Via: return board.vias[obj.index].net_name == name;
        case GuiPcbKind::Pad: return board.footprints[obj.index].pads[obj.pad].net_name == name;
        default: return false;
        }
    }
    case BoardObjectKind::AuditResult: return false;
    }
    return false;
}

void GuiApp::render_pcb(float width, float height) {
    tdr_.sync(pcb_, document_.revision(), state_.value("tdr_net").str_val, state_.value("xsignals").str_val);
    constexpr auto fixed = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    const float s = ui_scale();
    const float panel = std::min(width * 0.45f, std::clamp(width * 0.26f, 200.0f*s, 286.0f*s));
    const float center = width - panel - ImGui::GetStyle().ItemSpacing.x;
    const float search_h = ImGui::GetFrameHeightWithSpacing() + 2 * ImGui::GetTextLineHeightWithSpacing() + 26 * s;
    const float upper = std::max(std::min(search_h, height * 0.65f), std::floor(height * 0.24f));
    const float layers = std::floor(height * 0.46f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.card_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(14 * s), std::round(10 * s)));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(8 * s), std::round(5 * s)));
    ImGui::BeginGroup();
    ImGui::BeginChild("##Board3D", ImVec2(center, upper), ImGuiChildFlags_Borders, fixed);
    if (tdr_.si.focus) tdr_.si.cutout(quick_view_.scene);
    else if (!document_.path().empty()) render_board_search();
    else ImGui::TextColored(to_imvec4(tokens_.text_muted), "Open a board to search its contents");
    ImGui::EndChild();
    render_canvas(center, height - upper - ImGui::GetStyle().ItemSpacing.y);
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::BeginGroup();
    render_layers(panel, commands_.properties ? layers : height);
    if (commands_.properties) render_inspector(panel, height - layers - ImGui::GetStyle().ItemSpacing.y);
    ImGui::EndGroup();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void GuiApp::render_layers(float width, float height) {
    ImGui::BeginChild("##Layers", ImVec2(width, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemInnerSpacing);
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
            const bool selected = pcb_.selected() != nullptr;
            pcb_.show(i, shown);
            if (selected && !pcb_.selected()) inspector_.select({}, false);
            if (pcb_.value_pending() && !pcb_.can_edit_value()) {
                pcb_.cancel_value(document_);
                document_error_ = "The part is hidden. The inspector canceled the preview.";
            }
        }
        ImGui::SameLine();
        if (desktop_.enabled) {
            const auto swatch = GuiDesktop::color(keymap_.preset(), layers[i], i, to_imu32(tokens_.accent_primary));
            ImGui::ColorButton("##LayerColor", ImGui::ColorConvertU32ToFloat4(swatch),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop);
            ImGui::SameLine();
        }
        const bool affected = rule_preview_ && rule_preview_->impact().affected_layers.contains(layers[i]);
        if (affected) ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.accent_secondary_fg));
        if (ImGui::Selectable(layers[i].c_str(), i == pcb_.active(), 0, ImVec2(0, ImGui::GetFrameHeight())))
            pcb_.activate(i);
        if (affected) ImGui::PopStyleColor();
        if (previous != pcb_.active() && i == pcb_.active()) ImGui::SetScrollHereY();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (previous != pcb_.active() && document_.tool() != GuiPcbTool::Select &&
        document_.selection().empty() && !document_.preview()) {
        const auto layer = layers.at(pcb_.active());
        if (layer.ends_with(".Cu")) document_action([&] { inspector_.edit("Layer", layer); });
        else pcb_.activate(previous);
    }
}

#ifdef KR_HAS_CONCURRENT_LAN
namespace {
std::string token_text(const lan::Secret& key) {
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    for (auto byte : key) {
        text += digits[byte >> 4];
        text += digits[byte & 15];
    }
    return text;
}

lan::Secret parse_token(const std::string& text) {
    lan::Secret key{};
    if (text.size() != key.size() * 2) throw std::invalid_argument("Enter the 64 token digits.");
    auto digit = [](char c) {
        const auto n = std::string_view("0123456789abcdef").find(c);
        if (n == std::string_view::npos) throw std::invalid_argument("Check the token digits.");
        return n;
    };
    for (std::size_t i = 0; i < key.size(); ++i)
        key[i] = static_cast<unsigned char>(digit(text[2 * i]) * 16 + digit(text[2 * i + 1]));
    return key;
}

lan::Point cursor_nm(Vec2 p) { return {std::llround(p.x * 1000), std::llround(p.y * 1000)}; }
}  // namespace

void GuiApp::render_lan() {
    using namespace std::chrono_literals;
    if (ImGui::Button(lan_peer_ ? "LAN on" : "LAN")) lan_panel_ = true;
    auto apply = [&] {
        if (lan_peer_->apply(document_)) sync_document_view(false);
    };
    if (lan_peer_ && ImGui::GetTime() >= lan_next_ && !lan_paused_) {
        try {
            lan_peer_->sync(lan_cursor_, route_ ? route_->start().net : lan_net_);
            apply();
            lan_next_ = ImGui::GetTime() + 0.2;
        } catch (const std::exception& error) {
            lan_error_ = error.what();
            lan_paused_ = lan_panel_ = true;
        }
    }
    if (lan_peer_ && lan_inspect_ && !lan_paused_) {
        ImGui::SetNextWindowSize(ImVec2(820, 600), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Shared project", &lan_inspect_, ImGuiWindowFlags_NoSavedSettings)) {
            try {
                const auto& view = lan_peer_->view();
                if (lan_digest_ != view.project_sha256) {
                    const auto& design = *view.project;
                    schematic::Viewer viewer;
                    viewer.open_memory(design.root_sheet, design.sheets);
                    lan_probe_.open(viewer, document_);
                    auto rules = parse_kicad_project_rules(design.project.value_or("{}"));
                    if (design.rules) rules.custom_rules = parse_kicad_dru_rules(*design.rules);
                    GuiConstraintMatrix matrix(lan_probe_.pcb().board(), rules);
                    lan_table_ = matrix.table(false) + matrix.table(true);
                    lan_digest_ = view.project_sha256;
                }
                if (ImGui::CollapsingHeader("Constraint Matrix")) ImGui::TextUnformatted(lan_table_.c_str());
                draw_cross_probe(lan_probe_, tokens_);
            } catch (const std::exception& error) {
                ImGui::TextWrapped("%s", error.what());
            }
        }
        ImGui::End();
    }
    if (!lan_panel_) return;
    ImGui::SetNextWindowSize(ImVec2(430, 420), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Co-routing", &lan_panel_, ImGuiWindowFlags_NoSavedSettings)) {
        try {
            if (!lan_peer_) {
                ImGui::TextWrapped("Open the same board and rules at each seat. Use a trusted local network.");
                ImGui::Checkbox("Share sheets and rules", &lan_unified_);
                ImGui::InputText("IPv4", &lan_address_);
                ImGui::InputInt("Port", &lan_port_);
                ImGui::InputText("Token", &lan_token_, ImGuiInputTextFlags_Password);
                ImGui::BeginDisabled(document_.path().empty() || document_.preview());
                const bool host = ImGui::Button("Host");
                ImGui::SameLine();
                const bool join = ImGui::Button("Join");
                ImGui::EndDisabled();
                if (host || join) {
                    if (lan_unified_) {
                        if (schematic_.dirty()) throw std::logic_error("Save the schematic first.");
                        document_.attach_schematic();
                    }
                    auto initial = document_.snapshot();
                    if (!lan_unified_ && !initial.design->sheets.empty())
                        throw std::logic_error("Reopen the board for a board-only session.");
                    lan_inspect_ = false;
                    lan_digest_.clear();
                    lan_scope_ = initial.design->root_sheet;
                    lan_action_ = 0;
                    std::unique_ptr<lan::Host> server;
                    lan::Secret key;
                    if (host) {
                        server = std::make_unique<lan::Host>(initial, lan_unified_ ? 4 : 1);
                        lan_port_ = server->listen(lan_address_);
                        key = server->invite("Host", 8h);
                    } else {
                        if (lan_port_ < 1 || lan_port_ > 65535) throw std::invalid_argument("Check the port.");
                        key = parse_token(lan_token_);
                    }
                    auto peer = std::make_unique<lan::Peer>(initial, key, static_cast<std::uint16_t>(lan_port_),
                                                            lan_address_, lan_unified_ ? 4 : 1);
                    peer->sync();
                    lan_peer_ = std::move(peer);
                    lan_host_ = std::move(server);
                    lan_token_.clear();
                    lan_error_.clear();
                    lan_paused_ = false;
                    route_pair_ = route_request_.arc = false;
                    route_mode_ = 0;
                    hdi_mode_ = 0;
                    hdi_preview_.reset();
                    sync_document_view(false);
                    apply();
                }
            } else {
                ImGui::Text("%s  Port %d", lan_address_.c_str(), lan_port_);
                if (lan_host_) {
                    ImGui::InputText("Engineer", &lan_name_);
                    if (ImGui::Button("Create token")) lan_token_ = token_text(lan_host_->invite(lan_name_, 8h));
                    if (!lan_token_.empty())
                        ImGui::InputText("Private token", &lan_token_, ImGuiInputTextFlags_ReadOnly);
                }
                if (lan_paused_ && ImGui::Button("Retry")) lan_paused_ = false;
                ImGui::InputText("Net", &lan_net_);
                ImGui::InputText("Part", &lan_part_);
                ImGui::Checkbox("Lock an area", &lan_area_);
                if (lan_area_) ImGui::InputInt4("Corners (mm)", lan_corners_);
                const auto& view = lan_peer_->view();
                const bool shared = !view.project->sheets.empty();
                if (shared) {
                    ImGui::TextWrapped("Project SHA-256 %s", view.project_sha256.c_str());
                    ImGui::Checkbox("View shared project", &lan_inspect_);
                    constexpr const char* actions[] = {"Route", "Symbol value", "Rename net", "Pin label",
                                                       "Delete label", "Sheet name", "Matrix", "Placement"};
                    if (ImGui::BeginCombo("Edit", actions[lan_action_])) {
                        for (int i = 0; i < IM_ARRAYSIZE(actions); ++i)
                            if (ImGui::Selectable(actions[i], i == lan_action_)) {
                                lan_action_ = i;
                                lan_scope_ = i == 6 ? "Default" : view.project->root_sheet;
                                lan_target_.clear();
                                lan_value_.clear();
                            }
                        ImGui::EndCombo();
                    }
                    if (lan_action_ == 7) ImGui::InputInt2("Position (um)", lan_xy_);
                    else if (lan_action_) {
                        const bool rule = lan_action_ == 6;
                        ImGui::InputText(rule ? "Net class" : "Sheet", &lan_scope_);
                        ImGui::InputText(rule ? "Field" : "Object", &lan_target_);
                        if (rule) ImGui::InputInt("Limit (um)", &lan_um_);
                        else if (lan_action_ != 4) ImGui::InputText("New value", &lan_value_);
                    }
                }
                ImGui::BeginDisabled(lan_paused_);
                const bool lock = ImGui::Button("Lock for 60 s");
                ImGui::SameLine();
                const bool release = ImGui::Button("Release");
                const bool send = shared && lan_action_ && ImGui::Button("Submit edit");
                ImGui::InputInt("Revision", &lan_undo_);
                const bool undo = ImGui::Button(shared ? "Undo my edit" : "Undo my route");
                ImGui::EndDisabled();
                ImGui::SameLine();
                const bool leave = ImGui::Button("Leave");
                for (const auto& [actor, seat] : view.seats)
                    ImGui::TextWrapped("%s  %s  |  Lock %s %s %s %s %s", actor.c_str(), seat.selection.c_str(),
                                       seat.lease.net.c_str(), seat.lease.component.c_str(), seat.lease.region ? "Area" : "",
                                       seat.lease.sheet.c_str(), seat.lease.net_class.c_str());
                if (lock) {
                    lan::Lease lease{lan_net_, lan_part_, {}};
                    if (lan_area_) {
                        auto corner = [&](int i) -> lan::Point {
                            return {lan_corners_[i] * 1000000LL, lan_corners_[i + 1] * 1000000LL};
                        };
                        lease.region = {corner(0), corner(2)};
                    }
                    if (shared && lan_action_ > 0 && lan_action_ < 7) {
                        lease = {};
                        (lan_action_ == 6 ? lease.net_class : lease.sheet) = lan_scope_;
                    }
                    lan_error_ = lan_peer_->acquire(lease, 60s) ? "" : "The lock is not available.";
                }
                if (release) lan_peer_->release();
                if ((send || undo) && lan_peer_->apply(document_))
                    throw std::logic_error("Check the new revision.");
                if (send) {
                    lan::ProjectEdit edit{static_cast<lan::Change>(lan_action_ - 1), lan_scope_, lan_target_, lan_value_};
                    if (edit.kind == lan::Change::Rule) {
                        edit.value.clear();
                        edit.microns = static_cast<unsigned>(std::max(0, lan_um_));
                    } else if (edit.kind == lan::Change::Place) {
                        edit.scope = lan_part_;
                        edit.target.clear();
                        edit.value.clear();
                        edit.position = {lan_xy_[0] * 1000LL, lan_xy_[1] * 1000LL};
                    }
                    lan_error_ = lan_peer_->edit(view.revision(), edit) ? "" : lan_peer_->conflict();
                }
                if (undo) {
                    lan_error_ = lan_undo_ > 0 && lan_peer_->undo(view.revision(), lan_undo_)
                        ? "" : lan_peer_->conflict().empty() ? "Check the owner, lock and revision." : lan_peer_->conflict();
                }
                if (lock || release || undo || send) apply();
                for (const auto& e : view.log)
                    ImGui::Text("%d  %s  %s", int(e.revision), e.actor.c_str(), lan::describe(e).c_str());
                if (leave) {
                    lan_peer_.reset();
                    lan_host_.reset();
                    lan_token_.clear();
                    lan_error_.clear();
                    lan_panel_ = false;
                    route_.reset();
                    route_request_.corners.clear();
                }
            }
        } catch (const std::exception& error) {
            lan_error_ = error.what();
        }
        if (!lan_error_.empty()) ImGui::TextWrapped("%s", lan_error_.c_str());
    }
    ImGui::End();
}

void GuiApp::publish_route(const KiCadEditSet& edit) {
    if (lan_paused_ || edit.add_segments.empty() || !edit.remove_top_level_indices.empty() || !edit.add_arcs.empty())
        throw std::invalid_argument("Use a new path. Keep all existing tracks.");
    const auto& first = edit.add_segments.front();
    lan::Route proposal{first.net_name, first.layer, {cursor_nm(first.start_um)}};
    for (const auto& s : edit.add_segments) proposal.path.push_back(cursor_nm(s.end_um));
    // A local document change must stop the request before it reaches the host.
    if (lan_peer_->apply(document_)) throw std::logic_error("Start the route again.");
    const bool accepted = lan_peer_->submit(lan_peer_->view().revision(), proposal);
    lan_peer_->apply(document_);
    if (!accepted) {
        lan_error_ = lan_peer_->conflict().empty() ? "Check the lock, revision and clearance." : lan_peer_->conflict();
        lan_panel_ = true;
    }
}
#endif

void detail::draw_route_timing(ImDrawList& draw, ImVec2 origin, const GuiThemeTokens& tokens,
                               const RouteTimingHud& hud) {
    const float h = ImGui::GetTextLineHeight();
    const float x = origin.x + h;
    float y = origin.y + h;
    const float width = 19 * h;
    draw.AddRectFilled({x - h / 2, y - h / 2}, {x + width + h / 2, y + 8 * h},
                       to_imu32(tokens.card_bg), tokens.radius_card);
    auto row = [&](const char* label, const std::optional<TimingMeter>& reading) {
        const auto state = reading ? reading->color : TimingColor::Unavailable;
        const auto color = to_imu32(state == TimingColor::Green ? tokens.status_ok_fg :
                                    state == TimingColor::Yellow ? tokens.status_warn_fg :
                                    state == TimingColor::Red ? tokens.status_error_fg : tokens.text_muted);
        std::ostringstream text;
        text.precision(4);
        text << label << "  ";
        if (reading) {
            text << reading->used;
            if (state != TimingColor::Unavailable) text << " / " << reading->limit;
            text << (reading->unit == TimingUnit::Picoseconds ? " ps" : " um");
        }
        text << (state == TimingColor::Green ? "  OK" : state == TimingColor::Yellow ? "  Near" :
                 state == TimingColor::Red ? "  Over" : "  Unavailable");
        draw.AddText({x, y}, color, text.str().c_str());
        draw.AddRectFilled({x, y + 1.2f * h}, {x + width, y + 1.5f * h}, to_imu32(tokens.text_muted, 0.25f));
        if (reading && state != TimingColor::Unavailable) {
            const double fraction = reading->used > reading->limit ? 1 :
                                    reading->used == 0 ? 0 : reading->used / reading->limit;
            draw.AddRectFilled({x, y + 1.2f * h}, {x + std::max(h * 0.3f, width * float(fraction)), y + 1.5f * h}, color);
        }
        y += 2 * h;
    };
    row("Delay", hud.delay);
    row("Group error", hud.relative);
    row("Static skew", hud.static_phase);
    row("Window skew", hud.dynamic_phase);
}

void GuiApp::render_canvas(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.canvas_bg));
    ImGui::BeginChild("##Board2D", ImVec2(width, height), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (desktop_.enabled) {
        const float rows = trunk_mode_ ? 4.f : routing_ ? 2.f : 1.f;
        const float tools_height = rows * ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ScrollbarSize;
        ImGui::BeginChild("##BoardTools", {0, std::min(tools_height, height * .45f)}, 0,
                          ImGuiWindowFlags_HorizontalScrollbar);
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("2D");
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    if (ImGui::Button("Fit")) pcb_.fit();
    const double degrees = angle_control(pcb_.camera().theta_deg);
    if (degrees != pcb_.camera().theta_deg) pcb_.rotate_to(degrees);
#ifdef KR_HAS_CONCURRENT_LAN
    ImGui::SameLine();
    render_lan();
#endif
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::BeginDisabled(document_.path().empty() || document_.preview());
    constexpr const char* tools[] = {"Select", "Route", "Pair", "Via", "Place"};
    int tool = static_cast<int>(document_.tool());
    ImGui::SetNextItemWidth(6 * ImGui::GetFontSize());
    if (ImGui::Combo("##PcbTool", &tool, tools, IM_ARRAYSIZE(tools))) {
        document_.activate(static_cast<GuiPcbTool>(tool));
        sync_tool_layer();
        pcb_.clear_selection();
        board_hit_.reset();
        commands_.properties = true;
    }
    if (!desktop_.enabled) {
        ImGui::SameLine();
        ImGui::Checkbox("Properties", &commands_.properties);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shift-click to select more objects. Press Enter to apply a field.");
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::BeginDisabled(document_.path().empty() || document_.preview() || document_.view_only());
    const bool single = ImGui::Checkbox("Route", &routing_);
    if (single) trunk_mode_ = false;
    ImGui::SameLine();
    const bool bundle = ImGui::Checkbox("Trunk", &trunk_mode_);
    if (bundle) routing_ = false;
    if (single || bundle || ImGui::IsKeyPressed(ImGuiKey_Escape) || document_.preview() || document_.view_only()) {
        trunk_ = {};
        route_.reset();
        hdi_preview_.reset();
        route_request_.corners.clear();
        route_status_.clear();
        if (document_.preview() || document_.view_only() || (hdi_mode_ && ImGui::IsKeyPressed(ImGuiKey_Escape)))
            routing_ = trunk_mode_ = false;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    auto& lasso = local_ai_.lasso();
    if (ImGui::Button("Lasso")) lasso.arm();
    ImGui::SameLine();
    if (ImGui::Checkbox("Thermal", &thermal_lasso_)) lasso.arm();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag to solve the board and inspect cells at or above 85 C.");
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    if (tdr_.view || tdr_.worker.valid() || !tdr_.overlay_error.empty()) tdr_.toolbar();
    else ImGui::TextDisabled("0 resets angle  /  Shift + drag measures");
    if (routing_) {
#ifdef KR_HAS_CONCURRENT_LAN
        ImGui::BeginDisabled(bool(lan_peer_));
#endif
        ImGui::SetNextItemWidth(135 * ui_scale());
        if (ImGui::Combo("##RouteTool", &hdi_mode_, "Track\0HDI Auto\0HDI Stack\0HDI Stagger\0VIPPO\0HDI Pair\0")) {
            route_.reset();
            hdi_preview_.reset();
            route_request_.corners.clear();
            route_status_.clear();
        }
#ifdef KR_HAS_CONCURRENT_LAN
        ImGui::EndDisabled();
#endif
        ImGui::SameLine();
    }
    if (routing_ && hdi_mode_) {
        const auto layers = pcb_.board().copper_layer_names();
        if (hdi_to_ == pcb_.active()) hdi_to_ = pcb_.active() == 0 ? 1 : 0;
        ImGui::SetNextItemWidth(110 * ui_scale());
        if (ImGui::BeginCombo("To layer", hdi_to_ < layers.size() ? layers[hdi_to_].c_str() : "Select")) {
            for (std::size_t i = 0; i < layers.size(); ++i)
                if (i != pcb_.active() && ImGui::Selectable(layers[i].c_str(), hdi_to_ == i)) hdi_to_ = i;
            ImGui::EndCombo();
        }
        ImGui::TextUnformatted(route_status_.empty() ? "Point to a contact. Click to place all vias." : route_status_.c_str());
    } else if (routing_) {
#ifdef KR_HAS_CONCURRENT_LAN
        ImGui::BeginDisabled(bool(lan_peer_));
#endif
        ImGui::SetNextItemWidth(150 * ui_scale());
        ImGui::Combo("##RouteMode", &route_mode_, "Walkaround\0Hug and Push\0Push and Shove\0");
        route_request_.mode = static_cast<PnsMode>(route_mode_);
        ImGui::SameLine();
        ImGui::Checkbox("Gloss", &route_request_.gloss);
        ImGui::SameLine();
        ImGui::BeginDisabled(route_.has_value());
        if (ImGui::Checkbox("Pair", &route_pair_) && route_pair_) route_request_.arc = false;
        ImGui::SameLine();
        if (ImGui::Checkbox("Arc", &route_request_.arc) && route_request_.arc) route_pair_ = false;
        ImGui::EndDisabled();
#ifdef KR_HAS_CONCURRENT_LAN
        ImGui::EndDisabled();
#endif
        ImGui::SameLine();
        ImGui::TextUnformatted(route_status_.empty() ? "Select a pad, via or track end. Esc cancels." : route_status_.c_str());
    } else if (trunk_mode_) {
        const bool visible = pcb_.active() < pcb_.layers().size() && pcb_.visible(pcb_.active());
        if (!visible || trunk_.layer != pcb_.layers()[pcb_.active()]) {
            if (!trunk_.sketch || trunk_.trunks.empty() || !visible) trunk_ = {};
            if (visible) trunk_.layer = pcb_.layers()[pcb_.active()];
        }
        ImGui::Text("%d nets", int(trunk_.starts.size()));
        ImGui::SameLine();
        ImGui::BeginDisabled(!trunk_.router.ghost().empty());
        if (ImGui::Checkbox("Sketch", &trunk_.sketch)) {
            trunk_.trunks.clear();
            trunk_.error.clear();
        }
        ImGui::EndDisabled();
        if (trunk_.sketch && trunk_.router.ghost().empty()) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(75 * ui_scale());
            ImGui::InputDouble("Width (mm)", &trunk_.width_mm, 0, 0, "%.3f");
        }
        if (trunk_.sketch && !trunk_.trunks.empty() && trunk_.router.ghost().empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Preview sketch")) {
                try {
                    trunk_.error.clear();
                    trunk_.router.preview_sketch(document_.snapshot(), trunk_.starts, trunk_.trunks);
                } catch (const std::exception& e) {
                    trunk_.error = e.what();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove last")) {
                trunk_.trunks.pop_back();
                trunk_.error.clear();
            }
        }
        if (!trunk_.router.ghost().empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Apply trunk")) document_action([&] { trunk_.router.commit(document_); });
            ImGui::SameLine();
            if (ImGui::Button("Reject")) trunk_.router.reject();
        }
        if (!visible) ImGui::TextUnformatted("Show a signal layer.");
        else if (!trunk_.error.empty()) ImGui::TextUnformatted(trunk_.error.c_str());
        else if (!trunk_.router.ghost().empty()) ImGui::TextUnformatted("Check the proposed tracks. Esc cancels.");
        else if (trunk_.sketch) ImGui::TextUnformatted("Select sources. Draw the root, then branches. Leave space at each end.");
        else ImGui::TextUnformatted("Click source contacts. Drag to the target front. Esc clears.");
    }
    if (desktop_.enabled) ImGui::EndChild();
    const auto origin = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    if (size.x > 0 && size.y > 0) pcb_.resize({size.x, size.y});
    if (document_.path().empty()) ImGui::TextWrapped("Open a local board to inspect it.");
    else if (pcb_.draw_order().empty()) ImGui::TextWrapped("No visible board objects.");
    else if (size.x > 0 && size.y > 0) {
        local_ai_.focus_after_resize(pcb_);
        const auto& io = ImGui::GetIO();
        const Vec2 pixel{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
        ImGui::InvisibleButton("##Canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
        if (reset_view_angle()) pcb_.rotate_to(0);
        if (ImGui::IsItemHovered() && io.MouseWheel && !ImGui::IsAnyItemActive())
            pcb_.zoom(pixel, io.MouseWheel);
        if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
            ImGui::IsMouseDragging(ImGuiMouseButton_Right) ||
            (ImGui::IsKeyDown(ImGuiKey_Space) && ImGui::IsMouseDragging(ImGuiMouseButton_Left))))
            pcb_.pan({io.MouseDelta.x, io.MouseDelta.y});
        const bool on_canvas = ImGui::IsItemHovered();
        const bool canvas_clicked = ImGui::IsItemClicked();
        const auto view = thermal_lasso_ ? ai_vlm::ViewKind::ThermalIR : ai_vlm::ViewKind::Copper2D;
        const bool route_hover = routing_ && !lasso.owns(view) && !commands_.open() && on_canvas && !ImGui::IsKeyDown(ImGuiKey_Space);
        const bool route_click = route_hover && canvas_clicked;
        const bool shift_click = io.KeyShift && on_canvas && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
            std::hypot(io.MousePos.x - io.MouseClickedPos[0].x, io.MousePos.y - io.MouseClickedPos[0].y) < 4.f;
        const bool pick = !routing_ && !trunk_mode_ && !lasso.owns(view) && !commands_.open() && !ImGui::IsKeyDown(ImGuiKey_Space) &&
            !pcb_.value_pending() && ((!io.KeyShift && canvas_clicked) || shift_click);
        if (pick) {
            board_hit_.reset();
            pcb_.pick(pixel, desktop_.filter);
            select_canvas_object(io.KeyShift);
        }

        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
        if (desktop_.grid) draw_grid(*draw, origin, pcb_.camera(), 1000, to_imu32(tokens_.border_subtle));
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
        if (on_canvas && !lasso.owns(view)) {
            if (auto id = pcb_.hover(pixel, desktop_.filter)) {
                const auto& item = pcb_.object(*id);
                const auto text = local_ai_.explain(pcb_, item, selected, load_item_ == &item ? trace_load_ : std::nullopt);
                if (!text.empty()) ImGui::SetTooltip("%s", text.c_str());
            }
        }
        for (auto id : pcb_.draw_order()) {
            const auto& obj = pcb_.object(id);
            const auto& s = obj.shape;
            const bool active = pcb_.visible(pcb_.active()) &&
                std::find(obj.layers.begin(), obj.layers.end(), pcb_.active()) != obj.layers.end();
            const auto record = GuiInspector::record(pcb_, obj);
            const bool chosen = (board_hit_ && matches_board_hit(obj)) ||
                                (record && document_.selection().contains(*record)) ||
                                (selected && obj.kind == selected->kind && obj.index == selected->index && obj.pad == selected->pad);
            const bool affected = rule_preview_ && rule_preview_->highlights(pcb_.board(), obj);
            const bool match = matrix_.highlights(pcb_, obj);
            auto color = to_imu32(affected || match ? tokens_.status_warn_border : chosen ? tokens_.accent_secondary_fg :
                                  active ? tokens_.accent_primary : tokens_.text_muted);
            if (desktop_.enabled && !affected && !match && !chosen) {
                for (auto layer : obj.layers) {
                    if (!pcb_.visible(layer) || (active && layer != pcb_.active())) continue;
                    color = GuiDesktop::color(keymap_.preset(), pcb_.layers()[layer], layer, color);
                    break;
                }
            }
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
            if (matrix_.violation(pcb_, obj)) {
                const auto box = s.bbox();
                draw->AddCircle(point({(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2}), 10,
                                to_imu32(tokens_.status_error_border), 0, 2);
            }
            if (affected && rule_preview_->impact().newly_flagged_drc_items.contains(
                    std::string(rule_object_id(pcb_.board(), obj)))) {
                const auto bounds = s.bbox();
                const auto center = point({(bounds.x0 + bounds.x1) / 2, (bounds.y0 + bounds.y1) / 2});
                draw->AddCircle(center, 9, to_imu32(tokens_.status_error_border), 0, 2);
                if (on_canvas && std::hypot(center.x - io.MousePos.x, center.y - io.MousePos.y) <= 9) {
                    const auto why = local_ai_.explain(pcb_, obj);
                    std::string report;
                    for (const auto& marker : rule_preview_->added())
                        if (marker.objects.contains(std::string(rule_object_id(pcb_.board(), obj))))
                            report += marker.description + "\n";
                    ImGui::SetTooltip("%s%s", report.c_str(), why.c_str());
                }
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
        if (document_.tool() != GuiPcbTool::Select && document_.selection().empty() && ImGui::IsItemHovered()) {
            const auto& settings = document_.settings();
            const auto world = pcb_.camera().world(pixel);
            const double step = settings.grid_nm / 1000.0;
            const auto p = point({std::round(world.x / step) * step, std::round(world.y / step) * step});
            const auto ink = to_imu32(tokens_.accent_secondary_fg);
            const float scale = static_cast<float>(pcb_.camera().scale / 1000);
            if (document_.tool() == GuiPcbTool::Via) {
                draw->AddCircle(p, scale * settings.diameter_nm / 2, ink);
                draw->AddCircle(p, scale * settings.drill_nm / 2, ink);
                draw->AddText({p.x + scale * settings.diameter_nm / 2 + 4, p.y}, ink, settings.via.c_str());
            } else {
                const bool pair = document_.tool() == GuiPcbTool::Pair;
                const float radius = document_.tool() == GuiPcbTool::Place ? 4 : scale * settings.width_nm / 2;
                const float offset = pair ? radius + scale * settings.gap_nm / 2 : 0;
                draw->AddCircle({p.x, p.y-offset}, radius, ink);
                if (pair) draw->AddCircle({p.x, p.y+offset}, radius, ink);
                if (document_.tool() != GuiPcbTool::Place)
                    draw->AddText({p.x + radius + 4, p.y}, ink, settings.angle.c_str());
            }
        }
        if (board_hit_ && board_hit_->target.has_position) {
            draw->AddCircle(point(board_hit_->target.position_um), 10,
                            to_imu32(tokens_.accent_secondary_fg), 0, 2);
        }
        draw_ruler(*draw, origin, pcb_.camera(), 1000);
        tdr_.canvas(pcb_, origin, pick, pixel);
        if (!ghost_.browsing()) ghost_.overlay(pcb_, {origin.x, origin.y}, active_theme_id_);
        const bool was_open = commands_.open();
        const bool applied = !lasso.owns(view) && !document_.view_only() && !document_.preview() &&
            commands_.pcb(ghost_, pcb_, board_hit_, origin, active_theme_id_);
        if (!was_open && commands_.open() && commands_.radial() && !board_hit_) select_canvas_object(false);
        if (trunk_mode_ && !trunk_.layer.empty()) {
            auto& stroke = trunk_.stroke;
            const auto cursor = pcb_.camera().world(pixel);
            const auto color = to_imu32(tokens_.accent_secondary_fg);
            if (lasso.owns(view) || commands_.open() || ImGui::IsKeyDown(ImGuiKey_Space)) stroke.clear();
            else if (canvas_clicked && trunk_.router.ghost().empty()) {
                stroke = {cursor};
                trunk_.error.clear();
            }
            if (!stroke.empty()) {
                if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
                    norm(cursor - stroke.back()) * pcb_.camera().scale >= 2) stroke.push_back(cursor);
                for (std::size_t i = 1; i < stroke.size(); ++i)
                    draw->AddLine(point(stroke[i - 1]), point(stroke[i]), color, 2);
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    if (on_canvas && stroke.size() == 1 && trunk_.trunks.empty()) {
                        if (auto hit = route_anchor(pcb_.board(), trunk_.layer, cursor, 10 / pcb_.camera().scale)) {
                            if (!std::erase_if(trunk_.starts, [&](const auto& a) { return a.net == hit->net; }))
                                trunk_.starts.push_back(*hit);
                        }
                    } else if (on_canvas && stroke.size() > 1 && trunk_.sketch) {
                        int parent = -1;
                        double best = 0;
                        for (int i = 0; i < static_cast<int>(trunk_.trunks.size()); ++i) {
                            const double d = norm(stroke.front() - trunk_.trunks[i].guide.back());
                            if (parent < 0 || d < best) {
                                parent = i;
                                best = d;
                            }
                        }
                        if (parent >= 0 && best * pcb_.camera().scale < 5)
                            stroke.front() = trunk_.trunks[parent].guide.back();
                        if (valid_length_um(trunk_.width_mm * 1000)) {
                            const auto width_nm = std::llround(trunk_.width_mm * 1'000'000);
                            trunk_.trunks.push_back({parent, trunk_.layer, stroke, width_nm});
                        } else trunk_.error = "Enter a valid width in mm.";
                    } else if (on_canvas && stroke.size() > 1) {
                        stroke.push_back(cursor);
                        try {
                            trunk_.router.preview(document_.snapshot(), trunk_.layer, trunk_.starts, stroke);
                        } catch (const std::exception& e) {
                            trunk_.error = e.what();
                        }
                    }
                    stroke.clear();
                }
            }
            for (const auto& a : trunk_.starts) draw->AddCircle(point(a.point), 5, color, 0, 2);
            if (trunk_.router.ghost().empty()) {
                for (const auto& t : trunk_.trunks) {
                    for (std::size_t i = 1; i < t.guide.size(); ++i)
                        draw->AddLine(point(t.guide[i - 1]), point(t.guide[i]), color, 2);
                    draw->AddCircleFilled(point(t.guide.back()), 4, color);
                    if (t.parent >= 0)
                        draw->AddLine(point(trunk_.trunks[t.parent].guide.back()), point(t.guide.front()), color);
                }
            }
            for (const auto& v : trunk_.router.ghost_vias())
                draw->AddCircle(point(v.position_um), float(v.size_um * pcb_.camera().scale / 2), color, 0, 2);
            for (const auto& s : trunk_.router.ghost())
                capsule(Shape::capsule(s.start_um, s.end_um, s.width_um / 2),
                        to_imu32(tokens_.accent_secondary_fg, 0.6f));
        }
#ifdef KR_HAS_CONCURRENT_LAN
        if (lan_peer_) {
            if (ImGui::IsItemHovered()) lan_cursor_ = cursor_nm(pcb_.camera().world(pixel));
            for (const auto& [actor, seat] : lan_peer_->view().seats) {
                auto marker = point({seat.cursor.x / 1000., seat.cursor.y / 1000.});
                draw->AddCircle(marker, 5, to_imu32(tokens_.accent_secondary_fg), 0, 2);
                marker.x += 7;
                draw->AddText(marker, to_imu32(tokens_.accent_secondary_fg), actor.c_str());
            }
        }
#endif
        if (routing_ && pcb_.active() < pcb_.layers().size()) {
            const auto& layer = pcb_.layers()[pcb_.active()];
            const auto cursor = pcb_.camera().world(pixel);
            const auto anchor = route_anchor(pcb_.board(), layer, cursor, 10 / pcb_.camera().scale,
                                             route_ && !hdi_mode_ ? route_->start().net : "");
            const auto target = anchor ? anchor->point : cursor;
            try {
                if (!pcb_.visible(pcb_.active())) throw std::invalid_argument("Show the active layer.");
                if (hdi_mode_ && route_hover && anchor) {
                    if (hdi_to_ >= pcb_.board().copper_layer_names().size())
                        throw std::invalid_argument("Select a destination layer.");
                    // Keep the checked edit while the cursor stays on the same contact.
                    if (!hdi_preview_ || hdi_preview_->from != pcb_.active() || hdi_preview_->to != hdi_to_ ||
                        !route_ || route_->start().net != anchor->net || norm(route_->start().point - target) >= kZeroGap) {
                        hdi_preview_.reset();
                        std::optional<ViaStructureKind> kind;
                        if (hdi_mode_ > 1) kind = static_cast<ViaStructureKind>(hdi_mode_ - 2);
                        const bool pair = kind == ViaStructureKind::DifferentialWithReturnVias;
                        route_.emplace(document_.snapshot(), *anchor, pair);
                        hdi_preview_ = HdiPreview{pcb_.active(), hdi_to_,
                                                  route_->preview_vias(layer, pcb_.layers()[hdi_to_], kind)};
                    }
                    const auto& stamp = hdi_preview_->stamp;
                    route_status_ = stamp.id + "  " + std::to_string(stamp.edits.add_vias.size()) + " vias";
                    const auto color = to_imu32(tokens_.accent_secondary_fg);
                    for (const auto& o : stamp.occupied) {
                        if (norm(o.a_um - o.b_um) > 0)
                            capsule(Shape::capsule(o.a_um, o.b_um, o.radius_um), color);
                        else {
                            capsule(Shape::circle(o.a_um, o.radius_um), color);
                            draw->AddCircle(point(o.a_um), static_cast<float>((o.radius_um + o.clearance_um) *
                                            pcb_.camera().scale), color);
                        }
                    }
                    if (route_click) document_action([&] {
                        const auto from = pcb_.active();
                        hdi_preview_.reset();
                        route_->commit(document_);
                        pcb_.activate(hdi_to_);
                        pcb_.show(hdi_to_, true);
                        hdi_to_ = from;
                    });
                } else if (hdi_mode_) {
                    hdi_preview_.reset();
                    route_.reset();
                    route_status_.clear();
                } else if (!route_ && route_click && anchor)
                    route_.emplace(document_.snapshot(), *anchor, route_pair_, 4);
                if (route_ && !hdi_mode_) {
                    const auto size_um = route_->dimensions(layer);
                    std::ostringstream status;
                    status << route_->start().net << "  " << layer << "  Width " << size_um.width_um << " um";
                    if (size_um.gap_um) status << "  Gap " << *size_um.gap_um << " um";
                    if (size_um.ohms) status << "  " << *size_um.ohms << " ohm";
                    route_status_ = status.str();
                    const auto start = route_->start().point;
                    const auto color = to_imu32(tokens_.accent_secondary_fg);
                    draw->AddCircle(point(start), 6, color, 0, 2);
                    if (route_hover && norm(target - start) > 0.001) {
                        if (route_request_.arc && route_request_.corners.empty()) {
                            route_status_ += "  Select the arc midpoint.";
                            if (route_click) route_request_.corners.push_back(cursor);
                        } else {
                            const auto& edit = route_->preview(layer, target, route_request_);
                            if (const auto* copper = route_->copper()) {
                                const auto tint = to_imu32(tokens_.accent_primary, 0.25f);
                                for (std::size_t i = 0; i < copper->fills().size(); ++i) {
                                    if (copper->board().zones[i].layer != layer) continue;
                                    for (const auto& island : copper->fills()[i].islands) {
                                        for (const auto& tile : island.tiles) {
                                            auto vertex = [&](std::size_t k) {
                                                return point({tile[k].x / 1000.0, tile[k].y / 1000.0});
                                            };
                                            draw->AddQuadFilled(vertex(0), vertex(1), vertex(2), vertex(3), tint);
                                        }
                                    }
                                }
                            }
                            auto paint = [&](const KiCadSegment& s) {
                                capsule(Shape::capsule(s.start_um, s.end_um, s.width_um / 2), color);
                            };
                            for (const auto& s : edit.add_segments) paint(s);
                            for (const auto& a : edit.add_arcs)
                                for (const auto& s : a.chords()) paint(s);
                            if (route_pair_) detail::draw_route_timing(*draw, origin, tokens_, route_->timing());
                            if (route_click && anchor)
                                document_action([&] {
#ifdef KR_HAS_CONCURRENT_LAN
                                    if (lan_peer_) return publish_route(edit);
#endif
                                    route_->commit(document_);
                                });
                            else if (route_click && !route_request_.arc && !route_pair_)
                                route_request_.corners.push_back(cursor);
                        }
                    }
                }
            } catch (const std::exception& error) {
                route_status_ = error.what();
            }
        }
        if (local_ai_.open()) local_ai_.pins(pcb_, {origin.x, origin.y});
        lasso.pcb(pcb_, {origin.x, origin.y}, pcb_.camera().size, pcb_.camera().center * .001,
                  pcb_.camera().scale * 1000, view);
        draw->PopClipRect();
        if (applied) sync_document_view(false);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void GuiApp::render_rules() {
    if (document_.path().empty()) return;
    if (rule_check_.valid() && rule_check_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        document_action([&] {
            auto preview = std::make_unique<GuiRulePreview>(rule_check_.get());
            preview->stage(document_);
            rule_preview_ = std::move(preview);
        });
    }
    ImGui::Separator();
    if (rule_preview_) {
        const auto& p = *rule_preview_;
        const auto& scope = p.impact();
        ImGui::TextWrapped("%zu nets, %zu pads, %zu tracks, %zu vias, %zu zones, %zu layers",
            scope.affected_nets.size(), scope.affected_pads.size(), scope.affected_tracks.size(),
            scope.affected_vias.size(), scope.affected_zones.size(), scope.affected_layers.size());
        ImGui::Text("DRC  +%zu  -%zu", p.added().size(), p.removed());
        for (const auto& name : scope.affected_nets) ImGui::TextWrapped("%s", name.c_str());
        for (const auto& marker : p.added()) ImGui::TextWrapped("%s", marker.description.c_str());
        if (ImGui::TreeNode("Verified rules")) {
            ImGui::TextWrapped("%s", p.rules().c_str());
            ImGui::TreePop();
        }
        return;
    }
    if (rule_check_.valid()) {
        ImGui::TextWrapped("KiCad is checking the project copy.");
        return;
    }
    ImGui::BeginDisabled(document_.preview() != nullptr);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##Rule", "0.2 mm track width for net CLK on F.Cu", &rule_prompt_);
    if (ImGui::Button("Check rule")) document_action([&] {
        rule_check_ = std::async(std::launch::async, GuiRulePreview::verify, document_.snapshot(), rule_prompt_);
    });
    ImGui::EndDisabled();
}

void GuiApp::select_canvas_object(bool extend) {
    const auto* obj = pcb_.selected();
    inspector_.select(obj ? GuiInspector::record(pcb_, *obj) : std::nullopt, extend);
    if (obj && (obj->kind == GuiPcbKind::Part || obj->kind == GuiPcbKind::Pad))
        part_value_ = pcb_.board().footprints[obj->index].value;
    if (extend) pcb_.clear_selection();
}

void GuiApp::inspector_fields() {
    const auto& objects = inspector_.objects();
    if (ImGui::BeginCombo("##Objects", "Select objects")) {
        if (ImGui::Selectable("Clear selection")) {
            inspector_.select({}, false);
            board_hit_.reset();
            pcb_.clear_selection();
        }
        for (const auto& [i, label] : objects) {
            const auto name = std::to_string(i) + "  " + label;
            if (ImGui::Selectable(name.c_str(), document_.selection().contains(i), ImGuiSelectableFlags_NoAutoClosePopups)) {
                inspector_.select(i, true);
                board_hit_.reset();
                pcb_.clear_selection();
            }
        }
        ImGui::EndCombo();
    }
    auto context = std::to_string(static_cast<int>(document_.tool()));
    for (auto id : document_.selection()) context += "/" + std::to_string(id);
    if (context != inspector_context_) {
        inspector_context_ = context;
        ImGui::SetScrollY(0);
    }
    const auto& rows = inspector_.rows();
    if (rows.empty()) return;
    ImGui::TextWrapped("Press Enter to apply one field.");
    // Give each context a new input ID. Discard text from the previous selection.
    context += ":" + std::to_string(document_.revision());
    ImGui::PushID(context.c_str());
    for (const auto& [field, row] : rows) {
        if (row.targets.empty()) ImGui::TextUnformatted(field.c_str());
        else ImGui::TextWrapped("%s (%zu)", field.c_str(), row.targets.size());
        if (field == "Net class") ImGui::TextWrapped("This changes all objects on each target net.");
        auto value = row.value;
        const auto id = "##" + field;
        ImGui::SetNextItemWidth(-1);
        bool apply = false;
        if (field == "Angle" || field == "Via structure" || field == "Locked") {
            if (ImGui::BeginCombo(id.c_str(), value.c_str())) {
                const auto option = [&](const char* name) {
                    if (ImGui::Selectable(name, value == name)) {
                        value = name;
                        apply = true;
                    }
                };
                if (field == "Angle") {
                    for (auto name : {"45", "90", "Free"}) option(name);
                } else if (field == "Via structure") {
                    for (auto name : {"Through", "Blind", "Buried", "Micro"}) option(name);
                } else {
                    option("yes");
                    option("no");
                }
                ImGui::EndCombo();
            }
        } else {
            apply = ImGui::InputText(id.c_str(), &value,
                                     ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        }
        if (apply) {
            document_action([&] { inspector_.edit(field, value); });
            break;
        }
    }
    ImGui::PopID();
}

void GuiApp::render_inspector(float width, float height) {
    ImGui::BeginChild("##Inspector", ImVec2(width, height), ImGuiChildFlags_Borders);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemInnerSpacing);
    if (commands_.take_focus()) {
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
    }
    if (!desktop_.enabled) ImGui::TextColored(to_imvec4(tokens_.text_muted), "PROPERTIES");
    tdr_.render(pcb_);
    ImGui::Separator();
    const auto& board = pcb_.board();
    const auto* obj = pcb_.selected();
    const auto net = [&](const std::string& name) {
        ImGui::TextWrapped("Net  %s", name.empty() ? "(none)" : name.c_str());
        if (!name.empty() && !document_.preview() && pcb_.revision() == document_.revision() &&
            ImGui::Button("Preview stackup")) ghost_.open_net(name);
    };
    if (board_hit_) {
        const auto& hit = *board_hit_;
        ImGui::TextWrapped("%s  %s", board_object_kind_name(hit.kind), hit.label.c_str());
        ImGui::TextWrapped("%s", hit.detail.c_str());
        if (hit.target.has_position) {
            const auto p = hit.target.position_um;
            ImGui::Text("%.3f, %.3f mm", p.x / 1000, p.y / 1000);
        }
        ImGui::TextWrapped("%s", hit.object_key.c_str());
    } else if (!obj) {
        if (!document_.selection().empty()) ImGui::Text("%zu selected", document_.selection().size());
        else if (document_.tool() == GuiPcbTool::Select) ImGui::TextWrapped("Shift-click to select more objects.");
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
        if (ImGui::Button("Explain my via")) ghost_.explain(true, obj->index, pcb_.revision());
    } else {
        const bool arc = obj->kind == GuiPcbKind::Arc;
        const KiCadSegment& track = arc ? static_cast<const KiCadSegment&>(board.arcs[obj->index])
                                        : board.segments[obj->index];
        ImGui::TextWrapped("%s  %s", arc ? "Arc" : "Track", track.layer.c_str());
        net(track.net_name);
        ImGui::Text("Width  %.3f mm", track.width_um / 1000);
        const double length = arc ? board.arcs[obj->index].length_um() : track.length_um();
        ImGui::Text("Length  %.3f mm", length / 1000);
        if (!arc && ImGui::Button("Explain my detour")) ghost_.explain(false, obj->index, pcb_.revision());
    }
    if (!document_.path().empty() && !document_.preview()) {
        ImGui::SetNextItemWidth(-1);
        try {
            inspector_fields();
        } catch (const std::exception& e) {
            ImGui::TextWrapped("%s", e.what());
        }
    }
    if (load_item_ != obj) {
        trace_load_.reset();
        load_item_ = obj;
    }
    if (obj && !board_hit_) {
        if (obj->kind == GuiPcbKind::Segment) {
            bool known = trace_load_.has_value();
            if (ImGui::Checkbox("Known trace load", &known)) {
                if (known) trace_load_ = 0;
                else trace_load_.reset();
            }
            if (trace_load_) ImGui::InputDouble("A", &*trace_load_);
        }
        const auto why = local_ai_.explain(pcb_, *obj, nullptr, trace_load_);
        if (!why.empty()) ImGui::TextWrapped("%s", why.c_str());
    }
    if (!desktop_.enabled) render_rules();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void GuiApp::render_workspace(float width, float height) {
    const float s = ui_scale();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.canvas_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(20.0f * s), std::round(14.0f * s)));
    ImGui::BeginChild("##Workspace", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding);
    const float card_w = std::max(120.0f, ImGui::GetContentRegionAvail().x - std::round(6.0f * s));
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
    ImGui::PushTextWrapPos(0);
    if (fonts_.title) ImGui::PushFont(fonts_.title);
    if (searching) {
        ImGui::Text("Search Results (%zu %s)", matches.size(), matches.size() == 1 ? "match" : "matches");
    } else if (modified_only_) {
        ImGui::Text("%s - Modified Options (%zu)", gui_category_label(active_category_), matches.size());
    } else {
        ImGui::TextUnformatted(gui_category_label(active_category_));
    }
    if (fonts_.title) ImGui::PopFont();

    const bool short_view = height < 325 * s;
    if (!short_view) ImGui::TextColored(to_imvec4(tokens_.text_secondary), "%s",
                       searching ? "Instant fuzzy search across all CLI options, flags, groups, and units."
                                 : gui_category_description(active_category_));
    ImGui::PopTextWrapPos();

    // Inline Validation Banner
    if (!issues.empty() && (!short_view || !option_errors.empty() ||
        ImGui::CollapsingHeader("Setup Checklist"))) {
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
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(14.0f * s), std::round(10.0f * s)));
        ImGui::BeginChild("##ValidationBanner", ImVec2(card_w, 0.0f),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar);
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        ImGui::TextColored(to_imvec4(fg), has_err ? "Validation Checks: %zu error(s), %zu hint(s)"
                                                  : "Setup Checklist: %zu hint(s)",
                           has_err ? err_cnt : warn_cnt, warn_cnt);
        if (fonts_.bold) ImGui::PopFont();
        const std::size_t show_n = std::min<std::size_t>(issues.size(), 4);
        for (std::size_t k = 0; k < show_n; ++k) {
            const auto& iss = issues[k];
            const GuiColor& line_col = (iss.severity == GuiIssueSeverity::Error) ? tokens_.status_error_fg : tokens_.status_warn_fg;
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(to_imvec4(line_col), "- %s", iss.message.c_str());
            ImGui::PopTextWrapPos();
            if (!iss.option_id.empty()) {
                if (ImGui::GetItemRectMax().x + calc_button_width("Jump") + 12*s <
                    ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
                    ImGui::SameLine(0, 10*s);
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
        ImGui::Dummy(ImVec2(0, std::round(8.0f * s)));
    }

    if (matches.empty()) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.card_bg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(20.0f * s), std::round(20.0f * s)));
        ImGui::BeginChild("##EmptyCard", ImVec2(card_w, 0.0f),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar);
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
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(16.0f * s), std::round(12.0f * s)));
        ImGui::BeginChild("##SearchResultsCard", ImVec2(card_w, 0.0f),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        for (std::size_t mi = 0; mi < matches.size(); ++mi) {
            const auto& spec = catalog[matches[mi].option_index];
            const auto eit = option_errors.find(spec.id);
            render_option_row(spec, eit != option_errors.end(), eit != option_errors.end() ? eit->second : "");
            if (mi + 1 < matches.size()) {
                ImGui::Dummy(ImVec2(0, std::round(2.0f * s)));
                ImGui::Separator();
                ImGui::Dummy(ImVec2(0, std::round(4.0f * s)));
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    } else {
        // Grouped card layout with elevated surface hierarchy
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
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(20.0f * s), std::round(16.0f * s)));
            const std::string cid = "##Card_" + gname;
            ImGui::BeginChild(cid.c_str(), ImVec2(card_w, 0.0f),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);

            if (fonts_.bold) ImGui::PushFont(fonts_.bold);
            ImGui::TextColored(to_imvec4(tokens_.text_primary), "%s", gname.c_str());
            if (fonts_.bold) ImGui::PopFont();
            ImGui::SameLine(0.0f, std::round(10.0f * s));
            ImGui::TextColored(to_imvec4(tokens_.text_muted), "(%zu)", idxs.size());
            ImGui::Separator();

            for (std::size_t k = 0; k < idxs.size(); ++k) {
                const auto& spec = catalog[idxs[k]];
                const auto eit = option_errors.find(spec.id);
                render_option_row(spec, eit != option_errors.end(), eit != option_errors.end() ? eit->second : "");
                if (k + 1 < idxs.size()) {
                    ImGui::Separator();
                }
            }

            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GuiApp::render_option_row(const GuiOptionSpec& spec, bool has_error, const std::string& error_text) {
    ImGui::PushID(spec.id.c_str());
    const float s = ui_scale();
    const bool modified = state_.is_modified(spec.id);
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float col_gap = std::round(14.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    const float reset_btn_w = modified ? calc_button_width("Reset") : 0.0f;
    const float browse_w = (spec.type == GuiOptionType::FilePath || spec.type == GuiOptionType::DirPath)
        ? calc_button_width("Browse") : 0.0f;
    const float add_w = (spec.type == GuiOptionType::RepeatableList) ? calc_button_width("Add") : 0.0f;
    const float tri_w = 3 * calc_button_width("Auto") + 2 * gap_sm;
    const float min_right_w = (spec.type == GuiOptionType::TriStateFlag ? tri_w :
        std::max(std::round(170 * s), std::round(90 * s) + browse_w + add_w + gap_sm)) +
        reset_btn_w + (modified ? gap_sm : 0);
    const bool stacked = avail_w < min_right_w + col_gap + std::round(180 * s);
    const float left_w = stacked ? avail_w : std::min(avail_w * 0.56f, avail_w - col_gap - min_right_w);
    const float offset = stacked ? 0 : left_w + col_gap;
    const float right_x = ImGui::GetCursorPosX() + offset;
    const float right_w = avail_w - offset;

    const float row_start_y = ImGui::GetCursorPosY();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Left column: Label, CLI flag pill, unit pill, modified indicator, summary text
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemInnerSpacing);
    ImGui::BeginGroup();
    const float left_screen_x = ImGui::GetCursorScreenPos().x;
    const float left_screen_right = left_screen_x + left_w - std::round(4.0f * s);
    if (modified) {
        const ImVec2 dot = ImGui::GetCursorScreenPos();
        dl->AddCircleFilled(ImVec2(dot.x + std::round(4.0f * s), dot.y + ImGui::GetTextLineHeight() * 0.5f),
                            std::max(3.0f, 3.8f * s), to_imu32(tokens_.accent_secondary));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::round(13.0f * s));
    }
    if (fonts_.bold) ImGui::PushFont(fonts_.bold);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + left_w - std::round(16.0f * s));
    ImGui::TextColored(to_imvec4(has_error ? tokens_.status_error_fg : tokens_.text_primary), "%s", spec.label.c_str());
    ImGui::PopTextWrapPos();
    if (fonts_.bold) ImGui::PopFont();

    auto place_left_badge = [&](ImVec2 sz, float gap) {
        if (ImGui::GetItemRectMax().x + gap + sz.x <= left_screen_right) {
            ImGui::SameLine(0.0f, gap);
        }
    };
    {
        const std::string flag_txt = spec.alias_flag.empty() ? spec.flag : (spec.flag + " / " + spec.alias_flag);
        const ImVec2 bsz = measure_pill_badge(flag_txt.c_str(), fonts_.mono, 12.0f * s,
                                              std::round(6.0f * s), std::round(2.0f * s));
        place_left_badge(bsz, std::round(8.0f * s));
        const ImVec2 fp = ImGui::GetCursorScreenPos();
        draw_pill_badge(dl, ImVec2(fp.x, fp.y - std::round(1.0f * s)), flag_txt.c_str(),
                        to_imu32(tokens_.code_bg),
                        to_imu32(tokens_.text_code),
                        to_imu32(tokens_.border_subtle),
                        fonts_.mono, 12.0f * s, std::round(6.0f * s), std::round(2.0f * s));
        ImGui::Dummy(bsz);
    }

    if (!spec.unit.empty()) {
        const ImVec2 bsz = measure_pill_badge(spec.unit.c_str(), fonts_.mono, 11.5f * s,
                                              std::round(5.0f * s), std::round(2.0f * s));
        place_left_badge(bsz, std::round(6.0f * s));
        const ImVec2 up = ImGui::GetCursorScreenPos();
        draw_pill_badge(dl, ImVec2(up.x, up.y - std::round(1.0f * s)), spec.unit.c_str(),
                        to_imu32(tokens_.button_bg),
                        to_imu32(tokens_.text_secondary),
                        0, fonts_.mono, 11.5f * s, std::round(5.0f * s), std::round(2.0f * s));
        ImGui::Dummy(bsz);
    }

    if (spec.advanced) {
        const ImVec2 bsz = measure_pill_badge("ADV", fonts_.mono, 10.5f * s,
                                              std::round(5.0f * s), std::round(2.0f * s));
        place_left_badge(bsz, std::round(6.0f * s));
        const ImVec2 ap = ImGui::GetCursorScreenPos();
        draw_pill_badge(dl, ImVec2(ap.x, ap.y - std::round(1.0f * s)), "ADV",
                        to_imu32(tokens_.status_info_bg),
                        to_imu32(tokens_.status_info_fg),
                        0, fonts_.mono, 10.5f * s, std::round(5.0f * s), std::round(2.0f * s));
        ImGui::Dummy(bsz);
    }

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + left_w - std::round(8.0f * s));
    ImGui::TextColored(to_imvec4(tokens_.text_secondary), "%s", spec.summary.c_str());
    if (has_error && !error_text.empty()) {
        ImGui::TextColored(to_imvec4(tokens_.status_error_fg), "%s", error_text.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !spec.help.empty()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(std::round(440.0f * s));
        ImGui::TextUnformatted(spec.help.c_str());
        if (spec.has_min || spec.has_max) {
            ImGui::TextColored(to_imvec4(tokens_.text_muted), "Allowed range: %s%.6g .. %.6g %s",
                               spec.min_exclusive ? "> " : "", spec.min_val, spec.max_val, spec.unit.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::PopStyleVar();
    const float left_end_y = ImGui::GetCursorPosY();

    // Right column: Interactive typed control + Reset ghost button
    ImGui::SetCursorPos(ImVec2(right_x, stacked ? left_end_y : row_start_y + std::round(2.0f * s)));
    ImGui::BeginGroup();

    const bool wrap_reset = modified && right_w < min_right_w;
    const float ctrl_w = wrap_reset ? right_w : right_w - reset_btn_w - (modified ? gap_sm : 0.0f);
    auto& val = state_.mutable_value(spec.id);

    switch (spec.type) {
        case GuiOptionType::BoolFlag: {
            bool b = val.bool_val;
            if (draw_toggle_switch("##Toggle", &b)) {
                state_.set_bool(spec.id, b);
            }
            ImGui::SameLine(0.0f, std::round(10.0f * s));
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(to_imvec4(b ? tokens_.text_primary : tokens_.text_muted),
                               b ? "Enabled" : "Off");
            break;
        }
        case GuiOptionType::TriStateFlag: {
            const float tri_min = std::max({calc_button_width("Auto"), calc_button_width("On"), calc_button_width("Off")});
            const float bw = std::max(tri_min, std::min(std::round(68.0f * s), std::floor((ctrl_w - 2 * gap_sm) / 3.0f)));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap_sm, ImGui::GetStyle().ItemSpacing.y));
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
            if (measurements_.option(spec, dv)) {
                if (spec.id == "ai_guide_alpha") dv = std::clamp(dv, 0.0, 1.0);
                state_.set_double(spec.id, dv);
            }
            break;
        }
        case GuiOptionType::FilePath:
        case GuiOptionType::DirPath: {
            ImGui::SetNextItemWidth(std::max(std::round(50.0f * s), ctrl_w - browse_w - gap_sm));
            std::string path_s = val.str_val;
            if (ImGui::InputTextWithHint("##Path", spec.placeholder.c_str(), &path_s)) {
                state_.set_string(spec.id, path_s);
            }
            ImGui::SameLine(0.0f, gap_sm);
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
            std::string str_v = val.str_val;
            if (ImGui::InputTextWithHint("##Str", spec.placeholder.c_str(), &str_v)) {
                state_.set_string(spec.id, str_v);
            }
            break;
        }
        case GuiOptionType::RepeatableList: {
            std::string& draft = list_draft_inputs_[spec.id];
            ImGui::SetNextItemWidth(std::max(std::round(50.0f * s), ctrl_w - add_w - gap_sm));
            const bool enter = ImGui::InputTextWithHint("##AddItem", spec.placeholder.c_str(), &draft,
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine(0.0f, gap_sm);
            if ((ImGui::Button("Add", ImVec2(add_w, 0.0f)) || enter) && !draft.empty()) {
                state_.add_list_item(spec.id, draft);
                draft.clear();
            }
            for (std::size_t li = 0; li < val.list_val.size(); ++li) {
                ImGui::PushID(static_cast<int>(li));
                if (fonts_.mono) ImGui::PushFont(fonts_.mono);
                ImGui::TextColored(to_imvec4(tokens_.text_code), "%s", val.list_val[li].c_str());
                if (fonts_.mono) ImGui::PopFont();
                ImGui::SameLine(0.0f, std::round(8.0f * s));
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
        if (!wrap_reset) ImGui::SameLine(0.0f, gap_sm);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(tokens_.border_subtle));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_muted));
        if (ImGui::Button("Reset", ImVec2(reset_btn_w, 0.0f))) {
            measurements_.drafts.erase(spec.id);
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
    const float s = ui_scale();
    const float pad_x = std::round(20.0f * s);
    const float pad_y = std::round(12.0f * s);
    const float gap_sm = ImGui::GetStyle().ItemInnerSpacing.x;
    const float gap_md = std::round(tokens_.spacing_md * s);
    const float frame_h = ImGui::GetFrameHeight();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.dock_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
    ImGui::BeginChild("##ExecDock", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding);
    const float dock_inner_w = ImGui::GetContentRegionAvail().x;

    const GuiRunSnapshot snap = runner_.snapshot();
    const auto cli_args = gui_build_cli_args(state_);
    const std::string bin_display = router_binary_.empty() ? "hyperroute" : gui_path_text(gui_path(router_binary_).filename());
    const std::string cmd_str = gui_format_cli_command(bin_display, cli_args, shell_style_);
    const auto issues = gui_validate_state(state_);
    const bool has_errors = !measurements_.valid() || cli_args.empty() || gui_has_validation_errors(issues);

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
                std::snprintf(buf, sizeof(buf), "DONE (EXIT 0)  %.2fs", snap.elapsed_s);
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

        const float b_font_px = 12.0f * s;
        const float b_px = std::round(9.0f * s);
        const float b_py = std::round(4.0f * s);
        const ImVec2 bsz = measure_pill_badge(status_text, fonts_.mono, b_font_px, b_px, b_py);
        const float row_h = std::max(frame_h, bsz.y);
        const ImVec2 sp = ImGui::GetCursorScreenPos();
        draw_pill_badge(dl, ImVec2(sp.x, sp.y + std::round((row_h - bsz.y) * 0.5f)), status_text,
                        to_imu32(bg), to_imu32(fg), to_imu32(br),
                        fonts_.mono, b_font_px, b_px, b_py);
        ImGui::Dummy(ImVec2(bsz.x + std::round(4.0f * s), row_h));
    }

    const bool collapsed_tools = dock_inner_w < 900 * s || height < 180 * s;
    const float row_right_edge = ImGui::GetWindowPos().x + pad_x + dock_inner_w;
    auto place_dock_item = [&](float item_w, float gap) {
        const float cur_right = ImGui::GetItemRectMax().x;
        if (!collapsed_tools && cur_right + gap + item_w <= row_right_edge) {
            ImGui::SameLine(0.0f, gap);
        }
    };

    if (collapsed_tools) {
        ImGui::SameLine(0, gap_md);
        if (ImGui::Button("Tools")) ImGui::OpenPopup("Run tools");
    }
    if (!collapsed_tools || ImGui::BeginPopup("Run tools")) {
        const char* shell_names[] = {"POSIX", "PowerShell", "cmd"};
        const float shell_w = calc_combo_width(shell_names, 3);
        place_dock_item(shell_w, gap_md);
        ImGui::SetNextItemWidth(shell_w);
        int shell_idx = static_cast<int>(shell_style_);
        if (ImGui::Combo("##ShellStyle", &shell_idx, shell_names, 3)) {
            shell_style_ = static_cast<GuiShellStyle>(shell_idx);
        }

        const float w_copy = calc_button_width("Copy CLI");
        place_dock_item(w_copy, std::round(8.0f * s));
        if (ImGui::Button("Copy CLI", ImVec2(w_copy, 0.0f))) {
            ImGui::SetClipboardText(cmd_str.c_str());
            toast_message_ = "Command copied to clipboard.";
            toast_until_time_ = ImGui::GetTime() + 2.5;
        }

        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy the command for the current options.");

        // Quick open HTML report button (when report_html exists)
        std::error_code ec;
        const std::string& html_out = state_.value("report_html").str_val;
        const bool html_ready = !html_out.empty() && fs::is_regular_file(gui_path(html_out), ec);
        const float w_html = calc_button_width("Open HTML");
        place_dock_item(w_html, gap_sm);
        ImGui::BeginDisabled(!html_ready);
        if (ImGui::Button("Open HTML", ImVec2(w_html, 0.0f))) {
            gui_open_external_target(html_out);
        }
        ImGui::EndDisabled();

        // Quick Live 3D Viewer button (opens detected loopback URL or launches --live-board on --pcb-in)
        const std::string& pcb_in = state_.value("pcb_in").str_val;
        const bool can_open_live = !snap.live_viewer_url.empty() || (!pcb_in.empty() && !runner_.is_running());
        const char* live_lbl = snap.live_viewer_url.empty() ? "Live 3D" : "Open Live UI";
        const float w_live = calc_button_width(live_lbl);
        place_dock_item(w_live, gap_sm);
        ImGui::BeginDisabled(!can_open_live);
        if (ImGui::Button(live_lbl, ImVec2(w_live, 0.0f))) {
            if (!snap.live_viewer_url.empty()) {
                gui_open_external_target(snap.live_viewer_url);
            } else if (!pcb_in.empty()) {
                const std::string bin = router_binary_.empty() ? gui_find_hyperroute_binary() : router_binary_;
                runner_.start(bin, {"--live-board", pcb_in});
            }
        }
        ImGui::EndDisabled();

        const float w_clear_log = calc_button_width("Clear Log");
        place_dock_item(w_clear_log, gap_sm);
        if (ImGui::Button("Clear Log", ImVec2(w_clear_log, 0.0f))) runner_.clear_log();

        if (collapsed_tools) ImGui::EndPopup();
    }

    // Right-aligned primary Run / Stop CTA button (wraps cleanly if zoom/window is narrow).
    if (fonts_.bold) ImGui::PushFont(fonts_.bold);
    const bool small = dock_inner_w < 310 * s;
    const char* run_label = small ? "Run" : "Run HyperRoute";
    const char* stop_label = small ? "Stop" : "Stop HyperRoute";
    const float cta_w = std::max(calc_button_width(run_label), calc_button_width(stop_label)) +
                        std::round(12.0f * s);
    if (fonts_.bold) ImGui::PopFont();
    const float cta_h = std::max(std::round(28.0f * s), frame_h);
    const float cta_right_x = pad_x + dock_inner_w - cta_w;
    const float last_rel_right = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
    if (last_rel_right + gap_md <= cta_right_x) {
        ImGui::SameLine(cta_right_x);
    } else {
        ImGui::SetCursorPosX(cta_right_x);
    }
    if (snap.status == GuiRunStatus::Running) {
        ImGui::PushStyleColor(ImGuiCol_Button, to_imvec4(tokens_.status_error_fg));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, to_imvec4(tokens_.status_error_border));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_on_accent));
        ImGui::PushStyleColor(ImGuiCol_Border, to_imvec4(tokens_.status_error_border));
        if (fonts_.bold) ImGui::PushFont(fonts_.bold);
        if (ImGui::Button(stop_label, ImVec2(cta_w, cta_h))) runner_.stop();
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
        if (ImGui::Button(run_label, ImVec2(cta_w, cta_h))) trigger_run();
        if (fonts_.bold) ImGui::PopFont();
        ImGui::PopStyleColor(5);
        ImGui::EndDisabled();
        if (has_errors && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", cli_args.empty() ? "Choose a board or configure a command first." :
                              "Resolve validation errors in the banner above before running.");
        }
    }


    // Keep the log visible when only two rows fit. Copy CLI stays in Tools.
    if (height >= 130 * s) {
        // Monospace live command preview strip
        ImGui::PushStyleColor(ImGuiCol_FrameBg, to_imvec4(tokens_.code_bg));
        ImGui::PushStyleColor(ImGuiCol_Text, to_imvec4(tokens_.text_code));
        if (fonts_.mono) ImGui::PushFont(fonts_.mono);
        std::string readonly_cmd = snap.status == GuiRunStatus::Idle ? cmd_str :
            gui_format_cli_command(snap.binary, snap.executed_args, shell_style_);
        ImGui::BeginChild("##LiveCmdPreview", {dock_inner_w, ImGui::GetTextLineHeightWithSpacing() +
                          ImGui::GetStyle().ScrollbarSize}, 0, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::TextUnformatted(readonly_cmd.c_str());
        ImGui::EndChild();
        if (snap.status != GuiRunStatus::Idle && ImGui::IsItemHovered())
            ImGui::SetTooltip("Last job arguments. Clear Log to preview the current options.");
        if (fonts_.mono) ImGui::PopFont();
        ImGui::PopStyleColor(2);

    }

    // Live streaming console log box
    // Wrapped text advances by the mono font height. Keep the same pitch
    // between entries so the scroll range ends on a complete line.
    if (fonts_.mono) ImGui::PushFont(fonts_.mono);
    const float log_row = ImGui::GetTextLineHeight();
    const float log_pad = ImGui::GetStyle().ChildBorderSize * 2;
    const float log_h = log_pad + log_row * std::max(1.0f, std::floor((ImGui::GetContentRegionAvail().y - log_pad) / log_row));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_imvec4(tokens_.code_bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(10.0f * s), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
    ImGui::BeginChild("##ConsoleLog", ImVec2(dock_inner_w, log_h),
                      ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PushTextWrapPos(0.0f);
    if (snap.status != GuiRunStatus::Idle) {
        ImGui::TextWrapped("Executed: %s", gui_format_cli_command(snap.binary, snap.launch_args, shell_style_).c_str());
        if (snap.launch_args != snap.executed_args)
            ImGui::TextWrapped("Job arguments: %s", gui_format_cli_command(snap.binary, snap.executed_args, shell_style_).c_str());
        if (!snap.published_output.empty()) ImGui::TextWrapped("Saved: %s", snap.published_output.c_str());
    }
    if (snap.lines.empty()) {
        ImGui::TextColored(to_imvec4(tokens_.text_muted),
                           "Ready. Configure options above or pick a Quick Preset, then click Run HyperRoute.");
    } else {
        for (const auto& line : snap.lines) {
            ImVec4 line_col = to_imvec4(tokens_.text_primary);
            if (snap.status == GuiRunStatus::SpawnFailed || line.find("error:") != std::string::npos || line.find("FAIL") != std::string::npos) {
                line_col = to_imvec4(tokens_.status_error_fg);
            } else if (line.find("warning:") != std::string::npos) {
                line_col = to_imvec4(tokens_.status_warn_fg);
            } else if (line.starts_with("clean ") || line.starts_with("ok ") ||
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
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    if (fonts_.mono) ImGui::PopFont();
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
    const float s = ui_scale();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 center = vp->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const float modal_w = std::min(vp->WorkSize.x * 0.88f, std::round(660.0f * s));
    const float modal_h = std::min(vp->WorkSize.y * 0.85f, std::round(290.0f * s));
    ImGui::SetNextWindowSize(ImVec2(modal_w, modal_h), ImGuiCond_Appearing);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(18.0f * s), std::round(16.0f * s)));
    if (ImGui::BeginPopupModal("Import CLI Command", nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextColored(to_imvec4(tokens_.text_secondary),
                           "Paste any hyperroute command line to populate all matching GUI controls:");
        ImGui::Dummy(ImVec2(0, std::round(6.0f * s)));
        if (fonts_.mono) ImGui::PushFont(fonts_.mono);
        ImGui::InputTextMultiline("##ImportCliText", &import_cli_buf_, ImVec2(-1.0f, std::round(130.0f * s)));
        if (fonts_.mono) ImGui::PopFont();

        for (const auto& e : import_cli_errors_) {
            ImGui::TextColored(to_imvec4(tokens_.status_error_fg), "  - %s", e.c_str());
        }

        ImGui::Dummy(ImVec2(0, std::round(8.0f * s)));
        if (ImGui::Button("Apply to GUI", ImVec2(calc_button_width("Apply to GUI"), 0.0f))) {
            std::vector<std::string> tokens;
            std::string split_err;
            import_cli_errors_.clear();
            if (!gui_split_command_line(import_cli_buf_, tokens, split_err)) {
                import_cli_errors_.push_back(split_err);
            } else {
                GuiOptionState parsed;
                if (gui_parse_cli_args(tokens, parsed, import_cli_errors_)) {
                    state_ = std::move(parsed);
                    measurements_ = {};
                    toast_message_ = "Imported CLI command into GUI controls.";
                    toast_until_time_ = ImGui::GetTime() + 3.0;
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(calc_button_width("Cancel"), 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void GuiApp::open_order_check(const std::filesystem::path& folder) {
    order_check_error_.clear();
    std::filesystem::path target = folder;
    if (!target.empty()) {
        try {
            order_check_ = std::make_unique<GuiOrderCheckPanel>(target);
        } catch (const std::exception& e) {
            order_check_.reset();
            order_check_error_ = e.what();
        }
    }
    show_order_check_ = true;
}

bool GuiApp::StudioWindow::begin(const char* title, bool& visible, ImVec2 initial, ImVec2 fraction) {
    const auto* vp = ImGui::GetMainViewport();
    const auto origin = vp->WorkPos;
    const auto available = vp->WorkSize;
    ImGui::SetNextWindowSizeConstraints(ImGui::GetStyle().WindowMinSize, available);
    ImGui::SetNextWindowSize({std::min(available.x * fraction.x, std::round(initial.x)),
                              std::min(available.y * fraction.y, std::round(initial.y))}, ImGuiCond_Appearing);

    // Leave in-bounds windows to ImGui. Only reposition when the previous
    // frame would put an edge outside the new work area.
    const ImVec2 clamped{
        std::clamp(position.x, origin.x, origin.x + std::max(0.f, available.x - size.x)),
        std::clamp(position.y, origin.y, origin.y + std::max(0.f, available.y - size.y))};
    if (clamped.x != position.x || clamped.y != position.y)
        ImGui::SetNextWindowPos(clamped);
    else
        ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    const bool draw = ImGui::Begin(title, &visible, ImGuiWindowFlags_NoCollapse);
    position = ImGui::GetWindowPos();
    size = ImGui::GetWindowSize();
    return draw;
}

void GuiApp::render_order_check_window() {
    if (!show_order_check_) return;
    const float s = ui_scale();
    if (order_window_.begin("Order File Check & Approval Gate", show_order_check_,
                             {980.0f * s, 640.0f * s}, {0.90f, 0.86f})) {
        if (output_job_.draw(document_, order_check_, order_check_error_)) {
            ImGui::End();
            return;
        }
        if (ImGui::Button("Choose Output Folder...")) {
            std::string initial = order_check_ ? gui_path_text(order_check_->gate.root()) : "";
            std::string picked;
            if (gui_pick_path_dialog(GuiDialogMode::PickFolder, "Select fabrication output folder", "", initial, picked) &&
                !picked.empty()) {
                open_order_check(gui_path(picked));
            }
        }
        if (!order_check_error_.empty()) {
            ImGui::TextWrapped("%s", order_check_error_.c_str());
            ImGui::TextWrapped("Copy only fabrication files into a separate folder, then choose that folder. "
                               "Leave notes and other unrecognized files in the original folder.");
        } else if (order_check_) {
            draw_order_check_panel(*order_check_, tokens_, [&] {
                auto& destination = order_check_->destination;
                std::string picked;
                if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "New approved package", "ZIP (*.zip)",
                                         destination.data(), picked)) {
                    if (picked.size() >= destination.size()) order_check_->message = "Export path too long.";
                    else std::copy_n(picked.c_str(), picked.size() + 1, destination.begin());
                }
            });
        } else {
            ImGui::TextWrapped("Select a fabrication output folder to review file hashes, diffs, and per-file approvals.");
        }
    }
    ImGui::End();
}

void GuiApp::open_systems_page(const std::filesystem::path& folder) {
    systems_page_error_.clear();
    std::filesystem::path target = folder;
    if (!target.empty()) {
        try {
            systems_page_.load(target);
        } catch (const std::exception& e) {
            systems_page_error_ = e.what();
        }
    }
    show_systems_page_ = true;
}

void GuiApp::render_systems_window() {
    if (!show_systems_page_) return;
    const float s = ui_scale();
    if (systems_window_.begin("Multi-Board Systems", show_systems_page_,
                               {1080.0f * s, 680.0f * s}, {0.92f, 0.88f})) {
        if (ImGui::Button("Choose System Folder...")) {
            std::string picked;
            if (gui_pick_path_dialog(GuiDialogMode::PickFolder, "Select multi-board system folder", "", "", picked) &&
                !picked.empty()) {
                open_systems_page(gui_path(picked));
            }
        }
        if (!systems_page_error_.empty()) {
            ImGui::TextColored(to_imvec4(tokens_.status_error_fg), "%s", systems_page_error_.c_str());
        } else if (systems_page_.roster().empty()) {
            ImGui::TextWrapped("Choose a system folder to inspect boards, connector mates and power rails.");
        } else {
            draw_multiboard_systems_page(
                systems_page_, tokens_,
                [this](const std::filesystem::path& board_path, const GuiMultiboardSystemsPage::Board&) {
                    open_quick_board(gui_path_text(board_path));
                });
        }
    }
    ImGui::End();
}

namespace {
std::string tool_version(const GuiProcessRunner& tool) {
    if (tool.is_running()) return "checking";
    const auto result = tool.snapshot();
    if (result.status != GuiRunStatus::Finished || result.exit_code) return {};
    for (const auto& line : result.lines) {
        const auto start = line.find_first_of("0123456789");
        if (start != line.npos) return line.substr(start, line.find_first_not_of("0123456789.", start) - start);
    }
    return {};
}

fs::path plugin_folder() {
#ifdef _WIN32
    wchar_t* raw = nullptr;
    if (_wdupenv_s(&raw, nullptr, L"USERPROFILE") != 0 || !raw)
        throw std::runtime_error("User folder unavailable.");
    const std::unique_ptr<wchar_t, decltype(&std::free)> profile(raw, std::free);
    const auto path = fs::path(profile.get());
    const auto relative = "Documents/KiCad";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    const auto relative = "Documents/KiCad";
#else
    const char* home = std::getenv("HOME");
    const auto relative = ".local/share/kicad";
#endif
#ifndef _WIN32
    const auto path = home ? gui_path(home) : fs::path{};
#endif
    if (!path.is_absolute()) throw std::runtime_error("User folder unavailable.");
    return path / relative / (std::to_string(GuiOnboardingWizard::kKiCadMajor) + ".0") / "plugins/hyperroute_ipc";
}

}  // namespace

GuiOnboardingWizard::Check detail::ipc_check(bool install, const fs::path& resources, const fs::path& command,
                                             const fs::path& dest) {
    using Status = GuiOnboardingWizard::Status;
    const auto manifest = dest / "plugin.json";
    // The plugin opens the platform's standard CLI filename even for a custom source path.
    const auto binary = dest / "bin" / gui_sibling_binary(command).filename();
    if (fs::is_regular_file(manifest) && fs::is_regular_file(binary))
        return {Status::Ready, "Installed in " + gui_path_text(dest) + ". Restart KiCad and enable IPC."};
    if (!install) return {Status::Neutral, "Register in your KiCad user folder, then enable IPC."};
    const auto router = gui_resolve_command(command);
    if (!fs::is_regular_file(resources / "kicad_plugin" / "hyperroute_ipc" / "plugin.json") || !fs::is_regular_file(router))
        throw std::runtime_error("The setup plugin or router is missing. Locate the CLI and install the GUI resources.");
    fs::create_directories(dest.parent_path());
    const auto stage = dest.parent_path() / ".hyperroute_ipc.setup";
    if (fs::exists(dest) || !fs::create_directory(stage))
        throw std::runtime_error("Check the existing plugin or interrupted installation in " + gui_path_text(dest.parent_path()));
    try {
        for (const auto& item : fs::directory_iterator(resources / "kicad_plugin" / "hyperroute_ipc"))
            if (item.is_regular_file() && item.path().filename() != "plugin.json")
                fs::copy_file(item.path(), stage / item.path().filename());
        for (const auto* script : {"kicad_roundtrip.py", "kicad_noswig.py", "session_copper.py",
                                   "connectivity_score.py", "connectivity_diff.py", "board_fact_verify.py",
                                   "drc_physical_compare.py"})
            fs::copy_file(resources / "tools" / script, stage / script);
        fs::create_directory(stage / "bin");
        fs::copy_file(router, stage / "bin" / binary.filename());
        fs::copy_file(resources / "kicad_plugin" / "hyperroute_ipc" / "plugin.json", stage / "plugin.json");
        std::error_code publish_error;
        fs::rename(stage, dest, publish_error);
#ifdef _WIN32
        // A freshly copied executable can briefly keep the directory locked.
        // Follow checkpoint publication's bounded backoff, never replacing a plugin.
        for (int retry = 1; retry <= 4 && publish_error == std::errc::permission_denied; ++retry) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * retry));
            std::error_code probe_error;
            if (fs::exists(dest, probe_error) || probe_error) break;
            fs::rename(stage, dest, publish_error);
        }
#endif
        if (publish_error) throw fs::filesystem_error("Cannot install plugin", stage, dest, publish_error);
    } catch (...) {
        std::error_code ec;
        fs::remove_all(stage, ec);
        throw;
    }
    return {Status::Ready, "Plugin installed. Restart KiCad and enable IPC in Preferences."};
}

void GuiApp::render_onboarding_wizard() {
    if (!onboarding_wizard_.visible()) return;
    using Entry = GuiOnboardingWizard::Entry;
    GuiOnboardingWizard::Host host;
    const auto resources = gui_application_dir() / "setup";
    const auto workspace = gui_path(prefs_path_).parent_path() / "projects";
    host.tutorial_workspace = workspace / "tutorials";
    host.recent_projects = prefs_.recent_inputs;
    if (probe_deadline_ == 0) {
        kicad_probe_.start("kicad-cli", {"version"});
        ngspice_probe_.start("ngspice", {"--version"});
        probe_deadline_ = ImGui::GetTime() + 15;
        probing_tools_ = true;
    }
    host.kicad_version = [this] { return tool_version(kicad_probe_); };
    host.ngspice_version = [this] { return tool_version(ngspice_probe_); };
    host.local_ai_setup = [this] { local_ai_.auto_setup(); };
    host.ipc_status = [&] { return detail::ipc_check(false, resources, gui_path(router_binary_), plugin_folder()); };
    host.register_ipc = [&] { return detail::ipc_check(true, resources, gui_path(router_binary_), plugin_folder()); };
    const auto script = resources / "tools/hyperroute_mcp_server.py";
    std::error_code ec;
    if (fs::is_regular_file(script, ec)) host.server_script = gui_path_text(script);
    if (onboarding_wizard_.step() == GuiOnboardingWizard::Step::Agents) {
        fs::create_directories(workspace, ec);
        if (!ec) host.workspace = gui_path_text(workspace);
        host.mcp_probe = &mcp_probe_;
#ifdef _WIN32
        host.python = gui_path_text(gui_resolve_command("python.exe"));
#else
        host.python = gui_path_text(gui_resolve_command("python3"));
#endif
    }
    host.choose_project = [&](Entry entry, std::string_view recent) -> std::optional<std::string> {
        if (document_.dirty() || document_.preview()) throw std::runtime_error("Save or discard Local Board edits first.");
        std::string picked(recent);
        if (entry == Entry::Open && !gui_pick_path_dialog(GuiDialogMode::OpenFile, "Open project or board",
                "Board or project (*.kicad_pro;*.kicad_pcb;*.hr;*.dsn)", "", picked)) return std::nullopt;
        if (entry == Entry::Import && !gui_pick_path_dialog(GuiDialogMode::OpenFile, "Import EasyEDA project",
                "EasyEDA (*.json;*.epro;*.epro2;*.eprj2;*.eprj3;*.zip)", "", picked)) return std::nullopt;
        auto file = gui_path(picked);
        if (entry == Entry::Starter || entry == Entry::Import) {
            inspect::require_write(document_.path());
            inspect::require_write(workspace);
            fs::create_directories(workspace);
            const std::string name = entry == Entry::Starter ? "Starter" : "Imported";
            auto folder = workspace / name;
            for (unsigned n = 2; fs::exists(folder); ++n) folder = workspace / (name + "-" + std::to_string(n));
            if (entry == Entry::Starter) {
                fs::create_directory(folder);
                fs::copy_file(resources / "starter.kicad_pcb", folder / "Starter.kicad_pcb");
            } else {
                convert_easyeda_project_files({file}, folder, name);
            }
            file = folder / (name + ".kicad_pcb");
        }
        auto extension = gui_path_text(file.extension());
        for (auto& ch : extension)
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        if (extension == ".kicad_pro") {
            if (desktop_.enabled) desktop_.add_project(file);
            file.replace_extension(".kicad_pcb");
        }
        const auto path = gui_path_text(fs::absolute(file));
        if (!open_quick_board(path)) throw std::runtime_error(document_error_.empty() ? board_error() : document_error_);
        return path;
    };
    if (probing_tools_) {
        if (ImGui::GetTime() >= probe_deadline_) {
            if (kicad_probe_.is_running()) kicad_probe_.stop();
            if (ngspice_probe_.is_running()) ngspice_probe_.stop();
        }
        probing_tools_ = kicad_probe_.is_running() || ngspice_probe_.is_running();
        onboarding_wizard_.probe(host);
        onboarding_wizard_.probe_versions(host);
    }
    const auto previous = onboarding_wizard_.tutorial_track();
    draw_onboarding_wizard(onboarding_wizard_, host, tokens_, fonts_.title, fonts_.bold);
    if ((!onboarding_wizard_.visible() || onboarding_wizard_.step() != GuiOnboardingWizard::Step::Agents)
            && mcp_probe_.is_running()) mcp_probe_.stop();
    if (onboarding_wizard_.visible() && previous != onboarding_wizard_.tutorial_track()) {
        prefs_.onboarding = onboarding_wizard_.save_state_json();
        save_prefs_if_enabled();
    }
    if (!onboarding_wizard_.visible()) {
        if (kicad_probe_.is_running()) kicad_probe_.stop();
        if (ngspice_probe_.is_running()) ngspice_probe_.stop();
        probe_deadline_ = 0;
        prefs_.onboarding = onboarding_wizard_.save_state_json();
        save_prefs_if_enabled();
        if (onboarding_wizard_.completed()) {
            if (desktop_.enabled && !document_.path().empty()) show_local_board();
            else app_mode_ = GuiAppMode::QuickStart;
        }
    }
}

void GuiApp::render_enclosure_window() {
    if (!show_enclosure_studio_) return;
    const float s = ui_scale();
    if (enclosure_window_.begin("Enclosure CAD Studio", show_enclosure_studio_,
                                 {1080.0f * s, 680.0f * s}, {0.92f, 0.88f})) {
        if (document_.path().empty()) {
            ImGui::TextWrapped("Open a KiCad or .hr board in Quick Start or Local Board to design its enclosure.");
        } else enclosure_studio_.draw(
            pcb_.board(), tokens_,
            [this](EnclosureFormat fmt, const std::string& bytes) {
                inspect::require_write(document_.path());
                const char* filter = fmt == EnclosureFormat::Step ? "STEP (*.step)"
                                   : fmt == EnclosureFormat::ThreeMF ? "3MF (*.3mf)"
                                   : fmt == EnclosureFormat::Obj ? "OBJ (*.obj)"
                                   : "STL (*.stl)";
                std::string out_path;
                if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Export Enclosure Solid", filter, "", out_path) &&
                    !out_path.empty()) {
                    inspect::require_write(gui_path(out_path));
                    std::ofstream out(gui_path(out_path), std::ios::binary | std::ios::trunc);
                    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                    if (!out) throw std::runtime_error("Failed to write enclosure file.");
                }
            },
            static_cast<std::size_t>(document_.revision()));
    }
    ImGui::End();
}

void GuiApp::open_fast_placement() {
    fast_placement_state_.cancel();
    fast_placement_state_.error.clear();
    placement_revision_ = document_.revision();
    fast_placement_error_.clear();
    if (!pcb_.board().footprints.empty()) {
        try {
            fast_placement_.load(pcb_.board());
        } catch (const std::exception& e) {
            fast_placement_error_ = e.what();
        }
    }
    show_fast_placement_ = true;
}

void GuiApp::render_fast_placement_window() {
    if (!show_fast_placement_) return;
    if (placement_revision_ != document_.revision()) open_fast_placement();
    const float s = ui_scale();
    if (placement_window_.begin("Fast Placement", show_fast_placement_,
                                 {760.0f * s, 720.0f * s}, {0.88f, 0.86f})) {
        if (!fast_placement_error_.empty()) {
            ImGui::TextColored(to_imvec4(tokens_.status_error_fg), "%s", fast_placement_error_.c_str());
        } else if (pcb_.board().footprints.empty() || fast_placement_.original().parts.empty()) {
            ImGui::TextWrapped("Open a board to pin key parts and run deterministic fast placement.");
        } else {
            std::vector<std::string> sel;
            if (const auto* obj = pcb_.selected(); obj && obj->kind == GuiPcbKind::Part) {
                sel.push_back(pcb_.board().footprints.at(obj->index).reference);
            }
            ImGui::BeginDisabled(document_.preview() != nullptr);
            if (draw_fast_placement_panel(fast_placement_, fast_placement_state_, sel)) {
                document_action([&] {
                    document_.apply_placement(fast_placement_.apply_to_kicad_pcb(), placement_revision_);
                });
                placement_revision_ = document_.revision();
                fast_placement_error_ = document_error_;
                if (fast_placement_error_.empty() && document_.dirty()) {
                    board_view_ = true;
                    app_mode_ = GuiAppMode::AllOptions;
                }
            }
            ImGui::EndDisabled();
            if (!pcb_.board().segments.empty() || !pcb_.board().arcs.empty() || !pcb_.board().vias.empty())
                ImGui::TextWrapped("Applying a preview rips up tracks, arcs and vias on moved nets. Check connections and route affected nets again before fabrication.");
            if (document_.dirty()) ImGui::TextWrapped("Unsaved changes. Use Save board in Local Board to keep them.");
        }
    }
    ImGui::End();
}

}  // namespace kr
