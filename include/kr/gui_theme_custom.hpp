// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_theme.hpp"

#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Built-in desktop theme presets.
enum class GuiThemePresetId {
    Dark = 0,
    Light = 1,
    Workbench = 2,
    Night = 3,
    Daylight = 4,
    Warm = 5,
    Graphite = 6,
    Neon = 7,
};

inline constexpr std::size_t kGuiThemePresetCount = 8;

// Active theme selection mode.
enum class GuiThemeSelectionKind {
    System = 0,
    BuiltIn = 1,
    Custom = 2,
};

// Board copper color palettes.
enum class GuiBoardPaletteId {
    Vivid = 0,
    Classic = 1,
    AltiumStyle = 2,
};

inline constexpr std::size_t kGuiBoardPaletteCount = 3;

// Numeric bounds for one appearance slider.
struct GuiSliderBounds {
    float min_value = 0.0f;
    float max_value = 0.0f;
    float default_value = 0.0f;
};

// Validated slider ranges for desktop theme customization.
struct GuiThemeAdjustmentLimits {
    static constexpr GuiSliderBounds kContrast{0.75f, 1.50f, 1.00f};
    static constexpr GuiSliderBounds kBrightness{-0.25f, 0.25f, 0.00f};
    static constexpr GuiSliderBounds kDepth{0.00f, 1.00f, 0.35f};
    static constexpr GuiSliderBounds kCornerRadius{0.0f, 16.0f, 6.0f};
    static constexpr GuiSliderBounds kPadding{4.0f, 24.0f, 12.0f};
    static constexpr GuiSliderBounds kRowHeight{18.0f, 48.0f, 28.0f};
    static constexpr GuiSliderBounds kLitEdges{0.00f, 1.00f, 0.25f};
    static constexpr GuiSliderBounds kTextSize{10.0f, 28.0f, 15.0f};
};

// User adjustments applied to a base theme preset.
struct GuiThemeAdjustments {
    float contrast = GuiThemeAdjustmentLimits::kContrast.default_value;
    float brightness = GuiThemeAdjustmentLimits::kBrightness.default_value;
    float depth = GuiThemeAdjustmentLimits::kDepth.default_value;
    float corner_radius = GuiThemeAdjustmentLimits::kCornerRadius.default_value;
    float padding = GuiThemeAdjustmentLimits::kPadding.default_value;
    float row_height = GuiThemeAdjustmentLimits::kRowHeight.default_value;
    float lit_edges = GuiThemeAdjustmentLimits::kLitEdges.default_value;
    std::string font_family = "Inter";
    float text_size = GuiThemeAdjustmentLimits::kTextSize.default_value;

    bool operator==(const GuiThemeAdjustments&) const = default;
};

// Custom desktop theme saved in preferences or exchanged as versioned JSON.
struct GuiThemeDefinition {
    static constexpr int kSchemaVersion = 1;

    std::string name;
    GuiThemePresetId base_preset = GuiThemePresetId::Dark;
    GuiThemeAdjustments adjustments;
    std::map<std::string, std::string> color_overrides;

    bool operator==(const GuiThemeDefinition&) const = default;
};

// Persistent appearance and board palette preferences.
struct GuiAppearancePrefs {
    static constexpr int kSchemaVersion = 1;

    GuiThemeSelectionKind selection_kind = GuiThemeSelectionKind::BuiltIn;
    GuiThemePresetId builtin_preset = GuiThemePresetId::Dark;
    std::string active_custom_name;
    GuiThemeAdjustments adjustments;
    GuiBoardPaletteId board_palette = GuiBoardPaletteId::Vivid;
    std::vector<GuiThemeDefinition> custom_themes;

    bool operator==(const GuiAppearancePrefs&) const = default;
};

// Resolved board copper and overlay colors for one palette.
struct GuiBoardPaletteTokens {
    GuiBoardPaletteId id = GuiBoardPaletteId::Vivid;
    const char* key = "vivid";
    const char* label = "Vivid";

    GuiColor board_bg;
    GuiColor grid_minor;
    GuiColor grid_major;
    GuiColor board_edge;
    GuiColor copper_front;
    GuiColor copper_back;
    std::vector<GuiColor> copper_inner;
    GuiColor silk_front;
    GuiColor silk_back;
    GuiColor pad_through_hole;
    GuiColor via_barrel;
    GuiColor via_drill;
    GuiColor ratsnest;
    GuiColor selection_highlight;
    GuiColor drc_marker;
};

// Board layer identity and visibility kept separate from palette color.
struct GuiBoardLayerState {
    int layer_id = 0;
    std::string canonical_name;
    bool is_copper = true;
    int copper_index = 0;
    bool visible = true;

    bool operator==(const GuiBoardLayerState&) const = default;
};

// Board net object identity kept separate from palette color.
struct GuiBoardNetItem {
    int net_id = 0;
    std::string net_name;
    int layer_id = 0;
    std::string item_id;

    bool operator==(const GuiBoardNetItem&) const = default;
};

// Projected display item with resolved color and unchanged net and layer identity.
struct GuiBoardRenderedItem {
    int net_id = 0;
    std::string net_name;
    int layer_id = 0;
    std::string layer_name;
    std::string item_id;
    bool visible = true;
    GuiColor color;
};

// Result of font family resolution with fallback status.
struct GuiFontResolution {
    std::string requested_family;
    std::string resolved_family;
    bool fallback_used = false;
    std::string notice;
};

// WCAG 2.1 AA contrast check category.
enum class GuiContrastCategory {
    NormalText = 0,
    LargeText = 1,
    UiControl = 2,
    FocusIndicator = 3,
};

// One evaluated foreground and background contrast pair.
struct GuiContrastCheckItem {
    std::string pair_name;
    GuiContrastCategory category = GuiContrastCategory::NormalText;
    double ratio = 1.0;
    double required_ratio = 4.5;
    bool passed = false;
};

// Full WCAG 2.1 AA contrast audit result for a theme or palette.
struct GuiContrastReport {
    std::vector<GuiContrastCheckItem> checks;
    bool passed_all = false;
    double min_normal_text_ratio = 0.0;
    double min_large_text_ratio = 0.0;
    double min_ui_control_ratio = 0.0;
    double min_focus_indicator_ratio = 0.0;
    std::vector<std::string> warnings;
};

// Resolved theme tokens, layout metrics, font selection, board palette, and WCAG report.
struct GuiResolvedTheme {
    GuiThemePresetId base_preset = GuiThemePresetId::Dark;
    std::string active_name;
    bool is_custom = false;
    bool is_dark = true;
    GuiThemeTokens tokens;
    float depth_shadow_alpha = 0.0f;
    float depth_elevation_px = 0.0f;
    float padding_x = 12.0f;
    float padding_y = 8.0f;
    float requested_row_height = 28.0f;
    float effective_row_height = 28.0f;
    bool row_height_clamped = false;
    float lit_edge_alpha = 0.0f;
    GuiColor lit_edge_color;
    GuiFontResolution font;
    GuiBoardPaletteTokens board_palette;
    GuiContrastReport contrast;
};

// Built-in theme preset metadata and token builders.
const std::array<GuiThemePresetId, kGuiThemePresetCount>& gui_all_theme_presets();
const char* gui_theme_preset_key(GuiThemePresetId id);
const char* gui_theme_preset_label(GuiThemePresetId id);
bool gui_theme_preset_is_dark(GuiThemePresetId id);
bool gui_parse_theme_preset(std::string_view text, GuiThemePresetId& out);
bool gui_is_builtin_preset_name(std::string_view name);
const char* gui_theme_selection_kind_key(GuiThemeSelectionKind kind);
bool gui_parse_theme_selection_kind(std::string_view text, GuiThemeSelectionKind& out);
GuiThemeTokens gui_builtin_preset_tokens(GuiThemePresetId id);

// Board copper palette builders and identity-preserving board projection.
const std::array<GuiBoardPaletteId, kGuiBoardPaletteCount>& gui_all_board_palettes();
const char* gui_board_palette_key(GuiBoardPaletteId id);
const char* gui_board_palette_label(GuiBoardPaletteId id);
bool gui_parse_board_palette(std::string_view text, GuiBoardPaletteId& out);
GuiBoardPaletteTokens gui_board_palette_tokens(GuiBoardPaletteId id);
GuiColor gui_board_layer_color(const GuiBoardPaletteTokens& palette, const GuiBoardLayerState& layer);
std::vector<GuiBoardRenderedItem> gui_project_board_items(
    const GuiBoardPaletteTokens& palette,
    const std::vector<GuiBoardLayerState>& layers,
    const std::vector<GuiBoardNetItem>& items);

// Validation, layout clamping, font fallback, and WCAG 2.1 AA contrast checks.
bool gui_validate_theme_adjustments(const GuiThemeAdjustments& adjustments, std::string& error);
bool gui_validate_custom_theme_name(std::string_view name, std::string& error);
bool gui_validate_theme_definition(const GuiThemeDefinition& theme, std::string& error);
bool gui_validate_appearance_prefs(const GuiAppearancePrefs& prefs, std::string& error);
float gui_min_row_height_for_text(float text_size_px);
GuiFontResolution gui_resolve_font_family(
    std::string_view requested,
    const std::vector<std::string>& available_fonts);
double gui_wcag_relative_luminance(const GuiColor& color);
double gui_wcag_contrast_ratio(const GuiColor& foreground, const GuiColor& background);
GuiContrastReport gui_check_theme_contrast(const GuiThemeTokens& tokens, bool is_custom_theme = false);
GuiContrastReport gui_check_board_palette_contrast(const GuiBoardPaletteTokens& palette);
GuiResolvedTheme gui_resolve_appearance(
    const GuiAppearancePrefs& prefs,
    GuiThemeId system_theme,
    const std::vector<std::string>& available_fonts);

// Strict versioned JSON import, export, and atomic file persistence.
std::string gui_export_custom_theme_json(const GuiThemeDefinition& theme);
bool gui_import_custom_theme_json(std::string_view json_text, GuiThemeDefinition& out, std::string& error);
std::string gui_serialize_appearance_prefs_json(const GuiAppearancePrefs& prefs);
bool gui_parse_appearance_prefs_json(std::string_view json_text, GuiAppearancePrefs& out, std::string& error);
bool gui_save_appearance_prefs(const std::string& path, const GuiAppearancePrefs& prefs, std::string& error);
bool gui_load_appearance_prefs(const std::string& path, GuiAppearancePrefs& out, std::string& error);

// Interactive preview session with Save as new, Undo changes, and validated JSON import.
class GuiThemePreviewSession {
public:
    explicit GuiThemePreviewSession(GuiAppearancePrefs initial = {});

    const GuiAppearancePrefs& active() const { return committed_; }
    const GuiAppearancePrefs& preview() const { return draft_; }
    bool has_pending_changes() const { return !(draft_ == committed_); }
    bool can_undo() const { return has_pending_changes() || !undo_stack_.empty(); }

    bool update_preview(const GuiAppearancePrefs& candidate, std::string& error);
    bool set_preview_adjustments(const GuiThemeAdjustments& adjustments, std::string& error);
    bool set_preview_board_palette(GuiBoardPaletteId palette, std::string& error);
    bool select_preview_builtin(GuiThemePresetId preset, std::string& error);
    bool select_preview_system(std::string& error);
    bool select_preview_custom(std::string_view custom_name, std::string& error);

    bool apply_preview(std::string& error);
    bool save_as_new(
        std::string_view new_name,
        const std::map<std::string, std::string>& color_overrides,
        std::string& error);
    bool undo_changes();

    bool import_custom_theme_json(std::string_view json_text, std::string& imported_name, std::string& error);
    bool export_custom_theme_json(std::string_view custom_name, std::string& json_out, std::string& error) const;
    bool import_appearance_prefs_json(std::string_view json_text, std::string& error);

    GuiResolvedTheme resolve_preview(
        GuiThemeId system_theme,
        const std::vector<std::string>& available_fonts) const;
    GuiResolvedTheme resolve_active(
        GuiThemeId system_theme,
        const std::vector<std::string>& available_fonts) const;

private:
    GuiAppearancePrefs committed_;
    GuiAppearancePrefs draft_;
    std::vector<GuiAppearancePrefs> undo_stack_;
};

}  // namespace kr
