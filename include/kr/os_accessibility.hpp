// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_theme.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr {

struct OsRgb {
    std::uint8_t red, green, blue;
    bool operator==(const OsRgb&) const = default;
};

// Use the opaque values of SystemColorWindow, WindowText, Highlight and HighlightText.
struct SystemBrushes {
    OsRgb window, window_text, highlight, highlight_text;
    bool operator==(const SystemBrushes&) const = default;
};

struct OsAppearance {
    GuiThemeId theme = GuiThemeId::Light;
    bool high_contrast = false;
    bool reduce_motion = false;
    bool reduce_transparency = false;
    bool differentiate_without_color = false;
    std::optional<OsRgb> accent;
    std::optional<SystemBrushes> brushes;
    unsigned dpi_percent = 100;
    unsigned text_percent = 100;
    bool operator==(const OsAppearance&) const = default;
};

// Supply the NSAppearance best match and the current NSWorkspace values together.
struct MacAppearance {
    std::string_view name;
    bool increase_contrast = false;
    bool reduce_motion = false;
    bool reduce_transparency = false;
    bool differentiate_without_color = false;
    std::optional<OsRgb> accent;
};

struct WindowsAppearance {
    std::optional<unsigned> apps_use_light_theme;
    GuiThemeId ui_settings_theme = GuiThemeId::Light;
    bool high_contrast = false;         // SPI_GETHIGHCONTRAST
    bool client_area_animation = true;  // SPI_GETCLIENTAREAANIMATION
    bool advanced_effects = true;
    std::optional<OsRgb> accent;
    std::optional<SystemBrushes> brushes;
    unsigned text_percent = 100;
};

// Use the same input for ReadAll and SettingChanged.
struct PortalSetting {
    std::string_view group, key;
    std::variant<std::uint32_t, bool, std::array<double, 3>> value;
};

enum class AppearanceEvent {
    Startup, EffectiveAppearance, WorkspaceAccessibility, SettingChange, ThemeChange,
    UiSettings, DpiChanged, PortalChanged, TextScale
};

// Call these functions on the UI thread. The observer gets one complete snapshot
// at startup and one for each change. An invalid input leaves the last state intact.
class AppearanceMonitor {
public:
    using Observer = std::function<void(AppearanceEvent, OsAppearance)>;
    explicit AppearanceMonitor(OsAppearance toolkit, Observer observer);
    const OsAppearance& current() const { return state_; }
    bool mac(AppearanceEvent event, const MacAppearance& settings);
    bool windows(AppearanceEvent event, const WindowsAppearance& settings);
    bool portal(const PortalSetting& setting);
    bool windows_dpi_changed(unsigned dpi);  // WM_DPICHANGED, in dots per inch.
    bool dpi_changed(unsigned percent);
    // Use the larger of the app setting and the OS text size.
    bool text_scale(unsigned percent);

private:
    bool publish(AppearanceEvent event, const OsAppearance& next);
    OsAppearance toolkit_, state_;
    Observer observer_;
    unsigned os_text_percent_, app_text_percent_ = 100;
};

struct ChromePolicy {
    GuiColor background, text, focus, selection, selected_text;
    bool system_brushes;
    bool opaque;
    bool require_shape;
    bool require_icon;
    bool require_text;
    unsigned duration_ms;
};

ChromePolicy chrome_policy(const OsAppearance& state, unsigned requested_ms);

enum class VisualStatus { Info, Pass, Warning, Error, Obsolete, Shortage, Added, Moved, Removed, Selected };
struct StatusCue {
    std::string_view label, icon, shape;
};
StatusCue status_cue(VisualStatus status);

struct TextExtent {
    int width, height;
};
struct ControlBox {
    int x, y, width, height;
};
struct TextLayout {
    int font_px, content_width, content_height;
    bool scroll_x, scroll_y;
    std::vector<ControlBox> controls;
};

// Measure the complete string with the final font. Include units and glyph overhang.
// The last argument requests tabular digits. Use the full content area for scrolling.
using MeasureText = std::function<TextExtent(std::string_view, int, bool)>;
std::optional<TextLayout> layout_controls(const OsAppearance& state, int base_font_px,
                                         TextExtent viewport, std::span<const std::string> labels,
                                         const MeasureText& measure);

enum class FeedbackLevel { Hint, Warning, Error };
struct Feedback {
    std::string id;
    FeedbackLevel level;
    std::string cause, target, action;
    bool auto_dismiss() const { return level == FeedbackLevel::Hint && remaining.count() > 0; }
    std::chrono::milliseconds remaining{};
};

class FeedbackQueue {
public:
    // A zero time keeps the hint until the user removes it.
    bool post(Feedback notice);
    void advance(std::chrono::milliseconds elapsed);
    bool dismiss(std::string_view id);
    bool resolve(std::string_view id) { return dismiss(id); }
    std::span<const Feedback> entries() const { return entries_; }

private:
    std::vector<Feedback> entries_;
};

}  // namespace kr
