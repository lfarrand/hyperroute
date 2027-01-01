// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_canvas_visual_modes.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class GuiThemeMode {
    Dark = 0,
    Light = 1,
    System = 2,
};

enum class GuiThemeId {
    Dark = 0,
    Light = 1,
};

struct GuiColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    static GuiColor from_rgba8(std::uint8_t r8, std::uint8_t g8, std::uint8_t b8, std::uint8_t a8 = 255);
    static GuiColor from_hex(std::string_view hex, float alpha = 1.0f);
    std::string hex() const;
    double relative_luminance() const;
};

// WCAG 2.1 contrast ratio between two opaque colors (range [1.0, 21.0]).
double gui_contrast_ratio(const GuiColor& a, const GuiColor& b);

struct GuiThemeTokens {
    GuiThemeId id = GuiThemeId::Dark;
    const char* name = "dark";

    // Surfaces
    GuiColor canvas_bg;
    GuiColor sidebar_bg;
    GuiColor header_bg;
    GuiColor card_bg;
    GuiColor card_elevated_bg;
    GuiColor input_bg;
    GuiColor input_hover_bg;
    GuiColor code_bg;
    GuiColor dock_bg;
    GuiColor button_bg;
    GuiColor button_hover_bg;
    GuiColor button_active_bg;
    GuiColor scrollbar_bg;
    GuiColor scrollbar_grab;
    GuiColor scrollbar_grab_hover;

    // Borders
    GuiColor border_subtle;
    GuiColor border_default;
    GuiColor border_strong;
    GuiColor focus_ring;

    // Typography
    GuiColor text_primary;
    GuiColor text_secondary;
    GuiColor text_muted;
    GuiColor text_on_accent;
    GuiColor text_code;

    // Technical accents (cobalt blue + copper-amber)
    GuiColor accent_primary;
    GuiColor accent_primary_hover;
    GuiColor accent_primary_active;
    GuiColor accent_subtle_bg;
    GuiColor accent_subtle_fg;
    GuiColor accent_secondary;
    GuiColor accent_secondary_bg;
    GuiColor accent_secondary_fg;

    // Semantic status pills
    GuiColor status_ok_bg;
    GuiColor status_ok_fg;
    GuiColor status_ok_border;
    GuiColor status_warn_bg;
    GuiColor status_warn_fg;
    GuiColor status_warn_border;
    GuiColor status_error_bg;
    GuiColor status_error_fg;
    GuiColor status_error_border;
    GuiColor status_info_bg;
    GuiColor status_info_fg;
    GuiColor status_info_border;

    // Layout and typography metrics
    float radius_card = 8.0f;
    float radius_control = 6.0f;
    float radius_pill = 10.0f;
    float border_width = 1.0f;
    float sidebar_width = 252.0f;
    float header_height = 54.0f;
    float spacing_sm = 8.0f;
    float spacing_md = 16.0f;
    float spacing_lg = 18.0f;
    float font_size_base = 15.0f;
    float font_size_heading = 19.0f;
    float font_size_mono = 13.5f;
};

GuiThemeTokens gui_theme_tokens(GuiThemeId id);
GuiThemeId gui_resolve_theme(GuiThemeMode mode, GuiThemeId system_theme);
GuiThemeId gui_detect_system_theme();

const char* gui_theme_mode_label(GuiThemeMode mode);
const char* gui_theme_id_label(GuiThemeId id);
bool gui_parse_theme_mode(std::string_view text, GuiThemeMode& out);

// Sublime-Text-style UI zoom helpers (clamped to [0.75, 2.50], discrete steps).
inline constexpr float kGuiZoomMin = 0.75f;
inline constexpr float kGuiZoomMax = 2.50f;
inline constexpr float kGuiZoomDefault = 1.00f;

float gui_clamp_zoom(float zoom);
float gui_step_zoom(float current_zoom, int steps);
int gui_zoom_percent(float zoom);
bool gui_parse_zoom(std::string_view text, float& out);

// Persistent local GUI user preferences (saved outside the repository in OS user config dir).
struct GuiUserPrefs {
    static constexpr int kSchemaVersion = 1;
    static constexpr std::size_t kMaxRecentPaths = 12;

    GuiThemeMode theme_mode = GuiThemeMode::Dark;
    bool show_advanced = false;
    float ui_zoom = kGuiZoomDefault;
    std::string router_binary;
    std::string onboarding;
    std::vector<std::string> recent_inputs;
    std::vector<std::string> recent_presets;
    CanvasVisualModes canvas;
};

void gui_prefs_record_recent(std::vector<std::string>& list, const std::string& path,
                             std::size_t max_items = GuiUserPrefs::kMaxRecentPaths);
std::string serialize_gui_user_prefs_json(const GuiUserPrefs& prefs);
bool parse_gui_user_prefs_json(std::string_view json_text, GuiUserPrefs& out, std::string& error);
std::string gui_default_prefs_path();
bool load_gui_user_prefs(const std::string& path, GuiUserPrefs& out, std::string& error);
bool save_gui_user_prefs(const std::string& path, const GuiUserPrefs& prefs, std::string& error);

}  // namespace kr
